# ADR-001 passo 6b2c — especificação (consultor-opus, 27/11/2026)

O 6b2c foi dividido em dois commits:
- **6b2c1 (este, em detalhe):**
  - o ACORDAR passa a poder ser pedido sem esperar (sem vaga, no máximo um na fila);
  - o `usar()` fica sem acordador: pede o ACORDAR sem esperar e acompanha o estado;
  - sys_evt e tiT nunca esperam o enlace;
  - os RPCs do tratador de eventos do Wi-Fi vão para a tarefa do Wi-Fi;
  - as `falhas` passam a ser contadas pelo aviso do gerente;
  - sai o acordador (gerente e sono).
- **6b2c2 (próximo, esboço no fim):**
  - saem o `s_trava` e o `religar` do sono;
  - a tarefa c6sono pede o ACORDAR sem esperar;
  - a regra dos 5 s vai para dentro do gerente;
  - o G14 passa a ser armado e desarmado pelos avisos.

Linhas citadas: commit 8900c96.

## 6b2c1 — Gerente (`main/hal/tab5_c6_enlace.hpp/.cpp`)

1. `.hpp`, enum de respostas: acrescentar no FIM (depois de `TAB5_C6_ENLACE_C6_MUDO`):
```c
  TAB5_C6_ENLACE_SEM_ESPERA,       // usar() de tarefa que nao pode esperar (sys_evt, tiT) com o enlace fora de
                                   // DE_PE: nao contou; se dormia, o ACORDAR foi pedido sem esperar
```
   No `.cpp`, `tab5_c6_enlace_resposta_texto`: `case TAB5_C6_ENLACE_SEM_ESPERA: return "SEM_ESPERA";`.

2. `.hpp`: apagar as linhas 100-102 (`tab5_c6_enlace_acordador_fn` e `tab5_c6_enlace_definir_acordador`). Acrescentar, logo depois de `tab5_c6_enlace_pedir_acordar`:
```c
// ACORDAR SEM ESPERAR (passo 6b2c1): poe um ACORDAR na fila e volta na hora, sem vaga e sem resposta.
// Ha no maximo UM desses na fila: se ja ha um pendente (ou em execucao), so volta true. false = sem
// gerente, chamado de dentro do gerente, ou fila cheia (tente de novo depois). O resultado chega pelo
// estado (DE_PE / FALHOU) e pelos avisos (ACORDOU / PERDIDO). De qualquer tarefa; NUNCA de ISR.
bool tab5_c6_enlace_acordar_sem_esperar(bool c6_chamou);
```

3. `.hpp`: trocar o comentário do `usar` (linhas 89-94) por:
```c
// USO POR REFERENCIA. usar(): se o enlace esta DE_PE soma 1 e volta OK na hora. Se o C6 dorme, pede o
// ACORDAR sem esperar (tab5_c6_enlace_acordar_sem_esperar) e espera o gerente chegar a DE_PE por ate
// 'prazo_ms'; SUBINDO/DESCENDO: so espera. FALHOU/DESLIGADO: SEM_ENLACE na hora.
// OK = contou (chamar soltar() uma vez). DE_DENTRO = tarefa do gerente ou eh_auto_init: passa SEM
// contar e SEM esperar. SEM_ESPERA = sys_evt ou tiT com o enlace fora de DE_PE: nao contou, nao esperou.
// SEM_ENLACE/PRAZO/SEM_GERENTE = nao contou.
// Bloqueia (menos em sys_evt/tiT): nunca de ISR, evento do esp_hosted, nem segurando a trava do SDMMC.
```
   Atualizar também o cabeçalho do `.hpp` (linhas 18-21): acrescentar "sys_evt e tiT nunca esperam: o usar() devolve SEM_ESPERA nelas (passo 6b2c1)".

4. `.cpp`: apagar `s_acordador` (linhas 52-53) e `tab5_c6_enlace_definir_acordador` (linha 625).

5. `.cpp`, estáticos novos, junto de `s_usos`:
```cpp
// ACORDAR sem esperar (passo 6b2c1): true = ha um na fila ou em execucao (no maximo um).
static std::atomic<bool> s_acordar_na_fila{false};
// Vezes que sys_evt/tiT pediram o enlace fora de DE_PE (sob s_mux, para o resumo).
static uint32_t s_sem_espera = 0;
```

