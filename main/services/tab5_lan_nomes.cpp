// NOMES DOS APARELHOS E IP PUBLICO - tudo por UM socket UDP (lwIP cru) e um
// parser DNS proprio (tab5_lan_dns.cpp), com todos os limites conferidos: o que chega da rede e
// dado de estranho, nunca confiavel.
//
// A ordem de prioridade do nome (desenho em docs/REDE_ANALISE.md):
//   1. mDNS: pergunta PTR do endereco reverso, UNICAST, direto em ip:5353 (RFC
//      6762 6.7, "legacy unicast": porta de origem que nao e a 5353 recebe a
//      resposta so para ela);
//   2. NetBIOS: pergunta NBSTAT ("quais sao os seus nomes?") em ip:137;
//   3. DNS da rede: PTR, so se esse DNS esta DENTRO da sub-rede (o endereco de
//      um aparelho de casa nunca vai para um DNS publico).
// Em lotes de LOTE aparelhos: no maximo 6 perguntas pendentes de uma vez, que e
// o tamanho da fila de recepcao do socket no lwIP (UDP_RECVMBOX_SIZE).
//
// O IP publico: A myip.opendns.com @208.67.222.222; se falhar, TXT CH
// whoami.cloudflare @1.1.1.1. Sem TLS e sem nenhum dado do usuario.
#include "tab5_lan_interno.hpp"
#include "tab5_lan_dns.hpp"      // montar e ler pacotes DNS

#include "esp_log.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include <strings.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>

static const char* TAG = "lan_nomes";

#define PORTA_DNS   53
#define PORTA_MDNS  5353
#define PORTA_NBNS  137

#define LOTE            3       // aparelhos por lote (2 perguntas cada = 6 pendentes)
#define PENDENTES_MAX   6
#define ESPERA_LOTE_MS  350     // quanto esperar mDNS e NetBIOS de um lote
#define ESPERA_DNS_MS   250     // e o PTR no DNS da rede
#define ESPERA_PUBLICO_MS 1500  // cada servidor de IP publico

// Os pacotes (so a tarefa da analise usa): na PSRAM pelo linker.lf.
static uint8_t s_tx[300];
static uint8_t s_rx[1500];

// ---------------------------------------------------------------------------
// MONTAR PERGUNTAS
// ---------------------------------------------------------------------------
// PTR de "192.168.0.7" = "7.0.168.192.in-addr.arpa".
static size_t montar_ptr(uint16_t id, bool recursao, uint32_t ip_n)
{
  const uint8_t* b = (const uint8_t*)&ip_n;
  char nome[40];
  snprintf(nome, sizeof(nome), "%u.%u.%u.%u.in-addr.arpa", b[3], b[2], b[1], b[0]);
  return lan_dns_montar_pergunta(s_tx, sizeof(s_tx), id, recursao, nome, LAN_DNS_TIPO_PTR, LAN_DNS_CLASSE_IN);
}

// NBSTAT: o nome "*" (e 15 zeros) em codigo de primeiro nivel: cada byte vira
// duas letras (nibble + 'A'). "*" = 0x2A -> "CK"; 0x00 -> "AA".
static size_t montar_nbstat(uint16_t id)
{
  lan_dns_cabecalho(s_tx, id, 0x0000);
  uint8_t* p = s_tx + 12;
  *p++ = 32;
  *p++ = 'C'; *p++ = 'K';
  for (int i = 0; i < 15; ++i) { *p++ = 'A'; *p++ = 'A'; }
  *p++ = 0;
  lan_dns_escrever16(p, LAN_DNS_TIPO_NBSTAT); p += 2;
  lan_dns_escrever16(p, LAN_DNS_CLASSE_IN);   p += 2;
  return (size_t)(p - s_tx);
}

// ---------------------------------------------------------------------------
// ENVIAR E RECEBER
// ---------------------------------------------------------------------------
static int abrir_socket(void)
{
  const int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
  if (s < 0) { return -1; }
  // Cada leitura espera no maximo 100 ms: o laco confere o cancelamento a cada volta.
  struct timeval tv = { 0, 100 * 1000 };
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  return s;
}

static void enviar(int s, uint32_t ip_n, uint16_t porta, size_t n)
{
  struct sockaddr_in a = { };
  a.sin_family = AF_INET;
  a.sin_port = htons(porta);
  a.sin_addr.s_addr = ip_n;
  sendto(s, s_tx, n, 0, (struct sockaddr*)&a, sizeof(a));
}

