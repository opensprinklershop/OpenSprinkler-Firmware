#ifndef _SENSOR_BASE_HPP
#define _SENSOR_BASE_HPP

#include "sensors.h"
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "ArduinoJson.hpp"

// Forward declarations
class BufferFiller;

// SensorBase now contains the persistent attributes previously stored in the old Sensor_t structure
class SensorBase {
public:
  enum TrendState : int8_t {
    TREND_UNAVAILABLE = 0,
    TREND_STRONG_DOWN = -3,
    TREND_SLIGHT_DOWN = -2,
    TREND_NO_CHANGE = -1,
    TREND_SLIGHT_UP = 1,
    TREND_STRONG_UP = 2
  };

#if !defined(ESP8266)
  static const uint8_t TREND_HISTORY_SIZE = 24;
  static const uint32_t TREND_MIN_SPAN_SEC = 3600; // require at least 1h span
  static constexpr double TREND_NO_CHANGE_REL = 0.02; // 2% change over window
  static constexpr double TREND_STRONG_REL = 0.10;    // 10% change over window
#endif

  // Persistent fields
  uint nr = 0;                    // 1..n sensor-nr, 0=deleted
  uint type = 0;                  // sensor type
  uint group = 0;                 // group assignment
  uint order = 0;                 // display order (0=unset -> sort by nr)
  uint32_t ip = 0;                // tcp-ip
  uint port = 0;                  // tcp-port or address
  uint id = 0;                    // modbus id or channel
  uint read_interval = 0;         // seconds
  uint log_interval = 0;          // min seconds between log entries (0=off: log on every change)
  uint32_t log_barrier = 0;       // creation timestamp; log output hides entries older than this (0=existing sensor -> unlimited)
  uint32_t last_native_data = 0;  // last native sensor data
  double last_data = 0.0;         // last converted sensor data
  SensorFlags_t flags = {};       // enable/log/show/data_ok etc.
  uint8_t stdlog = 0;             // also write water consumption to standard log
  int16_t factor = 1;             // factor
  int16_t divider = 1;            // divider
  int16_t offset_mv = 0;          // offset in millivolt
  int16_t offset2 = 0;            // offset unit (1/100)
  unsigned char assigned_unitid = 0;  // unitid for userdef and mqtt sensors
  // Output post-processing (upstream-compatible "Expanded Sensor" semantics):
  //   value = lin_scale * value + lin_offset   (when lin_set)
  //   value clamped to [clamp_min, clamp_max]  (when clamp_en)
  float lin_scale = 1.0f;         // linear trim factor
  float lin_offset = 0.0f;        // linear trim offset (in output units)
  uint8_t lin_set = 0;            // 1 = apply lin_scale/lin_offset
  float clamp_min = 0.0f;         // output clamp range
  float clamp_max = 0.0f;
  uint8_t clamp_en = 0;           // 1 = clamp output to [clamp_min, clamp_max]
  SensorPoint_t *pw_points = nullptr;  // piecewise linear curve (SENSOR_ANALOG_PIECEWISE), heap allocated
  uint8_t pw_n = 0;               // number of points in pw_points
  // Fault tolerance: a read that fails while the sensor holds valid data does
  // not invalidate it immediately. The read is retried after ~60 s and the
  // sensor is only flagged invalid after fail_tolerance consecutive failures
  // (0 = old behaviour: first failure invalidates). See read_all_sensors().
  uint8_t fail_tolerance = 3;     // consecutive failed reads before data_ok drops
  
  /* runtime-only fields not persisted */
  uint8_t fail_count = 0;         // consecutive failed reads so far (0 = last read ok)
  unsigned char unitid = 0;
  uint32_t repeat_read = 0;
  double repeat_data = 0.0;
  uint64_t repeat_native = 0;
  ulong last_read = 0;  // timestamp
  double last_logged_data = 0.0;
  ulong last_logged_time = 0;
  double last_stdlog_data = 0.0;
  ulong last_stdlog_time = 0;
  ulong last = 0;

#if !defined(ESP8266)
  // runtime-only trend history (not persisted)
  double trend_history[TREND_HISTORY_SIZE] = {0};
  uint32_t trend_time[TREND_HISTORY_SIZE] = {0};
  uint8_t trend_count = 0;
  uint8_t trend_head = 0;  // next write index
  int8_t trend_state = TREND_UNAVAILABLE;
#endif

