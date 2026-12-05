// APP TAREFAS - pagina RESUMO.
//
// De cima para baixo:
//   1. titulo "Resumo" e, a direita, "no ar 2h14 · 31 tarefas";
//   2. quatro cartoes: CPU agora (com mini grafico), RAM interna livre, PSRAM
//      livre e a pilha mais justa. Deitado: uma linha de 4; em pe: grade 2x2;
//   3. dois cartoes: Apps abertos e Segurando o sono (pilulas). Deitado: lado a
//      lado; em pe: empilhados;
//   4. o cartao Eventos recentes, que ocupa o que sobrou (3 linhas deitado, ate
//      5 em pe). Tocar nele abre a pagina Eventos.
//
// A geometria sai de uma funcao so (geometria), usada pelo desenho e pelo
// toque: o toque recebe a area com o canto na origem e refaz a mesma conta.

#include "app_tarefas_interno.hpp"
#include "tab5_web.hpp"
#include "fundo.h"
#include "recursos.h"

static const int CARTAO_A   = 150;   // altura dos cartoes de numero
static const int PILULAS_A  = 130;   // altura dos cartoes de pilulas
static const int EV_LIN_A   = 40;    // altura de uma linha de evento no resumo
static const int PAD        = 16;    // recuo do conteudo dentro do cartao

typedef struct {
  int x, l;                 // coluna de conteudo (com margem)
  int y_num;                // topo dos cartoes de numero
  int n_col;                // 4 (deitado) ou 2 (em pe)
  int l_num;                // largura de cada cartao de numero
  int y_pil;                // topo dos cartoes de pilulas
  int l_pil;                // largura de cada um
  bool lado_a_lado;         // pilulas lado a lado (deitado)
  int y_pil2, x_pil2;       // posicao do segundo cartao de pilulas
  int y_ev, a_ev;           // cartao de eventos
} geo_t;

static geo_t geometria(const area_t& c)
{
  geo_t g;
  const bool pe = c.largura < c.altura;
  g.x = c.x + TEMA_MARGEM;
  g.l = c.largura - 2 * TEMA_MARGEM;
  g.y_num = c.y + 12 + TAR_TITULO_A + 8;
  if (pe) {
    g.n_col = 2;
    g.l_num = (g.l - TAR_GAP) / 2;
    g.y_pil = g.y_num + 2 * CARTAO_A + TAR_GAP + TAR_GAP;
    g.l_pil = g.l;
    g.lado_a_lado = false;
    g.y_pil2 = g.y_pil + PILULAS_A + TAR_GAP;
    g.x_pil2 = g.x;
    g.y_ev = g.y_pil2 + PILULAS_A + TAR_GAP;
  } else {
    g.n_col = 4;
    g.l_num = (g.l - 3 * TAR_GAP) / 4;
    g.y_pil = g.y_num + CARTAO_A + TAR_GAP;
    g.l_pil = (g.l - TAR_GAP) / 2;
    g.lado_a_lado = true;
    g.y_pil2 = g.y_pil;
    g.x_pil2 = g.x + g.l_pil + TAR_GAP;
    g.y_ev = g.y_pil + PILULAS_A + TAR_GAP;
  }
  g.a_ev = c.y + c.altura - TEMA_MARGEM - g.y_ev;   // sobra a margem de baixo (rodape)
  return g;
}

// ---------------------------------------------------------------------------
// Cartoes de numero
// ---------------------------------------------------------------------------
// Moldura comum: cartao, rotulo em cima e o numero grande.
static void cartao_numero(lgfx::LovyanGFX& d, int x, int y, int l, const char* rotulo,
                          const char* valor, uint16_t cor_valor)
{
  tar_cartao(d, x, y, l, CARTAO_A);
  tab5_escrever(d, rotulo, x + PAD, y + 12, TEMA_LETRA_LEGENDA, false, TEMA_TEXTO_2, TEMA_SUPERFICIE,
                top_left, l - 2 * PAD);
  tab5_escrever(d, valor, x + PAD, y + 36, TEMA_LETRA_GRANDE, false, cor_valor, TEMA_SUPERFICIE,
                top_left, l - 2 * PAD);
}

