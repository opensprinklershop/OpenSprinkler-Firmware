/* OpenSprinkler Unified (AVR/RPI/BBB/LINUX) Firmware
 * Copyright (C) 2015 by Ray Wang (ray@opensprinkler.com)
 * Analog Sensor API by Stefan Schmaltz (info@opensprinklershop.de)
 *
 * Utility functions
 * Sep 2022 @ OpenSprinklerShop
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see
 * <http://www.gnu.org/licenses/>.
 */

#include "sensors.h"
#include "SensorBase.hpp"
#include "sensors_util.h"
#include "sensor_compat.h"
#include "loop_prof.h"
#include "main.h"
#include "TimeLib.h"
#include <new>
#include <stdlib.h>
#if defined(ESP32)
#include <esp_heap_caps.h>
#endif

#include "OpenSprinkler.h"
#if defined(ESP8266) || defined(ESP32)
#include "Wire.h"
#if defined(ESP32)
#include <WiFi.h>
#endif
#elif defined(OSPI)
#include <stdio.h>
#include <iostream>
#include <fstream>
#include <modbus/modbus.h>
#include <modbus/modbus-rtu.h>
#include <errno.h>
#include <sys/statvfs.h>
#else
#include <stdio.h>
#include <iostream>
#include <fstream>
#endif
#include "defines.h"
#include "opensprinkler_server.h"
#include "program.h"
#include "SensorBase.hpp"
#if defined(ESP8266) || defined(ESP32) || defined(OSPI)
  #include "sensor_mqtt.h"
#endif

#if defined(ESP32C5)
  #include "ieee802154_config.h"
  #if defined(OS_ENABLE_ZIGBEE)
    #include "sensor_zigbee.h"
  #endif
#endif

#if defined(ESP32)
  #include "sensor_ble.h"
#endif

#if defined(OSPI)
  #include "sensor_ospi_ble.h"
#endif

#if defined(ESP8266) || defined(ESP32) || defined(OSPI)
  #include "sensor_fyta.h"
#if defined(ESP32) || defined(OSPI)
  #include "sensor_gardena.h"
#endif
#endif

#include "sensor_group.h"
#include "sensor_substrate.h"
#if defined(ESP8266) || defined(ESP32)
  #include "sensor_rs485_i2c.h"
  #include "sensor_truebner_rs485.h"
#endif

#if defined(ESP8266) || defined(ESP32) || defined(OSPI)
  #include "sensor_modbus_rtu.h"
#endif

#if defined(ESP8266) || defined(ESP32)
  #include "sensor_asb.h"
#endif

#if defined(ESP8266) || defined(ESP32) || defined(OSPI)
  #include "sensor_remote.h"
  #include "sensor_remote_json.h"
#endif

#include "sensor_internal.h"
#if defined(ESP8266) || defined(ESP32) || defined(OSPI)
  #include "sensor_weather.h"
#endif

#if defined(OSPI)
  #include "sensor_usbrs485.h"
#endif
#include "utils.h"
#include "weather.h"
#include "osinfluxdb.h"
#include "notifier.h"

#include <map>
#ifdef ADS1115
#include "sensor_ospi_ads1115.h"
#endif
#ifdef PCF8591
#include "sensor_ospi_pcf8591.h"
#endif
#ifdef ESP32
#include <fstream>
#endif

#ifdef ESP32
#include "esp_ieee802154.h"
#endif


unsigned char findKeyVal(const char *str, char *strbuf, uint16_t maxlen, const char *key,
                bool key_in_pgm = false, uint8_t *keyfound = NULL);

// All sensors (map nr -> SensorBase*)
// NOTE: std::map cannot use EXT_RAM_BSS_ATTR - has internal tree pointers that need constructor
static std::map<uint, SensorBase*> sensorsMap;
static time_t last_save_time = 0;
// Debounced config persistence: sensor_request_save() marks the config dirty and
// (re)arms a short deadline; sensor_flush_pending() (called every main loop from
// read_all_sensors) writes exactly once after the last request. This coalesces a
// restore's many delete/define writes into one save that reliably reaches flash
// before a reboot — no explicit client-side commit needed.
static bool sensor_save_pending = false;
static unsigned long sensor_save_pending_deadline = 0;
static const unsigned long SENSOR_SAVE_DEBOUNCE_MS = 1500;
static boolean apiInit = false;
static SensorBase * current_sensor = NULL;
// NOTE: std::map::iterator cannot use EXT_RAM_BSS_ATTR - has internal pointers
static std::map<uint, SensorBase*>::iterator current_sensor_it;

// Factory forward declaration
SensorBase* sensor_make_obj(uint type, boolean ip_based);

// Boards:
static uint16_t asb_detected_boards = 0;  // bit 1=0x48+0x49 bit 2=0x4A+0x4B usw

// Program sensor data (HashMap for efficient lookup by nr)
// NOTE: std::map cannot use EXT_RAM_BSS_ATTR - has internal tree pointers
static std::map<uint, ProgSensorAdjust*> progSensorAdjustsMap;

// Monitor data (HashMap for efficient lookup by nr)
// NOTE: std::map cannot use EXT_RAM_BSS_ATTR - has internal tree pointers
static std::map<uint, Monitor*> monitorsMap;

static const unsigned char MAX_SENSOR_UNITNAMES = 18;
const char *sensor_unitNames[]{
  "",  "%", "°C", "°F", "V", "%", "in", "mm", "mph", "kmh", "%", "DK", "LM", "LX", "L", "gal", "L Verbrauch", "gal Verbrauch"
  //0   1     2     3    4    5    6     7      8      9     10,  11,   12,   13,  14,  15,    16,            17
    //   0=Nothing
    //   1=Soil moisture
    //   2=degree celsius temperature
    //   3=degree fahrenheit temperature
    //   4=Volt V
    //   5=Humidity %
    //   6=Rain inch
    //   7=Rain mm
    //   8=Wind mph
    //   9=Wind kmh
    //  10=Level %
    //  11=DK (Permitivität)
    //  12=LM (Lumen)
    //  13=LX (LUX)
    //  14=L  (Liter, absolute meter counter)
    //  15=gal (Gallon, absolute meter counter)
    //  16=L Verbrauch (relative consumption)
    //  17=gal Verbrauch (relative consumption)
};
uint8_t logFileSwitch[3] = {0, 0, 0};  // 0=use smaller File, 1=LOG1, 2=LOG2

extern volatile ulong flow_count;
extern bool flow_count_restored;      // main.cpp: counter continued from the on-flash checkpoint
extern void flow_count_persist();     // main.cpp: write the checkpoint

static bool sensor_unit_is_water_absolute(uint8_t unitid) {
  return unitid == UNIT_LITER || unitid == UNIT_GALLON;
}

static bool sensor_unit_is_water_consumption(uint8_t unitid) {
  return unitid == UNIT_LITER_CONSUMPTION || unitid == UNIT_GALLON_CONSUMPTION;
}

static bool sensor_unit_is_water_volume(uint8_t unitid) {
  return sensor_unit_is_water_absolute(unitid) || sensor_unit_is_water_consumption(unitid);
}

static uint8_t sensor_consumption_unit_for(uint8_t unitid) {
  if (unitid == UNIT_GALLON || unitid == UNIT_GALLON_CONSUMPTION) return UNIT_GALLON_CONSUMPTION;
  return UNIT_LITER_CONSUMPTION;
}

static double flow_pulse_volume() {
  return (double)os.get_flow_volume_per_pulse();
}

class FlowPulseSensor : public SensorBase {
public:
  explicit FlowPulseSensor(uint type) : SensorBase(type) {}

  virtual int read(unsigned long time) override {
    (void)time;
    uint32_t current_count = (uint32_t)flow_count;
    if (last == 0 && last_read == 0) {
      // Brand-new sensor: start counting from now.
      last_native_data = current_count;
      last_data = 0;
      flags.data_ok = 1;
      return HTTP_RQT_SUCCESS;
    }
    // flow_count restarts at 0 on a boot without checkpoint (main.cpp
    // flow_count_restore). Detect that from the timestamps instead of comparing
    // counters: after a daily power cycle the new count can exceed the old
    // baseline (a day with more water than the day before), and
    // "current < baseline" alone would then subtract a stale baseline. Pulses
    // between the previous read and the reboot are lost, but the interval no
    // longer reports 0 or a truncated value. When the counter was restored from
    // the checkpoint (written at every cycle end and after every read of this
    // sensor) it is continuous with the stored baseline and only the pulses after
    // the last checkpoint are missing, so the baseline must be kept
    // (ticket 8V1-8LT-M81W: nightly timer switch cut the power between the
    // 01:06 reading and the morning, the night run was missing every day).
    if (current_count < last_native_data ||
        (!flow_count_restored && last > 0 && os.powerup_lasttime > last)) {
      last_native_data = 0;
    }

    uint32_t delta = current_count - last_native_data;
    last_native_data = current_count;
    last_data = (double)delta * flow_pulse_volume();
    flags.data_ok = 1;
    return HTTP_RQT_SUCCESS;
  }

  virtual unsigned char getUnitId() const override {
    if (assigned_unitid == UNIT_GALLON_CONSUMPTION || assigned_unitid == UNIT_GALLON) return UNIT_GALLON_CONSUMPTION;
    return UNIT_LITER_CONSUMPTION;
  }
};

static void sensor_standard_waterlog_add(SensorBase *sensor, ulong time) {
  if (!sensor || !sensor->stdlog || !sensor->flags.data_ok) return;

  uint8_t unitid = getSensorUnitId(sensor);
  if (!sensor_unit_is_water_volume(unitid)) return;

  double volume = sensor->last_data;
  uint8_t log_unitid = sensor_consumption_unit_for(unitid);

  if (sensor_unit_is_water_absolute(unitid)) {
    if (sensor->last_stdlog_time == 0) {
      sensor->last_stdlog_data = sensor->last_data;
      sensor->last_stdlog_time = time;
      return;
    }
    volume = sensor->last_data - sensor->last_stdlog_data;
    sensor->last_stdlog_data = sensor->last_data;
  }

  ulong duration = sensor->last_stdlog_time > 0 && time > sensor->last_stdlog_time ? time - sensor->last_stdlog_time : sensor->read_interval;
  sensor->last_stdlog_time = time;
  if (volume <= 0) return;
  write_flow_log(volume, log_unitid, duration, time);
}



uint16_t CRC16(unsigned char buf[], int len) {
  uint16_t crc = 0xFFFF;

  for (int pos = 0; pos < len; pos++) {
    crc ^= (uint16_t)buf[pos];      // XOR byte into least sig. byte of crc
    for (int i = 8; i != 0; i--) {  // Loop over each bit
      if ((crc & 0x0001) != 0) {    // If the LSB is set
        crc >>= 1;                  // Shift right and XOR 0xA001
        crc ^= 0xA001;
      } else        // Else LSB is not set
        crc >>= 1;  // Just shift right
    }
  }
  // Note, this number has low and high bytes swapped, so use it accordingly (or
  // swap bytes)
  return crc;
}  // End: CRC16

// ADS1115 Schreib/Rücklese-Test auf dem Lo_thresh-Register (0x02).
// Lo_thresh ist ein reines 16-bit R/W-Register ohne Hardware-Seiteneffekte.
// Gibt true zurück, wenn der Wert korrekt zurückgelesen wird.
#if defined(ESP8266) || defined(ESP32)
static bool ads1115_scratch_test(int addr) {
  const uint16_t TEST_VAL = 0x5A5A;
  Wire.beginTransmission(addr);
  Wire.write(0x02);  // ADS1115 Lo_thresh-Register
  Wire.write((uint8_t)(TEST_VAL >> 8));
  Wire.write((uint8_t)(TEST_VAL & 0xFF));
  if (Wire.endTransmission() != 0) return false;

#if defined(ESP8266)
  // Software I2C on ESP8266 can need a short settle time before the register
  // pointer can be read back reliably from ADS1115-based boards.
  delay(3);
#endif

  Wire.beginTransmission(addr);
  Wire.write(0x02);
  Wire.endTransmission(false);

#if defined(ESP8266)
  delay(1);
#endif

  Wire.requestFrom(addr, 2);
  if (Wire.available() < 2) return false;
  uint16_t val = ((uint16_t)Wire.read() << 8) | Wire.read();
  return (val == TEST_VAL);
}

// SC16IS752 Scratch-Test über das SPR-Register (0x07) mit dem SC16IS752-typischen
// Befehlsbyte-Format (reg << 3). Wird als Negativ-Test genutzt: Schlägt er fehl,
// ist kein SC16IS752 auf der Adresse – was für einen ADS1115 spricht.
#if defined(ESP32)
static bool sc16is752_scratch_test_at(int addr) {
  const uint8_t TEST_VAL = 0xA5;
  Wire.beginTransmission(addr);
  Wire.write((0x07 << 3) | 0x00);  // SPR, Schreibzugriff
  Wire.write(TEST_VAL);
  if (Wire.endTransmission() != 0) return false;

  Wire.beginTransmission(addr);
  Wire.write((0x07 << 3) | 0x80);  // SPR, Lesezugriff
  Wire.endTransmission(false);
  Wire.requestFrom(addr, 1);
  if (!Wire.available()) return false;
  return (Wire.read() == TEST_VAL);
}
#endif

// Prüft, ob auf addr ein ADS1115 sitzt:
// Primär: positiver ADS1115-Scratch-Test.
// Fallback: negativer SC16IS752-Scratch-Test (kein SC16IS752 → kein Fehlalarm).
static bool is_ads1115(int addr) {
  if (ads1115_scratch_test(addr)) return true;
#if defined(ESP8266)
  // On ESP8266, the negative SC16 scratch probe can alias on some ADS1115 clones.
  // Fall back to simple ACK detection to avoid false negatives.
  return detect_i2c(addr);
#else
  return !sc16is752_scratch_test_at(addr);
#endif
}

#if defined(ESP8266)
static void reset_asb_i2c_bus() {
  Wire.begin(SDA, SCL);
  Wire.setClock(100000);
  delay(10);
}

static bool detect_asb_pair(int addr_a, int addr_b) {
  for (uint8_t attempt = 0; attempt < 3; ++attempt) {
    if (attempt > 0) {
      reset_asb_i2c_bus();
      delay(5 * attempt);
    }

    if (detect_i2c(addr_a) && is_ads1115(addr_a) &&
        detect_i2c(addr_b) && is_ads1115(addr_b)) {
      return true;
    }
  }

  return false;
}
#else
static bool detect_asb_pair(int addr_a, int addr_b) {
  return detect_i2c(addr_a) && is_ads1115(addr_a) &&
         detect_i2c(addr_b) && is_ads1115(addr_b);
}
#endif
#endif  // defined(ESP8266) || defined(ESP32)

/**
 * @brief detect connected boards
 *
 */
void detect_asb_board() {
  // detect analog sensor board, 0x48+0x49=Board1, 0x4A+0x4B=Board2
#if defined(ESP8266) || defined(ESP32)
  asb_detected_boards &= ~(ASB_BOARD1 | ASB_BOARD2);

#if defined(ESP8266)
  reset_asb_i2c_bus();
#endif

  if (detect_asb_pair(ASB_BOARD_ADDR1a, ASB_BOARD_ADDR1b))
    asb_detected_boards |= ASB_BOARD1;
  if (detect_asb_pair(ASB_BOARD_ADDR2a, ASB_BOARD_ADDR2b))
    asb_detected_boards |= ASB_BOARD2;

  sensor_truebner_rs485_init();
  sensor_rs485_i2c_init();
#endif

// Old, pre OSPi 1.43 analog inputs:
#if defined(PCF8591)
  asb_detected_boards |= OSPI_PCF8591;
#endif

// New OSPi 1.6 analog inputs:
#if defined(ADS1115)
  asb_detected_boards |= OSPI_ADS1115;
#endif
  // DEBUG_PRINT(F("ASB DETECT="));
  // DEBUG_PRINTLN(asb_detected_boards);

  for (int log = 0; log <= 2; log++) {
    checkLogSwitch(log);
/*#if defined(ENABLE_DEBUG)
    // DEBUG_PRINT(F("log="));
    // DEBUG_PRINTLN(log);
    const char *f1 = getlogfile(log);
    // DEBUG_PRINT(F("logfile1="));
    // DEBUG_PRINTLN(f1);
    // DEBUG_PRINT(F("size1="));
    // DEBUG_PRINTLN(file_size(f1));
    const char *f2 = getlogfile2(log);
    // DEBUG_PRINT(F("logfile2="));
    // DEBUG_PRINTLN(f2);
    // DEBUG_PRINT(F("size2="));
    // DEBUG_PRINTLN(file_size(f2));
#endif*/
  }
}

uint16_t get_asb_detected_boards() { return asb_detected_boards; }
void add_asb_detected_boards(uint16_t board) { asb_detected_boards |= board; }

boolean sensor_type_supported(int type) {

  if ((type >= ASB_SENSORS_START && type <= ASB_SENSORS_END) &&
    ((asb_detected_boards & ASB_BOARD1) != 0 || (asb_detected_boards & ASB_BOARD2) != 0))
      return true;

  if ((type >= OSPI_SENSORS_START && type <= OSPI_SENSORS_END) &&
    ((asb_detected_boards & OSPI_PCF8591) != 0 || (asb_detected_boards & OSPI_ADS1115) != 0))
      return true;

  // Internal temperature sensor: available on OSPI (Linux) and ESP32 (built-in temp sensor)
#if defined(OSPI) || defined(ESP32)
  if (type == SENSOR_INTERNAL_TEMP)
      return true;
#endif
  // Onboard digital inputs SN1/SN2 exist on every controller
  if (type == SENSOR_ONBOARD_DIGITAL)
      return true;

  // ZigBee sensors require Ethernet (WiFi shares the 2.4GHz radio)
#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
  if (type == SENSOR_ZIGBEE && !useEth)
      return false;
#endif

  if (type >= INDEPENDENT_SENSORS_START)
      return true;

  if (type >= RS485_SENSORS_START && type <= RS485_SENSORS_END) //Always available because of modbus_rtu IP
      return true;
  return false;
}
/*
 * init sensor api and load data
 */
void sensor_api_init(boolean detect_boards) {
  // DEBUG_PRINTLN(F("[SENSOR_API] sensor_api_init() started"));
  apiInit = true;
  if (detect_boards) {
    // DEBUG_PRINTLN(F("[SENSOR_API] Detecting ASB boards..."));
    detect_asb_board();
  }
  // DEBUG_PRINTLN(F("[SENSOR_API] Loading sensors..."));
  sensor_load();
  // DEBUG_PRINTLN(F("[SENSOR_API] Loading prog_adjust..."));
  prog_adjust_load();
  // DEBUG_PRINTLN(F("[SENSOR_API] Loading monitors..."));
  monitor_load();

#if defined(OSPI)
  //Read rs485 file. Details see below
  std::ifstream file;
  file.open("rs485", std::ifstream::in);
  if (!file.fail()) {
    std::string tty;
    int idx = 0;
    int n = 0;
    // DEBUG_PRINTLN(F("Opening USB RS485 Adapters:"));
    while (std::getline(file, tty)) {
      modbus_t * ctx;
      if (tty.find(".") != std::string::npos || tty.find(":") != std::string::npos) {
        if (tty.find(":") != std::string::npos) {
          // IP:port
          std::string host = tty.substr(0, tty.find(":"));
          std::string port = tty.substr(tty.find(':') + 1);
          ctx = modbus_new_tcp(host.c_str(), atoi(port.c_str()));
        } else {
          // IP only
          ctx = modbus_new_tcp(tty.c_str(), 502);
        }
      }
      else
        ctx = modbus_new_rtu(tty.c_str(), 9600, 'E', 8, 1);

      if (ctx == NULL) {
        DEBUG_PRINT(F("Unable to create libmodbus context for: "));
        DEBUG_PRINTLN(tty.c_str());
        continue;
      }
      // DEBUG_PRINT(idx);
      // DEBUG_PRINT(F(": "));
      // DEBUG_PRINTLN(tty.c_str());

      //unavailable on Raspi? modbus_enable_quirks(ctx, MODBUS_QUIRK_MAX_SLAVE);
      modbus_rtu_set_serial_mode(ctx, MODBUS_RTU_RS485);
      modbus_rtu_set_rts(ctx, MODBUS_RTU_RTS_NONE); // we use auto RTS function by the HAT
      modbus_set_response_timeout(ctx, 1, 500000); // 1.5s
      if (modbus_connect(ctx) == -1) {
        DEBUG_PRINT(F("Connection failed: "));
        DEBUG_PRINTLN(modbus_strerror(errno));        
        modbus_free(ctx);
      } else {
        n++;
        modbusDevs[idx] = ctx;
        asb_detected_boards |= OSPI_USB_RS485;
        #ifdef ENABLE_DEBUG
        modbus_set_debug(ctx, TRUE);
        // DEBUG_PRINTLN(F("DEBUG ENABLED"));
        #endif
      }
      idx++;
      if (idx >= MAX_RS485_DEVICES)
        break;
    }
    // DEBUG_PRINT(F("Found "));
    // DEBUG_PRINT(n);
    // DEBUG_PRINTLN(F(" RS485 Adapters"));
  }
#endif
  // DEBUG_PRINTLN(F("[SENSOR_API] sensor_api_init() completed"));
}

bool is_api_init() {
  return apiInit;
}

static bool apiConnected = false;

bool is_sensor_api_connected() {
  return apiConnected;
}

static bool radioEarlyInitDone = false;

bool is_radio_early_init_done() {
  return radioEarlyInitDone;
}

