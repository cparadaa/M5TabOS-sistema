// RADIO ONLINE - a tarefa de rede: abre a conexao (http ou https), segue os
// redirecionamentos, tira o titulo (ICY) do meio do fluxo e entrega o AUDIO
// ao anel. Reconecta sozinha quando cai.
//
// UMA TAREFA POR SESSAO (pilha de 12 KB na PSRAM, prioridade 2): o TLS e o
// HTTP precisam da pilha, e a interna e curta. Ela so escreve no anel da
// sessao dela; quem le, decodifica e toca e o laco (tab5_webradio.cpp).
//
// A SESSAO (wr_sessao_t) e tudo o que e de UMA conexao: a flag de parar, a fase,
// o anel, os cabecalhos, o cortador ICY e os resultados (erro, titulo, nome,
// reconexoes). Dois donos contados: o laco e a tarefa. O laco, ao trocar de
// estacao, pausar ou parar, so marca o "parar" e ESQUECE a sessao: a tarefa vira
// zumbi, termina sozinha (ate 8 s numa abertura em curso) e solta o que e dela.
// Ninguem espera por ela, e ela so escreve na PROPRIA sessao - nunca no estado
// publico. O laco le os resultados da sessao ATUAL (wr_rede_novidades).
//
// POR QUE open + fetch_headers + read, E NAO perform: o perform le a resposta
// inteira para um buffer; aqui o fluxo nunca acaba. O cabecalho da resposta so
// e lido pelo evento HTTP_EVENT_ON_HEADER (o cliente nao guarda os de ICY).
//
// O PROTOCOLO ICY (o "SHOUTcast"): o pedido leva "Icy-MetaData: 1"; se a
// resposta trouxer "icy-metaint: N", a cada N bytes de audio vem 1 byte L e,
// depois, L x 16 bytes de texto "StreamTitle='Artista - Musica';". Esses bytes
// saem do fluxo ANTES de ir ao anel: o decodificador nunca os ve.
#include "tab5_webradio_interno.hpp"
#include "tab5_unicode.hpp"   // tab5_utf8_valido
#include "tab5_memoria.hpp"
#include "tab5_wifi.hpp"
#include "tab5_traduzivel.h"   // N_(): marca o texto; a tela traduz com tr()

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <strings.h>

static const char* TAG = "webradio";

#define REDE_PILHA          12288
#define REDE_PRIORIDADE     2
#define TIMEOUT_LEITURA_MS  2000                 // por leitura: a tarefa olha o "parar" a cada tanto
// Para ABRIR (DNS, TCP e o aperto de maos do TLS a 180 MHz) 2 s e pouco: um
// servidor longe estourava e virava "fora do ar". So a abertura usa este; ao
// comecar a ler, o prazo volta a TIMEOUT_LEITURA_MS.
#define TIMEOUT_ABRIR_MS    8000
#define SEM_DADOS_US        (8LL * 1000 * 1000)  // 8 s sem byte nenhum = travou: reconecta
#define SEM_WIFI_ESPERA_MS  15000                // sem Wi-Fi: espera ate isto, sem contar tentativa
#define DESISTE_US          (5LL * 60 * 1000 * 1000)   // 5 min sem conseguir: desiste
#define BOM_US              (30LL * 1000 * 1000)       // tocando bem por isto: a espera volta a 1 s
#define CONSEGUIU_US        (5LL * 1000 * 1000)        // transmitiu por isto: conta como "conseguiu"
#define REDIRECIONA_MAX     3
#define BLOCO_INTERNO_MIN   (32 * 1024)          // maior bloco da RAM interna para abrir uma conexao
#define LEITURA_BYTES       4096
#define ICY_TEXTO_MAX       4080                 // 255 x 16
#define ICY_METAINT_MAX     65536
#define TITULO_MAX          64                   // com o NUL: 63 bytes de texto

// ---------------------------------------------------------------------------
// A SESSAO
// ---------------------------------------------------------------------------
typedef enum { ICY_AUDIO, ICY_TAMANHO, ICY_TEXTO } icy_fase_t;

// Alocada na PSRAM (a pilha da tarefa fica para o TLS), uma por conexao.
struct wr_sessao_t {
  // controle (atomicos: o laco e a tarefa)
  std::atomic<bool>     parar{false};      // pedido de parada, consultado a cada leitura
  std::atomic<int>      fase{WR_REDE_CONECTANDO};
  std::atomic<int>      formato_dica{WR_FMT_NADA};
  std::atomic<uint32_t> icy_br{0};
  std::atomic<bool>     novo{false};       // os resultados abaixo mudaram
  std::atomic<int>      donos{2};          // o laco e a tarefa de rede
  wr_anel_t*            anel = nullptr;
  char                  url[WEBRADIO_URL];

