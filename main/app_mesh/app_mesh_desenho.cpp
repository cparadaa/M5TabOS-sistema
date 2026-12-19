// APP Mesh - o DESENHO: glifos das colunas, a marca do Meshtastic, o trilho, a
// coluna de conversas, a pagina de nos (lista, busca, filtros e cartao do no) e a
// malha. Partido de app_mesh.cpp (o ciclo do app); o que as partes compartilham
// esta em app_mesh_interno.hpp.

#include "esp_attr.h"   // EXT_RAM_BSS_ATTR - buffers grandes na PSRAM
#include "idioma.h"
#include "tab5_tela.hpp"
#include "tab5_ui.hpp"
#include "tab5_emoji.hpp"     // tab5_emoji_preparar: emoji desenhavel nos nomes
#include "tab5_unicode.hpp"   // tab5_utf8_seguinte
#include "ajustes.h"
#include "tab5_gps.hpp"
#include "tab5_usb.hpp"   // tab5_usb_serial_presente (faixa de estado)
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "app_mesh_interno.hpp"
#include "tab5_tema.hpp"

// ---------------------------------------------------------------------------
// Desenho
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// GLIFOS DAS COLUNAS
// ---------------------------------------------------------------------------
// As letras "C", "N" e "M" eram a fonte embutida em tamanho 4 - cada pixel dela
// virava um quadrado de 4, e era isso que serrilhava. Mesma solucao dos icones
// da tela inicial: primitivas em fracao do tamanho, que saem limpas em qualquer
// escala e ainda dizem o que a letra so abreviava.
//
// A COR VEM DE FORA porque cada glifo tem dois estados: selecionado desenha em
// preto sobre o azul da caixa, nao selecionado em branco sobre o fundo escuro.
// O desenho e o mesmo nos dois - so a tinta muda.
// ENGRENAGEM: o sinal de "aqui se configura" - no trilho e ao lado de cada
// opcao que da para alterar. Oito dentes em linhas grossas, o corpo e o furo
// com a cor do fundo (passada por quem chama).
static void engrenagem(lgfx::LovyanGFX& d, int cx, int cy, int r, uint16_t cor, uint16_t fundo)
{
  int dente = r * 2 / 5;
  if (dente < 2) { dente = 2; }
  for (int k = 0; k < 8; ++k) {
    const float ang = (float)M_PI * k / 4.0f;
    tab5_linha_grossa(d, cx + (int)(r * 0.55f * cosf(ang)), cy + (int)(r * 0.55f * sinf(ang)),
                   cx + (int)(r * cosf(ang)),         cy + (int)(r * sinf(ang)), dente, cor);
  }
  d.fillCircle(cx, cy, r * 3 / 4, cor);
  d.fillCircle(cx, cy, r / 3, fundo);
}

// 'fundo' e a cor que esta atras do glifo (a engrenagem fura o centro com ela).
static void glifo(lgfx::LovyanGFX& d, glifo_t g, int cx, int cy, int lado, uint16_t cor, uint16_t fundo)
{
  const int r = lado / 2;
  int gr = lado / 12;                       // espessura base
  if (gr < 2) { gr = 2; }

  switch (g) {
    case GL_CONVERSAS: {
      // Balao de fala: corpo arredondado e a ponta embaixo a esquerda. E o
      // desenho universal de "aqui se conversa".
      const int l = (int)(r * 1.5f), a = (int)(r * 1.1f);
      d.drawRoundRect(cx - l/2, cy - a/2 - r/6, l, a, a/3, cor);
      d.drawRoundRect(cx - l/2 + 1, cy - a/2 - r/6 + 1, l - 2, a - 2, a/3, cor);
      d.fillTriangle(cx - l/6, cy + a/2 - r/6 - 1,
                     cx - l/6 + a/3, cy + a/2 - r/6 - 1,
                     cx - l/3, cy + a/2 + r/3, cor);
      break;
    }
    case GL_NOS: {
      // Lista: tres pontos, cada um com a sua linha. E um CADASTRO - foi essa a
      // diferenca que faltava para nao se confundir com a malha.
      for (int i = -1; i <= 1; ++i) {
        const int y = cy + i * (r / 2);
        d.fillCircle(cx - r * 3 / 5, y, gr, cor);
        d.fillRect(cx - r / 5, y - gr / 2, r, gr, cor);
      }
      break;
    }
    case GL_MALHA: {
      // Grafo: um no no centro e quatro em volta, ligados. Aqui a informacao e
      // a LIGACAO, e nao a lista - por isso as arestas sao o que se ve primeiro.
      const int d4[4][2] = { {-1,-1}, {1,-1}, {-1,1}, {1,1} };
      for (int i = 0; i < 4; ++i) {
        const int x = cx + d4[i][0] * r * 3 / 5;
        const int y = cy + d4[i][1] * r * 3 / 5;
        d.drawLine(cx, cy, x, y, cor);
        d.fillCircle(x, y, gr + 1, cor);
      }
      d.fillCircle(cx, cy, gr + 2, cor);
      break;
    }
    case GL_CONFIG: {
      // O furo do centro sai na cor de tras, para parecer vazado.
      engrenagem(d, cx, cy, r * 3 / 4, cor, fundo);
      break;
    }
    case GL_DIFUSAO: {
      // Difusao: um ponto e ondas saindo dele para os dois lados. Fala para
      // todo mundo, e nao para alguem - e a diferenca que o icone precisa
      // carregar contra o GL_DIRETO.
      d.fillCircle(cx, cy, gr + 1, cor);
      for (int k = 1; k <= 2; ++k) {
        const int rr = k * r / 2;
        d.drawArc(cx, cy, rr, rr - gr + 1,  30,  150, cor);
        d.drawArc(cx, cy, rr, rr - gr + 1, 210,  330, cor);
      }
      break;
    }
    case GL_DIRETO: {
      // Uma pessoa: cabeca e ombros. Conversa direta e com ALGUEM.
      d.fillCircle(cx, cy - r / 3, r / 3, cor);
      d.fillArc(cx, cy + r * 3 / 4, r * 2 / 3, r * 2 / 3 - gr * 2, 180, 360, cor);
      break;
    }
  }
}

// ---------------------------------------------------------------------------
// A MARCA DO MESHTASTIC
// ---------------------------------------------------------------------------
// Desenhada com primitivas e nao guardada como imagem: assim ela sai em
// qualquer tamanho sem serrilhar, nao ocupa flash, e o mesmo codigo serve para
// o icone de 190px da tela inicial e para o de 48px do trilho.
//
// A geometria saiu do SVG oficial (meshtastic/design, logo/logo.svg): fundo
// verde rgb(103,234,148) e duas cristas em rgb(44,45,60) - a crista cheia a
// direita e uma subida solta a esquerda, que e a perna de um segundo pico atras
// dela. O desenho e inspirado nos chirps do LoRa e le como montanha, tenda e a
// letra M ao mesmo tempo; a ambiguidade e proposital no original.
//
// Coordenadas em FRACAO do lado, nao em pixels. E o que permite o mesmo traco
// nos dois tamanhos sem uma segunda tabela para manter em dia.
void marca_mesh(lgfx::LovyanGFX& d, int x, int y, int lado)
{
  const uint16_t verde  = d.color565(103, 234, 148);
  const uint16_t escuro = d.color565(44, 45, 60);

  d.fillRoundRect(x, y, lado, lado, lado / 6, verde);

  // ESPESSURA MEDIDA NO SVG, nao estimada.
  //
  // A primeira versao usava 9% do lado e saiu gorda. No original o traco tem
  // ~14,7 unidades e a crista ~140 de largura: 10,5% DA CRISTA. Como a crista
  // ocupa cerca de metade do icone, sobra ~5% do lado - quase metade da
  // primeira estimativa.
  //
  // O piso de 3px continua: abaixo disso a marca some em vez de encolher.
  int grosso = (lado * 5) / 100;
  if (grosso < 3) { grosso = 3; }

  #define MX(f) (x + (int)((f) * lado))
  #define MY(f) (y + (int)((f) * lado))

  // Crista principal. Proporcao do original: ~0,49 de largura por ~0,36 de
  // altura - mais achatada do que a primeira versao.
  tab5_linha_grossa(d, MX(0.365f), MY(0.72f), MX(0.610f), MY(0.34f), grosso, escuro);
  tab5_linha_grossa(d, MX(0.610f), MY(0.34f), MX(0.855f), MY(0.72f), grosso, escuro);

  // A subida solta a esquerda: MESMA BASE, MESMO TOPO e MESMA inclinacao da
  // perna esquerda da crista. Ela e a perna de um segundo pico atras, e um pico
  // atras tem a altura do da frente - parando no meio do caminho, como estava,
  // ela virava um risco solto em vez de montanha.
  //
  // Sendo paralelas, as duas nunca se cruzam por construcao: a separacao e
  // constante em toda a altura, e nao depende da escolha exata dos
  // pontos.
  tab5_linha_grossa(d, MX(0.120f), MY(0.72f), MX(0.365f), MY(0.34f), grosso, escuro);

  #undef MX
  #undef MY
}

// Nome de cada pagina embaixo do glifo, na ordem de pagina_t.
static const char* trilho_nome(int i)
{
  switch (i) {
    case PAG_MSGS:  return tr("Conversas");
    case PAG_NOS:   return tr("Nós");
    case PAG_MALHA: return tr("Malha");
    default:        return tr("Configurar");
  }
}

// Adaptador para o trilho do kit: a pagina i usa o glifo de mesmo numero.
static void trilho_glifo(lgfx::LovyanGFX& d, int i, int cx, int cy, int lado, uint16_t cor, uint16_t fundo)
{
  glifo(d, (glifo_t)i, cx, cy, lado, cor, fundo);
}

void desenhar_trilho(lgfx::LovyanGFX& d, const area_t& a)
{
  // O trilho em si (fundo, vagas, pilula, glifo e nome) e peca do kit.
  const char* nomes[PAG_TOTAL];
  for (int i = 0; i < PAG_TOTAL; ++i) { nomes[i] = trilho_nome(i); }
  kit_trilho_desenhar(d, a, PAG_TOTAL, (int)s_pag, nomes, trilho_glifo, TRILHO_PE);
  // Retangulo inteiro (com uma borda so a coluna parecia sangrar para fora da
  // area), em SIS_BORDA: cinza que se ve sem disputar com o conteudo.
  d.drawRect(a.x, a.y, TRILHO_L, a.altura, SIS_BORDA);

  // PONTO, NAO NUMERO: o trilho so precisa dizer "tem coisa nova ali" (a
  // coluna de conversas ja diz quantas). Vermelho quando ha mensagem DIRETA:
  // enderecada a voce nao e o mesmo que trafego do canal.
  const int nao_lidas = tab5_mesh_nao_lidas();
  const int diretas   = tab5_mesh_nao_lidas_diretas();
  if (nao_lidas > 0) {
    // Mesma conta do kit para achar a pilula da pagina de conversas.
    const int vaga = kit_trilho_vaga_a(a, PAG_TOTAL, TRILHO_PE);
    const int conteudo = KIT_TRILHO_PILULA_A + 6 + KIT_TRILHO_ROTULO;
    const int topo = kit_trilho_item_y(a, PAG_MSGS, PAG_TOTAL, TRILHO_PE) + (vaga - conteudo) / 2;
    const int px   = a.x + (TRILHO_L - KIT_TRILHO_PILULA_L) / 2;
    const int dx = px + KIT_TRILHO_PILULA_L - 8;   // canto superior direito da pilula
    const int dy = topo + 6;
    d.fillCircle(dx, dy, 6, diretas > 0 ? TEMA_PERIGO : TEMA_DESTAQUE);
    d.drawCircle(dx, dy, 6, TEMA_FUNDO);           // contorno na cor do fundo: separa o ponto do glifo
  }
  // Estado do enlace no pe do trilho: verde vivo, vermelho mudo. E a resposta
  // para "esta conectado?" sem sair da pagina em que voce esta.
  const bool ok = tab5_mesh_no_ar();

  // MARCA EMBAIXO, PONTO EM CIMA. Juntos respondem "que rede e esta" e "ela
  // esta viva" sem ocupar linha de texto nenhuma - mas a marca e a identidade
  // do app e fecha melhor o pe do trilho; o ponto e estado, e estado sobe.
  const int ml    = TRILHO_L - 36;                // 54 px, centrada no trilho (cabe em TRILHO_PE)
  const int marca_y = a.y + a.altura - 18 - ml;   // mesma margem de pe de antes
  const int led_cy  = marca_y - 22 - 12;          // mesmo respiro de 22px

  d.fillCircle(a.x + TRILHO_L / 2, led_cy, 12, ok ? TEMA_SUCESSO : TEMA_PERIGO);
  marca_mesh(d, a.x + (TRILHO_L - ml) / 2, marca_y, ml);
}