void sensor_radio_early_init() {
  if (radioEarlyInitDone) return;

#if defined(ESP32C5)
  // Only for non-Matter modes: init BLE + Zigbee immediately at boot
  if (ieee802154_is_matter()) {
    // DEBUG_PRINTLN(F("[RADIO] Matter mode — skipping early radio init (Matter manages BLE)"));
    return;
  }
#endif

  // DEBUG_PRINTLN(F("[RADIO] Early radio init: BLE + Zigbee"));

#if defined(ESP32) && defined(OS_ENABLE_BLE)
  DEBUG_PRINTLN(F("[RADIO] Initializing BLE..."));
  if (sensor_ble_init()) {
    DEBUG_PRINTLN(F("[RADIO] BLE initialized successfully"));
  } else {
    DEBUG_PRINTLN(F("[RADIO] BLE init failed"));
  }
#endif

#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
  if (ieee802154_is_zigbee()) {
    // DEBUG_PRINTF("[RADIO] Starting Zigbee (%s mode)...\n",
                 // ieee802154_is_zigbee_gw() ? "gateway" : "client");
    sensor_zigbee_start();
  }
#endif

// Initialise dynamic coexistence manager (replaces static PTI config).
  // This MUST run AFTER Zigbee.begin() because ieee802154_mac_init()
  // inside esp_zb_start() resets all PTI values to defaults.
  

  // Apply actual Ethernet state AFTER coex_init() so the correct strategy
  // (ZIGBEE_HIGH) is used in Ethernet mode.  coex_init() no longer resets
  // s_ethernet, so this call is authoritative for the current boot session.
#if defined(ESP32C5)
  
#endif

  radioEarlyInitDone = true;
  // Also mark apiConnected so Zigbee ensure_started() is unblocked
  apiConnected = true;
  // DEBUG_PRINTLN(F("[RADIO] Early radio init complete"));
}

void sensor_api_connect() {
  #if defined(ESP8266) || defined(ESP32)
  // Allow sensor_api_connect in both WiFi STA and Ethernet mode
  #if defined(ESP32C5)
  // ESP32-C5: Ethernet mode has WiFi.getMode()==WIFI_MODE_NULL
  wifi_mode_t wmode = WiFi.getMode();
  if (wmode != WIFI_MODE_STA && wmode != WIFI_MODE_NULL) {
    // DEBUG_PRINTF("[SENSOR_API] sensor_api_connect skipped (wifi_mode=%d, not STA/ETH)\n", wmode);
    return;
  }
  #else
  if (os.get_wifi_mode() != WIFI_MODE_STA) {
    // DEBUG_PRINTLN(F("[SENSOR_API] sensor_api_connect skipped (not STA mode)"));
    return;
  }
  #endif
  #endif

  if (!os.network_connected()) {
    DEBUG_PRINTLN(F("[SENSOR_API] sensor_api_connect skipped (network not connected)"));
    return;
  }

  #if defined(ESP8266) || defined(ESP32) || defined(OSPI)
  // DEBUG_PRINTLN(F("[SENSOR_API] Initializing MQTT..."));
  sensor_mqtt_init();
  // DEBUG_PRINTLN(F("[SENSOR_API] Checking FYTA options..."));
  fyta_check_opts();
  #if defined(ESP32)
  gardena_check_opts();
  #endif
  #endif

  // BLE + Zigbee: handled by sensor_radio_early_init() at boot (non-Matter)
  // or lazily here for Matter mode.
  if (!radioEarlyInitDone) {
    sensor_radio_early_init();
  }

  apiConnected = true;
}
// sensor_api_connect() initializes all network-dependent sensor subsystems
// (MQTT, FYTA, Gardena, Zigbee, BLE) once the device is connected in WiFi STA mode
// and the required delay after Matter init has elapsed.

/**
 * @brief Sensor maintenance loop
 * @note Calls subsystem-specific loop functions (BLE, Zigbee auto-stop timers, etc.)
 */
void sensor_api_loop() {
#if defined(ESP32C5)
  // Dynamic coexistence: periodically re-evaluate radio priorities
  
#endif

#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
  if (ieee802154_is_zigbee() && sensor_zigbee_is_active()) {
    LOOP_PROF_MARK(LPS_SENSAPI);
    sensor_zigbee_loop();
    LOOP_PROF_MARK(LPS_ZIGBEE);
  }
#endif

#if defined(ESP32) && defined(OS_ENABLE_BLE)
  if (sensor_ble_is_active()) {
    LOOP_PROF_MARK(LPS_SENSAPI);
    sensor_ble_loop();
    LOOP_PROF_MARK(LPS_BLE);
  }
#endif
}

void sensor_save_all() {
  sensor_save();
  prog_adjust_save();
  monitor_save();
#if defined(OSPI)
  for (int i = 0; i < MAX_RS485_DEVICES; i++) {
    if (modbusDevs[i]) {
      modbus_close(modbusDevs[i]);
      modbus_free(modbusDevs[i]);
    }
    modbusDevs[i] = NULL;
  }
#endif
}

/**
 * @brief Unload sensorapi from memory, free everything. Be sure that you have save all before
 * 
 */
void sensor_api_free() {
  // DEBUG_PRINTLN(F("sensor_api_free1"));
  apiInit = false;
  current_sensor = NULL;
  os.mqtt.setCallback(2, NULL);

  for (auto &kv : progSensorAdjustsMap) {
    delete kv.second;
  }
  progSensorAdjustsMap.clear();

  // DEBUG_PRINTLN(F("sensor_api_free2"));

  // DEBUG_PRINTLN(F("sensor_api_free3"));

  for (auto &kv : monitorsMap) {
    delete kv.second;
  }
  monitorsMap.clear();

  // DEBUG_PRINTLN(F("sensor_api_free4"));

  for (auto &kv : sensorsMap) {
    delete kv.second;
  }
  sensorsMap.clear();

  #if defined(ESP8266) || defined(ESP32)
  sensor_truebner_rs485_free();
  #endif
  #if defined(ESP8266) || defined(ESP32) || defined(OSPI)
  sensor_modbus_rtu_free();
  #endif
  // DEBUG_PRINTLN(F("sensor_api_free5"));
}

/*
 * get list of all configured sensors
 */
// returns first sensor (deprecated - prefer sensor_map access)
SensorBase *getSensors() {
  if (sensorsMap.empty()) return NULL;
  return sensorsMap.begin()->second;
}

// Helper functions for iterating through sensors
SensorIterator sensors_iterate_begin() {
  return sensorsMap.begin();
}

SensorBase* sensors_iterate_next(SensorIterator& it) {
  if (it != sensorsMap.end()) {
    SensorBase *sensor = it->second;
    ++it;
    return sensor;
  }
  return NULL;
}

// Helper functions for iterating through program adjustments
ProgAdjustIterator prog_adjust_iterate_begin() {
  return progSensorAdjustsMap.begin();
}

ProgSensorAdjust* prog_adjust_iterate_next(ProgAdjustIterator& it) {
  if (it != progSensorAdjustsMap.end()) {
    ProgSensorAdjust *pa = it->second;
    ++it;
    return pa;
  }
  return NULL;
}

// Helper functions for iterating through monitors
MonitorIterator monitor_iterate_begin() {
  return monitorsMap.begin();
}

Monitor* monitor_iterate_next(MonitorIterator& it) {
  if (it != monitorsMap.end()) {
    Monitor *mon = it->second;
    ++it;
    return mon;
  }
  return NULL;
}

/**
 * @brief delete a sensor
 *
 * @param nr
 */
int sensor_delete(uint nr, bool save_now) {
  // Thread-safety note: sensorsMap is only ever touched from the main loop
  // (HTTP/MCP handlers, sensor_ble_loop(), the Zigbee report queue drain).
  // The radio stacks (NimBLE task, Zigbee task) never dereference SensorBase
  // objects directly; they queue reports that are consumed here. Keep it that
  // way - do NOT call sensor_by_nr()/sensors_iterate_*() from a radio callback,
  // or this delete would need a lock.
  auto it = sensorsMap.find(nr);
  if (it == sensorsMap.end()) return HTTP_RQT_NOT_RECEIVED;
  // Do not create a new driver object here; just remove the sensor
  delete it->second;
  sensorsMap.erase(it);
  // NOTE: we deliberately do NOT scan/clear this sensor's historical log
  // entries here. The sensor log is a large rotating store (can hold hundreds
  // of thousands of entries); clearing a single sensor's entries is an O(N)
  // flash rewrite that, on the W5500-shared SPI bus, blocks the main loop for
  // minutes and made the /sc delete request appear to "do nothing". Stale
  // entries for this nr age out naturally as the ring log rotates; a re-created
  // sensor re-using the same nr simply sees them until then.
  if (save_now) sensor_save();
  return HTTP_RQT_SUCCESS;
}

/** Trigger Zigbee re-configuration after a sensor is created or updated. */
static inline void sensor_notify_zigbee(SensorBase *s) {
#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
  if (s && s->type == SENSOR_ZIGBEE) {
    sensor_zigbee_request_configure_reporting(s->nr);
    sensor_zigbee_request_dp_query(s->nr);
    sensor_zigbee_request_active_read(s->nr);
  }
#else
  (void)s;
#endif
}

/**
 * @brief define or insert a sensor from JSON configuration
 *
 * @param json JsonDocument containing sensor configuration
 * @param save if true, save to file after update (default: false)
 */
int sensor_define(ArduinoJson::JsonVariantConst json, bool save) {
  if (!json.containsKey("nr")) {
    return HTTP_RQT_NOT_RECEIVED;
  }
  
  uint nr = json["nr"];
  if (nr == 0) return HTTP_RQT_NOT_RECEIVED;
  
  // DEBUG_PRINTLN(F("sensor_define"));
  
  // Check if this is a partial update (no type field) or full definition
  bool is_partial_update = !json.containsKey("type");
  
  auto it = sensorsMap.find(nr);
  
  if (is_partial_update) {
    // Partial update - sensor must exist
    if (it == sensorsMap.end()) {
      return HTTP_RQT_NOT_RECEIVED;
    }
    
    SensorBase *sensor = it->second;
    sensor->fromJson(json);
    
    if (save) sensor_save();
    sensor_notify_zigbee(sensor);
    if (sensor->type != SENSOR_ZIGBEE) sensor_request_save(); // debounced persist
    
    return HTTP_RQT_SUCCESS;
  }
  
  // Full definition with type
  uint type = json["type"];
  if (type == 0) return HTTP_RQT_NOT_RECEIVED;
  
  if (it != sensorsMap.end()) {
    // Sensor exists - check if type changed
    SensorBase *old_sensor = it->second;
    if (old_sensor->type != type) {
      // DEBUG_PRINTLN(F("sensor_define: type changed, recreating"));
      delete old_sensor;
      sensorsMap.erase(it);
      // Fall through to create new sensor
    } else {
      // Same type, update from JSON
      old_sensor->fromJson(json);
      // Saving with a read interval re-anchors the sampling grid at "now": the
      // next read happens on the next pass and all following reads keep this
      // phase (also across reboots, see sensor_load). Lets a 24 h water meter be
      // read at a chosen time of day, e.g. before a nightly power timer
      // (ticket 8V1-8LT-M81W). ZigBee sensors run their own timing on last_read.
      if (json.containsKey("ri") && old_sensor->type != SENSOR_ZIGBEE &&
          old_sensor->repeat_read == 0) {
        old_sensor->last_read = 0;
      }

      if (save) sensor_save();
      sensor_notify_zigbee(old_sensor);
      return HTTP_RQT_SUCCESS;
    }
  }
  
  // Gateway-managed Zigbee devices should not be duplicated as bare placeholder
  // sensors. Keep real logical channel definitions, because station control uses
  // those sensor rows for endpoint/control-mode/Tuya-DP mapping.
  if (type == SENSOR_ZIGBEE) {
    bool has_logical_config = json.containsKey("cluster_id") ||
                              json.containsKey("attribute_id") ||
                              json.containsKey("control_mode") ||
                              json.containsKey("use_tuya_control") ||
                              json.containsKey("tuya_dp") ||
                              json.containsKey("tuya_dp_value") ||
                              json.containsKey("tuya_dp_status") ||
                              json.containsKey("tuya_dp_consumption") ||
                              json.containsKey("tuya_dp_unit") ||
                              json.containsKey("tuya_dp_batt") ||
                              json.containsKey("zb_type") ||
                              json.containsKey("zigbee_type") ||
                              json.containsKey("dp") ||
                              json.containsKey("dp_value") ||
                              json.containsKey("dp_status") ||
                              json.containsKey("dp_consumption") ||
                              json.containsKey("dp_unit") ||
                              json.containsKey("dp_battery");

    if (!has_logical_config) {
      uint64_t ieee_addr = 0;
      const char *ieee_str = nullptr;
      if (json.containsKey("device_ieee") && json["device_ieee"].is<const char*>()) {
        ieee_str = json["device_ieee"];
      } else if (json.containsKey("ieee") && json["ieee"].is<const char*>()) {
        ieee_str = json["ieee"];
      } else if (json.containsKey("ieee_addr") && json["ieee_addr"].is<const char*>()) {
        ieee_str = json["ieee_addr"];
      }
      if (ieee_str && ieee_str[0]) {
        if (strlen(ieee_str) == 16) {
          for (int i = 0; i < 16; i++) {
            char c = ieee_str[i];
            ieee_addr = (ieee_addr << 4) | (uint64_t)((c >= '0' && c <= '9') ? (c - '0') : (c >= 'A' && c <= 'F') ? (10 + c - 'A') : (c >= 'a' && c <= 'f') ? (10 + c - 'a') : 0);
          }
        } else {
          ieee_addr = strtoull(ieee_str, nullptr, 0);
        }
      } else if (json.containsKey("device_ieee")) {
        ieee_addr = json["device_ieee"].as<uint64_t>();
      } else if (json.containsKey("ieee_addr")) {
        ieee_addr = json["ieee_addr"].as<uint64_t>();
      }

#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
      if (ieee_addr != 0) {
        extern int sensor_zigbee_gw_get_discovered_devices(ZigbeeDeviceInfo* out, int max_devices);
        extern int sensor_zigbee_get_discovered_devices(ZigbeeDeviceInfo* out, int max_devices);
        const int max_devices = 128;
        ZigbeeDeviceInfo *devs = new (std::nothrow) ZigbeeDeviceInfo[max_devices];
        if (devs) {
          bool found = false;
          int n_gw = sensor_zigbee_gw_get_discovered_devices(devs, max_devices);
          for (int i = 0; i < n_gw; i++) {
            if (devs[i].ieee_addr == ieee_addr) { found = true; break; }
          }
          if (!found) {
            int n_cli = sensor_zigbee_get_discovered_devices(devs, max_devices);
            for (int i = 0; i < n_cli; i++) {
              if (devs[i].ieee_addr == ieee_addr) { found = true; break; }
            }
          }
          delete[] devs;
          if (found) {
            DEBUG_PRINTLN(F("[SENSOR] Zigbee gateway device already exists; skipping placeholder sensor."));
            return HTTP_RQT_SUCCESS;
          }
        }
      }
#endif
    }
  }

  // Create new sensor
  boolean ip_based = json.containsKey("ip") && (json["ip"].as<uint32_t>() > 0);
  SensorBase *new_sensor = sensor_make_obj(type, ip_based);

  if (!new_sensor) {
    return HTTP_RQT_NOT_RECEIVED;
  }

  // Reject creation of a new sensor when the filesystem is too full to store it
  // safely — otherwise the config save could silently fail and lose data (#295).
  if (!config_space_for_new_entry(SENSOR_FILENAME_JSON)) {
    delete new_sensor;
    return HTTP_RQT_NOT_ENOUGH_SPACE;
  }

  // Load from JSON
  new_sensor->fromJson(json);

  // Only brand-new sensors created outside a restore get a creation barrier.
  // Restore payloads represent existing sensors and must stay barrier-free.
  const bool is_restore = json.containsKey("restore") && json["restore"].as<int>() != 0;
  if (!is_restore && new_sensor->log_barrier == 0) {
    time_t nowt = os.now_tz();
    if (nowt > 1000000000UL) new_sensor->log_barrier = (uint32_t)nowt;
  }

  sensorsMap[nr] = new_sensor;
  if (save) sensor_save();
  sensor_notify_zigbee(new_sensor);
  return HTTP_RQT_SUCCESS;
}

int sensor_define_userdef(uint nr, int16_t factor, int16_t divider,
                          const char *userdef_unit, int16_t offset_mv,
                          int16_t offset2, int16_t assigned_unitid) {
  // Wrapper: build JSON and call sensor_define
  JsonDocument doc;
  JsonObject config = doc.to<JsonObject>();
  
  config["nr"] = nr;
  config["fac"] = factor;
  config["div"] = divider;
  config["unit"] = userdef_unit;
  config["offset"] = offset_mv;
  config["offset2"] = offset2;
  config["unitid"] = assigned_unitid;
  
  return sensor_define(config);
}

/**
 * @brief initial load stored sensor definitions
 * Supports both new JSON format and legacy binary format migration
 */
#include "ArduinoJson.hpp"

#if !defined(ESP8266)
static void sensor_trend_init_from_log(SensorBase *sensor) {
  if (!sensor) return;

  const uint32_t TREND_INIT_LOOKBACK_SEC = 24UL * 3600UL; // 24h window
  const uint16_t TREND_INIT_BLOCK = 64;
  const uint16_t TREND_INIT_MAX_ENTRIES = 512;

  ulong total = sensorlog_size(LOG_STD);
  if (total == 0) return;

  ulong now = os.now_tz();
  ulong cutoff = (now > TREND_INIT_LOOKBACK_SEC) ? (now - TREND_INIT_LOOKBACK_SEC) : 0;
  ulong start = findLogPosition(LOG_STD, cutoff);

  // Clamp to last N entries to avoid long scans on large logs
  if (total > TREND_INIT_MAX_ENTRIES && (total - start) > TREND_INIT_MAX_ENTRIES) {
    start = total - TREND_INIT_MAX_ENTRIES;
  }

  SensorLog_t *buffer = new SensorLog_t[TREND_INIT_BLOCK];
  for (ulong idx = start; idx < total; idx += TREND_INIT_BLOCK) {
    int count = sensorlog_load2(LOG_STD, idx, TREND_INIT_BLOCK, buffer);
    if (count <= 0) break;
    for (int i = 0; i < count; i++) {
      if (buffer[i].nr == sensor->nr) {
        // Respect the creation barrier so a re-used nr does not seed the trend
        // from the previous sensor's leftover log entries.
        if (sensor->log_barrier && buffer[i].time && buffer[i].time < sensor->log_barrier)
          continue;
        sensor->trend_add_sample(buffer[i].data, buffer[i].time);
      }
    }
  }
  delete[] buffer;
}
#endif // !defined(ESP8266)

// Parse a sensor JSON config file into sensorsMap. Returns false if the file is
// missing, empty or contains invalid/corrupt JSON. Does not clear the map or
// initialize drivers — that is the caller's responsibility so it can fall back
// to a backup file before committing.
static bool sensor_parse_file(const char *fn) {
  if (!file_exists(fn)) return false;
  ulong size = file_size(fn);
  if (size == 0) return false;

  FileReader reader(fn);
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, reader);
  if (err) {
    DEBUG_PRINTF("sensor_load: JSON parse error (%s) in %s, file size=%lu\n",
                 err.c_str(), fn, size);
    return false;
  }

  JsonArray arr;
  if (doc.is<JsonArray>()) arr = doc.as<JsonArray>();
  else if (doc.containsKey("sensors")) arr = doc["sensors"].as<JsonArray>();
  else return false;

  for (JsonVariant v : arr) {
    uint sensorType = v["type"] | 0;
    uint sensorNr = v["nr"] | 0;
    if (sensorNr == 0 || sensorType == 0) {
      continue; // Skip invalid sensor entries (type=0 or nr=0)
    }
    boolean ip_based = (v["ip"] | 0) != 0;

    SensorBase *sensor = sensor_make_obj(sensorType, ip_based);
    if (!sensor) {
      sensor = new GenericSensor(sensorType);
    }

    sensor->fromJson(v);

    // If the type is not supported in this firmware variant (e.g. a ZigBee
    // sensor loaded on a Matter build), store the full raw JSON so all
    // variant-specific fields (device_ieee, cluster_id, …) survive the
    // roundtrip back to the original firmware.
    if (!sensor_type_supported(sensorType)) {
      DEBUG_PRINTF("sensor_load: type %u not supported in this firmware variant "
                   "\u2014 loaded as generic sensor (all data preserved)\n", sensorType);
      if (sensor->isGeneric()) {
        GenericSensor* gs = static_cast<GenericSensor*>(sensor);
        String raw;
        serializeJson(v, raw);
        gs->setRawJson(raw.c_str(), raw.length());
      }
    }

    sensorsMap[sensor->nr] = sensor;
    // Keep the persisted value usable after a reboot. Flagging every sensor
    // invalid on load left a 24 h sensor (daily water meter) "invalid" for up
    // to a whole day after each restart (ticket 8V1-8LT-M81W); the fault
    // tolerance already keeps the last value across failed reads, a reboot
    // must not be stricter. Sensors without any stored reading stay invalid.
    sensor->flags.data_ok = (sensor->last > 0 && sensor->type != SENSOR_TYPE_NONE && sensor->flags.enable);
    if (sensor->type == SENSOR_FLOW_PULSE && sensor->last > 0) {
      // Continue the sampling grid instead of reading right after boot.
      sensor->last_read = sensor->last;
    }
  }
  return true;
}

void sensor_load() {
  // DEBUG_PRINTLN(F("sensor_load"));

  // Clean up existing map to avoid memory / heap leaks on reload
  for (auto &kv : sensorsMap) {
    delete kv.second;
  }
  sensorsMap.clear();
  current_sensor = NULL;

  bool loaded = sensor_parse_file(SENSOR_FILENAME_JSON);
  bool from_backup = false;

  if (!loaded) {
    // Primary missing/corrupt: try to recover from the backup written by
    // sensor_save() before discarding anything (same protection as #263).
    for (auto &kv : sensorsMap) delete kv.second;
    sensorsMap.clear();

    if (sensor_parse_file(SENSOR_FILENAME_JSON ".bak")) {
      DEBUG_PRINTLN(F("sensor_load: recovered sensors from backup"));
      loaded = true;
      from_backup = true;
    } else {
      // Both primary and backup are unusable. If a non-empty but corrupt
      // primary exists, set it aside for diagnostics instead of looping on it.
      for (auto &kv : sensorsMap) delete kv.second;
      sensorsMap.clear();
      if (file_exists(SENSOR_FILENAME_JSON) && file_size(SENSOR_FILENAME_JSON) > 0) {
        if (file_exists("/sensors_bad.json")) remove_file("/sensors_bad.json");
        if (!rename_file(SENSOR_FILENAME_JSON, "/sensors_bad.json"))
          remove_file(SENSOR_FILENAME_JSON);
      }
    }
  }

  if (loaded) {
    // Initialize sensor drivers
    for (auto &kv : sensorsMap) {
      SensorBase *s = kv.second;
#if !defined(ESP8266)
      s->trend_reset();
#endif
      s->init();
    }

#if !defined(ESP8266)
    // Initialize trend history from logs (longer time window)
    for (auto &kv : sensorsMap) {
      SensorBase *s = kv.second;
      if (s) {
        sensor_trend_init_from_log(s);
      }
    }
#endif

    // If we had to fall back to the backup, re-materialize a valid primary file.
    if (from_backup) sensor_save();
  }

  last_save_time = os.now_tz();
}


