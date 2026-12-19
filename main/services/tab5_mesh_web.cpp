// O Mesh no navegador do PC - ver tab5_mesh_web.hpp.
#include "tab5_mesh_web.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "tab5_web.hpp"
#include "tab5_mesh.hpp"
#include "tab5_mesh_admin.hpp"   // a configuracao do no (aba Radio)
#include "tab5_mesh_wifi_no.hpp"  // guarda a rede nova do no, como o app
#include "tab5_hora.hpp"         // tab5_hora_fuso_s
#include "tab5_gps.hpp"   // a posicao do Tab5, para a distancia dos nos
#include "ajustes.h"     // ajustes_casa: a posicao de casa, sem GPS

extern const char PAGINA_INICIO[] asm("_binary_tab5_mesh_web_html_start");
extern const char PAGINA_FIM[]    asm("_binary_tab5_mesh_web_html_end");

#define MSGS_MAX 80   // as ultimas de uma conversa, como o app

static esp_err_t pagina(httpd_req_t* req)
{
  return tab5_web_pagina(req, PAGINA_INICIO, PAGINA_FIM, "text/html");
}

// JSON EM PEDACOS: listas que podem ser longas (nos, mensagens) saem item a
// item, sem montar tudo num buffer.
static void comecar_json(httpd_req_t* req)
{
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
}
static void pedaco(httpd_req_t* req, const char* s) { httpd_resp_send_chunk(req, s, HTTPD_RESP_USE_STRLEN); }
static esp_err_t fim_json(httpd_req_t* req) { return httpd_resp_send_chunk(req, nullptr, 0); }

// A conversa do pedido: c=1&idx=N (canal) ou no=N (direta). false = ja respondeu 400.
static bool conversa_do_pedido(httpd_req_t* req, bool* canal, uint8_t* idx, uint32_t* no)
{
  char v[16];
  *canal = tab5_web_param(req, "c", v, sizeof(v)) && v[0] == '1';
  *idx = 0;
  *no = 0;
  if (*canal) {
    if (tab5_web_param(req, "idx", v, sizeof(v))) {
      const int i = atoi(v);
      if (i >= 0 && i < MESH_MAX_CANAIS) { *idx = (uint8_t)i; return true; }
    }
  } else if (tab5_web_param(req, "no", v, sizeof(v))) {
    *no = (uint32_t)strtoul(v, nullptr, 10);
    if (*no && *no != 0xFFFFFFFFu) { return true; }
  }
  httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "conversa invalida");
  return false;
}

static esp_err_t estado(httpd_req_t* req)
{
  char nome[48], nj[64], js[256];
  const uint32_t eu = tab5_mesh_meu_numero();
  nome[0] = 0;
  if (eu) { tab5_mesh_nome_exibicao(eu, nome, sizeof(nome)); }
  tab5_web_json_texto(nj, sizeof(nj), nome);
  // De onde medir a distancia dos nos: o GPS com fixo, senao a casa dos Ajustes
  // (a mesma regra da conversa no app). Graus x 1e7, sem %f; 0,0 = nao ha.
  long lat_i = 0, lon_i = 0;
  const nmea_posicao_t fix = tab5_gps_posicao();
  float lat = 0, lon = 0;
  if (fix.valida && fix.qualidade > 0) { lat = (float)fix.lat; lon = (float)fix.lon; }
  else if (!ajustes_casa(&lat, &lon)) { lat = lon = 0; }
  lat_i = (long)(lat * 1e7f); lon_i = (long)(lon * 1e7f);
  snprintf(js, sizeof(js),
           "{\"eu\":%lu,\"eu_nome\":%s,\"no_ar\":%s,\"conv\":%lu,\"msgs\":%lu,\"envios\":%lu,\"nao_lidas\":%d,"
           "\"eu_lat\":%ld,\"eu_lon\":%ld}",
           (unsigned long)eu, nj, tab5_mesh_no_ar() ? "true" : "false",
           (unsigned long)tab5_mesh_conversas_versao(), (unsigned long)tab5_mesh_total_msgs(),
           (unsigned long)tab5_mesh_envios_versao(), tab5_mesh_nao_lidas(), lat_i, lon_i);
  return tab5_web_json(req, js);
}

