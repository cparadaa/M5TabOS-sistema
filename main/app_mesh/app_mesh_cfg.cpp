// APP Mesh - a pagina "CONFIGURAR" (antes "No"): a MOLDURA.
//
// No padrao dos apps oficiais do Meshtastic. Deitado: a lista das SECOES na
// esquerda (icone, nome e um valor curto, em grupos) e, ao lado, a pagina da
// secao escolhida, montada com o kit do sistema (kernel/kit). Em pe: a lista
// ocupa a largura toda e tocar numa secao abre a pagina dela POR CIMA, com
// VOLTAR no topo - o mesmo vai-e-volta da conversa (s_conv_frente em app_mesh.cpp).
//
// O QUE E DESTE ARQUIVO: a tabela das secoes, a lista, a rolagem da pagina, a
// barra das PENDENCIAS e a edicao de texto. O conteudo de cada secao esta em
// app_mesh_cfg_radio.cpp, app_mesh_cfg_rede.cpp, app_mesh_cfg_conexao.cpp e
// app_mesh_cfg_tab5.cpp (ver app_mesh_cfg.hpp); aqui so se chama o desenho, o toque,
// o resumo e a assinatura de cada uma.
//
// A PAGINA SO E DESENHADA DE NOVO QUANDO A ASSINATURA MUDA (o resumo de cada
// secao e o que a secao aberta mostra) ou na passada completa; entre uma e outra
// so a rolagem anda. Os alvos de toque sao os do kit, refeitos a cada desenho.
//
// MUDANCAS PENDENTES (o que esta no no x o que a pessoa mexeu): ver
// app_mesh_cfg_radio.cpp. A barra no rodape da pagina (deitado) ou da tela (em pe)
// so existe com algo pendente: Descartar e Gravar no no.

#include "idioma.h"
#include "tab5_hash.hpp"
#include "tab5_tela.hpp"
#include "tab5_ui.hpp"
#include "tab5_mesh_ble.hpp"
#include "rolagem.hpp"
#include <stdio.h>
#include <string.h>
#include "app_mesh_cfg.hpp"

// ---------------------------------------------------------------------------
// AS SECOES (o que e cada uma, em que grupo fica e quem a atende)
// ---------------------------------------------------------------------------
typedef enum { G_CONEXAO = 0, G_RADIO, G_MODULOS, G_TAB5, G_MANUTENCAO, G_N } grupo_cfg_t;
static const char* const GRUPO_NOME[G_N] = {
  N_("Conexão do Tab5"), N_("Rádio (gravado no nó)"), N_("Módulos"), N_("Tab5"), N_("Manutenção"),
};

typedef struct {
  const char* nome;
  int8_t      icone;   // icone_cfg_t
  int8_t      grupo;   // grupo_cfg_t; as secoes de um grupo ficam juntas, na ordem do secao_t
  void     (*resumo)(int sec, char* out, size_t tam, bool* pend);
  void     (*desenhar)(int sec, lgfx::LovyanGFX& d, const area_t& pa);
  void     (*tocar)(int sec, int tx, int ty);
  uint32_t (*assinatura)(int sec);
} secao_def_t;

// Os quatro ponteiros de cada arquivo, na ordem de secao_def_t.
#define DO_RADIO cfg_radio_resumo, cfg_radio_desenhar, cfg_radio_tocar, cfg_radio_assinatura
#define DA_REDE  cfg_rede_resumo,  cfg_rede_desenhar,  cfg_rede_tocar,  cfg_rede_assinatura
#define DA_VIA   cfg_via_resumo,   cfg_via_desenhar,   cfg_via_tocar,   cfg_via_assinatura
#define DO_TAB5  cfg_tab5_resumo,  cfg_tab5_desenhar,  cfg_tab5_tocar,  cfg_tab5_assinatura

