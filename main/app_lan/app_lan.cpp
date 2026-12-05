// APP REDE - a janela da analise da rede Wi-Fi. Este app e SO A INTERFACE: quem
// varre a rede, descobre nomes, fabricantes e tipos e guarda o relatorio e o
// servico do sistema (services/tab5_lan, API tab5_lan_*). Desenho e decisoes:
// docs/REDE_ANALISE.md.
//
// CINCO ABAS, desenhadas a mao como as do Radio:
//   RESUMO     - a rede (ponto de acesso, IP, gateway, DNS, IP publico), os avisos
//                e as redes em volta por canal. E uma lista rolavel.
//   APARELHOS  - uma lista rolavel: nome (ou IP), tipo, fabricante e MAC, mais as
//                portas abertas e o detalhe; botao "Verificar portas" no alto.
//   TOPOLOGIA  - desenho simples: Internet -> roteador -> blocos por tipo.
//   QUALIDADE  - botao "Testar qualidade" e o resultado (ping, DNS, velocidade,
//                saltos), numa lista rolavel.
//   HISTORICO  - o que mudou desde a analise anterior (novos, sumidos, mudou de
//                IP) e as redes ja analisadas, numa lista rolavel.
//
// OS DOIS BOTOES DA FASE 2 PEDEM CONFIRMACAO: o 1o toque mostra o aviso, o 2o (em
// ate 3 s) pede a acao; passado o prazo o aviso some e volta a lista.
//
// O QUE ESTA TELA SABE DO SERVICO: so a versao (tab5_lan_versao). A cada passada
// ela compara e so copia/redesenha quando mudou ou quando o usuario mexeu. Nada
// de socket, cartao ou analise aqui.

#include "app.h"
#include "idioma.h"
#include "tab5_ui.hpp"
#include "tab5_tema.hpp"
#include "tab5_tela.hpp"
#include "pintura.hpp"
#include "lista.hpp"
#include "tab5_hora.hpp"
#include "tab5_lan.hpp"
#include "tab5_lan_web.hpp"

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

typedef enum { ABA_RESUMO, ABA_APARELHOS, ABA_TOPOLOGIA, ABA_QUALIDADE, ABA_HISTORICO, ABA_N } aba_t;

// ---- geometria (tudo relativo a area do app) -------------------------------------
static const int M = 24;
static const int BTN_Y = 8, BTN_A = 56, BTN_L = 200;   // o botao Analisar/Cancelar
static const int AVISO_Y = 80;                          // centro da linha do aviso fixo
static const int ABAS_Y = 100, ABAS_A = 52;
static const int CONT_Y = ABAS_Y + ABAS_A + 12;         // onde o conteudo de cada aba comeca
static const int AP_LIN_A = 92;                         // altura base de um aparelho (nome + IP/MAC)
static const int AP_EXTRA_A = 28;                       // cada linha a mais (portas, mudou de IP, telnet)
static const int BAR_A = 64;                            // a faixa do botao de acao (Aparelhos e Qualidade)
static const int BTN2_L = 300;                          // largura desse botao
static const int64_t CONF_US = 3000000;                 // prazo do 2o toque de confirmacao (3 s)

// Onde fica a aba i (x e largura): desenho e toque usam a mesma conta.
static void aba_geo(const area_t& a, int i, int* x, int* w)
{
  const int folga = 10;
  *w = (a.largura - 2 * M - (ABA_N - 1) * folga) / ABA_N;
  *x = M + i * (*w + folga);
}

// ---- estado ------------------------------------------------------------------------
static aba_t     s_aba = ABA_RESUMO;
static pintura_t s_p;
static uint32_t  s_pag_sig = 0;              // o "formato" da pagina na ultima passada

// O que o servico disse na ultima passada. As copias grandes moram na PSRAM (ao_abrir).
static tab5_lan_estado_t s_est;
static uint32_t           s_versao;
static tab5_lan_resumo_t  s_res;
static bool               s_tem_res = false;
static tab5_lan_aparelho_t* s_ap = nullptr;   // ate 254 aparelhos
static tab5_wifi_vizinha_t* s_viz = nullptr;  // ate 40 redes em volta
static int                s_n_ap = 0, s_n_viz = 0;
// Fase 2: o teste de qualidade, os sumidos e as redes ja analisadas (as duas
// ultimas copias moram na PSRAM, junto das outras).
static tab5_lan_qualidade_t s_q;
static bool               s_tem_q = false;
static tab5_lan_sumido_t* s_sum = nullptr;     // ate TAB5_LAN_SUMIDOS_MAX
static tab5_lan_arquivo_t* s_arq = nullptr;    // ate TAB5_LAN_ARQUIVOS_MAX
static int                s_n_sum = 0;
static int                s_n_arq = -1;        // -1 = o servico ainda nao leu o indice

// As tres listas rolaveis: cada uma lembra a sua rolagem.
static lista_t s_l_res, s_l_ap, s_l_q, s_l_h;

// A confirmacao em dois toques: qual botao espera o 2o toque e ate quando.
typedef enum { CONF_NENHUMA = 0, CONF_PORTAS, CONF_QUALIDADE } conf_t;
static conf_t  s_conf = CONF_NENHUMA;
static int64_t s_conf_ate = 0;                 // esp_timer_get_time() do fim do prazo

// Ultimos valores desenhados no topo (pintura_mudou_*).
static int  s_ult_fase, s_ult_pct;
static char s_ult_txt[96];

// ---- as linhas das abas de lista (Resumo, Qualidade, Historico) -------------------------
typedef enum { IT_TITULO, IT_CAMPO, IT_AVISO, IT_CANAIS, IT_NOTA, IT_RESUMO } item_tipo_t;
typedef struct {
  uint8_t tipo;
  uint8_t nivel;     // IT_RESUMO: 0 bom, 1 ok, 2 ruim (a cor)
  char    rot[40];   // o rotulo do campo; a 1a linha do aviso; o texto do titulo/nota
  char    val[64];   // o valor do campo; a 2a linha do aviso
} item_t;
// Cada aba de lista tem o seu bloco de itens (o vetor mora na PSRAM, ao_abrir).
typedef struct {
  item_t* it;
  int     n;
  int     max;
} bloco_t;
#define ITENS_RES_MAX  32
#define ITENS_Q_MAX    48
#define ITENS_H_MAX    128
static bloco_t s_b_res, s_b_q, s_b_h;

