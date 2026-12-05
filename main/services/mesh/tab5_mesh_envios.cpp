// Servico Mesh - os ENVIOS EM VOO: a tabela dos pacotes que NOS mandamos, o
// estado de cada um (na fila do Tab5, enviando, entregue, falhou...), os
// prazos e o desfecho gravado no cartao. Partido de tab5_mesh.cpp (o servico);
// o que as partes compartilham esta em mesh/tab5_mesh_interno.hpp.
//
// REGRA DESTE ARQUIVO: uma mensagem enviada NUNCA fica em "enviando" para
// sempre. Quem garante e envios_vencer(), chamada tambem pelas consultas
// publicas (a tela pergunta a versao a cada volta) - assim o prazo vale mesmo
// com a tarefa do servico parada.

#include "app.h"   // sistema_avisar
#include "esp_log.h"
#include "esp_attr.h"   // EXT_RAM_BSS_ATTR - a tabela fica na PSRAM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"   // taskENTER_CRITICAL
#include <stdio.h>
#include <string.h>
#include "tab5_sd.hpp"
#include "tab5_hora.hpp"   // tab5_agora_ms
#include "mesh/tab5_mesh_interno.hpp"

static const char *TAG = "mesh";

// Quantas vezes um Routing chegou DEPOIS do pacote ja estar ENTREGUE (ver
// marcar_envio). Nao muda o estado mostrado - "confirmado" continua valendo -
// mas e um numero com finalidade propria: se ele cresce rapido, quer dizer
// que a confirmacao "alguem ouviu" esta vindo facil e a confirmacao forte do
// radio (fim a fim) esta vindo dificil - ou seja, a malha ESTA funcionando,
// so que no limite do alcance. E um termometro de qualidade de rota que nao
// existiria se o segundo Routing fosse so descartado sem contar.
static uint32_t s_c_routing_extra = 0;

// ---------------------------------------------------------------------------
// OS ENVIOS EM VOO
// ---------------------------------------------------------------------------
// Tabela dos ultimos pacotes que NOS mandamos, com o estado de cada um. Fica so
// em RAM de proposito: o cartao guarda o id junto da mensagem, mas nao o
// estado - reabrir o app amanha e ver "enviando" num pacote de ontem seria
// mentira. Id que nao esta mais aqui devolve MESH_ENVIO_NA, e a tela nao
// desenha marca nenhuma.
//
// SEM ANEL: vaga nova e a primeira vazia; se nao ha, a MAIS ANTIGA que nao
// esteja ENVIANDO (o desfecho dela ja foi para o cartao; ver a escolha em
// envios_registrar, que deixa SEM_ECO e OUVIDO por ultimo). Se todas estao ENVIANDO
// a tabela esta cheia e o envio FALHA - nunca se sobrescreve calado um pacote
// que ainda esta esperando.
#define MESH_MAX_ENVIOS 32

// Quanto esperar pela confirmacao antes de desistir. O radio retransmite
// sozinho algumas vezes e, quando desiste, ELE avisa com Routing.MAX_RETRANSMIT
// - este prazo e so a rede de seguranca para quando o enlace morre no meio.
// Conta de quando o pacote REALMENTE saiu para o enlace (envios_saiu).
#define MESH_ACK_MS 60000

// Quanto um texto pode esperar na fila do Tab5 por uma via pronta (ver
// via_pronta em tab5_mesh.cpp) antes de virar "falhou: sem conexao".
#define MESH_FILA_MAX_MS 600000

typedef struct {
  uint32_t id;
  uint32_t para;     // destino: decide o que um ACK quer dizer (ver marcar_envio)
  uint32_t em_ms;    // de quando entrou na fila; de quando saiu, depois de envios_saiu
  uint8_t  estado;
  uint8_t  erro;
  bool     saiu;     // false = ainda na fila do Tab5; true = entregue ao enlace, esperando ACK
  int      mqtt_msg; // msg_id do publish QoS 1 pela internet (0 = nenhum); o PUBACK traz este numero
} envio_t;

EXT_RAM_BSS_ATTR static envio_t s_envios[MESH_MAX_ENVIOS];
static uint32_t s_envios_ver = 0;

