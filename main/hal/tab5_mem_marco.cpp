#include "tab5_mem_marco.hpp"
#include "tab5_tempo.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include <stdio.h>
#include <string.h>

// ---- extrato da RAM interna (ver tab5_mem_marco.hpp) ----
// Sem trava: o indice e reservado com um incremento atomico, entao dois
// marcos simultaneos caem em vagas diferentes. Cheio, os marcos novos sao
// descartados - o que interessa e o boot e a primeira subida de cada radio.
static mem_marco_t s_marcos[MEM_MARCOS_N];
static uint32_t    s_marcos_n = 0;
static uint32_t    s_marco_livre_ant = 0;

void tab5_mem_marco(const char* etapa)
{
  multi_heap_info_t hi;
  heap_caps_get_info(&hi, MALLOC_CAP_INTERNAL);
  const uint32_t livre = (uint32_t)hi.total_free_bytes;
  const uint32_t ant   = __atomic_exchange_n(&s_marco_livre_ant, livre, __ATOMIC_RELAXED);
  const int32_t  delta = ant ? (int32_t)livre - (int32_t)ant : 0;

  ESP_LOGI("mem", "%-26s RAM livre %6lu B (%+7ld)  maior bloco %6lu B  minimo %6lu B",
           etapa, (unsigned long)livre, (long)delta, (unsigned long)hi.largest_free_block,
           (unsigned long)hi.minimum_free_bytes);

  const uint32_t i = __atomic_fetch_add(&s_marcos_n, 1, __ATOMIC_RELAXED);
  if (i >= MEM_MARCOS_N) { return; }
  mem_marco_t& m = s_marcos[i];
  m.ms          = tab5_agora_ms();
  m.livre       = livre;
  m.maior_bloco = (uint32_t)hi.largest_free_block;
  m.minimo      = (uint32_t)hi.minimum_free_bytes;
  m.delta       = delta;
  snprintf(m.etapa, sizeof(m.etapa), "%s", etapa);
}

int tab5_mem_extrato(mem_marco_t* out, int max)
{
  uint32_t n = __atomic_load_n(&s_marcos_n, __ATOMIC_RELAXED);
  if (n > MEM_MARCOS_N) { n = MEM_MARCOS_N; }
  if ((int)n > max)     { n = (uint32_t)max; }
  memcpy(out, s_marcos, n * sizeof(mem_marco_t));
  return (int)n;
}
