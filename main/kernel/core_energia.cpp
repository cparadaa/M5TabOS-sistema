// CORE - a energia: tela acesa por pedido, contrato de economia (trava de sono
// leve), troca do relogio e do link do painel na tarefa de interface e o perfil
// de hardware (o que os apps e as preferencias mantem ligado). Partido de
// core.cpp (o motor); o que as partes compartilham esta em core_interno.hpp.

#include "tab5_camera.hpp"
#include "ajustes.h"
#include "tab5_wifi.hpp"
#include "tab5_usb.hpp"
#include "grove.hpp"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_pm.h"
#include "core_interno.hpp"
#include "energia.hpp"
#include "tab5_mutex.hpp"

// TELA ACESA POR PEDIDO (app.h) e CONTRATO DE ECONOMIA: o estado mora no
// gerente de energia (kernel/energia). A interface ve a conta a cada volta;
// quando ela zera, o prazo de repouso conta DAQUELE instante - soltar depois de
// uma hora acesa nao pode apagar a tela na hora.
volatile bool s_pedir_acordar = false;

// CASCAS (ADR-004 fase 2): os bits antigos viram pedidos com dono no gerente.
// Migracao gradual - quem chama nao muda.
static const char* dono_economia(uint32_t bit)
{
  return bit == ECONOMIA_SEGURA_WIFI ? ENERGIA_DONO_COCHILO
       : bit == ECONOMIA_SEGURA_TESTE ? ENERGIA_DONO_TESTE : ENERGIA_DONO_RECURSOS;
}
static const char* dono_acordado(uint32_t bit)
{
  return bit == SISTEMA_ACORDADO_NAVEGADOR ? ENERGIA_DONO_NAVEGADOR : ENERGIA_DONO_RECURSOS;
}
// O bit APP tem dono por app: "app:<nome do app na frente>". Todos os chamadores
// rodam na ui com o app certo na frente; sem app (nao deveria), "app:?".
static void dono_do_app(char* d, size_t tam)
{
  const char* nome = sistema_app_atual();
  snprintf(d, tam, ENERGIA_DONO_APP "%s", nome ? nome : "?");
}

economia_t sistema_economia(void) { return tab5_power_em_repouso() ? ECONOMIA_REPOUSO : ECONOMIA_ACORDADO; }

void sistema_economia_segurar(uint32_t quem, bool sim)
{
  for (uint32_t b = 1; b && b <= quem; b <<= 1) {
    if (quem & b) { energia_pedir(ENERGIA_SEM_SONO, dono_economia(b), sim, 0); }
  }
}
uint32_t sistema_economia_seguros(void)
{
  uint32_t r = 0;
  if (energia_tem(ENERGIA_SEM_SONO, ENERGIA_DONO_COCHILO))  { r |= ECONOMIA_SEGURA_WIFI; }
  if (energia_tem(ENERGIA_SEM_SONO, ENERGIA_DONO_TESTE))    { r |= ECONOMIA_SEGURA_TESTE; }
  if (energia_tem(ENERGIA_SEM_SONO, ENERGIA_DONO_RECURSOS)) { r |= ECONOMIA_SEGURA_RECURSOS; }
  return r;
}
void sistema_manter_acordado(uint32_t motivo, bool sim)
{
  for (uint32_t b = 1; b && b <= motivo; b <<= 1) {
    if (!(motivo & b)) { continue; }
    if (b == SISTEMA_ACORDADO_APP) {
      char dono[ENERGIA_DONO_MAX];
      dono_do_app(dono, sizeof(dono));
      energia_pedir(ENERGIA_TELA_ACESA, dono, sim, 0);
    } else {
      energia_pedir(ENERGIA_TELA_ACESA, dono_acordado(b), sim, 0);
    }
  }
}
uint32_t sistema_acordado_bits(void)
{
  uint32_t r = 0;
  if (energia_tem_prefixo(ENERGIA_TELA_ACESA, ENERGIA_DONO_APP)) { r |= SISTEMA_ACORDADO_APP; }
  if (energia_tem(ENERGIA_TELA_ACESA, ENERGIA_DONO_RECURSOS))  { r |= SISTEMA_ACORDADO_RECURSOS; }
  if (energia_tem(ENERGIA_TELA_ACESA, ENERGIA_DONO_NAVEGADOR)) { r |= SISTEMA_ACORDADO_NAVEGADOR; }
  return r;
}

// TROCA DO RELOGIO DO PAINEL SO NA TAREFA DE INTERFACE. Trocar o relogio
// destroi e recria o painel - e as paginas junto. No modo direto a interface
// escreve NAS PAGINAS durante toda a passada de desenho: destruir o painel de
// outra tarefa (o console) no meio disso seria escrever em memoria liberada.
// Quem nao e a interface deixa o pedido, acorda a interface e ESPERA NO
// SEMAFORO que ela da ao terminar - nada de perguntar a cada 10 ms.
static std::atomic<int> s_relogio_pedido{0};
static std::atomic<int> s_relogio_resposta{0};   // 1 = ok, -1 = falhou
SemaphoreHandle_t s_relogio_feito = nullptr;   // criado com a interface (sistema_iniciar)

