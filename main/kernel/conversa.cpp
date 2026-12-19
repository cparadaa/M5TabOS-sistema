#include "conversa.hpp"
#include "teclado_virtual.hpp"
#include "tab5_ui.hpp"
#include "tab5_tela.hpp"
#include "tab5_teclado.hpp"
#include "tab5_hora.hpp"
#include "tab5_emoji.hpp"
#include "transferencia.h"
#include "tab5_unicode.hpp"
#include "idioma.h"
#include "tab5_tema.hpp"

#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <ctime>

// ---------------------------------------------------------------------------
// MEDIDAS - as do app Mesh, calibradas em hardware ao longo de setembro (ver
// os avisos de TAM_MSG/TAM_ESCRITA/LINHA_STEP em app_mesh/app_mesh.cpp). Os
// STEP sao pixels fixos que acompanham o tamanho da fonte: mexeu num, mexa no
// outro ("altura do glifo (tamanho*8) + ~4px de respiro").
// ---------------------------------------------------------------------------
static const float TAM_MSG     = 3.8f;
static const float TAM_NOME    = 2.415f;
static const float TAM_META    = 1.955f;
static const float TAM_ESCRITA = 3.2f;
static const int   LINHA_STEP  = 34;    // acompanha TAM_MSG
static const int   DIVISOR_A   = 52;    // acompanha TAM_DIVISOR (pilula de 42 px)
static const float TAM_DIVISOR = 2.4f;  // "HOJE": 1,7 era pequeno demais (pedido do usuario)
static const int   VAO_BALAO   = 8;
// A HORA EMBAIXO DO BALAO ("14:32"), do lado de quem falou. So quando a
// mensagem tem data de verdade - sem ela (relogio nao acertado) nao ha o que
// dizer, e a faixa nem existe.
static const float TAM_HORA    = 2.3f;  // 1,7 era pequeno demais (pedido do usuario)
static const int   HORA_A      = 28;    // acompanha TAM_HORA (glifo ~19 px + respiro)
static const int   ESCRITA_A   = 80;
static const int   ENV_L       = 110;   // botao de enviar + margem
static const int   MARCA_L     = 26;    // marca de envio, a esquerda do balao
static const int   CAP_MAX     = 256;
// ESTILO RODAPE (ver conversa_estilo_t): hora e marca de envio dentro do balao.
static const int   RODAPE_A    = 26;    // a linha do rodape dentro do balao (acompanha TAM_HORA)
static const int   RAIO_PONTA  = 4;     // o canto de baixo do lado de quem fala
static const float PCT_BALAO   = 0.65f; // largura maxima do balao (sem marca de fora, os dois lados iguais)
static const int   REENVIAR_TOQUE_A = 44;  // o toque em "reenviar": a faixa de baixo do balao
// RESPOSTA E REACAO. A pilula de reacoes fica embaixo do balao; a citacao, no topo dele.
static const float TAM_PILULA  = 3.0f;  // emoji nativo (24 px) pede linha de ~24 px
static const int   PILULA_VAO  = 4;     // respiro entre o balao e a pilula
static const int   CIT_VAO     = 6;     // respiro entre a citacao e o texto
static const int   CIT_BARRA   = 6;     // a barrinha vertical colorida
static const int   RESP_A      = 64;    // a faixa "Respondendo a" acima da barra de escrita
// A conversa sem limite: a faixa "N mensagens novas", o botao descer e quando avisar o app.
static const float TAM_FAIXA   = 2.4f;
static const int   FAIXA_A     = 56;    // a faixa "N mensagens novas" antes da primeira nao lida
static const int   DESCER_R    = 38;    // o botao redondo "descer" (raio)
static const int   DESCER_VAO  = 24;    // do botao ate a borda de baixo e da direita (a barra de rolagem fica a direita)
static const int   PONTA_ITENS = 15;    // perto de uma ponta da janela: os 15 primeiros ou ultimos itens
static const int   MENU_PAD    = 16;
static const int   MENU_EMO_A  = 96;    // a fileira de emojis (alvo de toque > 64 px)
static const int   MENU_BTN_A  = 80;    // a fileira dos botoes Responder/Copiar
static const int   MENU_N_EMOJI = 6;
static const char* const MENU_EMOJI[MENU_N_EMOJI] = {
  "\xF0\x9F\x91\x8D", "\xE2\x9D\xA4\xEF\xB8\x8F", "\xF0\x9F\x98\x82",
  "\xF0\x9F\x98\xAE", "\xF0\x9F\x98\xA2", "\xF0\x9F\x99\x8F",   // 👍 ❤️ 😂 😮 😢 🙏
};

struct conversa_balao_s {
  uint32_t assin;               // texto+nome+meta+lado+largura da ultima medida (ver medir)
  int16_t  bl, ba, altura, nome_a, meta_a, cit_a, pil_a, pil_l;
  uint16_t cor_nome, cor_meta, cor_cit;
  bool     minha, inicio_dia, reenviar;
  uint8_t  n_linhas, envio;
  uint32_t quando, id;
  uint32_t chave;                 // quem e a mensagem entre cargas (conversa_t.chave); 0 = nao sabe
  bool     faixa;                 // a faixa "N mensagens novas" vem antes deste balao
  char     nome[16];
  char     meta[24];
  char     cit_nome[16];          // a citacao (resposta); vazio = sem
  char     cit[64];
  char     reacoes[40];           // o texto da pilula; vazio = sem
  char     linhas[CONVERSA_MAX_LINHAS][CONVERSA_LINHA_BYTES];
};
typedef struct conversa_balao_s balao_t;

// Fundo da area de conversa: o da area do app (o sistema sabe qual e), para os
// baloes combinarem com o que esta embaixo mesmo em app ainda no preto.
static uint16_t fundo(lgfx::LovyanGFX&)               { return sistema_cor_fundo(); }
static bool rodape_dentro(const conversa_t* c) { return c->estilo == CONVERSA_ESTILO_RODAPE; }
// Balao meu em destaque suave; o dos outros numa superficie um degrau acima do fundo.
static uint16_t cor_balao(lgfx::LovyanGFX&, bool m)   { return m ? TEMA_DESTAQUE_SUAVE : TEMA_SUPERFICIE_ALTA; }

// ---------------------------------------------------------------------------
// QUEBRA DE LINHAS
// ---------------------------------------------------------------------------
int conversa_quebrar_linhas(lgfx::LovyanGFX& d, const char* txt, int largura_px,
                            char linhas[][CONVERSA_LINHA_BYTES], int max_linhas)
{
  int n = 0;
  char atual[CONVERSA_LINHA_BYTES] = "";
  const char* p = txt;
  while (*p && n < max_linhas) {
    // LINHA NOVA no texto (Shift+Enter, a tecla de nova linha): fecha a linha
    // aqui, mesmo vazia.
    if (*p == '\n') {
      snprintf(linhas[n++], CONVERSA_LINHA_BYTES, "%s", atual);
      atual[0] = 0;
      ++p;
      continue;
    }
    const char* fim = p;
    while (*fim && *fim != ' ' && *fim != '\n') { ++fim; }
    size_t tam = (size_t)(fim - p);
    // Palavra maior que o buffer de uma linha: entra so o que couber (sem
    // partir um caractere UTF-8), e o resto volta pelo loop como "a proxima
    // palavra" - nada e descartado.
    const bool cortada = tam >= CONVERSA_LINHA_BYTES;
    if (cortada) {
      tam = CONVERSA_LINHA_BYTES - 1;
      tam = (size_t)tab5_utf8_corte(p, (int)tam);
    }
    char palavra[CONVERSA_LINHA_BYTES];
    memcpy(palavra, p, tam);
    palavra[tam] = 0;

    // O LIMITE E A LARGURA, NUNCA O BUFFER. Antes o teste montava "atual +
    // palavra" num buffer do tamanho de uma linha: quando os BYTES acabavam
    // antes dos pixels (acento e emoji ocupam 2-4 bytes), o snprintf cortava,
    // o texto cortado "cabia", e o fim da palavra sumia - a linha terminava no
    // meio da tela e o resto nao aparecia em lugar nenhum. Agora o que nao
    // cabe no buffer simplesmente vai para a linha de baixo.
    const size_t usado = strlen(atual);
    const bool cabe_bytes = usado + (usado ? 1 : 0) + tam < CONVERSA_LINHA_BYTES;
    char teste[CONVERSA_LINHA_BYTES];
    if (cabe_bytes) {
      if (usado) { snprintf(teste, sizeof(teste), "%s %s", atual, palavra); }
      else       { snprintf(teste, sizeof(teste), "%s", palavra); }
    }

    if (!cortada && cabe_bytes && d.textWidth(teste) <= largura_px) {
      memcpy(atual, teste, strlen(teste) + 1);
      p = fim;
      while (*p == ' ') { ++p; }
    } else if (!atual[0]) {
      // Linha vazia e nem assim coube: corta por caractere (nunca no meio de
      // um UTF-8) e avanca SO o que entrou - o resto da palavra segue adiante.
      memcpy(atual, palavra, tam + 1);
      tab5_cortar_ao_caber(d, atual, largura_px);
      size_t consumido = strlen(atual);
      if (consumido == 0) {   // nem 1 caractere coube: avanca 1 mesmo assim (nunca trava)
        const unsigned char c0 = (unsigned char)palavra[0];
        consumido = ((c0 & 0xE0) == 0xC0) ? 2 : ((c0 & 0xF0) == 0xE0) ? 3 : ((c0 & 0xF8) == 0xF0) ? 4 : 1;
      }
      p += consumido;
    } else {
      snprintf(linhas[n++], CONVERSA_LINHA_BYTES, "%s", atual);
      atual[0] = 0;
    }
  }
  if (atual[0] && n < max_linhas) { snprintf(linhas[n++], CONVERSA_LINHA_BYTES, "%s", atual); }
  return n;
}

// ---------------------------------------------------------------------------
// DIVISOR DE DIA - "HOJE", "ONTEM", "DD/MM" (no fuso local)
// ---------------------------------------------------------------------------
static int dia_local(uint32_t epoch)
{
  struct tm t;
  tab5_hora_local(epoch, &t);
  return (t.tm_year + 1900) * 10000 + (t.tm_mon + 1) * 100 + t.tm_mday;
}

// 'baixa': "Hoje"/"Ontem" (estilo RODAPE) em vez de "HOJE"/"ONTEM".
static void formatar_dia(uint32_t epoch, char* out, size_t tam, bool baixa)
{
  if (const uint32_t agora = tab5_hora_epoch()) {
    if (dia_local(epoch) == dia_local(agora))          { snprintf(out, tam, baixa ? tr("Hoje") : tr("HOJE"));   return; }
    if (dia_local(epoch) == dia_local(agora - 86400u)) { snprintf(out, tam, baixa ? tr("Ontem") : tr("ONTEM")); return; }
  }
  struct tm t;
  tab5_hora_local(epoch, &t);
  snprintf(out, tam, "%02d/%02d", t.tm_mday, t.tm_mon + 1);
}