// "HA QUANTO TEMPO", curto.
//
// E a pergunta que o app do celular responde e a nossa lista nao respondia:
// SNR alto num no que ninguem ouve ha dois dias nao quer dizer nada. Formato
// curto de proposito - a coluna e estreita e o que importa e a ordem de
// grandeza, nao o segundo exato.
static void idade_texto(int32_t s, char* saida, size_t tam)
{
  if      (s < 0)     { snprintf(saida, tam, "?");     }
  else if (s < 90)    { snprintf(saida, tam, tr("agora")); }
  else if (s < 3600)  { snprintf(saida, tam, "%dm", (int)(s / 60)); }
  else if (s < 86400) { snprintf(saida, tam, "%dh%02d",
                                 (int)(s / 3600), (int)((s % 3600) / 60)); }
  else                { snprintf(saida, tam, "%dd", (int)(s / 86400)); }
}

// Verde ate 15 min, amarelo ate 2h, cinza depois. As 2h sao a fronteira que o
// proprio Meshtastic usa para chamar um no de "online" - vale copiar, para a
// lista aqui e a do celular contarem a mesma historia.
static uint16_t idade_cor(int32_t s)
{
  if (s < 0)    { return TEMA_TEXTO_3; }
  if (s <= 900) { return TEMA_SUCESSO; }
  if (s <= 7200){ return TEMA_ALERTA; }
  return TEMA_TEXTO_3;
}


// ---------------------------------------------------------------------------
// A FAIXA DE ESTADO DO RADIO
// ---------------------------------------------------------------------------
// Fica acima da area do app (app_t.reserva_topo), na largura inteira, e so
// existe quando o radio NAO esta conversando: o que as paginas mostram e,
// entao, da ultima vez - e a faixa diz isso. O servico avisa a mudanca
// (AVISO_MESH_NOS); o desenhar() compara a altura e pede a repintura completa.
enum faixa_t { FX_NENHUMA, FX_PARADO, FX_INTERNET, FX_USB_FORA, FX_ESPERANDO, FX_CALADO };
static const int FAIXA_A = 36;

static faixa_t faixa_estado(void)
{
  if (!tab5_mesh_servico_ativo())               { return FX_PARADO; }
  const uint8_t via = tab5_mesh_via();
  if (via == AJUSTES_MESH_INTERNET)             { return FX_INTERNET; }
  if (tab5_mesh_no_ar())                        { return FX_NENHUMA; }
  if (via == AJUSTES_MESH_USB && !tab5_usb_serial_presente()) { return FX_USB_FORA; }
  // Sem o numero do no nunca houve conversa com este radio desde que o servico subiu.
  return tab5_mesh_meu_numero() == 0 ? FX_ESPERANDO : FX_CALADO;
}

int faixa_altura(void) { return faixa_estado() == FX_NENHUMA ? 0 : FAIXA_A; }

void desenhar_faixa(lgfx::LovyanGFX& d, const area_t& a)
{
  const faixa_t e = faixa_estado();
  if (e == FX_NENHUMA) { return; }

  char texto[96];
  uint16_t fundo = TEMA_SUPERFICIE_ALTA, cor = TEMA_TEXTO_2;   // parado: discreto
  switch (e) {
    case FX_INTERNET:
      fundo = TEMA_DESTAQUE_SUAVE; cor = TEMA_TEXTO;
      snprintf(texto, sizeof(texto), "%s", tr("Só pela internet (sem o rádio)"));
      break;
    case FX_USB_FORA:
      fundo = tema_hex(0x4A3A10); cor = TEMA_ALERTA;
      snprintf(texto, sizeof(texto), "%s", tr("Rádio fora da USB-A — o que aparece é da última vez"));
      break;
    case FX_ESPERANDO:
      fundo = tema_hex(0x4A3A10); cor = TEMA_ALERTA;
      snprintf(texto, sizeof(texto), "%s", tr("Esperando o rádio..."));
      break;
    case FX_CALADO: {
      char idade[16];
      idade_texto((int32_t)(tab5_mesh_silencio_ms() / 1000), idade, sizeof(idade));
      fundo = tema_hex(0x4A3A10); cor = TEMA_ALERTA;
      snprintf(texto, sizeof(texto), tr("Rádio sem falar há %s — o que aparece é da última vez"), idade);
      break;
    }
    default:
      snprintf(texto, sizeof(texto), "%s", tr("Mesh parado"));
      break;
  }
  // Texto com cor de fundo sobrescreve sem piscar; o fillRect so quando a faixa
  // muda de forma (passada completa) ou o texto muda (assinatura diferente).
  static char s_ant[96];
  if (!pintura_mudou_s(&s_p, s_ant, sizeof(s_ant), texto)) { return; }
  const int y = a.y - FAIXA_A;
  d.fillRect(a.x, y, a.largura, FAIXA_A, fundo);
  tab5_escrever(d, texto, a.x + TEMA_MARGEM, y + FAIXA_A / 2, TEMA_LETRA_LEGENDA, true, cor, fundo,
                middle_left, a.largura - 2 * TEMA_MARGEM);
}

// ---------------------------------------------------------------------------
// PECAS COMUNS DAS PAGINAS NOS E MALHA
// ---------------------------------------------------------------------------
// Cartao (superficie com borda fina) e as pecas que moram dentro dele. Nos e
// Malha desenham as mesmas coisas - circulo com o nome curto, cabecalho de no,
// linha rotulo/valor - entao elas ficam aqui, num lugar so.
static const int CART_PAD = 20;      // do cartao ao conteudo
static const int HDR_A    = 92;      // altura do cabecalho de no (circulo + nomes)
static const int VAL_A    = 52;      // altura de uma linha rotulo/valor

static void cartao(lgfx::LovyanGFX& d, int x, int y, int l, int a)
{
  d.fillRoundRect(x, y, l, a, TEMA_RAIO_G, TEMA_SUPERFICIE);
  d.drawRoundRect(x, y, l, a, TEMA_RAIO_G, TEMA_LINHA);
}

// Largura de um texto na fonte suave de 'px' (a fonte de corpo volta no fim).
static int texto_l(lgfx::LovyanGFX& d, const char* t, int px, bool negrito = false)
{
  d.setFont(tab5_fonte_suave(negrito, px));
  d.setTextSize(1);
  const int l = (int)d.textWidth(t);
  tab5_fonte_corpo(d);
  return l;
}

// O nome curto serve para o circulo? Ja passou por tab5_emoji_preparar, que
// troca por "?" o que nao da para desenhar: so "?" e espacos = sem curto (como
// nome_legivel do servico), e o circulo cai no fim do id.
static bool curto_legivel(const char* t)
{
  for (; *t; ++t) {
    if (*t != '?' && *t != ' ') { return true; }
  }
  return false;
}

// CIRCULO COM O NOME CURTO. A cor de fundo e a mesma do remetente nas conversas
// (cor_do_no). No que so chega pela internet (sem radio) o circulo e neutro e
// leva "MQ". Sem curto legivel, o fim do id ("!a1b2c3d4" -> "c3d4").
static void circulo_no(lgfx::LovyanGFX& d, int cx, int cy, int r, uint32_t num, const char* curto,
                       const char* id, bool so_mqtt)
{
  char t[12];
  uint16_t fundo, tinta;
  if (so_mqtt) {
    fundo = TEMA_SUPERFICIE_ALTA; tinta = TEMA_DESTAQUE;
    snprintf(t, sizeof(t), "MQ");
  } else {
    fundo = cor_do_no(num); tinta = TEMA_FUNDO;
    if (curto_legivel(curto)) { snprintf(t, sizeof(t), "%s", curto); }
    else {
      const size_t n = strlen(id);
      snprintf(t, sizeof(t), "%s", n > 4 ? id + n - 4 : id);
    }
  }
  d.fillCircle(cx, cy, r, fundo);
  int n = 0;   // letras (UTF-8): a fonte encolhe para o texto caber no circulo
  for (const char* p = t; *p; ++p) { if (((unsigned char)*p & 0xC0) != 0x80) { ++n; } }
  int px = n > 2 ? (int)(2.8f * r / n) : r;
  if (px < 12) { px = 12; }
  tab5_escrever(d, t, cx, cy, px, true, tinta, fundo, middle_center);
}

// CABECALHO DE NO: circulo, nome longo (em cima), 'linha2' e, se houver, 'tag'
// (verde). Ocupa HDR_A de altura e 'l' de largura.
static void cabecalho_no(lgfx::LovyanGFX& d, int x, int y, int l, uint32_t num, const char* curto,
                         const char* id, bool so_mqtt, const char* nome, const char* linha2,
                         const char* tag)
{
  const int r = 40;
  circulo_no(d, x + r, y + HDR_A / 2, r, num, curto, id, so_mqtt);
  const int tx = x + 2 * r + 16, max_l = l - (tx - x);
  tab5_escrever(d, nome, tx, y + (tag ? 0 : 8), TEMA_LETRA_SUBTITULO, true, TEMA_TEXTO, TEMA_SUPERFICIE, top_left, max_l);
  tab5_escrever(d, linha2, tx, y + (tag ? 40 : 48), 22, false, TEMA_TEXTO_2, TEMA_SUPERFICIE, top_left, max_l);
  if (tag) { tab5_escrever(d, tag, tx, y + 66, 22, false, TEMA_SUCESSO, TEMA_SUPERFICIE, top_left, max_l); }
}

// LINHA ROTULO / VALOR dentro de um cartao: rotulo a esquerda, valor a direita
// (encolhe ate caber e, no limite, corta), divisoria fraca em cima.
static void linha_valor(lgfx::LovyanGFX& d, int x, int y, int l, int h, const char* rotulo,
                        const char* valor, uint16_t cor, bool divisoria)
{
  if (divisoria) { d.drawFastHLine(x, y, l, TEMA_LINHA); }
  const int rl = texto_l(d, rotulo, 24);
  tab5_escrever(d, rotulo, x, y + h / 2, 24, false, TEMA_TEXTO_2, TEMA_SUPERFICIE, middle_left);
  const int max_l = l - rl - 16;
  int px = 26;
  while (px > 18 && texto_l(d, valor, px) > max_l) { px -= 2; }
  tab5_escrever(d, valor, x + l, y + h / 2, px, false, cor, TEMA_SUPERFICIE, middle_right, max_l);
}

// O no foi ouvido pelo AR: tem SNR e nao veio pela ponte MQTT, ou ja foi ouvido
// assim uma vez (fixado). E a regra das cores da tabela antiga. O que sobra e
// "so MQTT". Os filtros "Pelo ar" e "MQTT" usam estas duas.
static bool no_ar(const mesh_no_t& no) { return no.fixado || tab5_mesh_no_pelo_ar(&no); }
static bool no_so_mqtt(const mesh_no_t& no) { return !no_ar(no) && no.via_mqtt; }

