// Listar uma pasta direto pelo FatFs: f_readdir ja traz tamanho e data de cada
// entrada (o readdir do VFS nao traz, e um stat() por arquivo relia o diretorio).
// 'drive' e o numero do drive do FatFs (0, 1...); 'rel' e o caminho dentro do disco,
// sem a raiz do VFS ("" ou "Music/Rock"). Chama 'cb' para cada entrada (o FatFs nao
// devolve "." e ".."); cb devolve false para parar. Devolve quantas entradas passou
// para cb, ou -1 se a pasta nao abriu. O disco tem que estar montado por quem chama.
#pragma once

#include <stdint.h>
#include <stdbool.h>

typedef bool (*tab5_fat_entrada_t)(const char* nome, bool pasta, uint64_t bytes, int64_t data, void* ctx);

int tab5_fat_listar(int drive, const char* rel, tab5_fat_entrada_t cb, void* ctx);

// A TABELA DE DRIVES DO FATFS (ADR-002 fase 2, U3) - dona unica.
//
// O FatFs numera os discos montados (0:, 1:, ...). Escolher o numero
// (ff_diskio_get_drive) e registrar o disco nele (ff_diskio_register) sao dois
// passos SEM trava no IDF, e o esp_vfs_fat_sdmmc_mount do cartao faz o
// card_init (~65 ms) entre os dois. Se o pendrive montar nessa janela, os dois
// pegam o mesmo numero e o cartao apaga o registro do pendrive.
//
// Quem monta ou desmonta um FAT (hal/tab5_sd, services/tab5_usb) faz isso entre
// travar e soltar. Ordem das travas: a do dono do disco (s_mutex do cartao)
// ANTES desta; nunca o contrario. Bloqueia: fora da tarefa de interface.
void tab5_fat_drives_travar(const char* quem);   // 'quem' para as medidas ("cartao", "pendrive")
void tab5_fat_drives_soltar(void);

// Medidas da trava (console 'cartao medidas').
typedef struct {
  uint32_t vezes;
  uint32_t maior_espera_ms;
  uint32_t maior_posse_ms;
  char     posse_quem[16];   // quem segurou a maior posse
} tab5_fat_drives_med_t;
void tab5_fat_drives_medidas(tab5_fat_drives_med_t* out);
