#include "tab5_c6_sono.hpp"
#include "tab5_wifi.hpp"
#include "tab5_tempo.hpp"
#include "tab5_c6.h"
#include "tab5_power.hpp"   // tab5_power_em_repouso
#include "tab5_modo.hpp"    // tab5_power_modo: o C6 so desmonta no REPOUSO pleno
#include "tab5_c6_enlace.hpp"   // o gerente do enlace: quem sobe e desce o esp_hosted

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "eh_host_peer_data.h"       // C6_AJ_IP: o C6 responde o ARP do P4 enquanto ele dorme
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_wifi.h"              // os tipos do Wi-Fi do desvio da saida (esp_wifi_internal_tx)
#include "tab5_batida.hpp"   // os prazos do repouso acordam juntos (T1)

#include <atomic>
#include <stdio.h>
#include <string.h>

static const char* TAG = "c6sono";

// O SONO E SO POLITICA E ESTATISTICA: decide quando dormir, manda o IP e a janela ao C6, conta
// pacotes e mostra numeros. Os pinos, o ACORDAR e a regra dos 5 s sao do gerente do enlace
// (hal/tab5_c6_enlace.cpp).
static SemaphoreHandle_t s_trava_dormir = nullptr;   // so um dormir de cada vez (automatico x console)
static TaskHandle_t      s_tarefa = nullptr;  // "c6sono": o modo automatico
static std::atomic<bool> s_auto{false};                // modo automatico ligado (quem chama grava a preferencia)
static tab5_c6_sono_info_fn s_info = nullptr;          // consulta ao C6 (o kernel liga no boot)

// O ESTADO DO SONO E O DO GERENTE: o sono nao guarda estado proprio, so le o do
// gerente do enlace. Comparacao exata: SUBINDO/DESCENDO nao contam como "dormindo" nem "de pe".
static inline bool enlace_dormindo(void) { return tab5_c6_enlace_estado() == TAB5_C6_ENLACE_DORMINDO; }
static inline bool enlace_de_pe(void)    { return tab5_c6_enlace_estado() == TAB5_C6_ENLACE_DE_PE; }

// As ESTATISTICAS vem dos avisos do gerente (ao_aviso_do_enlace, mais abaixo). Atomicos: o
// ouvinte roda na tarefa do gerente e o console le de outra.
static std::atomic<uint32_t> s_entradas{0}, s_pelo_p4{0}, s_pelo_c6{0}, s_falhas{0};
static std::atomic<uint32_t> s_ultimo_religar_ms{0}, s_dormindo_ms{0};
static std::atomic<uint32_t> s_dormiu_em{0};     // inicio do sono em curso; 0 = nao conta
static std::atomic<bool>     s_janela_fechada{false};

// O MODO AUTOMATICO (s_auto, vindo do ajuste c6 sono auto): na tarefa "c6sono", uma volta
// a cada 1 s (ou 5 s, ver espera_ate_a_proxima). Com a tela apagada e o enlace quieto por QUIETO_MS, desmonta; com
// a tela acesa, remonta. O ESP-NOW so ouve com a tela acesa: a janela padrao
// dele (sempre ouvindo) e o que impedia o modem sleep do C6.
#define QUIETO_MS        3000
#define TENTAR_DEPOIS_MS  5000    // espera depois de um dormir automatico que falhou
#define PRAZO_TENTATIVA_MS 60000  // espera depois de um dormir sem resposta no prazo
#define JANELA_INTERVALO 1000
static uint32_t s_pacotes_ant = 0, s_quieto_desde = 0;
static uint32_t s_tentar_depois_ms = 0;   // o automatico nao tenta dormir antes deste instante (a tarefa c6sono; o dormir() do console tambem grava no PRAZO - uint32 alinhado, sem perigo)
// O QUE CONTA COMO USO DO ENLACE: so o que o P4 MANDA, e sem ARP. Contado no
// desvio da saida (__wrap_esp_wifi_internal_tx, mais abaixo).
//  - O que chega nao conta: com o enlace de pe o roteador manda ~2 broadcasts
//    por segundo (ARP), e com eles o enlace nunca ficava "quieto".
//  - ARP que o P4 manda tambem nao (19/11/2026): numa rede com alguem varrendo
//    (um monitor de rede perguntando "quem e 192.168.1.16?" a cada segundo), o P4
//    respondia ~0,7 ARP/s e o C6 nao dormiu NENHUMA vez em 1 h - o repouso
//    subiu de 21 para 58 mA. Com o C6 dormindo, quem responde o ARP e o
//    proprio C6 (o filtro dele, ver C6_AJ_IP); e o ARP que o P4 pergunta vem
//    sempre antes de um pacote de verdade, que conta.
static std::atomic<uint32_t> s_tx_uso{0};
static uint32_t pacotes(void) { return s_tx_uso.load(); }
void tab5_c6_sono_uso(void) { s_tx_uso.fetch_add(1, std::memory_order_relaxed); }
static inline bool quadro_arp(const void* buffer, size_t len)
{
  const uint8_t* b = (const uint8_t*)buffer;
  return len >= 14 && b[12] == 0x08 && b[13] == 0x06;
}
// ARP GRATUITO: o lwIP do ESP-IDF anuncia "este IP e meu" a cada 60 s
// (CONFIG_LWIP_GARP_TMR_INTERVAL). E o ARP em que o IP de quem manda e igual
// ao IP perguntado (bytes 28-31 e 38-41 do quadro Ethernet).
static inline bool quadro_arp_gratuito(const void* buffer, size_t len)
{
  const uint8_t* b = (const uint8_t*)buffer;
  return len >= 42 && quadro_arp(buffer, len) && memcmp(b + 28, b + 38, 4) == 0;
}
// Quantos ARP gratuitos foram descartados com o enlace dormindo (no 'c6 sono').
static std::atomic<uint32_t> s_garp_descartados{0};
uint32_t tab5_c6_sono_garp_descartados(void) { return s_garp_descartados.load(); }

