// A analise da rede no navegador - ver tab5_lan_web.hpp.
#include "tab5_lan_web.hpp"

#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "tab5_lan_interno.hpp"   // lan_relatorio_id (nome do arquivo baixado)
#include "tab5_web.hpp"

static const char* TAG = "lan_web";

extern const char PAGINA_INICIO[] asm("_binary_tab5_lan_web_html_start");
extern const char PAGINA_FIM[]    asm("_binary_tab5_lan_web_html_end");

// O dono da parte do servidor e o app que o aviso abre: o mesmo nome do app.
#define DONO_WEB "Rede"

static esp_err_t pagina(httpd_req_t* req)
{
  return tab5_web_pagina(req, PAGINA_INICIO, PAGINA_FIM, "text/html");
}

// Resposta curta {"ok":...,"erro":"..."}; o erro vem do servico, entao passa pelo escape.
static esp_err_t resposta(httpd_req_t* req, bool ok, const char* erro)
{
  char ej[64 * 6 + 4], js[64 * 6 + 40];
  tab5_web_json_texto(ej, sizeof(ej), erro);
  snprintf(js, sizeof(js), "{\"ok\":%s,\"erro\":%s}", ok ? "true" : "false", ej);
  return tab5_web_json(req, js);
}

static const char* nome_da_fase(tab5_lan_fase_t f)
{
  switch (f) {
    case LAN_PARADA:     return "parada";
    case LAN_ANALISANDO: return "analisando";
    case LAN_PRONTA:     return "pronta";
    case LAN_CANCELADA:  return "cancelada";
    case LAN_ERRO:       return "erro";
  }
  return "parada";
}

static const char* nome_do_modo(tab5_lan_modo_t m)
{
  switch (m) {
    case LAN_M_ANALISE:   return "analise";
    case LAN_M_PORTAS:    return "portas";
    case LAN_M_QUALIDADE: return "qualidade";
  }
  return "analise";
}

static esp_err_t estado(httpd_req_t* req)
{
  tab5_lan_estado_t e;
  tab5_lan_estado(&e);
  char ej[64 * 6 + 4], js[800];
  tab5_web_json_texto(ej, sizeof(ej), e.erro);
  snprintf(js, sizeof(js),
           "{\"fase\":\"%s\",\"pct\":%u,\"etapa\":\"%s\",\"etapa_id\":\"%s\",\"duracao_ms\":%lu,\"n\":%d,\"erro\":%s,\"rodando\":%s,\"versao\":%lu,"
           "\"parcial\":%s,\"isolamento\":%s,\"modo\":\"%s\",\"n_novos\":%d,\"n_sumidos\":%d,\"n_mudou_ip\":%d,"
           "\"tem_analise\":%s,\"tem_portas\":%s,\"tem_qualidade\":%s}",
           nome_da_fase(e.fase), (unsigned)e.pct, e.etapa, tab5_lan_etapa_id(e.etapa_id), (unsigned long)e.duracao_ms,
           e.n_aparelhos, ej,
           e.fase == LAN_ANALISANDO ? "true" : "false", (unsigned long)tab5_lan_versao(),
           e.parcial ? "true" : "false", e.isolamento ? "true" : "false",
           nome_do_modo(e.modo), e.n_novos, e.n_sumidos, e.n_mudou_ip,
           e.tem_analise ? "true" : "false", e.portas_quando ? "true" : "false", e.tem_qualidade ? "true" : "false");
  return tab5_web_json(req, js);
}

// ---- o relatorio, em pedacos -----------------------------------------------
// O serializador manda uma linha por vez; junta num buffer e so envia quando
// enche (menos pedacos HTTP, menos idas e vindas pela rede).
typedef struct {
  httpd_req_t* req;
  char         buf[1400];
  size_t       n;
  bool         falhou;   // o navegador desistiu: para de serializar
} envio_t;

static bool descarregar(envio_t* x)
{
  if (x->n && httpd_resp_send_chunk(x->req, x->buf, x->n) != ESP_OK) { x->falhou = true; }
  x->n = 0;
  return !x->falhou;
}

static bool enviar_trecho(const char* trecho, size_t n, void* ctx)
{
  envio_t* x = (envio_t*)ctx;
  if (x->n + n > sizeof(x->buf) && !descarregar(x)) { return false; }
  if (n > sizeof(x->buf)) {   // uma linha maior que o buffer (nao deve ocorrer): vai direto
    if (httpd_resp_send_chunk(x->req, trecho, n) != ESP_OK) { x->falhou = true; }
    return !x->falhou;
  }
  memcpy(x->buf + x->n, trecho, n);
  x->n += n;
  return true;
}