// Cartao de memoria: valor livre, barra e "de X".
static void cartao_memoria(lgfx::LovyanGFX& d, int x, int y, int l, const char* rotulo, const mon_mem_t& m)
{
  char v[24], t[40], tot[24];
  tar_bytes_curto(v, sizeof(v), m.livre);
  cartao_numero(d, x, y, l, rotulo, v, TEMA_TEXTO);
  const float frac = m.total ? (float)m.livre / (float)m.total : 0.0f;
  tar_barra(d, x + PAD, y + 104, l - 2 * PAD, 10, frac, tar_cor_folga(m.livre, m.total));
  tar_bytes_curto(tot, sizeof(tot), m.total);
  snprintf(t, sizeof(t), tr("de %s"), tot);
  tab5_escrever(d, t, x + PAD, y + 120, TEMA_LETRA_LEGENDA, false, TEMA_TEXTO_2, TEMA_SUPERFICIE,
                top_left, l - 2 * PAD);
}

static void cartao_cpu(lgfx::LovyanGFX& d, int x, int y, int l)
{
  char v[16];
  snprintf(v, sizeof(v), "%.0f%%", (double)tar_f.cpu);
  cartao_numero(d, x, y, l, tr("CPU agora"), v, TEMA_TEXTO);
  // Mini grafico do historico de 5 min, linha em TEMA_DESTAQUE.
  tar_grafico(d, x + PAD, y + 104, l - 2 * PAD, 34, tar_hist_cpu, tar_nhist, MON_HIST_N, 100.0f,
              TEMA_DESTAQUE, TEMA_SUPERFICIE);
}

static void cartao_pilha(lgfx::LovyanGFX& d, int x, int y, int l)
{
  // A menor folga de pilha entre todas as tarefas.
  int k = -1;
  for (int i = 0; i < tar_f.n; ++i) {
    if (k < 0 || tar_f.t[i].pilha_livre < tar_f.t[k].pilha_livre) { k = i; }
  }
  char v[16] = "—";
  uint16_t cor = TEMA_TEXTO;
  if (k >= 0) {
    tar_bytes_curto(v, sizeof(v), tar_f.t[k].pilha_livre);
    cor = tar_cor_pilha(tar_f.t[k].pilha_livre);
  }
  cartao_numero(d, x, y, l, tr("Pilha mais justa"), v, cor);
  if (k >= 0) {
    tab5_escrever(d, tar_f.t[k].nome, x + PAD, y + 110, TEMA_LETRA_CORPO, false, TEMA_TEXTO_2,
                  TEMA_SUPERFICIE, top_left, l - 2 * PAD);
  }
}

// ---------------------------------------------------------------------------
// Cartoes de pilulas
// ---------------------------------------------------------------------------
typedef struct { char txt[56]; uint16_t cor, fundo; } item_t;

// Desenha as pilulas em linhas que quebram; as que nao cabem viram "+N".
static void pilulas(lgfx::LovyanGFX& d, int x, int y, int l, int linhas_max, const item_t* it, int n)
{
  int px = x, py = y, linha = 0;
  for (int i = 0; i < n; ++i) {
    const int w = tar_largura_texto(d, it[i].txt, TEMA_LETRA_LEGENDA, false) + 28;
    if (px > x && px + w > x + l) { ++linha; px = x; py += TAR_PILULA_A + 8; }
    // Sem linha para ela: as que sobraram viram "+N", no canto do rotulo do cartao.
    if (linha >= linhas_max) {
      char mais[12];
      snprintf(mais, sizeof(mais), "+%d", n - i);
      tab5_escrever(d, mais, x + l, y - 28, TEMA_LETRA_LEGENDA, false, TEMA_TEXTO_2, TEMA_SUPERFICIE, top_right);
      return;
    }
    px += tar_pilula(d, px, py, it[i].txt, it[i].cor, it[i].fundo, l) + 8;
  }
}

