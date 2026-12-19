#include "tab5_wifi.hpp"
#include "tab5_traduzivel.h"
#include "tab5_donos.hpp"
#include "tab5_c6_enlace.hpp"   // o gerente do enlace: sobe o esp_hosted a pedido

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "lwip/dns.h"
#include "lwip/tcpip.h"
#include "esp_event.h"
#include "esp_hosted.h"
#include "eh_host_feat_peer_data.h"
#include "eh_host_wifi.h"   // keep/drop do estado do app e check_cp_link (mudanca 7 do esp_hosted)
#include "tab5_c6.h"
#include "mbedtls/aes.h"
#include "mbedtls/sha256.h"
#include "esp_mac.h"
#include <unistd.h>
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_memory_utils.h"   // esp_ptr_external_ram
#include "nvs.h"

#include "tab5_power.hpp"
#include "tab5_sd.hpp"
#include "tab5_mem_marco.hpp"   // tab5_mem_marco
#include "tab5_batida.hpp"   // os prazos do repouso acordam juntos (T1)
#include <atomic>

static const char *TAG = "wifi";

// Tempo entre devolver energia ao C6 e falar com ele. O C6 tem que executar o
// proprio bootloader e subir o firmware esp_hosted antes de responder no SDIO.
// Falar cedo demais devolve o mesmo 0x108 (ESP_ERR_TIMEOUT) que a gente viu
// quando o trilho estava desligado - e o erro NAO diz "espere mais", diz so
// timeout, entao e um chute caro de diagnosticar. 600ms tem folga; se um dia
// aparecer falha intermitente ao ligar, este numero e o primeiro suspeito.
#define ESPERA_BOOT_C6_MS   600

// Tentativas de associacao antes de desistir e mostrar FALHOU. Sem limite, um
// SSID errado faria o C6 varrer o espectro para sempre - o pior consumo
// possivel, justamente no aparelho onde autonomia e o problema.
#define MAX_TENTATIVAS      5

enum comando_t { CMD_LIGAR, CMD_DESLIGAR, CMD_SO_RADIO, CMD_ROTEADOR, CMD_ECONOMIA, CMD_PILHA, CMD_PROCURAR, CMD_TROCAR, CMD_RECONECTAR, CMD_ENLACE_CAIU, CMD_ENLACE_VOLTOU, CMD_CONECTAR };

static QueueHandle_t s_fila     = nullptr;
static esp_netif_t*  s_netif    = nullptr;
static volatile bool s_pilha_de_pe = false;   // escrito pela tarefa do Wi-Fi, lido por outras
// Versao do firmware do C6, empacotada (maior<<16 | menor<<8 | correcao) + 1 bit
// de "conhecida" (bit 24). Lida de outra tarefa (tela Sobre): por isso atomica.
// Nao zera quando o enlace dorme (o C6 e o mesmo) - e so informacao.
static std::atomic<uint32_t> s_c6_versao{0};
static volatile bool s_c6_nosso    = false;   // o C6 respondeu ao peer_data: firmware nosso (ESP-NOW disponivel)   // esp_hosted + esp_wifi ja iniciados neste boot

static volatile tab5_wifi_estado_t s_estado = TAB5_WIFI_DESLIGADO;
static volatile int8_t s_rssi   = TAB5_WIFI_RSSI_DESCONHECIDO;
static std::atomic<int> s_tentativas = 0;   // tarefa do Wi-Fi e tarefa de eventos
// O USUARIO QUER WIFI. Liga em tab5_wifi_ligar/conectar e desliga SO em
// tab5_wifi_desligar (Ajustes, Radar) - a desistencia longe do roteador para o
// radio mas NAO mexe aqui. E o que separa "desligado de proposito" de "desistiu
// e deve voltar sozinho quando a rede aparecer" sem o HAL perguntar aos
// ajustes (camada de cima).
static volatile bool s_querer = false;

// RETOMADA: depois de desistir (FALHOU), procura de novo de tempos em tempos e
// conecta na conhecida que aparecer. Comeca em RETOMAR_MIN_MS e dobra ate
// RETOMAR_MAX_MS: voltar para casa reconecta em ~30 s, e longe de casa uma
// procura (~2 s de radio) a cada 5 min e o custo.
#define RETOMAR_MIN_MS   30000u
#define RETOMAR_MAX_MS  300000u
static uint32_t s_retomar_ms    = 0;   // proxima procura (0 = nao agendada)
static uint32_t s_retomar_passo = 0;
// O QUE A TAREFA DO WI-FI QUER DO RADIO AGORA - a unica coisa que a tarefa de
// eventos consulta para decidir se uma queda e falha e se o STA_START conecta.
// Os eventos chegam DEPOIS de quem os provocou; por isso e um estado que dura
// ate o proximo pedido, e nunca uma bandeira ligada so em volta de uma chamada.
//   PARADO    desligado de proposito (ou desistiu): queda nao reconecta
//   PROCURAR  varrendo: o STA_START nao conecta (a associacao abortaria o scan)
//   SO_RADIO  radio ligado SEM roteador - o ESP-NOW num canal que nao e o do
//             roteador (o radio so fica num canal por vez); nao reconecta
//   CONECTAR  quer a rede s_ssid: queda dela conta tentativa e reconecta
enum modo_t { MODO_PARADO, MODO_PROCURAR, MODO_SO_RADIO, MODO_CONECTAR };
static volatile modo_t s_modo = MODO_PARADO;
// O RADIO ESTA INICIADO (esp_wifi_start) - com ou sem roteador. E o que o
// ESP-NOW precisa, e NAO e o mesmo que o enlace: desligar o WiFi em Ajustes (ou
// a desistencia fora do alcance do roteador) para o radio com o C6 alimentado e o enlace de
// pe. Sem esta distincao o app ESP-NOW mostrava "no ar" com o radio parado.
static volatile bool s_radio_ativo = false;
static void (* volatile s_ao_subir)(void) = nullptr;   // ver tab5_wifi_ao_subir

// ECONOMIA DO RADIO - quem manda e o SISTEMA, por pedidos.
// Modem sleep (WIFI_PS_MIN_MODEM) e o padrao: o C6 desliga o receptor entre
// os beacons do roteador. Quem precisa do receptor ligado o tempo todo (o
// ESP-NOW conversando - frame chegando no cochilo se perde) PEDE, com o seu
// bit; o radio fica acordado enquanto houver ao menos um pedido. Ate aqui o
// servico ESP-NOW chamava esp_wifi_set_ps(WIFI_PS_NONE) direto, uma vez, e o
// radio nunca mais economizava - com ou sem alguem usando o ESP-NOW.
static volatile uint32_t s_acordado = 0;   // pedidos de "receptor sempre ligado"
static int s_ps_aplicado = -1;             // o ultimo WIFI_PS_* mandado ao C6 (-1 = nenhum)

// EM REPOUSO, ECONOMIA MAXIMA. Medido com 'energia ensaio' (2026-10-16): o
// Wi-Fi conectado em modem sleep minimo custava 28 mA dos 74 do repouso - 40%
// da bateria com a tela apagada. Com a tela apagada ninguem espera resposta na
// hora: WIFI_PS_MAX_MODEM acorda o C6 a cada LISTEN_INTERVAL beacons (~1 s) em
// vez de todo beacon, e o roteador guarda o que chegar nesse meio tempo (o
// MQTT do Mesh chega com ate ~1 s de atraso). Acordado volta ao minimo; um
// pedido de receptor ligado (ESP-NOW conversando, CSI, farejo) vence os dois.
#define LISTEN_INTERVAL 10
static bool s_ps_repouso = false;   // o repouso que aplicar_economia() viu por ultimo

// TELA ACESA: CAPACIDADE QUANDO HA TRAFEGO. O mesmo desenho dos celulares (o
// "power save dinamico"): com pacote passando, o rádio fica acordado (sem
// power save - menor latencia, maior vazao); TRAFEGO_SEGURA_MS sem pacote, volta
// ao modem sleep minimo (acorda a cada beacon). Quem conta e o transporte do
// esp_hosted (CONFIG_ESP_HOSTED_HOST_PKT_STATS: 7 contadores, mesma forma de
// eh_host_pkt_stats.h). Vale para qualquer C6: e so o esp_wifi_set_ps de sempre.
#if CONFIG_ESP_HOSTED_HOST_PKT_STATS
struct pkt_stats_espelho_t { uint32_t tx_in, tx_trans, tx_out, tx_drop, rx_in, rx_out, stalls; };
extern "C" pkt_stats_espelho_t pkt_stats;
static uint32_t pacotes_agora(void) { return pkt_stats.rx_in + pkt_stats.tx_out; }
#else
static uint32_t pacotes_agora(void) { return 0; }
#endif
static const uint32_t TRAFEGO_PACOTES   = 4;      // numa volta (~250 ms): "ha trafego"
static const uint32_t TRAFEGO_SEGURA_MS = 2000;   // sem pacote por isto: volta ao power save
static uint32_t s_pacotes_ant = 0;
static uint32_t s_trafego_ate = 0;                // ms (tick) ate quando conta como "com trafego"

static uint32_t agora_ms(void) { return (uint32_t)pdTICKS_TO_MS(xTaskGetTickCount()); }

// So com o esp_wifi iniciado (subir_pilha, ou o comando com a stack de pe).
static void aplicar_economia(void)
{
  s_ps_repouso = tab5_power_em_repouso();
  const uint32_t p = pacotes_agora();
  if (p - s_pacotes_ant >= TRAFEGO_PACOTES) { s_trafego_ate = agora_ms() + TRAFEGO_SEGURA_MS; }
  s_pacotes_ant = p;
  const bool trafego = (int32_t)(s_trafego_ate - agora_ms()) > 0;
  const int ps = s_acordado ? (int)WIFI_PS_NONE
               : s_ps_repouso ? (int)WIFI_PS_MAX_MODEM
               : trafego ? (int)WIFI_PS_NONE : (int)WIFI_PS_MIN_MODEM;
  if (ps == s_ps_aplicado) { return; }
  if (esp_wifi_set_ps((wifi_ps_type_t)ps) == ESP_OK) {
    const bool so_trafego = !s_acordado && !s_ps_repouso;   // vai e volta a toda hora: so em debug
    s_ps_aplicado = ps;
    if (so_trafego) {
      ESP_LOGD(TAG, "radio: %s", trafego ? "acordado (trafego)" : "modem sleep (parado)");
    } else {
      ESP_LOGI(TAG, "radio: %s", s_acordado ? "receptor sempre ligado (pedido)" : "modem sleep maximo (repouso)");
    }
  }
}

static char s_ssid[33] = { 0 };
static char s_senha[65] = { 0 };
static char s_ip[16]   = "0.0.0.0";

// ---------------------------------------------------------------------------
// Credenciais
// ---------------------------------------------------------------------------
// Arquivo texto no cartao em vez de compilado no binario: assim voce troca de
// rede sem recompilar, e o binario nao carrega senha nenhuma.
// Formato deliberadamente burro - primeira linha util e o SSID, segunda e a
// senha. Linhas vazias e comecadas por # sao ignoradas.
//
//     # rede do escritorio
//     MinhaRede
//     minhasenha123
//
// Rede aberta: deixe a segunda linha vazia... nao da, linha vazia e ignorada.
// Para rede aberta escreva a senha como uma linha so com "-" (tratado abaixo).
//
// SENHA CIFRADA NO ARQUIVO. O SSID nao e segredo; a senha nao deve ficar em
// texto puro no cartao. O que isto resolve e SO isto: quem tiver so o CARTAO
// (num leitor de SD, por exemplo) nao le a senha. NAO protege contra quem tem
// o APARELHO: a chave sai de dados do proprio chip, e a flash pode ser lida
// por esptool. Secure boot e flash encryption ficam de fora de proposito -
// queimam eFuse, sao irreversiveis e travam a regravacao por USB.
//
// A CHAVE: 16 BYTES SORTEADOS, GUARDADOS NA FLASH (NVS "seg"/"chave"),
// sorteados uma vez no primeiro boot (tab5_wifi_chave_preparar, chamado por
// ajustes_iniciar). Assim o que fica no cartao nao serve sem a flash deste
// aparelho - e quem le a flash ja teria tudo de qualquer jeito.
//
// ANTES a chave saia de um rotulo fixo + o MAC de fabrica. O rotulo esta no
// codigo publico e o MAC nao e segredo (o USB-Serial-JTAG o entrega como
// numero de serie a qualquer computador; e mesmo sem ele, com o prefixo da
// Espressif sobram 2^24 tentativas - segundos num PC). Quem tivesse so o
// cartao lia a senha. Esse formato ainda e LIDO (chave_legada) e regravado no
// novo na mesma hora: no wifi.txt (ler_credenciais) e na lista MQTT
// (ajustes.cpp, mq_carregar).
//
// O formato novo comeca por "k2" (fora do alfabeto hex: nunca se confunde com
// o antigo); o resto e igual - IV + cifrado em hex.
#define CIFRA_PREFIXO "k2"
static bool chave_legada(uint8_t chave[16])
{
  uint8_t mac[6];
  if (esp_efuse_mac_get_default(mac) != ESP_OK) { return false; }
  static const char ROTULO[] = "M5tabOS/wifi.txt/v1";
  uint8_t dig[32];
  mbedtls_sha256_context h;
  mbedtls_sha256_init(&h);
  mbedtls_sha256_starts(&h, 0);
  mbedtls_sha256_update(&h, (const uint8_t*)ROTULO, sizeof(ROTULO) - 1);
  mbedtls_sha256_update(&h, mac, sizeof(mac));
  mbedtls_sha256_finish(&h, dig);
  mbedtls_sha256_free(&h);
  memcpy(chave, dig, 16);
  return true;
}

static uint8_t       s_chave[16];
static volatile bool s_chave_ok = false;

