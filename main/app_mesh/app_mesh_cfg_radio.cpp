// APP Mesh - pagina "Configurar": as secoes do RADIO e dos MODULOS, o que fica
// gravado no no (services/tab5_mesh_admin): usuario, canais, dispositivo,
// posicao, LoRa, Bluetooth do no, tela do no, MQTT do no e telemetria.
//
// Tocar NAO grava: muda o valor PENDENTE (amarelo, com um ponto). "Gravar no no"
// (a barra de app_mesh_cfg.cpp) manda tudo numa transacao so - o no grava e
// reinicia UMA vez, por mais opcoes que mudem. Gravar a cada toque reiniciaria o
// no a cada degrau de um ciclo (3, 4, 5...).
//
// Depois de gravar, a tela mostra o que o NO confirmou no dump seguinte, nunca o
// que pedimos: se ele recusar algo, o valor antigo continua aparecendo.
//
// s_cfg e o que o no confirmou (copia por passada) e s_mud o que esta pendente.
// Uma "linha" (RC_*) e um ajuste; cada secao junta as suas, no lugar em que o
// Meshtastic oficial as poe (config.device, config.position, config.lora...).
// A unica acao imediata daqui e o GPS do Tab5 para o no (e do Tab5, nao do no).

#include "idioma.h"
#include "tab5_hash.hpp"
#include "ajustes.h"
#include "tab5_gps.hpp"
#include "tab5_ui.hpp"
#include "tab5_hora.hpp"   // tab5_hora_fuso_s
#include <stdio.h>
#include <string.h>
#include "app_mesh_cfg.hpp"

enum {
  RC_LONGO = 0, RC_CURTO, RC_PAPEL, RC_SALTOS, RC_TX, RC_OK_MQTT,
  RC_LOC_PRECISAO, RC_LOC_TAB5, RC_POS_S, RC_POS_INTELIGENTE, RC_GPS_NO, RC_POS_FIXA,
  RC_NODEINFO_S, RC_TELE_S, RC_MQTT, RC_UPLINK, RC_PROXY, RC_BT, RC_TELA_S,
  RC_REBROADCAST, RC_FUSO, RC_LED, RC_BUZINA, RC_POS_DIST, RC_POS_INTERV,
  RC_GIRAR, RC_RELOGIO12, RC_UNIDADES, RC_IGNORA_MQTT, RC_VIZ, RC_VIZ_S, RC_VIZ_LORA,
  RC_I_REGIAO,          // so leitura
  RC_TOTAL
};
// Linha que e do TAB5, nao do no: muda na hora, com ou sem o no.
static bool rc_do_tab5(int i) { return i == RC_LOC_TAB5; }

mesh_cfg_t         s_cfg;   // o que o no confirmou
mesh_cfg_mudanca_t s_mud;   // o que esta pendente

// As linhas de cada secao, na ordem em que aparecem.
typedef struct { int8_t sec; int8_t n; int8_t rc[8]; } sec_linhas_t;
static const sec_linhas_t SEC_LINHAS[] = {
  { SEC_USUARIO,     3, { RC_LONGO, RC_CURTO, RC_PAPEL } },
  { SEC_DISPOSITIVO, 5, { RC_NODEINFO_S, RC_REBROADCAST, RC_BUZINA, RC_LED, RC_FUSO } },
  { SEC_POSICAO,     8, { RC_LOC_PRECISAO, RC_POS_S, RC_POS_INTELIGENTE, RC_POS_DIST, RC_POS_INTERV, RC_GPS_NO, RC_POS_FIXA, RC_LOC_TAB5 } },
  { SEC_LORA,        5, { RC_I_REGIAO, RC_SALTOS, RC_TX, RC_OK_MQTT, RC_IGNORA_MQTT } },
  { SEC_BLUETOOTH,   1, { RC_BT } },
  { SEC_TELA,        4, { RC_TELA_S, RC_GIRAR, RC_RELOGIO12, RC_UNIDADES } },
  { SEC_MQTT_NO,     3, { RC_MQTT, RC_UPLINK, RC_PROXY } },
  { SEC_TELEMETRIA,  1, { RC_TELE_S } },
  { SEC_VIZINHOS,    3, { RC_VIZ, RC_VIZ_S, RC_VIZ_LORA } },
};
static const sec_linhas_t* linhas_da_secao(int sec)
{
  for (const sec_linhas_t& s : SEC_LINHAS) { if (s.sec == sec) { return &s; } }
  return nullptr;   // CANAIS: nao tem linha de ajuste
}

typedef struct { int32_t v; const char* nome; } opcao_t;
#define N_OPC(x) ((int)(sizeof(x) / sizeof((x)[0])))

