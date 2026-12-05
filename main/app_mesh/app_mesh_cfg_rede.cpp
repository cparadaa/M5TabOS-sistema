// APP Mesh - pagina "Configurar": o Wi-Fi do NO (secao "Rede").
//
// Liga/desliga o Wi-Fi do no e escolhe a rede entre as ja usadas (guardadas no
// cartao pelo servico: services/tab5_mesh_wifi_no); tocar escolhe, e ha as
// acoes Nova rede, Trazer as redes do Tab5 e Esquecer. Mudar o interruptor ou
// escolher rede e PENDENTE: "Gravar no no" (a barra de app_mesh_cfg.cpp) manda e
// o no reinicia, como qualquer outra mudanca. A senha do no nunca e lida de volta:
// a rede nova leva nome E senha.

#include "idioma.h"
#include "tab5_hash.hpp"
#include "tab5_mesh_wifi_no.hpp"
#include "tab5_ui.hpp"
#include <stdio.h>
#include <string.h>
#include "app_mesh_cfg.hpp"

// Os alvos de toque da pagina: a chave, as acoes e, a partir de WF_REDE_0, uma
// escolha por rede guardada e, a partir de WF_ESQUECER_0, um "esquecer" por rede.
enum { WF_LIGA = 0, WF_NOVA, WF_TRAZER, WF_REDE_0 = 10, WF_ESQUECER_0 = 30 };

static bool wf_liga_visivel(void) { return s_mud.wifi_muda ? s_mud.wifi_liga : s_cfg.wifi_ligado; }
// A lista so existe com o Wi-Fi do no LIGADO de fato (depois do reinicio).
static bool wf_lista_visivel(void) { return s_cfg.wifi_conhecido && s_cfg.wifi_ligado && wf_liga_visivel(); }
// O interruptor foi mexido e difere do que o no tem.
static bool wf_liga_pendente(void) { return s_mud.wifi_muda && s_mud.wifi_liga != s_cfg.wifi_ligado; }

void cfg_rede_resumo(int, char* out, size_t tam, bool* pend)
{
  *pend = false;
  if (s_mud.wifi_ssid[0])        { *pend = true; snprintf(out, tam, tr("ligar em %s"), s_mud.wifi_ssid); }
  else if (s_mud.wifi_muda)      { *pend = true; snprintf(out, tam, "%s", s_mud.wifi_liga ? tr("ligar") : tr("desligar")); }
  else if (!s_cfg.wifi_conhecido) { snprintf(out, tam, "-"); }
  else if (!s_cfg.wifi_ligado)   { snprintf(out, tam, tr("desligado")); }
  else { snprintf(out, tam, tr("ligado%s%s"), s_cfg.wifi_ssid[0] ? "  ·  " : "", s_cfg.wifi_ssid); }
}

uint32_t cfg_rede_assinatura(int)
{
  return mesh_wifi_no_versao() * 31u + tab5_fnv1a_txt(s_cfg.wifi_ssid) + tab5_fnv1a_txt(s_mud.wifi_ssid) * 7u
       + (uint32_t)s_cfg.estado * 131u + (s_cfg.wifi_conhecido ? 421u : 0) + (s_cfg.wifi_ligado ? 977u : 0)
       + (s_mud.wifi_muda ? 1999u : 0) + (s_mud.wifi_liga ? 4001u : 0);
}

