// MONITOR DO SISTEMA - servico que mede o aparelho O TEMPO TODO.
//
// Antes, a medicao de CPU e memoria so existia com o app Tarefas aberto: a
// tarefa de amostragem nascia e morria com ele, e o que acontecesse com ele
// fechado (um pico, a memoria descendo de madrugada) nunca era visto.
//
// Agora uma tarefa de servico (prioridade 1, abaixo de tudo menos o IDLE)
// amostra a cada segundo, sem desenhar nada, e guarda:
//   - a foto atual: CPU de cada tarefa, stack livre, memoria;
//   - os PICOS com a hora em que aconteceram: maior CPU de cada tarefa e do
//     sistema, menor RAM/PSRAM livre, menor maior-bloco, menor stack;
//   - um historico de 5 minutos (CPU, RAM, PSRAM) para o grafico;
//   - EVENTOS, disparados por gatilhos pequenos (ver tab5_monitor.cpp):
//     mudanca do nivel de memoria (normal/atencao/critico, ver
//     tab5_memoria.hpp), novo minimo, queda brusca,
//     stack quase no fim, tarefa presa em CPU alta, tarefa nova ou sumida.
//
// Registro no cartao, em apps/Tarefas/:
//   eventos-AAAA-MM-DD.csv  - um evento por linha, na hora em que acontece;
//   resumo-AAAA-MM-DD.csv   - uma linha por MINUTO: pior CPU, menor RAM,
//                             menor PSRAM, menor bloco - "quando sobrou
//                             quanto de memoria" ao longo do dia.
// E cada evento tambem sai no log (tag "monitor"), que o tab5_log ja grava.
//
// O app Tarefas e so a janela: le daqui, nao mede nada.

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "tab5_mem_marco.hpp"   // tab5_mem_marco, tab5_mem_extrato (HAL)

// Era 32 - e o uxTaskGetSystemState() devolve ZERO quando ha mais tarefas que
// vagas, sem dizer nada. Com Wi-Fi + Bluetooth + Mesh o sistema passa de 32
// (so o esp_hosted cria sete), a amostra era descartada e o app Tarefas
// ficava mostrando a ultima foto boa: numeros "defasados da realidade".
#define MON_MAX_TAREFAS 64
#define MON_HIST_N      300     // 5 min a 1 amostra/s
#define MON_HIST_TAREFA_N 60    // historico de CPU por tarefa: 60 s
#define MON_EVENTOS_N   32
#define MON_NOME        16

typedef struct {
  char        nome[MON_NOME];
  UBaseType_t numero;         // xTaskNumber - identidade estavel
  UBaseType_t prioridade;
  BaseType_t  core;           // tskNO_AFFINITY = qualquer
  float       pct;            // CPU no ultimo segundo (dos dois cores)
  float       pct_pico;       // maior ja visto desde o boot (ou do zerar)
  uint32_t    pct_pico_em;    // segundos de uptime do pico
  uint32_t    pilha_livre;    // bytes - o minimo que ja sobrou (high water mark)
  uint8_t     estado;         // eTaskState: 0 rodando, 1 pronta, 2 bloqueada, 3 suspensa, 4 apagada
  bool        pilha_psram;    // a pilha mora na PSRAM (false = SRAM interna)
  uint8_t     tipo;           // dono_tipo_t (hal/tab5_donos.hpp): sistema, servico, app, fundo
  char        dono[MON_NOME]; // quem ("WiFi", "Camera", "Trilha"); vazio = sistema
} mon_tarefa_t;

typedef struct {
  uint32_t livre, total;
  uint32_t maior_bloco;       // maior alocacao possivel AGORA (fragmentacao)
  uint32_t min_livre;         // menor livre visto pelo monitor
  uint32_t min_livre_em;      // uptime em s
  uint32_t min_bloco;         // menor maior-bloco visto
  uint32_t min_bloco_em;
} mon_mem_t;

typedef struct {
  uint32_t     uptime_s;
  float        cpu;           // uso total (100 - IDLE)
  float        cpu_pico;
  uint32_t     cpu_pico_em;
  mon_mem_t    ram;           // interna
  mon_mem_t    psram;
  uint32_t     foto_us;       // duracao da ultima uxTaskGetSystemState (secao critica)
  uint32_t     foto_pior_us;  // a pior desde o boot - cresce com pilha fora da L2MEM
  uint8_t      nivel;         // mem_nivel_t (tab5_memoria.hpp): normal, atencao, critico
  int          n;
  mon_tarefa_t t[MON_MAX_TAREFAS];   // ordenadas por xTaskNumber
} mon_foto_t;

typedef struct {
  uint32_t uptime_s;
  uint32_t epoch;             // 0 = relogio ainda nao acertado
  char     texto[72];
} mon_evento_t;

// Sobe a tarefa. Chamar no boot, depois do SD e do log.
void tab5_monitor_iniciar(void);

// Quantas tarefas do esp_hosted (sdio_*, eh_*) nasceram ou morreram neste boot
// (o ciclo de sono do C6 as recria): contadas, nao logadas uma a uma.
uint32_t tab5_monitor_tarefas_do_ciclo_c6(void);

// Copia a foto atual. false = monitor ainda sem primeira amostra.
bool tab5_monitor_foto(mon_foto_t* out);

// Historico, do mais antigo ao mais novo. Devolve quantos.
int tab5_monitor_historico(float* cpu, uint32_t* ram_livre, uint32_t* psram_livre, int max);

// CPU da tarefa 'numero' (xTaskNumber) nos ultimos segundos, do mais antigo ao
// mais novo, em %. Devolve quantos (0 = nao conhecida). Se ha menos amostras que
// 'max', devolve so as que existem.
int  tab5_monitor_hist_tarefa(UBaseType_t numero, float* pct, int max);

// Zera so o pico de CPU desta tarefa.
void tab5_monitor_zerar_pico_tarefa(UBaseType_t numero);

// Eventos, do mais NOVO ao mais antigo. Devolve quantos.
int tab5_monitor_eventos(mon_evento_t* out, int max);
uint32_t tab5_monitor_total_eventos(void);   // contador que so sobe

// Pede uma amostra AGORA (acorda o laco do monitor). Com a tela apagada ele
// so amostra a cada 10 s; o app Tarefas chama isto ao abrir para nao mostrar
// foto velha. Pode chamar de qualquer tarefa (nao de ISR).
void tab5_monitor_pedir_amostra(void);

// Recomeca a contagem dos picos (os minimos de memoria tambem).
void tab5_monitor_zerar_picos(void);

// A PARTICAO DO PROGRAMA que esta rodando: 'total' = o tamanho dela, 'usado' =
// quanto o programa ocupa nela (le o cabecalho da imagem na flash; pode ser
// nullptr se so o total interessa). Qualquer um dos dois pode ser nullptr.
// false = nao achou a particao (ou a imagem nao abriu, se pediu 'usado').
bool tab5_monitor_programa(uint32_t* usado, uint32_t* total);

// EXTRATO DA RAM INTERNA (tab5_mem_marco, tab5_mem_extrato): mora no HAL, em
// tab5_mem_marco.hpp.
