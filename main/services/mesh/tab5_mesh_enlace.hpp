// A INTERFACE UNICA DE ENLACE do Mesh: o jeito como o servico conversa com o
// radio (ou com o servidor) nao depende de qual via esta em uso. O nucleo
// (tarefa, fila de envio, envios em voo) so conhece este contrato; cada via
// o implementa num arquivo seu:
//   mesh/tab5_mesh_enlace_serial.cpp   cabo Grove: UART + quadros 0x94 0xC3
//   mesh/tab5_mesh_enlace_usb.cpp      cabo USB-A: serial CDC + os mesmos quadros (mesh/mesh_quadro.hpp)
//   mesh/tab5_mesh_enlace_rede.cpp     internet (MQTT) e Bluetooth (BLE)
//
// O que passa por aqui e SEMPRE o corpo protobuf puro: ToRadio para enviar,
// FromRadio para receber. Enquadramento (o 0x94 0xC3 <tamanho> da serial) e
// coisa de dentro do enlace - o nucleo nunca o ve.
#pragma once

#include <stdint.h>
#include <stddef.h>

// O maior FromRadio que o enlace entrega: quem chama a receber() precisa de um
// buffer deste tamanho. Quadro maior que isto o enlace descarta.
#define MESH_ENLACE_QUADRO_MAX 1024

typedef struct {
  const char* nome;   // "Grove", "USB", "internet", "Bluetooth" (para o log)

  // Instala o que a via precisa (UART, tomar o Grove, ligar o BLE...). false =
  // nao deu; o enlace desfaz o que ja tinha feito e loga o motivo.
  bool   (*iniciar)(void);

  // Desmonta o que o iniciar() montou. Chamada com a tarefa do servico ja
  // parada: nada mais usa o enlace.
  void   (*parar)(void);

  // Entrega UM ToRadio (so o corpo, sem enquadramento). true = o enlace
  // ACEITOU. Nao mente: false se nao escreveu nada (o chamador marca o envio
  // como falho; true sem ter escrito faria a tela dizer "enviado" a um fio mudo).
  bool   (*enviar)(const uint8_t* corpo, size_t n);

  // Devolve UM FromRadio COMPLETO em buf (no maximo max bytes), ou 0 se nao ha
  // quadro inteiro agora. Pode ser chamada varias vezes seguidas: o que sobrar
  // de um bloco lido (o fim de um quadro e o comeco de outro, ou um quadro que
  // chega em pedacos) fica guardado no enlace para a proxima chamada.
  // espera_ms = quanto esperar por dado novo: 0 nao bloqueia (so o que ja
  // chegou); >0 espera ate esse prazo. O prazo da primeira chamada de cada
  // volta e o que da o ritmo da tarefa.
  size_t (*receber)(uint8_t* buf, size_t max, uint32_t espera_ms);

  // DA PARA ENTREGAR AGORA a mensagem para este destino (0xFFFFFFFF =
  // difusao)? Se nao, a mensagem ESPERA na fila do Tab5 em vez de ir para o nada.
  bool   (*pronto)(uint32_t para);

  // E POSSIVEL nesta via, ou nunca? false = a recusa sai agora, na tela, sem
  // esperar na fila (ex.: a internet so leva difusao).
  bool   (*pode_levar)(uint32_t para);
} mesh_enlace_t;

extern const mesh_enlace_t MESH_ENLACE_SERIAL;
extern const mesh_enlace_t MESH_ENLACE_USB;
extern const mesh_enlace_t MESH_ENLACE_INTERNET;
extern const mesh_enlace_t MESH_ENLACE_BLE;

// A via escolhida (AJUSTES_MESH_*) -> o enlace dela. Via desconhecida cai na serial.
const mesh_enlace_t* mesh_enlace_de(uint8_t via);
