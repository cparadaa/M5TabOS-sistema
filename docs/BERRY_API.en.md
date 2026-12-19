Portuguese version: BERRY_API.md. The API names are in Portuguese; this page explains them in English.

# Quick reference for the M5tabOS Berry APIs

Everything a Berry app can call, on one page. The explanation of each part, with
examples, is in [BERRY.md](BERRY.md); the example apps are in
[`berry_exemplos/`](../berry_exemplos) (the [`Mostruario.be`](../berry_exemplos/Mostruario.be)
uses the whole API).

This list comes from the module registration tables
(`berry_modulos_registrar`, [`main/services/berry_apps.cpp`](../main/services/berry_apps.cpp);
each module lives in [`main/services/berry/`](../main/services/berry)).
A new function in a module must go in four places: here, in the Portuguese [BERRY_API.md](BERRY_API.md), in BERRY.md and its English name in `main/services/berry/berry_nomes_en.cpp`. This file is the Help page of the Editor app when the interface language is not Portuguese (embedded in the firmware, up to 32 KB).

## Index

`screen` · `theme` · `system` · `keyboard` · `card` · `files` · `music` · `webradio` · `lan` · `language` ·
`clipboard` · `net` · `settings` · `camera` · `espnow` · `mesh` · `gnss` · `pins` · Standard library · Ready-made examples · Limits

Every module, function and constant also has its Portuguese name (`screen` = `tela`, `screen.rect` = `tela.retangulo`); both work and can be mixed. Keys of the returned maps and error messages stay in Portuguese.

The modules are already global variables: do **not** use `import screen`. The standard
Berry modules (`json`, `math`, `string`...) follow the "Standard library" section.

## Learning the Berry language

| Where | What |
|---|---|
| <https://berry.readthedocs.io> | **Official manual** of the language: types, `var`, `def`, `class`, `for`, `try`, lists, maps, standard modules |
| <https://github.com/berry-lang/berry> | The source code and the README with the syntax on one page |
| <https://tasmota.github.io/docs/Berry/> | Practical introduction and examples (from the Tasmota project). **Note:** the hardware modules there (`gpio`, `wire`, `tasmota`, `lv`...) **do not exist** here - on M5tabOS the hardware is reached through the modules on this page |

### The language in 20 lines

```berry
var n = 0                       # variable (32-bit integer, real is float)
var nome = "Tab5"               # text (UTF-8)
var l = [1, 2, 3]               # list:  l.push(4)  l[0]  size(l)
var m = {"a": 1, "b": 2}        # map:   m["c"] = 3  m.contains("a")  m.keys()

def dobro(x) return x * 2 end   # function (declare it BEFORE its callers)

if n > 0 print("positive")
elif n == 0 print("zero")
else print("negative") end

for i: 0 .. 9 n += i end        # 0 to 9, inclusive
for x: l print(x) end           # each item of the list
while n > 0 n -= 1 end

var s = format("%d items, %.1f%%", 3, 12.5)   # like printf
import json                     # json, math, string: with import
try
  var v = json.load(card.read("dados.json"))
except .. as e, msg
  print("error: " + msg)
end

class Ponto var x, y def init(x, y) self.x = x self.y = y end end
```

## The functions the system calls in your script

All optional. Define only the ones you use.

| Function | When |
|---|---|
| `open()` | the app opened |
| `draw(tudo)` | time to paint (`tudo` = the area arrived cleared) |
| `touch(x, y)` | a touch (click) |
| `finger(x, y, pressionado)` | the finger on the screen, every 20 ms; `false` when released |
| `key(texto, codigo)` | key from the physical or virtual keyboard |
| `notice(nome)` | something arrived from a service requested in `# notices:` |
| `close()` | the window is about to close |
| `background()` | the background part (with `system.background(true)`) |

**File header** (comments at the top):
`# name:` · `# color: 0x07E0` · `# period: ms` · `# notices: espnow, mesh, gps, volumes, arquivos` ·
`# orientation: portrait | landscape | rotate | fixed` - with the
physical keyboard attached every app is landscape, except `fixed` (always portrait: for apps using `camera`).
**Icon:** `icone.png` (or `.jpg`/`.bmp`) in the app data folder (`apps/Berry/<name>/`) becomes its home icon.

