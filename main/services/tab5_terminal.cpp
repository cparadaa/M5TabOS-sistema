// TERMINAL - ver tab5_terminal.hpp.
#include "idioma.h"
#include "tab5_terminal.hpp"

#include <stdio.h>
#include <string.h>
#include <atomic>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "console.hpp"
#include "fundo.h"
#include "recursos.h"
#include "tab5_memoria.hpp"

static const char* TAG = "terminal";

// ---------------------------------------------------------------------------
// ESTADO. Cada console e um term_t; o vetor com os TERM_INST fica na PSRAM.
// Uma trava so para todos (s_mx): as copias sao de uma linha e quase nunca
// disputam. Os campos de um console so mudam sob a trava, salvo os marcados.
// ---------------------------------------------------------------------------
typedef struct { uint8_t n; uint8_t tipo; char t[TERM_LINHA_MAX]; } linha_t;   // 128 B

#define FILA_N 4
#define HIST_N 16

typedef struct {
  bool em_uso;                  // 0: sempre; extras: entre reservar e soltar
  int  ssh;                     // fase 2: sessao SSH propria deste console (-1 = nenhuma). Sem logica ainda.

  // A saida: o anel de linhas (so sob a trava; o gancho de memoria pode soltar).
  linha_t*  lin;                // PSRAM, TERM_LINHAS
  int       ini, qtd;
  bool      aberta;             // a ultima linha ainda recebe texto (sem '\n')
  uint32_t  total;              // linhas ja criadas (a numeracao absoluta)
  volatile uint32_t versao;     // sobe sob a trava; a leitura de fora nao trava
  volatile bool     app_aberto; // a tela do app Terminal esta aberta
  volatile uint32_t visto_ms;   // a ultima vez que alguem olhou a versao (app ou pagina do PC)

  // O leitor ANSI (ESC[...): 0 = texto, 1 = viu ESC, 2 = dentro de ESC[...
  uint8_t esc;
  char    esc_par[8];
  uint8_t esc_n;

  // O que se digitou: a fila de comandos e o historico (setas).
  char fila[FILA_N][TERM_ENTRADA];
  char hist[HIST_N][TERM_ENTRADA];
  int  fila_ini, fila_n, hist_ini, hist_n;
  bool rodando;                 // o corpo do fundo esta no laco
  bool no_corpo;                // corpo_de ainda nao retornou (sistema_fundo_ativo fica false antes disso)

  // A execucao.
  volatile bool parar;          // Ctrl+C
  fundo_t*      f;              // o fundo que roda agora (so o corpo escreve)
  FILE*         saida;          // o stdout da tarefa dos comandos (criado uma vez, nunca fechado)
  console_sessao_t sessao;      // pasta atual e ganchos desta instancia

  // O COMANDO QUE LE (console_ler_linha): enquanto 'lendo', a linha digitada
  // e dele - vai para 'resp' em vez de virar comando novo na fila.
  SemaphoreHandle_t resp_sem;
  bool lendo, oculto, tem_resp;
  char pergunta[80];
  char resp[TERM_ENTRADA];
} term_t;

static std::atomic<term_t*> s_vet{nullptr};   // o vetor (PSRAM); nullptr ate o primeiro uso
static SemaphoreHandle_t    s_mx = nullptr;   // criada junto do vetor, antes de ele ser publicado
static esp_timer_handle_t   s_relogio = nullptr;   // so roda enquanto houver console extra reservado

static void travar(void)    { xSemaphoreTake(s_mx, portMAX_DELAY); }
static void destravar(void) { xSemaphoreGive(s_mx); }

static uint32_t agora_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

// O console 't' se esta em uso (o 0 sempre; extra so reservado); senao nullptr.
static term_t* inst(int t)
{
  term_t* v = s_vet.load(std::memory_order_acquire);
  if (!v || t < 0 || t >= TERM_INST || !v[t].em_uso) { return nullptr; }
  return &v[t];
}

