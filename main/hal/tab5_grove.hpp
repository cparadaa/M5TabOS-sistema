// Descoberta do que esta plugado no Grove.
//
// O Grove do Tab5 e um so e cabe um dispositivo de cada vez. Hoje disputam:
//   - o modulo GPS (NMEA, 9600 baud)
//   - o M5 Unit C6L rodando Meshtastic (protobuf enquadrado, 115200)
// e no futuro qualquer outro. Em vez de o usuario escolher na mao qual app pode
// abrir, o sistema PERGUNTA AO FIO.
//
// Os dois falam UART, mas se denunciam de longe:
//
//   GPS         9600    linhas ASCII comecando em '$' (ex: $GPGSV,...)
//   Meshtastic  115200  frames binarios comecando em 0x94 0xC3 + tamanho
//
// A diferenca de baud e o que torna isto confiavel: no baud errado o outro
// aparece como lixo, que nao casa com assinatura nenhuma.
//
// UMA ASSIMETRIA IMPORTANTE: o GPS fala sozinho, sem ser perguntado. O
// Meshtastic em modo PROTO fica CALADO ate um cliente pedir - por isso a sonda
// dele e ativa (mandamos um ToRadio{want_config_id} e vemos se volta frame).
// Procurar so escutando encontraria o GPS e nunca o C6L.

#pragma once

#include <stddef.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

typedef enum {
  GROVE_NADA = 0,       // ninguem respondeu
  GROVE_GPS,            // modulo NMEA
  GROVE_MESHTASTIC,     // Unit C6L em modo PROTO
  GROVE_DESCONHECIDO,   // chegou byte, mas nao bate com nenhuma assinatura
} grove_tipo_t;

const char* grove_nome(grove_tipo_t t);

// ---------------------------------------------------------------------------
// POSSE DO GROVE
// ---------------------------------------------------------------------------
// O Grove tem UM par de pinos e cabe UM dispositivo. Hoje disputam o servico
// Meshtastic (services/mesh/tab5_mesh_enlace_serial) e o servico de GPS
// (hal/tab5_gps). Os dois querem a mesma UART; quem toma a posse e cada
// servico, pelas portas tab5_grove_uart_*. Apps so usam os servicos.
//
// Sem arbitro, o segundo a chegar levava "UART driver already installed" e
// falhava - foi o que aconteceu ao abrir o GPS com o Meshtastic no ar.
// Consertar isso dentro de cada servico espalharia a regra; aqui ela mora num
// lugar so.
//
// Quem toma DEVE soltar: abrir() toma a posse e fechar() solta.
// GROVE_DONO_PINOS: um app Berry usando G53/G54 como pinos (hal/tab5_pinos).
typedef enum { GROVE_DONO_NINGUEM = 0, GROVE_DONO_MESH, GROVE_DONO_GPS, GROVE_DONO_PINOS } grove_dono_t;

// Devolve false se ja houver outro dono. NAO tira de ninguem: quem chegou
// primeiro fica, e quem chegou depois precisa avisar o usuario.
bool         tab5_grove_tomar(grove_dono_t quem);
void         tab5_grove_soltar(grove_dono_t quem);
grove_dono_t tab5_grove_dono(void);
const char*  grove_dono_nome(grove_dono_t d);

