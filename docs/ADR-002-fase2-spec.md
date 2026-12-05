# ADR-002 — FASE 2: especificação executável (USB-A e ociosidade do SD)

**Para:** executor (Sonnet). **Base:** `variantes` em `1216ef6` (fase 1 feita e medida, entrada 22
do HISTORICO_CONTA1). **Decisão:** `docs/ADR-002-gerente-sdmmc.md`, itens 5 e 6 (parte U).
Este arquivo diz **o que** mudar, **onde** e **com que código**. Nada aqui pede decisão do
executor: se uma âncora não for encontrada ou uma assinatura não bater, **pare e pergunte**.

Quatro commits, nesta ordem, cada um compilável sozinho (quem compila é o servidor: push →
pipeline; ver `docs/COMPILAR-NO-SERVIDOR.md`; nada de `compilar_tudo.sh` no Mac).

| Commit | Título | Muda comportamento? |
|---|---|---|
| F1 | USB-A: só medir (contadores, `usb medidas`, log WARN da pilha USB) | não (só conta e loga) |
| F2 | USB-A: sem sono leve durante a enumeração (prazo de 5 s) | sim, pouco |
| F3 | FatFs: 4 drives e a tabela de drives sob uma trava (cartão + pendrive) | sim |
| F4 | Cartão: ociosidade ajustável (`cartao ocioso`), padrão 30 s | sim |

Números de linha são os de hoje (antes do F1); procure sempre pela **âncora de texto**.

---

## 0. O que o código mostra (leia antes — muda a expectativa)

1. **O sono leve só existe com a tela apagada e o painel desmontado.**
   `tab5_power_sono_leve()` (`hal/tab5_power.cpp:777-800`) recusa ligar fora de
   `s_em_repouso && s_desmontado`, e o único chamador é `repouso_entrar()` (`kernel/core.cpp:1300`).
   O perfil normal tem `light_sleep_ocioso = false` (`tab5_power.hpp:131`; ninguém liga).
   Ao acordar, `tab5_power_retomar()` desliga o sono leve **antes** de `tab5_usb_repouso(false)`
   religar os 5V (`core.cpp:930-931`). **Conclusão: com a tela acesa o U2 não acontece.**
2. **No repouso os 5V do USB-A são cortados** (`tab5_usb_repouso(true)`, `tab5_usb.cpp:471-489`)
   se ninguém segura o pendrive e não há aparelho "carregando". Então o U2 só morde em casos
   estreitos: re-enumeração com a tela apagada e os 5V mantidos (Música tocando do pendrive e o
   pendrive "piscou"/foi re-espetado; ou um aparelho que carregava saiu e outro entrou).
3. **O que o usuário vê como "às vezes não reconhece" tem candidatos mais prováveis**, que o F1
   separa por contador:
   - **5V cortado no repouso (escolha de projeto):** espetado com a tela apagada só aparece ao
     acender; um pendrive parado some no repouso e remonta ~1-3 s depois de acender.
   - **Evento perdido / alça velha:** `aparelho_chegou` sai calado se `s_aparelho` ainda está de pé
     (`tab5_usb.cpp:135`), `disco_chegou` idem com `s_disco` (`:199`); se um `DEV_GONE`/
     `MSC_DEVICE_DISCONNECTED` se perder (fila de 8, `:371`, com log de erro em `:112`), **nenhum
     pendrive é reconhecido de novo até reiniciar**.
   - **Pendrive lento:** `msc_host_install_device` espera "pronto" por tempo limitado
     (`managed_components/espressif__usb_host_msc/src/msc_host.c:293-315`).
   - **Falha elétrica/enumeração:** só aparece no log do IDF (tags `HUB`, `ENUM`, `USBH`).
   - **U3 (corrida da tabela de drives):** real, mas rara — ver 0.4.
4. **U3 confirmado no código (corrida), com janela de ~65 ms por montagem do cartão:**
   `esp_vfs_fat_sdmmc_mount` escolhe o drive no começo (`components/fatfs/vfs/vfs_fat_sdmmc.c:90`,
   `ff_diskio_get_drive`) e só o registra **depois** do `sdmmc_card_init` (`:279` → `:163`). O
   `ff_diskio_get_drive`/`ff_diskio_register` (`components/fatfs/diskio/diskio.c:54-84`) **não têm
   trava**. Se o pendrive registrar nessa janela, os dois pegam o **mesmo** número e o
   `ff_diskio_register` do cartão **sobrescreve** o do pendrive (`diskio.c:70-73` libera o anterior):
   `/usb` passa a ler o cartão. Além disso `tab5_usb.cpp:214-218` calcula o drive para o rótulo
   **fora** do register — com o cartão no meio, rótulo e `s_pdrv` (usado por
   `tab5_volume_listar_pasta`) apontam para o drive errado. Probabilidade hoje: ~31-54 montagens/h ×
   65 ms ≈ 0,1 % por inserção — corrigir é obrigatório, mas não explica sozinho o sintoma.
5. **Não há gancho público para "algo foi espetado" no IDF 5.5.5.** O evento de conexão da porta é
   `HCD_PORT_EVENT_CONNECTION` em `components/usb/hub.c:385` (`root_port_handle_events`, `static`,
   roda dentro de `usb_host_lib_handle_events` na tarefa `usb_lib`). Os eventos `ENUM_EVENT_STARTED/
   COMPLETED/CANCELED` são internos (`components/usb/private_include/enum.h:39-44`). A
   `usb_host_lib_handle_events` só devolve `NO_CLIENTS`/`ALL_FREE` (`usb_host.h:41-42`). O único
   gancho público **antes** do `NEW_DEV` é o **filtro de enumeração**
   (`CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK`, chamado em `components/usb/enum.c:250`, depois do
   descritor do aparelho e antes do SET_CONFIGURATION). Não vamos remendar o IDF. **Alternativa
   honesta (F2):** segurar o sono leve por um prazo fixo a partir de quando a porta pode ver um
   aparelho chegar — os 5V voltarem e um aparelho sair — e soltar no `NEW_DEV` (quando o "USB-A" do
   aparelho assume) ou no prazo.
6. `sdkconfig` **não** está no git (só `sdkconfig.defaults`). O CI gera o sdkconfig a partir do
   defaults a cada pipeline. Mudança de Kconfig = editar `sdkconfig.defaults` (e, só para o Mac,
   o `sdkconfig` local — não vai no commit).
7. O HAL (`hal/tab5_sd.cpp`) não pode chamar `services/tab5_volumes` (camada de cima). Por isso a
   trava da tabela de drives mora no HAL, em `hal/tab5_fat` — que já é a porta do FatFs que o
   `tab5_volumes` usa. O `tab5_volumes.hpp` ganha só a nota apontando para ela.

---

## F1 — "USB-A: só medir"

**Arquivos:** `sdkconfig.defaults`, `main/services/tab5_usb.hpp`, `main/services/tab5_usb.cpp`,
`main/console/console_sistema.cpp`, `main/console.cpp`. (Local, sem commit: `sdkconfig`.)

### F1.1 `sdkconfig.defaults` — no bloco `# --- USB-A (host)`, logo depois de `CONFIG_USB_HOST_DWC_DMA_CAP_MEMORY_IN_PSRAM=y`

