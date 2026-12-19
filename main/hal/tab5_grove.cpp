#include "tab5_grove.hpp"
#include "tab5_traduzivel.h"
#include "tab5_marcos.hpp"
#include "tab5_mutex.hpp"
#include "tab5_uso.hpp"    // tab5_uso_declarar: segura o sono leve enquanto a UART recebe

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "esp_log.h"

#include "tab5_power.hpp"

static const char *TAG = "grove";

// Mesmos pinos do Azimutal - o Grove e um so.
#define GROVE_UART   UART_NUM_1
#define GROVE_RX     54
#define GROVE_TX     53

// Tempo para o modulo subir DEPOIS de receber energia.
//
// 1,2s bastava para um GPS, que comeca a falar quase na hora. NAO basta para o
// Unit C6L: ele roda o Meshtastic inteiro num ESP32-C6 e leva segundos. Com a
// espera curta ele era reiniciado a cada sondagem e nunca chegava a responder -
// a sonda dizia "nada" com o modulo plugado e funcionando.
//
// Se o trilho JA estiver ligado (ajuste "Grove sempre ligado"), nao ha boot
// nenhum a esperar e a sonda e imediata.
#define ESPERA_BOOT_MS   4000

// Quanto escutar em cada baud. O GPS manda uma sentenca por segundo no pior
// caso, entao 1,5s garante pelo menos uma.
#define ESCUTA_MS        1500

static grove_tipo_t s_tipo = GROVE_NADA;
static grove_dono_t s_dono = GROVE_DONO_NINGUEM;
// Protege s_dono (e o "abrindo" da UART). Secoes curtas, sem log nem E/S dentro,
// e nunca se pega outra trava com esta presa: nao ha como dar deadlock.
static Trava s_dono_trava;

const char* grove_dono_nome(grove_dono_t d)
{
  switch (d) {
    case GROVE_DONO_MESH: return N_("servico Meshtastic");
    case GROVE_DONO_GPS:  return "GPS";
    case GROVE_DONO_PINOS: return N_("app Berry (pinos)");
    default:              return N_("ninguem");
  }
}

grove_dono_t tab5_grove_dono(void)
{
  Trava::Guarda g(s_dono_trava);
  return s_dono;
}

// Toma a posse. Chamar COM s_dono_trava presa. Devolve o dono atual em
// *atual (para o log, feito depois de soltar a trava).
static bool tomar_travado(grove_dono_t quem, grove_dono_t* atual)
{
  *atual = s_dono;
  if (s_dono != GROVE_DONO_NINGUEM && s_dono != quem) { return false; }
  s_dono = quem;
  return true;
}

bool tab5_grove_tomar(grove_dono_t quem)
{
  grove_dono_t atual;
  s_dono_trava.travar();
  const bool ok = tomar_travado(quem, &atual);
  s_dono_trava.destravar();

  if (!ok) {
    ESP_LOGW(TAG, "Grove ja e do %s - %s nao pode assumir",
             grove_dono_nome(atual), grove_dono_nome(quem));
    return false;
  }
  ESP_LOGI(TAG, "Grove agora e do %s", grove_dono_nome(quem));
  return true;
}

void tab5_grove_soltar(grove_dono_t quem)
{
  // So o dono solta. Sem esta guarda, um app que fechasse depois de ter
  // FALHADO em tomar liberaria o Grove de quem estava usando de verdade.
  s_dono_trava.travar();
  const bool era_dono = (s_dono == quem);
  if (era_dono) { s_dono = GROVE_DONO_NINGUEM; }
  s_dono_trava.destravar();

  if (era_dono) { ESP_LOGI(TAG, "Grove liberado por %s", grove_dono_nome(quem)); }
}

const char* grove_nome(grove_tipo_t t)
{
  switch (t) {
    case GROVE_GPS:          return N_("GPS (NMEA)");
    case GROVE_MESHTASTIC:   return N_("Meshtastic (C6L)");
    case GROVE_DESCONHECIDO: return N_("desconhecido");
    default:                 return N_("nada");
  }
}

grove_tipo_t tab5_grove_tipo(void) { return s_tipo; }

