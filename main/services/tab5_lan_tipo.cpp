// O TIPO DO APARELHO - uma heuristica, nao uma certeza. Pesa, nesta ordem:
//   1. o papel na rede (o gateway; o proprio Tab5);
//   2. palavras do nome ("iphone", "impressora", "tv"...): o dono quase sempre
//      escreve o que o aparelho e;
//   3. as regras da fase 2 (REGRAS, mais abaixo): servicos mDNS, tipos UPnP, portas
//      abertas e texto do SSDP/banner; a primeira que bate ganha. Sem esses dados
//      (aparelho que nao respondeu a nada) nenhuma regra bate e o resultado e o da fase 1;
//   4. a marca (Hikvision = camera, Epson = impressora, Espressif = casa
//      inteligente...). Marca que faz de tudo (Samsung, LG, Apple) entra com o
//      palpite mais comum e perde para o nome;
//   5. MAC privado = celular (e o que iOS e Android fazem).
#include "tab5_lan_interno.hpp"
#include "idioma.h"

#include <strings.h>
#include <cctype>
#include <cstring>

// Palavra que, dentro do nome (sem diferenciar maiusculas), diz o tipo.
typedef struct { const char* palavra; tab5_lan_tipo_t tipo; } palavra_t;
static const palavra_t PALAVRAS[] = {
  // celular e tablet
  { "iphone", LAN_TIPO_CELULAR }, { "ipad", LAN_TIPO_CELULAR }, { "galaxy", LAN_TIPO_CELULAR },
  { "android", LAN_TIPO_CELULAR }, { "pixel", LAN_TIPO_CELULAR }, { "redmi", LAN_TIPO_CELULAR },
  { "poco", LAN_TIPO_CELULAR }, { "moto", LAN_TIPO_CELULAR }, { "oneplus", LAN_TIPO_CELULAR },
  { "tablet", LAN_TIPO_CELULAR },
  // computador
  { "macbook", LAN_TIPO_COMPUTADOR }, { "imac", LAN_TIPO_COMPUTADOR }, { "desktop", LAN_TIPO_COMPUTADOR },
  { "laptop", LAN_TIPO_COMPUTADOR }, { "notebook", LAN_TIPO_COMPUTADOR }, { "raspberry", LAN_TIPO_COMPUTADOR },
  { "pc", LAN_TIPO_COMPUTADOR }, { "win", LAN_TIPO_COMPUTADOR },
  { "ubuntu", LAN_TIPO_COMPUTADOR }, { "debian", LAN_TIPO_COMPUTADOR },
  // tv
  { "tv", LAN_TIPO_TV }, { "bravia", LAN_TIPO_TV }, { "roku", LAN_TIPO_TV }, { "chromecast", LAN_TIPO_TV },
  { "firetv", LAN_TIPO_TV }, { "fire-tv", LAN_TIPO_TV }, { "appletv", LAN_TIPO_TV }, { "apple-tv", LAN_TIPO_TV },
  { "webos", LAN_TIPO_TV },
  // impressora
  { "print", LAN_TIPO_IMPRESSORA }, { "laserjet", LAN_TIPO_IMPRESSORA }, { "deskjet", LAN_TIPO_IMPRESSORA },
  { "officejet", LAN_TIPO_IMPRESSORA }, { "epson", LAN_TIPO_IMPRESSORA },
  // camera
  { "cam", LAN_TIPO_CAMERA }, { "ipc", LAN_TIPO_CAMERA }, { "dvr", LAN_TIPO_CAMERA }, { "nvr", LAN_TIPO_CAMERA },
  // videogame
  { "playstation", LAN_TIPO_CONSOLE }, { "ps4", LAN_TIPO_CONSOLE }, { "ps5", LAN_TIPO_CONSOLE },
  { "xbox", LAN_TIPO_CONSOLE }, { "nintendo", LAN_TIPO_CONSOLE },
  // caixa de som e assistentes
  { "echo", LAN_TIPO_ALTO_FALANTE }, { "alexa", LAN_TIPO_ALTO_FALANTE }, { "homepod", LAN_TIPO_ALTO_FALANTE },
  { "sonos", LAN_TIPO_ALTO_FALANTE }, { "google-home", LAN_TIPO_ALTO_FALANTE }, { "nest", LAN_TIPO_ALTO_FALANTE },
  // equipamento de rede
  { "repeater", LAN_TIPO_REDE }, { "repetidor", LAN_TIPO_REDE }, { "extender", LAN_TIPO_REDE },
  { "switch", LAN_TIPO_REDE }, { "mesh", LAN_TIPO_REDE }, { "access-point", LAN_TIPO_REDE },
};

