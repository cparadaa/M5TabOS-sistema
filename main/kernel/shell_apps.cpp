// PAINEL DE APPS - os apps usados por ultimo e o que roda em segundo plano.
//
// Abre com um deslize para cima que COMECA na faixa de navegacao (embaixo),
// por cima da home ou do app aberto (tratar_gesto, shell.cpp). Por cima de
// tudo, como a central de avisos: o app de baixo fica encoberto, nao fecha.
//
//   RECENTES          - os ultimos apps abertos (o primeiro e o mais novo).
//                       Tocar um abre ele; tocar o que esta na tela so fecha
//                       o painel (ele continua de onde estava).
//   EM SEGUNDO PLANO  - as partes de fundo rodando (kernel/fundo.h), com o
//                       "Parar": primeiro toque arma "Parar?", o segundo em
//                       ate 3 s para - a mesma regra da central de avisos.
// Tocar fora de tudo, ou deslizar de novo, fecha.
//
// So UM app vive por vez (core_apps.cpp): reabrir pelos recentes e abrir de
// novo. O painel guarda NOMES, nao ponteiros - os apps Berry sao registrados
// de novo quando a pasta e relida, e um ponteiro velho apontaria para o nada.

#include "internal.hpp"
#include "shell_interno.hpp"
#include "fundo.h"
#include "tela_virtual.hpp"
#include "tab5_ui.hpp"
#include "tab5_tema.hpp"
#include "tab5_tempo.hpp"
#include "idioma.h"
#include "esp_log.h"
#include <string.h>
#include <stdio.h>

static const char* TAG = "apps";

bool s_painel_apps = false;

// ---- Os recentes ----------------------------------------------------------
static const int RECENTES_MAX = 8;
static char s_recentes[RECENTES_MAX][32];   // nomes, o mais novo primeiro
static int  s_n_recentes = 0;

void apps_recentes_anotar(const app_t* app)
{
  if (!app || !app->nome) { return; }
  // Ja estava na lista: sai de onde estava e vai para a frente.
  int de = s_n_recentes < RECENTES_MAX ? s_n_recentes : RECENTES_MAX - 1;
  for (int i = 0; i < s_n_recentes; ++i) {
    if (strcmp(s_recentes[i], app->nome) == 0) { de = i; break; }
  }
  for (int i = de; i > 0; --i) { memcpy(s_recentes[i], s_recentes[i - 1], sizeof(s_recentes[i])); }
  snprintf(s_recentes[0], sizeof(s_recentes[0]), "%s", app->nome);
  if (de == s_n_recentes) { ++s_n_recentes; }
}

// ---- Geometria --------------------------------------------------------------
static const int TOPO = 96;          // o titulo
static const int CAB = 56;           // o titulo de cada secao
static const int CARTAO = 88;        // um fundo
static const int ICONE = 96;         // o quadrado de um recente
static const int ROTULO = 44;        // o nome embaixo do icone
static const int PARAR_L = 160;      // o botao "Parar" no canto do cartao
static const uint32_t CONFIRMA_MS = 3000;

static fundo_info_t s_fundos[FUNDO_MAX];   // os cartoes na tela
static int          s_nf = 0;
static uint32_t     s_sig = 0;              // nomes + estados desenhados
static const char*  s_conf = nullptr;       // nome em "Parar?"
static uint32_t     s_conf_ate = 0;

static int colunas(const area_t& a) { return icone_cols(a); }
static int cel_l(const area_t& a)   { return (a.largura - 2 * TEMA_MARGEM) / colunas(a); }

// Onde comeca cada secao: os fundos em cima (sao poucos e tem acao), os
// recentes embaixo.
static int y_fundos(const area_t& a)   { return a.y + TOPO; }
static int y_recentes(const area_t& a) { return y_fundos(a) + (s_nf ? CAB + s_nf * (CARTAO + 12) + 12 : 0); }

static void cartao_ret(const area_t& a, int i, int* x, int* y, int* w)
{
  *x = a.x + TEMA_MARGEM;
  *w = a.largura - 2 * TEMA_MARGEM;
  *y = y_fundos(a) + CAB + i * (CARTAO + 12);
}

// O quadrado do recente k (x, y = canto do icone).
static void recente_ret(const area_t& a, int k, int* x, int* y)
{
  const int c = colunas(a), l = cel_l(a);
  *x = a.x + TEMA_MARGEM + (k % c) * l + (l - ICONE) / 2;
  *y = y_recentes(a) + CAB + (k / c) * (ICONE + ROTULO + 16);
}

