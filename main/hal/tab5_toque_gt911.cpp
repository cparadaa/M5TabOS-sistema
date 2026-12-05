// Ver tab5_toque_gt911.hpp: o defeito do driver e por que esta classe existe.
#include "tab5_toque_gt911.hpp"
#include "tab5_power.hpp"   // tab5_painel_toque_gt911
#include "tab5_i2c_interno.hpp"   // tab5_expansor_bit (o gerente do I2C interno)
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <algorithm>
#include "lgfx/v1/touch/Touch_GT911.hpp"   // M5GFX.h nao expoe a classe do GT911

static const char* TAG = "toque_gt911";

// Contador de falhas de I2C (so diagnostico).
static volatile uint32_t s_falhas = 0;

// Comando do GT911: escrever 0 em 0x814E diz ao chip que o relatorio foi lido.
static constexpr uint8_t CMD_LIMPAR[] = { 0x81, 0x4E, 0x00 };

namespace {

class Toque_GT911 : public lgfx::Touch_GT911 {
public:
  // Assume a configuracao do toque que o M5GFX ja montou e iniciou. Nao chama
  // init(): o chip ja foi iniciado pelo M5GFX e repetir (i2c::init e o pulso
  // do INT em wakeup()) so atrapalharia o barramento ja em uso.
  void adotar(const config_t& cfg) {
    _cfg = cfg;
    _inited = true;
  }

  uint_fast8_t getTouchRaw(lgfx::touch_point_t* tp, uint_fast8_t count) override {
    if (!_inited || count == 0) return 0;
    if (count > 5) count = 5;

    // INT em nivel baixo = o chip tem relatorio novo. INT alto: nao ha nada
    // novo, vale o ultimo estado BOM (igual ao original).
    if (_cfg.pin_int < 0 || !lgfx::gpio_in(_cfg.pin_int)) {
      const uint32_t agora = lgfx::millis();
      const uint32_t passou = agora - _ultima;
      _ultima = agora;

      _falhou = false;
      if (passou >= 128) {
        // O GT911 repete o mesmo relatorio ate receber o 0 em 0x814E; depois
        // de muito tempo parado o relatorio e velho. Descarta e rele, ate 24x.
        escrever(CMD_LIMPAR, 3);
        int tentativas = 24;
        do {
          lgfx::delay(1);
        } while (ler() != Leitura::nova && --tentativas);
      } else {
        ler();
      }

      // CONSERTO: leitura com falha => sem dedo, e o buffer velho e jogado fora.
      if (_falhou) {
        _dados[0] = 0;
        _segurando = false;
        s_falhas = s_falhas + 1;
        return 0;
      }
    }

    // FOLGA DA SOLTURA vencida (ver ler()): agora o dedo saiu de verdade.
    if (_segurando && (lgfx::millis() - _vazio_em) >= SOLTURA_MS) {
      _dados[0] = 0;
      _segurando = false;
    }

    // Decodifica os pontos: 8 bytes cada (id, x, y, tamanho), igual ao original.
    const uint32_t pontos = std::min<uint_fast8_t>(count, _dados[0] & 0x0F);
    for (uint32_t i = 0; i < pontos; ++i) {
      const auto* d = reinterpret_cast<const uint16_t*>(&_dados[i * 8]);
      tp[i].id   = d[0] >> 8;
      tp[i].x    = d[1];
      tp[i].y    = d[2];
      tp[i].size = d[3];
    }
    return pontos;
  }

private:
  enum class Leitura { nova, sem_novidade, falha };
  static constexpr int MAX_PONTOS = 5;

  uint32_t _ultima = 0;                    // ms da ultima consulta
  bool     _falhou = false;                // a ultima ler() deu falha de I2C
  uint8_t  _dados[MAX_PONTOS * 8 + 2] = {};  // [0]=status, depois os pontos

  // FOLGA DA SOLTURA (18/11/2026). O GT911 as vezes manda UM relatorio sem
  // dedo no meio de um arraste, com o dedo ainda na tela. O sistema lia isso
  // como "soltou": a rolagem recomecava do zero e, no fim de um arraste lento,
  // o ultimo trecho (curto) virava CLIQUE no item sob o dedo. Agora um
  // relatorio vazio logo depois de um com dedo so vale apos SOLTURA_MS sem
  // dedo novo; ate la fica o ultimo ponto. A soltura de verdade atrasa so isso.
  static constexpr uint32_t SOLTURA_MS = 40;
  bool     _segurando = false;             // relatorio vazio esperando a folga
  uint32_t _vazio_em  = 0;                 // ms do primeiro relatorio vazio

