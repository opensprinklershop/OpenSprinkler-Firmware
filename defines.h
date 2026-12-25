/* OpenSprinkler Unified Firmware
 * Copyright (C) 2015 by Ray Wang (ray@opensprinkler.com)
 *
 * OpenSprinkler macro defines and hardware pin assignments
 * Feb 2015 @ OpenSprinkler.com
 *
 * This file is part of the OpenSprinkler library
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

#ifndef _DEFINES_H
#define _DEFINES_H

//#define ENABLE_DEBUG  // enable serial debug

typedef unsigned long ulong;

// ============================================================================
// PSRAM (SPIRAM) Memory Allocation Attributes
// ============================================================================
// For ESP32 with external PSRAM, these macros place static variables in PSRAM
// to free internal SRAM for DMA, WiFi, and stack.
//
// Usage:
//   PSRAM_BSS_ATTR    char buffer[64*1024];     // Zero-initialized in PSRAM
//   PSRAM_DATA_ATTR   char table[1024] = {...}; // Initialized from flash
//   PSRAM_NOINIT_ATTR char persist[4096];       // NOT zero-initialized (survives soft reset)
//
// For dynamic allocation, use:
//   heap_caps_calloc(n, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)  // zeroed
//   heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)     // not zeroed
// ============================================================================

#if defined(ESP32) && defined(BOARD_HAS_PSRAM)
  #include "esp_attr.h"

  // All ESP32 variants with PSRAM: Use EXT_RAM_BSS_ATTR for static PSRAM placement
  // The framework-arduinoespressif32-libs must be built with:
  //   CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y
  // This ensures esp_psram_bss_init() properly adjusts heap to skip ext_ram_bss section.

  // Zero-initialized BSS in PSRAM (automatic zero-init at boot)
  #define PSRAM_ATTR        EXT_RAM_BSS_ATTR
  #define PSRAM_BSS_ATTR    EXT_RAM_BSS_ATTR

  // Initialized data in PSRAM (copied from flash at boot)
  #define PSRAM_DATA_ATTR   __attribute__((section(".ext_ram.data")))

  // Non-initialized PSRAM (survives soft reset, NOT zeroed)
  #define PSRAM_NOINIT_ATTR __attribute__((section(".ext_ram.noinit")))

  // Read-only data in PSRAM (for huge const tables)
  #define PSRAM_RODATA_ATTR __attribute__((section(".ext_ram.rodata")))

#else
  // Non-PSRAM platforms: no special placement
  #define PSRAM_ATTR
  #define PSRAM_BSS_ATTR
  #define PSRAM_DATA_ATTR
  #define PSRAM_NOINIT_ATTR
  #define PSRAM_RODATA_ATTR
  #ifndef EXT_RAM_BSS_ATTR
    #define EXT_RAM_BSS_ATTR
  #endif
#endif

#define TMP_BUFFER_SIZE      320   // scratch buffer size
#define TMP_BUFFER_SIZE_L      (TMP_BUFFER_SIZE*2)   // scratch buffer size

#define MQTT_BUFFER_SIZE      4096 // Muss mindestens 4K sein wegen großer MQTT-Payloads

/** Firmware version, hardware version, and maximal values */
#define OS_FW_VERSION  240  // Firmware version: 240 means 2.4.0
														// if this number is different from the one stored in non-volatile memory
														// a device reset will be automatically triggered

#define OS_FW_MINOR      233 // Firmware minor version

/** Hardware version base numbers */
#define OS_HW_VERSION_BASE   0x00 // OpenSprinkler
#define OSPI_HW_VERSION_BASE 0x40 // OpenSprinkler Pi
#define SIM_HW_VERSION_BASE  0xC0 // simulation hardware

/** Hardware type macro defines */
#define HW_TYPE_AC           0xAC   // standard 24VAC for 24VAC solenoids only, with triacs
#define HW_TYPE_DC           0xDC   // DC powered, for both DC and 24VAC solenoids, with boost converter and MOSFETs
#define HW_TYPE_LATCH        0x1A   // DC powered, for DC latching solenoids only, with boost converter and H-bridges
#define HW_TYPE_UNKNOWN      0xFF

/** Data file names */
#if !defined(ESP32)
#define IOPTS_FILENAME        "iopts.dat"   // integer options data file
#define SOPTS_FILENAME        "sopts.dat"   // string options data file
#define STATIONS_FILENAME     "stns.dat"    // stations data file
#define STATIONS2_FILENAME    "stns2.dat"   // stations data file 2 - flow alert values
#define STATIONS3_FILENAME    "stns3.dat"   // stations data file 3 - flow avg values
#define NVCON_FILENAME        "nvcon.dat"   // non-volatile controller data file, see OpenSprinkler.h --> struct NVConData
#define PROG_FILENAME         "prog.dat"    // program data file
#define DONE_FILENAME         "done.dat"    // used to indicate the completion of all files
#define MWATER_FILENAME       "mwater.dat"   // monthly water usage data file
#define ZIGBEE_LOGICAL_FILENAME "zigbee_logical_devices.json" // persisted ZigBee logical device registry
#define APP_CONFIG_FILENAME   "appcfg.json"  // universal app/UI key-value config store (JSON object)
#define FLOWCNT_FILENAME      "flowcnt.dat"  // flow pulse counter saved across a software reboot
#define IRRIG_CONFIG_FILENAME "irrig.json"   // water balance / leak detection / crop steering configuration
#define IRRIG_STATE_FILENAME  "irrigst.dat"  // water balance state (depletion per zone)
#define IRRIG_CS_STATE_FILENAME "irrigcs.dat" // crop steering state (counters, pause, 7 day history)
#else
#define IOPTS_FILENAME        "/iopts.dat"   // integer options data file
#define SOPTS_FILENAME        "/sopts.dat"   // string options data file
#define STATIONS_FILENAME     "/stns.dat"    // stations data file
#define STATIONS2_FILENAME    "/stns2.dat"   // stations data file 2 - flow alert values
#define STATIONS3_FILENAME    "/stns3.dat"   // stations data file 3 - flow avg values
#define NVCON_FILENAME        "/nvcon.dat"   // non-volatile controller data file, see OpenSprinkler.h --> struct NVConData
#define PROG_FILENAME         "/prog.dat"    // program data file
#define DONE_FILENAME         "/done.dat"    // used to indicate the completion of all files
#define MWATER_FILENAME       "/mwater.dat"   // monthly water usage data file
#define ZIGBEE_LOGICAL_FILENAME "/zigbee_logical_devices.json" // persisted ZigBee logical device registry
#define APP_CONFIG_FILENAME   "/appcfg.json"  // universal app/UI key-value config store (JSON object)
#define FLOWCNT_FILENAME      "/flowcnt.dat"  // flow pulse counter saved across a software reboot
#define IRRIG_CONFIG_FILENAME "/irrig.json"   // water balance / leak detection / crop steering configuration
#define IRRIG_STATE_FILENAME  "/irrigst.dat"  // water balance state (depletion per zone)
#define IRRIG_CS_STATE_FILENAME "/irrigcs.dat" // crop steering state (counters, pause, 7 day history)
#endif

