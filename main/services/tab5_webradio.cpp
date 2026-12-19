// RADIO ONLINE - o centro do servico: estado, pedidos, o laco de reproducao e
// a parte de fundo. O resto mora em tab5_webradio_*.cpp (ver
// tab5_webradio_interno.hpp).
//
// O FLUXO: a tarefa de rede (_rede.cpp) enche o anel da sessao; este laco copia do anel
// para a janela, decodifica um bloco de PCM (_decod.cpp) e o entrega ao
// alto-falante. O laco nunca espera a rede: se o anel secar, ele CALA e volta
// a encher (BUFFERIZANDO) em vez de travar. Tambem nunca espera a rede sair:
// trocar, pausar ou parar so ESQUECE a sessao de rede (a tarefa velha vira
// zumbi e termina sozinha, ver tab5_webradio_interno.hpp).
#include "tab5_webradio_interno.hpp"
#include "app.h"
#include "idioma.h"
#include "midia.h"
#include "recursos.h"
#include "tab5_memoria.hpp"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include <cstdio>
#include <cstring>

#include "minimp3_externo.h"

static const char* TAG = "webradio";

// O quanto de som o anel guarda antes de comecar a tocar, e antes de voltar
// depois de secar (mais folga: se secou uma vez, a rede esta ruim).
#define ALVO_INICIAL_MS   2500
#define ALVO_SECA_MS      5000
// Ate onde o alvo pode ir (um fluxo de 320 kbps pediria quase o anel todo).
#define ALVO_MAX_BYTES    (WR_ANEL_BYTES / 4 * 3)
// Uma conexao nova precisa de um anel novo (256 KB contiguos na PSRAM) mais esta
// folga; com zumbis ainda segurando aneis velhos, o laco espera ate caber.
#define FOLGA_PSRAM_BYTES (256 * 1024)
#define ESPERA_MEMORIA_MS 30000
#define PUBLICA_MEDIDAS_US 250000 // de quanto em quanto o laco atualiza anel, RAM e contadores
// Pausada, o laco dorme ate 1 s: os pedidos o acordam (sistema_fundo_acordar) e
// ele atende na hora. Antes eram 100 ms, 10 despertares por segundo para nada.
#define ESPERA_PAUSADA_MS 1000

// ---------------------------------------------------------------------------
// ESTADO - escrito pelo laco e pela rede, lido pela janela (copia, sob a trava).
// ---------------------------------------------------------------------------
Trava                  g_wr_trava;
tab5_webradio_estado_t g_wr_est = { };
std::atomic<uint32_t>  g_wr_versao{0};

// A estacao pedida (copia: a janela de quem pediu pode fechar) e a que toca
// agora (so o laco usa). Estaticas: ficam na PSRAM pelo linker.lf.
static tab5_webradio_estacao_t s_pedida = { };
static tab5_webradio_estacao_t s_atual = { };
// Quem pediu: o titulo no miniplayer abre este app. Copia, como na Musica
// (sob a g_wr_trava: o tocar() escreve de qualquer tarefa).
static char s_app_dono[32] = WR_NOME;

// Pedidos: o laco atende entre dois blocos.
static std::atomic<bool> s_ped_nova{false};       // ha estacao nova em s_pedida
static std::atomic<bool> s_ped_alternar{false};   // pausar ou voltar
static std::atomic<int>  s_ped_pular{0};          // +1 proxima favorita, -1 anterior

// A memoria do laco (PSRAM): alocada no ao_iniciar, solta no ao_parar.
static int16_t* s_bloco[WR_BLOCOS] = { };
static bool     s_tem_scratch = false;

// A sessao de rede ATUAL (so o laco mexe). nullptr = sem conexao (antes da
// primeira estacao ou pausado). O anel dela e o que o decodificador le.
static wr_sessao_t* s_rede = nullptr;

// ---------------------------------------------------------------------------
// ESCRITAS NO ESTADO
// ---------------------------------------------------------------------------
// O erro de quem NAO e a rede (o laco, o ao_iniciar, o tocar). Os erros da rede
// chegam pela sessao dela (absorver_rede).
static void definir_erro(const char* texto)
{
  Trava::Guarda g(g_wr_trava);
  if (!strcmp(g_wr_est.erro, texto)) { return; }
  snprintf(g_wr_est.erro, sizeof(g_wr_est.erro), "%s", texto);
  ++g_wr_versao;
}

