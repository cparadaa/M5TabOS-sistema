// O GERENTE DO ENLACE P4<->C6 (esp_hosted por SDIO).
//
// UM DONO SO: so a tarefa "c6enlace" chama esp_hosted_init, connect_to_slave,
// esp_hosted_deinit, o aviso de dormir ao C6 (ps_enter) e o stop_rx; so ela mexe nos pinos
// do despertar (G13, o CMD do slot do C6, e G14, a chamada do C6) e guarda a regra dos 5 s
// de enlace de pe. Quem quer mexer no enlace PEDE por aqui. Os pedidos sao atendidos um de
// cada vez, na ordem: nunca ha duas subidas/descidas juntas.
//
// QUEM PEDE O QUE:
//  - o Wi-Fi faz a subida fria (LIGAR) e espera;
//  - o sono (politica) pede DORMIR, com ou sem o minimo de 5 s, e espera;
//  - o console pede ACORDAR e espera (tab5_c6_enlace_pedir_acordar);
//  - todo o resto (pacote do P4, RPC, tela acesa) pede o ACORDAR SEM ESPERAR: poe um na fila e
//    segue; o resultado aparece no estado e nos avisos;
//  - o C6 pede pelo G14: a interrupcao do proprio gerente poe o ACORDAR na fila.
// O ACORDAR e todo do gerente: pulso no CMD, espera do G14, montagem, nova tentativa e, na
// falha final, FALHOU + aviso PERDIDO.
//
// PINOS: o G14 fica com a interrupcao desarmada, exceto com o enlace DORMINDO: o fim do DORMIR
// a arma e o comeco do ACORDAR a desarma.
//
// REGRA DOS 5 S: o gerente guarda quando ficou DE_PE. Um DORMIR do modo automatico (com
// respeitar_minimo) antes de 5 s de enlace de pe volta CEDO, sem fazer nada. A conferencia e
// feita dentro do gerente, onde nenhum outro pedido a fura.
//
// CONTAGEM DE USOS: quem usa o enlace (RPC, BLE, tx) segura uma referencia; o gerente so desce
// de forma ordenada (DORMIR) com a contagem em zero.
//
// REGRA DE OURO: nada dentro do esp_hosted (tarefas dele, eventos), nem ISR, nem a tarefa do
// lwIP (tiT) chama tab5_c6_enlace_pedir. O proprio gerente tambem nao: ele nunca espera ninguem
// de fora. Um pedido feito de dentro do gerente ou do eh_auto_init volta na hora com DE_DENTRO.
// sys_evt e tiT nunca esperam: o usar() devolve SEM_ESPERA nelas.
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef enum {
  TAB5_C6_ENLACE_DESLIGADO = 0,  // ainda nao subiu (estado do boot)
  TAB5_C6_ENLACE_SUBINDO,        // init + connect em andamento
  TAB5_C6_ENLACE_DE_PE,          // connect deu certo
  TAB5_C6_ENLACE_DESCENDO,       // aviso/stop_rx + deinit em andamento
  TAB5_C6_ENLACE_DORMINDO,       // desceu combinado com o C6 (ele segue associado)
  TAB5_C6_ENLACE_FALHOU,         // a subida ou o ACORDAR falhou: so o LIGAR traz de volta
} tab5_c6_enlace_estado_t;

typedef enum {
  TAB5_C6_ENLACE_LIGAR = 0,  // subida fria (reseta o C6). RECUSADO com o C6 DORMINDO: so o ACORDAR o traz
  TAB5_C6_ENLACE_DORMIR,     // aviso ps_enter, 30 ms, deinit, controlador limpo (pedir por tab5_c6_enlace_pedir_dormir)
  TAB5_C6_ENLACE_ACORDAR,    // subida SEM reset: se o C6 nao chamou, pulsa o CMD (G13) e espera o G14; monta; 1 nova
                             // tentativa se o connect falhar. Na falha final: FALHOU e aviso PERDIDO. So de DORMINDO
                             // (FALHOU -> RECUSADO: so o LIGAR traz)
} tab5_c6_enlace_pedido_t;

