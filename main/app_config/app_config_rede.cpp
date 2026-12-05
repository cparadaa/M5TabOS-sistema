// APP: Ajustes - as paginas de rede e radio: Wi-Fi, Bluetooth, ESP-NOW,
// cada uma com o desenho e o toque. A via do Mesh, o no Bluetooth e o PIN ficam no
// app Mesh (Configurar > Via). Partido de app_config.cpp (o app); o que as partes
// compartilham esta em app_config_interno.hpp.

#include "tab5_hora.hpp"
#include "app.h"
#include "ajustes.h"
#include "idioma.h"
#include "tab5_wifi.hpp"
#include "tab5_ble.hpp"
#include "tab5_sinal.hpp"
#include "tab5_espnow.hpp"
#include "tab5_teclado.hpp"
#include "tab5_ui.hpp"
#include "pintura.hpp"
#include "lista.hpp"
#include "teclado_virtual.hpp"
#include "trabalho.hpp"
#include "esp_log.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "app_config_interno.hpp"

static int       s_bt_n = 0;
static tab5_ble_visto_t s_bt[TAB5_BLE_VISTOS];

// ---- Wi-Fi -----------------------------------------------------------------
// Estado, ligar/desligar, procurar, e a LISTA de redes em volta. Tocar numa
// rede conhecida conecta; numa nova, pede a senha (teclado da tela ou do
// ExtPort1), guarda cifrada no cartao e conecta. Tocar duas vezes na rede em
// uso a esquece.
static const int WF_ITEM_A = 92;
lista_t   s_l_wifi;
uint32_t  s_wf_ver = 0;
static int       s_wf_n = 0;
static tab5_wifi_visto_t s_wf[TAB5_WIFI_MAX_VISTAS];
bool      s_wf_senha = false;          // editando a senha de s_wf_alvo
static char      s_wf_alvo[33];
char      s_wf_txt[65];
static char      s_wf_campo[70];          // o que esta pintado no campo da senha
static char      s_wf_esquecer[33];           // 1o toque na rede em uso
static uint32_t  s_wf_esquecer_ms = 0;

// Os alvos de toque da pagina (kit_tocado devolve um destes).
enum { WF_LIGAR, WF_PROCURAR, WF_COCHILO, WF_CAPA };
// Onde a pagina desenhou a lista de redes (o toque e o desenho da lista usam o mesmo y).
static int s_wf_y_lista = CONTEUDO_Y;

static bool wf_em_uso(const char* ssid)
{
  return tab5_wifi_estado() == TAB5_WIFI_CONECTADO && strcmp(tab5_wifi_ssid(), ssid) == 0;
}

int wf_item_altura(int, void*) { return WF_ITEM_A; }
void wf_item_desenhar(lgfx::LovyanGFX& d, int i, int x0, int y, int largura, void*)
{
  if (i < 0 || i >= s_wf_n) { return; }
  const tab5_wifi_visto_t& v = s_wf[i];
  // Uma linha de cartao: fundo recuado 12 px de cada lado e a divisoria em cima.
  d.fillRect(x0 + 12, y, largura - 24, WF_ITEM_A, TEMA_SUPERFICIE);
  const bool uso = wf_em_uso(v.ssid);
  const int ex = x0 + 12 + 20;   // o texto, recuado 20 px dentro do cartao
  if (i > 0) { d.drawFastHLine(ex, y, largura - 24 - 40, TEMA_LINHA); }
  // Sinal em 4 barras, a esquerda.
  const int nb = v.rssi > -55 ? 4 : v.rssi > -65 ? 3 : v.rssi > -75 ? 2 : 1;
  for (int b = 0; b < 4; ++b) {
    const int h = 8 + b * 8;
    d.fillRect(ex + b * 10, y + 56 - h, 7, h, b < nb ? (uso ? TEMA_SUCESSO : TEMA_TEXTO) : TEMA_TEXTO_3);
  }
  const int tx = ex + 56;
  tab5_escrever(d, v.ssid, tx, y + 12, 30, true, uso ? TEMA_SUCESSO : TEMA_TEXTO, TEMA_SUPERFICIE);
  char linha[80], dist[12];
  tab5_sinal_distancia_txt(v.rssi, TAB5_SINAL_P1M_WIFI, dist, sizeof(dist));
  snprintf(linha, sizeof(linha), tr("%s%s%d dBm %s  ·  canal %u  ·  %s"), uso ? tr("conectada  ·  ") : "",
           (!uso && v.conhecida) ? tr("conhecida  ·  ") : "", (int)v.rssi, dist, (unsigned)v.canal,
           v.aberta ? tr("aberta") : tr("com senha"));
  tab5_escrever(d, linha, tx, y + 52, 22, false, cor_sub(d), TEMA_SUPERFICIE);
}