// A marca (nome curto de ferramentas/oui_marcas.txt) e o palpite mais comum dela.
static const struct { const char* marca; tab5_lan_tipo_t tipo; } MARCAS[] = {
  { "Hikvision", LAN_TIPO_CAMERA }, { "Dahua", LAN_TIPO_CAMERA }, { "Reolink", LAN_TIPO_CAMERA },
  { "Ezviz", LAN_TIPO_CAMERA }, { "Axis", LAN_TIPO_CAMERA }, { "Hanwha", LAN_TIPO_CAMERA },
  { "Vivotek", LAN_TIPO_CAMERA }, { "Arlo", LAN_TIPO_CAMERA }, { "Wyze", LAN_TIPO_CAMERA },
  { "Ring", LAN_TIPO_CAMERA },
  { "Epson", LAN_TIPO_IMPRESSORA }, { "Canon", LAN_TIPO_IMPRESSORA }, { "Brother", LAN_TIPO_IMPRESSORA },
  { "Ricoh", LAN_TIPO_IMPRESSORA }, { "Xerox", LAN_TIPO_IMPRESSORA }, { "Kyocera", LAN_TIPO_IMPRESSORA },
  { "Roku", LAN_TIPO_TV }, { "TCL", LAN_TIPO_TV }, { "Hisense", LAN_TIPO_TV }, { "Vizio", LAN_TIPO_TV },
  { "LG", LAN_TIPO_TV }, { "Sony", LAN_TIPO_TV }, { "Panasonic", LAN_TIPO_TV }, { "Sharp", LAN_TIPO_TV },
  { "Toshiba", LAN_TIPO_TV }, { "Pioneer", LAN_TIPO_TV },
  { "Nintendo", LAN_TIPO_CONSOLE }, { "Sony PlayStation", LAN_TIPO_CONSOLE },
  { "Tuya", LAN_TIPO_CASA }, { "Shelly", LAN_TIPO_CASA }, { "Espressif", LAN_TIPO_CASA },
  { "Yeelight", LAN_TIPO_CASA }, { "Aqara", LAN_TIPO_CASA }, { "Philips", LAN_TIPO_CASA },
  { "Ecobee", LAN_TIPO_CASA }, { "Nordic", LAN_TIPO_CASA }, { "Silicon Labs", LAN_TIPO_CASA },
  { "Murata", LAN_TIPO_CASA }, { "Texas Instruments", LAN_TIPO_CASA }, { "Teltonika", LAN_TIPO_CASA },
  { "Amazon", LAN_TIPO_ALTO_FALANTE }, { "Google", LAN_TIPO_ALTO_FALANTE }, { "Nest", LAN_TIPO_ALTO_FALANTE },
  { "Sonos", LAN_TIPO_ALTO_FALANTE }, { "Bose", LAN_TIPO_ALTO_FALANTE }, { "JBL", LAN_TIPO_ALTO_FALANTE },
  { "Yamaha", LAN_TIPO_ALTO_FALANTE }, { "Onkyo", LAN_TIPO_ALTO_FALANTE },
  { "Apple", LAN_TIPO_CELULAR }, { "Samsung", LAN_TIPO_CELULAR }, { "Motorola", LAN_TIPO_CELULAR },
  { "Xiaomi", LAN_TIPO_CELULAR }, { "Huawei", LAN_TIPO_CELULAR }, { "Oppo", LAN_TIPO_CELULAR },
  { "Vivo", LAN_TIPO_CELULAR }, { "Realme", LAN_TIPO_CELULAR }, { "OnePlus", LAN_TIPO_CELULAR },
  { "Honor", LAN_TIPO_CELULAR }, { "Nokia", LAN_TIPO_CELULAR }, { "Garmin", LAN_TIPO_CELULAR },
  { "Fitbit", LAN_TIPO_CELULAR },
  { "Dell", LAN_TIPO_COMPUTADOR }, { "Lenovo", LAN_TIPO_COMPUTADOR }, { "Asus", LAN_TIPO_COMPUTADOR },
  { "Acer", LAN_TIPO_COMPUTADOR }, { "HP", LAN_TIPO_COMPUTADOR }, { "Intel", LAN_TIPO_COMPUTADOR },
  { "Microsoft", LAN_TIPO_COMPUTADOR }, { "Raspberry Pi", LAN_TIPO_COMPUTADOR },
  { "Realtek", LAN_TIPO_COMPUTADOR }, { "Liteon", LAN_TIPO_COMPUTADOR }, { "Foxconn", LAN_TIPO_COMPUTADOR },
  { "AzureWave", LAN_TIPO_COMPUTADOR }, { "Broadcom", LAN_TIPO_COMPUTADOR }, { "Qualcomm", LAN_TIPO_COMPUTADOR },
  { "MediaTek", LAN_TIPO_COMPUTADOR }, { "Nvidia", LAN_TIPO_COMPUTADOR }, { "AMD", LAN_TIPO_COMPUTADOR },
  { "VMware", LAN_TIPO_COMPUTADOR }, { "Synology", LAN_TIPO_COMPUTADOR }, { "QNAP", LAN_TIPO_COMPUTADOR },
  { "Western Digital", LAN_TIPO_COMPUTADOR }, { "Seagate", LAN_TIPO_COMPUTADOR },
  // roteador, repetidor e afins (o gateway ja foi tratado antes)
  { "TP-Link", LAN_TIPO_REDE }, { "Intelbras", LAN_TIPO_REDE }, { "Cisco", LAN_TIPO_REDE },
  { "Ubiquiti", LAN_TIPO_REDE }, { "MikroTik", LAN_TIPO_REDE }, { "Aruba", LAN_TIPO_REDE },
  { "D-Link", LAN_TIPO_REDE }, { "Netgear", LAN_TIPO_REDE }, { "Linksys", LAN_TIPO_REDE },
  { "Tenda", LAN_TIPO_REDE }, { "Mercusys", LAN_TIPO_REDE }, { "Fiberhome", LAN_TIPO_REDE },
  { "Arris", LAN_TIPO_REDE }, { "Technicolor", LAN_TIPO_REDE }, { "Sagemcom", LAN_TIPO_REDE },
  { "Askey", LAN_TIPO_REDE }, { "Mitrastar", LAN_TIPO_REDE }, { "Zyxel", LAN_TIPO_REDE },
  { "ZTE", LAN_TIPO_REDE }, { "Ruijie", LAN_TIPO_REDE }, { "H3C", LAN_TIPO_REDE },
  { "Extreme", LAN_TIPO_REDE }, { "Juniper", LAN_TIPO_REDE }, { "Fortinet", LAN_TIPO_REDE },
  { "Sercomm", LAN_TIPO_REDE }, { "Ubee", LAN_TIPO_REDE }, { "Cambium", LAN_TIPO_REDE },
  { "Eero", LAN_TIPO_REDE }, { "Belkin", LAN_TIPO_REDE }, { "Multilaser", LAN_TIPO_REDE },
  { "Positivo", LAN_TIPO_REDE }, { "Cianet", LAN_TIPO_REDE }, { "Datacom", LAN_TIPO_REDE },
  { "Greatek", LAN_TIPO_REDE }, { "Moxa", LAN_TIPO_REDE }, { "Lantronix", LAN_TIPO_REDE },
};

