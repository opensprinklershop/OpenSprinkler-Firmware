/* OpenSprinkler Unified Firmware
 * Copyright (C) 2015 by Ray Wang (ray@opensprinkler.com)
 *
 * OpenSprinkler library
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

#include "OpenSprinkler.h"
#include "access_keys.h"
#include "opensprinkler_server.h"
#include <time.h>
#include "gpio.h"
#include "testmode.h"
#include "program.h"
#include "ArduinoJson.hpp"
#include "eth_w5500.h"
#include "eth_ch390.h"
#include "psram_utils.h"
#include "sunrise.h"
#include "ieee802154_config.h"

#if defined(ESP32)
#include "sensor_gardena.h"
#endif

#if defined(ESP32)
#include <esp_system.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_partition.h>
#include <esp_log.h>
#include <esp_heap_caps.h>
#include <lwip/netdb.h>
#include <lwip/dns.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <driver/gpio.h>
#include <driver/spi_master.h>
#if defined(ESP32C5)
#include "soc/lp_aon_reg.h"
#endif
#include "esp_wifi.h"
#include "custom_cert.h"
#include "acme_client.h"
#endif

#if defined(ESP8266)
#include <lwip/dns.h>
#endif
#include "sensor_ble.h"
#include "sensor_zigbee.h"
#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
#include "sensor_zigbee_gw.h"
#endif
#include "special_station_handlers.h"

#if defined(ESP32)
static void log_net_mem_checkpoint(const char *tag) {
#if defined(ENABLE_DEBUG)
	uint32_t int_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	uint32_t int_min = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	uint32_t ps_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
	uint32_t ps_total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
	DEBUG_PRINTF("[MEM-NET] %s | int=%u KB (min=%u KB) | psram=%u/%u KB\n",
			tag ? tag : "?",
			int_free / 1024,
			int_min / 1024,
			ps_free / 1024,
			ps_total / 1024);
#else
	(void)tag;
#endif
}
#else
static inline void log_net_mem_checkpoint(const char *tag) {
	(void)tag;
}
#endif

/** Declare static data members */
OSMqtt OpenSprinkler::mqtt;
NVConData OpenSprinkler::nvdata = {0};
ConStatus OpenSprinkler::status = {0};
ConStatus OpenSprinkler::old_status = {0};

unsigned char OpenSprinkler::hw_type;
unsigned char OpenSprinkler::hw_rev;
unsigned char OpenSprinkler::nboards;
unsigned char OpenSprinkler::nstations;
unsigned char OpenSprinkler::station_bits[MAX_NUM_BOARDS];
unsigned char OpenSprinkler::engage_booster;
uint16_t OpenSprinkler::baseline_current;
static uint16_t baseline_ema = 0;       // EMA for dynamic baseline tracking
static bool baseline_initialized = false; // whether baseline has been measured

time_os_t OpenSprinkler::sensor1_on_timer;
time_os_t OpenSprinkler::sensor1_off_timer;
time_os_t OpenSprinkler::sensor1_active_lasttime;
time_os_t OpenSprinkler::sensor2_on_timer;
time_os_t OpenSprinkler::sensor2_off_timer;
time_os_t OpenSprinkler::sensor2_active_lasttime;
time_os_t OpenSprinkler::raindelay_on_lasttime;
ulong  OpenSprinkler::pause_timer;

ulong   OpenSprinkler::flowcount_log_start;
ulong   OpenSprinkler::flowcount_rt;
MonthlyWaterData OpenSprinkler::mwdata = {0};
unsigned char    OpenSprinkler::button_timeout;
time_os_t  OpenSprinkler::checkwt_lasttime;
time_os_t  OpenSprinkler::checkwt_success_lasttime;
time_os_t  OpenSprinkler::powerup_lasttime;
uint8_t OpenSprinkler::last_reboot_cause = REBOOT_CAUSE_NONE;
unsigned char    OpenSprinkler::weather_update_flag;

// todo future: the following attribute bytes are for backward compatibility
unsigned char OpenSprinkler::attrib_mas[MAX_NUM_BOARDS];
unsigned char OpenSprinkler::attrib_igs[MAX_NUM_BOARDS];
unsigned char OpenSprinkler::attrib_mas2[MAX_NUM_BOARDS];
unsigned char OpenSprinkler::attrib_igs2[MAX_NUM_BOARDS];
unsigned char OpenSprinkler::attrib_igrd[MAX_NUM_BOARDS];
unsigned char OpenSprinkler::attrib_dis[MAX_NUM_BOARDS];
unsigned char OpenSprinkler::attrib_spe[MAX_NUM_BOARDS];
unsigned char OpenSprinkler::attrib_grp[MAX_NUM_STATIONS];
uint16_t OpenSprinkler::attrib_fas[MAX_NUM_STATIONS];
uint16_t OpenSprinkler::attrib_favg[MAX_NUM_STATIONS];
#if defined(ESP32C5)
uint16_t OpenSprinkler::hw_chip_rev = 0; // ESP32-C5 silicon revision (major*100+minor), set at boot
#endif
unsigned char OpenSprinkler::masters[NUM_MASTER_ZONES][NUM_MASTER_OPTS];
time_os_t OpenSprinkler::masters_last_on[NUM_MASTER_ZONES];
uint8_t OpenSprinkler::master_redirect = 0;
RCSwitch OpenSprinkler::rfswitch;
OSInfluxDB OpenSprinkler::influxdb;

// ether_buffer and tmp_buffer declared in sensors.h
extern ProgramData pd;
extern const char* user_agent_string;
extern unsigned char curr_alert_sid;

#if defined(USE_SSD1306)
	SSD1306Display OpenSprinkler::lcd(0x3c, SDA, SCL);
#elif defined(USE_LCD)
	LiquidCrystal OpenSprinkler::lcd;
#endif

#if defined(ESP8266) || defined(ESP32)
	unsigned char OpenSprinkler::state = OS_STATE_INITIAL;
	unsigned char OpenSprinkler::prev_station_bits[MAX_NUM_BOARDS];
	IOEXP* OpenSprinkler::expanders[MAX_NUM_BOARDS/2];
	IOEXP* OpenSprinkler::mainio; // main controller IO expander object
	IOEXP* OpenSprinkler::drio; // driver board IO expander object
	String OpenSprinkler::wifi_ssid="";
	String OpenSprinkler::wifi_pass="";
	unsigned char OpenSprinkler::wifi_bssid[6]={0};
	unsigned char OpenSprinkler::wifi_channel=255;
	unsigned char OpenSprinkler::wifi_testmode = 0;
#if defined(ESP8266)
	CH224* OpenSprinkler::usbpd;
#endif
	uint8_t OpenSprinkler::actual_pd_voltage = 0;
#elif defined(ARDUINO)
	extern SdFat sd;
#else
	#if defined(OSPI)
		unsigned char OpenSprinkler::pin_sr_data = PIN_SR_DATA;
	#endif
#endif

#if defined(USE_OTF)
	OTCConfig OpenSprinkler::otc;
#endif

/** Option json names (stored in PROGMEM to reduce RAM usage) */
// IMPORTANT: each json name is strictly 5 characters
// with 0 fillings if less
#define OP_JSON_NAME_STEPSIZE 5
// for Integer options
const char iopt_json_names[] PROGMEM =
	"fwv\0\0"
	"tz\0\0\0"
	"ntp\0\0"
	"dhcp\0"
	"ip1\0\0"
	"ip2\0\0"
	"ip3\0\0"
	"ip4\0\0"
	"gw1\0\0"
	"gw2\0\0"
	"gw3\0\0"
	"gw4\0\0"
	"hp0\0\0"
	"hp1\0\0"
	"hwv\0\0"
	"ext\0\0"
	"seq\0\0"
	"sdt\0\0"
	"mas\0\0"
	"mton\0"
	"mtof\0"
	"urs\0\0"
	"rso\0\0"
	"wl\0\0\0"
	"den\0\0"
	"ipas\0"
	"devid"
	"con\0\0"
	"lit\0\0"
	"dim\0\0"
	"bst\0\0"
	"uwt\0\0"
	"ntp1\0"
	"ntp2\0"
	"ntp3\0"
	"ntp4\0"
	"lg\0\0\0"
	"mas2\0"
	"mton2"
	"mtof2"
	"fwm\0\0"
	"fpr0\0"
	"fpr1\0"
	"re\0\0\0"
	"dns1\0"
	"dns2\0"
	"dns3\0"
	"dns4\0"
	"sar\0\0"
	"ife\0\0"
	"sn1t\0"
	"sn1o\0"
	"sn2t\0"
	"sn2o\0"
	"sn1on"
	"sn1of"
	"sn2on"
	"sn2of"
	"subn1"
	"subn2"
	"subn3"
	"subn4"
	"fwire"
	"laton"
	"latof"
	"ife2\0"
	"imin\0"
	"imax\0"
	"tpdv\0"
	"rsv7\0"
	"rsv8\0"
	"wimod"
	"reset"
	"belha"
	"belw1"
	"belw2"
	"ife3\0"
	"ife4\0"
	"rken\0" // IOPT_RAINMAKER_ENABLE: 0=off, 1=on
	"ginv\0" // IOPT_INVERT_GROUP_SCHEDULING: 0=default, 1=invert
	"fpd0\0" // IOPT_FLOW_PULSE_DIV_0
	"fpd1\0" // IOPT_FLOW_PULSE_DIV_1
	"wims\0" // IOPT_WIFI_MODEM_SLEEP: 0=off/full power, 1=modem sleep
	"uisr\0" // IOPT_UI_SOURCE: 0=external first/device copy when offline, 1=device only, 2=external only, 3=unset
	"uifb\0" // IOPT_UI_FALLBACK: seconds before the browser falls back to the device copy (0=only on error)
	;

/** Option prompts (stored in PROGMEM to reduce RAM usage) */
// Each string is strictly 16 characters
// with SPACE fillings if less
const char iopt_prompts[] PROGMEM =
	"Firmware version"
	"Time zone (GMT):"
	"Enable NTP sync?"
	"Enable DHCP?    "
	"Static.ip1:     "
	"Static.ip2:     "
	"Static.ip3:     "
	"Static.ip4:     "
	"Gateway.ip1:    "
	"Gateway.ip2:    "
	"Gateway.ip3:    "
	"Gateway.ip4:    "
	"HTTP Port:      "
	"----------------"
	"Hardware version"
	"# of exp. board:"
	"----------------"
	"Stn. delay (sec)"
	"Master 1 (Mas1):"
	"Mas1  on adjust:"
	"Mas1 off adjust:"
	"----------------"
	"----------------"
	"Watering level: "
	"Device enabled? "
	"Ignore password?"
	"Device ID:      "
	"LCD contrast:   "
	"LCD brightness: "
	"LCD dimming:    "
	"DC boost time:  "
	"Weather algo.:  "
	"NTP server.ip1: "
	"NTP server.ip2: "
	"NTP server.ip3: "
	"NTP server.ip4: "
	"Enable logging? "
	"Master 2 (Mas2):"
	"Mas2  on adjust:"
	"Mas2 off adjust:"
	"Firmware minor: "
	"Pulse rate:     "
	"----------------"
	"As remote ext.? "
	"DNS server.ip1: "
	"DNS server.ip2: "
	"DNS server.ip3: "
	"DNS server.ip4: "
	"Special Refresh?"
	"Notif Enable:   "
	"Sensor 1 type:  "
	"Normally open?  "
	"Sensor 2 type:  "
	"Normally open?  "
	"Sn1 on adjust:  "
	"Sn1 off adjust: "
	"Sn2 on adjust:  "
	"Sn2 off adjust: "
	"Subnet mask1:   "
	"Subnet mask2:   "
	"Subnet mask3:   "
	"Subnet mask4:   "
	"Force wired?    "
	"Latch On Volt.  "
	"Latch Off Volt. "
	"Notif 2 Enable  "
	"I min threshold "
	"I max limit     "
	"Target PD Volt. "
	"Reserved 7      "
	"Reserved 8      "
	"WiFi mode?      "
	"Factory reset?  "
	"Below handling: "
	"Below thr. hi:  "
	"Below thr. lo:  "
	"Notif 3 Enable  "
	"Notif 4 Enable  "
	"RainMaker en.?  "
	"Invert grp sch.?"
	"Flow div low:   "
	"Flow div high:  "
	"WiFi modem sleep"
	"UI source:      "
	"UI fallback sec ";

// string options do not have prompts

/** Option maximum values (stored in PROGMEM to reduce RAM usage) */
const unsigned char iopt_max[] PROGMEM = {
	0,               // IOPT_FW_VERSION (ro)
	108,             // IOPT_TIMEZONE
	1,               // IOPT_USE_NTP
	1,               // IOPT_USE_DHCP
	255,             // IOPT_STATIC_IP1
	255,             // IOPT_STATIC_IP2
	255,             // IOPT_STATIC_IP3
	255,             // IOPT_STATIC_IP4
	255,             // IOPT_GATEWAY_IP1
	255,             // IOPT_GATEWAY_IP2
	255,             // IOPT_GATEWAY_IP3
	255,             // IOPT_GATEWAY_IP4
	255,             // IOPT_HTTPPORT_0
	255,             // IOPT_HTTPPORT_1
	0,               // IOPT_HW_VERSION (ro)
	MAX_EXT_BOARDS,  // IOPT_EXT_BOARDS
	1,               // IOPT_SEQUENTIAL_RETIRED (ro)
	255,             // IOPT_STATION_DELAY_TIME (water_time_encode_signed: ±255 → 0..255)
	MAX_NUM_STATIONS,// IOPT_MASTER_STATION
	255,             // IOPT_MASTER_ON_ADJ (water_time_encode_signed: ±255 → 0..255)
	255,             // IOPT_MASTER_OFF_ADJ (water_time_encode_signed: ±255 → 0..255)
	255,             // IOPT_URS_RETIRED (ro)
	255,             // IOPT_RSO_RETIRED (ro)
	250,             // IOPT_WATER_PERCENTAGE (max 250%)
	1,               // IOPT_DEVICE_ENABLE (boolean; editable via jc not co)
	1,               // IOPT_IGNORE_PASSWORD
	255,             // IOPT_DEVICE_ID
	255,             // IOPT_LCD_CONTRAST
	255,             // IOPT_LCD_BACKLIGHT
	255,             // IOPT_LCD_DIMMING
	255,             // IOPT_BOOST_TIME
	250,             // IOPT_USE_WEATHER
	255,             // IOPT_NTP_IP1
	255,             // IOPT_NTP_IP2
	255,             // IOPT_NTP_IP3
	255,             // IOPT_NTP_IP4
	255,             // IOPT_ENABLE_LOGGING
	MAX_NUM_STATIONS,// IOPT_MASTER_STATION_2
	255,             // IOPT_MASTER_ON_ADJ_2 (water_time_encode_signed: ±255 → 0..255)
	255,             // IOPT_MASTER_OFF_ADJ_2 (water_time_encode_signed: ±255 → 0..255)
	255,             // IOPT_FW_MINOR (ro)
	255,             // IOPT_PULSE_RATE_0
	255,             // IOPT_PULSE_RATE_1
	255,             // IOPT_REMOTE_EXT_MODE (editable via jc)
	255,             // IOPT_DNS_IP1
	255,             // IOPT_DNS_IP2
	255,             // IOPT_DNS_IP3
	255,             // IOPT_DNS_IP4
	255,             // IOPT_SPE_AUTO_REFRESH
	255,             // IOPT_NOTIF_ENABLE (bitmask byte 1)
	255,             // IOPT_SENSOR1_TYPE
	255,             // IOPT_SENSOR1_OPTION
	255,             // IOPT_SENSOR2_TYPE
	255,             // IOPT_SENSOR2_OPTION
	255,             // IOPT_SENSOR1_ON_DELAY
	255,             // IOPT_SENSOR1_OFF_DELAY
	255,             // IOPT_SENSOR2_ON_DELAY
	255,             // IOPT_SENSOR2_OFF_DELAY
	255,             // IOPT_SUBNET_MASK1
	255,             // IOPT_SUBNET_MASK2
	255,             // IOPT_SUBNET_MASK3
	255,             // IOPT_SUBNET_MASK4
	255,             // IOPT_FORCE_WIRED
	24,              // IOPT_LATCH_ON_VOLTAGE
	24,              // IOPT_LATCH_OFF_VOLTAGE
	255,             // IOPT_NOTIF2_ENABLE (bitmask byte 2)
	255,             // IOPT_I_MIN_THRESHOLD
	255,             // IOPT_I_MAX_LIMIT
	255,             // IOPT_TARGET_PD_VOLTAGE
	210,             // IOPT_RESERVED_TEMPCON
	2,               // IOPT_RESERVED_COMBCHART
	1,               // IOPT_WIFI_MODE (ro)
	1,               // IOPT_RESET (boolean: No/Yes)
	6,               // IOPT_BELOW_HANDLING (NUM_BELOW_MODES-1 = BELOW_DISABLED_MINUTES)
	255,             // IOPT_BELOW1 (high byte of uint16_t threshold)
	255,             // IOPT_BELOW2 (low byte of uint16_t threshold)
	255,             // IOPT_NOTIF3_ENABLE (bitmask byte 3)
	255,             // IOPT_NOTIF4_ENABLE (bitmask byte 4)
	1,               // IOPT_RAINMAKER_ENABLE
	1,               // IOPT_INVERT_GROUP_SCHEDULING
	255,             // IOPT_FLOW_PULSE_DIV_0
	255,             // IOPT_FLOW_PULSE_DIV_1
	1,               // IOPT_WIFI_MODEM_SLEEP
	3,               // IOPT_UI_SOURCE (0 external first, 1 device only, 2 external only, 3 unset)
	60               // IOPT_UI_FALLBACK (seconds)
};

/** Integer option values (stored in RAM) */
unsigned char OpenSprinkler::iopts[] = {
	OS_FW_VERSION, // firmware version
	28, // default time zone: GMT-5
	1,  // 0: disable NTP sync, 1: enable NTP sync
	1,  // 0: use static ip, 1: use dhcp
	0,  // this and next 3 bytes define static ip
	0,
	0,
	0,
	0,  // this and next 3 bytes define static gateway ip
	0,
	0,
	0,
#if defined(ARDUINO)  // on AVR, the default HTTP port is 80
	80, // this and next byte define http port number
	0,
#else // on RPI/LINUX, the default HTTP port is 8080
	144,// this and next byte define http port number
	31,
#endif
	OS_HW_VERSION,
	0,  // number of 8-station extension board. 0: no extension boards
	1,  // the option 'sequential' is now retired
	120,// station delay time (-10 minutes to 10 minutes).
	0,  // index of master station. 0: no master station
	120,// master on time adjusted time (-10 minutes to 10 minutes)
	120,// master off adjusted time (-10 minutes to 10 minutes)
	0,  // urs (retired)
	0,  // rso (retired)
	100,// water level (default 100%),
	1,  // device enable
	0,  // 1: ignore password; 0: use password
	0,  // device id
	150,// lcd contrast
	100,// lcd backlight
	15, // lcd dimming
	80, // boost time (only valid to DC and LATCH type)
	0,  // weather algorithm (0 means not using weather algorithm)
	0,  // this and the next three bytes define the ntp server ip
	0,
	0,
	0,
	1,  // enable logging: 0: disable; 1: enable.
	0,  // index of master2. 0: no master2 station
	120,// master2 on adjusted time
	120,// master2 off adjusted time
	OS_FW_MINOR, // firmware minor version
	100,// this and next byte define flow pulse rate (100x)
	0,  // default is 1.00 (100)
	0,  // set as remote extension
	8,  // this and the next three bytes define the custom dns server ip
	8,
	8,
	8,
	0,  // special station auto refresh
	0,  // notif enable bits
	0,  // sensor 1 type (see SENSOR_TYPE macro defines)
	1,  // sensor 1 option. 0: normally closed; 1: normally open.	default 1.
	0,  // sensor 2 type
	1,  // sensor 2 option. 0: normally closed; 1: normally open. default 1.
	0,  // sensor 1 on delay
	0,  // sensor 1 off delay
	0,  // sensor 2 on delay
	0,  // sensor 2 off delay
	255,// subnet mask 1
	255,// subnet mask 2
	255,// subnet mask 3
	0,
	1,  // force wired connection
	0,  // latch on volt
	0,  // latch off volt
	0,  // notif enable bits 2
	DEFAULT_UNDERCURRENT_THRESHOLD/10, // imin threshold scaled down by 10.
	0,  // imax limit scaled down by 10. 0 means using default value
	DEFAULT_TARGET_PD_VOLTAGE,  // target pd voltage (in unit of 100mV)
	0,  // reserved (was: temperature conversion, moved to client)
	0,  // reserved (was: combine chart, moved to client)
	WIFI_MODE_AP, // wifi mode
	0,  // reset
	0,  // below handling current alert enable
	0,  // below handling current alert hi
	0,  // below handling current alert lo
	0,  // Notif3 enable bit
	0,  // Notif4 enable bit
	0,  // RainMaker enable: 1=enabled 0=disabled (default)
	0,  // Invert group scheduling: 0=default mode 1=invert mode
	1,  // flow pulse divisor low byte (default divisor=1)
	0,  // flow pulse divisor high byte
	0,  // IOPT_WIFI_MODEM_SLEEP: 0=off/full power (default), 1=modem sleep
	3,  // IOPT_UI_SOURCE: unset -> ui_local_init() picks auto (default URL) or external only (custom URL)
	6,  // IOPT_UI_FALLBACK: seconds before the browser falls back to the device copy
};

/** String option values (stored in RAM) */
const char *OpenSprinkler::sopts[] = {
	DEFAULT_PASSWORD,
	DEFAULT_LOCATION,
	DEFAULT_JAVASCRIPT_URL,
	DEFAULT_WEATHER_URL,
	DEFAULT_EMPTY_STRING, // SOPT_WEATHER_OPTS
	DEFAULT_EMPTY_STRING, // SOPT_IFTTT_KEY
	DEFAULT_EMPTY_STRING, // SOPT_STA_SSID
	DEFAULT_EMPTY_STRING, // SOPT_STA_PASS
	DEFAULT_EMPTY_STRING, // SOPT_MQTT_OPTS
	DEFAULT_EMPTY_STRING, // SOPT_OTC_OPTS
	DEFAULT_DEVICE_NAME,
	DEFAULT_EMPTY_STRING, // SOPT_STA_BSSID_CHL
	DEFAULT_EMPTY_STRING, // SOPT_EMAIL_OPTS
	DEFAULT_EMPTY_STRING, // SOPT_FYTA_OPTS
	DEFAULT_EMPTY_STRING, // SOPT_GARDENA_OPTS
	DEFAULT_EMPTY_STRING, // SOPT_PUSH_OPTS
};

/** Weekday strings (stored in PROGMEM to reduce RAM usage) */
static const char days_str[] PROGMEM =
	"Mon\0"
	"Tue\0"
	"Wed\0"
	"Thu\0"
	"Fri\0"
	"Sat\0"
	"Sun\0";

/** Month name strings (stored in PROGMEM to reduce RAM usage) */
static const char months_str[] PROGMEM =
	"Jan\0"
	"Feb\0"
	"Mar\0"
	"Apr\0"
	"May\0"
	"Jun\0"
	"Jul\0"
	"Aug\0"
	"Sep\0"
	"Oct\0"
	"Nov\0"
	"Dec\0";

#if !defined(ARDUINO)
static inline uint32_t now() {
    time_t rawtime;
    time(&rawtime);
	return (uint32_t)rawtime;
}
#endif
/** Calculate local time (UTC time plus time zone offset) */
time_os_t OpenSprinkler::now_tz() {
	return now()+(int32_t)3600/4*(int32_t)(iopts[IOPT_TIMEZONE]-48);
}

#if defined(ARDUINO)

bool detect_i2c(int addr) {
	Wire.beginTransmission(addr);
	return (Wire.endTransmission()==0); // successful if received 0
}

/** read hardware MAC into tmp_buffer */
#define MAC_CTRL_ID 0x50
bool OpenSprinkler::load_hardware_mac(unsigned char* buffer, bool wired) {
#if defined(ESP8266)
	WiFi.macAddress((unsigned char*)buffer);
	// if requesting wired Ethernet MAC, flip the last byte to create a modified MAC
	if(wired) buffer[5] = ~buffer[5];
	return true;
#elif defined(ESP32)
	// Use esp_read_mac() to get the same MAC that the network driver uses.
	// ESP_MAC_ETH gives the Ethernet MAC (used by W5500 driver via arduino-esp32).
	// ESP_MAC_WIFI_STA gives the WiFi STA MAC.
	esp_read_mac(buffer, wired ? ESP_MAC_ETH : ESP_MAC_WIFI_STA);
	if (wired) {
		// The arduino-esp32 W5500 driver calls esp_derive_local_mac to derive a local MAC for Ethernet
		esp_derive_local_mac(buffer, buffer);
	}
	return true;
#else
	// initialize the buffer by assigning software mac
	buffer[0] = 0x00;
	buffer[1] = 0x69;
	buffer[2] = 0x69;
	buffer[3] = 0x2D;
	buffer[4] = 0x31;
	buffer[5] = iopts[IOPT_DEVICE_ID];
	if (detect_i2c(MAC_CTRL_ID)==false)	return false;

	Wire.beginTransmission(MAC_CTRL_ID);
	Wire.write(0xFA); // The address of the register we want
	Wire.endTransmission(); // Send the data
	if(Wire.requestFrom(MAC_CTRL_ID, 6) != 6) return false;	// if not enough data, return false
	for(unsigned char ret=0;ret<6;ret++) {
		buffer[ret] = Wire.read();
	}
	return true;
#endif
}

void(* resetFunc) (void) = 0; // AVR software reset function

/** Initialize network with the given mac address and http port */