  // resultados para o laco (sob g_wr_trava)
  char     erro[64];
  char     titulo[64];
  char     nome[WEBRADIO_NOME];
  uint32_t reconexoes;

  // cabecalhos da resposta (zerados a cada redirecionamento)
  char     tipo[64];
  char     icy_nome[128];
  bool     tem_metaint;
  long     metaint;          // -1 = valor que nao e numero
  int      br;
  // o cortador ICY: estado puro entre uma leitura e outra
  uint32_t   icy_intervalo;  // 0 = sem metadados nesta conexao
  icy_fase_t icy_fase;
  uint32_t   falta_audio;
  uint32_t   falta_texto;
  uint32_t   texto_n;
  char       texto[ICY_TEXTO_MAX + 1];
  uint8_t    leitura[LEITURA_BYTES];
};

// Quantas tarefas de rede vivem (a atual e as zumbis).
static std::atomic<int> s_vivas{0};

// Solta um dono; o ultimo libera a sessao e o anel dela.
static void soltar(wr_sessao_t* s)
{
  if (s->donos.fetch_sub(1) == 1) {
    wr_anel_liberar(s->anel);
    s->~wr_sessao_t();
    heap_caps_free(s);
  }
}

void wr_rede_esquecer(wr_sessao_t* s)
{
  s->parar.store(true);
  soltar(s);
}

int            wr_rede_vivas(void)                         { return s_vivas.load(); }
wr_anel_t*     wr_rede_anel(const wr_sessao_t* s)          { return s->anel; }
wr_rede_fase_t wr_rede_fase(const wr_sessao_t* s)          { return (wr_rede_fase_t)s->fase.load(); }
wr_formato_t   wr_rede_formato_dica(const wr_sessao_t* s)  { return (wr_formato_t)s->formato_dica.load(); }
uint16_t       wr_rede_icy_br(const wr_sessao_t* s)        { return (uint16_t)s->icy_br.load(); }

bool wr_rede_novidades(wr_sessao_t* s, wr_novidades_t* out)
{
  if (!s->novo.exchange(false)) { return false; }
  Trava::Guarda g(g_wr_trava);
  snprintf(out->erro, sizeof(out->erro), "%s", s->erro);
  snprintf(out->titulo, sizeof(out->titulo), "%s", s->titulo);
  snprintf(out->nome, sizeof(out->nome), "%s", s->nome);
  out->reconexoes = s->reconexoes;
  return true;
}

// Resultados que a tarefa reporta ao laco (so na sessao dela). Cada um avisa
// com 'novo'; so o laco os leva ao estado publico.
static void definir_erro(wr_sessao_t* s, const char* texto)   // "" limpa
{
  Trava::Guarda g(g_wr_trava);
  if (!strcmp(s->erro, texto)) { return; }
  snprintf(s->erro, sizeof(s->erro), "%s", texto);
  s->novo.store(true);
}

static void contar_reconexao(wr_sessao_t* s)
{
  Trava::Guarda g(g_wr_trava);
  ++s->reconexoes;
  s->novo.store(true);
}

// O titulo que o servidor mandou (ja limpo, UTF-8, ate 63 bytes).
static void definir_titulo(wr_sessao_t* s, const char* titulo)
{
  Trava::Guarda g(g_wr_trava);
  if (!strcmp(s->titulo, titulo)) { return; }
  snprintf(s->titulo, sizeof(s->titulo), "%s", titulo);
  s->novo.store(true);
}

// O nome da estacao que o servidor disse (icy-name); o laco so o usa se o
// pedido veio sem nome.
static void definir_nome(wr_sessao_t* s, const char* nome)
{
  Trava::Guarda g(g_wr_trava);
  if (!strcmp(s->nome, nome)) { return; }
  snprintf(s->nome, sizeof(s->nome), "%s", nome);
  s->novo.store(true);
}