static const secao_def_t SECOES[SEC_N] = {
  { N_("Via"),                IC_VIA,         G_CONEXAO,    DA_VIA   },
  { N_("Usuário"),            IC_USUARIO,     G_RADIO,      DO_RADIO },
  { N_("Canais"),             IC_CANAIS,      G_RADIO,      DO_RADIO },
  { N_("Dispositivo"),        IC_DISPOSITIVO, G_RADIO,      DO_RADIO },
  { N_("Posição"),            IC_POSICAO,     G_RADIO,      DO_RADIO },
  { N_("LoRa"),               IC_LORA,        G_RADIO,      DO_RADIO },
  { N_("Bluetooth do nó"),    IC_BLUETOOTH,   G_RADIO,      DO_RADIO },
  { N_("Rede"),               IC_REDE,        G_RADIO,      DA_REDE  },
  { N_("Tela do nó"),         IC_TELA,        G_RADIO,      DO_RADIO },
  { N_("MQTT do nó"),         IC_MQTT,        G_MODULOS,    DO_RADIO },
  { N_("Telemetria"),         IC_TELEMETRIA,  G_MODULOS,    DO_RADIO },
  { N_("Vizinhos"),           IC_VIZINHOS,    G_MODULOS,    DO_RADIO },
  { N_("Servidores MQTT"),    IC_SERVIDORES,  G_TAB5,       DO_TAB5  },
  { N_("Som de aviso"),       IC_SOM,         G_TAB5,       DO_TAB5  },
  { N_("No navegador do PC"), IC_PC,          G_TAB5,       DO_TAB5  },
  { N_("Manutenção"),         IC_MANUTENCAO,  G_MANUTENCAO, DO_TAB5  },
};

// A LISTA TEM DOIS TIPOS DE ITEM: o rotulo de um grupo e uma secao. Os rotulos
// entram sozinhos quando o grupo muda, na ordem da tabela acima.
static const int N_ITENS = (int)SEC_N + (int)G_N;
static void item_de(int i, bool* rotulo, int* indice)
{
  int k = 0, grupo_ant = -1;
  for (int s = 0; s < SEC_N; ++s) {
    if (SECOES[s].grupo != grupo_ant) {
      grupo_ant = SECOES[s].grupo;
      if (k++ == i) { *rotulo = true; *indice = grupo_ant; return; }
    }
    if (k++ == i) { *rotulo = false; *indice = s; return; }
  }
  *rotulo = false;
  *indice = -1;
}

// ---------------------------------------------------------------------------
// MEDIDAS E ESTADO
// ---------------------------------------------------------------------------
static const int LISTA_L  = 360;   // a coluna das secoes (deitado), com a divisoria
static const int TOPO_A   = FRENTE_TOPO_A;   // o cabecalho da lista e o da pagina (84, como o da conversa)
static const int SEC_LIN  = 76;    // a altura de uma secao na lista
static const int GRP_LIN  = 56;    // a de um rotulo de grupo
static const int BARRA_A  = 88;    // a barra das pendencias
static const int BTN_A    = 56;
static const int BTN_GRAVAR_L = 200, BTN_DESCARTAR_L = 160;

lista_t     s_l_cfg;                 // a lista das secoes (rola)
int         s_editando = ED_NENHUM;  // o modo da edicao de texto em curso
tecvirt_t   s_kb_cfg;
static char   s_edit_txt[66];        // o maior campo: senha do Wi-Fi (64) + o zero
static char   s_ed_titulo[96];       // o que aparece em cima do campo
static size_t s_ed_tam = 0;          // tamanho do buffer do campo (com o zero)
static char   s_cfg_msg[64];         // resposta curta da ultima acao
static int    s_secao = SEC_VIA;     // a secao aberta
static bool   s_frente = false;      // em pe: a pagina da secao por cima da lista
static rolagem_t s_rol_pag;          // a rolagem da pagina da secao
static int    s_pag_h = 0;           // a altura que a pagina desenhou (0 = ainda nao medida)
static int    s_jan_h = 0;           // a altura da janela no ultimo limite (encolhe com a barra de pendencias)
static int    s_fim = 0;             // o ponto mais baixo desenhado sem o kit (tela)
static int    s_sig_ant = 0;         // a assinatura da ultima passada

bool cfg_na_frente(void) { return s_frente; }

void cfg_aviso(const char* msg)
{
  snprintf(s_cfg_msg, sizeof(s_cfg_msg), "%s", msg);
  sistema_pedir_redesenho();
}

void cfg_fim(int y_tela) { if (y_tela > s_fim) { s_fim = y_tela; } }

void cfg_pagina_ao_topo(void)
{
  rolagem_zerar(&s_rol_pag);
  s_pag_h = 0;
  pintura_pedir(&s_p);
  sistema_pedir_redesenho_completo();
}

// O ponto amarelo no recuo esquerdo da linha: "valor pendente" onde nao ha texto
// de valor para pintar de amarelo (a chave). O cartao recua TEMA_ESPACO_3 e o
// texto 20 px depois dele: o ponto cabe no meio.
void cfg_ponto_pendente(lgfx::LovyanGFX& d, const area_t& pa, int y0, int y1)
{
  d.fillCircle(pa.x + TEMA_ESPACO_3 + 10, pa.y + (y0 + y1) / 2, 4, TEMA_ALERTA);
}