// 'nome' tem 'palavra'? Palavra longa vale como pedaco do nome ("iphone" em
// "iPhone-da-Ana"). Palavra curta (ate 4 letras: "tv", "cam", "win") so vale
// inteira, separada por tracos, pontos ou espacos: senao "Camila" seria camera.
static bool tem_palavra(const char* nome, const char* palavra)
{
  const size_t len = strlen(palavra);
  if (len > 4) { return strcasestr(nome, palavra) != nullptr; }
  const char* p = nome;
  while (*p) {
    while (*p && !isalnum((unsigned char)*p)) { ++p; }
    const char* ini = p;
    while (isalnum((unsigned char)*p)) { ++p; }
    if ((size_t)(p - ini) == len && strncasecmp(ini, palavra, len) == 0) { return true; }
  }
  return false;
}

// ---------------------------------------------------------------------------
// AS REGRAS (fase 2) - uma TABELA DE DADOS, na ordem de forca: a primeira que bate
// ganha. Uma regra bate quando TODAS as condicoes que ela preenche valem
// (condicao vazia nao conta):
//   servicos       um dos servicos mDNS (LAN_S_*)
//   upnp           um dos tipos UPnP (LAN_U_*)
//   portas_todas   todas estas portas abertas ("5000 E 445")
//   portas_alguma  uma destas portas aberta
//   textos         o 'detalhe' (SSDP, mDNS, banner) tem uma destas palavras, no
//                  comeco de uma palavra, sem diferenciar maiusculas
//   marcas         o fabricante e um destes (com marca_nao: nenhum destes e nao
//                  e vazio nem "MAC privado")
// Portas precisam de LAN_F_PORTAS (so a acao PORTAS preenche).
// ---------------------------------------------------------------------------
// O bit de cada porta e achado pela posicao dela em TAB5_LAN_PORTAS (tab5_lan.hpp).
template <uint16_t PORTA>
static constexpr uint32_t porta_bit()
{
  static_assert(tab5_lan_bit_porta(PORTA) != 0, "porta fora de TAB5_LAN_PORTAS");
  return tab5_lan_bit_porta(PORTA);
}
static constexpr uint32_t P_22 = porta_bit<22>();
static constexpr uint32_t P_53 = porta_bit<53>();
static constexpr uint32_t P_80 = porta_bit<80>();
static constexpr uint32_t P_443 = porta_bit<443>();
static constexpr uint32_t P_445 = porta_bit<445>();
static constexpr uint32_t P_515 = porta_bit<515>();
static constexpr uint32_t P_554 = porta_bit<554>();
static constexpr uint32_t P_631 = porta_bit<631>();
static constexpr uint32_t P_1883 = porta_bit<1883>();
static constexpr uint32_t P_3389 = porta_bit<3389>();
static constexpr uint32_t P_5000 = porta_bit<5000>();
static constexpr uint32_t P_6668 = porta_bit<6668>();
static constexpr uint32_t P_8000 = porta_bit<8000>();
static constexpr uint32_t P_8008 = porta_bit<8008>();
static constexpr uint32_t P_8009 = porta_bit<8009>();
static constexpr uint32_t P_9100 = porta_bit<9100>();
static constexpr uint32_t P_34567 = porta_bit<34567>();
static constexpr uint32_t P_37777 = porta_bit<37777>();
static constexpr uint32_t P_62078 = porta_bit<62078>();