// QUEM O P4 MANDA (20/11/2026). Em repouso o P4 seguia transmitindo ~13
// quadros/min mesmo sem o MQTT, e com isso o C6 nunca ficava "quieto" para
// dormir. Para saber QUEM, sem adivinhar: cada quadro que sai e contado por
// tipo e pela porta do servico (a menor das duas: o servidor e quase sempre a
// porta baixa). Tabela pequena, os primeiros TX_TIPOS_N que aparecerem; o
// resto cai em "outros". Mostrado no 'c6 sono'.
#define TX_TIPOS_N 10
struct tx_tipo_t { uint32_t chave; uint32_t n; };
static tx_tipo_t   s_tx_tipos[TX_TIPOS_N];
static uint32_t    s_tx_outros = 0;
static portMUX_TYPE s_tx_mux = portMUX_INITIALIZER_UNLOCKED;

// Chave = letra do tipo (T=TCP, U=UDP, I=ICMP, A=ARP, 6=IPv6, ?=outro) << 16 | porta.
static uint32_t tx_chave(const uint8_t* b, size_t len)
{
  if (len < 14) { return (uint32_t)'?' << 16; }
  const uint16_t tipo = (uint16_t)((b[12] << 8) | b[13]);
  if (tipo == 0x0806) { return (uint32_t)'A' << 16; }
  if (tipo == 0x86DD) { return (uint32_t)'6' << 16; }
  if (tipo != 0x0800 || len < 34) { return (uint32_t)'?' << 16; }
  const uint8_t proto = b[23];
  const size_t  ihl   = (size_t)(b[14] & 0x0F) * 4;
  if (proto == 1) { return (uint32_t)'I' << 16; }
  if ((proto == 6 || proto == 17) && len >= 14 + ihl + 4) {
    const uint8_t* l4 = b + 14 + ihl;
    const uint16_t org = (uint16_t)((l4[0] << 8) | l4[1]);
    const uint16_t dst = (uint16_t)((l4[2] << 8) | l4[3]);
    const uint16_t porta = (org < dst) ? org : dst;
    return ((uint32_t)(proto == 6 ? 'T' : 'U') << 16) | porta;
  }
  return (uint32_t)'?' << 16;
}

// A chave em texto: "TCP:443", "UDP:5353", "ARP", "ICMP", "IPv6" ou "outro".
static void tx_chave_texto(uint32_t chave, char* out, size_t tam)
{
  const char t = (char)(chave >> 16);
  const unsigned porta = chave & 0xFFFF;
  const char* nome = t == 'T' ? "TCP" : t == 'U' ? "UDP" : t == 'I' ? "ICMP" : t == 'A' ? "ARP" : t == '6' ? "IPv6" : "outro";
  if (t == 'T' || t == 'U') { snprintf(out, tam, "%s:%u", nome, porta); }
  else                      { snprintf(out, tam, "%s", nome); }
}

static void tx_contar(const void* buffer, size_t len)
{
  const uint32_t c = tx_chave((const uint8_t*)buffer, len);
  portENTER_CRITICAL(&s_tx_mux);
  int livre = -1;
  bool achou = false;
  for (int i = 0; i < TX_TIPOS_N; ++i) {
    if (s_tx_tipos[i].n && s_tx_tipos[i].chave == c) { ++s_tx_tipos[i].n; achou = true; break; }
    if (!s_tx_tipos[i].n && livre < 0) { livre = i; }
  }
  if (!achou) {
    if (livre >= 0) { s_tx_tipos[livre].chave = c; s_tx_tipos[livre].n = 1; }
    else            { ++s_tx_outros; }
  }
  portEXIT_CRITICAL(&s_tx_mux);
}

void tab5_c6_sono_tx_tipos(char* out, size_t tam)
{
  tx_tipo_t copia[TX_TIPOS_N];
  portENTER_CRITICAL(&s_tx_mux);
  memcpy(copia, s_tx_tipos, sizeof(copia));
  const uint32_t outros = s_tx_outros;
  portEXIT_CRITICAL(&s_tx_mux);
  size_t k = 0;
  out[0] = 0;
  for (int i = 0; i < TX_TIPOS_N && k + 24 < tam; ++i) {
    if (!copia[i].n) { continue; }
    char nome[16];
    tx_chave_texto(copia[i].chave, nome, sizeof(nome));
    k += snprintf(out + k, tam - k, "%s=%lu ", nome, (unsigned long)copia[i].n);
  }
  if (outros && k + 16 < tam) { snprintf(out + k, tam - k, "outros=%lu", (unsigned long)outros); }
}

