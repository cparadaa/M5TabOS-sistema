# M5tabOS

*[Versão em português](README.md)*

An application operating system for the **M5Stack Tab5** (ESP32-P4 + ESP32-C6),
written in C++ on top of **ESP-IDF 5.5** and **FreeRTOS**, with its own
interface built on M5GFX.

> *An app-based operating system for the M5Stack Tab5, built on ESP-IDF 5.5 and
> FreeRTOS. Documentation and code comments are in Portuguese.*

Current version: **0.7.0** (see [CHANGELOG.md](CHANGELOG.md)).

## What it has

**System**
- Home screen with icons, a status bar (Wi-Fi, Bluetooth, ESP-NOW,
  battery, alerts) and a navigation bar with the time.
- Screen compositor with double buffering, no tearing and no flicker.
- Standard components: scrollable list, chat component (bubbles, virtual
  keyboard, scrolling), buttons and smooth fonts (Roboto at native heights,
  with accents).
- Touch with its own gesture recognition, a touch watchdog and diagnostics
  through the console.
- Power: screen idle, per-app profiles (each app declares the hardware it
  uses), battery measurement through the built-in INA226.
- SD card: a single system writer, batched, for all apps; daily logs on the
  card.
- Multitasking: apps with a background part (they keep running after the
  window is closed), a system worker for slow reads, and a record of the owner
  of each task.
- Serial console and Terminal app with the usual Linux commands (`help`)
  and the system ones (`help sistema`), in Portuguese and in English
  (`estado` = `status`, `wifi varrer` = `wifi scan`).

**Radio**
- **Wi-Fi** through the ESP32-C6 (esp_hosted, SDIO).
- **Bluetooth LE**: the NimBLE stack runs on the P4 and the controller is the
  C6's.
- **ESP-NOW**: runs on the C6, with its own firmware (`c6/` folder).
- **Meshtastic**: talks to a node (for example the Unit C6L) **over the Grove
  cable or over Bluetooth**; it can send the GPS position to the mesh.

**System apps**

| App | What it is for |
|---|---|
| Mesh | Meshtastic messages: conversations, nodes, mesh status |
| ESP-NOW | Direct chat between ESP32 devices |
| Câmera (Camera) | Live view and BMP photo on the card |
| Arquivos (Files) | Browses the card: text, CSV and images |
| Música (Music) | Plays MP3 and WAV from the card's `Music` folder (or `Música`, `Musicas`...), with subfolders, in the background; animated spectrum; miniplayer in the notification center |
| Energia (Power) | Battery, consumption and charts of the day |
| Tarefas (Tasks) | FreeRTOS tasks, CPU and memory, grouped by owner |
| IMU | Accelerometer and gyroscope |
| Ajustes (Settings) | Brightness, volume, Wi-Fi, Bluetooth, ESP-NOW, Meshtastic, screen and more |
| Exemplo (Example) | One card for each system API: the template for writing an app |

Any `main/app_<name>/` folder becomes an app on the home screen, with no
registration anywhere: your app lives right next to these.

## Hardware

- **M5Stack Tab5**, any of the three screens it has had so far
  (ILI9881C + GT911, ST7123, ST7121). M5GFX detects it and the system adjusts;
  the ST71xx screens have not been tested on a device yet (see *Known
  limitations*).
- **ESP32-P4 revision**: v1.x (the Tab5 units sold so far) and v3.x need
  different binaries. `./gravar.sh` reads the device's revision and builds the
  right one; by hand it is `idf.py build` (v1.x) or
  `idf.py -B build_v3 -DM5_CHIP=v3 build` (v3.x). The settings for each are in
  `sdkconfig.defaults.chip_v1` and `_v3`.
- Optional:
  - microSD card in FAT32 or exFAT;
  - ExtPort1 keyboard;
  - GPS or Meshtastic node on the Grove port.

## Build and flash

1. Install **ESP-IDF 5.5** ([official guide](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32p4/get-started/)).
2. Prepare the terminal and build:

   ```bash
   source ambiente.sh
   idf.py build
   ```

   `ambiente.sh` loads `$IDF_PATH/export.sh` (default `~/esp/esp-idf`).
   For a non-default setup, create `ambiente.local.sh`; it is not committed to
   the repository.

3. Flash with the Tab5 connected over USB-C:

   ```bash
   ./gravar.sh
   ```

   The script finds the port by itself (`/dev/cu.usbmodem*` on macOS,
   `/dev/ttyACM*` on Linux) and opens the serial monitor. To choose another
   port: `PORTA=/dev/xxx ./gravar.sh`.

### ESP32-C6 firmware (optional)

**The system works with the factory radio, without updating anything.** Wi-Fi,
internet, Meshtastic over the Grove cable, over USB-A or over the internet and all the apps
run right away. Updating the C6 only adds three things:

| Feature | Factory radio | Updated radio |
|---|---|---|
| Wi-Fi and internet | yes | yes |
| Meshtastic over Grove, USB-A or the internet | yes | yes |
| ESP-NOW | no | yes |
| Bluetooth (and Meshtastic over Bluetooth) | no | yes |
| Radio sniffing and CSI | no | yes |

Without the update, the screens for these features say "rádio C6 de fábrica:
atualização opcional" (factory C6 radio: optional update), and everything else
works normally.