static esp_err_t relatorio(httpd_req_t* req)
{
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  char baixar[4];
  if (tab5_web_param(req, "baixar", baixar, sizeof(baixar)) && baixar[0] == '1') {
    char id[TAB5_LAN_ID], disp[64];
    if (!lan_relatorio_id(id)) { snprintf(id, sizeof(id), "atual"); }
    snprintf(disp, sizeof(disp), "attachment; filename=\"rede_%s.json\"", id);
    httpd_resp_set_hdr(req, "Content-Disposition", disp);
  }
  envio_t* x = (envio_t*)heap_caps_malloc(sizeof(envio_t), MALLOC_CAP_SPIRAM);   // fora da pilha pequena do httpd
  if (!x) { return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "sem memoria"); }
  x->req = req;
  x->n = 0;
  x->falhou = false;
  const bool ok = tab5_lan_relatorio(enviar_trecho, x);
  const bool nada_enviado = !ok && !x->falhou && x->n == 0;
  if (ok) { descarregar(x); }
  const bool falhou = x->falhou;
  heap_caps_free(x);
  if (nada_enviado) { return httpd_resp_send(req, "{\"vazio\":true}", HTTPD_RESP_USE_STRLEN); }   // ainda nao ha analise
  if (falhou) { httpd_resp_send_chunk(req, nullptr, 0); return ESP_FAIL; }
  return httpd_resp_send_chunk(req, nullptr, 0);
}

static esp_err_t analisar(httpd_req_t* req)
{
  if (tab5_lan_analisar()) { return resposta(req, true, ""); }
  tab5_lan_estado_t e;
  tab5_lan_estado(&e);
  return resposta(req, false, e.recusa);
}

static esp_err_t cancelar(httpd_req_t* req)
{
  tab5_lan_parar();
  return resposta(req, true, "");
}

// Verificar portas: a pagina ja pediu confirmacao ao usuario (confirm()).
static esp_err_t portas(httpd_req_t* req)
{
  if (tab5_lan_verificar_portas()) { return resposta(req, true, ""); }
  tab5_lan_estado_t e;
  tab5_lan_estado(&e);
  return resposta(req, false, e.recusa);
}

static esp_err_t qualidade(httpd_req_t* req)
{
  if (tab5_lan_testar_qualidade()) { return resposta(req, true, ""); }
  tab5_lan_estado_t e;
  tab5_lan_estado(&e);
  return resposta(req, false, e.recusa);
}

// O indice das redes guardadas, da memoria (nao toca no cartao):
// {"lido":true|false,"arquivos":[{"id","ssid","quando","n","novos","sumidos"}]}
static esp_err_t arquivos(httpd_req_t* req)
{
  tab5_lan_arquivo_t lista[TAB5_LAN_ARQUIVOS_MAX];
  const int n = tab5_lan_arquivos_memoria(lista, TAB5_LAN_ARQUIVOS_MAX);
  const size_t cap = 4096;
  char* js = (char*)heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);   // fora da pilha pequena do httpd
  if (!js) { return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "sem memoria"); }
  size_t k = (size_t)snprintf(js, cap, "{\"lido\":%s,\"arquivos\":[", n >= 0 ? "true" : "false");
  for (int i = 0; i < n && k + 300 < cap; ++i) {
    char ssid[33 * 6 + 4];
    tab5_web_json_texto(ssid, sizeof(ssid), lista[i].ssid);
    k += (size_t)snprintf(js + k, cap - k, "%s{\"id\":\"%s\",\"ssid\":%s,\"quando\":%lu,\"n\":%d,\"novos\":%d,\"sumidos\":%d}",
                          i ? "," : "", lista[i].id, ssid, (unsigned long)lista[i].quando, lista[i].n, lista[i].novos, lista[i].sumidos);
  }
  snprintf(js + k, cap - k, "]}");
  const esp_err_t r = tab5_web_json(req, js);
  heap_caps_free(js);
  return r;
}

// Apaga a analise guardada de uma rede: ?id=<12 hex>. O id vem de fora: so passa se for
// exatamente 12 caracteres hex minusculos (nada de caminho nem de "apagar tudo").
static esp_err_t apagar(httpd_req_t* req)
{
  char id[16];
  if (!tab5_web_param(req, "id", id, sizeof(id)) || strlen(id) != 12) { return resposta(req, false, "id invalido"); }
  for (int i = 0; i < 12; ++i) {
    const char c = id[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) { return resposta(req, false, "id invalido"); }
  }
  return resposta(req, tab5_lan_apagar(id), "");   // false: cartao emprestado ao computador ou nao existe
}

static const tab5_web_rota_t ROTAS[] = {
  { "/",              HTTP_GET,  pagina },
  { "/api/estado",    HTTP_GET,  estado },
  { "/api/relatorio", HTTP_GET,  relatorio },
  { "/api/analisar",  HTTP_POST, analisar },
  { "/api/cancelar",  HTTP_POST, cancelar },
  { "/api/portas",    HTTP_POST, portas },
  { "/api/qualidade", HTTP_POST, qualidade },
  { "/api/arquivos",  HTTP_GET,  arquivos },
  { "/api/apagar",    HTTP_POST, apagar },
};

bool tab5_lan_web_ligar(void)
{
  const bool ok = tab5_web_abrir(DONO_WEB, "rede", ROTAS, sizeof(ROTAS) / sizeof(ROTAS[0]));
  if (!ok) { ESP_LOGW(TAG, "a pagina /rede/ nao abriu (sem Wi-Fi ou sem vaga)"); }
  return ok;
}
