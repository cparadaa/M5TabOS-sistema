// Comandos do console - BANCADA: grove, i2c, camera, foto.
// (Partido de console.cpp; a tabela COMANDOS e a ajuda continuam la.)

#include "tab5_bmp.hpp"
#include "tab5_camera.hpp"
#include "tab5_camera_ipa.h"
#include "hal/efuse_hal.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "pool_tarefas.h"
#include "tab5_power.hpp"
#include "tab5_usb.hpp"           // tab5_usb_cortado
#include "tab5_i2c_interno.hpp"   // medidas dos expansores (ADR-003 item 0)
#include <atomic>
#include <initializer_list>
#include <stdlib.h>
#include "sdkconfig.h"
#include "tab5_grove.hpp"
#include "tab5_pinos.hpp"
#include "tab5_teclado.hpp"
#include "ajustes.h"
#include "internal.hpp"   // sistema_trocar_relogio_painel
#include "console/console_interno.hpp"

// ---------------------------------------------------------------------------
// i2c medidas | trilhos | tortura  - o I2C INTERNO e os expansores (ADR-003 item 0)
// ---------------------------------------------------------------------------
//
// So medem. Ficam no mesmo comando do 'i2c <sda> <scl>' (o barramento EXTERNO):
// quando o primeiro argumento e uma destas palavras, e o barramento interno.

// Os bits do registrador de saida (0x05), com o nome de cada um.
struct BitNome { uint8_t mascara; const char* nome; };
static const BitNome BITS_IOE0[] = {
  { TAB5_IOE0_SPK_EN, "SPK_EN" }, { TAB5_IOE0_GROVE_5V, "GROVE_5V" }, { TAB5_IOE0_LCD_RST, "LCD_RST" },
  { TAB5_IOE0_TP_RST, "TP_RST" }, { TAB5_IOE0_CAM_RST, "CAM_RST" },
};
static const BitNome BITS_IOE1[] = {
  { TAB5_IOE1_WLAN_PWR_EN, "WLAN_PWR_EN" }, { TAB5_IOE1_USB_5V, "USB_5V" },
};

// i2c medidas [zerar]
static void i2c_medidas(bool zerar)
{
  if (zerar) {
    tab5_i2c_medidas_zerar();
    printf("%s", tr("medidas do I2C interno zeradas: janela nova\n"));
    return;
  }
  tab5_i2c_medidas_t m;
  tab5_i2c_medidas(&m);
  printf(tr("--- I2C interno: janela de %lu s ---\n"), (unsigned long)(m.janela_ms / 1000));
  for (int i = 0; i < TAB5_N_TRILHOS; ++i) {
    printf(tr("trilho %-6s: %lu chamada(s), %lu de fora da ui (ultima: %s)\n"),
           tab5_i2c_trilho_nome((tab5_trilho_t)i), (unsigned long)m.trilho[i].chamadas,
           (unsigned long)m.trilho[i].fora_da_ui, m.trilho[i].ultima_fora[0] ? m.trilho[i].ultima_fora : "-");
  }
  printf(tr("divergencias (bit relido != pedido): %lu"), (unsigned long)m.divergencias);
  if (m.divergencias) {
    printf(tr(" (ultima: trilho %s, tarefa %s)"), tab5_i2c_trilho_nome((tab5_trilho_t)m.div_trilho), m.div_tarefa);
  }
  printf(tr("; leituras que falharam: %lu\n"), (unsigned long)m.leituras_falhas);
  printf(tr("M5.update (tarefa ui): %lu medido(s); ultimo %.2f ms, maior %.2f ms, p99 ate %lu ms\n"),
         (unsigned long)m.update_n, m.update_ultimo_us / 1000.0, m.update_maior_us / 1000.0,
         (unsigned long)m.update_p99_ms);
  printf(tr("trava do I2C: %lu vez(es) pega; maior espera %.2f ms (%s, %s); maior posse %.2f ms (%s, %s)\n"),
         (unsigned long)m.vezes_pegas,
         m.espera_maior_us / 1000.0, m.espera_tarefa[0] ? m.espera_tarefa : "-", m.espera_quem[0] ? m.espera_quem : "-",
         m.posse_maior_us / 1000.0, m.posse_tarefa[0] ? m.posse_tarefa : "-", m.posse_quem[0] ? m.posse_quem : "-");
}

