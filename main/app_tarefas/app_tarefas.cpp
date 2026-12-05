// APP TAREFAS - a JANELA do monitor do sistema (services/tab5_monitor).
//
// Este app NAO MEDE NADA. Quem mede e o servico, o tempo todo, com o app aberto
// ou fechado: CPU por tarefa, memoria, picos e eventos disparados por gatilhos.
// Aqui so se mostra o que ele ja guardou - inclusive o que aconteceu enquanto
// ninguem olhava.
//
// O DESENHO (padrao de interface, molde B "trilho + pagina", como o Mesh):
//   - trilho a esquerda (kit_trilho_*) com 4 paginas: Resumo, Tarefas, Memoria
//     e Eventos; os glifos sao primitivas (sem fonte de icone);
//   - Resumo: cartoes de CPU, RAM, PSRAM e pilha, os apps abertos, o que segura
//     o sono e os ultimos eventos (tocar neles abre a pagina Eventos);
//   - Tarefas: lista filtravel e ordenavel; deitado o detalhe fica ao lado, em
//     pe ele ocupa a tela inteira (cabecalho com seta; ESC tambem volta);
//   - Memoria: RAM interna, PSRAM e programa (flash), mais o grafico de 5 min;
//   - Eventos: a lista de tudo o que os gatilhos registraram.
//   Em pe ou deitado (ORI_SEGUE_IMU): toda a geometria sai da area recebida e o
//   toque refaz a MESMA conta com a area na origem.
//
// QUANDO REDESENHA: uma vez por segundo, so se a foto mudou (uptime_s) ou se
// mudou de pagina/escolha/giro. Cada cartao e pintado por inteiro (fundo +
// conteudo) de uma vez, entao nao pisca; a pagina inteira (trilho e fundo) so
// ao abrir, trocar de pagina ou girar. As listas rolam por arraste sem esperar
// a foto. O estado grande (a foto, os historicos) mora na PSRAM.
//
// SIMBOLOS: os que cruzam arquivos levam o prefixo tar_ (ver o header interno).

#include "sdkconfig.h"
#include "app_tarefas_interno.hpp"
#include "tab5_teclado.hpp"
#include "esp_attr.h"
#include "esp_timer.h"

// ---------------------------------------------------------------------------
// Estado
// ---------------------------------------------------------------------------
EXT_RAM_BSS_ATTR mon_foto_t   tar_f;                  // a foto que a tela mostra
EXT_RAM_BSS_ATTR static mon_foto_t s_nova;            // a ultima que o monitor entregou
EXT_RAM_BSS_ATTR mon_evento_t tar_ev[MON_EVENTOS_N];
EXT_RAM_BSS_ATTR float        tar_hist_cpu[MON_HIST_N];
EXT_RAM_BSS_ATTR uint32_t     tar_hist_ram[MON_HIST_N];
int  tar_nev   = 0;
int  tar_nhist = 0;
bool tar_atrasado = false;

static tar_pagina_t s_pag = TAR_PAG_RESUMO;
static bool s_forcar = true;      // proxima passada pinta a pagina inteira
static bool s_sujo   = false;     // algo mudou por toque: repinta o conteudo ja
static bool s_tem_foto = false;   // ja houve uma foto boa

bool tar_em_pe(const area_t& a) { return a.largura < a.altura; }

area_t tar_area_corpo(const area_t& a)
{
  return area_t{ a.x + KIT_TRILHO_L, a.y, a.largura - KIT_TRILHO_L, a.altura };
}

// ---------------------------------------------------------------------------
// Pecas de desenho compartilhadas
// ---------------------------------------------------------------------------
void tar_cartao(lgfx::LovyanGFX& d, int x, int y, int l, int a, uint16_t cor)
{
  d.fillRoundRect(x, y, l, a, TEMA_RAIO_G, cor);
}