static void definir_fase(tab5_webradio_fase_t fase)
{
  Trava::Guarda g(g_wr_trava);
  if (g_wr_est.fase == fase) { return; }
  g_wr_est.fase = fase;
  ++g_wr_versao;
}

static uint32_t reconexoes_agora(void)
{
  Trava::Guarda g(g_wr_trava);
  return g_wr_est.reconexoes;
}

// ---------------------------------------------------------------------------
// A API PUBLICA - so deixa o pedido; quem atende e o laco.
// ---------------------------------------------------------------------------
// Cada pedido ACORDA o laco (kernel/fundo.h): pausado, ele dorme longo e so
// acorda na hora por causa disto.
void tab5_webradio_tocar_pausar(void)
{
  s_ped_alternar.store(true);
  sistema_fundo_acordar(&g_fundo_webradio);
}

void tab5_webradio_pular(int passo)
{
  if (passo == 0) { return; }
  s_ped_pular.store(passo > 0 ? 1 : -1);
  sistema_fundo_acordar(&g_fundo_webradio);
}

// Sem esperar (a interface, o Berry e o console chamam): o kernel para no laco
// dele, e o servico sai em milissegundos.
void tab5_webradio_parar(void)
{
  s_ped_nova.store(false);
  sistema_fundo_parar_nome(g_fundo_webradio.nome);
}

bool tab5_webradio_tocar(const tab5_webradio_estacao_t* e, const char* app)
{
  if (!e || !wr_url_valida(e->url)) { return false; }
  {
    Trava::Guarda g(g_wr_trava);
    s_pedida = *e;
    s_pedida.uuid[WEBRADIO_UUID - 1] = s_pedida.nome[WEBRADIO_NOME - 1] = '\0';
    s_pedida.codec[sizeof(s_pedida.codec) - 1] = s_pedida.pais[sizeof(s_pedida.pais) - 1] = '\0';
    s_pedida.tags[sizeof(s_pedida.tags) - 1] = '\0';
    snprintf(s_app_dono, sizeof(s_app_dono), "%s", app && app[0] ? app : g_fundo_webradio.nome);
    // Resposta imediata para quem mostra o estado: a estacao ja e esta. Escrita
    // ANTES de pedir o servico: um erro do ao_iniciar vem depois e prevalece.
    g_wr_est.fase = WEBRADIO_CONECTANDO;
    snprintf(g_wr_est.uuid, sizeof(g_wr_est.uuid), "%s", s_pedida.uuid);
    snprintf(g_wr_est.nome, sizeof(g_wr_est.nome), "%s", s_pedida.nome);
    g_wr_est.titulo[0] = '\0';
    g_wr_est.erro[0] = '\0';
    ++g_wr_versao;
  }
  // Conta o clique no catalogo (so estacao que veio de la, com uuid valido).
  wr_catalogo_clique(e->uuid);
  s_ped_alternar.store(false);
  s_ped_nova.store(true);
  // Servico ja ligado: o laco atende o pedido (troca de estacao). Nao se pede de
  // novo: ele pode estar saindo (erro fatal, vaga tomada pela Musica) e o pedido
  // religaria o radio sem estacao, apagando o erro verdadeiro.
  if (sistema_fundo_ativo(&g_fundo_webradio)) { sistema_fundo_acordar(&g_fundo_webradio); return true; }
  // Pedir (e nao iniciar): este pedido pode vir de qualquer tarefa.
  if (!sistema_fundo_pedir(&g_fundo_webradio)) {
    s_ped_nova.store(false);
    definir_erro(N_("sem vaga para o rádio"));
    definir_fase(WEBRADIO_ERRO);
    return false;
  }
  return true;
}

bool tab5_webradio_tocar_url(const char* url, const char* nome, const char* app)
{
  if (!url || !wr_url_valida(url)) { return false; }
  tab5_webradio_estacao_t e = { };
  snprintf(e.url, sizeof(e.url), "%s", url);
  if (nome) { snprintf(e.nome, sizeof(e.nome), "%s", nome); }
  return tab5_webradio_tocar(&e, app);
}

void tab5_webradio_estado(tab5_webradio_estado_t* out)
{
  g_wr_trava.travar();
  *out = g_wr_est;
  g_wr_trava.destravar();
  out->ativo = sistema_fundo_ativo(&g_fundo_webradio);
}