  bool escrever(const uint8_t* dados, size_t n) {
    return lgfx::i2c::transactionWrite(_cfg.i2c_port, _cfg.i2c_addr, dados, n, _cfg.freq).has_value();
  }

  // Le o status (0x814E) e, se ha pontos, os pontos. So grava em _dados se a
  // leitura inteira deu certo; falha de I2C marca _falhou.
  Leitura ler(void) {
    if (!lgfx::i2c::beginTransaction(_cfg.i2c_port, _cfg.i2c_addr, _cfg.freq, false).has_value()) {
      _falhou = true;
      return Leitura::falha;
    }
    uint8_t status = 0;
    bool i2c_ok = lgfx::i2c::writeBytes(_cfg.i2c_port, CMD_LIMPAR, 2).has_value()
               && lgfx::i2c::restart(_cfg.i2c_port, _cfg.i2c_addr, _cfg.freq, true).has_value()
               && lgfx::i2c::readBytes(_cfg.i2c_port, &status, 1).has_value();
    bool pronto = i2c_ok && (status & 0x80);
    if (pronto) {
      const uint_fast8_t pontos = std::min<uint_fast8_t>(MAX_PONTOS, status & 0x0Fu);
      if (pontos) {
        pronto = lgfx::i2c::readBytes(_cfg.i2c_port, &_dados[1], pontos * 8, true).has_value();
        i2c_ok = pronto;
      }
    }
    lgfx::i2c::endTransaction(_cfg.i2c_port);

    if (!i2c_ok) {
      _falhou = true;
      return Leitura::falha;
    }
    if (!pronto) return Leitura::sem_novidade;   // chip sem relatorio novo: nao e erro

    escrever(CMD_LIMPAR, 3);                    // avisa o chip que ja lemos
    if ((status & 0x0F) == 0 && (_dados[0] & 0x0F) != 0) {
      // Vazio logo depois de dedo: segura o ultimo ponto (FOLGA DA SOLTURA).
      if (!_segurando) { _segurando = true; _vazio_em = lgfx::millis(); }
    } else {
      _dados[0] = status;
      _segurando = false;
    }
    _falhou = false;
    return Leitura::nova;
  }
};

// Dono do novo toque. O antigo continua com o M5GFX (shared_ptr _touch_last):
// o painel so guarda ponteiro cru, entao o antigo fica vivo, parado, e nunca
// e liberado por nos. Nunca liberamos este: vive ate o reset.
Toque_GT911 s_toque;

}  // namespace

bool tab5_toque_gt911_instalar(void) {
  if (!tab5_painel_toque_gt911()) return false;   // so o ILI9881C tem GT911

  auto* painel = M5.Display.panel();
  auto* antigo = M5.Display.touch();
  if (painel == nullptr || antigo == nullptr) {
    ESP_LOGW(TAG, "sem painel ou sem toque - chamado antes do M5.begin()?");
    return false;
  }
  if (antigo == &s_toque) return true;            // ja instalado

  s_toque.adotar(antigo->config());
  // setTouch refaz a calibracao a partir da mesma config: sem mudanca de
  // coordenadas. O M5.Touch consulta o display a cada update (nao guarda o
  // ITouch), entao passa a usar o novo na proxima leitura.
  painel->setTouch(&s_toque);
  ESP_LOGI(TAG, "toque GT911 com protecao contra falha de I2C instalado");
  return true;
}

uint32_t tab5_toque_gt911_falhas(void) { return s_falhas; }

