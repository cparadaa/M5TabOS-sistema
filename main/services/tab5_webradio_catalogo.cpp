// RADIO ONLINE - o catalogo: a busca de estacoes no Radio Browser (API publica,
// sem chave) e o "clique" que conta a estacao tocada.
//
// UMA TAREFA POR BUSCA (pilha de 8 KB na PSRAM, prioridade 2): ela baixa o JSON
// para um buffer da PSRAM (ate 96 KB), le com cJSON (os nos tambem vao para a
// PSRAM, ver o cJSON_InitHooks do main.cpp), guarda ate 30 estacoes e termina
// sozinha. So uma busca por vez.
//
// OS ESPELHOS: o Radio Browser pede para nao fixar um servidor. Comeca num
// sorteado e passa ao proximo se a conexao falhar ou o status nao for 200.
//
// QUEM PEDE nao espera: consulta tab5_webradio_resultados() depois.
#include "tab5_webradio_interno.hpp"
#include "idioma.h"
#include "recursos.h"
#include "tab5_wifi.hpp"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "cJSON.h"
#include <cctype>
#include <cstdio>
#include <cstring>
#include <strings.h>

static const char* TAG = "webradio";

#define BUSCA_PILHA        8192
#define CLIQUE_PILHA       6144
#define TAREFA_PRIORIDADE  2
#define TIMEOUT_MS         8000
#define CORPO_MAX          (96 * 1024)    // o teto do JSON de uma busca
#define TERMO_MAX          40
#define N_ESPELHOS         3
// Nome proprio no recurso de rede: o do servico da estacao nao pode ser solto por aqui.
#define CAT_NOME           "Rádio (busca)"

// Servidores do Radio Browser (conferido em 16/11/2026: nl1 e at1 sumiram do
// DNS). "all" e o nome oficial que o proprio servico distribui entre os
// servidores vivos; de1 e de2 ficam de reserva se o "all" falhar.
static const char* const ESPELHOS[N_ESPELHOS] = { "all", "de1", "de2" };

// ---------------------------------------------------------------------------
// TEXTO E UUID
// ---------------------------------------------------------------------------
bool wr_uuid_valido(const char* uuid)
{
  if (!uuid || strnlen(uuid, WEBRADIO_UUID) != WEBRADIO_UUID - 1) { return false; }
  for (int i = 0; i < WEBRADIO_UUID - 1; ++i) {
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (uuid[i] != '-') { return false; }
    } else if (!isxdigit((unsigned char)uuid[i])) {
      return false;
    }
  }
  return true;
}

void wr_texto_copiar(const char* src, char* out, size_t cap)
{
  size_t k = 0;
  const uint8_t* p = (const uint8_t*)src;
  while (*p) {
    // O tamanho da sequencia UTF-8 que comeca aqui (0 = byte invalido).
    size_t len = *p < 0x80 ? 1 : (*p >= 0xC2 && *p <= 0xDF) ? 2 : (*p >= 0xE0 && *p <= 0xEF) ? 3
               : (*p >= 0xF0 && *p <= 0xF4) ? 4 : 0;
    for (size_t i = 1; i < len; ++i) {
      if ((p[i] & 0xC0) != 0x80) { len = 0; break; }   // o NUL no meio tambem reprova aqui
    }
    if (len == 0) { ++p; continue; }                    // lixo: sai
    if (len == 1) {
      const char c = (*p < 0x20 || *p == 0x7F) ? ' ' : (char)*p;   // \r, \n e controles viram espaco
      if (c == ' ' && k == 0) { ++p; continue; }                    // espaco do comeco
      if (k + 1 >= cap) { break; }
      out[k++] = c;
      ++p;
    } else {
      if (k + len >= cap) { break; }                    // nao parte o caractere ao meio
      memcpy(out + k, p, len);
      k += len;
      p += len;
    }
  }
  while (k && out[k - 1] == ' ') { --k; }
  if (cap) { out[k] = '\0'; }
}

// ---------------------------------------------------------------------------
// O PEDIDO HTTP (compartilhado pela busca e pelo clique)
// ---------------------------------------------------------------------------
typedef enum { PEDIDO_OK, PEDIDO_FALHOU, PEDIDO_GRANDE } pedido_t;