typedef enum {
  TAB5_C6_ENLACE_OK = 0,
  TAB5_C6_ENLACE_RECUSADO,         // o estado nao permite (ex.: DORMIR sem estar DE_PE); nada foi feito
  TAB5_C6_ENLACE_FALHOU_INIT,      // esp_hosted_init falhou: repetir nao adianta ate o proximo boot
  TAB5_C6_ENLACE_FALHOU_CONECTAR,  // connect falhou: o gerente ja desfez a subida. Num ACORDAR, depois da nova tentativa, o estado e FALHOU
  TAB5_C6_ENLACE_FALHOU_AVISO,     // o aviso de dormir nao saiu: o enlace segue DE_PE
  TAB5_C6_ENLACE_PRAZO,            // quem pediu desistiu de esperar; o gerente termina o pedido sozinho
  TAB5_C6_ENLACE_SEM_GERENTE,      // tab5_c6_enlace_iniciar ainda nao rodou (ou faltou memoria)
  TAB5_C6_ENLACE_DE_DENTRO,        // pedido de dentro do gerente ou do eh_auto_init: recusado sem esperar
  TAB5_C6_ENLACE_EM_USO,           // DORMIR com usos > 0 ou com as features subindo: nada foi feito
  TAB5_C6_ENLACE_SEM_ENLACE,       // usar(): enlace FALHOU/DESLIGADO (ou nao acordou): nada foi contado
  TAB5_C6_ENLACE_C6_MUDO,          // ACORDAR: o C6 nao respondeu ao CMD (G14 nao subiu); estado FALHOU
  TAB5_C6_ENLACE_SEM_ESPERA,       // usar() de tarefa que nao pode esperar (sys_evt, tiT) com o enlace fora de
                                   // DE_PE: nao contou; se dormia, o ACORDAR foi pedido sem esperar
  TAB5_C6_ENLACE_CEDO,             // DORMIR com respeitar_minimo e o enlace de pe ha menos de 5 s: nada foi feito
} tab5_c6_enlace_resposta_t;

// Cria a fila e a tarefa "c6enlace" e prepara o G14. Uma vez, no boot, antes de tab5_wifi_iniciar().
void tab5_c6_enlace_iniciar(void);

// Pede e espera a resposta por ate 'prazo_ms' (fila + execucao). So aceita LIGAR e ACORDAR (outro
// pedido: RECUSADO); o DORMIR tem funcao propria. Bloqueia: nunca chamar da interface, de ISR, de
// evento ou de tarefa do esp_hosted.
tab5_c6_enlace_resposta_t tab5_c6_enlace_pedir(tab5_c6_enlace_pedido_t pedido, uint32_t prazo_ms);

// ACORDAR com espera (o console). O P4 quer o enlace: o gerente pulsa o CMD na hora. Bloqueia como pedir().
tab5_c6_enlace_resposta_t tab5_c6_enlace_pedir_acordar(uint32_t prazo_ms);

// DORMIR com espera. respeitar_minimo=true (modo automatico): se o enlace esta de pe ha menos de 5 s,
// volta CEDO sem fazer nada. false (console): dorme sempre. Bloqueia como pedir().
// O DORMIR com respeitar_minimo=true so acontece com o enlace de pe ha pelo menos isto (senao: CEDO).
#define TAB5_C6_ENLACE_MINIMO_DE_PE_MS 5000
tab5_c6_enlace_resposta_t tab5_c6_enlace_pedir_dormir(bool respeitar_minimo, uint32_t prazo_ms);

// Resultado do ACORDAR sem esperar.
typedef enum {
  TAB5_C6_ENLACE_ACORDAR_POS = 0,   // pos um ACORDAR na fila
  TAB5_C6_ENLACE_ACORDAR_JA_HAVIA,  // ja ha um na fila ou em execucao: ele serve a todos
  TAB5_C6_ENLACE_ACORDAR_FALHOU,    // sem gerente, chamado de dentro do gerente, ou fila cheia
} tab5_c6_enlace_acordar_t;

// ACORDAR SEM ESPERAR: poe um ACORDAR na fila e volta na hora, sem vaga e sem resposta. Ha no maximo UM
// desses na fila ou em execucao. O resultado chega pelo estado (DE_PE / FALHOU) e pelos avisos (ACORDOU
// / PERDIDO). De qualquer tarefa; NUNCA de ISR.
tab5_c6_enlace_acordar_t tab5_c6_enlace_acordar_sem_esperar(void);

// SO PARA TESTE ('c6 teste falhar'): o PROXIMO ACORDAR segura o C6 em reset (linha RST/EN) da
// montagem ate desistir, e solta antes de declarar FALHOU. Vale uma vez.
void tab5_c6_enlace_teste_mudo(void);

// O estado agora (leitura, de qualquer tarefa).
tab5_c6_enlace_estado_t tab5_c6_enlace_estado(void);
// Ha quanto tempo o enlace esta DE_PE (ms). UINT32_MAX se nao esta DE_PE. So leitura.
uint32_t tab5_c6_enlace_de_pe_ha_ms(void);

