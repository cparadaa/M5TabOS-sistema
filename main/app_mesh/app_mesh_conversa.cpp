// APP Mesh - a CONVERSA: a localizacao dentro de uma mensagem (coordenada
// virando distancia e rumo) e a conversa em si (baloes, faixa, envio). Partido de
// app_mesh.cpp (o ciclo do app); o que as partes compartilham esta em
// app_mesh_interno.hpp.

#include "idioma.h"
#include "tab5_tela.hpp"
#include "tab5_ui.hpp"
#include "tab5_hora.hpp"    // tab5_agora_ms: a confirmacao de apagar vale 4 s
#include "tab5_emoji.hpp"   // tab5_emoji_preparar: o nome da conversa pode ter emoji
#include "ajustes.h"
#include "tab5_gps.hpp"
#include "tab5_unicode.hpp"   // tab5_utf8_corte: o trecho da citacao nao parte um emoji
#include "esp_heap_caps.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "app_mesh_interno.hpp"
#include "tab5_tema.hpp"

static bool s_eh_canal = false;       // conversa aberta e de canal (rotulo de remetente)

// ROTULO DE REMETENTE, DENTRO do balao (era ACIMA, fora dele
// mudou) - so em conversa de CANAL, onde varias pessoas diferentes
// escrevem no mesmo lugar. Numa conversa direta o lado e a cor do balao ja
// dizem quem mandou; um rotulo ali so repetiria informacao. A ALTURA
// reservada para ele (NOME_A) e medida de verdade em desenhar_msgs() - ver o
// aviso la - nao mais um numero fixo aqui.

// Nome do remetente para o rotulo - ver tab5_mesh_nome_exibicao() no servico:
// shortname primeiro, ID em hexa se o shortname nao prestar (vazio, "?" ou
// emoji) ou o no ainda nao se apresentou. So um wrapper fino aqui; a regra em
// si mora no servico porque a conversa direta (tab5_mesh.cpp) precisa da
// MESMA regra, e duas copias dela e exatamente o tipo de duplicacao que
// tab5_ui.hpp existe para evitar (ver o aviso no topo daquele arquivo).
static void nome_do_no(uint32_t num, char* out, size_t out_tam)
{
  tab5_mesh_nome_exibicao(num, out, out_tam);
}

// COR POR REMETENTE, so para o rotulo de nome em conversa de CANAL - pedido
// depois de ver o app oficial do Meshtastic no celular, que
// pinta cada participante numa cor propria em vez de cinza uniforme igual
// para todo mundo. Hash simples (o proprio numero do no, modulo o tamanho da
// paleta): determinismo e tudo que se precisa aqui - a mesma pessoa sempre
// cai na mesma cor NESTA sessao, e isso basta para o olho aprender a
// distinguir quem escreveu o que numa janela cheia de gente. Nao precisa
// sobreviver a reinicio, e so identificacao visual, nao dado gravado.
uint16_t cor_do_no(uint32_t num)
{
  static const uint16_t PALETA[] = {
    TEMA_APP_AZUL, TEMA_APP_LARANJA, TEMA_APP_ROSA, TEMA_APP_AMARELO,
    TEMA_APP_CIANO, TEMA_APP_ROXO, TEMA_APP_LIMA, TEMA_APP_VERDE,
  };
  return PALETA[num % (sizeof(PALETA) / sizeof(PALETA[0]))];
}

