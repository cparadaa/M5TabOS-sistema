// FUSO HORARIO NO FORMATO POSIX do Meshtastic (Config.device.tzdef), sem nada
// do ESP-IDF: o banco de prova roda no Mac (testes/rodar_mesh_tz.sh).
#pragma once

#include <stdio.h>
#include <stddef.h>

// O fuso em segundos (UTC+3 = +10800, como tab5_hora_fuso_s) vira o texto POSIX
// do fuso fixo: o SINAL E INVERTIDO no POSIX (UTC-3 leva "3"), e o nome entre
// <> mantem o sinal de verdade. -10800 -> "<-03>3", 0 -> "UTC0",
// +19800 -> "<+0530>-5:30", +3600 -> "<+01>-1".
// shortcut: fuso fixo, sem horario de verao; trocar se o Tab5 passar a guardar
// a regra TZ completa.
static inline void mesh_tz_posix(int fuso_s, char* out, size_t n)
{
  if (fuso_s == 0) { snprintf(out, n, "UTC0"); return; }
  const int a = fuso_s < 0 ? -fuso_s : fuso_s;
  const int h = a / 3600, m = (a % 3600) / 60;
  const char sinal = fuso_s < 0 ? '-' : '+';
  char nome[8], desl[12];
  if (m) { snprintf(nome, sizeof(nome), "%c%02d%02d", sinal, h, m); snprintf(desl, sizeof(desl), "%d:%02d", h, m); }
  else   { snprintf(nome, sizeof(nome), "%c%02d", sinal, h);        snprintf(desl, sizeof(desl), "%d", h); }
  snprintf(out, n, "<%s>%s%s", nome, fuso_s > 0 ? "-" : "", desl);
}