// Apps abertos: o da tela e os de fundo (com o estado, se nao estao rodando bem).
static int juntar_apps(item_t* it, int max)
{
  int n = 0;
  snprintf(it[n].txt, sizeof(it[n].txt), "%s · %s", tr(APP_TAREFAS.nome), tr("na tela"));
  it[n].cor = TEMA_DESTAQUE; it[n].fundo = TEMA_DESTAQUE_SUAVE;
  ++n;

  fundo_info_t fi[FUNDO_LISTA_MAX];
  const int nf = sistema_fundo_listar(fi, FUNDO_LISTA_MAX);
  for (int j = 0; j < nf && n < max; ++j) {
    // Quem nao esta rodando de verdade diz o estado; rodando sem fazer nada ha
    // mais de 30 s tambem (o sistema fecha a que passa do prazo dela).
    char sem_uso[32];
    const char* estado = fi[j].estado == FUNDO_E_NA_FILA ? tr("na fila")
                       : fi[j].estado == FUNDO_E_TRAVADO ? tr("não responde")
                       : fi[j].estado == FUNDO_E_PARANDO ? tr("parando")
                                                         : nullptr;
    if (!estado && fi[j].sem_atividade_s > 30) {
      snprintf(sem_uso, sizeof(sem_uso), tr("sem uso há %us"), (unsigned)fi[j].sem_atividade_s);
      estado = sem_uso;
    }
    if (estado) { snprintf(it[n].txt, sizeof(it[n].txt), "%s · %s", fi[j].nome, estado); }
    else        { snprintf(it[n].txt, sizeof(it[n].txt), "%s · %s", fi[j].nome, tr("fundo")); }
    it[n].cor = (fi[j].estado == FUNDO_E_TRAVADO) ? TEMA_ALERTA : TEMA_TEXTO;
    it[n].fundo = TEMA_SUPERFICIE_ALTA;
    ++n;
  }
  // Cada app aberto no servidor web conta como rodando de fundo (no PC).
  const char* web[WEB_PARTES_MAX];
  const int nw = tab5_web_abertos(web, WEB_PARTES_MAX);
  for (int j = 0; j < nw && n < max; ++j) {
    snprintf(it[n].txt, sizeof(it[n].txt), tr("%s · no PC"), tr(web[j]));
    it[n].cor = TEMA_TEXTO; it[n].fundo = TEMA_SUPERFICIE_ALTA;
    ++n;
  }
  return n;
}

// O que segura o sono: os recursos em uso e quem os declarou.
static int juntar_recursos(item_t* it, int max)
{
  recurso_uso_t u[RECURSOS_MAX];
  const int nr = sistema_recursos(u, RECURSOS_MAX);
  int n = 0;
  for (int j = 0; j < nr && n < max; ++j) {
    snprintf(it[n].txt, sizeof(it[n].txt), "%s · %s", tr(sistema_recurso_nome(u[j].r)), u[j].quem);
    it[n].cor = TEMA_TEXTO; it[n].fundo = TEMA_SUPERFICIE_ALTA;
    ++n;
  }
  return n;
}

static void cartao_pilulas(lgfx::LovyanGFX& d, int x, int y, int l, const char* rotulo,
                           const item_t* it, int n, const char* vazio)
{
  tar_cartao(d, x, y, l, PILULAS_A);
  tab5_escrever(d, rotulo, x + PAD, y + 12, TEMA_LETRA_LEGENDA, false, TEMA_TEXTO_2, TEMA_SUPERFICIE,
                top_left, l - 2 * PAD);
  if (n == 0) {
    tab5_escrever(d, vazio, x + PAD, y + 52, TEMA_LETRA_CORPO, false, TEMA_TEXTO_3, TEMA_SUPERFICIE,
                  top_left, l - 2 * PAD);
    return;
  }
  pilulas(d, x + PAD, y + 40, l - 2 * PAD, 2, it, n);
}