// Papeis oferecidos. REPEATER e ROUTER_CLIENT ficam de fora: obsoletos no
// firmware atual. Os outros nao fazem sentido para um no ligado a uma tela.
static const opcao_t OPC_PAPEL[] = {
  { 0, N_("cliente") }, { 1, N_("cliente mudo (não repete)") }, { 8, N_("cliente oculto") },
  { 5, N_("rastreador") }, { 6, N_("sensor") }, { 2, N_("roteador") }, { 11, N_("roteador tardio") },
};
static const opcao_t OPC_SALTOS[] = { {1,"1"},{2,"2"},{3,"3"},{4,"4"},{5,"5"},{6,"6"},{7,"7"} };
static const opcao_t OPC_TX[] = {
  { 0, N_("máximo da região") }, { 10, N_("10 dBm") }, { 14, N_("14 dBm") }, { 17, N_("17 dBm") },
  { 20, "20 dBm" }, { 22, "22 dBm" }, { 27, "27 dBm" }, { 30, "30 dBm" },
};
// LOCALIZACAO NA MALHA = precisao do canal primario (ver mesh_cfg_t.precisao).
static const opcao_t OPC_PRECISAO[] = {
  { 0, N_("não compartilhar") }, { 32, N_("exata") }, { 18, N_("aproximada (~90 m)") },
  { 16, N_("aproximada (~360 m)") }, { 14, N_("aproximada (~1,5 km)") }, { 12, N_("só a cidade (~6 km)") },
};
// De quantos em quantos minutos o GPS do Tab5 vai para o no (ajustes.h).
static const opcao_t OPC_TAB5[] = {
  { 0, N_("não usar") }, { 5, N_("a cada 5 min") }, { 15, N_("a cada 15 min") }, { 30, N_("a cada 30 min") }, { 60, N_("a cada 1 h") },
};
static const opcao_t OPC_POS_S[] = {
  { 0, N_("padrão (15 min)") }, { 300, N_("5 min") }, { 900, N_("15 min") }, { 1800, N_("30 min") },
  { 3600, "1 h" }, { 21600, "6 h" }, { 43200, "12 h" },
};
static const opcao_t OPC_NODEINFO_S[] = {
  { 0, N_("padrão (3 h)") }, { 3600, "1 h" }, { 10800, "3 h" }, { 21600, "6 h" }, { 43200, "12 h" }, { 86400, "24 h" },
};
static const opcao_t OPC_TELE_S[] = {
  { 0, N_("padrão (30 min)") }, { 900, N_("15 min") }, { 1800, N_("30 min") }, { 3600, "1 h" }, { 7200, "2 h" }, { 21600, "6 h" },
};
// Quanto tempo a tela do PROPRIO no (o display do C6L) fica acesa.
static const opcao_t OPC_TELA_S[] = {
  { 0, N_("padrão (10 min)") }, { 15, "15 s" }, { 30, "30 s" }, { 60, "1 min" }, { 300, "5 min" }, { 900, "15 min" },
};
// Config.device.rebroadcast_mode
static const opcao_t OPC_REBROADCAST[] = {
  { 0, N_("Todos") }, { 1, N_("Todos sem decifrar") }, { 2, N_("Só da rede local") },
  { 3, N_("Só nós conhecidos") }, { 4, N_("Nenhum (só cliente)") }, { 5, N_("Só o essencial") },
};
// Config.device.buzzer_mode
static const opcao_t OPC_BUZINA[] = {
  { 0, N_("Tudo") }, { 1, N_("Desligada") }, { 2, N_("Só notificações") },
  { 3, N_("Só do sistema") }, { 4, N_("Só mensagem direta") },
};
// Posicao inteligente: distancia e intervalo minimos entre envios.
static const opcao_t OPC_POS_DIST[] = {
  { 0, N_("padrão") }, { 25, "25 m" }, { 50, "50 m" }, { 100, "100 m" }, { 200, "200 m" }, { 500, "500 m" },
};
static const opcao_t OPC_POS_INTERV[] = {
  { 0, N_("padrão") }, { 30, "30 s" }, { 60, "1 min" }, { 300, "5 min" }, { 900, "15 min" }, { 1800, "30 min" },
};
static const opcao_t OPC_UNIDADES[] = { { 0, N_("Métrico") }, { 1, N_("Imperial") } };
// neighbor_info: o firmware nao aceita menos de 4 h.
static const opcao_t OPC_VIZ_S[] = {
  { 14400, "4 h" }, { 21600, "6 h" }, { 43200, "12 h" }, { 86400, "24 h" },
};

static const char* opc_nome(const opcao_t* o, int n, int32_t v, char* buf, size_t tam, const char* fmt)
{
  for (int i = 0; i < n; ++i) { if (o[i].v == v) { return tr(o[i].nome); } }
  snprintf(buf, tam, fmt, (long)v);   // valor que nao esta na lista (posto pelo cliente web)
  return buf;
}

static int32_t opc_proximo(const opcao_t* o, int n, int32_t v)
{
  for (int i = 0; i < n; ++i) { if (o[i].v == v) { return o[(i + 1) % n].v; } }
  return o[0].v;
}

// Precisao fora da lista (posta pelo app do celular): a distancia dela. Cada
// bit a menos dobra a celula; 10 bits ~ 23 km.
static const char* precisao_nome(int32_t p, char* buf, size_t tam)
{
  for (int i = 0; i < N_OPC(OPC_PRECISAO); ++i) { if (OPC_PRECISAO[i].v == p) { return tr(OPC_PRECISAO[i].nome); } }
  if (p < 0)            { return "-"; }
  if (p >= 32 || p < 1) { return p ? tr("exata") : tr("não compartilhar"); }
  const uint32_t m = p >= 10 ? (23300u >> (p - 10)) : (23300u << (10 - p));
  if (m >= 1000) { snprintf(buf, tam, tr("aproximada (~%lu km)"), (unsigned long)((m + 500) / 1000)); }
  else           { snprintf(buf, tam, tr("aproximada (~%lu m)"), (unsigned long)m); }
  return buf;
}

static const char* nome_regiao(int r)
{
  static const char* const N[] = {
    N_("não definida"), "US", "EU_433", "EU_868", "CN", "JP", "ANZ", "KR", "TW", "RU", "IN",
    "NZ_865", "TH", "LORA_24", "UA_433", "UA_868", "MY_433", "MY_919", "SG_923", "PH_433",
    "PH_868", "PH_915", "ANZ_433", "KZ_433", "KZ_863", "NP_865", "BR_902",
  };
  return (r >= 0 && r < N_OPC(N)) ? tr(N[r]) : tr("outra");
}

static const char* nome_preset(int p)
{
  static const char* const N[] = {
    "LongFast", "LongSlow", "VeryLongSlow", "MediumSlow", "MediumFast", "ShortSlow",
    "ShortFast", "LongModerate", "ShortTurbo", "LongTurbo",
  };
  return (p >= 0 && p < N_OPC(N)) ? N[p] : tr("outro");
}