// Para LISTA de conversas: "HH:MM" hoje, "ontem" ou "dd/mm".
void conversa_quando_curto(uint32_t epoch, char* out, size_t tam)
{
  out[0] = 0;
  if (!tab5_hora_valida(epoch)) { return; }
  struct tm t;
  tab5_hora_local(epoch, &t);
  if (const uint32_t agora = tab5_hora_epoch()) {
    if (dia_local(epoch) == dia_local(agora))          { snprintf(out, tam, "%02d:%02d", t.tm_hour, t.tm_min); return; }
    if (dia_local(epoch) == dia_local(agora - 86400u)) { snprintf(out, tam, "%s", tr("ontem")); return; }
  }
  snprintf(out, tam, "%02d/%02d", t.tm_mday, t.tm_mon + 1);
}

static void desenhar_divisor(lgfx::LovyanGFX& d, int x0, int larg, int y, uint32_t epoch, bool rodape)
{
  char txt[16];
  formatar_dia(epoch, txt, sizeof(txt), rodape);
  tab5_texto(d, TAM_DIVISOR);
  if (rodape) {
    // Estilo RODAPE: o dia so como texto, centrado, sem pilula.
    d.fillRect(x0, y, larg, DIVISOR_A, fundo(d));
    d.setTextDatum(middle_center);
    d.setTextColor(TEMA_TEXTO_3, fundo(d));
    d.drawString(txt, x0 + larg / 2, y + DIVISOR_A / 2);
    d.setTextDatum(top_left);
    return;
  }
  const int pl = (int)d.textWidth(txt) + 32;
  const int pa = DIVISOR_A - 10;
  const uint16_t pilula = TEMA_SUPERFICIE_ALTA;
  d.fillRect(x0, y, larg, DIVISOR_A, fundo(d));
  d.fillRoundRect(x0 + (larg - pl) / 2, y + 5, pl, pa, pa / 2, pilula);
  d.setTextDatum(middle_center);
  d.setTextColor(TEMA_TEXTO_2, pilula);
  d.drawString(txt, x0 + larg / 2, y + DIVISOR_A / 2);
  d.setTextDatum(top_left);
}

// Marca de envio: tres pontos (saindo), visto (foi), X (falhou). No estilo
// CLASSICO fica ao lado do balao (fundo da area); no RODAPE, dentro dele (fundo
// = a cor do balao). 'bg' e o que ela limpa antes de desenhar.
static void marca_envio(lgfx::LovyanGFX& d, int cx, int cy, uint8_t envio, uint16_t bg)
{
  d.fillRect(cx - MARCA_L / 2, cy - 12, MARCA_L, 24, bg);
  if (envio == CONVERSA_ENVIO_PENDENTE) {
    for (int k = -1; k <= 1; ++k) { d.fillCircle(cx + k * 7, cy, 2, TEMA_TEXTO_3); }
  } else if (envio == CONVERSA_ENVIO_OK) {
    d.drawLine(cx - 8, cy, cx - 3, cy + 6, TEMA_SUCESSO);
    d.drawLine(cx - 8, cy + 1, cx - 3, cy + 7, TEMA_SUCESSO);
    d.drawLine(cx - 3, cy + 6, cx + 8, cy - 7, TEMA_SUCESSO);
    d.drawLine(cx - 3, cy + 7, cx + 8, cy - 6, TEMA_SUCESSO);
  } else if (envio == CONVERSA_ENVIO_OUVIDO) {
    // O mesmo visto, em cinza: saiu e a rede ouviu, mas quem devia
    // confirmar (o destinatario) ainda nao confirmou.
    d.drawLine(cx - 8, cy, cx - 3, cy + 6, TEMA_TEXTO_3);
    d.drawLine(cx - 8, cy + 1, cx - 3, cy + 7, TEMA_TEXTO_3);
    d.drawLine(cx - 3, cy + 6, cx + 8, cy - 7, TEMA_TEXTO_3);
    d.drawLine(cx - 3, cy + 7, cx + 8, cy - 6, TEMA_TEXTO_3);
  } else if (envio == CONVERSA_ENVIO_SEM_RESPOSTA) {
    // Cinza, circulo e "?": nao e falha, e nao saber.
    d.drawCircle(cx, cy, 9, TEMA_TEXTO_3);
    d.drawCircle(cx, cy, 8, TEMA_TEXTO_3);
    // Devolve a fonte de quem chamou (o rodape desenha a hora logo depois).
    const auto e = d.getTextStyle();
    const lgfx::IFont* fonte = d.getFont();
    d.setFont(tab5_fonte_suave(true, 16));
    d.setTextDatum(middle_center);
    d.setTextColor(TEMA_TEXTO_3);
    d.drawString("?", cx, cy + 1);
    d.setFont(fonte);
    d.setTextStyle(e);
  } else if (envio == CONVERSA_ENVIO_SEM_ECO) {
    // No ar, ninguem ecoou ainda: nao e falha. Os dois circulos com "~".
    d.drawCircle(cx, cy, 9, TEMA_TEXTO_3);
    d.drawCircle(cx, cy, 8, TEMA_TEXTO_3);
    // Devolve a fonte de quem chamou (o rodape desenha a hora logo depois).
    const auto e = d.getTextStyle();
    const lgfx::IFont* fonte = d.getFont();
    d.setFont(tab5_fonte_suave(true, 16));
    d.setTextDatum(middle_center);
    d.setTextColor(TEMA_TEXTO_3);
    d.drawString("~", cx, cy + 1);
    d.setFont(fonte);
    d.setTextStyle(e);
  } else if (envio == CONVERSA_ENVIO_FALHOU) {
    d.drawLine(cx - 6, cy - 6, cx + 6, cy + 6, TEMA_PERIGO);
    d.drawLine(cx - 6, cy + 6, cx + 6, cy - 6, TEMA_PERIGO);
    d.drawLine(cx - 5, cy - 6, cx + 7, cy + 6, TEMA_PERIGO);
    d.drawLine(cx - 5, cy + 6, cx + 7, cy - 6, TEMA_PERIGO);
  }
}

// ---------------------------------------------------------------------------
// MEDIR - uma vez por mudanca, nunca por frame
// ---------------------------------------------------------------------------
// So o que mudou e re-medido. Mensagem chegando ou confirmacao de entrega
// (que so troca a marca) re-media TODOS os baloes - ate 256, quebrando linha
// palavra a palavra - na tarefa de interface: se caia no meio da digitacao,
// aquele quadro atrasava e a tecla engasgava. Cada balao guarda a assinatura
// do que o define (texto, nome, meta, lado, largura); igual, so os campos
// baratos (marca, data) sao atualizados. Indice deslocado (historico que
// rolou) da assinatura diferente e e re-medido - nunca reaproveita errado.
//
// Devolve true quando a ESTRUTURA mudou (quantidade ou altura de algum balao):
// ai a lista inteira se reorganiza. Senao, so os baloes que mudaram (a marca
// de envio, tipicamente) sao anotados para repintar.
// O TAMANHO DA LETRA dos baloes (conversa_t.escala; 0 = 1). O passo de linha
// acompanha a fonte, como manda a regra das MEDIDAS acima.
static float esc(const conversa_t* c)        { return c->escala > 0 ? c->escala : 1.0f; }
static float tam_msg(const conversa_t* c)    { return TAM_MSG * esc(c); }
static float tam_nome(const conversa_t* c)   { return TAM_NOME * esc(c); }
static float tam_meta(const conversa_t* c)   { return TAM_META * esc(c); }
static int   linha_step(const conversa_t* c) { return (int)(LINHA_STEP * esc(c) + 0.5f); }

// A faixa da hora FORA do balao (estilo CLASSICO); no RODAPE a hora esta dentro.
static int hora_a(const conversa_t* c, const balao_t* b)
{
  return (!rodape_dentro(c) && tab5_hora_valida(b->quando)) ? HORA_A : 0;
}

// O texto do rodape (estilo RODAPE), sem a marca de envio: da mensagem recebida,
// "N saltos . HH:MM" (a 'meta' do app e a hora); da minha, a hora; da minha que
// falhou e pode ser reenviada, "falhou . reenviar" (so para medir a largura: as
// duas palavras sao desenhadas separadas, em cores diferentes - ver desenhar_rodape).
static void rodape_texto(const balao_t* b, char* out, size_t n)
{
  char hora[8] = "";
  if (tab5_hora_valida(b->quando)) {
    struct tm t;
    tab5_hora_local(b->quando, &t);
    snprintf(hora, sizeof(hora), "%02d:%02d", t.tm_hour, t.tm_min);
  }
  if (b->minha && b->reenviar) { snprintf(out, n, "%s · %s", tr("falhou"), tr("reenviar")); }
  else if (b->minha)           { snprintf(out, n, "%s", hora); }
  else                         { snprintf(out, n, "%s%s%s", b->meta, (b->meta[0] && hora[0]) ? " · " : "", hora); }
}

// A marca de envio ocupa lugar no rodape das minhas que NAO mostram o
// "reenviar" (sempre reservado: o balao nao muda de largura quando o ACK chega).
static bool rodape_tem_marca(const balao_t* b) { return b->minha && !b->reenviar; }

// Onde o balao fica no item, em x relativo ao inicio da area das mensagens.
// UMA conta, do desenho e do toque.
static int balao_x(const balao_t* b, int larg) { return b->minha ? larg - b->bl - 16 : 16; }

static uint32_t assinatura(const conversa_msg_t* m, int larg)
{
  uint32_t h = 2166136261u;   // FNV-1a
  auto mais = [&](const char* s) { for (; *s; ++s) { h = (h ^ (uint8_t)*s) * 16777619u; } h = (h ^ 0xFF) * 16777619u; };
  mais(m->texto); mais(m->nome); mais(m->meta);
  mais(m->citacao_nome); mais(m->citacao); mais(m->reacoes);
  h = (h ^ m->cor_citacao) * 16777619u;
  h = (h ^ (uint32_t)m->minha) * 16777619u;
  h = (h ^ (uint32_t)larg) * 16777619u;
  return h | 1u;   // 0 = nunca medido
}

// A JANELA ANDOU (conversa_ancorar): entraram itens no topo (ou sairam). Acha o item
// ancorado na lista nova e desloca o cache dos baloes por tanto, em vez de re-medir
// todos (200 baloes quebrando linha na tarefa de interface). Quem ficou sem par entra
// como nao medido (assin 0). true = o cache andou.
static bool deslocar_cache(conversa_t* c)
{
  if (!c->anc_ativa || !c->chave || !c->bal) { return false; }
  const int n_novo = c->contar ? c->contar(c->ctx) : 0;
  int novo = -1;
  for (int i = 0; i < n_novo && novo < 0; ++i) { if (c->chave(i, c->ctx) == c->anc_chave) { novo = i; } }
  if (novo < 0) { c->anc_ativa = false; return false; }   // a ancora saiu da janela: a tela fica onde esta
  const int desloc = novo - c->anc_i;
  if (desloc == 0) { return false; }
  if (desloc > 0) {
    const int mover = (c->n < c->cap - desloc) ? c->n : c->cap - desloc;   // o que cabe
    if (mover <= 0) { return false; }
    memmove(c->bal + desloc, c->bal, sizeof(balao_t) * (size_t)mover);
    for (int i = 0; i < desloc; ++i) { c->bal[i].assin = 0; }
    c->n = mover + desloc;
  } else if (-desloc < c->n) {
    memmove(c->bal, c->bal - desloc, sizeof(balao_t) * (size_t)(c->n + desloc));
    c->n += desloc;
  } else {
    return false;
  }
  return true;
}

