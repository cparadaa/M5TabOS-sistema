# ADR-003 fase 1 — especificação (CONTA 1, 02/12/2026)

Ler antes: `docs/ADR-003-gerente-i2c.md`. Fase 1 = itens 0 a 3, um commit por item.
Item 0 vai sozinho ao aparelho primeiro (mede o "antes"); 1-3 depois, testados juntos.

## Item 0 — só medir (nada muda de comportamento)

Módulo novo `main/hal/tab5_i2c_interno.hpp/.cpp` (comentado em português, estilo do `tab5_sdmmc`):

1. **Constantes dos expansores** (endereços 0x43 = "IOE0", 0x44 = "IOE1"; registrador de saída 0x05;
   e os nomes dos bits: 0x43: bit1 SPK_EN (amplificador), bit2 GROVE_5V, bit4 LCD_RST, bit5 TP_RST,
   bit6 CAM_RST; 0x44: bit0 WLAN_PWR_EN, bit3 USB_5V). Conferir no M5Unified
   (`Power_Class.cpp:938-958`, `PI4IOE5V6408_Class`) e em `tab5_power.cpp:71-72`; corrigir se diferir.
2. **Medidas** (struct `tab5_i2c_medidas_t`, contadores atômicos ou sob portMUX):
   - por trilho (RADIO, GROVE, USB_A, CAMERA): chamadas, e quantas vieram de fora da tarefa "ui"
     (nome da última tarefa de fora);
   - `divergencias`: depois de cada mudança de trilho, reler o reg 0x05 do expansor e comparar o bit
     pedido; se diferente, somar e guardar o último (trilho, tarefa);
   - `leituras_falhas`: releituras que falharam (usar a API que devolve erro de verdade:
     `M5.In_I2C.readRegister(addr, reg, &v, 1, 400000)` devolvendo bool, ou equivalente — NÃO o
     `readRegister8` que devolve 0 em falha);
   - tempo do `M5.update()` na tarefa ui (`main/kernel/core.cpp:1649`): último, maior e um p99
     aproximado (histograma de 1 ms em 0..63 ms basta).
   Funções: `tab5_i2c_anotar_trilho(trilho, pedido)` (conta + relê + compara),
   `tab5_i2c_anotar_update_us(us)`, `tab5_i2c_medidas(out)`, `tab5_i2c_medidas_zerar()`.
3. **Ganchos (só medir):** em `tab5_power_radio/grove/usb_a/camera` (`main/hal/tab5_power.cpp:191-218`)
   chamar `tab5_i2c_anotar_trilho(...)` DEPOIS da escrita atual. Em `core.cpp:1649` medir o
   `M5.update()` com `esp_timer_get_time()`.
4. **Console** (no arquivo de console onde já ficam os comandos de hardware, ex.
   `main/console/console_bancada.cpp` ou `console_sistema.cpp`, e a linha de uso no console.cpp):
   - `i2c medidas [zerar]` — imprime tudo acima.
   - `i2c trilhos` — lê os regs 0x03, 0x05, 0x07, 0x0B, 0x0D, 0x0F dos dois expansores e mostra em
     hexa + os bits nomeados do 0x05 (ligado/desligado).
   - `i2c tortura N` — teste de corrida, sem nada plugado no USB-A:
     - tarefa A (prio 3): N vezes alterna o USB-A (`tab5_power_usb_a(true/false)`), relê o 0x44 reg
       0x05 e confere o bit3 = pedido;
     - tarefa B (prio 1): N vezes reescreve o rádio com o valor ATUAL (`tab5_power_radio(<estado atual>)`
       — NUNCA desligar o C6) e alterna CAM_RST (`tab5_power_camera`) só se a câmera não estiver em uso
       (`tab5_camera` parada; senão pula a câmera);
     - no fim: devolve o USB-A ao estado de antes (ligado se `ajustes_usb_a()` e não cortado), conta
       divergências e bits alheios (WLAN_PWR_EN apagado, SPK_EN/LCD_RST/TP_RST mudados vs. a foto do
       começo) e imprime. As duas tarefas pelo `pool_criar` ou `xTaskCreate` com pilha 4096 e se
       apagam no fim; o comando espera as duas (prazo 60 s).
     - Se WLAN_PWR_EN for encontrado desligado no meio, religar na hora (`tab5_power_radio(true)`) e
       contar como "bit alheio" (o teste não pode deixar o C6 sem energia).
