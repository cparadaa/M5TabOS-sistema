// PARTE DE FUNDO DE UM APP - trabalho que continua quando a janela fecha
// .
//
// -------------------------------------------------------------------------
// O PROBLEMA
// -------------------------------------------------------------------------
// Um app vive enquanto esta na tela: ao_fechar() libera tudo. Mas existe o app
// cujo TRABALHO nao e a tela - gravar a trilha do GPS, mandar a posicao pela
// internet, um calculo longo. A Trilha resolvia isso virando um servico feito
// a mao (services/tab5_trilha, com tarefa, notificacao e parada proprias). O
// segundo app assim teria que repetir tudo - e cada um repetiria diferente.
//
// -------------------------------------------------------------------------
// O MODELO
// -------------------------------------------------------------------------
// O app se divide em duas metades:
//   - a JANELA: o app de sempre (desenha, toca, nasce e morre com a tela);
//   - a PARTE DE FUNDO: um loop que o KERNEL roda numa tarefa DELE. O app so
//     descreve (fundo_def_t) e pede para ligar/desligar. Fechar a janela nao
//     para o fundo.
//
// O que o SISTEMA garante a toda parte de fundo, sem o app escrever nada:
//   - TAREFA propria, prioridade 1 (abaixo da interface, dos radios e do
//     worker) - o loop mais pesado nunca trava o toque. A excecao e o que
//     tem PRAZO de tempo real (o som): ver fundo_def_t.prioridade;
//   - VISIVEL SEMPRE: enquanto roda, uma notificacao NOTIF_ESTADO com o nome
//     dela (pastilha cinza na barra). Nada roda escondido do usuario - o
//     fundo de trabalho curto (aviso_ms) aparece so se passar do prazo;
//   - ENERGIA somada: o perfil declarado entra no perfil efetivo do aparelho
//     (junto do app da tela, ou da home) enquanto ela rodar - WiFi pedido
//     aqui fica de pe com qualquer app na tela e em repouso;
//   - PARADA LIMPA: pedir para parar ACORDA o loop (fundo_esperar volta na
//     hora) e o sistema espera ele sair antes de chamar ao_parar();
//   - QUEM PARA: a janela, o console ("fundo parar <nome>") e O USUARIO, pelo
//     X do cartao na central de avisos (tocar a barra). Ver o contrato abaixo.
//
// -------------------------------------------------------------------------
// O CONTRATO DA PARADA - o usuario manda
// -------------------------------------------------------------------------
// Toda parte de fundo aparece na central de avisos, na faixa "Em segundo
// plano", com um X. O X e do SISTEMA: nenhum app escreve nada para te-lo, e
// nenhum app pode recusar. Primeiro toque: "Parar?"; o segundo, em 3 s, para.
// Midia (kernel/midia.h) ganha o mesmo X no miniplayer, no lugar do cartao.
//
// O que o app garante, em troca:
//   - o loop sai logo depois do pedido (fundo_esperar/fundo_ceder voltam
//     false; espera longa sem eles atrasa a parada);
//   - TUDO que precisa sobreviver e salvo no ao_parar() (ou antes): ele roda
//     na interface depois que o loop saiu, sempre - inclusive quando quem
//     parou foi o usuario;
//   - parar no meio nao corrompe nada (arquivo fechado a cada escrita, ou
//     fechado no ao_parar). A janela pode estar fechada e nao e avisada.
// E o que o sistema garante: o pedido nao congela a tela (a parada do X pede
// e segue; quem recolhe e o kernel quando o loop sai), e a pastilha mostra
// "parando..." ate la. Passou de 3 s sem sair: a vaga fica "abandonada" e e
// limpa quando o loop por fim sair.
//
// Parte de fundo esquecida ocupa vaga e gasta energia sem ninguem ver: por isso
// o sistema FECHA sozinho a que fica OCIOSA (ver O SUPERVISOR, abaixo) - o app nao precisa
// contar o tempo dele.
//
// -------------------------------------------------------------------------
// O SUPERVISOR - classes, vagas, fila, memoria, ocioso e travado
// -------------------------------------------------------------------------
// O kernel cuida do conjunto (fundo_manter(), na interface - a unica tarefa
// que muda vagas). O app so declara o que e (fundo_def_t) e da sinais.
// Desenho e numeros: docs/SUPERVISOR_FUNDO.md.
//
// CLASSES E VAGAS
//   FUNDO_TRABALHO (padrao): ate FUNDO_MAX (4) vagas, compartilhadas.
//   FUNDO_MIDIA (a Musica): 1 vaga PROPRIA, fora das 4. So fecha por falta de
//                 PSRAM (os buffers dela sao PSRAM; fechar por RAM interna
//                 irrita o usuario sem ajudar).
//                 UMA MIDIA POR VEZ (Musica, Radio): pedir uma midia com a vaga
//                 ocupada por OUTRA definicao pede a parada da que esta la
//                 (o caminho do X da central, sem esperar, motivo usuario) e o
//                 pedido novo vai para a fila: so liga depois que o laco antigo
//                 SAIU e o ao_parar dele rodou. Vaga "abandonada" (laco preso):
//                 o novo espera e nao liga por cima. A mesma definicao segue
//                 FUNDO_JA_RODANDO. sistema_fundo_iniciar (sem fila) tambem
//                 pede a parada da outra, mas devolve false: quem quer a vez
//                 na fila usa sistema_fundo_ligar ou sistema_fundo_pedir.
//
// ADMISSAO - antes de ligar, o sistema mede na hora:
//   - ha vaga da classe? (senao FUNDO_SEM_VAGA);
//   - o nivel de memoria (services/tab5_memoria): trabalho so liga em NORMAL,
//     midia liga em NORMAL ou ATENCAO, e em CRITICO nada liga;
//   - RAM interna livre >= pilha + 80 KB e maior bloco >= pilha + 16 KB;
//   - depois do ao_iniciar() mede de novo: se a memoria piorou demais, chama o
//     ao_parar() e recusa. Por isso o app NAO declara quanto gasta - mede-se.
//   Falhando por vaga ou memoria: sistema_fundo_iniciar() devolve false;
//   sistema_fundo_ligar() e sistema_fundo_pedir() ENFILEIRAM (ate 120 s, a
//   pastilha mostra "na fila") e ligam na ordem de chegada quando couber.
//
// SOB PRESSAO DE MEMORIA (nivel ATENCAO ou CRITICO)
//   - ATENCAO/CRITICO: o app da tela recebe AVISO_MEMORIA e os servicos com
//     cache soltam (tab5_memoria_ao_apertar). Trabalho novo vai para a fila.
//   - CRITICO: o sistema FECHA UM por vez (a cada 2 s, medindo de novo), sem
//     esperar - o mesmo caminho do X da central: primeiro os trabalhos
//     ociosos (mais de 60 s sem atividade), depois o trabalho mais novo, e a
//     midia so se o que falta e PSRAM. A pastilha avisa "fechado: pouca
//     memoria". Por isso o ao_parar() tem que aguentar memoria baixa e salvar
//     o que precisa sobreviver, como em qualquer parada.
//
// OCIOSO - sem ATIVIDADE por 'ocioso_s' (padrao 300 s), o sistema fecha a
//   parte de fundo e avisa "fechado: sem uso". ATIVIDADE e o que o app marca
//   com fundo_atividade(f): "fiz trabalho util agora" (gravou um ponto, tocou
//   um bloco, processou um dado). fundo_estado() NAO conta: a Musica publica o
//   segundo a cada segundo mesmo pausada. Parte que nunca fica ociosa de
//   verdade: ocioso_s = FUNDO_NUNCA.
//
// TRAVADO - sem SINAL DE VIDA por 'travado_s' (padrao 60 s), a pastilha vira
//   "nao responde" (e log de erro). So AVISO: nada mata a tarefa nem libera a
//   vaga (ver tarefa_app.h). Sinal de vida e qualquer chamada do loop:
//   fundo_esperar, fundo_ceder, fundo_rodando, fundo_estado, fundo_atividade -
//   e a espera de fundo_esperar(f, ms) so conta depois de 'ms'. Um loop que
//   pode ficar MAIS de 60 s dentro de uma unica chamada (um comando longo)
//   declara travado_s = FUNDO_NUNCA ou um prazo maior.
//
// -------------------------------------------------------------------------
// O CONTRATO DO LOOP (corpo)
// -------------------------------------------------------------------------
//   static void meu_laco(fundo_t* f) {
//       while (fundo_esperar(f, 5000)) {       // dorme 5 s; false = pare
//           ...trabalho com esperas LIMITADAS...
//           fundo_estado(f, n, "42 envios");    // o texto da pastilha
//       }
//   }                                           // retornou: o sistema limpa
//
//   - NUNCA espere para sempre (portMAX_DELAY): o pedido de parada precisa
//     conseguir chegar. Espera de verdade e fundo_esperar().
//   - Loop de CALCULO (sem esperar nada) chama fundo_ceder(f) a cada volta:
//     sem isso a tarefa ocupa o core inteiro, o IDLE dele nunca roda, o
//     watchdog dispara e o aparelho nao dorme. fundo_ceder so cede de fato
//     a cada ~20 ms, entao pode ser chamado em loop apertado.
//   - O loop NAO desenha. O que a janela precisa mostrar, o fundo guarda em
//     estado proprio (protegido) e a janela le por copia - igual servico.
//   - Memoria do fundo e do fundo: estatica ou alocada no ao_iniciar() e
//     liberada no ao_parar(). NUNCA um buffer da janela - ela pode fechar a
//     qualquer momento.
//   - Retornar do loop sozinho (terminou o trabalho) e permitido: o sistema
//     percebe e limpa como numa parada pedida.
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "tab5_power.hpp"
#include "notificacao.h"

