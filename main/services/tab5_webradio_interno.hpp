// O que os arquivos do radio online compartilham: constantes, o estado e as
// funcoes que cruzam arquivos. So para eles: quem usa o servico inclui
// tab5_webradio.hpp.
//
// O servico foi partido por assunto:
//   tab5_webradio.cpp        estado, pedidos, laco de reproducao, parte de fundo
//   tab5_webradio_anel.cpp   o anel de bytes entre a rede e o decodificador
//   tab5_webradio_rede.cpp   a tarefa de rede: HTTP, redirecionamento, ICY, reconexao
//   tab5_webradio_decod.cpp  detecta MP3/AAC e decodifica um bloco de PCM
//   tab5_webradio_catalogo.cpp   busca no Radio Browser e o clique de "tocou"
//   tab5_webradio_favoritas.cpp  favoritas e ultima estacao, no cartao
//
// Todos os .cpp acima estao no linker.lf (m5tabos_extram_bss): ao criar um
// arquivo novo do radio, acrescente a linha dele la.
//
// QUEM FAZ O QUE (nenhum buffer e dividido sem dono):
//   - cada conexao e uma SESSAO (tab5_webradio_rede.cpp): tem a PROPRIA tarefa
//     de rede, o PROPRIO anel de bytes e o proprio canal de resultados (erro,
//     titulo, nome, reconexoes). A sessao tem dois donos contados: o laco e a
//     tarefa de rede; quem solta por ultimo libera tudo;
//   - a tarefa de rede escreve no anel da sessao dela (produtor unico);
//   - o LACO le do anel da sessao ATUAL, decodifica e toca (consumidor unico);
//   - trocar de estacao, pausar ou parar = marcar o "parar" da sessao e
//     ESQUECE-LA: a tarefa velha vira ZUMBI (termina sozinha, com a abertura
//     ou a leitura que estiver em curso, e solta o que e dela). NINGUEM ESPERA
//     por ela, e ela nunca escreve no estado publico: o laco so le os
//     resultados da sessao atual.
#pragma once

#include "tab5_webradio.hpp"
#include "tab5_mutex.hpp"
#include "fundo.h"

#include <atomic>
#include <stddef.h>
#include <stdint.h>

// ---------------------------------------------------------------------------
// CONSTANTES
// ---------------------------------------------------------------------------
// O anel: ~16 s a 128 kbps. Potencia de dois (o indice e um "e" de bits).
#define WR_ANEL_BYTES     (256 * 1024)
// A janela do decodificador: o que ele tem pela frente (copiada do anel).
#define WR_JANELA_BYTES   (16 * 1024)
// Um bloco de PCM: 16 quadros de MP3 (~0,4 s a 44,1 kHz). Tres em rodizio, como a Musica.
#define WR_BLOCO_QUADROS  (1152 * 16)
#define WR_BLOCOS         3
// Sem icy-br e sem o bitrate do MP3, conta como 128 kbps.
#define WR_KBPS_PADRAO    128

// O nome da parte de fundo e de quem declara os recursos.
#define WR_NOME           "Rádio"

// ---------------------------------------------------------------------------
// ESTADO (tab5_webradio.cpp)
// ---------------------------------------------------------------------------
// A trava protege g_wr_est, a estacao pedida e os resultados de cada sessao de
// rede. Seguravel so por copias curtas.
extern Trava                   g_wr_trava;
extern tab5_webradio_estado_t  g_wr_est;
extern std::atomic<uint32_t>   g_wr_versao;       // ++ a cada mudanca do estado
extern const fundo_def_t       g_fundo_webradio;

// ---------------------------------------------------------------------------
// ANEL (tab5_webradio_anel.cpp)
// ---------------------------------------------------------------------------
// Um por sessao (256 KB na PSRAM). Um produtor (a rede), um consumidor (o
// laco), sem trava: dois contadores que so crescem (escrito, lido). Nunca e
// zerado: a conexao nova ganha um anel novo. Quem o libera e o ultimo dono
// da sessao.
typedef struct wr_anel_t wr_anel_t;

wr_anel_t* wr_anel_criar(void);                  // nullptr = sem PSRAM
void   wr_anel_liberar(wr_anel_t* a);
size_t wr_anel_livre(const wr_anel_t* a);        // bytes que cabem agora
size_t wr_anel_ocupado(const wr_anel_t* a);      // bytes que ha para ler
size_t wr_anel_escrever(wr_anel_t* a, const uint8_t* dados, size_t n);   // so a rede; devolve quantos coube
size_t wr_anel_ler(wr_anel_t* a, uint8_t* dest, size_t n);               // so o laco; devolve quantos leu

// ---------------------------------------------------------------------------
// REDE (tab5_webradio_rede.cpp)
// ---------------------------------------------------------------------------
typedef enum {
  WR_FMT_NADA = 0,
  WR_FMT_MP3,
  WR_FMT_AAC,
} wr_formato_t;

typedef enum {
  WR_REDE_CONECTANDO,  // abrindo a conexao (a primeira, ou depois de uma queda)
  WR_REDE_LENDO,       // os bytes estao chegando
  WR_REDE_ESPERANDO,   // caiu: espera para reconectar (ou sem Wi-Fi)
  WR_REDE_ERRO,        // desistiu (o motivo esta nos resultados da sessao); a tarefa ja saiu ou esta saindo
  WR_REDE_PARADA,      // a tarefa saiu porque mandaram parar
} wr_rede_fase_t;

