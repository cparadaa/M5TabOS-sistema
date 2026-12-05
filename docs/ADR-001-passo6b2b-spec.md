# ADR-001 passo 6b2b — especificação (consultor-opus, 27/11/2026)

Objetivo: o sono segue o gerente. Some o `s_estado` do sono (lê o estado do gerente, comparação
exata) e as estatísticas de dormir/acordar passam a ser contadas no ouvinte dos avisos.
`falhas`, `s_pausado` (fora o caso PERDIDO abaixo), `s_trava`, acordador e `religar` ficam: saem no 6b2c.
Linhas citadas = `main/hal/tab5_c6_sono.cpp` no commit 36e33cc.

## Gerente (`tab5_c6_enlace.hpp/.cpp`)

1. Enum de avisos ganha `TAB5_C6_ENLACE_AVISO_DORMIU` (DORMIR OK, DE_PE -> DORMINDO).
2. Ouvinte recebe os dados do pedido:
```c
typedef struct {
  tab5_c6_enlace_pedido_t pedido;
  tab5_c6_enlace_estado_t antes;    // estado quando o pedido comecou
  bool     c6_chamou;               // ACORDAR: true = o C6 pulsou o G14
  uint32_t duracao_ms;              // tempo do pedido NO gerente (sem a fila)
} tab5_c6_enlace_aviso_dados_t;
typedef void (*tab5_c6_enlace_ouvinte_fn)(tab5_c6_enlace_aviso_t aviso, const tab5_c6_enlace_aviso_dados_t* dados);
```
3. `vTarefa` (~463-486): medir `dur = tab5_agora_ms() - t0` uma vez depois do `executar` (usar no
   log também); montar `dados = { pedido, antes, m.chamado != 0, dur }`; `avisar(a, &dados)`;
   antes do `responder`: `if (pedido == DORMIR && r == OK) avisar(AVISO_DORMIU, &dados);`
4. Ouvintes do Wi-Fi (`tab5_wifi.cpp:~1585`) e BLE (`tab5_ble.cpp:~415`): só a assinatura nova
   (parâmetro sem nome); ignoram DORMIU.

## Sono (`tab5_c6_sono.cpp/.hpp`)

5. Sai `s_estado` e `s_est`. Ajudantes:
```cpp
static inline bool enlace_dormindo(void) { return tab5_c6_enlace_estado() == TAB5_C6_ENLACE_DORMINDO; }
static inline bool enlace_de_pe(void)    { return tab5_c6_enlace_estado() == TAB5_C6_ENLACE_DE_PE; }
```
   `== DORMINDO` -> `enlace_dormindo()` (265, 276, 293, 320, 484, 540, 545, 548, 680);
   `== / != ACORDADO` -> `enlace_de_pe()` (485, 488, 528, 614). Na 488 o texto pode usar
   `tab5_c6_enlace_estado_texto`. NUNCA traduzir SUBINDO para "dormindo" nesses pontos (pacote no
   LIGAR viraria ACORDAR -> RECUSADO -> FALHA). Atualizar comentário 318-319 (gerente marca FALHOU sozinho).
6. `falha_ao_remontar` (411-427): sai toda escrita de estado; fica `++falhas`, `s_pausado = true`, log, FALHA se `declarar`.
7. `religar` (436-459): saem 442 e 452-455; log com duração medida ali.
8. `tab5_c6_sono_dormir` (603-674): saem 659-661. Depois de limpar notificações:
```cpp
if (s_tarefa) {
  xTaskNotifyStateClear(s_tarefa);
  ulTaskNotifyValueClear(s_tarefa, UINT32_MAX);
  // Pacote entre o gerente marcar DORMINDO e aqui ja pediu o religar (s_p4_quer): refaz o aviso.
  if (s_p4_quer.load()) { xTaskNotifyGive(s_tarefa); }
}
```
   Na 614 conferir `enlace_de_pe()` ("o enlace nao esta de pe"). Versão interna
   `dormir(motivo, tam, bool do_automatico)`; pública chama com false, `automatico()` (510) com true.
   OBRIGATÓRIO, sob a `s_trava`, logo depois de conferir DE_PE:
```cpp
if (do_automatico && tab5_agora_ms() - s_acordou_ms.load() < DEPOIS_ACORDAR_MS) {
  xSemaphoreGive(s_trava); return nao("acordou ha menos de 5 s");
}
```
9. `.hpp`: `TAB5_C6_SONO_MUDANDO` no FIM do enum. Estado para fora:
```cpp
static tab5_c6_sono_t estado_para_fora(tab5_c6_enlace_estado_t e) {
  switch (e) {
    case TAB5_C6_ENLACE_DE_PE:    return TAB5_C6_SONO_ACORDADO;
    case TAB5_C6_ENLACE_DORMINDO: return TAB5_C6_SONO_DORMINDO;
    case TAB5_C6_ENLACE_SUBINDO:
    case TAB5_C6_ENLACE_DESCENDO: return TAB5_C6_SONO_MUDANDO;
    default:                      return TAB5_C6_SONO_FALHOU;   // FALHOU ou DESLIGADO
  }
}
```
   Console `main/console/console_rede.cpp:~498`: `N[]` ganha 4ª frase "subindo ou descendo (o
   gerente esta no meio de um pedido)"; 3ª vira "sem enlace (FALHOU ou ainda nao subiu) - o Wi-Fi
   tenta de novo sozinho (ou 'wifi ligar')".
10. Estatísticas em atômicos:
```cpp
static std::atomic<uint32_t> s_entradas{0}, s_pelo_p4{0}, s_pelo_c6{0}, s_falhas{0};
static std::atomic<uint32_t> s_ultimo_religar_ms{0}, s_dormindo_ms{0};
static std::atomic<uint32_t> s_dormiu_em{0};     // inicio do sono em curso; 0 = nao conta
static std::atomic<uint32_t> s_acordou_ms{0};
static std::atomic<bool>     s_janela_fechada{false};
```
   Ouvinte (só atômicos, sem log):
```cpp
static void somar_sono(uint32_t agora) {
  const uint32_t desde = s_dormiu_em.exchange(0);
  if (desde) { s_dormindo_ms.fetch_add(agora - desde, std::memory_order_relaxed); }
}
static void ao_aviso_do_enlace(tab5_c6_enlace_aviso_t a, const tab5_c6_enlace_aviso_dados_t* d) {
  const uint32_t agora = tab5_agora_ms();
  switch (a) {
    case TAB5_C6_ENLACE_AVISO_DORMIU:
      s_entradas.fetch_add(1, std::memory_order_relaxed);
      s_dormiu_em = agora ? agora : 1; break;
    case TAB5_C6_ENLACE_AVISO_ACORDOU:
      somar_sono(agora);
      (d->c6_chamou ? s_pelo_c6 : s_pelo_p4).fetch_add(1, std::memory_order_relaxed);
      s_ultimo_religar_ms = d->duracao_ms;
      s_acordou_ms = agora; break;
    case TAB5_C6_ENLACE_AVISO_PERDIDO:
      somar_sono(agora);
      if (d->antes == TAB5_C6_ENLACE_DORMINDO) { s_pausado = true; } break;
    case TAB5_C6_ENLACE_AVISO_DE_PE:   // subida fria: C6 resetado, janela ESP-NOW aberta
      s_acordou_ms = agora; s_janela_fechada = false; break;
  }
}
```
   `falhas` continua contada em `falha_ao_remontar`. `ultimo_religar_ms` agora sem a fila (anotar no .hpp).
   `tab5_c6_sono_estado()`: `estado = estado_para_fora(tab5_c6_enlace_estado())`; copia os atômicos;
   `dormindo_ms = s_dormindo_ms + (s_dormiu_em ? agora - s_dormiu_em : 0)`.

## Riscos
- Ouvinte roda na tarefa do gerente: só atômicos, sem log/espera.
- Regra dos 5 s depois de acordar: só fica certa com o item 8 (conferência sob a trava).
- Sob a `s_trava`, `enlace_dormindo()` é confiável (só o sono pede ACORDAR, com a trava).
- ISR G14: sem mudança.

## Testes no aparelho
0. Pipeline: 4 variantes. 1. Boot: `c6 sono` "acordado", contadores 0.
2. `c6 dormir`, `c6 sono` 2× (tempo desmontado cresce); `c6 acordar`: pelo P4 +1, religar ~600 ms.
3. Dormir + ping do PC: pelo C6 +1. 4. `c6 laco 50/200`: tudo OK, desmontado +N, P4+C6 = +N, falhas 0.
5. `c6 teste falhar`: falhas +1, "pausado neste boot", IP volta, tempo desmontado para.
6. Com `c6 sono auto ligar`: nunca "enlace desmontado" < 5 s depois de "enlace de volta".
7. `dormir → wifi desligar → wifi ligar` (prova do 6b2a continua). 8. `mem delta` ~0.