static bool medir(conversa_t* c, lgfx::LovyanGFX& d, int larg)
{
  c->larg = larg;
  c->medir = false;
  const bool deslocou = deslocar_cache(c);
  const int n_antes = c->n;
  int n = c->contar ? c->contar(c->ctx) : 0;
  if (n > CAP_MAX) { n = CAP_MAX; }
  if (n > c->cap) {
    const int nova = ((n + 31) / 32) * 32;
    void* p = heap_caps_realloc(c->bal, sizeof(balao_t) * nova, MALLOC_CAP_SPIRAM);
    if (!p) { c->n = 0; return true; }
    c->bal = (balao_t*)p;
    c->cap = nova;
  }
  c->n = n;

  const auto estilo = d.getTextStyle();
  tab5_texto(d, tam_nome(c));
  const int alt_nome = d.fontHeight();
  tab5_texto(d, tam_meta(c));
  const int alt_meta = d.fontHeight();
  const int respiro = linha_step(c) / 4;
  const bool dentro = rodape_dentro(c);

  bool estrutura = (n != n_antes) || deslocou;
  int dia_ant = 0;
  static conversa_msg_t m;   // 300+ bytes: fora da stack da interface
  for (int i = 0; i < n; ++i) {
    balao_t* b = &c->bal[i];
    memset(&m, 0, sizeof(m));
    if (!c->ler(i, &m, c->ctx)) { m.texto[0] = 0; }
    const int16_t alt_antes = (i < n_antes) ? b->altura : -1;
    const bool reenv = dentro && m.reenviar && m.minha;
    if (i < n_antes && (b->envio != m.envio || b->quando != m.quando || b->reenviar != reenv
                    || b->cor_nome != m.cor_nome || b->cor_meta != m.cor_meta)) { lista_item_mudou(&c->lista, i); }
    b->envio = m.envio;
    b->quando = m.quando;
    b->id = m.id;
    b->chave = c->chave ? c->chave(i, c->ctx) : 0;
    b->faixa = c->novas_chave && b->chave == c->novas_chave;
    b->reenviar = reenv;
    b->cor_nome = m.cor_nome;
    b->cor_meta = m.cor_meta;
    // A escala tambem mede; e no estilo RODAPE o rodape (hora valida ou nao,
    // "reenviar" ou marca) muda a largura do balao.
    const int extra = dentro ? ((tab5_hora_valida(m.quando) ? 1 : 0) | (b->reenviar ? 2 : 0)) : 0;
    const uint32_t as = assinatura(&m, larg ^ ((int)(esc(c) * 100) << 16) ^ (extra << 28));
    if (i < n_antes && b->assin == as) {
      // Mesmo conteudo: medidas valem. So o divisor de dia, que depende do vizinho.
      b->inicio_dia = false;
      if (tab5_hora_valida(b->quando)) {
        const int dia = dia_local(b->quando);
        b->inicio_dia = (dia != dia_ant);
        dia_ant = dia;
      }
      b->altura = (int16_t)((b->inicio_dia ? DIVISOR_A : 0) + (b->faixa ? FAIXA_A : 0) + b->ba + b->pil_a + hora_a(c, b) + VAO_BALAO);
      if (b->altura != alt_antes) { estrutura = true; }
      continue;
    }
    if (i < n_antes) { lista_item_mudou(&c->lista, i); }
    b->assin = as;
    b->minha = m.minha;
    snprintf(b->nome, sizeof(b->nome), "%s", m.nome);
    snprintf(b->meta, sizeof(b->meta), "%s", m.meta);
    snprintf(b->cit_nome, sizeof(b->cit_nome), "%s", m.citacao_nome);
    tab5_emoji_preparar(m.citacao, b->cit, sizeof(b->cit));
    tab5_emoji_preparar(m.reacoes, b->reacoes, sizeof(b->reacoes));
    b->cor_cit = m.cor_citacao;
    const bool tem_cit = b->cit_nome[0] || b->cit[0];

    // Teto de largura. CLASSICO: 38% a minha (ao lado da marca), 60% a recebida.
    // RODAPE: a marca esta dentro do balao, os dois lados iguais.
    const int pct = (int)(larg * (dentro ? PCT_BALAO : (b->minha ? 0.38f : 0.60f)));
    const int reserva = dentro ? 0 : MARCA_L;
    const int teto = (pct < larg - 28 - reserva) ? pct : (larg - 28 - reserva);

    char txt[CONVERSA_TEXTO];
    tab5_emoji_preparar(m.texto, txt, sizeof(txt));
    tab5_texto(d, tam_msg(c));
    b->n_linhas = (uint8_t)conversa_quebrar_linhas(d, txt, teto - 24, b->linhas, CONVERSA_MAX_LINHAS);

    int bl = 24;
    for (int k = 0; k < b->n_linhas; ++k) {
      const int lw = (int)d.textWidth(b->linhas[k]) + 24;
      if (lw > bl) { bl = lw; }
    }
    if (b->nome[0]) {
      tab5_texto(d, tam_nome(c));
      const int lw = (int)d.textWidth(b->nome) + 24;
      if (lw > bl) { bl = lw; }
    }
    if (!dentro && b->meta[0]) {
      tab5_texto(d, tam_meta(c));
      const int lw = (int)d.textWidth(b->meta) + 24;
      if (lw > bl) { bl = lw; }
    }
    if (tem_cit) {
      // A citacao: margem 8 + barrinha + 8 de cada lado do texto.
      tab5_texto(d, tam_nome(c));
      int lw = (int)d.textWidth(b->cit_nome);
      tab5_texto(d, tam_meta(c));
      const int lt = (int)d.textWidth(b->cit);
      if (lt > lw) { lw = lt; }
      lw += 2 * 8 + CIT_BARRA + 8 + 8;
      if (lw > bl) { bl = lw; }
    }
    if (dentro) {
      // O rodape (texto e, nas minhas, o lugar da marca) tem que caber.
      char rod[64];
      rodape_texto(b, rod, sizeof(rod));
      tab5_texto(d, TAM_HORA);
      const int lw = (int)d.textWidth(rod) + (rodape_tem_marca(b) ? 4 + MARCA_L : 0) + 24;
      if (lw > bl) { bl = lw; }
    }
    if (bl > teto) { bl = teto; }

    // Citacao cortada para caber no balao (uma linha cada), e sua altura.
    b->cit_a = 0;
    if (tem_cit) {
      const int max_l = bl - (2 * 8 + CIT_BARRA + 8 + 8);
      tab5_texto(d, tam_nome(c));
      tab5_cortar_com_reticencias(d, b->cit_nome, sizeof(b->cit_nome), max_l);
      const int fn = d.fontHeight();
      tab5_texto(d, tam_meta(c));
      tab5_cortar_com_reticencias(d, b->cit, sizeof(b->cit), max_l);
      b->cit_a = (int16_t)(fn + d.fontHeight() + 12 + CIT_VAO);
    }
    // Pilula de reacoes: embaixo do balao, com o proprio vao.
    b->pil_a = 0; b->pil_l = 0;
    if (b->reacoes[0]) {
      tab5_texto(d, TAM_PILULA);
      b->pil_l = (int16_t)(d.textWidth(b->reacoes) + 24);
      b->pil_a = (int16_t)(d.fontHeight() + 12 + PILULA_VAO);
    }

    b->nome_a = b->nome[0] ? (int16_t)(alt_nome + respiro) : 0;
    b->meta_a = (!dentro && b->meta[0]) ? (int16_t)(alt_meta + respiro) : 0;
    b->bl = (int16_t)bl;
    b->ba = (int16_t)(24 + b->n_linhas * linha_step(c) + b->nome_a + b->meta_a + b->cit_a + (dentro ? RODAPE_A : 0));

    // Divisor antes da primeira mensagem de cada dia. Sem data (relogio nao
    // acertado quando ela chegou) nao abre dia - senao virava 31/12/1969.
    b->inicio_dia = false;
    if (tab5_hora_valida(b->quando)) {
      const int dia = dia_local(b->quando);
      b->inicio_dia = (dia != dia_ant);
      dia_ant = dia;
    }
    b->altura = (int16_t)((b->inicio_dia ? DIVISOR_A : 0) + (b->faixa ? FAIXA_A : 0) + b->ba + b->pil_a + hora_a(c, b) + VAO_BALAO);
    if (b->altura != alt_antes) { estrutura = true; }
  }
  d.setTextStyle(estilo);
  return estrutura;
}

static int balao_altura(int i, void* ctx)
{
  const conversa_t* c = (const conversa_t*)ctx;
  return (c->bal && i < c->n) ? c->bal[i].altura : 0;
}

// A FORMA do balao no estilo RODAPE: cantos arredondados e, no canto de baixo do
// lado de quem fala, a "ponta" - o mesmo canto com raio pequeno ('ponta').
static void balao_forma(lgfx::LovyanGFX& d, int x, int y, int l, int a, int raio, int ponta,
                        uint16_t cor, bool minha)
{
  d.fillRoundRect(x, y, l, a, raio, cor);
  d.fillRoundRect(minha ? x + l - raio : x, y + a - raio, raio, raio, ponta, cor);
}

// O RODAPE DENTRO DO BALAO (estilo RODAPE), alinhado a direita: o texto (ver
// rodape_texto) e, nas minhas, a marca de envio. Nas minhas que podem ser
// reenviadas, "falhou" em erro e "reenviar" sublinhado em destaque (o toque e
// conversa_tocar). 'bx' e 'y' sao o canto do balao.
static void desenhar_rodape(lgfx::LovyanGFX& d, const balao_t* b, int bx, int y, uint16_t cor)
{
  tab5_texto(d, TAM_HORA);
  d.setTextDatum(top_right);
  const int fh = d.fontHeight();
  const int ty = y + b->ba - 8 - fh;
  int fim = bx + b->bl - 12;   // onde o texto termina (a direita)
  if (b->minha && b->reenviar) {
    const char* acao = tr("reenviar");
    const int al = (int)d.textWidth(acao);
    d.setTextColor(TEMA_DESTAQUE, cor);
    d.drawString(acao, fim, ty);
    d.drawFastHLine(fim - al, ty + fh - 1, al, TEMA_DESTAQUE);
    char falhou[24];
    snprintf(falhou, sizeof(falhou), "%s · ", tr("falhou"));
    d.setTextColor(TEMA_PERIGO, cor);
    d.drawString(falhou, fim - al, ty);
  } else {
    if (rodape_tem_marca(b) && b->envio != CONVERSA_ENVIO_NADA) {
      marca_envio(d, fim - MARCA_L / 2, ty + fh / 2, b->envio, cor);
    }
    if (rodape_tem_marca(b)) { fim -= 4 + MARCA_L; }
    char rod[64];
    rodape_texto(b, rod, sizeof(rod));
    d.setTextColor(TEMA_TEXTO_3, cor);
    d.drawString(rod, fim, ty);
  }
  d.setTextDatum(top_left);
}