unsigned char OpenSprinkler::start_network() {
	lcd_print_line_clear_pgm(PSTR("Starting..."), 1);
	uint16_t httpport = (uint16_t)(iopts[IOPT_HTTPPORT_1]<<8) + (uint16_t)iopts[IOPT_HTTPPORT_0];
	log_net_mem_checkpoint("start_network:entry");

#if defined(ESP8266) || defined(ESP32)

	if (start_ether()) {
		useEth = true;
		log_net_mem_checkpoint("start_network:after_start_ether");
#ifdef ENABLE_RAINMAKER
		// RainMaker's esp_rmaker_node_init() calls esp_wifi_get_mac() to build
		// the node ID.  On Ethernet devices the WiFi driver is never started,
		// so that call would fail ("Please initialise Wi-Fi first" / crash).
		// We must initialize WiFi in STA mode HERE — before sensor_radio_early_init()
		// hands the 2.4 GHz radio to Zigbee/BLE, after which WiFi.mode(STA) fails.
		// WIFI_STA is started but never connected to any AP; all data uses ETH.
		if (WiFi.mode(WIFI_STA)) {
			WiFi.setAutoReconnect(false); // disable background auto-reconnects when on Ethernet
			WiFi.disconnect(false, false); // don't auto-connect to stored APs
			ESP_LOGI("OS", "Ethernet+RainMaker: WiFi in STA mode (no AP connect)");
			log_net_mem_checkpoint("start_network:after_wifi_mode_sta");
		} else {
			// WiFi.mode() failed — try direct esp_wifi_init as fallback.
			// This can happen if Arduino's WiFi layer is in a conflict state.
			ESP_LOGW("OS", "Ethernet+RainMaker: WiFi.mode(STA) failed — trying esp_wifi_init directly");
			wifi_mode_t wm = WIFI_MODE_NULL;
			if (esp_wifi_get_mode(&wm) == ESP_ERR_WIFI_NOT_INIT) {
				wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
				if (esp_wifi_init(&wcfg) == ESP_OK) {
					if (!esp_netif_get_handle_from_ifkey("WIFI_STA_DEF")) {
						esp_netif_create_default_wifi_sta();
					}
					esp_wifi_set_mode(WIFI_MODE_STA);
					esp_wifi_start();
					esp_wifi_disconnect();
					ESP_LOGI("OS", "Ethernet+RainMaker: WiFi init via esp_wifi_init OK");
					log_net_mem_checkpoint("start_network:after_wifi_init_fallback");
				} else {
					ESP_LOGE("OS", "Ethernet+RainMaker: esp_wifi_init also FAILED — RainMaker will crash");
				}
			} else {
				// Driver is initialized but in NULL mode; set mode directly
				esp_wifi_set_mode(WIFI_MODE_STA);
				esp_wifi_start();
				esp_wifi_disconnect();
				log_net_mem_checkpoint("start_network:after_wifi_mode_force");
			}
		}
#else
		WiFi.mode(WIFI_OFF); // turn off WiFi to save resources
#endif
	} else {
		useEth = false;
	}

	// Arduino log_e() in NetworkClient.cpp uses log_printf (compile-time level),
	// NOT esp_log_level_set (runtime IDF tags). Suppress via CORE_DEBUG_LEVEL in
	// platformio.ini instead. The calls below are kept for any IDF-native log_e().
	#if defined(ESP32)
	esp_log_level_set("NetworkClient", ESP_LOG_NONE);
	custom_cert_init();
	log_net_mem_checkpoint("start_network:after_custom_cert_init");
	#endif

	if((useEth || get_wifi_mode()==WIFI_MODE_STA) && otc.en>0 && otc.token.length()>=DEFAULT_OTC_TOKEN_LENGTH) {
		// Use TLS (wss) when the OTC port is 443; plain ws otherwise (e.g. port 80).
		otf = new OTF::OpenThingsFramework(httpport, otc.server, otc.port, otc.token, otc.port == 443, ether_buffer, ETHER_BUFFER_SIZE);
		DEBUG_PRINTLN(F("Started OTF with remote connection"));
	} else {
		otf = new OTF::OpenThingsFramework(httpport, ether_buffer, ETHER_BUFFER_SIZE);
		DEBUG_PRINTLN(F("Started OTF with just local connection"));
	}
	log_net_mem_checkpoint("start_network:after_otf_init");

	#if defined(ESP32)
	acme_init();
	#endif
	extern DNSServer *dns;
	if(get_wifi_mode() == WIFI_MODE_AP) dns = new DNSServer();
	if(update_server) { delete update_server; update_server = NULL; }
	#if defined(ESP8266)
	update_server = new ESP8266WebServer(8080);
	update_server->collectHeaders("Origin"); // for the CORS allowlist (variadic form on the ESP8266 core)
	#else
	update_server = new WebServer(8080);
	{ static const char* hdrs[] = { "Origin" }; update_server->collectHeaders(hdrs, 1); } // Origin, for the CORS allowlist
	#endif
	DEBUG_PRINT(F("Started update server"));
	log_net_mem_checkpoint("start_network:after_update_server");
	return 1;

#else

	if (start_ether()) {
		if(m_server)	{ delete m_server; m_server = NULL; }
		m_serve
		r = new EthernetServer(httpport);
		m_server->begin();
		useEth = true;
		return 1;
	}	else {
		useEth = false;
		return 0;
	}

#endif
}

#if defined(ESP8266)
bool init_W5500(boolean initSPI) {
		DEBUG_PRINTLN(F("detect existence of W5500"));
		/* this is copied from w5500.cpp wizchip_sw_reset
		 * perform a software reset and see if we get a correct response
		 * without this, eth.begin will crash if W5500 is not connected
		 * ideally wizchip_sw_reset should return a value but since it doesn't
		 * we have to extract it code here
		 * */
		static const uint8_t AccessModeRead = (0x00 << 2);
		static const uint8_t AccessModeWrite = (0x01 << 2);
		static const uint8_t BlockSelectCReg = (0x00 << 3);
		auto probe_w5500 = [&]() -> bool {
			pinMode(PIN_ETHER_CS, OUTPUT);

			// ==> setMR(MR_RST)
			digitalWrite(PIN_ETHER_CS, LOW);
			SPI.transfer((0x00 & 0xFF00) >> 8);
			SPI.transfer((0x00 & 0x00FF) >> 0);
			SPI.transfer(BlockSelectCReg | AccessModeWrite);
			SPI.transfer(0x80);
			digitalWrite(PIN_ETHER_CS, HIGH);

			// ==> ret = getMR()
			uint8_t ret;
			digitalWrite(PIN_ETHER_CS, LOW);
			SPI.transfer((0x00 & 0xFF00) >> 8);
			SPI.transfer((0x00 & 0x00FF) >> 0);
			SPI.transfer(BlockSelectCReg | AccessModeRead);
			ret = SPI.transfer(0);
			digitalWrite(PIN_ETHER_CS, HIGH);

			return (ret == 0);
		};

	if (initSPI) {
		SPI.begin();
		SPI.setBitOrder(MSBFIRST);
		SPI.setDataMode(SPI_MODE0);
		// 20 MHz instead of 40: the add-on adapter hangs on a connector without
		// termination; at 40 MHz the 7th harmonic (280 MHz) is beyond what a few
		// centimetres of unterminated trace carry cleanly (ticket JE4-T69-22RQ).
		// Throughput is still far above anything the controller needs.
		SPI.setFrequency(20000000);
	}

	if(!probe_w5500()) {
		if (initSPI) {
			// The driver keeps whatever clock is set here, so a module that only
			// answers at 10 MHz also runs at 10 MHz afterwards.
			DEBUG_PRINTLN(F("W5500 probe failed at 20MHz, retrying 10MHz"));
			SPI.setFrequency(10000000);
			delay(20);
			if(!probe_w5500()) {
				return false;
			}
		} else {
			return false;
		}
	}

	eth.isW5500 = true;
	DEBUG_PRINTLN(F("found W5500"));
	return true;
}

/** Detect a WCH CH390 (pin compatible successor of the W5500 module) by its
 *  read-only vendor/product ID and allocate its netif. Safe on a W5500 or an
 *  empty bus; restores the 20 MHz bus clock for the following W5500 probe
 *  (ESP8266 endTransaction() keeps the 1 MHz probe clock otherwise). */
bool init_CH390() {
	DEBUG_PRINTLN(F("detect existence of CH390"));
	SPI.begin();
	if (!eth_ch390_probe(SPI, PIN_ETHER_CS)) {
		SPI.setBitOrder(MSBFIRST);
		SPI.setDataMode(SPI_MODE0);
		SPI.setFrequency(20000000);
		return false;
	}
	if (!ch390) ch390 = new OSCH390lwIP(PIN_ETHER_CS);
	if (!ch390) return false;
	eth.isW5500 = false;
	eth.isCH390 = true;
	DEBUG_PRINTLN(F("found CH390"));
	return true;
}

bool init_ENC28J60() {
		/* this is copied from enc28j60.cpp geterevid
		 * check to see if the hardware revision number if expected
		 * */
		DEBUG_PRINTLN(F("detect existence of ENC28J60"));
		#define MAADRX_BANK 0x03
		#define EREVID 0x12
		#define ECON1 0x1f

	SPI.begin();
	SPI.setBitOrder(MSBFIRST);
	SPI.setDataMode(SPI_MODE0);
	SPI.setFrequency(20000000); //ENC28J60 maximum SPI clock is 20MHz

		// ==> setregbank(MAADRX_BANK);
		pinMode(PIN_ETHER_CS, OUTPUT);
		uint8_t r;
		digitalWrite(PIN_ETHER_CS, LOW);
		SPI.transfer(0x00 | (ECON1 & 0x1f));
		r = SPI.transfer(0);
	DEBUG_PRINT(F("ECON1="))
	DEBUG_PRINTLN(r);
	if (r == 2) {
		return false;
	}
		digitalWrite(PIN_ETHER_CS, HIGH);

		digitalWrite(PIN_ETHER_CS, LOW);
		SPI.transfer(0x40 | (ECON1 & 0x1f));
		SPI.transfer((r & 0xfc) | (MAADRX_BANK & 0x03));
		digitalWrite(PIN_ETHER_CS, HIGH);

		// ==> r = readreg(EREVID);
		digitalWrite(PIN_ETHER_CS, LOW);
		SPI.transfer(0x00 | (EREVID & 0x1f));
		r = SPI.transfer(0);
	DEBUG_PRINTLN(r);
		digitalWrite(PIN_ETHER_CS, HIGH);
	if(r==0 || r==255) { // r is expected to be a non-255 revision number
		return false;
	}

	eth.isW5500 = false;
	DEBUG_PRINTLN(F("found ENC28J60"));
	return true;
}
#endif // ESP8266

#if defined(ESP32)
void etherOnEvent(arduino_event_id_t event, arduino_event_info_t info)
{
	switch (event) {
		case ARDUINO_EVENT_ETH_START:
			DEBUG_PRINTLN(F("ETH Started"));
			//set eth hostname here
			eth.setHostname("esp32-eth0");
			break;
		case ARDUINO_EVENT_ETH_CONNECTED:
			DEBUG_PRINTLN(F("ETH Connected"));
			break;
		case ARDUINO_EVENT_ETH_GOT_IP:
			DEBUG_PRINT(F("ETH IP: "));
			DEBUG_PRINTLN(eth.localIP());
			useEth = true;
			// Asynchronously retrieve DHCP details and update options on ESP32
			{
				uint32_t eth_dns_ip = 0;
				esp_netif_t *eth_netif = esp_netif_get_handle_from_ifkey("ETH_DEF");
				if (!eth_netif) {
					// Fallback: try the first ETH netif by iterating
					esp_netif_t *n = nullptr;
					while ((n = esp_netif_next_unsafe(n)) != nullptr) {
						const char *k = esp_netif_get_ifkey(n);
						if (k && strncmp(k, "ETH", 3) == 0) { eth_netif = n; break; }
					}
				}
				if (eth_netif) {
					esp_netif_dns_info_t dns_info = {};
					if (esp_netif_get_dns_info(eth_netif, ESP_NETIF_DNS_MAIN, &dns_info) == ESP_OK) {
						eth_dns_ip = dns_info.ip.u_addr.ip4.addr;
					}
				}
				DEBUG_PRINT(F("eth.dns:"));
				DEBUG_PRINTLN(IPAddress(eth_dns_ip));

				if (os.iopts[IOPT_USE_DHCP]) {
					memcpy(os.iopts+IOPT_STATIC_IP1, &(eth.localIP()[0]), 4);
					memcpy(os.iopts+IOPT_GATEWAY_IP1, &(eth.gatewayIP()[0]),4);
					memcpy(os.iopts+IOPT_DNS_IP1, &eth_dns_ip, 4);
					memcpy(os.iopts+IOPT_SUBNET_MASK1, &(eth.subnetMask()[0]), 4);
					os.iopts_save();
				}
			}
			break;
		case ARDUINO_EVENT_ETH_LOST_IP:
			DEBUG_PRINTLN(F("ETH Lost IP"));
			//eth_connected = false;
			break;
		case ARDUINO_EVENT_ETH_DISCONNECTED:
			DEBUG_PRINTLN(F("ETH Disconnected"));
			//eth_connected = false;
			break;
		case ARDUINO_EVENT_ETH_STOP:
			DEBUG_PRINTLN(F("ETH Stopped"));
			//eth_connected = false;
			break;
		default:
			break;
	}
}

// W5500 low-level bring-up diagnostic. Talks to the W5500 directly over the
// shared SPI2_HOST bus BEFORE eth.begin() installs its own driver, so it does
// not conflict with the running Ethernet driver. Reads the chip identity
// register (VERSIONR, expected 0x04) and the PHY config register (PHYCFGR) to
// tell "chip not responding" (power/CS/MISO/RESET wiring) apart from "chip
// alive but PHY link down" (cable/magnetics/PHY). RJ45 LEDs off at bring-up
// usually means the PHY analog front-end never came up.
#if defined(ETH_DIAG)
static void w5500_spi_diag() {
	spi_device_handle_t dev = nullptr;
	spi_device_interface_config_t devcfg = {};
	devcfg.mode = 0;
	devcfg.clock_speed_hz = 2 * 1000 * 1000; // conservative 2 MHz for probing
	devcfg.spics_io_num = PIN_ETHER_CS;
	devcfg.queue_size = 1;
	esp_err_t err = spi_bus_add_device(SPI2_HOST, &devcfg, &dev);
	if (err != ESP_OK) {
		DEBUG_PRINTF("[W5500-DIAG] spi_bus_add_device failed: %d\n", (int)err);
		return;
	}

	// Read n bytes from a W5500 common-block register (BSB=0, read, VDM mode).
	auto rd = [&](uint16_t addr, uint8_t *out, size_t n) -> esp_err_t {
		uint8_t tx[3 + 4] = {0};
		uint8_t rx[3 + 4] = {0};
		if (n > 4) n = 4;
		tx[0] = (uint8_t)(addr >> 8);
		tx[1] = (uint8_t)(addr & 0xFF);
		tx[2] = 0x00; // common block, read op, variable data length
		spi_transaction_t t = {};
		t.length = (3 + n) * 8;
		t.tx_buffer = tx;
		t.rx_buffer = rx;
		esp_err_t e = spi_device_polling_transmit(dev, &t);
		if (e == ESP_OK) memcpy(out, rx + 3, n);
		return e;
	};

	uint8_t ver = 0, mr = 0, phy = 0;
	rd(0x0039, &ver, 1); // VERSIONR
	rd(0x0000, &mr, 1);  // MR (mode register)
	rd(0x002E, &phy, 1); // PHYCFGR

	DEBUG_PRINTF("[W5500-DIAG] VERSIONR=0x%02X (expect 0x04), MR=0x%02X, PHYCFGR=0x%02X\n",
		ver, mr, phy);
	if (ver != 0x04) {
		DEBUG_PRINTLN(F("[W5500-DIAG] Chip NOT responding correctly -> check 3V3 power, RESET(EN) line, CS/MISO/MOSI/SCK wiring and solder joints"));
	} else {
		DEBUG_PRINTF("[W5500-DIAG] Chip alive. Link=%s Speed=%s Duplex=%s OPMDC=0x%X\n",
			(phy & 0x01) ? "UP" : "DOWN",
			(phy & 0x02) ? "100M" : "10M",
			(phy & 0x04) ? "FULL" : "HALF",
			(unsigned)((phy >> 3) & 0x07));
		if (!(phy & 0x01)) {
			DEBUG_PRINTLN(F("[W5500-DIAG] PHY reports link DOWN — check RJ45 magnetics/cable; LEDs off => PHY analog not linking"));
		}
	}

	spi_bus_remove_device(dev);
}
#endif
#endif

byte OpenSprinkler::start_ether() {
#if defined(ESP8266) || defined(ESP32)
	if(hw_rev<2) return 0;  // ethernet capability is only available when hw_rev>=2

	// os 3.2 uses enc28j60 and 3.3 uses w5500
	#if defined(ESP8266)
	// A CH390 module is pin compatible with the W5500 one and is identified
	// first (read-only ID check), on OS 3.2 after the on-board ENC28J60.
	eth.isCH390 = false;
	if (hw_rev==2) {
		if (!init_ENC28J60() && !init_CH390() && !init_W5500(false))
			return 0;
	} else {
		if (!init_CH390() && !init_W5500(true))
			return 0;
	}
	DEBUG_PRINT(F("[ETH] controller: "));
	DEBUG_PRINTLN(eth.controllerName());
	#else
	Network.onEvent(etherOnEvent);

	wifi_mode_t save_mode = WiFi.getMode(); // make sure WiFi mode is initialized before eth.begin() to
	WiFi.mode(WIFI_OFF); // turn off WiFi to save resources (will be re-enabled if RainMaker is enabled)

	// Stabilize W5500 CS pin (set to HIGH) before initializing the driver
	if (PIN_ETHER_CS >= 0) {
		pinMode(PIN_ETHER_CS, OUTPUT);
		digitalWrite(PIN_ETHER_CS, HIGH);
	}

#if OS_ETH_TOE
	DEBUG_PRINTLN(F("[ETH-TOE] W5500 Hardware TCP/IP (TOE) Mode initialization..."));
#else
	DEBUG_PRINTLN(F("W5500 initialization..."));
#endif
	DEBUG_PRINTF("CS=%d, IRQ=%d, RST=%d\n", PIN_ETHER_CS, PIN_ETHER_IRQ, PIN_ETHER_RESET);

	// W5500 shares SPI2_HOST bus with external flash (already initialized by init_external_flash()).
	// Do NOT call SPI.begin() - it uses Arduino HAL register access which conflicts
	// with the ESP-IDF spi_bus driver used by both external flash and W5500 MAC.
	// Use eth.begin() with SPI host and pin numbers.
	
	// Install GPIO ISR service before initializing W5500 (which uses GPIO interrupts)
	esp_err_t isr_err = gpio_install_isr_service(0);
	if (isr_err != ESP_OK && isr_err != ESP_ERR_INVALID_STATE) {
		DEBUG_PRINTF("[ETH] gpio_install_isr_service failed: %d\n", (int)isr_err);
	}
	
	// W5500 shares SPI2_HOST bus with external flash (already initialized by init_external_flash()).
	// Do NOT call SPI.begin() - it uses Arduino HAL register access which conflicts
	// with the ESP-IDF spi_bus driver used by both external flash and W5500 MAC.
	// Use eth.begin() with SPI host and pin numbers.
	DEBUG_PRINTLN(F("W5500 begin:"));
#if defined(ESP32C5)
	const uint8_t eth_spi_mhz = 40;
	DEBUG_PRINTLN(F("[ESP32-C5] Configuring W5500 SPI frequency at 40 MHz (stable shared SPI)"));
#elif OS_ETH_TOE
	const uint8_t eth_spi_mhz = 80;
	DEBUG_PRINTLN(F("[ETH-TOE] Configuring W5500 SPI frequency at 80 MHz"));
#else
	const uint8_t eth_spi_mhz = 60;
#endif
	delay(100);
#if defined(ETH_DIAG)
	// Low-level W5500 bring-up diagnostic BEFORE eth.begin() takes over the bus.
	w5500_spi_diag();
#endif

	// A CH390 module (pin compatible with the W5500 one) is identified by its
	// read-only vendor/product ID; everything else takes the W5500 path below.
	eth.isCH390 = eth_ch390_probe(SPI2_HOST, PIN_ETHER_CS, OS_SPI_SCK, OS_SPI_MISO, OS_SPI_MOSI);
	eth.isW5500 = !eth.isCH390;
	if (eth.isCH390) {
		DEBUG_PRINTLN(F("[ETH] CH390 detected, starting esp_eth driver at 10 MHz"));
		if (!eth.beginCH390(PIN_ETHER_CS, PIN_ETHER_IRQ, PIN_ETHER_RESET, SPI2_HOST, OS_SPI_SCK, OS_SPI_MISO, OS_SPI_MOSI)) {
			DEBUG_PRINTLN(F("ERROR: CH390 driver start failed"));
			eth.isCH390 = false;
			eth.isW5500 = true;
			WiFi.mode(save_mode); // restore WiFi mode on failure
			return 0;
		}
		DEBUG_PRINTLN(F("CH390 initialized successfully (SPI2_HOST shared bus)"));
	} else {
	// Some W5500 modules fail to negotiate link reliably with
	// the switch. Force a fixed 100BASE-TX full-duplex mode before begin() so the
	// PHY can still bring the link up when auto-negotiation is flaky.
	eth.setAutoNegotiation(false);
	eth.setLinkSpeed(100);
	eth.setFullDuplex(true);
	DEBUG_PRINTLN(F("[ETH] forcing W5500 to 100M full-duplex mode before begin()"));

	if (!eth.begin(ETH_PHY_W5500, ETH_PHY_ADDR_AUTO, PIN_ETHER_CS, PIN_ETHER_IRQ, PIN_ETHER_RESET, SPI2_HOST, OS_SPI_SCK, OS_SPI_MISO, OS_SPI_MOSI, eth_spi_mhz)) {
		DEBUG_PRINTLN(F("ERROR: eth.begin() failed - W5500 not responding or misconfigured"));
		WiFi.mode(save_mode); // restore WiFi mode on failure
		return 0;
	}
	DEBUG_PRINTLN(F("W5500 initialized successfully (SPI2_HOST shared bus)"));
	} // W5500
#if defined(ESP32C5)
	delay(250); // Settle delay to avoid brownout/startup issues on ESP32-C5
#endif
	#endif


	#if defined(ESP8266)
	load_hardware_mac((uint8_t*)tmp_buffer, true);
	if (iopts[IOPT_USE_DHCP]==0) { // config static IP before calling eth.begin
		IPAddress staticip(iopts+IOPT_STATIC_IP1);
		IPAddress gateway(iopts+IOPT_GATEWAY_IP1);
		IPAddress dns(iopts+IOPT_DNS_IP1);
		IPAddress subn(iopts+IOPT_SUBNET_MASK1);
		if (!eth.config(staticip, gateway, subn, dns))
			return 0;
	}
	eth.setDefault();

	if (eth.isW5500) {
		// begin() only issues the MR software reset, which leaves the PHY alone.
		// A PHY that hung (link up, no frames) therefore survives a reboot and
		// DHCP ends in 169.254.x.x. Power-cycle the PHY once before the netif
		// exists, so nothing can transmit while the link is down (see eth_w5500.cpp).
		eth_w5500_phy_reset(true);
	}
	if(!eth.begin((uint8_t*)tmp_buffer)) {
		return 0;
	}
	#else
	if (iopts[IOPT_USE_DHCP]==0) { // config static IP before calling eth.begin
		IPAddress staticip(iopts+IOPT_STATIC_IP1);
		IPAddress gateway(iopts+IOPT_GATEWAY_IP1);
		IPAddress dns(iopts+IOPT_DNS_IP1);
		IPAddress subn(iopts+IOPT_SUBNET_MASK1);
		if (!eth.config(staticip, gateway, subn, dns))
			return 0;
	}
	#endif

	lcd_print_line_clear_pgm(PSTR("Start wired link"), 1);
	#if defined(ESP8266)
	if (eth.isCH390) lcd_print_line_clear_pgm(PSTR("  [ch390]    "), 2); else
#if OS_ETH_TOE
	lcd_print_line_clear_pgm(eth.isW5500 ? PSTR(" [w5500-toe] ") : PSTR(" [enc-emul] "), 2);
#else
	lcd_print_line_clear_pgm(eth.isW5500 ? PSTR("  [w5500]    ") : PSTR(" [enc28j60]  "), 2);
#endif
	#else
	if (eth.isCH390) lcd_print_line_clear_pgm(PSTR("  [ch390]    "), 2); else
#if OS_ETH_TOE
	lcd_print_line_clear_pgm(PSTR(" [w5500-toe] "), 2);
#else
	lcd_print_line_clear_pgm(PSTR("  [w5500]    "), 2);
#endif
	#endif

	/*
	ulong timeout = millis()+60000; // 60 seconds time out
	unsigned char timecount = 1;
	while ((!eth.connected()
	|| eth.localIP().toString().equals("255.255.255.255")
	|| eth.localIP().toString().equals("0.0.0.0")) && millis()<timeout) {
		DEBUG_PRINT(F("."));
		lcd.setCursor(13, 2);
		lcd.print(timecount);
		delay(1000);
		timecount++;
	}*/
	lcd_print_line_clear_pgm(PSTR(""), 2);
#if defined(ESP32) || (defined(ESP8266) && OS_ETH_TOE)
	// In fully asynchronous / non-blocking mode:
	// We return 1 immediately once the Ethernet controller has been successfully initialized.
	// Saving DHCP-retrieved IPs occurs asynchronously (on ESP32 inside etherOnEvent).
	return 1;
#else
	if (eth.connected()) {
		// if wired connection is successful at this point, copy the network ips to config
		DEBUG_PRINTLN();
		DEBUG_PRINT(F("eth.ip:"));
		DEBUG_PRINTLN(eth.localIP());
		// Retrieve the DNS that DHCP assigned to the Ethernet netif directly
		// from lwIP. WiFi.dnsIP() only returns the WiFi-STA DNS and is always
		// 0.0.0.0 when WiFi is not connected, which would corrupt the stored
		// persistent options.
		uint32_t eth_dns_ip = 0;
		// ESP8266: read the primary DNS from lwIP directly (eth object has no dnsIP())
		{
			const ip_addr_t *dns_addr = dns_getserver(0);
			if (dns_addr) eth_dns_ip = dns_addr->addr;
		}
		DEBUG_PRINT(F("eth.dns:"));
		DEBUG_PRINTLN(IPAddress(eth_dns_ip));

		if (iopts[IOPT_USE_DHCP]) {
			memcpy(iopts+IOPT_STATIC_IP1, &(eth.localIP()[0]), 4);
			memcpy(iopts+IOPT_GATEWAY_IP1, &(eth.gatewayIP()[0]),4);
			memcpy(iopts+IOPT_DNS_IP1, &eth_dns_ip, 4);
			memcpy(iopts+IOPT_SUBNET_MASK1, &(eth.subnetMask()[0]), 4);
			iopts_save();
		}
		return 1;
	} else {
		// if wired connection has failed at this point, return depending on whether the user wants to force wired
		return (iopts[IOPT_FORCE_WIRED] ? 1 : 0);
	}
#endif

#else
	Ethernet.init(PIN_ETHER_CS);  // make sure to call this before any Ethernet calls
	if(Ethernet.hardwareStatus()==EthernetNoHardware) return 0;
	load_hardware_mac((uint8_t*)tmp_buffer, true);

	lcd_print_line_clear_pgm(PSTR("Start wired link"), 1);

	if (iopts[IOPT_USE_DHCP]) {
		if(!Ethernet.begin((uint8_t*)tmp_buffer))	return 0;
		memcpy(iopts+IOPT_STATIC_IP1, &(Ethernet.localIP()[0]), 4);
		memcpy(iopts+IOPT_GATEWAY_IP1, &(Ethernet.gatewayIP()[0]),4);
		memcpy(iopts+IOPT_DNS_IP1, &(Ethernet.dnsServerIP()[0]), 4);
		memcpy(iopts+IOPT_SUBNET_MASK1, &(Ethernet.subnetMask()[0]), 4);
		iopts_save();
	} else {
		IPAddress staticip(iopts+IOPT_STATIC_IP1);
		IPAddress gateway(iopts+IOPT_GATEWAY_IP1);
		IPAddress dns(iopts+IOPT_DNS_IP1);
		IPAddress subn(iopts+IOPT_SUBNET_MASK1);
		Ethernet.begin((uint8_t*)tmp_buffer, staticip, dns, gateway, subn);
	}

	return 1;
#endif
}

bool OpenSprinkler::network_connected(void) {
#if defined(ESP8266)
	if(useEth)
		return eth.connected();
	else
		return (get_wifi_mode()==WIFI_MODE_STA && WiFi.status()==WL_CONNECTED && state==OS_STATE_CONNECTED);
#elif defined(ESP32)
	if(useEth)
		return eth.linkUp();
	else
		return (get_wifi_mode()==WIFI_MODE_STA && WiFi.status()==WL_CONNECTED && state==OS_STATE_CONNECTED);
#else
	return (Ethernet.linkStatus()==LinkON);
#endif
}

extern void flow_count_persist(); // main.cpp

