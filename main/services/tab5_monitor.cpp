#include "tab5_monitor.hpp"
#include "tab5_donos.hpp"
#include "tab5_marcos.hpp"
#include "tab5_memoria.hpp"   // niveis de memoria (limites e histerese)
#include "esp_attr.h"   // EXT_RAM_BSS_ATTR - buffers grandes na PSRAM

#include <string.h>
#include "pool_tarefas.h"
#include "esp_heap_caps.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <stdarg.h>
#include <atomic>
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_memory_utils.h"             // esp_ptr_external_ram
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_image_format.h"
#include "tab5_sd.hpp"
#include "tab5_hora.hpp"
#include "tab5_quadro.hpp"
#include "compositor.hpp"   // contador de underrun do painel
#include "app.h"            // sistema_app_atual
#include "tab5_batida.hpp"   // os prazos do repouso acordam juntos (T1)

static const char* TAG = "monitor";
static const char* PASTA = "Tarefas";

// Foto do compositor no ultimo minuto gravado (quadros-*.csv).
static comp_estat_t s_qd_ant = {};
static uint32_t     s_qd_amostras = 0;

// ---------------------------------------------------------------------------
// OS GATILHOS - pequenos e baratos, todos por BORDA
// ---------------------------------------------------------------------------
// Cada um dispara UMA vez ao cruzar o limite e so rearma depois de voltar com
// folga (histerese) - uma memoria oscilando em volta do limite nao vira uma
// enxurrada de eventos. Os limites de memoria baixa/fragmentada moram em
// services/tab5_memoria.hpp (niveis normal/atencao/critico).
static const uint32_t NOVO_MIN_PASSO =  4 * 1024;    // novo recorde de RAM baixa, de 4KB em 4KB
static const uint32_t QUEDA_BRUSCA   = 32 * 1024;    // RAM interna caiu isto em 1 s
static const uint32_t PILHA_BAIXA    = 512;          // bytes que sobraram na stack de uma tarefa
static const float    CPU_TAREFA_ALTA = 60.0f, CPU_TAREFA_OK = 40.0f;
static const int      CPU_TAREFA_SEG  = 3;           // segundos seguidos acima
static const float    CPU_TOTAL_ALTA  = 90.0f, CPU_TOTAL_OK = 70.0f;
static const int      CPU_TOTAL_SEG   = 5;
static const uint32_t ACOMODAR_S      = 20;          // o boot aloca de tudo: recorde so depois disto

// Tarefas de vida curta do proprio kernel: nascer e sumir e o trabalho delas,
// nao noticia (uma por abertura de app).
static bool efemera(const char* n)
{
  return strcmp(n, "sd_monta") == 0 || strcmp(n, "sd_desmonta") == 0;
}

// Tarefas do esp_hosted (enlace SDIO com o C6: "sdio_*", "eh_rpc_*", "eh_init")
// que nascem e morrem a cada ciclo de sono do C6 (~10 s). Logar cada uma enchia
// o log do cartao: so contamos (por boot) e o comando 'tarefas' mostra o total.
static std::atomic<uint32_t> s_ciclo_c6_tarefas = 0;

static bool do_ciclo_do_c6(const char* n)
{
  return strncmp(n, "sdio_", 5) == 0 || strncmp(n, "eh_", 3) == 0;
}

uint32_t tab5_monitor_tarefas_do_ciclo_c6(void) { return s_ciclo_c6_tarefas; }

// ---------------------------------------------------------------------------
// ESTADO
// ---------------------------------------------------------------------------
static SemaphoreHandle_t s_mutex = nullptr;
EXT_RAM_BSS_ATTR static mon_foto_t s_foto;
static bool              s_tem_foto = false;

// Na PSRAM (3,6 KB): lido 1x/s, so pelo app Tarefas - a RAM interna e das pilhas e do DMA.
EXT_RAM_BSS_ATTR static float    s_h_cpu[MON_HIST_N];
EXT_RAM_BSS_ATTR static uint32_t s_h_ram[MON_HIST_N], s_h_psram[MON_HIST_N];
static int      s_h_n = 0, s_h_i = 0;

// HISTORICO DE CPU POR TAREFA (60 s), tudo na PSRAM, alocado uma vez no iniciar.
// Cada vaga guarda 1 byte por segundo: % x 2 (meio por cento), saturado em 200.
// Todas as vagas andam juntas no mesmo indice de escrita (s_ht_i); 'n' diz
// quantas amostras a vaga tem de verdade (tarefa nova comeca com 0).
typedef struct {
  uint8_t     dados[MON_MAX_TAREFAS][MON_HIST_TAREFA_N];
  UBaseType_t numero[MON_MAX_TAREFAS];   // xTaskNumber dono da vaga
  uint8_t     usada[MON_MAX_TAREFAS];    // 0 = vaga livre
  uint8_t     n[MON_MAX_TAREFAS];        // amostras validas (ate MON_HIST_TAREFA_N)
} hist_tarefa_t;
static hist_tarefa_t* s_ht = nullptr;
static int            s_ht_i = 0;        // proxima posicao de escrita (igual para todas)

EXT_RAM_BSS_ATTR static mon_evento_t s_ev[MON_EVENTOS_N];
static int          s_ev_n = 0, s_ev_i = 0;
static uint32_t     s_ev_total = 0;

// Linhas esperando o cartao (gravadas uma vez por volta, nao a cada evento).
#define PENDENTES_N 16
EXT_RAM_BSS_ATTR static char s_pend[PENDENTES_N][112];   // idem (1,8 KB)
static int  s_n_pend = 0;

// Memoria da tarefa de amostragem (so ela toca).
typedef struct { UBaseType_t numero; uint64_t tempo; int seg_alta; bool alerta_cpu; bool alerta_pilha; } anterior_t;
static anterior_t    s_ant[MON_MAX_TAREFAS];
static int           s_n_ant = 0;
static TaskStatus_t* s_status = nullptr;

static bool     s_cpu_alerta = false;
static int      s_cpu_seg_alta = 0;
static uint32_t s_ram_recorde_avisado = UINT32_MAX;
static uint32_t s_ram_anterior = 0;
static uint32_t s_underruns_ant = 0;
static uint32_t s_atrasos_ant = 0;
static int64_t  s_foto_pior_us = 0;   // a pior duracao de uxTaskGetSystemState
static uint32_t s_dsi_erros_ant = 0;

// PILHA MINIMA POR NOME DE TAREFA, para dimensionar as pilhas com dado real.
// O high water mark de uma tarefa some quando ela morre (sd_monta, grove_sonda,
// tarefas de app), e o app Tarefas so mostra quem esta vivo AGORA. Esta tabela
// guarda o menor valor ja visto por nome e vai ao cartao a cada 10 min.
#define PILHAS_N        48
#define PILHAS_PERIODO  600
EXT_RAM_BSS_ATTR static char s_pilha_nome[PILHAS_N][MON_NOME];
static uint32_t s_pilha_min[PILHAS_N];
static int      s_pilha_n = 0;
static uint32_t s_pilha_gravada_em = 0;
EXT_RAM_BSS_ATTR static char s_pilha_linha[PILHAS_N * (MON_NOME + 10) + 32];

