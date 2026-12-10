// Fronus logger: reading queue and JSON batch builder.
//
// Kept free of ESPHome entity IDs: the lambdas in fronus-logger.yaml read the
// sensors and hand plain values to these helpers.
#pragma once

#include <algorithm>
#include <atomic>

#include "esp_http_client.h"
#if CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
#include "esp_crt_bundle.h"
#endif
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

#ifndef FRONUS_QUEUE_SIZE
#define FRONUS_QUEUE_SIZE 720  // about 29 kB of RAM; see Queue for how long outages are covered
#endif

namespace fronus {

// Numeric fields of one reading, in storage order. Values are kept as int16
// scaled by `scale` so a full queue stays small; `scale` also sets the number
// of decimals in the JSON (1 -> 0, 10 -> 1, 100 -> 2).
struct Field {
  const char *key;
  float scale;
};

static const Field FIELDS[] = {
    {"grid_v", 10},     {"grid_hz", 10},    {"out_v", 10},      {"out_hz", 10},
    {"load_va", 1},     {"load_w", 1},      {"load_pct", 1},    {"bus_v", 1},
    {"batt_v", 100},    {"batt_chg_a", 1},  {"batt_dis_a", 1},  {"soc", 1},
    {"temp_c", 1},      {"pv_v", 10},       {"pv_a", 10},       {"pv_w", 1},
};
static constexpr size_t NUM_FIELDS = sizeof(FIELDS) / sizeof(FIELDS[0]);

// Boolean fields, packed into Sample::flags in this bit order.
static const char *const FLAG_KEYS[] = {
    "load_on", "charging", "scc_charging", "ac_charging", "warning", "fault", "grid_connected",
};
static constexpr size_t NUM_FLAGS = sizeof(FLAG_KEYS) / sizeof(FLAG_KEYS[0]);

static constexpr int16_t MISSING = INT16_MIN;  // sent as JSON null

struct Sample {
  uint32_t ts;              // unix time, UTC seconds
  int16_t v[NUM_FIELDS];    // scaled values, see FIELDS
  char mode;                // QMOD letter: P, S, L, B, F, H or D; 0 if unknown
  uint8_t flags;            // bit i = FLAG_KEYS[i]
};

inline int16_t enc(float x, float scale) {
  if (std::isnan(x)) return MISSING;
  float y = std::round(x * scale);
  y = std::max(-32767.0f, std::min(32767.0f, y));
  return static_cast<int16_t>(y);
}

// Fixed-size ring. When it is full, one reading is thinned out: the one whose
// neighbours are closest in time. A long outage therefore stays covered end
// to end, with spacing that coarsens evenly (at 10 s sampling and 720 slots:
// 2 h at 10 s, 12 h at 10-80 s, 24 h at 10-160 s).
class Queue {
 public:
  void push(const Sample &s) {
    if (size_ == FRONUS_QUEUE_SIZE) thin_();
    buf_[(head_ + size_) % FRONUS_QUEUE_SIZE] = s;
    size_++;
  }
  void pop(size_t n) {
    n = std::min(n, size_);
    head_ = (head_ + n) % FRONUS_QUEUE_SIZE;
    size_ -= n;
  }
  const Sample &at(size_t i) const { return buf_[(head_ + i) % FRONUS_QUEUE_SIZE]; }
  size_t size() const { return size_; }
  uint32_t thinned() const { return thinned_; }

 private:
  void thin_() {
    size_t best_i = 1;
    uint32_t best_gap = UINT32_MAX;
    for (size_t i = 1; i + 1 < size_; i++) {
      const uint32_t gap = at(i + 1).ts - at(i - 1).ts;
      if (gap < best_gap) {
        best_gap = gap;
        best_i = i;
      }
    }
    for (size_t i = best_i; i + 1 < size_; i++)
      buf_[(head_ + i) % FRONUS_QUEUE_SIZE] = buf_[(head_ + i + 1) % FRONUS_QUEUE_SIZE];
    size_--;
    thinned_++;
  }

