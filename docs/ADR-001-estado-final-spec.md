# ADR-001 — Estado final do enlace C6 (fecha o ADR) — especificação

Data: 28/11/2026. Base: commit 57561e3. Substitui o "6b2c2 + limpeza" da análise
(`docs/ANALISE_ENLACE_C6_2026-11-27.md`, seções 5 e 8). Revisada pelo consultor-opus (28/11):
9 correções aplicadas.

**Regra deste trabalho:** tudo o que está aqui entra junto. Se um teste da bateria (seção 7)
achar um defeito dentro deste escopo, o conserto entra no mesmo trabalho, sem "passo seguinte".
Os passos 7 (trava do SD só no port) e 8 ("suspender" sem desmontar) ficam fora: só voltam se uma
medição pedir.

## 1. O alvo em uma frase

**O gerente (`tab5_c6_enlace`) é o único dono do enlace:** estado, pinos G13 e G14, regra dos 5 s,
fila de pedidos. **O sono (`tab5_c6_sono`) vira só política e estatística:** decide quando dormir,
manda o IP e a janela ao C6, conta pacotes e mostra números. Ninguém mais espera um "religar" do sono.

## 2. Como fica cada caminho (depois)

| Quem precisa do enlace com o C6 dormindo | Hoje | Depois |
|---|---|---|
| Pacote do P4 (tiT, desvio do tx) | avisa a tarefa c6sono → `religar()` síncrono com `s_trava` | `tab5_c6_enlace_acordar_sem_esperar()` direto do desvio |
| O C6 chama (G14) | ISR do sono → tarefa c6sono → `religar()` | ISR **do gerente** põe o ACORDAR na fila dele |
| RPC (console, BLE, Wi-Fi) | `usar()` → ACORDAR sem esperar | igual (já está assim) |
| Tela acendeu (automático) | `tab5_c6_sono_acordar()` síncrono | `acordar_sem_esperar()` |
| Console `c6 acordar`, `c6 laco` | `tab5_c6_sono_acordar()` com `s_trava` | `tab5_c6_enlace_pedir_acordar(30000)`, sem trava |

Resultado: **um caminho só para "alguém precisa do enlace"** (o ACORDAR sem esperar). O pedido
síncrono fica só para o console.

## 3. Gerente — `main/hal/tab5_c6_enlace.hpp/.cpp`

### 3.1 O G14 passa a ser do gerente
- `g14_preparar()` sai do sono e vem para o gerente, chamado em `tab5_c6_enlace_iniciar()`. Mesma
  configuração: entrada, pull-down, borda de subida, `gpio_install_isr_service(0)` (flags 0, as
  mesmas do kernel em `main/kernel/core.cpp:1756`; quem instalar primeiro dá no mesmo; ignorar
  ESP_ERR_INVALID_STATE), `gpio_isr_handler_add`, interrupção **desarmada**.
- `TAB5_C6_PINO_CHAMA` sai do `.hpp` e vira `#define` local do `.cpp` (só o gerente usa).
- Função interna nova `acordar_na_fila(bool chamou, const char* quem)`: CAS na bandeira
  `s_acordar_na_fila` e `xQueueSend(..., 0)`; se o envio falhar, desfaz a bandeira. Usada pelo
  `acordar_sem_esperar()` e pelo fim do `dormir()`.
- ISR nova `isr_c6_chama` (IRAM_ATTR), sem chamar função de GPIO nem log: o mesmo que
  `acordar_na_fila(true, "G14")`, mas com `xQueueSendFromISR` e `portYIELD_FROM_ISR`. O `quem` é
  preenchido com `memcpy` de uma constante (não `strlcpy`).
  - A bandeira passa a `std::atomic<uint32_t>` (0/1), para o CAS sair inline sem dúvida; fica na
    RAM interna (sem `EXT_RAM_BSS_ATTR`).
  - Os pulsos seguintes do C6 (a cada 100 ms) caem no "já há um".