// -----------------------------------------------------------------------
// LOCALIZACAO DENTRO DE UMA MENSAGEM
// -----------------------------------------------------------------------
// Quem compartilha localizacao pelo app do Meshtastic no celular quase
// sempre manda uma mensagem de TEXTO normal com as coordenadas embutidas
// (um link tipo "https://maps.google.com/?q=-12.97,-38.50", ou so o par
// cru) - nao existe um tipo de pacote separado que a conversa precise
// entender. Entao a deteccao e sobre o TEXTO, nao sobre o protocolo.
//
// achar_coord() procura, em QUALQUER lugar da string, um par "numero,
// numero" (com o primeiro cabendo em latitude e o segundo em longitude) -
// serve tanto para o link quanto para o par cru, sem se importar com o
// resto do texto ao redor (URL, legenda, o que vier).
static bool achar_coord(const char* txt, float* lat, float* lon)
{
  for (const char* p = txt; *p; ++p) {
    if (*p != '-' && (*p < '0' || *p > '9')) { continue; }

    char* fim1 = nullptr;
    const double a = strtod(p, &fim1);
    if (fim1 == p) { continue; }

    const char* q = fim1;
    while (*q == ' ') { ++q; }
    if (*q != ',') { continue; }
    ++q;
    while (*q == ' ') { ++q; }

    char* fim2 = nullptr;
    const double b = strtod(q, &fim2);
    if (fim2 == q) { continue; }

    // O PRIMEIRO numero tem que caber em latitude e o SEGUNDO em longitude -
    // e o que distingue um par de coordenadas de dois numeros quaisquer
    // separados por virgula que por acaso apareçam num texto.
    if (a < -90.0 || a > 90.0)   { continue; }
    if (b < -180.0 || b > 180.0) { continue; }

    *lat = (float)a;
    *lon = (float)b;
    return true;
  }
  return false;
}

// Distancia (formula de haversine, correta em qualquer escala) e direcao
// (rumo inicial, arredondado para os 8 pontos cardeais) da posicao de
// referencia ("casa", ajustes.h) ate a localizacao recebida.
void distancia_direcao(float lat1, float lon1, float lat2, float lon2,
                              float* dist_km, const char** direcao)
{
  const double GRAU = M_PI / 180.0;
  const double R_TERRA = 6371.0;   // km

  const double dlat = (lat2 - lat1) * GRAU;
  const double dlon = (lon2 - lon1) * GRAU;
  const double s = sin(dlat / 2) * sin(dlat / 2)
                 + cos(lat1 * GRAU) * cos(lat2 * GRAU) * sin(dlon / 2) * sin(dlon / 2);
  *dist_km = (float)(2.0 * R_TERRA * atan2(sqrt(s), sqrt(1.0 - s)));

  const double y = sin(dlon) * cos(lat2 * GRAU);
  const double x = cos(lat1 * GRAU) * sin(lat2 * GRAU)
                  - sin(lat1 * GRAU) * cos(lat2 * GRAU) * cos(dlon);
  double rumo = atan2(y, x) * 180.0 / M_PI;
  if (rumo < 0.0) { rumo += 360.0; }

  static const char* NOMES[8] = { "N", "NE", "L", "SE", "S", "SO", "O", "NO" };
  *direcao = NOMES[((int)((rumo + 22.5) / 45.0)) % 8];
}

// ---------------------------------------------------------------------------
// A CONVERSA - o componente do sistema (kernel/conversa),
// ---------------------------------------------------------------------------
// Baloes, barra de escrita, teclado virtual e rolagem eram uma copia inteira
// aqui (~700 linhas). O componente nasceu DELES, para o ESP-NOW; agora o Mesh
// volta a usar o original, e uma correcao no teclado ou no balao vale para os
// dois. O que e so do Mesh mora nas tres respostas abaixo: rotulo do remetente
// no canal, "N saltos"/MQTT, coordenada virando distancia e rumo, e as quatro
// marcas de envio.
// Fundo da area de mensagens (o mesmo do componente - trilho e colunas usam).
uint16_t fundo_msg(lgfx::LovyanGFX&) { return TEMA_FUNDO; }

static float s_ref_lat = 0, s_ref_lon = 0;   // referencia de distancia (GPS ou casa)
static bool  s_tem_ref = false;

void atualizar_eh_canal(void)
{
  s_eh_canal = s_ab.ok && s_ab.canal;
}

// REENVIAR - os ids das mensagens que ja foram reenviadas nesta sessao (um anel
// pequeno: sao poucas e recentes). Protege contra o toque duplo - o segundo
// toque, antes de o balao se repintar, acha o id aqui e nao envia outra copia -
// e tira o "reenviar" do balao ja reenviado. Nao sobrevive a fechar o app.
static uint32_t s_reenviados[8];
static int      s_prox_reenviado = 0;