// Instala, configura e aponta a UART para os pinos do Grove. Sequencia unica
// da sonda e das portas tab5_grove_uart_*. Em falha desfaz o que instalou
// (o driver so e apagado se FOI esta chamada que o instalou) e zera *eventos.
static bool instalar(int baud, int buf_rx, int buf_tx, int n_eventos, QueueHandle_t* eventos)
{
  uart_config_t cfg = { };
  cfg.baud_rate = baud;
  cfg.data_bits = UART_DATA_8_BITS;
  cfg.parity    = UART_PARITY_DISABLE;
  cfg.stop_bits = UART_STOP_BITS_1;
  cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
  cfg.source_clk = UART_SCLK_DEFAULT;

  tab5_marco("grove: UART a", baud);   // instala o driver - e a trava de PM dele
  if (uart_driver_install(GROVE_UART, buf_rx, buf_tx, n_eventos, eventos, 0) != ESP_OK) {
    if (eventos) { *eventos = nullptr; }
    return false;
  }
  // Atencao a ordem: uart_set_pin recebe TX antes de RX.
  if (uart_param_config(GROVE_UART, &cfg) != ESP_OK
   || uart_set_pin(GROVE_UART, GROVE_TX, GROVE_RX,
                   UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK)
  {
    uart_driver_delete(GROVE_UART);
    if (eventos) { *eventos = nullptr; }   // a fila de eventos vai junto com o driver
    return false;
  }
  return true;
}

static bool abrir(int baud)
{
  // Cala o driver da UART durante a sonda.
  //
  // O M5.Ex_I2C e inicializado no boot nos pinos do Grove (54/53) e RESERVA os
  // GPIOs. Quando o tab5_teclado reaponta esse barramento para o ExtPort1, o
  // release() do M5GFX solta o barramento mas nao devolve a reserva - ela fica
  // pendurada. O uart_set_pin entao avisa "GPIO 53 is not usable" e configura o
  // pino assim mesmo (a sonda funciona: medimos 209 bytes de NMEA com o aviso
  // aparecendo). E ruido conhecido, calado so aqui.
  esp_log_level_set("uart", ESP_LOG_ERROR);

  if (!instalar(baud, 2048, 512, 0, nullptr)) {
    esp_log_level_set("uart", ESP_LOG_WARN);
    return false;
  }
  return true;
}

static void fechar(void)
{
  uart_driver_delete(GROVE_UART);
  esp_log_level_set("uart", ESP_LOG_WARN);   // fora da sonda o aviso volta a valer
}

// Le o que chegar na janela e devolve quantos bytes pegou.
static int escutar(uint8_t* buf, int tam, int ms)
{
  int n = 0;
  const TickType_t fim = xTaskGetTickCount() + pdMS_TO_TICKS(ms);
  while (n < tam && xTaskGetTickCount() < fim)
  {
    const int r = uart_read_bytes(GROVE_UART, buf + n, tam - n, pdMS_TO_TICKS(100));
    if (r > 0) { n += r; }
  }
  return n;
}

// ---------------------------------------------------------------------------
// Sonda do Meshtastic (115200, ativa)
// ---------------------------------------------------------------------------
// Pede ao Meshtastic que se apresente. Chamada com a UART JA aberta.
//
// Isto e obrigatorio: em modo PROTO o radio NAO fala sozinho, so responde. Uma
// escuta passiva devolve zero bytes mesmo com tudo funcionando - foi o que me
// enganou ao usar o despejo cru para testar o C6L.
//
// Mandar estes bytes para um GPS e inofensivo: ele ignora o que nao entende.
static void pedir_apresentacao(void)
{
  // O StreamAPI do Meshtastic pede que o cliente acorde a porta com 32 bytes
  // de START1 antes do primeiro pedido - o radio pode estar em modo de baixo
  // consumo na serial e perder os primeiros bytes.
  uint8_t acorda[32];
  memset(acorda, 0x94, sizeof(acorda));
  uart_write_bytes(GROVE_UART, acorda, sizeof(acorda));
  vTaskDelay(pdMS_TO_TICKS(120));

  // ToRadio{ want_config_id = 0x2A }  -- protobuf cru, montado a mao:
  //   campo 3 (want_config_id), varint  -> tag 0x18, valor 0x2A
  // Enquadrado: 0x94 0xC3 <tam_hi> <tam_lo> <payload>
  const uint8_t quadro[] = { 0x94, 0xC3, 0x00, 0x02, 0x18, 0x2A };
  uart_write_bytes(GROVE_UART, quadro, sizeof(quadro));
}

static bool sondar_meshtastic(void)
{
  if (!abrir(115200)) { return false; }
  pedir_apresentacao();

  uint8_t buf[512];
  const int n = escutar(buf, sizeof(buf), ESCUTA_MS);
  fechar();

  ESP_LOGI(TAG, "sondagem a 115200 baud (Meshtastic?): %d byte(s) recebidos", n);
  for (int i = 0; i + 1 < n; ++i)
  {
    if (buf[i] == 0x94 && buf[i+1] == 0xC3) { return true; }
  }
  return false;
}

// ---------------------------------------------------------------------------
// Sonda do GPS (9600, passiva)
// ---------------------------------------------------------------------------
static bool sondar_gps(int* bytes_vistos)
{
  if (!abrir(9600)) { return false; }
  uint8_t buf[512];
  const int n = escutar(buf, sizeof(buf), ESCUTA_MS);
  fechar();

  *bytes_vistos = n;
  ESP_LOGI(TAG, "sondagem a 9600 baud (GPS?): %d byte(s) recebidos", n);

  // Assinatura NMEA: '$' seguido de duas letras maiusculas (GP, GL, GN, GA...).
  // Exigir as letras evita casar com um '$' que caiu no meio de lixo binario.
  for (int i = 0; i + 2 < n; ++i)
  {
    if (buf[i] == '$' && buf[i+1] >= 'A' && buf[i+1] <= 'Z'
                      && buf[i+2] >= 'A' && buf[i+2] <= 'Z') { return true; }
  }
  return false;
}

// ---------------------------------------------------------------------------

void tab5_grove_despejar(int baud, int ms)
{
  // Com dono, a UART e dele: sondar instalaria o driver por cima.
  const grove_dono_t dono = tab5_grove_dono();
  if (dono != GROVE_DONO_NINGUEM) {
    printf("Grove em uso pelo %s - despejo pulado\n", grove_dono_nome(dono));
    return;
  }

  // PERGUNTA ANTES DE LIGAR - senao a resposta seria sempre "sim" (o proprio
  // tab5_power_grove(true) logo abaixo). Estado de hardware de verdade, nao
  // preferencia (ver o comentario em tab5_power_grove_ligado()).
  const bool ja_ligado = tab5_power_grove_ligado();
  tab5_power_grove(true);
  // Se o trilho acabou de subir, o modulo esta bootando: esperar. Ver o
  // comentario de ESPERA_BOOT_MS - foi isso que fez o C6L parecer mudo.
  vTaskDelay(pdMS_TO_TICKS(ja_ligado ? 300 : ESPERA_BOOT_MS));

  if (!abrir(baud)) { printf("nao consegui abrir a UART a %d\n", baud); return; }

  // Pede apresentacao SEMPRE. Para o Meshtastic e obrigatorio (ele nao fala
  // sozinho); para um GPS e inofensivo. Sem isto o despejo mente: mostra zero
  // bytes num modulo que esta perfeito, so calado.
  pedir_apresentacao();

  static uint8_t buf[512];
  const int n = escutar(buf, sizeof(buf), ms);
  fechar();

  printf("--- %d bytes a %d baud ---\n", n, baud);
  for (int i = 0; i < n; i += 16)
  {
    printf("%04d  ", i);
    for (int j = 0; j < 16; ++j) {
      if (i + j < n) { printf("%02X ", buf[i+j]); } else { printf("   "); }
    }
    printf(" |");
    for (int j = 0; j < 16 && i + j < n; ++j) {
      const uint8_t c = buf[i+j];
      printf("%c", (c >= 32 && c < 127) ? c : '.');
    }
    printf("|\n");
  }
  printf("--- fim ---\n");
}

// ---------------------------------------------------------------------------
// Portas da UART do Grove (contrato em tab5_grove.hpp)
// ---------------------------------------------------------------------------
// Quem tem a porta aberta (GROVE_DONO_NINGUEM = fechada). Escrito sob
// s_uart_trava; lido sem trava pela leitura (um leitor so, a tarefa do dono).
static volatile grove_dono_t s_uart_de = GROVE_DONO_NINGUEM;
static bool s_uart_abrindo = false;   // abrir em curso (sob s_dono_trava)
static Trava s_uart_trava;   // escrever x fechar: nunca escrever em driver apagado

bool tab5_grove_uart_abrir(grove_dono_t quem, const char* recurso, int baud,
                           int buf_rx, int buf_tx, int n_eventos,
                           QueueHandle_t* eventos)
{
  if (eventos) { *eventos = nullptr; }
  if (quem == GROVE_DONO_NINGUEM) { return false; }

  // Checar "ja aberta" e tomar a posse numa secao so: dois chamadores juntos
  // nao passam os dois. Ja aberta (ou abrindo), por este dono ou outro: nao
  // instala por cima nem solta a posse de quem esta usando.
  grove_dono_t atual;
  s_dono_trava.travar();
  const grove_dono_t aberta_por = s_uart_de;
  const bool ocupada = (aberta_por != GROVE_DONO_NINGUEM) || s_uart_abrindo;
  const bool tomou = !ocupada && tomar_travado(quem, &atual);
  if (tomou) { s_uart_abrindo = true; }
  s_dono_trava.destravar();

  if (ocupada) {
    ESP_LOGW(TAG, "UART do Grove ja aberta por %s", grove_dono_nome(aberta_por));
    return false;
  }
  if (!tomou) {
    ESP_LOGW(TAG, "Grove ja e do %s - %s nao pode assumir",
             grove_dono_nome(atual), grove_dono_nome(quem));
    return false;
  }
  ESP_LOGI(TAG, "Grove agora e do %s", grove_dono_nome(quem));

  // Reserva antiga do Ex_I2C: ver o comentario em abrir().
  esp_log_level_set("uart", ESP_LOG_ERROR);
  const bool ok = instalar(baud, buf_rx, buf_tx, n_eventos, eventos);
  esp_log_level_set("uart", ESP_LOG_WARN);
  if (!ok) {
    ESP_LOGE(TAG, "nao consegui abrir a UART do Grove");
    s_dono_trava.travar(); s_uart_abrindo = false; s_dono_trava.destravar();
    tab5_grove_soltar(quem);
    return false;
  }

  // A UART NAO RECEBE COM O P4 EM SONO LEVE: segura o sono leve enquanto aberta
  // (a frequencia ainda desce). Se nao der, abre mesmo assim: o Mesh e
  // prioridade e a UART funciona com a tela acesa.
  if (!tab5_uso_declarar(TAB5_USO_SERIAL_GROVE, recurso, true)) {
    ESP_LOGW(TAG, "sono leve NAO preso: a recepcao pode falhar com a tela apagada");
  }
  s_uart_trava.travar(); s_uart_de = quem; s_uart_trava.destravar();
  s_dono_trava.travar(); s_uart_abrindo = false; s_dono_trava.destravar();
  ESP_LOGI(TAG, "UART do Grove aberta por %s: %d baud, RX=%d TX=%d",
           grove_dono_nome(quem), baud, GROVE_RX, GROVE_TX);
  return true;
}

void tab5_grove_uart_fechar(grove_dono_t quem, const char* recurso)
{
  if (quem == GROVE_DONO_NINGUEM || s_uart_de != quem) { return; }

  // Fecha a porta para os escritores ANTES de apagar o driver: quem estiver em
  // tab5_grove_uart_escrever termina (mesma trava) e quem vier depois recebe -1.
  s_uart_trava.travar(); s_uart_de = GROVE_DONO_NINGUEM; s_uart_trava.destravar();
  uart_driver_delete(GROVE_UART);
  tab5_uso_declarar(TAB5_USO_SERIAL_GROVE, recurso, false);   // solta so a parte deste dono (a contagem e por nome)
  tab5_grove_soltar(quem);
}

int tab5_grove_uart_escrever(grove_dono_t quem, const uint8_t* d, size_t n)
{
  s_uart_trava.travar();
  int r = -1;   // nao e o dono ou esta fechada
  if (quem != GROVE_DONO_NINGUEM && s_uart_de == quem) {
    r = uart_write_bytes(GROVE_UART, d, n);
  }
  s_uart_trava.destravar();
  return r;
}

int tab5_grove_uart_ler(grove_dono_t quem, uint8_t* buf, size_t max, uint32_t espera_ms)
{
  if (quem == GROVE_DONO_NINGUEM || s_uart_de != quem) { return -1; }
  return uart_read_bytes(GROVE_UART, buf, max, pdMS_TO_TICKS(espera_ms));
}

size_t tab5_grove_uart_disponivel(grove_dono_t quem)
{
  if (quem == GROVE_DONO_NINGUEM || s_uart_de != quem) { return 0; }
  size_t n = 0;
  if (uart_get_buffered_data_len(GROVE_UART, &n) != ESP_OK) { return 0; }
  return n;
}

void tab5_grove_uart_descartar_entrada(grove_dono_t quem)
{
  if (quem == GROVE_DONO_NINGUEM || s_uart_de != quem) { return; }
  uart_flush_input(GROVE_UART);
}

// TEM ALGUEM NO CABO? Uma leitura de GPIO, e so.
//
// A sondagem de verdade custa 3 SEGUNDOS - liga a UART, escuta 1,5s a 9600,
// troca de baud, pede apresentacao e escuta mais 1,5s a 115200. Isso nao pode
// rodar em loop: e o que fez a deteccao virar decisao de boot, feita uma vez e
// nunca mais revista.
//
// Mas identificar QUEM esta la e caro; perceber que ALGUEM chegou e barato. A
// linha de dados denuncia sozinha: em UART, repouso e nivel ALTO, e todo modulo
// mantem o TX dele nesse nivel mesmo sem falar nada. Sem modulo, o pino fica
// solto.
//
// Entao: pull-down interno ligado e uma leitura.
//   modulo presente -> o TX dele (push-pull) vence o pull-down  -> ALTO
//   nada no cabo    -> so o pull-down sustenta o pino           -> BAIXO
//
// Custo: um gpio_config e um gpio_get_level. A 0,5Hz e ruido estatistico ao
// lado de qualquer coisa que a tela faca.
//
// SO COM A PORTA LIVRE. Com a UART instalada o pino e do driver dela, e
// reconfigurar por baixo quebraria a leitura de quem esta usando.
bool tab5_grove_presenca(void)
{
  gpio_config_t c = { };
  c.pin_bit_mask = (1ULL << GROVE_RX);
  c.mode         = GPIO_MODE_INPUT;
  c.pull_up_en   = GPIO_PULLUP_DISABLE;
  c.pull_down_en = GPIO_PULLDOWN_ENABLE;
  c.intr_type    = GPIO_INTR_DISABLE;
  gpio_config(&c);

  // O pull-down e fraco (dezenas de kohm) e precisa descarregar a capacitancia
  // do pino e do cabo. Sem esta pausa a primeira leitura pega o nivel VELHO -
  // e um modulo recem-tirado ainda pareceria presente.
  esp_rom_delay_us(500);

  return gpio_get_level((gpio_num_t)GROVE_RX) != 0;
}

// Esquece o que foi detectado. Para quando o cabo fica vazio: nao ha o que
// identificar, entao nao se paga sondagem nenhuma para concluir "nada".
void tab5_grove_esquecer(void) { s_tipo = GROVE_NADA; }

grove_tipo_t tab5_grove_detectar(void)
{
  // Com dono, a UART e dele: sondar instalaria o driver por cima. Devolve o
  // ultimo resultado sem mexer.
  const grove_dono_t dono = tab5_grove_dono();
  if (dono != GROVE_DONO_NINGUEM) {
    ESP_LOGW(TAG, "Grove em uso pelo %s - sondagem pulada", grove_dono_nome(dono));
    return s_tipo;
  }

  ESP_LOGI(TAG, "sondando o Grove...");

  // Energia primeiro: sem os 5V nenhum modulo se apresenta, e a sonda diria
  // "nada" com o aparelho plugado - o pior tipo de resposta errada.
  //
  // ESTADO DE HARDWARE, nao a preferencia "manter sempre ligado" - as duas
  // costumavam coincidir, mas nao sao a mesma pergunta (o trilho pode estar
  // ligado agora por outro motivo mesmo com a preferencia desligada). HAL
  // pergunta a HAL, nunca a um servico (ver docs/ESCREVENDO_APPS.md secao 8).
  if (tab5_power_grove_ligado()) {
    ESP_LOGI(TAG, "trilho ja estava ligado - sondando sem esperar boot");
  } else {
    tab5_power_grove(true);
    ESP_LOGI(TAG, "liguei o trilho agora - esperando %dms o modulo bootar", ESPERA_BOOT_MS);
    vTaskDelay(pdMS_TO_TICKS(ESPERA_BOOT_MS));
  }

  // Meshtastic ANTES do GPS. Motivo: a sonda dele escreve na linha, e escrever
  // num GPS e inofensivo (ele ignora), enquanto o contrario nao vale - o
  // Meshtastic calado passaria por "nada" se testassemos so escutando.
  if (sondar_meshtastic()) { s_tipo = GROVE_MESHTASTIC; }
  else
  {
    int vistos = 0;
    if (sondar_gps(&vistos))  { s_tipo = GROVE_GPS; }
    else if (vistos > 0)      { s_tipo = GROVE_DESCONHECIDO; }
    else                      { s_tipo = GROVE_NADA; }
  }

  ESP_LOGI(TAG, "Grove: %s", grove_nome(s_tipo));
  return s_tipo;
}
