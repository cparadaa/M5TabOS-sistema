// Berry ao vivo - ver berry_espelho.hpp (o formato dos comandos e o desenho do todo).

#include "berry_espelho.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "app.h"
#include "pool_tarefas.h"
#include "tab5_web.hpp"
#include "berry_fantasma.hpp"

static const char* TAG = "berry_espelho";

#define BUF_MAX    (64 * 1024)   // um quadro (ou varios juntos) do navegador; PSRAM
#define TEXTO_MAX  300           // um texto maior e cortado (no limite de um caractere UTF-8)

volatile bool s_espelho_ativo = false;

// TUDO ABAIXO e protegido por s_trava (curta: so copia bytes e troca indices).
// Quem mexe: a tarefa do Berry (os ganchos de 'tela'), a interface (inicio e
// fim do quadro), a tarefa do servidor (conectar/fechar) e a de envio.
static SemaphoreHandle_t s_trava  = nullptr;
static SemaphoreHandle_t s_acorda = nullptr;   // binario: "ha buffer pronto" ou "pode sair"

static uint8_t* s_buf[2]  = { nullptr, nullptr };   // os dois buffers (PSRAM, so com cliente)
static size_t   s_n[2]    = { 0, 0 };               // bytes usados em cada um
static int      s_enc     = 0;                      // o que esta sendo preenchido
static int      s_pronto  = -1;                     // o que a tarefa de envio esta mandando (-1 = nenhum)
static size_t   s_pronto_n = 0;
static size_t   s_fim_ok  = 0;                      // ate onde o buffer em preenchimento tem quadros completos
static bool     s_em_quadro   = false;              // entre quadro_inicio e quadro_fim
static bool     s_descartando = false;              // estourou o buffer: o resto deste quadro e jogado fora
static bool     s_pedir_completo = false;           // perdeu algo: o proximo quadro pede redesenho completo
static bool     s_pausado = false;                  // a pagina esta escondida ("pausa"): nenhum quadro e gravado
static uint32_t s_hash_ult = 0;                     // o hash (FNV-1a) do ultimo quadro que foi para o buffer
static bool     s_hash_ok  = false;                 // s_hash_ult vale (false = o proximo quadro sai sempre)
static bool     s_solto    = false;                 // houve comando FORA de um quadro desde o ultimo quadro (ex.: desenho numa camada)
static int      s_fd      = -1;                     // a conexao do navegador
static bool     s_sair    = false;                  // a conexao caiu: a tarefa de envio sai
static bool     s_viva    = false;                  // a tarefa de envio existe (ainda nao liberou os buffers)
static int      s_larg    = 0;                      // largura/altura da ultima area mandada no QUADRO_INICIO (limite dos toques)
static int      s_alt     = 0;
static bool     s_dedo_baixo = false;               // o dedo remoto esta pressionado
static int      s_dedo_x = 0, s_dedo_y = 0;         // o ultimo ponto dele (relativo a area)

static void travar(void)    { xSemaphoreTake(s_trava, portMAX_DELAY); }
static void destravar(void) { xSemaphoreGive(s_trava); }

// FNV-1a de 32 bits: simples e rapido; basta para saber se um quadro repetiu.
static uint32_t fnv1a(const uint8_t* b, size_t n)
{
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; ++i) { h = (h ^ b[i]) * 16777619u; }
  return h;
}

// O redesenho completo: do app fantasma (so no navegador) ou da tela do Tab5.
static void pedir_completo(void)
{
  if (berry_fantasma_ativo()) { berry_fantasma_redesenhar(true); }
  else                        { sistema_pedir_redesenho_completo(); }
}

void berry_espelho_iniciar(void)
{
  if (!s_trava)  { s_trava = xSemaphoreCreateMutex(); }
  if (!s_acorda) { s_acorda = xSemaphoreCreateBinary(); }
}

