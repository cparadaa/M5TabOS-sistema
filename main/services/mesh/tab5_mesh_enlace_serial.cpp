// Enlace do Mesh pelo cabo Grove: a UART com o C6L e a maquina de quadros
// 0x94 0xC3 <tamanho> <corpo>. Implementa o contrato de
// mesh/tab5_mesh_enlace.hpp; o nucleo (tab5_mesh.cpp) nao sabe que existe UART.

#include "idioma.h"
#include "tab5_donos.hpp"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include <string.h>
#include <stdio.h>
#include "tab5_mutex.hpp"
#include "tab5_grove.hpp"
#include "tab5_hora.hpp"
#include "tab5_mesh.hpp"
#include "mesh/tab5_mesh_enlace.hpp"
#include "mesh/tab5_mesh_interno.hpp"

static const char *TAG = "mesh";

#define MESH_BAUD   115200

// O GROVE POR DENTRO (console 'mesh grove'): o que passou pela UART nos dois
// sentidos e o que o hardware dela reclamou. Bytes fora de quadro sao lixo de
// linha (ou texto de log do no, se ele estiver mandando); estouro de FIFO ou
// de buffer e byte perdido de verdade. Escritos so pela tarefa do servico
// (os de envio, sob s_tx).
static struct {
  uint32_t rx_bytes, tx_bytes, tx_quadros, fora_de_quadro, grandes;
  uint32_t ev_fifo, ev_cheio, ev_quadro, ev_paridade, ev_break;
} s_g;
static volatile bool s_rastro = false;   // 'mesh rastro': cada quadro no log
static QueueHandle_t s_uart_ev = nullptr;

// UM QUADRO POR VEZ NA UART (ver serial_enviar). Criada uma vez e nunca
// apagada: o enlace pode ser chamado da interface enquanto o servico para e
// sobe de novo. Quem impede escrever em UART fechada e o HAL (tab5_grove).
static Trava s_tx;

// A MAQUINA DE QUADROS fica aqui, e nao na tarefa, porque o quadro pode chegar
// em pedacos (varias chamadas de serial_receber) e porque um bloco lido pode
// trazer o fim de um quadro e o comeco de outro: o que sobra em s_entrada
// (s_ent_pos..s_ent_len) espera a proxima chamada.
static int      s_estado = 0;      // 0=procura 0x94  1=viu 0x94  2=tamanho  3=corpo
static size_t   s_usado = 0;
static size_t   s_falta = 0;
static uint8_t  s_tam_hi = 0;
static uint8_t  s_quadro[MESH_ENLACE_QUADRO_MAX];
static uint8_t  s_entrada[512];
static size_t   s_ent_pos = 0, s_ent_len = 0;

void tab5_mesh_rastro(bool ligado) { s_rastro = ligado; }

void tab5_mesh_grove_diag(char* out, size_t tam)
{
  snprintf(out, tam,
           "Grove: recebidos %lu bytes em %lu quadros bons, %lu bytes fora de quadro, %lu grandes demais\n"
           "       enviados %lu bytes em %lu quadros | ultimo quadro do no ha %lu ms\n"
           "UART:  estouro de FIFO %lu, buffer cheio %lu, erro de quadro %lu, paridade %lu, break %lu\n",
           (unsigned long)s_g.rx_bytes, (unsigned long)s_c_quadros, (unsigned long)s_g.fora_de_quadro,
           (unsigned long)s_g.grandes, (unsigned long)s_g.tx_bytes, (unsigned long)s_g.tx_quadros,
           (unsigned long)(s_ultimo_quadro_ms ? tab5_agora_ms() - s_ultimo_quadro_ms : 0),
           (unsigned long)s_g.ev_fifo, (unsigned long)s_g.ev_cheio, (unsigned long)s_g.ev_quadro,
           (unsigned long)s_g.ev_paridade, (unsigned long)s_g.ev_break);
}