// PROTECAO PROPRIA da tabela, e nao a trava do servico: assim qualquer tarefa
// (a do servico, a de interface, o httpd) chama estas funcoes, com ou sem a
// trava do servico na mao. So em volta de mexer na tabela - nada de E/S
// (cartao, log, aviso) la dentro: isso tudo e feito DEPOIS, fora da secao.
static portMUX_TYPE s_envios_mux = portMUX_INITIALIZER_UNLOCKED;

// A vaga do id, ou nullptr. So com a secao critica tomada.
static envio_t* achar_envio(uint32_t id)
{
  if (id == 0) { return nullptr; }
  for (int i = 0; i < MESH_MAX_ENVIOS; ++i) {
    if (s_envios[i].id == id) { return &s_envios[i]; }
  }
  return nullptr;
}

bool envios_registrar(uint32_t id, uint32_t para, bool saiu)
{
  if (id == 0) { return false; }
  const uint32_t agora = tab5_agora_ms();

  bool ok = true;
  bool novo = false;
  taskENTER_CRITICAL(&s_envios_mux);
  // Ja acompanhado? Nao duplica. Importa porque ha DOIS caminhos que
  // chamam isto - o nosso envio e o eco de uma mensagem que saiu do celular -,
  // e a mesma mensagem pode passar pelos dois.
  if (!achar_envio(id)) {
    envio_t* vaga = nullptr;
    for (int i = 0; i < MESH_MAX_ENVIOS && !vaga; ++i) {
      if (s_envios[i].id == 0) { vaga = &s_envios[i]; }
    }
    // Sem vazia: a mais antiga que ja tem desfecho (idade com a volta do
    // contador), em DUAS passadas. Primeiro so as terminais (ENTREGUE,
    // FALHOU, SEM_RESPOSTA): nada mais muda nelas. So depois SEM_ECO e
    // OUVIDO, que ainda podem subir para ENTREGUE com um ACK atrasado -
    // reaproveitar essas perde esse ACK (o desfecho parcial ja esta no cartao).
    for (int passada = 0; passada < 2 && !vaga; ++passada) {
      for (int i = 0; i < MESH_MAX_ENVIOS; ++i) {
        const uint8_t est = s_envios[i].estado;
        if (est == MESH_ENVIANDO) { continue; }
        const bool pode_subir = (est == MESH_SEM_ECO || est == MESH_OUVIDO);
        if (passada == 0 && pode_subir) { continue; }
        if (!vaga || (uint32_t)(agora - s_envios[i].em_ms) > (uint32_t)(agora - vaga->em_ms)) { vaga = &s_envios[i]; }
      }
    }
    if (vaga) {
      vaga->id     = id;
      vaga->para   = para;
      vaga->em_ms  = agora;
      vaga->estado = MESH_ENVIANDO;
      vaga->erro   = 0;
      vaga->saiu   = saiu;
      vaga->mqtt_msg = 0;
      s_envios_ver++;
      novo = true;
    } else {
      ok = false;   // todas ENVIANDO: tabela cheia
    }
  }
  taskEXIT_CRITICAL(&s_envios_mux);

  if (novo) { sistema_avisar(AVISO_MESH_ENVIO); }
  return ok;
}

// Atalho para o eco de uma mensagem que saiu pelo celular: ela ja saiu.
void anotar_envio(uint32_t id, uint32_t para) { envios_registrar(id, para, true); }

// A fila recusou logo depois de registrar: a vaga volta a ficar livre.
void envios_cancelar(uint32_t id)
{
  taskENTER_CRITICAL(&s_envios_mux);
  envio_t* e = achar_envio(id);
  if (e) { memset(e, 0, sizeof(*e)); s_envios_ver++; }
  taskEXIT_CRITICAL(&s_envios_mux);
  sistema_avisar(AVISO_MESH_ENVIO);
}

bool envios_na_fila(uint32_t id)
{
  taskENTER_CRITICAL(&s_envios_mux);
  const envio_t* e = achar_envio(id);
  const bool na_fila = e && e->estado == MESH_ENVIANDO && !e->saiu;
  taskEXIT_CRITICAL(&s_envios_mux);
  return na_fila;
}

