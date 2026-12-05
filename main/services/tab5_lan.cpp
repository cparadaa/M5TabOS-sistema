// ANALISE DA REDE - o centro do servico: estado, pedidos e a parte de fundo
// "Rede" com as etapas. O resto mora em tab5_lan_*.cpp (ver tab5_lan_interno.hpp).
//
// UMA PARTE DE FUNDO, TRES MODOS (um por vez; termina sozinha). Cada modo tem a
// sua sequencia de etapas, com a faixa da barra:
//   ANALISE  (~30 s numa rede /24)
//     resumo 0-5 | redes em volta 5-13 | aparelhos (ARP) 13-58 | nomes e tipo 58-78 |
//     servicos 78-90 | IP publico 90-97 | salvar 97-100
//   PORTAS   (30 a 100 s; so com uma ANALISE pronta desta rede na memoria)
//     portas 0-90 | refaz os tipos 90-97 | salvar 97-100
//   QUALIDADE (~30 s; idem)
//     ping gateway 0-20 | ping internet 20-40 | DNS 40-45 | traceroute 45-70 |
//     velocidade 70-97 | salvar 97-100
// PORTAS e QUALIDADE regravam o relatorio sem girar para o "_anterior"; a ANALISE
// gira e compara. Uma ANALISE nova zera as portas e a qualidade.
// Cada etapa confere se o usuario cancelou e se o Wi-Fi segue o mesmo. As etapas
// que usam a rede de verdade (aparelhos em diante) conferem tambem a memoria.
// O resultado vai para g_lan (PSRAM) aos poucos: a tela mostra enquanto chega.
#include "tab5_lan_interno.hpp"
#include "tab5_rede.hpp"
#include "tab5_hora.hpp"
#include "tab5_memoria.hpp"
#include "recursos.h"
#include "idioma.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"   // uxTaskGetStackHighWaterMark
#include "esp_timer.h"
#include "lwip/sockets.h"   // inet_pton
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cstdlib>

static const char* TAG = "lan";

// O que a memoria precisa ter, antes de abrir sockets (ver docs/REDE_ANALISE.md).
#define LAN_BLOCO_MIN  (16 * 1024)
#define LAN_LIVRE_MIN  (60 * 1024)
// Quanto esperar a procura de redes em volta (o C6 leva 2 a 4 s).
#define PROCURA_MAX_MS 8000
// Intervalo minimo entre duas verificacoes de portas (o fim de uma ao pedido da outra).
#define PORTAS_INTERVALO_US (60 * 1000000LL)

// ---------------------------------------------------------------------------
// ESTADO - escrito pelo laco, lido por quem mostra (copia, sob a trava).
// ---------------------------------------------------------------------------
Trava                 g_lan_trava;
lan_dados_t           g_lan = { };
std::atomic<uint32_t> g_lan_versao{0};

extern const fundo_def_t g_fundo_lan;

// O modo pedido: quem pede grava aqui (qualquer tarefa) e o ao_iniciar le (na
// interface). O modo que roda de verdade fica em s_modo (so o laco usa).
static std::atomic<int> s_modo_pedido{LAN_M_ANALISE};
static tab5_lan_modo_t  s_modo = LAN_M_ANALISE;

static fundo_t* s_f = nullptr;            // a parte de fundo que roda (so o laco usa)
static char     s_gateway[16] = "";       // o gateway do inicio: se mudar, a rede mudou
static int64_t  s_inicio_us = 0;          // esp_timer no inicio da analise (para a duracao)

// ---------------------------------------------------------------------------
// ESCRITAS NO ESTADO
// ---------------------------------------------------------------------------
static void definir_erro(const char* texto)
{
  Trava::Guarda g(g_lan_trava);
  snprintf(g_lan.est.erro, sizeof(g_lan.est.erro), "%s", texto);
  ++g_lan_versao;
}

// Pedido recusado (analisar, portas, qualidade devolveram false): o motivo vai
// para 'recusa', e nao para 'erro', para nao sujar o estado da acao que roda.
static void definir_recusa(const char* texto)
{
  Trava::Guarda g(g_lan_trava);
  snprintf(g_lan.est.recusa, sizeof(g_lan.est.recusa), "%s", texto);
  ++g_lan_versao;
}

// Erro de uma etapa: grava o motivo e devolve false (para `return lan_falha(...)`).
bool lan_falha(const char* texto)
{
  definir_erro(texto);
  ESP_LOGW(TAG, "%s", texto);
  return false;
}