uint32_t tab5_webradio_versao(void) { return g_wr_versao.load(); }

// A estacao pedida por ultimo; se o pedido veio sem nome, usa o que o servidor disse.
bool tab5_webradio_atual(tab5_webradio_estacao_t* dest)
{
  Trava::Guarda g(g_wr_trava);
  if (!s_pedida.url[0]) { return false; }
  *dest = s_pedida;
  if (!dest->nome[0]) { snprintf(dest->nome, sizeof(dest->nome), "%s", g_wr_est.nome); }
  return true;
}

// ---------------------------------------------------------------------------
// O QUE A BARRA E O MINIPLAYER MOSTRAM
// ---------------------------------------------------------------------------
// Os controles rodam na interface: so marcam o pedido. Proxima e anterior andam
// pela lista de favoritas (o laco atende); radio ao vivo nao tem busca no tempo.
static void pedir_proxima(void)  { tab5_webradio_pular(1); }
static void pedir_anterior(void) { tab5_webradio_pular(-1); }

static const midia_controles_t CONTROLES = {
  tab5_webradio_tocar_pausar, pedir_proxima, pedir_anterior, nullptr,
};

// O titulo da faixa (ou, sem ele, o nome da estacao) vai para a barra; a
// pastilha da parte de fundo mostra o nome da estacao.
static void publicar_midia(fundo_t* f, bool tocando)
{
  char titulo[MIDIA_TITULO], nome[WEBRADIO_NOME];
  g_wr_trava.travar();
  snprintf(titulo, sizeof(titulo), "%s", g_wr_est.titulo);
  snprintf(nome, sizeof(nome), "%s", g_wr_est.nome);
  g_wr_trava.destravar();
  const char* base = nome[0] ? nome : g_fundo_webradio.nome;
  midia_publicar(titulo[0] ? titulo : base, tocando, 0, 0);
  fundo_estado(f, 1, base);
}

// Os numeros que mudam o tempo todo (anel, RAM, contadores): de vez em quando.
typedef struct {
  uint32_t anel_ms;
  uint8_t  anel_pct;
  uint32_t dec_max_us;
  uint32_t ram_min;
} medidas_t;

static void publicar_medidas(const medidas_t* m, uint16_t kbps_real, uint32_t hz, bool estereo)
{
  Trava::Guarda g(g_wr_trava);
  g_wr_est.anel_ms = m->anel_ms;
  g_wr_est.anel_pct = m->anel_pct;
  g_wr_est.dec_max_us = m->dec_max_us;
  g_wr_est.ram_interna_min = m->ram_min == UINT32_MAX ? 0 : m->ram_min;
  g_wr_est.quadros_ruins = wr_decod_ruins();
  g_wr_est.kbps = kbps_real;
  snprintf(g_wr_est.formato, sizeof(g_wr_est.formato), "%s", wr_decod_nome());
  if (hz) {
    g_wr_est.hz = hz;
    g_wr_est.canais = estereo ? 2 : 1;
  }
}

// ---------------------------------------------------------------------------
// TROCA DE ESTACAO, PAUSA E VOLTA
// ---------------------------------------------------------------------------
// Larga a sessao de rede atual, se ha: o decodificador deixa de ler do anel
// dela ANTES, e a tarefa velha vira zumbi. NAO espera por ela.
static void esquecer_rede(void)
{
  wr_decod_definir_anel(nullptr);
  if (s_rede) { wr_rede_esquecer(s_rede); s_rede = nullptr; }
}

// Cabe um anel novo na PSRAM? (o maior bloco contiguo, mais a folga)
static bool cabe_anel(void)
{
  return tab5_memoria_medir().bloco_psram >= WR_ANEL_BYTES + FOLGA_PSRAM_BYTES;
}

