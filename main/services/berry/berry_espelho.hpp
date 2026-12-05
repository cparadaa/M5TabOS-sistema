// BERRY AO VIVO - o espelho da tela do app Berry no navegador do PC.
//
// Com a "Tela ao vivo" do editor web aberta, cada desenho do modulo 'tela'
// (berry_mod_tela.cpp) tambem vira um COMANDO binario pequeno, mandado por
// WebSocket (rota /editor/ws/tela). O navegador repete os desenhos num
// <canvas>. NUNCA vai imagem nem pixel da tela: so comandos (uns 20 bytes cada).
// Com o editor fechado o custo e uma leitura de bool (berry_espelho_ativo).
//
// COMO FUNCIONA
//   - Os ganchos de 'tela' registram o comando num buffer de 64 KB na PSRAM.
//   - berry_apps.cpp (desenhar_i) marca o comeco e o fim de cada quadro.
//   - No fim do quadro o buffer e entregue a uma tarefa pequena que o manda
//     como UM quadro binario do WebSocket: a interface nunca espera a rede.
//     Se o envio anterior ainda nao acabou, o quadro novo fica no mesmo buffer,
//     atras do outro (e mandado junto depois); nada se perde.
//   - Estourou os 64 KB: o resto do quadro e descartado e o proximo quadro
//     pede redesenho completo (o navegador volta a ficar igual ao Tab5).
//   - Quadro IGUAL ao ultimo enviado (mesmos bytes, conferidos por um hash FNV-1a)
//     nao e mandado. Conexao nova, "volta" e perda de quadro zeram o hash: o
//     redesenho completo que vem a seguir sempre sai.
//   - Um cliente por vez: o segundo que chegar substitui o primeiro.
//
// FORMATO (little-endian). Todo comando: [op u8][alvo u8][argumentos...]
//   alvo: 0 = a tela do app, 1..8 = a camada (tela.camada). Coordenadas
//   RELATIVAS a area do app (sem o x, y dela). Cores RGB565 (u16). Inteiros
//   de 16 bits COM sinal (i16). Texto: [len u16][len bytes UTF-8].
//
//   op  nome            argumentos depois de [op][alvo]
//    1  QUADRO_INICIO   largura i16, altura i16, tudo u8   (tudo=1: limpar de preto)
//    2  QUADRO_FIM      -
//    3  LIMPAR          cor u16                            (o alvo inteiro)
//    4  RET             x i16, y i16, l i16, a i16, cor u16, cheio u8
//    5  CIRC            x i16, y i16, r i16, cor u16, cheio u8
//    6  LINHA           x0 i16, y0 i16, x1 i16, y1 i16, cor u16
//    7  TEXTO           x i16, y i16, tam*10 i16, cor u16, alinh u8, texto
//                       (alinh 0 esquerda, 1 centro, 2 direita; altura = tam*8 px)
//    8  ARRED           x i16, y i16, l i16, a i16, r i16, cor u16, cheio u8
//    9  TRI             x0 y0 x1 y1 x2 y2 (6 x i16), cor u16, cheio u8
//   10  PIXEL           x i16, y i16, cor u16
//   11  BOTAO           x i16, y i16, l i16, a i16, cor u16, texto
//   12  CAMADA_CRIAR    n u8, l i16, a i16                 (alvo = 0)
//   13  CAMADA_LIBERAR  n u8                               (alvo = 0)
//   14  COLAR           n u8, x i16, y i16, rx i16, ry i16, rl i16, ra i16
//                       (cola o pedaco rx,ry,rl,ra da camada n em x,y do ALVO)
//
// DO NAVEGADOR AO TAB5 (textos de ate 64 bytes, coordenadas RELATIVAS a area do app):
//   "ola"            abre a conexao (obrigatorio, primeiro)
//   "d x y p"        dedo em x,y; p=1 pressionado, p=0 solto (a soltura usa o
//                    ultimo ponto). Reenviar a posicao enquanto segura: sem
//                    mensagem por 1 s o sistema solta o dedo sozinho
//   "k codigo mod texto"  tecla do PC: codigo e mod em decimal (TAB5_TECLA_*),
//                    texto UTF-8 de ate 7 bytes (pode faltar)
//   "pausa"          a pagina foi escondida: o Tab5 nao manda mais quadros (e o app
//                    fantasma para o periodo e deixa a tela apagar)
//   "volta"          a pagina voltou: redesenho completo e tudo segue
//   "vivo"           a cada 60 s com a pagina visivel: so avisa que ha alguem (o servidor
//                    conta como uso); nao faz nada
// Viram sistema_dedo_remoto / sistema_tecla_remota - ou, com o app fantasma
// ativo (berry_fantasma.hpp), berry_fantasma_dedo / _tecla, e o Tab5 nao ve nada.
// Fora da area o dedo e recortado para dentro dela. Texto invalido ou de outra conexao: ignorado.
//
// Um quadro do WebSocket e uma sequencia de comandos, normalmente
// QUADRO_INICIO ... QUADRO_FIM (comandos de camada fora do desenhar() chegam
// soltos, antes do proximo quadro).
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_http_server.h"

