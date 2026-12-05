#include "tab5_c6_ota.hpp"
#include "tab5_wifi.hpp"
#include "tab5_sd.hpp"
#include "esp_hosted.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstdio>
#include <cstring>

// O MAIOR PEDACO QUE A BIBLIOTECA ACEITA, e nao um numero nosso: o pedaco e o
// quadro do SDIO (1536) MENOS os cabecalhos do esp_hosted. Com 1536 fixo, o
// eh_host_cp_ota_write recusava o 1o pedaco na hora ("write falhou em 0").
#define PEDACO EH_HOST_CP_OTA_CHUNK_MAX

bool tab5_c6_ota_enlace(void) { return tab5_wifi_c6_enlace(); }

tab5_c6_ota_res_t tab5_c6_ota_gravar(tab5_c6_ota_progresso_t progresso, void* ctx,
                                     tab5_c6_ota_info_t* info)
{
  tab5_c6_ota_info_t local;
  if (!info) { info = &local; }
  memset(info, 0, sizeof(*info));

  if (!tab5_wifi_c6_enlace()) { return TAB5_C6_OTA_SEM_ENLACE; }

  // RPC vivo? Sem ele, cada pedido da OTA esperaria o tempo esgotado.
  eh_host_coprocessor_fwver_t v = { };
  if (eh_host_sys_get_cp_fw_version(&v) != ESP_OK) { return TAB5_C6_OTA_SEM_RPC; }

  if (!tab5_sd_montar()) { return TAB5_C6_OTA_SEM_CARTAO; }
  FILE* f = tab5_sd_abrir(TAB5_C6_OTA_APP, TAB5_C6_OTA_ARQUIVO, "rb");
  if (!f) { tab5_sd_desmontar(); return TAB5_C6_OTA_SEM_ARQUIVO; }
  const long total = tab5_sd_tamanho(f);
  uint8_t* img = (total > 0 && total <= TAB5_C6_OTA_MAX)
                   ? (uint8_t*)heap_caps_malloc((size_t)total, MALLOC_CAP_SPIRAM) : nullptr;
  const size_t lidos = img ? fread(img, 1, (size_t)total, f) : 0;
  fclose(f);
  tab5_sd_desmontar();
  info->total = total;
  info->lidos = (long)lidos;
  if (!img || lidos != (size_t)total) {
    heap_caps_free(img);
    return TAB5_C6_OTA_TAMANHO;
  }

  // CONFERENCIA ANTES DE TOCAR NO C6. Cabecalho do IDF: 0xE9 no byte 0,
  // chip_id no 12 (0x000D = ESP32-C6). Logo depois do cabecalho (24 B) e do
  // 1o segmento (8 B) vem o esp_app_desc_t: magic 0xABCD5432, versao no +16,
  // nome do projeto no +48.
  const uint32_t magic_desc = (uint32_t)img[32] | ((uint32_t)img[33] << 8) |
                              ((uint32_t)img[34] << 16) | ((uint32_t)img[35] << 24);
  if (total > 112) { memcpy(info->versao, img + 48, 32); memcpy(info->projeto, img + 80, 32); }
  info->chip  = (unsigned)img[12] | ((unsigned)img[13] << 8);
  info->magic = img[0];
  if (total <= 112 || img[0] != 0xE9 || info->chip != 0x000D || magic_desc != 0xABCD5432u
      || strcmp(info->projeto, "tab5_c6") != 0) {
    heap_caps_free(img);
    return TAB5_C6_OTA_NAO_E_C6;
  }
  if (progresso) { progresso(0, total, ctx); }

  esp_err_t r = eh_host_cp_ota_begin();
  if (r != ESP_OK) {
    info->erro = r;
    heap_caps_free(img);
    return TAB5_C6_OTA_BEGIN;
  }
  int pedacos = 0;
  for (long feito = 0; feito < total; ) {
    const uint32_t n = (uint32_t)((total - feito) > PEDACO ? PEDACO : (total - feito));
    r = eh_host_cp_ota_write(img + feito, n);
    if (r != ESP_OK) {
      info->erro = r;
      info->parou = feito;
      heap_caps_free(img);
      return TAB5_C6_OTA_WRITE;
    }
    feito += n;
    if (progresso) { progresso(feito, total, ctx); }
    // Cede a CPU a cada 8 pedacos: a IDLE (e o watchdog) precisam rodar.
    if ((++pedacos & 7) == 0) { vTaskDelay(1); }
  }
  heap_caps_free(img);

  r = eh_host_cp_ota_end();
  if (r != ESP_OK) { info->erro = r; return TAB5_C6_OTA_END; }
  r = eh_host_cp_ota_activate();
  if (r != ESP_OK) { info->erro = r; return TAB5_C6_OTA_ACTIVATE; }
  return TAB5_C6_OTA_OK;
}

void tab5_c6_ota_reiniciar(void)
{
  vTaskDelay(pdMS_TO_TICKS(4000));
  esp_restart();
}