static esp_err_t conversas(httpd_req_t* req)
{
  comecar_json(req);
  pedaco(req, "[");
  const int n = tab5_mesh_num_conversas();
  bool primeiro = true;
  for (int i = 0; i < n; ++i) {
    mesh_conversa_t c;
    if (!tab5_mesh_conversa(i, &c) || !c.usada) { continue; }
    char nome[MESH_NOME_CONVERSA * 2 + 4], sub[MESH_NOME_LONGO * 2 + 4], previa[sizeof(c.ultima_texto) * 2 + 4], js[448];
    tab5_web_json_texto(nome, sizeof(nome), c.nome);
    tab5_web_json_texto(sub, sizeof(sub), c.sub);
    tab5_web_json_texto(previa, sizeof(previa), c.ultima_texto);
    // "ultima", "ultima_de" e "previa" dizem se a ultima mensagem mudou: a pagina so
    // le o historico da conversa aberta (api/msgs) quando algum deles muda.
    snprintf(js, sizeof(js), "%s{\"canal\":%s,\"idx\":%u,\"no\":%lu,\"nome\":%s,\"sub\":%s,\"nao_lidas\":%d,\"ultima\":%lu,"
             "\"ultima_de\":%lu,\"previa\":%s}",
             primeiro ? "" : ",", c.canal ? "true" : "false", (unsigned)c.idx, (unsigned long)c.no,
             nome, sub, c.nao_lidas, (unsigned long)c.ultima_em, (unsigned long)c.ultima_de, previa);
    pedaco(req, js);
    primeiro = false;
  }
  pedaco(req, "]");
  return fim_json(req);
}

static esp_err_t canais(httpd_req_t* req)
{
  comecar_json(req);
  pedaco(req, "[");
  const int n = tab5_mesh_num_canais();
  bool primeiro = true;   // nao o 'i': um canal pulado no comeco daria "[,{"
  for (int i = 0; i < n; ++i) {
    uint8_t idx = 0;
    char nome[32], nj[72], js[128];
    bool visivel = false;
    if (!tab5_mesh_canal(i, &idx, nome, sizeof(nome), &visivel)) { continue; }
    tab5_web_json_texto(nj, sizeof(nj), nome);
    snprintf(js, sizeof(js), "%s{\"idx\":%u,\"nome\":%s,\"visivel\":%s}", primeiro ? "" : ",", (unsigned)idx, nj,
             visivel ? "true" : "false");
    primeiro = false;
    pedaco(req, js);
  }
  pedaco(req, "]");
  return fim_json(req);
}

// Um no inteiro, para a aba Nos da pagina. Os textos na PSRAM (ver msg_txt_t).
typedef struct {
  mesh_no_t no;
  char nome[48], nj[100], lj[MESH_NOME_LONGO * 6 + 4], hj[72];
  char js[720];
} no_txt_t;

static esp_err_t nos(httpd_req_t* req)
{
  no_txt_t* t = (no_txt_t*)heap_caps_malloc(sizeof(no_txt_t), MALLOC_CAP_SPIRAM);
  if (!t) { return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "sem memoria"); }
  comecar_json(req);
  pedaco(req, "[");
  const int n = tab5_mesh_num_nos();
  const uint32_t eu = tab5_mesh_meu_numero();
  bool primeiro = true;
  for (int i = 0; i < n; ++i) {
    mesh_no_t* no = &t->no;
    if (!tab5_mesh_no(i, no) || !no->usado || no->num == eu) { continue; }
    tab5_mesh_nome_exibicao(no->num, t->nome, sizeof(t->nome));
    tab5_web_json_texto(t->nj, sizeof(t->nj), t->nome);
    tab5_web_json_texto(t->lj, sizeof(t->lj), no->longo);
    const char* hw = mesh_hw_nome(no->hw);
    char hw_num[8];
    snprintf(hw_num, sizeof(hw_num), "%u", (unsigned)no->hw);
    tab5_web_json_texto(t->hj, sizeof(t->hj), no->hw ? (hw ? hw : hw_num) : "");
    // Sem %f (pilha): SNR em decimos de dB, tensao em mV, posicao em graus x 1e7.
    snprintf(t->js, sizeof(t->js),
             "%s{\"num\":%lu,\"id\":\"%s\",\"nome\":%s,\"longo\":%s,\"hw\":%s,\"visto\":%lu,\"idade\":%ld,"
             "\"saltos\":%u,\"snr10\":%d,\"bat\":%u,\"mv\":%d,\"mqtt\":%s,\"fav\":%s,\"lat\":%ld,\"lon\":%ld,"
             "\"papel\":%u,\"chave\":%s,\"rssi\":%d}",
             primeiro ? "" : ",", (unsigned long)no->num, no->id, t->nj, t->lj, t->hj, (unsigned long)no->visto_em,
             (long)no->idade_s, (unsigned)no->saltos, (int)(no->snr * 10.0f), (unsigned)no->bateria,
             (int)(no->tensao * 1000.0f), no->via_mqtt ? "true" : "false", no->favorito ? "true" : "false",
             (long)(no->tem_pos ? no->lat_i : 0), (long)(no->tem_pos ? no->lon_i : 0),
             (unsigned)no->papel, no->tem_chave ? "true" : "false", (int)no->rssi);
    pedaco(req, t->js);
    primeiro = false;
  }
  heap_caps_free(t);
  pedaco(req, "]");
  return fim_json(req);
}

