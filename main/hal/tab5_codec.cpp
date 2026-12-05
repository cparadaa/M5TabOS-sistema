// Codec ES8388 do Tab5: volume no DAC e deteccao de fone (ver tab5_codec.hpp).
// A sequencia de ligar/desligar e a do M5Unified (_speaker_enabled_cb_tab5),
// com tres diferencas: MCLK = 256fs (o que o I2S do P4 manda), volume do DAC
// vindo do nosso valor, e amplificador so ligado quando nao ha fone.

#include "tab5_codec.hpp"
#include "tab5_tempo.hpp"   // tab5_agora_ms
#include "tab5_i2c_interno.hpp"   // tab5_expansor_bit
#include <M5Unified.h>
#include <atomic>
#include <stdio.h>
#include "esp_log.h"

static const char* TAG = "codec";

static constexpr uint8_t  ES8388_ENDERECO = 0x10;
static constexpr uint8_t  EXPANSOR_ENDERECO = 0x43;   // PI4IOE5V6408
static constexpr uint8_t  EXPANSOR_ENTRADA = 0x0F;    // registrador de entrada
static constexpr uint8_t  BIT_HP_DET = 0b10000000;    // deteccao de fone (entrada, bit 7)
static constexpr uint32_t I2C_HZ = 400000;

// Nivel do HP_DET com o fone ligado. AINDA NAO CONFERIDO no aparelho: conferir
// com o comando "som" (com e sem fone) e inverter aqui se estiver ao contrario.
static constexpr bool FONE_NIVEL_ALTO = true;

static constexpr uint8_t REG_DAC_ESQ = 26;
static constexpr uint8_t REG_DAC_DIR = 27;
static constexpr uint8_t DAC_MUDO = 0xC0;   // -96 dB

static constexpr uint32_t LER_FONE_TOCANDO_MS = 500;
static constexpr uint32_t LER_FONE_PARADO_MS  = 5000;

static std::atomic<uint8_t> s_volume{255};
static std::atomic<bool>    s_mudou{false};

// So a interface (I2C) escreve estes.
static bool     s_amp_ligado = false;
static uint8_t  s_hp_cru = 0;          // ultimo valor lido do registrador de entrada
static bool     s_hp_lido = false;
static uint32_t s_hp_em_ms = 0;        // quando foi a leitura
static uint32_t s_hp_falhas = 0;       // leituras do expansor que falharam

// Volume 0..255 -> atenuacao do DAC (0x00 = 0 dB ... 0xC0 = -96 dB, 0,5 dB por
// passo). Faixa util de 0 a -60 dB (120 passos), em dB: o ouvido sente linear.
static uint8_t atenuacao(uint8_t v)
{
  if (v == 0) { return DAC_MUDO; }
  return (uint8_t)((255 - v) * 120 / 254);
}

static bool fone_agora(void)
{
  return s_hp_lido && (((s_hp_cru & BIT_HP_DET) != 0) == FONE_NIVEL_ALTO);
}

static void ler_fone(uint32_t agora_ms)
{
  uint8_t v = 0;
  if (M5.In_I2C.readRegister(EXPANSOR_ENDERECO, EXPANSOR_ENTRADA, &v, 1, I2C_HZ)) {
    s_hp_cru = v;
    s_hp_lido = true;
  } else {
    s_hp_falhas++;   // fica a ultima leitura boa; nao e um "0" de verdade
  }
  s_hp_em_ms = agora_ms;   // nos dois casos, para nao tentar de novo a cada volta
}

static void amplificador(bool ligar)
{
  tab5_expansor_bit(TAB5_IOE0_ADDR, 1, ligar);   // bit 1 = SPK_EN, pelo gerente do I2C interno
  s_amp_ligado = ligar;
}

static void aplicar_volume(void)
{
  const uint8_t att = atenuacao(s_volume.load());
  M5.In_I2C.writeRegister8(ES8388_ENDERECO, REG_DAC_ESQ, att, I2C_HZ);
  M5.In_I2C.writeRegister8(ES8388_ENDERECO, REG_DAC_DIR, att, I2C_HZ);
}