// O id estavel de cada etapa (o que o Berry e a web recebem).
const char* tab5_lan_etapa_id(tab5_lan_etapa_t e)
{
  switch (e) {
    case LAN_E_RESUMO:     return "resumo";
    case LAN_E_REDES:      return "redes";
    case LAN_E_APARELHOS:  return "aparelhos";
    case LAN_E_NOMES:      return "nomes";
    case LAN_E_IP_PUBLICO: return "ip_publico";
    case LAN_E_SALVANDO:   return "salvando";
    case LAN_E_SERVICOS:   return "servicos";
    case LAN_E_PORTAS:     return "portas";
    case LAN_E_PING:       return "ping";
    case LAN_E_DNS:        return "dns";
    case LAN_E_TRACEROUTE: return "traceroute";
    case LAN_E_VELOCIDADE: return "velocidade";
    default:               return "";
  }
}

// O nome da etapa para a tela (traduzido).
static const char* etapa_texto(tab5_lan_etapa_t e)
{
  switch (e) {
    case LAN_E_RESUMO:     return tr("resumo");
    case LAN_E_REDES:      return tr("redes em volta");
    case LAN_E_APARELHOS:  return tr("aparelhos");
    case LAN_E_NOMES:      return tr("nomes");
    case LAN_E_IP_PUBLICO: return tr("IP público");
    case LAN_E_SALVANDO:   return tr("salvando");
    case LAN_E_SERVICOS:   return tr("serviços");
    case LAN_E_PORTAS:     return tr("portas");
    case LAN_E_PING:       return tr("ping");
    case LAN_E_DNS:        return tr("DNS");
    case LAN_E_TRACEROUTE: return tr("traceroute");
    case LAN_E_VELOCIDADE: return tr("velocidade");
    default:               return "";
  }
}

// Grava no estado quanto tempo passou desde o inicio (sob a trava do chamador).
static void marcar_duracao_travado(void)
{
  g_lan.est.duracao_ms = (uint32_t)((esp_timer_get_time() - s_inicio_us) / 1000);
}

// Onde a analise esta: barra, etapa e a pastilha do fundo.
void lan_progresso(int pct, tab5_lan_etapa_t etapa)
{
  const char* texto = etapa_texto(etapa);
  {
    Trava::Guarda g(g_lan_trava);
    g_lan.est.pct = (uint8_t)pct;
    g_lan.est.etapa_id = etapa;
    snprintf(g_lan.est.etapa, sizeof(g_lan.est.etapa), "%s", texto);
    ++g_lan_versao;
  }
  fundo_estado(s_f, pct, texto);
  fundo_atividade(s_f);
}

// ---------------------------------------------------------------------------
// CONFERENCIAS - antes de cada etapa
// ---------------------------------------------------------------------------
bool lan_rede_ok(void)
{
  tab5_rede_ip_t ip;
  return tab5_rede_ip(&ip) && ip.conectado && !strcmp(ip.gateway, s_gateway);
}

static bool memoria_ok(void)
{
  const mem_medida_t m = tab5_memoria_medir();
  return m.bloco >= LAN_BLOCO_MIN && m.ram >= LAN_LIVRE_MIN && tab5_memoria_nivel() != MEM_CRITICO;
}

// Antes de uma etapa que usa a rede: segue cancelado? a rede mudou? falta memoria?
// false = pare (com o erro posto, quando nao e cancelamento).
bool lan_pode_seguir(bool com_memoria)
{
  if (!fundo_rodando(s_f)) { return false; }
  if (!lan_rede_ok()) { return lan_falha(tr("o Wi-Fi caiu ou a rede mudou")); }
  if (com_memoria && !memoria_ok()) { return lan_falha(tr("pouca memória para analisar")); }
  return true;
}

// ---------------------------------------------------------------------------
// ETAPA 1 - RESUMO (0-5%)
// ---------------------------------------------------------------------------
// "255.255.255.0" -> 24 (so mascaras contiguas; outra coisa devolve 0).
static int prefixo_da_mascara(const char* mascara)
{
  struct in_addr a;
  if (inet_pton(AF_INET, mascara, &a) != 1) { return 0; }
  const uint32_t m = ntohl(a.s_addr);
  int n = 0;
  while (n < 32 && (m & (0x80000000u >> n))) { ++n; }
  return (m << n) == 0 || n == 32 ? n : 0;
}