// A faixa "N mensagens novas": o texto no meio, com um fio de cada lado.
static void desenhar_faixa_novas(lgfx::LovyanGFX& d, int x0, int larg, int y, int n)
{
  char txt[48];
  if (n == 1) { snprintf(txt, sizeof(txt), "%s", tr("1 mensagem nova")); }
  else        { snprintf(txt, sizeof(txt), tr("%d mensagens novas"), n); }
  d.fillRect(x0, y, larg, FAIXA_A, fundo(d));
  const auto estilo = d.getTextStyle();
  tab5_texto(d, TAM_FAIXA);
  const int tl = (int)d.textWidth(txt);
  const int meio = y + FAIXA_A / 2;
  const int fio = (larg - tl) / 2 - 24;
  if (fio > 32) {
    d.drawFastHLine(x0 + 16, meio, fio - 16, TEMA_DESTAQUE);
    d.drawFastHLine(x0 + larg - fio, meio, fio - 16, TEMA_DESTAQUE);
  }
  d.setTextDatum(middle_center);
  d.setTextColor(TEMA_DESTAQUE, fundo(d));
  d.drawString(txt, x0 + larg / 2, meio);
  d.setTextStyle(estilo);
}

static void balao_desenhar(lgfx::LovyanGFX& d, int i, int x0, int y, int larg, void* ctx)
{
  const conversa_t* c = (const conversa_t*)ctx;
  if (!c->bal || i >= c->n) { return; }
  const balao_t* b = &c->bal[i];
  const auto estilo = d.getTextStyle();
  const bool dentro = rodape_dentro(c);

  if (b->inicio_dia) { desenhar_divisor(d, x0, larg, y, b->quando, dentro); y += DIVISOR_A; }
  if (b->faixa) { desenhar_faixa_novas(d, x0, larg, y, c->novas_n); y += FAIXA_A; }

  const int bx = x0 + balao_x(b, larg);
  const uint16_t cor = cor_balao(d, b->minha);
  // Balao alto leva o canto grande; o baixo (uma linha) o medio, para nao virar pilula.
  const int raio = (b->ba >= 4 * TEMA_RAIO_G) ? TEMA_RAIO_G : TEMA_RAIO_M;
  if (!dentro) {
    d.fillRoundRect(bx, y, b->bl, b->ba, raio, cor);
  } else if (b->reenviar) {
    // Falhou e da para reenviar: borda de erro (a forma em erro, e por cima a
    // do balao, 2 px menor).
    balao_forma(d, bx, y, b->bl, b->ba, raio, RAIO_PONTA, TEMA_PERIGO, b->minha);
    balao_forma(d, bx + 2, y + 2, b->bl - 4, b->ba - 4, raio - 2, RAIO_PONTA / 2, cor, b->minha);
  } else {
    balao_forma(d, bx, y, b->bl, b->ba, raio, RAIO_PONTA, cor, b->minha);
  }

  // Recorte no proprio balao (dentro do da faixa): um emoji no fim da linha
  // nao pinta o vao ate o proximo.
  int32_t cx, cy, cl, ca;
  d.getClipRect(&cx, &cy, &cl, &ca);
  const int rx0 = (bx > cx) ? bx : cx;
  const int ry0 = (y > cy) ? y : cy;
  const int rx1 = (bx + b->bl < cx + cl) ? (bx + b->bl) : (cx + cl);
  const int ry1 = (y + b->ba < cy + ca) ? (y + b->ba) : (cy + ca);
  if (rx1 > rx0 && ry1 > ry0) {
    d.setClipRect(rx0, ry0, rx1 - rx0, ry1 - ry0);
    d.setTextDatum(top_left);
    int cur = y + 14;
    if (b->nome[0]) {
      tab5_texto(d, tam_nome(c));
      d.setTextColor(b->cor_nome ? b->cor_nome : (uint16_t)TEMA_DESTAQUE, cor);
      d.drawString(b->nome, bx + 12, cur);
      cur += b->nome_a;
    }
    if (b->cit_a) {
      // Quadro mais escuro, barrinha da cor de quem foi citado, nome e trecho.
      const uint16_t cor_barra = b->cor_cit ? b->cor_cit : (uint16_t)TEMA_DESTAQUE;
      const int ch = b->cit_a - CIT_VAO;
      d.fillRoundRect(bx + 8, cur, b->bl - 16, ch, TEMA_RAIO_P, fundo(d));
      d.fillRect(bx + 8, cur + 2, CIT_BARRA, ch - 4, cor_barra);
      tab5_texto(d, tam_nome(c));
      d.setTextColor(cor_barra, fundo(d));
      d.drawString(b->cit_nome, bx + 8 + CIT_BARRA + 8, cur + 6);
      const int fn = d.fontHeight();
      tab5_texto(d, tam_meta(c));
      d.setTextColor(TEMA_TEXTO_2, fundo(d));
      d.drawString(b->cit, bx + 8 + CIT_BARRA + 8, cur + 6 + fn);
      cur += b->cit_a;
    }
    tab5_texto(d, tam_msg(c));
    d.setTextColor(TEMA_TEXTO, cor);
    for (int k = 0; k < b->n_linhas; ++k) { d.drawString(b->linhas[k], bx + 12, cur + k * linha_step(c)); }
    cur += b->n_linhas * linha_step(c) + linha_step(c) / 4;
    if (!dentro && b->meta[0]) {
      tab5_texto(d, tam_meta(c));
      d.setTextColor(b->cor_meta ? b->cor_meta : (uint16_t)TEMA_TEXTO_2, cor);
      d.drawString(b->meta, bx + 12, cur);
    }
    if (dentro) { desenhar_rodape(d, b, bx, y, cor); }
    d.setClipRect(cx, cy, cl, ca);
  }
  if (!dentro && b->minha) { marca_envio(d, bx - 8 - MARCA_L / 2, y + b->ba / 2, b->envio, fundo(d)); }

  if (b->pil_a) {
    // A pilula de reacoes, do lado de quem fala (a mesma conta do toque: pilula_x).
    const int py = y + b->ba;
    d.fillRect(x0, py, larg, b->pil_a, fundo(d));
    const int px = bx + (b->minha ? b->bl - b->pil_l - 8 : 8);
    const int ph = b->pil_a - PILULA_VAO;
    d.fillRoundRect(px, py + PILULA_VAO, b->pil_l, ph, ph / 2, TEMA_SUPERFICIE_ALTA);
    d.drawRoundRect(px, py + PILULA_VAO, b->pil_l, ph, ph / 2, TEMA_LINHA);
    tab5_texto(d, TAM_PILULA);
    d.setTextDatum(middle_left);
    d.setTextColor(TEMA_TEXTO, TEMA_SUPERFICIE_ALTA);
    d.drawString(b->reacoes, px + 12, py + PILULA_VAO + ph / 2);
    d.setTextDatum(top_left);
  }

  if (hora_a(c, b)) {
    struct tm t;
    tab5_hora_local(b->quando, &t);
    char hora[8];
    snprintf(hora, sizeof(hora), "%02d:%02d", t.tm_hour, t.tm_min);
    const int hy = y + b->ba + b->pil_a;
    d.fillRect(x0, hy, larg, HORA_A, fundo(d));
    tab5_texto(d, TAM_HORA);
    d.setTextColor(TEMA_TEXTO_3, fundo(d));
    d.setTextDatum(b->minha ? top_right : top_left);
    d.drawString(hora, b->minha ? bx + b->bl - 6 : bx + 6, hy + 3);
    d.setTextDatum(top_left);
  }
  d.setTextStyle(estilo);
}

// ---------------------------------------------------------------------------
// CICLO DE VIDA
// ---------------------------------------------------------------------------
void conversa_abrir(conversa_t* c, pintura_t* p, conversa_contar_t contar, conversa_ler_t ler,
                    conversa_enviar_t enviar, void* ctx)
{
  balao_t* bal = c->bal;   // o cache sobrevive a reabrir (mesmo app)
  const int cap = c->cap;
  memset(c, 0, sizeof(*c));
  c->bal = bal; c->cap = cap;
  c->contar = contar; c->ler = ler; c->enviar = enviar; c->ctx = ctx; c->p = p;
  c->medir = true;
  c->barra_base = c->barra_modo = c->barra_larg = c->barra_cursor = c->barra_topo = c->barra_env = -1;
  lista_definir(&c->lista, ROLAGEM_FIM, 0, balao_altura, balao_desenhar, c);
}

void conversa_fechar(conversa_t* c)
{
  if (c->bal) { heap_caps_free(c->bal); }
  c->bal = nullptr; c->cap = 0; c->n = 0;
  tecvirt_fechar(&c->kb);
}

void conversa_mudou(conversa_t* c) { c->medir = true; sistema_pedir_redesenho(); }

void conversa_escala(conversa_t* c, float escala)
{
  if (escala == c->escala) { return; }
  c->escala = escala;
  c->medir = true;   // a assinatura de cada balao leva a escala: todos re-medem
  if (c->p) { pintura_pedir(c->p); }
  sistema_pedir_redesenho_completo();
}

bool conversa_teclado_aberto(const conversa_t* c) { return tecvirt_aberto(&c->kb); }

void conversa_area_teclado(conversa_t* c, const area_t& ka) { c->tec = ka; }

// O retangulo do teclado: o que o app deu, ou o da propria conversa.
static const area_t& area_tec(const conversa_t* c) { return c->tec.largura > 0 ? c->tec : c->ret; }

// Reposiciona tudo (teclado abriu/fechou): passada completa, pelas duas vias
// que a regra da repintura exige (pintura do app + agenda do sistema).
static void pedir_completo(conversa_t* c)
{
  if (c->p) { pintura_pedir(c->p); }
  sistema_pedir_redesenho_completo();
}

static void fechar_teclado(conversa_t* c)
{
  if (!tecvirt_aberto(&c->kb)) { return; }
  tecvirt_fechar(&c->kb);
  pedir_completo(c);
}

void conversa_fechar_teclado(conversa_t* c) { fechar_teclado(c); }

void conversa_trocar(conversa_t* c)
{
  fechar_teclado(c);
  c->menu_aberto = false;
  c->resp_id = 0;   // a resposta e daquela conversa
  c->anc_ativa = false; c->novas_chave = 0; c->novas_ir = false; c->ponta_pedida = false;
  c->descer_sig = 0;
  c->medir = true;
  lista_ao_inicio(&c->lista);
  pedir_completo(c);
}

// ---------------------------------------------------------------------------
// A CONVERSA SEM LIMITE
// ---------------------------------------------------------------------------
void conversa_ancorar(conversa_t* c)
{
  c->anc_ativa = false;
  int dy = 0;
  const int i = lista_item_do_topo(&c->lista, &dy);
  if (!c->chave || !c->bal || i < 0 || i >= c->n || !c->bal[i].chave) { return; }
  c->anc_ativa = true;
  c->anc_i = i; c->anc_dy = dy; c->anc_chave = c->bal[i].chave;
}

void conversa_ponta_liberar(conversa_t* c) { c->ponta_pedida = false; }

void conversa_novas(conversa_t* c, uint32_t chave, int n)
{
  c->novas_chave = chave;
  c->novas_n = n;
  c->novas_ir = chave != 0;
  c->medir = true;
  sistema_pedir_redesenho();
}