## `screen` (tela) - drawing

Only inside `draw()` (or with `screen.target(layer)`). Coordinates of the app area.

| Function | Returns |
|---|---|
| `screen.width()` · `screen.height()` | int (px) (width, height) |
| `screen.clear([cor])` | - (clear) |
| `screen.text(txt, x, y [, tam [, cor [, alinhamento]]])` | - (text; size, color, alignment) |
| `screen.measure(txt [, tam])` | int (width in px) |
| `screen.truncate(txt, largura [, tam])` | text cut with `...` |
| `screen.rect(x, y, l, a, cor [, cheio])` | - (rectangle; l = width, a = height, cheio = filled) |
| `screen.round_rect(x, y, l, a, raio=12, cor [, cheio])` | - (rounded rectangle) |
| `screen.circle(x, y, r=10, cor [, cheio])` | - (circle) |
| `screen.triangle(x0, y0, x1, y1, x2, y2, cor [, cheio])` | - (triangle) |
| `screen.line(x0, y0, x1, y1, cor)` | - (line) |
| `screen.pixel(x, y, cor)` | - |
| `screen.button(x, y, l=200, a=64, txt [, cor=sky blue])` | - (button) |
| `screen.inside(x, y, rx, ry, rl, ra)` | bool (point inside rectangle; works outside `draw`) |
| `screen.color(r, g, b)` | int (RGB565 color) |
| `screen.layer(l, a)` | layer (a stored image, up to 8 per app) |
| `screen.target(c)` · `screen.target()` | draw on the layer / back on the screen |
| `screen.paste(c, x, y [, rx, ry, rl, ra])` | - (paste the layer) |
| `screen.free(c)` | - (free the layer) |
| `screen.image(c, name)` | bool: JPG/PNG/BMP from the app folder into the layer (fit, centered). Call in `open()` |
| `screen.image_size(name)` | `[w, h]` or `nil` |

Constants: `screen.LEFT` `CENTER` `RIGHT` (left, center, right) · `screen.BLACK` `WHITE` `RED`
`GREEN` `BLUE` `YELLOW` `CYAN` `ORANGE` `GRAY` `LIGHT_GRAY` `PURPLE` `PINK`
(black, white, red, green, blue, yellow, cyan, orange, gray, light gray, purple, pink)

## `theme` (tema) - the system colors and sizes

Integer constants only (RGB565 colors and sizes in px), the same as the system look.

`BACKGROUND` `SURFACE` `SURFACE_HIGH` `LINE` `TEXT` `TEXT_2` `TEXT_3` `ACCENT`
`ACCENT_SOFT` `ON_ACCENT` `SUCCESS` `WARNING` `DANGER` `INFO` · `APP_BLUE` `APP_CYAN`
`APP_GREEN` `APP_LIME` `APP_YELLOW` `APP_ORANGE` `APP_RED` `APP_PINK` `APP_PURPLE`
`APP_GRAPHITE` · `RADIUS_S` `RADIUS_M` `RADIUS_L` `MARGIN` · `FONT_CAPTION` `FONT_BODY`
`FONT_SUBTITLE` `FONT_TITLE` `FONT_LARGE` · `MIN_TOUCH`
(background, surface, line, text, accent, success, warning, danger, radii, margin, font sizes, minimum touch size)

```berry
screen.clear(theme.BACKGROUND)
```

## `system` (sistema) - time, power, sensors, notices

