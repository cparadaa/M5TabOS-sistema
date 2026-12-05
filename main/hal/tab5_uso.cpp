#include "tab5_uso.hpp"
#include "esp_log.h"

static tab5_uso_declarar_fn  s_declarar  = nullptr;
static tab5_uso_consultar_fn s_consultar = nullptr;

void tab5_uso_ligar(tab5_uso_declarar_fn declarar, tab5_uso_consultar_fn consultar)
{
  s_declarar  = declarar;
  s_consultar = consultar;
}

bool tab5_uso_declarar(tab5_uso_t u, const char* quem, bool usando)
{
  if (!s_declarar) {
    ESP_LOGE("uso", "porta nao ligada: %s", quem ? quem : "?");
    return false;
  }
  return s_declarar(u, quem, usando);
}

bool tab5_uso_de(tab5_uso_t u, const char* quem)
{
  return s_consultar ? s_consultar(u, quem) : false;
}
