# Mapa do sistema M5tabOS — quem conversa com quem e quem manda

Feito em 02/12/2026 (CONTA 1), a partir da leitura completa de `main/` (hal, services, kernel,
apps, console). Commit de referência: `ea97c07`. Os diagramas são Mermaid (o GitLab e o VS Code
desenham sozinhos). A página interativa (zoom, destaque ao passar o mouse) é
`docs/mapa/mapa-m5tabos.html` (atualizada em 04/12/2026). Ver também `docs/ARQUITETURA.md`, `docs/ADR-001*`, `docs/ADR-002*`.

**Legenda de gerência** (usada em todo o documento):
- 🟢 **gerente único**: um módulo é o dono; os outros pedem a ele.
- 🟡 **gerente parcial**: existe um dono, mas há quem passe por fora ou mais de um decide.
- 🔴 **sem gerente**: cada um mexe por conta própria (vale "por combinação", não por código).

---

## 1. As camadas

```mermaid
flowchart TB
  subgraph UI["Interface"]
    APPS["Apps em C (19)<br/>app_*"]
    BERRY["Apps Berry<br/>(cartão) + módulos berry_mod_*"]
    CONS["Console serial<br/>console/*"]
    WEB["Navegador<br/>tab5_web + páginas *_web"]
  end
  subgraph K["Kernel (main/kernel)"]
    CORE["core.cpp — tarefa 'ui' (prio 4, núcleo 1)<br/>laço, toque, teclado, REPOUSO"]
    ENER["core_energia + recursos.cpp<br/>perfil, 'não durma', tela acesa"]
    CAPPS["core_apps — abrir/fechar app,<br/>montar SD do app"]
    RAD["core_radios / grove.cpp<br/>Wi-Fi, BLE, Mesh, Grove"]
  end
  subgraph S["Serviços (main/services) — o motor"]
    SV["~60 serviços: música, webradio, vídeo, mesh, espnow,<br/>usb, pendrive, arquivos, volumes, lan, rede, ssh, web,<br/>bateria, cochilo do Wi-Fi, monitor, log, ajustes..."]
  end
  subgraph H["HAL (main/hal) — o hardware"]
    HV["~45 módulos: power, sd, sdmmc, c6_enlace, c6_sono, wifi, ble,<br/>tela, quadro, toque, teclado, codec, imu, rtc, câmera, gps, grove, usb_phy, fat"]
  end
  HW[("Hardware: P4 + C6 + periféricos")]
  APPS --> K & S
  APPS -. "11 apps pulam os serviços" .-> H
  BERRY --> S
  CONS --> S & H
  WEB --> S
  K --> S & H
  S --> H
  H --> HW
```

A regra do projeto é **app → serviço → HAL**. Hoje 11 apps falam direto com o HAL (seção 6).

---

## 2. Barramentos físicos e quem usa cada um

```mermaid
flowchart LR
  subgraph I2CI["🟢 I2C interno (I2C_NUM_1, G32/G31) — hal/tab5_i2c_interno, ADR-003 fase 1"]
    direction TB
    PWR["tab5_power<br/>INA226 + expansores 0x43/0x44<br/>(trilhos: Wi-Fi, USB-A, Grove, câmera, alto-falante)"]
    TOQ["tab5_toque_gt911"]
    COD["tab5_codec (ES8388)"]
    IMU["tab5_imu / imu_fifo (BMI270)"]
    RTC["tab5_rtc (RX8130)"]
    CAM["tab5_camera (SCCB via tab5_sccb)"]
  end
  subgraph SDMMC["🟢 SDMMC — gerente tab5_sdmmc (ADR-002)"]
    SD["slot 0: tab5_sd (cartão)"]
    C6["slot 1: tab5_c6_enlace (esp_hosted → C6)"]
  end
  subgraph USB["USB"]
    UA["🟡 USB-A host (OTG HS): services/tab5_usb"]
    UC["🟡 USB-C (OTG FS): tab5_pendrive / console<br/>PHY trocado por tab5_usb_phy"]
  end
  subgraph UART["🟢 UART Grove (UART_NUM_1, 53/54) — tab5_grove (tomar/soltar)"]
    GPS["tab5_gps"]
    MESH["mesh (C6L Meshtastic)"]
  end
  I2CE["🟢 I2C externo (I2C_NUM_0) — só tab5_teclado"]
  DSI["🟡 MIPI-DSI + DMA2D: tab5_tela / tab5_quadro / tab5_dma<br/>(desmonta/monta no repouso via tab5_power)"]
  I2S["🟡 I2S do alto-falante (M5.Speaker, pinos 26/27)<br/>dividem o pad com o PHY USB (tab5_usb_phy vigia)"]
```

