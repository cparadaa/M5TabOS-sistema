// BUSCA NA WEB: o resumo da Wikipedia em portugues (achar o artigo, depois o
// resumo); sem artigo, a resposta instantanea do DuckDuckGo. Sem chave de API.
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "tab5_rede.hpp"

#define TAB5_BUSCA_RELAC_MAX 5

typedef enum {
  TAB5_BUSCA_SEM_INTERNET = 0,   // a requisicao nao foi (o motivo esta em 'erro')
  TAB5_BUSCA_WIKIPEDIA,          // titulo + texto + link
  TAB5_BUSCA_DDG,                // texto (Answer, AbstractText ou Definition)
  TAB5_BUSCA_DDG_RELACIONADOS,   // so os assuntos relacionados (n_relac)
  TAB5_BUSCA_NADA,
} tab5_busca_status_t;

// Grande (~5 KB): quem chama aloca na PSRAM.
typedef struct {
  tab5_busca_status_t status;
  char erro[64];                                  // SEM_INTERNET
  char titulo[200];                               // WIKIPEDIA
  char texto[2048];                               // WIKIPEDIA e DDG
  char link[480];                                 // WIKIPEDIA: a URL do artigo
  int  n_relac;                                   // DDG_RELACIONADOS
  char relac[TAB5_BUSCA_RELAC_MAX][256];
} tab5_busca_res_t;

// Bloqueia ate acabar (rede). 'parar' e o Ctrl+C (nullptr = nunca).
void tab5_busca(const char* termo, tab5_rede_parar_t parar, tab5_busca_res_t* out);
