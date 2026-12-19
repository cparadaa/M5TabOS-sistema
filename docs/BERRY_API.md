# Referência rápida das APIs Berry do M5tabOS

Tudo o que um app em Berry pode chamar, numa página. A explicação de cada
parte, com exemplos, está em [BERRY.md](BERRY.md); os apps de exemplo estão
em [`berry_exemplos/`](../berry_exemplos) (o [`Mostruario.be`](../berry_exemplos/Mostruario.be)
usa toda a API).

Esta lista é tirada das tabelas de registro dos módulos
(`berry_modulos_registrar`, [`main/services/berry_apps.cpp`](../main/services/berry_apps.cpp);
cada módulo mora em [`main/services/berry/`](../main/services/berry)).
Função nova num módulo tem que entrar em três lugares: aqui, na tradução [BERRY_API.en.md](BERRY_API.en.md) e no BERRY.md. Este arquivo é a página Ajuda do app Editor (embutido no firmware, até 32 KB; em inglês, o .en.md).

## Índice

`tela` · `tema` · `sistema` · `teclado` · `cartao` · `arquivos` · `musica` · `webradio` · `lan` ·
`idioma` · `transferencia` · `rede` · `ajustes` · `camera` · `espnow` · `mesh` · `gnss` · `pinos` ·
Biblioteca padrão · Exemplos prontos · Limites

Cada módulo, função e constante tem também um nome em inglês (`screen` = `tela`, `screen.rect` = `tela.retangulo`): os dois valem e podem se misturar. As funções do script também (`def draw()` = `def desenhar()`) e o cabeçalho (`# name:` = `# nome:`). A lista completa está em `main/services/berry/berry_nomes_en.cpp` e a ajuda em inglês usa esses nomes.

Os módulos já são variáveis globais: **não** se usa `import tela`. Os módulos padrão do
Berry (`json`, `math`, `string`...) seguem a seção "Biblioteca padrão".

## Aprender a linguagem Berry

| Onde | O quê |
|---|---|
| <https://berry.readthedocs.io> | **Manual oficial** da linguagem: tipos, `var`, `def`, `class`, `for`, `try`, listas, mapas, módulos padrão |
| <https://github.com/berry-lang/berry> | O código-fonte e o README com a sintaxe em uma página |
| <https://tasmota.github.io/docs/Berry/> | Introdução prática e exemplos (do projeto Tasmota). **Atenção:** os módulos de hardware de lá (`gpio`, `wire`, `tasmota`, `lv`...) **não existem** aqui - no M5tabOS o hardware é pelos módulos desta página |

### A linguagem em 20 linhas

```berry
var n = 0                       # variável (inteiro 32 bits, real é float)
var nome = "Tab5"               # texto (UTF-8)
var l = [1, 2, 3]               # lista:  l.push(4)  l[0]  size(l)
var m = {"a": 1, "b": 2}        # mapa:   m["c"] = 3  m.contains("a")  m.keys()

def dobro(x) return x * 2 end   # função (declare ANTES de quem a chama)

if n > 0 print("positivo")
elif n == 0 print("zero")
else print("negativo") end

for i: 0 .. 9 n += i end        # 0 a 9, inclusive
for x: l print(x) end           # cada item da lista
while n > 0 n -= 1 end

var s = format("%d itens, %.1f%%", 3, 12.5)   # como o printf
import json                     # json, math, string: com import
try
  var v = json.load(cartao.ler("dados.json"))
except .. as e, msg
  print("erro: " + msg)
end

class Ponto var x, y def init(x, y) self.x = x self.y = y end end
```

## As funções que o sistema chama no seu script

Todas opcionais. Defina só as que usar.

| Função | Quando |
|---|---|
| `abrir()` | o app abriu |
| `desenhar(tudo)` | hora de pintar (`tudo` = a área chegou limpa) |
| `tocar(x, y)` | um toque (clique) |
| `dedo(x, y, pressionado)` | o dedo na tela, a cada 20 ms; `false` quando solta |
| `tecla(texto, codigo)` | tecla do teclado físico ou virtual |
| `aviso(nome)` | chegou algo de um serviço pedido em `# avisos:` |
| `fechar()` | a janela vai fechar |
| `fundo()` | a parte de fundo (com `sistema.fundo(true)`) |

