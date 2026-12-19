// SHELL - a tela de bloqueio: bloquear e desbloquear, a animacao ao fundo, o
// relogio, a data e os avisos na frente dela. Partido de shell.cpp; o que as
// partes compartilham esta em shell_interno.hpp.

#include "esp_attr.h"
#include "bloqueio_anim.hpp"
#include "tela_virtual.hpp"
#include "ajustes.h"
#include "idioma.h"
#include "tab5_tela.hpp"
#include "notificacao.h"
#include "tab5_ui.hpp"
#include "tab5_tema.hpp"
#include "tab5_hora.hpp"
#include <time.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "shell_interno.hpp"

// ---------------------------------------------------------------------------
// TELA DE BLOQUEIO
// ---------------------------------------------------------------------------
// v1, de proposito simples: hora grande, data, o aviso em destaque (a mesma
// fonte que a barra de status usa) e a dica de deslizar. Sem senha. Tudo
// que muda com o tempo compara com o cache antes de pintar, como o resto do
// sistema - o relogio e conferido a cada segundo e so repinta quando o
// minuto vira.
static char     s_bq_hora[8]   = "";
EXT_RAM_BSS_ATTR static char s_bq_aviso[6 * (NOTIF_RESUMO + 56)];   // zerado = ""
static uint32_t s_bq_dia       = 0;

static void data_por_extenso(char* out, size_t n)
{
  const uint32_t t = tab5_hora_epoch();
  if (!t) { snprintf(out, n, " "); return; }
  struct tm lt;
  tab5_hora_local(t, &lt);
  idioma_data_por_extenso(&lt, out, n);
}

// Os textos da tela de bloqueio ficam NA FRENTE da animacao.
//
// Cada texto e pintado UMA vez (quando muda) num sprite pequeno, com fundo
// preto e a fonte suave de sempre - o mesmo desenho de antes da animacao. A
// cada quadro, so onde a animacao passou por cima, o sprite e copiado para a
// tela com o PRETO TRANSPARENTE. Assim o texto nunca depende do que ha na
// pagina de tras: pintar texto suave sem fundo faz o M5GFX LER os pixels da
// tela e misturar a borda das letras com eles, e isso engrossa a letra a cada
// repintura e a deixa feia.
//
// Caixas fixas, sem se sobrepor, com folga em volta do texto.
enum { BQ_HORA, BQ_DATA, BQ_AVISO, BQ_DICA, BQ_N };

static lgfx::LGFX_Sprite* s_bq_spr[BQ_N] = {};

// DOIS ESTILOS (Ajustes > Tela > Estilo do bloqueio), com as cores do tema:
//  - CARTOES: hora no centro, data embaixo, um cartao por aviso (quadrado com
//    a cor do app, nome e resumo);
//  - MINIMALISTA: data em azul e a hora grande em duas linhas, a esquerda; os
//    avisos viram pilulas pequenas (ponto com a cor do app, nome e numero).
// O estilo e lido uma vez por desenho e vale para as caixas e para o texto.
//
// Cada aviso chega em 's_bq_aviso' como uma linha "CCCC<qtd>\t<nome>\t<resumo>\n",
// com CCCC a cor (565, hex) do quadrado/ponto - montada em desenhar_bloqueio.
static const int BQ_CARTAO_ALT  = 84;                  // altura de um cartao
static const int BQ_CARTAO_PASSO = BQ_CARTAO_ALT + 12;  // cartao + vao
static const int BQ_PILULA_ALT  = 56;
static const int BQ_PILULA_PASSO = BQ_PILULA_ALT + 12;

