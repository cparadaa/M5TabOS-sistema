// PINOS DO USUARIO - os GPIOs que o Tab5 expoe para fora (M5-Bus atras e o
// Grove), para um app (hoje, o modulo Berry 'pinos') ligar o que quiser:
// LED, botao, sensor analogico, servo, sensor I2C, modulo serial.
//
// QUAIS PINOS: o MAPA em tab5_pinos.cpp e a fonte unica - o dono de cada um
// dos 55 GPIOs do P4 (sistema ou usuario). Hoje sobram para o usuario:
//   M5-Bus: G2 G3 G4 G5 G6 G7 G16 G17 G18 G19 G35 G45 G47 G48 G51 G52
//   Grove:  G53 G54 - so com o Grove livre (sem Mesh nem GPS); quem usa toma
//           a posse dele (GROVE_DONO_PINOS) e devolve ao soltar.
// Ficam de fora, sempre: o que o sistema usa por dentro (cartao, C6, som,
// camera, tela, toque, I2C interno, RS485, teclado em G0/G1) e G37/G38, que
// sao a UART0 do console. G35 e pino de boot (strapping): nao segure ele em
// nivel baixo ao ligar o aparelho.
//
// QUEM USA E DONO. Cada pino tem um dono (um ponteiro qualquer que identifica
// quem pediu - o app Berry). Outro dono recebe erro; o mesmo dono pode trocar o
// uso (de saida para PWM, por exemplo). pinos_soltar_tudo(dono) devolve tudo
// quando o app fecha - nada fica ligado sem dono.
//
// O QUE CADA COISA USA DO P4:
//   - analogico: ADC1 (G16..G19) e ADC2 (G51..G54), leitura unica, em mV;
//   - PWM: LEDC modo lento, canais 0..5 e timers 0..2 (o canal 7/timer 3 e a
//     luz da tela). Ate 6 pinos, com ate 3 frequencias diferentes;
//   - I2C: POR PROGRAMA nos pinos escolhidos. Os dois controladores I2C do P4
//     ja tem dono (I2C_NUM_1 o interno, I2C_NUM_0 o teclado) - ver
//     hal/tab5_teclado.hpp. Ate 2 barramentos, 10 a 400 kHz;
//   - serial: UART2 e UART3 (UART0 e o console, UART1 o Grove). Ate 2.
// Serial ou PWM ligados seguram o sono leve (TAB5_USO_PINOS): no sono leve a
// UART perde bytes e o PWM para.
//
// ERROS: as funcoes devolvem false / -1 e deixam o motivo, em portugues, em
// pinos_erro() (ex.: "G5 esta em uso por outro app").
//
// Chamar de UMA tarefa por vez (o Berry); uma trava protege a tabela de donos.
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define PINOS_MAX_I2C     2
#define PINOS_MAX_SERIAL  2

typedef enum {
  PINO_ENTRADA = 0,
  PINO_ENTRADA_CIMA,    // com resistor interno puxando para 3,3 V (botao ligado ao GND)
  PINO_ENTRADA_BAIXO,   // com resistor interno puxando para o GND
  PINO_SAIDA,
} pino_modo_t;

// O motivo do ultimo erro ("" = nenhum).
const char* pinos_erro(void);

// Este GPIO esta na lista dos pinos do usuario?
bool pinos_permitido(int g);
// A lista (em ordem). Devolve quantos copiou.
int  pinos_lista(int* out, int max);

// O MAPA, para mostrar (console 'pinos'). Os nomes sao N_ (passe por tr()).
int         pinos_total(void);       // 55: G0..G54
const char* pinos_sistema(int g);    // quem do sistema usa o pino; nullptr = ninguem
const char* pinos_uso(int g);        // o que o app faz nele agora; nullptr = nada

// GPIO simples.
bool pinos_modo(const void* dono, int g, pino_modo_t modo);
bool pinos_escrever(const void* dono, int g, int nivel);   // so em PINO_SAIDA
int  pinos_ler(const void* dono, int g);                    // 0/1; -1 = erro

// Tensao no pino, em milivolts (0 a ~3100). false = pino sem ADC ou erro.
bool pinos_analogico(const void* dono, int g, int* mv);

// PWM: 'hz' de 1 a 40000; 'porcento' de 0 a 100 (fracao vale: 7.5 para servo).
bool pinos_pwm(const void* dono, int g, uint32_t hz, float porcento);

// Devolve um pino (volta a entrada sem nada ligado). Se ele fazia parte de um
// I2C ou de uma serial, ela fecha inteira.
void pinos_soltar(const void* dono, int g);
// Devolve tudo deste dono (o app fechou).
void pinos_soltar_tudo(const void* dono);

// I2C por programa. Devolve o numero do barramento (1..PINOS_MAX_I2C) ou -1.
int  pinos_i2c_abrir(const void* dono, int sda, int scl, uint32_t hz);
void pinos_i2c_fechar(const void* dono, int id);
// Escreve 'n' bytes no endereco (7 bits). false = ninguem respondeu (NACK).
bool pinos_i2c_escrever(const void* dono, int id, uint8_t end, const uint8_t* dados, size_t n);
// Le 'n' bytes. Com 'reg' >= 0, escreve o registro antes (inicio repetido) -
// o jeito comum de ler um registro de sensor.
bool pinos_i2c_ler(const void* dono, int id, uint8_t end, int reg, uint8_t* dados, size_t n);
// Quem responde no barramento (enderecos 0x08..0x77). Devolve quantos achou.
int  pinos_i2c_procurar(const void* dono, int id, uint8_t* achados, int max);

// Serial (UART). 'rx' ou 'tx' = -1 quando so um lado e usado. Devolve 1..2 ou -1.
int  pinos_serial_abrir(const void* dono, int tx, int rx, uint32_t baud);
void pinos_serial_fechar(const void* dono, int id);
int  pinos_serial_enviar(const void* dono, int id, const void* dados, size_t n);   // -1 = erro
// O que ja chegou, sem esperar (0 = nada). -1 = erro.
int  pinos_serial_receber(const void* dono, int id, void* buf, size_t max);