// Qual campo do servico cada linha edita (-1 = nenhum).
static int campo_da_linha(int i)
{
  switch (i) {
    case RC_PAPEL:      return MESH_CFG_PAPEL;
    case RC_SALTOS:     return MESH_CFG_SALTOS;
    case RC_TX:         return MESH_CFG_TX_DBM;
    case RC_POS_S:      return MESH_CFG_POS_S;
    case RC_NODEINFO_S: return MESH_CFG_NODEINFO_S;
    case RC_TELE_S:     return MESH_CFG_TELE_S;
    case RC_MQTT:       return MESH_CFG_MQTT;
    case RC_PROXY:      return MESH_CFG_MQTT_PROXY;
    case RC_BT:         return MESH_CFG_BT;
    case RC_POS_INTELIGENTE: return MESH_CFG_POS_INTELIGENTE;
    case RC_GPS_NO:     return MESH_CFG_GPS_MODO;
    case RC_TELA_S:     return MESH_CFG_TELA_S;
    case RC_OK_MQTT:    return MESH_CFG_OK_MQTT;
    case RC_REBROADCAST: return MESH_CFG_REBROADCAST;
    case RC_LED:        return MESH_CFG_LED_APAGADO;
    case RC_BUZINA:     return MESH_CFG_BUZINA;
    case RC_POS_DIST:   return MESH_CFG_POS_DIST;
    case RC_POS_INTERV: return MESH_CFG_POS_INTERV;
    case RC_GIRAR:      return MESH_CFG_GIRAR;
    case RC_RELOGIO12:  return MESH_CFG_RELOGIO12;
    case RC_UNIDADES:   return MESH_CFG_UNIDADES;
    case RC_IGNORA_MQTT: return MESH_CFG_IGNORA_MQTT;
    case RC_VIZ:        return MESH_CFG_VIZ;
    case RC_VIZ_S:      return MESH_CFG_VIZ_S;
    case RC_VIZ_LORA:   return MESH_CFG_VIZ_LORA;
    default:            return -1;
  }
}

static int32_t valor_atual(int campo)
{
  return s_mud.muda[campo] ? s_mud.v[campo] : s_cfg.v[campo];
}

// Distancia e intervalo minimos so valem com a posicao inteligente ligada: sem
// ela a linha fica apagada e o toque e ignorado.
static bool linha_apagada(int i)
{
  return (i == RC_POS_DIST || i == RC_POS_INTERV) && valor_atual(MESH_CFG_POS_INTELIGENTE) == 0;
}

// O tzdef que a pessoa ve (o pendente, se mexeu) e o do Tab5 no mesmo formato.
static const char* fuso_atual(void) { return s_mud.tz_muda ? s_mud.tz : s_cfg.tz; }
static void fuso_do_tab5(char* out, size_t n) { mesh_tz_posix(tab5_hora_fuso_s(), out, n); }

// ---------------------------------------------------------------------------
// O PENDENTE (a barra de app_mesh_cfg.cpp usa estas tres)
// ---------------------------------------------------------------------------
int cfg_pendentes(void)
{
  int n = 0;
  for (int k = 0; k < MESH_CFG_N; ++k) { if (s_mud.muda[k]) { ++n; } }
  if (s_mud.longo[0])  { ++n; }
  if (s_mud.curto[0])  { ++n; }
  if (s_mud.wifi_muda || s_mud.wifi_ssid[0] || s_mud.wifi_psk[0]) { ++n; }   // o Wi-Fi do no conta uma so
  if (s_mud.precisao_muda) { ++n; }
  if (s_mud.uplink_muda)   { ++n; }
  if (s_mud.tz_muda)       { ++n; }
  return n;
}

void cfg_descartar(void)
{
  memset(&s_mud, 0, sizeof(s_mud));
  pintura_pedir(&s_p);
  sistema_pedir_redesenho_completo();
}

// GRAVAR NO NO: o Wi-Fi pendente e validado e a rede nova e guardada pela rede
// (app_mesh_cfg_rede.cpp); aqui vai a transacao.
void cfg_gravar(void)
{
  if (s_cfg.estado != MESH_CFG_PRONTO) { return; }
  char nova_rede[33], nova_senha[65];
  if (!cfg_rede_preparar_gravacao(nova_rede, nova_senha)) { return; }   // ja avisou o que falta
  if (mesh_cfg_gravar(&s_mud)) {
    cfg_rede_guardar(nova_rede, nova_senha);   // guardada para escolher da proxima vez
    memset(&s_mud, 0, sizeof(s_mud));
    cfg_aviso("");
  } else {
    cfg_aviso(mesh_cfg_motivo()[0] ? mesh_cfg_motivo() : tr("não deu para gravar - veja o log"));
  }
  memset(nova_senha, 0, sizeof(nova_senha));
  pintura_pedir(&s_p);
  sistema_pedir_redesenho_completo();
}