/**
 * @brief Store sensor data
 *
 */
void sensor_request_save() {
  // Mark the config dirty and (re)arm a short debounce window. read_all_sensors()
  // flushes it via sensor_flush_pending() shortly after the last request, so a
  // whole restore batch is persisted with a single save that survives a reboot.
  sensor_save_pending = true;
  sensor_save_pending_deadline = millis() + SENSOR_SAVE_DEBOUNCE_MS;
}

// Flush a pending debounced save once the quiet window has elapsed. Safe to call
// every loop; a no-op unless sensor_request_save() armed it and the deadline
// passed. Must run even when sensorsMap is empty so a restore that deleted every
// sensor still writes the empty file instead of leaving the old one on flash.
static void sensor_flush_pending() {
  if (!sensor_save_pending) return;
  if ((long)(millis() - sensor_save_pending_deadline) < 0) return;
  sensor_save_pending = false;
  sensor_save();
}

// Set while a routine (unattended) save runs: such a save may trim the inactive
// log rings but must not drop the current ones (see ensureConfigSpace()).
static bool s_routine_save = false;

void sensor_save_routine() {
  s_routine_save = true;
  sensor_save();
  s_routine_save = false;
}

void sensor_save() {
  if (!apiInit) return;
  // DEBUG_PRINTLN(F("sensor_save (json)"));

  ensureConfigSpace(!s_routine_save);  // config takes priority over old logs on a full FS (#293)

  const char *tmpfile = SENSOR_FILENAME_JSON ".tmp";
  const char *bakfile = SENSOR_FILENAME_JSON ".bak";

  // Stream-serialize sensors one at a time to minimize peak heap usage.
  // Building the full array in a single JsonDocument can OOM on ESP8266.
  // Write to a temp file first so an interrupted/partial write never clobbers
  // the existing good configuration (same data-loss class as #263).
  if (file_exists(tmpfile)) remove_file(tmpfile);
  bool ok = true;
  {
    FileWriter writer(tmpfile);
    writer.write('[');

  bool first = true;
  for (auto &kv : sensorsMap) {
    SensorBase *sensor = kv.second;

    if (!first) writer.write(',');
    first = false;

    // Build a temporary per-sensor JsonDocument (freed each iteration)
    JsonDocument doc;
    JsonObject obj = doc.to<JsonObject>();

    // For GenericSensors that preserve a raw JSON snapshot (unsupported type
    // in this firmware variant), first restore ALL original fields so that
    // variant-specific data (e.g. ZigBee device_ieee, cluster_id) is not lost.
    // Base-class fields written below will overwrite with current values.
    GenericSensor* gs = sensor->isGeneric() ? static_cast<GenericSensor*>(sensor) : nullptr;
    if (gs && gs->_raw_json) {
      JsonDocument tmp;
      if (deserializeJson(tmp, gs->_raw_json) == DeserializationError::Ok) {
        JsonObject tmpObj = tmp.as<JsonObject>();
        for (auto kv_pair : tmpObj) {
          obj[kv_pair.key()] = kv_pair.value();
        }
      }
    }

    // Always write current base-class values (name, enable, log, etc.).
    sensor->toJson(obj);
    if (doc.overflowed()) ok = false;
    serializeJson(doc, writer);
  }

    writer.write(']');
  }  // writer flushes its buffer on destruction here

  // Validate the temp file: must be non-empty, terminate with ']' (the stream
  // completed), and the build must not have overflowed (OOM). Otherwise keep
  // the previous good file untouched.
  ulong tsize = file_size(tmpfile);
  unsigned char lastc = 0;
  if (tsize > 0) file_read_block(tmpfile, &lastc, tsize - 1, 1);
  if (!ok || tsize < 2 || lastc != ']') {
    DEBUG_PRINTLN(F("sensor_save: serialization failed, keeping previous file"));
    remove_file(tmpfile);
    last_save_time = os.now_tz();
    current_sensor = NULL;
    return;
  }

  // Rotate the current good file to a backup, then atomically swap in the new
  // validated file.
  if (file_exists(SENSOR_FILENAME_JSON)) {
    if (file_exists(bakfile)) remove_file(bakfile);
    rename_file(SENSOR_FILENAME_JSON, bakfile);
  }
  if (!rename_file(tmpfile, SENSOR_FILENAME_JSON)) {
    if (file_exists(SENSOR_FILENAME_JSON)) remove_file(SENSOR_FILENAME_JSON);
    if (!rename_file(tmpfile, SENSOR_FILENAME_JSON)) {
      DEBUG_PRINTLN(F("sensor_save: rename failed, restoring backup"));
      if (file_exists(bakfile)) rename_file(bakfile, SENSOR_FILENAME_JSON);
      remove_file(tmpfile);
    }
  }

  last_save_time = os.now_tz();
  // DEBUG_PRINTLN(F("sensor_save2"));
  current_sensor = NULL;
}

uint sensor_count() {
  return (uint)sensorsMap.size();
}

SensorBase *sensor_by_nr(uint nr) {
  auto it = sensorsMap.find(nr);
  if (it == sensorsMap.end()) return NULL;
  return it->second;
}

SensorBase *sensor_by_idx(uint idx) {
  if (idx >= sensorsMap.size()) return NULL;
  uint count = 0;
  for (auto &kv : sensorsMap) {
    if (count == idx) return kv.second;
    count++;
  }
  return NULL;
}

// LOGGING METHODS:

/**
 * @brief getlogfile name
 *
 * @param log
 * @return const char*
 */
const char *getlogfile(uint8_t log) {
  uint8_t sw = logFileSwitch[log];
  switch (log) {
    case LOG_STD:
      return sw < 2 ? SENSORLOG_FILENAME1 : SENSORLOG_FILENAME2;
    case LOG_WEEK:
      return sw < 2 ? SENSORLOG_FILENAME_WEEK1 : SENSORLOG_FILENAME_WEEK2;
    case LOG_MONTH:
      return sw < 2 ? SENSORLOG_FILENAME_MONTH1 : SENSORLOG_FILENAME_MONTH2;
  }
  return "";
}

/**
 * @brief getlogfile name2 (opposite file)
 *
 * @param log
 * @return const char*
 */
const char *getlogfile2(uint8_t log) {
  uint8_t sw = logFileSwitch[log];
  switch (log) {
    case 0:
      return sw < 2 ? SENSORLOG_FILENAME2 : SENSORLOG_FILENAME1;
    case 1:
      return sw < 2 ? SENSORLOG_FILENAME_WEEK2 : SENSORLOG_FILENAME_WEEK1;
    case 2:
      return sw < 2 ? SENSORLOG_FILENAME_MONTH2 : SENSORLOG_FILENAME_MONTH1;
  }
  return "";
}

void checkLogSwitch(uint8_t log) {
  if (logFileSwitch[log] == 0) {  // Check file size, use smallest
    ulong logFileSize1 = file_size(getlogfile(log));
    ulong logFileSize2 = file_size(getlogfile2(log));
    if (logFileSize1 < logFileSize2)
      logFileSwitch[log] = 1;
    else
      logFileSwitch[log] = 2;
  }
}

void checkLogSwitchAfterWrite(uint8_t log) {
  ulong size = file_size(getlogfile(log));
  if (size >= MAX_LOG_SIZE) {  // switch logs if max reached (MAX_LOG_SIZE is a byte limit)
    if (logFileSwitch[log] == 1)
      logFileSwitch[log] = 2;
    else
      logFileSwitch[log] = 1;
    remove_file(getlogfile(log));
  }
}

bool sensorlog_add(uint8_t log, SensorLog_t *sensorlog) {
#if defined(ESP8266) || defined(ESP32)
  static uint32_t last_error_time = 0;
  static uint32_t error_count = 0;
  
  // If we've had too many errors recently, stop trying
  if (error_count > 5 && (millis() - last_error_time) < 60000) {
    return false; // Skip logging for 60 seconds after 5 failures
  }
  
  if (!checkDiskFree()) {
    error_count++;
    last_error_time = millis();
    return false;
  }
  
  // Reset error counter on success
  error_count = 0;
#endif
  
  // DEBUG_PRINT(F("sensorlog_add "));
  // DEBUG_PRINT(log);
  checkLogSwitch(log);
#if defined(ESP8266) || defined(ESP32) || defined(OSPI)
  ensureLogSpace(log);  // keep the UI/config headroom free (external flash filled up to 16 MB)
#endif
  file_append_block(getlogfile(log), sensorlog, SENSORLOG_STORE_SIZE);
  checkLogSwitchAfterWrite(log);
  // DEBUG_PRINT(F("="));
  // DEBUG_PRINTLN(sensorlog_filesize(log));
  
  return true;
}

/** Appends n records with one space check and one file write (calc_sensorlogs). */
static bool sensorlog_add_n(uint8_t log, SensorLog_t *recs, int n) {
  if (n <= 0) return true;
#if defined(ESP8266) || defined(ESP32)
  if (!checkDiskFree()) return false;
#endif
  checkLogSwitch(log);
#if defined(ESP8266) || defined(ESP32) || defined(OSPI)
  ensureLogSpace(log);
#endif
  file_append_block(getlogfile(log), recs, SENSORLOG_STORE_SIZE * n);
  checkLogSwitchAfterWrite(log);
  return true;
}

bool sensorlog_add(uint8_t log, SensorBase *sensor, ulong time) {
  if (sensor->flags.data_ok && time > 1000) {
    sensor->last = time;

    if (!sensor->flags.log) {
      return false;
    }

    // Per-sensor log throttle: when log_interval > 0, never write more than one
    // entry per log_interval seconds even if the value keeps changing. This caps
    // the log volume of noisy sensors (e.g. a timer toggling every few minutes)
    // that would otherwise flood the shared, size-limited log ring (ticket 305).
    // The daily heartbeat (>86400s) is unaffected. 0 = off (legacy behavior).
    ulong dt = time - sensor->last_logged_time;
    bool interval_ok = (sensor->log_interval == 0) || (dt >= sensor->log_interval);

    // Consumption readings (L/gal per interval) are amounts, not levels: two
    // equal readings in a row are twice the water, so they must both be logged
    // or the week/month sums (calc_sensorlogs) miss one of them. The "only on
    // change" rule stays for level-type sensors (ticket M9W-TM2-3S17).
    bool is_amount = sensor_unit_is_water_consumption(getSensorUnitId(sensor)) && sensor->last_data > 0;

    // Write to log file only if necessary
    if (interval_ok && (is_amount || dt > 86400 || abs(sensor->last_data - sensor->last_logged_data) > 0.00999)) {
      SensorLog_t sensorlog;
      memset(&sensorlog, 0, sizeof(SensorLog_t));
      sensorlog.nr = sensor->nr;
      sensorlog.time = time;
      sensorlog.native_data = sensor->last_native_data;
      sensorlog.data = sensor->last_data;
      sensor->last_logged_data = sensor->last_data;
      sensor->last_logged_time = time;

      if (!sensorlog_add(log, &sensorlog)) {
        sensor->flags.log = 0;
        return false;
      }
    }
    return true;
  }
  return false;
}

ulong sensorlog_filesize(uint8_t log) {
  // DEBUG_PRINT(F("sensorlog_filesize "));
  checkLogSwitch(log);
  ulong size = file_size(getlogfile(log)) + file_size(getlogfile2(log));
  // DEBUG_PRINTLN(size);
  return size;
}

ulong sensorlog_size(uint8_t log) {
  // DEBUG_PRINT(F("sensorlog_size "));
  ulong size = sensorlog_filesize(log) / SENSORLOG_STORE_SIZE;
  // DEBUG_PRINTLN(size);
  return size;
}

void calc_sensorlogs_reset();

void sensorlog_clear_all() { sensorlog_clear(true, true, true); }

void sensorlog_clear(bool std, bool week, bool month) {
  // DEBUG_PRINTLN(F("sensorlog_clear "));
  // DEBUG_PRINT(std);
  // DEBUG_PRINT(week);
  // DEBUG_PRINT(month);
  if (std) {
    remove_file(SENSORLOG_FILENAME1);
    remove_file(SENSORLOG_FILENAME2);
    logFileSwitch[LOG_STD] = 1;
  }
  if (week) {
    remove_file(SENSORLOG_FILENAME_WEEK1);
    remove_file(SENSORLOG_FILENAME_WEEK2);
    logFileSwitch[LOG_WEEK] = 1;
  }
  if (month) {
    remove_file(SENSORLOG_FILENAME_MONTH1);
    remove_file(SENSORLOG_FILENAME_MONTH2);
    logFileSwitch[LOG_MONTH] = 1;
  }
  calc_sensorlogs_reset();  // re-derive the week/month cursors from the logs
}

ulong sensorlog_clear_sensor(uint sensorNr, uint8_t log, bool use_under,
                             double under, bool use_over, double over, time_t before, time_t after) {
#define SLOG_BUFSIZE 64
  SensorLog_t * sensorlog = new SensorLog_t[SLOG_BUFSIZE];
  checkLogSwitch(log);
  const char *flast = getlogfile2(log);
  const char *fcur = getlogfile(log);
  ulong size = file_size(flast) / SENSORLOG_STORE_SIZE;
  ulong size2 = size + file_size(fcur) / SENSORLOG_STORE_SIZE;
  const char *f;
  ulong idxr = 0;
  ulong n = 0;
  // DEBUG_PRINTLN(F("clearlog1"));
  // DEBUG_PRINTF("nr: %d log: %d under:%lf over: %lf before: %lld after: %lld size: %ld size2: %ld\n", sensorNr, log, under, over, before, after, size, size2);
  while (idxr < size2) {
    ulong idx = idxr;
    if (idx >= size) {
      idx -= size;
      f = fcur;
    } else {
      f = flast;
    }

    ulong result = file_read_block(f, sensorlog, idx * SENSORLOG_STORE_SIZE,
                                   SENSORLOG_STORE_SIZE*SLOG_BUFSIZE);
    int entries = result / SENSORLOG_STORE_SIZE;
    // Guard against a stalled read: if the block read returns nothing (EOF,
    // read error, or a truncated log file) idxr would never advance and the
    // outer while-loop would spin forever — hanging sensor_delete()/the /sc
    // request. Stop clearing instead of looping endlessly.
    if (entries <= 0) break;
    bool block_modified = false;
    for (int i = 0; i < entries; i++, idxr++) {
      SensorLog_t * sl = &sensorlog[i];
      if (sl->nr > 0 && (sl->nr == sensorNr || sensorNr == 0)) {
        // DEBUG_PRINTF("clearlog2 idx=%ld idx2=%ld\n", idx, idxr);
        boolean found = false;
        if (use_under && sl->data < under) found = true;
        if (use_over && sl->data > over) found = true;
        if (before && sl->time < before) found = true;
        if (after && sl->time > after) found = true;
        if (sensorNr > 0 && sl->nr != sensorNr) found = false;
        if (sensorNr > 0 && sl->nr == sensorNr && !use_under && !use_over && !before && !after) found = true;
        if (found) {
          sl->nr = 0;
          block_modified = true;
          n++;
        }
      }
    }
    // Write the whole modified block back in a SINGLE flash operation. The old
    // code issued one open/seek/write/close per cleared entry, turning a log
    // with hundreds of thousands of entries into as many flash ops on the
    // W5500-shared SPI bus — which hung sensor_delete()/the /sc request.
    if (block_modified) {
      file_write_block(f, sensorlog, idx * SENSORLOG_STORE_SIZE,
                       (ulong)entries * SENSORLOG_STORE_SIZE);
    }
  }
  delete[] sensorlog;
  // DEBUG_PRINTF("clearlog4 n=%ld\n", n);
  return n;
}

SensorLog_t *sensorlog_load(uint8_t log, ulong idx) {
  SensorLog_t *sensorlog = new SensorLog_t;
  return sensorlog_load(log, idx, sensorlog);
}

SensorLog_t *sensorlog_load(uint8_t log, ulong idx, SensorLog_t *sensorlog) {
  // DEBUG_PRINTLN(F("sensorlog_load"));

  // Map lower idx to the other log file
  checkLogSwitch(log);
  const char *flast = getlogfile2(log);
  const char *fcur = getlogfile(log);
  ulong size = file_size(flast) / SENSORLOG_STORE_SIZE;
  const char *f;
  if (idx >= size) {
    idx -= size;
    f = fcur;
  } else {
    f = flast;
  }

  file_read_block(f, sensorlog, idx * SENSORLOG_STORE_SIZE,
                  SENSORLOG_STORE_SIZE);
  return sensorlog;
}

int sensorlog_load2(uint8_t log, ulong idx, int count, SensorLog_t *sensorlog) {
  // DEBUG_PRINTLN(F("sensorlog_load"));

  // Map lower idx to the other log file
  checkLogSwitch(log);
  const char *flast = getlogfile2(log);
  const char *fcur = getlogfile(log);
  ulong size = file_size(flast) / SENSORLOG_STORE_SIZE;
  const char *f;
  if (idx >= size) {
    idx -= size;
    f = fcur;
    size = file_size(f) / SENSORLOG_STORE_SIZE;
  } else {
    f = flast;
  }

  if (idx + count > size) count = size - idx;
  if (count <= 0) return 0;
  file_read_block(f, sensorlog, idx * SENSORLOG_STORE_SIZE,
                  count * SENSORLOG_STORE_SIZE);
  return count;
}

ulong findLogPosition(uint8_t log, ulong after) {
  ulong log_size = sensorlog_size(log);
  ulong a = 0;
  ulong b = log_size - 1;
  ulong lastIdx = 0;
  SensorLog_t sensorlog;
  while (true) {
    ulong idx = (b - a) / 2 + a;
    sensorlog_load(log, idx, &sensorlog);
    if (sensorlog.time < after) {
      a = idx;
    } else if (sensorlog.time > after) {
      b = idx;
    }
    if (a >= b || idx == lastIdx) return idx;
    lastIdx = idx;
  }
  return 0;
}

#if !defined(ARDUINO)
/**
 * compatibility functions for OSPi:
 **/

void dtostrf(float value, int min_width, int precision, char *txt) {
  sprintf(txt, "%*.*f", min_width, precision, value);
}

void dtostrf(double value, int min_width, int precision, char *txt) {
  sprintf(txt, "%*.*f", min_width, precision, value);
}
#endif

// 1/4 of a day: 6*60*60
#define BLOCKSIZE 64
#define CALCRANGE_WEEK 21600
#define CALCRANGE_MONTH 172800
static ulong next_week_calc = 0;
static ulong next_month_calc = 0;
// Time budget per calc_sensorlogs() call. The function runs once per second
// from read_all_sensors() inside do_loop(); catching up a long backlog in one
// go blocked the loop (and the HTTP server) for seconds up to minutes on the
// ESP8266, right after the boot-time weather check (2.4.0(230), Ethernet case).
#define CALC_SENSORLOGS_BUDGET_MS 50
#define CALC_SENSORLOGS_PAUSE_S   2   // seconds between two catch-up steps

// Progress of one aggregation (std -> week or week -> month), kept in RAM:
//  cursor   start (UTC, block-aligned) of the next block still to compute, 0 = derive from the logs
//  idx      read position in the source log (first entry not yet consumed)
//  src_size source log size when idx was taken; a smaller size means the log
//           files were rotated and idx no longer points to the same entry
// Every single-entry access costs several LittleFS opens (~100 ms on the
// ESP8266), so the binary search is only done once and empty ranges are skipped.
struct CalcState {
  time_t cursor;
  ulong idx;
  ulong src_size;
  bool idx_valid;
};
static CalcState calc_week = {0, 0, 0, false};
static CalcState calc_month = {0, 0, 0, false};

void calc_sensorlogs_reset() {
  calc_week = {0, 0, 0, false};
  calc_month = {0, 0, 0, false};
  next_week_calc = 0;
  next_month_calc = 0;
}

struct CalcAcc {
  uint nr;
  double data;
  double last_water;
  uint32_t n;
  bool water_meter;
  bool water_absolute;
  bool have_water;
};

/** Block-aligned start of the first block of <dst> still to compute from <src>. */
static time_t calc_first_block(uint8_t src, uint8_t dst, time_t range) {
  SensorLog_t e;
  time_t last_day;
  ulong size = sensorlog_size(dst);
  if (size == 0) {
    sensorlog_load(src, 0, &e);
    last_day = e.time;
  } else {
    sensorlog_load(dst, size - 1, &e);  // last record
    last_day = e.time + range;          // skip last range
  }
  return (last_day / range) * range;
}

/** Aggregates [fromdate, todate) of <src> into one record per sensor in <dst>,
 *  reading <src> sequentially from st.idx (single pass for all sensors).
 *  Returns the time of the first entry at or after todate, 0 at the end of the log. */
static time_t calc_block(uint8_t src, uint8_t dst, time_t fromdate, time_t todate, bool week,
                         CalcState &st, SensorLog_t *buf, CalcAcc *acc, int nacc) {
  for (int a = 0; a < nacc; a++) {
    acc[a].data = 0;
    acc[a].last_water = 0;
    acc[a].n = 0;
    acc[a].have_water = false;
  }
  time_t next_time = 0;
  bool done = false;
  while (!done) {
    int sn = sensorlog_load2(src, st.idx, BLOCKSIZE, buf);
    if (sn <= 0) break;
#if defined(ARDUINO)
    yield();  // each LittleFS read takes tens of ms on the ESP8266: keep the watchdog/stack served
#endif
    for (int i = 0; i < sn; i++) {
      if ((time_t)buf[i].time >= todate) {
        next_time = buf[i].time;
        done = true;
        break;
      }
      st.idx++;
      if ((time_t)buf[i].time < fromdate) continue;  // binary search may land before fromdate
      for (int a = 0; a < nacc; a++) {
        if (acc[a].nr != buf[i].nr) continue;
        if (week && acc[a].water_absolute) {
          if (!acc[a].have_water) {
            acc[a].last_water = buf[i].data;
            acc[a].have_water = true;
            break;
          }
          double delta = buf[i].data - acc[a].last_water;
          acc[a].last_water = buf[i].data;
          if (delta < 0) break;
          acc[a].data += delta;
        } else {
          acc[a].data += buf[i].data;
        }
        acc[a].n++;
        break;
      }
    }
  }
  // results go into buf (the source entries are consumed), written in one append
  int nrec = 0;
  for (int a = 0; a < nacc && nrec < BLOCKSIZE; a++) {
    if (acc[a].n == 0) continue;
    SensorLog_t &rec = buf[nrec++];
    rec.nr = acc[a].nr;
    rec.time = fromdate;
    rec.data = acc[a].water_meter ? acc[a].data : acc[a].data / (double)acc[a].n;
    rec.native_data = 0;
    if (nrec == BLOCKSIZE) {
      sensorlog_add_n(dst, buf, nrec);
      nrec = 0;
    }
  }
  sensorlog_add_n(dst, buf, nrec);
  return next_time;
}