bool tab5_codec_cb(void* args, bool enabled)
{
  (void)args;
  if (enabled) {
    s_mudou.store(false);   // o volume entra junto com a sequencia abaixo
    const uint8_t att = atenuacao(s_volume.load());
    const uint8_t sequencia[][2] = {
      {  0, 0x80 },   // RESET / CSM power on
      {  0, 0x00 },
      {  0, 0x00 },
      {  0, 0x0E },
      {  1, 0x00 },
      {  2, 0x0A },   // CHIP POWER: liga tudo
      {  3, 0xFF },   // ADC POWER: desliga tudo
      {  4, 0x3C },   // DAC POWER: liga DAC e saidas LOUT1/ROUT1/LOUT2/ROUT2
      {  5, 0x00 },   // ChipLowPower1
      {  6, 0x00 },   // ChipLowPower2
      {  7, 0x7C },   // VSEL
      {  8, 0x00 },   // I2S em modo escravo
      { 23, 0x18 },   // formato I2S (16 bits)
      { 24, 0x02 },   // razao MCLK = 256fs (o I2S do P4 usa I2S_MCLK_MULTIPLE_256)
      { 25, 0x20 },   // DAC sem mudo
      { REG_DAC_ESQ, att },   // volume do DAC esquerdo
      { REG_DAC_DIR, att },   // volume do DAC direito
      { 28, 0x08 },   // sem estalo ao ligar/desligar
      { 29, 0x00 },
      { 38, 0x00 },   // DAC CTRL16
      { 39, 0xB8 },   // mixer esquerdo
      { 42, 0xB8 },   // mixer direito
      { 43, 0x08 },   // ADC e DAC separados
      { 45, 0x00 },   // VREF analogico 1,5k
      { 46, 0x21 },
      { 47, 0x21 },
      { 48, 0x21 },
      { 49, 0x21 },
    };
    for (const auto& r : sequencia) {
      M5.In_I2C.writeRegister8(ES8388_ENDERECO, r[0], r[1], I2C_HZ);
    }
    ler_fone(tab5_agora_ms());
    amplificador(!fone_agora());   // com fone, o alto-falante fica desligado
  } else {
    // Desligar na mesma ordem do M5Unified, com MCLK/BCLK ainda vivos.
    amplificador(false);
    M5.In_I2C.writeRegister8(ES8388_ENDERECO, 25, 0x24, I2C_HZ);   // mudo
    m5gfx::delay(1);                                               // rampa suave
    M5.In_I2C.writeRegister8(ES8388_ENDERECO, 4, 0xC0, I2C_HZ);    // DAC e saidas desligados
    M5.In_I2C.writeRegister8(ES8388_ENDERECO, 2, 0xFF, I2C_HZ);    // chip parado
  }
  return true;
}

void tab5_codec_volume(uint8_t v)
{
  s_volume.store(v);
  s_mudou.store(true);
}

uint8_t tab5_codec_volume_atual(void)
{
  return s_volume.load();
}

void tab5_codec_vigiar(uint32_t agora_ms)
{
  const bool tocando = M5.Speaker.isRunning();
  if (tocando && s_mudou.exchange(false)) { aplicar_volume(); }

  const uint32_t intervalo = tocando ? LER_FONE_TOCANDO_MS : LER_FONE_PARADO_MS;
  if (s_hp_lido && (uint32_t)(agora_ms - s_hp_em_ms) < intervalo) { return; }
  ler_fone(agora_ms);

  if (tocando) {
    const bool deve_ligar = !fone_agora();
    if (deve_ligar != s_amp_ligado) {
      amplificador(deve_ligar);
      ESP_LOGI(TAG, "fone %s: alto-falante %s", fone_agora() ? "ligado" : "desligado", deve_ligar ? "ligado" : "desligado");
    }
  }
}

bool tab5_codec_fone(void)
{
  return fone_agora();
}

void tab5_codec_estado(char* txt, size_t n)
{
  const uint8_t v = s_volume.load();
  const uint8_t att = atenuacao(v);
  if (!s_hp_lido) {
    snprintf(txt, n, "fone: ainda nao lido | volume %u", (unsigned)v);
    return;
  }
  if (att >= DAC_MUDO) {
    snprintf(txt, n, "HP_DET cru %u | fone %s | amp %s | volume %u (mudo) | lido ha %lu ms | falhas %lu",
             (unsigned)((s_hp_cru & BIT_HP_DET) ? 1 : 0), fone_agora() ? "sim" : "nao",
             s_amp_ligado ? "sim" : "nao", (unsigned)v, (unsigned long)(tab5_agora_ms() - s_hp_em_ms), (unsigned long)s_hp_falhas);
    return;
  }
  snprintf(txt, n, "HP_DET cru %u | fone %s | amp %s | volume %u (-%u.%u dB) | lido ha %lu ms | falhas %lu",
           (unsigned)((s_hp_cru & BIT_HP_DET) ? 1 : 0), fone_agora() ? "sim" : "nao",
           s_amp_ligado ? "sim" : "nao", (unsigned)v, (unsigned)(att / 2), (unsigned)((att % 2) * 5),
           (unsigned long)(tab5_agora_ms() - s_hp_em_ms), (unsigned long)s_hp_falhas);
}