```
# O FILTRO DE ENUMERACAO (ADR-002 fase 2): o unico gancho publico do IDF 5.5.5
# no MEIO da enumeracao (components/usb/enum.c, depois do descritor do aparelho).
# O services/tab5_usb so CONTA por ele (aparelhos que chegaram ate ali, e se o
# sono leve estava liberado). ATENCAO: ligado sem callback, o IDF RECUSA todo
# aparelho - o tab5_usb sempre passa um que devolve true.
CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK=y
```
No `sdkconfig` local: trocar `# CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK is not set` por
`CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK=y`.

### F1.2 `tab5_usb.hpp` — no fim do arquivo (depois de `void tab5_usb_estado(...)`)

```cpp
// MEDIDAS (ADR-002 fase 2) - so diagnostico: por que um pendrive "as vezes nao
// e reconhecido". Cada etapa, do 5V ao /usb montado, tem o seu contador; console
// 'usb medidas [zerar]'. Os campos de F2/F3 ficam 0 ate esses commits entrarem.
typedef struct {
  uint32_t janela_ms;              // desde o boot ou o ultimo zerar
  uint32_t ligou_5v;               // vezes que os 5V voltaram (boot, ligar, acordar)
  uint32_t descritor;              // enumeracoes que chegaram ao descritor (filtro do IDF)
  uint32_t enum_com_sono;          // ... com o sono leve liberado naquele instante
  uint32_t aparelhos;              // NEW_DEV recebidos
  uint32_t aparelho_ocupado;       // NEW_DEV ignorado: ainda havia um aparelho aberto
  uint32_t abrir_falhou;           // usb_host_device_open falhou
  uint32_t discos;                 // MSC_DEVICE_CONNECTED recebidos
  uint32_t disco_ocupado;          // ... ignorado: ainda havia um disco instalado
  uint32_t instalar_falhou;        // msc_host_install_device falhou
  int32_t  instalar_erro;          // o ultimo esp_err_t dessa falha
  uint32_t montou;                 // /usb montado
  uint32_t montar_falhou;          // msc_host_vfs_register falhou
  int32_t  montar_erro;            // o ultimo esp_err_t dessa falha
  uint32_t sem_vaga_drive;         // F3: todos os drives do FatFs ocupados
  uint32_t saidas;                 // DEV_GONE recebidos
  uint32_t fila_cheia;             // eventos perdidos (a fila da tarefa "usb" estava cheia)
  int32_t  ate_aparelho_ms;        // 5V -> NEW_DEV, o ultimo (-1 = nenhum desde os 5V)
  int32_t  ate_aparelho_maior_ms;
  int32_t  ate_montar_ms;          // 5V -> /usb montado, o ultimo (-1 = nenhum)
  int32_t  ate_montar_maior_ms;
  uint32_t espetados_quentes;      // chegaram mais de 10 s depois dos 5V (espetados com a porta ligada)
  uint32_t porta_segurou;          // F2: vezes que a porta segurou o sono leve
  uint32_t porta_sem_aparelho;     // F2: ... e o prazo venceu sem aparelho chegar
} tab5_usb_medidas_t;
void tab5_usb_medidas(tab5_usb_medidas_t* out);
void tab5_usb_medidas_zerar(void);
```

### F1.3 `tab5_usb.cpp`

**(a) includes** — junto dos outros:
```cpp
#include "esp_timer.h"
```

**(b) estado das medidas** — logo depois de `static int s_pdrv = -1; ...` (âncora: `s_pdrv = -1;   // drive do FatFs`):
```cpp
// MEDIDAS (ADR-002 fase 2) - ver tab5_usb.hpp. Mexidas sob este spinlock: quem
// escreve sao as tarefas "usb" e "usb_lib", quem le e o console. Secoes curtas.
static portMUX_TYPE       s_med_mux = portMUX_INITIALIZER_UNLOCKED;
static tab5_usb_medidas_t s_med = { };
static int64_t            s_med_desde_us = 0;
static std::atomic<int64_t> s_5v_us{0};   // quando os 5V voltaram pela ultima vez (0 = nunca)
// Mais que isto depois dos 5V, o aparelho foi espetado com a porta ja ligada:
// o tempo "5V -> aparelho" nao diz nada sobre a enumeracao.
#define MED_JANELA_5V_US  (10LL * 1000 * 1000)

// Soma 1 num contador das medidas (o nome do campo de tab5_usb_medidas_t).
#define MED_SOMAR(campo) do { portENTER_CRITICAL(&s_med_mux); ++s_med.campo; portEXIT_CRITICAL(&s_med_mux); } while (0)

// O sono leve podia acontecer agora? Ligado pelo kernel (so no repouso) e
// ninguem segurando (nenhum bit de sistema_economia_segurar).
static bool sono_liberado(void)
{
  return tab5_power_sono_leve_ligado() && sistema_economia_seguros() == 0;
}

// Milissegundos desde os 5V, ou -1 se faz mais de MED_JANELA_5V_US.
static int32_t ms_desde_5v(void)
{
  const int64_t t = s_5v_us.load();
  const int64_t d = esp_timer_get_time() - t;
  return (t != 0 && d < MED_JANELA_5V_US) ? (int32_t)(d / 1000) : -1;
}

// Guarda um tempo "ultimo" e o "maior" das medidas.
static void med_tempo(int32_t ms, int32_t* ultimo, int32_t* maior)
{
  portENTER_CRITICAL(&s_med_mux);
  if (ms < 0) { ++s_med.espetados_quentes; }
  else {
    *ultimo = ms;
    if (ms > *maior) { *maior = ms; }
  }
  portEXIT_CRITICAL(&s_med_mux);
}
```
O `#include "tab5_power.hpp"` já existe (dá `tab5_power_sono_leve_ligado`); `app.h` já existe
(dá `sistema_economia_seguros`). Se `tab5_power_sono_leve_ligado` não for visível, pare e pergunte.

**(c) `enfileirar`** — trocar a linha do `if (!s_fila || xQueueSend(...))` por:
```cpp
  if (!s_fila || xQueueSend(s_fila, &ev, 0) != pdTRUE) {
    MED_SOMAR(fila_cheia);
    ESP_LOGE(TAG, "fila cheia: evento %d perdido", (int)t);
  }
```

**(d) o filtro de enumeração** — logo antes de `static void cliente_evento(`:
```cpp
// A ENUMERACAO CHEGOU AO DESCRITOR (CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK,
// components/usb/enum.c). Roda na tarefa "usb_lib", no meio da enumeracao: so
// conta, nunca bloqueia. Devolver false RECUSARIA o aparelho - aqui todos sao
// aceitos, e a configuracao fica a padrao (1) que o IDF ja pos em *config.
static bool filtro_enumeracao(const usb_device_desc_t* desc, uint8_t* config)
{
  (void)desc;
  (void)config;
  const bool sono = sono_liberado();
  portENTER_CRITICAL(&s_med_mux);
  ++s_med.descritor;
  if (sono) { ++s_med.enum_com_sono; }
  portEXIT_CRITICAL(&s_med_mux);
  return true;
}
```