/** Reboot controller */
void OpenSprinkler::reboot_dev(uint8_t cause) {
	lcd_print_line_clear_pgm(PSTR("Rebooting..."), 0);
	if(cause) {
		nvdata.reboot_cause = cause;
		nvdata_save();
	}
	flow_count_persist(); // keep the pulse water meter counting across the reboot
#if defined(ESP8266) || defined(ESP32)
	ESP.restart();
#else
	resetFunc();
#endif
}

#elif defined(OSPI) // RPI/LINUX network init functions

#include "etherport.h"
#include <sys/reboot.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include "utils.h"
#include "opensprinkler_server.h"
#include "sunrise.h"

extern int override_http_port;

/** Initialize network with the given mac address and http port */
unsigned char OpenSprinkler::start_network() {
	unsigned int port = (unsigned int)(iopts[IOPT_HTTPPORT_1]<<8) + (unsigned int)iopts[IOPT_HTTPPORT_0];
	if (override_http_port > 0) {
		port = override_http_port;
	}
#if defined(DEMO)
#if defined(HTTP_PORT)
	port = HTTP_PORT;
#else
	port = 80;
#endif
#endif
	if(otc.en>0 && otc.token.length()>=DEFAULT_OTC_TOKEN_LENGTH) {
		// Use TLS (wss) when the OTC port is 443; plain ws otherwise (e.g. port 80).
		otf = new OTF::OpenThingsFramework(port, otc.server.c_str(), otc.port, otc.token.c_str(), otc.port == 443, ether_buffer, ETHER_BUFFER_SIZE);
		DEBUG_PRINT(F("Started OTF with remote connection. Local port is: "));
	} else {
		otf = new OTF::OpenThingsFramework(port, ether_buffer, ETHER_BUFFER_SIZE);
		DEBUG_PRINT(F("Started OTF with just local connection. Local port is: "));
	}
	DEBUG_PRINTLN(port);

	return 1;
}

bool OpenSprinkler::network_connected(void) {
	return true;
}

// Return mac of first recognised interface and fallback to software mac
// Note: on OSPi, operating system handles interface allocation so 'wired' ignored
bool OpenSprinkler::load_hardware_mac(unsigned char* mac, bool wired) {
	const char * if_names[]  = { "eth0", "eth1", "wlan0", "wlan1" };
	struct ifreq ifr;
	int fd;

	// Fallback to asoftware mac if interface not recognised
	mac[0] = 0x00;
	mac[1] = 0x69;
	mac[2] = 0x69;
	mac[3] = 0x2D;
	mac[4] = 0x31;
	mac[5] = iopts[IOPT_DEVICE_ID];

	if ((fd = socket(AF_INET, SOCK_DGRAM, 0)) == 0) return true;

	// Returns the mac address of the first interface if multiple active
	for (unsigned int i = 0; i < sizeof(if_names)/sizeof(const char *); i++) {
		strncpy(ifr.ifr_name, if_names[i], sizeof(ifr.ifr_name));
		if (ioctl(fd, SIOCGIFHWADDR, &ifr) != -1) {
			memcpy(mac, ifr.ifr_hwaddr.sa_data, 6);
			break;
		}
	}
	close(fd);
	return true;
}

extern void flow_count_persist(); // main.cpp

/** Reboot controller */
void OpenSprinkler::reboot_dev(uint8_t cause) {
	nvdata.reboot_cause = cause;
	nvdata_save();
	flow_count_persist(); // keep the pulse water meter counting across the reboot
#if defined(DEMO)
	// do nothing
#else
	sync(); // add sync to prevent file corruption
	reboot(RB_AUTOBOOT);
#endif
}

/** Launch update script */
void OpenSprinkler::update_dev() {
	char cmd[500];
	snprintf(cmd, 500, "cd %s && ./updater.sh", get_data_dir());
	system(cmd);
}

#else // DEMO / generic native builds (e.g. Windows)

unsigned char OpenSprinkler::start_network() {
	return 1;
}

bool OpenSprinkler::network_connected(void) {
	return true;
}

bool OpenSprinkler::load_hardware_mac(unsigned char* mac, bool wired) {
	(void)wired;
	if (mac) {
		memset(mac, 0, 6);
	}
	return true;
}

void OpenSprinkler::reboot_dev(uint8_t cause) {
	(void)cause;
}

void OpenSprinkler::update_dev() {
}

#endif // end network init functions

#if defined(USE_DISPLAY)
/** Initialize LCD */
void OpenSprinkler::lcd_start() {

#if defined(USE_SSD1306)
	// initialize SSD1306
	lcd.init();
	lcd.begin();
	flash_screen();
#elif defined(USE_LCD)
	// initialize 16x2 character LCD
	// turn on lcd
	lcd.init(1, PIN_LCD_RS, 255, PIN_LCD_EN, PIN_LCD_D4, PIN_LCD_D5, PIN_LCD_D6, PIN_LCD_D7, 0,0,0,0);
	lcd.begin();

	if (lcd.type() == LCD_STD) {
		// this is standard 16x2 LCD
		// set PWM frequency for adjustable LCD backlight and contrast
		TCCR1B = 0x02;	// increase division factor for faster clock
		// turn on LCD backlight and contrast
		lcd_set_brightness();
		lcd_set_contrast();
	} else {
		// for I2C LCD, we don't need to do anything
	}
#endif
}
#endif

//extern void flow_isr();

/** Initialize pins, controller variables, LCD */
void OpenSprinkler::begin() {

#if defined(ARDUINO)
	#if defined(ESP32C5)
	// ESP32-C5: GPIO 0/1 (SDA/SCL) are LP-domain RTC-IO pins (32kHz XTAL pads).
	// The LP subsystem can reclaim them at any time via LP_AON_GPIO_MUX_SEL,
	// which disconnects them from the digital GPIO matrix and kills I2C.
	// Fix: Force these pins to stay in digital GPIO mode.
	REG_CLR_BIT(LP_AON_GPIO_MUX_REG, BIT(SDA) | BIT(SCL));  // Keep GPIO 0,1 in digital mode
	Wire.begin(SDA, SCL);  // Explicit pins: SDA=0, SCL=1
	DEBUG_PRINTF("I2C init: SDA=%d SCL=%d, LP_AON_GPIO_MUX=0x%08x\n", SDA, SCL, REG_READ(LP_AON_GPIO_MUX_REG));
	#else
	Wire.begin(); // init I2C
	#endif
#endif

	hw_type = HW_TYPE_UNKNOWN;
	hw_rev = 0;

#if defined(ESP8266)  // ESP8266 specific initializations

/* detect hardware revision type */
	if(detect_i2c(MAIN_I2CADDR)) {	// check if main PCF8574 exists
		/* assign revision 0 pins */
		PIN_BUTTON_1 = V0_PIN_BUTTON_1;
		PIN_BUTTON_2 = V0_PIN_BUTTON_2;
		PIN_BUTTON_3 = V0_PIN_BUTTON_3;
		PIN_RFRX = V0_PIN_RFRX;
		PIN_RFTX = V0_PIN_RFTX;
		PIN_BOOST = V0_PIN_BOOST;
		PIN_BOOST_EN = V0_PIN_BOOST_EN;
		PIN_SENSOR1 = V0_PIN_SENSOR1;
		PIN_SENSOR2 = V0_PIN_SENSOR2;

		/* check hardware type */
		if(detect_i2c(ACDR_I2CADDR)) {
			hw_type = HW_TYPE_AC;
			drio = new PCF8574(ACDR_I2CADDR);
		} else if(detect_i2c(DCDR_I2CADDR)) {
			hw_type = HW_TYPE_DC;
			drio = new PCF8574(DCDR_I2CADDR);
		} else if(detect_i2c(LADR_I2CADDR)) {
			hw_type = HW_TYPE_LATCH;
			drio = new PCF8574(LADR_I2CADDR);
		} else {
			hw_type = HW_TYPE_UNKNOWN;
			drio = new PCF8574(ACDR_I2CADDR);
		}

		mainio = new PCF8574(MAIN_I2CADDR);
		mainio->i2c_write(0, 0x0F); // set lower four bits of main PCF8574 (8-ch) to high

		digitalWriteExt(V0_PIN_PWR_TX, 1); // turn on TX power
		digitalWriteExt(V0_PIN_PWR_RX, 1); // turn on RX power
		pinModeExt(PIN_BUTTON_2, INPUT_PULLUP);
		digitalWriteExt(PIN_BOOST, LOW);
		digitalWriteExt(PIN_BOOST_EN, LOW);
		digitalWriteExt(PIN_LATCH_COM, LOW);

	} else {

		pinMode(16, INPUT);
		if(digitalRead(16)==LOW) {
			// revision 1
			hw_rev = 1;
			if(detect_i2c(ACDR_I2CADDR)) {
				hw_type = HW_TYPE_AC;
				drio = new PCA9555(ACDR_I2CADDR);
			} else if(detect_i2c(DCDR_I2CADDR)) {
				hw_type = HW_TYPE_DC;
				drio = new PCA9555(DCDR_I2CADDR);
			} else if(detect_i2c(LADR_I2CADDR)) {
				hw_type = HW_TYPE_LATCH;
				drio = new PCA9555(LADR_I2CADDR);
			} else {
				hw_type = HW_TYPE_UNKNOWN;
				drio = new PCA9555(ACDR_I2CADDR);
			}
			mainio = drio;

			mainio->i2c_write(NXP_CONFIG_REG, V1_IO_CONFIG);
			mainio->i2c_write(NXP_OUTPUT_REG, V1_IO_OUTPUT);

			PIN_BUTTON_1 = V1_PIN_BUTTON_1;
			PIN_BUTTON_2 = V1_PIN_BUTTON_2;
			PIN_BUTTON_3 = V1_PIN_BUTTON_3;
			PIN_RFRX = V1_PIN_RFRX;
			PIN_RFTX = V1_PIN_RFTX;
			PIN_IOEXP_INT = V1_PIN_IOEXP_INT;
			PIN_BOOST = V1_PIN_BOOST;
			PIN_BOOST_EN = V1_PIN_BOOST_EN;
			PIN_LATCH_COM = V1_PIN_LATCH_COM;
			PIN_SENSOR1 = V1_PIN_SENSOR1;
			PIN_SENSOR2 = V1_PIN_SENSOR2;
		} else { // revision 2 and above
			// conditions for revision 4:
			// * has I2C EEPROM @ 0x52? --> OS 3.4 AC (skipping 0x51 due to conflict with PCF8563)
			// * has CH224A/Q @ both 0x22, 0x23? --> OS 3.4 DC
			bool has_eeprom_2 = detect_i2c(EEPROM_I2CADDR+2);
			bool has_ch224_0 = detect_i2c(CH224_I2CADDR);
			bool has_ch224_1 = detect_i2c(CH224_I2CADDR+1);
			if(has_eeprom_2 || (has_ch224_0 && has_ch224_1)) {
				hw_rev = 4;
				drio = new PCA9555(ACDR_I2CADDR); // all OS 3.4 models have IOEXP at 0x21 due to address conflicts with CH224
				mainio = drio;
				if(has_ch224_0 && has_ch224_1) {
					hw_type = HW_TYPE_DC;
					usbpd->begin();
				} else {
					hw_type = HW_TYPE_AC;
				}
			} else {
				if(detect_i2c(EEPROM_I2CADDR)) { // revision 3 has an I2C EEPROM at this address
					hw_rev = 3;
				} else {
					hw_rev = 2;
				}
				if(detect_i2c(ACDR_I2CADDR)) {
					hw_type = HW_TYPE_AC;
					drio = new PCA9555(ACDR_I2CADDR);
				} else if(detect_i2c(DCDR_I2CADDR)) {
					hw_type = HW_TYPE_DC;
					drio = new PCA9555(DCDR_I2CADDR);
				} else if(detect_i2c(LADR_I2CADDR)) {
					hw_type = HW_TYPE_LATCH;
					drio = new PCA9555(LADR_I2CADDR);
				} else {
					hw_type = HW_TYPE_UNKNOWN;
					drio = new PCA9555(ACDR_I2CADDR);
				}
			}
			mainio = drio;

			mainio->i2c_write(NXP_CONFIG_REG, V2_IO_CONFIG);
			mainio->i2c_write(NXP_OUTPUT_REG, V2_IO_OUTPUT);

			PIN_BUTTON_1 = V2_PIN_BUTTON_1;
			PIN_BUTTON_2 = V2_PIN_BUTTON_2;
			PIN_BUTTON_3 = V2_PIN_BUTTON_3;
			PIN_RFTX = V2_PIN_RFTX;
			PIN_BOOST = V2_PIN_BOOST;
			PIN_BOOST_EN = V2_PIN_BOOST_EN;
			PIN_LATCH_COMK = V2_PIN_LATCH_COMK; // os3.2latch uses H-bridge separate cathode and anode design
			PIN_LATCH_COMA = V2_PIN_LATCH_COMA;
			PIN_SENSOR1 = V2_PIN_SENSOR1;
			PIN_SENSOR2 = V2_PIN_SENSOR2;
		}
	}

	/* detect expanders */
	for(unsigned char i=0;i<(MAX_NUM_BOARDS)/2;i++)
		expanders[i] = NULL;
	detect_expanders();


	DEBUG_PRINTLN(F("OpenSprinkler begin2"));
#elif defined(ESP32)
	// ESP32 does not have revision detection
	hw_rev = 10; // assume revision 10 for ESP32 builds

	if(detect_i2c(ACDR_I2CADDR)) {
		DEBUG_PRINTLN(F("AC detected"));
		hw_type = HW_TYPE_AC;
		drio = new PCA9555(ACDR_I2CADDR);
	} else if(detect_i2c(DCDR_I2CADDR)) {
		DEBUG_PRINTLN(F("DC detected"));
		hw_type = HW_TYPE_DC;
		drio = new PCA9555(DCDR_I2CADDR);
	} else if(detect_i2c(LADR_I2CADDR)) {
		DEBUG_PRINTLN(F("LATCH detected"));
		hw_type = HW_TYPE_LATCH;
		drio = new PCA9555(LADR_I2CADDR);
	} else {
		hw_type = HW_TYPE_UNKNOWN;
		drio = new PCA9555(ACDR_I2CADDR);
	}
	mainio = drio;
	mainio->i2c_write(NXP_OUTPUT_REG, IO_OUTPUT);
	mainio->i2c_write(NXP_CONFIG_REG, IO_CONFIG);
	

	/* detect expanders */
	for(unsigned char i=0;i<(MAX_NUM_BOARDS)/2;i++)
		expanders[i] = NULL;
	detect_expanders();

	DEBUG_PRINTLN(F("OpenSprinkler begin3"));
#else

	// shift register setup
	pinMode(PIN_SR_OE, OUTPUT);
	// pull shift register OE high to disable output
	digitalWrite(PIN_SR_OE, HIGH);
	pinMode(PIN_SR_LATCH, OUTPUT);
	digitalWrite(PIN_SR_LATCH, HIGH);

	pinMode(PIN_SR_CLOCK, OUTPUT);

	#if defined(OSPI)
		pin_sr_data = PIN_SR_DATA;
		// detect RPi revision
		unsigned int rev = detect_rpi_rev();
		if (rev==0x0002 || rev==0x0003)
			pin_sr_data = PIN_SR_DATA_ALT;
		// if this is revision 1, use PIN_SR_DATA_ALT
		pinMode(pin_sr_data, OUTPUT);
	#else
		pinMode(PIN_SR_DATA, OUTPUT);
	#endif

#endif

#if defined(OSPI)
	pinModeExt(PIN_BUTTON_1, INPUT_PULLUP);
	pinModeExt(PIN_BUTTON_2, INPUT_PULLUP);
	pinModeExt(PIN_BUTTON_3, INPUT_PULLUP);
#endif

	// init masters_last_on array
	memset(masters_last_on, 0, sizeof(masters_last_on));

	DEBUG_PRINTLN(F("OpenSprinkler begin4"));

#if defined(ESP8266) || defined(ESP32)
	// OS 3.0 has two independent sensors
	pinModeExt(PIN_SENSOR1, INPUT_PULLUP);
	pinModeExt(PIN_SENSOR2, INPUT_PULLUP);

#else
	// pull shift register OE low to enable output
	digitalWrite(PIN_SR_OE, LOW);
	// Rain sensor port set up
	pinMode(PIN_SENSOR1, INPUT_PULLUP);
	#if defined(PIN_SENSOR2)
	pinMode(PIN_SENSOR2, INPUT_PULLUP);
	#endif
#endif

	// Default controller status variables
	// ConStatus lives in EXT_RAM_BSS on ESP targets. On some soft reboots
	// that memory can retain stale bits, so clear it explicitly.
	memset(&status, 0, sizeof(status));
	memset(&old_status, 0, sizeof(old_status));

	// Initialize non-zero defaults.
	status.enabled = 1;
	status.safe_reboot = 0;
	status.overcurrent_sid = 0;  // explicit zero (SPIRAM BSS not always zeroed on soft-reset)
	status.overcurrent_ma = 0;

	// Initialize rain sensor delay timers to 0
	sensor1_on_timer = 0;
	sensor1_off_timer = 0;
	sensor2_on_timer = 0;
	sensor2_off_timer = 0;

	old_status = status;

	nvdata.sunrise_time = 360;  // 6:00am default sunrise
	nvdata.sunset_time = 1080;  // 6:00pm default sunset
	nvdata.reboot_cause = REBOOT_CAUSE_POWERON;

	nboards = 1;
	nstations = nboards*8;

	// set rf data pin, unless it is not being used
	if(PIN_RFTX != 255) {
		pinModeExt(PIN_RFTX, OUTPUT);
		digitalWriteExt(PIN_RFTX, LOW);
	}

#if defined(ARDUINO)  // AVR SD and LCD functions

	DEBUG_PRINTLN(F("OpenSprinkler begin5"));
	#if defined(ESP8266) || defined(ESP32)  // OS3.0 specific detections

		status.has_curr_sense = 1;  // OS3.0 has current sensing capacility
		// baseline_current is dynamically measured when idle
		baseline_current = 0;
		baseline_ema = 0;
		baseline_initialized = false;

	#else // OS 2.3 specific detections

		// detect hardware type
		if (detect_i2c(MAC_CTRL_ID)) {
			Wire.beginTransmission(MAC_CTRL_ID);
			Wire.write(0x00);
			Wire.endTransmission();
			Wire.requestFrom(MAC_CTRL_ID, 1);
			unsigned char ret = Wire.read();
			if (ret == HW_TYPE_AC || ret == HW_TYPE_DC || ret == HW_TYPE_LATCH) {
				hw_type = ret;
			} else {
				hw_type = HW_TYPE_AC; // if type not supported, make it AC
			}
		}

		if (hw_type == HW_TYPE_DC) {
			pinMode(PIN_BOOST, OUTPUT);
			digitalWrite(PIN_BOOST, LOW);

			pinMode(PIN_BOOST_EN, OUTPUT);
			digitalWrite(PIN_BOOST_EN, LOW);
		}

		// detect if current sensing pin is present
		pinMode(PIN_CURR_DIGITAL, INPUT);
		digitalWrite(PIN_CURR_DIGITAL, HIGH); // enable internal pullup
		status.has_curr_sense = digitalRead(PIN_CURR_DIGITAL) ? 0 : 1;
		digitalWrite(PIN_CURR_DIGITAL, LOW);
		baseline_current = 0;

	#endif
#endif

DEBUG_PRINTLN(F("OpenSprinkler begin6"));

#if defined(USE_DISPLAY)
	lcd_start();
DEBUG_PRINTLN(F("OpenSprinkler begin6a"));
	#if defined(USE_SSD1306)
		lcd.createChar(ICON_ETHER_CONNECTED, _iconimage_ether_connected);
		lcd.createChar(ICON_ETHER_DISCONNECTED, _iconimage_ether_disconnected);
		lcd.createChar(ICON_WIFI_CONNECTED, _iconimage_wifi_connected);
		lcd.createChar(ICON_WIFI_DISCONNECTED, _iconimage_wifi_disconnected);
	#elif defined(USE_LCD)
		lcd.createChar(ICON_ETHER_CONNECTED, _iconimage_connected);
		lcd.createChar(ICON_ETHER_DISCONNECTED, _iconimage_disconnected);
	#endif

	DEBUG_PRINTLN(F("OpenSprinkler begin6b"));
	lcd.createChar(ICON_REMOTEXT, _iconimage_remotext);
	lcd.createChar(ICON_RAINDELAY, _iconimage_raindelay);
	lcd.createChar(ICON_RAIN, _iconimage_rain);
	lcd.createChar(ICON_SOIL, _iconimage_soil);
#endif

DEBUG_PRINTLN(F("OpenSprinkler begin6c"));

#if defined(ESP32C5)
	// Hardware self-test for hand-soldered boards: launched by HOLDING B1 and B2
	// together during boot. It runs here — after the display and IO-expander are
	// initialised but BEFORE the external-flash LittleFS mount — so a board with
	// a faulty flash (which would otherwise stall at the mount) can still be
	// diagnosed. The test does not touch the filesystem. The B1+B2 combo cannot
	// be confused with the single-button boot menu, and the test always exits by
	// resetting the device.
	pinModeExt(PIN_BUTTON_1, INPUT_PULLUP);
	pinModeExt(PIN_BUTTON_2, INPUT_PULLUP);
	if (digitalReadExt(PIN_BUTTON_1) == 0 && digitalReadExt(PIN_BUTTON_2) == 0) {
		ulong hwt_hold_start = millis();
		bool hwt_held = true;
		while (millis() - hwt_hold_start < BUTTON_HOLD_MS) {
			if (digitalReadExt(PIN_BUTTON_1) != 0 || digitalReadExt(PIN_BUTTON_2) != 0) { hwt_held = false; break; }
			delay(10);
		}
		if (hwt_held) {
			// wait for both buttons to be released so the held combo is not
			// misread by the test's own button handling
			while (digitalReadExt(PIN_BUTTON_1) == 0 || digitalReadExt(PIN_BUTTON_2) == 0) delay(10);
			delay(50); // debounce
			hardware_selftest();
		}
	}
#endif

#if defined(ARDUINO)
	#if defined(ESP8266) || defined(ESP32)
		lcd.setCursor(0,0);
		lcd.print(F("Init file system"));
		lcd.setCursor(0,1);
		#if defined(ESP8266)
		if(!LittleFS.begin()) {
			// After an "erase flash", LittleFS may be unformatted.
			// Try formatting once, then stall if we still can't mount.
			DEBUG_PRINTLN(F("LittleFS.begin() failed; formatting..."));
			LittleFS.format();
			file_cache_invalidate();
			if(!LittleFS.begin()) {
				// !!! flash init failed, stall as we cannot proceed
				lcd.setCursor(0, 0);
				lcd_print_pgm(PSTR("Error Code: 0x2D"));
				while(1) { delay(1000); }
			}
		}
		#else
		DEBUG_PRINTLN(F("OpenSprinkler begin6d"));
		if(!LittleFS.begin(true, "/littlefs", 10, "littlefs_ext")) {
			if (!LittleFS.begin(true)) {
				// !!! flash init failed, stall as we cannot proceed
				lcd.setCursor(0, 0);
				lcd_print_pgm(PSTR("Error Code: 0x2D"));
				delay(5000);
			}
		}
		if (!file_exists(SOPTS_FILENAME)){
			// format external littlefs if not existing
			lcd_print_pgm(PSTR("Formating ext FS"));
			DEBUG_PRINTF(F("Formatting external LittleFS...\n"));
			LittleFS.end();
			LittleFS.format();
			file_cache_invalidate();
			if(!LittleFS.begin(true, "/littlefs", 10, "littlefs_ext") && !LittleFS.begin(true)) {
				lcd.setCursor(0, 0);
				lcd_print_pgm(PSTR("Error Code: 0x2D"));
				delay(5000);
			}
			DEBUG_PRINTF(F("completed.\n"));
		}
		#endif
DEBUG_PRINTLN(F("OpenSprinkler begin6e"));
		#if defined(ESP8266)
			FSInfo fs_info;
			LittleFS.info(fs_info);
			DEBUG_PRINTF(F("Total space: %lu kB\n"), (unsigned long)(fs_info.totalBytes / 1024));
			DEBUG_PRINTF(F("Used space:  %lu kB\n"), (unsigned long)(fs_info.usedBytes / 1024));
			DEBUG_PRINTF(F("Free space:  %lu kb\n"), (unsigned long)((fs_info.totalBytes - fs_info.usedBytes) / 1024));
		#else
			DEBUG_PRINTF(F("Total space: %lu kB\n"), (unsigned long)(LittleFS.totalBytes() / 1024));
			DEBUG_PRINTF(F("Used space:  %lu kB\n"), (unsigned long)(LittleFS.usedBytes() / 1024));
			DEBUG_PRINTF(F("Free space:  %lu kb\n"), (unsigned long)((LittleFS.totalBytes()-LittleFS.usedBytes()) / 1024));
		#endif

		// Reset all stations after filesystem is mounted to avoid early file access
		clear_all_station_bits();
		apply_all_station_bits();

		state = OS_STATE_INITIAL;

	#else

		// set sd cs pin high to release SD
		pinMode(PIN_SD_CS, OUTPUT);
		digitalWrite(PIN_SD_CS, HIGH);

		if(!sd.begin(PIN_SD_CS, SPI_HALF_SPEED)) {
			// !!! sd card not detected, stall as we cannot proceed
			lcd.setCursor(0, 0);
			lcd_print_pgm(PSTR("Error Code: 0x2D"));
			while(1){}
		}

		// Reset all stations after filesystem is mounted
		clear_all_station_bits();
		apply_all_station_bits();

	#endif

	DEBUG_PRINTLN(F("OpenSprinkler begin7"));

	// set button pins
	// enable internal pullup
	pinModeExt(PIN_BUTTON_1, INPUT_PULLUP);
	pinModeExt(PIN_BUTTON_2, INPUT_PULLUP);
	pinModeExt(PIN_BUTTON_3, INPUT_PULLUP);

	// detect and check RTC type
	RTC.detect();

#else
	//DEBUG_PRINTLN(get_runtime_path());
#endif
DEBUG_PRINTLN(F("OpenSprinkler begin-exit"));
}

#if defined(ESP8266)
/** Setup PD voltage
 *
 */
void OpenSprinkler::setup_pd_voltage() {
	actual_pd_voltage = 0;
	if(!(hw_rev==4 && hw_type==HW_TYPE_DC)) return;
	if(usbpd && usbpd->update_power_data()) {
		uint16_t tpdv = iopts[IOPT_TARGET_PD_VOLTAGE];
		if(tpdv < 50) tpdv = DEFAULT_TARGET_PD_VOLTAGE; // anything below 5.0V will be force converted to default tpdv
		usbpd->request_voltage_closest(tpdv*100);
		delay(200);
		actual_pd_voltage = usbpd->get_output_voltage_mv()/100; // read back the actual voltage
	} else {
		delete usbpd;
		usbpd = nullptr;
		// the power source does not support PD
	}
}
#endif

#if defined(ESP8266) || defined(ESP32)
/** LATCH boost voltage
 *
 */
