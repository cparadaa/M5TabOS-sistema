#include "tab5_usb.hpp"
#include "tab5_volumes.hpp"
#include "tab5_unicode.hpp"   // tab5_utf8_por
#include "notificacao.h"
#include "ajustes.h"
#include "app.h"
#include "tab5_mutex.hpp"
#include "tab5_power.hpp"   // tab5_power_usb_a
#include "tab5_caixa_preta.hpp"   // diagnostico do ADR-004

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/idf_additions.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_intr_alloc.h"
#include "usb/usb_host.h"
#include "usb/usb_helpers.h"   // usb_parse_interface_descriptor
#include "usb/msc_host.h"
#include "usb/msc_host_vfs.h"
#include "usb/cdc_acm_host.h"
#include "esp_vfs_fat.h"
#include "tab5_fat.hpp"   // a tabela de drives do FatFs (ADR-002 U3)
#include "diskio_impl.h"   // ff_diskio_get_drive - o drive do FatFs, para o rotulo
#include "ff.h"

#include <atomic>
#include <string.h>
#include <stdio.h>
#include <wchar.h>

static const char* TAG = "usb";

// Quanto quem esta lendo tem para soltar o pendrive que foi arrancado.
#define SAIDA_ESPERA_MS  3000

// ---------------------------------------------------------------------------
// ESTADO
// ---------------------------------------------------------------------------
static Trava s_trava;   // s_est
static tab5_usb_estado_t s_est = { };
static char              s_nome[40] = "";      // tab5_usb_nome (sob a trava)

static std::atomic<bool> s_subiu{false};       // a pilha USB ja foi instalada
static std::atomic<bool> s_presente{false};    // /usb montado e usavel
static std::atomic<bool> s_cortado{false};     // os 5V cortados por tab5_usb_repouso
static std::atomic<int>  s_refs{0};
// O CORTE DOS 5V (tab5_usb_repouso): s_repouso = "a tela esta apagada e o corte foi
// pedido". A trava deixa o corte (tarefa "usb") e a volta dos 5V (interface) em
// fila indiana. Ordem: s_corte_trava pode pegar s_trava por dentro, nunca o contrario.
// Nunca pegar s_corte_trava no esp_timer nem em interrupcao.
static std::atomic<bool> s_repouso{false};
static SemaphoreHandle_t s_corte_trava = nullptr;
// 'usb ligar' com a tela apagada: o pedido explicito vale ate a tela acender -
// o corte do repouso (refeito a cada volta de 2 s do kernel) espera. Sob s_corte_trava.
static bool s_ligado_no_repouso = false;

// A SERIAL (CDC-ACM): o C6L do Mesh na USB-A. O que chega vai para um
// StreamBuffer (a "usb_cdc" do driver so enfileira); quem le e o enlace do Mesh.
// O aparelho e aberto/fechado so pela tarefa "usb"; s_cdc e s_serial_trava
// seguram o fechar contra um envio em andamento.
#define SERIAL_RX_BYTES  4096
#define SERIAL_TX_MS     300     // prazo de uma escrita; o quadro do Mesh e pequeno
static StreamBufferHandle_t s_serial_rx = nullptr;
static Trava                s_serial_trava;                 // s_cdc
static cdc_acm_dev_hdl_t    s_cdc = nullptr;
static bool                 s_cdc_instalado = false;        // cdc_acm_host_install deu certo
static std::atomic<bool>    s_serial_ok{false};             // ha um aparelho serial aberto
static std::atomic<bool>    s_serial_usar{false};           // o Mesh esta usando (tab5_usb_serial_usar)

static QueueHandle_t            s_fila = nullptr;
static usb_host_client_handle_t s_cliente = nullptr;
static usb_device_handle_t      s_aparelho = nullptr;   // aberto por nos (so para ler)
static msc_host_device_handle_t s_disco = nullptr;
static msc_host_vfs_handle_t    s_vfs = nullptr;
static int                      s_notif = -1;
static int                      s_pdrv = -1;   // drive do FatFs do pendrive montado (s_trava), -1 = nenhum

// MEDIDAS (ADR-002 fase 2) - ver tab5_usb.hpp. Mexidas sob este spinlock: quem
// escreve sao as tarefas "usb" e "usb_lib", quem le e o console. Secoes curtas.
static portMUX_TYPE       s_med_mux = portMUX_INITIALIZER_UNLOCKED;
static tab5_usb_medidas_t s_med = { };
static int64_t            s_med_desde_us = 0;
static std::atomic<int64_t> s_5v_us{0};   // quando os 5V voltaram pela ultima vez (0 = nunca)
// Mais que isto depois dos 5V, o aparelho foi espetado com a porta ja ligada:
// o tempo "5V -> aparelho" nao diz nada sobre a enumeracao.
#define MED_JANELA_5V_US  (10LL * 1000 * 1000)

// Soma 1 num contador das medidas (o nome do campo de tab5_usb_medidas_t).
#define MED_SOMAR(campo) do { portENTER_CRITICAL(&s_med_mux); ++s_med.campo; portEXIT_CRITICAL(&s_med_mux); } while (0)

// O sono leve podia acontecer agora? Ligado pelo kernel (so no repouso) e
// ninguem segurando (nenhum bit de sistema_economia_segurar).
static bool sono_liberado(void)
{
  return tab5_power_sono_leve_ligado() && sistema_economia_seguros() == 0;
}

// Milissegundos desde os 5V, ou -1 se faz mais de MED_JANELA_5V_US.
static int32_t ms_desde_5v(void)
{
  const int64_t t = s_5v_us.load();
  const int64_t d = esp_timer_get_time() - t;
  return (t != 0 && d < MED_JANELA_5V_US) ? (int32_t)(d / 1000) : -1;
}

// Guarda um tempo "ultimo" e o "maior" das medidas.
static void med_tempo(int32_t ms, int32_t* ultimo, int32_t* maior)
{
  portENTER_CRITICAL(&s_med_mux);
  if (ms < 0) { ++s_med.espetados_quentes; }
  else {
    *ultimo = ms;
    if (ms > *maior) { *maior = ms; }
  }
  portEXIT_CRITICAL(&s_med_mux);
}

