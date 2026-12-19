// CONVERSA - o componente de chat do sistema.
//
// Baloes de mensagem, barra de escrita, teclado virtual (e o fisico do
// ExtPort1), rolagem e divisor de dia - tudo o que um app de mensagem
// precisa, num lugar so. Nasceu do app Mesh (mesmas medidas, cores e regras,
// medidas em hardware ao longo de setembro), para o ESP-NOW nao ser uma copia
// dele e o proximo app de mensagem nao ser uma terceira.
//
// O APP SO RESPONDE TRES PERGUNTAS, por funcao:
//   - quantas mensagens ha            (contar)
//   - como e a mensagem i (0 = a mais antiga)   (ler)
//   - envie este texto                (enviar)
// O resto e do componente. Ele guarda as medidas de cada balao (medir texto e
// caro) e so re-mede quando o app avisa que algo mudou (conversa_mudou).
//
// COMO USAR (ver app_espnow/app_espnow.cpp):
//   ao_abrir:        conversa_abrir(&s_c, &s_p, contar, ler, enviar, nullptr);
//   ao_fechar:       conversa_fechar(&s_c);
//   ao_aviso:        conversa_mudou(&s_c);        // chegou mensagem, mudou estado
//   desenhar:        conversa_desenhar(&s_c, d, retangulo, completo, pode_escrever, motivo);
//   ao_tocar:        conversa_tocar(&s_c, x, y);
//   ao_tocar_nivel:  conversa_tocar_nivel(&s_c, x, y, pressionado);
//   ao_teclar:       conversa_teclar(&s_c, texto, codigo, mod);
//
// O RETANGULO vai ate a BASE da area do app e ocupa a largura inteira dela: o
// teclado virtual abre por cima da parte de baixo, e a barra de escrita sobe
// junto. Em cima dele o app poe o que quiser (a barra de informacoes do
// ESP-NOW, por exemplo).
#pragma once

#include "app.h"
#include "lista.hpp"
#include "pintura.hpp"
#include "teclado_virtual.hpp"
#include "toque_longo.hpp"

#define CONVERSA_TEXTO        256
// Bytes de UMA linha desenhada. Com acento (2 bytes) e emoji (4), 64 acabava
// antes da largura da tela; 128 cobre uma linha inteira mesmo so de emoji.
#define CONVERSA_LINHA_BYTES  128
#define CONVERSA_MAX_LINHAS   16

typedef enum {
  CONVERSA_ENVIO_NADA = 0,   // recebida (sem marca)
  CONVERSA_ENVIO_PENDENTE,
  CONVERSA_ENVIO_OK,
  CONVERSA_ENVIO_FALHOU,
  CONVERSA_ENVIO_SEM_RESPOSTA,   // o prazo acabou sem o radio dizer nada (Mesh)
  CONVERSA_ENVIO_OUVIDO,         // a rede ouviu, o destino nao confirmou (visto cinza)
  CONVERSA_ENVIO_SEM_ECO,        // difusao no ar, ninguem ecoou ainda (Mesh)
} conversa_envio_t;

// O ESTILO da conversa. O padrao (CLASSICO) e o do ESP-NOW e nao muda; o
// RODAPE e o do Mesh e liga, juntos: hora e marca de envio DENTRO do balao
// (no rodape, com a linha pequena 'meta' antes da hora), canto pequeno do lado
// de quem fala, divisor de dia sem pilula ("Hoje"), campo de escrita em pilula
// e, se o app der conversa_t.reenviar, o "falhou - reenviar" nas mensagens que
// falharam. Escolhido pelo app depois do conversa_abrir.
typedef enum {
  CONVERSA_ESTILO_CLASSICO = 0,
  CONVERSA_ESTILO_RODAPE,
} conversa_estilo_t;