6. `.cpp`, `tab5_c6_enlace_iniciar` (linha 640): a fila passa a `xQueueCreate(N_VAGAS + 1, sizeof(msg_t))`, com o comentário "+1: o ACORDAR sem esperar (no maximo um) nunca disputa lugar com os pedidos com vaga".

7. `.cpp`, função nova (depois de `tab5_c6_enlace_pedir_acordar`):
```cpp
bool tab5_c6_enlace_acordar_sem_esperar(bool c6_chamou)
{
  if (!s_fila || sou_eu()) { return false; }
  bool livre = false;
  // Ja ha um na fila (ou em execucao): ele serve a todos.
  if (!s_acordar_na_fila.compare_exchange_strong(livre, true)) { return true; }
  msg_t m = { (uint8_t)TAB5_C6_ENLACE_ACORDAR, (int8_t)-1, (uint8_t)(c6_chamou ? 1 : 0), {} };
  strlcpy(m.quem, pcTaskGetName(nullptr), sizeof(m.quem));
  if (xQueueSend(s_fila, &m, 0) != pdTRUE) { s_acordar_na_fila = false; return false; }
  portENTER_CRITICAL(&s_mux); ++s_pedidos; portEXIT_CRITICAL(&s_mux);
  return true;
}
```

8. `.cpp`, `vTarefa` (linhas 463-492):
   - Logo depois de `const auto r = executar(m);`: `if (m.vaga < 0) { s_acordar_na_fila = false; }`. A bandeira é limpa DEPOIS de executar: quem pede durante a execução não põe outro na fila, porque o resultado aparece no estado.
   - No ESP_LOGI, o texto fica `"%s por '%s'%s -> %s em %lu ms (estado %s)"`, e o 3º argumento é `m.vaga < 0 ? " (sem esperar)" : ""`.
   - Trocar `responder(m.vaga, r);` por `if (m.vaga >= 0) { responder(m.vaga, r); }`.
   - Os avisos ACORDOU/PERDIDO saem igual (os dados levam `c6_chamou` e `pedido`).

9. `.cpp`, ajudante novo (perto de `de_dentro`):
```cpp
// Tarefas que NUNCA podem esperar o enlace (ADR): a de eventos do sistema (sys_evt: todo evento do IDF
// e do esp_hosted passa por ela) e a do lwIP (tiT). So consultada fora do caminho rapido (sem DE_PE).
static bool tarefa_nao_espera(void)
{
  const char* n = pcTaskGetName(nullptr);
  return strcmp(n, "sys_evt") == 0 || strcmp(n, "tiT") == 0;
}
```

10. `.cpp`, `tab5_c6_enlace_usar` (linhas 572-594) inteiro:
```cpp
tab5_c6_enlace_resposta_t tab5_c6_enlace_usar(uint32_t prazo_ms)
{
  if (!s_fila)     { return TAB5_C6_ENLACE_SEM_GERENTE; }
  if (de_dentro()) { return TAB5_C6_ENLACE_DE_DENTRO; }   // a subida e as features FAZEM o enlace: nao o usam
  if (tab5_c6_enlace_tentar_usar()) { return TAB5_C6_ENLACE_OK; }   // o caminho de sempre
  // sys_evt e tiT nunca esperam: sem DE_PE so pedem o ACORDAR (se dormia) e voltam.
  if (tarefa_nao_espera()) {
    if (tab5_c6_enlace_estado() == TAB5_C6_ENLACE_DORMINDO) { tab5_c6_enlace_acordar_sem_esperar(false); }
    portENTER_CRITICAL(&s_mux); ++s_sem_espera; portEXIT_CRITICAL(&s_mux);
    return TAB5_C6_ENLACE_SEM_ESPERA;
  }
  const uint32_t t0 = tab5_agora_ms();
  for (;;) {
    if (tab5_c6_enlace_tentar_usar()) { return TAB5_C6_ENLACE_OK; }
    const auto e = tab5_c6_enlace_estado();
    if (e == TAB5_C6_ENLACE_DESLIGADO || e == TAB5_C6_ENLACE_FALHOU) { return TAB5_C6_ENLACE_SEM_ENLACE; }
    // DORMINDO: pede o ACORDAR sem esperar (no maximo um na fila; repetir e barato). Fila cheia:
    // tenta de novo na proxima volta. O DORMINDO passageiro de um ACORDAR em curso cai no "ja ha um".
    if (e == TAB5_C6_ENLACE_DORMINDO) { tab5_c6_enlace_acordar_sem_esperar(false); }
    if (tab5_agora_ms() - t0 >= prazo_ms) {
      portENTER_CRITICAL(&s_mux); ++s_prazos; portEXIT_CRITICAL(&s_mux);
      ESP_LOGW(TAG, "usar sem enlace em %lu ms (estado %s)", (unsigned long)prazo_ms, tab5_c6_enlace_estado_texto(e));
      return TAB5_C6_ENLACE_PRAZO;
    }
    vTaskDelay(pdMS_TO_TICKS(10));   // o gerente esta no meio de um pedido
  }
}
```

