// ACAO PORTAS - tenta as 24 portas TCP de cada aparelho (ver docs/REDE_ANALISE.md,
// "Portas") e pega o banner HTTP. Contrato: lan_portas_executar em tab5_lan_interno.hpp.
//
// Um aparelho por vez. Para cada porta: connect nao bloqueante, no maximo 4
// sockets pendentes, um select so por volta, 800 ms de prazo por porta e pelo
// menos 50 ms entre uma abertura e a outra (nao parecer ataque). Porta aberta =
// o connect completou; fecha com SO_LINGER {1,0} (manda RST, nao deixa
// TIME_WAIT). O select espera em fatias curtas: cancela em menos de 100 ms.
//
// Depois das portas, com 80 ou 8080 aberta e o 'detalhe' vazio, pega o banner
// (Server: e <title>) por lan_http_get.
#include "tab5_lan_interno.hpp"
#include "tab5_lan_dns.hpp"      // lan_dns_limpar_nome

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include <fcntl.h>
#include <strings.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <cstring>

static const char* TAG = "lan_portas";

#define SOCKETS_MAX      4        // conexoes pendentes ao mesmo tempo
#define PRAZO_PORTA_US   800000   // quanto esperar cada porta
#define ENTRE_ABERTURAS_US 50000  // intervalo minimo entre duas aberturas
#define FATIA_MS         50       // select e pausas: confere o cancelamento a cada fatia
#define BANNER_MAX       2048     // bytes lidos do banner
#define BANNER_PRAZO_MS  1500

// Onde guardamos a resposta do banner (so a tarefa da analise usa): na PSRAM pelo linker.lf.
static char s_banner[BANNER_MAX];

typedef struct {
  int     fd;          // -1 = vaga livre
  int     bit;         // indice da porta em TAB5_LAN_PORTAS
  int64_t inicio_us;
} slot_t;

// Pausa 'ms' conferindo o cancelamento. false = cancelaram.
static bool pausar(fundo_t* f, uint32_t ms)
{
  while (ms > 0) {
    if (!fundo_rodando(f)) { return false; }
    const uint32_t fatia = ms < FATIA_MS ? ms : FATIA_MS;
    vTaskDelay(pdMS_TO_TICKS(fatia) ? pdMS_TO_TICKS(fatia) : 1);
    ms -= fatia;
  }
  return fundo_rodando(f);
}

// Abre o socket e inicia o connect. Devolve o fd, -1 se o connect nem comecou ou
// -2 se nao conseguiu socket (tenta de novo uma vez, apos 200 ms).
static int abrir_porta(fundo_t* f, uint32_t ip_n, uint16_t porta)
{
  int s = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
  if (s < 0) {
    if (!pausar(f, 200)) { return -2; }
    s = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (s < 0) { return -2; }
  }
  fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
  struct sockaddr_in a = { };
  a.sin_family = AF_INET;
  a.sin_port = htons(porta);
  a.sin_addr.s_addr = ip_n;
  if (connect(s, (struct sockaddr*)&a, sizeof(a)) < 0 && errno != EINPROGRESS) { close(s); return -1; }
  return s;
}

// Fecha o socket de uma porta aberta com RST (SO_LINGER {1,0}).
static void fechar_aberta(int fd)
{
  const struct linger l = { 1, 0 };
  setsockopt(fd, SOL_SOCKET, SO_LINGER, &l, sizeof(l));
  close(fd);
}

