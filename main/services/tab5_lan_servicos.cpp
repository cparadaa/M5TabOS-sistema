// ETAPA SERVICOS - SSDP (M-SEARCH e o XML do aparelho) e mDNS multicast, para saber
// o que cada aparelho oferece (ver docs/REDE_ANALISE.md, "SSDP" e "mDNS multicast").
// Contrato: lan_servicos_executar em tab5_lan_interno.hpp.
//
// Um socket UDP efemero so (sem bind na 1900 nem na 5353 e sem entrar em grupo
// multicast): mandamos as perguntas para o grupo e os aparelhos respondem direto
// para a nossa porta (no mDNS isso e o "legacy unicast", RFC 6762 6.7).
//   1. SSDP: M-SEARCH "upnp:rootdevice" (nunca ssdp:all: a fila UDP do lwIP so
//      guarda 6 pacotes), 2 vezes, escuta de 2 s; depois baixa o XML de cada
//      aparelho que mandou LOCATION (via lan_http_get);
//   2. mDNS: uma pergunta PTR por tipo de servico (13), ~300 ms cada.
// Tudo o que chega da rede e dado de estranho: limites conferidos, textos limpos.
#include "tab5_lan_interno.hpp"
#include "tab5_lan_dns.hpp"      // montar e ler pacotes DNS

#include "esp_log.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include <strings.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>

static const char* TAG = "lan_servicos";

#define PORTA_SSDP       1900
#define PORTA_MDNS       5353
#define GRUPO_SSDP       "239.255.255.250"
#define GRUPO_MDNS       "224.0.0.251"

#define SSDP_ENTRE_MS    300      // entre o 1o e o 2o M-SEARCH
#define SSDP_ESCUTA_MS   2000     // escuta depois do 2o
#define MDNS_ESPERA_MS   300      // por tipo de servico
#define XML_MAX          8192     // bytes lidos de cada XML
#define XML_PRAZO_MS     2000
#define XML_POR_ANALISE  12       // quantos XML no maximo
#define URL_MAX          96

// Os pacotes e o XML (so a tarefa da analise usa): na PSRAM pelo linker.lf.
static uint8_t s_tx[300];
static uint8_t s_rx[1501];        // +1 para o '\0' do texto do SSDP
static char    s_xml[XML_MAX];

// Os LOCATION achados (um por aparelho).
typedef struct {
  int  idx;                       // posicao em g_lan.aparelhos
  char url[URL_MAX];
} localizacao_t;
static localizacao_t s_loc[XML_POR_ANALISE];
static int s_n_loc;

// ---------------------------------------------------------------------------
// AJUDAS
// ---------------------------------------------------------------------------
// O aparelho (da lista, menos o Tab5) que tem esse IP. -1 = nao e de nenhum.
static int indice_do_ip(uint32_t ip_n)
{
  struct in_addr a;
  a.s_addr = ip_n;
  char txt[16];
  if (!inet_ntop(AF_INET, &a, txt, sizeof(txt))) { return -1; }
  Trava::Guarda g(g_lan_trava);
  for (int i = 0; i < g_lan.n_aparelhos; ++i) {
    if (!strcmp(g_lan.aparelhos[i].ip, txt)) { return (g_lan.aparelhos[i].flags & LAN_F_ESTE) ? -1 : i; }
  }
  return -1;
}

// Texto -> nome limpo (UTF-8 valido, sem controles; quebra de linha e tab viram
// espaco; sem espaco nas pontas). false = nada aproveitavel.
static bool limpar_texto(const char* ini, size_t n, char* out)
{
  char tmp[TAB5_LAN_NOME * 3];
  if (n >= sizeof(tmp)) { n = sizeof(tmp) - 1; }
  for (size_t i = 0; i < n; ++i) {
    const char c = ini[i];
    tmp[i] = (c == '\r' || c == '\n' || c == '\t') ? ' ' : c;
  }
  size_t a = 0, b = n;
  while (a < b && tmp[a] == ' ') { ++a; }
  while (b > a && tmp[b - 1] == ' ') { --b; }
  return b > a && lan_dns_limpar_nome(tmp + a, b - a, out);
}