// Le a chave da NVS, ou sorteia e grava. Grava na flash: so de uma tarefa com
// a pilha na RAM interna (o boot) - ver o aviso em ajustes.cpp (pilha_na_psram).
bool tab5_wifi_chave_preparar(void)
{
  if (s_chave_ok) { return true; }
  int aqui = 0;
  if (esp_ptr_external_ram(&aqui)) { return false; }
  nvs_handle_t h;
  if (nvs_open("seg", NVS_READWRITE, &h) != ESP_OK) { return false; }
  uint8_t k[16];
  size_t t = sizeof(k);
  bool ok = nvs_get_blob(h, "chave", k, &t) == ESP_OK && t == sizeof(k);
  if (!ok) {
    // O sorteio do chip, misturado com o relogio e o MAC: mesmo que uma fonte
    // ande fraca no boot, a chave nao fica previsivel.
    uint8_t sorteio[32];
    esp_fill_random(sorteio, sizeof(sorteio));
    const int64_t agora = esp_timer_get_time();
    uint8_t mac[6] = { };
    esp_efuse_mac_get_default(mac);
    uint8_t dig[32];
    mbedtls_sha256_context c;
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0);
    mbedtls_sha256_update(&c, sorteio, sizeof(sorteio));
    mbedtls_sha256_update(&c, (const uint8_t*)&agora, sizeof(agora));
    mbedtls_sha256_update(&c, mac, sizeof(mac));
    mbedtls_sha256_finish(&c, dig);
    mbedtls_sha256_free(&c);
    memcpy(k, dig, sizeof(k));
    memset(sorteio, 0, sizeof(sorteio));
    memset(dig, 0, sizeof(dig));
    ok = nvs_set_blob(h, "chave", k, sizeof(k)) == ESP_OK && nvs_commit(h) == ESP_OK;
    if (ok) { ESP_LOGI(TAG, "chave das senhas criada"); }
  }
  nvs_close(h);
  if (ok) { memcpy(s_chave, k, sizeof(k)); s_chave_ok = true; }
  memset(k, 0, sizeof(k));
  if (!ok) { ESP_LOGE(TAG, "sem a chave das senhas na NVS - cifrando no formato antigo"); }
  return ok;
}

#define CIFRA_BLOCO   16
#define CIFRA_MAX_BRUTO 80   // sizeof(s_senha)-1 (64) arredondado para cima ao proximo bloco de 16
#define CIFRA_MAX_HEX ((CIFRA_BLOCO + CIFRA_MAX_BRUTO) * 2 + 3)   // "k2" + IV + cifrado, em hex

// true so quando 'texto' pode mesmo ser a saida de cifrar_senha() - usado para
// distinguir uma senha CIFRADA (escrita por este firmware a partir de
// ) de uma senha em TEXTO PURO deixada por uma versao anterior. Sem
// isto, o primeiro boot depois desta mudanca leria a senha antiga como se
// fosse hex cifrado, falharia ao decifrar e o WiFi pararia de funcionar sem
// aviso nenhum ate o usuario regravar o wifi.txt. Hex de verdade tem no minimo
// um bloco (IV=16B) + um bloco de cifrado (16B) = 32 bytes = 64 caracteres,
// sempre par, sempre em [0-9a-f] - uma senha de verdade raramente bate as tres
// condicoes ao mesmo tempo (maiuscula, simbolo ou tamanho impar ja bastam para
// nunca confundir).
static bool parece_cifrado(const char* texto)
{
  if (!strncmp(texto, CIFRA_PREFIXO, 2)) { texto += 2; }
  const size_t n = strlen(texto);
  if (n < CIFRA_BLOCO * 2 * 2 || (n % 2) != 0) { return false; }
  for (size_t i = 0; i < n; ++i) {
    const char c = texto[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) { return false; }
  }
  return true;
}

static bool cifrar_senha(const char* claro, char* saida_hex, size_t tam_saida)
{
  const size_t n = strlen(claro);
  if (n > CIFRA_MAX_BRUTO - CIFRA_BLOCO) { return false; }   // nunca deveria acontecer - s_senha tem 65

  const size_t pad   = CIFRA_BLOCO - (n % CIFRA_BLOCO);      // PKCS7: 1..16, nunca 0
  const size_t bruto = n + pad;

  uint8_t buf[CIFRA_MAX_BRUTO];
  memcpy(buf, claro, n);
  memset(buf + n, (uint8_t)pad, pad);

  uint8_t iv[CIFRA_BLOCO];
  esp_fill_random(iv, sizeof(iv));
  uint8_t iv_trabalho[CIFRA_BLOCO];
  memcpy(iv_trabalho, iv, sizeof(iv));   // mbedtls consome/atualiza o IV que recebe - guarda uma copia

  uint8_t chave[16];
  const bool nova = tab5_wifi_chave_preparar();
  if (nova) { memcpy(chave, s_chave, sizeof(chave)); }
  else if (!chave_legada(chave)) { return false; }
  mbedtls_aes_context ctx;
  mbedtls_aes_init(&ctx);
  mbedtls_aes_setkey_enc(&ctx, chave, 128);
  memset(chave, 0, sizeof(chave));
  uint8_t cifrado[CIFRA_MAX_BRUTO];
  const int r = mbedtls_aes_crypt_cbc(&ctx, MBEDTLS_AES_ENCRYPT, bruto, iv_trabalho, buf, cifrado);
  mbedtls_aes_free(&ctx);
  if (r != 0 || tam_saida < (size_t)(sizeof(iv) + bruto) * 2 + 3) { return false; }

  // IV na frente, cifrado atras - tudo em hex, numa linha so.
  size_t p = 0;
  if (nova) { p = (size_t)snprintf(saida_hex, tam_saida, "%s", CIFRA_PREFIXO); }
  for (size_t i = 0; i < sizeof(iv); ++i) { p += (size_t)snprintf(saida_hex + p, tam_saida - p, "%02x", iv[i]); }
  for (size_t i = 0; i < bruto;       ++i) { p += (size_t)snprintf(saida_hex + p, tam_saida - p, "%02x", cifrado[i]); }
  return true;
}

// 'legado' (opcional) = true quando veio no formato antigo: quem leu regrava.
static bool decifrar_senha(const char* hex, char* saida, size_t tam_saida, bool* legado = nullptr)
{
  const bool nova = !strncmp(hex, CIFRA_PREFIXO, 2);
  if (nova) { hex += 2; }
  if (legado) { *legado = !nova; }
  const size_t hl = strlen(hex);
  const size_t bruto_bytes = hl / 2;
  if (hl < CIFRA_BLOCO * 2 * 2 || (hl % 2) != 0
   || bruto_bytes > (size_t)(CIFRA_BLOCO + CIFRA_MAX_BRUTO)) { return false; }

  uint8_t todos[CIFRA_BLOCO + CIFRA_MAX_BRUTO];
  for (size_t i = 0; i < bruto_bytes; ++i) {
    unsigned int b;
    if (sscanf(hex + i * 2, "%2x", &b) != 1) { return false; }
    todos[i] = (uint8_t)b;
  }

  uint8_t iv[CIFRA_BLOCO];
  memcpy(iv, todos, sizeof(iv));
  const uint8_t* cifrado    = todos + CIFRA_BLOCO;
  const size_t   n_cifrado  = bruto_bytes - CIFRA_BLOCO;
  if (n_cifrado == 0 || (n_cifrado % CIFRA_BLOCO) != 0) { return false; }

  uint8_t claro[CIFRA_MAX_BRUTO];
  uint8_t chave[16];
  if (nova) {
    if (!tab5_wifi_chave_preparar()) { return false; }
    memcpy(chave, s_chave, sizeof(chave));
  } else if (!chave_legada(chave)) { return false; }
  mbedtls_aes_context ctx;
  mbedtls_aes_init(&ctx);
  mbedtls_aes_setkey_dec(&ctx, chave, 128);
  memset(chave, 0, sizeof(chave));
  const int r = mbedtls_aes_crypt_cbc(&ctx, MBEDTLS_AES_DECRYPT, n_cifrado, iv, cifrado, claro);
  mbedtls_aes_free(&ctx);
  if (r != 0) { return false; }

  const uint8_t pad = claro[n_cifrado - 1];
  if (pad == 0 || pad > CIFRA_BLOCO || pad > n_cifrado) { return false; }   // PKCS7 invalido
  const size_t texto_n = n_cifrado - pad;
  if (texto_n >= tam_saida) { return false; }
  memcpy(saida, claro, texto_n);
  saida[texto_n] = 0;
  return true;
}
// SENHA ESTRAGADA POR UM FIRMWARE ANTIGO - e o conserto, quando da.
//
// Uma versao de antes da chave sorteada (formato "k2") nao reconhece o
// formato novo: le "k2<hex>" como senha em TEXTO PURO, corta em 64
// caracteres (o buffer dela) e regrava o wifi.txt cifrando ISSO na cifra
// antiga. De volta a uma versao nova, a senha decifrada sai "k2<62 hex>" -
// e o roteador recusa (reason 15, handshake). Aconteceu numa bissecao em
// 2026-10-21; acontece com quem volta para uma versao antiga e atualiza.
//
// O "k2<hex>" e a senha VERDADEIRA cifrada no formato novo, menos o ultimo
// byte (os 2 caracteres cortados). Senha de ate 15 caracteres cabe num bloco
// so: o byte que falta sai por tentativa (256), e a certa e a que decifra com
// preenchimento valido e texto legivel - se for UMA so. Senha maior perdeu um
// bloco inteiro: nao tem volta, e o log pede para digitar de novo.
static bool hex_minusculo(const char* t)
{
  for (; *t; ++t) { if (!((*t >= '0' && *t <= '9') || (*t >= 'a' && *t <= 'f'))) { return false; } }
  return true;
}

static bool consertar_senha_cortada(const char* estragada, char* saida, size_t tam_saida)
{
  if (strncmp(estragada, CIFRA_PREFIXO, 2) != 0 || strlen(estragada) != 64 || !hex_minusculo(estragada + 2)) {
    return false;
  }
  char tentativa[70], achada[65] = "";
  int achadas = 0;
  for (int b = 0; b < 256 && achadas < 2; ++b) {
    snprintf(tentativa, sizeof(tentativa), "%s%02x", estragada, b);
    char claro[65];
    if (!decifrar_senha(tentativa, claro, sizeof(claro))) { continue; }
    bool legivel = claro[0] != 0;
    for (const char* c = claro; *c && legivel; ++c) { legivel = (unsigned char)*c >= 0x20 && (unsigned char)*c < 0x7F; }
    if (legivel) { snprintf(achada, sizeof(achada), "%s", claro); ++achadas; }
    memset(claro, 0, sizeof(claro));
  }
  memset(tentativa, 0, sizeof(tentativa));
  if (achadas != 1) { memset(achada, 0, sizeof(achada)); return false; }
  snprintf(saida, tam_saida, "%s", achada);
  memset(achada, 0, sizeof(achada));
  return true;
}

// ---------------------------------------------------------------------------
// REDES CONHECIDAS - varias, no mesmo wifi.txt
// ---------------------------------------------------------------------------
// O arquivo guarda PARES de linhas (SSID, senha), um par por rede. O arquivo
// antigo, de uma rede so, e so o caso de um par. A senha fica cifrada (ver
// acima); em texto puro ela e aceita e cifrada no proximo boot. Ao ligar, o
// sistema procura as redes em volta e conecta na conhecida de sinal mais forte.
static tab5_wifi_rede_t s_redes[TAB5_WIFI_MAX_REDES];   // .senha e texto puro: so RAM
static char             s_senhas[TAB5_WIFI_MAX_REDES][65];
static int              s_n_redes = 0;
static bool             s_lido = false;              // o cartao ja foi lido neste boot
// O ARQUIVO foi lido de verdade (ou, com o cartao presente, nao existia).
// So assim ele pode ser REESCRITO: reescrever a partir de uma lista que nao
// veio dele apagaria as outras redes guardadas (cartao ausente, ou emprestado
// ao computador no modo pendrive).
static bool             s_arquivo_lido = false;

// Redes vistas na ultima procura (para a tela de Ajustes).
static tab5_wifi_visto_t s_vistas[TAB5_WIFI_MAX_VISTAS];
static tab5_wifi_visto_t s_vistas_novas[TAB5_WIFI_MAX_VISTAS];   // a procura monta aqui (ver procurar_redes)
static volatile int      s_n_vistas = 0;
static volatile bool     s_procurando = false;
static std::atomic<uint32_t> s_redes_ver = 1;
// O aviso "o enlace com o C6 morreu" (ao_aviso_do_enlace). Uma bandeira,
// e nao so um item na fila: com a fila cheia o item se perdia e o Wi-Fi ficava
// "de pe" por um transporte morto. A tarefa do Wi-Fi confere a cada volta.
static std::atomic<bool> s_enlace_caiu{false};
// O aviso "o C6 acordou" (ACORDOU do gerente): ha reposicao pendente (ver repor_se_preciso).
// Bandeira e nao so item na fila, pelo mesmo motivo do s_enlace_caiu.
static std::atomic<bool> s_repor{false};
static char              s_alvo[33];                 // CMD_TROCAR: para qual rede
// Redes em volta por BSSID (PSRAM, alocada na primeira procura) e quantas
// procuras ja terminaram. Mexidas sob a trava das redes.
static tab5_wifi_vizinha_t* s_vizinhas = nullptr;
static int                  s_n_vizinhas = 0;
static std::atomic<uint32_t> s_procuras_feitas{0};
// O AP em uso, lido pela tarefa do Wi-Fi a cada 5 s (ver o laco principal).
static tab5_wifi_ap_t    s_ap = { };
static bool              s_ap_ok = false;