// Memoria do minuto (fragmentacao da RAM interna).
static uint32_t s_mm_ram_min = UINT32_MAX, s_mm_bloco_min = UINT32_MAX, s_mm_psram_min = UINT32_MAX;
static uint32_t s_mm_blocos_max = 0, s_mm_ocupadas_max = 0;
static float    s_mm_frag_max = 0;
static int      s_mm_amostras = 0;

// Resumo do minuto.
static float    s_min_cpu_max = 0;
static uint32_t s_min_ram = UINT32_MAX, s_min_psram = UINT32_MAX, s_min_bloco = UINT32_MAX;
static int      s_min_amostras = 0;

static inline uint32_t uptime_s(void) { return (uint32_t)(esp_timer_get_time() / 1000000LL); }

static uint32_t epoch_valido(void) { return tab5_hora_epoch(); }

static void nome_do_dia(const char* prefixo, char* out, size_t tam)
{
  char pre[24];
  snprintf(pre, sizeof(pre), "%s-", prefixo);
  tab5_hora_nome_do_dia(epoch_valido(), pre, ".csv", out, tam);
}

static void hora_texto(char* out, size_t tam)
{
  const uint32_t e = epoch_valido();
  if (!e) { snprintf(out, tam, "--:--:--"); return; }
  struct tm lt;
  tab5_hora_local(e, &lt);
  snprintf(out, tam, "%02d:%02d:%02d", lt.tm_hour, lt.tm_min, lt.tm_sec);
}