- A contagem `++s_pedidos` do pedido sem espera vai para a `vTarefa` (`if (m.vaga < 0)`), por
  simplicidade (`portENTER_CRITICAL_ISR` também serviria).
- **Armar** — no fim do `dormir()` do gerente, nesta ordem fixa: `s_estado = DORMINDO` →
  `gpio_intr_enable(G14)` → ler o nível → se alto, `acordar_na_fila(true, "G14")` (o C6 chamou
  antes de armar). Esse reenvio não é limpo pela `vTarefa` ao fim do DORMIR, porque o DORMIR tem
  `m.vaga >= 0`: a bandeira só é limpa ao fim do próprio ACORDAR sem vaga.
- **Desarmar** — um lugar só: no começo do `acordar()`. Saem os três `gpio_intr_disable` do
  ouvinte do sono.

### 3.2 A regra dos 5 s passa a ser do gerente
- Estático novo `s_de_pe_ms` (atômico): gravado pela `vTarefa` sempre que um pedido termina em
  DE_PE vindo de outro estado (LIGAR ou ACORDAR).
- API nova, de leitura: `uint32_t tab5_c6_enlace_de_pe_ha_ms(void)` — há quanto tempo está DE_PE;
  **`UINT32_MAX` se não está DE_PE**.
- Pedido de dormir só por função própria: `tab5_c6_enlace_pedir_dormir(bool respeitar_minimo,
  uint32_t prazo_ms)`. O byte `chamado` da `msg_t` vira `opcao` (ACORDAR: o C6 chamou; DORMIR:
  respeitar o mínimo).
  - `respeitar_minimo=true` (automático) e DE_PE há menos de `MINIMO_DE_PE_MS` (5000) → resposta
    nova `TAB5_C6_ENLACE_CEDO`, nada feito. A conferência é **dentro do gerente**, então nenhuma
    corrida a fura. `CEDO` entra também em `tab5_c6_enlace_resposta_texto`.
  - `false` (console, `c6 laco`): dorme sempre.
- `tab5_c6_enlace_pedir()` passa a aceitar só LIGAR e ACORDAR (outro pedido → RECUSADO, com log).

### 3.3 Sai o que não tem quem chame
- Pedido **DESLIGAR**: sai do enum, do `executar` e do `nome_pedido`. O estado DESLIGADO fica
  (é o estado do boot).
- Pedido **FALHA**, `descer_falho()` e `PRAZO_USOS_MS`: o único chamador era o `falha_ao_remontar`
  do sono, que sai. Confirmado pelo consultor: C6 travado DE_PE → o esp_hosted reinicia o aparelho;
  ACORDAR que desiste → o `acordar()` já marca FALHOU e avisa PERDIDO; gerente preso → um FALHA
  ficaria na fila atrás dele. Também sai o comentário "DESLIGAR ou FALHA" do `descer_enlace`.
- O parâmetro `c6_chamou` das funções públicas: fica `tab5_c6_enlace_pedir_acordar(uint32_t prazo_ms)`
  e `tab5_c6_enlace_acordar_sem_esperar(void)`. Só a ISR e o fim do `dormir()` passam "o C6
  chamou", e eles usam `acordar_na_fila`.
- `acordar_sem_esperar()` passa a devolver um enum de 3 valores: `POS` (pôs um na fila),
  `JA_HAVIA` (já há um na fila ou em execução), `FALHOU` (sem gerente, de dentro do gerente ou fila
  cheia). O desvio do tx usa isso para anotar só o primeiro pedido.

### 3.4 Pilha
- Tarefa "c6enlace": 5120 → **5632** bytes (RAM interna, sem `WithCaps`). Meta: ≥ 2000 B livres
  depois do `c6 laco 200`.

