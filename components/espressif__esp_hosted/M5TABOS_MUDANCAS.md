# Mudancas do M5tabOS no esp_hosted

Origem: registro de componentes da Espressif, espressif/esp_hosted 3.1.0
(copia da 3.0.10 migrada para a 3.1.0; as mudancas 1 a 6 foram refeitas em cima dela). Copia sem tests/, docs/ e
examples/ (ficou so examples/common_components, que o CMake usa com o BT ligado).

## Mudanca 1: impasse no deinit

`host/mcu/eh_host_mcu_transport/src/eh_host_bus_sdio.c`, funcao `sdio_write_task`
(~linha 1114): o laco de partida

    while (!sdio_start_write_thread) delay(10);

passou a

    while (!sdio_start_write_thread && s_running) delay(10);
    if (!s_running) return;

Por que: a bandeira `sdio_start_write_thread` so liga com o evento INIT do C6.
Se o connect falha e o INIT nunca chega, o laco nao olhava `s_running`; o
`esp_hosted_deinit` zera `s_running` e espera a tarefa sair
(`eh_sdio_thread_join`, sem prazo) - e ficava preso para sempre, com a trava do
controlador SDMMC na mao (core dump: Task WDT na tarefa `ui`, 25/11/2026).

## Mudanca 2: vazamento de 512 B por tentativa

`port/os/idf/src/eh_host_port_sdio.c`, funcao `eh_host_port_sdio_card_init`:
libera `context->card->host.dma_aligned_buffer` antes do `sdmmc_card_init` e
tambem no rotulo `fail:`. Em `eh_host_port_sdio_init`, o card passou de
`malloc` para `calloc`: sem isso o campo vinha com lixo e o free travava o boot.

Por que: no P4 a flag SDMMC_HOST_FLAG_ALLOC_ALIGNED_BUF faz o IDF reservar 512 B
de RAM interna (DMA) a cada `sdmmc_card_init` (sdmmc_init.c: memset do card e
depois sdmmc_allocate_aligned_buf). Quando falha, ninguem libera, e a proxima
tentativa perde o ponteiro. Um religar falho faz ~28 tentativas: ~14 KB de RAM
interna perdidos por ciclo (medido com `mem marca`/`mem delta`, 25/11/2026).

## Mudanca 3: rx_buf sem espera eterna no deinit

`host/mcu/eh_host_mcu_transport/src/eh_host_bus_sdio.c`, funcao
`sdio_push_pkt_to_queue`: o `queue_send` com WAIT_FOREVER virou tentativas de
100 ms que desistem (liberando o pacote) quando `s_running` zera.

Por que: no deinit a `sdio_process_rx` (quem esvazia `from_slave_queue`) sai
antes da `sdio_rx_buf`. Com a fila cheia (rajada de broadcast na hora do
dormir), a rx_buf ficava presa no envio e o join dela nunca voltava: o
`esp_hosted_deinit` nao retornava e a trava do sono do C6 ficava presa para
sempre (achado da revisao de 26/11/2026).

## Mudanca 4: a tarefa de leitura para sozinha (sem cancel a forca)

`host/mcu/eh_host_mcu_transport/src/eh_host_bus_sdio.c` e o port
(`port/os/include/eh_host_port_sdio.h`, `port/os/idf/src/eh_host_port_sdio.c`):

- `sdio_read_task` espera a interrupcao do C6 com prazo de 100 ms
  (`EH_SDIO_RX_WAIT_MS`) em vez de "para sempre"; o prazo do
  `eh_host_port_sdio_wait_slave_intr` passou a ser em milissegundos.
- Marca `s_descendo`: ligada no aviso de dormir (`bus_inform_slave_host_power_save_start`,
  que agora envia COM a trava do barramento) e no comeco do `eh_host_bus_deinit`;
  zerada no init e no aviso de acordar (`..._power_save_stop`, tambem com a trava). Com ela ligada, a leitura nao toca mais no barramento (conferida
  antes da espera e de novo com a trava do barramento na mao).
- `bus_deinit_internal`: `eh_sdio_thread_join` no lugar do `eh_host_port_task_cancel`.
- `eh_host_mcu_transport_stop_rx()` (nova, pública; `eh_host_bus_stop_rx` no SDIO):
  liga a marca sem desmontar, para quem vai zerar o controlador SDMMC antes do
  deinit (desmontagem de um enlace que falhou, no M5tabOS).
- O `ESP_OPEN_DATA_PATH` da leitura sai com a trava do barramento e só sem a marca.