static bool etapa_resumo(void)
{
  lan_progresso(0, LAN_E_RESUMO);
  tab5_rede_ip_t ip;
  if (!tab5_rede_ip(&ip) || !ip.conectado) { return lan_falha(tr("sem Wi-Fi conectado")); }
  snprintf(s_gateway, sizeof(s_gateway), "%s", ip.gateway);

  tab5_lan_resumo_t r = { };
  snprintf(r.ssid, sizeof(r.ssid), "%s", tab5_wifi_ssid());
  snprintf(r.ip, sizeof(r.ip), "%s", ip.ip);
  snprintf(r.mascara, sizeof(r.mascara), "%s", ip.mascara);
  snprintf(r.gateway, sizeof(r.gateway), "%s", ip.gateway);
  snprintf(r.dns[0], sizeof(r.dns[0]), "%s", ip.dns[0]);
  snprintf(r.dns[1], sizeof(r.dns[1]), "%s", ip.dns[1]);
  memcpy(r.mac, ip.mac, 6);
  r.prefixo = prefixo_da_mascara(ip.mascara);
  r.rssi = tab5_wifi_rssi();
  // O ponto de acesso vem do cache que a tarefa do Wi-Fi renova a cada 5 s; logo
  // depois de conectar ele pode ainda nao existir (bssid zerado).
  tab5_wifi_ap_t ap;
  if (tab5_wifi_ap(&ap)) {
    memcpy(r.bssid, ap.bssid, 6);
    r.canal = ap.canal;
    r.canal2 = ap.canal2;
    r.rssi = ap.rssi;
    snprintf(r.autenticacao, sizeof(r.autenticacao), "%s", ap.autenticacao);
    snprintf(r.padrao, sizeof(r.padrao), "%s", ap.padrao);
    snprintf(r.pais, sizeof(r.pais), "%s", ap.pais);
  }
  {
    Trava::Guarda g(g_lan_trava);
    g_lan.resumo = r;
    g_lan.tem_resumo = true;
    // Rede maior que /24: so o /24 do aparelho e varrido.
    g_lan.est.parcial = r.prefixo > 0 && r.prefixo < 24;
    ++g_lan_versao;
  }
  lan_progresso(5, LAN_E_RESUMO);
  return true;
}

// ---------------------------------------------------------------------------
// ETAPA 2 - REDES EM VOLTA (5-13%)
// ---------------------------------------------------------------------------
static bool etapa_redes(void)
{
  if (!lan_pode_seguir(false)) { return false; }
  lan_progresso(5, LAN_E_REDES);
  // A procura roda na tarefa do Wi-Fi (o C6 faz) e, conectado, nao solta a rede.
  // Sem a pilha de pe, usa o que a ultima procura deixou.
  const uint32_t antes = tab5_wifi_procuras_feitas();
  if (tab5_wifi_procurar_conectado()) {
    for (int ms = 0; tab5_wifi_procuras_feitas() == antes; ms += 100) {
      if (ms >= PROCURA_MAX_MS) { ESP_LOGW(TAG, "a procura de redes demorou: uso a anterior"); break; }
      if (!fundo_esperar(s_f, 100)) { return false; }
    }
  }
  {
    Trava::Guarda g(g_lan_trava);
    g_lan.n_vizinhas = tab5_wifi_vizinhas(g_lan.vizinhas, TAB5_WIFI_MAX_VIZINHAS);
    g_lan.est.n_vizinhas = g_lan.n_vizinhas;
    ++g_lan_versao;
  }
  lan_progresso(13, LAN_E_REDES);
  return true;
}

// ---------------------------------------------------------------------------
// ETAPA 3 - APARELHOS (13-58%)
// ---------------------------------------------------------------------------
static bool parar_varredura(void) { return !fundo_rodando(s_f) || !lan_rede_ok(); }

static uint32_t ip_numero(const char* ip)
{
  struct in_addr a;
  return inet_pton(AF_INET, ip, &a) == 1 ? ntohl(a.s_addr) : 0;
}

// Acrescenta um aparelho (sob a trava) com o fabricante e as marcas ja postos.
static void adicionar(const char* ip, const uint8_t mac[6], uint8_t flags, const char* nome, char fonte)
{
  Trava::Guarda g(g_lan_trava);
  if (g_lan.n_aparelhos >= TAB5_LAN_APARELHOS_MAX) { return; }
  tab5_lan_aparelho_t& a = g_lan.aparelhos[g_lan.n_aparelhos++];
  a = { };
  snprintf(a.ip, sizeof(a.ip), "%s", ip);
  memcpy(a.mac, mac, 6);
  if (!strcmp(ip, g_lan.resumo.gateway)) { flags |= LAN_F_GATEWAY; }
  if (mac[0] & 0x02) { flags |= LAN_F_MAC_PRIVADO; }
  a.flags = flags;
  // MAC privado nao tem fabricante: quem mostra usa a marca LAN_F_MAC_PRIVADO.
  if (!(flags & LAN_F_MAC_PRIVADO)) { tab5_lan_fabricante(mac, a.fabricante, sizeof(a.fabricante)); }
  if (nome) { snprintf(a.nome, sizeof(a.nome), "%s", nome); a.fonte = fonte; }
  g_lan.est.n_aparelhos = g_lan.n_aparelhos;
  ++g_lan_versao;
}

static void ao_achar(const tab5_rede_vizinho_t* v, void*) { adicionar(v->ip, v->mac, 0, nullptr, 0); }

