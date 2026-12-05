// Modulo Berry 'webradio' - o radio online do sistema. Ver berry_apps.cpp (o
// motor) e berry_interno.hpp.

#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "tab5_webradio.hpp"
#include "berry_interno.hpp"

// ---------------------------------------------------------------------------
// MODULO 'webradio' - o radio da internet (services/tab5_webradio)
// ---------------------------------------------------------------------------
// O script e so a interface: o servico abre a conexao, decodifica, toca com a
// janela fechada, reconecta sozinho e mostra na barra e no miniplayer. Aqui
// nao ha rede, cartao nem audio: so pedidos e leituras do estado.

// Os nomes das fases, na ordem de tab5_webradio_fase_t.
static const char* const FASE_NOME[] = {
  "parada", "conectando", "carregando", "tocando", "pausada", "reconectando", "erro",
};

// Os nomes das fases da busca, na ordem de tab5_webradio_cat_fase_t.
static const char* const CAT_FASE_NOME[] = { "vazio", "buscando", "pronto", "erro" };

// ---------------------------------------------------------------------------
// Ajudantes: estacao <-> mapa Berry
// ---------------------------------------------------------------------------

// Poe no mapa que esta no topo da pilha a estacao 'e' (todos os campos).
// Chamar entre mapa_novo() e fim().
static void estacao_no_mapa(bvm* vm, const tab5_webradio_estacao_t& e)
{
  m_txt(vm, "uuid", e.uuid);
  m_txt(vm, "nome", e.nome);
  m_txt(vm, "url", e.url);
  m_txt(vm, "codec", e.codec);
  m_int(vm, "kbps", e.kbps);
  m_txt(vm, "pais", e.pais);
  m_txt(vm, "tags", e.tags);
}

// Empilha um mapa novo com a estacao (fica UM valor na pilha: o mapa).
static void estacao_mapa(bvm* vm, const tab5_webradio_estacao_t& e)
{
  mapa_novo(vm);
  estacao_no_mapa(vm, e);
  fim(vm);
}

// Acrescenta a estacao a lista que esta no topo da pilha (entre lista_nova() e fim()).
static void l_estacao(bvm* vm, const tab5_webradio_estacao_t& e)
{
  estacao_mapa(vm, e);
  be_data_push(vm, -2);
  be_pop(vm, 1);
}

// Le o campo 'chave' (texto) do mapa de dados que esta em -2 (a chave e o
// valor ficam empilhados so durante a chamada). Ausente ou nao-texto = "".
// false (e erro Berry) se o texto nao cabe em 'tam' bytes.
static bool campo_txt(bvm* vm, const char* chave, char* dest, size_t tam)
{
  dest[0] = '\0';
  be_pushstring(vm, chave);
  be_getindex(vm, -2);
  bool ok = true;
  if (be_isstring(vm, -1)) {
    const char* t = be_tostring(vm, -1);
    if (strlen(t) >= tam) {
      char msg[80];
      snprintf(msg, sizeof(msg), "estacao: '%s' longo demais (maximo %d bytes)", chave, (int)tam - 1);
      be_pop(vm, 2);
      be_raise(vm, "webradio_error", msg);
      return false;
    }
    memcpy(dest, t, strlen(t) + 1);
  }
  be_pop(vm, 2);
  return ok;
}

// Monta a estacao a partir do mapa Berry no argumento 'i'. So 'url' e
// obrigatoria. false (com erro Berry levantado) se o argumento nao serve.
static bool mapa_estacao(bvm* vm, int i, tab5_webradio_estacao_t* e)
{
  if (be_top(vm) < i || !be_ismapinstance(vm, i)) {
    be_raise(vm, "webradio_error", "esperava um mapa da estacao ({\"url\": ..., \"nome\": ...})");
    return false;
  }
  memset(e, 0, sizeof(*e));
  be_getmember(vm, i, ".p");   // o mapa de dentro da instancia
  bool ok = campo_txt(vm, "uuid", e->uuid, sizeof(e->uuid))
         && campo_txt(vm, "nome", e->nome, sizeof(e->nome))
         && campo_txt(vm, "url", e->url, sizeof(e->url))
         && campo_txt(vm, "codec", e->codec, sizeof(e->codec))
         && campo_txt(vm, "pais", e->pais, sizeof(e->pais))
         && campo_txt(vm, "tags", e->tags, sizeof(e->tags));
  if (!ok) { return false; }   // o erro ja foi levantado
  be_pushstring(vm, "kbps");
  be_getindex(vm, -2);
  if (be_isnumber(vm, -1)) {
    const int k = (int)be_toint(vm, -1);
    e->kbps = (uint16_t)(k < 0 ? 0 : (k > 65535 ? 65535 : k));
  }
  be_pop(vm, 3);   // o valor, a chave e o mapa de dentro
  if (!e->url[0]) {
    be_raise(vm, "webradio_error", "estacao sem 'url'");
    return false;
  }
  return true;
}