// ---------------------------------------------------------------------------
// VIGIA DO TOQUE (o toque ficava surdo por um tempo, voltava sozinho, e o
// log nao mostrava nada)
// ---------------------------------------------------------------------------
// Tudo daqui para baixo roda so na tarefa de interface, a mesma que le o toque:
// nunca duas leituras do GT911 ao mesmo tempo (ver tab5_toque_gt911.hpp).
//
// O toque podia ficar surdo SEM erro nenhum: o driver do M5GFX nao loga falha
// de I2C, e quando a leitura falha ele devolve o ULTIMO dado lido, calado. Tres
// jeitos de ficar surdo, e a olho nao da para saber qual:
//   1. o I2C do GT911 falhando (barramento interno disputado ou preso);
//   2. o GT911 com um relatorio esperando que ninguem le (o pino INT nao
//      pulsa de novo enquanto o buffer dele nao for limpo);
//   3. pulsos chegando e a leitura voltando sem dedo.
// Uma vez por segundo, com a tela acesa, o vigia le o registrador de estado do
// GT911 DIRETO (0x814E - bit 7 "relatorio pronto", bits 0-3 dedos), cruza com
// o que o sistema viu e com os pulsos da ISR. Anomalia vira LOG (W, que vai
// para o cartao na hora) e a recuperacao e a mais barata que existe: forcar a
// proxima leitura pelo I2C, que limpa o buffer do GT911 (o vigia devolve true
// e o kernel decide).
static uint32_t s_vig_falhas = 0, s_vig_presos = 0, s_vig_surdos = 0, s_vig_forcados = 0;
static uint32_t s_vig_reinicios = 0;
static uint8_t  s_vig_status = 0;

void tab5_gt911_vigia_contadores(tab5_gt911_vigia_t* out)
{
  out->falhas    = s_vig_falhas;
  out->presos    = s_vig_presos;
  out->surdos    = s_vig_surdos;
  out->forcados  = s_vig_forcados;
  out->reinicios = s_vig_reinicios;
  out->status    = s_vig_status;
}

// LUPA. Os avisos de "pulsos sem dedo" vieram so com a tela
// mudando sem parar (Camera, Tarefas) e com o dedo na tela - e o GT911 dizendo
// "zero dedos" com o I2C bom. Suspeita: ruido do painel, e o filtro do GT911
// jogando o toque fora. Para provar, a lupa olha o byte de estado a CADA
// volta por 3 s depois de uma anomalia (so le - quem limpa continua sendo o
// driver) e conta: relatorio com dedo, relatorio vazio, bit 6 ("toque grande"
// - o GT911 marca assim o que ele rejeita como palma/ruido), e sem relatorio.
static uint32_t s_lupa_ate = 0;
static uint32_t s_lupa_com = 0, s_lupa_vazio = 0, s_lupa_grande = 0, s_lupa_nada = 0, s_lupa_falha = 0;

void tab5_gt911_lupa(uint32_t t)
{
  if (!s_lupa_ate || !tab5_painel_toque_gt911()) { return; }
  if ((int32_t)(t - s_lupa_ate) >= 0) {
    ESP_LOGW("toque", "lupa 3 s: %lu relatorio(s) com dedo, %lu vazio(s), %lu marcado(s) 'grande/ruido', "
                      "%lu volta(s) sem relatorio, %lu falha(s) de I2C",
             (unsigned long)s_lupa_com, (unsigned long)s_lupa_vazio, (unsigned long)s_lupa_grande,
             (unsigned long)s_lupa_nada, (unsigned long)s_lupa_falha);
    s_lupa_ate = 0;
    return;
  }
  auto* tp = M5.Display.touch();
  if (!tp) { return; }
  const auto c = tp->config();
  const uint8_t reg[2] = { 0x81, 0x4E };
  uint8_t st = 0;
  if (!lgfx::i2c::transactionWriteRead(c.i2c_port, c.i2c_addr, reg, 2, &st, 1, c.freq).has_value()) { ++s_lupa_falha; return; }
  if (!(st & 0x80))      { ++s_lupa_nada; }
  else if (st & 0x40)    { ++s_lupa_grande; }
  else if (st & 0x0F)    { ++s_lupa_com; }
  else                   { ++s_lupa_vazio; }
}

static void lupa_ligar(uint32_t t)
{
  if (s_lupa_ate) { return; }
  s_lupa_ate = t + 3000;
  s_lupa_com = s_lupa_vazio = s_lupa_grande = s_lupa_nada = s_lupa_falha = 0;
}