static bool bq_em_pe(const area_t& a) { return a.largura < a.altura; }
static int  bq_y_hora(const area_t& a) { return a.y + a.altura / 4; }
static int  bq_y_dica(const area_t& a) { return a.y + a.altura - 110; }
static int  bq_larg_cartao(const area_t& a) { const int l = a.largura - 2 * TEMA_MARGEM; return l < 640 ? l : 640; }
// Minimalista: margem esquerda, escala da hora (fonte de 56 px) e topo da data.
static int  bq_mx(const area_t& a)  { return a.x + 2 * TEMA_MARGEM; }
static int  bq_esc(const area_t& a) { return bq_em_pe(a) ? 3 : 2; }
static int  bq_topo(const area_t& a) { return a.y + (bq_em_pe(a) ? a.altura / 8 : TEMA_MARGEM); }
static int  bq_passo_hora(const area_t& a) { return 46 * bq_esc(a); }   // os digitos ocupam ~80% da altura da fonte

// Quantas linhas de aviso cabem entre o fim do bloco da hora e a dica (1 a 4;
// no minimalista, linhas de pilulas: 1 a 2).
static int bq_linhas_aviso(const area_t& a, uint8_t est, int y_avisos)
{
  const int passo = est == AJUSTES_BQ_MINIMALISTA ? BQ_PILULA_PASSO : BQ_CARTAO_PASSO;
  const int maximo = est == AJUSTES_BQ_MINIMALISTA ? 2 : 4;
  const int n = ((bq_y_dica(a) - 48 - 8) - y_avisos) / passo;
  return n < 1 ? 1 : (n > maximo ? maximo : n);
}

static int bq_y_avisos(const area_t& a, uint8_t est)
{
  if (est == AJUSTES_BQ_MINIMALISTA) { return bq_topo(a) + 52 + 2 * bq_passo_hora(a) + 10 * bq_esc(a) + 16; }
  return bq_y_hora(a) + 170;
}

static void bq_caixas(const area_t& a, uint8_t est, bq_ret_t r[BQ_N])
{
  const int cx = a.x + a.largura / 2;
  const int y_dica = bq_y_dica(a);
  const int ya = bq_y_avisos(a, est);
  r[BQ_DICA] = { (int16_t)(cx - 200), (int16_t)(y_dica - 48), 400, 80 };
  if (est == AJUSTES_BQ_MINIMALISTA) {
    const int mx = bq_mx(a), lmax = a.x + a.largura - TEMA_MARGEM - mx;
    const int topo = bq_topo(a);
    r[BQ_DATA]  = { (int16_t)mx, (int16_t)topo, (int16_t)(lmax < 700 ? lmax : 700), 44 };
    r[BQ_HORA]  = { (int16_t)(mx - 8), (int16_t)(topo + 52), (int16_t)(lmax < 560 ? lmax : 560),
                    (int16_t)(2 * bq_passo_hora(a) + 10 * bq_esc(a)) };
    r[BQ_AVISO] = { (int16_t)mx, (int16_t)ya, (int16_t)lmax,
                    (int16_t)(bq_linhas_aviso(a, est, ya) * BQ_PILULA_PASSO) };
    return;
  }
  const int y_hora = bq_y_hora(a);
  const int lc = bq_larg_cartao(a);
  r[BQ_HORA]  = { (int16_t)(cx - 240), (int16_t)(y_hora - 92),  480, 170 };
  r[BQ_DATA]  = { (int16_t)(cx - 350), (int16_t)(y_hora + 78),  700, 64 };
  r[BQ_AVISO] = { (int16_t)(cx - lc / 2), (int16_t)ya, (int16_t)lc,
                  (int16_t)(bq_linhas_aviso(a, est, ya) * BQ_CARTAO_PASSO) };
}