// ---------------------------------------------------------------------------
// O TEXTO DE CADA LINHA
// ---------------------------------------------------------------------------
// Rotulo e valor de uma linha. 'pend' = valor pendente (ainda nao gravado).
static void linha_cfg(int i, char* rot, size_t tamr, char* val, size_t tv, bool* pend)
{
  char tmp[40];
  *pend = false;
  if (tv) { val[0] = 0; }
  const uint32_t meu = tab5_mesh_meu_numero();
  const int c = campo_da_linha(i);
  if (c >= 0) {
    *pend = s_mud.muda[c];
    if (!s_cfg.conhecido[c] && !*pend) { snprintf(val, tv, "-"); }
  }
  const int32_t v = (c >= 0) ? valor_atual(c) : 0;
  const bool conhecido = (c < 0) || s_cfg.conhecido[c] || *pend;

  switch (i) {
    case RC_LONGO: case RC_CURTO: {
      const bool longo = (i == RC_LONGO);
      snprintf(rot, tamr, longo ? tr("nome longo") : tr("nome curto"));
      const char* pendente = longo ? s_mud.longo : s_mud.curto;
      if (pendente[0]) { *pend = true; snprintf(val, tv, "%s", pendente); break; }
      char n[MESH_NOME_LONGO] = "";
      if (longo) { tab5_mesh_nome_longo_cache(meu, n, sizeof(n)); } else { tab5_mesh_nome_cache(meu, n, sizeof(n)); }
      snprintf(val, tv, "%s", n[0] ? n : "-");
      break;
    }
    case RC_PAPEL:
      snprintf(rot, tamr, tr("papel na malha"));
      if (conhecido) { snprintf(val, tv, "%s", opc_nome(OPC_PAPEL, N_OPC(OPC_PAPEL), v, tmp, sizeof(tmp), tr("papel %ld"))); }
      break;
    case RC_SALTOS:
      snprintf(rot, tamr, tr("saltos (hop limit)"));
      if (conhecido) { if (v == 0) { snprintf(val, tv, tr("3 (padrão)")); } else { snprintf(val, tv, tr("%ld"), (long)v); } }
      break;
    case RC_TX:
      snprintf(rot, tamr, tr("potência de transmissão"));
      if (conhecido) { snprintf(val, tv, "%s", opc_nome(OPC_TX, N_OPC(OPC_TX), v, tmp, sizeof(tmp), tr("%ld dBm"))); }
      break;
    case RC_LOC_PRECISAO: {
      // LIGA/DESLIGA a localizacao: e a precisao do canal primario. Com 0 o
      // no nao manda posicao nenhuma - as linhas de baixo ficam sem efeito.
      snprintf(rot, tamr, tr("compartilhar a localização"));
      *pend = s_mud.precisao_muda;
      snprintf(val, tv, "%s", precisao_nome(*pend ? s_mud.precisao : s_cfg.precisao, tmp, sizeof(tmp)));
      break;
    }
    case RC_LOC_TAB5: {
      // DO TAB5 (ajustes.h), muda na hora. So vai para o no; e o no que
      // difunde, no ritmo de "enviar a cada" (ver enviar_posicao).
      snprintf(rot, tamr, tr("GPS do Tab5 para o nó"));
      const uint8_t m = ajustes_mesh_posicao_min();
      const char* n = opc_nome(OPC_TAB5, N_OPC(OPC_TAB5), m, tmp, sizeof(tmp), tr("a cada %ld min"));
      const bool fixa = s_cfg.pos_fixa;
      const bool gps_no = s_cfg.conhecido[MESH_CFG_GPS_MODO] && s_cfg.v[MESH_CFG_GPS_MODO] == 1;
      if (m && (fixa || gps_no)) { snprintf(val, tv, tr("parado: o nó usa %s"), fixa ? tr("a posição fixa") : tr("o GPS dele")); }
      else                       { snprintf(val, tv, "%s", n); }
      break;
    }
    case RC_POS_S:
      snprintf(rot, tamr, tr("enviar a posição a cada"));
      if (conhecido) { snprintf(val, tv, "%s", opc_nome(OPC_POS_S, N_OPC(OPC_POS_S), v, tmp, sizeof(tmp), "%ld s")); }
      break;
    case RC_POS_INTELIGENTE:
      snprintf(rot, tamr, tr("enviar também ao se mover"));
      if (conhecido) { snprintf(val, tv, "%s", v ? tr("ligado") : tr("desligado")); }
      break;
    case RC_GPS_NO:
      snprintf(rot, tamr, tr("GPS do próprio nó"));
      if (conhecido) {
        if (v == 2)      { snprintf(val, tv, tr("a placa não tem GPS")); }
        else             { snprintf(val, tv, "%s", v == 1 ? tr("ligado") : tr("desligado")); }
      }
      break;
    case RC_POS_FIXA: {
      snprintf(rot, tamr, tr("posição fixa do nó"));
      const nmea_posicao_t g = tab5_gps_posicao();
      const bool fix = g.valida && g.qualidade > 0;
      if (s_cfg.pos_fixa) { snprintf(val, tv, tr("fixa - tocar para soltar")); }
      else if (fix)       { snprintf(val, tv, tr("tocar para fixar no GPS do Tab5")); }
      else                { snprintf(val, tv, tr("GPS do Tab5 sem sinal")); }
      break;
    }
    case RC_NODEINFO_S:
      snprintf(rot, tamr, tr("apresentar o nó a cada"));
      if (conhecido) { snprintf(val, tv, "%s", opc_nome(OPC_NODEINFO_S, N_OPC(OPC_NODEINFO_S), v, tmp, sizeof(tmp), "%ld s")); }
      break;
    case RC_TELA_S:
      snprintf(rot, tamr, tr("tela do nó apaga em"));
      if (conhecido) { snprintf(val, tv, "%s", opc_nome(OPC_TELA_S, N_OPC(OPC_TELA_S), v, tmp, sizeof(tmp), "%ld s")); }
      break;
    case RC_UPLINK: {
      // O que o no RECEBE pelo radio so sobe ao MQTT com o uplink do canal
      // ligado (Channel.settings.uplink_enabled). E, num servidor publico, so
      // a mensagem de quem a autorizou (o "OK para MQTT" DO REMETENTE, a linha
      // de baixo no no dele): sem isso o gateway descarta. O que ele mesmo
      // manda sobe de qualquer jeito.
      snprintf(rot, tamr, tr("mandar ao MQTT o que recebe"));
      *pend = s_mud.uplink_muda;
      const int u = *pend ? (s_mud.uplink ? 1 : 0) : s_cfg.uplink;
      snprintf(val, tv, "%s", u < 0 ? "-" : u ? tr("ligado") : tr("desligado"));
      break;
    }
    case RC_OK_MQTT:
      // A AUTORIZACAO das mensagens DESTE no (ver MESH_CFG_OK_MQTT): sem ela,
      // os gateways de servidor publico nao levam o que ele manda ao MQTT.
      snprintf(rot, tamr, tr("minhas mensagens no MQTT"));
      if (conhecido) { snprintf(val, tv, "%s", v ? tr("autorizadas") : tr("não autorizadas")); }
      break;
    case RC_REBROADCAST:
      snprintf(rot, tamr, tr("repetir mensagens"));
      if (conhecido) { snprintf(val, tv, "%s", opc_nome(OPC_REBROADCAST, N_OPC(OPC_REBROADCAST), v, tmp, sizeof(tmp), "%ld")); }
      break;
    case RC_BUZINA:
      snprintf(rot, tamr, tr("bipe do nó"));
      if (conhecido) { snprintf(val, tv, "%s", opc_nome(OPC_BUZINA, N_OPC(OPC_BUZINA), v, tmp, sizeof(tmp), "%ld")); }
      break;
    case RC_LED:   // o campo e "desligado": a tela mostra o contrario
      snprintf(rot, tamr, tr("LED piscando"));
      if (conhecido) { snprintf(val, tv, "%s", v ? tr("desligado") : tr("ligado")); }
      break;
    case RC_FUSO: {
      snprintf(rot, tamr, tr("fuso da telinha do nó"));
      *pend = s_mud.tz_muda;
      if (!s_cfg.tz_conhecido) { snprintf(val, tv, "-"); break; }
      char t5[24];
      fuso_do_tab5(t5, sizeof(t5));
      const char* tz = fuso_atual();
      if (!tz[0])                   { snprintf(val, tv, "%s", tr("UTC")); }
      else if (!strcmp(tz, t5))     { snprintf(val, tv, "%s", tr("igual ao Tab5")); }
      else                          { snprintf(val, tv, "%s", tz); }
      break;
    }
    case RC_POS_DIST:
      snprintf(rot, tamr, tr("distância mínima (inteligente)"));
      if (linha_apagada(i)) { snprintf(val, tv, "—"); }
      else if (conhecido)   { snprintf(val, tv, "%s", opc_nome(OPC_POS_DIST, N_OPC(OPC_POS_DIST), v, tmp, sizeof(tmp), "%ld m")); }
      break;
    case RC_POS_INTERV:
      snprintf(rot, tamr, tr("intervalo mínimo (inteligente)"));
      if (linha_apagada(i)) { snprintf(val, tv, "—"); }
      else if (conhecido)   { snprintf(val, tv, "%s", opc_nome(OPC_POS_INTERV, N_OPC(OPC_POS_INTERV), v, tmp, sizeof(tmp), "%ld s")); }
      break;
    case RC_GIRAR:
      snprintf(rot, tamr, tr("girar a tela 180°"));
      if (conhecido) { snprintf(val, tv, "%s", v ? tr("ligado") : tr("desligado")); }
      break;
    case RC_RELOGIO12:
      snprintf(rot, tamr, tr("relógio de 12 horas"));
      if (conhecido) { snprintf(val, tv, "%s", v ? tr("ligado") : tr("desligado")); }
      break;
    case RC_UNIDADES:
      snprintf(rot, tamr, tr("unidades"));
      if (conhecido) { snprintf(val, tv, "%s", opc_nome(OPC_UNIDADES, N_OPC(OPC_UNIDADES), v, tmp, sizeof(tmp), "%ld")); }
      break;
    case RC_IGNORA_MQTT:
      snprintf(rot, tamr, tr("ignorar mensagens vindas do MQTT"));
      if (conhecido) { snprintf(val, tv, "%s", v ? tr("ligado") : tr("desligado")); }
      break;
    case RC_VIZ:
      snprintf(rot, tamr, tr("informar vizinhos"));
      if (conhecido) { snprintf(val, tv, "%s", v ? tr("ligado") : tr("desligado")); }
      break;
    case RC_VIZ_S:
      snprintf(rot, tamr, tr("informar a cada"));
      if (conhecido) {
        if (v == 0) { snprintf(val, tv, "%s", tr("4 h (padrão)")); }   // 0 = o padrão do firmware
        else        { snprintf(val, tv, "%s", opc_nome(OPC_VIZ_S, N_OPC(OPC_VIZ_S), v, tmp, sizeof(tmp), "%ld s")); }
      }
      break;
    case RC_VIZ_LORA:
      snprintf(rot, tamr, tr("enviar pelo rádio (não só MQTT)"));
      if (conhecido) { snprintf(val, tv, "%s", v ? tr("ligado") : tr("desligado")); }
      break;
    case RC_TELE_S:
      snprintf(rot, tamr, tr("telemetria a cada"));
      if (conhecido) { snprintf(val, tv, "%s", opc_nome(OPC_TELE_S, N_OPC(OPC_TELE_S), v, tmp, sizeof(tmp), "%ld s")); }
      break;
    case RC_MQTT:
      snprintf(rot, tamr, tr("MQTT do nó"));
      if (conhecido) { snprintf(val, tv, "%s", v ? tr("ligado") : tr("desligado")); }
      break;
    case RC_PROXY:
      // INTERNET DO TAB5 PARA O NO (MQTT Client Proxy). O campo e do no
      // (proxy_to_client_enabled); com ele ligado e confirmado, o servico do
      // Tab5 leva ao servidor o que o no publica. Ao lado, como esta a ponte.
      snprintf(rot, tamr, tr("internet do Tab5 (proxy)"));
      if (conhecido) {
        if (v && !*pend) { snprintf(val, tv, tr("ligado  ·  %s"), tr(tab5_mesh_proxy_estado())); }
        else             { snprintf(val, tv, "%s", v ? tr("ligado") : tr("desligado")); }
      }
      break;
    case RC_BT:
      snprintf(rot, tamr, tr("Bluetooth do nó"));
      if (conhecido) {
        snprintf(val, tv, "%s%s", v ? tr("ligado") : tr("desligado"),
                 tab5_mesh_via() == AJUSTES_MESH_BLUETOOTH ? tr(" (em uso pelo Tab5)") : "");
      }
      break;
    case RC_I_REGIAO:
      snprintf(rot, tamr, tr("região / modem"));
      if (s_cfg.regiao >= 0) {
        snprintf(val, tv, "%s / %s", nome_regiao(s_cfg.regiao), s_cfg.usa_preset ? nome_preset(s_cfg.preset) : tr("personalizado"));
      } else { snprintf(val, tv, "-"); }
      break;
  }
}

