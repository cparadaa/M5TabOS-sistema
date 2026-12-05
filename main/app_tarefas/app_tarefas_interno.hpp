// O que os arquivos do app Tarefas (app_tarefas.cpp e app_tarefas_*.cpp)
// compartilham: tipos, constantes, estado e as pecas de desenho usadas por mais
// de uma pagina. So para eles: nenhum outro app inclui este header.
//
// O app foi partido por assunto:
//   app_tarefas.cpp          registro, estado, geometria, trilho, despacho de desenho e toque
//   app_tarefas_resumo.cpp   pagina Resumo (cartoes de CPU, memoria, pilha, apps, eventos)
//   app_tarefas_lista.cpp    pagina Tarefas: filtros, ordem, lista e detalhe
//   app_tarefas_memoria.cpp  pagina Memoria: RAM, PSRAM, programa e grafico de 5 min
//   app_tarefas_eventos.cpp  pagina Eventos: a lista de tudo que o monitor registrou
//
// TODOS os simbolos que cruzam arquivos levam o prefixo tar_: o app Mesh e os
// outros tem simbolos globais com nomes curtos (em_pe, s_pag...) e o linker nao
// perdoa dois iguais.
#pragma once

#include "app.h"
#include "idioma.h"
#include "tab5_tema.hpp"
#include "tab5_ui.hpp"
#include "tab5_monitor.hpp"
#include "tab5_memoria.hpp"   // mem_nivel_t e os limiares de atencao
#include "tab5_donos.hpp"     // dono_tipo_t (cor e nome do dono da tarefa)
#include "kit.hpp"            // trilho, cabecalho com seta, chevron
#include "lista.hpp"
#include "esp_attr.h"           // EXT_RAM_BSS_ATTR: estado grande na PSRAM
#include <stdio.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Constantes
// ---------------------------------------------------------------------------
// A ORDEM IMPORTA: e a do trilho e a do indice do glifo (tar_glifo).
typedef enum { TAR_PAG_RESUMO = 0, TAR_PAG_TAREFAS, TAR_PAG_MEMORIA, TAR_PAG_EVENTOS, TAR_PAG_TOTAL } tar_pagina_t;

static const int TAR_TRILHO_PE = 12;                 // folga que o trilho reserva embaixo
static const int TAR_GAP       = TEMA_ESPACO_4;      // espaco entre cartoes (16)
static const int TAR_TITULO_A  = 56;                 // faixa do titulo da pagina
static const int TAR_LINHA_A   = 72;                 // linha tocavel da lista (= TEMA_TOQUE_MIN)
static const int TAR_PILULA_A  = 36;                 // altura de uma pilula de texto
static const int TAR_N_PILULAS = 12;                 // pilulas por cartao (as que passam viram "+N")

// ---------------------------------------------------------------------------
// Estado compartilhado (definido em app_tarefas.cpp)
// ---------------------------------------------------------------------------
extern mon_foto_t   tar_f;                          // a foto que a tela mostra (PSRAM)
extern bool         tar_atrasado;                   // foto com mais de 5 s: "monitor sem amostra"
extern mon_evento_t tar_ev[MON_EVENTOS_N];          // eventos, do mais novo ao mais antigo
extern int          tar_nev;
extern float        tar_hist_cpu[MON_HIST_N];       // CPU % dos ultimos 5 min, antigo -> novo
extern uint32_t     tar_hist_ram[MON_HIST_N];       // RAM interna livre dos ultimos 5 min
extern int          tar_nhist;

// Os dados que as paginas Resumo e Memoria precisam do historico.
extern const app_t APP_TAREFAS;

// ---------------------------------------------------------------------------
// Funcoes de app_tarefas.cpp usadas pelas paginas
// ---------------------------------------------------------------------------
bool   tar_em_pe(const area_t& a);
void   tar_ir_para_pagina(tar_pagina_t p);
// Retangulo de uma pagina com trilho: a area menos a faixa do trilho.
area_t tar_area_corpo(const area_t& a);
// Pedidos de redesenho vindos do toque: repintar o conteudo (a moldura fica) ou a pagina inteira.
void   tar_pedir_repintar(void);
void   tar_pedir_completo(void);

// Pecas de desenho (x, y de TELA).
void tar_cartao(lgfx::LovyanGFX& d, int x, int y, int l, int a, uint16_t cor = TEMA_SUPERFICIE);
void tar_barra(lgfx::LovyanGFX& d, int x, int y, int l, int h, float fracao, uint16_t cor);
int  tar_largura_texto(lgfx::LovyanGFX& d, const char* t, int px, bool negrito);
// Pilula (cantos redondos) com o texto dentro; devolve a largura.
int  tar_pilula(lgfx::LovyanGFX& d, int x, int y, const char* t, uint16_t cor_texto, uint16_t fundo, int max_l);
// Linha do grafico: 'n' pontos de 'v' (antigo -> novo) numa janela de 'cap' pontos,
// alinhados a direita, escala 0..ymax. ref >= 0 desenha a linha tracejada de referencia.
void tar_grafico(lgfx::LovyanGFX& d, int x, int y, int l, int a, const float* v, int n, int cap,
                 float ymax, uint16_t cor, uint16_t fundo, float ref = -1.0f);
void tar_titulo_pagina(lgfx::LovyanGFX& d, int x, int y, int l, const char* titulo);
// "há 3 min", "há 2 h 05"... a partir do uptime.
void tar_ha_quanto(char* buf, size_t n, uint32_t agora, uint32_t em);
// "312 KB", "4.2 MB", "812 B": curto, para numero grande.
void tar_bytes_curto(char* buf, size_t n, uint32_t b);
void tar_uptime_txt(char* buf, size_t n, uint32_t s);
uint16_t tar_cor_dono(int tipo);
uint16_t tar_cor_nivel(int nivel);
uint16_t tar_cor_pilha(uint32_t livre);
uint16_t tar_cor_folga(uint32_t livre, uint32_t total);
uint16_t tar_cor_evento(const char* texto);

// ---------------------------------------------------------------------------
// Paginas (cada uma no seu arquivo). 'c' = o retangulo da pagina (de TELA no
// desenho; relativo a area no toque - e a mesma conta nos dois).
// ---------------------------------------------------------------------------
void tar_resumo_desenhar(lgfx::LovyanGFX& d, const area_t& c);
void tar_resumo_tocar(const area_t& c, int x, int y);

void tar_memoria_desenhar(lgfx::LovyanGFX& d, const area_t& c);

void tar_eventos_abrir(void);
void tar_eventos_desenhar(lgfx::LovyanGFX& d, const area_t& c, bool tudo);
bool tar_eventos_arrastar(int x, int y, bool pressionado);
void tar_eventos_esconder(void);

void tar_lista_abrir(void);                          // ao abrir o app: estado limpo
void tar_lista_atualizar(const area_t& a);           // refaz filtro/ordem; confere a escolha
bool tar_lista_na_frente(const area_t& a);           // em pe: o detalhe cobre a tela
void tar_lista_voltar(void);                         // em pe: fecha o detalhe
void tar_lista_ao_girar(void);
void tar_lista_desenhar(lgfx::LovyanGFX& d, const area_t& a, const area_t& c, bool tudo);
void tar_lista_tocar(const area_t& a, const area_t& c, int x, int y);
bool tar_lista_arrastar(int x, int y, bool pressionado);
void tar_lista_esconder(void);
bool tar_lista_armado(void);
