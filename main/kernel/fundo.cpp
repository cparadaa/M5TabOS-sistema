#include "fundo.h"
#include "app.h"
#include "idioma.h"
#include "tab5_donos.hpp"
#include "tab5_memoria.hpp"   // nivel de memoria, limites e ganchos "solte cache"
#include "pool_tarefas.h"
#include "parada.hpp"      // pedir/confirmar a saida - o mesmo de GPS, Mesh e Mesh BLE
#include "internal.hpp"    // sistema_na_interface

#include <string.h>
#include <stdio.h>
#include <atomic>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

static const char* TAG = "fundo";

#define FUNDO_PRIORIDADE  1      // abaixo da interface (4), radios (3) e worker (2)
#define FUNDO_PARAR_MS    3000
#define FUNDO_CEDER_US    20000  // fundo_ceder() so cede de fato a cada 20 ms

// ---- OS NUMEROS DO SUPERVISOR (docs/SUPERVISOR_FUNDO.md) - todos aqui ---------
#define OCIOSO_PADRAO_S       300    // sem atividade por tanto tempo, fecha
#define TRAVADO_PADRAO_S      60     // sem sinal de vida por tanto tempo, "nao responde"
#define FILA_PRAZO_S          120    // o pedido que nao coube nesse tempo desiste
#define FILA_TENTATIVA_MS     2000   // sem nada mudar, de quanto em quanto tempo a fila tenta de novo
#define FILA_ATENDIDO_S       5      // pedido de um fundo que segue ativo: atendido depois disto
#define CRITICO_INTERVALO_MS  2000   // entre dois fechamentos por memoria
#define CRITICO_OCIOSO_S      60     // "ocioso" para escolher a vitima em CRITICO
// Quanto tempo o aviso do supervisor fica na barra (some sozinho:
// notif_publicar_prazo). "Fechado: sem uso" e so informativo; "pouca memoria"
// fica mais, para dar tempo de ver.
#define RECADO_INFO_MS        (20 * 1000)
#define RECADO_MEMORIA_MS     (5 * 60 * 1000)
// Admissao: a RAM interna livre, ja descontada a pilha, nao pode ficar abaixo
// da saida do ATENCAO; e o maior bloco tem que ter a pilha mais esta folga.
static constexpr uint32_t ADMISSAO_SOBRA_RAM   = MEM_ATENCAO_RAM_SAI;
static constexpr uint32_t ADMISSAO_FOLGA_BLOCO = 16u * 1024;

// As vagas de trabalho (FUNDO_MAX) e, por ultimo, a UNICA da midia.
#define FUNDO_VAGAS  (FUNDO_MAX + 1)
#define VAGA_MIDIA   FUNDO_MAX

// Por que a parada foi pedida - decide o aviso que o supervisor da no fim.
enum { MOTIVO_USUARIO = 0, MOTIVO_MEMORIA, MOTIVO_OCIOSO };

// A PARADA E A DO KERNEL (hal/parada.hpp), e nao uma maquina de estados
// propria. Antes havia uma (LIVRE, RODANDO, SAIU, ABANDONADA, LIXO) e quem
// parava ESPERAVA PERGUNTANDO o estado a cada 10 ms, ate 3 s, na tarefa da
// interface - o mesmo padrao que o parada.hpp aposentou nos servicos. Agora:
//   - a tarefa DA o semaforo 'saiu' como ultima coisa (parada_confirmar) e
//     NAO TOCA MAIS NA VAGA depois disso;
//   - quem para ESPERA NELE: acorda no instante da saida;
//   - passou do prazo, a vaga fica 'abandonada' com o pedido de pe, e
//     fundo_manter() limpa quando o semaforo finalmente for dado;
//   - o loop que termina sozinho e visto do mesmo jeito (semaforo dado sem
//     ninguem ter pedido).
// O semaforo 'saiu' e o 'acordar' nascem uma vez por vaga e nunca sao
// apagados: o trampolim pode dar o 'saiu' depois de a interface ter desistido.
struct fundo_s {
  const fundo_def_t*  def;
  volatile bool       em_uso;         // do iniciar ate a limpeza (finalizar)
  volatile bool       parar_pedido;   // alguem de fora da interface pediu (console)
  bool                parando;        // a interface esta dentro de sistema_fundo_parar()
  bool                abandonada;     // nao saiu no prazo: limpa quando sair
  parada_t            parada;         // pedido de parada e confirmacao de saida
  SemaphoreHandle_t   acordar;        // tira o loop de fundo_esperar(); criado 1x, nunca apagado
  int                 notif;
  bool                visivel;        // a pastilha ja foi publicada (ver aviso_ms)
  int64_t             desde_us;
  int64_t             cedeu_us;
  int64_t             pediu_us;       // parada pedida SEM ESPERA (0 = nao): o prazo conta daqui
  uint8_t             motivo;         // MOTIVO_*: de quem foi a ideia de parar
  bool                travada;        // sem sinal de vida (so a interface muda)
  // Relogios em MILISSEGUNDOS de 32 bits: uma palavra so, que o loop escreve e
  // a interface le sem trava (64 bits podem ser lidos pela metade). Compare
  // sempre pela diferenca com sinal (ver parado_ms). 'mutable': fundo_rodando()
  // recebe const e tambem e sinal de vida.
  volatile uint32_t         atividade_ms;   // o ultimo fundo_atividade() (o relogio do ocioso)
  mutable volatile uint32_t vida_ms;        // o ultimo sinal de vida (o relogio do travado)
  char                resumo[NOTIF_RESUMO];
};