// Barra: fundo TEMA_SUPERFICIE_ALTA, cheio pela cor dada (fracao 0..1).
void tar_barra(lgfx::LovyanGFX& d, int x, int y, int l, int h, float fracao, uint16_t cor)
{
  d.fillRoundRect(x, y, l, h, h / 2, TEMA_SUPERFICIE_ALTA);
  if (fracao < 0.0f) { fracao = 0.0f; }
  if (fracao > 1.0f) { fracao = 1.0f; }
  int w = (int)(fracao * (float)l);
  if (fracao > 0.0f && w < h) { w = h; }   // menos que a altura nao fecha a ponta redonda
  if (w > 0) { d.fillRoundRect(x, y, w, h, h / 2, cor); }
}

int tar_largura_texto(lgfx::LovyanGFX& d, const char* t, int px, bool negrito)
{
  d.setFont(tab5_fonte_suave(negrito, px));
  d.setTextSize(1);
  return (int)d.textWidth(t);
}

int tar_pilula(lgfx::LovyanGFX& d, int x, int y, const char* t, uint16_t cor_texto, uint16_t fundo, int max_l)
{
  char b[64];
  snprintf(b, sizeof(b), "%s", t);
  const int pad = 14;
  d.setFont(tab5_fonte_suave(false, TEMA_LETRA_LEGENDA));
  d.setTextSize(1);
  if (max_l > 0) { tab5_cortar_com_reticencias(d, b, sizeof(b), max_l - 2 * pad); }
  const int l = (int)d.textWidth(b) + 2 * pad;
  d.fillRoundRect(x, y, l, TAR_PILULA_A, TAR_PILULA_A / 2, fundo);
  tab5_escrever(d, b, x + pad, y + (TAR_PILULA_A - TEMA_LETRA_LEGENDA) / 2, TEMA_LETRA_LEGENDA, false,
                cor_texto, fundo);
  return l;
}

void tar_grafico(lgfx::LovyanGFX& d, int x, int y, int l, int a, const float* v, int n, int cap,
                 float ymax, uint16_t cor, uint16_t fundo, float ref)
{
  d.fillRect(x, y, l, a, fundo);
  for (int k = 1; k < 4; ++k) { d.drawFastHLine(x, y + (a * k) / 4, l, TAB5_GRAFICO_COR_GRADE); }
  if (ymax <= 0.0f) { ymax = 1.0f; }
  if (ref >= 0.0f && ref <= ymax) {   // linha tracejada de referencia (limiar)
    const int ry = y + a - 1 - (int)(ref * (float)(a - 2) / ymax);
    for (int px = x; px < x + l; px += 14) {
      d.drawFastHLine(px, ry, (px + 8 <= x + l) ? 8 : x + l - px, TEMA_ALERTA);
    }
  }
  int px0 = 0, py0 = 0;
  for (int k = 0; k < n; ++k) {
    // Alinhado a direita: o mais novo na borda; o grafico enche da direita para a esquerda.
    const int px = x + ((cap - n + k) * (l - 1)) / (cap > 1 ? cap - 1 : 1);
    float f = v[k] / ymax;
    if (f < 0.0f) { f = 0.0f; }
    if (f > 1.0f) { f = 1.0f; }
    const int py = y + a - 2 - (int)(f * (float)(a - 4));
    if (k > 0) { tab5_linha_grossa(d, (float)px0, (float)py0, (float)px, (float)py, 1.5f, cor); }
    px0 = px; py0 = py;
  }
}

void tar_titulo_pagina(lgfx::LovyanGFX& d, int x, int y, int l, const char* titulo)
{
  tab5_escrever(d, titulo, x, y + 8, TEMA_LETRA_TITULO, true, TEMA_TEXTO, TEMA_FUNDO, top_left, l);
}

void tar_ha_quanto(char* buf, size_t n, uint32_t agora, uint32_t em)
{
  const uint32_t s = (agora >= em) ? agora - em : 0;
  if      (s < 60)   { snprintf(buf, n, tr("há %u s"), (unsigned)s); }
  else if (s < 3600) { snprintf(buf, n, tr("há %u min"), (unsigned)(s / 60)); }
  else               { snprintf(buf, n, tr("há %u h %02u"), (unsigned)(s / 3600), (unsigned)((s % 3600) / 60)); }
}