// EJETAR: quem pede espera a tarefa "usb" fazer (ela e a dona do disco - os
// eventos de chegar e sair passam por ela, e ejetar no meio de um deles
// desmontaria duas vezes). Um pedido por vez.
static SemaphoreHandle_t        s_ejetar_vez = nullptr;
static SemaphoreHandle_t        s_ejetar_fim = nullptr;
static uint32_t                 s_ejetar_espera_ms = 0;
static tab5_usb_ejetar_t        s_ejetar_res = USB_EJETAR_SEM_PENDRIVE;

// Os eventos chegam por duas portas (o nosso cliente da USB Host Library e o
// driver MSC); quem atende e a tarefa "usb", em ordem.
typedef enum { EV_APARELHO, EV_APARELHO_FORA, EV_DISCO, EV_DISCO_FORA, EV_EJETAR,
                EV_PORTA_VIGIAR, EV_PORTA_PRAZO, EV_REPOUSO, EV_SERIAL_FORA } ev_tipo_t;
typedef struct {
  uint8_t tipo;
  uint8_t endereco;
  void*   handle;   // usb_device_handle_t ou msc_host_device_handle_t
} ev_t;

static void anotar_erro(const char* fmt, const char* detalhe)
{
  s_trava.travar();
  snprintf(s_est.erro, sizeof(s_est.erro), fmt, detalhe ? detalhe : "");
  s_trava.destravar();
}

// Texto dos descritores USB (UTF-16) e do driver MSC (wchar_t, 32 bits aqui)
// -> UTF-8. Os espacos do fim (os descritores vem completados) saem.
static void utf8_por(uint32_t c, char* out, size_t tam, size_t* k)
{
  if (c >= 0x10000) { return; }   // fora do plano basico: pula
  char b[4];
  const size_t m = (size_t)tab5_utf8_por(c, b);
  if (*k + m >= tam) { return; }
  memcpy(out + *k, b, m);
  *k += m;
}
static void utf8_fim(char* out, size_t k)
{
  out[k] = '\0';
  while (k && out[k - 1] == ' ') { out[--k] = '\0'; }
}
static void utf8_de_utf16(const uint16_t* s, int n, char* out, size_t tam)
{
  size_t k = 0;
  for (int i = 0; i < n && s[i]; ++i) { utf8_por(s[i], out, tam, &k); }
  utf8_fim(out, k);
}
static void utf8_de_wchar(const wchar_t* s, int n, char* out, size_t tam)
{
  size_t k = 0;
  for (int i = 0; i < n && s[i]; ++i) { utf8_por((uint32_t)s[i], out, tam, &k); }
  utf8_fim(out, k);
}

// ---------------------------------------------------------------------------
// OS EVENTOS (chegam em outras tarefas: so enfileiram)
// ---------------------------------------------------------------------------
// Devolve false se a fila estava cheia (o evento se perdeu).
static bool enfileirar(ev_tipo_t t, uint8_t endereco, void* h)
{
  const ev_t ev = { (uint8_t)t, endereco, h };
  if (!s_fila || xQueueSend(s_fila, &ev, 0) != pdTRUE) {
    MED_SOMAR(fila_cheia);
    ESP_LOGE(TAG, "fila cheia: evento %d perdido", (int)t);
    return false;
  }
  if (s_cliente) { usb_host_client_unblock(s_cliente); }   // acorda a tarefa "usb"
  return true;
}

// A ENUMERACAO CHEGOU AO DESCRITOR (CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK,
// components/usb/enum.c). Roda na tarefa "usb_lib", no meio da enumeracao: so
// conta, nunca bloqueia. Devolver false RECUSARIA o aparelho - aqui todos sao
// aceitos, e a configuracao fica a padrao (1) que o IDF ja pos em *config.
static bool filtro_enumeracao(const usb_device_desc_t* desc, uint8_t* config)
{
  (void)desc;
  (void)config;
  const bool sono = sono_liberado();
  portENTER_CRITICAL(&s_med_mux);
  ++s_med.descritor;
  if (sono) { ++s_med.enum_com_sono; }
  portEXIT_CRITICAL(&s_med_mux);
  return true;
}

// O nosso cliente: so para saber que ha um aparelho e o que ele e (a
// velocidade, o nome). Nao reclama interface nenhuma - o driver MSC e quem usa.
static void cliente_evento(const usb_host_client_event_msg_t* m, void*)
{
  if (m->event == USB_HOST_CLIENT_EVENT_NEW_DEV) { enfileirar(EV_APARELHO, m->new_dev.address, nullptr); }
  else if (m->event == USB_HOST_CLIENT_EVENT_DEV_GONE) { enfileirar(EV_APARELHO_FORA, 0, m->dev_gone.dev_hdl); }
}

static void msc_evento(const msc_host_event_t* e, void*)
{
  if (e->event == msc_host_event_t::MSC_DEVICE_CONNECTED) { enfileirar(EV_DISCO, e->device.address, nullptr); }
  else if (e->event == msc_host_event_t::MSC_DEVICE_DISCONNECTED) { enfileirar(EV_DISCO_FORA, 0, e->device.handle); }
}

// ---------------------------------------------------------------------------
// A PORTA SEM SONO DURANTE A ENUMERACAO (ADR-002 fase 2, U2)
// ---------------------------------------------------------------------------
// No sono leve o controlador para de mandar o SOF a cada milissegundo e um
// aparelho no meio da enumeracao desiste. O IDF 5.5.5 nao avisa quando algo e
// espetado (o evento de conexao fica dentro de components/usb/hub.c), entao a
// porta segura o sono por PORTA_PRAZO_MS a partir de quando um aparelho PODE
// chegar: os 5V voltaram, ou um aparelho saiu com os 5V ligados. O aparelho
// que chega (aparelho_chegou) assume com o "USB-A" dele e a porta solta.
// So a tarefa "usb" mexe aqui; os outros pedem por evento.
// 10 s: medido ate 8,5 s do 5V ao aparelho (ADR-002 fase 2, S2).
#define PORTA_PRAZO_MS  10000
static const char* const PORTA_QUEM = "USB-A porta";
static esp_timer_handle_t s_porta_prazo = nullptr;
static bool               s_porta_segura = false;   // so a tarefa "usb"

