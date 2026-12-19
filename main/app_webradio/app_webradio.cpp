// APP RADIO - a janela do radio online. Este app e SO A INTERFACE: quem abre a
// conexao, decodifica, guarda as favoritas e fala com o Radio Browser e o
// servico do sistema (services/tab5_webradio). Fechar o app nao para o radio;
// com ele fechado a barra mostra a estacao e a central de avisos tem o
// miniplayer (que abre este app, pelo nome "Radio" que passamos no tocar).
//
// TRES ABAS, desenhadas a mao como as da Musica:
//   FAVORITAS - a lista das estacoes guardadas; tocar num item toca a estacao.
//   BUSCAR    - o campo "Nome da radio" (teclado virtual), botoes rapidos de
//               genero e a lista de resultados, com a estrela de favoritar.
//   TOCANDO   - a estacao grande, o titulo que o servidor manda, a linha
//               tecnica, o estado, o quanto de som ha guardado e os botoes.
// Nas duas primeiras, com o radio ligado, o miniplayer fica no rodape.
//
// O QUE ESTA TELA SABE DO SERVICO: so as versoes (estado, catalogo, favoritas).
// A cada passada ela compara e so copia/redesenha o que mudou. Nada de rede,
// cartao ou decodificacao aqui.

#include "app.h"
#include "idioma.h"
#include "tab5_ui.hpp"
#include "tab5_tema.hpp"
#include "tab5_tela.hpp"
#include "pintura.hpp"
#include "lista.hpp"
#include "teclado_virtual.hpp"
#include "tab5_teclado.hpp"
#include "tab5_webradio.hpp"
#include "tab5_webradio_web.hpp"

#include "esp_heap_caps.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <math.h>

#define APP_NOME "Rádio"   // o mesmo nome da parte de fundo do servico: o miniplayer da central abre este app

typedef tab5_webradio_estacao_t estacao_t;
typedef enum { ABA_FAVORITAS, ABA_BUSCAR, ABA_TOCANDO } aba_t;

#define FAV_MAX WEBRADIO_FAVORITAS_MAX
#define RES_MAX WEBRADIO_RESULTADOS_MAX

// ---- geometria (tudo relativo a area do app) -------------------------------------
static const int M = 24;
static const int ABAS_Y = 12, ABAS_A = 60;
static const int CONT_Y = ABAS_Y + ABAS_A + 12;   // onde o conteudo de cada aba comeca
static const int LIN_A = 96;                      // altura de uma estacao na lista
static const int MINI_A = 104;                    // o miniplayer
static const int CAMPO_A = 72;                    // o campo de busca
static const int CHIP_A = 52, CHIP_FOLGA = 12;    // botoes rapidos de genero
static const int RODAPE_A = 40;                   // o aviso do Radio Browser

// Onde fica a aba i (x e largura): desenho e toque usam a mesma conta.
static void aba_geo(const area_t& a, int i, int* x, int* w)
{
  const int folga = 14;
  *w = (a.largura - 2 * M - 2 * folga) / 3;
  *x = M + i * (*w + folga);
}

// A aba TOCANDO. Em pe: o icone grande em cima e o texto embaixo, centrado.
// Deitado: o icone a esquerda e o resto numa coluna a direita.
typedef struct { int icone_x, icone_y, icone_l, ix, iw, nome_y, titulo_y, tec_y, status_y, anel_y, ctrl_y; } geo_tc_t;
static geo_tc_t geo_tc(const area_t& a)
{
  geo_tc_t g;
  if (a.largura > a.altura) {
    g.icone_l  = a.altura - CONT_Y - 2 * M;
    if (g.icone_l > 360) { g.icone_l = 360; }
    g.icone_x  = M;
    g.icone_y  = CONT_Y + M;
    g.ix       = g.icone_x + g.icone_l + M;
    g.iw       = a.largura - g.ix;
    g.nome_y   = CONT_Y + 40;
    g.titulo_y = g.nome_y + 52;
    g.tec_y    = g.titulo_y + 44;
    g.status_y = g.tec_y + 44;
    g.anel_y   = g.status_y + 58;
    g.ctrl_y   = g.anel_y + 122;
    return g;
  }
  g.icone_l  = a.largura - 2 * 100;
  if (g.icone_l > 400) { g.icone_l = 400; }
  g.icone_x  = (a.largura - g.icone_l) / 2;
  g.icone_y  = CONT_Y + 20;
  g.ix       = 0;
  g.iw       = a.largura;
  g.nome_y   = g.icone_y + g.icone_l + 52;
  g.titulo_y = g.nome_y + 52;
  g.tec_y    = g.titulo_y + 44;
  g.status_y = g.tec_y + 44;
  g.anel_y   = g.status_y + 70;
  g.ctrl_y   = g.anel_y + 130;
  return g;
}

// "Nada tocando": o botao "Tocar a ultima" (x, y, largura, altura).
static void botao_ultima(const area_t& a, int* x, int* y, int* l, int* h)
{
  const int cy_icone = CONT_Y + (a.altura - CONT_Y) / 3;
  *l = 360;
  *h = 76;
  *x = (a.largura - *l) / 2;
  *y = cy_icone + 100 + 48 + 44;
}

// ---- icones (primitivas: a fonte nao tem esses simbolos) -------------------------
// Pequenos desenhos que a Musica tambem tem: cada app tem os seus, estaticos.
static void ic_tocar(lgfx::LovyanGFX& d, int cx, int cy, int r, uint16_t c)
{
  d.fillTriangle(cx - r * 4 / 10, cy - r / 2, cx - r * 4 / 10, cy + r / 2, cx + r * 6 / 10, cy, c);
}
static void ic_pausa(lgfx::LovyanGFX& d, int cx, int cy, int r, uint16_t c)
{
  const int w = r * 3 / 10, h = r;
  d.fillRoundRect(cx - w - r / 8, cy - h / 2, w, h, 3, c);
  d.fillRoundRect(cx + r / 8, cy - h / 2, w, h, 3, c);
}
static void ic_pular(lgfx::LovyanGFX& d, int cx, int cy, int s, bool frente, uint16_t c)
{
  const int dir = frente ? 1 : -1;
  d.fillTriangle(cx - dir * s, cy - s, cx - dir * s, cy + s, cx + dir * (s * 7 / 10), cy, c);
  d.fillRoundRect(frente ? cx + s * 7 / 10 : cx - s * 7 / 10 - 6, cy - s, 6, 2 * s, 2, c);
}

