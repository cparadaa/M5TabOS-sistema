// O PARSER DNS COMPARTILHADO - ver tab5_lan_dns.hpp. Saiu do tab5_lan_nomes.cpp
// sem mudar o comportamento; agora o buffer vem por parametro.
#include "tab5_lan_dns.hpp"
#include "tab5_lan.hpp"      // TAB5_LAN_NOME
#include "tab5_unicode.hpp"  // tab5_utf8_corte

#include "esp_random.h"
#include <strings.h>
#include <cstring>

// ---------------------------------------------------------------------------
// MONTAR PERGUNTAS
// ---------------------------------------------------------------------------
void lan_dns_escrever16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
uint16_t lan_dns_ler16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }

uint16_t lan_dns_novo_id(void)
{
  static uint16_t id = 0;
  if (id == 0) { id = (uint16_t)esp_random(); }
  return ++id ? id : ++id;
}

void lan_dns_cabecalho(uint8_t* p, uint16_t id, uint16_t flags)
{
  memset(p, 0, 12);
  lan_dns_escrever16(p, id);
  lan_dns_escrever16(p + 2, flags);
  lan_dns_escrever16(p + 4, 1);   // qdcount
}

size_t lan_dns_escrever_nome(uint8_t* p, size_t cap, const char* nome)
{
  size_t k = 0;
  while (*nome) {
    const char* ponto = strchr(nome, '.');
    const size_t len = ponto ? (size_t)(ponto - nome) : strlen(nome);
    if (len == 0 || len > 63 || k + 1 + len + 1 > cap) { return 0; }
    p[k++] = (uint8_t)len;
    memcpy(p + k, nome, len);
    k += len;
    nome += len + (ponto ? 1 : 0);
  }
  if (k + 1 > cap) { return 0; }
  p[k++] = 0;
  return k;
}

size_t lan_dns_montar_pergunta(uint8_t* buf, size_t cap, uint16_t id, bool recursao, const char* nome,
                               uint16_t tipo, uint16_t classe)
{
  if (cap < 12 + 4) { return 0; }
  lan_dns_cabecalho(buf, id, recursao ? 0x0100 : 0x0000);
  const size_t n = lan_dns_escrever_nome(buf + 12, cap - 12 - 4, nome);
  if (n == 0) { return 0; }
  lan_dns_escrever16(buf + 12 + n, tipo);
  lan_dns_escrever16(buf + 12 + n + 2, classe);
  return 12 + n + 4;
}

// ---------------------------------------------------------------------------
// LER RESPOSTAS - cada leitura confere o limite do pacote antes
// ---------------------------------------------------------------------------
bool lan_dns_pular_nome(const uint8_t* p, size_t n, size_t* off)
{
  size_t o = *off;
  for (;;) {
    if (o >= n) { return false; }
    const uint8_t len = p[o];
    if (len == 0) { *off = o + 1; return true; }
    if ((len & 0xC0) == 0xC0) { if (o + 2 > n) { return false; } *off = o + 2; return true; }
    if (len & 0xC0) { return false; }               // tipos de label que nao existem
    o += 1u + len;
  }
}

bool lan_dns_ler_nome(const uint8_t* p, size_t n, size_t off, char* out, size_t cap)
{
  size_t k = 0;
  int saltos = 0;
  for (;;) {
    if (off >= n) { return false; }
    const uint8_t len = p[off];
    if (len == 0) { break; }
    if ((len & 0xC0) == 0xC0) {
      if (off + 2 > n || ++saltos > LAN_DNS_SALTOS_MAX) { return false; }
      off = (size_t)(((len & 0x3F) << 8) | p[off + 1]);
      continue;
    }
    if ((len & 0xC0) || off + 1 + len > n) { return false; }
    if (k + len + 2 > cap) { return false; }        // + '.' e '\0'
    if (k) { out[k++] = '.'; }
    memcpy(out + k, p + off + 1, len);
    k += len;
    off += 1u + len;
  }
  out[k] = '\0';
  return true;
}