// O nome longo e o curto como a tabela sempre mostrou: o que o no informou ao
// vivo (NodeInfo desta sessao) ou, sem isso, o do cache de nomes. Vazio = nao ha.
// Os dois passam por tab5_emoji_preparar: emoji desenhavel aparece, o resto vira "?".
static void nomes_do_no(const mesh_no_t& no, char* longo, size_t tl, char* curto, size_t tc)
{
  char cru[MESH_NOME_LONGO];
  snprintf(cru, sizeof(cru), "%s", no.longo);
  if (!cru[0]) { tab5_mesh_nome_longo_cache(no.num, cru, sizeof(cru)); }
  tab5_emoji_preparar(cru, longo, tl);
  snprintf(cru, sizeof(cru), "%s", no.curto);
  if (!cru[0]) { tab5_mesh_nome_cache(no.num, cru, sizeof(cru)); }
  tab5_emoji_preparar(cru, curto, tc);
}

// ESTRELA de cinco pontas, em primitivas: nenhuma fonte do sistema tem o
// caractere, e desenhada ela sai igual em qualquer tamanho. Cheia = favorito;
// vazia (so o contorno) = o botao de marcar.
static void estrela(lgfx::LovyanGFX& d, int cx, int cy, int r, uint16_t cor, bool cheia)
{
  float px[10], py[10];
  for (int k = 0; k < 10; ++k) {
    const float ang = (float)M_PI * (-0.5f + k * 0.2f);
    const float rr = (k & 1) ? r * 0.42f : (float)r;
    px[k] = cx + rr * cosf(ang);
    py[k] = cy + rr * sinf(ang);
  }
  for (int k = 0; k < 10; ++k) {
    const int j = (k + 1) % 10;
    if (cheia) { d.fillTriangle(cx, cy, (int)px[k], (int)py[k], (int)px[j], (int)py[j], cor); }
    else       { d.drawLine((int)px[k], (int)py[k], (int)px[j], (int)py[j], cor); }
  }
}

// PILULA: a escolhida em TEMA_DESTAQUE_SUAVE com texto TEMA_DESTAQUE; as outras
// so com a borda e o texto em 'cor_texto'.
static void pilula(lgfx::LovyanGFX& d, int x, int y, int l, int a, const char* texto, bool escolhida,
                   uint16_t cor_texto)
{
  const uint16_t fundo = escolhida ? TEMA_DESTAQUE_SUAVE : TEMA_FUNDO;
  d.fillRoundRect(x, y, l, a, a / 2, fundo);
  if (!escolhida) { d.drawRoundRect(x, y, l, a, a / 2, TEMA_LINHA); }
  tab5_escrever(d, texto, x + l / 2, y + a / 2, 22, false, escolhida ? TEMA_DESTAQUE : cor_texto, fundo,
                middle_center, l - 16);
}

static bool no_por_num(uint32_t num, mesh_no_t* out)
{
  const int n = tab5_mesh_num_nos();
  for (int i = 0; i < n; ++i) {
    if (tab5_mesh_no(i, out) && out->num == num) { return true; }
  }
  return false;
}

// ---------------------------------------------------------------------------
// A COLUNA DE CONVERSAS
// ---------------------------------------------------------------------------
// Uma kernel/lista de LINHAS de quatro tipos: o titulo "Canais", as conversas de
// canal e os canais ativos que ainda nao tem conversa ("+ canal N . abrir"), o
// titulo "Diretas" e as conversas diretas. A lista de linhas e montada a cada
// passada (conv_montar) e guardada em s_lin: o item desenha dela e o toque
// (conv_alvo_da_linha) le dela, entao os dois concordam sempre.
//
// Como na pagina Nos, guarda-se o que foi DESENHADO (s_conv_vista) e so a linha
// que mudou (nao lidas, previa, hora, selecao) e repintada; mudou a estrutura
// (linha entrou, saiu, mudou de tipo), a lista inteira.
static const int CONV_ITEM_A   = 72;   // altura do item: confortavel ao dedo
static const int CONV_PASSO    = 80;   // item + 4 px de respiro em cima e embaixo
static const int CONV_TITULO_A = 40;   // altura do titulo de grupo
static const int CONV_AVATAR_R = 24;
static const int CONV_LINHAS_MAX = MESH_MAX_CONVERSAS + MESH_MAX_CANAIS + 2;

enum { LIN_TITULO_CANAIS = 0, LIN_TITULO_DIRETAS, LIN_CONVERSA, LIN_CANAL_LIVRE };

typedef struct {
  uint8_t  tipo;         // LIN_*
  bool     canal;        // a conversa (ou o canal livre) e de canal
  bool     sel;          // e a conversa aberta
  uint8_t  idx;          // canal: o indice do canal
  uint32_t no;           // direta: o numero do no
  int      nao_lidas;
  char     nome[MESH_NOME_CONVERSA * 2];
  char     previa[96];   // "Fulano: texto" (canal), "texto" (direta) ou "canal N . abrir"
  char     hora[12];     // "HH:MM", "ontem" ou "dd/mm"
} conv_lin_t;

EXT_RAM_BSS_ATTR static conv_lin_t s_conv_novo[CONV_LINHAS_MAX];    // montada nesta passada
EXT_RAM_BSS_ATTR static conv_lin_t s_lin[CONV_LINHAS_MAX];          // a que a lista e o toque usam
EXT_RAM_BSS_ATTR static conv_lin_t s_conv_vista[CONV_LINHAS_MAX];   // a que esta na tela
static bool s_lin_pintada[CONV_LINHAS_MAX];
static int  s_n_lin = 0;

int conv_altura(int i, void*)
{
  const bool titulo = i >= 0 && i < s_n_lin
                   && (s_lin[i].tipo == LIN_TITULO_CANAIS || s_lin[i].tipo == LIN_TITULO_DIRETAS);
  return titulo ? CONV_TITULO_A : CONV_PASSO;
}

// A linha de uma conversa que o servico conhece (indice 'i' dele).
static void lin_conversa(conv_lin_t* l, int i, const mesh_conversa_t& c)
{
  memset(l, 0, sizeof(*l));
  l->tipo = LIN_CONVERSA;
  l->canal = c.canal;
  l->idx = c.idx;
  l->no = c.no;
  l->sel = (i == mesh_s_conv);
  l->nao_lidas = c.nao_lidas;
  tab5_emoji_preparar(c.nome, l->nome, sizeof(l->nome));
  conversa_quando_curto(c.ultima_em, l->hora, sizeof(l->hora));

  // Sem previa ainda (a carga do cartao nao chegou, ou nao ha cartao): a linha
  // fica vazia - nao se sabe se a conversa esta vazia.
  if (!c.ultima_texto[0]) { return; }
  // "Voce: texto" nas nossas; em canal, "Fulano: texto" (varias pessoas no mesmo
  // lugar); na direta, so o texto (o outro lado e a propria conversa).
  char texto[sizeof(c.ultima_texto) * 2], quem[MESH_NOME_CONVERSA * 2] = "";
  tab5_emoji_preparar(c.ultima_texto, texto, sizeof(texto));
  if (c.ultima_de == tab5_mesh_meu_numero()) {
    snprintf(quem, sizeof(quem), "%s", tr("Você"));
  } else if (c.canal) {
    char cru[MESH_NOME_CONVERSA];
    tab5_mesh_nome_exibicao(c.ultima_de, cru, sizeof(cru));
    tab5_emoji_preparar(cru, quem, sizeof(quem));
  }
  snprintf(l->previa, sizeof(l->previa), "%s%s%s", quem, quem[0] ? ": " : "", texto);
}

// A linha de um canal ativo que ainda nao tem conversa: tocar abre.
static void lin_canal_livre(conv_lin_t* l, uint8_t idx, const char* nome)
{
  memset(l, 0, sizeof(*l));
  l->tipo = LIN_CANAL_LIVRE;
  l->canal = true;
  l->idx = idx;
  tab5_emoji_preparar(nome, l->nome, sizeof(l->nome));
  snprintf(l->previa, sizeof(l->previa), tr("canal %u · abrir"), (unsigned)idx);
}

static void lin_titulo(conv_lin_t* l, uint8_t tipo)
{
  memset(l, 0, sizeof(*l));
  l->tipo = tipo;
}

// Monta as linhas em s_conv_novo: "Canais" (as conversas de canal e os canais
// ativos sem conversa, pelo indice do canal) e "Diretas" (na ordem do servico:
// a mais recente primeiro). Grupo sem nada nao ganha titulo. Devolve quantas.
static int conv_montar(void)
{
  typedef struct { uint8_t idx; int conv; char nome[MESH_NOME_CONVERSA]; } canal_t;   // conv -1 = sem conversa
  canal_t canais[MESH_MAX_CONVERSAS + MESH_MAX_CANAIS];
  int diretas[MESH_MAX_CONVERSAS];
  int nca = 0, nd = 0;

  const int nc = tab5_mesh_num_conversas();
  for (int i = 0; i < nc && i < MESH_MAX_CONVERSAS; ++i) {
    mesh_conversa_t c;
    if (!tab5_mesh_conversa(i, &c)) { continue; }
    if (c.canal) { canais[nca].idx = c.idx; canais[nca].conv = i; canais[nca].nome[0] = 0; ++nca; }
    else         { diretas[nd++] = i; }
  }
  const int nk = tab5_mesh_num_canais();
  for (int k = 0; k < nk && nca < MESH_MAX_CONVERSAS + MESH_MAX_CANAIS; ++k) {
    uint8_t idx; bool vis = false;
    canal_t& n = canais[nca];
    if (!tab5_mesh_canal(k, &idx, n.nome, sizeof(n.nome), &vis) || vis) { continue; }
    n.idx = idx; n.conv = -1; ++nca;
  }
  // Pelo indice do canal (insercao: sao poucos).
  for (int i = 1; i < nca; ++i) {
    const canal_t t = canais[i];
    int j = i;
    while (j > 0 && canais[j - 1].idx > t.idx) { canais[j] = canais[j - 1]; --j; }
    canais[j] = t;
  }

  int n = 0;
  if (nca) { lin_titulo(&s_conv_novo[n++], LIN_TITULO_CANAIS); }
  for (int k = 0; k < nca && n < CONV_LINHAS_MAX; ++k) {
    mesh_conversa_t c;
    if (canais[k].conv < 0)                                   { lin_canal_livre(&s_conv_novo[n++], canais[k].idx, canais[k].nome); }
    else if (tab5_mesh_conversa(canais[k].conv, &c))          { lin_conversa(&s_conv_novo[n++], canais[k].conv, c); }
  }
  if (nd && n < CONV_LINHAS_MAX) { lin_titulo(&s_conv_novo[n++], LIN_TITULO_DIRETAS); }
  for (int k = 0; k < nd && n < CONV_LINHAS_MAX; ++k) {
    mesh_conversa_t c;
    if (tab5_mesh_conversa(diretas[k], &c)) { lin_conversa(&s_conv_novo[n++], diretas[k], c); }
  }
  return n;
}