// Descarta o que sobrou de um lote anterior (sem esperar).
static void esvaziar(int s)
{
  while (recvfrom(s, s_rx, sizeof(s_rx), MSG_DONTWAIT, nullptr, nullptr) > 0) { }
}

// Uma pergunta esperando resposta.
typedef struct {
  uint32_t esperado_n;   // de quem a resposta tem que vir (o aparelho, ou o DNS)
  uint16_t porta;        // e de que porta
  uint16_t id;
  uint8_t  tipo;         // 0 mDNS, 1 NetBIOS, 2 DNS (prioridade: menor ganha)
  int8_t   quem;         // posicao do aparelho no lote
} pendente_t;

enum { Q_MDNS = 0, Q_NBNS = 1, Q_DNS = 2, Q_N = 3 };

// Um datagrama (ate 100 ms) em s_rx. 0 = nada chegou. De quem veio, em *ip_n e *porta.
static int receber(int s, uint32_t* ip_n, uint16_t* porta)
{
  struct sockaddr_in de = { };
  socklen_t tam = sizeof(de);
  const int n = recvfrom(s, s_rx, sizeof(s_rx), 0, (struct sockaddr*)&de, &tam);
  if (n <= 0) { return 0; }
  *ip_n = de.sin_addr.s_addr;
  *porta = ntohs(de.sin_port);
  return n;
}

// O nome que a resposta traz (conforme o tipo da pergunta). false = nao serve.
static bool nome_da_resposta(const pendente_t& q, int n, char* out)
{
  size_t rd = 0, len = 0;
  char bruto[LAN_DNS_NOME_MAX + 1];
  if (q.tipo == Q_NBNS) {
    // NBSTAT: [n nomes][nome(15) sufixo(1) flags(2)] x n. Vale o primeiro nome
    // unico (nao de grupo) com sufixo 0x00: o nome da estacao.
    if (!lan_dns_achar_resposta(s_rx, (size_t)n, q.id, LAN_DNS_TIPO_NBSTAT, &rd, &len) || len < 1) { return false; }
    const unsigned total = s_rx[rd];
    int escolhido = -1;
    for (unsigned i = 0; i < total && 1 + (i + 1) * 18 <= len; ++i) {
      const uint8_t* e = s_rx + rd + 1 + i * 18;
      if (e[15] != 0x00) { continue; }
      if (!(e[16] & 0x80)) { escolhido = (int)i; break; }   // bit de grupo apagado
      if (escolhido < 0) { escolhido = (int)i; }
    }
    if (escolhido < 0) { return false; }
    memcpy(bruto, s_rx + rd + 1 + (unsigned)escolhido * 18, 15);
    size_t k = 15;
    while (k > 0 && (bruto[k - 1] == ' ' || bruto[k - 1] == '\0')) { --k; }
    return lan_dns_limpar_nome(bruto, k, out);
  }
  // mDNS e DNS: o PTR devolve o nome do aparelho.
  if (!lan_dns_achar_resposta(s_rx, (size_t)n, q.id, LAN_DNS_TIPO_PTR, &rd, &len)) { return false; }
  if (!lan_dns_ler_nome(s_rx, (size_t)n, rd, bruto, sizeof(bruto))) { return false; }
  return lan_dns_limpar_nome(bruto, strlen(bruto), out);
}

// ---------------------------------------------------------------------------
// ETAPA "NOMES"
// ---------------------------------------------------------------------------
// Escuta ate 'ms' (ou ate nao sobrar pergunta) e guarda os nomes em
// achado[tipo][quem]. A resposta de prioridade melhor que a de um aparelho ja
// atendido encerra as perguntas piores dele. false = cancelada.
static bool escutar(fundo_t* f, int s, pendente_t* pend, int* n_pend, uint32_t ms,
                    char achado[Q_N][LOTE][TAB5_LAN_NOME])
{
  const int64_t fim = esp_timer_get_time() + (int64_t)ms * 1000;
  while (*n_pend > 0 && esp_timer_get_time() < fim) {
    if (!fundo_rodando(f)) { return false; }
    uint32_t ip_n = 0;
    uint16_t porta = 0;
    const int n = receber(s, &ip_n, &porta);
    if (n < 12) { continue; }
    // De quem e? So vale a resposta de quem foi perguntado, da porta certa e com o id certo.
    int p = -1;
    for (int i = 0; i < *n_pend; ++i) {
      if (pend[i].esperado_n == ip_n && pend[i].porta == porta && pend[i].id == lan_dns_ler16(s_rx)) { p = i; break; }
    }
    if (p < 0) { continue; }
    const pendente_t q = pend[p];
    pend[p] = pend[--*n_pend];                       // essa pergunta foi respondida
    if (!nome_da_resposta(q, n, achado[q.tipo][q.quem])) { continue; }
    // Achou: as perguntas de prioridade pior desse aparelho nao fazem mais falta.
    for (int i = 0; i < *n_pend;) {
      if (pend[i].quem == q.quem && pend[i].tipo > q.tipo) { pend[i] = pend[--*n_pend]; } else { ++i; }
    }
  }
  return true;
}

