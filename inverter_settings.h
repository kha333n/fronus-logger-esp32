// Fronus logger: inverter settings the backend may change.
//
// Each setting is one PI30 command. The table is filled once at boot from
// fronus-logger.yaml (on_boot), because entity IDs are not visible here; the
// upload code then uses it both to report the inverter's current values and
// to apply changes that come back from the backend.
#pragma once

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/json/json_util.h"
#include "esphome/components/pipsolar/pipsolar.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/log.h"

namespace fronus {

// A numeric setting from QPIRI, written with a printf-style command.
struct NumberSetting {
  const char *key;                    // name used by the backend
  esphome::sensor::Sensor *now;       // the inverter's current value
  float lo, hi;                       // values outside this range are ignored
  const char *fmt;                    // e.g. "PBFT%04.1f"
  int decimals;                       // for reporting
  bool writable;                      // false: reported only, never changed from the backend
};

// An on/off option from QFLAG, reported only (written with PE<x> / PD<x>,
// which the logger does not send: these are set on the inverter itself).
struct FlagSetting {
  const char *key;
  char letter;
  esphome::binary_sensor::BinarySensor *now;
};

struct Inverter {
  esphome::pipsolar::Pipsolar *hub = nullptr;
  std::vector<NumberSetting> numbers;
  std::vector<FlagSetting> flags;
};

inline Inverter &inverter() {
  static Inverter inv;
  return inv;
}

// Send a command for every writable setting in `s` whose value differs from
// the inverter's. Unchanged values send nothing: the inverter stores settings
// in memory with limited write cycles. Settings that are not writable, and the
// on/off options, are refused whatever the backend sends.
inline void apply_inverter_settings(ArduinoJson::JsonObject s) {
  Inverter &inv = inverter();
  if (inv.hub == nullptr) return;
  for (const auto &n : inv.numbers) {
    if (!s[n.key].is<float>()) continue;
    if (!n.writable) {
      ESP_LOGW("settings", "Refused %s: set on the inverter only", n.key);
      continue;
    }
    const float want = s[n.key].as<float>();
    if (std::isnan(want) || want < n.lo || want > n.hi) {
      ESP_LOGW("settings", "Ignored %s=%.1f (allowed %.1f..%.1f)", n.key, want, n.lo, n.hi);
      continue;
    }
    if (n.now->has_state() && !std::isnan(n.now->state) && std::fabs(n.now->state - want) < 0.05f) continue;
    char cmd[24];
    snprintf(cmd, sizeof(cmd), n.fmt, want);
    ESP_LOGI("settings", "%s -> %s", n.key, cmd);
    inv.hub->queue_command(cmd);
  }
  for (const auto &f : inv.flags) {
    if (s[f.key].is<int>()) ESP_LOGW("settings", "Refused %s: set on the inverter only", f.key);
  }
}

// Append `"key":value` pairs for every setting the inverter has reported.
inline void report_inverter_settings(std::string &out) {
  char buf[48];
  for (const auto &n : inverter().numbers) {
    if (!n.now->has_state() || std::isnan(n.now->state)) continue;
    snprintf(buf, sizeof(buf), ",\"%s\":%.*f", n.key, n.decimals, n.now->state);
    out += buf;
  }
  for (const auto &f : inverter().flags) {
    if (!f.now->has_state()) continue;
    snprintf(buf, sizeof(buf), ",\"%s\":%d", f.key, f.now->state ? 1 : 0);
    out += buf;
  }
}

}  // namespace fronus