#define FUNDO_MAX 4   // partes de fundo de TRABALHO rodando ao mesmo tempo (a midia tem a vaga dela)
// Lugares da fila. Maior que as vagas: todo pedido de outra tarefa (console,
// servidor web) passa por ela antes de ligar, e 6 pedidos de uma vez nao podem
// dar "fila cheia" com 4 vagas e 2 esperando (medido no aparelho, 16/11).
#define FUNDO_FILA_N 8
// Tamanho para quem recebe sistema_fundo_listar(): as vagas de trabalho, a da
// midia e os pedidos na fila.
#define FUNDO_LISTA_MAX (FUNDO_MAX + 1 + FUNDO_FILA_N)
// Em ocioso_s / travado_s: "nunca" (desliga a regra).
#define FUNDO_NUNCA UINT32_MAX

typedef enum {
  FUNDO_TRABALHO = 0,   // padrao: uma das FUNDO_MAX vagas
  FUNDO_MIDIA    = 1,   // vaga propria (a Musica)
} fundo_classe_t;

typedef struct fundo_s fundo_t;
typedef void (*fundo_corpo_t)(fundo_t* f);

typedef struct {
  const char*   nome;       // literal: nome da tarefa (<=15), da notificacao e nas listas
  fundo_corpo_t corpo;
  uint32_t      pilha;      // bytes; 0 = 4096
  tab5_perfil_t perfil;     // o que precisa LIGADO enquanto roda (soma no perfil efetivo)
  // Opcionais. Rodam na tarefa de quem pediu (a interface, na pratica).
  bool (*ao_iniciar)(void); // prepara o estado; false = recusa ligar
  void (*ao_parar)(void);   // depois que o loop saiu: fecha e libera
  bool (*com_som)(void);    // preferencia de beep da notificacao; nullptr = com som; fundo_silencioso = nunca
  // A PASTILHA SO DEPOIS DE aviso_ms RODANDO (0 = na hora). Para o fundo de
  // trabalho curto e frequente (um comando do Terminal): o que termina antes
  // nao pisca na barra; o que demora aparece, com o X, como qualquer fundo.
  uint32_t aviso_ms;
  // PRIORIDADE DA TAREFA (0 = a padrao, 1). So para quem tem PRAZO e trabalho
  // CURTO por volta: o som da Musica. Na 1 ele perdia a vez para a captura da
  // camera (3) e a interface (4), que juntas ocupam os dois nucleos, e o
  // alto-falante secava. Acima da interface so cabe um laco que faz uma
  // fracao do seu tempo e DORME (decodifica um bloco e espera a fila) - um
  // laco de calculo aqui trava o toque.
  uint32_t prioridade;
  // Os tres campos abaixo ficam no fim: zero = o padrao, e quem nao os cita
  // continua valendo como antes.
  fundo_classe_t classe;    // FUNDO_TRABALHO (0) ou FUNDO_MIDIA
  uint32_t ocioso_s;        // sem atividade por tanto tempo, fecha (0 = 300 s; FUNDO_NUNCA = nunca)
  uint32_t travado_s;       // sem sinal de vida por tanto tempo, "nao responde" (0 = 60 s; FUNDO_NUNCA)
} fundo_def_t;