// O socket UDP dos dois assuntos: leitura de 100 ms por vez (o laco confere o
// cancelamento a cada volta) e saida multicast pela nossa interface.
static int abrir_socket(uint32_t ip_proprio_n)
{
  const int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
  if (s < 0) { return -1; }
  struct timeval tv = { 0, 100 * 1000 };
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  struct in_addr nossa;
  nossa.s_addr = ip_proprio_n;
  setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, &nossa, sizeof(nossa));
  return s;
}

static void definir_ttl(int s, uint8_t ttl)
{
  setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
}

static void enviar_grupo(int s, const char* grupo, uint16_t porta, const void* dados, size_t n)
{
  struct sockaddr_in a = { };
  a.sin_family = AF_INET;
  a.sin_port = htons(porta);
  inet_pton(AF_INET, grupo, &a.sin_addr);
  if (sendto(s, dados, n, 0, (struct sockaddr*)&a, sizeof(a)) < 0) { ESP_LOGW(TAG, "sendto %s falhou", grupo); }
}

// Um datagrama (ate 100 ms) em s_rx. 0 = nada chegou. De quem veio, em *ip_n.
static int receber(int s, uint32_t* ip_n)
{
  struct sockaddr_in de = { };
  socklen_t tam = sizeof(de);
  const int n = recvfrom(s, s_rx, sizeof(s_rx) - 1, 0, (struct sockaddr*)&de, &tam);
  if (n <= 0) { return 0; }
  s_rx[n] = '\0';
  *ip_n = de.sin_addr.s_addr;
  return n;
}

static void esvaziar(int s)
{
  while (recvfrom(s, s_rx, sizeof(s_rx) - 1, MSG_DONTWAIT, nullptr, nullptr) > 0) { }
}

// ---------------------------------------------------------------------------
// SSDP
// ---------------------------------------------------------------------------
static const char MSEARCH[] =
  "M-SEARCH * HTTP/1.1\r\n"
  "HOST: 239.255.255.250:1900\r\n"
  "MAN: \"ssdp:discover\"\r\n"
  "MX: 1\r\n"
  "ST: upnp:rootdevice\r\n"
  "\r\n";

// O valor do cabecalho 'nome' (com os dois pontos, ex. "LOCATION:") em txt[0..n).
static bool valor_cabecalho(const char* txt, size_t n, const char* nome, char* out, size_t cap)
{
  const size_t m = strlen(nome);
  for (size_t i = 0; i + m <= n; ++i) {
    if (i > 0 && txt[i - 1] != '\n') { continue; }          // so no comeco de uma linha
    if (strncasecmp(txt + i, nome, m) != 0) { continue; }
    size_t j = i + m;
    while (j < n && (txt[j] == ' ' || txt[j] == '\t')) { ++j; }
    size_t k = 0;
    while (j < n && txt[j] != '\r' && txt[j] != '\n' && k + 1 < cap) { out[k++] = txt[j++]; }
    out[k] = '\0';
    return k > 0;
  }
  return false;
}

// Escuta 'ms' de respostas do M-SEARCH: marca LAN_F_SSDP e guarda o LOCATION
// (um por aparelho). Devolve false se cancelaram; *respostas soma as validas.
static bool ssdp_escutar(fundo_t* f, int s, uint32_t ms, int* respostas)
{
  const int64_t fim = esp_timer_get_time() + (int64_t)ms * 1000;
  while (esp_timer_get_time() < fim) {
    if (!fundo_rodando(f)) { return false; }
    uint32_t ip_n = 0;
    const int n = receber(s, &ip_n);
    if (n < 12 || strncmp((const char*)s_rx, "HTTP/1.", 7) != 0) { continue; }
    const int idx = indice_do_ip(ip_n);
    if (idx < 0) { continue; }
    ++*respostas;
    {
      Trava::Guarda g(g_lan_trava);
      g_lan.aparelhos[idx].flags |= LAN_F_SSDP;
      ++g_lan_versao;
    }
    bool ja_tem = false;
    for (int i = 0; i < s_n_loc; ++i) { if (s_loc[i].idx == idx) { ja_tem = true; break; } }
    char url[URL_MAX];
    if (ja_tem || s_n_loc >= XML_POR_ANALISE || !valor_cabecalho((const char*)s_rx, (size_t)n, "LOCATION:", url, sizeof(url))) { continue; }
    s_loc[s_n_loc].idx = idx;
    snprintf(s_loc[s_n_loc].url, sizeof(s_loc[s_n_loc].url), "%s", url);
    ++s_n_loc;
  }
  return true;
}