// ---------------------------------------------------------------------------
// OS BUFFERS
// ---------------------------------------------------------------------------
// Entrega o buffer em preenchimento a tarefa de envio. Com a trava, e so se
// ela esta livre (s_pronto < 0): o outro buffer e dela ate terminar.
static void trocar_travado(void)
{
  s_pronto   = s_enc;
  s_pronto_n = s_n[s_enc];
  s_enc     ^= 1;
  s_n[s_enc] = 0;
  s_fim_ok   = 0;
}

// Poe bytes no buffer em preenchimento (com a trava). Sem espaco: dentro do
// quadro, descarta o resto dele; fora dele (comando de camada solto), so marca.
static void anexar_travado(const uint8_t* b, size_t n)
{
  if (!s_espelho_ativo || s_pausado || s_descartando) { return; }
  if (s_n[s_enc] + n > BUF_MAX) {
    if (s_em_quadro) { s_descartando = true; } else { s_pedir_completo = true; }
    return;
  }
  memcpy(s_buf[s_enc] + s_n[s_enc], b, n);
  s_n[s_enc] += n;
  if (!s_em_quadro) { s_fim_ok = s_n[s_enc]; s_solto = true; }
}

static void anexar(const uint8_t* b, size_t n)
{
  if (!s_espelho_ativo) { return; }
  travar();
  anexar_travado(b, n);
  destravar();
}

// Monta um comando na pilha (pequeno) antes de ir ao buffer.
struct reg_t {
  uint8_t b[24 + TEXTO_MAX];
  size_t  n = 0;
  reg_t(int op, int alvo) { u8(op); u8(alvo); }
  void u8(int v)  { b[n++] = (uint8_t)v; }
  void i16(int v) {
    if (v < -32768) { v = -32768; } else if (v > 32767) { v = 32767; }
    b[n++] = (uint8_t)(v & 0xFF);
    b[n++] = (uint8_t)((v >> 8) & 0xFF);
  }
  void u16(int v) { b[n++] = (uint8_t)(v & 0xFF); b[n++] = (uint8_t)((v >> 8) & 0xFF); }   // cor RGB565, tamanho de texto
  void texto(const char* t) {
    size_t k = strlen(t);
    if (k > TEXTO_MAX) { k = TEXTO_MAX; while (k > 0 && (t[k] & 0xC0) == 0x80) { --k; } }   // nao parte um caractere UTF-8
    u16((int)k);
    memcpy(b + n, t, k);
    n += k;
  }
  void mandar() { anexar(b, n); }
};

// ---------------------------------------------------------------------------
// A TAREFA DE ENVIO
// ---------------------------------------------------------------------------
// Existe so enquanto ha um navegador conectado (vaga do pool_tarefas: pilha
// estatica, nada de heap). Manda o buffer pronto como UM quadro binario. A
// interface so troca indices; quem espera a rede (tab5_web_ws_enviar pode
// demorar) e esta tarefa. Ao sair, e ELA quem libera os buffers: assim nunca
// se libera um buffer que esta sendo enviado (e a tarefa do servidor, que
// chama berry_espelho_fechou, nao espera por ela - nada de impasse).
static void corpo_envio(void*)
{
  bool sair = false;
  while (!sair) {
    xSemaphoreTake(s_acorda, portMAX_DELAY);
    for (;;) {
      travar();
      sair = s_sair;
      const int i = s_pronto;
      const size_t n = s_pronto_n;
      const int fd = s_fd;
      destravar();
      if (sair || i < 0) { break; }
      const bool ok = fd >= 0 && tab5_web_ws_enviar(fd, s_buf[i], n, false);   // o buffer i e so meu ate eu liberar
      travar();
      s_pronto = -1;
      if (!ok) { s_pedir_completo = true; }   // o navegador perdeu um pedaco: redesenho completo
      // Enquanto eu mandava, quadros ja podem ter fechado no outro buffer: manda-los agora.
      const bool de_novo = s_espelho_ativo && !s_em_quadro && s_n[s_enc] > 0;
      if (de_novo) { trocar_travado(); }
      destravar();
      if (!de_novo) { break; }
    }
  }
  travar();
  for (int k = 0; k < 2; ++k) { heap_caps_free(s_buf[k]); s_buf[k] = nullptr; }
  s_viva = false;
  destravar();
}