void tar_bytes_curto(char* buf, size_t n, uint32_t b)
{
  if      (b >= 1024u * 1024u) { snprintf(buf, n, "%.1f MB", b / (1024.0 * 1024.0)); }
  else if (b >= 1024u)         { snprintf(buf, n, "%u KB", (unsigned)(b / 1024u)); }
  else                         { snprintf(buf, n, "%u B", (unsigned)b); }
}

void tar_uptime_txt(char* buf, size_t n, uint32_t s)
{
  if      (s < 3600)  { snprintf(buf, n, "%um%02us", (unsigned)(s / 60), (unsigned)(s % 60)); }
  else if (s < 86400) { snprintf(buf, n, "%uh%02u", (unsigned)(s / 3600), (unsigned)((s % 3600) / 60)); }
  else                { snprintf(buf, n, "%ud %uh", (unsigned)(s / 86400), (unsigned)((s % 86400) / 3600)); }
}

// Cor do dono da tarefa (a bolinha).
uint16_t tar_cor_dono(int tipo)
{
  switch (tipo) {
    case DONO_APP:     return TEMA_DESTAQUE;
    case DONO_FUNDO:   return TEMA_TEXTO_2;
    case DONO_SERVICO: return TEMA_INFO;
    default:           return TEMA_TEXTO_3;
  }
}

uint16_t tar_cor_nivel(int nivel)
{
  return nivel == MEM_CRITICO ? TEMA_PERIGO : nivel == MEM_ATENCAO ? TEMA_ALERTA : TEMA_SUCESSO;
}

// Pilha < 1 KB: alerta; < 512 B: perigo.
uint16_t tar_cor_pilha(uint32_t livre)
{
  return livre < 512 ? TEMA_PERIGO : livre < 1024 ? TEMA_ALERTA : TEMA_TEXTO;
}

uint16_t tar_cor_folga(uint32_t livre, uint32_t total)
{
  if (total == 0) { return TEMA_TEXTO_3; }
  const int pct = (int)((uint64_t)livre * 100 / total);
  return (pct < 10) ? TEMA_PERIGO : (pct < 25) ? TEMA_ALERTA : TEMA_SUCESSO;
}

// Regra simples por palavras do texto do evento (o monitor nao guarda o tipo).
uint16_t tar_cor_evento(const char* t)
{
  if (strstr(t, "voltou") || strstr(t, "-> normal")) { return TEMA_SUCESSO; }
  if (strstr(t, "memoria") || strstr(t, "RAM") || strstr(t, "pilha") || strstr(t, "CPU")) { return TEMA_ALERTA; }
  return TEMA_TEXTO_3;
}

void tar_pedir_repintar(void)
{
  s_sujo = true;
  sistema_pedir_redesenho();
}

void tar_pedir_completo(void)
{
  s_forcar = true;
  sistema_pedir_redesenho_completo();
}