// ---------------------------------------------------------------------------
// iniciar / parar
// ---------------------------------------------------------------------------
static bool serial_iniciar(void)
{
  memset(&s_g, 0, sizeof(s_g));
  // A maquina de quadros recomeca do zero a cada subida do servico.
  s_estado = 0; s_usado = 0; s_falta = 0; s_tam_hi = 0;
  s_ent_pos = 0; s_ent_len = 0;
  // A UART e do HAL: ele toma a posse do Grove, instala o driver e, se falhar,
  // desfaz tudo (inclusive a posse - o servico ainda nao esta ativo, entao
  // tab5_mesh_parar() nao soltaria nada).
  //
  // A UART NAO RECEBE COM O P4 EM SONO LEVE. Com a tela apagada o P4 dorme
  // entre eventos (contrato de economia, kernel/app.h), e o que o no manda
  // nesse intervalo se perde: mensagens que nunca chegavam e quadros cortados
  // virando nos de numero absurdo na NodeDB. Por isso o HAL segura o sono leve
  // (recurso "Meshtastic") enquanto o servico roda (a frequencia ainda desce).
  if (!tab5_grove_uart_abrir(GROVE_DONO_MESH, "Meshtastic", MESH_BAUD,
                             4096, 512, 20, &s_uart_ev)) {
    ESP_LOGE(TAG, "nao consegui abrir a UART do Grove (ocupado ou falha)");
    return false;
  }
  return true;
}

static void serial_parar(void)
{
  // O HAL fecha a porta para os escritores ANTES de apagar o driver: quem
  // estiver em serial_enviar termina e quem vier depois recebe false.
  tab5_grove_uart_fechar(GROVE_DONO_MESH, "Meshtastic");
  s_uart_ev = nullptr;   // a fila de eventos era do driver
}

// ---------------------------------------------------------------------------
// enviar
// ---------------------------------------------------------------------------
static bool serial_enviar(const uint8_t* corpo, size_t n)
{
  // UM QUADRO POR VEZ NA UART. Cabecalho e corpo sao duas escritas, e
  // escrevem aqui a tarefa do Mesh (batimento, configuracao) e a de interface
  // (texto, favorito, admin). Sem a trava, um batimento podia cair entre o
  // cabecalho e o corpo de uma mensagem: o no lia um tamanho e recebia outro
  // quadro no lugar - as duas se perdiam sem erro nenhum.
  s_tx.travar();
  uint8_t cab[4] = { 0x94, 0xC3, (uint8_t)(n >> 8), (uint8_t)(n & 0xFF) };
  // O contrato do enlace: false se nao escreveu. A escrita devolve -1 em erro
  // ou com a UART fechada (servico parando ou parado); o que foi aceito vai
  // para o buffer de 512 bytes do driver.
  const bool ok = tab5_grove_uart_escrever(GROVE_DONO_MESH, cab, sizeof(cab)) == (int)sizeof(cab)
               && tab5_grove_uart_escrever(GROVE_DONO_MESH, corpo, n) == (int)n;
  if (ok) {
    s_g.tx_bytes += (uint32_t)(n + 4);
    ++s_g.tx_quadros;
  }
  s_tx.destravar();
  if (s_rastro) { ESP_LOGW("grove", "TX campo %d, %u bytes%s", n ? (corpo[0] >> 3) : 0, (unsigned)n, ok ? "" : " - FALHOU"); }
  return ok;
}

// A rajada de 0x94 que tira o radio do modo de baixo consumo da serial (ver
// pedir_apresentacao em tab5_mesh.cpp, que decide QUANDO). Sob a mesma trava
// de um quadro por vez.
void mesh_serial_acordar(void)
{
  uint8_t acorda[32];
  memset(acorda, 0x94, sizeof(acorda));
  s_tx.travar();
  tab5_grove_uart_escrever(GROVE_DONO_MESH, acorda, sizeof(acorda));   // -1 se fechada: nada a fazer
  s_tx.destravar();
}

// ---------------------------------------------------------------------------
// receber
// ---------------------------------------------------------------------------
// Um byte para a maquina de quadros. true = fechou um quadro (esta em s_quadro,
// com s_usado bytes).
static bool alimentar(uint8_t b)
{
  switch (s_estado) {
    case 0: if (b == 0x94) { s_estado = 1; } else { ++s_g.fora_de_quadro; } break;
    case 1: s_estado = (b == 0xC3) ? 2 : (b == 0x94 ? 1 : 0); break;
    case 2: s_tam_hi = b; s_estado = 3; break;
    case 3: {
      s_falta = ((size_t)s_tam_hi << 8) | b;
      s_usado = 0;
      if (s_falta == 0) { s_estado = 0; }
      else if (s_falta > sizeof(s_quadro)) {
        // PULA O CORPO, nao volta a procurar cabecalho dentro dele.
        //
        // Voltando ao estado 0 a maquina passava a varrer os proprios bytes
        // do frame descartado atras de 0x94 0xC3 - e essa dupla aparece por
        // acaso em dado binario. Encontrando uma, ela lia um "tamanho" que e
        // lixo e engolia o frame BOM que vinha depois. Uma mensagem some, e
        // nada no log diz por que.
        ESP_LOGW(TAG, "quadro de %u bytes nao cabe - pulando", (unsigned)s_falta);
        ++s_g.grandes;
        s_estado = 5;
      }
      else { s_estado = 4; }
      break;
    }
    case 5:                      // engolindo um frame grande demais
      if (--s_falta == 0) { s_estado = 0; }
      break;
    case 4:
      s_quadro[s_usado++] = b;
      if (s_usado >= s_falta) {
        if (s_rastro) {
          int cf = s_usado ? (s_quadro[0] >> 3) : 0;
          if (cf == 1 && s_usado > 5) { cf = s_quadro[5] >> 3; }   // o id (fixo32) antes da variante
          ESP_LOGW("grove", "RX campo %d, %u bytes", cf, (unsigned)s_usado);
        }
        s_estado = 0;
        return true;
      }
      break;
  }
  return false;
}

