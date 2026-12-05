// APP TAREFAS - pagina MEMORIA.
//
// Titulo "Memoria" com o selo do nivel (normal, atencao, critico) a direita.
// Tres cartoes - RAM interna, PSRAM e Programa (flash) - lado a lado deitado,
// empilhados em pe. Embaixo, o cartao "RAM interna livre - 5 min" com o grafico
// do historico (linha na cor do nivel) e a linha tracejada no limiar de atencao
// da RAM (services/tab5_memoria.hpp).
//
// O nivel e o que o monitor decidiu: em atencao o sistema enfileira trabalho
// novo; em critico ele fecha partes de fundo.

#include "app_tarefas_interno.hpp"

static const int CARTAO_A = 216;   // altura dos tres cartoes de memoria
static const int PAD      = 16;

// Duas linhas "rotulo ... valor" dentro do cartao.
static void linha_chave(lgfx::LovyanGFX& d, int x, int y, int l, const char* rotulo, const char* valor,
                        uint16_t cor)
{
  tab5_escrever(d, rotulo, x + PAD, y, TEMA_LETRA_LEGENDA, false, TEMA_TEXTO_2, TEMA_SUPERFICIE);
  tab5_escrever(d, valor, x + l - PAD, y, TEMA_LETRA_LEGENDA, false, cor, TEMA_SUPERFICIE, top_right);
}

// Cartao de RAM ou PSRAM: livre grande, "livre de X", barra, maior bloco e a menor ja vista.
static void cartao_mem(lgfx::LovyanGFX& d, int x, int y, int l, const char* rotulo, const mon_mem_t& m,
                       uint32_t bloco_ruim)
{
  char v[24], tot[24], t[48], h[24];
  tar_cartao(d, x, y, l, CARTAO_A);
  tab5_escrever(d, rotulo, x + PAD, y + 12, TEMA_LETRA_LEGENDA, false, TEMA_TEXTO_2, TEMA_SUPERFICIE);
  tar_bytes_curto(v, sizeof(v), m.livre);
  tab5_escrever(d, v, x + PAD, y + 36, TEMA_LETRA_GRANDE, false, TEMA_TEXTO, TEMA_SUPERFICIE, top_left, l - 2 * PAD);
  tar_bytes_curto(tot, sizeof(tot), m.total);
  snprintf(t, sizeof(t), tr("livre de %s"), tot);
  tab5_escrever(d, t, x + PAD, y + 98, TEMA_LETRA_LEGENDA, false, TEMA_TEXTO_2, TEMA_SUPERFICIE, top_left, l - 2 * PAD);
  const float frac = m.total ? (float)m.livre / (float)m.total : 0.0f;
  tar_barra(d, x + PAD, y + 128, l - 2 * PAD, 12, frac, tar_cor_folga(m.livre, m.total));

  tar_bytes_curto(v, sizeof(v), m.maior_bloco);
  linha_chave(d, x, y + 152, l, tr("Maior bloco"), v, m.maior_bloco < bloco_ruim ? TEMA_PERIGO : TEMA_TEXTO);
  tar_bytes_curto(v, sizeof(v), m.min_livre);
  tar_ha_quanto(h, sizeof(h), tar_f.uptime_s, m.min_livre_em);
  snprintf(t, sizeof(t), "%s · %s", v, h);
  linha_chave(d, x, y + 180, l, tr("Menor já vista"), t, TEMA_TEXTO);
}

// Cartao do programa: usado de total (a particao que roda) e a folga.
static void cartao_programa(lgfx::LovyanGFX& d, int x, int y, int l)
{
  uint32_t usado = 0, total = 0;
  tar_cartao(d, x, y, l, CARTAO_A);
  tab5_escrever(d, tr("Programa (flash)"), x + PAD, y + 12, TEMA_LETRA_LEGENDA, false, TEMA_TEXTO_2, TEMA_SUPERFICIE);
  if (!tab5_monitor_programa(&usado, &total) || total == 0) {
    tab5_escrever(d, "—", x + PAD, y + 36, TEMA_LETRA_GRANDE, false, TEMA_TEXTO_3, TEMA_SUPERFICIE);
    return;
  }
  char v[24], tot[24], t[48];
  tar_bytes_curto(v, sizeof(v), usado);
  tab5_escrever(d, v, x + PAD, y + 36, TEMA_LETRA_GRANDE, false, TEMA_TEXTO, TEMA_SUPERFICIE, top_left, l - 2 * PAD);
  tar_bytes_curto(tot, sizeof(tot), total);
  snprintf(t, sizeof(t), tr("usado de %s"), tot);
  tab5_escrever(d, t, x + PAD, y + 98, TEMA_LETRA_LEGENDA, false, TEMA_TEXTO_2, TEMA_SUPERFICIE, top_left, l - 2 * PAD);
  tar_barra(d, x + PAD, y + 128, l - 2 * PAD, 12, (float)usado / (float)total, TEMA_DESTAQUE);
  const uint32_t folga = total > usado ? total - usado : 0;
  snprintf(t, sizeof(t), "%u%%", (unsigned)((uint64_t)folga * 100 / total));
  linha_chave(d, x, y + 152, l, tr("Folga"), t, tar_cor_folga(folga, total));
}