// ---------------------------------------------------------------------------
// Trilho
// ---------------------------------------------------------------------------
// Glifos por primitivas, em fracao do lado: saem limpos em qualquer tamanho.
static void glifo(lgfx::LovyanGFX& d, int i, int cx, int cy, int lado, uint16_t cor, uint16_t fundo)
{
  switch (i) {
    case TAR_PAG_RESUMO: {   // 4 quadradinhos 2x2 arredondados
      const int q = lado * 38 / 100, g = lado * 10 / 100;
      const int x0 = cx - (2 * q + g) / 2, y0 = cy - (2 * q + g) / 2;
      for (int k = 0; k < 4; ++k) {
        d.fillRoundRect(x0 + (k % 2) * (q + g), y0 + (k / 2) * (q + g), q, q, q / 4, cor);
      }
      break;
    }
    case TAR_PAG_TAREFAS: {   // 3 linhas, cada uma com um ponto a esquerda
      const int esp = lado * 30 / 100, esp_l = lado / 12 > 2 ? lado / 12 : 2;
      for (int k = -1; k <= 1; ++k) {
        const int y = cy + k * esp;
        d.fillCircle(cx - lado * 36 / 100, y, esp_l, cor);
        d.fillRoundRect(cx - lado * 18 / 100, y - esp_l / 2, lado * 58 / 100, esp_l, esp_l / 2, cor);
      }
      break;
    }
    case TAR_PAG_MEMORIA: {   // chip: corpo vazado com perninhas
      const int c = lado * 52 / 100, t = lado / 11 > 2 ? lado / 11 : 2;
      d.fillRoundRect(cx - c / 2, cy - c / 2, c, c, t, cor);
      d.fillRoundRect(cx - c / 2 + t, cy - c / 2 + t, c - 2 * t, c - 2 * t, t / 2, fundo);
      const int pl = lado * 14 / 100;   // comprimento da perna
      for (int k = -1; k <= 1; ++k) {
        const int o = k * (c / 3);
        d.fillRect(cx + o - t / 2, cy - c / 2 - pl, t, pl, cor);
        d.fillRect(cx + o - t / 2, cy + c / 2,      t, pl, cor);
        d.fillRect(cx - c / 2 - pl, cy + o - t / 2, pl, t, cor);
        d.fillRect(cx + c / 2,      cy + o - t / 2, pl, t, cor);
      }
      break;
    }
    default: {   // sino
      const int r = lado * 26 / 100;
      d.fillCircle(cx, cy - lado * 6 / 100, r, cor);
      d.fillRect(cx - r, cy - lado * 6 / 100, 2 * r, lado * 22 / 100, cor);
      d.fillRoundRect(cx - r * 13 / 10, cy + lado * 14 / 100, r * 26 / 10, lado * 8 / 100, lado * 4 / 100, cor);
      d.fillCircle(cx, cy + lado * 30 / 100, lado * 7 / 100, cor);
      break;
    }
  }
}

static void desenhar_trilho(lgfx::LovyanGFX& d, const area_t& a)
{
  const char* nomes[TAR_PAG_TOTAL] = { tr("Resumo"), tr("Tarefas"), tr("Memória"), tr("Eventos") };
  kit_trilho_desenhar(d, a, TAR_PAG_TOTAL, (int)s_pag, nomes, glifo, TAR_TRILHO_PE);
}

void tar_ir_para_pagina(tar_pagina_t p)
{
  if (p != s_pag) {
    s_pag = p;
    tar_lista_esconder();
    tar_eventos_esconder();
  }
  s_forcar = true;
  sistema_pedir_redesenho_completo();
}

// ---------------------------------------------------------------------------
// Desenho
// ---------------------------------------------------------------------------
// Dados que as paginas leem a cada foto nova.
static void carregar_dados(void)
{
  tar_nev = tab5_monitor_eventos(tar_ev, MON_EVENTOS_N);
  if (s_pag == TAR_PAG_RESUMO || s_pag == TAR_PAG_MEMORIA) {
    tar_nhist = tab5_monitor_historico(tar_hist_cpu, tar_hist_ram, nullptr, MON_HIST_N);
  }
}

// Rolagem entre duas fotos: so a lista visivel, sem tocar no resto.
static void so_rolagem(lgfx::LovyanGFX& d, const area_t& a)
{
  const bool frente = tar_lista_na_frente(a);
  const area_t c = frente ? a : tar_area_corpo(a);
  if (s_pag == TAR_PAG_TAREFAS) { tar_lista_desenhar(d, a, c, false); }
  else if (s_pag == TAR_PAG_EVENTOS) { tar_eventos_desenhar(d, c, false); }
}

