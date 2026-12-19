// APP Mesh - pagina "Configurar", secao VIA: por onde o Tab5 fala com o no.
//   FALAR COM A MALHA POR  a via: cabo Grove, Bluetooth ou internet (so o Tab5 escolhe)
//   ESTADO                 no ar ou nao, e o enlace
//   NO BLUETOOTH           (so na via Bluetooth) procurar e escolher o no, esquecer o
//                          escolhido, e o PIN do pareamento
//   INTERNET               leva aos Servidores MQTT (a chave "internet quando faltar o
//                          no" mora la, so ali)
// A regra (varredura, trocar de via, gravar o no escolhido, o PIN) e do sistema e dos
// servicos: aqui so se desenha e se toca.
//
// O PIN tem dois jeitos: o FIXO (ALTERAR, fica salvo e e tentado primeiro) e o que o no
// PEDE NA HORA (modo aleatorio: ele mostra um PIN novo a cada pareamento). Neste, o app
// abre sozinho esta secao com o campo aberto (cfg_abrir_pin_do_no), e o numero vai so
// para este pareamento - nao e salvo, porque o proximo PIN do no sera outro.

#include "idioma.h"
#include "tab5_hash.hpp"
#include "tab5_ble.hpp"
#include "tab5_sinal.hpp"
#include "tab5_mesh_ble.hpp"
#include "tab5_usb.hpp"   // tab5_usb_serial_presente
#include "ajustes.h"
#include "tab5_ui.hpp"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app_mesh_cfg.hpp"

// Os alvos de toque: um por via (a partir de VIA_ESCOLHA_0, na ordem de AJUSTES_MESH_*),
// um por no encontrado (a partir de VIA_NO_0) e o resto.
enum { VIA_ESCOLHA_0 = 0, VIA_PROCURAR = 10, VIA_ESQUECER, VIA_PIN, VIA_INTERNET, VIA_PIN_DO_NO, VIA_NO_0 = 20 };

// Os nos Meshtastic que a varredura viu, do sinal mais forte ao mais fraco (a lista da
// ultima passada: o toque usa a mesma).
static tab5_ble_visto_t s_nos[TAB5_BLE_VISTOS];
static int              s_nos_n = 0;
// O campo do PIN foi aberto porque o no esta pedindo agora (e nao por ALTERAR).
static bool             s_pin_para_no = false;

static const char* via_nome(void)
{
  switch (tab5_mesh_via()) {
    case AJUSTES_MESH_BLUETOOTH: return tr("Bluetooth");
    case AJUSTES_MESH_INTERNET:  return tr("Internet");
    case AJUSTES_MESH_USB:       return tr("Cabo USB-A");
    default:                     return tr("Cabo Grove");
  }
}

// O valor curto na lista das secoes.
void cfg_via_resumo(int, char* out, size_t tam, bool* pend)
{
  *pend = false;   // nada daqui espera "gravar no no"
  snprintf(out, tam, "%s  ·  %s", via_nome(), tab5_mesh_no_ar() ? tr("no ar") : tr("fora do ar"));
}

// Muda quando algo que a pagina mostra muda.
uint32_t cfg_via_assinatura(int)
{
  char salvo[18], t[300];
  ajustes_mesh_ble_endereco(salvo);
  // A varredura do Bluetooth so entra quando a via e Bluetooth (so ai a lista
  // de nos aparece); senao cada varredura do proprio Mesh redesenhava a pagina.
  const bool bt = (ajustes_mesh_via() == AJUSTES_MESH_BLUETOOTH);
  snprintf(t, sizeof(t), "v|%d|%d|%s|%d|%s|%lu|%d|%d|%d|%lu|%d|%d", tab5_mesh_via(), tab5_mesh_no_ar(), tab5_mesh_enlace_descricao(),
           ajustes_mesh_via(), salvo, (unsigned long)ajustes_mesh_pin(), ajustes_mesh_internet(), tab5_ble_pronto(),
           bt ? tab5_ble_varrendo() : 0, bt ? (unsigned long)tab5_ble_versao() : 0UL, mesh_ble_esperando_pin(),
           tab5_usb_serial_presente());
  return tab5_fnv1a_txt(t);
}

// Guarda em s_nos so os aparelhos que anunciam o servico do Meshtastic.
static void nos_recarregar(void)
{
  s_nos_n = 0;
  const int n = tab5_ble_n_vistos();
  for (int i = 0; i < n && s_nos_n < TAB5_BLE_VISTOS; ++i) {
    tab5_ble_visto_t v;
    if (!tab5_ble_visto(i, &v) || !v.meshtastic) { continue; }
    int j = s_nos_n++;
    while (j > 0 && s_nos[j - 1].rssi < v.rssi) { s_nos[j] = s_nos[j - 1]; --j; }   // por sinal
    s_nos[j] = v;
  }
}

