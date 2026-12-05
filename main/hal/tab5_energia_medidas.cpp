#include "tab5_energia_medidas.hpp"
#include "tab5_caixa_preta.hpp"   // diagnostico do ADR-004

#include "sdkconfig.h"
#include "esp_attr.h"
#include "esp_pm.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "energia_med";

// ---------------------------------------------------------------------------
// SONO LEVE - contadores escritos pelos callbacks do IDF
// ---------------------------------------------------------------------------
// Os callbacks rodam na tarefa ociosa, JUNTO da entrada/saida do sono leve:
// por isso ficam em IRAM, sem log, sem float, sem trava e sem chamar nada que
// possa bloquear. So fazem somas nestas variaveis (DRAM). Quem escreve e a
// tarefa ociosa do nucleo que dorme; quem le e o console (leitura repetida
// para 64 bits, ver ler64).
static volatile uint32_t s_sonos        = 0;   // quantas vezes dormiu
static volatile uint64_t s_dormido_us   = 0;   // tempo total dormindo
static volatile uint32_t s_maior_zerar  = 0;   // maior sono desde zerar (us)
static volatile uint32_t s_maior_repouso = 0;  // maior sono no repouso atual (us)

// Leitura de 64 bits em RISC-V de 32 bits pode "rasgar" se o callback escrever
// no meio: le de novo ate duas leituras seguidas darem o mesmo valor.
static uint64_t ler64(const volatile uint64_t* p)
{
  uint64_t a, b;
  do { a = *p; b = *p; } while (a != b);
  return a;
}

#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS
// Entrada no sono leve: so marca a caixa-preta (diagnostico do ADR-004, watchdog
// ao tirar o cabo, 03/12). IRAM_ATTR pelo mesmo motivo do callback de saida.
static esp_err_t IRAM_ATTR cb_entrada_sono(int64_t sleep_time_us, void* arg)
{
  (void)sleep_time_us; (void)arg;
  tab5_cx_sono(1);
  return ESP_OK;
}

// Saida do sono leve: sleep_time_us e o tempo REAL que dormiu.
//
// MOTIVO DO ACORDAR (gpio/timer/uart): NAO e contado. A funcao do IDF que o diz
// (esp_sleep_get_wakeup_causes / _cause, em esp_hw_support/sleep_modes.c) nao e
// IRAM_ATTR: ela roda da flash, e o callback roda na janela do sono em que a flash
// pode estar indisponivel. So ha o total de sonos e o tempo dormindo.
static esp_err_t IRAM_ATTR cb_saida_sono(int64_t sleep_time_us, void* arg)
{
  (void)arg;
  tab5_cx_sono(0);   // caixa-preta (ADR-004): saiu do sono leve
  if (sleep_time_us > 0) {
    const uint32_t us = (uint32_t)sleep_time_us;
    s_sonos = s_sonos + 1;
    s_dormido_us = s_dormido_us + (uint64_t)us;
    if (us > s_maior_zerar)   { s_maior_zerar = us; }
    if (us > s_maior_repouso) { s_maior_repouso = us; }
  }
  return ESP_OK;
}
#endif

// ---------------------------------------------------------------------------
// Janelas
// ---------------------------------------------------------------------------
// Fotografia dos contadores no comeco (e, no repouso encerrado, no fim) de uma janela.
struct Janela {
  int64_t  inicio_us;
  int64_t  fim_us;        // 0 = janela ainda aberta (conta ate agora)
  uint32_t sonos0;
  uint64_t dormido0_us;
  uint32_t sonos1;        // so valem com fim_us != 0
  uint64_t dormido1_us;
};

// Corrente: soma e contagem de amostras, minimo e maximo.
struct Corrente { uint32_t n; double soma; float min; float max; };

// Toque -> luz.
struct ToqueLuz { uint32_t n; uint32_t ultimo_us; uint32_t min_us; uint32_t max_us; uint64_t soma_us; };

// Spinlock das medidas de corrente e de toque->luz (escritas por uma tarefa,
// lidas pelo console). Nunca fica com ele na mao por mais que umas contas.
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static Janela   s_zerar   = { };   // "desde zerar"
static Janela   s_repouso = { };   // "repouso atual" (ou o ultimo, se ja acordou)
static bool     s_em_repouso = false;
static bool     s_tem_repouso = false;   // ja houve algum repouso medido
static int64_t  s_transicao_us = 0;      // quando o modo atual comecou

static Corrente s_i_zerar   = { };
static Corrente s_i_repouso = { };
static ToqueLuz s_toque     = { };

static void corrente_zerar(Corrente* c)
{
  c->n = 0; c->soma = 0; c->min = 0; c->max = 0;
}

static void corrente_somar(Corrente* c, float mA)
{
  if (c->n == 0 || mA < c->min) { c->min = mA; }
  if (c->n == 0 || mA > c->max) { c->max = mA; }
  c->soma += mA;
  ++c->n;
}

void tab5_energia_medidas_iniciar(void)
{
  const int64_t agora = esp_timer_get_time();
  s_zerar = { };
  s_zerar.inicio_us = agora;
  s_transicao_us = agora;
  corrente_zerar(&s_i_zerar);
  corrente_zerar(&s_i_repouso);

#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS
  // Registrar de novo a mesma funcao devolve ESP_FAIL; so chamamos uma vez.
  esp_pm_sleep_cbs_register_config_t cfg = { };
  cfg.enter_cb = cb_entrada_sono;
  cfg.exit_cb = cb_saida_sono;
  const esp_err_t err = esp_pm_light_sleep_register_cbs(&cfg);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "callbacks de sono leve: %s", esp_err_to_name(err));
  }