// A saude da malha (o que o nosso no conta de si). Inteiros: uso em decimos de %.
static esp_err_t saude(httpd_req_t* req)
{
  mesh_saude_t m;
  tab5_mesh_saude(&m);
  char js[320];
  snprintf(js, sizeof(js),
           "{\"tem_local\":%s,\"tem_metricas\":%s,\"uso_canal10\":%d,\"airtime10\":%d,\"uptime\":%lu,"
           "\"ruido\":%ld,\"online\":%u,\"total\":%u,\"tx\":%lu,\"rx\":%lu,\"ruins\":%lu,\"repetidos\":%lu,"
           "\"via\":%u,\"enlace\":\"%s\"}",
           m.tem_local ? "true" : "false", m.tem_metricas ? "true" : "false", (int)(m.uso_canal * 10.0f),
           (int)(m.airtime_tx * 10.0f), (unsigned long)m.uptime_s, (long)m.piso_ruido, (unsigned)m.nos_online,
           (unsigned)m.nos_total, (unsigned long)m.pkt_tx, (unsigned long)m.pkt_rx, (unsigned long)m.pkt_ruins,
           (unsigned long)m.pkt_repetidos, (unsigned)tab5_mesh_via(), tab5_mesh_enlace_descricao());
  return tab5_web_json(req, js);
}

// Estrela num no (a mesma do app: vai para o no quando ele estiver ai).
static esp_err_t favorito(httpd_req_t* req)
{
  char v[16];
  if (!tab5_web_param(req, "no", v, sizeof(v))) { return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "falta o no"); }
  const uint32_t no = (uint32_t)strtoul(v, nullptr, 10);
  const bool sim = tab5_web_param(req, "sim", v, sizeof(v)) && v[0] == '1';
  tab5_mesh_definir_favorito(no, sim);
  return tab5_web_json(req, "{\"ok\":true}");
}

// OS TEXTOS DE UMA MENSAGEM NA PSRAM, nao na pilha: a do httpd e interna e
// pequena (WEB_PILHA), e com eles nela + o historico do cartao + o printf ela
// ESTOUROU (Breakpoint do fim de pilha dentro do snprintf).
typedef struct {
  char nome[48], nj[100], tj[MESH_TEXTO * 6 + 4], ej[48];
  char js[MESH_TEXTO * 6 + 400];
} msg_txt_t;