**Cabeçalho do arquivo** (comentários no topo):
`# nome:` · `# cor: 0x07E0` · `# periodo: ms` · `# avisos: espnow, mesh, gps, volumes, arquivos` ·
`# orientacao: em_pe | deitado | girar | fixo` - com o teclado físico encaixado
todo app fica deitado, menos `fixo` (sempre em pé: quem usa `camera`).
**Ícone:** `icone.png` (ou `.jpg`/`.bmp`) na pasta de dados do app (`apps/Berry/<nome>/`) vira o ícone na home.

## `tela` - desenho

Só dentro de `desenhar()` (ou com `tela.alvo(camada)`). Coordenadas da área do app.

| Função | Devolve |
|---|---|
| `tela.largura()` · `tela.altura()` | int (px) |
| `tela.limpar([cor])` | - |
| `tela.texto(txt, x, y [, tam [, cor [, alinhamento]]])` | - |
| `tela.medir(txt [, tam])` | int (largura em px) |
| `tela.cortar(txt, largura [, tam])` | texto cortado com `...` |
| `tela.retangulo(x, y, l, a, cor [, cheio])` | - |
| `tela.arredondado(x, y, l, a, raio=12, cor [, cheio])` | - |
| `tela.circulo(x, y, r=10, cor [, cheio])` | - |
| `tela.triangulo(x0, y0, x1, y1, x2, y2, cor [, cheio])` | - |
| `tela.linha(x0, y0, x1, y1, cor)` | - |
| `tela.pixel(x, y, cor)` | - |
| `tela.botao(x, y, l=200, a=64, txt [, cor=azul-céu])` | - |
| `tela.dentro(x, y, rx, ry, rl, ra)` | bool (vale fora do `desenhar`) |
| `tela.cor(r, g, b)` | int (cor RGB565) |
| `tela.camada(l, a)` | camada (imagem guardada, até 8 por app) |
| `tela.alvo(c)` · `tela.alvo()` | desenhar na camada / de volta na tela |
| `tela.colar(c, x, y [, rx, ry, rl, ra])` | - |
| `tela.liberar(c)` | - |
| `tela.imagem(c, nome)` | bool: JPG/PNG/BMP da pasta do app na camada (cabe, centralizada). Chame no `abrir()` |
| `tela.imagem_tamanho(nome)` | `[l, a]` ou `nil` |

Constantes: `tela.ESQUERDA` `CENTRO` `DIREITA` · `tela.PRETO` `BRANCO` `VERMELHO`
`VERDE` `AZUL` `AMARELO` `CIANO` `LARANJA` `CINZA` `CINZA_CLARO` `ROXO` `ROSA`

## `tema` - as cores e medidas do sistema

Só constantes inteiras (cores RGB565 e medidas em px), as mesmas do visual do sistema.

`FUNDO` `SUPERFICIE` `SUPERFICIE_ALTA` `LINHA` `TEXTO` `TEXTO_2` `TEXTO_3` `DESTAQUE`
`DESTAQUE_SUAVE` `SOBRE_DESTAQUE` `SUCESSO` `ALERTA` `PERIGO` `INFO` · `APP_AZUL` `APP_CIANO`
`APP_VERDE` `APP_LIMA` `APP_AMARELO` `APP_LARANJA` `APP_VERMELHO` `APP_ROSA` `APP_ROXO`
`APP_GRAFITE` · `RAIO_P` `RAIO_M` `RAIO_G` `MARGEM` · `LETRA_LEGENDA` `LETRA_CORPO`
`LETRA_SUBTITULO` `LETRA_TITULO` `LETRA_GRANDE` · `TOQUE_MIN`

```berry
tela.limpar(tema.FUNDO)
```

## `sistema` - tempo, energia, sensores, avisos

