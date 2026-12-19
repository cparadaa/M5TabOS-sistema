// O que os arquivos do app Mesh (app_mesh.cpp e app_mesh_*.cpp) compartilham: as
// constantes e os tipos usados por mais de um deles, o estado (declarado aqui,
// definido em app_mesh.cpp ou no arquivo indicado) e as funcoes que cruzam
// arquivos. So para eles: nenhum outro app inclui este header.
//
// O app foi partido por assunto (so mudou de arquivo, nada de logica):
//   app_mesh.cpp           estado, as listas, o ciclo do app e o registro do app_t
//   app_mesh_desenho.cpp   desenho, glifos, marca, grade das colunas, nos, busca, malha
//   app_mesh_conversa.cpp  localizacao dentro de mensagem e a conversa
//   app_mesh_cfg*.cpp      a pagina "Configurar" (a moldura, o radio, a rede do no, o Tab5;
//                          o que elas compartilham esta em app_mesh_cfg.hpp)
#pragma once

#include "lista.hpp"
#include "app.h"
#include "tab5_mesh.hpp"
#include "tab5_mesh_mqtt.hpp"   // servidores do modo internet
#include "teclado_virtual.hpp"
#include "conversa.hpp"
#include "pintura.hpp"
#include "kit.hpp"          // kit_chevron_voltar e o alvo de voltar

// ---------------------------------------------------------------------------
// Constantes e tipos usados por mais de um arquivo
// ---------------------------------------------------------------------------
// O TRILHO (a coluna de paginas da esquerda) e peca do kit (kit.hpp): aqui so
// o alias da largura e o que o Mesh reserva embaixo para o ponto de estado e a marca.
static const int TRILHO_L  = KIT_TRILHO_L;
static const int TRILHO_PE = 130;   // reservado embaixo para o ponto de estado e a marca
static const int CONV_L   = 280;     // a coluna de conversas, deitado
// A FAIXA DE CIMA DA CONVERSA ABERTA (deitado e em pe): o VOLTAR (so em pe), o
// avatar, o nome e a lixeira de apagar a conversa.
static const int FRENTE_TOPO_A = 84;        // a altura da faixa de cima da conversa
// A seta de voltar e a do kit; o alvo fica centrado na altura da faixa.
static const int FRENTE_VOLTAR_L = KIT_VOLTAR_L, FRENTE_VOLTAR_A = KIT_VOLTAR_A;
static const int FRENTE_VOLTAR_Y = (FRENTE_TOPO_A - KIT_VOLTAR_A) / 2;
static const int FRENTE_TEXTO_X  = TEMA_MARGEM + 44;   // onde comeca o que vem depois da seta
// Ordem do trilho: CONVERSAS primeiro. E a pagina que se usa mais, e a que
// motiva abrir o app - as outras sao consulta.
// A ORDEM IMPORTA: ela e a mesma dos quatro primeiros glifos (GL_CONVERSAS,
// GL_NOS, GL_MALHA, GL_CONFIG), e o trilho converte a pagina em glifo por
// conversao direta. Trocar a ordem de um sem o outro poe o icone errado.
typedef enum { PAG_MSGS = 0, PAG_NOS, PAG_MALHA, PAG_NO, PAG_TOTAL } pagina_t;
// A CONVERSA ABERTA PELA CHAVE, e nao so pelo indice. O indice e a posicao na
// coluna, e a coluna se reordena (direta com mensagem nova sobe, conversa
// nova, canal desabilitado no no). Guardando so o indice, a tela passava a
// mostrar e a ENVIAR para a conversa vizinha. Quando a versao da ordem muda
// (tab5_mesh_conversas_versao), o indice e reencontrado por esta chave.
typedef struct { bool ok; bool canal; uint8_t idx; uint32_t no; } chave_t;
// Atalho local: dentro do desenhar() todos os blocos perguntam "esta passada e
// completa?", e escrever pintura_completa(&s_p) em cada um ficaria ilegivel.
#define TUDO  pintura_completa(&s_p)
typedef enum { GL_CONVERSAS = 0, GL_NOS, GL_MALHA, GL_CONFIG, GL_DIFUSAO, GL_DIRETO } glifo_t;
// O que esta sob o dedo na pagina Nos (ver nos_alvo_em).
typedef enum {
  NOS_NADA = 0, NOS_VOLTAR, NOS_FAVORITO, NOS_CONVERSAR, NOS_BUSCA, NOS_BUSCA_LIMPAR,
  NOS_FILTRO, NOS_LISTA
} nos_alvo_t;

