#include "tab5_sdmmc.hpp"

#include "driver/sdmmc_host.h"
#include "sdmmc_cmd.h"
#include "sd_protocol_defs.h"   // MMC_SEND_STATUS, MMC_STOP_TRANSMISSION, MMC_R1_CURRENT_STATE
#include "hal/sdmmc_ll.h"       // sdmmc_ll_init_dma
#include "soc/sdmmc_struct.h"   // SDMMC: os registradores
extern "C" {
#include "sdmmc_internal.h"     // sdmmc_host_wait_for_event (interno do IDF; ver main/CMakeLists.txt)
}
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include <atomic>
#include <string.h>

static const char* TAG = "sdmmc";

// As funcoes de verdade do IDF (o --wrap as renomeia; ver main/CMakeLists.txt).
extern "C" {
esp_err_t __real_sdmmc_host_do_transaction(int slot, sdmmc_command_t* cmdinfo);
esp_err_t __real_sdmmc_host_init(void);
esp_err_t __real_sdmmc_host_init_slot(int slot, const sdmmc_slot_config_t* slot_config);
esp_err_t __real_sdmmc_host_deinit_slot(int slot);
esp_err_t __real_sdmmc_host_deinit(void);
esp_err_t __real_sdmmc_host_set_card_clk(int slot, uint32_t freq_khz);
esp_err_t __real_sdmmc_host_set_bus_width(int slot, size_t width);
esp_err_t __real_sdmmc_host_set_bus_ddr_mode(int slot, bool ddr_enabled);
esp_err_t __real_sdmmc_host_set_cclk_always_on(int slot, bool cclk_always_on);
esp_err_t __real_sdmmc_host_set_input_delay(int slot, sdmmc_delay_phase_t delay_phase);
esp_err_t sdmmc_host_reset(void);   // privada do IDF, simbolo exportado
}

// ---------------------------------------------------------------------------
// A TRAVA DO GERENTE (a antiga s_transacao do tab5_sd). Recursiva: o IDF chama
// o set_cclk_always_on de dentro do do_transaction (troca de tensao), e a
// recuperacao manda CMD13/CMD12 de dentro do wrap. Criada na primeira vez
// (pode chegar antes do tab5_sd_iniciar), sob spinlock.
// ---------------------------------------------------------------------------
static StaticSemaphore_t  s_trava_dados;
static SemaphoreHandle_t  s_trava = nullptr;
static esp_timer_handle_t s_foto_timer = nullptr;
static portMUX_TYPE       s_criacao_mux = portMUX_INITIALIZER_UNLOCKED;
static void foto_imprimir(void* arg);   // callback do esp_timer, mais abaixo

// Cria o mutex e o timer da foto, se ainda nao existirem.
static void preparar(void)
{
  if (s_trava && s_foto_timer) { return; }
  portENTER_CRITICAL(&s_criacao_mux);
  if (!s_trava) { s_trava = xSemaphoreCreateRecursiveMutexStatic(&s_trava_dados); }
  portEXIT_CRITICAL(&s_criacao_mux);
  if (!s_foto_timer) {
    // esp_timer_create pode alocar: fica fora da secao critica; se duas
    // tarefas criarem, a segunda desfaz a sua.
    esp_timer_create_args_t args = { };
    args.callback = foto_imprimir;
    args.name = "sd_foto";
    esp_timer_handle_t novo = nullptr;
    if (esp_timer_create(&args, &novo) == ESP_OK) {
      portENTER_CRITICAL(&s_criacao_mux);
      const bool ficou = (s_foto_timer == nullptr);
      if (ficou) { s_foto_timer = novo; }
      portEXIT_CRITICAL(&s_criacao_mux);
      if (!ficou) { esp_timer_delete(novo); }
    }
  }
}

static void travar(void)
{
  preparar();
  xSemaphoreTakeRecursive(s_trava, portMAX_DELAY);
}
static void soltar(void)
{
  xSemaphoreGiveRecursive(s_trava);
}

static bool slot_valido(int slot) { return slot >= 0 && slot < TAB5_SDMMC_N_SLOTS; }

// O nome da tarefa atual, para o "quem". Fora da secao critica.
static void nome_tarefa(char (&d)[16])
{
  strlcpy(d, pcTaskGetName(NULL), sizeof(d));
}

// Spinlock das medidas (so contas e copias curtas). Diferente do s_criacao_mux:
// nunca aninhar um dentro do outro.
static portMUX_TYPE s_med_mux = portMUX_INITIALIZER_UNLOCKED;