// O texto mudou (sob a trava). Nao e ++ por ser volatile (C++20 reclama).
static void tocar(term_t* x) { x->versao = x->versao + 1; }

static int indice(const term_t* x) { return (int)(x - s_vet.load()); }

static bool interrompido(console_sessao_t* s)
{
  const term_t* x = (const term_t*)s->usuario;
  return x->parar || (x->f && !fundo_rodando(x->f));
}

// ---------------------------------------------------------------------------
// AS LINHAS
// ---------------------------------------------------------------------------
static linha_t* nova_linha(term_t* x, term_tipo_t tipo)
{
  int i;
  if (x->qtd < TERM_LINHAS) { i = (x->ini + x->qtd++) % TERM_LINHAS; }
  else                      { i = x->ini; x->ini = (x->ini + 1) % TERM_LINHAS; }   // a mais antiga sai
  x->lin[i].n = 0;
  x->lin[i].tipo = (uint8_t)tipo;
  x->aberta = true;
  ++x->total;
  return &x->lin[i];
}

static linha_t* ultima(term_t* x) { return &x->lin[(x->ini + x->qtd - 1) % TERM_LINHAS]; }

static void limpar_trancado(term_t* x) { x->ini = x->qtd = 0; x->aberta = false; }

// Um byte do que o comando escreveu. Entende '\n', '\t', o ESC[2J do 'clear'
// e pula o resto das sequencias ANSI (cor, cursor) - nao ha onde usa-las aqui.
static void por_byte(term_t* x, uint8_t c, term_tipo_t tipo)
{
  if (x->esc == 1) { x->esc = (c == '[') ? 2 : 0; x->esc_n = 0; return; }
  if (x->esc == 2) {
    if (c >= 0x40 && c <= 0x7E) {   // a letra final da sequencia
      x->esc = 0;
      if (c == 'J' && x->esc_n == 1 && x->esc_par[0] == '2') { limpar_trancado(x); }
    } else if (x->esc_n < sizeof(x->esc_par)) {
      x->esc_par[x->esc_n++] = (char)c;
    }
    return;
  }
  if (c == 0x1B) { x->esc = 1; return; }
  if (c == '\n') {
    if (!x->aberta) { nova_linha(x, tipo); }   // linha vazia tambem e linha
    x->aberta = false;
    return;
  }
  if (c == '\t') {
    for (int k = 0; k < 8; ++k) {
      por_byte(x, ' ', tipo);
      if (x->aberta && ultima(x)->n % 8 == 0) { break; }
    }
    return;
  }
  if (c < 0x20 || c == 0x7F) { return; }
  linha_t* l = x->aberta ? ultima(x) : nova_linha(x, tipo);
  // Cheia: continua na seguinte, sem cortar um caractere UTF-8 no meio (o
  // byte de continuacao, 10xxxxxx, ainda cabe na folga de 4).
  const bool comeco = c < 0x80 || c >= 0xC0;
  if (l->n >= TERM_LINHA_MAX || (comeco && l->n >= TERM_LINHA_MAX - 4)) { l = nova_linha(x, tipo); }
  l->t[l->n++] = (char)c;
}

static void escrever(term_t* x, const char* b, int n, term_tipo_t tipo)
{
  if (n <= 0) { return; }
  travar();
  if (!x->lin) { destravar(); return; }   // so sob a trava: o gancho de memoria pode soltar as linhas
  for (int i = 0; i < n; ++i) { por_byte(x, (uint8_t)b[i], tipo); }
  tocar(x);
  destravar();
}

static void aviso(term_t* x, const char* t) { escrever(x, t, (int)strlen(t), TERM_AVISO); }

// O stdout da tarefa dos comandos; 'cookie' e o console (ver fwopen em tab5_terminal_abrir).
static int ao_escrever(void* cookie, const char* b, int n)
{
  escrever((term_t*)cookie, b, n, TERM_SAIDA);
  return n;
}

