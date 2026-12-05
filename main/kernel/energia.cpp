// GERENTE DE ENERGIA (ADR-004 fase 2) - a politica. O mecanismo e hal/tab5_power.
// O modo de 4 estados, a ultima transicao guardada e os pedidos com dono e prazo.

#include "energia.hpp"
#include "tab5_power.hpp"
#include "tab5_caixa_preta.hpp"   // diagnostico do ADR-004
#include "tab5_log.hpp"            // tab5_log_descarregar_logo
#include "tab5_tempo.hpp"
#include "tab5_mutex.hpp"
#include "internal.hpp"
#include "core_interno.hpp"
#include "tab5_wifi.hpp"
#include "tab5_energia_medidas.hpp"   // tab5_energia_sonos_no_repouso
#include "recursos.h"                  // recursos_resumo
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <atomic>
#include <string.h>
#include <stdio.h>

static const char* TAG = "energia";

static Trava s_energia;   // FOLHA do gerente: a transicao guardada (5a) e os pedidos (5b). Nunca junto de s_vez (I2C).
static energia_transicao_t s_ultima = { };
static std::atomic<int> s_forcar_mhz{0};   // teto pedido por 'energia repouso <mhz>' (0 = nada)

// PEDIDOS: um por par (tipo, dono). A tabela mora na PSRAM (so tarefas a tocam);
// as contas e os handles das travas ficam na RAM interna.
EXT_RAM_BSS_ATTR static energia_pedido_t s_ped[ENERGIA_PEDIDOS_MAX];
static bool     s_vale[ENERGIA_PEDIDOS_MAX];
static uint32_t s_conta[ENERGIA_N];   // escrito sob s_energia; lido com __atomic_load_n
static esp_pm_lock_handle_t s_trava_sem_sono = nullptr, s_trava_cpu_max = nullptr;
static bool s_pega[ENERGIA_N];        // a trava do IDF esta pega (SEM_SONO, CPU_MAX)

// POR QUE NAO DORMIU (5c): escrito so pela ui, sob s_energia; lido por qualquer tarefa.
static char     s_barrou[96] = "";
static uint32_t s_armou_ms = 0;
static bool     s_conferido = true;   // true = nada a conferir (ainda nao armou)
static bool     s_sono_leve_armado = false;

void energia_transicao(tab5_modo_t novo, const char* motivo)
{
  if (!sistema_na_interface()) {   // erro de quem chamou: transicao so na ui
    ESP_LOGE(TAG, "transicao para %s fora da tarefa ui - recusada", tab5_power_modo_nome(novo));
    return;
  }
  const tab5_modo_t de = tab5_power_modo();
  s_energia.travar();
  s_ultima.de = de; s_ultima.para = novo; s_ultima.ms = tab5_agora_ms() | 1u;
  strlcpy(s_ultima.motivo, motivo ? motivo : "", sizeof(s_ultima.motivo));
  s_energia.destravar();
  tab5_power_modo_definir(novo);
  tab5_cx_modo((uint8_t)novo);   // caixa-preta (ADR-004)
  ESP_LOGI(TAG, "%s -> %s (%s)", tab5_power_modo_nome(de), tab5_power_modo_nome(novo), motivo ? motivo : "");
  tab5_log_descarregar_logo();   // diagnostico do ADR-004: o log da transicao nao pode se perder
}

void energia_ultima_transicao(energia_transicao_t* out)
{ s_energia.travar(); *out = s_ultima; s_energia.destravar(); }

void energia_pedir_repouso_forcado(int mhz) { s_forcar_mhz.store(mhz); sistema_acordar_interface(); }
int  energia_pegar_repouso_forcado(void)     { return s_forcar_mhz.exchange(0); }

// ---------------------------------------------------------------------------
// PEDIDOS COM DONO E PRAZO
// ---------------------------------------------------------------------------

const char* energia_tipo_nome(energia_tipo_t t)
{
  switch (t) {
    case ENERGIA_TELA_ACESA: return "TELA_ACESA";
    case ENERGIA_SEM_SONO:   return "SEM_SONO";
    case ENERGIA_RECEPTOR:   return "RECEPTOR";
    case ENERGIA_REDE:       return "REDE";
    case ENERGIA_CPU_MAX:    return "CPU_MAX";
    default:                 break;
  }
  return "?";
}