// MEDIDAS POR SLOT (ver tab5_sdmmc.hpp). Escritas por quem acabou de fazer o
// comando; o console copia sob o mesmo spinlock.
static tab5_sdmmc_slot_med_t s_slot_med[TAB5_SDMMC_N_SLOTS] = { };
static tab5_sdmmc_geral_t    s_geral = { 0, 0, 0, 0, 0, "" };

static int erro_indice(esp_err_t e)
{
  switch (e) {
    case ESP_ERR_TIMEOUT:          return TAB5_SDMMC_ERRO_PRAZO;
    case ESP_ERR_INVALID_CRC:      return TAB5_SDMMC_ERRO_CRC;
    case ESP_ERR_INVALID_RESPONSE: return TAB5_SDMMC_ERRO_RESPOSTA;
    case ESP_ERR_INVALID_SIZE:     return TAB5_SDMMC_ERRO_TAMANHO;
    case ESP_ERR_NOT_FOUND:        return TAB5_SDMMC_ERRO_SEM_CARTAO;
    case ESP_ERR_INVALID_STATE:    return TAB5_SDMMC_ERRO_ESTADO;
    default:                       return TAB5_SDMMC_ERRO_OUTRO;
  }
}

// Anota um comando. Sem log (roda na c6enlace e nos retornos do USB).
static void anotar(int slot, uint32_t bytes, uint32_t espera_us, uint32_t posse_us, esp_err_t ret)
{
  if (slot < 0 || slot >= TAB5_SDMMC_N_SLOTS) { return; }
  char nome[16];
  nome_tarefa(nome);
  portENTER_CRITICAL(&s_med_mux);
  tab5_sdmmc_slot_med_t& m = s_slot_med[slot];
  ++m.comandos;
  m.bytes += bytes;
  m.espera_total_us += espera_us;
  if (espera_us > 20000) { ++m.esperas_longas; }
  if (espera_us > m.maior_espera_us) { m.maior_espera_us = espera_us; memcpy(m.espera_tarefa, nome, 16); }
  if (posse_us > m.maior_posse_us)   { m.maior_posse_us = posse_us;   memcpy(m.posse_tarefa, nome, 16); }
  if (bytes > TAB5_SDMMC_TETO_BYTES) { ++m.acima_do_teto; }
  if (ret != ESP_OK) { ++m.erros[erro_indice(ret)]; }
  portEXIT_CRITICAL(&s_med_mux);
}

void tab5_sdmmc_estatisticas(int slot, tab5_sdmmc_slot_med_t* out)
{
  if (!out || slot < 0 || slot >= TAB5_SDMMC_N_SLOTS) { return; }
  portENTER_CRITICAL(&s_med_mux);
  *out = s_slot_med[slot];
  portEXIT_CRITICAL(&s_med_mux);
}

void tab5_sdmmc_geral(tab5_sdmmc_geral_t* out)
{
  if (!out) { return; }
  portENTER_CRITICAL(&s_med_mux);
  *out = s_geral;
  portEXIT_CRITICAL(&s_med_mux);
}

void tab5_sdmmc_estatisticas_zerar(void)
{
  portENTER_CRITICAL(&s_med_mux);
  memset(s_slot_med, 0, sizeof(s_slot_med));
  const char* motivo = s_geral.ultimo_motivo;   // texto, nao contador: nao zera
  s_geral = { };
  s_geral.ultimo_motivo = motivo;
  portEXIT_CRITICAL(&s_med_mux);
}

// O controlador esta preso? (o comando anterior nao saiu da maquina). A mesma
// conta do wrap, num lugar so.
static bool controlador_preso(void)
{
  return SDMMC.cmd.start_command || SDMMC.status.command_fsm_states != 0 ||
         SDMMC.status.data_state_mc_busy;
}

// ---------------------------------------------------------------------------
// O QUE O GERENTE SABE DO HARDWARE (so mexido com a trava na mao)
// ---------------------------------------------------------------------------
struct SlotHw {
  bool     de_pe;
  bool     subindo;
  uint32_t khz;
  int      largura;
  bool     sujo;            // o divisor global no hardware NAO e o deste slot, e o IDF acha que e
  int64_t  mexeu_us;        // ultima subida/descida/troca de clock deste slot (usado no C4)
};
static SlotHw   s_hw[TAB5_SDMMC_N_SLOTS] = { };
static int      s_idf_ativo = -1;     // espelho do active_slot_num do IDF (sdmmc_host.c:104)
static uint16_t s_rca_cartao = 0;     // slot 0: o RCA do cartao (0 = sem cartao)

// Todo o estado volta a zero (o host caiu).
static void hw_zerar(void)
{
  memset(s_hw, 0, sizeof(s_hw));
  s_idf_ativo = -1;
  s_rca_cartao = 0;
}