void conversa_ao_fim(conversa_t* c)
{
  lista_ao_inicio(&c->lista);
  sistema_pedir_redesenho();
}

bool conversa_no_fim(const conversa_t* c) { return c->lista.rol.atual <= 0; }

// Depois de medir: poe a rolagem onde a ancora (a janela andou) ou a faixa de novas
// mandam. So com a lista ja desenhada uma vez (a conta usa a altura da janela).
static void posicionar(conversa_t* c)
{
  if (!c->bal || c->lista.janela_ant.altura <= 0 || !(c->anc_ativa || c->novas_ir)) { return; }
  const uint32_t chave = c->anc_ativa ? c->anc_chave : c->novas_chave;
  const int dy = c->anc_ativa ? c->anc_dy : 0;   // a faixa de novas vai ao topo da tela
  for (int i = 0; i < c->n; ++i) {
    if (c->bal[i].chave != chave) { continue; }
    lista_fixar_item(&c->lista, i, dy);
    break;
  }
  c->anc_ativa = false;
  c->novas_ir = false;
}

// O BOTAO DESCER: circulo com a seta para baixo e, se ha mensagens chegadas desde que
// saiu do fim, o contador numa pilula no canto de cima.
static void desenhar_botao_descer(const conversa_t* c, lgfx::LovyanGFX& d)
{
  const int cx = c->descer_cx, cy = c->descer_cy;
  d.fillCircle(cx, cy, DESCER_R, TEMA_SUPERFICIE_ALTA);
  d.drawCircle(cx, cy, DESCER_R, TEMA_LINHA);
  for (int k = -1; k <= 1; ++k) {   // a seta, com tres fios para ficar grossa
    d.drawLine(cx - 13, cy - 6 + k, cx, cy + 7 + k, TEMA_TEXTO);
    d.drawLine(cx + 13, cy - 6 + k, cx, cy + 7 + k, TEMA_TEXTO);
  }
  if (c->descer_n <= 0) { return; }
  char n[8];
  if (c->descer_n > 99) { snprintf(n, sizeof(n), "99+"); } else { snprintf(n, sizeof(n), "%d", c->descer_n); }
  const auto estilo = d.getTextStyle();
  tab5_texto(d, 2.4f);
  const int l = ((int)d.textWidth(n) + 20 > 40) ? (int)d.textWidth(n) + 20 : 40;
  const int bx = cx + DESCER_R - 10, by = cy - DESCER_R + 6;   // o centro da pilula
  d.fillRoundRect(bx - l / 2, by - 20, l, 40, 20, TEMA_DESTAQUE);
  d.setTextDatum(middle_center);
  d.setTextColor(TEMA_SOBRE_DESTAQUE, TEMA_DESTAQUE);
  d.drawString(n, bx, by);
  d.setTextStyle(estilo);
}

static bool no_botao_descer(const conversa_t* c, int xs, int ys)
{
  if (c->descer_sig <= 0) { return false; }
  const int dx = xs - c->descer_cx, dy = ys - c->descer_cy, r = DESCER_R + 10;   // um pouco de folga para o dedo
  return dx * dx + dy * dy <= r * r;
}

// ---------------------------------------------------------------------------
// EDICAO DO RASCUNHO - sempre no cursor, sempre em fronteira de caractere UTF-8
// ---------------------------------------------------------------------------
static int utf8_anterior(const char* s, int i) { return tab5_utf8_anterior(s, i); }
static int utf8_seguinte(const char* s, int i) { return tab5_utf8_seguinte(s, i); }

static void cursor_ajustar(conversa_t* c)
{
  const int n = (int)strlen(c->rascunho);
  if (c->cursor > n) { c->cursor = n; }
  if (c->cursor < 0) { c->cursor = 0; }
}

static void inserir(conversa_t* c, const char* t, size_t n)
{
  cursor_ajustar(c);
  const size_t len = strlen(c->rascunho);
  const size_t pedido = n;   // 't' tem EXATAMENTE n bytes - nao e uma string terminada
  size_t teto = sizeof(c->rascunho) - 1;
  if (c->limite > 0 && (size_t)c->limite < teto) { teto = (size_t)c->limite; }
  if (len >= teto) { return; }
  if (len + n > teto) { n = teto - len; }
  // Nunca corta no meio de um caractere: recua ate a fronteira. So olha
  // dentro dos 'pedido' bytes recebidos. Antes isto era strlen(t) - e a
  // tecla do teclado virtual chega como UM char solto na pilha, sem o zero
  // no fim: strlen lia o lixo depois dele, e quando o byte seguinte calhava
  // de parecer continuacao de UTF-8 (0x80-0xBF) a letra era descartada.
  // Dependia do que tinha sobrado na pilha - por isso "do nada".
  if (n < pedido) { n = (size_t)tab5_utf8_corte(t, (int)n); }
  if (!n) { return; }
  memmove(c->rascunho + c->cursor + n, c->rascunho + c->cursor, len - c->cursor + 1);
  memcpy(c->rascunho + c->cursor, t, n);
  c->cursor += (int)n;
}

static void apagar_antes(conversa_t* c)
{
  cursor_ajustar(c);
  if (!c->cursor) { return; }
  const int a = utf8_anterior(c->rascunho, c->cursor);
  memmove(c->rascunho + a, c->rascunho + c->cursor, strlen(c->rascunho) - c->cursor + 1);
  c->cursor = a;
}

static void enviar_rascunho(conversa_t* c)
{
  if (!c->rascunho[0] || !c->enviar) { return; }
  // Com a faixa "Respondendo a" armada, o envio sai como resposta a ela.
  const bool como_resposta = c->resp_id && c->enviar_resposta;
  if (como_resposta ? c->enviar_resposta(c->rascunho, c->resp_id, c->ctx) : c->enviar(c->rascunho, c->ctx)) {
    c->rascunho[0] = 0;
    c->cursor = 0;
    if (c->resp_id) { c->resp_id = 0; pedir_completo(c); }   // a faixa some e a lista cresce
    lista_ao_inicio(&c->lista);   // a mensagem nova aparece embaixo: vai ate ela
  }
  sistema_pedir_redesenho();
}

// ---------------------------------------------------------------------------
// QUEBRA DA BARRA DE ESCRITA, com deslocamentos
// ---------------------------------------------------------------------------
// Diferente de conversa_quebrar_linhas (que devolve textos e engole os
// espacos), esta devolve ONDE cada linha comeca no texto original: o toque no
// campo precisa transformar "x, y" em posicao de cursor, e o cursor precisa de
// um lugar exato mesmo entre espacos. As linhas particionam o texto - o
// espaco que sobra no fim de uma linha pertence a ela.
// ini[k] e o inicio da linha k; ini[n] = fim do texto. Devolve n (>= 1).
static int quebrar_offsets(lgfx::LovyanGFX& d, const char* s, int largura_px, int16_t* ini, int max)
{
  const int len = (int)strlen(s);
  int n = 0;
  int i = 0;
  ini[n++] = 0;
  while (i < len && n < max) {
    // Cresce a linha palavra a palavra; 'bom' = fim da ultima que coube.
    int bom = i;
    int j = i;
    for (;;) {
      int fim = j;
      while (s[fim] && s[fim] != ' ' && s[fim] != '\n') { ++fim; }
      int prox = fim;
      while (s[prox] == ' ') { ++prox; }
      if (fim == j && !s[fim]) { j = len; break; }
      char teste[CONVERSA_LINHA_BYTES];
      const int tam = fim - i;
      const bool cabe_bytes = tam < CONVERSA_LINHA_BYTES;
      bool cabe = false;
      if (cabe_bytes) {
        memcpy(teste, s + i, tam); teste[tam] = 0;
        cabe = (int)d.textWidth(teste) <= largura_px;
      }
      // A linha nova (o \n) termina a linha e fica nela.
      if (cabe && s[fim] == '\n') { bom = fim + 1; break; }
      if (cabe) { bom = prox; j = prox; if (!s[prox]) { break; } }
      else { break; }
    }
    if (bom == i) {
      // Nem a primeira palavra coube: corta por caractere.
      int e = i;
      char teste[CONVERSA_LINHA_BYTES];
      for (;;) {
        const int nx = utf8_seguinte(s, e);
        const int tam = nx - i;
        if (nx == e || tam >= CONVERSA_LINHA_BYTES) { break; }
        memcpy(teste, s + i, tam); teste[tam] = 0;
        if ((int)d.textWidth(teste) > largura_px && e > i) { break; }
        e = nx;
        if (!s[e]) { break; }
      }
      if (e == i) { e = utf8_seguinte(s, i); }   // nunca trava
      bom = e;
    }
    i = bom;
    if (i < len) { ini[n++] = (int16_t)i; }
  }
  // Texto terminando em \n: o cursor do fim fica numa linha nova, vazia.
  if (len > 0 && s[len - 1] == '\n' && n < max) { ini[n++] = (int16_t)len; }
  ini[n] = (int16_t)len;
  return n;
}

// ---------------------------------------------------------------------------
// DESENHO
// ---------------------------------------------------------------------------
// BOTAO DE ENVIAR: circulo com o aviao de papel (seta para a direita com o
// entalhe atras), como nos mensageiros de celular. Aceso so com rascunho: sem
// texto nao ha o que enviar, e o botao apagado diz isso antes do toque.
// Desenho por primitivas - a fonte do sistema nao tem o glifo.
static void botao_enviar(lgfx::LovyanGFX& d, int x, int y, int l, int a, uint16_t cor,
                         bool aceso, uint16_t fundo)
{
  tab5_tela_limpar(x, y, l, a, fundo);
  const int raio = (l < a ? l : a) / 2;
  const int cx = x + l / 2, cy = y + a / 2;
  d.fillCircle(cx, cy, raio, aceso ? cor : (uint16_t)TEMA_SUPERFICIE_ALTA);
  const uint16_t tinta = aceso ? (uint16_t)TEMA_SOBRE_DESTAQUE : (uint16_t)TEMA_TEXTO_3;
  // Proporcoes em fracao do raio; a ponta puxa o desenho 1/12 para a direita
  // para ele parecer centrado (o peso visual fica atras, no entalhe).
  const int ox = cx + raio / 12;
  const int px = ox + raio * 11 / 20;               // ponta
  const int tx = ox - raio * 10 / 20;               // cauda (as duas asas)
  const int ty = raio * 10 / 20;                    // meia altura das asas
  const int nx = ox - raio * 4 / 20;                // fundo do entalhe
  d.fillTriangle(px, cy, tx, cy - ty, nx, cy, tinta);
  d.fillTriangle(px, cy, nx, cy, tx, cy + ty, tinta);
}

// Onde comeca a barra de escrita (tela): sobe junto com o teclado aberto.
static int base_escrita(const conversa_t* c)
{
  return c->ret.y + c->ret.altura - ESCRITA_A - (tecvirt_aberto(&c->kb) ? tecvirt_altura(area_tec(c)) : 0);
}

// ---------------------------------------------------------------------------
// MENU DE SEGURAR E FAIXA "RESPONDENDO A"
// ---------------------------------------------------------------------------
// Onde fica o painel do menu (tela): centrado na janela das mensagens. O
// desenho e o toque usam a mesma conta. Sem escrever (sem no), so o Copiar.
struct menu_geo_t { int x, y, l, a, cel; bool emo, resp; };