// A sessao de uma conexao (opaca). O laco guarda UMA (a atual).
typedef struct wr_sessao_t wr_sessao_t;

// So http:// ou https://, 1..511 bytes, com host, sem espaco nem controle.
bool wr_url_valida(const char* url);
// Ha RAM interna para abrir uma conexao TLS agora? (maior bloco e nivel). A
// rede da estacao e o catalogo conferem antes de conectar.
bool wr_memoria_ok(void);

// Cria a sessao (anel, resultados) e sobe a tarefa de rede (pilha na PSRAM)
// para esta URL. O chamador fica com um dono. nullptr = nao subiu (sem memoria).
wr_sessao_t* wr_rede_iniciar(const char* url);
// Marca o "parar" da sessao e larga o dono do laco. Nao espera: a tarefa vira
// zumbi e termina sozinha. Depois disto o laco nao pode mais usar a sessao
// (nem o anel dela).
void wr_rede_esquecer(wr_sessao_t* s);
// Quantas tarefas de rede ainda vivem (as zumbis seguram anel e pilha).
int  wr_rede_vivas(void);

wr_anel_t*     wr_rede_anel(const wr_sessao_t* s);
wr_rede_fase_t wr_rede_fase(const wr_sessao_t* s);
wr_formato_t   wr_rede_formato_dica(const wr_sessao_t* s);   // pelo Content-Type; WR_FMT_NADA = nao disse
uint16_t       wr_rede_icy_br(const wr_sessao_t* s);         // icy-br; 0 = nao disse

// O que a rede da sessao reportou desde a ultima chamada (erro, titulo, nome da
// estacao pelo icy-name, reconexoes). false = nada mudou. Os textos saem
// limpos e terminados em NUL; o laco e quem os leva ao estado publico.
typedef struct {
  char     erro[64];
  char     titulo[64];
  char     nome[WEBRADIO_NOME];
  uint32_t reconexoes;
} wr_novidades_t;
bool wr_rede_novidades(wr_sessao_t* s, wr_novidades_t* out);

// ---------------------------------------------------------------------------
// CATALOGO (tab5_webradio_catalogo.cpp)
// ---------------------------------------------------------------------------
// uuid do Radio Browser: 36 bytes, hex e hifens nas posicoes 8, 13, 18 e 23.
bool wr_uuid_valido(const char* uuid);
// Copia texto de fora (JSON, arquivo) para 'out' (cap bytes com o NUL): controles
// viram espaco, bytes que nao sao UTF-8 valido saem, o corte nunca parte um
// caractere ao meio e os espacos das pontas somem.
void wr_texto_copiar(const char* src, char* out, size_t cap);
// Conta o clique da estacao no Radio Browser (GET /json/url/{uuid}), sem
// esperar e ignorando o resultado. uuid invalido, sem Wi-Fi ou ja ha um
// clique em curso: nao faz nada.
void wr_catalogo_clique(const char* uuid);

// ---------------------------------------------------------------------------
// FAVORITAS (tab5_webradio_favoritas.cpp)
// ---------------------------------------------------------------------------
// Pede para gravar 'e' como ultima estacao (o worker do cartao grava).
void wr_favoritas_gravar_ultima(const tab5_webradio_estacao_t* e);
// A favorita 'passo' lugares depois (+1) ou antes (-1) da estacao de
// identidade 'uuid_ou_url', em roda. Fora da lista: a primeira (+1) ou a
// ultima (-1). false = lista vazia (ou ainda nao carregou).
bool wr_favoritas_vizinha(const char* uuid_ou_url, int passo, tab5_webradio_estacao_t* dest);

// ---------------------------------------------------------------------------
// DECODIFICADOR (tab5_webradio_decod.cpp)
// ---------------------------------------------------------------------------
bool wr_decod_alocar(void);                  // janela, mp3dec_t e quadro de MP3 (PSRAM)
void wr_decod_liberar(void);
// De qual anel puxar os bytes (o da sessao atual). nullptr = nenhum: o laco
// chama ANTES de esquecer a sessao, para nunca ler de um anel liberado.
void wr_decod_definir_anel(wr_anel_t* anel);
void wr_decod_reiniciar(void);               // janela vazia, sem formato, contagens zeradas
// Tenta detectar o formato (puxa bytes do anel). true = sincronizado.
bool wr_decod_sincronizar(wr_formato_t dica);
bool wr_decod_sincronizado(void);
size_t wr_decod_pendente(void);              // bytes que a janela guarda
const char* wr_decod_nome(void);             // "MP3", "AAC" ou ""
uint16_t wr_decod_kbps(void);                // o do ultimo quadro de MP3; 0 = nao sei
uint32_t wr_decod_ruins(void);               // quadros que pulou desde o reiniciar
// Decodifica ate um bloco em 'saida' (WR_BLOCO_QUADROS quadros). Devolve os
// quadros (0 = precisa de mais dados). 'hz' e 'estereo' sao os do bloco: um
// bloco nunca mistura taxa ou canais.
size_t wr_decodificar_bloco(int16_t* saida, uint32_t* hz, bool* estereo);