// Um set_card_clk (ou o 400 kHz de um init_slot que nao terminou) trocou o divisor
// GLOBAL para o slot 'slot'. Se o IDF acha que o ativo e o outro, o proximo comando
// dele NAO repoe o divisor (so repoe quando o ativo muda): fica marcado "sujo".
static void divisor_trocado_por(int slot)
{
  if (s_idf_ativo >= 0 && s_idf_ativo != slot) { s_hw[s_idf_ativo].sujo = true; }
}

// Antes de um comando no slot: se ele esta sujo, repoe o divisor e o prazo de dados
// dele (o mesmo que o sdmmc_host_change_to_slot do IDF faria). O set_card_clk liga o
// "clock em baixo consumo" no fim: se o slot estava com o clock sempre ligado, volta.
static void divisor_conferir(int slot)
{
  SlotHw& h = s_hw[slot];
  if (!h.sujo || !h.de_pe || h.khz == 0) { return; }
  const bool sempre_ligado = (SDMMC.clkena.lp_enable & BIT(slot)) == 0;
  __real_sdmmc_host_set_card_clk(slot, h.khz);
  if (sempre_ligado) { __real_sdmmc_host_set_cclk_always_on(slot, true); }
  h.sujo = false;
  portENTER_CRITICAL(&s_med_mux); ++s_geral.ressincronias; portEXIT_CRITICAL(&s_med_mux);
}

// A funcao do IDF que reinicia o controlador SDMMC. E privada (so esta em
// sdmmc_internal.h, que nao e publico), mas o simbolo e exportado.
//
// POR QUE USAR: quando um comando de dados estoura o prazo (cartao lento
// demais), o driver do IDF so desiste de esperar - NAO aborta a transferencia
// no controlador. Ele fica com o comando anterior preso (HLE, "hardware locked
// error": "handle_idle_state_events unhandled: 00001000") e dai em diante todo
// comando falha com 0x107, para sempre. Como o MESMO controlador serve o slot 1
// (o SDIO do ESP32-C6, o Wi-Fi), o Wi-Fi cai junto. Ja aconteceu: o pendrive
// gravando um arquivo grande derrubou cartao e Wi-Fi ate reiniciar.
//
// O QUE ELE ZERA: so os bits de reset do registrador CTRL - maquina de estados
// do controlador (CIU), DMA interno e FIFO (e limpa o start_cmd preso).
//
// O QUE ELE NAO REFAZ (achado em 19/11/2026, no teste 'c6 laco'): zerado o
// CIU, o clock dos cartoes so volta quando alguem manda o comando "atualizar
// clock" - e o reset sozinho nao manda. Sem ele, todo comando seguinte ao
// cartao fica sem resposta (0x107) e o controlador trava de vez. O motor de
// DMA interno (IDMAC) tambem nao e zerado pelo CTRL. Por isso o
// recuperar_com_trava abaixo faz as tres coisas: reset, DMA e
// "atualizar clock" - nunca chamar o sdmmc_host_reset sozinho.
// Limite conhecido: ele nao toma a trava interna do driver, entao uma
// transferencia do Wi-Fi exatamente no mesmo instante sofreria o reset (o
// protocolo do SDIO repete o comando); so roda depois de uma falha, que e raro.
// Os passos do reset, SEM trava e SEM conferir se o host esta de pe: quem
// chama confere (e segura a trava do gerente).
static void controlador_zerar(int slot)
{
  // 1. A maquina do controlador, o DMA e a FIFO.
  if (sdmmc_host_reset() != ESP_OK) { ESP_LOGE(TAG, "reset do SDMMC estourou o prazo"); }
  // 2. O DMA interno (IDMAC), que o reset do CTRL nao alcanca.
  sdmmc_ll_init_dma(&SDMMC);
  // 3. "Atualizar clock": o controlador recarrega o clock dos cartoes. A
  // unica porta publica do IDF para isso e o set_cclk_always_on, que tambem
  // escreve o bit de baixo consumo do slot - entao le o bit atual e escreve
  // o MESMO valor (o SDIO do C6 e o cartao ficam como estavam).
  const bool baixo_consumo = (SDMMC.clkena.lp_enable & BIT(slot)) != 0;
  __real_sdmmc_host_set_cclk_always_on(slot, !baixo_consumo);
  // 4. A fila de eventos do driver. O que a interrupcao ja tinha posto la
  // (o fim do comando cortado pelo reset, a resposta que nao veio do C6 que
  // sumiu) nao e de ninguem mais. Sem esvaziar aqui, o proximo comando - em
  // geral uma leitura do cartao - achava esses restos e o IDF escrevia
  // "sdmmc_req: handle_idle_state_events unhandled" no log: ~3000 linhas
  // por dia com o sono do C6 ligado (medido 21/11/2026). O driver do IDF
  // supoe que, entre comandos, so chega o "cartao inserido" - nao conta com
  // um SDIO dividindo o controlador. Seguro: com as travas na mao, nenhum
  // comando esta em andamento esperando estes eventos.
  sdmmc_event_t resto;
  while (sdmmc_host_wait_for_event(0, &resto) == ESP_OK) { }
}

