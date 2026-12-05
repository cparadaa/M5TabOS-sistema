// O app fantasma - ver berry_fantasma.hpp (o desenho do todo).

#include "berry_fantasma.hpp"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "app.h"
#include "tab5_sd.hpp"
#include "tab5_power.hpp"
#include "berry_espelho.hpp"
#include "berry_interno.hpp"

static const char* TAG = "berry.fantasma";

#define FILA_N    16   // entradas do navegador esperando a volta da interface
#define TOQUE_PX  12   // dedo que desce e sobe andando menos que isto e um toque (tocar)

// Uma entrada do navegador: o dedo (x, y, pressionado) ou uma tecla.
enum { E_DEDO, E_TECLA };
typedef struct {
  uint8_t      tipo;
  int          x, y;
  bool         p;
  tab5_tecla_t tecla;
} entrada_t;

// QUEM MEXE EM QUE
//   s_trava (mutex): abrir, fechar e o gancho da volta - o estado do fantasma
//     (s_app, s_ctx_f, s_sprite, s_timer, s_ativo). O gancho so tenta pegar (sem
//     esperar): se abrir/fechar estao em curso, pula a volta.
//   s_mux (spinlock curto): a fila e os pedidos de quadro, que qualquer tarefa
//     (servidor web, script na tarefa do Berry, esp_timer) escreve.
static SemaphoreHandle_t s_trava = nullptr;
static portMUX_TYPE      s_mux = portMUX_INITIALIZER_UNLOCKED;

static volatile bool     s_ativo = false;
static volatile bool     s_pausado = false;       // a pagina do navegador esta escondida: o fantasma espera
static bool              s_estava_pausado = false; // so a volta mexe: ao sair da pausa, o dt nao conta o tempo parado
static berry_app_t       s_app;
static contexto_t        s_ctx_f;                 // o contexto do fantasma (nao o da janela)
static lgfx::LGFX_Sprite* s_sprite = nullptr;     // onde o desenhar() desenha (PSRAM)
static esp_timer_handle_t s_timer = nullptr;      // vence a cada app->periodo (so acorda a interface)
static bool              s_montou_sd = false;     // o fantasma segura uma referencia do cartao

static entrada_t s_fila[FILA_N];
static int       s_ini = 0, s_qtd = 0;
static bool      s_pede = false;          // alguem pediu um quadro
static bool      s_pede_tudo = false;     // ...completo (tudo = true)
static bool      s_venceu = false;        // o periodo venceu

// Daqui para baixo: so o gancho da volta (e a abertura, antes dele existir).
static bool    s_baixo = false;           // o dedo esta pressionado
static int     s_x0 = 0, s_y0 = 0;        // onde desceu
static int     s_desl = 0;                // o quanto se afastou de la, no maximo
static int64_t s_t_quadro_us = 0;
static volatile float s_dt = 0.016f;

bool berry_fantasma_ativo(void) { return s_ativo; }
float berry_fantasma_dt(void)   { return s_dt; }

// ---------------------------------------------------------------------------
// AS ENTRADAS (qualquer tarefa): enfileiram e acordam a interface
// ---------------------------------------------------------------------------
static void empilhar(const entrada_t& e)
{
  portENTER_CRITICAL(&s_mux);
  bool guardou = false;
  // Dedo andando enquanto a interface nao pegou o anterior: fica so a posicao mais nova.
  if (e.tipo == E_DEDO && e.p && s_qtd > 0) {
    entrada_t& ultima = s_fila[(s_ini + s_qtd - 1) % FILA_N];
    if (ultima.tipo == E_DEDO && ultima.p) { ultima = e; guardou = true; }
  }
  if (!guardou && s_qtd < FILA_N) {   // cheia: a nova se perde (o dedo andando se refaz sozinho)
    s_fila[(s_ini + s_qtd) % FILA_N] = e;
    ++s_qtd;
  }
  portEXIT_CRITICAL(&s_mux);
  sistema_acordar_interface();
}

void berry_fantasma_dedo(int x, int y, bool pressionado)
{
  if (!s_ativo) { return; }
  entrada_t e = {};
  e.tipo = E_DEDO; e.x = x; e.y = y; e.p = pressionado;
  empilhar(e);
}

void berry_fantasma_tecla(const tab5_tecla_t* ev)
{
  if (!s_ativo || !ev) { return; }
  entrada_t e = {};
  e.tipo = E_TECLA; e.tecla = *ev;
  empilhar(e);
}

