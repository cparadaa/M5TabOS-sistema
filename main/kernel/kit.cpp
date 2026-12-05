// KIT - implementacao. Ver kit.hpp para o que e e como usar.

#include "kit.hpp"
#include "tab5_ui.hpp"
#include "tab5_tela.hpp"   // tab5_tela_limpar (trilho)
#include "conversa.hpp"   // conversa_quebrar_linhas (o quebrador de texto do kit_nota)
#include <string.h>

// ---------------------------------------------------------------------------
// MEDIDAS (as mesmas da lista principal dos Ajustes)
// ---------------------------------------------------------------------------
static const int RECUO     = TEMA_ESPACO_3;   // cartao recuado da borda da area
static const int PAD       = 20;              // texto recuado da borda do cartao
static const int RAIO      = TEMA_RAIO_G;     // cantos do cartao
static const int GRUPO_A   = 56;              // rotulo do grupo, colado embaixo
static const int LINHA_1   = 76;              // linha de um texto so
static const int LINHA_2   = 92;              // linha com texto e subtexto
static const int SUB_PX    = 24;              // letra do subtexto
static const int PASSO_D   = 56;              // diametro dos botoes - e +
static const int PASSO_V   = 140;             // largura do valor entre - e +
static const int CHAVE_L   = 72, CHAVE_A = 40;
static const int ESPACO_DEPOIS = TEMA_ESPACO_4;   // fim do cartao ate o que vem depois

// ---------------------------------------------------------------------------
// ALVOS DE TOQUE
// ---------------------------------------------------------------------------
typedef struct { int id, sinal, x, y, l, a; } alvo_t;
static const int MAX_ALVOS = 32;
static alvo_t s_alvos[MAX_ALVOS];
static int    s_n_alvos = 0;

// O cartao aberto: onde comecou (-1 = nenhum) e se a proxima linha e a primeira
// (a primeira nao leva divisoria em cima).
static int  s_cartao_y0 = -1;
static bool s_primeira  = true;

// O ponto mais baixo desenhado neste desenho, em coordenada de tela.
static int s_altura_usada = 0;

static void usar_altura(int y) { if (y > s_altura_usada) { s_altura_usada = y; } }

void kit_altura_zerar(void) { s_altura_usada = 0; }
int  kit_altura_usada(void) { return s_altura_usada; }

void kit_comecar(void)
{
  kit_altura_zerar();
  s_n_alvos = 0;
  s_cartao_y0 = -1;
  s_primeira = true;
}

static void guardar_alvo(int id, int sinal, int x, int y, int l, int a)
{
  if (id < 0 || s_n_alvos >= MAX_ALVOS) { return; }   // id negativo = sem toque (desativado)
  s_alvos[s_n_alvos++] = { id, sinal, x, y, l, a };
}

int kit_tocado(int tx, int ty, int* sinal)
{
  for (int i = 0; i < s_n_alvos; ++i) {
    const alvo_t& t = s_alvos[i];
    if (tab5_dentro(tx, ty, t.x, t.y, t.l, t.a)) {
      if (sinal) { *sinal = t.sinal; }
      return t.id;
    }
  }
  if (sinal) { *sinal = 0; }
  return -1;
}

// ---------------------------------------------------------------------------
// GEOMETRIA DO CARTAO (em tela) e da linha
// ---------------------------------------------------------------------------
static int cartao_x(const area_t& a) { return a.x + RECUO; }
static int cartao_l(const area_t& a) { return a.largura - 2 * RECUO; }
static int texto_x(const area_t& a)  { return cartao_x(a) + PAD; }
static int texto_dir(const area_t& a) { return cartao_x(a) + cartao_l(a) - PAD; }

// O fundo de uma linha dentro do cartao: retangulo TEMA_SUPERFICIE e, se nao e
// a primeira, a divisoria em cima (alinhada ao texto, como na lista principal).
// Linha desenhada sem kit_cartao_abrir abre o cartao sozinha.
static void linha_fundo(lgfx::LovyanGFX& d, const area_t& a, int y, int h)
{
  if (s_cartao_y0 < 0) { kit_cartao_abrir(y); }
  d.fillRect(cartao_x(a), a.y + y, cartao_l(a), h, TEMA_SUPERFICIE);
  if (!s_primeira) { d.drawFastHLine(texto_x(a), a.y + y, texto_dir(a) - texto_x(a), TEMA_LINHA); }
  s_primeira = false;
  usar_altura(a.y + y + h);
}