// O CORTE DOS 5V NO REPOUSO. So a tarefa "usb" corta: ela atende um evento por
// vez, entao o corte nunca cai no meio de aparelho_chegou/disco_chegou. Chamada
// pelo evento EV_REPOUSO e de novo quando a porta solta ou o aparelho/disco sai
// (o corte adiado). Fora do repouso nao faz nada.
static void corte_tentar(void)
{
  if (!s_corte_trava) { return; }
  xSemaphoreTake(s_corte_trava, portMAX_DELAY);
  if (!s_repouso.load() || s_cortado.load() || !ajustes_usb_a() || s_refs.load() > 0
      || s_ligado_no_repouso || s_serial_usar.load()) {   // o Mesh na serial: o C6L tem que ficar vivo
    xSemaphoreGive(s_corte_trava);
    return;
  }
  if (s_porta_segura) {   // um aparelho pode estar enumerando: adia, a porta avisa ao soltar
    MED_SOMAR(corte_adiado);
    xSemaphoreGive(s_corte_trava);
    return;
  }
  // Um aparelho que NAO e disco (um fone, um celular) provavelmente esta
  // carregando pelo conector: esse fica com energia.
  s_trava.travar();
  const bool carregando = s_est.aparelho && !s_est.disco;
  s_trava.destravar();
  if (carregando) {
    xSemaphoreGive(s_corte_trava);
    return;
  }
  s_cortado = true;
  tab5_cx_usb("corte: cortando");   // caixa-preta (ADR-004)
  tab5_power_usb_a(false);
  tab5_cx_usb("corte: feito");
  ESP_LOGI(TAG, "repouso: 5V do USB-A cortados (ninguem usando) - o que for espetado agora so aparece ao acender a tela");
  xSemaphoreGive(s_corte_trava);
}

// Na tarefa "usb": segura (ou estende o prazo).
static void porta_segurar(void)
{
  if (!s_porta_prazo) { return; }
  if (!s_porta_segura) {
    s_porta_segura = true;
    sistema_recurso(RECURSO_USB_HOST, PORTA_QUEM, true);
    MED_SOMAR(porta_segurou);
  }
  esp_timer_stop(s_porta_prazo);   // nao estava armado: devolve erro, e esta tudo bem
  esp_timer_start_once(s_porta_prazo, (uint64_t)PORTA_PRAZO_MS * 1000);
}

// Na tarefa "usb": solta. 'venceu' = o prazo acabou sem aparelho chegar.
static void porta_soltar(bool venceu)
{
  if (s_porta_prazo) { esp_timer_stop(s_porta_prazo); }
  if (!s_porta_segura) { return; }
  s_porta_segura = false;
  sistema_recurso(RECURSO_USB_HOST, PORTA_QUEM, false);
  if (venceu) {
    MED_SOMAR(porta_sem_aparelho);
    corte_tentar();   // o prazo acabou sem aparelho: o corte adiado pode seguir
  }
}

// O prazo venceu (tarefa do esp_timer): so avisa a tarefa "usb".
static void ao_prazo_da_porta(void*)
{
  // Fila cheia: tenta de novo em 100 ms - o prazo nunca pode se perder (o sono leve ficaria preso).
  if (!enfileirar(EV_PORTA_PRAZO, 0, nullptr) && s_porta_prazo) {
    esp_timer_start_once(s_porta_prazo, 100 * 1000);
  }
}

// OS 5V DO CONECTOR VOLTARAM (boot, 'usb ligar', acordar do repouso): daqui
// a pouco um aparelho que esteja la comeca a enumerar. Marca o instante.
static void ao_5v_ligar(void)
{
  s_5v_us = esp_timer_get_time();
  MED_SOMAR(ligou_5v);
  // A pilha ainda nao subiu (boot com o ajuste desligado): nao ha quem atenda.
  if (s_subiu.load() && s_fila) { enfileirar(EV_PORTA_VIGIAR, 0, nullptr); }
}

// ---------------------------------------------------------------------------
// A SERIAL (classe CDC-ACM) - o C6L do Mesh
// ---------------------------------------------------------------------------
// MSC e CDC convivem no mesmo host sem se atropelar: cada driver de classe tem o
// seu cliente da USB Host Library e so toma o aparelho que pedir. O MSC so
// reage a aparelho com interface de disco; o CDC so abre quando a tarefa "usb"
// manda (serial_abrir), e so para um aparelho que parece serial (aparelho_e_serial).
// Um aparelho que e os dois (composto) nao e tratado: so um dos caminhos o toma.

// Roda na tarefa do driver CDC: so guarda o que chegou. true = consumido.
static bool serial_dados(const uint8_t* d, size_t n, void*)
{
  if (s_serial_rx) { xStreamBufferSend(s_serial_rx, d, n, 0); }   // cheio: o excesso se perde (quem le demorou)
  return true;
}

// Roda na tarefa do driver CDC: o aparelho saiu. Quem fecha e a tarefa "usb".
static void serial_evento(const cdc_acm_host_dev_event_data_t* e, void*)
{
  if (e->type == CDC_ACM_HOST_DEVICE_DISCONNECTED) {
    s_serial_ok = false;   // ja nao ha para quem escrever
    enfileirar(EV_SERIAL_FORA, 0, nullptr);
  }
}