// O bloco da via Bluetooth: o no escolhido, a procura e a lista, e o PIN.
static int desenhar_bluetooth(lgfx::LovyanGFX& d, const area_t& pa, int y, const char* salvo)
{
  const bool pronto = tab5_ble_pronto();
  const bool varrendo = tab5_ble_varrendo();
  nos_recarregar();

  y = kit_grupo(d, pa, y, tr("NÓ BLUETOOTH"));
  kit_cartao_abrir(y);
  y = kit_info(d, pa, y, tr("Nó escolhido"), salvo[0] ? salvo : tr("o primeiro que aparecer"));
  y = kit_acao(d, pa, y, varrendo ? tr("Procurando...") : tr("Procurar nó Bluetooth"),
               pronto && !varrendo ? TEMA_DESTAQUE : TEMA_TEXTO_3, pronto && !varrendo ? VIA_PROCURAR : -1);
  if (salvo[0]) { y = kit_acao(d, pa, y, tr("Esquecer o nó Bluetooth"), TEMA_ALERTA, VIA_ESQUECER); }
  y = kit_cartao_fechar(d, pa, y);
  y = kit_nota(d, pa, y, !pronto ? tr("O Bluetooth do Tab5 não está pronto (ligue em Ajustes > Bluetooth).")
                       : s_nos_n ? tr("Toque num nó para usar.")
                                 : tr("Nenhum nó Meshtastic visto ainda: toque em Procurar."));

  if (s_nos_n > 0) {
    y = kit_grupo(d, pa, y, tr("NÓS ENCONTRADOS"));
    kit_cartao_abrir(y);
    for (int i = 0; i < s_nos_n; ++i) {
      const tab5_ble_visto_t& v = s_nos[i];
      char end[18], dist[12], sub[64];
      tab5_ble_endereco_txt(v.addr, end);
      tab5_sinal_distancia_txt(v.rssi, v.p1m ? v.p1m : TAB5_SINAL_P1M_BLE, dist, sizeof(dist));
      snprintf(sub, sizeof(sub), "%s  ·  %d dBm %s", end, (int)v.rssi, dist);
      y = kit_escolha(d, pa, y, v.nome[0] ? v.nome : end, sub, strcmp(end, salvo) == 0, VIA_NO_0 + i);
    }
    y = kit_cartao_fechar(d, pa, y);
  }

  y = kit_grupo(d, pa, y, tr("PIN DO PAREAMENTO"));
  kit_cartao_abrir(y);
  char pin[16];
  snprintf(pin, sizeof(pin), "%06lu", (unsigned long)ajustes_mesh_pin());
  // O no esta pedindo o PIN que mostra na tela: a acao fica aqui tambem, para
  // quem fechou o campo sem querer ainda poder digitar dentro dos ~30 s.
  if (mesh_ble_esperando_pin()) {
    y = kit_acao(d, pa, y, tr("Digitar o PIN que o nó mostra"), TEMA_ALERTA, VIA_PIN_DO_NO);
  }
  y = kit_info(d, pa, y, tr("PIN"), pin);
  y = kit_acao(d, pa, y, tr("Alterar"), TEMA_DESTAQUE, VIA_PIN);
  y = kit_cartao_fechar(d, pa, y);
  return kit_nota(d, pa, y, tr("É o PIN fixo do nó (123456 nos sem tela). Se o nó mostra um PIN novo a cada "
                               "conexão, o Tab5 pergunta na hora."));
}

void cfg_via_desenhar(int, lgfx::LovyanGFX& d, const area_t& pa)
{
  const uint8_t via = ajustes_mesh_via();
  const bool no_ar = tab5_mesh_no_ar();
  char salvo[18];
  ajustes_mesh_ble_endereco(salvo);

  // QUATRO VIAS. O Grove ganha sozinho quando o C6L e achado no cabo; depois disso a
  // escolha aqui vale ate o proximo achado (ver ajustes.h).
  int y = kit_grupo(d, pa, TEMA_ESPACO_3, tr("FALAR COM A MALHA POR"));
  kit_cartao_abrir(y);
  y = kit_escolha(d, pa, y, tr("Cabo Grove"), tr("O Grove tem prioridade"), via == AJUSTES_MESH_SERIAL, VIA_ESCOLHA_0 + AJUSTES_MESH_SERIAL);
  // O estado da porta: o C6L espetado direto na USB-A (um cabo so, com energia e dados).
  y = kit_escolha(d, pa, y, tr("Cabo USB-A"), tab5_usb_serial_presente() ? tr("C6L na USB-A") : tr("nada na USB-A"),
                  via == AJUSTES_MESH_USB, VIA_ESCOLHA_0 + AJUSTES_MESH_USB);
  y = kit_escolha(d, pa, y, tr("Bluetooth"), "", via == AJUSTES_MESH_BLUETOOTH, VIA_ESCOLHA_0 + AJUSTES_MESH_BLUETOOTH);
  y = kit_escolha(d, pa, y, tr("Internet"), "", via == AJUSTES_MESH_INTERNET, VIA_ESCOLHA_0 + AJUSTES_MESH_INTERNET);
  y = kit_cartao_fechar(d, pa, y);

  y = kit_grupo(d, pa, y, tr("ESTADO"));
  kit_cartao_abrir(y);
  y = kit_info(d, pa, y, tr("Estado"), no_ar ? tr("no ar") : tr("fora do ar"), no_ar ? TEMA_SUCESSO : TEMA_TEXTO);
  y = kit_info(d, pa, y, tr("Enlace"), tr(tab5_mesh_enlace_descricao()), no_ar ? TEMA_SUCESSO : TEMA_TEXTO);
  y = kit_cartao_fechar(d, pa, y);

  if (via == AJUSTES_MESH_BLUETOOTH) { y = desenhar_bluetooth(d, pa, y, salvo); }

  // A chave da internet quando falta o no esta so nos Servidores MQTT: aqui, o atalho.
  y = kit_grupo(d, pa, y, tr("INTERNET"));
  kit_cartao_abrir(y);
  y = kit_ir(d, pa, y, tr("Internet quando faltar o nó"), ajustes_mesh_internet() ? tr("ligada") : tr("desligada"),
             TEMA_TEXTO_2, VIA_INTERNET);
  y = kit_cartao_fechar(d, pa, y);
  kit_nota(d, pa, y, tr("Com o nó no Bluetooth ou na USB-A o cabo Grove fica livre para o GPS."));
}

