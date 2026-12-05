#include "tab5_usb_phy.hpp"
#include "tab5_power.hpp"   // tab5_power_sono_leve_ligado, tab5_power_em_repouso

#include <atomic>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/usb_serial_jtag.h"
#include "esp_private/periph_ctrl.h"
#include "hal/usb_wrap_ll.h"
#include "hal/usb_serial_jtag_ll.h"
#include "soc/lp_system_struct.h"
#include "soc/usb_serial_jtag_struct.h"
#include "soc/usb_wrap_struct.h"

// A mensagem de log continua saindo com a tag do pendrive (era la que morava).
static const char* TAG = "pendrive";

// O PHY 0 esta com o OTG? Ligado no INICIO de para_o_otg e desligado no FIM de
// para_o_console - cobre tambem a janela da subida do USB, antes de o pendrive
// marcar a sessao como ligada.
static std::atomic<bool> s_phy_no_otg{false};

// ---------------------------------------------------------------------------
// O PHY: do console para o OTG, e de volta
// ---------------------------------------------------------------------------
// LP_SYS.usb_ctrl.sw_usb_phy_sel (hal/usb_wrap_ll.h):
//   falso - JTAG no PHY 0 (o USB-C), OTG no PHY 1 (o padrao do chip)
//   verdadeiro - OTG no PHY 0, JTAG no PHY 1
// O JTAG NAO e desligado nem reiniciado: o driver do console continua
// instalado, com as interrupcoes como estavam, e so deixa de ver o
// computador (para ele e um cabo puxado - o log que nao sai e descartado,
// como com o aparelho na bateria). Por isso o console volta sozinho.
static std::atomic<uint32_t> s_n_pad_religado = 0;

void tab5_usb_phy_para_o_otg(void)
{
  s_phy_no_otg = true;
  s_n_pad_religado = 0;
  usb_serial_jtag_ll_phy_enable_pad(false);   // solta os resistores do JTAG no PHY 0
  usb_wrap_ll_phy_select(&USB_WRAP, 0);       // OTG -> PHY 0 (USB-C), JTAG -> PHY 1
}

bool tab5_usb_phy_no_otg(void) { return s_phy_no_otg; }

// O estado dos registradores que decidem se o computador ve o console - no
// LOG DO CARTAO, porque e justamente quando o console nao volta que o cabo
// nao mostra nada.
void tab5_usb_phy_registro(const char* quando)
{
  ESP_LOGI(TAG, "usb %s: seletor sw=%u phy=%u | jtag conf0=%08lx (pad %u, override %u, pullup %u) "
                "int_ena=%08lx, computador ve: %s",
           quando, (unsigned)LP_SYS.usb_ctrl.sw_hw_usb_phy_sel, (unsigned)LP_SYS.usb_ctrl.sw_usb_phy_sel,
           (unsigned long)USB_SERIAL_JTAG.conf0.val, (unsigned)USB_SERIAL_JTAG.conf0.usb_pad_enable,
           (unsigned)USB_SERIAL_JTAG.conf0.pad_pull_override, (unsigned)USB_SERIAL_JTAG.conf0.dp_pullup,
           (unsigned long)USB_SERIAL_JTAG.int_ena.val, usb_serial_jtag_is_connected() ? "sim" : "nao");
}

// O pad do OTG ja tem que estar desligado (antes do usb_del_phy, que corta
// o clock do USB_WRAP - registrador de periferico sem clock nao se escreve).
//
// DE VOLTA AO ESTADO DO BOOT, nao so "o JTAG no PHY 0". Depois do pendrive o
// Mac nao via mais a serial - nem tirando e pondo o cabo; so reiniciando.
// Duas coisas ficavam diferentes do boot:
//   - o seletor continuava em modo SOFTWARE (sw_hw_usb_phy_sel = 1); no boot
//     ele esta no mapeamento de fabrica;
//   - o controlador do console passou a sessao inteira ligado no outro PHY
//     (os pinos do alto-falante), sem computador, e nunca era reiniciado.
// Agora ele e reiniciado (cabo novo para ele), com as interrupcoes que o
// driver do console armou devolvidas - o driver continua o mesmo.
void tab5_usb_phy_otg_pad_desligar(void)
{
  usb_wrap_ll_phy_enable_pad(&USB_WRAP, false);
}