/** EN 18031-1 (RED 2014/53/EU Art. 3.3 d) compliance measures.
 *  Default ON for ESP32 builds, OFF elsewhere. Build with -D EN18031_COMPLIANCE=0 to disable.
 *  When enabled:
 *   - IOPT_IGNORE_PASSWORD is forced to 0 (no unauthenticated API access)
 *   - entering WiFi AP (setup) mode generates a random device password, shown on the
 *     display and on the AP setup page until the user changes it via /sp
 *   - login failures are rate limited (EN18031_LOGIN_MAX_FAILS within the window locks
 *     the API for EN18031_LOGIN_LOCK_MS)
 *   - /jo reports "pwdef":1 while the factory default password is still in use */
#ifndef EN18031_COMPLIANCE
	#if defined(ESP32)
		#define EN18031_COMPLIANCE 1
	#else
		#define EN18031_COMPLIANCE 0
	#endif
#endif
#if EN18031_COMPLIANCE
	#if !defined(ESP32)
		#define GENPW_FILENAME      "genpw.dat"   // generated device password (plaintext) until changed by the user
	#else
		#define GENPW_FILENAME      "/genpw.dat"
	#endif
	#define GENPW_LENGTH                 12
#endif
/** Per-person access keys (access_keys.h, docs/as_api_docs/access_keys.md):
 *  up to 8 device-generated keys with label and role (read / control /
 *  control+firmware), accepted in addition to the device password, which always
 *  stays valid. ESP32 only for now; build with -D OS_ACCESS_KEYS_DISABLE to drop it. */
#if defined(ESP32) && !defined(OS_ACCESS_KEYS_DISABLE) && !defined(OS_ACCESS_KEYS)
	#define OS_ACCESS_KEYS
#endif
/** Login brute-force lockout (all platforms, independent of EN18031_COMPLIANCE):
 *  EN18031_LOGIN_MAX_FAILS failed password checks within EN18031_LOGIN_FAIL_WINDOW_MS
 *  reject every authenticated request for EN18031_LOGIN_LOCK_MS. Covers the HTTP API,
 *  /update and the MCP authentication. */
#define EN18031_LOGIN_MAX_FAILS      5
#define EN18031_LOGIN_LOCK_MS        30000UL
#define EN18031_LOGIN_FAIL_WINDOW_MS 300000UL

/** WiFi regulatory domain (RED 2014/53/EU Art. 3.2, see CE/OpenSprinklerPro).
 *  Without a country code ESP-IDF runs in world-safe mode "01" (2.4 GHz ch 1-11,
 *  5 GHz ch 36-64 passive only). "EU" enables ch 1-13 and the ETSI 5 GHz rules.
 *  The policy is manual: a country IE from the AP never overrides it.
 *  OS_WIFI_5G_CHANNEL_MASK (wifi_5g_channel_bit_t) limits 5 GHz to the RLAN bands of
 *  the declaration of conformity, 5150-5350 MHz (ch 36-64) and 5470-5725 MHz
 *  (ch 100-140); 5725-5875 MHz (ch 144+, SRD per EN 300 440) stays off.
 *  Override with -D OS_WIFI_COUNTRY_CODE=\"XX\" for builds outside the EU. */
#if defined(ESP32)
	#ifndef OS_WIFI_COUNTRY_CODE
		#define OS_WIFI_COUNTRY_CODE "EU"
	#endif
	#ifndef OS_WIFI_5G_CHANNEL_MASK
		#define OS_WIFI_5G_CHANNEL_MASK 0x000FFFFEUL // bit 1 (ch 36) .. bit 19 (ch 140)
	#endif
	/** IEEE 802.15.4 (Zigbee) transmit power setting in dBm, coordinator and end
	 *  device. The VDE radio report 348067-TL7-1 (EN 300 328, EIRP + spurious) was
	 *  measured with 12 dBm (EIRP 7,0 dBm); a higher value is not covered by the
	 *  declaration of conformity OSPRO-EU-001. */
	#ifndef OS_ZB_TX_POWER_DBM
		#define OS_ZB_TX_POWER_DBM 12
	#endif
#endif

/** Station macro defines */
#define STN_TYPE_STANDARD    0x00 // standard solenoid station
#define STN_TYPE_RF          0x01	// Radio Frequency (RF) station
#define STN_TYPE_REMOTE_IP   0x02	// Remote OpenSprinkler station (by IP)
#define STN_TYPE_GPIO        0x03	// direct GPIO station
#define STN_TYPE_HTTP        0x04	// HTTP station
#define STN_TYPE_HTTPS       0x05	// HTTPS station
#define STN_TYPE_REMOTE_OTC  0x06 // Remote OpenSprinkler station (by OTC)
#define STN_TYPE_RS485	     0x07 // RS485 station
#define STN_TYPE_GARDENA     0x08 // Gardena smart system station
#define STN_TYPE_ZIGBEE      0x09 // Zigbee smart valve station
#define STN_TYPE_OTHER       0xFF