// Volta ao estado de quem abre a pagina: sem edicao, secao da via, lista a mostra.
// As mudancas pendentes (s_mud) ficam - so DESCARTAR as joga fora.
void cfg_zerar(void)
{
  if (s_editando) {
    s_editando = ED_NENHUM;
    memset(s_edit_txt, 0, sizeof(s_edit_txt));
    tecvirt_fechar(&s_kb_cfg);
  }
  cfg_tab5_zerar();
  s_secao = SEC_VIA;
  s_frente = false;
  s_cfg_msg[0] = 0;
  rolagem_zerar(&s_rol_pag);
  s_pag_h = 0;
}

// A tela girou: em pe abre a secao que se via; deitado ela ja esta ao lado da lista.
void cfg_ao_girar(bool pe)
{
  s_frente = pe;
  rolagem_zerar(&s_rol_pag);
  s_pag_h = 0;
}

// ---------------------------------------------------------------------------
// ONDE CADA COISA FICA (em TELA). Desenho e toque usam esta mesma conta.
// ---------------------------------------------------------------------------
typedef struct {
  bool   pe, frente, tem_lista, tem_pagina;
  area_t cab_lista;   // o titulo da lista
  area_t lista;       // as secoes (rola)
  area_t cab_pag;     // o titulo da pagina (e o VOLTAR, em pe)
  area_t rolagem;     // a pagina da secao (rola)
  area_t barra;       // as pendencias; altura 0 = sem barra
} geo_t;

static geo_t geometria(const area_t& a, int x0)
{
  geo_t g = {};
  g.pe = em_pe(a);
  g.frente = g.pe && s_frente;
  const int fim = a.x + a.largura;
  const int ba = cfg_pendentes() ? BARRA_A : 0;
  if (!g.pe) {                       // deitado: a lista ao lado da pagina; a barra so embaixo da pagina
    const int px = x0 + LISTA_L;
    g.tem_lista = g.tem_pagina = true;
    g.cab_lista = { x0, a.y, LISTA_L - 1, TOPO_A };
    g.lista     = { x0, a.y + TOPO_A, LISTA_L - 1, a.altura - TOPO_A };
    g.cab_pag   = { px, a.y, fim - px, TOPO_A };
    g.rolagem   = { px, a.y + TOPO_A, fim - px, a.altura - TOPO_A - ba };
    g.barra     = { px, a.y + a.altura - ba, fim - px, ba };
  } else if (g.frente) {             // em pe, a secao por cima, na largura toda
    g.tem_pagina = true;
    g.cab_pag = { a.x, a.y, a.largura, TOPO_A };
    g.rolagem = { a.x, a.y + TOPO_A, a.largura, a.altura - TOPO_A - ba };
    g.barra   = { a.x, a.y + a.altura - ba, a.largura, ba };
  } else {                           // em pe, so a lista
    g.tem_lista = true;
    g.cab_lista = { x0, a.y, fim - x0, TOPO_A };
    g.lista     = { x0, a.y + TOPO_A, fim - x0, a.altura - TOPO_A - ba };
    g.barra     = { x0, a.y + a.altura - ba, fim - x0, ba };
  }
  return g;
}

// ---------------------------------------------------------------------------
// A LISTA DAS SECOES
// ---------------------------------------------------------------------------
int cfg_altura(int i, void*)
{
  bool rotulo; int ind;
  item_de(i, &rotulo, &ind);
  return rotulo ? GRP_LIN : SEC_LIN;
}

