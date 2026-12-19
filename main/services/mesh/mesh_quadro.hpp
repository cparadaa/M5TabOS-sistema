// O ENQUADRAMENTO DA SERIAL DO MESHTASTIC: 0x94 0xC3 <tamanho, 2 bytes big-endian> <corpo>.
// Codigo PURO (sem ESP-IDF): e usado pelo enlace do cabo Grove e pelo da USB-A
// (mesh/tab5_mesh_enlace_serial.cpp e tab5_mesh_enlace_usb.cpp) e testado no
// Mac (testes/rodar_mesh_quadro.sh).
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "tab5_mesh_enlace.hpp"   // MESH_ENLACE_QUADRO_MAX

// A MAQUINA DE QUADROS. Fica fora da tarefa porque o quadro pode chegar em
// pedacos (varias leituras) e porque um bloco lido pode trazer o fim de um
// quadro e o comeco de outro.
typedef struct {
  int      estado;       // 0=procura 0x94  1=viu 0x94  2=tamanho  3=corpo
  size_t   usado;        // bytes do corpo ja guardados (apos fechar: o tamanho do quadro)
  size_t   falta;
  uint8_t  tam_hi;
  uint8_t  corpo[MESH_ENLACE_QUADRO_MAX];
  uint32_t fora;         // bytes fora de quadro (lixo de linha, texto de log do no)
  uint32_t grandes;      // quadros descartados por nao caberem
} mesh_quadro_t;

// Recomeca do zero (a cada subida do servico). Os contadores tambem zeram.
static inline void mesh_quadro_zerar(mesh_quadro_t* q)
{
  q->estado = 0; q->usado = 0; q->falta = 0; q->tam_hi = 0;
  q->fora = 0; q->grandes = 0;
}

// Um byte para a maquina. true = fechou um quadro (em q->corpo, q->usado bytes).
static inline bool mesh_quadro_alimentar(mesh_quadro_t* q, uint8_t b)
{
  switch (q->estado) {
    case 0: if (b == 0x94) { q->estado = 1; } else { ++q->fora; } break;
    case 1: q->estado = (b == 0xC3) ? 2 : (b == 0x94 ? 1 : 0); break;
    case 2: q->tam_hi = b; q->estado = 3; break;
    case 3:
      q->falta = ((size_t)q->tam_hi << 8) | b;
      q->usado = 0;
      if (q->falta == 0) { q->estado = 0; }
      else if (q->falta > sizeof(q->corpo)) {
        // PULA O CORPO, nao volta a procurar cabecalho dentro dele.
        //
        // Voltando ao estado 0 a maquina passava a varrer os proprios bytes
        // do frame descartado atras de 0x94 0xC3 - e essa dupla aparece por
        // acaso em dado binario. Encontrando uma, ela lia um "tamanho" que e
        // lixo e engolia o frame BOM que vinha depois. Uma mensagem some, e
        // nada no log diz por que.
        ++q->grandes;
        q->estado = 5;
      }
      else { q->estado = 4; }
      break;
    case 5:                      // engolindo um frame grande demais
      if (--q->falta == 0) { q->estado = 0; }
      break;
    case 4:
      q->corpo[q->usado++] = b;
      if (q->usado >= q->falta) { q->estado = 0; return true; }
      break;
  }
  return false;
}

// Alimenta com bloco[*pos..n) ate fechar UM quadro e o copia em buf; *pos
// avanca so ate ai (o resto do bloco espera a proxima chamada). Devolve o
// tamanho do quadro, ou 0 se ainda nao fechou nenhum. Quadro que nao cabe em
// 'max' e descartado inteiro (meio quadro seria lido como lixo).
static inline size_t mesh_quadro_extrair(mesh_quadro_t* q, const uint8_t* bloco, size_t n, size_t* pos,
                                         uint8_t* buf, size_t max)
{
  while (*pos < n) {
    if (mesh_quadro_alimentar(q, bloco[(*pos)++])) {
      if (q->usado > max) { ++q->grandes; return 0; }
      memcpy(buf, q->corpo, q->usado);
      return q->usado;
    }
  }
  return 0;
}

// O cabecalho de um quadro de n bytes de corpo (n <= 65535).
static inline void mesh_quadro_cabecalho(size_t n, uint8_t cab[4])
{
  cab[0] = 0x94; cab[1] = 0xC3; cab[2] = (uint8_t)(n >> 8); cab[3] = (uint8_t)(n & 0xFF);
}