static esp_err_t msgs(httpd_req_t* req)
{
  bool canal;
  uint8_t idx;
  uint32_t no;
  if (!conversa_do_pedido(req, &canal, &idx, &no)) { return ESP_OK; }
  mesh_msg_t* m = (mesh_msg_t*)heap_caps_malloc(MSGS_MAX * sizeof(mesh_msg_t), MALLOC_CAP_SPIRAM);
  msg_txt_t* t = (msg_txt_t*)heap_caps_malloc(sizeof(msg_txt_t), MALLOC_CAP_SPIRAM);
  if (!m || !t) { heap_caps_free(m); heap_caps_free(t); return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "sem memoria"); }
  const int n = tab5_mesh_historico_de(canal, idx, no, m, MSGS_MAX);
  // Lida no PC = lida (como abrir a conversa no app).
  const int vis = tab5_mesh_conversa_indice(canal, idx, no);
  if (vis >= 0) { tab5_mesh_marcar_conversa_lida(vis); }
  const uint32_t eu = tab5_mesh_meu_numero();
  comecar_json(req);
  pedaco(req, "[");
  for (int i = 0; i < n; ++i) {
    const bool minha = eu && m[i].de == eu;
    tab5_mesh_nome_exibicao(m[i].de, t->nome, sizeof(t->nome));
    tab5_web_json_texto(t->nj, sizeof(t->nj), t->nome);
    tab5_web_json_texto(t->tj, sizeof(t->tj), m[i].texto);
    uint8_t envio = m[i].envio, erro = m[i].erro;
    if (minha && m[i].id) { envio = tab5_mesh_estado_envio(m[i].id, &erro); }   // o do momento
    tab5_web_json_texto(t->ej, sizeof(t->ej), envio == MESH_FALHOU ? mesh_erro_nome(erro) : "");
    // Sem %f: formatar ponto flutuante e o que mais gasta pilha no printf.
    snprintf(t->js, sizeof(t->js),
             "%s{\"id\":%lu,\"resposta\":%lu,\"reacao\":%s,\"de\":%lu,\"nome\":%s,\"texto\":%s,\"quando\":%lu,\"minha\":%s,\"envio\":%u,\"erro\":%s,"
             "\"mqtt\":%s,\"saltos\":%u,\"snr10\":%d,\"rssi\":%ld}",
             i ? "," : "", (unsigned long)m[i].id, (unsigned long)m[i].resposta, m[i].reacao ? "true" : "false",
             (unsigned long)m[i].de, t->nj, t->tj, (unsigned long)m[i].quando, minha ? "true" : "false",
             (unsigned)envio, t->ej, m[i].via_mqtt ? "true" : "false", (unsigned)m[i].saltos,
             (int)(m[i].snr * 10.0f), (long)m[i].rssi);
    pedaco(req, t->js);
  }
  heap_caps_free(m);
  heap_caps_free(t);
  pedaco(req, "]");
  return fim_json(req);
}

static esp_err_t enviar(httpd_req_t* req)
{
  bool canal;
  uint8_t idx;
  uint32_t no;
  if (!conversa_do_pedido(req, &canal, &idx, &no)) { return ESP_OK; }
  char texto[MESH_PAYLOAD_MAX + 1];
  const int n = tab5_web_corpo(req, texto, sizeof(texto));
  if (n < 0) { return ESP_OK; }   // grande demais: ja respondeu 413
  if (n == 0) { return tab5_web_json(req, "{\"ok\":false,\"erro\":\"mensagem vazia\"}"); }
  if (!tab5_mesh_servico_ativo()) { return tab5_web_json(req, "{\"ok\":false,\"erro\":\"o Mesh esta desligado no Tab5\"}"); }
  // A conversa aparece na coluna (a direta com quem ainda nao falou, o canal escondido).
  if (canal) { tab5_mesh_conversa_do_canal(idx); } else { tab5_mesh_conversa_com(no); }
  // Opcionais: resposta=<id da mensagem> e reacao=1 (o texto e um emoji de reacao a ela).
  char v[16];
  const uint32_t resposta = tab5_web_param(req, "resposta", v, sizeof(v)) ? (uint32_t)strtoul(v, nullptr, 10) : 0;
  const bool reacao = tab5_web_param(req, "reacao", v, sizeof(v)) && v[0] == '1';
  if (reacao && (resposta == 0 || n > 16)) { return tab5_web_json(req, "{\"ok\":false,\"erro\":\"reacao invalida\"}"); }
  const bool ok = tab5_mesh_enviar_resposta(canal ? 0xFFFFFFFFu : no, canal ? idx : 0, texto, resposta, reacao);
  return tab5_web_json(req, ok ? "{\"ok\":true,\"erro\":\"\"}" : "{\"ok\":false,\"erro\":\"o no nao respondeu (enlace mudo)\"}");
}

// ---------------------------------------------------------------------------
// A CONFIGURACAO DO NO (aba Radio) - a mesma da tela do Tab5
// (app_mesh/app_mesh_cfg_radio.cpp): as listas abaixo SAO as opcoes dela, e o
// POST so aceita valor que esteja na lista do campo.
// ---------------------------------------------------------------------------
static const int32_t V_BOOL[]       = { 0, 1 };
static const int32_t V_PAPEL[]      = { 0, 1, 8, 5, 6, 2, 11 };
static const int32_t V_SALTOS[]     = { 1, 2, 3, 4, 5, 6, 7 };
static const int32_t V_TX[]         = { 0, 10, 14, 17, 20, 22, 27, 30 };
static const int32_t V_POS_S[]      = { 0, 300, 900, 1800, 3600, 21600, 43200 };
static const int32_t V_NODEINFO_S[] = { 0, 3600, 10800, 21600, 43200, 86400 };
static const int32_t V_TELE_S[]     = { 0, 900, 1800, 3600, 7200, 21600 };
static const int32_t V_TELA_S[]     = { 0, 15, 30, 60, 300, 900 };
static const int32_t V_REBROAD[]    = { 0, 1, 2, 3, 4, 5 };
static const int32_t V_BUZINA[]     = { 0, 1, 2, 3, 4 };
static const int32_t V_POS_DIST[]   = { 0, 25, 50, 100, 200, 500 };
static const int32_t V_POS_INTERV[] = { 0, 30, 60, 300, 900, 1800 };
static const int32_t V_VIZ_S[]      = { 14400, 21600, 43200, 86400 };   // o firmware nao aceita menos de 4 h
static const int32_t V_PRECISAO[]   = { 0, 32, 18, 16, 14, 12 };