// GET https://{espelho}.api.radio-browser.info{caminho}. Com 'corpo' (cap bytes,
// mais o NUL), le a resposta inteira e devolve o tamanho em *n; sem 'corpo', so
// confere o status 200 e ignora o resto. Tenta os espelhos, comecando por um
// sorteado.
static pedido_t pedir(const char* caminho, char* corpo, size_t cap, size_t* n)
{
  if (n) { *n = 0; }
  const uint32_t inicio = esp_random() % N_ESPELHOS;
  for (uint32_t i = 0; i < N_ESPELHOS; ++i) {
    if (!wr_memoria_ok()) { return PEDIDO_FALHOU; }
    char url[WEBRADIO_URL];
    snprintf(url, sizeof(url), "https://%s.api.radio-browser.info%s", ESPELHOS[(inicio + i) % N_ESPELHOS], caminho);

    esp_http_client_config_t c = { };
    c.url = url;
    c.method = HTTP_METHOD_GET;
    c.timeout_ms = TIMEOUT_MS;
    c.crt_bundle_attach = esp_crt_bundle_attach;   // o certificado e SEMPRE conferido
    c.user_agent = "M5tabOS/1.0";
    c.buffer_size = 2048;
    c.buffer_size_tx = 1024;
    c.keep_alive_enable = false;
    esp_http_client_handle_t h = esp_http_client_init(&c);
    if (!h) { return PEDIDO_FALHOU; }

    pedido_t r = PEDIDO_FALHOU;
    if (esp_http_client_open(h, 0) == ESP_OK && esp_http_client_fetch_headers(h) >= 0
        && esp_http_client_get_status_code(h) == 200) {
      if (!corpo) {
        r = PEDIDO_OK;
      } else {
        size_t total = 0;
        for (;;) {
          if (total >= cap) { r = PEDIDO_GRANDE; break; }
          const int k = esp_http_client_read(h, corpo + total, (int)(cap - total));
          if (k > 0) { total += (size_t)k; continue; }
          if (k == 0 && esp_http_client_is_complete_data_received(h)) { r = PEDIDO_OK; }
          break;   // fim da resposta, ou erro: tenta o proximo espelho
        }
        if (r == PEDIDO_OK) { corpo[total] = '\0'; *n = total; }
      }
    } else {
      ESP_LOGW(TAG, "catalogo: %s falhou", ESPELHOS[(inicio + i) % N_ESPELHOS]);
    }
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    if (r != PEDIDO_FALHOU) { return r; }
  }
  return PEDIDO_FALHOU;
}

// ---------------------------------------------------------------------------
// OS RESULTADOS (sob a trava propria: so copias curtas)
// ---------------------------------------------------------------------------
static Trava                    s_trava;
static tab5_webradio_estacao_t  s_res[WEBRADIO_RESULTADOS_MAX];
static int                      s_n = 0;
static tab5_webradio_cat_fase_t s_fase = WEBRADIO_CAT_VAZIO;
static char                     s_erro[64];
static std::atomic<uint32_t>    s_versao{0};

// A busca pedida e a estacao que a tarefa monta (so ela mexe em s_tmp).
static tab5_webradio_busca_t    s_tipo;
static char                     s_termo[TERMO_MAX + 1];
static tab5_webradio_estacao_t  s_tmp;

int tab5_webradio_resultados(tab5_webradio_estacao_t* dest, int max, tab5_webradio_cat_fase_t* fase,
                             char* erro, size_t erro_tam)
{
  Trava::Guarda g(s_trava);
  if (fase) { *fase = s_fase; }
  if (erro && erro_tam) { snprintf(erro, erro_tam, "%s", s_fase == WEBRADIO_CAT_ERRO ? s_erro : ""); }
  const int n = s_n < max ? s_n : max;
  if (dest) { for (int i = 0; i < n; ++i) { dest[i] = s_res[i]; } }
  return dest ? n : 0;
}

uint32_t tab5_webradio_catalogo_versao(void) { return s_versao.load(); }

// Termina a busca: fase final (e o motivo, se foi erro) e a versao nova.
static void terminar(tab5_webradio_cat_fase_t fase, const char* erro)
{
  Trava::Guarda g(s_trava);
  s_fase = fase;
  snprintf(s_erro, sizeof(s_erro), "%s", erro);
  ++s_versao;
}

// ---------------------------------------------------------------------------
// LER O JSON
// ---------------------------------------------------------------------------
static const char* texto_de(const cJSON* o, const char* chave)
{
  const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, chave);
  return cJSON_IsString(v) && v->valuestring ? v->valuestring : "";
}