| Função | Devolve |
|---|---|
| `sistema.redesenhar()` | - |
| `sistema.periodo([ms])` | int (o período atual) |
| `sistema.acumular([sim])` | bool |
| `sistema.dt()` | real (s desde o quadro anterior) |
| `sistema.ms()` · `sistema.us()` | int (desde o boot) |
| `sistema.agora()` | int (epoch UTC, 0 sem relógio) |
| `sistema.hora()` · `sistema.data()` | `"14:05:09"` · `"14/10/2026"` (ou `""`) |
| `sistema.hora_de(epoch)` | `"14:05"` |
| `sistema.bateria()` | int (%) |
| `sistema.energia()` | `{"pct", "volts", "ma"}` |
| `sistema.imu()` · `sistema.giro()` | `[x, y, z]` (g · graus/s) ou `nil` |
| `sistema.repouso()` | bool (tela apagada) |
| `sistema.recursos()` | `[{"recurso", "quem", "s"}]` - o que o sistema está usando e por quem (a câmera que o script ligou aparece com o nome dele) |
| `sistema.gps()` | `{"fix", "lat", "lon", "alt", "sats"}` ou `nil` |
| `sistema.wifi()` | texto |
| `sistema.rede()` | `{"ssid", "ip", "rssi", "texto"}` |
| `sistema.bip([hz=880 [, ms=100]])` | - |
| `sistema.avisar(txt [, nivel])` · `sistema.avisar()` | põe / tira aviso na barra. `nivel`: `"info"` (nada exige a pessoa), `"atencao"` (o padrão) ou `"urgente"` (exige ação); outro texto vale `"atencao"` |
| `sistema.acordado(sim)` | - (tela não apaga) |
| `sistema.log(txt)` | - (log serial) |
| `sistema.fundo(sim [, ms])` · `sistema.fundo()` | liga/desliga · bool |
| `sistema.fundo_estado(txt [, n])` | - (texto da pastilha) |
| `sistema.fundo_lista()` | lista de todas as partes de fundo do sistema: `{"nome", "estado", "classe", "ha_s", "sem_uso_s", "resumo"}`. `estado`: `"rodando"`, `"na fila"`, `"parando"` ou `"travado"`; `classe`: `"trabalho"` ou `"midia"`; `sem_uso_s` = segundos sem atividade (o sistema fecha a ociosa) |
| `sistema.memoria()` | `{"app", "berry", "orcamento"}` (bytes) |
| `sistema.memoria_nivel()` | `"normal"`, `"atencao"` ou `"critico"` (a memória do aparelho; em `"atencao"` solte o que puder) |

## `teclado`

| Função | Devolve |
|---|---|
| `teclado.abrir([tipo])` · `teclado.fechar()` | - (tipo do campo: `"texto"` (padrão), `"ascii"`, `"senha"`, `"numero"`, `"busca"`, `"paragrafo"`, `"codigo"`, `"comando"`) |
| `teclado.aberto()` · `teclado.fisico()` | bool |

Constantes: `teclado.ENTER` `APAGAR` `ESC` `TAB` `ESQUERDA` `DIREITA` `CIMA` `BAIXO` `DEL`

## `cartao` - arquivos do app

Só a pasta do app: `/sdcard/apps/Berry/<nome do app>/`. Só nome de arquivo, sem pasta. Texto `nil` vira `""` e número vira texto.

| Função | Devolve |
|---|---|
| `cartao.ler(nome)` | texto (até 64 KB) ou `nil` |
| `cartao.gravar(nome, texto)` | bool |
| `cartao.anexar(nome, texto)` | bool |
| `cartao.existe(nome)` | bool |
| `cartao.lista()` | lista de nomes |

## `arquivos` - os discos (vê tudo, altera só a própria pasta)

Fora da pasta do app: só listar e **copiar para dentro**. Dentro: tudo.

| Função | Devolve |
|---|---|
| `arquivos.volumes()` | `[{"raiz", "tipo", "nome", "disponivel"}]` |
| `arquivos.pasta()` | o caminho da pasta do app |
| `arquivos.lista(pasta [, filtro])` | `[{"nome", "tipo", "pasta", "bytes", "data", "caminho"}]` ou `nil` |
| `arquivos.copiar(origem_ou_lista [, subpasta])` | `true` (começou) ou o texto do motivo |
| `arquivos.estado()` | `{"fase", "pct", "itens", "feitos", "atual", "erro", "meu"}` |
| `arquivos.cancelar()` | - |
| `arquivos.ler(caminho)` | texto (até 64 KB) - só na pasta do app; caminho absoluto com `..` levanta `arquivos_error` |
| `arquivos.apagar(c)` · `renomear(c, nome)` · `criar_pasta(nome)` | bool - só na pasta do app |

## `musica` - o tocador do sistema

