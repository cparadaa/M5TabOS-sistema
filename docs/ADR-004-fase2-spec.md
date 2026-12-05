# ADR-004 fase 2 — especificação dos itens 5 a 8 (gerente de energia e ouvintes)

Origem: consultor-opus (CONTA 1), 03/12/2026, sobre `72b7357` (branch `variantes`). As linhas citadas
valem para essa base — **conferir antes de editar** (cada commit desloca as linhas dos seguintes).

Dois pontos que o ADR não previa e que decidem o desenho:
1. **O modo de 4 estados mora no HAL** (`hal/tab5_modo.hpp`): `tab5_wifi`, `tab5_c6_sono`, `tab5_sd` e
   `tab5_usb_phy` leem `tab5_power_em_repouso()` e o HAL não pode depender do kernel. O HAL guarda o
   estado; só `kernel/energia` escreve.
2. **`energia repouso <mhz>`** (`console_sistema.cpp:393`) chama `tab5_power_repouso()` da tarefa do
   console; com o modo de 4 estados a ui desenharia num framebuffer liberado. O 5a já faz esse comando
   passar pela ui.

Ordem dos commits: **5a, 5b, 5c, 6a, 6b, 6c, 6d, 6e, 7, 8**. Cada um compila nas 4 variantes e deixa o
aparelho funcionando.

## Regras para todos os commits

- **Travas, sempre nesta ordem:** trava do dono (`s_aplicar_vez` dos recursos, `s_corte_trava` do USB,
  enlace do C6) → **uma** folha (`s_energia` **ou** `s_vez` do I2C, nunca as duas) → mutex do lgfx.
  - Com a folha na mão só: contas, `esp_pm_lock_acquire/release/create`, `__atomic_*`,
    `xQueueSend(..., 0)`, `xTaskNotifyGive`.
  - Proibido com a folha na mão: log, `vTaskDelay`, outra trava nossa, `sistema_recurso`.
- **Só a tarefa ui executa transições:** `energia_transicao`, `energia_avisar`,
  `tab5_power_repouso/retomar/sono_leve/teto_cpu`, `esp_pm_configure`. As outras tarefas só pedem
  (mexem em contadores e acordam a ui).
- **`energia_pedir` nunca de interrupção nem de callback do sono leve** (usa mutex).
- **Ouvintes:** chamados pela ui sem trava na mão, em ordem fixa; não bloqueiam e **nunca esperam a ui**
  (proibido dentro deles: `sistema_trocar_relogio_painel`, `sistema_trocar_link_painel` ou qualquer
  coisa que espere `s_relogio_feito`). Trabalho longo vira pedido com prazo.
- Código simples, comentado em português, `tr()` nas mensagens de console como os vizinhos.
- **Memória:** tabela de pedidos na PSRAM (`EXT_RAM_BSS_ATTR`; só tarefas a tocam). Contadores e
  handles das travas na RAM interna.
- Build no servidor (pipeline), nunca `compilar_tudo.sh` no Mac.
- **Variante berry:** `services/berry_*` e `services/berry/` só compilam nela (`main/CMakeLists.txt:57-59`).
  Commit que mexe nas cascas precisa do job berry verde.

---

## Commit 5a — modo atômico com 4 estados (B7)

### 5a.1 Novo `main/hal/tab5_modo.hpp`

```cpp
// MODO DA TELA/ENERGIA (ADR-004 fase 2). Um estado so, atomico, para todo o sistema.
//   ACORDADO  tela acesa, painel montado (unico estado em que se pode desenhar)
//   ENTRANDO  a ui esta apagando: app e camera avisados, painel sendo desmontado
//   REPOUSO   tela apagada; o sono leve pode estar ligado
//   SAINDO    a ui esta acordando: painel sendo remontado
// tab5_power_em_repouso() == (modo != ACORDADO): quem so pergunta "posso
// desenhar / a tela esta acesa?" ve ENTRANDO e SAINDO como repouso (B7).
// QUEM ESCREVE: so kernel/energia.cpp, na tarefa ui (guarda no pipeline, commit 7).
#pragma once
#include <stdint.h>

typedef enum : uint8_t {
  TAB5_MODO_ACORDADO = 0,
  TAB5_MODO_ENTRANDO,
  TAB5_MODO_REPOUSO,
  TAB5_MODO_SAINDO,
} tab5_modo_t;

tab5_modo_t tab5_power_modo(void);                    // qualquer tarefa
const char* tab5_power_modo_nome(tab5_modo_t m);      // "ACORDADO", "ENTRANDO", "REPOUSO", "SAINDO"
void        tab5_power_modo_definir(tab5_modo_t m);   // SO kernel/energia.cpp
```

### 5a.2 `main/hal/tab5_power.hpp`

- `#include "tab5_modo.hpp"` depois de `<stdint.h>` (~47).
- Comentário de `tab5_power_em_repouso` (~484): `// true fora do ACORDADO (ENTRANDO, REPOUSO, SAINDO) - ver tab5_modo.hpp.`

### 5a.3 `main/hal/tab5_power.cpp`

1. `#include <atomic>`.
2. No `namespace` (~683) renomear `s_em_repouso` → `s_hw_repouso`, comentário
   `// o HARDWARE esta em repouso (painel desmontado ou luz apagada); so este arquivo`. Trocar todas as
   ocorrências (hoje 691, 796, 1052, 1069, 1107, 1119, 1125, 1194 — conferir com busca).
   **A linha 136 (guarda de `tab5_power_aplicar`) continua chamando a pública `tab5_power_em_repouso()`.**
3. Trocar a linha 691 por:

```cpp
// O MODO (tab5_modo.hpp). Escrito so pela ui via kernel/energia; lido por todos.
static std::atomic<uint8_t> s_modo{TAB5_MODO_ACORDADO};
tab5_modo_t tab5_power_modo(void) { return (tab5_modo_t)s_modo.load(std::memory_order_acquire); }
void tab5_power_modo_definir(tab5_modo_t m) { s_modo.store((uint8_t)m, std::memory_order_release); }
const char* tab5_power_modo_nome(tab5_modo_t m)
{
  switch (m) {
    case TAB5_MODO_ACORDADO: return "ACORDADO";
    case TAB5_MODO_ENTRANDO: return "ENTRANDO";
    case TAB5_MODO_REPOUSO:  return "REPOUSO";
    case TAB5_MODO_SAINDO:   return "SAINDO";
  }
  return "?";
}
bool tab5_power_em_repouso(void) { return tab5_power_modo() != TAB5_MODO_ACORDADO; }
```

