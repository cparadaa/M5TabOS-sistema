// APP TAREFAS - pagina EVENTOS.
//
// Titulo "Eventos" com o total desde o boot, e a lista de tudo o que os
// gatilhos do monitor registraram (tab5_monitor_eventos, do mais novo ao mais
// antigo). Linhas de 72 px: bolinha colorida, "ha N min" (ou data e hora, se o
// relogio ja foi acertado) e o texto, cortado com reticencias se nao couber.
// Rola por arraste. Sem eventos: "Nenhum evento - tudo dentro dos limites".
//
// Os dados (tar_ev, tar_nev) sao lidos pelo desenho principal a cada foto.

#include "app_tarefas_interno.hpp"
#include <time.h>

static lista_t s_lista;

// A janela da lista: abaixo do titulo, ate a margem de baixo (onde fica o rodape).
static area_t janela_lista(const area_t& c)
{
  const int y = c.y + 12 + TAR_TITULO_A + 4;
  return area_t{ c.x + TEMA_MARGEM, y, c.largura - 2 * TEMA_MARGEM, c.y + c.altura - TEMA_MARGEM - y };
}

static int item_altura(int, void*) { return TAR_LINHA_A; }

static void item_desenhar(lgfx::LovyanGFX& d, int i, int x, int y, int largura, void*)
{
  if (i < 0 || i >= tar_nev) { return; }
  const mon_evento_t& e = tar_ev[i];
  d.fillRect(x, y, largura, TAR_LINHA_A, TEMA_FUNDO);

  // Quando: a data e hora se o relogio esta certo; senao, ha quanto tempo.
  char h[32];
  if (e.epoch > 0) {
    const time_t t = (time_t)e.epoch;
    struct tm lt;
    localtime_r(&t, &lt);
    snprintf(h, sizeof(h), "%02d/%02d %02d:%02d", lt.tm_mday, lt.tm_mon + 1, lt.tm_hour, lt.tm_min);
  } else {
    tar_ha_quanto(h, sizeof(h), tar_f.uptime_s, e.uptime_s);
  }
  d.fillCircle(x + 12, y + TAR_LINHA_A / 2, 7, tar_cor_evento(e.texto));
  tab5_escrever(d, h, x + 34, y + 8, TEMA_LETRA_LEGENDA, false, TEMA_TEXTO_2, TEMA_FUNDO);
  tab5_escrever(d, e.texto, x + 34, y + 34, 24, false, TEMA_TEXTO, TEMA_FUNDO, top_left, largura - 34);
  d.drawFastHLine(x, y + TAR_LINHA_A - 1, largura, TEMA_LINHA);
}

void tar_eventos_abrir(void)
{
  lista_definir(&s_lista, ROLAGEM_INICIO, 0, item_altura, item_desenhar, nullptr);
}

void tar_eventos_esconder(void) { lista_esconder(&s_lista); }

bool tar_eventos_arrastar(int x, int y, bool pressionado)
{
  return lista_arrastar(&s_lista, x, y, pressionado);
}

// 'tudo' = foto nova ou pagina nova: o titulo e a lista inteira de novo; senao so a rolagem.
void tar_eventos_desenhar(lgfx::LovyanGFX& d, const area_t& c, bool tudo)
{
  const area_t j = janela_lista(c);
  if (tudo) {
    char t[40];
    snprintf(t, sizeof(t), tr("%lu desde o boot"), (unsigned long)tab5_monitor_total_eventos());
    const int x = c.x + TEMA_MARGEM, l = c.largura - 2 * TEMA_MARGEM;
    const int y_t = c.y + 12;
    d.fillRect(x, y_t, l, TAR_TITULO_A, TEMA_FUNDO);
    tab5_escrever(d, t, x + l, y_t + 16, TEMA_LETRA_CORPO, false, TEMA_TEXTO_2, TEMA_FUNDO, top_right);
    const int l_dir = tar_largura_texto(d, t, TEMA_LETRA_CORPO, false);
    tar_titulo_pagina(d, x, y_t, l - l_dir - TAR_GAP, tr("Eventos"));

    if (tar_nev == 0) {
      lista_esconder(&s_lista);
      d.fillRect(j.x, j.y, j.largura, j.altura, TEMA_FUNDO);
      tab5_escrever(d, tr("Nenhum evento — tudo dentro dos limites"), j.x + j.largura / 2, j.y + 40,
                    TEMA_LETRA_CORPO, false, TEMA_TEXTO_3, TEMA_FUNDO, top_center, j.largura);
      return;
    }
    lista_itens_mudaram(&s_lista, tar_nev);
  }
  if (tar_nev > 0) { lista_desenhar(&s_lista, d, j, TEMA_FUNDO, tudo); }
}
