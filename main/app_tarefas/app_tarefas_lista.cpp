// APP TAREFAS - pagina TAREFAS: a lista e o detalhe de uma tarefa.
//
// MOLDE C (lista + detalhe) do padrao de interface:
//   - DEITADO: a coluna da lista (520 px) e o detalhe ao lado, na mesma tela.
//   - EM PE: so a lista; tocar numa tarefa abre o detalhe em TELA CHEIA (sem
//     trilho), com cabecalho de seta + nome. A seta ou a tecla ESC volta.
//
// A coluna da lista, de cima para baixo: titulo; filtros em pilulas (Todas,
// Apps, Servicos, Sistema - cada um com a contagem); a linha "Ordem: CPU" (o
// toque alterna CPU -> Pilha -> Nome) com a acao "Zerar picos" a direita (pede
// um segundo toque em 4 s); e a lista rolavel de linhas de 72 px.
//
// A TAREFA ESCOLHIDA E GUARDADA PELO NUMERO (xTaskNumber), nao pelo indice: a
// lista se reordena a cada foto (a ordem por CPU muda toda hora) e o indice
// passaria a apontar para outra tarefa.
//
// A geometria sai de uma funcao so (geometria / geometria_detalhe), usada pelo
// desenho e pelo toque: o toque recebe a area com o canto na origem e refaz a
// mesma conta.

#include "app_tarefas_interno.hpp"
#include "esp_timer.h"
#include <strings.h>   // strcasecmp

static const int FILTROS_N   = 4;
static const int BANDA_A     = TAR_LINHA_A;   // altura (e alvo de toque) da faixa de filtros e da de ordem
static const int PAD         = 16;
static const int LISTA_L     = 520;           // a coluna da lista, deitado
static const int CAB_A       = KIT_CABECALHO_A;
static const uint32_t CONFIRMA_MS = 4000;     // segundo toque do "Zerar picos"

// ---------------------------------------------------------------------------
// Estado
// ---------------------------------------------------------------------------
static lista_t     s_lista;
EXT_RAM_BSS_ATTR static int s_ord[MON_MAX_TAREFAS];    // indices em tar_f.t, ja filtrados e ordenados
static int         s_nord = 0;
static int         s_cont[FILTROS_N];         // quantas tarefas cada filtro pega
static UBaseType_t s_sel = 0;                 // numero da tarefa escolhida (0 = nenhuma)
static bool        s_det_frente = false;      // em pe: o detalhe cobre a tela
static int         s_filtro = 0;              // 0 todas, 1 apps (APP+FUNDO), 2 servicos, 3 sistema
static int         s_ordem = 0;               // 0 CPU, 1 pilha, 2 nome
static int64_t     s_armado_ms = 0;           // quando o "Zerar picos" foi armado (0 = desarmado)
EXT_RAM_BSS_ATTR static float s_hist_t[MON_HIST_TAREFA_N];

static int64_t agora_ms(void) { return esp_timer_get_time() / 1000; }

static bool eh_idle(const mon_tarefa_t& m) { return strncmp(m.nome, "IDLE", 4) == 0; }

static bool no_filtro(const mon_tarefa_t& m, int f)
{
  switch (f) {
    case 1:  return m.tipo == DONO_APP || m.tipo == DONO_FUNDO;
    case 2:  return m.tipo == DONO_SERVICO;
    case 3:  return m.tipo == DONO_SISTEMA;
    default: return true;
  }
}

// -1: a vem antes de b.
static int comparar(const mon_tarefa_t& a, const mon_tarefa_t& b)
{
  if (s_ordem == 1) { return a.pilha_livre < b.pilha_livre ? -1 : a.pilha_livre > b.pilha_livre ? 1 : 0; }
  if (s_ordem == 2) { return strcasecmp(a.nome, b.nome); }
  const float pa = eh_idle(a) ? -1.0f : a.pct, pb = eh_idle(b) ? -1.0f : b.pct;   // IDLE por ultimo
  return pa > pb ? -1 : pa < pb ? 1 : 0;
}

static int achar(UBaseType_t numero)
{
  for (int i = 0; i < tar_f.n; ++i) { if (tar_f.t[i].numero == numero) { return i; } }
  return -1;
}

// ---------------------------------------------------------------------------
// Geometria
// ---------------------------------------------------------------------------
typedef struct {
  bool lado;                // deitado: lista e detalhe lado a lado
  int  lx, ll;              // coluna da lista
  int  y_fil, y_ord;        // faixas de filtros e de ordem
  int  y_lista, a_lista;    // janela da lista
  int  dx, dl, dy;          // coluna do detalhe (deitado)
} geo_t;