static void wf_recarregar(void)
{
  const int n = tab5_wifi_n_vistas();
  int k = 0;
  for (int i = 0; i < n && k < TAB5_WIFI_MAX_VISTAS; ++i) { if (tab5_wifi_vista(i, &s_wf[k])) { ++k; } }
  s_wf_n = k;
  lista_itens_mudaram(&s_l_wifi, s_wf_n);
  if (deitado(sistema_area())) { sistema_pedir_redesenho_completo(); }   // a pagina mudou de altura
}

void pag_wifi(lgfx::LovyanGFX& d, const area_t& a, bool tudo)
{
  char sub[48], assin[160];
  est_wifi(sub, sizeof(sub));
  const bool con = tab5_wifi_estado() == TAB5_WIFI_CONECTADO;
  const uint32_t ver = tab5_wifi_redes_versao();
  if (ver != s_wf_ver) { s_wf_ver = ver; wf_recarregar(); }
  char det[48];
  const int r = tab5_wifi_rssi();
  if (con && r != TAB5_WIFI_RSSI_DESCONHECIDO) { snprintf(det, sizeof(det), tr("%s  ·  %d dBm"), tab5_wifi_ip(), r); }
  else if (con)                                { snprintf(det, sizeof(det), "%s", tab5_wifi_ip()); }
  else                                         { snprintf(det, sizeof(det), tr("%d rede(s) conhecida(s)"), tab5_wifi_n_conhecidas()); }
  // O texto digitado NAO entra na assinatura: cada letra repintava a pagina
  // inteira e o teclado junto. Agora a letra repinta so o campo.
  snprintf(assin, sizeof(assin), "%s|%s|%d|%d|%d|%s|%d|%d", sub, det, (int)ajustes_wifi(), (int)tab5_wifi_procurando(),
           s_wf_n, s_aviso, (int)s_wf_senha, (int)ajustes_wifi_cochilo() | ((int)ajustes_capa_internet() << 1));
  const bool mudou = pintura_mudou_s(&s_cfg_p, s_assin, sizeof(s_assin), assin) || tudo;
  if (s_wf_senha) {
    const int y_campo = CONTEUDO_Y + 36;
    tecvirt_posicionar(&s_cfg_kb, a);
    if (mudou) {
      lista_esconder(&s_l_wifi);
      conteudo_limpo(d, a);
      char rot[64];
      snprintf(rot, sizeof(rot), tr("Senha de \"%s\""), s_wf_alvo);
      tab5_escrever(d, rot, a.x + MARGEM, a.y + CONTEUDO_Y, 24, false, cor_sub(d), TEMA_FUNDO);
      kit_paragrafo(d, a.x + MARGEM, a.y + y_campo + 92, a.largura - 2 * MARGEM,
                tr("Toque ENVIAR para guardar e conectar. A senha fica cifrada no cartão. X cancela."));
    }
    char campo[70];
    snprintf(campo, sizeof(campo), "%s_", s_wf_txt);
    if (pintura_mudou_s(&s_cfg_p, s_wf_campo, sizeof(s_wf_campo), campo) || mudou) {
      d.fillRoundRect(a.x + MARGEM, a.y + y_campo, a.largura - 2 * MARGEM, 72, 12, TEMA_SUPERFICIE_ALTA);
      d.setFont(tab5_fonte_suave(false, 34));
      d.setTextSize(1);
      d.setTextDatum(middle_left);
      d.setTextColor(TEMA_TEXTO, TEMA_SUPERFICIE_ALTA);
      d.drawString(campo, a.x + MARGEM + 16, a.y + y_campo + 36);
      d.setTextDatum(top_left);
      tab5_fonte_corpo(d);
    }
    tecvirt_pintar(&s_cfg_kb, d, mudou);
    return;
  }
  if (mudou) {
    conteudo_limpo(d, a);
    int y = kit_grupo(d, a, CONTEUDO_Y, tr("ESTADO"));
    kit_cartao_abrir(y);
    y = kit_info(d, a, y, tr("Estado"), sub, con ? TEMA_SUCESSO : TEMA_TEXTO);
    y = kit_info(d, a, y, tr("Detalhes"), det, TEMA_TEXTO_2);
    y = kit_cartao_fechar(d, a, y);

    y = kit_grupo(d, a, y, tr("CONEXÃO"));
    kit_cartao_abrir(y);
    y = kit_chave(d, a, y, tr("Wi-Fi"), "", ajustes_wifi(), WF_LIGAR);
    y = kit_acao(d, a, y, tab5_wifi_procurando() ? tr("Procurando...") : tr("Procurar redes"),
                 tab5_wifi_procurando() ? TEMA_TEXTO_3 : TEMA_DESTAQUE, tab5_wifi_procurando() ? -1 : WF_PROCURAR);
    y = kit_cartao_fechar(d, a, y);

    y = kit_grupo(d, a, y, tr("OPÇÕES"));
    kit_cartao_abrir(y);
    // Economia em repouso (services/tab5_wifi_cochilo): tela apagada, o Wi-Fi
    // desce e volta ao acender ou 1 min a cada 15.
    y = kit_chave(d, a, y, tr("Economia máxima em repouso"),
                  ajustes_wifi_cochilo() ? tr("Tela apagada: o Wi-Fi desliga") : tr("Tela apagada: segue conectado, econômico"),
                  ajustes_wifi_cochilo(), WF_COCHILO);
    // O que vai a internet sem a pessoa pedir: a capa da musica (services/tab5_musica).
    y = kit_chave(d, a, y, tr("Capas de música pela internet"),
                  ajustes_capa_internet() ? tr("Busca na internet") : tr("Só do cartão"),
                  ajustes_capa_internet(), WF_CAPA);
    y = kit_cartao_fechar(d, a, y);
    y = kit_nota(d, a, y, s_aviso[0] ? s_aviso : (s_wf_n ? tr("Toque numa rede para conectar") : tr("Toque em Procurar redes")));
    y = kit_grupo(d, a, y, tr("REDES POR PERTO"));
    s_wf_y_lista = y;
  }
  lista_desenhar(&s_l_wifi, d, janela_da_lista(a, s_wf_y_lista, s_wf_n, WF_ITEM_A), TEMA_FUNDO, mudou);
}