void cfg_rede_desenhar(int, lgfx::LovyanGFX& d, const area_t& pa)
{
  int y = TEMA_ESPACO_3;

  // A chave do Wi-Fi do no e o que ele diz embaixo.
  char sub[96];
  if (!s_cfg.wifi_conhecido) { snprintf(sub, sizeof(sub), tr("o nó ainda não enviou a configuração de rede")); }
  else if (wf_liga_pendente()) { snprintf(sub, sizeof(sub), tr("vai %s ao gravar - o nó reinicia"), s_mud.wifi_liga ? tr("ligar") : tr("desligar")); }
  else if (s_cfg.wifi_ligado) { snprintf(sub, sizeof(sub), tr("ligado%s%s"), s_cfg.wifi_ssid[0] ? tr(" em ") : "", s_cfg.wifi_ssid); }
  else                        { snprintf(sub, sizeof(sub), tr("desligado")); }
  kit_cartao_abrir(y);
  const int fim_chave = kit_chave(d, pa, y, tr("Wi-Fi do nó"), sub, wf_liga_visivel(), WF_LIGA);
  if (wf_liga_pendente()) { cfg_ponto_pendente(d, pa, y, fim_chave); }
  y = kit_cartao_fechar(d, pa, fim_chave);

  if (!wf_lista_visivel()) {
    if (s_cfg.wifi_conhecido && !s_cfg.wifi_ligado) {
      kit_nota(d, pa, y, tr("Ligue o Wi-Fi e grave: depois de reiniciar, as redes aparecem aqui."));
    }
    return;
  }

  // As redes ja usadas: tocar escolhe (fica pendente).
  const int n = mesh_wifi_no_n();
  y = kit_grupo(d, pa, y, tr("REDES GUARDADAS (toque para escolher)"));
  if (n == 0) {
    y = kit_nota(d, pa, y, tr("Nenhuma rede guardada: use Nova rede ou Trazer as redes do Tab5."));
  } else {
    kit_cartao_abrir(y);
    for (int i = 0; i < n && i < MESH_WIFI_REDES_MAX; ++i) {
      mesh_wifi_rede_t r;
      if (!mesh_wifi_no_rede(i, &r)) { continue; }
      const bool no_no = s_cfg.wifi_ssid[0] && strcmp(r.ssid, s_cfg.wifi_ssid) == 0;
      const bool escolhida = s_mud.wifi_ssid[0] && strcmp(r.ssid, s_mud.wifi_ssid) == 0;
      const char* estado = escolhida ? tr("escolhida: grave para aplicar") : no_no ? tr("no nó agora")
                         : r.aberta ? tr("aberta") : tr("com senha");
      const int yi = y;
      y = kit_escolha(d, pa, y, r.ssid, estado, escolhida || (no_no && !s_mud.wifi_ssid[0]), WF_REDE_0 + i);
      if (escolhida) { cfg_ponto_pendente(d, pa, yi, y); }
      memset(&r, 0, sizeof(r));
    }
    y = kit_cartao_fechar(d, pa, y);
  }

  y = kit_grupo(d, pa, y, tr("AÇÕES"));
  kit_cartao_abrir(y);
  y = kit_acao(d, pa, y, tr("Nova rede"), TEMA_DESTAQUE, WF_NOVA);
  y = kit_acao(d, pa, y, tr("Trazer as redes do Tab5"), TEMA_DESTAQUE, WF_TRAZER);
  y = kit_cartao_fechar(d, pa, y);

  if (n > 0) {
    y = kit_grupo(d, pa, y, tr("ESQUECER UMA REDE"));
    kit_cartao_abrir(y);
    for (int i = 0; i < n && i < MESH_WIFI_REDES_MAX; ++i) {
      mesh_wifi_rede_t r;
      if (!mesh_wifi_no_rede(i, &r)) { continue; }
      char t[64];
      snprintf(t, sizeof(t), tr("Esquecer \"%s\""), r.ssid);
      y = kit_acao(d, pa, y, t, TEMA_PERIGO, WF_ESQUECER_0 + i);
      memset(&r, 0, sizeof(r));
    }
    kit_cartao_fechar(d, pa, y);
  }
}

void cfg_rede_tocar(int, int tx, int ty)
{
  const int id = kit_tocado(tx, ty, nullptr);
  if (id == WF_LIGA) {                                       // o interruptor
    if (s_cfg.estado != MESH_CFG_PRONTO || !s_cfg.wifi_conhecido) { return; }
    const bool novo = !wf_liga_visivel();
    s_mud.wifi_liga = novo;
    s_mud.wifi_muda = (novo != s_cfg.wifi_ligado);
    if (!novo || !s_mud.wifi_muda) {   // desistiu da rede escolhida
      memset(s_mud.wifi_ssid, 0, sizeof(s_mud.wifi_ssid));
      memset(s_mud.wifi_psk, 0, sizeof(s_mud.wifi_psk));
      s_mud.wifi_aberta = false;
    }
    cfg_aviso("");
    return;
  }
  if (id == WF_NOVA) {                                       // digitar uma rede: nome, depois a senha
    memset(s_mud.wifi_psk, 0, sizeof(s_mud.wifi_psk));
    s_mud.wifi_aberta = false;
    cfg_editar(ED_WIFI_SSID, tr("rede Wi-Fi do nó (até 32 letras)"), "", 33, TECVIRT_ASCII);
    return;
  }
  if (id == WF_TRAZER) {
    const int n = mesh_wifi_no_trazer_do_tab5();
    char m[72];
    if (n < 0)       { snprintf(m, sizeof(m), tr("o Tab5 não tem redes carregadas (ligue o Wi-Fi do Tab5 uma vez)")); }
    else if (n == 0) { snprintf(m, sizeof(m), tr("nada novo: todas as redes do Tab5 já estão aqui")); }
    else             { snprintf(m, sizeof(m), tr("%d rede(s) trazida(s) do Tab5"), n); }
    cfg_aviso(m);
    return;
  }
  mesh_wifi_rede_t r;
  if (id >= WF_ESQUECER_0 && mesh_wifi_no_rede(id - WF_ESQUECER_0, &r)) {
    char m[72];
    snprintf(m, sizeof(m), tr("\"%s\" esquecida"), r.ssid);
    mesh_wifi_no_esquecer(id - WF_ESQUECER_0);
    cfg_aviso(m);
  } else if (id >= WF_REDE_0 && id < WF_ESQUECER_0 && s_cfg.estado == MESH_CFG_PRONTO
          && mesh_wifi_no_rede(id - WF_REDE_0, &r)) {      // escolher: fica pendente
    snprintf(s_mud.wifi_ssid, sizeof(s_mud.wifi_ssid), "%s", r.ssid);
    snprintf(s_mud.wifi_psk, sizeof(s_mud.wifi_psk), "%s", r.senha);
    s_mud.wifi_aberta = r.aberta;
    s_mud.wifi_muda = true;
    s_mud.wifi_liga = true;
    char m[72];
    snprintf(m, sizeof(m), tr("\"%s\" escolhida - toque em Gravar no nó (o nó reinicia)"), r.ssid);
    cfg_aviso(m);
  }
  memset(&r, 0, sizeof(r));
}

