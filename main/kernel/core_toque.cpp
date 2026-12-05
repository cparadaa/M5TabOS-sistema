// CORE - o toque: a politica do sistema sobre o GT911 (o que fazer quando o
// vigia pede leitura forcada, quando esperar o pino e quando ler toda volta),
// os dedos da ultima amostra e a bancada que simula toque, gesto e abertura de
// app pelo console. O vigia, a lupa, o raio-x, o reinicio e o pino do chip
// estao em hal/tab5_toque_gt911 (defeito de hardware se trata no HAL). Partido
// de core.cpp (o motor); o que as partes compartilham esta em core_interno.hpp.

#include "esp_log.h"
#include "core_interno.hpp"
#include "tab5_toque_gt911.hpp"
#include "tab5_tempo.hpp"

// O vigia e a lupa vivem no HAL; aqui so se traduz o "forcar leitura" dele na
// bandeira do kernel (s_toque_pulso), lida por ajustar_leitura_do_toque.
void vigiar_toque(uint32_t t, bool tocando)
{
  if (tab5_gt911_vigiar(t, tocando, s_pulsos)) { s_toque_pulso = true; }
}

void lupa_toque(uint32_t t, bool tocando)
{
  (void)tocando;
  tab5_gt911_lupa(t);
}

// Pedido do console (outra tarefa): so a bandeira; quem reinicia e a
// interface, em vigiar_toque_repouso (roda em toda volta, acesa ou nao).
static std::atomic<bool> s_pedir_reinicio{false};
void sistema_pedir_reinicio_toque(void)
{
  s_pedir_reinicio = true;
  sistema_acordar_interface();
}

// Raio-x do GT911 (console 'toque regs'): mesma ideia, so a bandeira.
static std::atomic<bool> s_pedir_regs{false};
void sistema_pedir_regs_toque(void)
{
  s_pedir_regs = true;
  sistema_acordar_interface();
}

// O mudo em repouso e os pedidos do console, em toda volta da interface.
void vigiar_toque_repouso(uint32_t t, bool tocando, bool em_repouso)
{
  if (s_pedir_regs.exchange(false)) { tab5_gt911_raio_x(s_pulsos); }
  if (s_pedir_reinicio.exchange(false)) {
    ESP_LOGW("toque", "reinicio do GT911 pedido pelo console");
    tab5_gt911_reiniciar_e_contar();
    s_toque_pulso = true;
  }
  if (tab5_gt911_vigiar_repouso(t, tocando, s_pulsos, em_repouso)) { s_toque_pulso = true; }
}

// LEITURA CONTINUA ENQUANTO SE DIGITA ('continuo'): o porque (o descarte do
// driver com mais de 128 ms) esta em tab5_gt911_esperar_pino, no HAL.
// COM O TECLADO ABERTO (navegacao travada), a leitura vai ao I2C em toda volta
// e a volta nunca dorme mais que TOQUE_FRESCO_MS: o driver fica sempre no
// caminho simples. Sem dedo, cada volta e uma leitura de status (o GT911 diz
// "nada novo" e o driver nao espera). Fora do teclado, como antes: a tela
// parada dorme ate o pino.
void ajustar_leitura_do_toque(bool continuo)
{
  // Sem toque ou sem GT911 nada a fazer e o pulso NAO e zerado (so o driver
  // do GT911 olha o pino).
  if (!M5.Display.touch() || !tab5_painel_toque_gt911()) { return; }
  const bool pulso = s_toque_pulso;
  s_toque_pulso = false;   // antes da leitura: um pulso durante ela vale para a proxima
  // Com o dedo remoto no ar nao ha pino a esperar: ele nao pulsa o GT911.
  tab5_gt911_esperar_pino(!(s_dedo_na_tela || pulso || continuo || dedo_remoto_ativo()));
}