static void adicionar_pendente(pendente_t* pend, int* n, uint32_t esperado_n, uint16_t porta, uint16_t id, uint8_t tipo, int quem)
{
  pend[(*n)++] = { esperado_n, porta, id, tipo, (int8_t)quem };
}

// O nome e a fonte de volta no aparelho (sob a trava).
static void gravar_nome(int i, const char* nome, char fonte)
{
  Trava::Guarda g(g_lan_trava);
  snprintf(g_lan.aparelhos[i].nome, sizeof(g_lan.aparelhos[i].nome), "%s", nome);
  g_lan.aparelhos[i].fonte = fonte;
  ++g_lan_versao;
}

bool lan_nomes_resolver(fundo_t* f, int pct_ini, int pct_fim)
{
  // Do resumo: a sub-rede e o DNS (so conta o que esta dentro dela).
  uint32_t dns_n = 0;
  int total = 0;
  {
    Trava::Guarda g(g_lan_trava);
    struct in_addr ip, mascara, dns;
    if (inet_pton(AF_INET, g_lan.resumo.ip, &ip) == 1 && inet_pton(AF_INET, g_lan.resumo.mascara, &mascara) == 1) {
      for (int i = 0; i < 2; ++i) {
        if (inet_pton(AF_INET, g_lan.resumo.dns[i], &dns) == 1 && dns.s_addr
         && (dns.s_addr & mascara.s_addr) == (ip.s_addr & mascara.s_addr)) { dns_n = dns.s_addr; break; }
      }
    }
    total = g_lan.n_aparelhos;
  }
  const int s = abrir_socket();
  if (s < 0) { ESP_LOGW(TAG, "sem socket UDP"); return true; }   // sem nomes, o resto segue

  bool seguir = true;
  int olhados = 0;
  for (int base = 0; base < total && seguir; ) {
    // Os proximos LOTE aparelhos que ainda nao tem nome (o proprio Tab5 ja tem).
    int idx[LOTE];
    uint32_t ip_n[LOTE];
    int n = 0;
    {
      Trava::Guarda g(g_lan_trava);
      for (; base < total && n < LOTE; ++base) {
        const tab5_lan_aparelho_t& a = g_lan.aparelhos[base];
        struct in_addr ip;
        if (a.nome[0] || inet_pton(AF_INET, a.ip, &ip) != 1) { continue; }
        idx[n] = base;
        ip_n[n++] = ip.s_addr;
      }
    }
    if (n == 0) { break; }

    char achado[Q_N][LOTE][TAB5_LAN_NOME] = { };
    pendente_t pend[PENDENTES_MAX];
    int n_pend = 0;
    esvaziar(s);
    for (int i = 0; i < n; ++i) {
      uint16_t id = lan_dns_novo_id();
      size_t tam = montar_ptr(id, false, ip_n[i]);
      if (tam) { enviar(s, ip_n[i], PORTA_MDNS, tam); adicionar_pendente(pend, &n_pend, ip_n[i], PORTA_MDNS, id, Q_MDNS, i); }
      id = lan_dns_novo_id();
      tam = montar_nbstat(id);
      enviar(s, ip_n[i], PORTA_NBNS, tam);
      adicionar_pendente(pend, &n_pend, ip_n[i], PORTA_NBNS, id, Q_NBNS, i);
    }
    seguir = escutar(f, s, pend, &n_pend, ESPERA_LOTE_MS, achado);

    // Quem ficou sem nome pergunta ao DNS da rede (se ele esta na sub-rede).
    if (seguir && dns_n) {
      n_pend = 0;
      for (int i = 0; i < n; ++i) {
        if (achado[Q_MDNS][i][0] || achado[Q_NBNS][i][0]) { continue; }
        const uint16_t id = lan_dns_novo_id();
        const size_t tam = montar_ptr(id, true, ip_n[i]);
        if (!tam) { continue; }
        enviar(s, dns_n, PORTA_DNS, tam);
        adicionar_pendente(pend, &n_pend, dns_n, PORTA_DNS, id, Q_DNS, i);
      }
      seguir = escutar(f, s, pend, &n_pend, ESPERA_DNS_MS, achado);
    }
    if (!seguir) { break; }

    // O melhor nome de cada um, pela ordem de prioridade.
    static const char FONTES[Q_N] = { 'm', 'n', 'd' };
    for (int i = 0; i < n; ++i) {
      for (int t = 0; t < Q_N; ++t) {
        if (achado[t][i][0]) { gravar_nome(idx[i], achado[t][i], FONTES[t]); break; }
      }
    }
    olhados = base;
    {
      const int pct = pct_ini + (pct_fim - pct_ini) * olhados / (total > 0 ? total : 1);
      Trava::Guarda g(g_lan_trava);
      g_lan.est.pct = (uint8_t)pct;
      ++g_lan_versao;
    }
    fundo_estado(f, pct_ini + (pct_fim - pct_ini) * olhados / (total > 0 ? total : 1), "nomes");
    fundo_atividade(f);
  }
  close(s);
  return seguir && fundo_rodando(f);
}

