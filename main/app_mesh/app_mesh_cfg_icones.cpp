// APP Mesh - pagina "Configurar": os icones das secoes.
//
// Cada secao leva um desenho ligado ao que ela faz. Cabem em ~28 px em volta de
// (cx, cy); tudo com primitivas, sem imagem guardada. 'cor' e a tinta; o furo de
// alguns desenhos e 'fundo' (o fundo da linha: o da lista ou o da selecionada).
// Os desenhos sao os que a pagina "No" ja tinha, um por secao.

#include "app_mesh_cfg.hpp"

void cfg_icone(lgfx::LovyanGFX& d, int icone, int cx, int cy, uint16_t cor, uint16_t fundo)
{
  switch (icone) {
    case IC_VIA:        // rede de nos
      d.drawLine(cx, cy, cx - 10, cy - 8, cor);
      d.drawLine(cx, cy, cx + 10, cy - 8, cor);
      d.drawLine(cx, cy, cx, cy + 11, cor);
      d.fillCircle(cx, cy, 4, cor);
      d.fillCircle(cx - 10, cy - 8, 3, cor);
      d.fillCircle(cx + 10, cy - 8, 3, cor);
      d.fillCircle(cx, cy + 11, 3, cor);
      break;
    case IC_USUARIO:    // cracha com nome
      d.drawRoundRect(cx - 13, cy - 9, 26, 18, 3, cor);
      d.drawRoundRect(cx - 12, cy - 8, 24, 16, 3, cor);
      d.fillCircle(cx - 7, cy - 2, 3, cor);
      d.fillRect(cx - 10, cy + 2, 7, 3, cor);
      d.fillRect(cx - 1, cy - 4, 10, 2, cor);
      d.fillRect(cx - 1, cy + 1, 10, 2, cor);
      break;
    case IC_CANAIS:     // tres nos em cadeia
      d.drawLine(cx - 10, cy + 6, cx, cy - 6, cor);
      d.drawLine(cx, cy - 6, cx + 10, cy + 6, cor);
      d.fillCircle(cx - 10, cy + 6, 4, cor);
      d.fillCircle(cx, cy - 6, 4, cor);
      d.fillCircle(cx + 10, cy + 6, 4, cor);
      break;
    case IC_DISPOSITIVO: // chip
      d.fillRoundRect(cx - 8, cy - 8, 16, 16, 3, cor);
      d.fillRect(cx - 4, cy - 4, 8, 8, fundo);
      for (int k = -1; k <= 1; ++k) {
        d.fillRect(cx - 12, cy + k * 5 - 1, 4, 2, cor);
        d.fillRect(cx + 8,  cy + k * 5 - 1, 4, 2, cor);
        d.fillRect(cx + k * 5 - 1, cy - 12, 2, 4, cor);
        d.fillRect(cx + k * 5 - 1, cy + 8,  2, 4, cor);
      }
      break;
    case IC_POSICAO:    // alfinete de mapa
      d.fillCircle(cx, cy - 4, 8, cor);
      d.fillTriangle(cx - 7, cy, cx + 7, cy, cx, cy + 10, cor);
      d.fillCircle(cx, cy - 4, 3, fundo);
      break;
    case IC_LORA:       // antena com ondas
      d.fillTriangle(cx - 5, cy + 12, cx + 5, cy + 12, cx, cy - 2, cor);
      d.fillCircle(cx, cy - 5, 3, cor);
      d.fillArc(cx, cy - 5, 9, 7, -40, 40, cor);
      d.fillArc(cx, cy - 5, 9, 7, 140, 220, cor);
      d.fillArc(cx, cy - 5, 14, 12, -40, 40, cor);
      d.fillArc(cx, cy - 5, 14, 12, 140, 220, cor);
      break;
    case IC_BLUETOOTH: { // runa do Bluetooth
      const int t = cy - 12, b = cy + 12, dx = 7, q = 6;
      for (int k = -1; k <= 1; ++k) {
        d.drawLine(cx + k, t, cx + k, b, cor);
        d.drawLine(cx + k, t, cx + dx + k, t + q, cor);
        d.drawLine(cx + dx + k, t + q, cx - dx + k, cy + q, cor);
        d.drawLine(cx + k, b, cx + dx + k, b - q, cor);
        d.drawLine(cx + dx + k, b - q, cx - dx + k, cy - q, cor);
      }
      break;
    }
    case IC_REDE:       // arcos de Wi-Fi
      for (int k = 0; k < 3; ++k) { const int r = 7 + 6 * k; d.fillArc(cx, cy + 9, r, r - 3, 225, 315, cor); }
      d.fillCircle(cx, cy + 8, 2, cor);
      break;
    case IC_TELA:       // um visor pequeno (a tela do no)
      d.fillRoundRect(cx - 12, cy - 9, 24, 18, 3, cor);
      d.fillRect(cx - 8, cy - 5, 16, 10, fundo);
      d.fillRect(cx - 5, cy - 1, 10, 2, cor);
      break;
    case IC_MQTT:       // nuvem
      d.fillCircle(cx - 7, cy + 2, 6, cor);
      d.fillCircle(cx + 1, cy - 3, 8, cor);
      d.fillCircle(cx + 8, cy + 3, 5, cor);
      d.fillRect(cx - 7, cy + 2, 16, 7, cor);
      break;
    case IC_TELEMETRIA: // barras de grafico
      d.fillRect(cx - 11, cy + 2, 6, 9, cor);
      d.fillRect(cx - 3, cy - 4, 6, 15, cor);
      d.fillRect(cx + 5, cy - 11, 6, 22, cor);
      break;
    case IC_VIZINHOS:   // tres nos ligados entre si
      d.drawLine(cx - 9, cy + 7, cx, cy - 8, cor);
      d.drawLine(cx, cy - 8, cx + 9, cy + 7, cor);
      d.drawLine(cx - 9, cy + 7, cx + 9, cy + 7, cor);
      d.fillCircle(cx - 9, cy + 7, 4, cor);
      d.fillCircle(cx, cy - 8, 4, cor);
      d.fillCircle(cx + 9, cy + 7, 4, cor);
      break;
    case IC_SERVIDORES: // nuvem pequena com seta nos dois sentidos: a ponte
      d.fillCircle(cx - 6, cy - 4, 5, cor);
      d.fillCircle(cx + 1, cy - 8, 6, cor);
      d.fillCircle(cx + 7, cy - 3, 4, cor);
      d.fillRect(cx - 6, cy - 4, 13, 5, cor);
      d.fillRect(cx - 1, cy + 3, 3, 9, cor);
      d.fillTriangle(cx - 5, cy + 6, cx + 5, cy + 6, cx, cy + 1, cor);
      d.fillTriangle(cx - 5, cy + 9, cx + 5, cy + 9, cx, cy + 14, cor);
      break;
    case IC_SOM:        // alto-falante com ondas
      d.fillRect(cx - 11, cy - 4, 6, 8, cor);
      d.fillTriangle(cx - 5, cy - 4, cx + 2, cy - 11, cx + 2, cy + 11, cor);
      d.fillTriangle(cx - 5, cy + 4, cx + 2, cy - 11, cx + 2, cy + 11, cor);
      d.fillArc(cx + 3, cy, 7, 5, -45, 45, cor);
      d.fillArc(cx + 3, cy, 12, 10, -45, 45, cor);
      break;
    case IC_PC:         // globo
      d.drawCircle(cx, cy, 12, cor);
      d.drawCircle(cx, cy, 11, cor);
      d.drawEllipse(cx, cy, 5, 12, cor);
      d.drawFastHLine(cx - 12, cy, 25, cor);
      d.drawFastHLine(cx - 10, cy - 6, 21, cor);
      d.drawFastHLine(cx - 10, cy + 6, 21, cor);
      break;
    case IC_MANUTENCAO: // seta circular
      d.fillArc(cx, cy, 11, 8, 40, 330, cor);
      d.fillTriangle(cx + 14, cy - 7, cx + 3, cy - 9, cx + 10, cy + 2, cor);
      break;
    default:
      d.fillCircle(cx, cy, 4, cor);
      break;
  }
}