// Titulo (e subtexto, se houver) a esquerda da linha, cortados em 'max_l'.
static void linha_textos(lgfx::LovyanGFX& d, const area_t& a, int y, int h, const char* titulo,
                         const char* sub, uint16_t cor_titulo, uint16_t cor_sub, int max_l)
{
  const int x = texto_x(a);
  if (sub && sub[0]) {
    tab5_escrever(d, titulo, x, a.y + y + 14, TEMA_LETRA_CORPO, false, cor_titulo, TEMA_SUPERFICIE, top_left, max_l);
    tab5_escrever(d, sub, x, a.y + y + 54, SUB_PX, false, cor_sub, TEMA_SUPERFICIE, top_left, max_l);
  } else {
    tab5_escrever(d, titulo, x, a.y + y + h / 2, TEMA_LETRA_CORPO, false, cor_titulo, TEMA_SUPERFICIE, middle_left, max_l);
  }
}

// Paragrafo quebrado na largura - o mesmo quebrador dos baloes de conversa.
// Devolve o y (em tela) logo abaixo da ultima linha.
int kit_paragrafo(lgfx::LovyanGFX& d, int x, int y, int largura, const char* s)
{
  d.setFont(tab5_fonte_suave(false, 24));
  d.setTextSize(1);
  char linhas[6][CONVERSA_LINHA_BYTES];
  const int n = conversa_quebrar_linhas(d, s, largura, linhas, 6);
  d.setTextDatum(top_left);
  d.setTextColor(TEMA_TEXTO_2, TEMA_FUNDO);
  for (int k = 0; k < n; ++k) { d.drawString(linhas[k], x, y + k * 32); }
  tab5_fonte_corpo(d);
  usar_altura(y + n * 32);   // conta na altura da pagina
  return y + n * 32;
}

// Chevron ">" desenhado (a fonte teria outro peso a cada tamanho).
void kit_chevron(lgfx::LovyanGFX& d, int cx, int cy, uint16_t cor)
{
  for (int k = 0; k < 3; ++k) {
    d.drawLine(cx - 6 + k, cy - 12, cx + 6 + k, cy, cor);
    d.drawLine(cx + 6 + k, cy, cx - 6 + k, cy + 12, cor);
  }
}

void kit_chevron_voltar(lgfx::LovyanGFX& d, int cx, int cy, uint16_t cor)
{
  for (int k = 0; k < 4; ++k) {
    d.drawLine(cx + 8 - k, cy - 16, cx - 8 - k, cy, cor);
    d.drawLine(cx - 8 - k, cy, cx + 8 - k, cy + 16, cor);
  }
}

// Cabecalho: seta (se houver) + titulo, sem caixa. Coordenadas de tela.
void kit_cabecalho(lgfx::LovyanGFX& d, int x, int y, int largura, const char* titulo, bool com_seta, uint16_t fundo)
{
  const int cy = y + KIT_CABECALHO_A / 2;
  int x_titulo = x + TEMA_MARGEM;
  if (com_seta) {
    kit_chevron_voltar(d, x + TEMA_MARGEM + 10, cy, TEMA_DESTAQUE);
    x_titulo = x + TEMA_MARGEM + 44;
  }
  // Titulo cortado com "..." para caber ate a margem direita; devolve a fonte do corpo.
  tab5_escrever(d, titulo, x_titulo, cy, TEMA_LETRA_TITULO, true, TEMA_TEXTO, fundo, middle_left,
                x + largura - x_titulo - TEMA_MARGEM);
  d.setTextDatum(top_left);
  tab5_fonte_corpo(d);
}

// ---------------------------------------------------------------------------
// GRUPO, CARTAO E NOTA
// ---------------------------------------------------------------------------
int kit_grupo(lgfx::LovyanGFX& d, const area_t& a, int y, const char* rotulo)
{
  d.fillRect(a.x, a.y + y, a.largura, GRUPO_A, TEMA_FUNDO);
  tab5_escrever(d, rotulo, cartao_x(a) + TEMA_ESPACO_2, a.y + y + GRUPO_A - TEMA_ESPACO_2,
                TEMA_LETRA_LEGENDA, true, TEMA_TEXTO_2, TEMA_FUNDO, bottom_left);
  usar_altura(a.y + y + GRUPO_A);
  return y + GRUPO_A;
}

void kit_cartao_abrir(int y)
{
  s_cartao_y0 = y;
  s_primeira = true;
}