// Gravar no cartao e conectar: no worker (o cartao demora), com a senha
// numa copia propria que o trabalho apaga ao terminar.
// ESCOLHER UMA REDE E SAIR DO CANAL FIXO. Com o ESP-NOW em canal fixo o
// Wi-Fi fica solto do roteador; quem toca numa rede quer o roteador de volta.
// Sem soltar o canal fixo aqui, o Wi-Fi conectava mas o ESP-NOW seguia achando
// que o canal era o fixo - e o ajuste salvo soltava o roteador no proximo boot.
static void conectar_rede(const char* ssid)
{
  if (tab5_espnow_canal_fixo()) { tab5_espnow_definir_canal(0); }
  tab5_wifi_conectar(ssid);
}

typedef struct { char ssid[33]; char senha[65]; bool esquecer; } wf_pedido_t;

static void wf_trabalho(void* arg)
{
  wf_pedido_t* p = (wf_pedido_t*)arg;
  // A gravacao monta o cartao sozinha (e, com ele emprestado ao computador,
  // vai para o diario - a rede nova nao se perde).
  if (p->esquecer) { tab5_wifi_esquecer(p->ssid); }
  else             { tab5_wifi_gravar_credenciais(p->ssid, p->senha[0] ? p->senha : "-"); }
  if (!p->esquecer) { conectar_rede(p->ssid); }
  memset(p, 0, sizeof(*p));
  free(p);
}

static void wf_pedir(const char* ssid, const char* senha, bool esquecer)
{
  wf_pedido_t* p = (wf_pedido_t*)calloc(1, sizeof(wf_pedido_t));
  if (!p) { return; }
  snprintf(p->ssid, sizeof(p->ssid), "%s", ssid);
  snprintf(p->senha, sizeof(p->senha), "%s", senha ? senha : "");
  p->esquecer = esquecer;
  if (!sistema_trabalho_solto(wf_trabalho, p)) { memset(p, 0, sizeof(*p)); free(p); }
}