  SensorBase() { setName(""); }
  explicit SensorBase(uint type) { this->type = type; setName(""); } // for derived classes compatibility
  virtual ~SensorBase() { free(_name); free(_userdef_unit); free(pw_points); }

  // Replace the piecewise points (n == 0 frees them)
  void setPoints(const SensorPoint_t *pts, uint8_t n) {
    free(pw_points);
    pw_points = nullptr;
    pw_n = 0;
    if (!pts || n == 0) return;
    if (n > SENSOR_MAX_POINTS) n = SENSOR_MAX_POINTS;
    pw_points = (SensorPoint_t*)malloc(sizeof(SensorPoint_t) * n);
    if (!pw_points) return;
    memcpy(pw_points, pts, sizeof(SensorPoint_t) * n);
    pw_n = n;
  }

  // --- name accessors (getName() never returns nullptr) ---
  const char* getName() const { return _name ? _name : ""; }
  void setName(const char* s) {
    free(_name);
    const char* v = (s && s[0]) ? s : "";
    size_t n = strlen(v);
    _name = (char*)malloc(n + 1);
    if (_name) memcpy(_name, v, n + 1);
  }

  // --- userdef unit accessors (nullptr when unset to save memory) ---
  const char* getUserdefUnit() const { return _userdef_unit ? _userdef_unit : ""; }
  bool hasUserdefUnit() const { return _userdef_unit && _userdef_unit[0]; }
  void setUserdefUnit(const char* s) { set_dyn_str(_userdef_unit, s); }

  // Replace a heap-owned C string with an exact-sized copy of src (NULL/empty ->
  // frees to nullptr). Lets sensors store JSON-loaded strings dynamically instead
  // of oversized fixed char[] buffers.
  static void set_dyn_str(char*& dst, const char* src) {
    free(dst);
    dst = nullptr;
    if (src && src[0]) {
      size_t n = strlen(src);
      dst = (char*)malloc(n + 1);
      if (dst) memcpy(dst, src, n + 1);
    }
  }

  /** Initialize sensor hardware/connection */
  virtual bool init() { return true; }
  virtual bool isGeneric() const { return false; }
  
  /** Cleanup sensor resources */
  virtual void deinit() {}

  /**
   * @brief Read sensor value and update last_data/last_native_data
   * @param time Current timestamp
   * @return HTTP_RQT_SUCCESS on success, HTTP_RQT_NOT_RECEIVED on error
   */
  virtual int read(unsigned long time) = 0;

  /**
   * @brief Set device address (for RS485/Modbus sensors)
   * @param newAddress New device address
   * @return HTTP_RQT_SUCCESS on success, HTTP_RQT_NOT_RECEIVED if not supported
   */
  virtual int setAddress(uint8_t newAddress) { (void)newAddress; return HTTP_RQT_NOT_RECEIVED; }

  /**
   * @brief Set device address by a request to a given address
   * @param fromAddress Address the request goes to: the current address of the
   *        sensor (only that sensor changes) or 253 (broadcast: every Truebner
   *        sensor on the bus takes the new address)
   * @param newAddress New device address
   * @return HTTP_RQT_SUCCESS on success, HTTP_RQT_NOT_RECEIVED if the sensor did
   *         not answer or the interface cannot address a single sensor
   */
  virtual int setAddressFrom(uint8_t fromAddress, uint8_t newAddress) {
    if (fromAddress == 253) return setAddress(newAddress);
    return HTTP_RQT_NOT_RECEIVED;
  }

  /**
   * @brief Read the address a sensor has stored
   * @param fromAddress Address the request goes to: 253 (broadcast, only one
   *        sensor may be connected) or a unit address (is a sensor there?)
   * @param address Receives the stored address (1..247)
   * @return HTTP_RQT_SUCCESS on a clean answer, HTTP_RQT_NOT_RECEIVED otherwise
   *         (no sensor, several sensors answering at once, interface without support)
   */
  virtual int findAddress(uint8_t fromAddress, uint8_t *address) {
    (void)fromAddress; (void)address;
    return HTTP_RQT_NOT_RECEIVED;
  }

