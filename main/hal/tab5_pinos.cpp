// PINOS DO USUARIO - ver tab5_pinos.hpp (quais pinos, quem e dono, o que cada
// uso gasta do P4).

#include "tab5_pinos.hpp"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <initializer_list>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/uart.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_rom_sys.h"
#include "esp_log.h"
#include "tab5_grove.hpp"
#include "tab5_uso.hpp"
#include "tab5_traduzivel.h"

static const char* TAG = "pinos";

// O MAPA DOS PINOS - a fonte unica de quem e cada GPIO do P4 no Tab5
// (docs.m5stack.com/en/core/Tab5 + os drivers daqui, conferido em 14/12/2026).
// Um driver novo do sistema que pegar um pino tem que ser escrito AQUI: ai o
// pino sai sozinho da lista do usuario (e do Berry).
//   sistema: quem usa por dentro (nullptr = ninguem)
//   usuario: o app pode pegar (o Grove so quando livre - ver tomar_travado)
typedef struct { const char* sistema; bool usuario; } mapa_t;
static const mapa_t MAPA[] = {
  /* G0  */ { N_("teclado (I2C externo)"), false },
  /* G1  */ { N_("teclado (I2C externo)"), false },
  /* G2  */ { nullptr, true },
  /* G3  */ { nullptr, true },
  /* G4  */ { nullptr, true },
  /* G5  */ { nullptr, true },
  /* G6  */ { nullptr, true },
  /* G7  */ { nullptr, true },
  /* G8  */ { N_("C6 (SDIO)"), false },
  /* G9  */ { N_("C6 (SDIO)"), false },
  /* G10 */ { N_("C6 (SDIO)"), false },
  /* G11 */ { N_("C6 (SDIO)"), false },
  /* G12 */ { N_("C6 (SDIO)"), false },
  /* G13 */ { N_("C6 (SDIO)"), false },
  /* G14 */ { N_("C6 (SDIO)"), false },
  /* G15 */ { N_("C6 (SDIO)"), false },
  /* G16 */ { nullptr, true },
  /* G17 */ { nullptr, true },
  /* G18 */ { nullptr, true },
  /* G19 */ { nullptr, true },
  /* G20 */ { N_("RS485"), false },
  /* G21 */ { N_("RS485"), false },
  /* G22 */ { N_("luz da tela"), false },
  /* G23 */ { N_("toque (interrupcao)"), false },
  /* G24 */ { N_("USB (console)"), false },
  /* G25 */ { N_("USB (console)"), false },
  /* G26 */ { N_("som (I2S)"), false },
  /* G27 */ { N_("som (I2S)"), false },
  /* G28 */ { N_("som (I2S)"), false },
  /* G29 */ { N_("som (I2S)"), false },
  /* G30 */ { N_("som (I2S)"), false },
  /* G31 */ { N_("I2C interno"), false },
  /* G32 */ { N_("I2C interno"), false },
  /* G33 */ { N_("sem ligacao"), false },
  /* G34 */ { N_("RS485"), false },
  /* G35 */ { nullptr, true },   // pino de boot: nao segurar baixo ao ligar
  /* G36 */ { N_("camera"), false },
  /* G37 */ { N_("console (UART0)"), false },
  /* G38 */ { N_("console (UART0)"), false },
  /* G39 */ { N_("cartao SD"), false },
  /* G40 */ { N_("cartao SD"), false },
  /* G41 */ { N_("cartao SD"), false },
  /* G42 */ { N_("cartao SD"), false },
  /* G43 */ { N_("cartao SD"), false },
  /* G44 */ { N_("cartao SD"), false },
  /* G45 */ { nullptr, true },
  /* G46 */ { N_("sem ligacao"), false },
  /* G47 */ { nullptr, true },
  /* G48 */ { nullptr, true },
  /* G49 */ { N_("conector do teclado"), false },
  /* G50 */ { N_("teclado (interrupcao)"), false },
  /* G51 */ { nullptr, true },
  /* G52 */ { nullptr, true },
  /* G53 */ { N_("Grove"), true },
  /* G54 */ { N_("Grove"), true },
};
static const int GPIO_TETO = (int)(sizeof(MAPA) / sizeof(MAPA[0]));
static_assert(sizeof(MAPA) / sizeof(MAPA[0]) == 55, "o P4 tem G0..G54: uma linha por pino");

