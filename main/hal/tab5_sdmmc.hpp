// GERENTE DO CONTROLADOR SDMMC (ADR-002) - dono unico do controlador do P4.
//
// O P4 tem UM controlador SDMMC com dois slots: slot 0 = cartao SD (hal/tab5_sd),
// slot 1 = enlace SDIO com o ESP32-C6 (esp_hosted, dono hal/tab5_c6_enlace).
// O driver do IDF ja troca de slot comando a comando (repoe divisor, atraso e
// prazo); o que nao e seguro e o que NAO passa por um comando: subir e descer
// host e slot, trocar o clock, a largura, o DDR. Este modulo segura UMA trava
// curta (mutex recursivo, com heranca de prioridade) em cada uma dessas chamadas
// e em cada comando - por desvio do link (--wrap, main/CMakeLists.txt), porque o
// IDF e o esp_hosted chamam direto. Nenhuma tarefa, nenhuma fila.
//
// ORDEM DAS TRAVAS: a do dono (s_mutex do cartao, sdio_bus_lock do esp_hosted)
// primeiro, esta depois. Nunca o contrario.
//
// Quem fala com este modulo: hal/tab5_sd, hal/tab5_c6_enlace e o console de
// diagnostico. App e servico nunca.
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "esp_err.h"

#define TAB5_SDMMC_SLOT_CARTAO 0
#define TAB5_SDMMC_SLOT_C6     1
#define TAB5_SDMMC_N_SLOTS     2
#define TAB5_SDMMC_TETO_BYTES  (32 * 1024)   // teto por transacao do slot 0 (aplicado no C3)

// ---- medidas (as mesmas do passo 0, que moraram em tab5_sd.hpp) ----
// Erros por codigo, contados por slot.
typedef enum {
  TAB5_SDMMC_ERRO_PRAZO = 0,     // ESP_ERR_TIMEOUT
  TAB5_SDMMC_ERRO_CRC,           // ESP_ERR_INVALID_CRC
  TAB5_SDMMC_ERRO_RESPOSTA,      // ESP_ERR_INVALID_RESPONSE
  TAB5_SDMMC_ERRO_TAMANHO,       // ESP_ERR_INVALID_SIZE
  TAB5_SDMMC_ERRO_SEM_CARTAO,    // ESP_ERR_NOT_FOUND
  TAB5_SDMMC_ERRO_ESTADO,        // ESP_ERR_INVALID_STATE
  TAB5_SDMMC_ERRO_OUTRO,
  TAB5_SDMMC_N_ERROS
} tab5_sdmmc_erro_t;

// Por slot (0 = cartao, 1 = C6). Espera = tempo na fila da trava das transacoes;
// posse = tempo com ela na mao (o comando inteiro).
typedef struct {
  uint32_t comandos;
  uint64_t bytes;
  uint64_t espera_total_us;
  uint32_t esperas_longas;          // espera > 20 ms
  uint32_t maior_espera_us;
  char     espera_tarefa[16];       // quem esperou mais
  uint32_t maior_posse_us;
  char     posse_tarefa[16];        // quem segurou mais
  uint32_t erros[TAB5_SDMMC_N_ERROS];
  uint32_t recuperacoes;            // prazo com o controlador preso: zerado
  uint32_t prazos_sem_preso;        // prazo sem preso (so lento)
  uint32_t acima_do_teto;           // transacoes com mais de TAB5_SDMMC_TETO_BYTES
} tab5_sdmmc_slot_med_t;

typedef struct {
  uint32_t preventivos_pedidos;     // recuperar_se_preso chamado (o gerente do C6)
  uint32_t preventivos_feitos;      // ...e o controlador estava preso: recuperado
  uint32_t recusas;                 // deinit recusado: apagaria o host com o outro slot de pe
  uint32_t ressincronias;           // divisor reposto antes de um comando (ver tab5_sdmmc.cpp)
  uint32_t host_reerguido;          // init_slot achou o host caido e o subiu de novo
  const char* ultimo_motivo;        // o motivo do ultimo reinicio ("" = nenhum)
} tab5_sdmmc_geral_t;

void tab5_sdmmc_estatisticas(int slot, tab5_sdmmc_slot_med_t* out);
void tab5_sdmmc_geral(tab5_sdmmc_geral_t* out);
void tab5_sdmmc_estatisticas_zerar(void);   // so a janela; os totais do boot ficam

// ---- estado de cada slot, pela contagem PROPRIA (a do IDF e fragil) ----
typedef struct {
  bool     de_pe;        // init_slot deu certo e ainda nao houve deinit_slot
  bool     subindo;      // entre o init_slot e o primeiro set_card_clk acima de 400 kHz
  uint32_t khz;          // o ultimo clock pedido (0 = slot fora)
  int      largura;      // 1, 4 ou 8 bits
} tab5_sdmmc_estado_t;
void tab5_sdmmc_estado(int slot, tab5_sdmmc_estado_t* out);

// O cartao do slot 0 (o RCA dele), para a recuperacao mandar CMD13/CMD12.
// 0 = sem cartao. O tab5_sd chama depois de cada card_init que deu certo;
// o deinit_slot(0) zera sozinho.
void tab5_sdmmc_cartao(uint16_t rca);

// RECUPERAR: o unico caminho de reset do controlador. Zera maquina, DMA interno,
// "atualizar clock" e a fila de eventos; no slot 0 com cartao registrado, pergunta
// o estado (CMD13) e, se ele parou no meio de uma transferencia, manda o STOP (CMD12).
// Nunca repete o comando de ninguem. Avisa o ouvinte do slot (fora da trava).
// 'motivo' e texto fixo. false = o host nao estava de pe (nada feito).
bool tab5_sdmmc_recuperar(int slot, const char* motivo);

// O mesmo, so se o controlador estiver preso agora (o reset "preventivo" do gerente
// do C6). Conta pedidos e feitos.
bool tab5_sdmmc_recuperar_se_preso(int slot, const char* motivo);

// OUVINTE do dono de um slot: chamado depois de uma recuperacao daquele slot, na
// tarefa que recuperou e SEM a trava do gerente - mas possivelmente com a trava do
// proprio dono na mao (a recuperacao pode nascer dentro de um comando dele). Por
// isso: so marca algo atomico e volta. Nada de log, de trava, de esperar.
// 'cartao_respondeu': slot 0, o CMD13 voltou; slot 1, sempre true.
typedef void (*tab5_sdmmc_ouvinte_t)(int slot, bool cartao_respondeu);
bool tab5_sdmmc_ouvir(int slot, tab5_sdmmc_ouvinte_t cb);   // um por slot; false = ja havia

// Quanto tempo (ms) desde que o controlador foi mexido por OUTRO caminho que nao o
// meu slot: recuperacao de qualquer slot, ou subida/descida/clock do outro slot.
// 0 enquanto o outro slot esta "subindo" (init_slot ate o clock final). Para o dono
// saber se uma falha agora e passageira.
uint32_t tab5_sdmmc_ms_desde_perturbacao(int meu_slot);

// Prazos estourados desde o boot e a foto do ultimo (512 bytes de buffer).
uint32_t tab5_sdmmc_recuperacoes(void);
uint32_t tab5_sdmmc_prazos_sem_preso(void);
void     tab5_sdmmc_foto_texto(char* buf, size_t tam);
