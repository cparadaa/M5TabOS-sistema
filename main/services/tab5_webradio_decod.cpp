// RADIO ONLINE - o decodificador: acha o formato do fluxo (MP3 ou AAC em ADTS)
// e transforma os bytes do anel em blocos de PCM.
//
// DE ONDE VEM OS BYTES: o anel da sessao atual (tab5_webradio_anel.cpp; o laco
// diz qual com wr_decod_definir_anel) e copiado para uma
// JANELA linear de 16 KB. O decodificador precisa dos bytes em sequencia na
// memoria; o anel da a volta no meio, a janela nao.
//
// DOIS FORMATOS:
//   - MP3: minimp3 (o mesmo componente da Musica). Ele mesmo so aceita um
//     quadro depois de conferir varios seguidos, e ressincroniza sozinho;
//   - AAC/AAC+ em ADTS: o decodificador do audf, com SBR e estereo parametrico.
//     Cada quadro e conferido junto com o cabecalho do SEGUINTE antes de ser
//     decodificado (dois quadros seguidos: sincronia de verdade, nao um FF F1
//     que apareceu por acaso no meio do som).
//
// UM BLOCO NUNCA MISTURA TAXA OU CANAIS (o alto-falante recebe um bloco com
// uma taxa so): no MP3, o quadro que muda a taxa fica guardado para abrir o
// proximo bloco (a ideia do s_pend_* da Musica); no AAC, mudou taxa, canais
// ou perfil no cabecalho ADTS: o bloco fecha e o decodificador e recriado.
#include "tab5_webradio_interno.hpp"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include <cstring>

#define MINIMP3_NO_SIMD
#include "minimp3.h"
#include "audf_aac.h"

static const char* TAG = "webradio";

// A janela se reabastece quando sobra menos que isto.
#define JANELA_REABASTECE  (8 * 1024)
// So se decodifica com pelo menos isto na janela: o minimp3 confere varios
// quadros seguidos para aceitar um, e com pouco byte confundiria ruido com quadro.
#define JANELA_MINIMA      (4 * 1024)
// Quadros ruins seguidos que fazem o decodificador procurar a sincronia de novo.
#define ERROS_RESSINCRONIZA 8
// Sem achar o formato por tanto, a dica do Content-Type estava errada: ignora.
#define DESCARTE_DICA_MAX  (64 * 1024)

// ---------------------------------------------------------------------------
// MEMORIA - alocada no ao_iniciar, solta no ao_parar (PSRAM).
// ---------------------------------------------------------------------------
static uint8_t*  s_jan = nullptr;         // a janela
static mp3dec_t* s_mp3 = nullptr;
static int16_t*  s_quadro = nullptr;      // um quadro de MP3 decodificado (1152 x 2 amostras)

// O anel da sessao atual (nao e dono: quem libera e a sessao).
static wr_anel_t* s_anel = nullptr;

// A janela: os bytes validos sao [s_pos, s_n).
static size_t s_n = 0, s_pos = 0;

// ---------------------------------------------------------------------------
// ESTADO DO DECODIFICADOR
// ---------------------------------------------------------------------------
static wr_formato_t    s_fmt = WR_FMT_NADA;
static audf_decoder_t* s_aac = nullptr;
static uint32_t        s_aac_chave = 0;   // perfil, taxa e canais do ADTS que criou s_aac
static uint32_t        s_aac_hz = 0;
static uint8_t         s_aac_canais = 0;
static uint16_t        s_kbps = 0;
static uint32_t        s_ruins = 0;
static int             s_erros_seguidos = 0;
// Um quadro de MP3 que nao coube no bloco (mudou taxa ou canais): abre o proximo.
static int             s_pend_n = 0, s_pend_canais = 0;
static uint32_t        s_pend_hz = 0;
// Deteccao: quantos bytes havia na ultima tentativa que falhou (sem byte novo,
// nao adianta olhar de novo) e quantos foram descartados sem achar nada.
static size_t          s_det_falhou_n = 0;
static size_t          s_descartados = 0;
static bool            s_ignora_dica = false;

bool wr_decod_alocar(void)
{
  s_jan    = (uint8_t*)heap_caps_malloc(WR_JANELA_BYTES, MALLOC_CAP_SPIRAM);
  s_mp3    = (mp3dec_t*)heap_caps_malloc(sizeof(mp3dec_t), MALLOC_CAP_SPIRAM);
  s_quadro = (int16_t*)heap_caps_malloc(MINIMP3_MAX_SAMPLES_PER_FRAME * sizeof(int16_t), MALLOC_CAP_SPIRAM);
  if (!s_jan || !s_mp3 || !s_quadro) { wr_decod_liberar(); return false; }
  wr_decod_reiniciar();
  return true;
}