static void desenhar(lgfx::LovyanGFX& d, const area_t& a)
{
  const auto estilo = d.getTextStyle();
  bool completo = sistema_area_foi_limpa() || s_forcar;

  const bool tem = tab5_monitor_foto(&s_nova);
  // FOTO VELHA: o monitor amostra a 1 Hz (10 s com a tela apagada, mas ao abrir
  // o app pede-se uma amostra na hora). Passando de 5 s com a tela acesa, avisa.
  const uint32_t agora_s = (uint32_t)(esp_timer_get_time() / 1000000LL);
  const uint32_t atraso = (tem && agora_s > s_nova.uptime_s) ? agora_s - s_nova.uptime_s : 0;
  const bool atrasado = tem && atraso > 5;

  const bool mudou = tem && (completo || s_sujo || !s_tem_foto || s_nova.uptime_s != tar_f.uptime_s
                             || atrasado != tar_atrasado);
  if (!mudou && s_tem_foto) {
    so_rolagem(d, a);
    d.setTextStyle(estilo);
    return;
  }

  d.setTextDatum(top_left);
  if (!tem && !s_tem_foto) {
    d.fillRect(a.x, a.y, a.largura, a.altura, TEMA_FUNDO);
    tab5_escrever(d, tr("monitor ainda sem a primeira amostra..."), a.x + a.largura / 2, a.y + a.altura / 2,
                  TEMA_LETRA_CORPO, false, TEMA_TEXTO_2, TEMA_FUNDO, top_center, a.largura - 2 * TEMA_MARGEM);
    d.setTextStyle(estilo);
    return;
  }
  tar_f = s_nova;
  s_tem_foto = true;
  tar_atrasado = atrasado;
  s_sujo = false;
  s_forcar = false;
  carregar_dados();

  // A lista confere a escolha: em pe, tarefa que sumiu fecha o detalhe - e isso
  // muda a moldura, entao a pagina inteira de novo.
  const bool frente_antes = tar_lista_na_frente(a);
  tar_lista_atualizar(a);
  const bool frente = tar_lista_na_frente(a);
  if (frente != frente_antes) { completo = true; }

  if (completo) {
    d.fillRect(a.x, a.y, a.largura, a.altura, TEMA_FUNDO);
    if (!frente) { desenhar_trilho(d, a); }
  }
  const area_t c = frente ? a : tar_area_corpo(a);

  switch (s_pag) {
    case TAR_PAG_TAREFAS: tar_lista_desenhar(d, a, c, true); break;
    case TAR_PAG_MEMORIA: tar_memoria_desenhar(d, c); break;
    case TAR_PAG_EVENTOS: tar_eventos_desenhar(d, c, true); break;
    default:              tar_resumo_desenhar(d, c); break;
  }

  // Rodape vermelho: so com a foto velha (a faixa fica na margem de baixo de
  // todas as paginas; sem aviso ela e apagada).
  const int ry = c.y + c.altura - TEMA_MARGEM;
  d.fillRect(c.x, ry, c.largura, TEMA_MARGEM, TEMA_FUNDO);
  if (tar_atrasado) {
    char b[64];
    snprintf(b, sizeof(b), tr("monitor sem amostra há %u s"), (unsigned)atraso);
    tab5_escrever(d, b, c.x + c.largura / 2, ry + 2, TEMA_LETRA_LEGENDA, false, TEMA_PERIGO, TEMA_FUNDO, top_center);
  }
  d.setTextStyle(estilo);
}

// ---------------------------------------------------------------------------
// Toque
// ---------------------------------------------------------------------------
static void ao_tocar_nivel(int x, int y, bool pressionado)
{
  bool rolou = false;
  rolou |= tar_lista_arrastar(x, y, pressionado);
  rolou |= tar_eventos_arrastar(x, y, pressionado);
  if (rolou) { sistema_pedir_redesenho(); }
}

static void ao_tocar(int x, int y)
{
  const area_t a = sistema_area();
  // O toque chega relativo a area: a mesma conta do desenho, com a area na origem.
  const area_t o = { 0, 0, a.largura, a.altura };

  // Em pe, o detalhe de uma tarefa cobre a tela: sem trilho embaixo do dedo.
  if (s_pag == TAR_PAG_TAREFAS && tar_lista_na_frente(o)) { tar_lista_tocar(o, o, x, y); return; }

  if (x < KIT_TRILHO_L) {
    const int i = kit_trilho_tocado(o, TAR_PAG_TOTAL, TAR_TRILHO_PE, x, y);
    if (i >= 0) { tar_ir_para_pagina((tar_pagina_t)i); }
    return;
  }
  const area_t c = tar_area_corpo(o);
  switch (s_pag) {
    case TAR_PAG_TAREFAS: tar_lista_tocar(o, c, x, y); break;
    case TAR_PAG_EVENTOS: break;   // so rola (o arraste ja foi tratado)
    case TAR_PAG_MEMORIA: break;
    default:              tar_resumo_tocar(c, x, y); break;
  }
}