static bool ja_reenviado(uint32_t id)
{
  for (const uint32_t r : s_reenviados) { if (id != 0 && r == id) { return true; } }
  return false;
}

// Ha, depois da mensagem i do historico, uma minha com o mesmo texto?
static bool reenviada_depois(int i)
{
  for (int k = i + 1; k < s_n_hist; ++k) {
    if (s_hist[k].de == tab5_mesh_meu_numero() && strcmp(s_hist[k].texto, s_hist[i].texto) == 0) { return true; }
  }
  return false;
}

// ---------------------------------------------------------------------------
// O INDICE DAS MENSAGENS VISIVEIS (resposta e reacao)
// ---------------------------------------------------------------------------
// A reacao nao e balao: ela vira a pilula embaixo da mensagem original. Entao
// a conversa mostra so as mensagens "visiveis" - todas menos as reacoes cujo
// alvo esta na janela carregada (s_hist). Para cada visivel o indice guarda a
// posicao no s_hist e os textos prontos (pilula, quem reagiu, citacao); e
// refeito so quando o historico muda (conv_indexar), nunca a cada desenho.
typedef struct {
  int16_t  pos;                  // a posicao da mensagem no s_hist
  uint16_t cor_cit;
  char     reacoes[40];          // "👍 3  ❤️ 1"
  char     quem[128];            // "👍 Ana, Beto · ❤️ Caio"
  char     cit_nome[16];
  char     cit[64];
} conv_vis_t;

static conv_vis_t* s_vis = nullptr;   // PSRAM
static int s_n_vis = 0, s_cap_vis = 0;

// A posicao, no s_hist, da mensagem de id 'id' (-1 = nao esta na janela).
static int achar_id(uint32_t id)
{
  if (id == 0) { return -1; }
  for (int k = 0; k < s_n_hist; ++k) { if (s_hist[k].id == id) { return k; } }
  return -1;
}

// O nome para mostrar de quem mandou a mensagem.
static void autor_da(const mesh_msg_t& m, char* out, size_t n)
{
  if (m.de == tab5_mesh_meu_numero()) { snprintf(out, n, "%s", tr("Você")); }
  else                                { nome_do_no(m.de, out, n); }
}

// Junta 'parte' a 'dst' (separada por 'sep') so se couber inteira: cortar no
// meio partiria um emoji.
static void juntar(char* dst, size_t tam, const char* sep, const char* parte)
{
  const size_t d = strlen(dst);
  const size_t s = d ? strlen(sep) : 0;
  if (d + s + strlen(parte) >= tam) { return; }
  snprintf(dst + d, tam - d, "%s%s", s ? sep : "", parte);
}

// Pilula e "quem reagiu" da mensagem de id 'id': as reacoes agrupadas por emoji,
// na ordem de chegada.
static void montar_reacoes(uint32_t id, conv_vis_t* v)
{
  struct { char emoji[16]; int n; char quem[64]; } g[6];
  int ng = 0;
  for (int k = 0; k < s_n_hist; ++k) {
    const mesh_msg_t& r = s_hist[k];
    if (!r.reacao || r.resposta != id) { continue; }
    int j = 0;
    while (j < ng && strcmp(g[j].emoji, r.texto) != 0) { ++j; }
    if (j == ng) {
      if (ng == 6) { continue; }   // seis emojis diferentes ja enchem a pilula
      snprintf(g[ng].emoji, sizeof(g[ng].emoji), "%s", r.texto);
      g[ng].n = 0; g[ng].quem[0] = 0;
      ++ng;
    }
    ++g[j].n;
    char nome[16];
    autor_da(r, nome, sizeof(nome));
    juntar(g[j].quem, sizeof(g[j].quem), ", ", nome);
  }
  for (int j = 0; j < ng; ++j) {
    char a[48], b[96];
    snprintf(a, sizeof(a), "%s %d", g[j].emoji, g[j].n);
    snprintf(b, sizeof(b), "%s %s", g[j].emoji, g[j].quem);
    juntar(v->reacoes, sizeof(v->reacoes), "  ", a);
    juntar(v->quem, sizeof(v->quem), " · ", b);
  }
}

