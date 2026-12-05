#pragma once

// GAMBIARRA CONTIDA - PONTO UNICO, consolidado.
//
// tab5_tela.cpp (double buffer) e tab5_power.cpp (repouso/desmontagem do
// painel) precisam chegar em membros PROTEGIDOS de lgfx::Panel_DSI que o
// M5GFX nao expoe por getter publico: o handle do painel DPI
// (_disp_panel_handle), o vetor de ponteiros de linha (_lines_buffer), o
// buffer guardado em _config_detail e as dimensoes em _cfg.
// cada arquivo tinha a SUA PROPRIA subclasse fazendo a mesma coisa
// (PainelAberto num, PainelDSIAberto no outro) - duas copias do mesmo truque,
// cada uma expondo um subconjunto diferente dos mesmos campos. O risco disso
// nao e teorico: se o M5GFX reorganizar Panel_DSI, as duas podem quebrar em
// momentos DIFERENTES (uma ainda compila "por acaso" enquanto a outra ja
// parou), escondendo o problema atras de um comportamento parcialmente
// migrado em vez de um erro de compilacao limpo e imediato.
//
// Um ponto so, usado pelos dois arquivos: quebra (em tempo de COMPILACAO, nao
// silenciosamente em runtime - a mesma garantia de antes) atinge os dois ao
// mesmo tempo, do mesmo jeito, e o conserto e feito uma vez so.
//
// Nao instanciamos esta classe nunca - ela so serve de "chave" no
// static_cast, igual as duas que ela substitui.
#include "lgfx/v1/platforms/esp32p4/Panel_DSI.hpp"
#include "esp_lcd_mipi_dsi.h"

namespace {
  struct PainelDSIInterno : public lgfx::Panel_DSI {
    esp_lcd_panel_handle_t pegar_handle(void)  { return _disp_panel_handle; }
    void      zerar_handle(void)               { _disp_panel_handle = nullptr; }

    uint8_t** pegar_lines(void)                { return _lines_buffer; }
    void      trocar_lines(uint8_t** v)        { _lines_buffer = v; }
    void      zerar_lines(void)                { _lines_buffer = nullptr; }

    void      zerar_buffer(void)               { _config_detail.buffer = nullptr; }

    int       largura(void)                    { return _cfg.panel_width; }
    int       altura(void)                     { return _cfg.panel_height; }

    // REMONTAR O PAINEL - a mesma sequencia do Panel_DSI::init(true) do M5GFX
    // (Panel_DSI.inl:125), com UMA diferenca: o vetor de ponteiros de linha
    // vai para a PSRAM.
    //
    // Por que: o M5GFX aloca esse vetor (altura x 4 B = 5 KB na tela de 1280
    // linhas) com heap_alloc_dma, ou seja, RAM interna COM DMA. Ninguem faz
    // DMA nele - e so a CPU que le os ponteiros para desenhar (o tab5_tela ja
    // usa um vetor proprio na PSRAM). Medido em 2026-11-16: com a RAM
    // principal cheia, a RAM interna "livre" que sobra e quase toda a LP RAM
    // (0x5010..., sem DMA) e o maior pedaco com DMA tem ~3 KB; o painel DPI
    // nascia inteiro e o init caia SO nesses 5 KB, e a tela nao acordava.
    //
    // So para a remontagem do repouso (tab5_power). O boot continua no
    // init() original. Se o M5GFX mudar o Panel_DSI::init, conferir aqui.
    //
    // CUIDADO COM CHAMADA VIRTUAL AQUI DENTRO: esta classe nunca e criada (o
    // objeto real e o painel do M5GFX), e por estar num namespace anonimo o
    // GCC sabe disso - e trata chamada virtual feita pelo "this" dela como
    // caminho impossivel. Medido: chamando getResetDelayBeforeDpi() direto,
    // o compilador "provou" que so o ramo de erro existia e a remontagem
    // falhava sempre, ate com 173 KB livres. Por isso as virtuais vao pelo
    // ponteiro do tipo REAL (lgfx::Panel_DSI*); as nao virtuais e os campos
    // podem ir direto.
    bool remontar(void)
    {
      if (_lines_buffer != nullptr) { return false; }   // mesma guarda do original
      lgfx::Panel_DSI* real = this;

      // Nao virtual (o init de verdade mora no M5GFX, que despacha certo).
      if (!real->lgfx::Panel_FrameBufferBase::init(true)) { return false; }

      auto* bus = real->getBusDSI();
      if (bus == nullptr) { return false; }

      // getResetDelayBeforeDpi() e virtual e protegida: o ponteiro-membro
      // tomado por esta classe e permitido, e a chamada pelo "real" despacha
      // para o painel de verdade (ST7102: 120 ms; os demais: 0).
      size_t (lgfx::Panel_DSI::*atraso_fn)(void) const = &PainelDSIInterno::getResetDelayBeforeDpi;
      const size_t atraso_reset = (real->*atraso_fn)();
      if (atraso_reset) {
        if (!bus->writeParams(CMD_SWRESET, nullptr, 0)) { return false; }
        vTaskDelay(pdMS_TO_TICKS(atraso_reset));
      }
      if (!init_dpi(bus) || !init_panel()) { return false; }
      esp_lcd_dpi_panel_get_frame_buffer(_disp_panel_handle, 1, &(_config_detail.buffer));
      auto* ptr = (uint8_t*)_config_detail.buffer;
      if (ptr == nullptr) { return false; }

      const int altura_px = _cfg.panel_height;
      auto** linhas = (uint8_t**)heap_caps_malloc(altura_px * sizeof(uint8_t*), MALLOC_CAP_SPIRAM);
      if (linhas == nullptr) { return false; }
      const size_t bytes_linha = ((_cfg.panel_width * _write_bits >> 3) + 3) & ~3;
      for (int y = 0; y < altura_px; ++y) { linhas[y] = ptr; ptr += bytes_linha; }
      _lines_buffer = linhas;   // liberado pelo tab5_power com heap_caps_free
      return true;
    }
  };

  // Devolve nullptr se o painel atual nao for um Panel_DSI (repouso em
  // andamento, por exemplo) - todo chamador ja trata esse caso.
  inline PainelDSIInterno* tab5_painel_dsi_interno(void)
  {
    auto* p = M5.Display.panel();
    if (p == nullptr) { return nullptr; }
    return static_cast<PainelDSIInterno*>(static_cast<lgfx::Panel_DSI*>(p));
  }
}
