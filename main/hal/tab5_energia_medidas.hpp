// MEDIDAS DE ENERGIA (ADR-004, fase 1, item 0) - so MEDE, nada muda de comportamento.
//
// Responde com numeros, antes de mexer em qualquer coisa:
//   - quanto do repouso o chip passa mesmo em sono leve (e quantos sonos);
//   - a corrente media (INA226) no repouso e desde que se zerou;
//   - quanto tempo vai do toque ate a luz acender.
//
// As medidas ficam so na RAM (nada de NVS) e valem em duas janelas:
//   "repouso atual": comeca em tab5_energia_marcar_repouso(true);
//   "desde zerar":   comeca no boot ou em tab5_energia_zerar().
//
// O sono leve e medido pelos callbacks do IDF (CONFIG_PM_LIGHT_SLEEP_CALLBACKS).
// Sem essa opcao no sdkconfig, o modulo compila mas imprime "medida desligada".
//
// Quem fala com este modulo: main.cpp (iniciar), kernel/core (repouso e toque),
// o tique de 1 s que ja le o INA226 (corrente) e o console ('energia quem|medidas').
#pragma once

#include <stdint.h>
#include <stdbool.h>

// Registra os callbacks de sono leve. Chamar UMA vez, depois do esp_pm_configure inicial.
void tab5_energia_medidas_iniciar(void);

// O core avisa ao entrar (true) e ao sair (false) do repouso.
// Ao entrar, fotografa os contadores: abre a janela "repouso atual".
void tab5_energia_marcar_repouso(bool entrou);

// Sonos leves desde que a janela do repouso atual abriu (0 fora do repouso).
uint32_t tab5_energia_sonos_no_repouso(void);

// Uma amostra de corrente em mA (sinal do INA226: negativo = descarregando).
// Chamada 1x/s por quem ja le o INA226 - aqui nao ha leitura nova.
void tab5_energia_anotar_mA(float mA);

// Tempo, em microssegundos, do inicio do acordar ate a luz acender.
void tab5_energia_anotar_toque_luz(uint32_t us);

// Imprime tudo no console (stdout).
void tab5_energia_imprimir(void);

// Abre a janela "desde zerar" de novo.
void tab5_energia_zerar(void);

// Ha quanto tempo o modo atual (acordado ou repouso) comecou, em ms.
uint32_t tab5_energia_desde_transicao_ms(void);
