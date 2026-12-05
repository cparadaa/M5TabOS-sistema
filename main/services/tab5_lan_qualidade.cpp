// ACAO QUALIDADE - ping, DNS, traceroute e velocidade (ver docs/REDE_ANALISE.md,
// "Qualidade"), mais o IP publico por HTTPS de reserva. Contratos:
// lan_qualidade_executar e lan_ip_publico_https em tab5_lan_interno.hpp.
//
// Barra: ping do gateway 0-20, da internet 20-40, DNS 40-45, traceroute 45-70,
// velocidade 70-97 (o salvar, 97-100, e do tab5_lan.cpp).
//
// Falha de uma parte (sem internet, sem DNS, velocidade) NAO e erro da acao: fica
// nos campos (-1, 0, erro_vel) e as outras partes seguem. Cancelamento: tudo aqui
// pergunta fundo_rodando (os pings, o traceroute e o download por 'parar_f').
#include "tab5_lan_interno.hpp"
#include "tab5_lan_dns.hpp"      // montar e ler pacotes DNS
#include "tab5_rede.hpp"         // ping, traceroute, HTTP

#include "esp_timer.h"
#include "lwip/sockets.h"
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define ALVO_INTERNET_1   "1.1.1.1"
#define ALVO_INTERNET_2   "8.8.8.8"     // reserva do ping e alvo do traceroute
#define PINGS             20
#define PING_INTERVALO_MS 200
#define PING_ESPERA_MS    1000
#define DNS_ESPERA_MS     1500          // por pergunta
#define VEL_URL           "https://speed.cloudflare.com/__down?bytes=20000000"
#define VEL_DESCARTE_MS   1000          // o 1o segundo (partida lenta do TCP) nao conta
#define VEL_CORTE_MS      8000          // para de baixar aqui
#define TRACE_URL         "https://speed.cloudflare.com/cdn-cgi/trace"

// A tarefa do fundo que roda a acao (so uma por vez). O 'parar' das funcoes de
// tab5_rede.hpp nao leva contexto: por isso o ponteiro fica aqui.
static fundo_t* s_f = nullptr;
// Pacotes do DNS (so a tarefa da acao usa): na PSRAM pelo linker.lf.
static uint8_t s_tx[300];
static uint8_t s_rx[1500];

static bool parar_f(void) { return !fundo_rodando(s_f); }

// Guarda o resultado (parcial ou final) em g_lan para quem mostra ir vendo.
static void gravar(const tab5_lan_qualidade_t& q)
{
  Trava::Guarda g(g_lan_trava);
  g_lan.qualidade = q;
  ++g_lan_versao;
}

// ---------------------------------------------------------------------------
// DNS - pergunta direta ao DNS da rede (sem cache do aparelho)
// ---------------------------------------------------------------------------
// Tempo (ms) que o servidor levou para responder o A de 'nome'; -1 = nao respondeu
// (ou cancelaram).
static int dns_tempo(int s, const struct in_addr& srv, const char* nome)
{
  const uint16_t id = lan_dns_novo_id();
  const size_t tam = lan_dns_montar_pergunta(s_tx, sizeof(s_tx), id, true, nome, LAN_DNS_TIPO_A, LAN_DNS_CLASSE_IN);
  if (!tam) { return -1; }
  // Esvazia o que sobrou de uma pergunta anterior.
  while (recv(s, s_rx, sizeof(s_rx), MSG_DONTWAIT) > 0) { }
  struct sockaddr_in a = { };
  a.sin_family = AF_INET;
  a.sin_port = htons(53);
  a.sin_addr = srv;
  const int64_t t0 = esp_timer_get_time();
  if (sendto(s, s_tx, tam, 0, (struct sockaddr*)&a, sizeof(a)) < 0) { return -1; }
  while (esp_timer_get_time() - t0 < (int64_t)DNS_ESPERA_MS * 1000) {
    if (!fundo_rodando(s_f)) { return -1; }
    struct sockaddr_in de;
    socklen_t dl = sizeof(de);
    const int n = recvfrom(s, s_rx, sizeof(s_rx), 0, (struct sockaddr*)&de, &dl);   // espera ate 100 ms
    if (n < 12 || de.sin_addr.s_addr != srv.s_addr) { continue; }
    size_t rd = 0, len = 0;
    if (!lan_dns_achar_resposta(s_rx, (size_t)n, id, LAN_DNS_TIPO_A, &rd, &len) || len != 4) { continue; }
    return (int)((esp_timer_get_time() - t0) / 1000);
  }
  return -1;
}

