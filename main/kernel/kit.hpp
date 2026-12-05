// KIT - as linhas de configuracao no padrao visual do sistema.
//
// Uma pagina de configuracao (Wi-Fi, Tela, Data e hora...) e montada com estas
// pecas, para ler igual a lista principal dos Ajustes: rotulo de grupo em cima,
// cartao TEMA_SUPERFICIE recuado das bordas com linhas separadas por
// divisoria, e controles pequenos e redondos (- / +, chave liga/desliga,
// chevron). Todas as cores e medidas de espaco vem de tab5_tema.hpp.
//
// COMO UMA PAGINA USA:
//   kit_comecar();                              // no INICIO de cada desenho
//   int y = 112;                                // y relativo ao topo da area (a.y)
//   y = kit_grupo(d, a, y, tr("TELA LIGADA"));
//   kit_cartao_abrir(y);
//   y = kit_passo(d, a, y, tr("Apagar sem toque"), sub, "40 s", ALVO_TEMPO);
//   y = kit_chave(d, a, y, tr("Tela de bloqueio"), sub, ligado, ALVO_BLOQUEIO);
//   y = kit_cartao_fechar(d, a, y);
//   y = kit_nota(d, a, y, tr("Texto de ajuda embaixo do cartao."));
//
// OS ALVOS DE TOQUE SAO REFEITOS A CADA DESENHO. Cada controle desenhado guarda
// o proprio retangulo (o "alvo", com o numero 'id' que a pagina escolheu);
// kit_comecar apaga os alvos do desenho anterior, por isso tem que ser chamado
// no inicio de cada desenho completo. O toque nao refaz a conta do desenho, so
// pergunta qual alvo esta debaixo do dedo:
//   int sinal = 0;
//   switch (kit_tocado(tx, ty, &sinal)) { case ALVO_TEMPO: ... sinal = -1/+1 }
// Assim mudar a ordem ou a altura das linhas nao quebra o toque.
//
// Coordenadas: 'y' e os alvos sao relativos ao topo da area (a.y), o mesmo
// sistema em que o despacho entrega o toque (tx, ty).
//
// kit_altura_usada() devolve o ponto mais baixo (em coordenada de TELA, ja
// com a.y somado) que o desenho atual alcancou. Serve para quem rola a pagina
// saber onde o conteudo termina. E zerada por kit_comecar (ou kit_altura_zerar).
#pragma once

#include "app.h"
#include "tab5_tema.hpp"

void kit_comecar(void);                        // inicio de cada desenho: zera alvos e altura usada
void kit_altura_zerar(void);                   // so a altura usada (os alvos ficam como estao)
int  kit_altura_usada(void);                   // ponto mais baixo desenhado (tela), 0 = nada
int  kit_tocado(int tx, int ty, int* sinal);   // id do alvo sob o dedo, ou -1

int  kit_grupo(lgfx::LovyanGFX& d, const area_t& a, int y, const char* rotulo);
void kit_cartao_abrir(int y);
int  kit_cartao_fechar(lgfx::LovyanGFX& d, const area_t& a, int y);
int  kit_nota(lgfx::LovyanGFX& d, const area_t& a, int y, const char* texto);
int  kit_info(lgfx::LovyanGFX& d, const area_t& a, int y, const char* rotulo, const char* valor, uint16_t cor = TEMA_TEXTO);
int  kit_passo(lgfx::LovyanGFX& d, const area_t& a, int y, const char* titulo, const char* sub, const char* valor, int id);
int  kit_chave(lgfx::LovyanGFX& d, const area_t& a, int y, const char* titulo, const char* sub, bool ligado, int id);
int  kit_ir(lgfx::LovyanGFX& d, const area_t& a, int y, const char* titulo, const char* valor, uint16_t cor_valor, int id);
int  kit_acao(lgfx::LovyanGFX& d, const area_t& a, int y, const char* texto, uint16_t cor, int id);
int  kit_escolha(lgfx::LovyanGFX& d, const area_t& a, int y, const char* titulo, const char* sub, bool marcada, int id);

// Pecas soltas, tambem usadas fora do cartao. ATENCAO: aqui x e y sao de TELA.
// Paragrafo quebrado na largura (mesmo quebrador dos baloes de conversa), na
// cor de texto secundario; devolve o y logo abaixo e conta na altura usada.
int  kit_paragrafo(lgfx::LovyanGFX& d, int x, int y, int largura, const char* s);
// Chevron ">" desenhado a traco (a fonte teria outro peso a cada tamanho).
void kit_chevron(lgfx::LovyanGFX& d, int cx, int cy, uint16_t cor);