**Não mexer:** `faixa_segura`, `ajustar_teto`, `tab5_power_sono_leve` (só o nome da variável), a lógica
de `repouso` e `retomar`.

### 5a.4 Novos `main/kernel/energia.hpp` e `main/kernel/energia.cpp`

`energia.hpp` (no 5a):

```cpp
// GERENTE DE ENERGIA (ADR-004 fase 2) - a politica. O mecanismo e hal/tab5_power.
// Transicoes: so a tarefa ui. Pedidos e leituras: qualquer tarefa.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "tab5_modo.hpp"

// ---- transicoes (SO a tarefa ui) ----
// Muda o modo e guarda a transicao (de, para, quando, motivo). 'motivo' e copiado (31 chars).
void energia_transicao(tab5_modo_t novo, const char* motivo);

typedef struct {
  tab5_modo_t de, para;
  uint32_t    ms;          // tab5_agora_ms() da transicao (0 = nenhuma ainda)
  char        motivo[32];
} energia_transicao_t;
void energia_ultima_transicao(energia_transicao_t* out);   // qualquer tarefa

// ---- repouso pedido pelo console (a ui executa) ----
void energia_pedir_repouso_forcado(int teto_mhz);   // qualquer tarefa
int  energia_pegar_repouso_forcado(void);           // so a ui: 0 = nada pedido (zera ao ler)
```

`energia.cpp` (no 5a): includes `energia.hpp`, `tab5_power.hpp`, `tab5_tempo.hpp`, `tab5_mutex.hpp`,
`internal.hpp` (`sistema_na_interface`), `core_interno.hpp`, `esp_log.h`, `<atomic>`, `<string.h>`.
`static const char* TAG = "energia";`
`static Trava s_energia;  // FOLHA do gerente: a transicao guardada (5a) e os pedidos (5b). Nunca junto de s_vez (I2C).`
`static energia_transicao_t s_ultima = { };` e `static std::atomic<int> s_forcar_mhz{0};`

```cpp
void energia_transicao(tab5_modo_t novo, const char* motivo)
{
  if (!sistema_na_interface()) {   // erro de quem chamou: transicao so na ui
    ESP_LOGE(TAG, "transicao para %s fora da tarefa ui - recusada", tab5_power_modo_nome(novo));
    return;
  }
  const tab5_modo_t de = tab5_power_modo();
  s_energia.travar();
  s_ultima.de = de; s_ultima.para = novo; s_ultima.ms = tab5_agora_ms() | 1u;
  strlcpy(s_ultima.motivo, motivo ? motivo : "", sizeof(s_ultima.motivo));
  s_energia.destravar();
  tab5_power_modo_definir(novo);
  ESP_LOGI(TAG, "%s -> %s (%s)", tab5_power_modo_nome(de), tab5_power_modo_nome(novo), motivo ? motivo : "");
}
void energia_ultima_transicao(energia_transicao_t* out)
{ s_energia.travar(); *out = s_ultima; s_energia.destravar(); }
void energia_pedir_repouso_forcado(int mhz) { s_forcar_mhz.store(mhz); sistema_acordar_interface(); }
int  energia_pegar_repouso_forcado(void)     { return s_forcar_mhz.exchange(0); }
```

`sistema_na_interface()` é false antes de a ui existir; hoje ninguém transiciona no boot (se aparecer o
erro no boot, é bug de quem chamou).

### 5a.5 `main/kernel/core.cpp` — transições

Incluir `"energia.hpp"`.

1. **`repouso_entrar`** (1268): assinatura `static void repouso_entrar(uint32_t t, int teto_mhz, const char* motivo)`.
   - Depois do `ESP_LOGI` (1272-1273), antes do `ETAPA`: `energia_transicao(TAB5_MODO_ENTRANDO, motivo);`
   - Linha 1304: log usa `teto_mhz`; 1306: `if (!tab5_power_repouso(teto_mhz)) {`.
   - Ramo de falha (1307), 1ª linha: `energia_transicao(TAB5_MODO_ACORDADO, "repouso falhou");`
   - Ramo de sucesso (1318), 1ª linha: `energia_transicao(TAB5_MODO_REPOUSO, motivo);`
2. **`acordado_repouso_ou_quadro`** (1500-1522): trocar o `if` da 1513 por:

```cpp
  // 'energia repouso <mhz>' do console: a ui apaga agora, no teto pedido.
  const int forcado = energia_pegar_repouso_forcado();
  if (forcado > 0) {
    char m[32]; snprintf(m, sizeof(m), "console (%d MHz)", forcado);
    repouso_entrar(t, forcado, m);
  } else if ((t - s_ultimo_toque) > ocioso_ms() && pode_tentar && !acordado) {
    char m[32]; snprintf(m, sizeof(m), "ocioso %u s", (unsigned)ajustes_tela_s());
    repouso_entrar(t, REPOUSO_TETO_MHZ, m);
  } else {
```

3. **`repouso_acordar`** (938):
   - Antes de `s_isr_acorda = false;` (952):
     `energia_transicao(TAB5_MODO_SAINDO, tocando ? "toque" : tecla_acorda ? "teclado" : "pedido");`
   - 1ª linha dentro de `if (tab5_power_retomar()) {` (957):
     `energia_transicao(TAB5_MODO_ACORDADO, "painel remontado");` (daqui em diante pode desenhar).
   - No `else` (1017-1023), trocar a 1022 por:

```cpp
    energia_transicao(TAB5_MODO_REPOUSO, "acordar falhou");
    repouso_armar();
```

### 5a.6 `main/console/console_sistema.cpp` — `cmd_repouso_forcar` (377-402)

O comentário de 353-376 sai; fica:

```cpp
// FORCA O REPOUSO AGORA, num teto de clock escolhido. Pelo gerente: quem apaga
// e a tarefa ui (desenhar com o painel desmontado derrubaria o aparelho). Vale
// o repouso inteiro: USB, sono leve, avisos.
static void cmd_repouso_forcar(int mhz)
{
  if (mhz <= 0) { printf("uso: energia repouso <mhz>   (ex: energia repouso 180)\n"
                         "valores validos nesta placa: " TAB5_CPU_DEGRAUS "\n"); return; }
  if (tab5_power_em_repouso()) { printf("%s", tr("ja esta em repouso - 'tocar 360 640' acorda\n")); return; }
  energia_pedir_repouso_forcado(mhz);
  for (int i = 0; i < 30 && tab5_power_modo() != TAB5_MODO_REPOUSO; ++i) { vTaskDelay(pdMS_TO_TICKS(100)); }
  printf(tab5_power_modo() == TAB5_MODO_REPOUSO
           ? tr("repouso confirmado (modo REPOUSO). 'energia quem' mostra o estado.\n")
           : tr("o repouso nao aconteceu em 3 s - ver o log de 'power'/'energia'\n"));
}
```

