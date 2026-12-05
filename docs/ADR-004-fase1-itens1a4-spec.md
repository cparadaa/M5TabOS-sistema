# ADR-004 fase 1: especificação dos itens 1 a 4 (B1, B3/B4, B2, B5/B6)

Origem: análise do consultor-opus (03/12/2026). Base `f7aa969` (linhas valem para ele; conferir).
Consertar sem mudar a arquitetura (o `kernel/energia` é da fase 2).

**Regras para todos os itens:**
- Ordem das travas: trava do dono → **uma** folha (`s_vez` do I2C **ou** `s_economia_vez`, nunca as
  duas) → mutex do lgfx. Com folha na mão: nada de log, `vTaskDelay` ou outra trava nossa.
- `esp_pm_configure` só na tarefa ui; a `faixa_segura` fica onde está.
- Código simples, comentado em português.

## 0. Correções ao ADR (conferidas no código)

- **B1 incompleto:** em repouso, `repouso_volta` (`core.cpp:~1022`) chama `tab5_usb_repouso(true)` a
  cada 2 s → `EV_REPOUSO` → `corte_tentar` cortaria de novo. Falta o estado "pedido explícito com a
  tela apagada vale até acordar".
- **B3:** a falha real é a trava presa (soltar chega antes do pegar; o IDF recusa; o pegar prende).
  "Solta com alguém precisando" é o B4. Linhas: `core_energia.cpp:55-59`.
- **B2:** `console_tela.cpp:423` e `core_radios.cpp:126` chamam `esp_pm_configure` fora da ui mesmo
  acordado. Os trilhos não podem esperar o acordar (o Mesh precisa do 5V do Grove no escuro): trilhos
  já; luz e clock pendentes.
- **B5** tem um 2º caminho: `tab5_power.cpp:1123-1127` (clock não subiu) devolve false e deixa 360 MHz
  sem sono leve. `desarmar_despertar()` (core.cpp:932) roda antes do retomar e `rearmar_despertar()`
  (core.cpp:449) sai cedo porque `s_despertar_armado == false`.
- **B6** latente (só difere depois de `energia teto`).

## Item 1 — B1: `usb ligar` religa os 5V já e o pedido vale até acordar (`services/tab5_usb.cpp`)

1. Junto de `s_repouso` (~51):
```cpp
// 'usb ligar' com a tela apagada: o pedido explicito vale ate a tela acender -
// o corte do repouso (refeito a cada volta de 2 s do kernel) espera. Sob s_corte_trava.
static bool s_ligado_no_repouso = false;
```
2. `corte_tentar` (~226), na condição de sair: acrescentar `|| s_ligado_no_repouso`.
3. `tab5_usb_repouso(false)`, sob a trava (715-721): `s_ligado_no_repouso = false;` logo depois de
   `s_repouso = false;` (comentário: acordou, o próximo repouso volta a cortar).
4. `tab5_usb_ligar` (647-656) inteira:
```cpp
void tab5_usb_ligar(bool ligar)
{
  if (ligar != ajustes_usb_a()) { ajustes_definir_usb_a(ligar); }
  if (ligar) { subir(); }
  s_trava.travar();
  s_est.ligado = ligar && s_subiu.load();
  s_trava.destravar();
  // OS 5V AGORA, NA MESMA FILA DO CORTE. Pelo perfil nao dava: com a tela
  // apagada ele so vale ao acordar, e mesmo aplicado nao religa um 5V que o
  // repouso cortou (s_cortado). Ordem: s_corte_trava -> s_vez (dentro de tab5_trilho).
  if (s_corte_trava) { xSemaphoreTake(s_corte_trava, portMAX_DELAY); }
  s_cortado = false;                                // o ajuste manda de novo na porta
  s_ligado_no_repouso = ligar && s_repouso.load();  // tela apagada: vale ate acordar
  tab5_power_usb_a(ligar);
  if (s_corte_trava) { xSemaphoreGive(s_corte_trava); }
  sistema_perfil_mudou();   // acordado, o perfil so confirma o mesmo valor
  // A porta segura o sono 10 s esperando o aparelho (so enfileira).
  if (ligar && s_subiu.load()) { ao_5v_ligar(); }
}
```
(Conferir os nomes reais: `s_trava`, `s_est`, `subir`, `s_subiu`, `ao_5v_ligar`. Manter o que a função
de hoje faz e não está aqui.)

Teste: tela apagada sem pendrive → `i2c trilhos` bit3=0; `usb ligar` → bit3=1 e continua 1 depois de
15 s; com pendrive, monta em ≤10 s e segue montado 30 s; `usb desligar` → 0; acordar e apagar de novo
→ volta a cortar.

## Item 2 — B3/B4: contagem e aplicação em fila

