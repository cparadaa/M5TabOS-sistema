// ANALISE DA REDE - o servico que olha a rede em que o Tab5 esta conectado e
// mostra: o resumo (IP, gateway, DNS, ponto de acesso), as redes em volta, os
// aparelhos (IP, MAC, fabricante, nome, tipo) e guarda o relatorio no cartao.
// Desenho e decisoes: docs/REDE_ANALISE.md.
//
// TRES ACOES, UMA POR VEZ (a mesma parte de fundo "Rede", tab5_lan_modo_t):
//   - ANALISE   a de sempre: resumo, redes, aparelhos, nomes, servicos (SSDP e
//               mDNS), IP publico, comparacao com a anterior e salvar;
//   - PORTAS    botao separado e devagar: tenta 24 portas TCP de cada aparelho;
//   - QUALIDADE botao separado: ping, DNS, traceroute e velocidade.
// PORTAS e QUALIDADE so valem sobre uma ANALISE pronta DESTA rede (tem_analise)
// e regravam o relatorio sem girar para o "_anterior". Uma ANALISE nova zera as
// portas e a qualidade.
//
// QUEM USA E SO INTERFACE. O console ('lan'), o app Rede, a pagina /rede/ e o
// Berry pedem a analise e mostram o resultado; ninguem abre socket nem mexe no
// cartao por conta propria.
//
// O QUE O SISTEMA GARANTE (o servico roda como parte de fundo, nome "Rede"):
//   - so analisa quando alguem PEDE (nada de varredura sozinha);
//   - termina sozinho (~30 s numa rede /24) e o resultado fica na PSRAM, mesmo
//     depois de a parte de fundo sair;
//   - o X da central de avisos cancela; uma analise cancelada nao salva;
//   - so analisa a rede em que o aparelho ja esta: nao entra em outra.
//
// TAREFAS: tudo daqui pode ser chamado de qualquer tarefa. As funcoes que
// falam com o cartao (relatorios, apagar) bloqueiam: nunca da tarefa de
// interface.
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "tab5_wifi.hpp"   // tab5_wifi_vizinha_t
#include "tab5_rede.hpp"   // tab5_rede_ping_t

#define TAB5_LAN_APARELHOS_MAX 254
#define TAB5_LAN_NOME          48    // 47 bytes de nome + '\0'
#define TAB5_LAN_FABRICANTE    24
#define TAB5_LAN_ID            13    // MAC em hex (12) + '\0'

// Fase 2
#define TAB5_LAN_N_PORTAS      24    // as portas fixas de TAB5_LAN_PORTAS[]
#define TAB5_LAN_DETALHE       40    // 39 bytes de detalhe + '\0'
#define TAB5_LAN_SUMIDOS_MAX   32    // quantos aparelhos sumidos o servico guarda
#define TAB5_LAN_SALTOS_MAX    12    // saltos do traceroute guardados

// ---- as portas verificadas (acao PORTAS) -------------------------------------
// As 24 portas, fixas: o bit i de tab5_lan_aparelho_t.portas e a porta
// TAB5_LAN_PORTAS[i] (bit ligado = aberta).
inline constexpr uint16_t TAB5_LAN_PORTAS[TAB5_LAN_N_PORTAS] = {
  22, 23, 53, 80, 139, 443, 445, 515, 554, 631, 1883, 3389,
  5000, 6668, 7000, 8000, 8008, 8009, 8080, 8443, 9100, 34567, 37777, 62078,
};
// O bit de 'porta' em tab5_lan_aparelho_t.portas, achado pela posicao dela em
// TAB5_LAN_PORTAS. Em constante, porta fora da tabela nao compila.
constexpr uint32_t tab5_lan_bit_porta(uint16_t porta)
{
  for (int i = 0; i < TAB5_LAN_N_PORTAS; ++i) {
    if (TAB5_LAN_PORTAS[i] == porta) { return 1u << i; }
  }
  return 0;
}
// O nome curto do servico da porta i ("ssh", "telnet", "http"...); "" se i for
// invalido. Texto fixo, nao traduzido.
const char* tab5_lan_porta_nome(int i);