static void aac_fechar(void)
{
  if (s_aac) { audf_decoder_destroy(s_aac); s_aac = nullptr; }
  s_aac_chave = s_aac_hz = 0;
  s_aac_canais = 0;
}

void wr_decod_liberar(void)
{
  aac_fechar();
  heap_caps_free(s_jan);    s_jan = nullptr;
  heap_caps_free(s_mp3);    s_mp3 = nullptr;
  heap_caps_free(s_quadro); s_quadro = nullptr;
  s_n = s_pos = 0;
  s_fmt = WR_FMT_NADA;
}

void wr_decod_definir_anel(wr_anel_t* anel) { s_anel = anel; }

void wr_decod_reiniciar(void)
{
  aac_fechar();
  s_n = s_pos = 0;
  s_fmt = WR_FMT_NADA;
  s_kbps = 0;
  s_ruins = 0;
  s_erros_seguidos = 0;
  s_pend_n = 0;
  s_det_falhou_n = 0;
  s_descartados = 0;
  s_ignora_dica = false;
  if (s_mp3) { mp3dec_init(s_mp3); }
}

bool        wr_decod_sincronizado(void) { return s_fmt != WR_FMT_NADA; }
size_t      wr_decod_pendente(void)     { return s_n - s_pos; }
uint16_t    wr_decod_kbps(void)         { return s_kbps; }
uint32_t    wr_decod_ruins(void)        { return s_ruins; }
const char* wr_decod_nome(void)         { return s_fmt == WR_FMT_MP3 ? "MP3" : s_fmt == WR_FMT_AAC ? "AAC" : ""; }

// ---------------------------------------------------------------------------
// A JANELA
// ---------------------------------------------------------------------------
static size_t disponivel(void) { return s_n - s_pos; }

// Traz bytes do anel para o fim da janela (antes, junta o que sobrou no
// comeco). Devolve quantos entraram.
static size_t encher(void)
{
  if (s_pos > 0) {
    memmove(s_jan, s_jan + s_pos, s_n - s_pos);
    s_n -= s_pos;
    s_pos = 0;
  }
  if (!s_anel || s_n >= WR_JANELA_BYTES) { return 0; }
  const size_t k = wr_anel_ler(s_anel, s_jan + s_n, WR_JANELA_BYTES - s_n);
  s_n += k;
  return k;
}

static void reabastecer(void)
{
  if (disponivel() < JANELA_REABASTECE) { encher(); }
}

// Um quadro ruim: conta, e com ERROS_RESSINCRONIZA seguidos procura o formato de novo.
static void quadro_ruim(void)
{
  ++s_ruins;
  if (++s_erros_seguidos < ERROS_RESSINCRONIZA) { return; }
  ESP_LOGW(TAG, "%d quadros ruins seguidos: procurando a sincronia", s_erros_seguidos);
  aac_fechar();
  s_fmt = WR_FMT_NADA;
  s_pend_n = 0;
  s_erros_seguidos = 0;
  s_det_falhou_n = 0;
}

// ---------------------------------------------------------------------------
// ADTS
// ---------------------------------------------------------------------------
// 1 = ha um quadro ADTS em 'p' e o cabecalho do seguinte tambem (e o tamanho
//     vai em *len); 0 = nao e quadro; -1 = faltam bytes para decidir.
static int adts_conferir(const uint8_t* p, size_t n, size_t* len)
{
  if (n < 7) { return -1; }
  const size_t l = audf_aac_adts_frame_len(p, n);
  if (l == 0) { return 0; }
  if (n < l + 7) { return -1; }                                   // nao da para ver o seguinte ainda
  if (audf_aac_adts_frame_len(p + l, n - l) == 0) { return 0; }   // o seguinte tem que ser ADTS tambem
  *len = l;
  return 1;
}

// Perfil (2 bits), indice da taxa (4) e canais (3) do cabecalho ADTS: se algum
// mudar, o decodificador e outro.
static uint32_t adts_chave(const uint8_t* p)
{
  const uint32_t perfil = (p[2] >> 6) & 3;
  const uint32_t taxa   = (p[2] >> 2) & 0xF;
  const uint32_t canais = ((p[2] & 1) << 2) | (p[3] >> 6);
  return (perfil << 8) | (taxa << 4) | canais;
}