void berry_fantasma_redesenhar(bool completo)
{
  if (!s_ativo) { return; }
  portENTER_CRITICAL(&s_mux);
  s_pede = true;
  if (completo) { s_pede_tudo = true; }
  portEXIT_CRITICAL(&s_mux);
  sistema_acordar_interface();
}

// O periodo venceu (tarefa do esp_timer): so marca e acorda. Em repouso nem
// acorda - a volta acordada nao existe ali, e acordar o P4 a cada periodo era
// gasto a toa; o quadro sai quando a tela voltar.
static void periodo_venceu(void*)
{
  portENTER_CRITICAL(&s_mux);
  s_venceu = true;
  portEXIT_CRITICAL(&s_mux);
  if (!tab5_power_em_repouso()) { sistema_acordar_interface(); }
}

// ---------------------------------------------------------------------------
// O GANCHO DA VOLTA (na tarefa de interface, com a tela acordada)
// ---------------------------------------------------------------------------
static bool pegar(entrada_t* e)
{
  bool ok = false;
  portENTER_CRITICAL(&s_mux);
  if (s_qtd > 0) {
    *e = s_fila[s_ini];
    s_ini = (s_ini + 1) % FILA_N;
    --s_qtd;
    ok = true;
  }
  portEXIT_CRITICAL(&s_mux);
  return ok;
}

// O dedo do navegador como o do sistema: dedo(x, y, pressionado) enquanto esta
// na tela (e uma vez ao sair) e tocar(x, y) se desceu e subiu quase no mesmo lugar.
// true = chamou o script (precisa de quadro novo).
static bool entregar_dedo(const entrada_t& e)
{
  bool chamou = false;
  if (e.p) {
    if (!s_baixo) { s_baixo = true; s_x0 = e.x; s_y0 = e.y; s_desl = 0; }
    const int dx = abs(e.x - s_x0), dy = abs(e.y - s_y0);
    if (dx > s_desl) { s_desl = dx; }
    if (dy > s_desl) { s_desl = dy; }
  }
  if ((s_app.funcs & F_DEDO) && !s_app.erro[0] && (e.p || s_app.dedo_antes)) {
    s_app.dedo_antes = e.p;
    berry_evento(&s_app, &s_ctx_f, EV_DEDO, false, e.x, e.y, nullptr, e.p);
    chamou = true;
  }
  if (!e.p && s_baixo) {
    s_baixo = false;
    if (s_desl < TOQUE_PX && (s_app.funcs & F_TOCAR) && !s_app.erro[0]) {
      berry_evento(&s_app, &s_ctx_f, EV_TOCAR, false, e.x, e.y);
      chamou = true;
    }
  }
  return chamou;
}

static bool entregar(const entrada_t& e)
{
  if (e.tipo == E_DEDO) { return entregar_dedo(e); }
  if (!(s_app.funcs & F_TECLA) || s_app.erro[0]) { return false; }
  berry_evento(&s_app, &s_ctx_f, EV_TECLA, false, 0, 0, e.tecla.texto, e.tecla.codigo);
  return true;
}

// Um quadro: o desenhar() no sprite, do QUADRO_INICIO ao QUADRO_FIM do navegador.
// 'erro_novo': o script parou desde o ultimo quadro (a mensagem vai ao navegador).
static void quadro(bool tudo, bool erro_novo)
{
  const bool ao_vivo = berry_espelho_ativo();
  const int l = s_ctx_f.tela_a.largura, a = s_ctx_f.tela_a.altura;
  if (s_app.erro[0]) {   // parado: so a mensagem, e so quando ha algo novo para o navegador
    if (ao_vivo && (tudo || erro_novo)) {
      berry_espelho_quadro_inicio(l, a, true);
      espelhar_erro(&s_app);
      berry_espelho_quadro_fim();
    }
    return;
  }
  if (!(s_app.funcs & F_DESENHAR)) { return; }
  const int64_t agora = esp_timer_get_time();
  float dt = (agora - s_t_quadro_us) / 1e6f;
  if (dt < 0.001f) { dt = 0.001f; }
  s_dt = dt;
  s_t_quadro_us = agora;
  // Como o desenhar_i do sistema: o quadro chega limpo, salvo acumulando (tudo = false).
  if (tudo || !s_app.acumular) { s_sprite->fillScreen(TFT_BLACK); tudo = true; }
  if (ao_vivo) { berry_espelho_quadro_inicio(l, a, tudo); }
  s_ctx_f.tela_d = s_sprite;
  berry_evento(&s_app, &s_ctx_f, EV_DESENHAR, tudo);
  if (s_app.erro[0] && ao_vivo) { espelhar_erro(&s_app); }   // parou neste quadro: a mensagem no lugar do desenho
  if (ao_vivo) { berry_espelho_quadro_fim(); }
}

