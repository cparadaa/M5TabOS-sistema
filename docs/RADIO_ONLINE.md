# Rádio online — mapa das centrais (2026-11-16)

Levantamento e desenho do serviço `tab5_webradio` (feito: fases 1 a 4 em
16/11/2026; ver "Desenho decidido" e "Estado"). As APIs
foram testadas ao vivo em 16/11/2026, com User-Agent genérico. O que não foi
confirmado está marcado **[não confirmado]**.

## Comparação

| Central | API aberta? | Chave | Formato | Stream direto? | Para o Tab5 |
|---|---|---|---|---|---|
| **Radio Browser** | sim | não | JSON, M3U, PLS, XML, CSV | sim (`url_resolved`, com `codec`, `bitrate`, `hls`) | **usar primeiro** |
| Shoutcast | sim, com chave | **sim** (`k=`, licença); sem chave dá erro 462 | XML | não (devolve `.pls`) | fora |
| Icecast / Xiph | só um dump (`dir.xiph.org/yp.xml`, 9 MB) | não | XML | sim (`listen_url`) | grande demais; só com pré-processamento fora do aparelho |
| TuneIn (OPML) | não documentada, funciona | não | OPML em JSON | não (`Tune.ashx?id=` devolve uma URL) | reserva; risco de sumir, termos [não confirmado] |
| Radio Garden | não documentada | não | JSON | não (302 para o stream) | fora: é por cidade, termos [não confirmado] |
| Laut.fm | sim | não (só leitura) | JSON | sim (HTTPS) | reserva; quase só rádios alemãs |

Não foi encontrado nenhum diretório brasileiro com API pública. O Radio
Browser cobre o Brasil.

## Radio Browser (https://api.radio-browser.info/)

- No total são 52.864 estações. **O Brasil tem 1.428** (1.426 sem as quebradas).
- Regras do serviço:
  - User-Agent próprio.
  - Não fixar um servidor: resolver `all.api.radio-browser.info` (ou SRV
    `_api._tcp.radio-browser.info`), sortear e tentar o próximo se falhar.
  - Chamar `/json/url/{stationuuid}` a cada vez que tocar: conta o clique e
    devolve a URL resolvida.
  - É grátis, inclusive para uso comercial.
  - Em 16/11/2026, só `de1`, `de2` e `all` resolviam no DNS (nl1, at1 e fi1
    não existem mais). O serviço usa `all`, com `de1` e `de2` de reserva.
- Endpoints testados (servidor de exemplo `de1.api.radio-browser.info`):
  - `/json/countries`, `/json/tags?order=stationcount&reverse=true`, `/json/stats`
  - `/json/stations/search?countrycode=BR&hidebroken=true&codec=MP3&limit=20&order=clickcount&reverse=true`
  - `/json/stations/search?countrycode=BR&name=jovem%20pan`
  - `/json/stations/bytag/jazz?limit=20`
  - `/m3u/stations/bycountrycodeexact/BR?limit=2` (M3U pronto)
- Campos úteis: `name`, `url_resolved`, `codec`, `bitrate`, `hls`,
  `lastcheckok`, `tags`, `votes`, `clickcount`.
- Paginação com `limit` e `offset`: pedir 20 a 50 por vez para poupar memória.

### O que importa nas rádios brasileiras

| | quantidade |
|---|---|
| URL `https` | 1.165 (82%) |
| URL `http` | 261 (18%) |
| MP3 | 577 |
| AAC+ / AAC | 470 / 304 |
| HLS | cerca de 65 |

**Conclusão: o HTTPS é obrigatório na prática.** Só com HTTP sobra 1 rádio
brasileira em cada 5. O mbedTLS daqui já aloca na PSRAM
(`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC`): na RAM interna ficam só pbufs do TCP e
estruturas pequenas (estimativa 15–20 KB no pico; medir). Antes se dizia
"40 KB internos", o que não vale para este projeto. Mesmo assim a tarefa
de rede confere o maior bloco interno antes de cada conexão.
Rádios HLS ficam para depois.

## Como tocar um stream

1. **Playlist:** fazer o GET e olhar o `Content-Type` ou a extensão.
   - PLS (`audio/x-scpls`): ler a linha `File1=`.
   - M3U: a primeira linha que não começa com `#`.
   - Seguir 301/302. No máximo 3 ou 4 saltos.
   - HLS (`.m3u8`): pular.
   - `audio/mpeg`, `audio/aac` ou `audio/aacp`: tocar direto.
   - No Radio Browser o `url_resolved` já vem resolvido.
2. **Título da música (ICY):**
   - Pedir com o cabeçalho `Icy-MetaData: 1`.
   - Se a resposta trouxer `icy-metaint: N`, a cada N bytes de áudio vem
     1 byte L, seguido de L×16 bytes de texto
     `StreamTitle='Artista - Música';` (L = 0: não mudou).
   - **Esses bytes saem do fluxo antes do decodificador.**
   - O texto vem em Latin-1 ou UTF-8, depende do servidor.
   - [descrição do protocolo sem fonte oficial consultada]

## Desenho decidido (2026-11-16, com o consultor-opus)

### Requisitos
- Funcionais: buscar no Radio Browser (nome, gênero, país, mais tocadas),
  tocar MP3 e AAC/AAC+ (ADTS) por http e https, mostrar o título ICY,
  favoritas no cartão, última estação, pausa e troca pelo miniplayer.
- Não funcionais: continua tocando com a tela apagada e o app fechado;
  aguenta oscilação do Wi-Fi (anel de ~16 s); RAM interna 15–20 KB no
  pico; parar em menos de 3 s; reconecta sozinho.
- Fora (por ora): HLS (.m3u8), Ogg e FLAC por stream, Shoutcast com chave.