// A lista e mexida pela tarefa do Wi-Fi (ler ao ligar) e por quem grava rede
// nova (worker de Ajustes, console). Recursiva: gravar le antes.
static SemaphoreHandle_t s_trava_redes = nullptr;
struct trava_redes_t {
  trava_redes_t()  { if (s_trava_redes) { xSemaphoreTakeRecursive(s_trava_redes, portMAX_DELAY); } }
  ~trava_redes_t() { if (s_trava_redes) { xSemaphoreGiveRecursive(s_trava_redes); } }
};

static int achar_rede(const char* ssid)
{
  for (int i = 0; i < s_n_redes; ++i) { if (strcmp(s_redes[i].ssid, ssid) == 0) { return i; } }
  return -1;
}

// A rede em uso passa a ser a conhecida 'i'.
static void usar_rede(int i)
{
  snprintf(s_ssid, sizeof(s_ssid), "%s", s_redes[i].ssid);
  snprintf(s_senha, sizeof(s_senha), "%s", s_senhas[i]);
}

// GRAVA O ARQUIVO com todas as redes, senhas JA CIFRADAS (ou "-", rede
// aberta), pela porta do sistema (tab5_sd_substituir): nunca deixa o aparelho
// com meio arquivo, zera o antigo antes de apaga-lo (SIGILOSO - no FAT apagar
// so marca os setores como livres, e uma senha antiga continuaria legivel por
// recuperacao) e, com o cartao emprestado ao computador, vai para o diario.
static bool escrever_arquivo(void)
{
  if (!s_arquivo_lido) {
    ESP_LOGW(TAG, "%s nao foi lido (sem cartao?) - a mudanca vale so ate reiniciar", TAB5_WIFI_ARQUIVO);
    return false;
  }
  static const char CAB[] = "# redes Wi-Fi: SSID e senha, um par de linhas por rede.\n"
                            "# senhas cifradas (AES-128-CBC, chave do aparelho) - para trocar,\n"
                            "# escreva a senha nova em texto: ela e cifrada no proximo boot.\n";
  const size_t cap = sizeof(CAB) + (size_t)TAB5_WIFI_MAX_REDES * (sizeof(s_redes[0].ssid) + CIFRA_MAX_HEX + 2);
  char* txt = (char*)heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
  if (!txt) { return false; }
  size_t k = (size_t)snprintf(txt, cap, "%s", CAB);
  bool ok = true;
  for (int i = 0; ok && i < s_n_redes && k < cap; ++i) {
    char linha[CIFRA_MAX_HEX];
    if (s_senhas[i][0] == 0) { snprintf(linha, sizeof(linha), "-"); }
    else if (!cifrar_senha(s_senhas[i], linha, sizeof(linha))) { ok = false; break; }
    k += (size_t)snprintf(txt + k, cap - k, "%s\n%s\n", s_redes[i].ssid, linha);
  }
  ok = ok && k < cap && tab5_sd_substituir("Sistema", "wifi.txt", txt, k, TAB5_SD_SIGILOSO);
  heap_caps_free(txt);
  if (!ok) { ESP_LOGE(TAG, "nao consegui gravar %s", TAB5_WIFI_ARQUIVO); }
  return ok;
}

static bool ler_credenciais(void)
{
  // JA LIDO NESTE BOOT? Entao NAO va ao cartao.
  //
  // Nao e otimizacao, e correcao. O controlador SDMMC do P4 e UM SO e
  // multiplexa entre os dois slots: o cartao no 0, o ESP32-C6 do WiFi no 1.
  // Montar ou desmontar o cartao mexe em estado compartilhado - com o link do
  // C6 de pe, isso ja derrubou o WiFi e reiniciou a placa. Por isso o cartao
  // e lido UMA vez por boot, antes de existir qualquer link com o C6; quem
  // grava rede nova (Ajustes, console) atualiza a RAM junto.
  trava_redes_t trava;
  if (s_lido) { return s_n_redes > 0; }

  if (!tab5_sd_montar()) {
    ESP_LOGE(TAG, "sem cartao: nao da para ler %s", TAB5_WIFI_ARQUIVO);
    return false;
  }
  // Pela leitura do sistema: le a ultima versao (o diario de um pendrive entra
  // antes) e completa uma troca interrompida por queda de energia.
  FILE* f = tab5_sd_abrir("Sistema", "wifi.txt", "r");
  if (!f) {
    ESP_LOGE(TAG, "arquivo %s nao existe", TAB5_WIFI_ARQUIVO);
    tab5_sd_desmontar();
    s_lido = true;   // sem arquivo: rede nova entra pelo Ajustes (e cria o arquivo)
    s_arquivo_lido = true;
    return false;
  }

  char linha[CIFRA_MAX_HEX + 4];
  char ssid[33] = "";
  bool tem_ssid = false, tinha_texto_puro = false, alguma_ilegivel = false, tinha_legado = false;
  s_n_redes = 0;
  while (fgets(linha, sizeof(linha), f) && s_n_redes < TAB5_WIFI_MAX_REDES) {
    // tira \r e \n do fim - arquivo salvo no Windows traz \r e ele entraria
    // dentro do SSID, que entao nunca casa com a rede real.
    size_t n = strlen(linha);
    while (n > 0 && (linha[n-1] == '\n' || linha[n-1] == '\r')) { linha[--n] = 0; }
    if (n == 0 || linha[0] == '#') { continue; }
    if (!tem_ssid) { snprintf(ssid, sizeof(ssid), "%s", linha); tem_ssid = true; continue; }
    tem_ssid = false;

    char senha[65] = "";
    if (strcmp(linha, "-") == 0) {
      // rede aberta
    } else if (parece_cifrado(linha)) {
      bool legado = false;
      const bool ok_dec = decifrar_senha(linha, senha, sizeof(senha), &legado);
      if (ok_dec && legado) { tinha_legado = true; }
      // Decifrou, mas a "senha" e o formato novo cortado por um firmware antigo.
      if (ok_dec && !strncmp(senha, CIFRA_PREFIXO, 2) && strlen(senha) == 64 && hex_minusculo(senha + 2)) {
        char certa[65];
        if (consertar_senha_cortada(senha, certa, sizeof(certa))) {
          snprintf(senha, sizeof(senha), "%s", certa);
          memset(certa, 0, sizeof(certa));
          tinha_legado = true;   // regrava no formato novo, logo abaixo
          ESP_LOGW(TAG, "%s: a senha de \"%s\" tinha sido estragada por um firmware antigo - recuperada",
                   TAB5_WIFI_ARQUIVO, ssid);
        } else {
          ESP_LOGE(TAG, "%s: a senha de \"%s\" foi estragada por um firmware antigo e nao tem conserto - "
                        "escolha a rede em Ajustes > Wi-Fi e digite de novo", TAB5_WIFI_ARQUIVO, ssid);
          alguma_ilegivel = true;
          continue;
        }
      }
      if (!ok_dec) {
        // Cifrada por OUTRO aparelho (a chave e de cada Tab5) ou arquivo
        // corrompido: a rede fica de fora, e o log diz como resolver.
        ESP_LOGE(TAG, "%s: a senha de \"%s\" nao e deste aparelho - escreva-a de novo em "
                      "texto no arquivo, ou escolha a rede em Ajustes > Wi-Fi", TAB5_WIFI_ARQUIVO, ssid);
        alguma_ilegivel = true;
        continue;
      }
    } else {
      snprintf(senha, sizeof(senha), "%s", linha);   // texto puro: cifra logo abaixo
      tinha_texto_puro = true;
    }
    if (achar_rede(ssid) >= 0) { continue; }   // repetida no arquivo: vale a primeira
    snprintf(s_redes[s_n_redes].ssid, sizeof(s_redes[0].ssid), "%s", ssid);
    s_redes[s_n_redes].aberta = (senha[0] == 0);
    snprintf(s_senhas[s_n_redes], sizeof(s_senhas[0]), "%s", senha);
    ++s_n_redes;
  }
  fclose(f);
  s_arquivo_lido = true;

  // MIGRACAO AUTOMATICA: senha em texto puro vira cifrada aqui mesmo. E
  // SEGURO mexer no cartao neste ponto pelo mesmo motivo de toda esta funcao:
  // ela roda uma vez por boot, ANTES do enlace com o C6.
  // A mesma coisa para a cifra antiga (chave tirada do MAC): regrava com a nova.
  if (tinha_texto_puro || tinha_legado) {
    if (escrever_arquivo()) { ESP_LOGW(TAG, "%s: senha %s - agora esta cifrada com a chave nova", TAB5_WIFI_ARQUIVO,
                                       tinha_texto_puro ? "em texto puro" : "na cifra antiga"); }
    else                    { ESP_LOGE(TAG, "%s: senha em texto puro e NAO consegui cifrar o arquivo", TAB5_WIFI_ARQUIVO); }
  }
  (void)alguma_ilegivel;
  tab5_sd_desmontar();
  s_lido = true;

  if (s_n_redes > 0) { usar_rede(0); }
  ESP_LOGI(TAG, "%d rede(s) conhecida(s)", s_n_redes);
  return s_n_redes > 0;
}

// O texto da seguranca do AP.
static const char* texto_autenticacao(wifi_auth_mode_t a)
{
  switch (a) {
    case WIFI_AUTH_OPEN:            return "Aberta";
    case WIFI_AUTH_WEP:             return "WEP";
    case WIFI_AUTH_WPA_PSK:         return "WPA";
    case WIFI_AUTH_WPA_WPA2_PSK:    return "WPA/WPA2";
    case WIFI_AUTH_WPA2_PSK:        return "WPA2";
    case WIFI_AUTH_WPA3_PSK:
    case WIFI_AUTH_WPA3_EXT_PSK:
    case WIFI_AUTH_WPA3_EXT_PSK_MIXED_MODE: return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK:   return "WPA2/WPA3";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "WPA2 corporativa";
    case WIFI_AUTH_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA2_WPA3_ENTERPRISE:
    case WIFI_AUTH_WPA3_ENT_192:    return "WPA3 corporativa";
    case WIFI_AUTH_WPA_ENTERPRISE:  return "WPA corporativa";
    case WIFI_AUTH_OWE:             return "OWE";
    case WIFI_AUTH_WAPI_PSK:        return "WAPI";
    default:                        return "?";
  }
}

// "b/g/n/ax": os padroes 2,4 GHz que o AP anuncia.
static void texto_padrao(const wifi_ap_record_t& ap, char* out, size_t tam)
{
  out[0] = '\0';
  const struct { bool tem; const char* nome; } p[] = {
    { ap.phy_11b != 0, "b" }, { ap.phy_11g != 0, "g" }, { ap.phy_11n != 0, "n" }, { ap.phy_11ax != 0, "ax" },
  };
  size_t n = 0;
  for (const auto& e : p) {
    if (!e.tem) { continue; }
    n += (size_t)snprintf(out + n, tam - n, "%s%s", n ? "/" : "", e.nome);
    if (n >= tam) { return; }
  }
}

// O canal da largura de 40 MHz (4 canais acima ou abaixo); 0 = sem.
static uint8_t canal_secundario(const wifi_ap_record_t& ap)
{
  if (ap.second == WIFI_SECOND_CHAN_ABOVE) { return (uint8_t)(ap.primary + 4); }
  if (ap.second == WIFI_SECOND_CHAN_BELOW && ap.primary > 4) { return (uint8_t)(ap.primary - 4); }
  return 0;
}

// Guarda as vizinhas por BSSID (as 40 de sinal mais forte, mais forte primeiro).
// Chamada com a trava das redes ja tomada.
static void guardar_vizinhas(const wifi_ap_record_t* aps, int n)
{
  if (!s_vizinhas) {
    s_vizinhas = (tab5_wifi_vizinha_t*)heap_caps_calloc(TAB5_WIFI_MAX_VIZINHAS, sizeof(tab5_wifi_vizinha_t), MALLOC_CAP_SPIRAM);
    if (!s_vizinhas) { s_n_vizinhas = 0; return; }
  }
  int k = 0;
  for (int i = 0; i < n; ++i) {
    int pos = k;
    if (k < TAB5_WIFI_MAX_VIZINHAS) { ++k; }
    else {   // cheia: so entra trocando a mais fraca
      pos = 0;
      for (int j = 1; j < k; ++j) { if (s_vizinhas[j].rssi < s_vizinhas[pos].rssi) { pos = j; } }
      if (aps[i].rssi <= s_vizinhas[pos].rssi) { continue; }
    }
    tab5_wifi_vizinha_t& v = s_vizinhas[pos];
    memcpy(v.bssid, aps[i].bssid, 6);
    snprintf(v.ssid, sizeof(v.ssid), "%s", (const char*)aps[i].ssid);
    v.rssi = aps[i].rssi;
    v.canal = aps[i].primary;
    v.canal2 = canal_secundario(aps[i]);
    snprintf(v.autenticacao, sizeof(v.autenticacao), "%s", texto_autenticacao(aps[i].authmode));
    texto_padrao(aps[i], v.padrao, sizeof(v.padrao));
  }
  for (int i = 1; i < k; ++i) {   // mais forte primeiro
    tab5_wifi_vizinha_t t = s_vizinhas[i];
    int j = i - 1;
    while (j >= 0 && s_vizinhas[j].rssi < t.rssi) { s_vizinhas[j + 1] = s_vizinhas[j]; --j; }
    s_vizinhas[j + 1] = t;
  }
  s_n_vizinhas = k;
}