// REINICIO DO GT911 pelo pino de reset (TP_RST, expansor 0x43 saida 5), a
// mesma sequencia do boot: INT em alto durante o reset (fica no endereco
// 0x14, o que o driver ja usa). Para o GT911 "mudo": visto em 13-14/11/2026,
// ele passou a pulsar o INT ~10x/s SEM nunca ter relatorio pronto, e so voltou
// com o aparelho reiniciado - em repouso a tela nao acordava mais. Leva ~130 ms.
// So na tarefa de interface (a dona do I2C interno e do toque). false = nao e
// GT911, ou o expansor nao respondeu.
//
// Sequencia do datasheet do GT911 para o endereco 0x14:
// INT em ALTO, RST em baixo (>100 us), RST em alto com o INT ainda alto
// (>5 ms), espera o firmware dele subir (~50 ms) e devolve o INT como
// entrada. So gpio_set_direction/level: o gpio_config apagaria o tipo de
// interrupcao que o kernel armou no pino (a ISR do toque).
static constexpr uint8_t IOE0_TP_RST = 5;   // TP_RST do GT911, saida 5 do expansor 0x43

bool tab5_gt911_reiniciar(void)
{
  if (!tab5_painel_toque_gt911()) { return false; }
  gpio_set_level(TAB5_GT911_PINO_INT, 1);
  gpio_set_direction(TAB5_GT911_PINO_INT, GPIO_MODE_INPUT_OUTPUT);   // dirige o INT e ainda le
  const bool ok = tab5_expansor_bit(TAB5_IOE0_ADDR, IOE0_TP_RST, false);
  vTaskDelay(pdMS_TO_TICKS(10));
  tab5_expansor_bit(TAB5_IOE0_ADDR, IOE0_TP_RST, true);
  vTaskDelay(pdMS_TO_TICKS(10));                             // INT alto: endereco 0x14
  // SINCRONIA DO INT (o wakeup() do driver, que o boot faz logo depois do
  // reset): INT em BAIXO ~58 ms, alto 2 ms, e so entao entrada. Sem este
  // passo o GT911 volta respondendo no I2C mas NAO reporta toque nenhum -
  // foi o que a primeira versao deste reinicio fez (14/11/2026): a tela em
  // repouso parou de acordar com o dedo ate o aparelho reiniciar.
  gpio_set_level(TAB5_GT911_PINO_INT, 0);
  vTaskDelay(pdMS_TO_TICKS(58));
  gpio_set_level(TAB5_GT911_PINO_INT, 1);
  vTaskDelay(pdMS_TO_TICKS(2));
  gpio_set_direction(TAB5_GT911_PINO_INT, GPIO_MODE_INPUT);            // o GT911 volta a dirigir o INT
  gpio_set_pull_mode(TAB5_GT911_PINO_INT, GPIO_PULLUP_ONLY);           // como o driver deixa
  vTaskDelay(pdMS_TO_TICKS(50));                             // o firmware dele sobe
  ESP_LOGW("power", "toque: GT911 reiniciado pelo pino de reset%s", ok ? "" : " (expansor NAO respondeu)");
  return ok;
}

void tab5_gt911_reiniciar_e_contar(void)
{
  if (tab5_gt911_reiniciar()) { ++s_vig_reinicios; }
}

// GT911 MUDO (13-14/11/2026): ele passou a pulsar o INT ~10x/s e o byte de
// estado NUNCA mostrava relatorio pronto (a lupa: 0 com dedo, 0 vazio, ~120
// voltas sem relatorio em 3 s). Forcar leitura nao adiantava; o aparelho
// entrou em repouso assim e o toque nao acordava mais a tela - so voltou
// reiniciando tudo. A recuperacao e a do boot: o pino de reset do chip
// (tab5_gt911_reiniciar). No maximo uma vez a cada 30 s, para um chip com
// defeito de verdade nao virar um laco de reinicios. Devolve true se
// reiniciou (quem chama forca a proxima leitura: ela ja le o chip novo).
// O reinicio pulsa o INT por ~130 ms, e a ISR do kernel conta esses pulsos.
// Quem chama so conhece o total de ANTES do reinicio; entao cada vigia
// recomeca a contagem na volta seguinte (o total ja inclui os pulsos do
// reinicio), para eles nao contarem como "pulsos sem dedo" na janela nova.
static bool s_recomecar_acesa = false, s_recomecar_repouso = false;

static bool reiniciar_gt911(uint32_t t, const char* onde, uint32_t pulsos)
{
  static uint32_t ultimo = 0;
  if (ultimo && (t - ultimo) < 30000) { return false; }
  ultimo = t;
  ++s_vig_reinicios;
  ESP_LOGW("toque", "GT911 mudo (%s): %lu pulso(s) sem relatorio nenhum - reiniciando o chip (%lu vez(es) desde o boot)",
           onde, (unsigned long)pulsos, (unsigned long)s_vig_reinicios);
  tab5_gt911_reiniciar();
  s_recomecar_acesa = s_recomecar_repouso = true;
  return true;
}

