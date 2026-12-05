// ---------------------------------------------------------------------------
// GUARDA: TAREFA APAGADA DUAS VEZES (desvios do link, main/CMakeLists.txt)
// ---------------------------------------------------------------------------
// Diagnostico permanente e barato. Em 24/11/2026 o aparelho caiu ao acordar
// com PC 0 na tarefa eh_rpc_tx do esp_hosted. A causa provavel: a tarefa de
// leitura do SDIO era apagada duas vezes (ela saia sozinha e o deinit a
// apagava de novo), e a memoria liberada duas vezes acabava com dois donos.
// O conserto esta em hal/tab5_c6_sono.cpp (o deinit agora espera ela sair).
//
// Esta guarda prova (ou desmente) a causa se algo escapar: guarda os ultimos
// handles apagados por vTaskDeleteWithCaps e, se o MESMO handle for apagado de
// novo sem ter sido recriado no meio, para o aparelho na hora (abort) - o core
// dump sai no ponto exato do segundo apagamento, com quem chamou na pilha.
//
// So as tarefas criadas/apagadas "WithCaps" (pilha na PSRAM) passam por aqui;
// sao as do esp_hosted e as nossas que usam xTaskCreateWithCaps.

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include <stdlib.h>

namespace {

constexpr int APAGADAS_N = 16;                     // quantos apagamentos lembrar
TaskHandle_t  s_apagadas[APAGADAS_N] = { };        // anel com os ultimos handles apagados
int           s_proxima = 0;                       // proxima posicao do anel
portMUX_TYPE  s_trava = portMUX_INITIALIZER_UNLOCKED;

// Tira 'h' do anel (foi recriado: o endereco voltou a ser de uma tarefa viva).
// Chamar com s_trava na mao.
void esquecer(TaskHandle_t h)
{
  for (int i = 0; i < APAGADAS_N; ++i) {
    if (s_apagadas[i] == h) { s_apagadas[i] = nullptr; }
  }
}

}  // namespace

extern "C" BaseType_t __real_xTaskCreatePinnedToCoreWithCaps(TaskFunction_t codigo, const char* const nome,
                                                             const configSTACK_DEPTH_TYPE pilha, void* const param,
                                                             UBaseType_t prio, TaskHandle_t* const criada,
                                                             const BaseType_t nucleo, UBaseType_t caps);
extern "C" BaseType_t __wrap_xTaskCreatePinnedToCoreWithCaps(TaskFunction_t codigo, const char* const nome,
                                                             const configSTACK_DEPTH_TYPE pilha, void* const param,
                                                             UBaseType_t prio, TaskHandle_t* const criada,
                                                             const BaseType_t nucleo, UBaseType_t caps)
{
  // O chamador pode nao pedir o handle: pede-se um local para poder esquece-lo.
  TaskHandle_t h = nullptr;
  const BaseType_t ok = __real_xTaskCreatePinnedToCoreWithCaps(codigo, nome, pilha, param, prio, &h, nucleo, caps);
  if (ok == pdPASS && h) {
    taskENTER_CRITICAL(&s_trava);
    esquecer(h);
    taskEXIT_CRITICAL(&s_trava);
  }
  if (criada) { *criada = h; }
  return ok;
}

extern "C" void __real_vTaskDeleteWithCaps(TaskHandle_t tarefa);
extern "C" void __wrap_vTaskDeleteWithCaps(TaskHandle_t tarefa)
{
  const TaskHandle_t h = tarefa ? tarefa : xTaskGetCurrentTaskHandle();
  bool repetida = false;
  taskENTER_CRITICAL(&s_trava);
  for (int i = 0; i < APAGADAS_N; ++i) {
    if (s_apagadas[i] == h) { repetida = true; }
  }
  if (!repetida) {
    s_apagadas[s_proxima] = h;
    s_proxima = (s_proxima + 1) % APAGADAS_N;
  }
  taskEXIT_CRITICAL(&s_trava);
  if (repetida) {
    // Log direto na UART (o sistema pode estar corrompido) e para aqui.
    esp_rom_printf("guarda: tarefa %p apagada DUAS vezes (chamada de %p) - parando para o core dump\n",
                   (void*)h, __builtin_return_address(0));
    abort();
  }
  __real_vTaskDeleteWithCaps(tarefa);
}