  /**
   * @brief Emit JSON representation to BufferFiller (for HTTP response)
   * @param bfill Output buffer
   * @note Derived classes override to include type-specific fields
   */
  virtual void emitJson(BufferFiller& bfill) const;

  /**
   * @brief Get unit name string for this sensor
   * @return Unit string (e.g., "%", "°C", "V")
   */
  virtual const char* getUnit() const;
  
  /**
   * @brief Get unit ID for this sensor type
   * @return Unit ID (UNIT_PERCENT, UNIT_DEGREE, UNIT_VOLT, etc.)
   */
  virtual unsigned char getUnitId() const;

#if !defined(ESP8266)
  void trend_reset() {
    trend_count = 0;
    trend_head = 0;
    trend_state = TREND_UNAVAILABLE;
    memset(trend_history, 0, sizeof(trend_history));
    memset(trend_time, 0, sizeof(trend_time));
  }

  void trend_add_sample(double value, uint32_t sample_time) {
    if (!isfinite(value) || sample_time == 0) {
      trend_state = TREND_UNAVAILABLE;
      return;
    }

    // Rate-limit: ensure samples are spaced far enough apart so the
    // ring buffer can span at least TREND_MIN_SPAN_SEC when full.
    // Min interval = 3600 / 24 = 150 seconds.
    if (trend_count > 0) {
      uint8_t last_idx = (uint8_t)((trend_head + TREND_HISTORY_SIZE - 1) % TREND_HISTORY_SIZE);
      uint32_t min_interval = TREND_MIN_SPAN_SEC / TREND_HISTORY_SIZE;
      if (sample_time < trend_time[last_idx] + min_interval) {
        return;  // Too soon — skip to protect the time window
      }
    }

    trend_history[trend_head] = value;
    trend_time[trend_head] = sample_time;
    trend_head = (uint8_t)((trend_head + 1) % TREND_HISTORY_SIZE);
    if (trend_count < TREND_HISTORY_SIZE) {
      trend_count++;
    }

    if (trend_count < 3) {
      trend_state = TREND_UNAVAILABLE;
      return;
    }

    uint8_t oldest_idx = (uint8_t)((trend_head + TREND_HISTORY_SIZE - trend_count) % TREND_HISTORY_SIZE);
    uint8_t newest_idx = (uint8_t)((trend_head + TREND_HISTORY_SIZE - 1) % TREND_HISTORY_SIZE);
    uint32_t t_oldest = trend_time[oldest_idx];
    uint32_t t_newest = trend_time[newest_idx];
    if (t_newest <= t_oldest + TREND_MIN_SPAN_SEC) {
      trend_state = TREND_UNAVAILABLE;
      return;
    }

    // Linear regression slope over time window (literature: standard least-squares trend)
    double mean_t = 0.0;
    double mean_y = 0.0;
    for (uint8_t i = 0; i < trend_count; i++) {
      uint8_t idx = (uint8_t)((oldest_idx + i) % TREND_HISTORY_SIZE);
      mean_t += (double)trend_time[idx];
      mean_y += trend_history[idx];
    }
    mean_t /= (double)trend_count;
    mean_y /= (double)trend_count;

    double num = 0.0;
    double den = 0.0;
    for (uint8_t i = 0; i < trend_count; i++) {
      uint8_t idx = (uint8_t)((oldest_idx + i) % TREND_HISTORY_SIZE);
      double dt = (double)trend_time[idx] - mean_t;
      double dy = trend_history[idx] - mean_y;
      num += dt * dy;
      den += dt * dt;
    }
    if (den <= 0.0) {
      trend_state = TREND_UNAVAILABLE;
      return;
    }

    double slope = num / den; // units per second
    double window = (double)(t_newest - t_oldest);
    double change = slope * window;
    double baseline = fabs(mean_y);
    if (baseline < 1.0) baseline = 1.0;
    double rel = fabs(change) / baseline;

    if (fabs(change) < 0.02 || rel < TREND_NO_CHANGE_REL) {
      trend_state = TREND_NO_CHANGE;
    } else if (rel >= TREND_STRONG_REL) {
      trend_state = (change > 0) ? TREND_STRONG_UP : TREND_STRONG_DOWN;
    } else {
      trend_state = (change > 0) ? TREND_SLIGHT_UP : TREND_SLIGHT_DOWN;
    }
  }

