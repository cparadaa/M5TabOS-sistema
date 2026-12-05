#include "tab5_reserva.hpp"

#include "esp_partition.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"            // esp_ptr_external_ram
#include "esp_expression_with_stack.h"   // esp_execute_shared_stack_function
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char* TAG = "reserva";

// Tipo "data", subtipo proprio (0x40..0xFE e dos aplicativos) - ver partitions.csv.
#define RESERVA_SUBTIPO ((esp_partition_subtype_t)0x99)

static const esp_partition_t* s_part = nullptr;
static reserva_t              s_r = { };
static SemaphoreHandle_t      s_trava = nullptr;

// ---------------------------------------------------------------------------
// A FLASH SO DE PILHA INTERNA
//
// Ler, gravar ou apagar a flash desliga a cache, e sem cache a PSRAM some: se
// a PILHA de quem chamou estiver na PSRAM (o Berry, as tarefas de rede, os
// fundos com pilha externa), o IDF para no assert de cache_utils.c. E quem
// chama o diario e qualquer um: o tab5_sd grava nele de quem pediu a gravacao
// e o aplica (e apaga) de quem pediu para ler (tab5_sd_gravar_pendentes).
//
// Por isso as tres operacoes passam por flash_operar: com a pilha na RAM
// interna, chama direto (o caso de sempre); com a pilha na PSRAM, roda a
// MESMA operacao numa pilha interna emprestada, pela porta do IDF feita para
// isso (esp_execute_shared_stack_function), e devolve o resultado. Quem chamou
// nem fica sabendo. A pilha emprestada nasce e morre a cada operacao: o
// caminho e raro (cartao emprestado ao computador) e nao segura RAM interna.
// ---------------------------------------------------------------------------
typedef enum { OP_LER, OP_GRAVAR, OP_APAGAR } op_t;

typedef struct {
  op_t                   op;
  const esp_partition_t* part;
  uint32_t               pos;
  void*                  buf;    // OP_LER: destino; OP_GRAVAR: origem
  uint32_t               n;
  esp_err_t              r;
} pedido_t;

#define PILHA_EMPRESTADA 4096   // bytes; o IDF exige >= CONFIG_ESP_MINIMAL_SHARED_STACK_SIZE

static SemaphoreHandle_t s_op_vez    = nullptr;   // um pedido por vez (protege s_pedido)
static SemaphoreHandle_t s_op_pilha  = nullptr;   // a trava que o IDF segura enquanto troca a pilha
static pedido_t*         s_pedido    = nullptr;   // o pedido da vez, lido na pilha emprestada

static void executar(pedido_t* p)
{
  switch (p->op) {
    case OP_LER:    p->r = esp_partition_read(p->part, p->pos, p->buf, p->n); break;
    case OP_GRAVAR: p->r = esp_partition_write(p->part, p->pos, p->buf, p->n); break;
    case OP_APAGAR: p->r = esp_partition_erase_range(p->part, p->pos, p->n); break;
  }
}

// Roda na pilha emprestada (a porta do IDF nao passa argumento).
static void executar_da_vez(void) { executar(s_pedido); }

static bool flash_operar(pedido_t* p)
{
  int aqui = 0;
  if (!esp_ptr_external_ram(&aqui)) { executar(p); return p->r == ESP_OK; }

  void* pilha = heap_caps_malloc(PILHA_EMPRESTADA, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!pilha) { ESP_LOGE(TAG, "sem RAM interna para a pilha da flash"); return false; }
  xSemaphoreTake(s_op_vez, portMAX_DELAY);
  s_pedido = p;
  esp_execute_shared_stack_function(s_op_pilha, pilha, PILHA_EMPRESTADA, executar_da_vez);
  s_pedido = nullptr;
  xSemaphoreGive(s_op_vez);
  heap_caps_free(pilha);
  return p->r == ESP_OK;
}

static bool p_ler(void* ctx, uint32_t pos, void* buf, uint32_t n)
{
  pedido_t p = { OP_LER, (const esp_partition_t*)ctx, pos, buf, n, ESP_FAIL };
  return flash_operar(&p);
}
static bool p_gravar(void* ctx, uint32_t pos, const void* buf, uint32_t n)
{
  pedido_t p = { OP_GRAVAR, (const esp_partition_t*)ctx, pos, (void*)buf, n, ESP_FAIL };
  return flash_operar(&p);
}
static bool p_apagar(void* ctx, uint32_t pos, uint32_t n)
{
  pedido_t p = { OP_APAGAR, (const esp_partition_t*)ctx, pos, nullptr, n, ESP_FAIL };
  return flash_operar(&p);
}
// O registro inteiro (ate dezenas de KB - a NodeDB do Mesh) vai para a PSRAM.
static void* p_alocar(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }
static void  p_liberar(void* p) { heap_caps_free(p); }

bool tab5_reserva_iniciar(void)
{
  if (s_r.pronto) { return true; }
  if (!s_trava)    { s_trava = xSemaphoreCreateMutex(); }
  if (!s_op_vez)   { s_op_vez = xSemaphoreCreateMutex(); }
  if (!s_op_pilha) { s_op_pilha = xSemaphoreCreateMutex(); }
  s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, RESERVA_SUBTIPO, "reserva");
  if (!s_part || !s_trava || !s_op_vez || !s_op_pilha) {
    ESP_LOGE(TAG, "sem a particao \"reserva\" - grave a tabela de particoes nova (./gravar.sh)");
    return false;
  }
  const reserva_meio_t m = { p_ler, p_gravar, p_apagar, p_alocar, p_liberar,
                             (void*)s_part, (uint32_t)(s_part->size / RESERVA_SETOR * RESERVA_SETOR) };
  xSemaphoreTake(s_trava, portMAX_DELAY);
  const bool ok = reserva_abrir(&s_r, &m);
  xSemaphoreGive(s_trava);
  if (!ok) { ESP_LOGE(TAG, "particao ilegivel"); return false; }
  if (s_r.pendentes) {
    ESP_LOGW(TAG, "%u gravacao(oes) de um pendrive anterior esperando o cartao%s",
             (unsigned)s_r.pendentes, s_r.sujo ? " (uma ficou pela metade e foi descartada)" : "");
  }
  return true;
}

bool tab5_reserva_gravar(const reserva_reg_t* reg)
{
  if (!s_r.pronto) { return false; }
  xSemaphoreTake(s_trava, portMAX_DELAY);
  const bool ok = reserva_gravar(&s_r, reg);
  xSemaphoreGive(s_trava);
  return ok;
}

bool tab5_reserva_pendente(void) { return s_r.pronto && s_r.pendentes > 0; }

int tab5_reserva_aplicar(reserva_aplicar_fn fn, void* ctx)
{
  if (!s_r.pronto) { return 0; }
  xSemaphoreTake(s_trava, portMAX_DELAY);
  const int n = reserva_aplicar(&s_r, fn, ctx);
  xSemaphoreGive(s_trava);
  return n;
}

void tab5_reserva_uso(uint32_t* usado, uint32_t* total, uint32_t* pendentes)
{
  if (usado)     { *usado = s_r.fim; }
  if (total)     { *total = s_r.meio.tamanho; }
  if (pendentes) { *pendentes = s_r.pendentes; }
}