typedef struct { const char* nome; int campo; const int32_t* opc; int n; } campo_web_t;
#define CW(nome, campo, v) { nome, campo, v, (int)(sizeof(v) / sizeof((v)[0])) }
static const campo_web_t CAMPOS_WEB[] = {
  CW("papel",           MESH_CFG_PAPEL,           V_PAPEL),
  CW("nodeinfo_s",      MESH_CFG_NODEINFO_S,      V_NODEINFO_S),
  CW("pos_s",           MESH_CFG_POS_S,           V_POS_S),
  CW("saltos",          MESH_CFG_SALTOS,          V_SALTOS),
  CW("tx_dbm",          MESH_CFG_TX_DBM,          V_TX),
  CW("bt",              MESH_CFG_BT,              V_BOOL),
  CW("mqtt",            MESH_CFG_MQTT,            V_BOOL),
  CW("tele_s",          MESH_CFG_TELE_S,          V_TELE_S),
  CW("mqtt_proxy",      MESH_CFG_MQTT_PROXY,      V_BOOL),
  CW("pos_inteligente", MESH_CFG_POS_INTELIGENTE, V_BOOL),
  CW("gps_modo",        MESH_CFG_GPS_MODO,        V_BOOL),   // 2 = a placa nao tem GPS: o firmware decide, nao se grava
  CW("tela_s",          MESH_CFG_TELA_S,          V_TELA_S),
  CW("ok_mqtt",         MESH_CFG_OK_MQTT,         V_BOOL),
  CW("rebroadcast",     MESH_CFG_REBROADCAST,     V_REBROAD),
  CW("led_apagado",     MESH_CFG_LED_APAGADO,     V_BOOL),   // cru: 1 = LED desligado (a pagina mostra invertido)
  CW("buzina",          MESH_CFG_BUZINA,          V_BUZINA),
  CW("pos_dist",        MESH_CFG_POS_DIST,        V_POS_DIST),
  CW("pos_interv",      MESH_CFG_POS_INTERV,      V_POS_INTERV),
  CW("girar",           MESH_CFG_GIRAR,           V_BOOL),
  CW("relogio12",       MESH_CFG_RELOGIO12,       V_BOOL),
  CW("unidades",        MESH_CFG_UNIDADES,        V_BOOL),
  CW("ignora_mqtt",     MESH_CFG_IGNORA_MQTT,     V_BOOL),
  CW("viz",             MESH_CFG_VIZ,             V_BOOL),
  CW("viz_s",           MESH_CFG_VIZ_S,           V_VIZ_S),
  CW("viz_lora",        MESH_CFG_VIZ_LORA,        V_BOOL),
};
#define N_CAMPOS_WEB ((int)(sizeof(CAMPOS_WEB) / sizeof(CAMPOS_WEB[0])))

static bool valor_na_lista(const int32_t* l, int n, int32_t v)
{
  for (int i = 0; i < n; ++i) { if (l[i] == v) { return true; } }
  return false;
}

// O fuso do Tab5 no formato do no (o unico alem de "" que o POST aceita).
static void fuso_tab5(char* out, size_t n) { mesh_tz_posix(tab5_hora_fuso_s(), out, n); }