void cfg_via_tocar(int, int tx, int ty)
{
  const int id = kit_tocado(tx, ty, nullptr);
  if (id >= VIA_ESCOLHA_0 && id < VIA_ESCOLHA_0 + 4) {
    if (id - VIA_ESCOLHA_0 != ajustes_mesh_via()) {
      sistema_mesh_via((uint8_t)(id - VIA_ESCOLHA_0));
      sistema_pedir_redesenho();
    }
    return;
  }
  if (id >= VIA_NO_0 && id - VIA_NO_0 < s_nos_n) {
    // Tocar e o pedido de conectar: grava o no, e o Mesh reinicia pelo Bluetooth.
    const tab5_ble_visto_t& v = s_nos[id - VIA_NO_0];
    char end[18], m[64];
    tab5_ble_endereco_txt(v.addr, end);
    ajustes_definir_mesh_ble_endereco(end);
    sistema_mesh_via(AJUSTES_MESH_BLUETOOTH);
    snprintf(m, sizeof(m), tr("conectando a %s..."), v.nome[0] ? v.nome : end);
    cfg_aviso(m);
    return;
  }
  switch (id) {
    case VIA_PROCURAR:
      // Recusa quando o enlace esta conectando: diz, em vez de nao fazer nada.
      if (!tab5_ble_varrer(6000)) { cfg_aviso(tr("Bluetooth ocupado, tente de novo em instantes")); }
      sistema_pedir_redesenho();
      break;
    case VIA_ESQUECER:
      ajustes_definir_mesh_ble_endereco("");
      if (ajustes_mesh_via() == AJUSTES_MESH_BLUETOOTH) { sistema_mesh_reiniciar(); }
      sistema_pedir_redesenho();
      break;
    case VIA_PIN:   // o PIN fixo: 6 digitos no maximo (7 com o zero)
      s_pin_para_no = false;
      cfg_editar(ED_MESH_PIN, tr("PIN fixo do nó (123456 nos sem tela)"), "", 7, TECVIRT_NUMERO);
      break;
    case VIA_INTERNET:
      cfg_abrir_secao(SEC_SERVIDORES);
      break;
    case VIA_PIN_DO_NO:
      if (mesh_ble_esperando_pin()) { cfg_via_pedir_pin_do_no(); }
      break;
    default: break;
  }
}

// O no pediu o PIN agora: abre o campo (30 s para digitar o que ele mostra).
void cfg_via_pedir_pin_do_no(void)
{
  s_pin_para_no = true;
  cfg_editar(ED_MESH_PIN, tr("PIN que o nó mostra (30 s)"), "", 7, TECVIRT_NUMERO);
}

// O PIN digitado (ENVIAR) ou desistido (fechar o teclado).
bool cfg_via_edicao_fim(bool confirmar, const char* texto)
{
  const bool do_no = s_pin_para_no;
  s_pin_para_no = false;
  if (!confirmar || !texto[0]) { return false; }
  for (const char* c = texto; *c; ++c) {   // o teclado fisico pode mandar outra coisa
    if (!isdigit((unsigned char)*c)) { cfg_aviso(tr("o PIN só tem números")); return false; }
  }
  const uint32_t pin = (uint32_t)atol(texto);
  if (do_no) {
    // Pedido agora pelo no: vai so para este pareamento, nao e salvo.
    if (mesh_ble_esperando_pin()) { mesh_ble_digitar_pin(pin); }
    else                          { cfg_aviso(tr("o nó não está mais pedindo o PIN")); }
  } else {
    // PIN fixo: fica salvo e e tentado primeiro nas proximas conexoes.
    ajustes_definir_mesh_pin(pin);
    ajustes_definir_mesh_pin_na_tela(false);
    mesh_ble_tentar_de_novo();
  }
  return false;
}