| Function | Returns |
|---|---|
| `system.redraw()` | - (redraw) |
| `system.period([ms])` | int (the current period) |
| `system.accumulate([sim])` | bool |
| `system.dt()` | real (s since the previous frame) |
| `system.ms()` · `system.us()` | int (since boot) |
| `system.now()` | int (epoch UTC, 0 without a clock) |
| `system.time()` · `system.date()` | `"14:05:09"` · `"14/10/2026"` (or `""`) |
| `system.format_time(epoch)` | `"14:05"` |
| `system.battery()` | int (%) (battery) |
| `system.power()` | `{"pct", "volts", "ma"}` |
| `system.imu()` · `system.gyro()` | `[x, y, z]` (g · degrees/s) or `nil` |
| `system.asleep()` | bool (screen off) |
| `system.resources()` | `[{"recurso", "quem", "s"}]` - what the system is using and by whom (a camera the script turned on shows up under its name) |
| `system.gps()` | `{"fix", "lat", "lon", "alt", "sats"}` or `nil` |
| `system.wifi()` | text |
| `system.network()` | `{"ssid", "ip", "rssi", "texto"}` |
| `system.beep([hz=880 [, ms=100]])` | - (beep) |
| `system.notify(txt [, nivel])` · `system.notify()` | sets / clears a notice in the bar. `nivel`: `"info"` (nothing requires the person), `"atencao"` (the default) or `"urgente"` (requires action); any other text counts as `"atencao"` |
| `system.awake(sim)` | - (screen does not turn off) |
| `system.log(txt)` | - (serial log) |
| `system.background(sim [, ms])` · `system.background()` | turn on/off · bool |
| `system.background_state(txt [, n])` | - (text of the pill) |
| `system.background_list()` | list of all background parts of the system: `{"nome", "estado", "classe", "ha_s", "sem_uso_s", "resumo"}`. `estado`: `"rodando"`, `"na fila"`, `"parando"` or `"travado"`; `classe`: `"trabalho"` or `"midia"`; `sem_uso_s` = seconds without activity (the system closes an idle one) |
| `system.memory()` | `{"app", "berry", "orcamento"}` (bytes) |
| `system.memory_level()` | `"normal"`, `"atencao"` or `"critico"` (the device memory; at `"atencao"` release what you can) |

## `keyboard` (teclado)

| Function | Returns |
|---|---|
| `keyboard.open([tipo])` · `keyboard.close()` | - (field type: `"texto"` (default), `"ascii"`, `"senha"`, `"numero"`, `"busca"`, `"paragrafo"`, `"codigo"`, `"comando"`) |
| `keyboard.is_open()` · `keyboard.physical()` | bool (open, physical) |

Constants: `keyboard.ENTER` `BACKSPACE` `ESC` `TAB` `LEFT` `RIGHT` `UP` `DOWN` `DEL`

## `card` (cartao) - the app files

Only the app folder: `/sdcard/apps/Berry/<app name>/`. File name only, no folder. A `nil` text becomes `""` and a number becomes text.

| Function | Returns |
|---|---|
| `card.read(nome)` | text (up to 64 KB) or `nil` (read) |
| `card.write(nome, texto)` | bool (write) |
| `card.append(nome, texto)` | bool (append) |
| `card.exists(nome)` | bool (exists) |
| `card.list()` | list of names |

## `files` (arquivos) - the disks (sees everything, changes only its own folder)

Outside the app folder: only list and **copy in**. Inside: everything.

| Function | Returns |
|---|---|
| `files.volumes()` | `[{"raiz", "tipo", "nome", "disponivel"}]` |
| `files.folder()` | the path of the app folder |
| `files.list(pasta [, filtro])` | `[{"nome", "tipo", "pasta", "bytes", "data", "caminho"}]` or `nil` |
| `files.copy(origem_ou_lista [, subpasta])` | `true` (started) or the text of the reason |
| `files.state()` | `{"fase", "pct", "itens", "feitos", "atual", "erro", "meu"}` |
| `files.cancel()` | - |
| `files.read(caminho)` | text (up to 64 KB) - only in the app folder; an absolute path with `..` raises `arquivos_error` |
| `files.delete(c)` · `rename(c, nome)` · `create_folder(nome)` | bool - only in the app folder (delete, rename, create folder) |

## `music` (musica) - the system player