// ---------------------------------------------------------------------------
// URL
// ---------------------------------------------------------------------------
// So http:// ou https://, 1..511 bytes, com host, sem espaco nem controle.
bool wr_url_valida(const char* url)
{
  if (!url) { return false; }
  const size_t n = strnlen(url, WEBRADIO_URL);
  if (n == 0 || n >= WEBRADIO_URL) { return false; }
  size_t host;
  if (!strncasecmp(url, "http://", 7))       { host = 7; }
  else if (!strncasecmp(url, "https://", 8)) { host = 8; }
  else { return false; }
  for (size_t i = 0; i < n; ++i) {
    const unsigned char c = (unsigned char)url[i];
    if (c <= ' ' || c == 0x7F) { return false; }   // espaco e controles
  }
  // O host tem que existir: depois do "//" nao pode vir ja o caminho, a porta ou o fim.
  if (host >= n || url[host] == '/' || url[host] == '?' || url[host] == '#' || url[host] == ':') { return false; }
  return true;
}

// O caminho da URL (sem a pesquisa) termina com 'sufixo'?
static bool caminho_termina_com(const char* url, const char* sufixo)
{
  const char* fim = url + strcspn(url, "?#");
  const size_t m = strlen(sufixo);
  return (size_t)(fim - url) >= m && !strncasecmp(fim - m, sufixo, m);
}

// ---------------------------------------------------------------------------
// TEXTO DO SERVIDOR: UTF-8 valido, sem controles, cortado
// ---------------------------------------------------------------------------
// Copia 'src' para 'out' (cap bytes com o NUL): o que nao for UTF-8 valido e
// lido como Latin-1 (o que muitos servidores mandam), os controles saem, os
// espacos das pontas tambem, e o corte nunca parte um caractere ao meio.
static void limpar_texto(const char* src, char* out, size_t cap)
{
  const bool utf8 = tab5_utf8_valido(src);
  size_t k = 0;
  const uint8_t* p = (const uint8_t*)src;
  while (*p) {
    uint8_t seq[4];
    size_t len;
    if (utf8 || *p < 0x80) {
      len = *p < 0x80 ? 1 : *p < 0xE0 ? 2 : *p < 0xF0 ? 3 : 4;   // UTF-8 ja conferido
      memcpy(seq, p, len);
      p += len;
    } else {                                                       // Latin-1 -> UTF-8
      seq[0] = (uint8_t)(0xC0 | (*p >> 6));
      seq[1] = (uint8_t)(0x80 | (*p & 0x3F));
      len = 2;
      ++p;
    }
    if (len == 1 && (seq[0] < 0x20 || seq[0] == 0x7F)) { continue; }   // controle
    if (len == 1 && seq[0] == ' ' && k == 0) { continue; }             // espaco do comeco
    if (k + len >= cap) { break; }
    memcpy(out + k, seq, len);
    k += len;
  }
  while (k && out[k - 1] == ' ') { --k; }
  out[k] = '\0';
}

// ---------------------------------------------------------------------------
// O CORTADOR ICY
// ---------------------------------------------------------------------------
// Entrega audio ao anel. Com o anel cheio espera 50 ms e tenta de novo: a
// janela do TCP enche e o servidor desacelera sozinho. false = pediram para parar.
static bool enviar_audio(wr_sessao_t* s, const uint8_t* d, size_t n)
{
  while (n > 0) {
    if (s->parar.load()) { return false; }
    const size_t k = wr_anel_escrever(s->anel, d, n);
    d += k;
    n -= k;
    if (n > 0) { vTaskDelay(pdMS_TO_TICKS(50)); }
  }
  return true;
}

// O bloco de texto do ICY chegou inteiro: tira o StreamTitle.
static void processar_metadados(wr_sessao_t* s)
{
  s->texto[s->texto_n] = '\0';   // o texto de 255 x 16 bytes e preenchido com NUL, mas nao confio
  char* ini = strstr(s->texto, "StreamTitle='");
  if (!ini) { return; }
  ini += 13;
  char* fim = strstr(ini, "';");
  if (!fim) { return; }
  *fim = '\0';
  char titulo[TITULO_MAX];
  limpar_texto(ini, titulo, sizeof(titulo));
  definir_titulo(s, titulo);
}

