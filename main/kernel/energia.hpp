// GERENTE DE ENERGIA (ADR-004 fase 2) - a politica. O mecanismo e hal/tab5_power.
// Transicoes: so a tarefa ui. Pedidos e leituras: qualquer tarefa.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "tab5_modo.hpp"

// ---- transicoes (SO a tarefa ui) ----
// Muda o modo e guarda a transicao (de, para, quando, motivo). 'motivo' e copiado (31 chars).
void energia_transicao(tab5_modo_t novo, const char* motivo);

typedef struct {
  tab5_modo_t de, para;
  uint32_t    ms;          // tab5_agora_ms() da transicao (0 = nenhuma ainda)
  char        motivo[32];
} energia_transicao_t;
void energia_ultima_transicao(energia_transicao_t* out);   // qualquer tarefa

// ---- repouso pedido pelo console (a ui executa) ----
void energia_pedir_repouso_forcado(int teto_mhz);   // qualquer tarefa
int  energia_pegar_repouso_forcado(void);           // so a ui: 0 = nada pedido (zera ao ler)

// ---- pedidos (qualquer tarefa; nunca de interrupcao) ----
typedef enum {
  ENERGIA_TELA_ACESA = 0, // a tela nao apaga; pedido NOVO com a tela apagada acorda
  ENERGIA_SEM_SONO,       // proibe o sono leve (trava NO_LIGHT_SLEEP "energia_sem_sono")
  ENERGIA_RECEPTOR,       // receptor do Wi-Fi ligado (tab5_wifi_manter_acordado)
  ENERGIA_REDE,           // o Wi-Fi nao cochila (tab5_wifi_precisar)
  ENERGIA_CPU_MAX,        // clock no teto (trava CPU_FREQ_MAX "energia_cpu_max")
  ENERGIA_N
} energia_tipo_t;

#define ENERGIA_DONO_MAX     24
#define ENERGIA_PEDIDOS_MAX  32
typedef struct {
  uint8_t  tipo;                      // energia_tipo_t
  char     dono[ENERGIA_DONO_MAX];
  uint32_t desde_ms;
  uint32_t vence_ms;                  // 0 = sem prazo
} energia_pedido_t;

// Donos fixos do proprio sistema (as cascas).
#define ENERGIA_DONO_RECURSOS  "recursos"
#define ENERGIA_DONO_COCHILO   "cochilo Wi-Fi"
#define ENERGIA_DONO_TESTE     "console"
#define ENERGIA_DONO_NAVEGADOR "navegador"
#define ENERGIA_DONO_APP       "app:"         // prefixo: o dono do app e "app:<nome>"

// Pede (sim) ou solta. Por par (tipo, dono): repetir nao conta duas vezes.
// prazo_ms > 0: o pedido vence sozinho (a ui solta); pedir de novo renova o prazo.
// false = tabela cheia (log de erro).
bool energia_pedir(energia_tipo_t tipo, const char* dono, bool sim, uint32_t prazo_ms);
uint32_t energia_conta(energia_tipo_t tipo);                 // sem trava (atomico)
bool     energia_tem(energia_tipo_t tipo, const char* dono);
bool     energia_tem_prefixo(energia_tipo_t tipo, const char* prefixo);   // algum dono comeca assim?
// Solta TODOS os pedidos do tipo cujo dono comeca pelo prefixo. Devolve quantos soltou.
int      energia_soltar_prefixo(energia_tipo_t tipo, const char* prefixo);
int      energia_pedidos(energia_pedido_t* out, int max);    // foto, para o console
const char* energia_tipo_nome(energia_tipo_t t);             // "TELA_ACESA", "SEM_SONO"...
bool     energia_trava_pega(energia_tipo_t t);               // SEM_SONO/CPU_MAX: a trava do IDF esta pega?

// ---- so a ui ----
void     energia_volta(uint32_t agora);               // a cada volta: vence prazos (e o 5c)
uint32_t energia_proximo_prazo_ms(uint32_t agora);    // ate o 1o vencimento; UINT32_MAX = nenhum

// ---- POR QUE NAO DORMIU (5c) ----
// Anotado pela ui ao armar o repouso e conferido 3 s depois (em energia_volta).
// 'barrou' vazio = nada barrou. So a ui escreve; qualquer tarefa le.
void energia_anotar_sono(bool sono_leve_ligado, const char* barrou);   // so a ui
void energia_porque_nao_dormiu(char* out, size_t tam);
// Diagnostico: 2 tarefas alternando SEM_SONO 'vezes' vezes cada. true = contas certas.
bool energia_tortura(int vezes);

// ---- OUVINTES DO REPOUSO (6a) ----
// A ui avisa quem precisa saber que a tela vai apagar / acordou. Ordem fixa,
// na tabela de kernel/energia_ouvintes.cpp.
typedef enum { ENERGIA_VAI_DORMIR = 0, ENERGIA_DORMIU, ENERGIA_VAI_ACORDAR, ENERGIA_ACORDOU, ENERGIA_AVISO_N } energia_aviso_t;
// SO a ui, sem trava na mao. Chama os ouvintes na ordem da tabela.
void energia_avisar(energia_aviso_t a);
const char* energia_aviso_nome(energia_aviso_t a);
// Para o console: nome, ultimo e maior tempo (us) de cada ouvinte. Devolve quantos.
int energia_ouvintes_info(const char** nome, uint32_t* ultimo_us, uint32_t* maior_us, int max);
