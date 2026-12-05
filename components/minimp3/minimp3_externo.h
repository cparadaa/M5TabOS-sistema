// O que o componente exporta alem do minimp3.h: o scratch de cada quadro
// (~16 KB) mora FORA da pilha (ver o remendo MINIMP3_SCRATCH_EXTERNO no
// minimp3.h). Quem decodifica chama minimp3_scratch_pegar() ANTES do primeiro
// mp3dec_decode_frame e minimp3_scratch_soltar() quando termina.
// O scratch e um so e e CONTADO: dois decodificadores (Musica e Radio) podem
// pegar ao mesmo tempo sem um liberar o do outro; o ultimo a soltar libera.
// Um decodificador por vez DECODIFICANDO (o buffer e compartilhado).
#pragma once
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

extern void* minimp3_scratch;
size_t minimp3_scratch_bytes(void);

// Aloca o scratch na PSRAM se o contador esta em 0 e conta mais um usuario.
// false = sem memoria (nada foi contado).
bool minimp3_scratch_pegar(void);
// Tira um usuario; no ultimo libera o scratch e zera o ponteiro.
void minimp3_scratch_soltar(void);

#ifdef __cplusplus
}
#endif