// O CIRCULO DE UMA CONVERSA (coluna e faixa de cima da conversa aberta). Canal:
// o glifo de difusao em TEMA_DESTAQUE sobre TEMA_SUPERFICIE_ALTA. Direta: o
// mesmo circulo da pagina Nos (cor do remetente e nome curto do no).
void avatar_conversa(lgfx::LovyanGFX& d, int cx, int cy, int r, bool canal, uint32_t no)
{
  if (canal) {
    d.fillCircle(cx, cy, r, TEMA_SUPERFICIE_ALTA);
    glifo(d, GL_DIFUSAO, cx, cy, r * 5 / 4, TEMA_DESTAQUE, TEMA_SUPERFICIE_ALTA);
    return;
  }
  mesh_no_t n;
  char longo[MESH_NOME_LONGO] = "", curto[12] = "", id[16];
  const bool achou = no_por_num(no, &n);
  if (achou) {
    nomes_do_no(n, longo, sizeof(longo), curto, sizeof(curto));
    if (n.id[0]) { snprintf(id, sizeof(id), "%s", n.id); }
    else         { snprintf(id, sizeof(id), "!%08lx", (unsigned long)no); }
  } else {
    char cru[16];
    if (tab5_mesh_nome_cache(no, cru, sizeof(cru))) { tab5_emoji_preparar(cru, curto, sizeof(curto)); }
    snprintf(id, sizeof(id), "!%08lx", (unsigned long)no);
  }
  circulo_no(d, cx, cy, r, no, curto, id, achou && no_so_mqtt(n));
}

// A SEGUNDA LINHA DA FAIXA DE CIMA da conversa aberta. Canal: "canal N" e, se o
// no ja contou quantos nos estao online (o mesmo numero da Malha), "X nos
// ouvindo". Direta: "direta", os saltos e ha quanto tempo o no foi visto, no que
// o no ja sabe.
void conv_subtitulo(const mesh_conversa_t& c, char* out, size_t n)
{
  if (c.canal) {
    mesh_saude_t s;
    tab5_mesh_saude(&s);
    if (s.nos_online > 0) {
      snprintf(out, n, s.nos_online == 1 ? tr("canal %u · %u nó ouvindo") : tr("canal %u · %u nós ouvindo"),
               (unsigned)c.idx, (unsigned)s.nos_online);
    } else {
      snprintf(out, n, tr("canal %u"), (unsigned)c.idx);
    }
    return;
  }
  snprintf(out, n, "%s", tr("direta"));
  mesh_no_t no;
  if (!no_por_num(c.no, &no)) { return; }
  auto mais = [&](const char* t) { const size_t k = strlen(out); snprintf(out + k, n - k, " · %s", t); };
  char t[32];
  if (no.via_mqtt)                                { mais("MQTT"); }
  else if (no.saltos == 0)                        { mais(tr("vizinho direto")); }
  else if (no.saltos != MESH_SALTOS_DESCONHECIDO) {
    snprintf(t, sizeof(t), no.saltos == 1 ? tr("%u salto") : tr("%u saltos"), (unsigned)no.saltos);
    mais(t);
  }
  if (no.idade_s >= 0 && no.idade_s < 90) { mais(tr("visto agora")); }
  else if (no.idade_s >= 0) {
    char idade[12];
    idade_texto(no.idade_s, idade, sizeof(idade));
    snprintf(t, sizeof(t), tr("visto há %s"), idade);
    mais(t);
  }
}

void conv_desenhar(lgfx::LovyanGFX& d, int i, int x, int y, int largura, void*)
{
  if (i < 0 || i >= s_n_lin) { return; }
  const conv_lin_t& l = s_lin[i];
  memcpy(&s_conv_vista[i], &l, sizeof(l));   // memcpy: o memcmp da passada seguinte compara tambem o recheio
  s_lin_pintada[i] = true;

  const uint16_t FUNDO = fundo_msg(d);
  d.fillRect(x, y, largura, conv_altura(i, nullptr), FUNDO);

  // O titulo do grupo: rotulo pequeno.
  if (l.tipo == LIN_TITULO_CANAIS || l.tipo == LIN_TITULO_DIRETAS) {
    tab5_escrever(d, l.tipo == LIN_TITULO_CANAIS ? tr("Canais") : tr("Diretas"), x + 16, y + CONV_TITULO_A - 16,
                  TEMA_LETRA_LEGENDA, false, TEMA_TEXTO_3, FUNDO, middle_left);
    return;
  }

  const int ix = x + 4, iw = largura - 8, iy = y + (CONV_PASSO - CONV_ITEM_A) / 2;
  const uint16_t fundo = l.sel ? TEMA_DESTAQUE_SUAVE : FUNDO;
  if (l.sel) { d.fillRoundRect(ix, iy, iw, CONV_ITEM_A, TEMA_RAIO_M, fundo); }
  const int cy = iy + CONV_ITEM_A / 2;
  const int acx = ix + 12 + CONV_AVATAR_R;

  if (l.tipo == LIN_CANAL_LIVRE) {
    // Canal ativo sem conversa: circulo tracejado com "+".
    for (int a = 0; a < 360; a += 30) { d.drawArc(acx, cy, CONV_AVATAR_R, CONV_AVATAR_R - 2, a, a + 18, TEMA_TEXTO_3); }
    tab5_escrever(d, "+", acx, cy, 32, false, TEMA_TEXTO_3, fundo, middle_center);
  } else {
    avatar_conversa(d, acx, cy, CONV_AVATAR_R, l.canal, l.no);
  }

  // A direita: a hora da ultima mensagem e, embaixo, as nao lidas.
  const int tx = acx + CONV_AVATAR_R + 12;
  const int fim = ix + iw - 12;
  const int hora_l = l.hora[0] ? texto_l(d, l.hora, TEMA_LETRA_LEGENDA) : 0;
  char nl[8] = "";
  int pil_l = 0;
  if (l.nao_lidas > 0) {
    if (l.nao_lidas > 99) { snprintf(nl, sizeof(nl), "99+"); }
    else                  { snprintf(nl, sizeof(nl), "%d", l.nao_lidas); }
    pil_l = texto_l(d, nl, 18, true) + 14;
    if (pil_l < 24) { pil_l = 24; }
  }
  if (hora_l) { tab5_escrever(d, l.hora, fim, cy - 14, TEMA_LETRA_LEGENDA, false, TEMA_TEXTO_3, fundo, middle_right); }
  if (pil_l) {
    const uint16_t cor = l.canal ? (uint16_t)TEMA_DESTAQUE : (uint16_t)TEMA_PERIGO;
    d.fillRoundRect(fim - pil_l, cy + 14 - 11, pil_l, 22, 11, cor);
    tab5_escrever(d, nl, fim - pil_l / 2, cy + 14, 18, true, l.canal ? TEMA_SOBRE_DESTAQUE : TEMA_TEXTO, cor, middle_center);
  }

  // Nome e, embaixo, o comeco da ultima mensagem (ou "canal N . abrir"). Cada um
  // corta com "..." onde a coluna acaba.
  const bool livre = (l.tipo == LIN_CANAL_LIVRE);
  tab5_escrever(d, l.nome, tx, cy - 14, 26, l.nao_lidas > 0, livre ? TEMA_TEXTO_2 : TEMA_TEXTO, fundo, middle_left,
                fim - tx - (hora_l ? hora_l + 8 : 0));
  tab5_escrever(d, l.previa, tx, cy + 14, 22, false, livre ? TEMA_TEXTO_3 : TEMA_TEXTO_2, fundo, middle_left,
                fim - tx - (pil_l ? pil_l + 8 : 0));
}

conv_alvo_t conv_alvo_da_linha(int linha, int* arg)
{
  if (linha < 0 || linha >= s_n_lin) { return CONV_NADA; }
  const conv_lin_t& l = s_lin[linha];
  if (l.tipo == LIN_CANAL_LIVRE) { *arg = l.idx; return CONV_ABRIR_CANAL; }
  if (l.tipo != LIN_CONVERSA)    { return CONV_NADA; }
  // Pela CHAVE: a ordem do servico pode ter mudado entre o desenho e o toque, e
  // o indice guardado abriria a conversa vizinha.
  *arg = tab5_mesh_conversa_indice(l.canal, l.idx, l.no);
  return *arg >= 0 ? CONV_ABRIR : CONV_NADA;
}

// A janela da coluna: por DENTRO da moldura (1px) e acima do teclado, que
// cobre a largura inteira quando aberto. O que o teclado cobre nao rola nem
// responde - a lista so conhece o que desenhou.
// A largura da coluna sai daqui e fica gravada em s_col_l: o toque a le (o
// mesmo numero que a moldura usou).
static area_t janela_conversas(const area_t& a)
{
  s_col_l = em_pe(a) ? a.largura - TRILHO_L : CONV_L;
  const int alt = a.altura - (conversa_teclado_aberto(&s_c) ? tecvirt_altura(a) : 0);
  return area_t{ a.x + TRILHO_L + 1, a.y + 1, s_col_l - 2, alt - 2 };
}

void desenhar_conversas(lgfx::LovyanGFX& d, const area_t& a)
{
  const uint16_t FUNDO = fundo_msg(d);
  const area_t j = janela_conversas(a);
  const int n = conv_montar();

  // MUDOU A ESTRUTURA (linha entrou, saiu ou mudou de tipo: altura e posicao
  // mudam) ou passada completa: a lista inteira. Senao, so as linhas ja
  // desenhadas cujo conteudo mudou (as nunca desenhadas a rolagem pinta quando
  // aparecerem: marca-las arrastaria as visiveis junto - a marca e um intervalo).
  bool estrutura = TUDO || n != s_l_conv.n || n != s_n_lin;
  for (int i = 0; i < n && !estrutura; ++i) {
    if (s_conv_novo[i].tipo != s_lin[i].tipo) { estrutura = true; }
  }
  memcpy(s_lin, s_conv_novo, sizeof(conv_lin_t) * n);
  s_n_lin = n;
  if (estrutura) {
    memset(s_lin_pintada, 0, sizeof(s_lin_pintada));
    lista_itens_mudaram(&s_l_conv, n);
  } else {
    for (int i = 0; i < n; ++i) {
      if (s_lin_pintada[i] && memcmp(&s_lin[i], &s_conv_vista[i], sizeof(conv_lin_t)) != 0) {
        lista_item_mudou(&s_l_conv, i);
      }
    }
  }
  const bool pintou = lista_desenhar(&s_l_conv, d, j, FUNDO, TUDO);

  // Lista vazia repintada (passada completa, ou a ultima conversa apagada):
  // o aviso vai por cima do fundo que a lista acabou de pintar.
  if (n == 0 && pintou) {
    tab5_escrever(d, tr("sem conversas"), j.x + 16, j.y + 24, TEMA_LETRA_LEGENDA, false, TEMA_TEXTO_2, FUNDO);
  }
  // Moldura FORA da janela da lista: nada que a lista pinte a alcanca, e
  // basta desenha-la na passada completa. No cinza da moldura do sistema.
  if (TUDO) { d.drawRect(a.x + TRILHO_L, a.y, s_col_l, j.altura + 2, SIS_BORDA); }
}

// ---------------------------------------------------------------------------
// A PAGINA NOS: lista (busca, filtros, linhas) e o cartao do no
// ---------------------------------------------------------------------------
// DEITADO: a lista na esquerda e o cartao do no escolhido (sem escolha, o
// nosso) na direita, sempre a vista. EM PE: so a lista; tocar num no abre o
// cartao POR CIMA, com VOLTAR (o mesmo vai-e-volta da Configurar).

// NO ESCOLHIDO NA LISTA: pelo NUMERO, nao pelo indice - a lista se reordena
// por "visto". 0 = nenhum.
uint32_t s_no_sel = 0;

static const int NOS_COL_PCT  = 58;    // % da largura (depois do trilho) da lista, deitado
static const int NOS_MARG     = TEMA_ESPACO_3;
static const int BUSCA_A      = 56;
static const int BUSCA_LIMPAR_L = 56;  // o "x", na ponta direita da caixa
static const int FILTRO_A     = 44;
static const int NOS_LINHA_A  = 64;    // altura de uma linha (alvo de toque confortavel)
static const int CARTAO_A_MAX = 660;   // em pe, o cartao nao estica pela tela de 1280
static const int BTN_A        = 56;