### 2a. B3 (`kernel/core_energia.cpp` 41-63; incluir `tab5_mutex.hpp`)
Junto de `s_seguros`: `static Trava s_economia_vez;   // FOLHA: so a conta e o acquire/release`.
A criação de `s_trava_sono` (47-54) fica antes, como está. Trocar 55-59 por:
```cpp
// A CONTA E A TRAVA DO IDF JUNTAS (B3). Antes a conta era atomica e o
// acquire/release vinha depois, fora: um "soltar" de outra tarefa chegava
// ANTES do "pegar", o IDF recusava (contagem 0) e o "pegar" deixava a trava
// presa - o aparelho nao dormia mais. FOLHA: aqui dentro nada de log, espera
// ou outra trava nossa; esp_pm_lock_* nao bloqueia (so o spinlock interno do IDF).
s_economia_vez.travar();
const uint32_t antes  = __atomic_load_n(&s_seguros, __ATOMIC_RELAXED);
const uint32_t depois = sim ? (antes | quem) : (antes & ~quem);
if (!antes && depois)      { esp_pm_lock_acquire(s_trava_sono); }
else if (antes && !depois) { esp_pm_lock_release(s_trava_sono); }
__atomic_store_n(&s_seguros, depois, __ATOMIC_RELEASE);   // leitores seguem sem trava
s_economia_vez.destravar();
```
Mutex (não `portMUX`): spinlock mascara interrupções nos dois núcleos (família do INT_WDT).
Se houver log depois da conta no código de hoje, ele fica fora da folha.

### 2b. B4 (`kernel/recursos.cpp` 47-62; incluir `tab5_mutex.hpp`)
```cpp
// Um aplicar() por vez (DONO dos recursos, B4). Sem ela duas tarefas
// calculavam a uniao em momentos diferentes e aplicavam em ordem trocada: a
// conta velha chegava por ultimo e soltava o sono com SOM ou SERIAL_GROVE em
// uso. A foto e tirada DENTRO da vez: quem aplica por ultimo ve tudo.
// Ordem: s_aplicar_vez -> folha s_economia_vez (em sistema_economia_segurar).
// NUNCA chamar sistema_recurso com uma folha na mao (s_vez do I2C, s_economia_vez).
static Trava s_aplicar_vez;
```
Em `aplicar()`: `s_aplicar_vez.travar()` no início; o cálculo sob `s_mux` como hoje; as 4 chamadas
(`sistema_economia_segurar`, `tab5_wifi_manter_acordado`, `tab5_wifi_precisar`,
`sistema_manter_acordado`) dentro da vez; `destravar()`; e o `sistema_acordar_interface()` (se existir
hoje) depois. O `ESP_LOGI` de `sistema_recurso` (~90) continua fora e antes. Conferir com grep que
nenhum chamador de `sistema_recurso` segura `s_vez` (ver `tab5_camera.cpp:801/807`,
`tab5_grove.cpp:345/363`).

## Item 3 — B2: perfil em repouso ou fora da ui: trilhos já, luz e clock pendentes

### 3a. HAL (`hal/tab5_power.cpp` 113-186, `tab5_power.hpp` ~140)
No .hpp:
```cpp
// So os trilhos do perfil (Grove, camera, radio): sem luz, sem clock, sem o
// USB-A. Serve a qualquer tarefa e ao repouso. O USB-A fica de fora: no
// repouso o dono dele e services/tab5_usb (corte e 'usb ligar' sob s_corte_trava).
void tab5_power_aplicar_trilhos(const tab5_perfil_t& perfil);
```
No .cpp: extrair dos trilhos de hoje (mesma ordem e mesmas guardas, ex. não religar rádio já ligado):
```cpp
void tab5_power_aplicar_trilhos(const tab5_perfil_t& perfil)
{
  s_aplicar_ms = tab5_agora_ms() | 1u;
  anotar_grove(perfil.grove_5v);
  tab5_trilho(TAB5_TRILHO_GROVE, perfil.grove_5v);
  tab5_power_camera(perfil.camera);
  // Nao religamos o radio ja ligado: um pulso a toa reiniciaria o C6.
  if (!perfil.radio) { tab5_power_radio(false); }
}
```
E no início de `tab5_power_aplicar`:
```cpp
  // EM REPOUSO, SO OS TRILHOS (B2): a luz acenderia a tela apagada, e o
  // esp_pm_configure tiraria o sono leve sem s_sono_leve saber - reconfigurar o
  // PM com o sono leve ativo ja travou o aparelho. Pelo kernel (aplicar_perfil)
  // nem se chega aqui em repouso; isto e a rede de seguranca da camada.
  if (tab5_power_em_repouso()) {
    ESP_LOGW(TAG, "perfil em repouso: so os trilhos (luz e clock ficam para o acordar)");
    tab5_power_aplicar_trilhos(perfil);
    return;
  }
```
e o resto: marco, `tab5_trilho(USB_A)`, `tab5_power_aplicar_trilhos(perfil)`, brilho, bloco do PM
sem mudança. (Conferir no código atual o que cada linha faz; não perder nenhum efeito.)

