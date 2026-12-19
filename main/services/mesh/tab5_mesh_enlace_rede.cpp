// Enlaces do Mesh que nao sao o cabo: a INTERNET (MQTT) e o BLUETOOTH. Sao so
// adaptadores finos sobre tab5_mesh_mqtt.cpp e tab5_mesh_ble.cpp para o
// contrato de mesh/tab5_mesh_enlace.hpp.

#include "esp_log.h"
#include "ajustes.h"
#include "tab5_mesh_ble.hpp"
#include "tab5_mesh_mqtt.hpp"
#include "mesh/tab5_mesh_enlace.hpp"
#include "mesh/tab5_mesh_interno.hpp"

static const char *TAG = "mesh";

// ---------------------------------------------------------------------------
// INTERNET
// ---------------------------------------------------------------------------
// Sem cabo e sem radio. Quem liga e desliga o MQTT e o laco do servico (ele o
// roda tambem como reserva e como proxy ao lado das outras vias), por isso
// iniciar e parar nao tem nada a fazer aqui.
static bool internet_iniciar(void) { return true; }
static void internet_parar(void)   { }

static bool internet_enviar(const uint8_t* corpo, size_t n) { return mesh_mqtt_enviar(corpo, n); }

static size_t internet_receber(uint8_t* buf, size_t max, uint32_t espera_ms)
{
  return mesh_mqtt_receber(buf, max, espera_ms);
}

// Internet: so com o MQTT conectado.
static bool internet_pronto(uint32_t) { return mesh_mqtt_conectado(); }

// A internet so leva difusao (a direta precisa de PKI).
static bool internet_pode_levar(uint32_t para) { return para == 0xFFFFFFFFu; }

const mesh_enlace_t MESH_ENLACE_INTERNET = {
  "internet", internet_iniciar, internet_parar, internet_enviar,
  internet_receber, internet_pronto, internet_pode_levar
};

// ---------------------------------------------------------------------------
// BLUETOOTH
// ---------------------------------------------------------------------------
static bool ble_iniciar(void)
{
  // Sem Grove e sem UART: o enlace BLE procura o no, conecta e entrega o
  // que chegar. O Bluetooth ja foi ligado por quem chamou.
  if (!mesh_ble_iniciar()) { ESP_LOGE(TAG, "enlace Bluetooth nao subiu"); return false; }
  return true;
}

static void ble_parar(void) { mesh_ble_parar(); }

static bool ble_enviar(const uint8_t* corpo, size_t n)
{
  if (!mesh_ble_conectado() && mesh_mqtt_conectado()) { return mesh_mqtt_enviar(corpo, n); }
  return mesh_ble_enviar(corpo, n);
}

// O enlace BLE ja entrega FromRadio inteiro, sem frame.
static size_t ble_receber(uint8_t* buf, size_t max, uint32_t espera_ms)
{
  return mesh_ble_receber(buf, max, espera_ms);
}

// Bluetooth: com o celular/no conectado, ou (so difusao) a internet
// cobrindo a falta dele.
static bool ble_pronto(uint32_t para)
{
  const bool difusao = (para == 0xFFFFFFFFu);
  return mesh_ble_conectado()
      || (difusao && mesh_mqtt_conectado() && !mesh_mqtt_em_proxy());   // a internet cobrindo a falta dele
}

static bool ble_pode_levar(uint32_t) { return true; }

const mesh_enlace_t MESH_ENLACE_BLE = {
  "Bluetooth", ble_iniciar, ble_parar, ble_enviar,
  ble_receber, ble_pronto, ble_pode_levar
};

// ---------------------------------------------------------------------------
// via -> enlace
// ---------------------------------------------------------------------------
const mesh_enlace_t* mesh_enlace_de(uint8_t via)
{
  if (via == AJUSTES_MESH_INTERNET)  { return &MESH_ENLACE_INTERNET; }
  if (via == AJUSTES_MESH_BLUETOOTH) { return &MESH_ENLACE_BLE; }
  if (via == AJUSTES_MESH_USB)       { return &MESH_ENLACE_USB; }
  return &MESH_ENLACE_SERIAL;
}