// ---------------------------------------------------------------------------
// QUEM PEDIU O ULTIMO ACORDAR (mostrado no 'c6 sono'). Com o enlace desmontado,
// tres coisas o trazem de volta: um pacote do P4 para a rede, uma consulta ao
// C6 (RPC) ou a tela acendendo. Guarda a tarefa que pediu, o caminho (com o
// tipo/porta do pacote ou o numero do RPC) e quando - para achar quem acorda
// o C6 de tempos em tempos sem precisar adivinhar.
// ---------------------------------------------------------------------------
static char         s_pedido[64] = "nenhum desde o boot";
static uint32_t     s_pedido_ms  = 0;
static uint32_t     s_pedidos    = 0;
static portMUX_TYPE s_pedido_mux = portMUX_INITIALIZER_UNLOCKED;

// Monta o texto fora da trava (snprintf e lento) e so copia dentro dela.
static void anotar_pedido(const char* caminho)
{
  char txt[sizeof(s_pedido)];
  snprintf(txt, sizeof(txt), "tarefa '%s', %s", pcTaskGetName(nullptr), caminho);
  const uint32_t agora = tab5_agora_ms();
  portENTER_CRITICAL(&s_pedido_mux);
  memcpy(s_pedido, txt, sizeof(s_pedido));
  s_pedido_ms = agora;
  ++s_pedidos;
  portEXIT_CRITICAL(&s_pedido_mux);
}

void tab5_c6_sono_ultimo_pedido(char* out, size_t tam)
{
  char txt[sizeof(s_pedido)];
  portENTER_CRITICAL(&s_pedido_mux);
  memcpy(txt, s_pedido, sizeof(txt));
  const uint32_t quando = s_pedido_ms, n = s_pedidos;
  portEXIT_CRITICAL(&s_pedido_mux);
  if (!n) { snprintf(out, tam, "%s", txt); return; }
  snprintf(out, tam, "%s (ha %lu s; %lu pedido(s) desde o boot)", txt,
           (unsigned long)((tab5_agora_ms() - quando) / 1000), (unsigned long)n);
}

// O desvio do wakeup_reason (subida sem reset do C6) mora no gerente do enlace. A falha esperada da
// desmontagem, a tarefa de leitura e as features estao no esp_hosted (M5TABOS_MUDANCAS.md).

// QUEM TRANSMITE COM O ENLACE DESMONTADO o traz de volta: toda saida da
// pilha IP para o Wi-Fi passa por aqui (desvio do link, main/CMakeLists.txt).
// O quadro em si e perdido (a tarefa do lwIP nao pode esperar centenas de ms)
// - o TCP reenvia, e o keepalive do MQTT chega no reenvio.
static void pedir_acordar(const void* buffer, size_t len)
{
  // O ARP GRATUITO NAO ACORDA (20/11/2026, medido): era ele que religava o
  // enlace a cada 60 s em repouso (tarefa 'tiT'). Com o P4 dormindo o anuncio
  // nao faz falta - o proprio C6 responde o ARP pelo P4 (C6_AJ_IP) - entao e
  // so descartado. Com o enlace de pe ele sai normalmente.
  if (quadro_arp_gratuito(buffer, len)) { s_garp_descartados.fetch_add(1, std::memory_order_relaxed); return; }
  if (!enlace_dormindo()) { return; }
  // O gerente poe um ACORDAR na fila; so o primeiro pacote anota (os seguintes chegam com o pedido ja feito).
  if (tab5_c6_enlace_acordar_sem_esperar() != TAB5_C6_ENLACE_ACORDAR_POS) { return; }
  char tipo[16], caminho[32];
  tx_chave_texto(tx_chave((const uint8_t*)buffer, len), tipo, sizeof(tipo));
  snprintf(caminho, sizeof(caminho), "pacote %s", tipo);
  anotar_pedido(caminho);
}
extern "C" int __real_esp_wifi_internal_tx(int ifx, void* buffer, uint16_t len);
extern "C" int __wrap_esp_wifi_internal_tx(int ifx, void* buffer, uint16_t len)
{
  if (enlace_dormindo()) { pedir_acordar(buffer, len); return -1; }
  // Sem esperar (tarefa do lwIP): so escreve com o enlace DE_PE, segurando uma referencia
  // durante a escrita - o gerente nao desce com o quadro no meio (o TCP reenvia o que
  // for recusado).
  if (!tab5_c6_enlace_tentar_usar()) { return -1; }
  if (!quadro_arp(buffer, len)) { s_tx_uso.fetch_add(1, std::memory_order_relaxed); }
  tx_contar(buffer, len);
  const int r = __real_esp_wifi_internal_tx(ifx, buffer, len);
  tab5_c6_enlace_soltar();
  return r;
}
// FICA DE PROPOSITO: o linker descarta este desvio hoje, porque o esp_hosted
// (3.0.9) nao chama este caminho. No dia em que uma versao nova chamar, sem o
// desvio ele nao acordaria o enlace (06/11/2026, docs/ANALISE_2026-11-06.md).
extern "C" esp_err_t __real_esp_wifi_internal_tx_by_ref(int ifx, void* buffer, size_t len, void* netstack_buf);
extern "C" esp_err_t __wrap_esp_wifi_internal_tx_by_ref(int ifx, void* buffer, size_t len, void* netstack_buf)
{
  if (enlace_dormindo()) { pedir_acordar(buffer, len); return ESP_FAIL; }
  if (!tab5_c6_enlace_tentar_usar()) { return ESP_FAIL; }   // mesmo molde do tx acima
  if (!quadro_arp(buffer, len)) { s_tx_uso.fetch_add(1, std::memory_order_relaxed); }
  tx_contar(buffer, len);
  const esp_err_t r = __real_esp_wifi_internal_tx_by_ref(ifx, buffer, len, netstack_buf);
  tab5_c6_enlace_soltar();
  return r;
}