static void ao_progresso(int feitos, int total, void*)
{
  lan_progresso(13 + 45 * feitos / (total > 0 ? total : 1), LAN_E_APARELHOS);
}

static bool etapa_aparelhos(void)
{
  if (!lan_pode_seguir(true)) { return false; }
  lan_progresso(13, LAN_E_APARELHOS);

  tab5_lan_resumo_t r;
  { Trava::Guarda g(g_lan_trava); r = g_lan.resumo; }

  // O proprio Tab5 primeiro (o ARP nunca responde por si mesmo). O nome e o hostname.
  tab5_rede_ip_t eu;
  if (!tab5_rede_ip(&eu)) { return lan_falha(tr("sem Wi-Fi conectado")); }
  adicionar(r.ip, r.mac, LAN_F_ESTE, eu.nome, 'h');

  // A faixa real: o /24 do aparelho, ou menos se a rede e menor (/26...).
  // Em rede maior que /24 so o /24 do aparelho (marcado parcial na etapa 1).
  const uint32_t meu = ip_numero(r.ip);
  int primeiro = 1, ultimo = 254;
  if (r.prefixo > 24) {
    const uint32_t rede = meu & (0xFFFFFFFFu << (32 - r.prefixo));
    primeiro = (int)(rede & 0xFF) + 1;
    ultimo = (int)(rede & 0xFF) + (1 << (32 - r.prefixo)) - 2;
  }
  const int achados = tab5_rede_arp_varrer_faixa(primeiro, ultimo, ao_achar, nullptr, parar_varredura, ao_progresso);
  if (achados < 0) { return lan_falha(tr("sem Wi-Fi conectado")); }
  if (!lan_pode_seguir(false)) { return false; }

  // O gateway fora do /24 do aparelho (rede maior): o ARP da faixa nao o viu, mas
  // a tabela do lwIP o tem (e por ele que o trafego sai).
  bool tem_gateway = false;
  {
    Trava::Guarda g(g_lan_trava);
    for (int i = 0; i < g_lan.n_aparelhos; ++i) { tem_gateway = tem_gateway || (g_lan.aparelhos[i].flags & LAN_F_GATEWAY); }
  }
  if (!tem_gateway) {
    tab5_rede_vizinho_t tab[10];
    const int n = tab5_rede_arp(tab, 10);
    for (int i = 0; i < n; ++i) {
      if (!strcmp(tab[i].ip, r.gateway)) { adicionar(tab[i].ip, tab[i].mac, 0, nullptr, 0); break; }
    }
  }

  // Em ordem de IP; so o gateway respondendo = a rede pode isolar os clientes.
  Trava::Guarda g(g_lan_trava);
  std::sort(g_lan.aparelhos, g_lan.aparelhos + g_lan.n_aparelhos,
            [](const tab5_lan_aparelho_t& a, const tab5_lan_aparelho_t& b) { return ip_numero(a.ip) < ip_numero(b.ip); });
  int outros = 0;
  for (int i = 0; i < g_lan.n_aparelhos; ++i) {
    if (!(g_lan.aparelhos[i].flags & (LAN_F_ESTE | LAN_F_GATEWAY))) { ++outros; }
  }
  g_lan.est.isolamento = (outros == 0);
  ++g_lan_versao;
  return true;
}

// ---------------------------------------------------------------------------
// ETAPA 4 - NOMES E TIPO (58-78%)
// ---------------------------------------------------------------------------
// Refaz o tipo de todos os aparelhos (sob a trava): os nomes, os servicos e as
// portas que chegam depois mudam o palpite.
static void refazer_tipos(void)
{
  Trava::Guarda g(g_lan_trava);
  for (int i = 0; i < g_lan.n_aparelhos; ++i) { lan_inferir_tipo(&g_lan.aparelhos[i]); }
  ++g_lan_versao;
}

static bool etapa_nomes(void)
{
  if (!lan_pode_seguir(true)) { return false; }
  lan_progresso(58, LAN_E_NOMES);
  if (!lan_nomes_resolver(s_f, 58, 78)) { return false; }
  refazer_tipos();
  lan_progresso(78, LAN_E_NOMES);
  return true;
}

// ---------------------------------------------------------------------------
// ETAPA 5 - SERVICOS (78-90%): SSDP/UPnP e mDNS multicast
// ---------------------------------------------------------------------------
static bool etapa_servicos(void)
{
  if (!lan_pode_seguir(true)) { return false; }
  lan_progresso(78, LAN_E_SERVICOS);
  if (!lan_servicos_executar(s_f, 78, 90)) { return false; }
  refazer_tipos();
  lan_progresso(90, LAN_E_SERVICOS);
  return true;
}