// O prazo do ACK conta de QUANDO REALMENTE SAIU, nao de quando entrou na
// fila: a fila espera 2,1 s entre textos (ver laco_envios).
void envios_saiu(uint32_t id)
{
  taskENTER_CRITICAL(&s_envios_mux);
  envio_t* e = achar_envio(id);
  if (e) { e->saiu = true; e->em_ms = tab5_agora_ms(); }
  taskEXIT_CRITICAL(&s_envios_mux);
}

// O PUBACK DO MQTT MORA NA PROPRIA VAGA DO ENVIO. Antes havia uma tabela
// separada no enlace da internet (s_pend, 8 posicoes em anel): a 9a
// publicacao sem PUBACK sobrescrevia a mais antiga, e o ACK dela sumia - a
// mensagem saia, mas a tela dizia "sem resposta". Aqui a vaga so e liberada
// no desfecho, entao nada se perde calado. Id que nao esta na tabela (ex.:
// posicao, admin) e ignorado: nao ha marca para mostrar.
void envios_mqtt_publicado(uint32_t id, int msg_id)
{
  if (msg_id <= 0) { return; }
  taskENTER_CRITICAL(&s_envios_mux);
  envio_t* e = achar_envio(id);
  if (e) { e->mqtt_msg = msg_id; }
  taskEXIT_CRITICAL(&s_envios_mux);
}

uint32_t envios_mqtt_confirmado(int msg_id)
{
  if (msg_id <= 0) { return 0; }
  uint32_t id = 0;
  taskENTER_CRITICAL(&s_envios_mux);
  for (int i = 0; i < MESH_MAX_ENVIOS; ++i) {
    if (s_envios[i].id != 0 && s_envios[i].mqtt_msg == msg_id) {
      id = s_envios[i].id;
      s_envios[i].mqtt_msg = 0;   // um PUBACK por publicacao
      break;
    }
  }
  taskEXIT_CRITICAL(&s_envios_mux);
  return id;
}


// ---------------------------------------------------------------------------
// O DESFECHO VAI PARA O CARTAO. O caminho, nao.
// ---------------------------------------------------------------------------
// A primeira versao guardava o estado so em RAM, com o argumento de que
// "reabrir amanha e ver ENVIANDO num pacote de ontem seria mentira". O
// argumento vale - para ENVIANDO. Nao vale para o resto.
//
// "Falhou por falta de rota" e um FATO FINAL: ele nao fica mais nem menos
// verdadeiro com o tempo, e some da tela so porque a vaga da tabela de
// envios foi reaproveitada ou o aparelho reiniciou. Quem mandou a mensagem
// quer saber que ela nao chegou,
// hoje e semana que vem.
//
// Entao a divisao e por NATUREZA do estado, nao por comodidade:
//   ENVIANDO      - passageiro, so RAM. Nunca gravado.
//   ENTREGUE      - final, gravado.
//   FALHOU        - final, gravado, com o motivo.
//   SEM_RESPOSTA  - final ("desisti de esperar"), gravado.
//   SEM_ECO       - difusao que ninguem repetiu ainda, gravado; NAO e terminal:
//                   um ACK implicito tardio ainda o troca por ENTREGUE.
//
// Arquivo PROPRIO e nao a linha da mensagem: a mensagem e gravada no instante
// do envio, quando o desfecho ainda nao existe. Reescrever aquela linha depois
// significaria reescrever o arquivo inteiro a cada ACK. Aqui e so acrescentar.
static void gravar_desfecho(uint32_t id, uint8_t estado, uint8_t erro)
{
  if (id == 0) { return; }
  char linha[40];
  snprintf(linha, sizeof(linha), "E,%08lX,%u,%u\n", (unsigned long)id, (unsigned)estado, (unsigned)erro);
  tab5_sd_anexar(MESH_PASTA, MESH_ARQ_ENVIOS, linha);   // gravador do sistema (hal/tab5_sd.hpp)
}