// Passa 'n' bytes lidos pelo cortador: o audio vai ao anel, o texto do ICY ao
// titulo. O estado fica em 's' entre uma leitura e outra (um pedaco de texto
// pode chegar em duas leituras). false = pediram para parar.
static bool cortar_icy(wr_sessao_t* s, const uint8_t* in, size_t n)
{
  if (s->icy_intervalo == 0) { return enviar_audio(s, in, n); }   // sem metadados: tudo e audio
  while (n > 0) {
    switch (s->icy_fase) {
      case ICY_AUDIO: {
        const size_t k = n < s->falta_audio ? n : s->falta_audio;
        if (!enviar_audio(s, in, k)) { return false; }
        in += k;
        n -= k;
        s->falta_audio -= (uint32_t)k;
        if (s->falta_audio == 0) { s->icy_fase = ICY_TAMANHO; }
        break;
      }
      case ICY_TAMANHO: {
        const uint32_t l = in[0];   // o tamanho do texto, em blocos de 16 bytes
        ++in;
        --n;
        if (l == 0) {
          s->icy_fase = ICY_AUDIO;
          s->falta_audio = s->icy_intervalo;
        } else {
          s->falta_texto = l * 16;
          s->texto_n = 0;
          s->icy_fase = ICY_TEXTO;
        }
        break;
      }
      case ICY_TEXTO: {
        const size_t k = n < s->falta_texto ? n : s->falta_texto;
        memcpy(s->texto + s->texto_n, in, k);   // falta_texto <= 4080: cabe
        s->texto_n += (uint32_t)k;
        in += k;
        n -= k;
        s->falta_texto -= (uint32_t)k;
        if (s->falta_texto == 0) {
          processar_metadados(s);
          s->icy_fase = ICY_AUDIO;
          s->falta_audio = s->icy_intervalo;
        }
        break;
      }
    }
  }
  return true;
}

// ---------------------------------------------------------------------------
// OS CABECALHOS DA RESPOSTA (so pelo evento: o cliente nao os guarda)
// ---------------------------------------------------------------------------
static void zerar_cabecalhos(wr_sessao_t* s)
{
  s->tipo[0] = '\0';
  s->icy_nome[0] = '\0';
  s->tem_metaint = false;
  s->metaint = 0;
  s->br = 0;
}

static esp_err_t ao_evento(esp_http_client_event_t* ev)
{
  if (ev->event_id != HTTP_EVENT_ON_HEADER || !ev->header_key || !ev->header_value) { return ESP_OK; }
  wr_sessao_t* s = (wr_sessao_t*)ev->user_data;
  const char* k = ev->header_key;
  const char* v = ev->header_value;
  if (!strcasecmp(k, "content-type")) {
    snprintf(s->tipo, sizeof(s->tipo), "%s", v);
  } else if (!strcasecmp(k, "icy-metaint")) {
    char* fim = nullptr;
    const long x = strtol(v, &fim, 10);
    s->tem_metaint = true;
    s->metaint = (fim != v && *fim == '\0') ? x : -1;
  } else if (!strcasecmp(k, "icy-name")) {
    snprintf(s->icy_nome, sizeof(s->icy_nome), "%s", v);
  } else if (!strcasecmp(k, "icy-br")) {
    s->br = atoi(v);
  }
  return ESP_OK;
}

// O Content-Type em minusculas, sem parametros ("audio/mpeg; charset=..." -> "audio/mpeg").
static void tipo_normalizado(const char* bruto, char* out, size_t n)
{
  size_t k = 0;
  while (*bruto == ' ') { ++bruto; }
  for (; *bruto && *bruto != ';' && k + 1 < n; ++bruto) { out[k++] = (char)tolower((unsigned char)*bruto); }
  while (k && out[k - 1] == ' ') { --k; }
  out[k] = '\0';
}

// ---------------------------------------------------------------------------
// UMA CONEXAO
// ---------------------------------------------------------------------------
typedef enum {
  SES_PARADA,     // pediram para parar
  SES_QUEDA,      // estava transmitindo e a conexao caiu ou travou
  SES_FALHA,      // nao conseguiu conectar (tenta de novo, com espera)
  SES_FATAL,      // nao adianta tentar de novo (o motivo ja esta no estado)
  SES_SEM_ICY,    // o icy-metaint veio estranho: reconecta SEM pedir metadados
} ses_resultado_t;

static ses_resultado_t fatal(wr_sessao_t* s, const char* motivo)
{
  definir_erro(s, motivo);
  return SES_FATAL;
}