typedef struct {
  char     texto[CONVERSA_TEXTO];
  bool     minha;               // a direita, com a marca de envio
  uint32_t quando;              // epoch UTC; 0 = sem data (nao abre divisor de dia)
  char     nome[16];            // rotulo do remetente ("" = sem rotulo)
  uint16_t cor_nome;
  char     meta[24];            // linha pequena embaixo ("" = sem)
  uint16_t cor_meta;
  uint8_t  envio;               // conversa_envio_t
  // So no estilo RODAPE. 'id' e o que o app quiser (0 = nenhum): volta no
  // pedido de reenviar. 'reenviar' = mensagem MINHA que falhou e pode ser
  // reenviada agora: borda de erro e "falhou - reenviar" no rodape.
  uint32_t id;
  bool     reenviar;
  // OPCIONAIS (vazio = sem), para o app que tem resposta e reacao (o Mesh):
  //  - autor: quem escreveu, para a faixa "Respondendo a <autor>" (sempre preenchido pelo app);
  //  - citacao_nome/citacao: o balao e uma RESPOSTA - nome e trecho de 1 linha da original
  //    (sem quebra de linha), com a cor do nome em cor_citacao (0 = destaque);
  //  - reacoes: o texto da pilula embaixo do balao ("👍 3  ❤️ 1"), ja montado pelo app;
  //  - quem_reagiu: o aviso que a pilula mostra ao toque ("👍 Ana, Beto").
  char     autor[16];
  char     citacao_nome[16];
  uint16_t cor_citacao;
  char     citacao[64];
  char     reacoes[40];
  char     quem_reagiu[128];
} conversa_msg_t;

typedef int  (*conversa_contar_t)(void* ctx);
typedef bool (*conversa_ler_t)(int i, conversa_msg_t* out, void* ctx);
typedef bool (*conversa_enviar_t)(const char* texto, void* ctx);
// O toque em "reenviar" de uma mensagem (o 'id' que conversa_msg_t trouxe). O
// app decide e cuida do toque duplo: o componente chama a cada toque.
typedef void (*conversa_reenviar_t)(uint32_t id, void* ctx);

// O MENU DE SEGURAR (so quando o app der 'reagir' ou 'enviar_resposta'): o toque
// num emoji chama reagir com o id da mensagem; "Responder" faz o proximo envio
// sair por enviar_resposta (id da original). Devolve false = nao enviou.
typedef void (*conversa_reagir_t)(uint32_t id, const char* emoji, void* ctx);
typedef bool (*conversa_enviar_resposta_t)(const char* texto, uint32_t resposta_id, void* ctx);

// A CONVERSA SEM LIMITE (so o Mesh usa; tudo opcional, o ESP-NOW ignora): o app guarda
// so uma janela do historico, que desliza para tras e para frente conforme se rola.
//  - chave: quem e a mensagem i, igual entre uma carga e outra (0 = nao sabe). E o que
//    deixa a tela parada quando a janela anda: o componente acha o mesmo item de novo;
//  - perto_da_ponta: a rolagem chegou perto de uma ponta da janela (-1 = a mais antiga,
//    +1 = a mais nova). O app devolve true se vai carregar mais (e depois chama
//    conversa_ponta_liberar) e false se nao ha mais nada ali;
//  - descer: o toque no botao "descer" (a seta redonda no canto, com o contador).
typedef uint32_t (*conversa_chave_t)(int i, void* ctx);
typedef bool     (*conversa_ponta_t)(int ponta, void* ctx);
typedef void     (*conversa_descer_t)(void* ctx);

struct conversa_balao_s;