/** Notification macro defines */
#define NOTIFY_PROGRAM_SCHED   0x0001
#define NOTIFY_SENSOR1         0x0002
#define NOTIFY_FLOWSENSOR      0x0004
#define NOTIFY_WEATHER_UPDATE  0x0008
#define NOTIFY_REBOOT          0x0010
#define NOTIFY_STATION_OFF     0x0020
#define NOTIFY_SENSOR2         0x0040
#define NOTIFY_RAINDELAY       0x0080
#define NOTIFY_STATION_ON      0x0100
#define NOTIFY_FLOW_ALERT      0x0200
#define NOTIFY_CURR_ALERT      0x0400
#define NOTIFY_MONTHLY_REPORT  0x0800
#define NOTIFY_NOFLOW          0x1000
#define NOTIFY_PIPE_BURST      0x2000
#define NOTIFY_MONITOR_LOW     0x4000
#define NOTIFY_MONITOR_MID     0x8000
#define NOTIFY_MONITOR_HIGH   0x10000
#define NOTIFY_PROGRAM_END    0x20000

/** Queue Insertion Mode */
enum {
	QUEUE_OPTION_APPEND = 0,
	QUEUE_OPTION_INSERT_FRONT,
	QUEUE_OPTION_REPLACE
};

enum {
	CURR_ALERT_TYPE_UNDER = 0,		// undercurrent when running a station
	CURR_ALERT_TYPE_OVER_STATION,	// overcurrent when turning on a station
	CURR_ALERT_TYPE_OVER_SYSTEM		// overcurrent while system is running
};

/** HTTP request macro defines */
#define HTTP_RQT_SUCCESS       0
#define HTTP_RQT_NOT_RECEIVED  -1
#define HTTP_RQT_CONNECT_ERR   -2
#define HTTP_RQT_TIMEOUT       -3
#define HTTP_RQT_EMPTY_RETURN  -4
#define HTTP_RQT_PENDING       -5
#define HTTP_RQT_STALE         -6
#define HTTP_RQT_NOT_ENOUGH_SPACE -7  // not enough flash/filesystem space to store a new entry

/** Sensor macro defines */
#define SENSOR_TYPE_NONE    0x00
#define SENSOR_TYPE_RAIN    0x01  // rain sensor
#define SENSOR_TYPE_FLOW    0x02  // flow sensor
#define SENSOR_TYPE_SOIL    0x03  // soil moisture sensor
#define SENSOR_TYPE_PSWITCH 0xF0  // program switch sensor
#define SENSOR_TYPE_OTHER   0xFF

#define FLOWCOUNT_RT_WINDOW   1000  // flow count divisor (for computing real-time flow rate)

/** Reboot cause */
#define REBOOT_CAUSE_NONE   0
#define REBOOT_CAUSE_RESET  1
#define REBOOT_CAUSE_BUTTON 2
#define REBOOT_CAUSE_RSTAP  3
#define REBOOT_CAUSE_TIMER  4
#define REBOOT_CAUSE_WEB    5
#define REBOOT_CAUSE_WIFIDONE     6
#define REBOOT_CAUSE_FWUPDATE     7
#define REBOOT_CAUSE_WEATHER_FAIL 8
#define REBOOT_CAUSE_NETWORK_FAIL 9
#define REBOOT_CAUSE_NTP          10
#define REBOOT_CAUSE_PROGRAM      11
#define REBOOT_CAUSE_LOOP_STALL   12  // main loop stopped advancing (loop_guard.cpp)
// 13-16 are derived from the hardware reset reason when the firmware did not
// record a cause itself (nvdata still says POWERON): an unplanned restart is
// no longer reported as "power on" (ticket 8V1-8LT-M81W).
#define REBOOT_CAUSE_CRASH        13  // exception / panic
#define REBOOT_CAUSE_WATCHDOG     14  // hardware or software watchdog
#define REBOOT_CAUSE_BROWNOUT     15  // supply voltage dip (ESP32 brownout detector)
#define REBOOT_CAUSE_SOFTWARE     16  // software reset without a recorded cause
#define REBOOT_CAUSE_POWERON      99


/** WiFi defines */
#if !defined(ESP32)
#define WIFI_MODE_AP       0xA9
#define WIFI_MODE_STA      0x2A
#endif

#define OS_STATE_INITIAL        0
#define OS_STATE_CONNECTING     1
#define OS_STATE_CONNECTED      2
#define OS_STATE_TRY_CONNECT    3
#define OS_STATE_WAIT_REBOOT    4

#define LED_FAST_BLINK 100
#define LED_SLOW_BLINK 500

/** Irrigation extensions (irrigation_ext.cpp): water balance per zone, leak
 *  detection with thresholds and crop steering. Not built for the ESP8266
 *  (heap and flash are too tight there); -D DISABLE_IRRIGATION_EXT removes
 *  them from any build. Without configuration they do nothing. */
#if (defined(ESP32) || defined(OSPI) || (defined(DEMO) && !defined(ARDUINO))) && !defined(DISABLE_IRRIGATION_EXT)
#define OS_ENABLE_IRRIGATION_EXT
#endif

/** Storage / zone expander defines */
#if defined(ARDUINO)
	#define MAX_EXT_BOARDS    8  // maximum number of 8-zone expanders (each 16-zone expander counts as 2)
#else
	#define MAX_EXT_BOARDS    24 // allow more zones for linux-based firmwares
#endif

#define MAX_NUM_BOARDS    (1+MAX_EXT_BOARDS)  // maximum number of 8-zone boards including expanders
#define MAX_NUM_STATIONS  (MAX_NUM_BOARDS*8)  // maximum number of stations
#define STATION_NAME_SIZE 32    // maximum number of characters in each station name
#define MAX_SOPTS_SIZE    320   // maximum string option size

#define STATION_SPECIAL_DATA_SIZE  (TMP_BUFFER_SIZE - STATION_NAME_SIZE - 12)

