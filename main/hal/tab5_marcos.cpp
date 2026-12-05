#include "tab5_marcos.hpp"
#include "tab5_sdmmc.hpp"   // TAB5_SDMMC_TETO_BYTES (o teto por transacao)

#include "esp_attr.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "soc/rtc.h"
#include "esp_cache.h"
#include "sdmmc_cmd.h"
#include <atomic>

extern "C" void tab5_heap_psram_checar(const char* onde, size_t tam);

#define MARCOS_N 64

static DRAM_ATTR tab5_marco_t s_anel[MARCOS_N];
static DRAM_ATTR uint32_t     s_prox = 0;
static DRAM_ATTR portMUX_TYPE s_mux  = portMUX_INITIALIZER_UNLOCKED;

void IRAM_ATTR tab5_marco(const char* o_que, int32_t valor)
{
  const int64_t agora = esp_timer_get_time();
  portENTER_CRITICAL_SAFE(&s_mux);
  tab5_marco_t& m = s_anel[s_prox % MARCOS_N];
  m.us    = agora;
  m.o_que = o_que;
  m.valor = valor;
  ++s_prox;
  portEXIT_CRITICAL_SAFE(&s_mux);
}

int tab5_marcos_entre(int64_t de_us, int64_t ate_us, tab5_marco_t* out, int max)
{
  tab5_marco_t copia[MARCOS_N];
  uint32_t prox;
  portENTER_CRITICAL(&s_mux);
  prox = s_prox;
  for (int i = 0; i < MARCOS_N; ++i) { copia[i] = s_anel[i]; }
  portEXIT_CRITICAL(&s_mux);

  // Quando ha mais marcos na janela que cabem em 'out', ficam os MAIS NOVOS -
  // os que cairam mais perto do atraso. A primeira versao guardava os mais
  // antigos e cortava justamente os ultimos milissegundos antes dele.
  const uint32_t total = prox < MARCOS_N ? prox : MARCOS_N;
  int na_janela = 0;
  for (uint32_t k = prox - total; k != prox; ++k) {
    const tab5_marco_t& m = copia[k % MARCOS_N];
    if (m.o_que && m.us >= de_us && m.us <= ate_us) { ++na_janela; }
  }
  int pular = na_janela > max ? na_janela - max : 0;
  int n = 0;
  for (uint32_t k = prox - total; k != prox && n < max; ++k) {
    const tab5_marco_t& m = copia[k % MARCOS_N];
    if (!(m.o_que && m.us >= de_us && m.us <= ate_us)) { continue; }
    if (pular > 0) { --pular; continue; }
    out[n++] = m;
  }
  return n;
}

// O DESVIO DA TROCA DE CLOCK (ver o .hpp). Roda dentro do do_switch() do
// esp_pm, em secao critica e possivelmente com a cache desligada: IRAM, dados
// em DRAM, nada alem de anotar e seguir.
extern "C" void __real_rtc_clk_cpu_freq_set_config_fast(const rtc_cpu_freq_config_t* config);

extern "C" void IRAM_ATTR __wrap_rtc_clk_cpu_freq_set_config_fast(const rtc_cpu_freq_config_t* config)
{
  tab5_marco("clock da CPU ->", config ? (int32_t)config->freq_mhz : -1);
  __real_rtc_clk_cpu_freq_set_config_fast(config);
}

// O CARTAO: leitura e escrita de setores, que e DMA do SDMMC. O
// atraso de 9,7 s apareceu sem troca de clock nenhuma, com o Mesh carregando
// nos e conversas do cartao - o proximo suspeito e esse trafego.
extern "C" esp_err_t __real_sdmmc_read_sectors(sdmmc_card_t* card, void* dst, size_t bloco, size_t n);
extern "C" esp_err_t __real_sdmmc_write_sectors(sdmmc_card_t* card, const void* src, size_t bloco, size_t n);
extern "C" esp_err_t __real_sdmmc_erase_sectors(sdmmc_card_t* card, size_t bloco, size_t n, sdmmc_erase_arg_t arg);

