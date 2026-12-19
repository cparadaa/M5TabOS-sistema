# Análise do Berry e da web — 09/12/2026

Pergunta do usuário: o programador Berry tem acesso a **todos** os serviços do
sistema (pelas interfaces dos serviços, nunca por baixo deles)? E as conexões
web estão completas e otimizadas?

Resposta curta: **não a todos.** São 17 módulos globais (`tela`, `teclado`,
`sistema`, `idioma`, `transferencia`, `cartao`, `arquivos`, `espnow`, `mesh`,
`gnss`, `camera`, `musica`, `webradio`, `lan`, `rede`, `ajustes`, `tema`) que
cobrem bem a interface, o som, os rádios e os arquivos; faltam módulos para
uns 10 serviços (tabela abaixo). A web do aparelho está bem protegida (só rede
local, senha, `X-Tab5` em todo POST, Origin no WebSocket); havia 4 defeitos
consertados hoje e ficam outros de menor risco.

Como os módulos entram: tabela `membro_t` no fim de cada
`main/services/berry/berry_mod_*.cpp`, registrada em `berry_modulos_registrar`
(`main/services/berry_apps.cpp`). A referência das funções é
[`BERRY_API.md`](BERRY_API.md), que agora é também a página **Ajuda** do app
Editor (no aparelho e no navegador).

## 1. Cobertura: serviço → módulo Berry

| Serviço | Módulo | Status | O que falta |
|---|---|---|---|
| tela, teclado, tema, idioma, transferência, câmera, webradio | idem | completo | — |
| música | `musica` (24 funções) | quase | `tocar_um`, `playlist_tem` |
| espnow | `espnow` (20) | quase | `visitar`, `visitas` |
| lan | `lan` (11) | quase | relatório/arquivos, fabricante, nome da porta |
| hora | `sistema.agora/hora/data/hora_de` | quase | fonte da hora |
| gps/gnss (ao vivo) | `sistema.gps`, `gnss` | completo | — |
| mesh | `mesh` (8) | parcial | conversas, canais, favorito, saúde, estado do envio |
| notificação | `sistema.avisar` | parcial | prazo, silenciar, listar, várias por app |
| bateria/energia | `sistema.bateria/energia/repouso/acordado` | parcial | histórico; `energia_pedir` (CPU máx.) |
| memória | `sistema.memoria*` | parcial | RAM/PSRAM livres |
| arquivos/volumes | `cartao`, `arquivos` | parcial (de propósito) | espaço livre, ejetar pendrive, gravar binário/grande |
| rede (HTTP) | `rede` (6) | parcial | POST/PUT com corpo, cabeçalhos, binário, baixar p/ arquivo; ping/dns/tcp |
| ajustes | `ajustes` (5, só leitura) | parcial | idioma, parede, sono leve (leitura) |
| IMU, som | `sistema.imu/giro/bip` | parcial | fone plugado?, tocar amostra |
| **notas** | — | nenhum | listar/ler/gravar/apagar |
| **vídeo** | — | nenhum | abrir/pausar/ir/estado/fechar |
| **trilha** (GPS gravado) | — | nenhum | pontos, de hoje, mapa |
| **gnss histórico** | — | nenhum | dias, carregar dia |
| **imagem/BMP/GIF** | — | nenhum | desenhar imagem do cartão, GIF |
| **mídia** (miniplayer) | — | nenhum | ler/tocar/próxima |
| **texto grande** | — | nenhum | abrir paginado (> 64 KB) |
| **registro (log do dia)** | `sistema.log` só escreve | nenhum | ler dia, resumo |
| **monitor** | — | nenhum | foto, histórico |
| **ssh, terminal, busca, web (rotas próprias)** | — | nenhum | bloqueantes: exigem o modelo em dois tempos do `rede` |

Fora de propósito para apps: c6_ota, csi, ensaio, farejo, h264, radio_c6,
wifi_cochilo, linhas.

## 2. Web

**Servidor** (`tab5_web.cpp`): um httpd, uma tarefa, 2 handlers coringa e o
`porteiro` roteando 57 rotas de 6 partes (portal, editor, rede, mesh, rádio,
terminal, câmera). Sem rota duplicada; todo corpo passa por `tab5_web_corpo`
(413 acima do limite); CORS não é preciso (tudo na mesma origem).