int kit_cartao_fechar(lgfx::LovyanGFX& d, const area_t& a, int y)
{
  if (s_cartao_y0 < 0) { return y; }   // nada aberto
  const int x0 = cartao_x(a), x1 = x0 + cartao_l(a) - 1;
  const int y0 = a.y + s_cartao_y0, y1 = a.y + y - 1;
  const int r = (y1 - y0 + 1) / 2 < RAIO ? (y1 - y0 + 1) / 2 : RAIO;
  // Os quatro cantos: para cada um, o centro do arco fica r px para dentro.
  for (int dy = 0; dy < r; ++dy) {
    for (int dx = 0; dx < r; ++dx) {
      // (dx, dy) conta a partir do canto; fora do circulo de raio r centrado
      // em (r, r) o pixel volta a ser fundo.
      const int cx = 2 * (r - dx) - 1, cy = 2 * (r - dy) - 1;   // distancia ao centro, x2
      if (cx * cx + cy * cy > 4 * r * r) {
        d.drawPixel(x0 + dx, y0 + dy, TEMA_FUNDO);   // cima, esquerda
        d.drawPixel(x1 - dx, y0 + dy, TEMA_FUNDO);   // cima, direita
        d.drawPixel(x0 + dx, y1 - dy, TEMA_FUNDO);   // baixo, esquerda
        d.drawPixel(x1 - dx, y1 - dy, TEMA_FUNDO);   // baixo, direita
      }
    }
  }
  s_cartao_y0 = -1;
  s_primeira = true;
  return y + ESPACO_DEPOIS;
}

int kit_nota(lgfx::LovyanGFX& d, const area_t& a, int y, const char* texto)
{
  // kit_paragrafo trabalha em coordenada de tela; aqui volta para a da area.
  const int x = cartao_x(a) + TEMA_ESPACO_2;
  const int fim_y = kit_paragrafo(d, x, a.y + y, cartao_l(a) - 2 * TEMA_ESPACO_2, texto);
  return fim_y - a.y + TEMA_ESPACO_4;
}

// ---------------------------------------------------------------------------
// AS LINHAS
// ---------------------------------------------------------------------------

// Informacao: rotulo a esquerda e valor a direita, numa linha so; se os dois
// nao cabem lado a lado, rotulo em cima (pequeno) e valor embaixo.
int kit_info(lgfx::LovyanGFX& d, const area_t& a, int y, const char* rotulo, const char* valor, uint16_t cor)
{
  const int largura = texto_dir(a) - texto_x(a);
  d.setFont(tab5_fonte_suave(false, TEMA_LETRA_CORPO));
  const int lr = (int)d.textWidth(rotulo), lv = (int)d.textWidth(valor);
  tab5_fonte_corpo(d);
  if (lr + 24 + lv <= largura) {
    linha_fundo(d, a, y, LINHA_1);
    tab5_escrever(d, rotulo, texto_x(a), a.y + y + LINHA_1 / 2, TEMA_LETRA_CORPO, false, TEMA_TEXTO_2, TEMA_SUPERFICIE, middle_left);
    tab5_escrever(d, valor, texto_dir(a), a.y + y + LINHA_1 / 2, TEMA_LETRA_CORPO, false, cor, TEMA_SUPERFICIE, middle_right);
    return y + LINHA_1;
  }
  linha_fundo(d, a, y, LINHA_2);
  tab5_escrever(d, rotulo, texto_x(a), a.y + y + 14, SUB_PX, false, TEMA_TEXTO_2, TEMA_SUPERFICIE, top_left, largura);
  tab5_escrever(d, valor, texto_x(a), a.y + y + 46, TEMA_LETRA_CORPO, false, cor, TEMA_SUPERFICIE, top_left, largura);
  return y + LINHA_2;
}

// Um botao redondo do - / +, com o sinal desenhado (a fonte teria outro peso).
static void botao_sinal(lgfx::LovyanGFX& d, int cx, int cy, bool mais)
{
  d.fillCircle(cx, cy, PASSO_D / 2, TEMA_SUPERFICIE_ALTA);
  d.fillRect(cx - 11, cy - 2, 22, 4, TEMA_TEXTO);
  if (mais) { d.fillRect(cx - 2, cy - 11, 4, 22, TEMA_TEXTO); }
}