static menu_geo_t menu_geo(const conversa_t* c)
{
  menu_geo_t g;
  g.emo  = c->reagir && c->pode_escrever;
  g.resp = c->enviar_resposta && c->pode_escrever;
  g.l = c->ret.largura - 32;
  if (g.l > 640) { g.l = 640; }
  g.cel = (g.l - 2 * MENU_PAD) / MENU_N_EMOJI;
  g.a = MENU_PAD + (g.emo ? MENU_EMO_A + MENU_PAD : 0) + MENU_BTN_A + MENU_PAD;
  const int janela = base_escrita(c) - c->ret.y - (c->resp_id ? RESP_A : 0);
  g.x = c->ret.x + (c->ret.largura - g.l) / 2;
  g.y = c->ret.y + (janela - g.a) / 2;
  return g;
}

// Os dois botoes da fileira de baixo (x, largura): Responder e Copiar, ou so Copiar.
static void menu_botoes(const menu_geo_t& g, int* rx, int* rl, int* cx, int* cl)
{
  const int util = g.l - 2 * MENU_PAD;
  if (g.resp) {
    *rl = (util - MENU_PAD) / 2; *rx = g.x + MENU_PAD;
    *cl = *rl;                   *cx = *rx + *rl + MENU_PAD;
  } else {
    *rl = 0; *rx = 0;
    *cl = util; *cx = g.x + MENU_PAD;
  }
}

static void desenhar_menu(const conversa_t* c, lgfx::LovyanGFX& d)
{
  const menu_geo_t g = menu_geo(c);
  const auto estilo = d.getTextStyle();
  d.fillRoundRect(g.x, g.y, g.l, g.a, TEMA_RAIO_G, TEMA_SUPERFICIE);
  d.drawRoundRect(g.x, g.y, g.l, g.a, TEMA_RAIO_G, TEMA_LINHA);
  int y = g.y + MENU_PAD;
  if (g.emo) {
    tab5_texto(d, 6.0f);   // linha de 48 px: o emoji sai no dobro do nativo
    d.setTextDatum(middle_center);
    d.setTextColor(TEMA_TEXTO, TEMA_SUPERFICIE);
    for (int k = 0; k < MENU_N_EMOJI; ++k) {
      d.drawString(MENU_EMOJI[k], g.x + MENU_PAD + k * g.cel + g.cel / 2, y + MENU_EMO_A / 2);
    }
    y += MENU_EMO_A + MENU_PAD;
  }
  int rx, rl, cx, cl;
  menu_botoes(g, &rx, &rl, &cx, &cl);
  tab5_texto(d, 3.2f);
  d.setTextDatum(middle_center);
  d.setTextColor(TEMA_TEXTO, TEMA_SUPERFICIE_ALTA);
  if (g.resp) {
    d.fillRoundRect(rx, y, rl, MENU_BTN_A, TEMA_RAIO_M, TEMA_SUPERFICIE_ALTA);
    d.drawString(tr("Responder"), rx + rl / 2, y + MENU_BTN_A / 2);
  }
  d.fillRoundRect(cx, y, cl, MENU_BTN_A, TEMA_RAIO_M, TEMA_SUPERFICIE_ALTA);
  d.drawString(tr("Copiar"), cx + cl / 2, y + MENU_BTN_A / 2);
  d.setTextStyle(estilo);
}

static void fechar_menu(conversa_t* c)
{
  c->menu_aberto = false;
  pedir_completo(c);   // apaga o painel
}

// O toque com o menu aberto: emoji reage, botoes agem, fora fecha. Qualquer
// acao fecha; toque na folga do painel nao faz nada.
static void menu_tocar(conversa_t* c, int xs, int ys)
{
  const menu_geo_t g = menu_geo(c);
  if (!tab5_dentro(xs, ys, g.x, g.y, g.l, g.a)) { fechar_menu(c); return; }

  const int y_emo = g.y + MENU_PAD;
  const int y_btn = y_emo + (g.emo ? MENU_EMO_A + MENU_PAD : 0);
  if (g.emo && ys >= y_emo && ys < y_emo + MENU_EMO_A) {
    const int k = (xs - g.x - MENU_PAD) / g.cel;
    if (xs >= g.x + MENU_PAD && k < MENU_N_EMOJI) {
      c->reagir(c->menu_id, MENU_EMOJI[k], c->ctx);
      fechar_menu(c);
    }
    return;
  }
  if (ys < y_btn || ys >= y_btn + MENU_BTN_A) { return; }

  int rx, rl, cx, cl;
  menu_botoes(g, &rx, &rl, &cx, &cl);
  if (g.resp && xs >= rx && xs < rx + rl) {
    c->resp_id = c->menu_id;
    snprintf(c->resp_autor, sizeof(c->resp_autor), "%s", c->menu_autor);
    snprintf(c->resp_trecho, sizeof(c->resp_trecho), "%s", c->menu_texto);
    for (char* p = c->resp_trecho; *p; ++p) { if (*p == '\n') { *p = ' '; } }
    fechar_menu(c);
  } else if (xs >= cx && xs < cx + cl) {
    transf_copiar(c->menu_texto);
    sistema_recado(tr("Copiado"));
    fechar_menu(c);
  }
}

// A faixa "Respondendo a <nome>: <trecho>" com o X de cancelar na ponta direita.
static void desenhar_faixa_resposta(const conversa_t* c, lgfx::LovyanGFX& d, int x, int y, int l)
{
  d.fillRect(x, y, l, RESP_A, TEMA_SUPERFICIE);
  d.fillRect(x, y, CIT_BARRA, RESP_A, TEMA_DESTAQUE);
  char t[CONVERSA_LINHA_BYTES];
  char preparado[sizeof(c->resp_trecho)];
  tab5_emoji_preparar(c->resp_trecho, preparado, sizeof(preparado));
  snprintf(t, sizeof(t), "%s %s: %s", tr("Respondendo a"), c->resp_autor, preparado);
  const auto estilo = d.getTextStyle();
  tab5_texto(d, 2.6f);
  tab5_cortar_com_reticencias(d, t, sizeof(t), l - 24 - RESP_A - 16);
  d.setTextDatum(middle_left);
  d.setTextColor(TEMA_TEXTO_2, TEMA_SUPERFICIE);
  d.drawString(t, x + 24, y + RESP_A / 2);
  d.setTextStyle(estilo);
  const int cx = x + l - RESP_A / 2 - 8, cy = y + RESP_A / 2;   // o X
  for (int k = -1; k <= 0; ++k) {
    d.drawLine(cx - 9 + k, cy - 9, cx + 9 + k, cy + 9, TEMA_TEXTO_2);
    d.drawLine(cx - 9 + k, cy + 9, cx + 9 + k, cy - 9, TEMA_TEXTO_2);
  }
}

