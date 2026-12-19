// A tela SSH do Terminal - ver terminal_ssh.hpp.
//
//   no alto   a sessao (usuario@servidor), "Local" (volta ao terminal do aparelho
//             sem encerrar), "Aa", "Encerrar" e "No PC"
//   o meio    conforme o estado: a impressao digital do servidor novo e a
//             senha (perguntas no estilo do OpenSSH, na propria tela preta,
//             senha em asteriscos) - ou a GRADE do terminal (cores, cursor), com a fileira
//             de teclas extras (Esc, Tab, Ctrl, setas...) como no Termius
//   embaixo   o teclado virtual (a tecla verde e a de nova linha: Enter)
//
// ROLAR PARA TRAS: arrastar o dedo na vertical sobre a grade mostra o historico
// (o que saiu do alto da tela, mais o que o terminal local mostrava antes de
// conectar - ver services/tab5_ssh). Tocar sem arrastar abre o teclado. Rolado,
// a saida nova nao puxa a tela; o botao "fim" (ou digitar qualquer tecla) volta.
//
// O TAMANHO e o de quem digitou por ultimo (como no tmux): ao digitar aqui,
// a sessao passa a ter as colunas e linhas que cabem nesta tela.
#include "terminal_ssh.hpp"
#include "teclado_virtual.hpp"
#include "painel_web.hpp"
#include "idioma.h"
#include "tab5_ui.hpp"
#include "kit.hpp"
#include "rolagem.hpp"
#include "tab5_tema.hpp"
#include "tab5_tela.hpp"
#include "tab5_teclado.hpp"
#include "tab5_hora.hpp"
#include "tab5_ssh.hpp"
#include "tab5_terminal_web.hpp"
#include "tab5_web.hpp"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define DONO_WEB "Terminal"   // a parte do servidor web (o mesmo de tab5_terminal_web_ligar)

static const int TOPO_A = KIT_CABECALHO_A;   // a linha de estado (e a faixa da seta de voltar)
static const int TECLAS_A = 56;  // a fileira de teclas extras
static const int MX = TERM_MX;
static const int MAX_COLS = 240, MAX_LINHAS = 80;
// A grade e as telas de conexao ficam sobre PRETO, nao sobre TEMA_FUNDO: as cores
// ANSI da sessao (dado do servidor) pressupoem fundo preto, e "fundo padrao"
// chega do servico como 0x0000 (sem constante). Por isso o app nao liga .fundo_tema.
static const uint16_t FUNDO_TERM = TFT_BLACK;

static tecvirt_t s_kb;
static area_t    s_a;                    // a area da aba (tela), do ultimo desenho
static bool      s_pc = false;           // a tela do "No PC" (painel do servidor web)
static char      s_campo[128];            // o que se digita: a senha ou o yes/no (as perguntas da conexao)
static bool      s_ctrl = false;         // Ctrl da fileira: vale para a proxima tecla
static uint32_t  s_encerrar_ms = 0;      // "Encerrar?" esperando o segundo toque
static uint32_t  s_versao = 0xFFFFFFFF;  // estado ja desenhado
static int       s_estado_kb = -1;       // para que estado o teclado foi ajustado
// A grade: medidas da fonte e o que cada linha mostrava (so o que mudou e repintado).
static int       s_cw = 14, s_lh = 32, s_base = 23;
static bool      s_remedir = false;      // a letra mudou: mandar o tamanho novo a sessao
static uint32_t  s_hash[MAX_LINHAS];
static tab5_ssh_celula_t s_cel[MAX_COLS];
// A rolagem para tras: atual = pixels (linhas x s_lh) atras do fim; max = o historico.
static rolagem_t s_rol;
static uint32_t  s_rol_total = 0;       // hist_total da ultima passada (para a tela nao andar com linha nova)
static bool      s_rolado_ant = false;  // a passada anterior estava rolada (o botao "fim" aparece e some)
static const int FIM_L = 130, FIM_A = 44;   // o botao "fim" (relativo a area)

static void fonte(lgfx::LovyanGFX& d) { d.setFont(terminal_fonte()); d.setTextSize(1); }