// O que aconteceu com um pedido de ligar.
typedef enum {
  FUNDO_LIGOU,          // rodando
  FUNDO_NA_FILA,        // sem vaga ou memoria agora: espera (ate 120 s) e liga sozinho
  FUNDO_SEM_MEMORIA,    // nao cabe (nivel de memoria, RAM, maior bloco ou depois do ao_iniciar)
  FUNDO_SEM_VAGA,       // as vagas da classe estao ocupadas
  FUNDO_RECUSOU,        // o ao_iniciar() disse que nao (ou a descricao e invalida)
  FUNDO_JA_RODANDO,     // ja esta numa vaga (rodando ou saindo)
} fundo_resultado_t;

// ---- para a janela (e qualquer um) -----------------------------------------
// So na interface. Sem fila: true so se LIGOU (false: ja rodando, sem vaga,
// sem memoria ou recusou - sem memoria, a barra diz "Pouca memoria para X").
bool sistema_fundo_iniciar(const fundo_def_t* d);
// So na interface. Como o iniciar, mas sem vaga ou sem memoria ENTRA NA FILA
// (FUNDO_NA_FILA) e liga na ordem de chegada quando couber.
fundo_resultado_t sistema_fundo_ligar(const fundo_def_t* d);
bool sistema_fundo_parar(const fundo_def_t* d);     // ESPERA o loop sair (ate 3 s)
bool sistema_fundo_ativo(const fundo_def_t* d);
// LIGAR DE QUALQUER TAREFA, sem esperar (o servidor web rodando um comando do
// Terminal): a interface liga na volta seguinte. Se o mesmo fundo ainda esta
// numa vaga (saindo), o pedido espera ele sair e liga de novo - e o que o
// laco que "sai quando a fila seca" precisa. Pedir de novo o que ja foi
// pedido e o mesmo pedido. Da interface, liga na hora se a vaga estiver livre.
// Sem vaga ou sem memoria, o pedido espera NA FILA (ate 120 s; depois desiste e
// avisa). false = fila cheia (FUNDO_MAX pedidos ja esperando).
bool sistema_fundo_pedir(const fundo_def_t* d);