// ---- textos --------------------------------------------------------------------------
static void texto_mac(const uint8_t* m, char* out, size_t n)
{
  snprintf(out, n, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

static bool mac_vazio(const uint8_t* m)
{
  for (int i = 0; i < 6; ++i) { if (m[i]) { return false; } }
  return true;
}

// A etapa da analise em palavras, pelo id que o servico informa.
static const char* nome_etapa(tab5_lan_etapa_t etapa)
{
  switch (etapa) {
    case LAN_E_REDES:      return tr("Redes em volta");
    case LAN_E_APARELHOS:  return tr("Aparelhos");
    case LAN_E_NOMES:      return tr("Nomes");
    case LAN_E_IP_PUBLICO: return tr("IP público");
    case LAN_E_SALVANDO:   return tr("Salvando");
    case LAN_E_SERVICOS:   return tr("Serviços");
    case LAN_E_PORTAS:     return tr("Portas");
    case LAN_E_PING:       return tr("Ping");
    case LAN_E_DNS:        return tr("DNS");
    case LAN_E_TRACEROUTE: return tr("Traceroute");
    case LAN_E_VELOCIDADE: return tr("Velocidade");
    default:               return tr("Resumo");
  }
}

// O que o servico esta fazendo, em palavras (o modo da acao atual).
static const char* nome_modo(tab5_lan_modo_t m)
{
  switch (m) {
    case LAN_M_PORTAS:    return tr("Verificando portas");
    case LAN_M_QUALIDADE: return tr("Testando qualidade");
    default:              return tr("Analisando");
  }
}

static void texto_fase(const tab5_lan_estado_t& e, char* out, size_t n)
{
  switch (e.fase) {
    case LAN_ANALISANDO:
      snprintf(out, n, "%s: %s  ·  %u%%", nome_modo(e.modo), nome_etapa(e.etapa_id), (unsigned)e.pct);
      break;
    case LAN_PRONTA:     snprintf(out, n, "%s", tr("Pronta")); break;
    case LAN_CANCELADA:  snprintf(out, n, "%s", tr("Cancelada")); break;
    case LAN_ERRO:       snprintf(out, n, tr("Erro: %s"), e.erro); break;
    default:             snprintf(out, n, "%s", tr("Toque em Analisar")); break;
  }
}

// ---- lendo o servico -----------------------------------------------------------------
// Acrescenta uma linha ao bloco; nullptr se o bloco encheu (o excesso e descartado).
static item_t* novo_item(bloco_t* b, item_tipo_t t)
{
  if (!b->it || b->n >= b->max) { return nullptr; }
  item_t* it = &b->it[b->n++];
  memset(it, 0, sizeof(*it));
  it->tipo = (uint8_t)t;
  return it;
}

static void item_texto(bloco_t* b, item_tipo_t t, const char* rot, const char* val)
{
  item_t* it = novo_item(b, t);
  if (!it) { return; }
  snprintf(it->rot, sizeof(it->rot), "%s", rot ? rot : "");
  snprintf(it->val, sizeof(it->val), "%s", val ? val : "");
}

// Monta as linhas do resumo a partir das copias (so quando a versao mudou).
static void montar_resumo(void)
{
  s_b_res.n = 0;
  if (!s_tem_res) { return; }
  char b[96];

  if (s_est.parcial) {
    item_texto(&s_b_res, IT_AVISO, tr("Análise parcial: só a faixa /24 do Tab5"), tr("foi varrida (a rede é maior)."));
  }
  if (s_est.isolamento) {
    item_texto(&s_b_res, IT_AVISO, tr("Esta rede pode isolar os aparelhos"), tr("(visitantes, empresa ou celular)."));
  }

  item_texto(&s_b_res, IT_TITULO, tr("Esta rede"), "");
  item_texto(&s_b_res, IT_CAMPO, tr("Rede"), s_res.ssid[0] ? s_res.ssid : "-");
  if (mac_vazio(s_res.bssid)) { snprintf(b, sizeof(b), "-"); } else { texto_mac(s_res.bssid, b, sizeof(b)); }
  item_texto(&s_b_res, IT_CAMPO, tr("BSSID"), b);
  snprintf(b, sizeof(b), "%u", (unsigned)s_res.canal);
  item_texto(&s_b_res, IT_CAMPO, tr("Canal"), s_res.canal ? b : "-");
  snprintf(b, sizeof(b), "%d dBm", (int)s_res.rssi);
  item_texto(&s_b_res, IT_CAMPO, tr("Sinal"), s_res.rssi ? b : "-");
  item_texto(&s_b_res, IT_CAMPO, tr("Segurança"), s_res.autenticacao[0] ? s_res.autenticacao : "-");
  item_texto(&s_b_res, IT_CAMPO, tr("Padrão"), s_res.padrao[0] ? s_res.padrao : "-");
  snprintf(b, sizeof(b), "%s / %s", s_res.ip, s_res.mascara);
  item_texto(&s_b_res, IT_CAMPO, tr("IP / máscara"), b);
  item_texto(&s_b_res, IT_CAMPO, tr("Gateway"), s_res.gateway);
  item_texto(&s_b_res, IT_CAMPO, tr("DNS"), s_res.dns[0][0] ? s_res.dns[0] : "-");
  if (s_res.dns[1][0]) { item_texto(&s_b_res, IT_CAMPO, tr("DNS 2"), s_res.dns[1]); }
  if (s_res.ip_publico[0]) {
    snprintf(b, sizeof(b), "%s  (%s)", s_res.ip_publico, tr("aproximado"));
    item_texto(&s_b_res, IT_CAMPO, tr("IP público"), b);
  } else {
    item_texto(&s_b_res, IT_CAMPO, tr("IP público"), "-");
  }
  if (tab5_hora_valida(s_est.quando)) {
    struct tm t;
    tab5_hora_local(s_est.quando, &t);
    snprintf(b, sizeof(b), "%02d/%02d/%04d %02d:%02d", t.tm_mday, t.tm_mon + 1, t.tm_year + 1900, t.tm_hour, t.tm_min);
    // A duracao so existe depois de medida (a analise terminou ou ja esta salvando).
    if (s_est.fase != LAN_ANALISANDO && s_est.duracao_ms) {
      char d[48];
      snprintf(d, sizeof(d), tr("  ·  levou %u s"), (unsigned)((s_est.duracao_ms + 500) / 1000));
      strncat(b, d, sizeof(b) - strlen(b) - 1);
    }
    item_texto(&s_b_res, IT_CAMPO, tr("Analisada em"), b);
  }
  snprintf(b, sizeof(b), "%d", s_est.n_aparelhos);
  item_texto(&s_b_res, IT_CAMPO, tr("Aparelhos"), b);

  snprintf(b, sizeof(b), tr("Redes em volta (%d)"), s_n_viz);
  item_texto(&s_b_res, IT_TITULO, b, "");
  item_texto(&s_b_res, IT_CANAIS, "", "");
  item_texto(&s_b_res, IT_NOTA, tr("O Tab5 só vê redes de 2,4 GHz."), "");
}

// "dd/mm/yyyy hh:mm" da hora local; "" se o relogio nao estava acertado.
static void texto_data(uint32_t epoch, char* out, size_t n)
{
  out[0] = '\0';
  if (!tab5_hora_valida(epoch)) { return; }
  struct tm t;
  tab5_hora_local(epoch, &t);
  snprintf(out, n, "%02d/%02d/%04d %02d:%02d", t.tm_mday, t.tm_mon + 1, t.tm_year + 1900, t.tm_hour, t.tm_min);
}

// ---- as linhas da aba QUALIDADE ------------------------------------------------------
static int perda_pct(const tab5_rede_ping_t& p)
{
  return p.enviados > 0 ? (p.enviados - p.recebidos) * 100 / p.enviados : 0;
}

// 0 bom, 1 ok, 2 ruim, pelo tempo medio (e, se pedido, pela perda acima de 2%).
static int nivel_ping(const tab5_rede_ping_t& p, float lim_bom, float lim_ok, bool com_perda)
{
  if (p.enviados > 0 && p.recebidos == 0) { return 2; }
  if (com_perda && perda_pct(p) > 2) { return 2; }
  if (p.med < lim_bom) { return 0; }
  if (p.med < lim_ok) { return 1; }
  return 2;
}

// A linha-resumo: gateway ruim = Wi-Fi; gateway bom e internet ruim = provedor.
static void item_resumo_qualidade(void)
{
  const int g = nivel_ping(s_q.ping_gw, 10.0f, 30.0f, true);
  const int i = nivel_ping(s_q.ping_inet, 40.0f, 100.0f, false);
  item_t* it = novo_item(&s_b_q, IT_RESUMO);
  if (!it) { return; }
  const char* rot;
  const char* val;
  if (g == 2) {
    it->nivel = 2; rot = tr("Qualidade: ruim"); val = tr("Problema no Wi-Fi (sinal ou roteador).");
  } else if (i == 2) {
    it->nivel = 2; rot = tr("Qualidade: ruim"); val = tr("O Wi-Fi vai bem; a internet está ruim (provedor?).");
  } else if (g == 1 || i == 1) {
    it->nivel = 1; rot = tr("Qualidade: razoável"); val = tr("Funciona, mas poderia responder mais rápido.");
  } else {
    it->nivel = 0; rot = tr("Qualidade: boa"); val = tr("A rede e a internet respondem bem.");
  }
  snprintf(it->rot, sizeof(it->rot), "%s", rot);
  snprintf(it->val, sizeof(it->val), "%s", val);
}

// Um titulo e as linhas de tempo, jitter e perda de uma rodada de pings.
static void itens_ping(const char* titulo, const tab5_rede_ping_t& p)
{
  char b[64];
  item_texto(&s_b_q, IT_TITULO, titulo, "");
  if (p.recebidos == 0) {
    item_texto(&s_b_q, IT_CAMPO, tr("Resposta"), tr("nenhuma (100% de perda)"));
    return;
  }
  snprintf(b, sizeof(b), tr("mín %.1f · méd %.1f · máx %.1f ms"), (double)p.min, (double)p.med, (double)p.max);
  item_texto(&s_b_q, IT_CAMPO, tr("Tempo"), b);
  snprintf(b, sizeof(b), "%.1f ms", (double)p.jitter);
  item_texto(&s_b_q, IT_CAMPO, tr("Jitter"), b);
  snprintf(b, sizeof(b), "%d%%  (%d/%d)", perda_pct(p), p.enviados - p.recebidos, p.enviados);
  item_texto(&s_b_q, IT_CAMPO, tr("Perda"), b);
}

static void montar_qualidade(void)
{
  s_b_q.n = 0;
  if (!s_tem_q) { return; }
  char b[96], r[40];

  item_resumo_qualidade();
  itens_ping(tr("Roteador (gateway)"), s_q.ping_gw);
  snprintf(b, sizeof(b), tr("Internet (%s)"), s_q.inet_alvo);
  itens_ping(b, s_q.ping_inet);

  item_texto(&s_b_q, IT_TITULO, tr("DNS"), "");
  if (s_q.dns_ms >= 0) {
    snprintf(b, sizeof(b), tr("mediana %d ms · máx %d ms"), s_q.dns_ms, s_q.dns_max_ms);
    item_texto(&s_b_q, IT_CAMPO, tr("Resposta"), b);
  } else {
    item_texto(&s_b_q, IT_CAMPO, tr("Resposta"), tr("falhou"));
  }

  item_texto(&s_b_q, IT_TITULO, tr("Velocidade"), "");
  if (s_q.down_kbps > 0) {
    snprintf(b, sizeof(b), "%.1f Mbit/s", (double)s_q.down_kbps / 1000.0);
    item_texto(&s_b_q, IT_CAMPO, tr("Download"), b);
    snprintf(b, sizeof(b), tr("%.1f MB em %.1f s"), (double)s_q.down_bytes / 1048576.0, (double)s_q.down_ms / 1000.0);
    item_texto(&s_b_q, IT_CAMPO, tr("Medido"), b);
  } else {
    item_texto(&s_b_q, IT_CAMPO, tr("Download"), s_q.erro_vel[0] ? s_q.erro_vel : tr("não mediu"));
  }
  item_texto(&s_b_q, IT_NOTA, tr("É o máximo que o Tab5 recebe (Wi-Fi 2,4 GHz pelo C6);"), "");
  item_texto(&s_b_q, IT_NOTA, tr("não é a velocidade do seu plano."), "");

  item_texto(&s_b_q, IT_TITULO, tr("Caminho até a internet"), "");
  for (int k = 0; k < s_q.n_saltos && k < TAB5_LAN_SALTOS_MAX; ++k) {
    snprintf(r, sizeof(r), tr("Salto %d"), k + 1);
    if (s_q.saltos[k].ms < 0) { snprintf(b, sizeof(b), "%s", tr("sem resposta")); }
    else { snprintf(b, sizeof(b), "%s  ·  %d ms", s_q.saltos[k].ip, s_q.saltos[k].ms); }
    item_texto(&s_b_q, IT_CAMPO, r, b);
  }
  if (s_q.n_saltos == 0) { item_texto(&s_b_q, IT_NOTA, tr("Nenhum salto medido."), ""); }
  else if (!s_q.chegou)  { item_texto(&s_b_q, IT_NOTA, tr("O caminho não chegou ao destino."), ""); }

  texto_data(s_q.quando, b, sizeof(b));
  if (b[0]) { item_texto(&s_b_q, IT_CAMPO, tr("Medido em"), b); }
}

// ---- as linhas da aba HISTORICO --------------------------------------------------------
// "nome (tipo)" ou so o tipo, se o aparelho nao disse o nome.
static void descricao(const char* nome, tab5_lan_tipo_t tipo, char* out, size_t n)
{
  if (nome[0]) { snprintf(out, n, "%s (%s)", nome, tab5_lan_tipo_nome(tipo)); }
  else         { snprintf(out, n, "%s", tab5_lan_tipo_nome(tipo)); }
}

static void montar_historico(void)
{
  s_b_h.n = 0;
  char b[96], d[96];

  item_texto(&s_b_h, IT_TITULO, tr("Desde a análise anterior"), "");
  if (!s_est.tem_analise) {
    item_texto(&s_b_h, IT_NOTA, tr("Ainda sem análise nesta sessão."), "");
  } else if (!s_est.tem_anterior) {
    item_texto(&s_b_h, IT_NOTA, tr("Primeira análise desta rede: nada para comparar."), "");
  } else {
    snprintf(b, sizeof(b), tr("Novos (%d)"), s_est.n_novos);
    item_texto(&s_b_h, IT_TITULO, b, "");
    for (int i = 0; i < s_n_ap; ++i) {
      if (!(s_ap[i].flags & LAN_F_NOVO)) { continue; }
      descricao(s_ap[i].nome, s_ap[i].tipo, d, sizeof(d));
      item_texto(&s_b_h, IT_CAMPO, s_ap[i].ip, d);
    }
    if (s_est.n_novos == 0) { item_texto(&s_b_h, IT_NOTA, tr("Nenhum."), ""); }

    snprintf(b, sizeof(b), tr("Sumiram (%d)"), s_est.n_sumidos);
    item_texto(&s_b_h, IT_TITULO, b, "");
    for (int i = 0; i < s_n_sum; ++i) {
      descricao(s_sum[i].nome, s_sum[i].tipo, d, sizeof(d));
      item_texto(&s_b_h, IT_CAMPO, s_sum[i].ip, d);
    }
    if (s_est.n_sumidos == 0) { item_texto(&s_b_h, IT_NOTA, tr("Nenhum."), ""); }
    else if (s_est.n_sumidos > s_n_sum) {
      snprintf(b, sizeof(b), tr("+%d mais não listados"), s_est.n_sumidos - s_n_sum);
      item_texto(&s_b_h, IT_NOTA, b, "");
    }

    snprintf(b, sizeof(b), tr("Mudaram de IP (%d)"), s_est.n_mudou_ip);
    item_texto(&s_b_h, IT_TITULO, b, "");
    for (int i = 0; i < s_n_ap; ++i) {
      if (!(s_ap[i].flags & LAN_F_MUDOU_IP)) { continue; }
      snprintf(d, sizeof(d), tr("%s  (antes %s)"), s_ap[i].nome[0] ? s_ap[i].nome : tab5_lan_tipo_nome(s_ap[i].tipo), s_ap[i].ip_antes);
      item_texto(&s_b_h, IT_CAMPO, s_ap[i].ip, d);
    }
    if (s_est.n_mudou_ip == 0) { item_texto(&s_b_h, IT_NOTA, tr("Nenhum."), ""); }
  }

  item_texto(&s_b_h, IT_TITULO, tr("Redes analisadas"), "");
  if (s_n_arq < 0) {
    item_texto(&s_b_h, IT_NOTA, tr("Ainda não leu o cartão."), "");
  } else if (s_n_arq == 0) {
    item_texto(&s_b_h, IT_NOTA, tr("Nenhuma rede salva."), "");
  } else {
    for (int i = 0; i < s_n_arq; ++i) {
      char data[24];
      texto_data(s_arq[i].quando, data, sizeof(data));
      snprintf(d, sizeof(d), tr("%d aparelhos"), s_arq[i].n);
      if (data[0]) { snprintf(b, sizeof(b), "%s  ·  %s", data, d); } else { snprintf(b, sizeof(b), "%s", d); }
      if (s_arq[i].novos >= 0) {
        snprintf(d, sizeof(d), "  ·  +%d / -%d", s_arq[i].novos, s_arq[i].sumidos);
        strncat(b, d, sizeof(b) - strlen(b) - 1);
      }
      item_texto(&s_b_h, IT_CAMPO, s_arq[i].ssid[0] ? s_arq[i].ssid : "-", b);
    }
  }
}

// O botao de acao (Verificar portas / Testar qualidade) vale quando ha analise
// pronta desta rede e nenhuma acao esta rodando.
static bool acao_liberada(void)
{
  return s_est.tem_analise && s_est.fase != LAN_ANALISANDO;
}

// Compara a versao do servico e copia so quando andou. Devolve true se mudou.
static bool atualizar_dados(void)
{
  const tab5_lan_fase_t fase_ant = s_est.fase;
  tab5_lan_estado(&s_est);
  const uint32_t v = tab5_lan_versao();
  if (v == s_versao && s_est.fase == fase_ant) { return false; }
  s_versao = v;
  s_tem_res = tab5_lan_resumo(&s_res);
  s_n_ap = tab5_lan_aparelhos(s_ap, TAB5_LAN_APARELHOS_MAX);
  s_n_viz = tab5_lan_vizinhas(s_viz, TAB5_WIFI_MAX_VIZINHAS);
  s_tem_q = s_est.tem_qualidade && tab5_lan_qualidade(&s_q);
  s_n_sum = tab5_lan_sumidos(s_sum, TAB5_LAN_SUMIDOS_MAX);
  s_n_arq = tab5_lan_arquivos_memoria(s_arq, TAB5_LAN_ARQUIVOS_MAX);   // da memoria: nao bloqueia
  montar_resumo();
  montar_qualidade();
  montar_historico();
  lista_itens_mudaram(&s_l_res, s_b_res.n);
  lista_itens_mudaram(&s_l_ap, s_n_ap);
  lista_itens_mudaram(&s_l_q, s_b_q.n);
  lista_itens_mudaram(&s_l_h, s_b_h.n);
  return true;
}

// ---- as listas de itens (RESUMO, QUALIDADE, HISTORICO) -----------------------------------
// ctx = o bloco_t da aba.
static int itens_altura(int i, void* ctx)
{
  const bloco_t* b = (const bloco_t*)ctx;
  if (i < 0 || i >= b->n) { return 0; }
  switch (b->it[i].tipo) {
    case IT_TITULO: return 60;
    case IT_AVISO:
    case IT_RESUMO: return 92;
    case IT_CANAIS: return 270;
    case IT_NOTA:   return 56;
    default:        return 44;
  }
}

// As barras por canal 1 a 13: quantas redes ha em cada um; o da rede atual em destaque.
static void desenhar_canais(lgfx::LovyanGFX& d, int x0, int y, int largura)
{
  int cont[14] = { 0 };
  int maximo = 1;
  for (int i = 0; i < s_n_viz; ++i) {
    const int c = s_viz[i].canal;
    if (c >= 1 && c <= 13) { if (++cont[c] > maximo) { maximo = cont[c]; } }
  }
  const int area_l = largura - 2 * M - 8;
  const int col = area_l / 13;
  const int ini = x0 + M + (area_l - col * 13) / 2;
  const int base = y + 220, altmax = 170;
  for (int c = 1; c <= 13; ++c) {
    const int cx = ini + (c - 1) * col + col / 2;
    const bool atual = (c == (int)s_res.canal);
    const uint16_t cor = atual ? (uint16_t)TEMA_DESTAQUE : (uint16_t)TEMA_INFO;
    const int n = cont[c];
    int h = n * altmax / maximo;
    if (n > 0 && h < 4) { h = 4; }
    if (n > 0) {
      d.fillRoundRect(cx - col / 2 + 4, base - h, col - 8, h, 4, cor);
      char t[8];
      snprintf(t, sizeof(t), "%d", n);
      tab5_escrever(d, t, cx, base - h - 14, 20, atual, atual ? (uint16_t)TEMA_DESTAQUE : (uint16_t)TEMA_TEXTO_2, TEMA_FUNDO, middle_center);
    } else {
      d.fillRect(cx - col / 2 + 4, base - 2, col - 8, 2, TEMA_LINHA);
    }
    char t[8];
    snprintf(t, sizeof(t), "%d", c);
    tab5_escrever(d, t, cx, base + 24, 20, atual, atual ? (uint16_t)TEMA_DESTAQUE : (uint16_t)TEMA_TEXTO_3, TEMA_FUNDO, middle_center);
  }
}

static void itens_desenhar(lgfx::LovyanGFX& d, int i, int x0, int y, int largura, void* ctx)
{
  const bloco_t* b = (const bloco_t*)ctx;
  if (i < 0 || i >= b->n) { return; }
  const item_t& it = b->it[i];
  const int h = itens_altura(i, ctx);
  d.fillRect(x0, y, largura, h, TEMA_FUNDO);
  const int max_l = largura - 2 * M - 8;
  switch (it.tipo) {
    case IT_TITULO:
      tab5_escrever(d, it.rot, x0 + M, y + 36, TEMA_LETRA_SUBTITULO, true, TEMA_TEXTO, TEMA_FUNDO, middle_left, max_l);
      break;
    case IT_CAMPO: {
      const int lab = largura * 3 / 10;
      tab5_escrever(d, it.rot, x0 + M, y + 22, 22, false, TEMA_TEXTO_2, TEMA_FUNDO, middle_left, lab - 8);
      tab5_escrever(d, it.val, x0 + M + lab, y + 22, 26, false, TEMA_TEXTO, TEMA_FUNDO, middle_left, max_l - lab);
      break;
    }
    case IT_AVISO:
      d.fillRoundRect(x0 + M, y + 6, largura - 2 * M - 8, h - 12, TEMA_RAIO_M, TEMA_SUPERFICIE);
      tab5_escrever(d, it.rot, x0 + M + 16, y + 32, 24, true, TEMA_ALERTA, TEMA_SUPERFICIE, middle_left, max_l - 32);
      tab5_escrever(d, it.val, x0 + M + 16, y + 62, 22, false, TEMA_TEXTO_2, TEMA_SUPERFICIE, middle_left, max_l - 32);
      break;
    case IT_RESUMO: {
      // A linha-resumo da qualidade: a cor diz bom (verde), ok (amarelo) ou ruim (vermelho).
      const uint16_t cor = it.nivel == 0 ? (uint16_t)TEMA_SUCESSO : (it.nivel == 1 ? (uint16_t)TEMA_ALERTA : (uint16_t)TEMA_PERIGO);
      d.fillRoundRect(x0 + M, y + 6, largura - 2 * M - 8, h - 12, TEMA_RAIO_M, TEMA_SUPERFICIE);
      tab5_escrever(d, it.rot, x0 + M + 16, y + 32, 28, true, cor, TEMA_SUPERFICIE, middle_left, max_l - 32);
      tab5_escrever(d, it.val, x0 + M + 16, y + 64, 22, false, TEMA_TEXTO_2, TEMA_SUPERFICIE, middle_left, max_l - 32);
      break;
    }
    case IT_CANAIS:
      desenhar_canais(d, x0, y, largura);
      break;
    default:
      tab5_escrever(d, it.rot, x0 + M, y + 28, 20, false, TEMA_TEXTO_3, TEMA_FUNDO, middle_left, max_l);
      break;
  }
}

// ---- a lista dos APARELHOS -------------------------------------------------------------
// As portas abertas do aparelho so valem se foram verificadas.
static bool tem_portas(const tab5_lan_aparelho_t& p)
{
  return (p.flags & LAN_F_PORTAS) && p.portas != 0;
}

static bool tem_telnet(const tab5_lan_aparelho_t& p)
{
  if (!(p.flags & LAN_F_PORTAS)) { return false; }
  for (int k = 0; k < TAB5_LAN_N_PORTAS; ++k) {
    if (TAB5_LAN_PORTAS[k] == 23 && (p.portas & (1u << k))) { return true; }
  }
  return false;
}

// "22, 80, 443" e, depois, o detalhe do aparelho (modelo ou banner), se houver.
static void texto_portas(const tab5_lan_aparelho_t& p, char* out, size_t n)
{
  size_t k = 0;
  out[0] = '\0';
  if (tem_portas(p)) {
    for (int b = 0; b < TAB5_LAN_N_PORTAS; ++b) {
      if (p.portas & (1u << b)) { k += snprintf(out + k, n - k, "%s%u", k ? ", " : "", (unsigned)TAB5_LAN_PORTAS[b]); }
      if (k >= n) { k = n - 1; break; }
    }
  }
  if (p.detalhe[0]) { snprintf(out + k, n - k, "%s%s", k ? "  ·  " : "", p.detalhe); }
}

// Quantas linhas a mais o aparelho tem: portas/detalhe, "mudou de IP" e telnet.
static int ap_extras(const tab5_lan_aparelho_t& p)
{
  return (tem_portas(p) || p.detalhe[0] ? 1 : 0) + ((p.flags & LAN_F_MUDOU_IP) ? 1 : 0) + (tem_telnet(p) ? 1 : 0);
}

static int ap_altura(int i, void*)
{
  if (i < 0 || i >= s_n_ap) { return 0; }
  return AP_LIN_A + AP_EXTRA_A * ap_extras(s_ap[i]);
}

static void ap_desenhar(lgfx::LovyanGFX& d, int i, int x0, int y, int largura, void*)
{
  if (i < 0 || i >= s_n_ap) { return; }
  const tab5_lan_aparelho_t& p = s_ap[i];
  const int alt = ap_altura(i, nullptr);
  const bool este = (p.flags & LAN_F_ESTE) != 0;
  const bool gw   = (p.flags & LAN_F_GATEWAY) != 0;
  const bool marcado = este || gw;
  const uint16_t fundo = marcado ? (uint16_t)TEMA_SUPERFICIE : (uint16_t)TEMA_FUNDO;
  d.fillRect(x0, y, largura, alt, TEMA_FUNDO);
  if (marcado) { d.fillRoundRect(x0 + 8, y + 4, largura - 24, alt - 8, TEMA_RAIO_M, TEMA_SUPERFICIE); }
  else         { d.fillRect(x0 + M, y + alt - 1, largura - 2 * M - 8, 1, TEMA_LINHA); }

  const int dir = x0 + largura - M - 8;    // borda direita do texto (a barra de rolagem fica fora)
  const int rot_l = 190;                   // largura reservada ao rotulo do tipo
  const uint16_t cor_nome = este ? (uint16_t)TEMA_DESTAQUE : (gw ? (uint16_t)TEMA_INFO : (uint16_t)TEMA_TEXTO);

  // Linha 1: o nome (ou o IP, se nao disse), a marca NOVO e o tipo no canto.
  const bool tem_nome = p.nome[0] != '\0';
  const bool novo = (p.flags & LAN_F_NOVO) != 0;
  const int chip_l = novo ? 92 : 0;        // a marca NOVO toma o canto; o tipo passa para a esquerda dela
  if (novo) {
    d.fillRoundRect(dir - 80, y + 14, 80, 32, 16, TEMA_DESTAQUE);
    tab5_escrever(d, tr("NOVO"), dir - 40, y + 30, 20, true, TEMA_SOBRE_DESTAQUE, TEMA_DESTAQUE, middle_center, 72);
  }
  tab5_escrever(d, tem_nome ? p.nome : p.ip, x0 + M, y + 30, 28, true, cor_nome, fundo, middle_left, dir - (x0 + M) - rot_l - chip_l - 12);
  tab5_escrever(d, tab5_lan_tipo_nome(p.tipo), dir - chip_l, y + 30, 22, false, TEMA_TEXTO_2, fundo, middle_right, rot_l);

  // Linha 2: "IP · fabricante ou MAC privado · MAC" (sem o IP se ele ja e o titulo).
  char mac[18], linha[120];
  texto_mac(p.mac, mac, sizeof(mac));
  const char* fab = p.fabricante[0] ? p.fabricante : ((p.flags & LAN_F_MAC_PRIVADO) ? tr("MAC privado") : "");
  linha[0] = '\0';
  size_t k = 0;
  if (tem_nome) { k += snprintf(linha + k, sizeof(linha) - k, "%s", p.ip); }
  if (fab[0])   { k += snprintf(linha + k, sizeof(linha) - k, "%s%s", k ? "  ·  " : "", fab); }
  snprintf(linha + k, sizeof(linha) - k, "%s%s", k ? "  ·  " : "", mac);
  tab5_escrever(d, linha, x0 + M, y + 64, 20, false, TEMA_TEXTO_3, fundo, middle_left, dir - (x0 + M));

  // Linhas extras, suaves: portas e detalhe, "mudou de IP" e o aviso do telnet.
  int ly = y + 64 + AP_EXTRA_A;            // logo abaixo da linha 2 (centro dela em y + 64)
  char extra[200];
  texto_portas(p, extra, sizeof(extra));
  if (extra[0]) {
    tab5_escrever(d, extra, x0 + M, ly, 20, false, TEMA_TEXTO_3, fundo, middle_left, dir - (x0 + M));
    ly += AP_EXTRA_A;
  }
  if (p.flags & LAN_F_MUDOU_IP) {
    snprintf(extra, sizeof(extra), tr("mudou de IP (antes %s)"), p.ip_antes);
    tab5_escrever(d, extra, x0 + M, ly, 20, false, TEMA_ALERTA, fundo, middle_left, dir - (x0 + M));
    ly += AP_EXTRA_A;
  }
  if (tem_telnet(p)) {
    tab5_escrever(d, tr("telnet aberto (inseguro)"), x0 + M, ly, 20, true, TEMA_PERIGO, fundo, middle_left, dir - (x0 + M));
  }
}

// ---- o topo: botao, barra de progresso e fase ----------------------------------------------
static void desenhar_topo(lgfx::LovyanGFX& d, const area_t& a, const char* txt)
{
  const bool roda = s_est.fase == LAN_ANALISANDO;
  if (roda) { tab5_botao(d, a.x + M, a.y + BTN_Y, BTN_L, BTN_A, tr("Cancelar"), TEMA_SUPERFICIE_ALTA, TEMA_TEXTO, 2); }
  else      { tab5_botao(d, a.x + M, a.y + BTN_Y, BTN_L, BTN_A, tr("Analisar"), TEMA_DESTAQUE, TEMA_SOBRE_DESTAQUE, 2); }

  const int bx = a.x + M + BTN_L + 20, bw = a.largura - (M + BTN_L + 20) - M;
  const int by = a.y + BTN_Y + 6;
  d.fillRoundRect(bx, by, bw, 12, 6, TEMA_SUPERFICIE_ALTA);
  int f = bw * (s_est.pct > 100 ? 100 : s_est.pct) / 100;
  if (s_est.fase == LAN_PRONTA) { f = bw; }
  if (f > 0) { d.fillRoundRect(bx, by, f < 12 ? 12 : f, 12, 6, TEMA_DESTAQUE); }
  d.fillRect(bx, by + 18, bw, 32, TEMA_FUNDO);
  const uint16_t cor = s_est.fase == LAN_ERRO ? (uint16_t)TEMA_PERIGO : (uint16_t)TEMA_TEXTO_2;
  tab5_escrever(d, txt, bx, by + 34, 24, false, cor, TEMA_FUNDO, middle_left, bw);
}

static const char* nome_aba(int i)
{
  static const char* const NOMES[ABA_N] = { N_("Resumo"), N_("Aparelhos"), N_("Topologia"), N_("Qualidade"), N_("Histórico") };
  return tr(NOMES[i]);
}

static void desenhar_abas(lgfx::LovyanGFX& d, const area_t& a)
{
  for (int i = 0; i < ABA_N; ++i) {
    int x, w;
    aba_geo(a, i, &x, &w);
    const bool sel = (int)s_aba == i;
    if (sel) { d.fillRoundRect(a.x + x, a.y + ABAS_Y, w, ABAS_A, ABAS_A / 2, TEMA_DESTAQUE); }
    else     { d.fillRoundRect(a.x + x, a.y + ABAS_Y, w, ABAS_A, ABAS_A / 2, TEMA_FUNDO);
               d.drawRoundRect(a.x + x, a.y + ABAS_Y, w, ABAS_A, ABAS_A / 2, TEMA_LINHA); }
    tab5_escrever(d, nome_aba(i), a.x + x + w / 2, a.y + ABAS_Y + ABAS_A / 2, 22, true,
                  sel ? (uint16_t)TEMA_SOBRE_DESTAQUE : (uint16_t)TEMA_TEXTO,
                  sel ? (uint16_t)TEMA_DESTAQUE : (uint16_t)TEMA_FUNDO, middle_center, w - 8);
  }
}

// ---- mensagens (sem dados, fase 2) ----------------------------------------------------------
// O que a pessoa le antes da primeira analise.
static void desenhar_explicacao(lgfx::LovyanGFX& d, const area_t& a)
{
  static const char* const LINHAS[] = {
    N_("A análise olha a rede Wi-Fi em que o Tab5 está:"),
    N_("o resumo (IP, gateway, DNS), as redes em volta,"),
    N_("os aparelhos (IP, MAC, fabricante, nome e tipo)"),
    N_("e o mapa da rede. Leva de 20 a 40 segundos."),
    N_("O relatório fica guardado no cartão, se houver."),
  };
  const int cx = a.x + a.largura / 2;
  int y = a.y + CONT_Y + 90;
  tab5_escrever(d, tr("Analisar a rede"), cx, y, TEMA_LETRA_TITULO, true, TEMA_TEXTO, TEMA_FUNDO, middle_center, a.largura - 2 * M);
  y += 64;
  for (size_t i = 0; i < sizeof(LINHAS) / sizeof(LINHAS[0]); ++i) {
    tab5_escrever(d, tr(LINHAS[i]), cx, y, 24, false, TEMA_TEXTO_2, TEMA_FUNDO, middle_center, a.largura - 2 * M);
    y += 40;
  }
}

// Sem dados nesta aba: a explicacao, ou o que esta acontecendo.
static void desenhar_vazio(lgfx::LovyanGFX& d, const area_t& a)
{
  switch (s_est.fase) {
    case LAN_PARADA:
      desenhar_explicacao(d, a);
      break;
    case LAN_ANALISANDO:
      tab5_escrever(d, tr("Analisando..."), a.x + a.largura / 2, a.y + CONT_Y + 120, 30, false, TEMA_TEXTO_2, TEMA_FUNDO, middle_center, a.largura - 2 * M);
      break;
    case LAN_ERRO:
      tab5_escrever(d, s_est.erro, a.x + a.largura / 2, a.y + CONT_Y + 120, 28, false, TEMA_PERIGO, TEMA_FUNDO, middle_center, a.largura - 2 * M);
      break;
    default:
      tab5_escrever(d, tr("Nada encontrado ainda."), a.x + a.largura / 2, a.y + CONT_Y + 120, 30, false, TEMA_TEXTO_2, TEMA_FUNDO, middle_center, a.largura - 2 * M);
      break;
  }
}

// ---- os botoes de acao (Verificar portas / Testar qualidade) ----------------------------------
// Qual acao a aba atual oferece (nenhuma no Resumo, na Topologia e no Historico).
static conf_t acao_da_aba(void)
{
  if (s_aba == ABA_APARELHOS) { return CONF_PORTAS; }
  if (s_aba == ABA_QUALIDADE) { return CONF_QUALIDADE; }
  return CONF_NENHUMA;
}

// O aviso do 1o toque esta na tela, nesta aba?
static bool confirmando_aqui(void)
{
  return s_conf != CONF_NENHUMA && s_conf == acao_da_aba();
}

// O prazo de 3 s acabou, ou a acao deixou de ser possivel: volta ao normal.
static void conferir_prazo(void)
{
  if (s_conf != CONF_NENHUMA && (esp_timer_get_time() > s_conf_ate || !acao_liberada())) {
    s_conf = CONF_NENHUMA;
  }
}

// O botao e, ao lado, o que falta fazer ou quando foi feito pela ultima vez.
static void desenhar_barra_acao(lgfx::LovyanGFX& d, const area_t& a)
{
  const conf_t acao = acao_da_aba();
  if (acao == CONF_NENHUMA) { return; }
  const bool lib = acao_liberada();
  const bool conf = confirmando_aqui();
  const int y = a.y + CONT_Y;
  d.fillRect(a.x, y, a.largura, BAR_A, TEMA_FUNDO);

  const char* rot = conf ? tr("Confirmar") : (acao == CONF_PORTAS ? tr("Verificar portas") : tr("Testar qualidade"));
  if (!lib)      { tab5_botao(d, a.x + M, y, BTN2_L, BAR_A - 8, rot, TEMA_SUPERFICIE_ALTA, TEMA_TEXTO_3, 2); }
  else if (conf) { tab5_botao(d, a.x + M, y, BTN2_L, BAR_A - 8, rot, TEMA_ALERTA, TEMA_FUNDO, 2); }
  else           { tab5_botao(d, a.x + M, y, BTN2_L, BAR_A - 8, rot, TEMA_DESTAQUE, TEMA_SOBRE_DESTAQUE, 2); }

  // O texto ao lado do botao.
  char t[64] = "";
  if (!s_est.tem_analise) {
    snprintf(t, sizeof(t), "%s", tr("Analise a rede primeiro"));
  } else if (acao == CONF_PORTAS) {
    if (s_est.portas_quando == 0) { snprintf(t, sizeof(t), "%s", tr("Portas ainda não verificadas")); }
    else {
      char data[24];
      texto_data(s_est.portas_quando, data, sizeof(data));
      snprintf(t, sizeof(t), tr("Portas verificadas%s%s"), data[0] ? " " : "", data);
    }
  } else if (!s_tem_q) {
    snprintf(t, sizeof(t), "%s", tr("Qualidade ainda não testada"));
  }
  const int tx = a.x + M + BTN2_L + 20;
  tab5_escrever(d, t, tx, y + (BAR_A - 8) / 2, 20, false, TEMA_TEXTO_3, TEMA_FUNDO, middle_left, a.x + a.largura - M - tx);
}

// O aviso do desenho, no lugar da lista, enquanto espera o 2o toque.
static void desenhar_aviso_acao(lgfx::LovyanGFX& d, const area_t& a)
{
  static const char* const PORTAS[] = {
    N_("Verificar portas abre conexões em 24 portas"),
    N_("de cada aparelho (cerca de 1 minuto)."),
    N_("Em rede de empresa isso pode disparar"),
    N_("um alarme de segurança. Só faça em rede"),
    N_("sua ou com permissão."),
  };
  static const char* const QUALIDADE[] = {
    N_("O teste de qualidade usa até ~20 MB da"),
    N_("sua internet (velocidade) e leva cerca"),
    N_("de 30 segundos."),
  };
  const bool portas = s_conf == CONF_PORTAS;
  const char* const* linhas = portas ? PORTAS : QUALIDADE;
  const int n = portas ? (int)(sizeof(PORTAS) / sizeof(PORTAS[0])) : (int)(sizeof(QUALIDADE) / sizeof(QUALIDADE[0]));
  const int cx = a.x + a.largura / 2;
  int y = a.y + CONT_Y + BAR_A + 50;
  tab5_escrever(d, tr("Atenção"), cx, y, TEMA_LETRA_SUBTITULO, true, TEMA_ALERTA, TEMA_FUNDO, middle_center, a.largura - 2 * M);
  y += 56;
  for (int i = 0; i < n; ++i) {
    tab5_escrever(d, tr(linhas[i]), cx, y, 24, false, TEMA_TEXTO_2, TEMA_FUNDO, middle_center, a.largura - 2 * M);
    y += 38;
  }
  y += 16;
  tab5_escrever(d, tr("Toque em Confirmar em até 3 segundos."), cx, y, 22, false, TEMA_TEXTO_3, TEMA_FUNDO, middle_center, a.largura - 2 * M);
}

// Uma frase curta no meio da area da lista (aba sem dados).
static void desenhar_frase(lgfx::LovyanGFX& d, const area_t& a, const char* txt)
{
  tab5_escrever(d, txt, a.x + a.largura / 2, a.y + CONT_Y + BAR_A + 100, 28, false, TEMA_TEXTO_2, TEMA_FUNDO, middle_center, a.largura - 2 * M);
}

// ---- a TOPOLOGIA -----------------------------------------------------------------------------
// Um bloco de aparelhos do mesmo tipo: o nome do tipo, a contagem e alguns nomes.
static void bloco_tipo(lgfx::LovyanGFX& d, int x, int y, int w, int h, tab5_lan_tipo_t t, int n)
{
  d.fillRoundRect(x, y, w, h, TEMA_RAIO_M, TEMA_SUPERFICIE);
  d.drawRoundRect(x, y, w, h, TEMA_RAIO_M, TEMA_LINHA);
  char c[8];
  snprintf(c, sizeof(c), "%d", n);
  tab5_escrever(d, c, x + w - 16, y + 24, 28, true, TEMA_DESTAQUE, TEMA_SUPERFICIE, middle_right, 64);
  tab5_escrever(d, tab5_lan_tipo_nome(t), x + 16, y + 24, 24, true, TEMA_TEXTO, TEMA_SUPERFICIE, middle_left, w - 100);
  // Quantas linhas de nome cabem (0 a 3); se nao couberem todos, a ultima vira "+N mais".
  int linhas = (h - 44) / 24;
  if (linhas > 3) { linhas = 3; }
  int mostrados = 0, ly = y + 52;
  for (int i = 0; i < s_n_ap && linhas > 0; ++i) {
    if (s_ap[i].tipo != t || (s_ap[i].flags & (LAN_F_GATEWAY | LAN_F_ESTE))) { continue; }
    const int faltam = n - mostrados;
    if (linhas == 1 && faltam > 1) {
      char r[24];
      snprintf(r, sizeof(r), tr("+%d mais"), faltam);
      tab5_escrever(d, r, x + 16, ly, 20, false, TEMA_TEXTO_3, TEMA_SUPERFICIE, middle_left, w - 32);
      mostrados = n;
      break;
    }
    tab5_escrever(d, s_ap[i].nome[0] ? s_ap[i].nome : s_ap[i].ip, x + 16, ly, 20, false, TEMA_TEXTO_2, TEMA_SUPERFICIE, middle_left, w - 32);
    ++mostrados;
    --linhas;
    ly += 24;
  }
}

static void desenhar_topologia(lgfx::LovyanGFX& d, const area_t& a)
{
  const int cx = a.x + a.largura / 2;
  int y = a.y + CONT_Y + 8;

  // Internet (com o IP publico) e o roteador, no centro; o Tab5 ao lado do roteador.
  const int in_l = 300, in_a = 72, ro_l = 260, ro_a = 72;
  d.fillRoundRect(cx - in_l / 2, y, in_l, in_a, TEMA_RAIO_G, TEMA_SUPERFICIE);
  d.drawRoundRect(cx - in_l / 2, y, in_l, in_a, TEMA_RAIO_G, TEMA_LINHA);
  tab5_escrever(d, tr("Internet"), cx, y + 26, 26, true, TEMA_TEXTO, TEMA_SUPERFICIE, middle_center, in_l - 24);
  tab5_escrever(d, s_res.ip_publico[0] ? s_res.ip_publico : "-", cx, y + 54, 22, false, TEMA_TEXTO_2, TEMA_SUPERFICIE, middle_center, in_l - 24);
  const int ro_y = y + in_a + 24;
  d.fillRect(cx - 1, y + in_a, 3, 24, TEMA_LINHA);

  const int tx = cx + ro_l / 2 + 28, tl = a.x + a.largura - M - tx;
  const int tronco = a.x + M / 2;                   // a linha vertical do lado esquerdo
  const int g_y = ro_y + ro_a + 24;                 // onde a grade de blocos comeca

  // Os blocos por tipo (sem o gateway e sem o Tab5, que ja tem caixa propria).
  int cont[LAN_TIPO_N] = { 0 };
  for (int i = 0; i < s_n_ap; ++i) {
    if (s_ap[i].flags & (LAN_F_GATEWAY | LAN_F_ESTE)) { continue; }
    if ((unsigned)s_ap[i].tipo < LAN_TIPO_N) { ++cont[s_ap[i].tipo]; }
  }
  int tipos[LAN_TIPO_N], n_tipos = 0;
  for (int t = 0; t < LAN_TIPO_N; ++t) { if (cont[t] > 0) { tipos[n_tipos++] = t; } }

  const int cols = a.largura > a.altura ? 4 : 2;
  const int folga = 16;
  const int bw = (a.largura - 2 * M - (cols - 1) * folga) / cols;
  const int linhas = (n_tipos + cols - 1) / cols;
  int rh = linhas > 0 ? (a.y + a.altura - g_y - 8) / linhas : 0;
  if (rh > 130) { rh = 130; }
  const int bh = rh - 12;

  // Roteador: caixa, e a linha que desce pelo tronco ate a ultima fileira.
  const int ro_cy = ro_y + ro_a / 2;
  if (linhas > 0 && bh >= 40) {
    const int ult_cy = g_y + (linhas - 1) * rh + bh / 2;
    d.fillRect(tronco, ro_cy, cx - ro_l / 2 - tronco, 3, TEMA_LINHA);
    d.fillRect(tronco, ro_cy, 3, ult_cy - ro_cy + 3, TEMA_LINHA);
    // Uma linha por fileira, por tras dos blocos (que a cobrem e deixam so as folgas).
    for (int r = 0; r < linhas; ++r) {
      const int n_na_linha = (n_tipos - r * cols) < cols ? (n_tipos - r * cols) : cols;
      const int fim = a.x + M + n_na_linha * bw + (n_na_linha - 1) * folga;
      d.fillRect(tronco, g_y + r * rh + bh / 2, fim - tronco, 3, TEMA_LINHA);
    }
  } else {
    d.fillRect(tronco, ro_cy, cx - ro_l / 2 - tronco, 3, TEMA_LINHA);
  }
  d.fillRoundRect(cx - ro_l / 2, ro_y, ro_l, ro_a, TEMA_RAIO_G, TEMA_SUPERFICIE_ALTA);
  d.drawRoundRect(cx - ro_l / 2, ro_y, ro_l, ro_a, TEMA_RAIO_G, TEMA_LINHA);
  tab5_escrever(d, tr("Roteador"), cx, ro_y + 26, 26, true, TEMA_TEXTO, TEMA_SUPERFICIE_ALTA, middle_center, ro_l - 24);
  tab5_escrever(d, s_res.gateway, cx, ro_y + 54, 22, false, TEMA_TEXTO_2, TEMA_SUPERFICIE_ALTA, middle_center, ro_l - 24);

  // Este Tab5, destacado, ligado ao roteador.
  if (tl >= 120) {
    d.fillRect(cx + ro_l / 2, ro_cy, 28, 3, TEMA_DESTAQUE);
    d.fillRoundRect(tx, ro_y, tl, ro_a, TEMA_RAIO_G, TEMA_SUPERFICIE);
    for (int k = 0; k < 3; ++k) { d.drawRoundRect(tx + k, ro_y + k, tl - 2 * k, ro_a - 2 * k, TEMA_RAIO_G - k, TEMA_DESTAQUE); }
    tab5_escrever(d, tr("Este Tab5"), tx + tl / 2, ro_y + 26, 24, true, TEMA_DESTAQUE, TEMA_SUPERFICIE, middle_center, tl - 16);
    tab5_escrever(d, s_res.ip, tx + tl / 2, ro_y + 54, 20, false, TEMA_TEXTO_2, TEMA_SUPERFICIE, middle_center, tl - 16);
  }

  if (n_tipos == 0) {
    tab5_escrever(d, tr("Nenhum outro aparelho achado."), cx, g_y + 40, 26, false, TEMA_TEXTO_3, TEMA_FUNDO, middle_center, a.largura - 2 * M);
    return;
  }
  if (bh < 40) { return; }   // area pequena demais para os blocos
  for (int k = 0; k < n_tipos; ++k) {
    const int c = k % cols, r = k / cols;
    bloco_tipo(d, a.x + M + c * (bw + folga), g_y + r * rh, bw, bh, (tab5_lan_tipo_t)tipos[k], cont[tipos[k]]);
  }
}

// ---- desenhar ------------------------------------------------------------------------------------
// O "formato" da pagina de agora: se mudou desde a ultima passada, o conteudo
// se refaz por inteiro, em vez de remendar o que ficou por tras.
static uint32_t assinatura_pagina(void)
{
  uint32_t classe = 0;
  // O estado do botao de acao (Aparelhos e Qualidade): liberado ou nao, e se
  // esta esperando o 2o toque. Mudou, a pagina se refaz.
  const uint32_t botao = (acao_liberada() ? 1u : 0u) | (confirmando_aqui() ? 2u : 0u) | (s_est.tem_analise ? 4u : 0u);
  switch (s_aba) {
    case ABA_RESUMO:    classe = s_tem_res ? 1 : 2 + (uint32_t)s_est.fase; break;
    case ABA_APARELHOS: classe = (s_n_ap > 0 ? 1 : 2 + (uint32_t)s_est.fase) | botao << 8; break;
    case ABA_TOPOLOGIA: classe = (s_tem_res ? 1u : 0u) | (uint32_t)s_est.fase << 1 | (s_versao & 0xFFFF) << 8; break;
    case ABA_QUALIDADE: classe = (s_tem_q ? 1u : 0u) | botao << 8; break;
    case ABA_HISTORICO: classe = 1; break;
    default:            break;
  }
  return classe ^ ((uint32_t)s_aba << 28);
}

static void trocar_aba(aba_t nova)
{
  if (nova == s_aba) { return; }
  s_aba = nova;
  s_conf = CONF_NENHUMA;   // trocar de aba desfaz o aviso pendente
  lista_esconder(&s_l_res);
  lista_esconder(&s_l_ap);
  lista_esconder(&s_l_q);
  lista_esconder(&s_l_h);
  pintura_pedir(&s_p);
  sistema_pedir_redesenho_completo();
}

static void desenhar_pagina(lgfx::LovyanGFX& d, const area_t& a)
{
  atualizar_dados();
  conferir_prazo();
  pintura_iniciar(&s_p);
  const bool tudo = pintura_completa(&s_p);

  // O topo: so quando o botao, a barra ou o texto da fase mudaram.
  char txt[96];
  texto_fase(s_est, txt, sizeof(txt));
  const bool m1 = pintura_mudou_i(&s_p, &s_ult_fase, (int)s_est.fase);
  const bool m2 = pintura_mudou_i(&s_p, &s_ult_pct, (int)s_est.pct);
  const bool m3 = pintura_mudou_s(&s_p, s_ult_txt, sizeof(s_ult_txt), txt);
  if (m1 || m2 || m3) { desenhar_topo(d, a, txt); }
  if (tudo) {
    tab5_escrever(d, tr("Analise só redes suas ou com permissão."), a.x + M, a.y + AVISO_Y, 20, false, TEMA_TEXTO_3, TEMA_FUNDO, middle_left, a.largura - 2 * M);
    desenhar_abas(d, a);
  }

  const uint32_t sig = assinatura_pagina();
  const bool refazer = tudo || sig != s_pag_sig;
  s_pag_sig = sig;
  if (refazer && !tudo) { tab5_tela_limpar(a.x, a.y + CONT_Y, a.largura, a.altura - CONT_Y, TEMA_FUNDO); }

  const area_t janela = { a.x, a.y + CONT_Y, a.largura, a.altura - CONT_Y };
  // Nas abas com botao de acao, a lista fica abaixo da faixa do botao.
  const area_t janela_b = { a.x, a.y + CONT_Y + BAR_A, a.largura, a.altura - CONT_Y - BAR_A };
  if (refazer) { desenhar_barra_acao(d, a); }
  const bool aviso = confirmando_aqui();
  switch (s_aba) {
    case ABA_RESUMO:
      if (s_tem_res) { lista_desenhar(&s_l_res, d, janela, TEMA_FUNDO, refazer); }
      else           { lista_esconder(&s_l_res); if (refazer) { desenhar_vazio(d, a); } }
      break;
    case ABA_APARELHOS:
      if (aviso)           { lista_esconder(&s_l_ap); if (refazer) { desenhar_aviso_acao(d, a); } }
      else if (s_n_ap > 0) { lista_desenhar(&s_l_ap, d, janela_b, TEMA_FUNDO, refazer); }
      else                 { lista_esconder(&s_l_ap); if (refazer) { desenhar_vazio(d, a); } }
      break;
    case ABA_TOPOLOGIA:
      if (refazer) { if (s_tem_res) { desenhar_topologia(d, a); } else { desenhar_vazio(d, a); } }
      break;
    case ABA_QUALIDADE:
      if (aviso)        { lista_esconder(&s_l_q); if (refazer) { desenhar_aviso_acao(d, a); } }
      else if (s_tem_q) { lista_desenhar(&s_l_q, d, janela_b, TEMA_FUNDO, refazer); }
      else {
        lista_esconder(&s_l_q);
        if (refazer) {
          desenhar_frase(d, a, !s_est.tem_analise ? tr("Analise a rede primeiro.")
                               : (s_est.fase == LAN_ANALISANDO ? tr("Aguarde o fim da ação em andamento.")
                                                               : tr("Toque em Testar qualidade para medir.")));
        }
      }
      break;
    default:   // ABA_HISTORICO: sempre ha o que mostrar (ao menos as redes analisadas)
      lista_desenhar(&s_l_h, d, janela, TEMA_FUNDO, refazer);
      break;
  }
}

static void desenhar(lgfx::LovyanGFX& d, const area_t& a)
{
  const auto estilo = d.getTextStyle();
  desenhar_pagina(d, a);
  d.setTextStyle(estilo);
  tab5_fonte_corpo(d);
}

// ---- toque ----------------------------------------------------------------------------------------
// O toque no botao de acao: sem analise, so avisa; no 1o toque mostra o aviso; no
// 2o (dentro dos 3 s) pede a acao ao servico, que nao bloqueia.
static void toque_acao(conf_t acao)
{
  if (!acao_liberada()) {
    sistema_recado(s_est.tem_analise ? tr("Aguarde o fim da ação em andamento") : tr("Analise a rede primeiro"));
    return;
  }
  if (s_conf != acao || esp_timer_get_time() > s_conf_ate) {
    s_conf = acao;
    s_conf_ate = esp_timer_get_time() + CONF_US;
    sistema_pedir_redesenho();
    return;
  }
  s_conf = CONF_NENHUMA;
  const bool pediu = (acao == CONF_PORTAS) ? tab5_lan_verificar_portas() : tab5_lan_testar_qualidade();
  if (!pediu) {
    // O motivo (60 s desde a ultima, sem Wi-Fi...) vem em 'recusa' no estado do servico.
    tab5_lan_estado(&s_est);
    sistema_recado(s_est.recusa[0] ? s_est.recusa : tr("Não deu para pedir agora"));
  }
  sistema_pedir_redesenho();
}

static void ao_tocar(int x, int y)
{
  const area_t a = sistema_area();
  // O botao: analisar ou cancelar. O servico nao bloqueia, entao pode ser aqui.
  if (tab5_dentro(x, y, M, BTN_Y, BTN_L, BTN_A)) {
    if (s_est.fase == LAN_ANALISANDO) { tab5_lan_parar(); }
    else if (!tab5_lan_analisar())    { sistema_recado(tr("Não deu para analisar agora")); }
    sistema_pedir_redesenho();
    return;
  }
  // O botao de acao da aba (Verificar portas / Testar qualidade).
  const conf_t acao = acao_da_aba();
  if (acao != CONF_NENHUMA && tab5_dentro(x, y, M, CONT_Y, BTN2_L, BAR_A - 8)) {
    toque_acao(acao);
    return;
  }
  // As abas.
  if (y >= ABAS_Y && y < ABAS_Y + ABAS_A) {
    for (int i = 0; i < ABA_N; ++i) {
      int ax, aw;
      aba_geo(a, i, &ax, &aw);
      if (x >= ax && x < ax + aw) { trocar_aba((aba_t)i); }
    }
  }
}

static void ao_tocar_nivel(int x, int y, bool pressionado)
{
  lista_t* l = nullptr;
  switch (s_aba) {
    case ABA_RESUMO:    l = &s_l_res; break;
    case ABA_APARELHOS: l = confirmando_aqui() ? nullptr : &s_l_ap; break;
    case ABA_QUALIDADE: l = confirmando_aqui() ? nullptr : &s_l_q; break;
    case ABA_HISTORICO: l = &s_l_h; break;
    default:            break;
  }
  if (l && lista_arrastar(l, x, y, pressionado)) { sistema_pedir_redesenho(); }
}

// ---- ciclo de vida -----------------------------------------------------------------------------------
static bool ao_abrir(void)
{
  // As copias grandes (254 aparelhos, 40 redes em volta, sumidos, indice do cartao e
  // as linhas das listas) moram na PSRAM, num bloco so. Cada parte comeca em
  // multiplo de 8 bytes.
  const size_t b_ap  = (sizeof(tab5_lan_aparelho_t) * TAB5_LAN_APARELHOS_MAX + 7) & ~(size_t)7;
  const size_t b_viz = (sizeof(tab5_wifi_vizinha_t) * TAB5_WIFI_MAX_VIZINHAS + 7) & ~(size_t)7;
  const size_t b_sum = (sizeof(tab5_lan_sumido_t) * TAB5_LAN_SUMIDOS_MAX + 7) & ~(size_t)7;
  const size_t b_arq = (sizeof(tab5_lan_arquivo_t) * TAB5_LAN_ARQUIVOS_MAX + 7) & ~(size_t)7;
  const size_t b_it  = sizeof(item_t) * (ITENS_RES_MAX + ITENS_Q_MAX + ITENS_H_MAX);
  uint8_t* mem = (uint8_t*)heap_caps_malloc(b_ap + b_viz + b_sum + b_arq + b_it, MALLOC_CAP_SPIRAM);
  if (!mem) { return false; }
  s_ap  = (tab5_lan_aparelho_t*)mem;
  s_viz = (tab5_wifi_vizinha_t*)(mem + b_ap);
  s_sum = (tab5_lan_sumido_t*)(mem + b_ap + b_viz);
  s_arq = (tab5_lan_arquivo_t*)(mem + b_ap + b_viz + b_sum);
  item_t* itens = (item_t*)(mem + b_ap + b_viz + b_sum + b_arq);
  s_b_res = { itens, 0, ITENS_RES_MAX };
  s_b_q   = { itens + ITENS_RES_MAX, 0, ITENS_Q_MAX };
  s_b_h   = { itens + ITENS_RES_MAX + ITENS_Q_MAX, 0, ITENS_H_MAX };
  s_n_ap = s_n_viz = s_n_sum = 0;
  s_n_arq = -1;
  s_tem_res = false;
  s_tem_q = false;
  s_conf = CONF_NENHUMA;
  memset(&s_est, 0, sizeof(s_est));

  lista_definir(&s_l_res, ROLAGEM_INICIO, 0, itens_altura, itens_desenhar, &s_b_res);
  lista_definir(&s_l_ap, ROLAGEM_INICIO, 0, ap_altura, ap_desenhar, nullptr);
  lista_definir(&s_l_q, ROLAGEM_INICIO, 0, itens_altura, itens_desenhar, &s_b_q);
  lista_definir(&s_l_h, ROLAGEM_INICIO, 0, itens_altura, itens_desenhar, &s_b_h);

  // Versao que nunca vale: a primeira passada copia tudo (inclusive uma analise
  // que ja estava na memoria, de antes de abrir o app).
  s_versao = 0xFFFFFFFFu;
  s_pag_sig = 0xFFFFFFFFu;
  s_ult_fase = s_ult_pct = -1;
  s_ult_txt[0] = '\0';
  s_aba = ABA_RESUMO;
  return true;
}

static void ao_fechar(void)
{
  heap_caps_free(s_ap);   // o bloco da PSRAM guarda tambem tudo o mais (redes, sumidos, indice, itens)
  s_ap = nullptr;
  s_viz = nullptr;
  s_sum = nullptr;
  s_arq = nullptr;
  s_b_res = { nullptr, 0, 0 };
  s_b_q   = { nullptr, 0, 0 };
  s_b_h   = { nullptr, 0, 0 };
  s_n_ap = s_n_viz = s_n_sum = 0;
  s_conf = CONF_NENHUMA;
}

// A tela girou: as listas se medem de novo (a passada completa que o sistema
// pede em seguida repinta tudo).
static void ao_girar(void)
{
  lista_itens_mudaram(&s_l_res, s_b_res.n);
  lista_itens_mudaram(&s_l_ap, s_n_ap);
  lista_itens_mudaram(&s_l_q, s_b_q.n);
  lista_itens_mudaram(&s_l_h, s_b_h.n);
}

// Com uma acao rodando (ou um aviso esperando o 2o toque) a tela acompanha de
// perto; parada, so de segundo em segundo (para notar uma analise pedida pelo
// console, pela web ou pelo Berry).
static uint32_t periodo_agora(void)
{
  return (s_est.fase == LAN_ANALISANDO || s_conf != CONF_NENHUMA) ? 200 : 1000;
}

// O icone da tela inicial: tres nos ligados (a topologia) num quadrado escuro.
static void icone_lan(lgfx::LovyanGFX& d, int x, int y, int lado)
{
  const uint16_t fundo = d.color565(12, 52, 64);
  d.fillRoundRect(x, y, lado, lado, lado / 6, fundo);
  const int topo_x = x + lado / 2, topo_y = y + lado * 30 / 100;
  const int e_x = x + lado * 27 / 100, d_x = x + lado * 73 / 100, b_y = y + lado * 72 / 100;
  const float g = lado / 28.0f + 1.0f;   // grossura das ligacoes
  tab5_linha_grossa(d, (float)topo_x, (float)topo_y, (float)e_x, (float)b_y, g, TEMA_APP_CIANO);
  tab5_linha_grossa(d, (float)topo_x, (float)topo_y, (float)d_x, (float)b_y, g, TEMA_APP_CIANO);
  tab5_linha_grossa(d, (float)e_x, (float)b_y, (float)d_x, (float)b_y, g, TEMA_APP_CIANO);
  d.fillCircle(topo_x, topo_y, lado * 13 / 100, TEMA_APP_CIANO);
  d.fillCircle(e_x, b_y, lado * 10 / 100, TEMA_APP_CIANO);
  d.fillCircle(d_x, b_y, lado * 10 / 100, TEMA_APP_CIANO);
  d.fillCircle(topo_x, topo_y, lado * 5 / 100, fundo);   // o roteador, com o miolo vazado
}

extern const app_t APP_LAN = {
  .nome  = "Rede",
  .cor   = TEMA_APP_CIANO,
  // O servico pede o radio dele (parte de fundo "Rede"); a janela so mostra.
  .perfil = { },
  // O relatorio vai ao cartao pelo servico (portas do tab5_sd): o app nao precisa dele.
  .usa_sd = false,
  .exige_sd = false,
  .ao_abrir  = ao_abrir,
  .ao_fechar = ao_fechar,
  .desenhar  = desenhar,
  .ao_tocar  = ao_tocar,
  .ao_tocar_nivel = ao_tocar_nivel,
  .periodo_agora = periodo_agora,
  .icone = icone_lan,
  .ao_girar = ao_girar,
  .no_pc = tab5_lan_web_ligar,   // a pagina no navegador (portal e painel "No PC")
  .fundo_tema = true,   // o sistema limpa a area com o fundo do tema
};
