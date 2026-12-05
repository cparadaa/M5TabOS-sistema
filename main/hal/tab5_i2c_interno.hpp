// I2C INTERNO (I2C_NUM_1, G32/G31) - medidas dos expansores (ADR-003, item 0).
//
// Este modulo e o GERENTE do I2C interno (ADR-003): toda escrita nos expansores
// passa por aqui, sob uma trava unica (s_vez), e ele MEDE o que acontece, para
// responder com numeros: "alguem fora da tarefa ui mexe nos trilhos dos
// expansores, e essas mudancas se desfazem umas as outras?".
//
// REGRA DA TRAVA FOLHA: com a trava na mao, NADA de ESP_LOG (o log pode ir
// para o cartao), nada de vTaskDelay e nada de outra trava do projeto.
// Logs e esperas ficam DEPOIS de soltar.
//
// Os dois expansores PI4IOE5V6408 do Tab5 (mapa conferido em
// Power_Class.cpp, ramo board_M5Tab5, e na tabela de hal/tab5_power.cpp):
//   0x43 "IOE0": bit1 SPK_EN (amplificador), bit2 GROVE_5V, bit4 LCD_RST,
//                bit5 TP_RST (toque), bit6 CAM_RST
//   0x44 "IOE1": bit0 WLAN_PWR_EN (energia do C6), bit3 USB_5V
// Todos no registrador de saida 0x05.
//
// Quem fala com este modulo: hal/tab5_power (ganchos), kernel/core (tempo do
// M5.update) e o console ('i2c medidas|trilhos|tortura'). App e servico nunca.
#pragma once

#include <stdint.h>
#include <stdbool.h>

// ---- enderecos, registradores e bits ----
#define TAB5_IOE0_ADDR        0x43
#define TAB5_IOE1_ADDR        0x44
#define TAB5_IOE_REG_SAIDA    0x05   // o registrador de saida: o que os trilhos escrevem

// Expansor 0x43
#define TAB5_IOE0_SPK_EN      (1 << 1)
#define TAB5_IOE0_GROVE_5V    (1 << 2)
#define TAB5_IOE0_LCD_RST     (1 << 4)
#define TAB5_IOE0_TP_RST      (1 << 5)
#define TAB5_IOE0_CAM_RST     (1 << 6)
// Expansor 0x44
#define TAB5_IOE1_WLAN_PWR_EN (1 << 0)
#define TAB5_IOE1_USB_5V      (1 << 3)

// Os trilhos que as funcoes tab5_power_* mexem.
typedef enum {
  TAB5_TRILHO_RADIO = 0,   // 0x44 bit0
  TAB5_TRILHO_GROVE,       // 0x43 bit2
  TAB5_TRILHO_USB_A,       // 0x44 bit3
  TAB5_TRILHO_CAMERA,      // 0x43 bit6
  TAB5_N_TRILHOS
} tab5_trilho_t;

const char* tab5_i2c_trilho_nome(tab5_trilho_t t);

// Le UM registrador de um expansor, com a API que diz se falhou (o
// readRegister8 do M5Unified devolve 0 na falha e engana). false = falhou.
bool tab5_i2c_ler_reg(uint8_t addr, uint8_t reg, uint8_t* valor);

// ---- medidas ----
#define TAB5_I2C_UPDATE_BALDES 64   // histograma do M5.update: 1 ms por balde, 0..63 ms

typedef struct {
  uint32_t janela_ms;                       // ha quanto tempo a janela comecou
  struct {
    uint32_t chamadas;                      // vezes que tab5_power_<trilho> foi chamada
    uint32_t fora_da_ui;                    // ...das quais em outra tarefa que nao a "ui"
    char     ultima_fora[16];               // nome da ultima tarefa de fora ("" = nenhuma)
  } trilho[TAB5_N_TRILHOS];
  uint32_t divergencias;                    // releitura do 0x05 com o bit diferente do pedido
  int      div_trilho;                      // o trilho da ultima divergencia (valido se divergencias > 0)
  char     div_tarefa[16];                  // a tarefa da ultima divergencia
  uint32_t leituras_falhas;                 // releituras que o I2C devolveu com erro
  uint32_t update_n;                        // M5.update() medidos
  uint32_t update_ultimo_us;
  uint32_t update_maior_us;
  uint32_t update_p99_ms;                   // aproximado: limite de cima do balde do p99
  // A trava do gerente (s_vez):
  uint32_t vezes_pegas;                     // quantas vezes foi pega (so a posse de fora, sem recursao)
  uint32_t espera_maior_us;                 // a maior espera para conseguir a trava
  char     espera_tarefa[16];               // a tarefa que mais esperou
  char     espera_quem[16];                 // ...e o motivo ('quem' passado ao travar)
  uint32_t posse_maior_us;                  // o maior tempo com a trava na mao
  char     posse_tarefa[16];                // a tarefa que ficou mais tempo com ela
  char     posse_quem[16];                  // ...e o motivo
} tab5_i2c_medidas_t;

// Gancho dos tab5_power_*: chamar DEPOIS da escrita. Conta a chamada (e de qual
// tarefa veio), relê o 0x05 do expansor e compara o bit com o 'pedido'.
void tab5_i2c_anotar_trilho(tab5_trilho_t trilho, bool pedido);

// Gancho da tarefa ui: quanto durou um M5.update(), em microssegundos.
void tab5_i2c_anotar_update_us(uint32_t us);

void tab5_i2c_medidas(tab5_i2c_medidas_t* out);
void tab5_i2c_medidas_zerar(void);   // abre uma janela nova

// ---- o gerente: trava unica e escritas nos expansores ----

// Cria a trava. Chamar no comecinho do app_main, antes de qualquer tarefa e
// antes do tab5_power_config. Se ainda nao existir quando alguem pedir, as
// funcoes seguem sem trava (como era antes do gerente).
void tab5_i2c_iniciar(void);

// Pega / solta a trava (recursiva: a mesma tarefa pode pegar de novo).
// 'quem' e um texto curto e fixo (literal) que diz o motivo; aparece nas medidas.
// travar devolve false se a trava ainda nao existe (entao nao ha o que soltar).
bool tab5_i2c_travar(const char* quem);
void tab5_i2c_soltar(void);

// Pega a trava no construtor e solta no destrutor.
class Tab5I2cVez {
 public:
  explicit Tab5I2cVez(const char* quem) : m_pegou(tab5_i2c_travar(quem)) { }
  ~Tab5I2cVez() { if (m_pegou) { tab5_i2c_soltar(); } }
  Tab5I2cVez(const Tab5I2cVez&) = delete;
  Tab5I2cVez& operator=(const Tab5I2cVez&) = delete;
 private:
  const bool m_pegou;
};

// Liga/desliga UM bit do registrador de saida (0x05) de um expansor, sob a
// trava. 'bit' e o numero (0..7). false = o I2C falhou.
bool tab5_expansor_bit(uint8_t addr, uint8_t bit, bool ligar);

// Liga/desliga um trilho, sob a trava, e anota/confere o resultado.
// A sequencia e a do M5Unified (Power_Class setExtOutput / digitalWrite),
// so que atomica em relacao a quem usa o gerente.
void tab5_trilho(tab5_trilho_t t, bool ligar);