// A estrela de favoritar: cheia (favorita) ou so o contorno.
static void ic_estrela(lgfx::LovyanGFX& d, int cx, int cy, int r, uint16_t c, bool cheia)
{
  float px[10], py[10];
  for (int k = 0; k < 10; ++k) {
    const float ang = -(float)M_PI / 2 + k * (float)M_PI / 5;
    const float raio = (k % 2 == 0) ? (float)r : r * 0.42f;   // pontas e vaos, alternados
    px[k] = cx + raio * cosf(ang);
    py[k] = cy + raio * sinf(ang);
  }
  for (int k = 0; k < 10; ++k) {
    const int j = (k + 1) % 10;
    if (cheia) { d.fillTriangle(cx, cy, (int)lroundf(px[k]), (int)lroundf(py[k]), (int)lroundf(px[j]), (int)lroundf(py[j]), c); }
    else       { tab5_linha_grossa(d, px[k], py[k], px[j], py[j], 1.6f, c); }
  }
}

static void ic_lupa(lgfx::LovyanGFX& d, int cx, int cy, int s, uint16_t c)
{
  d.drawCircle(cx - s / 5, cy - s / 5, s * 3 / 8, c);
  d.drawCircle(cx - s / 5, cy - s / 5, s * 3 / 8 - 1, c);
  tab5_linha_grossa(d, cx + s / 12, cy + s / 12, cx + s / 2, cy + s / 2, 2.0f, c);
}

// A radio antiga dentro do quadrado (x, y, l): corpo arredondado, alto-falante
// circular com grade, dois botoes, o mostrador e a antena inclinada. 'fundo' e
// a cor por tras (o que o alto-falante e os botoes "furam").
static void ic_radio(lgfx::LovyanGFX& d, int x, int y, int l, uint16_t cor, uint16_t fundo)
{
  const int cx0 = x + l * 10 / 100, cy0 = y + l * 34 / 100, cw = l * 80 / 100, ch = l * 50 / 100;
  d.fillRoundRect(cx0, cy0, cw, ch, l / 10, cor);
  // A antena: do canto de cima do corpo para cima e para a esquerda.
  tab5_linha_grossa(d, (float)(x + l * 72 / 100), (float)cy0, (float)(x + l * 36 / 100), (float)(y + l * 12 / 100), l / 36.0f + 1.0f, cor);
  // O alto-falante: um disco com tres linhas de grade.
  const int sx = x + l * 33 / 100, sy = cy0 + ch / 2, sr = ch * 36 / 100;
  d.fillCircle(sx, sy, sr, fundo);
  const int grossura = l / 40 + 2;
  for (int k = -1; k <= 1; ++k) {
    const int dy = k * sr / 2;
    const int dx = (int)sqrtf((float)(sr * sr - dy * dy)) - 2;
    d.fillRect(sx - dx, sy + dy - grossura / 2, 2 * dx, grossura, cor);
  }
  // Dois botoes e o mostrador, do lado direito.
  const int kr = l / 20 + 1;
  d.fillCircle(x + l * 62 / 100, cy0 + ch * 30 / 100, kr, fundo);
  d.fillCircle(x + l * 77 / 100, cy0 + ch * 30 / 100, kr, fundo);
  d.fillRoundRect(x + l * 56 / 100, cy0 + ch * 64 / 100, l * 28 / 100, l / 20 + 2, 2, fundo);
}

// ---- estado ------------------------------------------------------------------------
static aba_t     s_aba = ABA_BUSCAR;
static bool      s_aba_auto = false;         // a aba ainda e a escolha automatica (espera as favoritas carregarem)
static pintura_t s_p;
static uint32_t  s_pag_sig = 0;              // o "formato" da pagina na ultima passada: mudou, refaz o conteudo

// O que o servico disse na ultima passada. As listas moram na PSRAM (ao_abrir).
static tab5_webradio_estado_t s_est;
static uint32_t s_v_est, s_v_cat, s_v_fav;
static estacao_t* s_fav = nullptr;
static int        s_n_fav = 0;
static estacao_t* s_res = nullptr;
static int        s_n_res = 0;
static bool       s_res_fav[RES_MAX];        // o resultado i ja e favorita (a estrela)
static tab5_webradio_cat_fase_t s_cat_fase = WEBRADIO_CAT_VAZIO;
static char       s_cat_erro[64];
static estacao_t  s_atual, s_ultima;          // a pedida por ultimo; a que o servico guardou como ultima
static bool       s_tem_atual = false, s_atual_fav = false, s_tem_ultima = false;
static char       s_tocando_chave[WEBRADIO_NOME];   // quem toca agora (uuid, ou o nome); "" = nenhuma

// As duas listas rolaveis: cada uma lembra a sua rolagem.
typedef struct { const estacao_t* v; const int* n; const bool* estrela; } fonte_t;
static fonte_t s_fonte_fav, s_fonte_res;
static lista_t s_l_fav, s_l_res;

// A busca.
static char     s_busca_txt[41] = "";
static bool     s_digitando = false;
static tecvirt_t s_kb;
static int      s_chip_sel = -1;             // o botao rapido da busca atual (-1 = por nome)
static int      s_chip_x[16], s_chip_y[16], s_chip_w[16];   // medidos no desenho, lidos no toque
static int      s_busca_lista_y = 0;         // onde a lista de resultados comeca
static bool     s_mini_on = false;           // o miniplayer esta na tela (o toque confere)

// Ultimos valores desenhados na aba TOCANDO (pintura_mudou_i).
static int      s_ult_anel_pct, s_ult_anel_s;

// ---- botoes rapidos de genero -----------------------------------------------------
typedef struct { const char* rotulo; tab5_webradio_busca_t tipo; const char* termo; } chip_t;
static const chip_t CHIPS[] = {
  { N_("Mais tocadas"), WEBRADIO_BUSCA_TOP, "" },
  { N_("Pop"),          WEBRADIO_BUSCA_TAG, "pop" },
  { N_("Rock"),         WEBRADIO_BUSCA_TAG, "rock" },
  { N_("Jazz"),         WEBRADIO_BUSCA_TAG, "jazz" },
  { N_("MPB"),          WEBRADIO_BUSCA_TAG, "mpb" },
  { N_("Sertanejo"),    WEBRADIO_BUSCA_TAG, "sertanejo" },
  { N_("Notícias"),     WEBRADIO_BUSCA_TAG, "news" },
  { N_("Gospel"),       WEBRADIO_BUSCA_TAG, "gospel" },
  { N_("Clássica"),     WEBRADIO_BUSCA_TAG, "classical" },
};
static const int N_CHIPS = (int)(sizeof(CHIPS) / sizeof(CHIPS[0]));

// ---- perguntas sobre o estado -------------------------------------------------------
// Ligado: conectando, enchendo, tocando, pausado ou reconectando. (O 'ativo' do
// servico so vale depois que a vaga sai da fila; a fase vale desde o pedido.)
static bool radio_ligada(const tab5_webradio_estado_t& e)
{
  return e.fase != WEBRADIO_PARADA && e.fase != WEBRADIO_ERRO;
}
// A aba TOCANDO tem o que mostrar: ligado, ou parou com erro (o motivo fica na tela).
static bool tem_estacao(const tab5_webradio_estado_t& e) { return e.fase != WEBRADIO_PARADA; }
// O botao do meio mostra "pausar" (som saindo ou a caminho) ou "tocar".
static bool mostra_pausa(const tab5_webradio_estado_t& e) { return radio_ligada(e) && e.fase != WEBRADIO_PAUSADA; }