  int8_t get_trend_state() const {
    return trend_state;
  }
#endif // !defined(ESP8266)

  /**
   * @brief Serialize sensor configuration to JSON object
   * @param obj JSON object to populate
   */
  virtual void toJson(ArduinoJson::JsonObject obj) const {
    if (!obj) return;
    obj[F("nr")] = nr;
    obj[F("type")] = type;
    obj[F("group")] = group;
    obj[F("order")] = order;
    obj[F("name")] = getName();
    obj[F("ip")] = ip;
    obj[F("port")] = port;
    obj[F("id")] = id;
    obj[F("ri")] = read_interval;
    obj[F("li")] = log_interval;
    obj[F("lb")] = log_barrier;
    obj[F("fac")] = factor;
    obj[F("div")] = divider;
    obj[F("offset")] = offset_mv;
    obj[F("offset2")] = offset2;
    obj[F("unit")] = getUnit();  // Use virtual method to get correct unit label
    obj[F("unitid")] = getUnitId();  // Use virtual method for consistency
    obj[F("enable")] = (uint)flags.enable;
    obj[F("log")] = (uint)flags.log;
    obj[F("stdlog")] = (uint)stdlog;
    obj[F("show")] = (uint)flags.show;
    obj[F("ftol")] = fail_tolerance;
    if (lin_set) {
      obj[F("lset")] = 1;
      obj[F("lscale")] = lin_scale;
      obj[F("loffset")] = lin_offset;
    }
    if (clamp_en) {
      obj[F("clamp")] = 1;
      obj[F("cmin")] = clamp_min;
      obj[F("cmax")] = clamp_max;
    }
    if (pw_n && pw_points) {
      ArduinoJson::JsonArray arr = obj[F("points")].to<ArduinoJson::JsonArray>();
      for (uint8_t i = 0; i < pw_n; i++) {
        ArduinoJson::JsonArray pt = arr.add<ArduinoJson::JsonArray>();
        pt.add(pw_points[i].x);
        pt.add(pw_points[i].y);
      }
    }

    // runtime fields
    obj[F("data_ok")] = (uint)flags.data_ok;
    obj[F("fails")] = fail_count;
    obj[F("last")] = last;
    obj[F("nativedata")] = last_native_data;
    obj[F("data")] = last_data;
#if !defined(ESP8266)
    obj[F("trend")] = trend_state;
#endif
  }