// O slot para o "atualizar clock" do reset: o pedido, se estiver de pe; senao o outro.
static int slot_de_pe_para(int preferido)
{
  if (slot_valido(preferido) && s_hw[preferido].de_pe) { return preferido; }
  return s_hw[TAB5_SDMMC_SLOT_CARTAO].de_pe ? TAB5_SDMMC_SLOT_CARTAO : TAB5_SDMMC_SLOT_C6;
}

void tab5_sdmmc_cartao(uint16_t rca)
{
  travar();
  s_rca_cartao = rca;
  soltar();
}

void tab5_sdmmc_estado(int slot, tab5_sdmmc_estado_t* out)
{
  if (!out || !slot_valido(slot)) { return; }
  travar();
  out->de_pe = s_hw[slot].de_pe;
  out->subindo = s_hw[slot].subindo;
  out->khz = s_hw[slot].khz;
  out->largura = s_hw[slot].largura;
  soltar();
}

// FOTO do ultimo prazo estourado: sobrescrita a cada evento, copiada de e
// para s_foto_sdmmc sob o spinlock s_criacao_mux. Serve para descobrir, no
// aparelho, em que estado o controlador ficou (preso de verdade ou so lento).
struct FotoSdmmc {
  bool     valida;
  bool     preso;
  int      slot;
  uint32_t opcode, arg, datalen, blklen, flags, timeout_ms, gasto_us;
  uint32_t status, rintsts, mintsts, cmd, idsts, tcbcnt, tbbcnt;
  int      c6_chama;      // nivel do pino G14 ("C6 chama")
  int      estado_cartao; // slot 0: estado do cartao depois do reset (R1 do CMD13); -1 = nao lido
  bool     cmd12;         // slot 0: o cartao estava no meio de uma transferencia e recebeu o STOP
  char     tarefa[16];
  int64_t  momento_ms;
};
static FotoSdmmc s_foto_sdmmc = { };
static std::atomic<uint32_t> s_recuperacoes{0};
static std::atomic<uint32_t> s_timeout_sem_preso{0};

// O CARTAO PARADO NO MEIO DE UMA TRANSFERENCIA (visto no teste de 28/11/2026). Se o controlador
// trava no meio de uma escrita, o reset dele nao alcanca o cartao: o cartao fica no estado
// "rcv" (esperando o resto dos dados) e recusa toda leitura seguinte - 0x107 em tudo, com R1
// 0x400d00 (ILLEGAL_COMMAND + estado 6), ate reiniciar o aparelho. O conserto do protocolo SD e
// o STOP_TRANSMISSION (CMD12), aceito nos estados "data" (5) e "rcv" (6): o cartao volta a
// "tran" (pronto). Aqui: depois de zerar o slot 0, pergunta o estado (CMD13) e, so se ele estiver
// num desses dois, manda o CMD12 (em "tran" o CMD12 seria comando ilegal). Direto pela funcao
// real (ja dentro da trava do gerente), sem log (ver o wrap). Devolve o estado lido (-1 = sem resposta).
#define SD_ESTADO_DATA 5
#define SD_ESTADO_RCV  6
// noinline: roda dentro do wrap, na pilha da c6enlace (pouca folga); assim os
// dois comandos locais nao incham o quadro do caminho normal.
static __attribute__((noinline)) int cartao_sair_da_transferencia(bool* mandou_stop)
{
  *mandou_stop = false;
  if (s_rca_cartao == 0) { return -1; }
  sdmmc_command_t st = { };
  st.opcode = MMC_SEND_STATUS;
  st.arg = (uint32_t)s_rca_cartao << 16;
  st.flags = SCF_CMD_AC | SCF_RSP_R1;
  st.timeout_ms = 200;
  if (__real_sdmmc_host_do_transaction(SDMMC_HOST_SLOT_0, &st) != ESP_OK) { return -1; }
  const int estado = (int)MMC_R1_CURRENT_STATE(st.response);
  if (estado != SD_ESTADO_DATA && estado != SD_ESTADO_RCV) { return estado; }
  sdmmc_command_t stop = { };
  stop.opcode = MMC_STOP_TRANSMISSION;
  stop.flags = SCF_CMD_AC | SCF_RSP_R1B;
  stop.timeout_ms = 1000;   // R1B: o cartao pode ficar ocupado gravando o que ja recebeu
  *mandou_stop = (__real_sdmmc_host_do_transaction(SDMMC_HOST_SLOT_0, &stop) == ESP_OK);
  return estado;
}

