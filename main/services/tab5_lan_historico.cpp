// HISTORICO - compara a analise nova com a anterior do cartao e avisa de aparelho
// novo (ver docs/REDE_ANALISE.md, "Historico"). Contratos: lan_historico_comparar
// e lan_historico_avisar em tab5_lan_interno.hpp.
//
// A chave e o MAC. Do relatorio velho (formato v1 ou v2) so se le, em cada item de
// "aparelhos": mac, ip, nome, tipo e privado. O que nao estava la e NOVO; o que
// estava e nao veio agora e SUMIDO (so informa); o que veio com outro IP MUDOU_IP.
// O MAC privado (aleatorio) muda de tempos em tempos: um privado novo que tem o
// mesmo nome de um privado sumido e o mesmo aparelho, nao um novo.
#include "tab5_lan_interno.hpp"
#include "notificacao.h"
#include "idioma.h"

#include "cJSON.h"
#include "esp_heap_caps.h"
#include <cstdio>
#include <cstring>
#include <strings.h>

// Quanto tempo o aviso de aparelho novo fica na central de avisos (6 horas).
#define AVISO_PRAZO_MS  (6u * 60u * 60u * 1000u)

// "aa:bb:cc:dd:ee:ff"
static void mac_texto(const uint8_t m[6], char* out)
{
  snprintf(out, 18, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

// Le "aa:bb:cc:dd:ee:ff" em 6 bytes. false = nao e um MAC.
static bool mac_ler(const char* s, uint8_t out[6])
{
  unsigned v[6];
  char fim = 0;
  if (sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x%c", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &fim) != 6) { return false; }
  for (int i = 0; i < 6; ++i) { out[i] = (uint8_t)v[i]; }
  return true;
}

// O id do tipo ("celular") de volta para o enum; o que nao conhece vira desconhecido.
static tab5_lan_tipo_t tipo_de_id(const char* id)
{
  for (int t = 0; t < LAN_TIPO_N; ++t) {
    if (!strcmp(tab5_lan_tipo_id((tab5_lan_tipo_t)t), id)) { return (tab5_lan_tipo_t)t; }
  }
  return LAN_TIPO_DESCONHECIDO;
}

// Os campos de um item do relatorio velho (cada um com valor padrao se faltar).
static const char* texto_de(const cJSON* o, const char* chave)
{
  const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, chave);
  return cJSON_IsString(v) && v->valuestring ? v->valuestring : "";
}

static bool booleano_de(const cJSON* o, const char* chave)
{
  return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, chave));
}

// Um item do velho: o texto do MAC (para casar com o novo) e o que o resto precisa.
typedef struct {
  const cJSON* item;
  const char*  mac;
  bool         privado;
  bool         casou;     // ja foi par de um aparelho de agora (ou e o proprio Tab5)
} velho_t;