// Conectar exige o Wi-Fi ligado: liga (e grava a vontade) se estiver desligado.
static void wf_ligar_se_preciso(void)
{
  sistema_wifi(true);
}

static void wf_fechar_senha(void)
{
  s_wf_senha = false;
  memset(s_wf_txt, 0, sizeof(s_wf_txt));
  tecvirt_fechar(&s_cfg_kb);
  sistema_pedir_redesenho_completo();
}

static void wf_enviar_senha(void)
{
  if (!s_wf_txt[0]) { return; }
  wf_ligar_se_preciso();
  wf_pedir(s_wf_alvo, s_wf_txt, false);
  snprintf(s_aviso, sizeof(s_aviso), tr("conectando a %s..."), s_wf_alvo);
  wf_fechar_senha();
}

void wf_tecla(int ac)
{
  if (ac == TECVIRT_ENVIAR) { wf_enviar_senha(); return; }
  if (ac == TECVIRT_FECHAR) { wf_fechar_senha(); return; }
  // Senha e ASCII (como no teclado fisico): o acento da pagina de simbolos nao entra.
  tecvirt_editar(s_wf_txt, sizeof(s_wf_txt), ac);
  sistema_pedir_redesenho();
}

void toque_wifi(int tx, int ty)
{
  const area_t a = area_pagina();
  if (s_wf_senha) {
    if (tecvirt_contem(&s_cfg_kb, a.x + tx, a.y + ty)) {
      const int ac = tecvirt_clique(&s_cfg_kb, a.x + tx, a.y + ty);
      if (ac) { wf_tecla(ac); }
    }
    return;
  }
  switch (kit_tocado(tx, ty, nullptr)) {
    case WF_LIGAR:
      sistema_wifi(!ajustes_wifi());
      s_aviso[0] = 0;
      sistema_pedir_redesenho();
      return;
    case WF_PROCURAR:
      if (!tab5_wifi_procurando()) { tab5_wifi_procurar(); }
      s_aviso[0] = 0;
      sistema_pedir_redesenho();
      return;
    case WF_COCHILO:
      ajustes_definir_wifi_cochilo(!ajustes_wifi_cochilo());
      snprintf(s_aviso, sizeof(s_aviso), ajustes_wifi_cochilo()
               ? tr("Tela apagada: Wi-Fi desliga; volta ao acender (sem Mesh pela internet)")
               : tr("Tela apagada: segue conectado, em modo econômico"));
      sistema_pedir_redesenho();
      return;
    case WF_CAPA:
      ajustes_definir_capa_internet(!ajustes_capa_internet());
      snprintf(s_aviso, sizeof(s_aviso), ajustes_capa_internet()
               ? tr("Sem capa no cartão: título e artista vão à busca do iTunes")
               : tr("Capas só do arquivo e da pasta: nada sai do aparelho"));
      sistema_pedir_redesenho();
      return;
    default: break;
  }
  // Nenhum controle: pode ser uma rede da lista.
  int dy = 0;
  const int i = lista_item_tocado(&s_l_wifi, tx + s_dx_pag, ty + s_dy_pag - s_rol_pag.atual, &dy);
  if (i < 0 || i >= s_wf_n) { return; }
  const tab5_wifi_visto_t& v = s_wf[i];
  const uint32_t agora = tab5_agora_ms();
  if (wf_em_uso(v.ssid)) {
    // Em uso: o primeiro toque avisa, o segundo (em 4 s) esquece a rede.
    if (strcmp(s_wf_esquecer, v.ssid) == 0 && agora - s_wf_esquecer_ms < 4000) {
      wf_pedir(v.ssid, nullptr, true);
      snprintf(s_aviso, sizeof(s_aviso), tr("%s esquecida"), v.ssid);
      s_wf_esquecer[0] = 0;
    } else {
      snprintf(s_wf_esquecer, sizeof(s_wf_esquecer), "%s", v.ssid);
      s_wf_esquecer_ms = agora;
      snprintf(s_aviso, sizeof(s_aviso), tr("Conectada. Toque de novo para esquecer"));
    }
  } else if (v.conhecida || v.aberta) {
    wf_ligar_se_preciso();
    if (v.conhecida) { conectar_rede(v.ssid); }
    else             { wf_pedir(v.ssid, nullptr, false); }   // aberta: guarda sem senha e conecta
    snprintf(s_aviso, sizeof(s_aviso), tr("conectando a %s..."), v.ssid);
  } else {
    snprintf(s_wf_alvo, sizeof(s_wf_alvo), "%s", v.ssid);
    memset(s_wf_txt, 0, sizeof(s_wf_txt));
    s_wf_senha = true;
    tecvirt_abrir(&s_cfg_kb, TECVIRT_SENHA);
    sistema_pedir_redesenho_completo();
    return;
  }
  sistema_pedir_redesenho();
}

