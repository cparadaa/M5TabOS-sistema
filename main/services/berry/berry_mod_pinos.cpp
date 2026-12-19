// Modulo Berry 'pinos' - os GPIOs livres do Tab5 para o script (M5-Bus e
// Grove). So interface: quem liga, arbitra e devolve os pinos e o HAL
// (hal/tab5_pinos.hpp, onde esta a lista dos pinos e o que cada uso gasta).
// Ver berry_apps.cpp (o motor) e berry_interno.hpp.
//
// O DONO e o app: dois apps nao pegam o mesmo pino, e tudo volta quando a
// maquina do app e apagada (pinos_soltar_app, chamada pelo motor). Vale na
// janela e no fundo() - um sensor lido com a tela apagada e uso normal.
//
// Erro (pino ocupado, fora da lista, sensor que nao respondeu) vira excecao
// 'pinos_error' com o motivo em portugues: o script pode usar try/except.

#include <string.h>
#include "tab5_pinos.hpp"
#include "berry_interno.hpp"

static int s_console;   // o dono quando quem chama e o console (sem app)
static const void* dono(void) { return C->app ? (const void*)C->app : (const void*)&s_console; }

void pinos_soltar_app(const berry_app_t* a) { pinos_soltar_tudo(a); }

static void falhou(bvm* vm) { be_raise(vm, "pinos_error", pinos_erro()); }

// pinos.lista() -> [2, 3, 4, ...]
static int p_lista(bvm* vm)
{
  int g[32];
  const int n = pinos_lista(g, 32);
  lista_nova(vm);
  for (int i = 0; i < n; ++i) { l_int(vm, g[i]); }
  fim(vm);
  be_return(vm);
}

// pinos.saida(g)
static int p_saida(bvm* vm)
{
  if (!pinos_modo(dono(), arg_int(vm, 1, -1), PINO_SAIDA)) { falhou(vm); }
  be_return_nil(vm);
}

// pinos.entrada(g [, puxar]) - puxar: pinos.CIMA ou pinos.BAIXO (resistor interno)
static int p_entrada(bvm* vm)
{
  const int puxar = arg_int(vm, 2, 0);
  const pino_modo_t m = puxar == 1 ? PINO_ENTRADA_CIMA : puxar == 2 ? PINO_ENTRADA_BAIXO : PINO_ENTRADA;
  if (!pinos_modo(dono(), arg_int(vm, 1, -1), m)) { falhou(vm); }
  be_return_nil(vm);
}

// pinos.escrever(g, nivel) - nivel 0/1 (ou true/false)
static int p_escrever(bvm* vm)
{
  const int nivel = (be_top(vm) >= 2 && be_isbool(vm, 2)) ? (be_tobool(vm, 2) ? 1 : 0) : arg_int(vm, 2, 0);
  if (!pinos_escrever(dono(), arg_int(vm, 1, -1), nivel)) { falhou(vm); }
  be_return_nil(vm);
}

// pinos.ler(g) -> 0 ou 1
static int p_ler(bvm* vm)
{
  const int v = pinos_ler(dono(), arg_int(vm, 1, -1));
  if (v < 0) { falhou(vm); }
  be_pushint(vm, v);
  be_return(vm);
}

// pinos.analogico(g) -> milivolts (0 a ~3100)
static int p_analogico(bvm* vm)
{
  int mv = 0;
  if (!pinos_analogico(dono(), arg_int(vm, 1, -1), &mv)) { falhou(vm); }
  be_pushint(vm, mv);
  be_return(vm);
}

// pinos.pwm(g, hz, porcento) - porcento de 0 a 100 (aceita fracao: 7.5)
static int p_pwm(bvm* vm)
{
  const float pct = (be_top(vm) >= 3 && be_isnumber(vm, 3)) ? (float)be_toreal(vm, 3) : 50.0f;
  if (!pinos_pwm(dono(), arg_int(vm, 1, -1), (uint32_t)arg_int(vm, 2, 1000), pct)) { falhou(vm); }
  be_return_nil(vm);
}

// pinos.soltar(g) - o pino volta a ficar livre (desliga PWM; fecha o I2C/serial dele)
static int p_soltar(bvm* vm)
{
  pinos_soltar(dono(), arg_int(vm, 1, -1));
  be_return_nil(vm);
}

// ---- I2C -------------------------------------------------------------------
// Bytes vem e vao como lista de inteiros 0..255.
static int ler_bytes(bvm* vm, int idx, uint8_t* out, int max)
{
  int n = 0;
  if (be_top(vm) >= idx && be_islistinstance(vm, idx)) {
    be_getmember(vm, idx, ".p");
    const int total = be_data_size(vm, -1);
    for (int i = 0; i < total && n < max; ++i) {
      be_pushint(vm, i);
      be_getindex(vm, -2);
      out[n++] = (uint8_t)(be_isnumber(vm, -1) ? be_toint(vm, -1) : 0);
      be_pop(vm, 2);
    }
    be_pop(vm, 1);
  } else if (be_top(vm) >= idx && be_isnumber(vm, idx)) {
    out[n++] = (uint8_t)be_toint(vm, idx);   // um byte so tambem vale
  }
  return n;
}

