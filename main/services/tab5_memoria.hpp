// NIVEIS DE MEMORIA - o monitor mede, este modulo decide o nivel.
//
// Tres niveis (NORMAL, ATENCAO, CRITICO) com HISTERESE: cada um entra num
// valor e so sai noutro, mais folgado - a memoria oscilando em volta de um
// limite nao fica trocando de nivel. Os numeros ficam todos AQUI, num lugar so.
//
// A medicao que baseia os limites: o pior caso de uso normal (musica + camera
// + app Berry) deixa 168 KB de RAM interna livres e 95 KB de maior bloco
// (contando a LP RAM; so a RAM com DMA da ~31 KB a menos, e os limites
// continuam com folga - em repouso sao ~170 KB com DMA). O
// ATENCAO fica ~100 KB abaixo disso (os picos do Wi-Fi/lwIP, ~10 KB, cabem). O
// bloco do CRITICO (18 KB) fica acima da maior alocacao interna comum (pilha
// de 8 KB + TCB, buffers do Wi-Fi/TLS). Ver docs/SUPERVISOR_FUNDO.md.
//
// Quem mede e publica: so o monitor (services/tab5_monitor). Qualquer tarefa
// pode LER o nivel.
//
// REDE DE SEGURANCA - malloc que falhou: o heap avisa por um callback, que
// aqui so CONTA e anota (tamanho, tipo, tarefa). Nao muda o nivel: varias
// falhas sao esperadas (o codigo tenta um bloco grande e cai para um pequeno).
// O monitor le a anotacao, mede de verdade e so entao decide.

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

typedef enum { MEM_NORMAL = 0, MEM_ATENCAO = 1, MEM_CRITICO = 2 } mem_nivel_t;

// ---- limites (bytes) ----------------------------------------------------------
// ATENCAO: entra com QUALQUER um abaixo; volta a NORMAL so com TODOS acima da saida.
constexpr uint32_t MEM_ATENCAO_RAM_ENTRA         =  64u * 1024;
constexpr uint32_t MEM_ATENCAO_BLOCO_ENTRA       =  32u * 1024;
constexpr uint32_t MEM_ATENCAO_PSRAM_ENTRA       =   2u * 1024 * 1024;
constexpr uint32_t MEM_ATENCAO_BLOCO_PSRAM_ENTRA =   1u * 1024 * 1024;
constexpr uint32_t MEM_ATENCAO_RAM_SAI           =  80u * 1024;
constexpr uint32_t MEM_ATENCAO_BLOCO_SAI         =  40u * 1024;
constexpr uint32_t MEM_ATENCAO_PSRAM_SAI         =   3u * 1024 * 1024;
constexpr uint32_t MEM_ATENCAO_BLOCO_PSRAM_SAI   =   1536u * 1024;

// CRITICO: entra com QUALQUER um abaixo; desce para ATENCAO so com TODOS acima da saida.
constexpr uint32_t MEM_CRITICO_RAM_ENTRA         =  40u * 1024;
constexpr uint32_t MEM_CRITICO_BLOCO_ENTRA       =  18u * 1024;
constexpr uint32_t MEM_CRITICO_PSRAM_ENTRA       =   1u * 1024 * 1024;
constexpr uint32_t MEM_CRITICO_BLOCO_PSRAM_ENTRA =   512u * 1024;
constexpr uint32_t MEM_CRITICO_RAM_SAI           =  56u * 1024;
constexpr uint32_t MEM_CRITICO_BLOCO_SAI         =  26u * 1024;
constexpr uint32_t MEM_CRITICO_PSRAM_SAI         =   1536u * 1024;
constexpr uint32_t MEM_CRITICO_BLOCO_PSRAM_SAI   =   768u * 1024;

// ---- medicao -------------------------------------------------------------------
// A RAM interna conta so a que serve para DMA (MALLOC_CAP_INTERNAL|MALLOC_CAP_DMA).
// A LP RAM (~31 KB) tambem e "interna", mas nao serve para DMA, para pilha de
// tarefa comum nem para os buffers da tela/Wi-Fi: contada junto, ela escondia
// a falta de memoria (o aparelho reiniciava ao acordar com "25 KB livres" que
// eram quase todos LP RAM). Todos que decidem pelo nivel medem por AQUI.
typedef struct {
  uint32_t ram, bloco;          // RAM interna com DMA: livre e maior bloco
  uint32_t psram, bloco_psram;  // PSRAM: livre e maior bloco
} mem_medida_t;

mem_medida_t tab5_memoria_medir(void);

// Funcao pura (sem estado, sem heap): o nivel novo, dado o atual e a medicao.
// Pode subir direto de NORMAL a CRITICO; desce um degrau por vez.
mem_nivel_t tab5_memoria_avaliar(mem_nivel_t atual, uint32_t ram_livre, uint32_t ram_bloco,
                                 uint32_t psram_livre, uint32_t psram_bloco);

// Diz QUAL limite justifica o nivel 'novo' ("bloco interno 30K < 32K"). Se
// nenhum limite de entrada vale (descida), diz que voltou acima da saida.
void tab5_memoria_motivo(mem_nivel_t novo, char* out, size_t n, uint32_t ram_livre, uint32_t ram_bloco,
                         uint32_t psram_livre, uint32_t psram_bloco);

// O nivel publicado (leitura atomica, de qualquer tarefa).
mem_nivel_t tab5_memoria_nivel(void);
const char* tab5_memoria_nome(mem_nivel_t n);   // "normal" / "atencao" / "critico"

// So o monitor chama.
void tab5_memoria_publicar(mem_nivel_t n);

// ---- ganchos "solte cache" ----------------------------------------------------
// Quem guarda cache que pode ser refeito (capa da musica, buffer do Terminal...)
// registra uma funcao no boot; o supervisor do segundo plano (kernel/fundo) a
// chama quando o nivel SOBE para ATENCAO ou CRITICO.
//
// O gancho roda na tarefa da INTERFACE, dentro de fundo_manter(): tem que ser
// RAPIDO e nunca esperar nada (nem mutex longo, nem outra tarefa, nem cartao).
// Soltar o cache e liberar a memoria; refazer fica para quando precisar.
#define MEM_GANCHOS_N 8

// Registra de qualquer tarefa (no boot). false = sem lugar ou ja registrado.
bool tab5_memoria_ao_apertar(void (*fn)(void));

// Chama todos os ganchos, em ordem de registro. So a interface chama.
void tab5_memoria_apertar_todos(void);

// ---- malloc que falhou --------------------------------------------------------
#define MEM_FALHAS_N 8

typedef struct {
  uint32_t tamanho;      // bytes pedidos
  uint32_t caps;         // MALLOC_CAP_* do pedido
  char     tarefa[16];   // quem pediu ("isr" = dentro de interrupcao)
  int64_t  quando_us;    // esp_timer_get_time
} mem_falha_t;

// Registra o callback do heap. Uma vez so (o monitor chama ao iniciar).
void tab5_memoria_iniciar(void);

uint32_t tab5_memoria_falhas_total(void);                  // contador que so sobe
int      tab5_memoria_falhas(mem_falha_t* out, int max);   // as ultimas, da mais NOVA a mais antiga
bool     tab5_memoria_falhou_e_limpa(void);                // true se houve falha desde a ultima chamada
