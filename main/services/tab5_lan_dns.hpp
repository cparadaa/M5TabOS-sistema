// O PARSER DNS COMPARTILHADO da analise de rede: monta perguntas e le respostas
// no formato DNS (RFC 1035), que o mDNS usa igual. Serve aos nomes (UDP unicast,
// tab5_lan_nomes.cpp) e aos servicos (mDNS multicast, tab5_lan_servicos.cpp).
//
// Tudo aqui trabalha em cima de um buffer que quem chama passa: nenhuma funcao
// guarda estado (menos o contador de ids). Todas as leituras conferem o limite do
// pacote antes: o que chega da rede e dado de estranho, nunca confiavel.
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define LAN_DNS_SALTOS_MAX  10    // cadeia de ponteiros de compressao do DNS
#define LAN_DNS_NOME_MAX    255   // maior nome de DNS (RFC 1035)

#define LAN_DNS_TIPO_A      1
#define LAN_DNS_TIPO_PTR    12
#define LAN_DNS_TIPO_TXT    16
#define LAN_DNS_TIPO_NBSTAT 0x21
#define LAN_DNS_CLASSE_IN   1
#define LAN_DNS_CLASSE_CH   3

// Inteiros de 16 bits na ordem da rede (big endian).
void     lan_dns_escrever16(uint8_t* p, uint16_t v);
uint16_t lan_dns_ler16(const uint8_t* p);

// Um id novo a cada pergunta (a resposta tem que repeti-lo). Nunca devolve 0.
uint16_t lan_dns_novo_id(void);

// Escreve em p[0..11] o cabecalho de uma pergunta: 'id', 'flags', 1 pergunta e
// mais nada. 'p' precisa ter 12 bytes.
void lan_dns_cabecalho(uint8_t* p, uint16_t id, uint16_t flags);

// "a.b.c" -> labels. Devolve o tamanho escrito, ou 0 se nao cabe em 'cap' ou um
// label passa de 63 bytes.
size_t lan_dns_escrever_nome(uint8_t* p, size_t cap, const char* nome);

// Pergunta de 'tipo' e 'classe' para 'nome', montada em 'buf' (capacidade 'cap').
// Devolve o tamanho do pacote (0 = nao coube).
size_t lan_dns_montar_pergunta(uint8_t* buf, size_t cap, uint16_t id, bool recursao, const char* nome,
                               uint16_t tipo, uint16_t classe);

// Pula um nome (labels, ou um ponteiro de 2 bytes que o termina) em p[*off] e
// deixa *off logo depois dele. false = nome estragado ou fora do pacote.
bool lan_dns_pular_nome(const uint8_t* p, size_t n, size_t* off);

// Le o nome que comeca em p[off] (seguindo ponteiros, no maximo LAN_DNS_SALTOS_MAX)
// como "a.b.c" em 'out' (capacidade 'cap'). false = estragado ou nao cabe.
bool lan_dns_ler_nome(const uint8_t* p, size_t n, size_t off, char* out, size_t cap);

// Confere o cabecalho de uma resposta (id, bit de resposta, sem erro), pula as
// perguntas e acha o primeiro registro de 'tipo'. Devolve onde esta o dado dele
// em *rd e o tamanho em *rdlen. false = nao ha (ou o pacote nao serve).
bool lan_dns_achar_resposta(const uint8_t* p, size_t n, uint16_t id, uint16_t tipo, size_t* rd, size_t* rdlen);

// Tamanho da sequencia UTF-8 valida que comeca em s[0] (1 a 4), ou 0 se invalida.
// Rejeita controles (C0, DEL e C1), formas longas demais, substitutos e acima de
// U+10FFFF.
int lan_dns_utf8_sequencia(const uint8_t* s, size_t restante);

// Texto 'entrada' (n bytes) -> nome limpo em 'out' (TAB5_LAN_NOME bytes): UTF-8
// valido, sem controles, sem ".local" nem ponto no fim, no maximo 47 bytes (corta
// numa fronteira de caractere). false = nada aproveitavel.
bool lan_dns_limpar_nome(const char* entrada, size_t n, char* out);

// Copia 'src' em 'dst' (TAB5_LAN_DETALHE bytes) sem cortar um caractere UTF-8 ao meio.
void lan_dns_copiar_texto(char* dst, const char* src);
