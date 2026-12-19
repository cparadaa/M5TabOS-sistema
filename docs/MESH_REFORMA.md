# Reforma do Mesh (plano de 22/11/2026)

Objetivo: o Mesh é a "comunicação do apocalipse" e não pode falhar. Hoje tem
~13 mil linhas (app 4,3 mil, motor 9 mil), três vias (C6L no Grove, internet
por MQTT, Bluetooth) e defeitos de base. A reforma é por etapas pequenas: cada
uma compila no servidor, é gravada e testada no Tab5 antes da próxima.

## Defeito que motivou (conferido no código)

- A mensagem fica em "enviando" (três bolinhas) para sempre: o prazo de 60 s
  (`MESH_ACK_MS`) só é conferido dentro do laço da tarefa do serviço
  (`tab5_mesh.cpp`, `vTaskMesh`). `tab5_mesh_parar` zera nós e conversas mas
  não resolve os envios em voo; com o serviço parado ou "em espera" ninguém
  tira a mensagem do pendente.
- Pelo Grove, `enlace_enviar` devolve `true` mesmo sem rádio respondendo, e
  `pode_sair` libera tudo: a mensagem "sai" para um fio mudo.
- MQTT: `s_pend` tem 8 vagas; a 9ª sobrescreve e o ACK some.
- Corrida: o envio é anotado depois de entrar na fila (o ACK pode chegar antes).
- Histórico mostra o estado congelado quando a entrada sai do anel de 16.

## Redundâncias achadas

- Editor de servidores MQTT duas vezes (Ajustes e página "Nó" do app).
- Três filas iguais (serial, MQTT `s_fila`, BLE `s_tx`).
- Leitor de ToRadio à mão no MQTT (`ler_to_radio`), fora do `mesh_pb.hpp`.
- Canais/PSK em três lugares (canais NVS, `s_cfg.canais` do MQTT, admin).
- Nomes de nó em `mesh/tab5_mesh_nos` e em `mesh_mqtt_definir_no`.
- UART do Grove instalada pelo próprio serviço (e também pelo GPS), fora do HAL.

## Arquitetura alvo

- `hal/tab5_grove`: portas da UART (abrir/ler/escrever/fechar com dono) e a
  trava de sono leve enquanto a UART está aberta. Mesh e GPS usam as mesmas.
- `services/mesh/enlace.hpp`: interface única (`iniciar`, `parar`, `pronto`,
  `pode(destino)`, `enviar` → ACEITO/RECUSADO sem mentir). Implementações:
  `enlace_serial.cpp` (máquina de quadros 0x94 0xC3), `enlace_mqtt.cpp`,
  `enlace_ble.cpp`. Tudo que chega entra por um só `nucleo_entregar`.
- `services/mesh/nucleo.cpp`: a única tarefa, a única fila (PSRAM), o ritmo de
  2,1 s entre textos, a escolha da via e a regra de prioridade.
- `services/mesh/envios.cpp`: máquina de estados do envio, independente de tarefa.
- Fontes únicas: canais/PSK em `mesh/tab5_mesh_canais`; nomes em
  `mesh/tab5_mesh_nos`; configuração só em `ajustes_mesh_*`, um editor MQTT só.
- `tab5_mesh.cpp` fica só com a API pública.

## Envio que nunca fica pendente

- Estados: `NA_FILA`, `ENVIANDO` e finais `ENTREGUE`, `OUVIDO`, `FALHOU`,
  `SEM_RESPOSTA`, `SEM_VIA`, `SEM_ECO`. A lógica atual de `marcar_envio`
  (ACK implícito, erro 5 em difusão = SEM_ECO) é mantida.
- Prazo calculado na leitura: quem pergunta o estado já recebe o final se o
  tempo passou (60 s em ENVIANDO, 10 min em NA_FILA), mesmo com a tarefa morta.
- `resolver_todos()` ao parar, trocar de via ou entrar em espera.
- Sem `esp_timer` (callback não pode mexer em cartão/NVS).
- Tabela de 32 vagas na PSRAM, sem anel: vaga só é liberada no estado final;
  cheia → recusa e a tela diz "fila cheia".
- Registrar o envio antes de enfileirar, sob a mesma trava.
- PUBACK do MQTT guardado na própria vaga do envio (fim do `s_pend`).
- Sem retransmissão automática nossa (o firmware tenta 3 vezes; MQTT QoS 1);
  botão "reenviar" na mensagem que falhou.

## Etapas

1. **Envios confiáveis** (resolve o defeito de hoje): `envios.cpp`, prazo na
   leitura, `resolver_todos`, corrida corrigida, serial recusa com rádio mudo.
   Prova: `mesh envios`; sem C6L dá SEM_VIA/SEM_RESPOSTA; `mesh parar` com
   envio pendente resolve na hora.
2. **PUBACK pela tabela, sem `s_pend`.** Prova: 12 mensagens seguidas pela
   internet, todas confirmadas.
3. **Interface de enlace + fila única no núcleo**, sem mudar comportamento.
   Prova: teste da etapa 1 + 5 textos rápidos espaçados de 2 s (`mesh rastro`).