// ---------------------------------------------------------------------------
// GEOMETRIA (relativa a area da aba)
// ---------------------------------------------------------------------------
static int kb_a(void)       { return tecvirt_aberto(&s_kb) ? tecvirt_altura(s_a) : 0; }
static bool com_teclas(void) { return !tab5_teclado_presente(); }   // o fisico tem Esc, Tab e setas
static int teclas_y(void)   { return s_a.altura - kb_a() - TECLAS_A; }
// A grade acaba TERM_FOLGA antes das teclas/teclado: o texto nao fica colado neles.
static int grade_a(void)    { return s_a.altura - TOPO_A - kb_a() - (com_teclas() ? TECLAS_A : 0) - TERM_FOLGA; }
static int grade_cols(void) { return (s_a.largura - 2 * MX) / s_cw; }
static int grade_lin(void)  { return grade_a() / s_lh; }

// As teclas extras: rotulo e o que mandam (nullptr = o Ctrl, que e estado).
static const struct { const char* rot; const char* seq; } TECLAS[] = {
  { "Esc", "\x1b" }, { "Tab", "\t" }, { "Ctrl", nullptr }, { "\xE2\x86\x90", "\x1b[D" },   // ←
  { "\xE2\x86\x91", "\x1b[A" }, { "\xE2\x86\x93", "\x1b[B" }, { "\xE2\x86\x92", "\x1b[C" },   // ↑ ↓ →
  { "|", "|" }, { "~", "~" }, { "/", "/" }, { "-", "-" },
};
static const int N_TECLAS = sizeof(TECLAS) / sizeof(TECLAS[0]);

// ---------------------------------------------------------------------------
// MANDAR O QUE SE DIGITA
// ---------------------------------------------------------------------------
// Digitar aqui faz desta tela a dona do tamanho (como no tmux).
static void reclamar_tamanho(void)
{
  const int c = grade_cols(), l = grade_lin();
  if (c > 0 && l > 0) { tab5_ssh_sessao_tamanho(c, l); }
}

// Digitar volta ao fim: quem escreve quer ver o que acontece agora.
static void voltar_ao_fim(void)
{
  if (s_rol.atual > 0) { s_rol.atual = 0; sistema_pedir_redesenho(); }
}

static void mandar(const char* d, size_t n)
{
  if (!n) { return; }
  voltar_ao_fim();
  reclamar_tamanho();
  if (s_ctrl && n == 1) {
    char c = d[0];
    if (c >= 'a' && c <= 'z') { c = (char)(c - 32); }
    if (c >= '@' && c <= '_') { const char k = (char)(c - 64); s_ctrl = false; sistema_pedir_redesenho(); tab5_ssh_sessao_escrever(&k, 1); return; }
  }
  if (s_ctrl) { s_ctrl = false; sistema_pedir_redesenho(); }
  tab5_ssh_sessao_escrever(d, n);
}

// O TIPO DO CAMPO em cada estado: a senha e SENHA, o resto (terminal aberto,
// yes/no da impressao digital) e COMANDO (a tecla verde e o Enter).
static uint8_t tipo_do_estado(tab5_ssh_estado_t e)
{
  return e == TAB5_SSH_SENHA ? TECVIRT_SENHA : TECVIRT_COMANDO;
}

// O teclado segue o estado (o tipo muda com ele aberto); abre sozinho quando a
// conexao pergunta (senha, impressao digital) e fecha enquanto ela conecta.
static void ajustar_teclado(tab5_ssh_estado_t e)
{
  if ((int)e == s_estado_kb) { return; }
  s_estado_kb = (int)e;
  if ((e == TAB5_SSH_SENHA || e == TAB5_SSH_CONFIRMAR) && !tecvirt_aberto(&s_kb)) { s_campo[0] = 0; tecvirt_abrir(&s_kb, tipo_do_estado(e)); }
  if (e == TAB5_SSH_CONECTANDO) { tecvirt_fechar(&s_kb); }
  if (tecvirt_aberto(&s_kb)) { tecvirt_tipo(&s_kb, tipo_do_estado(e)); }
}

