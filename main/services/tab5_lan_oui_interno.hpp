// A tabela de fabricantes gerada por ferramentas/gerar_oui.py
// (tab5_lan_oui_dados.cpp). So tab5_lan_oui.cpp a usa.
#pragma once

#include <stdint.h>

extern const char* const k_oui_marcas[];   // nome curto de cada marca
extern const int         k_oui_marcas_n;
// (OUI << 8) | indice da marca, ordenado: busca binaria.
extern const uint32_t    k_oui_tabela[];
extern const int         k_oui_tabela_n;