11. `.cpp`, `tab5_c6_enlace_resumo`: nos dois `snprintf`, acrescentar `"; sem espera %lu"` no fim, com `(unsigned long)s_sem_espera`. O comentário de exemplo no `.hpp` (linha 135) ganha o mesmo final.

## 6b2c1 — Sono (`main/hal/tab5_c6_sono.cpp`)

12. Apagar `acordar_para_uso` (linhas 553-563) e, em `preparar`, a linha 607 (`tab5_c6_enlace_definir_acordador(...)`).

13. `antes_do_rpc` (linhas 324-334) fica assim:
```cpp
static bool antes_do_rpc(int32_t msg_id)
{
  if (enlace_dormindo()) {
    char caminho[32];
    snprintf(caminho, sizeof(caminho), "consulta ao C6 (RPC %ld)", (long)msg_id);
    anotar_pedido(caminho);
  }
  const tab5_c6_enlace_resposta_t r = tab5_c6_enlace_usar(PRAZO_RPC_ENLACE_MS);
  // sys_evt/tiT: o gerente nao deixa esperar. O RPC segue e falha sozinho (devolver erro aqui vazaria
  // o pedido). Depois do 6b2c1 isto nao deveria aparecer: se aparecer, o msg_id diz quem e.
  if (r == TAB5_C6_ENLACE_SEM_ESPERA) {
    ESP_LOGW(TAG, "RPC %ld da tarefa '%s' sem o enlace de pe - essa tarefa nao pode esperar",
             (long)msg_id, pcTaskGetName(nullptr));
  }
  return r == TAB5_C6_ENLACE_OK;
}
```
   No comentário da PORTA DO RPC (linhas 315-321), acrescentar: "sys_evt e tiT nunca esperam (SEM_ESPERA, passo 6b2c1); quem acorda o C6 para o RPC e o proprio usar(), pedindo o ACORDAR sem esperar (o acordador saiu)".

14. **`falhas` pelo aviso** (pendência do 6b2b):
   - em `falha_ao_remontar` (linha 421), apagar `s_falhas.fetch_add(...)`;
   - no ouvinte, no `case TAB5_C6_ENLACE_AVISO_PERDIDO`, antes do `if` do `s_pausado`:
```cpp
      // Falha = o enlace se perdeu num ACORDAR (o C6 nao voltou) ou numa FALHA declarada pelo sono.
      // DESLIGAR nao e falha. Conta UMA vez por queda (PERDIDO e 1x por queda).
      if (d->pedido == TAB5_C6_ENLACE_ACORDAR || d->pedido == TAB5_C6_ENLACE_FALHA) {
        s_falhas.fetch_add(1, std::memory_order_relaxed);
      }
```
   O ACORDAR sem esperar que falha (vindo do `usar()`, sem `religar`) agora também conta. O caso "assíncrono falhou e depois o `religar` recebe RECUSADO" chama `falha_ao_remontar(declarar=true)`, que pede uma FALHA. Como o gerente já está em FALHOU, não sai PERDIDO de novo e a falha não é contada duas vezes.

15. **G14 desarmado pelos avisos.** Antes, só o `religar` desligava a interrupção. Agora o C6 pode ser acordado pelo `usar()`, sem passar pelo `religar`. No ouvinte, nos `case` ACORDOU, PERDIDO e DE_PE, primeira linha: `gpio_intr_disable(PINO_C6_CHAMA);`. Isso só mexe em registrador (não espera nada) e pode rodar na tarefa do gerente. Atualizar o comentário do ouvinte para "so atomicos e o desarme do G14".