// Passo: titulo (e subtexto) a esquerda; - valor + a direita. Os dois botoes
// viram alvos com o mesmo id: sinal -1 no -, +1 no +.
int kit_passo(lgfx::LovyanGFX& d, const area_t& a, int y, const char* titulo, const char* sub,
              const char* valor, int id)
{
  const int h = (sub && sub[0]) ? LINHA_2 : LINHA_1;
  linha_fundo(d, a, y, h);
  const int cy = a.y + y + h / 2;
  const int mais_cx = texto_dir(a) - PASSO_D / 2;
  const int valor_cx = mais_cx - PASSO_D / 2 - PASSO_V / 2;
  const int menos_cx = valor_cx - PASSO_V / 2 - PASSO_D / 2;
  linha_textos(d, a, y, h, titulo, sub, TEMA_TEXTO, TEMA_TEXTO_2, menos_cx - PASSO_D / 2 - 16 - texto_x(a));
  botao_sinal(d, menos_cx, cy, false);
  botao_sinal(d, mais_cx, cy, true);
  tab5_escrever(d, valor, valor_cx, cy, TEMA_LETRA_CORPO, true, TEMA_TEXTO, TEMA_SUPERFICIE, middle_center, PASSO_V);
  // Alvo de toque com folga: a altura da linha inteira e meio vao para os lados.
  const int ax = menos_cx - a.x, mx = mais_cx - a.x;
  guardar_alvo(id, -1, ax - PASSO_D / 2 - 8, y, PASSO_D + 16, h);
  guardar_alvo(id, +1, mx - PASSO_D / 2 - 8, y, PASSO_D + 16, h);
  return y + h;
}

// Chave liga/desliga: a linha inteira e o alvo (sinal 0).
int kit_chave(lgfx::LovyanGFX& d, const area_t& a, int y, const char* titulo, const char* sub,
              bool ligado, int id)
{
  const int h = (sub && sub[0]) ? LINHA_2 : LINHA_1;
  linha_fundo(d, a, y, h);
  const int kx = texto_dir(a) - CHAVE_L, ky = a.y + y + (h - CHAVE_A) / 2;
  linha_textos(d, a, y, h, titulo, sub, TEMA_TEXTO, TEMA_TEXTO_2, kx - 16 - texto_x(a));
  d.fillRoundRect(kx, ky, CHAVE_L, CHAVE_A, CHAVE_A / 2, ligado ? TEMA_DESTAQUE : TEMA_SUPERFICIE_ALTA);
  const int r = CHAVE_A / 2 - 4;
  const int bx = ligado ? kx + CHAVE_L - 4 - r : kx + 4 + r;
  d.fillCircle(bx, ky + CHAVE_A / 2, r, ligado ? TEMA_SOBRE_DESTAQUE : TEMA_TEXTO_2);
  guardar_alvo(id, 0, cartao_x(a) - a.x, y, cartao_l(a), h);
  return y + h;
}

// Linha que leva a algum lugar (ou troca o valor em roda): titulo, valor
// embaixo e o chevron a direita. A linha inteira e o alvo.
int kit_ir(lgfx::LovyanGFX& d, const area_t& a, int y, const char* titulo, const char* valor,
           uint16_t cor_valor, int id)
{
  const int h = (valor && valor[0]) ? LINHA_2 : LINHA_1;
  linha_fundo(d, a, y, h);
  const int chev_cx = texto_dir(a) - 10;
  linha_textos(d, a, y, h, titulo, valor, TEMA_TEXTO, cor_valor, chev_cx - 24 - texto_x(a));
  kit_chevron(d, chev_cx, a.y + y + h / 2, TEMA_TEXTO_3);
  guardar_alvo(id, 0, cartao_x(a) - a.x, y, cartao_l(a), h);
  return y + h;
}

// Acao: o texto na cor da acao (TEMA_DESTAQUE comum, TEMA_PERIGO para apagar,
// TEMA_TEXTO_3 desativada). id < 0 desenha sem alvo (acao esperando).
int kit_acao(lgfx::LovyanGFX& d, const area_t& a, int y, const char* texto, uint16_t cor, int id)
{
  linha_fundo(d, a, y, LINHA_1);
  tab5_escrever(d, texto, texto_x(a), a.y + y + LINHA_1 / 2, TEMA_LETRA_CORPO, true, cor, TEMA_SUPERFICIE,
                middle_left, texto_dir(a) - texto_x(a));
  guardar_alvo(id, 0, cartao_x(a) - a.x, y, cartao_l(a), LINHA_1);
  return y + LINHA_1;
}