// DEDO REMOTO (sistema_dedo_remoto em app.h): o navegador vira um dedo na
// tela. Outra tarefa (o WebSocket) so grava o estado aqui; quem o entrega ao
// resto do sistema e a interface, em dedo_remoto_ler, como se fosse o GT911.
static std::atomic<int>      s_dr_x{0}, s_dr_y{0};
static std::atomic<bool>     s_dr_pressionado{false};
static std::atomic<bool>     s_dr_baixou{false};   // houve uma descida ainda nao entregue
static std::atomic<uint32_t> s_dr_ms{0};           // a ultima atualizacao recebida
// Sem atualizacao por este tempo o dedo solta sozinho (a aba fechou no meio).
#define DEDO_REMOTO_VALIDADE_MS 1000

void sistema_dedo_remoto(int x, int y, bool pressionado)
{
  s_dr_x = x;
  s_dr_y = y;
  // A descida fica anotada a parte: um toque que desce e sobe entre duas
  // voltas da interface ainda e entregue (uma volta pressionado, e a seguinte
  // ja solto), senao o clique rapido sumiria.
  if (pressionado && !s_dr_pressionado) { s_dr_baixou = true; }
  s_dr_pressionado = pressionado;
  s_dr_ms = tab5_agora_ms();
  sistema_acordar_interface();
}

bool dedo_remoto_ativo(void) { return s_dr_pressionado || s_dr_baixou; }

// Chamado uma vez por volta da interface, depois do M5.update. true = ha um
// dedo remoto na tela nesta volta, em (*x,*y) de tela. O dedo real tem
// preferencia: com ele na tela o remoto e descartado (o navegador volta a
// valer com uma descida nova, depois que o real sair).
bool dedo_remoto_ler(uint32_t t, bool dedo_real, int* x, int* y)
{
  if (dedo_real) {
    s_dr_pressionado = false;
    s_dr_baixou = false;
    return false;
  }
  if (s_dr_pressionado && (t - s_dr_ms) > DEDO_REMOTO_VALIDADE_MS) { s_dr_pressionado = false; }
  if (!(s_dr_baixou.exchange(false) || s_dr_pressionado)) { return false; }
  *x = s_dr_x;
  *y = s_dr_y;
  return true;
}

// Os dedos da ultima amostra (ver sistema_toques em app.h). So a tarefa de
// interface escreve e so ela le (dentro do ao_tocar_nivel): sem trava.
sistema_toque_t s_toques[SISTEMA_TOQUES_MAX];
int             s_n_toques = 0;

// O toque em curso ja foi tratado por nivel (sistema_consumir_toque, app.h).
// Lido e zerado pelo reconhecedor do clique, na soltura.
bool s_toque_consumido = false;
void sistema_consumir_toque(void) { s_toque_consumido = true; }

int sistema_toques(sistema_toque_t* out, int max)
{
  const int n = s_n_toques < max ? s_n_toques : max;
  for (int i = 0; i < n; ++i) { out[i] = s_toques[i]; }
  return n;
}
// BANCADA: toque e abertura de app pedidos pelo console (outra tarefa). A
// interface consome na volta seguinte, como se o dedo tivesse tocado - para
// testar uma tela pela serial sem ninguem no aparelho.
volatile int s_sim_x = -1, s_sim_y = -1;
const app_t* volatile s_sim_abrir = nullptr;
volatile bool s_sim_fechar = false;
void sistema_simular_toque(int x, int y) { s_sim_y = y; s_sim_x = x; }
volatile int s_simg[4];
volatile bool s_simg_pedido = false;
void sistema_simular_gesto(int x0, int y0, int x1, int y1)
{
  s_simg[0] = x0; s_simg[1] = y0; s_simg[2] = x1; s_simg[3] = y1;
  s_simg_pedido = true;
  sistema_acordar_interface();
}
void sistema_simular_abrir(const app_t* app) { if (app) { s_sim_abrir = app; } else { s_sim_fechar = true; } }