**(e) `aparelho_chegou`** — trocar as duas primeiras instruções (o `if (s_aparelho)` e o bloco do
`usb_host_device_open`) por:
```cpp
  MED_SOMAR(aparelhos);
  if (s_aparelho) {
    // Sem hub so cabe um. Se isto contar com a porta vazia, um DEV_GONE se
    // perdeu e nenhum aparelho sera aberto ate reiniciar (ver 'usb medidas').
    MED_SOMAR(aparelho_ocupado);
    ESP_LOGW(TAG, "aparelho novo ignorado: o anterior ainda esta aberto");
    return;
  }
  if (usb_host_device_open(s_cliente, endereco, &s_aparelho) != ESP_OK) {
    s_aparelho = nullptr;
    MED_SOMAR(abrir_falhou);
    anotar_erro("um aparelho foi visto e nao abriu%s", "");
    return;
  }
  med_tempo(ms_desde_5v(), &s_med.ate_aparelho_ms, &s_med.ate_aparelho_maior_ms);
```

**(f) `aparelho_saiu`** — primeira linha do corpo: `MED_SOMAR(saidas);`

**(g) `disco_chegou`** — trocar o começo até o `return;` do install por:
```cpp
  MED_SOMAR(discos);
  if (s_disco) {
    MED_SOMAR(disco_ocupado);
    ESP_LOGW(TAG, "disco novo ignorado: o anterior ainda esta instalado");
    return;
  }
  esp_err_t r = msc_host_install_device(endereco, &s_disco);
  if (r != ESP_OK) {
    s_disco = nullptr;
    portENTER_CRITICAL(&s_med_mux);
    ++s_med.instalar_falhou;
    s_med.instalar_erro = (int32_t)r;
    portEXIT_CRITICAL(&s_med_mux);
    anotar_erro("o disco nao respondeu (%s)", esp_err_to_name(r));
    ESP_LOGW(TAG, "msc_host_install_device: %s", esp_err_to_name(r));
    return;
  }
```
E, logo **depois** do bloco `s_trava.travar(); s_est.disco = true; ... s_trava.destravar();` (o que
anota `s_est.montado`), inserir:
```cpp
  if (r == ESP_OK) {
    med_tempo(ms_desde_5v(), &s_med.ate_montar_ms, &s_med.ate_montar_maior_ms);
    MED_SOMAR(montou);
  } else {
    portENTER_CRITICAL(&s_med_mux);
    ++s_med.montar_falhou;
    s_med.montar_erro = (int32_t)r;
    portEXIT_CRITICAL(&s_med_mux);
  }
```
(Em `med_tempo` os ponteiros são para campos de `s_med` e a escrita acontece dentro do spinlock —
por isso é seguro passá-los assim.)

**(h) os 5V voltaram** — logo antes de `// A pilha USB inteira. Uma vez por boot` (antes de `subir`):
```cpp
// OS 5V DO CONECTOR VOLTARAM (boot, 'usb ligar', acordar do repouso): daqui
// a pouco um aparelho que esteja la comeca a enumerar. Marca o instante.
static void ao_5v_ligar(void)
{
  s_5v_us = esp_timer_get_time();
  MED_SOMAR(ligou_5v);
}
```

**(i) `subir()`** — logo depois de `s_ejetar_fim = xSemaphoreCreateBinary();`:
```cpp
  // O que a pilha USB reclama (enumeracao, porta, driver de disco) vai para o
  // log em WARN - e daqui que se sabe por que um aparelho nao enumerou.
  static const char* const TAGS_USB[] = { "USB HOST", "HUB", "ENUM", "USBH", "HCD DWC", "usb_phy",
                                          "USB_MSC", "USB_MSC_SCSI", "MSC VFS", "diskio_usb" };
  for (const char* t : TAGS_USB) { esp_log_level_set(t, ESP_LOG_WARN); }
```
logo depois de `hc.peripheral_map = 0; ...`:
```cpp
  hc.enum_filter_cb = filtro_enumeracao;   // so conta (ver filtro_enumeracao)
```
e, no fim de `subir()`, depois de `ESP_LOGI(TAG, "USB-A pronto (host de alta velocidade)");`:
```cpp
  ao_5v_ligar();   // no boot os 5V nascem ligados (perfil de energia)
```

**(j) `tab5_usb_ligar`** — depois de `sistema_perfil_mudou();`:
```cpp
  if (ligar && s_subiu.load()) { ao_5v_ligar(); }
```

**(k) `tab5_usb_repouso`** — no ramo `else if (s_cortado.exchange(false))`, trocar o corpo por:
```cpp
    if (ajustes_usb_a()) {
      tab5_power_usb_a(true);
      ao_5v_ligar();
    }
```
e no ramo do corte, trocar a mensagem do log por (deixa claro o que é escolha de projeto):
```cpp
    ESP_LOGI(TAG, "repouso: 5V do USB-A cortados (ninguem usando) - o que for espetado agora so aparece ao acender a tela");
```

**(l) a API das medidas** — no fim do arquivo:
```cpp
void tab5_usb_medidas(tab5_usb_medidas_t* out)
{
  if (!out) { return; }
  portENTER_CRITICAL(&s_med_mux);
  *out = s_med;
  const int64_t desde = s_med_desde_us;
  portEXIT_CRITICAL(&s_med_mux);
  out->janela_ms = (uint32_t)((esp_timer_get_time() - desde) / 1000);
}

void tab5_usb_medidas_zerar(void)
{
  const int64_t agora = esp_timer_get_time();
  portENTER_CRITICAL(&s_med_mux);
  s_med = { };
  s_med.ate_aparelho_ms = s_med.ate_aparelho_maior_ms = -1;
  s_med.ate_montar_ms = s_med.ate_montar_maior_ms = -1;
  s_med_desde_us = agora;
  portEXIT_CRITICAL(&s_med_mux);
}
```
Os "-1" do boot: em `subir()`, logo depois de `if (s_subiu.exchange(true)) { return; }`, chamar
`tab5_usb_medidas_zerar();` (é antes de qualquer evento; o protótipo já está no .hpp).

### F1.4 `console_sistema.cpp` — em `c_usb`, antes do `if (argc >= 2 && eh(argv[1], "espaco"))`