// QUEM CONVERSA COM O C6 (RPC: esp_wifi_* remoto, Bluetooth, peer_data) com o
// enlace desmontado: a entrada do RPC (desvio do link) traz o enlace de volta antes, e quem
// chamou espera so a remontagem (~0,6 s).
//
// A PORTA DO RPC: todo RPC segura uma referencia do enlace
// enquanto dura (tab5_c6_enlace_usar). O gerente so desce com a contagem em
// zero, e o usar() espera quem esta subindo/descendo: nunca entra no meio de
// uma desmontagem. Sem contar: o gerente e o eh_auto_init (DE_DENTRO). Sem
// enlace (SEM_ENLACE/PRAZO) o RPC segue para o esp_hosted e falha sozinho -
// devolver erro aqui vazaria o pedido (quem libera o req e o
// esp_hosted, em request_sync/async).
// sys_evt e tiT nunca esperam (SEM_ESPERA); quem acorda o C6 para o RPC e o proprio
// usar(), pedindo o ACORDAR sem esperar.
// 30 s: o pior caso do ACORDAR no esp_hosted 3.1.0 e ~24 s (antes 20 s).
#define PRAZO_RPC_ENLACE_MS 30000   // acordar no pior caso (pulso, montar, nova tentativa, features)

static bool antes_do_rpc(int32_t msg_id)
{
  // Pelo estado do gerente: se ele esta DORMINDO, este RPC vai acordar o enlace (o gerente
  // marca FALHOU sozinho quando o ACORDAR desiste, e ai nao ha pedido a anotar).
  if (enlace_dormindo()) {
    char caminho[32];
    snprintf(caminho, sizeof(caminho), "consulta ao C6 (RPC %ld)", (long)msg_id);
    anotar_pedido(caminho);
  }
  const tab5_c6_enlace_resposta_t r = tab5_c6_enlace_usar(PRAZO_RPC_ENLACE_MS);
  // sys_evt/tiT: o gerente nao deixa esperar. O RPC segue e falha sozinho (devolver erro aqui vazaria
  // o pedido). No esp_hosted 3.1.0 isto e esperado a cada acordada: o check_cp_link da FSM roda na
  // sys_evt durante SUBINDO. Por isso so log de depuracao; o msg_id diz quem e.
  if (r == TAB5_C6_ENLACE_SEM_ESPERA) {
    ESP_LOGD(TAG, "RPC %ld da tarefa '%s' sem o enlace de pe - essa tarefa nao pode esperar",
             (long)msg_id, pcTaskGetName(nullptr));
  }
  return r == TAB5_C6_ENLACE_OK;
}
static void depois_do_rpc(bool contou) { if (contou) { tab5_c6_enlace_soltar(); } }

// FICA DE PROPOSITO: o linker descarta este desvio hoje, porque o esp_hosted
// (3.0.9) nao chama este caminho. No dia em que uma versao nova chamar, sem o
// desvio ele nao acordaria o enlace (06/11/2026, docs/ANALISE_2026-11-06.md).
extern "C" int __real_eh_host_feat_rpc_request(int32_t msg_id, void* app_req, uint32_t timeout_ms, void** out);
extern "C" int __wrap_eh_host_feat_rpc_request(int32_t msg_id, void* app_req, uint32_t timeout_ms, void** out)
{
  const bool contou = antes_do_rpc(msg_id);
  const int r = __real_eh_host_feat_rpc_request(msg_id, app_req, timeout_ms, out);
  depois_do_rpc(contou);
  return r;
}
extern "C" int __real_eh_host_feat_rpc_request_sync(int32_t msg_id, void* req, void** out);
extern "C" int __wrap_eh_host_feat_rpc_request_sync(int32_t msg_id, void* req, void** out)
{
  const bool contou = antes_do_rpc(msg_id);
  const int r = __real_eh_host_feat_rpc_request_sync(msg_id, req, out);
  depois_do_rpc(contou);
  return r;
}
extern "C" int __real_eh_host_feat_rpc_request_sync_best_effort(int32_t msg_id, void* req, void** out);
extern "C" int __wrap_eh_host_feat_rpc_request_sync_best_effort(int32_t msg_id, void* req, void** out)
{
  const bool contou = antes_do_rpc(msg_id);
  const int r = __real_eh_host_feat_rpc_request_sync_best_effort(msg_id, req, out);
  depois_do_rpc(contou);
  return r;
}
// FICA DE PROPOSITO: o linker descarta este desvio hoje, porque o esp_hosted
// (3.0.9) nao chama este caminho. No dia em que uma versao nova chamar, sem o
// desvio ele nao acordaria o enlace (06/11/2026, docs/ANALISE_2026-11-06.md).
extern "C" int __real_eh_host_feat_rpc_send(int32_t msg_id, void* app_req);
extern "C" int __wrap_eh_host_feat_rpc_send(int32_t msg_id, void* app_req)
{
  const bool contou = antes_do_rpc(msg_id);
  const int r = __real_eh_host_feat_rpc_send(msg_id, app_req);
  depois_do_rpc(contou);
  return r;
}