// Le a proxima linha de aviso de 'p' (formato acima). false = acabou.
typedef struct { uint16_t cor; int qtd; char nome[40]; char resumo[NOTIF_RESUMO + 8]; } bq_linha_t;
static bool bq_proxima(const char** p, bq_linha_t* l)
{
  const char* s = *p;
  if (!*s) { return false; }
  const char* fim = strchr(s, '\n');
  const size_t n = fim ? (size_t)(fim - s) : strlen(s);
  char tmp[sizeof(l->nome) + sizeof(l->resumo) + 16];
  snprintf(tmp, sizeof(tmp), "%.*s", (int)n, s);
  *p = fim ? fim + 1 : s + n;
  char cor[5] = { 0 };
  memcpy(cor, tmp, 4);
  l->cor = (uint16_t)strtoul(cor, nullptr, 16);
  char* t1 = strchr(tmp + 4, '\t');
  char* t2 = t1 ? strchr(t1 + 1, '\t') : nullptr;
  if (!t1 || !t2) { l->nome[0] = l->resumo[0] = 0; l->qtd = 0; return true; }
  *t1 = *t2 = 0;
  l->qtd = atoi(tmp + 4);
  snprintf(l->nome, sizeof(l->nome), "%s", t1 + 1);
  snprintf(l->resumo, sizeof(l->resumo), "%s", t2 + 1);
  return true;
}

// CARTOES: um por aviso, empilhados. Opacos (TEMA_SUPERFICIE): o texto se
// mistura com o cartao, nunca com a animacao.
static void bq_cartoes(lgfx::LovyanGFX& t, const area_t& a, const char* aviso, int ox, int oy)
{
  const int lc = bq_larg_cartao(a);
  const int x = a.x + a.largura / 2 - lc / 2 - ox;
  int y = bq_y_avisos(a, AJUSTES_BQ_CARTOES) - oy;
  bq_linha_t l;
  for (const char* p = aviso; bq_proxima(&p, &l); y += BQ_CARTAO_PASSO) {
    t.fillRoundRect(x, y, lc, BQ_CARTAO_ALT, TEMA_RAIO_M, TEMA_SUPERFICIE);
    t.fillRoundRect(x + 18, y + 18, 48, 48, 12, l.cor);
    const int xt = x + 84;
    t.setClipRect(xt, y, lc - 84 - 16, BQ_CARTAO_ALT);   // resumo longo nao sai do cartao
    t.setTextDatum(middle_left);
    tab5_fonte_corpo_negrito(t);
    tab5_texto(t, 3.0f);
    t.setTextColor(TEMA_TEXTO, TEMA_SUPERFICIE);
    t.drawString(l.nome, xt, l.resumo[0] ? y + 28 : y + BQ_CARTAO_ALT / 2);
    if (l.resumo[0]) {
      tab5_fonte_corpo(t);
      tab5_texto(t, 2.5f);
      t.setTextColor(TEMA_TEXTO_2, TEMA_SUPERFICIE);
      t.drawString(l.resumo, xt, y + 60);
    }
    t.clearClipRect();
  }
}

// PILULAS: lado a lado, quebrando para a linha de baixo (ate as que cabem).
static void bq_pilulas(lgfx::LovyanGFX& t, const area_t& a, const char* aviso, int ox, int oy)
{
  const int x0 = bq_mx(a) - ox, xmax = a.x + a.largura - TEMA_MARGEM - ox;
  const int ya = bq_y_avisos(a, AJUSTES_BQ_MINIMALISTA);
  const int linhas = bq_linhas_aviso(a, AJUSTES_BQ_MINIMALISTA, ya);
  int x = x0, y = ya - oy, linha = 0;
  tab5_fonte_corpo(t);
  tab5_texto(t, 2.5f);
  t.setTextDatum(middle_left);
  bq_linha_t l;
  for (const char* p = aviso; bq_proxima(&p, &l); ) {
    char txt[64];
    if (l.qtd > 1) { snprintf(txt, sizeof(txt), "%s %d", l.nome, l.qtd); }
    else           { snprintf(txt, sizeof(txt), "%s", l.nome); }
    const int w = 48 + t.textWidth(txt) + 22;
    if (x > x0 && x + w > xmax) {   // nao coube: proxima linha
      if (++linha >= linhas) { break; }
      x = x0; y += BQ_PILULA_PASSO;
    }
    t.fillRoundRect(x, y, w, BQ_PILULA_ALT, BQ_PILULA_ALT / 2, TEMA_SUPERFICIE);
    t.fillCircle(x + 28, y + BQ_PILULA_ALT / 2, 8, l.cor);
    t.setTextColor(TEMA_TEXTO, TEMA_SUPERFICIE);
    t.drawString(txt, x + 48, y + BQ_PILULA_ALT / 2);
    x += w + 12;
  }
}