```cpp
  if (argc >= 2 && eh(argv[1], "medidas")) {
    // ADR-002 fase 2: cada etapa do 5V ao /usb montado.
    if (argc >= 3 && eh(argv[2], "zerar")) {
      tab5_usb_medidas_zerar();
      printf("%s", tr("medidas do USB-A zeradas: janela nova\n"));
      return;
    }
    tab5_usb_medidas_t m;
    tab5_usb_medidas(&m);
    printf(tr("--- USB-A: janela de %lu s ---\n"), (unsigned long)(m.janela_ms / 1000));
    printf(tr("5V ligados %lu; chegaram ao descritor %lu (com sono leve liberado %lu); aparelhos %lu; discos %lu; montados %lu\n"),
           (unsigned long)m.ligou_5v, (unsigned long)m.descritor, (unsigned long)m.enum_com_sono,
           (unsigned long)m.aparelhos, (unsigned long)m.discos, (unsigned long)m.montou);
    printf(tr("falhas: abrir %lu; instalar %lu (%s); montar %lu (%s); sem drive livre %lu\n"),
           (unsigned long)m.abrir_falhou,
           (unsigned long)m.instalar_falhou, m.instalar_falhou ? esp_err_to_name((esp_err_t)m.instalar_erro) : "-",
           (unsigned long)m.montar_falhou, m.montar_falhou ? esp_err_to_name((esp_err_t)m.montar_erro) : "-",
           (unsigned long)m.sem_vaga_drive);
    printf(tr("ignorados: aparelho ocupado %lu, disco ocupado %lu; eventos perdidos %lu; saidas %lu\n"),
           (unsigned long)m.aparelho_ocupado, (unsigned long)m.disco_ocupado,
           (unsigned long)m.fila_cheia, (unsigned long)m.saidas);
    printf(tr("5V -> aparelho: ultimo %ld ms, maior %ld ms; 5V -> /usb: ultimo %ld ms, maior %ld ms; espetados com a porta ligada %lu\n"),
           (long)m.ate_aparelho_ms, (long)m.ate_aparelho_maior_ms, (long)m.ate_montar_ms, (long)m.ate_montar_maior_ms,
           (unsigned long)m.espetados_quentes);
    printf(tr("porta segurou o sono %lu vez(es); prazo vencido sem aparelho %lu\n"),
           (unsigned long)m.porta_segurou, (unsigned long)m.porta_sem_aparelho);
    return;
  }
```
Se `esp_err_to_name` não estiver visível no arquivo, incluir `"esp_err.h"`.

### F1.5 `console.cpp` — na entrada `{ "usb", "usba", ...`, no texto de uso, depois de `"usb ejetar\t...\n"`

```cpp
    "usb medidas [zerar]\tcada etapa do 5V ao /usb montado (por que nao reconheceu)\n"
```

### F1 — riscos e o que conferir
- **Filtro ligado sem callback recusa tudo** (`enum.c:248-260`: `enum_proceed = false` sem cb).
  Conferir que `hc.enum_filter_cb = filtro_enumeracao;` está antes do `usb_host_install`.
- `MED_SOMAR` roda em `usb_lib`/`usb`/`usb_msc`: só spinlock, nada que bloqueie.
- Compilar: as 4 variantes no pipeline. Na serial: `usb medidas` responde, `descritor` = `aparelhos`
  ao espetar 1 pendrive com a tela acesa.

---

## F2 — "USB-A: sem sono leve durante a enumeração"

**Arquivos:** `main/services/tab5_usb.cpp` (só).

**Regra:** o recurso `RECURSO_USB_HOST` (política `sem_sono`, `kernel/recursos.cpp:30`) passa a ter
**dois donos** em `tab5_usb`: `"USB-A"` (o aparelho, como hoje: de `aparelho_chegou` a
`aparelho_saiu`) e `"USB-A porta"` (novo: a janela antes do aparelho existir). `sistema_recurso` é
por par (recurso, quem) — os dois não se atrapalham.

A porta segura o sono por até **5 s** a partir de: (1) os 5V voltarem (`ao_5v_ligar`) e (2) um
aparelho sair com os 5V ainda ligados (pendrive que "piscou" ou foi re-espetado). Solta quando o
`NEW_DEV` chega (o `"USB-A"` assume, e ele já cobre a instalação do disco e a montagem até a
remoção) ou quando o prazo vence. Só a tarefa `usb` mexe nesse estado (pedidos de outras tarefas e
do esp_timer viram evento na fila).

**Custo em repouso sem pendrive: zero.** No repouso os 5V estão cortados (`s_cortado`) e nada arma
a porta; com a tela acesa o sono leve não existe (0.1), então segurar 5 s ao acender não custa nada.

### F2.1 eventos e fila
- Em `typedef enum { EV_APARELHO, ... EV_EJETAR } ev_tipo_t;` acrescentar **no fim**:
  `EV_PORTA_VIGIAR, EV_PORTA_PRAZO`.
- Em `subir()`: `s_fila = xQueueCreate(8, ...)` → `xQueueCreate(12, sizeof(ev_t))` (dois tipos de
  evento novos; custa ~32 B).
- Mover a linha `static std::atomic<bool> s_cortado{false};` (hoje logo antes de
  `bool tab5_usb_cortado`) para o bloco ESTADO, junto de `s_presente` (o F2 a usa antes).

### F2.2 o código da porta — logo depois de `ao_5v_ligar` (F1.3 h), e `ao_5v_ligar` muda

```cpp
// A PORTA SEM SONO DURANTE A ENUMERACAO (ADR-002 fase 2, U2).
//
// No sono leve o controlador para de mandar o SOF a cada milissegundo e um
// aparelho no meio da enumeracao desiste. O IDF 5.5.5 nao avisa quando algo e
// espetado (o evento de conexao fica dentro de components/usb/hub.c), entao a
// porta segura o sono por PORTA_PRAZO_MS a partir de quando um aparelho PODE
// chegar: os 5V voltaram, ou um aparelho saiu com os 5V ligados. O aparelho
// que chega (aparelho_chegou) assume com o "USB-A" dele e a porta solta.
// So a tarefa "usb" mexe aqui; os outros pedem por evento.
#define PORTA_PRAZO_MS  5000
static const char* const PORTA_QUEM = "USB-A porta";
static esp_timer_handle_t s_porta_prazo = nullptr;
static bool               s_porta_segura = false;   // so a tarefa "usb"

// Na tarefa "usb": segura (ou estende o prazo).
static void porta_segurar(void)
{
  if (!s_porta_prazo) { return; }
  if (!s_porta_segura) {
    s_porta_segura = true;
    sistema_recurso(RECURSO_USB_HOST, PORTA_QUEM, true);
    MED_SOMAR(porta_segurou);
  }
  esp_timer_stop(s_porta_prazo);   // nao estava armado: devolve erro, e esta tudo bem
  esp_timer_start_once(s_porta_prazo, (uint64_t)PORTA_PRAZO_MS * 1000);
}

// Na tarefa "usb": solta. 'venceu' = o prazo acabou sem aparelho chegar.
static void porta_soltar(bool venceu)
{
  if (s_porta_prazo) { esp_timer_stop(s_porta_prazo); }
  if (!s_porta_segura) { return; }
  s_porta_segura = false;
  sistema_recurso(RECURSO_USB_HOST, PORTA_QUEM, false);
  if (venceu) { MED_SOMAR(porta_sem_aparelho); }
}

// O prazo venceu (tarefa do esp_timer): so avisa a tarefa "usb".
static void ao_prazo_da_porta(void*)
{
  enfileirar(EV_PORTA_PRAZO, 0, nullptr);
}
```
`ao_5v_ligar` passa a ser (substitui a de F1.3 h; deve ficar **depois** de `enfileirar`, que já está
acima no arquivo):
```cpp
static void ao_5v_ligar(void)
{
  s_5v_us = esp_timer_get_time();
  MED_SOMAR(ligou_5v);
  // A pilha ainda nao subiu (boot com o ajuste desligado): nao ha quem atenda.
  if (s_subiu.load() && s_fila) { enfileirar(EV_PORTA_VIGIAR, 0, nullptr); }
}
```
**Ordem no arquivo:** `ao_5v_ligar` usa `enfileirar` e as funções da porta são usadas por
`aparelho_chegou/saiu`. Colocar o bloco "PORTA" (com `porta_segurar`, `porta_soltar`,
`ao_prazo_da_porta`, `ao_5v_ligar`) **logo depois de `msc_evento`** e antes de
`// O APARELHO (qualquer um)`. Mover `ao_5v_ligar` de F1 para lá.