// Procura as redes em volta (o radio precisa estar iniciado). Guarda em
// s_vistas, uma entrada por SSID (a de sinal mais forte), ordenadas por sinal.
static bool procurar_redes(void)
{
  wifi_scan_config_t sc = { };
  sc.show_hidden = false;
  if (esp_wifi_scan_start(&sc, true) != ESP_OK) { return false; }
  uint16_t n = 0;
  esp_wifi_scan_get_ap_num(&n);
  wifi_ap_record_t* aps = n ? (wifi_ap_record_t*)calloc(n, sizeof(wifi_ap_record_t)) : nullptr;
  if (n && !aps) { esp_wifi_clear_ap_list(); return false; }
  if (n) { esp_wifi_scan_get_ap_records(&n, aps); }
  // Monta na lista de TRABALHO e so troca no fim, sob a trava das redes: a
  // tela le s_vistas (tab5_wifi_vista) a qualquer hora, e antes podia pegar
  // um nome pela metade (W2 da analise de 22/10).
  tab5_wifi_visto_t* v = s_vistas_novas;
  int k = 0;
  for (uint16_t i = 0; i < n; ++i) {
    const char* nome = (const char*)aps[i].ssid;
    if (!nome[0]) { continue; }
    int j = 0;
    while (j < k && strcmp(v[j].ssid, nome) != 0) { ++j; }
    if (j < k) { if (aps[i].rssi > v[j].rssi) { v[j].rssi = aps[i].rssi; } continue; }
    if (k >= TAB5_WIFI_MAX_VISTAS) { continue; }
    snprintf(v[k].ssid, sizeof(v[k].ssid), "%s", nome);
    v[k].rssi = aps[i].rssi;
    v[k].canal = aps[i].primary;
    v[k].aberta = (aps[i].authmode == WIFI_AUTH_OPEN);
    ++k;
  }
  for (int i = 1; i < k; ++i) {   // mais forte primeiro
    tab5_wifi_visto_t t = v[i];
    int j = i - 1;
    while (j >= 0 && v[j].rssi < t.rssi) { v[j + 1] = v[j]; --j; }
    v[j + 1] = t;
  }
  trava_redes_t trava;
  for (int i = 0; i < k; ++i) { v[i].conhecida = achar_rede(v[i].ssid) >= 0; }
  memcpy(s_vistas, v, sizeof(tab5_wifi_visto_t) * (size_t)k);
  s_n_vistas = k;
  guardar_vizinhas(aps, n);
  free(aps);
  ++s_redes_ver;
  return true;
}

// A conhecida de sinal mais forte entre as vistas; -1 se nenhuma aparece.
static int melhor_conhecida(void)
{
  for (int i = 0; i < s_n_vistas; ++i) {   // s_vistas ja vem do mais forte
    const int r = achar_rede(s_vistas[i].ssid);
    if (r >= 0) { return r; }
  }
  return -1;
}

// Guarda (ou, com nullptr, esquece) o AP em uso para tab5_wifi_ap().
static void guardar_ap(const wifi_ap_record_t* ap)
{
  trava_redes_t trava;
  s_ap_ok = (ap != nullptr);
  if (!ap) { return; }
  memcpy(s_ap.bssid, ap->bssid, 6);
  s_ap.canal = ap->primary;
  s_ap.canal2 = canal_secundario(*ap);
  s_ap.rssi = ap->rssi;
  snprintf(s_ap.autenticacao, sizeof(s_ap.autenticacao), "%s", texto_autenticacao(ap->authmode));
  texto_padrao(*ap, s_ap.padrao, sizeof(s_ap.padrao));
  // O pais so vale se o AP o anunciou (cc de 2 letras).
  const bool tem_pais = ap->country.cc[0] >= 'A' && ap->country.cc[0] <= 'Z';
  s_ap.pais[0] = tem_pais ? ap->country.cc[0] : '\0';
  s_ap.pais[1] = tem_pais ? ap->country.cc[1] : '\0';
  s_ap.pais[2] = '\0';
}

// ---------------------------------------------------------------------------
// Eventos
// ---------------------------------------------------------------------------
// PEDIDOS DO TRATADOR DE EVENTOS (passo 6b2c1). O ao_evento roda na sys_evt, que NUNCA pode esperar o
// enlace (ADR): nada de RPC la. Ele so marca a bandeira e acorda a tarefa do Wi-Fi (espera 0). A
// bandeira e o pedido de verdade: fila cheia, a tarefa a ve na proxima volta.
// Hora (ms) do ultimo pedido de conexao, ou de quando um evento pos o estado em
// CONECTANDO (o connect vem logo depois, da tarefa): o vigia mede desde ela.
static std::atomic<uint32_t> s_conectar_ms{0};
static std::atomic<bool> s_conectar_pendente{false};    // STA_START com MODO_CONECTAR: falta o connect
static std::atomic<bool> s_reconectar_pendente{false};  // queda: reconectar depois de 1 s
static void pedir_a_tarefa(std::atomic<bool>& bandeira, comando_t c)
{
  if (bandeira.exchange(true)) { return; }   // ja pedido: o item ja esta na fila
  if (s_fila) { xQueueSend(s_fila, &c, 0); }
}

// REGRA (6b2c1): nenhum esp_wifi_*/RPC aqui; a sys_evt nunca espera o enlace.
static void ao_evento(void* arg, esp_event_base_t base, int32_t id, void* dados)
{
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START)
  {
    // So conecta quem quer rede (ver s_modo). No SO_RADIO o estado tem que
    // sair do SUBINDO: senao a barra diria "subindo" para sempre.
    if (s_modo == MODO_SO_RADIO) { s_estado = TAB5_WIFI_DESLIGADO; return; }
    if (s_modo != MODO_CONECTAR) { return; }
    s_conectar_ms = (uint32_t)pdTICKS_TO_MS(xTaskGetTickCount());   // o vigia conta daqui
    s_estado = TAB5_WIFI_CONECTANDO;
    pedir_a_tarefa(s_conectar_pendente, CMD_CONECTAR);   // o connect (RPC) e da tarefa do Wi-Fi
  }
  else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED)
  {
    s_rssi = TAB5_WIFI_RSSI_DESCONHECIDO;
    strcpy(s_ip, "0.0.0.0");
    guardar_ap(nullptr);

    // Queda sem querer rede (desligar, varrer, so radio): nao e falha, e nao
    // se reconecta. Sem esta guarda, desligar o WiFi dispararia uma rajada de
    // tentativas de reconexao - exatamente o oposto do pedido.
    //
    // E NAO APAGA O MOTIVO. Este evento chega DEPOIS de quem o provocou: na
    // desistencia, o FALHOU ja esta posto e o CMD_DESLIGAR para o radio - e a
    // queda que esse stop gera chegava aqui e trocava FALHOU por DESLIGADO. A
    // retomada (que so olhava FALHOU) nunca mais procurava: voltar para casa
    // nao reconectava, e so a procura de Ajustes > Wi-Fi destravava.
    if (s_modo != MODO_CONECTAR) {
      if (s_estado == TAB5_WIFI_CONECTADO || s_estado == TAB5_WIFI_CONECTANDO) { s_estado = TAB5_WIFI_DESLIGADO; }
      return;
    }

    // A QUEDA DA REDE ANTIGA, NA TROCA. tratar_trocar() solta a rede antiga e
    // ja conecta na nova; esta queda chega DEPOIS, com o modo ja em CONECTAR.
    // O evento diz de qual rede caiu: outra que nao a alvo nao e falha.
    const wifi_event_sta_disconnected_t* q = (const wifi_event_sta_disconnected_t*)dados;
    if (q && q->ssid_len > 0 && s_estado == TAB5_WIFI_CONECTANDO
     && (q->ssid_len != strnlen(s_ssid, sizeof(s_ssid)) || memcmp(q->ssid, s_ssid, q->ssid_len) != 0)) {
      ESP_LOGI(TAG, "saiu de \"%.*s\" (troca de rede) - nao e falha", (int)q->ssid_len, (const char*)q->ssid);
      return;
    }

    ++s_tentativas;
    if (s_tentativas > MAX_TENTATIVAS)
    {
      ESP_LOGW(TAG, "desisti depois de %d tentativas - parando o radio",
               MAX_TENTATIVAS);
      s_estado = TAB5_WIFI_FALHOU;
      // Desistir sem parar o radio era o pior dos mundos: o C6 ficava ligado e
      // associado a nada, gastando bateria em silencio ate o proximo boot.
      // Enfileira em vez de chamar esp_wifi_stop() aqui: estamos DENTRO do
      // tratador de evento do WiFi, e parar a stack de dentro dela mesma e
      // pedido de travamento.
      comando_t c = CMD_DESLIGAR;
      xQueueSend(s_fila, &c, 0);
      return;
    }
    ESP_LOGI(TAG, "caiu, tentativa %d/%d", s_tentativas.load(), MAX_TENTATIVAS);
    s_conectar_ms = (uint32_t)pdTICKS_TO_MS(xTaskGetTickCount());   // o vigia conta daqui
    s_estado = TAB5_WIFI_CONECTANDO;
    // NAO DORME AQUI. Isto roda na tarefa de eventos PADRAO do ESP-IDF - a
    // mesma de todos os eventos do sistema (IP, Wi-Fi, esp_hosted). O
    // vTaskDelay(1000) que morava aqui congelava todos eles por 1 s a cada
    // tentativa, nem faz RPC (passo 6b2c1). A espera e a reconexao vao para a tarefa do proprio Wi-Fi.
    pedir_a_tarefa(s_reconectar_pendente, CMD_RECONECTAR);
  }
  else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)
  {
    ip_event_got_ip_t* e = (ip_event_got_ip_t*) dados;
    snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&e->ip_info.ip));
    s_tentativas = 0;
    s_estado = TAB5_WIFI_CONECTADO;
    ESP_LOGI(TAG, "conectado, IP %s", s_ip);
    tab5_mem_marco("WiFi: IP recebido");
  }
}