/** Computes due blocks of one aggregation within the budget.
 *  <limit>: only blocks ending at or before limit (month waits for complete weeks).
 *  Returns the number of computed blocks; *pending tells whether due blocks remain. */
static int calc_range(uint8_t src, uint8_t dst, time_t range, bool week, CalcState &st, time_t now, time_t limit,
                      uint32_t t0, SensorLog_t *buf, CalcAcc *acc, int nacc, bool *pending) {
  int blocks = 0;
  ulong src_size = sensorlog_size(src);
  *pending = false;
  if (src_size == 0) return 0;
  if (!st.cursor || st.cursor > now) {
    st.cursor = calc_first_block(src, dst, range);
    st.idx_valid = false;
  }
  if (st.idx_valid && src_size < st.src_size) st.idx_valid = false;  // log files rotated
  while (st.cursor + range < now && st.cursor + range <= limit) {
    if (!st.idx_valid) {
      st.idx = findLogPosition(src, st.cursor);
      st.idx_valid = true;
    }
    time_t next_time = calc_block(src, dst, st.cursor, st.cursor + range, week, st, buf, acc, nacc);
    st.src_size = src_size;
    st.cursor += range;
    // skip empty blocks: jump to the block of the next entry, or to the
    // current block if the log has nothing newer (past blocks stay empty)
    time_t next_block = next_time ? (next_time / range) * range : (now / range) * range;
    if (next_block > st.cursor) st.cursor = next_block;
    blocks++;
    if (millis() - t0 >= CALC_SENSORLOGS_BUDGET_MS) break;
  }
  *pending = (st.cursor + range < now && st.cursor + range <= limit);
  return blocks;
}

/**
Calculate week+month Data
We store only the average value of 6 hours utc
Works off the backlog in steps of about CALC_SENSORLOGS_BUDGET_MS per call.
**/
void calc_sensorlogs() {
  if (sensorsMap.empty() || timeStatus() != timeSet) return;

  time_t now = os.now_tz();
  if (now < (time_t)next_week_calc && now < (time_t)next_month_calc) return;

  int nacc = 0;
  for (auto &kv : sensorsMap) {
    if (kv.second->flags.enable && kv.second->flags.log) nacc++;
  }
  if (nacc == 0) return;

  SensorLog_t *buf = (SensorLog_t *)malloc(sizeof(SensorLog_t) * BLOCKSIZE);
  CalcAcc *acc = (CalcAcc *)malloc(sizeof(CalcAcc) * nacc);
  if (!buf || !acc) {
    if (buf) free(buf);
    if (acc) free(acc);
    return;
  }
  int a = 0;
  for (auto &kv : sensorsMap) {
    SensorBase *sensor = kv.second;
    if (!(sensor->flags.enable && sensor->flags.log)) continue;
    uint8_t unitid = getSensorUnitId(sensor);
    acc[a].nr = sensor->nr;
    acc[a].water_meter = sensor_unit_is_water_volume(unitid);
    acc[a].water_absolute = sensor_unit_is_water_absolute(unitid);
    a++;
  }

  uint32_t t0 = millis();
  int nweek = 0, nmonth = 0;
  bool pending;

  if (now >= (time_t)next_week_calc) {
    nweek = calc_range(LOG_STD, LOG_WEEK, CALCRANGE_WEEK, true, calc_week, now, now, t0, buf, acc, nacc, &pending);
    // backlog left: continue after a pause, so catching up leaves the loop room
    next_week_calc = pending ? now + CALC_SENSORLOGS_PAUSE_S : calc_week.cursor + CALCRANGE_WEEK;
  }

  if (now >= (time_t)next_month_calc && millis() - t0 < CALC_SENSORLOGS_BUDGET_MS) {
    // only months whose week blocks are complete
    nmonth = calc_range(LOG_WEEK, LOG_MONTH, CALCRANGE_MONTH, false, calc_month, now, calc_week.cursor, t0, buf, acc, nacc, &pending);
    if (pending) next_month_calc = now + CALC_SENSORLOGS_PAUSE_S;
    else if (calc_month.cursor) next_month_calc = calc_month.cursor + CALCRANGE_MONTH;
  }

#if defined(LOOP_TRACE8266)
  if (nweek || nmonth)
    Serial.printf("[LT] calc_sensorlogs week=%d month=%d ms=%lu wcur=%ld mcur=%ld\n", nweek, nmonth,
      (unsigned long)(millis() - t0), (long)calc_week.cursor, (long)calc_month.cursor);
#endif
  free(acc);
  free(buf);
}

void sensor_remote_http_callback(char *) {
  // unused
}

// ---- Deferred MQTT push queue ----
// When ZigBee data arrives during predictive boost, WiFi may be down.
// Queue the sensor nr and flush when WiFi/MQTT reconnects.
static constexpr int MAX_MQTT_DEFERRED = 8;
static uint mqtt_deferred_nrs[MAX_MQTT_DEFERRED];
static int mqtt_deferred_count = 0;

static void mqtt_defer_push(uint nr) {
  for (int i = 0; i < mqtt_deferred_count; i++) {
    if (mqtt_deferred_nrs[i] == nr) return;
  }
  if (mqtt_deferred_count < MAX_MQTT_DEFERRED) {
    mqtt_deferred_nrs[mqtt_deferred_count++] = nr;
    DEBUG_PRINTF("[MQTT] Deferred push for sensor %u (WiFi down, queue=%d)\n", nr, mqtt_deferred_count);
  }
}

static void flush_deferred_mqtt() {
  if (mqtt_deferred_count == 0) return;
  if (!os.mqtt.enabled() || !os.mqtt.connected()) return;

  // Copy and clear queue — push_message may re-add on failure
  uint nrs[MAX_MQTT_DEFERRED];
  int count = mqtt_deferred_count;
  memcpy(nrs, mqtt_deferred_nrs, sizeof(uint) * count);
  mqtt_deferred_count = 0;

  DEBUG_PRINTF("[MQTT] Flushing %d deferred push(es)\n", count);
  for (int i = 0; i < count; i++) {
    SensorBase* sensor = sensor_by_nr(nrs[i]);
    if (sensor && sensor->last_read) {
      push_message(sensor);
    }
  }
}

void push_message(SensorBase *sensor) {
  if (!sensor || !sensor->last_read) return;

  char *postval = tmp_buffer;

  if (os.mqtt.enabled()) {
    if (!os.mqtt.connected()) {
      // Not connected: defer and skip building topic/payload. The flush path
      // rebuilds them from last_read/last_data, so nothing is lost here.
      // Reconnect is handled centrally in os.mqtt.loop() (keeps loopTask stack shallow).
      mqtt_defer_push(sensor->nr);
    } else {
      // Stack-scoped (not static): freed before the influx/TLS path below, so no
      // permanent RAM and no added peak stack during add_influx_data().
      // topic = "analogsensor/" (13) + name[30]; payload JSON ~120 B.
      char topic[64];
      char payload[192];
      // DEBUG_PRINTLN(F("push mqtt1"));
      strncpy_P(topic, PSTR("analogsensor/"), sizeof(topic) - 1);
      topic[sizeof(topic) - 1] = 0;
      strncat(topic, sensor->getName(), sizeof(topic) - strlen(topic) - 1);
      snprintf_P(payload, sizeof(payload),
                PSTR("{\"nr\":%u,\"type\":%u,\"data_ok\":%u,\"time\":%u,"
                     "\"value\":%d.%02d,\"unit\":\"%s\"}"),
                sensor->nr, sensor->type, sensor->flags.data_ok,
                sensor->last_read, (int)sensor->last_data,
                abs((int)(sensor->last_data * 100) % 100), getSensorUnit(sensor));
      os.mqtt.publish(topic, payload);
    }
    // DEBUG_PRINTLN(F("push mqtt2"));
  }
  
  //ifttt is enabled, when the ifttt key is present!
  os.sopt_load(SOPT_IFTTT_KEY, tmp_buffer);
	bool ifttt_enabled = strlen(tmp_buffer)!=0;
  if (ifttt_enabled) {
    DEBUG_PRINTLN(F("push ifttt"));
    strcpy_P(postval, PSTR("{\"value1\":\"On site ["));
    os.sopt_load(SOPT_DEVICE_NAME, postval + strlen(postval));
    strcat_P(postval, PSTR("], "));

    strcat_P(postval, PSTR("analogsensor "));
    snprintf_P(postval + strlen(postval), TMP_BUFFER_SIZE - strlen(postval),
              PSTR("nr: %u, type: %u, data_ok: %u, time: %u, value: %d.%02d, "
                   "unit: %s"),
              sensor->nr, sensor->type, sensor->flags.data_ok,
              sensor->last_read, (int)sensor->last_data,
              abs((int)(sensor->last_data * 100) % 100), getSensorUnit(sensor));
    strcat_P(postval, PSTR("\"}"));

    // char postBuffer[1500];
    BufferFiller bf = BufferFiller(ether_buffer, ETHER_BUFFER_SIZE_L);
    bf.emit_p(PSTR("POST /trigger/sprinkler/with/key/$O HTTP/1.0\r\n"
                   "Host: $S\r\n"
                   "Accept: */*\r\n"
                   "Content-Length: $D\r\n"
                   "Content-Type: application/json\r\n\r\n$S"),
              SOPT_IFTTT_KEY, DEFAULT_IFTTT_URL, strlen(postval), postval);

    os.send_http_request_async(DEFAULT_IFTTT_URL, 80, ether_buffer, sensor_remote_http_callback, false, 12000);
    // DEBUG_PRINTLN(F("push ifttt2"));
  }

  add_influx_data(sensor);
}

void read_all_sensors(boolean online) {
  // Persist any pending (debounced) config change first. This runs before the
  // NTP/empty-map early returns below so a restore that deleted sensors — even
  // all of them — reaches flash and does not reappear after a reboot.
  sensor_flush_pending();

  // Flush deferred MQTT pushes when network is back
  if (online) flush_deferred_mqtt();

  // Do not read or log sensors if NTP is enabled but system time is not yet synced
  #if defined(ARDUINO)
  if (os.iopts[IOPT_USE_NTP] && (time(NULL) < 1704067200UL)) {
    return;
  }
  #endif

  if (sensorsMap.empty()) {
    static unsigned long last_warn = 0;
    if (millis() - last_warn > 120000) {
      last_warn = millis();
      // DEBUG_PRINTLN(F("[SENSOR] sensorsMap is empty - no sensors configured"));
    }
    return;
  }
  
  static boolean first_read = true;
  if (first_read) {
    first_read = false;
    // DEBUG_PRINTF(F("[SENSOR] read_all_sensors() started, %d sensors configured\n"), sensorsMap.size());
  }

  ulong time = os.now_tz();

#ifdef ENABLE_DEBUG
  if (time < os.powerup_lasttime + 3)
#else
  if (time < os.powerup_lasttime + 30)
#endif
  {
    static unsigned long last_boot_msg = 0;
    if (millis() - last_boot_msg > 5000) {
      last_boot_msg = millis();
      // DEBUG_PRINTF(F("[SENSOR] Waiting for boot delay: %lu/%u seconds\n"), time - os.powerup_lasttime, 
// #ifdef ENABLE_DEBUG
                   // 3
// #else
                   // 30
// #endif
      // );
    }
    return;  // wait 30s before first sensor read
  }

  // Evaluate monitors and run periodic post-processing on a steady 1-second
  // cadence, independent of the sensor-read sweep. With several continuously
  // averaging ASB sensors the read loop reads 3 sensors per pass and
  // early-returns before ever reaching the trailing check_monitors(), which
  // would leave monitors unevaluated in the background (#331). Running it here
  // guarantees execution once per wall-clock second.
  static time_os_t s_last_periodic = 0;
  if (time != s_last_periodic) {
    s_last_periodic = time;
    sensor_update_groups();
    LOOP_PROF_MARK(LPS_SENS_PRE);
    calc_sensorlogs();
    LOOP_PROF_MARK(LPS_SENS_LOGS);
    check_monitors();
    if (time - last_save_time > 3600)  // 1h
      sensor_save_routine();  // unattended: keep the current log rings
    LOOP_PROF_MARK(LPS_SENS_MON);
  }

  // Initialize iterator if we're starting over
  if (!current_sensor && !sensorsMap.empty()) {
    current_sensor_it = sensorsMap.begin();
    current_sensor = current_sensor_it->second;
  }

  uint8_t sensors_read_this_pass = 0;
  unsigned long pass_start_ms = millis();
  while (current_sensor && current_sensor_it != sensorsMap.end()) {
    //ulong time_since_last = (current_sensor->last_read == 0) ? 99999 : (time - current_sensor->last_read);
    boolean should_read = (time >= current_sensor->last_read + current_sensor->read_interval ||
                 current_sensor->repeat_read ||
                 weather_sensor_should_refresh_now(current_sensor->type, current_sensor->last_read));
    
    if (should_read) {
      if (!current_sensor->flags.enable || current_sensor->type == SENSOR_TYPE_NONE) {
        current_sensor->last_read = time;
        current_sensor->repeat_read = 0;
      } else if (online || (current_sensor->ip == 0 && current_sensor->type != SENSOR_MQTT)) {
        //boolean was_repeat = current_sensor->repeat_read;
        DEBUG_PRINTF(F("[SENSOR] read begin #%d type=%d name='%s' repeat=%d\n"),
                     current_sensor->nr, current_sensor->type, current_sensor->getName(), current_sensor->repeat_read);
        
        unsigned long read_start_ms = millis();
        bool had_ok = current_sensor->flags.data_ok;
        int result = read_sensor(current_sensor, time);
        unsigned long read_ms = millis() - read_start_ms;
        if (!current_sensor) {
          // Reset iterator if sensor was deleted during save
          current_sensor = NULL;
          return;
        }
        LOOP_PROF_SENSOR((uint16_t)current_sensor->nr, (uint16_t)current_sensor->type, 0, (uint32_t)read_ms);
        DEBUG_PRINTF(F("[SENSOR] read end #%d result=%d duration=%lums\n"),
                     current_sensor->nr, result, read_ms);
        if (result == HTTP_RQT_SUCCESS) {
          current_sensor->last_read = time;
          current_sensor->fail_count = 0;
          sensor_apply_post(current_sensor);
          if (current_sensor->type == SENSOR_FLOW_PULSE) {
            // Persist the read timestamp and baseline right away: the sampling
            // grid is restored from them after a reboot (sensor_load), and the
            // hourly save alone could miss a power cut (ticket 8V1-8LT-M81W).
            // sensor_save() ends with current_sensor = NULL (it doubles as the
            // iterator reset for callers that add/delete sensors). It does not
            // touch sensorsMap, so current_sensor_it stays valid and we just
            // restore our position - otherwise everything below this point
            // dereferences a null pointer.
            SensorBase *reading = current_sensor;
            sensor_save_routine();
            current_sensor = reading;
            flow_count_persist(); // counter checkpoint matching the new baseline
          }
#if !defined(ESP8266)
          current_sensor->trend_add_sample(current_sensor->last_data, time);
#endif
          unsigned long log_start_ms = millis();
          sensorlog_add(LOG_STD, current_sensor, time);
          sensor_standard_waterlog_add(current_sensor, time);
          LOOP_PROF_SENSOR((uint16_t)current_sensor->nr, (uint16_t)current_sensor->type, 1, (uint32_t)(millis() - log_start_ms));
          DEBUG_PRINTF(F("[SENSOR] log done #%d duration=%lums\n"), current_sensor->nr, millis() - log_start_ms);
          unsigned long push_start_ms = millis();
          push_message(current_sensor);
          LOOP_PROF_SENSOR((uint16_t)current_sensor->nr, (uint16_t)current_sensor->type, 2, (uint32_t)(millis() - push_start_ms));
          DEBUG_PRINTF(F("[SENSOR] push done #%d duration=%lums\n"), current_sensor->nr, millis() - push_start_ms);
        } else if (result == HTTP_RQT_TIMEOUT) {
          // delay next read on timeout:
          current_sensor->last_read = time + max((uint)60, current_sensor->read_interval);
          current_sensor->repeat_read = 0;
          // DEBUG_PRINTF("Delayed1: %s\n", current_sensor->name);
        } else if (result == HTTP_RQT_CONNECT_ERR) {
          // delay next read on error:
          current_sensor->last_read = time + max((uint)60, current_sensor->read_interval);
          current_sensor->repeat_read = 0;
          // DEBUG_PRINTF("Delayed2: %s\n", current_sensor->name);
        } else if (result == HTTP_RQT_NOT_RECEIVED) {
          // ZigBee sensors manage their own read timing via last_read:
          // the sensor sets last_read when it sends an active read request,
          // and uses (time >= last_read + poll_interval) to decide the next
          // active read. Overwriting last_read here would reset that timer
          // every second, making should_read inside ZigbeeSensor::read()
          // permanently false.
          // Sensors that use sample-averaging (PCF8591, ADS1115, ASB etc.) store
          // the read-start timestamp in last_read and compare it to
          // (last_read + read_interval) each call to decide when to finish
          // averaging. Overwriting last_read while repeat_read > 0 resets that
          // window every second, so the averaging interval can never expire and
          // no averaged value is ever published.
          // Fix: only advance last_read when the sensor is not mid-averaging.
          if (current_sensor->type != SENSOR_ZIGBEE && current_sensor->repeat_read == 0) {
            if (current_sensor->last_read < time) {
              current_sensor->last_read = time;
            }
          }
        }
        // Fault tolerance: the read failed and invalidated data that was valid
        // before. Keep the last value and timestamp, retry in ~60 s, and only
        // give up after fail_tolerance consecutive failures (0 = immediately).
        // ZigBee sensors run their own read timing on last_read and are excluded.
        if (result != HTTP_RQT_SUCCESS && had_ok && !current_sensor->flags.data_ok &&
            current_sensor->repeat_read == 0 && current_sensor->type != SENSOR_ZIGBEE) {
          if (current_sensor->fail_count < 255) current_sensor->fail_count++;
          if (current_sensor->fail_count < current_sensor->fail_tolerance) {
            current_sensor->flags.data_ok = 1;
            current_sensor->last_read = (current_sensor->read_interval > 60)
                ? (time + 60 - current_sensor->read_interval) : time;
            DEBUG_PRINTF(F("[SENSOR] #%d read failed (%d/%d), keeping last value, retry in 60s\n"),
                         current_sensor->nr, current_sensor->fail_count, current_sensor->fail_tolerance);
          } else {
            DEBUG_PRINTF(F("[SENSOR] #%d read failed %d times, data invalid\n"),
                         current_sensor->nr, current_sensor->fail_count);
          }
        }
        ulong passed = os.now_tz() - time;
        if (passed > MAX_SENSOR_READ_TIME) {
          // Move to next sensor
          ++current_sensor_it;
          if (current_sensor_it != sensorsMap.end()) {
            current_sensor = current_sensor_it->second;
          } else {
            current_sensor = NULL;
          }
          break;
        }
        sensors_read_this_pass++;
        if (sensors_read_this_pass >= 3 || (millis() - pass_start_ms) > 500UL) {
          ++current_sensor_it;
          if (current_sensor_it != sensorsMap.end()) {
            current_sensor = current_sensor_it->second;
          } else {
            current_sensor = NULL;
          }
          return;
        }
      }
    }
    // Move to next sensor
    ++current_sensor_it;
    if (current_sensor_it != sensorsMap.end()) {
      current_sensor = current_sensor_it->second;
    } else {
      current_sensor = NULL;
    }
  }
}

#if defined(ESP8266) || defined(ESP32)
// read_sensor_adc has been moved to AsbSensor::read in sensor_asb.cpp
// extract function has been moved to sensor_remote.cpp
#endif

// read_sensor_http has been moved to RemoteSensor::read in sensor_remote.cpp

#if defined(ESP8266) || defined(ESP32)
boolean send_rs485_command(uint32_t ip, uint16_t port, uint8_t address, uint16_t reg, uint16_t data, bool isbit) {
  if (ip)
    return send_modbus_rtu_command(ip, port, address, reg, data, isbit);
  return send_i2c_rs485_command(address, reg, data, isbit);
}
#endif

#if defined(OSPI)
// read_sensor_rs485 and send_rs485_command have been moved to UsbRs485Sensor in sensor_usbrs485.cpp
#endif

// read_internal_raspi has been moved to InternalSensor::read in sensor_internal.cpp

/**
 * read a sensor
 */
#include "SensorBase.hpp"