16. Em `tab5_c6_sono.hpp`, campo `falhas`: comentário `// enlaces perdidos num ACORDAR ou numa FALHA declarada (pelo aviso PERDIDO)`.

## 6b2c1 — Wi-Fi (`main/hal/tab5_wifi.cpp`): nenhum RPC na sys_evt

17. `comando_t` (linha 54): acrescentar `CMD_CONECTAR` no fim do enum.

18. Antes do `ao_evento` (perto da linha 770):
```cpp
// PEDIDOS DO TRATADOR DE EVENTOS (passo 6b2c1). O ao_evento roda na sys_evt, que NUNCA pode esperar o
// enlace (ADR): nada de RPC la. Ele so marca a bandeira e acorda a tarefa do Wi-Fi (espera 0). A
// bandeira e o pedido de verdade: fila cheia, a tarefa a ve na proxima volta.
static std::atomic<bool> s_conectar_pendente{false};    // STA_START com MODO_CONECTAR: falta o connect
static std::atomic<bool> s_reconectar_pendente{false};  // queda: reconectar depois de 1 s
static void pedir_a_tarefa(std::atomic<bool>& bandeira, comando_t c)
{
  if (bandeira.exchange(true)) { return; }   // ja pedido: o item ja esta na fila
  if (s_fila) { xQueueSend(s_fila, &c, 0); }
}
```

19. `ao_evento`:
   - STA_START (linha 781): trocar `esp_wifi_connect();` por `pedir_a_tarefa(s_conectar_pendente, CMD_CONECTAR);   // o connect (RPC) e da tarefa do Wi-Fi`. A linha `s_estado = TAB5_WIFI_CONECTANDO;` fica.
   - STA_DISCONNECTED (linhas 834-835): trocar as duas linhas por `pedir_a_tarefa(s_reconectar_pendente, CMD_RECONECTAR);`. Sai o "fila cheia: connect na hora". O comentário "NAO DORME AQUI" (linhas 830-833) ganha: "nem faz RPC (passo 6b2c1)".
   - Comentário no topo do `ao_evento`: "REGRA (6b2c1): nenhum esp_wifi_*/RPC aqui; a sys_evt nunca espera o enlace".

20. Funções novas, logo depois de `uso_radio_t` (linha ~1192):
```cpp
// O connect pedido pelo STA_START (ver pedir_a_tarefa). Pode ter mudado desde o evento (desligar, so
// radio, enlace caiu): so conecta quem ainda quer.
static void tratar_conectar(void)
{
  if (!s_conectar_pendente.exchange(false)) { return; }
  if (!s_pilha_de_pe || s_modo != MODO_CONECTAR || s_estado != TAB5_WIFI_CONECTANDO) { return; }
  uso_radio_t uso;   // ver uso_radio_t
  esp_wifi_connect();
}
// A reconexao depois de uma queda: a pausa de 1 s entre tentativas (o roteador recusou, o sinal
// piscou), fora da tarefa de eventos. Se nesse meio tempo pediram para descer, nao reconecta.
static void tratar_reconectar(void)
{
  if (!s_reconectar_pendente.exchange(false)) { return; }
  vTaskDelay(pdMS_TO_TICKS(1000));
  if (s_modo == MODO_CONECTAR && s_estado == TAB5_WIFI_CONECTANDO) {
    uso_radio_t uso;   // ver uso_radio_t
    esp_wifi_connect();
  }
}
```

21. `vTaskWifi`:
   - depois de `repor_se_preciso();` (linha 1501): `tratar_conectar(); tratar_reconectar();`;
   - o ramo `CMD_RECONECTAR` (linhas 1514-1523) vira `else if (c == CMD_RECONECTAR) { tratar_reconectar(); }`;
   - acrescentar `else if (c == CMD_CONECTAR) { tratar_conectar(); }`. **OBRIGATÓRIO: ANTES do `else { tratar_desligar(); }` final.** Sem esse ramo, todo STA_START desligaria o Wi-Fi.

## 6b2c1 — Console e ADR