// ---------------------------------------------------------------------------
// Subida e descida (tarefa do servico)
// ---------------------------------------------------------------------------
static bool subir_pilha(void)
{
  // O trilho ja foi ligado pela tarefa de interface antes de enfileirar o
  // comando; aqui so esperamos o C6 terminar de bootar.
  vTaskDelay(pdMS_TO_TICKS(ESPERA_BOOT_C6_MS));

  // esp_netif_init() e o loop de eventos podem ja existir (outro servico).
  // ESP_ERR_INVALID_STATE aqui significa "ja estava pronto", nao erro.
  // Sobem ANTES do enlace: nao dependem do C6, e as features do esp_hosted, que agora
  // rodam antes de o gerente declarar DE_PE, ja podem postar eventos.
  esp_err_t err = esp_netif_init();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) { return false; }
  err = esp_event_loop_create_default();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) { return false; }

  // Nas duas falhas abaixo, o log CRU do SDIO esta silenciado (ver
  // tab5_wifi_iniciar). Entao a mensagem aqui tem que ser autossuficiente:
  // dizer o que aconteceu, o que provavelmente causou, e como ver o cru.
  tab5_mem_marco("C6: antes do esp_hosted");
  // Quem sobe o esp_hosted e o gerente do enlace (hal/tab5_c6_enlace.cpp): ele
  // faz o init e o connect (cada comando passa pela trava curta do gerente do
  // SDMMC, hal/tab5_sdmmc). Aqui so se pede e se espera.
  const tab5_c6_enlace_resposta_t resp = tab5_c6_enlace_pedir(TAB5_C6_ENLACE_LIGAR, 30000);   // 30 s: pior caso do esp_hosted 3.1.0 ~24 s
  tab5_mem_marco("esp_hosted_init (SDIO)");
  if (resp == TAB5_C6_ENLACE_FALHOU_INIT) {
    ESP_LOGE(TAG, "esp_hosted_init falhou - o C6 nao respondeu no SDIO. "
                  "Para ver o log cru: 'log eh_sdio 4' e 'log sdmmc_io 4'");
    // Sem desmontar: o esp_hosted_init ja se desfez e o deinit sairia cedo
    // (estado INIT_FAILED), como no ACORDAR do gerente.
    return false;
  }
  if (resp == TAB5_C6_ENLACE_RECUSADO) {
    ESP_LOGW(TAG, "o C6 esta dormindo (sono) - tento depois");
    return false;
  }
  if (resp != TAB5_C6_ENLACE_OK && resp != TAB5_C6_ENLACE_FALHOU_CONECTAR) {
    ESP_LOGE(TAG, "o gerente do enlace nao subiu o esp_hosted: %s", tab5_c6_enlace_resposta_texto(resp));
    return false;
  }
  const int rc = (resp == TAB5_C6_ENLACE_OK) ? 0 : -1;
  if (rc == 0) {
    // Marco AQUI, e nao no fim: daqui para baixo tudo depende de RPC, e e
    // exatamente o que pode faltar num C6 com firmware ruim. O enlace ja
    // existe (o gerente o declara DE_PE), e e ele que a gravacao de firmware usa.
    tab5_mem_marco("C6: enlace + RPC");
  }
  if (rc != 0) {
    ESP_LOGE(TAG, "conexao com o C6 falhou.");
    ESP_LOGE(TAG, "Se voce acabou de gravar firmware no C6, ELE SE RECUPERA "
                  "SOZINHO: sem confirmacao em %d s ele volta para a imagem "
                  "anterior. Deixe LIGADO ate la - cada reinicio rearma a "
                  "contagem do zero.", C6_PRAZO_HOST_S);
    // O gerente ja desfez a subida (deinit): o proximo connect pode dar certo.
    return false;
  }

  // ESTA CHAMADA VIROU PORTAO, e nao mais uma curiosidade de diagnostico.
  //
  // Ela e o RPC mais barato que existe - so devolve tres numeros. Se ELE nao
  // volta, nenhum outro vai voltar, e insistir custa caro: cada RPC pendente
  // deixa a tarefa sdio_write do esp_hosted girando, e ela chega a estourar o
  // watchdog de tarefa do P4 (log, "CPU 0: sdio_write").
  //
  // Antes daqui a gente seguia em frente e batia noutro tempo esgotado no
  // esp_wifi_init - dez segundos de tempestade em vez de cinco, e ainda criava
  // um netif que so ia atrapalhar a proxima tentativa.
  //
  // Parar aqui e mais rapido, mais silencioso, e diz a verdade na tela.
  esp_hosted_coprocessor_fwver_t ver = { };
  if (esp_hosted_get_coprocessor_fwversion(&ver) != 0)
  {
    ESP_LOGE(TAG, "o C6 aceitou o enlace mas NAO RESPONDE A RPC.");
    ESP_LOGE(TAG, "O firmware dele precisa ser regravado pelo conector "
                  "reservado da placa (docs.m5stack.com, restore_factory). "
                  "O resto do sistema continua funcionando - so o WiFi cai.");
    s_estado = TAB5_WIFI_C6_MUDO;
    return false;
  }
  s_c6_versao.store((1u << 24) | ((uint32_t)(uint8_t)ver.major1 << 16) |
                    ((uint32_t)(uint8_t)ver.minor1 << 8) | (uint8_t)ver.patch1);
  ESP_LOGI(TAG, "C6 no ar, firmware %d.%d.%d",
           (int)ver.major1, (int)ver.minor1, (int)ver.patch1);

  // REAPROVEITA O NETIF SE ELE JA EXISTE. Isto e correcao de uma TELA AZUL.
  //
  // subir_pilha() nao era idempotente, e ela PODE rodar mais de uma vez: quando
  // falha, s_pilha_de_pe continua false e a proxima tentativa de ligar o WiFi
  // entra aqui de novo. So que o netif criado na passada anterior continuou
  // vivo - o caminho de erro nao desfazia nada.
  //
  // O esp_netif_create_default_wifi_sta() nao devolve erro nesse caso: ele
  // ASSERTA e derruba o aparelho.
  //
  //   E esp_netif_lwip: Failed to configure netif (duplicate key)
  //   assert failed: esp_netif_create_default_wifi_sta wifi_default.c:422
  //
  // Aconteceu com o C6 mudo: a primeira subida criou o netif e
  // morreu no esp_wifi_init; religar o WiFi por Ajustes derrubou o P4 inteiro.
  // Um coprocessador que nao responde NAO PODE derrubar o host.
  //
  // Mesma solucao que o proprio esp_hosted usa do lado do coprocessador
  // (eh_cp_idem_wraps.c): procurar antes de criar.
  if (!s_netif) { s_netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"); }
  if (!s_netif) { s_netif = esp_netif_create_default_wifi_sta(); }

  // ESP_ERR_INVALID_STATE aqui e "ja iniciado", nao erro - mesma logica do
  // netif acima, pelo mesmo motivo: esta funcao pode rodar duas vezes.
  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  // CSI LIGADO NO INIT, e quem decide e ESTE lado, nao o C6.
  //
  // O esp_hosted do C6 (req_wifi_init + get_merged_init_config) chama o
  // esp_wifi_init de la com os campos que chegam daqui, e o csi_enable e um
  // deles ("always use value from host"). O driver do C6 guarda esse valor
  // (wifi_menuconfig_init) e o esp_wifi_set_csi* confere: zerado, loga
  // "CSI not enabled in menuconfig!" e devolve ESP_FAIL. O C6 compilado com
  // CONFIG_ESP_WIFI_CSI_ENABLED nao basta: o default dele nunca e usado.
  //
  // Por codigo e nao por CONFIG_WIFI_RMT_CSI_ENABLED: o CSI e do firmware do
  // C6, o P4 nao chama API de CSI nenhuma. Custo: o C6 reserva perto de 1 KB
  // por buffer RX estatico (16 -> ~16 KB da RAM dele), pago mesmo com o CSI
  // parado; ligar so quando pedido exigiria reiniciar o WiFi.
  cfg.csi_enable = 1;
  const esp_err_t erri = esp_wifi_init(&cfg);
  if (erri != ESP_OK && erri != ESP_ERR_INVALID_STATE) {
    ESP_LOGE(TAG, "esp_wifi_init: %s - o C6 respondeu ao enlace mas nao ao RPC. "
                  "Se voce acabou de gravar firmware nele, DEIXE PARADO: sem "
                  "resetar o C6, ele volta sozinho para a imagem anterior em "
                  "%d s. Reiniciar o P4 RESETA o C6 e rearma essa contagem.",
             esp_err_to_name(erri), C6_PRAZO_HOST_S);
    return false;
  }

  // subir_pilha pode rodar de novo (recuperacao do enlace): os tratadores entram
  // so na primeira vez, senao cada evento chegaria em dobro.
  static bool s_tratadores_ok = false;
  if (!s_tratadores_ok) {
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, ao_evento, nullptr, nullptr);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, ao_evento, nullptr, nullptr);
    s_tratadores_ok = true;
  }

  // RAM e nao NVS: quem guarda a preferencia aqui e o modulo ajustes, e o
  // arquivo no cartao e a fonte da verdade das credenciais. Deixar o esp_wifi
  // gravar copia propria na NVS criaria uma segunda verdade, que um dia
  // discorda da primeira.
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  esp_wifi_set_mode(WIFI_MODE_STA);
  tab5_mem_marco("esp_wifi_init + netif");

  // Modem sleep: o C6 desliga o radio entre beacons. E economia grande e sem
  // contrapartida para o nosso uso (nao somos servidor, ninguem nos procura) -
  // A MENOS que alguem tenha pedido o receptor ligado (ver ECONOMIA DO RADIO).
  s_ps_aplicado = -1;   // stack nova: o C6 nao sabe de nada ainda
  aplicar_economia();

  // CONFIRMA O ENLACE COM O C6 - e o que cancela a reversao automatica.
  //
  // Se o C6 estiver rodando firmware NOSSO recem-gravado, ele subiu com uma
  // carencia armada: sem este aviso dentro do prazo, ele mesmo aponta o boot de
  // volta para a imagem anterior e reinicia. Este send e a prova de que o enlace
  // SDIO fechou e o host esta falando.
  //
  // POR ULTIMO, e por causa do relogio. O RPC sincrono do esp_hosted espera ate
  // 5 s por resposta (DEFAULT_RPC_RSP_TIMEOUT), e o firmware de fabrica 1.4.1
  // nao conhece esta mensagem - entao com ele a chamada gasta os 5 s e falha.
  // No comeco de subir_pilha() isso atrasaria o radio inteiro em 5 s a cada
  // boot; aqui no fim, o WiFi ja esta configurado e a espera nao segura nada.
  // Com o nosso firmware no C6 a resposta e imediata e o custo some.
  eh_host_feat_peer_data_init();
  if (eh_host_peer_data_send(C6_MSG_HOST_VIVO, nullptr, 0) == ESP_OK) {
    s_c6_nosso = true;
    ESP_LOGI(TAG, "C6 com o firmware do M5tabOS (ESP-NOW disponivel)");
  } else {
    ESP_LOGI(TAG, "C6 com o firmware de fabrica (WiFi normal; sem ESP-NOW)");
  }

  return true;
}

// A pilha acabou de subir: avisa quem espera o enlace. O sono do C6 (que pode
// estar em FALHOU) ouve o aviso DE_PE do gerente.
static void pilha_subiu(void)
{
  s_pilha_de_pe = true;
  s_repor = false;   // pilha nova: nada do sono a repor
  if (s_ao_subir) { s_ao_subir(); }   // quem espera o enlace acorda agora
}

// O ENLACE COM O C6 MORREU DE VEZ (aviso PERDIDO do gerente). Ja desmontado
// por ele; aqui o Wi-Fi para de se achar "de pe" por um transporte morto
// (cada RPC esperaria 5 s) e vai para FALHOU, de onde a retomada sobe a pilha
// do zero. Na tarefa do Wi-Fi, que pede o enlace ao gerente do esp_hosted
// (hal/tab5_c6_enlace.cpp).
static void tratar_enlace_caiu(void)
{
  if (!s_pilha_de_pe) { return; }
  // Aviso velho: o LIGAR desta tarefa ja trouxe um enlace novo depois da FALHA (o gerente e serial).
  if (tab5_c6_enlace_vivo()) { ESP_LOGI(TAG, "aviso de queda antigo - o enlace ja esta de pe"); return; }
  // Quem perde o enlace nao reconecta por queda (o SO_RADIO e do ESP-NOW: fica).
  if (s_modo != MODO_SO_RADIO) { s_modo = MODO_PARADO; }
  s_pilha_de_pe = false;
  s_repor = false;
  s_c6_nosso    = false;
  s_radio_ativo = false;
  s_rssi = TAB5_WIFI_RSSI_DESCONHECIDO;
  strcpy(s_ip, "0.0.0.0");
  guardar_ap(nullptr);
  // FALHOU ANTES dos eventos: o tratador (outra tarefa) os ve e nao o apaga.
  s_estado = TAB5_WIFI_FALHOU;
  // A retomada (subida fria, com reset do C6 pelo pino) comeca JA, e nao em RETOMAR_MIN_MS:
  // e ela que recupera o C6 que nao voltou de um sono; antes o Wi-Fi ficava ~35 s fora.
  s_retomar_passo = RETOMAR_MIN_MS / 2;   // dobra para o minimo se esta tambem falhar
  s_retomar_ms = (uint32_t)pdTICKS_TO_MS(xTaskGetTickCount());
  // Os eventos que o C6 nao vai mais mandar: quem os posta e a FSM do esp_hosted
  // (STA_DISCONNECTED se estava associado, depois STA_STOP, que tira o netif do
  // lwIP - sem ele, o proximo STA_START da "netif already added") e zera o estado
  // do app, mesmo com o keep ligado.
  eh_host_wifi_drop_app_state();
  ESP_LOGE(TAG, "enlace com o C6 perdido - a retomada sobe a pilha de novo (ou 'wifi ligar')");
}

// ---------------------------------------------------------------------------
// A REPOSICAO DEPOIS DO ACORDAR. O C6 dorme associado ao roteador e o gerente o
// traz sem reset (ACORDAR), depois de um esp_hosted_deinit ao dormir. Quem guarda o
// estado do app nesse meio tempo e a FSM da estacao do esp_hosted 3.1.0
// (eh_host_sta_fsm.c, mudanca 7 do M5TABOS_MUDANCAS.md):
//  - eh_host_wifi_keep_app_state(true), ligado pelo gerente no boot: o deinit do
//    esp_hosted nao derruba o estado do app (o Wi-Fi do app continua "iniciado", o
//    netif continua no lwIP, nenhum STA_START repetido);
//  - eh_host_wifi_check_cp_link() no ACORDOU (abaixo): pergunta ao C6 se ainda tem a
//    associacao; se o roteador sumiu com ele dormindo, a FSM posta STA_DISCONNECTED ao
//    app e o tratador de eventos reconecta como sempre;
//  - eh_host_wifi_drop_app_state() na queda do enlace (tratar_enlace_caiu) e na subida
//    fria do gerente (C6 resetado): a FSM posta as bordas e zera o estado.
// ---------------------------------------------------------------------------

// Faz a reposicao pendente. So na tarefa do Wi-Fi (faz RPC). Segura uma referencia: o sono nao
// desce no meio. Sem referencia (o C6 dormiu de novo, ou caiu) a bandeira fica: o proximo ACORDOU repoe.
static void repor_se_preciso(void)
{
  if (!s_repor.load()) { return; }
  if (!s_pilha_de_pe) { s_repor = false; return; }   // sem pilha nao ha app a repor (a subida refaz tudo)
  // O gerente avisa ACORDOU um instante ANTES de o estado virar DE_PE (publicar_de_pe, para ninguem
  // usar o enlace antes desta reposicao). Se esta tarefa chegou nesse instante, espera ele passar.
  for (int i = 0; i < 50 && tab5_c6_enlace_estado() == TAB5_C6_ENLACE_SUBINDO; ++i) { vTaskDelay(pdMS_TO_TICKS(10)); }
  if (!tab5_c6_enlace_tentar_usar()) { return; }
  s_repor = false;
  // A QUEDA PERDIDA: se o roteador sumiu com o C6 dormindo, a mensagem dele chegou antes
  // de o P4 ter os tratadores de volta e se perdeu. O check_cp_link pergunta ao C6; sem
  // associacao, a FSM posta STA_DISCONNECTED ao app (o fluxo normal: tenta, desiste, a
  // retomada procura a rede guardada mais forte). Um RPC que falha nao prova nada.
  if (s_estado == TAB5_WIFI_CONECTADO) { (void)eh_host_wifi_check_cp_link(); }
  tab5_c6_enlace_soltar();
  ESP_LOGI(TAG, "reposicao depois do acordar feita");
}

// O ENLACE PRONTO PARA MEXER NO RADIO. Antes do comando: acorda o C6 se ele dorme, faz a
// reposicao pendente (check do enlace) e SEGURA uma referencia ate o fim do comando. Sem pilha nao
// faz nada; sem enlace segue assim mesmo (os RPCs falham sozinhos, como antes). NUNCA em volta de
// subir_pilha.
// 30 s: o pior caso do ACORDAR no esp_hosted 3.1.0 e ~24 s (antes 20 s).
#define PRAZO_ENLACE_RADIO_MS 30000
struct uso_radio_t {
  bool contou = false;
  uso_radio_t()
  {
    if (!s_pilha_de_pe) { return; }
    contou = tab5_c6_enlace_usar(PRAZO_ENLACE_RADIO_MS) == TAB5_C6_ENLACE_OK;
    if (contou) { repor_se_preciso(); }
    // Sem referencia o comando segue (os RPCs falham sozinhos), mas a reposicao pode faltar:
    // deixa rastro.
    else { ESP_LOGW(TAG, "radio sem referencia do enlace - reposicao pode faltar"); }
  }
  ~uso_radio_t() { if (contou) { tab5_c6_enlace_soltar(); } }
  uso_radio_t(const uso_radio_t&) = delete;
  uso_radio_t& operator=(const uso_radio_t&) = delete;
};