// A citacao de uma mensagem que responde a outra (a original pode nao estar na janela).
static void montar_citacao(const mesh_msg_t& m, conv_vis_t* v)
{
  const int j = achar_id(m.resposta);
  if (j < 0) {
    snprintf(v->cit_nome, sizeof(v->cit_nome), "%s", tr("Resposta"));
    snprintf(v->cit, sizeof(v->cit), "%s", tr("mensagem anterior"));
    return;
  }
  autor_da(s_hist[j], v->cit_nome, sizeof(v->cit_nome));
  v->cor_cit = cor_do_no(s_hist[j].de);
  // Uma linha so: a quebra de linha vira espaco, e o corte respeita o UTF-8.
  const int n = tab5_utf8_corte(s_hist[j].texto, (int)sizeof(v->cit) - 1);
  memcpy(v->cit, s_hist[j].texto, (size_t)n);
  v->cit[n] = 0;
  for (char* p = v->cit; *p; ++p) { if (*p == '\n') { *p = ' '; } }
}

// Refaz o indice. Chamar toda vez que s_hist ou s_n_hist mudam (na interface).
void conv_indexar(void)
{
  s_n_vis = 0;
  if (!s_hist || s_n_hist <= 0) { return; }
  if (s_n_hist > s_cap_vis) {
    void* p = heap_caps_realloc(s_vis, sizeof(conv_vis_t) * s_n_hist, MALLOC_CAP_SPIRAM);
    if (!p) { return; }
    s_vis = (conv_vis_t*)p;
    s_cap_vis = s_n_hist;
  }
  for (int i = 0; i < s_n_hist; ++i) {
    const mesh_msg_t& m = s_hist[i];
    if (m.reacao && achar_id(m.resposta) >= 0) { continue; }   // vira pilula na original
    conv_vis_t* v = &s_vis[s_n_vis++];
    memset(v, 0, sizeof(*v));
    v->pos = (int16_t)i;
    if (m.reacao) { continue; }   // reacao orfa: balao simples (ver conv_ler)
    if (m.id) { montar_reacoes(m.id, v); }
    if (m.resposta) { montar_citacao(m, v); }
  }
}

void conv_indice_liberar(void)
{
  if (s_vis) { heap_caps_free(s_vis); }
  s_vis = nullptr; s_n_vis = s_cap_vis = 0;
}

int conv_contar(void*) { return (s_hist && s_ab.ok && chave_igual(s_hist_chave, s_ab)) ? s_n_vis : 0; }

uint32_t conv_chave(int i, void*)
{
  if (!s_hist || i < 0 || i >= s_n_vis) { return 0; }
  return s_hist[s_vis[i].pos].pos + 1;   // +1: a primeira linha do arquivo (byte 0) tambem tem chave
}