void teclar_wifi(const char* txt, uint8_t codigo)
{
  if (!s_wf_senha) { return; }
  if (codigo == TAB5_TECLA_ENTER)  { wf_enviar_senha(); return; }
  if (codigo == TAB5_TECLA_APAGAR) { wf_tecla(TECVIRT_APAGAR); return; }
  if (codigo == TAB5_TECLA_ESC)    { wf_fechar_senha(); return; }
  // Senha e ASCII: a letra que a tecla morta compos volta a ser as duas teclas.
  char cru[8];
  tab5_teclado_ascii(txt, cru, sizeof(cru));
  for (const char* c = cru; *c; ++c) { if ((unsigned char)*c >= 0x20) { wf_tecla((unsigned char)*c); } }
}

// ---- Bluetooth -------------------------------------------------------------
static const int BT_ITEM_A = 92;
// Os alvos de toque da pagina (kit_tocado devolve um destes).
enum { BT_LIGAR, BT_PROCURAR };
// Onde a pagina desenhou a lista de aparelhos (o toque e o desenho da lista usam o mesmo y).
static int s_bt_y_lista = CONTEUDO_Y;

int bt_item_altura(int, void*) { return BT_ITEM_A; }
void bt_item_desenhar(lgfx::LovyanGFX& d, int i, int x0, int y, int largura, void*)
{
  if (i < 0 || i >= s_bt_n) { return; }
  const tab5_ble_visto_t& v = s_bt[i];
  // Uma linha de cartao: fundo recuado 12 px de cada lado e a divisoria em cima.
  d.fillRect(x0 + 12, y, largura - 24, BT_ITEM_A, TEMA_SUPERFICIE);
  const int ex = x0 + 12 + 20;   // o texto, recuado 20 px dentro do cartao
  if (i > 0) { d.drawFastHLine(ex, y, largura - 24 - 40, TEMA_LINHA); }
  char end[18], linha[80], dist[12];
  tab5_ble_endereco_txt(v.addr, end);
  // Rastreador em laranja: e o que se procura quando se quer saber "tem uma
  // etiqueta perto de mim?".
  const uint16_t cor = v.meshtastic ? TEMA_SUCESSO
                     : v.classe == TAB5_BLE_RASTREADOR ? TEMA_ALERTA : TEMA_TEXTO;
  char titulo[48];
  if (v.nome[0])       { snprintf(titulo, sizeof(titulo), "%s", v.nome); }
  else if (v.marca[0]) { snprintf(titulo, sizeof(titulo), "%s %s", v.classe == TAB5_BLE_RASTREADOR ? tr("Rastreador") : tr("Beacon"), v.marca); }
  else                 { snprintf(titulo, sizeof(titulo), tr("(sem nome)")); }
  tab5_escrever(d, titulo, ex, y + 12, 30, true, cor, TEMA_SUPERFICIE);
  tab5_sinal_distancia_txt(v.rssi, v.p1m ? v.p1m : TAB5_SINAL_P1M_BLE, dist, sizeof(dist));
  const char* tipo = v.meshtastic ? "  ·  Meshtastic" : "";
  char marca[24] = "";
  if (!v.meshtastic && v.marca[0] && v.nome[0]) { snprintf(marca, sizeof(marca), "  ·  %s", v.marca); }
  snprintf(linha, sizeof(linha), "%s  ·  %d dBm %s%s%s", end, (int)v.rssi, dist, tipo, marca);
  tab5_escrever(d, linha, ex, y + 52, 22, false, cor_sub(d), TEMA_SUPERFICIE);
}