void OpenSprinkler::latch_boost(int8_t volt) {
	// if volt is negative or larger than max volt, ignore it and boost according to BOOST_TIME only
	if(volt<0 || volt>iopt_max[IOPT_LATCH_ON_VOLTAGE]) {
		digitalWriteExt(PIN_BOOST, HIGH);      // enable boost converter
		delay((int)iopts[IOPT_BOOST_TIME]<<2); // wait for booster to charge
		digitalWriteExt(PIN_BOOST, LOW);       // disable boost converter
	} else {
		if(volt == 0) volt = DEFAULT_LATCH_BOOST_VOLTAGE;
	    // boost to specified volt, up to time specified by BOOST_TIME
    	uint16_t top = (uint16_t)(volt * 19.25f); // ADC = 1024 * volt * 1.5k / 79.8k
		if(analogRead(PIN_CURR_SENSE)>=top) return; // if the voltage has already reached top, return right away
    	uint32_t boost_timeout = millis() + (iopts[IOPT_BOOST_TIME]<<2);
    	digitalWriteExt(PIN_BOOST, HIGH);
    	// boost until either top voltage is reached or boost timeout is reached
		while((long)(millis()-boost_timeout)<0 && analogRead(PIN_CURR_SENSE)<top) { // overflow proof
      		delay(5);
    	}
    	digitalWriteExt(PIN_BOOST, LOW);
	}
}

/** Set all zones (for LATCH controller)
 *  This function sets all zone pins (including COM) to a specified value
 */
void OpenSprinkler::latch_setallzonepins(unsigned char value) {
	digitalWriteExt(PIN_LATCH_COM, value);  // set latch com pin
	// Handle driver board (on main controller)
	if(drio->type==IOEXP_TYPE_9555) { // LATCH contorller only uses PCA9555, no other type
		uint16_t reg = drio->i2c_read(NXP_OUTPUT_REG);  // read current output reg value
		if(value) reg |= 0x00FF;  // first 8 zones are the lowest 8 bits of main driver board
		else reg &= 0xFF00;
		drio->i2c_write(NXP_OUTPUT_REG, reg); // write value to register
	}
	// Handle all expansion boards
	for(unsigned char i=0;i<MAX_EXT_BOARDS/2;i++) {
		if(expanders[i]->type==IOEXP_TYPE_9555) {
			expanders[i]->i2c_write(NXP_OUTPUT_REG, value?0xFFFF:0x0000);
		}
	}
}

void OpenSprinkler::latch_disable_alloutputs_v2(unsigned char expvalue) {
	digitalWriteExt(PIN_LATCH_COMA, LOW);
	digitalWriteExt(PIN_LATCH_COMK, LOW);

	// latch v2 has a pca9555 the lowest 8 bits of which control all h-bridge anode pins
	drio->i2c_write(NXP_OUTPUT_REG, drio->i2c_read(NXP_OUTPUT_REG) & 0xFF00);
	// latch v2 has a 74hc595 which controls all h-bridge cathode pins
	drio->shift_out(V2_PIN_SRLAT, V2_PIN_SRCLK, V2_PIN_SRDAT, 0x00);

	// Handle all expansion boards
	for(byte i=0;i<MAX_EXT_BOARDS/2;i++) {
		if(expanders[i]->type==IOEXP_TYPE_9555) {
			expanders[i]->i2c_write(NXP_OUTPUT_REG, expvalue?0xFFFF:0x0000);
		}
	}
}

/** Set one zone (for LATCH controller)
 *  This function sets one specified zone pin to a specified value
 */
void OpenSprinkler::latch_setzonepin(unsigned char sid, unsigned char value) {
	if(sid<8) { // on main controller
		if(drio->type==IOEXP_TYPE_9555) { // LATCH contorller only uses PCA9555, no other type
			uint16_t reg = drio->i2c_read(NXP_OUTPUT_REG);  // read current output reg value
			if(value) reg |= (1<<sid);
			else reg &= (~(1<<sid));
			drio->i2c_write(NXP_OUTPUT_REG, reg);  // write value to register
		}
	} else {  // on expander
		unsigned char bid=(sid-8)>>4;
		uint16_t s=(sid-8)&0x0F;
		if(expanders[bid]->type==IOEXP_TYPE_9555) {
			uint16_t reg = expanders[bid]->i2c_read(NXP_OUTPUT_REG);  // read current output reg value
			if(value) reg |= (1<<s);
			else reg &= (~(1<<s));
			expanders[bid]->i2c_write(NXP_OUTPUT_REG, reg);
		}
	}
}

void OpenSprinkler::latch_setzoneoutput_v2(unsigned char sid, unsigned char A, unsigned char K) {
	if(A==HIGH && K==HIGH) return; // A and K must not be HIGH at the same time

	if(sid<8) { // on main controller
		// v2 latch driver has one PCA9555, the lowest 8-bits of which control all anode pins
		// and one 74HC595, which controls all cathod pins
		uint16_t reg = drio->i2c_read(NXP_OUTPUT_REG);
		if(A) reg |= (1<<sid); // lowest 8 bits of 9555 control output anodes
		else reg &= (~(1<<sid));
		drio->i2c_write(NXP_OUTPUT_REG, reg);

		drio->shift_out(V2_PIN_SRLAT, V2_PIN_SRCLK, V2_PIN_SRDAT, K ? (1<<sid) : 0);

	} else { // for expander
		byte bid=(sid-8)>>4;
		uint16_t s=(sid-8)&0x0F;
		if(expanders[bid]->type==IOEXP_TYPE_9555) {
			uint16_t reg = expanders[bid]->i2c_read(NXP_OUTPUT_REG);  // read current output reg value
			if(A==HIGH && K==LOW) reg |= (1<<s);
			else if(K==HIGH && A==LOW) reg &= (~(1<<s));
			expanders[bid]->i2c_write(NXP_OUTPUT_REG, reg);
		}
	}
}

/** LATCH open / close a station
 *
 */
void OpenSprinkler::latch_open(unsigned char sid) {
	if(hw_rev>=2) {
		DEBUG_PRINTLN(F("latch_open_v2"));
		latch_disable_alloutputs_v2(HIGH); // disable all output pins; set expanders all to HIGH
		DEBUG_PRINTLN(F("boost on voltage: "));
		DEBUG_PRINTLN(iopts[IOPT_LATCH_ON_VOLTAGE]);
		latch_boost(iopts[IOPT_LATCH_ON_VOLTAGE]); // generate boost voltage
		digitalWriteExt(PIN_LATCH_COMA, HIGH); // enable COM+
		latch_setzoneoutput_v2(sid, LOW, HIGH); // enable sid-
		digitalWriteExt(PIN_BOOST_EN, HIGH); // enable output path
		delay(150);
		digitalWriteExt(PIN_BOOST_EN, LOW); // disabled output boosted voltage path
		latch_disable_alloutputs_v2(HIGH); // disable all output pins; set expanders all to HIGH
	} else {
		latch_boost();  // boost voltage
		latch_setallzonepins(HIGH);  // set all switches to HIGH, including COM
		latch_setzonepin(sid, LOW); // set the specified switch to LOW
		delay(1); // delay 1 ms for all gates to stablize
		digitalWriteExt(PIN_BOOST_EN, HIGH); // dump boosted voltage
		delay(100);                          // for 100ms
		latch_setzonepin(sid, HIGH);  // set the specified switch back to HIGH
		digitalWriteExt(PIN_BOOST_EN, LOW);  // disable boosted voltage
	}
}

void OpenSprinkler::force_close_latch(unsigned char sid) {
	if (os.hw_type==HW_TYPE_LATCH) {
		unsigned char bid=sid>>3,s=sid&0x07;
		if(os.attrib_spe[bid]&(1<<s)) return; // if this is a special stations
		unsigned char stype = get_station_type(sid);
		if(stype==STN_TYPE_STANDARD) {
			latch_close(sid); // force close latch
		}
	}
}

void OpenSprinkler::latch_close(unsigned char sid) {
	if(hw_rev>=2) {
		DEBUG_PRINTLN(F("latch_close_v2"));
		latch_disable_alloutputs_v2(LOW); // disable all output pins; set expanders all to LOW
		DEBUG_PRINTLN(F("boost off voltage: "));
		DEBUG_PRINTLN(iopts[IOPT_LATCH_OFF_VOLTAGE]);
		latch_boost(iopts[IOPT_LATCH_OFF_VOLTAGE]); // generate boost voltage
		latch_setzoneoutput_v2(sid, HIGH, LOW); // enable sid+
		digitalWriteExt(PIN_LATCH_COMK, HIGH); // enable COM-
		digitalWriteExt(PIN_BOOST_EN, HIGH); // enable output path
		delay(150);
		digitalWriteExt(PIN_BOOST_EN, LOW); // disable output boosted voltage path
		latch_disable_alloutputs_v2(HIGH); // disable all output pins; set expanders all to HIGH
	} else {
		latch_boost();  // boost voltage
		latch_setallzonepins(LOW);  // set all switches to LOW, including COM
		latch_setzonepin(sid, HIGH);// set the specified switch to HIGH
		delay(1); // delay 1 ms for all gates to stablize
		digitalWriteExt(PIN_BOOST_EN, HIGH); // dump boosted voltage
		delay(100);                          // for 100ms
		latch_setzonepin(sid, LOW);  // set the specified switch back to LOW
		digitalWriteExt(PIN_BOOST_EN, LOW);  // disable boosted voltage
		latch_setallzonepins(HIGH);  // set all switches back to HIGH
	}
}

/**
 * LATCH version of apply_all_station_bits
 */
void OpenSprinkler::latch_apply_all_station_bits() {
	if(hw_type==HW_TYPE_LATCH && engage_booster) {
		for(unsigned char i=0;i<nstations;i++) {
			unsigned char bid = i>>3;
			unsigned char s = i&0x07;
			unsigned char mask = (unsigned char)1<<s;
			if(station_bits[bid] & mask) {
				if(prev_station_bits[bid] & mask) continue; // already set
				latch_open(i);
			} else {
				if(!(prev_station_bits[bid] & mask)) continue; // already reset
				latch_close(i);
			}
		}
		engage_booster = 0;
		memcpy(prev_station_bits, station_bits, MAX_NUM_BOARDS);
	}
}
#endif

/** Apply all station bits
 * !!! This will activate/deactivate valves !!!
 */
void OpenSprinkler::apply_all_station_bits(void (*post_activation_callback)()) {

#if defined(ESP8266) || defined(ESP32)
	if(hw_type==HW_TYPE_LATCH) {
		// if controller type is latching, the control mechanism is different
		// hence will be handled separately
		latch_apply_all_station_bits();
	} else {
		// Handle DC booster
		if(hw_type==HW_TYPE_DC && engage_booster) {
			// for DC controller: boost voltage and enable output path
			digitalWriteExt(PIN_BOOST_EN, LOW);  // disfable output path
			digitalWriteExt(PIN_BOOST, HIGH);    // enable boost converter
			delay((int)iopts[IOPT_BOOST_TIME]<<2);  // wait for booster to charge
			digitalWriteExt(PIN_BOOST, LOW);  // disable boost converter
			digitalWriteExt(PIN_BOOST_EN, HIGH);  // enable output path
			engage_booster = 0;
		}

		// Handle driver board (on main controller)
		if(drio->type==IOEXP_TYPE_9555) {
			/* revision >= 1 uses PCA9555 with active high logic */
			uint16_t reg = drio->i2c_read(NXP_OUTPUT_REG);  // read current output reg value
			reg = (reg&0xFF00) | station_bits[0]; // output channels are the low 8-bit
			drio->i2c_write(NXP_OUTPUT_REG, reg); // write value to register
		} else if(drio->type==IOEXP_TYPE_8574) {
			/* revision 0 uses PCF8574 with active low logic, so all bits must be flipped */
			drio->i2c_write(NXP_OUTPUT_REG, ~station_bits[0]);
		}

		// Handle expansion boards
		for(int i=0;i<MAX_EXT_BOARDS/2;i++) {
			uint16_t data = station_bits[i*2+2];
			data = (data<<8) + station_bits[i*2+1];
			if(expanders[i]->type==IOEXP_TYPE_9555) {
				expanders[i]->i2c_write(NXP_OUTPUT_REG, data);
			} else {
				expanders[i]->i2c_write(NXP_OUTPUT_REG, ~data);
			}
		}
	}

#else
	digitalWrite(PIN_SR_LATCH, LOW);
	unsigned char bid, s, sbits;

	// Shift out all station bit values
	// from the highest bit to the lowest
	for(bid=0;bid<=MAX_EXT_BOARDS;bid++) {
		if (status.enabled) // TODO: checking enabled bit here is inconsistent with Arduino implementation
			sbits = station_bits[MAX_EXT_BOARDS-bid];
		else
			sbits = 0;

		for(s=0;s<8;s++) {
			digitalWrite(PIN_SR_CLOCK, LOW);
	#if defined(OSPI) // if OSPI, use dynamically assigned pin_sr_data
			digitalWrite(pin_sr_data, (sbits & ((unsigned char)1<<(7-s))) ? HIGH : LOW );
	#else
			digitalWrite(PIN_SR_DATA, (sbits & ((unsigned char)1<<(7-s))) ? HIGH : LOW );
	#endif
			digitalWrite(PIN_SR_CLOCK, HIGH);
		}
	}

	#if defined(ARDUINO)
	if((hw_type==HW_TYPE_DC) && engage_booster) {
		// for DC controller: boost voltage
		digitalWrite(PIN_BOOST_EN, LOW);  // disable output path
		digitalWrite(PIN_BOOST, HIGH);    // enable boost converter
		delay((int)iopts[IOPT_BOOST_TIME]<<2);  // wait for booster to charge
		digitalWrite(PIN_BOOST, LOW);  // disable boost converter

		digitalWrite(PIN_BOOST_EN, HIGH);  // enable output path
		digitalWrite(PIN_SR_LATCH, HIGH);
		engage_booster = 0;
	} else {
		digitalWrite(PIN_SR_LATCH, HIGH);
	}
	#else
	digitalWrite(PIN_SR_LATCH, HIGH);
	// Automated tests simulation logging for GPIO zones
	{
		static bool last_zone_states[MAX_NUM_STATIONS] = {false};
		for(unsigned char i = 0; i < nstations; i++) {
			unsigned char bid = i >> 3;
			unsigned char s = i & 0x07;
			bool is_on = status.enabled ? (((station_bits[bid] >> s) & 0x01) != 0) : false;
			if (is_on != last_zone_states[i]) {
				last_zone_states[i] = is_on;
				time_t rawtime = time(NULL);
				struct tm *timeinfo = localtime(&rawtime);
				char time_buffer[80];
				strftime(time_buffer, sizeof(time_buffer), "[%Y-%m-%d %H:%M:%S]", timeinfo);
				printf("%s Zone %d: %s\n", time_buffer, i + 1, is_on ? "An" : "Aus");
				fflush(stdout);
			}
		}
	}
	#endif
#endif

	// If a post activation callback function is defined, call it here
	if(post_activation_callback) post_activation_callback();

	if(iopts[IOPT_SPE_AUTO_REFRESH]) {
		// handle refresh of RF and remote stations
		// we refresh the station that's next in line
		static unsigned char next_sid_to_refresh = MAX_NUM_STATIONS>>1;
		static unsigned char lastnow = 0;
		time_os_t curr_time = now_tz();
		unsigned char _now = (curr_time & 0xFF);
		if (lastnow != _now) {  // perform this no more than once per second
			lastnow = _now;
			next_sid_to_refresh = (next_sid_to_refresh+1) % MAX_NUM_STATIONS;
			unsigned char bid=next_sid_to_refresh>>3,s=next_sid_to_refresh&0x07;
			if(os.attrib_spe[bid]&(1<<s)) { // check if this is a special station
				bid=next_sid_to_refresh>>3;
				s=next_sid_to_refresh&0x07;
				bool on = (station_bits[bid]>>s)&0x01;
				#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
				if (!on && get_station_type(next_sid_to_refresh) == STN_TYPE_ZIGBEE && sensor_zigbee_station_status_code(next_sid_to_refresh) == 1) {
					return;
				}
				#endif
				uint16_t dur = 0;
				if(on) {
					unsigned char sqi=pd.station_qid[next_sid_to_refresh];
					RuntimeQueueStruct *q=pd.queue+sqi;
					if(sqi<255 && q->st>0 && q->st+q->dur>curr_time) {
						dur = q->st+q->dur-curr_time;
					}
				}
				switch_special_station(next_sid_to_refresh, on, dur);
			}
		}
	}
}

/** Read rain sensor status */
void OpenSprinkler::detect_binarysensor_status(time_os_t curr_time) {
    time_os_t sensor_time = (time_os_t)(millis() / 1000UL);

	// sensor_type: 0 if normally closed, 1 if normally open
	if(iopts[IOPT_SENSOR1_TYPE]==SENSOR_TYPE_NONE || iopts[IOPT_SENSOR1_TYPE]==SENSOR_TYPE_RAIN || iopts[IOPT_SENSOR1_TYPE]==SENSOR_TYPE_SOIL) {
		if(hw_rev>=2)	pinMode(PIN_SENSOR1, INPUT_PULLUP); // this seems necessary for OS 3.2
		unsigned char val = digitalReadExt(PIN_SENSOR1);
		status.sensor1 = status.forced_sensor1 || ((val == iopts[IOPT_SENSOR1_OPTION]) ? 0 : 1);
		if(status.sensor1) {
			if(!sensor1_on_timer) {
				// add minimum of 5 seconds on delay
				ulong delay_time = (ulong)iopts[IOPT_SENSOR1_ON_DELAY]*60;
				sensor1_on_timer = sensor_time + (delay_time>5?delay_time:5);
				sensor1_off_timer = 0;
			} else {
				if(sensor_time > sensor1_on_timer) {
					status.sensor1_active = 1;
				}
			}
		} else {
			if(!sensor1_off_timer) {
				ulong delay_time = (ulong)iopts[IOPT_SENSOR1_OFF_DELAY]*60;
				sensor1_off_timer = sensor_time + (delay_time>5?delay_time:5);
				sensor1_on_timer = 0;
			} else {
				if(sensor_time > sensor1_off_timer) {
					status.sensor1_active = 0;
				}
			}
		}
	} else {
		status.sensor1 = 0;
		// Clear active state and timers immediately when sensor type is not RAIN/SOIL.
		// Without this, sensor1_active can get stuck at 1 if the type is changed to NONE
		// while the sensor was already active (e.g. misconfigured NC option with no sensor).
		status.sensor1_active = 0;
		sensor1_on_timer = 0;
		sensor1_off_timer = 0;
	}

	// ESP8266 is guaranteed to have sensor 2
#if defined(ESP8266) || defined(ESP32) || defined(PIN_SENSOR2)
	if(iopts[IOPT_SENSOR2_TYPE]==SENSOR_TYPE_NONE || iopts[IOPT_SENSOR2_TYPE]==SENSOR_TYPE_RAIN || iopts[IOPT_SENSOR2_TYPE]==SENSOR_TYPE_SOIL) {
		if(hw_rev>=2)	pinMode(PIN_SENSOR2, INPUT_PULLUP); // this seems necessary for OS 3.2
		unsigned char val = digitalReadExt(PIN_SENSOR2);
		status.sensor2 = status.forced_sensor2 || ((val == iopts[IOPT_SENSOR2_OPTION]) ? 0 : 1);
		if(status.sensor2) {
			if(!sensor2_on_timer) {
				// add minimum of 5 seconds on delay
				ulong delay_time = (ulong)iopts[IOPT_SENSOR2_ON_DELAY]*60;
				sensor2_on_timer = sensor_time + (delay_time>5?delay_time:5);
				sensor2_off_timer = 0;
			} else {
				if(sensor_time > sensor2_on_timer) {
					status.sensor2_active = 1;
				}
			}
		} else {
			if(!sensor2_off_timer) {
				ulong delay_time = (ulong)iopts[IOPT_SENSOR2_OFF_DELAY]*60;
				sensor2_off_timer = sensor_time + (delay_time>5?delay_time:5);
				sensor2_on_timer = 0;
			} else {
				if(sensor_time > sensor2_off_timer) {
					status.sensor2_active = 0;
				}
			}
		}
	} else {
		status.sensor2 = 0;
		status.sensor2_active = 0;
		sensor2_on_timer = 0;
		sensor2_off_timer = 0;
	}

#endif
}

/** Return program switch status */
unsigned char OpenSprinkler::detect_programswitch_status(time_os_t curr_time) {
	unsigned char ret = 0;
	if(iopts[IOPT_SENSOR1_TYPE]==SENSOR_TYPE_PSWITCH) {
		static unsigned char sensor1_hist = 0;
		if(hw_rev>=2) pinMode(PIN_SENSOR1, INPUT_PULLUP); // this seems necessary for OS 3.2
		status.sensor1 = (digitalReadExt(PIN_SENSOR1) != iopts[IOPT_SENSOR1_OPTION]); // is switch activated?

		sensor1_hist = (sensor1_hist<<1) | status.sensor1;
		// basic noise filtering: only trigger if sensor matches pattern:
		// i.e. two consecutive lows followed by two consecutive highs
		if((sensor1_hist&0b1111) == 0b0011) {
			ret |= 0x01;
		}
	}
#if defined(ESP8266) || defined(ESP32) || defined(PIN_SENSOR2)
	if(iopts[IOPT_SENSOR2_TYPE]==SENSOR_TYPE_PSWITCH) {
		static unsigned char sensor2_hist = 0;
		if(hw_rev>=2) pinMode(PIN_SENSOR2, INPUT_PULLUP); // this seems necessary for OS 3.2
		status.sensor2 = (digitalReadExt(PIN_SENSOR2) != iopts[IOPT_SENSOR2_OPTION]); // is sensor activated?
		sensor2_hist = (sensor2_hist<<1) | status.sensor2;
		if((sensor2_hist&0b1111) == 0b0011) {
			ret |= 0x02;
		}
	}
#endif
	return ret;
}

void OpenSprinkler::sensor_resetall() {
	sensor1_on_timer = 0;
	sensor1_off_timer = 0;
	sensor1_active_lasttime = 0;
	sensor2_on_timer = 0;
	sensor2_off_timer = 0;
	sensor2_active_lasttime = 0;
	old_status.sensor1 = status.sensor1 = 0;
	old_status.sensor2 = status.sensor2 = 0;
	old_status.sensor1_active = status.sensor1_active = 0;
	old_status.sensor2_active = status.sensor2_active = 0;
	status.forced_sensor1 = 0;
	status.forced_sensor2 = 0;
}

/** Read current sensing value
 * OpenSprinkler 2.3 and above have a 0.2 ohm current sensing resistor.
 * Therefore the conversion from analog reading to milli-amp is:
 * (r/ADCmax)*Vref*1000/0.2 (DC-powered controller)
 * AC-powered controller has a built-in precision rectifier to sense
 * the peak AC current. Therefore the actual current is discounted by 0.707
 * ESP8266: Vref=1.0, ADCmax=1024  => DC 4.88, AC 3.45 (mA/count)
 * ESP32:   Vref=3.3, ADCmax=4096  => DC 4.03, AC 2.85 (mA/count)
 * ESP32-C5: different current sense circuit => DC 12.5, AC 4.0 (mA/count)
 *           Uses multi-sample averaging over one full 50Hz cycle (20ms)
 *           to reduce noise from asynchronous AC waveform sampling.
 */
#if defined(ARDUINO)
static uint16_t s_curr_ema = 0;   // exponential moving average of read_current()
static uint16_t s_curr_last = 0;  // last instantaneous reading

/** Last value of read_current() without a new ADC measurement (the C5 measurement
 *  blocks for 20 ms; status pages and the display use this one). */
uint16_t OpenSprinkler::read_current_cached(bool use_ema) {
	return use_ema ? s_curr_ema : s_curr_last;
}

uint16_t OpenSprinkler::read_current(bool use_ema) {
	uint16_t &ema = s_curr_ema;
	static float scale = -1;
	if(scale < 0) { // assign scale upon first call of this function
		if (hw_type == HW_TYPE_DC) {
			#if defined(ESP8266)
			scale = 4.88;
			#elif defined(ESP32C5)
			scale = 12.5;
			#elif defined(ESP32)
			scale = 4.03;
			#else
			scale = 16.11;
			#endif
		} else if (hw_type == HW_TYPE_AC) {
			#if defined(ESP8266)
			scale = 3.45;
			#elif defined(ESP32C5)
			scale = 4.0;
			#elif defined(ESP32)
			scale = 2.85;
			#else
			scale = 11.39;
			#endif
		} else {
			scale = 0.0;  // for other controllers, current is 0
		}
	}
#if defined(ESP32C5)
	// Average ADC over one full 50Hz cycle (20ms) for stable AC readings.
	// Single samples are too noisy because they hit random points on the sine wave.
	uint32_t sum = 0;
	const int n_samples = 20;
	for(int i = 0; i < n_samples; i++) {
		sum += analogRead(PIN_CURR_SENSE);
		delay(1); // 1ms intervals, yields to RTOS
	}
	uint16_t curr = (uint16_t)(sum * scale / n_samples);
#else
	uint16_t curr = analogRead(PIN_CURR_SENSE)*scale;
#endif
	#if defined(ESP32C5)
	ema = curr / 20 + ema * 19 / 20; // alpha=0.05: slow EMA for ESP32-C5 (multi-sampled input already pre-filtered)
	#else
	ema = curr / 5 + ema * 4 / 5; // alpha=0.2 for exponential moving average
	#endif
	s_curr_last = curr;
	return use_ema ? ema : curr;
}

/** Update baseline current when no stations are running.
 *  Call this periodically from the main loop when program_busy is false.
 *  Uses a slow EMA (alpha=0.05) to get a stable idle current reading.
 */
void OpenSprinkler::update_baseline(uint16_t curr) {
	// curr: instantaneous reading the caller just took (read_current(false))
	if(!baseline_initialized) {
		baseline_ema = curr;
		baseline_initialized = true;
	} else {
		// slow EMA: alpha=0.05 approximated as 1/20
		baseline_ema = (uint16_t)(curr / 20 + baseline_ema * 19 / 20);
	}
	baseline_current = baseline_ema;
}

/** Get valve-only current (total measured minus idle baseline).
 *  Returns 0 if no stations are running or if total < baseline.
 *  Applies an additional display-EMA for smooth UI output.
 */
uint16_t OpenSprinkler::get_valve_current() {
	static uint16_t valve_ema = 0;
	uint16_t total = read_current_cached(true); // EMA of the main-loop current poll
	if(!status.program_busy) {
		valve_ema = 0;
		return 0;
	}
	if(total <= baseline_current) {
		valve_ema = 0;
		return 0;
	}
	uint16_t vcurr = total - baseline_current;
	if(valve_ema == 0) {
		valve_ema = vcurr; // seed on first reading
	} else {
		valve_ema = vcurr / 5 + valve_ema * 4 / 5; // second-stage EMA alpha=0.2
	}
	return valve_ema;
}
#endif

/** Read the number of 8-station expansion boards */
// AVR has capability to detect number of expansion boards
int OpenSprinkler::detect_exp() {
#if defined(ARDUINO)
	#if defined(ESP8266) || defined(ESP32)
	// detect the highest expansion board index
	int n;
	for(n=4;n>=0;n--) {
		if(detect_i2c(EXP_I2CADDR_BASE+n)) break;
	}
	return (n+1)*2;
	#else
	// OpenSprinkler uses voltage divider to detect expansion boards
	// Master controller has a 1.6K pull-up;
	// each expansion board (8 stations) has 2x 4.7K pull-down connected in parallel;
	// so the exact ADC value for n expansion boards is:
	//		ADC = 1024 * 9.4 / (10 + 9.4 * n)
	// Reverse this fomular we have:
	//		n = (1024 * 9.4 / ADC - 9.4) / 1.6
	int n = (int)((1024 * 9.4 / analogRead(PIN_EXP_SENSE) - 9.4) / 1.6 + 0.33);
	return n;
	#endif
#else
	return -1;
#endif
}