22. `main/console/console_rede.cpp:530`: `char gerente[160]` passa a `char gerente[200]` (o resumo ganhou "sem espera N").
23. `docs/ADR-001-enlace-c6.md`, linha 138: trocar por
```
     - **6b2c**: dividido em 6b2c1 e 6b2c2.
       - [ ] **6b2c1**: ACORDAR sem esperar (sem vaga, no maximo um na fila); `usar()` sem acordador; sys_evt e tiT nunca esperam (SEM_ESPERA); o `ao_evento` do Wi-Fi sem RPC (connect e reconexao na tarefa do Wi-Fi); `falhas` pelo aviso PERDIDO. Sai o acordador.
       - [ ] **6b2c2**: a tarefa c6sono pede o ACORDAR sem esperar; regra dos 5 s no gerente; G14 armado pelo aviso DORMIU; saem o `s_trava` e o `religar` do sono.
```

## O que sai no 6b2c1
- `tab5_c6_enlace_acordador_fn`, `tab5_c6_enlace_definir_acordador`, `s_acordador`.
- `acordar_para_uso` (sono) e o aviso "uso do enlace pedido com a trava do sono na mao".
- Todo RPC no `ao_evento`: o `esp_wifi_connect` do STA_START e o "fila cheia: connect na hora" da queda.
- A contagem de `falhas` em `falha_ao_remontar`.

## Quem espera quem (depois do 6b2c1)
| Tarefa | Espera o gerente? | Observação |
|---|---|---|
| sys_evt | NUNCA | `ao_evento` sem RPC; RPC de tratador do IDF sem DE_PE recebe SEM_ESPERA (segue e falha sozinho) |
| tiT | NUNCA | tx: `tentar_usar` + aviso ao c6sono (igual); RPC, se houver, recebe SEM_ESPERA |
| c6enlace (gerente) | — | não espera ninguém de fora; ouvintes: atômicos, `xQueueSend(...,0)`, `gpio_intr_disable` |
| wifi | sim, com prazo | LIGAR (20 s) e `usar` (20 s, sondando a cada 10 ms); o gerente nunca espera o Wi-Fi |
| c6sono / console | sim, com prazo | ainda com o `s_trava` (6b2c2); o `usar()` não pega mais o `s_trava`: some o ciclo usar → s_trava → gerente |
| pool (BLE etc.) | sim, com prazo | sem mudança |

Travas do SD (commit 6d9e426): ordem trava tab5 → `s_transacao`. A `s_transacao` só é pega dentro do wrap de `sdmmc_host_do_transaction` e do `tab5_sd_controlador_reiniciar`. Nenhum desses chama o gerente. Continua a regra: ninguém chama `usar`/`pedir`/`acordar_sem_esperar` segurando a trava tab5. O gerente pega a trava tab5 no `subir` e a `s_transacao` só entra por dentro dela, então a ordem é respeitada.

## Riscos do 6b2c1
- **Tratadores do IDF/esp_hosted na sys_evt que fazem RPC** (por exemplo, MAC no STA_START do netif). Se o enlace estiver fora de DE_PE, recebem SEM_ESPERA e o RPC falha sozinho. Olhar no log o W "da tarefa 'sys_evt' sem o enlace de pe" e o tempo (pelo carimbo) até a linha seguinte da sys_evt. Se passar de 1 s, anotar o msg_id para o 6b2c2.
- **O `else` final do `vTaskWifi`** (item 21): sem o ramo CMD_CONECTAR, o Wi-Fi desliga a cada STA_START.
- **Connect duplo:** `tratar_roteador` e o `tratar_trocar` com o rádio parado já conectam, e o STA_START pede outro connect logo depois (antes era quase simultâneo, pela sys_evt). Olhar se aparece "caiu, tentativa" logo depois de "voltando ao roteador" ou "trocando para".
- **Regra dos 5 s:** a nota do 6b2b ("só o sono pede ACORDAR, com a trava") deixa de valer, porque o `usar()` agora pede sem a trava. Sobra uma brecha de poucos ms: o gerente já marcou DE_PE e o ouvinte ainda não gravou `s_acordou_ms`. O automático pode dormir logo depois de acordar. O efeito é benigno (quem pediu pede de novo) e fecha no 6b2c2.
- **G14:** se o ACORDAR sem esperar terminar antes de o `dormir()` armar a interrupção, ela fica armada com o enlace de pé. É inofensivo (a c6sono vê que não está dormindo e não faz nada) e fecha no 6b2c2.
- **Bandeira presa:** `s_acordar_na_fila` só fica true se a mensagem se perder. O envio que falha desfaz a bandeira e o gerente a limpa depois de executar. Sintoma, se acontecer: "usar sem enlace em 20000 ms (estado DORMINDO)".
- **Fila:** N_VAGAS+1 lugares. O assíncrono nunca disputa com os pedidos com vaga.