// 'c' = a pagina (a area menos o trilho).
static geo_t geometria(const area_t& c)
{
  geo_t g;
  g.lado = c.largura > c.altura;
  g.lx = c.x + TEMA_MARGEM;
  g.ll = g.lado ? LISTA_L : c.largura - 2 * TEMA_MARGEM;
  g.y_fil = c.y + 12 + TAR_TITULO_A;
  g.y_ord = g.y_fil + BANDA_A;
  g.y_lista = g.y_ord + BANDA_A;
  g.a_lista = c.y + c.altura - TEMA_MARGEM - g.y_lista;
  g.dx = g.lx + g.ll + TAR_GAP;
  g.dl = c.x + c.largura - TEMA_MARGEM - g.dx;
  g.dy = c.y + 12;
  return g;
}

// Os blocos do detalhe, de cima para baixo. 'y' = topo; 'titulo' = o nome da
// tarefa vai como titulo dentro dele (deitado); em pe o nome ja esta no cabecalho.
typedef struct { int y_sub, y_cpu, y_pil, y_inf, y_act; } geo_det_t;
static const int CPU_A = 120, PIL_A = 90, INF_A = 80;
static geo_det_t geometria_detalhe(int y, bool titulo)
{
  geo_det_t g;
  g.y_sub = y + (titulo ? 52 : 0);
  g.y_cpu = g.y_sub + 34;
  g.y_pil = g.y_cpu + CPU_A + 8;
  g.y_inf = g.y_pil + PIL_A + 8;
  g.y_act = g.y_inf + INF_A + 8;
  return g;
}

// O detalhe em tela cheia (em pe): sob o cabecalho de seta.
static void area_detalhe_cheio(const area_t& a, int* x, int* y, int* l)
{
  *x = a.x + TEMA_MARGEM;
  *y = a.y + CAB_A + 8;
  *l = a.largura - 2 * TEMA_MARGEM;
}

// ---------------------------------------------------------------------------
// Dados
// ---------------------------------------------------------------------------
bool tar_lista_na_frente(const area_t& a)
{
  return tar_em_pe(a) && s_det_frente && s_sel != 0;
}

// Refaz filtro e ordem da foto atual e confere a escolha.
void tar_lista_atualizar(const area_t& a)
{
  if (s_armado_ms && agora_ms() - s_armado_ms > CONFIRMA_MS) { s_armado_ms = 0; }   // passou os 4 s

  for (int f = 0; f < FILTROS_N; ++f) { s_cont[f] = 0; }
  s_nord = 0;
  for (int i = 0; i < tar_f.n; ++i) {
    const mon_tarefa_t& m = tar_f.t[i];
    for (int f = 0; f < FILTROS_N; ++f) { if (no_filtro(m, f)) { ++s_cont[f]; } }
    if (no_filtro(m, s_filtro)) {
      // Insercao ordenada (no maximo 64 itens): estavel e simples.
      int k = s_nord++;
      while (k > 0 && comparar(m, tar_f.t[s_ord[k - 1]]) < 0) { s_ord[k] = s_ord[k - 1]; --k; }
      s_ord[k] = i;
    }
  }

  const bool pe = tar_em_pe(a);
  if (s_sel && pe && s_det_frente && achar(s_sel) < 0) {   // a tarefa terminou: volta para a lista
    s_det_frente = false;
    s_sel = 0;
  }
  if (!s_sel && !pe && s_nord > 0) { s_sel = tar_f.t[s_ord[0]].numero; }   // deitado: o detalhe nunca fica vazio
}

void tar_lista_ao_girar(void)
{
  s_det_frente = false;   // a moldura muda: volta para a lista
}

void tar_lista_voltar(void)
{
  tar_lista_esconder();   // tambem fecha o detalhe
  tar_pedir_completo();
}

void tar_lista_esconder(void)
{
  s_det_frente = false;
  lista_esconder(&s_lista);
}

bool tar_lista_armado(void) { return s_armado_ms != 0; }

bool tar_lista_arrastar(int x, int y, bool pressionado)
{
  if (tar_lista_na_frente(sistema_area())) { return false; }
  return lista_arrastar(&s_lista, x, y, pressionado);
}

