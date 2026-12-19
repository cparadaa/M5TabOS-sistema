#pragma once
// PORTA DE USO - o HAL declara o que esta usando (camera, UART do Grove) sem
// conhecer o kernel. Quem decide o que fazer com isso (segurar o sono leve,
// suspender o DFS...) e o kernel, que liga as duas funcoes no boot
// (sistema_ligar_hal). Porta nao ligada: declarar falha e consultar da false.
#include <stdbool.h>

typedef enum {
  TAB5_USO_CAMERA = 0,    // sensor, ISP e PPA rodando
  TAB5_USO_SERIAL_GROVE,  // a UART do Grove (o no Meshtastic)
  TAB5_USO_PINOS,         // pinos do usuario com serial ou PWM ligados (hal/tab5_pinos)
} tab5_uso_t;

// 'quem' identifica quem declarou (a contagem e por nome); 'usando' = true liga, false solta.
typedef bool (*tab5_uso_declarar_fn)(tab5_uso_t u, const char* quem, bool usando);
// Este 'quem' ainda esta declarando esse uso?
typedef bool (*tab5_uso_consultar_fn)(tab5_uso_t u, const char* quem);

// O kernel liga as duas funcoes no boot.
void tab5_uso_ligar(tab5_uso_declarar_fn declarar, tab5_uso_consultar_fn consultar);

bool tab5_uso_declarar(tab5_uso_t u, const char* quem, bool usando);
bool tab5_uso_de(tab5_uso_t u, const char* quem);
