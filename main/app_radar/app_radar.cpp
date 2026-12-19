// APP: Radar - de que LADO esta cada etiqueta Bluetooth (BLE) por perto, e o
// modo BUSCA para chegar ate ela.
//
// O PROBLEMA: o Tab5 tem UMA antena (a do C6) e o BLE dele so entrega o RSSI,
// a forca do sinal. Nao existe direcao no pacote: o BLE 5.1 tem um recurso de
// direcao (AoA/AoD), mas ele exige varias antenas e um pacote especial que nem
// o C6 nem as etiquetas usam.
//
// O TRUQUE, e ele funciona porque o corpo de quem segura o aparelho tambem
// atrapalha o sinal: girar DEVAGAR no lugar, com o Tab5 a frente do peito, e
// anotar o RSSI de cada pacote junto com PARA ONDE o aparelho estava virado
// naquele instante. Quando o Tab5 (e a pessoa) aponta para a etiqueta o sinal
// e o mais forte; de costas, o corpo faz sombra e ele cai. E uma antena
// direcional improvisada, com erro de dezenas de graus - serve para "para la",
// nao para apontar um dedo. A altura (cima/baixo) nao sai: o radar e plano.
//
// TRES PECAS:
//
// 1. RUMO PELO FIFO DO IMU. O BMI270 mede o giro a 200 Hz e guarda as amostras
//    numa fila interna (FIFO). Ler uma amostra por quadro de tela (25 Hz)
//    jogaria fora 7 de cada 8 e integraria o giro com passo grosso; um engasgo
//    da interface viraria giro perdido. Lendo o FIFO, cada amostra entra com o
//    passo certo, e o rumo de cada instante fica guardado num HISTORICO com
//    horario - o pacote BLE e carimbado com a hora em que chegou e o rumo
//    daquele instante sai por interpolacao, nao "o ultimo que a tela viu".
//
// 2. AJUSTE DE COSSENO, no lugar de "a fatia mais forte". A sombra do corpo
//    desenha um padrao suave: forte de frente, fraco de costas, quase um
//    cosseno. Ajustar RSSI(t) = A + c.cos(t) + s.sen(t) por minimos quadrados
//    da a direcao (atan2(s, c)), a forca do efeito (B = hipot(c, s)) e o
//    TAMANHO DO ERRO, pela covariancia do ajuste. O radar diz "120 graus +-25"
//    e abre uma cunha desse tamanho. Funciona com meia volta e poucos
//    pacotes: o ajuste preenche o que a volta nao cobriu, e a covariancia
//    avisa quando o preenchimento e chute.
//
// 3. BUSCA (QUENTE/FRIO). A direcao por RSSI tem teto fisico (+-30 graus). O
//    que acha o objeto de verdade e a reta final: a menos de 1-2 m o RSSI sobe
//    muitos dB a cada passo. Um filtro de Kalman tira o tremor de 5-10 dB entre
//    pacotes, e o bip acelera conforme o sinal esquenta. E o jeito de achar
//    uma etiqueta sem UWB.
//
// O RUMO e relativo, sem bussola: 0 = a frente de quando tocou COMECAR. O
// giroscopio deriva com o tempo; o vies e medido parado antes e reestimado
// sozinho sempre que o aparelho fica parado por 1 s.
//
// DUAS FONTES DE ALVO, UMA CONTA SO. Alem do BLE, o WiFi: o C6 em modo
// promiscuo (o farejo, services/tab5_farejo) ouve celulares, notebooks e
// roteadores e manda, a cada 100 ms, o RSSI medio de cada MAC. Cada registro
// entra na MESMA fila, carimbado com o meio do periodo do lote, e casa com o
// rumo daquele instante como um pacote BLE. O farejo fica no canal em que o
// radio ja esta (o do roteador, ou o do ESP-NOW): saltar de canal derrubaria a
// conexao ou o canal do ESP-NOW. Celular procurando rede manda "probe request"
// em todos os canais, e e ali que ele aparece.
//
// E O MOVIMENTO, PELO CSI (services/tab5_csi). Com uma antena o CSI nao da
// direcao, mas o canal entre o roteador e o Tab5 muda quando algo se mexe no
// caminho - uma pessoa andando, mesmo sem celular. O radar mostra o nivel
// (parado / leve / forte) no canto. O proprio Tab5 se mexendo muda o CSI do
// mesmo jeito: com o giro ligado ou na mao, a medida fica suspensa.
//
// SEM TAREFA PROPRIA, como o app IMU: o IMU e do I2C interno, so a tarefa de
// interface fala nele. O que chega de fora do desenhar() e o pacote BLE, que
// nasce na tarefa da NimBLE - esse vai por FILA (hal/tab5_ble.hpp,
// tab5_ble_ouvinte): o ouvinte so carimba a hora e enfileira; quem acumula e
// o desenhar(). Mesmo desenho produtor -> fila -> consumidor do resto do
// sistema, sem variavel compartilhada com trava.

#include "app.h"
#include "idioma.h"
#include "tab5_hora.hpp"   // tab5_agora_ms
#include "pintura.hpp"
#include "tab5_ui.hpp"
#include "tab5_tema.hpp"
#include "tab5_ble.hpp"
#include "tab5_wifi.hpp"
#include "tab5_farejo.hpp"
#include "tab5_csi.hpp"
#include "tab5_sinal.hpp"
#include "ajustes.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/idf_additions.h"   // xQueueCreateWithCaps - filas na PSRAM
#include "tab5_imu.hpp"
#include "tab5_imu_fifo.hpp"

static const char* TAG = "app.radar";

// ---------------------------------------------------------------------------
// PARAMETROS
// ---------------------------------------------------------------------------
// 18 fatias de 20 graus. Mais fino que isso nao adianta: o lobo de sinal do
// corpo tem uns 90 graus de largura, e uma etiqueta que anuncia a cada 1-2 s
// (o AirTag separado do dono anuncia devagar) so daria uma amostra por fatia
// numa volta de minutos.
#define BINS         18
#define GRAUS_BIN    20.0f
// Os vistos do BLE mais os MACs do WiFi (um lugar com roteador vizinho e
// celulares passa facil de 20).
#define ALVOS        (TAB5_BLE_VISTOS + 24)
#define FONTE_BLE    0
#define FONTE_WIFI   1

// Sinal sem sentido para o giroscopio: rumo HORARIO = -(giro em volta do "para
// cima"), pela regra da mao direita (giro anti-horario visto de cima e
// positivo). Se o ponteiro girar ao contrario do corpo, e so trocar o sinal.
#define SINAL_GIRO        (-1.0f)

// CALIBRACAO DO VIES. Cada 0,1 dps de vies que sobra vira 6 graus por minuto
// de rumo escorregando - e o erro que mais pesa. Por isso "parado" aqui e
// medido contra a PROPRIA MEDIA (o vies do chip pode ser maior que 1 dps; a
// mao tremendo e que nao pode passar de CALIB_DESVIO_DPS em torno dela) e
// tambem pelo acelerometro. O melhor resultado e com o Tab5 apoiado na mesa.
#define CALIB_S             2.0f   // parado por este tempo para medir o vies
#define CALIB_PREVIA_S      0.15f  // so depois disso a media vale de referencia
#define CALIB_DESVIO_DPS    1.2f   // um eixo mais longe que isto da media: mexeu, recomeca
#define CALIB_ACEL_G        0.03f  // idem para o modulo do acelerometro
#define ZONA_MORTA_DPS      0.5f   // giro menor que isso e ruido do vies residual
#define GIRO_RAPIDO_DPS    45.0f   // acima disso o giro passa depressa demais pelas fatias
#define DWELL_VISITADA_MS  250.0f  // tempo na fatia para ela contar como "coberta"
// Vies que anda: parado DE VERDADE (giro e acelerometro quietos) por PARADO_S,
// o vies e puxado para o que o giroscopio marca agora (constante VIES_TAU_S).
// O limiar baixo deixa a mao tremendo de fora - so mesa ou apoio ensinam.
#define PARADO_DPS          0.8f
#define PARADO_ACEL_G       0.02f
#define PARADO_S            0.6f
#define VIES_TAU_S          4.0f
// O "PARA CIMA" (a gravidade no referencial do chip) e carregado pelo PROPRIO
// GIROSCOPIO a cada amostra, e o acelerometro so corrige devagar. Antes ele
// vinha do acelerometro filtrado - e o acelerometro mede gravidade MAIS a
// aceleracao da mao: andar, levantar o aparelho e o proprio giro (centripeta,
// arranque) entortavam a vertical, e todo giro dali em diante era projetado
// torto. O giroscopio nao sente aceleracao linear: com ele carregando, a
// vertical fica certa durante o movimento.
#define GRAV_TAU_S          1.0f   // correcao pelo acelerometro (efetiva ~2 s: ele vem a 100 Hz)
#define GRAV_ACEL_TOL_G     0.08f  // longe de 1 g, o acelerometro nao e gravidade: nao corrige
#define GRAV_GIRO_DPS      30.0f   // girando rapido a correcao enfraquece (centripeta)
// A escala do giroscopio (sensibilidade) por eixo vem dos Ajustes, medida pelo
// modo CALIBRAR GIRO deste app: voltas inteiras contra uma referencia.
#define ESCALA_TOL          0.08f  // a volta medida tem que cair a 8% de N x 360

// O AJUSTE. Uma fatia com muitas amostras nao pode mandar sozinha: o RSSI de
// pacotes seguidos e correlacionado (mesmo reflexo, mesma posicao), entao o
// peso satura em PESO_MAX. HUBER_DB: residuo maior que isso pesa menos (um
// reflexo forte numa fatia so nao arrasta a direcao). SIGMA_MIN_DB: piso do
// ruido por amostra - com poucas fatias o residuo sai pequeno por acaso, e o
// erro anunciado ficaria otimista.
#define PESO_MAX            6.0f
#define HUBER_DB            4.0f
#define SIGMA_MIN_DB        3.0f

// Um aparelho so aparece no radar quando o resultado se sustenta:
#define VALIDO_MIN_AMOSTRAS 8
#define VALIDO_MIN_FATIAS   4      // 3 incognitas (A, c, s): com 3 fatias o ajuste e exato e nao diz nada
#define VALIDO_B_DB         2.5f   // a sombra do corpo tem que aparecer
#define VALIDO_B_MAX_DB    30.0f   // mais que isso e extrapolacao de quem cobriu um arco curto
#define VALIDO_ERRO_GRAUS  40.0f   // um sigma

// BUSCA - Kalman de um estado (o RSSI "verdadeiro" ali onde a pessoa esta).
// Q: quanto ele pode mudar por segundo andando (dB^2/s). R: o tremor de um
// pacote (dB^2, ~5 dB de desvio).
#define KAL_Q               4.0f
#define KAL_R              25.0f
#define BUSCA_FRIO_DBM    -95.0f
#define BUSCA_QUENTE_DBM  -35.0f
#define BUSCA_MUDO_US     3000000  // sem pacote ha 3 s: para de bipar

#define VARREDURA_MS       30000   // cada varredura; o desenhar() rearma quando acaba
#define RECONSTRUIR_MS     400
#define FILA_N             256     // ~1,5 s de pacotes BLE + registros WiFi num lugar cheio

// WiFi: o lote do farejo. 100 ms girando a 18 graus/s (1 volta em 20 s) borra
// 1,8 grau - menos que um decimo da fatia.
#define FAREJO_LOTE_MS     100
// O Tab5 PARADO para o CSI valer: giro bruto abaixo disto (o vies do chip fica
// abaixo de 1-2 dps) e o acelerometro quieto, por IMOVEL_S.
#define IMOVEL_DPS          3.0f
#define IMOVEL_ACEL_G       0.04f
#define IMOVEL_S            1.0f

// Geometria (em pixels, dentro da area do app).
#define CAB_H       176
#define BTN_Y       104
#define BTN_H        64
#define BTN_N         4
#define LINHA_H      72
#define MARGEM_RADAR 30            // sobra em volta do anel, para o rotulo "inicio"

// ---------------------------------------------------------------------------
// ESTADO
// ---------------------------------------------------------------------------
typedef enum { FASE_ESPERA = 0, FASE_CALIB, FASE_VARRE } fase_t;
static volatile fase_t s_fase = FASE_ESPERA;   // o ouvinte (outra tarefa) le

// O ouvinte da NimBLE le estas; quem escreve e so a tarefa de interface.
static volatile bool s_ouvindo = false;
static volatile bool s_busca   = false;

typedef struct {
  int64_t t_us;          // quando o pacote chegou (esp_timer); WiFi: meio do lote
  uint8_t addr[6];
  int8_t  rssi;
  uint8_t fonte;         // FONTE_BLE / FONTE_WIFI
  uint8_t tipos;         // WiFi: C6_FT_* daquele lote
} relato_t;
static QueueHandle_t s_fila = nullptr;