typedef enum {
  FUNDO_E_RODANDO,   // numa vaga, rodando
  FUNDO_E_NA_FILA,   // pedido esperando vaga ou memoria
  FUNDO_E_PARANDO,   // parada pedida, o loop ainda nao saiu
  FUNDO_E_TRAVADO,   // sem sinal de vida (so aviso; a vaga segue ocupada)
} fundo_estado_t;

typedef struct {
  const char*    nome;
  uint32_t       ha_s;                  // rodando ha quantos segundos (na fila: esperando ha quantos)
  char           resumo[NOTIF_RESUMO];  // o ultimo fundo_estado() ("na fila" para quem espera)
  fundo_estado_t estado;
  fundo_classe_t classe;
  uint32_t       sem_atividade_s;       // desde o ultimo fundo_atividade()
} fundo_info_t;
// Lista as vagas em uso e depois os pedidos na fila. 'max' ate FUNDO_LISTA_MAX.
int  sistema_fundo_listar(fundo_info_t* out, int max);
// Pede a parada pelo NOME, de qualquer tarefa, SEM ESPERAR (o X da central e
// o console usam esta): o kernel para de verdade no proprio laco. Tambem tira
// da fila o pedido que ainda espera.
bool sistema_fundo_parar_nome(const char* nome);
// ACORDAR O LACO: tira o laco que dorme em fundo_esperar(), de qualquer tarefa e sem
// esperar. Quem deixa um pedido para o laco (play, pausa, pular) chama isto
// DEPOIS de gravar o pedido: o laco acorda, ve o pedido e atende na hora. Assim
// o laco parado pode dormir longo, em vez de acordar varias vezes por segundo
// so para perguntar se ha pedido. Sem o fundo numa vaga, nao faz nada. Se o
// laco nao estava dormindo, a proxima espera dele volta logo uma vez (inofensivo).
void sistema_fundo_acordar(const fundo_def_t* d);

// Para o .com_som de quem nunca bipa (a pastilha so mostra): uma funcao so,
// em vez de cada servico escrever o seu "return false".
bool fundo_silencioso(void);

// ---- para o loop ----------------------------------------------------------
bool fundo_esperar(fundo_t* f, uint32_t ms);   // dorme ate ms; false = pediram para parar
bool fundo_ceder(fundo_t* f);                  // loop de calculo; false = pediram para parar
bool fundo_rodando(const fundo_t* f);
void fundo_estado(fundo_t* f, int quantidade, const char* resumo);   // sinal de vida, mas NAO atividade
// "Fiz trabalho util agora": zera o relogio do ocioso (e e sinal de vida).
void fundo_atividade(fundo_t* f);

// ---- para o kernel --------------------------------------------------------
void fundo_somar_perfil(tab5_perfil_t& p);   // chamado por sistema_impor_preferencias()
void fundo_manter(void);                     // no loop da interface: limpa quem terminou sozinho,
                                             // atende a fila, fecha ocioso/por memoria, marca travado,
                                             // reaplica o perfil quando o conjunto mudou