// Desenha o texto 'i' em 't' (um sprite ou a tela), com (ox, oy) = canto da
// caixa em coordenadas de tela. Fundo preto onde nao ha cartao: o preto
// (TFT_BLACK) nao e cor de tema, e a chave TRANSPARENTE da copia para a tela -
// e ele que deixa a animacao aparecer atras do texto.
static void bq_texto(lgfx::LovyanGFX& t, const area_t& a, uint8_t est, int i, const char* hora,
                     const char* data, const char* aviso, int ox, int oy)
{
  const int cx = a.x + a.largura / 2 - ox;
  const bool mini = est == AJUSTES_BQ_MINIMALISTA;
  switch (i) {
    case BQ_HORA:
      tab5_fonte_corpo(t);
      tab5_texto(t, 7.0f);    // 56 px, a maior altura nativa da fonte de corpo; ampliada abaixo
      t.setTextColor(TEMA_TEXTO, TFT_BLACK);
      if (mini) {
        // "14:32" vira "14" em cima de "32" (sem ':' - 12 h com AM/PM - vai inteira).
        t.setTextSize(bq_esc(a));
        t.setTextDatum(top_left);
        const char* dp = strchr(hora, ':');
        const int x = bq_mx(a) - ox, y = bq_topo(a) + 52 - oy;
        if (dp) {
          char h[4];
          snprintf(h, sizeof(h), "%.*s", (int)(dp - hora), hora);
          t.drawString(h, x, y);
          t.drawString(dp + 1, x, y + bq_passo_hora(a));
        } else {
          t.drawString(hora, x, y);
        }
      } else {
        t.setTextSize(2);       // inteiro (nao fracionario): 1 pixel de fonte = 2x2 na tela
        t.setTextDatum(middle_center);
        t.drawString(hora, cx, bq_y_hora(a) - oy);
      }
      t.setTextSize(1);
      break;
    case BQ_DATA:
      tab5_fonte_corpo(t);
      if (mini) {
        tab5_texto(t, 3.0f);
        t.setTextDatum(middle_left);
        t.setTextColor(TEMA_DESTAQUE, TFT_BLACK);
        t.drawString(data, bq_mx(a) - ox, bq_topo(a) + 22 - oy);
      } else {
        tab5_texto(t, 3.5f);
        t.setTextDatum(middle_center);
        t.setTextColor(TEMA_TEXTO_2, TFT_BLACK);
        t.drawString(data, cx, bq_y_hora(a) + 110 - oy);
      }
      break;
    case BQ_AVISO:
      if (mini) { bq_pilulas(t, a, aviso, ox, oy); }
      else      { bq_cartoes(t, a, aviso, ox, oy); }
      break;
    default: {
      const int y_dica = bq_y_dica(a) - oy;
      t.fillRoundRect(cx - 60, y_dica - 40, 120, 8, 4, TEMA_DESTAQUE);   // barra de deslizar
      tab5_fonte_corpo(t);
      tab5_texto(t, 3.0f);
      t.setTextDatum(middle_center);
      t.setTextColor(TEMA_TEXTO_3, TFT_BLACK);
      t.drawString(tr("Deslize para cima"), cx, y_dica);
    } break;
  }
}

static void bq_sprites_soltar(void)
{
  for (int i = 0; i < BQ_N; ++i) {
    delete s_bq_spr[i];
    s_bq_spr[i] = nullptr;
  }
}