// ---------------------------------------------------------------------------
// ESTADO DE PAUSA
// ---------------------------------------------------------------------------
// O ajuste na NVS e so do usuario; aqui so pausas automaticas.
// FALHA AO ACORDAR (o C6 nao voltou e o Wi-Fi o religou do zero): antes pausava o sono ate o
// boot e o C6 ficava acordado a noite toda (+33 mA, noite de 03 para 04/12/2026, 1 falha em
// ~1.800 ciclos). Depois a pausa ganhou prazo, mas a 3a falha do boot ainda parava o sono de vez
// e a bateria acabava em ~1 dia (55 mA; 05 e 07/12/2026). Agora NUNCA para por falha: a pausa
// dobra a cada falha do boot (30 min, 1 h, 2 h, teto de 4 h). A subida fria recupera o C6 em
// ~35 s, entao insistir custa uma subida a cada poucas horas no pior caso.
#define PAUSA_DEPOIS_DA_FALHA_MS (30u * 60u * 1000u)
#define PAUSA_MAXIMA_MS          (4u * 60u * 60u * 1000u)
static std::atomic<bool>     s_pausado{false};      // parado ate o boot: so sem gerente do enlace (o dormir() escreve)
static std::atomic<uint32_t> s_pausa_ate_ms{0};     // pausa com prazo: nao dorme antes deste instante (0 = sem pausa)
static std::atomic<uint32_t> s_falhas_dormindo{0};  // enlaces perdidos vindo de DORMINDO, neste boot

// SO PARA TESTE ('c6 teste falhar'): o mecanismo (C6 preso em reset no proximo ACORDAR)
// esta no gerente; ver tab5_c6_enlace_teste_mudo.
void tab5_c6_sono_teste_falhar(void) { tab5_c6_enlace_teste_mudo(); }

#define PRAZO_ACORDAR_MS 30000   // pior caso no gerente: 0,3 + 3 x 1,2 s de CMD + 2 montagens (~8 s cada)
#define PRAZO_DORMIR_MS  30000   // prazo do pedido de dormir ao gerente (ele pode estar no meio de um ACORDAR)

// A janela do ESP-NOW no C6 (C6_AJ_ESPNOW_JANELA). So com o enlace de pe.
static void janela(bool fechar)
{
  if (fechar == s_janela_fechada.load()) { return; }
  const uint16_t iv = fechar ? JANELA_INTERVALO : 0, jn = fechar ? 0 : 0xFFFF;
  const uint8_t m[5] = { C6_AJ_ESPNOW_JANELA, (uint8_t)iv, (uint8_t)(iv >> 8), (uint8_t)jn, (uint8_t)(jn >> 8) };
  if (eh_host_peer_data_send(C6_MSG_HOST_AJUSTE, m, sizeof(m)) == ESP_OK) { s_janela_fechada = fechar; }
}

// POR QUE O SONO AUTOMATICO NAO DESMONTOU (20/11/2026): a ultima condicao que
// barrou, mostrada no 'c6 sono'. Sem isto, "nao dormiu" exigia adivinhar.
static const char* volatile s_bloqueio = "ainda nao avaliado";
const char* tab5_c6_sono_bloqueio(void) { return s_bloqueio; }

// Definida mais abaixo, junto da API (o automatico tambem pede o dormir).
static bool dormir(char* motivo, size_t tam, bool do_automatico);