### 3.5 Cabeçalho e comentários
- Reescrever o cabeçalho do `.hpp` para descrever o estado final: quem pede o quê, os pinos, a
  regra dos 5 s, quem espera quem. Tirar todo "passo 4/5/6b…" e "antes era". Nos `.cpp`, os
  comentários "isto veio de / mudou para" viram uma frase sobre o que o código faz hoje.

## 4. Sono — `main/hal/tab5_c6_sono.hpp/.cpp`

Sai:
- `s_trava` (dormir × acordar), `religar()`, `falha_ao_remontar()`, `s_p4_quer`, `s_c6_chamou`,
  `isr_c6_chama`, `g14_preparar`, `s_isr`, `PINO_C6_CHAMA`, `s_acordou_ms`, `#include
  "driver/gpio.h"`;
- no ouvinte: os `gpio_intr_disable`, a gravação de `s_acordou_ms` e o caso FALHA da contagem de
  falhas (fica só ACORDAR);
- os blocos de comentário sobre o que já está no esp_hosted ou no gerente (linhas ~203-260 de
  hoje): ficam no máximo duas linhas apontando o `M5TABOS_MUDANCAS.md`.

Muda:
- **Trava nova só do dormir** (`s_trava_dormir`, mutex): protege conferências + INFO + IP +
  `pedir_dormir`, com DE_PE conferido **dentro** dela. Impede que o automático e o console durmam
  juntos (o INFO/IP de um, depois do DORMIR do outro, acordaria o C6 pela porta do RPC). Não toca
  no acordar e o gerente nunca espera o sono: sem impasse.
- `pedir_acordar()` (desvio do tx): continua descartando o ARP gratuito; chama
  `tab5_c6_enlace_acordar_sem_esperar()` e, se voltar `POS`, anota o pedido.
- `automatico()`:
  - tela acesa com o C6 dormindo: anota e chama `acordar_sem_esperar()`;
  - a conferência "acordou há menos de 5 s" lê `tab5_c6_enlace_de_pe_ha_ms()` (só para não gastar o
    INFO à toa; quem decide é o gerente);
  - a espera depois de uma tentativa recusada vira `s_tentar_depois_ms` (estático do sono).
- `dormir(motivo, tam, do_automatico)`: pega `s_trava_dormir`, confere DE_PE, faz o INFO e o IP ao C6
  e chama `tab5_c6_enlace_pedir_dormir(do_automatico, 30000)`. Respostas:
  - OK → loga "enlace desmontado";
  - EM_USO / RECUSADO / FALHOU_AVISO / CEDO → texto no motivo, `false`;
  - PRAZO → log de erro e `s_tentar_depois_ms` = agora + 60 s, **sem pausar** (o PRAZO não cancela:
    o gerente ainda executa o DORMIR depois);
  - SEM_GERENTE → `s_pausado = true`.
  O fim de hoje (limpar notificações, armar G14) sai: é do gerente.
- `tab5_c6_sono_acordar()`: `tab5_c6_enlace_pedir_acordar(PRAZO_ACORDAR_MS)`. OK → `true`.
  RECUSADO com o estado FALHOU → log "o enlace falhou" e `false`; outra resposta → log com o texto
  dela e `false`. O `s_pausado` já é marcado pelo ouvinte (PERDIDO vindo de DORMINDO). Sai o
  `if (!s_trava) return true`.
- `vTarefa` (c6sono): só o automático. Espera por `espera_ate_a_proxima()` como hoje; ninguém mais
  a notifica. Pilha 4096 → medir e, se sobrar mais de 1500 B, baixar para 3072.
- O ouvinte fica só com estatística, `s_pausado` e `s_janela_fechada`.
- `.hpp`: comentários de `tab5_c6_sono_dormir/acordar` atualizados (sem "religar").

Fica igual: contagem de uso do tx (ARP fora), tabela de tipos/portas, ARP gratuito descartado,
desvios do RPC (`antes_do_rpc`/`depois_do_rpc`), desvios do `sdio_deinit`/`card_deinit`, janela do
ESP-NOW, estatísticas, `tab5_c6_sono_estado`, `bloqueio`, `ultimo_pedido`.