// i2c trilhos: os registradores dos dois expansores e os bits do 0x05.
static void i2c_trilhos(void)
{
  struct Reg { uint8_t reg; const char* nome; };
  static const Reg REGS[] = {
    { 0x03, "direcao" }, { 0x05, "saida" }, { 0x07, "alta imped." },
    { 0x0B, "pull ligado" }, { 0x0D, "pull p/ cima" }, { 0x0F, "entrada" },
  };
  struct Chip { uint8_t addr; const char* nome; const BitNome* bits; int n; };
  const Chip chips[] = {
    { TAB5_IOE0_ADDR, "IOE0", BITS_IOE0, (int)(sizeof(BITS_IOE0) / sizeof(BITS_IOE0[0])) },
    { TAB5_IOE1_ADDR, "IOE1", BITS_IOE1, (int)(sizeof(BITS_IOE1) / sizeof(BITS_IOE1[0])) },
  };
  for (const Chip& c : chips) {
    printf("--- %s (0x%02x) ---\n", c.nome, c.addr);
    uint8_t saida = 0;
    bool saida_ok = false;
    for (const Reg& r : REGS) {
      uint8_t v = 0;
      if (tab5_i2c_ler_reg(c.addr, r.reg, &v)) {
        printf("  0x%02x %-13s = 0x%02x\n", r.reg, r.nome, v);
        if (r.reg == TAB5_IOE_REG_SAIDA) { saida = v; saida_ok = true; }
      } else {
        printf(tr("  0x%02x %-13s = (falhou a leitura)\n"), r.reg, r.nome);
      }
    }
    if (!saida_ok) { continue; }
    for (int i = 0; i < c.n; ++i) {
      printf("  saida %-12s : %s\n", c.bits[i].nome, (saida & c.bits[i].mascara) ? tr("ligado") : tr("desligado"));
    }
  }
}

// ---- i2c tortura N ----
// Duas tarefas mexem nos expansores ao mesmo tempo (a corrida do ADR-003) e se
// confere, a cada volta, se algum bit mudou sem ninguem pedir. Estado e
// resultado ficam em variaveis estaticas porque as tarefas rodam no pool e o
// console so espera por elas; s_tortura_ativa impede duas torturas juntas.
static std::atomic<bool>     s_tortura_ativa{false};
static std::atomic<bool>     s_tortura_parar{false};
static std::atomic<int>      s_tortura_prontas{0};   // quantas das duas terminaram
static std::atomic<uint32_t> s_tortura_div_a{0};     // USB-A: bit3 do 0x44 diferente do pedido
static std::atomic<uint32_t> s_tortura_alheios{0};   // bits que ninguem pediu para mudar
static std::atomic<uint32_t> s_tortura_falhas{0};    // leituras que falharam
static int      s_tortura_n = 0;
static uint8_t  s_foto43 = 0, s_foto44 = 0;          // os registradores 0x05 de antes do teste

static void tortura_ler(uint8_t addr, uint8_t* v, bool* ok)
{
  *ok = tab5_i2c_ler_reg(addr, TAB5_IOE_REG_SAIDA, v);
  if (!*ok) { s_tortura_falhas.fetch_add(1); }
}

// Compara os bits que o teste nao toca com a foto do comeco. Se o C6 perdeu a
// energia, religa na hora: o teste nao pode deixar o C6 desligado.
static void tortura_conferir_alheios(void)
{
  uint8_t v = 0;
  bool ok = false;
  tortura_ler(TAB5_IOE1_ADDR, &v, &ok);
  if (ok && (s_foto44 & TAB5_IOE1_WLAN_PWR_EN) && !(v & TAB5_IOE1_WLAN_PWR_EN)) {
    s_tortura_alheios.fetch_add(1);
    tab5_power_radio(true);
  }
  tortura_ler(TAB5_IOE0_ADDR, &v, &ok);
  if (ok) {
    const uint8_t alheios = TAB5_IOE0_SPK_EN | TAB5_IOE0_LCD_RST | TAB5_IOE0_TP_RST;
    if ((v ^ s_foto43) & alheios) { s_tortura_alheios.fetch_add(1); }
  }
}

