#include "tab5_memoria.hpp"

#include <stdio.h>
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// ---------------------------------------------------------------------------
// NIVEL
// ---------------------------------------------------------------------------
static volatile uint8_t s_nivel = MEM_NORMAL;

static bool algum_abaixo(uint32_t ram, uint32_t bloco, uint32_t psram, uint32_t bloco_psram,
                         uint32_t l_ram, uint32_t l_bloco, uint32_t l_psram, uint32_t l_bloco_psram)
{
  return ram < l_ram || bloco < l_bloco || psram < l_psram || bloco_psram < l_bloco_psram;
}

mem_medida_t tab5_memoria_medir(void)
{
  const uint32_t interna = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA;   // sem a LP RAM
  const uint32_t externa = MALLOC_CAP_SPIRAM   | MALLOC_CAP_8BIT;
  mem_medida_t m;
  m.ram         = (uint32_t)heap_caps_get_free_size(interna);
  m.bloco       = (uint32_t)heap_caps_get_largest_free_block(interna);
  m.psram       = (uint32_t)heap_caps_get_free_size(externa);
  m.bloco_psram = (uint32_t)heap_caps_get_largest_free_block(externa);
  return m;
}

mem_nivel_t tab5_memoria_avaliar(mem_nivel_t atual, uint32_t ram_livre, uint32_t ram_bloco,
                                 uint32_t psram_livre, uint32_t psram_bloco)
{
  const bool entra_critico = algum_abaixo(ram_livre, ram_bloco, psram_livre, psram_bloco,
      MEM_CRITICO_RAM_ENTRA, MEM_CRITICO_BLOCO_ENTRA, MEM_CRITICO_PSRAM_ENTRA, MEM_CRITICO_BLOCO_PSRAM_ENTRA);
  // "Sai" = TODOS acima da saida, ou seja, nenhum abaixo.
  const bool sai_critico = !algum_abaixo(ram_livre, ram_bloco, psram_livre, psram_bloco,
      MEM_CRITICO_RAM_SAI, MEM_CRITICO_BLOCO_SAI, MEM_CRITICO_PSRAM_SAI, MEM_CRITICO_BLOCO_PSRAM_SAI);
  const bool entra_atencao = algum_abaixo(ram_livre, ram_bloco, psram_livre, psram_bloco,
      MEM_ATENCAO_RAM_ENTRA, MEM_ATENCAO_BLOCO_ENTRA, MEM_ATENCAO_PSRAM_ENTRA, MEM_ATENCAO_BLOCO_PSRAM_ENTRA);
  const bool sai_atencao = !algum_abaixo(ram_livre, ram_bloco, psram_livre, psram_bloco,
      MEM_ATENCAO_RAM_SAI, MEM_ATENCAO_BLOCO_SAI, MEM_ATENCAO_PSRAM_SAI, MEM_ATENCAO_BLOCO_PSRAM_SAI);

  switch (atual) {
    case MEM_NORMAL:
      if (entra_critico) { return MEM_CRITICO; }
      return entra_atencao ? MEM_ATENCAO : MEM_NORMAL;
    case MEM_ATENCAO:
      if (entra_critico) { return MEM_CRITICO; }
      return sai_atencao ? MEM_NORMAL : MEM_ATENCAO;
    case MEM_CRITICO:
    default:
      // Desce um degrau por vez: do CRITICO para ATENCAO; o NORMAL so na volta seguinte.
      return sai_critico ? MEM_ATENCAO : MEM_CRITICO;
  }
}

void tab5_memoria_motivo(mem_nivel_t novo, char* out, size_t n, uint32_t ram_livre, uint32_t ram_bloco,
                         uint32_t psram_livre, uint32_t psram_bloco)
{
  if (novo == MEM_NORMAL) { snprintf(out, n, "tudo acima dos limites de saida"); return; }
  const bool crit = (novo == MEM_CRITICO);
  const uint32_t l_ram    = crit ? MEM_CRITICO_RAM_ENTRA         : MEM_ATENCAO_RAM_ENTRA;
  const uint32_t l_bloco  = crit ? MEM_CRITICO_BLOCO_ENTRA       : MEM_ATENCAO_BLOCO_ENTRA;
  const uint32_t l_psram  = crit ? MEM_CRITICO_PSRAM_ENTRA       : MEM_ATENCAO_PSRAM_ENTRA;
  const uint32_t l_bpsram = crit ? MEM_CRITICO_BLOCO_PSRAM_ENTRA : MEM_ATENCAO_BLOCO_PSRAM_ENTRA;
  const char* o = nullptr; uint32_t v = 0, l = 0;
  if      (ram_livre   < l_ram)    { o = "ram";          v = ram_livre;   l = l_ram; }
  else if (ram_bloco   < l_bloco)  { o = "bloco";        v = ram_bloco;   l = l_bloco; }
  else if (psram_livre < l_psram)  { o = "psram";        v = psram_livre; l = l_psram; }
  else if (psram_bloco < l_bpsram) { o = "bloco psram";  v = psram_bloco; l = l_bpsram; }
  if (!o) { snprintf(out, n, "ainda acima da saida do nivel abaixo"); return; }   // descida do CRITICO
  snprintf(out, n, "%s %luK < %luK", o, (unsigned long)(v / 1024), (unsigned long)(l / 1024));
}

