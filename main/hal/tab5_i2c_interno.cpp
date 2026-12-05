#include "tab5_i2c_interno.hpp"

#include <M5Unified.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <string.h>

// Frequencia do barramento interno (a mesma do resto do projeto).
static constexpr uint32_t I2C_FREQ = 400000;

// Onde cada trilho mora: endereco do expansor e mascara do bit.
struct TrilhoHw { const char* nome; uint8_t addr; uint8_t mascara; };
static const TrilhoHw TRILHO_HW[TAB5_N_TRILHOS] = {
  { "radio",  TAB5_IOE1_ADDR, TAB5_IOE1_WLAN_PWR_EN },
  { "grove",  TAB5_IOE0_ADDR, TAB5_IOE0_GROVE_5V    },
  { "usb_a",  TAB5_IOE1_ADDR, TAB5_IOE1_USB_5V      },
  { "camera", TAB5_IOE0_ADDR, TAB5_IOE0_CAM_RST     },
};

const char* tab5_i2c_trilho_nome(tab5_trilho_t t)
{
  return (t >= 0 && t < TAB5_N_TRILHOS) ? TRILHO_HW[t].nome : "?";
}

bool tab5_i2c_ler_reg(uint8_t addr, uint8_t reg, uint8_t* valor)
{
  return M5.In_I2C.readRegister(addr, reg, valor, 1, I2C_FREQ);
}

// Spinlock das medidas: so contas e copias curtas, nunca I2C dentro dele.
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static tab5_i2c_medidas_t s_med = { };
static uint32_t s_hist[TAB5_I2C_UPDATE_BALDES] = { };   // M5.update por milissegundo
static int64_t  s_janela_inicio_us = 0;

// O nome da tarefa atual (a tarefa de interface se chama "ui").
static bool tarefa_eh_ui(char (&nome)[16])
{
  strlcpy(nome, pcTaskGetName(NULL), sizeof(nome));
  return strcmp(nome, "ui") == 0;
}

void tab5_i2c_anotar_trilho(tab5_trilho_t trilho, bool pedido)
{
  if (trilho < 0 || trilho >= TAB5_N_TRILHOS) { return; }
  const TrilhoHw& hw = TRILHO_HW[trilho];
  char nome[16];
  const bool da_ui = tarefa_eh_ui(nome);

  // A releitura fica FORA do spinlock (e uma transacao de I2C).
  uint8_t lido = 0;
  const bool leu = tab5_i2c_ler_reg(hw.addr, TAB5_IOE_REG_SAIDA, &lido);
  const bool bit = (lido & hw.mascara) != 0;

  portENTER_CRITICAL(&s_mux);
  ++s_med.trilho[trilho].chamadas;
  if (!da_ui) {
    ++s_med.trilho[trilho].fora_da_ui;
    memcpy(s_med.trilho[trilho].ultima_fora, nome, sizeof(nome));
  }
  if (!leu) {
    ++s_med.leituras_falhas;
  } else if (bit != pedido) {
    ++s_med.divergencias;
    s_med.div_trilho = trilho;
    memcpy(s_med.div_tarefa, nome, sizeof(nome));
  }
  portEXIT_CRITICAL(&s_mux);
}

void tab5_i2c_anotar_update_us(uint32_t us)
{
  uint32_t balde = us / 1000;
  if (balde >= TAB5_I2C_UPDATE_BALDES) { balde = TAB5_I2C_UPDATE_BALDES - 1; }
  portENTER_CRITICAL(&s_mux);
  ++s_med.update_n;
  s_med.update_ultimo_us = us;
  if (us > s_med.update_maior_us) { s_med.update_maior_us = us; }
  ++s_hist[balde];
  portEXIT_CRITICAL(&s_mux);
}

void tab5_i2c_medidas(tab5_i2c_medidas_t* out)
{
  if (!out) { return; }
  uint32_t hist[TAB5_I2C_UPDATE_BALDES];
  portENTER_CRITICAL(&s_mux);
  *out = s_med;
  memcpy(hist, s_hist, sizeof(hist));
  portEXIT_CRITICAL(&s_mux);

  out->janela_ms = (uint32_t)((esp_timer_get_time() - s_janela_inicio_us) / 1000);

  // p99: o primeiro balde em que a soma chega a 99% das medidas. O balde e de
  // 1 ms, entao o resultado e o limite de cima dele (aproximado, para cima).
  out->update_p99_ms = 0;
  if (out->update_n > 0) {
    const uint64_t alvo = ((uint64_t)out->update_n * 99 + 99) / 100;   // arredonda para cima
    uint64_t soma = 0;
    for (uint32_t i = 0; i < TAB5_I2C_UPDATE_BALDES; ++i) {
      soma += hist[i];
      if (soma >= alvo) { out->update_p99_ms = i + 1; break; }
    }
  }
}

