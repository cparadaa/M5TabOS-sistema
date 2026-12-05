// O RELATORIO DA ANALISE - um serializador so (JSON, um aparelho por linha,
// saida por callback) que serve o cartao, a web e o console, e a guarda no
// cartao: /sdcard/apps/Rede/<id>.json (a ultima analise) e <id>_anterior.json,
// mais o indice.tsv. O <id> e o MAC do gateway em hex (sem gateway, o BSSID).
//
// O FORMATO e o JSON "versao":2 (a fase 2 acrescentou historico, portas_quando e
// qualidade no topo, e portas, servicos, upnp, detalhe, novo e ip_antes em cada
// aparelho; o que nao existe vai vazio ou null). Quem le aceita o v1.
//
// PRIVACIDADE: MACs e nomes de gente de fora ficam so no cartao, so a ultima
// analise e a anterior de cada rede; `lan apagar` apaga. Nada disto vai para a
// copia publica.
#include "tab5_lan_interno.hpp"
#include "tab5_web.hpp"
#include "tab5_sd.hpp"
#include "idioma.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static const char* TAG = "lan_rel";

#define VERSAO_RELATORIO  2
#define RELATORIO_MAX     (160 * 1024)   // 254 aparelhos de ~500 bytes (com portas e servicos) cabem com folga
#define INDICE            "indice.tsv"
#define INDICE_MAX        2048

// ---------------------------------------------------------------------------
// O SERIALIZADOR
// ---------------------------------------------------------------------------
// Manda texto para o callback; depois que ele recusa (false), cala o resto.
class Saida {
public:
  Saida(tab5_lan_saida_t cb, void* ctx) : cb_(cb), ctx_(ctx) { }
  bool ok(void) const { return ok_; }

  void f(const char* fmt, ...) __attribute__((format(printf, 2, 3)))
  {
    if (!ok_) { return; }
    char linha[512];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(linha, sizeof(linha), fmt, ap);
    va_end(ap);
    if (n < 0 || n >= (int)sizeof(linha)) { ok_ = false; return; }   // nunca deve acontecer: as linhas cabem
    ok_ = cb_(linha, (size_t)n, ctx_);
  }
private:
  tab5_lan_saida_t cb_;
  void*            ctx_;
  bool             ok_ = true;
};