// ---------------------------------------------------------------------------
// A PARTE DE FUNDO: tira linhas da fila e roda, ate a fila secar
// ---------------------------------------------------------------------------
static bool tirar(term_t* x, char* linha)
{
  travar();
  const bool tem = x->fila_n > 0;
  if (tem) {
    memcpy(linha, x->fila[x->fila_ini], TERM_ENTRADA);
    x->fila_ini = (x->fila_ini + 1) % FILA_N;
    --x->fila_n;
  }
  destravar();
  return tem;
}

// O nome do fundo de cada console (a pastilha na barra e o do 'fundo' no console).
static constexpr const char* FUNDO_NOME[TERM_INST] = { "Terminal", "Terminal 2", "Terminal 3" };

static void corpo_de(int i, fundo_t* f)
{
  term_t* const x = &s_vet.load()[i];
  travar();
  x->no_corpo = true;   // so volta a false no fim: ate la o console nao pode ser solto
  destravar();
  x->f = f;
  FILE* const antes_out = stdout;
  FILE* const antes_err = stderr;
  stdout = x->saida;
  stderr = x->saida;
  char linha[TERM_ENTRADA];
  // Comando rodando com a tela apagada: o aperto de mao do TLS (um HTTPS)
  // estoura o prazo a 40 MHz - a politica de PROCESSAMENTO segura 200.
  sistema_recurso_usar(RECURSO_PROCESSAMENTO, FUNDO_NOME[i]);
  // Fila seca, sai na hora: a vaga do pool volta a dormir, e o proximo
  // comando liga outro fundo (barato - a tarefa ja existe no pool). O
  // 'sobrou' e conferido sob a trava, junto com o rodando = false: a linha
  // que chega nesse instante ou e vista aqui, ou liga um fundo novo.
  for (;;) {
    // Pediram para parar (o X da central, o ocioso): o que esperava na fila
    // desiste e o loop sai entre dois comandos.
    if (!fundo_rodando(f)) {
      travar();
      x->fila_n = 0;
      x->rodando = false;
      destravar();
      break;
    }
    if (!tirar(x, linha)) {
      travar();
      const bool sobrou = x->fila_n > 0;
      if (!sobrou) { x->rodando = false; }
      destravar();
      if (!sobrou) { break; }
      continue;
    }
    x->parar = false;
    fundo_estado(f, 1, linha);   // o resumo da pastilha, se ela aparecer
    fundo_atividade(f);
    console_executar(&x->sessao, linha);
    fundo_atividade(f);
    travar();
    x->lendo = x->tem_resp = false;
    x->pergunta[0] = 0;
    memset(x->resp, 0, sizeof(x->resp));
    tocar(x);
    const bool parou = x->parar;
    x->parar = false;
    destravar();
    if (parou) { aviso(x, "^C\n"); }
  }
  sistema_recurso_soltar(RECURSO_PROCESSAMENTO, FUNDO_NOME[i]);
  fflush(stdout);
  stdout = antes_out;
  stderr = antes_err;
  x->f = nullptr;
  travar();
  x->no_corpo = false;
  destravar();
}

// O kernel identifica a parte de fundo pela definicao, e o corpo nao recebe
// contexto: um corpo de uma linha para cada console, que diz qual e.
static void corpo0(fundo_t* f) { corpo_de(0, f); }
static void corpo1(fundo_t* f) { corpo_de(1, f); }
static void corpo2(fundo_t* f) { corpo_de(2, f); }

// A sessao do Terminal pergunta pela barra da tela (console_ler_linha).
static int ler_linha(console_sessao_t* s, const char* pergunta, char* out, size_t n, bool oculto, uint32_t espera_ms)
{
  term_t* const x = (term_t*)s->usuario;
  travar();
  const bool mudou = !x->lendo || x->oculto != oculto || strcmp(x->pergunta, pergunta ? pergunta : "") != 0;
  x->lendo = true;
  x->oculto = oculto;
  snprintf(x->pergunta, sizeof(x->pergunta), "%s", pergunta ? pergunta : "");
  if (mudou) { tocar(x); }   // a barra troca o prompt
  destravar();
  for (uint32_t t = 0;; t += 100) {
    travar();
    const bool tem = x->tem_resp;
    if (tem) { snprintf(out, n, "%s", x->resp); x->tem_resp = false; memset(x->resp, 0, sizeof(x->resp)); }
    destravar();
    if (tem) { return 1; }
    if (interrompido(s)) { return -1; }
    if (t >= espera_ms) { return 0; }
    xSemaphoreTake(x->resp_sem, pdMS_TO_TICKS(100));
  }
}