### F2.3 onde a porta é usada
- `aparelho_chegou`: logo depois de `sistema_recurso(RECURSO_USB_HOST, "USB-A", true);`:
  ```cpp
  porta_soltar(false);   // o aparelho chegou: o "USB-A" dele segura daqui em diante
  ```
- `aparelho_saiu`: logo depois de `sistema_recurso(RECURSO_USB_HOST, "USB-A", false);`:
  ```cpp
  // Saiu com os 5V ligados: pode ser um pendrive que piscou ou foi re-espetado
  // - a proxima enumeracao nao pode pegar o sono leve. (5V cortados: nada vem.)
  if (!s_cortado.load()) { porta_segurar(); }
  ```
- `tarefa_usb`, no `switch`, dois casos novos:
  ```cpp
        case EV_PORTA_VIGIAR:  if (!s_aparelho) { porta_segurar(); } break;
        case EV_PORTA_PRAZO:   porta_soltar(true); break;
  ```
- `subir()`, logo depois de criar a fila (antes de `usb_host_install`):
  ```cpp
  const esp_timer_create_args_t pa = { .callback = ao_prazo_da_porta, .arg = nullptr,
                                       .dispatch_method = ESP_TIMER_TASK, .name = "usb_porta",
                                       .skip_unhandled_events = true };
  if (esp_timer_create(&pa, &s_porta_prazo) != ESP_OK) { s_porta_prazo = nullptr; }
  ```
  (sem o timer, `porta_segurar` não faz nada — nunca prende o sono sem prazo).

### F2 — riscos e o que conferir
- Nunca preso: todo `porta_segurar` arma o prazo; o prazo sempre vira `porta_soltar(true)`.
  Conferir com `energia sono` 6 s depois de `usb ligar` sem pendrive: **sem** `USB-A porta`.
- `sistema_recurso` loga INFO ao mudar ("usando USB-A: USB-A porta") — 2 linhas por acender a tela.
- Caso **não coberto** (decisão do dono, ver fim): no repouso, aparelho que carregava sai e um
  pendrive entra **mais de 5 s depois**, com os 5V ainda ligados → enumera com sono leve.
- Conferir: `usb medidas` → `enum_com_sono` = 0 nos testes com a tela apagada (bateria, U-c).

---

## F3 — "FatFs: 4 drives e a tabela sob uma trava"

**Arquivos:** `sdkconfig.defaults`, `main/hal/tab5_fat.hpp`, `main/hal/tab5_fat.cpp`,
`main/hal/tab5_sd.cpp`, `main/services/tab5_usb.cpp`, `main/services/tab5_volumes.hpp` (só
comentário), `main/console/console_cartao.cpp`. (Local, sem commit: `sdkconfig`.)

### F3.1 `sdkconfig.defaults` — depois de `CONFIG_FATFS_API_ENCODING_UTF_8=y`

```
# QUANTOS DISCOS O FATFS MONTA AO MESMO TEMPO (ADR-002 fase 2, U3). O padrao e
# 2 - exatamente o cartao e o pendrive, sem folga. Com 4 sobra margem; o custo
# sao poucos ponteiros por drive (~50 B de RAM interna por drive a mais). A
# corrida de verdade (dois pegando o mesmo drive) e resolvida pela trava em
# hal/tab5_fat, nao por este numero.
CONFIG_FATFS_VOLUME_COUNT=4
```
No `sdkconfig` local (linha ~3071): `CONFIG_FATFS_VOLUME_COUNT=2` → `=4`. **Build limpo** no Mac se
for compilar lá (memória "objeto velho ao trocar componente"); no CI o build é do zero (só ccache).

### F3.2 `hal/tab5_fat.hpp` — no fim

```cpp
// A TABELA DE DRIVES DO FATFS (ADR-002 fase 2, U3) - dona unica.
//
// O FatFs numera os discos montados (0:, 1:, ...). Escolher o numero
// (ff_diskio_get_drive) e registrar o disco nele (ff_diskio_register) sao dois
// passos SEM trava no IDF, e o esp_vfs_fat_sdmmc_mount do cartao faz o
// card_init (~65 ms) entre os dois. Se o pendrive montar nessa janela, os dois
// pegam o mesmo numero e o cartao apaga o registro do pendrive.
//
// Quem monta ou desmonta um FAT (hal/tab5_sd, services/tab5_usb) faz isso entre
// travar e soltar. Ordem das travas: a do dono do disco (s_mutex do cartao)
// ANTES desta; nunca o contrario. Bloqueia: fora da tarefa de interface.
void tab5_fat_drives_travar(const char* quem);   // 'quem' para as medidas ("cartao", "pendrive")
void tab5_fat_drives_soltar(void);

// Medidas da trava (console 'cartao medidas').
typedef struct {
  uint32_t vezes;
  uint32_t maior_espera_ms;
  uint32_t maior_posse_ms;
  char     posse_quem[16];   // quem segurou a maior posse
} tab5_fat_drives_med_t;
void tab5_fat_drives_medidas(tab5_fat_drives_med_t* out);
```

### F3.3 `hal/tab5_fat.cpp` — includes e código no fim

```cpp
#include "tab5_mutex.hpp"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include <string.h>
```
```cpp
// ---------------------------------------------------------------------------
// A TABELA DE DRIVES (ver tab5_fat.hpp)
// ---------------------------------------------------------------------------
static Trava       s_drives;                 // nasce com os construtores globais
static int64_t     s_drives_desde_us = 0;    // inicio da posse atual (sob s_drives)
static const char* s_drives_quem = "";       // quem tem a posse (sob s_drives)
static portMUX_TYPE          s_drives_mux = portMUX_INITIALIZER_UNLOCKED;
static tab5_fat_drives_med_t s_drives_med = { };

void tab5_fat_drives_travar(const char* quem)
{
  const int64_t t0 = esp_timer_get_time();
  s_drives.travar();
  const int64_t agora = esp_timer_get_time();
  s_drives_desde_us = agora;
  s_drives_quem = quem ? quem : "?";
  const uint32_t espera = (uint32_t)((agora - t0) / 1000);
  portENTER_CRITICAL(&s_drives_mux);
  ++s_drives_med.vezes;
  if (espera > s_drives_med.maior_espera_ms) { s_drives_med.maior_espera_ms = espera; }
  portEXIT_CRITICAL(&s_drives_mux);
}

void tab5_fat_drives_soltar(void)
{
  const uint32_t posse = (uint32_t)((esp_timer_get_time() - s_drives_desde_us) / 1000);
  char quem[sizeof(s_drives_med.posse_quem)];
  strlcpy(quem, s_drives_quem, sizeof(quem));   // copia fora do spinlock
  portENTER_CRITICAL(&s_drives_mux);
  if (posse > s_drives_med.maior_posse_ms) {
    s_drives_med.maior_posse_ms = posse;
    memcpy(s_drives_med.posse_quem, quem, sizeof(quem));
  }
  portEXIT_CRITICAL(&s_drives_mux);
  s_drives.destravar();
}

void tab5_fat_drives_medidas(tab5_fat_drives_med_t* out)
{
  if (!out) { return; }
  portENTER_CRITICAL(&s_drives_mux);
  *out = s_drives_med;
  portEXIT_CRITICAL(&s_drives_mux);
}
```

