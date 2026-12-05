// Caixa-preta do ADR-004 (reinicio por watchdog ao tirar o cabo, 03/12/2026).
// Ver tab5_caixa_preta.hpp. Mesmo esquema de RTC_NOINIT do tab5_heap_psram.cpp.
#include "tab5_caixa_preta.hpp"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"      // esp_reset_reason
#include "esp_app_desc.h"    // esp_app_get_elf_sha256
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* TAG = "caixa";

namespace {

constexpr uint32_t MAGIA = 0x43415850;   // "CAXP"

struct Caixa {
  uint32_t    magia;
  uint32_t    elf;                 // 4 bytes do SHA do app: os ponteiros so valem no mesmo ELF
  const char* etapa_ui;
  uint8_t     modo;
  uint8_t     aviso;
  int8_t      ouvinte;
  uint8_t     dentro_do_sono;
  uint8_t     pedido_tipo;
  uint8_t     pedido_sim;
  char        pedido_tarefa[8];
  const char* usb_passo;
  const char* c6_passo;
  uint8_t     dentro_pm_configure;
  uint32_t    seq;                 // sobe a cada escrita: mostra se a caixa esta viva
};

// Sobrevive ao reset por watchdog (RTC_NOINIT); no ligar vem com lixo (magia confere).
RTC_NOINIT_ATTR Caixa s_cx;

// Os 8 primeiros caracteres (hexa) do SHA do ELF viram um numero de 32 bits.
uint32_t elf_atual()
{
  // esp_app_get_elf_sha256 escreve ate (tamanho - 1) caracteres hexa e o '\0'.
  char txt[9] = "";
  esp_app_get_elf_sha256(txt, sizeof(txt));
  return (uint32_t)strtoul(txt, nullptr, 16);
}

// Texto seguro: ponteiro de literal so e lido se a caixa e deste firmware (conferido antes).
const char* ou_nada(const char* p) { return p ? p : "-"; }

void imprimir(const char* titulo)
{
  ESP_LOGW(TAG, "%s: ui='%s' modo=%u aviso=%u ouvinte=%d sono=%u pm_configure=%u",
           titulo, ou_nada(s_cx.etapa_ui), (unsigned)s_cx.modo, (unsigned)s_cx.aviso,
           (int)s_cx.ouvinte, (unsigned)s_cx.dentro_do_sono, (unsigned)s_cx.dentro_pm_configure);
  ESP_LOGW(TAG, "%s: pedido tipo=%u sim=%u tarefa='%s' usb='%s' c6='%s' seq=%lu",
           titulo, (unsigned)s_cx.pedido_tipo, (unsigned)s_cx.pedido_sim, s_cx.pedido_tarefa,
           ou_nada(s_cx.usb_passo), ou_nada(s_cx.c6_passo), (unsigned long)s_cx.seq);
}

}  // namespace

// Cada escrita e um store de palavra mais o contador; sem log, sem trava.
void tab5_cx_etapa(const char* etapa) { s_cx.etapa_ui = etapa; s_cx.seq++; }
void tab5_cx_modo(uint8_t modo)       { s_cx.modo = modo; s_cx.seq++; }
void tab5_cx_aviso(uint8_t aviso, int8_t ouvinte) { s_cx.aviso = aviso; s_cx.ouvinte = ouvinte; s_cx.seq++; }
void IRAM_ATTR tab5_cx_sono(uint8_t dentro) { s_cx.dentro_do_sono = dentro; s_cx.seq++; }
void tab5_cx_usb(const char* passo)   { s_cx.usb_passo = passo; s_cx.seq++; }
void tab5_cx_c6(const char* passo)    { s_cx.c6_passo = passo; s_cx.seq++; }
void tab5_cx_pm(uint8_t dentro)       { s_cx.dentro_pm_configure = dentro; s_cx.seq++; }

void tab5_cx_pedido(uint8_t tipo, bool sim)
{
  s_cx.pedido_tipo = tipo;
  s_cx.pedido_sim = sim ? 1 : 0;
  // Nome da tarefa que pediu: ate 7 caracteres + fim de texto.
  const char* nome = pcTaskGetName(nullptr);
  char* d = s_cx.pedido_tarefa;
  int k = 0;
  for (; nome && nome[k] && k < 7; ++k) { d[k] = nome[k]; }
  d[k] = '\0';
  s_cx.seq++;
}

void tab5_caixa_preta_imprimir(void) { imprimir("vivo"); }

void tab5_caixa_preta_boot(void)
{
  const uint32_t elf = elf_atual();
  const esp_reset_reason_t r = esp_reset_reason();
  const bool travou = (r == ESP_RST_WDT || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_PANIC);
  if (s_cx.magia == MAGIA && travou) {
    if (s_cx.elf == elf) {
      imprimir("ultimo passo antes do travamento");
    } else {
      ESP_LOGW(TAG, "caixa-preta de outro firmware");
    }
  }
  // Rearma para este boot.
  memset(&s_cx, 0, sizeof(s_cx));
  s_cx.ouvinte = -1;
  s_cx.magia = MAGIA;
  s_cx.elf = elf;
}