  Sample buf_[FRONUS_QUEUE_SIZE];
  size_t head_{0};
  size_t size_{0};
  uint32_t thinned_{0};
};

inline Queue queue;

// Upload state, shared between the YAML lambdas.
inline uint32_t next_try_ms = 0;
inline uint32_t backoff_ms = 0;

// --- JSON helpers --------------------------------------------------------

inline void add_str(std::string &out, const char *key, const std::string &val) {
  out += '"';
  out += key;
  out += "\":\"";
  for (char c : val) {
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (static_cast<unsigned char>(c) < 0x20) {
      out += ' ';
    } else {
      out += c;
    }
  }
  out += '"';
}

inline void add_num(std::string &out, const char *key, float val, int decimals) {
  char tmp[24];
  out += '"';
  out += key;
  out += "\":";
  if (std::isnan(val)) {
    out += "null";
  } else {
    snprintf(tmp, sizeof(tmp), "%.*f", decimals, val);
    out += tmp;
  }
}

inline void append_sample(std::string &out, const Sample &s) {
  char tmp[24];
  out += "{\"ts\":";
  out += std::to_string(s.ts);
  for (size_t i = 0; i < NUM_FIELDS; i++) {
    out += ",\"";
    out += FIELDS[i].key;
    out += "\":";
    if (s.v[i] == MISSING) {
      out += "null";
    } else if (FIELDS[i].scale == 1) {
      out += std::to_string(s.v[i]);
    } else {
      const int decimals = FIELDS[i].scale >= 100 ? 2 : 1;
      snprintf(tmp, sizeof(tmp), "%.*f", decimals, s.v[i] / FIELDS[i].scale);
      out += tmp;
    }
  }
  out += ",\"mode\":";
  if (s.mode >= 'A' && s.mode <= 'Z') {
    out += '"';
    out += s.mode;
    out += '"';
  } else {
    out += "null";
  }
  for (size_t b = 0; b < NUM_FLAGS; b++) {
    out += ",\"";
    out += FLAG_KEYS[b];
    out += "\":";
    out += ((s.flags >> b) & 1) ? "true" : "false";
  }
  out += '}';
}

// Wraps the oldest `max_n` queued readings in a batch. `meta` is the comma-
// separated object members that go before "readings" (device, settings...).
inline std::string build_batch(const std::string &meta, size_t max_n, size_t &n_out) {
  const size_t n = std::min(max_n, queue.size());
  std::string out;
  out.reserve(meta.size() + 32 + n * 420);
  out += '{';
  out += meta;
  out += ",\"readings\":[";
  for (size_t i = 0; i < n; i++) {
    if (i) out += ',';
    append_sample(out, queue.at(i));
  }
  out += "]}";
  n_out = n;
  return out;
}

// --- Background upload --------------------------------------------------
//
// The HTTPS request runs in its own FreeRTOS task on core 0, so the main loop
// (inverter polling, web page) never waits for the network. The connection is
// kept open between requests, so after the first one there is no TLS
// handshake. The main loop starts a job and later collects the result; only
// the main loop touches the queue and ESPHome entities.

struct Upload {
  TaskHandle_t task{nullptr};
  std::atomic<bool> busy{false};
  std::atomic<bool> done{false};
  std::string url, token, body;
  size_t count{0};
  int status{0};
  std::string reply;
  esp_http_client_handle_t client{nullptr};
  std::string client_url;
};

inline Upload upload;

inline esp_err_t on_http_event(esp_http_client_event_t *e) {
  if (e->event_id == HTTP_EVENT_ON_DATA && upload.reply.size() < 4096)
    upload.reply.append(static_cast<const char *>(e->data), e->data_len);
  return ESP_OK;
}

inline void upload_task(void *) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    Upload &u = upload;
    u.reply.clear();
    if (u.client != nullptr && u.client_url != u.url) {
      esp_http_client_cleanup(u.client);
      u.client = nullptr;
    }
    if (u.client == nullptr) {
      esp_http_client_config_t cfg = {};
      cfg.url = u.url.c_str();
      cfg.method = HTTP_METHOD_POST;
      cfg.timeout_ms = 10000;
      cfg.event_handler = on_http_event;
      cfg.keep_alive_enable = true;
      cfg.buffer_size = 1024;
      cfg.buffer_size_tx = 1024;
#if CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
      cfg.crt_bundle_attach = esp_crt_bundle_attach;
#endif
      u.client = esp_http_client_init(&cfg);
      u.client_url = u.url;
    }
    int status = -1;
    if (u.client != nullptr) {
      esp_http_client_set_method(u.client, HTTP_METHOD_POST);
      esp_http_client_set_header(u.client, "Content-Type", "application/json");
      esp_http_client_set_header(u.client, "Accept", "application/json");
      if (!u.token.empty()) {
        const std::string auth = "Bearer " + u.token;
        esp_http_client_set_header(u.client, "Authorization", auth.c_str());
      } else {
        esp_http_client_delete_header(u.client, "Authorization");
      }
      esp_http_client_set_post_field(u.client, u.body.c_str(), u.body.size());
      if (esp_http_client_perform(u.client) == ESP_OK) {
        status = esp_http_client_get_status_code(u.client);
      } else {
        esp_http_client_cleanup(u.client);   // start fresh next time
        u.client = nullptr;
      }
    }
    u.status = status;
    u.busy = false;
    u.done = true;
  }
}

/** Starts sending `body` in the background. False if a send is still running. */
inline bool start_upload(const std::string &url, const std::string &token, std::string body, size_t count) {
  if (upload.busy || upload.done) return false;
  if (upload.task == nullptr)
    xTaskCreatePinnedToCore(upload_task, "fronus_upload", 10240, nullptr, 1, &upload.task, 0);
  if (upload.task == nullptr) return false;
  upload.url = url;
  upload.token = token;
  upload.body = std::move(body);
  upload.count = count;
  upload.busy = true;
  xTaskNotifyGive(upload.task);
  return true;
}

}  // namespace fronus