static bool eh_grove(int g) { return g == 53 || g == 54; }

// O que cada pino esta fazendo.
enum { USO_LIVRE = 0, USO_GPIO, USO_ADC, USO_PWM, USO_I2C, USO_SERIAL };
typedef struct {
  const void* dono;   // nullptr = livre
  uint8_t     uso;
  int8_t      idx;    // PWM: o canal; I2C/serial: o indice do barramento/porta
} pino_t;
static pino_t s_pino[GPIO_TETO];

const char* pinos_uso(int g)
{
  if (g < 0 || g >= GPIO_TETO || !s_pino[g].dono) { return nullptr; }
  switch (s_pino[g].uso) {
    case USO_GPIO:   return s_pino[g].idx == 1 ? N_("saida") : N_("entrada");
    case USO_ADC:    return N_("analogico");
    case USO_PWM:    return N_("PWM");
    case USO_I2C:    return N_("I2C");
    case USO_SERIAL: return N_("serial");
    default:         return nullptr;
  }
}

static char s_erro[112] = "";
static SemaphoreHandle_t s_trava = nullptr;

const char* pinos_erro(void) { return s_erro; }

static void erro(const char* fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(s_erro, sizeof(s_erro), fmt, ap);
  va_end(ap);
}

// Trava curta da tabela de donos (o Berry chama de uma tarefa so; o motor
// solta ao fechar o app - a trava garante que os dois nunca se cruzam).
struct Trava {
  Trava()  { if (!s_trava) { s_trava = xSemaphoreCreateMutex(); } xSemaphoreTake(s_trava, portMAX_DELAY); }
  ~Trava() { xSemaphoreGive(s_trava); }
};

bool pinos_permitido(int g) { return g >= 0 && g < GPIO_TETO && MAPA[g].usuario; }

int pinos_lista(int* out, int max)
{
  int n = 0;
  for (int g = 0; g < GPIO_TETO && n < max; ++g) { if (MAPA[g].usuario) { out[n++] = g; } }
  return n;
}

int pinos_total(void) { return GPIO_TETO; }

const char* pinos_sistema(int g) { return (g >= 0 && g < GPIO_TETO) ? MAPA[g].sistema : nullptr; }

// ---------------------------------------------------------------------------
// SONO LEVE: serial ou PWM ligados seguram (TAB5_USO_PINOS).
// ---------------------------------------------------------------------------
static int s_seguram = 0;   // quantos PWM + seriais estao ligados

static void segurar(bool sim)
{
  const int antes = s_seguram;
  s_seguram += sim ? 1 : -1;
  if (s_seguram < 0) { s_seguram = 0; }
  if (antes == 0 && s_seguram > 0)  { tab5_uso_declarar(TAB5_USO_PINOS, "pinos", true); }
  if (antes > 0 && s_seguram == 0)  { tab5_uso_declarar(TAB5_USO_PINOS, "pinos", false); }
}

// ---------------------------------------------------------------------------
// OS RECURSOS DO P4 (PWM, I2C, serial)
// ---------------------------------------------------------------------------
static const int PWM_CANAIS = 6;    // canais 0..5 (o 7 e a luz da tela)
static const int PWM_TIMERS = 3;    // timers 0..2 (o 3 e o da luz da tela)
typedef struct { uint32_t hz; int usos; } pwm_timer_t;
static pwm_timer_t s_timer[PWM_TIMERS];
static int8_t      s_canal_timer[PWM_CANAIS] = { -1, -1, -1, -1, -1, -1 };   // -1 = canal livre
static uint8_t     s_canal_bits[PWM_CANAIS];

typedef struct { const void* dono; int sda, scl; uint32_t meio_us; } i2c_t;
static i2c_t s_i2c[PINOS_MAX_I2C];