static int ler_fundos(fundo_info_t* f)
{
  fundo_info_t todos[FUNDO_LISTA_MAX];
  const int n = sistema_fundo_listar(todos, FUNDO_LISTA_MAX);
  int k = 0;
  for (int i = 0; i < n && k < FUNDO_MAX; ++i) { f[k++] = todos[i]; }
  return k;
}

static uint32_t assinatura(const fundo_info_t* f, int n)
{
  uint32_t h = 2166136261u;   // FNV-1a: so para saber se mudou
  for (int i = 0; i < n; ++i) {
    for (const char* p = f[i].nome; *p; ++p) { h = (h ^ (uint8_t)*p) * 16777619u; }
    h = (h ^ (uint32_t)f[i].estado) * 16777619u;
  }
  return h ^ (uint32_t)n;
}

static bool confirmando(const char* nome)
{
  return s_conf && strcmp(s_conf, nome) == 0 && (int32_t)(s_conf_ate - tab5_agora_ms()) > 0;
}

static void fonte(lgfx::LovyanGFX& d, bool negrito, int px)
{
  d.setFont(tab5_fonte_suave(negrito, px));
  d.setTextSize(1);
}

// ---- Abrir / mudou ----------------------------------------------------------
void painel_apps_abrir(bool abrir)
{
  if (s_painel_apps == abrir) { return; }
  s_painel_apps = abrir;
  s_conf = nullptr;
  s_sujo_layout = true;   // abre por cima / devolve o app: passada completa
}

bool painel_apps_mudou(void)
{
  if (!s_painel_apps) { return false; }
  if (s_conf && (int32_t)(s_conf_ate - tab5_agora_ms()) <= 0) { s_conf = nullptr; return true; }
  fundo_info_t f[FUNDO_MAX];
  const int n = ler_fundos(f);
  return assinatura(f, n) != s_sig;
}

// ---- Desenho ----------------------------------------------------------------
static void desenhar_icone(lgfx::LovyanGFX& d, const app_t* app, int x, int y)
{
  if (app->icone) { app->icone(d, x, y, ICONE); return; }
  d.fillRoundRect(x, y, ICONE, ICONE, TEMA_RAIO_ICONE, app->cor);
  const char inicial[2] = { app->nome[0], 0 };
  fonte(d, true, TEMA_LETRA_TITULO);
  d.setTextDatum(middle_center);
  d.setTextColor(TEMA_SOBRE_DESTAQUE, app->cor);
  d.drawString(inicial, x + ICONE / 2, y + ICONE / 2);
}