bool tab5_gt911_vigiar(uint32_t t, bool tocando, uint32_t pulsos_total)
{
  // Os registradores lidos aqui sao do GT911. Numa tela TDDI (ST7123/ST7121)
  // o endereco do toque e outro chip, com outro mapa: ler 0x814E la seria
  // escrever um ponteiro de registrador sem sentido no controlador da tela.
  if (!tab5_painel_toque_gt911()) { return false; }
  static uint32_t prox = 0, pulsos_ant = 0, dedo_desde = 0, log_falha_ms = 0;
  static bool viu_dedo = false, avisou_dedo_longo = false;
  static int presos_seguidos = 0;
  static int mudos_seguidos = 0;
  bool forcar = false;   // a proxima leitura do toque tem que ir pelo I2C

  // CARENCIA DO BOOT. Na subida, o proprio driver do GT911 usa o
  // pino INT como SAIDA (o pulso de wakeup() que escolhe o endereco I2C) e o
  // painel e montado logo em seguida: a ISR contou 282 bordas num segundo sem
  // dedo nenhum, e a lupa confirmou - zero relatorios do GT911. Ruido de
  // partida, nao toque. O vigia so comeca 5 s depois da primeira volta, com a
  // contagem de pulsos zerada nesse instante.
  static bool armado = false;
  if (!armado) {
    if (!prox) { prox = t + 5000; }
    if ((int32_t)(t - prox) < 0) { return false; }
    armado = true;
    pulsos_ant = pulsos_total;
    viu_dedo = tocando;
    prox = t + 1000;
    return false;
  }

  if (s_recomecar_acesa) { s_recomecar_acesa = false; pulsos_ant = pulsos_total; }
  if (tocando) { viu_dedo = true; if (!dedo_desde) { dedo_desde = t; } }
  else         { dedo_desde = 0; avisou_dedo_longo = false; }
  if ((int32_t)(t - prox) < 0) { return false; }
  prox = t + 1000;

  const uint32_t pulsos = pulsos_total - pulsos_ant;
  pulsos_ant = pulsos_total;
  const bool dedo_na_janela = viu_dedo;
  viu_dedo = tocando;

  auto* tp = M5.Display.touch();
  if (!tp) { return false; }
  const auto c = tp->config();
  const uint8_t reg[2] = { 0x81, 0x4E };
  uint8_t st = 0;
  const bool ok = lgfx::i2c::transactionWriteRead(c.i2c_port, c.i2c_addr, reg, 2, &st, 1, c.freq).has_value();
  const int pino = gpio_get_level(TAB5_GT911_PINO_INT);
  s_vig_status = st;

  if (!ok) {
    ++s_vig_falhas;
    if (s_vig_falhas == 1 || (t - log_falha_ms) >= 10000) {
      log_falha_ms = t;
      ESP_LOGW("toque", "I2C do GT911 NAO respondeu (%lu falha(s) desde o boot; pino INT=%d, %lu pulso(s)/s)",
               (unsigned long)s_vig_falhas, pino, (unsigned long)pulsos);
    }
    return true;   // tenta pelo caminho do driver tambem
  }

  // 2. Relatorio COM dedo parado no GT911, e o sistema sem dedo - duas sondas
  // seguidas (um toque que acabou de descer entre a leitura e a sonda e normal).
  if ((st & 0x80) && (st & 0x0F) && !tocando) {
    if (++presos_seguidos >= 2) {
      ++s_vig_presos; ++s_vig_forcados;
      forcar = true;
      lupa_ligar(t);
      ESP_LOGW("toque", "GT911 com %u dedo(s) esperando e o sistema sem dedo ha %d s "
                    "(status %02X, pino INT=%d, %lu pulso(s)/s) - forcando leitura",
               (unsigned)(st & 0x0F), presos_seguidos, st, pino, (unsigned long)pulsos);
    }
  } else {
    presos_seguidos = 0;
  }

  // 3. Pulsos chegando (o GT911 esta vendo dedo) e nenhum dedo lido o segundo
  // inteiro. Um toque normal pulsa ~10-100x/s; uma soltura, poucas vezes.
  if (pulsos >= 10 && !dedo_na_janela) {
    ++s_vig_surdos; ++s_vig_forcados;
    forcar = true;
    lupa_ligar(t);
    ESP_LOGW("toque", "%lu pulso(s) em 1 s e NENHUM dedo lido (status %02X, pino INT=%d) - forcando leitura",
             (unsigned long)pulsos, st, pino);
  }

  // 4. MUDO (ver reiniciar_gt911): pulsos, nenhum dedo e nenhum relatorio
  // pronto, tres segundos seguidos. O reinicio pulsa o INT: a contagem
  // recomeca dali, para os pulsos dele nao contarem na janela seguinte.
  if (pulsos >= 10 && !dedo_na_janela && !(st & 0x80)) {
    if (++mudos_seguidos >= 3) {
      if (reiniciar_gt911(t, "tela acesa", pulsos)) { forcar = true; }   // a proxima volta ja le o chip novo
      mudos_seguidos = 0;
    }
  } else {
    mudos_seguidos = 0;
  }

  // O avesso: dedo "na tela" sem parar - leitura velha repetida (o driver
  // devolve o ultimo dado quando falha). Um aviso por episodio.
  if (dedo_desde && !avisou_dedo_longo && (t - dedo_desde) > 15000) {
    avisou_dedo_longo = true;
    ESP_LOGW("toque", "dedo lido SEM PARAR ha 15 s (status %02X, pino INT=%d, %lu pulso(s)/s) - dedo fantasma?",
             st, pino, (unsigned long)pulsos);
  }
  return forcar;
}