  /**
   * @brief Load sensor configuration from JSON object
   * @param obj JSON object with configuration data
   */
  virtual void fromJson(ArduinoJson::JsonVariantConst obj) {
    if (obj.containsKey(F("nr"))) nr = obj[F("nr")];
    if (obj.containsKey(F("type"))) type = obj[F("type")];
    if (obj.containsKey(F("group"))) group = obj[F("group")];
    if (obj.containsKey(F("order"))) order = obj[F("order")];
    if (obj.containsKey(F("name"))) {
      setName(obj[F("name")].as<const char*>());
    }
    if (obj.containsKey(F("ip"))) ip = obj[F("ip")];
    if (obj.containsKey(F("port"))) port = obj[F("port")];
    if (obj.containsKey(F("id"))) id = obj[F("id")];
    if (obj.containsKey(F("ri"))) read_interval = obj[F("ri")];
    if (obj.containsKey(F("li"))) log_interval = obj[F("li")];
    if (obj.containsKey(F("lb"))) log_barrier = obj[F("lb")];
    if (obj.containsKey(F("fac"))) factor = obj[F("fac")];
    else if (obj.containsKey(F("factor"))) factor = obj[F("factor")];
    if (obj.containsKey(F("div"))) divider = obj[F("div")];
    else if (obj.containsKey(F("divider"))) divider = obj[F("divider")];
    if (obj.containsKey(F("offset"))) offset_mv = obj[F("offset")];
    if (obj.containsKey(F("offset2"))) offset2 = obj[F("offset2")];
    if (obj.containsKey(F("unit"))) {
      setUserdefUnit(obj[F("unit")].as<const char*>());
    }
    if (obj.containsKey(F("unitid"))) assigned_unitid = obj[F("unitid")];
    if (obj.containsKey(F("enable"))) flags.enable = obj[F("enable")];
    if (obj.containsKey(F("log"))) flags.log = obj[F("log")];
    if (obj.containsKey(F("stdlog"))) stdlog = obj[F("stdlog")];
    if (obj.containsKey(F("show"))) flags.show = obj[F("show")];
    if (obj.containsKey(F("ftol"))) {
      int t = obj[F("ftol")].as<int>();
      fail_tolerance = (t < 0) ? 0 : (t > 20 ? 20 : t);
    }
    if (obj.containsKey(F("lset"))) lin_set = obj[F("lset")].as<int>() ? 1 : 0;
    if (obj.containsKey(F("lscale"))) lin_scale = obj[F("lscale")].as<float>();
    if (obj.containsKey(F("loffset"))) lin_offset = obj[F("loffset")].as<float>();
    if (obj.containsKey(F("clamp"))) clamp_en = obj[F("clamp")].as<int>() ? 1 : 0;
    if (obj.containsKey(F("cmin"))) clamp_min = obj[F("cmin")].as<float>();
    if (obj.containsKey(F("cmax"))) clamp_max = obj[F("cmax")].as<float>();
    if (obj.containsKey(F("points"))) {
      SensorPoint_t pts[SENSOR_MAX_POINTS];
      uint8_t n = 0;
      ArduinoJson::JsonArrayConst arr = obj[F("points")].as<ArduinoJson::JsonArrayConst>();
      for (ArduinoJson::JsonVariantConst v : arr) {
        if (n >= SENSOR_MAX_POINTS) break;
        ArduinoJson::JsonArrayConst pt = v.as<ArduinoJson::JsonArrayConst>();
        if (pt.size() < 2) continue;
        pts[n].x = pt[0].as<float>();
        pts[n].y = pt[1].as<float>();
        n++;
      }
      setPoints(pts, n);
    }

    if (obj.containsKey(F("data_ok"))) flags.data_ok = obj[F("data_ok")];
    if (obj.containsKey(F("last"))) last = obj[F("last")];
    if (obj.containsKey(F("nativedata"))) last_native_data = obj[F("nativedata")];
    if (obj.containsKey(F("data"))) last_data = obj[F("data")];
  }

protected:
  char* _name = nullptr;          // sensor name — dynamic; access via getName()/setName()
  char* _userdef_unit = nullptr;  // custom unit — nullptr when unset; access via getUserdefUnit()
};

// Generic sensor for types without specific behaviour.
// Used as a fallback when a sensor type is not compiled into the current
// firmware variant (e.g. a ZigBee sensor saved on a Matter build).
//
// The full raw JSON is captured at load-time by sensor_load() via setRawJson()
// and replayed at save-time by sensor_save(), so all variant-specific fields
// (e.g. ZigBee device_ieee, cluster_id, endpoint) survive a firmware-switch
// roundtrip without any data loss.
//
// All ArduinoJson serialization/deserialization is kept in sensors.cpp (where
// the ArduinoJson namespace is fully in scope) rather than here, to avoid
// template-disambiguation and namespace-qualification issues in a shared header.
class GenericSensor : public SensorBase {
public:
  // Raw JSON snapshot stored by sensor_load() — preserves variant-specific
  // fields across firmware switches.  Heap-allocated so it works on both
  // ESP32 (Arduino) and Linux (OSPI) without string-type dependencies.
  char* _raw_json = nullptr;

  explicit GenericSensor(uint type) : SensorBase(type), _raw_json(nullptr) {}
  virtual ~GenericSensor() {
    if (_raw_json) { free(_raw_json); _raw_json = nullptr; }
  }

  // Called from sensors.cpp to store the serialised JSON for later replay on save.
  void setRawJson(const char* json, size_t len) {
    if (_raw_json) { free(_raw_json); _raw_json = nullptr; }
    _raw_json = (char*)malloc(len + 1);
    if (_raw_json) { memcpy(_raw_json, json, len); _raw_json[len] = '\0'; }
  }

  virtual bool isGeneric() const override { return true; }
  virtual int read(unsigned long /*time*/) override { return HTTP_RQT_NOT_RECEIVED; }
};

#endif // _SENSOR_HPP