// O que mudou numa passada de envios_vencer / envios_resolver_todos, para
// gravar e logar FORA da secao critica.
typedef struct { uint32_t id; uint8_t estado; uint8_t erro; } envio_mudou_t;

// Resolve o que venceu (todos = false) ou tudo o que ainda esta ENVIANDO
// (todos = true). ENVIANDO que ja saiu vira SEM_RESPOSTA; o que ainda esta na
// fila do Tab5 vira FALHOU (MESH_ERRO_SEM_VIA).
static void resolver_envios(bool todos)
{
  envio_mudou_t mudou[MESH_MAX_ENVIOS];
  int n = 0;
  const uint32_t agora = tab5_agora_ms();

  taskENTER_CRITICAL(&s_envios_mux);
  for (int i = 0; i < MESH_MAX_ENVIOS; ++i) {
    envio_t* e = &s_envios[i];
    if (e->id == 0 || e->estado != MESH_ENVIANDO) { continue; }
    const uint32_t idade = (uint32_t)(agora - e->em_ms);   // seguro na volta do contador
    if (e->saiu) {
      if (!todos && idade <= MESH_ACK_MS) { continue; }
      e->estado = MESH_SEM_RESPOSTA;
      e->erro   = 0;
    } else {
      if (!todos && idade <= MESH_FILA_MAX_MS) { continue; }
      e->estado = MESH_FALHOU;
      e->erro   = MESH_ERRO_SEM_VIA;
    }
    mudou[n].id = e->id; mudou[n].estado = e->estado; mudou[n].erro = e->erro;
    ++n;
    s_envios_ver++;
  }
  taskEXIT_CRITICAL(&s_envios_mux);

  for (int i = 0; i < n; ++i) {
    sistema_avisar(AVISO_MESH_ENVIO);
    gravar_desfecho(mudou[i].id, mudou[i].estado, mudou[i].erro);
    if (mudou[i].estado == MESH_SEM_RESPOSTA) {
      if (todos) { ESP_LOGW(TAG, "pacote %08lX: servico parado - sem resposta", (unsigned long)mudou[i].id); }
      else       { ESP_LOGW(TAG, "pacote %08lX: sem confirmacao em %d s", (unsigned long)mudou[i].id, MESH_ACK_MS / 1000); }
    } else {
      ESP_LOGW(TAG, "pacote %08lX: ficou na fila sem via para sair - falhou (%s)",
               (unsigned long)mudou[i].id, mesh_erro_nome(mudou[i].erro));
    }
  }
}

// Prazo dos envios sem resposta. Rede de seguranca: quando o radio desiste
// por conta propria ele AVISA (Routing.MAX_RETRANSMIT), entao chegar aqui
// significa que o enlace morreu no meio - e "nao sei" e o que a tela deve
// dizer, nao "falhou". Texto que esperou demais na fila do Tab5 (sem via
// pronta) falha com MESH_ERRO_SEM_VIA.
void envios_vencer(void) { resolver_envios(false); }

// Ao parar o servico: sem a tarefa ninguem mais confere prazo nem entrega o
// que esta na fila. Dizer agora "sem resposta" / "sem conexao" e a verdade;
// deixar "enviando" e mentira.
void envios_resolver_todos(void) { resolver_envios(true); }

