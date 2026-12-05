# ADR-004: Gerente de energia (repouso, sono leve, clock, pedidos)

**Status:** Aceito; fase 1 FEITA (03/12/2026: f7aa969, 0092176; pipeline 991); fase 2 implementada (03/12/2026), aguardando bateria completa
**Data:** 02/12/2026
**Decisores:** usuário (dono do projeto); análise do consultor-opus (CONTA 1)
**Origem:** `docs/MAPA-SISTEMA.md` seções 3 e 7 (fase 2 da proposta de gerentes).

## Contexto

Cinco mecanismos decidem a energia, cada um com donos diferentes:
1. **Repouso da tela** (`kernel/core.cpp` repouso_entrar/acordar/volta) — avisa só USB, câmera e o app.
2. **Recursos "não durma"** (`kernel/recursos.cpp`, `sistema_recurso` → `aplicar()`).
3. **Travas do PM** espalhadas ('economia' em `core_energia.cpp`; pendrive, vídeo, h264 com CPU máx;
   `esp_pm_configure` em 3 lugares de `hal/tab5_power.cpp`: aplicar, ajustar_teto, sono_leve).
4. **Sono do C6** em duas políticas (`hal/tab5_c6_sono` automático + `services/tab5_wifi_cochilo`).
5. **Perfil do app** (`tab5_power_aplicar`, chamado por `core_apps` e `reaplicar_perfil`).

E 10 módulos consultam `tab5_power_em_repouso()` por conta própria.

**Simplificação importante (conferida):** acordado, o clock é fixo em 360 MHz (`faixa_segura` iguala
piso e teto, `tab5_power.cpp:45`) e sem sono leve (`tab5_power.hpp:131`). Toda a disputa de energia
acontece **no repouso** (teto 180 MHz, clock 40-180, sono leve).