static void bt_recarregar(void)
{
  // Meshtastic primeiro, depois por sinal: o que interessa fica no alto.
  const int n = tab5_ble_n_vistos();
  int k = 0;
  for (int i = 0; i < n && k < TAB5_BLE_VISTOS; ++i) { if (tab5_ble_visto(i, &s_bt[k])) { ++k; } }
  for (int i = 1; i < k; ++i) {
    tab5_ble_visto_t t = s_bt[i];
    int j = i - 1;
    // Meshtastic, depois rastreadores, depois o resto - cada grupo por sinal.
    auto grupo = [](const tab5_ble_visto_t& x) {
      return x.meshtastic ? 0 : x.classe == TAB5_BLE_RASTREADOR ? 1 : 2;
    };
    auto antes = [grupo](const tab5_ble_visto_t& x, const tab5_ble_visto_t& y) {
      if (grupo(x) != grupo(y)) { return grupo(x) < grupo(y); }
      return x.rssi > y.rssi;
    };
    while (j >= 0 && antes(t, s_bt[j])) { s_bt[j + 1] = s_bt[j]; --j; }
    s_bt[j + 1] = t;
  }
  s_bt_n = k;
  lista_itens_mudaram(&s_l_bt, s_bt_n);
  if (deitado(sistema_area())) { sistema_pedir_redesenho_completo(); }
}

void pag_bt(lgfx::LovyanGFX& d, const area_t& a, bool tudo)
{
  char sub[48], assin[160];
  est_bt(sub, sizeof(sub));
  const bool pronto = tab5_ble_pronto();
  const bool varrendo = tab5_ble_varrendo();
  const uint32_t ver = tab5_ble_versao();
  if (ver != s_bt_ver) { s_bt_ver = ver; bt_recarregar(); }
  snprintf(assin, sizeof(assin), "%s|%d|%d|%d|%s", sub, (int)ajustes_bluetooth(), (int)varrendo, s_bt_n, s_aviso);
  const bool mudou = pintura_mudou_s(&s_cfg_p, s_assin, sizeof(s_assin), assin) || tudo;
  if (mudou) {
    conteudo_limpo(d, a);
    int y = kit_grupo(d, a, CONTEUDO_Y, tr("ESTADO"));
    kit_cartao_abrir(y);
    y = kit_info(d, a, y, tr("Estado"), sub, pronto ? TEMA_SUCESSO : TEMA_TEXTO);
    y = kit_cartao_fechar(d, a, y);

    const bool ligado = tab5_ble_estado() != TAB5_BLE_DESLIGADO;
    const bool descendo = tab5_ble_estado() == TAB5_BLE_DESLIGANDO;
    y = kit_grupo(d, a, y, tr("CONEXÃO"));
    kit_cartao_abrir(y);
    y = kit_chave(d, a, y, tr("Bluetooth"), descendo ? tr("Desligando...") : "", ligado && !descendo, BT_LIGAR);
    y = kit_acao(d, a, y, varrendo ? tr("Procurando...") : tr("Procurar aparelhos"),
                 pronto && !varrendo ? TEMA_DESTAQUE : TEMA_TEXTO_3, pronto && !varrendo ? BT_PROCURAR : -1);
    y = kit_cartao_fechar(d, a, y);
    y = kit_nota(d, a, y, s_aviso[0] ? s_aviso : (s_bt_n ? tr("Para usar um nó Meshtastic (verde), escolha em Mesh > Configurar > Via") : tr("Nenhum aparelho visto ainda")));
    y = kit_grupo(d, a, y, tr("APARELHOS"));
    s_bt_y_lista = y;
  }
  lista_desenhar(&s_l_bt, d, janela_da_lista(a, s_bt_y_lista, s_bt_n, BT_ITEM_A), TEMA_FUNDO, mudou);
}