## 5. Fora do escopo (não mexer)

As 6 mudanças do esp_hosted, a recuperação do SDMMC, a reposição do Wi-Fi no aviso ACORDOU, a
máquina do Wi-Fi, a ordem do `subir()`, a pilha do gerente na RAM interna, as regras de ARP, o
console (só se uma mensagem citar "religar" e ficar errada).

## 6. Riscos que ficam (aceitos)
- Borda guardada no G14: se o hardware guardar os pulsos do C6 com a interrupção desarmada, o
  `enable` dispararia na hora. Hoje a ordem é a mesma e a medição de 22 mA mostra que não acontece;
  o teste 3b prova.
- C6 que reinicia sozinho enquanto dorme pode dar borda no G14 → ACORDAR → falha → FALHOU → Wi-Fi
  faz a subida fria. Igual a hoje.
- Gerente travado de verdade: as vagas abandonadas acabam e o LIGAR do Wi-Fi dá PRAZO. O aparelho
  já estaria preso de qualquer jeito.

## 7. Bateria única de aceitação (o trabalho só fecha com tudo verde)

1. As 4 variantes no servidor; boot com `LIGAR por 'wifi' -> OK`; `tarefas`: c6enlace ≥ 2000 B
   livres, c6sono com folga.
2. `c6 laco 200` com ping do PC: 200 ok, falhas 0, recuperações do SDMMC 0, `mem delta` ~0.
3. Cada fonte de despertar gera **um** ACORDAR, sem PRAZO, com quem pediu no log: ping do PC
   (`'G14'`), pacote do P4 (`'tiT'`), RPC do console, `wifi desligar` (`'wifi'`), BLE ligar, tela
   acesa (`'c6sono'`).
   - 3b. Depois de `c6 dormir`, sem tráfego e com a tela apagada: nenhum ACORDAR por `'G14'` nos
     30 s seguintes (não há borda guardada).
4. Concorrência: `c6 laco 50` + `ble ligar`/`ble desligar` + ping + `wifi procurar` ao mesmo tempo;
   e de novo com o sono automático ligado e a tela apagada (automático × console). Nenhum PRAZO,
   rst, WDT ou pânico.
5. `c6 teste falhar`: falhas +1, sono pausado, Wi-Fi volta sozinho (LIGAR frio).
6. 30 min de sono automático com ping a cada 10 s: o automático nunca dorme menos de 5 s depois de
   acordar (carimbos ACORDAR → DORMIR no log); "CEDO" pode aparecer, PRAZO não. O mínimo vale só
   para o automático: o console dorme sempre.
7. Roteador desligado 20 s e religado: reconecta (precisa do usuário).
8. Música tocando e pendrive copiando durante o `c6 laco 50`: sem engasgo.
9. Uma noite na bateria: `energia ensaio comecar 60 1` ≈ 22 mA (±2) e nenhum reinício.
10. Aparelho devolvido como o usuário usa: sono automático LIGADO, Wi-Fi com IP, BLE parado.

## 8. Ordem de trabalho
1. ~~Consultor-opus confere~~ (feito, 28/11).
2. executor-sonnet implementa (gerente, sono, comentários).
3. audit confere o diff contra esta spec.
4. Com o OK do usuário: commit + push → pipeline (4 variantes) → gravar o berry → bateria da
   seção 7 (serial-tab5 executa). Defeito achado: conserto no mesmo trabalho (commit de conserto
   logo em seguida, sem "passo novo").
5. Atualizar `docs/ADR-001-enlace-c6.md` (ADR fechado) e `HISTORICO_CONTA2.md`; commit com o OK do
   usuário.

Saldo esperado: sono −120 a −160 linhas, gerente +40 a +60.