static void acao_teclado(int ac)
{
  tab5_ssh_sessao_info_t i;
  tab5_ssh_sessao_info(&i);
  if (ac == TECVIRT_FECHAR) { tecvirt_fechar(&s_kb); sistema_pedir_redesenho_completo(); return; }
  if (i.estado == TAB5_SSH_ABERTA) {
    if (ac == TECVIRT_APAGAR) { mandar("\x7f", 1); return; }
    if (ac == TECVIRT_LINHA || ac == TECVIRT_ENVIAR) { mandar("\r", 1); return; }
    if (ac > 0) { char u[4]; mandar(u, (size_t)tecvirt_utf8(ac, u)); }
    return;
  }
  if (i.estado == TAB5_SSH_SENHA || i.estado == TAB5_SSH_CONFIRMAR) {
    if (ac == TECVIRT_ENVIAR || ac == TECVIRT_LINHA) {
      if (i.estado == TAB5_SSH_SENHA) {
        tab5_ssh_sessao_senha(s_campo);
      } else {
        // yes/no como no OpenSSH (sim/nao tambem): outra coisa, pergunta de novo.
        const char r = s_campo[0] | 0x20;
        if (r != 'y' && r != 's' && r != 'n') { s_campo[0] = 0; sistema_pedir_redesenho_completo(); return; }
        tab5_ssh_sessao_confirmar(r != 'n');
      }
      memset(s_campo, 0, sizeof(s_campo));
      tecvirt_fechar(&s_kb);
      s_estado_kb = -1;
    } else {
      tecvirt_editar(s_campo, sizeof(s_campo), ac);
    }
    sistema_pedir_redesenho_completo();
  }
}

// ---------------------------------------------------------------------------
// DESENHO
// ---------------------------------------------------------------------------
static uint32_t hash_linha(int n, int cur_col)
{
  uint32_t h = 2166136261u;
  for (int c = 0; c < n; ++c) {
    const tab5_ssh_celula_t& x = s_cel[c];
    h = (h ^ x.cp) * 16777619u;
    h = (h ^ ((uint32_t)x.fg << 16 | x.bg)) * 16777619u;
  }
  return (h ^ (uint32_t)(cur_col + 1)) * 16777619u;
}

// Uma linha da grade: o fundo, as cores de fundo das celulas, o texto em
// trechos da mesma cor, e o cursor.
static void desenhar_linha(lgfx::LovyanGFX& d, int l, int n, int x0, int y, int cur_col)
{
  d.fillRect(s_a.x, y, s_a.largura, s_lh, FUNDO_TERM);
  for (int c = 0; c < n; ++c) {
    if (s_cel[c].bg) { d.fillRect(x0 + c * s_cw, y, s_cw, s_lh, s_cel[c].bg); }
  }
  if (cur_col >= 0 && cur_col < n) { d.fillRect(x0 + cur_col * s_cw, y, s_cw, s_lh, 0xD69A); }   // cursor: o mesmo cinza do texto padrao (dado do terminal)
  char t[MAX_COLS * 4 + 1];
  for (int c = 0; c < n; ) {
    const uint16_t fg = (c == cur_col) ? (uint16_t)FUNDO_TERM : s_cel[c].fg;
    int k = 0, ini = c;
    while (c < n && ((c == cur_col) ? (uint16_t)FUNDO_TERM : s_cel[c].fg) == fg && (c == ini || (c != cur_col && ini != cur_col))) {
      const uint32_t cp = s_cel[c].cp ? s_cel[c].cp : ' ';
      k += tecvirt_utf8((int)cp, t + k);
      ++c;
    }
    t[k] = 0;
    d.setTextColor(fg);
    fonte(d);
    tab5_mono(d, t, x0 + ini * s_cw, y + s_base, s_cw, c - ini, terminal_fonte());
  }
  (void)l;
}

// O proximo caractere UTF-8 de 'p' (e avanca). Byte solto vira '?'.
static uint32_t utf8_cp(const char*& p)
{
  const unsigned char b = (unsigned char)*p++;
  const int n = b < 0x80 ? 0 : (b & 0xE0) == 0xC0 ? 1 : (b & 0xF0) == 0xE0 ? 2 : (b & 0xF8) == 0xF0 ? 3 : -1;
  if (n < 0) { return '?'; }
  uint32_t cp = n == 0 ? b : n == 1 ? (b & 0x1F) : n == 2 ? (b & 0x0F) : (b & 0x07);
  for (int k = 0; k < n && (*p & 0xC0) == 0x80; ++k) { cp = (cp << 6) | ((unsigned char)*p++ & 0x3F); }
  return cp;
}

// Uma linha do historico (texto, sem cor) como celulas, para o mesmo desenho da tela.
static void celulas_do_texto(const char* t, int n)
{
  for (int c = 0; c < n; ++c) {
    memset(&s_cel[c], 0, sizeof(s_cel[c]));
    s_cel[c].cp = *t ? utf8_cp(t) : 0;
    s_cel[c].largura = 1;
    s_cel[c].fg = 0xD69A;   // o cinza claro padrao do terminal
  }
}

