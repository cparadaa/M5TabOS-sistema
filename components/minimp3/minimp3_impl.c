// A IMPLEMENTACAO do minimp3 (um header so - ver minimp3.h), compilada uma vez,
// aqui. O scratch de cada quadro vem de minimp3_scratch (minimp3_externo.h):
// na pilha ele nao caberia em nenhuma vaga do pool de tarefas (a maior e de
// 6 KB).
#include <stddef.h>
#include "minimp3_externo.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"

void* minimp3_scratch = NULL;
static int s_scratch_usuarios = 0;                              // quantos pegaram e ainda nao soltaram
static portMUX_TYPE s_scratch_mux = portMUX_INITIALIZER_UNLOCKED; // protege o contador e o ponteiro

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_NO_SIMD                 // RISC-V: sem SSE/NEON
#define MINIMP3_SCRATCH_EXTERNO minimp3_scratch
#include "minimp3.h"

size_t minimp3_scratch_bytes(void) { return sizeof(mp3dec_scratch_t); }

// Alocar e liberar ficam FORA da trava (heap_caps nao deve rodar em secao
// critica): so o contador e o ponteiro mudam sob ela.
bool minimp3_scratch_pegar(void)
{
  bool precisa = false;
  portENTER_CRITICAL(&s_scratch_mux);
  if (s_scratch_usuarios == 0) { precisa = true; }
  else { ++s_scratch_usuarios; }
  portEXIT_CRITICAL(&s_scratch_mux);
  if (!precisa) { return true; }

  // Primeiro usuario: o scratch vem da PSRAM (na pilha nao caberia).
  void* novo = heap_caps_malloc(minimp3_scratch_bytes(), MALLOC_CAP_SPIRAM);
  if (!novo) { return false; }
  portENTER_CRITICAL(&s_scratch_mux);
  if (s_scratch_usuarios == 0) { minimp3_scratch = novo; novo = NULL; }
  ++s_scratch_usuarios;
  portEXIT_CRITICAL(&s_scratch_mux);
  heap_caps_free(novo);   // outro pegou no meio: usa o dele e devolve este
  return true;
}

void minimp3_scratch_soltar(void)
{
  void* livre = NULL;
  portENTER_CRITICAL(&s_scratch_mux);
  if (s_scratch_usuarios > 0 && --s_scratch_usuarios == 0) { livre = minimp3_scratch; minimp3_scratch = NULL; }
  portEXIT_CRITICAL(&s_scratch_mux);
  heap_caps_free(livre);
}
