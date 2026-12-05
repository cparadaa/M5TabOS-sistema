# ADR-002 — FASE 1: especificação executável (gerente do SDMMC)

**Para:** executor (Sonnet). **Base:** `variantes` em `cb1db05` + o working tree de 01/12/2026.
**Decisão:** `docs/ADR-002-gerente-sdmmc.md` (aceito). Este arquivo diz **o que** mudar, **onde** e
**com que código**. Nada aqui pede decisão do executor: se algo não bater com o código (âncora não
encontrada, assinatura diferente), **pare e pergunte** — não improvise.

Quatro commits, nesta ordem, cada um compilável sozinho (quem compila é o servidor: push →
pipeline; ver `docs/COMPILAR-NO-SERVIDOR.md`). O teste no aparelho é feito uma vez com o C1
gravado ("antes") e uma vez com o C4 ("depois"); se o "depois" quebrar, volta só o commit culpado.

| Commit | Título | Muda comportamento? |
|---|---|---|
| C1 | SDMMC: só medir (ADR-002 passo 0) | não |
| C2 | SDMMC: gerente em hal/tab5_sdmmc + host serializado (passos 1 e 2) | sim, pouco: wraps do host e ressincronia do divisor |
| C3 | SDMMC: sai a trava grande; teto de 32 KB no slot 0 (passo 3) | sim |
| C4 | SDMMC: recuperação honesta (passo 4) | sim |

Os números de linha citados são os de **hoje, antes do C1**. Eles vão andar: procure sempre pela
âncora de texto citada junto.

---

## 0. Regras que valem para os quatro commits

1. **Ordem das travas, única:** dono (`s_mutex`, `s_cru_mutex` do cartão; `sdio_bus_lock` do
   esp_hosted; a trava de gravação do `tab5_sd`) → *(até o C3: `s_controlador`)* → **trava do
   gerente** (a `s_transacao` promovida) → `s_request_mutex` do IDF (por dentro do
   `do_transaction`). Nenhum código que segura a trava do gerente chama `tab5_sd_*`,
   `tab5_c6_enlace_*`, esp_hosted, nem toma `s_mutex`/`s_controlador`.
2. **Pilha da tarefa `c6enlace`: 2288 B mínimos.** Os wraps rodam nela (esp_hosted_init → host_init,
   init_slot, card_init…). Dentro de wrap: **nada de `ESP_LOG*`**, nada de `printf`, nada de buffer
   local grande. O caminho de prazo estourado (foto, ~150 B) fica numa função `noinline` para não
   inchar o quadro do caminho normal.
3. **Wrap só pega chamada entre unidades de compilação.** Por isso cada wrap tem `--wrap` **e**
   `--undefined=__wrap_...` em `main/CMakeLists.txt` (a libmain é lida antes do IDF; sem o
   `--undefined` o `.o` não é puxado — mesma regra dos wraps que já existem).
4. Cartão só pelas portas de `hal/tab5_sd.hpp`; o gerente é HAL e só o `tab5_sd`, o
   `tab5_c6_enlace` e o console de diagnóstico falam com ele.
5. Comentários em português, sem acento (o estilo dos arquivos do HAL), explicando o **porquê**.
6. Não mexer em `components/espressif__esp_hosted` nem no IDF.

---

## C1 — "só medir" (nenhuma mudança de comportamento)

### Arquivos
- `main/hal/tab5_sd.hpp` — tipos e funções novas de medida.
- `main/hal/tab5_sd.cpp` — medir a trava grande, as transações, as montagens e os reinícios.
- `main/console/console_cartao.cpp`, `main/console/console_interno.hpp`, `main/console.cpp` —
  comando **`cartao medidas`** e **`cartao medidas zerar`**.

Comando escolhido: o **`cartao`** (já existe, grupo CARTAO). `cartao` sozinho continua igual;
acrescenta-se o subcomando `medidas [zerar]`. O `c6 sono` continua mostrando o que já mostra.

**MB/s de leitura:** já existe — **`usb ler /sdcard/<arquivo>`** (`console_sistema.cpp:1225`,
`c_usb`): monta pelo `tab5_volume_montar` (→ `tab5_sd_montar`, a porta), lê com `read()` em blocos
de 32 KB num buffer alinhado na PSRAM e imprime `N bytes em T ms = X KB/s`. Roda na tarefa do
console, fora da interface — é a tarefa certa. **Não criar `cartao velocidade`.**

### C1.1 — `tab5_sd.hpp`: acrescentar no fim do bloco do controlador (depois da linha 66, âncora `void tab5_sd_controlador_foto_texto(char* buf, size_t tam);`)

```cpp
// ---------------------------------------------------------------------------
// MEDIDAS DO CONTROLADOR (ADR-002, passo 0) - so diagnostico, nada muda
// ---------------------------------------------------------------------------
// As medidas sao de uma JANELA: do boot (ou do ultimo zerar) ate agora.
// 'cartao medidas' mostra, 'cartao medidas zerar' comeca uma janela nova.
// (Os tab5_sdmmc_* abaixo mudam para hal/tab5_sdmmc.hpp no commit seguinte.)

#define TAB5_SDMMC_N_SLOTS    2
#define TAB5_SDMMC_TETO_BYTES (32 * 1024)   // o teto por transacao do slot 0 (aplicado no C3)

// Erros por codigo, contados por slot.
typedef enum {
  TAB5_SDMMC_ERRO_PRAZO = 0,     // ESP_ERR_TIMEOUT
  TAB5_SDMMC_ERRO_CRC,           // ESP_ERR_INVALID_CRC
  TAB5_SDMMC_ERRO_RESPOSTA,      // ESP_ERR_INVALID_RESPONSE
  TAB5_SDMMC_ERRO_TAMANHO,       // ESP_ERR_INVALID_SIZE
  TAB5_SDMMC_ERRO_SEM_CARTAO,    // ESP_ERR_NOT_FOUND
  TAB5_SDMMC_ERRO_ESTADO,        // ESP_ERR_INVALID_STATE
  TAB5_SDMMC_ERRO_OUTRO,
  TAB5_SDMMC_N_ERROS
} tab5_sdmmc_erro_t;

// Por slot (0 = cartao, 1 = C6). Espera = tempo na fila da trava das transacoes;
// posse = tempo com ela na mao (o comando inteiro).
typedef struct {
  uint32_t comandos;
  uint64_t bytes;
  uint64_t espera_total_us;
  uint32_t esperas_longas;          // espera > 20 ms
  uint32_t maior_espera_us;
  char     espera_tarefa[16];       // quem esperou mais
  uint32_t maior_posse_us;
  char     posse_tarefa[16];        // quem segurou mais
  uint32_t erros[TAB5_SDMMC_N_ERROS];
  uint32_t recuperacoes;            // prazo com o controlador preso: zerado
  uint32_t prazos_sem_preso;        // prazo sem preso (so lento)
  uint32_t acima_do_teto;           // transacoes com mais de TAB5_SDMMC_TETO_BYTES
} tab5_sdmmc_slot_med_t;

// O controlador como um todo.
typedef struct {
  uint32_t reinicios_pedidos;       // tab5_sd_controlador_reiniciar com o host de pe
  uint32_t reinicios_com_preso;     // ...e o controlador estava preso naquela hora
} tab5_sdmmc_geral_t;

void tab5_sdmmc_estatisticas(int slot, tab5_sdmmc_slot_med_t* out);
void tab5_sdmmc_geral(tab5_sdmmc_geral_t* out);
void tab5_sdmmc_estatisticas_zerar(void);

// As do cartao (montagens, velocidade) e da trava grande.
typedef struct {
  char     tarefa[16];
  uint32_t ms;
} tab5_sd_pior_t;

typedef struct {
  uint32_t janela_ms;               // tamanho da janela
  int      sd_khz;                  // a velocidade que a proxima montagem pede (s_sd_khz)
  int      real_khz;                // a real da montagem de pe (0 = desmontado agora)
  uint32_t montagens;               // montagens de verdade tentadas
  uint32_t montagens_falhas;
  uint32_t montagem_total_ms;       // soma (para a media)
  uint32_t montagem_maior_ms;
  uint32_t ctl_tomadas;             // a trava grande (s_controlador) - sai no C3
  uint32_t ctl_esperas_longas;      // espera > 20 ms
  tab5_sd_pior_t ctl_maior_espera;
  tab5_sd_pior_t ctl_maior_posse;
} tab5_sd_medidas_t;

void tab5_sd_medidas(tab5_sd_medidas_t* out);   // bloqueia como montar(): fora da interface
void tab5_sd_medidas_zerar(void);
```

### C1.2 — `tab5_sd.cpp`: estado das medidas

Logo depois de `static SemaphoreHandle_t s_controlador = nullptr;` (linha 83):

```cpp
// MEDIDAS (ADR-002, passo 0). Copiadas e mexidas sob este spinlock: quem
// escreve sao tarefas diferentes (cartao, c6enlace, sdio_read, console) e quem
// le e o console. Secoes curtas: so contas e uma copia de 16 bytes.
static portMUX_TYPE      s_med_mux = portMUX_INITIALIZER_UNLOCKED;
static tab5_sd_medidas_t s_med = { };
static int64_t           s_med_desde_us = 0;   // inicio da janela (0 = boot)

// O nome da tarefa atual, para o "quem". Fora da secao critica.
static void nome_tarefa(char (&d)[16])
{
  strlcpy(d, pcTaskGetName(NULL), sizeof(d));
}

static void med_ctl_espera(uint32_t ms)
{
  char nome[16];
  nome_tarefa(nome);
  portENTER_CRITICAL(&s_med_mux);
  ++s_med.ctl_tomadas;
  if (ms > 20) { ++s_med.ctl_esperas_longas; }
  if (ms > s_med.ctl_maior_espera.ms) { s_med.ctl_maior_espera.ms = ms; memcpy(s_med.ctl_maior_espera.tarefa, nome, 16); }
  portEXIT_CRITICAL(&s_med_mux);
}

static void med_ctl_posse(uint32_t ms)
{
  char nome[16];
  nome_tarefa(nome);
  portENTER_CRITICAL(&s_med_mux);
  if (ms > s_med.ctl_maior_posse.ms) { s_med.ctl_maior_posse.ms = ms; memcpy(s_med.ctl_maior_posse.tarefa, nome, 16); }
  portEXIT_CRITICAL(&s_med_mux);
}
```

### C1.3 — `tab5_sd.cpp`: medir a trava grande (substituir as linhas 90-104)

```cpp
void tab5_sd_controlador_travar(void)
{
  if (!s_controlador) { return; }
  const int64_t t0 = esp_timer_get_time();
  xSemaphoreTakeRecursive(s_controlador, portMAX_DELAY);
  // So a primeira tomada (a recursiva nao espera ninguem) conta espera.
  if (s_ctl_fundo++ == 0) {
    s_ctl_inicio = esp_timer_get_time();
    med_ctl_espera((uint32_t)((s_ctl_inicio - t0) / 1000));
  }
}
void tab5_sd_controlador_soltar(void)
{
  if (!s_controlador) { return; }
  if (--s_ctl_fundo == 0) {
    const uint32_t ms = (uint32_t)((esp_timer_get_time() - s_ctl_inicio) / 1000);
    if (ms > s_ctl_maior_ms) { s_ctl_maior_ms = ms; }
    med_ctl_posse(ms);
  }
  xSemaphoreGiveRecursive(s_controlador);
}
```

### C1.4 — `tab5_sd.cpp`: medir as montagens

Renomear `static bool montar_de_verdade(void)` (linha 330) para
`static bool montar_de_verdade_passos(void)` **sem mexer no corpo**, e logo depois dela:

```cpp
// A montagem de verdade, medida (quantas, quanto tempo cada uma).
static bool montar_de_verdade(void)
{
  const int64_t t0 = esp_timer_get_time();
  const bool ok = montar_de_verdade_passos();
  const uint32_t ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
  portENTER_CRITICAL(&s_med_mux);
  ++s_med.montagens;
  if (!ok) { ++s_med.montagens_falhas; }
  s_med.montagem_total_ms += ms;
  if (ms > s_med.montagem_maior_ms) { s_med.montagem_maior_ms = ms; }
  portEXIT_CRITICAL(&s_med_mux);
  return ok;
}
```
(As duas chamadas de `montar_de_verdade()` — `tab5_sd_montar` e `tab5_sd_emprestar` — ficam como
estão.) Declarar `static bool montar_de_verdade(void);` não é preciso: a definição vem antes dos
dois usos.

E as funções públicas (no fim do arquivo):

```cpp
void tab5_sd_medidas(tab5_sd_medidas_t* out)
{
  if (!out) { return; }
  trava();   // s_sd_khz e s_card mudam sob ela
  const int khz = s_sd_khz;
  const int real = s_card ? s_card->real_freq_khz : 0;
  destrava();
  portENTER_CRITICAL(&s_med_mux);
  *out = s_med;
  const int64_t desde = s_med_desde_us;
  portEXIT_CRITICAL(&s_med_mux);
  out->janela_ms = (uint32_t)((esp_timer_get_time() - desde) / 1000);
  out->sd_khz = khz;
  out->real_khz = real;
}

void tab5_sd_medidas_zerar(void)
{
  const int64_t agora = esp_timer_get_time();
  portENTER_CRITICAL(&s_med_mux);
  s_med = { };
  s_med_desde_us = agora;
  portEXIT_CRITICAL(&s_med_mux);
}
```

### C1.5 — `tab5_sd.cpp`: medir as transações (no wrap atual, linha 955)

Antes do wrap (depois de `foto_imprimir`), acrescentar:

```cpp
// MEDIDAS POR SLOT (ver tab5_sd.hpp). Escritas por quem acabou de fazer o
// comando; o console copia sob o mesmo spinlock.
static tab5_sdmmc_slot_med_t s_slot_med[TAB5_SDMMC_N_SLOTS] = { };
static tab5_sdmmc_geral_t    s_geral = { };

static int erro_indice(esp_err_t e)
{
  switch (e) {
    case ESP_ERR_TIMEOUT:          return TAB5_SDMMC_ERRO_PRAZO;
    case ESP_ERR_INVALID_CRC:      return TAB5_SDMMC_ERRO_CRC;
    case ESP_ERR_INVALID_RESPONSE: return TAB5_SDMMC_ERRO_RESPOSTA;
    case ESP_ERR_INVALID_SIZE:     return TAB5_SDMMC_ERRO_TAMANHO;
    case ESP_ERR_NOT_FOUND:        return TAB5_SDMMC_ERRO_SEM_CARTAO;
    case ESP_ERR_INVALID_STATE:    return TAB5_SDMMC_ERRO_ESTADO;
    default:                       return TAB5_SDMMC_ERRO_OUTRO;
  }
}

// Anota um comando. Sem log (roda na c6enlace e nos retornos do USB).
static void anotar(int slot, uint32_t bytes, uint32_t espera_us, uint32_t posse_us, esp_err_t ret)
{
  if (slot < 0 || slot >= TAB5_SDMMC_N_SLOTS) { return; }
  char nome[16];
  nome_tarefa(nome);
  portENTER_CRITICAL(&s_med_mux);
  tab5_sdmmc_slot_med_t& m = s_slot_med[slot];
  ++m.comandos;
  m.bytes += bytes;
  m.espera_total_us += espera_us;
  if (espera_us > 20000) { ++m.esperas_longas; }
  if (espera_us > m.maior_espera_us) { m.maior_espera_us = espera_us; memcpy(m.espera_tarefa, nome, 16); }
  if (posse_us > m.maior_posse_us)   { m.maior_posse_us = posse_us;   memcpy(m.posse_tarefa, nome, 16); }
  if (bytes > TAB5_SDMMC_TETO_BYTES) { ++m.acima_do_teto; }
  if (ret != ESP_OK) { ++m.erros[erro_indice(ret)]; }
  portEXIT_CRITICAL(&s_med_mux);
}

void tab5_sdmmc_estatisticas(int slot, tab5_sdmmc_slot_med_t* out)
{
  if (!out || slot < 0 || slot >= TAB5_SDMMC_N_SLOTS) { return; }
  portENTER_CRITICAL(&s_med_mux);
  *out = s_slot_med[slot];
  portEXIT_CRITICAL(&s_med_mux);
}

void tab5_sdmmc_geral(tab5_sdmmc_geral_t* out)
{
  if (!out) { return; }
  portENTER_CRITICAL(&s_med_mux);
  *out = s_geral;
  portEXIT_CRITICAL(&s_med_mux);
}

void tab5_sdmmc_estatisticas_zerar(void)
{
  portENTER_CRITICAL(&s_med_mux);
  memset(s_slot_med, 0, sizeof(s_slot_med));
  s_geral = { };
  portEXIT_CRITICAL(&s_med_mux);
}

// O controlador esta preso? (o comando anterior nao saiu da maquina). A mesma
// conta do wrap, num lugar so.
static bool controlador_preso(void)
{
  return SDMMC.cmd.start_command || SDMMC.status.command_fsm_states != 0 ||
         SDMMC.status.data_state_mc_busy;
}
```

No wrap (`__wrap_sdmmc_host_do_transaction`): trocar a linha `const bool preso = SDMMC.cmd...;`
(962-963) por `const bool preso = controlador_preso();`; dentro do `if (preso) {...}` acrescentar
`portENTER_CRITICAL(&s_med_mux); if (slot >= 0 && slot < TAB5_SDMMC_N_SLOTS) { ++s_slot_med[slot].recuperacoes; } portEXIT_CRITICAL(&s_med_mux);`
e no `else` o mesmo com `prazos_sem_preso`. **Atenção:** `s_criacao_mux` e `s_med_mux` são
spinlocks diferentes; nunca aninhar um dentro do outro. E trocar o começo/fim do wrap por:

```cpp
extern "C" esp_err_t __wrap_sdmmc_host_do_transaction(int slot, sdmmc_command_t* cmdinfo)
{
  const int64_t t0 = esp_timer_get_time();
  transacao_travar();
  const int64_t inicio = esp_timer_get_time();
  const esp_err_t ret = __real_sdmmc_host_do_transaction(slot, cmdinfo);
  if (ret == ESP_ERR_TIMEOUT) {
    ... (o bloco de hoje, igual, com as duas mudancas acima)
  }
  const int64_t fim = esp_timer_get_time();
  transacao_soltar();
  anotar(slot, cmdinfo->datalen, (uint32_t)(inicio - t0), (uint32_t)(fim - inicio), ret);
  return ret;
}
```

`controlador_preso()` e `s_geral` são definidos antes de `tab5_sd_controlador_reiniciar` (mova o
bloco de medidas para logo depois de `transacao_soltar`, antes de `tab5_sd_controlador_reiniciar`,
e deixe só o `extern "C" ... __real_...` onde está). No `tab5_sd_controlador_reiniciar`
(linha 844), dentro do `if (st.host_initialized)` e **antes** do `controlador_zerar`:

```cpp
    // Contador antes de mudar (ADR-002 passo 4): os resets preventivos
    // encontram o controlador preso alguma vez?
    const bool preso = controlador_preso();
    portENTER_CRITICAL(&s_med_mux);
    ++s_geral.reinicios_pedidos;
    if (preso) { ++s_geral.reinicios_com_preso; }
    portEXIT_CRITICAL(&s_med_mux);
```

### C1.6 — Console

`main/console/console_interno.hpp:118`: `void cmd_cartao(void);` → `void cmd_cartao(int argc, char** argv);`

`main/console.cpp:644`: `[](int, char**) { cmd_cartao(); },` → `[](int c, char** v) { cmd_cartao(c, v); },`
e no texto de uso (linha 642) trocar por:
`N_("cartao\tespaco, gravador do sistema e ate 10 arquivos por pasta\n" "cartao medidas [zerar]\tespera/posse do controlador SDMMC, montagens, kHz e erros"),`

`main/console/console_cartao.cpp`: antes de `void cmd_cartao(...)`:

```cpp
// cartao medidas [zerar]: o controlador SDMMC dividido (slot 0 = cartao, slot 1 = C6).
// ADR-002: a bateria zera, roda o teste e le.
static void cartao_medidas(bool zerar)
{
  if (zerar) {
    tab5_sd_medidas_zerar();
    tab5_sdmmc_estatisticas_zerar();
    printf("%s", tr("medidas zeradas: janela nova\n"));
    return;
  }
  tab5_sd_medidas_t m;
  tab5_sd_medidas(&m);
  const double horas = m.janela_ms / 3600000.0;
  printf(tr("--- controlador SDMMC: janela de %lu s ---\n"), (unsigned long)(m.janela_ms / 1000));
  printf(tr("cartao: pede %d kHz; real agora %d kHz%s\n"), m.sd_khz, m.real_khz,
         m.real_khz ? "" : tr(" (desmontado)"));
  printf(tr("montagens: %lu (%lu falha(s)), %.1f por hora, media %lu ms, maior %lu ms\n"),
         (unsigned long)m.montagens, (unsigned long)m.montagens_falhas,
         horas > 0 ? m.montagens / horas : 0.0,
         (unsigned long)(m.montagens ? m.montagem_total_ms / m.montagens : 0),
         (unsigned long)m.montagem_maior_ms);
  printf(tr("trava grande: %lu tomada(s); maior espera %lu ms (%s); maior posse %lu ms (%s); esperas > 20 ms: %lu\n"),
         (unsigned long)m.ctl_tomadas, (unsigned long)m.ctl_maior_espera.ms, m.ctl_maior_espera.tarefa,
         (unsigned long)m.ctl_maior_posse.ms, m.ctl_maior_posse.tarefa, (unsigned long)m.ctl_esperas_longas);
  static const char* const NOME[TAB5_SDMMC_N_SLOTS] = { "cartao", "C6" };
  for (int i = 0; i < TAB5_SDMMC_N_SLOTS; ++i) {
    tab5_sdmmc_slot_med_t s;
    tab5_sdmmc_estatisticas(i, &s);
    printf(tr("slot %d (%s): %lu comando(s), %.1f MB; espera media %.2f ms, maior %.1f ms (%s), > 20 ms: %lu; maior posse %.1f ms (%s)\n"),
           i, NOME[i], (unsigned long)s.comandos, s.bytes / 1e6,
           s.comandos ? s.espera_total_us / 1000.0 / s.comandos : 0.0,
           s.maior_espera_us / 1000.0, s.espera_tarefa, (unsigned long)s.esperas_longas,
           s.maior_posse_us / 1000.0, s.posse_tarefa);
    printf(tr("  erros: prazo %lu, crc %lu, resposta %lu, tamanho %lu, sem cartao %lu, estado %lu, outro %lu; "
              "recuperacoes %lu, prazos sem preso %lu; acima de 32 KB %lu\n"),
           (unsigned long)s.erros[TAB5_SDMMC_ERRO_PRAZO], (unsigned long)s.erros[TAB5_SDMMC_ERRO_CRC],
           (unsigned long)s.erros[TAB5_SDMMC_ERRO_RESPOSTA], (unsigned long)s.erros[TAB5_SDMMC_ERRO_TAMANHO],
           (unsigned long)s.erros[TAB5_SDMMC_ERRO_SEM_CARTAO], (unsigned long)s.erros[TAB5_SDMMC_ERRO_ESTADO],
           (unsigned long)s.erros[TAB5_SDMMC_ERRO_OUTRO], (unsigned long)s.recuperacoes,
           (unsigned long)s.prazos_sem_preso, (unsigned long)s.acima_do_teto);
  }
  tab5_sdmmc_geral_t g;
  tab5_sdmmc_geral(&g);
  printf(tr("reinicios preventivos: %lu pedido(s), %lu com o controlador preso\n"),
         (unsigned long)g.reinicios_pedidos, (unsigned long)g.reinicios_com_preso);
}
```
e `void cmd_cartao(void)` vira `void cmd_cartao(int argc, char** argv)` com, na primeira linha:
`if (argc >= 2 && eh(argv[1], "medidas")) { cartao_medidas(argc >= 3 && eh(argv[2], "zerar")); return; }`