// ---- servicos mDNS (etapa servicos) --------------------------------------------
// Bits de tab5_lan_aparelho_t.servicos: o aparelho respondeu ao PTR de
// _<nome>._tcp.local. A ordem dos bits e a da lista do desenho.
#define LAN_S_GOOGLECAST  (1u << 0)    // _googlecast
#define LAN_S_AIRPLAY     (1u << 1)    // _airplay
#define LAN_S_RAOP        (1u << 2)    // _raop
#define LAN_S_IPP         (1u << 3)    // _ipp
#define LAN_S_PRINTER     (1u << 4)    // _printer
#define LAN_S_HAP         (1u << 5)    // _hap
#define LAN_S_MATTER      (1u << 6)    // _matter
#define LAN_S_SPOTIFY     (1u << 7)    // _spotify-connect
#define LAN_S_SMB         (1u << 8)    // _smb
#define LAN_S_COMPANION   (1u << 9)    // _companion-link
#define LAN_S_AMZN        (1u << 10)   // _amzn-wplay
#define LAN_S_WORKSTATION (1u << 11)   // _workstation
#define LAN_S_SSH         (1u << 12)   // _ssh
#define LAN_S_N           13           // quantos bits (0..12)
// O id estavel do bit 'bit' (0..LAN_S_N-1): o nome do servico sem o "_" e sem o
// "._tcp" ("googlecast", "airplay", "spotify-connect"...); "" se invalido.
const char* tab5_lan_servico_id(int bit);

// ---- tipos UPnP (SSDP + XML do aparelho) -------------------------------------
// Bits de tab5_lan_aparelho_t.upnp, tirados do deviceType do XML.
#define LAN_U_IGD         (1u << 0)    // InternetGatewayDevice (o roteador)
#define LAN_U_AP          (1u << 1)    // WLANAccessPointDevice
#define LAN_U_RENDERER    (1u << 2)    // MediaRenderer
#define LAN_U_SERVER      (1u << 3)    // MediaServer
#define LAN_U_DIAL        (1u << 4)    // dial (Smart TV, Chromecast)
#define LAN_U_ZONEPLAYER  (1u << 5)    // ZonePlayer (Sonos)
#define LAN_U_CAMERA      (1u << 6)    // camera / NVR
#define LAN_U_PRINTER     (1u << 7)    // impressora
#define LAN_U_N           8
// O id estavel do bit: "igd", "ap", "renderer", "server", "dial", "zoneplayer",
// "camera", "printer"; "" se invalido.
const char* tab5_lan_upnp_id(int bit);

// ---- o estado da analise ---------------------------------------------------
typedef enum {
  LAN_PARADA = 0,    // nunca analisou neste boot
  LAN_ANALISANDO,
  LAN_PRONTA,        // terminou; o resultado esta na memoria
  LAN_CANCELADA,     // o usuario parou; o que achou ate ali fica na memoria
  LAN_ERRO,          // parou sozinha; o motivo esta em 'erro'
} tab5_lan_fase_t;

// A etapa em que a analise esta (so tem sentido em LAN_ANALISANDO).
typedef enum {
  LAN_E_NENHUMA = 0,
  LAN_E_RESUMO,
  LAN_E_REDES,       // redes em volta
  LAN_E_APARELHOS,
  LAN_E_NOMES,
  LAN_E_IP_PUBLICO,
  LAN_E_SALVANDO,
  // Fase 2 (no fim: os numeros antigos nao mudam)
  LAN_E_SERVICOS,    // SSDP e mDNS multicast (ANALISE)
  LAN_E_PORTAS,      // verificando portas (PORTAS)
  LAN_E_PING,        // ping do gateway e da internet (QUALIDADE)
  LAN_E_DNS,         // tempo de resposta do DNS (QUALIDADE)
  LAN_E_TRACEROUTE,  // caminho ate a internet (QUALIDADE)
  LAN_E_VELOCIDADE,  // download de teste (QUALIDADE)
} tab5_lan_etapa_t;

// O que o servico esta fazendo (ou fez por ultimo). So uma acao por vez.
typedef enum {
  LAN_M_ANALISE = 0,
  LAN_M_PORTAS,
  LAN_M_QUALIDADE,
} tab5_lan_modo_t;

