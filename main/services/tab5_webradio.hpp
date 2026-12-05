// RADIO ONLINE - o servico que toca uma estacao de radio da internet (MP3 e
// AAC/AAC+ em ADTS, por http e https), com o app fechado e a tela apagada.
// Desenho e decisoes: docs/RADIO_ONLINE.md ("Desenho decidido").
//
// QUEM USA E SO INTERFACE. O console ('webradio'), o app Radio e o Berry
// pedem e mostram o estado; nenhum deles abre conexao, decodifica ou mexe no
// alto-falante. Um tocador de midia por vez: a Musica e o Radio dividem a
// vaga de midia do kernel (kernel/fundo.h).
//
// O QUE O SISTEMA GARANTE (o servico roda como parte de fundo, nome "Radio"):
//   - toca com a janela de quem pediu fechada;
//   - a barra mostra a estacao (e o titulo que o servidor manda), e a central
//     de avisos tem o miniplayer e o X que para (kernel/midia.h);
//   - cai a conexao: reconecta sozinho (1, 2, 4, 8, 16, 30 s); 5 min sem
//     conseguir, para com erro "estacao fora do ar";
//   - pausar e calar e DESCONECTAR (e ao vivo: voltar reconecta).
//
// TAREFAS: tudo daqui pode ser chamado de qualquer tarefa, sem bloquear. As
// funcoes so deixam um pedido; quem atende e o laco do servico.
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define WEBRADIO_NOME 64
#define WEBRADIO_URL  512
#define WEBRADIO_UUID 37

// Uma estacao (o que o catalogo do Radio Browser devolve). So 'url' e
// obrigatoria para tocar.
typedef struct {
  char     uuid[WEBRADIO_UUID];
  char     nome[WEBRADIO_NOME];
  char     url[WEBRADIO_URL];
  char     codec[8];
  uint16_t kbps;
  char     pais[3];
  char     tags[64];
} tab5_webradio_estacao_t;

typedef enum {
  WEBRADIO_PARADA,
  WEBRADIO_CONECTANDO,     // abrindo a conexao pela primeira vez
  WEBRADIO_BUFFERIZANDO,   // enchendo o anel antes de tocar (ou depois de secar)
  WEBRADIO_TOCANDO,
  WEBRADIO_PAUSADA,
  WEBRADIO_RECONECTANDO,   // a conexao caiu e o anel esvaziou
  WEBRADIO_ERRO,           // parou; o motivo esta em 'erro'
} tab5_webradio_fase_t;

typedef struct {
  bool                 ativo;            // a parte de fundo esta numa vaga
  tab5_webradio_fase_t fase;
  char                 uuid[WEBRADIO_UUID];
  char                 nome[WEBRADIO_NOME];
  char                 titulo[64];       // o StreamTitle do servidor ("" = nao mandou)
  char                 formato[8];       // "MP3" ou "AAC"
  uint32_t             hz;
  uint8_t              canais;
  uint16_t             kbps;             // icy-br ou o do MP3; 0 = nao sei
  uint32_t             anel_ms;          // quanto som ha guardado
  uint8_t              anel_pct;         // quanto do anel esta ocupado
  uint32_t             secas;            // vezes que o som secou e voltou a encher
  uint32_t             reconexoes;
  uint32_t             quadros_ruins;    // quadros de audio que o decodificador pulou
  uint32_t             dec_max_us;       // o pior bloco decodificado
  uint32_t             ram_interna_min;  // o menor livre da RAM interna (DMA) desde que comecou
  char                 erro[64];
} tab5_webradio_estado_t;

// Toca a estacao 'e' ('app' = o app que o miniplayer abre; nullptr = o proprio
// servico). Se ja tocava outra, troca. false = URL invalida ou fila de pedidos
// cheia. true so diz que o pedido foi aceito: o resultado aparece no estado.
bool tab5_webradio_tocar(const tab5_webradio_estacao_t* e, const char* app);
// Atalho para uma URL solta ('nome' nullptr = usa o endereco).
bool tab5_webradio_tocar_url(const char* url, const char* nome, const char* app);
void tab5_webradio_parar(void);
// Ao vivo: pausar = calar e desconectar; voltar = reconectar.
void tab5_webradio_tocar_pausar(void);
// Proxima (passo > 0) ou anterior (passo < 0) na lista de favoritas, como os
// botoes do miniplayer. So vale com o radio ligado; passo 0 nao faz nada.
void tab5_webradio_pular(int passo);

