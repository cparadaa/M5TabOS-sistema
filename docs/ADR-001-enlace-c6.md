# ADR-001: Um dono só para o enlace P4↔C6 (esp_hosted)

**Status:** Proposto
**Data:** 26/11/2026
**Quem decide:** o usuário (dono do projeto)
**Base:** revisão do consultor-opus de 26/11/2026 sobre as correções de 24 a 26/11 (commits 62e6ba3 a 71f898e)

## Contexto

O enlace SDIO entre o P4 e o C6 (esp_hosted 3.0.10) é mexido por quatro caminhos:

- o Wi-Fi (`hal/tab5_wifi.cpp`, `subir_pilha`) sobe o enlace e, desde 26/11, também o desmonta;
- o sono do C6 (`hal/tab5_c6_sono.cpp`) desmonta e religa o enlace a cada ~50 s, na tarefa c6sono ou na do console;
- o Bluetooth (`hal/tab5_ble.cpp`) confia que "a pilha está de pé", mesmo com o enlace desmontado;
- qualquer tarefa que faz RPC (esp_wifi_*, peer_data, BLE).

Existem duas verdades sobre o mesmo enlace: `s_pilha_de_pe`/`s_c6_enlace` no Wi-Fi e `s_estado` no sono. Cada corrida nova entre esses caminhos virou uma bandeira ou um desvio novo. Em 26/11 eram `s_desmontando`, `s_religando`, `s_rpc_dentro`, `s_tarefa_auto_init`, `s_leitora*`, mais os wraps de task_cancel, wait_slave_intr, restart_host e auto_init (os passos 1 a 3 já tiraram `s_leitora*`, `s_tarefa_auto_init` e esses quatro wraps). Também há pontes entre o Wi-Fi e o sono: `enlace_perdido`, `enlace_novo`, `ocupado` e `desmontar_falho`.

Além disso, o `esp_hosted_deinit` não é um desligamento ordenado:

- mata a tarefa de leitura à força;
- não espera a tarefa do auto-init;
- não fecha a porta dos RPCs;
- trata o C6 saindo de forma combinada como pane.

O componente também não tem "suspender o enlace com o host acordado". Por isso usamos init e deinit completos para dormir e acordar, e depois repomos à mão o estado que o deinit apaga (rearmar_app, admit_rx, STA_START engolido).

Regra do projeto: consertar na raiz; defeito de hardware na camada do hardware; código simples.

## Decisão (proposta)

Criar um gerente único do enlace, `hal/tab5_c6_enlace.cpp`, com uma tarefa dona. Junto com ele, consertar dentro do esp_hosted os defeitos de desligamento.

- **Estados explícitos:** DESLIGADO, SUBINDO, DE_PE, DESCENDO, DORMINDO, FALHOU.
- **Uma tarefa só:** só a tarefa dona chama `esp_hosted_init`, `connect`, `deinit` e o aviso de dormir ao C6.
- **Pedidos por fila:** LIGAR, DESLIGAR, DORMIR, ACORDAR, FALHA. Quem pede pode esperar a resposta com prazo.
- **Uso por referência:**
  - `tab5_c6_enlace_usar(prazo)` acorda o enlace se preciso, espera DE_PE e soma 1. `tab5_c6_enlace_soltar()` tira 1.
  - O gerente só desce com a contagem em zero.
  - Os desvios do RPC passam a ser só usar/soltar.
  - O BLE ligado segura uma referência.
- **Momento de DE_PE:** o gerente só declara DE_PE depois que as features do esp_hosted terminaram de subir.
- **Papel do Wi-Fi:** cuida só de rádio e rede e recebe "enlace novo" e "enlace perdido" pela própria fila.
- **Regra de ouro:** nada dentro do esp_hosted (eventos, tarefas dele) espera o gerente. Só pede, sem esperar.

## Opções consideradas

### Opção A: manter como está (bandeiras e desvios)
| Dimensão | Avaliação |
|---|---|
| Complexidade | Alta e crescente: cada corrida nova vira uma bandeira |
| Custo | Zero agora; alto a cada defeito novo |
| Risco | Médio: funciona nos testes, mas as interações são difíceis de provar |
| Familiaridade | Alta: é o código atual |

**Prós:** nada a migrar. O build 71f898e já fecha os travamentos conhecidos.
**Contras:** remendo sobre remendo, com duas máquinas de estado para o mesmo enlace. A revisão de hoje ainda achou uma brecha (`s_religando` deixa qualquer tarefa passar).

### Opção B: só consertar dentro do esp_hosted
| Dimensão | Avaliação |
|---|---|
| Complexidade | Média |
| Custo | Fork maior do componente |
| Risco | Médio |
| Familiaridade | Média |

**Prós:**
- Somem quatro desvios: task_cancel, wait_slave_intr, restart_host e auto_init.
- Somem as bandeiras de leitora.

**Contras:** os dois donos (Wi-Fi e sono) continuam, e com eles as pontes e a porta do RPC com exceções.

### Opção C: gerente único + consertos no esp_hosted (recomendada)
| Dimensão | Avaliação |
|---|---|
| Complexidade | Média na migração; baixa depois (um lugar só) |
| Custo | 8 passos pequenos, cada um compilado no servidor e testado no aparelho |
| Risco | Médio na migração (código que acabou de estabilizar), baixo depois |
| Familiaridade | Mesmo padrão já usado no projeto: serviço dono com fila (tarefa do Wi-Fi, do BLE) |

**Prós:**
- Uma verdade só sobre o enlace.
- Somem quase todas as bandeiras, desvios e pontes.
- O BLE bloqueia o sono sozinho, pela referência.
- Fica fácil provar que não há corrida.

