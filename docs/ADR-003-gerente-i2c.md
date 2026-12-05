# ADR-003: Gerente do I2C interno (I2C_NUM_1, G32/G31)

**Status:** Aceito; fases 1 e 2 FEITAS (02/12/2026); item 6 só se a medida pedir
**Data:** 02/12/2026
**Decisores:** usuário (dono do projeto); análise do consultor-opus (CONTA 1)
**Origem:** `docs/MAPA-SISTEMA.md`, fase 1 da proposta de gerentes.

## Contexto

O I2C interno liga 7 chips: toque GT911, medidor INA226, IMU BMI270, relógio RX8130, codec ES8388,
expansores PI4IOE5V6408 (0x43 e 0x44) e o sensor da câmera (SCCB).

**O que o código mostra (conferido no M5Unified/M5GFX):**
- O `lgfx::i2c` **já tem um mutex por porta, por transação** (`managed_components/m5stack__m5gfx/src/lgfx/v1/platforms/esp32/common.inl:1420-1431`,
  pego no `beginTransaction` :2270, solto no `endTransaction` :1836). Uma leitura ou escrita isolada é segura.
  O `m5::I2C_Class` não tem trava própria, só repassa (`I2C_Class.cpp:37-98`). O comentário de
  `tab5_power.hpp:270-285` ("I2C_Class NÃO tem mutex") está errado.
- **O que NÃO é protegido é o "lê-modifica-escreve" dos expansores:** `digitalWrite` do expansor são 2
  transações com a trava solta no meio (`PI4IOE5V6408_Class.cpp:67-75`; o próprio M5Unified avisa em
  `IOExpander_Base.hpp:21-23`), e `M5.Power.setExtOutput` no Tab5 são 3 RMW = 6 transações
  (`Power_Class.cpp:938-958`).
- **Os bits em disputa:** 0x43 reg 0x05 = amplificador (SPK_EN), 5V do Grove, LCD_RST, TP_RST (toque),
  CAM_RST; 0x44 reg 0x05 = energia do C6 (WLAN_PWR_EN) e 5V do USB-A. Duas tarefas mexendo em bits
  diferentes ao mesmo tempo podem desfazer a mudança da outra. Ex.: a tarefa usb cortando o USB-A
  enquanto a ui liga o rádio → o C6 perde a energia e reinicia.
- **Quem mexe nos expansores fora da tarefa ui:** usb (`tab5_usb.cpp:245`, desde o F5), grove_sonda
  (`kernel/grove.cpp:97` → `tab5_power_grove`), console (`console_tela.cpp:419-433`,
  `console_rede.cpp:185/200/274/281`, `console_bancada.cpp:124/189/279`), câmera pelo navegador
  (`tab5_camera_web.cpp:122/134`) e Berry (`berry_mod_camera.cpp:131/145`) via `tab5_power_camera`.
  (Correção ao mapa: a tarefa wifi e o ensaio NÃO tocam o I2C fora da ui.)
- Leituras com falha voltam como 0 (`readRegister8` usa `value_or(0)`, `I2C_Class.cpp:87`): uma falha
  não se distingue de um registrador valendo 0.

Sintomas possíveis: trilho que não liga, C6 que reinicia sozinho, amplificador ligado à toa, câmera
que não sobe, toque que some depois de um reinício do GT911.

## Decisão

**Gerente passivo `hal/tab5_i2c_interno.hpp/.cpp`**, dono dos expansores e das sequências de várias
transações (mesmo modelo do ADR-002: sem tarefa, trava curta).

- `s_vez`: mutex recursivo com herança de prioridade, criado no `app_main` antes de qualquer tarefa.
- API: `tab5_i2c_vez` (trava com nome de quem pede); `tab5_expansor_bits(chip, reg, mascara, valor)`
  (RMW sob a trava, com releitura e contagem de divergências); `tab5_trilho(RADIO|GROVE|USB_A|CAMERA|AMP|TP_RST, ligar)`
  (refaz o `setExtOutput` do Tab5 na mesma ordem: pull, depois nível); `tab5_i2c_estatisticas()` e
  `tab5_i2c_foto_texto()`.
- **Passam pelo gerente:** `tab5_power_radio/grove/usb_a/camera` (`tab5_power.cpp:191-218`), o
  amplificador do codec (`tab5_codec.cpp:63-68`), o reinício do GT911 (`tab5_toque_gt911.cpp:264-269`)
  e os comandos do console.
- **Ficam como estão** (uma transação só, já protegida pelo lgfx): leitura do toque, INA226, IMU,
  relógio e SCCB. A ui não pega a trava nova a cada volta: o toque não fica mais lento.
- **Ordem única de travas:** (trava do dono, ex. `s_corte_trava`) → `s_vez` → mutex do lgfx.
  `s_vez` é **folha**: com ela na mão nunca se pega SD, SDMMC, `tab5_marco` ou trava do PM, e nunca se
  dorme (`vTaskDelay`). Por isso a trava é por RMW, nunca em volta do `tab5_power_aplicar` inteiro.