static const uart_port_t PORTAS[PINOS_MAX_SERIAL] = { UART_NUM_2, UART_NUM_3 };
typedef struct { const void* dono; int tx, rx; } serial_t;
static serial_t s_serial[PINOS_MAX_SERIAL];

static void i2c_fechar_travado(int i);
static void serial_fechar_travado(int i);

static void pwm_parar(int canal)
{
  if (canal < 0 || canal >= PWM_CANAIS || s_canal_timer[canal] < 0) { return; }
  ledc_stop(LEDC_LOW_SPEED_MODE, (ledc_channel_t)canal, 0);
  pwm_timer_t& t = s_timer[s_canal_timer[canal]];
  if (--t.usos <= 0) { t.usos = 0; t.hz = 0; }
  s_canal_timer[canal] = -1;
  segurar(false);
}

// Devolve o pino ao estado de fabrica (entrada, nada ligado) e desfaz o uso.
// Chamar com a trava.
static void liberar_travado(int g)
{
  pino_t& p = s_pino[g];
  switch (p.uso) {
    case USO_PWM:    pwm_parar(p.idx); break;
    // Pino de barramento aberto: fecha o barramento inteiro (solta os dois pinos).
    // idx < 0 = o barramento nem chegou a abrir (falha no meio): so o pino volta.
    case USO_I2C:    if (p.idx >= 0) { i2c_fechar_travado(p.idx); return; } break;
    case USO_SERIAL: if (p.idx >= 0) { serial_fechar_travado(p.idx); return; } break;
    default: break;
  }
  if (p.uso != USO_LIVRE) { gpio_reset_pin((gpio_num_t)g); }
  p = { nullptr, USO_LIVRE, -1 };
  // O Grove volta a ser do sistema quando os dois pinos dele estao livres.
  if (eh_grove(g) && s_pino[53].dono == nullptr && s_pino[54].dono == nullptr
      && tab5_grove_dono() == GROVE_DONO_PINOS) {
    tab5_grove_soltar(GROVE_DONO_PINOS);
  }
}

// Toma o pino 'g' para 'dono' com o uso 'uso'. O uso antigo do MESMO dono e
// desfeito antes. Chamar com a trava.
static bool tomar_travado(const void* dono, int g, uint8_t uso)
{
  if (!pinos_permitido(g)) {
    erro("G%d nao e um pino livre (veja pinos.lista())", g);
    return false;
  }
  pino_t& p = s_pino[g];
  if (p.dono && p.dono != dono) {
    erro("G%d esta em uso por outro app", g);
    return false;
  }
  if (p.dono == dono && p.uso != USO_LIVRE) { liberar_travado(g); }
  if (eh_grove(g) && tab5_grove_dono() != GROVE_DONO_PINOS && !tab5_grove_tomar(GROVE_DONO_PINOS)) {
    erro("o Grove esta em uso pelo %s", grove_dono_nome(tab5_grove_dono()));
    return false;
  }
  p = { dono, uso, -1 };
  return true;
}

