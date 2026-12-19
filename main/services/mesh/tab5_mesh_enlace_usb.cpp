// Enlace do Mesh pela USB-A: o C6L espetado direto no Tab5 (a USB dele e o USB
// Serial/JTAG da Espressif, uma serial CDC-ACM). Um cabo so, com energia e dados.
// Implementa o contrato de mesh/tab5_mesh_enlace.hpp; a conversa com a porta e do
// servico tab5_usb (tab5_usb_serial_*), o enquadramento 0x94 0xC3 e o mesmo da
// serial do Grove (mesh/mesh_quadro.hpp).

#include "ajustes.h"
#include "tab5_mutex.hpp"
#include "tab5_usb.hpp"
#include "esp_log.h"
#include <string.h>
#include "mesh/tab5_mesh_enlace.hpp"
#include "mesh/mesh_quadro.hpp"
#include "mesh/tab5_mesh_interno.hpp"

static const char *TAG = "mesh";

static mesh_quadro_t s_q;                 // a maquina de quadros (so a tarefa do servico)
static uint8_t       s_entrada[512];      // o bloco lido; o que sobra espera a proxima chamada
static size_t        s_ent_pos = 0, s_ent_len = 0;

// O quadro de envio (cabecalho + corpo) sai numa escrita so; a trava garante um
// por vez (escrevem a tarefa do Mesh e a de interface).
static Trava   s_tx;
static uint8_t s_envio[4 + MESH_ENLACE_QUADRO_MAX];

static bool usb_iniciar(void)
{
  mesh_quadro_zerar(&s_q);
  s_ent_pos = 0; s_ent_len = 0;
  // Os 5V da USB-A pelo caminho de sempre (o ajuste do USB-A e o perfil de
  // energia, como o ajuste do Grove): ligados de novo se estavam desligados ou
  // cortados pelo repouso.
  if (!ajustes_usb_a() || tab5_usb_cortado()) { tab5_usb_ligar(true); }
  tab5_usb_serial_usar(true);   // com a tela apagada os 5V nao caem: o C6L fica vivo
  return true;
}

static void usb_parar(void) { tab5_usb_serial_usar(false); }

static bool usb_enviar(const uint8_t* corpo, size_t n)
{
  if (n > MESH_ENLACE_QUADRO_MAX) { return false; }
  s_tx.travar();
  mesh_quadro_cabecalho(n, s_envio);
  memcpy(s_envio + 4, corpo, n);
  const bool ok = tab5_usb_serial_escrever(s_envio, n + 4);   // false se nao escreveu: o contrato
  s_tx.destravar();
  return ok;
}

static size_t usb_receber(uint8_t* buf, size_t max, uint32_t espera_ms)
{
  // So le do servico quando nao sobrou nada do bloco anterior.
  if (s_ent_pos >= s_ent_len) {
    s_ent_pos = 0;
    s_ent_len = tab5_usb_serial_ler(s_entrada, sizeof(s_entrada), espera_ms);
    if (s_ent_len == 0) { return 0; }
  }
  const uint32_t grandes = s_q.grandes;
  const size_t n = mesh_quadro_extrair(&s_q, s_entrada, s_ent_len, &s_ent_pos, buf, max);
  if (s_q.grandes != grandes) { ESP_LOGW(TAG, "USB: quadro grande demais - descartado"); }
  return n;
}

// So depois do aperto de mao (o radio terminou o dump de configuracao) e com o
// C6L ainda espetado.
static bool usb_pronto(uint32_t) { return tab5_usb_serial_presente() && s_config_ok_ms != 0; }

// O cabo leva tudo (difusao e direta).
static bool usb_pode_levar(uint32_t) { return true; }

// O C6L acabou de ser (re)espetado? Verdadeiro uma vez a cada subida da presenca: o
// radio reiniciou, e o servico pede a configuracao na hora (como no Bluetooth).
bool mesh_usb_conectou_agora(void)
{
  static bool estava = false;
  const bool esta = tab5_usb_serial_presente();
  const bool subiu = esta && !estava;
  estava = esta;
  return subiu;
}

const mesh_enlace_t MESH_ENLACE_USB = {
  "USB", usb_iniciar, usb_parar, usb_enviar,
  usb_receber, usb_pronto, usb_pode_levar
};