// A abertura falhou: certificado ruim e erro de vez (e NUNCA se rebaixa para
// http); o resto (DNS, recusa, tempo) tenta de novo.
static ses_resultado_t erro_de_abertura(wr_sessao_t* s, esp_http_client_handle_t h, esp_err_t e)
{
  int codigo = 0, flags = 0;
  esp_http_client_get_and_clear_last_tls_error(h, &codigo, &flags);
  ESP_LOGW(TAG, "abrir: %s (tls %d, flags 0x%x)", esp_err_to_name(e), codigo, (unsigned)flags);
  if (flags != 0) { return fatal(s, N_("certificado inválido")); }
  // Nao conectou: o endereco guardado pelo DNS pode ser de um servidor fora do
  // ar. Esquecer faz a proxima tentativa perguntar de novo (e talvez cair em
  // outro endereco do mesmo nome).
  if (e == ESP_ERR_HTTP_CONNECT) { tab5_wifi_dns_esquecer(); }
  definir_erro(s, N_("sem conexão"));
  return SES_FALHA;
}

// O QUE A RESPOSTA E, pela URL e pelo Content-Type.
typedef enum { CONTEUDO_AUDIO, CONTEUDO_HLS, CONTEUDO_PLAYLIST } conteudo_t;

static conteudo_t classificar(wr_sessao_t* s, esp_http_client_handle_t h, bool* pls)
{
  char url[WEBRADIO_URL];
  if (esp_http_client_get_url(h, url, sizeof(url)) != ESP_OK) { url[0] = '\0'; }
  char tipo[64];
  tipo_normalizado(s->tipo, tipo, sizeof(tipo));
  // HLS (.m3u8) fica de fora e e testado primeiro: nao e uma playlist de uma estacao so.
  if (caminho_termina_com(url, ".m3u8") || !strcmp(tipo, "application/vnd.apple.mpegurl")) { return CONTEUDO_HLS; }
  *pls = caminho_termina_com(url, ".pls") || !strcmp(tipo, "audio/x-scpls") || !strcmp(tipo, "application/pls+xml");
  if (*pls || caminho_termina_com(url, ".m3u") || !strcmp(tipo, "audio/x-mpegurl") || !strcmp(tipo, "audio/mpegurl")) {
    return CONTEUDO_PLAYLIST;
  }
  return CONTEUDO_AUDIO;
}

// Le o corpo de uma playlist (ate o que cabe em s->texto, ~4 KB; o cortador ICY
// ainda nao o usa) e tira a primeira URL: PLS = linha "File1="; M3U = primeira
// linha que nao e vazia nem comentario. false = nao achou uma URL valida.
static bool url_da_playlist(wr_sessao_t* s, esp_http_client_handle_t h, bool pls, char* out, size_t cap)
{
  size_t n = 0;
  while (n < ICY_TEXTO_MAX && !s->parar.load()) {
    const int k = esp_http_client_read(h, s->texto + n, (int)(ICY_TEXTO_MAX - n));
    if (k <= 0) { break; }
    n += (size_t)k;
  }
  s->texto[n] = '\0';
  for (char* linha = s->texto; *linha;) {
    char* fim = linha + strcspn(linha, "\r\n");
    const char proximo = *fim;
    *fim = '\0';
    while (*linha == ' ' || *linha == '\t') { ++linha; }
    const char* valor = nullptr;
    if (pls) {
      if (!strncasecmp(linha, "File1=", 6)) { valor = linha + 6; }
    } else if (*linha && *linha != '#') {
      valor = linha;
    }
    if (valor) {
      snprintf(out, cap, "%s", valor);
      return wr_url_valida(out);   // so a primeira conta
    }
    if (!proximo) { break; }
    linha = fim + 1;
  }
  return false;
}