// ---------------------------------------------------------------------------
// A LISTA (resumo de cada secao) e a assinatura da pagina
// ---------------------------------------------------------------------------
static bool secao_pendente(const sec_linhas_t* s)
{
  char r[48], v[96];
  bool p, qualquer = false;
  for (int k = 0; s && k < s->n; ++k) { linha_cfg(s->rc[k], r, sizeof(r), v, sizeof(v), &p); qualquer |= p; }
  return qualquer;
}

void cfg_radio_resumo(int sec, char* out, size_t tam, bool* pend)
{
  const sec_linhas_t* s = linhas_da_secao(sec);
  *pend = secao_pendente(s);
  out[0] = 0;
  char rot[48], val[96], tmp[40];
  bool p;
  switch (sec) {
    case SEC_USUARIO:
      linha_cfg(RC_LONGO, rot, sizeof(rot), val, sizeof(val), &p);
      snprintf(out, tam, "%s", val);
      break;
    case SEC_CANAIS:
      snprintf(out, tam, tr("%d canais"), tab5_mesh_num_canais());
      break;
    case SEC_POSICAO:
      snprintf(out, tam, "%s", precisao_nome(s_mud.precisao_muda ? s_mud.precisao : s_cfg.precisao, tmp, sizeof(tmp)));
      break;
    case SEC_LORA:
      linha_cfg(RC_I_REGIAO, rot, sizeof(rot), out, tam, &p);
      break;
    default:   // as secoes de uma linha so mostram o valor dela
      if (s) { linha_cfg(s->rc[0], rot, sizeof(rot), out, tam, &p); }
      break;
  }
}