// ---------------------------------------------------------------------------
// ETAPA 6 - IP PUBLICO (90-97%)
// ---------------------------------------------------------------------------
static bool etapa_ip_publico(void)
{
  if (!lan_pode_seguir(true)) { return false; }
  lan_progresso(90, LAN_E_IP_PUBLICO);
  char ip[16] = "";
  bool achou = lan_ip_publico(s_f, ip);
  // Os dois DNS falharam: tenta o HTTPS da Cloudflare (so se ainda nao cancelaram).
  if (!achou && fundo_rodando(s_f)) { achou = lan_ip_publico_https(s_f, ip); }
  if (!fundo_rodando(s_f)) { return false; }
  {
    Trava::Guarda g(g_lan_trava);
    snprintf(g_lan.resumo.ip_publico, sizeof(g_lan.resumo.ip_publico), "%s", achou ? ip : "");
    ++g_lan_versao;
  }
  lan_progresso(97, LAN_E_IP_PUBLICO);
  return true;
}

// ---------------------------------------------------------------------------
// ETAPA 7 - SALVAR (97-100%)
// ---------------------------------------------------------------------------
// girar = true na ANALISE (o relatorio velho vira o "_anterior" e e comparado);
// false em PORTAS e QUALIDADE (so regrava o atual).
static bool etapa_salvar(bool girar)
{
  if (!fundo_rodando(s_f)) { return false; }
  lan_progresso(97, LAN_E_SALVANDO);
  // A duracao entra no relatorio: mede antes de salvar. A da ANALISE fica guardada
  // a parte, para o PORTAS e o QUALIDADE (que regravam) nao a trocarem pela deles.
  {
    Trava::Guarda g(g_lan_trava);
    marcar_duracao_travado();
    if (girar) { g_lan.duracao_analise_ms = g_lan.est.duracao_ms; }
  }
  // Sem cartao (ou emprestado ao computador) a acao vale na memoria: nao e erro.
  const bool salvo = lan_relatorio_salvar(girar);
  {
    Trava::Guarda g(g_lan_trava);
    g_lan.est.salvo = salvo;
    ++g_lan_versao;
  }
  if (girar) { lan_historico_avisar(); }
  return true;
}

// ---------------------------------------------------------------------------
// MODO PORTAS (0-90%, refaz os tipos 90-97%)
// ---------------------------------------------------------------------------
static bool etapa_portas(void)
{
  if (!lan_pode_seguir(true)) { return false; }
  lan_progresso(0, LAN_E_PORTAS);
  if (!lan_portas_executar(s_f, 0, 90)) { return false; }
  if (!lan_pode_seguir(false)) { return false; }
  lan_progresso(90, LAN_E_PORTAS);
  refazer_tipos();   // as portas abertas refinam o tipo (impressora, camera, NAS...)
  {
    Trava::Guarda g(g_lan_trava);
    // 0 quer dizer "nao fez": sem relogio acertado, 1 diz "fez, sem hora".
    const uint32_t hora = tab5_hora_epoch();
    g_lan.est.portas_quando = hora ? hora : 1;
    ++g_lan_versao;
  }
  return true;
}

// ---------------------------------------------------------------------------
// MODO QUALIDADE (0-97%, a barra de cada parte e do tab5_lan_qualidade.cpp)
// ---------------------------------------------------------------------------
static bool etapa_qualidade(void)
{
  if (!lan_pode_seguir(true)) { return false; }
  lan_progresso(0, LAN_E_PING);
  if (!lan_qualidade_executar(s_f)) { return false; }
  Trava::Guarda g(g_lan_trava);
  g_lan.qualidade.quando = tab5_hora_epoch();
  g_lan.tem_qualidade = true;
  ++g_lan_versao;
  return true;
}

