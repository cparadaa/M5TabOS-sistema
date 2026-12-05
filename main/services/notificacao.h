// NOTIFICACAO - servico do sistema, nao remendo de aplicativo.
//
// -------------------------------------------------------------------------
// POR QUE ISTO EXISTE
// -------------------------------------------------------------------------
// A barra de status chamava tab5_mesh_nao_lidas() diretamente. Funcionava, e
// era uma divida: o SISTEMA conhecia um SERVICO pelo nome. O segundo app que
// precisasse avisar alguma coisa - um alarme de bateria, um download pronto,
// um GPS que perdeu o fix - teria que ser costurado no mesmo lugar, com o mesmo
// if. Ao quinto, a barra de status seria uma lista de casos especiais e mexer
// nela viraria mexer em cinco modulos.
//
// Aqui a relacao inverte: quem tem novidade ANUNCIA, e o sistema so pergunta
// "ha algo?" sem saber de quem. O tab5_mesh some do sistema.cpp.
//
// -------------------------------------------------------------------------
// O MODELO: UMA FONTE, UM ESTADO
// -------------------------------------------------------------------------
// Cada servico (ou app) tem UMA fonte registrada e reescreve o estado dela
// quando quer. Guia de uso para quem publica: docs/ESCREVENDO_APPS.md, secao 8.2.
// Nao e queue de eventos, e ESTADO ATUAL - "tenho 3 mensagens, uma delas
// direta". Isso e de proposito:
//
//   - queue cresce sem limite quando ninguem consome; estado nao;
//   - avisar "3 mensagens" e mais util que tres avisos de "1 mensagem";
//   - quem gera sabe agregar melhor que quem exibe.
//
// -------------------------------------------------------------------------
// CONCORRENCIA
// -------------------------------------------------------------------------
// notif_publicar() e chamavel de QUALQUER tarefa - e o ponto, ja que quem tem
// novidade e o servico e nao a interface. A leitura acontece na tarefa de
// interface. O modulo se protege sozinho.
//
// O que ele NAO faz: desenhar. Notificacao nao sabe o que e uma tela.

#pragma once

#include <stdint.h>
#include <stdbool.h>

// 16: so as fontes fixas do sistema (Mesh, Bateria, USB, Arquivos...) ja
// chegam a 12; as outras 4 ficam para o que e passageiro (partes de fundo,
// apps Berry), que soltam a vaga ao terminar (ver notif_soltar).
#define NOTIF_MAX_FONTES  16
#define NOTIF_RESUMO      32
#define NOTIF_NOME        24   // o nome e COPIADO para a vaga (cabe o nome de um app Berry)

// Gravidade. A barra pinta pela PIOR fonte ativa - vermelho ganha de azul,
// porque uma coisa endereçada a voce nao e a mesma coisa que trafego passando.
typedef enum {
  NOTIF_ESTADO = 0,   // atividade em curso ("gravando trilha") - so aparece se nada mais tiver o que dizer
  NOTIF_INFO,         // acontecendo algo, nada exige voce
  NOTIF_ATENCAO,      // algo endereçado a voce, ou que vai atrapalhar em breve
  NOTIF_URGENTE,      // exige acao: bateria acabando, cartao cheio
} notif_nivel_t;

// Registra uma fonte e devolve o identificador, ou -1 se nao houver vaga.
// IDEMPOTENTE PELO NOME: registrar de novo um nome que ja existe
// devolve a MESMA vaga, COM O ESTADO QUE ELA TINHA. (Antes a vaga voltava
// zerada - e o Mesh, que se registra de novo a cada vez que o servico sobe
// por outra via, apagava o proprio aviso sem ninguem ter lido nada. Quem
// quer apagar publica 0; o registro nao decide isso por ele.) O Mesh se
// registra a cada vez que o servico sobe - e ele sobe de novo a cada sondagem
// do Grove. Antes, cada subida tomava uma vaga nova; na 8a nao havia mais
// vaga, s_notif virava -1 e toda mensagem dali em diante chegava sem aviso
// nenhum, ate reiniciar o aparelho.
//
// O nome e COPIADO (ate NOTIF_NOME-1 letras): a vaga pode viver mais que quem
// a registrou (um aviso pendente de um app Berry que ja fechou).
//
// Cada registro conta como UMA REFERENCIA a vaga (ver notif_soltar). Quem
// nunca solta - os servicos fixos, como o Mesh - fica com a vaga para sempre,
// que e o que eles querem; registrar varias vezes so soma referencias.
int notif_registrar(const char* nome);

