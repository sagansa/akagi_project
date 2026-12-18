# FireLink local prototype

A local-only monitor intended to test whether the Daytech smoke alarm's 433.92 MHz transmission can be received through an MX-RM-5V and ESP32, then display decoded RF frames, GPS status, and event history on a laptop-hosted dashboard.

**This is a monitoring prototype, not a fire-dispatch service and not a replacement for the smoke alarm.** The alarm must remain intact and operational. Until a received RF code is matched to the Daytech alarm, the dashboard reports “Sinyal RF diterima” without attributing its source or calling it a fire.

## Local dashboard

Requirements: Python 3.9 or newer. The server uses only the Python standard library.

```sh
cd local-web
python3 server.py --host 0.0.0.0 --port 8000
```

Open `http://127.0.0.1:8000/` on the laptop. To open it from a phone on the same Wi-Fi, use the laptop's local IPv4 address, for example `http://192.168.1.20:8000/`. On macOS, `ipconfig getifaddr en0` usually prints the Wi-Fi address. If the laptop and ESP32 are on different networks, they cannot exchange local events.

Events are stored in `local-web/events.sqlite3`. The server accepts `POST /api/events` and `POST /api/heartbeat`, and serves event history at `GET /api/events?limit=50` and device state at `GET /api/status`. The server binds to the LAN when started with `--host 0.0.0.0`; it has no authentication, so keep it on a trusted private Wi-Fi network and do not port-forward it to the internet.

Run the Python tests from `local-web/`:

```sh
python3 -m unittest discover -s tests -v
```

## Firmware folders

The old sketch is not included or edited. The diagnostic and main firmware are separate Arduino sketches so their `setup()` and `loop()` functions never compile into the same sketch:

- `firmware/RFProbe/RFProbe.ino` — serial diagnostic; prints only codes that RC-Switch can decode.
- `firmware/FireLinkLocal/FireLinkLocal.ino` — GPS, RF event queue, local Wi-Fi, heartbeat, and HTTP upload.

Install the Espressif ESP32 board package and the `RC-Switch` Arduino library. Open each `.ino` from its own folder. The NEO-6M parser is local and has a host-side C++ test:

```sh
cd firmware/FireLinkLocal
c++ -std=c++11 -Wall -Wextra -Werror tests/test_gps_rmc_parser.cpp -o /tmp/firelink-gps-parser-test
/tmp/firelink-gps-parser-test
```

The display font is Barlow Condensed, served locally from `local-web/static/assets/fonts/`; its SIL Open Font License is included beside the font files.

## Configure the laptop address and Wi-Fi

Copy `firmware/FireLinkLocal/secrets.example.h` to `firmware/FireLinkLocal/secrets.h` and edit the Wi-Fi values and server base URL. The actual secrets file is excluded from Git.

`FIRELINK_SERVER_BASE_URL` must be the laptop's LAN URL, not `localhost` or `127.0.0.1`, because those addresses refer to the ESP32 itself. Example:

```cpp
#define FIRELINK_SERVER_BASE_URL "http://192.168.1.20:8000"
```

The desktop server must be running before the ESP32 can post events. The browser page updates from the local API every five seconds.

## Wiring and safe test sequence

**Do not modify or open the Daytech alarm.** Use its built-in TEST button only; do not create smoke for this prototype test.

1. Confirm the exact ESP32 board pin labels before wiring. The sketches currently use GPIO 27 for RF data, GPIO 16 for GPS RX, and GPIO 17 for GPS TX; change these constants if the board requires different safe pins.
2. Connect the MX-RM-5V receiver's `GND` to ESP32 `GND`. Power its `VCC` only according to that receiver board's marking/specification.
3. Check the receiver's `DATA` high level before connecting it to the ESP32. ESP32 GPIO is 3.3 V logic; if `DATA` can reach 5 V, use a level shifter or suitable divider. Never put 5 V directly on an ESP32 GPIO.
4. Connect GPS `TX` to ESP32 GPIO 16 (GPS RX) and common `GND`. Connect GPS power only to the voltage supported by that exact GPS board. GPS RX to ESP32 GPIO 17 is optional for read-only NMEA.
5. Before uploading the separate `RFProbe` sketch, make a full flash backup and verify it. If flash encryption prevents a recoverable backup, stop. Upload only after the backup is verified and you explicitly approve that upload. Then press the alarm's TEST button and inspect Serial at 115200 baud. Repeat tests to see whether the same code, bit length, and protocol are received consistently.
6. If no stable code is decoded, stop RF integration. The matching 433.92 MHz carrier does not prove that the alarm's encoding is compatible with this receiver/library. Even a decoded frame remains “Sinyal RF diterima” until its code is matched to the Daytech alarm; do not label an unverified frame as an alarm or fire.
7. Do not upload the main sketch until the RF code is matched to the Daytech alarm. Before any further upload, make and verify a new full-flash backup of the current firmware and obtain explicit approval; each upload replaces firmware on the ESP32.

The main sketch holds up to eight events in RAM while the local server/Wi-Fi is unavailable. If the queue fills, it logs the drop over Serial and discards the newest event; a reboot clears the in-memory queue. GPS may not get a fix indoors; an event is still recorded with no coordinates in that case.

## Production deployment preparation

Ubuntu/Debian systemd and Cloudflare Tunnel templates are documented in [`deploy/README.md`](deploy/README.md). They are preparation files only; production DNS, Access, and server setup are not applied yet.