// A MESMA PILHA DO CONSOLE (8 KB, console.cpp): o Terminal roda os mesmos
// comandos. Com 6 KB o monitor registrou so 256 B livres (07/11/2026) - a
// um passo de estourar. Maior que as vagas do pool: vira tarefa comum
// enquanto houver comando na fila e devolve a RAM ao terminar. Pilha na RAM
// interna - comando que grava na NVS (wifi, ble) nao pode rodar com pilha
// na PSRAM.
// Comando curto (ls, cd, help) nao pisca na barra; o que passa de 3 s
// (ping, copia, berry) aparece, com o X para parar.
// Um comando (ssh, ping, copia) pode durar a sessao inteira sem dar sinal
// nem atividade para o fundo: nem "ocioso" nem "travado" valem aqui. O
// loop sai sozinho quando a fila seca.
// Tres definicoes iguais, so o nome e o corpo mudam. Sem limite proprio de
// quantas rodam juntas: a admissao do kernel (4 vagas) ja enfileira o resto.
#define FUNDO_TERMINAL(i_, corpo_) {     \
  .nome = FUNDO_NOME[i_],                \
  .corpo = corpo_,                       \
  .pilha = 8192,                         \
  .perfil = { },                         \
  .ao_iniciar = nullptr,                 \
  .ao_parar = nullptr,                   \
  .com_som = fundo_silencioso,           \
  .aviso_ms = 3000,                      \
  .classe    = FUNDO_TRABALHO,           \
  .ocioso_s  = FUNDO_NUNCA,              \
  .travado_s = FUNDO_NUNCA,              \
}

static const fundo_def_t FUNDOS[TERM_INST] = {
  FUNDO_TERMINAL(0, corpo0),
  FUNDO_TERMINAL(1, corpo1),
  FUNDO_TERMINAL(2, corpo2),
};

// ---------------------------------------------------------------------------
// OS CONSOLES: criar o vetor, reservar, liberar
// ---------------------------------------------------------------------------
// Prepara a sessao de comandos de um console (a pasta atual e os ganchos).
static void preparar_sessao(term_t* x, int t)
{
  snprintf(x->sessao.cwd, sizeof(x->sessao.cwd), "/sdcard");
  x->sessao.interrompido = interrompido;
  x->sessao.ler_linha = ler_linha;
  x->sessao.interativo = true;   // a tela do app e a pagina /terminal/
  x->sessao.numero = t + 1;      // o numero que o usuario ve em "ocupado no console N"
  x->sessao.usuario = x;
  x->ssh = -1;
}

// Cria a trava e o vetor na primeira vez; o console 0 ja nasce em uso.
static bool iniciar(void)
{
  if (s_vet.load(std::memory_order_acquire)) { return true; }
  SemaphoreHandle_t mx = xSemaphoreCreateMutex();
  term_t* v = (term_t*)heap_caps_calloc(TERM_INST, sizeof(term_t), MALLOC_CAP_SPIRAM);
  SemaphoreHandle_t sem = xSemaphoreCreateBinary();
  if (!mx || !v || !sem) {
    if (mx)  { vSemaphoreDelete(mx); }
    if (sem) { vSemaphoreDelete(sem); }
    heap_caps_free(v);
    return false;
  }
  v[0].em_uso = true;
  v[0].resp_sem = sem;
  preparar_sessao(&v[0], 0);
  // Duas tarefas podem chegar aqui juntas: a que perde da o seu de volta.
  static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
  bool fui_eu = false;
  taskENTER_CRITICAL(&mux);
  if (!s_vet.load()) { s_mx = mx; s_vet.store(v, std::memory_order_release); fui_eu = true; }
  taskEXIT_CRITICAL(&mux);
  if (!fui_eu) { vSemaphoreDelete(mx); vSemaphoreDelete(sem); heap_caps_free(v); }
  return true;
}