void toque_bt(int tx, int ty)
{
  switch (kit_tocado(tx, ty, nullptr)) {
    case BT_LIGAR:
      // Descendo: a chave espera a pilha terminar (o toque repetido de quem
      // achou que nao pegou nao empilha pedidos).
      if (tab5_ble_estado() == TAB5_BLE_DESLIGANDO) { return; }
      sistema_bluetooth(tab5_ble_estado() == TAB5_BLE_DESLIGADO);
      s_aviso[0] = 0;
      sistema_pedir_redesenho();
      return;
    case BT_PROCURAR:
      if (tab5_ble_varrer(6000)) { s_aviso[0] = 0; }
      sistema_pedir_redesenho();
      return;
    default: break;
  }
  // Nenhum controle: pode ser um aparelho da lista.
  int dy = 0;
  const int i = lista_item_tocado(&s_l_bt, tx + s_dx_pag, ty + s_dy_pag - s_rol_pag.atual, &dy);
  if (i < 0 || i >= s_bt_n) { return; }
  char end[18], dist[12];
  tab5_ble_endereco_txt(s_bt[i].addr, end);
  const char* nome = s_bt[i].nome[0] ? s_bt[i].nome : end;
  tab5_sinal_distancia_txt(s_bt[i].rssi, s_bt[i].p1m ? s_bt[i].p1m : TAB5_SINAL_P1M_BLE, dist, sizeof(dist));
  // Todo toque responde: um aparelho que o sistema nao sabe usar diz isso, em
  // vez de o toque parecer perdido. O no Meshtastic e escolhido no app Mesh.
  if (s_bt[i].meshtastic) {
    snprintf(s_aviso, sizeof(s_aviso), tr("%s a %s: nó Meshtastic - escolha em Mesh > Configurar > Via"), nome, dist);
  } else if (s_bt[i].marca[0]) {
    snprintf(s_aviso, sizeof(s_aviso), tr("%s (%s) a %s - só leitura"), nome, s_bt[i].marca, dist);
  } else {
    snprintf(s_aviso, sizeof(s_aviso), tr("%s a %s: sem uso ainda (só nós Meshtastic)"), nome, dist);
  }
  ESP_LOGI("ajustes", "bluetooth: %s (%s) - so leitura", nome, end);
  sistema_pedir_redesenho();
}

// ---- ESP-NOW ---------------------------------------------------------------
// Os alvos de toque da pagina (kit_tocado devolve um destes).
enum { EN_ROTEADOR, EN_CANAL };

void pag_espnow(lgfx::LovyanGFX& d, const area_t& a, bool tudo)
{
  char sub[48], assin[160], val[24];
  est_espnow(sub, sizeof(sub));
  const uint8_t f = tab5_espnow_canal_fixo();
  snprintf(assin, sizeof(assin), "%s|%u|%u", sub, (unsigned)f, (unsigned)tab5_espnow_canal());
  if (!pintura_mudou_s(&s_cfg_p, s_assin, sizeof(s_assin), assin) && !tudo) { return; }
  conteudo_limpo(d, a);
  int y = kit_grupo(d, a, CONTEUDO_Y, tr("ESTADO"));
  kit_cartao_abrir(y);
  y = kit_info(d, a, y, tr("Canal agora"), sub);
  y = kit_cartao_fechar(d, a, y);

  y = kit_grupo(d, a, y, tr("CANAL"));
  kit_cartao_abrir(y);
  y = kit_acao(d, a, y, tr("Usar o canal do roteador"), f ? TEMA_DESTAQUE : TEMA_TEXTO_3, f ? EN_ROTEADOR : -1);
  if (f) { snprintf(val, sizeof(val), "%u", (unsigned)f); } else { snprintf(val, sizeof(val), "-"); }
  y = kit_passo(d, a, y, tr("Canal fixo"), "", val, EN_CANAL);
  y = kit_cartao_fechar(d, a, y);
  kit_nota(d, a, y, tr("O rádio fica em um canal por vez. No canal do roteador o Wi-Fi e o ESP-NOW "
                       "funcionam juntos, mas os outros aparelhos precisam estar nesse canal. "
                       "Canal fixo solta o roteador. A escolha fica salva."));
}
void toque_espnow(int tx, int ty)
{
  int s = 0;
  switch (kit_tocado(tx, ty, &s)) {
    case EN_ROTEADOR:
      tab5_espnow_definir_canal(0);
      sistema_pedir_redesenho();
      break;
    case EN_CANAL:
      if (s) {
        int c = tab5_espnow_canal_fixo();
        c = (c == 0) ? (s > 0 ? 1 : 13) : c + s;
        if (c < 1) { c = 13; } if (c > 13) { c = 1; }
        tab5_espnow_definir_canal((uint8_t)c);
        sistema_pedir_redesenho();
      }
      break;
    default: break;
  }
}