// ---------------------------------------------------------------------------
// A PARTE DE FUNDO
// ---------------------------------------------------------------------------
static void laco_lan(fundo_t* f)
{
  s_f = f;
  bool ok = false;
  switch (s_modo) {
    case LAN_M_PORTAS:    ok = etapa_portas() && etapa_salvar(false); break;
    case LAN_M_QUALIDADE: ok = etapa_qualidade() && etapa_salvar(false); break;
    default:
      ok = etapa_resumo() && etapa_redes() && etapa_aparelhos() && etapa_nomes() && etapa_servicos()
        && etapa_ip_publico() && etapa_salvar(true);
      break;
  }
  Trava::Guarda g(g_lan_trava);
  marcar_duracao_travado();
  g_lan.est.etapa_id = LAN_E_NENHUMA;
  if (ok) {
    g_lan.est.fase = LAN_PRONTA;
    g_lan.est.pct = 100;
    snprintf(g_lan.est.etapa, sizeof(g_lan.est.etapa), "%s", tr("pronta"));
    // So uma ANALISE inteira (sem erro, sem cancelar) libera PORTAS e QUALIDADE.
    if (s_modo == LAN_M_ANALISE) { g_lan.tem_analise = true; }
  } else if (g_lan.est.erro[0]) {
    g_lan.est.fase = LAN_ERRO;
  } else {
    g_lan.est.fase = LAN_CANCELADA;   // saiu sem erro: o usuario (ou o sistema) parou
  }
  // O limite de 60 s entre varreduras conta do FIM de cada uma (mesmo cancelada).
  if (s_modo == LAN_M_PORTAS) { g_lan.ultimo_portas_us = esp_timer_get_time(); }
  ++g_lan_versao;
  static const char* const COMO[] = { "parada", "rodando", "pronta", "cancelada", "com erro" };
  static const char* const MODOS[] = { "analise", "portas", "qualidade" };
  ESP_LOGI(TAG, "%s %s: %d aparelho(s), %d rede(s) em volta", MODOS[s_modo], COMO[g_lan.est.fase], g_lan.n_aparelhos,
           g_lan.n_vizinhas);
  // Para dimensionar a pilha do fundo: se a sobra ficar abaixo de 1 KB, sobe para 10 KB.
  // (No ESP-IDF o valor vem em bytes.)
  ESP_LOGI(TAG, "pilha do fundo: sobra minima %u bytes de %u", (unsigned)uxTaskGetStackHighWaterMark(nullptr),
           (unsigned)g_fundo_lan.pilha);
}

// Pode rodar a acao 'modo' agora? (PORTAS e QUALIDADE: a ANALISE desta mesma rede
// tem que estar pronta na memoria; PORTAS: e 60 s depois da ultima varredura.)
// Quem chama segura a trava. false = nao; o motivo vai para 'motivo'.
static bool acao_permitida_travado(tab5_lan_modo_t modo, char* motivo, size_t n)
{
  if (!g_lan.tem_analise) { snprintf(motivo, n, "%s", tr("analise a rede primeiro")); return false; }
  tab5_rede_ip_t ip;
  if (!tab5_rede_ip(&ip) || !ip.conectado) { snprintf(motivo, n, "%s", tr("sem Wi-Fi conectado")); return false; }
  // A mesma rede: o gateway sozinho nao basta (192.168.0.1 e o de metade das casas).
  if (strcmp(ip.gateway, g_lan.resumo.gateway) != 0 || strcmp(tab5_wifi_ssid(), g_lan.resumo.ssid) != 0) {
    snprintf(motivo, n, "%s", tr("a rede mudou: analise de novo"));
    return false;
  }
  if (modo == LAN_M_PORTAS && g_lan.ultimo_portas_us != 0) {
    const int64_t falta_us = PORTAS_INTERVALO_US - (esp_timer_get_time() - g_lan.ultimo_portas_us);
    if (falta_us > 0) {
      snprintf(motivo, n, tr("espere %d s para verificar as portas de novo"), (int)((falta_us + 999999) / 1000000));
      return false;
    }
  }
  return true;
}

// Recusa ligar por falta de memoria (sob a trava): fase ERRO e o motivo no estado.
static bool recusar_por_memoria_travado(void)
{
  tab5_lan_estado_t& e = g_lan.est;
  e.modo = s_modo;
  e.fase = LAN_ERRO;
  snprintf(e.erro, sizeof(e.erro), "%s", tr("pouca memória para analisar"));
  ++g_lan_versao;
  return false;
}

