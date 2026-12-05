// RADIO ONLINE - o anel de bytes entre a rede e o decodificador.
//
// UM ANEL POR SESSAO: cada conexao nova ganha um anel novo e o velho fica com
// a tarefa de rede velha (zumbi) ate ela sair. Assim nunca e preciso zerar um
// anel com o outro lado parado, nem esperar a rede antiga terminar. Quem o
// libera e o ultimo dono da sessao (tab5_webradio_rede.cpp).
//
// COMO FUNCIONA SEM TRAVA: um produtor (a tarefa de rede) e um consumidor (o
// laco). Dois contadores que so crescem:
//   escrito = bytes que o produtor ja entregou (so ele escreve neste);
//   lido    = bytes que o consumidor ja levou   (so ele escreve neste).
// Ocupado = escrito - lido; a posicao no vetor e o contador "e" (tamanho - 1).
// O tamanho e potencia de dois, entao a conta continua certa quando o contador
// de 32 bits da a volta. O produtor so publica 'escrito' DEPOIS de copiar os
// dados (release); o consumidor so le os dados DEPOIS de ver 'escrito'
// (acquire). Igual para o 'lido': o espaco so e reaproveitado depois de lido.
#include "tab5_webradio_interno.hpp"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include <cstring>
#include <new>

static const char* TAG = "webradio";

static_assert((WR_ANEL_BYTES & (WR_ANEL_BYTES - 1)) == 0, "o anel precisa ser potencia de dois");

// O cabecalho e os dados ficam num bloco so (PSRAM).
struct wr_anel_t {
  std::atomic<uint32_t> escrito{0};
  std::atomic<uint32_t> lido{0};
  uint8_t*              dados = nullptr;
};

wr_anel_t* wr_anel_criar(void)
{
  void* mem = heap_caps_malloc(sizeof(wr_anel_t) + WR_ANEL_BYTES, MALLOC_CAP_SPIRAM);
  if (!mem) { ESP_LOGE(TAG, "sem PSRAM para o anel (%d KB)", WR_ANEL_BYTES / 1024); return nullptr; }
  wr_anel_t* a = new (mem) wr_anel_t();
  a->dados = (uint8_t*)mem + sizeof(wr_anel_t);
  return a;
}

void wr_anel_liberar(wr_anel_t* a)
{
  if (!a) { return; }
  a->~wr_anel_t();
  heap_caps_free(a);
}

size_t wr_anel_ocupado(const wr_anel_t* a)
{
  return (size_t)(a->escrito.load(std::memory_order_acquire) - a->lido.load(std::memory_order_acquire));
}

size_t wr_anel_livre(const wr_anel_t* a) { return WR_ANEL_BYTES - wr_anel_ocupado(a); }

size_t wr_anel_escrever(wr_anel_t* a, const uint8_t* dados, size_t n)
{
  const uint32_t esc = a->escrito.load(std::memory_order_relaxed);   // so eu escrevo nele
  const size_t livre = WR_ANEL_BYTES - (size_t)(esc - a->lido.load(std::memory_order_acquire));
  if (n > livre) { n = livre; }
  if (n == 0) { return 0; }
  const size_t pos = esc & (WR_ANEL_BYTES - 1);
  const size_t ate_o_fim = WR_ANEL_BYTES - pos;
  const size_t k = n < ate_o_fim ? n : ate_o_fim;
  memcpy(a->dados + pos, dados, k);
  if (n > k) { memcpy(a->dados, dados + k, n - k); }
  a->escrito.store(esc + (uint32_t)n, std::memory_order_release);
  return n;
}

size_t wr_anel_ler(wr_anel_t* a, uint8_t* dest, size_t n)
{
  const uint32_t lid = a->lido.load(std::memory_order_relaxed);   // so eu escrevo nele
  const size_t ocupado = (size_t)(a->escrito.load(std::memory_order_acquire) - lid);
  if (n > ocupado) { n = ocupado; }
  if (n == 0) { return 0; }
  const size_t pos = lid & (WR_ANEL_BYTES - 1);
  const size_t ate_o_fim = WR_ANEL_BYTES - pos;
  const size_t k = n < ate_o_fim ? n : ate_o_fim;
  memcpy(dest, a->dados + pos, k);
  if (n > k) { memcpy(dest + k, a->dados, n - k); }
  a->lido.store(lid + (uint32_t)n, std::memory_order_release);
  return n;
}