// O identificador estavel da etapa para scripts e web ("resumo", "redes",
// "aparelhos", "nomes", "servicos", "ip_publico", "salvando", "portas", "ping",
// "dns", "traceroute", "velocidade"); "" para LAN_E_NENHUMA.
const char* tab5_lan_etapa_id(tab5_lan_etapa_t e);

// 'fase' vale para a ACAO de 'modo': LAN_ANALISANDO tambem quer dizer "verificando
// portas" ou "testando a qualidade". Uma acao que falha ou e cancelada NAO apaga
// a analise: quem decide se ha o que mostrar e 'tem_analise', nao a fase.
typedef struct {
  bool            ativo;          // a parte de fundo esta numa vaga
  tab5_lan_fase_t fase;
  tab5_lan_modo_t modo;           // a acao atual (ou a ultima)
  uint8_t         pct;            // 0 a 100
  tab5_lan_etapa_t etapa_id;      // o que faz agora, estavel (para quem decide por ela)
  char            etapa[24];      // o mesmo, em texto traduzido para a tela
  char            erro[64];       // por que a ACAO parou com erro (fase LAN_ERRO)
  char            recusa[64];     // por que o ULTIMO PEDIDO foi recusado (a funcao devolveu false);
                                  // nao mexe na acao em andamento e se apaga quando outra comeca
  uint32_t        quando;         // epoch UTC do inicio da ANALISE; 0 = relogio sem acerto
  uint32_t        duracao_ms;     // da ACAO atual: do inicio ao fim (ou ate agora); 0 = nao mediu
  int             n_aparelhos;
  int             n_vizinhas;
  bool            parcial;        // rede maior que /24: so o /24 do aparelho foi varrido
  bool            isolamento;     // so o gateway respondeu: a rede pode isolar os clientes
  bool            salvo;          // o relatorio foi para o cartao
  // Fase 2
  bool            tem_analise;    // ha uma ANALISE pronta desta rede na memoria (liga PORTAS e QUALIDADE)
  bool            tem_anterior;   // a ANALISE achou um relatorio anterior desta rede para comparar
  int             n_novos;        // aparelhos novos (LAN_F_NOVO) desde a anterior
  int             n_sumidos;      // sumiram desde a anterior (tab5_lan_sumidos lista ate TAB5_LAN_SUMIDOS_MAX)
  int             n_mudou_ip;     // mesmo MAC, outro IP (LAN_F_MUDOU_IP)
  uint32_t        portas_quando;  // epoch UTC da ultima verificacao de portas completa; 0 = nao fez; 1 = fez, sem relogio acertado
  bool            tem_qualidade;  // o teste de qualidade desta analise foi feito (tab5_lan_qualidade)
} tab5_lan_estado_t;

// ---- o resumo --------------------------------------------------------------
typedef struct {
  char    ssid[33];
  uint8_t bssid[6];                       // zeros = ainda sem leitura do ponto de acesso
  uint8_t canal, canal2;
  int8_t  rssi;
  char    autenticacao[16];
  char    padrao[12];
  char    pais[3];
  char    ip[16], mascara[16], gateway[16];
  char    dns[2][46];
  uint8_t mac[6];                         // o do proprio Tab5
  int     prefixo;                        // 24 para 255.255.255.0
  char    ip_publico[16];                 // "" = nao descobriu
} tab5_lan_resumo_t;

// ---- um aparelho -----------------------------------------------------------
typedef enum {
  LAN_TIPO_DESCONHECIDO = 0,
  LAN_TIPO_ROTEADOR,       // o gateway
  LAN_TIPO_ESTE,           // o proprio Tab5
  LAN_TIPO_REDE,           // repetidor, ponto de acesso, switch
  LAN_TIPO_CELULAR,
  LAN_TIPO_COMPUTADOR,
  LAN_TIPO_TV,
  LAN_TIPO_IMPRESSORA,
  LAN_TIPO_CAMERA,
  LAN_TIPO_CASA,           // casa inteligente (tomada, lampada, sensor)
  LAN_TIPO_CONSOLE,        // videogame
  LAN_TIPO_ALTO_FALANTE,   // caixa de som e assistentes
  LAN_TIPO_NAS,            // armazenamento em rede (id "nas")
  LAN_TIPO_N
} tab5_lan_tipo_t;