// Um console extra pode voltar a ficar livre? Nada rodando, na fila, perguntando
// nem com a tela aberta, e o fundo parado (o corpo ainda usa a saida ao sair).
// Com 'exige_prazo', so se ninguem olha ha TERM_PRAZO_MS. Sob a trava.
static bool pode_soltar(const term_t* x, bool exige_prazo)
{
  if (x->rodando || x->no_corpo || x->fila_n > 0 || x->lendo || x->app_aberto) { return false; }
  if (sistema_fundo_ativo(&FUNDOS[indice(x)])) { return false; }
  return !exige_prazo || agora_ms() - x->visto_ms > TERM_PRAZO_MS;
}

// Devolve o console extra: solta as linhas e zera o estado (a saida e a
// semaforo da pergunta ficam: sao criados uma vez so). Sob a trava.
static void soltar_trancado(term_t* x)
{
  heap_caps_free(x->lin);
  SemaphoreHandle_t sem = x->resp_sem;
  FILE* const saida = x->saida;
  memset(x, 0, sizeof(*x));
  x->resp_sem = sem;
  x->saida = saida;
  x->ssh = -1;
  ESP_LOGI(TAG, "console liberado");
}

// A cada 10 s, enquanto houver extra reservado: o que ninguem olha ha 60 s
// volta a ficar livre. Sem tarefa: roda no timer do sistema. Quando nenhum
// extra resta, o proprio timer para (e reservar o liga de novo).
static void ao_relogio(void*)
{
  term_t* const v = s_vet.load();
  bool resta = false;
  travar();
  for (int i = 1; i < TERM_INST; ++i) {
    if (!v[i].em_uso) { continue; }
    if (pode_soltar(&v[i], true)) { soltar_trancado(&v[i]); }
    else                          { resta = true; }
  }
  if (!resta) { esp_timer_stop(s_relogio); }
  destravar();
}

int tab5_terminal_reservar(void)
{
  if (!iniciar()) { return -1; }
  term_t* const v = s_vet.load();
  int achou = -1;
  travar();
  for (int i = 1; i < TERM_INST && achou < 0; ++i) {
    if (v[i].em_uso) { continue; }
    if (!v[i].resp_sem) { v[i].resp_sem = xSemaphoreCreateBinary(); }
    if (!v[i].resp_sem) { break; }   // sem RAM interna para o semaforo
    preparar_sessao(&v[i], i);
    v[i].visto_ms = agora_ms();
    v[i].em_uso = true;
    achou = i;
  }
  if (achou >= 0) {
    if (!s_relogio) {
      const esp_timer_create_args_t a = { .callback = ao_relogio, .arg = nullptr,
                                          .dispatch_method = ESP_TIMER_TASK, .name = "terminal",
                                          .skip_unhandled_events = true };
      // Sem o timer o prazo de 60 s nao roda; os extras ainda voltam por soltar().
      if (esp_timer_create(&a, &s_relogio) != ESP_OK) { s_relogio = nullptr; ESP_LOGW(TAG, "sem timer: consoles extras so voltam por soltar()"); }
    }
    if (s_relogio && !esp_timer_is_active(s_relogio)) { esp_timer_start_periodic(s_relogio, 10 * 1000 * 1000); }
  }
  destravar();
  // As linhas e a saudacao; sem memoria, devolve o console.
  if (achou >= 0 && !tab5_terminal_abrir(achou)) { tab5_terminal_soltar(achou); return -1; }
  return achou;
}