static esp_err_t radio_ler(httpd_req_t* req)
{
  mesh_cfg_t c;
  mesh_cfg_ler(&c);
  const uint32_t eu = tab5_mesh_meu_numero();
  char longo[MESH_NOME_LONGO] = "", curto[MESH_NOME_CURTO] = "";
  if (eu) { tab5_mesh_nome_longo_cache(eu, longo, sizeof(longo)); tab5_mesh_nome_cache(eu, curto, sizeof(curto)); }
  char t5[24], j1[MESH_NOME_LONGO * 6 + 4], j2[MESH_NOME_CURTO * 6 + 4], j3[64], j4[64], js[256];
  fuso_tab5(t5, sizeof(t5));
  comecar_json(req);
  tab5_web_json_texto(j1, sizeof(j1), mesh_cfg_motivo());
  tab5_web_json_texto(j2, sizeof(j2), c.tz);
  tab5_web_json_texto(j3, sizeof(j3), t5);
  snprintf(js, sizeof(js), "{\"estado\":%u,\"motivo\":%s,\"precisao\":%ld,\"uplink\":%d,\"tz\":%s,\"tz_conhecido\":%s,\"tz_tab5\":%s,",
           (unsigned)c.estado, j1, (long)c.precisao, (int)c.uplink, j2, c.tz_conhecido ? "true" : "false", j3);
  pedaco(req, js);
  tab5_web_json_texto(j1, sizeof(j1), longo);
  tab5_web_json_texto(j2, sizeof(j2), curto);
  tab5_web_json_texto(j3, sizeof(j3), c.firmware);
  const char* hw = mesh_hw_nome(c.hw);
  tab5_web_json_texto(j4, sizeof(j4), c.hw ? (hw ? hw : "") : "");
  snprintf(js, sizeof(js), "\"longo\":%s,\"curto\":%s,\"regiao\":%ld,\"preset\":%ld,\"usa_preset\":%s,\"firmware\":%s,\"hw\":%s,\"campos\":{",
           j1, j2, (long)c.regiao, (long)c.preset, c.usa_preset ? "true" : "false", j3, j4);
  pedaco(req, js);
  for (int i = 0; i < N_CAMPOS_WEB; ++i) {
    const int k = CAMPOS_WEB[i].campo;
    snprintf(js, sizeof(js), "%s\"%s\":{\"v\":%ld,\"ok\":%s}", i ? "," : "", CAMPOS_WEB[i].nome, (long)c.v[k],
             c.conhecido[k] ? "true" : "false");
    pedaco(req, js);
  }
  // Wi-Fi do no (a senha nunca vem do no) e a posicao fixa. gps_fixo: o Tab5 tem fixo para fixar o no.
  const nmea_posicao_t g = tab5_gps_posicao();
  char js2[360];
  tab5_web_json_texto(j1, sizeof(j1), c.wifi_ssid);
  snprintf(js2, sizeof(js2), "},\"tem_wifi\":%s,\"wifi_conhecido\":%s,\"wifi_ligado\":%s,\"wifi_ssid\":%s,\"pos_fixa\":%s,\"gps_fixo\":%s}",
           c.tem_wifi ? "true" : "false", c.wifi_conhecido ? "true" : "false", c.wifi_ligado ? "true" : "false", j1,
           c.pos_fixa ? "true" : "false", (g.valida && g.qualidade > 0) ? "true" : "false");
  pedaco(req, js2);
  return fim_json(req);
}

// Um parametro inteiro da lista dada. 1 = veio e vale; 0 = nao veio; -1 = veio fora da lista.
static int param_da_lista(httpd_req_t* req, const char* nome, const int32_t* l, int n, int32_t* v)
{
  char t[16];
  if (!tab5_web_param(req, nome, t, sizeof(t))) { return 0; }
  char* fim;
  const long x = strtol(t, &fim, 10);
  if (t[0] == 0 || *fim != 0 || !valor_na_lista(l, n, (int32_t)x)) { return -1; }
  *v = (int32_t)x;
  return 1;
}

// Nome do no: ASCII visivel, do tamanho certo (o que o no mostra na telinha).
static bool nome_valido(const char* s, size_t max)
{
  const size_t k = strlen(s);
  if (k == 0 || k > max) { return false; }
  for (size_t i = 0; i < k; ++i) { if ((unsigned char)s[i] < 0x20 || (unsigned char)s[i] > 0x7E) { return false; } }
  return true;
}

// Senha do Wi-Fi: 8 a 63 letras ASCII visiveis (o que o firmware do no aceita).
static bool psk_valida(const char* s)
{
  const size_t k = strlen(s);
  if (k < 8 || k > 63) { return false; }
  for (size_t i = 0; i < k; ++i) { if ((unsigned char)s[i] < 0x20 || (unsigned char)s[i] > 0x7E) { return false; } }
  return true;
}

