#pragma once
// ---------------------------------------------------------------------------
// BATIDA DO REPOUSO (T1 do docs/ANALISE_2026-11-21.md)
// ---------------------------------------------------------------------------
// Com a tela apagada, varias partes do sistema acordam sozinhas de tempos em
// tempos para "olhar de novo": o cartao, o Wi-Fi e o C6 a cada 5 s, o monitor
// e o Grove a cada 10 s, a interface a cada 5 s... Cada uma contava o proprio
// prazo a partir da sua ultima volta, entao acordavam em instantes diferentes:
// o chip saia do sono leve umas 7 vezes a cada 5 s, quase sempre para uma so.
//
// Aqui o prazo vira "ate a proxima batida": o relogio do boot (esp_timer)
// dividido em fatias do periodo pedido. Quem usa 5 s acorda nos multiplos de
// 5 s; quem usa 1 s ou 10 s tambem cai nesses instantes (1 e 10 sao
// divisores/multiplos de 5). Todo mundo acorda JUNTO, e o chip sai do sono
// uma vez so.
//
// So o "olhar por via das duvidas" muda: notificacao, fila e interrupcao
// continuam acordando na hora, como antes.
//
// So cabecalho (funcoes inline): nao depende de kernel nem de servico.

#include <stdint.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

// A batida padrao do repouso.
#define TAB5_BATIDA_MS 5000u

// FOLGA: acordar um pouquinho antes ou depois da batida (o relogio das
// tarefas e o esp_timer nao batem no mesmo microssegundo) conta como "na
// batida". Sem ela, quem acordasse 1 ms cedo veria "falta 1 ms" e acordaria
// de novo logo em seguida - o contrario do que se quer.
#define TAB5_BATIDA_FOLGA_MS 100u

// Milissegundos ate a proxima batida de 'periodo_ms'. Se a proxima esta a
// menos que a folga, devolve a seguinte (a de agora ja conta como esta).
static inline uint32_t tab5_batida_falta_ms(uint32_t periodo_ms)
{
  if (periodo_ms == 0) { return 0; }
  const uint64_t agora_ms = (uint64_t)esp_timer_get_time() / 1000u;
  uint32_t falta = periodo_ms - (uint32_t)(agora_ms % periodo_ms);
  if (falta < TAB5_BATIDA_FOLGA_MS) { falta += periodo_ms; }
  return falta;
}

// O mesmo, em ticks do FreeRTOS, arredondado PARA CIMA (arredondar para baixo
// acordaria antes da batida).
static inline TickType_t tab5_batida_falta_ticks(uint32_t periodo_ms)
{
  const uint32_t ms = tab5_batida_falta_ms(periodo_ms);
  return (TickType_t)((ms + portTICK_PERIOD_MS - 1) / portTICK_PERIOD_MS);
}