// Cria o decodificador pelo primeiro quadro (o audf le dele o perfil e a taxa).
static bool aac_abrir(const uint8_t* quadro, size_t len, uint32_t chave)
{
  audf_aac_config_t cfg = { };
  cfg.asc          = quadro;
  cfg.asc_len      = len;
  cfg.adts         = true;
  cfg.he           = AUDF_AAC_HE_V2;       // HE-AAC (SBR e estereo parametrico) tambem
  cfg.alloc_caps   = MALLOC_CAP_SPIRAM;    // a SRAM interna fica para o Wi-Fi
  cfg.scratch_caps = MALLOC_CAP_SPIRAM;
  if (audf_aac_decoder_create(&cfg, &s_aac) != ESP_OK) { s_aac = nullptr; return false; }
  s_aac_hz = audf_aac_decoder_rate(s_aac);
  s_aac_canais = audf_decoder_channels(s_aac);
  // O maior quadro de saida tem que caber num bloco.
  if (!s_aac_hz || s_aac_canais < 1 || s_aac_canais > 2 || audf_decoder_max_frames(s_aac) > WR_BLOCO_QUADROS) {
    aac_fechar();
    return false;
  }
  s_aac_chave = chave;
  return true;
}

// ---------------------------------------------------------------------------
// DETECCAO DO FORMATO
// ---------------------------------------------------------------------------
// 'dica' = o que o Content-Type disse (WR_FMT_NADA = nao disse, ou disse
// "octet-stream"): so tenta o formato da dica; sem dica, tenta os dois - ADTS
// primeiro (cabecalho 0xFFF com a camada em 00, que o MP3 nunca tem), depois MP3.
bool wr_decod_sincronizar(wr_formato_t dica)
{
  if (s_fmt != WR_FMT_NADA) { return true; }
  if (s_ignora_dica) { dica = WR_FMT_NADA; }
  encher();   // traz o que chegou (com a janela cheia, nao faz nada)
  const size_t n = disponivel();
  if (n < JANELA_MINIMA || n == s_det_falhou_n) { return false; }   // sem byte novo desde a ultima falha
  const uint8_t* j = s_jan + s_pos;

  if (dica != WR_FMT_MP3) {
    for (size_t i = 0; i + 7 <= n; ++i) {
      if (j[i] != 0xFF || (j[i + 1] & 0xF6) != 0xF0) { continue; }
      size_t len = 0;
      const int r = adts_conferir(j + i, n - i, &len);
      if (r < 0) { break; }   // o fim da janela: espera mais bytes
      if (r == 1) {
        s_pos += i;
        aac_fechar();
        s_fmt = WR_FMT_AAC;
        s_erros_seguidos = 0;
        s_pend_n = 0;
        return true;
      }
    }
  }
  if (dica != WR_FMT_AAC) {
    // Sem 'pcm' o minimp3 so confere os cabecalhos (varios quadros seguidos) e
    // diz onde o quadro comeca - nao decodifica nada.
    mp3dec_init(s_mp3);
    // 'info' zerado: sem quadro o minimp3 so preenche frame_bytes. A sincronia
    // se decide pelo RETORNO (amostras do quadro), nunca pelos outros campos.
    mp3dec_frame_info_t info = {};
    const int amostras = mp3dec_decode_frame(s_mp3, j, (int)n, nullptr, &info);
    if (amostras > 0) {
      s_pos += (size_t)info.frame_offset;
      mp3dec_init(s_mp3);
      s_fmt = WR_FMT_MP3;
      s_erros_seguidos = 0;
      s_pend_n = 0;
      return true;
    }
    if (info.frame_bytes > 0 && (size_t)info.frame_bytes < n) {
      // Um trecho que nao e audio (etiqueta ID3, por exemplo) antes de um quadro:
      // pula ate ele e tenta de novo. (frame_bytes == n: nada achado, abaixo.)
      s_pos += (size_t)info.frame_bytes;
      s_det_falhou_n = 0;
      return false;
    }
  }

  // Nada achado. Com a janela CHEIA nao ha o que esperar: descarta, guardando
  // os 3 ultimos bytes (podem ser o comeco de um cabecalho).
  s_det_falhou_n = n;
  if (n >= WR_JANELA_BYTES) {
    s_pos = s_n - 3;
    s_descartados += n - 3;
    s_det_falhou_n = 0;
    if (dica != WR_FMT_NADA && s_descartados > DESCARTE_DICA_MAX) {
      ESP_LOGW(TAG, "o Content-Type enganou: procurando MP3 e AAC");
      s_ignora_dica = true;
    }
  }
  return false;
}

