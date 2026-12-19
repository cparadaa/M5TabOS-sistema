// HISTORICO DA SESSAO SSH - o que saiu do alto da tela do emulador, para rolar
// para tras como num terminal de verdade. Puro (sem ESP-IDF): roda no Mac em
// testes/rodar_ssh_historico.sh. Quem usa e services/tab5_ssh.cpp, sob a trava
// da sessao.
//
// shortcut: historico do SSH sem cor, guardar celulas se o usuario pedir
// (so o texto, em UTF-8; uma linha = SSH_HIST_LIN bytes, a mais antiga sai).
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>
extern "C" {
#include "vterm.h"
}
#include "tab5_ssh.hpp"       // TAB5_SSH_LINHA_MAX
#include "tab5_unicode.hpp"   // tab5_utf8_por

#define SSH_HIST_N    1000   // linhas guardadas
#define SSH_HIST_LIN  TAB5_SSH_LINHA_MAX   // bytes de uma linha (com o NUL)

typedef struct {
  char*    lin;     // SSH_HIST_N x SSH_HIST_LIN (PSRAM); nullptr = sem historico
  uint32_t total;   // linhas ja guardadas desde o comeco (a numeracao absoluta)
} ssh_hist_t;

// Quantas linhas ha agora.
static inline int ssh_hist_n(const ssh_hist_t* h)
{
  return !h->lin ? 0 : h->total < SSH_HIST_N ? (int)h->total : SSH_HIST_N;
}

// O numero absoluto da linha mais antiga que ainda esta no anel.
static inline uint32_t ssh_hist_primeira(const ssh_hist_t* h) { return h->total - (uint32_t)ssh_hist_n(h); }

// A linha de numero absoluto 'abs' copiada para 'out'. false = ja saiu do anel
// ou ainda nao existe.
static inline bool ssh_hist_ler_abs(const ssh_hist_t* h, uint32_t abs, char* out, size_t n)
{
  if (!n) { return false; }
  out[0] = 0;
  if (!h->lin || abs < ssh_hist_primeira(h) || abs >= h->total) { return false; }
  snprintf(out, n, "%s", &h->lin[(abs % SSH_HIST_N) * SSH_HIST_LIN]);
  return true;
}

// A linha i (0 = a mais antiga que ha).
static inline bool ssh_hist_ler(const ssh_hist_t* h, int i, char* out, size_t n)
{
  return i >= 0 && ssh_hist_ler_abs(h, ssh_hist_primeira(h) + (uint32_t)i, out, n);
}

// A proxima vaga do anel (e conta a linha).
static inline char* ssh_hist_vaga(ssh_hist_t* h) { return &h->lin[(h->total++ % SSH_HIST_N) * SSH_HIST_LIN]; }

// Uma celula do vterm em UTF-8 no fim de 'out' (k = bytes ja usados). Cabe
// sempre: para antes de estourar SSH_HIST_LIN.
static inline void ssh_hist_celula(const VTermScreenCell& c, char* out, int* k)
{
  if (c.chars[0] == (uint32_t)-1) { return; }   // a segunda metade de um caractere largo
  if (c.chars[0] == 0) { if (*k + 1 < SSH_HIST_LIN) { out[(*k)++] = ' '; } return; }
  for (int i = 0; i < VTERM_MAX_CHARS_PER_CELL && c.chars[i]; ++i) {
    if (*k + 4 >= SSH_HIST_LIN) { return; }   // o codigo de ate 4 bytes mais o NUL
    *k += tab5_utf8_por(c.chars[i], out + *k);
  }
}

// Fecha a linha em 'out': tira os espacos do fim e poe o NUL.
static inline void ssh_hist_fechar(char* out, int k)
{
  while (k > 0 && out[k - 1] == ' ') { --k; }
  out[k] = 0;
}

// Uma linha de celulas que saiu do alto da tela (o sb_pushline do vterm).
static inline void ssh_hist_empurrar(ssh_hist_t* h, int cols, const VTermScreenCell* cel)
{
  if (!h->lin) { return; }
  char* v = ssh_hist_vaga(h);
  int k = 0;
  for (int c = 0; c < cols; ++c) { ssh_hist_celula(cel[c], v, &k); }
  ssh_hist_fechar(v, k);
}

// Uma linha de texto pronta (a semeadura com o que o console local mostrava).
// Texto de controle (tabulacao, ESC) vira espaco; corta no limite da linha sem
// partir um caractere UTF-8 no meio.
static inline void ssh_hist_empurrar_texto(ssh_hist_t* h, const char* t)
{
  if (!h->lin) { return; }
  char* v = ssh_hist_vaga(h);
  int k = 0;
  for (const unsigned char* p = (const unsigned char*)t; *p && k < SSH_HIST_LIN - 1; ++p) {
    if ((*p & 0xC0) != 0x80 && k + 4 >= SSH_HIST_LIN) { break; }   // comeco de caractere sem espaco para ele
    v[k++] = (*p < 0x20 || *p == 0x7F) ? ' ' : (char)*p;
  }
  ssh_hist_fechar(v, k);
}