// O MESMO MUDO EM REPOUSO. Ali o vigia de cima nao roda (a tela apagada nao
// pode ler o I2C a cada segundo a toa), e era justo em repouso que o defeito
// prendia o aparelho. Em repouso um toque de verdade acorda a tela na hora;
// entao pulsos chegando por 10 s sem dedo nenhum ja e o sinal. So nesse caso
// le o byte de estado (uma leitura a cada 10 s, no maximo) e, sem relatorio,
// reinicia o chip. Acordado, a janela fica zerada.
bool tab5_gt911_vigiar_repouso(uint32_t t, bool tocando, uint32_t pulsos_total, bool em_repouso)
{
  static uint32_t desde = 0, pulsos_ini = 0;
  static bool viu_dedo = false;
  if (!em_repouso || !tab5_painel_toque_gt911()) { desde = 0; return false; }
  if (s_recomecar_repouso) { s_recomecar_repouso = false; pulsos_ini = pulsos_total; }
  if (!desde) { desde = t; pulsos_ini = pulsos_total; viu_dedo = tocando; return false; }
  if (tocando) { viu_dedo = true; }
  if ((t - desde) < 10000) { return false; }
  const uint32_t pulsos = pulsos_total - pulsos_ini;
  const bool teve_dedo = viu_dedo;
  desde = t; pulsos_ini = pulsos_total; viu_dedo = false;
  if (pulsos < 5 || teve_dedo) { return false; }

  auto* tp = M5.Display.touch();
  if (!tp) { return false; }
  const auto c = tp->config();
  const uint8_t reg[2] = { 0x81, 0x4E };
  uint8_t st = 0;
  if (!lgfx::i2c::transactionWriteRead(c.i2c_port, c.i2c_addr, reg, 2, &st, 1, c.freq).has_value()) { return false; }
  if (!(st & 0x80)) {
    return reiniciar_gt911(t, "repouso", pulsos);   // a proxima volta ja le o chip novo
  }
  return false;
}

// RAIO-X DO GT911 (console 'toque regs'): o que o chip diz de si. Para
// separar "chip vivo mas sem sentir o dedo" de "configuracao estragada" e de
// "fio/painel". Le, nao escreve nada (a configuracao fica na flash do GT911).
//   0x8140..43 "911\0"  identificacao       0x8144..45 versao do firmware
//   0x8146..49 resolucao X/Y                0x814A     fornecedor do sensor
//   0x8047..0x80FE configuracao (184 bytes), 0x80FF a soma dela
//   0x814E estado: bit 7 relatorio pronto, bits 0-3 dedos
static bool gt911_ler(uint16_t reg, uint8_t* buf, size_t n)
{
  auto* tp = M5.Display.touch();
  if (!tp) { return false; }
  const auto c = tp->config();
  const uint8_t r[2] = { (uint8_t)(reg >> 8), (uint8_t)reg };
  return lgfx::i2c::transactionWriteRead(c.i2c_port, c.i2c_addr, r, 2, buf, n, c.freq).has_value();
}