static fundo_s          s_f[FUNDO_VAGAS];
static portMUX_TYPE     s_mux = portMUX_INITIALIZER_UNLOCKED;
static std::atomic<bool> s_perfil_sujo{false};

// A FILA: o que foi pedido e ainda nao coube. Ordem de chegada (o mais antigo
// primeiro); quem muda e a trava s_mux, porque qualquer tarefa pode pedir.
struct pedido_s {
  const fundo_def_t* def;        // nullptr = lugar livre
  int64_t            chegada_us;
};
static pedido_s          s_fila[FUNDO_FILA_N];
static std::atomic<bool> s_fila_tentar{false};   // algo mudou (pedido novo, vaga livre): tenta ja
static int64_t           s_fila_ult_us = 0;      // a ultima rodada da fila
static bool              s_atendendo = false;    // so a interface: evita atender de dentro de um ao_iniciar

// O supervisor da memoria (so a interface mexe).
static mem_nivel_t s_ultimo_nivel = MEM_NORMAL;
static int64_t     s_ultimo_fecho_us = 0;
// O aviso do supervisor na barra ("X fechado: pouca memoria"): uma fonte so.
static int         s_notif_sup = -1;

static uint32_t agora_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
// Ha quantos ms foi 'desde' (diferenca com sinal: aguenta a volta do contador, e
// um instante no futuro - a espera longa - vira negativo).
static int64_t parado_ms(uint32_t desde, uint32_t agora) { return (int32_t)(agora - desde); }

static void trampolim(void* arg)
{
  fundo_s* f = (fundo_s*)arg;
  f->def->corpo(f);
  // A ULTIMA vez que esta tarefa toca a vaga: daqui em diante a interface
  // pode limpa-la (o semaforo nao e apagado, so a vaga e zerada).
  parada_confirmar(&f->parada);
  sistema_acordar_interface();   // fundo_manter() limpa quem saiu sozinho
  // Retorna: a vaga do pool devolve o dono e volta a dormir. Nunca vTaskDelete.
}

// So na interface (a unica que muda 'def').
static fundo_s* achar(const fundo_def_t* d)
{
  for (int i = 0; i < FUNDO_VAGAS; ++i) {
    if (s_f[i].em_uso && s_f[i].def == d) { return &s_f[i]; }
  }
  return nullptr;
}

// A vaga livre da classe (so na interface). Trabalho: uma das FUNDO_MAX; midia:
// a dela.
static fundo_s* vaga_livre(bool midia)
{
  if (midia) { return s_f[VAGA_MIDIA].em_uso ? nullptr : &s_f[VAGA_MIDIA]; }
  for (int i = 0; i < FUNDO_MAX; ++i) {
    if (!s_f[i].em_uso) { return &s_f[i]; }
  }
  return nullptr;
}

// O aviso do supervisor na barra. So a interface chama (uma fonte, sem trava).
// Some sozinho depois de prazo_ms (o servico de avisos apaga).
static void recado_supervisor(notif_nivel_t nivel, const char* texto, uint32_t prazo_ms)
{
  if (s_notif_sup < 0) { s_notif_sup = notif_registrar(tr("Segundo plano")); }
  notif_publicar_prazo(s_notif_sup, 1, nivel, texto, prazo_ms);
}

// Volta a vaga a livre preservando os dois semaforos, e esvazia o 'acordar':
// um aviso que sobrou da parada nao pode fazer o proximo loop pular a
// primeira espera. (O 'saiu' e esvaziado pelo parada_preparar do proximo.)
static void zerar_vaga(fundo_s* f)
{
  SemaphoreHandle_t acordar = f->acordar;
  SemaphoreHandle_t saiu    = f->parada.saiu;
  taskENTER_CRITICAL(&s_mux);
  memset(f, 0, sizeof(*f));   // em_uso = false
  f->notif   = -1;            // 0 seria a vaga de outra fonte (a 1a registrada)
  f->acordar = acordar;
  f->parada.saiu = saiu;
  taskEXIT_CRITICAL(&s_mux);
  if (acordar) { xSemaphoreTake(acordar, 0); }
}

static void atender_pedidos(void);   // a fila, mais abaixo

// A pastilha de um fundo que NAO esta numa vaga (o "na fila"): registra, mexe
// e solta na hora - o proprio aviso segura a vaga do registro enquanto existir
// (ver notif_soltar). texto nullptr = apaga a pastilha.
static void pastilha_avulsa(const char* nome, const char* texto)
{
  const int id = notif_registrar(nome);
  if (texto) {
    notif_silenciar(id, true);
    notif_publicar(id, 1, NOTIF_ESTADO, texto);
  } else {
    notif_limpar(id);
  }
  notif_soltar(id);
}

