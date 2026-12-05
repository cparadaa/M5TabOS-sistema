// RADIO DO C6 - os extras 802.15.4 e FTM, pelo canal peer_data do esp_hosted.
//
// Manda o pedido (C6_MSG_HOST_RADIO: liga/desliga cada extra) e conta o que
// volta (C6_MSG_154 e C6_MSG_FTM). Os contadores sao escritos na tarefa de
// eventos do esp_hosted e lidos por quem pergunta: sem trava.
//
// DONO UNICO DAS MENSAGENS. O peer_data guarda UM ouvinte por msg_id, e
// registrar de novo SUBSTITUI o anterior. Este servico e o dono de C6_MSG_154 e
// C6_MSG_FTM; o C6_MSG_CSI e do tab5_csi.
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "tab5_c6.h"

// Confere que ha o C6 nosso com o enlace de pe e registra os ouvintes (uma vez
// so). false = sem C6 nosso no ar.
bool tab5_radio_c6_preparar(void);

// Manda um pedido ao C6: 'sub' e o C6_RX_* e 'cfg' a configuracao dele
// (ate 16 bytes: c6_154_cfg_t, c6_ftm_cfg_t).
void tab5_radio_c6_mandar(uint8_t sub, const void* cfg, size_t n);

typedef struct {
  uint32_t       rx_154;    // pacotes 802.15.4 recebidos
  uint32_t       rx_ftm;    // relatorios FTM recebidos
  int            rssi;      // do ultimo pacote 802.15.4
  int            canal;     //   "
  int            len;       //   "
  c6_ftm_rep_t   ftm;       // o ultimo relatorio FTM
} tab5_radio_c6_estado_t;

void tab5_radio_c6_estado(tab5_radio_c6_estado_t* out);

// Quanto o ESP-NOW deixa o radio do C6 acordado: a cada 'intervalo_ms', uma
// janela de 'janela_ms'. true = o pedido saiu.
bool tab5_radio_c6_espnow_janela(uint16_t intervalo_ms, uint16_t janela_ms);

// Quem impede o light sleep do C6: a tabela de travas de PM dele, pelo enlace
// (C6_AJ_PM -> C6_MSG_PM). Espera ate 'espera_ms'. Devolve o texto (valido ate a
// proxima chamada) ou nullptr se o C6 nao respondeu (firmware antigo?).
const char* tab5_radio_c6_travas(uint32_t espera_ms);