void     tab5_webradio_estado(tab5_webradio_estado_t* out);
// Muda quando o estado muda (fase, titulo, erro): a janela so redesenha quando muda.
uint32_t tab5_webradio_versao(void);
// A estacao pedida por ultimo (a que toca ou vai tocar; o nome ja leva o que o
// servidor disse, se o pedido veio sem nome). false = nenhuma ainda.
bool     tab5_webradio_atual(tab5_webradio_estacao_t* dest);

// ---------------------------------------------------------------------------
// CATALOGO - a busca no Radio Browser (tab5_webradio_catalogo.cpp)
// ---------------------------------------------------------------------------
// A busca e assincrona (uma tarefa curta, que termina sozinha): quem pede
// consulta a fase e os resultados depois. Ate 30 estacoes por busca, so MP3 e
// AAC/AAC+ (sem HLS), das mais ouvidas para as menos.
typedef enum {
  WEBRADIO_BUSCA_NOME,   // o termo esta no nome da estacao
  WEBRADIO_BUSCA_TAG,    // o termo e um genero ("jazz")
  WEBRADIO_BUSCA_PAIS,   // o termo e o codigo do pais, 2 letras ("BR")
  WEBRADIO_BUSCA_TOP,    // as mais ouvidas do Brasil (o termo e ignorado)
} tab5_webradio_busca_t;

typedef enum {
  WEBRADIO_CAT_VAZIO,      // nenhuma busca feita ainda
  WEBRADIO_CAT_BUSCANDO,
  WEBRADIO_CAT_PRONTO,     // os resultados valem (pode ser zero estacoes)
  WEBRADIO_CAT_ERRO,       // a busca falhou; o motivo vem em 'erro'
} tab5_webradio_cat_fase_t;

#define WEBRADIO_RESULTADOS_MAX 30

// Comeca uma busca. 'termo' de 1 a 40 bytes (NOME e TAG), 2 letras (PAIS) ou
// ignorado (TOP). false = ja ha busca em curso, termo invalido ou sem memoria.
bool tab5_webradio_buscar(tab5_webradio_busca_t tipo, const char* termo);
// Copia ate 'max' resultados (sob trava) e devolve quantas copiou. 'fase' e
// 'erro' (com 'erro_tam' bytes) sao opcionais. Durante uma busca nova a lista
// vem vazia.
int  tab5_webradio_resultados(tab5_webradio_estacao_t* dest, int max, tab5_webradio_cat_fase_t* fase,
                              char* erro, size_t erro_tam);
// Muda quando uma busca termina (com sucesso ou erro).
uint32_t tab5_webradio_catalogo_versao(void);

// ---------------------------------------------------------------------------
// FAVORITAS E ULTIMA ESTACAO (tab5_webradio_favoritas.cpp)
// ---------------------------------------------------------------------------
// Moram no cartao: /sdcard/apps/Radio/favoritas.m3u (ate 100) e ultima.m3u.
// Carregam sozinhas, no worker do cartao, na primeira chamada de qualquer
// funcao daqui: ate la a lista vem vazia e a versao e 0 (muda ao carregar).
// Gravar nunca bloqueia: o pedido vai para o worker. A identidade de uma
// estacao e o uuid, ou a URL quando nao ha uuid.
#define WEBRADIO_FAVORITAS_MAX 100

int      tab5_webradio_favoritas(tab5_webradio_estacao_t* dest, int max);   // quantas copiou
bool     tab5_webradio_favoritar(const tab5_webradio_estacao_t* e, bool sim);   // false = ainda nao carregou, lista cheia ou estacao invalida
bool     tab5_webradio_e_favorita(const char* uuid_ou_url);
bool     tab5_webradio_ultima(tab5_webradio_estacao_t* dest);   // false = nao ha
uint32_t tab5_webradio_favoritas_versao(void);