// Pergunta 3 nomes e grava a mediana e o maior tempo (so dos que responderam) em q.
// Nenhum respondeu: os dois ficam em -1.
static void medir_dns(tab5_lan_qualidade_t* q, const char* servidor, int pct_ini, int pct_fim)
{
  static const char* const NOMES[3] = { "example.com", "wikipedia.org", "cloudflare.com" };
  q->dns_ms = -1;
  q->dns_max_ms = -1;
  struct in_addr srv;
  if (inet_pton(AF_INET, servidor, &srv) != 1 || srv.s_addr == 0) { return; }
  const int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
  if (s < 0) { return; }
  struct timeval tv = { 0, 100 * 1000 };   // cada leitura espera ate 100 ms: o cancelamento chega logo
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  int ms[3];
  int ok = 0;
  for (int i = 0; i < 3 && fundo_rodando(s_f); ++i) {
    lan_progresso(pct_ini + (pct_fim - pct_ini) * i / 3, LAN_E_DNS);
    const int t = dns_tempo(s, srv, NOMES[i]);
    if (t >= 0) { ms[ok++] = t; }
  }
  close(s);
  if (!ok) { return; }
  // Ordena (no maximo 3) e pega o do meio; com 2 respostas, o maior delas.
  for (int i = 1; i < ok; ++i) {
    for (int j = i; j > 0 && ms[j] < ms[j - 1]; --j) { const int x = ms[j]; ms[j] = ms[j - 1]; ms[j - 1] = x; }
  }
  q->dns_ms = ms[ok / 2];
  q->dns_max_ms = ms[ok - 1];
}

// ---------------------------------------------------------------------------
// TRACEROUTE - cada salto chega aqui na hora e ja vai para g_lan
// ---------------------------------------------------------------------------
typedef struct {
  tab5_lan_qualidade_t* q;
  int                   pct_ini, pct_fim;
} trace_ctx_t;

static void ao_salto(const tab5_rede_salto_t* sl, void* ctx)
{
  trace_ctx_t* c = (trace_ctx_t*)ctx;
  if (c->q->n_saltos >= TAB5_LAN_SALTOS_MAX) { return; }
  tab5_lan_salto_t& d = c->q->saltos[c->q->n_saltos++];
  snprintf(d.ip, sizeof(d.ip), "%s", sl->ip);
  d.ms = -1;                                            // o primeiro tempo que veio das 3 sondas
  for (int k = 0; k < 3; ++k) { if (sl->ms[k] >= 0) { d.ms = sl->ms[k]; break; } }
  gravar(*c->q);
  lan_progresso(c->pct_ini + (c->pct_fim - c->pct_ini) * sl->ttl / TAB5_LAN_SALTOS_MAX, LAN_E_TRACEROUTE);
}

// ---------------------------------------------------------------------------
// VELOCIDADE - download de 20 MB que se corta aos 8 s
// ---------------------------------------------------------------------------
typedef struct {
  int64_t  t0;            // chegada do 1o pedaco (o aperto de mao do TLS nao conta)
  int64_t  t_medida;      // quando acabou o descarte; 0 = ainda descartando
  int64_t  t_fim;         // chegada do ultimo pedaco contado
  uint32_t bytes;         // contados depois do descarte
  int64_t  t_barra;       // ultima vez que a barra andou
} vel_ctx_t;

// Chamada a cada pedaco (ate 16 KB) do corpo. false = chega: cortou, ou cancelaram.
static bool ao_pedaco(const char*, int n, void* ctx)
{
  vel_ctx_t* v = (vel_ctx_t*)ctx;
  if (!fundo_rodando(s_f)) { return false; }
  const int64_t agora = esp_timer_get_time();
  if (!v->t0) { v->t0 = agora; }
  const int64_t desde_ms = (agora - v->t0) / 1000;
  if (!v->t_medida) {
    // Ainda no 1o segundo: so descarta. O primeiro pedaco depois dele abre a medida.
    if (desde_ms >= VEL_DESCARTE_MS) { v->t_medida = agora; v->t_fim = agora; }
    return true;
  }
  v->bytes += (uint32_t)n;
  v->t_fim = agora;
  if (agora - v->t_barra >= 500 * 1000) {
    v->t_barra = agora;
    lan_progresso(70 + (int)(27 * (desde_ms < VEL_CORTE_MS ? desde_ms : VEL_CORTE_MS) / VEL_CORTE_MS), LAN_E_VELOCIDADE);
  }
  return desde_ms < VEL_CORTE_MS;
}

static void medir_velocidade(tab5_lan_qualidade_t* q)
{
  vel_ctx_t v = { };
  tab5_rede_http_t info;
  const bool ok = tab5_rede_http(VEL_URL, false, ao_pedaco, &v, &info, parar_f);
  if (!fundo_rodando(s_f)) { return; }                  // cancelada: quem chama sai
  if (!ok) {
    snprintf(q->erro_vel, sizeof(q->erro_vel), "%s", info.erro);
  } else if (info.status != 200) {
    snprintf(q->erro_vel, sizeof(q->erro_vel), "HTTP %d", info.status);
  } else if (v.t_fim <= v.t_medida) {
    snprintf(q->erro_vel, sizeof(q->erro_vel), "%s", "poucos dados para medir");
  } else {
    q->down_bytes = v.bytes;
    q->down_ms = (uint32_t)((v.t_fim - v.t_medida) / 1000);
    q->down_kbps = (uint32_t)((uint64_t)v.bytes * 8 / q->down_ms);   // bits por ms = kbit/s
  }
}

