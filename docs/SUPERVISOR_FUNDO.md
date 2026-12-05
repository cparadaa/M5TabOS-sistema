# Supervisor do segundo plano (partes de fundo) — desenho e parâmetros

Estado: **implementado (2026-11-16)**.
Pedido do usuário: segundo plano robusto, que **não trave o aparelho por falta de
memória** e **não deixe nada parado gastando memória e bateria**. Limite de 4
trabalhos; a Música fica fora das 4, na mesma estrutura, com diferencial.

Revisado pelo consultor (Opus) em 2026-11-16: pausa saiu da v1, callback de
malloc só conta, parada por memória sem espera, fechar o app da tela adiado,
`spk_task` primeiro.

---

## 1. Decisão (ADR)

**Evoluir `kernel/fundo` em vez de criar um mecanismo novo.**

- A parte de fundo já entrega: tarefa própria abaixo da interface, pastilha
  visível com X, parada limpa (`parada.hpp`), perfil de energia somado, pedidos
  de qualquer tarefa. Seis usuários já existem (Música, Trilha, Terminal,
  Azimutal, Exemplo, apps Berry).
- Um segundo mecanismo dividiria as vagas, as regras e a central de avisos.
- O que falta é o **supervisor**: nível de memória com ação, admissão, fila
  ordenada, ocioso automático, sinal de vida e visibilidade.
- **Quem mede é o monitor; quem age é a interface** (`fundo_manter`), a única
  tarefa que muda vagas. O monitor publica o nível num atômico e acorda a
  interface quando ele muda — inclusive com a tela apagada.

Alternativas descartadas:
- *Pausar sob pressão*: pausa **não devolve memória** (buffers, arquivo e
  socket continuam; pbufs do lwIP seguem chegando) e pode **travar** quem
  espera um recurso que o laço pausado segura (trava do Azimutal, cartão,
  comando do Terminal no meio). Ocioso **fecha** (libera memória e bateria).
  Revisitar se a medição mostrar falta.
- *Pilha das partes de fundo na PSRAM*: tarefa com pilha na PSRAM não pode
  gravar flash (assert `cache_utils.c:127`) e várias usam o cartão.
- *Matar a tarefa travada* (`vTaskDelete`): deixa travas e arquivos abertos
  (`kernel/tarefa_app.h`). Travada vira aviso; a vaga segue ocupada.
- *Declarar `ram_kb`/`psram_kb` no app*: números erram e envelhecem. A
  admissão mede antes e depois do `ao_iniciar`.

---

## 2. O que a medição mostrou (2026-11-16, aparelho na bancada)

| Situação | RAM interna livre | Maior bloco interno | PSRAM livre |
|---|---|---|---|
| Home (Wi-Fi ligado) | 207 KB | 103 KB | 25,3 MB |
| Música tocando | 191 KB | 103 KB | 23,8 MB |
| Música + câmera | 180 KB | 95 KB | 14,9 MB |
| App Berry | 203 KB | 95 KB | 25,2 MB |
| Volta à home | 204 KB | 95 KB | 25,2 MB |

- O recurso apertado é a **RAM interna** (351 KB) e o **maior bloco**. A PSRAM
  sobra, mas a câmera pede vários MB **contíguos**.
- `spk_task` (alto-falante) com **528 B** de pilha livre durante a música.
- O monitor já detecta RAM baixa / fragmentada / PSRAM baixa, **mas ninguém
  reage**. Não existe callback de malloc falho.
- **Sem vazamento que cresça**: 3 ciclos de Música, câmera e Berry (`mem
  marca`/`mem delta`) estabilizam num degrau único (+0,6 KB interna, +43 KB
  PSRAM), típico de cache. Obs.: a linha de PSRAM do `mem delta` não bate com
  o `mem` (+6 MB contra +623 KB) — conferir o cálculo do `mem delta`.

---

## 3. Modelo

```
            pedido (app, console, Berry, servidor web)
                              │
                              ▼
                 ┌──────── ADMISSÃO ────────┐
                 │ vaga? nível NORMAL?      │
                 │ cabe (medido na hora)?   │
                 └──┬──────────┬────────┬───┘
               liga │    espera│  recusa│
                    ▼          ▼        ▼
               RODANDO ◄─── NA FILA   aviso "sem memória"
                 │  (prazo 120 s)
   ocioso /      │
   CRÍTICO /     ▼
   usuário (X)  PARANDO (sem espera) ──► ao_parar() ──► vaga livre ──► fila
                 ▲
   sem sinal     │ (só aviso: nada mata a tarefa)
   de vida ──► TRAVADO
```