### F3.4 `hal/tab5_sd.cpp`
- include: `#include "tab5_fat.hpp"   // a tabela de drives do FatFs (ADR-002 U3)`
- Logo **antes** de `montar_de_verdade_passos` (a função que tem `tab5_marco("sd: montando", 0);`),
  acrescentar:
  ```cpp
  // Monta o FAT do cartao com a tabela de drives do FatFs travada (ADR-002 U3):
  // o esp_vfs_fat_sdmmc_mount escolhe o drive no comeco e so o registra depois
  // do card_init - sem a trava, o pendrive podia pegar o mesmo numero.
  static esp_err_t montar_fat(const sdmmc_host_t* host, const sdmmc_slot_config_t* slot,
                              const esp_vfs_fat_sdmmc_mount_config_t* mnt)
  {
    tab5_fat_drives_travar("cartao");
    const esp_err_t err = esp_vfs_fat_sdmmc_mount(TAB5_SD_RAIZ, host, slot, mnt, &s_card);
    tab5_fat_drives_soltar();
    return err;
  }
  ```
- Trocar as **duas** chamadas `esp_vfs_fat_sdmmc_mount(TAB5_SD_RAIZ, &host, &slot, &mnt, &s_card)`
  (hoje `:358` e `:369`) por `montar_fat(&host, &slot, &mnt)`.
- Em `desmontar_de_verdade`, trocar `esp_vfs_fat_sdcard_unmount(TAB5_SD_RAIZ, s_card);` por:
  ```cpp
  tab5_fat_drives_travar("cartao");
  esp_vfs_fat_sdcard_unmount(TAB5_SD_RAIZ, s_card);   // tira o drive da tabela
  tab5_fat_drives_soltar();
  ```
- O caminho cru (`cru_preparar`/`cru_soltar`) **não** mexe na tabela: não muda.
- Conferir com `grep -n "esp_vfs_fat_sdmmc_mount\|esp_vfs_fat_sdcard_unmount" main/hal/tab5_sd.cpp`:
  depois da mudança só pode aparecer dentro de `montar_fat` e de `desmontar_de_verdade`.

### F3.5 `services/tab5_usb.cpp`
- include: `#include "tab5_fat.hpp"   // a tabela de drives do FatFs (ADR-002 U3)`
- Em `disco_chegou`, trocar o bloco que vai de `// O drive que o FatFs vai dar a ele` até
  `r = msc_host_vfs_register(s_disco, TAB5_USB_RAIZ, &mc, &s_vfs);` por:
  ```cpp
  // A TABELA DE DRIVES TRAVADA (ADR-002 U3): o drive escolhido aqui e o MESMO
  // que o msc_host_vfs_register usa por dentro (o mesmo calculo, e ninguem mais
  // registra no meio). E dele que vem o rotulo e o s_pdrv.
  esp_vfs_fat_mount_config_t mc = VFS_FAT_MOUNT_DEFAULT_CONFIG();
  mc.max_files = 8;
  BYTE pdrv = 0xFF;
  tab5_fat_drives_travar("pendrive");
  if (ff_diskio_get_drive(&pdrv) == ESP_OK) {
    r = msc_host_vfs_register(s_disco, TAB5_USB_RAIZ, &mc, &s_vfs);
  } else {
    r = ESP_ERR_NO_MEM;   // todos os drives ocupados (CONFIG_FATFS_VOLUME_COUNT)
    MED_SOMAR(sem_vaga_drive);
  }
  tab5_fat_drives_soltar();
  if (r != ESP_OK) { pdrv = 0xFF; }
  ```
- Ainda em `disco_chegou`, juntar os dois blocos de trava do fim num só (o rótulo e o drive mudam
  juntos):
  ```cpp
  s_trava.travar();
  snprintf(s_nome, sizeof(s_nome), "%s", rotulo[0] ? rotulo : (produto[0] ? produto : "Pendrive"));
  s_pdrv = (pdrv != 0xFF) ? (int)pdrv : -1;
  s_trava.destravar();
  ```
- Em `disco_saiu`, trocar `if (s_vfs) { msc_host_vfs_unregister(s_vfs); s_vfs = nullptr; }` por:
  ```cpp
  if (s_vfs) {
    tab5_fat_drives_travar("pendrive");
    msc_host_vfs_unregister(s_vfs);   // tira o drive da tabela
    tab5_fat_drives_soltar();
    s_vfs = nullptr;
  }
  ```
- Em `disco_ejetar`, trocar `msc_host_vfs_unregister(s_vfs);` pelo mesmo trio
  (`tab5_fat_drives_travar("pendrive"); msc_host_vfs_unregister(s_vfs); tab5_fat_drives_soltar();`).

### F3.6 `services/tab5_volumes.hpp` — no comentário de cabeçalho, antes de `#pragma once`

```cpp
// A TABELA DE DRIVES DO FATFS (quem pega 0:, 1:...) e de hal/tab5_fat
// (tab5_fat_drives_travar): o cartao (HAL) e o pendrive montam por la.
```

### F3.7 `console/console_cartao.cpp` — em `cartao_medidas`, logo depois do `printf` das montagens

```cpp
  {
    tab5_fat_drives_med_t d;
    tab5_fat_drives_medidas(&d);
    printf(tr("tabela de drives do FatFs: %lu posse(s); maior espera %lu ms; maior posse %lu ms (%s)\n"),
           (unsigned long)d.vezes, (unsigned long)d.maior_espera_ms, (unsigned long)d.maior_posse_ms,
           d.posse_quem[0] ? d.posse_quem : "-");
  }
```
(include `"tab5_fat.hpp"` se ainda não vier por outro cabeçalho). Note: `cartao medidas zerar` não
zera estas (são do boot) — está bem assim, é diagnóstico.

### F3 — riscos e o que conferir
- **Ordem das travas:** cartão = `s_mutex` → drives → gerente SDMMC; pendrive = drives → I/O do
  MSC (que não pega nenhuma trava do cartão). Sem ciclo. Ninguém pode chamar `tab5_sd_*` com a
  trava de drives presa (conferir com grep: só os 5 pontos acima chamam `tab5_fat_drives_travar`).
- **Espera nova:** o cartão pode esperar o `f_mount` do pendrive (dezenas a centenas de ms; um
  pendrive ruim, segundos) segurando a `s_mutex` — quem grava log espera junto. Medido em
  `maior_espera_ms`; meta < 1000 ms.
- RAM: comparar a interna livre de `mem` antes/depois; meta: diferença < 256 B.