Por que: o deinit matava a sdio_read onde ela estivesse - no meio de uma troca de
listas (panic, 13/11/2026) ou depois de ela ja ter saido sozinha (TCB liberado
duas vezes, 24/11/2026). O M5tabOS remendava com dois desvios de link
(wait_slave_intr e task_cancel) e um "estacionar a leitora" antes de cada deinit;
tudo isso saiu (ADR-001, passo 1). Custo: com o enlace de pe, a leitura acorda a
cada 100 ms sem interrupcao.

## Mudanca 5: falha esperada na descida nao e pane; escrita respeita a marca

`host/mcu/eh_host_mcu_transport/src/eh_host_bus_sdio.c`:

- `sdio_transport_failed()`: uma porta so para "o transporte falhou" (as 6
  ocorrencias de evento TRANSPORT_FAILURE + `eh_host_port_restart_host`). Com
  `s_descendo` ligado ou `s_running` zerado, nao avisa nem reinicia.
- Escrita (agregada e streaming): com `s_descendo`, descarta sem tocar no
  barramento (conferido com a trava do barramento na mao).

Por que: depois do aviso de dormir o C6 desmonta o escravo dele, e qualquer
leitura/escrita nessa janela falha; o esp_hosted tratava como transporte morto
e reiniciava o aparelho (loop de 37 reinicios, 13/11/2026). O M5tabOS desviava
o `eh_host_port_restart_host` por fora, olhando uma bandeira propria; saiu
(ADR-001, passo 2).

## Mudanca 6: a tarefa de auto-init e esperavel

- `host/mcu/eh_host_mcu_transport/src/eh_host_mcu_transport_init.c`: a tarefa
  "eh_auto_init" (nasce com o INIT do C6) passou de DETACHED para joinavel.
  Funcoes novas, publicas (`eh_host_mcu_transport.h`):
  `eh_host_mcu_transport_auto_init_join()` (espera e libera),
  `_auto_init_wait(ms)` (espera a desta subida comecar e acabar),
  `_auto_init_busy()` (rodando agora) e `_in_auto_init()` (quem chama e ela).
  O deinit do transporte tambem faz o join (se alguem descer sem o eh_host_deinit).
  A criacao da tarefa e decidida com `s_mtx`: o deinit fecha uma "porta"
  (`s_auto_init_fechado`, aberta no comeco do init, antes do bus_init) para um
  INIT atrasado nao criar tarefa sem dono, e so zera started/done DEPOIS do join;
  na criacao, done=0 vem antes de started=1 (quem espera nao le 1/1 velho).
- `host/eh_host_core/src/eh_host_core.c` (`eh_host_deinit`): join da auto-init
  ANTES de `eh_host_auto_deinit_features`.
- Port: `eh_host_port_task_self()` (`port/os/include/eh_host_port_task.h`,
  `port/os/idf/src/eh_host_port_task.c`).

Por que: solta, ninguem esperava por ela - o deinit desmontava features que ela
ainda usava, e o religar fazia o primeiro RPC com a feature wifi subindo. O
M5tabOS contava por fora com um desvio de link de `eh_host_auto_init_features`;
saiu (ADR-001, passo 3).

## Mudanca 7: a FSM da estacao guarda o estado entre um enlace e outro

`host/features/eh_host_feat_wifi/src/eh_host_sta_fsm.c` e o header publico
`include/eh_host_wifi.h`:

- `eh_host_wifi_keep_app_state(bool on)`: com `on`, `eh_host_sta_fsm_deinit()`
  retorna sem despachar HOSTED_DOWN e sem zerar o estado. O `eh_host_sta_fsm_init()`
  seguinte ja retorna cedo (a FSM continua criada), entao o estado do app segue
  valendo.
- `eh_host_wifi_drop_app_state()`: roda o caminho HOSTED_DOWN normal (posta ao app
  STA_DISCONNECTED/STA_STOP como a FSM faz) e zera o estado, mesmo com keep ligado.
  Usa a mesma trava (`s_sta.mtx`) da FSM.
- `eh_host_wifi_check_cp_link()` passou a ser declarada no header publico (ja
  existia, so no priv): o M5tabOS a chama ao acordar; se o C6 perdeu a rede, a FSM
  posta STA_DISCONNECTED ao app.

Por que: o modelo de sono do M5tabOS faz esp_hosted_deinit ao dormir com o C6
ainda associado ao roteador, e sobe sem reset ao acordar. O app nao refaz
esp_wifi_init/start a cada acordada; antes o M5tabOS reconstruia esse estado por
fora (admit_rx, rearmar_app, entregar_queda e um wrap de esp_event_post), tudo
isso saiu.