### 3b. Kernel (`kernel/core_energia.cpp` ~203-208, `core_interno.hpp`)
```cpp
// APLICAR O PERFIL PELO KERNEL (B2). Luz e clock so na tarefa ui e com a tela
// acesa. Em repouso, ou vindo de outra tarefa (console), os trilhos valem ja -
// o Mesh precisa do 5V do Grove no escuro - e o resto fica pendente: o
// fundo.cpp:826 reaplica na ui assim que a tela estiver acesa.
void aplicar_perfil(const tab5_perfil_t& p)
{
  const bool na_ui = sistema_na_interface() || !s_tarefa_interface;   // antes da ui: boot
  if (!na_ui || tab5_power_em_repouso()) {
    tab5_power_aplicar_trilhos(p);
    sistema_perfil_mudou();
    return;
  }
  tab5_power_aplicar(p);
}
```
`sistema_reaplicar_perfil` passa a chamar `aplicar_perfil(p)`. Declarar em `core_interno.hpp`.
Em `core_apps.cpp:129, 188, 219, 279, 310`, `tab5_power_aplicar(...)` → `aplicar_perfil(...)`.
`main.cpp` (boot) continua direto. Conferir os nomes reais (`sistema_na_interface`,
`s_tarefa_interface`) e que `fundo.cpp:826` reaplica mesmo quando a tela acende.

Teste: tela apagada → `piscada perfil` → luz continua apagada, sono leve continua ligado
(`energia quem`); ao acordar, aparece "perfil de energia" no log.

## Item 4 — B5/B6

### 4a. B6 (`hal/tab5_power.cpp:~1066`)
```cpp
  // O teto CONFIGURADO de quando a tela esta acesa, nao o medido agora (B6):
  // um 'energia teto' ou um DFS no meio faria o acordar subir ao valor errado.
  s_cpu_normal = TAB5_CPU_MAX_MHZ;
```
### 4b. B5 no HAL (`tab5_power.cpp:1123-1127`, clock não subiu)
```cpp
  if (mhz < s_cpu_normal) {
    ESP_LOGE(TAG, "retomar: clock ficou em %d MHz (esperado %d) - tela segue apagada",
             mhz, s_cpu_normal);
    ajustar_teto(s_cpu_repouso);   // volta ao clock do repouso; o kernel rearma o sono leve
    return false;
  }
```
(A linha ~1156 já faz igual no outro caminho de falha; conferir o nome `s_cpu_repouso`.)

### 4c. B5 no kernel (`kernel/core.cpp`)
Função nova antes de `repouso_acordar`, feita das linhas ~1302-1311 de `repouso_entrar`:
```cpp
// ARMAR O REPOUSO, com a tela ja apagada: o toque volta a acordar o loop e, se
// o ajuste deixa, o sono leve volta. Ao entrar no repouso e quando um acordar
// falha (B5) - antes a falha deixava a tela apagada sem sono leve e sem
// despertar armado ate um acordar dar certo. So na tarefa ui (esp_pm_configure).
static void repouso_armar(void)
{
  if (s_toque_isr_ok) {
    ulTaskNotifyTakeIndexed(UI_AVISO_IDX, pdTRUE, 0);   // zera o que sobrou
    s_isr_acorda = true;
  }
  if (s_toque_isr_ok && ajustes_sono_leve()) {
    armar_despertar();
    if (!tab5_power_sono_leve(true)) { desarmar_despertar(); }
  }
}
```
(Copiar exatamente o que `repouso_entrar` faz hoje nessas linhas; o trecho acima é o modelo.)
`repouso_entrar` passa a chamar `repouso_armar();` no lugar. No `else` da falha em `repouso_acordar`
(~994-998):
```cpp
  } else {
    ESP_LOGE(TAG, "acordando: retomar() falhou - tela segue apagada, repouso rearmado");
    if (tab5_power_em_repouso()) { repouso_armar(); }
  }
```
(Manter o que o else faz hoje.)

## Riscos
- Item 1: com `usb ligar` no escuro, os 5V ficam até acordar (escolha explícita).
- Item 2: chamar `sistema_recurso` segurando uma folha trava as tarefas (regra no comentário).
- Item 3: `piscada pm` segue chamando `esp_pm_configure` direto do console (guarda na fase 2).
- Build limpo no servidor antes de testar.