**Bugs confirmados no código** (do mais certo ao mais latente):
- **B1 — `usb ligar` com a tela apagada não religa os 5V** (provável causa do achado de 02/12):
  `tab5_usb_ligar` (`services/tab5_usb.cpp:647-656`) só chama `sistema_perfil_mudou()`; em repouso o
  perfil fica para depois (`fundo.cpp:826`) e, mesmo aplicado, não religaria porque `s_cortado` segue
  verdadeiro (`core_energia.cpp:159`). Enquanto isso a porta "segura" 10 s sem 5V (os "22 de 22:
  prazo vencido sem aparelho"). Prova: `usb ligar` em repouso + `i2c trilhos` (0x44 bit3 desligado).
- **B2 — perfil aplicado em repouso desfaz o repouso:** `tab5_power_aplicar` (`tab5_power.cpp:113-177`)
  faz `esp_pm_configure(360/360, sem sono)` e `setBrightness` (acende a luz), sem atualizar
  `s_teto_mhz`/`s_sono_leve` — depois o `sono_leve(true)` sai cedo achando que já está ligado.
  Reconfigurar o PM com sono leve ativo já travou o aparelho (`core.cpp:205-209`). Sem guarda em:
  `console_tela.cpp:423`, `core_radios.cpp:126`, `core_apps.cpp:129/188/219/279/310`.
- **B3 — corrida em `sistema_economia_segurar`** (`core_energia.cpp:54-58`): a conta é atômica, mas o
  acquire/release fica fora; a trava "economia" pode ficar presa (nunca mais dorme) ou solta com alguém
  precisando.
- **B4 — corrida em `recursos.cpp:47-61`:** calcula sob spinlock e aplica fora; duas tarefas podem
  aplicar em ordem invertida (ex.: dorme com SOM ou SERIAL_GROVE em uso → música engasga, Mesh perde bytes).
- **B5 — falha ao acordar deixa o repouso sem economia** (`core.cpp:929/449`, `tab5_power.cpp:1156`):
  tela apagada sem sono leve e sem despertar armado até um acordar dar certo.
- **B6 — retomar volta ao clock medido, não ao configurado** (`tab5_power.cpp:1066`). Latente.
- **B7 — `s_em_repouso` binário e não atômico** (`tab5_power.cpp:668/1090/1176`): durante
  desmontar/montar a tela os módulos veem "acordado" com o framebuffer liberado.
- **B8 — `SISTEMA_ACORDADO_APP` é um bit para 4 donos** (um pode soltar o pedido do outro).

Outras sobreposições: o teto pelo console é desfeito pelo próximo perfil; as travas CPU_MAX não fazem
nada acordado (confundem o diagnóstico); RADIO_ESCUTA depende do cochilo para travar o sono (política
em dois arquivos); c6_sono e cochilo descobrem o repouso com até 5 s de atraso.

## Decisão

**Gerente passivo `kernel/energia.hpp/.cpp` (a política); `hal/tab5_power` fica só com o mecanismo.**
Quem executa as transições é a tarefa **ui** (já é dona do painel); pedidos vêm de qualquer tarefa,
mexem só em contadores e acordam a ui.

- **Modo atômico com 4 estados:** ACORDADO, ENTRANDO, REPOUSO, SAINDO (`tab5_power_em_repouso()` vira
  leitura dele).
- **Pedidos com dono:** `energia_pedir(tipo, dono, sim, prazo_ms)`; tipos TELA_ACESA, SEM_SONO,
  RECEPTOR, REDE, CPU_MAX. Contagem sob a trava `s_energia` (folha), com uma trava NO_LIGHT_SLEEP só
  do gerente.
- **Perfil é pedido:** em repouso fica pendente e vale ao acordar (a guarda do `fundo.cpp:826` para todos).
- **Avisos em fases fixas** (VAI_DORMIR, DORMIU, VAI_ACORDAR, ACORDOU), chamados pela ui sem trava na
  mão, em ordem; o ouvinte não bloqueia (trabalho longo vira pedido com prazo). Ouvem: usb, wifi,
  c6_sono, cochilo, espnow, câmera, app. Quem só lê o estado (monitor, registro, sd, bateria) continua lendo.
- **`esp_pm_configure` num ponto só**, via gerente, na ui, uma vez por transição (com a `faixa_segura`).
- `sistema_recurso`, `sistema_economia_segurar` e `sistema_manter_acordado` viram **cascas** (migração
  gradual, sem mexer em 20 arquivos de uma vez).
- **Diagnóstico:** `energia quem` (modo, há quanto tempo, última transição e motivo; cada pedido com
  dono, desde e prazo; travas de terceiros do IDF via `esp_pm_dump_locks`) e **"por que não dormiu"**
  (o que barrou o sono ao entrar no repouso).
- Os trilhos continuam com o dono físico do ADR-003; o corte do USB-A no repouso vira ouvinte.

## Opções consideradas

| Opção | Complexidade | Avaliação |
|---|---|---|
| A — só consertar B1-B6 | baixa | resolve os bugs, mas sem diagnóstico; os 5 chefes continuam (vira a fase 1) |
| **B — gerente passivo executado pela ui (escolhida)** | média | um dono, números, perfil nunca desfaz o repouso |
| C — tarefa dona da energia com fila | alta | atrasa o acordar; mais uma relação de travas; o painel é da ui |
| D — só travas do IDF por dono + `CONFIG_PM_PROFILING` | baixa | não cobre perfil, tela, Wi-Fi; serve para medir |

## Consequências

- Mais fácil: responder "por que não dormiu?" e "quem segura o quê"; o perfil nunca desfaz o repouso.
- Mais difícil: ninguém chama `esp_pm_*` direto (guarda no pipeline, como no ADR-003).
- Revisitar: unificar c6_sono + cochilo numa política só (fase 3 ou ADR-005).

## Fases

- **Fase 1 — medir e consertar sem mudar a arquitetura** (itens 0-4) — FEITA. Spec em
  `docs/ADR-004-fase1-itens1a4-spec.md`. Medido (03/12, berry 8c92745): B1 `usb ligar` no escuro → bit3=1
  e continua 1 após 15 s (antes voltava a 0); `piscada perfil` no escuro não acorda nem tira o sono leve;
  repouso sem cabo: sono leve 92 % (2874 sonos em 141 s), corrente média 23,6 mA (janela curta);
  toque→luz 663-736 ms (antes: 647 ms, 1 amostra). Motivo do acordar não é contado (função do IDF não é IRAM).
  Não exercitado: B5 (falha forçada ao acordar) e a bateria completa (música 10 min, Mesh 30 min).
- **Fase 2 — o gerente e os ouvintes** (itens 5-8) — implementada (03/12/2026), aguardando a bateria
  completa. Commits: 5cd50a6 (5a), 12744d9 (5b), 4a33736 (5c), 43b5007 (6a), feb445a (6b-6e),
  d3cfe55 (7) e 8 (este). Spec em `docs/ADR-004-fase2-spec.md`. Testes no aparelho: ver `HISTORICO_CONTA1.md`.
- **Fase 3 (opcional) — uma política de sono do C6.**

## Itens de ação

Bateria padrão (antes e depois de cada fase):

| Teste | Meta |
|---|---|
| Repouso 10 min, Wi-Fi conectado, `c6 sono auto` LIGADO, sem cabo | ≤ 21,5 mA (+0,5); % de sono leve ≥ antes |
| Toque até a luz acender | igual ao antes, ±20 ms |
| Música do cartão no escuro, 10 min | 0 engasgos; ao parar, sono leve de volta em ≤ 2 s |
| Pendrive: 20× apaga/acende | montado todas as vezes |
| Pendrive: `usb ligar` com a tela apagada | aparelho chega em ≤ 10 s (B1) |
| Mesh no Grove, 30 min de tela apagada, sem cabo | 0 "sem módulo" |
| `c6 laco 50` com a tela apagada | 0 falhas |
| Cabo no PC com a tela apagando, 10 min | não trava; tirando o cabo, o sono leve volta |
| `energia tortura` (2 tarefas alternando SEM_SONO 10 mil vezes) | contagem do gerente = a do IDF; 0 travas presas |
| `piscada perfil` com a tela apagada | a luz continua apagada e o sono leve mantido |

0. [x] **Medir:** `energia quem` v0 (só leitura do que já existe: recursos, bits, `esp_pm_dump_locks`),
   % do tempo em sono leve (`CONFIG_PM_LIGHT_SLEEP_CALLBACKS`) e motivo de cada acordar, mA médio em
   5 min, tempo toque→luz; provar B1 com `i2c trilhos`.
1. [x] **B1:** `tab5_usb_ligar` religa os 5V sob `s_corte_trava`, igual ao `repouso(false)`.
2. [x] **B3/B4:** contagem e aplicação sob uma trava folha.
3. [x] **B2:** perfil pedido em repouso fica pendente e vale ao acordar.
4. [x] **B5/B6:** retomar volta ao modo configurado; falha ao acordar rearma o repouso.
5. [x] **`kernel/energia`:** modo em fases, pedidos com dono e prazo, `energia quem`, "por que não dormiu".
   Feito em 5a-5c; testes no aparelho: ver `HISTORICO_CONTA1.md`.
6. [x] **Ouvintes:** usb, wifi, c6_sono, cochilo, espnow, câmera, app (fim das consultas por tempo neles).
   Feito em 6a-6e: avisos VAI_DORMIR/DORMIU/VAI_ACORDAR/ACORDOU; testes no aparelho: ver `HISTORICO_CONTA1.md`.
7. [x] **Guarda no pipeline:** `esp_pm_configure`/`esp_pm_lock_*` só em `hal/tab5_power` e `kernel/energia`.
   Feito: `testes/checar_energia.sh` no pipeline; testes no aparelho: ver `HISTORICO_CONTA1.md`.
8. [x] **`SISTEMA_ACORDADO_APP` por dono;** docs (MAPA seção 3).
   Feito: o dono é `app:<nome>`; ao fechar o app o sistema solta o dele e varre todo `app:`; testes no aparelho: ver `HISTORICO_CONTA1.md`.

## Riscos

- **Bloqueio mútuo:** `s_energia` e `s_vez` (I2C) são folhas e nunca se aninham. Ordem: trava do dono
  (`s_corte_trava`, enlace do C6) → uma folha → mutex do lgfx.
- **Ouvinte lento atrasa o acordar:** orçamento de poucos ms; um ouvinte do C6 nunca espera o enlace
  (usa `acordar_sem_esperar`).
- **Reconfigurar o PM com sono leve ativo já travou:** um ponto só, na ui, uma vez por transição.
- **DFS cruzando 200 MHz travava:** a `faixa_segura` fica no único ponto de configuração.
- **Travas de terceiros** (USJ do cabo no PC, dsi, SDIO): o gerente mostra, nunca solta. SERIAL_GROVE
  continua SEM_SONO (UART do Mesh).
- **Medidas só na RAM;** se um dia forem gravadas, pelo caminho adiado (NVS com pilha na PSRAM trava).