// O pino e deste dono, com este uso?
static bool e_meu(const void* dono, int g, uint8_t uso, const char* o_que)
{
  if (g < 0 || g >= GPIO_TETO || s_pino[g].dono != dono || s_pino[g].uso != uso) {
    erro("G%d nao esta %s (chame antes a funcao que liga o pino)", g, o_que);
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// GPIO
// ---------------------------------------------------------------------------
bool pinos_modo(const void* dono, int g, pino_modo_t modo)
{
  Trava t;
  if (!tomar_travado(dono, g, USO_GPIO)) { return false; }
  gpio_config_t c = {};
  c.pin_bit_mask = 1ULL << g;
  c.mode         = modo == PINO_SAIDA ? GPIO_MODE_INPUT_OUTPUT : GPIO_MODE_INPUT;   // saida le de volta o proprio nivel
  c.pull_up_en   = modo == PINO_ENTRADA_CIMA  ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
  c.pull_down_en = modo == PINO_ENTRADA_BAIXO ? GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE;
  c.intr_type    = GPIO_INTR_DISABLE;
  if (gpio_config(&c) != ESP_OK) {
    liberar_travado(g);
    erro("G%d: o GPIO recusou a configuracao", g);
    return false;
  }
  s_pino[g].idx = modo == PINO_SAIDA ? 1 : 0;   // 1 = saida (so ela aceita escrever)
  return true;
}

bool pinos_escrever(const void* dono, int g, int nivel)
{
  Trava t;
  if (!e_meu(dono, g, USO_GPIO, "como saida")) { return false; }
  if (s_pino[g].idx != 1) { erro("G%d e entrada: use pinos.saida(%d) antes de escrever", g, g); return false; }
  gpio_set_level((gpio_num_t)g, nivel ? 1 : 0);
  return true;
}

int pinos_ler(const void* dono, int g)
{
  Trava t;
  if (!e_meu(dono, g, USO_GPIO, "como entrada nem saida")) { return -1; }
  return gpio_get_level((gpio_num_t)g);
}

// ---------------------------------------------------------------------------
// ANALOGICO (ADC, leitura unica)
// ---------------------------------------------------------------------------
static adc_oneshot_unit_handle_t s_adc[2] = {};   // ADC1, ADC2 (criados no primeiro uso, ficam)
static adc_cali_handle_t         s_cali[GPIO_TETO] = {};   // a calibracao de cada pino (criada uma vez)

bool pinos_analogico(const void* dono, int g, int* mv)
{
  Trava t;
  adc_unit_t un;
  adc_channel_t ch;
  if (g < 0 || g >= GPIO_TETO || adc_oneshot_io_to_channel(g, &un, &ch) != ESP_OK) {
    erro("G%d nao le tensao (os analogicos sao G16-G19 e G51-G54)", g);
    return false;
  }
  if (!(s_pino[g].dono == dono && s_pino[g].uso == USO_ADC)) {
    if (!tomar_travado(dono, g, USO_ADC)) { return false; }
  }
  const int u = un == ADC_UNIT_1 ? 0 : 1;
  if (!s_adc[u]) {
    adc_oneshot_unit_init_cfg_t ic = {};
    ic.unit_id = un;
    if (adc_oneshot_new_unit(&ic, &s_adc[u]) != ESP_OK) { s_adc[u] = nullptr; erro("o ADC%d nao subiu", u + 1); return false; }
  }
  adc_oneshot_chan_cfg_t cc = {};
  cc.atten    = ADC_ATTEN_DB_12;   // 0 a ~3,1 V
  cc.bitwidth = ADC_BITWIDTH_DEFAULT;
  if (adc_oneshot_config_channel(s_adc[u], ch, &cc) != ESP_OK) { erro("G%d: o ADC recusou o canal", g); return false; }
  int bruto = 0;
  if (adc_oneshot_read(s_adc[u], ch, &bruto) != ESP_OK) { erro("G%d: a leitura falhou", g); return false; }
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
  if (!s_cali[g]) {
    adc_cali_curve_fitting_config_t cf = {};
    cf.unit_id  = un;
    cf.chan     = ch;
    cf.atten    = ADC_ATTEN_DB_12;
    cf.bitwidth = ADC_BITWIDTH_DEFAULT;
    if (adc_cali_create_scheme_curve_fitting(&cf, &s_cali[g]) != ESP_OK) { s_cali[g] = nullptr; }
  }
#endif
  if (s_cali[g] && adc_cali_raw_to_voltage(s_cali[g], bruto, mv) == ESP_OK) { return true; }
  // shortcut: sem calibracao de fabrica a conta e linear (erro de ~5%); se aparecer, calibrar por pino.
  *mv = bruto * 3100 / 4095;
  return true;
}

// ---------------------------------------------------------------------------
// PWM (LEDC)
// ---------------------------------------------------------------------------
bool pinos_pwm(const void* dono, int g, uint32_t hz, float porcento)
{
  if (hz < 1 || hz > 40000) { erro("frequencia de 1 a 40000 Hz (pedido: %u)", (unsigned)hz); return false; }
  if (porcento < 0) { porcento = 0; }
  if (porcento > 100) { porcento = 100; }
  if (g < 0 || g >= GPIO_TETO) { erro("G%d nao e um pino livre (veja pinos.lista())", g); return false; }
  Trava t;
  // Ja e PWM deste dono na mesma frequencia: so muda o ciclo (sem piscar).
  pino_t& p = s_pino[g];
  if (g >= 0 && g < GPIO_TETO && p.dono == dono && p.uso == USO_PWM && s_timer[s_canal_timer[p.idx]].hz == hz) {
    const uint32_t duty = (uint32_t)((porcento / 100.0f) * (float)((1u << s_canal_bits[p.idx]) - 1) + 0.5f);
    ledc_set_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)p.idx, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)p.idx);
    return true;
  }
  if (!tomar_travado(dono, g, USO_PWM)) { return false; }
  int canal = -1;
  for (int c = 0; c < PWM_CANAIS; ++c) { if (s_canal_timer[c] < 0) { canal = c; break; } }
  if (canal < 0) { liberar_travado(g); erro("ja ha %d pinos com PWM ligado", PWM_CANAIS); return false; }
  // Um timer por frequencia: reaproveita o que ja esta nela, senao pega um livre.
  int tm = -1;
  for (int i = 0; i < PWM_TIMERS; ++i) { if (s_timer[i].usos > 0 && s_timer[i].hz == hz) { tm = i; break; } }
  int bits = 0;
  if (tm < 0) {
    for (int i = 0; i < PWM_TIMERS; ++i) { if (s_timer[i].usos == 0) { tm = i; break; } }
    if (tm < 0) { liberar_travado(g); erro("ja ha %d frequencias de PWM diferentes ligadas", PWM_TIMERS); return false; }
    // A maior resolucao que a frequencia deixa (relogio de 80 MHz): 14 bits
    // para servo (50 Hz), ~10 para 40 kHz. Se o LEDC recusar, tenta menos.
    for (bits = 14; bits >= 1; --bits) {
      if ((80000000u >> bits) < hz) { continue; }
      ledc_timer_config_t tc = {};
      tc.speed_mode      = LEDC_LOW_SPEED_MODE;
      tc.duty_resolution = (ledc_timer_bit_t)bits;
      tc.timer_num       = (ledc_timer_t)tm;
      tc.freq_hz         = hz;
      tc.clk_cfg         = LEDC_AUTO_CLK;
      if (ledc_timer_config(&tc) == ESP_OK) { break; }
    }
    if (bits < 1) { liberar_travado(g); erro("o PWM nao aceitou %u Hz", (unsigned)hz); return false; }
    s_timer[tm].hz = hz;
  } else {
    // Mesmo timer: a mesma resolucao do canal que ja usa ele.
    for (int c = 0; c < PWM_CANAIS; ++c) { if (s_canal_timer[c] == tm) { bits = s_canal_bits[c]; break; } }
  }
  ledc_channel_config_t cc = {};
  cc.gpio_num   = g;
  cc.speed_mode = LEDC_LOW_SPEED_MODE;
  cc.channel    = (ledc_channel_t)canal;
  cc.intr_type  = LEDC_INTR_DISABLE;
  cc.timer_sel  = (ledc_timer_t)tm;
  cc.duty       = (uint32_t)((porcento / 100.0f) * (float)((1u << bits) - 1) + 0.5f);
  cc.hpoint     = 0;
  if (ledc_channel_config(&cc) != ESP_OK) {
    if (s_timer[tm].usos == 0) { s_timer[tm].hz = 0; }
    liberar_travado(g);
    erro("G%d: o PWM recusou o canal", g);
    return false;
  }
  s_timer[tm].usos++;
  s_canal_timer[canal] = (int8_t)tm;
  s_canal_bits[canal]  = (uint8_t)bits;
  s_pino[g].idx = (int8_t)canal;
  segurar(true);
  return true;
}

