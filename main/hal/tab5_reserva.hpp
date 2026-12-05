// O diario de gravacoes adiadas na flash interna - ver hal/reserva_nucleo.hpp
// para o formato e as regras, e hal/tab5_sd.hpp para QUANDO ele e usado (o
// cartao emprestado ao computador). Quem fala com isto e so o tab5_sd.
//
// Mora na particao "reserva" (partitions.csv): 2 MB depois do app. Fica
// vazio quase sempre - so tem registros enquanto o cartao esta fora, e e
// apagado assim que eles vao para o cartao. O desgaste e desprezivel: alguns
// KB por uso do pendrive, contra ~100 mil apagamentos por setor.
//
// Seguro de qualquer tarefa (uma trava por dentro) e de qualquer pilha: com a
// pilha de quem chama na PSRAM, a flash e acessada numa pilha interna
// emprestada (ver A FLASH SO DE PILHA INTERNA em tab5_reserva.cpp).
#pragma once

#include "reserva_nucleo.hpp"

// Acha a particao e varre o que ficou de antes (um reinicio no meio do
// pendrive). Chamar uma vez no boot, antes de qualquer gravacao.
bool tab5_reserva_iniciar(void);

bool tab5_reserva_gravar(const reserva_reg_t* reg);

// Ha registros esperando para ir ao cartao.
bool tab5_reserva_pendente(void);

// Aplica os pendentes em ordem (ver reserva_aplicar). Devolve quantos.
int  tab5_reserva_aplicar(reserva_aplicar_fn fn, void* ctx);

// Ocupacao, para a tela: bytes usados, tamanho, registros pendentes.
void tab5_reserva_uso(uint32_t* usado, uint32_t* total, uint32_t* pendentes);