// Um rotulo de grupo (cinza, pequeno) ou uma secao: icone, nome e, na ponta,
// o valor curto - amarelo com "•" se tem mudanca pendente. A aberta (deitado)
// leva o fundo de selecao; em pe cada uma leva o chevron de "abre".
void cfg_desenhar(lgfx::LovyanGFX& d, int i, int x, int y, int largura, void*)
{
  bool rotulo; int ind;
  item_de(i, &rotulo, &ind);
  if (rotulo) {
    d.fillRect(x, y, largura, GRP_LIN, TEMA_FUNDO);
    tab5_escrever(d, tr(GRUPO_NOME[ind]), x + TEMA_MARGEM, y + GRP_LIN - TEMA_ESPACO_2, TEMA_LETRA_LEGENDA, true,
                  TEMA_TEXTO_3, TEMA_FUNDO, bottom_left, largura - 2 * TEMA_MARGEM);
    return;
  }
  if (ind < 0) { return; }
  const secao_def_t& s = SECOES[ind];
  const bool pe = em_pe(sistema_area());
  const bool sel = !pe && ind == s_secao;
  const uint16_t fundo = sel ? TEMA_DESTAQUE_SUAVE : TEMA_FUNDO;
  d.fillRect(x, y, largura, SEC_LIN, TEMA_FUNDO);
  if (sel) { d.fillRoundRect(x + TEMA_ESPACO_2, y + 4, largura - 2 * TEMA_ESPACO_2, SEC_LIN - 8, TEMA_RAIO_M, fundo); }
  const int cy = y + SEC_LIN / 2;
  cfg_icone(d, s.icone, x + 40, cy, sel ? TEMA_DESTAQUE : TEMA_TEXTO_2, fundo);

  const int nx = x + 72;
  const int dir = x + largura - (pe ? 44 : TEMA_ESPACO_4);   // onde o valor termina
  if (pe) { kit_chevron(d, x + largura - 24, cy, TEMA_TEXTO_3); }
  // O nome tem a vez; o valor fica com o que sobrar (e some se nao sobrar quase nada).
  d.setFont(tab5_fonte_suave(false, TEMA_LETRA_CORPO));
  d.setTextSize(1);
  const int nome_l = (int)d.textWidth(tr(s.nome));
  tab5_fonte_corpo(d);
  tab5_escrever(d, tr(s.nome), nx, cy, TEMA_LETRA_CORPO, false, TEMA_TEXTO, fundo, middle_left, dir - nx);
  const int vmax = dir - (nx + nome_l + TEMA_ESPACO_4);
  if (vmax < 60) { return; }
  char r[96], v[104];
  bool pend = false;
  s.resumo(ind, r, sizeof(r), &pend);
  snprintf(v, sizeof(v), pend ? "• %s" : "%s", r);
  tab5_escrever(d, v, dir, cy, 24, false, pend ? TEMA_ALERTA : TEMA_TEXTO_2, fundo, middle_right, vmax);
}

// O estado da conversa com o no, ou a resposta da ultima acao.
static void estado_texto(char* est, size_t tam, uint16_t* cor)
{
  *cor = TEMA_TEXTO_3;
  if (s_cfg.estado == MESH_CFG_GRAVANDO)    { snprintf(est, tam, "%s", tr("gravando - o nó está reiniciando...")); *cor = TEMA_ALERTA; }
  else if (s_cfg_msg[0])                    { snprintf(est, tam, "%s", s_cfg_msg); *cor = s_cfg.estado == MESH_CFG_PRONTO ? TEMA_SUCESSO : TEMA_ALERTA; }
  else if (s_cfg.estado == MESH_CFG_PRONTO) { snprintf(est, tam, "%s", tr("conectado ao nó")); *cor = TEMA_SUCESSO; }
  else                                      { snprintf(est, tam, "%s", tr("sem o nó - só o que é do Tab5")); }
}

static void desenhar_estado(lgfx::LovyanGFX& d, int x, int y, int max_l)
{
  char est[96];
  uint16_t cor;
  estado_texto(est, sizeof(est), &cor);
  tab5_escrever(d, est, x, y, 22, false, cor, TEMA_FUNDO, top_left, max_l);
}

static void desenhar_cab_lista(lgfx::LovyanGFX& d, const geo_t& g)
{
  const area_t& c = g.cab_lista;
  tab5_tela_limpar(c.x, c.y, c.largura, c.altura, TEMA_FUNDO);
  tab5_escrever(d, tr("Configurar"), c.x + TEMA_MARGEM, c.y + 8, TEMA_LETRA_TITULO, true, TEMA_TEXTO, TEMA_FUNDO, top_left,
                c.largura - 2 * TEMA_MARGEM);
  desenhar_estado(d, c.x + TEMA_MARGEM, c.y + 56, c.largura - 2 * TEMA_MARGEM);
}