// O aparelho aberto (s_aparelho) e uma serial? A Espressif (o USB Serial/JTAG
// do C6L, VID 0x303A) ou qualquer um com interface de comunicacao CDC.
static bool aparelho_e_serial(void)
{
  const usb_device_desc_t* dd = nullptr;
  if (usb_host_get_device_descriptor(s_aparelho, &dd) == ESP_OK && dd && dd->idVendor == 0x303A) { return true; }
  const usb_config_desc_t* cfg = nullptr;
  if (usb_host_get_active_config_descriptor(s_aparelho, &cfg) != ESP_OK || !cfg) { return false; }
  for (uint8_t i = 0; i < cfg->bNumInterfaces; ++i) {
    const usb_intf_desc_t* in = usb_parse_interface_descriptor(cfg, i, 0, nullptr);
    if (in && in->bInterfaceClass == USB_CLASS_COMM) { return true; }
  }
  return false;
}

static void serial_abrir(uint8_t endereco)
{
  if (!s_cdc_instalado || s_serial_ok.load()) { return; }
  xStreamBufferReset(s_serial_rx);   // nada de um aparelho anterior
  cdc_acm_host_open_config_t oc = { };
  oc.vid = CDC_HOST_ANY_VID;
  oc.pid = CDC_HOST_ANY_PID;
  oc.interface_idx = 0;
  oc.dev_addr = endereco;
  oc.connection_timeout_ms = 1000;   // o aparelho ja esta enumerado: so confirma
  oc.out_buffer_size = 512;          // escritas maiores o driver parte sozinho
  oc.in_buffer_size = 0;             // 0 = o tamanho do pacote do endpoint
  oc.event_cb = serial_evento;
  oc.data_cb = serial_dados;
  // NADA DE set_line_coding NEM DE DTR/RTS: o CDC do USB Serial/JTAG ignora a
  // velocidade, e nele a combinacao DTR/RTS reseta o chip ou o poe em modo de gravacao.
  cdc_acm_dev_hdl_t h = nullptr;
  const esp_err_t r = cdc_acm_host_open(&oc, &h);
  if (r != ESP_OK) {
    anotar_erro("a serial USB nao abriu (%s)", esp_err_to_name(r));
    ESP_LOGW(TAG, "cdc_acm_host_open: %s", esp_err_to_name(r));
    return;
  }
  s_serial_trava.travar();
  s_cdc = h;
  s_serial_trava.destravar();
  s_serial_ok = true;
  ESP_LOGI(TAG, "serial USB aberta");
}

// Na tarefa "usb". Idempotente (o aviso do driver e a saida do aparelho podem as duas chegar).
static void serial_fechar(void)
{
  s_serial_ok = false;
  s_serial_trava.travar();   // espera um envio em andamento
  cdc_acm_dev_hdl_t h = s_cdc;
  s_cdc = nullptr;
  s_serial_trava.destravar();
  if (!h) { return; }
  const esp_err_t r = cdc_acm_host_close(h);
  if (r != ESP_OK) { ESP_LOGW(TAG, "cdc_acm_host_close: %s", esp_err_to_name(r)); }
  ESP_LOGI(TAG, "serial USB fechada");
}

// ---------------------------------------------------------------------------
// O APARELHO (qualquer um)
// ---------------------------------------------------------------------------
static void aparelho_chegou(uint8_t endereco)
{
  MED_SOMAR(aparelhos);
  if (s_aparelho) {
    // Sem hub so cabe um. Se isto contar com a porta vazia, um DEV_GONE se
    // perdeu e nenhum aparelho sera aberto ate reiniciar (ver 'usb medidas').
    MED_SOMAR(aparelho_ocupado);
    ESP_LOGW(TAG, "aparelho novo ignorado: o anterior ainda esta aberto");
    return;
  }
  if (usb_host_device_open(s_cliente, endereco, &s_aparelho) != ESP_OK) {
    s_aparelho = nullptr;
    MED_SOMAR(abrir_falhou);
    anotar_erro("um aparelho foi visto e nao abriu%s", "");
    return;
  }
  med_tempo(ms_desde_5v(), &s_med.ate_aparelho_ms, &s_med.ate_aparelho_maior_ms);
  usb_device_info_t info = { };
  const usb_device_desc_t* desc = nullptr;
  usb_host_device_info(s_aparelho, &info);
  usb_host_get_device_descriptor(s_aparelho, &desc);
  s_trava.travar();
  s_est.aparelho = true;
  ++s_est.conexoes;
  s_est.velocidade = (uint8_t)info.speed;
  s_est.vid = desc ? desc->idVendor : 0;
  s_est.pid = desc ? desc->idProduct : 0;
  s_est.classe = desc ? desc->bDeviceClass : 0;
  s_est.produto[0] = '\0';
  if (info.str_desc_product) {
    const usb_str_desc_t* d = info.str_desc_product;
    utf8_de_utf16(d->wData, (d->bLength - 2) / 2, s_est.produto, sizeof(s_est.produto));
  }
  s_est.erro[0] = '\0';
  s_trava.destravar();
  // Com um aparelho no conector, o barramento nao pode dormir: no sono leve o
  // controlador para de mandar o "estou aqui" a cada milissegundo e o
  // aparelho se desliga sozinho.
  sistema_recurso(RECURSO_USB_HOST, "USB-A", true);
  porta_soltar(false);   // o aparelho chegou: o "USB-A" dele segura daqui em diante
  static const char* const VEL[] = { "baixa (1,5 Mb/s)", "cheia (12 Mb/s)", "ALTA (480 Mb/s)" };
  ESP_LOGI(TAG, "aparelho %04x:%04x '%s', velocidade %s", s_est.vid, s_est.pid, s_est.produto,
           info.speed <= USB_SPEED_HIGH ? VEL[info.speed] : "?");
  if (aparelho_e_serial()) { serial_abrir(endereco); }   // senao e disco (ou outro): o caminho do MSC
}

static void aparelho_saiu(usb_device_handle_t h)
{
  MED_SOMAR(saidas);
  if (h && h == s_aparelho) {
    usb_host_device_close(s_cliente, s_aparelho);
    s_aparelho = nullptr;
  }
  s_trava.travar();
  s_est.aparelho = false;
  s_trava.destravar();
  sistema_recurso(RECURSO_USB_HOST, "USB-A", false);
  // Saiu com os 5V ligados: pode ser um pendrive que piscou ou foi re-espetado
  // - a proxima enumeracao nao pode pegar o sono leve. (5V cortados: nada vem.)
  if (!s_cortado.load()) { porta_segurar(); }
  tab5_cx_usb("aparelho saiu");   // caixa-preta (ADR-004)
  ESP_LOGI(TAG, "aparelho saiu");
}