// UM PEDIDO DE CONEXAO AO C6, com a hora anotada para o vigia do CONECTANDO
// (vigiar_conectando): ele mede desde o ULTIMO pedido, e nao desde a primeira
// vez que viu o estado - antes, se a tarefa nao olhasse o estado entre uma
// conexao e outra, sobrava a hora velha e o vigia desistia 20 ms depois de um
// connect novo ("60 s conectando sem resposta", visto no teste do 6b2c1).
// So a tarefa do Wi-Fi chama (todo connect e daqui, com uso_radio_t).
// (s_conectar_ms fica la em cima, junto do ao_evento, que tambem o anota.)
static void conectar_agora(void)
{
  s_conectar_ms = (uint32_t)pdTICKS_TO_MS(xTaskGetTickCount());
  esp_wifi_connect();
}

// O connect pedido pelo STA_START (ver pedir_a_tarefa). Pode ter mudado desde o evento (desligar, so
// radio, enlace caiu): so conecta quem ainda quer.
static void tratar_conectar(void)
{
  if (!s_conectar_pendente.exchange(false)) { return; }
  if (!s_pilha_de_pe || s_modo != MODO_CONECTAR || s_estado != TAB5_WIFI_CONECTANDO) { return; }
  uso_radio_t uso;   // ver uso_radio_t
  conectar_agora();
}
// A reconexao depois de uma queda: a pausa de 1 s entre tentativas (o roteador recusou, o sinal
// piscou), fora da tarefa de eventos. Se nesse meio tempo pediram para descer, nao reconecta.
static void tratar_reconectar(void)
{
  if (!s_reconectar_pendente.exchange(false)) { return; }
  vTaskDelay(pdMS_TO_TICKS(1000));
  if (s_modo == MODO_CONECTAR && s_estado == TAB5_WIFI_CONECTANDO) {
    uso_radio_t uso;   // ver uso_radio_t
    conectar_agora();
  }
}

// Manda s_ssid/s_senha ao C6 (a rede escolhida por usar_rede).
static void aplicar_config(void)
{
  wifi_config_t wc = { };
  strncpy((char*)wc.sta.ssid,     s_ssid,  sizeof(wc.sta.ssid)     - 1);
  strncpy((char*)wc.sta.password, s_senha, sizeof(wc.sta.password) - 1);
  wc.sta.listen_interval = LISTEN_INTERVAL;   // so vale em WIFI_PS_MAX_MODEM (repouso)
  esp_wifi_set_config(WIFI_IF_STA, &wc);
}

static void tratar_ligar(void)
{
  if (s_estado == TAB5_WIFI_CONECTADO || s_estado == TAB5_WIFI_CONECTANDO) { return; }

  s_estado = TAB5_WIFI_SUBINDO;

  // Credenciais PRIMEIRO, antes de subir a stack. Duas razoes, e a segunda foi
  // aprendida na marra:
  //
  // 1. Se nao ha wifi.txt, nem vale acordar o C6 - poupa energia e o usuario ve
  //    o motivo na hora, em vez de esperar a negociacao inteira para falhar.
  // 2. Ler as credenciais MONTA O CARTAO, e montar o cartao mexe no SDMMC. Com
  //    o cartao no slot 0 e o C6 no slot 1 isso deixou de derrubar o link
  //    (ver o comentario grande em tab5_sd.cpp), mas fazer o acesso ao cartao
  //    ANTES de o link existir remove a sobreposicao por completo. Defesa em
  //    profundidade: se um dia alguem mexer nos slots, aqui ainda nao quebra.
  if (!ler_credenciais()) { s_estado = TAB5_WIFI_SEM_CREDENCIAL; return; }

  if (!s_pilha_de_pe)
  {
    if (!subir_pilha()) {
      // Preserva C6_MUDO: ele diz O QUE fazer (regravar o coprocessador), e
      // "falhou" mandaria o usuario conferir a senha para sempre.
      if (s_estado != TAB5_WIFI_C6_MUDO) { s_estado = TAB5_WIFI_FALHOU; }
      return;
    }
    pilha_subiu();
  }

  uso_radio_t uso;   // o C6 acordado e a reposicao feita antes de ligar o radio

  s_tentativas = 0;
  const modo_t depois = (s_modo == MODO_SO_RADIO) ? MODO_SO_RADIO : MODO_CONECTAR;

  // A REDE MAIS FORTE ENTRE AS CONHECIDAS. Com mais de uma rede guardada,
  // procura antes de conectar: o radio sobe SEM conectar (o modo PROCURAR
  // segura o STA_START), procura, e so entao escolhe. Com uma so, ou se a
  // procura falhar, vai direto na primeira (pode ser uma rede oculta).
  s_modo = MODO_PROCURAR;
  esp_err_t err = esp_wifi_start();
  s_radio_ativo = (err == ESP_OK);
  if (err != ESP_OK && err != ESP_ERR_WIFI_CONN) {
    s_modo = MODO_PARADO;
    ESP_LOGE(TAG, "esp_wifi_start: %s", esp_err_to_name(err));
    s_estado = TAB5_WIFI_FALHOU;
    return;
  }
  if (procurar_redes()) {
    const int r = melhor_conhecida();
    if (r >= 0) { usar_rede(r); ESP_LOGI(TAG, "rede conhecida mais forte: \"%s\"", s_ssid); }
    else        { ESP_LOGW(TAG, "nenhuma rede conhecida a vista - tentando \"%s\"", s_ssid); }
  }
  s_modo = depois;

  aplicar_config();
  if (s_modo == MODO_SO_RADIO) { s_estado = TAB5_WIFI_DESLIGADO; return; }   // ESP-NOW em canal fixo: sem roteador
  s_estado = TAB5_WIFI_CONECTANDO;
  conectar_agora();
}

static bool ligado_ou_ligando(void)
{
  return s_estado == TAB5_WIFI_CONECTADO || s_estado == TAB5_WIFI_CONECTANDO || s_estado == TAB5_WIFI_SUBINDO;
}

// A PROCURA ACHOU UMA CONHECIDA E O USUARIO QUER WIFI, mas nao ha conexao (a
// desistencia parou o radio, ou ele estava fora do alcance): conecta nela. O
// radio precisa estar iniciado. true = conectando.
static bool conectar_conhecida_vista(void)
{
  if (!s_querer || s_modo == MODO_SO_RADIO || ligado_ou_ligando()) { return false; }
  const int r = melhor_conhecida();
  if (r < 0) { return false; }
  usar_rede(r);
  aplicar_config();
  s_tentativas = 0;
  s_modo = MODO_CONECTAR;
  s_radio_ativo = true;
  s_estado = TAB5_WIFI_CONECTANDO;
  ESP_LOGI(TAG, "rede conhecida a vista: conectando em \"%s\"", s_ssid);
  conectar_agora();
  return true;
}

// PROCURA (pedida pela tela, ou a retomada). Conectado, procura sem soltar a
// rede. Sem conexao: se aparece uma conhecida e o WiFi esta ligado em
// Ajustes, conecta nela; senao, o radio que foi ligado so para procurar e
// desligado de novo.
static void tratar_procurar(void)
{
  s_procurando = true;
  ++s_redes_ver;
  if (s_pilha_de_pe) {
    uso_radio_t uso;   // ver uso_radio_t
    const bool estava = s_radio_ativo;
    const modo_t antes = s_modo;
    if (!estava) { s_modo = MODO_PROCURAR; esp_wifi_start(); }
    if (!procurar_redes()) { ESP_LOGW(TAG, "procura de redes recusada (conectando?)"); }
    s_modo = antes;
    const bool conectou = conectar_conhecida_vista();   // conectando: o radio fica
    if (!estava && !conectou) {
      if (s_modo == MODO_SO_RADIO || ligado_ou_ligando()) { s_radio_ativo = true; }
      else                                   { esp_wifi_stop(); }
    }
  }
  s_procurando = false;
  ++s_redes_ver;
  ++s_procuras_feitas;
}

// Chamada a cada volta da tarefa. Age quando o WiFi esta LIGADO EM AJUSTES e,
// mesmo assim, sem rede nem tentativa em andamento: depois de uma desistencia
// (FALHOU) ou de qualquer caminho que tenha deixado o estado em DESLIGADO sem
// o usuario pedir (s_querer continua de pe). Ligado, conectando ou sem rede
// guardada cancela a agenda (a proxima vez recomeca do passo curto).
//
// ACORDAR A TELA PROCURA NA HORA: quem acende o Tab5 quer a rede agora, e
// nao no fim de um passo de ate 5 min que comecou longe de casa.
static void retomar_se_preciso(void)
{
  static bool dormia = false;
  const bool dorme = tab5_power_em_repouso();
  const bool acordou = dormia && !dorme;
  dormia = dorme;
  if (!s_querer || s_modo == MODO_SO_RADIO
   || (s_estado != TAB5_WIFI_FALHOU && s_estado != TAB5_WIFI_DESLIGADO)) {
    s_retomar_ms = 0;
    return;
  }
  const uint32_t agora = (uint32_t)pdTICKS_TO_MS(xTaskGetTickCount());
  if (acordou) {
    s_retomar_passo = RETOMAR_MIN_MS / 2;   // dobra para o minimo logo abaixo
    s_retomar_ms = agora;
  } else if (!s_retomar_ms) {
    s_retomar_passo = RETOMAR_MIN_MS;
    s_retomar_ms = agora + s_retomar_passo;
    return;
  }
  if ((int32_t)(agora - s_retomar_ms) < 0) { return; }
  ESP_LOGI(TAG, "retomada: procurando redes conhecidas");
  // Sem a pilha (o enlace morreu): sobe tudo do zero; o modo de subida sem
  // reset so vale no ACORDAR do gerente, entao aqui o esp_hosted da o pulso de
  // reset no C6 sozinho.
  if (s_pilha_de_pe) { tratar_procurar(); } else { tratar_ligar(); }
  s_retomar_passo = s_retomar_passo * 2 > RETOMAR_MAX_MS ? RETOMAR_MAX_MS : s_retomar_passo * 2;
  s_retomar_ms = agora + s_retomar_passo;
}

// TROCA PARA A REDE s_alvo (ja conhecida - quem pede gravou antes).
static void tratar_trocar(void)
{
  const int r = achar_rede(s_alvo);
  if (r < 0) { return; }
  usar_rede(r);
  if (!s_pilha_de_pe) { tratar_ligar(); return; }
  uso_radio_t uso;   // ver uso_radio_t
  s_tentativas = 0;
  s_modo = MODO_CONECTAR;
  // CONECTANDO antes do disconnect: e o que faz ao_evento reconhecer a queda
  // da rede antiga, que pode chegar antes desta funcao terminar.
  s_estado = TAB5_WIFI_CONECTANDO;
  if (!s_radio_ativo) {
    aplicar_config();
    s_radio_ativo = (esp_wifi_start() == ESP_OK);   // STA_START conecta
  } else {
    esp_wifi_disconnect();      // a queda da rede antiga nao conta (ver ao_evento)
    aplicar_config();
    conectar_agora();
  }
  ESP_LOGI(TAG, "trocando para \"%s\"", s_ssid);
}

// SO RADIO: solta o roteador e deixa o radio livre para outro canal. O
// esp_wifi_start() cobre o caso de o radio ter sido parado (desistencia longe
// do roteador): o ESP-NOW precisa dele INICIADO, so nao associado.
// SO O ENLACE COM O C6, SEM ROTEADOR. Quem precisa do C6 mas nao
// do WiFi - o Bluetooth - sobe a stack por aqui. Mesmo caminho do LIGAR
// (subir_pilha, na tarefa do WiFi, que pede o enlace ao gerente do esp_hosted), sem ler
// credencial e sem esp_wifi_start: o estado do WiFi continua o que era.
static void tratar_pilha(void)
{
  if (s_pilha_de_pe) { return; }
  if (subir_pilha()) {
    pilha_subiu();
  } else if (s_estado != TAB5_WIFI_C6_MUDO) {
    ESP_LOGE(TAG, "pilha do C6 nao subiu - quem pediu (Bluetooth) fica sem radio");
  }
}

static void tratar_so_radio(void)
{
  if (!s_pilha_de_pe) { return; }
  uso_radio_t uso;   // ver uso_radio_t
  s_modo = MODO_SO_RADIO;
  s_tentativas = 0;
  esp_wifi_start();       // ja iniciado: erro benigno
  s_radio_ativo = true;
  esp_wifi_disconnect();
  s_rssi = TAB5_WIFI_RSSI_DESCONHECIDO;
  strcpy(s_ip, "0.0.0.0");
  s_estado = TAB5_WIFI_DESLIGADO;
  ESP_LOGI(TAG, "so radio: roteador solto, radio de pe (ESP-NOW em canal proprio)");
}

static void tratar_roteador(void)
{
  if (!s_pilha_de_pe) { return; }
  // Ja conectando ou conectado (uma rede escolhida em Ajustes chegou antes):
  // conectar de novo so atrapalharia a tentativa em andamento.
  if (s_modo == MODO_CONECTAR && ligado_ou_ligando()) { return; }
  uso_radio_t uso;   // ver uso_radio_t
  s_modo = MODO_CONECTAR;
  s_tentativas = 0;
  esp_wifi_start();
  s_radio_ativo = true;
  s_estado = TAB5_WIFI_CONECTANDO;
  conectar_agora();
  ESP_LOGI(TAG, "voltando ao roteador");
}

static void tratar_desligar(void)
{
  if (!s_pilha_de_pe) { s_estado = TAB5_WIFI_DESLIGADO; return; }
  uso_radio_t uso;   // ver uso_radio_t

  // O SO_RADIO e escolha do ESP-NOW (canal fixo): sobrevive a desligar e
  // religar, e nunca reconecta sozinho - para o evento, vale o mesmo que PARADO.
  if (s_modo != MODO_SO_RADIO) { s_modo = MODO_PARADO; }
  esp_wifi_disconnect();
  esp_wifi_stop();       // nivel 1: stack e link SDIO seguem de pe
  s_radio_ativo = false;

  s_rssi   = TAB5_WIFI_RSSI_DESCONHECIDO;
  strcpy(s_ip, "0.0.0.0");
  // Preserva FALHOU/SEM_CREDENCIAL: quando a parada veio de uma desistencia, o
  // motivo tem que continuar na tela. Sobrescrever por DESLIGADO faria parecer
  // que o usuario desligou - e ele ficaria sem saber que a senha esta errada.
  if (s_estado != TAB5_WIFI_FALHOU && s_estado != TAB5_WIFI_SEM_CREDENCIAL
   && s_estado != TAB5_WIFI_C6_MUDO) {
    s_estado = TAB5_WIFI_DESLIGADO;
  }
  ESP_LOGI(TAG, "WiFi desligado (o C6 segue alimentado, religa rapido)");
}