// "aa:bb:cc:dd:ee:ff"
static void mac_texto(const uint8_t m[6], char* out)
{
  snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

// Um texto de fora, ja como string JSON (com aspas e escapes) em 'out'.
#define JSON_TEXTO(out, tam, s) char out[tam]; tab5_web_json_texto(out, sizeof(out), s)

// O que o topo do relatorio precisa alem do estado (copiado sob a trava).
typedef struct {
  uint32_t             duracao_analise_ms;
  bool                 tem_qualidade;
  tab5_lan_qualidade_t qualidade;
} extras_t;

// Um tempo em ms com uma casa ("2.4"): o printf do sistema nao precisa de float.
static void ms_texto(float v, char* out, size_t n)
{
  const int d = (int)(v * 10.0f + 0.5f);
  snprintf(out, n, "%d.%d", d / 10, d % 10);
}

// {"enviados":..,"recebidos":..,"min":..,"med":..,"max":..,"jitter":..}
static void ping_json(const tab5_rede_ping_t& p, char* out, size_t n)
{
  char mn[16], md[16], mx[16], jt[16];
  ms_texto(p.min, mn, sizeof(mn));
  ms_texto(p.med, md, sizeof(md));
  ms_texto(p.max, mx, sizeof(mx));
  ms_texto(p.jitter, jt, sizeof(jt));
  snprintf(out, n, "{\"enviados\":%d,\"recebidos\":%d,\"min\":%s,\"med\":%s,\"max\":%s,\"jitter\":%s}", p.enviados,
           p.recebidos, mn, md, mx, jt);
}

static void escrever_qualidade(Saida& o, const extras_t& x)
{
  if (!x.tem_qualidade) { o.f("\"qualidade\":null,\n"); return; }
  const tab5_lan_qualidade_t& q = x.qualidade;
  char gw[160], inet[160];
  ping_json(q.ping_gw, gw, sizeof(gw));
  ping_json(q.ping_inet, inet, sizeof(inet));
  JSON_TEXTO(erro, 160, q.erro_vel);
  o.f("\"qualidade\":{\"quando\":%lu,\"ping_gateway\":%s,\n", (unsigned long)q.quando, gw);
  o.f("\"ping_internet\":%s,\"inet_alvo\":\"%s\",\n", inet, q.inet_alvo);
  o.f("\"dns_ms\":%d,\"dns_max_ms\":%d,\"chegou\":%s,\"saltos\":[", q.dns_ms, q.dns_max_ms, q.chegou ? "true" : "false");
  for (int i = 0; i < q.n_saltos && i < TAB5_LAN_SALTOS_MAX; ++i) {
    JSON_TEXTO(ip, 40, q.saltos[i].ip);
    o.f("%s{\"ip\":%s,\"ms\":%d}", i ? "," : "", ip, q.saltos[i].ms);
  }
  o.f("],\n\"velocidade\":{\"kbps\":%lu,\"bytes\":%lu,\"ms\":%lu,\"erro\":%s}},\n", (unsigned long)q.down_kbps,
      (unsigned long)q.down_bytes, (unsigned long)q.down_ms, erro);
}

static void escrever_sumido(Saida& o, const tab5_lan_sumido_t& m, bool primeiro)
{
  char mac[18];
  mac_texto(m.mac, mac);
  JSON_TEXTO(nome, 128, m.nome);
  o.f("%s{\"ip\":\"%s\",\"mac\":\"%s\",\"nome\":%s,\"tipo\":\"%s\"}", primeiro ? "" : ",\n", m.ip, mac, nome,
      tab5_lan_tipo_id(m.tipo));
}

static bool copiar_sumido(int i, tab5_lan_sumido_t* m)
{
  Trava::Guarda g(g_lan_trava);
  if (i >= g_lan.n_sumidos_lista) { return false; }
  *m = g_lan.sumidos[i];
  return true;
}

static void escrever_resumo(Saida& o, const tab5_lan_resumo_t& r, const tab5_lan_estado_t& e, const extras_t& x)
{
  char mac[18], bssid[18];
  mac_texto(r.mac, mac);
  mac_texto(r.bssid, bssid);
  JSON_TEXTO(ssid, 200, r.ssid);
  JSON_TEXTO(dns0, 64, r.dns[0]);
  JSON_TEXTO(dns1, 64, r.dns[1]);
  // duracao_ms e a da ANALISE (a das outras acoes nao entra aqui).
  o.f("{\"versao\":%d,\"quando\":%lu,\"duracao_ms\":%lu,\"parcial\":%s,\"isolamento\":%s,\"portas_quando\":%lu,\n",
      VERSAO_RELATORIO, (unsigned long)e.quando, (unsigned long)x.duracao_analise_ms, e.parcial ? "true" : "false",
      e.isolamento ? "true" : "false", (unsigned long)e.portas_quando);
  o.f("\"historico\":{\"anterior\":%s,\"novos\":%d,\"mudou_ip\":%d,\"sumidos\":[\n", e.tem_anterior ? "true" : "false",
      e.n_novos, e.n_mudou_ip);
  tab5_lan_sumido_t m;
  for (int i = 0; o.ok() && copiar_sumido(i, &m); ++i) { escrever_sumido(o, m, i == 0); }
  o.f("\n]},\n");
  escrever_qualidade(o, x);
  o.f("\"resumo\":{\"ssid\":%s,\"bssid\":\"%s\",\"canal\":%u,\"canal2\":%u,\"rssi\":%d,", ssid, bssid,
      (unsigned)r.canal, (unsigned)r.canal2, (int)r.rssi);
  o.f("\"seguranca\":\"%s\",\"padrao\":\"%s\",\"pais\":\"%s\",", r.autenticacao, r.padrao, r.pais);
  o.f("\"ip\":\"%s\",\"mascara\":\"%s\",\"prefixo\":%d,\"gateway\":\"%s\",\"dns\":[%s,%s],", r.ip, r.mascara,
      r.prefixo, r.gateway, dns0, dns1);
  o.f("\"mac\":\"%s\",\"ip_publico\":\"%s\"},\n", mac, r.ip_publico);
}

static void escrever_vizinha(Saida& o, const tab5_wifi_vizinha_t& v, bool primeira)
{
  char bssid[18];
  mac_texto(v.bssid, bssid);
  JSON_TEXTO(ssid, 200, v.ssid);
  o.f("%s{\"bssid\":\"%s\",\"ssid\":%s,\"rssi\":%d,\"canal\":%u,\"canal2\":%u,\"seguranca\":\"%s\",\"padrao\":\"%s\"}",
      primeira ? "" : ",\n", bssid, ssid, (int)v.rssi, (unsigned)v.canal, (unsigned)v.canal2, v.autenticacao, v.padrao);
}

// ["a","b"] com os ids dos bits ligados de 'bits' (0 a 'total'-1); [] se nenhum.
static void lista_ids(uint32_t bits, int total, const char* (*id)(int), char* out, size_t cap)
{
  size_t k = 0;
  out[k++] = '[';
  for (int i = 0; i < total; ++i) {
    if (!(bits & (1u << i))) { continue; }
    const int n = snprintf(out + k, cap - k - 2, "%s\"%s\"", k > 1 ? "," : "", id(i));   // 2 = ']' e '\0'
    if (n < 0 || (size_t)n >= cap - k - 2) { break; }
    k += (size_t)n;
  }
  out[k++] = ']';
  out[k] = '\0';
}

// [22,80] com as portas abertas; "null" se as portas nao foram verificadas.
static void lista_portas(const tab5_lan_aparelho_t& a, char* out, size_t cap)
{
  if (!(a.flags & LAN_F_PORTAS)) { snprintf(out, cap, "null"); return; }
  size_t k = 0;
  out[k++] = '[';
  for (int i = 0; i < TAB5_LAN_N_PORTAS; ++i) {
    if (!(a.portas & (1u << i))) { continue; }
    const int n = snprintf(out + k, cap - k - 2, "%s%u", k > 1 ? "," : "", (unsigned)TAB5_LAN_PORTAS[i]);
    if (n < 0 || (size_t)n >= cap - k - 2) { break; }
    k += (size_t)n;
  }
  out[k++] = ']';
  out[k] = '\0';
}

static const char* servico_id_int(int bit) { return tab5_lan_servico_id(bit); }
static const char* upnp_id_int(int bit) { return tab5_lan_upnp_id(bit); }

// Um aparelho por linha; a linha sai em varias chamadas para cada o.f() caber em 512 bytes.
static void escrever_aparelho(Saida& o, const tab5_lan_aparelho_t& a, bool primeiro)
{
  char mac[18];
  mac_texto(a.mac, mac);
  JSON_TEXTO(nome, 128, a.nome);
  JSON_TEXTO(fab, 64, a.fabricante);
  JSON_TEXTO(detalhe, 256, a.detalhe);
  JSON_TEXTO(antes, 64, a.ip_antes);
  char portas[200], servicos[320], upnp[120];
  lista_portas(a, portas, sizeof(portas));
  lista_ids(a.servicos, LAN_S_N, servico_id_int, servicos, sizeof(servicos));
  lista_ids(a.upnp, LAN_U_N, upnp_id_int, upnp, sizeof(upnp));
  const char fonte[2] = { a.fonte ? a.fonte : '-', '\0' };
  o.f("%s{\"ip\":\"%s\",\"mac\":\"%s\",\"fabricante\":%s,\"nome\":%s,\"fonte\":\"%s\",\"tipo\":\"%s\",", primeiro ? "" : ",\n",
      a.ip, mac, fab, nome, fonte, tab5_lan_tipo_id(a.tipo));
  o.f("\"gateway\":%s,\"este\":%s,\"privado\":%s,", (a.flags & LAN_F_GATEWAY) ? "true" : "false",
      (a.flags & LAN_F_ESTE) ? "true" : "false", (a.flags & LAN_F_MAC_PRIVADO) ? "true" : "false");
  o.f("\"novo\":%s,\"ip_antes\":%s,", (a.flags & LAN_F_NOVO) ? "true" : "false", antes);
  o.f("\"portas\":%s,\"servicos\":%s,\"upnp\":%s,", portas, servicos, upnp);
  o.f("\"detalhe\":%s}", detalhe);
}

// Copia o item 'i' sob a trava (ou diz que acabou): a trava nunca fica presa
// enquanto o callback escreve (a web manda aos pedacos, e pode demorar).
static bool copiar_vizinha(int i, tab5_wifi_vizinha_t* v)
{
  Trava::Guarda g(g_lan_trava);
  if (i >= g_lan.n_vizinhas) { return false; }
  *v = g_lan.vizinhas[i];
  return true;
}

static bool copiar_aparelho(int i, tab5_lan_aparelho_t* a)
{
  Trava::Guarda g(g_lan_trava);
  if (i >= g_lan.n_aparelhos) { return false; }
  *a = g_lan.aparelhos[i];
  return true;
}

bool tab5_lan_relatorio(tab5_lan_saida_t saida, void* ctx)
{
  tab5_lan_resumo_t r;
  tab5_lan_estado_t e;
  extras_t x;
  {
    Trava::Guarda g(g_lan_trava);
    if (!g_lan.tem_resumo) { return false; }
    r = g_lan.resumo;
    e = g_lan.est;
    x.duracao_analise_ms = g_lan.duracao_analise_ms;
    x.tem_qualidade = g_lan.tem_qualidade;
    x.qualidade = g_lan.qualidade;
  }
  Saida o(saida, ctx);
  escrever_resumo(o, r, e, x);
  o.f("\"vizinhas\":[\n");
  tab5_wifi_vizinha_t v;
  for (int i = 0; o.ok() && copiar_vizinha(i, &v); ++i) { escrever_vizinha(o, v, i == 0); }
  o.f("\n],\n\"aparelhos\":[\n");
  tab5_lan_aparelho_t a;
  for (int i = 0; o.ok() && copiar_aparelho(i, &a); ++i) { escrever_aparelho(o, a, i == 0); }
  o.f("\n]}\n");
  return o.ok();
}

// ---------------------------------------------------------------------------
// O ID
// ---------------------------------------------------------------------------
static void hex_sem_pontos(const uint8_t m[6], char* out)
{
  snprintf(out, TAB5_LAN_ID, "%02x%02x%02x%02x%02x%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

bool lan_relatorio_id(char* out)
{
  Trava::Guarda g(g_lan_trava);
  for (int i = 0; i < g_lan.n_aparelhos; ++i) {
    if (g_lan.aparelhos[i].flags & LAN_F_GATEWAY) { hex_sem_pontos(g_lan.aparelhos[i].mac, out); return true; }
  }
  static const uint8_t ZEROS[6] = { };
  if (g_lan.tem_resumo && memcmp(g_lan.resumo.bssid, ZEROS, 6) != 0) { hex_sem_pontos(g_lan.resumo.bssid, out); return true; }
  return false;
}

// Um id vindo de fora (console, web) e so 12 caracteres hex: nada de caminho.
static bool id_valido(const char* id)
{
  if (!id || strlen(id) != 12) { return false; }
  for (int i = 0; i < 12; ++i) {
    const char c = id[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) { return false; }
  }
  return true;
}

// ---------------------------------------------------------------------------
// O INDICE - id, ssid, quando, n, novos, sumidos (um por linha, separados por tab;
// as duas ultimas colunas so existem no indice da fase 2)
// ---------------------------------------------------------------------------
// Le o indice inteiro (o cartao precisa estar montado). Devolve quantos.
static int ler_indice(tab5_lan_arquivo_t* out, int max)
{
  FILE* f = tab5_sd_abrir(LAN_PASTA, INDICE, "r");
  if (!f) { return 0; }
  int n = 0;
  char linha[128];
  while (n < max && fgets(linha, sizeof(linha), f)) {
    linha[strcspn(linha, "\r\n")] = '\0';
    char* campo[6] = { };
    char* p = linha;
    for (int i = 0; i < 6 && p; ++i) {
      campo[i] = p;
      p = strchr(p, '\t');
      if (p) { *p++ = '\0'; }
    }
    if (!campo[3] || !id_valido(campo[0])) { continue; }
    tab5_lan_arquivo_t& e = out[n++];
    snprintf(e.id, sizeof(e.id), "%s", campo[0]);
    snprintf(e.ssid, sizeof(e.ssid), "%s", campo[1]);
    e.quando = (uint32_t)strtoul(campo[2], nullptr, 10);
    e.n = atoi(campo[3]);
    e.novos = campo[4] ? atoi(campo[4]) : -1;      // indice antigo: nao diz
    e.sumidos = campo[5] ? atoi(campo[5]) : -1;
  }
  fclose(f);
  return n;
}

// Grava o indice (uma troca so: nunca meio arquivo). O ssid nao leva tab nem quebra de linha.
static bool gravar_indice(const tab5_lan_arquivo_t* lista, int n)
{
  char* txt = (char*)heap_caps_malloc(INDICE_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!txt) { return false; }
  size_t k = 0;
  for (int i = 0; i < n && k < INDICE_MAX; ++i) {
    char ssid[33];
    snprintf(ssid, sizeof(ssid), "%s", lista[i].ssid);
    for (char* c = ssid; *c; ++c) { if (*c == '\t' || *c == '\n' || *c == '\r') { *c = ' '; } }
    k += (size_t)snprintf(txt + k, INDICE_MAX - k, "%s\t%s\t%lu\t%d\t%d\t%d\n", lista[i].id, ssid,
                          (unsigned long)lista[i].quando, lista[i].n, lista[i].novos, lista[i].sumidos);
  }
  const bool ok = k < INDICE_MAX && tab5_sd_substituir(LAN_PASTA, INDICE, txt, k);
  heap_caps_free(txt);
  return ok;
}

// Guarda uma copia do indice na memoria (para tab5_lan_arquivos_memoria, que nao
// bloqueia). 'lista' pode ter mais de TAB5_LAN_ARQUIVOS_MAX; o excesso e ignorado.
static void guardar_indice_na_memoria(const tab5_lan_arquivo_t* lista, int n)
{
  Trava::Guarda g(g_lan_trava);
  g_lan.n_arquivos = n < TAB5_LAN_ARQUIVOS_MAX ? n : TAB5_LAN_ARQUIVOS_MAX;
  for (int i = 0; i < g_lan.n_arquivos; ++i) { g_lan.arquivos[i] = lista[i]; }
  g_lan.arquivos_lidos = true;
}

int tab5_lan_arquivos(tab5_lan_arquivo_t* out, int max)
{
  if (!tab5_sd_montar()) { return 0; }
  const int n = ler_indice(out, max);
  tab5_sd_desmontar();
  guardar_indice_na_memoria(out, n);
  return n;
}

// ---------------------------------------------------------------------------
// SALVAR
// ---------------------------------------------------------------------------
// Acumula o que o serializador manda num buffer da PSRAM.
typedef struct { char* buf; size_t n; } acumulo_t;
static bool acumular(const char* trecho, size_t n, void* ctx)
{
  acumulo_t* a = (acumulo_t*)ctx;
  if (a->n + n > RELATORIO_MAX) { return false; }
  memcpy(a->buf + a->n, trecho, n);
  a->n += n;
  return true;
}

// O conteudo de um arquivo do cartao num buffer novo da PSRAM (libere com free); nullptr = nao ha.
static char* ler_arquivo(const char* arquivo, size_t* n)
{
  FILE* f = tab5_sd_abrir(LAN_PASTA, arquivo, "r");
  if (!f) { return nullptr; }
  char* buf = (char*)heap_caps_malloc(RELATORIO_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  *n = buf ? fread(buf, 1, RELATORIO_MAX, f) : 0;
  fclose(f);
  if (buf && *n == 0) { heap_caps_free(buf); return nullptr; }
  return buf;
}

bool lan_relatorio_salvar(bool girar)
{
  char id[TAB5_LAN_ID];
  if (!lan_relatorio_id(id)) { ESP_LOGW(TAG, "sem MAC de gateway nem BSSID: nao salvo"); return false; }

  char atual[32], anterior[32];
  snprintf(atual, sizeof(atual), "%s.json", id);
  snprintf(anterior, sizeof(anterior), "%s_anterior.json", id);

  acumulo_t a = { (char*)heap_caps_malloc(RELATORIO_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), 0 };
  if (!a.buf) { return false; }

  // So a ANALISE gira: le a analise que estava (vira a "anterior" depois) e compara
  // com ela ANTES de serializar, para o relatorio novo ja levar novos e sumidos.
  char* velho = nullptr;
  size_t n_velho = 0;
  if (girar && tab5_sd_montar()) {
    velho = ler_arquivo(atual, &n_velho);
    tab5_sd_desmontar();
    // JSON velho que nao serve (corrompido) nao vira "anterior": o que ja esta la fica.
    if (velho && !lan_historico_comparar(velho, n_velho)) { heap_caps_free(velho); velho = nullptr; }
  }

  tab5_lan_arquivo_t item = { };
  snprintf(item.id, sizeof(item.id), "%s", id);
  {
    Trava::Guarda g(g_lan_trava);
    snprintf(item.ssid, sizeof(item.ssid), "%s", g_lan.resumo.ssid);
    item.quando = g_lan.est.quando;
    item.n = g_lan.n_aparelhos;
    // Sem anterior para comparar, o indice nao diz (-1).
    item.novos = g_lan.est.tem_anterior ? g_lan.est.n_novos : -1;
    item.sumidos = g_lan.est.tem_anterior ? g_lan.est.n_sumidos : -1;
  }
  bool ok = tab5_lan_relatorio(acumular, &a);

  if (ok && velho) {
    if (!tab5_sd_substituir(LAN_PASTA, anterior, velho, n_velho)) { ESP_LOGW(TAG, "nao guardei a analise anterior"); }
  }
  if (velho) { heap_caps_free(velho); }
  ok = ok && tab5_sd_substituir(LAN_PASTA, atual, a.buf, a.n);
  heap_caps_free(a.buf);
  if (!ok) { ESP_LOGW(TAG, "relatorio nao gravado"); return false; }

  // O indice: a linha desta rede sobe para o topo; as outras ficam (ate o limite).
  tab5_lan_arquivo_t lista[TAB5_LAN_ARQUIVOS_MAX];
  int n = 0;
  if (tab5_sd_montar()) { n = ler_indice(lista, TAB5_LAN_ARQUIVOS_MAX); tab5_sd_desmontar(); }
  tab5_lan_arquivo_t nova[TAB5_LAN_ARQUIVOS_MAX];
  int k = 0;
  nova[k++] = item;
  for (int i = 0; i < n && k < TAB5_LAN_ARQUIVOS_MAX; ++i) { if (strcmp(lista[i].id, id) != 0) { nova[k++] = lista[i]; } }
  if (gravar_indice(nova, k)) { guardar_indice_na_memoria(nova, k); } else { ESP_LOGW(TAG, "indice nao gravado"); }
  ESP_LOGI(TAG, "relatorio %s: %d aparelho(s)", atual, item.n);
  return true;
}

// ---------------------------------------------------------------------------
// APAGAR
// ---------------------------------------------------------------------------
bool tab5_lan_apagar(const char* id)
{
  if (id && !id_valido(id)) { return false; }
  tab5_lan_arquivo_t lista[TAB5_LAN_ARQUIVOS_MAX];
  int n = 0;
  if (tab5_sd_montar()) { n = ler_indice(lista, TAB5_LAN_ARQUIVOS_MAX); tab5_sd_desmontar(); }

  // Quem sai: o id pedido (se esta no indice) ou todos.
  tab5_lan_arquivo_t resta[TAB5_LAN_ARQUIVOS_MAX];
  int k = 0;
  bool apagou = false;
  bool tirou = false;   // alguma linha saiu do indice (mesmo que os arquivos ja nao existissem)
  for (int i = 0; i < n; ++i) {
    if (id && strcmp(lista[i].id, id) != 0) { resta[k++] = lista[i]; continue; }
    tirou = true;
    char nome[32];
    snprintf(nome, sizeof(nome), "%s.json", lista[i].id);
    apagou = tab5_sd_apagar(LAN_PASTA, nome) || apagou;
    snprintf(nome, sizeof(nome), "%s_anterior.json", lista[i].id);
    apagou = tab5_sd_apagar(LAN_PASTA, nome) || apagou;   // o anterior pode nao existir
  }
  if (!apagou && !tirou) { return false; }
  if (!gravar_indice(resta, k)) { return false; }
  guardar_indice_na_memoria(resta, k);
  return true;
}