// O nome da rede ou a senha digitados vao para o pendente. Nome sem senha: a
// senha e pedida em seguida, sem fechar o teclado.
bool cfg_rede_edicao_fim(int modo, bool confirmar, const char* texto)
{
  if (confirmar && modo == ED_WIFI_SENHA && strlen(texto) < 8) {
    cfg_aviso(tr("a senha do Wi-Fi precisa de 8 letras ou mais"));   // o firmware recusaria
    confirmar = false;
  }
  if (confirmar && texto[0]) {
    if (modo == ED_WIFI_SSID) { snprintf(s_mud.wifi_ssid, sizeof(s_mud.wifi_ssid), "%s", texto); }
    else                      { snprintf(s_mud.wifi_psk, sizeof(s_mud.wifi_psk), "%s", texto); }
  }
  if (confirmar && modo == ED_WIFI_SENHA && texto[0]) {
    s_mud.wifi_aberta = false;
    s_mud.wifi_muda = true;
    s_mud.wifi_liga = true;   // rede nova digitada: pronta para gravar
    cfg_aviso(tr("rede nova pronta - toque em Gravar no nó (o nó reinicia)"));
  }
  if (confirmar && modo == ED_WIFI_SSID && texto[0] && !s_mud.wifi_psk[0]) {
    char titulo[96];
    snprintf(titulo, sizeof(titulo), tr("senha da rede \"%s\" (8 a 64 letras)"), s_mud.wifi_ssid);
    cfg_editar(ED_WIFI_SENHA, titulo, "", 65, TECVIRT_SENHA);
    return true;
  }
  return false;
}

// ---- antes e depois de GRAVAR NO NO (cfg_gravar, em app_mesh_cfg_radio.cpp) ---
// Confere o Wi-Fi pendente e devolve a rede nova (se ha) para guardar depois.
// false = faltou algo (ja avisou): nada vai ao no.
bool cfg_rede_preparar_gravacao(char* nova_rede, char* nova_senha)
{
  // Interruptor mexido sem rede nova: reenvia a rede atual COM a senha que
  // guardamos, para a senha do no nao se perder na regravacao da secao.
  if (s_mud.wifi_muda && !s_mud.wifi_ssid[0] && s_cfg.wifi_ssid[0]) {
    for (int k = 0; k < mesh_wifi_no_n(); ++k) {
      mesh_wifi_rede_t r;
      if (mesh_wifi_no_rede(k, &r) && strcmp(r.ssid, s_cfg.wifi_ssid) == 0) {
        snprintf(s_mud.wifi_ssid, sizeof(s_mud.wifi_ssid), "%s", r.ssid);
        snprintf(s_mud.wifi_psk, sizeof(s_mud.wifi_psk), "%s", r.senha);
        s_mud.wifi_aberta = r.aberta;
        memset(&r, 0, sizeof(r));
        break;
      }
      memset(&r, 0, sizeof(r));
    }
  }
  if ((s_mud.wifi_psk[0] && !s_mud.wifi_ssid[0]) || (s_mud.wifi_ssid[0] && !s_mud.wifi_psk[0] && !s_mud.wifi_aberta)) {
    cfg_aviso(tr("Wi-Fi: informe a rede E a senha"));
    return false;
  }
  snprintf(nova_rede, 33, "%s", s_mud.wifi_ssid);
  snprintf(nova_senha, 65, "%s", s_mud.wifi_psk);
  return true;
}

// A rede gravada fica guardada para escolher da proxima vez (cartao, senha cifrada).
void cfg_rede_guardar(const char* nova_rede, const char* nova_senha)
{
  if (nova_rede[0]) { mesh_wifi_no_salvar(nova_rede, nova_senha); }
}