| Function | Returns |
|---|---|
| `music.folder()` | name of the music folder or `nil` |
| `music.usb_drive()` | name of the USB-A flash drive or `nil` |
| `music.list([sub])` | `[{"nome", "titulo", "pasta", "caminho"}]` or `nil` |
| `music.play(sub, i)` | bool (play) |
| `music.pause()` · `next()` · `previous()` · `stop()` | - (pause, next, previous, stop) |
| `music.seek(ms)` | - (seek) |
| `music.state()` | `{"ativo", "tocando", "titulo", "artista", "album", "pos", "dur", "idx", "n", "pasta", "playlist", "caminho", "aleatorio", "repetir", "erro", "kbps", "hz"}` |
| `music.spectrum()` | list of `music.BANDS` (32) values 0..255, or `nil` (spectrum) |
| `music.volume([v])` | int 0..100 |
| `music.color([c])` | int (color) |
| `music.shuffle([b])` | bool (shuffle) |
| `music.repeat([r])` | int (0 no, 1 queue, 2 the same) (repeat) |
| `music.playlists()` | `[{"nome", "id"}]` |
| `music.playlist(id)` | `[{"caminho", "titulo"}]` or `nil` |
| `music.playlist_create(nome)` | id or `nil` (create) |
| `music.playlist_delete(id)` | bool (delete) |
| `music.playlist_add(id, caminho)` · `playlist_remove(id, caminho)` | bool (add, remove) |
| `music.playlist_play(id [, i])` | bool (play) |
| `music.cover()` | path of the JPEG/PNG or `nil` (cover art) |
| `music.duration(caminho)` | int (ms) (duration) |

Paths: relative to the music folder (`"Rock/x.mp3"`) or absolute on a disk (`"/usb/Rock/x.mp3"`).

## `webradio` - the system online radio

The service opens the connection, decodes and plays with the window closed (MP3 and AAC); the script only asks and shows. A station is a map `{"uuid", "nome", "url", "codec", "kbps", "pais", "tags"}` (only `url` is required to play). A wrong argument type or text that is too large raises `webradio_error`.