// Tarefa A (prioridade 3): alterna o USB-A e confere o bit3 do 0x44.
static void tortura_tarefa_a(void*)
{
  for (int i = 0; i < s_tortura_n && !s_tortura_parar.load(); ++i) {
    const bool ligar = (i & 1) != 0;
    tab5_power_usb_a(ligar);
    uint8_t v = 0;
    bool ok = false;
    tortura_ler(TAB5_IOE1_ADDR, &v, &ok);
    if (ok && ((v & TAB5_IOE1_USB_5V) != 0) != ligar) { s_tortura_div_a.fetch_add(1); }
    tortura_conferir_alheios();
    if ((i & 7) == 7) { vTaskDelay(1); }   // deixa a ociosa respirar
  }
  s_tortura_prontas.fetch_add(1);
}

// Tarefa B (prioridade 1): reescreve o radio (sempre ligado, nunca desliga o
// C6) e alterna CAM_RST, se a camera nao estiver em uso.
static void tortura_tarefa_b(void*)
{
  for (int i = 0; i < s_tortura_n && !s_tortura_parar.load(); ++i) {
    uint8_t v = 0;
    bool ok = false;
    tortura_ler(TAB5_IOE1_ADDR, &v, &ok);
    if (ok && (v & TAB5_IOE1_WLAN_PWR_EN)) { tab5_power_radio(true); }   // o valor ATUAL, so se ligado
    if (!tab5_camera_ativa()) { tab5_power_camera((i & 1) != 0); }
    tortura_conferir_alheios();
    if ((i & 7) == 7) { vTaskDelay(1); }
  }
  s_tortura_prontas.fetch_add(1);
}

// i2c tortura N: sem nada plugado no USB-A.
static void i2c_tortura(int n)
{
  if (s_tortura_ativa.exchange(true)) { printf("%s", tr("a tortura ja esta rodando\n")); return; }
  s_tortura_n = n;
  s_tortura_parar = false;
  s_tortura_prontas = 0;
  s_tortura_div_a = 0;
  s_tortura_alheios = 0;
  s_tortura_falhas = 0;

  // A foto do comeco: o que cada bit valia antes do teste.
  bool ok43 = false, ok44 = false;
  tortura_ler(TAB5_IOE0_ADDR, &s_foto43, &ok43);
  tortura_ler(TAB5_IOE1_ADDR, &s_foto44, &ok44);
  if (!ok43 || !ok44) {
    printf("%s", tr("nao consegui ler os expansores: tortura cancelada\n"));
    s_tortura_ativa = false;
    return;
  }
  printf(tr("tortura: %d volta(s); sem nada plugado no USB-A, por favor\n"), n);
  tab5_i2c_medidas_zerar();

  if (!pool_criar(nullptr, tortura_tarefa_a, nullptr, "i2c_tort_a", 4096, 3) ||
      !pool_criar(nullptr, tortura_tarefa_b, nullptr, "i2c_tort_b", 4096, 1)) {
    // Se so a primeira subiu, ela sabe terminar sozinha: manda parar e espera.
    s_tortura_parar = true;
    printf("%s", tr("nao consegui criar as tarefas\n"));
  }

  // Espera as duas terminarem (prazo de 60 s).
  const int64_t limite_us = esp_timer_get_time() + 60LL * 1000000;
  while (s_tortura_prontas.load() < 2 && esp_timer_get_time() < limite_us) { vTaskDelay(pdMS_TO_TICKS(50)); }
  const bool estourou = s_tortura_prontas.load() < 2;
  if (estourou) {   // manda parar e da um instante para elas saiam
    s_tortura_parar = true;
    vTaskDelay(pdMS_TO_TICKS(500));
  }

  // Devolve o USB-A ao estado de antes e a camera ao reset de antes.
  tab5_power_usb_a(ajustes_usb_a() && !tab5_usb_cortado());
  if (!tab5_camera_ativa()) { tab5_power_camera((s_foto43 & TAB5_IOE0_CAM_RST) != 0); }
  tortura_conferir_alheios();

  printf(tr("tortura %s: divergencias do USB-A %lu; bits alheios alterados %lu; leituras que falharam %lu\n"),
         estourou ? tr("(prazo de 60 s estourou)") : tr("terminou"),
         (unsigned long)s_tortura_div_a.load(), (unsigned long)s_tortura_alheios.load(),
         (unsigned long)s_tortura_falhas.load());
  i2c_medidas(false);
  s_tortura_ativa = false;
}

