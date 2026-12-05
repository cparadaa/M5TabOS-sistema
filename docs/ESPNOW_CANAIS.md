# ESP-NOW em todos os canais sem soltar o Wi-Fi de casa

Estudo de 2026-11-18. A prova de conceito passou (ver "Prova de conceito")
e o desenho foi aprovado e **implementado** (ver "Como ficou"). Falta medir
com um aparelho de verdade em outro canal.

## Resposta curta

**É viável, com limites.** O ESP-IDF 5.5 tem duas funções de ESP-NOW que saem
do canal do roteador por pouco tempo e voltam sozinhas, sem derrubar a conexão:

- `esp_now_switch_channel_tx()` — vai a um canal, manda **uma** mensagem,
  espera um tempo lá (para ouvir a resposta) e volta;
- `esp_now_remain_on_channel()` — fica escutando num canal por um tempo e volta.

Elas existem no cabeçalho e na biblioteca do C6, mas **não passam pelo
esp_hosted**. Como o ESP-NOW do M5tabOS já roda no **firmware nosso do C6**
(pasta `c6/`), dá para chamá-las lá dentro, e o P4 só manda o pedido pelo
`peer_data`, como já faz hoje.

O limite: o rádio continua sendo um só. Enquanto ele está "visitando" outro
canal, ele não está no do roteador. Então:

- **mandar** para qualquer canal: bom (dezenas de milissegundos por canal);
- **receber** de quem está em outro canal: só durante as visitas. Serve para
  achar aparelhos e para conversas curtas de pergunta e resposta, não para
  ouvir os 13 canais o tempo todo.

## Como é hoje

| Peça | O que faz |
|---|---|
| `main/services/tab5_espnow.cpp` | Motor do ESP-NOW no P4. Manda e recebe pelo `peer_data` do esp_hosted (contrato em `compartilhado/tab5_c6.h`). |
| `c6/main/app_main.c` | Firmware nosso do C6: é ele que chama `esp_now_send()`. `C6_MSG_HOST_CANAL` chama `esp_wifi_set_channel()`. |
| Canal 0 (padrão) | ESP-NOW no canal do roteador. Wi-Fi conectado. |
| Canal fixo 1..13 (`espnow canal N`, grava NVS) | `tab5_wifi_modo_so_radio(true)`: **solta o roteador** e fica no canal N. |
| `tab5_espnow_enviar_todos_canais()` | Solta o roteador, passa pelos 13 canais (`ir_para_canal`), volta. **O Wi-Fi cai alguns segundos.** |
| Farejo (`tab5_farejo`) | Só salta de canal com o Wi-Fi solto (`!associado()`). |

Ou seja: hoje, "outro canal" sempre custa a conexão com o roteador.

## A limitação (o porquê)

- O rádio do C6 fica num canal por vez. Associado, o canal é o do roteador.
- A Espressif diz que o par do ESP-NOW tem de estar no canal em que o
  aparelho está (campo `channel` de `esp_now_peer_info_t`: 0 = o canal atual;
  outro valor precisa ser igual ao canal atual) — [esp_now.html][now].
- `esp_wifi_set_channel()` não deve ser chamado com a estação conectando ou
  procurando redes — [esp_wifi.h, IDF 5.5.5][wifi] (confirmado no cabeçalho local).
- Se a estação fica **6 s** sem ouvir beacon do roteador, ela desconecta
  (padrão de `esp_wifi_set_inactive_time`, mínimo 3 s) — [esp_wifi.html][api].

A boa notícia do último item: sair do canal por **dezenas de milissegundos**
fica muito longe dos 6 s.

## As alternativas

### (a) ESP-NOW só no canal do roteador (é o que existe)

- **Prós:** zero código; Wi-Fi intacto; recebe o tempo todo.
- **Contras:** o outro aparelho tem de estar no canal do roteador. Um
  Cardputer sozinho fica no 1; se o roteador estiver no 6, não se falam.
- **Custo:** nenhum.

### (b) Saída rápida do canal, sem soltar o roteador (recomendada)

Com as funções do ESP-NOW acima, chamadas **no C6**:

- `esp_now_switch_channel_tx(&{canal, wait_time_ms, dest_mac, dados})`
- `esp_now_remain_on_channel(&{canal, wait_time_ms})`

Confirmado aqui:

- estão em `components/esp_wifi/include/esp_now.h` do IDF 5.5.5 (o mesmo que
  compila o `c6/`) e os símbolos existem em `lib/esp32c6/libespnow.a`;
- as irmãs genéricas `esp_wifi_action_tx_req()` / `esp_wifi_remain_on_channel()`
  estão em `libnet80211.a`.

**Não confirmado (precisa de prova no aparelho):**