// O botao "fim", por cima do canto de baixo da grade, enquanto rolado.
static void desenhar_botao_fim(lgfx::LovyanGFX& d)
{
  tab5_fonte_corpo(d);
  tab5_texto(d, 2.0f);
  tab5_botao(d, s_a.x + s_a.largura - MX - FIM_L, s_a.y + TOPO_A + grade_a() - FIM_A - 4, FIM_L, FIM_A,
             tr("↓ fim"), TEMA_DESTAQUE, TEMA_SOBRE_DESTAQUE);
}

static int s_topo_ant = 0;   // primeira linha da sessao mostrada (ver desenhar_grade)

static void desenhar_grade(lgfx::LovyanGFX& d, const tab5_ssh_sessao_info_t& i, bool tudo)
{
  const int gy = s_a.y + TOPO_A, x0 = s_a.x + MX;
  const int lin = grade_lin() < i.linhas ? grade_lin() : i.linhas;
  // A ROLAGEM: linha nova de historico nao move quem le la atras; tela
  // alternativa (nano, top) nao tem historico; o limite e o que ha guardado.
  if (s_rol.atual > 0) { s_rol.atual += (int)(i.hist_total - s_rol_total) * s_lh; }
  s_rol_total = i.hist_total;
  rolagem_limite(&s_rol, (i.altela ? 0 : i.hist_n + lin) * s_lh, lin * s_lh);
  const int atras = s_rol.atual / s_lh;   // linhas para tras
  const bool rolado = atras > 0;
  if (rolado != s_rolado_ant) { s_rolado_ant = rolado; tudo = true; }   // o botao "fim" aparece ou some
  const int cols_tela = grade_cols();
  const int n = (i.cols < cols_tela ? i.cols : cols_tela) < MAX_COLS ? (i.cols < cols_tela ? i.cols : cols_tela) : MAX_COLS;
  int cl, cc;
  bool vis;
  tab5_ssh_sessao_cursor(&cl, &cc, &vis);
  // A SESSAO MAIOR QUE A JANELA (o teclado acabou de abrir, ou o PC e o dono do
  // tamanho): mostra o pedaco de baixo que tem o cursor, nao o de cima - senao
  // a linha em que se digita fica embaixo do teclado.
  int topo = 0;
  if (i.linhas > lin && cl >= lin) { topo = cl - lin + 1; }
  if (topo > i.linhas - lin) { topo = i.linhas - lin; }
  if (topo < 0) { topo = 0; }
  if (topo != s_topo_ant) { s_topo_ant = topo; tudo = true; }
  if (tudo) {
    tab5_tela_limpar(s_a.x, gy, s_a.largura, grade_a() + TERM_FOLGA, FUNDO_TERM);   // com o respiro de baixo
    memset(s_hash, 0, sizeof(s_hash));
  }
  for (int l = 0; l < lin && l < MAX_LINHAS; ++l) {
    // A linha l da janela: do historico (acima da tela) ou da propria tela.
    const int doc = i.hist_n - atras + l;
    int cur = -1;
    char texto[TAB5_SSH_LINHA_MAX];
    if (doc < i.hist_n) {
      if (!tab5_ssh_sessao_historico_linha(doc, texto, sizeof(texto))) { texto[0] = 0; }
      celulas_do_texto(texto, n);
    } else {
      const int linha_tela = doc - i.hist_n + topo;
      if (!tab5_ssh_sessao_celulas(linha_tela, s_cel, n)) { break; }
      cur = (vis && linha_tela == cl) ? cc : -1;
    }
    const uint32_t h = hash_linha(n, cur);
    if (!tudo && h == s_hash[l]) { continue; }
    s_hash[l] = h;
    desenhar_linha(d, l, n, x0, gy + l * s_lh, cur);
  }
  if (rolado) { desenhar_botao_fim(d); }
  // A sessao e maior que a tela (o PC e o dono do tamanho): avisa no rodape.
  if (tudo && (i.cols > cols_tela || i.linhas > grade_lin())) {
    tab5_fonte_corpo(d);
    tab5_texto(d, 1.8f);
    d.setTextDatum(bottom_right);
    d.setTextColor(TEMA_ALERTA, FUNDO_TERM);
    char m[64];
    snprintf(m, sizeof(m), tr("%dx%d (do PC) - digite para ajustar"), i.cols, i.linhas);
    d.drawString(m, s_a.x + s_a.largura - MX, gy + grade_a() - 2);
    d.setTextDatum(top_left);
  }
}