void tab5_terminal_soltar(int t)
{
  if (t <= 0) { return; }   // o 0 nunca e liberado
  term_t* const x = inst(t);
  if (!x) { return; }
  travar();
  if (x->em_uso && pode_soltar(x, false)) { soltar_trancado(x); }
  destravar();
}

bool tab5_terminal_ativo(int t) { return inst(t) != nullptr; }

// ---------------------------------------------------------------------------
// API
// ---------------------------------------------------------------------------
// O GANCHO DE MEMORIA (ver tab5_memoria.hpp): as linhas (~51 KB de PSRAM por
// console) sao o historico que o usuario espera ver ao voltar ao Terminal,
// entao fechar o app NAO as solta - so a memoria apertada solta, e so se
// ninguem precisa delas: nenhum comando rodando, na fila ou perguntando; o
// fundo parado; a tela do app fechada; e ninguem olhando (a pagina do PC
// pergunta a versao a toda hora). Vale para cada console. Roda na interface e
// nao espera: sem a trava na hora, deixa.
static const uint32_t SEM_OLHAR_MS = 10 * 1000;

static void soltar_linhas(void)
{
  if (!s_mx || xSemaphoreTake(s_mx, 0) != pdTRUE) { return; }
  term_t* const v = s_vet.load();
  for (int i = 0; i < TERM_INST; ++i) {
    term_t* const x = &v[i];
    if (!x->em_uso || !x->lin) { continue; }
    const bool em_uso = x->rodando || x->no_corpo || x->fila_n > 0 || x->lendo || x->app_aberto ||
                        sistema_fundo_ativo(&FUNDOS[i]) ||
                        agora_ms() - x->visto_ms < SEM_OLHAR_MS;
    if (em_uso) { continue; }
    heap_caps_free(x->lin);
    x->lin = nullptr;
    limpar_trancado(x);   // qtd = 0: quem le ve "sem linhas"; total segue (a numeracao nao volta)
    ESP_LOGW(TAG, "memoria apertada: linhas do Terminal %d soltas", i + 1);
  }
  destravar();
}

bool tab5_terminal_abrir(int t)
{
  if (!iniciar()) { return false; }
  term_t* const x = inst(t);
  if (!x) { return false; }
  travar();
  if (!x->saida) {
    x->saida = fwopen(x, ao_escrever);   // o cookie e o proprio console
    if (x->saida) { setvbuf(x->saida, nullptr, _IONBF, 0); }   // sem buffer: cada printf ja chega inteiro
  }
  const bool tem_saida = x->saida != nullptr;
  x->visto_ms = agora_ms();   // quem abre esta olhando: o gancho de memoria espera
  const bool tem = x->lin != nullptr;
  destravar();
  if (!tem_saida) { return false; }
  if (!tem) {
    linha_t* novas = (linha_t*)heap_caps_calloc(TERM_LINHAS, sizeof(linha_t), MALLOC_CAP_SPIRAM);
    if (!novas) { ESP_LOGE(TAG, "sem PSRAM para as linhas"); return false; }
    travar();
    const bool fui_eu = !x->lin && x->em_uso;   // outra abertura pode ter chegado antes; ou o console foi solto
    if (fui_eu) { x->lin = novas; }
    destravar();
    if (!fui_eu) { heap_caps_free(novas); }
    else {
      char s[128];
      snprintf(s, sizeof(s), "M5tabOS %s - %s\n%s\n\n", esp_app_get_description()->version, FUNDO_NOME[t],
               tr("'help' lista os comandos; Ctrl+C para o que roda."));
      aviso(x, s);
    }
  }
  tab5_memoria_ao_apertar(soltar_linhas);   // idempotente: ja registrado devolve false
  return true;
}

// O app avisa quando a tela abre e fecha: com ela aberta as linhas nao saem.
void tab5_terminal_tela(int t, bool aberta)
{
  term_t* const x = inst(t);
  if (x) { x->app_aberto = aberta; }
}

void tab5_terminal_colunas(int t, int colunas)
{
  term_t* const x = inst(t);
  if (x) { x->sessao.colunas = colunas; }
}

