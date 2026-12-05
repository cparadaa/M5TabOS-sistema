// O Radio online no navegador - ver tab5_webradio_web.hpp.
#include "tab5_webradio_web.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "tab5_web.hpp"
#include "tab5_webradio.hpp"
#include "tab5_webradio_interno.hpp"   // wr_url_valida: a validacao de URL e uma so

extern const char PAGINA_INICIO[] asm("_binary_tab5_webradio_web_html_start");
extern const char PAGINA_FIM[]    asm("_binary_tab5_webradio_web_html_end");

// O dono da parte do servidor e o app que o miniplayer abre: o mesmo nome do app.
#define DONO_WEB "Rádio"

#define TERMO_MAX 40   // o limite do servico (tab5_webradio_buscar)

static esp_err_t pagina(httpd_req_t* req)
{
  return tab5_web_pagina(req, PAGINA_INICIO, PAGINA_FIM, "text/html");
}

// Resposta curta {"ok":...,"erro":"..."} (o texto de erro e fixo, sem escape).
static esp_err_t resposta(httpd_req_t* req, bool ok, const char* erro)
{
  char js[96];
  snprintf(js, sizeof(js), "{\"ok\":%s,\"erro\":\"%s\"}", ok ? "true" : "false", erro);
  return tab5_web_json(req, js);
}

static void comecar_json(httpd_req_t* req)
{
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
}
static void pedaco(httpd_req_t* req, const char* s) { httpd_resp_send_chunk(req, s, HTTPD_RESP_USE_STRLEN); }
static esp_err_t fim_json(httpd_req_t* req) { return httpd_resp_send_chunk(req, nullptr, 0); }

// A chave de uma estacao (uuid, ou a URL se nao ha uuid), como o servico usa.
static const char* chave(const tab5_webradio_estacao_t* e) { return e->uuid[0] ? e->uuid : e->url; }

static const char* nome_da_fase(tab5_webradio_fase_t f)
{
  switch (f) {
    case WEBRADIO_PARADA:       return "parada";
    case WEBRADIO_CONECTANDO:   return "conectando";
    case WEBRADIO_BUFFERIZANDO: return "bufferizando";
    case WEBRADIO_TOCANDO:      return "tocando";
    case WEBRADIO_PAUSADA:      return "pausada";
    case WEBRADIO_RECONECTANDO: return "reconectando";
    case WEBRADIO_ERRO:         return "erro";
  }
  return "parada";
}

// Os textos de uma estacao ficam na PSRAM, nao na pilha do httpd (pequena).
// O pior escape de um byte e "\u00xx" (6 bytes). 'rj' e a URL do fluxo, que
// vai junto para o navegador poder tocar a radio sozinho ("Ouvir aqui").
typedef struct {
  char uj[WEBRADIO_UUID * 6 + 4], nj[WEBRADIO_NOME * 6 + 4], cj[8 * 6 + 4], pj[3 * 6 + 4], tj[64 * 6 + 4];
  char rj[WEBRADIO_URL * 6 + 4];
  char js[1400 + WEBRADIO_URL * 6];
} item_txt_t;

// Escreve um item da lista em t->js. 'fav' < 0 = o campo "fav" nao vai.
static void montar_item(item_txt_t* t, int i, const tab5_webradio_estacao_t* e, int fav, const char* tocando_chave)
{
  tab5_web_json_texto(t->uj, sizeof(t->uj), e->uuid);
  tab5_web_json_texto(t->nj, sizeof(t->nj), e->nome);
  tab5_web_json_texto(t->cj, sizeof(t->cj), e->codec);
  tab5_web_json_texto(t->pj, sizeof(t->pj), e->pais);
  tab5_web_json_texto(t->tj, sizeof(t->tj), e->tags);
  tab5_web_json_texto(t->rj, sizeof(t->rj), e->url);
  const bool toca = tocando_chave && tocando_chave[0] && !strcmp(tocando_chave, chave(e));
  snprintf(t->js, sizeof(t->js), "%s{\"i\":%d,\"uuid\":%s,\"nome\":%s,\"codec\":%s,\"kbps\":%u,\"pais\":%s,\"tags\":%s,\"url\":%s,%s\"tocando\":%s}",
           i ? "," : "", i, t->uj, t->nj, t->cj, (unsigned)e->kbps, t->pj, t->tj, t->rj,
           fav < 0 ? "" : (fav ? "\"fav\":true," : "\"fav\":false,"), toca ? "true" : "false");
}