typedef struct {
  bool     usado;
  uint8_t  fonte;           // FONTE_BLE / FONTE_WIFI: o mesmo endereco nas duas e outro aparelho
  uint8_t  tipos;           // WiFi: C6_FT_* acumulado (AP? estacao? procurando rede?)
  uint8_t  addr[6];
  uint16_t cont[BINS];      // amostras por fatia
  int32_t  soma[BINS];      // soma dos RSSI (dBm) por fatia
  float    desl[BINS];      // soma de onde, DENTRO da fatia, cada amostra caiu (graus)
  uint32_t total;
  // resultado - recalculado em reconstruir()
  bool     valido;
  float    ang;             // graus, horario, 0 = a frente de quando comecou
  float    erro;            // graus, um sigma do ajuste
  float    contraste;       // dB, a amplitude B do cosseno
  float    cobertura;       // 0..1
  float    rssi_pico;       // dBm, virado para ele
  // do que a lista de vistos sabe dele (tab5_ble)
  uint8_t  classe;
  char     marca[16];
  char     nome[24];
  int8_t   p1m;
} alvo_t;
static alvo_t s_alvos[ALVOS];

static float    s_rumo = 0;                    // graus, horario, 0..360
static float    s_rumo_cont = 0;               // o mesmo SEM dar a volta (interpolar sem salto 359->0)
static float    s_vies[3] = {0, 0, 0};         // giroscopio parado (dps)
static float    s_calib_soma[3];
static float    s_calib_soma2[3];              // somas dos quadrados: o tremor da calibracao
static float    s_calib_asoma[3];              // acelerometro somado: a vertical de partida
static float    s_calib_anorma = 0;            // modulo medio do acelerometro
static int      s_calib_na = 0;
static float    s_calib_t = 0;                 // segundos parados somados
static float    s_calib_ruido = 0;             // dps, desvio do giro na ultima calibracao
static float    s_g_ref = 1.0f;                // modulo do acelerometro parado (o "1 g" DESTE chip)
static float    s_parado_t = 0;
static float    s_parado_a = 0;                // modulo do acelerometro de referencia do "parado"
static float    s_escala[3] = {1, 1, 1};       // sensibilidade por eixo (Ajustes)

// CALIBRAR GIRO (escala). Com o modo ligado, alem do rumo normal, soma por
// eixo o giro em volta da vertical SEM a escala daquele eixo: no fim, a escala
// do eixo que mais girou e a que fecha N voltas exatas.
static bool     s_esc_modo = false;
static float    s_esc_proj[3];                 // graus, por eixo, sem escala
static char     s_esc_msg[64] = "";            // resultado da ultima calibracao
static uint32_t s_esc_msg_ms = 0;
static float    s_u[3] = {0, 0, 1};            // "para cima" no referencial do chip
// ORIENTACAO COMPLETA (quaternio w,x,y,z: do chip para o mundo, z = para
// cima, rumo 0 = como estava ao fim da calibracao). O rumo sai DELA, e nao de
// somar "giro em volta da vertical": essa soma depende do CAMINHO - inclinar e
// desinclinar o aparelho, mesmo voltando a mesma postura, deixa resto no rumo
// (medido em simulacao: 12 graus por volta com o aparelho balancando 40 graus).
// Com a orientacao, a mesma postura da sempre o mesmo rumo.
static float    s_q[4] = {1, 0, 0, 0};
static float    s_psi_ult = 0;                 // rad, o ultimo rumo lido do quaternio (para desdobrar)
static bool     s_tem_u = false;
static int64_t  s_t_us = 0;                    // so o caminho sem FIFO usa
static float    s_giro_dps = 0;                // giro em volta da vertical, suavizado (so p/ exibir)
static float    s_dwell_ms[BINS];              // tempo passado virado para cada fatia

static uint32_t s_novos = 0;                   // amostras acumuladas desde o ultimo reconstruir()
static uint32_t s_t_reconstruir = 0;
static uint32_t s_t_varrer = 0;
// Filtro da lista: todos, so etiquetas BLE, so WiFi.
enum { FILTRO_TODOS = 0, FILTRO_TAGS, FILTRO_WIFI, FILTRO_N };
static uint8_t  s_filtro = FILTRO_TODOS;
static bool     s_bt_estava = false;           // o botao do usuario estava ligado ao abrir?
static bool     s_wifi_pausado = false;        // este app parou o WiFi (e devolve ao fechar)
// WiFi como fonte: o farejo que ESTE app ligou (se ja estava ligado por outro,
// so ouve e nao desliga), e o CSI.
static bool     s_farejo_nosso = false;
static bool     s_farejo_estava = false;
static bool     s_csi_nosso = false;
static uint32_t s_t_wifi = 0;
static uint32_t s_wifi_reg_cont = 0, s_wifi_reg_s = 0;   // registros WiFi por segundo
// Ha quanto tempo o Tab5 esta parado (s) - o CSI so vale assim.
static float    s_imovel_s = 0;
static float    s_imovel_a = 0;
static char     s_sig_csi[48];

// Pacotes por segundo - a medida que diz se pausar o WiFi rende.
static uint32_t s_pac_cont = 0, s_pac_s = 0, s_t_pac = 0;

// Ranking exibido (indices em s_alvos), do mais forte ao mais fraco.
#define RANK_MAX 12
static int      s_rank[RANK_MAX];
static int      s_n_rank = 0;
static bool     s_sel_tem = false;
static uint8_t  s_sel_addr[6];
static uint8_t  s_sel_fonte = FONTE_BLE;

// Busca.
static float    s_kx = 0, s_kp = 0, s_kmax = -127;
static int64_t  s_kt = 0;                      // 0 = nenhum pacote do alvo ainda
#define TEND_N 8                               // 8 fotos a cada 250 ms = 2 s
static float    s_tend[TEND_N];
static int      s_tend_i = 0, s_tend_n = 0;
static uint32_t s_t_tend = 0, s_t_bip = 0;

// Sprites - um por regiao, para cada uma ir a tela num bloco so (sem piscar).
static M5Canvas* s_cab    = nullptr;
static M5Canvas* s_radar  = nullptr;
static M5Canvas* s_lista  = nullptr;
static int       s_geo_l = 0, s_geo_a = 0;

// O que ja esta na tela, para so empurrar sprite quando mudou.
static char     s_sig_cab[200];
static char     s_sig_lista[900];
static int      s_ult_rumo_q = -1000;
static uint32_t s_t_radar = 0, s_t_lista = 0;
static bool     s_radar_sujo = true;

// ---------------------------------------------------------------------------
// GEOMETRIA
// ---------------------------------------------------------------------------
typedef struct {
  int radar_l;     // lado do sprite do radar
  int raio;        // raio do anel
  int radar_y;     // y do sprite do radar (relativo a area)
  int lista_y;
  int lista_a;     // altura da lista
  int n_linhas;
} geo_t;

static geo_t geometria(const area_t& a)
{
  geo_t g;
  int lado = a.altura - CAB_H - 4 * LINHA_H;
  if (lado > a.largura) { lado = a.largura; }
  if (lado < 240) { lado = 240; }
  g.radar_l  = lado;
  g.raio     = (lado - 2 * MARGEM_RADAR) / 2;
  g.radar_y  = CAB_H;
  g.lista_y  = CAB_H + lado;
  g.lista_a  = a.altura - g.lista_y;
  if (g.lista_a < 0) { g.lista_a = 0; }
  g.n_linhas = g.lista_a / LINHA_H;
  if (g.n_linhas > RANK_MAX) { g.n_linhas = RANK_MAX; }
  return g;
}

static int botao_l(int largura) { return (largura - 16 * (BTN_N + 1)) / BTN_N; }
static int botao_x(int largura, int i) { return 16 + i * (botao_l(largura) + 16); }

// ---------------------------------------------------------------------------
// ANGULOS
// ---------------------------------------------------------------------------
static float norm360(float g)
{
  g = fmodf(g, 360.0f);
  return g < 0.0f ? g + 360.0f : g;
}

static int bin_de(float graus)
{
  int b = (int)(norm360(graus) / GRAUS_BIN);
  return b >= BINS ? BINS - 1 : b;
}

// Ponto a 'graus' (horario a partir do topo) e distancia 'r' do centro.
static void ponto(int cx, int cy, float r, float graus, int* x, int* y)
{
  const float rad = graus * 0.017453293f;
  *x = cx + (int)lroundf(r * sinf(rad));
  *y = cy - (int)lroundf(r * cosf(rad));
}

// ---------------------------------------------------------------------------
// HISTORICO DO RUMO - qual era o rumo no instante t
// ---------------------------------------------------------------------------
// Uma marca a cada 20 ms, 128 marcas = 2,5 s para tras. Basta: o pacote chega
// pela fila e e consumido no mesmo quadro (40 ms) ou no seguinte. Guarda o
// rumo CONTINUO (sem dar a volta), para a interpolacao entre 359 e 1 grau nao
// passar por 180.
#define HIST_N        128
#define HIST_PASSO_US 20000
typedef struct { int64_t t; float r; } marca_t;
static marca_t* s_hist = nullptr;              // PSRAM, so enquanto o app esta aberto
static int      s_hist_i = 0, s_hist_n = 0;

static void hist_zerar(void) { s_hist_i = 0; s_hist_n = 0; }

static void hist_por(int64_t t, float rumo_cont)
{
  if (!s_hist) { return; }
  if (s_hist_n > 0) {
    const marca_t& u = s_hist[(s_hist_i + HIST_N - 1) % HIST_N];
    if (t - u.t < HIST_PASSO_US) { return; }
  }
  s_hist[s_hist_i] = { t, rumo_cont };
  s_hist_i = (s_hist_i + 1) % HIST_N;
  if (s_hist_n < HIST_N) { ++s_hist_n; }
}

// false: o instante e mais velho que o historico (o pacote nao serve).
static bool rumo_em(int64_t t, float* out)
{
  if (!s_hist || s_hist_n == 0) { return false; }
  int k = (s_hist_i + HIST_N - 1) % HIST_N;
  if (t >= s_hist[k].t) { *out = norm360(s_hist[k].r); return true; }
  for (int n = 1; n < s_hist_n; ++n) {
    const int j = (k + HIST_N - 1) % HIST_N;
    if (s_hist[j].t <= t) {
      const marca_t& a = s_hist[j];
      const marca_t& b = s_hist[k];
      const float f = (float)(t - a.t) / (float)(b.t - a.t);
      *out = norm360(a.r + f * (b.r - a.r));
      return true;
    }
    k = j;
  }
  return false;
}

// ---------------------------------------------------------------------------
// DIAGNOSTICO DO RUMO (console 'radar diag')
// ---------------------------------------------------------------------------
// A seta "enlouquecendo" com um toque leve tem dois culpados possiveis que,
// na tela, parecem iguais: LIXO entrando como giro (um quadro do FIFO lido
// desalinhado vira centenas de graus/s por uma amostra) ou DERIVA (vies mal
// medido, a seta escorrega). O resumo a cada 100 ms separa os dois: lixo
// aparece como 'pico'/'salto' e contadores do FIFO; deriva, como rumo mudando
// com o giro bruto pequeno. Liga pelo console (outra tarefa: so a bandeira);
// quem conta e relata e a tarefa de interface, no mesmo passo do IMU.
// Nivel 1: resumo. Nivel 2: tambem cada amostra suspeita, com os bytes.
#define DIAG_PICO_DPS   500.0f   // giro bruto acima disso em qualquer eixo: a mao nao faz
#define DIAG_SALTO_DPS  250.0f   // mudanca entre amostras de 5 ms: 50.000 graus/s^2
static volatile uint8_t s_diag = 0;
typedef struct {
  uint32_t amostras, picos, saltos;
  float    gmax[3];          // dps bruto, maior modulo por eixo na janela
  float    wv_max;           // dps em volta da vertical (corrigido), maior modulo
  float    rumo_ini;         // s_rumo_cont no inicio da janela
  bool     tem_ini;
} diag_t;
static diag_t   s_dg;
static float    s_dg_ant[3];
static bool     s_dg_tem_ant = false;
static uint32_t s_dg_t = 0, s_dg_logs_s = 0, s_dg_logs_n = 0;

static void radar_diag(int nivel)
{
  s_diag = (uint8_t)(nivel < 0 ? 0 : nivel > 2 ? 2 : nivel);
}

static void diag_amostra(const float g[3])
{
  if (!s_diag) { return; }
  ++s_dg.amostras;
  bool pico = false, salto = false;
  for (int i = 0; i < 3; ++i) {
    const float m = fabsf(g[i]);
    if (m > s_dg.gmax[i]) { s_dg.gmax[i] = m; }
    if (m > DIAG_PICO_DPS) { pico = true; }
    if (s_dg_tem_ant && fabsf(g[i] - s_dg_ant[i]) > DIAG_SALTO_DPS) { salto = true; }
  }
  if (pico) { ++s_dg.picos; }
  if (salto) { ++s_dg.saltos; }
  if ((pico || salto) && s_diag >= 2) {
    // No maximo 5 por segundo: um FIFO desalinhado da lixo em toda amostra.
    const uint32_t s = (uint32_t)(esp_timer_get_time() / 1000000);
    if (s != s_dg_logs_s) { s_dg_logs_s = s; s_dg_logs_n = 0; }
    if (s_dg_logs_n++ < 5) {
      // O quadro do FIFO que gerou a amostra (o driver guarda o ultimo).
      tab5_imu_fifo_diag_t f;
      tab5_imu_fifo_diag(&f, false);
      char hex[3 * 21 + 1] = "";
      for (int i = 0; i < f.quadro_tam && i < (int)sizeof(f.quadro); ++i) {
        snprintf(hex + 3 * i, 4, "%02X ", f.quadro[i]);
      }
      ESP_LOGW(TAG, "diag %s: g %+.1f %+.1f %+.1f (antes %+.1f %+.1f %+.1f) quadro [%s]",
               pico ? "PICO" : "SALTO", (double)g[0], (double)g[1], (double)g[2],
               (double)s_dg_ant[0], (double)s_dg_ant[1], (double)s_dg_ant[2], hex);
    }
  }
  memcpy(s_dg_ant, g, sizeof(s_dg_ant));
  s_dg_tem_ant = true;
}