uint32_t cfg_radio_assinatura(int sec)
{
  const sec_linhas_t* s = linhas_da_secao(sec);
  uint32_t h = TAB5_FNV1A_INICIO + (uint32_t)s_cfg.estado;
  char rot[48], val[96];
  bool p;
  for (int k = 0; s && k < s->n; ++k) {
    linha_cfg(s->rc[k], rot, sizeof(rot), val, sizeof(val), &p);
    h = tab5_fnv1a_txt(val, h) + (p ? 7u : 0u);
  }
  if (sec == SEC_CANAIS) {
    h += (uint32_t)tab5_mesh_num_canais() * 31u;
    for (int i = 0; i < tab5_mesh_num_canais(); ++i) {
      uint8_t idx; char nome[MESH_NOME_LONGO]; bool vis;
      if (tab5_mesh_canal(i, &idx, nome, sizeof(nome), &vis)) { h = tab5_fnv1a_txt(nome, h); }
    }
  }
  return h;
}

// ---------------------------------------------------------------------------
// O DESENHO
// ---------------------------------------------------------------------------
// As linhas ligar/desligar viram chave; as de escolha em roda, uma linha com o
// valor embaixo e o chevron (tocar passa para o proximo).
static bool eh_chave(int i)
{
  return i == RC_POS_INTELIGENTE || i == RC_GPS_NO || i == RC_BT || i == RC_MQTT || i == RC_UPLINK
      || i == RC_PROXY || i == RC_OK_MQTT || i == RC_LED || i == RC_GIRAR || i == RC_RELOGIO12
      || i == RC_IGNORA_MQTT || i == RC_VIZ || i == RC_VIZ_LORA;
}

static bool chave_ligada(int i)
{
  if (i == RC_UPLINK) { return s_mud.uplink_muda ? s_mud.uplink : s_cfg.uplink == 1; }
  const int c = campo_da_linha(i);
  if (i == RC_GPS_NO) { return valor_atual(c) == 1; }
  if (i == RC_LED)    { return valor_atual(c) == 0; }   // o campo e "desligado"
  return valor_atual(c) != 0;
}

// O texto de apoio embaixo do titulo da chave.
static void chave_sub(int i, char* out, size_t tam)
{
  const int c = campo_da_linha(i);
  const bool conhecido = (i == RC_UPLINK) ? (s_cfg.uplink >= 0 || s_mud.uplink_muda)
                                          : (s_cfg.conhecido[c] || s_mud.muda[c]);
  if (!conhecido) { snprintf(out, tam, "%s", tr("aguardando o nó")); return; }
  switch (i) {
    case RC_POS_INTELIGENTE: snprintf(out, tam, "%s", tr("manda a posição também quando o nó se move")); break;
    case RC_GPS_NO:
      snprintf(out, tam, "%s", valor_atual(c) == 2 ? tr("a placa não tem GPS") : tr("o nó usa o GPS dele"));
      break;
    case RC_BT:
      snprintf(out, tam, "%s", tab5_mesh_via() == AJUSTES_MESH_BLUETOOTH ? tr("em uso pelo Tab5") : tr("pareamento do rádio do nó"));
      break;
    case RC_MQTT:            snprintf(out, tam, "%s", tr("o nó fala com o servidor MQTT")); break;
    case RC_UPLINK:          snprintf(out, tam, "%s", tr("o que o nó recebe pelo rádio sobe ao MQTT")); break;
    case RC_OK_MQTT:         snprintf(out, tam, "%s", tr("autoriza o MQTT a levar as mensagens deste nó")); break;
    case RC_IGNORA_MQTT:     snprintf(out, tam, "%s", tr("descarta o que chega ao nó vindo de um servidor MQTT")); break;
    case RC_VIZ_LORA:        snprintf(out, tam, "%s", tr("manda a lista de vizinhos também pelo rádio")); break;
    case RC_PROXY:
      if (valor_atual(c) && !s_mud.muda[c]) { snprintf(out, tam, "%s", tr(tab5_mesh_proxy_estado())); }
      else                                  { snprintf(out, tam, "%s", tr("o Tab5 empresta a internet ao nó")); }
      break;
    default: out[0] = 0; break;
  }
}