// CONECTANDO SEM FIM. Cada tentativa termina num evento (IP ou queda), e e a
// queda que conta as tentativas ate a desistencia. Se o esp_wifi_connect for
// recusado ou o evento se perder no caminho do C6, nenhum dos dois vem: o
// estado ficava em CONECTANDO para sempre, sem desistir e sem retomada.
// 60 s cobrem com folga as 6 tentativas (~4 s cada, com a pausa).
#define CONECTANDO_PRAZO_MS 60000u
static void vigiar_conectando(void)
{
  if (s_estado != TAB5_WIFI_CONECTANDO || s_modo != MODO_CONECTAR) { return; }
  // Desde o ultimo pedido de conexao (conectar_agora): cada tentativa renova o
  // prazo; so desiste quem pediu e nao ouviu nada (nem IP, nem queda) em 60 s.
  const uint32_t agora = (uint32_t)pdTICKS_TO_MS(xTaskGetTickCount());
  if (agora - s_conectar_ms.load() < CONECTANDO_PRAZO_MS) { return; }
  s_conectar_ms = agora;   // um aviso so; o tratar_desligar abaixo tira do CONECTANDO
  ESP_LOGW(TAG, "%u s conectando sem resposta - desisto; a retomada procura de novo",
           (unsigned)(CONECTANDO_PRAZO_MS / 1000));
  s_estado = TAB5_WIFI_FALHOU;
  tratar_desligar();
}

// A cada volta desta tarefa: repouso, trafego e pedidos decidem o modem sleep
// (ver EM REPOUSO, ECONOMIA MAXIMA e TELA ACESA). aplicar_economia() so vai ao
// C6 quando o modo muda; o RPC ao C6 e daqui.
static void seguir_repouso(void)
{
  if (s_pilha_de_pe && s_estado == TAB5_WIFI_CONECTADO) { aplicar_economia(); }
  else if (s_pilha_de_pe && tab5_power_em_repouso() != s_ps_repouso) { aplicar_economia(); }
}

// O ritmo desta tarefa: com a tela acesa e conectado, 250 ms (o power save
// dinamico precisa ver o trafego chegando); fora disso, os 5 s de sempre.
// WI-FI DESLIGADO DE VERDADE (o usuario nao quer, a pilha nem esta de pe):
// nenhuma das tres conferencias da volta tem o que fazer (retomar, vigiar o
// conectando, seguir o repouso) - so um comando na fila muda isso, e ele
// acorda a tarefa na hora. Antes acordava a cada 5 s para nada (T1, 21/11/2026).
static uint32_t prazo_da_volta_ms(void)
{
  if (!s_querer && !s_pilha_de_pe && s_estado == TAB5_WIFI_DESLIGADO) { return UINT32_MAX; }
  if (tab5_power_em_repouso()) { return tab5_batida_falta_ms(TAB5_BATIDA_MS); }   // junto com os outros (T1)
  return (s_estado == TAB5_WIFI_CONECTADO) ? 250 : 5000;
}

static void vTaskWifi(void*)
{
  comando_t c;
  // REGRA: todo esp_wifi_start/stop/connect fora dos tratar_* com uso_radio_t volta o panico
  // "netif already added" depois de um acordar do C6 (a reposicao vem antes, em uso_radio_t).
  for (;;)
  {
    // Espera com prazo em vez de portMAX_DELAY: o prazo e o batimento que
    // atualiza o RSSI. Ir ao C6 pelo SDIO e caro, entao 5s - a barra de status
    // le o cache e nunca vai ao radio.
    if (s_enlace_caiu.exchange(false)) { tratar_enlace_caiu(); }
    repor_se_preciso();   // a queda primeiro; depois o que o acordar do C6 deixou por repor
    tratar_conectar();    // pedidos do ao_evento cuja mensagem se perdeu (fila cheia): a bandeira vale
    tratar_reconectar();
    const uint32_t prazo = prazo_da_volta_ms();
    if (xQueueReceive(s_fila, &c, prazo == UINT32_MAX ? portMAX_DELAY : pdMS_TO_TICKS(prazo)) == pdTRUE)
    {
      if      (c == CMD_LIGAR)    { tratar_ligar(); }
      else if (c == CMD_SO_RADIO) { tratar_so_radio(); }
      else if (c == CMD_ROTEADOR) { tratar_roteador(); }
      else if (c == CMD_ECONOMIA) { if (s_pilha_de_pe) { aplicar_economia(); } }
      else if (c == CMD_PILHA)    { tratar_pilha(); }
      else if (c == CMD_PROCURAR) { tratar_procurar(); }
      else if (c == CMD_TROCAR)   { tratar_trocar(); }
      else if (c == CMD_ENLACE_CAIU) { if (s_enlace_caiu.exchange(false)) { tratar_enlace_caiu(); } }
      else if (c == CMD_ENLACE_VOLTOU) { repor_se_preciso(); }   // so repoe: nunca cai no ramo que desliga
      else if (c == CMD_RECONECTAR) { tratar_reconectar(); }
      else if (c == CMD_CONECTAR)   { tratar_conectar(); }   // ANTES do else final: senao todo STA_START desligaria o Wi-Fi
      else                        { tratar_desligar(); }
      vigiar_conectando();
      retomar_se_preciso();
      seguir_repouso();
      continue;
    }
    vigiar_conectando();
    retomar_se_preciso();
    seguir_repouso();

    // Em repouso ninguem ve a barra: medir o sinal seria uma ida ao C6 pelo
    // SDIO a cada 5 s para nada. Ao acordar, a proxima volta mede. E so a
    // cada 5 s: a volta e de 250 ms com a tela acesa (power save dinamico).
    static uint32_t s_rssi_ms = 0;
    if (s_estado == TAB5_WIFI_CONECTADO && !tab5_power_em_repouso()
     && agora_ms() - s_rssi_ms >= 5000)
    {
      s_rssi_ms = agora_ms();
      wifi_ap_record_t ap = { };
      const esp_err_t err = esp_wifi_sta_get_ap_info(&ap);

      // O mesmo registro alimenta o cache de tab5_wifi_ap().
      guardar_ap(err == ESP_OK && ap.rssi != 0 ? &ap : nullptr);

      if (err != ESP_OK)
      {
        s_rssi = TAB5_WIFI_RSSI_DESCONHECIDO;
      }
      else if (ap.rssi == 0)
      {
        // ZERO NAO E UM SINAL FORTE, E SIM UM CAMPO NAO PREENCHIDO.
        //
        // 0 dBm seriam 1mW chegando na antena - so encostando no roteador. Na
        // pratica um WiFi util vive entre -40 e -85 dBm. Quando o C6 devolve
        // zero e porque a resposta do RPC veio vazia, e mostrar "0 dBm" na tela
        // seria pior que nao mostrar nada: parece sinal maximo.
        //
        // Suspeito do descasamento de firmware que aparece no boot
        // ("esp-hosted fw versions: host=3.0.6 coprocessor=0.0.0"). Este log,
        // uma vez a cada troca de estado, e o que vai confirmar ou desmentir.
        if (s_rssi != TAB5_WIFI_RSSI_DESCONHECIDO) {
          ESP_LOGW(TAG, "o C6 devolveu RSSI=0 (campo nao preenchido) - "
                        "mostrando como indisponivel");
        }
        s_rssi = TAB5_WIFI_RSSI_DESCONHECIDO;
      }
      else
      {
        s_rssi = ap.rssi;
      }
    }
  }
}

// ---------------------------------------------------------------------------
// API
// ---------------------------------------------------------------------------
// AVISOS DO GERENTE (tab5_c6_enlace_ouvir). Rodam NA TAREFA DELE: nada de esperar. PERDIDO: o enlace
// morreu. ACORDOU: o C6 voltou associado e ha travas do esp_hosted a repor (so na tarefa do Wi-Fi,
// que faz RPC). A bandeira e o aviso de verdade; o item na frente da fila (espera 0) so acorda a
// tarefa. Se a fila estiver cheia, a tarefa esta ocupada e ve a bandeira na proxima volta.
static void ao_aviso_do_enlace(tab5_c6_enlace_aviso_t a, const tab5_c6_enlace_aviso_dados_t*)
{
  if (!s_fila) { return; }
  if (a == TAB5_C6_ENLACE_AVISO_ACORDOU) {
    if (!s_repor.exchange(true)) { comando_t c = CMD_ENLACE_VOLTOU; xQueueSendToFront(s_fila, &c, 0); }
    return;
  }
  if (a != TAB5_C6_ENLACE_AVISO_PERDIDO) { return; }
  s_enlace_caiu = true;
  comando_t c = CMD_ENLACE_CAIU;
  xQueueSendToFront(s_fila, &c, 0);
}

void tab5_wifi_iniciar(void)
{
  // ---------------------------------------------------------------------
  // CALA O DILUVIO DO SDIO. Nasceu.
  // ---------------------------------------------------------------------
  // Quando o enlace com o C6 morre, a tarefa interna do esp_hosted continua
  // tentando para sempre e cada tentativa loga DUAS linhas em nivel ERROR:
  //
  //   E (23294) eh_sdio: sdio_get_tx_buffer_num: err: 263
  //   E (23295) sdmmc_io: sdmmc_io_rw_extended: sdmmc_send_cmd returned 0x107
  //
  // Sao milhares por segundo. O console fica inutilizavel - nao da para ler o
  // que aconteceu ANTES nem digitar um comando para diagnosticar, justamente
  // quando voce mais precisa. Foi o que aconteceu na primeira tentativa de
  // gravar firmware no C6: o log que explicaria a falha foi soterrado pela
  // consequencia dela.
  //
  // A primeira linha ja diz tudo; da milesima em diante e ruido que ATRAPALHA.
  // Silenciamos as duas etiquetas e assumimos a responsabilidade de contar a
  // historia por conta propria - ver o aviso unico em subir_pilha() e o
  // comando "log", que devolve o barulho quando voce quiser ver o cru.
  //
  // Isto NAO esconde defeito: 0x107 e ESP_ERR_TIMEOUT, e "o C6 nao responde" e
  // uma informacao so, nao dez mil.
  esp_log_level_set("eh_sdio",  ESP_LOG_NONE);
  esp_log_level_set("sdmmc_io", ESP_LOG_NONE);

  // O CICLO DE SONO DO C6 (~10 s): o esp_hosted desmonta e remonta o enlace e
  // cada etapa vira uma linha I (~20 por ciclo, soterrando o log do cartao).
  // Aviso e erro continuam; "c6enlace", "c6sono" e "wifi" (as que resumem o
  // ciclo) NAO sao silenciadas.
  esp_log_level_set("eh_auto_init",     ESP_LOG_WARN);
  esp_log_level_set("eh_wifi_itwt",     ESP_LOG_WARN);
  esp_log_level_set("eh_mcu_transport", ESP_LOG_WARN);
  esp_log_level_set("eh_host_port_sdio", ESP_LOG_WARN);
  esp_log_level_set("eh_wifi",          ESP_LOG_WARN);   // "rx RPC ..." de cada evento do Wi-Fi
  esp_log_level_set("eh_init_evt",      ESP_LOG_WARN);   // ~16 linhas (chip, capacidades) a cada acordada
  esp_log_level_set("eh_peer_dispatch", ESP_LOG_WARN);   // "register add" a cada acordada

  // "SDMMC host already initialized, skipping init flow": sai a
  // cada montagem do cartao (1x/min: log e registro de energia). O controlador
  // SDMMC e UM so para os dois slots - cartao no 0, C6 no 1 -, o esp_hosted o
  // liga no boot, e a montagem do cartao ve isso e PULA a reinicializacao. E o
  // comportamento CERTO (reinicializar derrubaria o WiFi), e
  // a linha so anuncia isso. Aviso e erro dessa etiqueta continuam saindo.
  esp_log_level_set("sdmmc_periph", ESP_LOG_WARN);

  s_fila = xQueueCreate(6, sizeof(comando_t));
  tab5_c6_enlace_ouvir(ao_aviso_do_enlace);
  s_trava_redes = xSemaphoreCreateRecursiveMutex();

  // Prioridade 3: abaixo da interface (4), para que subir o WiFi nunca engasgue
  // o toque nem o desenho. Acima do registro (1), porque uma associacao que
  // demora a responder atrasa o indicador na barra.
  //
  // STACK DE 6 KB. Com o C6 de volta, a subida da stack
  // (esp_hosted: transporte SDIO, RPC, auto-init de 'peer_data' e 'wifi')
  // roda INTEIRA nesta tarefa, e o monitor viu 4096 chegar a 228 bytes
  // livres na primeira conexao. Com 8 KB, dois dias de pilhas-*.csv (varias
  // subidas, conexoes e reconexoes) deram pico de ~4,3 KB. 6 KB e o pico
  // mais ~40%; estouro aqui reinicia o aparelho no meio de uma reconexao,
  // entao nao desca disto sem nova medicao.
  {
    TaskHandle_t h = nullptr;
    xTaskCreatePinnedToCore(vTaskWifi, "wifi", 6144, nullptr, 3, &h, tskNO_AFFINITY);
    tab5_dono_registrar(h, DONO_SERVICO, "WiFi");   // ver hal/tab5_donos.hpp
  }

  // Anuncia-se no boot. Sem esta linha o servico sobe invisivel, e um log de
  // boot em que o WiFi simplesmente nao aparece nao distingue "esta desligado
  // porque o usuario quer" de "a tarefa nem foi criada". A VONTADE do usuario
  // quem loga e o kernel, ao decidir ligar ou nao (ver sistema_iniciar) - o
  // HAL nao pergunta a um servico so para uma linha de log (auditoria de
  // camadas).
  ESP_LOGI(TAG, "servico no ar (radio desligado ate alguem pedir)");
}