bool lan_historico_comparar(const char* json_velho, size_t n)
{
  if (!json_velho || n == 0) { return false; }
  cJSON* raiz = cJSON_ParseWithLength(json_velho, n);
  if (!raiz) { return false; }
  const cJSON* lista = cJSON_GetObjectItemCaseSensitive(raiz, "aparelhos");
  if (!cJSON_IsArray(lista)) { cJSON_Delete(raiz); return false; }

  // Uma tabela dos itens velhos com MAC valido (no maximo 254), na PSRAM.
  velho_t* velhos = (velho_t*)heap_caps_calloc(TAB5_LAN_APARELHOS_MAX, sizeof(velho_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!velhos) { cJSON_Delete(raiz); return false; }
  int n_velhos = 0;
  const cJSON* item = nullptr;
  cJSON_ArrayForEach(item, lista)
  {
    if (n_velhos >= TAB5_LAN_APARELHOS_MAX) { break; }
    uint8_t mac[6];
    const char* texto = texto_de(item, "mac");
    if (!cJSON_IsObject(item) || !mac_ler(texto, mac)) { continue; }
    velhos[n_velhos++] = { item, texto, booleano_de(item, "privado"), false };
  }

  Trava::Guarda g(g_lan_trava);
  int novos = 0, mudou = 0;

  // Passo 1: o MAC conhecido casa; o IP diferente marca MUDOU_IP. O Tab5 fica fora.
  // Quem nao casa so e dado como novo depois do passo 2 (o privado pode ser um velho).
  bool pendente[TAB5_LAN_APARELHOS_MAX] = { };
  for (int i = 0; i < g_lan.n_aparelhos; ++i) {
    tab5_lan_aparelho_t& a = g_lan.aparelhos[i];
    a.flags &= (uint8_t) ~(LAN_F_NOVO | LAN_F_MUDOU_IP);
    a.ip_antes[0] = '\0';
    if (a.flags & LAN_F_ESTE) { continue; }
    char mac[18];
    mac_texto(a.mac, mac);
    bool achou = false;
    for (int j = 0; j < n_velhos && !achou; ++j) {
      if (velhos[j].casou || strcasecmp(velhos[j].mac, mac) != 0) { continue; }
      achou = velhos[j].casou = true;
      const char* ip_velho = texto_de(velhos[j].item, "ip");
      if (ip_velho[0] && strcmp(ip_velho, a.ip) != 0) {
        a.flags |= LAN_F_MUDOU_IP;
        snprintf(a.ip_antes, sizeof(a.ip_antes), "%s", ip_velho);
        ++mudou;
      }
    }
    pendente[i] = !achou;
  }

  // Passo 2: MAC privado que nao casou procura um privado sumido de mesmo nome.
  // Sem par, e novo.
  for (int i = 0; i < g_lan.n_aparelhos; ++i) {
    if (!pendente[i]) { continue; }
    tab5_lan_aparelho_t& a = g_lan.aparelhos[i];
    bool mesmo = false;
    if ((a.flags & LAN_F_MAC_PRIVADO) && a.nome[0]) {
      for (int j = 0; j < n_velhos && !mesmo; ++j) {
        if (velhos[j].casou || !velhos[j].privado || strcmp(texto_de(velhos[j].item, "nome"), a.nome) != 0) { continue; }
        mesmo = velhos[j].casou = true;
      }
    }
    if (!mesmo) { a.flags |= LAN_F_NOVO; ++novos; }
  }

  // Passo 3: os velhos sem par sumiram (menos o Tab5 de antes). A lista guarda ate 32;
  // n_sumidos conta todos.
  g_lan.n_sumidos_lista = 0;
  int sumidos = 0;
  for (int j = 0; j < n_velhos; ++j) {
    if (velhos[j].casou) { continue; }
    uint8_t mac[6];
    mac_ler(velhos[j].mac, mac);   // ja foi conferido ao montar a tabela
    const char* tipo = texto_de(velhos[j].item, "tipo");
    if (booleano_de(velhos[j].item, "este") || !strcmp(tipo, "este") || memcmp(mac, g_lan.resumo.mac, 6) == 0) { continue; }
    ++sumidos;
    if (g_lan.n_sumidos_lista >= TAB5_LAN_SUMIDOS_MAX) { continue; }
    tab5_lan_sumido_t& m = g_lan.sumidos[g_lan.n_sumidos_lista++];
    m = { };
    snprintf(m.ip, sizeof(m.ip), "%s", texto_de(velhos[j].item, "ip"));
    memcpy(m.mac, mac, 6);
    snprintf(m.nome, sizeof(m.nome), "%s", texto_de(velhos[j].item, "nome"));
    m.tipo = tipo_de_id(tipo);
  }

  g_lan.est.tem_anterior = true;
  g_lan.est.n_novos = novos;
  g_lan.est.n_sumidos = sumidos;
  g_lan.est.n_mudou_ip = mudou;
  ++g_lan_versao;

  heap_caps_free(velhos);
  cJSON_Delete(raiz);
  return true;
}

// ---------------------------------------------------------------------------
// O AVISO
// ---------------------------------------------------------------------------
// A fonte propria: o nome "Rede" ja e o da pastilha da parte de fundo (fundo.cpp
// registra o nome dela), entao o aviso usa "Rede: novos" e abre o app "Rede".
static int s_notif = -1;

void lan_historico_avisar(void)
{
  int novos = 0;
  char ssid[sizeof(g_lan.resumo.ssid)];
  {
    Trava::Guarda g(g_lan_trava);
    if (!g_lan.est.tem_anterior) { return; }     // primeira analise desta rede: nada a comparar
    for (int i = 0; i < g_lan.n_aparelhos; ++i) {
      const tab5_lan_aparelho_t& a = g_lan.aparelhos[i];
      if (!(a.flags & LAN_F_NOVO)) { continue; }
      // Celular com MAC privado e sem nome pode ser o mesmo de sempre com outro MAC: nao conta.
      if ((a.flags & LAN_F_MAC_PRIVADO) && !a.nome[0]) { continue; }
      ++novos;
    }
    snprintf(ssid, sizeof(ssid), "%s", g_lan.resumo.ssid);
  }
  // Sem aparelho novo nesta analise: o aviso antigo sai (antes ficava ate o prazo de 6 h).
  if (novos == 0) { if (s_notif >= 0) { notif_limpar(s_notif); } return; }

  if (s_notif < 0) {
    s_notif = notif_registrar("Rede: novos");
    if (s_notif >= 0) { notif_associar_app(s_notif, "Rede"); }
  }
  if (s_notif < 0) { return; }
  char texto[NOTIF_RESUMO];
  if (novos == 1) { snprintf(texto, sizeof(texto), tr("1 aparelho novo na rede %s"), ssid); }
  else            { snprintf(texto, sizeof(texto), tr("%d aparelhos novos na rede %s"), novos, ssid); }
  notif_publicar_prazo(s_notif, novos, NOTIF_INFO, texto, AVISO_PRAZO_MS);
}