// O texto no argumento 'i', ou nullptr se faltar, nao for texto ou vier vazio.
static const char* txt_ou_nulo(bvm* vm, int i)
{
  if (be_top(vm) < i || !be_isstring(vm, i)) { return nullptr; }
  const char* t = be_tostring(vm, i);
  return t[0] ? t : nullptr;
}

// ---------------------------------------------------------------------------
// Tocar e controlar
// ---------------------------------------------------------------------------

// tocar(url [, nome]) - toca uma URL solta. true = pedido aceito (o resultado
// aparece em estado()).
static int wr_tocar(bvm* vm)
{
  const char* url = txt_ou_nulo(vm, 1);
  if (!url) { be_raise(vm, "webradio_error", "tocar(url [, nome]): a url e um texto"); be_return_nil(vm); }
  const char* dono = C->app ? C->app->nome : nullptr;
  be_pushbool(vm, tab5_webradio_tocar_url(url, txt_ou_nulo(vm, 2), dono));
  be_return(vm);
}

// tocar_estacao(mapa) - toca uma estacao ({uuid, nome, url, codec, kbps, pais}),
// como as que buscar() e favoritas() devolvem.
static int wr_tocar_estacao(bvm* vm)
{
  tab5_webradio_estacao_t e;
  if (!mapa_estacao(vm, 1, &e)) { be_return_nil(vm); }
  const char* dono = C->app ? C->app->nome : nullptr;
  be_pushbool(vm, tab5_webradio_tocar(&e, dono));
  be_return(vm);
}

static int wr_parar(bvm* vm)   { tab5_webradio_parar(); be_return_nil(vm); }
static int wr_pausar(bvm* vm)  { tab5_webradio_tocar_pausar(); be_return_nil(vm); }

// pular(passo) - proxima (> 0) ou anterior (< 0) das favoritas.
static int wr_pular(bvm* vm)
{
  if (be_top(vm) < 1 || !be_isint(vm, 1)) { be_raise(vm, "webradio_error", "pular(passo): o passo e um inteiro"); be_return_nil(vm); }
  tab5_webradio_pular(arg_int(vm, 1, 0));
  be_return_nil(vm);
}

// estado() - {ativo, fase, uuid, nome, titulo, formato, hz, canais, kbps,
// anel_ms, anel_pct, secas, reconexoes, quadros_ruins, dec_max_us,
// ram_interna_min, erro}. fase: "parada", "conectando", "carregando",
// "tocando", "pausada", "reconectando", "erro".
static int wr_estado(bvm* vm)
{
  tab5_webradio_estado_t e;
  tab5_webradio_estado(&e);
  const int f = (int)e.fase;
  mapa_novo(vm);
  m_bool(vm, "ativo", e.ativo);
  m_txt(vm, "fase", (f >= 0 && f < (int)(sizeof(FASE_NOME) / sizeof(FASE_NOME[0]))) ? FASE_NOME[f] : "parada");
  m_txt(vm, "uuid", e.uuid);
  m_txt(vm, "nome", e.nome);
  m_txt(vm, "titulo", e.titulo);
  m_txt(vm, "formato", e.formato);
  m_int(vm, "hz", (int)e.hz);
  m_int(vm, "canais", e.canais);
  m_int(vm, "kbps", e.kbps);
  m_int(vm, "anel_ms", (int)e.anel_ms);
  m_int(vm, "anel_pct", e.anel_pct);
  m_int(vm, "secas", (int)e.secas);
  m_int(vm, "reconexoes", (int)e.reconexoes);
  m_int(vm, "quadros_ruins", (int)e.quadros_ruins);
  m_int(vm, "dec_max_us", (int)e.dec_max_us);
  m_int(vm, "ram_interna_min", (int)e.ram_interna_min);
  m_txt(vm, "erro", e.erro);
  fim(vm);
  be_return(vm);
}

// versao() - muda quando algo muda (estado, busca ou favoritas): o script so
// relê e redesenha quando o numero muda.
static int wr_versao(bvm* vm)
{
  be_pushint(vm, (bint)(tab5_webradio_versao() + tab5_webradio_catalogo_versao() + tab5_webradio_favoritas_versao()));
  be_return(vm);
}

// atual() - a estacao pedida por ultimo, ou nil.
static int wr_atual(bvm* vm)
{
  tab5_webradio_estacao_t e;
  if (!tab5_webradio_atual(&e)) { be_return_nil(vm); }
  estacao_mapa(vm, e);
  be_return(vm);
}

// ---------------------------------------------------------------------------
// Busca no catalogo
// ---------------------------------------------------------------------------