// ---------------------------------------------------------------------------
// i2c <sda> <scl>  - descobre quem responde num par de pinos
// ---------------------------------------------------------------------------
//
// Existe para NAO adivinhar protocolo de hardware novo. O conector lateral do
// Tab5 expoe G49, G50, G0, G1 e EXT 5V; se o teclado falar I2C, o endereco dele
// aparece aqui e a integracao vira trivial. Se nada responder em nenhuma
// combinacao, e sinal de que nao e I2C - e ai a hipotese seguinte e UART.
//
// Use o par nos DOIS sentidos: nao ha como saber de fora quem e SDA e quem e
// SCL, e trocado nao responde nada.
//
//   i2c 49 50        i2c 50 49        i2c 0 1        i2c 1 0
//
// Rode a partir da tela inicial: o comando mexe no barramento externo, que e o
// mesmo que o Azimutal toma emprestado como UART do GPS.
int cmd_i2c(int argc, char** argv)
{
  // O barramento INTERNO e os expansores (ADR-003 item 0): so medem.
  if (argc >= 2 && eh(argv[1], "medidas")) { i2c_medidas(argc >= 3 && eh(argv[2], "zerar")); return 0; }
  if (argc >= 2 && eh(argv[1], "trilhos")) { i2c_trilhos(); return 0; }
  if (argc >= 2 && eh(argv[1], "tortura")) {
    const int n = argc >= 3 ? atoi(argv[2]) : 1000;
    if (n < 1 || n > 100000) { printf("%s", tr("uso: i2c tortura <voltas 1-100000>\n")); return 1; }
    i2c_tortura(n);
    return 0;
  }
  if (argc < 3) { printf("%s", tr("uso: i2c <sda> <scl>   (ex: i2c 49 50)\n")); return 1; }

  // O AVISO VIROU TRAVA. Ate aqui, "rode a partir da tela inicial" era so um
  // comentario no fonte - o comando reconfigurava o barramento externo por
  // baixo de quem quer que o estivesse usando, sem perguntar. O Azimutal usa
  // esse mesmo barramento como UART do GPS, e o teclado do ExtPort1 tambem
  // esta nele: rodar isto com qualquer um dos dois aberto arranca o
  // barramento da tarefa dona no meio de uma transacao.
  //
  // A CONSISTENCIA que valia a pena: uma regra de bancada documentada em
  // comentario e uma regra que so vale enquanto alguem lembra de ler o
  // comentario. Fazendo o proprio comando checar, ela vale sempre.
  const char* app = sistema_app_atual();
  if (app) {
    printf(tr("nao da para varrer o I2C com '%s' aberto - ele pode estar usando\n"
           "o mesmo barramento externo. Volte para a tela inicial e tente de novo.\n"), app);
    return 1;
  }

  const int sda = atoi(argv[1]);
  const int scl = atoi(argv[2]);

  // O MAPA DE PINOS decide (hal/tab5_pinos.cpp): so varre pino que esta livre
  // agora - um dos pinos livres sem app usando, o Grove sem dono - ou o
  // conector do teclado (G0/G1, G49/G50), que e da bancada por natureza.
  // Pino de dentro do sistema (cartao, C6, som...) nunca.
  for (int g : { sda, scl }) {
    const bool conector_teclado = g == 0 || g == 1 || g == 49 || g == 50;
    if (!conector_teclado && !pinos_permitido(g)) {
      const char* dono = pinos_sistema(g);
      printf(tr("G%d e do sistema (%s) - veja 'pinos'\n"), g, dono ? tr(dono) : "?");
      return 1;
    }
    if (pinos_uso(g)) {
      printf(tr("G%d esta em uso por um app Berry (%s) - veja 'pinos'\n"), g, tr(pinos_uso(g)));
      return 1;
    }
    if ((g == 53 || g == 54) && tab5_grove_dono() != GROVE_DONO_NINGUEM) {
      printf(tr("o Grove esta em uso pelo %s\n"), tr(grove_dono_nome(tab5_grove_dono())));
      return 1;
    }
  }

  // O teclado fisico e lido pela tarefa de interface no Ex_I2C: reabrir o
  // barramento por baixo dela arrancaria a leitura no meio de uma transacao.
  if (tab5_teclado_presente()) {
    printf("%s", tr("nao da para varrer o I2C com o teclado conectado - ele usa o\n"
                    "barramento externo. Desconecte o teclado e tente de novo.\n"));
    return 1;
  }

  // O barramento EXTERNO (Ex_I2C, o do Grove) e o unico que podemos reaproveitar.
  // No Tab5 o INTERNO (toque, IMU, INA226, expansores, RTC) e o In_I2C
  // (I2C_NUM_1) e e propriedade da tarefa de interface - encostar nele daqui
  // seria a corrida que o sistema inteiro evita. Por isso a porta usada e
  // sempre a do proprio Ex_I2C, nunca uma fixa.
  const i2c_port_t porta = M5.Ex_I2C.getPort();
  if (porta == M5.In_I2C.getPort()) {
    printf("%s", tr("o barramento externo usa a mesma porta do interno - recusado\n"));
    return 1;
  }
  // Porta e pinos originais: e exatamente isto que volta no fim.
  const int sda_orig = M5.Ex_I2C.getSDA();
  const int scl_orig = M5.Ex_I2C.getSCL();

  M5.Ex_I2C.release();

  if (!M5.Ex_I2C.begin(porta, sda, scl))
  {
    printf(tr("nao consegui abrir I2C com SDA=%d SCL=%d\n"), sda, scl);
    M5.Ex_I2C.release();
    M5.Ex_I2C.begin(porta, sda_orig, scl_orig);
    return 1;
  }

  printf(tr("varrendo I2C em SDA=%d SCL=%d ...\n"), sda, scl);
  bool achou[128] = { };
  M5.Ex_I2C.scanID(achou);

  int n = 0;
  for (int a = 0; a < 128; ++a)
  {
    if (achou[a]) { printf(tr("  0x%02X responde\n"), (unsigned)a); ++n; }
  }
  if (n == 0) { printf("%s", tr("  ninguem respondeu\n")); }
  else        { printf(tr("  %d dispositivo(s)\n"), n); }

  // Devolve o barramento externo a porta e aos pinos de antes.
  M5.Ex_I2C.release();
  M5.Ex_I2C.begin(porta, sda_orig, scl_orig);
  return 0;
}