static void desenhar_teclas(lgfx::LovyanGFX& d)
{
  const int y = s_a.y + teclas_y();
  tab5_tela_limpar(s_a.x, y, s_a.largura, TECLAS_A, TEMA_SUPERFICIE);
  const int l = (s_a.largura - 2 * MX) / N_TECLAS;
  tab5_fonte_corpo(d);
  for (int k = 0; k < N_TECLAS; ++k) {
    const bool ativa = !TECLAS[k].seq && s_ctrl;
    tab5_botao(d, s_a.x + MX + k * l + 2, y + 6, l - 4, TECLAS_A - 12, TECLAS[k].rot,
               ativa ? (uint16_t)TEMA_DESTAQUE : (uint16_t)TEMA_SUPERFICIE_ALTA, ativa ? (uint16_t)TEMA_SOBRE_DESTAQUE : (uint16_t)TEMA_TEXTO);
  }
}

static void texto_centro(lgfx::LovyanGFX& d, const char* t, int y, float tam, uint16_t cor)
{
  char b[160];
  snprintf(b, sizeof(b), "%s", t);
  tab5_fonte_corpo(d);
  tab5_texto(d, tam);
  tab5_cortar_com_reticencias(d, b, sizeof(b), s_a.largura - 48);
  d.setTextDatum(top_center);
  d.setTextColor(cor, FUNDO_TERM);
  d.drawString(b, s_a.x + s_a.largura / 2, y);
  d.setTextDatum(top_left);
}

// Um texto na tela preta, em letra de terminal, quebrando em linhas da grade;
// devolve o y da proxima linha.
static int linha_term(lgfx::LovyanGFX& d, const char* t, uint16_t cor, int y)
{
  const int cols = grade_cols() > 8 ? grade_cols() : 8;
  d.setTextColor(cor);
  do {
    t = tab5_mono(d, t, s_a.x + MX, y + s_base, s_cw, cols, terminal_fonte());
    y += s_lh;
  } while (*t);
  return y;
}

// As perguntas da conexao no estilo do OpenSSH, na propria tela do terminal:
// a impressao digital (resposta yes/no) e a senha (um '*' por letra).
static void desenhar_pergunta(lgfx::LovyanGFX& d, const tab5_ssh_sessao_info_t& i)
{
  char t[320];
  int y = s_a.y + TOPO_A + s_lh / 2;
  fonte(d);
  d.setTextDatum(baseline_left);
  if (i.estado == TAB5_SSH_CONFIRMAR) {
    snprintf(t, sizeof(t), tr("A autenticidade do servidor '%s:%d' não pode ser confirmada."), i.host, i.porta);
    y = linha_term(d, t, d.color565(210, 210, 210), y);
    snprintf(t, sizeof(t), tr("A impressão digital da chave é %s."), i.impressao);
    y = linha_term(d, t, TEMA_ALERTA, y);
    snprintf(t, sizeof(t), "%s%s_", tr("Continuar conectando (sim/não)? "), s_campo);
    linha_term(d, t, d.color565(210, 210, 210), y);
    return;
  }
  if (i.msg[0]) { y = linha_term(d, tr("Permissão negada, tente de novo."), d.color565(210, 210, 210), y); }   // msg so vem preenchida na nova tentativa
  size_t k = snprintf(t, sizeof(t), tr("senha de %s@%s: "), i.usuario, i.host);
  for (const char* c = s_campo; *c && k + 2 < sizeof(t); ++c) { if ((*c & 0xC0) != 0x80) { t[k++] = '*'; } }   // nunca a senha em claro
  t[k++] = '_';
  t[k] = 0;
  linha_term(d, t, d.color565(210, 210, 210), y);
}

static const int BL = 130;      // os botoes do alto (Encerrar, No PC)
static const int AA_L = 72;     // o botao "Aa" (tamanho da letra)
static const int LOC_L = 104;   // o botao "Local" (volta ao terminal do aparelho)

