// MODO DA TELA/ENERGIA (ADR-004 fase 2). Um estado so, atomico, para todo o sistema.
//   ACORDADO  tela acesa, painel montado (unico estado em que se pode desenhar)
//   ENTRANDO  a ui esta apagando: app e camera avisados, painel sendo desmontado
//   REPOUSO   tela apagada; o sono leve pode estar ligado
//   SAINDO    a ui esta acordando: painel sendo remontado
// tab5_power_em_repouso() == (modo != ACORDADO): quem so pergunta "posso
// desenhar / a tela esta acesa?" ve ENTRANDO e SAINDO como repouso (B7).
// QUEM ESCREVE: so kernel/energia.cpp, na tarefa ui (guarda no pipeline, commit 7).
#pragma once
#include <stdint.h>

typedef enum : uint8_t {
  TAB5_MODO_ACORDADO = 0,
  TAB5_MODO_ENTRANDO,
  TAB5_MODO_REPOUSO,
  TAB5_MODO_SAINDO,
} tab5_modo_t;

tab5_modo_t tab5_power_modo(void);                    // qualquer tarefa
const char* tab5_power_modo_nome(tab5_modo_t m);      // "ACORDADO", "ENTRANDO", "REPOUSO", "SAINDO"
void        tab5_power_modo_definir(tab5_modo_t m);   // SO kernel/energia.cpp