// ---------------------------------------------------------------------------
// 'foto' - PROVA DE QUE A CAMERA VIROU SERVICO, do MESMO jeito
// que 'concorrencia'/'simulacao' acima provam GPS/IMU: liga a camera, tira
// UMA foto e desliga de novo, inteiramente de FORA do app Camera - se isto
// funcionar com o app Camera FECHADO, e funcionar de novo com ele ABERTO ao
// mesmo tempo (ver a contagem de referencia em tab5_camera.hpp), a
// independencia entre servico e app esta provada em hardware, nao so no
// papel.
//
// A FOTO sai com o quadro inteiro do sensor (TAB5_CAM_FOTO_L x _A); este
// comando nao tem preview.
void cmd_foto(void)
{

  // Da tarefa do console, direto: o SCCB do sensor passa pela trava do I2C
  // interno (hal/tab5_sccb.cpp). O console aparece usando a camera nos
  // recursos (energia quem) enquanto ela estiver ligada por ele.
  printf("%s", tr("ligando a camera...\n"));
  if (!tab5_camera_iniciar("console")) {
    printf("%s", tr("falhou - confira o log (sensor ausente?)\n"));
    return;
  }

  // A camera so CAPTURA (um frame, por PPA, na tarefa dela); gravar e daqui,
  // da tarefa do console - ver services/tab5_bmp e tab5_camera_pedir_quadro.
  uint16_t* foto = tab5_camera_quadro_alocar(TAB5_CAM_FOTO_L, TAB5_CAM_FOTO_A);
  bool ok = false;
  if (!foto) {
    printf("%s", tr("sem PSRAM para a foto\n"));
  } else if (!tab5_camera_pedir_quadro(foto, TAB5_CAM_FOTO_L, TAB5_CAM_FOTO_A)) {
    printf("%s", tr("nao consegui pedir a foto (outra ainda pendente?)\n"));
  } else {
    bool pronta = false;
    for (int i = 0; i < 50 && !pronta; ++i) {    // 5 s: o primeiro frame pode demorar
      vTaskDelay(pdMS_TO_TICKS(100));
      pronta = tab5_camera_quadro_pronto(foto, &ok);
    }
    if (!pronta)  { printf("%s", tr("a camera nao entregou quadro em 5 s (confira o log)\n")); }
    else if (ok)  { ok = tab5_bmp_salvar("Console", "console", foto, TAB5_CAM_FOTO_L, TAB5_CAM_FOTO_A);
                    printf("%s", ok ? tr("foto salva: /sdcard/apps/Console/console.bmp\n") : tr("a gravacao falhou (confira o log)\n")); }
    else          { printf("%s", tr("a captura falhou (confira o log)\n")); }
  }

  // SEMPRE solta o interesse que este comando pediu - mesmo em erro. Se mais
  // alguem (o app Camera, por exemplo) ainda estiver usando, a contagem de
  // referencia mantem o sensor de pe; se este comando era o unico
  // interessado, ele desliga de verdade agora.
  tab5_camera_parar("console");   // espera a tarefa da camera - so depois o buffer pode sair
  if (foto) { heap_caps_free(foto); }
}