// Abre a URL seguindo ate REDIRECIONA_MAX redirecionamentos (e playlists, que contam como um), conferindo cada
// destino. Devolve true com a resposta 200 pronta para ler; false com o motivo em *r.
static bool abrir(wr_sessao_t* s, esp_http_client_handle_t h, ses_resultado_t* r)
{
  for (int redir = 0; ; ++redir) {
    if (s->parar.load()) { *r = SES_PARADA; return false; }
    zerar_cabecalhos(s);
    const esp_err_t e = esp_http_client_open(h, 0);
    if (e != ESP_OK) { *r = erro_de_abertura(s, h, e); return false; }
    if (esp_http_client_fetch_headers(h) < 0) { definir_erro(s, N_("sem resposta")); *r = SES_FALHA; return false; }
    const int status = esp_http_client_get_status_code(h);

    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
      if (redir >= REDIRECIONA_MAX) { *r = fatal(s, N_("redirecionamentos demais")); return false; }
      // O cliente nao deixa um https mandar para http (ESP_ERR_HTTP_REDIRECT_DOWNGRADE).
      char destino[WEBRADIO_URL];
      if (esp_http_client_set_redirection(h) != ESP_OK
       || esp_http_client_get_url(h, destino, sizeof(destino)) != ESP_OK
       || !wr_url_valida(destino)) {
        *r = fatal(s, N_("redirecionamento inválido"));
        return false;
      }
      esp_http_client_close(h);
      continue;
    }
    if (status != 200) {
      ESP_LOGW(TAG, "resposta HTTP %d", status);
      // Pedido errado ou estacao que nao existe mais: nao adianta insistir.
      if (status == 400 || status == 401 || status == 403 || status == 404 || status == 410) {
        char t[64];
        snprintf(t, sizeof(t), "servidor recusou (HTTP %d)", status);
        *r = fatal(s, t);
      } else {
        definir_erro(s, N_("servidor indisponível"));
        *r = SES_FALHA;
      }
      return false;
    }

    // 200: HLS e recusado; uma playlist (PLS ou M3U) e lida e a URL dela vira o
    // destino, como num redirecionamento (conta no mesmo limite).
    bool pls = false;
    const conteudo_t conteudo = classificar(s, h, &pls);
    if (conteudo == CONTEUDO_HLS) { *r = fatal(s, N_("HLS não suportado")); return false; }
    if (conteudo == CONTEUDO_AUDIO) { return true; }
    if (redir >= REDIRECIONA_MAX) { *r = fatal(s, N_("redirecionamentos demais")); return false; }
    char destino[WEBRADIO_URL];
    if (!url_da_playlist(s, h, pls, destino, sizeof(destino))) { *r = fatal(s, N_("playlist inválida")); return false; }
    esp_http_client_close(h);
    if (esp_http_client_set_url(h, destino) != ESP_OK) { *r = fatal(s, N_("playlist inválida")); return false; }
  }
}

// Confere o que o servidor disse e prepara o cortador ICY. false = recusou,
// com o motivo em *r.
static bool conferir_resposta(wr_sessao_t* s, esp_http_client_handle_t h, bool sem_icy, ses_resultado_t* r)
{
  char tipo[64];
  tipo_normalizado(s->tipo, tipo, sizeof(tipo));

  // Lista branca do Content-Type. Sem tipo, ou "octet-stream": a sincronia decide.
  wr_formato_t dica = WR_FMT_NADA;
  if (!strcmp(tipo, "audio/mpeg")) {
    dica = WR_FMT_MP3;
  } else if (!strcmp(tipo, "audio/aac") || !strcmp(tipo, "audio/aacp") || !strcmp(tipo, "audio/x-aac")) {
    dica = WR_FMT_AAC;
  } else if (tipo[0] && strcmp(tipo, "application/octet-stream")) {
    ESP_LOGW(TAG, "tipo recusado: %s", tipo);
    *r = fatal(s, N_("formato não suportado"));
    return false;
  }

  // icy-metaint: so vale de 1 a 65536. Outro valor (ou lixo): reconecta sem
  // pedir metadados. Zero (ou ausente): a estacao nao manda titulo.
  s->icy_intervalo = 0;
  if (s->tem_metaint && !sem_icy) {
    if (s->metaint < 0 || s->metaint > ICY_METAINT_MAX) {
      ESP_LOGW(TAG, "icy-metaint estranho (%ld): reconectando sem metadados", s->metaint);
      *r = SES_SEM_ICY;
      return false;
    }
    s->icy_intervalo = (uint32_t)s->metaint;
  }
  s->icy_fase = ICY_AUDIO;
  s->falta_audio = s->icy_intervalo;
  s->falta_texto = s->texto_n = 0;

  s->formato_dica.store(dica);
  s->icy_br.store(s->br >= 8 && s->br <= 640 ? (uint32_t)s->br : 0);
  if (s->icy_nome[0]) {
    char nome[WEBRADIO_NOME];
    limpar_texto(s->icy_nome, nome, sizeof(nome));
    definir_nome(s, nome);
  }
  return true;
}