### 5a.7 `energia quem` (console_sistema.cpp:695-698)

```cpp
    energia_transicao_t tr_ult; energia_ultima_transicao(&tr_ult);
    printf(tr("modo: %s ha %lu s (sono leve %s)\n"), tab5_power_modo_nome(tab5_power_modo()),
           (unsigned long)(tab5_energia_desde_transicao_ms() / 1000),
           tab5_power_sono_leve_ligado() ? tr("ligado") : tr("desligado"));
    if (tr_ult.ms) {
      printf(tr("ultima transicao: %s -> %s ha %lu s (%s)\n"), tab5_power_modo_nome(tr_ult.de),
             tab5_power_modo_nome(tr_ult.para), (unsigned long)((tab5_agora_ms() - tr_ult.ms) / 1000), tr_ult.motivo);
    }
```

**Não mexer no 5a:** os ~40 leitores de `tab5_power_em_repouso()` (a semântica muda sozinha) e
`fundo.cpp:826`.

### Testes do 5a (serial)

1. `energia quem` → `modo: ACORDADO ...`.
2. `energia repouso 180` → `repouso confirmado (modo REPOUSO)`; log `energia: ACORDADO -> ENTRANDO (console (180 MHz))`, depois `ENTRANDO -> REPOUSO`.
3. `energia quem` → `modo: REPOUSO`, `sono leve ligado`, `ultima transicao: ENTRANDO -> REPOUSO ... (console (180 MHz))`.
4. `tocar 360 640` → `REPOUSO -> SAINDO (pedido)` e `SAINDO -> ACORDADO (painel remontado)`; tela certa.
5. Apagamento sozinho → motivo `ocioso N s`.
6. Bateria: toque→luz ±20 ms (`energia medidas`); `piscada perfil` com a tela apagada.

---

## Commit 5b — pedidos com dono e prazo, e as cascas (B3, B4, B8 com um dono só)

### 5b.1 `energia.hpp`: acrescentar

```cpp
// ---- pedidos (qualquer tarefa; nunca de interrupcao) ----
typedef enum {
  ENERGIA_TELA_ACESA = 0, // a tela nao apaga; pedido NOVO com a tela apagada acorda
  ENERGIA_SEM_SONO,       // proibe o sono leve (trava NO_LIGHT_SLEEP "energia_sem_sono")
  ENERGIA_RECEPTOR,       // receptor do Wi-Fi ligado (tab5_wifi_manter_acordado)
  ENERGIA_REDE,           // o Wi-Fi nao cochila (tab5_wifi_precisar)
  ENERGIA_CPU_MAX,        // clock no teto (trava CPU_FREQ_MAX "energia_cpu_max")
  ENERGIA_N
} energia_tipo_t;

#define ENERGIA_DONO_MAX     24
#define ENERGIA_PEDIDOS_MAX  32
typedef struct {
  uint8_t  tipo;                      // energia_tipo_t
  char     dono[ENERGIA_DONO_MAX];
  uint32_t desde_ms;
  uint32_t vence_ms;                  // 0 = sem prazo
} energia_pedido_t;

// Donos fixos do proprio sistema (as cascas).
#define ENERGIA_DONO_RECURSOS  "recursos"
#define ENERGIA_DONO_COCHILO   "cochilo Wi-Fi"
#define ENERGIA_DONO_TESTE     "console"
#define ENERGIA_DONO_NAVEGADOR "navegador"
#define ENERGIA_DONO_APP       "app"          // commit 8: vira "app:<nome>"

// Pede (sim) ou solta. Por par (tipo, dono): repetir nao conta duas vezes.
// prazo_ms > 0: o pedido vence sozinho (a ui solta); pedir de novo renova o prazo.
// false = tabela cheia (log de erro).
bool energia_pedir(energia_tipo_t tipo, const char* dono, bool sim, uint32_t prazo_ms);
uint32_t energia_conta(energia_tipo_t tipo);                 // sem trava (atomico)
bool     energia_tem(energia_tipo_t tipo, const char* dono);
int      energia_pedidos(energia_pedido_t* out, int max);    // foto, para o console
const char* energia_tipo_nome(energia_tipo_t t);             // "TELA_ACESA", "SEM_SONO"...
bool     energia_trava_pega(energia_tipo_t t);               // SEM_SONO/CPU_MAX: a trava do IDF esta pega?

// ---- so a ui ----
void     energia_volta(uint32_t agora);               // a cada volta: vence prazos (e o 5c)
uint32_t energia_proximo_prazo_ms(uint32_t agora);    // ate o 1o vencimento; UINT32_MAX = nenhum
```

### 5b.2 `energia.cpp`

Estado:

```cpp
EXT_RAM_BSS_ATTR static energia_pedido_t s_ped[ENERGIA_PEDIDOS_MAX];   // so tarefas (PSRAM)
static bool     s_vale[ENERGIA_PEDIDOS_MAX];
static uint32_t s_conta[ENERGIA_N];             // escrito sob s_energia; lido com __atomic_load_n
static esp_pm_lock_handle_t s_trava_sem_sono = nullptr, s_trava_cpu_max = nullptr;
static bool s_pega[ENERGIA_N];                  // a trava do IDF esta pega (SEM_SONO, CPU_MAX)
```

Includes extras: `esp_pm.h`, `esp_attr.h`, `tab5_wifi.hpp`.

Interna, **com a folha na mão**, só quando a conta passa 0→1 ou 1→0:

```cpp
// APLICA UM TIPO quando a conta passa de 0->1 (ligar) ou 1->0. NA FOLHA: nada
// aqui bloqueia - esp_pm_lock_* so usa o spinlock interno do IDF; os bits do
// Wi-Fi sao atomicos e o aviso a tarefa dele e xQueueSend com espera 0.
static void aplicar_tipo(energia_tipo_t t, bool ligar)
{
#if CONFIG_PM_ENABLE
  if (t == ENERGIA_SEM_SONO || t == ENERGIA_CPU_MAX) {
    esp_pm_lock_handle_t* h = (t == ENERGIA_SEM_SONO) ? &s_trava_sem_sono : &s_trava_cpu_max;
    if (!*h) {   // nasce na primeira vez, aqui dentro: sem corrida de criacao
      esp_pm_lock_create(t == ENERGIA_SEM_SONO ? ESP_PM_NO_LIGHT_SLEEP : ESP_PM_CPU_FREQ_MAX, 0,
                         t == ENERGIA_SEM_SONO ? "energia_sem_sono" : "energia_cpu_max", h);
    }
    if (*h && ligar != s_pega[t]) {
      if (ligar) { esp_pm_lock_acquire(*h); } else { esp_pm_lock_release(*h); }
      s_pega[t] = ligar;
    }
  }
#endif
  if (t == ENERGIA_RECEPTOR) { tab5_wifi_manter_acordado(TAB5_ACORDADO_RECURSOS, ligar); }
  if (t == ENERGIA_REDE)     { tab5_wifi_precisar(TAB5_PRECISA_RECURSOS, ligar); }
  // TELA_ACESA: nada a aplicar - a ui le energia_conta(ENERGIA_TELA_ACESA).
}
```

`energia_pedir`:
1. Valida `tipo < ENERGIA_N && dono`. `agora = tab5_agora_ms()`.
2. Na folha:
   - procura `i` com `s_vale[i]`, mesmo tipo e `strncmp(dono, ENERGIA_DONO_MAX - 1) == 0`;
   - `sim` e não achou: vaga livre; sem vaga `ok = false`; com vaga preenche (`strlcpy`,
     `desde_ms = agora`), `s_vale = true`, `criou = true`, conta+1 (`__atomic_store_n`) e, se virou 1,
     `aplicar_tipo(tipo, true)`;
   - `sim` (achou ou criou): `vence_ms = prazo_ms ? ((agora + prazo_ms) | 1u) : 0`;
   - `!sim` e achou: `s_vale = false`, conta−1, se virou 0 `aplicar_tipo(tipo, false)`.
3. Fora da folha:
   - `!ok`: `ESP_LOGE(TAG, "sem vaga para %s de %s (%d pedidos)")`;
   - `criou && tipo == ENERGIA_TELA_ACESA && tab5_power_em_repouso()`: `s_pedir_acordar = true;
     sistema_acordar_interface();` (mesmo efeito do `core_energia.cpp:31` de hoje);
   - criar/soltar: `ESP_LOGD` (o cochilo pede a cada segundo).

`energia_volta(agora)`: na folha, remove os válidos com `vence_ms && (int32_t)(vence_ms - agora) <= 0`
(mesma conta e `aplicar_tipo` de soltar), copiando tipo e dono para um vetor local de até 4; fora da
folha `ESP_LOGI(TAG, "pedido vencido: %s de %s")`.

`energia_proximo_prazo_ms(agora)`: menor `vence_ms - agora` entre os válidos com prazo, sob a folha;
`UINT32_MAX` se nenhum. `energia_conta`: `__atomic_load_n(&s_conta[t], __ATOMIC_ACQUIRE)`.
`energia_tem` e `energia_pedidos`: sob a folha.

### 5b.3 Cascas em `main/kernel/core_energia.cpp` (18-74)

Apagar `s_acordado` (22), `s_seguros`, `s_trava_sono`, `s_economia_vez` e o corpo antigo de
`sistema_economia_segurar` (43-72). Manter `s_pedir_acordar` (23). Incluir `"energia.hpp"`.

```cpp
// CASCAS (ADR-004 fase 2): os bits antigos viram pedidos com dono no gerente.
// Migracao gradual - quem chama nao muda.
static const char* dono_economia(uint32_t bit)
{
  return bit == ECONOMIA_SEGURA_WIFI ? ENERGIA_DONO_COCHILO
       : bit == ECONOMIA_SEGURA_TESTE ? ENERGIA_DONO_TESTE : ENERGIA_DONO_RECURSOS;
}
static const char* dono_acordado(uint32_t bit)
{
  return bit == SISTEMA_ACORDADO_APP ? ENERGIA_DONO_APP
       : bit == SISTEMA_ACORDADO_NAVEGADOR ? ENERGIA_DONO_NAVEGADOR : ENERGIA_DONO_RECURSOS;
}
void sistema_economia_segurar(uint32_t quem, bool sim)
{
  for (uint32_t b = 1; b && b <= quem; b <<= 1) {
    if (quem & b) { energia_pedir(ENERGIA_SEM_SONO, dono_economia(b), sim, 0); }
  }
}
uint32_t sistema_economia_seguros(void)
{
  uint32_t r = 0;
  if (energia_tem(ENERGIA_SEM_SONO, ENERGIA_DONO_COCHILO))  { r |= ECONOMIA_SEGURA_WIFI; }
  if (energia_tem(ENERGIA_SEM_SONO, ENERGIA_DONO_TESTE))    { r |= ECONOMIA_SEGURA_TESTE; }
  if (energia_tem(ENERGIA_SEM_SONO, ENERGIA_DONO_RECURSOS)) { r |= ECONOMIA_SEGURA_RECURSOS; }
  return r;
}
void sistema_manter_acordado(uint32_t motivo, bool sim)
{
  for (uint32_t b = 1; b && b <= motivo; b <<= 1) {
    if (motivo & b) { energia_pedir(ENERGIA_TELA_ACESA, dono_acordado(b), sim, 0); }
  }
}
uint32_t sistema_acordado_bits(void)
{
  uint32_t r = 0;
  if (energia_tem(ENERGIA_TELA_ACESA, ENERGIA_DONO_APP))       { r |= SISTEMA_ACORDADO_APP; }
  if (energia_tem(ENERGIA_TELA_ACESA, ENERGIA_DONO_RECURSOS))  { r |= SISTEMA_ACORDADO_RECURSOS; }
  if (energia_tem(ENERGIA_TELA_ACESA, ENERGIA_DONO_NAVEGADOR)) { r |= SISTEMA_ACORDADO_NAVEGADOR; }
  return r;
}
```

`sistema_economia()` (37) fica.

### 5b.4 `core_interno.hpp:49`
Apagar `extern std::atomic<uint32_t> s_acordado;` (a 50, `s_pedir_acordar`, fica).