void tab5_gt911_raio_x(uint32_t pulsos)
{
  if (!tab5_painel_toque_gt911()) { ESP_LOGW("toque", "regs: a tela nao e GT911"); return; }
  const auto c = M5.Display.touch()->config();
  uint8_t id[11] = {0};
  if (!gt911_ler(0x8140, id, 11)) {
    ESP_LOGW("toque", "regs: GT911 NAO respondeu no I2C (endereco 0x%02X, pino INT=%d)",
             c.i2c_addr, gpio_get_level(TAB5_GT911_PINO_INT));
    return;
  }
  ESP_LOGW("toque", "regs: id '%c%c%c%c' firmware 0x%02X%02X resolucao %ux%u fornecedor 0x%02X (endereco 0x%02X, pino INT=%d)",
           id[0] ? id[0] : '?', id[1] ? id[1] : '?', id[2] ? id[2] : '?', id[3] ? id[3] : '?',
           id[5], id[4], id[6] | (id[7] << 8), id[8] | (id[9] << 8), id[10],
           c.i2c_addr, gpio_get_level(TAB5_GT911_PINO_INT));
  uint8_t cfg[185] = {0};
  if (!gt911_ler(0x8047, cfg, sizeof(cfg))) { ESP_LOGW("toque", "regs: a leitura da configuracao falhou"); return; }
  uint8_t soma = 0;
  for (int i = 0; i < 184; ++i) { soma += cfg[i]; }
  soma = (uint8_t)(~soma + 1);
  ESP_LOGW("toque", "regs: configuracao v%u, saida %ux%u, %u dedo(s), modulo 0x%02X, soma %s (lida 0x%02X, calculada 0x%02X)",
           cfg[0], cfg[1] | (cfg[2] << 8), cfg[3] | (cfg[4] << 8), cfg[5] & 0x0F, cfg[6],
           soma == cfg[184] ? "OK" : "ERRADA", cfg[184], soma);
  // A configuracao inteira, 16 bytes por linha (para comparar com outro Tab5).
  for (int i = 0; i < 184; i += 16) {
    char linha[16 * 3 + 1];
    int n = 0;
    for (int j = i; j < i + 16 && j < 184; ++j) { n += snprintf(linha + n, sizeof(linha) - n, "%02X ", cfg[j]); }
    ESP_LOGW("toque", "regs: 0x%04X: %s", 0x8047 + i, linha);
  }
  uint8_t st = 0;
  gt911_ler(0x814E, &st, 1);
  ESP_LOGW("toque", "regs: estado 0x%02X, %lu pulso(s) desde o boot", st, (unsigned long)pulsos);
}

// LEITURA CONTINUA ENQUANTO SE DIGITA (a decisao e do kernel, aqui so o
// pino). O driver do GT911 tem
// dois caminhos: lido ha menos de 128 ms, uma leitura simples; lido ha mais,
// ele DESCARTA o relatorio pendente e espera o seguinte (ate ~24 ms parado,
// com a tarefa de interface presa). O relatorio descartado e o do DEDO
// DESCENDO: num toque curto o seguinte ja e o da soltura, e a tecla some sem
// rastro. Era o Enter das Notas que "nao pegava" (04/11/2026): as letras saem
// em rajada, mas o Enter vem depois de uma pausa - e com mais de 500 ms sem
// dedo o loop dormia esperando o pino, a leitura passava dos 128 ms e o toque
// seguinte caia no descarte. Por isso, com o teclado aberto, o kernel manda
// NAO esperar o pino (pin_int = -1): a leitura vai ao I2C em toda volta.
void tab5_gt911_esperar_pino(bool esperar)
{
  auto* tp = M5.Display.touch();
  if (!tp || !tab5_painel_toque_gt911()) { return; }   // so o driver do GT911 olha o pino
  const int pino = esperar ? (int)TAB5_GT911_PINO_INT : -1;
  auto c = tp->config();
  if (c.pin_int != pino) { c.pin_int = pino; tp->config(c); }
}