// Devolve UMA referencia tomada por notif_registrar(): "nao guardo mais este
// id". E o que as partes de fundo e os apps Berry fazem ao terminar - eles
// tem nomes que vem e vao, e o registro nao pode encher com eles.
//
// A vaga NAO some na hora: so fica livre para OUTRO nome quando ninguem mais a
// segura (todas as referencias soltas) E nao ha aviso pendente (quantidade
// 0). Ate la ela aparece e se comporta como sempre, e registrar o mesmo nome
// de novo a recupera com o estado. Por isso o idioma "registrar, publicar,
// soltar" serve para um aviso avulso: o aviso segura a vaga enquanto existir.
//
// Depois de soltar, NAO use mais o id. Se usar, nao estraga nada: quando a
// vaga for reaproveitada o id antigo deixa de valer (ele leva a "geracao" da
// vaga) e publicar/silenciar/associar com ele simplesmente nao fazem nada.
void notif_soltar(int id);

// Publica o estado ATUAL da fonte. quantidade 0 apaga o aviso.
// 'resumo' pode ser nullptr quando nao houver texto util.
// O aviso fica ate a fonte publicar de novo (sem prazo).
void notif_publicar(int id, int quantidade, notif_nivel_t nivel, const char* resumo);

// O mesmo, com PRAZO: o aviso se apaga sozinho depois de 'prazo_ms' (0 = sem
// prazo, igual a notif_publicar). Serve para recado avulso, que nao pede nada
// do usuario e nao tem quem o limpe depois ("Musica fechado: sem uso").
// Publicar de novo recomeca a contagem (com prazo) ou a tira (sem prazo).
// Quem apaga e a leitura (notif_versao/notif_listar, na interface): nao ha
// tarefa nem timer so para isso, e quem le e quem precisa ver o aviso sumir.
void notif_publicar_prazo(int id, int quantidade, notif_nivel_t nivel, const char* resumo, uint32_t prazo_ms);

// QUAL APP ABRE quando o aviso e tocado na central de avisos (kernel/shell).
// Sem associar, vale o app com o MESMO NOME da fonte - o caso das partes de
// fundo (fundo.h), cujo nome ja e o do app. 'app_nome' e guardado como
// PONTEIRO: literal ou estatico. nullptr = o aviso nao abre nada.
void notif_associar_app(int id, const char* app_nome);

// Atalho para "nao tenho mais nada a dizer".
static inline void notif_limpar(int id) { notif_publicar(id, 0, NOTIF_INFO, nullptr); }

// Liga/desliga o AVISO SONORO desta fonte, e SO desta
// . Nao afeta
// quantidade/nivel/resumo: a fonte continua publicando e aparecendo na barra
// e na lista de ativas exatamente igual, so para de contar para o beep (ver
// notif_houve_novidade_sonora() abaixo). Quem grava a preferencia entre
// reinicios e o CHAMADOR (ver services/tab5_trilha.cpp e ajustes.h) - este modulo so
// guarda o estado EM RAM, do mesmo jeito que guarda quantidade/nivel.
void notif_silenciar(int id, bool silenciar);

// ---- leitura, para quem desenha -------------------------------------------

// Muda a cada publicacao que altere alguma coisa. A barra compara com o que ela
// desenhou por ultimo - e o que evita repintar a toa e, junto, o que garante
// que a novidade apareca na hora e nao no proximo 1% de bateria.
uint32_t notif_versao(void);

typedef struct {
  const char*   nome;         // aponta para a copia guardada na vaga (vale ate a proxima listagem)
  const char*   app;          // nome do app que o aviso abre (nullptr = nenhum)
  int           quantidade;
  notif_nivel_t nivel;
  char          resumo[NOTIF_RESUMO];
} notif_item_t;

// TODAS AS ATIVAS, na ordem em que a barra as mostra: o destaque primeiro
// (mais grave; no empate, a mais recente) e o resto na mesma regra. Devolve
// quantas copiou (ate 'max'). E o que a central de avisos e a tela de
// bloqueio listam - com mais de um app avisando, um so destaque e um "+N"
// escondiam justamente o que o usuario queria saber: DE QUEM.
int notif_listar(notif_item_t* saida, int max);

// ---- leitura, para quem toca som -------------------------------------------

// Verdadeiro se alguma fonte NAO SILENCIADA subiu de quantidade desde a
// ULTIMA chamada a esta funcao especifica - e a UNICA pergunta que quem toca
// o beep (kernel/core.cpp) precisa fazer; ele nao sabe, e nao precisa saber,
// quantas fontes existem ou os nomes delas. Chamar sempre no MESMO passo de
// tempo (hoje, a cada BARRA_MS) - e o que define "desde a ultima vez".
bool notif_houve_novidade_sonora(void);