// ---------------------------------------------------------------------------
// IP PUBLICO
// ---------------------------------------------------------------------------
// Faz uma pergunta e espera a resposta do servidor. true = 'out' tem o IPv4.
static bool perguntar_ip(fundo_t* f, int s, const char* servidor, const char* nome, uint16_t tipo, uint16_t classe, char* out)
{
  struct in_addr srv;
  if (inet_pton(AF_INET, servidor, &srv) != 1) { return false; }
  const uint16_t id = lan_dns_novo_id();
  const size_t tam = lan_dns_montar_pergunta(s_tx, sizeof(s_tx), id, true, nome, tipo, classe);
  if (!tam) { return false; }
  esvaziar(s);
  enviar(s, srv.s_addr, PORTA_DNS, tam);
  const int64_t fim = esp_timer_get_time() + (int64_t)ESPERA_PUBLICO_MS * 1000;
  while (esp_timer_get_time() < fim) {
    if (!fundo_rodando(f)) { return false; }
    uint32_t ip_n = 0;
    uint16_t porta = 0;
    const int n = receber(s, &ip_n, &porta);
    if (n < 12 || ip_n != srv.s_addr || porta != PORTA_DNS) { continue; }
    size_t rd = 0, len = 0;
    if (!lan_dns_achar_resposta(s_rx, (size_t)n, id, tipo, &rd, &len)) { continue; }
    char txt[16] = "";
    if (tipo == LAN_DNS_TIPO_A) {
      if (len != 4) { continue; }
      struct in_addr a;
      memcpy(&a, s_rx + rd, 4);
      inet_ntop(AF_INET, &a, txt, sizeof(txt));
    } else {
      // TXT: [tamanho][texto]; o IP vem como texto.
      if (len < 2 || s_rx[rd] != len - 1 || len - 1 >= sizeof(txt)) { continue; }
      memcpy(txt, s_rx + rd + 1, len - 1);
      txt[len - 1] = '\0';
      struct in_addr a;
      if (inet_pton(AF_INET, txt, &a) != 1) { continue; }   // so um IPv4 de verdade
    }
    snprintf(out, 16, "%s", txt);
    return true;
  }
  return false;
}

bool lan_ip_publico(fundo_t* f, char* out)
{
  out[0] = '\0';
  const int s = abrir_socket();
  if (s < 0) { return false; }
  bool ok = perguntar_ip(f, s, "208.67.222.222", "myip.opendns.com", LAN_DNS_TIPO_A, LAN_DNS_CLASSE_IN, out);
  if (!ok && fundo_rodando(f)) {
    ok = perguntar_ip(f, s, "1.1.1.1", "whoami.cloudflare", LAN_DNS_TIPO_TXT, LAN_DNS_CLASSE_CH, out);
  }
  close(s);
  return ok;
}