### 5b.5 `core.cpp:1510`
`const uint32_t acordado = energia_conta(ENERGIA_TELA_ACESA);`

### 5b.6 `core.cpp` — laço e período
- Depois de `atender_pedido_de_relogio();` (1674): `energia_volta(t);   // prazos dos pedidos (kernel/energia)`
- Em `volta_periodo`, antes do teto do watchdog (1592):

```cpp
  // O primeiro pedido de energia que vence: a ui acorda para solta-lo na hora.
  { const uint32_t pe = energia_proximo_prazo_ms(t); if (pe < periodo) { periodo = pe ? pe : 1; } }
```

### 5b.7 `recursos.cpp` `aplicar()` (67-70)

```cpp
  energia_pedir(ENERGIA_SEM_SONO,   ENERGIA_DONO_RECURSOS, sem_sono, 0);
  energia_pedir(ENERGIA_RECEPTOR,   ENERGIA_DONO_RECURSOS, radio, 0);
  energia_pedir(ENERGIA_REDE,       ENERGIA_DONO_RECURSOS, rede, 0);
  energia_pedir(ENERGIA_TELA_ACESA, ENERGIA_DONO_RECURSOS, tela, 0);
```

Continuam dentro de `s_aplicar_vez` (dono → folha). Comentário 46-52: `s_economia_vez` → `s_energia`.
Tirar `#include "tab5_wifi.hpp"` se não sobrar uso; incluir `"energia.hpp"`.

**Não mexer no 5b:** os chamadores das cascas (cochilo `tab5_wifi_cochilo.cpp:93`, console 732,
`core_apps.cpp:106`, `berry_apps.cpp:292`, `berry_fantasma.cpp:258/336/370`, `app_video`,
`app_exemplo`); `tab5_wifi_manter_acordado` e `tab5_wifi_precisar` do HAL.

### Testes do 5b
1. `energia sono segurar` → `energia travas` mostra `energia_sem_sono ... active 1`; a trava "economia" sumiu.
2. `energia sono segurar nao` → `active 0`.
3. Música tocando + `energia repouso 180` → `energia medidas` 0 sonos; `musica parar` → sono leve volta em ≤ 2 s.
4. Vídeo tocando além do tempo de tela → não apaga; pausado → apaga no prazo.
5. Wi-Fi conectado, repouso, `energia quem` → a linha "seguram o sono" ainda funciona (montada pelas cascas).
6. Bateria: música 10 min no escuro, Mesh 30 min, `c6 laco 50` com a tela apagada.

---

## Commit 5c — `energia quem` v1, "por que não dormiu", `energia tortura`

### 5c.1 HAL de medidas (`tab5_energia_medidas.hpp/.cpp`)

```cpp
// Sonos leves desde que a janela do repouso atual abriu (0 fora do repouso).
uint32_t tab5_energia_sonos_no_repouso(void);
```
Implementação: `return s_em_repouso ? (s_sonos - s_repouso.sonos0) : 0;`

### 5c.2 `energia.hpp`: acrescentar

```cpp
// POR QUE NAO DORMIU: anotado pela ui ao armar o repouso e conferido 3 s depois.
// 'texto' vazio = nada barrou. So a ui escreve; qualquer tarefa le.
void energia_anotar_sono(bool sono_leve_ligado, const char* barrou);   // so a ui
void energia_porque_nao_dormiu(char* out, size_t tam);
// Diagnostico: 2 tarefas alternando SEM_SONO 'vezes' vezes cada. true = contas certas.
bool energia_tortura(int vezes);
```

### 5c.3 `energia.cpp`
- Estado sob a folha: `static char s_barrou[96]; static uint32_t s_armou_ms; static bool s_conferido;`
- `energia_anotar_sono`: copia `barrou`, `s_armou_ms = agora`, `s_conferido = false`; se `barrou` vazio
  e houver pedidos SEM_SONO, monta `"pedidos SEM_SONO: <dono>, <dono>"` (o dono `recursos` vem com
  `recursos_resumo()`, montado fora da folha antes). Fora da folha:
  `ESP_LOGI(TAG, "repouso: sono leve %s; barrou: %s")`.
- Em `energia_volta`, depois dos prazos: se `modo == REPOUSO && !s_conferido && agora - s_armou_ms >= 3000`
  → `s_conferido = true`; se sono leve ligado, `energia_conta(SEM_SONO) == 0` e
  `tab5_energia_sonos_no_repouso() == 0`, grava
  `"nenhum sono em 3 s sem pedido nosso: trava de terceiro (ver travas de PM; ex.: cabo no PC/USJ)"` e `LOGW`.
- `energia_tortura(vezes)`: duas tarefas `xTaskCreatePinnedToCore` (pilha 3072 interna, prio 2, núcleos 0 e 1).
  Fase 1: A faz `vezes ×` pedir/soltar SEM_SONO "tortura A"; B o mesmo com "tortura B". Fase 2: mesmo dono
  "tortura", A só pede e B só solta, `vezes` vezes. Cada tarefa dá `xSemaphoreGive` num semáforo de
  contagem e se apaga; espera até 60 s. No fim solta "tortura", "tortura A", "tortura B"; sob a folha
  confere `s_conta[SEM_SONO] == nº de pedidos SEM_SONO válidos` e `s_pega[SEM_SONO] == (conta > 0)`;
  imprime o resultado e `tab5_power_travas("tortura")`.

### 5c.4 `core.cpp` `repouso_armar` (917-934)

```cpp
  const char* barrou = "";
  if (!s_toque_isr_ok)              { barrou = "toque sem interrupcao (ninguem tiraria do sono)"; }
  else if (!ajustes_sono_leve())    { barrou = "ajuste desligado ('energia sono on')"; }
  if (s_toque_isr_ok && ajustes_sono_leve()) {
    armar_despertar();
    if (!tab5_power_sono_leve(true)) { desarmar_despertar(); barrou = "tela so de luz (TDDI) ou o PM recusou"; }
  }
  energia_anotar_sono(tab5_power_sono_leve_ligado(), barrou);
```

### 5c.5 `energia quem` (console_sistema.cpp:699-708)

As linhas "seguram o sono" e "seguram a tela acesa" viram:

```cpp
    char pq[160]; energia_porque_nao_dormiu(pq, sizeof(pq));
    printf(tr("por que nao dormiu: %s\n"), pq[0] ? pq : tr("nada barrou"));
    energia_pedido_t p[ENERGIA_PEDIDOS_MAX];
    const int np = energia_pedidos(p, ENERGIA_PEDIDOS_MAX);
    const uint32_t ag = tab5_agora_ms();
    printf(tr("%d pedido(s) de energia:\n"), np);
    for (int i = 0; i < np; ++i) {
      if (p[i].vence_ms) { printf(tr("  %-10s %-22s ha %lu s, vence em %ld s\n"), energia_tipo_nome((energia_tipo_t)p[i].tipo), p[i].dono,
                                  (unsigned long)((ag - p[i].desde_ms) / 1000), (long)((int32_t)(p[i].vence_ms - ag) / 1000)); }
      else               { printf(tr("  %-10s %-22s ha %lu s\n"), energia_tipo_nome((energia_tipo_t)p[i].tipo), p[i].dono,
                                  (unsigned long)((ag - p[i].desde_ms) / 1000)); }
    }
    printf(tr("travas do gerente: sem_sono %s, cpu_max %s\n"),
           energia_trava_pega(ENERGIA_SEM_SONO) ? tr("PEGA") : tr("solta"),
           energia_trava_pega(ENERGIA_CPU_MAX) ? tr("PEGA") : tr("solta"));
```

Recursos (709-715) e dump (716) ficam. Saída esperada (repouso, Wi-Fi e música):

```
modo: REPOUSO ha 42 s (sono leve ligado)
ultima transicao: ENTRANDO -> REPOUSO ha 42 s (ocioso 60 s)
por que nao dormiu: pedidos SEM_SONO: recursos (som(Musica))
2 pedido(s) de energia:
  SEM_SONO   recursos               ha 42 s
  REDE       recursos               ha 42 s
travas do gerente: sem_sono PEGA, cpu_max solta
1 recurso(s) em uso ...
--- travas de PM (energia quem) --- ...
```

### 5c.6 Comandos
- `c_energia` (685+): `else if (eh(argv[1], "tortura")) { const int n = argc >= 3 ? atoi(argv[2]) : 10000; printf("%s", energia_tortura(n > 0 ? n : 10000) ? tr("tortura: OK\n") : tr("tortura: FALHOU\n")); }`
- Ajuda (`console.cpp:371`): `"energia tortura [n]\t2 tarefas alternando o pedido SEM_SONO (confere as contas)\n"`.
- Apelidos (`console.cpp:1060`), se precisar: `{ "tortura", "torture" }`.
- `energia sono` (735-744): a linha das bandeiras vira a lista de pedidos SEM_SONO (mesmo laço, filtrado).

### Testes do 5c
1. `energia tortura` → `tortura: OK`; dump `energia_sem_sono active 0`. Também com a tela apagada.
2. `energia sono segurar` + `energia repouso 180` + `energia quem` → `por que nao dormiu: pedidos SEM_SONO: console`.
3. `energia sono off` + repouso → `ajuste desligado`; depois `energia sono on`.
4. Cabo USB no PC + repouso, ≥ 3 s → `trava de terceiro` (esperado, USJ).
5. Bateria: `energia tortura`; repouso 10 min sem cabo ≤ 21,5 mA.

---

## Commit 6a — infraestrutura dos ouvintes (câmera e app migram sem mudar o comportamento)

### 6a.1 `energia.hpp`

```cpp
typedef enum { ENERGIA_VAI_DORMIR = 0, ENERGIA_DORMIU, ENERGIA_VAI_ACORDAR, ENERGIA_ACORDOU, ENERGIA_AVISO_N } energia_aviso_t;
// SO a ui, sem trava na mao. Chama os ouvintes na ordem da tabela (energia_ouvintes.cpp).
void energia_avisar(energia_aviso_t a);
const char* energia_aviso_nome(energia_aviso_t a);
// Para o console: nome, ultimo e maior tempo (us) de cada ouvinte. Devolve quantos.
int energia_ouvintes_info(const char** nome, uint32_t* ultimo_us, uint32_t* maior_us, int max);
```

### 6a.2 Novo `main/kernel/energia_ouvintes.cpp` (tabela fixa, sem registro em tempo de execução)

```cpp
// OS OUVINTES DO REPOUSO, EM ORDEM (ADR-004 fase 2). A ui os chama sem trava na
// mao. Regra: nao bloqueiam e NUNCA esperam a ui (sistema_trocar_relogio_painel
// e parecidos travariam tudo). Trabalho longo vira pedido com prazo.
typedef struct { const char* nome; void (*fn)(energia_aviso_t); uint16_t orcamento_ms; } ouvinte_t;

static void ouvir_camera(energia_aviso_t a)
{
  // Ninguem ve o preview com a tela apagada; ligada ela seguraria 180 MHz.
  if (a == ENERGIA_VAI_DORMIR && app_vivo()) { tab5_camera_pausar(s_app->nome); }
  if (a == ENERGIA_ACORDOU) { tab5_camera_despausar(app_vivo()); }
}
static void ouvir_app(energia_aviso_t a)
{
  // Ver o aviso grande em kernel/app.h junto de ao_repouso/ao_retomar.
  if (a == ENERGIA_VAI_DORMIR && app_vivo() && s_app->ao_repouso) { s_app->ao_repouso(); }
  if (a == ENERGIA_ACORDOU    && app_vivo() && s_app->ao_retomar) { s_app->ao_retomar(); }
}
static const ouvinte_t OUVINTES[] = {
  // { "usb", ... }           commit 6b (fica ANTES da camera: hoje os 5V voltam antes)
  { "camera", ouvir_camera, 300 },   // excecao ao orcamento: ja rodava aqui
  { "app",    ouvir_app,    300 },
  // c6_sono 6c, wifi e cochilo 6d, espnow 6e
};
```

`energia_avisar(a)`: se `!sistema_na_interface()` → `LOGE` e sai; para cada ouvinte mede
`esp_timer_get_time()` em volta de `fn(a)`, guarda `s_ult_us[i]`/`s_max_us[i]` (só a ui escreve); acima
de `orcamento_ms * 1000` → `ESP_LOGW("energia", "ouvinte %s levou %lu ms em %s (orcamento %u)")`.
Includes: `core_interno.hpp`, `internal.hpp` (`s_app`, `app_vivo`), `tab5_camera.hpp`, `esp_timer.h`.