| Função | Devolve |
|---|---|
| `musica.pasta()` | nome da pasta de música ou `nil` |
| `musica.pendrive()` | nome do pendrive no USB-A ou `nil` |
| `musica.lista([sub])` | `[{"nome", "titulo", "pasta", "caminho"}]` ou `nil` |
| `musica.tocar(sub, i)` | bool |
| `musica.pausar()` · `proxima()` · `anterior()` · `parar()` | - |
| `musica.ir_para(ms)` | - |
| `musica.estado()` | `{"ativo", "tocando", "titulo", "artista", "album", "pos", "dur", "idx", "n", "pasta", "playlist", "caminho", "aleatorio", "repetir", "erro", "kbps", "hz"}` |
| `musica.espectro()` | lista de `musica.FAIXAS` (32) valores 0..255, ou `nil` |
| `musica.volume([v])` | int 0..100 |
| `musica.cor([c])` | int |
| `musica.aleatorio([b])` | bool |
| `musica.repetir([r])` | int (0 não, 1 fila, 2 a mesma) |
| `musica.playlists()` | `[{"nome", "id"}]` |
| `musica.playlist(id)` | `[{"caminho", "titulo"}]` ou `nil` |
| `musica.playlist_criar(nome)` | id ou `nil` |
| `musica.playlist_apagar(id)` | bool |
| `musica.playlist_por(id, caminho)` · `playlist_tirar(id, caminho)` | bool |
| `musica.playlist_tocar(id [, i])` | bool |
| `musica.capa()` | caminho do JPEG/PNG ou `nil` |
| `musica.duracao(caminho)` | int (ms) |

Caminhos: relativos à pasta de música (`"Rock/x.mp3"`) ou absolutos num disco (`"/usb/Rock/x.mp3"`).

## `webradio` - o rádio online do sistema

O serviço abre a conexão, decodifica e toca com a janela fechada (MP3 e AAC); o script só pede e mostra. Uma estação é um mapa `{"uuid", "nome", "url", "codec", "kbps", "pais", "tags"}` (só `url` é obrigatória ao tocar). Argumento do tipo errado ou texto grande demais levanta `webradio_error`.

| Função | Devolve |
|---|---|
| `webradio.tocar(url [, nome])` | bool (pedido aceito; o resultado aparece em `estado()`) |
| `webradio.tocar_estacao(mapa)` | bool |
| `webradio.pausar()` · `parar()` | - (pausar no rádio ao vivo desconecta; voltar reconecta) |
| `webradio.pular(passo)` | - (próxima `> 0` / anterior `< 0` das favoritas) |
| `webradio.estado()` | `{"ativo", "fase", "uuid", "nome", "titulo", "formato", "hz", "canais", "kbps", "anel_ms", "anel_pct", "secas", "reconexoes", "quadros_ruins", "dec_max_us", "ram_interna_min", "erro"}`; `fase`: `"parada"`, `"conectando"`, `"carregando"`, `"tocando"`, `"pausada"`, `"reconectando"`, `"erro"` |
| `webradio.buscar(tipo, termo)` | bool (`false` = já há busca em curso ou termo inválido); `tipo`: `"nome"`, `"tag"`, `"pais"` (2 letras), `"top"` (as do Brasil; o termo é ignorado) |
| `webradio.resultados()` | `{"fase", "erro", "lista"}`; `fase`: `"vazio"`, `"buscando"`, `"pronto"`, `"erro"`; `lista`: até 30 estações |
| `webradio.favoritas()` | lista de estações (até 100; vazia até o cartão carregar) |
| `webradio.favoritar([estacao [, sim]])` | bool; sem estação (ou `nil`) vale a atual; `sim=false` tira |
| `webradio.e_favorita(uuid_ou_url)` | bool |
| `webradio.ultima()` · `atual()` | estação ou `nil` |
| `webradio.versao()` | int, muda quando o estado, a busca ou as favoritas mudam (só releia e redesenhe quando mudar) |

## `lan` - a análise da rede

O serviço varre a rede em que o aparelho já está (cerca de 30 s), descobre fabricante, nome e tipo de cada aparelho e guarda o relatório no cartão; o script só pede e mostra. Nenhuma função bloqueia. Erro de memória levanta `lan_error`.

