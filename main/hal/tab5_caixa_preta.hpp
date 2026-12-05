// CAIXA-PRETA (diagnostico do ADR-004): reinicio por watchdog ao tirar o cabo (03/12/2026).
//
// O watchdog de hardware (codigo 7, CORE_MWDT) reinicia sem panico e sem core
// dump: o log do cartao morre antes e nao sobra pista. Aqui cada ponto
// suspeito anota o seu passo numa struct em RTC_NOINIT (sobrevive ao reset por
// watchdog). No boot seguinte, se o motivo foi travamento e o firmware e o
// mesmo, o ultimo passo de cada ponto e impresso num unico aviso.
//
// As escritas sao so stores de palavra: sem log, sem trava, de qualquer tarefa.
// Os textos de passo DEVEM ser literais (ponteiros para a flash valem entre
// boots do MESMO ELF - por isso a struct guarda 4 bytes do SHA do app).
#pragma once
#include <stdint.h>
#include "esp_attr.h"

void tab5_cx_etapa(const char* etapa);               // passo do laco da ui (core.cpp, ETAPA)
void tab5_cx_modo(uint8_t modo);                     // modo de energia (tab5_modo_t)
void tab5_cx_aviso(uint8_t aviso, int8_t ouvinte);   // aviso de energia; ouvinte em execucao (-1 = nenhum)
void IRAM_ATTR tab5_cx_sono(uint8_t dentro);         // 1 = entrou no sono leve, 0 = saiu (IRAM-safe)
void tab5_cx_pedido(uint8_t tipo, bool sim);         // ultimo energia_pedir (grava o nome da tarefa)
void tab5_cx_usb(const char* passo);                 // passo do USB/pendrive (literal)
void tab5_cx_c6(const char* passo);                  // passo do enlace com o C6 (literal)
void tab5_cx_pm(uint8_t dentro);                     // 1 = dentro do esp_pm_configure

// No boot: imprime a caixa do reinicio anterior (se foi travamento) e a rearma.
void tab5_caixa_preta_boot(void);
// O conteudo atual (vivo), para o comando de console 'energia caixa'.
void tab5_caixa_preta_imprimir(void);