// Os codigos dos comandos (a tabela acima).
enum {
  ESPELHO_QUADRO_INICIO = 1, ESPELHO_QUADRO_FIM, ESPELHO_LIMPAR, ESPELHO_RET, ESPELHO_CIRC,
  ESPELHO_LINHA, ESPELHO_TEXTO, ESPELHO_ARRED, ESPELHO_TRI, ESPELHO_PIXEL, ESPELHO_BOTAO,
  ESPELHO_CAMADA_CRIAR, ESPELHO_CAMADA_LIBERAR, ESPELHO_COLAR,
};

// true so com um navegador conectado (e os buffers prontos).
extern volatile bool s_espelho_ativo;
static inline bool berry_espelho_ativo(void) { return s_espelho_ativo; }

// Cria a trava. Uma vez, ao ligar o editor (berry_web_ligar).
void berry_espelho_iniciar(void);

// A rota WebSocket /ws/tela (ver berry_web.cpp): o navegador manda "ola" ao
// abrir; a conexao so vale depois disso. 'fechou' = a conexao caiu.
esp_err_t berry_espelho_ws(httpd_req_t* req);
void      berry_espelho_fechou(int fd);

// O quadro do desenhar() (so a interface chama, so se ativo).
void berry_espelho_quadro_inicio(int largura, int altura, bool tudo);
void berry_espelho_quadro_fim(void);

// Um comando por desenho de 'tela'. 'alvo' = C->alvo (0 = tela, 1..8 = camada).
void berry_espelho_limpar(int alvo, uint16_t cor);
void berry_espelho_ret(int alvo, int x, int y, int l, int a, uint16_t cor, bool cheio);
void berry_espelho_circ(int alvo, int x, int y, int r, uint16_t cor, bool cheio);
void berry_espelho_linha(int alvo, int x0, int y0, int x1, int y1, uint16_t cor);
void berry_espelho_texto(int alvo, int x, int y, float tam, uint16_t cor, int alinh, const char* txt);
void berry_espelho_arred(int alvo, int x, int y, int l, int a, int r, uint16_t cor, bool cheio);
void berry_espelho_tri(int alvo, int x0, int y0, int x1, int y1, int x2, int y2, uint16_t cor, bool cheio);
void berry_espelho_pixel(int alvo, int x, int y, uint16_t cor);
void berry_espelho_botao(int alvo, int x, int y, int l, int a, uint16_t cor, const char* txt);
void berry_espelho_camada_criar(int n, int l, int a);
void berry_espelho_camada_liberar(int n);
void berry_espelho_colar(int alvo, int n, int x, int y, int rx, int ry, int rl, int ra);