// A estacao e a que toca agora? (so a chave de quem toca, copiada na atualizacao)
static bool e_a_tocando(const estacao_t& e)
{
  if (!s_tocando_chave[0]) { return false; }
  return e.uuid[0] ? !strcmp(e.uuid, s_tocando_chave) : !strcmp(e.nome, s_tocando_chave);
}

// ---- textos -------------------------------------------------------------------------
// Acrescenta 'parte' a 'out', com 'sep' no meio se ja houver texto.
static void juntar(char* out, size_t n, const char* sep, const char* parte)
{
  if (!parte[0]) { return; }
  const size_t k = strlen(out);
  snprintf(out + k, n - k, "%s%s", k ? sep : "", parte);
}

// "AAC+  ·  96 kbps  ·  BR": a segunda linha da estacao na lista.
static void texto_detalhe(const estacao_t& e, char* out, size_t n)
{
  out[0] = '\0';
  juntar(out, n, "  ·  ", e.codec);
  if (e.kbps) {
    char b[16];
    snprintf(b, sizeof(b), "%u kbps", (unsigned)e.kbps);
    juntar(out, n, "  ·  ", b);
  }
  juntar(out, n, "  ·  ", e.pais);
}

// "AAC 44,1 kHz  ·  64 kbps": o que o decodificador achou.
static void texto_tecnico(const tab5_webradio_estado_t& e, char* out, size_t n)
{
  out[0] = '\0';
  juntar(out, n, " ", e.formato);
  if (e.hz) {
    const unsigned v = (unsigned)((e.hz + 50) / 100);   // em decimos de kHz
    char b[24];
    snprintf(b, sizeof(b), tr("%u,%u kHz"), v / 10, v % 10);
    juntar(out, n, " ", b);
  }
  if (e.kbps) {
    char b[16];
    snprintf(b, sizeof(b), "%u kbps", (unsigned)e.kbps);
    juntar(out, n, "  ·  ", b);
  }
}

static void texto_status(const tab5_webradio_estado_t& e, char* out, size_t n)
{
  switch (e.fase) {
    case WEBRADIO_CONECTANDO:   snprintf(out, n, "%s", tr("Conectando...")); break;
    case WEBRADIO_BUFFERIZANDO: snprintf(out, n, "%s", tr("Carregando...")); break;
    case WEBRADIO_TOCANDO:      snprintf(out, n, "%s", tr("Tocando")); break;
    case WEBRADIO_PAUSADA:      snprintf(out, n, "%s", tr("Pausada")); break;
    case WEBRADIO_RECONECTANDO: snprintf(out, n, "%s", tr("Reconectando...")); break;
    case WEBRADIO_ERRO:         snprintf(out, n, tr("Erro: %s"), tr(e.erro)); break;
    default:                    snprintf(out, n, "%s", tr("Parada")); break;
  }
}

static uint16_t cor_status(const tab5_webradio_estado_t& e)
{
  if (e.fase == WEBRADIO_ERRO)   { return TEMA_PERIGO; }
  if (e.fase == WEBRADIO_TOCANDO) { return TEMA_DESTAQUE; }
  return TEMA_TEXTO_2;
}

// ---- lendo o servico -----------------------------------------------------------------
static void atualizar_estrelas(void)
{
  for (int i = 0; i < s_n_res; ++i) {
    s_res_fav[i] = tab5_webradio_e_favorita(s_res[i].uuid[0] ? s_res[i].uuid : s_res[i].url);
  }
}

typedef struct { bool est, cat, fav; } mudou_t;

// Compara as versoes do servico e copia so o que andou. O estado em si e
// pequeno e vem toda passada (o anel e o tempo de som guardado nao tem versao).
static mudou_t atualizar_dados(void)
{
  mudou_t m = { false, false, false };
  tab5_webradio_estado(&s_est);

  const uint32_t ve = tab5_webradio_versao();
  if (ve != s_v_est) { s_v_est = ve; m.est = true; }

  const uint32_t vf = tab5_webradio_favoritas_versao();
  if (vf != s_v_fav) {
    s_v_fav = vf;
    m.fav = true;
    s_n_fav = tab5_webradio_favoritas(s_fav, FAV_MAX);
    lista_itens_mudaram(&s_l_fav, s_n_fav);
  }

  // A busca: enquanto "buscando" olha de novo toda passada (a versao so muda no fim).
  const uint32_t vc = tab5_webradio_catalogo_versao();
  if (vc != s_v_cat || s_cat_fase == WEBRADIO_CAT_BUSCANDO) {
    const tab5_webradio_cat_fase_t fase_ant = s_cat_fase;
    const int n_ant = s_n_res;
    s_n_res = tab5_webradio_resultados(s_res, RES_MAX, &s_cat_fase, s_cat_erro, sizeof(s_cat_erro));
    if (vc != s_v_cat || fase_ant != s_cat_fase || n_ant != s_n_res) {
      m.cat = true;
      atualizar_estrelas();
      lista_itens_mudaram(&s_l_res, s_n_res);
      lista_ao_inicio(&s_l_res);
    }
    s_v_cat = vc;
  }
  // Favoritas mudaram: as estrelas dos resultados acompanham.
  if (m.fav && !m.cat) {
    atualizar_estrelas();
    lista_itens_mudaram(&s_l_res, s_n_res);
  }

  // Quem toca mudou: os itens "em destaque" das duas listas se refazem.
  char chave[sizeof(s_tocando_chave)] = "";
  if (radio_ligada(s_est)) { snprintf(chave, sizeof(chave), "%s", s_est.uuid[0] ? s_est.uuid : s_est.nome); }
  if (strcmp(chave, s_tocando_chave) != 0) {
    snprintf(s_tocando_chave, sizeof(s_tocando_chave), "%s", chave);
    lista_itens_mudaram(&s_l_fav, s_n_fav);
    lista_itens_mudaram(&s_l_res, s_n_res);
  }

  // A estacao da aba TOCANDO e a ultima: so quando algo mudou (a ultima muda
  // junto com a versao das favoritas).
  if (m.est || m.fav) {
    s_tem_atual = tab5_webradio_atual(&s_atual);
    s_atual_fav = s_tem_atual && tab5_webradio_e_favorita(s_atual.uuid[0] ? s_atual.uuid : s_atual.url);
    s_tem_ultima = tab5_webradio_ultima(&s_ultima);
  }
  return m;
}

// ---- as listas -------------------------------------------------------------------------
static int item_altura(int, void*) { return LIN_A; }