bool conv_ler(int i, conversa_msg_t* o, void*)
{
  if (!s_hist || i < 0 || i >= s_n_vis) { return false; }
  const conv_vis_t* v = &s_vis[i];
  const int pos = v->pos;                 // a posicao no s_hist
  const mesh_msg_t* m = &s_hist[pos];

  // O componente le em ordem, de 0 em diante: a referencia de distancia vale
  // para a passada inteira (uma leitura do GPS, nao duzentas).
  if (i == 0) {
    const nmea_posicao_t fix = tab5_gps_posicao();
    s_tem_ref = false;
    if (fix.valida && fix.qualidade > 0) { s_ref_lat = (float)fix.lat; s_ref_lon = (float)fix.lon; s_tem_ref = true; }
    else if (ajustes_casa(&s_ref_lat, &s_ref_lon)) { s_tem_ref = true; }
  }

  o->minha  = (m->de == tab5_mesh_meu_numero());
  o->quando = m->quando;
  o->id     = m->id;

  autor_da(*m, o->autor, sizeof(o->autor));
  snprintf(o->reacoes, sizeof(o->reacoes), "%s", v->reacoes);
  snprintf(o->quem_reagiu, sizeof(o->quem_reagiu), "%s", v->quem);
  snprintf(o->citacao_nome, sizeof(o->citacao_nome), "%s", v->cit_nome);
  snprintf(o->citacao, sizeof(o->citacao), "%s", v->cit);
  o->cor_citacao = v->cor_cit;

  // Coordenada no texto vira "alfinete, lat, lon, distancia e rumo".
  float lat, lon;
  if (m->reacao) {
    // Reacao cujo alvo nao esta na janela: nao perde a informacao.
    snprintf(o->texto, sizeof(o->texto), tr("%s reagiu a uma mensagem"), m->texto);
  } else if (achar_coord(m->texto, &lat, &lon)) {
    if (s_tem_ref) {
      float km; const char* dir;
      distancia_direcao(s_ref_lat, s_ref_lon, lat, lon, &km, &dir);
      snprintf(o->texto, sizeof(o->texto), "\xF0\x9F\x93\x8D %.4f, %.4f  %.1fkm %s",
               (double)lat, (double)lon, (double)km, dir);
    } else {
      snprintf(o->texto, sizeof(o->texto), "\xF0\x9F\x93\x8D %.4f, %.4f", (double)lat, (double)lon);
    }
  } else {
    snprintf(o->texto, sizeof(o->texto), "%s", m->texto);
  }

  // Rotulo so no CANAL (varias pessoas no mesmo lugar), e so na primeira de
  // uma sequencia do mesmo remetente.
  if (s_eh_canal && !o->minha && (i == 0 || s_hist[s_vis[i - 1].pos].de != m->de)) {
    nome_do_no(m->de, o->nome, sizeof(o->nome));
    o->cor_nome = cor_do_no(m->de);
  }

  if (!o->minha) {
    // Por onde chegou: MQTT (internet) ou quantos saltos de radio. Sem o dado
    // no pacote, o que a tabela de nos sabe do remetente.
    bool via_mqtt = m->via_mqtt;
    uint8_t saltos = m->saltos;
    if (!via_mqtt && saltos == MESH_SALTOS_DESCONHECIDO) {
      bool nm = false; uint8_t ns = MESH_SALTOS_DESCONHECIDO;
      if (tab5_mesh_no_enlace(m->de, &nm, &ns)) { via_mqtt = nm; saltos = ns; }
    }
    if (via_mqtt)                                { snprintf(o->meta, sizeof(o->meta), "MQTT"); }
    else if (saltos != MESH_SALTOS_DESCONHECIDO) { snprintf(o->meta, sizeof(o->meta), tr("%u salto%s"), (unsigned)saltos, saltos == 1 ? "" : "s"); }
    else                                         { snprintf(o->meta, sizeof(o->meta), "--"); }
    o->cor_meta = via_mqtt ? (uint16_t)TEMA_DESTAQUE
                : (saltos == MESH_SALTOS_DESCONHECIDO) ? (uint16_t)TEMA_TEXTO_3
                : (saltos <= 1) ? (uint16_t)TEMA_SUCESSO
                : (saltos <= 3) ? (uint16_t)TEMA_APP_LIMA : (uint16_t)TEMA_ALERTA;
  } else if (m->id != 0) {
    // O estado vivo do envio (ACK chega depois), ou o que ficou gravado.
    uint8_t erro = 0;
    uint8_t est = tab5_mesh_estado_envio(m->id, &erro);
    if (est == MESH_ENVIO_NA) {
      est = m->envio;
      // ENVIANDO congelado de quando o historico foi montado, com o envio ja
      // fora da tabela: nao e mais verdade. Sem marca, em vez de "enviando".
      if (est == MESH_ENVIANDO) { est = MESH_ENVIO_NA; }
    }
    o->envio = (est == MESH_ENVIANDO)     ? CONVERSA_ENVIO_PENDENTE
             : (est == MESH_ENTREGUE)     ? CONVERSA_ENVIO_OK
             : (est == MESH_FALHOU)       ? CONVERSA_ENVIO_FALHOU
             : (est == MESH_SEM_RESPOSTA) ? CONVERSA_ENVIO_SEM_RESPOSTA
             : (est == MESH_OUVIDO)       ? CONVERSA_ENVIO_OUVIDO
             : (est == MESH_SEM_ECO)      ? CONVERSA_ENVIO_SEM_ECO
                                          : CONVERSA_ENVIO_NADA;
    // So FALHOU oferece "reenviar" (MESH_ERRO_SEM_VIA, a mensagem que ficou na
    // fila sem via, ja e FALHOU no servico). SEM_RESPOSTA, OUVIDO e SEM_ECO
    // NAO: a mensagem pode ter chegado, e reenviar duplicaria. Depois do
    // toque, o id fica em s_reenviados e o balao deixa de oferecer.
    // Nem quando, no historico carregado, ha DEPOIS dela uma mensagem minha com o
    // mesmo texto (um reenvio de antes de fechar o app, que s_reenviados nao lembra).
    o->reenviar = (est == MESH_FALHOU) && !ja_reenviado(m->id) && !reenviada_depois(pos);
  }
  return true;
}

