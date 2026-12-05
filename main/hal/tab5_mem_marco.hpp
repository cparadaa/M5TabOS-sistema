#pragma once
#include <stdint.h>

// EXTRATO DA RAM INTERNA - quem comeu quanto.
//
// O monitor ve a RAM cair, mas nao sabe POR QUE: "80 KB livres" nao diz se foi
// o painel, o SDIO do C6, o NimBLE ou uma tarefa nova. Cada marco anota a RAM
// interna livre naquele ponto e a diferenca para o marco anterior - como um
// extrato bancario. Os marcos ficam no boot (main.cpp, sistema_iniciar) e na
// subida de cada radio/servico; o comando "mem" do console imprime a tabela, e
// cada marco tambem sai no log (tag "mem").
//
// Pode ser chamado de qualquer tarefa, a qualquer momento, inclusive antes do
// tab5_monitor_iniciar. Nao aloca nada. Nao chamar de ISR.
#define MEM_MARCOS_N 40

typedef struct {
  uint32_t ms;            // uptime em ms
  uint32_t livre;         // RAM interna livre (bytes)
  uint32_t maior_bloco;   // maior bloco interno livre
  uint32_t minimo;        // menor RAM interna livre ja vista ate aqui: abaixo de
                          // 'livre' = pico temporario DENTRO da etapa (some no delta)
  int32_t  delta;         // livre - livre do marco anterior (negativo = consumiu)
  char     etapa[28];
} mem_marco_t;

void tab5_mem_marco(const char* etapa);

// Copia os marcos, do primeiro ao ultimo. Devolve quantos.
int tab5_mem_extrato(mem_marco_t* out, int max);