// A limpeza comum a todo fim: parada pedida, loop que terminou sozinho, ou
// abandonada que por fim saiu. Sempre na interface.
static void finalizar(fundo_s* f)
{
  if (f->def->ao_parar) { f->def->ao_parar(); }
  // A pastilha sai e a vaga do registro de avisos volta: as partes de fundo
  // tem nomes que vem e vao (apps Berry), e o registro e de tamanho fixo.
  notif_limpar(f->notif);
  notif_soltar(f->notif);
  ESP_LOGI(TAG, "'%s' parou (rodou %lld s)", f->def->nome,
           (esp_timer_get_time() - f->desde_us) / 1000000);
  // O supervisor avisa quando a ideia de fechar foi dele (nao do usuario).
  char aviso[NOTIF_RESUMO];
  if (f->motivo == MOTIVO_MEMORIA) {
    snprintf(aviso, sizeof(aviso), tr("%s fechado: pouca memória"), f->def->nome);
    ESP_LOGW(TAG, "'%s' fechado por falta de memoria", f->def->nome);
    recado_supervisor(NOTIF_ATENCAO, aviso, RECADO_MEMORIA_MS);
  } else if (f->motivo == MOTIVO_OCIOSO) {
    snprintf(aviso, sizeof(aviso), tr("%s fechado: sem uso"), f->def->nome);
    ESP_LOGI(TAG, "'%s' fechado por ociosidade", f->def->nome);
    recado_supervisor(NOTIF_INFO, aviso, RECADO_INFO_MS);
  }
  zerar_vaga(f);
  s_perfil_sujo = true;
  s_fila_tentar = true;   // a vaga (e a memoria) que sobrou pode servir a quem espera
}

// A tarefa da vaga ja saiu (deu o semaforo)? Nao consome o semaforo.
static bool saiu(const fundo_s* f) { return !parada_rodando(&f->parada); }

// Pede a parada SEM ESPERAR e acorda o loop (o X da central, o ocioso e a
// memoria usam este caminho). Quando o loop sair, fundo_manter() chama
// ao_parar() e limpa. So na interface. Um pedido que ja esta de pe fica com o
// primeiro motivo.
static void pedir_parada(fundo_s* f, uint8_t motivo)
{
  if (f->pediu_us) { return; }
  f->motivo = motivo;
  f->parada.pedido = true;
  f->pediu_us = esp_timer_get_time();
  xSemaphoreGive(f->acordar);
  notif_publicar(f->notif, 1, NOTIF_ESTADO, tr("parando..."));
}

// Trabalho so convive com NORMAL; a midia aguenta ATENCAO; CRITICO nada.
static bool nivel_serve(mem_nivel_t nivel, bool midia)
{
  return nivel == MEM_NORMAL || (nivel == MEM_ATENCAO && midia);
}

// 'direto': quem pediu foi a interface (iniciar/ligar) - a recusa vai para o
// log. Na fila a mesma recusa se repete a cada tentativa, e ai so no debug.
#define LOG_RECUSA(direto, ...) \
  do { if (direto) { ESP_LOGW(TAG, __VA_ARGS__); } else { ESP_LOGD(TAG, __VA_ARGS__); } } while (0)

// A ADMISSAO e o inicio. So na interface. Nao enfileira e nao avisa o usuario:
// quem chama decide (iniciar, ligar, fila).
static fundo_resultado_t iniciar(const fundo_def_t* d, bool direto)
{
  if (!d || !d->corpo || !d->nome) { return FUNDO_RECUSOU; }
  if (achar(d)) { return FUNDO_JA_RODANDO; }   // ja rodando (ou ainda saindo)

  const bool midia = d->classe == FUNDO_MIDIA;
  fundo_s* f = vaga_livre(midia);
  if (!f) {
    if (midia) {
      // UMA MIDIA POR VEZ: a vaga e de OUTRA definicao (a mesma ja voltou em
      // JA_RODANDO). Pede a parada dela pelo caminho do X da central e devolve
      // SEM_VAGA: o pedido espera na fila e liga so depois que o laco antigo
      // saiu e o ao_parar dele rodou (fundo_manter limpa e depois atende a
      // fila). A abandonada (laco preso) ja tem o pedido de pe: o novo apenas
      // espera, nunca liga por cima.
      fundo_s* atual = &s_f[VAGA_MIDIA];
      if (!atual->pediu_us && !atual->parando && !atual->abandonada && !saiu(atual)) {
        ESP_LOGI(TAG, "'%s' pede a vaga da midia: parando '%s'", d->nome, atual->def->nome);
        pedir_parada(atual, MOTIVO_USUARIO);
      }
    }
    LOG_RECUSA(direto, "sem vaga para '%s' (%s)", d->nome, midia ? "midia" : "trabalho");
    return FUNDO_SEM_VAGA;
  }

  // Cabe? Medido agora, nao pela foto do monitor.
  const uint32_t pilha = d->pilha ? d->pilha : 4096;
  const mem_nivel_t nivel = tab5_memoria_nivel();
  if (!nivel_serve(nivel, midia)) {
    LOG_RECUSA(direto, "'%s' nao liga: memoria em nivel %s", d->nome, tab5_memoria_nome(nivel));
    return FUNDO_SEM_MEMORIA;
  }
  // mede na hora (a foto do monitor pode ter ate 10 s)
  const mem_medida_t m = tab5_memoria_medir();
  if (m.ram < pilha + ADMISSAO_SOBRA_RAM || m.bloco < pilha + ADMISSAO_FOLGA_BLOCO) {
    LOG_RECUSA(direto, "'%s' nao cabe: RAM %luK (precisa %luK), maior bloco %luK (precisa %luK)", d->nome,
               (unsigned long)(m.ram / 1024), (unsigned long)((pilha + ADMISSAO_SOBRA_RAM) / 1024),
               (unsigned long)(m.bloco / 1024), (unsigned long)((pilha + ADMISSAO_FOLGA_BLOCO) / 1024));
    return FUNDO_SEM_MEMORIA;
  }

  if (d->ao_iniciar && !d->ao_iniciar()) {
    ESP_LOGW(TAG, "'%s' recusou iniciar", d->nome);
    return FUNDO_RECUSOU;
  }

  // O ao_iniciar pode ter pedido memoria (buffers): mede de novo, partindo de
  // NORMAL, e desfaz se o que sobrou ja e aperto.
  const mem_medida_t depois = tab5_memoria_medir();
  const mem_nivel_t nivel_depois = tab5_memoria_avaliar(MEM_NORMAL, depois.ram, depois.bloco,
                                                        depois.psram, depois.bloco_psram);
  if (!nivel_serve(nivel_depois, midia)) {
    ESP_LOGW(TAG, "'%s' desfeito: depois do ao_iniciar a memoria ficou em %s (RAM %luK, bloco %luK, PSRAM %luK)",
             d->nome, tab5_memoria_nome(nivel_depois), (unsigned long)(depois.ram / 1024),
             (unsigned long)(depois.bloco / 1024), (unsigned long)(depois.psram / 1024));
    if (d->ao_parar) { d->ao_parar(); }
    return FUNDO_SEM_MEMORIA;
  }

  if (!f->acordar) { f->acordar = xSemaphoreCreateBinary(); }   // uma vez por vaga, para sempre
  zerar_vaga(f);
  f->def      = d;
  f->desde_us = esp_timer_get_time();
  f->cedeu_us = f->desde_us;
  f->atividade_ms = agora_ms();
  f->vida_ms      = f->atividade_ms;
  snprintf(f->resumo, sizeof(f->resumo), tr("rodando"));

  // VISIVEL DESDE O PRIMEIRO INSTANTE - a pastilha cinza e a promessa de
  // "nada roda escondido". O registro e idempotente pelo nome.
  f->notif = notif_registrar(d->nome);
  notif_silenciar(f->notif, d->com_som ? !d->com_som() : false);
  f->visivel = d->aviso_ms == 0;
  if (f->visivel) { notif_publicar(f->notif, 1, NOTIF_ESTADO, f->resumo); }
  else            { notif_limpar(f->notif); }   // tira o "na fila", se o pedido esperou

  const bool pronta = f->acordar && parada_preparar(&f->parada);
  taskENTER_CRITICAL(&s_mux);
  f->em_uso = true;   // por ultimo e sob a trava: quem lista ve a vaga ja completa
  taskEXIT_CRITICAL(&s_mux);
  if (!pronta
   || !pool_criar(nullptr, trampolim, f, d->nome, pilha,
                  d->prioridade ? d->prioridade : FUNDO_PRIORIDADE, DONO_FUNDO, d->nome)) {   // dono: ver hal/tab5_donos.hpp
    ESP_LOGE(TAG, "sem memoria para a tarefa de '%s'", d->nome);
    parada_desistir(&f->parada);
    finalizar(f);
    return FUNDO_SEM_MEMORIA;
  }
  s_perfil_sujo = true;
  sistema_acordar_interface();
  ESP_LOGI(TAG, "'%s' rodando em fundo", d->nome);
  return FUNDO_LIGOU;
}

