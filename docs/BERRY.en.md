# Apps in Berry

*[Versão em português](BERRY.md)*

A [Berry](https://berry.readthedocs.io) app is **a `.be` file on the card**.
There is nothing to compile and no tool to install: write it in a text editor,
copy it to the card (in USB drive mode the icon shows up as soon as you eject).

**All the functions on a single page, plus links to learn the language:
[BERRY_API.en.md](BERRY_API.en.md).**

The examples are in [`berry_exemplos/`](../berry_exemplos): [`Ola.be`](../berry_exemplos/Ola.be)
is the first step, and [`Mostruario.be`](../berry_exemplos/Mostruario.be) uses the **whole** API,
one tab per part of the system. It is the template for a new app.
[`Registro.be`](../berry_exemplos/Registro.be) is the template for an app that **keeps
running with the window closed** (see [Background part](#background-part)), and
[`Azimutal.be`](../berry_exemplos/Azimutal.be) is the system's Azimutal redone as a
script (sky, satellites and background recording).

## Install

The firmware ships with an example app, **Ola Berry** (`berry_exemplos/Ola.be`):
on the first boot with a card that does not have `apps/Berry/` yet, the system
writes it there. It shows, in tabs, what a script can do - time and network,
buttons and beep, a notice in the bar, data saved on the card, the
accelerometer, drawing with your finger and the disks. Once deleted, it does not
come back.

1. Copy the `.be` to the card's **`apps/Berry/`** folder. The folder is created
   by itself on the first boot with a card.
2. The apps are read at boot (up to 16) and **again when the card comes back
   from USB drive mode**: copy it from the computer and eject, and the icon
   shows up on the home screen without a restart. Copied some other way (card
   in a reader)? Restart, or use `berry reler` in the console.
3. The app appears on the home screen with the file name, or the one from the
   header.

Another way to install: in the **Arquivos** (Files) app, tapping a `.be` (from a
USB drive, for example) copies it to `apps/Berry/` and the icon appears right
away.

## Remove

**Hold the app's icon** on the home screen (as if to move it) and
**drag it to the "Remover" strip** that appears at the top; release and confirm.
The `.be` and the app's data folder (`apps/Berry/<name>/`) go to the **card's
trash** - Arquivos recovers them until it is emptied. System apps do not show
the strip. Deleting or moving the `.be` in Arquivos also removes the icon right
away.

## The file

```berry
# nome: Meu App          (optional) the name under the icon
# cor: 0x07E0            (optional) the icon color, RGB565
# periodo: 1000          (optional) redraw by itself every N ms
# avisos: espnow         (optional) redraw RIGHT AWAY when something arrives: espnow, mesh, gps, volumes, arquivos
# orientacao: em_pe      (optional) em_pe (default), deitado or girar (follows the device)

var contador = 0         # what is outside the functions runs once, on open

def desenhar(tudo)
  tela.texto("Contador: " + str(contador), 40, 40, 4)
  tela.botao(40, 120, 300, 90, "+1")
end

def tocar(x, y)
  if tela.dentro(x, y, 40, 120, 300, 90) contador += 1 end
end
```

A function can only be called by code that comes **after** it in the file
(Berry rejects a name it has not seen yet): write the helpers at the top.

### The functions the system calls (all optional)

| function | when |
|---|---|
| `abrir()` | the app opened (after the code outside the functions) |
| `desenhar(tudo)` | time to paint. The area arrives **clear** and the frame goes on screen all at once, without flicker: draw the whole screen, always (`tudo` is `true`). With `sistema.acumular(true)` it no longer arrives clear - see [Layers and accumulate](#layers-and-accumulate) |
| `tocar(x, y)` | a click, in app-area coordinates (the same as for drawing). After it the system redraws |
| `dedo(x, y, pressionado)` | the finger **while** it is on the screen (dragging, drawing, game), every 20 ms; one last time with `pressionado = false` when it leaves. After each one the system redraws |
| `tecla(texto, codigo)` | a key, from the **physical or the virtual keyboard**: `texto` is what was typed (UTF-8), or `""` and `codigo` says which special key (`teclado.ENTER`, `APAGAR`...) |
| `aviso(nome)` | a service requested in `# avisos:` published something (`"espnow"`, `"mesh"`, `"gps"`, `"volumes"` - a USB drive came in or went out, `"arquivos"` - the copy progressed or finished). The system already redraws by itself afterwards; the function is for whatever else the app wants to do (mark as read, play a beep) |
| `fechar()` | the window is about to close |
| `fundo()` | the **background part**: with `sistema.fundo(true)` the system calls it from time to time, with the window open **or closed** - see [Background part](#background-part) |

## `tela` module

Coordinates are relative to the app area (0,0 is the top corner, below the bar).
The functions that draw only work **inside `desenhar()`**.

| function | what it does |
|---|---|
| `tela.largura()`, `tela.altura()` | the size of the area. With the virtual keyboard open, `altura()` already subtracts it |
| `tela.texto(txt, x, y [, tam [, cor [, alinhamento]]])` | text; `tam` N = N×8 px of height (default 3, accepts 2.5). `alinhamento`: `tela.ESQUERDA` (default), `CENTRO` or `DIREITA` - `x` is the start, the middle or the end of the text |
| `tela.medir(txt [, tam])` | the width in px that this text would take up |
| `tela.cortar(txt, largura [, tam])` | the text cut to fit in `largura` px, with `...` at the end when cut (an accent never breaks). For song, contact and file names |
| `tela.retangulo(x, y, l, a, cor [, cheio])` | rectangle (filled by default) |
| `tela.arredondado(x, y, l, a, raio, cor [, cheio])` | rectangle with rounded corners |
| `tela.circulo(x, y, r, cor [, cheio])` | circle |
| `tela.triangulo(x0, y0, x1, y1, x2, y2, cor [, cheio])` | triangle |
| `tela.linha(x0, y0, x1, y1, cor)` | line |
| `tela.pixel(x, y, cor)` | a single dot |
| `tela.botao(x, y, l, a, txt [, cor])` | the system button |
| `tela.limpar([cor])` | paints the whole area |
| `tela.dentro(x, y, rx, ry, rl, ra)` | is the point inside the rectangle? (for `tocar`; works outside `desenhar`) |
| `tela.cor(r, g, b)` | a color from 0–255 |
| `tela.camada(l, a)` | creates a stored image (see below) |
| `tela.alvo(c)` / `tela.alvo()` | redirects all `tela` drawing to layer `c` / goes back to the screen |
| `tela.colar(c, x, y [, rx, ry, rl, ra])` | copies the layer (or the piece `rx, ry, rl, ra` of it) to the screen |
| `tela.liberar(c)` | deletes the layer and gives the memory back |
| `tela.imagem(c, name)` | reads an image (JPG, PNG, BMP, QOI; GIF first frame) from the app folder into layer `c`, at the largest scale that fits (only shrinks), centered. `true` = read. Reads the card and decodes: call it in `open()`, not every frame; then just `tela.colar` |
| `tela.imagem_tamanho(name)` | `[width, height]` of the image, or `nil` - to create a layer of the right size |
| `tela.PRETO`, `BRANCO`, `VERMELHO`, `VERDE`, `AZUL`, `AMARELO`, `CIANO`, `LARANJA`, `CINZA`, `CINZA_CLARO`, `ROXO`, `ROSA` | ready-made colors |

## `sistema` module

| function | what it does |
|---|---|
| `sistema.redesenhar()` | asks for `desenhar` to be called again |
| `sistema.periodo([ms])` | changes the `# periodo:` while the app is open (0 = only when asked); with no argument, returns the current one. E.g.: 16 on an animated tab, 1000 on a clock one |
| `sistema.acumular([sim])` | `true`: the frame does not arrive clear, draw only what changed (see below) |
| `sistema.dt()` | seconds between this frame and the previous one **on screen**. To animate by time: `x += velocidade * sistema.dt()` |
| `sistema.ms()` | milliseconds since boot (to measure time) |
| `sistema.us()` | microseconds, to measure short stretches (only the difference between two readings counts) |
| `sistema.hora()` | `"14:05:09"` in local time, or `""` with no clock set |
| `sistema.hora_de(epoch)` | `"14:05"` in local time, for the time of a message (`""` if 0) |
| `sistema.data()` | `"14/10/2026"`, or `""` |
| `sistema.agora()` | seconds since 1970 (UTC), or 0 |
| `sistema.bateria()` | charge in % |
| `sistema.energia()` | `{"pct", "volts", "ma"}`; `ma` > 0 = charging |
| `sistema.imu()` | `[ax, ay, az]` in g, or `nil`. The app that uses it gets a new reading every frame |
| `sistema.giro()` | `[gx, gy, gz]` in degrees/s, or `nil`. The gyroscope is only on while some script calls it (5 s without a call, it turns off and comes back on the next call) |
| `sistema.repouso()` | `true` with the screen off. For the background part to space out its own rhythm: each `fundo()` wakes the device from light sleep |
| `sistema.gps()` | `nil` with no GPS on the Grove; otherwise `{"fix", "lat", "lon", "alt", "sats"}` |
| `sistema.wifi()` | the Wi-Fi state as text |
| `sistema.rede()` | `{"ssid", "ip", "rssi", "texto"}`; empty `ip` = no connection |
| `sistema.bip(hz, ms)` | a beep |
| `sistema.avisar(txt [, nivel])` / `sistema.avisar()` | puts / removes a notice in the status bar. `nivel`: `"info"`, `"atencao"` (default) or `"urgente"` |
| `sistema.acordado(sim)` | `true`: the screen does not turn off while the app is open |
| `sistema.log(txt)` | writes to the serial log |
| `sistema.fundo(sim [, ms])` / `sistema.fundo()` | turns the [background part](#background-part) on / off (calls `fundo()` every `ms`, default 1000, minimum 100); with no argument, says whether it is running |
| `sistema.fundo_estado(txt [, n])` | the text of the pill in the status bar while the background runs (`"42 amostras"`) |
| `sistema.memoria()` | `{"app", "berry", "orcamento"}` in bytes: what **this** machine uses, what all Berry machines add up to, and their ceiling |

## Layers and accumulate

By default the app redraws **the whole screen** on every frame: it is the
simple way, and on a screen of text and buttons it costs a few ms. But drawing
costs per pixel, and there are two situations where redrawing everything is
wasteful: **a small thing moving on a full screen**, and **a drawing that only
grows** (painting with your finger, a moving chart). For those:

**`sistema.acumular(true)`** - the frame stops arriving clear: what you drew
stays on the screen. `desenhar(tudo)` now says what to do:

- `tudo = true`: the area **was** cleared (the app opened, the screen rotated,
  the keyboard opened, it came back from the lock, or you just turned accumulate
  on) - draw everything;
- `tudo = false`: draw **only what changed** since the last frame, and erase
  yourself whatever moved out of place (a black rectangle on top).

**Layers** - images stored in memory, of any size you want (up to 8 per
app, adding up to 4 screens). After `tela.alvo(c)`, every `tela` function
draws on it - **on any event**, not only in `desenhar()`. `tela.alvo()`
goes back to the screen, and `tela.colar(c, x, y)` puts the layer on the screen.
Use it for what is expensive to draw and changes little (a game's background, a
chart) and for keeping what cannot be redone (a painting).

```berry
var pintura = tela.camada(tela.largura(), 800)
var novos = []
sistema.acumular(true)

def dedo(x, y, pressionado)
  if !pressionado return end
  tela.alvo(pintura)                      # paints on the layer: it is kept
  tela.circulo(x, y, 6, tela.AMARELO)
  tela.alvo()
  novos.push([x, y])                      # and notes it down for the next frame
end

def desenhar(tudo)
  if tudo
    tela.colar(pintura, 0, 0)             # the area was cleared: the whole painting
  else
    for p: novos tela.circulo(p[0], p[1], 6, tela.AMARELO) end   # only the new part
  end
  novos = []
end
```

The **Dedo** tab of [`Mostruario.be`](../berry_exemplos/Mostruario.be) is this full example. Pasting
costs per pixel just like drawing (see `Bench.be`): paste the whole layer only
when `tudo`, and pieces (`rx, ry, rl, ra`) to restore the background under
something that moves.

## `teclado` module

The virtual keyboard is **the system's** (the same one used for the Wi-Fi
password): the app only opens and closes it. Keys arrive in `tecla(texto, codigo)`,
just like those from the physical keyboard - the same code serves both.

| function | what it does |
|---|---|
| `teclado.abrir([tipo])`, `teclado.fechar()` | shows / hides the virtual one, at the bottom of the area. While open, `tela.altura()` shrinks: draw down to it. The `tipo` says what the field is, as in the system apps: `"texto"` (the default), `"ascii"` (server, user), `"senha"` (password), `"numero"` (digits only), `"busca"` (search), `"paragrafo"` (capital at the start of the sentence and accents; the green key is a new line), `"codigo"`, `"comando"`. While open, calling again only changes the type. The green key arrives as `teclado.ENTER` in all of them |
| `teclado.aberto()` | is it on the screen? (its ✕ closes it by itself and sends `ESC`) |
| `teclado.fisico()` | is there a physical keyboard on ExtPort1? |
| `teclado.ENTER`, `APAGAR`, `ESC`, `TAB`, `ESQUERDA`, `DIREITA`, `CIMA`, `BAIXO`, `DEL` | the special key codes |

```berry
def tecla(texto, codigo)
  if texto != ""                    campo += texto
  elif codigo == teclado.ENTER      enviar(campo)  campo = ""
  elif codigo == teclado.APAGAR     campo = sem_ultimo(campo)   # see Mostruario.be
  end
end
```

## `cartao` module

Files in the app's folder, **`/sdcard/apps/Berry/<app name>/`** (created by itself), next to the `.be` files - everything Berry-related lives inside `apps/Berry/`.
File name only, no folder: the script does not leave its folder.
It is the only door to files: Berry's `open()`, `load("arquivo")` and `save()`
do not open anything in a script (they return an error) - the system is what
opens the `.be`, when loading the app.

The script also cannot touch memory from outside Berry: there is no
`introspect` module, `bytes` does not accept a pointer (`bytes(ptr, n)`) and an
attribute that starts with `.` (the internal ones) does not accept assignment.

| function | what it does |
|---|---|
| `cartao.ler(nome)` | the whole file as text (up to 64 KB), or `nil` if it does not exist |
| `cartao.gravar(nome, texto)` | replaces the content; `true` if it wrote |
| `cartao.anexar(nome, texto)` | appends at the end (a log, a CSV) |
| `cartao.existe(nome)` | does the file exist? |
| `cartao.lista()` | the names of the files in the folder |

To store structure (lists, maps), use Berry's `json`:
`cartao.gravar("estado.json", json.dump(estado))` and `json.load(cartao.ler("estado.json"))`.

## `arquivos` module

The whole card and the USB drive, through the system's file engine. **The rule:
the script sees everything, but only changes its own folder** (`/sdcard/apps/Berry/<app name>/`).
What is outside, it lists and **copies in** - and reads after bringing it.
Nothing outside the folder is written, deleted, moved or renamed by a script.
System passwords and names that start with `.` do not show up. Full example:
[`Importar.be`](../berry_exemplos/Importar.be).

| function | what it does |
|---|---|
| `arquivos.volumes()` | the current disks: `[{"raiz", "tipo", "nome", "disponivel"}]` (`"/sdcard"`; `"/usb"` with a USB drive) |
| `arquivos.pasta()` | the absolute path of the app's folder |
| `arquivos.lista(pasta [, filtro])` | what is in **any** folder (absolute: `"/usb/Rock"`; relative: inside the app's folder, `""` = itself): `[{"nome", "tipo", "pasta", "bytes", "data", "caminho"}]`, folders first. `tipo`: `"pasta"`, `"musica"`, `"imagem"`, `"texto"`, `"berry"`, `"outro"`. `filtro`: `".mp3;.wav"`. `nil` = missing disk or a folder that does not open |
| `arquivos.copiar(origem [, subpasta])` | **brings** a file or folder (or a list of them, up to 64) from any disk into the app's folder (or a subfolder of it that already exists). In the background: `true` = started; otherwise, the text of the reason (`"já há uma cópia em andamento"`) |
| `arquivos.estado()` | `{"fase", "pct", "itens", "feitos", "atual", "erro", "meu"}` - phase `"parado"`, `"contando"`, `"copiando"`, `"feito"`, `"falhou"`, `"cancelado"`; `meu` = this app started it |
| `arquivos.cancelar()` | stops the copy this app started |
| `arquivos.ler(caminho)` | the content as text (up to 64 KB) - **only inside the app's folder** (`"sub/x.txt"`) |
| `arquivos.apagar(caminho)`, `arquivos.renomear(caminho, nome)`, `arquivos.criar_pasta(nome)` | **only inside the app's folder**; delete goes to the card's trash |

- **One copy at a time on the device** (including the Arquivos app's): ask for
  `# avisos: arquivos` to know when it finished, and show `estado()`.
- The copy keeps going with the app closed; progress also shows in the bar.
- A relative path never leaves the app's folder: `".."`, a leading `"/"` and
  `"\\"` give `arquivos_error`.
- `cartao` remains the simple way for loose files in the app's folder
  (`cartao.gravar("estado.json", ...)`); `arquivos` adds subfolders and
  the rest of the disks.

## `espnow` module

The radio, the history and the notice with the app closed belong to the system
service: the app only shows and sends. [`EspNow.be`](../berry_exemplos/EspNow.be) is the system's ESP-NOW app redone
in Berry - the example of a real-use app.

| function | what it does |
|---|---|
| `espnow.estado()` | `{"codigo", "texto"}`: 3 = on the air, 2 = starting, 1 = Wi-Fi never turned on, 4 = radio stopped, 0 = C6 without the firmware; `texto` says what to do |
| `espnow.pronto()` | is it on the air? |
| `espnow.enviar(texto)` | broadcast on the channel (everyone hears); `true` if it entered the queue |
| `espnow.enviar_para(mac, texto)` | direct to a MAC (`"AA:BB:CC:DD:EE:01"`); `false` if the MAC is invalid |
| `espnow.enviar_todos(texto [, mac])` | repeats the send on channels 1 to 13 (broadcast, or direct if `mac` is given) and goes back to the previous channel. Wi-Fi only drops if `visita_possivel()` is `false`; otherwise it goes by visits, without letting go of the router |
| `espnow.n()`, `espnow.msg(i)` | how many messages are stored and the one at index `i` (0 = the oldest): `{"texto", "minha", "quando", "de", "envio", "espressif", "canal", "rssi"}` (`canal` and `rssi` of the received ones; 0 = unknown). `envio` (mine): 1 going out, 2 left through the antenna, 3 failed. `espressif`: arrived in the esp-now component format (otherwise, plain text) |
| `espnow.total()` | only goes up with each message - compare to know whether something arrived |
| `espnow.janela(sim)` | `true` with the conversation on screen (receiver on, what arrives does not become a notice in the bar); `false` on close |
| `espnow.marcar_lidas()`, `espnow.nao_lidas()` | the unread counter |
| `espnow.canal()`, `espnow.canal_fixo()`, `espnow.fixar_canal(c)` | the channel in use; the fixed one (0 = follows the router); fix it (0, or 1 to 13) |
| `espnow.visita_possivel()`, `espnow.ronda()` | can the other channels be listened to without dropping Wi-Fi (connected, C6 v4, no fixed channel)? `ronda()` listens on channels 1-13 now and does not block |
| `espnow.pares()` | list of the devices heard: `[{"mac", "canal", "rssi", "ms"}]` (`ms` = how long ago; `canal` 0 = unknown) |
| `espnow.mac()`, `espnow.vistos()`, `espnow.ultimo()` | my MAC, how many devices have been heard, ms since the last one received (-1 = nothing) |

## `mesh` module

Reading, plus one write with limits - a script does not go around talking on a public channel: `mesh.enviar` only sends a **direct** message to a node.

| function | what it does |
|---|---|
| `mesh.estado()` | `{"ativo", "no_ar", "nos", "nao_lidas"}` |
| `mesh.n_msgs()`, `mesh.msg(i)` | the recent messages (up to 8; `0` = the newest): `{"de", "nome", "texto", "quando", "canal", "direta", "snr", "mqtt", "minha"}`, or `nil` |
| `mesh.total()` | only goes up with each message - compare to know whether something arrived (with `# avisos: mesh`) |
| `mesh.n_nos()`, `mesh.no(i)` | the known nodes (`0` = ours): `{"num", "id", "nome", "curto", "snr", "idade", "bateria", "saltos", "mqtt", "favorito"}`, plus `"lat"`/`"lon"` when it sent a position |
| `mesh.meu()` | our node's number |
| `mesh.enviar(numero, texto)` | direct message to node `numero`; `true` = entered the queue. Refuses (`false`): number `0`, broadcast (`0xFFFFFFFF`) or the node itself; empty text or over 200 bytes; and more than one send every 10 s across the whole device |

## `camera` module

The live preview and the photo, with the same service as the Câmera (Camera) app. [`Camera.be`](../berry_exemplos/Camera.be)
is the full example.

The preview **does not go through the script**: the camera writes each frame
straight to the screen, in a full-width strip. `desenhar()` keeps arriving as
usual; the preview strip is simply not erased, and what you draw on it (a
crosshair, a grid) comes out on top of the image. With the camera on, the app is
redrawn on every frame (~30 per second): keep `desenhar()` light.

| function | what it does |
|---|---|
| `camera.ligar([y [, altura]])` | turns on the preview from `y` to `y + altura` (default: the whole area below `y`). The top and the height are rounded to multiples of 8. Only with the app **upright** (`# orientacao: em_pe`, the default) |
| `camera.desligar()` | turns it off (the system also turns it off by itself when the app closes and at idle, and turns it back on on wake) |
| `camera.ligada()` | is the preview on the air? It turns on right after the event that asked: on the next `desenhar()` it is already valid |
| `camera.faixa()` | `[y, altura]` of the preview on the air (already rounded), or `nil` |
| `camera.erro()` | why it did not turn on (`""` = nothing) |
| `camera.foto([nome])` | takes the photo (1200×1600) and writes `<nome>.bmp` in the app's folder; without a name, `foto_0001.bmp`, `foto_0002.bmp`... `false` = off or one is already in progress |
| `camera.foto_estado()` | `""`, `"capturando"`, `"gravando"`, `"ok"` or `"falhou"` |
| `camera.ultima()` | the name of the last file written |

Plus Berry's standard library: `string`, `math`, `json`, `time`, `global`...

## `gnss` module

The **satellites** that the Grove's GPS receiver sees (the GSV sentences) - what
draws a sky like the one in [`Azimutal.be`](../berry_exemplos/Azimutal.be). The
position remains in `sistema.gps()`.

| function | what it does |
|---|---|
| `gnss.ligar()` | starts receiving the constellation. `false` = the GPS already has another subscriber (only one at a time) |
| `gnss.desligar()`, `gnss.ligado()` | releases / says whether it is receiving. Deleting the app's machine releases it by itself |
| `gnss.satelites()` | list of `{"sis", "prn", "elev", "azim", "snr", "pos", "idade"}`, or `nil` with no complete round. `pos` false = seen but without a position (do not draw); `idade` = seconds since the last observed position |
| `gnss.versao()` | changes with each new round |
| `gnss.tempo()` | date and time from **the GPS itself**, in UTC: `{"valida", "fix", "ano", "mes", "dia", "hora", "min", "seg"}` |

- **Call `gnss.satelites()` at least every 1-2 s** (a `# periodo: 1000`,
  or `sistema.fundo(true, 1000)`). It is the script that empties the GPS queue -
  it holds about 2 s; when full, what arrives afterwards is lost and the
  snapshot gets old.
- **To record, only fresh position** (small `idade`): when the GSV arrives
  without a position, the parser holds the last one - recording that would
  repeat the same point.

## `pinos` (pins) module

The Tab5's **free pins**, to connect whatever you want: LED, button, analog
sensor, servo, I2C sensor, serial module. The full table is in
[BERRY_API.en.md](BERRY_API.en.md); the engine is `main/hal/tab5_pinos.cpp`.

- **Which:** M5-Bus (back) G2 G3 G4 G5 G6 G7 G16 G17 G18 G19 G35 G45 G47 G48
  G51 G52, and the Grove G53 G54 only when it is free (no Mesh or GPS). Pins
  the system uses inside (card, C6, sound, camera, screen, internal I2C,
  RS485, keyboard) and G37/G38 (console) are blocked. G35 is a boot pin: do
  not hold it low at power-on.
- **3.3 V:** never connect 5 V to a pin.
- **Owner:** a pin belongs to one app at a time; closing the app (or deleting
  its machine) releases everything. Errors raise `pinos_error` with the reason.
- **Software I2C** (both P4 controllers are already taken): up to 400 kHz;
  for long wires, 4.7k pull-ups on SDA and SCL.
- **Serial or PWM on hold off light sleep** (otherwise serial loses bytes and
  PWM stops): more battery use with the screen off.
- **Map:** on the console, `pinos` shows the 55 GPIOs, the owner of each
  and what the app is using now.

```berry
pinos.saida(5)
pinos.escrever(5, 1)                 # lights an LED on G5
mv = pinos.analogico(16)             # potentiometer on G16
i = pinos.i2c(18, 19)                # SDA G18, SCL G19
print(pinos.i2c_procurar(i))         # e.g. [118] = 0x76 (BME280)
t = pinos.i2c_ler(i, 0x76, 1, 0xD0)  # reads register 0xD0
```

## `musica` module

The **system player** (`services/tab5_musica`) - the same one as the Música (Music) app. The
script is only the interface: the service finds the card's music folder, lists,
plays **with the app closed**, shows what is playing in the bar and in the
notification center's miniplayer (with the X that stops it), shuts itself down
after 15 min paused and computes the spectrum. Not a single line of audio in the
script. Full example:
[`Tocador.be`](../berry_exemplos/Tocador.be).

| function | what it does |
|---|---|
| `musica.pasta()` | the name of the music folder (`"Music"`, `"Música"`...), or `nil` with no card |
| `musica.pendrive()` | the name of the USB drive on USB-A, or `nil` with no drive. Its songs: `musica.lista("/usb")`, `musica.tocar("/usb", i)` - the whole drive is the "folder" (accepts subfolders: `"/usb/Rock"`) |
| `musica.lista([sub])` | the content of the subfolder (`""` = the root): list of `{"nome", "titulo", "pasta", "caminho"}`, folders first. `titulo` = the name without the extension; `caminho` = what `playlist_por` and `duracao` receive. `nil` = no card or the folder does not exist |
| `musica.tocar(sub, i)` | plays folder `sub` starting at item `i` of `lista(sub)` (it has to be a song). `true` = went. Tapping the title in the miniplayer opens **this** app |
| `musica.pausar()` | play/pause |
| `musica.proxima()`, `musica.anterior()` | skip. Previous after 3 s goes back to the start of the same one |
| `musica.ir_para(ms)` | seek |
| `musica.parar()` | turns the player off |
| `musica.estado()` | `{"ativo", "tocando", "titulo", "artista", "album", "pos", "dur", "idx", "n", "pasta", "playlist", "caminho", "aleatorio", "repetir", "erro", "kbps", "hz"}` - `pos`/`dur` in ms, of what is **coming out** of the speaker |
| `musica.espectro()` | the `musica.FAIXAS` (32) bars, 0..255, bass first, of the sound coming out now; `nil` = nothing coming out |
| `musica.volume([v])` | the system volume, 0..100 (the same as in Ajustes (Settings)) |
| `musica.cor([c])` | the player's accent color (`tela.cor`): the bar pill and the miniplayer |
| `musica.aleatorio([b])` | shuffle the queue (the one playing continues); returns how it ended up |
| `musica.repetir([r])` | `0` plays to the end and stops, `1` repeats the whole queue, `2` repeats the same song |
| `musica.playlists()` | `[{"nome", "id"}]` - `nome` to show, `id` for the functions below; `Favoritas` first |
| `musica.playlist(id)` | the tracks: `[{"caminho", "titulo"}]`; `nil` = does not exist |
| `musica.playlist_criar(nome)` | creates it empty; returns the `id`, or `nil` (already exists, no card) |
| `musica.playlist_apagar(id)` | deletes the `.m3u` (the songs stay) |
| `musica.playlist_por(id, caminho)`, `musica.playlist_tirar(id, caminho)` | `caminho` = the one from `lista()` or `playlist()`; `false` = it already was / was not there |
| `musica.playlist_tocar(id, [i])` | plays the playlist starting at track `i` (without `i`: from the start, or any one with shuffle on) |
| `musica.capa()` | the cover file of what is playing (JPEG/PNG), or `nil` |
| `musica.duracao(caminho)` | how long it lasts, in ms, without playing (reads only the header) |

- **Paths**: `sub` and `caminho` are relative to the card's music folder
  (`"Rock"`, `"Rock/x.mp3"`) or absolute on a disk (`"/usb/Rock/x.mp3"`, the
  USB drive). Both fit in the same playlist; a track from a USB drive that is
  not plugged in is skipped. To know when a USB drive comes in or goes out, ask
  for `# avisos: volumes`.
- **Only one player on the device.** `musica.tocar` from an app replaces the
  queue of whoever was playing (including the Música app).
- **The spectrum is only computed while someone reads it**: call `musica.espectro()`
  on every frame (`sistema.periodo(33)` while playing). Stop reading - window
  closed, screen off - and the service stops computing by itself after 1 s.
- **No need for `sistema.fundo()`**: the music continues with the window closed
  on the service's own account.

## `rede` module

Internet (HTTP and HTTPS) **without waiting**: `rede.pedir(url [, max_bytes])` only starts
(`true`/`false`; one request at a time on the whole device) and the download runs in the
background. In `desenhar()`, look at `rede.estado()` (`"parado"`, `"baixando"`, `"pronto"`,
`"erro"`) and read `rede.resposta()` - `{"status", "texto", "tipo", "final", "ms", "erro"}`
- which releases the result. Also: `rede.ip()` (`{"conectado", "ip", "mascara", "gateway", "dns1", "dns2", "ipv6", "mac", "nome"}`),
`rede.cancelar()` and `rede.codificar(texto)` (text for a URL). Default of 64 KB of
body, 256 KB at most. When the app closes, the request is cancelled. Details and an example
in [BERRY_API.en.md](BERRY_API.en.md).

## `ajustes` module

The person's preferences. `ajustes.brilho([pct])` and `ajustes.volume([pct])` read and
change (0 to 100); `ajustes.tela_segundos()`, `ajustes.casa()` (`[lat, lon]` or `nil`)
and `ajustes.fuso()` (minutes from UTC) only read.

## Performance: what each thing costs

Measured on the Tab5 with [`Bench.be`](../berry_exemplos/Bench.be) (run it yourself: it shows the
table on screen and writes it to the log). A smooth frame at 60 Hz is **~16 ms**; the
whole `desenhar()` has to fit in that.

| operation | cost |
|---|---|
| arithmetic, variable, `if` | < 1 µs |
| calling the system (`tela.cor`, `sistema.ms`...) | ~4 µs |
| building text (`"x" + str(n)`) | ~15 µs |
| **creating** a list `[1,2,3]` / map `{"a":1}` | ~35 / ~23 µs |
| `tela.texto`, 20 letters (size 3 / size 5) | ~340 / ~710 µs |
| `tela.botao` | ~560 µs |
| rectangle 50×40 / 300×28 | ~36 / ~95 µs |
| circle r24, rounded corners 120×80 | ~90 / ~165 µs |
| 100 px line | ~60 µs |

What this means in practice:

- **Drawing costs per pixel**, not per call: one big rectangle costs
  more than ten small ones. Do not paint a background that is already black (the
  area arrives clear).
- **Text is the most expensive drawing.** About 15 texts per frame is already ~4 ms. On an
  animated screen, write only what changes; a big fixed label is expensive every time.
- **Do not create lists and maps inside `desenhar()`**: what is fixed (colors,
  tables, names) goes outside the functions and is created once.
- **Period only where it animates.** `sistema.periodo(16)` on the screen that moves and `0`
  on the others: when idle, the app costs nothing (see `Mostruario.be`).
- `berry tempos` in the console shows your app from the inside: how much of the frame is
  drawing, how much is script, and which `tela` function weighs the most.

## Background part

An app can keep working with the window closed - recording, watching, notifying -
the same way Azimutal and Trilha do in C:

```
def fundo()                       # one round of the work, short
  amostras.push(sistema.bateria())
  cartao.anexar("log.csv", sistema.hora() + "," + str(sistema.bateria()) + "\n")
  sistema.fundo_estado(str(size(amostras)) + " amostras")
end

def tocar(x, y)
  if tela.dentro(x, y, 40, 40, 300, 90)
    sistema.fundo(!sistema.fundo(), 10000)   # RECORD / STOP, every 10 s
  end
end
```

- **The same machine.** Window and background see the **same variables**: what
  `fundo()` stores, `desenhar()` shows. The two never run at the same time
  (a single task for all of Berry), so there is no lock to add.
- **Closing the window does not delete the machine** while the background runs:
  `fechar()` is called, the layers are given back and the garbage is collected
  right away. On reopening, the code outside the functions does **not** run
  again - only `abrir()`: the state continues. When the background stops with
  the window closed, the machine is deleted.
- **There is no window in the background.** `tela`, layers, `teclado`, `camera`,
  `sistema.bip`, `acordado`, `periodo` and `acumular` give the error `fundo_error`.
  `cartao`, `sistema.avisar`, `espnow`, `mesh` and the readings work.
- **200 ms deadline** per call to `fundo()`: while it runs, a touch on the
  screen waits. Make a short round and let the interval (`ms`) do the rest.
- **Always visible.** While it runs, a pill in the status bar shows the
  app's name (and the `fundo_estado`). It stops by the app itself (`sistema.fundo(false)`,
  also from inside `fundo()`), through the console (`fundo parar <name>`) or by an
  error in the script.
- **Cost:** no new task - the loop is a slot in the system pool and
  Berry runs in the usual task. What remains is the machine (tens of KB in
  PSRAM). Up to 4 background parts at the same time, counting the system's.

## Limits and safety

- **Each app has its own machine.** It is created on open and deleted on close (or
  when the background stops): an app does not see another's variables, and closing gives back
  all the memory (Berry uses the PSRAM, 32 MB).
- **Memory budget.** All the Berry machines together (apps, backgrounds,
  console) do not exceed **4 MB**. Go over, and the script stops with `memory_error` -
  a loop that fills a list does not eat the camera's and the system's memory. A
  typical app uses 10 to 50 KB (`sistema.memoria()` and `berry mem` show it). Layers
  (`tela.camada`) are separate, with their own limit.
- **Deadline.** Each call (`desenhar`, `tocar`...) has 2 s; the code outside the
  functions has 5 s. Go over, and the script stops with the error `tempo_esgotado` - which
  is **not** caught by `try/except`: a loop that swallows errors also stops.
- **An error does not take the device down.** The message appears on the app's screen (for syntax errors, with the line);
  close, fix the file and open again.
- **A script is not C++.** It suits screens, logic and control well. Fast games or
  heavy processing remain C++ apps (see [ESCREVENDO_APPS.en.md](ESCREVENDO_APPS.en.md)).

## Check on the Mac before copying

```
testes/checar_be.sh                  (all of berry_exemplos/)
testes/checar_be.sh MeuApp.be
```

With the same Berry as the firmware, it **compiles** each file (syntax, undeclared
name) and then **runs** it with fake modules
([`testes/berry_falso.be`](../testes/berry_falso.be)): opens the app, taps each point of the top strip (the
tabs) and a grid over the whole screen, sends keys and drags the finger, lying down and upright.
A wrong type (`tela.texto(5, ...)`), an index outside the list, drawing outside
`desenhar()` show up with the file and the line - on the Mac, not on the device.

## Test through the console

The serial console runs Berry directly, on the same machine between commands:

```
berry 1+2*3
berry "def dobro(x) return x*2 end"
berry dobro(21)
berry rodar apps/Berry/Ola.be
berry reler                    (rereads the folder: new icons without restarting)
berry tempos                   (how long the script takes in each event)
berry tempos zerar             (same, and restarts the count)
berry mem                      (memory of each live machine, and the budget)
```

`berry tempos` shows, for the open app, how many times each function ran and
its average and worst time (Berry only, without the system). Use it to find what
weighs: a `desenhar()` of 3 ms animates smoothly; one of 30 ms already drops frames.