bool tab5_terminal_enviar(int t, const char* linha)
{
  if (!linha) { return false; }
  // As linhas podem ter sido soltas pela memoria apertada (soltar_linhas):
  // quem digita esta usando o Terminal, entao elas voltam aqui (abrir nao faz
  // nada se ja existem).
  if (!tab5_terminal_abrir(t)) { return false; }
  term_t* const x = inst(t);
  if (!x) { return false; }
  // Um comando esta lendo: a linha e a resposta dele (a senha nao aparece
  // nem vai para o historico).
  travar();
  if (!x->lin) { destravar(); return false; }   // soltas de novo no meio: o comando nao se perde calado (false)
  const bool lendo = x->lendo && !x->tem_resp;
  bool oculto = x->oculto;
  if (lendo) { snprintf(x->resp, sizeof(x->resp), "%s", linha); x->tem_resp = true; }
  destravar();
  if (lendo) {
    char e[TERM_ENTRADA + 4];
    snprintf(e, sizeof(e), "%s\n", oculto ? "****" : linha);
    escrever(x, e, (int)strlen(e), TERM_COMANDO);
    xSemaphoreGive(x->resp_sem);
    return true;
  }
  char eco[TERM_ENTRADA + 170];
  tab5_terminal_prompt(t, eco, sizeof(eco));
  strlcat(eco, linha, sizeof(eco));
  strlcat(eco, "\n", sizeof(eco));
  escrever(x, eco, (int)strlen(eco), TERM_COMANDO);

  travar();
  // O historico guarda tambem linha vazia? Nao: e a de antes que se quer de novo.
  const int ult = (x->hist_ini + x->hist_n - 1 + HIST_N) % HIST_N;
  if (linha[0] && !(x->hist_n && !strcmp(x->hist[ult], linha))) {
    const int i = (x->hist_ini + x->hist_n) % HIST_N;
    snprintf(x->hist[i], TERM_ENTRADA, "%s", linha);
    if (x->hist_n < HIST_N) { ++x->hist_n; } else { x->hist_ini = (x->hist_ini + 1) % HIST_N; }
  }
  bool ok = true;
  if (!linha[0]) {
    destravar();
    return true;
  }
  x->visto_ms = agora_ms();   // quem digita esta usando
  if (x->fila_n >= FILA_N) {
    ok = false;
  } else {
    snprintf(x->fila[(x->fila_ini + x->fila_n) % FILA_N], TERM_ENTRADA, "%s", linha);
    ++x->fila_n;
  }
  const bool ligar = ok && !x->rodando;
  if (ligar) { x->rodando = true; }
  destravar();
  if (!ok) { aviso(x, "(a fila esta cheia - espere o comando que roda, ou Ctrl+C)\n"); return false; }
  // O kernel liga (na interface, na volta seguinte se veio de fora dela); o
  // anterior ainda saindo, ele espera a vaga e liga em seguida.
  if (ligar && !sistema_fundo_pedir(&FUNDOS[t])) { travar(); x->rodando = false; destravar(); }
  return true;
}

void tab5_terminal_interromper(int t)
{
  term_t* const x = inst(t);
  if (!x) { return; }
  travar();
  const bool algo = x->rodando || x->fila_n;
  x->fila_n = 0;   // o que esperava tambem sai
  destravar();
  if (algo) { x->parar = true; }
  else      { aviso(x, "^C\n"); }
}

void tab5_terminal_acrescentar(int t, const char* texto, term_tipo_t tipo)
{
  term_t* const x = inst(t);
  if (!x || !texto) { return; }
  escrever(x, texto, (int)strlen(texto), tipo);
  escrever(x, "\n", 1, tipo);   // uma linha vazia tambem e linha (por_byte)
}

bool tab5_terminal_ocupado(int t)
{
  term_t* const x = inst(t);
  if (!x) { return false; }
  travar();
  const bool o = x->rodando || x->fila_n > 0;
  destravar();
  return o;
}