static void automatico(void)
{
  const uint32_t agora = tab5_agora_ms();
  const uint32_t p = pacotes();
  if (p != s_pacotes_ant) { s_pacotes_ant = p; s_quieto_desde = agora; }
  // So no REPOUSO pleno (ENTRANDO e SAINDO ainda contam como tela acesa).
  const bool repouso = tab5_power_modo() == TAB5_MODO_REPOUSO;
  if (!repouso) {
    s_bloqueio = "tela acesa (fora do repouso)";
    if (enlace_dormindo()) { anotar_pedido("saiu do repouso (tela acesa)"); tab5_c6_enlace_acordar_sem_esperar(); }
    if (enlace_de_pe()) { janela(false); }
    return;
  }
  if (!enlace_de_pe()) { s_bloqueio = "o enlace nao esta de pe"; return; }
  if (!s_auto.load())         { s_bloqueio = "ajuste desligado (c6 sono auto ligar)"; return; }
  if (s_pausado)                  { s_bloqueio = "parado neste boot (sem gerente do enlace)"; return; }
  // Pausa com prazo depois de uma falha. Diferenca com sinal: certa na volta do relogio de 32 bits.
  const uint32_t pausa_ate = s_pausa_ate_ms.load();
  if (pausa_ate) {
    if ((int32_t)(pausa_ate - agora) > 0) { s_bloqueio = "pausado depois de uma falha ao acordar o C6"; return; }
    s_pausa_ate_ms = 0;
    ESP_LOGI(TAG, "fim da pausa depois da falha - o sono do C6 volta (%lu falha(s) neste boot)",
             (unsigned long)s_falhas_dormindo.load());
  }
  // C6 de fabrica (sem o firmware nosso, pasta c6/): ele nao sabe dormir. Sem
  // esta guarda, com o ajuste ligado de fabrica, cada tentativa perguntava ao
  // C6 e logava um aviso a cada 5 s em repouso - a toa.
  if (!tab5_wifi_c6_nosso()) { s_bloqueio = "C6 sem o firmware nosso"; return; }
  if (agora - s_quieto_desde < QUIETO_MS)     { s_bloqueio = "o P4 transmitiu ha menos de 3 s"; return; }
  // So para nao gastar o INFO a toa: quem decide os 5 s e o gerente (resposta CEDO).
  if (tab5_c6_enlace_de_pe_ha_ms() < TAB5_C6_ENLACE_MINIMO_DE_PE_MS) { s_bloqueio = "acordou ha menos de 5 s"; return; }
  // Diferenca com sinal: continua certa quando o relogio de 32 bits da a volta (49 dias).
  if ((int32_t)(s_tentar_depois_ms - agora) > 0) { s_bloqueio = "tentativa recusada ha pouco"; return; }
  // Dorme em dois casos: conectado (o C6 dorme associado e o roteador guarda o
  // que chegar) ou com o radio PARADO (Wi-Fi desligado em Ajustes, cochilo,
  // sem rede guardada) - o C6 acordado a toa custava mais que o Wi-Fi ligado:
  // 20,6 mA contra 21,2 no ensaio de 2026-11-13. Nao dorme com o radio
  // trabalhando sem IP (subindo, procurando, so ESP-NOW): ali ele e preciso.
  const tab5_wifi_estado_t w = tab5_wifi_estado();
  const bool conectado    = w == TAB5_WIFI_CONECTADO;
  const bool radio_parado = !tab5_wifi_radio_ativo() && w != TAB5_WIFI_SUBINDO;
  if (!(conectado || radio_parado)) { s_bloqueio = "Wi-Fi trabalhando sem IP (subindo/procurando)"; return; }
  if (tab5_c6_enlace_usos() > 0) { s_bloqueio = "o enlace esta em uso (Bluetooth ou consulta ao C6)"; return; }
  s_bloqueio = "nenhum (desmontando)";
  janela(true);
  char m[96];
  if (!dormir(m, sizeof(m), true)) {
    ESP_LOGW(TAG, "automatico: nao desmontei (%s) - tento de novo depois", m);
    // Espera antes da proxima tentativa (o PRAZO ja marcou uma espera maior: nao a encurta).
    if ((int32_t)(s_tentar_depois_ms - (agora + TENTAR_DEPOIS_MS)) < 0) { s_tentar_depois_ms = agora + TENTAR_DEPOIS_MS; }
  }
}

// QUANTO DORMIR ATE A PROXIMA VOLTA. A tarefa c6sono so cuida do modo automatico: o que e urgente
// (o C6 chamando, o P4 querendo transmitir) o gerente do enlace resolve sozinho. A volta periodica
// serve aos prazos do automatico ("quieto ha 3 s", "de pe ha 5 s"), que so contam com o enlace
// ACORDADO, em repouso e com o ajuste ligado: ai, 1 s. Fora disso (dormindo, tela acesa, ajuste
// desligado), 5 s, na batida comum.
static TickType_t espera_ate_a_proxima(void)
{
  const bool prazos = s_auto.load() && tab5_power_modo() == TAB5_MODO_REPOUSO
                   && enlace_de_pe();
  // Na batida comum (hal/tab5_batida.hpp): 1 s e 5 s caem nos mesmos
  // instantes que os outros prazos lentos do repouso.
  return tab5_batida_falta_ticks(prazos ? 1000 : TAB5_BATIDA_MS);
}

static void vTarefa(void*)
{
  for (;;) {
    ulTaskNotifyTake(pdTRUE, espera_ate_a_proxima());
    if (s_auto.load() || s_janela_fechada.load() || enlace_dormindo()) { automatico(); }
  }
}