// ---------------------------------------------------------------------------
// Estado usado por mais de um arquivo (cada um definido no arquivo indicado)
// ---------------------------------------------------------------------------
// app_mesh.cpp:
extern int s_col_l;
extern pagina_t s_pag;
extern int mesh_s_conv;
extern chave_t s_ab;
extern conversa_t s_c;
extern mesh_msg_t* s_hist;
extern chave_t s_hist_chave;
extern int s_n_hist;
extern lista_t s_l_conv;
extern lista_t s_l_nos;
extern bool s_hist_pronto;
extern pintura_t s_p;

// app_mesh_desenho.cpp:
extern char s_busca[MESH_BUSCA_MAX];
extern tecvirt_t s_kb_busca;
extern uint32_t s_no_sel;

// app_mesh_cfg.cpp:
extern lista_t s_l_cfg;
extern int s_editando;
extern tecvirt_t s_kb_cfg;

// ---------------------------------------------------------------------------
// Funcoes internas que cruzam arquivos (cada uma definida no arquivo indicado)
// ---------------------------------------------------------------------------
// app_mesh.cpp:
bool em_pe(const area_t& a);
void cortar_ao_caber(lgfx::LovyanGFX& d, char* t, int max_l);
bool chave_igual(const chave_t& a, const chave_t& b);
void carregar_hist(void);
// A conversa sem limite (a janela do historico desliza; ver HIST_MAX): vendo o fim da conversa
// (a janela encosta no fim do arquivo e a lista esta colada embaixo)? So entao ela conta como lida.
bool conv_vendo_o_fim(void);
void conv_botao_descer(int nao_lidas);   // o contador do botao descer (as nao lidas de quem esta lendo o passado)
void conv_ir_ao_fim(void);               // a proxima carga leva a tela ao fim (a mensagem enviada aparece)

// app_mesh_desenho.cpp:
void marca_mesh(lgfx::LovyanGFX& d, int x, int y, int lado);
void desenhar_trilho(lgfx::LovyanGFX& d, const area_t& a);
// A FAIXA DE ESTADO DO RADIO no topo (app_t.reserva_topo): so aparece quando o
// radio nao esta conversando. A altura e 0 sem faixa; 'a' e a area do app (a
// faixa fica logo acima dela).
int  faixa_altura(void);
void desenhar_faixa(lgfx::LovyanGFX& d, const area_t& a);
int conv_altura(int, void*);
void conv_desenhar(lgfx::LovyanGFX& d, int i, int x, int y, int largura, void*);
void desenhar_conversas(lgfx::LovyanGFX& d, const area_t& a);
// O que a coluna de conversas faz ao toque numa LINHA dela (a que o ultimo
// desenho mostrou; 'linha' e o item da lista): abrir a conversa (arg = indice
// dela) ou abrir a de um canal ativo que ainda nao tem conversa (arg = indice
// do canal; o servico a cria). CONV_NADA: titulo de grupo ou linha invalida.
typedef enum { CONV_NADA = 0, CONV_ABRIR, CONV_ABRIR_CANAL } conv_alvo_t;
conv_alvo_t conv_alvo_da_linha(int linha, int* arg);
// O circulo de uma conversa (coluna e faixa de cima): canal = glifo de difusao;
// direta = circulo com o nome curto do no, como na pagina Nos.
void avatar_conversa(lgfx::LovyanGFX& d, int cx, int cy, int r, bool canal, uint32_t no);
// A segunda linha da faixa de cima: "canal N . X nos ouvindo" ou "direta . N saltos . visto ha X".
void conv_subtitulo(const mesh_conversa_t& c, char* out, size_t n);
int nos_altura(int, void*);
void nos_desenhar(lgfx::LovyanGFX& d, int i, int x, int y, int, void*);
void busca_abrir_teclado(void);
void busca_fechar_teclado(void);
void busca_limpar(void);
void busca_tecla(int ac);
// Pagina Nos. nos_alvo_em: o que esta sob o dedo (x, y na area do app); em
// *indice, o filtro (NOS_FILTRO). NOS_LISTA = nada fixo:
// a lista (lista_item_tocado) diz a linha, e no_da_lista devolve o no dela.
// Em pe, com um no escolhido, o cartao dele cobre a pagina (nos_cartao_na_frente).
nos_alvo_t nos_alvo_em(const area_t& a, int x, int y, int* indice);
bool nos_cartao_na_frente(const area_t& a);
uint32_t nos_no_do_cartao(void);       // o escolhido; sem escolha, o nosso
uint32_t no_num_da_lista(int i);       // o numero do no da linha i (0 = nenhum)
bool no_da_lista(int i, mesh_no_t* no);
void nos_filtro_definir(int k);
void desenhar_nos(lgfx::LovyanGFX& d, const area_t& a, int x0);
void desenhar_malha(lgfx::LovyanGFX& d, const area_t& a, int x0);