// ---------------------------------------------------------------------------
// IMU - a conta do rumo (igual para o FIFO e para o caminho simples)
// ---------------------------------------------------------------------------
static void calib_zerar(void)
{
  s_calib_t = 0;
  s_calib_na = 0;
  s_calib_anorma = 0;
  for (int i = 0; i < 3; ++i) { s_calib_soma[i] = s_calib_soma2[i] = s_calib_asoma[i] = 0; }
}

static void recomecar(void)
{
  s_fase = FASE_CALIB;              // antes de tudo: o ouvinte para de enfileirar
  calib_zerar();
  s_parado_t = 0;
  s_rumo = 0;
  s_rumo_cont = 0;
  s_giro_dps = 0;
  s_t_us = 0;
  for (int i = 0; i < 3; ++i) { s_escala[i] = ajustes_giro_escala(i); s_esc_proj[i] = 0; }
  hist_zerar();
  memset(s_dwell_ms, 0, sizeof(s_dwell_ms));
  memset(s_alvos, 0, sizeof(s_alvos));
  s_n_rank = 0;
  s_sel_tem = false;
  s_busca = false;
  s_novos = 0;
  s_radar_sujo = true;
  if (s_fila) { xQueueReset(s_fila); }
}

static void normalizar(float v[3])
{
  const float m = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (m > 1e-6f) { for (int i = 0; i < 3; ++i) { v[i] /= m; } }
}

// A calibracao: so soma enquanto o aparelho esta parado DE VERDADE. Devolve
// true quando terminou (vies e vertical de partida medidos).
static bool calibrar(const float g[3], const float* a, float dt)
{
  // Mexeu? Comparado com a media ate aqui (nao com zero: o vies do chip pode
  // passar de 1 dps sozinho). Antes de CALIB_PREVIA_S a media ainda nao vale.
  if (s_calib_t >= CALIB_PREVIA_S) {
    bool mexeu = false;
    for (int i = 0; i < 3 && !mexeu; ++i) {
      mexeu = fabsf(g[i] - s_calib_soma[i] / s_calib_t) > CALIB_DESVIO_DPS;
    }
    if (!mexeu && a && s_calib_na > 0) {
      const float n = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
      mexeu = fabsf(n - s_calib_anorma / (float)s_calib_na) > CALIB_ACEL_G;
    }
    if (mexeu) { calib_zerar(); return false; }
  }
  for (int i = 0; i < 3; ++i) {
    s_calib_soma[i]  += g[i] * dt;
    s_calib_soma2[i] += g[i] * g[i] * dt;
  }
  if (a) {
    for (int i = 0; i < 3; ++i) { s_calib_asoma[i] += a[i]; }
    s_calib_anorma += sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    ++s_calib_na;
  }
  s_calib_t += dt;
  if (s_calib_t < CALIB_S || s_calib_na < 10) { return false; }

  float ruido2 = 0;
  for (int i = 0; i < 3; ++i) {
    s_vies[i] = s_calib_soma[i] / s_calib_t;
    const float v = s_calib_soma2[i] / s_calib_t - s_vies[i] * s_vies[i];
    ruido2 += v > 0 ? v : 0;
  }
  s_calib_ruido = sqrtf(ruido2);
  // A vertical de partida e a MEDIA do acelerometro parado, nao a ultima
  // leitura: e dela que o giroscopio passa a carregar.
  for (int i = 0; i < 3; ++i) { s_u[i] = s_calib_asoma[i]; }
  normalizar(s_u);
  s_tem_u = true;
  // Orientacao de partida: a menor rotacao que leva a vertical medida ao z do
  // mundo. Ela nao tem componente em z, ou seja, rumo inicial ZERO.
  s_q[0] = 1.0f + s_u[2]; s_q[1] = s_u[1]; s_q[2] = -s_u[0]; s_q[3] = 0.0f;
  {
    const float m = sqrtf(s_q[0] * s_q[0] + s_q[1] * s_q[1] + s_q[2] * s_q[2]);
    if (m > 1e-3f) { for (int i = 0; i < 3; ++i) { s_q[i] /= m; } }
    else { s_q[0] = 0; s_q[1] = 1; s_q[2] = 0; }   // de cabeca para baixo: 180 em x
  }
  s_psi_ult = 0;
  s_parado_a = s_calib_anorma / (float)s_calib_na;
  s_g_ref = s_parado_a;
  ESP_LOGI(TAG, "vies %.3f %.3f %.3f dps, tremor %.2f dps, vertical %.2f %.2f %.2f, escala %.4f %.4f %.4f",
           (double)s_vies[0], (double)s_vies[1], (double)s_vies[2], (double)s_calib_ruido,
           (double)s_u[0], (double)s_u[1], (double)s_u[2],
           (double)s_escala[0], (double)s_escala[1], (double)s_escala[2]);
  return true;
}

// Uma amostra: g em graus/s, a em g (nullptr = esta amostra nao trouxe o
// acelerometro), dt em segundos, t = instante da amostra.
static void integrar(const float g[3], const float* a, float dt, int64_t t)
{
  if (dt <= 0) { return; }
  diag_amostra(g);

  // PARADO PARA O CSI, em qualquer fase (giro bruto: antes de calibrar ainda
  // nao ha vies, e o do chip fica abaixo do limiar).
  {
    const float gm = sqrtf(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
    const float na = a ? sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]) : 0.0f;
    const bool acel_mexeu = a && s_imovel_a > 0.0f && fabsf(na - s_imovel_a) > IMOVEL_ACEL_G;
    if (gm > IMOVEL_DPS || acel_mexeu) { s_imovel_s = 0; } else { s_imovel_s += dt; }
    if (a) { s_imovel_a = s_imovel_a > 0.0f ? s_imovel_a + 0.05f * (na - s_imovel_a) : na; }
  }

  // Antes de calibrar so existe a vertical do acelerometro, filtrada - serve
  // para o caminho sem FIFO e para a tela de espera.
  if (s_fase != FASE_VARRE && a) {
    float u[3] = { a[0], a[1], a[2] };
    normalizar(u);
    if (!s_tem_u) { memcpy(s_u, u, sizeof(s_u)); s_tem_u = true; }
    const float k = dt / (0.3f + dt);
    for (int i = 0; i < 3; ++i) { s_u[i] += k * (u[i] - s_u[i]); }
    normalizar(s_u);
  }

  if (s_fase == FASE_CALIB) {
    if (calibrar(g, a, dt)) {
      s_rumo = 0;
      s_rumo_cont = 0;
      s_parado_t = 0;
      for (int i = 0; i < 3; ++i) { s_esc_proj[i] = 0; }
      hist_zerar();
      s_fase = FASE_VARRE;
    }
    return;
  }
  if (s_fase != FASE_VARRE) { return; }

  const float gc[3] = { g[0] - s_vies[0], g[1] - s_vies[1], g[2] - s_vies[2] };
  const float na = a ? sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]) : 0.0f;

  // Vies que anda. O BMI270 esquenta na mao e o vies muda alguns decimos de
  // grau/s. Parado de verdade (os tres eixos quase zero E o acelerometro
  // quieto) por PARADO_S, o vies e puxado para a leitura atual. Um giro lento
  // de verdade (20 graus/s na varredura) esta muito acima do limiar.
  const bool quieto = fabsf(gc[0]) < PARADO_DPS && fabsf(gc[1]) < PARADO_DPS
                   && fabsf(gc[2]) < PARADO_DPS;
  if (quieto && (!a || fabsf(na - s_parado_a) < PARADO_ACEL_G)) {
    if (a && s_parado_t == 0) { s_parado_a = na; }
    s_parado_t += dt;
    if (s_parado_t >= PARADO_S) {
      const float k = dt / VIES_TAU_S;
      for (int i = 0; i < 3; ++i) { s_vies[i] += k * (g[i] - s_vies[i]); }
    }
  } else {
    s_parado_t = 0;
    if (a) { s_parado_a = na; }
  }

  // Giro corrigido (vies e escala de cada eixo), em rad/s.
  float w[3];
  for (int i = 0; i < 3; ++i) { w[i] = gc[i] * s_escala[i] * 0.017453293f; }

  // A vertical que a orientacao atual preve, no referencial do chip.
  {
    const float qw = s_q[0], qx = s_q[1], qy = s_q[2], qz = s_q[3];
    s_u[0] = 2.0f * (qx * qz - qw * qy);
    s_u[1] = 2.0f * (qy * qz + qw * qx);
    s_u[2] = 1.0f - 2.0f * (qx * qx + qy * qy);
  }

  // O giro em volta da vertical (dps): para a zona morta, a exibicao e o
  // CALIBRAR GIRO. Abaixo da zona morta ele e TIRADO do giro antes de integrar
  // - e o resto do vies, nao movimento.
  const float wv = w[0] * s_u[0] + w[1] * s_u[1] + w[2] * s_u[2];
  const float wv_dps = wv * 57.29578f;
  s_giro_dps += (dt / (0.15f + dt)) * (wv_dps - s_giro_dps);
  if (s_diag && fabsf(wv_dps) > s_dg.wv_max) { s_dg.wv_max = fabsf(wv_dps); }
  if (s_esc_modo) { for (int i = 0; i < 3; ++i) { s_esc_proj[i] += gc[i] * s_u[i] * dt; } }
  if (fabsf(wv_dps) < ZONA_MORTA_DPS) { for (int i = 0; i < 3; ++i) { w[i] -= wv * s_u[i]; } }

  // O acelerometro corrige so a INCLINACAO, devagar, e so quando mede
  // gravidade (perto de 1 g, sem giro forte): o termo a x u gira a vertical
  // prevista em direcao a medida, em volta de um eixo DEITADO - nao mexe no
  // rumo. A aceleracao da mao (andar, levantar) fica de fora; antes ela
  // entortava a vertical e todo giro dali em diante era projetado torto.
  if (a && na > 0.5f && fabsf(na - s_g_ref) < GRAV_ACEL_TOL_G) {
    const float wn = sqrtf(gc[0] * gc[0] + gc[1] * gc[1] + gc[2] * gc[2]) / GRAV_GIRO_DPS;
    const float k = (1.0f / GRAV_TAU_S) / (1.0f + wn * wn) / na;
    w[0] += k * (a[1] * s_u[2] - a[2] * s_u[1]);
    w[1] += k * (a[2] * s_u[0] - a[0] * s_u[2]);
    w[2] += k * (a[0] * s_u[1] - a[1] * s_u[0]);
  }

  // Integra a orientacao: q = q x exp(w.dt/2), exato para giro constante na
  // amostra de 5 ms.
  {
    const float tx = w[0] * dt, ty = w[1] * dt, tz = w[2] * dt;
    const float ang = sqrtf(tx * tx + ty * ty + tz * tz);
    float dw = 1.0f, f = 0.5f;
    if (ang > 1e-9f) { dw = cosf(0.5f * ang); f = sinf(0.5f * ang) / ang; }
    const float dx = tx * f, dy = ty * f, dz = tz * f;
    const float qw = s_q[0], qx = s_q[1], qy = s_q[2], qz = s_q[3];
    s_q[0] = qw * dw - qx * dx - qy * dy - qz * dz;
    s_q[1] = qw * dx + qx * dw + qy * dz - qz * dy;
    s_q[2] = qw * dy - qx * dz + qy * dw + qz * dx;
    s_q[3] = qw * dz + qx * dy - qy * dx + qz * dw;
    const float m = sqrtf(s_q[0] * s_q[0] + s_q[1] * s_q[1] + s_q[2] * s_q[2] + s_q[3] * s_q[3]);
    for (int i = 0; i < 4; ++i) { s_q[i] /= m; }
  }

  // O RUMO: a parte da orientacao que e giro em volta do z do mundo
  // (decomposicao "twist"), 2.atan2(qz, qw). Desdobrado para nao saltar na
  // volta completa.
  const float psi = 2.0f * atan2f(s_q[3], s_q[0]);
  float d = psi - s_psi_ult;
  while (d >  3.14159265f) { d -= 6.28318531f; }
  while (d < -3.14159265f) { d += 6.28318531f; }
  s_psi_ult = psi;
  s_rumo_cont += SINAL_GIRO * d * 57.29578f;
  s_rumo = norm360(s_rumo_cont);
  s_dwell_ms[bin_de(s_rumo)] += dt * 1000.0f;
  hist_por(t, s_rumo_cont);
}

