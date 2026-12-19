// O editor de Berry no navegador do PC - ver berry_web.hpp.
#include "berry_web.hpp"

#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "app.h"
#include "tab5_web.hpp"
#include "idioma.h"
#include "berry_vm.hpp"
#include "berry_apps.hpp"
#include "berry_scripts.hpp"
#include "berry/berry_espelho.hpp"
#include "berry/berry_fantasma.hpp"

static const char* TAG = "berry_web";

extern const char PAGINA_INICIO[] asm("_binary_berry_web_html_start");
extern const char PAGINA_FIM[]    asm("_binary_berry_web_html_end");

#define LISTA_MAX 64

static esp_err_t pagina(httpd_req_t* req)
{
  return tab5_web_pagina(req, PAGINA_INICIO, PAGINA_FIM, "text/html");
}

// A AJUDA: a referencia das funcoes, embutida (main/CMakeLists.txt).
extern const char AJUDA_PT_INICIO[] asm("_binary_BERRY_API_md_start");
extern const char AJUDA_PT_FIM[]    asm("_binary_BERRY_API_md_end");
extern const char AJUDA_EN_INICIO[] asm("_binary_BERRY_API_en_md_start");
extern const char AJUDA_EN_FIM[]    asm("_binary_BERRY_API_en_md_end");

void berry_ajuda(const char** ini, const char** fim)
{
  const bool pt = !strcmp(idioma_codigo(idioma_atual()), "pt");
  *ini = pt ? AJUDA_PT_INICIO : AJUDA_EN_INICIO;
  *fim = pt ? AJUDA_PT_FIM : AJUDA_EN_FIM;
}

// A PAGINA da Ajuda no navegador (indice, busca, exemplos com cor); ela busca
// o texto em "ajuda.md" e o desenha.
extern const char AJUDA_PAG_INICIO[] asm("_binary_berry_ajuda_html_start");
extern const char AJUDA_PAG_FIM[]    asm("_binary_berry_ajuda_html_end");

static esp_err_t ajuda(httpd_req_t* req)
{
  return tab5_web_pagina(req, AJUDA_PAG_INICIO, AJUDA_PAG_FIM, "text/html");
}

// O texto da Ajuda. Sem o ETag do tab5_web_pagina: ele e do build, e o texto
// muda com o idioma (o navegador ficaria com o do idioma de antes).
static esp_err_t ajuda_md(httpd_req_t* req)
{
  const char *ini, *fim;
  berry_ajuda(&ini, &fim);
  httpd_resp_set_type(req, "text/plain; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, ini, fim - ini - 1);   // TEXT poe um '\0' no fim
}

static esp_err_t sem_memoria(httpd_req_t* req)
{
  return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "sem memoria");
}

static esp_err_t lista(httpd_req_t* req)
{
  tab5_arq_item_t* it = (tab5_arq_item_t*)heap_caps_malloc(LISTA_MAX * sizeof(tab5_arq_item_t), MALLOC_CAP_SPIRAM);
  char* js = (char*)heap_caps_malloc(LISTA_MAX * 128 + 16, MALLOC_CAP_SPIRAM);
  if (!it || !js) { heap_caps_free(it); heap_caps_free(js); return sem_memoria(req); }
  const int n = berry_scripts_listar(it, LISTA_MAX);
  esp_err_t r;
  if (n < 0) {
    r = httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "sem cartao");
  } else {
    size_t k = snprintf(js, 16, "[");
    // Cada item cabe em ITEM_MAX (nome em JSON <= TAB5_ARQ_NOME_MAX + 8, mais os campos);
    // parar antes de faltar espaco: o 'tam - k' nunca passa do fim.
    const size_t ITEM_MAX = TAB5_ARQ_NOME_MAX + 8 + 48;
    for (int i = 0; i < n && k + ITEM_MAX + 2 < (size_t)(LISTA_MAX * 128 + 16); ++i) {
      char nome[TAB5_ARQ_NOME_MAX + 8];
      tab5_web_json_texto(nome, sizeof(nome), it[i].nome);
      k += snprintf(js + k, LISTA_MAX * 128 + 16 - k, "%s{\"nome\":%s,\"bytes\":%lu}",
                    i ? "," : "", nome, (unsigned long)it[i].bytes);
    }
    snprintf(js + k, LISTA_MAX * 128 + 16 - k, "]");
    r = tab5_web_json(req, js);
  }
  heap_caps_free(it);
  heap_caps_free(js);
  return r;
}

// O ?arq= de quem pede, validado. false = ja respondeu 400.
static bool nome_do_pedido(httpd_req_t* req, char* arq, size_t n)
{
  if (tab5_web_param(req, "arq", arq, n) && berry_script_nome_valido(arq)) { return true; }
  httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "nome de script invalido (letras sem acento, numeros, espaco, _ - ( ) e .be no fim)");
  return false;
}

static esp_err_t ler(httpd_req_t* req)
{
  char arq[64];
  if (!nome_do_pedido(req, arq, sizeof(arq))) { return ESP_OK; }
  char* txt = (char*)heap_caps_malloc(BERRY_SCRIPT_MAX, MALLOC_CAP_SPIRAM);
  if (!txt) { return sem_memoria(req); }
  esp_err_t r;
  const berry_ler_t l = berry_script_ler(arq, txt, BERRY_SCRIPT_MAX);
  if (l == BERRY_LER_OK) {
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    r = httpd_resp_sendstr(req, txt);
  } else if (l == BERRY_LER_GRANDE) {
    r = httpd_resp_send_err(req, HTTPD_413_CONTENT_TOO_LARGE, "script grande demais para editar (mais de 32 KB)");
  } else {
    r = httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "nao abriu");
  }
  heap_caps_free(txt);
  return r;
}