#define LAN_F_GATEWAY      0x01   // e o gateway da rede
#define LAN_F_ESTE         0x02   // e o proprio Tab5
#define LAN_F_MAC_PRIVADO  0x04   // MAC aleatorio (bit "administrado localmente"): celular com privacidade
#define LAN_F_PORTAS       0x08   // as portas deste aparelho foram verificadas ('portas' vale; 0 = nenhuma aberta)
#define LAN_F_NOVO         0x10   // nao estava na analise anterior (so com tem_anterior)
#define LAN_F_MUDOU_IP     0x20   // mesmo MAC da anterior, mas outro IP ('ip_antes')
#define LAN_F_SSDP         0x40   // respondeu ao M-SEARCH do SSDP

typedef struct {
  char            ip[16];
  uint8_t         mac[6];
  char            fabricante[TAB5_LAN_FABRICANTE];   // "" = nao conhecido
  char            nome[TAB5_LAN_NOME];               // "" = nao disse
  char            fonte;                             // do nome: 'm' mDNS, 'n' NetBIOS, 'd' DNS, 'h' o proprio Tab5, 'u' UPnP (friendlyName); 0 = sem nome
  tab5_lan_tipo_t tipo;
  uint8_t         flags;                             // LAN_F_*
  // Fase 2
  uint32_t        portas;                            // bit i = porta TAB5_LAN_PORTAS[i] aberta; so vale com LAN_F_PORTAS
  uint16_t        servicos;                          // LAN_S_*: servicos mDNS que respondeu
  uint8_t         upnp;                              // LAN_U_*: tipos UPnP do XML
  char            detalhe[TAB5_LAN_DETALHE];         // "fabricante modelo" (UPnP/mDNS) ou Server/title do banner; "" = nada
  char            ip_antes[16];                      // o IP da analise anterior; so vale com LAN_F_MUDOU_IP
} tab5_lan_aparelho_t;

// O nome do tipo para a tela (traduzido) e o identificador estavel dos
// relatorios ("celular", "roteador"...).
const char* tab5_lan_tipo_nome(tab5_lan_tipo_t t);
const char* tab5_lan_tipo_id(tab5_lan_tipo_t t);

// ---- pedir e parar ---------------------------------------------------------
// Pede a analise (nao bloqueia). false = nao pediu (sem Wi-Fi, pouca memoria ou
// sem vaga); o motivo vai para 'erro' do estado. Se ja analisa, devolve true.
bool tab5_lan_analisar(void);
// Cancela a acao que roda, seja qual for (nao bloqueia): a parte de fundo sai em
// milissegundos.
void tab5_lan_parar(void);
// Pede a verificacao de portas (nao bloqueia). So com uma ANALISE pronta desta
// rede na memoria (estado.tem_analise), nenhuma acao rodando e 60 s desde a
// ultima verificacao de portas. false = nao pediu; o motivo vai para 'erro'.
// Abre conexoes em 24 portas de cada aparelho (~1 min) e pode disparar alarme
// em rede de empresa: a INTERFACE mostra o aviso e pede confirmacao antes.
bool tab5_lan_verificar_portas(void);
// Pede o teste de qualidade (ping, DNS, traceroute, velocidade; ~30 s e ate 20 MB
// de download). Mesmas exigencias de tab5_lan_verificar_portas, menos os 60 s.
bool tab5_lan_testar_qualidade(void);

// ---- ler o resultado (copias, sob a trava) ----------------------------------
void     tab5_lan_estado(tab5_lan_estado_t* out);
uint32_t tab5_lan_versao(void);    // muda a cada passo: quem mostra redesenha quando muda
// false = ainda nao ha analise.
bool     tab5_lan_resumo(tab5_lan_resumo_t* out);
// Copia ate 'max' aparelhos, em ordem de IP. Devolve quantos.
int      tab5_lan_aparelhos(tab5_lan_aparelho_t* dest, int max);
int      tab5_lan_vizinhas(tab5_wifi_vizinha_t* dest, int max);