// ---------------------------------------------------------------------------
// O DISCO (classe MSC)
// ---------------------------------------------------------------------------
static void avisar_barra(notif_nivel_t nivel, const char* resumo)
{
  if (s_notif < 0) {
    // Tocar no aviso abre o Arquivos: e la que o pendrive aparece inteiro
    // (as musicas dele continuam na Musica, na lista de Pastas).
    s_notif = notif_registrar("USB-A");
    if (s_notif >= 0) { notif_associar_app(s_notif, "Arquivos"); }
  }
  if (s_notif < 0) { return; }
  if (resumo) { notif_publicar(s_notif, 1, nivel, resumo); }
  else        { notif_limpar(s_notif); }
}

static void disco_chegou(uint8_t endereco)
{
  MED_SOMAR(discos);
  if (s_disco) {
    MED_SOMAR(disco_ocupado);
    ESP_LOGW(TAG, "disco novo ignorado: o anterior ainda esta instalado");
    return;
  }
  esp_err_t r = msc_host_install_device(endereco, &s_disco);
  if (r != ESP_OK) {
    s_disco = nullptr;
    portENTER_CRITICAL(&s_med_mux);
    ++s_med.instalar_falhou;
    s_med.instalar_erro = (int32_t)r;
    portEXIT_CRITICAL(&s_med_mux);
    anotar_erro("o disco nao respondeu (%s)", esp_err_to_name(r));
    ESP_LOGW(TAG, "msc_host_install_device: %s", esp_err_to_name(r));
    return;
  }
  msc_host_device_info_t info = { };
  msc_host_get_device_info(s_disco, &info);
  char produto[40];
  utf8_de_wchar(info.iProduct, MSC_STR_DESC_SIZE, produto, sizeof(produto));

  // A TABELA DE DRIVES TRAVADA (ADR-002 U3): o drive escolhido aqui e o MESMO
  // que o msc_host_vfs_register usa por dentro (o mesmo calculo, e ninguem mais
  // registra no meio). E dele que vem o rotulo e o s_pdrv.
  esp_vfs_fat_mount_config_t mc = VFS_FAT_MOUNT_DEFAULT_CONFIG();
  mc.max_files = 8;
  BYTE pdrv = 0xFF;
  tab5_fat_drives_travar("pendrive");
  if (ff_diskio_get_drive(&pdrv) == ESP_OK) {
    r = msc_host_vfs_register(s_disco, TAB5_USB_RAIZ, &mc, &s_vfs);
  } else {
    r = ESP_ERR_NO_MEM;   // todos os drives ocupados (CONFIG_FATFS_VOLUME_COUNT)
    MED_SOMAR(sem_vaga_drive);
  }
  tab5_fat_drives_soltar();
  if (r != ESP_OK) { pdrv = 0xFF; }

  s_trava.travar();
  s_est.disco = true;
  s_est.setores = info.sector_count;
  s_est.setor_bytes = info.sector_size;
  s_est.montado = (r == ESP_OK);
  if (r != ESP_OK) {
    // NTFS (formatado no Windows), APFS/HFS+ (no Mac), ou FAT com tabela de
    // particoes GPT (o padrao do Utilitario de Disco) - o FatFs le MBR.
    snprintf(s_est.erro, sizeof(s_est.erro), "nao montou (%s) - formate em FAT32 ou exFAT, MBR", esp_err_to_name(r));
  }
  s_trava.destravar();
  if (r == ESP_OK) {
    med_tempo(ms_desde_5v(), &s_med.ate_montar_ms, &s_med.ate_montar_maior_ms);
    MED_SOMAR(montou);
  } else {
    portENTER_CRITICAL(&s_med_mux);
    ++s_med.montar_falhou;
    s_med.montar_erro = (int32_t)r;
    portEXIT_CRITICAL(&s_med_mux);
  }

  if (r != ESP_OK) {
    s_vfs = nullptr;
    ESP_LOGW(TAG, "o pendrive '%s' nao montou: %s (NTFS, Mac, ou particao GPT?)", produto, esp_err_to_name(r));
    avisar_barra(NOTIF_ATENCAO, "Pendrive não lido: use FAT32/exFAT");
    return;
  }

  char rotulo[40] = "";
  if (pdrv != 0xFF) {
    const char drv[3] = { (char)('0' + pdrv), ':', 0 };
    if (f_getlabel(drv, rotulo, nullptr) != FR_OK) { rotulo[0] = '\0'; }
  }
  s_trava.travar();
  snprintf(s_nome, sizeof(s_nome), "%s", rotulo[0] ? rotulo : (produto[0] ? produto : "Pendrive"));
  s_pdrv = (pdrv != 0xFF) ? (int)pdrv : -1;
  s_trava.destravar();
  s_presente = true;
  const uint64_t mb = (uint64_t)info.sector_count * info.sector_size / (1024 * 1024);
  ESP_LOGI(TAG, "pendrive '%s' montado em " TAB5_USB_RAIZ " (%llu MB)", s_nome, (unsigned long long)mb);
  char resumo[NOTIF_RESUMO];
  snprintf(resumo, sizeof(resumo), "Pendrive %s", s_nome);
  avisar_barra(NOTIF_ESTADO, resumo);
  tab5_volumes_mudou();
}