// ---------------------------------------------------------------------------
// Eventos recentes
// ---------------------------------------------------------------------------
static void cartao_eventos(lgfx::LovyanGFX& d, int x, int y, int l, int a)
{
  tar_cartao(d, x, y, l, a);
  tab5_escrever(d, tr("Eventos recentes"), x + PAD, y + 12, TEMA_LETRA_LEGENDA, false, TEMA_TEXTO_2,
                TEMA_SUPERFICIE, top_left, l / 2);
  tab5_escrever(d, tr("ver todos"), x + l - PAD - 28, y + 12, TEMA_LETRA_LEGENDA, false, TEMA_DESTAQUE,
                TEMA_SUPERFICIE, top_right);
  kit_chevron(d, x + l - PAD - 10, y + 12 + TEMA_LETRA_LEGENDA / 2, TEMA_DESTAQUE);

  const bool pe = d.width() < d.height();
  const int maximo = pe ? 5 : 3;
  int linhas = (a - 48) / EV_LIN_A;   // o que couber
  if (linhas > maximo) { linhas = maximo; }
  if (tar_nev == 0) {
    tab5_escrever(d, tr("Nenhum evento — tudo dentro dos limites"), x + PAD, y + 54, TEMA_LETRA_CORPO, false,
                  TEMA_TEXTO_3, TEMA_SUPERFICIE, top_left, l - 2 * PAD);
    return;
  }
  for (int k = 0; k < linhas && k < tar_nev; ++k) {
    const int ly = y + 44 + k * EV_LIN_A;
    char h[24], t[112];
    tar_ha_quanto(h, sizeof(h), tar_f.uptime_s, tar_ev[k].uptime_s);
    snprintf(t, sizeof(t), "%s · %s", h, tar_ev[k].texto);
    d.fillCircle(x + PAD + 7, ly + EV_LIN_A / 2, 7, tar_cor_evento(tar_ev[k].texto));
    tab5_escrever(d, t, x + PAD + 24, ly + (EV_LIN_A - TEMA_LETRA_CORPO) / 2, TEMA_LETRA_CORPO, false,
                  TEMA_TEXTO, TEMA_SUPERFICIE, top_left, l - 2 * PAD - 24);
  }
}

// ---------------------------------------------------------------------------
// Pagina
// ---------------------------------------------------------------------------
void tar_resumo_desenhar(lgfx::LovyanGFX& d, const area_t& c)
{
  const geo_t g = geometria(c);

  // Titulo e, a direita, ha quanto tempo esta no ar e quantas tarefas.
  char up[24], txt[64];
  tar_uptime_txt(up, sizeof(up), tar_f.uptime_s);
  snprintf(txt, sizeof(txt), tr("no ar %s · %d tarefas"), up, tar_f.n);
  const int y_t = c.y + 12;
  tab5_escrever(d, txt, g.x + g.l, y_t + 16, TEMA_LETRA_CORPO, false, TEMA_TEXTO_2, TEMA_FUNDO, top_right);
  const int l_dir = tar_largura_texto(d, txt, TEMA_LETRA_CORPO, false);
  tar_titulo_pagina(d, g.x, y_t, g.l - l_dir - TAR_GAP, tr("Resumo"));

  // Quatro cartoes de numero: o indice diz a coluna e a linha (1 linha de 4 ou grade 2x2).
  for (int k = 0; k < 4; ++k) {
    const int col = k % g.n_col, lin = k / g.n_col;
    const int x = g.x + col * (g.l_num + TAR_GAP);
    const int y = g.y_num + lin * (CARTAO_A + TAR_GAP);
    switch (k) {
      case 0: cartao_cpu(d, x, y, g.l_num); break;
      case 1: cartao_memoria(d, x, y, g.l_num, tr("RAM interna livre"), tar_f.ram); break;
      case 2: cartao_memoria(d, x, y, g.l_num, tr("PSRAM livre"), tar_f.psram); break;
      default: cartao_pilha(d, x, y, g.l_num); break;
    }
  }

  item_t it[TAR_N_PILULAS];
  int n = juntar_apps(it, TAR_N_PILULAS);
  cartao_pilulas(d, g.x, g.y_pil, g.l_pil, tr("Apps abertos"), it, n, "");
  n = juntar_recursos(it, TAR_N_PILULAS);
  cartao_pilulas(d, g.x_pil2, g.y_pil2, g.l_pil, tr("Segurando o sono"), it, n, tr("nenhum"));

  if (g.a_ev >= 96) { cartao_eventos(d, g.x, g.y_ev, g.l, g.a_ev); }
}

// Tocar no cartao de eventos leva a pagina Eventos.
void tar_resumo_tocar(const area_t& c, int x, int y)
{
  const geo_t g = geometria(c);
  if (g.a_ev >= 96 && tab5_dentro(x, y, g.x, g.y_ev, g.l, g.a_ev)) {
    tar_ir_para_pagina(TAR_PAG_EVENTOS);
  }
}