/** Default string option values */
#define DEFAULT_PASSWORD          "a6d82bced638de3def1e9bbb4983225c"  // md5 of 'opendoor'
#define DEFAULT_LOCATION          "49.484018,8.475593"  // Mannheim,Germany
#define DEFAULT_JAVASCRIPT_URL    "https://ui.opensprinklershop.de/js"
#define DEFAULT_WEATHER_URL       "weather.opensprinkler.com"
#define DEFAULT_IFTTT_URL         "maker.ifttt.com"
#define DEFAULT_PUSH_URL          "https://io.opensprinklershop.de/wp-json/ospf/v1/event"
#define DEFAULT_OTC_SERVER_DEV     "ws.cloud.openthings.io"
#define DEFAULT_OTC_PORT_DEV       80
#define DEFAULT_OTC_SERVER_APP    "cloud.openthings.io"
#define DEFAULT_OTC_PORT_APP       443
#define DEFAULT_OTC_TOKEN_LENGTH   32
#define DEFAULT_DEVICE_NAME       "My OpenSprinkler"
#define DEFAULT_EMPTY_STRING      ""
#define DEFAULT_UNDERCURRENT_THRESHOLD 100 // in mA
#define DEFAULT_OVERCURRENT_LIMIT 1200 // in mA
#define OVERCURRENT_INRUSH_EXTRA   600 // in mA, extra margin for inrush
#define OVERCURRENT_DC_EXTRA      1200 // in mA, extra margin for DC controller
#define DEFAULT_LATCH_BOOST_VOLTAGE  9 // default latch boost voltage in volt
#define DEFAULT_TARGET_PD_VOLTAGE   75 // default target voltage (unit: 100mV, so 75 means 7500mV ot 7.5V)

#if (defined(__AVR_ATmega1284P__) || defined(__AVR_ATmega1284__))
	#define OS_AVR
#else  // all non-AVR platforms support OTF, EMAIL and HTTPS
	// DEMO builds on Windows/native may not have OTF/SSL deps; OSPI demo still should.
	#if !defined(DEMO) || defined(OSPI)
		#if !defined(DISABLE_OTF)
			#define USE_OTF
		#endif
		#define SUPPORT_EMAIL
		#define SUPPORT_HTTPS
	#endif
#endif

#if !defined(OS_ETH_TOE)
  #define OS_ETH_TOE 0
#endif

/* Weather Adjustment Methods */
enum {
	WEATHER_METHOD_MANUAL = 0,
	WEATHER_METHOD_ZIMMERMAN,
	WEATHER_METHOD_AUTORAINDELAY,
	WEATHER_METHOD_ETO,
	WEATHER_METHOD_MONTHLY,
	NUM_WEATHER_METHODS
};

/* Master */
enum {
	MASTER_1 = 0,
	MASTER_2,
	NUM_MASTER_ZONES,
};

enum {
	MASOPT_SID = 0,
	MASOPT_ON_ADJ,
	MASOPT_OFF_ADJ,
	NUM_MASTER_OPTS,
};

enum {
	BELOW_MODE_NONE = 0, // no below handling
	BELOW_MINIMAL_PERCENT, // adjust runtime to minimal percentage
	BELOW_DISABLED_PERCENT, // disable stations if runtime is below minimal percentage
	BELOW_MINIMAL_SECONDS, // adjust runtime to minimal seconds if runtime is below seconds
	BELOW_DISABLED_SECONDS, // disable stations if runtime is shorter than seconds
	BELOW_MINIMAL_MINUTES, // adjust station to minutes if runtime is below minutes
	BELOW_DISABLED_MINUTES, // disable stations if runtime is shorter than minutes
	NUM_BELOW_MODES,
};

// Sequential Groups
#define NUM_SEQ_GROUPS		4
#define NUM_SCHED_GROUPS	(NUM_SEQ_GROUPS + 1)
#define PARALLEL_GROUP_ID	255

/** Macro define of each option
  * Refer to OpenSprinkler.cpp for details on each option
  */
enum {
	IOPT_FW_VERSION=0,// read-only (ro)
	IOPT_TIMEZONE,
	IOPT_USE_NTP,
	IOPT_USE_DHCP,
	IOPT_STATIC_IP1,
	IOPT_STATIC_IP2,
	IOPT_STATIC_IP3,
	IOPT_STATIC_IP4,
	IOPT_GATEWAY_IP1,
	IOPT_GATEWAY_IP2,
	IOPT_GATEWAY_IP3,
	IOPT_GATEWAY_IP4,
	IOPT_HTTPPORT_0,
	IOPT_HTTPPORT_1,
	IOPT_HW_VERSION, //ro
	IOPT_EXT_BOARDS,
	IOPT_SEQUENTIAL_RETIRED, //ro
	IOPT_STATION_DELAY_TIME,
	IOPT_MASTER_STATION,
	IOPT_MASTER_ON_ADJ,
	IOPT_MASTER_OFF_ADJ,
	IOPT_URS_RETIRED, // ro
	IOPT_RSO_RETIRED, // ro
	IOPT_WATER_PERCENTAGE,
	IOPT_DEVICE_ENABLE, // editable through jc
	IOPT_IGNORE_PASSWORD,
	IOPT_DEVICE_ID,
	IOPT_LCD_CONTRAST,
	IOPT_LCD_BACKLIGHT,
	IOPT_LCD_DIMMING,
	IOPT_BOOST_TIME,
	IOPT_USE_WEATHER,
	IOPT_NTP_IP1,
	IOPT_NTP_IP2,
	IOPT_NTP_IP3,
	IOPT_NTP_IP4,
	IOPT_ENABLE_LOGGING,
	IOPT_MASTER_STATION_2,
	IOPT_MASTER_ON_ADJ_2,
	IOPT_MASTER_OFF_ADJ_2,
	IOPT_FW_MINOR, //ro
	IOPT_PULSE_RATE_0,
	IOPT_PULSE_RATE_1,
	IOPT_REMOTE_EXT_MODE, // editable through jc
	IOPT_DNS_IP1,
	IOPT_DNS_IP2,
	IOPT_DNS_IP3,
	IOPT_DNS_IP4,
	IOPT_SPE_AUTO_REFRESH,
	IOPT_NOTIF_ENABLE,
	IOPT_SENSOR1_TYPE,
	IOPT_SENSOR1_OPTION,
	IOPT_SENSOR2_TYPE,
	IOPT_SENSOR2_OPTION,
	IOPT_SENSOR1_ON_DELAY,
	IOPT_SENSOR1_OFF_DELAY,
	IOPT_SENSOR2_ON_DELAY,
	IOPT_SENSOR2_OFF_DELAY,
	IOPT_SUBNET_MASK1,
	IOPT_SUBNET_MASK2,
	IOPT_SUBNET_MASK3,
	IOPT_SUBNET_MASK4,
	IOPT_FORCE_WIRED,
	IOPT_LATCH_ON_VOLTAGE,
	IOPT_LATCH_OFF_VOLTAGE,
	IOPT_NOTIF2_ENABLE,
	IOPT_I_MIN_THRESHOLD,
	IOPT_I_MAX_LIMIT,
	IOPT_TARGET_PD_VOLTAGE,
	IOPT_RESERVED_TEMPCON, // removed: temp conversion moved to client app
	IOPT_RESERVED_COMBCHART, // removed: combine chart moved to client app
	IOPT_WIFI_MODE, //ro
	IOPT_RESET,     //ro
	IOPT_BELOW_HANDLING,
	IOPT_BELOW1,
	IOPT_BELOW2,
	IOPT_NOTIF3_ENABLE,
	IOPT_NOTIF4_ENABLE,
	IOPT_RAINMAKER_ENABLE, ///< 0 = off (default); 1 = init RainMaker on connect
	IOPT_INVERT_GROUP_SCHEDULING, ///< 0 = default: same group sequential; 1 = invert: same group parallel
	IOPT_FLOW_PULSE_DIV_0, ///< low byte of flow pulse divisor (effective volume = pulse_rate/100/divisor)
	IOPT_FLOW_PULSE_DIV_1, ///< high byte of flow pulse divisor
	IOPT_WIFI_MODEM_SLEEP, ///< ESP8266 WiFi modem sleep: 0 = off/full power (default, fewer disconnects); 1 = modem sleep (lower power, better weak-signal RX)
	IOPT_UI_SOURCE,   ///< web UI source (ui_local.h UiSource): 0 external first / device copy when offline, 1 device only, 2 external only, 3 unset (migrated on first boot)
	IOPT_UI_FALLBACK, ///< seconds the browser waits for the external loader before it switches to the device copy (0 = only on load error, default 6)
	NUM_IOPTS // total number of integer options
};