// A chave da estacao que toca agora ("" = nenhuma ou parada).
static void chave_tocando(char* out, size_t n)
{
  tab5_webradio_estado_t s;
  tab5_webradio_estacao_t a;
  out[0] = 0;
  tab5_webradio_estado(&s);
  if (s.fase != WEBRADIO_PARADA && s.fase != WEBRADIO_ERRO && tab5_webradio_atual(&a)) {
    snprintf(out, n, "%s", chave(&a));
  }
}

static esp_err_t estado(httpd_req_t* req)
{
  // Os textos ficam na PSRAM: a URL escapada passa de 3 KB e a pilha do httpd
  // e pequena.
  typedef struct {
    tab5_webradio_estado_t s;
    tab5_webradio_estacao_t a;
    char nj[WEBRADIO_NOME * 6 + 4], tj[64 * 6 + 4], fj[8 * 6 + 4], ej[64 * 6 + 4], aj[WEBRADIO_NOME * 6 + 4];
    char rj[WEBRADIO_URL * 6 + 4];
    char js[1400 + WEBRADIO_URL * 6];
  } estado_txt_t;
  estado_txt_t* t = (estado_txt_t*)heap_caps_malloc(sizeof(estado_txt_t), MALLOC_CAP_SPIRAM);
  if (!t) { return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "sem memoria"); }
  tab5_webradio_estado(&t->s);
  const bool tem_atual = tab5_webradio_atual(&t->a);
  tab5_web_json_texto(t->nj, sizeof(t->nj), t->s.nome);
  tab5_web_json_texto(t->tj, sizeof(t->tj), t->s.titulo);
  tab5_web_json_texto(t->fj, sizeof(t->fj), t->s.formato);
  tab5_web_json_texto(t->ej, sizeof(t->ej), t->s.erro);
  tab5_web_json_texto(t->aj, sizeof(t->aj), tem_atual ? t->a.nome : "");
  tab5_web_json_texto(t->rj, sizeof(t->rj), tem_atual ? t->a.url : "");
  snprintf(t->js, sizeof(t->js),
           "{\"ativo\":%s,\"fase\":\"%s\",\"nome\":%s,\"titulo\":%s,\"formato\":%s,\"hz\":%lu,\"canais\":%u,\"kbps\":%u,"
           "\"anel_pct\":%u,\"reconexoes\":%lu,\"erro\":%s,\"tem_atual\":%s,\"atual_nome\":%s,\"atual_url\":%s,\"fav\":%s,\"versao\":%lu,\"fav_versao\":%lu,\"cat_versao\":%lu}",
           t->s.ativo ? "true" : "false", nome_da_fase(t->s.fase), t->nj, t->tj, t->fj, (unsigned long)t->s.hz,
           (unsigned)t->s.canais, (unsigned)t->s.kbps, (unsigned)t->s.anel_pct, (unsigned long)t->s.reconexoes, t->ej,
           tem_atual ? "true" : "false", t->aj, t->rj,
           (tem_atual && tab5_webradio_e_favorita(chave(&t->a))) ? "true" : "false", (unsigned long)tab5_webradio_versao(),
           (unsigned long)tab5_webradio_favoritas_versao(), (unsigned long)tab5_webradio_catalogo_versao());
  const esp_err_t r = tab5_web_json(req, t->js);
  heap_caps_free(t);
  return r;
}

static esp_err_t favoritas(httpd_req_t* req)
{
  tab5_webradio_estacao_t* l = (tab5_webradio_estacao_t*)heap_caps_malloc(WEBRADIO_FAVORITAS_MAX * sizeof(tab5_webradio_estacao_t), MALLOC_CAP_SPIRAM);
  item_txt_t* t = (item_txt_t*)heap_caps_malloc(sizeof(item_txt_t), MALLOC_CAP_SPIRAM);
  if (!l || !t) { heap_caps_free(l); heap_caps_free(t); return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "sem memoria"); }
  const int n = tab5_webradio_favoritas(l, WEBRADIO_FAVORITAS_MAX);
  char tocando[WEBRADIO_URL];
  chave_tocando(tocando, sizeof(tocando));
  comecar_json(req);
  pedaco(req, "[");
  for (int i = 0; i < n; ++i) {
    montar_item(t, i, &l[i], -1, tocando);
    pedaco(req, t->js);
  }
  pedaco(req, "]");
  heap_caps_free(l);
  heap_caps_free(t);
  return fim_json(req);
}