// Uma linha 'i' da secao, no kit. O id do alvo e o proprio numero da linha.
static int desenhar_linha(lgfx::LovyanGFX& d, const area_t& pa, int y, int i)
{
  char rot[48], val[96], sub[96], mostra[100];
  bool pend;
  linha_cfg(i, rot, sizeof(rot), val, sizeof(val), &pend);
  if (i == RC_I_REGIAO) { return kit_info(d, pa, y, rot, val); }   // so leitura
  if (eh_chave(i)) {
    chave_sub(i, sub, sizeof(sub));
    const int fim = kit_chave(d, pa, y, rot, sub, chave_ligada(i), i);
    if (pend) { cfg_ponto_pendente(d, pa, y, fim); }
    return fim;
  }
  const bool ativa = (rc_do_tab5(i) || s_cfg.estado == MESH_CFG_PRONTO) && !linha_apagada(i);
  // Sem o no do outro lado o valor e o da ULTIMA leitura: diz isso na propria linha.
  const bool antigo = !rc_do_tab5(i) && s_cfg.estado != MESH_CFG_PRONTO && val[0];
  snprintf(mostra, sizeof(mostra), antigo ? "%s%s (%s)" : "%s%s", pend ? "• " : "", val, tr("última leitura"));
  return kit_ir(d, pa, y, rot, mostra, pend ? TEMA_ALERTA : ativa ? TEMA_TEXTO_2 : TEMA_TEXTO_3, i);
}

// CANAIS: so leitura, os que o app ja conhece (o servico guarda o dump do no).
static int desenhar_canais(lgfx::LovyanGFX& d, const area_t& pa, int y)
{
  const int n = tab5_mesh_num_canais();
  kit_cartao_abrir(y);
  for (int i = 0; i < n; ++i) {
    uint8_t idx;
    char nome[MESH_NOME_LONGO], rot[32];
    bool visivel;
    if (!tab5_mesh_canal(i, &idx, nome, sizeof(nome), &visivel)) { continue; }
    if (idx == 0) { snprintf(rot, sizeof(rot), "%s", tr("Canal 0 (principal)")); }
    else          { snprintf(rot, sizeof(rot), tr("Canal %d"), (int)idx); }
    y = kit_info(d, pa, y, rot, nome[0] ? nome : tr("sem nome"));
  }
  y = kit_cartao_fechar(d, pa, y);
  return kit_nota(d, pa, y, tr("A edição de canais chega numa próxima etapa."));
}

void cfg_radio_desenhar(int sec, lgfx::LovyanGFX& d, const area_t& pa)
{
  int y = TEMA_ESPACO_3;
  if (sec == SEC_CANAIS) { desenhar_canais(d, pa, y); return; }
  if (s_cfg.estado != MESH_CFG_PRONTO) {
    y = kit_nota(d, pa, y, tr("Sem o nó do outro lado (cabo ou Bluetooth) só dá para ver. Para mudar, conecte o nó."));
  }
  const sec_linhas_t* s = linhas_da_secao(sec);
  if (!s) { return; }
  kit_cartao_abrir(y);
  for (int k = 0; k < s->n; ++k) { y = desenhar_linha(d, pa, y, s->rc[k]); }
  y = kit_cartao_fechar(d, pa, y);
  switch (sec) {
    case SEC_POSICAO:
      kit_nota(d, pa, y, tr("Sem compartilhar a localização o nó não manda posição nenhuma. "
                            "O GPS do Tab5 vale só quando o nó não tem posição fixa nem GPS próprio."));
      break;
    case SEC_LORA:
      kit_nota(d, pa, y, tr("Região e predefinição só se mudam no app do celular ou no PC: aqui são só leitura."));
      break;
    case SEC_MQTT_NO:
      kit_nota(d, pa, y, tr("O servidor MQTT que o Tab5 usa fica em Servidores MQTT."));
      break;
    default: break;
  }
}