static esp_err_t radio_gravar(httpd_req_t* req)
{
  static const char* const INVALIDO = "valor invalido";
  mesh_cfg_t c;
  mesh_cfg_ler(&c);
  mesh_cfg_mudanca_t m;
  memset(&m, 0, sizeof(m));
  bool enviou[MESH_CFG_N] = { };
  char t[64];   // maior que qualquer nome valido: o que passar do limite e recusado, nao cortado
  int32_t v = 0;

  // TUDO e validado antes de gravar qualquer coisa: um valor ruim = 400 e nada muda.
  for (int i = 0; i < N_CAMPOS_WEB; ++i) {
    const int k = CAMPOS_WEB[i].campo;
    const int r = param_da_lista(req, CAMPOS_WEB[i].nome, CAMPOS_WEB[i].opc, CAMPOS_WEB[i].n, &v);
    if (r < 0) { return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, INVALIDO); }
    if (r == 0) { continue; }
    enviou[k] = true;
    m.v[k] = v;
    m.muda[k] = (v != c.v[k]);
  }
  // A regra MQTT x proxy (a mesma do app). Com os dois no pedido o par tem que fechar.
  const int32_t mqtt_final  = enviou[MESH_CFG_MQTT]       ? m.v[MESH_CFG_MQTT]       : c.v[MESH_CFG_MQTT];
  const int32_t proxy_final = enviou[MESH_CFG_MQTT_PROXY] ? m.v[MESH_CFG_MQTT_PROXY] : c.v[MESH_CFG_MQTT_PROXY];
  if (enviou[MESH_CFG_MQTT] && enviou[MESH_CFG_MQTT_PROXY]) {
    if (proxy_final && !mqtt_final) { return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, INVALIDO); }
  } else if (enviou[MESH_CFG_MQTT])       { mesh_cfg_mqtt_ligar(&m, &c, mqtt_final != 0); }
  else if (enviou[MESH_CFG_MQTT_PROXY])   { mesh_cfg_proxy_ligar(&m, &c, proxy_final != 0); }

  if (tab5_web_param(req, "longo", t, sizeof(t))) {
    if (!nome_valido(t, MESH_NOME_LONGO - 1)) { return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, INVALIDO); }
    snprintf(m.longo, sizeof(m.longo), "%s", t);
  }
  if (tab5_web_param(req, "curto", t, sizeof(t))) {
    if (!nome_valido(t, 4)) { return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, INVALIDO); }
    snprintf(m.curto, sizeof(m.curto), "%s", t);
  }
  if (tab5_web_param(req, "tz", t, sizeof(t))) {
    char t5[24];
    fuso_tab5(t5, sizeof(t5));
    if (t[0] && strcmp(t, t5)) { return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, INVALIDO); }
    snprintf(m.tz, sizeof(m.tz), "%s", t);
    m.tz_muda = (strcmp(m.tz, c.tz) != 0);
  }
  const int rp = param_da_lista(req, "precisao", V_PRECISAO, sizeof(V_PRECISAO) / sizeof(V_PRECISAO[0]), &v);
  if (rp < 0) { return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, INVALIDO); }
  if (rp > 0) { m.precisao = v; m.precisao_muda = (v != c.precisao); }
  const int ru = param_da_lista(req, "uplink", V_BOOL, 2, &v);
  if (ru < 0) { return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, INVALIDO); }
  if (ru > 0) { m.uplink = (v != 0); m.uplink_muda = (m.uplink != (c.uplink == 1)); }

  // Wi-Fi do no: wifi=0|1 liga/desliga; wifi_ssid + wifi_psk juntos (ou wifi_aberta=1 sem senha) trocam
  // a rede e ligam o Wi-Fi. Mesma regra do app: nome E senha juntos.
  char ssid[40] = "", psk[70] = "";   // maiores que o limite: o que passar dele e recusado, nao cortado
  const bool tem_ssid = tab5_web_param(req, "wifi_ssid", ssid, sizeof(ssid));
  const bool tem_psk = tab5_web_param(req, "wifi_psk", psk, sizeof(psk));
  int32_t liga = 0, aberta = 0;
  const int rw = param_da_lista(req, "wifi", V_BOOL, 2, &liga);
  const int ra = param_da_lista(req, "wifi_aberta", V_BOOL, 2, &aberta);
  const bool mexeu_wifi = tem_ssid || tem_psk || rw != 0 || ra != 0;
  if (rw < 0 || ra < 0 || (mexeu_wifi && !c.wifi_conhecido)) { return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, INVALIDO); }
  if (tem_ssid || tem_psk || aberta) {
    // rede nova: nome 1..32 e senha 8..63 (ou vazia so com "rede aberta"); nunca so um dos dois; e nao cabe desligar junto
    const bool psk_ok = aberta ? !psk[0] : psk_valida(psk);
    if (!tem_ssid || !nome_valido(ssid, 32) || !(tem_psk || aberta) || !psk_ok || (rw > 0 && !liga)) {
      return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, INVALIDO);
    }
    snprintf(m.wifi_ssid, sizeof(m.wifi_ssid), "%s", ssid);
    snprintf(m.wifi_psk, sizeof(m.wifi_psk), "%s", psk);
    m.wifi_aberta = (aberta != 0);
    m.wifi_muda = true;
    m.wifi_liga = true;
  } else if (rw > 0) {
    m.wifi_liga = (liga != 0);
    m.wifi_muda = (m.wifi_liga != c.wifi_ligado);
    mesh_cfg_wifi_reenviar_atual(&m, &c);
  }

  bool algo = m.longo[0] || m.curto[0] || m.tz_muda || m.precisao_muda || m.uplink_muda || m.wifi_muda || m.wifi_ssid[0];
  for (int k = 0; k < MESH_CFG_N; ++k) { algo |= m.muda[k]; }
  if (!algo) { return tab5_web_json(req, "{\"ok\":false,\"motivo\":\"nada mudou\"}"); }
  const bool gravou = mesh_cfg_gravar(&m);
  if (gravou && tem_ssid) { mesh_wifi_no_salvar(m.wifi_ssid, m.wifi_psk); }   // guardada para a proxima vez, como no app
  memset(&m, 0, sizeof(m));   // a senha nao fica na pilha
  memset(psk, 0, sizeof(psk));
  if (gravou) { return tab5_web_json(req, "{\"ok\":true}"); }
  char mj[120], js[160];
  tab5_web_json_texto(mj, sizeof(mj), mesh_cfg_motivo());
  snprintf(js, sizeof(js), "{\"ok\":false,\"motivo\":%s}", mj);
  return tab5_web_json(req, js);
}