typedef struct {
  conversa_contar_t contar;
  conversa_ler_t    ler;
  conversa_enviar_t enviar;
  void*             ctx;
  pintura_t*        p;    // a pintura do APP: teclado abrindo/fechando pede passada completa
  // TETO DO RASCUNHO EM BYTES (0 = o buffer inteiro). O app define depois do
  // conversa_abrir quando o protocolo dele aceita menos que CONVERSA_TEXTO -
  // a barra para de aceitar letra, em vez de a mensagem sair cortada.
  int               limite;
  // COR DO BOTAO DE ENVIAR (0 = a padrao do sistema). O app pinta com a
  // identidade dele - o Mesh usa o verde da marca do Meshtastic.
  uint16_t          cor_enviar;
  // TAMANHO DA LETRA dos baloes (0 = 1.0, o calibrado no Mesh). Mensagem,
  // nome e linha pequena crescem juntos; a barra de escrita fica como esta.
  // Depois do conversa_abrir, por conversa_escala (re-mede tudo).
  float             escala;
  // ESTILO (padrao CLASSICO) e REENVIAR (so vale no estilo RODAPE; nullptr =
  // sem "reenviar"). Depois do conversa_abrir, como limite e cor_enviar; o
  // estilo muda a medida dos baloes: escolha-o antes do primeiro desenho.
  conversa_estilo_t   estilo;
  conversa_reenviar_t reenviar;
  // RESPOSTA E REACAO (nullptr = segurar num balao so copia, como sempre).
  conversa_reagir_t          reagir;
  conversa_enviar_resposta_t enviar_resposta;
  // A CONVERSA SEM LIMITE (nullptr = como sempre). Depois do conversa_abrir.
  conversa_chave_t  chave;
  conversa_ponta_t  perto_da_ponta;
  conversa_descer_t descer;       // com ele, o botao "descer" aparece quando se esta longe do fim
  int               descer_n;     // o contador do botao: mensagens chegadas desde que saiu do fim (0 = sem)
  bool              descer_sempre;   // o botao aparece mesmo no fim da janela (ha mais mensagens adiante)

  // Estado interno - o app nao mexe.
  lista_t   lista;
  struct conversa_balao_s* bal;   // PSRAM, 'cap' entradas
  int       n, cap, larg;
  bool      medir;                // re-medir os baloes na proxima passada
  area_t    ret;                  // o retangulo do ultimo desenho (tela)
  char      rascunho[CONVERSA_TEXTO];
  tecvirt_t kb;                   // o teclado virtual do sistema (dedos, retorno, desenho)
  // BARRA DE ESCRITA. 'cursor' e o deslocamento em BYTES dentro do rascunho
  // (sempre na fronteira de um caractere UTF-8). A quebra em linhas guarda o
  // inicio de cada linha (bar_ini[n] = fim do texto) para o toque no campo
  // achar a posicao sem re-medir, e so e refeita quando o texto ou a largura
  // mudam - nao a cada passada.
  int       cursor;
  char      barra_txt[CONVERSA_TEXTO];   // o texto da ultima passada (para o "mudou")
  int       barra_base, barra_modo, barra_larg, barra_cursor, barra_topo;
  int       barra_env;                   // o botao de enviar como foi pintado (aceso/apagado)
  int16_t   bar_ini[CONVERSA_MAX_LINHAS + 2];
  int       bar_n, bar_topo, bar_nl;     // linhas do texto, primeira visivel, quantas visiveis
  int       bar_x0, bar_y0, bar_passo;   // onde a primeira linha visivel foi desenhada (tela)
  bool      bar_rascunho;                // o que esta na barra e o rascunho (nao a dica)
  lgfx::LovyanGFX* disp;                 // para medir texto ao tocar no campo (so a tarefa de interface)
  bool      pode_escrever;        // o do ultimo desenho (o toque obedece o que esta na tela)
  area_t    tec;                  // onde o teclado abre (tela); largura 0 = o proprio retangulo
  toque_longo_t lp;               // segurar num balao copia (ou abre o menu); no campo, cola
  // O MENU aberto sobre uma mensagem (copiado na hora: a lista pode andar) e a
  // RESPOSTA armada (resp_id != 0: a faixa "Respondendo a" esta acima da barra).
  bool      menu_aberto;
  uint32_t  menu_id;
  char      menu_texto[CONVERSA_TEXTO];
  char      menu_autor[16];
  uint32_t  resp_id;
  char      resp_autor[16];
  char      resp_trecho[64];
  // A ancora que mantem a tela parada quando a janela anda (conversa_ancorar), a faixa
  // "N mensagens novas" (conversa_novas), o aviso de ponta e o botao descer.
  bool      anc_ativa;
  int       anc_i, anc_dy;
  uint32_t  anc_chave;
  uint32_t  novas_chave;
  int       novas_n;
  bool      novas_ir;
  bool      ponta_pedida;
  int       descer_sig, descer_cx, descer_cy;   // como o botao foi pintado (0 = escondido) e onde (tela)
} conversa_t;