// ---------------------------------------------------------------------------
// A ACAO
// ---------------------------------------------------------------------------
bool lan_qualidade_executar(fundo_t* f)
{
  s_f = f;
  char gateway[16], dns[TAB5_REDE_IP_TXT];
  {
    Trava::Guarda g(g_lan_trava);
    snprintf(gateway, sizeof(gateway), "%s", g_lan.resumo.gateway);
    snprintf(dns, sizeof(dns), "%s", g_lan.resumo.dns[0]);
  }
  tab5_lan_qualidade_t q = { };
  q.dns_ms = -1;
  q.dns_max_ms = -1;
  gravar(q);   // zera o teste anterior na vista de quem esta olhando

  // ---- ping do gateway (0-20) ----
  lan_progresso(0, LAN_E_PING);
  tab5_rede_ping(gateway, PINGS, PING_INTERVALO_MS, PING_ESPERA_MS, &q.ping_gw, parar_f);
  gravar(q);
  if (!lan_pode_seguir(false)) { return false; }

  // ---- ping da internet (20-40): 1.1.1.1 e, se perdeu tudo, 8.8.8.8 ----
  lan_progresso(20, LAN_E_PING);
  snprintf(q.inet_alvo, sizeof(q.inet_alvo), "%s", ALVO_INTERNET_1);
  tab5_rede_ping(q.inet_alvo, PINGS, PING_INTERVALO_MS, PING_ESPERA_MS, &q.ping_inet, parar_f);
  if (q.ping_inet.recebidos == 0 && fundo_rodando(f)) {
    lan_progresso(30, LAN_E_PING);
    snprintf(q.inet_alvo, sizeof(q.inet_alvo), "%s", ALVO_INTERNET_2);
    tab5_rede_ping(q.inet_alvo, PINGS, PING_INTERVALO_MS, PING_ESPERA_MS, &q.ping_inet, parar_f);
  }
  gravar(q);
  if (!lan_pode_seguir(false)) { return false; }

  // ---- DNS da rede (40-45) ----
  medir_dns(&q, dns, 40, 45);
  gravar(q);
  if (!lan_pode_seguir(false)) { return false; }

  // ---- traceroute (45-70): os saltos vao entrando em g_lan ----
  lan_progresso(45, LAN_E_TRACEROUTE);
  trace_ctx_t tc = { &q, 45, 70 };
  q.chegou = tab5_rede_traceroute(ALVO_INTERNET_2, TAB5_LAN_SALTOS_MAX, ao_salto, &tc, parar_f) > 0;
  gravar(q);
  if (!lan_pode_seguir(false)) { return false; }

  // ---- velocidade (70-97): sem internet nao adianta tentar (esperaria o prazo do HTTP) ----
  lan_progresso(70, LAN_E_VELOCIDADE);
  if (q.ping_inet.recebidos == 0) {
    snprintf(q.erro_vel, sizeof(q.erro_vel), "%s", "sem internet");
  } else {
    medir_velocidade(&q);
  }
  gravar(q);
  if (!lan_pode_seguir(false)) { return false; }
  lan_progresso(97, LAN_E_VELOCIDADE);
  return true;
}

// ---------------------------------------------------------------------------
// IP PUBLICO POR HTTPS (reserva do DNS)
// ---------------------------------------------------------------------------
bool lan_ip_publico_https(fundo_t* f, char* out)
{
  out[0] = '\0';
  s_f = f;
  tab5_rede_http_t info;
  char* texto = tab5_rede_http_texto(TRACE_URL, 512, &info, parar_f);
  if (!texto) { return false; }
  bool achou = false;
  if (info.status == 200) {
    // O texto e "chave=valor" por linha; interessa a linha "ip=".
    const char* p = texto;
    while (p && *p) {
      if (!strncmp(p, "ip=", 3)) {
        const char* ini = p + 3;
        const char* fim = ini;
        while (*fim && *fim != '\n' && *fim != '\r') { ++fim; }
        char cand[16];
        struct in_addr a;
        // Cabe em 15 e e um IPv4 de verdade (IPv6 ou lixo nao serve).
        if (fim - ini < (int)sizeof(cand)) {
          memcpy(cand, ini, (size_t)(fim - ini));
          cand[fim - ini] = '\0';
          if (inet_pton(AF_INET, cand, &a) == 1) { snprintf(out, 16, "%s", cand); achou = true; }
        }
        break;
      }
      p = strchr(p, '\n');
      if (p) { ++p; }
    }
  }
  free(texto);
  return achou && fundo_rodando(f);
}