// "http://IP[:porta]/caminho" -> porta e caminho. So http://, e o host tem que ser
// o IP que respondeu (o aparelho nao nos manda para outro lugar). false = recusada.
static bool separar_url(const char* url, const char* ip, uint16_t* porta, char* caminho, size_t cap)
{
  if (strncasecmp(url, "http://", 7) != 0) { return false; }
  const char* host = url + 7;
  const size_t hlen = strcspn(host, ":/");
  if (hlen != strlen(ip) || strncmp(host, ip, hlen) != 0) { return false; }
  const char* resto = host + hlen;
  unsigned p = 80;
  if (*resto == ':') {
    ++resto;
    p = 0;
    const char* d = resto;
    while (*d >= '0' && *d <= '9' && p <= 65535) { p = p * 10 + (unsigned)(*d - '0'); ++d; }
    if (d == resto || p == 0 || p > 65535) { return false; }
    resto = d;
  }
  if (*resto != '\0' && *resto != '/') { return false; }
  const char* origem = *resto ? resto : "/";
  if (strlen(origem) >= cap) { return false; }
  for (const char* c = origem; *c; ++c) { if ((unsigned char)*c <= 0x20 || *c == 0x7F) { return false; } }
  memcpy(caminho, origem, strlen(origem) + 1);
  *porta = (uint16_t)p;
  return true;
}