// ---------------------------------------------------------------------------
// CONECTAR E FECHAR
// ---------------------------------------------------------------------------
// O navegador mandou "ola". Um cliente por vez: se ja ha um, o novo SUBSTITUI
// (o mais simples e o que nao trava se a aba antiga sumiu sem fechar).
static bool conectar(int fd)
{
  if (!s_trava) { return false; }
  travar();
  if (!s_espelho_ativo) {
    if (s_viva) { destravar(); return false; }   // a tarefa da conexao anterior ainda esta saindo: o navegador tenta de novo
    s_buf[0] = (uint8_t*)heap_caps_malloc(BUF_MAX, MALLOC_CAP_SPIRAM);
    s_buf[1] = (uint8_t*)heap_caps_malloc(BUF_MAX, MALLOC_CAP_SPIRAM);
    s_n[0] = s_n[1] = 0;
    s_enc = 0; s_pronto = -1; s_pronto_n = 0;
    s_sair = false;
    s_viva = true;
    xSemaphoreTake(s_acorda, 0);   // zera um aviso velho
    if (!s_buf[0] || !s_buf[1] || !pool_criar(nullptr, corpo_envio, nullptr, "berry_esp", 4096, 2, DONO_SERVICO, "Berry ao vivo")) {
      heap_caps_free(s_buf[0]); heap_caps_free(s_buf[1]);
      s_buf[0] = s_buf[1] = nullptr;
      s_viva = false;
      destravar();
      ESP_LOGW(TAG, "sem memoria ou sem tarefa para o espelho");
      return false;
    }
    s_espelho_ativo = true;   // por ultimo: os ganchos so gravam com tudo pronto
  }
  if (s_dedo_baixo) {   // a aba substituida deixou o dedo pressionado
    const area_t a = sistema_area();
    sistema_dedo_remoto(a.x + s_dedo_x, a.y + s_dedo_y, false);
    s_dedo_baixo = false;
  }
  s_fd = fd;
  s_larg = s_alt = 0;         // toques so depois do primeiro QUADRO_INICIO deste cliente
  s_n[s_enc] = 0;             // o cliente novo comeca do zero: o redesenho completo abaixo manda tudo
  s_fim_ok = 0;
  s_descartando = false;
  s_pedir_completo = false;
  s_pausado = false;     // conexao nova comeca ao vivo
  s_hash_ok = false;     // o primeiro quadro (completo) sai sempre
  destravar();
  pedir_completo();   // o navegador recebe a tela inteira (e a largura/altura, no QUADRO_INICIO)
  ESP_LOGI(TAG, "tela ao vivo conectada (fd %d)", fd);
  return true;
}

// O navegador saiu: o fantasma fecha. Numa vaga do pool - fechar espera o script
// em curso, e a tarefa do servidor (que chama berry_espelho_fechou) nao deve esperar.
// Se outra aba ja conectou nesse meio tempo, o fantasma e dela: fica.
static void fechar_fantasma_sem_navegador(void*)
{
  if (!berry_espelho_ativo()) { berry_fantasma_fechar(); }
}

void berry_espelho_fechou(int fd)
{
  if (!s_trava) { return; }
  travar();
  const bool meu = fd == s_fd;   // a aba substituida fecha depois: nao e ela
  const bool soltar = meu && s_dedo_baixo;
  if (meu) {
    s_fd = -1;
    s_dedo_baixo = false;
    s_pausado = false;
    s_espelho_ativo = false;
    s_sair = true;
  }
  destravar();
  if (soltar) {   // fechou com o dedo pressionado: solta (senao so pelo tempo de seguranca)
    const area_t a = sistema_area();
    sistema_dedo_remoto(a.x + s_dedo_x, a.y + s_dedo_y, false);
  }
  if (meu) {
    xSemaphoreGive(s_acorda);   // a tarefa de envio sai e libera os buffers
    if (berry_fantasma_ativo()) { pool_criar(nullptr, fechar_fantasma_sem_navegador, nullptr, "berry_fant", 4096, 2); }
    ESP_LOGI(TAG, "tela ao vivo fechada");
  }
}