// buscar(tipo, termo) - tipo: "nome", "tag", "pais" ou "top". true = comecou
// (false = ja ha busca em curso ou termo invalido). Acompanhe com resultados().
static int wr_buscar(bvm* vm)
{
  static const struct { const char* nome; tab5_webradio_busca_t tipo; } TIPOS[] = {
    { "nome", WEBRADIO_BUSCA_NOME }, { "tag", WEBRADIO_BUSCA_TAG },
    { "pais", WEBRADIO_BUSCA_PAIS }, { "top", WEBRADIO_BUSCA_TOP },
  };
  const char* t = (be_top(vm) >= 1 && be_isstring(vm, 1)) ? be_tostring(vm, 1) : nullptr;
  int achou = -1;
  for (int i = 0; t && i < 4; ++i) { if (strcmp(t, TIPOS[i].nome) == 0) { achou = i; } }
  if (achou < 0) { be_raise(vm, "webradio_error", "buscar(tipo, termo): tipo e \"nome\", \"tag\", \"pais\" ou \"top\""); be_return_nil(vm); }
  const char* termo = (be_top(vm) >= 2 && be_isstring(vm, 2)) ? be_tostring(vm, 2) : "";
  be_pushbool(vm, tab5_webradio_buscar(TIPOS[achou].tipo, termo));
  be_return(vm);
}

// resultados() - {fase, erro, lista}. fase: "vazio", "buscando", "pronto",
// "erro". lista: [estacao...] (vazia fora de "pronto").
static int wr_resultados(bvm* vm)
{
  tab5_webradio_estacao_t* it = (tab5_webradio_estacao_t*)heap_caps_malloc(
      sizeof(tab5_webradio_estacao_t) * WEBRADIO_RESULTADOS_MAX, MALLOC_CAP_SPIRAM);
  if (!it) { be_return_nil(vm); }
  tab5_webradio_cat_fase_t fase = WEBRADIO_CAT_VAZIO;
  char erro[64];
  erro[0] = '\0';
  const int n = tab5_webradio_resultados(it, WEBRADIO_RESULTADOS_MAX, &fase, erro, sizeof(erro));
  const int f = (int)fase;
  mapa_novo(vm);
  m_txt(vm, "fase", (f >= 0 && f < 4) ? CAT_FASE_NOME[f] : "vazio");
  m_txt(vm, "erro", erro);
  be_pushstring(vm, "lista");
  lista_nova(vm);
  for (int i = 0; i < n; ++i) { l_estacao(vm, it[i]); }
  fim(vm);
  por(vm);
  fim(vm);
  heap_caps_free(it);
  be_return(vm);
}

// ---------------------------------------------------------------------------
// Favoritas e ultima
// ---------------------------------------------------------------------------

// favoritas() - [estacao...] (ate 100; vazia ate o cartao carregar - veja versao()).
static int wr_favoritas(bvm* vm)
{
  tab5_webradio_estacao_t* it = (tab5_webradio_estacao_t*)heap_caps_malloc(
      sizeof(tab5_webradio_estacao_t) * WEBRADIO_FAVORITAS_MAX, MALLOC_CAP_SPIRAM);
  if (!it) { be_return_nil(vm); }
  const int n = tab5_webradio_favoritas(it, WEBRADIO_FAVORITAS_MAX);
  lista_nova(vm);
  for (int i = 0; i < n; ++i) { l_estacao(vm, it[i]); }
  fim(vm);
  heap_caps_free(it);
  be_return(vm);
}

// favoritar([estacao [, sim]]) - poe (sim = true, o padrao) ou tira a estacao
// das favoritas; sem estacao (ou nil) vale a que toca/tocou por ultimo.
// false = ainda nao carregou, lista cheia ou estacao invalida.
static int wr_favoritar(bvm* vm)
{
  tab5_webradio_estacao_t e;
  if (be_top(vm) < 1 || be_isnil(vm, 1)) {
    if (!tab5_webradio_atual(&e)) { be_pushbool(vm, false); be_return(vm); }
  } else if (!mapa_estacao(vm, 1, &e)) {
    be_return_nil(vm);
  }
  const bool sim = (be_top(vm) >= 2 && be_isbool(vm, 2)) ? be_tobool(vm, 2) : true;
  be_pushbool(vm, tab5_webradio_favoritar(&e, sim));
  be_return(vm);
}

// e_favorita(uuid_ou_url) - true se a estacao esta nas favoritas.
static int wr_e_favorita(bvm* vm)
{
  const char* id = txt_ou_nulo(vm, 1);
  if (!id) { be_raise(vm, "webradio_error", "e_favorita(uuid_ou_url): um texto"); be_return_nil(vm); }
  be_pushbool(vm, tab5_webradio_e_favorita(id));
  be_return(vm);
}

// ultima() - a ultima estacao tocada (guardada no cartao), ou nil.
static int wr_ultima(bvm* vm)
{
  tab5_webradio_estacao_t e;
  if (!tab5_webradio_ultima(&e)) { be_return_nil(vm); }
  estacao_mapa(vm, e);
  be_return(vm);
}

const membro_t BERRY_MOD_WEBRADIO[] = {
  { "tocar", wr_tocar }, { "tocar_estacao", wr_tocar_estacao }, { "parar", wr_parar },
  { "pausar", wr_pausar }, { "pular", wr_pular }, { "estado", wr_estado },
  { "buscar", wr_buscar }, { "resultados", wr_resultados },
  { "favoritas", wr_favoritas }, { "favoritar", wr_favoritar }, { "e_favorita", wr_e_favorita },
  { "ultima", wr_ultima }, { "atual", wr_atual }, { "versao", wr_versao },
  { nullptr },
};