uint32_t tab5_sdmmc_recuperacoes(void)        { return s_recuperacoes.load(); }
uint32_t tab5_sdmmc_prazos_sem_preso(void)  { return s_timeout_sem_preso.load(); }

void tab5_sdmmc_foto_texto(char* buf, size_t tam)
{
  if (!buf || tam == 0) { return; }
  // Copia sob o spinlock (rapido), NAO sob a trava do gerente: quem chama pode ser
  // a tarefa do esp_timer, que nao pode ficar esperando uma escrita longa.
  portENTER_CRITICAL(&s_criacao_mux);
  const FotoSdmmc f = s_foto_sdmmc;
  portEXIT_CRITICAL(&s_criacao_mux);
  int n = 0;
  if (!f.valida) {
    n = snprintf(buf, tam, "nenhum prazo estourado neste boot\n");
  } else {
    n = snprintf(buf, tam,
                 "prazo estourado em %lld ms (tarefa %s): %s, slot %d, cmd %lu arg 0x%08lx datalen %lu blklen %lu flags 0x%lx timeout %lu ms, gasto %lu us\n"
                 "  status 0x%08lx rintsts 0x%08lx mintsts 0x%08lx cmd 0x%08lx idsts 0x%08lx tcbcnt %lu tbbcnt %lu C6chama(G14)=%d\n"
                 "  cartao depois do reset: estado %d%s\n",
                 (long long)f.momento_ms, f.tarefa, f.preso ? "PRESO (zerado)" : "sem preso (so lento)",
                 f.slot, (unsigned long)f.opcode, (unsigned long)f.arg, (unsigned long)f.datalen,
                 (unsigned long)f.blklen, (unsigned long)f.flags, (unsigned long)f.timeout_ms,
                 (unsigned long)f.gasto_us, (unsigned long)f.status, (unsigned long)f.rintsts,
                 (unsigned long)f.mintsts, (unsigned long)f.cmd, (unsigned long)f.idsts,
                 (unsigned long)f.tcbcnt, (unsigned long)f.tbbcnt, f.c6_chama,
                 f.estado_cartao, f.cmd12 ? " - estava no meio de uma transferencia: STOP (CMD12) enviado" : "");
  }
  if (n < 0 || (size_t)n >= tam) { return; }
  // O repouso do command_fsm_states deve ser 0: conferir aqui no aparelho.
  snprintf(buf + n, tam - n, "STATUS agora=0x%08lx", (unsigned long)SDMMC.status.val);
}

// Callback do esp_timer: imprime a foto fora do wrap (o log vai para o cartao).
static void foto_imprimir(void*)
{
  char texto[512];
  tab5_sdmmc_foto_texto(texto, sizeof(texto));
  ESP_LOGW(TAG, "%s", texto);
}

// ---------------------------------------------------------------------------
// RECUPERAR (ADR-002 passo 4): o unico caminho de reset do controlador.
// ---------------------------------------------------------------------------
static std::atomic<tab5_sdmmc_ouvinte_t> s_ouvinte[TAB5_SDMMC_N_SLOTS] = { };
static int64_t s_recuperou_us = 0;          // ultima recuperacao (qualquer slot), sob a trava
static bool    s_aviso[TAB5_SDMMC_N_SLOTS];      // aviso pendente (sob a trava)
static bool    s_aviso_resp[TAB5_SDMMC_N_SLOTS];

// Recupera com a trava na mao. Conta, anota a perturbacao, deixa o aviso pendente.
static bool recuperar_com_trava(int slot, const char* motivo, int* estado_cartao, bool* cmd12)
{
  sdmmc_host_state_t st = { };
  sdmmc_host_get_state(&st);
  if (!st.host_initialized) { return false; }
  controlador_zerar(slot_de_pe_para(slot));
  int estado = -1;
  bool stop = false;
  if (slot == TAB5_SDMMC_SLOT_CARTAO) { estado = cartao_sair_da_transferencia(&stop); }
  if (estado_cartao) { *estado_cartao = estado; }
  if (cmd12) { *cmd12 = stop; }
  s_recuperou_us = esp_timer_get_time();
  s_recuperacoes.fetch_add(1);
  portENTER_CRITICAL(&s_med_mux);
  if (slot_valido(slot)) { ++s_slot_med[slot].recuperacoes; }
  s_geral.ultimo_motivo = motivo ? motivo : "";
  portEXIT_CRITICAL(&s_med_mux);
  if (slot_valido(slot)) {
    s_aviso[slot] = true;
    s_aviso_resp[slot] = (slot != TAB5_SDMMC_SLOT_CARTAO) || estado >= 0;
  }
  return true;
}