### Nomes
O console já tem `radio` (ESP-NOW) e o Berry tem `berry_mod_radio`, então:
serviço `services/tab5_webradio.*`, comando `webradio`, módulo Berry
`webradio`, app `main/app_webradio` (APP_WEBRADIO) com nome visível
"Rádio", parte de fundo `.nome = "Rádio"`.

### Componentes
```
 app / console / web / Berry  ──(tab5_webradio.hpp, só pedidos)──┐
                                                                  ▼
 ┌─ tarefa de rede (prio 2, pilha 12 KB PSRAM) ─┐   ┌─ laço do fundo "Rádio" (FUNDO_MIDIA, prio 5, 6 KB) ─┐
 │ esp_http_client + crt bundle, Icy-MetaData:1 │   │ janela 16 KB ← anel                                 │
 │ cortador ICY → título                         │──▶│ detecta MP3/ADTS, minimp3 / audf AAC (he=V2)        │
 │ escreve no ANEL 256 KB PSRAM (SPSC, atomics)  │   │ 3 blocos PCM → sistema_som_fluxo_tocar              │
 └──────────────────────────────────────────────┘   │ midia_publicar / fundo_estado                         │
 ┌─ tarefa do catálogo (8 KB PSRAM, por busca) ─┐   └──────────────────────────────────────────────────────┘
 │ Radio Browser (JSON, cJSON na PSRAM), clique  │   favoritas.m3u / ultima.m3u ← worker (tab5_sd_substituir)
 └──────────────────────────────────────────────┘
```
Arquivos: `tab5_webradio.hpp` (API pública), `_interno.hpp`, `.cpp` (estado,
pedidos, laço, fundo), `_anel.cpp`, `_rede.cpp`, `_decod.cpp`,
`_catalogo.cpp`, `_favoritas.cpp`.

### Decisões e trocas
| Decisão | Por quê | Custo |
|---|---|---|
| Anel próprio SPSC (dois contadores atômicos que só crescem) | sem trava e sem bloquear o laco; StreamBuffer não deixa descartar o antigo com alguém bloqueado nele | ~60 linhas próprias |
| Anel por sessão com donos contados; a rede velha vira zumbi e ninguém espera por ela | trocar, pausar ou parar não depende de a abertura (até 8 s) terminar; zumbi só escreve na própria sessão; nova conexão com zumbis vivos espera PSRAM (até 30 s) | até 256 KB extras por zumbi, por alguns segundos |
| Começa com 2,5 s no anel; seca → BUFFERIZANDO até 5 s | simples; 16 s de folga | 2,5 s de espera ao trocar de estação |
| esp_http_client (não socket cru) | redirecionamento, chunked, TLS e certificados prontos | "ICY 200 OK" (Shoutcast v1) não confirmado; plano B: cliente mínimo em esp_tls só para essas |
| `timeout_ms` 2 s por leitura, 8 s somados = travou | parada em < 3 s | — |
| Decodificador próprio (só reusa minimp3 e audf) | o da Música é preso a arquivo | módulo novo |
| Uma mídia por vez **no kernel** (`fundo`): pedido de FUNDO_MIDIA com outra na vaga pede a parada dela e entra na fila | nenhum serviço conhece o outro; `fundo_manter` é o único que muda vagas (sem corrida) | Música passa a usar `sistema_fundo_ligar` |
| Scratch do minimp3 com `pegar/soltar` contados | evita um liberar o do outro na troca | 10 linhas no componente |
| cJSON com hooks na PSRAM (boot) | 30 estações = 70–80 KB de nós internos fragmentados | vale para o sistema todo |
| Recursos: SOM + REDE; perfil `{alto_falante, radio}` | segura 180 MHz, sem sono leve, Wi-Fi sem cochilo | consumo alto: medir |

### Reconexão e erros
Espera 1, 2, 4, 8, 16, 30 s (volta ao começo após 30 s tocando bem); 5 min
sem conseguir → para com "estação fora do ar". Sem Wi-Fi: espera até 15 s
sem contar tentativa. Antes de cada conexão: maior bloco interno ≥ 32 KB e
nível ≠ CRÍTICO, senão "pouca memória".

### Segurança
URL só http/https, 1–511 bytes, sem espaço/controle, até 3 redirecionamentos
conferidos; HLS e Content-Type fora da lista branca recusados; certificado
sempre verificado (nunca rebaixa para http); textos de JSON/ICY cortados,
UTF-8 validado (Latin-1 convertido), `\r`/`\n` removidos; uuid validado
antes de `/json/url/{uuid}`; até 100 favoritas. Sem tela de opt-in: só sai
rede quando o usuário busca ou toca; o "Sobre" diz que buscas e cliques vão
ao Radio Browser.

### Fases
1. Motor + console (`webradio tocar <url>`, `parar`, `estado`) + regra da
   vaga de mídia + scratch contado.
2. Catálogo + favoritas + cJSON na PSRAM.
3. App "Rádio".
4. Página web e módulo Berry.

### Estado (16/11/2026)
Todas as 4 fases estão feitas e foram testadas no aparelho (berry):
- app `main/app_webradio`;
- página `/radio/` (`tab5_webradio_web.*`, aparece no portal quando o app
  está aberto no PC);
- módulo Berry `webradio`, global como `musica` (não precisa de `import`),
  com o exemplo `berry_exemplos/Radio.be`.

Em aberto:
- conferir o app na tela, com o dedo;
- o maior bloco livre da RAM interna cai de 103 para cerca de 65–75 KB
  depois de usar a rádio e não volta.

### Revisitar quando crescer
HLS; cliente esp_tls para "ICY 200"; RADIO_ESCUTA se o anel secar com a tela
apagada; espectro da Música reaproveitado; lista de servidores via
`/json/servers`.