// O titulo da pagina: o nome da secao. Em pe leva o VOLTAR (o mesmo da conversa) e,
// embaixo do nome, o estado - a resposta das acoes tem que aparecer em algum lugar.
static void desenhar_cab_pagina(lgfx::LovyanGFX& d, const geo_t& g)
{
  const area_t& c = g.cab_pag;
  tab5_tela_limpar(c.x, c.y, c.largura, c.altura, TEMA_FUNDO);
  int tx = c.x + TEMA_MARGEM;
  if (g.frente) {
    kit_chevron_voltar(d, c.x + TEMA_MARGEM + 10, c.y + c.altura / 2, TEMA_DESTAQUE);
    tx = c.x + FRENTE_TEXTO_X;
  }
  const int max_l = c.x + c.largura - TEMA_ESPACO_4 - tx;
  if (g.frente) {
    tab5_escrever(d, tr(SECOES[s_secao].nome), tx, c.y + 8, TEMA_LETRA_SUBTITULO, true, TEMA_TEXTO, TEMA_FUNDO, top_left, max_l);
    desenhar_estado(d, tx, c.y + 52, max_l);
  } else {
    tab5_escrever(d, tr(SECOES[s_secao].nome), tx, c.y + c.altura / 2, TEMA_LETRA_TITULO, true, TEMA_TEXTO, TEMA_FUNDO, middle_left, max_l);
  }
  d.drawFastHLine(c.x, c.y + c.altura - 1, c.largura, TEMA_LINHA);
}

// ---------------------------------------------------------------------------
// A PAGINA DA SECAO, ROLANDO
// ---------------------------------------------------------------------------
// O mesmo esquema da pagina dos Ajustes: o titulo fica parado e a pagina rola
// por baixo dele. 'refazer' = redesenhar tudo; senao so a faixa que a rolagem
// expos (os pixels que ja estavam certos sao deslocados).
static void desenhar_pagina(lgfx::LovyanGFX& d, const geo_t& g, bool refazer)
{
  const area_t& jan = g.rolagem;
  area_t recorte = jan;
  bool completa = refazer;
  if (refazer) {
    tab5_tela_limpar(jan.x, jan.y, jan.largura, jan.altura, TEMA_FUNDO);
  } else if (rolagem_pendente(&s_rol_pag)) {
    const rolagem_passada_t rp = rolagem_deslocar(&s_rol_pag, jan, TEMA_FUNDO);
    if (rp.deslocou) { recorte = rp.exposta; }
    else             { tab5_tela_limpar(jan.x, jan.y, jan.largura, jan.altura, TEMA_FUNDO); }
    completa = true;
  }
  if (!completa) { return; }

  area_t pa = jan;
  pa.y -= s_rol_pag.atual;
  if (s_pag_h > pa.altura) { pa.altura = s_pag_h; }
  // So a faixa que precisa ser pintada (o recorte do kernel e devolvido depois).
  int32_t cx, cy, cl, ca;
  d.getClipRect(&cx, &cy, &cl, &ca);
  d.setClipRect(recorte.x, recorte.y, recorte.largura, recorte.altura);
  s_fim = 0;
  kit_comecar();   // a pagina vai ser desenhada de novo: os alvos de toque tambem
  SECOES[s_secao].desenhar(s_secao, d, pa);
  d.setClipRect(cx, cy, cl, ca);

  // A altura sai do que a pagina desenhou numa passada inteira (kit e o que ela
  // desenhou por conta propria); 0 = a pagina nao rola (o painel do PC).
  if (refazer) {
    const int fim = s_fim > kit_altura_usada() ? s_fim : kit_altura_usada();
    const int h = fim > 0 ? fim - pa.y + TEMA_ESPACO_6 : 0;
    // Refaz o limite quando muda a pagina OU a janela: a barra de pendencias
    // encolhe a janela, e sem isto o fim da pagina ficava escondido atras dela.
    if (h != s_pag_h || jan.altura != s_jan_h) {
      s_pag_h = h;
      s_jan_h = jan.altura;
      if (rolagem_limite(&s_rol_pag, h, jan.altura)) { sistema_pedir_redesenho_completo(); }
    }
  }
  rolagem_barra(d, &s_rol_pag, jan, TEMA_FUNDO);
  rolagem_sincronizar(&s_rol_pag);
}

// ---------------------------------------------------------------------------
// A BARRA DAS PENDENCIAS
// ---------------------------------------------------------------------------
// Os dois botoes, na ponta direita da barra (desenho e toque usam esta conta).
static void barra_botoes(const area_t& b, area_t* gravar, area_t* descartar)
{
  const int y = b.y + (b.altura - BTN_A) / 2;
  *gravar    = { b.x + b.largura - TEMA_ESPACO_4 - BTN_GRAVAR_L, y, BTN_GRAVAR_L, BTN_A };
  *descartar = { gravar->x - TEMA_ESPACO_3 - BTN_DESCARTAR_L, y, BTN_DESCARTAR_L, BTN_A };
}

