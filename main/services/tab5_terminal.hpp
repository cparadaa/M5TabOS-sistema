// TERMINAL - a sessao de comandos do aparelho, para a tela (app Terminal) e
// para quem mais quiser (Berry, amanha o SSH).
//
// O QUE E. Os comandos SAO os do console serial (console.cpp): 'help', 'ls',
// 'cd', 'cat', 'ping', 'wifi', 'ble', 'berry', 'mem', 'tarefas'... uma tabela
// so, com a ajuda junto. O console ganhou a ideia de SESSAO (a pasta atual e o
// Ctrl+C de quem digita - console_sessao_t); este servico e a sessao da tela.
// Nada de comando duplicado: o que entrar no console aparece aqui, e vice-versa.
//
// COMO A SAIDA CHEGA AQUI. No ESP-IDF o stdout e de cada tarefa. A tarefa que
// roda os comandos troca o dela por um FILE* (funopen) que guarda o texto em
// linhas - os comandos continuam com o printf de sempre, sem saber.
//
// RODA POR TRAS. Cada linha roda numa PARTE DE FUNDO do sistema (kernel/
// fundo.h): fechar o app nao para o comando. O que passa de 3 s ganha a
// pastilha "Terminal" (com o comando) e o X da central interrompe; o curto
// nao pisca na barra. Sem comando, nao ha tarefa nenhuma: o fundo sai quando
// a fila seca e a vaga do pool volta a dormir.
//
// MEMORIA. As linhas (TERM_LINHAS x 128 B, ~51 KB, por console) ficam na PSRAM e
// so existem depois da primeira abertura; ficam vivas com o app fechado (voltar
// mostra o que estava la). Fila, historico e estado: PSRAM tambem. Na RAM
// interna, so a trava e a pilha emprestada do pool enquanto um comando roda.
//
// QUEM CHAMA: qualquer tarefa - a tela (app Terminal) e o navegador do PC
// (services/tab5_terminal_web) mandam linhas para a MESMA sessao. O comando
// roda numa parte de fundo que o kernel liga na interface
// (sistema_fundo_pedir).
//
// ATE 3 CONSOLES (TERM_INST), independentes: cada um com a sua fila, saida,
// historico, Ctrl+C, pasta atual e parte de fundo, rodando ao mesmo tempo.
// Todas as funcoes recebem o indice 't' do console:
//   - 0 = o do aparelho (app Terminal) e a primeira aba do navegador; existe
//         sempre e nunca e liberado;
//   - 1 e 2 = extras, para as outras abas: tab5_terminal_reservar() entrega um,
//         e ele volta a ficar livre quando ninguem consulta a saida dele ha 60 s
//         (e nada roda, espera ou pergunta nele) ou em tab5_terminal_soltar().
// Indice invalido ou console livre: as funcoes nao fazem nada (false, 0, -1).
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define TERM_LINHA_MAX  126   // bytes de UMA linha guardada; mais longa continua na seguinte
#define TERM_LINHAS     400   // as que ficam na tela; a mais antiga sai
#define TERM_ENTRADA    192   // uma linha digitada (o limite do console)
#define TERM_INST       3     // consoles independentes (0 = o do aparelho)
#define TERM_PRAZO_MS   60000 // console extra sem ninguem olhando por este tempo volta a ficar livre

typedef enum {
  TERM_SAIDA = 0,    // o que o comando escreveu
  TERM_COMANDO,      // a linha digitada, com o prompt
  TERM_AVISO,        // o proprio terminal ("^C", "na fila")
} term_tipo_t;

// Entrega um console extra (1 ou 2), ja aberto e com a saudacao. -1 = sem vaga
// (ou sem memoria). Quem pede deve consultar a saida (tab5_terminal_versao)
// pelo menos a cada poucos segundos: sem isso o prazo de 60 s o devolve.
int  tab5_terminal_reservar(void);
// Devolve um console extra na hora, se nada roda, espera ou pergunta nele
// (senao fica para o prazo). O console 0 nao e liberado.
void tab5_terminal_soltar(int t);
// O console 't' existe (o 0 sempre; um extra so enquanto reservado).
bool tab5_terminal_ativo(int t);

// Prepara a sessao do console 't' (as linhas na PSRAM e a saudacao). false =
// sem memoria, ou console invalido/livre.
bool tab5_terminal_abrir(int t);
// O app avisa que a tela abriu/fechou. Fechado, as linhas so saem se a memoria
// apertar (e ninguem usar o Terminal); aberto, nunca.
void tab5_terminal_tela(int t, bool aberta);
// Quantos caracteres cabem numa linha de quem esta olhando (a tela do app mede
// ao desenhar). A ajuda dos comandos se arruma nessa largura. 0 = nao sabe.
void tab5_terminal_colunas(int t, int colunas);

// Roda a linha (ou poe na fila, se outro comando esta rodando). false = fila cheia.
bool tab5_terminal_enviar(int t, const char* linha);
// Ctrl+C: o comando que roda para na proxima pergunta (console_interrompido).
void tab5_terminal_interromper(int t);
// Poe uma linha pronta na saida (texto de fora do console: o que a sessao SSH
// mostrou, por exemplo). Quebra se passar de TERM_LINHA_MAX. Console livre: nada.
void tab5_terminal_acrescentar(int t, const char* texto, term_tipo_t tipo);
bool tab5_terminal_ocupado(int t);          // rodando ou com fila
void tab5_terminal_limpar(int t);           // a tela vazia (o comando 'clear' faz o mesmo)

// LEITURA, para desenhar. versao muda a cada texto novo; i = 0 e a mais antiga.
// Perguntar a versao e o sinal de que alguem olha o console (renova o prazo).
uint32_t tab5_terminal_versao(int t);
int      tab5_terminal_linhas(int t);
// O NUMERO ABSOLUTO da linha i = 0 (as linhas sao numeradas desde o boot; a
// mais antiga que sai do anel e o 'clear' fazem este numero subir). Quem le de
// longe (o navegador) pede so o que passou do que ja tem.
uint32_t tab5_terminal_primeira(int t);
// A linha de numero ABSOLUTO 'abs' (a mesma linha sempre, mesmo com o anel
// andando; so a ultima ainda cresce). -1 = ja saiu do anel ou ainda nao existe.
int      tab5_terminal_linha_abs(int t, uint32_t abs, char* out, size_t n, term_tipo_t* tipo);
int      tab5_terminal_tamanho(int t, int i);     // bytes da linha i (0 se nao ha)
int      tab5_terminal_linha(int t, int i, char* out, size_t n, term_tipo_t* tipo);   // -1 = nao ha
void     tab5_terminal_prompt(int t, char* out, size_t n);   // "/sdcard/Música $ ", ou a pergunta do comando
// O comando que roda esta lendo uma linha (console_ler_linha): o que se
// digitar e dele. 'oculto' = senha (a tela mascara).
bool     tab5_terminal_lendo(int t, bool* oculto);
// O que foi digitado antes: k = 0 e o ultimo. false = nao ha tantos.
bool     tab5_terminal_historico(int t, int k, char* out, size_t n);