// Cria os sprites (PSRAM, so enquanto bloqueado). false = sem memoria: o
// texto cai no desenho direto, com fundo preto.
static bool bq_sprites_criar(const bq_ret_t cx[BQ_N])
{
  for (int i = 0; i < BQ_N; ++i) {
    auto* sp = new lgfx::LGFX_Sprite();
    if (sp) {
      sp->setColorDepth(16);
      sp->setPsram(true);
    }
    if (!sp || !sp->createSprite(cx[i].w, cx[i].h)) {
      delete sp;
      bq_sprites_soltar();
      return false;
    }
    s_bq_spr[i] = sp;
  }
  return true;
}

void bloquear_tela(void)
{
  s_bloqueado   = true;
  s_painel_avisos = false;   // a central nao sobrevive ao bloqueio
  s_painel_apps   = false;   // nem o painel de apps
  s_bq_hora[0]  = 0;   // forca o primeiro desenho completo
  s_sujo_layout = true;
  bq_anim_sortear();
}

void bloqueio_ao_ligar_tela(void)
{
  // Ja bloqueada: a animacao e o fundo foram preparados ao apagar
  // (bloqueio_ao_apagar_tela) - acordar so mostra, sem trabalho pesado.
  if (!s_bloqueado && ajustes_bloqueio()) { bloquear_tela(); }
}

// A TELA VAI APAGAR: bloqueia ja (com o ajuste ligado), sorteia a animacao e
// pinta o fundo dela AGORA. Antes isso era feito ao acordar e custava ~150 ms
// (o fundo de 1,6 MB desenhado pela CPU) bem quando a luz subia - a animacao
// engasgava. O fundo fica na PSRAM durante o repouso: e o mesmo tanto que ja
// fica com a tela acesa e bloqueada, entao o pico de memoria nao muda.
void bloqueio_ao_apagar_tela(const area_t& a)
{
  if (s_bloqueado)             { bq_anim_sortear(); }   // cada despertar, outra animacao
  else if (ajustes_bloqueio()) { bloquear_tela(); }     // bloquear_tela ja sorteia
  if (s_bloqueado) { bq_anim_iniciar(a); }               // area diferente ao acordar: refaz sozinho
}

void desbloquear_tela(void)
{
  s_bloqueado   = false;
  s_sujo_layout = true;   // volta home/app: repintura completa, nav inclusive
  bq_sprites_soltar();
  bq_anim_soltar();
}