**Cliente do Berry** (`rede`): só GET, http/https com `esp_crt_bundle`, 5
redirecionamentos, 10 s por leitura, até 256 KB, numa tarefa própria (não
trava a VM); um pedido por vez no sistema; `json` nativo ligado.

## 3. Dívida técnica priorizada

Prioridade = (Impacto + Risco) × (6 − Esforço). ✅ = consertado hoje.

| # | Item | I | R | E | P | Estado |
|---|---|---|---|---|---|---|
| 1 | `cartao.ler` com `tab5_sd_tamanho` = −1 → `malloc(0)` + `fread` enorme (estouro de heap) | 3 | 5 | 1 | 40 | ✅ leitura única `ler_inteiro` com a guarda |
| 2 | Corpo prometido e não enviado prendia a única tarefa do httpd para sempre | 4 | 5 | 1 | 45 | ✅ 3 esperas e 408 |
| 3 | `arquivos.*` com caminho absoluto e `..` furava pastas ocultas/com senha | 3 | 4 | 1 | 35 | ✅ `arquivos_error` |
| 4 | `nil` virava o texto "nil" (`mesh.enviar(n, nil)` mandava "nil") | 2 | 3 | 1 | 25 | ✅ `nil` → ""; espnow recusa vazio |
| 5 | Query de 192 B cortava URL de rádio (> 190) com erro enganoso | 2 | 2 | 1 | 20 | ✅ buffers do tamanho da URI |
| 6 | JSON `[,{` em `/mesh/api/canais` se o 1º canal falha | 1 | 2 | 1 | 15 | ✅ |
| 7 | Lista do editor web: `k += snprintf` sem limite | 1 | 3 | 1 | 20 | ✅ |
| 8 | Doc divergente (tema ausente, espnow, camera.ligar, padrões) | 3 | 2 | 1 | 25 | ✅ BERRY_API.md |
| 9 | `rede`: corpo cortado/parcial chega como sucesso; sem prazo total | 3 | 3 | 2 | 24 | aberto |
| 10 | Senha errada faz `vTaskDelay(400)` dentro do httpd; câmera segura até 1,5 s | 3 | 3 | 3 | 18 | aberto |
| 11 | `cartao.*`, `arquivos.*`, `musica.lista/playlist*` tocam o cartão de dentro da VM (prazo 2 s) | 3 | 3 | 4 | 12 | aberto |
| 12 | `arg_int` cai no padrão em tipo errado e trunca (`fixar_canal(300)`) | 2 | 2 | 2 | 16 | aberto |
| 13 | ~15 cópias de "mapa entra na lista"; título sem extensão e MAC em texto duplicados | 2 | 1 | 2 | 12 | aberto |
| 14 | GETs com efeito (`/radio/api/busca`, `/camera/quadro.jpg`, `/mesh/api/msgs`) | 1 | 2 | 2 | 12 | aberto |
| 15 | LRU de 10 sockets pode fechar WebSocket do Terminal/Tela ao vivo | 2 | 2 | 2 | 16 | aberto |
| 16 | 6 apps com página no PC e 4 vagas (`WEB_PARTES_MAX`) | 1 | 2 | 1 | 15 | aberto |
| 17 | `sdkconfig` local com `LWIP_MAX_SOCKETS=16` (defaults diz 20; o servidor gera do defaults) | 1 | 1 | 1 | 10 | só no Mac: regenerar |

## 4. Plano por fases (junto com o resto do trabalho)

1. **Feito hoje:** itens 1–8, página Ajuda no Editor (aparelho: botão
   "Ajuda" na lista e "?" no editor; PC: botão "Ajuda" → `/editor/ajuda`).
2. **Rede completa para o Berry** (item 9 + lacunas): `rede.pedir(url, {metodo,
   corpo, cabecalhos, max, arquivo})`, campo `cortado`, prazo total. Maior
   ganho para quem programa (APIs REST, chaves).
3. **Módulos que faltam, só leitura primeiro:** `notas`, `trilha`, `registro`,
   `imagem` (desenhar do cartão), `energia` (pedir CPU máx./sem sono enquanto
   o app está aberto), `sistema.memoria_livre`.
4. **Cartão fora da VM** (item 11): ler/gravar em dois tempos, como `rede`.
5. **Bloqueantes em dois tempos:** `video`, `ssh`, `busca`, `ping/dns`.
6. Limpeza: ajudantes comuns em `berry_interno.hpp` (itens 12–13).