static int numero_de(const cJSON* o, const char* chave)
{
  const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, chave);
  if (cJSON_IsBool(v)) { return cJSON_IsTrue(v) ? 1 : 0; }
  return cJSON_IsNumber(v) ? v->valueint : 0;
}

// O codec do catalogo, em "MP3", "AAC" ou "AAC+". nullptr = nao tocamos.
static const char* codec_aceito(const char* codec)
{
  if (!strcasecmp(codec, "MP3"))  { return "MP3"; }
  if (!strcasecmp(codec, "AAC"))  { return "AAC"; }
  if (!strcasecmp(codec, "AAC+")) { return "AAC+"; }
  return nullptr;
}

// Monta s_tmp com uma estacao do JSON. false = pula (HLS, codec que nao
// tocamos, URL ou uuid ruim).
static bool ler_estacao(const cJSON* o)
{
  if (!cJSON_IsObject(o) || numero_de(o, "hls") == 1) { return false; }
  const char* codec = codec_aceito(texto_de(o, "codec"));
  const char* uuid = texto_de(o, "stationuuid");
  const char* url = texto_de(o, "url_resolved");
  if (!codec || !wr_uuid_valido(uuid)) { return false; }
  if (strncasecmp(url, "http://", 7) && strncasecmp(url, "https://", 8)) { return false; }
  if (!wr_url_valida(url)) { return false; }

  s_tmp = { };
  snprintf(s_tmp.uuid, sizeof(s_tmp.uuid), "%s", uuid);
  snprintf(s_tmp.url, sizeof(s_tmp.url), "%s", url);
  snprintf(s_tmp.codec, sizeof(s_tmp.codec), "%s", codec);
  wr_texto_copiar(texto_de(o, "name"), s_tmp.nome, sizeof(s_tmp.nome));
  wr_texto_copiar(texto_de(o, "tags"), s_tmp.tags, sizeof(s_tmp.tags));
  const int kbps = numero_de(o, "bitrate");
  s_tmp.kbps = kbps > 0 && kbps < 65536 ? (uint16_t)kbps : 0;
  const char* pais = texto_de(o, "countrycode");
  if (isalpha((unsigned char)pais[0]) && isalpha((unsigned char)pais[1]) && !pais[2]) {
    s_tmp.pais[0] = (char)toupper((unsigned char)pais[0]);
    s_tmp.pais[1] = (char)toupper((unsigned char)pais[1]);
  }
  return true;
}

// Le o JSON e guarda as estacoes aceitas. false = o JSON nao e uma lista.
static bool guardar_resultados(const char* json, size_t n)
{
  cJSON* lista = cJSON_ParseWithLength(json, n);
  if (!cJSON_IsArray(lista)) { cJSON_Delete(lista); return false; }
  const cJSON* o = nullptr;
  cJSON_ArrayForEach(o, lista) {
    if (!ler_estacao(o)) { continue; }
    Trava::Guarda g(s_trava);
    if (s_n >= WEBRADIO_RESULTADOS_MAX) { break; }
    s_res[s_n++] = s_tmp;
  }
  cJSON_Delete(lista);
  return true;
}

// ---------------------------------------------------------------------------
// A BUSCA
// ---------------------------------------------------------------------------
// Acrescenta o termo ao caminho, em percent-encoding (so [A-Za-z0-9-_.~] passam).
static void codificar(const char* termo, char* out, size_t cap, size_t* k)
{
  for (const uint8_t* p = (const uint8_t*)termo; *p; ++p) {
    if (isalnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == '~') {
      if (*k + 1 < cap) { out[(*k)++] = (char)*p; }
    } else if (*k + 3 < cap) {
      *k += (size_t)snprintf(out + *k, cap - *k, "%%%02X", *p);
    }
  }
  out[*k] = '\0';
}

static void montar_caminho(char* out, size_t cap)
{
  size_t k = (size_t)snprintf(out, cap, "/json/stations/search?hidebroken=true&limit=%d&order=clickcount&reverse=true",
                              WEBRADIO_RESULTADOS_MAX);
  static const char* const FILTRO[] = { "&name=", "&tag=", "&countrycode=", "&countrycode=" };
  k += (size_t)snprintf(out + k, cap - k, "%s", FILTRO[s_tipo]);
  codificar(s_tipo == WEBRADIO_BUSCA_TOP ? "BR" : s_termo, out, cap, &k);
}