// ---------------------------------------------------------------------------
// I2C POR PROGRAMA (mestre, 7 bits, com espera do escravo que estica o SCL)
// ---------------------------------------------------------------------------
// Dreno aberto com o resistor interno puxando para cima: soltar = nivel 1.
// Para fio longo ou 400 kHz, ponha resistores de 4,7k no SDA e no SCL.
static inline void sda(const i2c_t& b, int v) { gpio_set_level((gpio_num_t)b.sda, v); }
static inline void espera(const i2c_t& b)    { esp_rom_delay_us(b.meio_us); }

static void scl_alto(const i2c_t& b)
{
  gpio_set_level((gpio_num_t)b.scl, 1);
  // O escravo pode segurar o SCL baixo enquanto trabalha (ate 1 ms).
  for (int i = 0; i < 1000 && !gpio_get_level((gpio_num_t)b.scl); ++i) { esp_rom_delay_us(1); }
  espera(b);
}
static inline void scl_baixo(const i2c_t& b) { gpio_set_level((gpio_num_t)b.scl, 0); espera(b); }

static void i2c_inicio(const i2c_t& b)
{
  sda(b, 1); scl_alto(b);
  sda(b, 0); espera(b);
  scl_baixo(b);
}

static void i2c_fim(const i2c_t& b)
{
  sda(b, 0); espera(b);
  scl_alto(b);
  sda(b, 1); espera(b);
}