// Um quadro da tela de bloqueio (~25 Hz): animacao ao fundo, texto na frente.
void desenhar_bloqueio(lgfx::LovyanGFX& d, const area_t& a, bool completo)
{
  char hora[8], data[48], aviso[sizeof(s_bq_aviso)] = "";
  hora_agora(hora, sizeof(hora));
  data_por_extenso(data, sizeof(data));

  // O estilo vale para este quadro inteiro. Mudou com a tela bloqueada (web,
  // console): as caixas mudam de tamanho, entao os sprites renascem e tudo se
  // redesenha.
  static uint8_t s_bq_est = 255;
  const uint8_t est = ajustes_bloqueio_estilo();
  if (est != s_bq_est) {
    s_bq_est = est;
    bq_sprites_soltar();
    completo = true;
  }

  // UM APP POR AVISO, e nao so o destaque: com Mesh e ESP-NOW avisando ao
  // mesmo tempo, o bloqueio mostrava um e escondia o outro. O ultimo que
  // cabe vira "+N outros avisos" quando sobra app.
  notif_item_t lista[NOTIF_MAX_FONTES];
  const int n_av = notif_listar(lista, NOTIF_MAX_FONTES);
  // Cartoes: um por linha. Pilulas: ate 6 (as que nao couberem nas linhas ficam de fora).
  const int cabem = est == AJUSTES_BQ_MINIMALISTA ? 6 : bq_linhas_aviso(a, est, bq_y_avisos(a, est));
  size_t usado = 0;
  for (int i = 0; i < n_av && i < cabem; ++i) {
    char nome[40];
    uint16_t cor;
    int qtd = lista[i].quantidade;
    const char* resumo = lista[i].resumo;
    if (i == cabem - 1 && n_av > cabem) {
      snprintf(nome, sizeof(nome), tr("+%d outros avisos"), n_av - i);
      cor = TEMA_TEXTO_3; qtd = 0; resumo = "";
    } else {
      snprintf(nome, sizeof(nome), "%s", tr(lista[i].nome));
      // A cor do app que avisou (a do icone na tela inicial); sem app, a da gravidade.
      const app_t* app = app_por_nome(lista[i].app);
      cor = app ? app->cor : cor_do_nivel(lista[i].nivel);
    }
    char qtd_txt[16] = "";
    if (!resumo[0] && qtd > 0) { snprintf(qtd_txt, sizeof(qtd_txt), "%d", qtd); resumo = qtd_txt; }
    // Uma linha "CCCC<qtd>\t<nome>\t<resumo>\n" (lida por bq_proxima).
    const int k = snprintf(aviso + usado, sizeof(aviso) - usado, "%04X%d\t%s\t%s\n",
                           (unsigned)cor, qtd, nome, resumo);
    if (k < 0 || (size_t)k >= sizeof(aviso) - usado) { aviso[usado] = 0; break; }
    usado += (size_t)k;
  }

  const bool hora_mudou  = strcmp(hora, s_bq_hora) != 0;
  const bool aviso_mudou = strcmp(aviso, s_bq_aviso) != 0;
  snprintf(s_bq_hora, sizeof(s_bq_hora), "%s", hora);
  snprintf(s_bq_aviso, sizeof(s_bq_aviso), "%s", aviso);

  bq_ret_t caixa[BQ_N];
  bq_caixas(a, est, caixa);
  const bool mudou[BQ_N] = { completo || hora_mudou, completo || hora_mudou, completo || aviso_mudou, completo };

  // Os sprites nascem (ou renascem) com o desenho completo e so sao pintados
  // de novo quando o texto muda.
  if (completo && !s_bq_spr[0]) { bq_sprites_criar(caixa); }
  const lgfx::TextStyle estilo = d.getTextStyle();
  for (int i = 0; i < BQ_N; ++i) {
    if (!mudou[i] || !s_bq_spr[i]) { continue; }
    s_bq_spr[i]->fillScreen(TFT_BLACK);
    bq_texto(*s_bq_spr[i], a, est, i, hora, data, aviso, caixa[i].x, caixa[i].y);
  }

  // Texto que mudou: a caixa e apagada (a animacao se refaz nela) e repintada.
  bq_ret_t extras[BQ_N];
  int n_extras = 0;
  if (completo) {
    bq_anim_iniciar(a);
  } else {
    for (int i = 0; i < BQ_N; ++i) { if (mudou[i]) { extras[n_extras++] = caixa[i]; } }
  }
  bq_ret_t clips[BQ_N];
  bq_anim_quadro(d, extras, n_extras, caixa, BQ_N, clips);

  const uint16_t preto = 0;   // cor transparente do sprite
  for (int i = 0; i < BQ_N; ++i) {
    bq_ret_t clip = clips[i];
    if (mudou[i]) { clip = caixa[i]; }
    if (clip.w <= 0) { continue; }
    d.setClipRect(clip.x, clip.y, clip.w, clip.h);
    if (s_bq_spr[i]) {
      s_bq_spr[i]->pushSprite(&d, caixa[i].x, caixa[i].y, preto);
    } else {
      bq_texto(d, a, est, i, hora, data, aviso, 0, 0);
    }
    d.clearClipRect();
  }
  d.setTextStyle(estilo);
  tab5_fonte_corpo(d);
}