static void item_desenhar(lgfx::LovyanGFX& d, int i, int x0, int y, int largura, void* ctx)
{
  const fonte_t* f = (const fonte_t*)ctx;
  if (i < 0 || i >= *f->n) { return; }
  const estacao_t& e = f->v[i];
  const bool toca = e_a_tocando(e);
  const int cy = y + LIN_A / 2;
  d.fillRect(x0, y, largura, LIN_A, TEMA_FUNDO);
  // O quadradinho da esquerda: em destaque se e a que toca.
  const int qx = x0 + M, q = 64;
  const uint16_t fundo_q = toca ? (uint16_t)TEMA_DESTAQUE : (uint16_t)TEMA_SUPERFICIE_ALTA;
  d.fillRoundRect(qx, cy - q / 2, q, q, TEMA_RAIO_M, fundo_q);
  ic_radio(d, qx, cy - q / 2, q, toca ? (uint16_t)TEMA_SOBRE_DESTAQUE : (uint16_t)TEMA_TEXTO_2, fundo_q);
  // A estrela no fim da linha (so nos resultados).
  int dir = x0 + largura - M;
  if (f->estrela) {
    const int sx = x0 + largura - M - 28;
    ic_estrela(d, sx, cy, 24, f->estrela[i] ? (uint16_t)TEMA_APP_AMARELO : (uint16_t)TEMA_TEXTO_3, f->estrela[i]);
    dir = sx - 48;
  }
  const int tx = qx + q + 20;
  char det[96];
  texto_detalhe(e, det, sizeof(det));
  tab5_escrever(d, e.nome, tx, cy - 16, 28, toca, toca ? (uint16_t)TEMA_DESTAQUE : (uint16_t)TEMA_TEXTO, TEMA_FUNDO, middle_left, dir - tx);
  tab5_escrever(d, det, tx, cy + 18, 22, false, TEMA_TEXTO_2, TEMA_FUNDO, middle_left, dir - tx);
}

// ---- o miniplayer ------------------------------------------------------------------------
static void desenhar_mini(lgfx::LovyanGFX& d, const area_t& a, const tab5_webradio_estado_t& e)
{
  const int y = a.y + a.altura - MINI_A, W = a.largura;
  d.fillRect(a.x, y, W, MINI_A, TEMA_FUNDO);
  d.fillRoundRect(a.x + 12, y + 8, W - 24, MINI_A - 16, TEMA_RAIO_G, TEMA_SUPERFICIE);
  const int cy = y + MINI_A / 2, q = 64, qx = a.x + 28;
  d.fillRoundRect(qx, cy - q / 2, q, q, TEMA_RAIO_P, TEMA_SUPERFICIE_ALTA);
  ic_radio(d, qx, cy - q / 2, q, TEMA_DESTAQUE, TEMA_SUPERFICIE_ALTA);
  const int tx = qx + q + 18, tl = W - (tx - a.x) - 170;
  char st[96];
  texto_status(e, st, sizeof(st));
  tab5_escrever(d, e.nome[0] ? e.nome : tr("Rádio"), tx, cy - 16, 28, true, TEMA_TEXTO, TEMA_SUPERFICIE, middle_left, tl);
  tab5_escrever(d, (e.fase == WEBRADIO_TOCANDO && e.titulo[0]) ? e.titulo : st, tx, cy + 18, 22, false, TEMA_DESTAQUE, TEMA_SUPERFICIE, middle_left, tl);
  const int bp = a.x + W - 130, bn = a.x + W - 56;
  if (mostra_pausa(e)) { ic_pausa(d, bp, cy, 40, TEMA_TEXTO); } else { ic_tocar(d, bp + 3, cy, 44, TEMA_TEXTO); }
  ic_pular(d, bn, cy, 15, true, TEMA_TEXTO);
}

// ---- abas -------------------------------------------------------------------------------
static const char* nome_aba(int i)
{
  static const char* const NOMES[3] = { N_("Favoritas"), N_("Buscar"), N_("Tocando") };
  return tr(NOMES[i]);
}

static void desenhar_abas(lgfx::LovyanGFX& d, const area_t& a)
{
  for (int i = 0; i < 3; ++i) {
    int x, w;
    aba_geo(a, i, &x, &w);
    const bool sel = (int)s_aba == i;
    if (sel) { d.fillRoundRect(a.x + x, a.y + ABAS_Y, w, ABAS_A, ABAS_A / 2, TEMA_DESTAQUE); }
    else     { d.drawRoundRect(a.x + x, a.y + ABAS_Y, w, ABAS_A, ABAS_A / 2, TEMA_LINHA); }
    tab5_escrever(d, nome_aba(i), a.x + x + w / 2, a.y + ABAS_Y + ABAS_A / 2, 26, true,
                  sel ? (uint16_t)TEMA_SOBRE_DESTAQUE : (uint16_t)TEMA_TEXTO,
                  sel ? (uint16_t)TEMA_DESTAQUE : (uint16_t)TEMA_FUNDO, middle_center, w - 16);
  }
}

// ---- aba FAVORITAS -------------------------------------------------------------------------
static void desenhar_favoritas(lgfx::LovyanGFX& d, const area_t& a, bool refazer, bool mini, const mudou_t& m)
{
  const int mini_a = mini ? MINI_A : 0;
  const area_t janela = { a.x, a.y + CONT_Y, a.largura, a.altura - CONT_Y - mini_a };
  if (s_v_fav == 0 || s_n_fav == 0) {
    if (refazer) {
      const int cx = a.x + a.largura / 2, cy = janela.y + janela.altura / 3;
      if (s_v_fav == 0) {   // ainda lendo do cartao
        tab5_escrever(d, tr("Carregando..."), cx, cy, 28, false, TEMA_TEXTO_2, TEMA_FUNDO, middle_center);
      } else {
        tab5_escrever(d, tr("Nenhuma favorita ainda."), cx, cy, 30, true, TEMA_TEXTO, TEMA_FUNDO, middle_center, a.largura - 2 * M);
        tab5_escrever(d, tr("Busque uma rádio e toque na estrela."), cx, cy + 50, 24, false, TEMA_TEXTO_2, TEMA_FUNDO, middle_center, a.largura - 2 * M);
      }
    }
    lista_esconder(&s_l_fav);
  } else {
    lista_desenhar(&s_l_fav, d, janela, TEMA_FUNDO, refazer);
  }
  if (mini && (refazer || m.est)) { desenhar_mini(d, a, s_est); }
}

// ---- aba BUSCAR ----------------------------------------------------------------------------
// Mede os botoes rapidos na largura de agora e guarda onde cada um fica (o
// toque confere com estes numeros) e onde a lista de resultados comeca.
static void medir_chips(lgfx::LovyanGFX& d, const area_t& a)
{
  d.setFont(tab5_fonte_suave(true, 24));
  d.setTextSize(1);
  int x = M, y = CONT_Y + CAMPO_A + 16;
  for (int i = 0; i < N_CHIPS; ++i) {
    const int w = d.textWidth(tr(CHIPS[i].rotulo)) + 40;
    if (x + w > a.largura - M && x > M) { x = M; y += CHIP_A + CHIP_FOLGA; }   // nao coube: proxima linha
    s_chip_x[i] = x;
    s_chip_y[i] = y;
    s_chip_w[i] = w;
    x += w + CHIP_FOLGA;
  }
  s_busca_lista_y = y + CHIP_A + 12;
}