// O recado de "nao coube" da interface direta (na fila, quem avisa e a pastilha).
static void recado_sem_memoria(const fundo_def_t* d)
{
  if (!sistema_na_interface()) { return; }   // sistema_recado e da interface
  char texto[64];
  snprintf(texto, sizeof(texto), tr("Pouca memória para %s"), d->nome);
  sistema_recado(texto);
}

// Poe o pedido na fila (qualquer tarefa). true = esta na fila (ja estava, ou
// entrou); false = fila cheia.
static bool enfileirar(const fundo_def_t* d)
{
  bool ok = false;
  taskENTER_CRITICAL(&s_mux);
  for (int i = 0; i < FUNDO_FILA_N; ++i) { if (s_fila[i].def == d) { ok = true; } }   // o mesmo pedido
  for (int i = 0; i < FUNDO_FILA_N && !ok; ++i) {
    if (!s_fila[i].def) {
      s_fila[i].chegada_us = esp_timer_get_time();
      s_fila[i].def = d;   // por ultimo
      ok = true;
    }
  }
  taskEXIT_CRITICAL(&s_mux);
  if (ok) { s_fila_tentar = true; sistema_acordar_interface(); }
  return ok;
}

bool sistema_fundo_iniciar(const fundo_def_t* d)
{
  const fundo_resultado_t r = iniciar(d, true);
  if (r == FUNDO_SEM_MEMORIA) { recado_sem_memoria(d); }
  return r == FUNDO_LIGOU;
}

fundo_resultado_t sistema_fundo_ligar(const fundo_def_t* d)
{
  fundo_resultado_t r = iniciar(d, true);
  if (r == FUNDO_SEM_VAGA || r == FUNDO_SEM_MEMORIA) {
    if (enfileirar(d)) { return FUNDO_NA_FILA; }   // a pastilha "na fila" sai na proxima volta
    if (r == FUNDO_SEM_MEMORIA) { recado_sem_memoria(d); }
  }
  return r;
}

bool sistema_fundo_parar(const fundo_def_t* d)
{
  fundo_s* f = achar(d);
  if (!f || f->parando || f->abandonada) { return false; }   // abandonada: ja desistimos dela

  f->parando = true;
  // O pedido ANTES de acordar: o loop acordado tem que ja ver "pare", senao
  // volta a dormir a espera inteira dele (fundo_esperar pode ser de minutos).
  f->parada.pedido = true;
  xSemaphoreGive(f->acordar);
  if (parada_pedir(&f->parada, FUNDO_PARAR_MS)) {   // espera no semaforo, sem perguntar
    finalizar(f);
    return true;
  }
  // Nao matamos a tarefa (ver o porque em hal/tarefa_app.h): o pedido fica
  // de pe, ela sai quando puder, e fundo_manter() limpa nessa hora. A
  // pastilha diz a verdade enquanto isso.
  ESP_LOGE(TAG, "'%s' nao saiu em %d ms - fica parando em fundo", d->nome, FUNDO_PARAR_MS);
  notif_publicar(f->notif, 1, NOTIF_ESTADO, tr("parando..."));
  f->abandonada = true;
  f->parando = false;
  return false;
}