// O laco de leitura: da resposta 200 ate a conexao cair, travar ou mandarem
// parar. *transmitiu_us = por quanto tempo chegaram bytes.
static ses_resultado_t transmitir(wr_sessao_t* s, esp_http_client_handle_t h, int64_t* transmitiu_us)
{
  s->fase.store(WR_REDE_LENDO);
  definir_erro(s, "");
  const int64_t ini = esp_timer_get_time();
  int64_t ultimo = ini;     // quando chegou o ultimo byte
  bool chegou = false;
  ses_resultado_t r = SES_QUEDA;
  while (!s->parar.load()) {
    const int64_t antes = esp_timer_get_time();
    const int n = esp_http_client_read(h, (char*)s->leitura, sizeof(s->leitura));
    if (n > 0) {
      chegou = true;
      if (!cortar_icy(s, s->leitura, (size_t)n)) { r = SES_PARADA; break; }
      ultimo = esp_timer_get_time();   // depois de entregar: esperar o anel esvaziar nao e travar
      continue;
    }
    // Erro de leitura (conexao reiniciada ou fechada): o cliente devolve < 0 e so
    // o tempo esgotado vem como -ESP_ERR_HTTP_EAGAIN. Caiu: sai na hora, sem esperar os 8 s.
    if (n < 0 && n != -ESP_ERR_HTTP_EAGAIN) { ESP_LOGW(TAG, "erro de leitura (%d): reconectando", n); break; }
    // Nada agora (tempo esgotado, ou 0 bytes): soma o tempo sem dados. O n == 0 nao
    // distingue com seguranca "fechou" de "nada ainda" (o cliente so o avisa pelo
    // fim da resposta), por isso so ele segue o prazo de SEM_DADOS_US.
    const int64_t agora = esp_timer_get_time();
    if (agora - ultimo >= SEM_DADOS_US) { ESP_LOGW(TAG, "8 s sem dados: reconectando"); break; }
    if (n == 0 && esp_http_client_is_complete_data_received(h)) { ESP_LOGW(TAG, "o servidor fechou a conexao"); break; }
    // Uma leitura que voltou na hora (fechada de vez) nao pode virar laco apertado.
    if (agora - antes < 50 * 1000) { vTaskDelay(pdMS_TO_TICKS(20)); }
  }
  if (s->parar.load()) { r = SES_PARADA; }
  *transmitiu_us = chegou ? ultimo - ini : 0;
  return r;
}

// Uma conexao completa: abre, confere, transmite e fecha.
static ses_resultado_t conexao(wr_sessao_t* s, bool sem_icy, int64_t* transmitiu_us)
{
  *transmitiu_us = 0;
  esp_http_client_config_t c = { };
  c.url = s->url;
  c.method = HTTP_METHOD_GET;
  c.timeout_ms = TIMEOUT_ABRIR_MS;   // a leitura troca para TIMEOUT_LEITURA_MS (abaixo)
  c.crt_bundle_attach = esp_crt_bundle_attach;   // o certificado e SEMPRE conferido
  c.user_agent = "M5tabOS (ESP32-P4)";
  c.buffer_size = 8192;
  c.buffer_size_tx = 1024;
  c.keep_alive_enable = false;
  c.disable_auto_redirect = true;                // quem segue os redirecionamentos sou eu
  c.event_handler = ao_evento;
  c.user_data = s;                               // o evento escreve nos cabecalhos desta sessao
  esp_http_client_handle_t h = esp_http_client_init(&c);
  if (!h) { definir_erro(s, N_("sem memória")); return SES_FALHA; }
  if (!sem_icy) { esp_http_client_set_header(h, "Icy-MetaData", "1"); }

  ses_resultado_t r = SES_FALHA;
  if (abrir(s, h, &r) && conferir_resposta(s, h, sem_icy, &r)) {
    esp_http_client_set_timeout_ms(h, TIMEOUT_LEITURA_MS);   // aberto: leitura curta, parada rapida
    r = transmitir(s, h, transmitiu_us);
  }
  esp_http_client_close(h);
  esp_http_client_cleanup(h);
  return r;
}

