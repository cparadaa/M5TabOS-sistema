// FABRICANTE PELO MAC - os 3 primeiros bytes (OUI) dizem quem fabricou a placa
// de rede. A tabela e reduzida (so as marcas comuns, ver ferramentas/oui_marcas.txt)
// e fica na flash, ordenada: busca binaria.
#include "tab5_lan.hpp"
#include "tab5_lan_oui_interno.hpp"
#include "idioma.h"

#include <stdio.h>

bool tab5_lan_fabricante(const uint8_t mac[6], char* out, size_t n)
{
  if (!out || n == 0) { return false; }
  out[0] = '\0';
  // Bit 0x02 do primeiro byte = "administrado localmente": o MAC foi inventado
  // pelo aparelho (privacidade do celular), nao vem da fabrica. O OUI nao vale.
  if (mac[0] & 0x02) {
    snprintf(out, n, "%s", tr("MAC privado"));
    return false;
  }
  const uint32_t oui = ((uint32_t)mac[0] << 16) | ((uint32_t)mac[1] << 8) | mac[2];
  int ini = 0, fim = k_oui_tabela_n - 1;
  while (ini <= fim) {
    const int meio = (ini + fim) / 2;
    const uint32_t item_oui = k_oui_tabela[meio] >> 8;
    if (item_oui == oui) {
      snprintf(out, n, "%s", k_oui_marcas[k_oui_tabela[meio] & 0xFF]);
      return true;
    }
    if (item_oui < oui) { ini = meio + 1; } else { fim = meio - 1; }
  }
  return false;
}