// ---- a fila -----------------------------------------------------------------

bool sistema_fundo_pedir(const fundo_def_t* d)
{
  if (!d || !d->corpo || !d->nome) { return false; }
  if (!enfileirar(d)) { ESP_LOGW(TAG, "fila cheia: sem lugar para o pedido de '%s'", d->nome); return false; }
  // Da interface, liga na hora se couber. So a fila: o resto de fundo_manter()
  // (supervisor, avisos) nao deve rodar de dentro de um callback de app.
  if (sistema_na_interface()) { atender_pedidos(); }
  return true;
}

// Tira o pedido da fila e apaga a pastilha "na fila" dele (so a interface).
static void sair_da_fila(int i, const fundo_def_t* d, bool apagar_pastilha)
{
  taskENTER_CRITICAL(&s_mux);
  if (s_fila[i].def == d) { s_fila[i].def = nullptr; }
  taskEXIT_CRITICAL(&s_mux);
  if (apagar_pastilha) { pastilha_avulsa(d->nome, nullptr); }
}

// Na interface: tenta ligar o que esta na fila, do mais antigo ao mais novo.
// O que ainda esta saindo fica pedido - o trampolim acorda a interface quando
// ele sair. Sem vaga ou sem memoria o pedido espera ate FILA_PRAZO_S.
static void atender_pedidos(void)
{
  if (s_atendendo) { return; }   // um ao_iniciar pediu outro fundo: fica para a proxima rodada
  const int64_t agora = esp_timer_get_time();
  const bool forcar = s_fila_tentar.exchange(false);
  if (!forcar && agora - s_fila_ult_us < (int64_t)FILA_TENTATIVA_MS * 1000) { return; }

  // A ordem de chegada (sao so FUNDO_FILA_N lugares: insercao simples).
  int ordem[FUNDO_FILA_N];
  int n = 0;
  taskENTER_CRITICAL(&s_mux);
  for (int i = 0; i < FUNDO_FILA_N; ++i) {
    if (!s_fila[i].def) { continue; }
    int k = n++;
    while (k > 0 && s_fila[ordem[k - 1]].chegada_us > s_fila[i].chegada_us) { ordem[k] = ordem[k - 1]; --k; }
    ordem[k] = i;
  }
  taskEXIT_CRITICAL(&s_mux);
  if (n == 0) { return; }
  s_fila_ult_us = agora;

  s_atendendo = true;
  for (int j = 0; j < n; ++j) {
    const int i = ordem[j];
    pedido_s p;
    taskENTER_CRITICAL(&s_mux);
    p = s_fila[i];
    taskEXIT_CRITICAL(&s_mux);
    if (!p.def) { continue; }          // cancelado enquanto isso (o X da central)
    if (achar(p.def)) {
      // O anterior ainda esta saindo: liga quando sair. Mas se ele segue
      // ATIVO alguns segundos depois do pedido, o laco ja viu o trabalho novo
      // (e o caso do Terminal, que confere a propria fila antes de sair): o
      // pedido esta atendido e nao pode ocupar a fila para sempre.
      if (sistema_fundo_ativo(p.def) && agora - p.chegada_us > (int64_t)FILA_ATENDIDO_S * 1000000) {
        sair_da_fila(i, p.def, false);
      }
      continue;
    }

    switch (iniciar(p.def, false)) {
      case FUNDO_LIGOU:
      case FUNDO_JA_RODANDO:
        sair_da_fila(i, p.def, false);   // a pastilha passa para o fluxo normal do fundo
        break;
      case FUNDO_RECUSOU:
        ESP_LOGW(TAG, "o pedido de '%s' nao ligou", p.def->nome);
        sair_da_fila(i, p.def, true);
        break;
      default:   // SEM_VAGA, SEM_MEMORIA: espera, ate o prazo
        if (agora - p.chegada_us > (int64_t)FILA_PRAZO_S * 1000000) {
          char aviso[NOTIF_RESUMO];
          snprintf(aviso, sizeof(aviso), tr("%s: não coube (pouca memória)"), p.def->nome);
          ESP_LOGW(TAG, "o pedido de '%s' desistiu: nao coube em %d s", p.def->nome, FILA_PRAZO_S);
          sair_da_fila(i, p.def, true);
          recado_supervisor(NOTIF_INFO, aviso, RECADO_MEMORIA_MS);   // e por memoria: fica mais
        } else {
          // A pastilha do proprio fundo diz que espera (silenciosa; idempotente).
          pastilha_avulsa(p.def->nome, tr("na fila"));
        }
        break;
    }
  }
  s_atendendo = false;
}

bool sistema_fundo_ativo(const fundo_def_t* d)
{
  bool ativo = false;
  taskENTER_CRITICAL(&s_mux);
  for (int i = 0; i < FUNDO_VAGAS; ++i) {
    const fundo_s* f = &s_f[i];
    if (f->em_uso && f->def == d && !f->abandonada && !parada_pedida(&f->parada) && !saiu(f)) { ativo = true; }
  }
  taskEXIT_CRITICAL(&s_mux);
  return ativo;
}