enum { F_TODOS = 0, F_FAVORITOS, F_AR, F_MQTT, F_TOTAL };
static const char* const FILTRO_NOME[F_TOTAL] = { N_("Todos"), N_("Favoritos"), N_("Pelo ar"), N_("MQTT") };
static int s_filtro = F_TODOS;
static int s_filtro_pintado = -1;      // o filtro que as pilulas mostram agora

// O no escolhido (ou, sem escolha, o nosso) e o que o cartao mostra.
uint32_t nos_no_do_cartao(void) { return s_no_sel ? s_no_sel : tab5_mesh_meu_numero(); }

// Em pe, com um no escolhido: o cartao cobre tudo (trilho incluido).
bool nos_cartao_na_frente(const area_t& a) { return em_pe(a) && s_no_sel != 0; }

// ONDE CADA COISA FICA. Desenho e toque usam esta conta (o toque a chama com a
// area na origem, como o trilho). 'x0' e onde a pagina comeca (depois do trilho,
// ou a borda quando o cartao esta na frente).
typedef struct {
  bool   tem_lista, tem_cartao;
  area_t lista;                // a coluna da lista: caixa, filtros e linhas
  area_t cartao;               // o cartao do no (a moldura, ja recuada)
  area_t busca;
  area_t filtro[F_TOTAL];
  int    y_lista;              // onde comecam as linhas, abaixo dos filtros
} geo_nos_t;

static geo_nos_t geo_nos(const area_t& a, int x0)
{
  geo_nos_t g = {};
  const int fim = a.x + a.largura;
  if (nos_cartao_na_frente(a)) {
    int h = a.altura - FRENTE_TOPO_A - NOS_MARG;
    if (h > CARTAO_A_MAX) { h = CARTAO_A_MAX; }
    g.tem_cartao = true;
    g.cartao = { a.x + NOS_MARG, a.y + FRENTE_TOPO_A, a.largura - 2 * NOS_MARG, h };
    return g;
  }
  const int lista_l = em_pe(a) ? fim - x0 : (fim - x0) * NOS_COL_PCT / 100;
  g.tem_lista = true;
  g.lista = { x0, a.y, lista_l, a.altura };
  if (!em_pe(a)) {
    g.tem_cartao = true;
    g.cartao = { x0 + lista_l + 4, a.y + NOS_MARG, fim - (x0 + lista_l + 4) - NOS_MARG, a.altura - 2 * NOS_MARG };
  }
  g.busca = { x0 + NOS_MARG, a.y + NOS_MARG, lista_l - 2 * NOS_MARG, BUSCA_A };
  const int fy = g.busca.y + BUSCA_A + TEMA_ESPACO_2;
  const int fl = (g.busca.largura - (F_TOTAL - 1) * TEMA_ESPACO_2) / F_TOTAL;
  for (int k = 0; k < F_TOTAL; ++k) {
    g.filtro[k] = { g.busca.x + k * (fl + TEMA_ESPACO_2), fy, fl, FILTRO_A };
  }
  g.y_lista = fy + FILTRO_A + TEMA_ESPACO_2;
  return g;
}

// Os dois botoes do cartao, na base dele: Favorito (esquerda) e Conversar.
static void botoes_cartao(const area_t& c, area_t* fav, area_t* conv)
{
  const int by = c.y + c.altura - CART_PAD - BTN_A;
  const int bl = (c.largura - 2 * CART_PAD - TEMA_ESPACO_3) / 2;
  *fav  = { c.x + CART_PAD, by, bl, BTN_A };
  *conv = { c.x + CART_PAD + bl + TEMA_ESPACO_3, by, bl, BTN_A };
}

// Favoritar e conversar valem para os outros nos, nao para o nosso.
static bool cartao_tem_botoes(void)
{
  const uint32_t n = nos_no_do_cartao();
  return n != 0 && n != tab5_mesh_meu_numero();
}

// QUAL ALVO ESTA SOB O DEDO (x, y na area do app). Nao rola nem age: quem chama
// decide. NOS_LISTA = nenhum dos alvos fixos; a lista que diz qual linha.
nos_alvo_t nos_alvo_em(const area_t& a, int x, int y, int* indice)
{
  const area_t o = { 0, 0, a.largura, a.altura };
  const bool frente = nos_cartao_na_frente(a);
  const geo_nos_t g = geo_nos(o, frente ? 0 : TRILHO_L);
  if (frente && y < FRENTE_TOPO_A) {
    return tab5_dentro(x, y, 16, FRENTE_VOLTAR_Y, FRENTE_VOLTAR_L, FRENTE_VOLTAR_A) ? NOS_VOLTAR : NOS_NADA;
  }
  if (g.tem_cartao && cartao_tem_botoes()) {
    area_t fav, conv;
    botoes_cartao(g.cartao, &fav, &conv);
    if (tab5_dentro(x, y, fav.x, fav.y, fav.largura, fav.altura))   { return NOS_FAVORITO; }
    if (tab5_dentro(x, y, conv.x, conv.y, conv.largura, conv.altura)) { return NOS_CONVERSAR; }
  }
  if (!g.tem_lista) { return NOS_NADA; }
  const area_t& b = g.busca;
  if (tab5_dentro(x, y, b.x, b.y, b.largura, b.altura)) {
    return (s_busca[0] && x >= b.x + b.largura - BUSCA_LIMPAR_L) ? NOS_BUSCA_LIMPAR : NOS_BUSCA;
  }
  for (int k = 0; k < F_TOTAL; ++k) {
    const area_t& f = g.filtro[k];
    if (tab5_dentro(x, y, f.x, f.y, f.largura, f.altura)) { *indice = k; return NOS_FILTRO; }
  }
  return NOS_LISTA;
}

// ---------------------------------------------------------------------------
// OS FILTROS E A LISTA VISIVEL
// ---------------------------------------------------------------------------
// A busca e a ordem sao do servico (tab5_mesh_no_busca). Os filtros so
// escolhem, entre os nos que a busca devolveu, quais aparecem: s_vis guarda o
// indice (da busca) de cada linha da lista. Refeito a cada passada de desenho;
// o toque le o que o ultimo desenho mostrou.
//   Favoritos: a mesma estrela da lista (no.favorito).
//   Pelo ar:   no.fixado ou tab5_mesh_no_pelo_ar - as cores da tabela antiga.
//   MQTT:      chegou pela internet e nunca foi ouvido pelo ar.
EXT_RAM_BSS_ATTR static uint16_t s_vis[MESH_MAX_NOS];
EXT_RAM_BSS_ATTR static uint32_t s_vis_num[MESH_MAX_NOS];   // o numero do no de cada linha
static int s_n_vis = 0;
static bool s_lista_refazer = false;   // busca ou filtro mudou: a lista volta ao topo e e remontada

static bool passa_filtro(const mesh_no_t& no)
{
  switch (s_filtro) {
    case F_FAVORITOS: return no.favorito;
    case F_AR:        return no_ar(no);
    case F_MQTT:      return no_so_mqtt(no);
    default:          return true;
  }
}

static void remontar_visiveis(void)
{
  s_n_vis = 0;
  const int n = tab5_mesh_num_nos_busca(s_busca);
  for (int i = 0; i < n && s_n_vis < MESH_MAX_NOS; ++i) {
    mesh_no_t no;
    if (tab5_mesh_no_busca(s_busca, i, &no) && passa_filtro(no)) {
      s_vis_num[s_n_vis] = no.num;
      s_vis[s_n_vis++] = (uint16_t)i;
    }
  }
}

// O NUMERO do no da linha i (o que o ultimo desenho mostrou); 0 = linha invalida.
// O toque usa este: reconsultar o servico pelo indice poderia dar outro no se a
// ordem mudou depois do desenho.
uint32_t no_num_da_lista(int i) { return (i >= 0 && i < s_n_vis) ? s_vis_num[i] : 0; }

// O no da linha i da lista (a que o ultimo desenho mostrou).
bool no_da_lista(int i, mesh_no_t* no)
{
  return i >= 0 && i < s_n_vis && tab5_mesh_no_busca(s_busca, s_vis[i], no);
}

void nos_filtro_definir(int k)
{
  if (k < 0 || k >= F_TOTAL || k == s_filtro) { return; }
  s_filtro = k;
  s_lista_refazer = true;
  sistema_pedir_redesenho();
}

// ---------------------------------------------------------------------------
// A LINHA DA LISTA
// ---------------------------------------------------------------------------
// Tudo o que uma linha mostra, em texto. Existe para NAO reescrever as linhas a
// cada segundo: guarda-se o que esta desenhado (s_linha_ant) e so a que mudou
// e redesenhada. Zerada antes de montar, para o memcmp comparar sem lixo.
typedef struct {
  uint32_t num;
  char     curto[8];
  char     nome[MESH_NOME_LONGO];
  char     id[16];
  char     hw[24];       // vazio = modelo desconhecido
  char     visto[8];
  char     dir[32];      // saltos, bateria ou sinal
  uint16_t cor_visto;
  bool     fav, meu, so_mqtt, sel, desenhada;
} linha_t;
EXT_RAM_BSS_ATTR static linha_t s_linha_ant[MESH_MAX_NOS];
static uint32_t s_no_destaque = 0;     // a linha em TEMA_DESTAQUE_SUAVE (a do cartao, deitado)

static void linha_montar(const mesh_no_t& no, linha_t* l)
{
  memset(l, 0, sizeof(*l));
  l->num = no.num;
  char longo[MESH_NOME_LONGO];
  nomes_do_no(no, longo, sizeof(longo), l->curto, sizeof(l->curto));
  snprintf(l->nome, sizeof(l->nome), "%s", longo[0] ? longo : tr("(sem nome)"));
  // O id vem do proprio radio; sem ele, a mesma conta que o Meshtastic faz.
  if (no.id[0]) { snprintf(l->id, sizeof(l->id), "%s", no.id); }
  else          { snprintf(l->id, sizeof(l->id), "!%08lx", (unsigned long)no.num); }
  const char* hw = mesh_hw_nome(no.hw);
  if (hw)           { snprintf(l->hw, sizeof(l->hw), "%s", hw); }
  else if (no.hw)   { snprintf(l->hw, sizeof(l->hw), tr("modelo %u"), (unsigned)no.hw); }
  idade_texto(no.idade_s, l->visto, sizeof(l->visto));
  l->cor_visto = idade_cor(no.idade_s);

  // Embaixo, a direita: "direto · SNR", "N saltos · bateria" ou "-". 101 = na
  // tomada; 0 = a telemetria dele ainda nao veio. Sem salto conhecido nao se
  // diz "direto": zero por falta de dado seria mentira.
  char bat[8] = "";
  if      (no.bateria > 100) { snprintf(bat, sizeof(bat), "AC"); }
  else if (no.bateria > 0)   { snprintf(bat, sizeof(bat), "%u%%", (unsigned)no.bateria); }
  if (no.via_mqtt) {
    snprintf(l->dir, sizeof(l->dir), "MQTT%s%s", bat[0] ? " · " : "", bat);
  } else if (no.saltos == 0) {
    if (no.snr > -128.0f) { snprintf(l->dir, sizeof(l->dir), tr("direto · %+.1f dB"), (double)no.snr); }
    else                  { snprintf(l->dir, sizeof(l->dir), "%s", tr("direto")); }
  } else if (no.saltos != MESH_SALTOS_DESCONHECIDO) {
    snprintf(l->dir, sizeof(l->dir), no.saltos == 1 ? tr("%u salto%s%s") : tr("%u saltos%s%s"),
             (unsigned)no.saltos, bat[0] ? " · " : "", bat);
  } else if (bat[0]) {
    snprintf(l->dir, sizeof(l->dir), "%s", bat);
  } else {
    snprintf(l->dir, sizeof(l->dir), "—");
  }
  l->fav = no.favorito;
  l->meu = (no.num == tab5_mesh_meu_numero());
  l->so_mqtt = no_so_mqtt(no);
  l->sel = (no.num == s_no_destaque);
  l->desenhada = true;
}