// Fim do CALIBRAR GIRO. O aparelho deu N voltas inteiras (de referencia a
// referencia); o eixo que mais girou recebe a escala que fecha N x 360 exatos,
// descontado o que os outros eixos (com as escalas deles) contribuiram.
static void escala_concluir(void)
{
  s_esc_modo = false;
  s_esc_msg_ms = tab5_agora_ms();
  int k = 0;
  for (int i = 1; i < 3; ++i) { if (fabsf(s_esc_proj[i]) > fabsf(s_esc_proj[k])) { k = i; } }
  float outros = 0;
  for (int i = 0; i < 3; ++i) { if (i != k) { outros += s_esc_proj[i] * s_escala[i]; } }
  const float total = s_esc_proj[k] * s_escala[k] + outros;
  const int voltas = (int)lroundf(fabsf(total) / 360.0f);
  if (voltas < 1 || fabsf(s_esc_proj[k]) < 300.0f) {
    snprintf(s_esc_msg, sizeof(s_esc_msg), tr("calibração: gire ao menos 1 volta inteira"));
    return;
  }
  const float alvo = (total > 0 ? 360.0f : -360.0f) * (float)voltas;
  const float nova = (alvo - outros) / s_esc_proj[k];
  if (fabsf(nova / s_escala[k] - 1.0f) > ESCALA_TOL) {
    snprintf(s_esc_msg, sizeof(s_esc_msg), tr("calibração recusada: %.0f° não fecha %d volta%s"),
             (double)fabsf(total), voltas, voltas > 1 ? "s" : "");
    return;
  }
  ajustes_definir_giro_escala(k, nova);
  s_escala[k] = ajustes_giro_escala(k);
  snprintf(s_esc_msg, sizeof(s_esc_msg), tr("eixo %c: escala %.4f (%+.1f%%), %d volta%s"),
           "XYZ"[k], (double)s_escala[k], (double)((s_escala[k] - 1.0f) * 100.0f),
           voltas, voltas > 1 ? "s" : "");
  ESP_LOGI(TAG, "calibrar giro: %.1f graus medidos, %d voltas, eixo %c -> %.4f",
           (double)total, voltas, "xyz"[k], (double)s_escala[k]);
}

// ---------------------------------------------------------------------------
// IMU PELO FIFO DO BMI270 (o driver e hal/tab5_imu_fifo.cpp)
// ---------------------------------------------------------------------------
// O driver chama isto para cada amostra de giro, em ordem, com o horario dela.
static void fifo_amostra(const float g[3], const float* a, float dt, int64_t t, void*)
{
  integrar(g, a, dt, t);
}

// UMA leitura do FIFO por quadro de tela, na tarefa de interface. 'parado'
// (calibrando) deixa o driver conferir a ordem giro/acel.
static void fifo_passo(void)
{
  tab5_imu_fifo_ler(s_fase == FASE_CALIB, fifo_amostra, nullptr);
}

// O caminho simples, se o FIFO nao subiu: uma amostra por quadro pelo M5Unified.
static void imu_passo_simples(void)
{
  float a[3] = {0, 0, 0}, g[3] = {0, 0, 0};
  if (!tab5_imu_amostra(a, g)) { return; }  // sem amostra nova: nada a integrar
  const int64_t agora = esp_timer_get_time();
  float dt = s_t_us ? (float)(agora - s_t_us) * 1e-6f : 0.0f;
  s_t_us = agora;
  if (dt > 0.25f) { dt = 0; }               // a interface engasgou: nao inventa giro
  integrar(g, a, dt, agora);
}

static void imu_passo(void)
{
  if (tab5_imu_fifo_ligado()) { fifo_passo(); } else { imu_passo_simples(); }
}

// O resumo do diagnostico, a cada 100 ms (ver DIAGNOSTICO DO RUMO). 'mov' e
// quanto a seta andou na janela: com 'g|max|' de poucos graus/s e 'mov'
// grande, a seta esta andando sem o aparelho girar.
static void diag_relatar(uint32_t agora)
{
  if (!s_diag) { s_dg_t = 0; return; }
  if (!s_dg.tem_ini) { s_dg.rumo_ini = s_rumo_cont; s_dg.tem_ini = true; }
  if (s_dg_t == 0) { s_dg_t = agora; return; }
  if (agora - s_dg_t < 100) { return; }
  tab5_imu_fifo_diag_t f;
  tab5_imu_fifo_diag(&f, true);   // os contadores do FIFO tambem recomecam a janela
  ESP_LOGI(TAG, "diag f%d %3lums n%-3lu g|max| %5.1f %5.1f %5.1f wv %5.1f rumo %6.1f mov %+6.1f "
           "vies %+.2f %+.2f %+.2f u %+.2f %+.2f %+.2f dt %.3f fifo %s %lul %lub corte %lu vazio %lu "
           "ctrl %lu/%lu/%lu/%lu desc %lu cheio %lu pulos %lu pico %lu salto %lu",
           (int)s_fase, (unsigned long)(agora - s_dg_t), (unsigned long)s_dg.amostras,
           (double)s_dg.gmax[0], (double)s_dg.gmax[1], (double)s_dg.gmax[2], (double)s_dg.wv_max,
           (double)s_rumo, (double)(s_rumo_cont - s_dg.rumo_ini),
           (double)s_vies[0], (double)s_vies[1], (double)s_vies[2],
           (double)s_u[0], (double)s_u[1], (double)s_u[2], (double)(f.dt * 1000.0f),
           tab5_imu_fifo_ligado() ? (f.acel_primeiro ? "a+g" : "g+a") : "NAO",
           (unsigned long)f.lidas, (unsigned long)f.bytes, (unsigned long)f.cortes,
           (unsigned long)f.vazios, (unsigned long)f.ctrl[0], (unsigned long)f.ctrl[1],
           (unsigned long)f.ctrl[2], (unsigned long)f.ctrl[3], (unsigned long)f.desconhecidos,
           (unsigned long)f.cheios, (unsigned long)f.pulos, (unsigned long)s_dg.picos,
           (unsigned long)s_dg.saltos);
  memset(&s_dg, 0, sizeof(s_dg));
  s_dg.rumo_ini = s_rumo_cont;
  s_dg.tem_ini = true;
  s_dg_t = agora;
}

// ---------------------------------------------------------------------------
// BLE - o pacote entra por aqui
// ---------------------------------------------------------------------------
// Roda na tarefa da NimBLE: carimba a hora e enfileira, nada mais. O rumo
// daquele instante sai depois, do historico (rumo_em).
static void ouvir(const uint8_t addr[6], int8_t rssi)
{
  if (!s_ouvindo || (s_fase != FASE_VARRE && !s_busca)) { return; }
  relato_t r;
  r.t_us = esp_timer_get_time();
  memcpy(r.addr, addr, 6);
  r.rssi = rssi;
  r.fonte = FONTE_BLE;
  r.tipos = 0;
  xQueueSend(s_fila, &r, 0);     // cheia: descarta - um pacote a menos nao muda o radar
}

// WiFi: um registro do lote do farejo, na tarefa de eventos do esp_hosted. O
// RSSI e a MEDIA dos quadros daquele MAC no lote (menos tremor que um pacote
// BLE avulso); o horario, o meio do lote.
static void ouvir_wifi(const c6_farejo_reg_t* g, int64_t t_us)
{
  if (!s_ouvindo || (s_fase != FASE_VARRE && !s_busca)) { return; }
  relato_t r;
  r.t_us = t_us;
  memcpy(r.addr, g->mac, 6);
  r.rssi = g->rssi_med;
  r.fonte = FONTE_WIFI;
  r.tipos = g->tipos;
  xQueueSend(s_fila, &r, 0);
}

static bool mesmo(const alvo_t& a, const uint8_t addr[6], uint8_t fonte)
{
  return a.usado && a.fonte == fonte && memcmp(a.addr, addr, 6) == 0;
}

static alvo_t* achar_ou_criar(const uint8_t addr[6], uint8_t fonte)
{
  int livre = -1, menor = -1;
  for (int i = 0; i < ALVOS; ++i) {
    if (s_alvos[i].usado) {
      if (mesmo(s_alvos[i], addr, fonte)) { return &s_alvos[i]; }
      if (menor < 0 || s_alvos[i].total < s_alvos[menor].total) { menor = i; }
    } else if (livre < 0) {
      livre = i;
    }
  }
  // Cheio: cede o que menos amostras tem (um aparelho de passagem, de endereco
  // aleatorio). Quem anuncia sempre acumula e nao e desalojado.
  const int i = livre >= 0 ? livre : menor;
  if (i < 0) { return nullptr; }
  memset(&s_alvos[i], 0, sizeof(alvo_t));
  s_alvos[i].usado = true;
  s_alvos[i].fonte = fonte;
  memcpy(s_alvos[i].addr, addr, 6);
  return &s_alvos[i];
}

// Kalman de um estado: previsao (o sinal pode ter mudado KAL_Q por segundo
// desde o ultimo pacote), depois correcao pelo pacote novo, pesada pela
// incerteza de cada lado. Pacote isolado de -40 no meio de -70 move pouco;
// varios seguidos movem tudo.
static void busca_medir(int8_t rssi, int64_t t)
{
  const float z = (float)rssi;
  if (s_kt == 0) {
    s_kx = z;
    s_kp = KAL_R;
  } else {
    float dt = (float)(t - s_kt) * 1e-6f;
    if (dt < 0) { dt = 0; }
    s_kp += KAL_Q * dt;
    const float k = s_kp / (s_kp + KAL_R);
    s_kx += k * (z - s_kx);
    s_kp *= (1.0f - k);
  }
  s_kt = t;
  if (s_kx > s_kmax) { s_kmax = s_kx; }
  s_radar_sujo = true;
}

static void busca_zerar(void)
{
  s_kt = 0;
  s_kmax = -127;
  s_tend_i = s_tend_n = 0;
}

static void drenar(void)
{
  if (!s_fila) { return; }
  relato_t r;
  for (int n = 0; n < FILA_N && xQueueReceive(s_fila, &r, 0) == pdTRUE; ++n) {
    ++s_pac_cont;
    if (r.fonte == FONTE_WIFI) { ++s_wifi_reg_cont; }
    if (s_busca && s_sel_tem && r.fonte == s_sel_fonte && memcmp(r.addr, s_sel_addr, 6) == 0) {
      busca_medir(r.rssi, r.t_us);
    }
    if (s_fase != FASE_VARRE) { continue; }
    float rumo;
    if (!rumo_em(r.t_us, &rumo)) { continue; }   // mais velho que o historico
    alvo_t* a = achar_ou_criar(r.addr, r.fonte);
    if (!a) { continue; }
    a->tipos |= r.tipos;
    const int b = bin_de(rumo);
    a->cont[b]++;
    a->soma[b] += r.rssi;
    a->desl[b] += rumo - (float)b * GRAUS_BIN;   // 0..20: onde, dentro da fatia
    a->total++;
    ++s_novos;
  }
}

// A varredura do BLE dura VARREDURA_MS; quando acaba o proximo desenhar() a
// rearma. Sem isso o radar ficaria surdo depois de alguns segundos.
static void manter_varredura(uint32_t agora)
{
  if (s_fase == FASE_ESPERA && !s_busca) { return; }
  if (!tab5_ble_pronto() || tab5_ble_varrendo()) { return; }
  if (agora - s_t_varrer < 300) { return; }
  s_t_varrer = agora;
  tab5_ble_varrer(VARREDURA_MS);
}

// AS FONTES DO WIFI - farejo (alvos) e CSI (movimento), 1x/s. O farejo so
// enquanto o radar varre ou busca (receptor sempre ligado gasta); o CSI o
// tempo todo com o app aberto, e e na espera, parado, que ele mais serve.
// Com o WiFi pausado pelo botao o radio do C6 esta parado: nenhum dos dois.
static void manter_wifi(uint32_t agora)
{
  if (agora - s_t_wifi < 1000) { return; }
  s_t_wifi = agora;
  s_wifi_reg_s = s_wifi_reg_cont;
  s_wifi_reg_cont = 0;

  const bool radio = !s_wifi_pausado && tab5_wifi_radio_ativo() && tab5_wifi_c6_nosso();
  const bool quer_farejo = radio && (s_fase != FASE_ESPERA || s_busca) && tab5_farejo_c6_suporta();
  if (!s_farejo_estava) {
    if (quer_farejo && !s_farejo_nosso) {
      c6_farejo_cfg_t cfg = { };
      cfg.lote_ms = FAREJO_LOTE_MS;   // canais 0: fica no canal do radio
      s_farejo_nosso = tab5_farejo_ligar(&cfg);
    } else if (!quer_farejo && s_farejo_nosso) {
      tab5_farejo_desligar();
      s_farejo_nosso = false;
    }
  }

  const bool quer_csi = radio && (tab5_farejo_caps_c6() & C6_CAP_CSI);
  if (quer_csi && !s_csi_nosso)      { tab5_csi_ligar(TAB5_CSI_RADAR);    s_csi_nosso = true; }
  else if (!quer_csi && s_csi_nosso) { tab5_csi_desligar(TAB5_CSI_RADAR); s_csi_nosso = false; }
}