int sistema_fundo_listar(fundo_info_t* out, int max)
{
  int n = 0;
  const int64_t agora = esp_timer_get_time();
  const uint32_t agora_m = agora_ms();
  const char* txt_fila = tr("na fila");
  taskENTER_CRITICAL(&s_mux);
  for (int i = 0; i < FUNDO_VAGAS && n < max; ++i) {
    const fundo_s* f = &s_f[i];
    if (!f->em_uso || !f->visivel) { continue; }
    out[n].nome = f->def->nome;
    out[n].ha_s = (uint32_t)((agora - f->desde_us) / 1000000);
    memcpy(out[n].resumo, f->resumo, sizeof(out[n].resumo));
    out[n].estado = (f->pediu_us || f->parando || f->abandonada) ? FUNDO_E_PARANDO
                  : f->travada                                   ? FUNDO_E_TRAVADO
                                                                 : FUNDO_E_RODANDO;
    out[n].classe = f->def->classe;
    const int64_t parado = parado_ms(f->atividade_ms, agora_m);
    out[n].sem_atividade_s = parado > 0 ? (uint32_t)(parado / 1000) : 0;
    ++n;
  }
  // Os pedidos na fila, do mais antigo ao mais novo. Quem ja esta numa vaga
  // (esperando sair para ligar de novo) nao aparece duas vezes.
  int ordem[FUNDO_FILA_N];
  int nf = 0;
  for (int i = 0; i < FUNDO_FILA_N; ++i) {
    if (!s_fila[i].def || achar(s_fila[i].def)) { continue; }
    int k = nf++;
    while (k > 0 && s_fila[ordem[k - 1]].chegada_us > s_fila[i].chegada_us) { ordem[k] = ordem[k - 1]; --k; }
    ordem[k] = i;
  }
  for (int j = 0; j < nf && n < max; ++j) {
    const pedido_s& p = s_fila[ordem[j]];
    out[n].nome = p.def->nome;
    out[n].ha_s = (uint32_t)((agora - p.chegada_us) / 1000000);
    snprintf(out[n].resumo, sizeof(out[n].resumo), "%s", txt_fila);
    out[n].estado = FUNDO_E_NA_FILA;
    out[n].classe = p.def->classe;
    out[n].sem_atividade_s = 0;
    ++n;
  }
  taskEXIT_CRITICAL(&s_mux);
  return n;
}

// De QUALQUER tarefa (o console): so marca, e a interface para de verdade em
// fundo_manter() - assim ao_parar() roda sempre na interface, como promete o
// contrato. Quem ainda espera na fila e simplesmente tirado dela.
bool sistema_fundo_parar_nome(const char* nome)
{
  // Sob a trava: roda no console, e a interface pode estar zerando a vaga.
  bool achou = false, na_vaga = false;
  const fundo_def_t* tirado = nullptr;
  taskENTER_CRITICAL(&s_mux);
  for (int i = 0; i < FUNDO_VAGAS; ++i) {
    fundo_s* f = &s_f[i];
    if (f->em_uso && !f->abandonada && strcmp(f->def->nome, nome) == 0) {
      f->parar_pedido = true;
      achou = na_vaga = true;
    }
  }
  for (int i = 0; i < FUNDO_FILA_N; ++i) {
    if (s_fila[i].def && strcmp(s_fila[i].def->nome, nome) == 0) {
      tirado = s_fila[i].def;
      s_fila[i].def = nullptr;
      achou = true;
    }
  }
  taskEXIT_CRITICAL(&s_mux);
  // Sem vaga com o mesmo nome, a pastilha "na fila" era a unica: apaga (pelo
  // nome do fundo, que e literal - o 'nome' recebido pode nao ser).
  if (tirado && !na_vaga) { pastilha_avulsa(tirado->nome, nullptr); }
  if (achou) { sistema_acordar_interface(); }
  return achou;
}

void sistema_fundo_acordar(const fundo_def_t* d)
{
  if (!d) { return; }
  // Acha o semaforo sob a trava (a interface pode estar zerando a vaga) e da o
  // sinal FORA dela: chamada do FreeRTOS nao vai dentro de secao critica. O
  // 'acordar' nunca e apagado (fundo_s); se a vaga trocou de dono nesse meio
  // tempo, o pior e o loop novo acordar uma vez a toa.
  SemaphoreHandle_t acordar = nullptr;
  taskENTER_CRITICAL(&s_mux);
  for (int i = 0; i < FUNDO_VAGAS; ++i) {
    if (s_f[i].em_uso && s_f[i].def == d) { acordar = s_f[i].acordar; break; }
  }
  taskEXIT_CRITICAL(&s_mux);
  if (acordar) { xSemaphoreGive(acordar); }
}

bool fundo_silencioso(void) { return false; }

// ---- o loop ---------------------------------------------------------------

bool fundo_esperar(fundo_t* f, uint32_t ms)
{
  if (parada_pedida(&f->parada)) { return false; }
  // Dormir nao e travar: o proximo sinal de vida so e devido depois de 'ms'.
  f->vida_ms = agora_ms() + ms;
  xSemaphoreTake(f->acordar, pdMS_TO_TICKS(ms));
  f->cedeu_us = esp_timer_get_time();
  f->vida_ms = agora_ms();
  return !parada_pedida(&f->parada);
}