static void desenhar_topo(lgfx::LovyanGFX& d, const tab5_ssh_sessao_info_t& i)
{
  tab5_tela_limpar(s_a.x, s_a.y, s_a.largura, TOPO_A, TEMA_SUPERFICIE);
  tab5_fonte_corpo(d);
  tab5_texto(d, 2.0f);
  d.setTextDatum(middle_left);
  char t[128];
  if (s_pc) {
    kit_chevron_voltar(d, s_a.x + TEMA_MARGEM + 10, s_a.y + TOPO_A / 2, TEMA_DESTAQUE);
  } else {
    if (i.estado == TAB5_SSH_ABERTA) { snprintf(t, sizeof(t), "%s@%s  %dx%d", i.usuario, i.host, i.cols, i.linhas); }
    else                             { snprintf(t, sizeof(t), "%s@%s", i.usuario, i.host); }
    d.setTextColor(i.estado == TAB5_SSH_ABERTA ? (uint16_t)TEMA_SUCESSO : (uint16_t)TEMA_TEXTO_2, TEMA_SUPERFICIE);
    tab5_cortar_com_reticencias(d, t, sizeof(t), s_a.largura - 2 * BL - AA_L - LOC_L - 64);
    d.drawString(t, s_a.x + 16, s_a.y + TOPO_A / 2);
  }
  tab5_botao(d, s_a.x + s_a.largura - BL - 8, s_a.y + 6, BL, TOPO_A - 12, tr("No PC"),
             tab5_web_aberto(DONO_WEB) ? (uint16_t)TEMA_DESTAQUE : (uint16_t)TEMA_SUPERFICIE_ALTA,
             tab5_web_aberto(DONO_WEB) ? (uint16_t)TEMA_SOBRE_DESTAQUE : (uint16_t)TEMA_TEXTO);
  if (!s_pc) {
    tab5_botao(d, s_a.x + s_a.largura - 2 * BL - AA_L - LOC_L - 32, s_a.y + 6, LOC_L, TOPO_A - 12, tr("Local"), TEMA_SUPERFICIE_ALTA, TEMA_TEXTO);
    tab5_botao(d, s_a.x + s_a.largura - 2 * BL - AA_L - 24, s_a.y + 6, AA_L, TOPO_A - 12, "Aa", TEMA_SUPERFICIE_ALTA, TEMA_TEXTO);
    const bool conf = s_encerrar_ms && tab5_agora_ms() - s_encerrar_ms < 3000;
    tab5_botao(d, s_a.x + s_a.largura - 2 * BL - 16, s_a.y + 6, BL, TOPO_A - 12,
               conf ? tr("Encerrar?") : tr("Encerrar"), TEMA_PERIGO, TEMA_SOBRE_DESTAQUE);
  }
  d.setTextDatum(top_left);
}

void ssh_tela_desenhar(lgfx::LovyanGFX& d, const area_t& a, bool tudo)
{
  const bool area_mudou = a.largura != s_a.largura || a.altura != s_a.altura || a.x != s_a.x || a.y != s_a.y;
  if (area_mudou) { tudo = true; }
  s_a = a;
  terminal_medir(d, &s_cw, &s_lh, &s_base);

  tab5_ssh_sessao_info_t i;
  tab5_ssh_sessao_info(&i);
  ajustar_teclado(i.estado);
  if (i.versao != s_versao) { s_versao = i.versao; tudo = true; }

  if (s_remedir && i.estado == TAB5_SSH_ABERTA) { s_remedir = false; tudo = true; reclamar_tamanho(); }   // a letra mudou: a sessao ganha as colunas novas
  // A SESSAO ACABOU DE ABRIR, ou a area mudou (girou): o PTY ganha o
  // tamanho desta tela. Sem isto ele ficava nos 80x24 do comando ate a primeira
  // tecla, e a grade parava no meio da tela, com um bloco vazio embaixo.
  // Vale tambem quando o teclado abre ou fecha: a grade muda de linhas.
  static bool s_aberta_ant = false;
  static int  s_lin_ant = 0, s_cols_ant = 0;
  const bool aberta = i.estado == TAB5_SSH_ABERTA;
  const bool grade_mudou = grade_lin() != s_lin_ant || grade_cols() != s_cols_ant;
  s_lin_ant = grade_lin(); s_cols_ant = grade_cols();
  if (aberta && (!s_aberta_ant || area_mudou || grade_mudou)) { reclamar_tamanho(); }
  s_aberta_ant = aberta;
  if (tudo) { desenhar_topo(d, i); }
  if (s_pc) {
    if (tudo) { painel_web_desenhar(d, a.x, a.y + TOPO_A, a.largura, a.altura - TOPO_A, DONO_WEB); }
    return;
  }
  if (i.estado == TAB5_SSH_ABERTA) {
    desenhar_grade(d, i, tudo);
    if (com_teclas() && tudo) { desenhar_teclas(d); }
  } else if (tudo) {
    tab5_tela_limpar(a.x, a.y + TOPO_A, a.largura, a.altura - TOPO_A - kb_a(), FUNDO_TERM);
    const int y = a.y + TOPO_A + 30;
    if (i.estado == TAB5_SSH_CONECTANDO) {
      texto_centro(d, i.msg[0] ? i.msg : tr("conectando..."), y + 60, 2.4f, TEMA_TEXTO_2);
    } else {
      desenhar_pergunta(d, i);
    }
  }
  tecvirt_posicionar(&s_kb, a);
  tecvirt_pintar(&s_kb, d, tudo);
  tab5_fonte_corpo(d);
}