void tab5_i2c_medidas_zerar(void)
{
  portENTER_CRITICAL(&s_mux);
  memset(&s_med, 0, sizeof(s_med));
  memset(s_hist, 0, sizeof(s_hist));
  s_janela_inicio_us = esp_timer_get_time();
  portEXIT_CRITICAL(&s_mux);
}

// ---------------------------------------------------------------------------
// O gerente: a trava unica do I2C interno
// ---------------------------------------------------------------------------

static SemaphoreHandle_t s_vez = nullptr;

// Estado da posse atual. So quem esta com a trava mexe nestas tres (por isso
// nao precisam de spinlock): a profundidade da recursao, quando a posse comecou
// e o motivo dela.
static int         s_profundidade = 0;
static int64_t     s_posse_ini_us = 0;
static const char* s_posse_quem   = "";

void tab5_i2c_iniciar(void)
{
  if (!s_vez) { s_vez = xSemaphoreCreateRecursiveMutex(); }
}

bool tab5_i2c_travar(const char* quem)
{
  if (!s_vez) { return false; }   // ainda nao criada: segue sem trava, como antes
  if (!quem) { quem = ""; }

  const int64_t t0 = esp_timer_get_time();
  xSemaphoreTakeRecursive(s_vez, portMAX_DELAY);
  const int64_t t1 = esp_timer_get_time();

  // Recursao: so a primeira pegada conta e comeca a medir a posse.
  if (++s_profundidade > 1) { return true; }
  s_posse_ini_us = t1;
  s_posse_quem   = quem;

  const uint32_t espera = (uint32_t)(t1 - t0);
  const char* tarefa = pcTaskGetName(NULL);
  portENTER_CRITICAL(&s_mux);
  ++s_med.vezes_pegas;
  if (espera > s_med.espera_maior_us) {
    s_med.espera_maior_us = espera;
    strlcpy(s_med.espera_tarefa, tarefa, sizeof(s_med.espera_tarefa));
    strlcpy(s_med.espera_quem, quem, sizeof(s_med.espera_quem));
  }
  portEXIT_CRITICAL(&s_mux);
  return true;
}

void tab5_i2c_soltar(void)
{
  if (!s_vez) { return; }
  if (--s_profundidade == 0) {
    // Ultima soltura: fecha a medida da posse antes de devolver a trava.
    const uint32_t posse = (uint32_t)(esp_timer_get_time() - s_posse_ini_us);
    const char* tarefa = pcTaskGetName(NULL);
    portENTER_CRITICAL(&s_mux);
    if (posse > s_med.posse_maior_us) {
      s_med.posse_maior_us = posse;
      strlcpy(s_med.posse_tarefa, tarefa, sizeof(s_med.posse_tarefa));
      strlcpy(s_med.posse_quem, s_posse_quem, sizeof(s_med.posse_quem));
    }
    portEXIT_CRITICAL(&s_mux);
  }
  xSemaphoreGiveRecursive(s_vez);
}

bool tab5_expansor_bit(uint8_t addr, uint8_t bit, bool ligar)
{
  Tab5I2cVez vez("expansor_bit");
  const uint8_t mascara = (uint8_t)(1u << bit);
  // O registrador de saida e o mesmo que o digitalWrite do M5Unified usa.
  return ligar ? M5.In_I2C.bitOn(addr, TAB5_IOE_REG_SAIDA, mascara, I2C_FREQ)
               : M5.In_I2C.bitOff(addr, TAB5_IOE_REG_SAIDA, mascara, I2C_FREQ);
}

void tab5_trilho(tab5_trilho_t t, bool ligar)
{
  if (t < 0 || t >= TAB5_N_TRILHOS) { return; }
  Tab5I2cVez vez("trilho");
  // As mesmas chamadas do M5Unified de antes (pull, depois nivel), agora atomicas.
  switch (t) {
    case TAB5_TRILHO_RADIO:  M5.getIOExpander(1).digitalWrite(0, ligar); break;   // WLAN_PWR_EN
    case TAB5_TRILHO_GROVE:  M5.Power.setExtOutput(ligar, m5::ext_PA);   break;
    case TAB5_TRILHO_USB_A:  M5.Power.setExtOutput(ligar, m5::ext_USB);  break;
    case TAB5_TRILHO_CAMERA: M5.getIOExpander(0).digitalWrite(6, ligar); break;   // CAM_RST
    default: break;
  }
  // Ainda sob a trava: a releitura nao sofre corrida, divergencia = defeito de verdade.
  tab5_i2c_anotar_trilho(t, ligar);
}