// O DEDO do navegador: "d x y p", coordenadas RELATIVAS a area do app. Vira um
// dedo na tela (sistema_dedo_remoto): so grava o estado, a interface o entrega
// igual ao dedo real (clique, rolagem, toque por nivel, gestos). Fora da area o
// ponto e recortado para dentro (um arraste que sai da janela continua valendo);
// na soltura vale o ULTIMO ponto, nao o do texto.
static void tratar_dedo_remoto(int fd, const char* txt)
{
  int x = 0, y = 0, p = 0;
  char fim = 0;
  if (sscanf(txt, "d %d %d %d%c", &x, &y, &p, &fim) != 3 || (p != 0 && p != 1)) { return; }
  travar();
  const bool meu = fd == s_fd;
  const int larg = s_larg, alt = s_alt;
  const bool fantasma = berry_fantasma_ativo();
  if (meu && larg > 0 && alt > 0) {
    if (p) {
      s_dedo_x = x < 0 ? 0 : x >= larg ? larg - 1 : x;
      s_dedo_y = y < 0 ? 0 : y >= alt  ? alt - 1  : y;
    }
    s_dedo_baixo = p == 1 && !fantasma;   // o dedo do fantasma nao e do sistema: nada a soltar ao fechar
  }
  const int px = s_dedo_x, py = s_dedo_y;
  destravar();
  if (!meu || larg <= 0 || alt <= 0) { return; }
  if (fantasma) { berry_fantasma_dedo(px, py, p == 1); return; }   // coordenadas da area, sem somar o canto dela
  const area_t a = sistema_area();   // a area de AGORA (a rotacao pode ter mudado): soma o canto dela
  sistema_dedo_remoto(a.x + px, a.y + py, p == 1);
}

// A TECLA do navegador: "k codigo mod texto". codigo e mod em decimal; o texto
// (UTF-8, ate 7 bytes) e o resto da linha depois do segundo espaco, e pode faltar.
static void tratar_tecla_remota(int fd, const char* txt)
{
  char* fim = nullptr;
  const char* p = txt + 1;
  const long codigo = strtol(p, &fim, 10);
  if (fim == p) { return; }
  p = fim;
  const long mod = strtol(p, &fim, 10);
  if (fim == p) { return; }
  if (codigo < 0 || codigo > 255 || mod < 0 || mod > 255) { return; }
  p = fim;
  if (*p == ' ') { ++p; }       // o separador do texto; o texto em si pode ter espacos
  const size_t n = strlen(p);
  if (n > 7) { return; }
  travar();
  const bool meu = fd == s_fd;
  destravar();
  if (!meu) { return; }
  tab5_tecla_t ev = {};
  memcpy(ev.texto, p, n);       // ja zerado: o terminador esta la
  ev.codigo = (uint8_t)codigo;
  ev.mod = (uint8_t)mod;
  if (berry_fantasma_ativo()) { berry_fantasma_tecla(&ev); }   // o app que roda por tras
  else                        { sistema_tecla_remota(&ev); }
}

// "pausa" (a pagina foi escondida) ou "volta" (voltou a ser vista). Pausado, nada
// vai ao buffer e o app fantasma espera; ao voltar, o redesenho completo deixa o
// navegador igual ao app. O app do Tab5 (nao fantasma) segue rodando: so o espelho cala.
static void tratar_pausa(int fd, bool pausa)
{
  travar();
  const bool meu = fd == s_fd;
  if (meu) {
    s_pausado = pausa;
    if (pausa && s_em_quadro) { s_descartando = true; }   // o quadro pela metade nao vai (o fim joga fora)
    if (!pausa) { s_hash_ok = false; }                     // o redesenho completo sai sempre
  }
  destravar();
  if (!meu) { return; }
  berry_fantasma_pausar(pausa);
  if (!pausa) { pedir_completo(); }
}