#define TEXTOS_MAX 6
#define MARCAS_MAX 5
typedef struct {
  uint16_t        servicos;
  uint8_t         upnp;
  uint32_t        portas_todas;
  uint32_t        portas_alguma;
  const char*     textos[TEXTOS_MAX];   // terminada por nullptr (ou cheia)
  const char*     marcas[MARCAS_MAX];
  bool            marca_nao;
  tab5_lan_tipo_t tipo;
} regra_t;

static const regra_t REGRAS[] = {
  //  servicos                          upnp            todas  alguma                  textos                                                marcas                                          nao  tipo
  /*  1 */ { LAN_S_IPP | LAN_S_PRINTER, 0, 0, 0, { }, { }, false, LAN_TIPO_IMPRESSORA },
  /*  2 */ { LAN_S_AIRPLAY, 0, 0, 0, { "AppleTV" }, { }, false, LAN_TIPO_TV },
  /*  3 */ { LAN_S_AIRPLAY | LAN_S_RAOP, 0, 0, 0, { "AudioAccessory", "HomePod" }, { }, false, LAN_TIPO_ALTO_FALANTE },
  /*  4 */ { LAN_S_COMPANION, 0, 0, 0, { "iPhone", "iPad" }, { }, false, LAN_TIPO_CELULAR },
  /*  5 */ { LAN_S_COMPANION | LAN_S_AIRPLAY, 0, 0, 0, { "Mac" }, { }, false, LAN_TIPO_COMPUTADOR },
  /*  6 */ { LAN_S_GOOGLECAST, 0, 0, 0, { "Google Home", "Nest", "Speaker", "Audio" }, { }, false, LAN_TIPO_ALTO_FALANTE },
  /*  7 */ { LAN_S_GOOGLECAST, 0, 0, 0, { }, { }, false, LAN_TIPO_TV },
  /*  8 */ { LAN_S_AMZN, 0, 0, 0, { "AFT" }, { }, false, LAN_TIPO_TV },
  /*  9 */ { LAN_S_AMZN, 0, 0, 0, { }, { }, false, LAN_TIPO_ALTO_FALANTE },
  /* 10 */ { 0, LAN_U_ZONEPLAYER, 0, 0, { }, { }, false, LAN_TIPO_ALTO_FALANTE },
  /* 11 */ { LAN_S_AIRPLAY, 0, 0, 0, { }, { "Apple" }, true, LAN_TIPO_TV },
  /* 12 */ { LAN_S_RAOP | LAN_S_SPOTIFY, 0, 0, 0, { }, { }, false, LAN_TIPO_ALTO_FALANTE },
  /* 13 */ { LAN_S_HAP | LAN_S_MATTER, 0, 0, 0, { }, { }, false, LAN_TIPO_CASA },
  /* 14 */ { 0, LAN_U_SERVER, 0, P_445 | P_5000, { }, { "Synology", "QNAP", "WD", "Western Digital", "Seagate" }, false, LAN_TIPO_NAS },
  /* 15 */ { 0, 0, P_5000 | P_445, 0, { }, { }, false, LAN_TIPO_NAS },
  /* 16 */ { 0, 0, 0, P_9100 | P_631 | P_515, { }, { }, false, LAN_TIPO_IMPRESSORA },
  /* 17 */ { 0, 0, 0, P_554 | P_37777 | P_34567, { }, { }, false, LAN_TIPO_CAMERA },
  /* 18 */ { 0, 0, 0, P_80 | P_8000, { "camera", "IPC", "NVR", "DVR", "Mibo", "WEB SERVICE" }, { }, false, LAN_TIPO_CAMERA },
  /* 19 */ { 0, LAN_U_RENDERER | LAN_U_DIAL, 0, P_8008 | P_8009, { }, { }, false, LAN_TIPO_TV },
  /* 20 */ { 0, 0, 0, P_62078, { }, { }, false, LAN_TIPO_CELULAR },
  /* 21 */ { 0, 0, 0, P_6668, { }, { }, false, LAN_TIPO_CASA },
  /* 22 */ { 0, LAN_U_IGD | LAN_U_AP, 0, 0, { }, { }, false, LAN_TIPO_REDE },
  /* 23 */ { 0, 0, P_53, P_80 | P_443, { "Twibi", "mesh", "roteador", "AP" }, { }, false, LAN_TIPO_REDE },
  /* 24 */ { LAN_S_SMB | LAN_S_WORKSTATION | LAN_S_SSH, 0, 0, P_3389 | P_445 | P_22, { }, { }, false, LAN_TIPO_COMPUTADOR },
  /* 25 */ { 0, 0, 0, P_1883, { }, { }, false, LAN_TIPO_CASA },   // fraca: por ultimo
};