1. se, com a estação **conectada**, a chamada é aceita (pode voltar
   `ESP_FAIL`) — a documentação on-line nem cita estas duas funções;
2. se o driver avisa o roteador antes de sair (quadro "vou dormir", bit de
   economia), para ele **guardar** os pacotes de casa e não perdê-los. A
   varredura com o Wi-Fi conectado faz isso por dentro (ela volta ao canal de
   casa a cada canal por 30 ms, `home_chan_dwell_time`), mas a documentação
   não diz se a saída do ESP-NOW faz igual;
3. se a mensagem recebida durante a visita chega no `esp_now_register_recv_cb`
   normal (o esperado) e se o ACK do unicast volta dentro da espera;
4. o tempo máximo aceito em `wait_time_ms`.

- **Prós:** Wi-Fi e MQTT seguem de pé; manda para qualquer canal; dá para
  descobrir em que canal cada aparelho está e lembrar.
- **Contras:** durante cada visita o tráfego de casa espera (ou se perde, se o
  item 2 não funcionar); receber em outro canal só durante as visitas; uma
  visita por vez (o driver recusa uma segunda em andamento).
- **Custo:** um comando novo no contrato P4↔C6, uma função no C6, mudanças no
  `tab5_espnow`. Regravar o C6. Uns 2 dias com o teste.

### (c) Ronda periódica pelos canais para achar pares

É a (b) usada em ciclo: de tempos em tempos, visita os 13 canais (ou só os
marcados), manda um "quem está aí?" em difusão e escuta um pouco.

- Exemplo: 13 canais × 40 ms ≈ 0,5 s de rádio fora de casa por ronda. Uma
  ronda por minuto = menos de 1% do tempo fora do canal.
- **Prós:** a tabela "aparelho → canal" se monta sozinha.
- **Contras:** gasta energia (receptor ligado); só acha quem responde ou
  quem fala justo na janela; no repouso, não deve rodar.
- **Custo:** pequeno em cima da (b).

### (d) Fazer pelo P4 com o esp_hosted

**Não dá.** O próprio esp_hosted marca `esp_wifi_action_tx_req` e
`esp_wifi_remain_on_channel` como "não implementado no hosted"
(`managed_components/espressif__esp_hosted/tools/wifi_coverage/wifi_coverage_manifest.yml`,
linhas 86–87), e o `esp_wifi_remote` do P4 devolve `ESP_ERR_NOT_SUPPORTED`
(`esp_wifi_remote_weak.c:444`). O ESP-NOW nem linka no P4. Tem de ser no C6 —
e isso nós já temos.

### Descartada: solta e volta ao roteador (o "todos os canais" de hoje)

Funciona, mas derruba o Wi-Fi por segundos (DHCP, MQTT, rádio online, página
web). Fica só como plano B se a (b) for recusada pelo driver.

## Recomendação

1. **Primeiro, uma prova de conceito no C6** (meio dia): um comando de teste
   que chama `esp_now_switch_channel_tx` num canal diferente do roteador, com o
   Wi-Fi conectado, e um `ping` ao roteador rodando ao mesmo tempo. Responde aos
   itens 1 a 4 acima. Precisa regravar o C6, por isso não foi feito neste estudo
   (a tarefa pedia não implementar sem aprovação).
2. **Se passar:** fazer a (b) + a (c) com o desenho abaixo, e trocar o
   `enviar_todos_canais` de hoje por ele (sem derrubar o Wi-Fi).
3. **Se o driver recusar com a estação conectada:** ficar com a (a) e manter o
   canal fixo e o "todos os canais" que soltam o roteador, como hoje.

## Desenho curto (se a prova passar)

**C6 (`c6/main/app_main.c`)** — o dono do rádio:

- Mensagem nova `C6_MSG_HOST_VISITA` em `compartilhado/tab5_c6.h`:
  `{canal, espera_ms, mac, n, dados}`. Com `n > 0`, chama
  `esp_now_switch_channel_tx`; com `n == 0`, só `esp_now_remain_on_channel`
  (escutar).
- Uma visita por vez (fila); `espera_ms` limitada (por exemplo 20 a 100 ms).
- Fim da visita (callback `done_cb`/`WIFI_EVENT_ROC_DONE`) vira
  `C6_MSG_VISITA_FIM` para o P4, com o resultado.
- O que chegar na visita sai pelo caminho de recepção que já existe — ele já
  manda o canal (`rx_ctrl->channel`) no cabeçalho.
- Associado ou não, funciona igual. Sem roteador, continua valendo o
  `esp_wifi_set_channel` de hoje.

**P4 (`main/services/tab5_espnow.cpp`)** — só decide:

- **Tabela de pares → canal** (em RAM, a mesma ideia do `vistos`): cada
  mensagem recebida anota o canal de quem mandou.