void tab5_wifi_ligar(void)
{
  s_querer = true;
  tab5_power_radio(true);        // I2C - por isso so da tarefa de interface
  comando_t c = CMD_LIGAR;
  xQueueSend(s_fila, &c, 0);
}

void tab5_wifi_garantir_pilha(void)
{
  if (s_pilha_de_pe) { return; }
  tab5_power_radio(true);        // I2C - mesma regra do ligar
  comando_t c = CMD_PILHA;
  xQueueSend(s_fila, &c, 0);
}

// Aviso do gerente de energia (ouvinte wifi): o repouso mudou. Nao bloqueia:
// so enfileira o CMD_ECONOMIA, e a tarefa do Wi-Fi reavalia o modem sleep ja
// (antes so via a mudanca na proxima volta, ate 5 s depois).
void tab5_wifi_cutucar(void)
{
  if (s_fila) { comando_t c = CMD_ECONOMIA; xQueueSend(s_fila, &c, 0); }
}

void tab5_wifi_desligar(void)
{
  // O trilho continua ligado de proposito (nivel 1). Quando formos ao nivel 3,
  // o corte entra AQUI, e nao la na tarefa - ela nao pode tocar I2C.
  s_querer = false;
  comando_t c = CMD_DESLIGAR;
  xQueueSend(s_fila, &c, 0);
}

void tab5_wifi_definir_credenciais(const char* ssid, const char* senha)
{
  // So RAM: entra (ou atualiza) na lista de conhecidas e vira a rede em uso.
  if (!ssid || !ssid[0]) { return; }
  trava_redes_t trava;
  const bool aberta = (!senha || senha[0] == 0 || strcmp(senha, "-") == 0);
  int i = achar_rede(ssid);
  if (i < 0) {
    if (s_n_redes >= TAB5_WIFI_MAX_REDES) { i = TAB5_WIFI_MAX_REDES - 1; }   // cheia: sai a ultima
    else                                  { i = s_n_redes++; }
  }
  snprintf(s_redes[i].ssid, sizeof(s_redes[0].ssid), "%s", ssid);
  s_redes[i].aberta = aberta;
  snprintf(s_senhas[i], sizeof(s_senhas[0]), "%s", aberta ? "" : senha);
  usar_rede(i);
  s_lido = true;
  ++s_redes_ver;
  ESP_LOGI(TAG, "rede \"%s\" guardada (%d conhecida(s))", ssid, s_n_redes);
}

bool tab5_wifi_gravar_credenciais(const char* ssid, const char* senha)
{
  if (!ssid || ssid[0] == 0) { return false; }
  trava_redes_t trava;
  // Garante a lista do cartao em RAM antes de reescrever o arquivo - senao a
  // rede nova apagaria as outras. Sem cartao, a rede vale nesta sessao e o
  // arquivo fica como esta (escrever_arquivo recusa).
  if (!s_arquivo_lido) { s_lido = false; ler_credenciais(); }
  tab5_wifi_definir_credenciais(ssid, senha);
  // RAM em texto puro; so o ARQUIVO e cifrado.
  return escrever_arquivo();
}

bool tab5_wifi_esquecer(const char* ssid)
{
  trava_redes_t trava;
  // Esquecer so o que da para tirar do ARQUIVO tambem - senao a rede voltaria
  // no proximo boot.
  if (!s_arquivo_lido) { s_lido = false; ler_credenciais(); }
  if (!s_arquivo_lido) { return false; }
  const int i = achar_rede(ssid);
  if (i < 0) { return false; }
  for (int k = i; k + 1 < s_n_redes; ++k) {
    s_redes[k] = s_redes[k + 1];
    memcpy(s_senhas[k], s_senhas[k + 1], sizeof(s_senhas[0]));
  }
  --s_n_redes;
  memset(s_senhas[s_n_redes], 0, sizeof(s_senhas[0]));
  for (int k = 0; k < s_n_vistas; ++k) { s_vistas[k].conhecida = achar_rede(s_vistas[k].ssid) >= 0; }
  ++s_redes_ver;
  return escrever_arquivo();
}

void tab5_wifi_procurar(void)
{
  if (!s_fila) { return; }
  tab5_wifi_garantir_pilha();   // I2C do trilho: da tarefa de interface
  comando_t c = CMD_PROCURAR;
  s_procurando = true;
  xQueueSend(s_fila, &c, 0);
}

// Para o motor de analise de rede (qualquer tarefa): so enfileira se a pilha ja
// esta de pe. Nao chama tab5_wifi_garantir_pilha (que mexe no I2C). Conectado,
// tratar_procurar() nao troca de rede: conectar_conhecida_vista() recusa quando
// ja ha conexao (ligado_ou_ligando).
bool tab5_wifi_procurar_conectado(void)
{
  if (!s_fila || !s_pilha_de_pe) { return false; }
  s_procurando = true;
  comando_t c = CMD_PROCURAR;
  xQueueSend(s_fila, &c, 0);
  return true;
}

bool tab5_wifi_ap(tab5_wifi_ap_t* out)
{
  trava_redes_t trava;
  if (!out || !s_ap_ok || s_estado != TAB5_WIFI_CONECTADO) { return false; }
  *out = s_ap;
  return true;
}

int tab5_wifi_vizinhas(tab5_wifi_vizinha_t* dest, int max)
{
  trava_redes_t trava;
  const int n = s_vizinhas && dest ? (s_n_vizinhas < max ? s_n_vizinhas : max) : 0;
  if (n > 0) { memcpy(dest, s_vizinhas, sizeof(tab5_wifi_vizinha_t) * (size_t)n); }
  return n;
}

uint32_t tab5_wifi_procuras_feitas(void) { return s_procuras_feitas.load(); }

void tab5_wifi_conectar(const char* ssid)
{
  if (!s_fila || !ssid) { return; }
  snprintf(s_alvo, sizeof(s_alvo), "%s", ssid);
  s_querer = true;   // escolher uma rede e pedir WiFi
  comando_t c = CMD_TROCAR;
  xQueueSend(s_fila, &c, 0);
}

bool     tab5_wifi_procurando(void)  { return s_procurando; }
int      tab5_wifi_n_vistas(void)    { return s_n_vistas; }
bool     tab5_wifi_vista(int i, tab5_wifi_visto_t* out)
{
  trava_redes_t trava;
  if (!out || i < 0 || i >= s_n_vistas) { return false; }
  *out = s_vistas[i];
  return true;
}
int      tab5_wifi_n_conhecidas(void) { return s_n_redes; }
bool     tab5_wifi_conhecida(const char* ssid) { return achar_rede(ssid) >= 0; }
uint32_t tab5_wifi_redes_versao(void) { return s_redes_ver; }

bool tab5_wifi_rede_guardada(int i, char* ssid, size_t tam_ssid, char* senha, size_t tam_senha)
{
  trava_redes_t trava;
  if (i < 0 || i >= s_n_redes) { return false; }
  snprintf(ssid, tam_ssid, "%s", s_redes[i].ssid);
  snprintf(senha, tam_senha, "%s", s_redes[i].aberta ? "" : s_senhas[i]);
  return true;
}

bool tab5_wifi_cifrar_texto(const char* claro, char* hex, size_t tam_hex) { return cifrar_senha(claro, hex, tam_hex); }
bool tab5_wifi_decifrar_texto(const char* hex, char* claro, size_t tam_claro, bool* legado) { return decifrar_senha(hex, claro, tam_claro, legado); }

bool tab5_wifi_pilha_de_pe(void) { return s_pilha_de_pe; }
void tab5_wifi_ao_subir(void (*fn)(void)) { s_ao_subir = fn; }
// ENLACE COM O C6, que NAO e a mesma coisa que "WiFi de pe".
//
// A diferenca custou caro. Com firmware quebrado no C6, o
// esp_hosted_connect_to_slave() passava - transporte SDIO negociado, versoes
// trocadas - e so o esp_wifi_init() morria, porque ele depende de RPC e o RPC
// do coprocessador estava travado. Como s_pilha_de_pe so vira true no FIM de
// subir_pilha(), ele ficava false, e os comandos de recuperacao do C6 (que
// precisam SO do enlace, nao do WiFi) se recusavam a rodar.
//
// Ou seja: o unico caminho para consertar o coprocessador estava trancado
// justamente pelo defeito que ele deveria consertar.
bool tab5_wifi_c6_enlace(void)    { return tab5_c6_enlace_vivo(); }
bool tab5_wifi_c6_nosso(void)     { return s_c6_nosso; }

bool tab5_wifi_c6_versao(uint8_t* maior, uint8_t* menor, uint8_t* correcao)
{
  const uint32_t v = s_c6_versao.load();
  if (!(v & (1u << 24))) { return false; }
  *maior = (uint8_t)(v >> 16);
  *menor = (uint8_t)(v >> 8);
  *correcao = (uint8_t)v;
  return true;
}

void tab5_wifi_host_versao(uint8_t* maior, uint8_t* menor, uint8_t* correcao)
{
  *maior = ESP_HOSTED_VERSION_MAJOR_1;
  *menor = ESP_HOSTED_VERSION_MINOR_1;
  *correcao = ESP_HOSTED_VERSION_PATCH_1;
}
bool tab5_wifi_so_radio(void)     { return s_modo == MODO_SO_RADIO; }
bool tab5_wifi_radio_ativo(void)  { return s_radio_ativo; }

bool tab5_wifi_receptor_pedido(void) { return __atomic_load_n(&s_acordado, __ATOMIC_ACQUIRE) != 0; }

static uint32_t s_precisam = 0;   // tab5_wifi_precisar: bits de quem precisa da rede
void tab5_wifi_precisar(uint32_t quem, bool sim)
{
  if (sim) { __atomic_fetch_or(&s_precisam, quem, __ATOMIC_ACQ_REL); }
  else     { __atomic_fetch_and(&s_precisam, ~quem, __ATOMIC_ACQ_REL); }
}
bool tab5_wifi_precisada(void) { return __atomic_load_n(&s_precisam, __ATOMIC_ACQUIRE) != 0; }

void tab5_wifi_manter_acordado(uint32_t quem, bool sim)
{
  // ATOMICO: ESP-NOW, CSI e Farejo declaram RECURSO_RADIO_ESCUTA e o kernel
  // aplica o receptor ligado (kernel/recursos.h); o kernel e o comando radio do
  // console chamam isto de tarefas diferentes. Com ler-modificar-escrever comum, um apagava o bit que o
  // outro tinha acabado de ligar (o CSI perdia o receptor ligado).
  const uint32_t antes = sim ? __atomic_fetch_or(&s_acordado, quem, __ATOMIC_ACQ_REL)
                             : __atomic_fetch_and(&s_acordado, ~quem, __ATOMIC_ACQ_REL);
  const uint32_t depois = sim ? (antes | quem) : (antes & ~quem);
  if (depois == antes || !s_fila) { return; }
  comando_t c = CMD_ECONOMIA;   // o RPC ao C6 e da tarefa do WiFi
  xQueueSend(s_fila, &c, 0);
}

void tab5_wifi_modo_so_radio(bool ligar)
{
  comando_t c = ligar ? CMD_SO_RADIO : CMD_ROTEADOR;
  xQueueSend(s_fila, &c, 0);
}

// CONFERE NO C6, e repete. Pedido no meio de uma
// reconexao (toque rapido roteador -> 1), o C6 recusa a troca calado e
// o radio fica no canal anterior - visto no log: "canal 1 -> 11". A
// unica verdade e o canal que o C6 diz que esta.
uint8_t tab5_wifi_c6_canal(uint8_t c)
{
  uint8_t real = 0; wifi_second_chan_t sec;
  for (int tent = 0; tent < 5; ++tent) {
    vTaskDelay(pdMS_TO_TICKS(200));
    eh_host_peer_data_send(C6_MSG_HOST_CANAL, &c, 1);
    vTaskDelay(pdMS_TO_TICKS(100));
    if (esp_wifi_get_channel(&real, &sec) == ESP_OK && real == c) { break; }
  }
  return real;
}

tab5_wifi_estado_t tab5_wifi_estado(void) { return s_estado; }

// O cache do DNS e do lwIP: so pode ser mexido pela tarefa dele (tcpip).
static void dns_esquecer_no_lwip(void*) { dns_clear_cache(); }

void tab5_wifi_dns_esquecer(void)
{
  if (tcpip_callback(dns_esquecer_no_lwip, nullptr) != ERR_OK) {
    ESP_LOGW(TAG, "nao deu para pedir ao lwIP que esqueca o DNS");
  }
}
int8_t             tab5_wifi_rssi(void)   { return s_rssi; }
const char*        tab5_wifi_ssid(void)   { return s_ssid; }
const char*        tab5_wifi_ip(void)     { return s_ip; }

const char* tab5_wifi_descricao(void)
{
  switch (s_estado)
  {
    case TAB5_WIFI_DESLIGADO:      return "WiFi";
    case TAB5_WIFI_SUBINDO:        return N_("ligando");
    case TAB5_WIFI_CONECTANDO:     return N_("conectando");
    case TAB5_WIFI_CONECTADO:      return s_ssid;
    case TAB5_WIFI_SEM_CREDENCIAL: return N_("sem rede");
    case TAB5_WIFI_FALHOU:         return N_("falhou");
    case TAB5_WIFI_C6_MUDO:        return N_("C6 nao responde");
  }
  return "WiFi";
}
