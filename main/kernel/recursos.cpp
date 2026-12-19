// Recursos - ver recursos.h.
#include "recursos.h"

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "esp_attr.h"   // EXT_RAM_BSS_ATTR
#include "esp_log.h"
#include "app.h"
#include "tab5_hora.hpp"
#include "energia.hpp"
#include "tab5_log.hpp"   // tab5_log_descarregar_logo
#include "tab5_mutex.hpp"
#include "idioma.h"   // N_(): os nomes sao traduzidos na tela (tr), nao no log

static const char* TAG = "recursos";

// A POLITICA: o que a suspensao preserva para cada recurso. Um lugar so - quem
// declara nao escolhe, so diz o que usa.
//   sem_sono  o sono leve fica proibido (o periferico nao acorda o P4, ou perde dado)
//   radio     o receptor do Wi-Fi fica ligado (modem sleep perde quadros)
//   rede      o Wi-Fi nao cochila (o servico atende quem chega)
//   tela      a tela fica acesa
typedef struct { const char* nome; bool sem_sono; bool radio, rede, tela; } politica_t;
static const politica_t POLITICA[RECURSO_N] = {
  /* CAMERA          */ { N_("camera"),          true,  false, false, false },   // o ISP e o PPA nao acordam o P4 do sono leve
  /* SOM             */ { N_("som"),             true,  false, false, false },   // o I2S nao acorda o P4 do sono leve
  /* PROCESSAMENTO   */ { N_("processamento"),   false, false, false, false },   // so conta pesada: o sono leve segue valendo
  /* REDE            */ { N_("rede"),            true,  false, true,  false },   // o SDIO do C6 nao acorda o P4 do sono leve
  /* RADIO_ESCUTA    */ { N_("radio"),           false, true,  false, false },   // sem_sono=false: quem trava o sono e tab5_wifi_cochilo (ECONOMIA_SEGURA_WIFI), so com Wi-Fi conectado e receptor pedido
  /* SERIAL_GROVE    */ { N_("serial do Grove"), true,  false, false, false },   // a UART perde bytes acordando do sono leve
  /* USB_HOST        */ { N_("USB-A"),           true,  false, false, false },   // o barramento USB nao dorme
  /* CARTAO          */ { N_("cartao"),          true,  false, false, false },   // gravacao longa: sem pausas
  /* ENERGIA_EXTERNA */ { N_("tomada"),          true,  false, false, false },   // na tomada a resposta vale mais que a economia
  /* TELA_ACESA      */ { N_("tela acesa"),      false, false, false, true  },
  /* PINOS           */ { N_("pinos"),           true,  false, false, false },   // a serial perde bytes e o PWM para no sono leve
};

// Na PSRAM (R2): so tarefas leem e escrevem (sob o s_mux), nenhuma ISR nem
// gancho do sono leve. O s_mux e o s_vale ficam na interna (o arquivo nao
// entra no linker.lf por causa do portMUX).
EXT_RAM_BSS_ATTR static recurso_uso_t s_usos[RECURSOS_MAX];
static bool          s_vale[RECURSOS_MAX];
static portMUX_TYPE  s_mux = portMUX_INITIALIZER_UNLOCKED;

const char* sistema_recurso_nome(recurso_t r) { return r < RECURSO_N ? POLITICA[r].nome : "?"; }

// Um aplicar() por vez (DONO dos recursos, B4). Sem ela duas tarefas
// calculavam a uniao em momentos diferentes e aplicavam em ordem trocada: a
// conta velha chegava por ultimo e soltava o sono com SOM ou SERIAL_GROVE em
// uso. A foto e tirada DENTRO da vez: quem aplica por ultimo ve tudo.
// Ordem: s_aplicar_vez -> folha s_energia (em energia_pedir).
// NUNCA chamar sistema_recurso com uma folha na mao (s_vez do I2C, s_energia).
static Trava s_aplicar_vez;