// CABECALHO DO APP (padrao de interface): a seta "<" azul, no canto esquerdo, e o
// titulo ao lado, sem caixa. Voltar e SEMPRE a seta, nunca a palavra "Voltar".
// ATENCAO: x e y sao de TELA. Desenha numa faixa de KIT_CABECALHO_A de altura.
//   kit_cabecalho(d, a.x, a.y, a.largura, tr("Titulo"), true);
// Se houver botoes a direita no cabecalho, passe uma 'largura' menor para o
// titulo nao passar por baixo deles. O kit NAO registra o toque: cada app faz o
// seu despacho, usando o MESMO retangulo do desenho (x0,y0 = canto da faixa):
//   if (tab5_dentro(tx, ty, x0, y0, KIT_VOLTAR_L, KIT_VOLTAR_A)) { voltar(); }
// Apps que ja tem titulo proprio usam so kit_chevron_voltar (cx = x+TEMA_MARGEM+10,
// cy = meio do cabecalho).
static const int KIT_CABECALHO_A = 72;   // altura do cabecalho (= TEMA_TOQUE_MIN)
static const int KIT_VOLTAR_L    = 200;  // alvo da seta: pega a seta e o comeco do titulo
static const int KIT_VOLTAR_A    = 72;

// Chevron "<" (voltar) desenhado a traco, o espelho do kit_chevron.
void kit_chevron_voltar(lgfx::LovyanGFX& d, int cx, int cy, uint16_t cor);
void kit_cabecalho(lgfx::LovyanGFX& d, int x, int y, int largura, const char* titulo, bool com_seta,
                   uint16_t fundo = TEMA_FUNDO);

// TRILHO LATERAL (padrao de interface): coluna de paginas a esquerda, 90 px. Cada
// pagina e uma "vaga" da largura toda: pilula com o glifo em cima e o nome embaixo.
// A aberta leva a pilula TEMA_DESTAQUE_SUAVE e o glifo TEMA_DESTAQUE; as outras so o
// glifo, em TEMA_TEXTO_2. As vagas se espalham pela altura livre (ate
// KIT_TRILHO_VAGA_MAX cada) e a vaga INTEIRA e area de toque.
//   kit_trilho_desenhar(d, a, n, pagina, nomes, meu_glifo, pe);   // no desenho
//   const int i = kit_trilho_tocado(origem, n, pe, tx, ty);       // no toque
// 'pe' = pixels reservados embaixo para o que o app desenha depois (estado, marca);
// pontos de aviso e afins tambem ficam com o app, desenhados APOS o trilho (use
// kit_trilho_item_y para achar a vaga). No toque, 'origem' e a area com o canto em
// (0,0) quando tx,ty chegam relativos a area; tx,ty e 'a' no MESMO sistema.
// O trilho ocupa x de 0 a KIT_TRILHO_L da area; o conteudo comeca depois dele.
static const int KIT_TRILHO_L = 90, KIT_TRILHO_PILULA_L = 76, KIT_TRILHO_PILULA_A = 52,
                 KIT_TRILHO_ROTULO = 20, KIT_TRILHO_TOPO = 12, KIT_TRILHO_VAGA_MAX = 120;
// glifo da pagina i, centrado em (cx,cy), cabendo num quadrado 'lado'; 'fundo' = cor atras dele
typedef void (*kit_glifo_fn)(lgfx::LovyanGFX& d, int i, int cx, int cy, int lado, uint16_t cor, uint16_t fundo);
int  kit_trilho_vaga_a(const area_t& a, int n, int pe);          // altura de cada vaga (pe = px reservados embaixo)
int  kit_trilho_item_y(const area_t& a, int i, int n, int pe);   // topo da vaga i (desenho e toque usam esta)
void kit_trilho_desenhar(lgfx::LovyanGFX& d, const area_t& a, int n, int sel,
                         const char* const* nomes, kit_glifo_fn glifo, int pe);  // pinta TEMA_FUNDO na faixa KIT_TRILHO_L x a.altura e as n vagas
int  kit_trilho_tocado(const area_t& a, int n, int pe, int tx, int ty);  // indice da vaga sob (tx,ty) ou -1; tx,ty no MESMO sistema de 'a'