// Escolha de uma opcao entre varias (idioma, por onde falar com a malha):
// a marcada leva o visto azul a direita. A linha inteira e o alvo.
int kit_escolha(lgfx::LovyanGFX& d, const area_t& a, int y, const char* titulo, const char* sub,
                bool marcada, int id)
{
  const int h = (sub && sub[0]) ? LINHA_2 : LINHA_1;
  linha_fundo(d, a, y, h);
  const int vx = texto_dir(a) - 14, vy = a.y + y + h / 2;
  linha_textos(d, a, y, h, titulo, sub, marcada ? TEMA_DESTAQUE : TEMA_TEXTO, TEMA_TEXTO_2, vx - 30 - texto_x(a));
  if (marcada) {
    // O visto: duas pernas de 3 px.
    for (int k = 0; k < 3; ++k) {
      d.drawLine(vx - 14, vy + k - 1, vx - 6, vy + 8 + k - 1, TEMA_DESTAQUE);
      d.drawLine(vx - 6, vy + 8 + k - 1, vx + 10, vy - 9 + k - 1, TEMA_DESTAQUE);
    }
  }
  guardar_alvo(id, 0, cartao_x(a) - a.x, y, cartao_l(a), h);
  return y + h;
}

// ---------------------------------------------------------------------------
// TRILHO LATERAL (ver kit.hpp)
// ---------------------------------------------------------------------------

// A altura de cada vaga: a altura livre (tirando topo e pe) dividida entre as
// paginas, sem passar de KIT_TRILHO_VAGA_MAX.
int kit_trilho_vaga_a(const area_t& a, int n, int pe)
{
  const int vaga = (a.altura - KIT_TRILHO_TOPO - pe) / n;
  return vaga < KIT_TRILHO_VAGA_MAX ? vaga : KIT_TRILHO_VAGA_MAX;
}

// O topo (na area dada) da vaga i. UMA conta so, usada pelo desenho e pelo
// toque, para o toque cair exatamente na pagina desenhada.
int kit_trilho_item_y(const area_t& a, int i, int n, int pe)
{
  return a.y + KIT_TRILHO_TOPO + i * kit_trilho_vaga_a(a, n, pe);
}

void kit_trilho_desenhar(lgfx::LovyanGFX& d, const area_t& a, int n, int sel,
                         const char* const* nomes, kit_glifo_fn glifo, int pe)
{
  tab5_tela_limpar(a.x, a.y, KIT_TRILHO_L, a.altura, TEMA_FUNDO);
  const int vaga = kit_trilho_vaga_a(a, n, pe);
  // Altura do desenho de uma vaga (pilula + respiro + nome), centrado nela.
  const int conteudo = KIT_TRILHO_PILULA_A + 6 + KIT_TRILHO_ROTULO;

  for (int i = 0; i < n; ++i) {
    const bool aberta = (i == sel);
    const int topo = kit_trilho_item_y(a, i, n, pe) + (vaga - conteudo) / 2;
    const int px   = a.x + (KIT_TRILHO_L - KIT_TRILHO_PILULA_L) / 2;
    const int cx   = a.x + KIT_TRILHO_L / 2;

    // PAGINA ABERTA: pilula azul-escura atras e glifo azul. As outras: so o
    // glifo, cinza claro, sem caixa.
    const uint16_t atras = aberta ? TEMA_DESTAQUE_SUAVE : TEMA_FUNDO;
    if (aberta) { d.fillRoundRect(px, topo, KIT_TRILHO_PILULA_L, KIT_TRILHO_PILULA_A, KIT_TRILHO_PILULA_A / 2, atras); }
    glifo(d, i, cx, topo + KIT_TRILHO_PILULA_A / 2, KIT_TRILHO_PILULA_A * 7 / 8,   // ~46 px: grande o bastante para ler de relance
          aberta ? TEMA_DESTAQUE : TEMA_TEXTO_2, atras);

    // Nome embaixo: claro na aberta, secundario nas outras. Cortado com "..."
    // se um idioma tiver nome maior que o trilho.
    tab5_escrever(d, nomes[i], cx, topo + KIT_TRILHO_PILULA_A + 6, KIT_TRILHO_ROTULO, aberta,
                  aberta ? TEMA_TEXTO : TEMA_TEXTO_2, TEMA_FUNDO, top_center, KIT_TRILHO_L - 8);
  }
}

int kit_trilho_tocado(const area_t& a, int n, int pe, int tx, int ty)
{
  if (tx < a.x || tx >= a.x + KIT_TRILHO_L) { return -1; }
  const int vaga = kit_trilho_vaga_a(a, n, pe);
  for (int i = 0; i < n; ++i) {
    const int iy = kit_trilho_item_y(a, i, n, pe);
    if (ty >= iy && ty < iy + vaga) { return i; }   // a vaga inteira e toque
  }
  return -1;
}