// ESC faz o mesmo que a seta de voltar do detalhe.
static void ao_teclar(const char*, uint8_t codigo, uint8_t)
{
  if (codigo == TAB5_TECLA_ESC && tar_lista_na_frente(sistema_area())) {
    tar_lista_voltar();
  }
}

// ---------------------------------------------------------------------------
// Ciclo de vida
// ---------------------------------------------------------------------------
static bool ao_abrir(void)
{
  tar_lista_abrir();
  tar_eventos_abrir();
  s_pag = TAR_PAG_RESUMO;
  s_forcar = true;
  s_sujo = false;
  s_tem_foto = false;
  tar_atrasado = false;
  tab5_monitor_pedir_amostra();   // foto nova na hora, sem esperar o proximo segundo
  return true;
}

static void ao_fechar(void) { }

// Voltou do repouso com o app na tela: com a tela apagada o monitor amostra mais
// devagar, entao pede uma foto nova.
static void ao_retomar(void)
{
  tab5_monitor_pedir_amostra();
  s_forcar = true;
}

static void ao_girar(void)
{
  tar_lista_ao_girar();
  s_forcar = true;
}

// O ritmo de meio segundo so enquanto o "Zerar picos" esta armado: o desenho
// precisa perceber os 4 s para desarmar.
static uint32_t periodo_agora(void) { return tar_lista_armado() ? 500 : 1000; }

// ---------------------------------------------------------------------------
// ICONE DA TELA INICIAL
// ---------------------------------------------------------------------------
// Primitivas e fracao do lado: sai limpo em qualquer tamanho, nao gasta flash.
// Barras de altura diferente: o app e um monitor, e monitor se reconhece pelo
// perfil irregular. Cores so do tema.
static void icone_tarefas(lgfx::LovyanGFX& d, int x, int y, int lado)
{
  d.fillRoundRect(x, y, lado, lado, lado / 6, TEMA_SUPERFICIE);

  const float alt[4] = { 0.30f, 0.52f, 0.22f, 0.42f };
  const int larg = lado / 9;
  const int vao  = lado / 22;
  const int base = y + (int)(0.76f * lado);
  int bx = x + (int)(0.20f * lado);

  for (int i = 0; i < 4; ++i) {
    const int h = (int)(alt[i] * lado);
    // A segunda em alerta: o app existe para achar quem esta gastando.
    d.fillRoundRect(bx, base - h, larg, h, larg / 3, (i == 1) ? TEMA_ALERTA : TEMA_SUCESSO);
    bx += larg + vao;
  }
  // Linha de base: da chao as barras e fecha a leitura de grafico.
  d.fillRect(x + (int)(0.16f * lado), base + lado / 40, (int)(0.68f * lado), lado / 40, TEMA_TEXTO_3);
}

extern const app_t APP_TAREFAS = {
  .nome  = "Tarefas",
  .cor   = TEMA_APP_LIMA,
  .perfil = { .imu = true },   // a tela segue o aparelho (em pe ou deitado)
  .orientacao = ORI_SEGUE_IMU,
  .ao_abrir  = ao_abrir,
  .ao_fechar = ao_fechar,
  .ao_retomar = ao_retomar,
  .desenhar  = desenhar,
  .ao_tocar  = ao_tocar,
  .ao_tocar_nivel = ao_tocar_nivel,
  .ao_teclar = ao_teclar,
  .periodo_ms = 1000,   // o monitor amostra a 1 Hz; a janela acompanha
  .periodo_agora = periodo_agora,
  .icone = icone_tarefas,
  .ao_girar = ao_girar,
  .fundo_tema = true,
};