/** Convert hex code to ulong integer */
static ulong hex2ulong(unsigned char *code, unsigned char len) {
	char c;
	ulong v = 0;
	for(unsigned char i=0;i<len;i++) {
		c = code[i];
		v <<= 4;
		if(c>='0' && c<='9') {
			v += (c-'0');
		} else if (c>='A' && c<='F') {
			v += 10 + (c-'A');
		} else if (c>='a' && c<='f') {
			v += 10 + (c-'a');
		} else {
			return 0;
		}
	}
	return v;
}

/** Parse RF  station data into code */
bool OpenSprinkler::parse_rfstation_code(RFStationData *data, RFStationCode *code) {
	if(!code) return false;
	code->timing = 0; // temporarily set it to 0
	if(data->version=='H') {
		// this is version G rf code data (25 bytes long including version signature at the beginning)
		code->on = hex2ulong(data->on, sizeof(data->on));
		code->off = hex2ulong(data->off, sizeof(data->off));
		code->timing = hex2ulong(data->timing, sizeof(data->timing));
		code->protocol = hex2ulong(data->protocol, sizeof(data->protocol));
		code->bitlength = hex2ulong(data->bitlength, sizeof(data->bitlength));
	} else {
		// this is classic rf code data (16 bytes long, assuming protocol=1 and bitlength=24)
		RFStationDataClassic *classic = (RFStationDataClassic*)data;
		code->on = hex2ulong(classic->on, sizeof(classic->on));
		code->off = hex2ulong(classic->off, sizeof(classic->off));
		code->timing = hex2ulong(classic->timing, sizeof(classic->timing));
		code->protocol = 1;
		code->bitlength = 24;
	}
	if(!code->timing) return false;
	return true;
}

/** Get station data */
void OpenSprinkler::get_station_data(unsigned char sid, StationData* data) {
	file_read_block(STATIONS_FILENAME, data, (uint32_t)sid*sizeof(StationData), sizeof(StationData));
}

/** Set station data */
/*
void OpenSprinkler::set_station_data(unsigned char sid, StationData* data) {
	file_write_block(STATIONS_FILENAME, data, (uint32_t)sid*sizeof(StationData), sizeof(StationData));
}
*/

/** Get station name */
void OpenSprinkler::get_station_name(unsigned char sid, char tmp[]) {
	tmp[STATION_NAME_SIZE]=0;
	file_read_block(STATIONS_FILENAME, tmp, (uint32_t)sid*sizeof(StationData)+offsetof(StationData, name), STATION_NAME_SIZE);
}

/** Set station name */
void OpenSprinkler::set_station_name(unsigned char sid, char tmp[]) {
	tmp[STATION_NAME_SIZE]=0;
	char n0[STATION_NAME_SIZE+1];
	get_station_name(sid, n0);
	size_t len = strlen(n0);
	if(len!=strlen(tmp) || memcmp(n0, tmp, len)!=0) { // only write if the name has changed
		file_write_block(STATIONS_FILENAME, tmp, (uint32_t)sid*sizeof(StationData)+offsetof(StationData, name), STATION_NAME_SIZE);
	}
}

/** Get station type */
unsigned char OpenSprinkler::get_station_type(unsigned char sid) {
	return file_read_byte(STATIONS_FILENAME, (uint32_t)sid*sizeof(StationData)+offsetof(StationData, type));
}

unsigned char OpenSprinkler::is_sequential_station(unsigned char sid) {
	return attrib_grp[sid] != PARALLEL_GROUP_ID;
}

uint16_t OpenSprinkler::get_flow_pulse_rate_100() {
	return (uint16_t)(((uint16_t)iopts[IOPT_PULSE_RATE_1] << 8) | iopts[IOPT_PULSE_RATE_0]);
}

uint16_t OpenSprinkler::get_flow_pulse_divisor() {
	uint16_t div = (uint16_t)(((uint16_t)iopts[IOPT_FLOW_PULSE_DIV_1] << 8) | iopts[IOPT_FLOW_PULSE_DIV_0]);
	return div ? div : 1;
}

float OpenSprinkler::get_flow_volume_per_pulse() {
	return (float)get_flow_pulse_rate_100() / (100.0f * (float)get_flow_pulse_divisor());
}

uint16_t OpenSprinkler::get_flow_alert_setpoint(unsigned char sid) {
	return attrib_fas[sid];
}

void OpenSprinkler::set_flow_alert_setpoint(unsigned char sid, uint16_t value) {
	attrib_fas[sid] = value;
}

uint16_t OpenSprinkler::get_flow_avg_value(unsigned char sid) {
	return attrib_favg[sid];
}

void OpenSprinkler::set_flow_avg_value(unsigned char sid, uint16_t value) {
	if (value != attrib_favg[sid]) {
		attrib_favg[sid] = value;
		file_write_block(STATIONS3_FILENAME, &value, (uint16_t)sid * sizeof(uint16_t), sizeof(uint16_t));
	}
}

unsigned char OpenSprinkler::is_master_station(unsigned char sid) {
	for (unsigned char mas = 0; mas < NUM_MASTER_ZONES; mas++) {
		if (get_master_id(mas) && (get_master_id(mas) - 1 == sid)) {
			return 1;
		}
	}
	return 0;
}

unsigned char OpenSprinkler::is_running(unsigned char sid) {
	return station_bits[(sid >> 3)] >> (sid & 0x07) & 1;
}

unsigned char OpenSprinkler::get_master_id(unsigned char mas) {
	return masters[mas][MASOPT_SID];
}

int16_t OpenSprinkler::get_on_adj(unsigned char mas) {
	int16_t onadj = water_time_decode_signed(masters[mas][MASOPT_ON_ADJ]);
	return onadj ? onadj : -1; // if on adj is 0, modify it to -1 to stagger with station
}

int16_t OpenSprinkler::get_off_adj(unsigned char mas) {
	int16_t offadj = water_time_decode_signed(masters[mas][MASOPT_OFF_ADJ]);
	return offadj ? offadj : 1; // if off adj is 0, modify it to +1 to stagger with station
}

int16_t OpenSprinkler::get_imin() {
	return iopts[IOPT_I_MIN_THRESHOLD]*10;
}

int16_t OpenSprinkler::get_imax() {
	unsigned char i = iopts[IOPT_I_MAX_LIMIT];
	if(hw_type == HW_TYPE_DC) {
		return (i == 0) ? (DEFAULT_OVERCURRENT_LIMIT+OVERCURRENT_DC_EXTRA) : (i == 255 ? -1 : i*10);
	}
	return (i == 0) ? DEFAULT_OVERCURRENT_LIMIT : (i == 255 ? -1 : i*10);
}

unsigned char OpenSprinkler::bound_to_master(unsigned char sid, unsigned char mas) {
	unsigned char bid = sid >> 3;
	unsigned char s = sid & 0x07;
	unsigned char attributes = 0;

	// Water source switch (MONITOR_SET_MASTER): while master_redirect is set, the
	// stations bound to the redirected master are served by the other master
	// instead (with that master's own on/off adjustments). The redirected master
	// itself then has no bound stations and stays off. Station attributes are
	// never modified; master_redirect == 0 is the unchanged legacy path.
	if (master_redirect == 1) {
		if (mas == MASTER_1) return 0;
		if (mas == MASTER_2) return (attrib_mas[bid] | attrib_mas2[bid]) & (1 << s);
	} else if (master_redirect == 2) {
		if (mas == MASTER_2) return 0;
		if (mas == MASTER_1) return (attrib_mas[bid] | attrib_mas2[bid]) & (1 << s);
	}

	switch (mas) {
		case MASTER_1:
			attributes= attrib_mas[bid];
			break;
		case MASTER_2:
			attributes = attrib_mas2[bid];
			break;
		default:
			break;
	}

	return attributes & (1 << s);
}

unsigned char OpenSprinkler::get_station_gid(unsigned char sid) {
	return attrib_grp[sid];
}

void OpenSprinkler::set_station_gid(unsigned char sid, unsigned char gid) {
	attrib_grp[sid] = gid;
}

/** Save all station attribs to file (backward compatibility) */
void OpenSprinkler::attribs_save() {
	// re-package attribute bits and save
	unsigned char bid, s, sid=0;
	StationAttrib at, at0;
	memset(&at, 0, sizeof(StationAttrib));
	unsigned char ty = STN_TYPE_STANDARD, ty0;
	for(bid=0;bid<MAX_NUM_BOARDS && sid<nstations;bid++) {
		for(s=0;s<8 && sid<nstations;s++,sid++) {
			at.mas = (attrib_mas[bid]>>s) & 1;
			at.igs = (attrib_igs[bid]>>s) & 1;
			at.mas2= (attrib_mas2[bid]>>s)& 1;
			at.igs2= (attrib_igs2[bid]>>s) & 1;
			at.igrd= (attrib_igrd[bid]>>s) & 1;
			at.dis = (attrib_dis[bid]>>s) & 1;
			at.gid = get_station_gid(sid);
			set_station_gid(sid, at.gid);

			// only write if content has changed: this is important for LittleFS as otherwise the overhead is too large
			file_read_block(STATIONS_FILENAME, &at0, (uint32_t)sid*sizeof(StationData)+offsetof(StationData, attrib), sizeof(StationAttrib));
			if(memcmp(&at,&at0,sizeof(StationAttrib))!=0) {
				file_write_block(STATIONS_FILENAME, &at, (uint32_t)sid*sizeof(StationData)+offsetof(StationData, attrib), sizeof(StationAttrib)); // attribte bits are 1 byte long
			}
			if(((attrib_spe[bid] >> s) & 0x01) == 0) {
				// if station special bit is 0, make sure to write type STANDARD
				// only write if content has changed
				file_read_block(STATIONS_FILENAME, &ty0, (uint32_t)sid*sizeof(StationData)+offsetof(StationData, type), 1);
				if(ty!=ty0) {
					file_write_block(STATIONS_FILENAME, &ty, (uint32_t)sid*sizeof(StationData)+offsetof(StationData, type), 1); // attribte bits are 1 byte long
				}
			}
		}
	}
	file_write_block(STATIONS2_FILENAME, attrib_fas, 0, sizeof(attrib_fas));
	file_write_block(STATIONS3_FILENAME, attrib_favg, 0, sizeof(attrib_favg));
}

/** Load all station attribs from file (backward compatibility) */
void OpenSprinkler::attribs_load() {
	// load and re-package attributes
	unsigned char bid, s, sid=0;
	StationAttrib at;
	unsigned char ty;
	memset(attrib_mas, 0, nboards);
	memset(attrib_igs, 0, nboards);
	memset(attrib_mas2, 0, nboards);
	memset(attrib_igs2, 0, nboards);
	memset(attrib_igrd, 0, nboards);
	memset(attrib_dis, 0, nboards);
	memset(attrib_spe, 0, nboards);
	memset(attrib_grp, 0, MAX_NUM_STATIONS);
	memset(attrib_fas, 0, sizeof(attrib_fas));
	memset(attrib_favg, 0, sizeof(attrib_favg));
	file_read_block(STATIONS2_FILENAME, attrib_fas, 0, sizeof(attrib_fas));
	file_read_block(STATIONS3_FILENAME, attrib_favg, 0, sizeof(attrib_favg));

	for(bid=0;bid<MAX_NUM_BOARDS;bid++) {
		for(s=0;s<8;s++,sid++) {
			file_read_block(STATIONS_FILENAME, &at, (uint32_t)sid*sizeof(StationData)+offsetof(StationData, attrib), sizeof(StationAttrib));
			attrib_mas[bid] |= (at.mas<<s);
			attrib_igs[bid] |= (at.igs<<s);
			attrib_mas2[bid]|= (at.mas2<<s);
			attrib_igs2[bid]|= (at.igs2<<s);
			attrib_igrd[bid]|= (at.igrd<<s);
			attrib_dis[bid] |= (at.dis<<s);
			attrib_grp[sid] = at.gid;
			file_read_block(STATIONS_FILENAME, &ty, (uint32_t)sid*sizeof(StationData)+offsetof(StationData, type), 1);
			if(ty!=STN_TYPE_STANDARD) {
				attrib_spe[bid] |= (1<<s);
			}
		}
	}
}

#if EN18031_COMPLIANCE
#if defined(ESP32)
#include <mbedtls/md5.h>
#include <esp_random.h>
#endif
char OpenSprinkler::genpw[GENPW_LENGTH+1] = {0};

/** true if the stored password hash is still the factory default (md5 of 'opendoor') */
bool OpenSprinkler::password_is_default() {
	return file_cmp_block(SOPTS_FILENAME, DEFAULT_PASSWORD, SOPT_PASSWORD*MAX_SOPTS_SIZE)==0;
}

/** Load a pending generated password (plaintext) from flash. Returns true if one exists. */
bool OpenSprinkler::genpw_load() {
	genpw[0] = 0;
	if(!file_exists(GENPW_FILENAME)) return false;
	file_read_block(GENPW_FILENAME, genpw, 0, GENPW_LENGTH);
	genpw[GENPW_LENGTH] = 0;
	for(unsigned char i=0;i<GENPW_LENGTH;i++) {
		if(genpw[i] < '!' || genpw[i] > '~') { genpw[i]=0; break; } // tolerate shorter/garbage files
	}
	return genpw[0]!=0;
}

/** EN 18031-1 ACM: generate a random device password, store its md5 as the
 *  password option and keep the plaintext in GENPW_FILENAME so it can be shown on
 *  the display / AP setup page until the user replaces it (genpw_clear). */
void OpenSprinkler::genpw_generate() {
	// unambiguous alphabet (no 0/O, 1/l/I)
	static const char alphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghjkmnpqrstuvwxyz23456789";
	const uint32_t n = sizeof(alphabet)-1;
	for(unsigned char i=0;i<GENPW_LENGTH;i++) {
		#if defined(ESP32)
		uint32_t r = esp_random();
		#else
		uint32_t r = (uint32_t)rand();
		#endif
		genpw[i] = alphabet[r % n];
	}
	genpw[GENPW_LENGTH] = 0;
	// password option holds md5(plaintext) as 32 lowercase hex chars (same as the UI sends to /sp)
	unsigned char digest[16];
	char hex[33];
	#if defined(ESP32)
	mbedtls_md5((const unsigned char*)genpw, GENPW_LENGTH, digest);
	#else
	memset(digest, 0, sizeof(digest)); // no md5 available: should not happen (EN18031 default off)
	#endif
	for(unsigned char i=0;i<16;i++) {
		static const char hx[] = "0123456789abcdef";
		hex[i*2]   = hx[digest[i]>>4];
		hex[i*2+1] = hx[digest[i]&0x0F];
	}
	hex[32] = 0;
	sopt_save(SOPT_PASSWORD, hex);
	file_write_block(GENPW_FILENAME, genpw, 0, GENPW_LENGTH+1);
	DEBUG_PRINTLN(F("[PW] EN18031: generated new device password"));
}

/** Forget the generated password (user has set an own one or factory reset). */
void OpenSprinkler::genpw_clear() {
	genpw[0] = 0;
	if(file_exists(GENPW_FILENAME)) remove_file(GENPW_FILENAME);
}
#endif

/** verify if a string matches password */
unsigned char OpenSprinkler::password_verify(const char *pw) {
	unsigned char ok = (file_cmp_block(SOPTS_FILENAME, pw, SOPT_PASSWORD*MAX_SOPTS_SIZE)==0) ? 1 : 0;
	if (!ok) {
		char pwtmp[MAX_SOPTS_SIZE + 1];
		sopt_load(SOPT_PASSWORD, pwtmp, MAX_SOPTS_SIZE);
		DEBUG_PRINTF("[PW] verify failed, slot0='%.*s'\n", 32, pwtmp);
	}
	return ok;
}

// ==================
// Schedule Functions
// ==================

/** Index of today's weekday (Monday is 0) */
unsigned char OpenSprinkler::weekday_today() {
	//return ((unsigned char)weekday()+5)%7; // Time::weekday() assumes Sunday is 1
#if defined(ARDUINO)
	ulong wd = now_tz() / 86400L;
	return (wd+3) % 7;	// Jan 1, 1970 is a Thursday
#else
	time_t t = time(NULL);
	struct tm *tm = localtime(&t);
	return (tm->tm_wday+6) % 7;
#endif
}

/** Switch special station */
void OpenSprinkler::switch_special_station(unsigned char sid, unsigned char value, uint16_t dur) {
	// check if this is a special station
	unsigned char bid=sid>>3,s=sid&0x07;
	if(!(os.attrib_spe[bid]&(1<<s))) return; // if this is not a special stations
	unsigned char stype = get_station_type(sid);
	if(stype!=STN_TYPE_STANDARD) {
		// read station data
		StationData *pdata=(StationData*) tmp_buffer;
		get_station_data(sid, pdata);
		switch(stype) {

		case STN_TYPE_RF:
			switch_rfstation((RFStationData *)pdata->sped, value);
			break;

		case STN_TYPE_REMOTE_IP:
			switch_remotestation((RemoteIPStationData *)pdata->sped, value, dur);
			break;

		case STN_TYPE_REMOTE_OTC:
			switch_remotestation((RemoteOTCStationData *)pdata->sped, value, dur);
			break;

		case STN_TYPE_GPIO:
			switch_gpiostation((GPIOStationData *)pdata->sped, value);
			break;

		case STN_TYPE_HTTP:
			switch_httpstation((HTTPStationData *)pdata->sped, value, false);
			break;

		case STN_TYPE_HTTPS:
			switch_httpstation((HTTPStationData *)pdata->sped, value, true);
			break;

		case STN_TYPE_RS485:
			switch_modbusStation((ModbusStationData *)pdata->sped, value);
			break;

		case STN_TYPE_ZIGBEE:
			switch_zigbeestation((ZigbeeStationData *)pdata->sped, value, sid, dur);
			break;

		case STN_TYPE_GARDENA:
			switch_gardena_station_handler(pdata, value, dur);
			break;
	}
	}
}

/** Set station bit
 * This function sets/resets the corresponding station bit variable
 * You have to call apply_all_station_bits next to apply the bits
 * (which results in physical actions of opening/closing valves).
 */
unsigned char OpenSprinkler::set_station_bit(unsigned char sid, unsigned char value, uint16_t dur) {
	if (value) {
		unsigned char bid = sid >> 3;
		unsigned char s = sid & 0x07;
		if (attrib_dis[bid] & (1 << s)) {
			return 0; // Station is disabled/deactivated, do not turn it on!
		}
	}

	unsigned char *data = station_bits+(sid>>3);  // pointer to the station byte
	unsigned char mask = (unsigned char)1<<(sid&0x07); // mask
	#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
	if (sensor_zigbee_station_status_code(sid) == 2) {
		sensor_zigbee_station_clear_error(sid);
	}
	#endif

	if (value) {
		if((*data)&mask) return 0;  // if bit is already set, return no change
		else {
			(*data) = (*data) | mask;
			engage_booster = true; // if bit is changing from 0 to 1, set engage_booster
			curr_alert_sid = sid+1; // record the zone that's turning on (starting from 1)
			switch_special_station(sid, 1, dur); // handle special stations
			return 1;
		}
	} else {
		if(!((*data)&mask)) return 0; // if bit is already reset, return no change
		else {
			(*data) = (*data) & (~mask);
			if(hw_type == HW_TYPE_LATCH) {
				engage_booster = true;  // if LATCH controller, engage booster when bit changes
			}
			switch_special_station(sid, 0); // handle special stations
			return 255;
		}
	}
	return 0;
}

unsigned char OpenSprinkler::get_station_bit(unsigned char sid) {
	unsigned char *data = station_bits+(sid>>3); // pointer to the station byte
	unsigned char mask = (unsigned char)1<<(sid&0x07); // mask
	if ((*data)&mask) return 1;
	else return 0;
}

/** Clear all station bits */
void OpenSprinkler::clear_all_station_bits() {
	unsigned char sid;
	for(sid=0;sid<MAX_NUM_STATIONS;sid++) {
		set_station_bit(sid, 0);
	}
}

/** Switch RF station
 * This function takes a RF code,
 * parses it into signals and timing,
 * and sends it out through RF transmitter.
 */
void OpenSprinkler::switch_rfstation(RFStationData *data, bool turnon) {
	RFStationCode code;
	if(!parse_rfstation_code(data, &code)) return; // return if the timing parameter is 0

	if(PIN_RFTX == 255) return; // ignore RF station if RF pin disabled

	rfswitch.enableTransmit(PIN_RFTX);
	rfswitch.setProtocol(code.protocol);
	rfswitch.setPulseLength(code.timing);
	rfswitch.send(turnon ? code.on : code.off, code.bitlength);
}

/** Switch GPIO station
 * Special data for GPIO Station is three bytes of ascii decimal (not hex)
 * First two bytes are zero padded GPIO pin number.
 * Third byte is either 0 or 1 for active low (GND) or high (+5V) relays
 */
void OpenSprinkler::switch_gpiostation(GPIOStationData *data, bool turnon) {
	unsigned char gpio = (data->pin[0] - '0') * 10 + (data->pin[1] - '0');
	unsigned char activeState = data->active - '0';

	pinMode(gpio, OUTPUT);
	if (turnon)
		digitalWrite(gpio, activeState);
	else
		digitalWrite(gpio, 1-activeState);
}

/** Callback function for switching remote station */
void remote_http_callback(char* buffer) {

	DEBUG_PRINTLN(buffer );

}

namespace {

static constexpr uint16_t HTTP_TIMEOUT_MIN_MS = 100;
static constexpr uint16_t HTTP_TIMEOUT_MAX_MS = 20000;

static uint16_t clamp_http_timeout(uint16_t timeout) {
	if (timeout < HTTP_TIMEOUT_MIN_MS) return HTTP_TIMEOUT_MIN_MS;
	if (timeout > HTTP_TIMEOUT_MAX_MS) return HTTP_TIMEOUT_MAX_MS;
	return timeout;
}

#if defined(ESP32)
static SemaphoreHandle_t s_http_request_mutex = nullptr;
static WiFiClientSecure* s_http_tls_client = nullptr;

static constexpr uint32_t HTTP_DNS_CACHE_TTL_MS = 5UL * 60UL * 1000UL;
// Negative cache: a failed lookup blocks the caller for the full lwIP retry
// sequence (DNS_MAX_RETRIES with growing timer, per configured server: roughly
// 7 s per server, up to ~20 s). Remember the failure briefly so that a dead DNS
// server does not stall every subsequent HTTP request again.
static constexpr uint32_t HTTP_DNS_NEG_CACHE_TTL_MS = 60UL * 1000UL;

struct HttpDnsCacheEntry {
	char host[64];
	IPAddress ip;
	uint32_t expires_at;
	bool valid;
};

static HttpDnsCacheEntry s_http_dns_cache = {{0}, IPAddress(), 0, false};
static HttpDnsCacheEntry s_http_dns_neg_cache = {{0}, IPAddress(), 0, false};

struct AsyncHttpRequestParams {
	char server[64];
	uint16_t port;
	char* request;
	void(*callback)(char*);
	bool usessl;
	uint16_t timeout;
	bool expect_response;
};

static SemaphoreHandle_t get_http_request_mutex() {
	if (!s_http_request_mutex) {
		s_http_request_mutex = xSemaphoreCreateMutex();
	}
	return s_http_request_mutex;
}

static WiFiClientSecure* get_shared_tls_client() {
	if (!s_http_tls_client) {
		s_http_tls_client = new WiFiClientSecure();
		if (s_http_tls_client) {
			s_http_tls_client->setInsecure();
		}
	}
	return s_http_tls_client;
}

static bool resolve_host_with_cache(const char* host, IPAddress& out_ip) {
	if (!host || !host[0]) return false;

	uint32_t now = millis();
	if (s_http_dns_cache.valid &&
		strncmp(s_http_dns_cache.host, host, sizeof(s_http_dns_cache.host)) == 0 &&
		(int32_t)(s_http_dns_cache.expires_at - now) > 0) {
		out_ip = s_http_dns_cache.ip;
		return true;
	}
	if (s_http_dns_neg_cache.valid &&
		strncmp(s_http_dns_neg_cache.host, host, sizeof(s_http_dns_neg_cache.host)) == 0 &&
		(int32_t)(s_http_dns_neg_cache.expires_at - now) > 0) {
		DEBUG_PRINTF("DNS: %s recently failed, skipping lookup\n", host);
		return false;
	}

	os_ensure_ipv4_dns_server();

	// NOTE (ESP32-C5 / IDF 5.4): WiFi.hostByName() may call dns_clear_cache()
	// from a non-TCPIP-core context when interface state changes, which can
	// trigger the lwIP assert "udp_remove ... Required to lock TCPIP core".
	// Resolve directly via lwip_getaddrinfo() to avoid that code path.
	struct addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_family = AF_INET;
	struct addrinfo* res = nullptr;
	int err = lwip_getaddrinfo(host, "0", &hints, &res);
	if (err != ERR_OK || !res || res->ai_family != AF_INET) {
		if (res) {
			lwip_freeaddrinfo(res);
		}
		DEBUG_PRINTF("DNS: lookup failed for %s (err=%d, %lu ms)\n", host, err, (unsigned long)(millis() - now));
		strncpy(s_http_dns_neg_cache.host, host, sizeof(s_http_dns_neg_cache.host) - 1);
		s_http_dns_neg_cache.host[sizeof(s_http_dns_neg_cache.host) - 1] = 0;
		s_http_dns_neg_cache.expires_at = millis() + HTTP_DNS_NEG_CACHE_TTL_MS;
		s_http_dns_neg_cache.valid = true;
		return false;
	}
	s_http_dns_neg_cache.valid = false;
	struct sockaddr_in* ipv4 = (struct sockaddr_in*)res->ai_addr;
	out_ip = IPAddress(ipv4->sin_addr.s_addr);
	lwip_freeaddrinfo(res);

	strncpy(s_http_dns_cache.host, host, sizeof(s_http_dns_cache.host) - 1);
	s_http_dns_cache.host[sizeof(s_http_dns_cache.host) - 1] = 0;
	s_http_dns_cache.ip = out_ip;
	s_http_dns_cache.expires_at = now + HTTP_DNS_CACHE_TTL_MS;
	s_http_dns_cache.valid = true;
	return true;
}

static bool lock_http_request() {
	SemaphoreHandle_t mutex = get_http_request_mutex();
	if (!mutex) return false;
	return xSemaphoreTake(mutex, pdMS_TO_TICKS(250)) == pdTRUE;
}

static void unlock_http_request() {
	if (s_http_request_mutex) xSemaphoreGive(s_http_request_mutex);
}

} // namespace