| Função | Devolve |
|---|---|
| `lan.analisar()` | bool (pedido aceito ou já em curso; `false` = sem Wi-Fi ou pouca memória, o motivo vem em `estado()["erro"]`) |
| `lan.cancelar()` | - (uma análise cancelada não salva) |
| `lan.portas()` | bool (pede a verificação de 24 portas de cada aparelho, ~1 min; só com análise pronta desta rede e 60 s depois da última; `false` = o motivo vem em `estado()["erro"]`). Abre conexões nos aparelhos e pode disparar alarme em rede de empresa: avise a pessoa e peça confirmação antes |
| `lan.qualidade()` | bool (pede o teste de ping, DNS, caminho e velocidade, ~30 s e até 20 MB; mesmas exigências de `portas()`, sem os 60 s) |
| `lan.estado()` | `{"fase", "pct", "n", "duracao_ms", "erro", "recusa", "rodando", "modo", "tem_analise", "tem_anterior", "n_novos", "n_sumidos", "n_mudou_ip", "tem_qualidade"}`; `fase`: `"parada"`, `"resumo"`, `"redes"`, `"aparelhos"`, `"nomes"`, `"servicos"`, `"ip_publico"`, `"salvando"`, `"portas"`, `"ping"`, `"dns"`, `"traceroute"`, `"velocidade"`, `"pronta"`, `"cancelada"`, `"erro"`; `modo` = a ação atual ou a última: `"analise"`, `"portas"`, `"qualidade"`; `pct` 0 a 100; `n` = aparelhos achados até agora; `duracao_ms` = quanto a ação levou (0 enquanto não mediu); `tem_analise` liga `portas()` e `qualidade()`; `tem_anterior` = havia uma análise anterior desta rede para comparar |
| `lan.qualidade_resultado()` | `{"quando", "ping_gw", "ping_inet", "inet_alvo", "dns_ms", "dns_max_ms", "saltos", "chegou", "down_kbps", "down_bytes", "down_ms", "erro_vel"}` ou `nil` sem teste; `ping_gw` e `ping_inet` = `{"enviados", "recebidos", "min", "med", "max", "jitter", "perda"}` (ms; `perda` em %); `dns_ms`/`dns_max_ms` = -1 se falhou; `saltos` = lista de `{"ip", "ms"}` (`ms` -1 = sem resposta); `down_kbps` = o máximo que o Tab5 recebe pelo Wi-Fi 2,4 GHz, não a velocidade do plano (0 = não mediu, o motivo vem em `erro_vel`) |
| `lan.historico()` | `{"tem_anterior", "novos", "sumidos", "mudou_ip"}`: `novos` e `mudou_ip` = quantos (quem são vem de `aparelhos()`, campos `novo` e `ip_antes`); `sumidos` = lista (até 32) de `{"ip", "mac", "nome", "tipo"}` |
| `lan.resumo()` | `{"ssid", "bssid", "canal", "canal2", "rssi", "autenticacao", "padrao", "pais", "ip", "mascara", "gateway", "dns1", "dns2", "mac", "prefixo", "ip_publico"}` (IPs e MACs como texto, MAC `"aa:bb:cc:dd:ee:ff"`), ou `nil` sem análise |
| `lan.aparelhos()` | lista (até 254, em ordem de IP) de `{"ip", "mac", "nome", "fabricante", "tipo", "gateway", "este", "mac_privado", "portas", "servicos", "upnp", "detalhe", "novo", "ip_antes"}`; `portas` = lista dos números abertos, ou `nil` se não foram verificadas (`[]` = verificadas, nenhuma aberta); `servicos` e `upnp` = listas de ids (`"googlecast"`, `"airplay"`, `"igd"`, `"renderer"`...); `detalhe` = "fabricante modelo" ou o banner HTTP; `novo` = não estava na análise anterior; `ip_antes` = o IP anterior se mudou (senão `""`); `tipo`: `"desconhecido"`, `"roteador"`, `"este"`, `"rede"`, `"celular"`, `"computador"`, `"tv"`, `"impressora"`, `"camera"`, `"casa"`, `"console"`, `"alto-falante"`, `"nas"` (ver `docs/REDE_ANALISE.md`) |
| `lan.vizinhas()` | lista (até 40) das redes em volta: `{"ssid", "bssid", "rssi", "canal", "canal2", "autenticacao", "padrao"}` |
| `lan.versao()` | int, muda a cada passo da análise (só releia e redesenhe quando mudar) |

## `idioma` - o idioma da interface

Quem escolhe é a pessoa, em Ajustes > Idioma; o app só lê.

| Função | Devolve |
|---|---|
| `idioma.atual()` | o código: `"pt"`, `"en"`, `"fr"`... |
| `idioma.nome()` | o nome no próprio idioma: `"Português"`, `"English"`... |
| `idioma.tr(texto)` | a frase do sistema no idioma atual (`"Cancelar"` → `"Cancel"`); sem tradução, a mesma |
| `idioma.escolher(pt, en)` | a frase do app: `pt` em português, `en` em qualquer outro idioma |

```berry
tela.botao(20, 20, 300, 80, idioma.escolher("Começar", "Start"), tela.VERDE)
```

## `transferencia` - copiar e colar texto

A mesma área de transferência do sistema: o que se copia no Mesh, no ESP-NOW
ou nas Notas aparece aqui, e o contrário. Um texto só, até 4 KB.

