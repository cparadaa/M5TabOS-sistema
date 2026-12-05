// RADIO ONLINE - as favoritas e a ultima estacao, no cartao.
//
//   /sdcard/apps/Radio/favoritas.m3u   ate 100 estacoes
//   /sdcard/apps/Radio/ultima.m3u      1 estacao (a ultima que tocou de verdade)
//
// FORMATO: M3U estendido, uma estacao por par de linhas:
//   #EXTINF:-1 radio-uuid="<uuid>" radio-codec="<codec>" radio-kbps="<n>" radio-pais="<XX>",<nome>
//   <url>
// O leitor e tolerante: aceita M3U simples (so a URL; o nome vira a propria URL)
// e ignora as linhas ruins.
//
// QUEM FAZ O QUE: a lista mora na RAM (PSRAM) e quem usa so mexe nela. O
// cartao e do worker "cartao" (tab5_sd_carona): ele carrega os arquivos na
// primeira volta depois da primeira chamada daqui (lazy) e grava, por
// tab5_sd_substituir (nunca meio arquivo), o que mudou. Nada bloqueia quem chama.
#include "tab5_webradio_interno.hpp"
#include "tab5_sd.hpp"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

static const char* TAG = "webradio";

#define PASTA        "Radio"
#define ARQ_FAV      "favoritas.m3u"
#define ARQ_ULTIMA   "ultima.m3u"
#define LINHA_MAX    1024
// O que uma estacao ocupa no arquivo, no maximo (atributos + nome + url).
#define POR_ESTACAO  (160 + WEBRADIO_NOME + WEBRADIO_URL)

static Trava                    s_trava;
static tab5_webradio_estacao_t  s_fav[WEBRADIO_FAVORITAS_MAX];
static int                      s_n = 0;
static tab5_webradio_estacao_t  s_ultima;
static bool                     s_tem_ultima = false;
static bool                     s_carregado = false;     // os arquivos ja foram lidos
static bool                     s_sujo_fav = false;      // a lista mudou: o worker grava
static bool                     s_sujo_ultima = false;
static bool                     s_carona = false;        // ja pediu carona ao worker
static std::atomic<uint32_t>    s_versao{0};
static char                     s_linha[LINHA_MAX];      // so o worker usa (leitura)

static void na_carona(void);

// Chamado por toda funcao publica: registra a carona na primeira vez (e de novo
// se o registro falhou), que e o que dispara o carregamento.
static void garantir(void)
{
  Trava::Guarda g(s_trava);
  if (!s_carona) { s_carona = tab5_sd_carona(na_carona); }
}

// A identidade: o uuid, ou a URL quando nao ha uuid.
static bool mesma(const tab5_webradio_estacao_t* a, const tab5_webradio_estacao_t* b)
{
  if (a->uuid[0] && b->uuid[0]) { return !strcmp(a->uuid, b->uuid); }
  return !strcmp(a->url, b->url);
}

// Procura pela identidade (uuid ou URL). Chamar com a trava.
static int achar(const char* uuid_ou_url)
{
  for (int i = 0; i < s_n; ++i) {
    if (!strcmp(s_fav[i].uuid, uuid_ou_url) || !strcmp(s_fav[i].url, uuid_ou_url)) { return i; }
  }
  return -1;
}

// ---------------------------------------------------------------------------
// LER O ARQUIVO (so o worker)
// ---------------------------------------------------------------------------
// Uma linha sem o \r\n; o que passa de LINHA_MAX e jogado fora. false = fim.
static bool ler_linha(FILE* f)
{
  if (!fgets(s_linha, sizeof(s_linha), f)) { return false; }
  size_t n = strlen(s_linha);
  if (n == sizeof(s_linha) - 1 && s_linha[n - 1] != '\n') {   // linha longa: descarta o resto
    int c;
    while ((c = fgetc(f)) != EOF && c != '\n') { }
  }
  while (n && (s_linha[n - 1] == '\n' || s_linha[n - 1] == '\r')) { s_linha[--n] = '\0'; }
  return true;
}

// Le o valor de chave="valor" dos atributos de uma linha #EXTINF. 'p' avanca ate
// o fim dos atributos (a virgula do nome). false = atributo malformado.
static bool ler_atributo(const char** p, char* chave, size_t kcap, char* valor, size_t vcap)
{
  const char* a = *p;
  const char* igual = strchr(a, '=');
  if (!igual || igual[1] != '"') { return false; }
  const char* fim = strchr(igual + 2, '"');
  if (!fim || (size_t)(igual - a) >= kcap) { return false; }
  memcpy(chave, a, (size_t)(igual - a));
  chave[igual - a] = '\0';
  const size_t v = (size_t)(fim - (igual + 2));
  const size_t k = v < vcap - 1 ? v : vcap - 1;
  memcpy(valor, igual + 2, k);
  valor[k] = '\0';
  *p = fim + 1;
  return true;
}