bool fundo_ceder(fundo_t* f)
{
  const int64_t agora = esp_timer_get_time();
  if (agora - f->cedeu_us >= FUNDO_CEDER_US) {
    vTaskDelay(1);   // o IDLE deste core roda: watchdog e energia em dia
    f->cedeu_us = esp_timer_get_time();
  }
  f->vida_ms = agora_ms();
  return !parada_pedida(&f->parada);
}

bool fundo_rodando(const fundo_t* f)
{
  f->vida_ms = agora_ms();
  return !parada_pedida(&f->parada);
}

void fundo_estado(fundo_t* f, int quantidade, const char* resumo)
{
  f->vida_ms = agora_ms();   // sinal de vida, mas NAO atividade (a Musica publica pausada)
  char r[NOTIF_RESUMO];
  snprintf(r, sizeof(r), "%s", resumo ? resumo : "");
  taskENTER_CRITICAL(&s_mux);
  memcpy(f->resumo, r, sizeof(r));
  taskEXIT_CRITICAL(&s_mux);
  // Quantidade minima 1: a pastilha nunca some enquanto o fundo roda.
  if (f->visivel) { notif_publicar(f->notif, quantidade > 0 ? quantidade : 1, NOTIF_ESTADO, r); }
}

void fundo_atividade(fundo_t* f)
{
  const uint32_t agora = agora_ms();
  f->atividade_ms = agora;
  f->vida_ms      = agora;
}

// ---- o kernel ---------------------------------------------------------------

// app.h. A mesma marca que um fundo subindo ou parando deixa: quem a atende e
// fundo_manter(), na interface.
void sistema_perfil_mudou(void) { s_perfil_sujo = true; sistema_acordar_interface(); }

// Sob a trava: sistema_impor_preferencias() pode ser chamada fora da
// interface. So SOMA - e o teto de clock (cpu_max) fica com a tela: um fundo
// com o perfil padrao (360) apagaria o teto mais baixo que um app pediu.
void fundo_somar_perfil(tab5_perfil_t& p)
{
  taskENTER_CRITICAL(&s_mux);
  for (int i = 0; i < FUNDO_VAGAS; ++i) {
    const fundo_s* f = &s_f[i];
    if (!f->em_uso) { continue; }
    const tab5_perfil_t& q = f->def->perfil;
    p.imu          = p.imu          || q.imu;
    p.microfone    = p.microfone    || q.microfone;
    p.alto_falante = p.alto_falante || q.alto_falante;
    p.grove_5v     = p.grove_5v     || q.grove_5v;
    p.usb_a_5v     = p.usb_a_5v     || q.usb_a_5v;
    p.camera       = p.camera       || q.camera;
    p.radio        = p.radio        || q.radio;
    if (q.cpu_min_mhz > p.cpu_min_mhz) { p.cpu_min_mhz = q.cpu_min_mhz; }
  }
  taskEXIT_CRITICAL(&s_mux);
}

// ---- o supervisor (so na interface, dentro de fundo_manter) ------------------

// Sem atividade por mais que ocioso_s: fecha (sem esperar) e avisa no fim.
static void conferir_ocioso(fundo_s* f, uint32_t agora_m)
{
  const uint32_t limite = f->def->ocioso_s ? f->def->ocioso_s : OCIOSO_PADRAO_S;
  if (limite == FUNDO_NUNCA) { return; }
  if (parado_ms(f->atividade_ms, agora_m) > (int64_t)limite * 1000) {
    ESP_LOGI(TAG, "'%s' ocioso ha mais de %lu s: fechando", f->def->nome, (unsigned long)limite);
    pedir_parada(f, MOTIVO_OCIOSO);
  }
}

// Sem sinal de vida por mais que travado_s: SO AVISA (nao mata, nao libera a
// vaga). A pastilha volta ao normal se a vida voltar.
static void conferir_travado(fundo_s* f, uint32_t agora_m)
{
  const uint32_t limite = f->def->travado_s ? f->def->travado_s : TRAVADO_PADRAO_S;
  const bool sem_vida = limite != FUNDO_NUNCA && parado_ms(f->vida_ms, agora_m) > (int64_t)limite * 1000;
  if (sem_vida && !f->travada) {
    f->travada = true;
    f->visivel = true;   // um travado nao pode ficar escondido
    ESP_LOGE(TAG, "'%s' nao responde ha mais de %lu s", f->def->nome, (unsigned long)limite);
    notif_publicar(f->notif, 1, NOTIF_ATENCAO, tr("não responde"));
  } else if (!sem_vida && f->travada) {
    f->travada = false;
    ESP_LOGI(TAG, "'%s' voltou a responder", f->def->nome);
    char r[NOTIF_RESUMO];
    taskENTER_CRITICAL(&s_mux);
    memcpy(r, f->resumo, sizeof(r));
    taskEXIT_CRITICAL(&s_mux);
    notif_publicar(f->notif, 1, NOTIF_ESTADO, r);
  }
}

// Pode ser escolhida para fechar: viva, sem parada ja pedida.
static bool elegivel(const fundo_s* f)
{
  return f->em_uso && !f->parando && !f->abandonada && !f->pediu_us && !f->parar_pedido && !saiu(f);
}

// Ha um fechamento por memoria em andamento? (Uma abandonada nao conta: nao
// pode travar o supervisor para sempre.)
static bool fechando_por_memoria(void)
{
  for (int i = 0; i < FUNDO_VAGAS; ++i) {
    const fundo_s* f = &s_f[i];
    if (f->em_uso && f->motivo == MOTIVO_MEMORIA && f->pediu_us && !f->abandonada) { return true; }
  }
  return false;
}