static void desenhar_barra(lgfx::LovyanGFX& d, const geo_t& g)
{
  const area_t& b = g.barra;
  tab5_tela_limpar(b.x, b.y, b.largura, b.altura, TEMA_FUNDO);
  const int bx = b.x + TEMA_ESPACO_2, by = b.y + 6, bl = b.largura - 2 * TEMA_ESPACO_2, ba = b.altura - 12;
  d.fillRoundRect(bx, by, bl, ba, TEMA_RAIO_M, TEMA_SUPERFICIE);
  d.drawRoundRect(bx, by, bl, ba, TEMA_RAIO_M, TEMA_ALERTA);
  d.drawRoundRect(bx + 1, by + 1, bl - 2, ba - 2, TEMA_RAIO_M, TEMA_ALERTA);

  area_t gravar, descartar;
  barra_botoes(b, &gravar, &descartar);
  const int n = cfg_pendentes();
  char t[48];
  if (n == 1) { snprintf(t, sizeof(t), "%s", tr("1 alteração pendente")); }
  else        { snprintf(t, sizeof(t), tr("%d alterações pendentes"), n); }
  const int tx = b.x + TEMA_MARGEM;
  tab5_escrever(d, t, tx, b.y + b.altura / 2, TEMA_LETRA_CORPO, false, TEMA_ALERTA, TEMA_SUPERFICIE, middle_left,
                descartar.x - TEMA_ESPACO_3 - tx);
  const bool pode = s_cfg.estado == MESH_CFG_PRONTO;
  tab5_botao(d, descartar.x, descartar.y, descartar.largura, descartar.altura, tr("Descartar"), TEMA_SUPERFICIE_ALTA, TEMA_TEXTO);
  tab5_botao(d, gravar.x, gravar.y, gravar.largura, gravar.altura, tr("Gravar no nó"),
             pode ? TEMA_DESTAQUE : TEMA_SUPERFICIE_ALTA, pode ? TEMA_SOBRE_DESTAQUE : TEMA_TEXTO_3);
}

// ---------------------------------------------------------------------------
// A EDICAO DE TEXTO (nome do no, Wi-Fi do no, servidor MQTT)
// ---------------------------------------------------------------------------
// Campo e teclado, nada mais na pagina. Quem pediu (as secoes) recebe o texto
// quando a edicao termina; o teclado fisico entra por cfg_tecla (app_mesh.cpp).
void cfg_editar(int modo, const char* titulo, const char* inicial, size_t tam, uint8_t tipo)
{
  s_editando = modo;
  snprintf(s_edit_txt, sizeof(s_edit_txt), "%s", inicial);
  snprintf(s_ed_titulo, sizeof(s_ed_titulo), "%s", titulo);
  s_ed_tam = tam < sizeof(s_edit_txt) ? tam : sizeof(s_edit_txt);
  if (tecvirt_aberto(&s_kb_cfg)) { tecvirt_tipo(&s_kb_cfg, tipo); }   // do nome da rede para a senha, o mesmo teclado
  else                           { tecvirt_abrir(&s_kb_cfg, tipo); }
  pintura_pedir(&s_p);
  sistema_pedir_redesenho_completo();
}

void cfg_fechar_edicao(bool confirmar)
{
  const int modo = s_editando;
  char texto[sizeof(s_edit_txt)];
  memcpy(texto, s_edit_txt, sizeof(texto));
  memset(s_edit_txt, 0, sizeof(s_edit_txt));   // pode ter sido uma senha
  s_editando = ED_NENHUM;
  bool encadeou = false;   // o dono abriu outra edicao em seguida
  switch (modo) {
    case ED_NOME_LONGO: case ED_NOME_CURTO: encadeou = cfg_radio_edicao_fim(modo, confirmar, texto); break;
    case ED_WIFI_SSID: case ED_WIFI_SENHA:  encadeou = cfg_rede_edicao_fim(modo, confirmar, texto);  break;
    case ED_MESH_PIN:                       encadeou = cfg_via_edicao_fim(confirmar, texto);         break;
    default:                                encadeou = cfg_tab5_edicao_fim(modo, confirmar, texto);  break;
  }
  memset(texto, 0, sizeof(texto));
  if (!encadeou) { tecvirt_fechar(&s_kb_cfg); }
  pintura_pedir(&s_p);
  sistema_pedir_redesenho_completo();
}

void cfg_tecla(int ac)
{
  if (ac == TECVIRT_ENVIAR) { cfg_fechar_edicao(true); return; }
  if (ac == TECVIRT_FECHAR) { cfg_fechar_edicao(false); return; }
  tecvirt_editar(s_edit_txt, s_ed_tam, ac);
  sistema_pedir_redesenho();
}

