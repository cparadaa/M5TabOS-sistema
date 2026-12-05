// Modulo Berry 'lan' - a analise da rede do sistema. Ver berry_apps.cpp (o
// motor) e berry_interno.hpp.

#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "tab5_lan.hpp"
#include "berry_interno.hpp"

// ---------------------------------------------------------------------------
// MODULO 'lan' - o analisador de rede (services/tab5_lan)
// ---------------------------------------------------------------------------
// O script e so a interface: o servico varre a rede, descobre os nomes e
// guarda o relatorio. Aqui nao ha socket nem cartao: so pedidos e leituras do
// estado. Nenhuma funcao daqui bloqueia.

// O MAC em texto minusculo ("aa:bb:cc:dd:ee:ff").
static void mac_minusculo(const uint8_t mac[6], char out[18])
{
  snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

// O nome da fase para o script. Durante a analise vale o id estavel da etapa
// (o servico o informa; o texto traduzido dele nao serve de identificador).
static const char* fase_nome(const tab5_lan_estado_t& e)
{
  switch (e.fase) {
    case LAN_PRONTA:    return "pronta";
    case LAN_CANCELADA: return "cancelada";
    case LAN_ERRO:      return "erro";
    case LAN_ANALISANDO: return tab5_lan_etapa_id(e.etapa_id)[0] ? tab5_lan_etapa_id(e.etapa_id) : "resumo";
    default:            return "parada";
  }
}

// O id do modo para o script ("analise", "portas", "qualidade").
static const char* modo_nome(tab5_lan_modo_t m)
{
  switch (m) {
    case LAN_M_PORTAS:    return "portas";
    case LAN_M_QUALIDADE: return "qualidade";
    default:              return "analise";
  }
}

// Empilha um mapa novo com um aparelho (fica UM valor na pilha: o mapa).
static void aparelho_mapa(bvm* vm, const tab5_lan_aparelho_t& a)
{
  char mac[18];
  mac_minusculo(a.mac, mac);
  mapa_novo(vm);
  m_txt(vm, "ip", a.ip);
  m_txt(vm, "mac", mac);
  m_txt(vm, "nome", a.nome);
  m_txt(vm, "fabricante", a.fabricante);
  m_txt(vm, "tipo", tab5_lan_tipo_id(a.tipo));
  m_bool(vm, "gateway", (a.flags & LAN_F_GATEWAY) != 0);
  m_bool(vm, "este", (a.flags & LAN_F_ESTE) != 0);
  m_bool(vm, "mac_privado", (a.flags & LAN_F_MAC_PRIVADO) != 0);
  // portas: lista de numeros abertos, ou nil se as portas nao foram verificadas
  be_pushstring(vm, "portas");
  if (a.flags & LAN_F_PORTAS) {
    lista_nova(vm);
    for (int i = 0; i < TAB5_LAN_N_PORTAS; ++i) {
      if (a.portas & (1u << i)) { l_int(vm, TAB5_LAN_PORTAS[i]); }
    }
    fim(vm);
  } else {
    be_pushnil(vm);
  }
  por(vm);
  // servicos (mDNS) e upnp: listas de ids estaveis
  be_pushstring(vm, "servicos");
  lista_nova(vm);
  for (int i = 0; i < LAN_S_N; ++i) {
    if (a.servicos & (1u << i)) { l_txt(vm, tab5_lan_servico_id(i)); }
  }
  fim(vm);
  por(vm);
  be_pushstring(vm, "upnp");
  lista_nova(vm);
  for (int i = 0; i < LAN_U_N; ++i) {
    if (a.upnp & (1u << i)) { l_txt(vm, tab5_lan_upnp_id(i)); }
  }
  fim(vm);
  por(vm);
  m_txt(vm, "detalhe", a.detalhe);
  m_bool(vm, "novo", (a.flags & LAN_F_NOVO) != 0);
  m_txt(vm, "ip_antes", (a.flags & LAN_F_MUDOU_IP) ? a.ip_antes : "");
  fim(vm);
}

// Empilha um mapa novo com o resultado de uma rodada de pings (um valor na pilha).
static void ping_mapa(bvm* vm, const tab5_rede_ping_t& p)
{
  mapa_novo(vm);
  m_int(vm, "enviados", p.enviados);
  m_int(vm, "recebidos", p.recebidos);
  m_real(vm, "min", p.min);
  m_real(vm, "med", p.med);
  m_real(vm, "max", p.max);
  m_real(vm, "jitter", p.jitter);
  m_int(vm, "perda", p.enviados > 0 ? (p.enviados - p.recebidos) * 100 / p.enviados : 0);
  fim(vm);
}

// Empilha um mapa novo com uma rede em volta (um valor na pilha).
static void vizinha_mapa(bvm* vm, const tab5_wifi_vizinha_t& v)
{
  char bssid[18];
  mac_minusculo(v.bssid, bssid);
  mapa_novo(vm);
  m_txt(vm, "ssid", v.ssid);
  m_txt(vm, "bssid", bssid);
  m_int(vm, "rssi", v.rssi);
  m_int(vm, "canal", v.canal);
  m_int(vm, "canal2", v.canal2);
  m_txt(vm, "autenticacao", v.autenticacao);
  m_txt(vm, "padrao", v.padrao);
  fim(vm);
}

// ---------------------------------------------------------------------------
// Pedir e parar
// ---------------------------------------------------------------------------

// analisar() - pede a analise. true = pedido aceito (ou ja em curso); false =
// nao pediu (sem Wi-Fi, pouca memoria...): o motivo vem em estado()["erro"].
static int lan_analisar(bvm* vm)
{
  be_pushbool(vm, tab5_lan_analisar());
  be_return(vm);
}

// cancelar() - para a analise (uma analise cancelada nao salva).
static int lan_cancelar(bvm* vm) { tab5_lan_parar(); be_return_nil(vm); }

// portas() - pede a verificacao de portas (24 portas de cada aparelho, ~1 min).
// So com uma analise pronta desta rede. true = pedido aceito; false = nao pediu
// (o motivo vem em estado()["erro"]). Pode disparar alarme em rede de empresa:
// o script deve avisar a pessoa e pedir confirmacao antes de chamar.
static int lan_portas(bvm* vm)
{
  be_pushbool(vm, tab5_lan_verificar_portas());
  be_return(vm);
}

// qualidade() - pede o teste de qualidade (ping, DNS, traceroute e velocidade;
// ~30 s e ate 20 MB de download). Mesmas regras de portas(), sem o intervalo.
static int lan_qualidade(bvm* vm)
{
  be_pushbool(vm, tab5_lan_testar_qualidade());
  be_return(vm);
}

// ---------------------------------------------------------------------------
// Ler o resultado
// ---------------------------------------------------------------------------

// estado() - {fase, pct, n, erro, rodando, duracao_ms, modo, tem_analise, tem_anterior,
// n_novos, n_sumidos, n_mudou_ip, tem_qualidade}. fase: "parada", "resumo", "redes",
// "aparelhos", "nomes", "servicos", "ip_publico", "salvando", "portas", "ping", "dns",
// "traceroute", "velocidade", "pronta", "cancelada", "erro". modo: "analise", "portas",
// "qualidade".
static int lan_estado(bvm* vm)
{
  tab5_lan_estado_t e;
  tab5_lan_estado(&e);
  mapa_novo(vm);
  m_txt(vm, "fase", fase_nome(e));
  m_int(vm, "pct", e.pct);
  m_int(vm, "n", e.n_aparelhos);
  m_int(vm, "duracao_ms", (int)e.duracao_ms);
  m_txt(vm, "erro", e.erro);
  m_txt(vm, "recusa", e.recusa);
  m_bool(vm, "rodando", e.fase == LAN_ANALISANDO);
  m_txt(vm, "modo", modo_nome(e.modo));
  m_bool(vm, "tem_analise", e.tem_analise);
  m_bool(vm, "tem_anterior", e.tem_anterior);
  m_int(vm, "n_novos", e.n_novos);
  m_int(vm, "n_sumidos", e.n_sumidos);
  m_int(vm, "n_mudou_ip", e.n_mudou_ip);
  m_bool(vm, "tem_qualidade", e.tem_qualidade);
  fim(vm);
  be_return(vm);
}

// resumo() - o resumo da rede, ou nil se ainda nao ha analise.
static int lan_resumo(bvm* vm)
{
  tab5_lan_resumo_t r;
  if (!tab5_lan_resumo(&r)) { be_return_nil(vm); }
  char mac[18], bssid[18];
  mac_minusculo(r.mac, mac);
  mac_minusculo(r.bssid, bssid);
  mapa_novo(vm);
  m_txt(vm, "ssid", r.ssid);
  m_txt(vm, "bssid", bssid);
  m_int(vm, "canal", r.canal);
  m_int(vm, "canal2", r.canal2);
  m_int(vm, "rssi", r.rssi);
  m_txt(vm, "autenticacao", r.autenticacao);
  m_txt(vm, "padrao", r.padrao);
  m_txt(vm, "pais", r.pais);
  m_txt(vm, "ip", r.ip);
  m_txt(vm, "mascara", r.mascara);
  m_txt(vm, "gateway", r.gateway);
  m_txt(vm, "dns1", r.dns[0]);
  m_txt(vm, "dns2", r.dns[1]);
  m_txt(vm, "mac", mac);
  m_int(vm, "prefixo", r.prefixo);
  m_txt(vm, "ip_publico", r.ip_publico);
  fim(vm);
  be_return(vm);
}

// aparelhos() - [{ip, mac, nome, fabricante, tipo, gateway, este, mac_privado, portas,
// servicos, upnp, detalhe, novo, ip_antes}...] em ordem de IP (ate 254; vazia sem
// analise). portas = lista de numeros abertos, ou nil se nao foram verificadas.
static int lan_aparelhos(bvm* vm)
{
  tab5_lan_aparelho_t* it = (tab5_lan_aparelho_t*)heap_caps_malloc(
      sizeof(tab5_lan_aparelho_t) * TAB5_LAN_APARELHOS_MAX, MALLOC_CAP_SPIRAM);
  if (!it) { be_raise(vm, "lan_error", "sem memoria para a lista de aparelhos"); be_return_nil(vm); }
  const int n = tab5_lan_aparelhos(it, TAB5_LAN_APARELHOS_MAX);
  lista_nova(vm);
  for (int i = 0; i < n; ++i) {
    aparelho_mapa(vm, it[i]);
    be_data_push(vm, -2);
    be_pop(vm, 1);
  }
  fim(vm);
  heap_caps_free(it);
  be_return(vm);
}

// vizinhas() - [{ssid, bssid, rssi, canal, canal2, autenticacao, padrao}...]
// as redes em volta (ate 40; vazia sem analise).
static int lan_vizinhas(bvm* vm)
{
  tab5_wifi_vizinha_t* it = (tab5_wifi_vizinha_t*)heap_caps_malloc(
      sizeof(tab5_wifi_vizinha_t) * TAB5_WIFI_MAX_VIZINHAS, MALLOC_CAP_SPIRAM);
  if (!it) { be_raise(vm, "lan_error", "sem memoria para a lista de redes"); be_return_nil(vm); }
  const int n = tab5_lan_vizinhas(it, TAB5_WIFI_MAX_VIZINHAS);
  lista_nova(vm);
  for (int i = 0; i < n; ++i) {
    vizinha_mapa(vm, it[i]);
    be_data_push(vm, -2);
    be_pop(vm, 1);
  }
  fim(vm);
  heap_caps_free(it);
  be_return(vm);
}

// qualidade_resultado() - o ultimo teste de qualidade desta analise, ou nil se
// ainda nao ha. Tempos em ms; dns_ms/dns_max_ms = -1 se falhou; nos saltos, ms = -1
// e "sem resposta".
static int lan_qualidade_resultado(bvm* vm)
{
  tab5_lan_qualidade_t q;
  if (!tab5_lan_qualidade(&q)) { be_return_nil(vm); }
  mapa_novo(vm);
  m_int(vm, "quando", (int)q.quando);
  be_pushstring(vm, "ping_gw");
  ping_mapa(vm, q.ping_gw);
  por(vm);
  be_pushstring(vm, "ping_inet");
  ping_mapa(vm, q.ping_inet);
  por(vm);
  m_txt(vm, "inet_alvo", q.inet_alvo);
  m_int(vm, "dns_ms", q.dns_ms);
  m_int(vm, "dns_max_ms", q.dns_max_ms);
  be_pushstring(vm, "saltos");
  lista_nova(vm);
  for (int i = 0; i < q.n_saltos && i < TAB5_LAN_SALTOS_MAX; ++i) {
    mapa_novo(vm);
    m_txt(vm, "ip", q.saltos[i].ip);
    m_int(vm, "ms", q.saltos[i].ms);
    fim(vm);
    be_data_push(vm, -2);
    be_pop(vm, 1);
  }
  fim(vm);
  por(vm);
  m_bool(vm, "chegou", q.chegou);
  m_int(vm, "down_kbps", (int)q.down_kbps);
  m_int(vm, "down_bytes", (int)q.down_bytes);
  m_int(vm, "down_ms", (int)q.down_ms);
  m_txt(vm, "erro_vel", q.erro_vel);
  fim(vm);
  be_return(vm);
}

// historico() - a comparacao com a analise anterior: {tem_anterior, novos, sumidos,
// mudou_ip}. sumidos = lista de {ip, mac, nome, tipo} (ate 32); novos e mudou_ip sao
// quantos (a lista de quem e vem de aparelhos(): "novo" e "ip_antes").
static int lan_historico(bvm* vm)
{
  tab5_lan_estado_t e;
  tab5_lan_estado(&e);
  tab5_lan_sumido_t* it = (tab5_lan_sumido_t*)heap_caps_malloc(
      sizeof(tab5_lan_sumido_t) * TAB5_LAN_SUMIDOS_MAX, MALLOC_CAP_SPIRAM);
  if (!it) { be_raise(vm, "lan_error", "sem memoria para a lista de sumidos"); be_return_nil(vm); }
  const int n = tab5_lan_sumidos(it, TAB5_LAN_SUMIDOS_MAX);
  mapa_novo(vm);
  m_bool(vm, "tem_anterior", e.tem_anterior);
  m_int(vm, "novos", e.n_novos);
  be_pushstring(vm, "sumidos");
  lista_nova(vm);
  for (int i = 0; i < n; ++i) {
    char mac[18];
    mac_minusculo(it[i].mac, mac);
    mapa_novo(vm);
    m_txt(vm, "ip", it[i].ip);
    m_txt(vm, "mac", mac);
    m_txt(vm, "nome", it[i].nome);
    m_txt(vm, "tipo", tab5_lan_tipo_id(it[i].tipo));
    fim(vm);
    be_data_push(vm, -2);
    be_pop(vm, 1);
  }
  fim(vm);
  por(vm);
  m_int(vm, "mudou_ip", e.n_mudou_ip);
  fim(vm);
  heap_caps_free(it);
  be_return(vm);
}

// versao() - muda a cada passo da analise: so releia e redesenhe quando mudar.
static int lan_versao(bvm* vm)
{
  be_pushint(vm, (bint)tab5_lan_versao());
  be_return(vm);
}

const membro_t BERRY_MOD_LAN[] = {
  { "analisar", lan_analisar }, { "cancelar", lan_cancelar }, { "estado", lan_estado },
  { "resumo", lan_resumo }, { "aparelhos", lan_aparelhos }, { "vizinhas", lan_vizinhas },
  { "versao", lan_versao },
  { "portas", lan_portas }, { "qualidade", lan_qualidade },
  { "qualidade_resultado", lan_qualidade_resultado }, { "historico", lan_historico },
  { nullptr },
};