### Classes
| Classe | Vagas | Fecha por memória |
|---|---|---|
| `FUNDO_TRABALHO` (padrão) | 4, compartilhadas | sim: ociosos primeiro, depois do mais novo ao mais antigo |
| `FUNDO_MIDIA` (Música) | 1 própria, fora das 4 | **só por falta de PSRAM** (os buffers dela são PSRAM; fechar por RAM interna irrita sem ajudar) |

**Uma mídia por vez** (Música, Rádio): pedir uma `FUNDO_MIDIA` com a vaga ocupada por *outra* definição pede a parada da que está lá (o caminho do X da central, motivo usuário, sem esperar) e põe o pedido novo na fila. Ele só liga depois que o laço antigo saiu e o `ao_parar` rodou (`fundo_manter` limpa e depois atende a fila). Vaga abandonada (laço preso): o novo espera e não liga por cima. Mesma definição: `FUNDO_JA_RODANDO`. `sistema_fundo_iniciar` (sem fila) também pede a parada da outra, mas devolve `false`.

### Campos novos em `fundo_def_t` (opcionais, zero = padrão)
| Campo | Para quê |
|---|---|
| `classe` | trabalho ou mídia |
| `ocioso_s` | sem atividade por tanto tempo → fecha (0 = 300 s; `FUNDO_NUNCA`) |

### Sinal de vida e atividade
- **Sinal de vida** (para o detector de travado): `fundo_esperar`,
  `fundo_ceder`, `fundo_rodando` e `fundo_estado` — qualquer uma.
- **Atividade** (para o ocioso): `fundo_atividade(f)`, nova, e `fundo_estado`.
  A Música marca atividade só enquanto toca (pausada, o ocioso corre).

### Resultado de iniciar
`sistema_fundo_iniciar` passa a devolver um código (`LIGOU`, `NA_FILA`,
`SEM_MEMORIA`, `RECUSOU`, `JA_RODANDO`). O `bool` de hoje continua como
atalho, para nenhum chamador quebrar.

---

## 4. Parâmetros (um cabeçalho só: `kernel/memoria_niveis.h`)

O monitor deixa de ter os seus (48 KB / 16 KB / 2 MB) e passa a usar estes.

### Níveis (histerese: entra num valor, sai noutro)
| Nível | Entra quando (qualquer um) | Sai quando (todos) |
|---|---|---|
| NORMAL | — | — |
| ATENÇÃO | RAM int. < **64 KB** · bloco int. < **32 KB** · PSRAM < **2 MB** · bloco PSRAM < **1 MB** | RAM ≥ 80 KB · bloco ≥ 40 KB · PSRAM ≥ 3 MB · bloco PSRAM ≥ 1,5 MB |
| CRÍTICO | RAM int. < **40 KB** · bloco int. < **18 KB** · PSRAM < **1 MB** · bloco PSRAM < **512 KB** | RAM ≥ 56 KB · bloco ≥ 26 KB · PSRAM ≥ 1,5 MB · bloco PSRAM ≥ 768 KB |

Base: pior caso medido de uso normal = 168 KB livres / 95 KB de bloco, então
ATENÇÃO fica ~100 KB longe do uso comum; os picos do Wi-Fi/lwIP (~10 KB)
cabem. O bloco do CRÍTICO (18 KB) fica acima da maior alocação interna comum
(pilha de 8 KB + TCB, buffers do Wi-Fi/TLS). **Etapa 1 calibra estes números
no aparelho antes de qualquer ação.**

### Admissão (medida na hora, não pela foto do monitor)
| Regra | Valor |
|---|---|
| Nível | só liga em NORMAL; em ATENÇÃO vai para a fila; em CRÍTICO, fila |
| RAM interna livre − pilha | ≥ **80 KB** |
| Maior bloco interno | ≥ pilha + **16 KB** (sem vaga no pool, a pilha vem do heap) |
| Depois do `ao_iniciar` | se o nível piorou, desfaz (`ao_parar`) e recusa |
| Mídia pedida pelo usuário | liga em ATENÇÃO se couber |
| Fila | 8 lugares (`FUNDO_FILA_N`), com hora de chegada (ordem) e prazo de **120 s** |

### Tempos
| Parâmetro | Valor | Observação |
|---|---|---|
| Medição do nível | **1 s** tela acesa / **10 s** apagada | o callback de malloc acorda o monitor na hora |
| Ocioso padrão | **300 s** | Trilha marca atividade a cada amostra |
| Ocioso da mídia | **300 s** pausada | a regra da Música passa a ser do sistema |
| Travado | **60 s** sem sinal de vida | só aviso + log; repetiu → sugere reiniciar |
| Entre fechamentos no CRÍTICO | **2 s**, medindo de novo | um por vez |
| Parada (já existe) | 3 s, depois "abandonada" | sempre pelo caminho **sem espera** |

---

## 5. Ações por nível