### 6a.3 `core.cpp`
- **`repouso_entrar`:** 1294-1297 (câmera e `ao_repouso`) → `energia_avisar(ENERGIA_VAI_DORMIR);`.
  Ramo de falha: 1313-1316 → `energia_avisar(ENERGIA_ACORDOU);` depois da transição para ACORDADO.
  Sucesso: depois de `energia_transicao(REPOUSO)` e antes de `tab5_usb_repouso(true)`:
  `energia_avisar(ENERGIA_DORMIU);`. O `bq_anim_soltar()` (1289) fica.
- **`repouso_acordar`:** logo depois de `energia_transicao(SAINDO)`: `energia_avisar(ENERGIA_VAI_ACORDAR);`.
  Dentro do `if (retomar)`: `tab5_usb_repouso(false)` (958) **fica por enquanto**; 964-967 (despausar e
  `ao_retomar`) → `energia_avisar(ENERGIA_ACORDOU);`.

### 6a.4 `energia quem` — depois dos pedidos:
```
ouvintes (ultimo/maior ms): camera 0/14  app 0/3
```

### Testes do 6a
1. Câmera aberta + `energia repouso 180` → `pausada pelo repouso: Camera`.
2. `tocar 360 640` → `religada depois do repouso`, preview volta.
3. `energia quem` mostra a linha dos ouvintes.
4. Bateria: toque→luz ±20 ms; pendrive 20× apaga/acende.

---

## Commits 6b a 6e — um ouvinte por commit

Cada commit: uma linha na tabela `OUVINTES` (na posição indicada) e a função `ouvir_*` em
`energia_ouvintes.cpp`. Orçamentos de poucos ms. Ordem final: `usb, camera, app, c6_sono, wifi, cochilo, espnow`.

### 6b — usb (`services/tab5_usb`)
Na tabela, **primeiro**: `{ "usb", ouvir_usb, 5 }`.