// ---------------------------------------------------------------------------
// O TOQUE
// ---------------------------------------------------------------------------
static void tocar_linha(int i)
{
  // As do Tab5 mudam na hora, com ou sem o no.
  if (i == RC_LOC_TAB5) {
    ajustes_definir_mesh_posicao_min((uint8_t)opc_proximo(OPC_TAB5, N_OPC(OPC_TAB5), ajustes_mesh_posicao_min()));
    sistema_pedir_redesenho();
    return;
  }
  if (s_cfg.estado != MESH_CFG_PRONTO) { return; }
  if (linha_apagada(i)) { return; }
  if (i == RC_FUSO) {
    // Fora do Tab5, poe o do Tab5; ja igual, volta a UTC (vazio).
    if (!s_cfg.tz_conhecido) { return; }
    char t5[24];
    fuso_do_tab5(t5, sizeof(t5));
    const bool igual = !strcmp(fuso_atual(), t5);
    snprintf(s_mud.tz, sizeof(s_mud.tz), "%s", igual ? "" : t5);
    s_mud.tz_muda = (strcmp(s_mud.tz, s_cfg.tz) != 0);
    sistema_pedir_redesenho();
    return;
  }
  if (i == RC_UPLINK) {
    if (s_cfg.uplink < 0) { cfg_aviso(tr("o canal principal do nó ainda não chegou")); return; }
    const bool atual = s_mud.uplink_muda ? s_mud.uplink : s_cfg.uplink == 1;
    s_mud.uplink = !atual;
    s_mud.uplink_muda = (s_mud.uplink != (s_cfg.uplink == 1));
    sistema_pedir_redesenho();
    return;
  }
  if (i == RC_LOC_PRECISAO) {
    if (s_cfg.precisao < 0) { cfg_aviso(tr("o canal principal do nó ainda não chegou")); return; }
    const int32_t atual = s_mud.precisao_muda ? s_mud.precisao : s_cfg.precisao;
    s_mud.precisao = opc_proximo(OPC_PRECISAO, N_OPC(OPC_PRECISAO), atual);
    s_mud.precisao_muda = (s_mud.precisao != s_cfg.precisao);
    sistema_pedir_redesenho();
    return;
  }

  const int c = campo_da_linha(i);
  if (c >= 0) {
    if (!s_cfg.conhecido[c]) { return; }
    int32_t novo = 0;
    const int32_t v = valor_atual(c);
    switch (i) {
      case RC_PAPEL:      novo = opc_proximo(OPC_PAPEL, N_OPC(OPC_PAPEL), v); break;
      case RC_SALTOS:     novo = opc_proximo(OPC_SALTOS, N_OPC(OPC_SALTOS), v == 0 ? 3 : v); break;
      case RC_TX:         novo = opc_proximo(OPC_TX, N_OPC(OPC_TX), v); break;
      case RC_POS_S:      novo = opc_proximo(OPC_POS_S, N_OPC(OPC_POS_S), v); break;
      case RC_NODEINFO_S: novo = opc_proximo(OPC_NODEINFO_S, N_OPC(OPC_NODEINFO_S), v); break;
      case RC_TELE_S:     novo = opc_proximo(OPC_TELE_S, N_OPC(OPC_TELE_S), v); break;
      case RC_TELA_S:     novo = opc_proximo(OPC_TELA_S, N_OPC(OPC_TELA_S), v); break;
      case RC_REBROADCAST: novo = opc_proximo(OPC_REBROADCAST, N_OPC(OPC_REBROADCAST), v); break;
      case RC_BUZINA:     novo = opc_proximo(OPC_BUZINA, N_OPC(OPC_BUZINA), v); break;
      case RC_POS_DIST:   novo = opc_proximo(OPC_POS_DIST, N_OPC(OPC_POS_DIST), v); break;
      case RC_POS_INTERV: novo = opc_proximo(OPC_POS_INTERV, N_OPC(OPC_POS_INTERV), v); break;
      case RC_UNIDADES:   novo = opc_proximo(OPC_UNIDADES, N_OPC(OPC_UNIDADES), v); break;
      case RC_VIZ_S:      novo = opc_proximo(OPC_VIZ_S, N_OPC(OPC_VIZ_S), v == 0 ? 14400 : v); break;   // 0 = 4 h
      case RC_LED: case RC_GIRAR: case RC_RELOGIO12: case RC_IGNORA_MQTT: case RC_VIZ: case RC_VIZ_LORA:
        novo = v ? 0 : 1;
        break;
      case RC_MQTT:
        novo = v ? 0 : 1;
        mesh_cfg_mqtt_ligar(&s_mud, &s_cfg, novo);   // a regra MQTT x proxy e do servico
        break;
      case RC_POS_INTELIGENTE: novo = v ? 0 : 1; break;
      case RC_OK_MQTT:         novo = v ? 0 : 1; break;
      case RC_GPS_NO:
        // 2 = NOT_PRESENT: o firmware decide isso sozinho (a placa nao tem
        // GPS); ligar daqui nao faria aparecer um.
        if (v == 2) { cfg_aviso(tr("a placa do nó não tem GPS")); return; }
        novo = v == 1 ? 0 : 1;
        break;
      case RC_PROXY:
        novo = v ? 0 : 1;
        mesh_cfg_proxy_ligar(&s_mud, &s_cfg, novo);   // a regra MQTT x proxy e do servico
        break;
      case RC_BT:
        // Desligar o Bluetooth do no com o Tab5 falando por ele cortaria a
        // propria conversa - e sem ela nao ha como religar daqui.
        if (v && tab5_mesh_via() == AJUSTES_MESH_BLUETOOTH) { cfg_aviso(tr("o Tab5 está falando com o nó pelo Bluetooth")); return; }
        novo = v ? 0 : 1;
        break;
    }
    // Voltou ao valor que o no ja tem: deixa de ser pendente.
    s_mud.v[c] = novo;
    s_mud.muda[c] = (novo != s_cfg.v[c]);
    sistema_pedir_redesenho();
    return;
  }

  switch (i) {
    case RC_LONGO:
      cfg_editar(ED_NOME_LONGO, tr("nome longo do nó (até 39 letras)"), "", MESH_NOME_LONGO, TECVIRT_ASCII);   // nomes do no: so ASCII (o que o no mostra)
      return;
    case RC_CURTO:
      cfg_editar(ED_NOME_CURTO, tr("nome curto do nó (até 4 letras)"), "", MESH_NOME_CURTO - 1, TECVIRT_ASCII);
      return;
    case RC_POS_FIXA:
      if (s_cfg.pos_fixa) { cfg_aviso(mesh_cfg_tirar_posicao_fixa() ? tr("posição fixa removida") : tr("não deu para remover")); }
      else                { cfg_aviso(mesh_cfg_posicao_fixa_do_gps() ? tr("posição do GPS enviada ao nó") : tr("GPS do Tab5 sem sinal")); }
      return;
  }
}

void cfg_radio_tocar(int sec, int tx, int ty)
{
  if (sec == SEC_CANAIS) { return; }   // so leitura
  const int i = kit_tocado(tx, ty, nullptr);
  if (i >= 0 && i < RC_TOTAL) { tocar_linha(i); }
}

// O nome do no que a pessoa digitou fica pendente (so se nao for vazio).
bool cfg_radio_edicao_fim(int modo, bool confirmar, const char* texto)
{
  if (!confirmar || !texto[0]) { return false; }
  if (modo == ED_NOME_LONGO) { snprintf(s_mud.longo, sizeof(s_mud.longo), "%s", texto); }
  else                       { snprintf(s_mud.curto, sizeof(s_mud.curto), "%s", texto); }
  return false;
}