// Chama os ouvintes pendentes. SEM a trava (le e limpa os pendentes sob ela).
static void avisar_pendentes(void)
{
  bool aviso[TAB5_SDMMC_N_SLOTS], resp[TAB5_SDMMC_N_SLOTS];
  travar();
  for (int i = 0; i < TAB5_SDMMC_N_SLOTS; ++i) { aviso[i] = s_aviso[i]; resp[i] = s_aviso_resp[i]; s_aviso[i] = false; }
  soltar();
  for (int i = 0; i < TAB5_SDMMC_N_SLOTS; ++i) {
    const tab5_sdmmc_ouvinte_t cb = s_ouvinte[i].load();
    if (aviso[i] && cb) { cb(i, resp[i]); }
  }
}

bool tab5_sdmmc_recuperar(int slot, const char* motivo)
{
  travar();
  const bool feito = recuperar_com_trava(slot, motivo, nullptr, nullptr);
  soltar();
  avisar_pendentes();
  return feito;
}

bool tab5_sdmmc_recuperar_se_preso(int slot, const char* motivo)
{
  travar();
  portENTER_CRITICAL(&s_med_mux); ++s_geral.preventivos_pedidos; portEXIT_CRITICAL(&s_med_mux);
  bool feito = false;
  if (controlador_preso()) {
    feito = recuperar_com_trava(slot, motivo, nullptr, nullptr);
    if (feito) { portENTER_CRITICAL(&s_med_mux); ++s_geral.preventivos_feitos; portEXIT_CRITICAL(&s_med_mux); }
  }
  soltar();
  avisar_pendentes();
  return feito;
}

bool tab5_sdmmc_ouvir(int slot, tab5_sdmmc_ouvinte_t cb)
{
  if (!slot_valido(slot)) { return false; }
  tab5_sdmmc_ouvinte_t vazio = nullptr;
  return s_ouvinte[slot].compare_exchange_strong(vazio, cb);
}

uint32_t tab5_sdmmc_ms_desde_perturbacao(int meu_slot)
{
  if (!slot_valido(meu_slot)) { return UINT32_MAX; }
  const int outro = 1 - meu_slot;
  travar();
  int64_t ultimo = s_recuperou_us;
  if (s_hw[outro].mexeu_us > ultimo) { ultimo = s_hw[outro].mexeu_us; }
  const bool subindo = s_hw[outro].subindo;
  soltar();
  if (subindo) { return 0; }
  if (ultimo == 0) { return UINT32_MAX; }
  const int64_t ms = (esp_timer_get_time() - ultimo) / 1000;
  return ms > (int64_t)UINT32_MAX ? UINT32_MAX : (uint32_t)ms;
}

// O PRAZO ESTOUROU: foto, e zera o controlador se ele ficou preso. Fora do
// wrap (noinline) para o quadro de pilha do caminho normal ficar pequeno
// (a c6enlace tem pouca folga). Com a trava na mao. Sem log.
static __attribute__((noinline)) void prazo_estourado(int slot, const sdmmc_command_t* cmdinfo, int64_t inicio)
{
  const int64_t agora = esp_timer_get_time();
  const bool preso = controlador_preso();
  FotoSdmmc f = { };   // montada aqui, copiada para s_foto_sdmmc no fim
  f.valida = true;
  f.preso = preso;
  f.slot = slot;
  f.opcode = cmdinfo->opcode;
  f.arg = cmdinfo->arg;
  f.datalen = cmdinfo->datalen;
  f.blklen = cmdinfo->blklen;
  f.flags = cmdinfo->flags;
  f.timeout_ms = cmdinfo->timeout_ms;
  f.gasto_us = (uint32_t)(agora - inicio);
  f.status = SDMMC.status.val;
  f.rintsts = SDMMC.rintsts.val;
  f.mintsts = SDMMC.mintsts.val;
  f.cmd = SDMMC.cmd.val;
  f.idsts = SDMMC.idsts.val;
  f.tcbcnt = SDMMC.tcbcnt.val;
  f.tbbcnt = SDMMC.tbbcnt.val;
  f.c6_chama = gpio_get_level(GPIO_NUM_14);
  strncpy(f.tarefa, pcTaskGetName(NULL), sizeof(f.tarefa) - 1);
  f.tarefa[sizeof(f.tarefa) - 1] = '\0';
  f.momento_ms = agora / 1000;
  f.estado_cartao = -1;
  if (preso) {
    recuperar_com_trava(slot, "prazo", &f.estado_cartao, &f.cmd12);
  } else {
    s_timeout_sem_preso.fetch_add(1);
    portENTER_CRITICAL(&s_med_mux);
    if (slot >= 0 && slot < TAB5_SDMMC_N_SLOTS) { ++s_slot_med[slot].prazos_sem_preso; }
    portEXIT_CRITICAL(&s_med_mux);
  }
  portENTER_CRITICAL(&s_criacao_mux);
  s_foto_sdmmc = f;
  portEXIT_CRITICAL(&s_criacao_mux);
  // Imprime fora daqui; se o timer ja estiver armado, o erro e ignorado.
  if (s_foto_timer) { (void)esp_timer_start_once(s_foto_timer, 10 * 1000); }

}