5. Nada de log por evento (só contadores). Pilha da ui: o gancho é barato.

Pronto quando: os arquivos existem, compilam na cabeça (o servidor compila), o `git diff --stat`
mostra só hal/tab5_i2c_interno.*, tab5_power.cpp, core.cpp, CMakeLists (se precisar listar o .cpp)
e o console. Sem commit.

## Itens 1 e 2 — o gerente e os trilhos (um commit)

Decisão de implementação (mais simples e mais segura que reescrever os registradores): o gerente
**serializa as MESMAS chamadas do M5Unified** sob uma trava única. A sequência do `setExtOutput`
(pull, depois nível, `Power_Class.cpp:938-958`) continua sendo a do M5Unified, só que atômica.

Em `main/hal/tab5_i2c_interno.hpp/.cpp`:
1. `s_vez`: `xSemaphoreCreateRecursiveMutex()`, criado em `tab5_i2c_iniciar()`, chamado no começo do
   `app_main` (main.cpp), antes de qualquer tarefa e antes do `tab5_power_config`.
   Se ainda não existir quando alguém pedir (não deveria), a função segue sem trava (como hoje).
2. `tab5_i2c_travar(const char* quem)` / `tab5_i2c_soltar()` e uma classe RAII `Tab5I2cVez`.
   Medidas novas: maior espera e maior posse da trava (µs) com nome da tarefa, quantas vezes foi pega.
   Mostrar no `i2c medidas`.
3. `tab5_expansor_bit(uint8_t addr, uint8_t bit, bool ligar)`: sob a trava, `M5.In_I2C.bitOn/bitOff(addr,
   0x05, 1<<bit, 400000)` (o reg de saída é o mesmo que o `digitalWrite` usa).
4. `tab5_trilho(tab5_trilho_t t, bool ligar)`: sob a trava:
   - RADIO: `M5.getIOExpander(1).digitalWrite(0, ligar)`
   - GROVE: `M5.Power.setExtOutput(ligar, m5::ext_PA)`
   - USB_A: `M5.Power.setExtOutput(ligar, m5::ext_USB)`
   - CAMERA: `M5.getIOExpander(0).digitalWrite(6, ligar)`
   e, ainda sob a trava, `tab5_i2c_anotar_trilho(t, ligar)` (a releitura agora não sofre corrida:
   divergência = defeito de verdade).
5. **Regra da trava folha:** com `s_vez` na mão, NADA de ESP_LOG (o log pode ir para o cartão), nada de
   `vTaskDelay`, nada de outra trava do projeto. Logs ficam depois de soltar.

Quem passa a usar:
- `tab5_power_radio/grove/usb_a/camera` (`tab5_power.cpp`): chamam `tab5_trilho` (os logs ficam onde
  estão, depois da chamada). `tab5_power_aplicar` linhas ~122-123 (`setExtOutput` direto) →
  `tab5_trilho(GROVE/USB_A, ...)`.
- `amplificador()` do codec (`tab5_codec.cpp:63-68`) → `tab5_expansor_bit(0x43, 1, ligar)`.
- `tab5_gt911_reiniciar` (`tab5_toque_gt911.cpp:264-269`): cada `expansor.digitalWrite(IOE0_TP_RST, x)`
  → `tab5_expansor_bit(0x43, 5, x)` (trava por escrita; os `vTaskDelay` ficam FORA da trava).
  Manter o `ok` do primeiro (a função nova devolve bool).
- `console_tela.cpp:430/433` (`setExtOutput` direto na piscada do Grove) → `tab5_trilho(GROVE, ...)`.
- A tortura do console continua usando `tab5_power_*` (agora passam pelo gerente).

Depois disto, `grep -rn "getIOExpander\|bitOn(\|bitOff(\|setExtOutput" main` só pode achar
`hal/tab5_i2c_interno.cpp` (e comentários).

## Item 3 — documentos (commit separado, CONTA 1)
`tab5_power.hpp:270-285` (o comentário "I2C_Class NÃO tem mutex" vira: o lgfx trava por transação;
os expansores só pelo `tab5_i2c_interno`), `MAPA-SISTEMA.md` (I2C interno passa a 🟡/🟢 depois do teste)
e o ADR-003 marcando a fase 1.

Resíduo conhecido (não é deste item): o M5GFX pode mexer no LCD_RST (0x43) por dentro ao montar a tela,
na tarefa ui, fora do gerente. A releitura das medidas mostra se isso causa divergência.