bool conv_enviar(const char* texto, void*)
{
  // PELA CHAVE: e para quem esta na tela, mesmo que a coluna tenha se
  // reordenado entre o desenho e o toque em ENVIAR.
  if (mesh_s_conv < 0 || !s_ab.ok || !tab5_mesh_servico_ativo()) { return false; }
  const bool ok = tab5_mesh_enviar(s_ab.canal ? 0xFFFFFFFFu : s_ab.no, s_ab.canal ? s_ab.idx : 0, texto);
  s_hist_pronto = false;          // rele incluindo a que acabou de sair
  if (ok) { conv_ir_ao_fim(); }   // e a tela vai ate ela
  return ok;
}

// RESPONDER e REAGIR: o mesmo destino do conv_enviar, com o id da mensagem
// original. Na reacao o texto e o emoji.
static bool enviar_resposta_a(const char* texto, uint32_t resposta, bool reacao)
{
  if (resposta == 0 || mesh_s_conv < 0 || !s_ab.ok || !tab5_mesh_servico_ativo()) { return false; }
  const bool ok = tab5_mesh_enviar_resposta(s_ab.canal ? 0xFFFFFFFFu : s_ab.no, s_ab.canal ? s_ab.idx : 0,
                                            texto, resposta, reacao);
  s_hist_pronto = false;
  if (ok && !reacao) { conv_ir_ao_fim(); }   // a resposta aparece no fim; a reacao nao tira a pessoa de onde esta lendo
  return ok;
}

bool conv_enviar_resposta(const char* texto, uint32_t resposta_id, void*)
{
  return enviar_resposta_a(texto, resposta_id, false);
}

void conv_reagir(uint32_t id, const char* emoji, void*)
{
  if (!enviar_resposta_a(emoji, id, true)) { sistema_recado(tr("Não foi possível enviar")); }
}

// REENVIAR uma mensagem nossa que falhou: o MESMO texto, para a mesma conversa
// (canal ou no), pela mesma funcao de envio da barra de escrita - vira uma
// mensagem NOVA no fim da conversa (outro id; a que falhou continua la, com
// a marca de falha). 'id' e o da mensagem que falhou; o texto sai do historico
// que a tela mostra, pelo id (o indice poderia ter andado).
void conv_reenviar(uint32_t id, void*)
{
  // O historico tem que ser o da conversa aberta (o id vem do balao que esta na tela).
  if (id == 0 || ja_reenviado(id) || !s_hist || !chave_igual(s_hist_chave, s_ab)) { return; }
  for (int k = 0; k < s_n_hist; ++k) {
    const mesh_msg_t& m = s_hist[k];
    if (m.id != id || m.de != tab5_mesh_meu_numero()) { continue; }
    if (!conv_enviar(m.texto, nullptr)) { sistema_recado(tr("Não foi possível reenviar")); return; }
    // Enviou: guarda o id (o proximo toque nesta mensagem, duplo ou nao, ja nao
    // passa de ja_reenviado) e avisa.
    s_reenviados[s_prox_reenviado] = id;
    s_prox_reenviado = (s_prox_reenviado + 1) % (int)(sizeof(s_reenviados) / sizeof(s_reenviados[0]));
    sistema_recado(tr("Reenviando"));
    return;
  }
}