// A uniao das politicas em uso, aplicada aos mecanismos de baixo (que tem as
// proprias travas e sao idempotentes), tudo dentro da s_aplicar_vez.
static void aplicar(void)
{
  bool sem_sono = false, radio = false, rede = false, tela = false;
  s_aplicar_vez.travar();
  taskENTER_CRITICAL(&s_mux);
  for (int i = 0; i < RECURSOS_MAX; ++i) {
    if (!s_vale[i]) { continue; }
    const politica_t& p = POLITICA[s_usos[i].r];
    sem_sono |= p.sem_sono; radio |= p.radio; rede |= p.rede; tela |= p.tela;
  }
  taskEXIT_CRITICAL(&s_mux);
  energia_pedir(ENERGIA_SEM_SONO,   ENERGIA_DONO_RECURSOS, sem_sono, 0);
  energia_pedir(ENERGIA_RECEPTOR,   ENERGIA_DONO_RECURSOS, radio, 0);
  energia_pedir(ENERGIA_REDE,       ENERGIA_DONO_RECURSOS, rede, 0);
  energia_pedir(ENERGIA_TELA_ACESA, ENERGIA_DONO_RECURSOS, tela, 0);
  s_aplicar_vez.destravar();
  sistema_acordar_interface();
}

bool sistema_recurso(recurso_t r, const char* quem, bool usando)
{
  if (r >= RECURSO_N || !quem) { return false; }
  bool mudou = false, ok = true;
  taskENTER_CRITICAL(&s_mux);
  int achou = -1, livre = -1;
  for (int i = 0; i < RECURSOS_MAX; ++i) {
    if (s_vale[i] && s_usos[i].r == r && !strncmp(s_usos[i].quem, quem, sizeof(s_usos[i].quem) - 1)) { achou = i; }
    if (!s_vale[i] && livre < 0) { livre = i; }
  }
  if (usando && achou < 0) {
    if (livre < 0) { ok = false; }
    else {
      s_usos[livre].r = r;
      strlcpy(s_usos[livre].quem, quem, sizeof(s_usos[livre].quem));
      s_usos[livre].desde_ms = tab5_agora_ms();
      s_vale[livre] = true;
      mudou = true;
    }
  } else if (!usando && achou >= 0) {
    s_vale[achou] = false;
    mudou = true;
  }
  taskEXIT_CRITICAL(&s_mux);
  if (!ok) { ESP_LOGE(TAG, "sem vaga para %s (%s): %d usos ao mesmo tempo", POLITICA[r].nome, quem, RECURSOS_MAX); return false; }
  if (!mudou) { return true; }
  ESP_LOGI(TAG, "%s %s: %s", usando ? "usando" : "solto", POLITICA[r].nome, quem);
  tab5_log_descarregar_logo();   // diagnostico do ADR-004: este log nao pode se perder num reinicio
  aplicar();
  return true;
}

int sistema_recursos(recurso_uso_t* out, int max)
{
  int n = 0;
  taskENTER_CRITICAL(&s_mux);
  for (int i = 0; i < RECURSOS_MAX && n < max; ++i) { if (s_vale[i]) { out[n++] = s_usos[i]; } }
  taskEXIT_CRITICAL(&s_mux);
  return n;
}

bool sistema_recurso_em_uso(recurso_t r)
{
  bool sim = false;
  taskENTER_CRITICAL(&s_mux);
  for (int i = 0; i < RECURSOS_MAX && !sim; ++i) { sim = s_vale[i] && s_usos[i].r == r; }
  taskEXIT_CRITICAL(&s_mux);
  return sim;
}

bool sistema_recurso_de(recurso_t r, const char* quem)
{
  if (!quem) { return false; }
  bool sim = false;
  taskENTER_CRITICAL(&s_mux);
  for (int i = 0; i < RECURSOS_MAX && !sim; ++i) {
    sim = s_vale[i] && s_usos[i].r == r && !strncmp(s_usos[i].quem, quem, sizeof(s_usos[i].quem) - 1);
  }
  taskEXIT_CRITICAL(&s_mux);
  return sim;
}

void recursos_resumo(char* out, size_t n)
{
  recurso_uso_t u[RECURSOS_MAX];
  const int k = sistema_recursos(u, RECURSOS_MAX);
  size_t p = 0;
  out[0] = 0;
  for (int i = 0; i < k && p < n; ++i) {
    const int w = snprintf(out + p, n - p, "%s%s(%s)", i ? " " : "", POLITICA[u[i].r].nome, u[i].quem);
    if (w < 0) { break; }
    p += (size_t)w;
  }
  if (!k) { snprintf(out, n, "nenhum"); }
}