// lwIP installs RDNSS addresses from IPv6 Router Advertisements into DNS slot 0
// (nd6.c, LWIP_ND6_RDNSS_MAX_DNS_SERVERS=2 in the Arduino libs) and thereby replaces
// the IPv4 server DHCP handed out. Without a routable IPv6 address every lookup then
// runs through the full lwIP retry sequence and fails ("DNS lookup failed" although
// the configured DNS works; seen with radvd/dnsmasq RDNSS on WiFi devices, W5500
// Ethernet drops the multicast RAs). Put the IPv4 DNS from the options back into
// slot 0 and keep the IPv6 entry as backup. Cheap when slot 0 is already IPv4.
void os_ensure_ipv4_dns_server() {
	const ip_addr_t* d0 = dns_getserver(0);
	if (d0 && IP_IS_V4(d0) && !ip_addr_isany(d0)) return;

	IPAddress want(os.iopts + IOPT_DNS_IP1);
	if (!want || want == IPAddress(255, 255, 255, 255)) want = IPAddress(os.iopts + IOPT_GATEWAY_IP1);
	if (!want || want == IPAddress(255, 255, 255, 255)) return;

	// esp_netif_set_dns_info() runs the update in the TCP/IP task context.
	esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
	if (!netif) netif = esp_netif_get_handle_from_ifkey("ETH_DEF");

	esp_netif_dns_info_t info;
	if (d0 && !ip_addr_isany(d0)) {
		memset(&info, 0, sizeof(info));
		memcpy(&info.ip, d0, sizeof(ip_addr_t)); // esp_ip_addr_t mirrors ip_addr_t
		if (netif) esp_netif_set_dns_info(netif, ESP_NETIF_DNS_BACKUP, &info);
		else dns_setserver(1, d0);
	}
	memset(&info, 0, sizeof(info));
	info.ip.type = ESP_IPADDR_TYPE_V4;
	info.ip.u_addr.ip4.addr = (uint32_t)want;
	if (netif) {
		esp_netif_set_dns_info(netif, ESP_NETIF_DNS_MAIN, &info);
	} else {
		ip_addr_t v4;
		want.to_ip_addr_t(&v4);
		dns_setserver(0, &v4);
	}
	DEBUG_PRINTF("DNS: slot 0 was not IPv4 (RDNSS?), restored %s\n", want.toString().c_str());
}

// Name of the task currently holding the shared HTTP request mutex, for the
// main-loop stall dump (loop_guard.cpp). "-" when free, "n/a" before first use.
const char* os_http_mutex_holder_name() {
	if (!s_http_request_mutex) return "n/a";
	TaskHandle_t holder = xSemaphoreGetMutexHolder(s_http_request_mutex);
	return holder ? pcTaskGetName(holder) : "-";
}

namespace {

static void send_http_request_async_task(void* arg) {
	AsyncHttpRequestParams* req = (AsyncHttpRequestParams*)arg;
	if (req) {
		OpenSprinkler::send_http_request(req->server, req->port, req->request, req->callback, req->usessl, req->timeout, req->expect_response);
		if (req->request) free(req->request);
		free(req);
	}
	PSRAM_TASK_SELF_DELETE();
}
#else
struct AsyncHttpRequestParams {
	char server[64];
	uint16_t port;
	char* request;
	void(*callback)(char*);
	bool usessl;
	uint16_t timeout;
	bool expect_response;
};

static AsyncHttpRequestParams* s_http_async_pending = nullptr;
#endif

} // namespace

#if defined(ARDUINO)
bool OpenSprinkler::resolve_host(const char* host, IPAddress& ip) {
	if (!host || !host[0]) return false;
	#if defined(ESP32)
	return resolve_host_with_cache(host, ip);
	#elif defined(ESP8266)
	return WiFi.hostByName(host, ip) == 1;
	#else
	return false;
	#endif
}
#endif

int8_t OpenSprinkler::send_http_request(const char* server, uint16_t port, char* p, void(*callback)(char*), bool usessl, uint16_t timeout, bool expect_response, uint16_t resp_buf_size) {
	uint16_t effective_timeout = clamp_http_timeout(timeout);
	bool shared_client = false;

	if(server == NULL || server[0]==0 || port==0 ) { // sanity checking
		DEBUG_PRINTLN(F("server:port is invalid!"));
		return HTTP_RQT_CONNECT_ERR;
	}
	#if defined(ESP32)
	if (!lock_http_request()) {
		DEBUG_PRINTLN(F("http request busy"));
		return HTTP_RQT_CONNECT_ERR;
	}
	#endif
#if defined(ARDUINO)
	#if defined(ESP8266)
	const size_t ssl_tmp_memory_needed = 11000;
	bool memory_freed_by_ssl = false;
	#else
	const size_t ssl_tmp_memory_needed = 10000;
	#endif

	Client *client = NULL;
	#if defined(ESP8266)
		if(usessl) {
			if (!free_tmp_memory(ssl_tmp_memory_needed)) {
				// Not enough contiguous heap for BearSSL. Keep the freed memory
				// (do NOT restore now — restoring re-inits sensors/MQTT/InfluxDB and
				// can OOM-crash on the already RAM-tight heap) and send over plain HTTP.
				memory_freed_by_ssl = true;
				DEBUG_PRINTF("[SSL] Insufficient heap for TLS (free=%d maxblk=%d) -> HTTP fallback\n", (int)freeMemory(), (int)ESP.getMaxFreeBlockSize());
				usessl = false;
				if (port == 443) port = 80;
				client = new WiFiClient();
			} else {
				memory_freed_by_ssl = true;
				// Pre-allocate 2048-byte RX buffer so BearSSL does not attempt dynamic realloc during TLS handshake while staying within ESP8266 heap limits.
				WiFiClientSecure *_c = new WiFiClientSecure();
				if (!_c) {
					DEBUG_PRINTLN(F("[SSL] WiFiClientSecure alloc failed -> HTTP fallback"));
					usessl = false;
					if (port == 443) port = 80;
					client = new WiFiClient();
				} else {
					_c->setInsecure();
					_c->setBufferSizes(2048, 512);
					client = _c;
				}
			}
		} else {
			client = new WiFiClient();
		}
	#elif defined(ESP32)
		if(usessl) {
			client = get_shared_tls_client();
			shared_client = (client != NULL);
		} else {
			client = new WiFiClient();
		}
	#else
		client = new EthernetClient();
	#endif

	if (!client) {
		DEBUG_PRINTLN(F("client alloc failed"));
		#if defined(ESP32)
		unlock_http_request();
		#endif
		return HTTP_RQT_CONNECT_ERR;
	}
	#define HTTP_CONNECT_NTRIES 1
	unsigned char tries = 0;
	int conn_result = 0;
	(void)conn_result; // Used in DEBUG_PRINT but not in release builds
	#if defined(ESP32)
	client->setTimeout(effective_timeout);
	#endif
	do {
		DEBUG_PRINT(server);
		DEBUG_PRINT(F(":"));
		DEBUG_PRINT(port);
		DEBUG_PRINT(F("("));
		DEBUG_PRINT(tries);
		DEBUG_PRINTLN(F(")"));
		#if defined(ESP32)
		{
			// Resolve through our own (positive + negative) cache. If the name
			// does not resolve, fail right here: letting client->connect(server)
			// retry the lookup would block the caller a second time for the
			// full lwIP DNS timeout sequence.
			IPAddress resolved_ip;
			if (!resolve_host_with_cache(server, resolved_ip)) {
				conn_result = 0;
				tries = HTTP_CONNECT_NTRIES;
				break;
			}
			if (!usessl) {
				conn_result = client->connect(resolved_ip, port);
			} else {
				// Keep hostname for TLS/SNI (lwIP answers the repeated lookup from its
				// own cache). Reused TLS object enables session resumption opportunities.
				conn_result = client->connect(server, port);
			}
		}
		if(conn_result == 1) break;
		#elif defined(ESP8266)
		int res = client->connect(server, port);
		if (res == 1) {
			break;
		} else if (usessl) {
			DEBUG_PRINTLN(F("[SSL] TLS connect failed -> HTTP fallback"));
			client->stop();
			delete client;
			if (memory_freed_by_ssl) {
				restore_tmp_memory(ssl_tmp_memory_needed);
				memory_freed_by_ssl = false;
			}
			usessl = false;
			if (port == 443) port = 80;
			client = new WiFiClient();
			if (client) {
				DEBUG_PRINT(server);
				DEBUG_PRINT(F(":"));
				DEBUG_PRINTLN(port);
				if (client->connect(server, port) == 1) break;
			}
		}
		#else
		if(client->connect(server, port)==1) break;
		#endif
		tries++;
	} while(tries<HTTP_CONNECT_NTRIES);

	if(tries==HTTP_CONNECT_NTRIES) {
		DEBUG_PRINTLN(F("failed."));
		client->stop();
		if (!shared_client) delete client;
		#if defined(ESP8266)
		if (memory_freed_by_ssl) restore_tmp_memory(ssl_tmp_memory_needed);
		#elif defined(ESP32)
		if (usessl) restore_tmp_memory(ssl_tmp_memory_needed);
		#endif
		#if defined(ESP32)
		unlock_http_request();
		#endif
		return HTTP_RQT_CONNECT_ERR;
	}
#else
	EthernetClient *client = NULL;

	if (usessl) {
		client = new EthernetClientSsl();
	} else {
		client = new EthernetClient();
	}

	DEBUG_PRINT(server);
	DEBUG_PRINT(F(":"));
	DEBUG_PRINTLN(port);
	if(!client->connect(server, port)) {
		DEBUG_PRINT(F("failed."));
		client->stop();
		delete client;
		#if defined(ESP32)
		unlock_http_request();
		#endif
		return HTTP_RQT_CONNECT_ERR;
	}

#endif

	uint16_t len = strlen(p);
	if(len > ETHER_BUFFER_SIZE) len = ETHER_BUFFER_SIZE;
	if(client->connected()) {
		client->write((uint8_t *)p, len);
	} else {
		DEBUG_PRINTLN(F("client no longer connected"));
	}

	if (!expect_response) {
		// Command-only request (remote/HTTP/OTC stations): we don't read a
		// response body, but we MUST make sure the request bytes are actually
		// transmitted before closing. On ESP32/lwIP client->stop() closes the
		// socket and can discard still-buffered TX data (or send an RST),
		// which truncates the /cm request so the remote controller never
		// executes it. flush() blocks until the output buffer is drained.
#if defined(ESP8266)
		delay(50);
#endif
		client->flush();
		client->stop();
		if (!shared_client) delete client;
		#if defined(ESP8266)
		if (memory_freed_by_ssl) restore_tmp_memory(ssl_tmp_memory_needed);
		#elif defined(ESP32)
		if (usessl) restore_tmp_memory(ssl_tmp_memory_needed);
		#endif
		#if defined(ESP32)
		unlock_http_request();
		#endif
		return HTTP_RQT_SUCCESS;
	}

#if defined(ESP32) || defined(OSPI)
	// Allow callers (e.g. the Zigbee device-DB lookup, whose JSON for
	// multi-sensor devices such as GIEX GX03 exceeds ETHER_BUFFER_SIZE) to
	// request a larger response buffer. On ESP32 prefer PSRAM so the transient
	// buffer never pressures the tight internal heap.
	size_t resp_cap = (resp_buf_size > ETHER_BUFFER_SIZE) ? (size_t)resp_buf_size : (size_t)ETHER_BUFFER_SIZE;
	char *http_buffer = NULL;
	#if defined(ESP32)
	if (resp_cap > (size_t)ETHER_BUFFER_SIZE) {
		http_buffer = (char *)heap_caps_malloc(resp_cap + 1, MALLOC_CAP_SPIRAM);
	}
	#endif
	if (!http_buffer) http_buffer = (char *)malloc(resp_cap + 1);
	if (!http_buffer) {
		DEBUG_PRINTLN(F("failed to allocate http request buffer"));
		client->stop();
		if (!shared_client) delete client;
		#if defined(ESP8266)
		if (memory_freed_by_ssl) restore_tmp_memory(ssl_tmp_memory_needed);
		#elif defined(ESP32)
		if (usessl) restore_tmp_memory(ssl_tmp_memory_needed);
		#endif
		#if defined(ESP32)
		unlock_http_request();
		#endif
		return HTTP_RQT_CONNECT_ERR;
	}
	memset(http_buffer, 0, resp_cap + 1);
#else
	size_t resp_cap = ETHER_BUFFER_SIZE;
	char *http_buffer = ether_buffer;
	memset(http_buffer, 0, ETHER_BUFFER_SIZE);
#endif

	uint32_t stoptime = millis()+effective_timeout;

	int pos = 0;
#if defined(ARDUINO)
	// with ESP8266 core 3.0.2, client->connected() is not always true even if there is more data
	// so this loop is going to take longer than it should be
	// todo: can consider using HTTPClient for ESP8266
	while(true) {
		int nbytes = client->available();
		if(nbytes>0) {
			if(pos+nbytes>(int)resp_cap) nbytes=(int)resp_cap-pos; // cannot read more than buffer size
			client->read((uint8_t*)http_buffer+pos, nbytes);
			pos+=nbytes;
		} else {
			// Yield while waiting for data: allows higher-priority FreeRTOS tasks (WiFi/TCP)
			// to run and prevents starving the task watchdog on single-core ESP32 devices.
			delay(1);
		}
		if(millis()>stoptime) {
			DEBUG_PRINTLN(F("host timeout occured"));
			//return HTTP_RQT_TIMEOUT; // instead of returning with timeout, we'll work with data received so far
			break;
		}
		if(!client->connected() && !client->available()) {
			// The peer may have sent FIN (connected()==false) while the TCP
			// stack still holds buffered bytes that available() has not yet
			// surfaced.  Breaking immediately truncates large responses and
			// yields malformed JSON (ArduinoJson "IncompleteInput").  Give the
			// stack a brief grace to drain before giving up.
			bool more_data = false;
			for(int g=0; g<25; g++) {
				delay(2);
				if(client->available()) { more_data = true; break; }
			}
			if(!more_data) break;
		}
	}
#else
	len = client->read((uint8_t *)http_buffer+pos, resp_cap);
	pos += len;

#endif
	http_buffer[pos]=0; // properly end buffer with 0
	client->stop();
	if (!shared_client) delete client;
	#if defined(ESP8266)
	if (memory_freed_by_ssl) restore_tmp_memory(ssl_tmp_memory_needed);
	#elif defined(ESP32)
	if (usessl) restore_tmp_memory(ssl_tmp_memory_needed);
	#endif
	if(strlen(http_buffer)==0) {
#if defined(ESP32) || defined(OSPI)
		free(http_buffer);
#endif
		#if defined(ESP32)
		unlock_http_request();
		#endif
		return HTTP_RQT_EMPTY_RETURN;
	}
	if(callback) callback(http_buffer);
#if defined(ESP32) || defined(OSPI)
	free(http_buffer);
#endif
	#if defined(ESP32)
	unlock_http_request();
	#endif
	return HTTP_RQT_SUCCESS;
}

int8_t OpenSprinkler::send_http_request_async(const char* server, uint16_t port, const char* p, void(*callback)(char*), bool usessl, uint16_t timeout, bool expect_response) {
	if(server == NULL || server[0]==0 || port==0 || p == NULL) {
		DEBUG_PRINTLN(F("server:port is invalid for async request"));
		return HTTP_RQT_CONNECT_ERR;
	}

	uint16_t effective_timeout = clamp_http_timeout(timeout);

	#if defined(ESP32)
	AsyncHttpRequestParams* req = (AsyncHttpRequestParams*)calloc(1, sizeof(AsyncHttpRequestParams));
	if (!req) return HTTP_RQT_CONNECT_ERR;

	size_t req_len = strlen(p);
	req->request = (char*)malloc(req_len + 1);
	if (!req->request) {
		free(req);
		return HTTP_RQT_CONNECT_ERR;
	}

	strncpy(req->server, server, sizeof(req->server) - 1);
	req->port = port;
	memcpy(req->request, p, req_len + 1);
	req->callback = callback;
	req->usessl = usessl;
	req->timeout = effective_timeout;
	req->expect_response = expect_response;

	BaseType_t task_ok = PSRAM_TASK_CREATE(send_http_request_async_task, "http_async", 8192, req, 1, NULL);
	if (task_ok != pdPASS) {
		free(req->request);
		free(req);
		return HTTP_RQT_CONNECT_ERR;
	}
	return HTTP_RQT_SUCCESS;
	#else
	if (s_http_async_pending) {
		DEBUG_PRINTLN(F("async http queue busy"));
		return HTTP_RQT_CONNECT_ERR;
	}

	AsyncHttpRequestParams* req = (AsyncHttpRequestParams*)calloc(1, sizeof(AsyncHttpRequestParams));
	if (!req) return HTTP_RQT_CONNECT_ERR;

	size_t req_len = strlen(p);
	req->request = (char*)malloc(req_len + 1);
	if (!req->request) {
		free(req);
		return HTTP_RQT_CONNECT_ERR;
	}

	strncpy(req->server, server, sizeof(req->server) - 1);
	req->port = port;
	memcpy(req->request, p, req_len + 1);
	req->callback = callback;
	req->usessl = usessl;
	req->timeout = effective_timeout;
	req->expect_response = expect_response;

	s_http_async_pending = req;
	return HTTP_RQT_SUCCESS;
	#endif
}

void OpenSprinkler::process_async_http_requests() {
	#if defined(ESP32)
	return;
	#else
	if (!s_http_async_pending) return;

	AsyncHttpRequestParams* req = s_http_async_pending;
	s_http_async_pending = nullptr;

	send_http_request(req->server, req->port, req->request, req->callback, req->usessl, req->timeout, req->expect_response);
	if (req->request) free(req->request);
	free(req);
	#endif
}