void conversa_abrir(conversa_t* c, pintura_t* p, conversa_contar_t contar, conversa_ler_t ler,
                    conversa_enviar_t enviar, void* ctx);
void conversa_fechar(conversa_t* c);
void conversa_mudou(conversa_t* c);
// O tamanho da letra dos baloes (ver conversa_t.escala).
void conversa_escala(conversa_t* c, float escala);

// 'pode_escrever' false: a barra vira aviso ('motivo') e nao abre teclado.
void conversa_desenhar(conversa_t* c, lgfx::LovyanGFX& d, const area_t& r,
                       bool completo, bool pode_escrever, const char* motivo);

// Coordenadas da AREA do app - as que ao_tocar/ao_tocar_nivel recebem.
void conversa_tocar(conversa_t* c, int x, int y);
void conversa_tocar_nivel(conversa_t* c, int x, int y, bool pressionado);
void conversa_teclar(conversa_t* c, const char* texto, uint8_t codigo, uint8_t mod);
bool conversa_teclado_aberto(const conversa_t* c);

// O TECLADO MAIS LARGO QUE A CONVERSA. No Mesh a conversa e so a
// coluna da direita, mas o teclado precisa da largura inteira da area (tecla
// estreita e erro de digitacao). 'ka' em coordenadas de TELA, com a MESMA base
// do retangulo da conversa. Chamar antes de conversa_desenhar.
void conversa_area_teclado(conversa_t* c, const area_t& ka);

// A JANELA VAI ANDAR (conversa sem limite): chame ANTES de trocar os itens. Guarda o item
// que esta no topo da tela e onde ele esta; ao re-medir, o componente o acha de novo (pela
// 'chave') e poe a rolagem para ele ficar no mesmo lugar, e desloca o cache das medidas em vez
// de re-medir tudo. Sem chave ou sem item, nao faz nada. Depois, conversa_mudou.
void conversa_ancorar(conversa_t* c);
// O app respondeu ao aviso de perto_da_ponta (a carga acabou): ele pode ser chamado de novo.
void conversa_ponta_liberar(conversa_t* c);
// A faixa "N mensagens novas" antes da mensagem de chave 'chave' (0 = sem faixa) e a conversa
// aberta rolada para ela ficar no topo da tela (se ha mensagens depois dela para tanto).
void conversa_novas(conversa_t* c, uint32_t chave, int n);
// Vai ate a mensagem mais nova da janela (o fim da lista).
void conversa_ao_fim(conversa_t* c);
// Esta colada no fim (vendo a mensagem mais recente)?
bool conversa_no_fim(const conversa_t* c);

// A conversa mostrada mudou (outro canal, outra pessoa): fecha o teclado, volta
// ao fim da lista e re-mede. O rascunho fica - e do usuario, nao da conversa.
void conversa_trocar(conversa_t* c);
void conversa_fechar_teclado(conversa_t* c);

// A hora de uma mensagem para LISTA de conversas: "HH:MM" se for de hoje,
// "ontem" ou "dd/mm". Vazio quando o relogio nao estava acertado (epoch sem data).
void conversa_quando_curto(uint32_t epoch, char* out, size_t tam);

// Quebra texto em linhas que cabem em 'largura_px' (por palavra; por caractere
// so quando uma palavra sozinha nao cabe). Publica para quem desenha texto
// corrido com a mesma regra dos baloes (o Mesh usa).
int conversa_quebrar_linhas(lgfx::LovyanGFX& d, const char* txt, int largura_px,
                            char linhas[][CONVERSA_LINHA_BYTES], int max_linhas);