// Quanto falta para o proximo quadro por periodo (0 = so por evento).
static void armar_periodo(int64_t inicio_us)
{
  esp_timer_stop(s_timer);   // erro se parado: nao importa
  if (!s_app.periodo || s_app.erro[0]) { return; }
  int64_t falta_us = (int64_t)s_app.periodo * 1000 - (esp_timer_get_time() - inicio_us);
  if (falta_us < 1000) { falta_us = 1000; }
  esp_timer_start_once(s_timer, (uint64_t)falta_us);
}

static void volta(uint32_t)
{
  // Pausado (pagina escondida): nao entrega nada nem desenha; a fila espera a volta.
  if (s_pausado) { s_estava_pausado = true; return; }
  if (s_estava_pausado) {
    s_estava_pausado = false;
    s_t_quadro_us = esp_timer_get_time();   // o primeiro quadro depois da pausa nao ve um dt de minutos
  }
  // Nada pedido: nem pega a trava (a maioria das voltas e assim).
  portENTER_CRITICAL(&s_mux);
  const bool ha = s_qtd > 0 || s_pede || s_venceu;
  portEXIT_CRITICAL(&s_mux);
  if (!ha || !s_trava || xSemaphoreTake(s_trava, 0) != pdTRUE) { return; }
  if (s_ativo) {
    const int64_t inicio = esp_timer_get_time();
    bool pede, tudo, venceu;
    portENTER_CRITICAL(&s_mux);
    pede = s_pede; tudo = s_pede_tudo; venceu = s_venceu;
    s_pede = s_pede_tudo = s_venceu = false;
    portEXIT_CRITICAL(&s_mux);
    const bool tinha_erro = s_app.erro[0] != 0;
    bool mexeu = false;
    entrada_t e;
    while (pegar(&e)) { if (entregar(e)) { mexeu = true; } }   // parado, entregar() descarta
    const bool erro_novo = !tinha_erro && s_app.erro[0];   // um evento parou o script
    if (pede || venceu || mexeu || erro_novo) {
      quadro(tudo, erro_novo);
      if (!tinha_erro && s_app.erro[0]) { ESP_LOGW(TAG, "%s: %s", s_app.nome, s_app.erro); }   // evento ou desenhar()
      armar_periodo(inicio);
    }
  }
  xSemaphoreGive(s_trava);
}

// ---------------------------------------------------------------------------
// ABRIR E FECHAR
// ---------------------------------------------------------------------------
// Solta tudo o que o fantasma segura (com a trava). Pode ser chamada com o
// fantasma meio aberto: cada coisa so se solta se existe.
static void liberar(void)
{
  if (s_timer) { esp_timer_stop(s_timer); esp_timer_delete(s_timer); s_timer = nullptr; }
  if (s_sprite) { s_sprite->deleteSprite(); delete s_sprite; s_sprite = nullptr; }
  if (s_montou_sd) { tab5_sd_desmontar(); s_montou_sd = false; }
  sistema_manter_acordado(SISTEMA_ACORDADO_NAVEGADOR, false);
  portENTER_CRITICAL(&s_mux);
  s_ini = s_qtd = 0;
  s_pede = s_pede_tudo = s_venceu = false;
  portEXIT_CRITICAL(&s_mux);
}

// Fecha o fantasma (com a trava): o script ve fechar(), a maquina e as camadas somem.
static void fechar_travado(void)
{
  sistema_volta_tirar(volta);   // a volta nao chama mais (uma em curso espera na trava)
  s_ativo = false;
  s_ctx_f.tela_d = nullptr;
  berry_evento(&s_app, &s_ctx_f, EV_FECHAR);
  liberar();
  ESP_LOGI(TAG, "fantasma fechado: %s", s_app.nome);
}