enum {
	SOPT_PASSWORD=0,
	SOPT_LOCATION,
	SOPT_JAVASCRIPTURL,
	SOPT_WEATHERURL,
	SOPT_WEATHER_OPTS,
	SOPT_IFTTT_KEY, // todo: make this IFTTT config just like MQTT
	SOPT_STA_SSID,
	SOPT_STA_PASS,
	SOPT_MQTT_OPTS,
	SOPT_OTC_OPTS,
	SOPT_DEVICE_NAME,
	SOPT_STA_BSSID_CHL, // wifi extra info: bssid and channel
	SOPT_EMAIL_OPTS,
	SOPT_FYTA_OPTS,
	SOPT_GARDENA_OPTS,
	SOPT_PUSH_OPTS, // firmware-initiated push forwarder config {"en":0/1,"url":"..."}
	NUM_SOPTS // total number of string options
};

/** Log Data Type */
#define LOGDATA_STATION    0x00
#define LOGDATA_SENSOR1    0x01
#define LOGDATA_RAINDELAY  0x02
#define LOGDATA_WATERLEVEL 0x03
#define LOGDATA_FLOWSENSE  0x04
#define LOGDATA_SENSOR2    0x05
#define LOGDATA_CURRENT    0x80

#undef OS_HW_VERSION

/** Hardware defines */
#if defined(OS_AVR) // for OS 2.3

	#define OS_HW_VERSION   (OS_HW_VERSION_BASE+23)
	#define PIN_FREE_LIST   {2,10,12,13,14,15,18,19}  // Free GPIO pins

	// hardware pins
	#define PIN_BUTTON_1      31    // button 1
	#define PIN_BUTTON_2      30    // button 2
	#define PIN_BUTTON_3      29    // button 3
	#define PIN_RFTX          28    // RF data pin
	#define PORT_RF        PORTA
	#define PINX_RF        PINA3
	#define PIN_SR_LATCH       3    // shift register latch pin
	#define PIN_SR_DATA       21    // shift register data pin
	#define PIN_SR_CLOCK      22    // shift register clock pin
	#define PIN_SR_OE          1    // shift register output enable pin

	// regular 16x2 LCD pin defines
	#define PIN_LCD_RS        19    // LCD rs pin
	#define PIN_LCD_EN        18    // LCD enable pin
	#define PIN_LCD_D4        20    // LCD d4 pin
	#define PIN_LCD_D5        21    // LCD d5 pin
	#define PIN_LCD_D6        22    // LCD d6 pin
	#define PIN_LCD_D7        23    // LCD d7 pin
	#define PIN_LCD_BACKLIGHT 12    // LCD backlight pin
	#define PIN_LCD_CONTRAST  13    // LCD contrast pin

	// DC controller pin defines
	#define PIN_BOOST         20    // booster pin
	#define PIN_BOOST_EN      23    // boost voltage enable pin

	#define PIN_ETHER_CS       4    // Ethernet controller chip select pin
	#define PIN_SENSOR1       11    //
	#define PIN_SD_CS          0    // SD card chip select pin
	#define PIN_FLOWSENSOR_INT 1    // flow sensor interrupt pin (INT1)
	#define PIN_EXP_SENSE      4    // expansion board sensing pin (A4)
	#define PIN_CURR_SENSE     7    // current sensing pin (A7)
	#define PIN_CURR_DIGITAL  24    // digital pin index for A7

	#define ETHER_BUFFER_SIZE   2048
	#define ETHER_BUFFER_SIZE_L   (ETHER_BUFFER_SIZE*2)

	#define 	wdt_reset()   __asm__ __volatile__ ("wdr")  // watchdog timer reset

	#define pinModeExt        pinMode
	#define digitalReadExt    digitalRead
	#define digitalWriteExt   digitalWrite

	#define USE_DISPLAY
	#define USE_LCD