// Manda um byte; true = o escravo respondeu (ACK).
static bool i2c_byte(const i2c_t& b, uint8_t v)
{
  for (int i = 7; i >= 0; --i) {
    sda(b, (v >> i) & 1);
    scl_alto(b);
    scl_baixo(b);
  }
  sda(b, 1);   // solta o SDA para o escravo responder
  scl_alto(b);
  const bool ack = gpio_get_level((gpio_num_t)b.sda) == 0;
  scl_baixo(b);
  return ack;
}

static uint8_t i2c_le_byte(const i2c_t& b, bool ack)
{
  uint8_t v = 0;
  sda(b, 1);
  for (int i = 0; i < 8; ++i) {
    scl_alto(b);
    v = (uint8_t)((v << 1) | (gpio_get_level((gpio_num_t)b.sda) ? 1 : 0));
    scl_baixo(b);
  }
  sda(b, ack ? 0 : 1);   // ACK pede mais um byte; NACK encerra
  scl_alto(b);
  scl_baixo(b);
  sda(b, 1);
  return v;
}

static i2c_t* i2c_de(const void* dono, int id)
{
  if (id < 1 || id > PINOS_MAX_I2C || s_i2c[id - 1].dono != dono) {
    erro("i2c %d nao esta aberto (use pinos.i2c(sda, scl) antes)", id);
    return nullptr;
  }
  return &s_i2c[id - 1];
}

int pinos_i2c_abrir(const void* dono, int sda_g, int scl_g, uint32_t hz)
{
  if (hz < 10000) { hz = 10000; }
  if (hz > 400000) { hz = 400000; }
  if (sda_g == scl_g) { erro("SDA e SCL precisam ser pinos diferentes"); return -1; }
  Trava t;
  int i = -1;
  for (int k = 0; k < PINOS_MAX_I2C; ++k) { if (!s_i2c[k].dono) { i = k; break; } }
  if (i < 0) { erro("ja ha %d barramentos I2C abertos", PINOS_MAX_I2C); return -1; }
  if (!tomar_travado(dono, sda_g, USO_I2C)) { return -1; }
  if (!tomar_travado(dono, scl_g, USO_I2C)) {
    char motivo[sizeof(s_erro)];
    snprintf(motivo, sizeof(motivo), "%s", s_erro);
    liberar_travado(sda_g);
    snprintf(s_erro, sizeof(s_erro), "%s", motivo);
    return -1;
  }
  s_pino[sda_g].idx = s_pino[scl_g].idx = (int8_t)i;
  gpio_config_t c = {};
  c.pin_bit_mask = (1ULL << sda_g) | (1ULL << scl_g);
  c.mode         = GPIO_MODE_INPUT_OUTPUT_OD;
  c.pull_up_en   = GPIO_PULLUP_ENABLE;
  c.intr_type    = GPIO_INTR_DISABLE;
  gpio_config(&c);
  s_i2c[i] = { dono, sda_g, scl_g, 500000u / hz };
  if (s_i2c[i].meio_us < 1) { s_i2c[i].meio_us = 1; }
  // Destrava um escravo que ficou no meio de um byte (9 pulsos e um fim).
  i2c_t& b = s_i2c[i];
  sda(b, 1);
  for (int k = 0; k < 9; ++k) { scl_baixo(b); scl_alto(b); }
  i2c_fim(b);
  return i + 1;
}