// APLICA UM TIPO quando a conta passa de 0->1 (ligar) ou 1->0. NA FOLHA: nada
// aqui bloqueia - esp_pm_lock_* so usa o spinlock interno do IDF; os bits do
// Wi-Fi sao atomicos e o aviso a tarefa dele e xQueueSend com espera 0.
static void aplicar_tipo(energia_tipo_t t, bool ligar)
{
#if CONFIG_PM_ENABLE
  if (t == ENERGIA_SEM_SONO || t == ENERGIA_CPU_MAX) {
    esp_pm_lock_handle_t* h = (t == ENERGIA_SEM_SONO) ? &s_trava_sem_sono : &s_trava_cpu_max;
    if (!*h) {   // nasce na primeira vez, aqui dentro: sem corrida de criacao
      esp_pm_lock_create(t == ENERGIA_SEM_SONO ? ESP_PM_NO_LIGHT_SLEEP : ESP_PM_CPU_FREQ_MAX, 0,
                         t == ENERGIA_SEM_SONO ? "energia_sem_sono" : "energia_cpu_max", h);
    }
    if (*h && ligar != s_pega[t]) {
      if (ligar) { esp_pm_lock_acquire(*h); } else { esp_pm_lock_release(*h); }
      s_pega[t] = ligar;
    }
  }
#endif
  if (t == ENERGIA_RECEPTOR) { tab5_wifi_manter_acordado(TAB5_ACORDADO_RECURSOS, ligar); }
  if (t == ENERGIA_REDE)     { tab5_wifi_precisar(TAB5_PRECISA_RECURSOS, ligar); }
  // TELA_ACESA: nada a aplicar - a ui le energia_conta(ENERGIA_TELA_ACESA).
}

// Acha o pedido valido (tipo, dono). SO com a folha na mao. -1 = nao existe.
static int achar(energia_tipo_t tipo, const char* dono)
{
  for (int i = 0; i < ENERGIA_PEDIDOS_MAX; ++i) {
    if (s_vale[i] && s_ped[i].tipo == tipo && strncmp(s_ped[i].dono, dono, ENERGIA_DONO_MAX - 1) == 0) { return i; }
  }
  return -1;
}

// Tira o pedido i e aplica o tipo se a conta zerou. SO com a folha na mao.
static void soltar_indice(int i)
{
  const energia_tipo_t t = (energia_tipo_t)s_ped[i].tipo;
  s_vale[i] = false;
  const uint32_t c = s_conta[t] - 1;
  __atomic_store_n(&s_conta[t], c, __ATOMIC_RELEASE);
  if (c == 0) { aplicar_tipo(t, false); }
}

bool energia_pedir(energia_tipo_t tipo, const char* dono, bool sim, uint32_t prazo_ms)
{
  if ((unsigned)tipo >= ENERGIA_N || !dono) { return false; }
  tab5_cx_pedido((uint8_t)tipo, sim);   // caixa-preta (ADR-004)
  const uint32_t agora = tab5_agora_ms();
  bool ok = true, criou = false, soltou = false;

  s_energia.travar();
  int i = achar(tipo, dono);
  if (sim && i < 0) {
    for (int k = 0; k < ENERGIA_PEDIDOS_MAX; ++k) { if (!s_vale[k]) { i = k; break; } }
    if (i < 0) {
      ok = false;
    } else {
      s_ped[i].tipo = (uint8_t)tipo;
      strlcpy(s_ped[i].dono, dono, sizeof(s_ped[i].dono));
      s_ped[i].desde_ms = agora;
      s_vale[i] = true;
      criou = true;
      const uint32_t c = s_conta[tipo] + 1;
      __atomic_store_n(&s_conta[tipo], c, __ATOMIC_RELEASE);
      if (c == 1) { aplicar_tipo(tipo, true); }
    }
  }
  if (sim && ok) { s_ped[i].vence_ms = prazo_ms ? ((agora + prazo_ms) | 1u) : 0; }
  if (!sim && i >= 0) { soltar_indice(i); soltou = true; }
  s_energia.destravar();

  // Fora da folha: log e acordar a ui.
  if (!ok) {
    ESP_LOGE(TAG, "sem vaga para %s de %s (%d pedidos)", energia_tipo_nome(tipo), dono, ENERGIA_PEDIDOS_MAX);
  }
  if (criou && tipo == ENERGIA_TELA_ACESA && tab5_power_em_repouso()) {
    // Pedido novo com a tela apagada: impedir o PROXIMO repouso nao basta - o
    // atual segue com o clock no piso e a pessoa sem ver nada. Acorda.
    s_pedir_acordar = true;
    sistema_acordar_interface();
  }
  if (criou || soltou) {   // so em debug: o cochilo pede a cada segundo
    ESP_LOGD(TAG, "%s %s de %s", criou ? "pedido" : "solto", energia_tipo_nome(tipo), dono);
  }
  return ok;
}