### C1 — riscos e o que conferir
- `anotar()` roda na `c6enlace`: ~40 B de pilha a mais (nome[16] + registros). Conferir no
  aparelho `tarefas`: folga da `c6enlace` ≥ 2000 B depois de `c6 laco 50`.
- `tab5_sd_medidas()` pega `s_mutex`: no console pode esperar uma montagem (até ~1-2 s). Normal.
- Fora deste spec (ADR item 0, "usb_host em WARN"): vai junto da parte U (Fase 2).

---

## C2 — "mover + serializar o host"

### Arquivos
- **novos:** `main/hal/tab5_sdmmc.hpp`, `main/hal/tab5_sdmmc.cpp` (o GLOB_RECURSE do
  `main/CMakeLists.txt` já pega o `.cpp`).
- `main/hal/tab5_sd.cpp`, `main/hal/tab5_sd.hpp` — sai o que mudou de casa.
- `main/CMakeLists.txt` — os wraps novos.
- `main/hal/tab5_c6_enlace.cpp` — o `reiniciar` ganha o motivo.
- `main/console/console_rede.cpp`, `main/console/console_cartao.cpp` — os nomes novos.

### Escolha: trocar os chamadores (não repasse), com UMA exceção
As leituras saem de `tab5_sd.hpp` e os chamadores passam a usar `tab5_sdmmc_*`:

| Sai de tab5_sd.hpp | Vira | Chamadores (todos) |
|---|---|---|
| `tab5_sd_controlador_recuperacoes()` | `tab5_sdmmc_recuperacoes()` | `console_rede.cpp:507` |
| `tab5_sd_controlador_timeouts_sem_preso()` | `tab5_sdmmc_prazos_sem_preso()` | `console_rede.cpp:507` |
| `tab5_sd_controlador_foto_texto()` | `tab5_sdmmc_foto_texto()` | `console_rede.cpp:510` |
| `tab5_sdmmc_estatisticas/geral/_zerar` + tipos (do C1) | mesmos nomes, em `tab5_sdmmc.hpp` | `console_cartao.cpp` (só o `#include`) |

**Exceção (repasse fino até o C3):** `tab5_sd_controlador_reiniciar` fica em `tab5_sd.cpp`
porque ainda precisa tomar `s_controlador` antes (ordem das travas) — ganha o parâmetro
`const char* motivo` e chama `tab5_sdmmc_reiniciar(motivo)`. Chamadores (4):
`tab5_c6_enlace.cpp:279` → `("descida")`, `:333` → `("subida")`, `:392` → `("dormir")`,
`tab5_sd.cpp:1022` (`cru_recuperar`) → `("cru")`. No C3 o repasse some.

`tab5_sd_controlador_travar/soltar/maior_posse_ms` ficam até o C3.

### C2.1 — Wraps: nomes, assinaturas (IDF 5.5.5, `esp_driver_sdmmc/include/driver/sdmmc_host.h`) e se pegam

| Função | Assinatura | Quem chama, e o wrap pega? |
|---|---|---|
| `sdmmc_host_do_transaction` | `esp_err_t (int slot, sdmmc_command_t*)` | ponteiro `host.do_transaction` (valor tirado de `SDMMC_HOST_DEFAULT()` em `tab5_sd.o` e `eh_host_port_sdio.o`) → **pega** (já é assim hoje) |
| `sdmmc_host_init` | `esp_err_t (void)` | ponteiro `host.init` (vfs_fat, `cru_preparar`) e chamada direta `eh_host_port_sdio.c:380` → **pega** |
| `sdmmc_host_init_slot` | `esp_err_t (int, const sdmmc_slot_config_t*)` | direta: `vfs_fat_sdmmc.c:243`, `eh_host_port_sdio.c:399`, `tab5_sd.cpp:661` → **pega** |
| `sdmmc_host_deinit_slot` | `esp_err_t (int)` | ponteiro `deinit_p` (vfs `call_host_deinit`, `cru_soltar`) e direta `eh_host_port_sdio.c:320` → **pega** |
| `sdmmc_host_deinit` | `esp_err_t (void)` | só o ramo sem `SDMMC_HOST_FLAG_DEINIT_ARG` (nunca, a flag vem no DEFAULT) e IDF < 5.4 no esp_hosted → sem chamador real; embrulhada como guarda |
| `sdmmc_host_set_card_clk` | `esp_err_t (int, uint32_t freq_khz)` | ponteiro (`sdmmc_common.c:248`) → **pega**. **Não pega** a chamada interna de `init_slot` (mesmo `.c`, 400 kHz) → coberta porque o wrap de `init_slot` segura a trava a chamada inteira |
| `sdmmc_host_set_bus_width` | `esp_err_t (int, size_t width)` | ponteiro (`sdmmc_common.c:225`) → **pega**; a interna de `init_slot` → coberta como acima |
| `sdmmc_host_set_bus_ddr_mode` | `esp_err_t (int, bool)` | ponteiro → **pega** |
| `sdmmc_host_set_cclk_always_on` | `esp_err_t (int, bool)` | ponteiro (`sdmmc_cmd.c:150/216`) e direta de `sdmmc_transaction.c:473/496` (troca de tensão UHS, **dentro** do `do_transaction`) → **pega**, inclusive recursivo: por isso a trava é **recursiva** |
| `sdmmc_host_set_input_delay` | `esp_err_t (int, sdmmc_delay_phase_t)` | ponteiro, só se `input_delay_phase != 0` (nunca neste projeto) → pega |

Não embrulhadas (e por quê): `get_real_freq`, `get_state`, `get_slot_width`,
`check_buffer_alignment` (só leem); `io_int_enable` (mexe só no pino D1 do próprio slot);
`io_int_wait` (espera o semáforo de interrupção do SDIO por até 100 ms — **não pode** estar sob a
trava, senão o cartão espera 100 ms a cada volta da `sdio_read`).

Dentro de `tab5_sdmmc.cpp` o gerente chama sempre as `__real_*` (já está com a trava).

### C2.2 — Duas dependências escondidas que o C2 resolve (achadas no IDF)

1. **Contagem de slots do IDF errada → host apagado com o C6 de pé.** `esp_vfs_fat_sdmmc_mount`,
   se o `init_slot(0)` falhar, chama `deinit_p(0)` (cleanup, `vfs_fat_sdmmc.c:309-312`). O IDF
   desconta um slot que nunca contou (`sdmmc_host.c:862`) e, com o C6 de pé (contagem 1), vai a 0
   e **apaga o host inteiro** (fila, ISR, `s_request_mutex`) por baixo do SDIO. O mesmo vale ao
   contrário. Conserto: a contagem própria (`s_hw[slot].de_pe`) recusa `deinit_slot` de slot que
   não está de pé quando o outro está, e recusa se o IDF contar menos de 2 com os dois de pé.
2. **O divisor global fica com o slot errado.** `set_card_clk(A)` grava o divisor **global** do host,
   mas não mexe no "slot ativo" do IDF (`active_slot_num`). Se o IDF acha que o ativo é B, o
   próximo comando de B **não** chama `sdmmc_host_change_to_slot` e sai com o divisor de A.
   Divisores (P4, 160 MHz): 40 MHz → 4, 20 MHz → 8, 400 kHz → 10 (+20 no do cartão). Hoje é
   inofensivo porque os dois andam a 40 MHz e a trava grande separa as subidas; **com o C3** um
   SD em 20 MHz passaria a 40 MHz (CRC → falsa "falha com cartão respondendo") e o probing de um
   lado correria a 1 MHz. Conserto: o gerente espelha o slot ativo do IDF e marca o outro como
   "sujo"; antes do próximo comando dele, repõe o divisor (`__real_set_card_clk` com a frequência
   guardada + volta o "clock sempre ligado" se estava).

E uma terceira, que só aparece sem a trava grande, já tratada no wrap de `init_slot`:
3. **Host caindo entre `init()` e `init_slot()`.** O vfs (ou o esp_hosted) chama `host.init()`
   ("já iniciado", OK) e depois `init_slot`; se no meio o outro slot sair e levar o host junto,
   `init_slot` devolve `ESP_ERR_INVALID_STATE` (`sdmmc_host.c:636`). O wrap levanta o host de novo
   e repete uma vez.

### C2.3 — `main/hal/tab5_sdmmc.hpp` (arquivo inteiro)

```cpp
// GERENTE DO CONTROLADOR SDMMC (ADR-002) - dono unico do controlador do P4.
//
// O P4 tem UM controlador SDMMC com dois slots: slot 0 = cartao SD (hal/tab5_sd),
// slot 1 = enlace SDIO com o ESP32-C6 (esp_hosted, dono hal/tab5_c6_enlace).
// O driver do IDF ja troca de slot comando a comando (repoe divisor, atraso e
// prazo); o que nao e seguro e o que NAO passa por um comando: subir e descer
// host e slot, trocar o clock, a largura, o DDR. Este modulo segura UMA trava
// curta (mutex recursivo, com heranca de prioridade) em cada uma dessas chamadas
// e em cada comando - por desvio do link (--wrap, main/CMakeLists.txt), porque o
// IDF e o esp_hosted chamam direto. Nenhuma tarefa, nenhuma fila.
//
// ORDEM DAS TRAVAS: a do dono (s_mutex do cartao, sdio_bus_lock do esp_hosted)
// primeiro, esta depois. Nunca o contrario.
//
// Quem fala com este modulo: hal/tab5_sd, hal/tab5_c6_enlace e o console de
// diagnostico. App e servico nunca.
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "esp_err.h"

#define TAB5_SDMMC_SLOT_CARTAO 0
#define TAB5_SDMMC_SLOT_C6     1
#define TAB5_SDMMC_N_SLOTS     2
#define TAB5_SDMMC_TETO_BYTES  (32 * 1024)   // teto por transacao do slot 0 (aplicado no C3)

// ---- medidas (as mesmas do passo 0, que moraram em tab5_sd.hpp) ----
typedef enum { ... igual ao C1 ... } tab5_sdmmc_erro_t;
typedef struct { ... igual ao C1 ... } tab5_sdmmc_slot_med_t;

typedef struct {
  uint32_t reinicios_pedidos;       // reinicio pedido com o host de pe
  uint32_t reinicios_com_preso;     // ...e o controlador estava preso
  uint32_t recusas;                 // deinit recusado: apagaria o host com o outro slot de pe
  uint32_t ressincronias;           // divisor reposto antes de um comando (ver C2.2)
  uint32_t host_reerguido;          // init_slot achou o host caido e o subiu de novo
  const char* ultimo_motivo;        // o motivo do ultimo reinicio ("" = nenhum)
} tab5_sdmmc_geral_t;

void tab5_sdmmc_estatisticas(int slot, tab5_sdmmc_slot_med_t* out);
void tab5_sdmmc_geral(tab5_sdmmc_geral_t* out);
void tab5_sdmmc_estatisticas_zerar(void);   // so a janela; os totais do boot ficam

// ---- estado de cada slot, pela contagem PROPRIA (a do IDF e fragil) ----
typedef struct {
  bool     de_pe;        // init_slot deu certo e ainda nao houve deinit_slot
  bool     subindo;      // entre o init_slot e o primeiro set_card_clk acima de 400 kHz
  uint32_t khz;          // o ultimo clock pedido (0 = slot fora)
  int      largura;      // 1, 4 ou 8 bits
} tab5_sdmmc_estado_t;
void tab5_sdmmc_estado(int slot, tab5_sdmmc_estado_t* out);

// O cartao do slot 0 (o RCA dele), para a recuperacao mandar CMD13/CMD12.
// 0 = sem cartao. O tab5_sd chama depois de cada card_init que deu certo;
// o deinit_slot(0) zera sozinho.
void tab5_sdmmc_cartao(uint16_t rca);

// Reinicia o controlador por inteiro (maquina, DMA interno, "atualizar clock",
// fila de eventos) - so com o host de pe. 'motivo' e texto fixo (fica guardado).
// (Some no C4: vira tab5_sdmmc_recuperar.)
void tab5_sdmmc_reiniciar(const char* motivo);

// Prazos estourados desde o boot e a foto do ultimo (512 bytes de buffer).
uint32_t tab5_sdmmc_recuperacoes(void);
uint32_t tab5_sdmmc_prazos_sem_preso(void);
void     tab5_sdmmc_foto_texto(char* buf, size_t tam);
```