bool lan_dns_achar_resposta(const uint8_t* p, size_t n, uint16_t id, uint16_t tipo, size_t* rd, size_t* rdlen)
{
  if (n < 12 || lan_dns_ler16(p) != id) { return false; }
  const uint16_t flags = lan_dns_ler16(p + 2);
  if (!(flags & 0x8000) || (flags & 0x000F)) { return false; }
  unsigned perguntas = lan_dns_ler16(p + 4), respostas = lan_dns_ler16(p + 6);
  if (respostas > 20) { respostas = 20; }
  size_t off = 12;
  for (; perguntas > 0; --perguntas) {
    if (!lan_dns_pular_nome(p, n, &off) || off + 4 > n) { return false; }
    off += 4;
  }
  for (; respostas > 0; --respostas) {
    if (!lan_dns_pular_nome(p, n, &off) || off + 10 > n) { return false; }
    const uint16_t t = lan_dns_ler16(p + off);
    const size_t len = lan_dns_ler16(p + off + 8);
    off += 10;
    if (off + len > n) { return false; }
    if (t == tipo) { *rd = off; *rdlen = len; return true; }
    off += len;
  }
  return false;
}

// ---------------------------------------------------------------------------
// LIMPAR O NOME - o que a rede diz vai para a tela, o cartao e o navegador
// ---------------------------------------------------------------------------
int lan_dns_utf8_sequencia(const uint8_t* s, size_t restante)
{
  const uint8_t c = s[0];
  if (c < 0x20 || c == 0x7F) { return 0; }
  if (c < 0x80) { return 1; }
  int len = 0;
  uint8_t min = 0x80, max = 0xBF;     // faixa do primeiro byte de continuacao
  if (c >= 0xC2 && c <= 0xDF) { len = 2; }
  else if (c >= 0xE0 && c <= 0xEF) { len = 3; if (c == 0xE0) { min = 0xA0; } if (c == 0xED) { max = 0x9F; } }
  else if (c >= 0xF0 && c <= 0xF4) { len = 4; if (c == 0xF0) { min = 0x90; } if (c == 0xF4) { max = 0x8F; } }
  else { return 0; }
  if ((size_t)len > restante) { return 0; }
  if (s[1] < min || s[1] > max) { return 0; }
  for (int i = 2; i < len; ++i) { if ((s[i] & 0xC0) != 0x80) { return 0; } }
  if (c == 0xC2 && s[1] < 0xA0) { return 0; }   // controles C1 (U+0080 a U+009F)
  return len;
}

bool lan_dns_limpar_nome(const char* entrada, size_t n, char* out)
{
  while (n > 0 && (entrada[n - 1] == '.' || entrada[n - 1] == ' ' || entrada[n - 1] == '\0')) { --n; }
  if (n >= 6 && strncasecmp(entrada + n - 6, ".local", 6) == 0) { n -= 6; }
  while (n > 0 && (entrada[n - 1] == '.' || entrada[n - 1] == ' ')) { --n; }
  size_t i = 0, k = 0;
  while (i < n) {
    const int len = lan_dns_utf8_sequencia((const uint8_t*)entrada + i, n - i);
    if (len == 0) { return false; }                // um byte ruim joga o nome fora
    if (k + (size_t)len < TAB5_LAN_NOME) { memcpy(out + k, entrada + i, (size_t)len); k += (size_t)len; }
    i += (size_t)len;
  }
  out[k] = '\0';
  return k > 0;
}

void lan_dns_copiar_texto(char* dst, const char* src)
{
  size_t n = strlen(src);
  if (n > TAB5_LAN_DETALHE - 1) {
    n = TAB5_LAN_DETALHE - 1;
    n = (size_t)tab5_utf8_corte(src, (int)n);   // recua ate o inicio do caractere
  }
  memcpy(dst, src, n);
  dst[n] = '\0';
}