// ---------------------------------------------------------------------------
// TOQUE E TECLAS
// ---------------------------------------------------------------------------
void ssh_tela_tocar(int x, int y)
{
  if (rolagem_foi_arraste(&s_rol)) { return; }   // o fim de um arraste nao e toque (nao abre o teclado)
  if (tecvirt_contem(&s_kb, s_a.x + x, s_a.y + y)) {
    const int ac = tecvirt_clique(&s_kb, s_a.x + x, s_a.y + y);
    if (ac) { acao_teclado(ac); }
    return;
  }
  tab5_ssh_sessao_info_t i;
  tab5_ssh_sessao_info(&i);
  if (y < TOPO_A) {
    if (s_pc && x < KIT_VOLTAR_L) { s_pc = false; sistema_pedir_redesenho_completo(); return; }
    if (x >= s_a.largura - BL - 8) { s_pc = !s_pc; tecvirt_fechar(&s_kb); sistema_pedir_redesenho_completo(); return; }
    if (!s_pc && x >= s_a.largura - 2 * BL - 16) {
      if (s_encerrar_ms && tab5_agora_ms() - s_encerrar_ms < 3000) { s_encerrar_ms = 0; tab5_ssh_sessao_fechar(); }
      else { s_encerrar_ms = tab5_agora_ms(); }
      sistema_pedir_redesenho_completo();
    } else if (!s_pc && x >= s_a.largura - 2 * BL - AA_L - 24 && x < s_a.largura - 2 * BL - 24) {
      terminal_fonte_trocar();
      s_remedir = true;
      sistema_pedir_redesenho_completo();
    } else if (!s_pc && x >= s_a.largura - 2 * BL - AA_L - LOC_L - 32 && x < s_a.largura - 2 * BL - AA_L - 32) {
      terminal_ver_local();   // a sessao segue; a faixa "Voltar ao SSH" traz a tela de volta
    }
    return;
  }
  if (s_pc) {
    painel_web_tocar(0, TOPO_A, s_a.largura, s_a.altura - TOPO_A, x, y, DONO_WEB, tab5_terminal_web_ligar);
    return;
  }
  if (i.estado == TAB5_SSH_ABERTA) {
    if (s_rol.atual >= s_lh && x >= s_a.largura - MX - FIM_L && y >= TOPO_A + grade_a() - FIM_A - 4 && y < TOPO_A + grade_a() - 4) {
      voltar_ao_fim();   // o botao "fim"
      return;
    }
    if (com_teclas() && y >= teclas_y() && y < teclas_y() + TECLAS_A) {
      const int l = (s_a.largura - 2 * MX) / N_TECLAS;
      const int k = (x - MX) / l;
      if (k >= 0 && k < N_TECLAS) {
        if (!TECLAS[k].seq) { s_ctrl = !s_ctrl; }
        else                { mandar(TECLAS[k].seq, strlen(TECLAS[k].seq)); }   // Ctrl armado vale para ela (mandar)
        sistema_pedir_redesenho_completo();
      }
      return;
    }
    // Tocar na grade abre o teclado (sem o fisico).
    if (!tecvirt_aberto(&s_kb) && !tab5_teclado_presente()) {
      tecvirt_abrir(&s_kb, TECVIRT_COMANDO);
      sistema_pedir_redesenho_completo();
    }
    return;
  }
  if ((i.estado == TAB5_SSH_SENHA || i.estado == TAB5_SSH_CONFIRMAR) && !tecvirt_aberto(&s_kb)) {
    tecvirt_abrir(&s_kb, tipo_do_estado(i.estado));
    sistema_pedir_redesenho_completo();
  }
}