// ---------------------------------------------------------------------------
// A lista
// ---------------------------------------------------------------------------
static int item_altura(int, void*) { return TAR_LINHA_A; }

static void item_desenhar(lgfx::LovyanGFX& d, int i, int x, int y, int largura, void*)
{
  if (i < 0 || i >= s_nord) { return; }
  const mon_tarefa_t& m = tar_f.t[s_ord[i]];
  const bool sel = (m.numero == s_sel);
  const uint16_t fundo = sel ? TEMA_DESTAQUE_SUAVE : TEMA_FUNDO;
  d.fillRect(x, y, largura, TAR_LINHA_A, TEMA_FUNDO);
  if (sel) { d.fillRoundRect(x, y + 4, largura, TAR_LINHA_A - 8, TEMA_RAIO_M, fundo); }

  const int cy = y + TAR_LINHA_A / 2;
  d.fillCircle(x + 24, cy, 8, tar_cor_dono(m.tipo));

  // A direita: barrinha de CPU e o numero ("—" para o IDLE, que nao e uso).
  const bool idle = eh_idle(m);
  char pct[12];
  if (idle) { snprintf(pct, sizeof(pct), "—"); }
  else      { snprintf(pct, sizeof(pct), "%.0f%%", (double)m.pct); }
  const int xp = x + largura - PAD;
  tab5_escrever(d, pct, xp, cy - 12, 24, false, TEMA_TEXTO_2, fundo, top_right);
  const int bl = 90, bx = xp - 64 - 10 - bl;
  if (!idle) { tar_barra(d, bx, cy - 5, bl, 10, m.pct / 100.0f, TEMA_DESTAQUE); }

  tab5_escrever(d, m.nome, x + 48, cy - 14, TEMA_LETRA_CORPO, false, TEMA_TEXTO, fundo, top_left, bx - (x + 48) - 12);
}

// Ao abrir o app: estado limpo e a lista ligada aos seus callbacks.
void tar_lista_abrir(void)
{
  lista_definir(&s_lista, ROLAGEM_INICIO, 0, item_altura, item_desenhar, nullptr);
  s_sel = 0;
  s_det_frente = false;
  s_filtro = 0;
  s_ordem = 0;
  s_armado_ms = 0;
  s_nord = 0;
}

static void faixa_filtros(lgfx::LovyanGFX& d, const geo_t& g)
{
  static const char* const NOMES[FILTROS_N] = { N_("Todas"), N_("Apps"), N_("Serviços"), N_("Sistema") };
  const int pw = (g.ll - 3 * 8) / FILTROS_N;
  d.fillRect(g.lx, g.y_fil, g.ll, BANDA_A, TEMA_FUNDO);
  for (int k = 0; k < FILTROS_N; ++k) {
    char t[40];
    snprintf(t, sizeof(t), "%s %d", tr(NOMES[k]), s_cont[k]);
    const bool sel = (k == s_filtro);
    const uint16_t fundo = sel ? TEMA_DESTAQUE_SUAVE : TEMA_SUPERFICIE_ALTA;
    const int px = g.lx + k * (pw + 8), py = g.y_fil + (BANDA_A - 48) / 2;
    d.fillRoundRect(px, py, pw, 48, 24, fundo);
    tab5_escrever(d, t, px + pw / 2, py + (48 - TEMA_LETRA_LEGENDA) / 2, TEMA_LETRA_LEGENDA, sel,
                  sel ? TEMA_DESTAQUE : TEMA_TEXTO_2, fundo, top_center, pw - 8);
  }
}

static void faixa_ordem(lgfx::LovyanGFX& d, const geo_t& g)
{
  static const char* const ORDENS[3] = { N_("CPU"), N_("Pilha"), N_("Nome") };
  d.fillRect(g.lx, g.y_ord, g.ll, BANDA_A, TEMA_FUNDO);
  char t[40];
  snprintf(t, sizeof(t), tr("Ordem: %s"), tr(ORDENS[s_ordem]));
  const int ty = g.y_ord + (BANDA_A - TEMA_LETRA_CORPO) / 2;
  tab5_escrever(d, t, g.lx + 4, ty, TEMA_LETRA_CORPO, false, TEMA_TEXTO_2, TEMA_FUNDO);
  // Setinha para baixo ("▾") a traco: a fonte pode nao ter o glifo.
  const int sx = g.lx + 4 + tar_largura_texto(d, t, TEMA_LETRA_CORPO, false) + 14, sy = g.y_ord + BANDA_A / 2;
  d.fillTriangle(sx - 7, sy - 4, sx + 7, sy - 4, sx, sy + 5, TEMA_TEXTO_2);

  // Acao a direita: Zerar picos (todos), com confirmacao.
  const bool armado = s_armado_ms != 0;
  tab5_escrever(d, armado ? tr("toque de novo") : tr("Zerar picos"), g.lx + g.ll - 4, ty, TEMA_LETRA_CORPO, false,
                armado ? TEMA_PERIGO : TEMA_DESTAQUE, TEMA_FUNDO, top_right);
}