#elif defined(ESP8266) || defined(ESP32) // for ESP8266 / ESP32

	#if defined(ESP32)
		// ESP32 variant should report OpenSprinkler hardware version 4.0
		#define OS_HW_VERSION    (OS_HW_VERSION_BASE+40)
	#else
		#define OS_HW_VERSION    (OS_HW_VERSION_BASE+30)
	#endif
	#define IOEXP_PIN        0x80 // base for pins on main IO expander
	#define MAIN_I2CADDR     0x20 // main IO expander I2C address
	#define ACDR_I2CADDR     0x21 // ac driver I2C address
	#define DCDR_I2CADDR     0x22 // dc driver I2C address
	#define LADR_I2CADDR     0x23 // latch driver I2C address
	#define EXP_I2CADDR_BASE 0x24 // base of expander I2C address
	#define LCD_I2CADDR      0x3C // 128x64 OLED display I2C address
	#define EEPROM_I2CADDR   0x50 // 24C02 EEPROM I2C address
	#define CH224_I2CADDR    0x22 // CH224A/Q I2C address

	#if !defined(ESP32)
	#define PIN_CURR_SENSE    A0    // current sensing pin
	#define PIN_LATCH_VOLT_SENSE A0 // latch voltage sensing pin
	#endif
	#define PIN_FREE_LIST     {} // no free GPIO pin at the moment
#if defined(ESP32)
	#define ETHER_BUFFER_SIZE   4096
	#define ETHER_BUFFER_SIZE_L   (ETHER_BUFFER_SIZE*2)
#else
	#define ETHER_BUFFER_SIZE   2048
	#define ETHER_BUFFER_SIZE_L   (ETHER_BUFFER_SIZE+100)
#endif

	/* Original OS30 pin defines */
	//#define V0_MAIN_INPUTMASK 0b00001010 // main input pin mask
	// pins on main PCF8574 IO expander have pin numbers IOEXP_PIN+i
#if !defined(ESP32)
	#define PIN_CURR_SENSE    A0    // current sensing pin
	#define PIN_LATCH_VOLT_SENSE A0 // latch voltage sensing pin

	#define V0_IO_CONFIG         0x1F00 // config bits
	#define V0_IO_OUTPUT         0x1F00 // output bits
	#define V0_PIN_BUTTON_1      IOEXP_PIN+1 // button 1
	#define V0_PIN_BUTTON_2      0           // button 2
	#define V0_PIN_BUTTON_3      IOEXP_PIN+3 // button 3
	#define V0_PIN_RFRX          14
	#define V0_PIN_PWR_RX        IOEXP_PIN+0
	#define V0_PIN_RFTX          16
	#define V0_PIN_PWR_TX        IOEXP_PIN+2
	#define V0_PIN_BOOST         IOEXP_PIN+6
	#define V0_PIN_BOOST_EN      IOEXP_PIN+7
	#define V0_PIN_SENSOR1       12 // sensor 1
	#define V0_PIN_SENSOR2       13 // sensor 2

	/* OS31 pin defines */
	// pins on PCA9555A IO expander have pin numbers IOEXP_PIN+i
	#define V1_IO_CONFIG         0x1F00 // config bits
	#define V1_IO_OUTPUT         0x1F00 // output bits
	#define V1_PIN_BUTTON_1      IOEXP_PIN+10 // button 1
	#define V1_PIN_BUTTON_2      IOEXP_PIN+11 // button 2
	#define V1_PIN_BUTTON_3      IOEXP_PIN+12 // button 3
	#define V1_PIN_RFRX          14
	#define V1_PIN_RFTX          16
	#define V1_PIN_IOEXP_INT     12
	#define V1_PIN_BOOST         IOEXP_PIN+13
	#define V1_PIN_BOOST_EN      IOEXP_PIN+14
	#define V1_PIN_LATCH_COM     IOEXP_PIN+15
	#define V1_PIN_SENSOR1       IOEXP_PIN+8 // sensor 1
	#define V1_PIN_SENSOR2       IOEXP_PIN+9 // sensor 2

	/* OS32 pin defines */
	// pins on PCA9555A IO expander have pin numbers IOEXP_PIN+i
	#define V2_IO_CONFIG         0x1000 // config bits
	#define V2_IO_OUTPUT         0x1E00 // output bits
	#define V2_PIN_BUTTON_1      2 // button 1
	#define V2_PIN_BUTTON_2      0 // button 2
	#define V2_PIN_BUTTON_3      IOEXP_PIN+12 // button 3
	#define V2_PIN_RFTX          15
	#define V2_PIN_BOOST         IOEXP_PIN+13
	#define V2_PIN_BOOST_EN      IOEXP_PIN+14
	#define V2_PIN_LATCH_COMA    IOEXP_PIN+8  // latch COM+ (anode)
	#define V2_PIN_SRLAT         IOEXP_PIN+9  // shift register latch
	#define V2_PIN_SRCLK         IOEXP_PIN+10 // shift register clock
	#define V2_PIN_SRDAT         IOEXP_PIN+11 // shift register data
	#define V2_PIN_LATCH_COMK    IOEXP_PIN+15 // latch COM- (cathode)
	#define V2_PIN_SENSOR1       3  // sensor 1
	#define V2_PIN_SENSOR2       10 // sensor 2
	#define V2_PIN_BOOST_SEL     IOEXP_PIN+8

	#define PIN_ETHER_CS       16 // Ethernet CS (chip select pin) is 16 on OS 3.2 and above
	#define ETHER_SPI_CLOCK    10000000L // SPI clock for Ethernet (e.g. 10MHz)

	/* To accommodate different OS30 versions, we use software defines pins */
    extern unsigned char PIN_BUTTON_1;
    extern unsigned char PIN_BUTTON_2;
    extern unsigned char PIN_BUTTON_3;
    extern unsigned char PIN_RFRX;
    extern unsigned char PIN_RFTX;
    extern unsigned char PIN_BOOST;
    extern unsigned char PIN_BOOST_EN;
    extern unsigned char PIN_LATCH_COM;
    extern unsigned char PIN_LATCH_COMA;
    extern unsigned char PIN_LATCH_COMK;
    extern unsigned char PIN_SENSOR1;
    extern unsigned char PIN_SENSOR2;
    extern unsigned char PIN_IOEXP_INT;

#else // ESP32
#include <pins_arduino.h>