static void desenhar_campo_e_chips(lgfx::LovyanGFX& d, const area_t& a)
{
  // O campo: toque abre o teclado.
  const int cy = a.y + CONT_Y + CAMPO_A / 2;
  d.fillRoundRect(a.x + M, a.y + CONT_Y, a.largura - 2 * M, CAMPO_A, TEMA_RAIO_M, TEMA_SUPERFICIE);
  ic_lupa(d, a.x + M + 36, cy, 30, TEMA_TEXTO_2);
  if (s_busca_txt[0]) { tab5_escrever(d, s_busca_txt, a.x + M + 72, cy, 30, false, TEMA_TEXTO, TEMA_SUPERFICIE, middle_left, a.largura - 2 * M - 96); }
  else                { tab5_escrever(d, tr("Nome da rádio"), a.x + M + 72, cy, 30, false, TEMA_TEXTO_3, TEMA_SUPERFICIE, middle_left, a.largura - 2 * M - 96); }
  // Os botoes rapidos.
  for (int i = 0; i < N_CHIPS; ++i) {
    const bool sel = (i == s_chip_sel);
    const uint16_t fundo = sel ? (uint16_t)TEMA_DESTAQUE : (uint16_t)TEMA_SUPERFICIE_ALTA;
    d.fillRoundRect(a.x + s_chip_x[i], a.y + s_chip_y[i], s_chip_w[i], CHIP_A, CHIP_A / 2, fundo);
    tab5_escrever(d, tr(CHIPS[i].rotulo), a.x + s_chip_x[i] + s_chip_w[i] / 2, a.y + s_chip_y[i] + CHIP_A / 2, 24, true,
                  sel ? (uint16_t)TEMA_SOBRE_DESTAQUE : (uint16_t)TEMA_TEXTO, fundo, middle_center);
  }
}

static void desenhar_buscar(lgfx::LovyanGFX& d, const area_t& a, bool refazer, bool mini, const mudou_t& m)
{
  const int mini_a = mini ? MINI_A : 0;
  medir_chips(d, a);
  if (refazer) { desenhar_campo_e_chips(d, a); }
  const int ly = s_busca_lista_y;
  const area_t janela = { a.x, a.y + ly, a.largura, a.altura - ly - RODAPE_A - mini_a };
  if (s_cat_fase == WEBRADIO_CAT_PRONTO && s_n_res > 0) {
    lista_desenhar(&s_l_res, d, janela, TEMA_FUNDO, refazer);
  } else {
    if (refazer) {   // sem lista: o estado da busca, no meio da janela
      const int cx = a.x + a.largura / 2, cy = janela.y + janela.altura / 3;
      switch (s_cat_fase) {
        case WEBRADIO_CAT_BUSCANDO: tab5_escrever(d, tr("Buscando..."), cx, cy, 28, false, TEMA_TEXTO_2, TEMA_FUNDO, middle_center); break;
        case WEBRADIO_CAT_ERRO:     tab5_escrever(d, tr(s_cat_erro), cx, cy, 28, false, TEMA_PERIGO, TEMA_FUNDO, middle_center, a.largura - 2 * M); break;
        case WEBRADIO_CAT_PRONTO:   tab5_escrever(d, tr("Nada encontrado."), cx, cy, 28, false, TEMA_TEXTO_2, TEMA_FUNDO, middle_center); break;
        default:                    tab5_escrever(d, tr("Escolha um estilo ou digite o nome da rádio."), cx, cy, 24, false, TEMA_TEXTO_3, TEMA_FUNDO, middle_center, a.largura - 2 * M); break;
      }
    }
    lista_esconder(&s_l_res);
  }
  if (refazer) {
    tab5_escrever(d, tr("Buscas e cliques vão ao Radio Browser (radio-browser.info)."), a.x + M,
                  a.y + a.altura - mini_a - RODAPE_A / 2, 20, false, TEMA_TEXTO_3, TEMA_FUNDO, middle_left, a.largura - 2 * M);
  }
  if (mini && (refazer || m.est)) { desenhar_mini(d, a, s_est); }
}

// O teclado aberto: a pagina do campo de busca (como a "Nova playlist" da Musica).
static void desenhar_digitando(lgfx::LovyanGFX& d, const area_t& a, bool tudo)
{
  tecvirt_posicionar(&s_kb, a);
  if (tudo) {
    tab5_escrever(d, tr("Buscar rádio"), a.x + M, a.y + 60, TEMA_LETRA_TITULO, true, TEMA_TEXTO, TEMA_FUNDO, middle_left);
    tab5_escrever(d, tr("ENVIAR busca; X cancela."), a.x + M, a.y + 230, 24, false, TEMA_TEXTO_2, TEMA_FUNDO, middle_left);
  }
  char campo[64];
  snprintf(campo, sizeof(campo), "%s_", s_busca_txt);
  d.fillRoundRect(a.x + M, a.y + 110, a.largura - 2 * M, 80, TEMA_RAIO_M, TEMA_SUPERFICIE);
  tab5_escrever(d, campo, a.x + M + 20, a.y + 150, 34, false, TEMA_TEXTO, TEMA_SUPERFICIE, middle_left, a.largura - 2 * M - 40);
  tecvirt_pintar(&s_kb, d, tudo);
}

// ---- aba TOCANDO ---------------------------------------------------------------------------
// Uma linha de texto centrada na coluna do conteudo, escrita sobre a faixa dela.
static void linha_centrada(lgfx::LovyanGFX& d, const area_t& a, const geo_tc_t& g, const char* t, int cy, int px, bool negrito, uint16_t cor)
{
  const int h = px + 16;
  d.fillRect(a.x + g.ix, a.y + cy - h / 2, g.iw, h, TEMA_FUNDO);
  tab5_escrever(d, t, a.x + g.ix + g.iw / 2, a.y + cy, px, negrito, cor, TEMA_FUNDO, middle_center, g.iw - 2 * M);
}

static void desenhar_icone_grande(lgfx::LovyanGFX& d, const area_t& a, int x, int y, int l, uint16_t cor)
{
  d.fillRoundRect(a.x + x, a.y + y, l, l, TEMA_RAIO_G, TEMA_SUPERFICIE);
  ic_radio(d, a.x + x, a.y + y, l, cor, TEMA_SUPERFICIE);
}

