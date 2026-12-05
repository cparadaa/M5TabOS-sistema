// VIGIA DA INTERFACE - ver vigia_ui.hpp.
#include "vigia_ui.hpp"

#include <atomic>
#include <stdio.h>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "tab5_batida.hpp"   // os prazos do repouso acordam juntos (T1)

static const char* TAG = "vigia_ui";

static const uint64_t PERIODO_US = 5ULL * 1000 * 1000;   // de quanto em quanto tempo olha
static const uint32_t LIMITE_MS  = 30 * 1000;            // ui sem fechar volta por isso = presa

static const volatile uint32_t*  s_volta_ms = nullptr;
static volatile const char* const* s_etapa  = nullptr;
static esp_timer_handle_t        s_timer    = nullptr;
static std::atomic<bool>         s_pausado{false};
static std::atomic<uint32_t>     s_retomada_ms{0};     // quando saiu da pausa
static char                      s_msg[96];            // static: o abort le depois

// Roda na tarefa do esp_timer: curta, so le e compara. Sem log, sem I2C.
static void vigia_cb(void*)
{
  // Na batida comum (hal/tab5_batida.hpp): rearma para o proximo instante em
  // que os outros prazos lentos acordam, em vez de 5 s contados daqui.
  esp_timer_restart(s_timer, (uint64_t)tab5_batida_falta_ms(PERIODO_US / 1000) * 1000u);
  if (s_pausado.load()) { return; }
  const uint32_t volta = *s_volta_ms;
  if (volta == 0) { return; }                            // a ui ainda nao fechou a primeira volta
  const uint32_t agora = (uint32_t)(esp_timer_get_time() / 1000);
  uint32_t ref = volta;
  const uint32_t ret = s_retomada_ms.load();
  if (ret != 0 && (int32_t)(ret - ref) > 0) { ref = ret; }   // pausa recente: conta dela em diante
  if (agora - ref <= LIMITE_MS) { return; }
  const char* etapa = (const char*)*s_etapa;
  snprintf(s_msg, sizeof(s_msg), "vigia: interface parada ha 30 s na etapa %s", etapa ? etapa : "?");
  esp_system_abort(s_msg);
}

void vigia_ui_iniciar(const volatile uint32_t* volta_ms, volatile const char* const* etapa)
{
  if (s_timer) { return; }
  s_volta_ms = volta_ms;
  s_etapa    = etapa;
  const esp_timer_create_args_t args = { .callback = vigia_cb, .arg = nullptr,
                                         .dispatch_method = ESP_TIMER_TASK, .name = "vigia_ui",
                                         .skip_unhandled_events = true };
  if (esp_timer_create(&args, &s_timer) != ESP_OK ||
      esp_timer_start_periodic(s_timer, PERIODO_US) != ESP_OK) {
    ESP_LOGW(TAG, "nao consegui ligar o vigia da interface");
    s_timer = nullptr;
  }
}

void vigia_ui_pausar(bool pausar)
{
  if (!pausar) { s_retomada_ms = (uint32_t)(esp_timer_get_time() / 1000); }
  s_pausado = pausar;
}