#endif
}

void tab5_energia_marcar_repouso(bool entrou)
{
  const int64_t agora = esp_timer_get_time();
  s_transicao_us = agora;
  if (entrou) {
    // Abre a janela do repouso: fotografa os contadores e zera o resto.
    s_repouso = { };
    s_repouso.inicio_us   = agora;
    s_repouso.sonos0      = s_sonos;
    s_repouso.dormido0_us = ler64(&s_dormido_us);
    s_maior_repouso = 0;
    portENTER_CRITICAL(&s_mux);
    corrente_zerar(&s_i_repouso);
    portEXIT_CRITICAL(&s_mux);
    s_em_repouso = true;
    s_tem_repouso = true;
  } else if (s_em_repouso) {
    // Fecha a janela: fica guardada para o console ainda mostrar o ultimo repouso.
    s_repouso.fim_us      = agora;
    s_repouso.sonos1      = s_sonos;
    s_repouso.dormido1_us = ler64(&s_dormido_us);
    s_em_repouso = false;
  }
}

// s_sonos e escrito pelo callback do sono (volatile): le uma vez so.
uint32_t tab5_energia_sonos_no_repouso(void)
{
  const uint32_t agora = s_sonos;
  return s_em_repouso ? (agora - s_repouso.sonos0) : 0;
}

void tab5_energia_anotar_mA(float mA)
{
  portENTER_CRITICAL(&s_mux);
  corrente_somar(&s_i_zerar, mA);
  if (s_em_repouso) { corrente_somar(&s_i_repouso, mA); }
  portEXIT_CRITICAL(&s_mux);
}

void tab5_energia_anotar_toque_luz(uint32_t us)
{
  portENTER_CRITICAL(&s_mux);
  if (s_toque.n == 0 || us < s_toque.min_us) { s_toque.min_us = us; }
  if (us > s_toque.max_us) { s_toque.max_us = us; }
  s_toque.ultimo_us = us;
  s_toque.soma_us += us;
  ++s_toque.n;
  portEXIT_CRITICAL(&s_mux);
}

void tab5_energia_zerar(void)
{
  s_zerar = { };
  s_zerar.inicio_us = esp_timer_get_time();
  s_zerar.sonos0      = s_sonos;
  s_zerar.dormido0_us = ler64(&s_dormido_us);
  s_maior_zerar = 0;
  portENTER_CRITICAL(&s_mux);
  corrente_zerar(&s_i_zerar);
  s_toque = { };
  portEXIT_CRITICAL(&s_mux);
}

uint32_t tab5_energia_desde_transicao_ms(void)
{
  return (uint32_t)((esp_timer_get_time() - s_transicao_us) / 1000);
}

// ---------------------------------------------------------------------------
// Impressao
// ---------------------------------------------------------------------------
#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS
// Uma linha de sono leve de uma janela.
static void imprimir_sono(const char* rotulo, const Janela& j, uint32_t maior_us)
{
  const int64_t fim = j.fim_us ? j.fim_us : esp_timer_get_time();
  const uint32_t sonos = (j.fim_us ? j.sonos1 : s_sonos) - j.sonos0;
  const uint64_t dormido = (j.fim_us ? j.dormido1_us : ler64(&s_dormido_us)) - j.dormido0_us;
  const double decorrido_s = (double)(fim - j.inicio_us) / 1e6;
  const double dormido_s = (double)dormido / 1e6;
  const double pct = decorrido_s > 0 ? 100.0 * dormido_s / decorrido_s : 0.0;
  printf("sono leve (%s): %.1f s de %.1f s = %.0f %%; %lu sonos; maior %.2f s\n",
         rotulo, dormido_s, decorrido_s, pct, (unsigned long)sonos, (double)maior_us / 1e6);
}
#endif

// Uma linha de corrente de uma janela.
static void imprimir_corrente(const char* rotulo, const Corrente& c)
{
  if (c.n == 0) { printf("corrente (%s): sem amostras\n", rotulo); return; }
  printf("corrente (%s): media %.1f mA (min %.1f / max %.1f) em %lu amostras\n",
         rotulo, c.soma / c.n, (double)c.min, (double)c.max, (unsigned long)c.n);
}

void tab5_energia_imprimir(void)
{
#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS
  imprimir_sono(s_em_repouso ? "repouso atual" : "ultimo repouso", s_repouso, s_maior_repouso);
  // Os callbacks nao dizem POR QUE acordou (ver cb_saida_sono): so o total.
  imprimir_sono("desde zerar", s_zerar, s_maior_zerar);
#else
  printf("sono leve: medida desligada (CONFIG_PM_LIGHT_SLEEP_CALLBACKS)\n");
#endif

  Corrente zer, rep;
  ToqueLuz tq;
  portENTER_CRITICAL(&s_mux);
  zer = s_i_zerar; rep = s_i_repouso; tq = s_toque;
  portEXIT_CRITICAL(&s_mux);

  if (s_tem_repouso) { imprimir_corrente(s_em_repouso ? "repouso atual" : "ultimo repouso", rep); }
  imprimir_corrente("desde zerar", zer);

  if (tq.n == 0) {
    printf("toque->luz: sem medida ainda\n");
  } else {
    printf("toque->luz: ultimo %lu ms, min %lu, max %lu, media %lu (n=%lu)\n",
           (unsigned long)(tq.ultimo_us / 1000), (unsigned long)(tq.min_us / 1000),
           (unsigned long)(tq.max_us / 1000), (unsigned long)(tq.soma_us / tq.n / 1000),
           (unsigned long)tq.n);
  }
}