// A FAIXA DE CIMA DA CONVERSA ABERTA, deitado e em pe: [VOLTAR, so em pe]
// avatar, nome, subtitulo e, na ponta direita, a lixeira que apaga a conversa.
// A geometria da lixeira e do VOLTAR esta aqui, e o toque a usa por
// cabecalho_alvo_em (desenho e toque nunca discordam).
static const int CAB_LIXEIRA = 56;   // o botao quadrado da lixeira
static const int CAB_ARMADO_L = 280;  // o mesmo botao com "Toque de novo para apagar"
static const int CAB_AVATAR_R = 28;

// CONFIRMACAO DE APAGAR (o padrao de Configurar: 1o toque arma, o 2o em ate 4 s
// apaga). 0 = desarmado.
static uint32_t s_apagar_ms = 0;
bool apagar_armado(void) { return s_apagar_ms && (tab5_agora_ms() - s_apagar_ms) < 4000; }
void apagar_zerar(void)  { s_apagar_ms = 0; }
bool apagar_confirmar(void)
{
  if (apagar_armado()) { s_apagar_ms = 0; return true; }
  s_apagar_ms = tab5_agora_ms();
  return false;
}

// O botao da lixeira, na ponta direita; armado, fica mais largo (cresce para a
// esquerda). Desenho e toque usam esta conta.
static area_t cab_lixeira(const area_t& a)
{
  const int l = apagar_armado() ? CAB_ARMADO_L : CAB_LIXEIRA;
  return area_t{ a.x + a.largura - 16 - l, a.y + (FRENTE_TOPO_A - CAB_LIXEIRA) / 2, l, CAB_LIXEIRA };
}

cab_alvo_t cabecalho_alvo_em(const area_t& a, int x, int y)
{
  if (em_pe(a) && tab5_dentro(x, y, a.x + 16, a.y + FRENTE_VOLTAR_Y, FRENTE_VOLTAR_L, FRENTE_VOLTAR_A)) { return CAB_VOLTAR; }
  const area_t l = cab_lixeira(a);
  return tab5_dentro(x, y, l.x, l.y, l.largura, l.altura) ? CAB_APAGAR : CAB_NADA;
}

// Lixeira por primitivas (a fonte do sistema nao tem o glifo): alca, tampa, corpo
// de borda dupla e duas ripas.
static void lixeira(lgfx::LovyanGFX& d, int cx, int cy, uint16_t cor)
{
  d.fillRoundRect(cx - 4, cy - 14, 8, 4, 2, cor);
  d.fillRoundRect(cx - 12, cy - 10, 24, 4, 2, cor);
  d.drawRoundRect(cx - 9, cy - 5, 18, 19, 3, cor);
  d.drawRoundRect(cx - 8, cy - 4, 16, 17, 2, cor);
  d.drawFastVLine(cx - 3, cy, 9, cor);
  d.drawFastVLine(cx + 3, cy, 9, cor);
}