// 'camera' - O QUE O ISP ESTA FAZENDO COM A COR. Imprime o estado do IPA
// proprio (hal/tab5_camera_ipa.c: ganhos do AWB, a matriz da calibracao e a
// que foi ao ISP, o verde que um branco saturado teria com cada uma) e mede um
// quadro inteiro: media do centro, media das sombras, fracao de pixel
// estourado e de pixel magenta. Com a lente tampada, a media do centro e o
// preto que o sensor entrega - o teste direto do pedestal (tab5_camera.cpp,
// zerar_pedestal). 'camera reg' fala com o sensor enquanto o app Camera esta
// aberto, para experimentar um registrador ao vivo.
void cmd_camera(int argc, char** argv)
{
  if (argc >= 3 && strcmp(argv[1], "reg") == 0) {
    const long reg   = strtol(argv[2], nullptr, 16);
    const int  valor = (argc >= 4) ? (int)strtol(argv[3], nullptr, 16) : -1;
    uint8_t lido = 0;
    if (!tab5_camera_reg((uint16_t)reg, valor, &lido)) {
      printf("%s", tr("camera desligada (abra o app Camera) ou o SCCB falhou\n"));
      return;
    }
    printf(tr("sensor 0x%04lx = 0x%02x\n"), reg, lido);
    return;
  }

  const unsigned rev = efuse_hal_chip_revision();
  printf(tr("P4 revisao v%u.%u - %s\n"), rev / 100, rev % 100,
         rev >= 300 ? tr("ISP com WBG e BLC (balanco e preto no hardware)")
                    : tr("ISP sem WBG nem BLC (balanco na CCM, preto pelo sensor)"));

  // Ligada por outro (o app Camera, o navegador): so observa - o AE/AWB ja
  // estao assentados.
  const bool ja_ligada = tab5_camera_ativa();
  if (!ja_ligada) {
    printf("%s", tr("ligando a camera e esperando o AE/AWB assentarem...\n"));
    if (!tab5_camera_iniciar("console")) { printf("%s", tr("falhou - confira o log\n")); return; }
    vTaskDelay(pdMS_TO_TICKS(2500));
  }

  tab5_cam_ipa_estado_t e;
  if (!tab5_camera_ipa_estado(&e)) {
    printf("%s", tr("o IPA proprio nao rodou nenhum quadro (fora do pipeline?)\n"));
  } else {
    printf(tr("quadros do ISP   : %lu\n"), (unsigned long)e.quadros);
    printf(tr("exposicao, ganho : %lu us, %.2fx\n"), (unsigned long)e.exposicao_us, (double)e.ganho_sensor);
    printf(tr("ganhos do AWB    : R %.2f  B %.2f\n"), (double)e.ganho_r, (double)e.ganho_b);
    printf("%s", tr("CCM calibracao   |  CCM no ISP\n"));
    for (int i = 0; i < 3; ++i) {
      printf("  %6.2f %6.2f %6.2f  |  %6.2f %6.2f %6.2f\n",
             (double)e.ccm_awb[i][0], (double)e.ccm_awb[i][1], (double)e.ccm_awb[i][2],
             (double)e.ccm_isp[i][0], (double)e.ccm_isp[i][1], (double)e.ccm_isp[i][2]);
    }
    printf(tr("verde do branco saturado: %.2f -> %.2f (1 = branco; abaixo de ~0,9 sai rosa)\n"),
           (double)e.g_branco_antes, (double)e.g_branco_depois);
    printf(tr("saturacao        : %lu (128 = 1,0)\n"), (unsigned long)e.saturacao);
    uint32_t total = 0;
    for (int i = 0; i < 16; ++i) { total += e.hist[i]; }
    if (total) {
      printf("%s", tr("histograma do Y  :"));
      for (int i = 0; i < 16; ++i) { printf(" %lu", (unsigned long)(e.hist[i] * 100 / total)); }
      printf("%s", tr(" (%% por faixa de 16)\n"));
    }
  }
  uint8_t preto = 0;
  if (tab5_camera_reg(0x3908, -1, &preto)) { printf(tr("alvo do preto    : 0x%02x (fabrica 0x41)\n"), preto); }

  uint16_t* foto = tab5_camera_quadro_alocar(TAB5_CAM_FOTO_L, TAB5_CAM_FOTO_A);
  bool ok = false, pronta = false;
  if (foto && tab5_camera_pedir_quadro(foto, TAB5_CAM_FOTO_L, TAB5_CAM_FOTO_A)) {
    for (int i = 0; i < 50 && !pronta; ++i) { vTaskDelay(pdMS_TO_TICKS(100)); pronta = tab5_camera_quadro_pronto(foto, &ok); }
  }
  if (pronta && ok) {
    const int L = TAB5_CAM_FOTO_L, A = TAB5_CAM_FOTO_A;
    uint64_t c[3] = { }, sombra[3] = { };
    uint32_t n_c = 0, n_sombra = 0, n = 0, estouro = 0, magenta = 0;
    for (int y = 0; y < A; y += 2) {
      for (int x = 0; x < L; x += 2) {
        const uint16_t p = foto[y * L + x];
        const int r = (p >> 11) << 3, g = ((p >> 5) & 0x3F) << 2, b = (p & 0x1F) << 3;
        ++n;
        if (r >= 248 && g >= 248 && b >= 248) { ++estouro; }
        const int menor_rb = r < b ? r : b;
        if (menor_rb >= 200 && g + 40 < menor_rb) { ++magenta; }
        if (r + g + b < 96) { sombra[0] += r; sombra[1] += g; sombra[2] += b; ++n_sombra; }
        if (abs(x - L / 2) < 100 && abs(y - A / 2) < 100) { c[0] += r; c[1] += g; c[2] += b; ++n_c; }
      }
    }
    printf(tr("centro (200x200) : R %llu G %llu B %llu\n"), c[0] / n_c, c[1] / n_c, c[2] / n_c);
    if (n_sombra) {
      printf(tr("sombras (%lu%%)    : R %llu G %llu B %llu (neutro = tres iguais)\n"),
             (unsigned long)(n_sombra * 100 / n), sombra[0] / n_sombra, sombra[1] / n_sombra, sombra[2] / n_sombra);
    }
    printf(tr("estourado        : %.2f%% do quadro\n"), estouro * 100.0 / n);
    printf(tr("magenta no branco: %.2f%% do quadro\n"), magenta * 100.0 / n);
  } else {
    printf("%s", tr("nao veio quadro para medir\n"));
  }

  if (!ja_ligada) { tab5_camera_parar("console"); }   // espera a tarefa: so depois o buffer sai
  if (foto) { heap_caps_free(foto); }
}

