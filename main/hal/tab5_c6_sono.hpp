// O C6 DORMINDO COM O WI-FI ASSOCIADO - o lado do P4.
//
// Com o enlace SDIO de pe o C6 nao pode entrar em light sleep, e o Wi-Fi
// conectado custa ~30 mA na bateria com a tela apagada. O firmware do C6
// (c6/, a partir do c6-5) sabe dormir associado: o P4 avisa (POWER_SAVE_ON
// pela interrupcao do SDIO), os dois lados desmontam o enlace, e o C6 dorme
// ouvindo o roteador de tempos em tempos.
//
// VOLTAR, DOS DOIS LADOS:
//   - o C6 tem algo para o P4 (uma mensagem do MQTT, um ESP-NOW): ele remonta
//     o escravo e pulsa o IO2, que chega aqui no G14;
//   - o P4 precisa da rede (tela acesa, keepalive): nao ha fio para o C6, entao
//     o P4 baixa a linha CMD do SDIO (G13) por 2 ms - parada, ela e o despertar
//     do C6 - e espera o mesmo pulso no G14.
// Nos dois casos o P4 remonta o lado dele SEM resetar o C6 (o reset derrubaria
// a associacao): o esp_hosted so faz isso quando acha que o host voltou de um
// deep sleep, e a remontagem aqui o convence disso por um desvio no link
// (__wrap_eh_host_port_wakeup_reason_get, main/CMakeLists.txt).
//
// SOB AJUSTE: o modo automatico (abaixo) e desligado de fabrica; o console
// tem 'c6 sono auto ligar|desligar' e os comandos manuais da prova.
// Com o enlace desmontado, o que o P4 manda pela rede e descartado. O
// Bluetooth ligado segura uma referencia do enlace e impede o sono (a pilha
// NimBLE do P4 fala com o C6 pelo mesmo enlace).
//
// De qualquer tarefa com a pilha na RAM interna, menos a de interface (dormir e acordar
// levam centenas de ms).
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "tab5_c6.h"   // c6_info_t

typedef enum {
  TAB5_C6_SONO_ACORDADO = 0,   // enlace de pe (o normal)
  TAB5_C6_SONO_DORMINDO,       // enlace desmontado, o C6 pode dormir
  TAB5_C6_SONO_FALHOU,         // sem enlace (FALHOU ou ainda nao subiu): o Wi-Fi sobe a pilha de novo sozinho
  TAB5_C6_SONO_MUDANDO,        // o gerente esta no meio de um pedido (subindo ou descendo)
} tab5_c6_sono_t;

typedef struct {
  tab5_c6_sono_t estado;
  uint32_t entradas;           // vezes que o enlace foi desmontado
  uint32_t pelo_p4;            // vezes que o P4 o trouxe de volta (CMD)
  uint32_t pelo_c6;            // vezes que o C6 chamou (trafego para o P4)
  uint32_t falhas;             // enlaces perdidos num ACORDAR que desistiu (pelo aviso PERDIDO)
  uint32_t ultimo_religar_ms;  // quanto levou a ultima remontagem (so no gerente, sem a espera na fila)
  uint32_t dormindo_ms;        // tempo somado com o enlace desmontado
} tab5_c6_sono_estado_t;

// Desmonta o enlace e deixa o C6 dormir (pelo gerente do enlace; so um dormir de cada vez). false = nao
// deu, e 'motivo' diz por que (sem enlace, Bluetooth ligado, firmware do C6 sem a funcao...).
// Chamado daqui, o dormir nao espera os 5 s de enlace de pe: so o modo automatico os respeita.
bool tab5_c6_sono_dormir(char* motivo, size_t tam);

// Traz o enlace de volta, pedindo o ACORDAR ao gerente e esperando por ate 30 s (o console; o
// restante do sistema pede sem esperar). Se o enlace nao esta desmontado, devolve se esta de pe.
// false = nao voltou.
bool tab5_c6_sono_acordar(void);

// SO PARA TESTE ('c6 teste falhar'): o proximo ACORDAR segura o C6 em reset
// (mudo de verdade), para exercitar a falha da montagem, a nova tentativa e o
// deinit sem INIT. Solta o reset ao desistir. Vale uma vez.
void tab5_c6_sono_teste_falhar(void);

// Conta como USO do enlace (adia o sono automatico). Para quem fala com o C6
// por fora do trafego de rede, como as visitas do ESP-NOW a outros canais.
void tab5_c6_sono_uso(void);

// O MODO AUTOMATICO (ajustes_c6_sono): o enlace desmonta sozinho com a tela
// apagada e quieto por 3 s, e volta com a tela acesa, com trafego do C6 ou com
// o P4 transmitindo. iniciar(automatico): no boot, com o valor do ajuste; sobe
// a tarefa se estiver ligado.
void tab5_c6_sono_iniciar(bool automatico);
// So muda o modo; gravar a preferencia (ajustes_definir_c6_sono) e de quem chama.
void tab5_c6_sono_automatico(bool ligar);

// A consulta ao C6 (o INFO diz se ele sabe dormir) e do servico de farejo, que
// e do kernel: ele liga a funcao no boot (sistema_ligar_hal).
typedef bool (*tab5_c6_sono_info_fn)(c6_info_t* out, uint32_t espera_ms);
void tab5_c6_sono_definir_info(tab5_c6_sono_info_fn fn);
void tab5_c6_sono_estado(tab5_c6_sono_estado_t* out);
// O que o P4 mandou desde o boot, por tipo e porta ("TCP:443=12 UDP:5353=40 ..."):
// quem impede o enlace de ficar quieto para o C6 dormir.
void tab5_c6_sono_tx_tipos(char* out, size_t tam);
// A ultima condicao que impediu o sono automatico do C6 (texto fixo).
const char* tab5_c6_sono_bloqueio(void);
// Quem pediu o ultimo acordar do enlace: a tarefa, o caminho (pacote com
// tipo/porta, consulta ao C6 com o numero do RPC, ou a saida do repouso),
// ha quanto tempo e quantos pedidos desde o boot.
void tab5_c6_sono_ultimo_pedido(char* out, size_t tam);
// Quantos ARP gratuitos (o anuncio de 60 s do lwIP) foram descartados com o
// enlace dormindo, em vez de acorda-lo.
uint32_t tab5_c6_sono_garp_descartados(void);
// Aviso do gerente de energia: o repouso vai mudar (acordando = a tela vai
// acender). Acorda o enlace se preciso e a tarefa c6sono; nao bloqueia.
void tab5_c6_sono_cutucar(bool acordando);