| Função | Devolve |
|---|---|
| `transferencia.copiar(texto)` | `true` se guardou |
| `transferencia.colar()` | o texto copiado (`""` = vazia) |

## `rede` - internet (HTTP e HTTPS)

O script **nunca espera a rede**: `rede.pedir()` só começa o pedido e volta na hora;
o download roda em segundo plano. Olhe `rede.estado()` no `desenhar()` (o app é
redesenhado quando o pedido termina) e leia `rede.resposta()` quando estiver pronto.
Um pedido por vez no aparelho inteiro, e a resposta é só de quem pediu.
Ao fechar o app, o pedido é cancelado e a resposta não lida é descartada.

| Função | Devolve |
|---|---|
| `rede.ip()` | `{"conectado", "ip", "mascara", "gateway", "dns1", "dns2", "ipv6", "mac", "nome"}` ou `nil` sem interface de Wi-Fi |
| `rede.pedir(url [, max_bytes])` | bool - `true` = começou. `url` começa com `http://` ou `https://` (até 255 letras; segue redirecionamentos). `max_bytes`: padrão 64 KB, no máximo 256 KB (o que passar é cortado). `false` = já há um pedido em curso (de qualquer app), há uma resposta não lida de OUTRO app, ou URL inválida. Uma resposta não lida do próprio app é descartada |
| `rede.estado()` | `"parado"`, `"baixando"`, `"pronto"` ou `"erro"` |
| `rede.resposta()` | `{"status", "texto", "tipo", "final", "ms", "erro"}` quando `"pronto"` ou `"erro"`, e **libera** o resultado (o estado volta a `"parado"`); `nil` se não há resposta. `status` 0 = não conectou (`erro` diz por quê); `tipo` = Content-Type; `final` = a URL depois dos redirecionamentos |
| `rede.cancelar()` | - (desiste do pedido, ou joga fora a resposta não lida) |
| `rede.codificar(texto)` | o texto pronto para uma URL (`"a b&c"` → `"a+b%26c"`) |

```berry
# nome: Clima
var temp = ""

def tocar(x, y)                      # um toque começa o pedido
  var q = rede.codificar("Sao Paulo")
  if !rede.pedir("https://wttr.in/" + q + "?format=3") temp = "ocupado" end
end

def desenhar(tudo)
  var e = rede.estado()
  if e == "baixando"
    temp = "buscando..."
  elif e == "pronto" || e == "erro"
    var r = rede.resposta()          # lê e libera
    temp = e == "pronto" ? r["texto"] : r["erro"]
  end
  tela.texto(temp, 20, 20, 3, tela.BRANCO)
end
```

## `ajustes` - as preferências da pessoa

Brilho e volume o script pode mudar (é o que a barra de cima faz); o resto é só leitura.

| Função | Devolve |
|---|---|
| `ajustes.brilho([pct])` | int 0..100 - com argumento aplica na hora e grava. Na escala do olho, a mesma da barra de Ajustes; 0 não apaga a tela (há um mínimo) |
| `ajustes.volume([pct])` | int 0..100 - o mesmo de `musica.volume` |
| `ajustes.tela_segundos()` | int - segundos sem toque até a tela apagar |
| `ajustes.casa()` | `[lat, lon]` ou `nil` se a pessoa não configurou |
| `ajustes.fuso()` | int - minutos a partir do UTC (`-180` = UTC-3) |

## `camera`

| Função | Devolve |
|---|---|
| `camera.ligar([y [, altura]])` · `camera.desligar()` | - · - |
| `camera.ligada()` | bool |
| `camera.faixa()` | `[y, altura]` ou `nil` |
| `camera.erro()` | texto |
| `camera.foto([nome])` | bool (grava `.bmp` na pasta do app) |
| `camera.foto_estado()` | `""`, `"capturando"`, `"gravando"`, `"ok"`, `"falhou"` |
| `camera.ultima()` | nome do último arquivo |

## `espnow`