// Tenta as 24 portas de um aparelho. *mascara recebe o bitmask das abertas.
// Devolve false se cancelaram. *completo = false quando nao deu para abrir socket
// (o aparelho fica sem LAN_F_PORTAS).
static bool varrer_aparelho(fundo_t* f, uint32_t ip_n, uint32_t* mascara, bool* completo)
{
  slot_t slots[SOCKETS_MAX];
  for (int i = 0; i < SOCKETS_MAX; ++i) { slots[i].fd = -1; }
  int proxima = 0, pendentes = 0;
  int64_t ultima_us = 0;
  bool cancelado = false;
  *mascara = 0;
  *completo = true;

  while ((proxima < TAB5_LAN_N_PORTAS || pendentes > 0) && *completo && !cancelado) {
    if (!fundo_rodando(f)) { cancelado = true; break; }
    int64_t agora = esp_timer_get_time();

    // Abre mais uma porta, se ha vaga e o intervalo de 50 ms ja passou.
    if (proxima < TAB5_LAN_N_PORTAS && pendentes < SOCKETS_MAX && agora - ultima_us >= ENTRE_ABERTURAS_US) {
      const int fd = abrir_porta(f, ip_n, TAB5_LAN_PORTAS[proxima]);
      if (fd == -2) {
        // Cancelaram durante a espera, ou o aparelho fica sem verificar (nao e erro).
        if (!fundo_rodando(f)) { cancelado = true; } else { *completo = false; }
        break;
      }
      if (fd >= 0) {
        for (int i = 0; i < SOCKETS_MAX; ++i) {
          if (slots[i].fd < 0) { slots[i] = { fd, proxima, esp_timer_get_time() }; break; }
        }
        ++pendentes;
      }
      ++proxima;
      ultima_us = esp_timer_get_time();
      continue;
    }

    // Sem nada pendente: so falta esperar o intervalo da proxima abertura.
    if (pendentes == 0) {
      const int64_t falta_us = ultima_us + ENTRE_ABERTURAS_US - agora;
      if (falta_us > 0 && !pausar(f, (uint32_t)((falta_us + 999) / 1000))) { cancelado = true; }
      continue;
    }

    // Um select so para todos os pendentes: ate 50 ms (ou ate poder abrir outra).
    fd_set escrita, erro;
    FD_ZERO(&escrita);
    FD_ZERO(&erro);
    int maior = -1;
    for (int i = 0; i < SOCKETS_MAX; ++i) {
      if (slots[i].fd < 0) { continue; }
      FD_SET(slots[i].fd, &escrita);
      FD_SET(slots[i].fd, &erro);
      if (slots[i].fd > maior) { maior = slots[i].fd; }
    }
    int64_t espera_us = (int64_t)FATIA_MS * 1000;
    if (proxima < TAB5_LAN_N_PORTAS && pendentes < SOCKETS_MAX) {
      const int64_t ate_abrir = ultima_us + ENTRE_ABERTURAS_US - agora;
      if (ate_abrir < espera_us) { espera_us = ate_abrir > 0 ? ate_abrir : 1000; }
    }
    struct timeval tv = { (time_t)(espera_us / 1000000), (suseconds_t)(espera_us % 1000000) };
    const int r = select(maior + 1, nullptr, &escrita, &erro, &tv);

    // Quem terminou o connect (certo ou com erro) e quem estourou os 800 ms.
    agora = esp_timer_get_time();
    for (int i = 0; i < SOCKETS_MAX; ++i) {
      if (slots[i].fd < 0) { continue; }
      const int fd = slots[i].fd;
      bool fechou = false;
      if (r > 0 && (FD_ISSET(fd, &escrita) || FD_ISSET(fd, &erro))) {
        int so_erro = 0;
        socklen_t tam = sizeof(so_erro);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_erro, &tam) == 0 && so_erro == 0) {
          *mascara |= (1u << slots[i].bit);
          fechar_aberta(fd);
        } else {
          close(fd);
        }
        fechou = true;
      } else if (agora - slots[i].inicio_us >= PRAZO_PORTA_US) {
        close(fd);
        fechou = true;
      }
      if (fechou) { slots[i].fd = -1; --pendentes; }
    }
  }

  // Cancelado ou sem socket: nao deixa conexao pendurada.
  for (int i = 0; i < SOCKETS_MAX; ++i) {
    if (slots[i].fd >= 0) { close(slots[i].fd); slots[i].fd = -1; }
  }
  return !cancelado;
}

// ---------------------------------------------------------------------------
// BANNER HTTP
// ---------------------------------------------------------------------------
// O indice de 'porta' em TAB5_LAN_PORTAS (-1 se nao esta).
static int indice_porta(uint16_t porta)
{
  for (int i = 0; i < TAB5_LAN_N_PORTAS; ++i) {
    if (TAB5_LAN_PORTAS[i] == porta) { return i; }
  }
  return -1;
}

// Acha 'agulha' em txt[0..n) sem diferenciar maiusculas. nullptr = nao tem.
static const char* achar_texto(const char* txt, size_t n, const char* agulha)
{
  const size_t m = strlen(agulha);
  for (size_t i = 0; i + m <= n; ++i) {
    if (strncasecmp(txt + i, agulha, m) == 0) { return txt + i; }
  }
  return nullptr;
}

// Limpa o trecho (quebras de linha viram espaco) e junta num texto de ate
// TAB5_LAN_NOME-1 bytes. false = nada aproveitavel.
static bool limpar_trecho(const char* ini, size_t n, char* out)
{
  char tmp[TAB5_LAN_NOME * 2];
  if (n >= sizeof(tmp)) { n = sizeof(tmp) - 1; }
  for (size_t i = 0; i < n; ++i) {
    const char c = ini[i];
    tmp[i] = (c == '\r' || c == '\n' || c == '\t') ? ' ' : c;
  }
  // Tira os espacos das pontas.
  size_t a = 0, b = n;
  while (a < b && tmp[a] == ' ') { ++a; }
  while (b > a && tmp[b - 1] == ' ') { --b; }
  return b > a && lan_dns_limpar_nome(tmp + a, b - a, out);
}