int nos_altura(int, void*) { return NOS_LINHA_A; }

// Uma linha da lista. Guarda o que escreveu (s_linha_ant): e a referencia com
// que desenhar_nos() decide, na passada seguinte, se a linha mudou.
void nos_desenhar(lgfx::LovyanGFX& d, int i, int x, int y, int largura, void*)
{
  mesh_no_t no;
  if (i >= MESH_MAX_NOS || !no_da_lista(i, &no)) { return; }
  linha_t l;
  linha_montar(no, &l);
  s_linha_ant[i] = l;

  const uint16_t fundo = l.sel ? TEMA_DESTAQUE_SUAVE : TEMA_FUNDO;
  d.fillRect(x, y, largura, NOS_LINHA_A, TEMA_FUNDO);
  if (l.sel) { d.fillRoundRect(x + TEMA_ESPACO_2, y + 4, largura - 2 * TEMA_ESPACO_2, NOS_LINHA_A - 8, TEMA_RAIO_M, fundo); }
  const int cy = y + NOS_LINHA_A / 2;
  if (l.fav) { estrela(d, x + 26, cy, 9, TEMA_ALERTA, true); }
  circulo_no(d, x + 68, cy, 22, l.num, l.curto, l.id, l.so_mqtt);

  // A direita: visto (colorido) e, embaixo, o enlace. A coluna tem a largura do
  // maior dos dois; o resto e dos nomes.
  const int dir_x = x + largura - 20;
  int dir_l = texto_l(d, l.dir, 22);
  const int vl = texto_l(d, l.visto, 24);
  if (vl > dir_l) { dir_l = vl; }
  const int tx = x + 100;
  const int max_l = dir_x - dir_l - 12 - tx;
  tab5_escrever(d, l.nome, tx, cy - 13, 28, l.meu, l.meu ? TEMA_DESTAQUE : TEMA_TEXTO, fundo, middle_left, max_l);
  // "!id · modelo": o modelo some se nao couber.
  char sub[sizeof(l.id) + sizeof(l.hw) + 4];
  snprintf(sub, sizeof(sub), "%s%s%s", l.id, l.hw[0] ? " · " : "", l.hw);
  if (texto_l(d, sub, 22) > max_l) { snprintf(sub, sizeof(sub), "%s", l.id); }
  tab5_escrever(d, sub, tx, cy + 14, 22, false, TEMA_TEXTO_2, fundo, middle_left, max_l);
  tab5_escrever(d, l.visto, dir_x, cy - 13, 24, false, l.cor_visto, fundo, middle_right, dir_l);
  tab5_escrever(d, l.dir, dir_x, cy + 14, 22, false, TEMA_TEXTO_2, fundo, middle_right, dir_l);
}

// ---------------------------------------------------------------------------
// AS PILULAS DOS FILTROS E A CAIXA DE PESQUISA
// ---------------------------------------------------------------------------
// (Os canais ativos moram na coluna da pagina Conversas.)

// A CAIXA DE PESQUISA. A lista mostra so os nos que batem com o texto, a cada
// letra - o filtro e do servico (tab5_mesh_no_busca). Toque na caixa abre o
// teclado virtual; o fisico digita direto nela. O "x" no fim limpa. So ASCII:
// a busca do servico ja ignora acento ("jose" acha "José").
char      s_busca[MESH_BUSCA_MAX] = "";
tecvirt_t s_kb_busca;
static char s_busca_assin[MESH_BUSCA_MAX + 32];

static void desenhar_filtros(lgfx::LovyanGFX& d, const geo_nos_t& g)
{
  for (int k = 0; k < F_TOTAL; ++k) {
    const area_t& f = g.filtro[k];
    pilula(d, f.x, f.y, f.largura, f.altura, tr(FILTRO_NOME[k]), k == s_filtro, TEMA_TEXTO_2);
  }
  s_filtro_pintado = s_filtro;
}

// O CONTEUDO DA CAIXA DE PESQUISA: o texto (com o cursor, se o teclado esta
// aberto) ou o convite, quantos nos aparecem e o "x". Pinta so quando algo
// disso muda - a cada letra, nao a cada segundo.
static void desenhar_busca(lgfx::LovyanGFX& d, const geo_nos_t& g)
{
  const area_t& b = g.busca;
  const bool kb = tecvirt_aberto(&s_kb_busca);
  const int total = tab5_mesh_num_nos();
  char assin[sizeof(s_busca_assin)];
  snprintf(assin, sizeof(assin), "%d|%d|%d|%d|%s", kb, s_n_vis, total, s_filtro, s_busca);
  if (strcmp(assin, s_busca_assin) == 0) { return; }
  snprintf(s_busca_assin, sizeof(s_busca_assin), "%s", assin);

  const uint16_t fundo = TEMA_SUPERFICIE_ALTA;
  d.fillRoundRect(b.x, b.y, b.largura, b.altura, b.altura / 2, fundo);
  d.drawRoundRect(b.x, b.y, b.largura, b.altura, b.altura / 2, kb ? TEMA_DESTAQUE : TEMA_LINHA);
  const int cy = b.y + b.altura / 2;

  // A contagem na direita, antes do "x": "12 de 87" com busca ou filtro, "87 nós" sem.
  char cont[24];
  if (s_busca[0] || s_filtro != F_TODOS) { snprintf(cont, sizeof(cont), tr("%d de %d"), s_n_vis, total); }
  else                                   { snprintf(cont, sizeof(cont), tr("%d nós"), total); }
  const int cont_l = texto_l(d, cont, 22);
  const int fim_txt = b.x + b.largura - BUSCA_LIMPAR_L - cont_l - 16;
  tab5_escrever(d, cont, fim_txt + 8, cy, 22, false,
                (s_busca[0] || s_filtro != F_TODOS) && s_n_vis == 0 ? TEMA_ALERTA : TEMA_TEXTO_3, fundo, middle_left);

  // O texto: o fim dele, se nao couber (e onde se esta digitando).
  const int max_l = fim_txt - (b.x + 24);
  if (s_busca[0] || kb) {
    char t[MESH_BUSCA_MAX + 2];
    snprintf(t, sizeof(t), "%s%s", s_busca, kb ? "_" : "");
    const char* ini = t;
    while (*ini && texto_l(d, ini, 26) > max_l) { ini += tab5_utf8_seguinte(ini, 0); }
    tab5_escrever(d, ini, b.x + 24, cy, 26, false, TEMA_TEXTO, fundo, middle_left);
  } else {
    tab5_escrever(d, tr("nome, curto ou !id"), b.x + 24, cy, 26, false, TEMA_TEXTO_3, fundo, middle_left, max_l);
  }
  if (s_busca[0]) {
    tab5_escrever(d, "x", b.x + b.largura - BUSCA_LIMPAR_L / 2, cy, 28, false, TEMA_TEXTO_2, fundo, middle_center);
  }
}

void busca_abrir_teclado(void)
{
  if (tecvirt_aberto(&s_kb_busca)) { return; }
  tecvirt_abrir(&s_kb_busca, TECVIRT_BUSCA);
  pintura_pedir(&s_p);
  sistema_pedir_redesenho_completo();   // a lista encolhe acima do teclado
}

void busca_fechar_teclado(void)
{
  if (!tecvirt_aberto(&s_kb_busca)) { return; }
  tecvirt_fechar(&s_kb_busca);
  pintura_pedir(&s_p);
  sistema_pedir_redesenho_completo();
}

void busca_limpar(void)
{
  if (!s_busca[0]) { return; }
  s_busca[0] = 0;
  s_lista_refazer = true;
  sistema_pedir_redesenho();
}

// Uma tecla (virtual ou fisica, ja como acao do tecvirt) na busca.
void busca_tecla(int ac)
{
  if (ac == TECVIRT_ENVIAR || ac == TECVIRT_FECHAR) { busca_fechar_teclado(); return; }
  char antes[sizeof(s_busca)];
  snprintf(antes, sizeof(antes), "%s", s_busca);
  tecvirt_editar(s_busca, sizeof(s_busca), ac);
  if (strcmp(antes, s_busca) != 0) { s_lista_refazer = true; sistema_pedir_redesenho(); }
}

// ---------------------------------------------------------------------------
// O CARTAO DO NO
// ---------------------------------------------------------------------------
EXT_RAM_BSS_ATTR static char s_det_assin[512];

