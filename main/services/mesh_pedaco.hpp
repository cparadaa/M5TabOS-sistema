// Mesh - LER UM PEDACO DO HISTORICO pela posicao (byte) no arquivo.
//
// So a conta das posicoes, sem nada do sistema (so stdio): e o que o servico
// usa em tab5_mesh_historico_pedaco() e o que o teste de host confere
// (testes/rodar_mesh_pedaco.sh). O que uma linha vale (o formato M5..M) e do
// chamador, pela funcao 'linha'.
//
// O arquivo so cresce no fim (uma linha por mensagem), entao a posicao do
// comeco de uma linha nao muda: serve de endereco da mensagem entre leituras.
//
//   ANTES DE  (desde < 0): as ULTIMAS 'max' mensagens cujas linhas comecam antes
//             do byte 'ate' (ate < 0 = o fim do arquivo). Le so uma cauda do
//             arquivo perto de 'ate', nunca ele todo.
//   A PARTIR DE (desde >= 0): as PRIMEIRAS 'max' mensagens a partir do byte
//             'desde' (um comeco de linha, como o 'fim' de uma leitura anterior).
#pragma once

#include <stdint.h>
#include <stdio.h>

// Olha a linha lida (que comecou no byte 'pos') e, se for uma mensagem, guarda
// no lugar 'vaga' da saida e devolve true. Devolve false para linha que nao e
// mensagem (lixo, cabecalho): ela e pulada.
typedef bool (*mesh_pedaco_linha_t)(const char* linha, uint32_t pos, int vaga, void* ctx);

typedef struct {
  int     n;          // quantas mensagens foram guardadas
  int     primeiro;   // ANTES DE: a mais antiga esta na vaga 'primeiro' do anel (girar para a ordem); A PARTIR DE: 0
  bool    comeco;     // ANTES DE: nao ha mensagem mais antiga que a devolvida
  int64_t fim;        // o byte logo depois do que foi lido: ponto de partida do proximo A PARTIR DE
  int64_t tam;        // o tamanho do arquivo agora; fim >= tam = a leitura encostou no fim
} mesh_pedaco_t;

// 'cauda' = quantos bytes olhar para tras (max * o tamanho de uma linha cheia);
// 'linha' e o buffer de uma linha ('tam_linha' bytes, o maior que uma linha tem).
static inline mesh_pedaco_t mesh_pedaco_ler(FILE* f, int64_t ate, int64_t desde, int max, int64_t cauda,
                                            char* linha, int tam_linha, mesh_pedaco_linha_t cb, void* ctx)
{
  mesh_pedaco_t r = { 0, 0, false, 0, 0 };
  if (max <= 0 || fseek(f, 0, SEEK_END) != 0) { return r; }
  r.tam = ftell(f);

  if (desde >= 0) {
    if (desde > r.tam) { desde = r.tam; }
    fseek(f, (long)desde, SEEK_SET);
    r.fim = desde;
    while (r.n < max) {
      const int64_t pos = ftell(f);
      if (!fgets(linha, tam_linha, f)) { r.fim = r.tam; break; }   // acabou o arquivo
      if (cb(linha, (uint32_t)pos, r.n, ctx)) { ++r.n; r.fim = ftell(f); }
    }
    return r;
  }

  int64_t lim = (ate < 0 || ate > r.tam) ? r.tam : ate;
  r.fim = lim;
  for (;;) {
    const int64_t ini = lim > cauda ? lim - cauda : 0;
    fseek(f, (long)ini, SEEK_SET);
    if (ini > 0) {   // cai no meio de uma linha: descarta o pedaco dela
      int ch;
      while ((ch = fgetc(f)) != EOF && ch != '\n') { }
    }
    int validas = 0;
    r.n = 0; r.primeiro = 0;
    for (;;) {
      const int64_t pos = ftell(f);
      if (pos >= lim || !fgets(linha, tam_linha, f)) { break; }
      if (!cb(linha, (uint32_t)pos, (r.primeiro + r.n) % max, ctx)) { continue; }
      ++validas;
      if (r.n < max) { ++r.n; } else { r.primeiro = (r.primeiro + 1) % max; }
    }
    // Janela sem nenhuma mensagem (so lixo): recua mais um tanto, senao o chamador
    // acharia que acabou o historico.
    if (r.n > 0 || ini == 0) { r.comeco = (ini == 0 && validas <= max); return r; }
    lim = ini;
  }
}