// ---------------------------------------------------------------------------
// OS DESVIOS (main/CMakeLists.txt). Cada um segura a trava so durante a chamada.
// Sem ESP_LOG aqui dentro (rodam na c6enlace e nos retornos do USB).
// ---------------------------------------------------------------------------
extern "C" esp_err_t __wrap_sdmmc_host_do_transaction(int slot, sdmmc_command_t* cmdinfo)
{
  const int64_t t0 = esp_timer_get_time();
  travar();
  const int64_t inicio = esp_timer_get_time();
  if (slot_valido(slot)) { divisor_conferir(slot); }
  const esp_err_t ret = __real_sdmmc_host_do_transaction(slot, cmdinfo);
  // O IDF marca o slot ativo ao mandar o comando (sdmmc_host_start_command); o
  // tamanho invalido e o argumento invalido voltam antes disso.
  if (slot_valido(slot) && s_hw[slot].de_pe && ret != ESP_ERR_INVALID_SIZE && ret != ESP_ERR_INVALID_ARG) {
    s_idf_ativo = slot;
  }
  if (ret == ESP_ERR_TIMEOUT) { prazo_estourado(slot, cmdinfo, inicio); }
  const int64_t fim = esp_timer_get_time();
  soltar();
  if (ret == ESP_ERR_TIMEOUT) { avisar_pendentes(); }   // so no caminho raro
  // O IDF devolve ESP_OK e poe o erro de resposta (CRC, resposta invalida) em cmdinfo->error.
  anotar(slot, cmdinfo->datalen, (uint32_t)(inicio - t0), (uint32_t)(fim - inicio),
         ret != ESP_OK ? ret : cmdinfo->error);
  return ret;
}

// Subir o host: dois slots subindo juntos davam abort no driver (13/11/2026).
extern "C" esp_err_t __wrap_sdmmc_host_init(void)
{
  travar();
  const esp_err_t r = __real_sdmmc_host_init();
  soltar();
  return r;
}

extern "C" esp_err_t __wrap_sdmmc_host_init_slot(int slot, const sdmmc_slot_config_t* cfg)
{
  travar();
  esp_err_t r = __real_sdmmc_host_init_slot(slot, cfg);
  // O host caiu entre o init() de quem chama e este init_slot (o outro slot saiu e
  // levou o host): sobe de novo e repete uma vez.
  if (r == ESP_ERR_INVALID_STATE && __real_sdmmc_host_init() == ESP_OK) {
    hw_zerar();
    r = __real_sdmmc_host_init_slot(slot, cfg);
    portENTER_CRITICAL(&s_med_mux); ++s_geral.host_reerguido; portEXIT_CRITICAL(&s_med_mux);
  }
  if (slot_valido(slot)) {
    if (r == ESP_OK) {
      // O IDF deixou este slot ativo, com 400 kHz e 1 bit (sdmmc_host.c:826-841).
      SlotHw& h = s_hw[slot];
      h.de_pe = true; h.subindo = true; h.khz = 400; h.largura = 1; h.sujo = false;
      h.mexeu_us = esp_timer_get_time();
      s_idf_ativo = slot;
    } else {
      // Falhou no meio: o 400 kHz pode ter ido para o hardware sem o IDF trocar o ativo.
      divisor_trocado_por(slot);
    }
  }
  soltar();
  return r;
}