// A barra fina do anel (quanto som esta guardado) e o texto dela.
static void desenhar_anel(lgfx::LovyanGFX& d, const area_t& a, const geo_tc_t& g, const tab5_webradio_estado_t& e)
{
  int bw = g.iw - 4 * M;
  if (bw > 480) { bw = 480; }
  const int bx = a.x + g.ix + (g.iw - bw) / 2, by = a.y + g.anel_y - 4;
  d.fillRoundRect(bx, by, bw, 8, 4, TEMA_SUPERFICIE_ALTA);
  const int f = bw * (e.anel_pct > 100 ? 100 : e.anel_pct) / 100;
  if (f > 0) { d.fillRoundRect(bx, by, f, 8, f < 8 ? f / 2 : 4, TEMA_TEXTO_2); }
  char t[40];
  snprintf(t, sizeof(t), tr("%u s guardados"), (unsigned)(e.anel_ms / 1000));
  linha_centrada(d, a, g, t, g.anel_y + 34, 22, false, TEMA_TEXTO_2);
}

// Estrela, anterior, tocar/pausar, proxima e parar, na mesma fileira.
static void desenhar_controles(lgfx::LovyanGFX& d, const area_t& a, const geo_tc_t& g, const tab5_webradio_estado_t& e)
{
  const int cx = a.x + g.ix + g.iw / 2, cy = a.y + g.ctrl_y;
  const bool pula = radio_ligada(e);   // anterior/proxima so andam com o radio ligado
  const uint16_t cp = pula ? (uint16_t)TEMA_TEXTO : (uint16_t)TEMA_TEXTO_3;
  d.fillCircle(cx - 280, cy, 40, TEMA_SUPERFICIE);
  ic_estrela(d, cx - 280, cy, 22, s_atual_fav ? (uint16_t)TEMA_APP_AMARELO : (uint16_t)TEMA_TEXTO_2, s_atual_fav);
  d.fillCircle(cx - 140, cy, 40, TEMA_SUPERFICIE);
  ic_pular(d, cx - 140, cy, 20, false, cp);
  d.fillCircle(cx, cy, 58, TEMA_DESTAQUE);
  if (mostra_pausa(e)) { ic_pausa(d, cx, cy, 44, TEMA_SOBRE_DESTAQUE); } else { ic_tocar(d, cx + 4, cy, 50, TEMA_SOBRE_DESTAQUE); }
  d.fillCircle(cx + 140, cy, 40, TEMA_SUPERFICIE);
  ic_pular(d, cx + 140, cy, 20, true, cp);
  d.fillCircle(cx + 280, cy, 40, TEMA_SUPERFICIE);
  d.fillRoundRect(cx + 280 - 14, cy - 14, 28, 28, 5, TEMA_TEXTO);
}

static void desenhar_nada_tocando(lgfx::LovyanGFX& d, const area_t& a)
{
  const int cx = a.x + a.largura / 2, cy_icone = a.y + CONT_Y + (a.altura - CONT_Y) / 3;
  const int l = 200;
  desenhar_icone_grande(d, a, a.largura / 2 - l / 2, cy_icone - a.y - l / 2, l, TEMA_TEXTO_3);
  tab5_escrever(d, tr("Nada tocando"), cx, cy_icone + l / 2 + 48, 36, true, TEMA_TEXTO_2, TEMA_FUNDO, middle_center);
  if (s_tem_ultima) {
    int bx, by, bl, bh;
    botao_ultima(a, &bx, &by, &bl, &bh);
    tab5_botao(d, a.x + bx, a.y + by, bl, bh, tr("Tocar a última"), TEMA_DESTAQUE, TEMA_SOBRE_DESTAQUE, 3);
    tab5_escrever(d, s_ultima.nome, cx, a.y + by + bh + 28, 22, false, TEMA_TEXTO_2, TEMA_FUNDO, middle_center, a.largura - 2 * M);
  }
}

static void desenhar_tocando(lgfx::LovyanGFX& d, const area_t& a, bool refazer, bool mudou)
{
  const tab5_webradio_estado_t& e = s_est;
  if (!tem_estacao(e)) {
    if (refazer) { desenhar_nada_tocando(d, a); }
    return;
  }
  const geo_tc_t g = geo_tc(a);
  const int anel_s = (int)(e.anel_ms / 1000);
  const bool m1 = pintura_mudou_i(&s_p, &s_ult_anel_pct, e.anel_pct);
  const bool m2 = pintura_mudou_i(&s_p, &s_ult_anel_s, anel_s);
  if (refazer) { desenhar_icone_grande(d, a, g.icone_x, g.icone_y, g.icone_l, radio_ligada(e) ? (uint16_t)TEMA_DESTAQUE : (uint16_t)TEMA_TEXTO_3); }
  if (refazer || mudou) {
    char t[96];
    linha_centrada(d, a, g, e.nome[0] ? e.nome : tr("Rádio"), g.nome_y, 40, true, TEMA_TEXTO);
    linha_centrada(d, a, g, e.titulo[0] ? e.titulo : "-", g.titulo_y, 28, false, TEMA_TEXTO_2);
    texto_tecnico(e, t, sizeof(t));
    linha_centrada(d, a, g, t, g.tec_y, 24, false, TEMA_TEXTO_3);
    texto_status(e, t, sizeof(t));
    linha_centrada(d, a, g, t, g.status_y, 28, true, cor_status(e));
    desenhar_controles(d, a, g, e);
  }
  if (refazer || mudou || m1 || m2) { desenhar_anel(d, a, g, e); }
}

// ---- desenhar --------------------------------------------------------------------------------
// O "formato" da pagina de agora: se mudou desde a ultima passada (lista que
// virou "vazia", busca que terminou, miniplayer que apareceu...) o conteudo se
// refaz por inteiro, em vez de remendar o que ficou por tras.
static uint32_t assinatura_pagina(bool mini)
{
  uint32_t classe = 0;
  switch (s_aba) {
    case ABA_FAVORITAS: classe = s_v_fav == 0 ? 1 : (s_n_fav == 0 ? 2 : 3); break;
    case ABA_BUSCAR:    classe = (uint32_t)s_cat_fase * 2 + (s_n_res > 0 ? 1 : 0); break;
    case ABA_TOCANDO:   classe = (tem_estacao(s_est) ? 1u : 0u) | (s_tem_ultima ? 2u : 0u) | (radio_ligada(s_est) ? 4u : 0u); break;
  }
  return classe | ((uint32_t)s_aba << 8) | ((mini ? 1u : 0u) << 12);
}

static void trocar_aba(aba_t nova)
{
  s_aba_auto = false;
  if (nova == s_aba) { return; }
  s_aba = nova;
  lista_esconder(&s_l_fav);
  lista_esconder(&s_l_res);
  pintura_pedir(&s_p);
  sistema_pedir_redesenho_completo();
}