static void disco_saiu(void)
{
  if (!s_disco) { return; }
  tab5_cx_usb("desmontando");   // caixa-preta (ADR-004)
  const bool estava = s_presente.exchange(false);
  if (estava) { tab5_volumes_mudou(); }   // quem le ve tab5_volume_disponivel() = false
  // Espera quem estava lendo soltar. Passou do prazo: desmonta assim mesmo
  // (o aparelho ja nao existe - a leitura de quem insistir so da erro).
  int esperou = 0;
  while (s_refs.load() > 0 && esperou < SAIDA_ESPERA_MS) { vTaskDelay(pdMS_TO_TICKS(20)); esperou += 20; }
  if (s_refs.load() > 0) {
    // Quem nao soltou ganha erro na proxima leitura e solta (ele confere
    // tab5_usb_presente). A contagem NAO e zerada a forca: zerada, o soltar
    // atrasado dele descontaria a referencia de quem segura o PROXIMO pendrive.
    ESP_LOGW(TAG, "%d ainda segurando o pendrive: desmontando assim mesmo", s_refs.load());
  }
  if (s_vfs) {
    tab5_fat_drives_travar("pendrive");
    msc_host_vfs_unregister(s_vfs);   // tira o drive da tabela
    tab5_fat_drives_soltar();
    s_vfs = nullptr;
  }
  s_trava.travar();
  s_pdrv = -1;
  s_trava.destravar();
  const esp_err_t r = msc_host_uninstall_device(s_disco);
  if (r != ESP_OK) { ESP_LOGW(TAG, "msc_host_uninstall_device: %s", esp_err_to_name(r)); }
  s_disco = nullptr;
  s_trava.travar();
  s_est.disco = s_est.montado = s_est.ejetado = false;
  s_est.setores = s_est.setor_bytes = 0;
  s_nome[0] = '\0';
  s_trava.destravar();
  avisar_barra(NOTIF_INFO, nullptr);
  tab5_cx_usb("desmontado");
  ESP_LOGI(TAG, "pendrive desmontado");
}

// Na tarefa "usb". O mesmo caminho da saida (disco_saiu), parando antes de
// desinstalar o aparelho: ele continua plugado, so sem /usb.
static tab5_usb_ejetar_t disco_ejetar(uint32_t espera_ms)
{
  if (!s_disco || !s_vfs || !s_presente.load()) { return USB_EJETAR_SEM_PENDRIVE; }
  s_presente = false;
  tab5_volumes_mudou();   // quem le ve tab5_volume_disponivel() = false e solta
  uint32_t esperou = 0;
  while (s_refs.load() > 0 && esperou < espera_ms) { vTaskDelay(pdMS_TO_TICKS(20)); esperou += 20; }
  if (s_refs.load() > 0) {
    // Ao contrario da saida, aqui o pendrive ainda existe: quem segura (uma
    // copia, a musica) continua, e o pedido de ejetar e que desiste.
    ESP_LOGW(TAG, "ejetar: %d ainda segurando o pendrive - continua montado", s_refs.load());
    s_presente = true;
    tab5_volumes_mudou();
    return USB_EJETAR_EM_USO;
  }
  // Desmontar fecha o volume do FatFs: o que estava em cache (FAT, diretorio)
  // vai para o pendrive aqui.
  tab5_fat_drives_travar("pendrive");
  msc_host_vfs_unregister(s_vfs);
  tab5_fat_drives_soltar();
  s_vfs = nullptr;
  s_trava.travar();
  s_pdrv = -1;
  s_est.montado = false;
  s_est.ejetado = true;
  s_nome[0] = '\0';
  s_trava.destravar();
  avisar_barra(NOTIF_INFO, "Pode tirar o pendrive");
  ESP_LOGI(TAG, "pendrive ejetado: pode tirar");
  return USB_EJETADO;
}

// ---------------------------------------------------------------------------
// AS TAREFAS
// ---------------------------------------------------------------------------
static void tarefa_lib(void*)
{
  for (;;) {
    uint32_t f = 0;
    usb_host_lib_handle_events(portMAX_DELAY, &f);
    if (f & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) { usb_host_device_free_all(); }
  }
}

static void tarefa_msc(void*)
{
  for (;;) { msc_host_handle_events(portMAX_DELAY); }
}

static void tarefa_usb(void*)
{
  for (;;) {
    usb_host_client_handle_events(s_cliente, portMAX_DELAY);
    ev_t ev;
    while (xQueueReceive(s_fila, &ev, 0) == pdTRUE) {
      switch (ev.tipo) {
        case EV_APARELHO:      aparelho_chegou(ev.endereco); break;
        case EV_APARELHO_FORA: aparelho_saiu((usb_device_handle_t)ev.handle); corte_tentar(); break;
        case EV_DISCO:         disco_chegou(ev.endereco); corte_tentar(); break;
        case EV_DISCO_FORA:    if (ev.handle == s_disco) { disco_saiu(); } corte_tentar(); break;
        case EV_PORTA_VIGIAR:  if (!s_aparelho) { porta_segurar(); } break;
        case EV_PORTA_PRAZO:   porta_soltar(true); break;
        case EV_REPOUSO:       corte_tentar(); break;
        case EV_SERIAL_FORA:   serial_fechar(); corte_tentar(); break;
        case EV_EJETAR:
          s_ejetar_res = disco_ejetar(s_ejetar_espera_ms);
          xSemaphoreGive(s_ejetar_fim);
          break;
      }
    }
  }
}

static bool criar(TaskFunction_t fn, const char* nome, uint32_t pilha, UBaseType_t prio)
{
  if (xTaskCreatePinnedToCoreWithCaps(fn, nome, pilha, nullptr, prio, nullptr, tskNO_AFFINITY,
                                      MALLOC_CAP_SPIRAM) == pdPASS) { return true; }
  ESP_LOGE(TAG, "a tarefa %s nao subiu", nome);
  return false;
}