static void tarefa_busca(void*)
{
  sistema_recurso_usar(RECURSO_REDE, CAT_NOME);   // o Wi-Fi nao cochila durante a busca
  char* corpo = (char*)heap_caps_malloc(CORPO_MAX + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!corpo) {
    terminar(WEBRADIO_CAT_ERRO, tr("sem memória"));
  } else if (tab5_wifi_estado() != TAB5_WIFI_CONECTADO) {
    terminar(WEBRADIO_CAT_ERRO, tr("sem Wi-Fi"));
  } else {
    char caminho[320];
    montar_caminho(caminho, sizeof(caminho));
    size_t n = 0;
    const pedido_t r = pedir(caminho, corpo, CORPO_MAX, &n);
    if (r == PEDIDO_GRANDE)      { terminar(WEBRADIO_CAT_ERRO, tr("resposta grande demais")); }
    else if (r == PEDIDO_FALHOU) { terminar(WEBRADIO_CAT_ERRO, tr("sem resposta do catálogo")); }
    else if (!guardar_resultados(corpo, n)) { terminar(WEBRADIO_CAT_ERRO, tr("resposta inválida do catálogo")); }
    else { terminar(WEBRADIO_CAT_PRONTO, ""); }
  }
  heap_caps_free(corpo);
  sistema_recurso_soltar(RECURSO_REDE, CAT_NOME);
  vTaskDeleteWithCaps(nullptr);   // a pilha e em caps: o IDF libera por uma tarefa auxiliar
}

bool tab5_webradio_buscar(tab5_webradio_busca_t tipo, const char* termo)
{
  if ((unsigned)tipo > WEBRADIO_BUSCA_TOP) { return false; }
  // Valida o termo: 1 a 40 bytes (nome, genero) ou 2 letras (pais).
  char limpo[TERMO_MAX + 1] = "";
  if (tipo != WEBRADIO_BUSCA_TOP) {
    const size_t t = termo ? strnlen(termo, TERMO_MAX + 1) : 0;
    if (t == 0 || t > TERMO_MAX) { return false; }
    memcpy(limpo, termo, t);
    if (tipo == WEBRADIO_BUSCA_PAIS) {
      if (t != 2 || !isalpha((unsigned char)limpo[0]) || !isalpha((unsigned char)limpo[1])) { return false; }
      limpo[0] = (char)toupper((unsigned char)limpo[0]);
      limpo[1] = (char)toupper((unsigned char)limpo[1]);
    }
  }
  {
    Trava::Guarda g(s_trava);
    if (s_fase == WEBRADIO_CAT_BUSCANDO) { return false; }
    s_fase = WEBRADIO_CAT_BUSCANDO;
    s_n = 0;
    s_erro[0] = '\0';
    s_tipo = tipo;
    snprintf(s_termo, sizeof(s_termo), "%s", limpo);
  }
  TaskHandle_t t = nullptr;
  if (xTaskCreatePinnedToCoreWithCaps(tarefa_busca, "radio_busca", BUSCA_PILHA, nullptr, TAREFA_PRIORIDADE, &t,
                                      tskNO_AFFINITY, MALLOC_CAP_SPIRAM) != pdPASS) {
    ESP_LOGW(TAG, "a tarefa de busca nao subiu");
    Trava::Guarda g(s_trava);
    s_fase = WEBRADIO_CAT_VAZIO;
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// O CLIQUE (conta a estacao tocada; o resultado nao interessa)
// ---------------------------------------------------------------------------
static std::atomic<bool> s_clique_ativo{false};
static char              s_clique_uuid[WEBRADIO_UUID];

static void tarefa_clique(void*)
{
  char caminho[64];
  snprintf(caminho, sizeof(caminho), "/json/url/%s", s_clique_uuid);
  if (tab5_wifi_estado() == TAB5_WIFI_CONECTADO) { pedir(caminho, nullptr, 0, nullptr); }
  s_clique_ativo.store(false);
  vTaskDeleteWithCaps(nullptr);
}

void wr_catalogo_clique(const char* uuid)
{
  if (!wr_uuid_valido(uuid)) { return; }
  if (s_clique_ativo.exchange(true)) { return; }   // ja ha um em andamento: este se perde
  snprintf(s_clique_uuid, sizeof(s_clique_uuid), "%s", uuid);
  TaskHandle_t t = nullptr;
  if (xTaskCreatePinnedToCoreWithCaps(tarefa_clique, "radio_clique", CLIQUE_PILHA, nullptr, TAREFA_PRIORIDADE, &t,
                                      tskNO_AFFINITY, MALLOC_CAP_SPIRAM) != pdPASS) {
    s_clique_ativo.store(false);
  }
}