### C2.4 — `main/hal/tab5_sdmmc.cpp` (arquivo inteiro)

O bloco marcado **[MOVER]** é copiado de `tab5_sd.cpp` **sem mudar o texto** (só o que está dito):
linhas 745-796 (o comentário do `sdmmc_host_reset` e `controlador_zerar`), 857-947
(`FotoSdmmc`, contadores, `cartao_sair_da_transferencia`, `foto_texto`, `foto_imprimir`), e as
medidas do C1 (`s_med_mux`, `s_slot_med`, `s_geral`, `erro_indice`, `anotar`,
`tab5_sdmmc_estatisticas/geral/_zerar`, `controlador_preso`, `nome_tarefa`).

```cpp
#include "tab5_sdmmc.hpp"

#include "driver/sdmmc_host.h"
#include "sdmmc_cmd.h"          // MMC_SEND_STATUS, MMC_STOP_TRANSMISSION, MMC_R1_CURRENT_STATE
#include "hal/sdmmc_ll.h"       // sdmmc_ll_init_dma
#include "soc/sdmmc_struct.h"   // SDMMC: os registradores
extern "C" {
#include "sdmmc_internal.h"     // sdmmc_host_wait_for_event (interno do IDF; ver main/CMakeLists.txt)
}
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include <atomic>
#include <string.h>

static const char* TAG = "sdmmc";

// As funcoes de verdade do IDF (o --wrap as renomeia; ver main/CMakeLists.txt).
extern "C" {
esp_err_t __real_sdmmc_host_do_transaction(int slot, sdmmc_command_t* cmdinfo);
esp_err_t __real_sdmmc_host_init(void);
esp_err_t __real_sdmmc_host_init_slot(int slot, const sdmmc_slot_config_t* slot_config);
esp_err_t __real_sdmmc_host_deinit_slot(int slot);
esp_err_t __real_sdmmc_host_deinit(void);
esp_err_t __real_sdmmc_host_set_card_clk(int slot, uint32_t freq_khz);
esp_err_t __real_sdmmc_host_set_bus_width(int slot, size_t width);
esp_err_t __real_sdmmc_host_set_bus_ddr_mode(int slot, bool ddr_enabled);
esp_err_t __real_sdmmc_host_set_cclk_always_on(int slot, bool cclk_always_on);
esp_err_t __real_sdmmc_host_set_input_delay(int slot, sdmmc_delay_phase_t delay_phase);
esp_err_t sdmmc_host_reset(void);   // privada do IDF, simbolo exportado
}

// ---------------------------------------------------------------------------
// A TRAVA DO GERENTE (a antiga s_transacao do tab5_sd). Recursiva: o IDF chama
// o set_cclk_always_on de dentro do do_transaction (troca de tensao), e a
// recuperacao manda CMD13/CMD12 de dentro do wrap. Criada na primeira vez
// (pode chegar antes do tab5_sd_iniciar), sob spinlock.
// ---------------------------------------------------------------------------
static StaticSemaphore_t  s_trava_dados;
static SemaphoreHandle_t  s_trava = nullptr;
static esp_timer_handle_t s_foto_timer = nullptr;
static portMUX_TYPE       s_criacao_mux = portMUX_INITIALIZER_UNLOCKED;
static void foto_imprimir(void* arg);

// [MOVER] transacao_preparar() de tab5_sd.cpp:810-831, renomeando s_transacao -> s_trava
//         e s_transacao_dados -> s_trava_dados. Corpo igual.
static void travar(void)
{
  transacao_preparar();
  xSemaphoreTakeRecursive(s_trava, portMAX_DELAY);
}
static void soltar(void)
{
  xSemaphoreGiveRecursive(s_trava);
}

static bool slot_valido(int slot) { return slot >= 0 && slot < TAB5_SDMMC_N_SLOTS; }

// [MOVER] as medidas do C1: s_med_mux (aqui chamado s_med_mux), s_slot_med, s_geral,
//         nome_tarefa, erro_indice, anotar, tab5_sdmmc_estatisticas, tab5_sdmmc_geral,
//         tab5_sdmmc_estatisticas_zerar, controlador_preso. Corpos iguais.
//         tab5_sdmmc_estatisticas_zerar zera s_slot_med e s_geral, mas guarda e repoe
//         s_geral.ultimo_motivo (texto, nao contador).

// ---------------------------------------------------------------------------
// O QUE O GERENTE SABE DO HARDWARE (so mexido com a trava na mao)
// ---------------------------------------------------------------------------
struct SlotHw {
  bool     de_pe;
  bool     subindo;
  uint32_t khz;
  int      largura;
  bool     sujo;            // o divisor global no hardware NAO e o deste slot, e o IDF acha que e
  int64_t  mexeu_us;        // ultima subida/descida/troca de clock deste slot (usado no C4)
};
static SlotHw   s_hw[TAB5_SDMMC_N_SLOTS] = { };
static int      s_idf_ativo = -1;     // espelho do active_slot_num do IDF (sdmmc_host.c:104)
static uint16_t s_rca_cartao = 0;     // slot 0: o RCA do cartao (0 = sem cartao)

// Todo o estado volta a zero (o host caiu).
static void hw_zerar(void)
{
  memset(s_hw, 0, sizeof(s_hw));
  s_idf_ativo = -1;
  s_rca_cartao = 0;
}

// Um set_card_clk (ou o 400 kHz de um init_slot que nao terminou) trocou o divisor
// GLOBAL para o slot 'slot'. Se o IDF acha que o ativo e o outro, o proximo comando
// dele NAO repoe o divisor (so repoe quando o ativo muda): fica marcado "sujo".
static void divisor_trocado_por(int slot)
{
  if (s_idf_ativo >= 0 && s_idf_ativo != slot) { s_hw[s_idf_ativo].sujo = true; }
}

// Antes de um comando no slot: se ele esta sujo, repoe o divisor e o prazo de dados
// dele (o mesmo que o sdmmc_host_change_to_slot do IDF faria). O set_card_clk liga o
// "clock em baixo consumo" no fim: se o slot estava com o clock sempre ligado, volta.
static void divisor_conferir(int slot)
{
  SlotHw& h = s_hw[slot];
  if (!h.sujo || !h.de_pe || h.khz == 0) { return; }
  const bool sempre_ligado = (SDMMC.clkena.lp_enable & BIT(slot)) == 0;
  __real_sdmmc_host_set_card_clk(slot, h.khz);
  if (sempre_ligado) { __real_sdmmc_host_set_cclk_always_on(slot, true); }
  h.sujo = false;
  ++s_geral.ressincronias;   // com a trava na mao; o console le copiando (corrida de leitura aceitavel)
}
```
(`s_geral.ressincronias`, `recusas` e `host_reerguido` são escritos com a trava do gerente na mão;
para o console ler coerente, faça o incremento sob `s_med_mux`:
`portENTER_CRITICAL(&s_med_mux); ++s_geral.X; portEXIT_CRITICAL(&s_med_mux);` — é o padrão em todos
os contadores deste arquivo.)

