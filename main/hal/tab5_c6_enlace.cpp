// O GERENTE DO ENLACE P4<->C6 (ver tab5_c6_enlace.hpp).
#include "tab5_c6_enlace.hpp"
#include "tab5_sdmmc.hpp"     // o gerente do controlador (dividido com o cartao)
#include "tab5_tempo.hpp"     // tab5_agora_ms
#include "tab5_donos.hpp"     // tab5_dono_registrar
#include "tab5_caixa_preta.hpp"   // diagnostico do ADR-004

#include "esp_hosted.h"
#include "eh_host_mcu_transport.h"   // ps_enter, stop_rx, in_auto_init, auto_init_busy
#include "eh_host_wifi.h"            // keep/drop do estado do app (mudanca 7 do esp_hosted)
#include "eh_host_port_power.h"      // eh_host_port_wakeup_reason_t

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "tab5_c6.h"           // C6_RAST_* (rastreio do bring-up)
#include "esp_log.h"
#include "driver/gpio.h"
#include "sdkconfig.h"        // CONFIG_ESP_HOSTED_HOST_RESET_GPIO

#include <atomic>
#include <stdio.h>
#include <string.h>

static const char* TAG = "c6enlace";

// VAGAS DE RESPOSTA: quem pede espera numa vaga do gerente, nunca na pilha de
// quem pede. Se ele desistir (PRAZO), o gerente nao escreve em memoria que ja
// nao existe: so devolve a vaga. 4 vagas: Wi-Fi, c6sono, console e mais um.
#define N_VAGAS 4
struct vaga_t {
  SemaphoreHandle_t pronto;          // binario, criado no iniciar
  tab5_c6_enlace_resposta_t r;
  bool livre, respondida, abandonada;
};
static vaga_t            s_vagas[N_VAGAS];
static SemaphoreHandle_t s_vagas_livres = nullptr;   // contador (N_VAGAS)
static portMUX_TYPE      s_mux = portMUX_INITIALIZER_UNLOCKED;