- Envio para um MAC conhecido em outro canal: uma visita a esse canal.
- `enviar_todos_canais`: 13 visitas seguidas (cerca de 0,5 s), **sem**
  `tab5_wifi_modo_so_radio`.
- Ronda (c): só com o app ESP-NOW aberto e tela acesa (a mesma regra do
  `RECURSO_RADIO_ESCUTA`); nunca no repouso.
- App, console e Berry continuam só interface: no máximo um "canal" ao lado
  de cada aparelho e um botão "procurar em todos os canais".

**Testes (no aparelho, sem gravar NVS e sem mandar nada pela malha Mesh):**
conectado à rede, `ping` ao roteador e MQTT abertos; mandar e receber de um
Cardputer no canal 1 com o roteador em outro canal; contar desconexões
(`WIFI_EVENT_STA_DISCONNECTED`, motivo 200 `BEACON_TIMEOUT`) e perda do ping.

## Como ficou (implementado em 2026-11-18)

**Contrato v4** (`compartilhado/tab5_c6.h`, `C6_PROTO_VERSAO 4`):

- `C6_MSG_RECEBIDO` traz o **canal** e o **RSSI** de cada mensagem
  (`C6_RECEBIDO_CAB_V4` = 9 bytes antes do texto). O P4 lê o formato antigo
  (7 bytes) se o C6 for v3.
- `C6_AJ_VISITA` (pedido) e `C6_MSG_VISITA` (avisos). O aviso que importa é
  o `C6_VIS_ENCERRADA`: a visita inteira acabou. O P4 só pede a próxima
  depois dele.

**C6** (`c6/main/app_main.c`, `visitar()`):

- Com texto: os mesmos dois formatos do envio comum (texto puro e o do
  componente esp-now da Espressif), **uma cópia de cada**, cada uma numa ida
  ao canal. O último quadro leva a espera pedida (é nela que a resposta
  chega). A tarefa espera o evento de fim do driver antes do quadro seguinte.
- Sem texto: `esp_now_remain_on_channel` (só escutar). O que chegar sai pelo
  caminho normal de recepção, já com o canal.

**P4** (`main/services/tab5_espnow.cpp`):

- `pode_visitar()`: C6 v4, conectado ao roteador e sem canal fixo.
- **Tabela de pares** (`s_pares`, 16 vagas): MAC, canal e RSSI de quem falou
  por último. Cheia, reaproveita a vaga do mais antigo.
- **Envio direto** para um MAC ouvido em outro canal: uma visita a esse canal,
  com 150 ms de espera. O resultado da visita resolve o "enviando" do
  histórico.
- **Todos os canais**: 13 visitas de 60 ms. O Wi-Fi não cai. Sem visita
  possível (canal fixo ou C6 antigo), continua o caminho antigo.
- **Ronda**: com o app ESP-NOW aberto e a tela acesa, a cada 30 s escuta os
  outros 12 canais por 60 ms cada (~1 s fora de casa a cada 30 s). Só acha
  quem estiver falando naquele instante; um aparelho calado não aparece.
- O fim da visita chega por semáforo, direto do callback, e não pela fila:
  uma ronda gera dezenas de avisos e encheria a fila de 12, empurrando
  mensagens de verdade.

**Interface** (só chama o serviço):

- Console: `espnow` mostra "outros canais sem soltar o Wi-Fi", a contagem de
  visitas e cada aparelho com canal, sinal e há quanto tempo;
  `espnow ronda`; `espnow visita <canal> [ms] [texto]` (medição);
  `espnow todos` avisa se o Wi-Fi cai ou não.
- App ESP-NOW: embaixo de cada mensagem recebida, "Espressif, canal N" ou
  "texto puro, canal N".
- Berry (`espnow`): `ronda()`, `visita_possivel()`, `pares()`, e `canal`/`rssi`
  em `msg(i)`. Documentado em `docs/BERRY.md`.

**Limites que ficam:**

- Difusão (para todos) continua só no canal do roteador. Para todos os
  canais, use "todos os canais".
- A resposta de quem está em outro canal só chega se vier dentro da espera
  da visita (150 ms) ou durante uma ronda. Fora disso, ela se perde.
- O canal de um aparelho fica guardado só na RAM: depois de reiniciar, ele
  precisa falar de novo (ou ser achado numa ronda).

## Prova de conceito (feita em 2026-11-18)

**Resultado: funciona.** Com a estação conectada, o C6 aceita as duas funções,
vai ao outro canal e volta sozinho, e a conexão não cai.

O que foi feito (código de prova, ainda sem app nem página):

