# Scout32 firmware (ESP32 Arduino core 3.x port)

This is the firmware for the **[Scout32](https://www.pilothobbies.com/product/scout32/)**, a small
3D-printed tracked FPV rover designed by **Pilot Hobbies** (Pilotgeek). It runs on an
**ESP32-CAM** and uses a **DRV8833** dual H-bridge to drive two N20 gear motors. When it boots, the rover
creates its own Wi-Fi network and serves a web page with a live camera feed and driving controls.
You drive it from a phone or computer browser.

This repo is the original Pilot Hobbies `Scout32MX1508` sketch (v2.3), **ported to ESP32 Arduino
core 3.x**. The upstream code only compiles against the old ESP32 core 1.0.6. This port builds
with current toolchains (tested with core **3.3.12**).

## Credits & upstream

All credit for the Scout32 design, the 3D models, the electronics layout and the original firmware
goes to **Pilot Hobbies**:

- Product page, STL files, manual and build video: **https://www.pilothobbies.com/product/scout32/**
- YouTube: https://www.youtube.com/user/Pilotgeek
- Contact: see the product page

The upstream archives are imported verbatim in this repo's git history and tagged, so you can diff
against them (for example `git diff v2.3`):

| Tag    | Source |
|--------|--------|
| `v2.2` | [`Scout32-ScoutXL_2.2.zip`](https://www.pilothobbies.com/wp-content/uploads/2022/05/Scout32-ScoutXL_2.2.zip) |
| `v2.3` | [`Scout-Arduino-2.3.zip`](https://www.pilothobbies.com/wp-content/uploads/2024/05/Scout-Arduino-2.3.zip) |

Get the **STL files, the build manual and the wiring diagrams** from the Pilot Hobbies product
page. This repo contains only the firmware.

### License

**The upstream license is unclear.** The Pilot Hobbies product page and the downloaded archives
include no license, copyright notice or terms of use. Until the author states otherwise, treat the
upstream code as **all rights reserved by Pilot Hobbies**. This repo shares it in good faith, for
personal and hobby use only. If you are the author and want this changed or taken down, please open
an issue.

Parts of `app_server.cpp` (the HTTP server, the MJPEG streaming and the capture handlers) come from
Espressif's `CameraWebServer` example in
[arduino-esp32](https://github.com/espressif/arduino-esp32), which is licensed under Apache-2.0.

## What changed in the 3.x port

- Uses the new LEDC API (`ledcAttachChannel()`, and `ledcWrite()` by pin instead of by channel).
- Motor PWM runs at 20 kHz, on all four driver inputs. The original asked for 8000 Hz at 16-bit
  resolution, which the hardware cannot do; core 1.0.6 silently ran it at about 1220 Hz instead.
  See [Motor driver](#motor-driver).
- Explicit PWM channels: 0 to 3 for the motors, 4 for the LED. The core maps channels 0 to 7 to the
  ESP32's high-speed LEDC group, while the camera XCLK uses the low-speed group (timer 0, channel 0),
  so they can't collide. Channel 8 would: it maps to low-speed channel 0.
- Camera config is zero-initialised and uses `grab_mode` and `fb_location` (`CAMERA_GRAB_LATEST`
  for lower latency when PSRAM is present). Uses the renamed `pin_sccb_*` fields.
- Removes the `dl_lib` dependency, which no longer exists in core 3.x. `/capture` now returns the
  sensor JPEG directly.
- Maps the Resolution slider to frame sizes by name. Core 3.x renumbered the camera frame sizes, so the
  upstream slider values would select different sizes. The camera now starts at CIF, the largest size
  the slider offers, so its JPEG buffers are big enough for every choice.
- Requests need an access token, a new random one on every boot, which the web page gets when it
  loads. Other web sites open in the same browser can no longer drive the rover or watch the camera.
- The web page lives in `web/` as plain HTML, CSS, JS and images, packed into the firmware by
  `tools/pack_web.py` (see [Editing the web page](#editing-the-web-page)). The browser caches the
  images, scripts and styles instead of downloading them on every load.
- The rover saves the web page settings (speed, trim, lights, quality, resolution and rotation) in
  its flash and restores them at boot. Upstream reset them on every boot, and kept the rotation in
  the browser only.
- Wi-Fi can be set up from the web page: the rover joins your network at boot, and starts its own
  network again if it can't. Its own network can have a password, set from the page too. Upstream
  could only do one or the other, chosen when building, and in client mode waited forever for the
  network and printed its password on the serial port.
- Optional page password (HTTP basic authentication), off by default, set from the page.
- Sets the hostname before starting Wi-Fi. Core 3.x only applies it then, so upstream's was ignored.
- Firmware updates over Wi-Fi, protected by a password, with automatic rollback to the previous
  firmware if the new one can't be reached. The flash is split into two app partitions
  (`partitions.csv`), so the firmware can be at most 1.9 MB (it's about 1.1 MB, 1.5 MB with
  Bluetooth controllers).
- Optional Bluetooth game controllers, off by default (see
  [Bluetooth controllers](#bluetooth-controllers)).

The pinout and the controls are the same as upstream v2.3.

## Hardware

| Part | Notes |
|------|-------|
| ESP32-CAM (AI-Thinker) with OV2640 | Default target. WROVER boards need pin changes, see below |
| DRV8833 dual DC motor driver module | 2.7 to 10.8 V. Upstream used an MX1508, see [Motor driver](#motor-driver) |
| 2× N20 gear motors | Tracks |
| USB-to-serial adapter, or an ESP32-CAM-MB "programmer" board | For flashing. The ESP32-CAM has no USB port |
| Power | A battery within the DRV8833's 2.7 to 10.8 V, which feeds the motors directly. Set `MotorMaxPercent` for your motors, see [Motor driver](#motor-driver) |

### Wiring (ESP32-CAM → DRV8833)

| ESP32-CAM GPIO | DRV8833 | Function |
|--------|--------|----------|
| GPIO12 | IN1 | Left motor forward (PWM) |
| GPIO13 | IN2 | Left motor reverse (PWM) |
| GPIO15 | IN3 | Right motor forward (PWM) |
| GPIO14 | IN4 | Right motor reverse (PWM) |
| GPIO2  | (EEP) | Optional driver sleep, see below. Leave EEP unconnected otherwise |
| GPIO4  | (on-board) | Flash LED, used as headlights |

The left motor goes on OUT1/OUT2, the right one on OUT3/OUT4. If a track spins the wrong way, swap
that motor's two wires.

**Leave EEP and ULT unconnected.** The module's J1 bridge ("en", closed as it comes) pulls EEP, the
driver's sleep pin, up to VCC through 47 kΩ, so the driver is always on. ULT is its fault output.

While the ESP32 starts, before the firmware runs, the motor pins are only pulled by the ESP32. On a
bare ESP32-CAM, at power-on, the left motor's two pins disagreed for 3 µs to 6 ms (a logic analyzer,
two captures, four power-ups): too short to move the rover. After that, the left motor's pins are
pulled low (it coasts) and the right motor's high (it brakes), until the firmware sets all four low
together.

**Optional: a sleep pin, so the driver stays off while the ESP32 starts.** It needs the J1 bridge cut,
which you can't undo without soldering:

1. **Cut the trace between J1's two pads.** Check with a meter, with nothing powered: EEP must no
   longer show a connection to VCC. If it still does, wiring it to GPIO2 puts the battery's voltage
   on the ESP32 and destroys it.
2. **Wire EEP to GPIO2, with a resistor from EEP to GND.** The driver sleeps while EEP is below
   0.5 V (DRV8833 datasheet), and the ESP32-CAM pulls GPIO2 high for the first milliseconds after
   power-on, so the resistor has to win: at most about a fifth of the resistance between GPIO2 and
   3V3, measured with nothing powered (4.7 kΩ against 47 kΩ). GPIO2 low is also what flashing
   over USB needs.
3. **Check it:** power the ESP32 with GPIO0 bridged to GND, which holds it in flash mode, and
   measure EEP: below 0.5 V.

The firmware drives GPIO2 either way: high once the motor inputs are low, low before a restart.

Give the ESP32-CAM and the DRV8833 a **common ground**. If the ESP32 restarts when the motors start
(the page shows "brownout" as the reason), add a capacitor of a few hundred µF across the DRV8833's
VCC and GND, close to it.

To change the pins, edit the `Motor*` and `LEDPIN` constants near the top of
`sketchbook/Scout32MX1508/Scout32MX1508.ino`.

### Motor driver

The firmware drives the DRV8833 in `motors.cpp`:

- **PWM at 20 kHz.** Small motors like the N20 react fast: at 1 kHz, each pulse was long enough for
  the current to climb to the motor's stall current, whatever the speed.
- **Both directions alike.** Forward holds IN1 high and pulses IN2, so the motor alternates between
  driving and braking; reverse is the mirror image. The speed follows the duty.
- **The motor pins go low together** at boot, so no motor drives in between. With the optional sleep
  pin, the driver also sleeps until then, and again before a restart.
- **A crash or a brownout stops the motors at once.** Either restarts the ESP32 without stopping its
  PWM, so the motors used to keep driving through the restart, about 1.4 s after a crash.
- **Speed changes ramp**, from stopped to full speed in 0.3 s, and from full forward to full reverse
  in 0.6 s. Starting, stopping or reversing at once draws the motors' stall current, which can make
  the battery's voltage drop and the ESP32 restart. Stopping brakes the motors to a stop, then
  lets them coast.
- **The motors' voltage is capped** by `MotorMaxPercent`, near the top of
  `sketchbook/Scout32MX1508/Scout32MX1508.ino`: the motors' rated voltage divided by the
  battery's, in %. It's 66 for 6 V motors on a 9 V battery; use 71 on a 2S LiPo (8.4 V full), and
  100 if the motors are rated for the battery's voltage. Speed 8 on the page gives 98 % of this cap.
  To build with another value without changing the sketch, put it in
  `sketchbook/Scout32MX1508/local_config.h`, which git ignores: `#define MOTOR_MAX_PERCENT 50`.

**About the MX1508:** upstream used one, and its inputs work the same way, so the firmware drives it
too (leave the sleep pin unconnected). But most boards sold as MX1508 carry a **TC1508A**, rated
for **7.2 V at most**: one burnt on a 9 V battery. Check the chip's marking. They also have no
sleep pin, so a motor can turn while the ESP32 starts.

## Configure

Nothing needs changing: the Wi-Fi can be set up from the web page (see [Wi-Fi](#wi-fi)). The
settings at the top of `sketchbook/Scout32MX1508/Scout32MX1508.ino` are the defaults, used until
you change them from the page:

```cpp
const char* apName = "Scout32";      // the rover's own network, at http://192.168.4.1
const char* apPassword = "";         // its password: empty = open network, otherwise 8 to 63 characters
const char* homeSsid = "";           // a network to join at boot instead, empty = none
const char* homePassword = "";
const unsigned long joinTimeout = 15000; // ms to try joining it before starting the rover's own network
const char* hostname = "Scout32";    // name shown in your router's list of devices
const char* pagePassword = "";       // password the browser asks for to load the page, empty = none
int channel = 11;                    // Wi-Fi channel of the rover's own network
int maxconnection = 1;               // one driver at a time
```

**Set a password** for the rover's network if you don't want anyone nearby to be able to take
control of your rover.

## Build & flash

You need the **esp32 by Espressif Systems** board package, **version 3.x**. Version 1.0.6/2.x will
not compile this. Select the **AI Thinker ESP32-CAM** board.
The firmware sets the CPU to 80 MHz itself, to save power (with the page open, the board drew about 78 mA instead of
95 mA at 240 MHz), so the board's CPU frequency option has no effect.

### Put the ESP32-CAM in flash mode

- **ESP32-CAM-MB adapter:** plug it in. Most boards enter flash mode automatically. If yours
  doesn't, hold **IO0**, press **RST**, then release IO0.
- **FTDI / USB-serial adapter (3.3 V logic):** wire adapter TX→U0R, RX→U0T, GND→GND, 5 V→5 V.
  **Bridge GPIO0 to GND**, then press reset. Once flashing has finished, remove the bridge and press
  reset again to run the firmware.

### Option A: Arduino IDE

1. *File → Preferences → Additional boards manager URLs*: add
   `https://espressif.github.io/arduino-esp32/package_esp32_index.json`
2. *Tools → Board → Boards Manager*: install **esp32** by Espressif, **3.x**.
3. Open `sketchbook/Scout32MX1508/Scout32MX1508.ino`.
4. *Tools → Board*: **AI Thinker ESP32-CAM**. *Tools → Port*: your adapter.
5. Click **Upload**.

### Option B: arduino-cli

```sh
arduino-cli config add board_manager.additional_urls \
  https://espressif.github.io/arduino-esp32/package_esp32_index.json
arduino-cli core update-index
arduino-cli core install esp32:esp32

# build
arduino-cli compile --fqbn esp32:esp32:esp32cam sketchbook/Scout32MX1508

# flash (adjust the port: /dev/ttyUSB0, /dev/ttyACM0, COM3, ...)
arduino-cli upload --fqbn esp32:esp32:esp32cam -p /dev/ttyUSB0 sketchbook/Scout32MX1508

# watch the boot log
arduino-cli monitor -p /dev/ttyUSB0 -c baudrate=115200
```

On Linux you may need to be in the `dialout` (or `uucp`) group to access the serial port.

Before the first upload, create the firmware update password file (see
[Updating over Wi-Fi](#updating-over-wi-fi)). Without it, the firmware builds but can't be updated
over Wi-Fi.

## Drive it

1. Power the rover. When it is ready, the headlight LED **blinks 5 times**.
2. Connect your phone or laptop to the Wi-Fi network **`Scout32`**.
3. Open **http://192.168.4.1** in a browser. If the rover joined your network instead (see
   [Wi-Fi](#wi-fi)), use its address on that network.
4. Drive with the **arrow keys**, or hold the on-screen arrow buttons: forward and back under your
   left thumb, left and right under your right one. The video and the buttons fill the screen; held
   sideways, a phone shows the video between them.
   With a firmware built for them, a [Bluetooth controller](#bluetooth-controllers) works too.

The buttons in the video's corner:

- **Full screen**, where the browser allows it (not on iPhones: save the page to the home screen
  instead, see below).
- **Video only** hides the arrow buttons, and the video fills the screen. It turns on by itself when a
  controller connects, and off when it disconnects.
- **Settings** opens a panel with the controls below and the other sections. ✕ closes it.

To open it like an app, without the browser around it, save it to the phone's home screen: on an
iPhone, *Share → Add to Home Screen*; on Android, Chrome's menu → *Add to Home screen*. Android only
installs it as an app when the page comes over HTTPS, for example through a reverse proxy (see
below) with a certificate. At `http://192.168.4.1` it adds a shortcut that opens
in a browser tab.

The settings have these controls:

| Control | What it does |
|---------|--------------|
| Speed | Motor speed, from 0 to 8. 8 is the most the motors get, see [Motor driver](#motor-driver) |
| Trim | Corrects drift if one track is faster than the other |
| Lights | Headlight (flash LED) brightness, off by default |
| Picture → Quality / Resolution | JPEG quality (sharper to the right) and frame size of the video |
| Picture → Brightness / Contrast / Saturation | The camera's picture settings |
| Picture → Mirror | Swaps left and right |
| Picture → Rotate | Rotates the video by 90° to match how the camera is mounted. The camera itself does the 180° turn, so snapshots come out the right way up at 0° and 180°. At 90° and 270°, the page shows the video in an upright frame, full size |

The rover saves these settings as soon as you change them and restores them when it boots, so they
survive a reboot or a battery change. Uploading new firmware keeps them. To reset them to the
defaults, upload with *Tools → Erase All Flash Before Sketch Upload* enabled, or with arduino-cli:

```sh
arduino-cli compile --upload --fqbn esp32:esp32:esp32cam:EraseFlash=all -p /dev/ttyUSB0 sketchbook/Scout32MX1508
```

The **Status** section of the settings shows how the rover is doing, updated every second while it's open, with
a graph of the last 2 minutes for each tile:

| Tile or line | What it shows |
|--------------|---------------|
| Chip temperature | The ESP32's own sensor, and the peak since boot. It's rough (a few degrees off, differently on each chip), so watch the trend |
| CPU load | Each core's load, from the time FreeRTOS spends idle |
| Free memory | Internal memory, what Wi-Fi and Bluetooth need: free now, lowest since boot, largest block |
| Wi-Fi signal | When joined to a network, in dBm, and the channel |
| Bluetooth signal | With a controller connected, the best one's signal: "good", or how many dB below good. A Zero 2 still drove fine at −42 dB, across a house, and lost the link just past −44 dB, so it doesn't turn red: there's little warning. When the link drops, the rover stops |
| Video | Frames and data sent per second, with a camera |
| Below the tiles | Time since boot and why it started (power on, restart, crash, watchdog...), free PSRAM, devices on the rover's own network, what's driving and the failsafe stops since boot |

**Failsafe:** if the rover receives no command for **4 seconds**, for example because the browser
closed or Wi-Fi dropped, it stops the motors. While you drive, the page sends its commands over a
WebSocket (`/ws`), so they arrive in order, and resends them every second. If the page driving the
rover closes or reloads, the rover stops straight away. Behind a reverse proxy, the proxy has to pass
WebSockets through (Traefik and nginx with `proxy_set_header Upgrade` do); if it can't, the page
falls back to plain requests.

The video comes from a second web server, on port 81, so it doesn't hold up the page. The page asks
for it at `/stream` on its own address, and the rover redirects that to port 81. Behind a reverse
proxy, send the path `/stream` to the rover's port 81, and everything else to port 80. With Traefik:

```yaml
http:
  routers:
    scout32-stream:
      rule: Host(`scout32.example.com`) && Path(`/stream`)
      service: scout32-stream
  services:
    scout32-stream:
      loadBalancer:
        servers:
          - url: http://192.168.1.50:81
```

To save power, the camera sleeps when nobody has watched for 10 seconds: its clock stops. It wakes up
when the page asks for the video or a still frame. The first frame then takes about half a second,
while the camera readjusts its exposure and colours. The page stops the video while it's hidden
(another tab, the phone's screen off), and starts it again when it shows. If the Wi-Fi drops, the
video restarts a few seconds after the rover is back.

The video stream is also available on its own at `http://192.168.4.1:81/stream?token=...`, and a
single still frame at `http://192.168.4.1/capture?token=...`. The rover prints the token on the
serial port at boot (`Access token: ...`), and it changes on every boot. If the rover reboots while
the page is open, the page reloads itself to get the new one.

Players such as VLC can open the stream too. It has one viewer at a time: a second one waits until
the first one leaves, so close the page before watching it in a player.

The token only stops other web sites. Anyone who can reach the rover can still open the page and
drive. If that matters, set a password for the rover's network, a page password, or both.

### Page password

The **Page password** section of the settings makes the browser ask for a password before loading it.
It's off by default. Any user name works, only the password is checked: 8 to 63 plain characters,
or empty to stop asking. It applies straight away, without restarting.

Only the page itself asks for it. Every other request, including the video, driving, the settings
and firmware updates, needs the access token, which only the page gives out. The browser remembers
the password until you close it, so the automatic reload after a reboot doesn't ask again.

The password is sent unencrypted, like everything else on plain HTTP, so it only keeps out people
who can't see the traffic. On the rover's own network, its Wi-Fi password encrypts the traffic.

If you forget it, upload the firmware with *Erase All Flash Before Sketch Upload* enabled. This
also resets the other settings. If a reverse proxy in front of the rover also uses basic
authentication, use one or the other: the two passwords travel in the same header.

## Wi-Fi

By default the rover starts its own open network, `Scout32`. The **Wi-Fi** section of the
settings changes that. Saving restarts the rover.

- **Join a network:** enter your network's name and password, then tap **Join**. At boot, the rover
  tries to join it for 15 seconds. To find the rover on your network, look for `Scout32` in your
  router's list of devices, or read the address on the serial port (`Camera Ready! Use
  'http://...'`). If it can't join, for example because you're out of range or the password is
  wrong, it starts its own network as usual and the page says so. It tries your network again at
  the next boot. **Forget** goes back to always starting its own network. When your network has
  several access points (a mesh, or an extender), the rover joins the strongest one. When the
  signal gets weak (below -70 dBm), once the rover has stopped for 2 seconds after driving, it
  looks for a stronger access point and moves to one that's at least 10 dB stronger. Looking takes
  about 3 seconds, during which the video and the commands wait, and moving about 5 more, after
  which the page restarts the video by itself.
- **The rover's own network:** set its password (8 to 63 plain characters), or leave it empty for
  an open network. The password also applies when the rover falls back to its own network after
  failing to join yours.

On an open network, anyone nearby can read what the page sends, including the password of the
network you ask the rover to join. Set the rover's password first, reconnect with it, then join
your network.

The passwords are saved on the rover and never sent back to the page. If you forget the rover's
password and it can't join your network, upload the firmware with *Erase All Flash Before Sketch
Upload* enabled (see [Drive it](#drive-it)). This also resets the other settings.

## Bluetooth controllers

The rover can be driven with a Bluetooth game controller, paired with the rover itself. It uses
[Bluepad32](https://github.com/ricardoquesada/bluepad32), which supports most controllers
(8BitDo, PlayStation, Xbox, Switch and others). Tested with an 8BitDo Zero 2.

Only **Bluetooth Classic** controllers work, which most are. Bluetooth LE ones, such as Xbox
controllers with recent firmware, don't connect: the rover turns Bluetooth LE off, as Wi-Fi and the
camera need its memory.

**It's off by default**, because it needs an extra library and **BTstack**, the Bluetooth stack
it runs on, is free for **non-commercial use only**. A firmware built with it falls under that
license too (see `LICENSE-BTstack` in the library). Bluepad32 itself is Apache-2.0.

### Build it in

1. Make the library, once. It needs Python 3, git and an internet connection, and writes
   `sketchbook/libraries/Scout32Bluepad32`, which git ignores:

   ```sh
   python3 tools/bluepad32/make_library.py
   ```

2. Create `sketchbook/Scout32MX1508/local_config.h`, which git ignores, with:

   ```c
   #define CONTROLLERS 1
   ```

3. Build as usual, telling the build where the library is:
   - **arduino-cli:** add `--libraries sketchbook/libraries`, for example
     `arduino-cli compile --fqbn esp32:esp32:esp32cam --libraries sketchbook/libraries sketchbook/Scout32MX1508`.
   - **Arduino IDE:** set *File → Preferences → Sketchbook location* to this repo's `sketchbook`
     folder, or copy `Scout32Bluepad32` into the `libraries` folder of your own sketchbook.

The first build takes longer: the library has over a hundred files to compile.

### Pair a controller

1. Open the **Controllers** section of the settings (it only appears with a firmware built for them)
   and tap **Pair**.
2. Within 60 seconds, put the controller in pairing mode (see its manual).

The page shows the controller once it's connected. The rover remembers up to 4 controllers, and
one can be connected at a time (each takes memory the video needs). A paired controller reconnects
by itself when turned on, others are turned away. **Forget all** removes them all, so they need
pairing again.

### Drive with it

- **D-pad or left stick:** up and down drive, left and right turn while driving, or turn on the
  spot when stopped. The speed and trim are the page's.
- The page and a controller can take turns: the last one to send a command drives.
- **Failsafe:** the rover stops when you let go. If the controller goes out of range or runs out of
  battery while you hold a direction, it stops within about 2 seconds, when the Bluetooth link
  times out. The page's 4-second failsafe doesn't apply while a controller drives: controllers
  only send when something changes.

Bluetooth and Wi-Fi share the same radio. The rover asks the controller for a low-power link, which
would leave most of the time to Wi-Fi, but not every controller accepts: the 8BitDo Zero 2 doesn't.
The rover only searches for controllers while pairing. While pairing, the video and the page are
slower. While no controller is connected, the rover listens for a paired one 20 ms every 160 ms, so
it reconnects within a few seconds even while the video streams. Once one is connected, it stops
listening, which would halve the video.

## Updating over Wi-Fi

Once this firmware is on the rover, later versions can be uploaded over Wi-Fi.

**The first upload of this version must be over USB.** It changes the flash layout to two app
partitions, one running and one receiving updates. The saved settings are kept.

**Set the password first.** Create `sketchbook/Scout32MX1508/ota_password.h`, which git ignores:

```c
#define OTA_PASSWORD "a long password"
```

Without it, updates over Wi-Fi are disabled. To change the password, edit the file and upload
again: the new password applies once that firmware runs.

**Upload** from a computer on the same network:

```sh
arduino-cli compile --fqbn esp32:esp32:esp32cam --output-dir build sketchbook/Scout32MX1508
python3 tools/ota.py --url http://192.168.4.1 build/Scout32MX1508.ino.bin
```

`tools/ota.py` reads the password from `ota_password.h` (or the `OTA_PASSWORD` environment
variable, and the page password from `SCOUT_PAGE_PASSWORD` if there is one), uploads, waits for the rover to restart and checks it runs the new firmware. You can
also use **Firmware update** at the bottom of the web page with the `.bin` file (in the Arduino
IDE: *Sketch → Export Compiled Binary*).

**If an update goes wrong, the rover goes back to the previous firmware by itself.** A new
firmware has to be confirmed: loading the web page (or `tools/ota.py`) does that. If it crashes
before then, the rover restarts into the previous firmware. If it runs but can't be reached, for
example because it broke Wi-Fi, it does the same after 5 minutes. So after updating, load the
page once: an update that is never confirmed is undone at the next restart.

The build checks the firmware size against the *Partition Scheme* menu, but `partitions.csv` is
used whatever the menu says. Select *Minimal SPIFFS* (or add `:PartitionScheme=min_spiffs` to the
FQBN) for the check to use the real 1.9 MB limit.

## Editing the web page

The page is in `web/`: `index.html`, `style.css`, `app.js`, `manifest.json` (for the home screen)
and the images. You can open `index.html` directly in a browser to work on the layout (the controls
only work when it's served by the rover).

The firmware doesn't read `web/` itself: `tools/pack_web.py` packs it into
`sketchbook/Scout32MX1508/web_files.h`, which is compiled in. After changing anything in `web/`,
regenerate the header and commit it together with your change:

```sh
python3 tools/pack_web.py          # regenerate web_files.h
python3 tools/pack_web.py --check  # check web_files.h matches web/
```

Building the firmware doesn't run the script, so a forgotten run silently flashes the old page.
Every file in `web/` is served at `/<name>`, and `%TOKEN%` in `index.html` is replaced with the
access token.

## Tests

`tests/` has tests that run on a computer, without the rover: `tests/host/run.sh` for the firmware's web
server, and `node tests/web/run.mjs` for the web page. See [tests/README.md](tests/README.md). GitHub runs them
and builds the firmware on every push.

## ESP32-WROVER boards

The sketch includes an alternative camera pin block for ESP32-WROVER boards. To use it:

- comment out the *ESP32-CAM (Standard)* camera pin block and uncomment the *ESP32-WROVER* block;
- move the LED to GPIO2 (`LEDPIN = 2`), otherwise the board crashes;
- search the sketch for `WROVER` to find the other notes.

## Troubleshooting

- **`Camera init failed with error 0x...`** on serial, or **Camera not available** on the web page:
  check the camera ribbon cable and the board selection. An unstable power supply can also cause
  this. The rover can still be driven without the camera.
- **Resets when the motors start**, shown as "brownout" in the page's Status section: the motors
  pull the supply voltage down, until the ESP32's brownout detector restarts it. Put a large
  capacitor across the DRV8833's supply, or use a battery that gives more current. USB-rechargeable
  9 V batteries are usually one lithium cell with a converter inside, which limits their current.
  The firmware already ramps the motors' speed, see [Motor driver](#motor-driver). Don't turn the
  brownout detector off: it restarts the ESP32 cleanly, before a low voltage corrupts its flash.
- **Upload fails with `Failed to connect` or `Wrong boot mode`**: the board is not in flash mode.
  See [Put the ESP32-CAM in flash mode](#put-the-esp32-cam-in-flash-mode).
- **Compile errors about `ledcSetup`, `dl_lib` or `pin_sscb_sda`**: you are building the upstream
  code or using an old core. Use this repo with esp32 core 3.x.
- **Video lag or choppy stream**: lower Resolution or Quality on the web page, and keep the rover
  close. Only one client can connect at a time.