void tab5_usb_phy_para_o_console(void)
{
  tab5_usb_phy_registro("antes de voltar");
  usb_serial_jtag_ll_phy_select(0);           // JTAG -> PHY 0 de novo
  LP_SYS.usb_ctrl.sw_hw_usb_phy_sel = 0;      // e o seletor no mapeamento de fabrica, como no boot
  const uint32_t ints = USB_SERIAL_JTAG.int_ena.val;
  PERIPH_RCC_ATOMIC() { usb_serial_jtag_ll_reset_register(); }
  usb_serial_jtag_ll_phy_set_defaults();      // PHY interno, pad ligado
  USB_SERIAL_JTAG.conf0.pad_pull_override = 0;   // o pull-up do D+ e do controlador
  usb_serial_jtag_ll_phy_enable_pad(true);
  USB_SERIAL_JTAG.int_ena.val = ints;
  tab5_usb_phy_registro("console de volta");
  s_phy_no_otg = false;
}

// SENTINELA DO PAD. O ESP-IDF supoe que o PHY dos GPIO 26/27 e sempre do OTG
// (hal/esp32p4/.../gpio_ll.h): configurar qualquer um desses pinos - o I2S do
// alto-falante usa os dois - escreve usb_pad_enable = 0 e tira o pull-up do
// D+ no registrador DO OTG, que agora esta no USB-C. Para o computador, o cabo
// saiu (sem reset nenhum), e o Tab5 seguia esperando o proximo comando. O
// alto-falante e calado antes de o USB subir (sistema_som_ceder_pinos); isto
// pega qualquer outro que ainda mexer nesses pinos: religa e conta.
bool tab5_usb_phy_pad_conferir(void)
{
  usb_wrap_otg_conf_reg_t c;
  c.val = USB_WRAP.otg_conf.val;
  if (c.usb_pad_enable && !c.pad_pull_override) { return false; }
  c.usb_pad_enable = 1;
  c.pad_pull_override = 0;   // o pull-up volta a ser do controlador
  USB_WRAP.otg_conf.val = c.val;
  ++s_n_pad_religado;
  return true;
}

uint32_t tab5_usb_phy_pad_religados(void) { return s_n_pad_religado; }

void tab5_usb_console_reanunciar(void)
{
  // Com o PHY 0 no OTG, mexer no pull-up do JTAG seria mexer no cabo errado.
  if (s_phy_no_otg || usb_serial_jtag_is_connected()) { return; }
  const usb_serial_jtag_pull_override_vals_t solto = { .dp_pu = false, .dm_pu = false, .dp_pd = false, .dm_pd = false };
  usb_serial_jtag_ll_phy_enable_pull_override(&solto);   // D+ sem pull-up: "cabo fora"
  vTaskDelay(pdMS_TO_TICKS(150));
  usb_serial_jtag_ll_phy_disable_pull_override();        // o controlador religa: "cabo de volta"
  ESP_LOGI(TAG, "console reanunciado ao computador (o cabo chegou com o chip dormindo)");
}

void tab5_usb_console_cabo(bool cabo)
{
  // O cabo CHEGOU enquanto o chip dormia: o Mac pode ter desistido da porta.
  // Um segundo acordado (SOF chegando, se for computador) e o console se
  // reanuncia se ninguem o enxergou.
  static bool    s_cabo_antes = true;      // boot com cabo: ja enumerou acordado
  static bool    s_dormia = false;
  static int64_t s_cabo_us = 0;
  if (cabo && !s_cabo_antes) { s_cabo_us = esp_timer_get_time(); s_dormia = tab5_power_sono_leve_ligado() || tab5_power_em_repouso(); }
  if (cabo && s_dormia && s_cabo_us && esp_timer_get_time() - s_cabo_us > 1000000) {
    s_cabo_us = 0; s_dormia = false;
    tab5_usb_console_reanunciar();
  }
  s_cabo_antes = cabo;
}
