# ADR-002: Gerente do controlador SDMMC (cartão SD + enlace do C6)

**Status:** Aceito em 01/12/2026, em 2 fases (pedido do usuário)
**Data:** 01/12/2026
**Decisores:** usuário (dono do projeto); análise do consultor-opus, mapa do agente search (CONTA 1)

## Contexto

O P4 tem **um** controlador SDMMC com dois slots: slot 0 = cartão SD (`main/hal/tab5_sd.cpp`),
slot 1 = enlace SDIO com o ESP32-C6 (esp_hosted, `eh_host_port_sdio.c`, dono `tab5_c6_enlace.cpp`).
Sintomas relatados: o SD às vezes fica lento, às vezes para; o pendrive no USB-A às vezes não é
reconhecido.

O que o código mostra:
- **Trava grande `s_controlador`** (`tab5_sd.cpp:83`): pega montar/desmontar do SD, o acesso cru,
  os setores (`tab5_marcos.cpp:81-106`) e a subida do C6 inteira (`tab5_c6_enlace.cpp:332-346`,
  do `esp_hosted_init` ao fim do `connect_to_slave`). Posse medida até 1863 ms; num "bring-up timed
  out" passa de 5 s (≈10 s com a nova tentativa). Com o sono automático o C6 sobe a cada 10-15 s:
  o cartão espera atrás. O "fila do alto-falante secou (331 ms)" de 28/11 tem essa cara.
- **Seis travas espalhadas** (`s_controlador`, `s_transacao`, `s_mutex`, `s_cru_mutex`,
  `sdio_bus_lock`, wraps em 3 arquivos) — o ADR-001 passo 7 ficou aberto por isso.
- **20 MHz para sempre** (`tab5_sd.cpp:362-374`): um timeout passageiro em 40 MHz faz o cartão
  remontar em 20 MHz até o reboot.
- **Falha passageira vira "sem cartão"** (`tab5_sd.cpp:491-501`): espera crescente de 2-10 s.
- **Monta/desmonta a cada 10 s ocioso** (`SD_OCIOSO_US`, `tab5_sd.cpp:140`): cache frio, LDO, card_init.
- **Resets preventivos** do controlador a cada subida/descida do C6 (`tab5_c6_enlace.cpp:279/333/392`),
  ~150 por 30 min, mesmo sem nada preso; cada um zera FIFO/DMA que o cartão também usa.

**Fato decisivo (conferido no IDF 5.5.5, `esp_driver_sdmmc/src/sdmmc_host.c:428-431, 953`):** o
driver já troca de slot **por comando** (`sdmmc_host_change_to_slot` repõe divisor, atraso e
timeout do slot). Só é perigoso o que não passa por `do_transaction`: `set_card_clk` (divisor
global), `init_slot`, `deinit_slot`, `deinit`. Basta serializar essas chamadas curtas na mesma
trava das transações — a trava de segundos não é necessária.

**USB-A:** usa OTG HS com PHY UTMI próprio (`tab5_usb.cpp:376`); o modo pendrive-para-PC usa OTG FS
(`tab5_pendrive.cpp:598`). **Não divide SDMMC nem PHY** — é outro problema (ver Decisão, parte U).

## Decisão

**B2 — gerente passivo do controlador no HAL**: `main/hal/tab5_sdmmc.hpp/.cpp`, dono único do
controlador. Sem tarefa nem fila: **uma trava curta, comando a comando**.

- Trava única (a `s_transacao` promovida; mutex recursivo, herança de prioridade).
- Entradas por `--wrap` (o IDF e o esp_hosted chamam direto): `sdmmc_host_do_transaction`,
  `init`, `init_slot`, `deinit_slot`, `deinit`, `set_card_clk`, `set_bus_width`, `set_bus_ddr_mode`,
  `set_cclk_always_on`, `set_input_delay`. Cada um segura a trava só durante a chamada (µs-ms).
- Contagem própria de slots (a do IDF é frágil: `init_slot` só soma se `active_slot_num != slot`,
  `sdmmc_host.c:837`; `deinit_slot` sempre subtrai) — recusa sequência que apagaria o host com o
  outro slot de pé.
- API: `tab5_sdmmc_recuperar(slot, motivo)` (único caminho de reset: zerar + DMA + cclk + CMD13/CMD12
  no slot 0); `tab5_sdmmc_ouvir(slot, cb)` (avisa o dono: SD remonta, C6 desce/sobe);
  `tab5_sdmmc_estado(slot)` (kHz real, largura); `tab5_sdmmc_estatisticas()` (por slot: comandos,
  bytes, maior espera e maior posse com nome da tarefa, erros por código, recuperações);
  `tab5_sdmmc_foto_texto()` (já existe).
- Prioridade SD x C6 sem fila: o mutex acorda primeiro a tarefa de maior prioridade; **teto de
  32 KB por transação no slot 0** limita a espera de qualquer lado a poucos ms.
- **Sai:** `s_controlador` e `tab5_sd_controlador_travar/soltar`; a trava nos setores; resets
  preventivos fora do gerente; `controlador_zerar`/`reiniciar`/foto saem do `tab5_sd.cpp`.
- **Fica:** `s_mutex` e `s_cru_mutex` (são do cartão), `sdio_bus_lock` (protocolo do esp_hosted).
- **Ordem única de travas:** dono (`s_mutex` / `sdio_bus_lock`) → gerente. Nunca o contrário.

**Parte U (USB, separado, no dono dele):** bloquear o sono leve já na alimentação da porta/conexão
(hoje só em `aparelho_chegou`, `tab5_usb.cpp:162`, depois do reconhecimento); `CONFIG_FATFS_VOLUME_COUNT`
2 → 3/4; escolha do drive + register de SD e USB sob uma trava em `services/tab5_volumes`.