// "#EXTINF:-1 radio-uuid=... ,Nome": preenche 'e' (menos a URL).
static void ler_extinf(const char* linha, tab5_webradio_estacao_t* e)
{
  const char* p = linha + 8;                              // depois de "#EXTINF:"
  while (*p && *p != ' ' && *p != ',') { ++p; }           // a duracao
  for (;;) {
    while (*p == ' ') { ++p; }
    if (*p == ',' || !*p) { break; }
    char chave[24], valor[WEBRADIO_UUID + 8];
    if (!ler_atributo(&p, chave, sizeof(chave), valor, sizeof(valor))) { p = strchr(p, ','); break; }
    if (!strcmp(chave, "radio-uuid") && wr_uuid_valido(valor)) { snprintf(e->uuid, sizeof(e->uuid), "%s", valor); }
    else if (!strcmp(chave, "radio-codec")) { wr_texto_copiar(valor, e->codec, sizeof(e->codec)); }
    else if (!strcmp(chave, "radio-kbps")) { const long k = atol(valor); e->kbps = k > 0 && k < 65536 ? (uint16_t)k : 0; }
    else if (!strcmp(chave, "radio-pais") && strlen(valor) == 2) { snprintf(e->pais, sizeof(e->pais), "%s", valor); }
  }
  if (p && *p == ',') { wr_texto_copiar(p + 1, e->nome, sizeof(e->nome)); }
}

// Le o arquivo para 'dest' (ate 'max' estacoes). Devolve quantas.
static int ler_arquivo(const char* arquivo, tab5_webradio_estacao_t* dest, int max)
{
  FILE* f = tab5_sd_abrir(PASTA, arquivo, "r");
  if (!f) { return 0; }
  int n = 0;
  tab5_webradio_estacao_t e = { };
  while (n < max && ler_linha(f)) {
    const char* l = s_linha;
    while (*l == ' ' || *l == '\t') { ++l; }
    if (!*l) { continue; }
    if (!strncmp(l, "#EXTINF:", 8)) { e = { }; ler_extinf(l, &e); continue; }   // a linha da URL vem a seguir
    if (*l == '#') { continue; }
    if (wr_url_valida(l)) {                                  // a URL fecha a estacao
      snprintf(e.url, sizeof(e.url), "%s", l);
      if (!e.nome[0]) { wr_texto_copiar(l, e.nome, sizeof(e.nome)); }   // M3U simples: o nome e a URL
      dest[n++] = e;
    }
    e = { };                                                 // linha ruim: nao herda o #EXTINF
  }
  fclose(f);
  return n;
}

static void carregar(void)
{
  if (!tab5_sd_montar()) { return; }   // sem cartao: tenta de novo na proxima volta
  // Em PSRAM de passagem: o worker nao guarda 70 KB de pilha.
  tab5_webradio_estacao_t* lista = (tab5_webradio_estacao_t*)heap_caps_malloc(
      sizeof(s_fav), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!lista) { tab5_sd_desmontar(); return; }
  const int n = ler_arquivo(ARQ_FAV, lista, WEBRADIO_FAVORITAS_MAX);
  tab5_webradio_estacao_t ultima = { };
  const bool tem = ler_arquivo(ARQ_ULTIMA, &ultima, 1) == 1;
  tab5_sd_desmontar();
  {
    Trava::Guarda g(s_trava);
    for (int i = 0; i < n; ++i) { s_fav[i] = lista[i]; }
    s_n = n;
    if (!s_sujo_ultima) { s_ultima = ultima; s_tem_ultima = tem; }   // uma ultima mais nova ganha do arquivo
    s_carregado = true;
    ++s_versao;
  }
  heap_caps_free(lista);
  ESP_LOGI(TAG, "cartao: %d favorita(s)%s", n, tem ? " e a ultima estacao" : "");
}

// ---------------------------------------------------------------------------
// GRAVAR (so o worker)
// ---------------------------------------------------------------------------
// Acrescenta uma estacao ao texto do arquivo.
static size_t formatar(char* out, size_t cap, const tab5_webradio_estacao_t* e)
{
  return (size_t)snprintf(out, cap, "#EXTINF:-1 radio-uuid=\"%s\" radio-codec=\"%s\" radio-kbps=\"%u\" radio-pais=\"%s\",%s\n%s\n",
                          e->uuid, e->codec, (unsigned)e->kbps, e->pais, e->nome, e->url);
}

// O texto de 'n' estacoes e UMA troca pela porta do sistema (nunca meio arquivo;
// com o cartao emprestado ao computador vai para o diario). false = nao gravou.
static bool gravar(const char* arquivo, const tab5_webradio_estacao_t* lista, int n)
{
  const size_t cap = 32 + (size_t)n * POR_ESTACAO;
  char* txt = (char*)heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!txt) { return false; }
  size_t k = (size_t)snprintf(txt, cap, "#EXTM3U\n");
  for (int i = 0; i < n && k < cap; ++i) { k += formatar(txt + k, cap - k, &lista[i]); }
  const bool ok = k < cap && tab5_sd_substituir(PASTA, arquivo, txt, k);
  heap_caps_free(txt);
  return ok;
}