// O texto do CSI no canto do radar, e a cor. Devolve false se nao ha nada a
// mostrar (C6 sem CSI).
static bool csi_txt(char* out, size_t tam, uint16_t* cor)
{
  if (!s_csi_nosso) {
    if (s_wifi_pausado) { snprintf(out, tam, tr("movimento: WiFi pausado")); *cor = TEMA_TEXTO_3; return true; }
    return false;
  }
  tab5_csi_estado_t e;
  tab5_csi_estado(&e);
  *cor = TEMA_TEXTO_3;
  switch (e.fase) {
    case TAB5_CSI_SEM_C6:           return false;
    case TAB5_CSI_SEM_ROTEADOR:     snprintf(out, tam, tr("movimento: sem roteador")); break;
    case TAB5_CSI_APARELHO_MEXENDO: snprintf(out, tam, tr("movimento: apoie o Tab5")); break;
    case TAB5_CSI_APRENDENDO:
      snprintf(out, tam, e.por_s ? tr("movimento: aprendendo...") : tr("movimento: sem CSI"));
      break;
    case TAB5_CSI_MEDINDO: {
      static const char* const N[3] = { N_("parado"), N_("leve"), N_("FORTE") };
      snprintf(out, tam, tr("movimento: %s  x%.1f"), tr(N[e.nivel]), (double)e.razao);
      *cor = e.nivel == TAB5_CSI_FORTE ? TEMA_PERIGO : e.nivel == TAB5_CSI_LEVE ? TEMA_ALERTA : TEMA_SUCESSO;
      break;
    }
    default: return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// RESULTADO - o ajuste de cosseno
// ---------------------------------------------------------------------------
// Inversa de 3x3 pela adjunta. false: singular (fatias todas num arco curto
// demais - nao da para separar A de c e s).
static bool inverter3(const float m[3][3], float inv[3][3])
{
  const float c00 = m[1][1] * m[2][2] - m[1][2] * m[2][1];
  const float c01 = m[1][2] * m[2][0] - m[1][0] * m[2][2];
  const float c02 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
  const float det = m[0][0] * c00 + m[0][1] * c01 + m[0][2] * c02;
  if (fabsf(det) < 1e-6f) { return false; }
  const float d = 1.0f / det;
  inv[0][0] = c00 * d;
  inv[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * d;
  inv[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * d;
  inv[1][0] = c01 * d;
  inv[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * d;
  inv[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * d;
  inv[2][0] = c02 * d;
  inv[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * d;
  inv[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * d;
  return true;
}

// RSSI(t) = A + c.cos(t) + s.sen(t), por minimos quadrados ponderados sobre
// as medias de cada fatia. t e o ANGULO MEDIO das amostras daquela fatia, nao
// o centro dela: numa volta rapida ou com poucos pacotes, os pacotes de uma
// fatia podem ter caido todos perto de uma borda, e usar o centro erraria ate
// 10 graus naquela fatia. E o mesmo que
// A + B.cos(t - fi) com B = hipot(c, s) e fi = atan2(s, c): fi e a direcao, B
// e quanto o corpo faz de sombra. O peso de cada fatia e o numero de amostras
// (cada uma reduz o ruido da media), saturado em PESO_MAX.
//
// O ERRO: a covariancia do ajuste e sigma^2.(X'WX)^-1, com sigma estimado
// pelos residuos. A incerteza de fi e a do vetor (c, s) na direcao
// PERPENDICULAR a ele, dividida pelo comprimento B: um B grande e bem medido
// aponta firme; um B pequeno gira com qualquer ruido.
static void calcular(alvo_t& a)
{
  float th[BINS], m[BINS], w0[BINS], w[BINS];
  int n = 0;
  float mmax = -200.0f;
  for (int i = 0; i < BINS; ++i) {
    if (a.cont[i] == 0) { continue; }
    th[n] = ((float)i * GRAUS_BIN + a.desl[i] / (float)a.cont[i]) * 0.017453293f;
    m[n]  = (float)a.soma[i] / (float)a.cont[i];
    w0[n] = (float)a.cont[i] < PESO_MAX ? (float)a.cont[i] : PESO_MAX;
    w[n]  = w0[n];
    if (m[n] > mmax) { mmax = m[n]; }
    ++n;
  }
  a.cobertura = (float)n / (float)BINS;
  a.valido    = false;
  a.erro      = 180.0f;
  a.contraste = 0;
  a.rssi_pico = n ? mmax : -127.0f;
  if (n < VALIDO_MIN_FATIAS || a.total < VALIDO_MIN_AMOSTRAS) { return; }

  float beta[3] = {0, 0, 0}, inv[3][3];
  for (int volta = 0; volta < 2; ++volta) {
    float M[3][3] = {{0}}, v[3] = {0, 0, 0};
    for (int i = 0; i < n; ++i) {
      const float x[3] = { 1.0f, cosf(th[i]), sinf(th[i]) };
      for (int r = 0; r < 3; ++r) {
        v[r] += w[i] * x[r] * m[i];
        for (int c = 0; c < 3; ++c) { M[r][c] += w[i] * x[r] * x[c]; }
      }
    }
    if (!inverter3(M, inv)) { return; }
    for (int r = 0; r < 3; ++r) { beta[r] = inv[r][0] * v[0] + inv[r][1] * v[1] + inv[r][2] * v[2]; }
    if (volta == 1) { break; }
    // Huber: a fatia que fica muito longe da curva (um reflexo) pesa menos na
    // segunda passada.
    for (int i = 0; i < n; ++i) {
      const float r = fabsf(m[i] - (beta[0] + beta[1] * cosf(th[i]) + beta[2] * sinf(th[i])));
      w[i] = r > HUBER_DB ? w0[i] * HUBER_DB / r : w0[i];
    }
  }

  float soma_r2 = 0;
  for (int i = 0; i < n; ++i) {
    const float r = m[i] - (beta[0] + beta[1] * cosf(th[i]) + beta[2] * sinf(th[i]));
    soma_r2 += w[i] * r * r;
  }
  float s2 = soma_r2 / (float)(n - 3);
  if (s2 < SIGMA_MIN_DB * SIGMA_MIN_DB) { s2 = SIGMA_MIN_DB * SIGMA_MIN_DB; }

  const float B  = hypotf(beta[1], beta[2]);
  const float fi = atan2f(beta[2], beta[1]);
  const float sf = sinf(fi), cf = cosf(fi);
  const float var_perp = s2 * (sf * sf * inv[1][1] - 2.0f * sf * cf * inv[1][2] + cf * cf * inv[2][2]);
  float erro = B > 0.1f ? sqrtf(var_perp > 0 ? var_perp : 0) / B * 57.29578f : 180.0f;
  if (erro > 180.0f) { erro = 180.0f; }

  a.ang       = norm360(fi * 57.29578f);
  a.erro      = erro;
  a.contraste = B;
  // Virado para ele, o sinal e A + B - mas so ate 3 dB acima do que foi de
  // fato medido: com arco curto o cosseno extrapola alem do razoavel.
  a.rssi_pico = beta[0] + B < mmax + 3.0f ? beta[0] + B : mmax + 3.0f;
  a.valido    = B >= VALIDO_B_DB && B <= VALIDO_B_MAX_DB && erro <= VALIDO_ERRO_GRAUS;
}

static bool passa_filtro(const alvo_t& a)
{
  switch (s_filtro) {
    case FILTRO_TAGS:
      return a.fonte == FONTE_BLE && (a.classe == TAB5_BLE_RASTREADOR || a.classe == TAB5_BLE_BEACON);
    case FILTRO_WIFI:
      return a.fonte == FONTE_WIFI;
    default:
      return true;
  }
}

// Copia da lista de vistos do BLE o que ela sabe (nome, marca, classe, P1m).
static void atualizar_info(void)
{
  const int nv = tab5_ble_n_vistos();
  for (int i = 0; i < nv; ++i) {
    tab5_ble_visto_t v;
    if (!tab5_ble_visto(i, &v)) { continue; }
    for (int k = 0; k < ALVOS; ++k) {
      if (!mesmo(s_alvos[k], v.addr, FONTE_BLE)) { continue; }
      s_alvos[k].classe = v.classe;
      s_alvos[k].p1m    = v.p1m;
      memcpy(s_alvos[k].marca, v.marca, sizeof(s_alvos[k].marca));
      memcpy(s_alvos[k].nome,  v.nome,  sizeof(s_alvos[k].nome));
      break;
    }
  }
}

static void reconstruir(uint32_t agora)
{
  s_t_reconstruir = agora;
  atualizar_info();

  for (int i = 0; i < ALVOS; ++i) {
    if (s_alvos[i].usado) { calcular(s_alvos[i]); }
  }

  // Ranking: quem ja tem resultado sustentado primeiro, e dentro disso o de
  // sinal mais forte no pico. Insercao - sao no maximo 24.
  int n = 0;
  int ordem[ALVOS];
  for (int i = 0; i < ALVOS; ++i) {
    if (!s_alvos[i].usado || !passa_filtro(s_alvos[i]) || s_alvos[i].total < 2) { continue; }
    int j = n++;
    while (j > 0) {
      const alvo_t& p = s_alvos[ordem[j - 1]];
      const alvo_t& c = s_alvos[i];
      const bool c_antes = (c.valido != p.valido) ? c.valido : (c.rssi_pico > p.rssi_pico);
      if (!c_antes) { break; }
      ordem[j] = ordem[j - 1];
      --j;
    }
    ordem[j] = i;
  }
  s_n_rank = n < RANK_MAX ? n : RANK_MAX;
  for (int i = 0; i < s_n_rank; ++i) { s_rank[i] = ordem[i]; }

  if (s_novos) { s_radar_sujo = true; }
  s_novos = 0;
}

static const alvo_t* alvo_selecionado(void)
{
  if (!s_sel_tem) { return nullptr; }
  for (int i = 0; i < ALVOS; ++i) {
    if (mesmo(s_alvos[i], s_sel_addr, s_sel_fonte)) { return &s_alvos[i]; }
  }
  return nullptr;
}

// ---------------------------------------------------------------------------
// TEXTO
// ---------------------------------------------------------------------------
// WiFi: e roteador quem anuncia rede (beacon) ou fala como AP.
static bool wifi_eh_ap(const alvo_t& a) { return (a.tipos & (C6_FT_BEACON | C6_FT_DO_AP)) != 0; }

static uint16_t cor_da_classe(const alvo_t& a)
{
  if (a.fonte == FONTE_WIFI) { return wifi_eh_ap(a) ? TEMA_APP_CIANO : TEMA_APP_ROSA; }
  switch (a.classe) {
    case TAB5_BLE_RASTREADOR: return TEMA_APP_LARANJA;
    case TAB5_BLE_BEACON:     return TEMA_APP_AMARELO;
    case TAB5_BLE_MESHTASTIC: return TEMA_APP_VERDE;
    default:                  return TEMA_TEXTO_2;
  }
}

// Diferenca (-180..180] entre a direcao do alvo e para onde o aparelho aponta.
static float relativo(float ang, float rumo)
{
  float d = ang - rumo;
  while (d >  180.0f) { d -= 360.0f; }
  while (d <= -180.0f) { d += 360.0f; }
  return d;
}

// "40° à direita", "de frente"... relativo para ONDE O APARELHO ESTA VIRADO
// AGORA, que e o que a pessoa precisa para girar ate a etiqueta.
static void rumo_txt(float ang, float rumo, char* out, size_t tam)
{
  const float d = relativo(ang, rumo);
  const int q = ((int)(fabsf(d) + 2.5f) / 5) * 5;
  if      (q < 10)   { snprintf(out, tam, tr("de frente")); }
  else if (q >= 165) { snprintf(out, tam, tr("atrás")); }
  else if (d > 0)    { snprintf(out, tam, tr("%d° à direita"), q); }
  else               { snprintf(out, tam, tr("%d° à esquerda"), q); }
}

// WiFi pelo que o MAC FEZ (o C6 nao ve nome): anunciou rede = roteador;
// procurou rede ou falou com o roteador = aparelho. MAC "localmente
// administrado" (bit 1 do primeiro byte) e o aleatorio que celulares usam por
// privacidade - o mesmo celular troca de MAC de vez em quando.
static void nome_txt(const alvo_t& a, char* out, size_t tam)
{
  if (a.fonte == FONTE_WIFI) {
    const char* base = wifi_eh_ap(a) ? tr("WiFi roteador")
                     : (a.tipos & C6_FT_PROCURA) ? tr("WiFi procurando rede")
                     : (a.tipos & C6_FT_PARA_AP) ? tr("WiFi aparelho") : "WiFi";
    snprintf(out, tam, "%s%s  %02X:%02X", base, (a.addr[0] & 0x02) ? tr(" (MAC aleat.)") : "",
             a.addr[4], a.addr[5]);
    return;
  }
  const char* base = a.marca[0] ? a.marca : (a.nome[0] ? a.nome : tr("sem nome"));
  snprintf(out, tam, "%s  %02X:%02X", base, a.addr[1], a.addr[0]);
}

static void status_txt(char* l1, size_t t1, char* l2, size_t t2, uint16_t* cor)
{
  *cor = TEMA_TEXTO;
  l2[0] = 0;
  if (!tab5_imu_disponivel()) {
    snprintf(l1, t1, tr("IMU não respondeu"));
    *cor = TEMA_PERIGO;
    return;
  }
  if (tab5_ble_estado() == TAB5_BLE_FALHOU) {
    snprintf(l1, t1, tr("Bluetooth falhou"));
    snprintf(l2, t2, tr("o C6 não entregou o controlador"));
    *cor = TEMA_PERIGO;
    return;
  }
  if (s_busca) {
    snprintf(l1, t1, tr("Busca: ande e siga o bip"));
    snprintf(l2, t2, tr("%u pac/s   esquentou = mais perto"), (unsigned)s_pac_s);
    *cor = TEMA_APP_LARANJA;
    return;
  }
  if (s_esc_modo) {
    *cor = TEMA_DESTAQUE;
    if (s_fase == FASE_CALIB) {
      snprintf(l1, t1, tr("Calibrar giro: apoiado e parado..."));
      snprintf(l2, t2, tr("medindo o vies  %d%%   (toque aqui cancela)"), (int)(s_calib_t * 100.0f / CALIB_S));
    } else {
      snprintf(l1, t1, tr("Gire voltas inteiras e volte à marca"));
      snprintf(l2, t2, tr("girado %d°   ·   na marca, toque PRONTO"), (int)lroundf(fabsf(s_rumo_cont)));
    }
    return;
  }
  const uint32_t agora_ms = tab5_agora_ms();
  switch (s_fase) {
    case FASE_ESPERA:
      snprintf(l1, t1, tr("Segure o Tab5 à frente, braço esticado"));
      if (s_esc_msg[0] && agora_ms - s_esc_msg_ms < 20000) { snprintf(l2, t2, "%s", s_esc_msg); }
      else { snprintf(l2, t2, tr("COMEÇAR e fique parado 2 s · aqui: calibrar giro")); }
      break;
    case FASE_CALIB:
      snprintf(l1, t1, tr("Fique parado..."));
      snprintf(l2, t2, tr("medindo o giroscópio  %d%%"), (int)(s_calib_t * 100.0f / CALIB_S));
      *cor = TEMA_ALERTA;
      break;
    default: {
      int cob = 0;
      for (int i = 0; i < BINS; ++i) { if (s_dwell_ms[i] >= DWELL_VISITADA_MS) { ++cob; } }
      const bool rapido = fabsf(s_giro_dps) > GIRO_RAPIDO_DPS;
      if (!tab5_ble_pronto()) { snprintf(l1, t1, tr("Ligando o Bluetooth...")); *cor = TEMA_ALERTA; }
      else if (rapido)        { snprintf(l1, t1, tr("Mais devagar!"));           *cor = TEMA_APP_LARANJA; }
      else                    { snprintf(l1, t1, tr("Gire devagar no lugar (1 volta ≈ 20 s)")); }
      snprintf(l2, t2, tr("cobertura %d%%  giro %d°/s  %u pac/s%s"),
               cob * 100 / BINS, (int)lroundf(fabsf(s_giro_dps)), (unsigned)s_pac_s,
               tab5_imu_fifo_ligado() ? "" : tr("  (IMU sem FIFO)"));
      break;
    }
  }
}

// ---------------------------------------------------------------------------
// DESENHO
// ---------------------------------------------------------------------------
// Setor de anel (duas faixas de triangulos), com a convencao do app: graus
// HORARIOS a partir do topo. Nao uso fillArc do LovyanGFX: a origem dos
// angulos dele nao esta documentada e um erro ali espelharia a cobertura.
static void setor(M5Canvas& c, int cx, int cy, float r0, float r1, float g0, float g1, uint16_t cor)
{
  int ax, ay, bx, by, cx2, cy2, dx, dy;
  ponto(cx, cy, r1, g0, &ax, &ay);
  ponto(cx, cy, r1, g1, &bx, &by);
  ponto(cx, cy, r0, g1, &cx2, &cy2);
  ponto(cx, cy, r0, g0, &dx, &dy);
  c.fillTriangle(ax, ay, bx, by, cx2, cy2, cor);
  c.fillTriangle(ax, ay, cx2, cy2, dx, dy, cor);
}

// Cunha do centro ate o raio r, de g0 a g1, em passos de 5 graus para a borda
// sair curva (um triangulo so viraria corda).
static void cunha(M5Canvas& c, int cx, int cy, float r, float g0, float g1, uint16_t cor)
{
  for (float g = g0; g < g1; g += 5.0f) {
    const float gf = g + 5.0f < g1 ? g + 5.0f : g1;
    int ax, ay, bx, by;
    ponto(cx, cy, r, g, &ax, &ay);
    ponto(cx, cy, r, gf, &bx, &by);
    c.fillTriangle(cx, cy, ax, ay, bx, by, cor);
  }
}

// Distancia -> raio, em escala LOGARITMICA: 1 m fica a 20%, 3 m a 40%, 10 m a
// 70% e 30 m na borda. Perto e onde a pessoa procura, e onde o erro de
// distancia importa menos em pixels.
static float raio_da_distancia(float m, int R)
{
  const float f = log10f(1.0f + m) / log10f(31.0f);
  return (f > 1.0f ? 1.0f : f) * (float)R;
}

static int p1m_de(const alvo_t& a)
{
  if (a.fonte == FONTE_WIFI) { return TAB5_SINAL_P1M_WIFI; }
  return a.p1m ? a.p1m : TAB5_SINAL_P1M_BLE;
}

static float distancia_do_alvo(const alvo_t& a)
{
  return tab5_sinal_distancia_m((int)lroundf(a.rssi_pico), p1m_de(a));
}

static void ponteiro(M5Canvas& c, int cx, int cy, float R, float graus, float esp, uint16_t cor)
{
  int px, py, bx, by, b2x, b2y;
  ponto(cx, cy, R, graus, &px, &py);
  ponto(cx, cy, R - 34.0f, graus - 5.0f, &bx, &by);
  ponto(cx, cy, R - 34.0f, graus + 5.0f, &b2x, &b2y);
  tab5_linha_grossa(c, cx, cy, px, py, esp, cor);
  c.fillTriangle(px, py, bx, by, b2x, b2y, cor);
}

static void radar_desenhar(M5Canvas& c, int R)
{
  const int cx = c.width() / 2, cy = c.height() / 2;
  c.fillSprite(TEMA_FUNDO);

  // A cunha de incerteza do selecionado: mais escura, por baixo de tudo.
  const alvo_t* sel = alvo_selecionado();
  if (sel && sel->valido) {
    cunha(c, cx, cy, (float)R, sel->ang - sel->erro, sel->ang + sel->erro, c.color565(46, 40, 20));
  }

  // Cobertura: as fatias onde o aparelho ja esteve virado.
  const uint16_t verde = c.color565(0, 150, 80);
  const uint16_t cinza = TEMA_SUPERFICIE_ALTA;
  for (int i = 0; i < BINS; ++i) {
    const float g0 = (float)i * GRAUS_BIN + 1.0f;
    setor(c, cx, cy, (float)R + 8.0f, (float)R + 18.0f, g0, g0 + GRAUS_BIN - 2.0f,
          s_dwell_ms[i] >= DWELL_VISITADA_MS ? verde : cinza);
  }

  // Aneis de distancia.
  static const float ANEIS[4] = { 1.0f, 3.0f, 10.0f, 30.0f };
  const uint16_t linha = TEMA_LINHA;
  tab5_texto(c, 1.8f);
  c.setTextDatum(middle_left);
  c.setTextColor(TEMA_TEXTO_3, TEMA_FUNDO);
  for (int k = 0; k < 4; ++k) {
    const int r = (int)raio_da_distancia(ANEIS[k], R);
    c.drawCircle(cx, cy, r, k == 3 ? TEMA_TEXTO_3 : linha);
    char t[8];
    snprintf(t, sizeof(t), "%d m", (int)ANEIS[k]);
    int tx, ty;
    ponto(cx, cy, (float)r, 45.0f, &tx, &ty);
    c.drawString(t, tx + 4, ty);
  }
  c.drawFastHLine(cx - R, cy, 2 * R, linha);
  c.drawFastVLine(cx, cy - R, 2 * R, linha);

  tab5_texto(c, 2);
  c.setTextDatum(middle_center);
  c.setTextColor(TEMA_TEXTO_2, TEMA_FUNDO);
  c.drawString(tr("início"), cx, cy - R - 28);

  // Os aparelhos com resultado sustentado. O numero e o da linha na lista.
  int sel_x = -1, sel_y = -1;
  for (int i = 0; i < s_n_rank; ++i) {
    const alvo_t& a = s_alvos[s_rank[i]];
    if (!a.valido) { continue; }
    int x, y;
    ponto(cx, cy, raio_da_distancia(distancia_do_alvo(a), R), a.ang, &x, &y);
    const bool eh_sel = (&a == sel);
    if (eh_sel) { sel_x = x; sel_y = y; }
    const int rb = eh_sel ? 20 : 15;
    c.fillCircle(x, y, rb, cor_da_classe(a));
    if (eh_sel) { c.drawCircle(x, y, rb + 4, TEMA_TEXTO); }
    char t[4];
    snprintf(t, sizeof(t), "%d", i + 1);
    tab5_texto(c, 2.2f);
    c.setTextDatum(middle_center);
    // tinta escura sobre a cor da classe (fundo claro): fica preta
    c.setTextColor(TFT_BLACK, cor_da_classe(a));
    c.drawString(t, x, y);
  }
  if (sel_x >= 0) { c.drawLine(cx, cy, sel_x, sel_y, TEMA_TEXTO); }

  // O ponteiro: para onde o aparelho esta virado AGORA.
  if (s_fase == FASE_VARRE) { ponteiro(c, cx, cy, (float)R, s_rumo, 4.0f, TEMA_ALERTA); }
  c.fillCircle(cx, cy, 9, TEMA_TEXTO);

  // Cantos de baixo: o movimento pelo CSI e o que o WiFi esta ouvindo.
  char t[48];
  uint16_t cor;
  tab5_texto(c, 2.0f);
  if (csi_txt(t, sizeof(t), &cor)) {
    c.setTextDatum(bottom_left);
    c.setTextColor(cor, TEMA_FUNDO);
    c.drawString(t, 6, c.height() - 4);
  }
  if (s_farejo_nosso || s_farejo_estava) {
    snprintf(t, sizeof(t), "WiFi %u/s", (unsigned)s_wifi_reg_s);
    c.setTextDatum(bottom_right);
    c.setTextColor(TEMA_APP_CIANO, TEMA_FUNDO);
    c.drawString(t, c.width() - 6, c.height() - 4);
  }
}

// Frio (azul) -> quente (vermelho), em 0..1.
static uint16_t cor_calor(M5Canvas& c, float f)
{
  if (f < 0) { f = 0; }
  if (f > 1) { f = 1; }
  return c.color565((uint8_t)(40 + 215 * f), (uint8_t)(90 + 60 * (1.0f - fabsf(2.0f * f - 1.0f))),
                    (uint8_t)(230 * (1.0f - f)));
}

static float calor_de(float dbm) { return (dbm - BUSCA_FRIO_DBM) / (BUSCA_QUENTE_DBM - BUSCA_FRIO_DBM); }

// A tela da BUSCA, no lugar do radar (mesmo sprite).
static void busca_desenhar(M5Canvas& c)
{
  const int W = c.width(), H = c.height(), cx = W / 2;
  c.fillSprite(TEMA_FUNDO);
  const alvo_t* a = alvo_selecionado();
  char t[64];

  tab5_texto(c, 2.6f);
  c.setTextDatum(top_center);
  c.setTextColor(TEMA_TEXTO_2, TEMA_FUNDO);
  if (a) { nome_txt(*a, t, sizeof(t)); } else { snprintf(t, sizeof(t), tr("alvo")); }
  c.drawString(t, cx, 8);

  const int64_t agora = esp_timer_get_time();
  if (s_kt == 0) {
    tab5_texto(c, 3.0f);
    c.setTextDatum(middle_center);
    c.setTextColor(TEMA_TEXTO_3, TEMA_FUNDO);
    c.drawString(tr("esperando o primeiro pacote..."), cx, H / 2);
    return;
  }
  const bool mudo = agora - s_kt > BUSCA_MUDO_US;
  const float f = calor_de(s_kx);

  // O numero grande.
  tab5_texto(c, 7.0f);
  c.setTextDatum(top_center);
  c.setTextColor(mudo ? TEMA_TEXTO_3 : cor_calor(c, f), TEMA_FUNDO);
  snprintf(t, sizeof(t), "%d dBm", (int)lroundf(s_kx));
  c.drawString(t, cx, 56);

  // A barra: 12 gomos de frio a quente, acesos ate o sinal atual; o traco
  // branco e o maximo desta busca.
  const int bx = 24, bw = W - 48, by = 200, bh = 56, gomos = 12, vao = 6;
  const int gw = (bw - (gomos - 1) * vao) / gomos;
  for (int i = 0; i < gomos; ++i) {
    const float fi = ((float)i + 0.5f) / (float)gomos;
    const uint16_t cor = (fi <= f && !mudo) ? cor_calor(c, fi) : TEMA_SUPERFICIE_ALTA;
    c.fillRoundRect(bx + i * (gw + vao), by, gw, bh, 6, cor);
  }
  float fm = calor_de(s_kmax);
  if (fm < 0) { fm = 0; }
  if (fm > 1) { fm = 1; }
  const int mx = bx + (int)(fm * (float)bw);
  c.fillRect(mx - 2, by - 10, 4, bh + 20, TEMA_TEXTO);

  // Tendencia: o sinal agora contra o de 2 s atras.
  char tend_txt[32];
  snprintf(tend_txt, sizeof(tend_txt), tr("estável"));
  uint16_t tcor = TEMA_TEXTO_2;
  if (mudo) {
    snprintf(tend_txt, sizeof(tend_txt), tr("sem sinal há %d s"), (int)((agora - s_kt) / 1000000));
    tcor = TEMA_TEXTO_3;
  } else if (s_tend_n >= TEND_N) {
    const float d = s_kx - s_tend[s_tend_i];   // a foto mais velha e a proxima a ser trocada
    if      (d >  2.0f) { snprintf(tend_txt, sizeof(tend_txt), tr("esquentando ↑")); tcor = TEMA_APP_LARANJA; }
    else if (d < -2.0f) { snprintf(tend_txt, sizeof(tend_txt), tr("esfriando ↓"));   tcor = TEMA_DESTAQUE; }
  }
  tab5_texto(c, 3.4f);
  c.setTextDatum(top_center);
  c.setTextColor(tcor, TEMA_FUNDO);
  c.drawString(tend_txt, cx, by + bh + 24);

  char dist[16];
  tab5_sinal_distancia_txt((int)lroundf(s_kx), a ? p1m_de(*a) : TAB5_SINAL_P1M_BLE, dist, sizeof(dist));
  snprintf(t, sizeof(t), tr("%s   ·   máximo %d dBm"), dist, (int)lroundf(s_kmax));
  tab5_texto(c, 2.4f);
  c.setTextColor(TEMA_TEXTO_2, TEMA_FUNDO);
  c.drawString(t, cx, by + bh + 80);

  // A seta, se o radar ja achou o lado: relativa ao aparelho (para cima = a
  // frente dele agora).
  const int ay = by + bh + 130;
  const int ar = (H - ay - 16) / 2;
  if (a && a->valido && s_fase == FASE_VARRE && ar > 40) {
    const int acy = ay + ar;
    const float d = relativo(a->ang, s_rumo);
    c.drawCircle(cx, acy, ar, TEMA_LINHA);
    cunha(c, cx, acy, (float)ar, d - a->erro, d + a->erro, c.color565(46, 40, 20));
    ponteiro(c, cx, acy, (float)ar, d, 6.0f, TEMA_APP_LARANJA);
    c.fillCircle(cx, acy, 7, TEMA_TEXTO);
  } else if (ar > 20) {
    tab5_texto(c, 2.2f);
    c.setTextDatum(middle_center);
    c.setTextColor(TEMA_TEXTO_3, TEMA_FUNDO);
    c.drawString(tr("gire uma volta no radar para ter a seta"), cx, ay + ar);
  }
}

static void cabecalho_desenhar(M5Canvas& c, int w, const char* l1, const char* l2, uint16_t cor1)
{
  c.fillSprite(TEMA_FUNDO);
  tab5_texto(c, 3.0f);
  c.setTextDatum(top_left);
  c.setTextColor(cor1, TEMA_FUNDO);
  c.drawString(l1, 16, 10);
  tab5_texto(c, 2.4f);
  c.setTextColor(TEMA_TEXTO_2, TEMA_FUNDO);
  c.drawString(l2, 16, 58);

  const int bw = botao_l(w);
  const char* r1 = s_fase == FASE_ESPERA ? tr("COMEÇAR")
                 : s_fase == FASE_CALIB  ? tr("PARADO...")
                 : s_esc_modo            ? tr("PRONTO") : tr("REFAZER");
  const uint16_t c1 = s_fase == FASE_CALIB ? TEMA_TEXTO_3
                    : s_fase == FASE_ESPERA ? TEMA_SUCESSO
                    : s_esc_modo ? TEMA_DESTAQUE : TEMA_APP_LARANJA;
  tab5_botao(c, botao_x(w, 0), BTN_Y, bw, BTN_H, r1, c1);
  static const char* const FILTRO_TXT[FILTRO_N] = { N_("TODOS"), N_("SÓ TAGS"), N_("SÓ WiFi") };
  tab5_botao(c, botao_x(w, 1), BTN_Y, bw, BTN_H, tr(FILTRO_TXT[s_filtro]), TEMA_DESTAQUE);
  tab5_botao(c, botao_x(w, 2), BTN_Y, bw, BTN_H, s_busca ? tr("VOLTAR") : tr("BUSCAR"),
             s_busca ? TEMA_APP_LARANJA : (s_sel_tem ? TEMA_ALERTA : TEMA_TEXTO_3));
  const bool ativo = tab5_wifi_radio_ativo();
  const char* wtxt = s_wifi_pausado ? "WiFi OFF" : (ativo ? "WiFi ON" : tr("sem WiFi"));
  const uint16_t wcor = s_wifi_pausado ? TEMA_APP_LARANJA : (ativo ? TEMA_DESTAQUE : TEMA_TEXTO_3);
  tab5_botao(c, botao_x(w, 3), BTN_Y, bw, BTN_H, wtxt, wcor);
}

typedef struct {
  char     t1[48];
  char     t2[80];
  uint16_t cor;
  bool     valido;
  bool     sel;
} linha_t;

static int montar_linhas(linha_t* out, int max)
{
  const int n = s_n_rank < max ? s_n_rank : max;
  for (int i = 0; i < n; ++i) {
    const alvo_t& a = s_alvos[s_rank[i]];
    linha_t& l = out[i];
    nome_txt(a, l.t1, sizeof(l.t1));
    l.cor    = a.valido ? cor_da_classe(a) : TEMA_TEXTO_3;
    l.valido = a.valido;
    l.sel    = s_sel_tem && mesmo(a, s_sel_addr, s_sel_fonte);
    if (a.valido) {
      char dir[24], dist[16];
      rumo_txt(a.ang, s_rumo, dir, sizeof(dir));
      tab5_sinal_distancia_txt((int)lroundf(a.rssi_pico), p1m_de(a), dist, sizeof(dist));
      snprintf(l.t2, sizeof(l.t2), tr("%s ±%d° · %s · %d dBm"), dir, (int)lroundf(a.erro), dist,
               (int)lroundf(a.rssi_pico));
    } else {
      snprintf(l.t2, sizeof(l.t2), tr("medindo · %u amostras · cobertura %d%%"),
               (unsigned)a.total, (int)lroundf(a.cobertura * 100.0f));
    }
  }
  return n;
}

static void lista_desenhar(M5Canvas& c, int w, int h, const linha_t* ls, int n)
{
  c.fillSprite(TEMA_FUNDO);
  if (n == 0) {
    tab5_texto(c, 2.6f);
    c.setTextDatum(middle_center);
    c.setTextColor(TEMA_TEXTO_3, TEMA_FUNDO);
    c.drawString(s_fase == FASE_VARRE ? tr("nenhum aparelho ainda - gire devagar")
                                      : tr("os aparelhos aparecem aqui"), w / 2, h / 2);
    return;
  }
  for (int i = 0; i < n; ++i) {
    const linha_t& l = ls[i];
    const int y = i * LINHA_H;
    const uint16_t fundo = l.sel ? TEMA_DESTAQUE_SUAVE : ((i & 1) ? TEMA_SUPERFICIE : TEMA_FUNDO);
    c.fillRect(0, y, w, LINHA_H, fundo);
    c.fillCircle(40, y + LINHA_H / 2, 22, l.cor);
    char num[4];
    snprintf(num, sizeof(num), "%d", i + 1);
    tab5_texto(c, 2.6f);
    c.setTextDatum(middle_center);
    // tinta escura sobre a cor da classe (fundo claro): fica preta
    c.setTextColor(TFT_BLACK, l.cor);
    c.drawString(num, 40, y + LINHA_H / 2);

    tab5_texto(c, 2.8f);
    c.setTextDatum(top_left);
    c.setTextColor(TEMA_TEXTO, fundo);
    c.drawString(l.t1, 82, y + 8);
    tab5_texto(c, 2.2f);
    c.setTextColor(l.valido ? TEMA_TEXTO_2 : TEMA_TEXTO_3, fundo);
    c.drawString(l.t2, 82, y + 40);
  }
}

// ---------------------------------------------------------------------------
// SPRITES
// ---------------------------------------------------------------------------
static void liberar_sprites(void)
{
  tab5_sprite_soltar(&s_cab);
  tab5_sprite_soltar(&s_radar);
  tab5_sprite_soltar(&s_lista);
  s_geo_l = s_geo_a = 0;
}

static bool garantir_sprites(lgfx::LovyanGFX& d, const area_t& a)
{
  if (s_cab && s_radar && (s_geo_l == a.largura && s_geo_a == a.altura)) { return true; }
  liberar_sprites();
  const geo_t g = geometria(a);
  s_cab   = tab5_sprite_novo(&d, a.largura, CAB_H);
  s_radar = tab5_sprite_novo(&d, g.radar_l, g.radar_l);
  if (g.lista_a > 0) { s_lista = tab5_sprite_novo(&d, a.largura, g.lista_a); }
  s_geo_l = a.largura;
  s_geo_a = a.altura;
  s_sig_cab[0] = s_sig_lista[0] = 0;
  s_radar_sujo = true;
  return s_cab && s_radar && (g.lista_a == 0 || s_lista);
}

// ---------------------------------------------------------------------------
// BUSCA - bip e tendencia (tarefa de interface: o bip fala I2C com o codec)
// ---------------------------------------------------------------------------
static void busca_passo(uint32_t agora)
{
  if (!s_busca || s_kt == 0) { return; }
  if (agora - s_t_tend >= 250) {
    s_t_tend = agora;
    s_tend[s_tend_i] = s_kx;
    s_tend_i = (s_tend_i + 1) % TEND_N;
    if (s_tend_n < TEND_N) { ++s_tend_n; }
    s_radar_sujo = true;
  }
  if (esp_timer_get_time() - s_kt > BUSCA_MUDO_US) { return; }
  // Frio: um bip grave a cada ~1,2 s. Quente: agudo e quase continuo. A
  // curva e quadratica para a diferenca aparecer onde importa, no fim.
  float f = calor_de(s_kx);
  if (f < 0) { f = 0; }
  if (f > 1) { f = 1; }
  const uint32_t intervalo = 70 + (uint32_t)(1130.0f * (1.0f - f) * (1.0f - f));
  if (agora - s_t_bip >= intervalo) {
    s_t_bip = agora;
    sistema_beep(500.0f + 1300.0f * f, 30);
  }
}

static void busca_alternar(void)
{
  if (s_busca) { s_busca = false; s_radar_sujo = true; return; }
  if (!s_sel_tem) { return; }
  busca_zerar();
  s_busca = true;
  s_radar_sujo = true;
}

// ---------------------------------------------------------------------------
// CICLO DE VIDA
// ---------------------------------------------------------------------------
static bool ao_abrir(void)
{
  s_fila = xQueueCreateWithCaps(FILA_N, sizeof(relato_t), MALLOC_CAP_SPIRAM);   // nenhuma ISR usa: PSRAM
  s_hist = (marca_t*)heap_caps_malloc(HIST_N * sizeof(marca_t), MALLOC_CAP_SPIRAM);
  if (!s_fila || !s_hist) {
    if (s_fila) { vQueueDeleteWithCaps(s_fila); s_fila = nullptr; }
    if (s_hist) { heap_caps_free(s_hist); s_hist = nullptr; }
    return false;
  }

  s_fase = FASE_ESPERA;
  memset(s_alvos, 0, sizeof(s_alvos));
  memset(s_dwell_ms, 0, sizeof(s_dwell_ms));
  hist_zerar();
  s_n_rank = 0;
  s_sel_tem = false;
  s_busca = false;
  busca_zerar();
  s_tem_u = false;
  s_t_us = 0;
  s_rumo = 0;
  s_rumo_cont = 0;
  s_giro_dps = 0;
  s_novos = 0;
  s_t_varrer = 0;
  s_t_reconstruir = 0;
  s_pac_cont = s_pac_s = 0;
  s_wifi_pausado = false;
  s_sig_cab[0] = s_sig_lista[0] = 0;
  s_radar_sujo = true;
  s_esc_modo = false;
  s_esc_msg[0] = 0;
  for (int i = 0; i < 3; ++i) { s_escala[i] = ajustes_giro_escala(i); }

  if (!tab5_imu_fifo_ligar(nullptr)) { ESP_LOGW(TAG, "sem FIFO do BMI270 - rumo pelo caminho simples"); }

  // O Bluetooth e escolha do usuario (Ajustes). Este app so o liga se
  // estava desligado - e devolve ao fechar, para abrir o radar nao deixar o
  // rádio ligado para sempre.
  s_bt_estava = ajustes_bluetooth();
  if (!s_bt_estava) { sistema_bluetooth(true); }

  s_farejo_nosso = false;
  s_farejo_estava = tab5_farejo_ativo();   // ligado por outro (console): so ouve
  s_csi_nosso = false;
  s_t_wifi = 0;
  s_wifi_reg_cont = s_wifi_reg_s = 0;
  s_imovel_s = 0;
  s_imovel_a = 0;
  s_sig_csi[0] = 0;
  s_filtro = FILTRO_TODOS;

  s_ouvindo = true;
  tab5_ble_ouvinte(ouvir);
  tab5_farejo_ouvinte(ouvir_wifi);
  tab5_imu_giroscopio(TAB5_GIRO_RADAR, true);   // imu_passo_simples le o giroscopio direto
  tab5_imu_medir();                             // liga ja (ao_abrir roda na interface)
  ESP_LOGI(TAG, "aberto (bt ja estava %s)", s_bt_estava ? "ligado" : "desligado");
  return true;
}

static void ao_fechar(void)
{
  // Ordem: fecha a porta do ouvinte, tira-o (a remocao so volta depois que a
  // chamada em voo, se havia uma, terminou - hal/tab5_ouvinte.hpp), cancela
  // a varredura, e so entao destroi a fila que ele usava.
  s_ouvindo = false;
  s_busca = false;
  tab5_imu_giroscopio(TAB5_GIRO_RADAR, false);
  tab5_ble_ouvinte(nullptr);
  tab5_farejo_ouvinte(nullptr);
  tab5_ble_varredura_parar();
  if (s_farejo_nosso) { tab5_farejo_desligar(); s_farejo_nosso = false; }
  if (s_csi_nosso)    { tab5_csi_desligar(TAB5_CSI_RADAR); s_csi_nosso = false; }
  tab5_csi_aparelho_mexendo(false);
  if (s_fila) { vQueueDeleteWithCaps(s_fila); s_fila = nullptr; }
  if (s_hist) { heap_caps_free(s_hist); s_hist = nullptr; }
  tab5_imu_fifo_desligar();

  liberar_sprites();
  s_fase = FASE_ESPERA;
  if (s_wifi_pausado) { tab5_wifi_ligar(); s_wifi_pausado = false; }
  if (!s_bt_estava) { sistema_bluetooth(false); }
  ESP_LOGI(TAG, "fechado");
}

// ---------------------------------------------------------------------------
// DESENHAR (tarefa de interface, a cada periodo_ms)
// ---------------------------------------------------------------------------
static void desenhar(lgfx::LovyanGFX& d, const area_t& a)
{
  static pintura_t s_p;
  pintura_iniciar(&s_p);
  const bool completa = pintura_completa(&s_p);

  if (!garantir_sprites(d, a)) {
    if (completa) {
      tab5_texto(d, 2.6f);
      d.setTextDatum(middle_center);
      d.setTextColor(TEMA_PERIGO, TEMA_FUNDO);
      d.drawString(tr("sem memória para o radar"), a.x + a.largura / 2, a.y + a.altura / 2);
    }
    return;
  }
  const geo_t g = geometria(a);
  const uint32_t agora = tab5_agora_ms();

  imu_passo();
  diag_relatar(agora);
  drenar();
  manter_varredura(agora);
  manter_wifi(agora);
  tab5_csi_aparelho_mexendo(s_imovel_s < IMOVEL_S);
  busca_passo(agora);
  if (agora - s_t_pac >= 1000) { s_pac_s = s_pac_cont; s_pac_cont = 0; s_t_pac = agora; }
  if (agora - s_t_reconstruir >= RECONSTRUIR_MS) { reconstruir(agora); }

  // --- cabecalho: so quando o texto muda -----------------------------------
  char l1[64], l2[96];
  uint16_t cor1;
  status_txt(l1, sizeof(l1), l2, sizeof(l2), &cor1);
  char sig[200];
  snprintf(sig, sizeof(sig), "%s|%s|%d|%d|%u|%d|%d|%d|%d", l1, l2, (int)s_fase, (int)s_filtro,
           (unsigned)cor1, (int)s_busca, (int)s_sel_tem, (int)s_wifi_pausado,
           (int)tab5_wifi_radio_ativo());
  if (completa || strcmp(sig, s_sig_cab) != 0) {
    memcpy(s_sig_cab, sig, sizeof(s_sig_cab));
    cabecalho_desenhar(*s_cab, a.largura, l1, l2, cor1);
    s_cab->pushSprite(&d, a.x, a.y);
  }

  // O canto do CSI muda sem dado novo de alvo: repinta quando o texto muda.
  {
    char ct[48] = "";
    uint16_t ccor = 0;
    if (!csi_txt(ct, sizeof(ct), &ccor)) { ct[0] = 0; }
    char sig_csi[sizeof(s_sig_csi)];
    snprintf(sig_csi, sizeof(sig_csi), "%s|%u", ct, (unsigned)(s_wifi_reg_s / 5));
    if (strcmp(sig_csi, s_sig_csi) != 0) { memcpy(s_sig_csi, sig_csi, sizeof(s_sig_csi)); s_radar_sujo = true; }
  }

  // --- radar (ou busca): rumo mudou 1,5 grau, ou dado novo; no maximo ~12 Hz
  const int rumo_q = (int)(s_rumo / 1.5f);
  const bool girou = (rumo_q != s_ult_rumo_q) && s_fase == FASE_VARRE;
  if (completa || ((girou || s_radar_sujo) && agora - s_t_radar >= 80)) {
    s_ult_rumo_q = rumo_q;
    s_radar_sujo = false;
    s_t_radar = agora;
    if (s_busca) { busca_desenhar(*s_radar); } else { radar_desenhar(*s_radar, g.raio); }
    s_radar->pushSprite(&d, a.x + (a.largura - g.radar_l) / 2, a.y + g.radar_y);
  }

  // --- lista: quando o texto de alguma linha muda -------------------------
  if (s_lista) {
    linha_t ls[RANK_MAX];
    const int n = montar_linhas(ls, g.n_linhas);
    char lsig[sizeof(s_sig_lista)];
    lsig[0] = 0;
    for (int i = 0; i < n; ++i) {
      char un[140];
      snprintf(un, sizeof(un), "%s|%s|%d;", ls[i].t1, ls[i].t2, (int)ls[i].sel);
      strncat(lsig, un, sizeof(lsig) - strlen(lsig) - 1);
    }
    if (completa || (strcmp(lsig, s_sig_lista) != 0 && agora - s_t_lista >= 150)) {
      memcpy(s_sig_lista, lsig, sizeof(s_sig_lista));
      s_t_lista = agora;
      lista_desenhar(*s_lista, a.largura, g.lista_a, ls, n);
      s_lista->pushSprite(&d, a.x, a.y + g.lista_y);
    }
  }
}

// ---------------------------------------------------------------------------
// TOQUE (coordenadas relativas a area)
// ---------------------------------------------------------------------------
static void ao_tocar(int x, int y)
{
  const area_t a = sistema_area();
  const geo_t g = geometria(a);
  const int bw = botao_l(a.largura);

  // O texto do cabecalho: na espera, liga o CALIBRAR GIRO; dentro dele, cancela.
  if (y < BTN_Y) {
    if (s_esc_modo) {
      s_esc_modo = false;
      s_fase = FASE_ESPERA;
      s_radar_sujo = true;
    } else if (s_fase == FASE_ESPERA && !s_busca && tab5_imu_disponivel()) {
      s_esc_modo = true;
      s_esc_msg[0] = 0;
      recomecar();
    }
    return;
  }

  if (y >= BTN_Y && y < BTN_Y + BTN_H) {
    int b = -1;
    for (int i = 0; i < BTN_N; ++i) {
      if (x >= botao_x(a.largura, i) && x < botao_x(a.largura, i) + bw) { b = i; }
    }
    switch (b) {
      case 0:
        if (s_esc_modo && s_fase == FASE_VARRE) {
          escala_concluir();
          s_fase = FASE_ESPERA;
          s_radar_sujo = true;
        } else if (s_fase != FASE_CALIB && tab5_imu_disponivel()) {
          recomecar();
        }
        break;
      case 1:
        s_filtro = (uint8_t)((s_filtro + 1) % FILTRO_N);
        s_t_reconstruir = 0;         // reordena na proxima passada
        break;
      case 2:
        busca_alternar();
        break;
      case 3:
        // O C6 reveza o radio entre WiFi e Bluetooth. Parado o WiFi, a
        // varredura fica com ele inteiro - o contador de pacotes/s mostra o
        // ganho. O trilho do C6 continua ligado (o BLE mora la). Ao fechar o
        // app o WiFi volta.
        if (s_wifi_pausado)               { tab5_wifi_ligar();    s_wifi_pausado = false; }
        else if (tab5_wifi_radio_ativo()) { tab5_wifi_desligar(); s_wifi_pausado = true; }
        break;
      default:
        break;
    }
    return;
  }

  if (y >= g.lista_y) {
    const int i = (y - g.lista_y) / LINHA_H;
    if (i >= 0 && i < s_n_rank && i < g.n_linhas) {
      const alvo_t& al = s_alvos[s_rank[i]];
      const bool ja = s_sel_tem && mesmo(al, s_sel_addr, s_sel_fonte);
      if (!ja) {
        memcpy(s_sel_addr, al.addr, 6);
        s_sel_fonte = al.fonte;
        busca_zerar();               // a busca, se ligada, passa a seguir o novo
      }
      s_sel_tem = !ja;               // tocar de novo desmarca
      if (!s_sel_tem) { s_busca = false; }
      s_radar_sujo = true;
      s_sig_lista[0] = 0;            // forca repintar a lista (destaque)
    }
  }
}

// ---------------------------------------------------------------------------
// ICONE DA TELA INICIAL
// ---------------------------------------------------------------------------
// Aneis concentricos, uma varredura em cunha e dois pontos - o desenho de
// radar que todo mundo reconhece.
static void icone_radar(lgfx::LovyanGFX& d, int x, int y, int lado)
{
  const uint16_t fundo = d.color565(12, 36, 28);
  d.fillRoundRect(x, y, lado, lado, lado / 6, fundo);

  const int cx = x + lado / 2;
  const int cy = y + lado / 2;
  const int r  = (int)(0.36f * lado);
  const uint16_t verde = d.color565(60, 210, 120);
  d.drawCircle(cx, cy, r, verde);
  d.drawCircle(cx, cy, r * 2 / 3, verde);
  d.drawCircle(cx, cy, r / 3, verde);
  d.drawFastHLine(cx - r, cy, 2 * r, verde);
  d.drawFastVLine(cx, cy - r, 2 * r, verde);

  // A cunha da varredura: de 0 a 50 graus, horario a partir do topo.
  for (int g = 0; g <= 50; g += 5) {
    const float rad = (float)g * 0.017453293f;
    const int px = cx + (int)(r * sinf(rad));
    const int py = cy - (int)(r * cosf(rad));
    d.drawLine(cx, cy, px, py, d.color565(30, 120, 70));
  }
  d.fillCircle(cx + r / 2, cy - r / 3, lado / 24, TFT_ORANGE);
  d.fillCircle(cx - r / 3, cy + r / 2, lado / 30, TFT_YELLOW);
  d.fillCircle(cx, cy, lado / 30, TFT_WHITE);
}

// 'app radar diag [0|1|2]' no console (app_comando_t, kernel/app.h). So
// liga a bandeira - quem conta e relata e a tarefa de interface, com o app
// aberto; por isso nao precisa de so_aberto.
static void cmd_diag(int argc, char** argv)
{
  const int nivel = argc >= 2 ? atoi(argv[1]) : 1;
  radar_diag(nivel);
  printf(nivel <= 0 ? "diagnostico do rumo desligado\n"
                    : "diagnostico do rumo nivel %d: um resumo a cada 100 ms com o Radar aberto\n"
                      "  g|max| = giro bruto (dps)  mov = quanto a seta andou  pico/salto = lixo do FIFO\n"
                      "para desligar: app radar diag 0\n", nivel);
}

static const app_comando_t RADAR_COMANDOS[] = {
  { "diag", "[1|2]\tdiagnostico do rumo: resumo a cada 100 ms; 2 = cada amostra suspeita\n"
            "0\tdesliga", cmd_diag, false },
  { nullptr },
};

extern const app_t APP_RADAR = {
  .nome  = "Radar",
  .cor   = TEMA_APP_VERDE,
  // O giroscopio (FASE 1: uma vez registrado, o BMI270 sobe no boot). O rádio
  // do Bluetooth vem do botao de Ajustes, que o sistema ja soma ao perfil.
  .perfil = { .imu = true },
  .usa_sd = false,
  // Em pe sempre, nem o teclado deita: o radar e desenhado no referencial
  // do chip (a frente do aparelho e o alto da tela); deitado ficaria 90 graus fora.
  .orientacao = ORI_FIXO_EM_PE,
  .ao_abrir  = ao_abrir,
  .ao_fechar = ao_fechar,
  .desenhar  = desenhar,
  .ao_tocar  = ao_tocar,
  .ao_tocar_nivel = nullptr,
  .ao_teclar = nullptr,
  // 40 ms = 25 Hz de tela. O rumo NAO depende mais disto (vem do FIFO a
  // 200 Hz); 40 ms e o ritmo do bip da busca e de esvaziar a fila do BLE.
  .periodo_ms = 40,
  .altura_conteudo = 0,
  .icone = icone_radar,
  .comandos = RADAR_COMANDOS,
  .fundo_tema = true,   // o sistema limpa a área com TEMA_FUNDO (o último campo do app_t)
};