- C6: chave `C6_AJ_VISITA` (no `C6_MSG_HOST_AJUSTE`, porque a tabela de 8
  mensagens do C6 está cheia) e resposta `C6_MSG_VISITA` (`c6_visita_t`), em
  `compartilhado/tab5_c6.h`. `visitar()` em `c6/main/app_main.c` chama
  `esp_now_switch_channel_tx` (com texto) ou `esp_now_remain_on_channel`
  (sem texto), na tarefa de envio, e avisa cada etapa pelos eventos
  `WIFI_EVENT_ACTION_TX_STATUS` / `WIFI_EVENT_ROC_DONE`.
- P4: `tab5_espnow_visitar()` no serviço e `espnow visita <canal> [ms] [texto]`
  no console (não grava NVS). O resultado sai no log (`visita: ...`).

Medido no aparelho, conectado no hotspot do celular (canal 6):

| Teste | Resultado |
|---|---|
| `visita 1 50 teste1` | chamada `ESP_OK`; rádio no canal 1; fim em 50 ms; volta ao 6; associado o tempo todo |
| `visita 11 100 teste11` | igual, fim em 100 ms |
| `visita 3 200` (só escutar) | `ESP_OK`, rádio no 3, fim da escuta em 200 ms, volta ao 6 |
| 39 visitas seguidas (3 voltas nos canais 1–13, 50 ms cada, uma a cada 0,35 s) | 39/39 `ESP_OK`, 37/39 avisaram o fim, **Wi-Fi nunca caiu** |
| Ping do Mac ao Tab5 (75 pacotes, um a cada 0,2 s) | sem visitas: 0% de perda, média 104 ms; **durante as 39 visitas: 0% de perda**, média 92 ms, máximo 299 ms |
| Ping do Tab5 ao roteador e à internet, antes e depois | 4/4 nos dois |

Observações:

- Em 18 das 39 chamadas o rádio ainda estava no canal 6 quando a chamada
  voltou, e algumas visitas de 50 ms acabaram em ~100 ms: o driver às vezes
  espera um pouco antes de sair (provavelmente para não perder um beacon).
  Não é falha: todas voltaram `ESP_OK`.
- O fim do envio chega como `WIFI_ACTION_TX_DURATION_COMPLETED` (status 2). O
  `WIFI_ACTION_TX_DONE` não aparece para ESP-NOW; o resultado do quadro vem
  pelo callback de envio de sempre (o "ACK" do log).
- **Ainda não testado:** se outro aparelho no canal visitado recebe a
  mensagem, e receber resposta durante a visita. Não havia aparelho ESP-NOW em
  outro canal. A difusão sempre dá "ok", com ou sem ouvinte. Para o teste:
  um Cardputer sozinho (canal 1) e `espnow visita 1 100 oi`.

### Gravar o C6 pelo enlace (sem o gravador)

1. Do Mac, com o monitor fechado: `receber Sistema tab5_c6.bin <bytes>` no
   console e o arquivo cru logo depois pela mesma porta (o script usado ficou
   no scratchpad desta sessão: abre a porta, manda o comando, espera "mande" e
   escreve o `.bin`). Conferir o md5 que o Tab5 imprime.
2. `c6 gravar sim`. O C6 e o P4 reiniciam sozinhos; o P4 confirma a imagem.

Defeito achado e corrigido no caminho: `C6_PEDACO` era 1536 fixo, maior que o
`EH_HOST_CP_OTA_CHUNK_MAX` do esp_hosted 3.0.10 (o quadro do SDIO menos os
cabeçalhos). O P4 recusava o 1º pedaço ("write falhou em 0"). Agora usa a
constante da biblioteca (`main/console/console_rede.cpp`).

## Fontes

- [now]: https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32c6/api-reference/network/esp_now.html — canal do par; `esp_now_set_wake_window`. Não cita `switch_channel_tx`/`remain_on_channel`.
- [api]: https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32c6/api-reference/network/esp_wifi.html — `esp_wifi_set_inactive_time` (6 s), `esp_wifi_remain_on_channel`, `esp_wifi_action_tx_req`.
- https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32c6/api-guides/wifi.html — varredura com a estação conectada, `home_chan_dwell_time` (30 a 150 ms), motivo `BEACON_TIMEOUT`.
- [wifi]: cabeçalhos locais do IDF 5.5.5 (`~/.m5tabos/framework-espidf`):
  `components/esp_wifi/include/esp_now.h` (linhas 91–111 e 405–429),
  `esp_wifi.h` (`esp_wifi_set_channel`, linhas 777–800; ROC, 1855–1878),
  `esp_wifi_types_generic.h` (`wifi_roc_req_t`).
- Símbolos conferidos com `nm` em `components/esp_wifi/lib/esp32c6/libespnow.a`
  e `libnet80211.a`.
- esp_hosted: `wifi_coverage_manifest.yml:86-87` e
  `esp_wifi_remote/idf_v5.4/esp_wifi_remote_weak.c:444`.
