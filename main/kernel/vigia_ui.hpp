// VIGIA DA INTERFACE - o que pega a tarefa ui presa mesmo com o sono leve.
//
// O Task Watchdog depende do timer do chip, que pode ficar parado enquanto o
// chip dorme. O esp_timer acorda o chip do sono leve; por isso o vigia mora
// nele. Se a ui passar de 30 s sem fechar uma volta, o vigia chama
// esp_system_abort(): vira panico, core dump na flash e reinicio.
#pragma once

#include <stdint.h>

// Cria e liga o timer (5 s). Chamar no inicio da tarefa ui, uma vez.
//  volta_ms: instante (esp_timer, ms) em que a ultima volta da ui terminou;
//            0 = ainda nao fechou nenhuma (o vigia espera).
//  etapa:    onde esta o nome da etapa atual da ui (so para a mensagem).
void vigia_ui_iniciar(const volatile uint32_t* volta_ms, volatile const char* const* etapa);

// Pausa/retoma o vigia. Para quem precisar parar a ui de proposito por mais
// de 30 s. Ao retomar, a contagem recomeca do zero.
void vigia_ui_pausar(bool pausar);