extern "C" esp_err_t __wrap_sdmmc_host_deinit_slot(int slot)
{
  if (!slot_valido(slot)) { return __real_sdmmc_host_deinit_slot(slot); }   // o IDF responde INVALID_ARG
  travar();
  const int outro = 1 - slot;
  bool recusa = false;
  if (s_hw[outro].de_pe) {
    // Com o outro slot de pe, o IDF so pode descontar ESTE se ele estiver contado:
    // senao a contagem dele chega a 0 e o host inteiro cai (sdmmc_host.c:906-923).
    sdmmc_host_state_t st = { };
    sdmmc_host_get_state(&st);
    recusa = !s_hw[slot].de_pe || st.num_of_init_slots < 2;
  }
  esp_err_t r = ESP_OK;
  if (recusa) {
    portENTER_CRITICAL(&s_med_mux); ++s_geral.recusas; portEXIT_CRITICAL(&s_med_mux);
  } else {
    r = __real_sdmmc_host_deinit_slot(slot);
    if (r == ESP_OK) {
      if (s_hw[outro].de_pe) {
        s_hw[slot] = { };
        s_hw[slot].mexeu_us = esp_timer_get_time();
        s_idf_ativo = -1;   // o IDF zera o ativo (sdmmc_host.c:865)
        if (slot == TAB5_SDMMC_SLOT_CARTAO) { s_rca_cartao = 0; }
      } else {
        hw_zerar();         // era o ultimo: o host caiu
        s_hw[slot].mexeu_us = esp_timer_get_time();
      }
    }
  }
  soltar();
  return r;
}

extern "C" esp_err_t __wrap_sdmmc_host_deinit(void)
{
  travar();
  esp_err_t r;
  if (s_hw[0].de_pe && s_hw[1].de_pe) {
    // Apagaria o host com os dois slots de pe: nunca.
    portENTER_CRITICAL(&s_med_mux); ++s_geral.recusas; portEXIT_CRITICAL(&s_med_mux);
    r = ESP_ERR_INVALID_STATE;
  } else {
    r = __real_sdmmc_host_deinit();
    if (r == ESP_OK) { hw_zerar(); }
  }
  soltar();
  return r;
}

extern "C" esp_err_t __wrap_sdmmc_host_set_card_clk(int slot, uint32_t freq_khz)
{
  travar();
  // Slot de pe: o IDF troca o divisor deste slot e o deixa como ativo. Slot fora
  // (o 400 kHz de um init_slot que nao terminou): so o divisor global muda.
  const bool de_pe = slot_valido(slot) && s_hw[slot].de_pe;
  const esp_err_t r = __real_sdmmc_host_set_card_clk(slot, freq_khz);
  if (slot_valido(slot)) {
    if (de_pe) { s_idf_ativo = slot; }
    else       { divisor_trocado_por(slot); }   // mesmo se falhou: o divisor pode ter mudado no meio
    if (r == ESP_OK) {
      SlotHw& h = s_hw[slot];
      h.khz = freq_khz;
      h.sujo = false;
      if (freq_khz > 400) { h.subindo = false; }   // fim do card_init (sdmmc_init_host_frequency)
      h.mexeu_us = esp_timer_get_time();
    }
  }
  soltar();
  return r;
}

extern "C" esp_err_t __wrap_sdmmc_host_set_bus_width(int slot, size_t width)
{
  travar();
  const esp_err_t r = __real_sdmmc_host_set_bus_width(slot, width);
  if (r == ESP_OK && slot_valido(slot)) { s_hw[slot].largura = (int)width; }
  soltar();
  return r;
}

extern "C" esp_err_t __wrap_sdmmc_host_set_bus_ddr_mode(int slot, bool ddr_enabled)
{
  travar();
  const esp_err_t r = __real_sdmmc_host_set_bus_ddr_mode(slot, ddr_enabled);
  soltar();
  return r;
}

extern "C" esp_err_t __wrap_sdmmc_host_set_cclk_always_on(int slot, bool cclk_always_on)
{
  travar();   // recursiva: pode chegar de dentro do do_transaction (troca de tensao)
  const esp_err_t r = __real_sdmmc_host_set_cclk_always_on(slot, cclk_always_on);
  soltar();
  return r;
}

// O atraso de entrada e GLOBAL como o divisor. Neste projeto ninguem o usa (fase 0
// e o padrao e o IDF so chama com fase != 0). Se um dia usar, a ressincronia acima
// NAO repoe a fase: conferir antes.
extern "C" esp_err_t __wrap_sdmmc_host_set_input_delay(int slot, sdmmc_delay_phase_t delay_phase)
{
  travar();
  const esp_err_t r = __real_sdmmc_host_set_input_delay(slot, delay_phase);
  soltar();
  return r;
}