bool sistema_trocar_relogio_painel(int mhz)
{
  if (sistema_na_interface() || !s_tarefa_interface) { return tab5_power_relogio_dpi(mhz); }
  if (!s_relogio_feito) { return false; }
  xSemaphoreTake(s_relogio_feito, 0);   // sobra de um pedido que desistiu de esperar
  s_relogio_resposta.store(0);
  s_relogio_pedido.store(mhz);
  sistema_acordar_interface();
  if (xSemaphoreTake(s_relogio_feito, pdMS_TO_TICKS(5000)) != pdTRUE) { return false; }
  return s_relogio_resposta.load() == 1;
}

// O mesmo pedido, para a velocidade do link DSI (teste: 'tela link').
static std::atomic<int> s_link_pedido{0};

bool sistema_trocar_link_painel(int mbps)
{
  if (sistema_na_interface() || !s_tarefa_interface) { return tab5_power_link_dsi(mbps); }
  if (!s_relogio_feito) { return false; }
  xSemaphoreTake(s_relogio_feito, 0);
  s_relogio_resposta.store(0);
  s_link_pedido.store(mbps);
  sistema_acordar_interface();
  if (xSemaphoreTake(s_relogio_feito, pdMS_TO_TICKS(5000)) != pdTRUE) { return false; }
  return s_relogio_resposta.load() == 1;
}

// O mesmo para o teto do CPU ('energia teto') e para reaplicar o PM ('piscada
// pm'): o esp_pm so e mexido na tarefa de interface. 0 = sem pedido.
static std::atomic<int> s_teto_pedido{0};
static std::atomic<bool> s_pm_pedido{false};

bool sistema_trocar_teto_cpu(int mhz)
{
  if (sistema_na_interface() || !s_tarefa_interface) { return tab5_power_teto_cpu(mhz); }
  if (!s_relogio_feito || mhz <= 0) { return false; }
  xSemaphoreTake(s_relogio_feito, 0);
  s_relogio_resposta.store(0);
  s_teto_pedido.store(mhz);
  sistema_acordar_interface();
  if (xSemaphoreTake(s_relogio_feito, pdMS_TO_TICKS(5000)) != pdTRUE) { return false; }
  return s_relogio_resposta.load() == 1;
}

bool sistema_reaplicar_pm(void)
{
  if (sistema_na_interface() || !s_tarefa_interface) { return tab5_power_pm_reaplicar(); }
  if (!s_relogio_feito) { return false; }
  xSemaphoreTake(s_relogio_feito, 0);
  s_relogio_resposta.store(0);
  s_pm_pedido.store(true);
  sistema_acordar_interface();
  if (xSemaphoreTake(s_relogio_feito, pdMS_TO_TICKS(5000)) != pdTRUE) { return false; }
  return s_relogio_resposta.load() == 1;
}

void atender_pedido_de_relogio(void)
{
  const int teto = s_teto_pedido.exchange(0);
  if (teto != 0) {
    s_relogio_resposta.store(tab5_power_teto_cpu(teto) ? 1 : -1);
    xSemaphoreGive(s_relogio_feito);
  }
  if (s_pm_pedido.exchange(false)) {
    s_relogio_resposta.store(tab5_power_pm_reaplicar() ? 1 : -1);
    xSemaphoreGive(s_relogio_feito);
  }
  const int mbps = s_link_pedido.exchange(0);
  if (mbps != 0) {
    s_relogio_resposta.store(tab5_power_link_dsi(mbps) ? 1 : -1);
    xSemaphoreGive(s_relogio_feito);
  }
  const int mhz = s_relogio_pedido.exchange(0);
  if (mhz == 0) { return; }
  s_relogio_resposta.store(tab5_power_relogio_dpi(mhz) ? 1 : -1);
  xSemaphoreGive(s_relogio_feito);
}

// ---------------------------------------------------------------------------
// Perfil de boot: a uniao do que os apps precisam que EXISTA
// ---------------------------------------------------------------------------
tab5_perfil_t sistema_perfil_de_boot(void)
{
  tab5_perfil_t u;
  u.brilho = 80;

  // So as flags de FASE 1 - as que decidem se o driver chega a ser
  // inicializado. Se UM app precisa do IMU, o IMU existe para todos; nao ha
  // como inicializa-lo depois do M5.begin().
  for (int i = 0; i < SISTEMA_NUM_APPS; ++i) {
    const tab5_perfil_t& p = SISTEMA_APPS[i]->perfil;
    u.imu          = u.imu          || p.imu;
    u.microfone    = u.microfone    || p.microfone;
    u.alto_falante = u.alto_falante || p.alto_falante;
    u.rtc          = u.rtc          || p.rtc;
  }
  return u;
}

