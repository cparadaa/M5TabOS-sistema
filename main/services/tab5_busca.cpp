#include "tab5_busca.hpp"
#include "cJSON.h"
#include "tab5_unicode.hpp"   // tab5_utf8_corte
#include <cstdio>
#include <cstdlib>
#include <cstring>

// Copia o texto de um no cJSON (string) para 'out', trocando quebra de linha
// por espaco e cortando sem partir um caractere UTF-8 ao meio. true = veio texto.
static bool copiar_texto(const cJSON* no, char* out, size_t n)
{
  out[0] = 0;
  if (!cJSON_IsString(no) || !no->valuestring) { return false; }
  strncpy(out, no->valuestring, n - 1);
  out[n - 1] = 0;
  size_t k = strlen(out);
  // Se o corte caiu no meio de um caractere, tira os bytes dele.
  if (k == n - 1 && no->valuestring[k] != 0) {
    k = (size_t)tab5_utf8_corte(out, (int)k);
    out[k] = 0;
  }
  for (char* c = out; *c; ++c) { if (*c == '\n') { *c = ' '; } }
  return out[0] != 0;
}

// O texto de "chave" no objeto (se existir e nao for vazio).
static bool campo_texto(const cJSON* obj, const char* chave, char* out, size_t n)
{
  return copiar_texto(cJSON_GetObjectItemCaseSensitive(obj, chave), out, n);
}

// Os primeiros assuntos relacionados do DuckDuckGo. O "Text" fica em
// RelatedTopics[i] ou, quando e um grupo, em RelatedTopics[i].Topics[j].
static void relacionados(const cJSON* raiz, tab5_busca_res_t* out)
{
  const cJSON* lista = cJSON_GetObjectItemCaseSensitive(raiz, "RelatedTopics");
  const cJSON* it = nullptr;
  cJSON_ArrayForEach(it, lista) {
    if (out->n_relac >= TAB5_BUSCA_RELAC_MAX) { return; }
    if (campo_texto(it, "Text", out->relac[out->n_relac], sizeof(out->relac[0]))) { ++out->n_relac; }
    const cJSON* sub = cJSON_GetObjectItemCaseSensitive(it, "Topics");
    const cJSON* s = nullptr;
    cJSON_ArrayForEach(s, sub) {
      if (out->n_relac >= TAB5_BUSCA_RELAC_MAX) { return; }
      if (campo_texto(s, "Text", out->relac[out->n_relac], sizeof(out->relac[0]))) { ++out->n_relac; }
    }
  }
}

// A requisicao nao foi: guarda o motivo.
static void sem_internet(const tab5_rede_http_t* info, tab5_busca_res_t* out)
{
  out->status = TAB5_BUSCA_SEM_INTERNET;
  snprintf(out->erro, sizeof(out->erro), "%s", info->erro);
}

void tab5_busca(const char* termo, tab5_rede_parar_t parar, tab5_busca_res_t* out)
{
  memset(out, 0, sizeof(*out));
  out->status = TAB5_BUSCA_NADA;
  char q[480], url[600];
  tab5_rede_url_codificar(termo, q, sizeof(q));
  tab5_rede_http_t info;

  // 1. Wikipedia: acha o artigo.
  snprintf(url, sizeof(url), "https://pt.wikipedia.org/w/api.php?action=query&list=search&format=json&srlimit=1&srsearch=%s", q);
  char* j = tab5_rede_http_texto(url, 16384, &info, parar);
  if (!info.status) { sem_internet(&info, out); free(j); return; }
  bool tem_titulo = false;
  if (j) {
    cJSON* raiz = cJSON_Parse(j);
    const cJSON* busca = cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(raiz, "query"), "search");
    tem_titulo = campo_texto(cJSON_GetArrayItem(busca, 0), "title", out->titulo, sizeof(out->titulo));
    cJSON_Delete(raiz);
  }
  free(j);
  j = nullptr;

  // 2. Wikipedia: o resumo do artigo.
  if (tem_titulo) {
    char t[400];
    tab5_rede_url_codificar(out->titulo, t, sizeof(t));
    for (char* c = t; *c; ++c) { if (*c == '+') { *c = '_'; } }   // espaco no titulo e '_' na URL
    snprintf(url, sizeof(url), "https://pt.wikipedia.org/api/rest_v1/page/summary/%s", t);
    j = tab5_rede_http_texto(url, 32768, &info, parar);
    if (j) {
      cJSON* raiz = cJSON_Parse(j);
      const bool ok = campo_texto(raiz, "extract", out->texto, sizeof(out->texto));
      cJSON_Delete(raiz);
      if (ok) {
        snprintf(out->link, sizeof(out->link), "https://pt.wikipedia.org/wiki/%s", t);
        out->status = TAB5_BUSCA_WIKIPEDIA;
      }
    }
    free(j);
    j = nullptr;
    if (out->status == TAB5_BUSCA_WIKIPEDIA) { return; }
  }
  if (!info.status) { sem_internet(&info, out); return; }   // a ultima requisicao nao foi

  // 3. DuckDuckGo: resposta direta, ou os assuntos relacionados.
  snprintf(url, sizeof(url), "https://api.duckduckgo.com/?format=json&no_html=1&skip_disambig=1&q=%s", q);
  j = tab5_rede_http_texto(url, 65536, &info, parar);
  if (j) {
    cJSON* raiz = cJSON_Parse(j);
    static const char* const CH[3] = { "Answer", "AbstractText", "Definition" };
    for (int i = 0; i < 3 && out->status == TAB5_BUSCA_NADA; ++i) {
      if (campo_texto(raiz, CH[i], out->texto, sizeof(out->texto))) { out->status = TAB5_BUSCA_DDG; }
    }
    if (out->status == TAB5_BUSCA_NADA) {
      relacionados(raiz, out);
      if (out->n_relac) { out->status = TAB5_BUSCA_DDG_RELACIONADOS; }
    }
    cJSON_Delete(raiz);
  }
  free(j);
  if (out->status == TAB5_BUSCA_NADA && !info.status) { sem_internet(&info, out); }
}