// Do que o aparelho respondeu, tira o <title> (ou, sem ele, o Server:) e o poe em
// 'detalhe'. false = nao havia nada aproveitavel (ou nao era HTTP).
static bool detalhe_do_banner(const char* resp, size_t n, size_t corpo_ini, char* detalhe)
{
  if (n < 12 || strncmp(resp, "HTTP/", 5) != 0) { return false; }
  char out[TAB5_LAN_NOME];

  // <title>...</title> no corpo.
  if (corpo_ini < n) {
    const char* corpo = resp + corpo_ini;
    const size_t nc = n - corpo_ini;
    const char* t = achar_texto(corpo, nc, "<title>");
    if (t) {
      t += 7;
      const char* fim = achar_texto(t, (size_t)(corpo + nc - t), "</title>");
      if (fim && limpar_trecho(t, (size_t)(fim - t), out)) { lan_dns_copiar_texto(detalhe, out); return true; }
    }
  }
  // Server: nos cabecalhos (cada linha comeca depois de um '\n').
  const size_t cab = corpo_ini < n ? corpo_ini : n;
  for (size_t i = 0; i < cab; ++i) {
    if (i > 0 && resp[i - 1] != '\n') { continue; }
    if (i + 7 <= cab && strncasecmp(resp + i, "Server:", 7) == 0) {
      size_t j = i + 7;
      size_t fim = j;
      while (fim < cab && resp[fim] != '\r' && resp[fim] != '\n') { ++fim; }
      if (limpar_trecho(resp + j, fim - j, out)) { lan_dns_copiar_texto(detalhe, out); return true; }
      break;
    }
  }
  return false;
}

// Pega o banner de ip (porta 80 ou 8080 aberta) e grava em 'detalhe' do aparelho 'i'
// se ele continua vazio.
static void pegar_banner(fundo_t* f, int i, const char* ip, uint16_t porta)
{
  size_t corpo = 0;
  const int n = lan_http_get(f, ip, porta, "/", s_banner, sizeof(s_banner), BANNER_PRAZO_MS, &corpo);
  if (n <= 0) { return; }
  char detalhe[TAB5_LAN_DETALHE];
  if (!detalhe_do_banner(s_banner, (size_t)n, corpo, detalhe)) { return; }
  Trava::Guarda g(g_lan_trava);
  if (g_lan.aparelhos[i].detalhe[0] == '\0') {
    snprintf(g_lan.aparelhos[i].detalhe, sizeof(g_lan.aparelhos[i].detalhe), "%s", detalhe);
    ++g_lan_versao;
  }
}

// ---------------------------------------------------------------------------
// A ACAO
// ---------------------------------------------------------------------------
bool lan_portas_executar(fundo_t* f, int pct_ini, int pct_fim)
{
  const int i80 = indice_porta(80), i8080 = indice_porta(8080);
  int total;
  { Trava::Guarda g(g_lan_trava); total = g_lan.n_aparelhos; }

  for (int i = 0; i < total; ++i) {
    if (!lan_pode_seguir(true)) { return false; }
    lan_progresso(pct_ini + (pct_fim - pct_ini) * i / (total > 0 ? total : 1), LAN_E_PORTAS);

    // O que precisamos do aparelho (copia: sem segurar a trava durante a rede).
    char ip[16];
    bool pular = false, sem_detalhe = false;
    {
      Trava::Guarda g(g_lan_trava);
      const tab5_lan_aparelho_t& a = g_lan.aparelhos[i];
      snprintf(ip, sizeof(ip), "%s", a.ip);
      pular = (a.flags & LAN_F_ESTE) || a.tipo == LAN_TIPO_ESTE;
      sem_detalhe = a.detalhe[0] == '\0';
    }
    struct in_addr ia;
    if (pular || inet_pton(AF_INET, ip, &ia) != 1) { continue; }

    uint32_t mascara = 0;
    bool completo = true;
    if (!varrer_aparelho(f, ia.s_addr, &mascara, &completo)) { return false; }
    if (!completo) { ESP_LOGW(TAG, "%s: sem socket, aparelho pulado", ip); continue; }
    {
      Trava::Guarda g(g_lan_trava);
      g_lan.aparelhos[i].portas = mascara;
      g_lan.aparelhos[i].flags |= LAN_F_PORTAS;
      ++g_lan_versao;
    }

    // Banner: so com 80 (ou 8080) aberta e sem detalhe de outra fonte.
    if (sem_detalhe) {
      uint16_t porta = 0;
      if (i80 >= 0 && (mascara & (1u << i80))) { porta = 80; }
      else if (i8080 >= 0 && (mascara & (1u << i8080))) { porta = 8080; }
      if (porta) { pegar_banner(f, i, ip, porta); }
    }
  }
  return fundo_rodando(f);
}