// RASTREIO (mudanca 10 do esp_hosted): le os 8 bytes que o C6 grava em W8-W9 e monta o texto.
// So com o cartao do C6 iniciado; roda na tarefa do gerente ou com o enlace em uso.
static bool rastreio_texto(char* out, size_t tam)
{
  static const char* const PASSOS[] = { "NENHUM", "ESCRAVO_MONTADO", "PS_OFF", "OPEN_DATA_PATH", "OPEN_ADIADO",
                                        "RESET_TASK_ACORDOU", "FEATURES_OK", "INIT_MONTADO", "ESPERA_TRAVA",
                                        "TRANSMITINDO", "INIT_ENVIADO" };
  static const char* const EVENTOS[] = { "PS_OFF", "OPEN", "CLOSE", "PS_ON", "ESP_RESET", "GIVE_FALHOU", "OPEN_SEM_SEM" };
  uint8_t b[C6_RAST_N];
  if (eh_host_mcu_transport_ler_rastreio(b, sizeof(b)) != 0) {
    snprintf(out, tam, "sem leitura (o SDIO do C6 nao iniciou)");
    return false;
  }
  if (b[C6_RAST_ASSIN_POS] != C6_RAST_ASSIN) {
    snprintf(out, tam, "sem assinatura (C6 sem rastreio): %02x %02x %02x %02x %02x %02x %02x %02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
    return false;
  }
  char ev[64] = "";
  for (int i = 0; i < 7; ++i) {
    if (b[C6_RAST_EVENTOS] & (1 << i)) { strlcat(ev, ev[0] ? " " : "", sizeof(ev)); strlcat(ev, EVENTOS[i], sizeof(ev)); }
  }
  const uint8_t ir = b[C6_RAST_INIT_RET], d = b[C6_RAST_DONO], p = b[C6_RAST_PASSO];
  snprintf(out, tam, "passo=%u (%s), ciclo=%u, init_ret=%s, dono_trava=%s, orfas=%u, eventos=0x%02x [%s], inits_ok=%u",
           p, p <= C6_RAST_P_INIT_ENVIADO ? PASSOS[p] : "?", b[C6_RAST_CICLO],
           ir == 0xFF ? "nao enviado" : (ir == 0 ? "ok" : "falhou"),
           d == 0 ? "livre" : d == 1 ? "send_task" : d == 2 ? "orfa" : "nao medido",
           b[C6_RAST_ORFAS], b[C6_RAST_EVENTOS], ev, b[C6_RAST_INITS_OK]);
  return true;
}

// opcao: ACORDAR = o C6 chamou pelo G14; DORMIR = respeitar o minimo de 5 s de enlace de pe.
struct msg_t { uint8_t pedido; int8_t vaga; uint8_t opcao; char quem[configMAX_TASK_NAME_LEN]; };
static QueueHandle_t     s_fila = nullptr;           // xQueueCreate(N_VAGAS + 1, sizeof(msg_t))
static TaskHandle_t      s_tarefa = nullptr;
static std::atomic<int>  s_estado{TAB5_C6_ENLACE_DESLIGADO};
static std::atomic<bool> s_subida_sem_reset{false};
static std::atomic<bool> s_vivo{false};   // ver tab5_c6_enlace_vivo; so a tarefa do gerente escreve

// Ouvintes dos avisos. Array estatico de atomicos: zero-inicializado (nullptr).
#define N_OUVINTES 4
static std::atomic<tab5_c6_enlace_ouvinte_fn> s_ouvintes[N_OUVINTES];

// Usos em andamento (RPC, BLE, tx). Sob s_mux, junto com a conferencia
// do estado: quem desce confere e marca DESCENDO na mesma secao critica.
static int s_usos = 0;
// ACORDAR sem esperar: 1 = ha um na fila ou em execucao (no maximo um). Atomico de 32 bits: a ISR do
// G14 tambem o muda (CAS inline, sem spinlock).
static std::atomic<uint32_t> s_acordar_na_fila{0};
// Quando o enlace ficou DE_PE (tab5_agora_ms); gravado pela tarefa do gerente.
static std::atomic<uint32_t> s_de_pe_ms{0};

// O gerente do SDMMC zerou o controlador por um prazo do slot 1 (o esp_hosted
// recebeu o erro e decide; nada se repete). Aqui so se conta, para o resumo.
static std::atomic<uint32_t> s_slot1_recuperado{0};
static void ao_recuperar_slot1(int, bool)
{
  s_slot1_recuperado.fetch_add(1, std::memory_order_relaxed);
}
// Vezes que sys_evt/tiT pediram o enlace fora de DE_PE (sob s_mux, para o resumo).
static uint32_t s_sem_espera = 0;
#define PRAZO_FEATURES_MS 3000

// Quem esta dentro do gerente, ou do eh_auto_init, faz o enlace: nao o usa.
static bool sou_eu(void)    { return s_tarefa && xTaskGetCurrentTaskHandle() == s_tarefa; }
static bool de_dentro(void) { return sou_eu() || eh_host_mcu_transport_in_auto_init(); }

// Tarefas que NUNCA podem esperar o enlace (ADR): a de eventos do sistema (sys_evt: todo evento do IDF
// e do esp_hosted passa por ela) e a do lwIP (tiT). So consultada fora do caminho rapido (sem DE_PE).
static bool tarefa_nao_espera(void)
{
  const char* n = pcTaskGetName(nullptr);
  return strcmp(n, "sys_evt") == 0 || strcmp(n, "tiT") == 0;
}

// Contadores e o ultimo pedido, para o resumo (sob s_mux).
static uint32_t                  s_pedidos = 0;
static uint32_t                  s_prazos = 0;
static bool                      s_tem_ultimo = false;
static uint8_t                   s_ult_pedido = 0;
static char                      s_ult_quem[configMAX_TASK_NAME_LEN] = "";
static tab5_c6_enlace_resposta_t s_ult_resposta = TAB5_C6_ENLACE_OK;
static uint32_t                  s_ult_ms = 0;

// ---------------------------------------------------------------------------
// Textos
// ---------------------------------------------------------------------------
static const char* nome_pedido(int p)
{
  switch (p) {
    case TAB5_C6_ENLACE_LIGAR:    return "LIGAR";
    case TAB5_C6_ENLACE_DORMIR:   return "DORMIR";
    case TAB5_C6_ENLACE_ACORDAR:  return "ACORDAR";
  }
  return "?";
}

const char* tab5_c6_enlace_estado_texto(tab5_c6_enlace_estado_t e)
{
  switch (e) {
    case TAB5_C6_ENLACE_DESLIGADO: return "DESLIGADO";
    case TAB5_C6_ENLACE_SUBINDO:   return "SUBINDO";
    case TAB5_C6_ENLACE_DE_PE:     return "DE_PE";
    case TAB5_C6_ENLACE_DESCENDO:  return "DESCENDO";
    case TAB5_C6_ENLACE_DORMINDO:  return "DORMINDO";
    case TAB5_C6_ENLACE_FALHOU:    return "FALHOU";
  }
  return "?";
}

const char* tab5_c6_enlace_resposta_texto(tab5_c6_enlace_resposta_t r)
{
  switch (r) {
    case TAB5_C6_ENLACE_OK:               return "OK";
    case TAB5_C6_ENLACE_RECUSADO:         return "RECUSADO";
    case TAB5_C6_ENLACE_FALHOU_INIT:      return "FALHOU_INIT";
    case TAB5_C6_ENLACE_FALHOU_CONECTAR:  return "FALHOU_CONECTAR";
    case TAB5_C6_ENLACE_FALHOU_AVISO:     return "FALHOU_AVISO";
    case TAB5_C6_ENLACE_PRAZO:            return "PRAZO";
    case TAB5_C6_ENLACE_SEM_GERENTE:      return "SEM_GERENTE";
    case TAB5_C6_ENLACE_DE_DENTRO:        return "DE_DENTRO";
    case TAB5_C6_ENLACE_EM_USO:           return "EM_USO";
    case TAB5_C6_ENLACE_SEM_ENLACE:       return "SEM_ENLACE";
    case TAB5_C6_ENLACE_C6_MUDO:          return "C6_MUDO";
    case TAB5_C6_ENLACE_SEM_ESPERA:       return "SEM_ESPERA";
    case TAB5_C6_ENLACE_CEDO:             return "CEDO";
  }
  return "?";
}

// Guarda o ultimo pedido atendido para o resumo.
static void anotar_resumo(const msg_t& m, tab5_c6_enlace_resposta_t r, uint32_t t0)
{
  portENTER_CRITICAL(&s_mux);
  s_tem_ultimo = true;
  s_ult_pedido = m.pedido;
  strlcpy(s_ult_quem, m.quem, sizeof(s_ult_quem));
  s_ult_resposta = r;
  s_ult_ms = tab5_agora_ms() - t0;
  portEXIT_CRITICAL(&s_mux);
}

void tab5_c6_enlace_resumo(char* out, size_t tam)
{
  if (!out || !tam) { return; }
  const char* estado = tab5_c6_enlace_estado_texto(tab5_c6_enlace_estado());
  portENTER_CRITICAL(&s_mux);
  if (s_tem_ultimo) {
    snprintf(out, tam, "estado %s; usos %d; ultimo: %s por '%s' -> %s em %lu ms; pedidos %lu; prazos %lu; sem espera %lu; slot1 recuperado %lu",
             estado, s_usos, nome_pedido(s_ult_pedido), s_ult_quem, tab5_c6_enlace_resposta_texto(s_ult_resposta),
             (unsigned long)s_ult_ms, (unsigned long)s_pedidos, (unsigned long)s_prazos, (unsigned long)s_sem_espera,
             (unsigned long)s_slot1_recuperado.load());
  } else {
    snprintf(out, tam, "estado %s; usos %d; nenhum pedido ainda; pedidos %lu; prazos %lu; sem espera %lu; slot1 recuperado %lu",
             estado, s_usos, (unsigned long)s_pedidos, (unsigned long)s_prazos, (unsigned long)s_sem_espera,
             (unsigned long)s_slot1_recuperado.load());
  }
  portEXIT_CRITICAL(&s_mux);
}

// ---------------------------------------------------------------------------
// O desvio do link: o "modo de subida"
// ---------------------------------------------------------------------------
// (o --wrap esta em main/CMakeLists.txt)
// Na subida do SDIO o esp_hosted reseta o C6 - menos quando acha que o host
// voltou de um deep sleep. No ACORDAR ele ouve "voltei por GPIO" e NAO reseta o
// C6 (que ja remontou o escravo dele); no resto do tempo, a resposta de sempre.
extern "C" eh_host_port_wakeup_reason_t __real_eh_host_port_wakeup_reason_get(void);
extern "C" eh_host_port_wakeup_reason_t __wrap_eh_host_port_wakeup_reason_get(void)
{
  if (s_subida_sem_reset.load()) { return EH_HOST_PORT_WAKEUP_GPIO; }
  return __real_eh_host_port_wakeup_reason_get();
}

// ---------------------------------------------------------------------------
// OS PINOS DO DESPERTAR. A linha CMD do slot do C6 (P4 G13 = C6 GPIO18) parada em alto; baixar
// 2 ms tira o C6 do sono. Com o slot desmontado o pino e um GPIO comum. O G14 e o fio do C6 que
// chama o P4 (C6 IO2 -> P4 G14): ele pulsa 10 ms em alto, a cada 100 ms, ate o enlace voltar.
// ---------------------------------------------------------------------------
#define PINO_C6_CHAMA     ((gpio_num_t)14)
#define PINO_CMD          GPIO_NUM_13
#define CMD_PULSO_MS      2
#define ESPERA_C6_MS      1200   // por pulso, ate o C6 responder no G14
#define TENTATIVAS_CMD    3
#define TENTATIVAS_MONTAR 0      // nova montagem depois de um connect que falhou: desligada. Nas falhas
                                 // reais (dez/2026) o C6 responde no barramento mas nao manda o INIT, e a
                                 // 2a montagem igual nunca voltou (0 de 12); custava 5,8 s com o cartao
                                 // esperando. Quem recupera e a subida fria do Wi-Fi (reset pelo pino).
// Pino de reset do C6: o mesmo que o esp_hosted usa (ativo em nivel baixo). Nao ha funcao propria
// no projeto para segurar o reset: so o esp_hosted, que o pulsa de uma vez e nao o mantem preso.
static const gpio_num_t PINO_C6_RESET = (gpio_num_t)CONFIG_ESP_HOSTED_HOST_RESET_GPIO;
static std::atomic<bool> s_teste_mudo{false};   // 'c6 teste falhar': o proximo ACORDAR segura o C6 em reset

// Espera o pulso do C6 (nivel alto no G14), olhando o nivel: a borda pode ter vindo antes de a
// espera comecar.
static bool esperar_c6(uint32_t ms)
{
  for (uint32_t t = 0; t < ms; t += 5) {
    if (gpio_get_level(PINO_C6_CHAMA)) { return true; }
    vTaskDelay(pdMS_TO_TICKS(5));
  }
  return gpio_get_level(PINO_C6_CHAMA) != 0;
}

// A linha CMD parada em alto (pull-up dos dois lados); baixar por 2 ms tira o C6 do sono. Com o
// slot desmontado o pino e um GPIO comum aqui.
static void cmd_pulsar(void)
{
  gpio_set_direction(PINO_CMD, GPIO_MODE_OUTPUT_OD);
  gpio_set_level(PINO_CMD, 0);
  vTaskDelay(pdMS_TO_TICKS(CMD_PULSO_MS));
  gpio_set_level(PINO_CMD, 1);
  gpio_set_direction(PINO_CMD, GPIO_MODE_INPUT);
  gpio_set_pull_mode(PINO_CMD, GPIO_PULLUP_ONLY);
}

// O CMD solto: pull-up, pronto para o pulso do proximo ACORDAR.
static void cmd_soltar(void)
{
  gpio_reset_pin(PINO_CMD);
  gpio_set_pull_mode(PINO_CMD, GPIO_PULLUP_ONLY);
}

// ---------------------------------------------------------------------------
// O ACORDAR NA FILA e a interrupcao do G14
// ---------------------------------------------------------------------------
// Poe um ACORDAR (sem vaga) na fila, se ainda nao ha um: CAS na bandeira e xQueueSend sem espera; se
// o envio falhar, desfaz a bandeira. Sem o sou_eu(): o fim do dormir() a usa de dentro do gerente.
static tab5_c6_enlace_acordar_t acordar_na_fila(bool chamou, const char* quem)
{
  uint32_t livre = 0;
  // Ja ha um na fila (ou em execucao): ele serve a todos.
  if (!s_acordar_na_fila.compare_exchange_strong(livre, 1)) { return TAB5_C6_ENLACE_ACORDAR_JA_HAVIA; }
  msg_t m = { (uint8_t)TAB5_C6_ENLACE_ACORDAR, (int8_t)-1, (uint8_t)(chamou ? 1 : 0), {} };
  strlcpy(m.quem, quem, sizeof(m.quem));
  if (xQueueSend(s_fila, &m, 0) != pdTRUE) { s_acordar_na_fila = 0; return TAB5_C6_ENLACE_ACORDAR_FALHOU; }
  return TAB5_C6_ENLACE_ACORDAR_POS;
}

// Quem aparece no log quando o pedido vem do G14 (copiado com memcpy: a ISR nao usa strlcpy).
static DRAM_ATTR const char QUEM_G14[configMAX_TASK_NAME_LEN] = "G14";   // na RAM: a ISR o le

// ISR do G14 (borda de subida): o mesmo que acordar_na_fila(true, "G14"), so com atomico e a fila
// de ISR. Sem chamar GPIO nem log. Os pulsos seguintes do C6 caem no "ja ha um".
static void IRAM_ATTR isr_c6_chama(void*)
{
  uint32_t livre = 0;
  if (!s_acordar_na_fila.compare_exchange_strong(livre, 1)) { return; }
  msg_t m = { (uint8_t)TAB5_C6_ENLACE_ACORDAR, (int8_t)-1, (uint8_t)1, {} };
  memcpy(m.quem, QUEM_G14, sizeof(m.quem));
  BaseType_t acordou = pdFALSE;
  if (xQueueSendFromISR(s_fila, &m, &acordou) != pdTRUE) { s_acordar_na_fila = 0; }
  portYIELD_FROM_ISR(acordou);
}

// G14: entrada com pull-down, borda de subida, interrupcao DESARMADA (so o fim do dormir() a arma).
static void g14_preparar(void)
{
  const gpio_config_t io = {
    .pin_bit_mask = 1ULL << PINO_C6_CHAMA,
    .mode = GPIO_MODE_INPUT,
    .pull_up_en = GPIO_PULLUP_DISABLE,
    .pull_down_en = GPIO_PULLDOWN_ENABLE,
    .intr_type = GPIO_INTR_POSEDGE,
  };
  gpio_config(&io);
  // Mesmas flags do kernel (main/kernel/core.cpp): quem instalar primeiro da no mesmo; o segundo
  // recebe ESP_ERR_INVALID_STATE, que se ignora.
  gpio_install_isr_service(0);
  gpio_isr_handler_add(PINO_C6_CHAMA, isr_c6_chama, nullptr);
  gpio_intr_disable(PINO_C6_CHAMA);
}

// ---------------------------------------------------------------------------
// As primitivas (so a tarefa do gerente as executa)
// ---------------------------------------------------------------------------
// DESCER O ENLACE (o estado DESCENDO ja foi marcado por quem
// chama): leitura parada, controlador zerado ANTES do deinit (travado, cada
// comando levava 1 s para falhar e o deinit levava minutos), deinit com joins.
// O controlador e zerado pelo gerente (hal/tab5_sdmmc) antes do deinit.
static tab5_c6_enlace_resposta_t descer_enlace(tab5_c6_enlace_estado_t final)
{
  eh_host_mcu_transport_stop_rx();   // a leitura para de tocar no barramento antes do reset
  tab5_sdmmc_recuperar_se_preso(TAB5_SDMMC_SLOT_C6, "descida");
  esp_hosted_deinit();
  vTaskDelay(pdMS_TO_TICKS(50));
  s_estado = final;
  // DORMINDO = um connect do ACORDAR que falhou: o acordar() tenta de novo ou
  // declara FALHOU. Ate la o enlace segue "vivo".
  if (final != TAB5_C6_ENLACE_DORMINDO) { s_vivo = false; }
  return TAB5_C6_ENLACE_OK;
}

// Espera, com prazo, a tarefa das features (eh_auto_init) terminar. Estourou: so log.
static void esperar_features(void)
{
  const uint32_t t0 = tab5_agora_ms();
  while (eh_host_mcu_transport_auto_init_busy()) {
    if (tab5_agora_ms() - t0 >= PRAZO_FEATURES_MS) {
      ESP_LOGW(TAG, "features ainda subindo apos %d ms - desco assim mesmo", PRAZO_FEATURES_MS);
      break;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

// O PEDIDO EM EXECUCAO (so a tarefa do gerente le e escreve): o subir() precisa dele para avisar.
static const msg_t*            s_msg_atual = nullptr;
static uint32_t                s_t0_atual = 0;
static tab5_c6_enlace_estado_t s_antes_atual = TAB5_C6_ENLACE_DESLIGADO;
static void avisar(tab5_c6_enlace_aviso_t a, const tab5_c6_enlace_aviso_dados_t* dados);

// PUBLICAR O DE_PE. Os ouvintes sao avisados ANTES de o estado virar DE_PE: quem usa o enlace so
// entra depois deles. Defeito visto no teste de 28/11/2026: com o aviso depois, o 'wifi desligar'
// entrava no enlace recem-acordado antes de o Wi-Fi saber que havia reposicao a fazer; o STA_STOP
// nao chegava ao app e o 'wifi ligar' seguinte travava a tiT ("netif already added").
// ACORDAR -> aviso ACORDOU (o Wi-Fi repoe o que o deinit apagou); LIGAR -> aviso DE_PE.
static void publicar_de_pe(void)
{
  const msg_t& m = *s_msg_atual;
  const tab5_c6_enlace_aviso_dados_t dados = { (tab5_c6_enlace_pedido_t)m.pedido, s_antes_atual,
                                               m.pedido == TAB5_C6_ENLACE_ACORDAR && m.opcao != 0,
                                               tab5_agora_ms() - s_t0_atual };
  s_vivo = true;
  avisar(m.pedido == TAB5_C6_ENLACE_ACORDAR ? TAB5_C6_ENLACE_AVISO_ACORDOU : TAB5_C6_ENLACE_AVISO_DE_PE, &dados);
  s_de_pe_ms = tab5_agora_ms();
  s_estado = TAB5_C6_ENLACE_DE_PE;
}

// SUBIR: init + connect. Cada passo que mexe no controlador dividido com o cartao
// (host, slot 1, clock, cada comando) passa pela trava curta do gerente
// (hal/tab5_sdmmc); o cartao segue trabalhando no meio.
// sem_reset=true (ACORDAR): zera o controlador antes, para o SDIO subir limpo.
static tab5_c6_enlace_resposta_t subir(bool sem_reset)
{
  s_estado = TAB5_C6_ENLACE_SUBINDO;
  s_subida_sem_reset = sem_reset;
  if (sem_reset) { tab5_sdmmc_recuperar_se_preso(TAB5_SDMMC_SLOT_C6, "subida"); }
  // Subida fria: o C6 foi resetado e perdeu a associacao e o Wi-Fi iniciado. O estado que o app
  // guardava nao vale mais: a FSM posta as bordas (STA_DISCONNECTED/STA_STOP) e zera.
  if (!sem_reset) { eh_host_wifi_drop_app_state(); }
  int rc = esp_hosted_init();
  if (rc != 0) {
    s_subida_sem_reset = false;
    // Num ACORDAR que falhou o C6 segue dormindo: volta a DORMINDO e o acordar()
    // decide (nova tentativa ou FALHOU). So a subida fria (LIGAR) vai direto a FALHOU.
    s_estado = sem_reset ? TAB5_C6_ENLACE_DORMINDO : TAB5_C6_ENLACE_FALHOU;
    if (!sem_reset) { s_vivo = false; }
    ESP_LOGE(TAG, "esp_hosted_init falhou: %d", rc);
    return TAB5_C6_ENLACE_FALHOU_INIT;
  }
  // card_init do slot 1. No esp_hosted 3.1.0 o connect tambem espera as features (auto-init,
  // ate 5 s) e devolve -ETIMEDOUT se estourar: nao precisa esperar de novo depois.
  rc = esp_hosted_connect_to_slave();
  s_subida_sem_reset = false;
  if (rc != 0) {
    ESP_LOGE(TAG, "esp_hosted_connect_to_slave falhou: %d", rc);
    // RASTREIO: o cartao ainda esta iniciado aqui (so devolveu -EIO); le antes de descer o enlace.
    char rt[192];
    rastreio_texto(rt, sizeof(rt));
    ESP_LOGW(TAG, "c6 rastreio (%s): %s", sem_reset ? "acordar falhou" : "ligar falhou", rt);
    // A SUBIDA QUE FALHOU SE DESFAZ AQUI: depois de um connect que falhou o esp_hosted fica "iniciado" e todo
    // connect seguinte devolve erro ate um deinit. Ninguem pegou referencia (nunca houve DE_PE).
    s_estado = TAB5_C6_ENLACE_DESCENDO;
    esperar_features();
    // ACORDAR: volta a DORMINDO (o acordar() decide: nova tentativa ou FALHOU); LIGAR: FALHOU.
    descer_enlace(sem_reset ? TAB5_C6_ENLACE_DORMINDO : TAB5_C6_ENLACE_FALHOU);
    return TAB5_C6_ENLACE_FALHOU_CONECTAR;
  }
  // DE_PE SO DEPOIS DAS FEATURES (ADR): o connect acima ja esperou a tarefa eh_auto_init
  // (RPCs dela passam como DE_DENTRO) terminar.
  publicar_de_pe();
  return TAB5_C6_ENLACE_OK;
}

// So sai de DE_PE sem ninguem usando. Conferir e marcar DESCENDO na MESMA secao critica do
// tentar_usar(): ninguem pega referencia entre a conferencia e a descida.
static tab5_c6_enlace_resposta_t comecar_descida(void)
{
  const bool features = eh_host_mcu_transport_auto_init_busy();   // lido fora: nada de chamada sob spinlock
  tab5_c6_enlace_resposta_t r = TAB5_C6_ENLACE_OK;
  portENTER_CRITICAL(&s_mux);
  if (s_estado.load() != TAB5_C6_ENLACE_DE_PE) { r = TAB5_C6_ENLACE_RECUSADO; }
  else if (s_usos > 0 || features)             { r = TAB5_C6_ENLACE_EM_USO; }
  else                                         { s_estado = TAB5_C6_ENLACE_DESCENDO; }
  portEXIT_CRITICAL(&s_mux);
  return r;
}

// DORMIR: o aviso primeiro (o C6 desmonta o escravo dele), depois o nosso lado.
static tab5_c6_enlace_resposta_t dormir(void)
{
  const tab5_c6_enlace_resposta_t r = comecar_descida();
  if (r != TAB5_C6_ENLACE_OK) { return r; }
  if (eh_host_mcu_transport_inform_slave_ps_enter() != 0) {
    s_estado = TAB5_C6_ENLACE_DE_PE;
    return TAB5_C6_ENLACE_FALHOU_AVISO;
  }
  vTaskDelay(pdMS_TO_TICKS(30));
  esp_hosted_deinit();                 // ao voltar, a tarefa de leitura ja saiu (join)
  tab5_sdmmc_recuperar_se_preso(TAB5_SDMMC_SLOT_C6, "dormir");   // o slot 1 nao fica pela metade para o cartao
  cmd_soltar();                        // o slot 1 saiu: o G13 volta a ser o despertar do C6
  // Ordem fixa: DORMINDO, arma o G14, le o nivel. Se o C6 ja chamava antes de armar (a borda passou
  // com a interrupcao desarmada), poe o ACORDAR na fila. A bandeira nao e limpa ao fim deste DORMIR
  // (ele tem vaga): so o fim do proprio ACORDAR a limpa.
  s_estado = TAB5_C6_ENLACE_DORMINDO;
  gpio_intr_enable(PINO_C6_CHAMA);
  if (gpio_get_level(PINO_C6_CHAMA)) { acordar_na_fila(true, "G14"); }
  return TAB5_C6_ENLACE_OK;
}

// ACORDAR. Pulso, espera do G14, montagem sem reset,
// 1 nova tentativa. Na falha final o C6 segue "dormindo combinado" mas ninguem vai acorda-lo: FALHOU
// (o vTarefa avisa PERDIDO porque o enlace estava vivo). NUNCA espera outra tarefa nem faz RPC.
static tab5_c6_enlace_resposta_t acordar(bool c6_chamou)
{
  gpio_intr_disable(PINO_C6_CHAMA);   // o C6 pulsa a cada 100 ms ate o enlace voltar: o nivel basta daqui em diante
  bool chamou = gpio_get_level(PINO_C6_CHAMA) != 0;
  // Teste: C6 preso em reset, mudo de verdade. Pula o pulso e a espera (ele nao responderia) e
  // segue direto para a montagem, que vai falhar.
  const bool teste = s_teste_mudo.exchange(false);
  if (teste) {
    gpio_set_direction(PINO_C6_RESET, GPIO_MODE_OUTPUT);
    gpio_set_level(PINO_C6_RESET, 0);
    ESP_LOGW(TAG, "TESTE: C6 preso em reset");
    chamou = true;
  }
  // Foi o C6 quem chamou: o pulso seguinte dele vem em ate 100 ms. Baixar o CMD com o escravo dele
  // ja remontando seria um comando de lixo no SDIO.
  if (!chamou && c6_chamou) { chamou = esperar_c6(300); }
  for (int i = 0; i < TENTATIVAS_CMD && !chamou; ++i) {
    cmd_pulsar();
    chamou = esperar_c6(ESPERA_C6_MS);
  }
  tab5_c6_enlace_resposta_t r = TAB5_C6_ENLACE_C6_MUDO;
  if (chamou) {
    gpio_reset_pin(PINO_CMD);   // o C6 ja remontou o escravo dele: o G13 volta a ser do SDIO
    r = subir(true);
    // Connect falhou: subir ja desfez e voltou a DORMINDO; tenta mais uma vez. Init que falhou nao
    // se repete (o esp_hosted guarda INIT_FAILED ate o proximo boot).
    for (int i = 0; i < TENTATIVAS_MONTAR && r == TAB5_C6_ENLACE_FALHOU_CONECTAR; ++i) {
      ESP_LOGW(TAG, "conectar ao C6 falhou - tento de novo");
      r = subir(true);
    }
  }
  if (teste) { ESP_LOGW(TAG, "TESTE: soltando o C6"); gpio_set_level(PINO_C6_RESET, 1); }
  if (r == TAB5_C6_ENLACE_OK) { return r; }
  if (r == TAB5_C6_ENLACE_FALHOU_INIT) { ESP_LOGE(TAG, "esp_hosted_init falhou: o Wi-Fi so volta reiniciando o aparelho"); }
  // Falha final: nada montado (subir ja desfez). O enlace deixa de existir.
  ESP_LOGE(TAG, "o C6 nao voltou (%s) - enlace FALHOU", tab5_c6_enlace_resposta_texto(r));
  s_estado = TAB5_C6_ENLACE_FALHOU;
  s_vivo = false;
  return r;
}

// executar so ve estados estaveis (DESLIGADO, DE_PE, DORMINDO, FALHOU): so esta tarefa muda o estado.
static tab5_c6_enlace_resposta_t executar(const msg_t& m)
{
  const auto p = (tab5_c6_enlace_pedido_t)m.pedido;
  const auto e = (tab5_c6_enlace_estado_t)s_estado.load();
  switch (p) {
    case TAB5_C6_ENLACE_LIGAR:
      if (e == TAB5_C6_ENLACE_DE_PE)    { return TAB5_C6_ENLACE_OK; }        // nada a fazer
      // C6 dormindo de verdade: LIGAR o resetaria e derrubaria a associacao. So o ACORDAR o traz.
      // Se o ACORDAR desistiu, o gerente ja marcou FALHOU - ai a subida fria vale.
      if (e == TAB5_C6_ENLACE_DORMINDO) { return TAB5_C6_ENLACE_RECUSADO; }
      return subir(false);
    case TAB5_C6_ENLACE_ACORDAR:
      if (e == TAB5_C6_ENLACE_DE_PE)    { return TAB5_C6_ENLACE_OK; }
      // So de DORMINDO. FALHOU: o C6 nao esta "dormindo combinado"; so a subida fria (LIGAR) traz.
      if (e != TAB5_C6_ENLACE_DORMINDO) { return TAB5_C6_ENLACE_RECUSADO; }
      tab5_cx_c6("acordar: inicio");   // caixa-preta (ADR-004)
      {
        const tab5_c6_enlace_resposta_t r = acordar(m.opcao != 0);
        tab5_cx_c6("acordar: fim");
        return r;
      }
    case TAB5_C6_ENLACE_DORMIR:
      // Regra dos 5 s: conferida aqui, no unico lugar onde nenhum outro pedido a fura.
      if (m.opcao != 0 && tab5_c6_enlace_de_pe_ha_ms() < TAB5_C6_ENLACE_MINIMO_DE_PE_MS) { return TAB5_C6_ENLACE_CEDO; }
      tab5_cx_c6("dormir: inicio");   // caixa-preta (ADR-004)
      {
        const tab5_c6_enlace_resposta_t r = dormir();
        tab5_cx_c6("dormir: fim");
        return r;
      }
  }
  return TAB5_C6_ENLACE_RECUSADO;
}

// ---------------------------------------------------------------------------
// Vagas e fila
// ---------------------------------------------------------------------------
// Devolve a vaga ao conjunto: livre sob s_mux, depois o semaforo (o FreeRTOS
// fica fora da secao critica).
static void devolver_vaga(int i)
{
  portENTER_CRITICAL(&s_mux);
  s_vagas[i].livre = true;
  portEXIT_CRITICAL(&s_mux);
  xSemaphoreGive(s_vagas_livres);
}

// Pega a primeira vaga livre (o semaforo contador ja garantiu que existe).
static int pegar_vaga(void)
{
  int i = 0;
  portENTER_CRITICAL(&s_mux);
  for (; i < N_VAGAS; ++i) {
    if (s_vagas[i].livre) { break; }
  }
  if (i < N_VAGAS) {
    s_vagas[i].livre = false;
    s_vagas[i].respondida = false;
    s_vagas[i].abandonada = false;
  }
  portEXIT_CRITICAL(&s_mux);
  return i < N_VAGAS ? i : -1;
}

// Entrega a resposta. Decide sob s_mux; FreeRTOS fora da secao critica.
static void responder(int i, tab5_c6_enlace_resposta_t r)
{
  bool devolver = false;
  portENTER_CRITICAL(&s_mux);
  if (s_vagas[i].abandonada) { s_vagas[i].livre = true; devolver = true; }
  else { s_vagas[i].r = r; s_vagas[i].respondida = true; }
  portEXIT_CRITICAL(&s_mux);
  if (devolver) { xSemaphoreGive(s_vagas_livres); }
  else          { xSemaphoreGive(s_vagas[i].pronto); }
}

// Chama os ouvintes, um a um, na tarefa do gerente (eles nao podem esperar nada).
static void avisar(tab5_c6_enlace_aviso_t a, const tab5_c6_enlace_aviso_dados_t* dados)
{
  for (auto& o : s_ouvintes) {
    const auto fn = o.load();
    if (fn) { fn(a, dados); }
  }
}

static void vTarefa(void*)
{
  msg_t m;
  // O estado do app (esp_wifi_init/start, netif) sobrevive ao esp_hosted_deinit de cada
  // dormida: o C6 continua associado e o app nao refaz nada ao acordar. Ligado uma vez,
  // antes do primeiro esp_hosted_init. Quem derruba o estado e o drop (subida fria abaixo,
  // queda do enlace em hal/tab5_wifi.cpp).
  eh_host_wifi_keep_app_state(true);
  for (;;) {
    xQueueReceive(s_fila, &m, portMAX_DELAY);
    const uint32_t t0 = tab5_agora_ms();
    const bool vivo_antes = s_vivo.load();
    const auto antes = tab5_c6_enlace_estado();
    s_msg_atual = &m; s_t0_atual = t0; s_antes_atual = antes;   // para o publicar_de_pe()
    const auto r = executar(m);
    s_msg_atual = nullptr;
    // Pedido sem vaga (ACORDAR sem esperar): conta aqui e limpa a bandeira DEPOIS de executar - quem
    // pede durante a execucao nao poe outro na fila, porque o resultado aparece no estado.
    if (m.vaga < 0) {
      portENTER_CRITICAL(&s_mux); ++s_pedidos; portEXIT_CRITICAL(&s_mux);
      s_acordar_na_fila = 0;
    }
    const uint32_t dur = tab5_agora_ms() - t0;   // so o tempo no gerente (sem a espera na fila)
    ESP_LOGI(TAG, "%s por '%s'%s -> %s em %lu ms (estado %s)", nome_pedido(m.pedido), m.quem,
             m.vaga < 0 ? " (sem esperar)" : "",
             tab5_c6_enlace_resposta_texto(r), (unsigned long)dur,
             tab5_c6_enlace_estado_texto(tab5_c6_enlace_estado()));
    anotar_resumo(m, r, t0);
    // O que os ouvintes recebem sobre este pedido (so vale durante a chamada deles).
    const tab5_c6_enlace_aviso_dados_t dados = { (tab5_c6_enlace_pedido_t)m.pedido, antes, m.pedido == TAB5_C6_ENLACE_ACORDAR && m.opcao != 0, dur };
    // ACORDOU / DE_PE ja sairam dentro do subir() (publicar_de_pe), antes de o estado virar DE_PE.
    // PERDIDO = o enlace deixou de existir NESTE pedido (um ACORDAR que desistiu).
    // Sai ANTES do responder: o sono (ouvinte) ja marca FALHOU antes de qualquer LIGAR do Wi-Fi.
    if (vivo_antes && !s_vivo.load()) { avisar(TAB5_C6_ENLACE_AVISO_PERDIDO, &dados); }
    // DORMIU = o DORMIR deu certo (DE_PE -> DORMINDO). Tambem antes do responder: quem pediu ja
    // encontra as estatisticas do sono em dia.
    if (m.pedido == TAB5_C6_ENLACE_DORMIR && r == TAB5_C6_ENLACE_OK) { avisar(TAB5_C6_ENLACE_AVISO_DORMIU, &dados); }
    if (m.vaga >= 0) { responder(m.vaga, r); }
  }
}

static tab5_c6_enlace_resposta_t pedir_com(tab5_c6_enlace_pedido_t p, bool opcao, uint32_t prazo_ms)
{
  if (!s_fila) { return TAB5_C6_ENLACE_SEM_GERENTE; }
  if (de_dentro()) {
    ESP_LOGE(TAG, "pedido %s de dentro do gerente/esp_hosted - recusado (seria impasse)", nome_pedido(p));
    return TAB5_C6_ENLACE_DE_DENTRO;
  }
  const uint32_t t0 = tab5_agora_ms();
  // O que sobra do prazo, em ticks (o prazo vale para fila + execucao).
  auto resta = [&]() -> TickType_t {
    const uint32_t gasto = tab5_agora_ms() - t0;
    return pdMS_TO_TICKS(gasto >= prazo_ms ? 0 : prazo_ms - gasto);
  };
  portENTER_CRITICAL(&s_mux);
  ++s_pedidos;
  portEXIT_CRITICAL(&s_mux);
  if (xSemaphoreTake(s_vagas_livres, resta()) != pdTRUE) {
    portENTER_CRITICAL(&s_mux); ++s_prazos; portEXIT_CRITICAL(&s_mux);
    return TAB5_C6_ENLACE_PRAZO;
  }
  const int i = pegar_vaga();
  if (i < 0) {   // nao deveria acontecer: o semaforo contava uma vaga
    xSemaphoreGive(s_vagas_livres);   // devolve a contagem que pegamos
    return TAB5_C6_ENLACE_SEM_GERENTE;
  }
  xSemaphoreTake(s_vagas[i].pronto, 0);   // limpa um sinal velho
  msg_t m = { (uint8_t)p, (int8_t)i, (uint8_t)(opcao ? 1 : 0), {} };
  strlcpy(m.quem, pcTaskGetName(nullptr), sizeof(m.quem));
  if (xQueueSend(s_fila, &m, resta()) != pdTRUE) {
    devolver_vaga(i);
    portENTER_CRITICAL(&s_mux); ++s_prazos; portEXIT_CRITICAL(&s_mux);
    return TAB5_C6_ENLACE_PRAZO;
  }
  if (xSemaphoreTake(s_vagas[i].pronto, resta()) == pdTRUE) {
    const auto r = s_vagas[i].r;
    devolver_vaga(i);
    return r;
  }
  // Desistiu: se a resposta chegou nesse meio tempo, usa; senao marca abandonada
  // (o gerente devolve a vaga quando terminar).
  bool chegou;
  portENTER_CRITICAL(&s_mux);
  chegou = s_vagas[i].respondida;
  if (!chegou) { s_vagas[i].abandonada = true; }
  portEXIT_CRITICAL(&s_mux);
  if (chegou) {
    // respondida=true: o gerente da o sinal logo em seguida, sem esperar nada.
    // Consumir ESSE sinal, senao ele sobra e o proximo dono da vaga acorda com
    // a resposta errada.
    xSemaphoreTake(s_vagas[i].pronto, portMAX_DELAY);
    const auto r = s_vagas[i].r;
    devolver_vaga(i);
    return r;
  }
  portENTER_CRITICAL(&s_mux); ++s_prazos; portEXIT_CRITICAL(&s_mux);
  ESP_LOGE(TAG, "%s sem resposta em %lu ms (gerente em %s) - ele termina sozinho",
           nome_pedido(p), (unsigned long)prazo_ms, tab5_c6_enlace_estado_texto(tab5_c6_enlace_estado()));
  return TAB5_C6_ENLACE_PRAZO;
}

tab5_c6_enlace_resposta_t tab5_c6_enlace_pedir(tab5_c6_enlace_pedido_t p, uint32_t prazo_ms)
{
  if (p != TAB5_C6_ENLACE_LIGAR && p != TAB5_C6_ENLACE_ACORDAR) {
    ESP_LOGE(TAG, "pedir(%s) nao e aceito: so LIGAR e ACORDAR (o DORMIR tem funcao propria)", nome_pedido(p));
    return TAB5_C6_ENLACE_RECUSADO;
  }
  return pedir_com(p, false, prazo_ms);
}
tab5_c6_enlace_resposta_t tab5_c6_enlace_pedir_acordar(uint32_t prazo_ms) { return pedir_com(TAB5_C6_ENLACE_ACORDAR, false, prazo_ms); }
tab5_c6_enlace_resposta_t tab5_c6_enlace_pedir_dormir(bool respeitar_minimo, uint32_t prazo_ms)
{
  return pedir_com(TAB5_C6_ENLACE_DORMIR, respeitar_minimo, prazo_ms);
}

tab5_c6_enlace_acordar_t tab5_c6_enlace_acordar_sem_esperar(void)
{
  if (!s_fila || sou_eu()) { return TAB5_C6_ENLACE_ACORDAR_FALHOU; }
  return acordar_na_fila(false, pcTaskGetName(nullptr));
}

void tab5_c6_enlace_teste_mudo(void) { s_teste_mudo = true; }

tab5_c6_enlace_estado_t tab5_c6_enlace_estado(void) { return (tab5_c6_enlace_estado_t)s_estado.load(); }

uint32_t tab5_c6_enlace_de_pe_ha_ms(void)
{
  if (s_estado.load() != TAB5_C6_ENLACE_DE_PE) { return UINT32_MAX; }
  return tab5_agora_ms() - s_de_pe_ms.load();
}

// ---------------------------------------------------------------------------
// Uso por referencia
// ---------------------------------------------------------------------------
bool tab5_c6_enlace_tentar_usar(void)
{
  bool ok = false;
  portENTER_CRITICAL(&s_mux);
  if (s_estado.load() == TAB5_C6_ENLACE_DE_PE) { ++s_usos; ok = true; }
  portEXIT_CRITICAL(&s_mux);
  return ok;
}

// Texto do rastreio para o console. false = enlace fora de pe (nada foi lido).
bool tab5_c6_enlace_rastreio(char* out, size_t tam)
{
  if (!tab5_c6_enlace_tentar_usar()) { return false; }
  rastreio_texto(out, tam);
  tab5_c6_enlace_soltar();
  return true;
}

tab5_c6_enlace_resposta_t tab5_c6_enlace_usar(uint32_t prazo_ms)
{
  if (!s_fila)     { return TAB5_C6_ENLACE_SEM_GERENTE; }
  if (de_dentro()) { return TAB5_C6_ENLACE_DE_DENTRO; }   // a subida e as features FAZEM o enlace: nao o usam
  if (tab5_c6_enlace_tentar_usar()) { return TAB5_C6_ENLACE_OK; }   // o caminho de sempre
  // sys_evt e tiT nunca esperam: sem DE_PE so pedem o ACORDAR (se dormia) e voltam.
  if (tarefa_nao_espera()) {
    if (tab5_c6_enlace_estado() == TAB5_C6_ENLACE_DORMINDO) { tab5_c6_enlace_acordar_sem_esperar(); }
    portENTER_CRITICAL(&s_mux); ++s_sem_espera; portEXIT_CRITICAL(&s_mux);
    return TAB5_C6_ENLACE_SEM_ESPERA;
  }
  const uint32_t t0 = tab5_agora_ms();
  for (;;) {
    if (tab5_c6_enlace_tentar_usar()) { return TAB5_C6_ENLACE_OK; }
    const auto e = tab5_c6_enlace_estado();
    if (e == TAB5_C6_ENLACE_DESLIGADO || e == TAB5_C6_ENLACE_FALHOU) { return TAB5_C6_ENLACE_SEM_ENLACE; }
    // DORMINDO: pede o ACORDAR sem esperar (no maximo um na fila; repetir e barato). Fila cheia:
    // tenta de novo na proxima volta. O DORMINDO passageiro de um ACORDAR em curso cai no "ja ha um".
    if (e == TAB5_C6_ENLACE_DORMINDO) { tab5_c6_enlace_acordar_sem_esperar(); }
    if (tab5_agora_ms() - t0 >= prazo_ms) {
      portENTER_CRITICAL(&s_mux); ++s_prazos; portEXIT_CRITICAL(&s_mux);
      ESP_LOGW(TAG, "usar sem enlace em %lu ms (estado %s)", (unsigned long)prazo_ms, tab5_c6_enlace_estado_texto(e));
      return TAB5_C6_ENLACE_PRAZO;
    }
    vTaskDelay(pdMS_TO_TICKS(10));   // o gerente esta no meio de um pedido
  }
}

void tab5_c6_enlace_soltar(void)
{
  bool erro = false;
  portENTER_CRITICAL(&s_mux);
  if (s_usos > 0) { --s_usos; } else { erro = true; }
  portEXIT_CRITICAL(&s_mux);
  if (erro) { ESP_LOGE(TAG, "soltar sem usar (contagem ja era zero) - defeito de quem chamou"); }
}

int tab5_c6_enlace_usos(void)
{
  portENTER_CRITICAL(&s_mux);
  const int n = s_usos;
  portEXIT_CRITICAL(&s_mux);
  return n;
}

bool tab5_c6_enlace_vivo(void) { return s_vivo.load(); }

bool tab5_c6_enlace_ouvir(tab5_c6_enlace_ouvinte_fn fn)
{
  for (auto& o : s_ouvintes) {
    tab5_c6_enlace_ouvinte_fn vazio = nullptr;
    if (o.compare_exchange_strong(vazio, fn)) { return true; }
  }
  ESP_LOGE(TAG, "sem lugar para mais um ouvinte do enlace");
  return false;
}

void tab5_c6_enlace_iniciar(void)
{
  if (s_fila) { return; }
  bool ok = true;
  s_vagas_livres = xSemaphoreCreateCounting(N_VAGAS, N_VAGAS);
  ok = ok && s_vagas_livres;
  for (int i = 0; i < N_VAGAS; ++i) {
    s_vagas[i].pronto = xSemaphoreCreateBinary();
    s_vagas[i].livre = true;
    s_vagas[i].respondida = false;
    s_vagas[i].abandonada = false;
    ok = ok && s_vagas[i].pronto;
  }
  // +1: o ACORDAR sem esperar (no maximo um) nunca disputa lugar com os pedidos com vaga
  QueueHandle_t fila = ok ? xQueueCreate(N_VAGAS + 1, sizeof(msg_t)) : nullptr;
  ok = ok && fila;
  // Pilha na RAM INTERNA (xTaskCreatePinnedToCore comum). PROIBIDO usar
  // ...WithCaps(MALLOC_CAP_SPIRAM): o init mexe em DMA/SDMMC/cache e pilha na
  // PSRAM da assert cache_utils.c:127.
  // A fila e publicada antes da tarefa (ela a usa ao nascer). Se a tarefa nao
  // sair, volta para nullptr: quem pedir recebe SEM_GERENTE, sem esperar.
  s_fila = fila;
  if (ok && xTaskCreatePinnedToCore(vTarefa, "c6enlace", 5632, nullptr, 3, &s_tarefa, tskNO_AFFINITY) != pdPASS) {
    ok = false;
  }
  if (!ok) {
    ESP_LOGE(TAG, "sem memoria para o gerente do enlace");
    // Apaga o que chegou a nascer (so no boot, sem memoria).
    s_fila = nullptr;
    s_tarefa = nullptr;
    if (fila) { vQueueDelete(fila); }
    if (s_vagas_livres) { vSemaphoreDelete(s_vagas_livres); s_vagas_livres = nullptr; }
    for (int i = 0; i < N_VAGAS; ++i) {
      if (s_vagas[i].pronto) { vSemaphoreDelete(s_vagas[i].pronto); s_vagas[i].pronto = nullptr; }
    }
    return;
  }
  tab5_sdmmc_ouvir(TAB5_SDMMC_SLOT_C6, ao_recuperar_slot1);
  g14_preparar();
  tab5_dono_registrar(s_tarefa, DONO_SERVICO, "C6 enlace");
}