// AVISOS DO GERENTE (rodam NA TAREFA DELE: so atomicos, sem log nem espera). Daqui vem as
// estatisticas do sono. Uma perda pausa o sono automatico: 30 min, dobrando a cada perda do boot (teto 4 h).
static void somar_sono(uint32_t agora)
{
  const uint32_t desde = s_dormiu_em.exchange(0);
  if (desde) { s_dormindo_ms.fetch_add(agora - desde, std::memory_order_relaxed); }
}
static void ao_aviso_do_enlace(tab5_c6_enlace_aviso_t a, const tab5_c6_enlace_aviso_dados_t* d)
{
  const uint32_t agora = tab5_agora_ms();
  switch (a) {
    case TAB5_C6_ENLACE_AVISO_DORMIU:
      s_entradas.fetch_add(1, std::memory_order_relaxed);
      s_dormiu_em = agora ? agora : 1;   // 0 quer dizer "nao esta dormindo"
      break;
    case TAB5_C6_ENLACE_AVISO_ACORDOU:
      somar_sono(agora);
      (d->c6_chamou ? s_pelo_c6 : s_pelo_p4).fetch_add(1, std::memory_order_relaxed);
      s_ultimo_religar_ms = d->duracao_ms;
      break;
    case TAB5_C6_ENLACE_AVISO_PERDIDO:
      // Falha = o enlace se perdeu num ACORDAR (o C6 nao voltou). Conta UMA vez por queda
      // (PERDIDO e 1x por queda).
      if (d->pedido == TAB5_C6_ENLACE_ACORDAR) {
        s_falhas.fetch_add(1, std::memory_order_relaxed);
      }
      somar_sono(agora);
      // Perdeu o enlace que estava dormindo (ACORDAR que desistiu): pausa que dobra a cada
      // falha do boot, com teto. ("| 1": 0 quer dizer "sem pausa".)
      if (d->antes == TAB5_C6_ENLACE_DORMINDO) {
        const uint32_t n = s_falhas_dormindo.fetch_add(1);   // falhas antes desta: 0, 1, 2...
        const uint32_t pausa = n >= 3 ? PAUSA_MAXIMA_MS : (PAUSA_DEPOIS_DA_FALHA_MS << n);
        s_pausa_ate_ms = (agora + pausa) | 1u;
      }
      break;
    case TAB5_C6_ENLACE_AVISO_DE_PE:   // subida fria: C6 resetado, janela do ESP-NOW aberta
      s_janela_fechada = false;
      break;
  }
}

static bool preparar(void)
{
  if (s_trava_dormir) { return true; }
  s_trava_dormir = xSemaphoreCreateMutex();
  if (!s_trava_dormir) { return false; }
  if (xTaskCreatePinnedToCore(vTarefa, "c6sono", 4096, nullptr, 3, &s_tarefa, tskNO_AFFINITY) != pdPASS) {
    s_tarefa = nullptr;
    return false;
  }
  tab5_c6_enlace_ouvir(ao_aviso_do_enlace);
  return true;
}

// ---------------------------------------------------------------------------
// API
// ---------------------------------------------------------------------------
// Aviso do gerente de energia (ouvinte c6_sono): nao bloqueia.
void tab5_c6_sono_cutucar(bool acordando)
{
  // A tela vai acender: o C6 sobe JA, em paralelo com o painel (antes so via o
  // repouso acabar na proxima volta da tarefa c6sono, ate 5 s depois).
  if (acordando && enlace_dormindo()) {
    anotar_pedido("tela acendendo (gerente)");
    tab5_c6_enlace_acordar_sem_esperar();
  }
  // Acorda a tarefa: ela reavalia o modo agora, sem esperar o fim da espera.
  if (s_tarefa) { xTaskNotifyGive(s_tarefa); }
}

// O estado do gerente traduzido para o que o console mostra.
static tab5_c6_sono_t estado_para_fora(tab5_c6_enlace_estado_t e)
{
  switch (e) {
    case TAB5_C6_ENLACE_DE_PE:    return TAB5_C6_SONO_ACORDADO;
    case TAB5_C6_ENLACE_DORMINDO: return TAB5_C6_SONO_DORMINDO;
    case TAB5_C6_ENLACE_SUBINDO:
    case TAB5_C6_ENLACE_DESCENDO: return TAB5_C6_SONO_MUDANDO;
    default:                      return TAB5_C6_SONO_FALHOU;   // FALHOU ou DESLIGADO
  }
}