// Quem fechar em CRITICO: 1) trabalho ocioso (o mais ocioso); 2) o trabalho
// mais novo; 3) a midia, so se o que falta e PSRAM. nullptr = ninguem.
static fundo_s* escolher_vitima(void)
{
  const uint32_t agora_m = agora_ms();
  fundo_s* ocioso = nullptr;
  fundo_s* novo = nullptr;
  int64_t mais_parado = (int64_t)CRITICO_OCIOSO_S * 1000;
  for (int i = 0; i < FUNDO_MAX; ++i) {
    fundo_s* f = &s_f[i];
    if (!elegivel(f)) { continue; }
    const int64_t parado = parado_ms(f->atividade_ms, agora_m);
    if (parado > mais_parado) { mais_parado = parado; ocioso = f; }
    if (!novo || f->desde_us > novo->desde_us) { novo = f; }
  }
  if (ocioso) { return ocioso; }
  if (novo)   { return novo; }
  fundo_s* midia = &s_f[VAGA_MIDIA];
  if (elegivel(midia)) {
    // mede na hora (a foto do monitor pode ter ate 10 s)
    const mem_medida_t m = tab5_memoria_medir();
    if (m.psram < MEM_CRITICO_PSRAM_ENTRA || m.bloco_psram < MEM_CRITICO_BLOCO_PSRAM_ENTRA) { return midia; }
  }
  return nullptr;
}

// Reage ao nivel de memoria que o monitor publica. ATENCAO/CRITICO (na subida):
// avisa o app da tela e os servicos com cache. CRITICO: fecha um por vez, SEM
// ESPERA (o caminho do X) - esperar aqui congelaria a interface.
static void supervisor_memoria(int64_t agora)
{
  const mem_nivel_t nivel = tab5_memoria_nivel();
  if (nivel > s_ultimo_nivel) {
    ESP_LOGW(TAG, "memoria subiu para %s: soltando caches", tab5_memoria_nome(nivel));
    sistema_avisar(AVISO_MEMORIA);
    tab5_memoria_apertar_todos();
  } else if (nivel < s_ultimo_nivel) {
    s_fila_tentar = true;   // a memoria aliviou: quem espera na fila tenta ja
  }
  s_ultimo_nivel = nivel;

  if (nivel != MEM_CRITICO) { return; }
  if (agora - s_ultimo_fecho_us < (int64_t)CRITICO_INTERVALO_MS * 1000) { return; }
  if (fechando_por_memoria()) { return; }   // espera o anterior liberar, e mede de novo
  fundo_s* v = escolher_vitima();
  if (!v) { return; }
  s_ultimo_fecho_us = agora;
  ESP_LOGW(TAG, "memoria CRITICA: fechando '%s'", v->def->nome);
  pedir_parada(v, MOTIVO_MEMORIA);
}

void fundo_manter(void)
{
  const int64_t agora = esp_timer_get_time();
  const uint32_t agora_m = agora_ms();
  for (int i = 0; i < FUNDO_VAGAS; ++i) {
    fundo_s* f = &s_f[i];
    if (!f->em_uso || f->parando) { continue; }
    if (!f->visivel && !saiu(f)
     && agora - f->desde_us >= (int64_t)f->def->aviso_ms * 1000) {
      // Passou do aviso_ms e ainda roda: agora aparece, com o ultimo resumo.
      char r[NOTIF_RESUMO];
      taskENTER_CRITICAL(&s_mux);
      memcpy(r, f->resumo, sizeof(r));
      taskEXIT_CRITICAL(&s_mux);
      f->visivel = true;
      notif_publicar(f->notif, 1, NOTIF_ESTADO, r);
    }
    if (saiu(f)) {
      // O loop terminou sozinho, ou a abandonada por fim saiu: recolhe o
      // semaforo (ele foi dado) e limpa.
      parada_pedir(&f->parada, 0);
      finalizar(f);
    } else if (f->parar_pedido && !f->abandonada) {
      // SEM ESPERAR: quem pediu foi o usuario (o X da central) ou o console.
      // Esperar aqui seria a interface congelada ate o loop sair - e o loop
      // pode estar justamente esperando a interface (o tocador, ligando o
      // alto-falante). Pede, acorda o loop e segue: quando ele sair, o
      // ramo de cima (saiu) chama ao_parar() e limpa, como promete o contrato.
      f->parar_pedido = false;
      pedir_parada(f, MOTIVO_USUARIO);
    } else if (f->pediu_us && !f->abandonada && agora - f->pediu_us > (int64_t)FUNDO_PARAR_MS * 1000) {
      ESP_LOGE(TAG, "'%s' nao saiu em %d ms - fica parando em fundo", f->def->nome, FUNDO_PARAR_MS);
      f->abandonada = true;
    } else if (!f->pediu_us && !f->abandonada) {
      // Rodando normalmente: ocioso fecha, sem sinal de vida avisa.
      conferir_ocioso(f, agora_m);
      conferir_travado(f, agora_m);
    }
  }
  supervisor_memoria(agora);
  atender_pedidos();   // depois da limpeza: a vaga de quem acabou de sair ja serve
  // O conjunto mudou: o perfil efetivo (tela + fundos) e reaplicado aqui, na
  // interface, e so aqui. EM REPOUSO ESPERA: aplicar perfil mexe em brilho e
  // teto de clock, que o repouso esta segurando - vale ao acordar.
  if (!tab5_power_em_repouso() && s_perfil_sujo.exchange(false)) { sistema_reaplicar_perfil(); }
}