// ---- qualidade (acao QUALIDADE) -------------------------------------------------
typedef struct {
  char ip[16];    // quem respondeu ("" = ninguem)
  int  ms;        // tempo; -1 = sem resposta
} tab5_lan_salto_t;

typedef struct {
  uint32_t         quando;        // epoch UTC; 0 = relogio sem acerto
  tab5_rede_ping_t ping_gw;       // 20 pings no gateway
  tab5_rede_ping_t ping_inet;     // 20 pings na internet
  char             inet_alvo[16]; // "1.1.1.1" ou, se perdeu tudo, "8.8.8.8"
  int              dns_ms;        // mediana de 3 nomes perguntados ao DNS da rede; -1 = falhou
  int              dns_max_ms;    // o maior dos tres; -1 = falhou
  int              n_saltos;      // saltos do traceroute (ate TAB5_LAN_SALTOS_MAX)
  tab5_lan_salto_t saltos[TAB5_LAN_SALTOS_MAX];
  bool             chegou;        // o traceroute chegou ao alvo
  uint32_t         down_kbps;     // velocidade de download (sem o 1o segundo); 0 = nao mediu
  uint32_t         down_bytes;    // bytes contados na medida
  uint32_t         down_ms;       // tempo da medida
  char             erro_vel[48];  // por que a velocidade falhou; "" = nao falhou
} tab5_lan_qualidade_t;
// O ultimo teste desta analise. false = ainda nao ha (estado.tem_qualidade).
bool tab5_lan_qualidade(tab5_lan_qualidade_t* out);

// ---- historico (comparacao com a analise anterior) ------------------------------
typedef struct {
  char            ip[16];
  uint8_t         mac[6];
  char            nome[TAB5_LAN_NOME];
  tab5_lan_tipo_t tipo;
} tab5_lan_sumido_t;
// Os aparelhos que estavam na anterior e nao apareceram agora (sem o Tab5). Copia
// ate 'max'; devolve quantos (no maximo TAB5_LAN_SUMIDOS_MAX, mesmo que n_sumidos
// do estado seja maior).
int tab5_lan_sumidos(tab5_lan_sumido_t* dest, int max);

// ---- relatorio -------------------------------------------------------------
// O relatorio da analise que esta na memoria, em JSON, aos pedacos: 'saida'
// recebe cada trecho (um aparelho por linha) e devolve false para parar. Serve
// ao cartao, a web e ao console. false = nao ha analise, ou a saida mandou parar.
typedef bool (*tab5_lan_saida_t)(const char* trecho, size_t n, void* ctx);
bool tab5_lan_relatorio(tab5_lan_saida_t saida, void* ctx);

// O que o cartao guarda (/sdcard/apps/Rede/indice.tsv). BLOQUEIA (cartao).
#define TAB5_LAN_ARQUIVOS_MAX 16
typedef struct {
  char     id[TAB5_LAN_ID];   // MAC do gateway em hex (ou o BSSID)
  char     ssid[33];
  uint32_t quando;            // epoch UTC; 0 = sem hora
  int      n;                 // aparelhos
  int      novos;             // aparelhos novos naquela analise; -1 = o indice nao diz (formato antigo)
  int      sumidos;           // idem, sumidos
} tab5_lan_arquivo_t;
int  tab5_lan_arquivos(tab5_lan_arquivo_t* out, int max);
// O mesmo indice, da MEMORIA (lido na ultima vez que um relatorio foi salvo ou
// apagado). NAO bloqueia: pode ser chamado da interface. -1 = ainda nao leu.
int  tab5_lan_arquivos_memoria(tab5_lan_arquivo_t* dest, int max);
// Apaga o relatorio (e o anterior) de 'id'; nullptr = todos. BLOQUEIA (cartao).
// false = nao apagou (cartao emprestado ao computador, ou nao existe).
bool tab5_lan_apagar(const char* id);

// ---- fabricante pelo MAC (tab5_lan_oui.cpp) --------------------------------
// Escreve o nome da marca em 'out' ("MAC privado" para endereco aleatorio, ""
// quando a marca nao esta na tabela). Devolve true se achou uma marca.
bool tab5_lan_fabricante(const uint8_t mac[6], char* out, size_t n);