// app_mesh_conversa.cpp:
uint16_t cor_do_no(uint32_t num);   // cor de fundo fixa de cada no (conversas e lista de nos)
void distancia_direcao(float lat1, float lon1, float lat2, float lon2, float* dist_km,
                       const char** direcao);
// Declaradas aqui, definidas mais abaixo perto de desenhar_msgs() (onde
// nasceram) - trilho e coluna de conversas tambem precisam da
// mesma paleta agora, e vem ANTES no arquivo.
uint16_t fundo_msg(lgfx::LovyanGFX& d);
void atualizar_eh_canal(void);
int conv_contar(void*);
bool conv_ler(int i, conversa_msg_t* o, void*);
uint32_t conv_chave(int i, void*);   // quem e a mensagem visivel i entre cargas (a posicao no arquivo + 1)
bool conv_enviar(const char* texto, void*);
void conv_reenviar(uint32_t id, void*);
// Resposta e reacao (menu de segurar no balao) e o indice das mensagens visiveis:
// refazer com conv_indexar() sempre que s_hist/s_n_hist mudam; liberar ao fechar.
bool conv_enviar_resposta(const char* texto, uint32_t resposta_id, void*);
void conv_reagir(uint32_t id, const char* emoji, void*);
void conv_indexar(void);
void conv_indice_liberar(void);
// A FAIXA DE CIMA da conversa aberta: o que esta sob o dedo (x, y na area; 'a'
// e a area, com a origem onde o toque a mede). A geometria e a do desenho.
typedef enum { CAB_NADA = 0, CAB_VOLTAR, CAB_APAGAR } cab_alvo_t;
cab_alvo_t cabecalho_alvo_em(const area_t& a, int x, int y);
// A confirmacao de apagar a conversa (1o toque arma, o 2o em 4 s apaga):
// apagar_confirmar() = true no 2o toque; apagar_zerar() desarma (trocar de
// conversa ou de pagina); apagar_armado() pede o ritmo de 500 ms (desarmar).
bool apagar_armado(void);
void apagar_zerar(void);
bool apagar_confirmar(void);
void desenhar_msgs(lgfx::LovyanGFX& d, const area_t& a, int x0);

// app_mesh_cfg.cpp:
int cfg_altura(int, void*);
void cfg_desenhar(lgfx::LovyanGFX& d, int item, int x, int y, int largura, void*);
void desenhar_config(lgfx::LovyanGFX& d, const area_t& a, int x0);
void cfg_fechar_edicao(bool confirmar);
void cfg_tecla(int ac);
void tocar_config(int x, int y);
bool cfg_arrastar(int x, int y, bool pressionado);   // rola a lista das secoes ou a pagina; true = rolou
bool cfg_na_frente(void);                            // em pe: a pagina de uma secao esta por cima da lista
void cfg_ao_girar(bool pe);
void cfg_zerar(void);                                // fecha a edicao, volta a secao e a lista ao inicio
bool cfg_pin_pedido_novo(void);                      // o no pediu o PIN agora (true uma vez por pedido)
void cfg_abrir_pin_do_no(void);                      // vai para Configurar > Via com o campo do PIN aberto