## Mudanca 8: a tarefa de leitura sai limpa quando o deinit chega

`host/mcu/eh_host_mcu_transport/src/eh_host_bus_sdio.c`, `sdio_read_task`: os dois
`if (!s_running) { while (1) delay(1000); }` novos da 3.1.0 (espera do prealloc
pendente do modo streaming e caminho RX_STAGING_SLOTS==1) viraram `break;`; e a
falha do prealloc passa por `sdio_transport_failed()` (mudanca 5).

Por que: a 3.1.0 esperava o cancel a forca do deinit. Com o nosso join (mudanca 4)
a tarefa dormindo para sempre travava o deinit para sempre.

## Mudanca 9: sem pre-reserva dos slots de RX (volta ao crescimento sob demanda)

`host/mcu/eh_host_mcu_transport/src/eh_host_bus_sdio.c`, funcao
`eh_host_bus_sdio_set_rx_staging_target`: retorna sem marcar a pre-reserva.

Por que: a 3.1.0 reserva, a cada INIT do C6, os slots de RX no tamanho maximo
do agregado SW_AGGR (2 x 15872 B). No M5tabOS o C6 dorme e acorda a cada ~10 s
e cada acordada e um init novo: ~60 KB de RAM interna sumiam 1 s depois de cada
acordada, o monitor ia a "critico" (maior bloco 15 KB). Medido em 04/12/2026
com `log eh_sdio info`: "preallocated 2 SDIO RX staging slot(s), 15872 bytes
each" a cada acordada. Sem alvo, os slots crescem ate o tamanho realmente lido,
como na 3.0.10.

## Mudanca 10: rastreio do bring-up (so medicao)

Para provar por que, as vezes, o C6 acorda e nao manda o INIT (suspeita: trava `s_sdio_tx_mtx`
orfa depois do `vTaskDelete(send_task)` no `sdio_deinit`). Nao muda comportamento. Spec em
`docs/C6-RASTREIO-spec.md`; numeros espelhados em `compartilhado/tab5_c6.h` (C6_RAST_*).

C6: `coprocessor/eh_cp_transport/src/eh_cp_transport_sdio.c`: estado `s_rast` gravado nos
registradores W8-W9 (`sdio_slave_write_reg`, pos 32-39); marcas em `sdio_init`, `sdio_deinit`
(conta trava orfa), `event_cb` (ESP_RESET) e `generate_startup_event` (o `sdio_tx_locked` do INIT
aberto em etapas, mesma logica). `coprocessor/eh_cp_core/src/eh_cp_core.c`: marcas no
`event_handler` e na `host_reset_task`. Precisa de `INCLUDE_xSemaphoreGetMutexHolder` no C6.

P4: `host/mcu/eh_host_mcu_transport/src/eh_host_bus_sdio.c` (`eh_host_bus_ler_rastreio`, um CMD52
por byte, 0x9C..0xA3), `eh_host_mcu_transport_priv.h`, `eh_host_mcu_transport_init.c` e
`include/eh_host_mcu_transport.h` (`eh_host_mcu_transport_ler_rastreio`, fora do SDIO: -ENOSYS).

Sai quando a causa for achada e consertada.

## Mudanca 11: trava do envio recriada a cada desmontagem (C6)

`coprocessor/eh_cp_transport/src/eh_cp_transport_sdio.c`, fim do `sdio_deinit`: o
`vSemaphoreDelete(s_sdio_tx_mtx)` que so existia no modo STREAM vale em todo modo (o
`sdio_init` cria outra). O `vTaskDelete(send_task)` pegava o send_task dentro de
`sdio_slave_transmit` com a trava na mao; o FreeRTOS nao solta mutex de tarefa apagada e
o INIT do proximo acordar esperava para sempre (P4: "bring-up timed out", reset pelo
pino). Provado pela mudanca 10 em 09/12/2026 (2 falhas reais: passo=8, orfas=1).
`generate_startup_event` guarda a trava numa variavel local (take e give na mesma).
Revisado pelo consultor-opus. Conserto completo, se aparecer outra trava orfa (ex. a do
stdout): o send_task sair sozinho do laco em vez do vTaskDelete.

## Ao atualizar o esp_hosted

Rever: copiar a versao nova, reaplicar as mudancas acima (marcada "M5tabOS") e ver
se a Espressif ja corrigiu. As mudancas 1 a 6 nao foram corrigidas pela Espressif
na 3.1.0. Manter a versao igual a do firmware do C6.