// 'texto' tem 'palavra' no comeco de uma palavra (sem diferenciar maiusculas)?
// "AFT" acha "AFTMM" (Fire TV), mas "Mac" nao acha "Pacman".
static bool texto_tem(const char* texto, const char* palavra)
{
  const size_t len = strlen(palavra);
  for (const char* p = texto; *p; ++p) {
    if (p != texto && isalnum((unsigned char)p[-1])) { continue; }
    if (strncasecmp(p, palavra, len) == 0) { return true; }
  }
  return false;
}

// O aparelho 'a' satisfaz TODAS as condicoes preenchidas da regra 'r'?
static bool regra_bate(const regra_t& r, const tab5_lan_aparelho_t& a)
{
  if (r.servicos && !(a.servicos & r.servicos)) { return false; }
  if (r.upnp && !(a.upnp & r.upnp)) { return false; }
  if (r.portas_todas || r.portas_alguma) {
    if (!(a.flags & LAN_F_PORTAS)) { return false; }
    if ((a.portas & r.portas_todas) != r.portas_todas) { return false; }
    if (r.portas_alguma && !(a.portas & r.portas_alguma)) { return false; }
  }
  if (r.textos[0]) {
    bool achou = false;
    for (int i = 0; i < TEXTOS_MAX && r.textos[i] && !achou; ++i) { achou = texto_tem(a.detalhe, r.textos[i]); }
    if (!achou) { return false; }
  }
  if (r.marcas[0]) {
    bool achou = false;
    for (int i = 0; i < MARCAS_MAX && r.marcas[i] && !achou; ++i) { achou = !strcmp(a.fabricante, r.marcas[i]); }
    if (r.marca_nao) {
      // "nao e Apple" so vale com marca conhecida (e MAC privado pode ser um iPhone).
      if (achou || !a.fabricante[0] || !strcmp(a.fabricante, "MAC privado")) { return false; }
    } else if (!achou) {
      return false;
    }
  }
  return true;
}

