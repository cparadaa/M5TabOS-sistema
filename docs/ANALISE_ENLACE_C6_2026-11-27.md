# Análise do enlace com o C6 (sono do C6 e ADR-001) — 27/11/2026

Feita a pedido do usuário ("loop eterno: faz um, tem que fazer outro"). Três frentes em paralelo:
inventário factual (Explore), revisão de arquitetura (consultor-opus) e advogado do diabo sobre a
abordagem inteira (consultor-opus). Os pontos decisivos foram conferidos no código e nos documentos.

## 1. Os números

- 37 commits em 12 dias (16 a 27/11) nos arquivos do enlace, do sono, do Wi-Fi e do SD.
- tab5_c6_sono.cpp: +1030/−845 linhas reescritas; tab5_c6_enlace.cpp nasceu com ~700 linhas.
- 6 mudanças dentro do esp_hosted; 12 desvios de linker só para o C6 e o SD.
- Cerca de 20 defeitos tratados um a um (reinícios em laço, tela azul, vazamento, "netif already
  added", SDMMC 0x107, vigia de 60 s...). Todos resolvidos e provados no aparelho.
- O aparelho hoje está estável: nenhuma corrida ou impasse conhecido que derrube o sistema.

## 2. Por que pareceu um loop

1. **O alvo final nunca foi desenhado inteiro.** Cada passo foi especificado olhando só o
   próximo, a partir do código daquele dia (a spec do 6b2c diz "6b2c2: esboço, especificar depois").
   Por isso cada passo "descobria" mais coisas.
2. **Dois donos convivendo durante a migração.** A regra "manter a API até o fim" fez o sono manter
   o seu fluxo antigo (religar, s_trava) enquanto o gerente crescia; cada passo precisou de uma
   emenda provisória que o passo seguinte tirava (o acordador entrou no 5 e saiu no 6b2c1; as
   `falhas` mudaram de lugar duas vezes).
3. **Divisão por tamanho, não por objetivo.** 6 → 6a/6b → 6b1/6b2 → 6b2a/b/c → 6b2c1/c2. Cada
   pedaço custa spec + pipeline + gravação + testes + histórico, e deixa brechas "que fecham no
   próximo".
4. **Defeitos de fora entraram na fila do ADR** (a trava do SDMMC, o vigia de 60 s). Eram reais,
   mas não eram "o próximo passo"; pareceram "cada passo revela mais".
5. **A raiz de toda a complexidade:** para o C6 dormir, o P4 **desmonta e remonta o esp_hosted
   inteiro** a cada ~50 s. Toda a "reposição" do Wi-Fi, o STA_START engolido, a corrida das
   features e vários desvios existem só por causa disso.

## 3. O ponto que ninguém mediu (decide tudo)

O ganho medido é real: o repouso caiu de **55,3 para 21,2 mA** (docs/PASSAGEM.md, ~linha 947).
Mas o modo automático faz **duas coisas ao mesmo tempo** (docs/RADIO_C6.md, "O modo automático"):

- (i) **fecha a janela do ESP-NOW**: o rádio do C6 volta a cochilar entre beacons. Isso **não**
  exige desmontar nada;
- (ii) **desmonta o enlace SDIO**: só isso deixa o C6 entrar em light sleep.

Nunca se mediu quanto vem de cada uma. A estimativa (não medida) é que (ii) valha 8 a 12 mA. Se
valer pouco, quase todo o mecanismo de desmontar/remontar pode sair.

**Medição (na bateria, sem o cabo):** `energia ensaio` com `c6 sono auto desligar`, a janela
fechada (`c6 janela 1000 0`) e o Wi-Fi associado. Comparar com os 21,2 mA de hoje.

## 4. Consistência do que já foi feito

Nada que derrube o aparelho. Sobram emendas provisórias e duplicação:

- a `s_trava` do sono já não protege a "regra dos 5 s" (desde o 6b2c1 outros pedem ACORDAR sem ela):
  benigno, mas o comentário mente;
- dois caminhos para "alguém precisa do enlace" (pacote da tiT → religar síncrono do sono; RPC,
  Wi-Fi e BLE → acordar sem esperar);
- o pino G14 é armado num lugar e desarmado em três;
- o pedido DESLIGAR do gerente não tem quem chame;
- o sono virou depósito (porta do RPC, desvios do SDIO, ISR, política, estatística);
- pilha do gerente com 1904 B livres (a spec pede 2000);
- comentários e ADR desatualizados (~60 linhas de "isto mudou para X").

Não mexer: as 6 mudanças do esp_hosted, a recuperação do SDMMC, a reposição do Wi-Fi (fecha o
pânico "netif already added"), a máquina do Wi-Fi, a ordem do `subir()`, a pilha do gerente na RAM
interna, as regras de ARP.

## 5. Os dois caminhos, conforme a medição

**Se (ii) valer pouco (< ~5 mA):** aposentar o sono com desmontagem. Com o Wi-Fi associado, só
fechar a janela do ESP-NOW; com o rádio parado, cortar a energia do C6 (o corte já existe). Saem o
religar, a reposição, o STA_START engolido, o pino G14/G13 do despertar e vários desvios. É a maior
simplificação possível.

**Se (ii) valer bastante:** manter e **terminar de uma vez**:
- **um commit** com o estado final inteiro (o que seriam o 6b2c2 + a limpeza): o gerente é o único
  dono (estado, pinos G13/G14, regra dos 5 s); o sono vira só política (decide quando dormir e
  pede) e estatística; saem s_trava, religar, s_p4_quer, DESLIGAR, comentários velhos. Saldo
  estimado: −80 a −120 linhas;
- o **passo 7** (trava do SD só no port) só se uma medição mostrar engasgo de música;
- o **passo 8** ("suspender" em vez de desmontar) fica como a evolução natural depois, porque é ele
  que tira a reposição; hoje não é necessário.

## 6. Regras de trabalho daqui para a frente

1. Especificar o **estado final inteiro** antes de mexer, com uma bateria única de aceitação.
2. Defeito achado no teste e dentro do escopo: corrigir **no mesmo commit** (nada de "passo novo").
3. Defeito fora do escopo: item à parte, fora do ADR.
4. Decidir só depois de medir.

## 7. Bateria final de aceitação (vale para qualquer caminho)

1. As 4 variantes no servidor; boot com LIGAR OK; pilha do gerente ≥ 2000 B.
2. `c6 laco 200` com ping: 200 ok, falhas 0, recuperações do SDMMC 0, `mem delta` ~0.
3. Cada fonte de despertar (ping, pacote do P4, RPC do console, `wifi desligar`, BLE, tela acesa)
   gera **um** ACORDAR, sem PRAZO.
4. Concorrência: laço + BLE liga/desliga + ping + `wifi procurar` ao mesmo tempo.
5. `c6 teste falhar`: falhas +1, Wi-Fi volta sozinho.
6. 30 min de sono automático com ping; nunca dorme menos de 5 s depois de acordar.
7. Roteador desligado 20 s e religado: reconecta (precisa do usuário).
8. Música e pendrive durante o laço, sem engasgo.
9. Uma noite na bateria: ~21 mA (ou o novo alvo) e nenhum reinício.

## 8. Resultado da medição (28/11/2026)

Na bateria, 10 min medindo cada ensaio:

| Ensaio | Situação | Corrente |
|---|---|---|
| 1 (controle) | sono automático ligado (janela fechada + enlace desmontado) | **22,3 mA** |
| 2 | sono automático desligado, janela fechada, Wi-Fi associado | **54,5 mA** |

- A parte (ii), desmontar o enlace, vale **~32 mA**. A parte (i), fechar a janela, quase nada:
  54,5 mA é o mesmo que os 55,3 mA de antes, quando a janela ficava aberta.
- Motivo: com o SDIO de pé, o C6 não entra em light sleep, e a CPU dele acordada é o que gasta.
- **Decisão: manter o sono com desmontagem e terminar de uma vez** (seção 5, segundo caminho). O
  estado final inteiro vai num commit só, com a bateria da seção 7. O passo 8 ("suspender") é o
  que um dia pode tirar a reposição sem perder esses 32 mA.