// Sobe a sessao de rede nova (anel novo) para a estacao atual. Com zumbis
// ainda segurando aneis velhos e sem PSRAM para mais um, espera (em fatias,
// interrompivel) ate caber, por ate ESPERA_MEMORIA_MS; o estado segue em
// CONECTANDO. false = o laco tem que sair (parar pedido, ou o erro ja esta no estado).
static bool abrir_rede(fundo_t* f)
{
  for (int ms = 0; wr_rede_vivas() > 0 && !cabe_anel(); ms += 100) {
    if (ms >= ESPERA_MEMORIA_MS) { definir_erro(N_("pouca memória")); definir_fase(WEBRADIO_ERRO); return false; }
    if (!fundo_esperar(f, 100)) { return false; }
  }
  s_rede = wr_rede_iniciar(s_atual.url);
  if (!s_rede) { definir_erro(N_("sem memória para a rede")); definir_fase(WEBRADIO_ERRO); return false; }
  wr_decod_definir_anel(wr_rede_anel(s_rede));
  return true;
}

// Leva ao estado publico o que a rede da sessao ATUAL reportou (erro, titulo,
// nome, reconexoes): uma zumbi nunca chega aqui. true = o titulo ou o nome
// mudou (a barra e a pastilha atualizam).
static bool absorver_rede(void)
{
  wr_novidades_t n;
  if (!s_rede || !wr_rede_novidades(s_rede, &n)) { return false; }
  bool mudou = false, midia = false;
  Trava::Guarda g(g_wr_trava);
  if (strcmp(g_wr_est.erro, n.erro)) {
    snprintf(g_wr_est.erro, sizeof(g_wr_est.erro), "%s", n.erro);
    mudou = true;
  }
  if (strcmp(g_wr_est.titulo, n.titulo)) {
    snprintf(g_wr_est.titulo, sizeof(g_wr_est.titulo), "%s", n.titulo);
    mudou = midia = true;
  }
  if (!g_wr_est.nome[0] && n.nome[0]) {   // o nome do servidor so vale se o pedido veio sem nome
    snprintf(g_wr_est.nome, sizeof(g_wr_est.nome), "%s", n.nome);
    mudou = midia = true;
  }
  if (g_wr_est.reconexoes != n.reconexoes) {
    g_wr_est.reconexoes = n.reconexoes;
    mudou = true;
  }
  if (mudou) { ++g_wr_versao; }
  return midia;
}

// Um pedido de estacao nova: esquece a rede velha (sem esperar) e conecta na
// nova, com anel novo. false = o laco tem que sair.
static bool iniciar_estacao(fundo_t* f, bool som, uint32_t* ram_min)
{
  if (som) { sistema_som_fluxo_calar(); }
  esquecer_rede();

  char dono[sizeof(s_app_dono)];
  g_wr_trava.travar();
  s_atual = s_pedida;
  snprintf(dono, sizeof(dono), "%s", s_app_dono);
  g_wr_trava.destravar();

  wr_decod_reiniciar();
  *ram_min = UINT32_MAX;
  {
    Trava::Guarda g(g_wr_trava);
    const bool ativo = g_wr_est.ativo;
    g_wr_est = { };
    g_wr_est.ativo = ativo;
    g_wr_est.fase = WEBRADIO_CONECTANDO;
    snprintf(g_wr_est.uuid, sizeof(g_wr_est.uuid), "%s", s_atual.uuid);
    snprintf(g_wr_est.nome, sizeof(g_wr_est.nome), "%s", s_atual.nome);
    g_wr_est.kbps = s_atual.kbps;
    ++g_wr_versao;
  }
  // O miniplayer passa a abrir quem pediu agora.
  midia_assumir(g_fundo_webradio.nome, dono, &CONTROLES);
  publicar_midia(f, true);
  ESP_LOGI(TAG, "tocando %s", s_atual.nome[0] ? s_atual.nome : s_atual.url);
  return abrir_rede(f);
}

// Pausa de radio ao vivo: cala e DESCONECTA (nao adianta guardar o que ja passou).
static void pausar(fundo_t* f, bool* som)
{
  if (*som) { sistema_som_fluxo_fechar(); *som = false; }
  esquecer_rede();
  definir_fase(WEBRADIO_PAUSADA);
  publicar_midia(f, false);
}

// Voltar da pausa: reconecta no ao vivo de agora.
static bool retomar(fundo_t* f)
{
  wr_decod_reiniciar();
  {
    Trava::Guarda g(g_wr_trava);
    g_wr_est.fase = WEBRADIO_CONECTANDO;
    g_wr_est.erro[0] = '\0';
    ++g_wr_versao;
  }
  publicar_midia(f, true);
  return abrir_rede(f);
}

