# Tests

Two sets, both run on a computer, without the rover. GitHub runs them, and builds the firmware with and
without controllers, on every push (`.github/workflows/build.yml`).

## Host tests: the firmware's web server

```sh
tests/host/run.sh
```

Builds `app_server.cpp` with g++ against small stand-ins for the ESP32 libraries (`host/stubs/`), and checks
its handlers: settings and their saving, the access token, Wi-Fi and page password settings, firmware updates
and rollback, the Bluetooth controllers, driving over the WebSocket, the failsafe and the status JSON. Needs g++
and python3.

`run.sh` leaves out `startCameraServer()`, which needs the real web server. Everything else in the file is tested
as it is. The `[serial]` lines in the output are what the rover would print.

## Page tests: the web page

```sh
node tests/web/run.mjs              # all of them
node tests/web/run.mjs wifi status  # some
```

Serves `web/` from a mock rover and loads it in headless Chrome, then checks what the page shows and sends:
the sliders and their saving, driving with the keys over the WebSocket or plain requests, reloading after a
restart, the settings panel, video only and full screen, the Wi-Fi, page password, firmware update, controller
and status sections. Needs Node.js 22 or later and Chrome or Chromium (set `CHROME` to its path if it isn't
found). It uses ports 18080 and 9333.

Both print `FAIL` and what they got for each check that fails, end with the number of checks passed, and exit
with an error if any failed.