static void desenhar_edicao(lgfx::LovyanGFX& d, const area_t& a, int x0, int larg)
{
  lista_esconder(&s_l_cfg);
  tecvirt_posicionar(&s_kb_cfg, a);
  static char s_ed_ant[sizeof(s_edit_txt) + 2];
  char ed[sizeof(s_edit_txt) + 2];
  snprintf(ed, sizeof(ed), "%s_", s_edit_txt);
  if (TUDO) {
    tab5_tela_limpar(x0, a.y, larg, a.altura - tecvirt_altura(a), TEMA_FUNDO);
    tab5_texto(d, 2.8f);
    d.setTextDatum(top_left);
    d.setTextColor(TEMA_TEXTO_2, TEMA_FUNDO);
    char tit[sizeof(s_ed_titulo)];
    snprintf(tit, sizeof(tit), "%s", s_ed_titulo);
    cortar_ao_caber(d, tit, larg - 48);
    d.drawString(tit, x0 + 24, a.y + 24);
  }
  if (pintura_mudou_s(&s_p, s_ed_ant, sizeof(s_ed_ant), ed)) {
    if (!TUDO) { tab5_tela_limpar(x0 + 24, a.y + 70, larg - 48, 60, TEMA_FUNDO); }
    tab5_texto(d, 4.2f);
    d.setTextDatum(top_left);
    d.setTextColor(TEMA_ALERTA, TEMA_FUNDO);
    d.drawString(ed, x0 + 24, a.y + 76);
  }
  tecvirt_pintar(&s_kb_cfg, d, TUDO);
}

// ---------------------------------------------------------------------------
// O DESENHO DA PAGINA
// ---------------------------------------------------------------------------
// Tudo o que a passada mostra, num numero: mudou, desenha. Soma o resumo de cada
// secao (a lista) e a assinatura da secao aberta (a pagina).
static uint32_t assinatura_total(const geo_t& g)
{
  uint32_t h = tab5_fnv1a_txt(s_cfg_msg) + (uint32_t)s_cfg.estado * 131u + (uint32_t)cfg_pendentes() * 977u
             + (uint32_t)s_secao * 31u + (g.pe ? 7u : 0) + (g.frente ? 13u : 0);
  if (g.tem_lista) {
    for (int s = 0; s < SEC_N; ++s) {
      char r[96];
      bool pend = false;
      SECOES[s].resumo(s, r, sizeof(r), &pend);
      h = tab5_fnv1a_txt(r, h) + (pend ? 17u : 0u);
    }
  }
  if (g.tem_pagina) { h = h * 31u + SECOES[s_secao].assinatura(s_secao); }
  return h;
}

void desenhar_config(lgfx::LovyanGFX& d, const area_t& a, int x0)
{
  mesh_cfg_ler(&s_cfg);
  const int larg = a.x + a.largura - x0;
  if (s_editando) { desenhar_edicao(d, a, x0, larg); return; }

  const geo_t g = geometria(a, x0);
  const bool mudou = pintura_mudou_i(&s_p, &s_sig_ant, (int)assinatura_total(g));

  if (g.tem_lista) {
    if (mudou) {
      desenhar_cab_lista(d, g);
      lista_itens_mudaram(&s_l_cfg, N_ITENS);
    }
    lista_desenhar(&s_l_cfg, d, g.lista, TEMA_FUNDO, mudou);
  } else {
    lista_esconder(&s_l_cfg);
  }
  if (g.tem_pagina) {
    if (mudou) { desenhar_cab_pagina(d, g); }
    desenhar_pagina(d, g, mudou);
  }
  if (mudou && g.barra.altura > 0) { desenhar_barra(d, g); }
  if (mudou && !g.pe) { d.drawFastVLine(g.lista.x + g.lista.largura, a.y, a.altura, TEMA_LINHA); }   // a divisoria entre a lista e a pagina
}

// ---------------------------------------------------------------------------
// O TOQUE
// ---------------------------------------------------------------------------
// Escolher uma secao: fecha o que a anterior deixou aberto; em pe a pagina vem
// para a frente.
static void escolher_secao(int sec)
{
  if (sec != s_secao) {
    cfg_tab5_zerar();
    s_secao = sec;
    s_cfg_msg[0] = 0;
  }
  if (em_pe(sistema_area())) { s_frente = true; }
  cfg_pagina_ao_topo();
}