void tar_memoria_desenhar(lgfx::LovyanGFX& d, const area_t& c)
{
  const bool pe = c.largura < c.altura;
  const int x = c.x + TEMA_MARGEM, l = c.largura - 2 * TEMA_MARGEM;
  const int nivel = tar_f.nivel;
  const uint16_t cor_nv = tar_cor_nivel(nivel);

  // Titulo e o selo do nivel: pilula, texto na cor do nivel sobre TEMA_SUPERFICIE_ALTA.
  const char* nome = nivel == MEM_CRITICO ? tr("crítico") : nivel == MEM_ATENCAO ? tr("atenção") : tr("normal");
  const int y_t = c.y + 12;
  // A faixa inteira de novo: o selo muda de largura com o nivel e deixaria resto.
  d.fillRect(x, y_t, l, TAR_TITULO_A, TEMA_FUNDO);
  const int l_selo = tar_largura_texto(d, nome, TEMA_LETRA_LEGENDA, false) + 28;
  tar_titulo_pagina(d, x, y_t, l - l_selo - TAR_GAP, tr("Memória"));
  tar_pilula(d, x + l - l_selo, y_t + (TAR_TITULO_A - TAR_PILULA_A) / 2, nome, cor_nv, TEMA_SUPERFICIE_ALTA, l_selo + 28);

  // Tres cartoes: lado a lado deitado, empilhados em pe.
  const int y0 = c.y + 12 + TAR_TITULO_A + 8;
  int y_graf;
  int a_graf;
  if (pe) {
    cartao_mem(d, x, y0, l, tr("RAM interna"), tar_f.ram, 16 * 1024);
    cartao_mem(d, x, y0 + (CARTAO_A + TAR_GAP), l, tr("PSRAM"), tar_f.psram, 1);
    cartao_programa(d, x, y0 + 2 * (CARTAO_A + TAR_GAP), l);
    y_graf = y0 + 3 * (CARTAO_A + TAR_GAP);
  } else {
    const int lc = (l - 2 * TAR_GAP) / 3;
    cartao_mem(d, x, y0, lc, tr("RAM interna"), tar_f.ram, 16 * 1024);
    cartao_mem(d, x + lc + TAR_GAP, y0, lc, tr("PSRAM"), tar_f.psram, 1);
    cartao_programa(d, x + 2 * (lc + TAR_GAP), y0, lc);
    y_graf = y0 + CARTAO_A + TAR_GAP;
  }
  a_graf = c.y + c.altura - TEMA_MARGEM - y_graf;
  if (a_graf < 120) { return; }   // sem altura para o grafico (nao deve acontecer nas duas posturas)

  // Grafico da RAM interna livre, 5 min. Escala em KB; o limiar de atencao e
  // uma linha tracejada (so entra se couber na escala).
  tar_cartao(d, x, y_graf, l, a_graf);
  tab5_escrever(d, tr("RAM interna livre · 5 min"), x + PAD, y_graf + 12, TEMA_LETRA_LEGENDA, false, TEMA_TEXTO_2,
                TEMA_SUPERFICIE, top_left, l / 2);
  char v[24];
  tar_bytes_curto(v, sizeof(v), tar_f.ram.livre);
  tab5_escrever(d, v, x + l - PAD, y_graf + 12, TEMA_LETRA_LEGENDA, false, cor_nv, TEMA_SUPERFICIE, top_right);

  EXT_RAM_BSS_ATTR static float kb[MON_HIST_N];   // PSRAM (a pilha da interface e curta e a RAM interna e disputada)
  float maximo = (float)MEM_ATENCAO_RAM_ENTRA / 1024.0f;
  for (int i = 0; i < tar_nhist; ++i) {
    kb[i] = (float)tar_hist_ram[i] / 1024.0f;
    if (kb[i] > maximo) { maximo = kb[i]; }
  }
  const int gx = x + PAD, gy = y_graf + 44, gl = l - 2 * PAD, ga = a_graf - 44 - PAD;
  tar_grafico(d, gx, gy, gl, ga, kb, tar_nhist, MON_HIST_N, maximo * 1.1f, cor_nv, TEMA_SUPERFICIE,
              (float)MEM_ATENCAO_RAM_ENTRA / 1024.0f);
}