SensorBase* sensor_make_obj(uint type, boolean ip_based) {
  switch (type) {
    // Group sensors
    case SENSOR_GROUP_MIN:
    case SENSOR_GROUP_MAX:
    case SENSOR_GROUP_AVG:
    case SENSOR_GROUP_SUM:
    case SENSOR_GROUP_MEDIAN:
    case SENSOR_GROUP_RANGE:
      return new GroupSensor(type);

    // Substrate moisture computed from a permittivity sensor
    case SENSOR_SUBSTRATE_VWC:
      return new SubstrateSensor(type);

    // Onboard digital inputs (SN1/SN2 active state)
    case SENSOR_ONBOARD_DIGITAL:
      return new InternalSensor(type);

    #if defined(ESP8266) || defined(ESP32) || defined(OSPI)
    case SENSOR_FYTA_MOISTURE:
    case SENSOR_FYTA_TEMPERATURE: {
      FytaSensor *s = new FytaSensor(type);
      return s;
    }
#if defined(ESP32) || defined(OSPI)
    case SENSOR_GARDENA_MOISTURE:
    case SENSOR_GARDENA_TEMPERATURE: {
      GardenaSensor *s = new GardenaSensor(type);
      return s;
    }
#endif
    #endif

    // Analog Sensor Board (ASB) sensors
#if defined(ESP8266) || defined(ESP32)
    case SENSOR_ANALOG_EXTENSION_BOARD:
    case SENSOR_ANALOG_EXTENSION_BOARD_P:
    case SENSOR_SMT50_MOIS:
    case SENSOR_SMT50_TEMP:
    case SENSOR_SMT100_ANALOG_MOIS:
    case SENSOR_SMT100_ANALOG_TEMP:
    case SENSOR_VH400:
    case SENSOR_THERM200:
    case SENSOR_AQUAPLUMB:
    case SENSOR_USERDEF:
    case SENSOR_ANALOG_PIECEWISE:
      return new AsbSensor(type);
#endif

    // Truebner sensors (SENSOR_SMT100_*, SENSOR_TH100_*)
    case SENSOR_SMT100_MOIS:
    case SENSOR_SMT100_TEMP:
    case SENSOR_SMT100_PMTY:
    case SENSOR_TH100_MOIS:
    case SENSOR_TH100_TEMP:
      if (ip_based)
        {
          #if defined(ESP8266) || defined(ESP32) || defined(OSPI)
          return new ModbusRtuSensor(type);
          #else
          return new GenericSensor(type);
          #endif
        }
#if defined(ESP8266) || defined(ESP32)
      if (get_asb_detected_boards() & ASB_I2C_RS485)
        return new RS485I2CSensor(type);
      if (get_asb_detected_boards() & (RS485_TRUEBNER1 | RS485_TRUEBNER2 | RS485_TRUEBNER3 | RS485_TRUEBNER4))
        return new TruebnerRS485Sensor(type);
#elif defined(OSPI)
      // On OSPI, use USB RS485 if available
      if (get_asb_detected_boards() & OSPI_USB_RS485)
        return new UsbRs485Sensor(type);
#endif
      break;

    // Generic RS485 sensor (prefer I2C RS485 if available)
    case SENSOR_MODBUS_RTU:
#if defined(ESP8266) || defined(ESP32)
      if (!ip_based && (get_asb_detected_boards() & ASB_I2C_RS485))
        return new RS485I2CSensor(type);
#endif
      return new ModbusRtuSensor(type); // fallback to existing C implementation
      break;


#if defined(ADS1115) || defined(PCF8591)
    // OSPI analog sensors
    case SENSOR_OSPI_ANALOG:
    case SENSOR_OSPI_ANALOG_P:
    case SENSOR_OSPI_ANALOG_SMT50_MOIS:
    case SENSOR_OSPI_ANALOG_SMT50_TEMP:
#ifdef ADS1115
      return new OspiAds1115Sensor(type);
#else
      return new OspiPcf8591Sensor(type);
#endif
#endif

    // Remote HTTP sensor
    case SENSOR_REMOTE:
      #if defined(ESP8266) || defined(ESP32) || defined(OSPI)
      return new RemoteSensor(type);
      #else
      return new GenericSensor(type);
      #endif

    // MQTT sensor
    case SENSOR_MQTT:
      #if defined(ESP8266) || defined(ESP32) || defined(OSPI)
      return new MqttSensor(type);
      #else
      return new GenericSensor(type);
      #endif

    // Remote JSON sensor
    case SENSOR_REMOTE_JSON:
      #if defined(ESP8266) || defined(ESP32) || defined(OSPI)
      return new RemoteJsonSensor(type);
      #else
      return new GenericSensor(type);
      #endif

    // Zigbee sensors
#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
    case SENSOR_ZIGBEE:
      return new ZigbeeSensor(type);
#endif
    // BLE sensors
#if (defined(OSPI) || defined(ESP32))
    case SENSOR_BLE:
#if defined(OSPI)
      return new OspiBLESensor(type);
#endif
#if defined(ESP32) && defined(OS_ENABLE_BLE)
      return new BLESensor(type);
#endif
#endif
    case SENSOR_FLOW_PULSE:
  return new FlowPulseSensor(type);

    // Internal system sensors
#if defined(ESP8266) || defined(ESP32)
    case SENSOR_FREE_MEMORY:
    case SENSOR_FREE_STORE:
      return new InternalSensor(type);
#endif
#if defined(ESP32) || defined(OSPI)
    case SENSOR_INTERNAL_TEMP:
      return new InternalSensor(type);
#endif

    // Weather sensors
    case SENSOR_WEATHER_TEMP_F:
    case SENSOR_WEATHER_TEMP_C:
    case SENSOR_WEATHER_HUM:
    case SENSOR_WEATHER_PRECIP_IN:
    case SENSOR_WEATHER_PRECIP_MM:
    case SENSOR_WEATHER_WIND_MPH:
    case SENSOR_WEATHER_WIND_KMH:
    case SENSOR_WEATHER_ETO:
    case SENSOR_WEATHER_RADIATION:
      #if defined(ESP8266) || defined(ESP32) || defined(OSPI)
      return new WeatherSensor(type);
      #else
      return new GenericSensor(type);
      #endif
  }
  return new GenericSensor(type);
}

/**
 * @brief Output post-processing shared by all sensor types:
 *        optional linear trim (value = lin_scale * value + lin_offset) and
 *        optional clamping to [clamp_min, clamp_max]. Both are configured
 *        through the upstream-compatible /csn API (scale/offset, min/max).
 */
void sensor_apply_post(SensorBase *sensor) {
  if (!sensor || !sensor->flags.data_ok) return;
  if (sensor->lin_set) {
    sensor->last_data = (double)sensor->lin_scale * sensor->last_data + (double)sensor->lin_offset;
  }
  sensor->flags.clamped_lo = 0;
  sensor->flags.clamped_hi = 0;
  if (sensor->clamp_en && sensor->clamp_max > sensor->clamp_min) {
    if (sensor->last_data < sensor->clamp_min) { sensor->last_data = sensor->clamp_min; sensor->flags.clamped_lo = 1; }
    if (sensor->last_data > sensor->clamp_max) { sensor->last_data = sensor->clamp_max; sensor->flags.clamped_hi = 1; }
  }
}

int read_sensor(SensorBase *sensor, ulong time) {
  if (!sensor) {
    DEBUG_PRINTLN(F("[SENSOR] read_sensor: sensor is NULL!"));
    return HTTP_RQT_NOT_RECEIVED;
  }
  if (!sensor->flags.enable) {
    // DEBUG_PRINTF(F("[SENSOR] read_sensor #%d: disabled\n"), sensor->nr);
    return HTTP_RQT_NOT_RECEIVED;
  }

  int result = sensor->read(time);
  /*
  const char *result_str = "?";
  switch(result) {
    case HTTP_RQT_SUCCESS: result_str = "SUCCESS"; break;
    case HTTP_RQT_NOT_RECEIVED: result_str = "NOT_RECEIVED"; break;
    case HTTP_RQT_TIMEOUT: result_str = "TIMEOUT"; break;
    case HTTP_RQT_CONNECT_ERR: result_str = "CONNECT_ERR"; break;
    default: result_str = "UNKNOWN"; break;
  }
  // Suppress routine NOT_RECEIVED noise for ZigBee sensors: they return
  // NOT_RECEIVED while passively waiting for a device report or rejoining,
  // which is entirely normal and not an error worth logging every interval.
  if (result != HTTP_RQT_NOT_RECEIVED || sensor->type != SENSOR_ZIGBEE) {
    DEBUG_PRINTF(F("[SENSOR] read #%d result=%s (=%d)\n"), sensor->nr, result_str, result);
  }*/
  return result;
}

/**
 * @brief Update group values
 *
 */
void sensor_update_groups() {
  ulong time = os.now_tz();

  for (auto &kv : sensorsMap) {
    SensorBase *sensor = kv.second;
    if (!sensor_isgroup(sensor)) continue;
    if (time >= sensor->last_read + sensor->read_interval) {
      // GroupSensor::read() implements MIN/MAX/AVG/SUM/MEDIAN/RANGE over
      // the members (member->group == this group's target).
      sensor->read(time);
      sensor->last_read = time;
      sensor_apply_post(sensor);
      sensorlog_add(LOG_STD, sensor, time);
    }
  }
}

/**
 * @brief Set SMT100 Sensor address
 *
 * @param sensor
 * @return int
 */
int set_sensor_address(SensorBase *sensor, uint8_t new_address, uint8_t from_address) {
  if (!sensor) return HTTP_RQT_NOT_RECEIVED;
  return sensor->setAddressFrom(from_address, new_address);
}

int find_sensor_address(SensorBase *sensor, uint8_t from_address, uint8_t *address) {
  if (!sensor) return HTTP_RQT_NOT_RECEIVED;
  return sensor->findAddress(from_address, address);
}

double calc_linear(ProgSensorAdjust *p, double sensorData) {
  //   min max  factor1 factor2
  //   10..90 -> 5..1 factor1 > factor2
  //    a   b    c  d
  //   (b-sensorData) / (b-a) * (c-d) + d
  //
  //   10..90 -> 1..5 factor1 < factor2
  //    a   b    c  d
  //   (sensorData-a) / (b-a) * (d-c) + c

  // Limit to min/max:
  if (sensorData < p->min) sensorData = p->min;
  if (sensorData > p->max) sensorData = p->max;

  // Calculate:
  double div = (p->max - p->min);
  if (abs(div) < 0.00001) return 0;

  if (p->factor1 > p->factor2) {  // invers scaling factor:
    return (p->max - sensorData) / div * (p->factor1 - p->factor2) + p->factor2;
  } else {  // upscaling factor:
    return (sensorData - p->min) / div * (p->factor2 - p->factor1) + p->factor1;
  }
}

double calc_digital_min(ProgSensorAdjust *p, double sensorData) {
  return sensorData <= p->min ? p->factor1 : p->factor2;
}

double calc_digital_max(ProgSensorAdjust *p, double sensorData) {
  return sensorData >= p->max ? p->factor2 : p->factor1;
}

double calc_digital_minmax(ProgSensorAdjust *p, double sensorData) {
  if (sensorData <= p->min) return p->factor1;
  if (sensorData >= p->max) return p->factor1;
  return p->factor2;
}

static double clamp_adjust_factor(double factor) {
  if (factor < 0.0) return 0.0;
  if (factor > 2.0) return 2.0;
  return factor;
}

static bool prog_adjust_sensor_is_stale(ProgSensorAdjust *p, SensorBase *sensor, ulong now) {
  if (!p || !sensor || p->stale_timeout == 0) return false;

  ulong base_time = sensor->last_read ? sensor->last_read : os.powerup_lasttime;
  if (base_time == 0) return false;

  return (long)(now - base_time) >= (long)p->stale_timeout;
}

static double calc_sensor_watering_for_sensor(ProgSensorAdjust *p, SensorBase *sensor,
                                              bool *stale_active = nullptr,
                                              bool *fallback_used = nullptr) {
  if (stale_active) *stale_active = false;
  if (fallback_used) *fallback_used = false;
  if (!p || !sensor || !sensor->flags.enable) return 1.0;

  bool stale = prog_adjust_sensor_is_stale(p, sensor, os.now_tz());
  if (stale_active) *stale_active = stale;

  if (stale) {
    if (p->stale_policy == PROG_STALE_DISABLE) {
      if (fallback_used) *fallback_used = true;
      return 1.0;
    }
    if (p->stale_policy == PROG_STALE_FALLBACK) {
      if (fallback_used) *fallback_used = true;
      return clamp_adjust_factor(p->stale_fallback);
    }
  }

  if (!sensor->flags.data_ok) return 1.0;
  return calc_sensor_watering_int(p, sensor->last_data);
}

bool prog_adjust_is_stale(ProgSensorAdjust *p) {
  if (!p) return false;
  return prog_adjust_sensor_is_stale(p, sensor_by_nr(p->sensor), os.now_tz());
}

bool prog_adjust_uses_fallback(ProgSensorAdjust *p) {
  if (!p) return false;
  bool stale_active = false;
  bool fallback_used = false;
  calc_sensor_watering_for_sensor(p, sensor_by_nr(p->sensor), &stale_active, &fallback_used);
  return stale_active && fallback_used;
}

/**
 * @brief calculate adjustment
 *
 * @param prog
 * @return double
 */
double calc_sensor_watering(uint prog) {
  double result = 1;

  for (auto &kv : progSensorAdjustsMap) {
    ProgSensorAdjust *p = kv.second;
    if (!p) continue;
    if (p->prog - 1 == prog) {
      SensorBase *sensor = sensor_by_nr(p->sensor);
      result = result * calc_sensor_watering_for_sensor(p, sensor);
    }
  }
  if (result < 0.0) result = 0.0;
  if (result > 20.0)  // Factor 20 is a huge value!
    result = 20.0;
  return result;
}

double calc_sensor_watering_int(ProgSensorAdjust *p, double sensorData) {
  double res = 0;
  if (!p) return res;
  switch (p->type) {
    case PROG_NONE:
      res = 1;
      break;
    case PROG_LINEAR:
      res = calc_linear(p, sensorData);
      break;
    case PROG_DIGITAL_MIN:
      res = calc_digital_min(p, sensorData);
      break;
    case PROG_DIGITAL_MAX:
      res = calc_digital_max(p, sensorData);
      break;
    case PROG_DIGITAL_MINMAX:
      res = calc_digital_minmax(p, sensorData);
      break;
    case PROG_PIECEWISE:
      res = compat_prog_adjust_piecewise(p, sensorData);
      break;
    default:
      res = 0;
  }
  return res;
}

// ProgSensorAdjust JSON serialization methods
void ProgSensorAdjust::toJson(ArduinoJson::JsonObject obj) const {
  obj[F("nr")] = nr;
  obj[F("type")] = type;
  obj[F("sensor")] = sensor;
  obj[F("prog")] = prog;
  obj[F("factor1")] = factor1;
  obj[F("factor2")] = factor2;
  obj[F("min")] = min;
  obj[F("max")] = max;
  obj[F("stale_timeout")] = stale_timeout;
  obj[F("stale_policy")] = stale_policy;
  obj[F("stale_fallback")] = stale_fallback;
  obj[F("order")] = order;
  obj[F("name")] = getName();
  if (pw_n && pw_points) {
    ArduinoJson::JsonArray arr = obj[F("points")].to<ArduinoJson::JsonArray>();
    for (uint8_t i = 0; i < pw_n; i++) {
      ArduinoJson::JsonArray pt = arr.add<ArduinoJson::JsonArray>();
      pt.add(pw_points[i].x);
      pt.add(pw_points[i].y);
    }
  }
}

void ProgSensorAdjust::fromJson(ArduinoJson::JsonVariantConst obj) {
  nr = obj[F("nr")] | 0;
  type = obj[F("type")] | 0;
  sensor = obj[F("sensor")] | 0;
  prog = obj[F("prog")] | 0;
  factor1 = obj[F("factor1")] | 0.0;
  factor2 = obj[F("factor2")] | 0.0;
  min = obj[F("min")] | 0.0;
  max = obj[F("max")] | 0.0;
  stale_timeout = obj[F("stale_timeout")] | 0;
  stale_policy = obj[F("stale_policy")] | PROG_STALE_LAST_VALUE;
  if (stale_policy > PROG_STALE_FALLBACK) stale_policy = PROG_STALE_LAST_VALUE;
  stale_fallback = clamp_adjust_factor(obj[F("stale_fallback")] | 1.0);
  order = obj[F("order")] | order;
  
  setName(obj[F("name")] | "");

  // Piecewise points (absent key clears them: an edit through the classic
  // /sb API redefines the adjustment by min/max/factor1/factor2 only).
  SensorPoint_t pts[SENSOR_MAX_POINTS];
  uint8_t n = 0;
  if (obj.containsKey(F("points"))) {
    ArduinoJson::JsonArrayConst arr = obj[F("points")].as<ArduinoJson::JsonArrayConst>();
    for (ArduinoJson::JsonVariantConst v : arr) {
      if (n >= SENSOR_MAX_POINTS) break;
      ArduinoJson::JsonArrayConst pt = v.as<ArduinoJson::JsonArrayConst>();
      if (pt.size() < 2) continue;
      pts[n].x = pt[0].as<float>();
      pts[n].y = pt[1].as<float>();
      n++;
    }
  }
  setPoints(pts, n);
  if (type == PROG_PIECEWISE && pw_n < 2) type = PROG_NONE;
}

/**
 * @brief calculate adjustment
 *
 * @param nr
 * @return double
 */
double calc_sensor_watering_by_nr(uint nr) {
  double result = 1;
  
  auto it = progSensorAdjustsMap.find(nr);
  if (it != progSensorAdjustsMap.end()) {
    ProgSensorAdjust *p = it->second;
    if (p) {
      SensorBase *sensor = sensor_by_nr(p->sensor);
      result = result * calc_sensor_watering_for_sensor(p, sensor);
    }
  }

  return result;
}

/**
 * @brief Define or update a program sensor adjustment from JSON configuration
 * @param json JsonDocument containing prog adjustment configuration
 * @param save if true, save to file after update (default: true)
 * @return HTTP_RQT_SUCCESS on success, HTTP_RQT_NOT_RECEIVED on error
 */
int prog_adjust_define(ArduinoJson::JsonVariantConst json, bool save) {
  if (!json.containsKey("nr")) {
    return HTTP_RQT_NOT_RECEIVED;
  }
  
  uint nr = json["nr"];
  if (nr == 0) return HTTP_RQT_NOT_RECEIVED;
  
  // DEBUG_PRINTLN(F("prog_adjust_define"));
  
  // Check if type is 0 (delete request)
  if (json.containsKey("type") && json["type"].as<uint>() == 0) {
    return prog_adjust_delete(nr);
  }
  
  // Check if already exists
  auto it = progSensorAdjustsMap.find(nr);
  ProgSensorAdjust *p = nullptr;
  
  if (it != progSensorAdjustsMap.end()) {
    // Update existing
    p = it->second;
    p->fromJson(json);
  } else {
    // Reject a new entry when the filesystem is too full to store it safely (#295)
    if (!config_space_for_new_entry(PROG_SENSOR_FILENAME)) {
      return HTTP_RQT_NOT_ENOUGH_SPACE;
    }
    // Create new
    p = new ProgSensorAdjust;
    p->fromJson(json);
    
    // Validate required fields
    if (p->nr == 0 || p->type == 0) {
      delete p;
      return HTTP_RQT_NOT_RECEIVED;
    }
    
    progSensorAdjustsMap[nr] = p;
  }
  
  if (save) {
    prog_adjust_save();
  }
  return HTTP_RQT_SUCCESS;
}

/**
 * @brief Legacy interface - define a program sensor adjustment with individual parameters
 * @deprecated Use prog_adjust_define(JsonVariantConst, bool) instead
 */
int prog_adjust_define(uint nr, uint type, uint sensor, uint prog,
                       double factor1, double factor2, double min, double max, char * name) {
  // Convert to JSON and call new implementation
  ArduinoJson::JsonDocument doc;
  ArduinoJson::JsonObject obj = doc.to<ArduinoJson::JsonObject>();
  
  obj["nr"] = nr;
  obj["type"] = type;
  obj["sensor"] = sensor;
  obj["prog"] = prog;
  obj["factor1"] = factor1;
  obj["factor2"] = factor2;
  obj["min"] = min;
  obj["max"] = max;
  obj["stale_timeout"] = 0;
  obj["stale_policy"] = PROG_STALE_LAST_VALUE;
  obj["stale_fallback"] = 1.0;
  if (name && name[0] != 0) {
    obj["name"] = name;
  }
  
  return prog_adjust_define(obj, true);
}

int prog_adjust_delete(uint nr, bool save_now) {
  auto it = progSensorAdjustsMap.find(nr);
  if (it != progSensorAdjustsMap.end()) {
    delete it->second;
    progSensorAdjustsMap.erase(it);
    if (save_now) prog_adjust_save();
    return HTTP_RQT_SUCCESS;
  }
  return HTTP_RQT_NOT_RECEIVED;
}

void prog_adjust_save() {
  if (!apiInit) return;

  // DEBUG_PRINTLN(F("prog_adjust_save"));

  ensureConfigSpace();  // config takes priority over old logs on a full FS (#293)

  const char *tmpfile = PROG_SENSOR_FILENAME ".tmp";
  const char *bakfile = PROG_SENSOR_FILENAME ".bak";

  // Create JSON document
  ArduinoJson::JsonDocument doc;
  ArduinoJson::JsonArray array = doc.to<ArduinoJson::JsonArray>();

  // Serialize all prog sensor adjusts
  size_t expected = 0;
  for (auto &kv : progSensorAdjustsMap) {
    ProgSensorAdjust *pa = kv.second;
    if (pa) {
      ArduinoJson::JsonObject obj = array.add<ArduinoJson::JsonObject>();
      pa->toJson(obj);
      expected++;
    }
  }

  // Abort if the document could not be built completely (out of memory) so a
  // truncated write never clobbers the existing good file (cf. #263).
  if (doc.overflowed() || array.size() != expected) {
    DEBUG_PRINTLN(F("prog_adjust_save: JSON build overflowed, keeping previous file"));
    return;
  }

  // Write to a temp file first, validate, then atomically swap.
  if (file_exists(tmpfile)) remove_file(tmpfile);
  size_t written = 0;
  {
    FileWriter writer(tmpfile);
    written = ArduinoJson::serializeJson(doc, writer);
  }

  if (written < 2 || file_size(tmpfile) != written) {
    DEBUG_PRINTLN(F("prog_adjust_save: serialization failed, keeping previous file"));
    remove_file(tmpfile);
    return;
  }

  if (file_exists(PROG_SENSOR_FILENAME)) {
    if (file_exists(bakfile)) remove_file(bakfile);
    rename_file(PROG_SENSOR_FILENAME, bakfile);
  }
  if (!rename_file(tmpfile, PROG_SENSOR_FILENAME)) {
    if (file_exists(PROG_SENSOR_FILENAME)) remove_file(PROG_SENSOR_FILENAME);
    if (!rename_file(tmpfile, PROG_SENSOR_FILENAME)) {
      DEBUG_PRINTLN(F("prog_adjust_save: rename failed, restoring backup"));
      if (file_exists(bakfile)) rename_file(bakfile, PROG_SENSOR_FILENAME);
      remove_file(tmpfile);
    }
  }
}