void tab5_terminal_limpar(int t)
{
  term_t* const x = inst(t);
  if (!x) { return; }
  travar();
  if (!x->lin) { destravar(); return; }
  limpar_trancado(x);
  tocar(x);
  destravar();
}

uint32_t tab5_terminal_versao(int t)
{
  term_t* const x = inst(t);
  if (!x) { return 0; }
  x->visto_ms = agora_ms();   // a pagina do PC pergunta a toda hora: e o sinal de que alguem olha
  return x->versao;
}

uint32_t tab5_terminal_primeira(int t)
{
  term_t* const x = inst(t);
  if (!x) { return 0; }
  travar();
  const uint32_t p = x->total - (uint32_t)x->qtd;   // sem linhas qtd e 0: a numeracao segue certa
  destravar();
  return p;
}

int tab5_terminal_linhas(int t)
{
  term_t* const x = inst(t);
  if (!x) { return 0; }
  travar();
  const int n = x->qtd;
  destravar();
  return n;
}

int tab5_terminal_tamanho(int t, int i)
{
  term_t* const x = inst(t);
  if (!x) { return 0; }
  travar();
  const int n = (i >= 0 && i < x->qtd) ? x->lin[(x->ini + i) % TERM_LINHAS].n : 0;
  destravar();
  return n;
}

int tab5_terminal_linha(int t, int i, char* out, size_t n, term_tipo_t* tipo)
{
  term_t* const x = inst(t);
  if (!x || !out || !n) { return -1; }
  travar();
  if (i < 0 || i >= x->qtd) { destravar(); out[0] = 0; return -1; }
  const linha_t& l = x->lin[(x->ini + i) % TERM_LINHAS];
  const size_t k = l.n < n - 1 ? l.n : n - 1;
  memcpy(out, l.t, k);
  out[k] = 0;
  if (tipo) { *tipo = (term_tipo_t)l.tipo; }
  destravar();
  return (int)k;
}

int tab5_terminal_linha_abs(int t, uint32_t abs, char* out, size_t n, term_tipo_t* tipo)
{
  term_t* const x = inst(t);
  if (!x || !out || !n) { return -1; }
  travar();
  const uint32_t primeira = x->total - (uint32_t)x->qtd;
  if (abs < primeira || abs >= x->total) { destravar(); out[0] = 0; return -1; }
  const linha_t& l = x->lin[(x->ini + (int)(abs - primeira)) % TERM_LINHAS];
  const size_t k = l.n < n - 1 ? l.n : n - 1;
  memcpy(out, l.t, k);
  out[k] = 0;
  if (tipo) { *tipo = (term_tipo_t)l.tipo; }
  destravar();
  return (int)k;
}

bool tab5_terminal_lendo(int t, bool* oculto)
{
  term_t* const x = inst(t);
  if (!x) { return false; }
  travar();
  const bool l = x->lendo;
  if (oculto) { *oculto = x->oculto; }
  destravar();
  return l;
}

void tab5_terminal_prompt(int t, char* out, size_t n)
{
  term_t* const x = inst(t);
  if (x) {
    travar();
    const bool l = x->lendo;
    if (l) { snprintf(out, n, "%s", x->pergunta); }
    destravar();
    if (l) { return; }
  }
  // Sem trava: o 'cd' troca a pasta dentro do comando, e uma leitura no meio
  // da troca mostra o nome torto por um quadro so - o seguinte ja sai certo.
  snprintf(out, n, "%s $ ", (x && x->sessao.cwd[0]) ? x->sessao.cwd : "/sdcard");
}

bool tab5_terminal_historico(int t, int k, char* out, size_t n)
{
  term_t* const x = inst(t);
  if (!x || k < 0) { return false; }
  travar();
  const bool tem = k < x->hist_n;
  if (tem) { snprintf(out, n, "%s", x->hist[(x->hist_ini + x->hist_n - 1 - k + HIST_N) % HIST_N]); }
  destravar();
  return tem;
}