// O QUE UM ROUTING QUER DIZER depende de QUEM o mandou ('de') e para onde ia
// o nosso pacote. Silencioso quando o id nao e nosso: a malha esta cheia de
// roteamento que nao nos diz respeito.
//
// O no gera um ACK IMPLICITO quando ouve um vizinho repetir o nosso pacote:
// um Routing com erro 0 vindo DELE MESMO (de == nosso numero). Ele prova que
// a malha ouviu - e, por economia de ar, o no PARA de retransmitir ali.
//   - DIFUSAO: nao ha destinatario para confirmar; o implicito e o melhor que
//     existe, e vale ENTREGUE (o app oficial faz o mesmo).
//   - DIRETA: o implicito e meio caminho - vale OUVIDO. ENTREGUE so com o ACK
//     do PROPRIO destinatario (de == para).
//
// Antes os dois eram iguais: a direta virava "confirmada" no primeiro eco de
// um vizinho, e quando o no depois relatava que o destino nunca respondeu
// (erro 5, MAX_RETRANSMIT), a trava de "ENTREGUE e terminal" engolia o
// relato. A tela dizia entregue para mensagem que nao chegou.
//
// ERRO 5 NA DIFUSAO NAO E FALHA. Mensagem de canal nao tem destinatario: o
// "tentou demais" so quer dizer que nenhum vizinho repetiu o pacote a tempo.
// Vira SEM_ECO (cinza), nao FALHOU. Nao e terminal: se um ACK implicito chegar
// depois, a trava abaixo deixa SEM_ECO subir para ENTREGUE (ela so protege
// ENTREGUE e OUVIDO). Na direta, o erro 5 continua FALHOU.
//
// O IMPLICITO DO MQTT NAO E "OUVIDO". Com o C6L ligado na internet, o
// firmware (src/mqtt/MQTT.cpp) gera um ACK implicito para si mesmo quando o
// SERVIDOR devolve o nosso proprio pacote - igual ao de um vizinho, so que
// marcado transport_mechanism = MQTT. Ele prova que o pacote chegou ao
// servidor, nao que algum radio o ouviu. Contado como OUVIDO, uma direta para
// um no DESLIGADO ganhava o check cinza na hora e, como OUVIDO nao desce, o
// "tentou demais" que o radio manda depois era engolido: o X so aparecia com
// a internet desligada. O proprio firmware ja ignora esse ACK para parar as
// retransmissoes (ReliableRouter::sniffReceived); aqui ele tambem nao muda a
// marca de uma direta. Na difusao continua valendo ENTREGUE - quem esta no
// servidor recebe, e e a mesma regra de antes.
void marcar_envio(uint32_t id, int erro, uint32_t de, bool so_mqtt)
{
  if (id == 0) { return; }

  // O que fazer DEPOIS de soltar a secao critica (log, aviso, cartao).
  enum { NADA, SO_SERVIDOR, TARDIO, MUDOU } resultado = NADA;
  uint8_t novo = 0;
  uint8_t estado_antes = 0;

  taskENTER_CRITICAL(&s_envios_mux);
  envio_t* e = achar_envio(id);
  if (e) {
    const bool difusao = (e->para == 0xFFFFFFFFu);
    if (so_mqtt && erro == 0 && !difusao && de != e->para) {
      resultado = SO_SERVIDOR;
    } else {
      if (erro == 0) {
        novo = (difusao || de == e->para) ? MESH_ENTREGUE : MESH_OUVIDO;
      } else if (erro == 5 && difusao) {
        novo = MESH_SEM_ECO;   // o erro 5 fica em e->erro, para diagnostico
      } else {
        novo = MESH_FALHOU;
      }

      // ENTREGUE e terminal: nada posterior o desfaz. OUVIDO so sobe (para
      // ENTREGUE); um erro depois dele nao vira "falhou" - a malha OUVIU, o que
      // faltou foi a confirmacao do destino, e a marca de OUVIDO ja diz isso.
      if (e->estado == MESH_ENTREGUE || (e->estado == MESH_OUVIDO && novo != MESH_ENTREGUE)) {
        if (erro != 0) {
          ++s_c_routing_extra;   // ver o comentario da declaracao - nao e so ruido
          estado_antes = e->estado;
          resultado = TARDIO;
        }
      } else if (!(e->estado == novo && e->erro == (uint8_t)erro)) {
        e->estado = novo;
        e->erro   = (uint8_t)erro;
        s_envios_ver++;
        resultado = MUDOU;
      }
    }
  }
  taskEXIT_CRITICAL(&s_envios_mux);

  switch (resultado) {
    case SO_SERVIDOR:
      ESP_LOGI(TAG, "mensagem %08lX: chegou ao servidor MQTT - esperando o destino", (unsigned long)id);
      break;
    case TARDIO:
      ESP_LOGI(TAG, "mensagem %08lX: aviso '%s' chegou depois de %s - continua assim", (unsigned long)id,
               mesh_erro_nome((uint8_t)erro), estado_antes == MESH_ENTREGUE ? "entregue" : "ouvido");
      break;
    case MUDOU:
      sistema_avisar(AVISO_MESH_ENVIO);
      gravar_desfecho(id, novo, (uint8_t)erro);
      ESP_LOGI(TAG, "mensagem %08lX: %s%s", (unsigned long)id,
               novo == MESH_ENTREGUE ? "entregue ao destino" : novo == MESH_OUVIDO ? "ouvida por outro no (sem confirmacao do destino)"
               : novo == MESH_SEM_ECO ? "ninguem repetiu ainda (sem eco)" : "FALHOU - ",
               novo == MESH_FALHOU ? mesh_erro_nome((uint8_t)erro) : "");
      break;
    case NADA:
      break;
  }
}

