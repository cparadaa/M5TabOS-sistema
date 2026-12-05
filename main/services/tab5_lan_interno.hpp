// O que os arquivos da analise de rede compartilham: o estado e as funcoes que
// cruzam arquivos. So para eles: quem usa o servico inclui tab5_lan.hpp.
//
// O servico foi partido por assunto:
//   tab5_lan.cpp            estado, pedidos, as etapas e a parte de fundo
//   tab5_lan_nomes.cpp      nomes (mDNS, NetBIOS, DNS) e o IP publico, por UDP
//   tab5_lan_dns.cpp        o parser DNS compartilhado (nomes e servicos); ver tab5_lan_dns.hpp
//   tab5_lan_servicos.cpp   etapa servicos: SSDP + XML UPnP e mDNS multicast
//   tab5_lan_portas.cpp     acao PORTAS: TCP connect nas 24 portas e o banner HTTP
//   tab5_lan_http.cpp       o mini-HTTP (GET por IP, sem TLS) do banner e do XML do SSDP
//   tab5_lan_qualidade.cpp  acao QUALIDADE: ping, DNS, traceroute, velocidade (e o IP publico por HTTPS)
//   tab5_lan_historico.cpp  a comparacao com a analise anterior e o aviso de aparelho novo
//   tab5_lan_tipo.cpp       o tipo do aparelho (regras e heuristica)
//   tab5_lan_relatorio.cpp  o relatorio em JSON, o cartao e o indice
//   tab5_lan_oui.cpp        o fabricante pelo MAC (tabela em tab5_lan_oui_dados.cpp)
//
// Os .cpp (menos o dos dados do OUI, que e so const) estao no linker.lf
// (m5tabos_extram_bss): ao criar um arquivo novo, acrescente a linha dele la.
#pragma once

#include "tab5_lan.hpp"
#include "tab5_mutex.hpp"
#include "fundo.h"

#include <atomic>

// O nome da parte de fundo, o dos recursos e o da pasta no cartao.
#define LAN_NOME  "Rede"
#define LAN_PASTA "Rede"

// Tudo o que a analise produz (PSRAM, ~30 KB). A trava protege tudo daqui.
typedef struct {
  tab5_lan_estado_t    est;
  tab5_lan_resumo_t    resumo;
  bool                 tem_resumo;
  int                  n_aparelhos;
  tab5_lan_aparelho_t  aparelhos[TAB5_LAN_APARELHOS_MAX];
  int                  n_vizinhas;
  tab5_wifi_vizinha_t  vizinhas[TAB5_WIFI_MAX_VIZINHAS];

  // ---- fase 2 ----
  // Uma ANALISE terminou bem e o resultado esta aqui (copiado para est.tem_analise
  // em tab5_lan_estado). E o que PORTAS e QUALIDADE exigem; uma ANALISE nova
  // volta a false ate terminar. Escreve so tab5_lan.cpp.
  bool                 tem_analise;
  bool                 tem_qualidade;      // 'qualidade' vale (copiado para est.tem_qualidade)
  tab5_lan_qualidade_t qualidade;          // escreve lan_qualidade_executar, sob a trava
  tab5_lan_sumido_t    sumidos[TAB5_LAN_SUMIDOS_MAX];
  int                  n_sumidos_lista;    // quantos de 'sumidos' valem (<= TAB5_LAN_SUMIDOS_MAX; est.n_sumidos e o total real)
  uint32_t             duracao_analise_ms; // quanto a ANALISE levou (vai para o JSON; est.duracao_ms e o da acao atual)
  int64_t              ultimo_portas_us;   // esp_timer do FIM da ultima verificacao de portas; 0 = nunca (limite de 60 s)
  tab5_lan_arquivo_t   arquivos[TAB5_LAN_ARQUIVOS_MAX];   // o indice.tsv lido no salvar (e no apagar)
  int                  n_arquivos;
  bool                 arquivos_lidos;     // false = tab5_lan_arquivos_memoria devolve -1
} lan_dados_t;

extern Trava                 g_lan_trava;
extern lan_dados_t           g_lan;
extern std::atomic<uint32_t> g_lan_versao;