Quem mexe nos expansores **de fora da tarefa "ui"** (conferido pelo consultor, ADR-003):
`services/tab5_usb` (tarefa "usb", desde o F5), `kernel/grove.cpp` (tarefa "grove_sonda"), o console,
a câmera pelo navegador (httpd/pool) e o Berry (`tab5_power_camera`). A câmera (SCCB) também fala de
fora da ui, mas uma transação por vez. O `lgfx::i2c` já tem um mutex por transação; o que fica sem
proteção é o **lê-modifica-escreve** dos expansores (2 a 6 transações): duas tarefas mexendo em bits
diferentes ao mesmo tempo podem **apagar a mudança da outra**. Ver `docs/ADR-003-gerente-i2c.md`.

---

## 3. Quem manda dormir (o mapa da energia)

Desde o ADR-004 fase 2 há **um gerente**: `kernel/energia`. Ele guarda o modo, os pedidos com dono e
prazo e avisa os ouvintes. O mecanismo (clock, sono leve, painel) continua em `hal/tab5_power`.

```mermaid
flowchart TB
  subgraph GER["GERENTE kernel/energia 🟢 (a política)"]
    MODO["modo de 4 estados (HAL tab5_modo.hpp)<br/>ACORDADO, ENTRANDO, REPOUSO, SAINDO<br/>+ transição guardada (de, para, quando, motivo)"]
    PED["pedidos com dono e prazo<br/>TELA_ACESA, SEM_SONO, RECEPTOR, REDE, CPU_MAX<br/>energia quem · por que não dormiu"]
    AV["avisos: VAI_DORMIR, DORMIU, VAI_ACORDAR, ACORDOU<br/>(só a ui avisa, na ordem da tabela)"]
  end
  subgraph OUV["OUVINTES (energia_ouvintes.cpp)"]
    O["usb · camera · app · c6_sono · wifi · cochilo · espnow"]
  end
  subgraph CASC["CASCAS (quem chama não mudou)"]
    K1["sistema_recurso (kernel/recursos) — serviços declaram"]
    K2["sistema_manter_acordado — app vira dono app:&lt;nome&gt;"]
    K3["sistema_economia_segurar"]
  end
  subgraph HALP["HAL hal/tab5_power 🟢 (o mecanismo)"]
    PM["esp_pm_configure e esp_pm_lock_*<br/>só aqui e em kernel/energia<br/>(guarda no pipeline: testes/checar_energia.sh)"]
  end
  subgraph PERF["PERFIL DO APP — tab5_power_aplicar 🟡"]
    PF["trilhos, rádio, Grove, USB-A, câmera, clock<br/>(em repouso fica pendente e vale ao acordar)"]
  end
  CASC --> PED
  PED --> PM
  MODO --> AV --> O
  PERF --> PM
```

**Quem pede "não durma":** serviços declaram o **recurso** (`sistema_recurso`): Arquivos (CARTAO),
bateria (ENERGIA_EXTERNA "cabo"), CSI/farejo/ESP-NOW (RADIO_ESCUTA), pendrive e h264 (TELA_ACESA),
rede/download (REDE+PROCESSAMENTO), USB-A e "USB-A porta" (USB_HOST), servidor web e LAN (REDE),
Música e Webrádio (SOM; a rádio também REDE), terminal (PROCESSAMENTO). Os apps usam
`sistema_manter_acordado`; o dono do pedido é `app:<nome>` e o sistema o solta ao fechar o app.
O cochilo do Wi-Fi e o console pedem com dono fixo ("cochilo Wi-Fi", "console").

**Quem mexe no PM:** só `hal/tab5_power` e `kernel/energia`, na tarefa ui; o pipeline recusa
`esp_pm_configure`/`esp_pm_lock_*` em outro lugar.

**Fontes de despertar:** só o INT do toque (GT911, G23) e o INT do teclado (G50), em `core.cpp`.
Nada mais acorda o P4 do sono leve: rede, pendrive ou C6 dependem de alguém segurar o sono.

**Repouso com aviso:** quem precisa saber que a tela vai apagar ou acordou é ouvinte do gerente
(usb, câmera, app, c6_sono, wifi, cochilo, espnow); o tempo de cada um é medido (`energia quem`).

---

## 4. Tabela de gerência por função

