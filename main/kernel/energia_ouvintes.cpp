// OS OUVINTES DO REPOUSO (ADR-004 fase 2). A ui os chama, sem trava na mao,
// em ordem fixa (tabela abaixo, sem registro em tempo de execucao).
// Regra: nao bloqueiam e NUNCA esperam a ui (sistema_trocar_relogio_painel e
// parecidos travariam tudo). Trabalho longo vira pedido com prazo.
#include "energia.hpp"
#include "tab5_caixa_preta.hpp"   // diagnostico do ADR-004
#include "core_interno.hpp"
#include "internal.hpp"        // s_app, app_vivo, sistema_na_interface
#include "tab5_camera.hpp"     // tab5_camera_pausar / despausar
#include "tab5_usb.hpp"        // tab5_usb_repouso
#include "tab5_c6_sono.hpp"    // tab5_c6_sono_cutucar
#include "tab5_wifi.hpp"       // tab5_wifi_cutucar
#include "tab5_wifi_cochilo.hpp"   // tab5_wifi_cochilo_vigiar
#include "tab5_espnow.hpp"     // tab5_espnow_cutucar
#include "esp_timer.h"
#include "esp_log.h"

static const char* TAG = "energia";

typedef struct {
  const char* nome;
  void (*fn)(energia_aviso_t);
  uint16_t orcamento_ms;   // acima disso, a ui avisa no log
} ouvinte_t;

// USB: os 5V do USB-A caem no repouso (se ninguem usa) e voltam ao acordar.
// Vem ANTES da camera: os 5V voltam antes de tudo. DORMIU so enfileira o corte;
// ACORDOU pega s_corte_trava e escreve no I2C (alguns ms, sem trava na mao aqui).
static void ouvir_usb(energia_aviso_t a)
{
  if (a == ENERGIA_DORMIU)  { tab5_usb_repouso(true); }
  if (a == ENERGIA_ACORDOU) { tab5_usb_repouso(false); }
}

// CAMERA: ninguem ve o preview com a tela apagada; ligada ela seguraria 180 MHz.
// Vale para app em C e Berry sem gancho nenhum; o navegador segue filmando.
static void ouvir_camera(energia_aviso_t a)
{
  if (a == ENERGIA_VAI_DORMIR && app_vivo()) { tab5_camera_pausar(s_app->nome); }
  // Volta antes do ao_retomar: o app ja encontra a camera de pe.
  if (a == ENERGIA_ACORDOU) { tab5_camera_despausar(app_vivo()); }
}

// APP: ver o aviso grande em kernel/app.h junto de ao_repouso/ao_retomar.
static void ouvir_app(energia_aviso_t a)
{
  if (a == ENERGIA_VAI_DORMIR && app_vivo() && s_app->ao_repouso) { s_app->ao_repouso(); }
  if (a == ENERGIA_ACORDOU    && app_vivo() && s_app->ao_retomar) { s_app->ao_retomar(); }
}

// C6_SONO: a tela vai acender, o enlace do C6 sobe ja, em paralelo com o painel.
// Nunca espera o enlace (so o pedido sem espera e o aviso a tarefa c6sono).
static void ouvir_c6_sono(energia_aviso_t a)
{
  if (a == ENERGIA_VAI_ACORDAR) { tab5_c6_sono_cutucar(true); }
  if (a == ENERGIA_DORMIU)      { tab5_c6_sono_cutucar(false); }
}

// WIFI: o modem sleep e reavaliado na hora (so enfileira para a tarefa do Wi-Fi).
static void ouvir_wifi(energia_aviso_t a)
{
  if (a == ENERGIA_DORMIU || a == ENERGIA_ACORDOU) { tab5_wifi_cutucar(); }
}

// COCHILO: antecipa a vigia do Wi-Fi (batida e cochilo), que ja roda na ui a
// cada MEDIDA_MS; aqui so nao espera o proximo tique.
static void ouvir_cochilo(energia_aviso_t a)
{
  if (a == ENERGIA_DORMIU || a == ENERGIA_ACORDOU) { tab5_wifi_cochilo_vigiar(); }
}

// ESPNOW: acorda o laco do ESP-NOW para reavaliar se o receptor fica ligado.
static void ouvir_espnow(energia_aviso_t a)
{
  if (a == ENERGIA_DORMIU || a == ENERGIA_ACORDOU) { tab5_espnow_cutucar(); }
}

static const ouvinte_t OUVINTES[] = {
  { "usb",    ouvir_usb,    10 },    // ACORDOU: s_corte_trava + I2C (ver acima)
  { "camera", ouvir_camera, 300 },   // excecao ao orcamento: ja rodava aqui
  { "app",    ouvir_app,    300 },
  { "c6_sono", ouvir_c6_sono, 2 },
  { "wifi",   ouvir_wifi,   2 },
  { "cochilo", ouvir_cochilo, 5 },
  { "espnow", ouvir_espnow, 2 },
};
#define N_OUVINTES ((int)(sizeof(OUVINTES) / sizeof(OUVINTES[0])))

// Tempos por ouvinte: so a ui escreve.
static uint32_t s_ult_us[N_OUVINTES];
static uint32_t s_max_us[N_OUVINTES];

const char* energia_aviso_nome(energia_aviso_t a)
{
  switch (a) {
    case ENERGIA_VAI_DORMIR: return "VAI_DORMIR";
    case ENERGIA_DORMIU:     return "DORMIU";
    case ENERGIA_VAI_ACORDAR:return "VAI_ACORDAR";
    case ENERGIA_ACORDOU:    return "ACORDOU";
    default:                 return "?";
  }
}

void energia_avisar(energia_aviso_t a)
{
  if (!sistema_na_interface()) {   // erro de quem chamou: aviso so na ui
    ESP_LOGE(TAG, "aviso %s fora da tarefa ui - recusado", energia_aviso_nome(a));
    return;
  }
  for (int i = 0; i < N_OUVINTES; ++i) {
    const int64_t t0 = esp_timer_get_time();
    tab5_cx_aviso((uint8_t)a, (int8_t)i);   // caixa-preta (ADR-004)
    OUVINTES[i].fn(a);
    const uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
    s_ult_us[i] = us;
    if (us > s_max_us[i]) { s_max_us[i] = us; }
    if (us > (uint32_t)OUVINTES[i].orcamento_ms * 1000u) {
      ESP_LOGW(TAG, "ouvinte %s levou %lu ms em %s (orcamento %u)", OUVINTES[i].nome,
               (unsigned long)(us / 1000), energia_aviso_nome(a), (unsigned)OUVINTES[i].orcamento_ms);
    }
  }
  tab5_cx_aviso((uint8_t)a, -1);   // terminou: nenhum ouvinte em execucao
}

int energia_ouvintes_info(const char** nome, uint32_t* ultimo_us, uint32_t* maior_us, int max)
{
  int n = 0;
  for (int i = 0; i < N_OUVINTES && n < max; ++i, ++n) {
    nome[n] = OUVINTES[i].nome;
    ultimo_us[n] = s_ult_us[i];
    maior_us[n] = s_max_us[i];
  }
  return n;
}