// A resposta de verificar/rodar: ok, a linha e a mensagem do erro.
static esp_err_t resultado(httpd_req_t* req, bool ok, int linha, const char* erro, const char* extra)
{
  char e[200], js[320];
  tab5_web_json_texto(e, sizeof(e), erro);
  snprintf(js, sizeof(js), "{\"ok\":%s,\"linha\":%d,\"erro\":%s%s}", ok ? "true" : "false", linha, e, extra);
  return tab5_web_json(req, js);
}

// Grava (e, com 'rodar', verifica e abre) o corpo do pedido. Com 'rodar', o
// parametro onde=navegador roda o app POR TRAS (app fantasma): so a Tela ao vivo
// o mostra; sem ele, abre no Tab5.
static esp_err_t gravar_ou_rodar(httpd_req_t* req, bool rodar)
{
  char arq[64];
  if (!nome_do_pedido(req, arq, sizeof(arq))) { return ESP_OK; }
  char* txt = (char*)heap_caps_malloc(BERRY_SCRIPT_MAX, MALLOC_CAP_SPIRAM);
  if (!txt) { return sem_memoria(req); }
  esp_err_t r = ESP_OK;
  const int n = tab5_web_corpo(req, txt, BERRY_SCRIPT_MAX);
  if (n < 0) {
    // tab5_web_corpo ja respondeu (ou a conexao caiu)
  } else if (!berry_script_gravar(arq, txt, n)) {
    r = resultado(req, false, 0, "nao salvou (cartao?)", "");
  } else if (!rodar) {
    char aut[4];
    if (!tab5_web_param(req, "auto", aut, sizeof(aut))) { berry_apps_reler(); }   // script novo: o icone aparece
    r = resultado(req, true, 0, "", "");
  } else {
    char erro[160] = "";
    int linha = 0;
    const bool ok = berry_verificar(txt, n, erro, sizeof(erro), &linha);
    bool aberto = false;
    char onde[12];
    const bool no_navegador = tab5_web_param(req, "onde", onde, sizeof(onde)) && !strcmp(onde, "navegador");
    bool ok_final = ok;
    if (ok) {
      berry_apps_reler();
      if (no_navegador) {
        // O fantasma le o .be do cartao: ja foi gravado acima.
        aberto = berry_fantasma_abrir(arq, erro, sizeof(erro));
        ok_final = aberto;   // sem abrir, 'erro' diz por que (ex.: app Berry aberto no Tab5)
        ESP_LOGI(TAG, "rodar %s no navegador: %s", arq, aberto ? "aberto" : erro);
      } else {
        // Cada abertura le o .be de novo - o que roda e o que acabou de chegar.
        // Script novo so ganha app depois da releitura, que a tela inicial aplica.
        char nome[48];
        berry_script_nome_app(txt, arq, nome, sizeof(nome));
        aberto = sistema_abrir_app(nome);
        ESP_LOGI(TAG, "rodar %s: %s", arq, aberto ? "aberto" : "sem app ainda");
      }
    }
    r = resultado(req, ok_final, linha, erro, aberto ? ",\"aberto\":true" : ",\"aberto\":false");
  }
  heap_caps_free(txt);
  return r;
}

static esp_err_t gravar(httpd_req_t* req) { return gravar_ou_rodar(req, false); }
static esp_err_t rodar(httpd_req_t* req)  { return gravar_ou_rodar(req, true); }

// Para o app que roda no navegador (o fantasma). Sem fantasma, nao faz nada.
static esp_err_t parar_navegador(httpd_req_t* req)
{
  berry_fantasma_fechar();
  return tab5_web_json(req, "{\"ok\":true}");
}

// Ha um app rodando no navegador? A pagina pergunta de tempos em tempos: ele
// fecha sozinho quando um app Berry abre no Tab5.
static esp_err_t estado_navegador(httpd_req_t* req)
{
  return tab5_web_json(req, berry_fantasma_ativo() ? "{\"ativo\":true}" : "{\"ativo\":false}");
}

static esp_err_t verificar(httpd_req_t* req)
{
  char* txt = (char*)heap_caps_malloc(BERRY_SCRIPT_MAX, MALLOC_CAP_SPIRAM);
  if (!txt) { return sem_memoria(req); }
  esp_err_t r = ESP_OK;
  const int n = tab5_web_corpo(req, txt, BERRY_SCRIPT_MAX);
  if (n >= 0) {
    char erro[160] = "";
    int linha = 0;
    const bool ok = berry_verificar(txt, n, erro, sizeof(erro), &linha);
    r = resultado(req, ok, linha, erro, "");
  }
  heap_caps_free(txt);
  return r;
}

static const tab5_web_rota_t ROTAS[] = {
  { "/",              HTTP_GET,  pagina },
  { "/api/scripts",   HTTP_GET,  lista },
  { "/api/script",    HTTP_GET,  ler },
  { "/api/script",    HTTP_POST, gravar },
  { "/api/verificar", HTTP_POST, verificar },
  { "/api/rodar",     HTTP_POST, rodar },
  { "/api/parar_navegador", HTTP_POST, parar_navegador },
  { "/api/navegador", HTTP_GET,  estado_navegador },
  { "/ajuda",         HTTP_GET,  ajuda },
  { "/ajuda.md",      HTTP_GET,  ajuda_md },
  // BERRY AO VIVO: os desenhos do app, como comandos, para o painel "Tela ao vivo"
  { "/ws/tela",       HTTP_GET,  berry_espelho_ws, true, berry_espelho_fechou },
};

bool berry_web_ligar(void)
{
  berry_espelho_iniciar();
  return tab5_web_abrir("Editor", "editor", ROTAS, sizeof(ROTAS) / sizeof(ROTAS[0]));
}