For those who want all three features: the firmware is in the `c6/` folder
(same esp_hosted version as the system, 3.0.10) and needs a serial programmer,
because the C6 has no USB of its own.

The C6 has no USB of its own. It is flashed through the board's programming
connector, with a serial programmer (for example, the M5Stack ESP32
Downloader):

1. **Tab5 off**; the programmer powers the C6.
2. Programmer connected to the computer by **USB-A**. With a USB-C to USB-C
   cable, the programmer gets no power.
3. First of all, make a **backup of the factory firmware**:

   ```bash
   esptool.py -p /dev/xxx read_flash 0 0x400000 backup_c6.bin
   ```

4. Flash:

   ```bash
   c6/gravar.sh
   ```

   The script finds the programmer's port by itself (`/dev/cu.usbserial-*` on
   macOS, `/dev/ttyUSB*` on Linux). To choose another: `PORTA=/dev/xxx c6/gravar.sh`.

5. Power on the Tab5. The boot log should show
   `host=3.0.10 coprocessor=3.0.10 (match)`.

To go back to the original, flash the backup with
`esptool.py write_flash 0 backup_c6.bin`, or use M5Stack's official tool.

What runs on the C6 (sniffing, CSI, FTM, 802.15.4), who decides its Wi-Fi
configuration and the checklist to verify after flashing are in
[docs/RADIO_C6.md](docs/RADIO_C6.md).

## First use

On a new Tab5 (or one flashed with M5Burner) the system opens a quick setup
wizard: language, time zone, the Meshtastic mesh over the internet (the server
for your region) and Wi-Fi. Everything can be changed later in Ajustes
(Settings). To see the wizard again: the `boasvindas` command in the console.

- **Wi-Fi:** in Ajustes > Wi-Fi, tap PROCURAR REDES (search networks) and
  choose the network. The password is asked on screen and stored **encrypted**
  on the card (`apps/Sistema/wifi.txt`), with a key derived from each device's
  chip. Several networks fit: at power-on, the system connects to the known one
  with the strongest signal. You can also write the file by hand (pairs of
  lines: network and password, `-` for an open network; the password is
  encrypted on the next boot) or use the console: `wifi <network> <password>`.
- **Settings:** turn on Wi-Fi, Bluetooth and Grove 5V. How to talk to the
  Meshtastic node is chosen in the Mesh app (Configurar > Via).
- **Meshtastic over Bluetooth:** in Mesh > Configurar > Via, choose Bluetooth.
  - On the first connection the node asks for the **PIN**. The tested default
    is 123456, the one used by devices without a screen.
  - If the node refuses, the keyboard opens by itself so you can type the PIN
    it shows.

## Writing apps

The API reference (screen, touch, tasks, card, notifications, power,
sensors, Wi-Fi, ESP-NOW, Meshtastic, camera, console) is in
[docs/API.md](docs/API.md); the guide on how to think about an app, with the
mistakes we have already made, is in [docs/ESCREVENDO_APPS.en.md](docs/ESCREVENDO_APPS.en.md).
To create an app:

1. copy `main/app_exemplo/` to `main/app_<name>/`;
2. replace `APP_EXEMPLO` with `APP_<NAME>` (the name follows the folder);
3. declare its power profile and delete the cards you will not use.

An app can also answer serial console commands
(`app <app> <command>`), by declaring `.comandos` in the `app_t`.

The kernel architecture is in [docs/ARQUITETURA.md](docs/ARQUITETURA.md), and the
screen foundation in [docs/COMPOSITOR.md](docs/COMPOSITOR.md).

## Structure

```
main/kernel/      core: interface loop, compositor, components (list, chat, keyboard)
main/hal/         hardware: screen, touch, power, card, Wi-Fi, Bluetooth, GPS, camera, IMU
main/services/    services: settings, notifications, log, Meshtastic, ESP-NOW, registry, music player
main/app_*/       applications
c6/               firmware for the ESP32-C6 coprocessor (ESP-NOW + esp_hosted)
compartilhado/    message contract between the P4 and the C6
ferramentas/      generators (fonts, emoji, hardware table) and utilities
components/       Berry (only the berry variant compiles it)
berry_exemplos/   example Berry apps (copy to apps/Berry/ on the card)
variantes/        what changes in each firmware (completa, sistema, m5burner, berry)
testes/           tests that run on the Mac (Mesh protobuf, Berry apps...)
docs/             the documentation (API, architecture, Berry, variants...)
```

## Known limitations

- The ST7123 and ST7121 screens and the ESP32-P4 v3.x build and follow the
  conservative path (idle only turns off the backlight, factory panel clock),
  but have not been tested on a device yet. Reports are welcome.
- The interface and the documentation are in Portuguese (translation comes
  later). The time zone is chosen on first use and in Ajustes > Data e hora,
  with no automatic daylight saving time.
- The battery curve (`hal/tab5_power.hpp`) was calibrated on one unit
  (1306.8 mAh measured). Other batteries may need recalibration.
- Bluetooth is BLE only: the C6 does not do classic Bluetooth.
- Wi-Fi and ESP-NOW share a single-channel radio. With the router connected,
  ESP-NOW stays on its channel.

## License

[MIT](LICENSE). Third-party components have their own licenses: see
[docs/TERCEIROS.md](docs/TERCEIROS.md).