// Comeca uma busca (GET, como pedido: o porteiro ja exige rede local e senha).
static esp_err_t busca(httpd_req_t* req)
{
  char tipo[8], termo[TERMO_MAX + 24];
  if (!tab5_web_param(req, "tipo", tipo, sizeof(tipo))) { return resposta(req, false, "falta o tipo"); }
  tab5_webradio_busca_t t;
  if      (!strcmp(tipo, "nome")) { t = WEBRADIO_BUSCA_NOME; }
  else if (!strcmp(tipo, "tag"))  { t = WEBRADIO_BUSCA_TAG; }
  else if (!strcmp(tipo, "pais")) { t = WEBRADIO_BUSCA_PAIS; }
  else if (!strcmp(tipo, "top"))  { t = WEBRADIO_BUSCA_TOP; }
  else { return resposta(req, false, "tipo invalido"); }
  termo[0] = 0;
  if (t != WEBRADIO_BUSCA_TOP) {
    if (!tab5_web_param(req, "termo", termo, sizeof(termo))) { return resposta(req, false, "falta o termo"); }
    const size_t n = strlen(termo);
    if (n < 1 || n > TERMO_MAX) { return resposta(req, false, "termo de 1 a 40 letras"); }
    if (t == WEBRADIO_BUSCA_PAIS && n != 2) { return resposta(req, false, "pais com 2 letras"); }
    for (size_t i = 0; i < n; ++i) {
      if ((unsigned char)termo[i] < 0x20) { return resposta(req, false, "termo invalido"); }
    }
  }
  if (!tab5_webradio_buscar(t, termo)) { return resposta(req, false, "ja ha uma busca em curso"); }
  return resposta(req, true, "");
}

static esp_err_t resultados(httpd_req_t* req)
{
  tab5_webradio_estacao_t* l = (tab5_webradio_estacao_t*)heap_caps_malloc(WEBRADIO_RESULTADOS_MAX * sizeof(tab5_webradio_estacao_t), MALLOC_CAP_SPIRAM);
  item_txt_t* t = (item_txt_t*)heap_caps_malloc(sizeof(item_txt_t), MALLOC_CAP_SPIRAM);
  if (!l || !t) { heap_caps_free(l); heap_caps_free(t); return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "sem memoria"); }
  tab5_webradio_cat_fase_t fase;
  char erro[64], ej[64 * 6 + 4], cab[96 + 64 * 6];
  const int n = tab5_webradio_resultados(l, WEBRADIO_RESULTADOS_MAX, &fase, erro, sizeof(erro));
  const char* nf = fase == WEBRADIO_CAT_BUSCANDO ? "buscando" : fase == WEBRADIO_CAT_PRONTO ? "pronto"
                 : fase == WEBRADIO_CAT_ERRO ? "erro" : "vazio";
  tab5_web_json_texto(ej, sizeof(ej), erro);
  snprintf(cab, sizeof(cab), "{\"fase\":\"%s\",\"erro\":%s,\"lista\":[", nf, ej);
  char tocando[WEBRADIO_URL];
  chave_tocando(tocando, sizeof(tocando));
  comecar_json(req);
  pedaco(req, cab);
  for (int i = 0; i < n; ++i) {
    montar_item(t, i, &l[i], tab5_webradio_e_favorita(chave(&l[i])) ? 1 : 0, tocando);
    pedaco(req, t->js);
  }
  pedaco(req, "]}");
  heap_caps_free(l);
  heap_caps_free(t);
  return fim_json(req);
}

// A estacao pedida por de=fav|res (+ i, e u = uuid de conferencia: se a lista
// mudou entre a tela e o clique, nao toca/favorita a errada). false = ja
// respondeu o erro.
static bool estacao_do_pedido(httpd_req_t* req, tab5_webradio_estacao_t* out)
{
  char de[8], v[16], u[WEBRADIO_UUID + 8];
  if (!tab5_web_param(req, "de", de, sizeof(de)) || !tab5_web_param(req, "i", v, sizeof(v))) {
    resposta(req, false, "faltam de e i");
    return false;
  }
  char* fim = nullptr;
  const long i = strtol(v, &fim, 10);
  const bool fav = !strcmp(de, "fav");
  if ((!fav && strcmp(de, "res")) || fim == v || *fim) { resposta(req, false, "pedido invalido"); return false; }
  const int max = fav ? WEBRADIO_FAVORITAS_MAX : WEBRADIO_RESULTADOS_MAX;
  if (i < 0 || i >= max) { resposta(req, false, "indice fora da lista"); return false; }
  tab5_webradio_estacao_t* l = (tab5_webradio_estacao_t*)heap_caps_malloc(max * sizeof(tab5_webradio_estacao_t), MALLOC_CAP_SPIRAM);
  if (!l) { resposta(req, false, "sem memoria"); return false; }
  const int n = fav ? tab5_webradio_favoritas(l, max) : tab5_webradio_resultados(l, max, nullptr, nullptr, 0);
  bool ok = i < n;
  if (ok && tab5_web_param(req, "u", u, sizeof(u)) && strcmp(u, l[i].uuid) != 0) { ok = false; }
  if (ok) { *out = l[i]; }
  heap_caps_free(l);
  if (!ok) { resposta(req, false, "a lista mudou"); }
  return ok;
}