// Acoes do no que nao passam pela transacao: a=hora (acerta com a hora do Tab5), a=reiniciar, a=fixar (posicao fixa = GPS do Tab5) ou a=soltar.
static esp_err_t radio_acao(httpd_req_t* req)
{
  char a[16];
  if (!tab5_web_param(req, "a", a, sizeof(a))) { return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "falta a acao"); }
  mesh_cfg_t c;
  mesh_cfg_ler(&c);
  if (c.estado != MESH_CFG_PRONTO) { return tab5_web_json(req, "{\"ok\":false}"); }
  bool ok;
  if      (!strcmp(a, "hora"))      { ok = mesh_cfg_acertar_hora(); }
  else if (!strcmp(a, "reiniciar")) { ok = mesh_cfg_reiniciar(); }
  else if (!strcmp(a, "fixar"))     { ok = mesh_cfg_posicao_fixa_do_gps(); }   // falha sem fixo do GPS do Tab5
  else if (!strcmp(a, "soltar"))    { ok = c.pos_fixa && mesh_cfg_tirar_posicao_fixa(); }
  else { return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "acao invalida"); }
  return tab5_web_json(req, ok ? "{\"ok\":true}" : "{\"ok\":false}");
}

static const tab5_web_rota_t ROTAS[] = {
  { "/",               HTTP_GET,  pagina },
  { "/api/estado",     HTTP_GET,  estado },
  { "/api/conversas",  HTTP_GET,  conversas },
  { "/api/canais",     HTTP_GET,  canais },
  { "/api/nos",        HTTP_GET,  nos },
  { "/api/msgs",       HTTP_GET,  msgs },
  { "/api/enviar",     HTTP_POST, enviar },
  { "/api/saude",      HTTP_GET,  saude },
  { "/api/favorito",   HTTP_POST, favorito },
  { "/api/radio",      HTTP_GET,  radio_ler },
  { "/api/radio",      HTTP_POST, radio_gravar },
  { "/api/radio/acao", HTTP_POST, radio_acao },
};

bool tab5_mesh_web_ligar(void)
{
  return tab5_web_abrir("Mesh", "mesh", ROTAS, sizeof(ROTAS) / sizeof(ROTAS[0]));
}