// do_automatico: quem chama e o modo automatico (o gerente respeita os 5 s de enlace de pe).
// A trava s_trava_dormir impede dois dormir juntos (automatico x console): o INFO e o IP de um,
// depois do DORMIR do outro, acordariam o C6 pela porta do RPC. Nao toca no acordar, e o gerente
// nunca espera o sono: sem impasse. Todos os retornos soltam a trava.
static bool dormir(char* motivo, size_t tam, bool do_automatico)
{
  auto nao = [&](const char* m) {
    xSemaphoreGive(s_trava_dormir);
    if (motivo && tam) { snprintf(motivo, tam, "%s", m); }
    return false;
  };
  if (!preparar()) { if (motivo && tam) { snprintf(motivo, tam, "sem memoria"); } return false; }
  xSemaphoreTake(s_trava_dormir, portMAX_DELAY);
  if (!enlace_de_pe()) { return nao("o enlace com o C6 nao esta de pe"); }
  c6_info_t in = { };
  if (!s_info) { return nao("consulta ao C6 nao ligada"); }
  if (!s_info(&in, 1500)) { return nao("o C6 nao respondeu ao INFO"); }
  if (in.sono_estado != C6_SONO_ACORDADO) { return nao("o firmware do C6 nao sabe dormir (grave o c6-5)"); }

  // Primeiro o aviso (pela interrupcao do SDIO): o C6 desmonta o escravo dele
  // na tarefa do esp_hosted. Depois o nosso lado. O C6 so arma o despertar
  // pelo CMD 500 ms depois - os comandos que o desmontar daqui ainda passa
  // pela linha nao o acordam.
  // O IP vai antes: com o P4 dormindo e o C6 quem responde o ARP dele e quem
  // filtra o que e para ele. Vai SEMPRE, com 0 se nao houver IP (o C6 nao
  // guarda um IP velho de uma rede anterior).
  {
    esp_netif_ip_info_t ip = { };
    if (esp_netif_t* n = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF")) {
      if (esp_netif_get_ip_info(n, &ip) != ESP_OK) { ip.ip.addr = 0; }
    }
    uint8_t m[5] = { C6_AJ_IP };
    memcpy(m + 1, &ip.ip.addr, 4);
    eh_host_peer_data_send(C6_MSG_HOST_AJUSTE, m, sizeof(m));
  }
  // O gerente faz o aviso, a espera de 30 ms, o deinit, deixa o controlador limpo para o cartao e
  // arma o G14.
  const tab5_c6_enlace_resposta_t r = tab5_c6_enlace_pedir_dormir(do_automatico, PRAZO_DORMIR_MS);
  switch (r) {
    case TAB5_C6_ENLACE_OK:
      xSemaphoreGive(s_trava_dormir);
      ESP_LOGI(TAG, "enlace desmontado: o C6 pode dormir");
      return true;
    case TAB5_C6_ENLACE_PRAZO:
      // O PRAZO nao cancela: o gerente ainda executa o DORMIR depois. Nao pausa; so espera mais para tentar.
      ESP_LOGE(TAG, "o gerente nao respondeu o DORMIR em %d ms - ele termina sozinho", PRAZO_DORMIR_MS);
      s_tentar_depois_ms = tab5_agora_ms() + PRAZO_TENTATIVA_MS;
      return nao("o gerente do enlace nao respondeu no prazo");
    case TAB5_C6_ENLACE_SEM_GERENTE:
      s_pausado = true;
      ESP_LOGE(TAG, "sem gerente do enlace - sono do C6 pausado neste boot");
      return nao("sem gerente do enlace");
    case TAB5_C6_ENLACE_EM_USO:   return nao("o enlace esta em uso (Bluetooth ou consulta ao C6)");
    case TAB5_C6_ENLACE_FALHOU_AVISO: return nao("o aviso ao C6 nao saiu");
    case TAB5_C6_ENLACE_CEDO:     return nao("acordou ha menos de 5 s");
    default:                      return nao("o enlace nao esta de pe");   // RECUSADO
  }
}

bool tab5_c6_sono_dormir(char* motivo, size_t tam) { return dormir(motivo, tam, false); }

bool tab5_c6_sono_acordar(void)
{
  if (enlace_de_pe()) { return true; }
  // DORMINDO, SUBINDO ou DESCENDO (um ACORDAR sem esperar pode estar em curso): o pedido entra na fila
  // atras dele e volta OK quando o enlace estiver de pe. FALHOU/DESLIGADO: o gerente responde RECUSADO.
  const tab5_c6_enlace_resposta_t r = tab5_c6_enlace_pedir_acordar(PRAZO_ACORDAR_MS);
  if (r == TAB5_C6_ENLACE_OK) { return true; }
  // A pausa (com prazo, ou de vez na 3a falha) ja foi marcada pelo ouvinte (PERDIDO vindo de DORMINDO).
  if (r == TAB5_C6_ENLACE_RECUSADO && tab5_c6_enlace_estado() == TAB5_C6_ENLACE_FALHOU) {
    ESP_LOGE(TAG, "o enlace falhou");
  } else {
    ESP_LOGW(TAG, "o enlace nao voltou (%s)", tab5_c6_enlace_resposta_texto(r));
  }
  return false;
}

void tab5_c6_sono_definir_info(tab5_c6_sono_info_fn fn) { s_info = fn; }

void tab5_c6_sono_iniciar(bool automatico)
{
  s_auto = automatico;
  if (automatico) { preparar(); }
}

void tab5_c6_sono_automatico(bool ligar)
{
  s_auto = ligar;
  if (ligar) { preparar(); }
}

void tab5_c6_sono_estado(tab5_c6_sono_estado_t* out)
{
  const uint32_t agora = tab5_agora_ms();
  const uint32_t desde = s_dormiu_em.load();
  out->estado            = estado_para_fora(tab5_c6_enlace_estado());
  out->entradas          = s_entradas.load();
  out->pelo_p4           = s_pelo_p4.load();
  out->pelo_c6           = s_pelo_c6.load();
  out->falhas            = s_falhas.load();
  out->ultimo_religar_ms = s_ultimo_religar_ms.load();
  out->dormindo_ms       = s_dormindo_ms.load() + (desde ? agora - desde : 0);
}