// USO POR REFERENCIA. usar(): se o enlace esta DE_PE soma 1 e volta OK na hora. Se o C6 dorme, pede o
// ACORDAR sem esperar (tab5_c6_enlace_acordar_sem_esperar) e espera o gerente chegar a DE_PE por ate
// 'prazo_ms'; SUBINDO/DESCENDO: so espera. FALHOU/DESLIGADO: SEM_ENLACE na hora.
// OK = contou (chamar soltar() uma vez). DE_DENTRO = tarefa do gerente ou eh_auto_init: passa SEM
// contar e SEM esperar. SEM_ESPERA = sys_evt ou tiT com o enlace fora de DE_PE: nao contou, nao esperou.
// SEM_ENLACE/PRAZO/SEM_GERENTE = nao contou.
// Bloqueia (menos em sys_evt/tiT): nunca de ISR, evento do esp_hosted, nem segurando a trava do SDMMC.
tab5_c6_enlace_resposta_t tab5_c6_enlace_usar(uint32_t prazo_ms);
// Sem esperar nunca (o tx da tiT): true = estava DE_PE e contou.
bool tab5_c6_enlace_tentar_usar(void);
// Rastreio do bring-up do C6 (mudanca 10 do esp_hosted): texto com o que o C6 gravou. false = enlace fora de pe.
bool tab5_c6_enlace_rastreio(char* out, size_t tam);
void tab5_c6_enlace_soltar(void);
int  tab5_c6_enlace_usos(void);                  // leitura, para o console e o automatico

// O ENLACE EXISTE: subiu e nao morreu (DE_PE, dormindo combinado, ou no meio de um dormir/acordar).
// False depois de FALHOU/DESLIGADO. E o que tab5_wifi_c6_enlace() responde.
bool tab5_c6_enlace_vivo(void);

// AVISOS. DE_PE: uma subida fria (LIGAR) terminou: enlace novo, C6 resetado. PERDIDO: o enlace
// deixou de existir neste pedido (estava vivo e nao esta mais): um ACORDAR que desistiu. Uma vez
// por queda. ACORDOU: ficou DE_PE depois de um ACORDAR. DORMIU: um DORMIR deu certo
// (DE_PE -> DORMINDO).
typedef enum {
  TAB5_C6_ENLACE_AVISO_DE_PE = 0,   // subida fria (LIGAR) terminou: enlace novo, C6 resetado
  TAB5_C6_ENLACE_AVISO_PERDIDO,     // o enlace deixou de existir neste pedido (1x por queda)
  TAB5_C6_ENLACE_AVISO_ACORDOU,     // DE_PE depois de um ACORDAR: o C6 seguiu associado; o deinit
                                    // apagou travas do esp_hosted que o Wi-Fi repoe
  TAB5_C6_ENLACE_AVISO_DORMIU,      // DORMIR deu certo: DE_PE -> DORMINDO
} tab5_c6_enlace_aviso_t;
// Os dados do pedido que gerou o aviso (valem so durante a chamada do ouvinte).
typedef struct {
  tab5_c6_enlace_pedido_t pedido;
  tab5_c6_enlace_estado_t antes;    // estado quando o pedido comecou
  bool     c6_chamou;               // ACORDAR: true = o C6 pulsou o G14
  uint32_t duracao_ms;              // tempo do pedido NO gerente (sem a fila)
} tab5_c6_enlace_aviso_dados_t;
typedef void (*tab5_c6_enlace_ouvinte_fn)(tab5_c6_enlace_aviso_t aviso, const tab5_c6_enlace_aviso_dados_t* dados);
// Registra um ouvinte (ate 4, no boot; pode ser antes do iniciar). O OUVINTE RODA NA TAREFA DO
// GERENTE: nao pode esperar NADA - nem fila com espera, nem mutex, nem pedir()/usar(). So
// atomicos, xQueueSend(..., 0), xTaskNotify. Bloquear aqui trava o enlace inteiro.
bool tab5_c6_enlace_ouvir(tab5_c6_enlace_ouvinte_fn fn);

// Textos para log e console.
const char* tab5_c6_enlace_estado_texto(tab5_c6_enlace_estado_t e);
const char* tab5_c6_enlace_resposta_texto(tab5_c6_enlace_resposta_t r);
// "estado DE_PE; usos 0; ultimo: ACORDAR por 'c6sono' -> OK em 612 ms; pedidos 1234; prazos 0; sem espera 0"
void tab5_c6_enlace_resumo(char* out, size_t tam);