uint8_t tab5_mesh_estado_envio(uint32_t id, uint8_t* erro)
{
  if (id == 0) { return MESH_ENVIO_NA; }
  envios_vencer();   // o prazo vale mesmo com a tarefa do servico parada
  uint8_t estado = MESH_ENVIO_NA;
  taskENTER_CRITICAL(&s_envios_mux);
  const envio_t* e = achar_envio(id);
  if (e) {
    if (erro) { *erro = e->erro; }
    estado = e->estado;
  }
  taskEXIT_CRITICAL(&s_envios_mux);
  return estado;
}

uint32_t tab5_mesh_envios_versao(void)
{
  envios_vencer();   // a tela pergunta a cada volta: e ela que garante o prazo
  return s_envios_ver;
}

int tab5_mesh_envios_copiar(mesh_envio_info_t* saida, int max)
{
  if (!saida || max <= 0) { return 0; }
  envios_vencer();
  const uint32_t agora = tab5_agora_ms();
  int n = 0;
  taskENTER_CRITICAL(&s_envios_mux);
  for (int i = 0; i < MESH_MAX_ENVIOS && n < max; ++i) {
    const envio_t* e = &s_envios[i];
    if (e->id == 0) { continue; }
    saida[n].id       = e->id;
    saida[n].para     = e->para;
    saida[n].idade_ms = (uint32_t)(agora - e->em_ms);
    saida[n].estado   = e->estado;
    saida[n].erro     = e->erro;
    saida[n].saiu     = e->saiu;
    ++n;
  }
  taskEXIT_CRITICAL(&s_envios_mux);

  // Mais recentes primeiro (menor idade). Insercao: sao poucos itens.
  for (int i = 1; i < n; ++i) {
    const mesh_envio_info_t x = saida[i];
    int j = i - 1;
    while (j >= 0 && saida[j].idade_ms > x.idade_ms) { saida[j + 1] = saida[j]; --j; }
    saida[j + 1] = x;
  }
  return n;
}

const char* mesh_erro_nome(uint8_t erro)
{
  // Routing.Error do meshtastic. So os que da para acontecer aqui; a lista
  // cresce a cada versao do firmware e o resto cai no "?".
  switch (erro) {
    case 0:   return "ok";
    case 1:   return "sem rota";
    case 2:   return "recusado";
    case 3:   return "sem resposta";
    case 4:   return "sem interface";
    case 5:   return "tentou demais";
    case 6:   return "canal errado";
    case 7:   return "grande demais";
    case 8:   return "ninguém respondeu";
    case 9:   return "limite de transmissão";
    case 32:  return "pedido inválido";
    case 33:  return "sem autorização";
    case 34:  return "falha de chave";
    case 35:  return "chave desconhecida";
    case 38:  return "rápido demais";
    case MESH_ERRO_FILA: return "fila do rádio cheia";
    case MESH_ERRO_SEM_VIA: return "sem conexão com o rádio";
    default:  return "?";
  }
}

// Ver o comentario da declaracao de s_c_routing_extra: nao e ruido, e um
// termometro de qualidade de rota - cresce quando "alguem ouviu" chega facil
// mas a confirmacao forte do radio nao chega.
uint32_t tab5_mesh_routing_extra(void) { return s_c_routing_extra; }