// ---------------------------------------------------------------------------
// O detalhe
// ---------------------------------------------------------------------------
static const char* nome_dono(int tipo)
{
  switch (tipo) {
    case DONO_APP:     return tr("App");
    case DONO_FUNDO:   return tr("App em fundo");
    case DONO_SERVICO: return tr("Serviço");
    default:           return tr("Sistema");
  }
}

static const char* nome_estado(uint8_t e)
{
  switch (e) {
    case 0:  return tr("rodando");
    case 1:  return tr("pronta");
    case 2:  return tr("esperando");
    case 3:  return tr("suspensa");
    default: return tr("apagada");
  }
}

static void detalhe_desenhar(lgfx::LovyanGFX& d, int x, int y, int l, bool titulo, int idx)
{
  const mon_tarefa_t& m = tar_f.t[idx];
  const geo_det_t g = geometria_detalhe(y, titulo);
  char t[96], t2[48];

  if (titulo) {
    tab5_escrever(d, m.nome, x, y + 4, TEMA_LETRA_TITULO, true, TEMA_TEXTO, TEMA_FUNDO, top_left, l);
  }
  // "Servico · nucleo 1 · prioridade 5"
  if (m.core == tskNO_AFFINITY) { snprintf(t2, sizeof(t2), "%s", tr("qualquer")); }
  else                          { snprintf(t2, sizeof(t2), "%d", (int)m.core + 1); }
  snprintf(t, sizeof(t), tr("%s · núcleo %s · prioridade %u"), nome_dono(m.tipo), t2, (unsigned)m.prioridade);
  d.fillRect(x, g.y_sub, l, 30, TEMA_FUNDO);
  tab5_escrever(d, t, x, g.y_sub, 24, false, TEMA_TEXTO_2, TEMA_FUNDO, top_left, l);

  // ---- CPU: agora, pico e o grafico dos ultimos 60 s ----------------------
  tar_cartao(d, x, g.y_cpu, l, CPU_A);
  tab5_escrever(d, tr("CPU"), x + PAD, g.y_cpu + 12, TEMA_LETRA_LEGENDA, false, TEMA_TEXTO_2, TEMA_SUPERFICIE);
  snprintf(t, sizeof(t), tr("agora %.1f%%"), (double)m.pct);
  tab5_escrever(d, t, x + PAD, g.y_cpu + 36, TEMA_LETRA_SUBTITULO, false, TEMA_TEXTO, TEMA_SUPERFICIE);
  snprintf(t, sizeof(t), tr("pico %.1f%%"), (double)m.pct_pico);
  tab5_escrever(d, t, x + PAD, g.y_cpu + 76, TEMA_LETRA_CORPO, false,
                m.pct_pico > 60 ? TEMA_ALERTA : TEMA_TEXTO_2, TEMA_SUPERFICIE);
  const int n = tab5_monitor_hist_tarefa(m.numero, s_hist_t, MON_HIST_TAREFA_N);
  float maximo = 10.0f;   // escala automatica: a curva de uma tarefa quieta nao fica achatada
  for (int k = 0; k < n; ++k) { if (s_hist_t[k] * 1.25f > maximo) { maximo = s_hist_t[k] * 1.25f; } }
  if (maximo > 100.0f) { maximo = 100.0f; }
  const int gx = x + (l > 420 ? 230 : l * 45 / 100), gl = x + l - PAD - gx;
  tar_grafico(d, gx, g.y_cpu + 12, gl, 78, s_hist_t, n, MON_HIST_TAREFA_N, maximo, TEMA_DESTAQUE, TEMA_SUPERFICIE);
  tab5_escrever(d, tr("últimos 60 s"), x + l - PAD, g.y_cpu + 94, TEMA_LETRA_LEGENDA, false, TEMA_TEXTO_2,
                TEMA_SUPERFICIE, top_right);

  // ---- Pilha: so o menor valor ja visto (o tamanho total nao e medido) -----
  tar_cartao(d, x, g.y_pil, l, PIL_A);
  tab5_escrever(d, tr("Pilha: menor folga já vista"), x + PAD, g.y_pil + 12, TEMA_LETRA_LEGENDA, false,
                TEMA_TEXTO_2, TEMA_SUPERFICIE, top_left, l - 2 * PAD);
  tar_bytes_curto(t, sizeof(t), m.pilha_livre);
  tab5_escrever(d, t, x + PAD, g.y_pil + 34, TEMA_LETRA_SUBTITULO, false, tar_cor_pilha(m.pilha_livre), TEMA_SUPERFICIE);
  // Barra relativa a 4 KB: so uma regua de leitura, nao ha tamanho total para comparar.
  tar_barra(d, x + PAD, g.y_pil + 72, l - 2 * PAD, 10, (float)m.pilha_livre / 4096.0f,
            m.pilha_livre < 512 ? TEMA_PERIGO : m.pilha_livre < 1024 ? TEMA_ALERTA : TEMA_SUCESSO);

  // ---- Dono, onde a pilha mora e o estado ---------------------------------
  tar_cartao(d, x, g.y_inf, l, INF_A);
  const int cl = (l - 2 * PAD) / 3;
  const char* rot[3] = { tr("Dono"), tr("Pilha em"), tr("Estado") };
  const char* val[3] = { m.dono[0] ? m.dono : nome_dono(m.tipo), m.pilha_psram ? "PSRAM" : "SRAM", nome_estado(m.estado) };
  for (int k = 0; k < 3; ++k) {
    const int cx = x + PAD + k * cl;
    tab5_escrever(d, rot[k], cx, g.y_inf + 12, TEMA_LETRA_LEGENDA, false, TEMA_TEXTO_2, TEMA_SUPERFICIE);
    tab5_escrever(d, val[k], cx, g.y_inf + 40, TEMA_LETRA_CORPO, false, TEMA_TEXTO, TEMA_SUPERFICIE, top_left, cl - 8);
  }

  // ---- Acao: zerar o pico so desta tarefa ---------------------------------
  tar_cartao(d, x, g.y_act, l, TAR_LINHA_A);
  tab5_escrever(d, tr("Zerar pico desta tarefa"), x + PAD, g.y_act + (TAR_LINHA_A - TEMA_LETRA_CORPO) / 2,
                TEMA_LETRA_CORPO, false, TEMA_DESTAQUE, TEMA_SUPERFICIE, top_left, l - 2 * PAD - 30);
  kit_chevron(d, x + l - PAD - 10, g.y_act + TAR_LINHA_A / 2, TEMA_DESTAQUE);
}