mem_nivel_t tab5_memoria_nivel(void) { return (mem_nivel_t)__atomic_load_n(&s_nivel, __ATOMIC_RELAXED); }

void tab5_memoria_publicar(mem_nivel_t n) { __atomic_store_n(&s_nivel, (uint8_t)n, __ATOMIC_RELAXED); }

const char* tab5_memoria_nome(mem_nivel_t n)
{
  switch (n) {
    case MEM_NORMAL:  return "normal";
    case MEM_ATENCAO: return "atencao";
    default:          return "critico";
  }
}

// ---------------------------------------------------------------------------
// GANCHOS "SOLTE CACHE"
// ---------------------------------------------------------------------------
// Vetor fixo; o registro e raro (so no boot), entao uma trava curta basta.
static void (*s_ganchos[MEM_GANCHOS_N])(void);
static portMUX_TYPE s_ganchos_mux = portMUX_INITIALIZER_UNLOCKED;

bool tab5_memoria_ao_apertar(void (*fn)(void))
{
  if (!fn) { return false; }
  bool ok = false;
  taskENTER_CRITICAL(&s_ganchos_mux);
  bool ja = false;
  for (int i = 0; i < MEM_GANCHOS_N; ++i) { if (s_ganchos[i] == fn) { ja = true; } }
  for (int i = 0; i < MEM_GANCHOS_N && !ja && !ok; ++i) {
    if (!s_ganchos[i]) { s_ganchos[i] = fn; ok = true; }
  }
  taskEXIT_CRITICAL(&s_ganchos_mux);
  return ok;
}

void tab5_memoria_apertar_todos(void)
{
  // Os ganchos nunca saem da lista: ler sem trava e seguro (o registro so
  // escreve um ponteiro numa posicao vazia).
  for (int i = 0; i < MEM_GANCHOS_N; ++i) {
    void (*fn)(void) = s_ganchos[i];
    if (fn) { fn(); }
  }
}

// ---------------------------------------------------------------------------
// MALLOC QUE FALHOU
// ---------------------------------------------------------------------------
// O estado fica na RAM interna (pequeno, ~270 B) e o callback so mexe nele: o
// heap chama o callback de DENTRO do malloc que falhou, possivelmente dentro
// de uma secao critica de quem pediu. Entao aqui NAO ha log, printf, malloc,
// mutex nem chamada do FreeRTOS que notifique ou bloqueie: so contas e copias.
// (Pedir memoria com o cache da flash desligado ja e proibido no IDF, entao
// ler o nome da tarefa - pcTaskGetName - e seguro.) Quem le (o monitor)
// confirma medindo o heap - a falha sozinha nao diz que a memoria acabou.
static mem_falha_t s_falhas[MEM_FALHAS_N];
static uint32_t    s_falhas_total = 0;   // tambem e o indice do anel (total % N)
static uint32_t    s_falhou = 0;         // flag: houve falha desde a ultima leitura

static void IRAM_ATTR ao_falhar(size_t tamanho, uint32_t caps, const char* funcao)
{
  (void)funcao;
  const uint32_t i = __atomic_fetch_add(&s_falhas_total, 1, __ATOMIC_RELAXED) % MEM_FALHAS_N;
  mem_falha_t& f = s_falhas[i];
  f.tamanho   = (uint32_t)tamanho;
  f.caps      = caps;
  f.quando_us = esp_timer_get_time();
  // Nome da tarefa copiado letra a letra (sem strncpy). Em interrupcao nao ha
  // tarefa corrente confiavel: anota "isr".
  const char* nome = xPortInIsrContext() ? "isr" : pcTaskGetName(nullptr);
  int k = 0;
  if (nome) { for (; k < (int)sizeof(f.tarefa) - 1 && nome[k]; ++k) { f.tarefa[k] = nome[k]; } }
  f.tarefa[k] = '\0';
  __atomic_store_n(&s_falhou, 1u, __ATOMIC_RELAXED);
}

void tab5_memoria_iniciar(void)
{
  static bool feito = false;
  if (feito) { return; }
  feito = true;
  heap_caps_register_failed_alloc_callback(ao_falhar);
}

uint32_t tab5_memoria_falhas_total(void) { return __atomic_load_n(&s_falhas_total, __ATOMIC_RELAXED); }

int tab5_memoria_falhas(mem_falha_t* out, int max)
{
  const uint32_t total = tab5_memoria_falhas_total();
  int n = (total < MEM_FALHAS_N) ? (int)total : MEM_FALHAS_N;
  if (n > max) { n = max; }
  // Pode pegar uma entrada sendo escrita agora; para diagnostico, serve.
  for (int k = 0; k < n; ++k) { out[k] = s_falhas[(total - 1 - (uint32_t)k) % MEM_FALHAS_N]; }
  return n;
}

bool tab5_memoria_falhou_e_limpa(void) { return __atomic_exchange_n(&s_falhou, 0u, __ATOMIC_RELAXED) != 0; }