**ATENÇÃO**
1. Trabalho novo vai para a fila.
2. `AVISO_MEMORIA` para o app da tela e `memoria_ao_apertar(fn)` para serviços
   com cache (capa da música, buffer do Terminal, VM Berry ociosa).
3. Registro no anel do monitor.

**CRÍTICO** — fecha **um por vez**, mede de novo a cada 2 s:
1. trabalhos ociosos;
2. demais trabalhos, do mais novo para o mais antigo;
3. a mídia, **só se o que falta é PSRAM**.

Cada fechamento: pastilha `NOTIF_ATENCAO` ("X fechado: pouca memória"). No
CRÍTICO o registro vai **só para o anel estático** (gravar no cartão pede
buffer de DMA interno); grava no log do cartão quando voltar ao NORMAL.
`ao_parar()` de cada fundo tem de aguentar malloc falho (conferir os seis).

**Callback de malloc falho** (`heap_caps_register_failed_alloc_callback`):
`IRAM_ATTR`, só incrementa um contador, guarda tamanho/caps/tarefa num anel
estático e acorda o monitor. Sem log, malloc, mutex ou printf. **Não força
CRÍTICO**: várias falhas são esperadas (tenta grande, cai para pequeno); o
monitor mede e só entra em CRÍTICO se a medição confirmar.

**Fora da v1**: fechar o app da tela como último recurso. Se vier, será um
pedido marcado e atendido no laço principal (`core.cpp`), pelo caminho normal
de voltar à home — nunca de dentro de `fundo_manter` (que pode estar dentro de
um callback de app).

---

## 6. Coisas paradas sem necessidade (auditoria)

| Item | Hoje | Proposta |
|---|---|---|
| `spk_task` com 528 B livres | risco de estouro | **etapa 0**: aumentar a pilha na camada do som |
| Tarefa `berry` (32 KB PSRAM) | nunca morre | sai após 60 s sem uso |
| Tarefa `rede_berry` (12 KB PSRAM) | nunca morre | sai após 60 s sem pedido |
| Tarefa `capa` (12 KB PSRAM) | nunca morre | sai após 60 s sem pedido |
| Buffer do Terminal (51 KB PSRAM) | nunca liberado | libera com o app fechado e sem fundo |
| SSH | sem fim por ociosidade | fecha após 15 min sem tráfego |
| "Apps fecham após 10 min sem uso" | só no texto (web/console) | conferir; implementar ou corrigir o texto |
| GPS | fica até alguém parar | conferir quem para; sem consumidor → para |
| Laços do Terminal e do Azimutal | sem `fundo_esperar` | passam a dar sinal de vida (seção 3) |

---

## 7. Visibilidade

- `sistema_fundo_listar` ganha estado (rodando, na fila, travado, parando),
  classe e segundos sem atividade.
- App **Tarefas**: nível de memória e cada trabalho com o estado.
- Console: `fundo` mostra tudo; `mem nivel` mostra nível, limites e contador
  de malloc falho; `mem encher <KB> [psram]` para testar.
- Berry: `sistema.fundo_estado()`.

---

## 8. Etapas

0. Pilha da `spk_task` (camada do som). **Feito (2026-11-16):** o M5Unified
   0.2.21 fixava a pilha em `1280 + dma_buf_len*4`, e o `alloca` do laço usa
   exatamente `dma_buf_len*4` (sobravam 528 B). Agora o M5Unified é uma cópia
   própria em `components/m5stack__m5unified` (saiu do `idf_component.yml`),
   com a base em 3072 (ver `ORIGEM.txt` lá). Medido com música: 2344 B livres.
   A pilha continua na RAM interna (+1,8 KB só com o alto-falante ligado).
1. `kernel/memoria_niveis.h` + nível publicado pelo monitor + callback que só
   conta + `mem nivel` / `mem encher`. **Só observa**: calibrar os limites.
2. Parada por memória sem espera, um por vez, medindo de novo. É o que de fato
   evita o travamento.
3. Classes (4 + 1 mídia), admissão medida, fila ordenada com prazo, código de
   resultado.
4. Ocioso automático, sinal de vida; ajustar Terminal, Azimutal, Música, Trilha.
5. Itens parados da seção 6; visibilidade (Tarefas, console, Berry);
   documentação (`API.md`, `ESCREVENDO_APPS.md`, `ARQUITETURA.md`).

Cada etapa: `ferramentas/compilar_tudo.sh` verde antes da próxima.

## 9. Testes no aparelho

- `mem encher` em degraus: ATENÇÃO → fila; CRÍTICO → fechamentos na ordem, um
  por vez, sem congelar a tela; volta ao NORMAL e a fila anda.
- 5 pedidos de trabalho juntos: 4 rodam, 1 na fila, liga quando abre vaga.
- Música + 4 trabalhos: a Música não ocupa vaga; não fecha por RAM interna.
- Trabalho que trava de propósito (Exemplo em modo de teste): aviso, sem
  alarme falso nos outros.