static size_t serial_receber(uint8_t* buf, size_t max, uint32_t espera_ms)
{
  // SO LE A UART QUANDO NAO SOBROU NADA do bloco anterior: os bytes que ficaram
  // (o comeco do proximo quadro) vem primeiro, na ordem.
  if (s_ent_pos >= s_ent_len) {
    s_ent_pos = 0;
    s_ent_len = 0;
    // ACORDA NO PRIMEIRO BYTE, LE O RESTO NA HORA. uart_read_bytes so volta
    // com o tamanho pedido OU no prazo: pedindo 256, um quadro de 60 bytes
    // ficava esperando os 200 ms inteiros - cada mensagem chegava atrasada, e o
    // laco inteiro (fila de envio, internet) andava nesse passo. Esperar
    // UM byte dorme igual quando a serial esta quieta e acorda quando ela fala.
    // O QUE O HARDWARE DA UART RECLAMOU desde a ultima volta (ver s_g).
    if (s_uart_ev) {
      uart_event_t ev;
      while (xQueueReceive(s_uart_ev, &ev, 0) == pdTRUE) {
        switch (ev.type) {
          case UART_FIFO_OVF:    ++s_g.ev_fifo; break;
          case UART_BUFFER_FULL: ++s_g.ev_cheio; break;
          case UART_FRAME_ERR:   ++s_g.ev_quadro; break;
          case UART_PARITY_ERR:  ++s_g.ev_paridade; break;
          case UART_BREAK:       ++s_g.ev_break; break;
          default: break;
        }
        if (s_rastro && ev.type != UART_DATA) { ESP_LOGW("grove", "evento da UART %d", (int)ev.type); }
      }
    }
    int lidos = tab5_grove_uart_ler(GROVE_DONO_MESH, s_entrada, 1, espera_ms);
    if (lidos <= 0) { return 0; }
    size_t disponivel = tab5_grove_uart_disponivel(GROVE_DONO_MESH);
    if (disponivel > 0) {
      if (disponivel > sizeof(s_entrada) - 1) { disponivel = sizeof(s_entrada) - 1; }
      const int mais = tab5_grove_uart_ler(GROVE_DONO_MESH, s_entrada + 1, disponivel, 0);
      if (mais > 0) { lidos += mais; }
    }
    s_g.rx_bytes += (uint32_t)lidos;
    s_ent_len = (size_t)lidos;
  }

  // Alimenta a maquina ate fechar UM quadro; o resto do bloco fica para a
  // proxima chamada.
  while (s_ent_pos < s_ent_len) {
    if (alimentar(s_entrada[s_ent_pos++])) {
      // Nao cabe no buffer de quem chamou: descarta inteiro (meio quadro
      // seria lido como lixo). Hoje nao acontece: o laco usa o mesmo teto.
      if (s_usado > max) { ++s_g.grandes; return 0; }
      memcpy(buf, s_quadro, s_usado);
      return s_usado;
    }
  }
  return 0;
}

// Serial (Grove): so depois do aperto de mao - o radio terminou o dump de
// configuracao (s_config_ok_ms). Radio sem aperto de mao = fio mudo: o que
// a gente escreve nao tem quem leia.
static bool serial_pronto(uint32_t) { return s_config_ok_ms != 0; }

// O cabo leva tudo (difusao e direta).
static bool serial_pode_levar(uint32_t) { return true; }

const mesh_enlace_t MESH_ENLACE_SERIAL = {
  "Grove", serial_iniciar, serial_parar, serial_enviar,
  serial_receber, serial_pronto, serial_pode_levar
};