// 'x0' e onde comecam as mensagens (depois da coluna, deitado; a borda, em pe).
// Repintada so quando o nome ou o subtitulo mudam (ou na passada completa).
static void desenhar_cabecalho(lgfx::LovyanGFX& d, const area_t& a, int x0, const mesh_conversa_t& c)
{
  const bool pe = em_pe(a);
  char nome[MESH_NOME_CONVERSA * 2], sub[96];
  tab5_emoji_preparar(c.nome, nome, sizeof(nome));
  conv_subtitulo(c, sub, sizeof(sub));

  static char s_ant[sizeof(nome) + sizeof(sub) + 4];
  char sig[sizeof(s_ant)];
  const bool armado = apagar_armado();
  // Radio calado: o subtitulo sai em alerta (a conversa mostrada e a da ultima vez).
  const bool no_ar = tab5_mesh_no_ar();
  snprintf(sig, sizeof(sig), "%s|%s|%d|%d|%u|%lu|%d|%d", nome, sub, (int)pe, (int)armado,
           (unsigned)c.idx, (unsigned long)c.no, (int)c.canal, (int)no_ar);
  if (!pintura_mudou_s(&s_p, s_ant, sizeof(s_ant), sig)) { return; }

  const uint16_t FUNDO = fundo_msg(d);
  const int fim = a.x + a.largura;
  tab5_tela_limpar(x0, a.y, fim - x0, FRENTE_TOPO_A, FUNDO);
  int ax = x0 + 16;   // onde comeca o avatar
  if (pe) {
    kit_chevron_voltar(d, a.x + TEMA_MARGEM + 10, a.y + FRENTE_TOPO_A / 2, TEMA_DESTAQUE);
    ax = a.x + FRENTE_TEXTO_X;
  }
  avatar_conversa(d, ax + CAB_AVATAR_R, a.y + FRENTE_TOPO_A / 2, CAB_AVATAR_R, c.canal, c.no);

  const area_t lx = cab_lixeira(a);
  const int tx = ax + 2 * CAB_AVATAR_R + 14;
  const int max_l = lx.x - 12 - tx;
  tab5_escrever(d, nome, tx, a.y + 10, TEMA_LETRA_SUBTITULO, true, TEMA_TEXTO, FUNDO, top_left, max_l);
  tab5_escrever(d, sub, tx, a.y + 50, 22, false, no_ar ? TEMA_TEXTO_2 : TEMA_ALERTA, FUNDO, top_left, max_l);

  if (armado) {
    d.fillRoundRect(lx.x, lx.y, lx.largura, lx.altura, TEMA_RAIO_M, TEMA_PERIGO);
    tab5_escrever(d, tr("Toque de novo para apagar"), lx.x + lx.largura / 2, lx.y + lx.altura / 2, 20, true,
                  TEMA_TEXTO, TEMA_PERIGO, middle_center, lx.largura - 16);
  } else {
    d.fillRoundRect(lx.x, lx.y, lx.largura, lx.altura, TEMA_RAIO_M, TEMA_SUPERFICIE_ALTA);
    lixeira(d, lx.x + lx.largura / 2, lx.y + lx.altura / 2, TEMA_TEXTO_2);
  }
  d.drawFastHLine(x0, a.y + FRENTE_TOPO_A - 1, fim - x0, SIS_BORDA);
}

void desenhar_msgs(lgfx::LovyanGFX& d, const area_t& a, int x0)
{
  const int larg = a.x + a.largura - x0;
  if (mesh_s_conv < 0) {
    conversa_fechar_teclado(&s_c);
    lista_esconder(&s_c.lista);   // sem conversa, nada de baloes para rolar
    if (TUDO) {
      const uint16_t FUNDO = fundo_msg(d);
      tab5_tela_limpar(x0, a.y, larg, a.altura, FUNDO);
      tab5_texto(d, 3.4f);
      d.setTextDatum(middle_center);
      d.setTextColor(TEMA_TEXTO_2, FUNDO);
      d.drawString(tr("escolha uma conversa"), x0 + larg / 2, a.y + a.altura / 2);
      d.setTextDatum(top_left);
    }
    return;
  }
  mesh_conversa_t c = {};
  // So conta como lida quando se ve o fim da conversa: lendo o passado, o que chega fica nao lido
  // e o botao descer mostra quantas.
  const bool achou = tab5_mesh_conversa(mesh_s_conv, &c);
  if (achou && c.nao_lidas > 0 && conv_vendo_o_fim()) { tab5_mesh_marcar_conversa_lida(mesh_s_conv); c.nao_lidas = 0; }
  conv_botao_descer(achou ? c.nao_lidas : 0);
  if (!s_hist_pronto) { carregar_hist(); }

  // A faixa de cima (avatar, nome, lixeira; em pe tambem o VOLTAR) existe nos
  // dois formatos; em pe a conversa esta POR CIMA da coluna.
  desenhar_cabecalho(d, a, x0, c);

  // A conversa e a coluna da direita (deitado) ou a area inteira abaixo da
  // faixa (em pe); o teclado, a largura inteira da area nos dois casos.
  const area_t r = { x0, a.y + FRENTE_TOPO_A, larg, a.altura - FRENTE_TOPO_A };
  conversa_area_teclado(&s_c, a);
  conversa_desenhar(&s_c, d, r, TUDO, tab5_mesh_servico_ativo(),
                    tr("sem nó Meshtastic - só consulta"));
}