// Parse a prog-adjust JSON file into progSensorAdjustsMap. Returns false if the
// file is missing or contains invalid/corrupt JSON.
static bool prog_adjust_load_file(const char *fn) {
  if (!file_exists(fn)) return false;

  FileReader reader(fn);
  ArduinoJson::JsonDocument doc;
  ArduinoJson::DeserializationError error = ArduinoJson::deserializeJson(doc, reader);

  if (error) {
    DEBUG_PRINT(F("prog_adjust_load deserializeJson() failed: "));
    DEBUG_PRINTLN(error.c_str());
    return false;
  }

  if (!doc.is<ArduinoJson::JsonArray>()) {
    DEBUG_PRINTLN(F("prog_adjust JSON is not an array"));
    return false;
  }

  ArduinoJson::JsonArray array = doc.as<ArduinoJson::JsonArray>();
  for (ArduinoJson::JsonVariantConst v : array) {
    ProgSensorAdjust *pa = new ProgSensorAdjust;
    pa->fromJson(v);

    // Skip invalid entries
    if (!pa->nr || !pa->type) {
      delete pa;
      continue;
    }

    progSensorAdjustsMap[pa->nr] = pa;
  }
  return true;
}

void prog_adjust_load() {
  // DEBUG_PRINTLN(F("prog_adjust_load"));

  // Clean up existing map
  for (auto &kv : progSensorAdjustsMap) {
    delete kv.second;
  }
  progSensorAdjustsMap.clear();

  if (prog_adjust_load_file(PROG_SENSOR_FILENAME)) return;

  // Primary missing or corrupt: try to recover from the backup before giving up.
  for (auto &kv : progSensorAdjustsMap) delete kv.second;
  progSensorAdjustsMap.clear();

  if (prog_adjust_load_file(PROG_SENSOR_FILENAME ".bak")) {
    DEBUG_PRINTLN(F("prog_adjust_load: recovered from backup"));
    prog_adjust_save();
    return;
  }

  if (!file_exists(PROG_SENSOR_FILENAME) && !file_exists(PROG_SENSOR_FILENAME ".bak")) {
    DEBUG_PRINTLN(F("No prog_adjust data found"));
  }
}

uint prog_adjust_count() {
  return progSensorAdjustsMap.size();
}

ProgSensorAdjust *prog_adjust_by_nr(uint nr) {
  auto it = progSensorAdjustsMap.find(nr);
  if (it != progSensorAdjustsMap.end()) {
    return it->second;
  }
  return NULL;
}

ProgSensorAdjust *prog_adjust_by_idx(uint idx) {
  if (idx >= progSensorAdjustsMap.size()) return NULL;
  
  auto it = progSensorAdjustsMap.begin();
  std::advance(it, idx);
  return it->second;
}

#if defined(ESP8266)
ulong diskFree(ulong exact_below) {
  // cached (utils.cpp): LittleFS.info() walks the whole filesystem (~150 ms),
  // and sensorlog_add() asks twice per log entry
  return (ulong)fs_free_bytes(exact_below);
}
#elif defined(ESP32)
ulong diskFree(ulong exact_below) {
  return (ulong)fs_free_bytes(exact_below);
}
#elif defined(OSPI)
ulong diskFree(ulong exact_below) {
  (void)exact_below;
  struct statvfs stat;
  if (statvfs("/", &stat) == 0) {
    return (ulong)stat.f_bavail * stat.f_bsize;
  }
  return 0;
}
#endif

#if defined(ESP8266) || defined(ESP32) || defined(OSPI)
bool checkDiskFree() {
  if (diskFree(MIN_DISK_FREE) < MIN_DISK_FREE) {
    DEBUG_PRINT(F("fs has low space!"));
    return false;
  }
  return true;
}

// Ensure there is enough free space for a configuration save. On the
// space-constrained ESP8266 LittleFS the sensor logs and the configuration
// files (sensors/monitors/adjustments) share one small partition. When the
// logs fill the filesystem a config save can fail (its temp file cannot be
// written) so the user's change is silently lost - and an interrupted rewrite
// under ENOSPC can even drop existing config (#293). Configuration data is far
// more valuable than the oldest, disposable log history, so free space by
// trimming the inactive (older) log ring files before the save. Removing
// getlogfile2() keeps all current log data (getlogfile()) intact and only drops
// the oldest half of the ring. Oldest/least-granular history goes first. If the
// current (active) ring alone still fills the partition, a last-resort pass also
// drops current rings (least-valuable first) so a full-device restore can still
// create its sensors instead of failing with "not enough space".
void ensureConfigSpace(bool drop_current) {
  if (diskFree(CONFIG_HEADROOM) >= CONFIG_HEADROOM) return;
  const uint8_t order[] = { LOG_MONTH, LOG_WEEK, LOG_STD };
  for (uint8_t i = 0; i < 3 && diskFree(CONFIG_HEADROOM) < CONFIG_HEADROOM; i++) {
    const char *fn = getlogfile2(order[i]);
    if (fn && fn[0] && file_exists(fn)) {
      DEBUG_PRINT(F("ensureConfigSpace: trimming old log "));
      DEBUG_PRINTLN(fn);
      remove_file(fn);
    }
  }

  // Last resort: the inactive half-rings are gone but the filesystem is still
  // critically full — i.e. the *current* (active) log ring alone fills the
  // partition (12 chatty sensors + many monitors). Without this a restore of
  // all sensors keeps failing with "not enough space" on a full device. Losing
  // config data is worse than losing recent, regenerable log history, so drop
  // the current ring too. Order preserves the most valuable data longest: the
  // high-resolution std log (regenerates fastest) goes first, the long-term
  // monthly aggregate last.
  // Not for routine saves (hourly sensor_save, per-read flow meter save): on a
  // full ESP8266 filesystem they wiped the current std log every hour, so the
  // charts never showed more than ~1 h. The atomic save keeps the old config
  // file if the temp file cannot be written, so skipping this is safe.
  if (drop_current && diskFree(CONFIG_HEADROOM) < CONFIG_HEADROOM) {
    const uint8_t last_order[] = { LOG_STD, LOG_WEEK, LOG_MONTH };
    for (uint8_t i = 0; i < 3 && diskFree(CONFIG_HEADROOM) < CONFIG_HEADROOM; i++) {
      const char *fn = getlogfile(last_order[i]);
      if (fn && fn[0] && file_exists(fn)) {
        DEBUG_PRINT(F("ensureConfigSpace: trimming current log "));
        DEBUG_PRINTLN(fn);
        remove_file(fn);
      }
    }
  }
}

// Floor for the sensor logs: on the large filesystems (OS4 Pro external
// 16 MB flash, OSPi SD card) the rings must leave room for the on-device UI
// (ui_local.cpp) and config saves; small filesystems keep a 64 KB floor.
ulong logSpaceFloor() {
#if defined(ESP32)
  return (fs_total_bytes() >= LOG_SPACE_LARGE_FS) ? LOG_SPACE_FLOOR_LARGE : LOG_SPACE_FLOOR_SMALL;
#elif defined(OSPI)
  return LOG_SPACE_FLOOR_LARGE;
#else
  return LOG_SPACE_FLOOR_SMALL;
#endif
}

// Called before every log append. Trims the inactive half-rings (oldest data,
// least granular first) and, if that is not enough, the active ring of the
// log that is about to be written, so the logs can never squeeze the UI or
// the configuration off the filesystem. Cheap when there is room: one
// LittleFS/statvfs query.
void ensureLogSpace(uint8_t log) {
  const ulong floor_bytes = logSpaceFloor();
  if (diskFree(floor_bytes) >= floor_bytes) return;
  const uint8_t order[] = { LOG_MONTH, LOG_WEEK, LOG_STD };
  for (uint8_t i = 0; i < 3 && diskFree(floor_bytes) < floor_bytes; i++) {
    const char *fn = getlogfile2(order[i]);
    if (fn && fn[0] && file_exists(fn)) {
      DEBUG_PRINT(F("ensureLogSpace: trimming old log "));
      DEBUG_PRINTLN(fn);
      remove_file(fn);
    }
  }
  if (diskFree(floor_bytes) < floor_bytes) {
    // The active ring of this log is rotated away: the entry is written into a
    // fresh file, the full one is dropped (same effect as reaching MAX_LOG_SIZE).
    const char *fn = getlogfile(log);
    if (fn && fn[0] && file_exists(fn)) {
      DEBUG_PRINT(F("ensureLogSpace: dropping full log "));
      DEBUG_PRINTLN(fn);
      remove_file(fn);
    }
  }
}
#endif

// Guard against silently losing a user's new configuration entry when the
// (small, log-shared) filesystem is full (#295). Before creating a new sensor,
// monitor, program adjustment or program, verify there is room to rewrite the
// affected config file (the atomic save writes a full temp copy) plus a safety
// margin. Old disposable log rings are trimmed first. When space is
// insufficient the caller rejects the request and reports it to the user
// instead of writing a truncated/failed config.
bool config_space_for_new_entry(const char *cfgfile) {
#if defined(ESP8266) || defined(ESP32) || defined(OSPI)
  ensureConfigSpace();  // reclaim space from old logs first
  ulong need = MIN_DISK_FREE;  // safety margin for the atomic save
  if (cfgfile && cfgfile[0] && file_exists(cfgfile))
    need += file_size(cfgfile);  // the save rewrites the whole file into a temp copy
  return diskFree(need) >= need;
#else
  (void)cfgfile;
  return true;
#endif
}

// SensorBase default emitJson implementation
void SensorBase::emitJson(BufferFiller& bfill) const {
  ArduinoJson::JsonDocument *doc = new (std::nothrow) ArduinoJson::JsonDocument();
  if (!doc) {
    // Last-resort payload to keep the JSON stream valid under memory pressure.
    bfill.emit_p(PSTR("{\"nr\":$D,\"type\":$D}"), nr, type);
    return;
  }
  ArduinoJson::JsonObject obj = doc->to<ArduinoJson::JsonObject>();
  toJson(obj);

  // Temperature conversion removed — now handled by client app

  // Serialize direkt in den Zielbuffer (vermeidet Heap-String-Allokationen)
  const size_t cap = bfill.avail() + 1; // +1 für Nullterminator
  char* out = bfill.cursor();
  const size_t written = ArduinoJson::serializeJson(*doc, out, cap);
  bfill.advance(written);
  delete doc;
}

// SensorBase default implementation for getUnitId()
// Most sensor types override this method with their own implementation
unsigned char SensorBase::getUnitId() const {
  // Default fallback for unknown types
  // Group sensors have their own override in GroupSensor class
  return assigned_unitid;
}

const char* SensorBase::getUnit() const {
  int unitid = getUnitId();
  if (unitid == UNIT_USERDEF) return getUserdefUnit();
  if (unitid < 0 || unitid >= MAX_SENSOR_UNITNAMES)
    return sensor_unitNames[0];
  return sensor_unitNames[unitid];
}

// Wrapper functions for backward compatibility
const char *getSensorUnit(int unitid) {
  if (unitid == UNIT_USERDEF) return "?";
  if (unitid < 0 || unitid >= MAX_SENSOR_UNITNAMES)
    return sensor_unitNames[0];
  return sensor_unitNames[unitid];
}

const char *getSensorUnit(SensorBase *sensor) {
  if (!sensor) return sensor_unitNames[0];
  return sensor->getUnit();
}

boolean sensor_isgroup(const SensorBase *sensor) {
  if (!sensor) return false;

  switch (sensor->type) {
    case SENSOR_GROUP_MIN:
    case SENSOR_GROUP_MAX:
    case SENSOR_GROUP_AVG:
    case SENSOR_GROUP_SUM:
    case SENSOR_GROUP_MEDIAN:
    case SENSOR_GROUP_RANGE:
      return true;

    default:
      return false;
  }
}

// Static type-to-unit-id lookup — avoids allocating a sensor object on the stack.
// Mirrors the getUnitId() overrides in each sensor subclass.
unsigned char getSensorUnitId(int type) {
  switch (type) {
    // Truebner / TH100 RS485 Modbus
    case SENSOR_SMT100_MOIS:       return UNIT_PERCENT;
    case SENSOR_SMT100_TEMP:       return UNIT_DEGREE;
    case SENSOR_SMT100_PMTY:       return UNIT_DK;
    case SENSOR_TH100_MOIS:        return UNIT_HUM_PERCENT;
    case SENSOR_TH100_TEMP:        return UNIT_DEGREE;
    // ASB analog extension board
    case SENSOR_ANALOG_EXTENSION_BOARD:   return UNIT_VOLT;
    case SENSOR_ANALOG_EXTENSION_BOARD_P: return UNIT_LEVEL;
    case SENSOR_SMT50_MOIS:        return UNIT_PERCENT;
    case SENSOR_SMT50_TEMP:        return UNIT_DEGREE;
    case SENSOR_SMT100_ANALOG_MOIS: return UNIT_PERCENT;
    case SENSOR_SMT100_ANALOG_TEMP: return UNIT_DEGREE;
    case SENSOR_SUBSTRATE_VWC:     return UNIT_PERCENT;
    case SENSOR_VH400:             return UNIT_PERCENT;
    case SENSOR_THERM200:          return UNIT_DEGREE;
    case SENSOR_AQUAPLUMB:         return UNIT_PERCENT;
    case SENSOR_USERDEF:           return UNIT_USERDEF;
    case SENSOR_ANALOG_PIECEWISE:  return UNIT_USERDEF;
    // OSPi ADC
    case SENSOR_OSPI_ANALOG:       return UNIT_VOLT;
    case SENSOR_OSPI_ANALOG_P:     return UNIT_PERCENT;
    case SENSOR_OSPI_ANALOG_SMT50_MOIS: return UNIT_PERCENT;
    case SENSOR_OSPI_ANALOG_SMT50_TEMP: return UNIT_DEGREE;
    // Internal / system
    case SENSOR_INTERNAL_TEMP:     return UNIT_DEGREE;
    case SENSOR_ONBOARD_DIGITAL:   return UNIT_NONE;
    case SENSOR_FREE_MEMORY:       return UNIT_USERDEF;
    case SENSOR_FREE_STORE:        return UNIT_USERDEF;
    // FYTA
    case SENSOR_FYTA_MOISTURE:     return UNIT_PERCENT;
    case SENSOR_FYTA_TEMPERATURE:  return UNIT_DEGREE;
  #if defined(ESP32) || defined(OSPI)
    // Gardena
    case SENSOR_GARDENA_MOISTURE:  return UNIT_PERCENT;
    case SENSOR_GARDENA_TEMPERATURE:return UNIT_DEGREE;
  #endif
    // Weather
    case SENSOR_WEATHER_TEMP_F:    return UNIT_FAHRENHEIT;
    case SENSOR_WEATHER_TEMP_C:    return UNIT_DEGREE;
    case SENSOR_WEATHER_HUM:       return UNIT_HUM_PERCENT;
    case SENSOR_WEATHER_PRECIP_IN: return UNIT_INCH;
    case SENSOR_WEATHER_PRECIP_MM: return UNIT_MM;
    case SENSOR_WEATHER_WIND_MPH:  return UNIT_MPH;
    case SENSOR_WEATHER_WIND_KMH:  return UNIT_KMH;
    // Variable-unit or runtime-determined types
    case SENSOR_MQTT:
    case SENSOR_REMOTE_JSON:
    case SENSOR_REMOTE:
    case SENSOR_MODBUS_RTU:
    case SENSOR_BLE:
    case SENSOR_ZIGBEE:
    case SENSOR_FLOW_PULSE:
    default:                       return UNIT_USERDEF;
  }
}

unsigned char getSensorUnitId(SensorBase *sensor) {
  if (!sensor) return UNIT_NONE;
  return sensor->getUnitId();
}

/**
 * @brief Write data to influx db
 * 
 * @param sensor 
 * @param log 
 */
void add_influx_data(SensorBase *sensor) {
#if defined(DISABLE_INFLUXDB)
  (void)sensor;
  return;
#else
  if (!os.influxdb.isEnabled() || !sensor)
    return;

  // Common setup (shared by all platforms)
  char devname_safe[64];
  char sensor_name_safe[64];
  char unit_safe[16];

  devname_safe[0] = '\0';
  sensor_name_safe[0] = '\0';
  unit_safe[0] = '\0';

  os.sopt_load(SOPT_DEVICE_NAME, tmp_buffer);
  SAFE_STRNCPY(devname_safe, tmp_buffer, sizeof(devname_safe));
  SAFE_STRNCPY(sensor_name_safe, sensor->getName(), sizeof(sensor_name_safe));
  const char* unit = getSensorUnit(sensor);
  if (unit) {
    SAFE_STRNCPY(unit_safe, unit, sizeof(unit_safe));
  }

  char devesc[128], nameesc[64], unitesc[32];
  OSInfluxDB::influx_escape(devesc, sizeof(devesc), devname_safe);
  OSInfluxDB::influx_escape(nameesc, sizeof(nameesc), sensor_name_safe);
  OSInfluxDB::influx_escape(unitesc, sizeof(unitesc), unit_safe);
  char tags[256];
  snprintf(tags, sizeof(tags), "devicename=%s,nr=%d,name=%s,unit=%s",
           devesc, (int)sensor->nr, nameesc, unitesc);
  char fields[64];
  snprintf(fields, sizeof(fields), "native_data=%lui,data=%.2f",
           (unsigned long)sensor->last_native_data, sensor->last_data);
  os.influxdb.write_influx_line("analogsensor", tags, fields);

#endif // DISABLE_INFLUXDB
}


//Value Monitoring

/**
 * @brief Serialize Monitor to JSON
 */
void Monitor::toJson(ArduinoJson::JsonObject obj) const {
  obj[F("nr")] = nr;
  obj[F("type")] = type;
  obj[F("sensor")] = sensor;
  obj[F("prog")] = prog;
  obj[F("zone")] = zone;
  obj[F("active")] = active;
  obj[F("time")] = time;
  obj[F("name")] = getName();
  obj[F("maxRuntime")] = maxRuntime;
  obj[F("prio")] = prio;
  obj[F("reset_seconds")] = reset_seconds;
  obj[F("output_mode")] = output_mode;
  obj[F("stale_timeout")] = stale_timeout;
  obj[F("failsafe_active")] = failsafe_active;
  obj[F("order")] = order;
  obj[F("show")] = show;
  // Serialize Monitor_Union based on type
  ArduinoJson::JsonObject mObj = obj[F("m")].to<ArduinoJson::JsonObject>();
  switch(type) {
    case MONITOR_MIN:
    case MONITOR_MAX:
      mObj[F("value1")] = m.minmax.value1;
      mObj[F("value2")] = m.minmax.value2;
      break;
    case MONITOR_SENSOR12:
      mObj[F("sensor12")] = m.sensor12.sensor12;
      mObj[F("invers")] = m.sensor12.invers;
      break;
    case MONITOR_SET_SENSOR12:
      mObj[F("monitor")] = m.set_sensor12.monitor;
      mObj[F("sensor12")] = m.set_sensor12.sensor12;
      break;
    case MONITOR_SET_MASTER:
      mObj[F("monitor")] = m.set_master.monitor;
      mObj[F("master")] = m.set_master.master;
      break;
    case MONITOR_AND:
    case MONITOR_OR:
    case MONITOR_XOR:
      mObj[F("monitor1")] = m.andorxor.monitor1;
      mObj[F("monitor2")] = m.andorxor.monitor2;
      mObj[F("monitor3")] = m.andorxor.monitor3;
      mObj[F("monitor4")] = m.andorxor.monitor4;
      mObj[F("invers1")] = m.andorxor.invers1;
      mObj[F("invers2")] = m.andorxor.invers2;
      mObj[F("invers3")] = m.andorxor.invers3;
      mObj[F("invers4")] = m.andorxor.invers4;
      break;
    case MONITOR_NOT:
      mObj[F("monitor")] = m.mnot.monitor;
      break;
    case MONITOR_TIME:
      mObj[F("time_from")] = m.mtime.time_from;
      mObj[F("time_to")] = m.mtime.time_to;
      mObj[F("weekdays")] = m.mtime.weekdays;
      break;
    case MONITOR_REMOTE:
      mObj[F("rmonitor")] = m.remote.rmonitor;
      mObj[F("ip")] = m.remote.ip;
      mObj[F("port")] = m.remote.port;
      break;
  }
}

/**
 * @brief Deserialize Monitor from JSON
 */
void Monitor::fromJson(ArduinoJson::JsonVariantConst obj) {
  nr = obj[F("nr")] | 0;
  type = obj[F("type")] | 0;
  sensor = obj[F("sensor")] | 0;
  prog = obj[F("prog")] | 0;
  zone = obj[F("zone")] | 0;
  active = obj[F("active")] | false;
  time = obj[F("time")] | 0;
  setName(obj[F("name")] | "");
  maxRuntime = obj[F("maxRuntime")] | 0;
  prio = obj[F("prio")] | 0;
  reset_seconds = obj[F("reset_seconds")] | 0;
  output_mode = obj[F("output_mode")] | 0;
  stale_timeout = obj[F("stale_timeout")] | 0;
  failsafe_active = obj[F("failsafe_active")] | 0;
  order = obj[F("order")] | order;
  show = obj[F("show")] | 1;
  reset_time = 0;
  
  // Deserialize Monitor_Union based on type
  memset(&m, 0, sizeof(Monitor_Union_t));
  ArduinoJson::JsonVariantConst mVar = obj[F("m")];
  if (!mVar.isNull()) {
    switch(type) {
      case MONITOR_MIN:
      case MONITOR_MAX:
        m.minmax.value1 = mVar[F("value1")] | 0.0;
        m.minmax.value2 = mVar[F("value2")] | 0.0;
        break;
      case MONITOR_SENSOR12:
        m.sensor12.sensor12 = mVar[F("sensor12")] | 0;
        m.sensor12.invers = mVar[F("invers")] | false;
        break;
      case MONITOR_SET_SENSOR12:
        m.set_sensor12.monitor = mVar[F("monitor")] | 0;
        m.set_sensor12.sensor12 = mVar[F("sensor12")] | 0;
        break;
      case MONITOR_SET_MASTER:
        m.set_master.monitor = mVar[F("monitor")] | 0;
        m.set_master.master = mVar[F("master")] | 0;
        break;
      case MONITOR_AND:
      case MONITOR_OR:
      case MONITOR_XOR:
        m.andorxor.monitor1 = mVar[F("monitor1")] | 0;
        m.andorxor.monitor2 = mVar[F("monitor2")] | 0;
        m.andorxor.monitor3 = mVar[F("monitor3")] | 0;
        m.andorxor.monitor4 = mVar[F("monitor4")] | 0;
        m.andorxor.invers1 = mVar[F("invers1")] | false;
        m.andorxor.invers2 = mVar[F("invers2")] | false;
        m.andorxor.invers3 = mVar[F("invers3")] | false;
        m.andorxor.invers4 = mVar[F("invers4")] | false;
        break;
      case MONITOR_NOT:
        m.mnot.monitor = mVar[F("monitor")] | 0;
        break;
      case MONITOR_TIME:
        m.mtime.time_from = mVar[F("time_from")] | 0;
        m.mtime.time_to = mVar[F("time_to")] | 0;
        m.mtime.weekdays = mVar[F("weekdays")] | 0;
        break;
      case MONITOR_REMOTE:
        m.remote.rmonitor = mVar[F("rmonitor")] | 0;
        m.remote.ip = mVar[F("ip")] | 0;
        m.remote.port = mVar[F("port")] | 0;
        break;
    }
  }
}