// Solta todos os pedidos (tipo, dono que comeca pelo prefixo). Log fora da folha.
int energia_soltar_prefixo(energia_tipo_t tipo, const char* prefixo)
{
  if ((unsigned)tipo >= ENERGIA_N || !prefixo) { return 0; }
  const size_t n = strlen(prefixo);
  int soltos = 0;
  s_energia.travar();
  for (int i = 0; i < ENERGIA_PEDIDOS_MAX; ++i) {
    if (s_vale[i] && s_ped[i].tipo == tipo && strncmp(s_ped[i].dono, prefixo, n) == 0) {
      soltar_indice(i);
      ++soltos;
    }
  }
  s_energia.destravar();
  if (soltos > 0) { ESP_LOGD(TAG, "solto %d de %s com prefixo '%s'", soltos, energia_tipo_nome(tipo), prefixo); }
  return soltos;
}

uint32_t energia_conta(energia_tipo_t tipo)
{
  if ((unsigned)tipo >= ENERGIA_N) { return 0; }
  return __atomic_load_n(&s_conta[tipo], __ATOMIC_ACQUIRE);
}

bool energia_tem(energia_tipo_t tipo, const char* dono)
{
  if ((unsigned)tipo >= ENERGIA_N || !dono) { return false; }
  s_energia.travar();
  const bool r = achar(tipo, dono) >= 0;
  s_energia.destravar();
  return r;
}

bool energia_tem_prefixo(energia_tipo_t tipo, const char* prefixo)
{
  if ((unsigned)tipo >= ENERGIA_N || !prefixo) { return false; }
  const size_t n = strlen(prefixo);
  bool r = false;
  s_energia.travar();
  for (int i = 0; i < ENERGIA_PEDIDOS_MAX && !r; ++i) {
    r = s_vale[i] && s_ped[i].tipo == tipo && strncmp(s_ped[i].dono, prefixo, n) == 0;
  }
  s_energia.destravar();
  return r;
}

int energia_pedidos(energia_pedido_t* out, int max)
{
  int n = 0;
  s_energia.travar();
  for (int i = 0; i < ENERGIA_PEDIDOS_MAX && n < max; ++i) {
    if (s_vale[i]) { out[n++] = s_ped[i]; }
  }
  s_energia.destravar();
  return n;
}

bool energia_trava_pega(energia_tipo_t t)
{
  if (t != ENERGIA_SEM_SONO && t != ENERGIA_CPU_MAX) { return false; }
  s_energia.travar();
  const bool r = s_pega[t];
  s_energia.destravar();
  return r;
}