---

## F4 — "Cartão: ociosidade ajustável, padrão 30 s"

**Arquivos:** `main/hal/tab5_sd.hpp`, `main/hal/tab5_sd.cpp`, `main/services/ajustes.h`,
`main/services/ajustes.cpp`, `main/kernel/core.cpp`, `main/console/console_cartao.cpp`,
`main/console.cpp`.

Há padrão de ajustes com NVS (tabela `AJUSTES[]` em `ajustes.cpp:96`, como `tela_s`): o valor mora
lá; o HAL só recebe o número (o HAL não inclui `ajustes.h`); o kernel aplica no boot.

### F4.1 `tab5_sd.hpp` — perto das medidas (depois de `void tab5_sd_medidas_zerar(void);`)

```cpp
// OCIOSIDADE DO CARTAO (ADR-002 fase 2): depois que o ultimo usuario solta, o
// cartao fica montado mais estes segundos antes de desmontar de verdade. Mais
// tempo = menos montagens (cada uma ~65 ms e cache frio) e o LDO ligado mais
// tempo. Quem guarda o valor e services/ajustes ("sd_ocioso"); o kernel aplica
// no boot. Vale a partir da proxima vez que o prazo for armado.
#define TAB5_SD_OCIOSO_MIN_S     5
#define TAB5_SD_OCIOSO_MAX_S     240
#define TAB5_SD_OCIOSO_PADRAO_S  30
void     tab5_sd_ocioso_definir(uint32_t segundos);   // fora da faixa: encosta no limite
uint32_t tab5_sd_ocioso_s(void);
```

### F4.2 `tab5_sd.cpp`
- Trocar `static const uint64_t   SD_OCIOSO_US = 10ULL * 1000 * 1000;` por:
  ```cpp
  static std::atomic<uint32_t> s_ocioso_s{TAB5_SD_OCIOSO_PADRAO_S};   // tab5_sd_ocioso_definir
  static uint64_t ocioso_us(void) { return (uint64_t)s_ocioso_s.load() * 1000 * 1000; }
  ```
- No comentário logo acima (`ele fica montado mais SD_OCIOSO_MS:`) → `ele fica montado mais
  tab5_sd_ocioso_s() segundos (ajustavel, padrao 30):`.
- Trocar **todas** as ocorrências de `SD_OCIOSO_US` por `ocioso_us()` (hoje 2: em
  `tab5_sd_desmontar` e no empréstimo, `esp_timer_start_once(s_ocioso, SD_OCIOSO_US)`). Conferir
  com `grep -n SD_OCIOSO main/hal/tab5_sd.cpp` → nada.
- Logo depois de `tab5_sd_medidas_zerar` (fim do arquivo):
  ```cpp
  void tab5_sd_ocioso_definir(uint32_t segundos)
  {
    if (segundos < TAB5_SD_OCIOSO_MIN_S) { segundos = TAB5_SD_OCIOSO_MIN_S; }
    if (segundos > TAB5_SD_OCIOSO_MAX_S) { segundos = TAB5_SD_OCIOSO_MAX_S; }
    s_ocioso_s = segundos;
  }

  uint32_t tab5_sd_ocioso_s(void) { return s_ocioso_s.load(); }
  ```

### F4.3 `ajustes.h` — depois do bloco `tela_s` (âncora: `void    ajustes_definir_tela_s(uint8_t segundos);`)

```cpp
// OCIOSIDADE DO CARTAO, em segundos (ADR-002 fase 2): quanto o cartao fica
// montado depois do ultimo uso. Faixa e padrao sao os do HAL (tab5_sd.hpp:
// TAB5_SD_OCIOSO_*). Console: 'cartao ocioso [segundos]'.
uint8_t ajustes_sd_ocioso_s(void);
void    ajustes_definir_sd_ocioso_s(uint8_t segundos);
```

### F4.4 `ajustes.cpp`
- include: `#include "tab5_sd.hpp"   // TAB5_SD_OCIOSO_* (faixa e padrao)`
- variável, junto de `s_tela_s`:
  `static uint8_t s_sd_ocioso_s = TAB5_SD_OCIOSO_PADRAO_S;   // cartao montado sem uso (ADR-002)`
- tabela `AJUSTES[]`, logo depois da linha `U8_("tela_s", ...)`:
  `U8_("sd_ocioso", s_sd_ocioso_s, TAB5_SD_OCIOSO_MIN_S, TAB5_SD_OCIOSO_MAX_S),`
- funções, logo depois de `ajustes_definir_tela_s`:
  ```cpp
  uint8_t ajustes_sd_ocioso_s(void) { return s_sd_ocioso_s; }

  void ajustes_definir_sd_ocioso_s(uint8_t segundos)
  {
    s_sd_ocioso_s = (segundos < TAB5_SD_OCIOSO_MIN_S) ? TAB5_SD_OCIOSO_MIN_S
                  : (segundos > TAB5_SD_OCIOSO_MAX_S) ? TAB5_SD_OCIOSO_MAX_S : segundos;
    marcar(&s_sd_ocioso_s);
  }
  ```
  (Chave nova na NVS: aparelhos existentes começam no padrão 30.)

### F4.5 `kernel/core.cpp` — em `sistema_iniciar`, logo depois de `tab5_sd_iniciar();` (âncora: `cria o mutex do cartao ANTES`)

```cpp
  tab5_sd_ocioso_definir(ajustes_sd_ocioso_s());   // a ociosidade gravada (ADR-002 fase 2)
```

### F4.6 `console_cartao.cpp` — em `cmd_cartao`, logo depois da linha do `medidas`

```cpp
  if (argc >= 2 && eh(argv[1], "ocioso")) {
    // ADR-002 fase 2: quanto o cartao fica montado sem uso (gravado na NVS).
    if (argc >= 3) {
      const int s = atoi(argv[2]);
      ajustes_definir_sd_ocioso_s((uint8_t)(s < 0 ? 0 : (s > 255 ? 255 : s)));
      tab5_sd_ocioso_definir(ajustes_sd_ocioso_s());
    }
    printf(tr("cartao ocioso: %lu s (faixa %d-%d; vale no proximo uso)\n"),
           (unsigned long)tab5_sd_ocioso_s(), TAB5_SD_OCIOSO_MIN_S, TAB5_SD_OCIOSO_MAX_S);
    return;
  }
```
include `"ajustes.h"` se não estiver visível (e `<stdlib.h>` para `atoi`, se faltar).

### F4.7 `console.cpp` — na entrada `{ "cartao", ...`, depois de `"cartao medidas [zerar]\t..."`

Trocar o fim da linha das medidas para `...e erros\n"` e acrescentar:
```cpp
       "cartao ocioso [segundos]\tquanto o cartao fica montado sem uso (5-240 s, padrao 30)"),
```

### F4 — riscos e o que conferir
- Mais tempo montado = LDO e cartão ligados mais tempo; o ensaio decide (abaixo).
- `cartao ocioso` sem número só mostra; com número grava na NVS (caminho adiado do `marcar`).
- Depois de reiniciar, `cartao ocioso` mostra o valor gravado.

### F4 — plano de medição de energia (para o dono decidir 30 × 60 s)