// Parse a monitor JSON file into monitorsMap. Returns false if the file is
// missing or contains invalid/corrupt JSON (in which case monitorsMap is left
// unchanged so a caller can fall back to a backup file).
static bool monitor_load_file(const char *fn) {
  if (!file_exists(fn)) return false;

  FileReader reader(fn);
  ArduinoJson::JsonDocument doc;
  ArduinoJson::DeserializationError error = ArduinoJson::deserializeJson(doc, reader);

  if (error) {
    DEBUG_PRINT(F("monitor_load deserializeJson() failed: "));
    DEBUG_PRINTLN(error.c_str());
    return false;
  }

  if (!doc.is<ArduinoJson::JsonArray>()) {
    DEBUG_PRINTLN(F("monitor JSON is not an array"));
    return false;
  }

  ArduinoJson::JsonArray array = doc.as<ArduinoJson::JsonArray>();
  for (ArduinoJson::JsonVariantConst v : array) {
    Monitor_t *mon = new Monitor_t;
    mon->fromJson(v);

    // The persisted `active` must not suppress the first event after boot: a
    // monitor whose condition is already met has to (re)fire its start/stop
    // action once check_monitors() runs. Start inactive so the first evaluation
    // produces a real transition. This runs only at boot (monitor_load_file is
    // called solely from monitor_load()), so runtime reloads keep their state.
    mon->active = false;

    // Skip invalid entries
    if (!mon->nr || !mon->type) {
      delete mon;
      continue;
    }

    monitorsMap[mon->nr] = mon;
  }
  return true;
}

void monitor_load() {
  // DEBUG_PRINTLN(F("monitor_load"));

  // Clean up existing map
  for (auto &kv : monitorsMap) {
    delete kv.second;
  }
  monitorsMap.clear();

  // Primary file present and valid -> done.
  if (monitor_load_file(MONITOR_FILENAME)) {
    // DEBUG_PRINT(F("Loaded ")); DEBUG_PRINT(monitor_count()); DEBUG_PRINTLN(F(" monitors"));
    return;
  }

  // Primary missing or corrupt: try to recover from the backup written by
  // monitor_save(). This protects against an interrupted/failed previous save
  // that would otherwise wipe the whole monitor list (#263).
  for (auto &kv : monitorsMap) delete kv.second;
  monitorsMap.clear();

  if (monitor_load_file(MONITOR_FILENAME ".bak")) {
    DEBUG_PRINTLN(F("monitor_load: recovered monitors from backup"));
    monitor_save();  // re-materialize a valid primary file
    return;
  }

  if (!file_exists(MONITOR_FILENAME) && !file_exists(MONITOR_FILENAME ".bak")) {
    DEBUG_PRINTLN(F("No monitor data found"));
  }
}

void monitor_save() {
  if (!apiInit) return;

  // DEBUG_PRINTLN(F("monitor_save"));

  ensureConfigSpace();  // config takes priority over old logs on a full FS (#293)

  const char *tmpfile = MONITOR_FILENAME ".tmp";
  const char *bakfile = MONITOR_FILENAME ".bak";

  // Stream-serialize monitors one at a time to minimize peak heap usage.
  // Building the full array in a single JsonDocument can OOM on ESP8266 when
  // many (HTTP/HTTPS) sensors already fragment the heap; the whole-list build
  // would then silently drop monitors (#272: "adding one more HTTP sensor loses
  // monitors"). A per-monitor document keeps the peak allocation tiny.
  if (file_exists(tmpfile)) remove_file(tmpfile);
  bool ok = true;
  {
    FileWriter writer(tmpfile);
    writer.write('[');

    bool first = true;
    for (auto &kv : monitorsMap) {
      Monitor_t *mon = kv.second;
      if (!mon) continue;

      if (!first) writer.write(',');
      first = false;

      ArduinoJson::JsonDocument doc;
      ArduinoJson::JsonObject obj = doc.to<ArduinoJson::JsonObject>();
      mon->toJson(obj);
      if (doc.overflowed()) ok = false;
      ArduinoJson::serializeJson(doc, writer);
    }

    writer.write(']');
  }  // writer flushes its buffer on destruction here

  // Validate the temp file: must be non-empty, terminate with ']' (the stream
  // completed), and no per-monitor build must have overflowed (OOM). Otherwise
  // keep the previous good file untouched (data-loss protection, #263).
  ulong tsize = file_size(tmpfile);
  unsigned char lastc = 0;
  if (tsize > 0) file_read_block(tmpfile, &lastc, tsize - 1, 1);
  if (!ok || tsize < 2 || lastc != ']') {
    DEBUG_PRINTLN(F("monitor_save: serialization failed, keeping previous file"));
    remove_file(tmpfile);
    return;  // previous good file (if any) stays intact
  }

  // Rotate the current good file to a backup, then atomically swap in the new
  // validated file.
  if (file_exists(MONITOR_FILENAME)) {
    if (file_exists(bakfile)) remove_file(bakfile);
    rename_file(MONITOR_FILENAME, bakfile);
  }

  if (!rename_file(tmpfile, MONITOR_FILENAME)) {
    // Some filesystems refuse rename onto an existing target; retry after
    // removing it.
    if (file_exists(MONITOR_FILENAME)) remove_file(MONITOR_FILENAME);
    if (!rename_file(tmpfile, MONITOR_FILENAME)) {
      // Last resort: restore from backup so we are not left without a file.
      DEBUG_PRINTLN(F("monitor_save: rename failed, restoring backup"));
      if (file_exists(bakfile)) rename_file(bakfile, MONITOR_FILENAME);
      remove_file(tmpfile);
    }
  }
}

int monitor_count() {
  return monitorsMap.size();
}

// Poll pacing for MONITOR_REMOTE (RAM only, keyed by monitor nr). check_monitors()
// runs once per second and send_http_request() blocks the main loop, for the full
// connect timeout when the remote controller is gone (e.g. its IP changed). Polling
// an unreachable target every second starved the web server, OTC and weather calls.
#define REMOTE_MONITOR_POLL_MS        10000UL   // interval while the remote answers
#define REMOTE_MONITOR_BACKOFF_MIN_MS 30000UL   // first retry after a failure
#define REMOTE_MONITOR_BACKOFF_MAX_MS 600000UL  // retry ceiling
struct RemoteMonitorPoll { ulong next_ms; ulong backoff_ms; };
static std::map<uint, RemoteMonitorPoll> remoteMonitorPolls;

static void remote_monitor_poll_reset(uint nr) {
  remoteMonitorPolls.erase(nr);
}

// Schedule the next poll of a remote monitor after an attempt: fixed interval while
// the remote answers, exponential backoff while it does not.
static void remote_monitor_poll_done(uint nr, bool ok) {
  RemoteMonitorPoll &pacing = remoteMonitorPolls[nr];
  if (ok) {
    pacing.backoff_ms = 0;
    pacing.next_ms = millis() + REMOTE_MONITOR_POLL_MS;
    return;
  }
  if (pacing.backoff_ms < REMOTE_MONITOR_BACKOFF_MIN_MS) {
    pacing.backoff_ms = REMOTE_MONITOR_BACKOFF_MIN_MS;
  } else if (pacing.backoff_ms < REMOTE_MONITOR_BACKOFF_MAX_MS) {
    pacing.backoff_ms *= 2;
    if (pacing.backoff_ms > REMOTE_MONITOR_BACKOFF_MAX_MS) pacing.backoff_ms = REMOTE_MONITOR_BACKOFF_MAX_MS;
  }
  pacing.next_ms = millis() + pacing.backoff_ms;
  DEBUG_PRINTF("remote monitor %u unreachable, retry in %lu s\n", (unsigned)nr, (unsigned long)(pacing.backoff_ms / 1000));
}

// Parsed /ml reply of the remote controller. has_time/time follow the remote's
// "time" field (0 or unchanged = no new state), active is -1 when the reply
// carries no "active" field.
struct RemoteMonitorReply { bool has_time; ulong time; int active; };

static void remote_monitor_parse_reply(char *buffer, RemoteMonitorReply &r) {
  char buf[20];
  r.has_time = false;
  r.time = 0;
  r.active = -1;
  char *s = strstr(buffer, "\"time\":");
  if (s && RemoteSensor::extract(s, buf, sizeof(buf))) {
    r.has_time = true;
    r.time = strtoul(buf, NULL, 0);
  }
  s = strstr(buffer, "\"active\":");
  if (s && RemoteSensor::extract(s, buf, sizeof(buf))) {
    r.active = (int)strtoul(buf, NULL, 0);
  }
}

static bool remote_monitor_apply_reply(Monitor_t *mon, const RemoteMonitorReply &r, bool defaultBool) {
  if (r.has_time) {
    if (r.time == 0 || r.time == mon->time) return defaultBool;
    mon->time = r.time;
  }
  if (r.active >= 0) return r.active != 0;
  return false;
}

#if defined(ESP32)
// ESP32: the poll runs on the http_async task so that a slow or dead remote (TCP
// connect to a host without ARP reply) never blocks the main loop. One poll is in
// flight at a time; the response callback runs on that task and only writes into
// this slot, check_monitors() (main loop) applies it on its next pass.
#define REMOTE_MONITOR_PENDING_MAX_MS 5000UL  // no callback within this time = failed
struct RemoteMonitorAsync {
  volatile bool busy;      // request launched, result not yet consumed
  volatile bool done;      // callback has filled reply
  uint nr;                 // monitor the request belongs to
  ulong started_ms;
  RemoteMonitorReply reply;
};
static RemoteMonitorAsync remoteMonitorAsync = {false, false, 0, 0, {false, 0, -1}};

static void remote_monitor_async_callback(char *buffer) {
  remote_monitor_parse_reply(buffer, remoteMonitorAsync.reply);
  __sync_synchronize();  // publish reply before done (read by the main loop)
  remoteMonitorAsync.done = true;
}
#endif

int monitor_delete(uint nr, bool save_now) {
  auto it = monitorsMap.find(nr);
  if (it != monitorsMap.end()) {
    delete it->second;
    monitorsMap.erase(it);
    remote_monitor_poll_reset(nr);
    if (save_now) monitor_save();
    return HTTP_RQT_SUCCESS;
  }
  return HTTP_RQT_NOT_RECEIVED;
}

bool monitor_union_build(Monitor_Union_t &m, uint type, double value1, double value2,
                         uint16_t sensor12, bool invers,
                         uint16_t monitor1, uint16_t monitor2, uint16_t monitor3, uint16_t monitor4,
                         bool invers1, bool invers2, bool invers3, bool invers4,
                         uint16_t monitor, uint16_t time_from, uint16_t time_to, uint8_t weekdays,
                         uint16_t rmonitor, uint32_t ip, uint16_t port, uint8_t master) {
  memset(&m, 0, sizeof(m));
  switch (type) {
    case MONITOR_MIN:
    case MONITOR_MAX:
      m.minmax.value1 = value1;
      m.minmax.value2 = value2;
      return true;
    case MONITOR_SENSOR12:
      m.sensor12.sensor12 = sensor12;
      m.sensor12.invers = invers;
      return true;
    case MONITOR_SET_SENSOR12:
      m.set_sensor12.monitor = monitor;
      m.set_sensor12.sensor12 = sensor12;
      return true;
    case MONITOR_SET_MASTER:
      if (master != 1 && master != 2) return false;
      m.set_master.monitor = monitor;
      m.set_master.master = master;
      return true;
    case MONITOR_AND:
    case MONITOR_OR:
    case MONITOR_XOR:
      m.andorxor.monitor1 = monitor1;
      m.andorxor.monitor2 = monitor2;
      m.andorxor.monitor3 = monitor3;
      m.andorxor.monitor4 = monitor4;
      m.andorxor.invers1 = invers1;
      m.andorxor.invers2 = invers2;
      m.andorxor.invers3 = invers3;
      m.andorxor.invers4 = invers4;
      return true;
    case MONITOR_NOT:
      m.mnot.monitor = monitor;
      return true;
    case MONITOR_TIME:
      m.mtime.time_from = time_from;
      m.mtime.time_to = time_to;
      m.mtime.weekdays = weekdays;
      return true;
    case MONITOR_REMOTE:
      m.remote.rmonitor = rmonitor;
      m.remote.ip = ip;
      m.remote.port = port;
      return true;
    default:
      return false;
  }
}

int monitor_define(uint nr, uint type, uint sensor, uint prog, uint zone, const Monitor_Union_t m, char * name, ulong maxRuntime, uint8_t prio, ulong reset_seconds, uint8_t output_mode, ulong stale_timeout, uint8_t failsafe_active, uint order, uint8_t show) {
  // Find or create monitor
  auto it = monitorsMap.find(nr);
  Monitor_t *p;
  
  if (it != monitorsMap.end()) {
    // Update existing monitor
    p = it->second;
    p->type = type;
    p->sensor = sensor;
    p->prog = prog;
    p->zone = zone;
    p->m = m;
    //p->active = false;
    p->maxRuntime = maxRuntime;
    p->prio = prio;
    p->reset_time = 0;
    p->reset_seconds = reset_seconds;
    p->output_mode = output_mode;
    p->stale_timeout = stale_timeout;
    p->failsafe_active = failsafe_active;
    if (order) p->order = order;  // only overwrite when an explicit order is provided
    p->show = show;
    p->setName(name);
  } else {
    // Reject a new monitor when the filesystem is too full to store it safely (#295)
    if (!config_space_for_new_entry(MONITOR_FILENAME)) {
      return HTTP_RQT_NOT_ENOUGH_SPACE;
    }
    // Create new monitor
    p = new Monitor_t;
    p->nr = nr;
    p->type = type;
    p->sensor = sensor;
    p->prog = prog;
    p->zone = zone;
    p->m = m;
    p->active = false;
    p->maxRuntime = maxRuntime;
    p->prio = prio;
    p->reset_time = 0;
    p->reset_seconds = reset_seconds;
    p->output_mode = output_mode;
    p->stale_timeout = stale_timeout;
    p->failsafe_active = failsafe_active;
    p->order = order;
    p->show = show;
    p->setName(name);
    
    monitorsMap[nr] = p;
  }

  remote_monitor_poll_reset(nr);  // new target/config: poll right away
  monitor_save();
  check_monitors();
  return HTTP_RQT_SUCCESS;
}

Monitor_t *monitor_by_nr(uint nr) {
  auto it = monitorsMap.find(nr);
  if (it != monitorsMap.end()) {
    return it->second;
  }
  return NULL;
}

Monitor_t *monitor_by_idx(uint idx) {
  if (idx >= monitorsMap.size()) return NULL;
  
  auto it = monitorsMap.begin();
  std::advance(it, idx);
  return it->second;
}

void start_monitor_action(Monitor_t * mon) {
  mon->time = os.now_tz();
  if (mon->prog > 0)
    manual_start_program(mon->prog, 255, QUEUE_OPTION_APPEND);

  // DEBUG_PRINTLN(F("start_monitor_action"));
  // DEBUG_PRINT(F("Zone: "));
  // DEBUG_PRINTLN(mon->zone);
  // DEBUG_PRINT(F("Max Runtime: "));
  // DEBUG_PRINTLN(mon->maxRuntime);

  if (mon->zone > 0) {
    uint sid = mon->zone-1;

		// schedule manual station
		// skip if the station is a master station
		// (because master cannot be scheduled independently)
		if ((os.status.mas==sid+1) || (os.status.mas2==sid+1))
			return;

		unsigned char bid = sid >> 3;
		unsigned char s = sid & 0x07;
		if (os.attrib_dis[bid] & (1 << s)) {
			return; // skip if the station is disabled/deactivated
		}

    uint16_t timer=mon->maxRuntime;
    RuntimeQueueStruct *q = NULL;
		unsigned char sqi = pd.station_qid[sid];
		// check if the station already has a schedule
		if (sqi!=0xFF) {  // if so, we will overwrite the schedule
			q = pd.queue+sqi;
		} else {  // otherwise create a new queue element
			q = pd.enqueue();
		}
		// if the queue is not full
    // DEBUG_PRINTLN(F("start_monitor_action: queue not full"));
		if (q) {
			q->st = 0;
			q->dur = timer;
			q->sid = sid;
			q->pid = 253;
			schedule_all_stations(mon->time);
      // DEBUG_PRINTLN(F("start_monitor_action: schedule_all_stations"));
		} 
  }
}

void stop_monitor_action(Monitor_t * mon) {
  mon->time = os.now_tz();
  if (mon->zone > 0) {
    int sid = mon->zone-1;
    bool had_zone_entries = false;

    // Stop *all* queued/running entries for this zone, independent of program.
    // This matches the zone-level monitor expectation: one stop action should
    // clear the complete zone pipeline.
    for (int i = pd.nqueue - 1; i >= 0; i--) {
      RuntimeQueueStruct *q = &pd.queue[i];
      if (q->sid == sid) {
        q->deque_time = mon->time;
        had_zone_entries = true;
      }
    }

    if (had_zone_entries) {
      turn_off_station(sid, mon->time, 0);
      // DEBUG_PRINTLN(F("stop_monitor_action: turn_off_station"));
    }
  }

  if (mon->prog > 0) {
    stop_program(mon->prog);

    // Turn off all running/queued stations of this program (mon->prog)
    // Note: Ad-hoc "Run-Once with repeat" program deletion is now handled in stop_program()
    for (int i = pd.nqueue - 1; i >= 0; i--) {
      RuntimeQueueStruct *q = &pd.queue[i];
      if (q->pid == mon->prog || q->pid == (mon->prog | 0x80)) {
        q->deque_time = mon->time;
        turn_off_station(q->sid, mon->time, 0);
      }
    }
  }
}

void push_message(Monitor_t * mon, float value, int monidx) {
  uint32_t type; 
  switch(mon->prio) {
    case 0: type = NOTIFY_MONITOR_LOW; break;
    case 1: type = NOTIFY_MONITOR_MID; break;
    case 2: type = NOTIFY_MONITOR_HIGH; break;
    default: return;
  }
  DEBUG_PRINT(F("monitoring: activated "));
  DEBUG_PRINT(mon->getName());
  DEBUG_PRINT(F(" - "));
  DEBUG_PRINTLN(type);
  notif.add(type, (uint32_t)mon->prio, value, (uint8_t)monidx);
}