// ---------------------------------------------------------------------------
// O LACO
// ---------------------------------------------------------------------------
// O que o estado mostra enquanto ainda nao toca: depende do que a rede faz.
static tab5_webradio_fase_t fase_de_espera(wr_rede_fase_t rede)
{
  if (rede == WR_REDE_LENDO) { return WEBRADIO_BUFFERIZANDO; }
  if (rede == WR_REDE_CONECTANDO && reconexoes_agora() == 0) { return WEBRADIO_CONECTANDO; }
  return WEBRADIO_RECONECTANDO;
}

static void laco_webradio(fundo_t* f)
{
  char dono[sizeof(s_app_dono)];
  g_wr_trava.travar();
  snprintf(dono, sizeof(dono), "%s", s_app_dono);
  g_wr_trava.destravar();
  midia_assumir(g_fundo_webradio.nome, dono, &CONTROLES);

  bool tem_estacao = false;
  bool pausada = false;
  bool som = false;             // o alto-falante esta aberto
  bool enchendo = true;         // ainda nao toca: o anel enche ate o alvo
  bool tocou = false;           // ja entregou algum bloco desde que comecou a tocar
  bool gravou_ultima = false;   // a estacao desta sessao ja foi para ultima.m3u
  uint32_t alvo_ms = ALVO_INICIAL_MS;
  int vez = 0;
  medidas_t m = { 0, 0, 0, UINT32_MAX };
  int64_t publicou_us = 0;
  uint32_t hz = 0;
  bool estereo = true;

  while (fundo_rodando(f)) {
    // ---- pedidos ----
    // Proxima/anterior: a vizinha na lista de favoritas vira um pedido de
    // estacao nova (o mesmo dono do miniplayer). Sem favoritas, nada acontece.
    const int pular = s_ped_pular.exchange(0);
    if (pular != 0 && tem_estacao) {
      tab5_webradio_estacao_t viz;
      char dono_atual[sizeof(s_app_dono)];
      g_wr_trava.travar();
      snprintf(dono_atual, sizeof(dono_atual), "%s", s_app_dono);
      g_wr_trava.destravar();
      if (wr_favoritas_vizinha(s_atual.uuid[0] ? s_atual.uuid : s_atual.url, pular, &viz)) {
        tab5_webradio_tocar(&viz, dono_atual);
      }
    }
    if (s_ped_nova.exchange(false)) {
      if (!iniciar_estacao(f, som, &m.ram_min)) { break; }
      tem_estacao = true;
      pausada = false;
      enchendo = true;
      tocou = false;
      gravou_ultima = false;
      alvo_ms = ALVO_INICIAL_MS;
      m.dec_max_us = 0;
      hz = 0;
    }
    if (s_ped_alternar.exchange(false) && tem_estacao) {
      if (pausada) {
        if (!retomar(f)) { break; }
        pausada = false;
        enchendo = true;
        tocou = false;
        alvo_ms = ALVO_INICIAL_MS;
      } else {
        pausar(f, &som);
        pausada = true;
      }
    }
    // Sem estacao pedida (o pedido foi cancelado, ou o laco subiu sem ele): sai
    // quieto, sem mexer no erro nem na fase que outro tenha deixado.
    if (!tem_estacao) { break; }

    // ---- pausada: espera o proximo pedido ----
    // A PAUSA LONGA QUEM ENCERRA E O SISTEMA (ocioso_s): a atividade so e
    // marcada fora da pausa, entao pausada ela corre (kernel/fundo.h).
    if (pausada) {
      if (!fundo_esperar(f, ESPERA_PAUSADA_MS)) { break; }
      continue;
    }
    // Conectando, reconectando, bufferizando ou tocando: o laco esta em uso e o
    // "sem uso" do kernel nao compete com o "estacao fora do ar" da rede.
    fundo_atividade(f);

    // ---- a rede desistiu? ----
    // A fase e lida ANTES de absorver: o erro de uma desistencia ja esta na sessao.
    const wr_rede_fase_t rede = wr_rede_fase(s_rede);
    const bool midia_nova = absorver_rede();
    if (rede == WR_REDE_ERRO) { definir_fase(WEBRADIO_ERRO); break; }
    if (rede == WR_REDE_PARADA) { definir_erro(N_("a rede parou")); definir_fase(WEBRADIO_ERRO); break; }

    // ---- o titulo mudou (ou o nome chegou): barra e pastilha ----
    if (midia_nova) { publicar_midia(f, true); }

    // ---- quanto som ha guardado ----
    wr_anel_t* anel = wr_rede_anel(s_rede);
    uint16_t kbps_real = wr_rede_icy_br(s_rede);
    if (!kbps_real) { kbps_real = wr_decod_kbps(); }
    if (!kbps_real) { kbps_real = s_atual.kbps; }
    const uint32_t kbps = kbps_real ? kbps_real : WR_KBPS_PADRAO;
    const uint32_t bytes_s = kbps * 125u;
    const size_t no_anel = wr_anel_ocupado(anel);
    const size_t guardado = no_anel + wr_decod_pendente();
    const int64_t agora_us = esp_timer_get_time();
    if (agora_us - publicou_us >= PUBLICA_MEDIDAS_US) {
      publicou_us = agora_us;
      m.anel_ms = (uint32_t)((uint64_t)guardado * 1000u / bytes_s);
      m.anel_pct = (uint8_t)((uint64_t)no_anel * 100u / WR_ANEL_BYTES);
      const uint32_t livre = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
      if (livre < m.ram_min) { m.ram_min = livre; }
      publicar_medidas(&m, kbps_real, hz, estereo);
    }

    // ---- ainda nao sincronizou o formato ----
    if (!wr_decod_sincronizado() && !wr_decod_sincronizar(wr_rede_formato_dica(s_rede))) {
      definir_fase(fase_de_espera(rede));
      if (!fundo_esperar(f, 20)) { break; }
      continue;
    }

    // ---- enchendo o anel ate o alvo ----
    if (enchendo) {
      size_t alvo_bytes = (size_t)((uint64_t)bytes_s * alvo_ms / 1000u);
      if (alvo_bytes > ALVO_MAX_BYTES) { alvo_bytes = ALVO_MAX_BYTES; }
      if (guardado < alvo_bytes) {
        definir_fase(fase_de_espera(rede));
        if (!fundo_esperar(f, 20)) { break; }
        continue;
      }
      enchendo = false;
      tocou = false;
      definir_fase(WEBRADIO_TOCANDO);
      publicar_midia(f, true);
      // Comecou a tocar de verdade (so a primeira vez da estacao): vira a ultima.
      if (!gravou_ultima) {
        gravou_ultima = true;
        tab5_webradio_estacao_t ult = s_atual;
        if (!ult.nome[0]) {   // o pedido veio sem nome: vale o que o servidor disse
          Trava::Guarda g(g_wr_trava);
          snprintf(ult.nome, sizeof(ult.nome), "%s", g_wr_est.nome);
        }
        wr_favoritas_gravar_ultima(&ult);
      }
    }

    // ---- tocando ----
    if (!som) {
      if (!sistema_som_fluxo_abrir(2000)) {
        definir_erro(N_("alto-falante ocupado"));
        definir_fase(WEBRADIO_ERRO);
        break;
      }
      som = true;
    }
    if (!sistema_som_fluxo_livre()) {
      if (!fundo_esperar(f, 15)) { break; }
      continue;
    }
    // O anel secou (a fila do alto-falante esvaziou e a rede nao repos): cala e
    // volta a encher, com mais folga.
    if (tocou && sistema_som_fluxo_na_fila() == 0 && no_anel < WR_JANELA_BYTES) {
      ESP_LOGW(TAG, "o som secou: bufferizando %d s", ALVO_SECA_MS / 1000);
      {
        Trava::Guarda g(g_wr_trava);
        ++g_wr_est.secas;
      }
      sistema_som_fluxo_calar();
      enchendo = true;
      alvo_ms = ALVO_SECA_MS;
      definir_fase(fase_de_espera(rede));
      continue;
    }

    const int64_t t0 = esp_timer_get_time();
    const size_t q = wr_decodificar_bloco(s_bloco[vez], &hz, &estereo);
    const uint32_t dec_us = (uint32_t)(esp_timer_get_time() - t0);
    if (q == 0) {   // faltam bytes na janela (ou perdeu a sincronia): espera
      if (!fundo_esperar(f, 20)) { break; }
      continue;
    }
    if (dec_us > m.dec_max_us) { m.dec_max_us = dec_us; }
    if (!sistema_som_fluxo_tocar(s_bloco[vez], q, hz, estereo)) {
      ESP_LOGI(TAG, "o alto-falante foi tomado (pendrive): parando");
      break;
    }
    tocou = true;
    definir_fase(WEBRADIO_TOCANDO);   // volta de uma perda de sincronia, se foi o caso
    vez = (vez + 1) % WR_BLOCOS;
  }

  // ---- saindo: esquece a rede (sem esperar), cala e solta a vaga de midia ----
  esquecer_rede();
  if (som) { sistema_som_fluxo_fechar(); }
  wr_decod_reiniciar();   // fecha o decodificador de AAC
  midia_soltar();
  {
    // O erro fica para a janela mostrar; qualquer outro fim e "parada".
    Trava::Guarda g(g_wr_trava);
    if (g_wr_est.fase != WEBRADIO_ERRO) { g_wr_est.fase = WEBRADIO_PARADA; }
    ++g_wr_versao;
  }
}