static void i2c_fechar_travado(int i)
{
  if (i < 0 || i >= PINOS_MAX_I2C || !s_i2c[i].dono) { return; }
  const int pinos[2] = { s_i2c[i].sda, s_i2c[i].scl };
  s_i2c[i] = {};
  for (int g : pinos) {
    s_pino[g].uso = USO_GPIO;   // liberar_travado faz o reset do pino (e solta o Grove)
    liberar_travado(g);
  }
}

void pinos_i2c_fechar(const void* dono, int id)
{
  Trava t;
  if (i2c_de(dono, id)) { i2c_fechar_travado(id - 1); }
}

bool pinos_i2c_escrever(const void* dono, int id, uint8_t end, const uint8_t* dados, size_t n)
{
  Trava t;
  i2c_t* b = i2c_de(dono, id);
  if (!b) { return false; }
  i2c_inicio(*b);
  bool ok = i2c_byte(*b, (uint8_t)(end << 1));
  for (size_t k = 0; ok && k < n; ++k) { ok = i2c_byte(*b, dados[k]); }
  i2c_fim(*b);
  if (!ok) { erro("0x%02X nao respondeu", end); }
  return ok;
}

bool pinos_i2c_ler(const void* dono, int id, uint8_t end, int reg, uint8_t* dados, size_t n)
{
  Trava t;
  i2c_t* b = i2c_de(dono, id);
  if (!b) { return false; }
  bool ok = true;
  if (reg >= 0) {
    i2c_inicio(*b);
    ok = i2c_byte(*b, (uint8_t)(end << 1)) && i2c_byte(*b, (uint8_t)reg);
    // sem fim: o inicio abaixo e o "inicio repetido"
  }
  if (ok) {
    i2c_inicio(*b);
    ok = i2c_byte(*b, (uint8_t)((end << 1) | 1));
    for (size_t k = 0; ok && k < n; ++k) { dados[k] = i2c_le_byte(*b, k + 1 < n); }
  }
  i2c_fim(*b);
  if (!ok) { erro("0x%02X nao respondeu", end); }
  return ok;
}

int pinos_i2c_procurar(const void* dono, int id, uint8_t* achados, int max)
{
  Trava t;
  i2c_t* b = i2c_de(dono, id);
  if (!b) { return -1; }
  int n = 0;
  for (int end = 0x08; end <= 0x77 && n < max; ++end) {
    i2c_inicio(*b);
    const bool ack = i2c_byte(*b, (uint8_t)(end << 1));
    i2c_fim(*b);
    if (ack) { achados[n++] = (uint8_t)end; }
  }
  return n;
}

// ---------------------------------------------------------------------------
// SERIAL (UART2 e UART3)
// ---------------------------------------------------------------------------
static serial_t* serial_de(const void* dono, int id)
{
  if (id < 1 || id > PINOS_MAX_SERIAL || s_serial[id - 1].dono != dono) {
    erro("serial %d nao esta aberta (use pinos.serial(tx, rx, baud) antes)", id);
    return nullptr;
  }
  return &s_serial[id - 1];
}