// A escolhida sumiu (deitado) ou ainda nao ha escolha.
static void detalhe_vazio(lgfx::LovyanGFX& d, int x, int y, int l, bool terminou)
{
  tab5_escrever(d, terminou ? tr("a tarefa terminou") : tr("Escolha uma tarefa"), x + l / 2, y + 80,
                TEMA_LETRA_CORPO, false, TEMA_TEXTO_3, TEMA_FUNDO, top_center, l);
}

// ---------------------------------------------------------------------------
// Desenho
// ---------------------------------------------------------------------------
// 'tudo' = foto nova ou pagina nova; senao so a rolagem da lista.
void tar_lista_desenhar(lgfx::LovyanGFX& d, const area_t& a, const area_t& c, bool tudo)
{
  // DETALHE EM TELA CHEIA (em pe): sem trilho, cabecalho com seta e o nome.
  if (tar_lista_na_frente(a)) {
    lista_esconder(&s_lista);
    if (!tudo) { return; }
    const int idx = achar(s_sel);
    d.fillRect(a.x, a.y, a.largura, a.altura - TEMA_MARGEM, TEMA_FUNDO);
    kit_cabecalho(d, a.x, a.y, a.largura, idx >= 0 ? tar_f.t[idx].nome : tr("Tarefa"), true);
    int x, y, l;
    area_detalhe_cheio(a, &x, &y, &l);
    if (idx >= 0) { detalhe_desenhar(d, x, y, l, false, idx); }
    else          { detalhe_vazio(d, x, y, l, true); }
    return;
  }

  const geo_t g = geometria(c);
  const area_t janela = { g.lx, g.y_lista, g.ll, g.a_lista };
  if (!tudo) {
    lista_desenhar(&s_lista, d, janela, TEMA_FUNDO, false);
    return;
  }

  // Coluna da lista: titulo, filtros, ordem e as linhas.
  d.fillRect(g.lx, c.y + 12, g.ll, TAR_TITULO_A, TEMA_FUNDO);
  tar_titulo_pagina(d, g.lx, c.y + 12, g.ll, tr("Tarefas"));
  faixa_filtros(d, g);
  faixa_ordem(d, g);
  lista_itens_mudaram(&s_lista, s_nord);
  lista_desenhar(&s_lista, d, janela, TEMA_FUNDO, true);

  // Deitado: o detalhe ao lado (a coluna inteira e repintada: a tarefa pode ter mudado).
  if (g.lado) {
    d.fillRect(g.dx, c.y, g.dl, c.altura - TEMA_MARGEM, TEMA_FUNDO);
    const int idx = s_sel ? achar(s_sel) : -1;
    if (idx >= 0) { detalhe_desenhar(d, g.dx, g.dy, g.dl, true, idx); }
    else          { detalhe_vazio(d, g.dx, g.dy, g.dl, s_sel != 0); }
  }
}