// ---------------------------------------------------------------------------
// UM BLOCO DE PCM
// ---------------------------------------------------------------------------
static size_t bloco_mp3(int16_t* saida, uint32_t* hz, bool* estereo)
{
  size_t q = 0;
  int canais_bloco = 0;
  uint32_t hz_bloco = 0;
  auto aceitar = [&](int n, int ch, uint32_t h) -> bool {
    if (!canais_bloco) { canais_bloco = ch; hz_bloco = h; }
    else if (ch != canais_bloco || h != hz_bloco) { return false; }
    memcpy(saida + q * ch, s_quadro, (size_t)n * ch * sizeof(int16_t));
    q += (size_t)n;
    return true;
  };
  if (s_pend_n) { aceitar(s_pend_n, s_pend_canais, s_pend_hz); s_pend_n = 0; }

  while (s_fmt == WR_FMT_MP3 && q + 1152 <= WR_BLOCO_QUADROS) {
    reabastecer();
    if (disponivel() < JANELA_MINIMA) { break; }   // o anel secou: toca o que ja tem
    mp3dec_frame_info_t info = {};
    const int n = mp3dec_decode_frame(s_mp3, s_jan + s_pos, (int)disponivel(), s_quadro, &info);
    if (info.frame_bytes == 0) {
      // Nenhum quadro no que ha. Com a janela cheia, descarta (guardando 3
      // bytes); senao tenta trazer mais - sem byte novo, espera.
      if (disponivel() >= WR_JANELA_BYTES) { s_pos = s_n - 3; quadro_ruim(); continue; }
      if (encher() == 0) { break; }
      continue;
    }
    s_pos += (size_t)info.frame_bytes;
    if (n <= 0) { quadro_ruim(); continue; }
    s_erros_seguidos = 0;
    s_kbps = (uint16_t)info.bitrate_kbps;
    if (!aceitar(n, info.channels, (uint32_t)info.hz)) {
      // Mudou a taxa ou os canais: este quadro abre o proximo bloco.
      s_pend_n = n; s_pend_canais = info.channels; s_pend_hz = (uint32_t)info.hz;
      break;
    }
  }
  *hz = hz_bloco;
  *estereo = canais_bloco != 1;
  return q;
}

static size_t bloco_aac(int16_t* saida, uint32_t* hz, bool* estereo)
{
  size_t q = 0;
  // Taxa e canais DESTE bloco, guardados ao decodificar o 1o quadro: um quadro
  // ruim no meio pode fechar o decodificador (zera s_aac_hz) e o bloco ainda
  // tem de sair com a taxa certa.
  uint32_t hz_bloco = 0;
  uint8_t canais_bloco = 0;
  while (s_fmt == WR_FMT_AAC) {
    reabastecer();
    size_t len = 0;
    const int r = adts_conferir(s_jan + s_pos, disponivel(), &len);
    if (r < 0) {                     // quadro incompleto: traz mais bytes, ou espera
      if (encher() == 0) { break; }
      continue;
    }
    if (r == 0) {                    // perdeu a sincronia: anda ate o proximo 0xFF
      ++s_pos;
      while (s_pos < s_n && s_jan[s_pos] != 0xFF) { ++s_pos; }
      quadro_ruim();
      continue;
    }
    const uint8_t* p = s_jan + s_pos;
    const uint32_t chave = adts_chave(p);
    if (s_aac && chave != s_aac_chave) {
      // Mudou taxa, canais ou perfil: fecha o bloco e recria o decodificador.
      if (q > 0) { break; }
      aac_fechar();
    }
    if (!s_aac && !aac_abrir(p, len, chave)) { s_pos += len; quadro_ruim(); continue; }
    if (q + audf_decoder_max_frames(s_aac) > WR_BLOCO_QUADROS) { break; }   // o bloco esta cheio
    size_t nq = 0;
    const esp_err_t err = audf_decoder_decode(s_aac, p, len, saida + q * s_aac_canais, &nq);
    s_pos += len;
    if (err != ESP_OK) { quadro_ruim(); continue; }   // quadro com erro: pula e conta
    s_erros_seguidos = 0;
    if (q == 0) { hz_bloco = s_aac_hz; canais_bloco = s_aac_canais; }
    q += nq;
  }
  *hz = hz_bloco;
  *estereo = canais_bloco != 1;
  return q;
}

size_t wr_decodificar_bloco(int16_t* saida, uint32_t* hz, bool* estereo)
{
  *hz = 0;
  *estereo = true;
  if (s_fmt == WR_FMT_MP3) { return bloco_mp3(saida, hz, estereo); }
  if (s_fmt == WR_FMT_AAC) { return bloco_aac(saida, hz, estereo); }
  return 0;
}