// Abre a pagina de uma secao, como se tocasse nela na lista (usado por uma secao que
// leva a outra, e pelo pedido de PIN).
void cfg_abrir_secao(int sec) { escolher_secao(sec); }

// O NO PEDIU O PIN do pareamento Bluetooth. true UMA vez por pedido (o app vai para
// Configurar > Via com o campo aberto); sem isto, desistir do campo o abriria de novo
// a cada desenho. Quando o pedido acaba (digitado, vencido), o proximo abre outra vez.
static bool s_pin_atendido = false;

bool cfg_pin_pedido_novo(void)
{
  if (!mesh_ble_esperando_pin()) { s_pin_atendido = false; return false; }
  if (s_pin_atendido)            { return false; }
  s_pin_atendido = true;
  return true;
}

// Ja na pagina Configurar (cfg_zerar rodou): vai para Via e abre o campo do PIN.
void cfg_abrir_pin_do_no(void)
{
  escolher_secao(SEC_VIA);
  cfg_via_pedir_pin_do_no();
}

// Toque em coordenadas da area (as que ao_tocar recebe).
void tocar_config(int x, int y)
{
  const area_t a = sistema_area();
  if (s_editando) {
    if (tecvirt_contem(&s_kb_cfg, a.x + x, a.y + y)) {
      const int ac = tecvirt_clique(&s_kb_cfg, a.x + x, a.y + y);
      if (ac) { cfg_tecla(ac); }
    }
    return;
  }
  const int x0 = (em_pe(a) && s_frente) ? a.x : a.x + TRILHO_L;
  const geo_t g = geometria(a, x0);
  const int sx = a.x + x, sy = a.y + y;

  // A barra das pendencias: Descartar e Gravar no no.
  if (g.barra.altura > 0 && tab5_dentro(sx, sy, g.barra.x, g.barra.y, g.barra.largura, g.barra.altura)) {
    area_t gravar, descartar;
    barra_botoes(g.barra, &gravar, &descartar);
    if (tab5_dentro(sx, sy, gravar.x, gravar.y, gravar.largura, gravar.altura))          { cfg_gravar(); }
    else if (tab5_dentro(sx, sy, descartar.x, descartar.y, descartar.largura, descartar.altura)) { cfg_descartar(); }
    return;
  }

  // Em pe, com a pagina na frente: VOLTAR sobe para a lista.
  if (g.frente && tab5_dentro(x, y, 16, FRENTE_VOLTAR_Y, FRENTE_VOLTAR_L, FRENTE_VOLTAR_A)) {
    s_frente = false;
    cfg_tab5_zerar();
    s_cfg_msg[0] = 0;
    cfg_pagina_ao_topo();
    return;
  }

  // A lista: uma secao (os rotulos de grupo nao fazem nada).
  if (g.tem_lista && tab5_dentro(sx, sy, g.lista.x, g.lista.y, g.lista.largura, g.lista.altura)) {
    const int i = lista_item_tocado(&s_l_cfg, x, y, nullptr);
    if (i < 0) { return; }
    bool rotulo; int ind;
    item_de(i, &rotulo, &ind);
    if (!rotulo && ind >= 0) { escolher_secao(ind); }
    return;
  }

  // A pagina: o toque vai para a secao, em coordenadas da pagina rolada (as dos alvos do kit).
  if (g.tem_pagina && tab5_dentro(sx, sy, g.rolagem.x, g.rolagem.y, g.rolagem.largura, g.rolagem.altura)) {
    if (rolagem_foi_arraste(&s_rol_pag)) { return; }   // fim de arraste nao e clique
    SECOES[s_secao].tocar(s_secao, sx - g.rolagem.x, sy - g.rolagem.y + s_rol_pag.atual);
  }
}

// O dedo andando (ao_tocar_nivel): rola a lista das secoes ou a pagina, conforme
// onde ele desceu. true = rolou (pedir redesenho).
bool cfg_arrastar(int x, int y, bool pressionado)
{
  if (s_editando) { return false; }
  const area_t a = sistema_area();
  const int x0 = (em_pe(a) && s_frente) ? a.x : a.x + TRILHO_L;
  const geo_t g = geometria(a, x0);
  bool rolou = lista_arrastar(&s_l_cfg, x, y, pressionado);
  const bool na_pagina = pressionado && g.tem_pagina
                      && tab5_dentro(a.x + x, a.y + y, g.rolagem.x, g.rolagem.y, g.rolagem.largura, g.rolagem.altura);
  rolou |= rolagem_arrastar(&s_rol_pag, y, na_pagina);
  return rolou;
}