| Function | Returns |
|---|---|
| `webradio.play(url [, nome])` | bool (request accepted; the result shows up in `state()`) |
| `webradio.play_station(mapa)` | bool (play station) |
| `webradio.pause()` · `stop()` | - (pausing live radio disconnects; resuming reconnects) |
| `webradio.skip(passo)` | - (next `> 0` / previous `< 0` of the favorites) |
| `webradio.state()` | `{"ativo", "fase", "uuid", "nome", "titulo", "formato", "hz", "canais", "kbps", "anel_ms", "anel_pct", "secas", "reconexoes", "quadros_ruins", "dec_max_us", "ram_interna_min", "erro"}`; `fase`: `"parada"`, `"conectando"`, `"carregando"`, `"tocando"`, `"pausada"`, `"reconectando"`, `"erro"` |
| `webradio.search(tipo, termo)` | bool (`false` = a search is already running or invalid term); `tipo`: `"nome"`, `"tag"`, `"pais"` (2 letters), `"top"` (Brazil's top; the term is ignored) |
| `webradio.results()` | `{"fase", "erro", "lista"}`; `fase`: `"vazio"`, `"buscando"`, `"pronto"`, `"erro"`; `lista`: up to 30 stations |
| `webradio.favorites()` | list of stations (up to 100; empty until the card loads) |
| `webradio.favorite([estacao [, sim]])` | bool; with no station (or `nil`) it means the current one; `sim=false` removes |
| `webradio.is_favorite(uuid_ou_url)` | bool (is favorite) |
| `webradio.last()` · `current()` | station or `nil` (last, current) |
| `webradio.version()` | int, changes when the state, the search or the favorites change (only reread and redraw when it changes) |

## `lan` - the network analysis

The service scans the network the device is already on (about 30 s), finds the maker, name and type of each device and saves the report on the card; the script only asks and shows. No function blocks. A memory error raises `lan_error`.

| Function | Returns |
|---|---|
| `lan.analyze()` | bool (request accepted or already running; `false` = no Wi-Fi or low memory, the reason is in `state()["erro"]`) |
| `lan.cancel()` | - (a cancelled analysis is not saved) |
| `lan.ports()` | bool (requests the check of 24 ports on each device, ~1 min; only with a finished analysis of this network and 60 s after the last one; `false` = the reason is in `state()["erro"]`). It opens connections to the devices and can trigger an alarm on a company network: warn the person and ask for confirmation first |
| `lan.quality()` | bool (requests the ping, DNS, path and speed test, ~30 s and up to 20 MB; same requirements as `ports()`, without the 60 s) |
| `lan.state()` | `{"fase", "pct", "n", "duracao_ms", "erro", "recusa", "rodando", "modo", "tem_analise", "tem_anterior", "n_novos", "n_sumidos", "n_mudou_ip", "tem_qualidade"}`; `fase`: `"parada"`, `"resumo"`, `"redes"`, `"aparelhos"`, `"nomes"`, `"servicos"`, `"ip_publico"`, `"salvando"`, `"portas"`, `"ping"`, `"dns"`, `"traceroute"`, `"velocidade"`, `"pronta"`, `"cancelada"`, `"erro"`; `modo` = the current or last action: `"analise"`, `"portas"`, `"qualidade"`; `pct` 0 to 100; `n` = devices found so far; `duracao_ms` = how long the action took (0 until measured); `tem_analise` enables `ports()` and `quality()`; `tem_anterior` = there was an earlier analysis of this network to compare |
| `lan.quality_result()` | `{"quando", "ping_gw", "ping_inet", "inet_alvo", "dns_ms", "dns_max_ms", "saltos", "chegou", "down_kbps", "down_bytes", "down_ms", "erro_vel"}` or `nil` with no test; `ping_gw` and `ping_inet` = `{"enviados", "recebidos", "min", "med", "max", "jitter", "perda"}` (ms; `perda` in %); `dns_ms`/`dns_max_ms` = -1 if it failed; `saltos` = list of `{"ip", "ms"}` (`ms` -1 = no reply); `down_kbps` = the most the Tab5 receives over 2.4 GHz Wi-Fi, not the speed of the plan (0 = not measured, the reason is in `erro_vel`) |
| `lan.history()` | `{"tem_anterior", "novos", "sumidos", "mudou_ip"}`: `novos` and `mudou_ip` = how many (who they are comes from `devices()`, fields `novo` and `ip_antes`); `sumidos` = list (up to 32) of `{"ip", "mac", "nome", "tipo"}` |
| `lan.summary()` | `{"ssid", "bssid", "canal", "canal2", "rssi", "autenticacao", "padrao", "pais", "ip", "mascara", "gateway", "dns1", "dns2", "mac", "prefixo", "ip_publico"}` (IPs and MACs as text, MAC `"aa:bb:cc:dd:ee:ff"`), or `nil` with no analysis |
| `lan.devices()` | list (up to 254, in IP order) of `{"ip", "mac", "nome", "fabricante", "tipo", "gateway", "este", "mac_privado", "portas", "servicos", "upnp", "detalhe", "novo", "ip_antes"}`; `portas` = list of the open numbers, or `nil` if not checked (`[]` = checked, none open); `servicos` and `upnp` = lists of ids (`"googlecast"`, `"airplay"`, `"igd"`, `"renderer"`...); `detalhe` = "maker model" or the HTTP banner; `novo` = was not in the previous analysis; `ip_antes` = the previous IP if it changed (else `""`); `tipo`: `"desconhecido"`, `"roteador"`, `"este"`, `"rede"`, `"celular"`, `"computador"`, `"tv"`, `"impressora"`, `"camera"`, `"casa"`, `"console"`, `"alto-falante"`, `"nas"` (see `docs/REDE_ANALISE.md`) |
| `lan.neighbors()` | list (up to 40) of the networks around: `{"ssid", "bssid", "rssi", "canal", "canal2", "autenticacao", "padrao"}` |
| `lan.version()` | int, changes at each step of the analysis (only reread and redraw when it changes) |

## `language` (idioma) - the interface language

The person chooses it, in Settings > Language; the app only reads it.

| Function | Returns |
|---|---|
| `language.current()` | the code: `"pt"`, `"en"`, `"fr"`... |
| `language.name()` | the name in its own language: `"Português"`, `"English"`... |
| `language.tr(texto)` | the system phrase in the current language (`"Cancelar"` → `"Cancel"`); with no translation, the same |
| `language.choose(pt, en)` | the app phrase: `pt` in Portuguese, `en` in any other language |

```berry
screen.button(20, 20, 300, 80, language.choose("Começar", "Start"), screen.GREEN)
```

## `clipboard` (transferencia) - copy and paste text

The same clipboard as the system: what is copied in Mesh, in ESP-NOW
or in Notes shows up here, and the other way around. A single text, up to 4 KB.

| Function | Returns |
|---|---|
| `clipboard.copy(texto)` | `true` if saved |
| `clipboard.paste()` | the copied text (`""` = empty) |

## `net` (rede) - internet (HTTP and HTTPS)

The script **never waits for the network**: `net.request()` only starts the request and returns at once;
the download runs in the background. Check `net.state()` in `draw()` (the app is
redrawn when the request ends) and read `net.response()` when it is ready.
One request at a time on the whole device, and the response belongs only to whoever asked.
When the app closes, the request is cancelled and the unread response is discarded.

| Function | Returns |
|---|---|
| `net.ip()` | `{"conectado", "ip", "mascara", "gateway", "dns1", "dns2", "ipv6", "mac", "nome"}` or `nil` with no Wi-Fi interface |
| `net.request(url [, max_bytes])` | bool - `true` = started. `url` starts with `http://` or `https://` (up to 255 characters; follows redirects). `max_bytes`: default 64 KB, at most 256 KB (anything beyond is cut). `false` = a request is already running (from any app), there is an unread response from ANOTHER app, or invalid URL. An unread response from the app itself is discarded |
| `net.state()` | `"parado"`, `"baixando"`, `"pronto"` or `"erro"` |
| `net.response()` | `{"status", "texto", "tipo", "final", "ms", "erro"}` when `"pronto"` or `"erro"`, and it **releases** the result (the state goes back to `"parado"`); `nil` if there is no response. `status` 0 = did not connect (`erro` says why); `tipo` = Content-Type; `final` = the URL after redirects |
| `net.cancel()` | - (gives up the request, or throws away the unread response) |
| `net.url_encode(texto)` | the text ready for a URL (`"a b&c"` → `"a+b%26c"`) |

```berry
# name: Clima
var temp = ""

def touch(x, y)                      # a touch starts the request
  var q = net.url_encode("Sao Paulo")
  if !net.request("https://wttr.in/" + q + "?format=3") temp = "busy" end
end

def draw(tudo)
  var e = net.state()
  if e == "baixando"
    temp = "fetching..."
  elif e == "pronto" || e == "erro"
    var r = net.response()          # reads and releases
    temp = e == "pronto" ? r["texto"] : r["erro"]
  end
  screen.text(temp, 20, 20, 3, screen.WHITE)
end
```

## `settings` (ajustes) - the person's preferences

The script can change brightness and volume (it is what the top bar does); the rest is read-only.

| Function | Returns |
|---|---|
| `settings.brightness([pct])` | int 0..100 - with an argument it applies at once and saves. On the eye's scale, the same as the Settings bar; 0 does not turn the screen off (there is a minimum) |
| `settings.volume([pct])` | int 0..100 - the same as `music.volume` |
| `settings.screen_timeout()` | int - seconds without touch until the screen turns off |
| `settings.home()` | `[lat, lon]` or `nil` if the person did not set it |
| `settings.timezone()` | int - minutes from UTC (`-180` = UTC-3) |

## `camera`

| Function | Returns |
|---|---|
| `camera.start([y [, altura]])` · `camera.stop()` | - · - (turn on, turn off) |
| `camera.running()` | bool (is on) |
| `camera.strip()` | `[y, altura]` or `nil` (the strip) |
| `camera.error()` | text (error) |
| `camera.photo([nome])` | bool (saves a `.bmp` in the app folder) |
| `camera.photo_state()` | `""`, `"capturando"`, `"gravando"`, `"ok"`, `"falhou"` |
| `camera.last()` | name of the last file |

## `espnow`

| Function | Returns |
|---|---|
| `espnow.state()` | `{"codigo", "texto"}` |
| `espnow.ready()` | bool (ready) |
| `espnow.send(texto)` | bool (send) |
| `espnow.send_to(mac, texto)` | bool - direct to one MAC (`"AA:BB:CC:DD:EE:01"`) |
| `espnow.send_all(texto [, mac])` | bool - on all channels (1 to 13); without `mac`, broadcast. Wi-Fi drops for a few seconds and comes back by itself |
| `espnow.count()` · `espnow.msg(i)` | int · `{"texto", "minha", "quando", "de", "envio", "espressif", "canal", "rssi"}` |
| `espnow.total()` | int (goes up with each message) |
| `espnow.window(sim)` | - (window) |
| `espnow.unread()` · `espnow.mark_read()` | int · - (unread, mark read) |
| `espnow.channel()` · `fixed_channel()` · `fix_channel(c)` | int · int · bool (channel, fixed channel, fix channel) |
| `espnow.can_visit()` · `espnow.sweep()` | bool - can it listen to the other channels without dropping Wi-Fi (connected, C6 v4, no fixed channel)? · bool - listens to channels 1-13 now, without blocking |
| `espnow.peers()` | `[{"mac", "canal", "rssi", "ms"}]` - devices heard (`ms` = how long ago; `canal` 0 = unknown) |
| `espnow.mac()` · `seen()` · `last()` | text · int · int (ms) |

## `mesh` (Meshtastic, read and direct message)

| Function | Returns |
|---|---|
| `mesh.state()` | `{"ativo", "no_ar", "nos", "nao_lidas"}` |
| `mesh.message_count()` · `mesh.msg(i)` | int · `{"de", "nome", "texto", "quando", "canal", "direta", "snr", "mqtt", "minha"}` |
| `mesh.total()` | int |
| `mesh.node_count()` · `mesh.node(i)` | int · `{"num", "id", "nome", "curto", "snr", "idade", "bateria", "saltos", "mqtt", "favorito"[, "lat", "lon"]}` |
| `mesh.my_node()` | int (our node) |
| `mesh.send(numero, texto)` | bool - **direct** message to a node (the `num` of `mesh.node(i)`); `true` = it entered the send queue |

`mesh.enviar` has limits, because a script must not go around talking on a public channel:
only a direct message to **one** node (never broadcast); it refuses (`false`) the number `0`,
`0xFFFFFFFF` (broadcast) and the node itself, empty text or text over 200 bytes,
and accepts **at most one every 10 s on the whole device** (all apps together).

The Berry integer here is 32-bit signed: a node number above
2147483647 shows up **negative** in `mesh.no(i)["num"]` and `mesh.meu()` (the
`0xFFFFFFFF` broadcast is `-1`). Use the number as it came; written out in full
(`4294967295`) Berry clips it to 2147483647, which is another node.

## `gnss` - GPS satellites on the Grove

| Function | Returns |
|---|---|
| `gnss.start()` · `stop()` · `running()` | bool (turn on, turn off, is on) |
| `gnss.satellites()` | `[{"sis", "prn", "elev", "azim", "snr", "pos", "idade"}]` or `nil` |
| `gnss.version()` | int (changes at each round) |
| `gnss.time()` | `{"valida", "fix", "ano", "mes", "dia", "hora", "min", "seg"}` (UTC) |

## `pins` (pinos) - the free pins (M5-Bus and Grove)

`pins.list()` gives the free pins: G2 G3 G4 G5 G6 G7 G16 G17 G18 G19 G35 G45 G47 G48 G51 G52
and G53 G54 (Grove, only when Mesh and GPS are not using it). System pins never. Errors raise
`pinos_error` (use `try`). Closing the app releases everything. Pins are 3.3 V: never 5 V.

| Function | Does |
|---|---|
| `pins.output(g)` · `write(g, 0/1)` | output pin (LED, relay) |
| `pins.input(g [, pins.UP/DOWN])` · `read(g)` | input, optional internal pull-up/down; `read` → 0/1 |
| `pins.analog(g)` | millivolts (0 to ~3100). Only G16-G19 and G51-G54 |
| `pins.pwm(g, hz, percent)` | PWM 1 to 40000 Hz (servo: `pwm(g, 50, 7.5)`). Up to 6 pins, 3 frequencies |
| `pins.release(g)` | releases the pin |
| `pins.i2c(sda, scl [, hz])` | opens I2C (default 100000) → id (1 or 2) |
| `pins.i2c_scan(id)` | `[addresses]` that answered |
| `pins.i2c_write(id, addr, [bytes])` | writes |
| `pins.i2c_read(id, addr, n [, register])` | `[bytes]`; with register, writes it first |
| `pins.serial(tx, rx, baud)` | opens serial → id (1 or 2); `-1` = no such side |
| `pins.serial_send(id, text)` · `serial_receive(id)` | sends; receives what arrived (`""` = nothing, never waits) |
| `pins.i2c_close(id)` · `serial_close(id)` | closes |

## Berry standard library available

| Module / function | What for |
|---|---|
| `print`, `str`, `int`, `real`, `bool`, `number`, `size`, `type`, `classname`, `isinstance`, `format`, `assert`, `compile` | base functions |
| `import string` | `format`, `find`, `split`, `replace`, `count`, `toupper`, `tolower`, `startswith`, `endswith`, `byte`, `char`, `hex`, `tr`, `escape` |
| `import math` | `sin` `cos` `tan` `atan2` `sqrt` `pow` `exp` `log` `log10` `abs` `floor` `ceil` `round` `min` `max` `deg` `rad` `rand` `srand` `pi` ... |
| `import json` | `json.load(text)` · `json.dump(value)` |
| `import time` | `time.time()` · `time.dump(t)` · `time.clock()` |
| `import global` | read/create global variables by name |
| `import gc` | `gc.collect()` · `gc.allocated()` |
| `import strict` | forces variables to be declared with `var` |

Lists: `push` `pop` `insert` `remove` `find` `size` `resize` `clear` `concat` `reverse` `copy` `keys`.
Maps: `find` `contains` `insert` `remove` `size` `keys`.

**Not available here:** `open()`, `load("file")`, `save()` (files only through the
`card` and `files` modules) and the `os` module. Do not use `input()`: nobody can type in
an app console (it returns `""`). There is also no `introspect` module,
nor `bytes` pointing to an address (`bytes(ptr, n)`).

## Ready-made examples

Counter with a button:

```berry
# name: Contador
var n = 0
def draw(tudo)
  screen.clear(theme.BACKGROUND)
  screen.text(str(n), 40, 40, 6, theme.TEXT)
  screen.button(40, 200, 240, 80, "+1", theme.APP_GREEN)
end
def touch(x, y)
  if screen.inside(x, y, 40, 200, 240, 80) n += 1 system.redraw() end
end
```

Fetch JSON from the internet (without waiting):

```berry
import json
# name: Busca
# period: 500
var msg = "touch to fetch"
def touch(x, y) if net.request("https://example.com/dados.json") msg = "fetching..." end end
def draw(tudo)
  var e = net.state()
  if e == "pronto"
    var r = net.response()
    try msg = str(json.load(r["texto"])["valor"]) except .. msg = "bad JSON" end
  elif e == "erro" msg = net.response()["erro"] end
  screen.clear(theme.BACKGROUND)
  screen.text(msg, 20, 20, 3, theme.TEXT)
end
```

Save and read app data:

```berry
import json
# name: Dados
var d = {"cliques": 0}
def open()
  var t = card.read("dados.json")
  if t != nil d = json.load(t) end
end
def touch(x, y)
  d["cliques"] += 1
  card.write("dados.json", json.dump(d))
  system.redraw()
end
def draw(tudo)
  screen.clear(theme.BACKGROUND)
  screen.text(format("%d clicks", d["cliques"]), 20, 20, 3, theme.TEXT)
end
```

Read the IMU:

```berry
# name: Nivel
def open() system.period(100) end
def draw(tudo)
  var a = system.imu()
  screen.clear(theme.BACKGROUND)
  if a != nil
    screen.text(format("x %.2f  y %.2f  z %.2f", a[0], a[1], a[2]), 20, 20, 3, theme.TEXT)
  end
end
def close() system.period(0) end
```

## Limits

- Memory: all Berry machines together use at most **4 MB**; beyond that, `memory_error`.
- Time: **2 s** per event, **5 s** to open, **200 ms** per `background()`; beyond that, `tempo_esgotado` (it is not caught by `try/except`).
- Up to 16 apps in `apps/Berry/`, 8 layers per app.
- Check on the Mac before copying: `testes/checar_be.sh MyApp.be`.