// A pilha USB inteira. Uma vez por boot: desligar o ajuste so corta os 5V.
static void subir(void)
{
  if (s_subiu.exchange(true)) { return; }
  tab5_usb_medidas_zerar();   // antes de qualquer evento: os "-1" do boot
  s_fila = xQueueCreate(12, sizeof(ev_t));   // 12: com os dois eventos da porta
  const esp_timer_create_args_t pa = { .callback = ao_prazo_da_porta, .arg = nullptr,
                                       .dispatch_method = ESP_TIMER_TASK, .name = "usb_porta",
                                       .skip_unhandled_events = true };
  if (esp_timer_create(&pa, &s_porta_prazo) != ESP_OK) { s_porta_prazo = nullptr; }
  s_corte_trava = xSemaphoreCreateMutex();
  s_ejetar_vez = xSemaphoreCreateMutex();
  s_ejetar_fim = xSemaphoreCreateBinary();
  s_serial_rx = xStreamBufferCreateWithCaps(SERIAL_RX_BYTES, 1, MALLOC_CAP_SPIRAM);
  // O que a pilha USB reclama (enumeracao, porta, driver de disco) vai para o
  // log em WARN - e daqui que se sabe por que um aparelho nao enumerou.
  static const char* const TAGS_USB[] = { "USB HOST", "HUB", "ENUM", "USBH", "HCD DWC", "usb_phy",
                                          "USB_MSC", "USB_MSC_SCSI", "MSC VFS", "diskio_usb", "CDC-ACM" };
  for (const char* t : TAGS_USB) { esp_log_level_set(t, ESP_LOG_WARN); }
  usb_host_config_t hc = { };
  hc.intr_flags = ESP_INTR_FLAG_LOWMED;
  hc.peripheral_map = 0;   // o padrao no P4 e o controlador de ALTA velocidade - o do USB-A
  hc.enum_filter_cb = filtro_enumeracao;   // so conta (ver filtro_enumeracao)
  esp_err_t r = usb_host_install(&hc);
  if (r != ESP_OK) {
    anotar_erro("a pilha USB nao subiu (%s)", esp_err_to_name(r));
    ESP_LOGE(TAG, "usb_host_install: %s", esp_err_to_name(r));
    return;
  }
  // OS CLIENTES ANTES DA TAREFA DA BIBLIOTECA: e ela que enumera o que ja
  // esta no conector (os 5V nascem ligados no boot). Um cliente registrado
  // depois nao fica sabendo de um aparelho que ja estava la.
  usb_host_client_config_t cc = { };
  cc.is_synchronous = false;
  cc.max_num_event_msg = 5;
  cc.async.client_event_callback = cliente_evento;
  cc.async.callback_arg = nullptr;
  r = usb_host_client_register(&cc, &s_cliente);
  msc_host_driver_config_t mc = { };
  mc.create_backround_task = false;   // a tarefa e nossa (pilha na PSRAM)
  mc.callback = msc_evento;
  if (r == ESP_OK) { r = msc_host_install(&mc); }
  if (r != ESP_OK) {
    anotar_erro("o driver de pendrive nao subiu (%s)", esp_err_to_name(r));
    ESP_LOGE(TAG, "cliente/msc_host_install: %s", esp_err_to_name(r));
    return;
  }
  // O driver da serial (C6L): tarefa propria "USB-CDC" do driver, pilha na RAM
  // interna (o driver a cria). Se nao subir o pendrive segue funcionando.
  cdc_acm_host_driver_config_t cdc = { };
  cdc.driver_task_stack_size = 4096;
  cdc.driver_task_priority = 5;
  cdc.xCoreID = tskNO_AFFINITY;
  cdc.new_dev_cb = nullptr;   // quem decide abrir e a tarefa "usb" (aparelho_chegou)
  s_cdc_instalado = s_serial_rx && cdc_acm_host_install(&cdc) == ESP_OK;
  if (!s_cdc_instalado) {
    anotar_erro("o driver de serial USB nao subiu%s", "");
    ESP_LOGE(TAG, "cdc_acm_host_install falhou: sem o C6L na USB-A");
  }
  // Prioridades: acima do "cartao" (2) e de quem le arquivo (os fundos, 1) -
  // a leitura do pendrive termina na "usb_msc"; abaixo da interface (4), a
  // de montar.
  if (!criar(tarefa_usb, "usb", 4096, 3) || !criar(tarefa_msc, "usb_msc", 4096, 5)
      || !criar(tarefa_lib, "usb_lib", 3072, 5)) { return; }
  s_trava.travar();
  s_est.ligado = true;
  s_trava.destravar();
  ESP_LOGI(TAG, "USB-A pronto (host de alta velocidade)");
}

// ---------------------------------------------------------------------------
// A API
// ---------------------------------------------------------------------------
void tab5_usb_iniciar(void)
{
  if (!ajustes_usb_a()) { ESP_LOGI(TAG, "USB-A desligado nos ajustes"); return; }
  subir();
  if (s_subiu.load()) { ao_5v_ligar(); }   // no boot os 5V nascem ligados (perfil de energia)
}

void tab5_usb_ligar(bool ligar)
{
  if (ligar != ajustes_usb_a()) { ajustes_definir_usb_a(ligar); }
  if (ligar) { subir(); }
  s_trava.travar();
  s_est.ligado = ligar && s_subiu.load();
  s_trava.destravar();
  // OS 5V AGORA, NA MESMA FILA DO CORTE. Pelo perfil nao dava: com a tela
  // apagada ele so vale ao acordar, e mesmo aplicado nao religa um 5V que o
  // repouso cortou (s_cortado). Ordem: s_corte_trava -> s_vez (dentro de tab5_trilho).
  if (s_corte_trava) { xSemaphoreTake(s_corte_trava, portMAX_DELAY); }
  s_cortado = false;                                // o ajuste manda de novo na porta
  s_ligado_no_repouso = ligar && s_repouso.load();  // tela apagada: vale ate acordar
  tab5_cx_usb(ligar ? "religando 5V (ajuste)" : "cortando 5V (ajuste)");   // caixa-preta (ADR-004)
  tab5_power_usb_a(ligar);
  tab5_cx_usb("5V (ajuste) feito");
  if (s_corte_trava) { xSemaphoreGive(s_corte_trava); }
  sistema_perfil_mudou();   // acordado, o perfil so confirma o mesmo valor (kernel/core.cpp)
  if (ligar && s_subiu.load()) { ao_5v_ligar(); }
}

bool tab5_usb_montar(void)
{
  if (!s_presente.load()) { return false; }
  ++s_refs;
  if (!s_presente.load()) { --s_refs; return false; }   // saiu no meio
  return true;
}

