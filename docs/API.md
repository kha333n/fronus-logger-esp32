# Backend API

The logger sends readings to one HTTP endpoint that you run. Set its full URL
and a token on the ESP32's web page (**Backend URL**, **Backend token**), or in
`secrets.yaml` before the first flash.

## Request

```
POST <Backend URL>                       e.g. https://example.com/api/v1/readings
Content-Type: application/json
Accept: application/json
Authorization: Bearer <Backend token>    (left out when the token is empty)
```

The device samples every 10 seconds and sends up to 20 readings per request,
oldest first, every 10 seconds, so the backend is never more than about 20
seconds behind the inverter. After an outage it drains the backlog 20 at a
time.

### Body

```json
{
  "device": "fronus-inverter",
  "fw": "0.2.0",
  "model": "VMII-NXPW5KW",
  "sent_at": 1796923571,
  "queued": 2,
  "thinned": 0,
  "warnings_raw": "10000000000000000000000000000000",
  "settings": {
    "output_priority": 2,
    "charger_priority": 2,
    "max_charge_a": 120,
    "max_ac_charge_a": 10,
    "bulk_v": 58.4,
    "float_v": 57.2,
    "cutoff_v": 42.0,
    "grid_mode": "on",
    "grid_on_soc": 30,
    "grid_off_soc": 80
  },
  "settings_rev": 3,
  "network": {
    "ip": "192.168.1.50", "ssid": "HomeWiFi", "bssid": "AA:BB:CC:DD:EE:FF",
    "port": 80, "username": "admin", "password": "..."
  },
  "readings": [
    {
      "ts": 1796923568,
      "grid_v": 231.5, "grid_hz": 50.0,
      "out_v": 230.0, "out_hz": 49.9,
      "load_va": 207, "load_w": 155, "load_pct": 3,
      "bus_v": 384,
      "batt_v": 51.80, "batt_chg_a": 0, "batt_dis_a": 4, "soc": 25,
      "temp_c": 21,
      "pv_v": 0.0, "pv_a": 0.0, "pv_w": 0,
      "mode": "B",
      "load_on": true, "charging": false, "scc_charging": false,
      "ac_charging": false, "warning": true, "fault": false,
      "grid_connected": true
    }
  ]
}
```

### Batch fields

| Field | Meaning |
|---|---|
| `device` | ESPHome device name. Use it to tell several loggers apart. |
| `fw` | Firmware version of this project. |
| `model` | Inverter model from the `QMN` command. |
| `sent_at` | Device clock when the request was built (unix seconds, UTC). |
| `queued` | Readings waiting on the device, including this batch. |
| `thinned` | Readings dropped since boot because the queue was full (see below). |
| `warnings_raw` | Latest `QPIWS` warning bits, as sent by the inverter. |
| `settings` | Inverter settings from `QPIRI`, plus the grid relay settings. |
| `settings_rev` | Last settings revision received from the backend (see Remote settings). |
| `network` | The logger's address on its home network and its web page login, so an app on the same Wi-Fi can read it directly (ESPHome web API, `/events` for live values, digest auth). Only send this to a backend you trust. |

`settings.output_priority`: 0 = utility first, 1 = solar first, 2 = SBU.
`settings.charger_priority`: 0 = utility first, 1 = solar first,
2 = solar and utility, 3 = solar only. `grid_mode` is `auto`, `on` or `off`.

### Reading fields

| Field | Unit | Source |
|---|---|---|
| `ts` | unix seconds, UTC | ESP32 clock (SNTP) when sampled |
| `grid_v`, `grid_hz` | V, Hz | QPIGS |
| `out_v`, `out_hz` | V, Hz | QPIGS |
| `load_va`, `load_w`, `load_pct` | VA, W, % | QPIGS |
| `bus_v` | V | QPIGS |
| `batt_v` | V | QPIGS |
| `batt_chg_a`, `batt_dis_a` | A | QPIGS |
| `soc` | % | QPIGS |
| `temp_c` | °C | QPIGS, heatsink |
| `pv_v`, `pv_a`, `pv_w` | V, A, W | QPIGS |
| `mode` | letter | QMOD: P power on, S standby, L line, B battery, F fault, H power saving, D shutdown |
| `load_on` … `fault` | bool | QPIGS / QPIWS flags |
| `grid_connected` | bool | State of the ESP32's grid relay output (not an inverter value) |

Any value can be `null` if the inverter did not report it.

## Response

- Any **2xx** status means "stored". The device then deletes those readings.
- The body may carry new settings (see below); anything else in it is ignored.
- Anything else, or no response within 8 seconds, means "try again". The
  device keeps the readings and retries after 30 s, doubling the wait up to
  5 minutes while it keeps failing.

## Remote settings

To change settings from your app, reply to an upload with a higher revision:

```json
{"settings_rev": 4, "settings": {"grid_mode": "auto", "grid_on_soc": 25, "grid_off_soc": 70,
                                 "output_priority": 2, "charger_priority": 2}}
```

The device applies the settings once, remembers the revision across restarts,
and reports it as `settings_rev` from then on. Every key is optional.

| Key | Values | Applied to |
|---|---|---|
| `grid_mode` | `auto`, `on`, `off` | Grid relay output |
| `grid_on_soc`, `grid_off_soc` | 5–95, 10–100 (%) | Grid relay output |
| `output_priority` | 0 utility first, 1 solar first, 2 SBU | Inverter (only sent if different) |
| `charger_priority` | 0 utility, 1 solar, 2 solar + utility, 3 solar only | Inverter (only sent if different) |

Inverter settings are stored in the inverter's EEPROM, so change them rarely.

## Duplicates

If the backend stores a batch but the response is lost (timeout, Wi-Fi drop),
the device sends the same readings again. Make `(device, ts)` unique and ignore
or overwrite duplicates, still answering 2xx.

## Offline behaviour

The queue holds 720 readings in RAM. When it is full, the reading whose
neighbours are closest in time is dropped, so a long outage stays covered from
start to end with gradually coarser spacing: a 2-hour outage keeps every
reading, 12 hours keeps one every 10 to 80 seconds, 24 hours one every 10 to
160 seconds. The queue is lost if the ESP32 itself restarts.