// Na interface, antes de o kernel subir o laco: confere e prepara o estado do modo.
static bool ao_iniciar(void)
{
  const tab5_lan_modo_t modo = (tab5_lan_modo_t)s_modo_pedido.load();
  Trava::Guarda g(g_lan_trava);
  tab5_lan_estado_t& e = g_lan.est;
  s_modo = modo;
  s_inicio_us = esp_timer_get_time();

  if (modo == LAN_M_ANALISE) {
    // Analise nova: zera o resultado, as portas e a qualidade. So o indice dos
    // relatorios do cartao (arquivos) sobrevive: nao depende da analise.
    e = { };
    e.modo = modo;
    e.quando = tab5_hora_epoch();
    g_lan.tem_resumo = false;
    g_lan.resumo = { };
    g_lan.n_aparelhos = g_lan.n_vizinhas = 0;
    g_lan.tem_analise = false;
    g_lan.tem_qualidade = false;
    g_lan.qualidade = { };
    g_lan.n_sumidos_lista = 0;
    g_lan.duracao_analise_ms = 0;
    if (!memoria_ok()) { return recusar_por_memoria_travado(); }
  } else {
    // PORTAS e QUALIDADE somam ao que a analise achou: confere de novo (o pedido
    // pode ter esperado na fila) e so troca o que e da acao.
    char motivo[sizeof(e.erro)];
    if (!acao_permitida_travado(modo, motivo, sizeof(motivo))) {
      e.fase = LAN_ERRO;
      e.modo = modo;
      snprintf(e.erro, sizeof(e.erro), "%s", motivo);
      ++g_lan_versao;
      return false;
    }
    if (!memoria_ok()) { return recusar_por_memoria_travado(); }   // antes de apagar qualquer coisa
    snprintf(s_gateway, sizeof(s_gateway), "%s", g_lan.resumo.gateway);   // lan_rede_ok compara com ele
    e.erro[0] = '\0';
    e.pct = 0;
    e.duracao_ms = 0;
    if (modo == LAN_M_PORTAS) {
      // Sem resultado velho misturado: o que ficar valendo e so desta varredura.
      e.portas_quando = 0;
      for (int i = 0; i < g_lan.n_aparelhos; ++i) {
        g_lan.aparelhos[i].portas = 0;
        g_lan.aparelhos[i].flags &= (uint8_t)~LAN_F_PORTAS;
      }
    } else {
      g_lan.tem_qualidade = false;
      g_lan.qualidade = { };
    }
  }
  e.modo = modo;
  e.fase = LAN_ANALISANDO;
  e.recusa[0] = '\0';   // uma acao comecou: a recusa velha nao vale mais
  e.etapa_id = modo == LAN_M_PORTAS ? LAN_E_PORTAS : (modo == LAN_M_QUALIDADE ? LAN_E_PING : LAN_E_RESUMO);
  snprintf(e.etapa, sizeof(e.etapa), "%s", etapa_texto(e.etapa_id));
  ++g_lan_versao;
  // REDE: o Wi-Fi nao cochila enquanto analisa (o perfil liga o radio).
  sistema_recurso_usar(RECURSO_REDE, LAN_NOME);
  return true;
}

static void ao_parar(void)
{
  sistema_recurso_soltar(RECURSO_REDE, LAN_NOME);
  Trava::Guarda g(g_lan_trava);
  // Parado antes de o laco rodar: nao ficou "analisando" para sempre.
  if (g_lan.est.fase == LAN_ANALISANDO) { g_lan.est.fase = LAN_CANCELADA; }
  ++g_lan_versao;
}

// Pilha 10 KB (era 6, depois 8): o aperto de mao TLS da velocidade deixou so
// 1,3 KB de sobra com 8 KB (medido em 17/11/2026); a regra do desenho e subir
// quando sobra menos de ~1,5 KB. Os buffers de pacote e o resultado estao na
// PSRAM. O fim de cada modo registra a sobra (ver laco_lan). Nunca pilha na PSRAM. O perfil so liga o radio. Sem
// prioridade especial: nao ha prazo de tempo real.
const fundo_def_t g_fundo_lan = {
  .nome       = LAN_NOME,
  .corpo      = laco_lan,
  .pilha      = 10240,
  .perfil     = { .radio = true },
  .ao_iniciar = ao_iniciar,
  .ao_parar   = ao_parar,
  .com_som    = fundo_silencioso,
};

// ---------------------------------------------------------------------------
// A API PUBLICA
// ---------------------------------------------------------------------------
bool tab5_lan_analisar(void)
{
  if (sistema_fundo_ativo(&g_fundo_lan)) {
    // Ja ha uma acao: pedir a analise de novo e o mesmo pedido; com outra acao
    // (portas, qualidade) rodando, nao ha o que fazer.
    bool analisando;
    { Trava::Guarda g(g_lan_trava); analisando = g_lan.est.modo == LAN_M_ANALISE; }
    if (analisando) { return true; }
    definir_recusa(tr("outra verificação está em andamento"));
    return false;
  }
  tab5_rede_ip_t ip;
  if (!tab5_rede_ip(&ip) || !ip.conectado) {
    definir_recusa(tr("sem Wi-Fi conectado"));
    return false;
  }
  // Pedir (e nao iniciar): este pedido pode vir de qualquer tarefa. Quem recusa
  // por falta de memoria e o ao_iniciar, na interface.
  s_modo_pedido.store(LAN_M_ANALISE);
  if (!sistema_fundo_pedir(&g_fundo_lan)) {
    definir_recusa(tr("sem vaga para a análise"));
    return false;
  }
  return true;
}

// Pede PORTAS ou QUALIDADE: so com a analise pronta desta rede e nada rodando.
static bool pedir_acao(tab5_lan_modo_t modo)
{
  if (sistema_fundo_ativo(&g_fundo_lan)) {
    definir_recusa(tr("outra verificação está em andamento"));
    return false;
  }
  char motivo[sizeof(g_lan.est.erro)];
  bool permitida;
  { Trava::Guarda g(g_lan_trava); permitida = acao_permitida_travado(modo, motivo, sizeof(motivo)); }
  if (!permitida) { definir_recusa(motivo); return false; }
  s_modo_pedido.store(modo);
  if (!sistema_fundo_pedir(&g_fundo_lan)) {
    definir_recusa(tr("sem vaga para a análise"));
    return false;
  }
  return true;
}