// ---- tab5_lan.cpp ----------------------------------------------------------
// A rede segue a mesma (conectado, mesmo gateway do inicio da analise)?
bool lan_rede_ok(void);
// O que as etapas usam para falar com o estado e com a pastilha do fundo (so a
// tarefa do fundo chama; nao segure a trava ao chamar):
//   lan_progresso: barra (0-100) e etapa, no estado e na pastilha; conta como atividade.
void lan_progresso(int pct, tab5_lan_etapa_t etapa);
//   lan_falha: grava 'texto' em est.erro e devolve false (para `return lan_falha(...)`).
bool lan_falha(const char* texto);
//   lan_pode_seguir: false = pare (cancelado, ou a rede mudou, ou, com
//   'com_memoria', falta memoria); nos dois ultimos o erro ja foi posto.
bool lan_pode_seguir(bool com_memoria);

// ---- tab5_lan_nomes.cpp ----------------------------------------------------
// Etapa "nomes": pergunta o nome de cada aparelho (mDNS, NetBIOS, DNS da rede) e
// grava em g_lan. pct_ini..pct_fim e a faixa da barra. false = cancelada.
bool lan_nomes_resolver(fundo_t* f, int pct_ini, int pct_fim);
// Descobre o IP publico por DNS (opendns, depois cloudflare). false = nao achou
// (ou cancelada); 'out' tem 16 bytes.
bool lan_ip_publico(fundo_t* f, char* out);

// ---- tab5_lan_servicos.cpp (T4) --------------------------------------------
// Etapa "servicos" da ANALISE: SSDP (M-SEARCH + XML do aparelho, via lan_http_get)
// e mDNS multicast. Grava em g_lan.aparelhos[] (sob a trava, ++g_lan_versao): bits
// 'servicos' e 'upnp', 'detalhe', LAN_F_SSDP e o nome do aparelho que nao tinha
// (fonte 'u' do UPnP, 'm' do mDNS). NAO refaz o tipo: quem chama refaz depois.
// pct_ini..pct_fim e a faixa da barra (use lan_progresso(..., LAN_E_SERVICOS)).
// Cancelamento em < 100 ms (fundo_rodando). Sem socket ou sem resposta nao e
// erro: devolve true e a analise segue. false = so se cancelaram.
bool lan_servicos_executar(fundo_t* f, int pct_ini, int pct_fim);

// ---- tab5_lan_portas.cpp (T3) ----------------------------------------------
// Acao PORTAS: para cada aparelho de g_lan (menos o Tab5), tenta TCP nas 24 portas
// de TAB5_LAN_PORTAS (nao bloqueante, 4 sockets, 800 ms por porta, ate 20 aberturas
// por segundo, um aparelho por vez). A cada aparelho grava, sob a trava,
// 'portas', LAN_F_PORTAS e ++g_lan_versao. Aberta fecha com SO_LINGER {1,0}.
// Depois, com 80/8080 aberta e 'detalhe' vazio, pega o banner por lan_http_get
// (Server: e <title>). pct_ini..pct_fim = a faixa da barra, com
// lan_progresso(..., LAN_E_PORTAS). Confere lan_pode_seguir(true) entre
// aparelhos. false = cancelada ou rede mudou (o erro ja foi posto, se foi o caso);
// aparelho sem socket nao e erro (fica sem LAN_F_PORTAS).
bool lan_portas_executar(fundo_t* f, int pct_ini, int pct_fim);

// ---- tab5_lan_http.cpp (T3) ------------------------------------------------
// GET minimo em http:// por IP (sem TLS, sem redirecionamento, "HTTP/1.0" +
// Host). Conecta, manda 'GET <caminho>' e le a resposta INTEIRA (cabecalho e
// corpo) em 'buf' (com '\0'), parando em 'cap - 1' bytes, no fim da conexao ou em
// 'prazo_ms' (o prazo vale para tudo junto). Cancela em < 100 ms por 'f'
// (pode ser nullptr). Devolve os bytes lidos (0 = conectou e nao veio nada), ou
// -1 = nao conectou. Se 'corpo_ini' nao e nullptr, recebe o desvio onde o corpo
// comeca (depois do "\r\n\r\n"); sem fim de cabecalho, recebe o total lido.
// Quem chama confere o status em "HTTP/1.x NNN" e limpa o texto (dado de estranho).
int lan_http_get(fundo_t* f, const char* ip, uint16_t porta, const char* caminho, char* buf, size_t cap,
                 uint32_t prazo_ms, size_t* corpo_ini);

