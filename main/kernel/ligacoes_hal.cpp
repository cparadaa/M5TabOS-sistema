#include "ligacoes_hal.hpp"
#include "recursos.h"
#include "app.h"            // sistema_app_atual
#include "internal.hpp"     // sistema_na_interface
#include "tarefa_app.h"
#include "tab5_uso.hpp"
#include "tab5_c6_sono.hpp"
#include "tab5_farejo.hpp"  // tab5_farejo_info_c6

// Uso do HAL -> recurso do sistema (a politica de suspensao fica em recursos.cpp).
static recurso_t recurso_de(tab5_uso_t u)
{
  switch (u) {
    case TAB5_USO_CAMERA:       return RECURSO_CAMERA;
    case TAB5_USO_SERIAL_GROVE: return RECURSO_SERIAL_GROVE;
    case TAB5_USO_PINOS:        return RECURSO_PINOS;
    default:                    return RECURSO_N;
  }
}

static bool uso_declarar(tab5_uso_t u, const char* quem, bool usando)
{
  return sistema_recurso(recurso_de(u), quem, usando);
}

static bool uso_consultar(tab5_uso_t u, const char* quem)
{
  return sistema_recurso_de(recurso_de(u), quem);
}

// Dono automatico das tarefas criadas pelo HAL: o app que esta na frente da
// interface (nullptr = nenhum, a tarefa e do sistema).
static const char* dono_auto(void)
{
  return (sistema_app_atual() && sistema_na_interface()) ? sistema_app_atual() : nullptr;
}

void sistema_ligar_hal(void)
{
  tab5_uso_ligar(uso_declarar, uso_consultar);
  tarefa_app_definir_dono_auto(dono_auto);
  tab5_c6_sono_definir_info(tab5_farejo_info_c6);
}