bool tab5_lan_verificar_portas(void) { return pedir_acao(LAN_M_PORTAS); }
bool tab5_lan_testar_qualidade(void) { return pedir_acao(LAN_M_QUALIDADE); }

void tab5_lan_parar(void) { sistema_fundo_parar_nome(g_fundo_lan.nome); }

void tab5_lan_estado(tab5_lan_estado_t* out)
{
  g_lan_trava.travar();
  *out = g_lan.est;
  out->tem_analise = g_lan.tem_analise;
  out->tem_qualidade = g_lan.tem_qualidade;
  g_lan_trava.destravar();
  out->ativo = sistema_fundo_ativo(&g_fundo_lan);
}

uint32_t tab5_lan_versao(void) { return g_lan_versao.load(); }

bool tab5_lan_resumo(tab5_lan_resumo_t* out)
{
  Trava::Guarda g(g_lan_trava);
  if (!g_lan.tem_resumo) { return false; }
  *out = g_lan.resumo;
  return true;
}

int tab5_lan_aparelhos(tab5_lan_aparelho_t* dest, int max)
{
  Trava::Guarda g(g_lan_trava);
  const int n = std::min(g_lan.n_aparelhos, max);
  if (n > 0) { memcpy(dest, g_lan.aparelhos, sizeof(tab5_lan_aparelho_t) * (size_t)n); }
  return n > 0 ? n : 0;
}

int tab5_lan_vizinhas(tab5_wifi_vizinha_t* dest, int max)
{
  Trava::Guarda g(g_lan_trava);
  const int n = std::min(g_lan.n_vizinhas, max);
  if (n > 0) { memcpy(dest, g_lan.vizinhas, sizeof(tab5_wifi_vizinha_t) * (size_t)n); }
  return n > 0 ? n : 0;
}

bool tab5_lan_qualidade(tab5_lan_qualidade_t* out)
{
  Trava::Guarda g(g_lan_trava);
  if (!g_lan.tem_qualidade) { return false; }
  *out = g_lan.qualidade;
  return true;
}

int tab5_lan_sumidos(tab5_lan_sumido_t* dest, int max)
{
  Trava::Guarda g(g_lan_trava);
  const int n = std::min(g_lan.n_sumidos_lista, max);
  if (n > 0) { memcpy(dest, g_lan.sumidos, sizeof(tab5_lan_sumido_t) * (size_t)n); }
  return n > 0 ? n : 0;
}

int tab5_lan_arquivos_memoria(tab5_lan_arquivo_t* dest, int max)
{
  Trava::Guarda g(g_lan_trava);
  if (!g_lan.arquivos_lidos) { return -1; }
  const int n = std::min(g_lan.n_arquivos, max);
  if (n > 0) { memcpy(dest, g_lan.arquivos, sizeof(tab5_lan_arquivo_t) * (size_t)n); }
  return n > 0 ? n : 0;
}

// ---------------------------------------------------------------------------
// AS TABELAS DE NOMES (portas, servicos mDNS, tipos UPnP) - texto fixo, nao traduzido
// ---------------------------------------------------------------------------
static const char* const NOMES_PORTAS[TAB5_LAN_N_PORTAS] = {
  "ssh", "telnet", "dns", "http", "netbios", "https", "smb", "lpd", "rtsp", "ipp", "mqtt", "rdp",
  "synology", "tuya", "airplay", "http-alt", "cast", "cast", "http-alt", "https-alt", "jetdirect",
  "dvr", "dahua", "iphone-sync",
};

const char* tab5_lan_porta_nome(int i) { return (unsigned)i < TAB5_LAN_N_PORTAS ? NOMES_PORTAS[i] : ""; }

static const char* const IDS_SERVICOS[LAN_S_N] = {
  "googlecast", "airplay", "raop", "ipp", "printer", "hap", "matter", "spotify-connect",
  "smb", "companion-link", "amzn-wplay", "workstation", "ssh",
};

const char* tab5_lan_servico_id(int bit) { return (unsigned)bit < LAN_S_N ? IDS_SERVICOS[bit] : ""; }

static const char* const IDS_UPNP[LAN_U_N] = {
  "igd", "ap", "renderer", "server", "dial", "zoneplayer", "camera", "printer",
};

const char* tab5_lan_upnp_id(int bit) { return (unsigned)bit < LAN_U_N ? IDS_UPNP[bit] : ""; }