```cpp
static void ouvir_usb(energia_aviso_t a)
{
  if (a == ENERGIA_DORMIU)  { tab5_usb_repouso(true); }    // so enfileira EV_REPOUSO
  if (a == ENERGIA_ACORDOU) { tab5_usb_repouso(false); }   // s_corte_trava -> s_vez (I2C); sem folha na mao
}
```
- Apagar `core.cpp:1321` (`tab5_usb_repouso(true)` e o comentário 1319-1320) e `core.cpp:958`.
- **Fica:** `core.cpp:1047` (novo pedido de corte a cada 2 s quando a música do pendrive acaba). Só sai se
  `tab5_usb.cpp`, onde `s_refs` chega a 0 com `s_repouso`, passar a `enfileirar(EV_REPOUSO, ...)` —
  commit à parte (6b'), com teste próprio.
- Testes: repouso sem pendrive → `i2c trilhos` bit3 = 0; `usb ligar` → 1 e continua 1 após 15 s (B1);
  acordar → o pendrive monta. Bateria: pendrive 20×; `usb ligar` com a tela apagada ≤ 10 s.

### 6c — c6_sono (`hal/tab5_c6_sono`)
- `.hpp`: `void tab5_c6_sono_cutucar(bool acordando);   // aviso do gerente: nao bloqueia`
- `.cpp`:

```cpp
void tab5_c6_sono_cutucar(bool acordando)
{
  // A tela vai acender: o C6 sobe JA, em paralelo com o painel (antes so via o
  // repouso acabar na proxima volta da tarefa c6sono, ate 5 s depois).
  if (acordando && enlace_dormindo()) { anotar_pedido("tela acendendo (gerente)"); tab5_c6_enlace_acordar_sem_esperar(); }
  if (s_tarefa) { xTaskNotifyGive(s_tarefa); }
}
```
- `automatico()` linha 360 e 406: `const bool repouso = tab5_power_modo() == TAB5_MODO_REPOUSO;`
  (o C6 só desmonta no REPOUSO pleno).
- Ouvinte (2 ms): `VAI_ACORDAR` → `tab5_c6_sono_cutucar(true)`; `DORMIU` → `tab5_c6_sono_cutucar(false)`.
  **Nunca** esperar o enlace.
- Testes: `c6 sono auto ligar` + repouso → em ~8 s `c6 sono` dormindo; `tocar 360 640` → último pedido
  `tela acendendo (gerente)`. Bateria: `c6 laco 50` no escuro 0 falhas; repouso 10 min ≤ 21,5 mA.

### 6d — wifi e cochilo
- `hal/tab5_wifi.hpp/.cpp`: `void tab5_wifi_cutucar(void);   // o repouso mudou: reavalia o modem sleep ja`
  → `if (s_fila) { comando_t c = CMD_ECONOMIA; xQueueSend(s_fila, &c, 0); }`.
- Ouvinte `wifi` (2 ms): `DORMIU`/`ACORDOU` → `tab5_wifi_cutucar()`.
- Ouvinte `cochilo` (5 ms): `DORMIU`/`ACORDOU` → `tab5_wifi_cochilo_vigiar()` (já roda na ui a cada
  `MEDIDA_MS`; aqui só antecipa).
- **Não mexer:** os `tab5_power_em_repouso()` de `tab5_wifi.cpp`.
- Testes: repouso com Wi-Fi → `radio: modem sleep maximo (repouso)` em < 1 s (antes até 5 s); acordar →
  `radio: ...` logo. Bateria: repouso 10 min ≤ 21,5 mA; Mesh 30 min.

### 6e — espnow
- `services/tab5_espnow.hpp/.cpp`: `void tab5_espnow_cutucar(void) { espnow_cutucar(); }` (existe em 798).
- Ouvinte `espnow` (2 ms): `DORMIU`/`ACORDOU`.
- Teste: app ESP-NOW aberto + repouso → `energia quem` mostra `radio(ESP-NOW)` sumindo em < 1 s (sem conversa viva).

---

## Commit 7 — PM num ponto só, com guarda no pipeline

1. **CPU_MAX pelo gerente:**
   - `tab5_pendrive.cpp:554-561`: `clock_maximo` → `if (sim == s_clock_max) return; energia_pedir(ENERGIA_CPU_MAX, "pendrive", sim, 0); s_clock_max = sim;` (sai o `s_pm`).
   - `tab5_video.cpp:834-843`: o mesmo, dono `"video"`.
   - `tab5_h264.cpp:364-365/400`: `energia_pedir(ENERGIA_CPU_MAX, "h264_banc", true, 0)` e no fim `false`.
   - Incluir `"energia.hpp"` nos três.
2. **Console pela ui** (padrão de `sistema_trocar_link_painel`, `core_energia.cpp:100-110`):
   - Novos `bool sistema_trocar_teto_cpu(int mhz)` e `bool sistema_reaplicar_pm(void)`, atendidos em
     `atender_pedido_de_relogio` (112).
   - HAL novo `bool tab5_power_pm_reaplicar(void)`: `esp_pm_get_configuration` → `esp_pm_configure` com
     os mesmos valores; **recusa** com `s_sono_leve` ligado.
   - `cmd_teto_cpu` (`console_sistema.cpp:417`) → `sistema_trocar_teto_cpu`; sai o texto 419-427 sobre
     "o repouso fotografa o clock" (B6 já corrigido).
   - `piscada pm` (`console_tela.cpp:424-428`) → `sistema_reaplicar_pm()`.
3. **Guarda em tempo de execução no HAL** (`tab5_power.cpp`):
   - `void tab5_power_definir_tarefa_pm(TaskHandle_t t);` — o kernel chama
     `tab5_power_definir_tarefa_pm(xTaskGetCurrentTaskHandle())` no início de `vTaskInterface`.
   - `static bool na_tarefa_pm(const char* quem)`: true se `s_tarefa_pm` nulo (boot) ou é a tarefa atual;
     senão `ESP_LOGE("%s fora da tarefa ui - recusado")` e false.
   - No início de `ajustar_teto`, `tab5_power_sono_leve`, `tab5_power_repouso`, `tab5_power_retomar`,
     `tab5_power_pm_reaplicar` e do bloco do PM de `tab5_power_aplicar`.
4. **`testes/checar_energia.sh`** (formato e filtro de comentário de `checar_i2c.sh`):
   - PM: `esp_pm_configure\(` e `esp_pm_lock_(create|acquire|release|delete)\(` só em
     `main/hal/tab5_power.cpp` e `main/kernel/energia.cpp`.
   - Transição: `tab5_power_(repouso|retomar|sono_leve|teto_cpu|modo_definir|pm_reaplicar)\(` só em
     `main/hal/tab5_power.(cpp|hpp)`, `main/hal/tab5_modo.hpp`, `main/kernel/core.cpp`,
     `main/kernel/core_energia.cpp`, `main/kernel/energia.cpp`.
   - Erro: `checar_energia: FALHOU - PM e transicoes so pelo gerente (kernel/energia) - ADR-004`.
   - Cuidado com strings de printf e comentário no fim de linha (o filtro só pula linhas que começam com `//` ou `*`).
   - Modo executável: `git update-index --chmod=+x` (o git do Mac tem core.fileMode=false).
5. **`.gitlab-ci.yml:48`**: `- testes/checar_energia.sh` logo abaixo de `checar_i2c.sh`.

Testes: pipeline verde; `energia teto 180` / `360` aceitos; `piscada pm` com a tela apagada recusado sem
travar, acordado ok; Vídeo aberto → `energia travas` mostra `energia_cpu_max active 1`. Bateria: cabo no
PC 10 min; `piscada perfil` no escuro.

---

## Commit 8 — `SISTEMA_ACORDADO_APP` por dono, e a documentação

1. Casca (`core_energia.cpp`): para o bit APP o dono é `"app:<nome>"`
   (`snprintf(d, sizeof(d), "app:%s", sistema_app_atual() ? sistema_app_atual() : "?")`, `char[ENERGIA_DONO_MAX]`).
   `sistema_acordado_bits()`: bit APP se existir pedido TELA_ACESA com dono começando por `"app:"`.
   Novo `int energia_soltar_prefixo(energia_tipo_t t, const char* prefixo)`: devolve quantos soltou; loga fora da folha.
2. `core_apps.cpp:106`: soltar `"app:<s_app->nome>"`; depois `energia_soltar_prefixo(ENERGIA_TELA_ACESA, "app:")`
   como rede de segurança, `LOGW` se soltou algo de outro app. **Sem mudança** em `berry_apps.cpp`,
   `app_video.cpp`, `app_exemplo.cpp` (todos chamam a casca na ui, com o app certo na frente).
3. Docs:
   - `docs/MAPA-SISTEMA.md`: seção 3 com novo diagrama (gerente, fases, ouvintes, pedidos); seção 4
     "Sono do P4 / clock (PM)" 🟢 e "Repouso da tela" sem "avisa só USB, câmera e app"; seção 7 itens 2 e 3 resolvidos.
   - `docs/ADR-004-gerente-energia.md`: itens 5-8 [x], Status e medidas.
   - `docs/API.md`: `energia_pedir` (serviço continua declarando recurso; quem pede direto é o sistema).
   - `kernel/app.h:678-687` e `:420-427`: comentários apontando para o gerente.

Testes: berry, app com `sistema.acordado(true)` → `energia quem` mostra `TELA_ACESA app:<nome>`; fechar →
some; Vídeo tocando → `app:Video`. Bateria completa do ADR antes e depois da fase.

---

## Riscos e prevenção

| Risco | Prevenção |
|---|---|
| Bloqueio mútuo `s_energia` × `s_vez` | Folha sem log/espera/outra trava; `energia_pedir` nunca chama `sistema_recurso`. Reconferir `tab5_camera.cpp:801/807` e `tab5_grove.cpp:345/363` (não chamar com `s_vez` na mão). |
| Ouvinte espera a ui (trava tudo) | Regra no topo da tabela; ouvintes são só cutucões (`xQueueSend 0`, `xTaskNotifyGive`, `acordar_sem_esperar`). |
| Ouvinte lento atrasa o acordar | Tempo medido por ouvinte, `LOGW` acima do orçamento, "maior" no `energia quem`. Câmera e app: exceção documentada. |
| PM reconfigurado com sono leve ativo | `esp_pm_configure` só no HAL, só na ui (guarda em execução + pipeline); `pm_reaplicar` recusa com sono leve; console passa pela ui. |
| DFS cruzando 200 MHz | `faixa_segura` intocada nas mesmas 3 funções; o gerente não configura frequência. |
| ENTRANDO/SAINDO mudam o que os módulos veem | É o objetivo (B7). Vigiar `ao_repouso` de apps que chamam algo guardado por `em_repouso` (o perfil fica pendente e vale ao acordar). |
| Travas de terceiros (USJ, dsi, SDIO) | O gerente só mostra, nunca solta. |
| RAM interna | Tabela na PSRAM; na interna ~60 B; tarefas da tortura só durante o comando. |
| NVS | Nada é gravado; medidas só na RAM. |