void desenhar_painel_apps(lgfx::LovyanGFX& d, const area_t& a, bool completo)
{
  if (!completo) { return; }   // nada muda sozinho entre passadas completas
  s_nf = ler_fundos(s_fundos);
  s_sig = assinatura(s_fundos, s_nf);

  d.fillRect(a.x, a.y, a.largura, a.altura, TEMA_FUNDO);
  const int x0 = a.x + TEMA_MARGEM;
  tab5_titulo(d, TEMA_LETRA_TITULO);
  d.setTextDatum(middle_left);
  d.setTextColor(TEMA_TEXTO, TEMA_FUNDO);
  d.drawString(tr("Apps"), x0, a.y + TOPO / 2);

  // EM SEGUNDO PLANO
  if (s_nf) {
    fonte(d, true, 24);
    d.setTextDatum(middle_left);
    d.setTextColor(TEMA_TEXTO_2, TEMA_FUNDO);
    d.drawString(tr("Em segundo plano"), x0, y_fundos(a) + CAB / 2);
    for (int i = 0; i < s_nf; ++i) {
      int x, y, cw;
      cartao_ret(a, i, &x, &y, &cw);
      d.fillRoundRect(x, y, cw, CARTAO, TEMA_RAIO_M, TEMA_SUPERFICIE);
      fonte(d, true, 29);
      d.setTextDatum(middle_left);
      d.setTextColor(TEMA_TEXTO, TEMA_SUPERFICIE);
      d.drawString(tr(s_fundos[i].nome), x + 24, y + CARTAO / 2 - 14);
      fonte(d, false, 24);
      d.setTextColor(TEMA_TEXTO_2, TEMA_SUPERFICIE);
      const char* res = s_fundos[i].estado == FUNDO_E_NA_FILA ? tr("na fila")
                      : s_fundos[i].estado == FUNDO_E_TRAVADO ? tr("não responde")
                      : s_fundos[i].estado == FUNDO_E_PARANDO ? tr("parando")
                      : s_fundos[i].resumo[0] ? s_fundos[i].resumo : tr("rodando");
      d.drawString(res, x + 24, y + CARTAO / 2 + 18);
      // O botao Parar (vira "Parar?" no primeiro toque).
      const bool conf = confirmando(s_fundos[i].nome);
      const int bx = x + cw - PARAR_L - 16, by = y + (CARTAO - 56) / 2;
      d.fillRoundRect(bx, by, PARAR_L, 56, 28, conf ? TEMA_PERIGO : TEMA_SUPERFICIE_ALTA);
      fonte(d, true, 24);
      d.setTextDatum(middle_center);
      d.setTextColor(conf ? TEMA_SOBRE_DESTAQUE : TEMA_PERIGO, conf ? TEMA_PERIGO : TEMA_SUPERFICIE_ALTA);
      d.drawString(conf ? tr("Parar?") : tr("Parar"), bx + PARAR_L / 2, by + 28);
    }
  }

  // RECENTES
  fonte(d, true, 24);
  d.setTextDatum(middle_left);
  d.setTextColor(TEMA_TEXTO_2, TEMA_FUNDO);
  d.drawString(tr("Recentes"), x0, y_recentes(a) + CAB / 2);
  int k = 0;
  for (int i = 0; i < s_n_recentes; ++i) {
    const app_t* app = app_por_nome(s_recentes[i]);
    if (!app) { continue; }   // o app sumiu (Berry apagado do cartao)
    int x, y;
    recente_ret(a, k, &x, &y);
    if (y + ICONE + ROTULO > a.y + a.altura) { break; }   // nao cabe: os mais velhos ficam de fora
    if (app == s_app) {   // o que esta na tela agora: moldura
      for (int e = 0; e < 4; ++e) {
        d.drawRoundRect(x - 8 + e, y - 8 + e, ICONE + 16 - 2 * e, ICONE + 16 - 2 * e, TEMA_RAIO_ICONE + 8 - e, TEMA_DESTAQUE);
      }
    }
    desenhar_icone(d, app, x, y);
    fonte(d, false, 24);
    d.setTextDatum(top_center);
    d.setTextColor(TEMA_TEXTO, TEMA_FUNDO);
    d.drawString(tr(app->nome), x + ICONE / 2, y + ICONE + 10);
    ++k;
  }
  if (k == 0) {
    fonte(d, false, 24);
    d.setTextDatum(middle_left);
    d.setTextColor(TEMA_TEXTO_3, TEMA_FUNDO);
    d.drawString(tr("Nenhum app aberto ainda"), x0, y_recentes(a) + CAB + 40);
  }
  tab5_fonte_corpo(d);
}

// ---- Toque ------------------------------------------------------------------
void painel_apps_tocar(const area_t& a, int tx, int ty)
{
  // Um fundo: o botao Parar (com confirmacao) ou o cartao (abre o app dele).
  for (int i = 0; i < s_nf; ++i) {
    int x, y, cw;
    cartao_ret(a, i, &x, &y, &cw);
    if (tx < x || tx >= x + cw || ty < y || ty >= y + CARTAO) { continue; }
    if (tx >= x + cw - PARAR_L - 32) {
      if (confirmando(s_fundos[i].nome)) {
        s_conf = nullptr;
        sistema_fundo_parar_nome(s_fundos[i].nome);   // pede; o kernel recolhe (nao espera aqui)
        ESP_LOGI(TAG, "parando '%s' (pedido do usuario)", s_fundos[i].nome);
      } else {
        s_conf = s_fundos[i].nome;
        s_conf_ate = tab5_agora_ms() + CONFIRMA_MS;
      }
      s_sujo_layout = true;
      return;
    }
    const app_t* app = app_por_nome(s_fundos[i].nome);
    painel_apps_abrir(false);
    if (app && app != s_app) { abrir_app(app); }
    return;
  }
  // Um recente: abre (o da tela so reaparece - fechar e abrir perderia o estado).
  int k = 0;
  for (int i = 0; i < s_n_recentes; ++i) {
    const app_t* app = app_por_nome(s_recentes[i]);
    if (!app) { continue; }
    int x, y;
    recente_ret(a, k++, &x, &y);
    if (tx >= x - 16 && tx < x + ICONE + 16 && ty >= y - 8 && ty < y + ICONE + ROTULO) {
      painel_apps_abrir(false);
      if (app != s_app) { abrir_app(app); }
      return;
    }
  }
  // Fora de tudo: fecha (o "Parar?" armado so desarma).
  if (s_conf) { s_conf = nullptr; s_sujo_layout = true; return; }
  painel_apps_abrir(false);
}