4. **UART no HAL.** Prova: `mesh grove` sem estouro; Azimutal com Mesh ligado
   dá "ocupado"; tela apagada e sem cabo USB, a mensagem recebida chega.
5. **MQTT e BLE como enlaces; ToRadio no `mesh_pb`.** Feito em 23/11: o leitor
   de ToRadio do MQTT virou `mesh_pb_ler_to_radio` (teste de host de ida e
   volta). DECISAO: as filas do MQTT (`s_fila`) e do BLE (`s_tx`, `s_rx`) FICAM.
   Lidas de perto, nao sao copias da fila de envio: cada uma leva dados de uma
   tarefa para outra (cliente MQTT → servico; servico → tarefa do NimBLE, que
   serializa as operacoes GATT; NimBLE → servico). Tira-las faria o servico
   rodar no contexto dessas tarefas ou mexer no NimBLE de fora - trocaria um
   desenho que funciona por um arriscado. A unica fila de ENVIO (ritmo de 2 s,
   envios em voo) continua sendo a do nucleo.
6. **Canais, PSK e nomes numa fonte só.** Revisto em 23/11 (consultor): NAO ha
   chave velha em uso. `aplicar_canal` alimenta canais e MQTT na mesma chamada;
   a PSK so existe no `s_cfg` do MQTT, lida sob trava na hora de cifrar; o admin
   guarda o canal 0 cru de proposito (reenviar sem perder campos). Defeitos reais
   corrigidos: (a) canal criado/renomeado ou downlink mudado com o MQTT de pe nao
   era reassinado - a mensagem saia mas nao chegava ate reconectar
   (`mesh_mqtt_tique`); (b) nome do proprio no so ia ao MQTT ao conectar (agora a
   cada 60 s). PENDENTE para a etapa 8: antes de editar o canal 0 pelo Tab5, pedir
   um dump novo ao radio - se o celular trocou a PSK no meio, o reenvio do canal
   guardado desfaria a troca.
7. **Configuração só no app Mesh** (decisão do usuário, 22/11): sai a parte
   Mesh dos Ajustes (via, PIN, servidores MQTT); tudo passa para dentro do app.
   Um editor MQTT só; `app_mesh_no.cpp` dividido.
8. **Estrutura de configuração no padrão Meshtastic** (apps do celular e web
   client): "Rádio" (Usuário, Canais, Dispositivo, Posição, Energia, Rede,
   Tela, LoRa, Bluetooth, Segurança) e "Módulos" (MQTT, Serial, Telemetria,
   etc.), mais a parte do Tab5 (via de conexão: Grove/Internet/Bluetooth/USB-A, esta última com o C6L espetado na USB-A, serial CDC em `mesh/tab5_mesh_enlace_usb.cpp`).
   Desenho aprovado em 23/11: página "Configurar" no trilho, lista de seções
   (Conexão do Tab5, Rádio, Módulos, Tab5, Manutenção) e a página escolhida ao
   lado; cores só do `tab5_tema.hpp`; barra "Gravar no nó" com borda amarela
   quando há pendência; trilho mais estreito que os 90 px de hoje.
9. **Refazer as outras telas** (pedido do usuário, 23/11: "reformulação do
   aplicativo todo"): Conversas, Nós e Malha no mesmo estilo da Configurar.
   Desenhar e aprovar antes; uma tela por vez, gravada e testada no Tab5.
   FEITO em 23/11: 9a Malha e Nós (`067ac0c`), 9b Conversas com reenviar
   (`6485fc2`). Etapa 7 feita em 7a/7b/7c (`4bbc5d4`, `0de271f`, `c1b6c6c`).
   Falta: editar canais/PSK/região pelo Tab5 (com dump novo antes) e traduções.
   Falta (usuário, 23/11): o botão "VOLTAR" (cartão do nó em retrato e onde
   mais houver) tem que virar a SETA padrão do sistema, não texto. Ver
   `docs/PADRAO_INTERFACE.md`.

## Aproveitar, reescrever, apagar

- Aproveitar: `mesh_pb.hpp`, `kernel/conversa.cpp`, `services/mesh/`
  (receber, nós, conversas, hora, gps), admin, diário, wifi_no, web, AES do
  MQTT, GATT do BLE, máquina de quadros e as regras de ritmo.
- Reescrever: envios, fila, iniciar/parar/troca de via, divisão do `tab5_mesh.cpp`.
- Apagar: `s_pend` (feito), `ler_to_radio` (feito),
  `s_cfg.canais`, nomes em `mesh_mqtt_definir_no`, editor MQTT do app Mesh.

## Riscos

- RAM interna: fila e tabela na PSRAM; tarefa do núcleo segue com 6 KB.
- NVS: a tarefa do Mesh não grava NVS direto (caminho adiado dos ajustes).
- Sono leve x UART: trava de sono no HAL; testar sempre sem cabo USB.
- Não "limpar" os comentários com regras do firmware (2,1 s entre textos, não
  pedir configuração com enlace vivo, rajada 0x94 só no primeiro contato).
- Uma etapa por commit, testada no aparelho antes da próxima.