// O cartao do no 'num' (0 = nenhum: o convite) dentro de 'c'. So repinta
// quando algum texto mudou: a pagina roda a 1 Hz. 'visivel_a' e a altura que
// o teclado deixa ver (o resto fica sob ele e nao pode ser pintado).
static void desenhar_cartao_no(lgfx::LovyanGFX& d, const area_t& c, uint32_t num, int visivel_a)
{
  mesh_no_t no = {};
  const bool achou = num && no_por_num(num, &no);
  const bool meu = (num != 0 && num == tab5_mesh_meu_numero());

  enum { R_MAC = 0, R_HW, R_SINAL, R_BAT, R_VISTO, R_POS, R_TOTAL };
  static const char* const ROT[R_TOTAL] = { N_("MAC"), N_("Modelo"), N_("Sinal"), N_("Bateria"), N_("Visto"), N_("Posição") };
  char val[R_TOTAL][64];
  char titulo[MESH_NOME_LONGO + 16] = "", curto[MESH_NOME_CURTO * 2] = "", linha2[64] = "", id[16] = "";
  for (int k = 0; k < R_TOTAL; ++k) { snprintf(val[k], sizeof(val[k]), "-"); }

  if (num && !achou) {
    tab5_mesh_nome_exibicao(num, titulo, sizeof(titulo));
    snprintf(id, sizeof(id), "!%08lx", (unsigned long)num);
    snprintf(linha2, sizeof(linha2), tr("%s · saiu da tabela ao vivo"), id);
  } else if (achou) {
    // Titulo: o longo; sem ele, a regra de exibicao (curto, ou o id).
    char longo[MESH_NOME_LONGO];
    nomes_do_no(no, longo, sizeof(longo), curto, sizeof(curto));
    if (longo[0]) { snprintf(titulo, sizeof(titulo), "%s", longo); }
    else          { tab5_mesh_nome_exibicao(no.num, titulo, sizeof(titulo)); }
    if (no.id[0]) { snprintf(id, sizeof(id), "%s", no.id); }
    else          { snprintf(id, sizeof(id), "!%08lx", (unsigned long)no.num); }
    snprintf(linha2, sizeof(linha2), "%s · nº %lu", id, (unsigned long)no.num);

    // O MAC so quando o no o mandou (User.macaddr). O id e derivado dos 4
    // ultimos bytes dele, mas completar os 2 primeiros seria inventar.
    if (no.tem_mac) {
      snprintf(val[R_MAC], sizeof(val[R_MAC]), "%02X:%02X:%02X:%02X:%02X:%02X",
               no.mac[0], no.mac[1], no.mac[2], no.mac[3], no.mac[4], no.mac[5]);
    }

    const char* hw = mesh_hw_nome(no.hw);
    if (no.hw == 0)  { snprintf(val[R_HW], sizeof(val[R_HW]), tr("não informado")); }
    else if (hw)     { snprintf(val[R_HW], sizeof(val[R_HW]), "%s", hw); }
    else             { snprintf(val[R_HW], sizeof(val[R_HW]), tr("modelo %u"), (unsigned)no.hw); }

    // Sinal e saltos na mesma linha: "SNR +5.0 dB · 2 saltos".
    char snr[32] = "", saltos[32] = "";
    if (no.snr > -128.0f) { snprintf(snr, sizeof(snr), tr("SNR %+.1f dB%s"), (double)no.snr, no.via_mqtt ? tr(" (do gateway)") : ""); }
    if (no.via_mqtt)                                { snprintf(saltos, sizeof(saltos), tr("pela internet (MQTT)")); }
    else if (no.saltos == 0)                        { snprintf(saltos, sizeof(saltos), tr("vizinho direto")); }
    else if (no.saltos != MESH_SALTOS_DESCONHECIDO) { snprintf(saltos, sizeof(saltos), no.saltos == 1 ? tr("%u salto") : tr("%u saltos"), (unsigned)no.saltos); }
    if (snr[0] || saltos[0]) {
      snprintf(val[R_SINAL], sizeof(val[R_SINAL]), "%s%s%s", snr, (snr[0] && saltos[0]) ? " · " : "", saltos);
    }

    char bat[32] = "";
    if (no.bateria > 100)    { snprintf(bat, sizeof(bat), tr("na tomada")); }
    else if (no.bateria > 0) { snprintf(bat, sizeof(bat), "%u %%", (unsigned)no.bateria); }
    if (no.tensao > 0.1f) {
      const size_t k = strlen(bat);
      snprintf(bat + k, sizeof(bat) - k, "%s%.2f V", k ? " · " : "", (double)no.tensao);
    }
    if (bat[0]) { snprintf(val[R_BAT], sizeof(val[R_BAT]), "%s", bat); }

    char idade[12];
    idade_texto(no.idade_s, idade, sizeof(idade));
    if (no.idade_s < 0)       { snprintf(val[R_VISTO], sizeof(val[R_VISTO]), tr("não ouvido nesta sessão")); }
    else if (no.idade_s < 90) { snprintf(val[R_VISTO], sizeof(val[R_VISTO]), tr("agora")); }
    else                      { snprintf(val[R_VISTO], sizeof(val[R_VISTO]), tr("há %s"), idade); }

    if (no.tem_pos) {
      const float lat = no.lat_i / 1e7f, lon = no.lon_i / 1e7f;
      float rlat, rlon; bool ref = false;
      const nmea_posicao_t fix = tab5_gps_posicao();
      if (fix.valida && fix.qualidade > 0) { rlat = (float)fix.lat; rlon = (float)fix.lon; ref = true; }
      else { ref = ajustes_casa(&rlat, &rlon); }
      if (ref && !meu) {
        float km; const char* dir;
        distancia_direcao(rlat, rlon, lat, lon, &km, &dir);
        snprintf(val[R_POS], sizeof(val[R_POS]), "%.5f, %.5f · %.1f km %s", (double)lat, (double)lon, (double)km, dir);
      } else {
        snprintf(val[R_POS], sizeof(val[R_POS]), "%.5f, %.5f", (double)lat, (double)lon);
      }
    }
  }
  const bool fav = achou ? no.favorito : (num != 0 && tab5_mesh_favorito(num));
  const bool so_mqtt = achou && no_so_mqtt(no);

  char assin[sizeof(s_det_assin)];
  snprintf(assin, sizeof(assin), "%lu|%s|%s|%s|%s|%d|%d|", (unsigned long)num, titulo, curto, id, linha2, (int)fav, (int)so_mqtt);
  for (int k = 0; k < R_TOTAL; ++k) {
    const size_t n = strlen(assin);
    snprintf(assin + n, sizeof(assin) - n, "%s|", val[k]);
  }
  if (!pintura_mudou_s(&s_p, s_det_assin, sizeof(s_det_assin), assin)) { return; }

  // Pinta so o que o teclado deixa ver.
  int32_t cx, cy, cl, ca;
  d.getClipRect(&cx, &cy, &cl, &ca);
  d.setClipRect(c.x, c.y, c.largura, c.altura < visivel_a ? c.altura : visivel_a);

  cartao(d, c.x, c.y, c.largura, c.altura);
  const int x = c.x + CART_PAD, l = c.largura - 2 * CART_PAD;
  if (!num) {
    tab5_escrever(d, tr("toque num nó para ver os detalhes"), c.x + c.largura / 2, c.y + c.altura / 2, 24, false,
                  TEMA_TEXTO_3, TEMA_SUPERFICIE, middle_center, l);
  } else {
    cabecalho_no(d, x, c.y + CART_PAD, l, num, curto, id, so_mqtt, titulo, linha2,
                 meu ? tr("este é o seu nó") : nullptr);
    int y = c.y + CART_PAD + HDR_A + TEMA_ESPACO_3;
    bool primeira = true;
    for (int k = 0; k < R_TOTAL; ++k) {
      if (k == R_MAC && !(achou && no.tem_mac)) { continue; }   // MAC so se o no mandou
      linha_valor(d, x, y, l, VAL_A, tr(ROT[k]), val[k], TEMA_TEXTO, !primeira);
      primeira = false;
      y += VAL_A;
    }
    if (cartao_tem_botoes()) {
      area_t bf, bc;
      botoes_cartao(c, &bf, &bc);
      // Favorito: estrela cheia em amarelo quando marcado; vazia e cinza quando nao.
      d.fillRoundRect(bf.x, bf.y, bf.largura, bf.altura, TEMA_RAIO_M, TEMA_SUPERFICIE_ALTA);
      estrela(d, bf.x + 36, bf.y + bf.altura / 2, 14, fav ? TEMA_ALERTA : TEMA_TEXTO_2, fav);
      tab5_escrever(d, fav ? tr("Favorito") : tr("Favoritar"), bf.x + 64, bf.y + bf.altura / 2, 26, false,
                    fav ? TEMA_ALERTA : TEMA_TEXTO, TEMA_SUPERFICIE_ALTA, middle_left, bf.largura - 76);
      d.fillRoundRect(bc.x, bc.y, bc.largura, bc.altura, TEMA_RAIO_M, TEMA_DESTAQUE);
      tab5_escrever(d, tr("Conversar"), bc.x + bc.largura / 2, bc.y + bc.altura / 2, 26, true,
                    TEMA_SOBRE_DESTAQUE, TEMA_DESTAQUE, middle_center, bc.largura - 16);
    }
  }
  d.setClipRect(cx, cy, cl, ca);
}

// ---------------------------------------------------------------------------
// DESENHAR A PAGINA
// ---------------------------------------------------------------------------
void desenhar_nos(lgfx::LovyanGFX& d, const area_t& a, int x0)
{
  const bool pe = em_pe(a);
  const geo_nos_t g = geo_nos(a, x0);
  s_no_destaque = pe ? 0 : nos_no_do_cartao();

  // EM PE, O CARTAO POR CIMA: a lista nao esta na tela (nao rola nem responde).
  if (nos_cartao_na_frente(a)) {
    lista_esconder(&s_l_nos);
    if (tecvirt_aberto(&s_kb_busca)) { tecvirt_fechar(&s_kb_busca); }
    if (TUDO) {
      tab5_tela_limpar(a.x, a.y, a.largura, a.altura, TEMA_FUNDO);
      kit_chevron_voltar(d, a.x + TEMA_MARGEM + 10, a.y + FRENTE_TOPO_A / 2, TEMA_DESTAQUE);
      tab5_escrever(d, tr("Detalhes do nó"), a.x + FRENTE_TEXTO_X, a.y + FRENTE_TOPO_A / 2,
                    TEMA_LETRA_SUBTITULO, true, TEMA_TEXTO, TEMA_FUNDO, middle_left);
    }
    desenhar_cartao_no(d, g.cartao, s_no_sel, a.y + a.altura - g.cartao.y);
    return;
  }

  if (TUDO) {
    tab5_tela_limpar(x0, a.y, a.x + a.largura - x0, a.altura, TEMA_FUNDO);
    s_busca_assin[0] = 0;   // a caixa foi (re)posta: o conteudo vem a seguir
    desenhar_filtros(d, g);
  } else if (s_filtro != s_filtro_pintado) {
    desenhar_filtros(d, g);
  }

  remontar_visiveis();
  desenhar_busca(d, g);

  // A lista abaixo dos filtros; com o teclado da busca aberto, termina em cima dele.
  const int kb_a = tecvirt_aberto(&s_kb_busca) ? tecvirt_altura(a) : 0;
  const int lista_y = g.y_lista;
  const area_t janela_nos = { g.lista.x, lista_y, g.lista.largura, a.y + a.altura - kb_a - lista_y };

  // O QUE MUDOU DE VALOR (a idade corre a cada segundo, o SNR muda com o
  // proximo pacote, a ordem muda quando alguem fala): compara com o que esta
  // escrito e marca SO essas linhas. Mudou a CONTAGEM: a lista inteira.
  const int n = s_n_vis;
  if (s_lista_refazer) { s_lista_refazer = false; lista_ao_inicio(&s_l_nos); lista_itens_mudaram(&s_l_nos, n); }
  else if (TUDO || n != s_l_nos.n) {
    lista_itens_mudaram(&s_l_nos, n);
  } else {
    for (int i = 0; i < n; ++i) {
      // Linha nunca desenhada (fora da janela): a rolagem a desenha quando
      // ela aparecer. Marca-la arrastaria as visiveis junto (a marca e um
      // intervalo).
      if (i < MESH_MAX_NOS && !s_linha_ant[i].desenhada) { continue; }
      mesh_no_t no;
      if (!no_da_lista(i, &no)) { continue; }
      linha_t nova;
      linha_montar(no, &nova);
      if (memcmp(&nova, &s_linha_ant[i], sizeof(nova)) != 0) { lista_item_mudou(&s_l_nos, i); }
    }
  }
  const bool pintou = lista_desenhar(&s_l_nos, d, janela_nos, TEMA_FUNDO, TUDO);
  if (n == 0 && (s_busca[0] || s_filtro != F_TODOS) && pintou) {
    tab5_escrever(d, tr("nenhum nó encontrado"), janela_nos.x + 24, janela_nos.y + 16, 24, false, TEMA_TEXTO_3, TEMA_FUNDO);
  }

  // O cartao do lado (deitado): o escolhido, ou o nosso. Sob o teclado nao pinta.
  if (g.tem_cartao) { desenhar_cartao_no(d, g.cartao, nos_no_do_cartao(), a.y + a.altura - kb_a - g.cartao.y); }

  if (tecvirt_aberto(&s_kb_busca)) {
    tecvirt_posicionar(&s_kb_busca, a);
    tecvirt_pintar(&s_kb_busca, d, TUDO);
  }
}

// ---------------------------------------------------------------------------
// A PAGINA MALHA
// ---------------------------------------------------------------------------
// Em cima, quatro cartoes grandes (deitado lado a lado; em pe, dois por linha):
// nos online, uso do canal, airtime TX e enlace. Embaixo, o trafego (esquerda)
// e o nosso no (direita; em pe, um embaixo do outro). Nada e tocavel.
static const int MALHA_TOPO_A  = 176;   // altura dos cartoes de cima
static const int MALHA_BASE_A  = 20 + 4 * 68 + 20 - 8;   // dos de baixo: 4 linhas de 68
static const int MALHA_LIN_A   = 68;

// COR DA BARRA: verde ate o primeiro limite, amarelo ate o segundo, vermelho a
// partir dai (limites exclusivos: "< 25" e verde).
static uint16_t cor_faixa(float v, float ate_sucesso, float ate_alerta)
{
  return v < ate_sucesso ? TEMA_SUCESSO : v < ate_alerta ? TEMA_ALERTA : TEMA_PERIGO;
}