// UM QUADRO do WebSocket: o "ola" do navegador (abre a conexao), o dedo, as teclas,
// a pausa/volta da pagina e o "vivo" (que so avisa que ha alguem: nada a fazer).
esp_err_t berry_espelho_ws(httpd_req_t* req)
{
  httpd_ws_frame_t q = {};
  if (httpd_ws_recv_frame(req, &q, 0) != ESP_OK) { return ESP_FAIL; }
  if (q.len == 0 || q.len > 64) { return q.len ? ESP_FAIL : ESP_OK; }
  uint8_t b[65];
  q.payload = b;
  const esp_err_t r = httpd_ws_recv_frame(req, &q, q.len);
  if (r != ESP_OK) { return r; }
  b[q.len] = 0;
  if (q.type != HTTPD_WS_TYPE_TEXT) { return ESP_OK; }
  if (!strcmp((const char*)b, "ola")) {
    return conectar(httpd_req_to_sockfd(req)) ? ESP_OK : ESP_FAIL;
  }
  const int fd = httpd_req_to_sockfd(req);
  if (!strcmp((const char*)b, "vivo")) { return ESP_OK; }
  if (!strcmp((const char*)b, "pausa")) { tratar_pausa(fd, true);  return ESP_OK; }
  if (!strcmp((const char*)b, "volta")) { tratar_pausa(fd, false); return ESP_OK; }
  if (b[0] == 'd') { tratar_dedo_remoto(fd, (const char*)b); }
  else if (b[0] == 'k') { tratar_tecla_remota(fd, (const char*)b); }
  return ESP_OK;
}

// ---------------------------------------------------------------------------
// O QUADRO
// ---------------------------------------------------------------------------
void berry_espelho_quadro_inicio(int largura, int altura, bool tudo)
{
  if (!s_espelho_ativo) { return; }
  travar();
  if (s_pausado) { destravar(); return; }   // pagina escondida: nao ha quadro
  const bool completo = s_pedir_completo;
  s_pedir_completo = false;
  if (completo) { s_hash_ok = false; }      // perdeu algo: este quadro sai mesmo se repetir
  s_em_quadro = true;
  s_descartando = false;
  s_larg = largura;
  s_alt = altura;
  destravar();
  // Perdeu um pedaco (estouro ou envio que falhou): o app repinta tudo, e o
  // navegador volta a ficar igual. Seguro daqui: so marca (de dentro da interface nem acorda).
  if (completo) { pedir_completo(); }
  reg_t r(ESPELHO_QUADRO_INICIO, 0);
  r.i16(largura); r.i16(altura); r.u8(tudo);
  r.mandar();
}

void berry_espelho_quadro_fim(void)
{
  if (!s_espelho_ativo) { return; }
  bool acordar = false;
  travar();
  if (s_em_quadro) {
    const uint8_t fim[2] = { ESPELHO_QUADRO_FIM, 0 };
    anexar_travado(fim, sizeof(fim));
    if (s_descartando) {
      s_n[s_enc] = s_fim_ok;   // joga fora o quadro pela metade; os completos anteriores ficam
      s_descartando = false;
      s_pedir_completo = true;
    } else {
      // Quadro igual ao ultimo? Nao manda: o navegador ja o mostra. Aqui s_fim_ok ainda e
      // o comeco deste quadro no buffer. Com comando solto antes (desenho numa camada), o
      // quadro pode colar algo que mudou: sai sempre.
      const uint32_t h = fnv1a(s_buf[s_enc] + s_fim_ok, s_n[s_enc] - s_fim_ok);
      if (s_hash_ok && !s_solto && h == s_hash_ult) { s_n[s_enc] = s_fim_ok; }
      else                                          { s_fim_ok = s_n[s_enc]; s_hash_ult = h; s_hash_ok = true; }
      s_solto = false;
    }
    s_em_quadro = false;
    // Tarefa de envio livre: entrega. Ocupada: o quadro espera junto com os proximos (ela confere ao terminar).
    if (s_pronto < 0 && s_n[s_enc] > 0) { trocar_travado(); acordar = true; }
  }
  destravar();
  if (acordar) { xSemaphoreGive(s_acorda); }
}