| Função | Devolve |
|---|---|
| `espnow.estado()` | `{"codigo", "texto"}` |
| `espnow.pronto()` | bool |
| `espnow.enviar(texto)` | bool |
| `espnow.enviar_para(mac, texto)` | bool - direto para um MAC (`"AA:BB:CC:DD:EE:01"`) |
| `espnow.enviar_todos(texto [, mac])` | bool - em todos os canais (1 a 13); sem `mac`, difusão. O Wi-Fi cai por alguns segundos e volta sozinho |
| `espnow.n()` · `espnow.msg(i)` | int · `{"texto", "minha", "quando", "de", "envio", "espressif", "canal", "rssi"}` |
| `espnow.total()` | int (sobe a cada mensagem) |
| `espnow.janela(sim)` | - |
| `espnow.nao_lidas()` · `espnow.marcar_lidas()` | int · - |
| `espnow.canal()` · `canal_fixo()` · `fixar_canal(c)` | int · int · bool |
| `espnow.visita_possivel()` · `espnow.ronda()` | bool - dá para escutar os outros canais sem soltar o Wi-Fi (conectado, C6 v4, sem canal fixo)? · bool - escuta os canais 1-13 agora, sem bloquear |
| `espnow.pares()` | `[{"mac", "canal", "rssi", "ms"}]` - aparelhos ouvidos (`ms` = há quanto tempo; `canal` 0 = não sabido) |
| `espnow.mac()` · `vistos()` · `ultimo()` | texto · int · int (ms) |

## `mesh` (Meshtastic, leitura e mensagem direta)

| Função | Devolve |
|---|---|
| `mesh.estado()` | `{"ativo", "no_ar", "nos", "nao_lidas"}` |
| `mesh.n_msgs()` · `mesh.msg(i)` | int · `{"de", "nome", "texto", "quando", "canal", "direta", "snr", "mqtt", "minha"}` |
| `mesh.total()` | int |
| `mesh.n_nos()` · `mesh.no(i)` | int · `{"num", "id", "nome", "curto", "snr", "idade", "bateria", "saltos", "mqtt", "favorito"[, "lat", "lon"]}` |
| `mesh.meu()` | int (nosso nó) |
| `mesh.enviar(numero, texto)` | bool - mensagem **direta** para um nó (o `num` de `mesh.no(i)`); `true` = entrou na fila de envio |

`mesh.enviar` tem limites, porque um script não sai falando num canal público:
só mensagem direta para **um** nó (nunca difusão), recusa (`false`) o número `0`,
o `0xFFFFFFFF` (difusão) e o próprio nó, texto vazio ou com mais de 200 bytes,
e aceita **no máximo uma a cada 10 s no aparelho inteiro** (somando todos os apps).

O inteiro do Berry aqui tem 32 bits com sinal: número de nó acima de
2147483647 aparece **negativo** em `mesh.no(i)["num"]` e `mesh.meu()` (a
difusão `0xFFFFFFFF` é `-1`). Use o número como veio; escrito por extenso
(`4294967295`) o Berry o corta para 2147483647, que é outro nó.

## `gnss` - satélites do GPS no Grove

| Função | Devolve |
|---|---|
| `gnss.ligar()` · `desligar()` · `ligado()` | bool |
| `gnss.satelites()` | `[{"sis", "prn", "elev", "azim", "snr", "pos", "idade"}]` ou `nil` |
| `gnss.versao()` | int (muda a cada rodada) |
| `gnss.tempo()` | `{"valida", "fix", "ano", "mes", "dia", "hora", "min", "seg"}` (UTC) |

## `pinos` - os pinos livres (M5-Bus e Grove)

`pinos.lista()` dá os pinos livres: G2 G3 G4 G5 G6 G7 G16 G17 G18 G19 G35 G45 G47 G48 G51 G52
e G53 G54 (Grove, só se Mesh e GPS não o usam). Os do sistema nunca. Erro vira exceção
`pinos_error` (use `try`). Fechar o app solta tudo. Os pinos são de 3,3 V: nada de 5 V neles.

| Função | Faz |
|---|---|
| `pinos.saida(g)` · `escrever(g, 0/1)` | pino de saída (LED, relé) |
| `pinos.entrada(g [, pinos.CIMA/BAIXO])` · `ler(g)` | entrada, com resistor interno opcional; `ler` → 0/1 |
| `pinos.analogico(g)` | milivolts (0 a ~3100). Só G16-G19 e G51-G54 |
| `pinos.pwm(g, hz, porcento)` | PWM 1 a 40000 Hz (servo: `pwm(g, 50, 7.5)`). Até 6 pinos, 3 frequências |
| `pinos.soltar(g)` | devolve o pino |
| `pinos.i2c(sda, scl [, hz])` | abre I2C (padrão 100000) → id (1 ou 2) |
| `pinos.i2c_procurar(id)` | `[endereços]` que responderam |
| `pinos.i2c_escrever(id, end, [bytes])` | escreve |
| `pinos.i2c_ler(id, end, n [, registro])` | `[bytes]`; com registro, escreve ele antes |
| `pinos.serial(tx, rx, baud)` | abre serial → id (1 ou 2); `-1` = sem esse lado |
| `pinos.serial_enviar(id, texto)` · `serial_receber(id)` | envia; recebe o que chegou (`""` = nada, não espera) |
| `pinos.i2c_fechar(id)` · `serial_fechar(id)` | fecha |