// Barrinha de progresso: 'fracao' de 0 a 1 da largura 'l'.
static void barra_progresso(lgfx::LovyanGFX& d, int x, int y, int l, float fracao, uint16_t cor)
{
  d.fillRoundRect(x, y, l, 12, 6, TEMA_SUPERFICIE_ALTA);
  if (fracao <= 0.0f) { return; }
  if (fracao > 1.0f) { fracao = 1.0f; }
  const int w = (int)(l * fracao);
  d.fillRoundRect(x, y, w < 12 ? 12 : w, 12, 6, cor);
}

// Um cartao de cima: rotulo, valor grande, barra (se 'barra' >= 0) e legenda.
static void cartao_numero(lgfx::LovyanGFX& d, int x, int y, int l, const char* rotulo, const char* valor,
                          float barra, uint16_t cor_barra, const char* legenda, uint16_t cor_legenda)
{
  cartao(d, x, y, l, MALHA_TOPO_A);
  tab5_escrever(d, rotulo, x + CART_PAD, y + 16, 22, false, TEMA_TEXTO_2, TEMA_SUPERFICIE, top_left, l - 2 * CART_PAD);
  tab5_escrever(d, valor, x + CART_PAD, y + 48, 44, true, TEMA_TEXTO, TEMA_SUPERFICIE, top_left, l - 2 * CART_PAD);
  if (barra >= 0.0f) { barra_progresso(d, x + CART_PAD, y + 116, l - 2 * CART_PAD, barra, cor_barra); }
  if (legenda && legenda[0]) {
    tab5_escrever(d, legenda, x + CART_PAD, y + 138, 22, false, cor_legenda, TEMA_SUPERFICIE, top_left, l - 2 * CART_PAD);
  }
}

void desenhar_malha(lgfx::LovyanGFX& d, const area_t& a, int x0)
{
  if (TUDO) { tab5_tela_limpar(x0, a.y, a.x + a.largura - x0, a.altura, TEMA_FUNDO); }
  mesh_saude_t s; tab5_mesh_saude(&s);

  // GEOMETRIA (so desenho).
  const bool pe = em_pe(a);
  const int M = TEMA_ESPACO_4, G = TEMA_ESPACO_3;
  const int larg = a.x + a.largura - x0 - 2 * M;
  const int colunas = pe ? 2 : 4;
  const int cl = (larg - (colunas - 1) * G) / colunas;
  const int y_base = a.y + M + (pe ? 2 : 1) * (MALHA_TOPO_A + G);
  const int bl = pe ? larg : (larg - G) / 2;   // largura dos cartoes de baixo

  // "-" QUANDO NAO VEIO. Os numeros de saude so existem com o LocalStats /
  // DeviceMetrics do NOSSO no; no modo internet (sem no) ou antes da primeira
  // telemetria eles sao zero - e "0.0 %" de uso do canal e um valor plausivel,
  // que mentia "malha vazia" quando a verdade era "nao sei".
  const bool tem_uso = s.tem_local || s.tem_metricas;
  // Cada cartao tem a sua assinatura (os textos que mostra): so o que mudou e repintado.
  EXT_RAM_BSS_ATTR static char s_ant[6][320];
  char sig[320];
  auto mudou = [&](int k) { return pintura_mudou_s(&s_p, s_ant[k], sizeof(s_ant[k]), sig); };
  auto pos = [&](int k, int* x, int* y) {
    *x = x0 + M + (k % colunas) * (cl + G);
    *y = a.y + M + (k / colunas) * (MALHA_TOPO_A + G);
  };
  int x, y;
  char val[48], leg[48];

  // NOS ONLINE. Sem o LocalStats: contados aqui, com a mesma regra do
  // Meshtastic (ouvido nas ultimas 2 h) - e a legenda diz de onde veio.
  if (s.tem_local) {
    snprintf(val, sizeof(val), "%u", (unsigned)s.nos_online);
    snprintf(leg, sizeof(leg), tr("de %u · do rádio"), (unsigned)s.nos_total);
  } else {
    int on = 0;
    const int n = tab5_mesh_num_nos();
    for (int i = 0; i < n; ++i) {
      mesh_no_t no;
      if (tab5_mesh_no(i, &no) && no.idade_s >= 0 && no.idade_s <= 7200) { ++on; }
    }
    snprintf(val, sizeof(val), "%d", on);
    snprintf(leg, sizeof(leg), tr("de %d · últimas 2 h"), n);
  }
  snprintf(sig, sizeof(sig), "%s|%s", val, leg);
  if (mudou(0)) {
    pos(0, &x, &y);
    cartao_numero(d, x, y, cl, tr("Nós online"), val, -1.0f, 0, leg, TEMA_TEXTO_2);
  }

  // USO DO CANAL: barra de 0 a 100 %; verde abaixo de 25, amarelo abaixo de 50.
  if (tem_uso) { snprintf(val, sizeof(val), "%.1f %%", (double)s.uso_canal); }
  else         { snprintf(val, sizeof(val), "-"); }
  snprintf(sig, sizeof(sig), "%s", val);
  if (mudou(1)) {
    pos(1, &x, &y);
    cartao_numero(d, x, y, cl, tr("Uso do canal"), val, tem_uso ? s.uso_canal / 100.0f : 0.0f,
                  cor_faixa(s.uso_canal, 25.0f, 50.0f), nullptr, 0);
  }

  // AIRTIME TX: o Meshtastic limita o tempo no ar a 10 % por hora na maioria
  // das regioes, entao a barra vai de 0 ao limite (cheia = 10 %): verde abaixo
  // de 5, amarelo abaixo de 10, vermelho a partir de 10.
  if (tem_uso) { snprintf(val, sizeof(val), "%.2f %%", (double)s.airtime_tx); }
  else         { snprintf(val, sizeof(val), "-"); }
  snprintf(sig, sizeof(sig), "%s", val);
  if (mudou(2)) {
    pos(2, &x, &y);
    cartao_numero(d, x, y, cl, tr("Airtime TX"), val, tem_uso ? s.airtime_tx / 10.0f : 0.0f,
                  cor_faixa(s.airtime_tx, 5.0f, 10.0f), tr("limite de 10 % por hora"), TEMA_TEXTO_3);
  }

  // ENLACE COM A VIA: "no ar" sozinho nao dizia por onde.
  const uint8_t via = tab5_mesh_via();
  const char* nome_via = !tab5_mesh_servico_ativo() ? tr("Parado")
                       : via == AJUSTES_MESH_BLUETOOTH ? "Bluetooth"
                       : via == AJUSTES_MESH_INTERNET  ? tr("Internet")
                       : via == AJUSTES_MESH_USB       ? tr("USB-A") : tr("Grove");
  const bool no_ar_agora = tab5_mesh_no_ar();
  snprintf(sig, sizeof(sig), "%s|%d", nome_via, (int)no_ar_agora);
  if (mudou(3)) {
    pos(3, &x, &y);
    cartao_numero(d, x, y, cl, tr("Enlace"), nome_via, -1.0f, 0,
                  no_ar_agora ? tr("no ar") : tr("sem quadro"), no_ar_agora ? TEMA_SUCESSO : TEMA_PERIGO);
  }

  // TRAFEGO (esquerda). Os contadores de pacote so existem com o LocalStats
  // ("-" sem ele, como acima).
  char rec[48] = "-", ruins[48] = "-", viz[16], ultimo[24] = "-", bat_txt[24] = "-";
  if (s.tem_local) {
    snprintf(rec, sizeof(rec), "%lu / %lu", (unsigned long)s.pkt_rx, (unsigned long)s.pkt_tx);
    snprintf(ruins, sizeof(ruins), "%lu · %lu", (unsigned long)s.pkt_ruins, (unsigned long)s.pkt_repetidos);
  }
  const uint32_t meu_no = tab5_mesh_meu_numero();
  {
    int vizinhos = 0, mais_recente = -1, bat = -1;
    const int nn = tab5_mesh_num_nos();
    for (int i = 0; i < nn; ++i) {
      mesh_no_t no;
      if (!tab5_mesh_no(i, &no)) { continue; }
      if (meu_no && no.num == meu_no) { bat = no.bateria; continue; }
      if (no.idade_s < 0) { continue; }
      if (mais_recente < 0 || no.idade_s < mais_recente) { mais_recente = no.idade_s; }
      if (no.saltos == 0 && !no.via_mqtt && no.idade_s <= 7200) { ++vizinhos; }
    }
    snprintf(viz, sizeof(viz), "%d", vizinhos);
    if (mais_recente >= 0) {
      char t[8]; idade_texto(mais_recente, t, sizeof(t));
      snprintf(ultimo, sizeof(ultimo), tr("há %s"), t);
    }
    if (bat > 100)     { snprintf(bat_txt, sizeof(bat_txt), tr("na tomada")); }
    else if (bat >= 0) { snprintf(bat_txt, sizeof(bat_txt), "%d %%", bat); }
  }
  snprintf(sig, sizeof(sig), "%s|%s|%s|%s", rec, ruins, viz, ultimo);
  if (mudou(4)) {
    const int bx = x0 + M, by = y_base;
    cartao(d, bx, by, bl, MALHA_BASE_A);
    const char* rot[4] = { tr("Pacotes recebidos / enviados"), tr("Pacotes ruins · repetidos"),
                           tr("Vizinhos diretos (2 h)"), tr("Último nó ouvido") };
    const char* v[4] = { rec, ruins, viz, ultimo };
    for (int k = 0; k < 4; ++k) {
      linha_valor(d, bx + CART_PAD, by + 16 + k * MALHA_LIN_A, bl - 2 * CART_PAD, MALHA_LIN_A, rot[k], v[k],
                  TEMA_TEXTO, k > 0);
    }
  }

  // O NOSSO NO, pelo nome, com o id e o firmware, e o que e do nosso radio.
  char curto[MESH_NOME_CURTO * 2] = "", longo[MESH_NOME_LONGO] = "", up[32] = "-";
  tab5_mesh_nome_cache(meu_no, curto, sizeof(curto));
  tab5_mesh_nome_longo_cache(meu_no, longo, sizeof(longo));
  if (tem_uso) {
    snprintf(up, sizeof(up), "%lu h %lu min", (unsigned long)(s.uptime_s / 3600), (unsigned long)((s.uptime_s % 3600) / 60));
  }
  char id[16] = "", linha2[64];
  const char* nome = longo[0] ? longo : curto[0] ? curto : tr("ainda não apresentado");
  if (meu_no) {
    snprintf(id, sizeof(id), "!%08lx", (unsigned long)meu_no);
    snprintf(linha2, sizeof(linha2), tr("%s · firmware %s"), id, tab5_mesh_firmware()[0] ? tab5_mesh_firmware() : "-");
  } else {
    snprintf(linha2, sizeof(linha2), "-");
  }
  snprintf(sig, sizeof(sig), "%lu|%s|%s|%s|%s|%s", (unsigned long)meu_no, nome, curto, linha2, up, bat_txt);
  if (mudou(5)) {
    const int bx = pe ? x0 + M : x0 + M + bl + G;
    const int by = pe ? y_base + MALHA_BASE_A + G : y_base;
    cartao(d, bx, by, bl, MALHA_BASE_A);
    const int ix = bx + CART_PAD, il = bl - 2 * CART_PAD;
    cabecalho_no(d, ix, by + CART_PAD, il, meu_no, curto, id, false, nome, linha2, nullptr);
    const int ly = by + CART_PAD + HDR_A + TEMA_ESPACO_3;
    linha_valor(d, ix, ly, il, MALHA_LIN_A, tr("Ligado há"), up, TEMA_TEXTO, true);
    linha_valor(d, ix, ly + MALHA_LIN_A, il, MALHA_LIN_A, tr("Bateria"), bat_txt, TEMA_TEXTO, true);
  }
}