#if defined(ESP32C5)
/* OS33 ESP32-C6 pin defines */
	#define PIN_CURR_SENSE    A1    // current sensing pin
	#define PIN_LATCH_VOLT_SENSE A1 // latch voltage sensing pin
	#define PIN_LATCH_COM     -1  // set latch com pin

	// pins on PCA9555A IO expander have pin numbers IOEXP_PIN+i
	#define IO_CONFIG         0x1000 // config bits
	#define IO_OUTPUT         0x1E00 // output bits
	#define PIN_BUTTON_1      10 // button 1 (8266:2)
	#define PIN_BUTTON_2      28 // button 2 (8266:0)
	#define PIN_BUTTON_3      IOEXP_PIN+12 // button 3
	#define PIN_RFTX          24 // 8266:15
	#define PIN_BOOST         IOEXP_PIN+13
	#define PIN_BOOST_EN      IOEXP_PIN+14
	#define PIN_LATCH_COMA    IOEXP_PIN+8  // latch COM+ (anode)
	#define V2_PIN_SRLAT      IOEXP_PIN+9  // shift register latch
	#define V2_PIN_SRCLK      IOEXP_PIN+10 // shift register clock
	#define V2_PIN_SRDAT      IOEXP_PIN+11 // shift register data
	#define PIN_LATCH_COMK    IOEXP_PIN+15 // latch COM- (cathode)
	#define PIN_SENSOR1       12  // sensor 1 (8266:3)
	#define PIN_SENSOR2       9   // sensor 2	(8266:10)
	#define MIO2              4   // 13  // QIO IO2 for external flash
	#define MIO3              23  // 14  // QIO IO3 for external flash

	#define PIN_FREE1         25
	#define PIN_FREE2         26
	#define PIN_FREE3         7

	#define OS_SPI_SCK        6
	#define OS_SPI_MISO       14
	#define OS_SPI_MOSI       13

	// W5500 Ethernet: SCK=6, MISO=14, MOSI=13, CS=3, RST=EN(hardwired HIGH)
	#define PIN_ETHER_CS       3  // Ethernet CS (chip select pin)
	#define PIN_EXT_FLASH_CS   5  // external flash CS pin
	#define PIN_ETHER_IRQ     27   // W5500 INT pin on GPIO27
	#define PIN_ETHER_RESET   -1  // RESET hardwired to EN (always HIGH)
#endif

#endif
	#define USE_DISPLAY
	#define USE_SSD1306

#elif defined(OSPI) // for OSPi

	#define OS_HW_VERSION    OSPI_HW_VERSION_BASE
	#define PIN_SR_LATCH      22    // shift register latch pin
	#define PIN_SR_DATA       27    // shift register data pin
	#define PIN_SR_DATA_ALT   21    // shift register data pin (alternative, for RPi 1 rev. 1 boards)
	#define PIN_SR_CLOCK       4    // shift register clock pin
	#define PIN_SR_OE         17    // shift register output enable pin
	#define PIN_SENSOR1       14
	#define PIN_SENSOR2       23
	#define PIN_RFTX          15    // RF transmitter pin
	#define PIN_BUTTON_1      24    // button 1
	#define PIN_BUTTON_2      18    // button 2
	#define PIN_BUTTON_3      10    // button 3

	#define PIN_FREE_LIST       {5,6,7,8,9,11,12,13,16,19,20,21,23,25,26}  // free GPIO pins
	#define ETHER_BUFFER_SIZE   16384
	#define ETHER_BUFFER_SIZE_L   (ETHER_BUFFER_SIZE+4096)

	#define SDA 0
	#define SCL 0

	#define USE_DISPLAY
	#define USE_SSD1306

#else // for demo / simulation
	// use fake hardware pins
	#if defined(DEMO)
		#define OS_HW_VERSION 255   // assign hardware number 255 to DEMO firmware
	#else
		#define OS_HW_VERSION SIM_HW_VERSION_BASE
	#endif
	#define PIN_SR_LATCH    0
	#define PIN_SR_DATA     0
	#define PIN_SR_CLOCK    0
	#define PIN_SR_OE       0
	#define PIN_SENSOR1     0
	#define PIN_SENSOR2     0
	#define PIN_RFTX        0
	#define PIN_FREE_LIST  {}
	#define ETHER_BUFFER_SIZE   16384
	#define ETHER_BUFFER_SIZE_L   (ETHER_BUFFER_SIZE+4096)

#endif

#if defined(ENABLE_DEBUG) /** Serial debug functions */

#include "debug_log.h"

#if defined(ESP8266)
#define DEBUG_LOG_BUFFER_SIZE 2048
#elif defined(ESP32) || defined(OSPI)
#define DEBUG_LOG_BUFFER_SIZE 16384
#else
#define DEBUG_LOG_BUFFER_SIZE 4096
#endif

#if defined(ARDUINO)
#define DEBUG_BEGIN(x)   {Serial.begin(x); debug_buffer.begin(DEBUG_LOG_BUFFER_SIZE);}
#define DEBUG_PRINT(x)   {Serial.print(x); debug_buffer.print(x);}
#define DEBUG_PRINTLN(x) {Serial.println(x); debug_buffer.println(x);}
// Allow passing both plain C strings and F("...") (const __FlashStringHelper*).
#define DEBUG_PRINTF(msg, ...)    {Serial.printf((const char*)msg, ##__VA_ARGS__); debug_buffer.printf((const char*)msg, ##__VA_ARGS__);}
#else
#include <stdio.h>
#include <string>
#define DEBUG_BEGIN(x)          {debug_buffer.begin(DEBUG_LOG_BUFFER_SIZE);}  /** Serial debug functions */
inline  void DEBUG_PRINT(char c) {fprintf(stdout, "%c", c); debug_buffer.print(c);}
inline  void DEBUG_PRINT(int x) {fprintf(stdout, "%d", x); debug_buffer.print(x);}
inline  void DEBUG_PRINT(unsigned int x) {fprintf(stdout, "%u", x); debug_buffer.print(x);}
inline  void DEBUG_PRINT(long x) {fprintf(stdout, "%ld", x); debug_buffer.print(x);}
inline  void DEBUG_PRINT(unsigned long x) {fprintf(stdout, "%lu", x); debug_buffer.print(x);}
inline  void DEBUG_PRINT(long long x) {fprintf(stdout, "%lld", x); debug_buffer.print((long)x);}
inline  void DEBUG_PRINT(unsigned long long x) {fprintf(stdout, "%llu", x); debug_buffer.print((unsigned long)x);}
inline  void DEBUG_PRINT(double x) {fprintf(stdout, "%g", x); debug_buffer.print(x);}
inline  void DEBUG_PRINT(float x) {fprintf(stdout, "%g", (double)x); debug_buffer.print((double)x);}
inline  void DEBUG_PRINT(const char* s) {fprintf(stdout, "%s", s); debug_buffer.print(s);}
inline  void DEBUG_PRINT(const std::string& s) {fprintf(stdout, "%s", s.c_str()); debug_buffer.print(s.c_str());}
#define DEBUG_PRINTLN(x)        {DEBUG_PRINT(x);fprintf(stdout, "\n"); debug_buffer.println();}
#define DEBUG_PRINTF(msg, ...)    {fprintf(stdout, msg, ##__VA_ARGS__); debug_buffer.printf(msg, ##__VA_ARGS__);}
#endif

