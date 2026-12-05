# ADR-004 fase 1, item 0: especificação (só medir, nada muda de comportamento)

Objetivo: números do "antes" para a bateria do ADR-004. **Nenhuma mudança de comportamento**:
só contadores e comandos de console. Regras do projeto: código simples, comentado em português;
nada de ESP_LOG dentro de callback de sono; medidas só na RAM (nada de NVS).

## 1. Módulo novo `main/hal/tab5_energia_medidas.hpp/.cpp`

Mecanismo de medida (HAL, porque lê o PM do IDF). API em C (`extern "C"` como os vizinhos):

```c
void tab5_energia_medidas_iniciar(void);        // registra os callbacks de sono leve (uma vez)
void tab5_energia_marcar_repouso(bool entrou);  // chamada pelo core ao entrar/sair do repouso
void tab5_energia_anotar_mA(float mA);          // chamada 1x/s por quem já lê o INA226
void tab5_energia_anotar_toque_luz(uint32_t us);// tempo do início do acordar até a luz acender
void tab5_energia_imprimir(void);               // para o console
void tab5_energia_zerar(void);
uint32_t tab5_energia_desde_transicao_ms(void); // há quanto tempo no modo atual
```

**Sono leve (`CONFIG_PM_LIGHT_SLEEP_CALLBACKS`):**
- Conferir a assinatura exata em `~/.m5tabos` (IDF 5.5.5): `components/esp_pm/include/esp_pm.h`
  (`esp_pm_light_sleep_register_cbs`, `esp_pm_sleep_cbs_register_config_t`, `esp_pm_light_sleep_cb_t`).
- Callbacks `IRAM_ATTR`, sem log, sem float, sem trava: só somas em variáveis `static volatile`
  de 32/64 bits (DRAM). Medem: nº de sonos, tempo total dormindo (o `sleep_time_us` do callback de
  saída), maior sono.
- Motivo de cada acordar: só se `esp_sleep_get_wakeup_causes()` (ou `_cause()`) for seguro em IRAM
  (conferir `IRAM_ATTR` em `components/esp_hw_support/sleep_modes.c`). Se for, contar por causa
  (GPIO, timer, UART, outros). Se não for, NÃO chamar: deixar só o total e escrever isso num
  comentário.
- Tudo protegido por `#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS`; sem a opção, imprime "medida desligada".

**Janelas:** guardar o total "desde zerar" e "desde que entrou no repouso" (o `marcar_repouso(true)`
fotografa os contadores). `% de sono leve = tempo dormindo / tempo decorrido` na janela.

**mA médio:** soma e contagem de amostras (e mínimo/máximo) nas mesmas duas janelas. Achar onde o
sistema já chama `tab5_power_medir()` uma vez por segundo e anotar o `mA` dali (uma linha). Não
fazer leitura nova do INA226.

**Toque → luz:** em `kernel/core.cpp` `repouso_acordar()` (≈ linha 913), pegar `esp_timer_get_time()`
na primeira linha e, no ponto onde a luz é acesa depois do `tab5_power_retomar()`, chamar
`tab5_energia_anotar_toque_luz(agora - inicio)`. Guardar último, mínimo, máximo e média.

**Impressão** (`tab5_energia_imprimir`), exemplo:
```
modo: REPOUSO ha 312 s (sono leve ligado)
sono leve (repouso atual): 287,4 s de 312 s = 92 %; 1840 sonos; maior 1,2 s
  acordares: gpio 12, timer 1790, uart 0, outros 38
sono leve (desde zerar):   ...
corrente (repouso atual): media -21,8 mA (min -19,9 / max -64,0) em 312 amostras
corrente (desde zerar):   ...
toque->luz: ultimo 182 ms, min 170, max 240, media 190 (n=7)
```

## 2. Ligações (uma linha cada)

- `tab5_energia_medidas_iniciar()` no `app_main`, depois do `esp_pm_configure` inicial (achar onde).
- `tab5_energia_marcar_repouso(true)` no fim de `repouso_entrar()` e `(false)` quando o acordar dá
  certo em `repouso_acordar()` (core.cpp).
- `CONFIG_PM_LIGHT_SLEEP_CALLBACKS=y` em `sdkconfig.defaults`, com comentário, perto do
  `# CONFIG_PM_PROFILING=y` (≈ linha 159). Conferir se alguma variante tem `sdkconfig.defaults.*`
  própria que sobrescreva PM (listar `sdkconfig.defaults*`) e pôr lá também se preciso.
- Novo `.cpp` no `CMakeLists.txt` de `main` se a lista de fontes for explícita (conferir).

## 3. Console (`main/console/console_sistema.cpp`, `c_energia` ≈ linha 684)

- **`energia quem`** (já existe e lista os recursos): ANTES dos recursos, imprimir
  - modo e há quanto tempo: `tab5_power_em_repouso()`, `tab5_power_sono_leve_ligado()`,
    `tab5_energia_desde_transicao_ms()`;
  - bits de `sistema_economia_seguros()` com nome de cada bit (os `ECONOMIA_SEGURA_*` existentes) e
    os bits de `s_acordado` (`kernel/core_energia.cpp:21`) com o nome dos `SISTEMA_ACORDADO_*`.
    Se não houver leitura pública de `s_acordado`, criar `uint32_t sistema_acordado_bits(void)` só de
    leitura no mesmo arquivo/cabeçalho de `sistema_economia_seguros`.
  - DEPOIS dos recursos: `esp_pm_dump_locks(stdout)` dentro de `#if CONFIG_PM_ENABLE` (o
    `tab5_power_travas()` já faz isso; pode reaproveitar).
- **`energia medidas [zerar]`**: chama `tab5_energia_imprimir()` / `tab5_energia_zerar()`.
- Atualizar o texto de uso (`mostrar_uso("energia")`, achar onde ficam os textos) com `medidas`.

## 4. Pronto quando

- Arquivos acima editados; nada mais mudou de comportamento.
- `testes/checar_i2c.sh` continua passando (rodar: `bash testes/checar_i2c.sh`).
- NÃO compilar no Mac, NÃO commitar. Devolver: lista de arquivos tocados, a assinatura dos callbacks
  achada no IDF, se o motivo do acordar ficou ou não (e por quê), e qualquer dúvida.