// ---------------------------------------------------------------------------
// A TAREFA: conecta, transmite, reconecta
// ---------------------------------------------------------------------------
// Dorme 'ms' em fatias de 100 ms. false = pediram para parar.
static bool esperar_ms(wr_sessao_t* s, uint32_t ms)
{
  for (uint32_t t = 0; t < ms; t += 100) {
    if (s->parar.load()) { return false; }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
  return !s->parar.load();
}

// Antes de cada conexao: o TLS e o HTTP pedem ~30 KB de blocos da RAM interna.
// (Tambem o catalogo usa: tab5_webradio_interno.hpp.)
bool wr_memoria_ok(void)
{
  return tab5_memoria_medir().bloco >= BLOCO_INTERNO_MIN && tab5_memoria_nivel() != MEM_CRITICO;
}

static void tarefa_rede(void* arg)
{
  wr_sessao_t* s = (wr_sessao_t*)arg;
  uint32_t espera_s = 1;                          // 1, 2, 4, 8, 16, 30...
  bool sem_icy = false;
  int64_t sem_conseguir_desde = esp_timer_get_time();   // o ultimo momento em que estava tudo bem
  bool desistiu = false;

  while (!s->parar.load() && !desistiu) {
    // SEM WI-FI: espera ate 15 s (voltando assim que conectar), sem contar tentativa.
    if (tab5_wifi_estado() != TAB5_WIFI_CONECTADO) {
      s->fase.store(WR_REDE_ESPERANDO);
      definir_erro(s, N_("sem Wi-Fi"));
      for (uint32_t t = 0; t < SEM_WIFI_ESPERA_MS && tab5_wifi_estado() != TAB5_WIFI_CONECTADO; t += 100) {
        if (!esperar_ms(s, 100)) { break; }
      }
      if (!s->parar.load() && esp_timer_get_time() - sem_conseguir_desde >= DESISTE_US) {
        definir_erro(s, N_("sem Wi-Fi"));
        desistiu = true;
      }
      continue;
    }

    ses_resultado_t r = SES_FALHA;
    int64_t transmitiu_us = 0;
    if (wr_memoria_ok()) {
      s->fase.store(WR_REDE_CONECTANDO);
      r = conexao(s, sem_icy, &transmitiu_us);
    } else {
      definir_erro(s, N_("pouca memória"));
    }

    if (r == SES_PARADA) { break; }
    if (r == SES_FATAL) { desistiu = true; break; }
    if (r == SES_SEM_ICY) { sem_icy = true; continue; }   // nao conta: so troca o pedido

    // Caiu ou nao conseguiu: conta a reconexao e espera.
    if (transmitiu_us >= CONSEGUIU_US) { sem_conseguir_desde = esp_timer_get_time(); }
    if (transmitiu_us >= BOM_US) { espera_s = 1; }
    contar_reconexao(s);
    if (esp_timer_get_time() - sem_conseguir_desde >= DESISTE_US) {
      definir_erro(s, N_("estação fora do ar"));
      desistiu = true;
      break;
    }
    s->fase.store(WR_REDE_ESPERANDO);
    ESP_LOGI(TAG, "reconectando em %lu s", (unsigned long)espera_s);
    if (!esperar_ms(s, espera_s * 1000)) { break; }
    espera_s = espera_s >= 16 ? 30 : espera_s * 2;
  }

  s->fase.store(desistiu ? WR_REDE_ERRO : WR_REDE_PARADA);
  // A ordem importa: solta o que e dela (a ultima a soltar libera a sessao e o
  // anel) e so entao deixa de contar como viva. A sessao nao se usa depois disto.
  soltar(s);
  --s_vivas;
  vTaskDeleteWithCaps(nullptr);   // a pilha e em caps: o IDF libera por uma tarefa auxiliar
}

wr_sessao_t* wr_rede_iniciar(const char* url)
{
  if (!wr_url_valida(url)) { return nullptr; }
  void* mem = heap_caps_malloc(sizeof(wr_sessao_t), MALLOC_CAP_SPIRAM);
  wr_anel_t* anel = wr_anel_criar();
  if (!mem || !anel) {
    ESP_LOGW(TAG, "sem PSRAM para a sessao de rede");
    wr_anel_liberar(anel);
    heap_caps_free(mem);
    return nullptr;
  }
  wr_sessao_t* s = new (mem) wr_sessao_t();   // zerada; donos = 2 (laco e tarefa)
  s->anel = anel;
  snprintf(s->url, sizeof(s->url), "%s", url);
  ++s_vivas;
  TaskHandle_t t = nullptr;
  if (xTaskCreatePinnedToCoreWithCaps(tarefa_rede, "radio_rede", REDE_PILHA, s, REDE_PRIORIDADE, &t,
                                      tskNO_AFFINITY, MALLOC_CAP_SPIRAM) != pdPASS) {
    ESP_LOGW(TAG, "a tarefa de rede nao subiu");
    --s_vivas;
    soltar(s);   // o dono da tarefa, que nao nasceu
    soltar(s);   // o do chamador: a sessao e liberada
    return nullptr;
  }
  return s;
}