// ---------------------------------------------------------------------------
// A UART DO GROVE (UART_NUM_1, RX 54 / TX 53)
// ---------------------------------------------------------------------------
// O fio e do HAL: servico e app NAO chamam uart_* nem instalam driver, so usam
// estas portas. Antes tres lugares instalavam a mesma UART cada um do seu jeito
// (sonda, GPS e Mesh); aqui a sequencia mora num lugar so.
//
// O contrato:
//   - UM DONO SO. abrir() toma a posse do Grove (tab5_grove_tomar); se outro for
//     o dono, devolve false sem mexer em nada. As demais portas so funcionam para
//     o dono e devolvem erro (-1 / 0) para qualquer outro.
//   - SONO LEVE PRESO. A UART nao recebe com o P4 em sono leve (com a tela
//     apagada o P4 dorme entre eventos e o que chega nesse intervalo se perde:
//     mensagens que nunca chegam, quadros cortados). Por isso abrir() segura o
//     recurso RECURSO_SERIAL_GROVE enquanto a porta esta aberta; `recurso` e o
//     nome usado na contagem do sono leve ("Meshtastic", "GPS"). fechar() solta.
//   - NADA DE ESCREVER EM DRIVER APAGADO. A tela, a web ou o admin podem pedir
//     um envio no instante em que o servico esta parando. Escrever numa UART cujo
//     driver acabou de ser apagado e comportamento indefinido, nao "nao enviou".
//     Escrita e fechar se excluem por uma trava do HAL: quem estiver escrevendo
//     termina, e quem vier depois recebe -1.
//   - LEITURA SEM TRAVA. Ha um leitor so, a tarefa do dono, e o dono so chama
//     fechar() DEPOIS que essa tarefa parou. Nao ha leitura concorrente com o
//     apagar do driver.

// Abre a UART: `baud`, 8N1, buffers de recepcao/envio `buf_rx`/`buf_tx`.
// Se n_eventos > 0 e `eventos` != nullptr, o driver cria a fila de eventos
// (UART_DATA, UART_FIFO_OVF...) e devolve o handle em *eventos. Em falha desfaz
// tudo (driver, fila, posse), deixa *eventos = nullptr e devolve false.
bool   tab5_grove_uart_abrir(grove_dono_t quem, const char* recurso, int baud,
                             int buf_rx, int buf_tx, int n_eventos,
                             QueueHandle_t* eventos);

// Fecha a UART. So age se `quem` for o dono. Chamar DEPOIS de parar a tarefa
// que le. A fila de eventos some junto com o driver: quem a guardou deve
// zerar o handle depois.
void   tab5_grove_uart_fechar(grove_dono_t quem, const char* recurso);

// Escreve na UART. -1 se `quem` nao for o dono ou a porta estiver fechada;
// senao, o retorno de uart_write_bytes (bytes aceitos, -1 em erro).
int    tab5_grove_uart_escrever(grove_dono_t quem, const uint8_t* d, size_t n);

// Le ate `max` bytes, esperando no maximo `espera_ms`. -1 se `quem` nao for o
// dono ou a porta estiver fechada; senao, o retorno de uart_read_bytes.
int    tab5_grove_uart_ler(grove_dono_t quem, uint8_t* buf, size_t max, uint32_t espera_ms);

// Quantos bytes ja chegaram e esperam no buffer (0 se nao for o dono).
size_t tab5_grove_uart_disponivel(grove_dono_t quem);

// Joga fora o que esta no buffer de recepcao (sentenca cortada, por exemplo).
void   tab5_grove_uart_descartar_entrada(grove_dono_t quem);

// Roda a sondagem. Bloqueia por alguns segundos (liga o trilho, espera o
// modulo subir, testa os dois baud). SO da tarefa de interface, e SO com o
// Grove livre - se um app estiver usando a UART, o resultado nao presta.
grove_tipo_t tab5_grove_detectar(void);

// Escuta um baud especifico e DESPEJA os bytes crus (hex + ASCII) no console.
//
// A contagem de bytes nao basta para diagnosticar: a sonda achou
// "GPS" num Grove onde estava o C6L, porque 209 bytes de lixo continham um '$'
// seguido de duas maiusculas. Ver o conteudo desfaz qualquer duvida - NMEA e
// texto legivel, protobuf enquadrado comeca em 94 C3, e lixo nao e nem um nem
// outro.
void tab5_grove_despejar(int baud, int ms);

// Ultimo resultado, sem sondar de novo.
grove_tipo_t tab5_grove_tipo(void);

// Ha ALGUM modulo no cabo? Leitura de nivel do pino de dados: barata o
// bastante para rodar em loop, ao contrario da sondagem. Nao diz QUEM e.
// SO vale com a porta livre - com a UART instalada o pino e do driver.
bool tab5_grove_presenca(void);

// Zera o tipo detectado, para quando o cabo esvazia.
void tab5_grove_esquecer(void);