Na bateria, sem cabo (o cabo USB impede o sono), Wi-Fi e Mesh **como no uso normal**, sem música,
**sem pendrive**, bateria entre 40 % e 90 %, as três rodadas no mesmo dia. Cada rodada:

```
cartao ocioso 10          (na 2a rodada: 30; na 3a: 60)
cartao medidas zerar
energia ensaio comecar 20 1
```
→ tirar o cabo, deixar a tela apagar, não mexer ~22 min (2 de acomodação + 20 medindo, só a fase
"base"). Ligar o cabo e:
```
energia ensaio
cartao medidas
```
Anotar: mA médio da fase base; montagens e "por hora"; média e maior ms por montagem.
Se a diferença entre 30 e 60 for menor que 0,5 mA, repetir as duas uma vez.
**Regra proposta** (decisão do dono): fica o de menor mA; se a diferença 30×60 ficar abaixo de
0,5 mA (ruído), fica **60 s** (menos montagens = menos cache frio = SD menos "lento"). Depois:
`cartao ocioso <escolhido>` grava; mudar `TAB5_SD_OCIOSO_PADRAO_S` só se o dono quiser o novo
padrão de fábrica (um commit de uma linha).

---

## Ordem de gravação e bateria de testes no aparelho

**Ordem recomendada (decisão do dono):** push do **F1 sozinho** → pipeline → gravar → medir o
"antes" (U-a e U-b abaixo, com o F1). Depois push de F2-F4 → gravar o último → medir o "depois".
Se algo quebrar, volta só o commit culpado.

### O que o agente serial faz sozinho (cabo ligado, tela acesa)
Com um pendrive FAT32 **já espetado** pelo usuário antes de começar.

| # | Teste | Comandos | Meta |
|---|---|---|---|
| S1 | Boot limpo | `usb medidas`, `cartao ocioso`, `cartao medidas`, `mem` | contadores 0; ocioso 30 (F4); anotar interna livre |
| S2 | 20 ciclos de 5V (re-enumeração sem mãos) | 20× (`usb desligar`, esperar 2 s, `usb ligar`, esperar 6 s, `usb`) e no fim `usb medidas` | 20/20 "montado"; `montou`=20; falhas 0; ignorados 0; eventos perdidos 0; `5V -> /usb` maior < 3000 ms |
| S3 | Corrida cartão × pendrive (F3) | `cartao ocioso 5`; 20× (`usb desligar`, 2 s, `usb ligar`, e **em seguida** `ls /sdcard` 3× seguidos, 6 s, `ls /usb`, `usb`) | 20/20: `ls /usb` mostra o conteúdo do **pendrive** e o nome em `usb` é o do pendrive; `cartao medidas`: maior espera da tabela < 1000 ms. Voltar `cartao ocioso 30` |
| S4 | Porta não prende o sono (F2) | sem pendrive (pedir ao usuário para tirar): `usb desligar`, `usb ligar`, esperar 7 s, `energia sono`, `usb medidas` | "recursos em uso" **sem** `USB-A porta`; `porta segurou` +1 e `prazo vencido sem aparelho` +1 |
| S5 | Leitura do pendrive igual | `usb ler <arquivo de ~20 MB>` antes (F1) e depois (F4) | KB/s ± 10 % |
| S6 | Montagens do cartão acordado | `cartao medidas zerar`, 30 min sem mexer, no mesmo estado em que as 31-54/h foram medidas (cabo ligado), `cartao medidas` | com 30 s: montagens/h ≤ 1/3 do medido com 10 s (antes: 31-54/h) |
| S7 | Regressão da fase 1 | `c6 laco 50` com Música tocando do cartão + leitura de ~20 MB; `cartao medidas` | iguais à entrada 22: espera do slot 0 < 20 ms, "secou" 0, recuperações 0 |
| S8 | RAM (F3) | `mem` | interna livre caiu < 256 B em relação ao S1 do firmware F1 |

### O que precisa do usuário
| # | Teste | Como | Meta |
|---|---|---|---|
| U-a | 20 inserções, tela acesa | tirar e espetar o pendrive 20× (espera 5 s entre tirar e espetar; 10 s depois de espetar); se tiver, mais 10× com um 2º modelo de pendrive. Agente lê `usb medidas` no fim | `montou` = nº de inserções; `descritor` = `aparelhos`; todas as falhas 0; `aparelho/disco ocupado` 0 |
| U-b | 10 inserções, tela apagada (5V cortado — por projeto) | esperar o log "5V do USB-A cortados", espetar, esperar 10 s, tocar para acender, contar até o aviso "Pendrive" na barra | 10/10 montam; ≤ 3 s depois de acender (`5V -> /usb` maior < 3000 ms) |
| U-c | 10 re-inserções com a tela apagada e os 5V ligados (F2) | **na bateria**: tocar uma música do pendrive, deixar a tela apagar, tirar e re-espetar em ≤ 3 s, 10×; depois ligar o cabo e o agente lê `usb medidas` | `enum_com_sono` = **0** (antes do F2 deve aparecer > 0 se o U2 for real); `montou` ≥ 10 |
| U-d | Energia 10/30/60 s (F4) | as 3 rodadas da seção F4 | decidir pelo critério; anotar mA e montagens/h |
| U-e | F2 sem custo | uma rodada `energia ensaio comecar 10 1` **com** pendrive espetado e parado, comparar com a rodada sem pendrive de U-d (mesmo ocioso) | diferença < 0,5 mA |

Se U-a/U-b falharem com F1-F4: os contadores dizem a etapa (descritor sem `aparelhos` = enumeração
falhou depois do descritor; `aparelhos` sem `discos` = não é MSC ou driver não viu; `instalar
falhou` com o erro = pendrive lento/estranho; `ocupado` > 0 = alça velha por evento perdido — aí
vem um F5, fora desta spec). O log do agente deve trazer as linhas W/E das tags `HUB`, `ENUM`,
`USBH`, `USB_MSC`.

---

## Pontos que exigem decisão do dono

1. **Ociosidade final: 30 ou 60 s** (U-d), pela regra proposta na seção F4; e se o novo valor vira
   o padrão de fábrica.
2. **5V cortado no repouso continua?** (escolha de projeto: economiza, mas o pendrive espetado
   com a tela apagada só aparece ao acender, e um pendrive parado some e remonta ~1-3 s depois de
   acender). A spec só deixa isso claro no log.
3. **Caso não coberto pelo F2:** aparelho que carregava sai, e um pendrive entra > 5 s depois com a
   tela apagada. Cobrir custaria segurar o sono enquanto os 5V estiverem ligados no repouso (mA).
   Proposta: não cobrir.
4. **Ligar `CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK`** (opção oficial do IDF, mas muda a
   pilha USB: sem callback recusa tudo). Proposta: ligar, só para contar.
5. **Ordem de push:** F1 sozinho primeiro (medir o "antes"), depois F2-F4.
6. **Prazo da porta: 5 s** (cobre debounce 250 ms + reset 30+30 ms + descritores com folga).
7. Se U-a mostrar `aparelho/disco ocupado` > 0, autorizar um F5 (recuperar a alça velha) — fora
   desta fase.