static void desenhar_pagina(lgfx::LovyanGFX& d, const area_t& a)
{
  const mudou_t m = atualizar_dados();

  // A aba escolhida sozinha: as favoritas acabaram de carregar e nao ha nenhuma,
  // entao a busca e o lugar certo. (Escolha do usuario nao e mexida.)
  if (s_aba_auto && s_v_fav != 0) {
    s_aba_auto = false;
    if (s_aba == ABA_FAVORITAS && s_n_fav == 0) { trocar_aba(ABA_BUSCAR); return; }
  }

  pintura_iniciar(&s_p);
  const bool tudo = pintura_completa(&s_p);
  if (s_digitando) { desenhar_digitando(d, a, tudo); return; }

  const bool mini = s_aba != ABA_TOCANDO && radio_ligada(s_est);
  s_mini_on = mini;
  if (tudo) { desenhar_abas(d, a); }

  const uint32_t sig = assinatura_pagina(mini);
  const bool refazer = tudo || sig != s_pag_sig;
  s_pag_sig = sig;
  if (refazer && !tudo) { tab5_tela_limpar(a.x, a.y + CONT_Y, a.largura, a.altura - CONT_Y, TEMA_FUNDO); }

  switch (s_aba) {
    case ABA_FAVORITAS: desenhar_favoritas(d, a, refazer, mini, m); break;
    case ABA_BUSCAR:    desenhar_buscar(d, a, refazer, mini, m); break;
    case ABA_TOCANDO:   desenhar_tocando(d, a, refazer, m.est || m.fav); break;
  }
}

static void desenhar(lgfx::LovyanGFX& d, const area_t& a)
{
  const auto estilo = d.getTextStyle();
  desenhar_pagina(d, a);
  d.setTextStyle(estilo);
  tab5_fonte_corpo(d);
}

// ---- toque ------------------------------------------------------------------------------------
static void fechar_teclado(void)
{
  s_digitando = false;
  tecvirt_fechar(&s_kb);
  pintura_pedir(&s_p);
  sistema_pedir_redesenho_completo();
}

// Comeca uma busca e ja mostra "Buscando..." (o servico so avisa no fim).
static void iniciar_busca(tab5_webradio_busca_t tipo, const char* termo, int chip)
{
  if (!tab5_webradio_buscar(tipo, termo)) {
    sistema_recado(tr("Não deu para buscar agora"));
    return;
  }
  s_chip_sel = chip;
  s_cat_fase = WEBRADIO_CAT_BUSCANDO;
  s_cat_erro[0] = '\0';
  s_n_res = 0;
  lista_itens_mudaram(&s_l_res, 0);
  lista_ao_inicio(&s_l_res);
  sistema_pedir_redesenho();
}

static void tecla_busca(int ac)
{
  if (ac == TECVIRT_ENVIAR) {
    if (s_busca_txt[0]) { iniciar_busca(WEBRADIO_BUSCA_NOME, s_busca_txt, -1); }
    fechar_teclado();
    return;
  }
  if (ac == TECVIRT_FECHAR) { fechar_teclado(); return; }
  tecvirt_editar(s_busca_txt, sizeof(s_busca_txt), ac);
  sistema_pedir_redesenho();
}

static void tocar_estacao(const estacao_t* e)
{
  if (tab5_webradio_tocar(e, APP_NOME)) { trocar_aba(ABA_TOCANDO); sistema_pedir_redesenho(); }
  else                                  { sistema_recado(tr("Não deu para tocar esta rádio")); }
}

static void alternar_favorita(const estacao_t* e, bool ja_e)
{
  if (!tab5_webradio_favoritar(e, !ja_e) && !ja_e) {
    sistema_recado(s_n_fav >= FAV_MAX ? tr("Favoritas cheias") : tr("Favoritas ainda carregando"));
  }
  sistema_pedir_redesenho();
}

// O miniplayer: proxima, tocar/pausar, ou o nome (abre TOCANDO).
static bool tocar_mini(int x, int y, const area_t& a)
{
  if (!s_mini_on || y < a.altura - MINI_A) { return false; }
  if      (x > a.largura - 95)  { tab5_webradio_pular(1); }
  else if (x > a.largura - 175) { tab5_webradio_tocar_pausar(); }
  else                          { trocar_aba(ABA_TOCANDO); }
  sistema_pedir_redesenho();
  return true;
}

static void tocar_favoritas(int x, int y, const area_t& a)
{
  if (tocar_mini(x, y, a)) { return; }
  int dy = 0;
  const int i = lista_item_tocado(&s_l_fav, x, y, &dy);
  if (i >= 0 && i < s_n_fav) { tocar_estacao(&s_fav[i]); }
}

static void tocar_buscar(int x, int y, const area_t& a)
{
  if (tocar_mini(x, y, a)) { return; }
  int dy = 0;
  const int i = lista_item_tocado(&s_l_res, x, y, &dy);
  if (i == LISTA_ARRASTE) { return; }
  if (i >= 0 && i < s_n_res) {
    if (x > a.largura - M - 90) { alternar_favorita(&s_res[i], s_res_fav[i]); }   // a estrela
    else                        { tocar_estacao(&s_res[i]); }
    return;
  }
  if (tab5_dentro(x, y, M, CONT_Y, a.largura - 2 * M, CAMPO_A)) {
    s_digitando = true;
    lista_esconder(&s_l_res);
    tecvirt_abrir(&s_kb, TECVIRT_BUSCA);
    pintura_pedir(&s_p);
    sistema_pedir_redesenho_completo();
    return;
  }
  for (int k = 0; k < N_CHIPS; ++k) {
    if (tab5_dentro(x, y, s_chip_x[k], s_chip_y[k], s_chip_w[k], CHIP_A)) {
      iniciar_busca(CHIPS[k].tipo, CHIPS[k].termo, k);
      return;
    }
  }
}

static void tocar_tocando(int x, int y, const area_t& a)
{
  const tab5_webradio_estado_t& e = s_est;
  if (!tem_estacao(e)) {   // "Nada tocando": so o botao da ultima
    int bx, by, bl, bh;
    botao_ultima(a, &bx, &by, &bl, &bh);
    if (s_tem_ultima && tab5_dentro(x, y, bx, by, bl, bh)) { tocar_estacao(&s_ultima); }
    return;
  }
  const geo_tc_t g = geo_tc(a);
  if (abs(y - g.ctrl_y) > 66) { return; }
  const int dx = x - (g.ix + g.iw / 2);
  if (abs(dx) <= 70) {   // tocar/pausar; parada ou com erro, toca de novo a mesma
    if (e.fase == WEBRADIO_ERRO || e.fase == WEBRADIO_PARADA) { if (s_tem_atual) { tocar_estacao(&s_atual); } }
    else                                                      { tab5_webradio_tocar_pausar(); }
  }
  else if (abs(dx + 280) <= 50) { if (s_tem_atual) { alternar_favorita(&s_atual, s_atual_fav); } }
  else if (abs(dx + 140) <= 50) { if (radio_ligada(e)) { tab5_webradio_pular(-1); } }
  else if (abs(dx - 140) <= 50) { if (radio_ligada(e)) { tab5_webradio_pular(1); } }
  else if (abs(dx - 280) <= 50) { tab5_webradio_parar(); }
  sistema_pedir_redesenho();
}