#else
#if defined(ARDUINO)
// work-around for PIN_SENSOR1 on OS3.2 and above
#define DEBUG_BEGIN(x)   {Serial.begin(115200); Serial.end();}
#else
#define DEBUG_BEGIN(x)   {}
#endif
#define DEBUG_PRINT(x)   {}
#define DEBUG_PRINTLN(x) {}
#define DEBUG_PRINTF(x, ...)  {}
#endif

/** Re-define avr-specific (e.g. PGM) types to use standard types */
#if !defined(ARDUINO)
	#include <stdio.h>
	#include <stdlib.h>
	#include <string.h>
	#include <stddef.h>
	// MinGW provides itoa/ultoa already (different signature). Avoid redefining there.
	#if !(defined(_WIN32) || defined(__MINGW32__) || defined(__MINGW64__))
	inline char* itoa(int v, char *s, int b)   {(void)b; sprintf(s, "%d", v); return s;}
	inline char* ultoa(unsigned long v, char *s, int b) {(void)b; sprintf(s, "%lu", v); return s;}
	#endif
	#define pgm_read_byte(x) *(x)
	#define PSTR(x)      x
	#define F(x)         x
	#define strcat_P     strcat
	#define strncat_P    strncat
	#define strcpy_P     strcpy
	#define memcpy_P     memcpy
	#define strncpy_P    strncpy
	#define strlen_P     strlen
	#define snprintf_P    snprintf
	#define pgm_read_word(x)  (*(x))
	#define pgm_read_dword(x) (*(x))
	#define pgm_read_ptr(x)   (*(x))
	#include<string>
	#define String       string
	using namespace std;
	#define PROGMEM
	typedef const char* PGM_P;
	typedef unsigned int uint;
	typedef unsigned char   uint8_t;
	typedef uint8_t byte;
	typedef short           int16_t;
	typedef unsigned short  uint16_t;
	typedef bool boolean;
	#define pinModeExt      pinMode
	#define digitalReadExt  digitalRead
	#define digitalWriteExt digitalWrite
#endif

/** Other defines */
// button values
#define BUTTON_1            0x01
#define BUTTON_2            0x02
#define BUTTON_3            0x04

// button status values
#define BUTTON_NONE         0x00  // no button pressed
#define BUTTON_MASK         0x0F  // button status mask
#define BUTTON_FLAG_HOLD    0x80  // long hold flag
#define BUTTON_FLAG_DOWN    0x40  // down flag
#define BUTTON_FLAG_UP      0x20  // up flag

// button timing values
#define BUTTON_DELAY_MS        1  // short delay (milliseconds)
#define BUTTON_HOLD_MS      1000  // long hold expiration time (milliseconds)

// button mode values
#define BUTTON_WAIT_NONE       0  // do not wait, return value immediately
#define BUTTON_WAIT_RELEASE    1  // wait until button is release
#define BUTTON_WAIT_HOLD       2  // wait until button hold time expires

#define DISPLAY_MSG_MS      2000  // message display time (milliseconds)

// ====== Global buffer declarations ======
// These buffers are defined in main.cpp and used throughout the codebase
// For PSRAM-enabled ESP32 boards, they are dynamically allocated
// For other platforms, they are statically allocated
#if defined(ESP32) && defined(BOARD_HAS_PSRAM)
  extern char* ether_buffer;
  extern char* tmp_buffer;
#else
  extern char ether_buffer[];
  extern char tmp_buffer[];
#endif

// ====== Utility macros ======

/** Safe strncpy: copies src into dest and always null-terminates.
 *  size must be the total size of dest (e.g. sizeof(dest)).
 *  Usage: SAFE_STRNCPY(dest, src, sizeof(dest));
 */
#define SAFE_STRNCPY(dest, src, size) do { \
  strncpy((dest), (src), (size) - 1); \
  (dest)[(size) - 1] = '\0'; \
} while(0)

/** Extract IPv4 bytes from a uint32_t stored in little-endian (lwIP) format.
 *  bytes[0] = first octet, bytes[3] = last octet.
 *  Works identically on Arduino (ESP8266/ESP32) and Linux/OSPI.
 *  Replaces the platform-specific #if ARDUINO / #else blocks.
 *  Usage: uint8_t ip[4]; IP4_EXTRACT_BYTES(ip, ip32_value);
 */
#define IP4_EXTRACT_BYTES(bytes, ip32) do { \
  (bytes)[0] = (uint8_t)((ip32) & 0xFF); \
  (bytes)[1] = (uint8_t)(((ip32) >> 8) & 0xFF); \
  (bytes)[2] = (uint8_t)(((ip32) >> 16) & 0xFF); \
  (bytes)[3] = (uint8_t)(((ip32) >> 24) & 0xFF); \
} while(0)

/** Format a 6-byte MAC address array into "XX:XX:XX:XX:XX:XX\0".
 *  buf must hold at least 18 bytes.
 *  Usage: char buf[18]; MAC_TO_STRING(buf, mac_array); */
#define MAC_TO_STRING(buf, a) snprintf((buf), 18, "%02X:%02X:%02X:%02X:%02X:%02X", \
  (unsigned)(a)[0], (unsigned)(a)[1], (unsigned)(a)[2], \
  (unsigned)(a)[3], (unsigned)(a)[4], (unsigned)(a)[5])

#endif  // _DEFINES_H