```cpp
// [MOVER] o comentario grande do sdmmc_host_reset e controlador_zerar() (tab5_sd.cpp:745-796).
//         UMA mudanca: a linha 'sdmmc_host_set_cclk_always_on(slot, !baixo_consumo);' passa a
//         chamar __real_sdmmc_host_set_cclk_always_on (ja estamos com a trava).

// O slot para o "atualizar clock" do reset: o pedido, se estiver de pe; senao o outro.
static int slot_de_pe_para(int preferido)
{
  if (slot_valido(preferido) && s_hw[preferido].de_pe) { return preferido; }
  return s_hw[TAB5_SDMMC_SLOT_CARTAO].de_pe ? TAB5_SDMMC_SLOT_CARTAO : TAB5_SDMMC_SLOT_C6;
}

void tab5_sdmmc_reiniciar(const char* motivo)
{
  travar();
  sdmmc_host_state_t st = { };
  sdmmc_host_get_state(&st);
  if (st.host_initialized) {
    const bool preso = controlador_preso();
    portENTER_CRITICAL(&s_med_mux);
    ++s_geral.reinicios_pedidos;
    if (preso) { ++s_geral.reinicios_com_preso; }
    s_geral.ultimo_motivo = motivo ? motivo : "";
    portEXIT_CRITICAL(&s_med_mux);
    controlador_zerar(slot_de_pe_para(TAB5_SDMMC_SLOT_CARTAO));
  }
  soltar();
}

void tab5_sdmmc_cartao(uint16_t rca)
{
  travar();
  s_rca_cartao = rca;
  soltar();
}

void tab5_sdmmc_estado(int slot, tab5_sdmmc_estado_t* out)
{
  if (!out || !slot_valido(slot)) { return; }
  travar();
  out->de_pe = s_hw[slot].de_pe;
  out->subindo = s_hw[slot].subindo;
  out->khz = s_hw[slot].khz;
  out->largura = s_hw[slot].largura;
  soltar();
}

// [MOVER] FotoSdmmc, s_foto_sdmmc, s_recuperacoes, s_timeout_sem_preso,
//         cartao_sair_da_transferencia, foto_imprimir (tab5_sd.cpp:857-947). Mudancas:
//  - cartao_sair_da_transferencia: em vez de 'sdmmc_card_t* const c = s_card ? s_card : s_cru;
//    if (!c) { return -1; }' usar 'if (s_rca_cartao == 0) { return -1; }' e
//    'st.arg = (uint32_t)s_rca_cartao << 16;'
//  - tab5_sd_controlador_recuperacoes -> tab5_sdmmc_recuperacoes;
//    tab5_sd_controlador_timeouts_sem_preso -> tab5_sdmmc_prazos_sem_preso;
//    tab5_sd_controlador_foto_texto -> tab5_sdmmc_foto_texto (corpo igual).

// O PRAZO ESTOUROU: foto, e zera o controlador se ele ficou preso. Fora do
// wrap (noinline) para o quadro de pilha do caminho normal ficar pequeno
// (a c6enlace tem pouca folga). Com a trava na mao. Sem log.
static __attribute__((noinline)) void prazo_estourado(int slot, const sdmmc_command_t* cmdinfo, int64_t inicio)
{
  // [MOVER] o corpo do 'if (ret == ESP_ERR_TIMEOUT) { ... }' do wrap de hoje
  //         (tab5_sd.cpp:961-999, ja com as mudancas do C1), trocando 'controlador_zerar(slot)'
  //         por 'controlador_zerar(slot_de_pe_para(slot))'.
}

// ---------------------------------------------------------------------------
// OS DESVIOS (main/CMakeLists.txt). Cada um segura a trava so durante a chamada.
// Sem ESP_LOG aqui dentro (rodam na c6enlace e nos retornos do USB).
// ---------------------------------------------------------------------------
extern "C" esp_err_t __wrap_sdmmc_host_do_transaction(int slot, sdmmc_command_t* cmdinfo)
{
  const int64_t t0 = esp_timer_get_time();
  travar();
  const int64_t inicio = esp_timer_get_time();
  if (slot_valido(slot)) { divisor_conferir(slot); }
  const esp_err_t ret = __real_sdmmc_host_do_transaction(slot, cmdinfo);
  // O IDF marca o slot ativo ao mandar o comando (sdmmc_host_start_command); so o
  // tamanho invalido volta antes disso.
  if (slot_valido(slot) && s_hw[slot].de_pe && ret != ESP_ERR_INVALID_SIZE) { s_idf_ativo = slot; }
  if (ret == ESP_ERR_TIMEOUT) { prazo_estourado(slot, cmdinfo, inicio); }
  const int64_t fim = esp_timer_get_time();
  soltar();
  anotar(slot, cmdinfo->datalen, (uint32_t)(inicio - t0), (uint32_t)(fim - inicio), ret);
  return ret;
}

// Subir o host: dois slots subindo juntos davam abort no driver (13/11/2026).
extern "C" esp_err_t __wrap_sdmmc_host_init(void)
{
  travar();
  const esp_err_t r = __real_sdmmc_host_init();
  soltar();
  return r;
}

extern "C" esp_err_t __wrap_sdmmc_host_init_slot(int slot, const sdmmc_slot_config_t* cfg)
{
  travar();
  esp_err_t r = __real_sdmmc_host_init_slot(slot, cfg);
  // O host caiu entre o init() de quem chama e este init_slot (o outro slot saiu e
  // levou o host): sobe de novo e repete uma vez.
  if (r == ESP_ERR_INVALID_STATE && __real_sdmmc_host_init() == ESP_OK) {
    hw_zerar();
    r = __real_sdmmc_host_init_slot(slot, cfg);
    portENTER_CRITICAL(&s_med_mux); ++s_geral.host_reerguido; portEXIT_CRITICAL(&s_med_mux);
  }
  if (slot_valido(slot)) {
    if (r == ESP_OK) {
      // O IDF deixou este slot ativo, com 400 kHz e 1 bit (sdmmc_host.c:826-841).
      SlotHw& h = s_hw[slot];
      h.de_pe = true; h.subindo = true; h.khz = 400; h.largura = 1; h.sujo = false;
      h.mexeu_us = esp_timer_get_time();
      s_idf_ativo = slot;
    } else {
      // Falhou no meio: o 400 kHz pode ter ido para o hardware sem o IDF trocar o ativo.
      divisor_trocado_por(slot);
    }
  }
  soltar();
  return r;
}

extern "C" esp_err_t __wrap_sdmmc_host_deinit_slot(int slot)
{
  if (!slot_valido(slot)) { return __real_sdmmc_host_deinit_slot(slot); }   // o IDF responde INVALID_ARG
  travar();
  const int outro = 1 - slot;
  bool recusa = false;
  if (s_hw[outro].de_pe) {
    // Com o outro slot de pe, o IDF so pode descontar ESTE se ele estiver contado:
    // senao a contagem dele chega a 0 e o host inteiro cai (sdmmc_host.c:906-923).
    sdmmc_host_state_t st = { };
    sdmmc_host_get_state(&st);
    recusa = !s_hw[slot].de_pe || st.num_of_init_slots < 2;
  }
  esp_err_t r = ESP_OK;
  if (recusa) {
    portENTER_CRITICAL(&s_med_mux); ++s_geral.recusas; portEXIT_CRITICAL(&s_med_mux);
  } else {
    r = __real_sdmmc_host_deinit_slot(slot);
    if (r == ESP_OK) {
      if (s_hw[outro].de_pe) {
        s_hw[slot] = { };
        s_hw[slot].mexeu_us = esp_timer_get_time();
        s_idf_ativo = -1;   // o IDF zera o ativo (sdmmc_host.c:865)
        if (slot == TAB5_SDMMC_SLOT_CARTAO) { s_rca_cartao = 0; }
      } else {
        hw_zerar();         // era o ultimo: o host caiu
        s_hw[slot].mexeu_us = esp_timer_get_time();
      }
    }
  }
  soltar();
  return r;
}

extern "C" esp_err_t __wrap_sdmmc_host_deinit(void)
{
  travar();
  esp_err_t r;
  if (s_hw[0].de_pe && s_hw[1].de_pe) {
    // Apagaria o host com os dois slots de pe: nunca.
    portENTER_CRITICAL(&s_med_mux); ++s_geral.recusas; portEXIT_CRITICAL(&s_med_mux);
    r = ESP_ERR_INVALID_STATE;
  } else {
    r = __real_sdmmc_host_deinit();
    if (r == ESP_OK) { hw_zerar(); }
  }
  soltar();
  return r;
}

extern "C" esp_err_t __wrap_sdmmc_host_set_card_clk(int slot, uint32_t freq_khz)
{
  travar();
  const esp_err_t r = __real_sdmmc_host_set_card_clk(slot, freq_khz);
  if (slot_valido(slot)) {
    divisor_trocado_por(slot);   // mesmo se falhou: o divisor pode ter mudado no meio
    if (r == ESP_OK) {
      SlotHw& h = s_hw[slot];
      h.khz = freq_khz;
      h.sujo = false;
      if (freq_khz > 400) { h.subindo = false; }   // fim do card_init (sdmmc_init_host_frequency)
      h.mexeu_us = esp_timer_get_time();
    }
  }
  soltar();
  return r;
}

extern "C" esp_err_t __wrap_sdmmc_host_set_bus_width(int slot, size_t width)
{
  travar();
  const esp_err_t r = __real_sdmmc_host_set_bus_width(slot, width);
  if (r == ESP_OK && slot_valido(slot)) { s_hw[slot].largura = (int)width; }
  soltar();
  return r;
}

extern "C" esp_err_t __wrap_sdmmc_host_set_bus_ddr_mode(int slot, bool ddr_enabled)
{
  travar();
  const esp_err_t r = __real_sdmmc_host_set_bus_ddr_mode(slot, ddr_enabled);
  soltar();
  return r;
}

extern "C" esp_err_t __wrap_sdmmc_host_set_cclk_always_on(int slot, bool cclk_always_on)
{
  travar();   // recursiva: pode chegar de dentro do do_transaction (troca de tensao)
  const esp_err_t r = __real_sdmmc_host_set_cclk_always_on(slot, cclk_always_on);
  soltar();
  return r;
}

// O atraso de entrada e GLOBAL como o divisor. Neste projeto ninguem o usa (fase 0
// e o padrao e o IDF so chama com fase != 0). Se um dia usar, a ressincronia acima
// NAO repoe a fase: conferir antes.
extern "C" esp_err_t __wrap_sdmmc_host_set_input_delay(int slot, sdmmc_delay_phase_t delay_phase)
{
  travar();
  const esp_err_t r = __real_sdmmc_host_set_input_delay(slot, delay_phase);
  soltar();
  return r;
}
```

### C2.5 — `tab5_sd.cpp`
1. `#include "tab5_sdmmc.hpp"` junto dos outros.
2. **Apagar** (já movidos): linhas 745-796, 798-840 (`s_transacao`, `transacao_*`), 857-1003
   (foto, contadores, `cartao_sair_da_transferencia`, `foto_*`, o wrap) e as medidas do C1 que foram
   para o gerente (`s_slot_med`, `s_geral`, `erro_indice`, `anotar`, `tab5_sdmmc_estatisticas*`,
   `tab5_sdmmc_geral`, `controlador_preso`). **Ficam** em `tab5_sd.cpp`: `s_med_mux`, `s_med`,
   `nome_tarefa`, `med_ctl_*`, `tab5_sd_medidas*` (são do cartão). Os includes de baixo nível
   (`sdmmc_ll.h`, `sdmmc_struct.h`, `sdmmc_internal.h`, `gpio.h`) ficam — não custam e evitam
   quebrar a compilação.
3. `tab5_sd_controlador_reiniciar` vira o repasse:
   ```cpp
   // REPASSE ATE O C3: a trava grande primeiro (ordem: ela, depois a do gerente),
   // o reset de verdade no gerente (hal/tab5_sdmmc).
   void tab5_sd_controlador_reiniciar(const char* motivo)
   {
     tab5_sd_controlador_travar();
     tab5_sdmmc_reiniciar(motivo);
     tab5_sd_controlador_soltar();
   }
   ```
   e `cru_recuperar` chama `tab5_sd_controlador_reiniciar("cru");`.
4. Registrar o RCA: em `montar_de_verdade_passos`, logo depois de `s_ultima_falhou = false;`
   (linha 396): `tab5_sdmmc_cartao(s_card->rca);`. Em `cru_preparar`, antes de
   `s_cru_recuperacoes = 0;...` (linha 670): `tab5_sdmmc_cartao(s_cru->rca);`. Em `cru_recuperar`,
   depois do `sdmmc_card_init(&host, s_cru);` (linha 1035): `tab5_sdmmc_cartao(s_cru->rca);` (o
   card_init pode dar RCA novo). Na desmontagem nada: o `deinit_slot(0)` zera.
5. Comentários que citam a `s_transacao`/o wrap "abaixo" passam a citar `hal/tab5_sdmmc.cpp`
   (linhas 1011-1018 e 742-744).

### C2.6 — `tab5_sd.hpp`
- Apagar as linhas 50-66 de hoje (reiniciar, recuperacoes, timeouts, foto) e no lugar:
  ```cpp
  // Reinicia o controlador SDMMC (ver hal/tab5_sdmmc.hpp) com a trava acima ja
  // tomada. 'motivo' e texto fixo. Repasse ate o C3 do ADR-002.
  void tab5_sd_controlador_reiniciar(const char* motivo);
  ```
- Apagar o bloco `tab5_sdmmc_*` do C1 (tipos e funções; foram para `tab5_sdmmc.hpp`). Ficam
  `tab5_sd_pior_t`, `tab5_sd_medidas_t`, `tab5_sd_medidas*`.

### C2.7 — `main/CMakeLists.txt` (substituir as linhas 266-270)

```cmake
# O GERENTE DO CONTROLADOR SDMMC (hal/tab5_sdmmc.cpp, docs/ADR-002): o cartao (slot 0)
# e o SDIO do C6 (slot 1) dividem um controlador. Cada comando e cada mudanca do
# host (subir/descer host e slot, clock, largura, DDR, clock sempre ligado, atraso)
# passa por uma trava curta la; o prazo estourado zera o controlador (o IDF so para
# o DMA). O IDF e o esp_hosted chamam direto ou por ponteiro de SDMMC_HOST_DEFAULT():
# os dois caem no desvio.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=sdmmc_host_do_transaction"
                                                 "-Wl,--wrap=sdmmc_host_init"
                                                 "-Wl,--wrap=sdmmc_host_init_slot"
                                                 "-Wl,--wrap=sdmmc_host_deinit_slot"
                                                 "-Wl,--wrap=sdmmc_host_deinit"
                                                 "-Wl,--wrap=sdmmc_host_set_card_clk"
                                                 "-Wl,--wrap=sdmmc_host_set_bus_width"
                                                 "-Wl,--wrap=sdmmc_host_set_bus_ddr_mode"
                                                 "-Wl,--wrap=sdmmc_host_set_cclk_always_on"
                                                 "-Wl,--wrap=sdmmc_host_set_input_delay"
                                                 "-Wl,--undefined=__wrap_sdmmc_host_do_transaction"
                                                 "-Wl,--undefined=__wrap_sdmmc_host_init"
                                                 "-Wl,--undefined=__wrap_sdmmc_host_init_slot"
                                                 "-Wl,--undefined=__wrap_sdmmc_host_deinit_slot"
                                                 "-Wl,--undefined=__wrap_sdmmc_host_deinit"
                                                 "-Wl,--undefined=__wrap_sdmmc_host_set_card_clk"
                                                 "-Wl,--undefined=__wrap_sdmmc_host_set_bus_width"
                                                 "-Wl,--undefined=__wrap_sdmmc_host_set_bus_ddr_mode"
                                                 "-Wl,--undefined=__wrap_sdmmc_host_set_cclk_always_on"
                                                 "-Wl,--undefined=__wrap_sdmmc_host_set_input_delay")
```
E no comentário das linhas 163-165 trocar "o reinicio do controlador (hal/tab5_sd.cpp)" por
"(hal/tab5_sdmmc.cpp)".

### C2.8 — Chamadores
- `tab5_c6_enlace.cpp:279` → `tab5_sd_controlador_reiniciar("descida");`, `:333` →
  `if (sem_reset) { tab5_sd_controlador_reiniciar("subida"); }`, `:392` →
  `tab5_sd_controlador_reiniciar("dormir");`.