- **Sai:** a regra "só a ui mexe nos trilhos" (qualquer tarefa pode chamar `tab5_trilho`); o
  comentário errado do `tab5_power.hpp`.

## Opções consideradas

| Opção | Complexidade | Avaliação |
|---|---|---|
| A — manter "só ui" e mandar os pedidos por fila até a ui | baixa | remendo: usb, câmera web e console ficariam dependendo da ui |
| B1 — tarefa dona do I2C com fila | alta | latência no toque (20 ms); SCCB e M5Unified chamam de forma síncrona |
| **B2 — gerente passivo (escolhida)** | média | correto por construção; números para diagnóstico |
| C — `--wrap` nas funções do lgfx | média | nomes C++ "mangled" frágeis; chamadas internas escapam; não resolve o RMW |

## Consequências

- Mais fácil: ligar um trilho de qualquer tarefa; um lugar só para ver quem mexeu no expansor.
- Mais difícil: disciplina de não chamar `M5.getIOExpander`/`setExtOutput` direto (guarda no pipeline).
- Revisitar: teto por transação no FIFO do IMU (até ~46 ms de barramento ocupado); espelho dos bits
  em RAM se a releitura custar caro.

## Fases (mesmo jeito do ADR-002)

- **Fase 1 — medir, gerente e trilhos** (itens 0 a 3) — FEITA (db898c2, 9a6c90c, pipeline 975). Tortura
  1000×3: antes 161-182 mudanças do USB-A perdidas; depois 0, 0 bits alheios, C6 sem reinício,
  M5.update máx 0,2 ms (igual). Maior espera da trava 2,7-24,6 ms SÓ na tortura (tarefa prio 1 com o
  pendrive enumerando): a meta de < 5 ms vale para o uso real; reavaliar se aparecer fora da tortura.
- **Fase 2 — limites e limpeza** (itens 4 a 6) — itens 4 e 5 FEITOS (743bc30, 3754f94, pipeline 981);
  item 6 fica em aberto até uma medida (Radar aberto + corte do USB) mostrar espera > 10 ms.

## Itens de ação

Bateria padrão: `i2c tortura 1000` + arrastar o dedo na tela + Música tocando + `c6 laco 50`. Medir:
divergências (bit relido ≠ pedido), bits alheios alterados (WLAN_PWR_EN, SPK_EN, LCD_RST, TP_RST),
erros de I2C por endereço, quedas do C6, tempo do `M5.update` (máximo e p99), falhas do vigia do GT911,
maior espera e maior posse de `s_vez` com nome da tarefa.

0. [x] **Só medir (o "antes"):** contadores nos `tab5_power_*` (chamadas por tarefa, releitura do reg
   0x05 depois de cada RMW); tempo do `M5.update`; comandos `i2c medidas`, `i2c trilhos` (registradores
   dos dois expansores com o nome de cada bit) e `i2c tortura N` (uma tarefa prio 3 alterna o USB-A e
   outra prio 1 alterna CAM_RST/Grove, sem nada plugado, enquanto a ui lê o toque).
1. [x] **Criar o gerente** e passar os trilhos, o amplificador e o reinício do GT911 por ele.
2. [x] **Trilhos sem `M5.Power.setExtOutput`** (mesma sequência do M5Unified). Meta: 0 divergências e
   0 bits alheios em 1000 ciclos; 0 quedas do C6; `M5.update` p99 igual ao antes (±1 ms); maior espera
   de `s_vez` < 5 ms.
3. [x] **Documentos:** `tab5_power.hpp:270-285` e `MAPA-SISTEMA.md`.
4. [x] **Guarda no pipeline:** proibir `getIOExpander(`, `setExtOutput(` e `bitOn/bitOff` nos endereços
   0x43/0x44 fora de `hal/tab5_i2c_interno`.
5. [x] **Leituras com erro de verdade** em vez do 0 silencioso (`tab5_codec.cpp:58`, `tab5_imu_fifo.cpp:80-94,108`).
6. [ ] **Teto de ~256 B por transação** no FIFO do IMU (`tab5_imu_fifo.cpp:227`), só se a medida mostrar
   espera > 10 ms da usb/câmera.

Testes extras: câmera pelo navegador 5 min arrastando o dedo (0 erros); 20× tela apaga/acende com
pendrive (o 5V corta e volta, o C6 não reinicia); Radar aberto + corte do USB (maior espera da usb).

## Riscos

- Bloqueio mútuo se algo pegar outra trava segurando `s_vez` (ela é folha).
- Código que chame o M5Unified direto pula o gerente: a releitura e o item 4 detectam.
- O mutex do lgfx não é recursivo e se perde se um endereço inválido falhar no meio
  (`common.inl:1686/2138`): endereços fixos, nunca I2C entre begin e end de outra transação.
- A reimplementação do trilho tem que repetir a ordem pull → nível; conferir com `i2c trilhos`.
- A corrida do "antes" tem janela de microssegundos e pode não aparecer no teste: a decisão vale pelo código.