| Função | Dono hoje | Situação | Observação |
|---|---|---|---|
| Controlador SDMMC (SD + C6) | `hal/tab5_sdmmc` | 🟢 | ADR-002 fase 1 |
| Cartão SD | `hal/tab5_sd` (tarefa "cartao") | 🟡 | app Editor monta/desmonta direto; core_apps monta pelo app |
| Tabela de drives FatFs | `hal/tab5_fat` | 🟢 | ADR-002 fase 2 |
| Pendrive USB-A | `services/tab5_usb` (tarefa "usb") | 🟢 | F5: corte dos 5V na tarefa usb |
| USB-C (pendrive p/ PC, console) | `tab5_pendrive` + `tab5_usb_phy` | 🟡 | PHY trocado por 2 serviços (pendrive, bateria) |
| Enlace P4↔C6 | `hal/tab5_c6_enlace` (tarefa "c6enlace") | 🟢 | ADR-001 |
| Sono do C6 | `tab5_c6_sono` + `tab5_wifi_cochilo` | 🟡 | duas políticas decidem o mesmo rádio |
| Wi-Fi | `hal/tab5_wifi` (tarefa "wifi") | 🟡 | app Radar e Ajustes ligam/desligam direto |
| Bluetooth | `hal/tab5_ble` | 🟡 | apps Radar, Ajustes e Mesh varrem direto |
| ESP-NOW / farejo / CSI / rádio C6 | um serviço cada | 🟡 | 4 serviços registram mensagens do C6 sem coordenador |
| I2C interno (7 chips) | lgfx (por transação) + `hal/tab5_i2c_interno` (expansores) | 🟢 | ADR-003 fase 1: tortura 0 perdas (antes 17%) |
| Trilhos de energia (expansores) | `tab5_trilho` / `tab5_expansor_bit` | 🟢 | trava única (folha), ADR-003 |
| Sono do P4 / clock (PM) | `kernel/energia` (política) + `hal/tab5_power` (mecanismo) | 🟢 | ADR-004 fase 2; PM só nesses dois, com guarda no pipeline |
| Repouso da tela | `kernel/core.cpp` + avisos de `kernel/energia` | 🟢 | avisa todos os ouvintes (usb, câmera, app, c6_sono, wifi, cochilo, espnow) |
| Tela / painel DSI / quadro | `tab5_tela` + `tab5_quadro` + compositor | 🟢 | só a tarefa ui desenha |
| Toque | `tab5_toque_gt911` + `core_toque` | 🟢 | roda na tarefa ui |
| Teclado | `tab5_teclado` (I2C externo) | 🟢 | |
| Som (alto-falante, codec) | M5.Speaker + `tab5_codec` + `core_som` | 🟡 | música, webradio, vídeo, bip disputam; pinos 26/27 com o PHY USB |
| Câmera | `hal/tab5_camera` | 🔴 | sem serviço; app_camera e Berry chamam o HAL |
| IMU | `hal/tab5_imu` | 🔴 | sem serviço; apps IMU e Radar leem direto |
| GPS / Grove UART | `tab5_grove` (posse) + `tab5_gps` | 🟢 | apps Azimutal, Trilha, Mesh leem a posição direto do HAL |
| RTC / hora | `tab5_rtc` + `services/tab5_hora` | 🟢 | |
| Log do sistema | `services/tab5_log` (tarefa "cartao") | 🟢 | um arquivo por dia em partes de 1 MB, guarda 14 dias |
| Tarefas | `pool_tarefas` (6 vagas) + criações diretas | 🟡 | 32 criações diretas, 23 pelo pool, 13 timers |

---

## 5. Tarefas do sistema (resumo)

| Tarefa | Prio | Núcleo | Dono |
|---|---|---|---|
| ui | 4 | 1 | kernel (desenho, toque, I2C, repouso) |
| pendrive | máx-2 | 1 | tab5_pendrive |
| usb_msc, usb_lib | 5 | — | tab5_usb (pilha USB) |
| Música, webradio (fundos), decodificador | 5 | — | serviços de som |
| h264_pos, video MP4 | 4 | 1 / 0 | vídeo |
| c6enlace, c6sono, wifi, espnow, usb, ble, gps, mesh, mesh_ble, ssh, csi, farejo, httpd | 3 | — | rádio, rede, USB |
| cartao, trabalho, radio_rede/busca/clique | 2 | — | SD, trabalho, webradio |
| console, monitor, berry, capa, arquivos, sd_monta, grove_sonda, fundos de app | 1 | — | diversos |