// ---------------------------------------------------------------------------
// OS COMANDOS (um por desenho de 'tela')
// ---------------------------------------------------------------------------
void berry_espelho_limpar(int alvo, uint16_t cor)
{
  reg_t r(ESPELHO_LIMPAR, alvo);
  r.u16(cor);
  r.mandar();
}

void berry_espelho_ret(int alvo, int x, int y, int l, int a, uint16_t cor, bool cheio)
{
  reg_t r(ESPELHO_RET, alvo);
  r.i16(x); r.i16(y); r.i16(l); r.i16(a); r.u16(cor); r.u8(cheio);
  r.mandar();
}

void berry_espelho_circ(int alvo, int x, int y, int rad, uint16_t cor, bool cheio)
{
  reg_t r(ESPELHO_CIRC, alvo);
  r.i16(x); r.i16(y); r.i16(rad); r.u16(cor); r.u8(cheio);
  r.mandar();
}

void berry_espelho_linha(int alvo, int x0, int y0, int x1, int y1, uint16_t cor)
{
  reg_t r(ESPELHO_LINHA, alvo);
  r.i16(x0); r.i16(y0); r.i16(x1); r.i16(y1); r.u16(cor);
  r.mandar();
}

void berry_espelho_texto(int alvo, int x, int y, float tam, uint16_t cor, int alinh, const char* txt)
{
  reg_t r(ESPELHO_TEXTO, alvo);
  r.i16(x); r.i16(y); r.i16((int)(tam * 10.0f + 0.5f)); r.u16(cor); r.u8(alinh);
  r.texto(txt);
  r.mandar();
}

void berry_espelho_arred(int alvo, int x, int y, int l, int a, int rad, uint16_t cor, bool cheio)
{
  reg_t r(ESPELHO_ARRED, alvo);
  r.i16(x); r.i16(y); r.i16(l); r.i16(a); r.i16(rad); r.u16(cor); r.u8(cheio);
  r.mandar();
}

void berry_espelho_tri(int alvo, int x0, int y0, int x1, int y1, int x2, int y2, uint16_t cor, bool cheio)
{
  reg_t r(ESPELHO_TRI, alvo);
  r.i16(x0); r.i16(y0); r.i16(x1); r.i16(y1); r.i16(x2); r.i16(y2); r.u16(cor); r.u8(cheio);
  r.mandar();
}

void berry_espelho_pixel(int alvo, int x, int y, uint16_t cor)
{
  reg_t r(ESPELHO_PIXEL, alvo);
  r.i16(x); r.i16(y); r.u16(cor);
  r.mandar();
}

void berry_espelho_botao(int alvo, int x, int y, int l, int a, uint16_t cor, const char* txt)
{
  reg_t r(ESPELHO_BOTAO, alvo);
  r.i16(x); r.i16(y); r.i16(l); r.i16(a); r.u16(cor);
  r.texto(txt);
  r.mandar();
}

void berry_espelho_camada_criar(int n, int l, int a)
{
  reg_t r(ESPELHO_CAMADA_CRIAR, 0);
  r.u8(n); r.i16(l); r.i16(a);
  r.mandar();
}

void berry_espelho_camada_liberar(int n)
{
  reg_t r(ESPELHO_CAMADA_LIBERAR, 0);
  r.u8(n);
  r.mandar();
}

void berry_espelho_colar(int alvo, int n, int x, int y, int rx, int ry, int rl, int ra)
{
  reg_t r(ESPELHO_COLAR, alvo);
  r.u8(n); r.i16(x); r.i16(y); r.i16(rx); r.i16(ry); r.i16(rl); r.i16(ra);
  r.mandar();
}
