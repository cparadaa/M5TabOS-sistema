// MINI-HTTP DA ANALISE - GET em http:// por IP, sem TLS e sem redirecionamento,
// para o banner das portas 80/8080 e para o XML do SSDP. Contrato: lan_http_get
// em tab5_lan_interno.hpp.
//
// Tudo com socket nao bloqueante e select em fatias de 100 ms: a cada fatia
// confere se a parte de fundo foi cancelada, entao cancela em menos de 100 ms.
// O que o aparelho responde e dado de estranho: so lemos ate o fim do buffer.
#include "tab5_lan_interno.hpp"

#include "esp_timer.h"
#include "lwip/sockets.h"
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <cstring>

#define FATIA_MS 100   // quanto cada select espera antes de conferir o cancelamento

// Espera o socket ficar pronto (escrita ou leitura) ate 'fim_us'.
// 1 = pronto, 0 = o prazo acabou, -1 = cancelaram ou o select falhou.
static int esperar(fundo_t* f, int fd, bool escrita, int64_t fim_us)
{
  for (;;) {
    if (f && !fundo_rodando(f)) { return -1; }
    int64_t resta = fim_us - esp_timer_get_time();
    if (resta <= 0) { return 0; }
    if (resta > (int64_t)FATIA_MS * 1000) { resta = (int64_t)FATIA_MS * 1000; }
    fd_set cj;
    FD_ZERO(&cj);
    FD_SET(fd, &cj);
    struct timeval tv = { (time_t)(resta / 1000000), (suseconds_t)(resta % 1000000) };
    const int r = select(fd + 1, escrita ? nullptr : &cj, escrita ? &cj : nullptr, nullptr, &tv);
    if (r > 0) { return 1; }
    if (r < 0) { return -1; }
  }
}

// Conecta em ip:porta ate 'fim_us'. Devolve o socket (nao bloqueante) ou -1.
static int conectar(fundo_t* f, const char* ip, uint16_t porta, int64_t fim_us)
{
  struct sockaddr_in a = { };
  a.sin_family = AF_INET;
  a.sin_port = htons(porta);
  if (inet_pton(AF_INET, ip, &a.sin_addr) != 1) { return -1; }
  const int s = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
  if (s < 0) { return -1; }
  fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
  if (connect(s, (struct sockaddr*)&a, sizeof(a)) < 0 && errno != EINPROGRESS) { close(s); return -1; }
  int erro = 0;
  socklen_t tam = sizeof(erro);
  if (esperar(f, s, true, fim_us) != 1 || getsockopt(s, SOL_SOCKET, SO_ERROR, &erro, &tam) < 0 || erro != 0) {
    close(s);
    return -1;
  }
  return s;
}

int lan_http_get(fundo_t* f, const char* ip, uint16_t porta, const char* caminho, char* buf, size_t cap,
                 uint32_t prazo_ms, size_t* corpo_ini)
{
  if (cap > 0) { buf[0] = '\0'; }
  if (corpo_ini) { *corpo_ini = 0; }
  if (cap < 2 || !ip || !caminho || caminho[0] != '/') { return -1; }
  // O caminho vai para dentro do pedido: espaco ou controle abriria uma brecha.
  for (const char* c = caminho; *c; ++c) {
    if ((unsigned char)*c <= 0x20 || *c == 0x7F) { return -1; }
  }
  char pedido[320];
  const int np = porta == 80
    ? snprintf(pedido, sizeof(pedido), "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: M5tabOS\r\nAccept: */*\r\nConnection: close\r\n\r\n", caminho, ip)
    : snprintf(pedido, sizeof(pedido), "GET %s HTTP/1.0\r\nHost: %s:%u\r\nUser-Agent: M5tabOS\r\nAccept: */*\r\nConnection: close\r\n\r\n", caminho, ip, (unsigned)porta);
  if (np <= 0 || (size_t)np >= sizeof(pedido)) { return -1; }

  const int64_t fim_us = esp_timer_get_time() + (int64_t)prazo_ms * 1000;
  const int s = conectar(f, ip, porta, fim_us);
  if (s < 0) { return -1; }

  // O pedido e pequeno: cabe de uma vez no buffer de envio. Se nao foi, nao ha resposta.
  size_t total = 0;
  if (send(s, pedido, (size_t)np, 0) == np) {
    // Le ate encher, ate o aparelho fechar ou ate o prazo.
    while (total < cap - 1) {
      if (esperar(f, s, false, fim_us) != 1) { break; }
      const int n = recv(s, buf + total, cap - 1 - total, 0);
      if (n > 0) { total += (size_t)n; continue; }
      if (n == 0) { break; }                                  // fim da conexao
      if (errno != EWOULDBLOCK && errno != EAGAIN) { break; }
    }
  }
  close(s);
  buf[total] = '\0';

  // Onde o corpo comeca: depois da linha em branco. Sem ela, o total lido.
  if (corpo_ini) {
    *corpo_ini = total;
    for (size_t i = 0; i + 4 <= total; ++i) {
      if (memcmp(buf + i, "\r\n\r\n", 4) == 0) { *corpo_ini = i + 4; break; }
    }
  }
  return (int)total;
}