int pinos_serial_abrir(const void* dono, int tx, int rx, uint32_t baud)
{
  if (tx < 0 && rx < 0) { erro("diga ao menos um pino (tx ou rx)"); return -1; }
  if (tx == rx) { erro("TX e RX precisam ser pinos diferentes"); return -1; }
  if (baud < 300 || baud > 2000000) { erro("velocidade de 300 a 2000000 (pedido: %u)", (unsigned)baud); return -1; }
  Trava t;
  int i = -1;
  for (int k = 0; k < PINOS_MAX_SERIAL; ++k) { if (!s_serial[k].dono) { i = k; break; } }
  if (i < 0) { erro("ja ha %d seriais abertas", PINOS_MAX_SERIAL); return -1; }
  if (tx >= 0 && !tomar_travado(dono, tx, USO_SERIAL)) { return -1; }
  if (rx >= 0 && !tomar_travado(dono, rx, USO_SERIAL)) {
    char motivo[sizeof(s_erro)];
    snprintf(motivo, sizeof(motivo), "%s", s_erro);
    if (tx >= 0) { liberar_travado(tx); }
    snprintf(s_erro, sizeof(s_erro), "%s", motivo);
    return -1;
  }
  const uart_port_t porta = PORTAS[i];
  uart_config_t uc = {};
  uc.baud_rate  = (int)baud;
  uc.data_bits  = UART_DATA_8_BITS;
  uc.parity     = UART_PARITY_DISABLE;
  uc.stop_bits  = UART_STOP_BITS_1;
  uc.flow_ctrl  = UART_HW_FLOWCTRL_DISABLE;
  uc.source_clk = UART_SCLK_DEFAULT;
  const bool ok = uart_driver_install(porta, 1024, 0, 0, nullptr, 0) == ESP_OK
               && uart_param_config(porta, &uc) == ESP_OK
               && uart_set_pin(porta, tx >= 0 ? tx : UART_PIN_NO_CHANGE, rx >= 0 ? rx : UART_PIN_NO_CHANGE,
                               UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) == ESP_OK;
  if (!ok) {
    if (uart_is_driver_installed(porta)) { uart_driver_delete(porta); }
    if (tx >= 0) { liberar_travado(tx); }
    if (rx >= 0) { liberar_travado(rx); }
    erro("a serial nao subiu");
    return -1;
  }
  if (tx >= 0) { s_pino[tx].idx = (int8_t)i; }
  if (rx >= 0) { s_pino[rx].idx = (int8_t)i; }
  s_serial[i] = { dono, tx, rx };
  segurar(true);
  ESP_LOGI(TAG, "serial %d: tx G%d rx G%d a %u", i + 1, tx, rx, (unsigned)baud);
  return i + 1;
}

static void serial_fechar_travado(int i)
{
  if (i < 0 || i >= PINOS_MAX_SERIAL || !s_serial[i].dono) { return; }
  const serial_t s = s_serial[i];
  s_serial[i] = {};
  uart_driver_delete(PORTAS[i]);
  segurar(false);
  for (int g : { s.tx, s.rx }) {
    if (g < 0) { continue; }
    s_pino[g].uso = USO_GPIO;   // liberar_travado faz o reset do pino (tira da UART) e solta o Grove
    liberar_travado(g);
  }
}

void pinos_serial_fechar(const void* dono, int id)
{
  Trava t;
  if (serial_de(dono, id)) { serial_fechar_travado(id - 1); }
}

int pinos_serial_enviar(const void* dono, int id, const void* dados, size_t n)
{
  Trava t;
  serial_t* s = serial_de(dono, id);
  if (!s) { return -1; }
  if (s->tx < 0) { erro("serial %d so recebe (aberta sem TX)", id); return -1; }
  return uart_write_bytes(PORTAS[id - 1], dados, n);
}

int pinos_serial_receber(const void* dono, int id, void* buf, size_t max)
{
  Trava t;
  if (!serial_de(dono, id)) { return -1; }
  const int n = uart_read_bytes(PORTAS[id - 1], buf, max, 0);
  return n < 0 ? 0 : n;
}

// ---------------------------------------------------------------------------
// SOLTAR
// ---------------------------------------------------------------------------
void pinos_soltar(const void* dono, int g)
{
  Trava t;
  if (g >= 0 && g < GPIO_TETO && s_pino[g].dono == dono) { liberar_travado(g); }
}

void pinos_soltar_tudo(const void* dono)
{
  if (!dono) { return; }
  Trava t;
  int n = 0;
  for (int g = 0; g < GPIO_TETO; ++g) {
    if (s_pino[g].dono == dono) { liberar_travado(g); ++n; }
  }
  if (n) { ESP_LOGI(TAG, "%d pino(s) devolvidos", n); }
}