static void ao_tocar(int x, int y)
{
  const area_t a = sistema_area();
  if (s_digitando) {
    if (tecvirt_contem(&s_kb, a.x + x, a.y + y)) {
      const int ac = tecvirt_clique(&s_kb, a.x + x, a.y + y);
      if (ac) { tecla_busca(ac); }
    }
    return;
  }
  // As abas.
  if (y >= ABAS_Y && y < ABAS_Y + ABAS_A) {
    for (int i = 0; i < 3; ++i) {
      int ax, aw;
      aba_geo(a, i, &ax, &aw);
      if (x >= ax && x < ax + aw) { trocar_aba((aba_t)i); }
    }
    return;
  }
  switch (s_aba) {
    case ABA_FAVORITAS: tocar_favoritas(x, y, a); break;
    case ABA_BUSCAR:    tocar_buscar(x, y, a); break;
    case ABA_TOCANDO:   tocar_tocando(x, y, a); break;
  }
}

static void ao_tocar_nivel(int x, int y, bool pressionado)
{
  if (s_digitando) {
    if (!tecvirt_aberto(&s_kb)) { return; }
    int acoes[8];
    const int n = tecvirt_nivel(&s_kb, acoes, 8);
    for (int i = 0; i < n && s_digitando; ++i) { tecla_busca(acoes[i]); }
    return;
  }
  lista_t* l = s_aba == ABA_FAVORITAS ? &s_l_fav : (s_aba == ABA_BUSCAR ? &s_l_res : nullptr);
  if (l && lista_arrastar(l, x, y, pressionado)) { sistema_pedir_redesenho(); }
}

// O teclado fisico (ExtPort1): escreve no campo enquanto a pagina do campo esta aberta.
static void ao_teclar(const char* txt, uint8_t codigo, uint8_t)
{
  if (!s_digitando) { return; }
  if (codigo == TAB5_TECLA_ENTER)       { tecla_busca(TECVIRT_ENVIAR); }
  else if (codigo == TAB5_TECLA_ESC)    { tecla_busca(TECVIRT_FECHAR); }
  else if (codigo == TAB5_TECLA_APAGAR) { tecla_busca(TECVIRT_APAGAR); }
  else if (!codigo && txt && txt[0] && strlen(s_busca_txt) + strlen(txt) < sizeof(s_busca_txt)) {
    strcat(s_busca_txt, txt);
    sistema_pedir_redesenho();
  }
}

// ---- ciclo de vida -----------------------------------------------------------------------------
static bool ao_abrir(void)
{
  // As favoritas (ate 100) e os resultados (ate 30) moram na PSRAM, num bloco so.
  s_fav = (estacao_t*)heap_caps_malloc(sizeof(estacao_t) * (FAV_MAX + RES_MAX), MALLOC_CAP_SPIRAM);
  if (!s_fav) { return false; }
  s_res = s_fav + FAV_MAX;
  s_n_fav = s_n_res = 0;
  memset(s_res_fav, 0, sizeof(s_res_fav));
  s_fonte_fav = { s_fav, &s_n_fav, nullptr };
  s_fonte_res = { s_res, &s_n_res, s_res_fav };
  lista_definir(&s_l_fav, ROLAGEM_INICIO, 0, item_altura, item_desenhar, &s_fonte_fav);
  lista_definir(&s_l_res, ROLAGEM_INICIO, 0, item_altura, item_desenhar, &s_fonte_res);

  // Versoes que nunca valem: a primeira passada copia tudo.
  s_v_est = s_v_cat = s_v_fav = 0xFFFFFFFFu;
  s_pag_sig = 0xFFFFFFFFu;
  s_tocando_chave[0] = '\0';
  s_cat_fase = WEBRADIO_CAT_VAZIO;
  s_cat_erro[0] = '\0';
  s_tem_atual = s_atual_fav = s_tem_ultima = false;
  s_digitando = false;
  s_mini_on = false;
  s_chip_sel = -1;
  memset(s_chip_w, 0, sizeof(s_chip_w));
  s_ult_anel_pct = s_ult_anel_s = -1;

  // A aba: tocando, vai para Tocando; senao Favoritas, e se elas carregarem
  // vazias a passada de desenho troca para Buscar (s_aba_auto).
  tab5_webradio_estado(&s_est);
  s_aba_auto = !radio_ligada(s_est);
  s_aba = radio_ligada(s_est) ? ABA_TOCANDO : ABA_FAVORITAS;
  return true;
}

static void ao_fechar(void)
{
  if (s_digitando) { s_digitando = false; tecvirt_fechar(&s_kb); }
  heap_caps_free(s_fav);
  s_fav = s_res = nullptr;
  s_n_fav = s_n_res = 0;
}

// A tela girou: a geometria muda, entao as listas se medem de novo (a passada
// completa que o sistema pede em seguida repinta tudo).
static void ao_girar(void)
{
  lista_itens_mudaram(&s_l_fav, s_n_fav);
  lista_itens_mudaram(&s_l_res, s_n_res);
}

// Tocando, a tela acompanha o anel e o titulo (meio em meio segundo); procurando
// ou esperando as favoritas, de pouco em pouco; parada, so de segundo em segundo
// (para notar um radio ligado pelo console ou pelo Berry). Digitando, nada.
static uint32_t periodo_agora(void)
{
  if (s_digitando) { return 0; }
  if (s_cat_fase == WEBRADIO_CAT_BUSCANDO || s_v_fav == 0) { return 200; }
  return radio_ligada(s_est) ? 500 : 1000;
}

// O icone da tela inicial: a radio antiga num quadrado escuro, no tom do app.
static void icone_radio(lgfx::LovyanGFX& d, int x, int y, int lado)
{
  const uint16_t fundo = d.color565(70, 28, 46);
  d.fillRoundRect(x, y, lado, lado, lado / 6, fundo);
  ic_radio(d, x, y, lado, TEMA_APP_ROSA, fundo);
}

extern const app_t APP_WEBRADIO = {
  .nome  = APP_NOME,
  .cor   = TEMA_APP_ROSA,
  .perfil = { .alto_falante = true },
  // As favoritas moram no cartao, mas quem le e grava e o servico (pelas portas
  // do tab5_sd): o app nao precisa dele nem montado.
  .usa_sd = false,
  .exige_sd = false,
  .ao_abrir  = ao_abrir,
  .ao_fechar = ao_fechar,
  .desenhar  = desenhar,
  .ao_tocar  = ao_tocar,
  .ao_tocar_nivel = ao_tocar_nivel,
  .ao_teclar = ao_teclar,
  .periodo_agora = periodo_agora,
  .icone = icone_radio,
  .ao_girar = ao_girar,
  .no_pc = tab5_webradio_web_ligar,   // a pagina no navegador (portal e comando "web")
  .fundo_tema = true,   // o sistema limpa a area com o fundo do tema
};