void lan_inferir_tipo(tab5_lan_aparelho_t* a)
{
  if (a->flags & LAN_F_GATEWAY) { a->tipo = LAN_TIPO_ROTEADOR; return; }
  if (a->flags & LAN_F_ESTE)    { a->tipo = LAN_TIPO_ESTE; return; }
  if (a->nome[0]) {
    for (const palavra_t& p : PALAVRAS) {
      if (tem_palavra(a->nome, p.palavra)) { a->tipo = p.tipo; return; }
    }
  }
  for (const regra_t& r : REGRAS) {
    if (regra_bate(r, *a)) { a->tipo = r.tipo; return; }
  }
  if (a->fabricante[0]) {
    for (const auto& m : MARCAS) {
      if (!strcmp(a->fabricante, m.marca)) { a->tipo = m.tipo; return; }
    }
  }
  a->tipo = (a->flags & LAN_F_MAC_PRIVADO) ? LAN_TIPO_CELULAR : LAN_TIPO_DESCONHECIDO;
}

// ---------------------------------------------------------------------------
// OS NOMES DOS TIPOS
// ---------------------------------------------------------------------------
// O identificador estavel (relatorio e Berry) e o texto da tela (traduzido).
static const char* const IDS[LAN_TIPO_N] = {
  "desconhecido", "roteador", "este", "rede", "celular", "computador", "tv",
  "impressora", "camera", "casa", "console", "alto-falante", "nas",
};
static const char* const NOMES[LAN_TIPO_N] = {
  N_("desconhecido"), N_("roteador"), N_("este aparelho"), N_("equip. de rede"), N_("celular"), N_("computador"),
  N_("TV"), N_("impressora"), N_("câmera"), N_("casa inteligente"), N_("videogame"), N_("caixa de som"),
  N_("armazenamento"),
};

const char* tab5_lan_tipo_id(tab5_lan_tipo_t t) { return (unsigned)t < LAN_TIPO_N ? IDS[t] : IDS[0]; }
const char* tab5_lan_tipo_nome(tab5_lan_tipo_t t) { return tr((unsigned)t < LAN_TIPO_N ? NOMES[t] : NOMES[0]); }