// O texto da primeira <tag>...</tag> de 'xml' (decodifica as 5 entidades; controles
// viram espaco) em 'out' (cap bytes). false = nao tem ou vazia.
static bool texto_da_tag(const char* xml, const char* tag, char* out, size_t cap)
{
  char abre[40], fecha[40];
  snprintf(abre, sizeof(abre), "<%s>", tag);
  snprintf(fecha, sizeof(fecha), "</%s>", tag);
  const char* ini = strstr(xml, abre);
  if (!ini) { return false; }
  ini += strlen(abre);
  const char* fim = strstr(ini, fecha);
  if (!fim) { return false; }
  static const struct { const char* ent; char c; } ENTIDADES[] = {
    { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' },
  };
  size_t k = 0;
  for (const char* p = ini; p < fim && k + 1 < cap; ) {
    char c = *p;
    size_t avanca = 1;
    if (c == '&') {
      for (const auto& e : ENTIDADES) {
        const size_t m = strlen(e.ent);
        if ((size_t)(fim - p) >= m && strncmp(p, e.ent, m) == 0) { c = e.c; avanca = m; break; }
      }
    }
    out[k++] = ((unsigned char)c < 0x20 || c == 0x7F) ? ' ' : c;
    p += avanca;
  }
  out[k] = '\0';
  return k > 0;
}

// O nome limpo (TAB5_LAN_NOME bytes) da tag. false = nao tem ou nao serve.
static bool nome_da_tag(const char* xml, const char* tag, char* out)
{
  char bruto[TAB5_LAN_NOME * 3];
  return texto_da_tag(xml, tag, bruto, sizeof(bruto)) && limpar_texto(bruto, strlen(bruto), out);
}

// Os bits LAN_U_* do deviceType ("urn:schemas-upnp-org:device:MediaRenderer:1").
static uint8_t bits_upnp(const char* tipo)
{
  static const struct { const char* trecho; uint8_t bit; } TABELA[] = {
    { "InternetGatewayDevice", LAN_U_IGD },       { "WLANAccessPointDevice", LAN_U_AP },
    { "MediaRenderer", LAN_U_RENDERER },          { "MediaServer", LAN_U_SERVER },
    { "dial", LAN_U_DIAL },                       { "ZonePlayer", LAN_U_ZONEPLAYER },
    { "camera", LAN_U_CAMERA },                   { "Printer", LAN_U_PRINTER },
  };
  uint8_t bits = 0;
  for (const auto& t : TABELA) {
    if (strcasestr(tipo, t.trecho)) { bits |= t.bit; }
  }
  return bits;
}

// Baixa e le o XML do aparelho 'idx' e grava o que achou.
static void ler_xml(fundo_t* f, const localizacao_t& l)
{
  char ip[16];
  { Trava::Guarda g(g_lan_trava); snprintf(ip, sizeof(ip), "%s", g_lan.aparelhos[l.idx].ip); }
  uint16_t porta = 0;
  char caminho[URL_MAX];
  if (!separar_url(l.url, ip, &porta, caminho, sizeof(caminho))) { ESP_LOGW(TAG, "%s: LOCATION recusado", ip); return; }

  size_t corpo = 0;
  const int n = lan_http_get(f, ip, porta, caminho, s_xml, sizeof(s_xml), XML_PRAZO_MS, &corpo);
  if (n < 12 || strncmp(s_xml, "HTTP/1.", 7) != 0 || s_xml[9] != '2') { return; }   // so 2xx
  const char* xml = s_xml + corpo;

  char tipo[96] = "", amigavel[TAB5_LAN_NOME] = "", fabricante[TAB5_LAN_NOME] = "", modelo[TAB5_LAN_NOME] = "";
  texto_da_tag(xml, "deviceType", tipo, sizeof(tipo));
  const bool tem_nome = nome_da_tag(xml, "friendlyName", amigavel);
  const bool tem_fab = nome_da_tag(xml, "manufacturer", fabricante);
  const bool tem_mod = nome_da_tag(xml, "modelName", modelo);

  // detalhe = "fabricante modelo"; sem os dois, o nome amigavel.
  char detalhe[2 * TAB5_LAN_NOME + 2] = "";
  if (tem_fab || tem_mod) {
    snprintf(detalhe, sizeof(detalhe), "%s%s%s", tem_fab ? fabricante : "", tem_fab && tem_mod ? " " : "", tem_mod ? modelo : "");
  } else if (tem_nome) {
    snprintf(detalhe, sizeof(detalhe), "%s", amigavel);
  }

  Trava::Guarda g(g_lan_trava);
  tab5_lan_aparelho_t& a = g_lan.aparelhos[l.idx];
  a.upnp |= bits_upnp(tipo);
  if (detalhe[0]) { lan_dns_copiar_texto(a.detalhe, detalhe); }
  if (tem_nome && a.nome[0] == '\0') {
    snprintf(a.nome, sizeof(a.nome), "%s", amigavel);
    a.fonte = 'u';
  }
  ++g_lan_versao;
}

// ---------------------------------------------------------------------------
// mDNS
// ---------------------------------------------------------------------------
// Do TXT de um pacote (em qualquer secao), a chave mais util entre md, model,
// rpMd, ty e fn (nessa ordem de preferencia) em 'out' (TAB5_LAN_NOME bytes).
static void detalhe_do_txt(const uint8_t* p, size_t n, char* out)
{
  static const char* const CHAVES[] = { "md", "model", "rpMd", "ty", "fn" };
  out[0] = '\0';
  if (n < 12) { return; }
  size_t off = 12;
  for (unsigned q = lan_dns_ler16(p + 4); q > 0; --q) {           // pula as perguntas
    if (!lan_dns_pular_nome(p, n, &off) || off + 4 > n) { return; }
    off += 4;
  }
  unsigned registros = (unsigned)lan_dns_ler16(p + 6) + lan_dns_ler16(p + 8) + lan_dns_ler16(p + 10);
  if (registros > 40) { registros = 40; }
  int melhor = 99;
  for (; registros > 0; --registros) {
    if (!lan_dns_pular_nome(p, n, &off) || off + 10 > n) { return; }
    const uint16_t tipo = lan_dns_ler16(p + off);
    const size_t len = lan_dns_ler16(p + off + 8);
    off += 10;
    if (off + len > n) { return; }
    if (tipo == LAN_DNS_TIPO_TXT) {
      // [tamanho][chave=valor] repetido
      size_t k = off;
      const size_t fim = off + len;
      while (k < fim) {
        const size_t sl = p[k++];
        if (sl == 0) { continue; }
        if (k + sl > fim) { break; }
        const char* s = (const char*)p + k;
        const char* igual = (const char*)memchr(s, '=', sl);
        if (igual) {
          const size_t clen = (size_t)(igual - s);
          for (int c = 0; c < 5 && c < melhor; ++c) {
            if (strlen(CHAVES[c]) == clen && strncasecmp(s, CHAVES[c], clen) == 0) {
              char limpo[TAB5_LAN_NOME];
              if (limpar_texto(igual + 1, sl - clen - 1, limpo)) { snprintf(out, TAB5_LAN_NOME, "%s", limpo); melhor = c; }
              break;
            }
          }
        }
        k += sl;
      }
    }
    off += len;
  }
}

// O nome da instancia: o 1o rotulo do PTR ("Sala._googlecast._tcp.local" -> "Sala").
// RAOP vem como "AABBCCDDEEFF@Sala": tira o MAC. false = nao serve.
static bool instancia_do_ptr(const uint8_t* p, size_t n, size_t rd, size_t rdlen, char* out)
{
  char bruto[LAN_DNS_NOME_MAX + 1];
  size_t blen = 0;
  if (rdlen >= 1 && p[rd] > 0 && p[rd] < 64 && (size_t)p[rd] + 1 <= rdlen) {
    blen = p[rd];                                     // o rotulo vem inteiro (aceita pontos no nome)
    memcpy(bruto, p + rd + 1, blen);
  } else {
    if (!lan_dns_ler_nome(p, n, rd, bruto, sizeof(bruto))) { return false; }   // rotulo por ponteiro
    const char* ponto = strchr(bruto, '.');
    blen = ponto ? (size_t)(ponto - bruto) : strlen(bruto);
  }
  const char* ini = bruto;
  if (blen > 13 && bruto[12] == '@') {
    bool hex = true;
    for (int i = 0; i < 12; ++i) { if (!((bruto[i] >= '0' && bruto[i] <= '9') || (bruto[i] >= 'A' && bruto[i] <= 'F') || (bruto[i] >= 'a' && bruto[i] <= 'f'))) { hex = false; } }
    if (hex) { ini = bruto + 13; blen -= 13; }
  }
  return limpar_texto(ini, blen, out);
}

// ---------------------------------------------------------------------------
// A ETAPA
// ---------------------------------------------------------------------------
// Pergunta os 13 tipos de servico um de cada vez. false = cancelada.
static bool mdns_executar(fundo_t* f, int s, int pct_ini, int pct_fim)
{
  uint16_t ids[LAN_S_N] = { };
  int respostas[LAN_S_N] = { };
  definir_ttl(s, 255);
  esvaziar(s);

  bool seguir = true;
  for (int t = 0; t < LAN_S_N && seguir; ++t) {
    lan_progresso(pct_ini + (pct_fim - pct_ini) * t / LAN_S_N, LAN_E_SERVICOS);
    char nome[48];
    snprintf(nome, sizeof(nome), "_%s._tcp.local", tab5_lan_servico_id(t));
    ids[t] = lan_dns_novo_id();
    const size_t tam = lan_dns_montar_pergunta(s_tx, sizeof(s_tx), ids[t], false, nome, LAN_DNS_TIPO_PTR, LAN_DNS_CLASSE_IN);
    if (tam) { enviar_grupo(s, GRUPO_MDNS, PORTA_MDNS, s_tx, tam); }

    // Escuta ~300 ms. A resposta pode ser de um tipo anterior que demorou: o id diz de qual.
    const int64_t fim = esp_timer_get_time() + (int64_t)MDNS_ESPERA_MS * 1000;
    while (esp_timer_get_time() < fim) {
      if (!fundo_rodando(f)) { seguir = false; break; }
      uint32_t ip_n = 0;
      const int n = receber(s, &ip_n);
      if (n < 12) { continue; }
      const uint16_t id = lan_dns_ler16(s_rx);
      int tipo = -1;
      for (int i = 0; i <= t; ++i) { if (ids[i] == id) { tipo = i; break; } }
      const int idx = tipo >= 0 ? indice_do_ip(ip_n) : -1;
      size_t rd = 0, rdlen = 0;
      if (idx < 0 || !lan_dns_achar_resposta(s_rx, (size_t)n, id, LAN_DNS_TIPO_PTR, &rd, &rdlen)) { continue; }
      ++respostas[tipo];

      char instancia[TAB5_LAN_NOME] = "", detalhe[TAB5_LAN_NOME] = "";
      const bool tem_nome = instancia_do_ptr(s_rx, (size_t)n, rd, rdlen, instancia);
      detalhe_do_txt(s_rx, (size_t)n, detalhe);

      Trava::Guarda g(g_lan_trava);
      tab5_lan_aparelho_t& a = g_lan.aparelhos[idx];
      a.servicos |= (uint16_t)(1u << tipo);
      if (tem_nome && a.nome[0] == '\0') { snprintf(a.nome, sizeof(a.nome), "%s", instancia); a.fonte = 'm'; }
      if (detalhe[0] && a.detalhe[0] == '\0') { lan_dns_copiar_texto(a.detalhe, detalhe); }
      ++g_lan_versao;
    }
  }
  for (int t = 0; t < LAN_S_N; ++t) { ESP_LOGI(TAG, "mdns %s: %d respostas", tab5_lan_servico_id(t), respostas[t]); }
  return seguir;
}

bool lan_servicos_executar(fundo_t* f, int pct_ini, int pct_fim)
{
  // O nosso IP: e por onde saem as perguntas multicast.
  struct in_addr nosso;
  bool ok;
  {
    Trava::Guarda g(g_lan_trava);
    ok = inet_pton(AF_INET, g_lan.resumo.ip, &nosso) == 1 && nosso.s_addr != 0;
  }
  if (!ok) { ESP_LOGW(TAG, "sem IP proprio"); return fundo_rodando(f); }
  const int s = abrir_socket(nosso.s_addr);
  if (s < 0) { ESP_LOGW(TAG, "sem socket UDP"); return fundo_rodando(f); }   // sem servicos, o resto segue

  // A barra: SSDP (com o XML) ate 45% da faixa; o mDNS no resto.
  const int meio = pct_ini + (pct_fim - pct_ini) * 45 / 100;
  bool seguir = true;

  // ---- SSDP ----
  lan_progresso(pct_ini, LAN_E_SERVICOS);
  s_n_loc = 0;
  int respostas = 0;
  definir_ttl(s, 2);
  esvaziar(s);
  enviar_grupo(s, GRUPO_SSDP, PORTA_SSDP, MSEARCH, sizeof(MSEARCH) - 1);
  seguir = ssdp_escutar(f, s, SSDP_ENTRE_MS, &respostas);
  if (seguir) {
    enviar_grupo(s, GRUPO_SSDP, PORTA_SSDP, MSEARCH, sizeof(MSEARCH) - 1);
    seguir = ssdp_escutar(f, s, SSDP_ESCUTA_MS, &respostas);
  }
  ESP_LOGI(TAG, "ssdp: %d respostas, %d com LOCATION", respostas, s_n_loc);
  for (int i = 0; i < s_n_loc && seguir; ++i) {
    lan_progresso(pct_ini + (meio - pct_ini) * (i + 1) / (s_n_loc + 1), LAN_E_SERVICOS);
    ler_xml(f, s_loc[i]);
    seguir = fundo_rodando(f);
  }

  // ---- mDNS ----
  if (seguir) { seguir = mdns_executar(f, s, meio, pct_fim); }
  close(s);
  return seguir && fundo_rodando(f);
}