// Roda na tarefa "cartao" (carona): carrega na primeira vez e depois grava o que mudou.
static void na_carona(void)
{
  if (!s_carregado) { carregar(); return; }
  // A copia sai sob a trava; o cartao (lento) e escrito fora dela.
  tab5_webradio_estacao_t* copia = nullptr;
  int n = 0;
  tab5_webradio_estacao_t ultima = { };
  bool grava_fav, grava_ultima;
  {
    Trava::Guarda g(s_trava);
    grava_fav = s_sujo_fav;
    grava_ultima = s_sujo_ultima && s_tem_ultima;
    if (!grava_fav && !grava_ultima) { s_sujo_ultima = false; return; }
    if (grava_fav) {
      copia = (tab5_webradio_estacao_t*)heap_caps_malloc(sizeof(s_fav), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
      if (!copia) { return; }   // tenta de novo na proxima volta
      for (int i = 0; i < s_n; ++i) { copia[i] = s_fav[i]; }
      n = s_n;
      s_sujo_fav = false;
    }
    if (grava_ultima) { ultima = s_ultima; s_sujo_ultima = false; }
  }
  if (grava_fav && !gravar(ARQ_FAV, copia, n)) {
    Trava::Guarda g(s_trava);
    s_sujo_fav = true;          // sem cartao: tenta de novo na proxima volta
  }
  if (grava_ultima && !gravar(ARQ_ULTIMA, &ultima, 1)) {
    Trava::Guarda g(s_trava);
    s_sujo_ultima = true;
  }
  heap_caps_free(copia);
}

// ---------------------------------------------------------------------------
// A API
// ---------------------------------------------------------------------------
int tab5_webradio_favoritas(tab5_webradio_estacao_t* dest, int max)
{
  garantir();
  Trava::Guarda g(s_trava);
  const int n = s_n < max ? s_n : max;
  for (int i = 0; i < n; ++i) { dest[i] = s_fav[i]; }
  return n > 0 ? n : 0;
}

bool tab5_webradio_favoritar(const tab5_webradio_estacao_t* e, bool sim)
{
  garantir();
  if (!e || !wr_url_valida(e->url)) { return false; }
  Trava::Guarda g(s_trava);
  if (!s_carregado) { return false; }   // gravar antes de ler apagaria as que estao no cartao
  int i = -1;
  for (int k = 0; k < s_n && i < 0; ++k) { if (mesma(&s_fav[k], e)) { i = k; } }
  if (sim) {
    if (i >= 0) { return true; }
    if (s_n >= WEBRADIO_FAVORITAS_MAX) { return false; }
    tab5_webradio_estacao_t* d = &s_fav[s_n++];
    *d = *e;
    // O texto veio de fora (console, servidor): vai limpo para o arquivo.
    char nome[WEBRADIO_NOME];
    wr_texto_copiar(e->nome, nome, sizeof(nome));
    snprintf(d->nome, sizeof(d->nome), "%s", nome[0] ? nome : e->url);
    d->uuid[sizeof(d->uuid) - 1] = d->codec[sizeof(d->codec) - 1] = d->pais[sizeof(d->pais) - 1] = '\0';
    d->url[sizeof(d->url) - 1] = '\0';
  } else {
    if (i < 0) { return true; }
    for (int k = i; k + 1 < s_n; ++k) { s_fav[k] = s_fav[k + 1]; }
    --s_n;
  }
  s_sujo_fav = true;
  ++s_versao;
  return true;
}

bool tab5_webradio_e_favorita(const char* uuid_ou_url)
{
  garantir();
  if (!uuid_ou_url || !uuid_ou_url[0]) { return false; }
  Trava::Guarda g(s_trava);
  return achar(uuid_ou_url) >= 0;
}

bool tab5_webradio_ultima(tab5_webradio_estacao_t* dest)
{
  garantir();
  Trava::Guarda g(s_trava);
  if (!s_tem_ultima) { return false; }
  *dest = s_ultima;
  return true;
}

uint32_t tab5_webradio_favoritas_versao(void)
{
  garantir();
  return s_versao.load();
}

void wr_favoritas_gravar_ultima(const tab5_webradio_estacao_t* e)
{
  garantir();
  Trava::Guarda g(s_trava);
  s_ultima = *e;
  s_tem_ultima = true;
  s_sujo_ultima = true;
  ++s_versao;
}

bool wr_favoritas_vizinha(const char* uuid_ou_url, int passo, tab5_webradio_estacao_t* dest)
{
  garantir();
  Trava::Guarda g(s_trava);
  if (s_n == 0) { return false; }
  const int i = uuid_ou_url && uuid_ou_url[0] ? achar(uuid_ou_url) : -1;
  int alvo;
  if (i < 0) { alvo = passo > 0 ? 0 : s_n - 1; }
  else       { alvo = ((i + passo) % s_n + s_n) % s_n; }
  *dest = s_fav[alvo];
  return true;
}