static bool abrir_travado(const char* arquivo, char* erro, size_t n)
{
  if (berry_apps_janela_aberta()) {
    snprintf(erro, n, "feche o app Berry aberto no Tab5");
    return false;
  }
  const area_t area = sistema_area();
  s_sprite = new lgfx::LGFX_Sprite();
  s_sprite->setColorDepth(lgfx::color_depth_t::rgb565_nonswapped);   // o formato da tela, como as camadas
  s_sprite->setPsram(true);
  if (!s_sprite->createSprite(area.largura, area.altura)) {
    snprintf(erro, n, "sem memoria para a tela do navegador");
    liberar();
    return false;
  }
  s_sprite->fillScreen(TFT_BLACK);
  // O cartao fica montado enquanto o fantasma existir (o script le e grava nele): o pendrive recusa.
  char pasta[96], caminho[160];
  s_montou_sd = tab5_sd_montar();
  if (!s_montou_sd || !tab5_sd_pasta(BERRY_PASTA, pasta, sizeof(pasta))) {
    snprintf(erro, n, "sem cartao");
    liberar();
    return false;
  }
  snprintf(caminho, sizeof(caminho), "%s/%s", pasta, arquivo);
  berry_app_de_arquivo(&s_app, caminho);
  s_ctx_f = contexto_t{};
  s_ctx_f.app = &s_app;
  s_ctx_f.fantasma = true;
  s_ctx_f.tela_a = area_t{ 0, 0, area.largura, area.altura };   // a area do fantasma: o sprite inteiro
  const esp_timer_create_args_t args = { periodo_venceu, nullptr, ESP_TIMER_TASK, "fantasma", false };
  if (esp_timer_create(&args, &s_timer) != ESP_OK) {
    snprintf(erro, n, "sem temporizador");
    liberar();
    return false;
  }
  s_dt = 0.016f;
  s_t_quadro_us = esp_timer_get_time();
  s_baixo = false;
  s_pausado = false;
  s_estava_pausado = false;
  berry_evento(&s_app, &s_ctx_f, EV_ABRIR);
  if (s_app.erro[0]) {   // quem pediu ve o erro na resposta: nao fica nada rodando
    snprintf(erro, n, "%s", s_app.erro);
    berry_evento(&s_app, &s_ctx_f, EV_FECHAR);
    liberar();
    return false;
  }
  portENTER_CRITICAL(&s_mux);
  s_pede = s_pede_tudo = true;   // o primeiro quadro, completo
  portEXIT_CRITICAL(&s_mux);
  s_ativo = true;
  if (!sistema_volta_registrar(volta)) {
    snprintf(erro, n, "a interface nao tem vaga para o app no navegador");
    fechar_travado();
    return false;
  }
  // A TELA DO TAB5 FICA ACESA enquanto o app roda no navegador: em repouso a
  // interface nao chama a volta e o app congelaria (mexer no navegador nao
  // conta como toque). Solto em liberar().
  sistema_manter_acordado(SISTEMA_ACORDADO_NAVEGADOR, true);
  ESP_LOGI(TAG, "fantasma aberto: %s (%dx%d)", s_app.nome, area.largura, area.altura);
  sistema_acordar_interface();
  return true;
}

bool berry_fantasma_abrir(const char* arquivo, char* erro, size_t n)
{
  erro[0] = 0;
  if (!s_trava) { s_trava = xSemaphoreCreateMutex(); }
  if (!s_trava) { snprintf(erro, n, "sem memoria"); return false; }
  xSemaphoreTake(s_trava, portMAX_DELAY);
  if (s_ativo) { fechar_travado(); }   // rodar de novo: o antigo sai antes
  const bool ok = abrir_travado(arquivo, erro, n);
  xSemaphoreGive(s_trava);
  return ok;
}

void berry_fantasma_fechar(void)
{
  if (!s_trava) { return; }   // nunca abriu
  xSemaphoreTake(s_trava, portMAX_DELAY);
  if (s_ativo) { fechar_travado(); }
  xSemaphoreGive(s_trava);
}

void berry_fantasma_pausar(bool pausa)
{
  if (!s_trava) { return; }   // nunca abriu
  xSemaphoreTake(s_trava, portMAX_DELAY);
  if (s_ativo && s_pausado != pausa) {
    s_pausado = pausa;
    // Pausado: sem periodo (o temporizador para) e sem manter a tela acesa por causa do navegador.
    if (pausa) { esp_timer_stop(s_timer); }   // erro se ja parado: nao importa
    sistema_manter_acordado(SISTEMA_ACORDADO_NAVEGADOR, !pausa);
    ESP_LOGI(TAG, "fantasma %s", pausa ? "pausado (pagina escondida)" : "de volta");
  }
  xSemaphoreGive(s_trava);
}