void conversa_desenhar(conversa_t* c, lgfx::LovyanGFX& d, const area_t& r,
                       bool completo, bool pode_escrever, const char* motivo)
{
  c->ret = r;
  c->pode_escrever = pode_escrever;
  if (!pode_escrever) { fechar_teclado(c); }

  const int base = r.y + r.altura - ESCRITA_A - (tecvirt_aberto(&c->kb) ? tecvirt_altura(area_tec(c)) : 0);
  const uint16_t FUNDO = fundo(d);
  if (completo) { tab5_tela_limpar(r.x, r.y, r.largura, base - r.y, FUNDO); }

  if (c->medir || r.largura != c->larg) {
    if (medir(c, d, r.largura)) { lista_itens_mudaram(&c->lista, c->n); }
  }

  const int faixa = c->resp_id ? RESP_A : 0;   // "Respondendo a", logo acima da barra
  const area_t janela = { r.x, r.y, r.largura, base - r.y - faixa };
  posicionar(c);
  // O botao descer: so com o app pedindo (descer) e a janela com altura para ele. Ele e
  // pintado por cima da lista: no ar, a lista nao desloca pixels (sobreposto); e quando ele
  // muda (aparece, some, contador) a lista se repinta inteira, o que o apaga.
  const bool botao = c->descer && c->n > 0 && janela.altura > 4 * DESCER_R
                  && (c->descer_sempre || c->lista.rol.atual > janela.altura);
  const int  sig = botao ? 1 + (c->descer_n > 99 ? 99 : (c->descer_n < 0 ? 0 : c->descer_n)) : 0;
  const bool botao_mudou = (sig != c->descer_sig);
  c->descer_sig = sig;
  c->descer_cx = janela.x + janela.largura - 12 - DESCER_VAO - DESCER_R;
  c->descer_cy = janela.y + janela.altura - DESCER_VAO - DESCER_R;
  c->lista.sobreposto = botao;
  const bool pintou = lista_desenhar(&c->lista, d, janela, FUNDO, completo || botao_mudou);
  if (botao && (pintou || botao_mudou || completo)) { desenhar_botao_descer(c, d); }

  // Perto de uma ponta da janela: o app carrega mais (ou diz que nao ha).
  if (c->perto_da_ponta && !c->ponta_pedida) {
    int p = 0, u = 0;
    if (lista_visiveis(&c->lista, &p, &u)) {
      if (p < PONTA_ITENS && c->perto_da_ponta(-1, c->ctx)) { c->ponta_pedida = true; }
      else if (u >= c->n - PONTA_ITENS && c->perto_da_ponta(1, c->ctx)) { c->ponta_pedida = true; }
    }
  }
  if (faixa && completo) { desenhar_faixa_resposta(c, d, r.x, base - faixa, r.largura); }
  if (c->n == 0 && completo) {
    tab5_texto(d, 3.0f);
    d.setTextDatum(middle_center);
    d.setTextColor(TEMA_TEXTO_3, FUNDO);
    d.drawString(tr("nenhuma mensagem ainda"), r.x + r.largura / 2, r.y + (base - r.y) / 2);
    d.setTextDatum(top_left);
  }

  if (c->menu_aberto) { desenhar_menu(c, d); }   // por cima da lista, a cada passada

  // ---- barra de escrita: so repinta o que mudou ----------------------------
  const char* fonte = !pode_escrever ? (motivo ? motivo : "")
                    : c->rascunho[0] ? c->rascunho
                    // A dica diz a verdade do caso: com teclado encaixado o toque
                    // nao abre nada (nao rouba meia tela).
                    : (tab5_teclado_presente() ? tr("digite no teclado; ENTER envia") : tr("toque para escrever"));
  const int campo_l = r.largura - 24 - ENV_L;
  // Estilo RODAPE: o campo e uma pilula (raio = meia altura) e o texto entra mais
  // para dentro, longe da curva. CLASSICO: raio medio, texto a 12 px da borda.
  const bool pilula = rodape_dentro(c);
  const int  pad_campo = pilula ? 20 : 12;
  const int  raio_campo = pilula ? (ESCRITA_A - 12) / 2 : TEMA_RAIO_M;
  const bool eh_rascunho = pode_escrever && c->rascunho[0];
  c->disp = &d;
  cursor_ajustar(c);

  // A QUEBRA SO E REFEITA QUANDO O TEXTO OU A LARGURA MUDAM. Antes cada
  // passada re-quebrava e re-media o rascunho inteiro - e uma passada acontece
  // ao descer o dedo na tecla, ao soltar e a cada letra, ou seja, tres vezes
  // por letra digitada.
  const pintura_t* p = c->p;
  const bool m_txt  = pintura_mudou_s(p, c->barra_txt, sizeof(c->barra_txt), fonte);
  const bool m_larg = pintura_mudou_i(p, &c->barra_larg, campo_l);
  tab5_texto(d, TAM_ESCRITA);
  if (m_txt || m_larg) {
    c->bar_n = quebrar_offsets(d, fonte, campo_l - 2 * pad_campo, c->bar_ini, CONVERSA_MAX_LINHAS);
  }
  c->bar_rascunho = eh_rascunho;

  // Linha do cursor e janela de DUAS linhas que a contem. A janela so anda
  // quando o cursor sai dela - editar no meio do texto nao faz a barra pular.
  int lc = c->bar_n - 1;
  if (eh_rascunho) {
    lc = 0;
    while (lc + 1 < c->bar_n && c->bar_ini[lc + 1] <= c->cursor) { ++lc; }
  }
  int topo = c->bar_topo;
  if (!eh_rascunho) { topo = 0; }
  else if (lc < topo) { topo = lc; }
  else if (lc > topo + 1) { topo = lc - 1; }
  if (topo > c->bar_n - 2) { topo = c->bar_n - 2; }
  if (topo < 0) { topo = 0; }
  c->bar_topo = topo;
  const int nl = (c->bar_n - topo) > 2 ? 2 : (c->bar_n - topo);
  c->bar_nl = nl;

  const bool m1 = pintura_mudou_i(p, &c->barra_base, base);
  const bool m2 = pintura_mudou_i(p, &c->barra_modo, (int)pode_escrever);
  const bool m6 = pintura_mudou_i(p, &c->barra_cursor, eh_rascunho ? c->cursor : -1);
  const bool m7 = pintura_mudou_i(p, &c->barra_topo, topo);
  const bool m8 = pintura_mudou_i(p, &c->barra_env, eh_rascunho);
  if (m1 || m2 || m_txt || m_larg || m6 || m7 || m8 || completo) {
    // O botao de enviar so e refeito quando a barra se mexe ou quando o
    // rascunho passa de vazio a cheio (ou o contrario) - nao a cada letra.
    const bool tudo = m1 || m2 || completo;
    const bool env  = tudo || m8;
    if (tudo) { tab5_tela_limpar(r.x, base, r.largura, ESCRITA_A, FUNDO); }
    else      { tab5_tela_limpar(r.x, base, r.largura - ENV_L, ESCRITA_A, FUNDO); }
    d.fillRoundRect(r.x + 12, base + 6, campo_l, ESCRITA_A - 12, raio_campo, pode_escrever ? TEMA_SUPERFICIE_ALTA : FUNDO);
    d.drawRoundRect(r.x + 12, base + 6, campo_l, ESCRITA_A - 12, raio_campo, TEMA_LINHA);
    tab5_texto(d, TAM_ESCRITA);
    d.setTextDatum(top_left);
    d.setTextColor(pode_escrever ? (uint16_t)TEMA_TEXTO : (uint16_t)TEMA_TEXTO_3, pode_escrever ? (uint16_t)TEMA_SUPERFICIE_ALTA : FUNDO);
    // Linhas centradas no campo pela altura REAL da fonte (uma linha so fica
    // no meio; duas dividem o campo) - o passo fixo antigo deixava a segunda
    // encostada na borda de baixo.
    const int fa = d.fontHeight();
    const int passo = fa + 4;
    const int y0 = base + 6 + (ESCRITA_A - 12 - (nl * passo - 4)) / 2;
    c->bar_x0 = r.x + 12 + pad_campo;
    c->bar_y0 = y0;
    c->bar_passo = passo;
    char lin[CONVERSA_LINHA_BYTES];
    for (int k = 0; k < nl; ++k) {
      const int ini = c->bar_ini[topo + k], fim = c->bar_ini[topo + k + 1];
      int tam = fim - ini;
      if (tam >= CONVERSA_LINHA_BYTES) { tam = CONVERSA_LINHA_BYTES - 1; }
      while (tam > 0 && fonte[ini + tam - 1] == '\n') { --tam; }   // a linha nova nao se desenha
      memcpy(lin, fonte + ini, tam); lin[tam] = 0;
      d.drawString(lin, c->bar_x0, y0 + k * passo);
    }
    if (eh_rascunho) {
      const int k = lc - topo;
      const int ini = c->bar_ini[lc];
      char pre[CONVERSA_LINHA_BYTES];
      int tam = c->cursor - ini;
      if (tam >= CONVERSA_LINHA_BYTES) { tam = CONVERSA_LINHA_BYTES - 1; }
      if (tam < 0) { tam = 0; }
      memcpy(pre, fonte + ini, tam); pre[tam] = 0;
      int cx = c->bar_x0 + (int)d.textWidth(pre) + 2;
      if (cx > r.x + 12 + campo_l - 6) { cx = r.x + 12 + campo_l - 6; }
      d.fillRect(cx, y0 + k * passo, 3, fa, TEMA_DESTAQUE);
    }
    // Sem botao de enviar quando nao da para enviar: um botao que nao funciona e pior que
    // a ausencia dele.
    if (pode_escrever && env) {
      botao_enviar(d, r.x + r.largura - ENV_L, base + 6, ENV_L - 14, ESCRITA_A - 12,
                   c->cor_enviar ? c->cor_enviar : (uint16_t)TEMA_DESTAQUE, eh_rascunho, FUNDO);
    }
  }

  // ---- teclado virtual (do sistema: ele sabe o que repintar) ---------------
  tecvirt_posicionar(&c->kb, area_tec(c));
  tecvirt_pintar(&c->kb, d, completo);
}

// ---------------------------------------------------------------------------
// TECLAS
// ---------------------------------------------------------------------------
// O teclado olha o texto antes do cursor para armar a maiuscula de inicio de
// frase: chamado sempre que o texto ou o cursor mudam com ele aberto.
static void contexto(conversa_t* c) { tecvirt_contexto(&c->kb, c->rascunho, c->cursor); }

static void aplicar_tecla(conversa_t* c, int acao)
{
  if (acao > 0) {
    char u[4];   // codepoint ja com o shift (o teclado aplica)
    inserir(c, u, (size_t)tecvirt_utf8(acao, u));
    contexto(c);
    sistema_pedir_redesenho();
    return;
  }
  if (acao == TECVIRT_APAGAR) { apagar_antes(c); contexto(c); sistema_pedir_redesenho(); return; }
  // A tecla de acao e NOVA LINHA, como no WhatsApp: quem envia e o botao da barra.
  if (acao == TECVIRT_LINHA)  { inserir(c, "\n", 1); contexto(c); sistema_pedir_redesenho(); return; }
  if (acao == TECVIRT_ENVIAR) { enviar_rascunho(c); }
  if (acao == TECVIRT_ENVIAR || acao == TECVIRT_FECHAR) { fechar_teclado(c); }
}

// O toque em coordenadas de TELA, e relativo ao retangulo (o que o teclado usa).
static void para_tela(int x, int y, int* xs, int* ys)
{
  const area_t a = sistema_area();
  *xs = a.x + x;
  *ys = a.y + y;
}

// COLAR: o texto da area de transferencia entra no cursor. A quebra de linha
// fica (a conversa tem linhas); tabulacao e os outros controles viram espaco.
static void colar(conversa_t* c)
{
  char t[CONVERSA_TEXTO];
  const size_t n = transf_colar(t, sizeof(t));
  if (!n) { return; }
  for (size_t i = 0; i < n; ++i) { if ((unsigned char)t[i] < 0x20 && t[i] != '\n') { t[i] = ' '; } }
  inserir(c, t, n);
  contexto(c);
  sistema_recado(tr("Colado"));
  sistema_pedir_redesenho();
}

// SEGURAR: num balao copia o texto da mensagem; na barra de escrita, cola.
static void segurar(conversa_t* c, int x, int y)
{
  int xs, ys;
  para_tela(x, y, &xs, &ys);
  if (tecvirt_contem(&c->kb, xs, ys) || no_botao_descer(c, xs, ys)) { return; }
  sistema_consumir_toque();
  if (ys >= base_escrita(c)) {
    if (c->pode_escrever) { colar(c); }
    return;
  }
  static conversa_msg_t m;   // so a tarefa de interface
  const int i = lista_item_em(&c->lista, x, y, nullptr);
  if (i >= 0 && c->ler(i, &m, c->ctx) && m.texto[0]) {
    if (c->reagir || c->enviar_resposta) {
      // Abre o menu (a copia fica la, como botao). Guarda o que ele precisa: a
      // lista pode andar enquanto ele esta aberto.
      c->menu_aberto = true;
      c->menu_id = m.id;
      snprintf(c->menu_texto, sizeof(c->menu_texto), "%s", m.texto);
      snprintf(c->menu_autor, sizeof(c->menu_autor), "%s", m.autor);
      sistema_pedir_redesenho();
      return;
    }
    transf_copiar(m.texto);
    sistema_recado(tr("Copiado"));
  }
}

// O teclado (dedos, retorno da tecla, soltura) e do sistema: aqui so se
// aplicam as teclas que ele confirmou nesta amostra.
void conversa_tocar_nivel(conversa_t* c, int x, int y, bool pressionado)
{
  int acoes[8];
  const int n = tecvirt_nivel(&c->kb, acoes, 8);
  for (int i = 0; i < n && tecvirt_aberto(&c->kb); ++i) { aplicar_tecla(c, acoes[i]); }
  if (!c->menu_aberto && toque_longo(&c->lp, x, y, pressionado)) { segurar(c, x, y); }

  // Rolagem dos baloes (a janela da lista ja termina acima da barra e do teclado);
  // com o menu aberto a lista fica parada.
  if (!c->menu_aberto && lista_arrastar(&c->lista, x, y, pressionado)) { sistema_pedir_redesenho(); }
}

// TOQUE NO TEXTO: leva o cursor para o caractere mais proximo do dedo, sem
// apagar nada. Usa as posicoes da ULTIMA pintura da barra (bar_x0/bar_y0/
// bar_passo e as linhas visiveis) e mede com a mesma fonte dela.
static void cursor_no_toque(conversa_t* c, int xs, int ys)
{
  if (!c->bar_rascunho || !c->disp || c->bar_nl <= 0 || c->bar_passo <= 0) { return; }
  int k = (ys - c->bar_y0) / c->bar_passo;
  if (ys < c->bar_y0) { k = 0; }
  if (k >= c->bar_nl) { k = c->bar_nl - 1; }
  const int lin = c->bar_topo + k;
  const int ini = c->bar_ini[lin];
  int fim = c->bar_ini[lin + 1];
  // Nas linhas que nao sao a ultima, o espaco de quebra e da linha mas o
  // cursor depois dele seria desenhado na linha de baixo: para no ultimo
  // caractere visivel.
  if (lin + 1 < c->bar_n) { while (fim > ini && (c->rascunho[fim - 1] == ' ' || c->rascunho[fim - 1] == '\n')) { --fim; } }

  lgfx::LovyanGFX& d = *c->disp;
  tab5_texto(d, TAM_ESCRITA);
  const int alvo = xs - c->bar_x0;
  char pre[CONVERSA_LINHA_BYTES];
  int melhor = ini, melhor_dist = 1 << 30;
  for (int i = ini;; i = utf8_seguinte(c->rascunho, i)) {
    int tam = i - ini;
    if (tam >= CONVERSA_LINHA_BYTES) { break; }
    memcpy(pre, c->rascunho + ini, tam); pre[tam] = 0;
    const int dist = abs((int)d.textWidth(pre) - alvo);
    if (dist < melhor_dist) { melhor_dist = dist; melhor = i; }
    if (i >= fim || !c->rascunho[i]) { break; }
  }
  c->cursor = melhor;
  contexto(c);
  sistema_pedir_redesenho();
}