// pinos.i2c(sda, scl [, hz]) -> id do barramento (1 ou 2)
static int p_i2c(bvm* vm)
{
  const int id = pinos_i2c_abrir(dono(), arg_int(vm, 1, -1), arg_int(vm, 2, -1), (uint32_t)arg_int(vm, 3, 100000));
  if (id < 0) { falhou(vm); }
  be_pushint(vm, id);
  be_return(vm);
}

// pinos.i2c_procurar(id) -> [enderecos que responderam]
static int p_i2c_procurar(bvm* vm)
{
  uint8_t a[112];
  const int n = pinos_i2c_procurar(dono(), arg_int(vm, 1, 0), a, (int)sizeof(a));
  if (n < 0) { falhou(vm); }
  lista_nova(vm);
  for (int i = 0; i < n; ++i) { l_int(vm, a[i]); }
  fim(vm);
  be_return(vm);
}

// pinos.i2c_escrever(id, endereco, [bytes])
static int p_i2c_escrever(bvm* vm)
{
  uint8_t b[256];
  const int n = ler_bytes(vm, 3, b, (int)sizeof(b));
  if (!pinos_i2c_escrever(dono(), arg_int(vm, 1, 0), (uint8_t)arg_int(vm, 2, 0), b, (size_t)n)) { falhou(vm); }
  be_return_nil(vm);
}

// pinos.i2c_ler(id, endereco, quantos [, registro]) -> [bytes]
static int p_i2c_ler(bvm* vm)
{
  uint8_t b[256];
  int n = arg_int(vm, 3, 1);
  if (n < 1) { n = 1; }
  if (n > (int)sizeof(b)) { n = (int)sizeof(b); }
  const int reg = arg_int(vm, 4, -1);
  if (!pinos_i2c_ler(dono(), arg_int(vm, 1, 0), (uint8_t)arg_int(vm, 2, 0), reg, b, (size_t)n)) { falhou(vm); }
  lista_nova(vm);
  for (int i = 0; i < n; ++i) { l_int(vm, b[i]); }
  fim(vm);
  be_return(vm);
}

// pinos.i2c_fechar(id)
static int p_i2c_fechar(bvm* vm)
{
  pinos_i2c_fechar(dono(), arg_int(vm, 1, 0));
  be_return_nil(vm);
}

// ---- Serial ----------------------------------------------------------------
// pinos.serial(tx, rx, baud) -> id (1 ou 2). tx ou rx = -1: so um lado.
static int p_serial(bvm* vm)
{
  const int id = pinos_serial_abrir(dono(), arg_int(vm, 1, -1), arg_int(vm, 2, -1), (uint32_t)arg_int(vm, 3, 9600));
  if (id < 0) { falhou(vm); }
  be_pushint(vm, id);
  be_return(vm);
}

// pinos.serial_enviar(id, texto) -> bytes enviados
static int p_serial_enviar(bvm* vm)
{
  const char* t = arg_txt(vm, 2);
  const int n = pinos_serial_enviar(dono(), arg_int(vm, 1, 0), t, strlen(t));
  if (n < 0) { falhou(vm); }
  be_pushint(vm, n);
  be_return(vm);
}

// pinos.serial_receber(id) -> o texto que ja chegou ("" = nada). Nunca espera.
static int p_serial_receber(bvm* vm)
{
  char buf[512];
  const int n = pinos_serial_receber(dono(), arg_int(vm, 1, 0), buf, sizeof(buf));
  if (n < 0) { falhou(vm); }
  be_pushnstring(vm, buf, (size_t)n);
  be_return(vm);
}

// pinos.serial_fechar(id)
static int p_serial_fechar(bvm* vm)
{
  pinos_serial_fechar(dono(), arg_int(vm, 1, 0));
  be_return_nil(vm);
}

const membro_t BERRY_MOD_PINOS[] = {
  { "lista", p_lista, 0 },
  { "saida", p_saida, 0 },
  { "entrada", p_entrada, 0 },
  { "escrever", p_escrever, 0 },
  { "ler", p_ler, 0 },
  { "analogico", p_analogico, 0 },
  { "pwm", p_pwm, 0 },
  { "soltar", p_soltar, 0 },
  { "i2c", p_i2c, 0 },
  { "i2c_procurar", p_i2c_procurar, 0 },
  { "i2c_escrever", p_i2c_escrever, 0 },
  { "i2c_ler", p_i2c_ler, 0 },
  { "i2c_fechar", p_i2c_fechar, 0 },
  { "serial", p_serial, 0 },
  { "serial_enviar", p_serial_enviar, 0 },
  { "serial_receber", p_serial_receber, 0 },
  { "serial_fechar", p_serial_fechar, 0 },
  { "CIMA", nullptr, 1 },
  { "BAIXO", nullptr, 2 },
  { nullptr },
};