// ---------------------------------------------------------------------------
// A PARTE DE FUNDO
// ---------------------------------------------------------------------------
static void liberar(void)
{
  for (int i = 0; i < WR_BLOCOS; ++i) { heap_caps_free(s_bloco[i]); s_bloco[i] = nullptr; }
  wr_decod_liberar();
  if (s_tem_scratch) { minimp3_scratch_soltar(); s_tem_scratch = false; }
}

// Na interface, antes de o kernel subir o laco: a memoria toda, na PSRAM.
// Faltou: solta o que conseguiu e recusa (o kernel nao chama ao_parar). O anel
// nao entra aqui: cada conexao ganha o seu (abrir_rede).
static bool ao_iniciar(void)
{
  bool ok = true;
  for (int i = 0; i < WR_BLOCOS; ++i) {
    s_bloco[i] = (int16_t*)heap_caps_malloc(WR_BLOCO_QUADROS * 2 * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    ok = ok && s_bloco[i];
  }
  ok = ok && wr_decod_alocar();
  if (ok) {
    s_tem_scratch = minimp3_scratch_pegar();   // o scratch do minimp3 e contado: Musica e Radio nao o liberam um do outro
    ok = s_tem_scratch;
  }
  if (!ok) {
    ESP_LOGE(TAG, "sem PSRAM para o radio");
    liberar();
    definir_erro(N_("sem memória"));
    definir_fase(WEBRADIO_ERRO);
    return false;
  }
  // SOM: segura o clock e o repouso para o decodificador; REDE: o Wi-Fi nao cochila.
  sistema_recurso_usar(RECURSO_SOM, WR_NOME);
  sistema_recurso_usar(RECURSO_REDE, WR_NOME);
  return true;
}

static void ao_parar(void)
{
  sistema_recurso_soltar(RECURSO_SOM, WR_NOME);
  sistema_recurso_soltar(RECURSO_REDE, WR_NOME);
  liberar();
  {
    Trava::Guarda g(g_wr_trava);
    if (g_wr_est.fase != WEBRADIO_ERRO) { g_wr_est.fase = WEBRADIO_PARADA; }
    g_wr_est.anel_ms = 0;
    g_wr_est.anel_pct = 0;
    ++g_wr_versao;
  }
  ESP_LOGI(TAG, "parado");
}

// Pilha 6 KB, como a Musica: o anel, a janela e os blocos estao na PSRAM; na
// pilha so ficam as variaveis do laco. Prioridade 5 pelo mesmo motivo dela: o
// laco decodifica um bloco (~0,4 s de som) em uma fracao disso e dorme; abaixo
// da interface e da camera o alto-falante secaria. O perfil: alto-falante e
// radio ligados enquanto roda (o Wi-Fi nao cai com a tela apagada).
const fundo_def_t g_fundo_webradio = {
  .nome       = WR_NOME,
  .corpo      = laco_webradio,
  .pilha      = 6144,
  .perfil     = { .alto_falante = true, .radio = true },
  .ao_iniciar = ao_iniciar,
  .ao_parar   = ao_parar,
  .com_som    = fundo_silencioso,
  .prioridade = 5,
  // Midia: vaga propria (fora das FUNDO_MAX de trabalho). Pausado por mais de
  // 5 min sem atividade, o sistema a fecha.
  .classe     = FUNDO_MIDIA,
  .ocioso_s   = 300,
};
