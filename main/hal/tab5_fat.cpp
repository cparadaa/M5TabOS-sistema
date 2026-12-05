#include "tab5_fat.hpp"
#include "ff.h"
#include "tab5_mutex.hpp"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include <stdio.h>
#include <string.h>
#include <time.h>

// Data e hora do FAT (fdate/ftime) para time_t, do mesmo jeito que o VFS FAT do
// IDF faz no stat (vfs_fat.c, update_stat_struct): assim a data fica identica.
//   fdate: ano desde 1980 (7 bits) | mes (4) | dia (5)
//   ftime: hora (5) | minuto (6) | segundos/2 (5)
static int64_t data_do_fat(WORD fdate, WORD ftime)
{
  struct tm tm = { };
  tm.tm_mday  = fdate & 0x1F;
  tm.tm_mon   = ((fdate >> 5) & 0x0F) - 1;   // tm_mon comeca em zero
  tm.tm_year  = (fdate >> 9) + 80;           // tm_year conta desde 1900
  tm.tm_sec   = (ftime & 0x1F) * 2;
  tm.tm_min   = (ftime >> 5) & 0x3F;
  tm.tm_hour  = (ftime >> 11) & 0x1F;
  tm.tm_isdst = -1;                          // o FAT nao guarda horario de verao
  return (int64_t)mktime(&tm);
}

int tab5_fat_listar(int drive, const char* rel, tab5_fat_entrada_t cb, void* ctx)
{
  if (drive < 0 || !rel || !cb) { return -1; }
  char caminho[256];
  if (snprintf(caminho, sizeof(caminho), "%d:/%s", drive, rel) >= (int)sizeof(caminho)) { return -1; }

  FF_DIR d;
  if (f_opendir(&d, caminho) != FR_OK) { return -1; }
  FILINFO fi;
  int n = 0;
  while (f_readdir(&d, &fi) == FR_OK && fi.fname[0] != 0) {
    const bool pasta = (fi.fattrib & AM_DIR) != 0;
    ++n;
    if (!cb(fi.fname, pasta, pasta ? 0 : (uint64_t)fi.fsize, data_do_fat(fi.fdate, fi.ftime), ctx)) { break; }
  }
  f_closedir(&d);
  return n;
}

// ---------------------------------------------------------------------------
// A TABELA DE DRIVES (ver tab5_fat.hpp)
// ---------------------------------------------------------------------------
static Trava       s_drives;                 // nasce com os construtores globais
static int64_t     s_drives_desde_us = 0;    // inicio da posse atual (sob s_drives)
static const char* s_drives_quem = "";       // quem tem a posse (sob s_drives)
static portMUX_TYPE          s_drives_mux = portMUX_INITIALIZER_UNLOCKED;
static tab5_fat_drives_med_t s_drives_med = { };

void tab5_fat_drives_travar(const char* quem)
{
  const int64_t t0 = esp_timer_get_time();
  s_drives.travar();
  const int64_t agora = esp_timer_get_time();
  s_drives_desde_us = agora;
  s_drives_quem = quem ? quem : "?";
  const uint32_t espera = (uint32_t)((agora - t0) / 1000);
  portENTER_CRITICAL(&s_drives_mux);
  ++s_drives_med.vezes;
  if (espera > s_drives_med.maior_espera_ms) { s_drives_med.maior_espera_ms = espera; }
  portEXIT_CRITICAL(&s_drives_mux);
}

void tab5_fat_drives_soltar(void)
{
  const uint32_t posse = (uint32_t)((esp_timer_get_time() - s_drives_desde_us) / 1000);
  char quem[sizeof(s_drives_med.posse_quem)];
  strlcpy(quem, s_drives_quem, sizeof(quem));   // copia fora do spinlock
  portENTER_CRITICAL(&s_drives_mux);
  if (posse > s_drives_med.maior_posse_ms) {
    s_drives_med.maior_posse_ms = posse;
    memcpy(s_drives_med.posse_quem, quem, sizeof(quem));
  }
  portEXIT_CRITICAL(&s_drives_mux);
  s_drives.destravar();
}

void tab5_fat_drives_medidas(tab5_fat_drives_med_t* out)
{
  if (!out) { return; }
  portENTER_CRITICAL(&s_drives_mux);
  *out = s_drives_med;
  portEXIT_CRITICAL(&s_drives_mux);
}