bool get_remote_monitor(Monitor_t *mon, bool defaultBool) {
  unsigned char ip[4];
  IP4_EXTRACT_BYTES(ip, mon->m.remote.ip);

  // Skip unconfigured remote targets: a monitor with ip 0.0.0.0 (or port 0) would
  // otherwise make check_monitors() hammer send_http_request("0.0.0.0",...) every
  // eval cycle, spamming "0.0.0.0:80 failed" and stalling the main loop.
  if (mon->m.remote.ip == 0 || mon->m.remote.port == 0) {
    return defaultBool;
  }

#if defined(ESP32)
  RemoteMonitorAsync &a = remoteMonitorAsync;
  if (a.busy) {
    bool expired = (long)(millis() - a.started_ms) > (long)REMOTE_MONITOR_PENDING_MAX_MS;
    if (a.nr == mon->nr) {
      if (a.done) {
        __sync_synchronize();
        a.busy = false;
        remote_monitor_poll_done(mon->nr, true);
        return remote_monitor_apply_reply(mon, a.reply, defaultBool);
      }
      if (expired) {
        a.busy = false;
        remote_monitor_poll_done(mon->nr, false);
      }
      return defaultBool;
    }
    // Another monitor's poll is in flight (or was orphaned by a deleted monitor).
    if (!expired) return defaultBool;
    a.busy = false;
  }
#endif

  // Keep the last known state between polls.
  auto poll = remoteMonitorPolls.find(mon->nr);
  if (poll != remoteMonitorPolls.end() && (long)(millis() - poll->second.next_ms) < 0) {
    return defaultBool;
  }

  // DEBUG_PRINTLN(F("read_monitor_http"));

  char *p = tmp_buffer;
  BufferFiller bf = BufferFiller(tmp_buffer, TMP_BUFFER_SIZE);

  bf.emit_p(PSTR("GET /ml?pw=$O&nr=$D"), SOPT_PASSWORD, mon->m.remote.rmonitor);
  bf.emit_p(PSTR(" HTTP/1.0\r\nHOST: $D.$D.$D.$D\r\n\r\n"), ip[0], ip[1], ip[2], ip[3]);

  // DEBUG_PRINTLN(p);

  char server[20];
  sprintf(server, "%d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);

#if defined(ESP32)
  a.nr = mon->nr;
  a.done = false;
  a.reply.has_time = false;
  a.reply.time = 0;
  a.reply.active = -1;
  a.started_ms = millis();
  a.busy = true;
  if (os.send_http_request_async(server, mon->m.remote.port, p, remote_monitor_async_callback, false, 500) != HTTP_RQT_SUCCESS) {
    a.busy = false;
    remote_monitor_poll_done(mon->nr, false);
  }
  // Result is applied on a later check_monitors() pass; keep the current state.
  return defaultBool;
#else
  // Synchronous poll. The reply is handed over by the callback: on OSPi the
  // response lives in a transient buffer, not in ether_buffer.
  static RemoteMonitorReply reply;
  reply.has_time = false;
  reply.time = 0;
  reply.active = -1;
  int res = os.send_http_request(server, mon->m.remote.port, p, [](char *buffer) {
    remote_monitor_parse_reply(buffer, reply);
  }, false, 500);

  remote_monitor_poll_done(mon->nr, res == HTTP_RQT_SUCCESS);
  if (res != HTTP_RQT_SUCCESS) return defaultBool;
  DEBUG_PRINTLN(F("Send Ok"));
  return remote_monitor_apply_reply(mon, reply, defaultBool);
#endif
}

// Transient per-monitor evaluation state. It used to live on the Monitor
// object (eval_active/eval_value); since it is only needed during a single
// check_monitors() pass it now lives in a function-local table there.
struct MonEval { bool active; double value; };

void check_monitors() {
  //DEBUG_PRINTLN(F("check_monitors"));
  time_os_t timeNow = os.now_tz();

  os.status.forced_sensor1 = 0;
  os.status.forced_sensor2 = 0;

  // Robustness against a non-monotonic wall clock. os.now_tz() can jump
  // backwards (NTP resync, RTC glitch, or a full config partition that prevents
  // time persistence, see #295). A pending reset_time that was computed against
  // an older, larger clock value would then lie unreachably far in the future,
  // so a monitor's timed action (e.g. a stop-only zone or a scheduled run) would
  // never expire — leaving a station running for many hours. Re-anchor any
  // reset_time that is further ahead than its own reset window so the timer can
  // still elapse.
  for (auto &kv : monitorsMap) {
    Monitor_t *mon = kv.second;
    if (mon->reset_seconds > 0 &&
        mon->reset_time > timeNow + (time_os_t)mon->reset_seconds) {
      mon->reset_time = timeNow + mon->reset_seconds;
    }
  }

  // ---------------------------------------------------------------------
  // Two-phase, order-independent evaluation.
  //
  // Phase 1 computes a stable "process image" of every monitor state into a
  // function-local table (ev) without touching outputs:
  //   1a) input/leaf monitors (sensor min/max, sensor1/2, time, remote)
  //       are evaluated once - they do not depend on other monitors.
  //   1b) logic monitors (NOT/AND/OR/XOR/SET_SENSOR12) are evaluated
  //       repeatedly against the image until it no longer changes, so the
  //       result no longer depends on the monitor order (fixes the
  //       transient "signal and its inverse both active" glitches).
  // Phase 2 then applies the resulting states atomically (start/stop
  // actions, notifications and reset-timer handling).
  // ---------------------------------------------------------------------

  // Function-local evaluation image (monitor nr -> transient state). Seeded with
  // the current live states — used as the hysteresis latch input and as the
  // default for monitors that are not (re)computed this cycle.
  std::map<uint, MonEval> ev;
  for (auto &kv : monitorsMap) {
    Monitor_t *mon = kv.second;
    ev[mon->nr] = { (bool)mon->active, 0.0 };
  }

  // Read a monitor's pending (image) state during the logic-combination phase.
  // Reading the image (not the live `active`) keeps logic monitors
  // (NOT/AND/OR/XOR/SET_SENSOR12) independent of storage/evaluation order.
  auto getEval = [&](uint nr, bool inv, bool defaultBool) -> bool {
    auto it = ev.find(nr);
    if (it == ev.end()) return defaultBool;
    return inv ? !it->second.active : it->second.active;
  };

  // Phase 1a: input / leaf monitors (independent of other monitors)
  for (auto &kv : monitorsMap) {
    Monitor_t *mon = kv.second;
    MonEval &e = ev[mon->nr];

    switch(mon->type) {
      case MONITOR_MIN:
      case MONITOR_MAX: {
        SensorBase * sensor = sensor_by_nr(mon->sensor);
        if (sensor && sensor->flags.data_ok) {
          mon->last_ok_time = timeNow;
          double value = sensor->last_data;
          e.value = value;

          double v_min = mon->m.minmax.value1 <= mon->m.minmax.value2 ? mon->m.minmax.value1 : mon->m.minmax.value2;
          double v_max = mon->m.minmax.value1 >= mon->m.minmax.value2 ? mon->m.minmax.value1 : mon->m.minmax.value2;

          if (v_min == v_max) {
            if (mon->type == MONITOR_MIN) {
              e.active = (value <= v_min);
            } else {
              e.active = (value >= v_max);
            }
          } else {
            // hysteresis: latch off the previous output state
            if (!mon->active) {
              if ((mon->type == MONITOR_MIN && value <= v_min) ||
                (mon->type == MONITOR_MAX && value >= v_max)) {
                e.active = true;
              }
            } else {
              if ((mon->type == MONITOR_MIN && value >= v_max) ||
                (mon->type == MONITOR_MAX && value <= v_min)) {
                e.active = false;
              }
            }
          }
        } else if (mon->stale_timeout > 0) {
          // Failsafe: the referenced sensor has no valid data. Once the data
          // has been stale for longer than stale_timeout, force the output to
          // the configured failsafe state instead of latching the last value.
          if (mon->last_ok_time == 0) mon->last_ok_time = timeNow; // seed from boot/first eval
          if (timeNow >= mon->last_ok_time + mon->stale_timeout) {
            e.active = (mon->failsafe_active != 0);
          }
          // else: within grace period -> keep previous state (seeded above)
        }
        // stale_timeout==0 -> legacy behavior: keep previous eval state.
        // Ticket #331 diagnostics: show whether this MIN/MAX monitor is being
        // evaluated and with which inputs. Values are scaled x100 to stay clear
        // of ESP8266 %f printf limitations (e.g. data=1001 means 10.01).
        DEBUG_PRINTF(F("[MON%u] MINMAX sens=%u ok=%d data=%ld v1=%ld v2=%ld stt=%lu act=%d eval=%d\n"),
          mon->nr, mon->sensor,
          sensor ? (int)sensor->flags.data_ok : -1,
          sensor ? (long)(sensor->last_data * 100) : 0L,
          (long)(mon->m.minmax.value1 * 100), (long)(mon->m.minmax.value2 * 100),
          (unsigned long)mon->stale_timeout,
          (int)mon->active, (int)e.active);
        break;
      }

      case MONITOR_SENSOR12: {
        if (mon->m.sensor12.sensor12 == 1) {
          if (os.iopts[IOPT_SENSOR1_TYPE] == SENSOR_TYPE_NONE || os.iopts[IOPT_SENSOR1_TYPE] == SENSOR_TYPE_RAIN || os.iopts[IOPT_SENSOR1_TYPE] == SENSOR_TYPE_SOIL) {
            e.active = mon->m.sensor12.invers ? !os.status.sensor1_active : os.status.sensor1_active;
          }
        } else if (mon->m.sensor12.sensor12 == 2) {
          if (os.iopts[IOPT_SENSOR2_TYPE] == SENSOR_TYPE_NONE || os.iopts[IOPT_SENSOR2_TYPE] == SENSOR_TYPE_RAIN || os.iopts[IOPT_SENSOR2_TYPE] == SENSOR_TYPE_SOIL) {
            e.active = mon->m.sensor12.invers ? !os.status.sensor2_active : os.status.sensor2_active;
          }
        }
        break;
      }

      case MONITOR_TIME: {
        uint32_t seconds_of_day = timeNow % 86400L;
        uint16_t time = (seconds_of_day / 3600) * 100 + (seconds_of_day % 3600) / 60; //HHMM
        uint8_t wday = (timeNow / 86400L + 3) % 7; //Monday = 0
        bool in_window = (mon->m.mtime.weekdays >> wday) & 0x01;
        // time_to is treated as EXCLUSIVE at HH:MM:00 so a window like 09:00–12:00
        // switches off at exactly 12:00:00 (not 12:01:00) and adjacent windows
        // (…–17:00 / 17:00–…) hand over seamlessly with no overlap or gap. `time`
        // is HHMM truncated to the minute, so "< time_to" ends the window at the
        // start of that minute.
        if (mon->m.mtime.time_from > mon->m.mtime.time_to) // FROM > TO ? Over night value
          in_window &= time >= mon->m.mtime.time_from || time < mon->m.mtime.time_to;
        else
          in_window &= time >= mon->m.mtime.time_from && time < mon->m.mtime.time_to;

        if (mon->reset_seconds == 0) {
          e.active = in_window;
        } else {
          if (!in_window) {
            e.active = false;
            mon->reset_time = 0;
          } else {
            if (mon->reset_time == 0) {
              e.active = true;
            } else if (timeNow < mon->reset_time) {
              e.active = true;
            } else {
              e.active = false;
            }
          }
        }
        break;
      }

      case MONITOR_REMOTE:
        e.active = get_remote_monitor(mon, mon->active);
        break;

      default:
        // logic monitors are handled in phase 1b
        break;
    }
  }

  // Phase 1b: logic monitors, iterated until the image is stable.
  // The guard limit bounds the work for (accidental) cyclic definitions.
  size_t monCount = monitorsMap.size();
  size_t maxIter = monCount + 2;
  bool changed = true;
  for (size_t iter = 0; changed && iter < maxIter; iter++) {
    changed = false;
    for (auto &kv : monitorsMap) {
      Monitor_t *mon = kv.second;
      MonEval &e = ev[mon->nr];
      bool newState = e.active;

      switch(mon->type) {
        case MONITOR_SET_SENSOR12:
          newState = getEval(mon->m.set_sensor12.monitor, false, false);
          break;
        case MONITOR_SET_MASTER:
          newState = getEval(mon->m.set_master.monitor, false, false);
          break;
        case MONITOR_AND:
          newState = getEval(mon->m.andorxor.monitor1, mon->m.andorxor.invers1, true) &&
            getEval(mon->m.andorxor.monitor2, mon->m.andorxor.invers2, true) &&
            getEval(mon->m.andorxor.monitor3, mon->m.andorxor.invers3, true) &&
            getEval(mon->m.andorxor.monitor4, mon->m.andorxor.invers4, true);
          break;
        case MONITOR_OR:
          newState = getEval(mon->m.andorxor.monitor1, mon->m.andorxor.invers1, false) ||
            getEval(mon->m.andorxor.monitor2, mon->m.andorxor.invers2, false) ||
            getEval(mon->m.andorxor.monitor3, mon->m.andorxor.invers3, false) ||
            getEval(mon->m.andorxor.monitor4, mon->m.andorxor.invers4, false);
          break;
        case MONITOR_XOR:
          newState = getEval(mon->m.andorxor.monitor1, mon->m.andorxor.invers1, false) ^
            getEval(mon->m.andorxor.monitor2, mon->m.andorxor.invers2, false) ^
            getEval(mon->m.andorxor.monitor3, mon->m.andorxor.invers3, false) ^
            getEval(mon->m.andorxor.monitor4, mon->m.andorxor.invers4, false);
          break;
        case MONITOR_NOT:
          newState = getEval(mon->m.mnot.monitor, true, false);
          break;
        default:
          continue; // leaf monitor, already final
      }

      if (newState != e.active) {
        e.active = newState;
        changed = true;
      }
    }
  }

  // Phase 1c: derive forced sensor1/2 bits from the final SET_SENSOR12 states
  // and the master redirect from the final SET_MASTER states. The redirect is
  // volatile: OpenSprinkler::bound_to_master() serves the bindings of the
  // redirected master through the other master slot while it is set. Without
  // any SET_MASTER monitor it stays 0 and the master handling is unchanged.
  uint8_t master_redirect = 0;
  for (auto &kv : monitorsMap) {
    Monitor_t *mon = kv.second;
    if (mon->type == MONITOR_SET_SENSOR12) {
      if (mon->m.set_sensor12.sensor12 == 1) {
        os.status.forced_sensor1 = ev[mon->nr].active;
      }
      if (mon->m.set_sensor12.sensor12 == 2) {
        os.status.forced_sensor2 = ev[mon->nr].active;
      }
    } else if (mon->type == MONITOR_SET_MASTER) {
      if (ev[mon->nr].active && (mon->m.set_master.master == 1 || mon->m.set_master.master == 2)) {
        master_redirect = mon->m.set_master.master;
      }
    }
  }
  if (master_redirect != os.master_redirect) {
    DEBUG_PRINTF(F("[MON] master redirect %d->%d\n"), (int)os.master_redirect, (int)master_redirect);
    os.master_redirect = master_redirect;
  }

  // Phase 2: apply the computed states atomically (outputs + reset timers).
  int monidx = 0;
  for (auto &kv : monitorsMap) {
    Monitor_t *mon = kv.second;
    uint nr = mon->nr;

    bool wasActive = mon->active;
    double value = ev[mon->nr].value;
    mon->active = ev[mon->nr].active;

    bool stopOnly = (mon->output_mode == MONITOR_OUTPUT_STOPONLY);

    if (mon->active != wasActive) {
      DEBUG_PRINTF(F("[MON%u] transition %d->%d zone=%u prog=%u stopOnly=%d\n"),
        mon->nr, (int)wasActive, (int)mon->active, mon->zone, mon->prog, (int)stopOnly);
      if (mon->active) {
        if (mon->reset_seconds > 0) {
          mon->reset_time = timeNow + mon->reset_seconds; 
        } else {
          mon->reset_time = 0;
        }
        if (stopOnly)
          stop_monitor_action(mon);  // stop-only: an active condition forces the output OFF
        else
          start_monitor_action(mon);
        push_message(mon, value, monidx);
        mon = monitor_by_nr(nr); //restart because if send by mail we unloaded+reloaded the monitors
      } else {
        // Became inactive: a stop-only monitor must NOT take any action here
        // (it may only turn off, never start). It leaves the zone/program to
        // the normal scheduler again.
        if (!stopOnly)
          stop_monitor_action(mon);
      }
    } else if (mon->active) {
      if (mon->reset_time > 0 && mon->reset_time < timeNow) { //time is over
        mon->active = false;
        if (!stopOnly)
          stop_monitor_action(mon);
        mon->reset_time = timeNow + mon->reset_seconds; 
      } else if (mon->reset_time == 0 && mon->reset_seconds > 0) { //reset time not set, but reset seconds is set
        mon->reset_time = timeNow + mon->reset_seconds; 
      } else if (stopOnly && mon->reset_seconds == 0) {
        // Continuously suppress while active: if the scheduler (or a manual run)
        // re-started the zone/program, force it off again on the next cycle.
        // If reset_seconds > 0, we intentionally use pulse behavior: stop only
        // on each new activation edge (or periodic re-activation), not every cycle.
        stop_monitor_action(mon);
      } else if (!stopOnly && mon->reset_seconds == 0 && mon->zone > 0 && mon->prog == 0) {
        // Continuously re-assert while active (start/stop mode): the monitor
        // started a zone with a finite maxRuntime; once the scheduler stops that
        // zone after maxRuntime, mon->active stays latched true (hysteresis keeps
        // it active until the deactivation threshold is reached). Without this,
        // e.g. a cistern-refill MIN monitor would fill exactly once and then
        // never refill again in the background, even though the condition is
        // still met (ticket #331). Restart the zone whenever it is no longer
        // running so the output keeps being enforced until deactivation. Limited
        // to a pure zone monitor (no program) so we can check station_qid
        // reliably and avoid stacking repeated program starts.
        uint sid = mon->zone - 1;
        if (sid < os.nstations && pd.station_qid[sid] == 0xFF) {
          DEBUG_PRINTF(F("[MON%u] re-assert zone %u (not running)\n"), mon->nr, mon->zone);
          start_monitor_action(mon);
        }
      }
    }

    monidx++;
  }
}

void replace_pid(uint old_pid, uint new_pid) {
  for (auto &kv : monitorsMap) {
    Monitor_t *mon = kv.second;
    if (mon->prog == old_pid) {
      // DEBUG_PRINT(F("replace_pid: "));
      // DEBUG_PRINT(old_pid);
      // DEBUG_PRINT(F(" with "));
      // DEBUG_PRINTLN(new_pid);
      mon->prog = new_pid;
    }
  }
  for (auto &kv : progSensorAdjustsMap) {
    ProgSensorAdjust *psa = kv.second;
    if (psa && psa->prog == old_pid) {
      // DEBUG_PRINT(F("replace_pid psa: "));
      // DEBUG_PRINT(old_pid);
      // DEBUG_PRINT(F(" with "));
      // DEBUG_PRINTLN(new_pid);
      psa->prog = new_pid;
    }
  }
  sensor_save_all();
}

// Program index bookkeeping (ticket DE1-PA5-PDDV): monitors (Monitor::prog) and
// program adjustments (ProgSensorAdjust::prog) store the 1-based program
// number. Deleting or moving a program shifted the indices in ProgramData but
// not here, so a monitor suddenly started or stopped a different program.
static bool sensors_remap_programs(bool (*map)(uint &prog, void *ctx), void *ctx) {
  bool changed = false;
  for (auto &kv : monitorsMap) {
    Monitor_t *mon = kv.second;
    if (mon && mon->prog && map(mon->prog, ctx)) changed = true;
  }
  for (auto &kv : progSensorAdjustsMap) {
    ProgSensorAdjust *psa = kv.second;
    if (psa && psa->prog && map(psa->prog, ctx)) changed = true;
  }
  if (changed) sensor_save_all();
  return changed;
}

void sensors_program_deleted(unsigned char pid) {
  uint removed = (uint)pid + 1;
  sensors_remap_programs([](uint &prog, void *ctx) -> bool {
    uint removed = *(uint *)ctx;
    if (prog == removed) { prog = 0; return true; }   // reference gone
    if (prog > removed) { prog--; return true; }      // shifted down
    return false;
  }, &removed);
}

void sensors_program_swapped(unsigned char a, unsigned char b) {
  uint pair[2] = { (uint)a + 1, (uint)b + 1 };
  sensors_remap_programs([](uint &prog, void *ctx) -> bool {
    uint *p = (uint *)ctx;
    if (prog == p[0]) { prog = p[1]; return true; }
    if (prog == p[1]) { prog = p[0]; return true; }
    return false;
  }, pair);
}

void sensors_programs_erased() {
  sensors_remap_programs([](uint &prog, void *) -> bool {
    if (prog) { prog = 0; return true; }
    return false;
  }, nullptr);
}

bool is_program_blocked_by_monitor(unsigned char pid) {
  for (auto &kv : monitorsMap) {
    Monitor *mon = kv.second;
    if (mon && mon->prog == (uint)(pid + 1)) {
      if (!mon->active) {
        return true; // Program has an associated monitor and the monitor is NOT active.
      }
    }
  }
  return false;
}


static inline bool is_word_char(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

const char* findSegment(const char* payload, const char* p, size_t length, const char* segment, size_t seg_len) {
  if (seg_len == 0) return p;
  size_t payload_offset = p - payload;
  if (payload_offset + seg_len > length) return NULL;
  
  for (size_t i = payload_offset; i <= length - seg_len; i++) {
    if (payload[i] == 0) break;
    if (payload[i] == segment[0] && strncmp(payload + i, segment, seg_len) == 0) {
      bool boundary_ok = true;
      if (is_word_char(segment[0]) && i > 0 && is_word_char(payload[i - 1])) {
        boundary_ok = false;
      }
      if (is_word_char(segment[seg_len - 1]) && i + seg_len < length && is_word_char(payload[i + seg_len])) {
        boundary_ok = false;
      }
      if (boundary_ok) {
        return payload + i;
      }
    }
  }
  return NULL;
}

int findValue(const char *payload, unsigned int length, const char *jsonFilter, double& value) {
  char *p = (char*)payload;				
  bool emptyFilter = !jsonFilter||!jsonFilter[0];

  char filterbuf[128];
  const char* segments[16];
  int segment_index[16];
  int segment_count = 0;
  int arrayIndex = 0;

  if (!emptyFilter) {
    strncpy(filterbuf, jsonFilter, sizeof(filterbuf)-1);
    filterbuf[sizeof(filterbuf)-1] = 0;

    char *token = strtok(filterbuf, "|");
    while (token && segment_count < 16) {
      segments[segment_count] = token;
      segment_index[segment_count] = -1;

      char *lb = strrchr(token, '[');
      if (lb) {
        char *rb = strchr(lb, ']');
        if (rb && rb[1] == 0 && rb > lb+1) {
          int idx = atoi(lb+1);
          if (idx < 0) idx = 0;
          segment_index[segment_count] = idx;
          *lb = 0;
        }
      }

      segment_count++;
      token = strtok(NULL, "|");
    }
  }

  for (int i = 0; !emptyFilter && i < segment_count && p; i++) {
    const char *seg = segments[i];
    size_t seg_len = strlen(seg);
    p = (char*)findSegment(payload, p, length, seg, seg_len);
    if (!p) break;
    p += seg_len;

    int idx = segment_index[i];
    if (idx >= 0) {
      if (i + 1 < segment_count) {
        const char *next_seg = segments[i + 1];
        size_t next_len = strlen(next_seg);
        for (int r = 0; r < idx && p; r++) {
          p = (char*)findSegment(payload, p, length, next_seg, next_len);
          if (p) p += next_len;
        }
      } else {
        arrayIndex = idx;
      }
    }
  }

  if (p) {
    char buf[30];
    // Advance to the requested array element by skipping preceding numeric tokens.
    for (int idx = 0; idx < arrayIndex; idx++) {
      p = strpbrk(p, "0123456789.-+");
      if (!p || p >= (char*)payload+length) { p = NULL; break; }
      while (p && *p && p < (char*)payload+length &&
             ((*p >= '0' && *p <= '9') || *p == '.' || *p == '-' || *p == '+')) p++;
    }
    if (p) p = strpbrk(p, "0123456789.-+");
    uint i = 0;
    while (p && i < sizeof(buf) && p < (char*)payload+length) {
      char ch = *p++;
      if ((ch >= '0' && ch <= '9') || ch == '.' || ch == '-' || ch == '+') {
        buf[i++] = ch;
      } else break;
    }
    buf[i] = 0;
    DEBUG_PRINT(F("result: "));
    DEBUG_PRINTLN(buf);	

    value = -9999;
    return sscanf(buf, "%lf", &value);
  }
  return 0;
}

int findString(const char *payload, unsigned int length, const char *jsonFilter, String& value) {
	char *p = (char *)payload;				
	char *f = (char *)jsonFilter;
	bool emptyFilter = !jsonFilter||!jsonFilter[0];

	while (!emptyFilter && f && p) {
		f = strstr((char*)jsonFilter, "|");
		if (f) {
			p = (char*)findSegment(payload, p, length, jsonFilter, f-jsonFilter);
			jsonFilter = f+1;
		} else {
			p = (char*)findSegment(payload, p, length, jsonFilter, strlen(jsonFilter));
			break;
		}
	}
  value = "";
	if (p) {
		p += emptyFilter?0:strlen(jsonFilter)+1;

    p = strchr(p, '\"');
    if (p) {
      p++;
      char *q = strchr(p, '\"');
      if (q) {
#if defined(ESP8266) || defined(ESP32)
        value.concat(p, q-p);
#else
        value.assign(p, q-p);
#endif
        return 1;
      }
    }
	}
	return 0;
}