int8_t OpenSprinkler::send_http_request(uint32_t ip4, uint16_t port, char* p, void(*callback)(char*), bool usessl, uint16_t timeout, bool expect_response) {
	char server[20];
	unsigned char ip[4];
	ip[0] = ip4>>24;
	ip[1] = (ip4>>16)&0xff;
	ip[2] = (ip4>>8)&0xff;
	ip[3] = ip4&0xff;
	snprintf(server, 20, "%d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
	return send_http_request(server, port, p, callback, usessl, timeout, expect_response);
}

int8_t OpenSprinkler::send_http_request(char* server_with_port, char* p, void(*callback)(char*), bool usessl, uint16_t timeout, bool expect_response) {
	char * server = strtok(server_with_port, ":");
	char * port = strtok(NULL, ":");
	return send_http_request(server, (port==NULL)?80:atoi(port), p, callback, usessl, timeout, expect_response);
}

/** Switch remote IP station
 * This function takes a remote station code,
 * parses it into remote IP, port, station index,
 * and makes a HTTP GET request.
 * The remote controller is assumed to have the same
 * password as the main controller
 */
void OpenSprinkler::switch_remotestation(RemoteIPStationData *data, bool turnon, uint16_t dur) {
	RemoteIPStationData copy;
	memcpy((char*)&copy, (char*)data, sizeof(RemoteIPStationData));

	uint32_t ip4 = hex2ulong(copy.ip, sizeof(copy.ip));
	uint16_t port = (uint16_t)hex2ulong(copy.port, sizeof(copy.port));

	unsigned char ip[4];
	ip[0] = ip4>>24;
	ip[1] = (ip4>>16)&0xff;
	ip[2] = (ip4>>8)&0xff;
	ip[3] = ip4&0xff;

	char *p = tmp_buffer;
    BufferFiller bf = BufferFiller(p, TMP_BUFFER_SIZE_L);
	// if turning on the zone and duration is defined, give duration as the timer value
	// otherwise:
	//   if autorefresh is defined, we give a fixed duration each time, and auto refresh will renew it periodically
	//   if no auto refresh, we will give the maximum allowed duration, and station will be turned off when off command is sent
	uint16_t timer = 0;
	if(turnon) {
		if(dur>0) {
			timer = dur;
		} else {
			timer = iopts[IOPT_SPE_AUTO_REFRESH]?4*MAX_NUM_STATIONS:64800;
		}
	}
	bf.emit_p(PSTR("GET /cm?pw=$O&sid=$D&en=$D&t=$D"),
						SOPT_PASSWORD,
						(int)hex2ulong(copy.sid, sizeof(copy.sid)),
						turnon, timer);
	bf.emit_p(PSTR(" HTTP/1.0\r\nHOST: $D.$D.$D.$D\r\n"),
						ip[0],ip[1],ip[2],ip[3]);

	bf.emit_p(PSTR("User-Agent: $S\r\n\r\n"), user_agent_string);

	char server[20];
	snprintf(server, 20, "%d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
	// Command-only request: don't wait for full response body.
	send_http_request_async(server, port, p, NULL, false, 12000, false);
}

/** Switch remote OTC station
 * This function takes a remote station code,
 * parses it into OTC token and station index,
 * and makes a HTTPS GET request.
 * The remote controller is assumed to have the same
 * password as the main controller
 */
void OpenSprinkler::switch_remotestation(RemoteOTCStationData *data, bool turnon, uint16_t dur) {
	RemoteOTCStationData copy;
	memcpy((char*)&copy, (char*)data, sizeof(RemoteOTCStationData));
	copy.token[sizeof(copy.token)-1] = 0; // ensure the string ends properly
	char *p = tmp_buffer;
	BufferFiller bf = BufferFiller(p, TMP_BUFFER_SIZE_L);
	// if turning on the zone and duration is defined, give duration as the timer value
	// otherwise:
	//   if autorefresh is defined, we give a fixed duration each time, and auto refresh will renew it periodically
	//   if no auto refresh, we will give the maximum allowed duration, and station will be turned off when off command is sent
	uint16_t timer = 0;
	if(turnon) {
		if(dur>0) {
			timer = dur;
		} else {
			timer = iopts[IOPT_SPE_AUTO_REFRESH]?4*MAX_NUM_STATIONS:64800;
		}
	}
	bf.emit_p(PSTR("GET /forward/v1/$S/cm?pw=$O&sid=$D&en=$D&t=$D"),
						copy.token,
						SOPT_PASSWORD,
						(int)hex2ulong(copy.sid, sizeof(copy.sid)),
						turnon, timer);
	bf.emit_p(PSTR(" HTTP/1.0\r\nHOST: $S\r\nConnection:close\r\n"), DEFAULT_OTC_SERVER_APP);

	bf.emit_p(PSTR("User-Agent: $S\r\n\r\n"), user_agent_string);

	// Command-only request: don't wait for full TLS response body.
	send_http_request_async(DEFAULT_OTC_SERVER_APP, DEFAULT_OTC_PORT_APP, p, NULL, true, 12000, false);
}

/** Switch http(s) station
 * This function takes an http(s) station code,
 * parses it into a server name and two HTTP GET requests.
 */
void OpenSprinkler::switch_httpstation(HTTPStationData *data, bool turnon, bool usessl) {

	HTTPStationData copy;
	// make a copy of the HTTP station data and work with it
	memcpy((char*)&copy, (char*)data, sizeof(HTTPStationData));
	char * server = strtok((char *)copy.data, ",");
	char * port = strtok(NULL, ",");
	char * on_cmd = strtok(NULL, ",");
	char * off_cmd = strtok(NULL, ",");
	char * cmd = turnon ? on_cmd : off_cmd;

	char *p = tmp_buffer;
	BufferFiller bf = BufferFiller(p, TMP_BUFFER_SIZE_L);

	if(cmd==NULL || server==NULL) return; // proceed only if cmd and server are valid

	bf.emit_p(PSTR("GET /$S HTTP/1.0\r\nHOST: $S\r\n"), cmd, server);
	bf.emit_p(PSTR("User-Agent: $S\r\n\r\n"), user_agent_string);

	// Command-only request: don't wait for full response body.
	send_http_request_async(server, atoi(port), p, NULL, usessl, 12000, false);
}

/** Prepare factory reset */
void OpenSprinkler::pre_factory_reset() {
	// for ESP8266: wipe out flash
	#if defined(ESP8266) || defined(ESP32)
	lcd_print_line_clear_pgm(PSTR("Wiping flash.."), 0);
	lcd_print_line_clear_pgm(PSTR("Please Wait..."), 1);
	LittleFS.format();
	file_cache_invalidate();

	// After format the filesystem is empty.  Explicitly write DISABLED
	// so the IEEE 802.15.4 mode is deterministic even without a reboot.
	#if defined(ESP32C5)
	ieee802154_save_mode(IEEE802154Mode::IEEE_DISABLED);
	DEBUG_PRINTLN(F("[FACTORY_RESET] IEEE 802.15.4 mode reset to DISABLED"));
	#endif

	#if defined(ESP32)
	// Erase Zigbee and Matter partitions so radio state is fully clean after reset.
	// Partition names from os4_matter.csv / os4.csv:
	//   zb_storage  (data, fat)  — Zigbee ZBOSS NVRAM
	//   zb_fct      (data, fat)  — Zigbee factory data
	//   matter_kvs  (data, nvs)  — Matter key-value store (commissioning, fabrics)
	// matter_fct is readonly and must NOT be erased.
	static const struct { const char *name; esp_partition_type_t type; esp_partition_subtype_t subtype; } partitions_to_erase[] = {
		{ "zb_storage", ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT },
		{ "zb_fct",     ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT },
		{ "matter_kvs", ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS },
	};
	for (const auto &p : partitions_to_erase) {
		const esp_partition_t *part = esp_partition_find_first(p.type, p.subtype, p.name);
		if (part) {
			esp_err_t err = esp_partition_erase_range(part, 0, part->size);
			DEBUG_PRINTF("[FACTORY_RESET] Erased partition '%s' (%u bytes): %s\n",
						 p.name, part->size, (err == ESP_OK) ? "OK" : esp_err_to_name(err));
		} else {
			DEBUG_PRINTF("[FACTORY_RESET] Partition '%s' not found (skipped)\n", p.name);
		}
	}
	#endif

	#else
	// remove 'done' file as an indicator for reset
	// todo os2.3 and ospi: delete log files and/or wipe SD card
	remove_file(DONE_FILENAME);
	#endif
}

/** Factory reset */
void OpenSprinkler::factory_reset() {
#if defined(ARDUINO)
	lcd_print_line_clear_pgm(PSTR("Factory reset"), 0);
	lcd_print_line_clear_pgm(PSTR("Please Wait..."), 1);
#endif
	DEBUG_PRINTLN(F("factory reset..."));

	// 1. reset integer options (by saving default values)
	iopts_save();
	// reset string options by first wiping the file clean then write default values
	memset(tmp_buffer, 0, MAX_SOPTS_SIZE);
	for(int i=0; i<NUM_SOPTS; i++) {
		file_write_block(SOPTS_FILENAME, tmp_buffer, (ulong)MAX_SOPTS_SIZE*i, MAX_SOPTS_SIZE);
	}
	for(int i=0; i<NUM_SOPTS; i++) {
		sopt_save(i, sopts[i]);
	}
	DEBUG_PRINTF("[CFG] factory_reset wrote password slot default='%.*s'\n", 16, sopts[SOPT_PASSWORD]);
#if EN18031_COMPLIANCE
	genpw_clear(); // a new password is generated when AP (setup) mode starts
#endif
#if defined(OS_ACCESS_KEYS)
	ak_clear_all(); // keys of the previous owner must not survive a reset to the default password
#endif

	zigbee_logical_clear_all();
	remove_file(ZIGBEE_LOGICAL_FILENAME);

	// 2. write default station data
	StationData *pdata=(StationData*)tmp_buffer;
	pdata->name[0]='S';
	pdata->name[3]=0;
	pdata->name[4]=0;
	StationAttrib at;
	memset(&at, 0, sizeof(StationAttrib));
	at.mas=1;
	pdata->attrib=at; // mas:1
	pdata->type=STN_TYPE_STANDARD;
	pdata->sped[0]='0';
	pdata->sped[1]=0;
	for(int i=0; i<MAX_NUM_STATIONS; i++) {
		int sid=i+1;
		if(i<99) {
			pdata->name[1]='0'+(sid/10); // default station name
			pdata->name[2]='0'+(sid%10);
		} else {
			pdata->name[1]='0'+(sid/100);
			pdata->name[2]='0'+((sid%100)/10);
			pdata->name[3]='0'+(sid%10);
		}
		file_write_block(STATIONS_FILENAME, pdata, sizeof(StationData)*i, sizeof(StationData));
	}

	attribs_load(); // load and repackage attrib bits (for backward compatibility)

	// 3. write non-volatile controller status
	nvdata.reboot_cause = REBOOT_CAUSE_RESET;
	nvdata_save();
	last_reboot_cause = nvdata.reboot_cause;

	// 4. write program data: just need to write a program counter: 0
	file_write_byte(PROG_FILENAME, 0, 0);

	// 5. write 'done' file
	file_write_byte(DONE_FILENAME, 0, 1);
}

/** Parse OTC configuration */
#if defined(USE_OTF)
void OpenSprinkler::parse_otc_config() {
	ArduinoJson::JsonDocument doc; // make sure this has the same scope as server and token
	const char *server = NULL;
	const char *token = NULL;
	int port = DEFAULT_OTC_PORT_DEV;
	int en = 0;
	char saved_config[MAX_SOPTS_SIZE + 1];
	char config[MAX_SOPTS_SIZE + 1];
	char json[MAX_SOPTS_SIZE + 3];

	sopt_load(SOPT_OTC_OPTS, saved_config);
	strcpy(config, saved_config);
	if (!normalize_json_object_fragment(config, sizeof(config))) {
		config[0] = 0;
	}
	if (strcmp(saved_config, config) != 0) {
		sopt_save(SOPT_OTC_OPTS, config);
	}
	if (config[0] != 0) {
		// Parse both legacy fragment storage ("en":1) and full-object storage ({"en":1}).
		size_t len = strlen(config);
		memmove(json + 1, config, len + 1);
		json[0] = '{';
		json[len + 1] = '}';
		json[len + 2] = 0;

		ArduinoJson::DeserializationError error = ArduinoJson::deserializeJson(doc, json);

		// Test the parsing otherwise parse
		if (error) {
				DEBUG_PRINT(F("otf: deserializeJson() failed: "));
				DEBUG_PRINTLN(error.c_str());
		} else {
				en = doc["en"];
				token = doc["token"];
				server = doc["server"];
				port = doc["port"] | DEFAULT_OTC_PORT_DEV;
		}
	}
	// A config without "port"/"server" (e.g. only {"en":1,"token":"..."}) used to yield
	// port 0 and an empty server, so the device never reached the OTC relay.
	if (port <= 0 || port > 65535) port = DEFAULT_OTC_PORT_DEV;
	if (!server || !server[0]) server = DEFAULT_OTC_SERVER_DEV;

	otc.en = en;
	otc.token = token ? String(token) : "";
	otc.server = String(server);
	otc.port = port;
}
#endif

/** Setup function for options */
void OpenSprinkler::options_setup() {

	DEBUG_PRINTLN(F("OpenSprinkler options setup"));
	// Check reset conditions:
	if (file_read_byte(IOPTS_FILENAME, IOPT_FW_VERSION)!=OS_FW_VERSION ||  // fw major version has changed
			!file_exists(DONE_FILENAME)) {  // done file doesn't exist

		
		factory_reset();

	} else	{
		iopts_load();
		// Always sync version constants from compiled-in values so that a
		// firmware update is immediately reflected in /jo even if iopts.dat
		// was written by an older build (fwv match skips factory_reset above).
		iopts[IOPT_FW_VERSION] = OS_FW_VERSION;
		iopts[IOPT_FW_MINOR]   = OS_FW_MINOR;
		nvdata_load();

		last_reboot_cause = nvdata.reboot_cause;
		if (last_reboot_cause == REBOOT_CAUSE_POWERON) {
			// Nothing recorded before the restart: ask the SoC what really happened.
			#if defined(ESP8266)
			const rst_info* ri = ESP.getResetInfoPtr();
			if (ri) {
				switch (ri->reason) {
					case REASON_EXCEPTION_RST: last_reboot_cause = REBOOT_CAUSE_CRASH; break;
					case REASON_WDT_RST:
					case REASON_SOFT_WDT_RST:  last_reboot_cause = REBOOT_CAUSE_WATCHDOG; break;
					case REASON_SOFT_RESTART:  last_reboot_cause = REBOOT_CAUSE_SOFTWARE; break;
					default: break; // power on / external reset stay POWERON
				}
			}
			#elif defined(ESP32)
			switch (esp_reset_reason()) {
				case ESP_RST_PANIC:    last_reboot_cause = REBOOT_CAUSE_CRASH; break;
				case ESP_RST_INT_WDT:
				case ESP_RST_TASK_WDT:
				case ESP_RST_WDT:      last_reboot_cause = REBOOT_CAUSE_WATCHDOG; break;
				case ESP_RST_BROWNOUT: last_reboot_cause = REBOOT_CAUSE_BROWNOUT; break;
				case ESP_RST_SW:       last_reboot_cause = REBOOT_CAUSE_SOFTWARE; break;
				default: break;
			}
			#endif
		}
		nvdata.reboot_cause = REBOOT_CAUSE_POWERON;
		nvdata_save();
		#if defined(ESP8266) || defined(ESP32)
		wifi_ssid = sopt_load(SOPT_STA_SSID);
		wifi_pass = sopt_load(SOPT_STA_PASS);
		#if EN18031_COMPLIANCE
		genpw_load();
		#endif
		sopt_load(SOPT_STA_BSSID_CHL, tmp_buffer);
		if(tmp_buffer[0]!=0) {
			char *mac = strchr(tmp_buffer, '@');
			if(mac!=NULL && isValidMAC(tmp_buffer)) { // check if bssid is valid MAC
				*mac=0; // terminate MAC string
				int chl = atoi(mac+1);
				if(chl>=0 && chl<=255) {
					str2mac(tmp_buffer, wifi_bssid);
					wifi_channel = chl;
				}
			}
		}
		#endif
		#if defined(USE_OTF)
		parse_otc_config();
		#endif

		attribs_load();
		if (!zigbee_logical_load()) {
			DEBUG_PRINTLN(F("[ZIGBEE] WARN: Failed to load persisted logical device registry"));
		}
	}

#if defined(ARDUINO)	// handle AVR buttons
		#if defined(ESP8266) || defined(ESP32)
		auto bootmenu_enter_test_mode = [&]() {
			lcd_print_line_clear_pgm(PSTR("===Test Mode==="), 0);
			lcd_print_line_clear_pgm(PSTR("  B3:proceed"), 1);
			unsigned char b;
			do {
				b = button_read(BUTTON_WAIT_NONE);
			} while(!((b&BUTTON_MASK)==BUTTON_3 && (b&BUTTON_FLAG_DOWN)));

			//iopts[IOPT_WIFI_MODE] = WIFI_MODE_STA;
			wifi_testmode = 1;
			#if defined(TESTMODE_SSID)
			wifi_ssid = TESTMODE_SSID;
			wifi_pass = TESTMODE_PASS;
			#else
			wifi_ssid = "ostest";
			wifi_pass = "opendoor";
			#endif
		};

		auto bootmenu_enter_setup_options = [&]() {
			lcd_print_line_clear_pgm(PSTR("==Set Options=="), 0);
			delay(DISPLAY_MSG_MS);
			lcd_print_line_clear_pgm(PSTR("B1/B2:+/-, B3:->"), 0);
			lcd_print_line_clear_pgm(PSTR("Hold B3 to save"), 1);

			unsigned char setup_button;
			do {
				setup_button = button_read(BUTTON_WAIT_HOLD);
			} while (!(setup_button & BUTTON_FLAG_DOWN));

			lcd.clear();
			ui_set_options(0);
			if (iopts[IOPT_RESET]) {
				pre_factory_reset();
				reboot_dev(REBOOT_CAUSE_RESET);
			}
		};
		#endif

		#if defined(ESP32C5)
		auto bootmenu_select_firmware_type = [&]() -> int {
			IEEE802154BootVariant selection = ieee802154_get_boot_variant();
			bool has_selection = false;
			// return codes: 0=cancel/timeout, 1=applied+reboot, 2=next menu item

			// Ignore the startup button that entered this menu item.
			// Otherwise a still-held B1 is interpreted as a real selection.
			ulong release_wait_start = millis();
			while (millis() - release_wait_start < 1500) {
				unsigned char held = button_read(BUTTON_WAIT_NONE);
				if ((held & BUTTON_MASK) == BUTTON_NONE) break;
				delay(10);
			}

			auto render = [&](bool selected, IEEE802154BootVariant v) {
				lcd_print_line_clear_pgm(PSTR("FW Select B3:OK"), 0);
				if (!selected) {
					lcd_print_line_clear_pgm(PSTR("B1:ZB  B2:MAT"), 1);
					return;
				}
				if (v == IEEE802154BootVariant::ZIGBEE) {
					lcd_print_line_clear_pgm(PSTR("B1:ZB* B2:MAT"), 1);
				} else {
					lcd_print_line_clear_pgm(PSTR("B1:ZB  B2:MAT*"), 1);
				}
			};

			render(has_selection, selection);
			ulong start = millis();
			while (millis() - start < 10000) {
				unsigned char btn = button_read(BUTTON_WAIT_NONE);
				if (!(btn & BUTTON_FLAG_DOWN)) {
					delay(10);
					continue;
				}

				switch (btn & BUTTON_MASK) {
					case BUTTON_1:
						selection = IEEE802154BootVariant::ZIGBEE;
						has_selection = true;
						render(has_selection, selection);
						break;
					case BUTTON_2:
						selection = IEEE802154BootVariant::MATTER;
						has_selection = true;
						render(has_selection, selection);
						break;
					case BUTTON_3: {
						if (!has_selection) {
							return 2;
						}
						IEEE802154Mode mode =
							(selection == IEEE802154BootVariant::ZIGBEE)
								? IEEE802154Mode::IEEE_ZIGBEE_GATEWAY
								: IEEE802154Mode::IEEE_MATTER;

						if (!ieee802154_select_otf_boot_variant(selection) ||
							!ieee802154_save_config(mode, selection)) {
							lcd_print_line_clear_pgm(PSTR("Switch failed"), 0);
							lcd_print_line_clear_pgm(PSTR("No changes"), 1);
							delay(1200);
							return 0;
						}

						lcd_print_line_clear_pgm(PSTR("Switch saved"), 0);
						lcd_print_line_clear_pgm(PSTR("Rebooting..."), 1);
						delay(600);
						reboot_dev(REBOOT_CAUSE_BUTTON);
						return 1;
					}
					default:
						break;
				}
			}

			return 2;
		};
		#endif

	unsigned char button = button_read(BUTTON_WAIT_NONE);

	switch(button & BUTTON_MASK) {

	case BUTTON_1:
	{
		#if defined(ESP32C5)
		// ESP32-C5 boot menu extension: first item is firmware type selection.
		// If nothing is selected, continue to the standard factory-reset menu.
		int fw_menu_result = bootmenu_select_firmware_type();
		if (fw_menu_result == 1) {
			return;
		}
		if (fw_menu_result == 2) {
			ui_set_options(IOPT_RESET);
			if (iopts[IOPT_RESET]) {
				pre_factory_reset();
				reboot_dev(REBOOT_CAUSE_RESET);
			}
		}
		break;
		#else
		// if BUTTON_1 is pressed during startup, go to 'reset all options'
		ui_set_options(IOPT_RESET);
		if (iopts[IOPT_RESET]) {
			pre_factory_reset();
			reboot_dev(REBOOT_CAUSE_RESET);
		}
		break;
		#endif
	}

	case BUTTON_2:
	#if defined(ESP8266) || defined(ESP32)
		// if BUTTON_2 is pressed during startup, go to Test OS mode
		// only available for OS 3.0
		bootmenu_enter_test_mode();
		button = 0;
	#endif

		break;

	case BUTTON_3:
		// if BUTTON_3 is pressed during startup, enter Setup option mode
		bootmenu_enter_setup_options();
		break;
	}

	// turn on LCD backlight and contrast
	lcd_set_brightness();
	lcd_set_contrast();

	if (!button) {
		// flash screen
		#if defined(ESP32)
		lcd_print_line_clear_pgm(PSTR("OpenSprinklerPro"),0);
		#else
		lcd_print_line_clear_pgm(PSTR(" OpenSprinkler"),0);
		#endif
		lcd.setCursor((hw_type==HW_TYPE_LATCH)?2:4, 1);
		lcd_print_pgm(PSTR("v"));
		unsigned char hwv = iopts[IOPT_HW_VERSION];
		lcd.print((char)('0'+(hwv/10)));
		lcd.print('.');
		#if defined(ESP8266)
		lcd.print(hw_rev);
		#else
		lcd.print((char)('0'+(hwv%10)));
		#endif
		switch(hw_type) {
		case HW_TYPE_DC:
			lcd_print_pgm(PSTR(" DC"));
			break;
		case HW_TYPE_LATCH:
			lcd_print_pgm(PSTR(" LATCH"));
			break;
		default:
			lcd_print_pgm(PSTR(" AC"));
		}
		delay(1500);
		#if defined(ARDUINO)
		lcd.setCursor(2, 1);
		lcd_print_pgm(PSTR("FW "));
		lcd.print((char)('0'+(OS_FW_VERSION/100)));
		lcd.print('.');
		lcd.print((char)('0'+((OS_FW_VERSION/10)%10)));
		lcd.print('.');
		lcd.print((char)('0'+(OS_FW_VERSION%10)));
		lcd.print('(');
		lcd.print(OS_FW_MINOR);
		lcd.print(')');
		delay(1000);
		#if defined(ENABLE_MATTER)
		lcd_print_line_clear_pgm(PSTR("    [Matter]"), 1);
		delay(1000);
		#elif defined(OS_ENABLE_ZIGBEE)
		lcd_print_line_clear_pgm(PSTR("    [ZigBee]"), 1);
		delay(1000);
		#endif
		#endif
	}
#endif
}

/** Load non-volatile controller status data from file */
void OpenSprinkler::nvdata_load() {
	file_read_block(NVCON_FILENAME, &nvdata, 0, sizeof(NVConData));
	old_status = status;
}

/** Save non-volatile controller status data */
void OpenSprinkler::nvdata_save() {
	file_write_block(NVCON_FILENAME, &nvdata, 0, sizeof(NVConData));
}

/** Load monthly water usage data from file */
void OpenSprinkler::mwdata_load() {
	memset(&mwdata, 0, sizeof(MonthlyWaterData));
	file_read_block(MWATER_FILENAME, &mwdata, 0, sizeof(MonthlyWaterData));
	if(mwdata.nrecords > MONTHLY_WATER_NMONTHS) {
		// invalid data, reset
		memset(&mwdata, 0, sizeof(MonthlyWaterData));
		return;
	}
	// Scrub records with implausible year (pre-2020 = NTP not yet synced at time of write)
	const uint16_t MIN_VALID_YM = (uint16_t)(2020U * 12U);
	uint8_t valid = 0;
	for(uint8_t i = 0; i < mwdata.nrecords; i++) {
		if(mwdata.records[i].ym >= MIN_VALID_YM) {
			mwdata.records[valid++] = mwdata.records[i];
		}
	}
	if(valid != mwdata.nrecords) {
		mwdata.nrecords = valid;
		mwdata_save();
	}
	// Also reset a bogus curr_ym (e.g. Jan 1970 from pre-NTP first boot)
	if(mwdata.curr_ym != 0 && mwdata.curr_ym < MIN_VALID_YM) {
		mwdata.curr_ym = 0;
		mwdata_save();
	}
}

/** Save monthly water usage data to file */
void OpenSprinkler::mwdata_save() {
	file_write_block(MWATER_FILENAME, &mwdata, 0, sizeof(MonthlyWaterData));
}

/** Add flow pulses to current month's count */
void OpenSprinkler::mwdata_add_flow(uint32_t pulses) {
	if(pulses == 0) return;
	mwdata.curr_flow += pulses;
	// save periodically (every flow event) to survive reboots
	mwdata_save();
}

/** Check if the month changed; if so, finalize previous month and rotate */
void OpenSprinkler::mwdata_check_month(time_os_t curr_time) {
	uint16_t curr_ym;
#if defined(ARDUINO)
	curr_ym = (uint16_t)year(curr_time) * 12 + (month(curr_time) - 1);
#else
	time_os_t ct = curr_time;
	struct tm *ti = gmtime(&ct);
	curr_ym = (uint16_t)(ti->tm_year + 1900) * 12 + ti->tm_mon;
#endif

	// Reject implausible time — NTP not yet synced (device booted at epoch 0 = Jan 1970)
	const uint16_t MIN_VALID_YM = (uint16_t)(2020U * 12U);
	if(curr_ym < MIN_VALID_YM) return;

	// Treat a stored bogus curr_ym (pre-2020, e.g. from old firmware) as uninitialized
	if(mwdata.curr_ym != 0 && mwdata.curr_ym < MIN_VALID_YM) {
		mwdata.curr_ym = 0;
	}

	if(mwdata.curr_ym == 0) {
		// first run or fresh data: just set the current month
		mwdata.curr_ym = curr_ym;
		mwdata_save();
		return;
	}

	if(curr_ym != mwdata.curr_ym) {
		// month changed - finalize the previous month
		// shift records: drop oldest, insert newest at end
		if(mwdata.nrecords >= MONTHLY_WATER_NMONTHS) {
			// shift left to make room
			for(uint8_t i = 0; i < MONTHLY_WATER_NMONTHS - 1; i++) {
				mwdata.records[i] = mwdata.records[i + 1];
			}
			mwdata.nrecords = MONTHLY_WATER_NMONTHS - 1;
		}
		mwdata.records[mwdata.nrecords].ym = mwdata.curr_ym;
		mwdata.records[mwdata.nrecords].flow_count = mwdata.curr_flow;
		mwdata.nrecords++;

		// reset for new month
		mwdata.curr_flow = 0;
		mwdata.curr_ym = curr_ym;
		mwdata_save();
	}
}

bool parse_wto(char* wto);

/** Load integer options from file */
void OpenSprinkler::iopts_load() {
	file_read_block(IOPTS_FILENAME, iopts, 0, NUM_IOPTS);
#if EN18031_COMPLIANCE
	iopts[IOPT_IGNORE_PASSWORD] = 0; // EN 18031-1 ACM: unauthenticated access cannot be enabled
#endif
#if !(defined(ESP32) || defined(OSPI))
	iopts[IOPT_UI_SOURCE] = 2; // no on-device UI on this platform (ui_local.cpp): always the external URL
#endif
	nboards = iopts[IOPT_EXT_BOARDS]+1;
	nstations = nboards * 8;
	status.enabled = iopts[IOPT_DEVICE_ENABLE];
	iopts[IOPT_FW_VERSION] = OS_FW_VERSION;
	iopts[IOPT_FW_MINOR] = OS_FW_MINOR;
	/* Reject the former default 50.97.210.169 NTP IP address as
		* it no longer works, yet is carried on by people's saved
		* configs when they upgrade from older versions.
		* IOPT_NTP_IP1 = 0 leads to the new good default behavior. */
	if (iopts[IOPT_NTP_IP1] == 50 && iopts[IOPT_NTP_IP2] == 97 &&
			iopts[IOPT_NTP_IP3] == 210 && iopts[IOPT_NTP_IP4] == 169) {
			iopts[IOPT_NTP_IP1] = 0;
			iopts[IOPT_NTP_IP2] = 0;
			iopts[IOPT_NTP_IP3] = 0;
			iopts[IOPT_NTP_IP4] = 0;
	}
	populate_master();
#if defined(ESP8266)
	// ESP8266: transient heap instead of ~321 B permanent DRAM.
	char *saved_wto = (char*)malloc(MAX_SOPTS_SIZE + 1);
#else
	static PSRAM_BSS_ATTR char saved_wto_arr[MAX_SOPTS_SIZE + 1];
	char *saved_wto = saved_wto_arr;
#endif
	if (saved_wto) {
		sopt_load(SOPT_WEATHER_OPTS, saved_wto);
		strcpy(tmp_buffer, saved_wto);
		if (!parse_wto(tmp_buffer) || strcmp(saved_wto, tmp_buffer) != 0) {
			sopt_save(SOPT_WEATHER_OPTS, tmp_buffer); // save back corrected or normalized wto
		}
#if defined(ESP8266)
		free(saved_wto);
#endif
	} else {
		// ESP8266 malloc fail (very unlikely): still load+parse, skip change-detection
		sopt_load(SOPT_WEATHER_OPTS, tmp_buffer);
		parse_wto(tmp_buffer);
	}
	// California restriction is now indicated in wto and no longer by the highest bit of uwt. So we force that bit to 0
	iopts[IOPT_USE_WEATHER] &= 0x7F;
	if (iopts[IOPT_FLOW_PULSE_DIV_0] == 0 && iopts[IOPT_FLOW_PULSE_DIV_1] == 0) {
		iopts[IOPT_FLOW_PULSE_DIV_0] = 1;
	}
}

void OpenSprinkler::populate_master() {
	masters[MASTER_1][MASOPT_SID] = iopts[IOPT_MASTER_STATION];
	masters[MASTER_1][MASOPT_ON_ADJ] = iopts[IOPT_MASTER_ON_ADJ];
	masters[MASTER_1][MASOPT_OFF_ADJ] = iopts[IOPT_MASTER_OFF_ADJ];

	masters[MASTER_2][MASOPT_SID] = iopts[IOPT_MASTER_STATION_2];
	masters[MASTER_2][MASOPT_ON_ADJ] = iopts[IOPT_MASTER_ON_ADJ_2];
	masters[MASTER_2][MASOPT_OFF_ADJ] = iopts[IOPT_MASTER_OFF_ADJ_2];
}

/** Save integer options to file */
void OpenSprinkler::iopts_save() {
#if EN18031_COMPLIANCE
	iopts[IOPT_IGNORE_PASSWORD] = 0; // EN 18031-1 ACM: unauthenticated access cannot be enabled
#endif
	file_write_block(IOPTS_FILENAME, iopts, 0, NUM_IOPTS);
	nboards = iopts[IOPT_EXT_BOARDS]+1;
	nstations = nboards * 8;
	status.enabled = iopts[IOPT_DEVICE_ENABLE];
}

/** Load a string option from file */
void OpenSprinkler::sopt_load(unsigned char oid, char *buf, uint16_t maxlen) {
	if(maxlen>MAX_SOPTS_SIZE) maxlen = MAX_SOPTS_SIZE; // cap maxlen
	file_read_block(SOPTS_FILENAME, buf, MAX_SOPTS_SIZE*oid, maxlen);
	buf[maxlen]=0;  // ensure the string ends properly
}

/** Load a string option from file, return String */
String OpenSprinkler::sopt_load(unsigned char oid) {
	sopt_load(oid, tmp_buffer);
	String str = tmp_buffer;
	return str;
}

/** Save a string option to file */
bool OpenSprinkler::sopt_save(unsigned char oid, const char *buf) {
	if (oid == SOPT_PASSWORD) {
		DEBUG_PRINTF("[SOPT] write slot0 -> '%.*s'\n", 32, buf ? buf : "<null>");
	}
	// smart save: if value hasn't changed, don't write
	if(file_cmp_block(SOPTS_FILENAME, buf, (ulong)MAX_SOPTS_SIZE*oid)==0) return false;
	int len = strlen(buf);
	if(len>=MAX_SOPTS_SIZE) {
		file_write_block(SOPTS_FILENAME, buf, (ulong)MAX_SOPTS_SIZE*oid, MAX_SOPTS_SIZE);
	} else {
		// copy ending 0 too
		file_write_block(SOPTS_FILENAME, buf, (ulong)MAX_SOPTS_SIZE*oid, len+1);
	}
	return true;
}

// ==============================
// Controller Operation Functions
// ==============================

/** Enable controller operation */
void OpenSprinkler::enable() {
	status.enabled = 1;
	iopts[IOPT_DEVICE_ENABLE] = 1;
	iopts_save();
}

/** Disable controller operation */
void OpenSprinkler::disable() {
	status.enabled = 0;
	iopts[IOPT_DEVICE_ENABLE] = 0;
	iopts_save();
}

/** Start rain delay */
void OpenSprinkler::raindelay_start() {
	status.rain_delayed = 1;
	nvdata_save();
}

/** Stop rain delay */
void OpenSprinkler::raindelay_stop() {
	status.rain_delayed = 0;
	nvdata.rd_stop_time = 0;
	nvdata_save();
}

/** LCD and button functions */
#if defined(USE_DISPLAY)
#if defined(ARDUINO)		// AVR LCD and button functions
/** print a program memory string */
#if defined(ESP8266) || defined(ESP32)
void OpenSprinkler::lcd_print_pgm(PGM_P str) {
#else
void OpenSprinkler::lcd_print_pgm(PGM_P PROGMEM str) {
#endif
	uint8_t c;
	while((c=pgm_read_byte(str++))!= '\0') {
		lcd.print((char)c);
	}
}

/** print a program memory string to a given line with clearing */
#if defined(ESP8266) || defined(ESP32)
void OpenSprinkler::lcd_print_line_clear_pgm(PGM_P str, unsigned char line) {
#else
void OpenSprinkler::lcd_print_line_clear_pgm(PGM_P PROGMEM str, unsigned char line) {
#endif
	lcd.setCursor(0, line);
	uint8_t c;
	int8_t cnt = 0;
	while((c=pgm_read_byte(str++))!= '\0') {
		lcd.print((char)c);
		cnt++;
	}
	for(; (16-cnt) >= 0; cnt ++) lcd_print_pgm(PSTR(" "));
}

#else
void OpenSprinkler::lcd_print_pgm(const char *str) {
	lcd.print(str);
}
void OpenSprinkler::lcd_print_line_clear_pgm(const char *str, uint8_t line) {
	char buf[16];
	uint8_t c;
	int8_t cnt = 0;
	while((c=*str++)!= '\0' && cnt<16) {
		buf[cnt] = c;
		cnt++;
	}

	for(int i=cnt; i<16; i++) buf[i] = ' ';

	lcd.setCursor(0, line);
	lcd.print(buf);
}

#define PGSTR(s) s
#endif

void OpenSprinkler::lcd_print_2digit(int v)
{
	lcd.print((int)(v/10));
	lcd.print((int)(v%10));
}

/** print time to a given line */
void OpenSprinkler::lcd_print_time(time_os_t t)
{
#if defined(USE_SSD1306)
	lcd.setAutoDisplay(false);
#endif
	lcd.setCursor(0, 0);
	lcd_print_2digit(hour(t));

	lcd_print_pgm(PSTR(":"));

	lcd_print_2digit(minute(t));

	lcd_print_pgm(PSTR("  "));

	// each weekday string has 3 characters + ending 0
	lcd_print_pgm(days_str+4*weekday_today());

	lcd_print_pgm(PSTR(" "));

	// EU date format on display: DD-MMM (instead of MMM-DD)
	lcd_print_2digit(day(t));
	lcd_print_pgm(PSTR("-"));
	lcd_print_pgm(months_str+4*(month(t)-1));
#if defined(USE_SSD1306)
	lcd.display();
	lcd.setAutoDisplay(true);
#endif
}

/** print ip address */
void OpenSprinkler::lcd_print_ip(const unsigned char *ip, unsigned char endian) {
#if defined(USE_SSD1306)
	lcd.clear(0, 1);
	lcd.setAutoDisplay(false);
#elif defined(USE_LCD)
	lcd.clear();
#endif
	lcd.setCursor(0, 0);
	for (unsigned char i=0; i<4; i++) {
		lcd.print(endian ? (int)ip[3-i] : (int)ip[i]);

		if(i<3) {
			lcd_print_pgm(PSTR("."));
		}
	}

	#if defined(USE_SSD1306)
		lcd.display();
		lcd.setAutoDisplay(true);
	#endif
}

/** print mac address */
void OpenSprinkler::lcd_print_mac(const unsigned char *mac) {
	#if defined(USE_SSD1306)
		lcd.setAutoDisplay(false); // reduce screen drawing time by turning off display() when drawing individual characters
	#endif
	lcd.setCursor(0, 0);
	for(unsigned char i=0; i<6; i++) {
		if(i) {
			lcd_print_pgm(PSTR("-"));
		}

		lcd.print((mac[i]>>4), HEX);
		lcd.print((mac[i]&0x0F), HEX);
		if(i==4) lcd.setCursor(0, 1);
	}
    #if defined(ARDUINO)
	if(useEth) {
		lcd_print_pgm(PSTR(" (Ether MAC)"));
	} else {
		lcd_print_pgm(PSTR(" (WiFi MAC)"));
	}
    #else
        lcd_print_pgm(PSTR(" (MAC)"));
    #endif

	#if defined(USE_SSD1306)
		lcd.display();
		lcd.setAutoDisplay(true);
	#endif
}

/** print station bits */
void OpenSprinkler::lcd_print_screen(char c) {
#if defined(USE_SSD1306)
	lcd.setAutoDisplay(false); // reduce screen drawing time by turning off display() when drawing individual characters
#endif
	lcd.setCursor(0, 1);
	if (status.display_board == 0) {
		lcd.print(F("MC:"));  // Master controller is display as 'MC'
	}	else {
		lcd.print(F("E"));
		lcd.print((int)status.display_board);
		lcd.print(F(":"));  // extension boards are displayed as E1, E2...
	}
	if (!status.enabled) {
		lcd.print(F("-Disabled!-"));
	} else {
		unsigned char bitvalue = station_bits[status.display_board];
		for (unsigned char s=0; s<8; s++) {
			unsigned char sid = (unsigned char)status.display_board<<3;
			sid += (s+1);
			if (sid == iopts[IOPT_MASTER_STATION]) {
				lcd.print((bitvalue&1) ? c : 'M'); // print master station
			} else if (sid == iopts[IOPT_MASTER_STATION_2]) {
				lcd.print((bitvalue&1) ? c : 'N'); // print master2 station
			} else {
				lcd.print((bitvalue&1) ? c : '_');
			}
			bitvalue >>= 1;
		}
	}
	//lcd.print(F("    "));

	lcd.setCursor(LCD_CURSOR_REMOTEXT, 1);
	lcd.write(iopts[IOPT_REMOTE_EXT_MODE]?ICON_REMOTEXT:' ');

	lcd.setCursor(LCD_CURSOR_RAINDELAY, 1);
	lcd.write((status.rain_delayed || status.pause_state)?ICON_RAINDELAY:' ');

	// write sensor 1 icon
	lcd.setCursor(LCD_CURSOR_SENSOR1, 1);
	switch(iopts[IOPT_SENSOR1_TYPE]) {
		case SENSOR_TYPE_RAIN:
			lcd.write(status.sensor1_active?ICON_RAIN:(status.sensor1?'R':'r'));
			break;
		case SENSOR_TYPE_SOIL:
			lcd.write(status.sensor1_active?ICON_SOIL:(status.sensor1?'S':'s'));
			break;
		case SENSOR_TYPE_FLOW:
			lcd.write(flowcount_rt>0?'F':'f');
			break;
		case SENSOR_TYPE_PSWITCH:
			lcd.write(status.sensor1?'P':'p');
			break;
		default:
			lcd.write(' ');
			break;
	}

	// write sensor 2 icon
	lcd.setCursor(LCD_CURSOR_SENSOR2, 1);
	switch(iopts[IOPT_SENSOR2_TYPE]) {
		case SENSOR_TYPE_RAIN:
			lcd.write(status.sensor2_active?ICON_RAIN:(status.sensor2?'R':'r'));
			break;
		case SENSOR_TYPE_SOIL:
			lcd.write(status.sensor2_active?ICON_SOIL:(status.sensor2?'S':'s'));
			break;
			// sensor2 cannot be flow sensor
		/*case SENSOR_TYPE_FLOW:
			lcd.write('F');
			break;*/
		case SENSOR_TYPE_PSWITCH:
			lcd.write(status.sensor2?'Q':'q');
			break;
		default:
			lcd.write(' ');
			break;
	}

	lcd.setCursor(LCD_CURSOR_NETWORK, 1);
#if defined(ESP8266) || defined(ESP32)
	if(useEth) {
		#if defined(ESP8266)
		lcd.write(eth.connected()?ICON_ETHER_CONNECTED:ICON_ETHER_DISCONNECTED);
		#else
		lcd.write(eth.linkUp()?ICON_ETHER_CONNECTED:ICON_ETHER_DISCONNECTED);
		#endif
	}
	else {
		lcd.write(WiFi.status()==WL_CONNECTED?ICON_WIFI_CONNECTED:ICON_WIFI_DISCONNECTED);
	}
#else
	lcd.write(status.network_fails>2?ICON_ETHER_DISCONNECTED:ICON_ETHER_CONNECTED);  // if network failure detection is more than 2, display disconnect icon
#endif

#if defined(USE_SSD1306)
    #if defined(ESP8266) || defined(ESP32)
    if(useEth || (get_wifi_mode()==WIFI_MODE_STA && WiFi.status()==WL_CONNECTED && WiFi.localIP())) {
    #else
    {
    #endif
		lcd.setCursor(0, -1);
		if(status.overcurrent_sid > 0) {
			lcd.print(F("<!OVERCURRENT!> "));
		} else if(status.rain_delayed) {
			lcd.print(F("<Rain Delay On> "));
		} else if(status.pause_state) {
			lcd.print(F("<Program Paused>"));
		} else if(status.program_busy) {
			lcd.print(F("<Running Zones> "));
		} else {
			#if EN18031_COMPLIANCE
			if(genpw[0]) { lcd.print(F("PW:")); lcd.print(genpw); lcd.print(F(" ")); } else
			#endif
			lcd.print(F(" (System Idle)  "));
		}

    #if defined(ESP8266) || defined(ESP32)
		lcd.setCursor(2, 2);
		if(status.program_busy && !status.pause_state) {
			//lcd.print(F("Curr: "));
			lcd.print(get_valve_current());
			lcd.print(F(" mA      "));
		} else {
    #else
        {
    #endif
			lcd.clear(2, 2);
		}
	}


	lcd.display();
	lcd.setAutoDisplay(true);
#endif
}

/** print a version number */
void OpenSprinkler::lcd_print_version(unsigned char v) {
	if(v > 99) {
		lcd.print(v/100);
		lcd.print(".");
	}
	if(v>9) {
		lcd.print((v/10)%10);
		lcd.print(".");
	}
	lcd.print(v%10);
}

/** print an option value */
void OpenSprinkler::lcd_print_option(int i) {
	// each prompt string takes 16 characters
	strncpy_P0(tmp_buffer, iopt_prompts+16*i, 16);
	lcd.setCursor(0, 0);
	lcd.print(tmp_buffer);
	lcd_print_line_clear_pgm(PSTR(""), 1);
	lcd.setCursor(0, 1);
	int tz;
	switch(i) {
	case IOPT_HW_VERSION:
		lcd.print("v");
	case IOPT_FW_VERSION:
		lcd_print_version(iopts[i]);
		break;
	case IOPT_TIMEZONE: // if this is the time zone option, do some conversion
		tz = (int)iopts[i]-48;
		if (tz>=0) lcd_print_pgm(PSTR("+"));
		else {lcd_print_pgm(PSTR("-")); tz=-tz;}
		lcd.print(tz/4); // print integer portion
		lcd_print_pgm(PSTR(":"));
		tz = (tz%4)*15;
		if (tz==0)	lcd_print_pgm(PSTR("00"));
		else {
			lcd.print(tz);	// print fractional portion
		}
		break;
	case IOPT_MASTER_ON_ADJ:
	case IOPT_MASTER_ON_ADJ_2:
	case IOPT_MASTER_OFF_ADJ:
	case IOPT_MASTER_OFF_ADJ_2:
	case IOPT_STATION_DELAY_TIME:
		{
		int16_t t=water_time_decode_signed(iopts[i]);
		if(t>=0)	lcd_print_pgm(PSTR("+"));
		lcd.print(t);
		}
		break;
	case IOPT_HTTPPORT_0:
		lcd.print((unsigned int)(iopts[i+1]<<8)+iopts[i]);
		break;
	case IOPT_PULSE_RATE_0:
		{
		uint16_t fpr = (unsigned int)(iopts[i+1]<<8)+iopts[i];
		lcd.print(fpr/100);
		lcd_print_pgm(PSTR("."));
		lcd.print((fpr/10)%10);
		lcd.print(fpr%10);
		}
		break;
	case IOPT_FLOW_PULSE_DIV_0:
		{
		uint16_t div = (unsigned int)(iopts[i+1]<<8)+iopts[i];
		if(!div) div = 1;
		lcd.print(div);
		}
		break;
	case IOPT_LCD_CONTRAST:
		lcd_set_contrast();
		lcd.print((int)iopts[i]);
		break;
	case IOPT_LCD_BACKLIGHT:
		lcd_set_brightness();
		lcd.print((int)iopts[i]);
		break;
	case IOPT_BOOST_TIME:
		#if defined(ARDUINO)
		if(hw_type==HW_TYPE_AC) {
			lcd.print('-');
		} else {
			lcd.print((int)iopts[i]*4);
			lcd_print_pgm(PSTR(" ms"));
		}
		#else
		lcd.print('-');
		#endif
		break;
	case IOPT_I_MIN_THRESHOLD:
	case IOPT_I_MAX_LIMIT:
		#if defined(ARDUINO)
		lcd.print((int)iopts[i]*10);
		lcd_print_pgm(PSTR(" mA"));
		#else
		lcd.print('-');
		#endif
		break;
	case IOPT_LATCH_ON_VOLTAGE:
	case IOPT_LATCH_OFF_VOLTAGE:
		#if defined(ARDUINO)
		if(hw_type==HW_TYPE_LATCH) {
			lcd.print((int)iopts[i]);
			lcd.print('V');
		} else {
			lcd.print('-');
		}
		#else
		lcd.print('-');
		#endif
		break;
	case IOPT_TARGET_PD_VOLTAGE:
		#if defined(ESP8266) || defined(ESP32)
		if(hw_rev == 4 && hw_type==HW_TYPE_DC) {
			lcd.print(iopts[i]/10);
			lcd.print('.');
			lcd.print(iopts[i]%10);
			lcd.print('V');
		} else {
			lcd.print('-');
		}
		#else
		lcd.print('-');
		#endif
		break;
	default:
		// if this is a boolean option
		if (pgm_read_byte(iopt_max+i)==1)
			lcd_print_pgm(iopts[i] ? PSTR("Yes") : PSTR("No"));
		else
			lcd.print((int)iopts[i]);
		break;
	}
	if (i==IOPT_WATER_PERCENTAGE)  lcd_print_pgm(PSTR("%"));
	else if (i==IOPT_MASTER_ON_ADJ || i==IOPT_MASTER_OFF_ADJ || i==IOPT_MASTER_ON_ADJ_2 || i==IOPT_MASTER_OFF_ADJ_2)
		lcd_print_pgm(PSTR(" sec"));

}


/** Button functions */
/** wait for button */
unsigned char OpenSprinkler::button_read_busy(unsigned char pin_butt, unsigned char waitmode, unsigned char butt, unsigned char is_holding) {

	int hold_time = 0;

	if (waitmode==BUTTON_WAIT_NONE || (waitmode == BUTTON_WAIT_HOLD && is_holding)) {
		if (digitalReadExt(pin_butt) != 0) return BUTTON_NONE;
		return butt | (is_holding ? BUTTON_FLAG_HOLD : 0);
	}

	while (digitalReadExt(pin_butt) == 0 &&
				 (waitmode == BUTTON_WAIT_RELEASE || (waitmode == BUTTON_WAIT_HOLD && hold_time<BUTTON_HOLD_MS))) {
		delay(BUTTON_DELAY_MS);
		hold_time += BUTTON_DELAY_MS;
	}
	if (is_holding || hold_time >= BUTTON_HOLD_MS)
		butt |= BUTTON_FLAG_HOLD;
	return butt;

}

/** read button and returns button value 'OR'ed with flag bits */
unsigned char OpenSprinkler::button_read(unsigned char waitmode)
{
	static unsigned char old = BUTTON_NONE;
	unsigned char curr = BUTTON_NONE;
	unsigned char is_holding = (old&BUTTON_FLAG_HOLD);

	delay(BUTTON_DELAY_MS);

	if (digitalReadExt(PIN_BUTTON_1) == 0) {
		curr = button_read_busy(PIN_BUTTON_1, waitmode, BUTTON_1, is_holding);
	} else if (digitalReadExt(PIN_BUTTON_2) == 0) {
		curr = button_read_busy(PIN_BUTTON_2, waitmode, BUTTON_2, is_holding);
	} else if (digitalReadExt(PIN_BUTTON_3) == 0) {
		curr = button_read_busy(PIN_BUTTON_3, waitmode, BUTTON_3, is_holding);
	}

	// set flags in return value
	unsigned char ret = curr;
	if (!(old&BUTTON_MASK) && (curr&BUTTON_MASK))
		ret |= BUTTON_FLAG_DOWN;
	if ((old&BUTTON_MASK) && !(curr&BUTTON_MASK))
		ret |= BUTTON_FLAG_UP;

	old = curr;

	return ret;
}

#if defined(ARDUINO)

/** user interface for setting options during startup */
void OpenSprinkler::ui_set_options(int oid)
{
	boolean finished = false;
	unsigned char button;
	int i=oid;

	while(!finished) {
		button = button_read(BUTTON_WAIT_HOLD);

		switch (button & BUTTON_MASK) {
		case BUTTON_1:
			if (i==IOPT_FW_VERSION || i==IOPT_HW_VERSION || i==IOPT_FW_MINOR ||
					i==IOPT_HTTPPORT_0 || i==IOPT_HTTPPORT_1 ||
					i==IOPT_PULSE_RATE_0 || i==IOPT_PULSE_RATE_1 ||
					i==IOPT_FLOW_PULSE_DIV_0 || i==IOPT_FLOW_PULSE_DIV_1 ||
					i==IOPT_WIFI_MODE) break; // ignore non-editable options
			if (pgm_read_byte(iopt_max+i) != iopts[i]) iopts[i] ++;
			break;

		case BUTTON_2:
			if (i==IOPT_FW_VERSION || i==IOPT_HW_VERSION || i==IOPT_FW_MINOR ||
					i==IOPT_HTTPPORT_0 || i==IOPT_HTTPPORT_1 ||
					i==IOPT_PULSE_RATE_0 || i==IOPT_PULSE_RATE_1 ||
					i==IOPT_FLOW_PULSE_DIV_0 || i==IOPT_FLOW_PULSE_DIV_1 ||
					i==IOPT_WIFI_MODE) break; // ignore non-editable options
			if (iopts[i] != 0) iopts[i] --;
			break;

		case BUTTON_3:
			if (!(button & BUTTON_FLAG_DOWN)) break;
			if (button & BUTTON_FLAG_HOLD) {
				// long press, save options
				iopts_save();
				finished = true;
			}
			else {
				// click, move to the next option
				if (i==IOPT_USE_DHCP && iopts[i]) i += 9; // if use DHCP, skip static ip set
				else if (i==IOPT_HTTPPORT_0) i+=2; // skip IOPT_HTTPPORT_1
				else if (i==IOPT_PULSE_RATE_0) i+=2; // skip IOPT_PULSE_RATE_1
				else if (i==IOPT_FLOW_PULSE_DIV_0) i+=2; // skip IOPT_FLOW_PULSE_DIV_1
				else if (i==IOPT_MASTER_STATION && iopts[i]==0) i+=3; // if not using master station, skip master on/off adjust including two retired options
				else if (i==IOPT_MASTER_STATION_2&& iopts[i]==0) i+=3; // if not using master2, skip master2 on/off adjust
				else	{
					i = (i+1) % NUM_IOPTS;
				}
				if(i==IOPT_SEQUENTIAL_RETIRED) i++;
				if(i==IOPT_URS_RETIRED) i++;
				if(i==IOPT_RSO_RETIRED) i++;
				if (hw_type==HW_TYPE_AC && i==IOPT_BOOST_TIME) i++;	// skip boost time for non-DC controller
				if (i==IOPT_LATCH_ON_VOLTAGE && hw_type!=HW_TYPE_LATCH) i+= 2; // skip latch voltage defs for non-latch controllers
				if (i==IOPT_TARGET_PD_VOLTAGE && !(hw_rev==4 && hw_type==HW_TYPE_DC)) i++; // skip target pd voltage if not 3.4 or not DC type
				#if defined(ESP8266) || defined(ESP32)
				else if (lcd.type()==LCD_I2C && i==IOPT_LCD_CONTRAST) i+=3;
				#else
				else if (lcd.type()==LCD_I2C && i==IOPT_LCD_CONTRAST) i+=2;
				#endif
				// string options are not editable
			}
			break;
		}

		if (button != BUTTON_NONE) {
			lcd_print_option(i);
		}
	}
	lcd.noBlink();
}

#else
#endif  // end of LCD and button functions

/** Set LCD contrast (using PWM) */
void OpenSprinkler::lcd_set_contrast() {
#ifdef PIN_LCD_CONTRAST
	// set contrast is only valid for standard LCD
	if (lcd.type()==LCD_STD) {
		pinMode(PIN_LCD_CONTRAST, OUTPUT);
		analogWrite(PIN_LCD_CONTRAST, iopts[IOPT_LCD_CONTRAST]);
	}
#endif
}

/** Set LCD brightness (using PWM) */
void OpenSprinkler::lcd_set_brightness(unsigned char value) {
#if defined(PIN_LCD_BACKLIGHT)
	#if defined(OS_AVR)
	if (lcd.type()==LCD_I2C) {
		if (value) lcd.backlight();
		else {
			// turn off LCD backlight
			// only if dimming value is set to 0
			if(iopts[IOPT_LCD_DIMMING]==0)	lcd.noBacklight();
			else lcd.backlight();
		}
	}
	#endif
	if (lcd.type()==LCD_STD) {
		pinMode(PIN_LCD_BACKLIGHT, OUTPUT);
		if (value) {
			analogWrite(PIN_LCD_BACKLIGHT, 255-iopts[IOPT_LCD_BACKLIGHT]);
		} else {
			analogWrite(PIN_LCD_BACKLIGHT, 255-iopts[IOPT_LCD_DIMMING]);
		}
	}

#elif defined(USE_SSD1306)
	if (value) {lcd.displayOn();lcd.setBrightness(255); }
	else {
		if(iopts[IOPT_LCD_DIMMING]==0) lcd.displayOff();
		else { lcd.displayOn();lcd.setBrightness(iopts[IOPT_LCD_DIMMING]); }
	}
#endif
}

void calc_sunrise_sunset() { // calculate sunrise and sunset time
	float latitude, longitude;
	char location_buffer[MAX_SOPTS_SIZE+1];  // Use local buffer to avoid tmp_buffer conflicts
	file_read_block(SOPTS_FILENAME, location_buffer, SOPT_LOCATION*MAX_SOPTS_SIZE, MAX_SOPTS_SIZE);
	DEBUG_PRINT(F("loc: "));
	DEBUG_PRINTLN(location_buffer);
	if (sscanf(location_buffer, "%f,%f", &latitude, &longitude) != 2) return;
	DEBUG_PRINT(F("lat/long: "));
	DEBUG_PRINT(latitude);
	DEBUG_PRINT(F(","));
	DEBUG_PRINTLN(longitude);
	Sunrise sunrise(latitude, longitude, (os.iopts[IOPT_TIMEZONE]-48)/4);

	time_os_t curr_time = os.now_tz();
	DEBUG_PRINT(F("month/day: "));
	DEBUG_PRINT(month(curr_time));
	DEBUG_PRINT(F("."));
	DEBUG_PRINTLN(day(curr_time));
	os.nvdata.sunrise_time = sunrise.Rise(month(curr_time), day(curr_time)); // calculate sunrise and sunset time for today
	os.nvdata.sunset_time = sunrise.Set(month(curr_time), day(curr_time));
	DEBUG_PRINT(F("sunrise/sunset: "));
	DEBUG_PRINT(os.nvdata.sunrise_time);
	DEBUG_PRINT(F(" - "));
	DEBUG_PRINTLN(os.nvdata.sunset_time);
}


#if defined(USE_SSD1306)
#include "images.h"
void OpenSprinkler::flash_screen() {
#if defined(ESP32)
	lcd.drawXbm(0, 0, OS_Logo_width, OS_Logo_height, (const unsigned char*) OS_Logo_image);
#else
	lcd.setCursor(0, -1);
	lcd.print(F(" OpenSprinkler"));
	lcd.drawXbm(34, 24, WiFi_Logo_width, WiFi_Logo_height, (const unsigned char*) WiFi_Logo_image);
#endif
	lcd.setCursor(0, 2);
	lcd.display();
	delay(1500);
	lcd.clear();
	lcd.display();
}

void OpenSprinkler::toggle_screen_led() {
	static unsigned char status = 0;
	status = 1-status;
	set_screen_led(!status);
}

void OpenSprinkler::set_screen_led(unsigned char status) {
	lcd.setColor(status ? WHITE : BLACK);
	lcd.fillCircle(122, 58, 4);
	lcd.display();
	lcd.setColor(WHITE);
}

/** Full-screen firmware-update progress bar.
 *  percent 0-100 draws a determinate bar with a large "NN%" readout;
 *  percent <0 draws an indeterminate sweeping block.
 *  msg is an optional short status line shown at the bottom.
 */
void OpenSprinkler::lcd_print_ota_progress(int percent, const char *msg) {
	lcd.clear();
	lcd.setColor(WHITE);

	#if defined(ESP8266) || defined(ESP32)
	lcd.setTextAlignment(TEXT_ALIGN_CENTER);

	// Title
	lcd.setFont(ArialMT_Plain_10);
	lcd.drawString(64, 0, "Firmware Update");

	if(percent < 0) {
		// Indeterminate: animate a block sweeping across the bar outline.
		static unsigned char sweep = 0;
		lcd.drawRect(8, 22, 112, 12);
		unsigned char x = 10 + ((sweep * 6) % 92);
		lcd.fillRect(x, 24, 16, 8);
		sweep++;
	} else {
		if(percent > 100) percent = 100;
		lcd.drawProgressBar(8, 22, 112, 12, (uint8_t)percent);
		char pbuf[8];
		snprintf(pbuf, sizeof(pbuf), "%d%%", percent);
		lcd.setFont(ArialMT_Plain_16);
		lcd.drawString(64, 36, pbuf);
	}

	if(msg && msg[0]) {
		lcd.setFont(ArialMT_Plain_10);
		lcd.drawString(64, 54, msg);
	}
	#else
	// Linux/OSPi SSD1306 implementation supports a smaller API surface.
	lcd.setFont(Monospaced_plain_13);
	lcd.drawString(0, 0, "Firmware Update");

	if(percent >= 0) {
		if(percent > 100) percent = 100;
		char pbuf[8];
		snprintf(pbuf, sizeof(pbuf), "%d%%", percent);
		lcd.drawString(0, 16, pbuf);
	}

	if(msg && msg[0]) {
		lcd.drawString(0, 32, msg);
	}
	#endif

	lcd.display();

	#if defined(ESP8266) || defined(ESP32)
	// Restore the default text state used by the normal LCD write() path.
	lcd.setTextAlignment(TEXT_ALIGN_LEFT);
	#endif
	lcd.setFont(Monospaced_plain_13);
}

#endif

#endif

#if defined(ESP8266) || defined(ESP32)

void OpenSprinkler::reset_to_ap() {
	iopts[IOPT_WIFI_MODE] = WIFI_MODE_AP;
	// A WiFi reset usually means a new network. A custom NTP server from the old
	// LAN (e.g. the router IP) is unreachable there and keeps the controller in
	// "NTP Syncing..." with no web access (ticket VPX-842-T3XP). Back to the
	// public pool; the user can set a new server once the device is online.
	iopts[IOPT_NTP_IP1] = 0;
	iopts[IOPT_NTP_IP2] = 0;
	iopts[IOPT_NTP_IP3] = 0;
	iopts[IOPT_NTP_IP4] = 0;
	iopts_save();
	reboot_dev(REBOOT_CAUSE_RSTAP);
}

void OpenSprinkler::config_ip() {
	if(iopts[IOPT_USE_DHCP] == 0) {
		unsigned char *_ip = iopts+IOPT_STATIC_IP1;
		IPAddress dvip(_ip[0], _ip[1], _ip[2], _ip[3]);
		if(!dvip) return;

		_ip = iopts+IOPT_GATEWAY_IP1;
		IPAddress gwip(_ip[0], _ip[1], _ip[2], _ip[3]);
		if(!gwip) return;

		_ip = iopts+IOPT_SUBNET_MASK1;
		IPAddress subn(_ip[0], _ip[1], _ip[2], _ip[3]);
		if(!subn) return;

		_ip = iopts+IOPT_DNS_IP1;
		IPAddress dnsip(_ip[0], _ip[1], _ip[2], _ip[3]);

		WiFi.config(dvip, gwip, subn, dnsip);
	}
}

void OpenSprinkler::save_wifi_ip() {
	// todo: handle wired ethernet
	if(iopts[IOPT_USE_DHCP] && WiFi.status() == WL_CONNECTED) {
		memcpy(iopts+IOPT_STATIC_IP1, &(WiFi.localIP()[0]), 4);
		memcpy(iopts+IOPT_GATEWAY_IP1, &(WiFi.gatewayIP()[0]),4);
		memcpy(iopts+IOPT_DNS_IP1, &(WiFi.dnsIP()[0]), 4);
		memcpy(iopts+IOPT_SUBNET_MASK1, &(WiFi.subnetMask()[0]), 4);
		iopts_save();
	}

	// Save BSSID@channel to avoid future WiFi scans (ESP32-C5 scan can fail under memory pressure)
#if defined(ESP32)
	if (WiFi.status() == WL_CONNECTED) {
		uint8_t mode = (uint8_t)WiFi.getMode();
		if (mode == WIFI_MODE_STA || mode == WIFI_MODE_APSTA) {
			String bssid = WiFi.BSSIDstr();
			int32_t channel = WiFi.channel();
			if (bssid.length() > 0 && channel > 0) {
				char bssid_chl[MAX_SOPTS_SIZE];
				snprintf(bssid_chl, sizeof(bssid_chl), "%s@%d", bssid.c_str(), (int)channel);
				sopt_save(SOPT_STA_BSSID_CHL, bssid_chl);
				str2mac(bssid.c_str(), wifi_bssid);
				wifi_channel = (unsigned char)channel;
			}
		}
	}
#endif
}

void OpenSprinkler::detect_expanders() {
	for(unsigned char i=0;i<(MAX_NUM_BOARDS)/2;i++) {
		unsigned char address = EXP_I2CADDR_BASE+i;
		unsigned char type = IOEXP::detectType(address);
		if(expanders[i]!=NULL) delete expanders[i];
		if(type==IOEXP_TYPE_9555) {
			expanders[i] = new PCA9555(address);
			expanders[i]->i2c_write(NXP_OUTPUT_REG, 0x0000); // set all channels to output
			expanders[i]->i2c_write(NXP_CONFIG_REG, 0); // set all channels to output
		} else if(type==IOEXP_TYPE_8575){
			expanders[i] = new PCF8575(address);
		} else {
			expanders[i] = new IOEXP(address);
		}
	}
}
#endif