- `console_rede.cpp`: `#include "tab5_sdmmc.hpp"`; linha 507 usa `tab5_sdmmc_recuperacoes()` e
  `tab5_sdmmc_prazos_sem_preso()`; linha 510 `tab5_sdmmc_foto_texto(...)`.
- `console_cartao.cpp`: `#include "tab5_sdmmc.hpp"`; em `cartao_medidas` acrescentar, antes da
  linha dos reinícios:
  ```cpp
  for (int i = 0; i < TAB5_SDMMC_N_SLOTS; ++i) {
    tab5_sdmmc_estado_t e;
    tab5_sdmmc_estado(i, &e);
    printf(tr("slot %d: %s, %lu kHz pedidos, %d bit(s)%s\n"), i, e.de_pe ? tr("de pe") : tr("fora"),
           (unsigned long)e.khz, e.largura, e.subindo ? tr(" (subindo)") : "");
  }
  sdmmc_host_state_t st = { };
  sdmmc_host_get_state(&st);
  printf(tr("IDF: host %s, %d slot(s) contados\n"), st.host_initialized ? tr("ligado") : tr("desligado"), st.num_of_init_slots);
  ```
  (incluir `"driver/sdmmc_host.h"`), e na linha dos reinícios acrescentar
  `; recusas %lu, ressincronias %lu, host reerguido %lu; ultimo motivo '%s'` com os campos novos.

### C2 — ordem das travas, riscos e o que conferir
- Ordem: `s_mutex`/`s_cru_mutex`/`sdio_bus_lock` → `s_controlador` → gerente → `s_request_mutex`
  do IDF. O repasse respeita (trava grande, depois a do gerente). Nenhum wrap chama `tab5_sd_*`.
- **Risco: um wrap não pegar** (o `.o` não puxado) → o sintoma é "recusas/ressincronias sempre 0"
  e o `cartao medidas` sem slot de pé. Conferir no aparelho que o slot 0 aparece "de pe, 40000 kHz,
  4 bits" com o cartão montado e o slot 1 "de pe, 40000 kHz, 4 bits" com o C6 acordado. Conferir
  também no mapa do link (`build/*.map`, pelo pipeline) que existem os 10 `__wrap_sdmmc_host_*`.
- **Risco: ressincronia errada** (reposição a mais): custa ~3 comandos de clock (µs). O número de
  `ressincronias` deve ser pequeno (≈ uma por subida/descida do outro slot), não um por comando.
- **Risco: recusa indevida** deixa pinos do slot configurados. Meta: `recusas = 0` na bateria; se
  aparecer, investigar antes do C3.
- Pilha da c6enlace: `prazo_estourado` é `noinline`; o caminho normal do wrap só tem 3 `int64_t`.
- Testes extras do ADR para este passo: `c6 laco 200`; 20× `pendrive ligar` → ejetar no Mac
  (manual, a serial some — fica com o usuário).

---

## C3 — "tirar a trava grande" + teto de 32 KB

### O que sai (todos os usos de hoje, com âncora)

| Arquivo:linha (hoje) | O que é | Fica assim |
|---|---|---|
| `tab5_sd.hpp:26-48` | comentário + `tab5_sd_controlador_travar/soltar/maior_posse_ms` | apagar; no lugar, 3 linhas: "O controlador SDMMC e dividido com o C6: quem cuida dele e hal/tab5_sdmmc (ADR-002). Este modulo so segura s_mutex/s_cru_mutex; a trava do gerente vem depois delas." |
| `tab5_sd.hpp` (repasse do C2) | `tab5_sd_controlador_reiniciar` | apagar |
| `tab5_sd.cpp:81-108` | `s_controlador`, `s_ctl_*`, travar/soltar/maior_posse | apagar (com `med_ctl_*`) |
| `tab5_sd.cpp:209` | criação de `s_controlador` | apagar a linha |
| `tab5_sd.cpp:358`, `:370` | montar_de_verdade | apagar as duas linhas |
| `tab5_sd.cpp:511`, `:514` | desmontar_de_verdade | apagar; o comentário de 513 vira "s_card so muda sob s_mutex" |
| `tab5_sd.cpp:628`, `:633` | cru_soltar | apagar; idem comentário de 632 |
| `tab5_sd.cpp:652`, `:655`, `:663` | cru_preparar | apagar (o comentário de 663 também) |
| `tab5_sd.cpp` repasse `tab5_sd_controlador_reiniciar` | | apagar; `cru_recuperar` chama `tab5_sdmmc_reiniciar("cru")` |
| `tab5_sd.cpp:1015-1018, 1021, 1026/1028, 1034/1036` | cru_recuperar | apagar as tomadas; o comentário "A TRAVA DO CONTROLADOR E POR OPERACAO..." vira "Cada comando passa pela trava curta do gerente; esperar o cartao sair de ocupado nao segura nada." |
| `tab5_sd_medidas_t` | campos `ctl_*` | apagar os 4 campos e as 2 linhas do `cartao medidas` ("trava grande") |
| `tab5_marcos.cpp:2`, `:79-80`, `:84/86`, `:93/95`, `:99-100`, `:103/105` | setores | ver C3.1 |
| `tab5_c6_sono.cpp:6` e `:200-221` | include + wraps de `eh_host_port_sdio_card_deinit/deinit` | apagar os dois wraps e o comentário de 203-205; apagar o include se nada mais do `tab5_sd` for usado no arquivo (hoje nada) |
| `main/CMakeLists.txt:263-264` e comentário `:274-277` | `--wrap=eh_host_port_sdio_card_deinit/deinit` | apagar as duas linhas e o comentário |
| `tab5_c6_enlace.cpp:3` | include | trocar por `#include "tab5_sdmmc.hpp"   // o gerente do controlador (dividido com o cartao)` |
| `tab5_c6_enlace.cpp:279` | descer_enlace | `tab5_sdmmc_reiniciar("descida");` |
| `tab5_c6_enlace.cpp:325-346` | subir | ver C3.2 |
| `tab5_c6_enlace.cpp:392` | dormir | `tab5_sdmmc_reiniciar("dormir");` |
| `tab5_c6_enlace.hpp:34-37` | regra "não segurar a trava do controlador" | apagar o parágrafo |
| `console_rede.cpp:27`, `:504-505` | "maior posse da trava do controlador" | apagar as duas linhas do printf; include passa a ser só `tab5_sdmmc.hpp` |

### C3.1 — `tab5_marcos.cpp`: o teto (o lugar exato)

O teto fica **nos desvios de setor** (`__wrap_sdmmc_read_sectors` / `__wrap_sdmmc_write_sectors`),
porque é ali que o pedido grande do FatFs (e do pendrive, 64 KB) entra; um comando CMD18/CMD25
não pode ser cortado depois de começar. Cada pedaço é um comando; entre um e outro a trava do
gerente fica livre e o C6 passa. O `acima_do_teto` do `cartao medidas` prova (tem que ficar 0).

```cpp
#include "tab5_sdmmc.hpp"   // TAB5_SDMMC_TETO_BYTES (no lugar do include do tab5_sd.hpp)

// O TETO POR TRANSACAO (ADR-002): no maximo TAB5_SDMMC_TETO_BYTES por comando no
// slot 0. Uma leitura grande do cartao vira varios comandos; entre eles a trava
// do gerente fica livre e o C6 (slot 1) espera no maximo um pedaco (~2 ms a 40 MHz).
// Os pedacos comecam em multiplos de 32 KB do buffer: o alinhamento para o DMA
// continua o mesmo do pedido.
static size_t teto_setores(const sdmmc_card_t* card)
{
  const size_t setor = card->csd.sector_size;
  return setor ? (size_t)TAB5_SDMMC_TETO_BYTES / setor : (size_t)-1;
}

extern "C" esp_err_t __wrap_sdmmc_read_sectors(sdmmc_card_t* card, void* dst, size_t bloco, size_t n)
{
  tab5_marco("sd: le setores", (int32_t)n);
  const size_t teto = teto_setores(card);
  uint8_t* p = (uint8_t*)dst;
  while (n > 0) {
    const size_t k = (n < teto) ? n : teto;
    const esp_err_t r = __real_sdmmc_read_sectors(card, p, bloco, k);
    if (r != ESP_OK) { return r; }
    p += k * card->csd.sector_size;
    bloco += k;
    n -= k;
  }
  return ESP_OK;
}

extern "C" esp_err_t __wrap_sdmmc_write_sectors(sdmmc_card_t* card, const void* src, size_t bloco, size_t n)
{
  tab5_marco("sd: escreve setores", (int32_t)n);
  const size_t teto = teto_setores(card);
  const uint8_t* p = (const uint8_t*)src;
  while (n > 0) {
    const size_t k = (n < teto) ? n : teto;
    const esp_err_t r = __real_sdmmc_write_sectors(card, p, bloco, k);
    if (r != ESP_OK) { return r; }
    p += k * card->csd.sector_size;
    bloco += k;
    n -= k;
  }
  return ESP_OK;
}

// Apagar setores: sem teto e sem trava propria. Hoje sem chamador (CONFIG_FATFS_USE_TRIM
// desligado). Se ligar: o CMD38 e R1B e o IDF espera o cartao DENTRO do comando, com a
// trava do gerente - o C6 esperaria o apagamento inteiro.
extern "C" esp_err_t __wrap_sdmmc_erase_sectors(sdmmc_card_t* card, size_t bloco, size_t n, sdmmc_erase_arg_t arg)
{
  return __real_sdmmc_erase_sectors(card, bloco, n, arg);
}
```
Comentário das linhas 72-74 e 79-80: trocar pelo de cima. O comentário do CMake (linhas 280-283
"setores do cartao") fica.

### C3.2 — `tab5_c6_enlace.cpp`: `subir` sem a trava grande

```cpp
// SUBIR: init + connect. Cada passo que mexe no controlador dividido com o cartao
// (host, slot 1, clock, cada comando) passa pela trava curta do gerente
// (hal/tab5_sdmmc); o cartao segue trabalhando no meio.
// sem_reset=true (ACORDAR): zera o controlador antes, para o SDIO subir limpo.
static tab5_c6_enlace_resposta_t subir(bool sem_reset)
{
  s_estado = TAB5_C6_ENLACE_SUBINDO;
  s_subida_sem_reset = sem_reset;
  if (sem_reset) { tab5_sdmmc_reiniciar("subida"); }
  int rc = esp_hosted_init();
  if (rc != 0) {
    s_subida_sem_reset = false;
    ... (resto igual, sem o tab5_sd_controlador_soltar)
  }
  rc = esp_hosted_connect_to_slave();
  s_subida_sem_reset = false;
  ... (resto igual)
}
```
O comentário de `descer_enlace` (linhas 272-275, "A trava do controlador NAO fica presa...") vira
"O controlador e zerado pelo gerente (hal/tab5_sdmmc) antes do deinit".

### C3.3 — As dependências escondidas da trava grande, uma a uma

| O que a trava grande garantia | Quem garante depois do C3 |
|---|---|
| Dois `sdmmc_host_init` juntos (abort de 13/11) | wrap de `init` (C2) |
| `init_slot(1)` trocando o divisor global no meio de uma transferência do cartão | o wrap de `init_slot` segura a trava a chamada inteira; uma transferência segura a mesma trava |
| Divisor certo depois de um `set_card_clk` do outro slot (C6 a 400 kHz no card_init x SD a 20/40 MHz) | ressincronia do divisor (C2.2, item 2) |
| Contagem de slots / host apagado por um cleanup do vfs ou do esp_hosted | contagem própria + recusa (C2.2, item 1) |
| Host caindo entre `init()` e `init_slot()` | wrap de `init_slot` levanta de novo (C2.2, item 3) |
| `reiniciar` lendo `s_card`/`s_cru` sem corrida com a desmontagem | o gerente usa a própria contagem e o RCA registrado; o `deinit_slot(0)` zera o RCA sob a trava |
| `cru_recuperar` / `card_init` do cartão cru x C6 | idem: card_init é uma sequência de comandos, cada um na trava curta |
| `card_deinit`/`deinit` do esp_hosted (wraps do `tab5_c6_sono`) | `deinit_slot` embrulhado; o `free` do card e do buffer é memória do esp_hosted, não do controlador |
| Fila de eventos do IDF (`handle_idle_state_events` comendo resto do outro slot) | já era por transação (`controlador_zerar` esvazia sob a trava) |
| Pinos: cada slot tem os seus (cartão G39-G44, C6 G8-G13); LDO só do cartão (esp_hosted sem LDO: `CONFIG_ESP_HOSTED_SD_PWR_CTRL_LDO_INTERNAL_IO` desligado) | nada a fazer |
| `io_int_wait` (semáforo do host) com o host apagado por baixo | a recusa do `deinit_slot` (o host nunca cai com o slot 1 de pé) |
| `get_real_freq` lendo o divisor global com o outro slot ativo | **não garantido** — `card->real_freq_khz` pode sair errado (só cosmético; o `cartao medidas` mostra o kHz pedido pelo gerente) |