## Testes no aparelho (6b2c1)
0. Pipeline: 4 variantes ok; gravar o berry.
1. Boot: `LIGAR por 'wifi' -> OK` (~1,9 s); `c6 sono` "acordado", falhas 0, gerente "... sem espera 0".
2. `c6 dormir` → `wifi desligar`: no log, `ACORDAR por 'wifi' (sem esperar) -> OK`, "reposicao depois do acordar feita", "WiFi desligado". Nenhum "enlace de volta" do c6sono (não passou pelo religar). Depois `wifi ligar`: IP em ~8 s. Repetir 3×.
3. Dormir + ping do PC: `ACORDAR por 'c6sono' -> OK` (religar, ainda síncrono); pelo C6 ou pelo P4 +1.
4. `c6 laco 50` e depois `c6 laco 200`, com ping: tudo ok, falhas 0, "recuperacoes 0" do SDMMC. Nenhum "da tarefa 'sys_evt'", "PRAZO", "usar sem enlace", rst, WDT ou pânico. Linhas "(sem esperar)" são aceitáveis.
5. Reconexão pela tarefa: com IP, desligar o roteador ~20 s e religar. Esperado: "caiu, tentativa n/6" a cada ~1 s + tentativa e IP de volta (prova o CMD_RECONECTAR). `wifi desligar` / `wifi ligar` com uma rede só: conecta (prova o STA_START → CMD_CONECTAR quando o caminho passa por ele).
6. BLE ligado com o C6 dormindo: `ACORDAR por '<tarefa do pool>' (sem esperar) -> OK`, usos 1; `c6 dormir` → "em uso"; BLE desligado → usos 0.
7. `c6 teste falhar`: exatamente 1 "enlace com o C6 perdido"; `c6 sono` falhas **+1** (não +2); "pausado neste boot"; IP de volta em ~50 s. Variante 7b: armar o teste, `c6 dormir`, depois `wifi desligar` (o ACORDAR assíncrono do Wi-Fi é que falha). Esperado: falhas +1, o `uso_radio_t` loga "radio sem referencia" uma vez e NÃO espera 20 s (SEM_ENLACE na hora: olhar os carimbos).
8. `c6 sono auto ligar`, tela apagada 10 min com ping a cada ~4 s: só ciclos normais; nenhum PRAZO; "sem espera" no resumo perto de 0.
9. `mem marca` antes e `mem delta` no fim: ~0. Pilha "c6enlace" ≥ 2000 B livres.

## 6b2c2 (próximo; esboço, especificar depois de provado o 6b2c1)
- **c6sono:** a `vTarefa`, com o C6 dormindo e (`s_p4_quer` ou G14), faz `gpio_intr_disable` e `tab5_c6_enlace_acordar_sem_esperar(chamou || G14)` e segue. Nada de `s_trava` nem espera. O log "enlace de volta" sai do gerente (linha ACORDAR).
- **`tab5_c6_sono_acordar()`** (console, laço): sem trava. Se dormindo, `pedir_acordar(false, 30000)`. PRAZO/SEM_GERENTE → `falha_ao_remontar(declarar=true)`.
- **Regra dos 5 s no gerente:**
  - `tab5_c6_enlace_pedir_dormir(uint32_t minimo_de_pe_ms, uint32_t prazo_ms)`;
  - campo novo em `msg_t`;
  - `s_de_pe_desde_ms`, gravado no `subir()` ANTES de `s_estado = DE_PE`;
  - resposta nova `CEDO`;
  - o automático passa 5000 e o console 0.
- **G14 armado pelo aviso DORMIU**, na tarefa do gerente, antes do responder: limpar as notificações da c6sono, `s_c6_chamou = false`, `gpio_intr_enable`. Se `s_p4_quer` estiver de pé, refazer o aviso.
- **Saem** o `s_trava`, o `religar`, o mutex do `preparar` e o desvio de `falha_ao_remontar` no DORMIR sem resposta (o DORMIR com PRAZO continua declarando FALHA).
- **Testes:** os do 6b2c1, mais 30 min de sono automático com ping a cada 3-6 s (nunca "enlace desmontado" menos de 5 s depois de um ACORDAR OK).