// O TETO POR TRANSACAO (ADR-002): no maximo TAB5_SDMMC_TETO_BYTES por comando no
// slot 0. Uma leitura grande do cartao vira varios comandos; entre eles a trava
// do gerente fica livre e o C6 (slot 1) espera no maximo um pedaco (~2 ms a 40 MHz).
// Os pedacos comecam em multiplos de 32 KB do buffer: o alinhamento para o DMA
// continua o mesmo do pedido.
static size_t teto_setores(const sdmmc_card_t* card)
{
  const size_t setor = card->csd.sector_size;
  return setor ? (size_t)TAB5_SDMMC_TETO_BYTES / setor : (size_t)-1;
}

extern "C" esp_err_t __wrap_sdmmc_read_sectors(sdmmc_card_t* card, void* dst, size_t bloco, size_t n)
{
  tab5_marco("sd: le setores", (int32_t)n);
  size_t teto = teto_setores(card);
  if (teto == 0) { teto = 1; }   // setor maior que o teto daria 0 e o laco nunca andaria
  uint8_t* p = (uint8_t*)dst;
  while (n > 0) {
    const size_t k = (n < teto) ? n : teto;
    const esp_err_t r = __real_sdmmc_read_sectors(card, p, bloco, k);
    if (r != ESP_OK) { return r; }
    p += k * card->csd.sector_size;
    bloco += k;
    n -= k;
  }
  return ESP_OK;
}

extern "C" esp_err_t __wrap_sdmmc_write_sectors(sdmmc_card_t* card, const void* src, size_t bloco, size_t n)
{
  tab5_marco("sd: escreve setores", (int32_t)n);
  size_t teto = teto_setores(card);
  if (teto == 0) { teto = 1; }   // setor maior que o teto daria 0 e o laco nunca andaria
  const uint8_t* p = (const uint8_t*)src;
  while (n > 0) {
    const size_t k = (n < teto) ? n : teto;
    const esp_err_t r = __real_sdmmc_write_sectors(card, p, bloco, k);
    if (r != ESP_OK) { return r; }
    p += k * card->csd.sector_size;
    bloco += k;
    n -= k;
  }
  return ESP_OK;
}

// Apagar setores: sem teto e sem trava propria. Hoje sem chamador (CONFIG_FATFS_USE_TRIM
// desligado). Se ligar: o CMD38 e R1B e o IDF espera o cartao DENTRO do comando, com a
// trava do gerente - o C6 esperaria o apagamento inteiro.
extern "C" esp_err_t __wrap_sdmmc_erase_sectors(sdmmc_card_t* card, size_t bloco, size_t n, sdmmc_erase_arg_t arg)
{
  return __real_sdmmc_erase_sectors(card, bloco, n, arg);
}

// SINCRONIA DE CACHE GRANDE: escrever de volta ou invalidar dezenas de KB da
// PSRAM ocupa o barramento que o DMA do painel usa. So as grandes (>= 16 KB)
// - as pequenas sao constantes e so encheriam o anel.
extern "C" esp_err_t __real_esp_cache_msync(void* addr, size_t size, int flags);

extern "C" esp_err_t IRAM_ATTR __wrap_esp_cache_msync(void* addr, size_t size, int flags)
{
  if (size >= 16384) { tab5_marco("cache: msync KB", (int32_t)(size / 1024)); }
  const esp_err_t r = __real_esp_cache_msync(addr, size, flags);
  // O cabecalho do heap da PSRAM inteiro depois de uma sincronia grande (o
  // esp_lcd faz uma de 1,8 MB por quadro - ver tab5_heap_psram.cpp).
  if (size >= (1u << 20)) { tab5_heap_psram_checar("depois do msync", size); }
  return r;
}
