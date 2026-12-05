// Registro de energia - SERVICO DO SISTEMA, nao aplicativo.
//
// POR QUE NAO E UM APP: os aplicativos aqui sao criados ao abrir e destruidos
// ao fechar. Se o registro morasse no app Energia, so haveria dado enquanto ele
// estivesse na tela - e a pergunta que ele responde ("a bateria acabou;
// quando?") exige registro CONTINUO, inclusive com a tela
// apagada e com outro app aberto. Entao ele e um servico do sistema, que liga
// no boot e nunca para - sem tarefa propria: roda de carona na tarefa
// "cartao" (tab5_sd_carona), que ja acorda a cada segundo.
//
// COMO GRAVA SEM GASTAR: cartao montado consome. Entao amostra na RAM a cada
// minuto e so DESCARREGA no cartao a cada 10 - montando, anexando e
// desmontando. O cartao fica desligado mais de 99% do tempo, e mesmo assim
// nenhuma amostra se perde.
//
// Arquivo: /sdcard/apps/Sistema/energia.csv
//   ENE,<t_s>,<V>,<mA>,<mW>,<pct>,<MHz>,<repouso>,<estado>,<app>
//
// -------------------------------------------------------------------------
// SEGUNDO ARQUIVO, NA MESMA JANELA: SAUDE DAS TAREFAS E DO HEAP
// -------------------------------------------------------------------------
// Pedido explicito: uma pasta que guarde, ao longo do tempo, quanta stack
// cada tarefa ainda tem de folga e como anda o heap - para revisar dias
// depois e perceber ANTES um consumo que so cresce, em vez de descobrir
// quando ja virou um Guru Meditation. E o mesmo raciocinio do energia.csv
// (uma curva vale mais que um numero isolado), aplicado a memoria.
//
// Escrito na MESMA descarga que o energia.csv - mesma montagem de cartao,
// mesmo intervalo, nenhuma tarefa nova. So o custo marginal de abrir mais um
// arquivo enquanto o cartao ja esta de pe.
//
// Arquivo: /sdcard/apps/Sistema/tarefas.csv
//   TASKS,<t_s>,<n_tarefas>,<heap_int_livre>,<heap_int_minimo>,<psram_livre>,<psram_minimo>
//   TASK,<t_s>,<nome>,<pilha_livre_bytes>,<core>,<prioridade>   (uma por tarefa)
//
// pilha_livre_bytes e o HIGH WATER MARK - a menor folga que aquela stack ja
// teve desde que nasceu, nao a folga agora. E o numero que importa: ele so
// cai, nunca sobe, e por isso e o que avisa "esta tarefa chegou perto" antes
// do estouro de verdade.

#pragma once

#include <stdint.h>
#include "tab5_power.hpp"   // tab5_ponto_t: o anel de 30 min da RAM

// Liga o registro (carona na tarefa "cartao"). Chamar depois do M5.begin()
// e do tab5_sd_iniciar().
void registro_iniciar(void);

// Nome do app em primeiro plano, para o sistema informar ao registro.
// Passar NULL quando estiver na tela inicial.
void registro_app_atual(const char* nome);

// Quantas amostras estao esperando na RAM, e quantas ja foram para o cartao.
// Serve para o app Energia mostrar que o registro esta vivo.
void registro_estado(int* na_ram, uint32_t* gravadas, uint32_t* falhas);

// ---- ler o dia gravado (para o app Energia desenhar) -------------------------------
// Um dia em minutos: a posicao 'm' e o minuto 'm' depois de 't0'. Quem sabe o
// formato das linhas (ENE3, acima) e o registro; o app so recebe os pontos.
#define REGISTRO_MIN_DIA 1440
typedef struct {
  uint32_t t0;                          // epoch UTC do slot 0 (0 = sem relogio)
  float    v[REGISTRO_MIN_DIA], ma[REGISTRO_MIN_DIA], temp[REGISTRO_MIN_DIA];
  int8_t   pct[REGISTRO_MIN_DIA];       // a % que o sistema mostrava (estimador), -1 = sem
  uint8_t  tem[REGISTRO_MIN_DIA];       // 0 = sem amostra, 1 = acordado, 2 = em repouso
} registro_dia_t;

// Preenche 'd' (zerado aqui) com as amostras das 24 h a partir de 'd->t0',
// lidas dos arquivos de energia do dia daquele instante e do dia de hoje.
// Monta o cartao e desmonta no fim: chamar FORA da interface
// (sistema_trabalho). false = t0 = 0 ou o cartao nao montou.
bool registro_ler_dia(registro_dia_t* d, uint32_t t0);

// ---- resumos do dia (para o app Energia desenhar) ----------------------------------
// O calculo mora aqui, no servico; o app so desenha o que recebe.

// Uma serie de pontos: n pontos, x de 0..1, os valores, e o instante 't'
// (24 H: o slot, minuto desde t0; 30 MIN: segundos antes de agora).
typedef struct {
  int     n;
  float   x[REGISTRO_MIN_DIA], v[REGISTRO_MIN_DIA], ma[REGISTRO_MIN_DIA], temp[REGISTRO_MIN_DIA];
  int8_t  pct[REGISTRO_MIN_DIA];
  uint8_t rep[REGISTRO_MIN_DIA];        // 2 = em repouso; outro = tela acesa (ou nao se sabe)
  bool    quebra[REGISTRO_MIN_DIA];     // buraco antes deste ponto: aparelho desligado
  int32_t t[REGISTRO_MIN_DIA];
} registro_pontos_t;

// Monta os pontos das 24 h a partir do dia lido do cartao ('dia', de
// registro_ler_dia) e completa com o anel da RAM ('ram', 'n_ram' pontos de
// tab5_power_historico): o registro grava em lotes, entao os minutos mais
// recentes so existem no anel (o anel nao guarda o repouso: contam como tela
// acesa). 'agora' = epoch UTC atual (0 = sem relogio: so o que veio do cartao).
// Sem 'dia' ou com dia->t0 = 0, devolve 'out' vazio (n = 0). Nao toca no cartao.
void registro_resumo_24h(const registro_dia_t* dia, const tab5_ponto_t* ram, int n_ram,
                         uint32_t agora, registro_pontos_t* out);

// Gasto de uma hora do relogio (mAh; cada ponto vale um minuto).
typedef struct { float tela, repouso, carga; int min_tela; bool tem; } registro_hora_t;

// Resumo por hora das 24 h, mais os totais da janela inteira.
typedef struct {
  registro_hora_t horas[24];   // coluna 0 = hora cheia de 23 h atras; 23 = hora corrente
  float           tot_gasto;   // mAh gastos (corrente negativa)
  float           tot_carga;   // mAh recebidos (corrente positiva)
  float           tot_wh;      // Wh gastos
  int             tot_min_tela;// minutos com a tela acesa
} registro_horas_t;

// Resume os pontos das 24 h (de registro_resumo_24h) por hora do relogio.
void registro_resumo_horas(const registro_pontos_t* p, registro_horas_t* out);