// ---------------------------------------------------------------------------
// BANCADA
// ---------------------------------------------------------------------------

// 'pinos': o mapa dos 55 GPIOs - quem do sistema usa cada um e o que o app
// (Berry) liga nos livres agora. So mostra (o mapa mora em hal/tab5_pinos.cpp).
void c_pinos(int argc, char** argv)
{
  (void)argv;
  if (argc >= 2) { mostrar_uso("pinos"); return; }
  for (int g = 0; g < pinos_total(); ++g) {
    const char* sis = pinos_sistema(g);
    const char* uso = pinos_uso(g);
    printf("G%-3d ", g);
    if (pinos_permitido(g)) {
      printf("%-8s", tr("livre"));
      if (sis) { printf(" (%s)", tr(sis)); }                 // o Grove: livre so sem Mesh/GPS
      if (uso) { printf("  <- %s: %s", tr("app"), tr(uso)); }
    } else {
      printf("%s", tr(sis ? sis : "?"));
    }
    printf("\n");
  }
  printf("%s", tr("dono do Grove agora: "));
  printf("%s\n", tr(grove_dono_nome(tab5_grove_dono())));
}

void c_grove(int argc, char** argv)
{
  if (argc >= 2 && eh(argv[1], "trocar")) {
    // TROQUEI O MODULO NO CABO. Para o servico, devolve a porta, sonda de novo
    // e sobe o que couber. Feito pelo sistema, na tarefa de interface - daqui
    // nao da para mexer na UART de outra tarefa com seguranca.
    if (sistema_grove_redetectar()) {
      printf("%s", tr("pedido feito - a interface sonda no proximo ciclo (uns 4s).\n"
             "rode 'grove' depois para ver o que achou.\n"));
    } else {
      printf("%s", tr("um app esta usando o Grove agora - feche-o e tente de novo\n"));
    }
    return;
  }
  // 'grove cru <baud>', ou a forma antiga 'grove <baud>': despeja os bytes
  // crus, para OLHAR em vez de deduzir.
  const char* baud = nullptr;
  if (argc >= 3 && eh(argv[1], "cru"))          { baud = argv[2]; }
  else if (argc >= 2 && atoi(argv[1]) > 0)      { baud = argv[1]; }
  if (baud) { tab5_grove_despejar(atoi(baud), 2500); return; }
  if (argc >= 2) { mostrar_uso("grove"); return; }

  // SO RELATA - nao sonda. Sondar daqui era um bug silencioso: a sonda escreve
  // e le na UART, e com o servico Meshtastic de pe a porta e DELE. Duas
  // tarefas na mesma UART embaralham o fluxo e o enlace caia por causa do
  // comando que deveria so diagnosticar.
  const grove_dono_t dono = tab5_grove_dono();
  printf(tr("Grove: %s\n"), grove_nome(tab5_grove_tipo()));
  printf(tr("  energia : %s\n"), ajustes_grove() ? tr("ligada") : tr("desligada"));
  printf(tr("  porta   : %s\n"), (dono == GROVE_DONO_NINGUEM) ? tr("livre") : grove_dono_nome(dono));
  if (sistema_grove_sondando()) { printf("%s", tr("  sondagem em andamento...\n")); }
  printf("%s", tr("\ntrocou o modulo do cabo? use 'grove trocar'\n"));
}