Timers do esp_timer (13): ble_repete, sd_ocioso, sd_foto, grove, vigia_ui, ajustes_gravar,
fantasma, cam_web, pendrive_vigia, terminal, usb_porta, web, batida_wifi.

---

## 6. Apps que pulam os serviços (falam direto com o HAL)

| App | O que chama direto | Gravidade |
|---|---|---|
| Radar | imu_fifo, ble (varrer), wifi ligar/desligar | alta |
| Ajustes (app_config) | wifi (procurar, conectar), ble, grove, power (relógio do painel), sd | alta |
| Câmera | tab5_camera_* inteiro (não há serviço) | alta |
| IMU | tab5_imu_* (não há serviço) | média |
| Exemplo | sd, power, imu, gps, wifi — **é o modelo que se copia** | alta |
| Editor | monta/desmonta o SD | média |
| Energia | power histórico, sensores | baixa (só leitura) |
| ESP-NOW | wifi (estado do enlace) | baixa |
| Azimutal, Trilha | gps posição, grove, sd | baixa |
| Mesh | gps posição, ble | baixa |

---

## 7. Os problemas que o mapa explica

1. **I2C interno sem dono (🟢 resolvido, ADR-003 fase 1):** eram 7 chips sem trava única;
   agora `hal/tab5_i2c_interno` guarda os expansores. Antes: Toque, codec, IMU, energia e
   câmera podem se atropelar quando uma tarefa fora da "ui" mexe nos trilhos. Sintomas possíveis:
   toque que some, som que estala/emudece, trilho que não liga (bit perdido no expansor).
2. **Energia com cinco chefes (🟢 resolvido):** o gerente `kernel/energia` (ADR-004 fase 2) guarda os
   pedidos com dono; `energia quem` e "por que não dormiu" respondem quem segura o sono.
3. **Repouso não avisa (🟢 resolvido):** há os avisos VAI_DORMIR/DORMIU/VAI_ACORDAR/ACORDOU com ordem
   e tempo medido. O caso do USB-A religado no escuro foi o B1 da fase 1 (consertado).
4. **Rádio do C6 com vários mandantes:** Wi-Fi, BLE, ESP-NOW, farejo, CSI e rádio_c6 usam o enlace;
   o sono do C6 é decidido por duas políticas.
5. **Apps fora da regra:** 11 apps chamam o HAL; câmera e IMU nem têm serviço.
6. **Som:** quatro tocadores (música, webradio, vídeo, bip) e os pinos 26/27 divididos com o USB.

---

## 8. Proposta de estrutura de controle (para decidir — não implementado)

Um **gerente por recurso físico**, cada um com uma tarefa ou trava própria, e um **gerente de
energia** que é o único a decidir dormir/acordar:

```mermaid
flowchart TB
  APPS2["Apps / Berry / console / web"] --> SERV2["Serviços (motor)"]
  SERV2 --> GE["GERENTE DE ENERGIA (novo)<br/>único que decide repouso, sono leve, clock,<br/>trilhos; recebe pedidos 'preciso de X' com dono e prazo;<br/>avisa 'vou dormir/acordei' em ordem"]
  SERV2 --> GI2C["GERENTE I2C (novo)<br/>tarefa/trava única do I2C interno;<br/>expansores com espelho de bits"]
  SERV2 --> GSD["tab5_sdmmc 🟢"]
  SERV2 --> GC6["tab5_c6_enlace 🟢<br/>+ uma política de sono só"]
  SERV2 --> GSOM["GERENTE DE SOM (novo)<br/>um dono do alto-falante, fila de quem toca"]
  SERV2 --> GCAM["serviços câmera e IMU (novos)"]
  GE --> GI2C & GC6 & GSD
  GI2C --> CHIPS["power, toque, codec, imu, rtc, câmera"]
```

Ordem sugerida (cada fase testável sozinha, como o ADR-002):
1. **Gerente do I2C interno** (o maior risco hoje) — com espelho dos bits dos expansores.
2. **Gerente de energia**: junta recursos + travas do PM + perfil + repouso num só dono, com
   avisos "vou dormir / acordei" em ordem (substitui as 10 consultas soltas).
3. **Uma política de sono do C6** (junta c6_sono automático + cochilo do Wi-Fi).
4. **Som** com um dono.
5. **Serviços de câmera e IMU** e conserto dos 11 apps (começando pelo app Exemplo, que é o modelo).

Cada fase merece um ADR próprio (ADR-003 em diante) com o consultor, antes de mexer.