// A cada volta da ui: solta os pedidos cujo prazo venceu.
void energia_volta(uint32_t agora)
{
  uint8_t tipos[4]; char donos[4][ENERGIA_DONO_MAX];
  int n = 0;
  s_energia.travar();
  for (int i = 0; i < ENERGIA_PEDIDOS_MAX && n < 4; ++i) {
    if (s_vale[i] && s_ped[i].vence_ms && (int32_t)(s_ped[i].vence_ms - agora) <= 0) {
      tipos[n] = s_ped[i].tipo;
      strlcpy(donos[n], s_ped[i].dono, ENERGIA_DONO_MAX);
      ++n;
      soltar_indice(i);
    }
  }
  s_energia.destravar();
  for (int k = 0; k < n; ++k) {
    ESP_LOGI(TAG, "pedido vencido: %s de %s", energia_tipo_nome((energia_tipo_t)tipos[k]), donos[k]);
  }

  // 3 s depois de armar o repouso: se o sono leve esta ligado, ninguem nosso o
  // segura e mesmo assim nao houve nenhum sono, a causa e uma trava de terceiro.
  // Leituras baratas e atomicas ANTES da folha; so grava o texto sob ela.
  if (tab5_power_modo() != TAB5_MODO_REPOUSO) { return; }
  bool conferir = false;
  s_energia.travar();
  if (!s_conferido && (int32_t)(agora - s_armou_ms) >= 3000) {
    s_conferido = true;
    if (s_sono_leve_armado && energia_conta(ENERGIA_SEM_SONO) == 0 && tab5_energia_sonos_no_repouso() == 0) {
      strlcpy(s_barrou, "nenhum sono em 3 s sem pedido nosso: trava de terceiro (ver travas de PM; ex.: cabo no PC/USJ)",
              sizeof(s_barrou));
      conferir = true;
    }
  }
  s_energia.destravar();
  if (conferir) { ESP_LOGW(TAG, "repouso: %s", "nenhum sono em 3 s sem pedido nosso (trava de terceiro)"); }
}

// ---------------------------------------------------------------------------
// POR QUE NAO DORMIU
// ---------------------------------------------------------------------------

// So a ui, ao armar o repouso. 'barrou' vazio = nada barrou ate aqui; entao
// lista os pedidos SEM_SONO (o dono "recursos" mostra o que ele segura).
void energia_anotar_sono(bool sono_leve_ligado, const char* barrou)
{
  // recursos_resumo usa a trava dos recursos: tem que vir ANTES da folha.
  char recursos[64];
  recursos_resumo(recursos, sizeof(recursos));

  char texto[sizeof(s_barrou)];
  strlcpy(texto, barrou ? barrou : "", sizeof(texto));
  const uint32_t agora = tab5_agora_ms();

  s_energia.travar();
  if (!texto[0] && s_conta[ENERGIA_SEM_SONO] > 0) {
    size_t p = (size_t)snprintf(texto, sizeof(texto), "pedidos SEM_SONO:");
    int n = 0;
    for (int i = 0; i < ENERGIA_PEDIDOS_MAX && p < sizeof(texto); ++i) {
      if (!s_vale[i] || s_ped[i].tipo != ENERGIA_SEM_SONO) { continue; }
      const bool rec = strncmp(s_ped[i].dono, ENERGIA_DONO_RECURSOS, ENERGIA_DONO_MAX - 1) == 0;
      const int w = rec ? snprintf(texto + p, sizeof(texto) - p, "%s %s (%s)", n ? "," : "", s_ped[i].dono, recursos)
                        : snprintf(texto + p, sizeof(texto) - p, "%s %s", n ? "," : "", s_ped[i].dono);
      if (w < 0) { break; }
      p += (size_t)w;
      ++n;
    }
  }
  strlcpy(s_barrou, texto, sizeof(s_barrou));
  s_armou_ms = agora;
  s_conferido = false;
  s_sono_leve_armado = sono_leve_ligado;
  s_energia.destravar();

  ESP_LOGI(TAG, "repouso: sono leve %s; barrou: %s", sono_leve_ligado ? "ligado" : "desligado", texto[0] ? texto : "nada");
}

void energia_porque_nao_dormiu(char* out, size_t tam)
{
  if (!out || !tam) { return; }
  s_energia.travar();
  strlcpy(out, s_barrou, tam);
  s_energia.destravar();
}

// Quanto falta para o primeiro vencimento (0 = ja venceu); UINT32_MAX = nenhum.
uint32_t energia_proximo_prazo_ms(uint32_t agora)
{
  uint32_t menor = UINT32_MAX;
  s_energia.travar();
  for (int i = 0; i < ENERGIA_PEDIDOS_MAX; ++i) {
    if (!s_vale[i] || !s_ped[i].vence_ms) { continue; }
    const int32_t falta = (int32_t)(s_ped[i].vence_ms - agora);
    const uint32_t f = falta > 0 ? (uint32_t)falta : 0;
    if (f < menor) { menor = f; }
  }
  s_energia.destravar();
  return menor;
}

// ---------------------------------------------------------------------------
// TORTURA: duas tarefas (um por nucleo) pedem e soltam SEM_SONO sem parar.
// No fim as contas e a trava do IDF tem que bater com a tabela.
// ---------------------------------------------------------------------------