// ---- tab5_lan_qualidade.cpp (T5) -------------------------------------------
// Acao QUALIDADE inteira, da barra 0 a 97 (a etapa de salvar e do tab5_lan.cpp):
// ping do gateway 0-20, da internet 20-40, DNS 40-45, traceroute 45-70, velocidade
// 70-97, sempre por lan_progresso com a etapa certa (LAN_E_PING, LAN_E_DNS,
// LAN_E_TRACEROUTE, LAN_E_VELOCIDADE). Escreve em g_lan.qualidade (sob a trava,
// ++g_lan_versao); quando termina, tab5_lan.cpp marca tem_qualidade e o 'quando'.
// Cancelamento em < 100 ms. Falha de uma parte (sem internet, velocidade) NAO e
// erro da acao: fica nos campos (-1, 0, erro_vel). false = cancelada ou a rede
// mudou (lan_pode_seguir poe o erro).
bool lan_qualidade_executar(fundo_t* f);
// IP publico por HTTPS de reserva (https://speed.cloudflare.com/cdn-cgi/trace,
// ate 512 B, linha "ip="): a etapa IP publico da ANALISE so chama se os dois DNS
// de lan_ip_publico falharam. 'out' tem 16 bytes. false = nao achou (ou cancelada).
bool lan_ip_publico_https(fundo_t* f, char* out);

// ---- tab5_lan_historico.cpp (T6) -------------------------------------------
// Compara a analise que esta em g_lan com o relatorio anterior da mesma rede
// ('json_velho', 'n' bytes, de qualquer versao do formato; so le aparelhos[].mac,
// ip, nome, tipo e privado). Pela chave MAC: marca LAN_F_NOVO e LAN_F_MUDOU_IP (com
// ip_antes) nos aparelhos, enche g_lan.sumidos/n_sumidos_lista e posta
// est.tem_anterior, n_novos, n_sumidos e n_mudou_ip. MAC privado que nao casa
// procura um privado sumido de mesmo nome (e o mesmo aparelho). O Tab5 fica fora.
// Pega a trava sozinha. false = o JSON nao serve (nada e alterado).
// Chamada por lan_relatorio_salvar ANTES de serializar, so na ANALISE.
bool lan_historico_comparar(const char* json_velho, size_t n);
// Publica o aviso "N aparelhos novos na rede <ssid>" (NOTIF_INFO, prazo de 6 h,
// ligado ao app Rede) se ha anterior e pelo menos um novo de verdade (privado novo
// sem nome nao conta). Primeira analise: sem aviso. Chamada no fim do salvar da
// ANALISE, na tarefa do fundo.
void lan_historico_avisar(void);

// ---- tab5_lan_tipo.cpp -----------------------------------------------------
// Preenche 'tipo' pelo gateway, pelo proprio Tab5, pelas regras (servicos mDNS,
// UPnP, portas, texto), pela marca e pelo nome. Refeita depois dos nomes, dos
// servicos e das portas.
void lan_inferir_tipo(tab5_lan_aparelho_t* a);

// ---- tab5_lan_relatorio.cpp ------------------------------------------------
// O id do relatorio atual (MAC do gateway em hex; sem gateway, o BSSID).
// false = nao ha como identificar a rede.
bool lan_relatorio_id(char* out);
// Grava o relatorio atual no cartao e atualiza o indice (e g_lan.arquivos).
// Bloqueia (cartao). false = nao gravou (sem cartao, ou sem id).
//   girar = true (a ANALISE): le o <id>.json velho, compara com ele
//           (lan_historico_comparar), serializa, grava o velho como _anterior e o
//           novo como atual.
//   girar = false (PORTAS, QUALIDADE): so regrava o atual, o _anterior fica.
bool lan_relatorio_salvar(bool girar);