void ssh_tela_tocar_nivel(int, int y, bool pressionado)
{
  if (tecvirt_aberto(&s_kb) && tecvirt_altura(s_a) > 0) {
    int acoes[8];
    const int n = tecvirt_nivel(&s_kb, acoes, 8);
    for (int i = 0; i < n; ++i) { acao_teclado(acoes[i]); }
  }
  // Arrastar na vertical sobre a grade rola o historico (s_rol.max e posto no
  // desenho; zero = nada a rolar, e a tela alternativa nao rola).
  tab5_ssh_sessao_info_t i;
  tab5_ssh_sessao_info(&i);
  const bool na_grade = pressionado && !s_pc && i.estado == TAB5_SSH_ABERTA && y >= TOPO_A && y < TOPO_A + grade_a();
  if (rolagem_arrastar(&s_rol, y, na_grade)) { sistema_pedir_redesenho(); }
}

// O teclado fisico: no terminal aberto, cada tecla vira a sequencia que um
// terminal de verdade manda; nos campos, edita.
void ssh_tela_teclar(const char* txt, uint8_t codigo, uint8_t mod)
{
  tab5_ssh_sessao_info_t i;
  tab5_ssh_sessao_info(&i);
  if (i.estado != TAB5_SSH_ABERTA) {
    const bool ctrl_c = (mod & TAB5_TECLA_CTRL) && txt && (txt[0] | 0x20) == 'c';
    if (codigo == TAB5_TECLA_ESC || ctrl_c) { tab5_ssh_sessao_fechar(); }   // cancela a conexao
    else if (codigo == TAB5_TECLA_ENTER)       { acao_teclado(TECVIRT_ENVIAR); }
    else if (codigo == TAB5_TECLA_APAGAR) { acao_teclado(TECVIRT_APAGAR); }
    else if (!codigo && txt) {
      for (const char* p = txt; *p; ) {
        const unsigned char b = (unsigned char)*p;
        const int n = b < 0x80 ? 1 : (b & 0xE0) == 0xC0 ? 2 : (b & 0xF0) == 0xE0 ? 3 : 4;
        int cp = n == 1 ? b : n == 2 ? ((b & 0x1F) << 6) | (p[1] & 0x3F)
               : n == 3 ? ((b & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F)
               : ((b & 0x07) << 18) | ((p[1] & 0x3F) << 12) | ((p[2] & 0x3F) << 6) | (p[3] & 0x3F);
        acao_teclado(cp);
        p += n;
      }
    }
    return;
  }
  const char* seq = nullptr;
  switch (codigo) {
    case TAB5_TECLA_ENTER:    seq = "\r"; break;
    case TAB5_TECLA_APAGAR:   seq = "\x7f"; break;
    case TAB5_TECLA_ESC:      seq = "\x1b"; break;
    case TAB5_TECLA_TAB:      seq = "\t"; break;
    case TAB5_TECLA_ESQUERDA: seq = "\x1b[D"; break;
    case TAB5_TECLA_DIREITA:  seq = "\x1b[C"; break;
    case TAB5_TECLA_CIMA:     seq = "\x1b[A"; break;
    case TAB5_TECLA_BAIXO:    seq = "\x1b[B"; break;
    case TAB5_TECLA_DEL:      seq = "\x1b[3~"; break;
    default: break;
  }
  if (seq) { mandar(seq, strlen(seq)); return; }
  if (!txt || !txt[0]) { return; }
  if ((mod & TAB5_TECLA_CTRL) && !txt[1]) {
    char c = txt[0];
    if (c >= 'a' && c <= 'z') { c = (char)(c - 32); }
    if (c >= '@' && c <= '_') { const char k = (char)(c - 64); voltar_ao_fim(); reclamar_tamanho(); tab5_ssh_sessao_escrever(&k, 1); }
    return;
  }
  if (mod & TAB5_TECLA_ALT) { mandar("\x1b", 1); }
  mandar(txt, strlen(txt));
}

void ssh_tela_aviso(void) { sistema_pedir_redesenho(); }

void ssh_tela_abrir(void)
{
  s_versao = 0xFFFFFFFF;
  s_estado_kb = -1;
  s_pc = false;
  rolagem_definir(&s_rol, ROLAGEM_VERTICAL, ROLAGEM_FIM);   // sessao nova (ou o app reabriu): no fim
  s_rol_total = 0;
  s_rolado_ant = false;
  memset(s_hash, 0, sizeof(s_hash));
}

void ssh_tela_fechar(void)
{
  tecvirt_fechar(&s_kb);
  memset(s_campo, 0, sizeof(s_campo));
  s_estado_kb = -1;
}