void conversa_tocar(conversa_t* c, int x, int y)
{
  int xs, ys;
  para_tela(x, y, &xs, &ys);
  const area_t& r = c->ret;

  // Menu aberto: o toque e todo dele.
  if (c->menu_aberto) { menu_tocar(c, xs, ys); return; }

  // Teclado aberto: a faixa dele e so dele. O clique aqui e so a rede para um
  // toque rapido demais para o nivel ter visto (senao daria letra dupla).
  if (tecvirt_contem(&c->kb, xs, ys)) {
    const int ac = tecvirt_clique(&c->kb, xs, ys);
    if (ac) { aplicar_tecla(c, ac); }
    return;
  }

  // O fim de uma rolagem nao e clique em nada.
  int dy = 0;
  const int item = lista_item_tocado(&c->lista, x, y, &dy);
  if (item == LISTA_ARRASTE) { return; }

  // O botao descer (por cima da lista): o app decide o que fazer; sem ele, vai ao fim.
  if (no_botao_descer(c, xs, ys)) {
    if (c->descer) { c->descer(c->ctx); } else { conversa_ao_fim(c); }
    return;
  }

  // "Reenviar" no rodape de uma mensagem minha que falhou (estilo RODAPE): a
  // faixa de baixo do balao, a mesma geometria do desenho (balao_x e a altura
  // do balao). O app decide e cuida do toque duplo.
  if (item >= 0 && item < c->n && c->bal && c->reenviar && rodape_dentro(c)) {
    const balao_t* b = &c->bal[item];
    const int by = (b->inicio_dia ? DIVISOR_A : 0) + (b->faixa ? FAIXA_A : 0);   // o balao dentro do item
    const int bx = r.x + balao_x(b, lista_largura_item(&c->lista));   // a largura que o item recebeu no desenho
    if (b->reenviar && xs >= bx && xs < bx + b->bl && dy >= by + b->ba - REENVIAR_TOQUE_A && dy < by + b->ba) {
      c->reenviar(b->id, c->ctx);
      conversa_mudou(c);   // o balao se repinta (o app pode ter tirado o "reenviar")
      return;
    }
  }

  // A pilula de reacoes (embaixo do balao): mostra quem reagiu. Mesma geometria do desenho.
  if (item >= 0 && item < c->n && c->bal && c->bal[item].pil_a) {
    const balao_t* b = &c->bal[item];
    const int by = (b->inicio_dia ? DIVISOR_A : 0) + (b->faixa ? FAIXA_A : 0) + b->ba;
    const int bx = r.x + balao_x(b, lista_largura_item(&c->lista));
    const int px = bx + (b->minha ? b->bl - b->pil_l - 8 : 8);
    if (dy >= by && dy < by + b->pil_a && xs >= px && xs < px + b->pil_l) {
      static conversa_msg_t m;   // so a tarefa de interface
      memset(&m, 0, sizeof(m));
      if (c->ler(item, &m, c->ctx) && m.quem_reagiu[0]) { sistema_recado(m.quem_reagiu); }
      return;
    }
  }

  // O X da faixa "Respondendo a": cancela a resposta.
  const int topo_barra = base_escrita(c);
  if (c->resp_id && ys >= topo_barra - RESP_A && ys < topo_barra && xs >= r.x + r.largura - RESP_A - 16) {
    c->resp_id = 0;
    pedir_completo(c);
    return;
  }

  // Barra de escrita: o botao da seta envia; o campo abre o teclado virtual (so sem o
  // fisico encaixado - com ele, nao roubamos meia tela).
  const int base = base_escrita(c);
  if (ys >= base && ys < base + ESCRITA_A && c->pode_escrever) {
    if (xs >= r.x + r.largura - ENV_L) {
      enviar_rascunho(c);
      fechar_teclado(c);
    } else if (tecvirt_aberto(&c->kb)) {
      cursor_no_toque(c, xs, ys);
    } else if (!tab5_teclado_presente()) {
      tecvirt_abrir(&c->kb, TECVIRT_PARAGRAFO);   // nova linha na tecla verde; envia pelo botao da barra
      cursor_no_toque(c, xs, ys);       // o mesmo toque que abre ja posiciona o cursor
      contexto(c);                      // rascunho vazio: ja abre com a maiuscula armada
      pedir_completo(c);
    }
  }
}

// ---------------------------------------------------------------------------
// CURSOR PELO TECLADO FISICO
// ---------------------------------------------------------------------------
// Del: apaga o caractere DEPOIS do cursor (o Backspace apaga o de antes).
static void apagar_depois(conversa_t* c)
{
  cursor_ajustar(c);
  if (!c->rascunho[c->cursor]) { return; }
  const int b = utf8_seguinte(c->rascunho, c->cursor);
  memmove(c->rascunho + c->cursor, c->rascunho + b, strlen(c->rascunho) - b + 1);
}

// Ctrl + seta: pula uma palavra (os espacos e depois a palavra, como em
// qualquer editor).
static void palavra(conversa_t* c, bool frente)
{
  const char* r = c->rascunho;
  int i = c->cursor;
  if (frente) {
    while (r[i] == ' ') { i = utf8_seguinte(r, i); }
    while (r[i] && r[i] != ' ') { i = utf8_seguinte(r, i); }
  } else {
    while (i > 0 && r[utf8_anterior(r, i)] == ' ') { i = utf8_anterior(r, i); }
    while (i > 0 && r[utf8_anterior(r, i)] != ' ') { i = utf8_anterior(r, i); }
  }
  c->cursor = i;
}

// Quantos CARACTERES (nao bytes) ha de 'ini' ate 'fim'.
static int n_caracteres(const char* s, int ini, int fim)
{
  int n = 0;
  for (int i = ini; i < fim && s[i]; i = utf8_seguinte(s, i)) { ++n; }
  return n;
}

// Seta para cima/baixo: a linha de cima/baixo da barra, na mesma coluna (em
// caracteres). Usa a quebra da ULTIMA pintura (bar_ini) - a barra e repintada
// a cada tecla, entao ela e a do texto de agora. Ja na primeira linha, cima
// vai ao inicio; na ultima, baixo vai ao fim.
static void linha_vizinha(conversa_t* c, bool baixo)
{
  cursor_ajustar(c);
  const int len = (int)strlen(c->rascunho);
  const int n = c->bar_n;
  if (!c->bar_rascunho || n <= 0 || c->bar_ini[n] != len) {   // quebra velha ou ausente
    c->cursor = baixo ? len : 0;
    return;
  }
  int k = 0;
  while (k + 1 < n && c->cursor >= c->bar_ini[k + 1]) { ++k; }
  const int alvo = baixo ? k + 1 : k - 1;
  if (alvo < 0)  { c->cursor = 0;   return; }
  if (alvo >= n) { c->cursor = len; return; }
  const int col = n_caracteres(c->rascunho, c->bar_ini[k], c->cursor);
  int i = c->bar_ini[alvo];
  int fim = c->bar_ini[alvo + 1];
  // O espaco da quebra pertence a linha mas o cursor depois dele cairia na
  // linha de baixo: para no ultimo caractere visivel (como no toque).
  if (alvo + 1 < n) { while (fim > i && (c->rascunho[fim - 1] == ' ' || c->rascunho[fim - 1] == '\n')) { --fim; } }
  for (int k2 = 0; k2 < col && i < fim; ++k2) { i = utf8_seguinte(c->rascunho, i); }
  c->cursor = i;
}

void conversa_teclar(conversa_t* c, const char* texto, uint8_t codigo, uint8_t mod)
{
  if (!c->pode_escrever) { return; }
  const bool ctrl = (mod & TAB5_TECLA_CTRL) != 0;
  switch (codigo) {
    // Enter envia (como no PC); Shift+Enter e linha nova.
    case TAB5_TECLA_ENTER:
      if (mod & TAB5_TECLA_SHIFT) { inserir(c, "\n", 1); contexto(c); sistema_pedir_redesenho(); return; }
      enviar_rascunho(c); fechar_teclado(c); return;
    case TAB5_TECLA_APAGAR: apagar_antes(c);  sistema_pedir_redesenho(); return;
    case TAB5_TECLA_DEL:    apagar_depois(c); sistema_pedir_redesenho(); return;
    // Esc limpa o rascunho inteiro (o cursor volta ao comeco).
    case TAB5_TECLA_ESC:    c->rascunho[0] = 0; c->cursor = 0; sistema_pedir_redesenho(); return;
    case TAB5_TECLA_ESQUERDA:
      cursor_ajustar(c);
      if (ctrl) { palavra(c, false); } else { c->cursor = utf8_anterior(c->rascunho, c->cursor); }
      sistema_pedir_redesenho();
      return;
    case TAB5_TECLA_DIREITA:
      cursor_ajustar(c);
      if (ctrl) { palavra(c, true); } else { c->cursor = utf8_seguinte(c->rascunho, c->cursor); }
      sistema_pedir_redesenho();
      return;
    // Ctrl + cima/baixo: comeco/fim do texto de uma vez.
    case TAB5_TECLA_CIMA:
      if (ctrl) { c->cursor = 0; } else { linha_vizinha(c, false); }
      sistema_pedir_redesenho();
      return;
    case TAB5_TECLA_BAIXO:
      if (ctrl) { c->cursor = (int)strlen(c->rascunho); } else { linha_vizinha(c, true); }
      sistema_pedir_redesenho();
      return;
    case TAB5_TECLA_TAB:    return;   // nada a fazer numa mensagem
    default: break;
  }
  // Com Ctrl ou Alt e atalho, nao texto: um "Ctrl+c" nao pode virar um "c".
  if (ctrl && texto && (texto[0] == 'v' || texto[0] == 'V')) { colar(c); return; }
  if (mod & (TAB5_TECLA_CTRL | TAB5_TECLA_ALT)) { return; }
  // Controle nao vira caractere. Uma sequencia acentuada vem com mais de um
  // byte e entra inteira (ou nao entra) - inserir() nunca corta no meio dela.
  char limpo[16];
  size_t n = 0;
  for (const char* ch = texto; ch && *ch && n < sizeof(limpo) - 1; ++ch) {
    if ((unsigned char)*ch < 0x20) { continue; }
    limpo[n++] = *ch;
  }
  limpo[n] = 0;
  inserir(c, limpo, n);
  sistema_pedir_redesenho();
}