### C3 — riscos e o que conferir
- É o passo delicado (ADR). Conferir com `cartao medidas` depois de `c6 laco 50`: `acima de 32 KB 0`,
  `recusas 0`, slot 0 com `maior espera` < ~20 ms.
- Escrita: cada CMD25 tem no máximo 32 KB; cartões gravam um pouco mais devagar com comandos
  menores. A meta é só de leitura; anotar `usb ler` e, se houver, a cópia do Arquivos (KB/s no log).
- Deadlock: com a trava grande fora, a única ordem é dono → gerente. Conferir que nenhum `ouvinte`
  do enlace chama `tab5_sd_*` (hoje nenhum).

---

## C4 — "recuperação honesta"

### Arquivos
`main/hal/tab5_sdmmc.hpp/.cpp`, `main/hal/tab5_sd.cpp`, `main/hal/tab5_sd.hpp`,
`main/hal/tab5_c6_enlace.cpp`, `main/console/console_cartao.cpp`.

### C4.1 — API nova em `tab5_sdmmc.hpp` (no lugar de `tab5_sdmmc_reiniciar`, que sai)

```cpp
// RECUPERAR: o unico caminho de reset do controlador. Zera maquina, DMA interno,
// "atualizar clock" e a fila de eventos; no slot 0 com cartao registrado, pergunta
// o estado (CMD13) e, se ele parou no meio de uma transferencia, manda o STOP (CMD12).
// Nunca repete o comando de ninguem. Avisa o ouvinte do slot (fora da trava).
// 'motivo' e texto fixo. false = o host nao estava de pe (nada feito).
bool tab5_sdmmc_recuperar(int slot, const char* motivo);

// O mesmo, so se o controlador estiver preso agora (o reset "preventivo" do gerente
// do C6). Conta pedidos e feitos.
bool tab5_sdmmc_recuperar_se_preso(int slot, const char* motivo);

// OUVINTE do dono de um slot: chamado depois de uma recuperacao daquele slot, na
// tarefa que recuperou e SEM a trava do gerente - mas possivelmente com a trava do
// proprio dono na mao (a recuperacao pode nascer dentro de um comando dele). Por
// isso: so marca algo atomico e volta. Nada de log, de trava, de esperar.
// 'cartao_respondeu': slot 0, o CMD13 voltou; slot 1, sempre true.
typedef void (*tab5_sdmmc_ouvinte_t)(int slot, bool cartao_respondeu);
bool tab5_sdmmc_ouvir(int slot, tab5_sdmmc_ouvinte_t cb);   // um por slot; false = ja havia

// Quanto tempo (ms) desde que o controlador foi mexido por OUTRO caminho que nao o
// meu slot: recuperacao de qualquer slot, ou subida/descida/clock do outro slot.
// 0 enquanto o outro slot esta "subindo" (init_slot ate o clock final). Para o dono
// saber se uma falha agora e passageira.
uint32_t tab5_sdmmc_ms_desde_perturbacao(int meu_slot);
```
`tab5_sdmmc_geral_t` ganha `uint32_t preventivos_pedidos, preventivos_feitos;` e perde
`reinicios_pedidos/reinicios_com_preso` (o console troca a linha).

### C4.2 — `tab5_sdmmc.cpp`

```cpp
static std::atomic<tab5_sdmmc_ouvinte_t> s_ouvinte[TAB5_SDMMC_N_SLOTS] = { };
static int64_t s_recuperou_us = 0;          // ultima recuperacao (qualquer slot), sob a trava
static bool    s_aviso[TAB5_SDMMC_N_SLOTS];      // aviso pendente (sob a trava)
static bool    s_aviso_resp[TAB5_SDMMC_N_SLOTS];

// Recupera com a trava na mao. Conta, anota a perturbacao, deixa o aviso pendente.
static bool recuperar_com_trava(int slot, const char* motivo, int* estado_cartao, bool* cmd12)
{
  sdmmc_host_state_t st = { };
  sdmmc_host_get_state(&st);
  if (!st.host_initialized) { return false; }
  controlador_zerar(slot_de_pe_para(slot));
  int estado = -1;
  bool stop = false;
  if (slot == TAB5_SDMMC_SLOT_CARTAO) { estado = cartao_sair_da_transferencia(&stop); }
  if (estado_cartao) { *estado_cartao = estado; }
  if (cmd12) { *cmd12 = stop; }
  s_recuperou_us = esp_timer_get_time();
  s_recuperacoes.fetch_add(1);
  portENTER_CRITICAL(&s_med_mux);
  if (slot_valido(slot)) { ++s_slot_med[slot].recuperacoes; }
  s_geral.ultimo_motivo = motivo ? motivo : "";
  portEXIT_CRITICAL(&s_med_mux);
  if (slot_valido(slot)) {
    s_aviso[slot] = true;
    s_aviso_resp[slot] = (slot != TAB5_SDMMC_SLOT_CARTAO) || estado >= 0;
  }
  return true;
}

// Chama os ouvintes pendentes. SEM a trava (le e limpa os pendentes sob ela).
static void avisar_pendentes(void)
{
  bool aviso[TAB5_SDMMC_N_SLOTS], resp[TAB5_SDMMC_N_SLOTS];
  travar();
  for (int i = 0; i < TAB5_SDMMC_N_SLOTS; ++i) { aviso[i] = s_aviso[i]; resp[i] = s_aviso_resp[i]; s_aviso[i] = false; }
  soltar();
  for (int i = 0; i < TAB5_SDMMC_N_SLOTS; ++i) {
    const tab5_sdmmc_ouvinte_t cb = s_ouvinte[i].load();
    if (aviso[i] && cb) { cb(i, resp[i]); }
  }
}

bool tab5_sdmmc_recuperar(int slot, const char* motivo)
{
  travar();
  const bool feito = recuperar_com_trava(slot, motivo, nullptr, nullptr);
  soltar();
  avisar_pendentes();
  return feito;
}

bool tab5_sdmmc_recuperar_se_preso(int slot, const char* motivo)
{
  travar();
  portENTER_CRITICAL(&s_med_mux); ++s_geral.preventivos_pedidos; portEXIT_CRITICAL(&s_med_mux);
  bool feito = false;
  if (controlador_preso()) {
    feito = recuperar_com_trava(slot, motivo, nullptr, nullptr);
    if (feito) { portENTER_CRITICAL(&s_med_mux); ++s_geral.preventivos_feitos; portEXIT_CRITICAL(&s_med_mux); }
  }
  soltar();
  avisar_pendentes();
  return feito;
}

bool tab5_sdmmc_ouvir(int slot, tab5_sdmmc_ouvinte_t cb)
{
  if (!slot_valido(slot)) { return false; }
  tab5_sdmmc_ouvinte_t vazio = nullptr;
  return s_ouvinte[slot].compare_exchange_strong(vazio, cb);
}

uint32_t tab5_sdmmc_ms_desde_perturbacao(int meu_slot)
{
  if (!slot_valido(meu_slot)) { return UINT32_MAX; }
  const int outro = 1 - meu_slot;
  travar();
  int64_t ultimo = s_recuperou_us;
  if (s_hw[outro].mexeu_us > ultimo) { ultimo = s_hw[outro].mexeu_us; }
  const bool subindo = s_hw[outro].subindo;
  soltar();
  if (subindo) { return 0; }
  if (ultimo == 0) { return UINT32_MAX; }
  const int64_t ms = (esp_timer_get_time() - ultimo) / 1000;
  return ms > (int64_t)UINT32_MAX ? UINT32_MAX : (uint32_t)ms;
}
```
**Atenção:** `s_hw[outro].mexeu_us` é posto em `init_slot`, `deinit_slot` e `set_card_clk` (já está
no C2) — **não** em cada comando.

No `prazo_estourado` (do C2): trocar o trecho `if (preso) { controlador_zerar(...); if (slot == 0)
{ f.estado_cartao = cartao_sair_da_transferencia(&f.cmd12); } s_recuperacoes.fetch_add(1); ... }`
por `if (preso) { recuperar_com_trava(slot, "prazo", &f.estado_cartao, &f.cmd12); } else {...}`
(o `++recuperacoes` por slot já está dentro de `recuperar_com_trava`; tirar o do C1 para não contar
duas vezes). E no wrap `__wrap_sdmmc_host_do_transaction`, depois do `soltar()`:
`if (ret == ESP_ERR_TIMEOUT) { avisar_pendentes(); }` (só no caminho raro).

Apagar `tab5_sdmmc_reiniciar` (o único caminho agora é `recuperar`).

### C4.3 — Os resets preventivos do gerente do C6 (`tab5_c6_enlace.cpp`)

| Linha (hoje) | Antes (C3) | Depois (C4) |
|---|---|---|
| 279 (`descer_enlace`) | `tab5_sdmmc_reiniciar("descida");` | `tab5_sdmmc_recuperar_se_preso(TAB5_SDMMC_SLOT_C6, "descida");` |
| 333 (`subir`) | `if (sem_reset) { tab5_sdmmc_reiniciar("subida"); }` | `if (sem_reset) { tab5_sdmmc_recuperar_se_preso(TAB5_SDMMC_SLOT_C6, "subida"); }` |
| 392 (`dormir`) | `tab5_sdmmc_reiniciar("dormir");` | `tab5_sdmmc_recuperar_se_preso(TAB5_SDMMC_SLOT_C6, "dormir");` |

O "contador antes" já existe desde o C1 (`reinicios preventivos: N pedido(s), M com o controlador
preso`). **Pré-condição para aplicar esta tabela:** no "antes" (C1 gravado), M deve ser 0 ou
pequeno. Se M ≈ N (o controlador está preso a cada subida/descida), **não** aplicar a tabela e
voltar ao dono do projeto (ver Pontos de decisão).

Ouvinte do slot 1, em `tab5_c6_enlace.cpp`:

```cpp
// O gerente do SDMMC zerou o controlador por um prazo do slot 1 (o esp_hosted
// recebeu o erro e decide; nada se repete). Aqui so se conta, para o resumo.
static std::atomic<uint32_t> s_slot1_recuperado{0};
static void ao_recuperar_slot1(int, bool)
{
  s_slot1_recuperado.fetch_add(1, std::memory_order_relaxed);
}
```
registrado em `tab5_c6_enlace_iniciar()` logo antes de `g14_preparar();`:
`tab5_sdmmc_ouvir(TAB5_SDMMC_SLOT_C6, ao_recuperar_slot1);`. Em `tab5_c6_enlace_resumo` acrescentar
ao fim dos dois `snprintf` `"; slot1 recuperado %lu"` com `(unsigned long)s_slot1_recuperado.load()`.

### C4.4 — `tab5_sd.cpp`: montagem honesta

Estado novo (perto de `s_sd_khz`, linha 186), e o comentário "A VELOCIDADE DO CARTAO" (167-185)
reescrito com estas regras:

```cpp
// FALHA PASSAGEIRA: a montagem falhou logo depois de o controlador ser mexido por
// outro caminho (recuperacao, ou o C6 subindo/descendo - tab5_sdmmc_ms_desde_perturbacao).
// Nao e "sem cartao" nem "cartao lento": nao arma a espera crescente, nao muda a
// velocidade, nao vira "ausente ou ilegivel". No maximo SD_PASSAGEIRAS_MAX seguidas;
// depois a falha conta como as outras (algo esta preso de verdade).
#define SD_PERTURBACAO_MS      2000
#define SD_PASSAGEIRAS_MAX     3
// 20 MHZ SO COM PROVA: duas falhas SEGUIDAS em 40 MHz com o cartao respondendo
// (erro que nao e prazo nem "sem FAT"), ou um prazo em 40 MHz seguido de montagem
// boa em 20 MHz contando como uma delas. Montou em 40 MHz: a conta zera.
#define SD_FALHAS_PARA_20MHZ   2
static int  s_falhas_40          = 0;
static int  s_passageiras        = 0;
static bool s_falha_passageira   = false;   // a ultima montagem_de_verdade falhou passageira
static std::atomic<bool> s_cartao_suspeito{false};   // recuperado sem o cartao responder: remontar
```

`montar_de_verdade_passos` — trocar o trecho das linhas 343-393 (de `const int khz = ...` até o
`return false;` da falha) por:

```cpp
  const int khz = s_proxima_lenta ? SDMMC_FREQ_DEFAULT : s_sd_khz;
  s_proxima_lenta = false;
  s_falha_passageira = false;
  sdmmc_host_t host;
  sdmmc_slot_config_t slot;
  configurar_host(&host, &slot, khz);

  esp_vfs_fat_sdmmc_mount_config_t mnt = { };
  ... (as 3 linhas de mnt, iguais)

  tab5_marco("sd: montando", 0);
  err = esp_vfs_fat_sdmmc_mount(TAB5_SD_RAIZ, &host, &slot, &mnt, &s_card);
  bool lenta = (khz == SDMMC_FREQ_DEFAULT);
  if (err != ESP_OK && s_passageiras < SD_PASSAGEIRAS_MAX &&
      tab5_sdmmc_ms_desde_perturbacao(TAB5_SDMMC_SLOT_CARTAO) < SD_PERTURBACAO_MS) {
    s_falha_passageira = true;   // o controlador acabou de ser mexido: nada muda
    ++s_passageiras;
  } else if (err != ESP_OK && !lenta) {
    // ESP_FAIL e "sem FAT legivel": a velocidade nao tem culpa.
    const bool respondeu = (err != ESP_FAIL && err != ESP_ERR_TIMEOUT && err != ESP_ERR_NOT_FOUND);
    if (respondeu && ++s_falhas_40 >= SD_FALHAS_PARA_20MHZ) {
      configurar_host(&host, &slot, SDMMC_FREQ_DEFAULT);   // a segunda seguida: tenta 20 MHz ja
      err = esp_vfs_fat_sdmmc_mount(TAB5_SD_RAIZ, &host, &slot, &mnt, &s_card);
      lenta = true;
    } else if (err == ESP_ERR_TIMEOUT) {
      s_proxima_lenta = true;   // talvez sem cartao, talvez so em 20 MHz: a proxima vai em 20
    }
  }
  if (err == ESP_OK) {
    s_passageiras = 0;
    if (!lenta) {
      s_falhas_40 = 0;
    } else if (khz == SDMMC_FREQ_DEFAULT && s_sd_khz != SDMMC_FREQ_DEFAULT) {
      ++s_falhas_40;   // prazo em 40 MHz e montou em 20: o cartao existe e falhou em 40
    }
    if (lenta && s_sd_khz != SDMMC_FREQ_DEFAULT && s_falhas_40 >= SD_FALHAS_PARA_20MHZ) {
      s_sd_khz = SDMMC_FREQ_DEFAULT;
      ESP_LOGW(TAG, "o cartao falhou %d vezes seguidas em 40 MHz e montou em 20 MHz - fica em 20 MHz ate reiniciar",
               s_falhas_40);
    }
  }
  if (err != ESP_OK) {
    if (s_falha_passageira) {
      ESP_LOGD(TAG, "montagem falhou logo apos o controlador ser mexido (%s) - passageira", esp_err_to_name(err));
    } else if (!s_ultima_falhou) {
      ... (os dois ESP_LOGE de hoje, iguais)
    } else {
      ESP_LOGD(TAG, "montagem falhou de novo: %s", esp_err_to_name(err));
    }
    sd_pwr_ctrl_del_on_chip_ldo(s_ldo);
    s_ldo  = nullptr;
    s_card = nullptr;
    if (!s_falha_passageira) { s_ultima_falhou = true; }
    return false;
  }
```
(apagar o antigo `if (err == ESP_OK && lenta && s_sd_khz != SDMMC_FREQ_DEFAULT) {...}` das linhas
371-374; a montagem em 20 MHz que **não** fecha as 2 falhas vale só até a próxima desmontagem.)

`tab5_sd_montar` — o ramo `else if (s_card)` e o ramo da falha:

```cpp
  } else if (s_card && !(s_refs == 0 && s_cartao_suspeito.load())) {
    ... (igual a hoje)
  } else if (s_ultima_falhou && esp_timer_get_time() < s_proxima_us) {
    ok = false;
  } else {
    // Montado ocioso, mas o controlador foi recuperado sem o cartao responder:
    // remonta do zero (card_init novo) antes de entregar.
    if (s_card) { s_cartao_suspeito = false; if (s_ocioso) { esp_timer_stop(s_ocioso); } desmontar_de_verdade(); }
    if (montar_de_verdade()) {
      s_refs = 1;
      s_espera_ms = 0;
      ok = true;
    } else if (s_falha_passageira) {
      ok = false;                             // passageira: sem espera crescente
    } else {
      ok = false;                             // falhou: NAO incrementa
      ... (as 3 linhas da espera crescente, iguais)
    }
  }
```
(reorganizar os `else if` de hoje nesta ordem; o ramo `s_emprestado` continua o primeiro.)

Ouvinte do slot 0, registrado em `tab5_sd_iniciar` (depois da criação das travas):

```cpp
// O gerente do SDMMC recuperou o controlador num comando do cartao. Se o cartao
// nem respondeu ao CMD13, a proxima montagem refaz o card_init (tab5_sd_montar).
// Pode rodar com s_mutex na mao (dentro de um comando nosso): so marca.
static void ao_recuperar_cartao(int, bool respondeu)
{
  if (!respondeu) { s_cartao_suspeito.store(true); }
}
...
  tab5_sdmmc_ouvir(TAB5_SDMMC_SLOT_CARTAO, ao_recuperar_cartao);
```

`cru_recuperar`: `tab5_sdmmc_reiniciar("cru")` → `tab5_sdmmc_recuperar(TAB5_SDMMC_SLOT_CARTAO, "cru");`.

`tab5_sd_medidas_t` ganha `uint32_t montagens_passageiras; int falhas_40;` (o contador
`montagens_passageiras` sobe em `montar_de_verdade` quando `s_falha_passageira`; `falhas_40` é
copiado em `tab5_sd_medidas` sob `trava()`), e o `cartao medidas` mostra:
`montagens: ... ; passageiras %lu; falhas seguidas em 40 MHz %d`.

### C4 — riscos e o que conferir
- `recuperar_se_preso` deixa de zerar o controlador "por garantia" a cada subida/descida: se
  houver um estado ruim que o "preso" não pega, o próximo comando estoura o prazo e o wrap recupera
  (ao custo de um prazo, ~1 s, no slot que estiver usando). Acompanhar `prazos sem preso` e
  `recuperacoes` do slot 1 na bateria (antes x depois).
- Ouvintes: chamados sem a trava do gerente; o do cartão roda talvez com `s_mutex` — por isso só
  marca um atômico. Não acrescentar nada neles.
- Passageira em laço: limitada a 3 seguidas; os chamadores tentam a cada 1-5 s.

---

## 5. Bateria no aparelho (antes = C1 gravado; depois = C4 gravado)

Pelo agente `serial-tab5`. Mesmo cartão, mesma pasta de músicas, Wi-Fi com IP. Guardar a saída
inteira de cada passo. `<pasta>` = uma subpasta da Música com ≥ 3 faixas; `<grande>` = um arquivo
do cartão com ≥ 20 MB (procurar com `lista /sdcard/<pasta da musica>`; se não houver, ler o maior
3 vezes e somar).

1. `c6 sono auto desligar` (o laço manda dormir/acordar; o automático junto dá recusas).
2. `cartao medidas zerar`
3. `usb ler /sdcard/<grande>` ×3 (sem música) — **MB/s sem disputa**.
4. `musica tocar 1 <pasta>`; esperar 10 s; `usb ler /sdcard/<grande>` ×3 — **MB/s com música**.
5. `c6 laco 50` (com a música tocando; ~2-3 min).
6. `cartao medidas` — anotar tudo; `c6 sono` — recuperações e foto; `musica` — falhas da fila.
7. `usb ler /sdcard/<grande>` ×3 — **MB/s logo depois**.
8. `musica parar`; `cartao medidas zerar`
9. `c6 teste falhar` **10×** (cada um: esperar a volta do Wi-Fi, ~50 s; `wifi` deve mostrar IP
   antes do próximo). Depois: `cartao medidas` (linha "cartao: pede 40000 kHz"), `usb ler
   /sdcard/<grande>` ×1 (lê sem erro).
10. `c6 laco 200` (só no "depois"; extra do C2).
11. `tarefas` — folga da `c6enlace` (≥ 2000 B) e da `cartao`.
12. `c6 sono auto ligar` (devolver como estava).
13. No log da serial do teste inteiro: procurar `secou`, `Guru`, `abort`, `assert`, `PRAZO`,
    `panic`, `rst:` (reinício). Manual, com o usuário: 20× `pendrive ligar` → ejetar no Mac.

### Números-meta (comparar antes x depois)

| Medida | Onde ler | Antes (C1) | Meta depois (C4) |
|---|---|---|---|
| Maior espera do **cartão** durante `c6 laco 50` | antes: o maior entre "trava grande: maior espera" (tarefa do cartão/música) e "slot 0 maior espera"; depois: "slot 0 maior espera" | anotar (esperado: centenas a ~1900 ms) | **< ~20 ms** |
| Esperas > 20 ms do slot 0 | `cartao medidas` | anotar | ~0 |
| "fila do alto-falante secou" | log + `musica` | anotar | **nenhum** |
| MB/s (passos 3, 4, 7) | `usb ler` (KB/s ÷ 1024) | anotar | **igual ou maior** |
| `c6 teste falhar` 10× | passo 9 | anotar | 10 voltas; cartão segue **40000 kHz** |
| Transações acima de 32 KB (slot 0) | `cartao medidas` | anotar (esperado > 0) | **0** |
| Recusas / host reerguido | `cartao medidas` | (não existe) | 0 / 0 (se ≠ 0, anotar e investigar) |
| Reinícios preventivos com preso | `cartao medidas` | anotar M de N | preventivos feitos ≈ M |
| Pânico / reinício | log | 0 | **0** |
| Folga da pilha `c6enlace` | `tarefas` | ≈ 2288 B | **≥ 2000 B** |

Fim: entrada no histórico da conta que executar, com os números de antes e depois.

---

## 6. Pontos que precisam do dono do projeto antes ou durante

1. **Resets preventivos (C4.3):** a tabela só entra se o contador do C1 mostrar que eles quase
   nunca acham o controlador preso. Se acharem sempre, o dono decide (manter o reset sempre,
   ou investigar por quê).
2. **Teto de 32 KB também na escrita:** os comandos de gravação viram de até 32 KB (o pendrive
   grava 64 KB de uma vez). A meta é só de leitura; se a gravação do pendrive/Arquivos cair muito,
   o dono escolhe entre aceitar ou um teto maior só para escrita (ex.: 64 KB).
3. **Ouvinte do C6:** na Fase 1 só conta ("slot1 recuperado"). O ADR fala em "C6 desce/sobe"; fazer
   o gerente do enlace reagir (ex.: pedir uma volta) fica para decisão depois de ver o número.
4. **`real_freq_khz` do cartão** pode sair errado com o C6 ativo (só exibição). Aceito como está.