// ---------------------------------------------------------------------------
// EVENTO: memoria + log + queue do cartao
// ---------------------------------------------------------------------------
static void evento(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void evento(const char* fmt, ...)
{
  mon_evento_t e;
  e.uptime_s = uptime_s();
  e.epoch    = epoch_valido();
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(e.texto, sizeof(e.texto), fmt, ap);
  va_end(ap);

  ESP_LOGW(TAG, "%s", e.texto);

  xSemaphoreTake(s_mutex, portMAX_DELAY);
  s_ev[s_ev_i] = e;
  s_ev_i = (s_ev_i + 1) % MON_EVENTOS_N;
  if (s_ev_n < MON_EVENTOS_N) { ++s_ev_n; }
  ++s_ev_total;
  xSemaphoreGive(s_mutex);

  if (s_n_pend < PENDENTES_N) {
    char h[12];
    hora_texto(h, sizeof(h));
    snprintf(s_pend[s_n_pend++], sizeof(s_pend[0]), "%s,%lu,%s\n",
             h, (unsigned long)e.uptime_s, e.texto);
  }
}

// Pelo gravador do sistema (hal/tab5_sd.hpp) - entrega e segue.
static void anexar(const char* prefixo, const char* cabecalho, const char* linhas, int n, size_t passo)
{
  if (n <= 0) { return; }
  char nome[40];
  nome_do_dia(prefixo, nome, sizeof(nome));
  for (int i = 0; i < n; ++i) { tab5_sd_anexar(PASTA, nome, linhas + i * passo, cabecalho); }
}

// ---------------------------------------------------------------------------
// A AMOSTRA DE UM SEGUNDO
// ---------------------------------------------------------------------------
static anterior_t* anterior_de(UBaseType_t numero)
{
  for (int i = 0; i < s_n_ant; ++i) { if (s_ant[i].numero == numero) { return &s_ant[i]; } }
  return nullptr;
}

static void ler_mem(mon_mem_t* m, const mon_mem_t* velho, uint32_t caps, uint32_t agora)
{
  m->livre       = (uint32_t)heap_caps_get_free_size(caps);
  m->total       = (uint32_t)heap_caps_get_total_size(caps);
  m->maior_bloco = (uint32_t)heap_caps_get_largest_free_block(caps);
  m->min_livre    = velho->min_livre;    m->min_livre_em = velho->min_livre_em;
  m->min_bloco    = velho->min_bloco;    m->min_bloco_em = velho->min_bloco_em;
  if (m->livre < m->min_livre)       { m->min_livre = m->livre;       m->min_livre_em = agora; }
  if (m->maior_bloco < m->min_bloco) { m->min_bloco = m->maior_bloco; m->min_bloco_em = agora; }
}

static void anotar_pilha(const char* nome, uint32_t livre)
{
  int k = 0;
  while (k < s_pilha_n && strncmp(s_pilha_nome[k], nome, MON_NOME) != 0) { ++k; }
  if (k == s_pilha_n) {
    if (s_pilha_n >= PILHAS_N) { return; }
    snprintf(s_pilha_nome[k], MON_NOME, "%s", nome);
    s_pilha_min[k] = livre;
    ++s_pilha_n;
  } else if (livre < s_pilha_min[k]) {
    s_pilha_min[k] = livre;
  }
}

// Vaga do pool com uma execucao dentro: o nome util e o do DONO ("Mesh"), nao
// o da vaga ("pool2").
static const char* nome_efetivo(const TaskStatus_t& st)
{
  const char* n = st.pcTaskName ? st.pcTaskName : "?";
  if (strncmp(n, "pool", 4) == 0) {
    const char* dono = nullptr;
    tab5_dono_de(st.xHandle, &dono);
    if (dono && dono[0]) { return dono; }
  }
  return n;
}

// NIVEL DE MEMORIA: compara a medicao com os limites (tab5_memoria.hpp) e, se
// o nivel mudou, publica, registra e acorda a interface (que e quem vai agir,
// nas proximas etapas - hoje so observa). Roda dentro da amostra. Mede de novo
// por tab5_memoria_medir (RAM interna COM DMA): a foto do monitor conta toda a
// RAM interna, LP RAM inclusive, que nao serve para decidir.
static void avaliar_memoria(bool primeira)
{
  // Malloc que falhou: so uma linha no log. A falha sozinha NAO muda o nivel -
  // quem decide e a medicao desta mesma volta (varias falhas sao esperadas).
  if (tab5_memoria_falhou_e_limpa()) {
    mem_falha_t f;
    if (tab5_memoria_falhas(&f, 1) == 1) {
      ESP_LOGW(TAG, "malloc falhou: %lu no total; ultima: %lu B, caps 0x%lx, tarefa %s",
               (unsigned long)tab5_memoria_falhas_total(), (unsigned long)f.tamanho,
               (unsigned long)f.caps, f.tarefa);
    }
  }

  const mem_medida_t m = tab5_memoria_medir();
  const mem_nivel_t antigo = tab5_memoria_nivel();
  const mem_nivel_t novo = tab5_memoria_avaliar(antigo, m.ram, m.bloco, m.psram, m.bloco_psram);
  if (novo == antigo) { return; }
  tab5_memoria_publicar(novo);

  char motivo[48];
  tab5_memoria_motivo(novo, motivo, sizeof(motivo), m.ram, m.bloco, m.psram, m.bloco_psram);
  ESP_LOGW(TAG, "memoria: %s -> %s (ram dma %luK, bloco %luK, psram %luK, bloco psram %luK; %s)",
           tab5_memoria_nome(antigo), tab5_memoria_nome(novo),
           (unsigned long)(m.ram / 1024), (unsigned long)(m.bloco / 1024),
           (unsigned long)(m.psram / 1024), (unsigned long)(m.bloco_psram / 1024), motivo);
  // O texto do evento cabe em 72 caracteres: so o essencial (os numeros todos
  // estao na linha do log acima). Vai para o anel do app Tarefas e o cartao.
  evento("memoria %s -> %s: %s", tab5_memoria_nome(antigo), tab5_memoria_nome(novo), motivo);

  // A interface e quem vai agir (inclusive com a tela apagada): acorda ela. No
  // primeiro ciclo ela ainda pode nao existir.
  if (!primeira) { sistema_acordar_interface(); }
}

// Anota a CPU de cada tarefa da foto no historico. Chamar COM a trava da foto.
static uint32_t s_ht_ultimo_s = UINT32_MAX;   // segundo da ultima anotacao
static void hist_tarefa_anotar(const mon_foto_t& f)
{
  if (!s_ht) { return; }
  // Uma anotacao por SEGUNDO: amostra extra (tab5_monitor_pedir_amostra) no
  // mesmo segundo nao anda o indice, senao "ultimos 60 s" encolheria.
  if (f.uptime_s == s_ht_ultimo_s) { return; }
  s_ht_ultimo_s = f.uptime_s;
  // Tarefa que sumiu: libera a vaga.
  for (int v = 0; v < MON_MAX_TAREFAS; ++v) {
    if (!s_ht->usada[v]) { continue; }
    bool existe = false;
    for (int k = 0; k < f.n && !existe; ++k) { existe = (f.t[k].numero == s_ht->numero[v]); }
    if (!existe) { s_ht->usada[v] = 0; }
  }
  for (int k = 0; k < f.n; ++k) {
    int vaga = -1, livre = -1;
    for (int v = 0; v < MON_MAX_TAREFAS; ++v) {
      if (s_ht->usada[v]) { if (s_ht->numero[v] == f.t[k].numero) { vaga = v; break; } }
      else if (livre < 0) { livre = v; }
    }
    if (vaga < 0) {
      if (livre < 0) { continue; }   // sem vaga livre: esta tarefa fica sem historico
      vaga = livre;                  // tarefa nova: vaga livre, comeca vazia
      s_ht->usada[vaga] = 1; s_ht->numero[vaga] = f.t[k].numero; s_ht->n[vaga] = 0;
    }
    float meio = f.t[k].pct * 2.0f + 0.5f;   // meio por cento, arredondado
    if (meio > 200.0f) { meio = 200.0f; }
    s_ht->dados[vaga][s_ht_i] = (uint8_t)meio;
    if (s_ht->n[vaga] < MON_HIST_TAREFA_N) { ++s_ht->n[vaga]; }
  }
  s_ht_i = (s_ht_i + 1) % MON_HIST_TAREFA_N;
}

// A foto bruta de uma amostra: quantas tarefas, quanto custou tirar a foto e
// o tempo de CPU de cada uma desde a amostra anterior.
struct foto_bruta_t {
  UBaseType_t n = 0;
  int64_t     us_foto = 0;
  uint64_t    total = 0;
  uint64_t    deltas[MON_MAX_TAREFAS];
};

// Tira a foto das tarefas (so depois de um fim de frame). Devolve false se o
// FreeRTOS nao preencheu nada (mais tarefas que vagas).
static bool tirar_foto(foto_bruta_t& m)
{
  // uxTaskGetSystemState roda INTEIRA numa secao critica (no SMP do IDF:
  // interrupcoes desligadas neste core), medindo a stack livre de cada
  // tarefa la dentro - ~0,8 ms com a CPU a 360 MHz. E mais que a folga de
  // ~0,5 ms que o DMA do painel tem entre frames: caindo nela, perde um
  // frame inteiro. ERA A CAUSA do "FRAME ATRASADO" com os dois cores em
  // IDLE - este loop roda em fase fixa de 1 s, e todos os
  // atrasos tinham a mesma fracao de segundo. Por isso a foto so e tirada
  // logo DEPOIS de um fim de frame (tab5_quadro_esperar_fim).
  // EM REPOUSO O PAINEL ESTA DESMONTADO: nao ha fim de quadro para esperar
  // (nem quadro para perder). A espera so vencia pelo prazo - 40 despertares
  // de 1 tick, todo segundo, com a tela apagada.
  if (!tab5_power_em_repouso()) { tab5_quadro_esperar_fim(40); }
  const int64_t t_foto = esp_timer_get_time();
  const UBaseType_t n = uxTaskGetSystemState(s_status, MON_MAX_TAREFAS, nullptr);
  const int64_t us_foto = esp_timer_get_time() - t_foto;
  tab5_marco("monitor: foto das tarefas us", (int32_t)us_foto);
  if (us_foto > s_foto_pior_us) {
    s_foto_pior_us = us_foto;
    // Acima de 5 ms nem a janela entre frames cobre (~14 ms, mas o limite
    // de verdade depende de onde a espera acordou) - vale saber.
    if (us_foto > 5000 && !tab5_power_em_repouso()) {
      evento("foto das tarefas segurou o nucleo %d por %lld us", (int)xPortGetCoreID(), (long long)us_foto);
    }
  }
  if (n == 0) {
    // Mais tarefas que vagas: o FreeRTOS nao preenche nada. Avisa uma vez, em
    // vez de a foto parar em silencio.
    static bool avisou = false;
    if (!avisou) {
      avisou = true;
      evento("monitor cego: %u tarefas, so cabem %d", (unsigned)uxTaskGetNumberOfTasks(), MON_MAX_TAREFAS);
    }
    return false;
  }
  m.n = n;
  m.us_foto = us_foto;
  return true;
}

// Quanto de CPU cada tarefa usou desde a amostra anterior (e o total).
static void calcular_deltas(foto_bruta_t& m)
{
  const UBaseType_t n = m.n;
  uint64_t* deltas = m.deltas;
  uint64_t total = 0;
  for (UBaseType_t i = 0; i < n; ++i) {
    const anterior_t* a = anterior_de(s_status[i].xTaskNumber);
    const uint64_t atual = (uint64_t)s_status[i].ulRunTimeCounter;
    const uint64_t antes = a ? a->tempo : atual;   // tarefa nova: comeca do zero
    deltas[i] = (atual >= antes) ? (atual - antes) : atual;
    total += deltas[i];
  }
  m.total = total;
}

// Preenche a lista de tarefas da foto nova (nome, pilha, CPU, pico) na ordem
// de criacao. Devolve a soma da CPU das tarefas IDLE.
static float preencher_tarefas(const foto_bruta_t& m, uint32_t agora, mon_foto_t& nova, const mon_foto_t& velha)
{
  const UBaseType_t n = m.n;
  const uint64_t total = m.total;
  const uint64_t* deltas = m.deltas;
  const int64_t us_foto = m.us_foto;
  nova.uptime_s = agora;
  nova.n = (int)n;
  nova.foto_us      = (uint32_t)us_foto;
  nova.foto_pior_us = (uint32_t)s_foto_pior_us;
  float idle = 0;
  for (UBaseType_t i = 0; i < n; ++i) {
    mon_tarefa_t& t = nova.t[i];
    snprintf(t.nome, sizeof(t.nome), "%s", nome_efetivo(s_status[i]));
    t.numero      = s_status[i].xTaskNumber;
    t.prioridade  = s_status[i].uxCurrentPriority;
    t.estado      = (uint8_t)s_status[i].eCurrentState;
    t.pilha_livre = (uint32_t)s_status[i].usStackHighWaterMark * sizeof(StackType_t);
    // ONDE MORA A PILHA: so o endereco do comeco, sem ler nada da tarefa (ela
    // pode ter morrido depois da foto). O TAMANHO nao sai daqui com seguranca:
    // o FreeRTOS nao o guarda, e o retrato que o teria so vale no panico.
    t.pilha_psram = esp_ptr_external_ram(s_status[i].pxStackBase);
    const char* dono = nullptr;
    t.tipo = (uint8_t)tab5_dono_de(s_status[i].xHandle, &dono);
    snprintf(t.dono, sizeof(t.dono), "%s", dono ? dono : "");
#if ( configTASKLIST_INCLUDE_COREID == 1 )
    t.core = s_status[i].xCoreID;
#else
    t.core = tskNO_AFFINITY;
#endif
    t.pct = total ? (100.0f * (float)deltas[i] / (float)total) : 0.0f;
    if (strncmp(t.nome, "IDLE", 4) == 0) { idle += t.pct; }

    // O pico desta tarefa vem da foto anterior (se ela ja existia).
    t.pct_pico = t.pct; t.pct_pico_em = agora;
    for (int k = 0; k < velha.n; ++k) {
      if (velha.t[k].numero == t.numero && velha.t[k].pct_pico > t.pct) {
        t.pct_pico = velha.t[k].pct_pico; t.pct_pico_em = velha.t[k].pct_pico_em;
      }
    }
  }
  // Ordem estavel na tela: por xTaskNumber (ordem de criacao).
  for (int i = 1; i < nova.n; ++i) {
    mon_tarefa_t c = nova.t[i]; int j = i - 1;
    while (j >= 0 && nova.t[j].numero > c.numero) { nova.t[j + 1] = nova.t[j]; --j; }
    nova.t[j + 1] = c;
  }
  return idle;
}

// Pilha minima por nome: tarefas comuns e vagas do pool.
static void anotar_pilhas_minimas(const mon_foto_t& nova)
{
  // Pilha minima por nome (so esta tarefa toca na tabela). Vagas do pool
  // entram pelo nome da EXECUCAO (mais abaixo); aqui ficam so as tarefas comuns
  // e as vagas com dono conhecido.
  for (int i = 0; i < nova.n; ++i) {
    const mon_tarefa_t& t = nova.t[i];
    if (strncmp(t.nome, "IDLE", 4) == 0 || strncmp(t.nome, "pool", 4) == 0) { continue; }
    anotar_pilha(t.nome, t.pilha_livre);
  }
  {
    pool_pilha_t pp[24];
    const int np = pool_pilhas(pp, 24);
    for (int i = 0; i < np; ++i) { anotar_pilha(pp[i].nome, pp[i].livre_min); }
  }
}

// CPU total (100 - IDLE) e o pico, em relacao a foto anterior.
static void preencher_cpu(float idle, bool primeira, uint32_t agora, mon_foto_t& nova, const mon_foto_t& velha)
{
  nova.cpu = 100.0f - idle;
  if (nova.cpu < 0) { nova.cpu = 0; }
  if (nova.cpu > 100) { nova.cpu = 100; }
  nova.cpu_pico = velha.cpu_pico; nova.cpu_pico_em = velha.cpu_pico_em;
  if (primeira || nova.cpu > nova.cpu_pico) { nova.cpu_pico = nova.cpu; nova.cpu_pico_em = agora; }
}

// RAM e PSRAM da foto nova, e o estado de memoria (nivel) que dai sai.
static void preencher_memoria(bool primeira, uint32_t agora, mon_foto_t& nova, const mon_foto_t& velha)
{
  if (primeira) {
    nova.ram.min_livre = nova.ram.min_bloco = UINT32_MAX;
    nova.psram.min_livre = nova.psram.min_bloco = UINT32_MAX;
    ler_mem(&nova.ram,   &nova.ram,   MALLOC_CAP_INTERNAL, agora);
    ler_mem(&nova.psram, &nova.psram, MALLOC_CAP_SPIRAM,   agora);
  } else {
    ler_mem(&nova.ram,   &velha.ram,   MALLOC_CAP_INTERNAL, agora);
    ler_mem(&nova.psram, &velha.psram, MALLOC_CAP_SPIRAM,   agora);
  }

  avaliar_memoria(primeira);
  nova.nivel = (uint8_t)tab5_memoria_nivel();
}

// Publica a foto nova (a que o app Tarefas le) e os historicos.
static void publicar_foto(const mon_foto_t& nova)
{
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  s_foto = nova;
  s_tem_foto = true;
  hist_tarefa_anotar(nova);
  s_h_cpu[s_h_i] = nova.cpu; s_h_ram[s_h_i] = nova.ram.livre; s_h_psram[s_h_i] = nova.psram.livre;
  s_h_i = (s_h_i + 1) % MON_HIST_N;
  if (s_h_n < MON_HIST_N) { ++s_h_n; }
  xSemaphoreGive(s_mutex);
}

// GATILHOS de RAM e de CPU total: novo minimo, queda brusca, CPU alta presa.
static void vigiar_ram_e_cpu(bool primeira, uint32_t agora, const mon_foto_t& nova)
{
  // ---- gatilhos -----------------------------------------------------------
  if (!primeira) {
    const mon_mem_t& r = nova.ram;
    if (agora >= ACOMODAR_S && r.livre + NOVO_MIN_PASSO <= s_ram_recorde_avisado) {
      if (s_ram_recorde_avisado != UINT32_MAX) {
        evento("novo minimo de RAM: %luK livres", (unsigned long)(r.livre / 1024));
      }
      s_ram_recorde_avisado = r.livre;
    }
    if (s_ram_anterior > r.livre + QUEDA_BRUSCA) {
      evento("RAM caiu %luK em 1s (%luK -> %luK)", (unsigned long)((s_ram_anterior - r.livre) / 1024),
             (unsigned long)(s_ram_anterior / 1024), (unsigned long)(r.livre / 1024));
    }
    if (nova.cpu > CPU_TOTAL_ALTA) {
      if (++s_cpu_seg_alta >= CPU_TOTAL_SEG && !s_cpu_alerta) {
        s_cpu_alerta = true;
        evento("CPU acima de %.0f%% ha %ds", (double)CPU_TOTAL_ALTA, s_cpu_seg_alta);
      }
    } else {
      s_cpu_seg_alta = 0;
      if (s_cpu_alerta && nova.cpu < CPU_TOTAL_OK) { s_cpu_alerta = false; }
    }
  }
  s_ram_anterior = nova.ram.livre;
}

// O FRAME AZUL VIRA EVENTO: cada aumento de underrun do painel.
static void vigiar_underruns(bool primeira)
{
  // O FRAME AZUL VIRA EVENTO. O vigia de underrun
  // (hal/tab5_quadro) conta cada vez que o painel ficou sem dados; aqui cada
  // aumento vira evento com o APP QUE ESTAVA ABERTO - a piscada azul deixa de
  // ser relato e passa a ter hora e lugar.
  const uint32_t und = tab5_quadro_underruns();
  if (!primeira && und > s_underruns_ant) {
    const char* app = sistema_app_atual();
    evento("UNDERRUN do painel (+%lu) com %s aberto", (unsigned long)(und - s_underruns_ant),
           app ? app : "a home");
  }
  s_underruns_ant = und;
}

// A INTERFACE PAROU? Usa o contador de voltas e o nome do passo (ETAPA).
static void vigiar_interface_presa(void)
{
  // A INTERFACE PAROU? (tela travada, sem toque, sem nada no log). O loop dela conta voltas e deixa o nome do passo em que esta
  // (kernel/core.cpp, ETAPA). Parado ha mais de 3 s: evento com o passo - uma
  // vez so, e outro quando voltar. O watchdog de tarefas pega o loop
  // BLOQUEADO; isto pega tambem o loop que parou de dar volta por outro motivo.
  static bool     s_presa = false;
  static uint32_t s_presa_desde = 0;
  sistema_diag_t d;
  sistema_diag_interface(&d);
  // Em repouso o laco espera de proposito ate o prazo do contrato de
  // economia (5-10 s, app.h): 3 s ali era alarme falso - e logo ao acordar,
  // a ultima volta ainda e a de antes do sono.
  const bool dormindo = d.repouso || (d.etapa && strncmp(d.etapa, "repouso", 7) == 0);
  const uint32_t limite = dormindo ? 12000 : 3000;
  if (!s_presa && d.voltas > 0 && d.ms_desde_volta > limite) {
    s_presa = true;
    s_presa_desde = d.voltas;
    evento("INTERFACE PRESA ha %lus em: %s", (unsigned long)(d.ms_desde_volta / 1000), d.etapa);
    evento("  com %s%s; dedo lido ha %lds", d.app ? d.app : "a home",
           d.repouso ? " (repouso)" : "",
           d.ms_desde_dedo == UINT32_MAX ? -1L : (long)(d.ms_desde_dedo / 1000));
  } else if (s_presa && d.voltas != s_presa_desde) {
    s_presa = false;
    evento("interface voltou (parada em: %s)", d.etapa);
  }
}

// Os detectores que nao dependem do log do driver: frame atrasado e erro no DSI host.
static void vigiar_quadro(bool primeira)
{
  // Os detectores que nao dependem do log do driver (ver hal/tab5_quadro):
  // frame que atrasou (DMA religado tarde) e erro no DSI host.
  uint32_t pior_us = 0, periodo_us = 0;
  const uint32_t atr = tab5_quadro_atrasos(&pior_us, &periodo_us);
  if (!primeira && atr > s_atrasos_ant) {
    const char* app = sistema_app_atual();
    evento("QUADRO ATRASADO (+%lu) pior %lu.%lums (normal %lu.%lums) com %s",
           (unsigned long)(atr - s_atrasos_ant),
           (unsigned long)(pior_us / 1000), (unsigned long)(pior_us % 1000 / 100),
           (unsigned long)(periodo_us / 1000), (unsigned long)(periodo_us % 1000 / 100),
           app ? app : "a home");
    int nucleo = -1; char t0[16], t1[16];
    tab5_quadro_atraso_quem(&nucleo, t0, t1);
    evento("  atraso: ISR no nucleo %d; rodando c0=%s c1=%s; pc 0x%08lx", nucleo, t0, t1,
           (unsigned long)tab5_quadro_atraso_pc());
    // O QUE ACONTECEU PERTO: quanto tempo antes do atraso o cartao montou/
    // desmontou de verdade e saiu o ultimo frame (e de que tamanho).
    const int64_t t = tab5_quadro_atraso_quando();
    int64_t mont = 0, desm = 0, qd = 0; uint32_t px = 0;
    tab5_sd_ultimas_transicoes(&mont, &desm);
    comp_ultimo_quadro(&qd, &px);
    auto ms = [&](int64_t x) { return x ? (long)((t - x) / 1000) : -1L; };
    evento("  em %ld.%03lds: sd +%ldms -%ldms, quadro %ldms antes (%luKpx)",
           (long)(t / 1000000), (long)(t / 1000 % 1000), ms(mont), ms(desm), ms(qd),
           (unsigned long)(px / 1000));
    // OS MARCOS DOS 300 ms ANTERIORES (hal/tab5_marcos): trocas de clock da
    // CPU (e com elas o reajuste do barramento da PSRAM), repouso, sondagem
    // do Grove... Direto no log, e nao em evento(), porque a linha e longa.
    tab5_marco_t m[12];
    const int nm = tab5_marcos_entre(t - 300000, t + 2000, m, 12);
    if (nm == 0) {
      ESP_LOGW(TAG, "  marcos: nenhum nos 300 ms antes");
    } else {
      char linha[400];
      int k = snprintf(linha, sizeof(linha), "  marcos:");
      for (int i = 0; i < nm && k < (int)sizeof(linha) - 48; ++i) {
        k += snprintf(linha + k, sizeof(linha) - k, " [%+ldms %s %ld]",
                      (long)((m[i].us - t) / 1000), m[i].o_que, (long)m[i].valor);
      }
      ESP_LOGW(TAG, "%s", linha);
    }
  }
  s_atrasos_ant = atr;

  uint32_t st0 = 0, st1 = 0;
  const uint32_t err = tab5_quadro_erros_dsi(&st0, &st1);
  if (!primeira && err > s_dsi_erros_ant) {
    const char* app = sistema_app_atual();
    evento("DSI host: erro st0=%08lx st1=%08lx (+%lu quadros) com %s",
           (unsigned long)st0, (unsigned long)st1, (unsigned long)(err - s_dsi_erros_ant),
           app ? app : "a home");
  }
  s_dsi_erros_ant = err;
}

// Por tarefa: CPU presa em alta, stack no fim, nascimento e fim.
static void vigiar_tarefas(const foto_bruta_t& m, bool primeira, const mon_foto_t& velha)
{
  const UBaseType_t n = m.n;
  const uint64_t total = m.total;
  const uint64_t* deltas = m.deltas;

  // Por tarefa: CPU presa em alta, stack no fim, nascimento. O estado anterior
  // de cada uma e reconstruido aqui - as que sumiram ficam de fora.
  static anterior_t novo_ant[MON_MAX_TAREFAS];
  for (UBaseType_t i = 0; i < n; ++i) {
    const char* nome = nome_efetivo(s_status[i]);
    const anterior_t* a = anterior_de(s_status[i].xTaskNumber);
    anterior_t& b = novo_ant[i];
    b.numero       = s_status[i].xTaskNumber;
    b.tempo        = (uint64_t)s_status[i].ulRunTimeCounter;
    b.seg_alta     = a ? a->seg_alta : 0;
    b.alerta_cpu   = a ? a->alerta_cpu : false;
    b.alerta_pilha = a ? a->alerta_pilha : false;

    if (!a && !primeira) {
      if (do_ciclo_do_c6(nome))  { ++s_ciclo_c6_tarefas; }
      else if (!efemera(nome))   { evento("tarefa nova: %s", nome); }
    }

    const float pct = total ? (100.0f * (float)deltas[i] / (float)total) : 0.0f;
    if (strncmp(nome, "IDLE", 4) != 0) {
      if (pct > CPU_TAREFA_ALTA) {
        if (++b.seg_alta >= CPU_TAREFA_SEG && !b.alerta_cpu) {
          b.alerta_cpu = true;
          evento("%s em %.0f%% de CPU ha %ds", nome, (double)pct, b.seg_alta);
        }
      } else {
        b.seg_alta = 0;
        if (pct < CPU_TAREFA_OK) { b.alerta_cpu = false; }
      }
    }
    const uint32_t pilha = (uint32_t)s_status[i].usStackHighWaterMark * sizeof(StackType_t);
    if (!b.alerta_pilha && pilha < PILHA_BAIXA) {
      b.alerta_pilha = true;
      evento("pilha de %s quase no fim: %luB livres", nome, (unsigned long)pilha);
    }
  }
  if (!primeira) {
    for (int k = 0; k < s_n_ant; ++k) {
      bool viva = false;
      for (UBaseType_t i = 0; i < n; ++i) { if (novo_ant[i].numero == s_ant[k].numero) { viva = true; break; } }
      if (!viva) {
        const char* nome = "?";
        for (int j = 0; j < velha.n; ++j) { if (velha.t[j].numero == s_ant[k].numero) { nome = velha.t[j].nome; } }
        if (do_ciclo_do_c6(nome))  { ++s_ciclo_c6_tarefas; }
        else if (!efemera(nome))   { evento("tarefa encerrada: %s", nome); }
      }
    }
  }
  memcpy(s_ant, novo_ant, sizeof(anterior_t) * n);
  s_n_ant = (int)n;
}

// MEMORIA DO MINUTO: a fragmentacao vira numero (arquivo 'memoria').
static void gravar_memoria_minuto(uint32_t agora, const mon_foto_t& nova)
{
  // ---- memoria do minuto: a fragmentacao vira numero ----------------------
  // frag % = 1 - (maior bloco / livre): 0 = tudo num pedaco so; quanto maior,
  // mais picado esta o heap interno. 'blocos' = pedacos livres separados.
  multi_heap_info_t hi;
  heap_caps_get_info(&hi, MALLOC_CAP_INTERNAL);
  pool_estado_t pe;
  pool_estado(&pe);
  const uint32_t livre = (uint32_t)hi.total_free_bytes;
  const float frag = livre ? 100.0f * (1.0f - (float)hi.largest_free_block / (float)livre) : 0.0f;
  if (livre < s_mm_ram_min)                      { s_mm_ram_min = livre; }
  if (hi.largest_free_block < s_mm_bloco_min)    { s_mm_bloco_min = (uint32_t)hi.largest_free_block; }
  if (nova.psram.livre < s_mm_psram_min)         { s_mm_psram_min = nova.psram.livre; }
  if (hi.free_blocks > s_mm_blocos_max)          { s_mm_blocos_max = (uint32_t)hi.free_blocks; }
  if (frag > s_mm_frag_max)                      { s_mm_frag_max = frag; }
  if ((uint32_t)pe.ocupadas > s_mm_ocupadas_max) { s_mm_ocupadas_max = (uint32_t)pe.ocupadas; }
  if (++s_mm_amostras >= 60) {
    char h[12], linha[112];
    hora_texto(h, sizeof(h));
    snprintf(linha, sizeof(linha), "%s,%lu,%lu,%lu,%lu,%.0f,%lu,%lu,%lu\n", h, (unsigned long)agora,
             (unsigned long)(s_mm_ram_min / 1024), (unsigned long)(s_mm_bloco_min / 1024),
             (unsigned long)s_mm_blocos_max, (double)s_mm_frag_max,
             (unsigned long)(s_mm_psram_min / 1024), (unsigned long)s_mm_ocupadas_max,
             (unsigned long)pe.dinamicas);
    anexar("memoria",
           "hora,uptime_s,ram_livre_min_kb,maior_bloco_min_kb,blocos_livres_max,frag_max_pct,psram_livre_min_kb,vagas_ocupadas_max,vagas_dinamicas\n",
           linha, 1, sizeof(linha));
    s_mm_ram_min = s_mm_bloco_min = s_mm_psram_min = UINT32_MAX;
    s_mm_blocos_max = s_mm_ocupadas_max = 0; s_mm_frag_max = 0; s_mm_amostras = 0;
  }
}

// QUADROS DO MINUTO: o custo da interface (arquivo 'quadros2').
static void gravar_quadros_minuto(uint32_t agora)
{
  // ---- quadros do minuto: o custo da interface ----------------------------
  // So grava minuto que TEVE quadro: tela parada nao gasta escrita no cartao.
  // MB de copia = leitura + escrita na PSRAM (x4 por pixel); desenhado = so
  // escrita (x2); ms = media por quadro. p1..p4mais = voltas da interface que
  // terminaram em quadro, por quantos periodos do painel levaram - acima de
  // 1 o quadro perdeu a vez.
  if (++s_qd_amostras >= 60) {
    s_qd_amostras = 0;
    comp_estat_t a;
    comp_estat(&a);
    const comp_estat_t& b = s_qd_ant;
    const uint32_t q = a.quadros - b.quadros;
    if (q > 0) {
      auto ms = [&](uint64_t us) { return (double)us / 1000.0 / q; };
      char h[12], linha[200];
      hora_texto(h, sizeof(h));
      snprintf(linha, sizeof(linha),
               "%s,%lu,%lu,%lu,%lu,%.1f,%.1f,%.1f,%.2f,%.2f,%.2f,%.2f,%.2f,%lu,%lu,%lu,%lu\n",
               h, (unsigned long)agora, (unsigned long)q,
               (unsigned long)(a.cheios - b.cheios), (unsigned long)(a.estouros - b.estouros),
               (double)(a.px_quadro - b.px_quadro) * 2.0 / 1e6,
               (double)(a.px_sinc - b.px_sinc) * 4.0 / 1e6,
               (double)(a.px_rolar_dma - b.px_rolar_dma) * 4.0 / 1e6,
               ms(a.us_desenho - b.us_desenho), ms(a.us_copia - b.us_copia),
               ms(a.us_espera - b.us_espera), ms(a.us_rolar - b.us_rolar),
               ms(a.us_volta - b.us_volta),
               (unsigned long)(a.voltas[0] - b.voltas[0]), (unsigned long)(a.voltas[1] - b.voltas[1]),
               (unsigned long)(a.voltas[2] - b.voltas[2]), (unsigned long)(a.voltas[3] - b.voltas[3]));
      // O formato mudou com o modo direto: arquivo novo ("quadros2"), para
      // nao misturar colunas com o do dia.
      anexar("quadros2",
             "hora,uptime_s,quadros,cheios,estouros,mb_desenhado,mb_sinc,mb_rolagem_dma,"
             "ms_desenho,ms_copia,ms_espera,ms_rolagem,ms_volta,p1,p2,p3,p4mais\n",
             linha, 1, sizeof(linha));
    }
    s_qd_ant = a;
  }
}

// RESUMO DO MINUTO (arquivo 'resumo').
static void gravar_resumo_minuto(uint32_t agora, const mon_foto_t& nova)
{
  if (nova.cpu > s_min_cpu_max)          { s_min_cpu_max = nova.cpu; }
  if (nova.ram.livre < s_min_ram)        { s_min_ram = nova.ram.livre; }
  if (nova.psram.livre < s_min_psram)    { s_min_psram = nova.psram.livre; }
  if (nova.ram.maior_bloco < s_min_bloco){ s_min_bloco = nova.ram.maior_bloco; }
  if (++s_min_amostras >= 60) {
    char h[12], linha[112];
    hora_texto(h, sizeof(h));
    snprintf(linha, sizeof(linha), "%s,%lu,%.0f,%lu,%lu,%lu,%d\n", h, (unsigned long)agora,
             (double)s_min_cpu_max, (unsigned long)(s_min_ram / 1024),
             (unsigned long)(s_min_psram / 1024), (unsigned long)(s_min_bloco / 1024), nova.n);
    anexar("resumo", "hora,uptime_s,cpu_max_pct,ram_min_kb,psram_min_kb,bloco_min_kb,tarefas\n",
           linha, 1, sizeof(linha));
    s_min_cpu_max = 0; s_min_ram = s_min_psram = s_min_bloco = UINT32_MAX; s_min_amostras = 0;
  }
}

// PILHA MINIMA por tarefa, a cada PILHAS_PERIODO (arquivo 'pilhas').
static void gravar_pilhas(uint32_t agora)
{
  // Pilha minima por tarefa: uma linha a cada 10 min, "nome=livreB" separados
  // por ';'. O arquivo e curto (144 linhas/dia) e da para comparar com o
  // tamanho declarado de cada tarefa.
  if (agora - s_pilha_gravada_em >= PILHAS_PERIODO && s_pilha_n > 0) {
    s_pilha_gravada_em = agora;
    char h[12];
    hora_texto(h, sizeof(h));
    int o = snprintf(s_pilha_linha, sizeof(s_pilha_linha), "%s,%lu,", h, (unsigned long)agora);
    for (int k = 0; k < s_pilha_n && o < (int)sizeof(s_pilha_linha) - (MON_NOME + 12); ++k) {
      o += snprintf(s_pilha_linha + o, sizeof(s_pilha_linha) - o, "%s%s=%lu",
                    k ? ";" : "", s_pilha_nome[k], (unsigned long)s_pilha_min[k]);
    }
    snprintf(s_pilha_linha + o, sizeof(s_pilha_linha) - o, "\n");
    anexar("pilhas", "hora,uptime_s,tarefa=pilha_livre_min_bytes\n", s_pilha_linha, 1, sizeof(s_pilha_linha));
  }
}

// EVENTOS PENDENTES vao ao cartao de uma vez.
static void gravar_eventos(void)
{
  // Eventos pendentes vao ao cartao de uma vez.
  if (s_n_pend > 0) {
    anexar("eventos", "hora,uptime_s,evento\n", &s_pend[0][0], s_n_pend, sizeof(s_pend[0]));
    s_n_pend = 0;
  }
}

static void amostrar(bool primeira)
{
  const uint32_t agora = uptime_s();
  foto_bruta_t m;
  if (!tirar_foto(m)) { return; }
  calcular_deltas(m);

  // Estaticas: ~1,7KB cada, e so esta tarefa as usa - na stack, junto do
  // fprintf do cartao, apertariam os 6KB dela.
  EXT_RAM_BSS_ATTR static mon_foto_t nova, velha;
  memset(&nova, 0, sizeof(nova));
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  velha = s_foto;
  xSemaphoreGive(s_mutex);

  const float idle = preencher_tarefas(m, agora, nova, velha);
  anotar_pilhas_minimas(nova);
  preencher_cpu(idle, primeira, agora, nova, velha);
  preencher_memoria(primeira, agora, nova, velha);

  publicar_foto(nova);

  // ---- gatilhos -----------------------------------------------------------
  vigiar_ram_e_cpu(primeira, agora, nova);
  vigiar_underruns(primeira);
  vigiar_interface_presa();
  vigiar_quadro(primeira);
  vigiar_tarefas(m, primeira, velha);

  // ---- gravacao no cartao -------------------------------------------------
  gravar_memoria_minuto(agora, nova);
  gravar_quadros_minuto(agora);
  gravar_resumo_minuto(agora, nova);
  gravar_pilhas(agora);
  gravar_eventos();
}

static volatile bool s_zerar_pedido = false;
static volatile UBaseType_t s_zerar_tarefa = 0;   // pedido de zerar o pico de UMA tarefa (0 = nenhum)
static void zerar_agora(void);
static void zerar_tarefa_agora(UBaseType_t numero);

static TaskHandle_t s_tarefa = nullptr;   // para o tab5_monitor_pedir_amostra acordar o laco

static void vTaskMonitor(void*)
{
  amostrar(true);
  for (;;) {
    // Tela acesa: uma amostra por segundo. TELA APAGADA: dorme 10 s seguidos -
    // a foto das tarefas e uma secao critica (~1 ms), ninguem olha o app
    // Tarefas no escuro, e acordar todo segundo custaria sono leve (bateria).
    // Quem precisa de foto nova na hora (o app Tarefas ao abrir) chama
    // tab5_monitor_pedir_amostra(), que acorda o laco antes do prazo. A CPU de
    // cada janela vem de deltas, entao vale para qualquer intervalo.
    // Em repouso, na batida comum de 10 s (hal/tab5_batida.hpp): acorda junto
    // com o cartao, o Wi-Fi e a interface.
    const TickType_t espera = tab5_power_em_repouso() ? tab5_batida_falta_ticks(10000)
                                                      : pdMS_TO_TICKS(1000);
    ulTaskNotifyTake(pdTRUE, espera);
    if (s_zerar_pedido) { s_zerar_pedido = false; zerar_agora(); }
    if (s_zerar_tarefa) { const UBaseType_t n = s_zerar_tarefa; s_zerar_tarefa = 0; zerar_tarefa_agora(n); }
    amostrar(false);
  }
}

void tab5_monitor_pedir_amostra(void)
{
  if (s_tarefa) { xTaskNotifyGive(s_tarefa); }
}

// ---------------------------------------------------------------------------
// API
// ---------------------------------------------------------------------------
void tab5_monitor_iniciar(void)
{
  if (s_mutex) { return; }
#if ( configGENERATE_RUN_TIME_STATS != 1 )
  ESP_LOGE(TAG, "CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS desligado - sem CPU por tarefa");
#endif
  s_mutex  = xSemaphoreCreateMutex();
  tab5_memoria_iniciar();   // callback de malloc falho (so conta; o monitor le)
  // Na PSRAM: so a tarefa do monitor le isto, e o uxTaskGetSystemState
  // suspende o escalonador, nao desliga o cache.
  s_status = (TaskStatus_t*)heap_caps_malloc(MON_MAX_TAREFAS * sizeof(TaskStatus_t), MALLOC_CAP_SPIRAM);
  // Historico por tarefa (~4,2 KB), tambem na PSRAM. Sem ele o resto funciona.
  s_ht = (hist_tarefa_t*)heap_caps_calloc(1, sizeof(hist_tarefa_t), MALLOC_CAP_SPIRAM);
  if (!s_ht) { ESP_LOGW(TAG, "sem memoria para o historico por tarefa"); }
  if (!s_mutex || !s_status) { ESP_LOGE(TAG, "sem memoria"); return; }
  {
    TaskHandle_t h = nullptr;
    xTaskCreatePinnedToCore(vTaskMonitor, "monitor", 6144, nullptr, 1, &h, tskNO_AFFINITY);
    s_tarefa = h;
    tab5_dono_registrar(h, DONO_SERVICO, "Monitor");   // ver hal/tab5_donos.hpp
  }
}

bool tab5_monitor_foto(mon_foto_t* out)
{
  if (!s_mutex || !out) { return false; }
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  const bool ok = s_tem_foto;
  if (ok) { *out = s_foto; }
  xSemaphoreGive(s_mutex);
  return ok;
}

int tab5_monitor_historico(float* cpu, uint32_t* ram, uint32_t* psram, int max)
{
  if (!s_mutex) { return 0; }
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  const int n = (s_h_n < max) ? s_h_n : max;
  const int inicio = (s_h_i - n + MON_HIST_N) % MON_HIST_N;
  for (int k = 0; k < n; ++k) {
    const int i = (inicio + k) % MON_HIST_N;
    if (cpu)   { cpu[k]   = s_h_cpu[i]; }
    if (ram)   { ram[k]   = s_h_ram[i]; }
    if (psram) { psram[k] = s_h_psram[i]; }
  }
  xSemaphoreGive(s_mutex);
  return n;
}

int tab5_monitor_eventos(mon_evento_t* out, int max)
{
  if (!s_mutex) { return 0; }
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  const int n = (s_ev_n < max) ? s_ev_n : max;
  for (int k = 0; k < n; ++k) {
    out[k] = s_ev[(s_ev_i - 1 - k + MON_EVENTOS_N) % MON_EVENTOS_N];
  }
  xSemaphoreGive(s_mutex);
  return n;
}

uint32_t tab5_monitor_total_eventos(void) { return s_ev_total; }

// Chamada pela INTERFACE: so pede. Quem zera e a tarefa do monitor, no
// comeco da proxima amostra - o estado dos gatilhos e a queue do cartao sao
// dela, e mexer neles de outra tarefa seria corrida.
void tab5_monitor_zerar_picos(void) { s_zerar_pedido = true; }

int tab5_monitor_hist_tarefa(UBaseType_t numero, float* pct, int max)
{
  if (!s_mutex || !s_ht || !pct || max <= 0) { return 0; }
  int n = 0;
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  for (int v = 0; v < MON_MAX_TAREFAS; ++v) {
    if (!s_ht->usada[v] || s_ht->numero[v] != numero) { continue; }
    n = (s_ht->n[v] < max) ? s_ht->n[v] : max;
    const int inicio = (s_ht_i - n + MON_HIST_TAREFA_N) % MON_HIST_TAREFA_N;
    for (int k = 0; k < n; ++k) {
      pct[k] = s_ht->dados[v][(inicio + k) % MON_HIST_TAREFA_N] / 2.0f;
    }
    break;
  }
  xSemaphoreGive(s_mutex);
  return n;
}

// Como em tab5_monitor_zerar_picos: so ANOTA o pedido; quem zera e a tarefa do
// monitor, entre duas amostras. Mexer em s_foto daqui seria corrida com o
// amostrar (ele copia a foto velha e depois grava a nova por cima).
void tab5_monitor_zerar_pico_tarefa(UBaseType_t numero)
{
  s_zerar_tarefa = numero;
  tab5_monitor_pedir_amostra();   // ja na proxima volta
}

// Roda na tarefa do monitor. A foto guarda o pico; a proxima amostra parte dela.
static void zerar_tarefa_agora(UBaseType_t numero)
{
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  const uint32_t agora = uptime_s();
  for (int i = 0; i < s_foto.n; ++i) {
    if (s_foto.t[i].numero == numero) { s_foto.t[i].pct_pico = s_foto.t[i].pct; s_foto.t[i].pct_pico_em = agora; }
  }
  xSemaphoreGive(s_mutex);
}

bool tab5_monitor_programa(uint32_t* usado, uint32_t* total)
{
  const esp_partition_t* p = esp_ota_get_running_partition();
  if (!p) { return false; }
  if (usado) {
    esp_partition_pos_t pos = { .offset = p->address, .size = p->size };
    esp_image_metadata_t meta;
    if (esp_image_get_metadata(&pos, &meta) != ESP_OK) { return false; }
    *usado = meta.image_len;
  }
  if (total) { *total = (uint32_t)p->size; }
  return true;
}

static void zerar_agora(void)
{
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  const uint32_t agora = uptime_s();
  s_foto.cpu_pico = s_foto.cpu; s_foto.cpu_pico_em = agora;
  for (int i = 0; i < s_foto.n; ++i) { s_foto.t[i].pct_pico = s_foto.t[i].pct; s_foto.t[i].pct_pico_em = agora; }
  s_foto.ram.min_livre   = s_foto.ram.livre;         s_foto.ram.min_livre_em = agora;
  s_foto.ram.min_bloco   = s_foto.ram.maior_bloco;   s_foto.ram.min_bloco_em = agora;
  s_foto.psram.min_livre = s_foto.psram.livre;       s_foto.psram.min_livre_em = agora;
  s_foto.psram.min_bloco = s_foto.psram.maior_bloco; s_foto.psram.min_bloco_em = agora;
  xSemaphoreGive(s_mutex);
  s_pilha_n = 0;
  pool_pilhas_zerar();
  s_ram_recorde_avisado = UINT32_MAX;
  evento("picos zerados pelo usuario");
}
