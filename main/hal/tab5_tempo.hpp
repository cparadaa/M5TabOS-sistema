#pragma once
// RELOGIO MONOTONO do HAL - so depende do esp_timer, por isso mora aqui
// (o services/tab5_hora.hpp inclui este arquivo).
#include <stdint.h>
#include "esp_timer.h"

// RELOGIO MONOTONO, em ms desde o boot - para medir intervalos, nunca para
// mostrar hora. Um so para o sistema inteiro (eram oito copias locais, metade
// pelo tick do FreeRTOS e metade pelo esp_timer). Da a volta em ~49 dias:
// compare sempre por diferenca (agora - antes), nunca por maior/menor.
static inline uint32_t tab5_agora_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
