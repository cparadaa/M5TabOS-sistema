#include "tab5_radio_c6.hpp"
#include "tab5_wifi.hpp"
#include "eh_host_feat_peer_data.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <atomic>
#include <cstring>

// Escritos na tarefa de eventos do esp_hosted e lidos por quem pergunta:
// volateis, sem trava.
static std::atomic<uint32_t> s_rx_154 = 0, s_rx_ftm = 0;
static volatile int          s_rssi = 0, s_canal = 0, s_len = 0;
static c6_ftm_rep_t          s_ftm_rep;
static bool                  s_registrado = false;

static void ao_peer_data(uint32_t msg_id, const uint8_t* d, size_t n, void*)
{
  if (msg_id == C6_MSG_154 && n >= sizeof(c6_154_cab_t)) {
    c6_154_cab_t c; memcpy(&c, d, sizeof(c));
    s_rssi = c.rssi; s_canal = c.canal; s_len = c.len;
    ++s_rx_154;
  } else if (msg_id == C6_MSG_FTM && n >= sizeof(c6_ftm_rep_t)) {
    memcpy(&s_ftm_rep, d, sizeof(s_ftm_rep));
    ++s_rx_ftm;
  }
}

bool tab5_radio_c6_preparar(void)
{
  if (!tab5_wifi_c6_nosso() || !tab5_wifi_c6_enlace()) { return false; }
  if (!s_registrado) {
    eh_host_peer_data_register(C6_MSG_FTM, ao_peer_data, nullptr);
    eh_host_peer_data_register(C6_MSG_154, ao_peer_data, nullptr);
    s_registrado = true;
  }
  return true;
}

void tab5_radio_c6_mandar(uint8_t sub, const void* cfg, size_t n)
{
  uint8_t b[1 + 16];
  if (n > sizeof(b) - 1) { n = sizeof(b) - 1; }
  b[0] = sub;
  memcpy(b + 1, cfg, n);
  eh_host_peer_data_send(C6_MSG_HOST_RADIO, b, 1 + n);
}

void tab5_radio_c6_estado(tab5_radio_c6_estado_t* out)
{
  out->rx_154 = s_rx_154;
  out->rx_ftm = s_rx_ftm;
  out->rssi = s_rssi; out->canal = s_canal; out->len = s_len;
  out->ftm = s_ftm_rep;
}

bool tab5_radio_c6_espnow_janela(uint16_t intervalo_ms, uint16_t janela_ms)
{
  const uint8_t m[5] = { C6_AJ_ESPNOW_JANELA, (uint8_t)intervalo_ms, (uint8_t)(intervalo_ms >> 8),
                         (uint8_t)janela_ms, (uint8_t)(janela_ms >> 8) };
  return eh_host_peer_data_send(C6_MSG_HOST_AJUSTE, m, sizeof(m)) == ESP_OK;
}

// A resposta das travas chega na tarefa de eventos do esp_hosted: o semaforo
// acorda quem espera, e o texto e copiado antes de dar o semaforo.
static SemaphoreHandle_t s_pm_sem = nullptr;
static char              s_pm_txt[2400];

static void ao_pm(uint32_t, const uint8_t* d, size_t n, void*)
{
  if (n >= sizeof(s_pm_txt)) { n = sizeof(s_pm_txt) - 1; }
  memcpy(s_pm_txt, d, n);
  s_pm_txt[n] = 0;
  if (s_pm_sem) { xSemaphoreGive(s_pm_sem); }
}

const char* tab5_radio_c6_travas(uint32_t espera_ms)
{
  // Registra uma vez so (o peer_data guarda um ouvinte por msg_id).
  if (!s_pm_sem) { s_pm_sem = xSemaphoreCreateBinary(); eh_host_peer_data_register(C6_MSG_PM, ao_pm, nullptr); }
  xSemaphoreTake(s_pm_sem, 0);   // esvazia resposta velha
  const uint8_t k = C6_AJ_PM;
  eh_host_peer_data_send(C6_MSG_HOST_AJUSTE, &k, 1);
  return xSemaphoreTake(s_pm_sem, pdMS_TO_TICKS(espera_ms)) == pdTRUE ? s_pm_txt : nullptr;
}
