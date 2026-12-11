# Fronus inverter logger (ESP32 + ESPHome)

A small ESP32 board that plugs into the RS232 "WIFI" port of a Fronus ECO
hybrid inverter, in place of the vendor's Wi-Fi dongle. It:

- reads the inverter every few seconds (Voltronic PI30 protocol, 2400 baud);
- shows the live values on its own web page;
- sends a reading every 10 seconds to **your own backend** over HTTP(S), and
  queues readings while the backend or internet is down;
- takes **settings from the backend** (grid relay mode and limits, inverter
  output and charger priority), so an app can change them remotely;
- reports its home-network address, so an app on the same Wi-Fi can read it
  directly;
- offers an optional **grid relay** output that can disconnect the inverter's
  grid input by battery %, through a contactor you wire yourself.

Tested on a **Fronus ECO 6200** (6.2 kW, 48 V), which reports itself as
`VMII-NXPW5KW`: a Voltronic VM II design. Other Voltronic-based inverters
(Axpert, MPP Solar, EASun and similar) with an RJ45 RS232 port should work the
same way.

Part of a larger project: a Laravel backend and an Android app will follow in
their own repositories.

**Printable guide (PDF):** [docs/Fronus-Logger-Guide.pdf](docs/Fronus-Logger-Guide.pdf): parts, safety,
wiring diagram, ESP32 pin map, desk test, flashing and troubleshooting. Source: `docs/guide/guide.html`.

## Parts

| Part | Notes |
|---|---|
| ESP32 DevKit (ESP32-WROOM-32, 30 or 38 pin) | Any board with a USB-serial chip. |
| MAX3232 module with a female DB9 | Converts the inverter's ±12 V RS232 to 3.3 V logic. Must run on 3.3 V. |
| 12 V → 5 V USB buck module | Powers the ESP32 from the port's 12 V pin. A phone charger works too. |
| LAN cable | Cut off one plug; the cut end gets soldered. |

## Wiring

Check every pin with a multimeter before connecting anything. Pin numbers
are on the inverter's RJ45 port, with the clip down and the contacts facing
you, pin 1 on the left.

| RJ45 pin | Signal | Goes to |
|---|---|---|
| 1 | Inverter transmit (sits at about −5 to −10 V when idle) | MAX3232 DB9 pin 2 |
| 2 | Inverter receive | MAX3232 DB9 pin 3 |
| 4 | +12 V | Buck module IN+ |
| 8 | Ground | MAX3232 DB9 pin 5 **and** buck IN− |
| 3, 5, 6, 7 | not used | Insulate each one separately |

| MAX3232 header | ESP32 |
|---|---|
| VCC | 3V3 (not 5V) |
| GND | GND |
| RXD (module output) | GPIO16 |
| TXD (module input) | GPIO17 |

Buck module USB output → ESP32 USB socket.

Notes:

- **DB9 pins 2 and 3 differ between MAX3232 modules.** If the inverter never
  answers, swap the two data wires at the DB9; it cannot damage anything.
- The colours of a cut cable depend on how it was made. Identify the wires by
  their position in the plug, not by a colour chart.
- Leave the ESP32's own TX/RX (GPIO1/GPIO3) free: they belong to its USB port.
- Never plug the inverter end of the cable into a computer or router LAN port:
  pin 4 carries 12 V.

## Setup

1. Install ESPHome (tested with 2026.11.2):
   `uv tool install esphome==2026.11.2` (or `pip install esphome==2026.11.2`).
2. Copy `secrets.example.yaml` to `secrets.yaml` and fill it in.
3. Connect the ESP32 by USB and flash it:
   `esphome run fronus-logger.yaml`
   Later updates can go over Wi-Fi: `esphome run fronus-logger.yaml --device fronus-inverter.local`.
4. Open `http://fronus-inverter.local` and log in with `web_username` / `web_password`.

The log shows only warnings and errors. Switch on **Debug logs** on the web page to see
every reading and upload; it stays as set across restarts.

If downloading the build tools from GitHub is slow, prefix the build command
with `IDF_GITHUB_ASSETS=dl.espressif.com/github_assets` to fetch them from
Espressif's mirror.

## Sending data to a backend

Set **Backend URL** and **Backend token** on the web page. The request format,
retry rules and offline behaviour are in [docs/API.md](docs/API.md). Leave
the URL empty to keep uploads off.

## Grid relay

The **Grid relay** controls switch one ESP32 output (`GPIO25` by default). That
output is meant to drive a relay, which drives a contactor on the inverter's
grid (AC input) side. **They never change the inverter's own mode or
settings.** Until a relay is wired, nothing is switched.

| Grid relay mode | What the relay does |
|---|---|
| Grid on | Keeps the grid connected (default). |
| Grid off | Disconnects the grid. |
| Auto (battery %) | Connects the grid at or below **min** %, disconnects at or above **max** %, and leaves it as it is in between. |

The grid is always reconnected when the inverter stops answering for two
minutes, reports a fault or a low-battery warning, or when max is not above
min. After any restart the relay starts off (grid connected).

Wire it fail-safe: the relay must be **energised to disconnect**, so a dead,
restarting or unplugged ESP32 leaves the grid connected. Use a contactor rated
for the inverter's AC input current, and have an electrician do the mains
side.

## Troubleshooting

- **"poll timeout" in the log, values stay NA:** swap the data wires at the
  DB9 (see Wiring). If that doesn't help, flash `fronus-probe.yaml`: it tries
  PI30 and Modbus at 2400 and 9600 baud and logs whatever the inverter answers.
- **Values appear but "Warning active" stays on:** the first QPIWS bit is set
  on some units at night with no solar input. `warnings_raw` in the backend
  data shows the exact bits.

## Credits

The PI30 protocol handling is ESPHome's built-in
[pipsolar](https://esphome.io/components/pipsolar/) component. This project
adds the wiring, configuration, upload queue and grid relay logic.

## License

MIT, see [LICENSE](LICENSE).