**Contras:**
- O fork do esp_hosted cresce e precisa ser reaplicado a cada versão (anotado em `M5TABOS_MUDANCAS.md`, e vale propor à Espressif).
- A migração tem que ser feita em passos.

## Análise das trocas

A causa raiz é dupla. No nosso código, o enlace não tem dono. No componente, o deinit não é ordenado. A opção B conserta só a segunda e a A não conserta nenhuma. A C conserta as duas.

O custo da C é o tempo de migração. Ele é controlado em passos que mantêm a API pública de hoje (`tab5_c6_sono_*`, `tab5_wifi_*`) até o fim, então cada passo é testável sozinho.

## Consequências

**Fica mais fácil:**
- entender quem pode mexer no enlace;
- adicionar um usuário novo do C6 (pede uma referência);
- provar ausência de impasse;
- medir.

**Fica mais difícil:** atualizar o esp_hosted, porque são mais mudanças a reaplicar.

**Rever depois:** um "suspender" de verdade no componente (opcional, passo 8), que tiraria o rearme e o STA_START engolido.

## O que já é raiz e fica

- Mudança 1 no esp_hosted: o laço do `sdio_write_task` olha `s_running`.
- Mudança 2: o vazamento de 512 B no `card_init` e o card com `calloc`.
- Mudança 3: a `rx_buf` sem espera eterna. O ideal é corrigir a ordem dos joins, no passo 1.
- A trava do controlador SDMMC na retirada do slot 1, que é hardware dividido com o cartão. Vai para dentro do port, e também na subida (passo 7).
- O gancho do `wakeup_reason`, que vira o "modo de subida" do gerente.

## Passos (cada um: compilar no servidor, gravar, testar)

Testes de cada passo:
- 200 ciclos de dormir e acordar;
- `c6 teste falhar`, com o Wi-Fi voltando sozinho;
- o BLE ligando no meio de um dormir;
- um RPC do console durante o dormir;
- `mem marca`/`mem delta` perto de zero.

1. [x] **esp_hosted, leitura** (df6ecf7, testado 26/11): a `sdio_read` espera com prazo (100 ms, olhando `s_running`), e o `bus_deinit_internal` usa join no lugar do cancel. Saem os desvios de wait_slave_intr e task_cancel e as bandeiras `s_leitora*`.
2. [x] **esp_hosted, desligamento** (d786ed1, testado 26/11): a marca "descendo" é ligada no ps_enter e no deinit; com ela, a leitura não chama o restart. Sai o desvio do restart_host.
3. [x] **esp_hosted, auto-init** (7088ea1, testado 26/11): a tarefa vira esperável (join no deinit), com o sinal "features prontas". Sai o desvio do auto_init.
4. [x] (5c7957f, testado 26/11) **Gerente** `tab5_c6_enlace` com a API de hoje por fora: o init e o deinit vão para a tarefa dona.
5. [x] (2696cc1, testado 26/11) **Referências:** o RPC passa a usar/soltar e o BLE segura uma referência. Saem as exceções da porta do RPC e as checagens do BLE no dormir.
6. [ ] **Wi-Fi sem estado de transporte:** saem as pontes `enlace_perdido`, `enlace_novo`, `ocupado` e `desmontar_falho`.
   Dividido em duas partes:
   - [x] **6a** (4459028, testado 26/11): as pontes `enlace_perdido`, `enlace_novo`, `ocupado` e `desmontar_falho` são trocadas por avisos do gerente (`DE_PE` e `PERDIDO`); o `DE_PE` só vem depois das features.
   - **6b**: dividido em 6b1 e 6b2 (e o 6b2 em 6b2a, 6b2b e 6b2c).
     - [x] **6b1** (ab04b6e, testado 26/11): o ACORDAR inteiro vai para o gerente (pulso no CMD, espera do G14, montagem sem reset, nova tentativa, teste do C6 mudo). Na falha final o gerente marca FALHOU e avisa PERDIDO. O sono fica com o G14, o `s_trava`, o acordador e a reposição (`admit_rx`, queda perdida, rearme); o gerente nunca faz RPC.
     - [x] **6b2a** (provado no aparelho, pipeline 841): a reposição depois do ACORDAR (`admit_rx`, queda perdida, rearme, desvio do `esp_event_post`) vai para o Wi-Fi, pelo novo aviso `ACORDOU` do gerente. Todo comando do Wi-Fi que liga, para ou conecta o rádio segura uma referência (`uso_radio_t`) e faz a reposição antes.
     - [x] **6b2b** (9163102, testado 27/11; ver ressalva do SDMMC no histórico da CONTA1, entrada 19): o sono segue o gerente: o estado é lido do gerente (aviso novo DORMIU e dados do pedido no ouvinte) e as estatísticas vêm dos avisos; `falhas` fica para o 6b2c.
     - **6b2c**: dividido em 6b2c1 e 6b2c2.
       - [x] **6b2c1** (7e36353 + conserto do vigia ab57ae9, testado 27/11, pipelines 855 e 862): ACORDAR sem esperar (sem vaga, no máximo um na fila); `usar()` sem acordador; sys_evt e tiT nunca esperam (SEM_ESPERA); o `ao_evento` do Wi-Fi sem RPC (connect e reconexão na tarefa do Wi-Fi); `falhas` pelo aviso PERDIDO. Sai o acordador.
       - [ ] **6b2c2**: a tarefa c6sono pede o ACORDAR sem esperar; regra dos 5 s no gerente; G14 armado pelo aviso DORMIU; saem o `s_trava` e o `religar` do sono.
7. [ ] **Trava do SD só no port**, na subida e na descida (hoje `montar` e `subir_pilha` a seguram até ~5 s).
8. [ ] **(Opcional)** "suspender" no componente.