- Ocioso: fecha no prazo (prazo reduzido no teste).
- Consumo em repouso antes/depois e 3 ciclos de vazamento.

## 10. Revisitar depois

- Pausa (só com regras de recurso claras) e fechar o app da tela.
- Pilha na PSRAM para partes de fundo que comprovadamente não gravam flash.

## 11. Testes de bancada

Comandos no console (serial), nesta ordem:

- `mem nivel`: nível atual, limites e contador de malloc falho.
- `mem encher <KB> [psram]`: ocupa memória (interna, ou PSRAM) para forçar
  ATENÇÃO e depois CRÍTICO; `mem soltar` devolve tudo.
- `fundo teste <1..6>`: pede n fundos falsos (Teste1..Teste6). Com 6, 4 rodam e
  2 ficam "na fila"; com `mem encher` até ATENÇÃO, os novos vão para a fila.
- `fundo teste ocioso`: fecha sozinho em ~20 s com o aviso "sem uso".
- `fundo teste trava`: "não responde" depois de ~10 s e volta ao normal em ~30 s.
- `fundo teste parar`: pára todos os Teste*.
- `fundo`: lista com estado, classe e tempo sem atividade (o app Tarefas mostra
  o mesmo, mais o nível de memória).

## 12. Acordar a tela com pouca memória (consertado em 2026-11-16, no HAL)

**Sintoma**: com `mem encher` até ~25 KB livres, ao acordar a tela vinha
`montar: Panel_DSI::init falhou`, depois `No free interrupt inputs for
DSI_BRIDGE interrupt` e o aparelho reiniciava (`rst:0xc`).

**Causa** (duas, ambas na camada da tela, `hal/tab5_power.cpp` e
`hal/tab5_painel_dsi_interno.hpp`):

1. O `Panel_DSI::init` do M5GFX cria o painel DPI (interrupção DSI_BRIDGE,
   trava de PM, DMA, framebuffers) e **só depois** aloca o vetor de linhas
   (1280 × 4 B = 5 KB) em RAM interna **com DMA**. Faltando esses 5 KB, ele
   devolve false e deixa o painel DPI vivo, com a interrupção presa — a 2ª
   tentativa morria por falta de interrupção.
2. A "RAM interna livre" engana: inclui a LP RAM (0x5010…, ~31 KB) que não
   serve para DMA. Medido: "41 KB livres, bloco 30 KB" eram só ~8 KB com DMA,
   em pedaços de no máximo 3 KB. O malloc falho que o monitor registrou foi
   exatamente `5120 B, caps 0x8 (DMA), tarefa ui`.

**Conserto**:

- Tentativa que falha devolve tudo (`soltar_painel_e_barramento`: painel DPI
  com a interrupção e os framebuffers, vetor de linhas, barramento e LDO).
- A remontagem usa `PainelDSIInterno::remontar()`: a mesma sequência do
  `Panel_DSI::init`, mas com o vetor de linhas na **PSRAM** (só a CPU lê esses
  ponteiros). Efeito colateral bom: depois do primeiro repouso, os 5 KB de RAM
  com DMA do boot ficam livres para sempre.
- Se ainda assim falhar: aviso claro com a RAM com DMA livre, a tela segue em
  repouso e o próximo toque tenta de novo; reinicia só depois de **3
  despertares seguidos** sem tela.

**Quanto a remontagem precisa** (log `montar: RAM interna com DMA a -> b`):

| Situação | RAM com DMA antes | maior bloco | resultado |
|---|---|---|---|
| normal | 175 KB | 103 KB | ok, gastou ~1 KB |
| `mem encher` ~25 KB (antes do conserto) | 9 KB | 3 KB | falhava (pedia 5 KB seguidos) |
| `mem encher` ~25 KB (depois) | 12 KB | 4 KB | ok, gastou ~1 KB, 226 ms |
| `mem encher` ~11 KB (depois) | 8 KB | 1 KB | ok, gastou ~1 KB |

Ou seja: a remontagem hoje precisa de **~1 KB de RAM interna com DMA** (mais
os objetos pequenos do driver, que cabem até na LP RAM). Não consegui mais
fazer ela falhar com `mem encher`.

**Níveis medidos só pela RAM com DMA (resolvido no mesmo dia):** os níveis de
`services/tab5_memoria` somavam a LP RAM à RAM interna. Agora há uma medição
só, `tab5_memoria_medir()`, com `MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA` (a PSRAM
continua `SPIRAM | 8BIT`). Usam ela o monitor (nível publicado), o supervisor
(admissão e qual mídia fechar) e o `mem nivel` do console. Os limites são os
mesmos, agora sobre a RAM com DMA: em repouso ficam ~170 KB, com folga.