typedef struct {
  SemaphoreHandle_t fim;   // uma entrega por tarefa
  int  vezes;
  bool a;                  // true = tarefa A, false = B
} tortura_arg_t;

static void tortura_tarefa(void* p)
{
  tortura_arg_t* arg = (tortura_arg_t*)p;
  const char* proprio = arg->a ? "tortura A" : "tortura B";
  // Fase 1: cada tarefa pede e solta o SEU dono, alternando.
  for (int i = 0; i < arg->vezes; ++i) {
    energia_pedir(ENERGIA_SEM_SONO, proprio, true, 0);
    energia_pedir(ENERGIA_SEM_SONO, proprio, false, 0);
  }
  // Fase 2: o MESMO dono; A so pede e B so solta (disputam o mesmo pedido).
  for (int i = 0; i < arg->vezes; ++i) {
    energia_pedir(ENERGIA_SEM_SONO, "tortura", arg->a, 0);
  }
  xSemaphoreGive(arg->fim);
  vTaskDelete(nullptr);
}

bool energia_tortura(int vezes)
{
  if (vezes < 1) { vezes = 1; }
  tortura_arg_t* arg = (tortura_arg_t*)heap_caps_malloc(2 * sizeof(tortura_arg_t), MALLOC_CAP_INTERNAL);
  SemaphoreHandle_t fim = xSemaphoreCreateCounting(2, 0);
  if (!arg || !fim) {
    printf("tortura: sem memoria\n");
    if (arg) { heap_caps_free(arg); }
    if (fim) { vSemaphoreDelete(fim); }
    return false;
  }
  for (int k = 0; k < 2; ++k) { arg[k].fim = fim; arg[k].vezes = vezes; arg[k].a = (k == 0); }
  bool criou = true;
  for (int k = 0; k < 2; ++k) {
    criou = criou && xTaskCreatePinnedToCore(tortura_tarefa, k == 0 ? "tortura_a" : "tortura_b", 3072, &arg[k], 2, nullptr, k) == pdPASS;
  }
  // Espera as duas (ate 60 s). Se falhar, as tarefas ainda podem usar o semaforo
  // e os argumentos: NAO se destroem (vazamento pequeno, mas sem uso apos liberar).
  int fim_ok = 0;
  const TickType_t limite = xTaskGetTickCount() + pdMS_TO_TICKS(60000);
  while (criou && fim_ok < 2) {
    const TickType_t agora = xTaskGetTickCount();
    if ((int32_t)(limite - agora) <= 0) { break; }
    if (xSemaphoreTake(fim, limite - agora) == pdTRUE) { ++fim_ok; }
  }
  if (!criou || fim_ok < 2) {
    printf("tortura: as tarefas nao terminaram (criou=%d, fim=%d/2); nada foi liberado\n", (int)criou, fim_ok);
    return false;
  }
  vSemaphoreDelete(fim);
  heap_caps_free(arg);

  // Solta o que sobrou e confere as contas sob a folha (so leituras e comparacoes).
  energia_pedir(ENERGIA_SEM_SONO, "tortura", false, 0);
  energia_pedir(ENERGIA_SEM_SONO, "tortura A", false, 0);
  energia_pedir(ENERGIA_SEM_SONO, "tortura B", false, 0);
  uint32_t validos = 0, conta = 0;
  bool pega = false;
  s_energia.travar();
  for (int i = 0; i < ENERGIA_PEDIDOS_MAX; ++i) {
    if (s_vale[i] && s_ped[i].tipo == ENERGIA_SEM_SONO) { ++validos; }
  }
  conta = s_conta[ENERGIA_SEM_SONO];
  pega = s_pega[ENERGIA_SEM_SONO];
  s_energia.destravar();
  const bool ok = (conta == validos) && (pega == (conta > 0));
  printf("tortura: %d x2 voltas; SEM_SONO conta=%lu pedidos validos=%lu trava %s -> %s\n", vezes,
         (unsigned long)conta, (unsigned long)validos, pega ? "PEGA" : "solta", ok ? "contas certas" : "CONTAS ERRADAS");
  tab5_power_travas("tortura");
  return ok;
}