## Opções consideradas

### A: Manter as travas e consertar as pontas
| Dimensão | Avaliação |
|---|---|
| Complexidade | Baixa |
| Risco | Baixo agora, alto depois |
| Manutenção | Ruim: 6 travas, regra "quem trava o quê" na cabeça de cada um |

**Prós:** menor mudança. **Contras:** é remendo; foi o que deixou o passo 7 aberto.

### B1: Gerente ativo (tarefa + fila + arbitragem)
| Dimensão | Avaliação |
|---|---|
| Complexidade | Alta |
| Desempenho | Pior: troca de contexto em cada pacote SDIO |
| Risco | Alto (chamadas síncronas com DMA no contexto de quem chama) |

**Prós:** prioridade explícita. **Contras:** latência e risco para pouco ganho.

### B2: Gerente passivo no HAL (escolhida)
| Dimensão | Avaliação |
|---|---|
| Complexidade | Média |
| Desempenho | Melhor: espera do SD cai de ~1,9 s para ms |
| Manutenção | Boa: um dono, uma trava, uma recuperação |
| Risco | Médio, concentrado no passo 3 |

### C: "Gerente de armazenamento" juntando o USB
**Contras:** o USB não divide hardware com o SDMMC; acoplaria energia/PHY/FatFs independentes. O
que dividem de verdade é a tabela de drives do FatFs → cabe em `tab5_volumes` (parte U).

## Avaliação do gerente do C6 (ADR-001, estado final de 28/11)

Maduro, não precisa de redesenho (0 falhas em 1309 desmontagens; nenhum PRAZO/pânico/WDT em 33 min).
Sobram: (1) a posse longa do controlador — resolvida por este ADR; (2) "bring-up timed out" 1 em 699
num ACORDAR por G14 2,9 s depois do DORMIR — sem intervalo mínimo DORMIR→ACORDAR; medir antes
(intervalo e nível do G14 em cada falha) e, se repetir, esperar o C6 "pronto" ou fazer a 2ª
tentativa já com reset de hardware; (3) perda de ping 26-52% é política do sono (vale os 32 mA),
fora deste ADR; (4) pilha do "c6enlace" com 2288 B mínimos (meta 2000) — não acrescentar log ali.

## Consequências

- Mais fácil: o SD deixa de esperar o C6 subir; um só lugar para recuperar o controlador; números
  por slot para diagnosticar.
- Mais difícil: os wraps do host exigem cuidado com a ordem das travas e com a contagem de slots.
- Revisitar: tamanho do teto por transação (vazão x latência); `SD_OCIOSO` pela medida de energia.

## Fases (decisão do usuário em 01/12: 2 fases em vez de 7 passos)

- **Fase 1 — gerente do SDMMC inteiro** — FEITA (bebf5eb..c01660b, pipeline 942, medida em 02/12; números no HISTORICO_CONTA1 entrada 22) (itens 0 a 4 abaixo): medir o "antes" com o firmware atual;
  implementar em commits separados (mover; serializar o host; tirar a trava grande + teto;
  recuperação honesta), testados juntos no fim com a bateria padrão. Se algo quebrar, volta só o
  commit culpado.
- **Fase 2 — USB e ociosidade** (itens 5 e 6).

## Itens de ação (cada passo testável no aparelho; bateria padrão antes e depois:
`c6 laco 50` com Música tocando + leitura cronometrada de ~20 MB; maior espera slot 0/1;
"secou"; MB/s; recuperações; `c6 teste falhar` 4×)

0. [x] **Só medir:** espera e posse por tomada de `s_controlador`/`s_transacao` com nome da tarefa;
   montagens por hora e ms por montagem; `s_sd_khz` no `servicos`; log do usb_host em WARN.
1. [x] **Mover sem mudar:** `s_transacao`, wrap, zerar/reiniciar, CMD12 e foto → `hal/tab5_sdmmc.cpp`.
2. [x] **Serializar a configuração do host** (wraps de init/deinit/clk/largura/ddr/cclk/atraso) +
   contagem própria de slots. `s_controlador` ainda fica. Teste extra: `c6 laco 200`, 20× modo pendrive.
3. [x] **Tirar a trava grande** (fecha o ADR-001 passo 7) + teto de 32 KB no slot 0.
   Meta: maior espera do slot 0 em `c6 laco` < ~20 ms; nenhum "secou"; MB/s igual ou maior.
4. [x] **Recuperação centralizada e honesta:** `recuperar()` com ouvintes; resets preventivos só se
   "preso"; montagem que falha logo após recuperação ou com o C6 SUBINDO não arma a espera crescente
   nem cai para 20 MHz; 20 MHz só após 2 falhas seguidas com o cartão respondendo. Teste:
   `c6 teste falhar` 10×, cartão segue em 40 MHz.
5. [ ] **Ociosidade do SD:** `SD_OCIOSO` 30-60 s, decidido por `energia ensaio`.
6. [ ] **USB (parte U):** U1 medir 20+20 inserções com/sem sono leve; U2 sono leve bloqueado com a
   porta alimentada (decidir pelo custo em mA); U3 `FATFS_VOLUME_COUNT` e drive sob trava em `tab5_volumes`.

## Riscos

- Passo 3 é o delicado (dependência escondida da trava grande, ex.: card_init do C6 a 400 kHz
  intercalado com o SD). O IDF suporta, mas só o aparelho prova; um commit, volta fácil.
- Bloqueio mútuo se algum wrap pegar a trava do gerente fora da ordem dono → gerente.
- Reset por "preso" no slot 0 pode custar um pacote ao esp_hosted: o aviso ao dono cobre; nunca
  repetir comando.
- Escopo: nada aqui muda a política de sono do C6 nem a perda de ping.