static esp_err_t tocar(httpd_req_t* req)
{
  char url[WEBRADIO_URL + 8], nome[WEBRADIO_NOME + 8];
  if (tab5_web_param(req, "url", url, sizeof(url))) {
    if (!wr_url_valida(url)) { return resposta(req, false, "endereco invalido"); }
    const bool tem_nome = tab5_web_param(req, "nome", nome, sizeof(nome)) && nome[0];
    return resposta(req, tab5_webradio_tocar_url(url, tem_nome ? nome : nullptr, DONO_WEB), "");
  }
  tab5_webradio_estacao_t* e = (tab5_webradio_estacao_t*)heap_caps_malloc(sizeof(*e), MALLOC_CAP_SPIRAM);
  if (!e) { return resposta(req, false, "sem memoria"); }
  esp_err_t r = ESP_OK;
  if (estacao_do_pedido(req, e)) {
    r = resposta(req, tab5_webradio_tocar(e, DONO_WEB), "");
  }
  heap_caps_free(e);
  return r;
}

static esp_err_t parar(httpd_req_t* req)
{
  tab5_webradio_parar();
  return resposta(req, true, "");
}

static esp_err_t pausar(httpd_req_t* req)
{
  tab5_webradio_tocar_pausar();
  return resposta(req, true, "");
}

static esp_err_t pular(httpd_req_t* req)
{
  char v[8];
  if (!tab5_web_param(req, "passo", v, sizeof(v)) || (strcmp(v, "1") && strcmp(v, "-1"))) {
    return resposta(req, false, "passo deve ser 1 ou -1");
  }
  tab5_webradio_pular(v[0] == '-' ? -1 : 1);
  return resposta(req, true, "");
}

// Estrela: de=atual (a que toca) ou de=fav|res com i. sim=1 poe, sim=0 tira.
static esp_err_t favoritar(httpd_req_t* req)
{
  char de[8], v[8];
  if (!tab5_web_param(req, "de", de, sizeof(de))) { return resposta(req, false, "falta o de"); }
  const bool sim = tab5_web_param(req, "sim", v, sizeof(v)) && v[0] == '1';
  tab5_webradio_estacao_t* e = (tab5_webradio_estacao_t*)heap_caps_malloc(sizeof(*e), MALLOC_CAP_SPIRAM);
  if (!e) { return resposta(req, false, "sem memoria"); }
  esp_err_t r = ESP_OK;
  if (!strcmp(de, "atual")) {
    r = tab5_webradio_atual(e) ? resposta(req, tab5_webradio_favoritar(e, sim), "") : resposta(req, false, "nada tocando");
  } else if (estacao_do_pedido(req, e)) {
    r = resposta(req, tab5_webradio_favoritar(e, sim), "");
  }
  heap_caps_free(e);
  return r;
}

static const tab5_web_rota_t ROTAS[] = {
  { "/",               HTTP_GET,  pagina },
  { "/api/estado",     HTTP_GET,  estado },
  { "/api/favoritas",  HTTP_GET,  favoritas },
  { "/api/busca",      HTTP_GET,  busca },
  { "/api/resultados", HTTP_GET,  resultados },
  { "/api/tocar",      HTTP_POST, tocar },
  { "/api/parar",      HTTP_POST, parar },
  { "/api/pausar",     HTTP_POST, pausar },
  { "/api/pular",      HTTP_POST, pular },
  { "/api/favoritar",  HTTP_POST, favoritar },
};

bool tab5_webradio_web_ligar(void)
{
  return tab5_web_abrir(DONO_WEB, "radio", ROTAS, sizeof(ROTAS) / sizeof(ROTAS[0]));
}