// ---------------------------------------------------------------------------
// Toque
// ---------------------------------------------------------------------------
static void zerar_pico_da_escolhida(void)
{
  if (s_sel) { tab5_monitor_zerar_pico_tarefa(s_sel); }
  tar_pedir_repintar();
}

void tar_lista_tocar(const area_t& a, const area_t& c, int x, int y)
{

  // DETALHE EM TELA CHEIA: a seta (alvo de 200 x 72, pega o comeco do titulo) e a acao.
  if (tar_lista_na_frente(a)) {
    if (tab5_dentro(x, y, a.x, a.y, KIT_VOLTAR_L, KIT_VOLTAR_A)) { tar_lista_voltar(); return; }
    int dx, dy, dl;
    area_detalhe_cheio(a, &dx, &dy, &dl);
    const geo_det_t gd = geometria_detalhe(dy, false);
    if (tab5_dentro(x, y, dx, gd.y_act, dl, TAR_LINHA_A)) { zerar_pico_da_escolhida(); }
    return;
  }

  const geo_t g = geometria(c);

  // FIM DE ARRASTE NAO E CLIQUE: pergunta a lista PRIMEIRO. Um arraste que
  // termina em cima dos filtros ou do "Zerar picos" nao pode acionar nada (e a
  // pergunta tambem zera o arraste, senao o proximo toque seria recusado).
  const int item = lista_item_tocado(&s_lista, x, y, nullptr);
  if (item == LISTA_ARRASTE) { return; }

  // Filtros: a faixa inteira de 72 px e toque; cada pilula pega a sua fatia.
  if (tab5_dentro(x, y, g.lx, g.y_fil, g.ll, BANDA_A)) {
    const int pw = (g.ll - 3 * 8) / FILTROS_N;
    int k = (x - g.lx) / (pw + 8);
    if (k >= FILTROS_N) { k = FILTROS_N - 1; }
    if (k != s_filtro) {
      s_filtro = k;
      lista_ao_inicio(&s_lista);
    }
    tar_pedir_repintar();
    return;
  }

  // Ordem (metade esquerda) e Zerar picos (metade direita).
  if (tab5_dentro(x, y, g.lx, g.y_ord, g.ll, BANDA_A)) {
    if (x < g.lx + g.ll / 2) {
      s_ordem = (s_ordem + 1) % 3;
      lista_ao_inicio(&s_lista);
    } else if (s_armado_ms && agora_ms() - s_armado_ms <= CONFIRMA_MS) {
      tab5_monitor_zerar_picos();
      s_armado_ms = 0;
    } else {
      s_armado_ms = agora_ms();
    }
    tar_pedir_repintar();
    return;
  }

  // Deitado: a acao do detalhe.
  if (g.lado && s_sel) {
    const geo_det_t gd = geometria_detalhe(g.dy, true);
    if (tab5_dentro(x, y, g.dx, gd.y_act, g.dl, TAR_LINHA_A)) { zerar_pico_da_escolhida(); return; }
  }

  // Uma linha da lista: escolhe a tarefa (pelo numero).
  if (item < 0 || item >= s_nord) { return; }
  s_sel = tar_f.t[s_ord[item]].numero;
  if (!g.lado) {   // em pe o detalhe vem para a frente (a moldura muda)
    s_det_frente = true;
    tar_pedir_completo();
  } else {
    tar_pedir_repintar();
  }
}