// TODA preferencia salva entra no perfil AQUI, e em nenhum outro lugar.
//
// Nasceu de um bug: o Grove ficava desligado no boot mesmo com a
// preferencia gravada como ligada, e so acendia quando algum app era aberto -
// porque a regra morava no caminho de abrir app e o boot nao passava por ele.
// A tela mostrava "ON" e o hardware estava OFF, que e a pior combinacao.
//
// Regra: o perfil do app diz o que ELE precisa; esta funcao impoe o que o
// USUARIO pediu. O app so pode SOMAR - por isso tudo aqui e "||", nunca "=".
void sistema_impor_preferencias(tab5_perfil_t& p)
{
  p.brilho   = ajustes_brilho();                          // preferencia vence sempre
  // "necessario" = a stack ja subiu neste boot (tab5_wifi_pilha_de_pe, HAL)
  // OU o usuario quer WiFi ligado (ajustes_wifi, servico) - a conta mora
  // AQUI, porque so o kernel pode ler as duas sem inverter
  // a dependencia (ver docs/ESCREVENDO_APPS.md secao 8).
  p.radio    = p.radio    || tab5_wifi_pilha_de_pe() || ajustes_wifi()
             || ajustes_bluetooth();   // o C6 e o radio do Bluetooth
  p.grove_5v = p.grove_5v || ajustes_grove();
  // O USB-A (services/tab5_usb): o pendrive tem que ter energia para ser
  // visto quando for espetado - nao da para esperar alguem pedir.
  // Em repouso sem ninguem usando, services/tab5_usb os corta (tab5_usb_repouso):
  // um perfil reaplicado no meio nao pode religar.
  p.usb_a_5v = p.usb_a_5v || (ajustes_usb_a() && !tab5_usb_cortado());

  // CAMERA VIROU SERVICO (contagem de referencia, ver o aviso
  // grande em tab5_camera.hpp) - MESMA RAZAO do Grove acima: um app aberto
  // AGORA nao pode decidir sozinho se desliga CAM_RST, porque quem esta
  // usando a camera pode ser outra coisa (o comando de console 'foto', por
  // exemplo) que nao passa pelo perfil de app nenhum. tab5_camera_ativa()
  // OR'd aqui garante que reaplicar o perfil de QUALQUER app, a qualquer
  // momento, nunca corta a energia de um consumidor que segue vivo.
  p.camera   = p.camera   || tab5_camera_ativa();

  // PARTES DE FUNDO (kernel/fundo.h): o que cada uma declarou precisar entra
  // aqui - pelo MESMO motivo da camera acima: quem esta na tela nao pode
  // desligar o WiFi de um envio que roda em fundo.
  fundo_somar_perfil(p);
}

tab5_perfil_t perfil_da_home(void)
{
  tab5_perfil_t p;                    // nada ligado
  sistema_impor_preferencias(p);      // o que o usuario pediu entra aqui
  return p;
}

// Declarado em app.h. Monta o perfil de QUEM ESTA NA TELA agora - o app aberto
// ou a home - e aplica. E o unico jeito de um ajuste valer imediatamente sem o
// app mexer no hardware por fora, por cima da regra de que ele so pode somar.
// PEDE uma re-sondagem do Grove. Nao bloqueia: o trabalho acontece no proximo
// ciclo do loop de interface, que PARA o dono atual (Mesh ou GPS, os dois sao
// servico agora - ver o bloco de resondagem la embaixo) antes de sondar de
// novo. Isto recusava quando o dono era GPS, porque o
// Azimutal lia a UART direto e uma sondagem por cima quebraria a leitura;
// GPS virou servico com o mesmo desligamento limpo que o Mesh ja tinha, e a
// recusa deixou de fazer sentido.
bool sistema_grove_redetectar(void)
{
  grove_pedir_sondagem();
  s_sujo_layout = true;
  return true;
}

bool sistema_grove_sondando(void) { return grove_sondando(); }

// APLICAR O PERFIL PELO KERNEL (B2). Luz e clock so na tarefa ui e com a tela
// acesa. Em repouso, ou vindo de outra tarefa (console), os trilhos valem ja -
// o Mesh precisa do 5V do Grove no escuro - e o resto fica pendente: o
// fundo.cpp reaplica na ui assim que a tela estiver acesa.
void aplicar_perfil(const tab5_perfil_t& p)
{
  const bool na_ui = sistema_na_interface() || !s_tarefa_interface;   // antes da ui: boot
  if (!na_ui || tab5_power_em_repouso()) {
    tab5_power_aplicar_trilhos(p);
    sistema_perfil_mudou();
    return;
  }
  tab5_power_aplicar(p);
}

void sistema_reaplicar_perfil(void)
{
  tab5_perfil_t p = app_vivo() ? s_app->perfil : tab5_perfil_t();
  sistema_impor_preferencias(p);
  aplicar_perfil(p);
}