void tab5_usb_desmontar(void)
{
  // Desconta so se ha o que descontar - de uma vez (dois soltando juntos nao
  // levam a contagem abaixo de zero).
  int n = s_refs.load();
  while (n > 0 && !s_refs.compare_exchange_weak(n, n - 1)) { }
}

bool tab5_usb_presente(void) { return s_presente.load(); }

tab5_usb_ejetar_t tab5_usb_ejetar(uint32_t espera_ms)
{
  if (!s_subiu.load() || !s_ejetar_vez || !s_presente.load()) { return USB_EJETAR_SEM_PENDRIVE; }
  xSemaphoreTake(s_ejetar_vez, portMAX_DELAY);
  xSemaphoreTake(s_ejetar_fim, 0);   // nenhuma resposta velha
  s_ejetar_espera_ms = espera_ms;
  s_ejetar_res = USB_EJETAR_SEM_PENDRIVE;
  enfileirar(EV_EJETAR, 0, nullptr);
  // A tarefa "usb" pode estar no meio de uma saida (ate 3 s) antes de chegar
  // ao pedido: o prazo cobre as duas esperas.
  if (xSemaphoreTake(s_ejetar_fim, pdMS_TO_TICKS(espera_ms + SAIDA_ESPERA_MS + 2000)) != pdTRUE) {
    ESP_LOGW(TAG, "ejetar: a tarefa usb nao respondeu");
  }
  const tab5_usb_ejetar_t r = s_ejetar_res;
  xSemaphoreGive(s_ejetar_vez);
  return r;
}

bool tab5_usb_cortado(void) { return s_cortado.load(); }

// O corte e feito pela tarefa "usb" (corte_tentar): aqui so se avisa que a tela
// apagou. Se a porta esta reconhecendo um aparelho, o corte e adiado e refeito
// quando ela solta. Acender a tela cancela o pedido e religa o que estava cortado.
void tab5_usb_repouso(bool repouso)
{
  if (repouso) {
    // A pilha ainda nao subiu: nao ha tarefa para cortar.
    if (!s_corte_trava || !s_subiu.load() || !s_fila) { return; }
    s_repouso = true;
    enfileirar(EV_REPOUSO, 0, nullptr);
    return;
  }
  if (!s_corte_trava) {   // sem a trava (pilha nao subiu): o jeito antigo
    if (s_cortado.exchange(false) && ajustes_usb_a()) {
      tab5_cx_usb("religando 5V");   // caixa-preta (ADR-004)
      tab5_power_usb_a(true);
      tab5_cx_usb("5V religados");
      ao_5v_ligar();
    }
    return;
  }
  xSemaphoreTake(s_corte_trava, portMAX_DELAY);
  s_repouso = false;
  s_ligado_no_repouso = false;   // acordou: o proximo repouso volta a cortar
  if (s_cortado.exchange(false) && ajustes_usb_a()) {
    tab5_cx_usb("religando 5V");   // caixa-preta (ADR-004)
    tab5_power_usb_a(true);
    tab5_cx_usb("5V religados");
    ao_5v_ligar();   // so enfileira: nao pega s_corte_trava
  }
  xSemaphoreGive(s_corte_trava);
}

bool tab5_usb_serial_presente(void) { return s_serial_ok.load(); }

size_t tab5_usb_serial_ler(uint8_t* buf, size_t max, uint32_t espera_ms)
{
  if (!s_serial_rx) { return 0; }
  return xStreamBufferReceive(s_serial_rx, buf, max, pdMS_TO_TICKS(espera_ms));
}

bool tab5_usb_serial_escrever(const uint8_t* d, size_t n)
{
  if (!n || !s_serial_ok.load()) { return false; }
  s_serial_trava.travar();   // o fechar espera esta escrita
  const bool ok = s_cdc && cdc_acm_host_data_tx_blocking(s_cdc, d, n, SERIAL_TX_MS) == ESP_OK;
  s_serial_trava.destravar();
  return ok;
}

void tab5_usb_serial_usar(bool usar)
{
  s_serial_usar = usar;
  // Largou: o corte dos 5V que ficou esperando (tela apagada) pode seguir.
  if (!usar && s_repouso.load() && s_fila) { enfileirar(EV_REPOUSO, 0, nullptr); }
}

void tab5_usb_nome(char* out, size_t tam)
{
  if (!tam) { return; }
  s_trava.travar();
  snprintf(out, tam, "%s", s_presente.load() ? s_nome : "");
  s_trava.destravar();
}

int tab5_usb_drive(void)
{
  s_trava.travar();
  const int d = s_presente.load() ? s_pdrv : -1;
  s_trava.destravar();
  return d;
}

bool tab5_usb_espaco(uint64_t* total, uint64_t* livre)
{
  if (!tab5_usb_montar()) { return false; }
  const bool ok = esp_vfs_fat_info(TAB5_USB_RAIZ, total, livre) == ESP_OK;
  tab5_usb_desmontar();
  return ok;
}

void tab5_usb_estado(tab5_usb_estado_t* out)
{
  s_trava.travar();
  *out = s_est;
  s_trava.destravar();
  out->refs = s_refs.load();
}

void tab5_usb_medidas(tab5_usb_medidas_t* out)
{
  if (!out) { return; }
  portENTER_CRITICAL(&s_med_mux);
  *out = s_med;
  const int64_t desde = s_med_desde_us;
  portEXIT_CRITICAL(&s_med_mux);
  out->janela_ms = (uint32_t)((esp_timer_get_time() - desde) / 1000);
}

void tab5_usb_medidas_zerar(void)
{
  const int64_t agora = esp_timer_get_time();
  portENTER_CRITICAL(&s_med_mux);
  s_med = { };
  s_med.ate_aparelho_ms = s_med.ate_aparelho_maior_ms = -1;
  s_med.ate_montar_ms = s_med.ate_montar_maior_ms = -1;
  s_med_desde_us = agora;
  portEXIT_CRITICAL(&s_med_mux);
}