## Biblioteca padrão do Berry disponível

| Módulo / função | Para quê |
|---|---|
| `print`, `str`, `int`, `real`, `bool`, `number`, `size`, `type`, `classname`, `isinstance`, `format`, `assert`, `compile` | funções de base |
| `import string` | `format`, `find`, `split`, `replace`, `count`, `toupper`, `tolower`, `startswith`, `endswith`, `byte`, `char`, `hex`, `tr`, `escape` |
| `import math` | `sin` `cos` `tan` `atan2` `sqrt` `pow` `exp` `log` `log10` `abs` `floor` `ceil` `round` `min` `max` `deg` `rad` `rand` `srand` `pi` ... |
| `import json` | `json.load(texto)` · `json.dump(valor)` |
| `import time` | `time.time()` · `time.dump(t)` · `time.clock()` |
| `import global` | ler/criar variáveis globais por nome |
| `import gc` | `gc.collect()` · `gc.allocated()` |
| `import strict` | obriga declarar variáveis com `var` |

Listas: `push` `pop` `insert` `remove` `find` `size` `resize` `clear` `concat` `reverse` `copy` `keys`.
Mapas: `find` `contains` `insert` `remove` `size` `keys`.

**Não existem aqui:** `open()`, `load("arquivo")`, `save()` (arquivo só pelos
módulos `cartao` e `arquivos`) e o módulo `os`. Não use `input()`: não há quem digite no
console de um app (ele devolve `""`). Também não há o módulo `introspect`,
nem `bytes` apontando para um endereço (`bytes(ptr, n)`).

## Exemplos prontos

Contador com botão:

```berry
# nome: Contador
var n = 0
def desenhar(tudo)
  tela.limpar(tema.FUNDO)
  tela.texto(str(n), 40, 40, 6, tema.TEXTO)
  tela.botao(40, 200, 240, 80, "+1", tema.APP_VERDE)
end
def tocar(x, y)
  if tela.dentro(x, y, 40, 200, 240, 80) n += 1 sistema.redesenhar() end
end
```

Buscar JSON na internet (sem esperar):

```berry
import json
# nome: Busca
# periodo: 500
var msg = "toque para buscar"
def tocar(x, y) if rede.pedir("https://example.com/dados.json") msg = "buscando..." end end
def desenhar(tudo)
  var e = rede.estado()
  if e == "pronto"
    var r = rede.resposta()
    try msg = str(json.load(r["texto"])["valor"]) except .. msg = "JSON ruim" end
  elif e == "erro" msg = rede.resposta()["erro"] end
  tela.limpar(tema.FUNDO)
  tela.texto(msg, 20, 20, 3, tema.TEXTO)
end
```

Salvar e ler dados do app:

```berry
import json
# nome: Dados
var d = {"cliques": 0}
def abrir()
  var t = cartao.ler("dados.json")
  if t != nil d = json.load(t) end
end
def tocar(x, y)
  d["cliques"] += 1
  cartao.gravar("dados.json", json.dump(d))
  sistema.redesenhar()
end
def desenhar(tudo)
  tela.limpar(tema.FUNDO)
  tela.texto(format("%d cliques", d["cliques"]), 20, 20, 3, tema.TEXTO)
end
```

Ler a IMU:

```berry
# nome: Nivel
def abrir() sistema.periodo(100) end
def desenhar(tudo)
  var a = sistema.imu()
  tela.limpar(tema.FUNDO)
  if a != nil
    tela.texto(format("x %.2f  y %.2f  z %.2f", a[0], a[1], a[2]), 20, 20, 3, tema.TEXTO)
  end
end
def fechar() sistema.periodo(0) end
```

## Limites

- Memória: todas as máquinas Berry somam no máximo **4 MB**; passou, `memory_error`.
- Tempo: **2 s** por evento, **5 s** para abrir, **200 ms** por `fundo()`; passou, `tempo_esgotado` (não é pego por `try/except`).
- Até 16 apps em `apps/Berry/`, 8 camadas por app.
- Conferir no Mac antes de copiar: `testes/checar_be.sh MeuApp.be`.
