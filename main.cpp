/* OpenSprinkler Unified Firmware
 * Copyright (C) 2015 by Ray Wang (ray@opensprinkler.com)
 *
 * Main loop
 * Feb 2015 @ OpenSprinkler.com
 *
 * This file is part of the OpenSprinkler Firmware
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

#include <limits.h>

#include "types.h"
#include "OpenSprinkler.h"
#include "program.h"
#include "weather.h"
#include "opensprinkler_server.h"
#if defined(ARDUINO) && (defined(ESP8266) || defined(ESP32))
#include "espconnect.h"
#endif
#include "mqtt.h"
#include "sensors.h"
#include "sensor_ble.h"
#include "main.h"
#include "notifier.h"
#include "osinfluxdb.h"
#include "opensprinkler_matter.h"
#include "opensprinkler_rainmaker.h"
#include "ieee802154_config.h"
#if defined(OS_ENABLE_ZIGBEE)
#include "sensor_zigbee.h"
#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
#include "sensor_zigbee_gw.h"
#endif
#endif
#include "psram_utils.h"
#include "matter_ble_optimize.h"
#include "online_update.h"
#include "ui_local.h"
#include "irrigation_ext.h"
#include "loop_guard.h"
#include "loop_prof.h"
#include "eth_w5500.h"
#include "eth_ch390.h"
#if defined(ESP32C5)
#include "esp_chip_info.h"
#endif
#if defined(ESP32)
#include "custom_cert.h"
extern "C" void mbedtls_spiram_allow_internal_reroute(bool enable);
#else
	static inline void mbedtls_spiram_allow_internal_reroute(bool) {}
#endif

#if defined(ARDUINO)
#include <Arduino.h>
#endif

#if defined(ESP32)
	#include <ETH.h>
	#include <SPI.h>
	#include <gpio.h>
	#include <esp_partition.h>
	#include <esp_flash.h>
	#include <hal/spi_types.h>
	#include <esp_flash_spi_init.h>
	#include <esp_wifi.h>
	#include <esp_heap_caps.h>
	#include <esp_heap_trace.h>
#endif

#if defined(ARDUINO)
	#if defined(ESP8266)
		#include <Pinger.h>
		#include <lwip/icmp.h>
		#include <lwip/netif.h>
		#include <lwip/etharp.h>
		//extern "C" struct netif* eagle_lwip_getif (int netif_index);
		Pinger *pinger = NULL;
		ESP8266WebServer *update_server = NULL;
		DNSServer *dns = NULL;
#if OS_ETH_TOE
		ArduinoENC28J60lwIP enc28j60(PIN_ETHER_CS);
		ArduinoWiznet5500lwIP w5500(PIN_ETHER_CS);
		OSCH390lwIP *ch390 = NULL; // CH390 netif, allocated in start_ether() when detected
#else
		ENC28J60lwIP enc28j60(PIN_ETHER_CS); // ENC28J60 lwip for wired Ether
		Wiznet5500lwIP w5500(PIN_ETHER_CS); // W5500 lwip for wired Ether
		OSCH390lwIP *ch390 = NULL; // CH390 netif, allocated in start_ether() when detected
#endif
		OSEthernet eth;
		bool useEth = false; // tracks whether we are using WiFi or wired Ether connection
	#elif defined(ESP32)
		#include <ETH.h>
		#include <SPI.h>
		#include <gpio.h>
		#include <esp_partition.h>
		#include <esp_flash.h>
		#include <hal/spi_types.h>
		#include <esp_flash_spi_init.h>
		#include "Pinger.h"
		Pinger *pinger = NULL;
		WebServer *update_server = NULL;

		DNSServer *dns = NULL;

		OSEthernet eth;
		bool useEth = false; // tracks whether we are using WiFi or wired Ether connection
	#else
		EthernetServer *m_server = NULL;
		EthernetClient *m_client = NULL;
		SdFat sd;	// SD card object
		bool useEth = true;
	#endif
	unsigned long getNtpTime();
#else // header and defs for RPI/Linux
	#include "Pinger.h"
	Pinger *pinger = NULL;
	bool useEth = false;
#endif

#if defined(USE_OTF)
	OTF::OpenThingsFramework *otf = NULL;
#endif

#if defined(USE_SSD1306)
	#if defined(ESP8266) || defined(ESP32)
	static uint16_t led_blink_ms = LED_FAST_BLINK;
	#else
	static uint16_t led_blink_ms = 0;
	#endif
#endif

#define STRINGIFY(x) #x
#define TOSTRING(x) STRINGIFY(x)

const char *user_agent_string = "OpenSprinkler/" TOSTRING(OS_FW_VERSION) "#" TOSTRING(OS_FW_MINOR);

#ifdef ENABLE_DEBUG
static const char* os_state_to_string(uint8_t state) {
	switch(state) {
		case OS_STATE_INITIAL: return "INITIAL";
		case OS_STATE_TRY_CONNECT: return "TRY_CONNECT";
		case OS_STATE_CONNECTING: return "CONNECTING";
		case OS_STATE_WAIT_REBOOT: return "WAIT_REBOOT";
		case OS_STATE_CONNECTED: return "CONNECTED";
		default: return "UNKNOWN";
	}
}

static void debug_os_state_transition(const char* where, uint8_t from_state, uint8_t to_state) {
	DEBUG_PRINTF("[OS_STATE] %s: %s(%u) -> %s(%u)\n",
		where,
		os_state_to_string(from_state), (unsigned)from_state,
		os_state_to_string(to_state), (unsigned)to_state
	);
}
#else
static inline void debug_os_state_transition(const char*, uint8_t, uint8_t) {}
#endif

void manual_start_program(unsigned char, unsigned char, unsigned char, unsigned char usa);
void stop_program(unsigned char);
void remote_http_callback(char*);

// Small variations have been added to the timing values below
// to minimize conflicting events
#define NTP_SYNC_INTERVAL       86413L  // NTP sync interval (in seconds)
#define ARP_REQUEST_INTERVAL    5       // ARP request interval (in seconds)
#define CHECK_NETWORK_INTERVAL  601     // Network checking timeout (in seconds)
#define CHECK_WEATHER_TIMEOUT   21613L  // Weather check interval (in seconds)
#define CHECK_WEATHER_FAIL_RETRY 907L   // Retry interval after a failed/timed-out weather check (in seconds, ~15min)
#define CHECK_WEATHER_SUCCESS_TIMEOUT 86400L // Weather check success interval (in seconds)
#define LCD_BACKLIGHT_TIMEOUT     15    // LCD backlight timeout (in seconds))
#define PING_TIMEOUT              200   // Ping test timeout (in ms)
#define UI_STATE_MACHINE_INTERVAL 50    // how often does ui_state_machine run (in ms)
#define CLIENT_READ_TIMEOUT       5     // client read timeout (in seconds)
#define DHCP_CHECKLEASE_INTERVAL  3600L // DHCP check lease interval (in seconds)
#define FLOWPOLL_INTERVAL         5     // flow poll interval (in milli-seconds)
#define CURRPOLL_INTERVAL         20    // current poll interval while stations run (in milli-seconds)
#define CURRPOLL_IDLE_INTERVAL  1000    // idle: baseline only; one C5 reading blocks the loop for 20 ms
#define OVERCURRENT_CONSEC_COUNT   3    // consecutive above-threshold readings before triggering system overcurrent

// ====== PSRAM-aware buffer allocation (8MB PSRAM available) ======
OpenSprinkler os; // OpenSprinkler object
ProgramData pd;   // ProgramData object
NotifQueue notif; // NotifQueue object

/* ====== Robert Hillman (RAH)'s implementation of flow sensor ======
 * flow_begin - time when valve turns on
 * flow_start - time when flow starts being measured (i.e. 2 mins after flow_begin approx
 * flow_stop - time when valve turns off (last rising edge pulse detected before off)
 * flow_gallons - total # of gallons+1 from flow_start to flow_stop
 * flow_last_gpm - last flow rate measured (averaged over flow_gallons) from last valve stopped (used to write to log file). */
ulong flow_begin, flow_start, flow_stop, flow_gallons, flow_rt_reset, last_flow_rt;
volatile ulong flow_count = 0;

/** Flow pulse counter persistence across reboots. flow_count lives in RAM, so
 *  every restart began at 0 and the pulse water meter sensor (type 97) lost the
 *  pulses since its previous read; with a 24 h interval that was most of the day
 *  (ticket 8V1-8LT-M81W). The counter is checkpointed to FLOWCNT_FILENAME before
 *  a software reboot (reboot_dev()), at the end of every watering cycle (when the
 *  flow log entry is written) and after every read of a type-97 sensor. do_setup()
 *  restores it and keeps the file, so a power cut (e.g. a nightly timer switch)
 *  loses only the pulses after the last checkpoint instead of everything since
 *  the sensor's last read. flow_count_restored tells the sensor that the counter
 *  is continuous with its stored baseline. A missing or corrupt file falls back
 *  to counting from 0 as before. */
struct FlowCountRecord { uint32_t magic; uint32_t count; };
#define FLOWCNT_MAGIC 0x464C4F57UL  // "FLOW"
bool flow_count_restored = false;
static uint32_t flow_count_persisted = 0xFFFFFFFFUL; // last value written (sentinel: none yet)

void flow_count_persist() {
	FlowCountRecord rec = { FLOWCNT_MAGIC, (uint32_t)flow_count };
	if (rec.count == flow_count_persisted) return; // nothing new, spare the flash
	file_write_block(FLOWCNT_FILENAME, &rec, 0, sizeof(rec));
	flow_count_persisted = rec.count;
}

static void flow_count_restore() {
	if (!file_exists(FLOWCNT_FILENAME)) return;
	FlowCountRecord rec = { 0, 0 };
	file_read_block(FLOWCNT_FILENAME, &rec, 0, sizeof(rec));
	if (rec.magic != FLOWCNT_MAGIC) { remove_file(FLOWCNT_FILENAME); return; }
	flow_count = rec.count;
	flow_count_persisted = rec.count;
	flow_count_restored = true;
	DEBUG_PRINTF("[FLOW] pulse counter restored after reboot: %lu\n", (ulong)flow_count);
}
unsigned char prev_flow_state = HIGH;
float flow_last_gpm=0;
/** Metered volume of the station run that ended last (pulses * volume per pulse,
 *  whole run including the pipe fill phase), 0 if the run was not metered. It is
 *  written to the station log record next to the flow rate. */
float flow_last_volume=0;
// Pulses and start time of the current station run. The RAH measurement above
// ignores the first 90 s of a run (pipe fill); runs shorter than that always
// logged 0 L/min (ticket 6RM-3W9-ATH4). When that window yields fewer than two
// pulses, the rate is derived from all pulses of the run instead.
static uint32_t flow_run_pulses = 0;
static ulong    flow_run_start_ms = 0;
int32_t flow_rt_period = -1;
int16_t flow_sid = -1; // current flow sensor station id, -1 means not set
// Per-station flags, indexed directly by station id (sid). One byte per station.
static uint8_t station_log_written_on_handoff[MAX_NUM_STATIONS] = {0};
uint32_t reboot_timer = 0;
unsigned char curr_alert_sid = 0;
uint32_t ping_ok = 0;
static ulong last_netcheck_ms = 0;  // millis() of the last scheduled network check

// Keep the first seconds after boot free of the TLS-heavy email/push sends. On
// the RAM-constrained ESP32-C5 zigbee build those sends spike internal heap to
// near-zero, which blocks the web server exactly during the post-reboot window
// when the user needs to reach the device. Queued notifications simply wait and
// flush once this quiet window has elapsed.
#ifndef NOTIF_BOOT_QUIET_MS
#define NOTIF_BOOT_QUIET_MS 60000
#endif

// Flow anomaly detection state
static ulong noflow_check_time = 0;       // millis timestamp when to check for no-flow
static ulong noflow_flow_snapshot = 0;     // flow_count baseline at station start
static int16_t noflow_check_sid = -1;      // station being monitored for no-flow
static ulong pipeburst_check_time = 0;    // millis timestamp when to check for pipe burst
static ulong pipeburst_flow_snapshot = 0; // flow_count baseline when all stations off
#define FLOW_ANOMALY_DELAY_MS 10000       // 10 seconds delay for both checks
#define FLOW_ALERT_EVAL_DELAY_MS 180000   // evaluate high-flow alert after 3 minutes runtime
static ulong flow_alert_check_time = 0;    // millis timestamp for high-flow alert evaluation
static int16_t flow_alert_check_sid = -1;  // station being monitored for high-flow alert
static uint8_t flow_alert_sent[MAX_NUM_STATIONS] = {0};

static bool get_flow_alert_setpoint(unsigned char sid, float *setpoint_out) {
	if (!setpoint_out || sid >= MAX_NUM_STATIONS) return false;

	uint16_t fasp = os.get_flow_alert_setpoint(sid);
	if (fasp > 0) {
		*setpoint_out = (float)fasp / 100.0f;
		return true;
	}

	char station_name[STATION_NAME_SIZE];
	os.get_station_name(sid, station_name);
	const size_t len = strlen(station_name);
	if (len < 5) return false;

	const char *suffix = station_name + len - 5;
	char *endptr = NULL;
	double parsed = strtod(suffix, &endptr);
	if (endptr == suffix || parsed <= 0.0) return false;

	*setpoint_out = (float)parsed;
	return true;
}

static bool flow_alert_exceeded(unsigned char sid, float flow_pulse_per_min) {
	if (flow_pulse_per_min <= 0.0f) return false;

	float setpoint = 0.0f;
	if (!get_flow_alert_setpoint(sid, &setpoint)) return false;

	float flow_rate = flow_pulse_per_min * os.get_flow_volume_per_pulse();
	return flow_rate > setpoint;
}

static inline void update_station_flow_average(unsigned char sid, float flow_last_pulse_per_min, float flow_volume_per_pulse) {
	if (flow_last_pulse_per_min <= 0.0f || sid >= MAX_NUM_STATIONS) return;
#if defined(OS_ENABLE_IRRIGATION_EXT)
	if (irrig_leak_skip_learning(sid)) return; // run ended with a flow alarm: do not learn its flow
#endif

	uint16_t avg_flow = (uint16_t)(flow_last_pulse_per_min * flow_volume_per_pulse * 100.0f);
	uint16_t current = os.get_flow_avg_value(sid);
	if (current == 0) {
		os.set_flow_avg_value(sid, avg_flow);
	} else {
		os.set_flow_avg_value(sid, (uint16_t)((current + avg_flow) / 2));
	}
}

#if defined(ESP32)
static void flow_update_input_mode() {
	bool want_flow = (os.iopts[IOPT_SENSOR1_TYPE] == SENSOR_TYPE_FLOW);
	static bool flow_input_configured = false;
	if (want_flow == flow_input_configured) return;

	if (want_flow) {
		DEBUG_PRINTLN(F("[FLOW-INPUT-MODE]Configuring flow sensor pin GPIO12"));
		pinMode(PIN_SENSOR1, INPUT_PULLUP);
		prev_flow_state = HIGH;
		flow_input_configured = true;
	} else {
		DEBUG_PRINTLN(F("[FLOW-INPUT-MODE]De-configuring flow sensor"));
		flow_input_configured = false;
	}
}
#else
static inline void flow_update_input_mode() {}
#endif

static void flow_update_timeout(ulong curr) {
	if (flow_rt_reset && curr > flow_rt_reset) {
		os.flowcount_rt = 0;
		flow_rt_period = -1;
		flow_rt_reset = 0;
	}
}

static void flow_process_pulses(ulong curr, uint32_t pulses) {
	if (!pulses) return;

	if (flow_rt_period < 0) {
		last_flow_rt = curr;
		flow_rt_period = 0; // Transition to 0 to seed the first pulse!
	}

	flow_count += pulses;
	flow_run_pulses += pulses;

	/* RAH implementation of flow sensor */
	if (flow_start == 0) {
		flow_gallons = 0;
		flow_start = curr;
	}

	if ((curr-flow_start)<90000) {
		flow_gallons=0;
	} else if (flow_gallons==1) {
		flow_begin = curr;
	}

	ulong elapsed = curr - last_flow_rt;
	ulong curr_period = (elapsed > 0) ? (elapsed / pulses) : 0;
	if (curr_period == 0 && elapsed > 0) curr_period = 1;

	if (curr_period > 0) {
		if (flow_rt_period > 0) {
			flow_rt_period = (curr_period  / 5 + flow_rt_period * 4 / 5);
		} else {
			flow_rt_period = curr_period;
		}
	}

	if (flow_rt_period > 0) {
		os.flowcount_rt = (ulong) (FLOWCOUNT_RT_WINDOW * 1000L / flow_rt_period);
		flow_rt_reset = curr + max((ulong)(flow_rt_period * 10), 10000UL); // Keep flow rate for at least 10 seconds to allow the UI to display it
	} else {
		os.flowcount_rt = 0;
		flow_rt_reset = 0;
	}

	last_flow_rt = curr;
	flow_stop = curr;
	flow_gallons += pulses;
	/* End of RAH implementation of flow sensor */
}

void flow_poll() {
	ulong curr = millis();
	flow_update_timeout(curr);

	#if defined(ESP8266) || defined(ESP32)
	if(os.hw_rev>=2) {
		pinMode(PIN_SENSOR1, INPUT_PULLUP);
	}
	#endif

	unsigned char curr_flow_state = digitalReadExt(PIN_SENSOR1);

	// Implement software debounce
	static ulong last_pulse_time = 0;
	if((!prev_flow_state) || curr_flow_state) { // only record on falling edge
		prev_flow_state = curr_flow_state;
		return;
	}
	prev_flow_state = curr_flow_state;

	// 40ms software debounce to reject contact bounces and RF glitches
	if (curr - last_pulse_time < 40) {
		return;
	}
	last_pulse_time = curr;

	DEBUG_PRINTF("[FLOW-POLL] Pulse detected! flow_count=%lu\n", flow_count + 1);
	flow_process_pulses(curr, 1);
}

#if defined(USE_DISPLAY)
// ====== UI defines ======
// NOTE: Initialized arrays cannot use EXT_RAM_BSS_ATTR (BSS = zero-init only)
static char ui_anim_chars[3] = {'.', 'o', 'O'};

#define UI_STATE_DEFAULT   0
#define UI_STATE_DISP_IP   1
#define UI_STATE_DISP_GW   2
#define UI_STATE_RUNPROG   3

static unsigned char ui_state = UI_STATE_DEFAULT;
static unsigned char ui_state_runprog = 0;

bool ui_confirm(PGM_P str) {
	os.lcd_print_line_clear_pgm(str, 0);
	os.lcd_print_line_clear_pgm(PSTR("(B1:No, B3:Yes)"), 1);
	unsigned char button;
	ulong start = millis();
	do {
		button = os.button_read(BUTTON_WAIT_NONE);
		if((button&BUTTON_MASK)==BUTTON_3 && (button&BUTTON_FLAG_DOWN)) return true;
		if((button&BUTTON_MASK)==BUTTON_1 && (button&BUTTON_FLAG_DOWN)) return false;
		delay(10);
	} while(millis() - start < 2500);
	return false;
}

void ui_state_machine() {
	// to avoid ui_state_machine taking too much computation time
	// we run it only every UI_STATE_MACHINE_INTERVAL ms
	static uint32_t last_usm = 0;
	if(millis() - last_usm <= UI_STATE_MACHINE_INTERVAL) { return; }
	last_usm = millis();

#if defined(USE_SSD1306)
	// process screen led
	static ulong led_toggle_prev = 0;
	if(led_blink_ms) {
		ulong tm = millis();
		if(tm - led_toggle_prev > led_blink_ms) { // overflow proof timeout
			os.toggle_screen_led();
			led_toggle_prev = tm;
		}
	}
#endif

	if (!os.button_timeout) {
		os.lcd_set_brightness(0);
		ui_state = UI_STATE_DEFAULT;  // also recover to default state
	}

	// read button, if something is pressed, wait till release
	unsigned char button = os.button_read(BUTTON_WAIT_HOLD);

	if (button & BUTTON_FLAG_DOWN) {  // repond only to button down events
		os.button_timeout = LCD_BACKLIGHT_TIMEOUT;
		os.lcd_set_brightness(1);
	} else {
		return;
	}

	switch(ui_state) {
	case UI_STATE_DEFAULT:
		switch (button & BUTTON_MASK) {
		case BUTTON_1:
			if (button & BUTTON_FLAG_HOLD) {  // holding B1
				if (digitalReadExt(PIN_BUTTON_3)==0) { // if B3 is pressed while holding B1, run a short test (internal test)
					if(!ui_confirm(PSTR("Start 2s test?"))) {ui_state = UI_STATE_DEFAULT; break;}
					manual_start_program(255, 0, QUEUE_OPTION_REPLACE);
				} else if (digitalReadExt(PIN_BUTTON_2)==0) { // if B2 is pressed while holding B1, display gateway IP
					#if defined(USE_SSD1306)
						os.lcd.setAutoDisplay(false);
					#endif
					os.lcd.clear(0, 1);
					os.lcd.setCursor(0, 0);
					#if defined(ARDUINO)
					#if defined(ESP8266) || defined(ESP32)
					if (useEth) { os.lcd.print(eth.gatewayIP()); }
					else { os.lcd.print(WiFi.gatewayIP()); }
					#else
					{ os.lcd.print(Ethernet.gatewayIP()); }
					#endif
					#else
					route_t route = get_route();
					char str[INET_ADDRSTRLEN];

					inet_ntop(AF_INET, &(route.gateway), str, INET_ADDRSTRLEN);
					os.lcd.print(str);
					#endif
					os.lcd.setCursor(0, 1);
					os.lcd_print_pgm(PSTR("(gwip)"));
					ui_state = UI_STATE_DISP_IP;
					#if defined(USE_SSD1306)
						os.lcd.display();
						os.lcd.setAutoDisplay(true);
					#endif
				} else {  // if no other button is clicked, stop all zones
					if(!ui_confirm(PSTR("Stop all zones?"))) {ui_state = UI_STATE_DEFAULT; break;}
					reset_all_stations();
				}
			} else {  // clicking B1: display device IP and port
				#if defined(USE_SSD1306)
					os.lcd.setAutoDisplay(false);
				#endif
				os.lcd.clear(0, 1);
				os.lcd.setCursor(0, 0);
				#if defined(ARDUINO)
				#if defined(ESP8266) || defined(ESP32)
				if (useEth) { os.lcd.print(eth.localIP()); }
				else {
					// In pure AP mode, localIP() can be 0.0.0.0; show the AP interface IP instead.
					uint8_t mode = (uint8_t)WiFi.getMode();
					#if defined(ESP32)
					if (mode == WIFI_MODE_AP || mode == WIFI_MODE_APSTA) {
						os.lcd.print(WiFi.softAPIP());
					} else {
						os.lcd.print(WiFi.localIP());
					}
					#else
					if (mode == WIFI_AP || mode == WIFI_AP_STA) {
						os.lcd.print(WiFi.softAPIP());
					} else {
						os.lcd.print(WiFi.localIP());
					}
					#endif
				}
				#else
				{ os.lcd.print(Ethernet.localIP()); }
				#endif
				#else
				route_t route = get_route();
				char str[INET_ADDRSTRLEN];
				in_addr_t ip = get_ip_address(route.iface);

				inet_ntop(AF_INET, &ip, str, INET_ADDRSTRLEN);
				os.lcd.print(str);
				#endif
				os.lcd.setCursor(0, 1);
				os.lcd_print_pgm(PSTR(":"));
				uint16_t httpport = (uint16_t)(os.iopts[IOPT_HTTPPORT_1]<<8) + (uint16_t)os.iopts[IOPT_HTTPPORT_0];
				os.lcd.print(httpport);
				os.lcd_print_pgm(PSTR(" (ip:port)"));
				#if defined(USE_OTF)
					os.lcd.setCursor(0, 2);
					os.lcd_print_pgm(PSTR("OTC:"));
					switch(otf->getCloudStatus()) {
						case OTF::NOT_ENABLED:
							os.lcd_print_pgm(PSTR(" not enabled"));
							break;
						case OTF::UNABLE_TO_CONNECT:
							os.lcd_print_pgm(PSTR("connecting.."));
							break;
						case OTF::DISCONNECTED:
							os.lcd_print_pgm(PSTR("disconnected"));
							break;
						case OTF::CONNECTED:
							os.lcd_print_pgm(PSTR(" Connected"));
							break;
					}
				#endif

				ui_state = UI_STATE_DISP_IP;
				#if defined(USE_SSD1306)
					os.lcd.display();
					os.lcd.setAutoDisplay(true);
				#endif
			}
			break;
		case BUTTON_2:
			if (button & BUTTON_FLAG_HOLD) {  // holding B2
				if (digitalReadExt(PIN_BUTTON_1)==0) { // if B1 is pressed while holding B2, display external IP
					os.lcd_print_ip((unsigned char*)(&os.nvdata.external_ip), 1);
					os.lcd.setCursor(0, 1);
					os.lcd_print_pgm(PSTR("(eip)"));
					ui_state = UI_STATE_DISP_IP;
				} else if (digitalReadExt(PIN_BUTTON_3)==0) {  // if B3 is pressed while holding B2, display last successful weather call
					//os.lcd.clear(0, 1);
					os.lcd_print_time(os.checkwt_success_lasttime);
					os.lcd.setCursor(0, 1);
					os.lcd_print_pgm(PSTR("(lswc)"));
					ui_state = UI_STATE_DISP_IP;
				} else {  // if no other button is clicked, reboot
					if(!ui_confirm(PSTR("Reboot device?"))) {ui_state = UI_STATE_DEFAULT; break;}
					os.reboot_dev(REBOOT_CAUSE_BUTTON);
				}
			} else {  // clicking B2: display MAC
				os.lcd.clear(0, 1);
				unsigned char mac[6];
				os.load_hardware_mac(mac, useEth);
				os.lcd_print_mac(mac);
				ui_state = UI_STATE_DISP_GW;
			}
			break;
		case BUTTON_3:
			if (button & BUTTON_FLAG_HOLD) {  // holding B3
				if (digitalReadExt(PIN_BUTTON_1)==0) {  // if B1 is pressed while holding B3, display up time
					os.lcd_print_time(os.powerup_lasttime);
					os.lcd.setCursor(0, 1);
					os.lcd_print_pgm(PSTR("(lupt) cause:"));
					os.lcd.print(os.last_reboot_cause);
					ui_state = UI_STATE_DISP_IP;
				} else if(digitalReadExt(PIN_BUTTON_2)==0) {  // if B2 is pressed while holding B3, reset to AP and reboot
					#if defined(ESP8266) || defined(ESP32)
					if(!ui_confirm(PSTR("Reset to AP?"))) {ui_state = UI_STATE_DEFAULT; break;}
					os.reset_to_ap();
					#endif
				} else {  // if no other button is clicked, go to Run Program main menu
					os.lcd_print_line_clear_pgm(PSTR("Run a Program:"), 0);
					os.lcd_print_line_clear_pgm(PSTR("Click B3 to list"), 1);
					ui_state = UI_STATE_RUNPROG;
				}
			} else {  // clicking B3: switch board display (cycle through master and all extension boards)
				os.status.display_board = (os.status.display_board + 1) % (os.nboards);
			}
			break;
		}
		break;
	case UI_STATE_DISP_IP:
	case UI_STATE_DISP_GW:
		ui_state = UI_STATE_DEFAULT;
		break;
	case UI_STATE_RUNPROG:
		if ((button & BUTTON_MASK)==BUTTON_3) {
			if (button & BUTTON_FLAG_HOLD) {
				// start
				manual_start_program(ui_state_runprog, 255, QUEUE_OPTION_INSERT_FRONT);
				ui_state = UI_STATE_DEFAULT;
			} else {
				ui_state_runprog = (ui_state_runprog+1) % (pd.nprograms+1);
				os.lcd_print_line_clear_pgm(PSTR("Hold B3 to start"), 0);
				if(ui_state_runprog > 0) {
					ProgramStruct prog;
					pd.read(ui_state_runprog-1, &prog);
					os.lcd_print_line_clear_pgm(PSTR(" "), 1);
					os.lcd.setCursor(0, 1);
					os.lcd.print((int)ui_state_runprog);
					os.lcd_print_pgm(PSTR(". "));
					os.lcd.print(prog.name);
				} else {
					os.lcd_print_line_clear_pgm(PSTR("0. Test (1 min)"), 1);
				}
			}
		}
		break;
	}
}
#endif


// ======================
// Setup Function
// ======================
#if defined(ARDUINO)
void do_setup() {

	DEBUG_BEGIN(115200);
	DEBUG_PRINTLN(F("started"));


#if defined(ESP32C5)
	DEBUG_PRINTLN(F("\n============================================"));
#if defined(ENABLE_MATTER)
	DEBUG_PRINTF("  OpenSprinkler MATTER  FW %d.%d\n", OS_FW_VERSION, OS_FW_MINOR);
#elif defined(OS_ENABLE_ZIGBEE)
	DEBUG_PRINTF("  OpenSprinkler ZIGBEE  FW %d.%d\n", OS_FW_VERSION, OS_FW_MINOR);
#else
	DEBUG_PRINTF("  OpenSprinkler ESP32-C5  FW %d.%d\n", OS_FW_VERSION, OS_FW_MINOR);
#endif
	DEBUG_PRINTLN(F("============================================"));

	// --- ESP32-C5 silicon revision detection -------------------------------
	// The pre-compiled framework libs are built with CONFIG_ESP32C5_REV_MIN_100
	// (min v1.0) .. CONFIG_ESP32C5_REV_MAX_FULL=199 (max v1.99). A single binary
	// therefore boots on every C5 silicon revision from v1.0 up to v1.x.
	// IMPORTANT: do NOT raise MIN_REV (e.g. to 102) or the bootloader would
	// refuse to start on older v1.0 chips -> that would break compatibility.
	//
	// The PSRAM "dummy cacheline" MSPI memory-barrier workaround is only
	// *needed* on silicon < v1.02. On v1.02+ (e.g. the v1.3 R8M8 module) the
	// fix is in hardware; the software workaround is still compiled in (it is
	// gated on MIN_REV, not the runtime rev) but is inert/harmless.
	{
		esp_chip_info_t ci = {};
		esp_chip_info(&ci);
		unsigned rev_full = ci.revision;      // major*100 + minor (IDF 5.x)
		os.hw_chip_rev = (uint16_t)rev_full;
		DEBUG_PRINTF("  Silicon rev: v%u.%02u (rev_full=%u)\n",
			rev_full / 100, rev_full % 100, rev_full);
		if (rev_full >= 102) {
			DEBUG_PRINTLN(F("  PSRAM MSPI-MB fix in HW (SW workaround inert)"));
		} else {
			DEBUG_PRINTLN(F("  PSRAM MSPI-MB SW workaround active (<v1.02)"));
		}
	}
#endif

#if defined(ESP32)
// PSRAM malloc threshold set in psram_utils.cpp init_psram_buffers()
        // Uses CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL (4096) to keep WiFi/DMA in internal RAM
	
	DEBUG_PRINT(F("I2C SDA: "));
	DEBUG_PRINTLN(SDA);
	DEBUG_PRINT(F("I2C SCL: "));
	DEBUG_PRINTLN(SCL);
	
	// Initialize PSRAM-based buffers early
	init_psram_buffers();
	log_heap_snapshot("after init_psram_buffers");
	
	// Initialize mbedTLS to use PSRAM for SSL/TLS buffers
	// CRITICAL: Must be called before any HTTPS connections!
	init_mbedtls_psram_allocator();
	
	#if defined(ENABLE_MATTER) || defined(OS_ENABLE_BLE)
	// Log memory optimization configuration
	log_matter_ble_memory_optimization();
	#endif

	#if defined(ESP32C5)
  	// Detect Ethernet mode: WiFi is off, Zigbee/BLE get permanent priority
	#endif

#endif

	/* Clear WDT reset flag. */
#if defined(ESP8266) || defined(ESP32)
	WiFi.persistent(false);
	led_blink_ms = LED_FAST_BLINK;
	
	#if defined(ESP32)
	// Setup WiFi event handler for better connection monitoring
	WiFi.onEvent([](WiFiEvent_t event, WiFiEventInfo_t info) {
		switch(event) {
			case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
				DEBUG_PRINTLN(F("[WiFi-Event] Disconnected from WiFi"));
				// Auto-reconnect is enabled in start_network_sta()
				break;
			case ARDUINO_EVENT_WIFI_STA_CONNECTED:
				DEBUG_PRINTLN(F("[WiFi-Event] Connected to WiFi"));
				break;
			case ARDUINO_EVENT_WIFI_STA_GOT_IP:
				DEBUG_PRINTF("[WiFi-Event] Got IP: %s\n", WiFi.localIP().toString().c_str());
				break;
			case ARDUINO_EVENT_WIFI_STA_LOST_IP:
				DEBUG_PRINTLN(F("[WiFi-Event] Lost IP address"));
				break;
			default:
				break;
		}
	});
	#endif
#else
	MCUSR &= ~(1<<WDRF);
#endif

#if defined(ESP32)
	init_external_flash(); // initialize external flash
	log_heap_snapshot("after init_external_flash");
#endif

	// os.mqtt.init(); MOVED TO LAZY INIT
	// os.status.req_mqtt_restart = true;

	os.begin();          // OpenSprinkler init
	log_heap_snapshot("after os.begin");
	os.options_setup();  // Setup options
	log_heap_snapshot("after options_setup");
	loop_guard_init();   // after options_setup: may override last_reboot_cause
	flow_count_restore(); // pulse water meter: continue counting after a reboot/power cut
	os.mwdata_load();    // Load monthly water usage data
	ui_local_init();     // on-device web UI: pick the installed version, migrate the source option

	#if defined(ESP8266)
	// Restore password/WiFi settings after OTA reboot if a restore marker exists.
	online_update_resume();
	#endif


#if defined(ESP32C5)
	// Load IEEE 802.15.4 radio mode (disabled/matter/zigbee_gw/zigbee_client)
	// Must be called before any Matter or Zigbee initialization
	ieee802154_config_init();
#endif

#if defined(ESP8266)
	os.setup_pd_voltage();
#endif
	pd.init();           // ProgramData init

	// set time using RTC if it exists
	if(RTC.exists())	setTime(RTC.get());
	os.lcd_print_time(os.now_tz());  // display time to LCD
	os.powerup_lasttime = os.now_tz();

#if defined(OS_AVR)
	// enable WDT
	/* In order to change WDE or the prescaler, we need to
	 * set WDCE (This will allow updates for 4 clock cycles).
	 */
	WDTCSR |= (1<<WDCE) | (1<<WDE);
	/* set new watchdog timeout prescaler value */
	WDTCSR = 1<<WDP3 | 1<<WDP0;  // 8.0 seconds
	/* Enable the WD interrupt (note no reset). */
	WDTCSR |= _BV(WDIE);
#endif
	if (os.start_network()) {  // initialize network
		os.status.network_fails = 0;
	} else {
		os.status.network_fails = 1;
	}
	log_heap_snapshot("after start_network");

	os.status.req_network = 0;
	os.status.req_ntpsync = 1;

	os.apply_all_station_bits(); // reset station bits

	// because at reboot we don't know if special stations
	// are in OFF state, here we explicitly turn them off
	for(unsigned char sid=0;sid<os.nstations;sid++) {
		os.switch_special_station(sid, 0);
	}

	os.mqtt.init();
	os.status.req_mqtt_restart = true;

	os.button_timeout = LCD_BACKLIGHT_TIMEOUT;

	// Initialize legacy sensor API (for prog_adjust, monitors, MQTT subscriptions)
	sensor_api_init(true);
#if defined(OS_ENABLE_IRRIGATION_EXT)
	irrig_ext_init();
#endif
	log_heap_snapshot("after sensor_api_init");

	#if defined(ESP32)
	// Resume two-phase OTA if a continuation file exists from phase 1
	online_update_resume();
	#endif

	#if defined(OS_ENABLE_ZIGBEE)
	// In ZigBee Client mode: automatically start network search on boot
	if (!online_update_in_progress() && ieee802154_is_zigbee_client() && sensor_zigbee_ensure_started()) {
		sensor_zigbee_open_network(60);
		DEBUG_PRINTLN(F("[ZigBee] Auto-join started on boot (60 s)"));
	}
	#endif
}


// Arduino software reset function
void(* sysReset) (void) = 0;

#if defined(OS_AVR)
volatile unsigned char wdt_timeout = 0;
/** WDT interrupt service routine */
ISR(WDT_vect)
{
	wdt_timeout += 1;
	// this isr is called every 8 seconds
	if (wdt_timeout > 15) {
		// reset after 120 seconds of timeout
		sysReset();
	}
}
#endif

#else
void initialize_otf();

void do_setup() {
	initialiseEpoch();   // initialize time reference for millis() and micros()
	os.begin();          // OpenSprinkler init
	os.options_setup();  // Setup options
	flow_count_restore(); // pulse water meter: continue counting after a reboot/power cut
	os.mwdata_load();    // Load monthly water usage data
	ui_local_init();     // on-device web UI: pick the installed version, migrate the source option

	pd.init();           // ProgramData init

	if (os.start_network()) {  // initialize network
		DEBUG_PRINTLN(F("network established."));
		os.status.network_fails = 0;
	} else {
		DEBUG_PRINTLN(F("network failed."));
		os.status.network_fails = 1;
	}
	os.status.req_network = 0;

	// because at reboot we don't know if special stations
	// are in OFF state, here we explicitly turn them off
	for(unsigned char sid=0;sid<os.nstations;sid++) {
		os.switch_special_station(sid, 0);
	}

	os.mqtt.init();
	os.status.req_mqtt_restart = true;

	// Initialize legacy sensor API (for prog_adjust, monitors, MQTT subscriptions)
	sensor_api_init(true);
#if defined(OS_ENABLE_IRRIGATION_EXT)
	irrig_ext_init();
#endif

	initialize_otf();
	// Delayed initialization: sensor_api_connect at 10s, matter_init at 15s
	// This prevents boot-time conflicts between Zigbee, BLE, and Matter stacks
	DEBUG_PRINTLN(F("Delaying sensor_api_connect and matter_init for stack stabilization"));
}

#endif

void turn_on_station(unsigned char sid, ulong duration);
static void check_network();
void check_weather();
static bool process_special_program_command(const char*, uint32_t curr_time);
static void perform_ntp_sync();

#if defined(ESP32)
static bool wifi_reconnect_throttled(const char* reason, unsigned long min_interval_ms) {
	if (useEth || os.get_wifi_mode() != WIFI_MODE_STA) return false;

	wl_status_t st = WiFi.status();
	if (st == WL_CONNECTED) return false;

	static unsigned long last_reconnect_ms = 0;
	unsigned long now = millis();
	if ((long)(now - last_reconnect_ms) < (long)min_interval_ms) {
		return false;
	}

	// Avoid reconnect storms while association/auth is already in progress.
	if (st == WL_IDLE_STATUS) {
		return false;
	}

	last_reconnect_ms = now;
	DEBUG_PRINTF("[WIFI] reconnect (%s), status=%d\n", reason, (int)st);
	WiFi.setAutoReconnect(true);
	WiFi.reconnect();
	return true;
}
#endif

#if defined(ESP8266) || defined(ESP32)
bool delete_log_oldest();
void start_server_ap();
void start_server_client();
// NOTE: Ticker cannot use EXT_RAM_BSS_ATTR - has internal function pointers
static Ticker reboot_ticker;

void reboot_in(uint32_t ms, uint8_t cause) {
	if(os.state != OS_STATE_WAIT_REBOOT) {
		if(cause) {
			os.nvdata.reboot_cause = cause;
			os.nvdata_save();
		}
		uint8_t prev_state = os.state;
		os.state = OS_STATE_WAIT_REBOOT;
		debug_os_state_transition("reboot_in", prev_state, os.state);
		DEBUG_PRINTF("[OS_STATE] reboot_in: in %lu ms\n", (unsigned long)ms);
		DEBUG_PRINTLN(F("Prepare to restart..."));
		#if defined(ESP8266)
		reboot_ticker.once_ms(ms, ESP.restart);
		#else
		reboot_ticker.once_ms(ms, [](){
			digitalWrite(18, LOW); // set BOOT_CONTROL_PIN low to allow normal boot
			delay(50);
			ESP.restart();
		});
		#endif
	}
}

void reboot_in(uint32_t ms) {
	reboot_in(ms, REBOOT_CAUSE_RESET);
}
#elif !defined(OSPI)
void handle_web_request(char *p);
#endif

ulong currpoll_timeout = 0;
void overcurrent_monitor() {
#if defined(ARDUINO)
	// If a zone is turning on, do immediate overcurrent monitoring here for ~50ms
	if (curr_alert_sid) {
		int16_t imax = os.get_imax();
		if(imax > 0) { // disable overcurrent checking if imax==0
			imax += OVERCURRENT_INRUSH_EXTRA; // extra margin for inrush current
			time_os_t tn = os.now_tz();
			unsigned char sid = curr_alert_sid - 1;
			uint8_t consec = 0;
			uint16_t peak = 0;
			for(unsigned char i = 0; i < 10; i++) {
				uint16_t curr = os.read_current();
				// subtract baseline to get valve-only current
				int16_t vcurr = (os.baseline_current > 0) ? ((int16_t)curr - (int16_t)os.baseline_current) : (int16_t)curr;
				if(vcurr < 0) vcurr = 0;
				if(vcurr > (int16_t)imax) {
					if((uint16_t)vcurr > peak) peak = (uint16_t)vcurr;
					consec++;
					if(consec >= 2) { // require 2 consecutive readings to avoid ADC spikes
						turn_off_running_station_immediate(sid, tn);
						notif.add(NOTIFY_CURR_ALERT, sid, peak, CURR_ALERT_TYPE_OVER_STATION);
						os.status.overcurrent_sid = curr_alert_sid;
						os.status.overcurrent_ma = peak;
						currpoll_timeout += 1000; // delay currpoll_timeout by 1 second to give time for solenoid to reset
						break;
					}
					delay(5);
				} else {
					consec = 0;
					peak = 0;
					delay(5);
				}
			}
		}
		curr_alert_sid = 0;
	}
#endif
}

// Gratuitous ARP task for ESP8266 lwIP
#if defined(ESP8266)
void gratuitousARPTask() {
	if (!useEth && os.get_wifi_mode()!=WIFI_MODE_STA) return;
	// netif_list holds every lwIP interface the SDK ever registered: the WiFi
	// STA/AP netifs (still listed with 0.0.0.0 after WiFi.mode(WIFI_OFF) in
	// Ethernet mode) and the W5500/ENC28J60 netif (present before DHCP has
	// finished). etharp_gratuitous() on such an interface emits an ARP request
	// for 0.0.0.0 or hands a frame to a dead link output, so only announce on
	// interfaces that are ARP-capable, administratively up and hold an IPv4.
	for (netif *n = netif_list; n; n = n->next) {
		if (!(n->flags & NETIF_FLAG_ETHARP)) continue;
		if (!netif_is_up(n)) continue;
		if (ip4_addr_isany_val(*netif_ip4_addr(n))) continue;
		etharp_gratuitous(n);
	}
}
#endif

/** Main Loop */
#if defined(ESP32)
/** update_server (port 8080: /update, /uf, setup pages) costs ~0.5 ms per
 *  handleClient() even when nobody is connected (accept() on the listening
 *  socket). Without a client poll it every UPDSRV_IDLE_POLL_MS; with a client
 *  (upload in progress, keep-alive) on every pass as before. */
#define UPDSRV_IDLE_POLL_MS 20
static void update_server_poll() {
	if (!update_server) return;
	static uint32_t last = 0;
	uint32_t now = millis();
	if (update_server->client().connected() || (uint32_t)(now - last) >= UPDSRV_IDLE_POLL_MS) {
		last = now;
		update_server->handleClient();
	}
}
#endif

void do_loop()
{
	loop_guard_beat();
	LOOP_PROF_BEGIN();
	eth_w5500_loop(); // ESP32: executes a pending Ethernet recovery
#if defined(ESP8266)
	// CH390: 1 Hz register check; after a MAC re-initialisation the MQTT session is stale.
	if (eth_ch390_loop()) os.status.req_mqtt_restart = true;
#endif
	LOOP_PROF_MARK(LPS_ETH);

	#if defined(ARDUINOOTA)
	handle_arduino_ota();
	#endif

	// ====== Periodic memory debug output (once per minute) ======
	#if defined(ENABLE_DEBUG) && defined(ESP32)
	static ulong last_mem_print = 0;
	ulong now_ms = millis();
	if (now_ms - last_mem_print >= 15000) {
		last_mem_print = now_ms;
		uint32_t free_heap = ESP.getFreeHeap();
		uint32_t min_heap = ESP.getMinFreeHeap();
		#if defined(BOARD_HAS_PSRAM)
		uint32_t free_psram = ESP.getFreePsram();
		uint32_t total_psram = ESP.getPsramSize();
		DEBUG_PRINTF("[MEM] Heap: %d/%d KB free (min: %d KB) | PSRAM: %.1f/%.1f MB free\n",
			free_heap/1024, ESP.getHeapSize()/1024, min_heap/1024,
			free_psram/1048576.0, total_psram/1048576.0);
		#else
		DEBUG_PRINTF("[MEM] Heap: %d KB free (min: %d KB)\n", free_heap/1024, min_heap/1024);
		#endif
	}
	#endif

	#if defined(ENABLE_DEBUG) && defined(ESP8266)
	static ulong last_mem_print_8266 = 0;
	if (millis() - last_mem_print_8266 >= 15000) {
		last_mem_print_8266 = millis();
		DEBUG_PRINTF("[MEM] Heap: %d B free | MaxBlock: %d B | Frag: %d%% | ContStack free(min): %d B\n",
			ESP.getFreeHeap(), ESP.getMaxFreeBlockSize(), ESP.getHeapFragmentation(), ESP.getFreeContStack());
	}
	#endif

	// Delayed initialization timers (prevent boot conflicts)
	static ulong boot_time_ms = 0;
	static bool sensor_api_connected = false;

	if(boot_time_ms == 0) {
		boot_time_ms = millis();
		DEBUG_PRINTLN("[INIT] Boot time reference set");
	}

	ulong boot_elapsed = millis() - boot_time_ms;

#if defined(ESP32) && defined(OS_ENABLE_ZIGBEE)
	static bool checked_zigbee_gw_fallback = false;
	if (!checked_zigbee_gw_fallback && boot_elapsed >= 15000) {
		checked_zigbee_gw_fallback = true;
		if (ieee802154_is_zigbee_gw()) {
			if (!useEth || !eth.linkUp()) {
				// Gateway now runs without Ethernet in REDUCED mode: sending
				// (Zigbee zone control) works over the shared 2.4 GHz radio, but
				// reliable reception of Zigbee reports needs Ethernet because
				// WiFi and Zigbee contend for the same radio. Do NOT reboot or
				// fall back — keep the gateway running.
				DEBUG_PRINTLN(F("[ZIGBEE] Gateway running without Ethernet — REDUCED mode (zone control only, report reception unreliable)"));
			}
		}
	}
#endif

	// sensor_api_connect: runs once after network is ready.
	// Matter mode: wait 15s after Matter init (BLE/Zigbee managed by Matter).
	// Non-Matter: BLE+Zigbee already initialized via sensor_radio_early_init(),
	//             only MQTT/FYTA need a short delay (5s) for network stability.
	if(!sensor_api_connected && !online_update_in_progress()) {
		bool ready = false;
		#ifdef ENABLE_MATTER
		{
			uint32_t m_init = matter_get_init_time_ms();
			if (m_init > 0) {
				// Matter is active: wait 15s after Matter init
				ready = ((millis() - m_init) >= 15000);
			} else {
				// Matter NOT active: 5s delay for MQTT/FYTA only (radio already up)
				ready = (boot_elapsed >= 5000);
			}
		}
		#else
		ready = (boot_elapsed >= 5000);
		#endif

		#ifdef ENABLE_RAINMAKER
		// Defer sensor_api_connect while BLE claiming is active (BLE priority)
		if (os.iopts[IOPT_RAINMAKER_ENABLE]) {
			auto *rm = OSRainMaker::get();
			if (rm && rm->sensors_deferred()) {
				ready = false;  // sensors must wait for claiming to complete
			}
		}
		#endif

		if(ready && os.network_connected()) {
			// If sensor radio init was deferred (BLE claiming), do it now
			#if defined(ESP32C5)
			if (!ieee802154_is_matter() && !is_radio_early_init_done()) {
				DEBUG_PRINTLN(F("[PROV] Claiming complete — initializing sensor radio (BLE+Zigbee)"));
				sensor_radio_early_init();
			}
			#endif
			DEBUG_PRINTF("[INIT] Calling sensor_api_connect (boot_elapsed=%lu, useEth=%d)\n", boot_elapsed, useEth);
			sensor_api_connect();
			sensor_api_connected = true;
		}
	}

	// BLE und Matter werden jetzt direkt nach WiFi-Verbindung initialisiert (siehe OS_STATE_CONNECTING)
	// Keine verzögerte Initialisierung mehr nötig
	LOOP_PROF_MARK(LPS_PRE);
	flow_update_input_mode();
	LOOP_PROF_MARK(LPS_FLOWMODE);

	static ulong flowpoll_timeout=0;
	if(os.iopts[IOPT_SENSOR1_TYPE]==SENSOR_TYPE_FLOW) {
	// handle flow sensor with ESP8266-style polling.
		ulong tm = millis();
		if((long)(tm-flowpoll_timeout) > 0) { // overflow proof timeout
			flowpoll_timeout = tm+FLOWPOLL_INTERVAL;
			flow_update_timeout(tm);
			flow_poll();
		}
	}

	LOOP_PROF_MARK(LPS_PRE);
#if defined(ARDUINO)
	{
		static uint8_t oc_consec = 0;   // consecutive above-threshold readings
		static uint16_t oc_peak = 0;    // peak valve current during consecutive readings
		static bool curr_was_busy = false;
		ulong tn = millis();
		// a program just started: poll now instead of waiting for the idle interval
		if(os.status.program_busy && !curr_was_busy) currpoll_timeout = tn;
		curr_was_busy = os.status.program_busy;
		if((long)(tn-currpoll_timeout) >= 0) { // overflow proof timeout
			int16_t curr = (int16_t)os.read_current(); // single reading (C5: 20 ms of ADC averaging)
			// update baseline when no stations are running
			if(!os.status.program_busy) {
				os.update_baseline((uint16_t)curr);
				oc_consec = 0;
				oc_peak = 0;
			} else {
				os.get_valve_current(); // tick the display EMA while stations run (no new reading)
			}
			// subtract baseline to get valve-only current for overcurrent comparison
			int16_t vcurr = (os.baseline_current > 0) ? (curr - (int16_t)os.baseline_current) : curr;
			if(vcurr < 0) vcurr = 0;
			int16_t imax = os.get_imax();
			if((imax > 0) && os.status.program_busy && (vcurr > imax)) {
				oc_consec++;
				if((uint16_t)vcurr > oc_peak) oc_peak = (uint16_t)vcurr;
				if(oc_consec >= OVERCURRENT_CONSEC_COUNT) {
					reset_all_stations_immediate(true);
					notif.add(NOTIFY_CURR_ALERT, 0, oc_peak, CURR_ALERT_TYPE_OVER_SYSTEM);
					os.status.overcurrent_sid = 255; // 255 indicates system overcurrent
					os.status.overcurrent_ma = oc_peak;
					currpoll_timeout = tn+1000; // pause currpoll for a second to give time for solenoids to reset
					oc_consec = 0;
					oc_peak = 0;
				} else {
					currpoll_timeout = tn+CURRPOLL_INTERVAL;
				}
			} else {
				oc_consec = 0;
				oc_peak = 0;
				currpoll_timeout = tn + (os.status.program_busy ? CURRPOLL_INTERVAL : CURRPOLL_IDLE_INTERVAL);
			}
		}
	}
#endif

	LOOP_PROF_MARK(LPS_CURRENT);
	static time_os_t last_time = 0;
	static ulong last_minute = 0;

	unsigned char bid, sid, s, pid, qid, gid, bitvalue;
	ProgramStruct prog;

	os.status.mas = os.iopts[IOPT_MASTER_STATION];
	os.status.mas2= os.iopts[IOPT_MASTER_STATION_2];
	time_os_t curr_time = os.now_tz();

	LOOP_PROF_MARK(LPS_PRE);
	// ====== Process Ethernet packets ======
#if defined(ARDUINO)	// Process Ethernet packets for Arduino
	#if defined(ESP8266) || defined(ESP32)
	static ulong connecting_timeout;
	uint8_t state_before = os.state;
	switch(os.state) {
	case OS_STATE_INITIAL:
		if(useEth) {
			led_blink_ms = 0;
			os.set_screen_led(LOW);
			os.lcd.clear();
			os.save_wifi_ip();
			#if defined(ESP32)
			// Check if auto-generated cert has expired (NTP should be synced by now)
			auto_cert_check_expiry();
			#endif
			// Ethernet is up — safe to route malloc back to PSRAM
			psram_restore_after_wifi_init();

			// ── OTA-only boot: skip heavy services, start HTTP server only ──
			if (online_update_in_progress()) {
				DEBUG_PRINTLN(F("[OTA] OTA-only boot (Ethernet) — skipping Matter/RainMaker/BLE/Zigbee"));
				start_server_client();
				mbedtls_spiram_allow_internal_reroute(true);
				os.state = OS_STATE_CONNECTED;
				connecting_timeout = 0;
				break;
			}

			#ifdef ENABLE_RAINMAKER
			// BLE claiming has PRIORITY over sensor BLE: if no TLS certs,
			// defer sensor_radio_early_init and start BLE provisioning first.
			if (os.iopts[IOPT_RAINMAKER_ENABLE] && OSRainMaker::needs_provisioning()) {
				DEBUG_PRINTLN(F("[PROV] Ethernet + BLE claiming — deferring sensor init"));
				OSRainMaker::instance().init();  // starts BLE provisioning
				start_server_client();  // web UI accessible on Ethernet
				mbedtls_spiram_allow_internal_reroute(true);
				os.state = OS_STATE_CONNECTED;
				connecting_timeout = 0;
				os.lcd.setCursor(0, -1);
				os.lcd.print(F("BLE Claiming"));
				os.lcd.setCursor(0, 2);
				os.lcd.print(OSRainMaker::instance().get_prov_service_name());
				break;
			}
			#endif

			// RainMaker MUST run before sensor_radio_early_init(): on ESP32-C5,
			// BLE/Zigbee init deinits the WiFi driver, breaking esp_wifi_get_mac()
			// inside esp_rmaker_node_init(). With WiFi still active, it succeeds.
			#ifdef ENABLE_RAINMAKER
			if (os.iopts[IOPT_RAINMAKER_ENABLE]) OSRainMaker::instance().init();
			#endif
			// Ethernet: init BLE + Zigbee after RainMaker (non-Matter)
			#if defined(ESP32C5)
			if (!ieee802154_is_matter()) {
				sensor_radio_early_init();
			}
			#endif
			#ifdef ENABLE_MATTER
			if (ieee802154_is_matter()) {
				DEBUG_PRINTLN(F("[Matter] Network up (Ethernet) - initializing Matter"));
				OSMatter::instance().init();
			}
			#endif
			start_server_client();
			mbedtls_spiram_allow_internal_reroute(true);
			os.state = OS_STATE_CONNECTED;
			connecting_timeout = 0;
		} else if(os.get_wifi_mode()==WIFI_MODE_AP) {
			// WiFi AP is up — safe to route malloc back to PSRAM
			psram_restore_after_wifi_init();
			if (!online_update_in_progress()) {
			#ifdef ENABLE_RAINMAKER
			if (os.iopts[IOPT_RAINMAKER_ENABLE]) OSRainMaker::instance().init();
			#endif
			}
			start_server_ap();
			dns->setErrorReplyCode(DNSReplyCode::NoError);
			dns->setTTL(300);
			// Captive Portal: Redirect ALL DNS requests to AP IP (192.168.4.1)
			// This handles msftconnecttest.com, connectivitycheck.gstatic.com, etc.
			dns->start(53, "*", WiFi.softAPIP());
			mbedtls_spiram_allow_internal_reroute(true);
			os.state = OS_STATE_CONNECTED;
			connecting_timeout = 0;
		} else {
			#ifdef ENABLE_RAINMAKER
			// If RainMaker needs BLE provisioning (no TLS certs from claiming),
			// don't connect WiFi ourselves. Let WiFiProv handle WiFi + claiming.
			if (!online_update_in_progress() && os.iopts[IOPT_RAINMAKER_ENABLE] && OSRainMaker::needs_provisioning()) {
				led_blink_ms = LED_FAST_BLINK;
				psram_restore_after_wifi_init();
				OSRainMaker::instance().init();  // starts BLE provisioning
				os.state = OS_STATE_CONNECTING;
				connecting_timeout = millis() + 300000L; // 5 min for BLE provisioning
				os.lcd.setCursor(0, -1);
				os.lcd.print(F("BLE Provisioning"));
				os.lcd.setCursor(0, 2);
				os.lcd.print(OSRainMaker::instance().get_prov_service_name());
				break;
			}
			#endif
			led_blink_ms = LED_SLOW_BLINK;
			if(os.sopt_load(SOPT_STA_BSSID_CHL).length()>0 && os.wifi_channel<255) {
				start_network_sta(os.wifi_ssid.c_str(), os.wifi_pass.c_str(), (int32_t)os.wifi_channel, os.wifi_bssid);
			}
			else
				start_network_sta(os.wifi_ssid.c_str(), os.wifi_pass.c_str());
			os.config_ip();
			os.state = OS_STATE_CONNECTING;
			connecting_timeout = millis() + 120000L;
			os.lcd.setCursor(0, -1);
			os.lcd.print(F("Connecting to..."));
			os.lcd.setCursor(0, 2);
			os.lcd.print(os.wifi_ssid);
		}
		break;

	case OS_STATE_TRY_CONNECT:
		led_blink_ms = LED_SLOW_BLINK;
		if(os.sopt_load(SOPT_STA_BSSID_CHL).length()>0 && os.wifi_channel<255) {
			start_network_sta_with_ap(os.wifi_ssid.c_str(), os.wifi_pass.c_str(), (int32_t)os.wifi_channel, os.wifi_bssid);
		}
		else
			start_network_sta_with_ap(os.wifi_ssid.c_str(), os.wifi_pass.c_str());
		os.config_ip();
		// WiFi AP is up — safe to route malloc back to PSRAM
		psram_restore_after_wifi_init();
		if (!online_update_in_progress()) {
		#ifdef ENABLE_MATTER
		if (ieee802154_is_matter()) {
			DEBUG_PRINTLN(F("[Matter] Network up (STA+AP) - initializing Matter"));
			OSMatter::instance().init();
		}
		#endif
		#ifdef ENABLE_RAINMAKER
		if (os.iopts[IOPT_RAINMAKER_ENABLE]) OSRainMaker::instance().init();
		#endif
		}
		os.state = OS_STATE_CONNECTED;
		break;

	case OS_STATE_CONNECTING:
		if(WiFi.status() == WL_CONNECTED) {
			// WiFi scan/connect is done — safe to route malloc back to PSRAM
			psram_restore_after_wifi_init();
			led_blink_ms = 0;
			os.set_screen_led(LOW);
			os.lcd.clear();
			os.save_wifi_ip();
			#if defined(ESP32)
			// Check if auto-generated cert has expired (NTP should be synced by now)
			auto_cert_check_expiry();
			#endif
			
		  if (!online_update_in_progress()) {
			// RainMaker MUST run before sensor_radio_early_init(): on ESP32-C5,
			// BLE/Zigbee init deinits WiFi, breaking esp_wifi_get_mac() inside
			// esp_rmaker_node_init(). Call init() first while WiFi is still active.
			#ifdef ENABLE_RAINMAKER
			if (os.iopts[IOPT_RAINMAKER_ENABLE]) {
				auto &rm = OSRainMaker::instance();
				if (rm.is_provisioning()) {
					// WiFi came from BLE provisioning — finish provisioning setup
					rm.on_wifi_connected();
				} else {
					rm.init();  // BEFORE sensor_radio_early_init
				}
			}
			#endif

			#if defined(ESP32C5)
			if (!ieee802154_is_matter()) {
				#ifdef ENABLE_RAINMAKER
				// Skip sensor radio init during BLE claiming (BLE used for provisioning)
				if (os.iopts[IOPT_RAINMAKER_ENABLE]) {
					auto *rm = OSRainMaker::get();
					if (rm && rm->sensors_deferred()) {
						DEBUG_PRINTLN(F("[PROV] BLE claiming active — deferring sensor_radio_early_init"));
					} else {
						sensor_radio_early_init();
					}
				} else {
					sensor_radio_early_init();
				}
				#else
				sensor_radio_early_init();
				#endif
			}
			#endif

			#ifdef ENABLE_MATTER
			if (ieee802154_is_matter()) {
				DEBUG_PRINTLN(F("[Matter] WiFi connected - initializing Matter"));
				OSMatter::instance().init();
			}
			#endif
		  } else {
			DEBUG_PRINTLN(F("[OTA] OTA-only boot (WiFi) — skipping Matter/RainMaker/BLE/Zigbee"));
		  }
			start_server_client();
			
			os.state = OS_STATE_CONNECTED;
			connecting_timeout = 0;
		} else {
			if((long)(millis()-connecting_timeout)>0) {
				psram_restore_after_wifi_init(); // Restore PSRAM before retry
				#ifdef ENABLE_RAINMAKER
				// If we were in BLE provisioning mode and timed out,
				// fall back to STA+AP so user can access web UI
				if (os.iopts[IOPT_RAINMAKER_ENABLE] && OSRainMaker::instance().is_provisioning()) {
					DEBUG_PRINTLN(F("BLE provisioning timeout — falling back to AP mode"));
					// WiFiProv will be cleaned up when WiFi reconnects
					os.state = OS_STATE_TRY_CONNECT;
					break;
				}
				#endif
				os.state = OS_STATE_INITIAL;
				WiFi.disconnect(true);
				DEBUG_PRINTLN(F("timeout"));
			}
		}
		break;

	case OS_STATE_WAIT_REBOOT:
		if(dns) dns->processNextRequest();
		if(otf) otf->loop();
		if(update_server) update_server->handleClient();
		break;

	case OS_STATE_CONNECTED:
		if(os.get_wifi_mode() == WIFI_MODE_AP) {
			// AP mode: handle DNS and HTTP requests for captive portal
			dns->processNextRequest();
			LOOP_PROF_MARK(LPS_NET);
			#if defined(ESP32)
			update_server_poll();
			#else
			update_server->handleClient();
			#endif
			LOOP_PROF_MARK(LPS_UPDSRV);
			otf->loop();
			LOOP_PROF_MARK(LPS_HTTP);
			connecting_timeout = 0;
		} else {
			// STA or Ethernet mode: keep serving HTTP even if mode flags lag behind
			// transient link events. This avoids "empty response" while ping still works.
			#if defined(ESP32)
			if (!useEth && eth.linkUp() && (bool)eth.localIP()) {
				useEth = true;
				DEBUG_PRINTLN(F("[NET] Corrected mode to Ethernet (link up + IP present)"));
			}
			#endif

			LOOP_PROF_MARK(LPS_NET);
			#if defined(ESP32)
			update_server_poll();
			#else
			update_server->handleClient();
			#endif
			LOOP_PROF_MARK(LPS_UPDSRV);
			otf->loop();
			LOOP_PROF_MARK(LPS_HTTP);
			if (useEth || WiFi.status() == WL_CONNECTED) {
				connecting_timeout = 0;
			} else {
				// WiFi disconnected in STA mode - attempt reconnection
				#if defined(ESP32)
				wifi_reconnect_throttled("state-loop", 20000UL);
				#endif
				// ESP8266 handles auto-reconnect internally
			}
		}
		break;
	}
	if(os.state != state_before) {
		debug_os_state_transition("do_loop/net", state_before, os.state);
	}
	#ifdef ESP8266
	static unsigned long arp_check = 0;
	if (curr_time && (curr_time > arp_check)) {
		gratuitousARPTask(); // send gratuitous ARP every 5 seconds
		arp_check = curr_time + ARP_REQUEST_INTERVAL;
	}
	yield();
	#endif
	#else // AVR

	static unsigned long dhcp_timeout = 0;
	if(curr_time > dhcp_timeout) {
		Ethernet.maintain();
		dhcp_timeout = curr_time + DHCP_CHECKLEASE_INTERVAL;
	}
	EthernetClient client = m_server->available();
	if (client) {
		ulong cli_timeout = now() + CLIENT_READ_TIMEOUT;
		size_t size = 0;
		while(client.connected() && now() < cli_timeout) {
			size = client.available();	// wait till we have client data available
			if(size>0) break;
		}
			if(size>0) {
			size_t len = 0;
			while (client.available() && now()<cli_timeout) {
				size_t read = client.readBytesUntil('\n', ether_buffer+len, min((int) (ETHER_BUFFER_SIZE - len - 1), ETHER_BUFFER_SIZE));
				char rc = ether_buffer[len];
				len += read;
				ether_buffer[len++] = '\n';
				if(read==1 && rc=='\r') { break; }
			}
				if(len>0) {
					m_client = &client;
					ether_buffer[len] = 0;  // properly end the buffer
					handle_web_request(ether_buffer);
					m_client = NULL;
			}
		}
		client.stop();
	}

	wdt_reset();  // reset watchdog timer
	wdt_timeout = 0;

	#endif

	LOOP_PROF_MARK(LPS_NET);
	online_update_loop();
	LOOP_PROF_MARK(LPS_OTA);
	if (online_update_in_progress()) {
#if defined(USE_SSD1306)
		// Show a full-screen progress bar on the OLED so the firmware update
		// is visible on the device itself (ESP32 only). Throttle the (slow)
		// I2C refresh to avoid stalling the OTA download.
		{
			static uint32_t last_ota_disp = 0;
			static int last_ota_pct = -999;
			OnlineUpdateState ota_st = online_update_get_state();
			if(millis() - last_ota_disp > 400 || (int)ota_st.progress != last_ota_pct) {
				last_ota_disp = millis();
				last_ota_pct = (int)ota_st.progress;
				os.lcd_print_ota_progress((int)ota_st.progress, ota_st.message);
			}
		}
#endif
		// Keep the loop lightweight during OTA to avoid WDT under heavy network contention.
		yield();
		LOOP_PROF_END();
		return;
	}
	ui_state_machine();
	LOOP_PROF_MARK(LPS_DISPLAY);

#else // Process Ethernet packets for RPI/LINUX
	if(otf) otf->loop();
#if defined(USE_DISPLAY)
    ui_state_machine();
#endif
#endif	// Process Ethernet packets

	// Start up MQTT when we have a network connection (skip during ZigBee lock or join)
	os.process_async_http_requests();
	LOOP_PROF_MARK(LPS_ASYNC);

	// Start up MQTT when we have a network connection (skip during ZigBee lock or join)
	if (!online_update_in_progress() && os.status.req_mqtt_restart && os.network_connected() && boot_elapsed >= 15000) {
		DEBUG_PRINTLN(F("req_mqtt_restart"));
		os.mqtt.begin();
		os.status.req_mqtt_restart = false;
		os.mqtt.subscribe();
	}
	os.mqtt.loop();
	LOOP_PROF_MARK(LPS_MQTT);
	
	// Service web clients between potentially blocking operations
	if(otf) otf->loop();
	LOOP_PROF_MARK(LPS_HTTP);

	// Legacy sensor maintenance loop (BLE/Zigbee auto-stop timers)
	sensor_api_loop();
	LOOP_PROF_MARK(LPS_SENSAPI);

	// Service web clients after sensor/radio maintenance
	if(otf) otf->loop();
	LOOP_PROF_MARK(LPS_HTTP);

#ifdef ENABLE_MATTER
	// Matter loop handler
	OSMatter::instance().loop();
	LOOP_PROF_MARK(LPS_MATTER);
#endif

#ifdef ENABLE_RAINMAKER
	if (auto *rm = OSRainMaker::get()) rm->loop();
	LOOP_PROF_MARK(LPS_RAINMAKER);
#endif

	// The main control loop runs once every second
	if (curr_time != last_time) {
		#if defined(ESP8266) || defined(ESP32)
		if(os.hw_rev>=2) {
			pinMode(PIN_SENSOR1, INPUT_PULLUP); // this seems necessary for OS 3.2
			pinMode(PIN_SENSOR2, INPUT_PULLUP);
		}
		#endif

		last_time = curr_time;
		if (os.button_timeout) os.button_timeout--;
		#if defined(ESP32)
		// IPv6 RAs with RDNSS arrive every 30-100 s and replace the IPv4 DNS in lwIP slot 0.
		if (os.network_connected() && (curr_time % 5) == 0) os_ensure_ipv4_dns_server();
		#endif

#if defined(USE_DISPLAY)
		if (!ui_state)
			os.lcd_print_time(curr_time);  // print time
#endif

		// ====== Check raindelay status ======
		if (os.status.rain_delayed) {
			if (curr_time >= os.nvdata.rd_stop_time) {  // rain delay is over
				os.raindelay_stop();
			}
		} else {
			if (os.nvdata.rd_stop_time > curr_time) {  // rain delay starts now
				os.raindelay_start();
			}
		}

		// ====== Check controller status changes and write log ======
		if (os.old_status.rain_delayed != os.status.rain_delayed) {
			if (os.status.rain_delayed) {
				// rain delay started, record time
				os.raindelay_on_lasttime = curr_time;
				notif.add(NOTIFY_RAINDELAY, LOGDATA_RAINDELAY, 1);

			} else {
				// rain delay stopped, write log
				write_log(LOGDATA_RAINDELAY, curr_time);
				notif.add(NOTIFY_RAINDELAY, LOGDATA_RAINDELAY, 0);
			}
#ifdef ENABLE_RAINMAKER
			if (auto *rm = OSRainMaker::get()) rm->update_rain_delay(os.status.rain_delayed);
#endif
			os.old_status.rain_delayed = os.status.rain_delayed;
		}

		// ====== Check binary (i.e. rain or soil) sensor status ======
		os.detect_binarysensor_status(curr_time);

		if(os.old_status.sensor1_active != os.status.sensor1_active) {
			// send notification when sensor1 becomes active
			if(os.status.sensor1_active) {
				os.sensor1_active_lasttime = curr_time;
				notif.add(NOTIFY_SENSOR1, LOGDATA_SENSOR1, 1);
			} else {
				write_log(LOGDATA_SENSOR1, curr_time);
				notif.add(NOTIFY_SENSOR1, LOGDATA_SENSOR1, 0);
			}
#ifdef ENABLE_RAINMAKER
			if (auto *rm = OSRainMaker::get()) rm->update_rain_sensor(os.status.sensor1_active);
#endif
		}
		os.old_status.sensor1_active = os.status.sensor1_active;

		if(os.old_status.sensor2_active != os.status.sensor2_active) {
			// send notification when sensor1 becomes active
			if(os.status.sensor2_active) {
				os.sensor2_active_lasttime = curr_time;
				notif.add(NOTIFY_SENSOR2, LOGDATA_SENSOR2, 1);
			} else {
				write_log(LOGDATA_SENSOR2, curr_time);
				notif.add(NOTIFY_SENSOR2, LOGDATA_SENSOR2, 0);
			}
		}
		os.old_status.sensor2_active = os.status.sensor2_active;

		// ===== Check program switch status =====
		unsigned char pswitch = os.detect_programswitch_status(curr_time);
		if(pswitch > 0) {
			reset_all_stations_immediate(); // immediately stop all stations
		}
		if (pswitch & 0x01) {
			if(pd.nprograms > 0)	manual_start_program(1, 255, QUEUE_OPTION_INSERT_FRONT);
		}
		if (pswitch & 0x02) {
			if(pd.nprograms > 1)	manual_start_program(2, 255, QUEUE_OPTION_INSERT_FRONT);
		}

		// ====== Flow anomaly detection checks ======
		if (os.iopts[IOPT_SENSOR1_TYPE] == SENSOR_TYPE_FLOW) {
			ulong now_ms = millis();
			// No-flow check: a standard station is on but no flow detected after delay
			if (noflow_check_time && now_ms >= noflow_check_time) {
				if (flow_count == noflow_flow_snapshot && noflow_check_sid >= 0 && os.is_running(noflow_check_sid)) {
					notif.add(NOTIFY_NOFLOW, noflow_check_sid);
				}
				noflow_check_time = 0; // one-shot: only alert once per station start
			}
			// Pipe burst check: no station running but flow sensor still counting
			if (pipeburst_check_time && now_ms >= pipeburst_check_time) {
#if defined(OS_ENABLE_IRRIGATION_EXT)
				// with a configured idle threshold the leak detection decides (settle time + window)
				if (irrig_leak_idle_enabled()) pipeburst_flow_snapshot = flow_count;
#endif
				if (flow_count != pipeburst_flow_snapshot) {
					notif.add(NOTIFY_PIPE_BURST, (int32_t)(flow_count - pipeburst_flow_snapshot));
				}
				pipeburst_check_time = 0; // one-shot: only alert once per all-off event
			}

			// High-flow check: start evaluating after 3 minutes, then poll once per second.
			if (flow_alert_check_sid >= 0 && flow_alert_check_sid < MAX_NUM_STATIONS) {
				if (os.is_running((unsigned char)flow_alert_check_sid)) {
					if (!flow_alert_sent[flow_alert_check_sid] && flow_alert_check_time && now_ms >= flow_alert_check_time) {
						float flow_pulse_per_min = (flow_rt_period > 0) ? ((float)60000.0f / (float)flow_rt_period) : 0.0f;
						if (flow_alert_exceeded((unsigned char)flow_alert_check_sid, flow_pulse_per_min)) {
							flow_last_gpm = flow_pulse_per_min;
							int32_t duration = 0;
							unsigned char fqid = pd.station_qid[flow_alert_check_sid];
							if (fqid < pd.nqueue) {
								RuntimeQueueStruct *fq = pd.queue + fqid;
								if (curr_time >= fq->st) {
									duration = (int32_t)(curr_time - fq->st);
								}
							}
							notif.add(NOTIFY_FLOW_ALERT, flow_alert_check_sid, duration);
							flow_alert_sent[flow_alert_check_sid] = true;
							flow_alert_check_time = 0;
						} else {
							flow_alert_check_time = now_ms + 1000;
						}
					}
				} else {
					flow_alert_check_sid = -1;
					flow_alert_check_time = 0;
				}
			}
		}

#if defined(OS_ENABLE_IRRIGATION_EXT)
		// ====== Water balance, leak detection, crop steering ======
		irrig_ext_second(curr_time);
#endif

		// ====== Schedule program data ======
		ulong curr_minute = curr_time / 60;
		boolean match_found = false;
		RuntimeQueueStruct *q;
		// since the granularity of start time is minute
		// we only need to check once every minute
		if (curr_minute != last_minute) {
			last_minute = curr_minute;

			ui_local_loop(curr_time); // on-device web UI: automatic install, cleanup of old versions

			apply_monthly_adjustment(curr_time); // check and apply monthly adjustment here, if it's selected

			// ====== Check monthly water report ======
			{
				uint16_t prev_ym = os.mwdata.curr_ym;
				os.mwdata_check_month(curr_time);
				// if month changed and we had a valid previous month, send notification
				if(prev_ym != 0 && prev_ym != os.mwdata.curr_ym && os.mwdata.nrecords > 0) {
					MonthlyWaterEntry &last = os.mwdata.records[os.mwdata.nrecords - 1];
					float volume = last.flow_count * os.get_flow_volume_per_pulse();
					notif.add(NOTIFY_MONTHLY_REPORT, last.flow_count, volume);
				}
			}

			// check through all programs
			for(pid=0; pid<pd.nprograms; pid++) {
				pd.read(pid, &prog);	// todo future: reduce load time
				bool will_delete = false;

				// Check if a program is starting in the next 5 minutes:
				if(prog.check_match(curr_time+5*60, &will_delete)) {
					// Check and update weather if weatherdata is older than 30min:
					if (os.checkwt_success_lasttime && (!os.checkwt_lasttime || os.now_tz() > os.checkwt_lasttime + 30*60)) {
						os.checkwt_lasttime = 0;
						os.checkwt_success_lasttime = 0;
						check_weather();
					}
				}

				unsigned char runcount = prog.check_match(curr_time, &will_delete);
				if(runcount>0) {
					if (is_program_blocked_by_monitor(pid)) {
						continue;
					}
#if defined(OS_ENABLE_IRRIGATION_EXT)
					// leak alarm with lockout: start nothing until the alarm is cleared (/lk?clr=1)
					if (irrig_leak_lockout() && prog.name[0] != ':') {
						notif.add(NOTIFY_PROGRAM_SCHED, pid, -1, 0);
						if (will_delete) pd.del(pid);
						continue;
					}
#endif
					// program match found
					// check and process special program command
					if(process_special_program_command(prog.name, curr_time))	continue;

					// get station ordering
					unsigned char order[os.nstations];
					prog.gen_station_runorder(runcount, order);

					// prepare watering level
					unsigned char wl = 100; // default 100%
					if (prog.use_weather) { 							// if program is set to use weather scaling
						if (wt_restricted > 0) wl = 0; // if watering restriction is active
						else {
							wl = os.iopts[IOPT_WATER_PERCENTAGE];
							// If historical data is enabled and interval program, overwrite watering percentage with historical one.
							if (mda == 100 && prog.type == PROGRAM_TYPE_INTERVAL && md_N > 0) {
								// Use interval length unless longer than available data
								if ((unsigned int)prog.days[1]-1 < md_N){
									wl = md_scales[prog.days[1]-1];
								} else {
									wl = md_scales[md_N-1];
								}
							}
						}
					}
					// Constant weather/historical base for this program; wl gets
					// overwritten per station for the notification, so keep the base.
					const unsigned char wl_base = wl;

					// process all selected stations
					for(unsigned char oi=0;oi<os.nstations;oi++) {
						sid=order[oi];
						bid=sid>>3;
						s=sid&0x07;
						// skip if the station is a master station (because master cannot be scheduled independently
						if ((os.status.mas==sid+1) || (os.status.mas2==sid+1))
							continue;

						// if station has non-zero water time and the station is not disabled
						if (prog.durations[sid] && !(os.attrib_dis[bid]&(1<<s))) {
							// water time is scaled by watering percentage
							ulong water_time = water_time_resolve(prog.durations[sid]);
							// if the program is set to use weather scaling
							// Use wl_base (constant per program) so the analog-sensor factor
							// does not compound across stations of the same program.
							double wl1 = (prog.use_weather ? wl_base : 100) / 100.0;
							double wl2 = calc_sensor_watering(pid); //Analog Sensor program adjustment
							double wl_combined = wl1 * wl2;
							water_time = (ulong)(water_time * wl_combined);
							int wl_percent = (int)(wl_combined * 100.0 + 0.5);
							if (wl_percent < 0) wl_percent = 0;
							if (wl_percent > 255) wl_percent = 255;
							wl = (unsigned char)wl_percent;
							// Belowmode handling:
							uint16_t below_value = os.iopts[IOPT_BELOW2] | os.iopts[IOPT_BELOW1] << 8;
							switch (os.iopts[IOPT_BELOW_HANDLING]) {
								case BELOW_MINIMAL_PERCENT: if (wl < below_value) water_time = below_value; break;
								case BELOW_DISABLED_PERCENT: if (wl < below_value) water_time = 0; break;
								case BELOW_MINIMAL_SECONDS: if (water_time < below_value) water_time = below_value; break;
								case BELOW_DISABLED_SECONDS: if (water_time < below_value) water_time = 0; break;
								case BELOW_MINIMAL_MINUTES: if (water_time < below_value*60) water_time = below_value*60; break;
								case BELOW_DISABLED_MINUTES: if (water_time < below_value*60) water_time = 0; break;
							}
#if defined(OS_ENABLE_IRRIGATION_EXT)
							// Zones managed by the water balance: the run time comes from the
							// depletion of the root zone (0 = skip) and replaces the weather /
							// sensor scaling above, so rain and ET are not counted twice.
							// Only for programs with weather adjustment; a watering restriction stays in force.
							if (prog.use_weather && wt_restricted == 0) {
								long wb_time = irrig_wb_program_runtime(sid, water_time_resolve(prog.durations[sid]));
								if (wb_time >= 0) water_time = (ulong)wb_time;
							}
#endif

							if (water_time) {
								// check if water time is still valid
								// because it may end up being zero after scaling
								q = pd.enqueue();
								if (q) {
									q->st = 0;
									q->dur = water_time;
									q->sid = sid;
									q->pid = pid+1;
									match_found = true;
								} else {
									// queue is full
								}
							}// if water_time
						}// if prog.durations[sid]
					}// for sid
					if(match_found) {
						notif.add(NOTIFY_PROGRAM_SCHED, pid, prog.use_weather?wl:100);
					} else {
						// program being skipped e.g. due to 0% watering level
						notif.add(NOTIFY_PROGRAM_SCHED, pid, -1, wt_restricted);
					}
					//delete run-once if on final runtime (stations have already been queued)
					if(will_delete){
						pd.del(pid);
					}
				}// if check_match
			}// for pid

			// calculate start and end time
			if (match_found) {
				schedule_all_stations(curr_time);
			}
		}//if_check_current_minute

		// ====== Run program data ======
		// Check if a program is running currently
		// If so, do station run-time keeping
		if (os.status.program_busy){
			// first, go through run time queue to assign queue elements to stations
			q = pd.queue;
			qid=0;
			for(;q<pd.queue+pd.nqueue;q++,qid++) {
				sid=q->sid;
				unsigned char sqi=pd.station_qid[sid];
				// skip if station is already assigned a queue element
				// and that queue element has an earlier start time
				if(sqi<pd.nqueue && pd.queue[sqi].st<q->st) continue;
				// otherwise assign the queue element to station
				pd.station_qid[sid]=qid;
			}
			// next, go through the stations and perform time keeping
			for(bid=0;bid<os.nboards; bid++) {
				bitvalue = os.station_bits[bid];
				for(s=0;s<8;s++) {
					unsigned char sid = bid*8+s;

					// skip master stations and any station that's not in the queue
					if (os.status.mas == sid+1) continue;
					if (os.status.mas2== sid+1) continue;
					if (pd.station_qid[sid] >= pd.nqueue) continue;

					q = pd.queue + pd.station_qid[sid];

					// if current station is not running, check if we should turn it on
					if(!((bitvalue >> s) & 1)) {
						if (curr_time >= q->st && curr_time < q->st+q->dur) {
							turn_on_station(sid, q->st+q->dur-curr_time); // the last parameter is expected run time
						} //if curr_time > scheduled_start_time
					} // if current station is not running

					// check if this station should be turned off
					if (q->st > 0) {
						if (curr_time >= q->st+q->dur) {
							turn_off_station(sid, curr_time);
						}
					}
				}//end_s
			}//end_bid

			// finally, go through the queue again and clear up elements marked for removal
			int qi;
			for(qi=pd.nqueue-1;qi>=0;qi--) {
				q=pd.queue+qi;
				if(!q->dur || curr_time >= q->deque_time) {
					unsigned char dequeued_sid = q->sid;
					pd.dequeue(qi);
					pd.station_qid[dequeued_sid] = 0xFF;
				}
			}

			// process dynamic events
			process_dynamic_events(curr_time);

			// activate / deactivate valves
			os.apply_all_station_bits(overcurrent_monitor);

			// check through runtime queue, calculate the last stop time of sequential stations
			memset(pd.last_seq_stop_times, 0, sizeof(time_os_t) * NUM_SCHED_GROUPS);
			time_os_t sst;
			unsigned char re=os.iopts[IOPT_REMOTE_EXT_MODE];
			unsigned char invert_group_sched = os.iopts[IOPT_INVERT_GROUP_SCHEDULING];
			q = pd.queue;
			for(;q<pd.queue+pd.nqueue;q++) {
				sid = q->sid;
				bid = sid>>3;
				s = sid&0x07;
				gid = os.get_station_gid(sid);
				unsigned char sched_gid = (gid < NUM_SEQ_GROUPS) ? gid : NUM_SEQ_GROUPS;
				// check if any sequential station has a valid stop time
				// and the stop time must be larger than curr_time
				sst = q->st + q->dur;
				if (sst>curr_time) {
					// only need to update last_seq_stop_time for sequential stations
					if (!re && (invert_group_sched || os.is_sequential_station(sid))) {
						pd.last_seq_stop_times[sched_gid] = (sst > pd.last_seq_stop_times[sched_gid]) ? sst : pd.last_seq_stop_times[sched_gid];
					}
				}
			}

			// if the runtime queue is empty
			// reset all stations
			if (!pd.nqueue) {
				// turn off all stations
				os.clear_all_station_bits();
				os.apply_all_station_bits();
				pd.reset_runtime(); // reset runtime
				os.status.program_busy = 0; // reset program busy bit
				pd.clear_pause(); // TODO: what if pause hasn't expired and a new program is scheduled to run?

				// log flow sensor reading if flow sensor is used
				if(os.iopts[IOPT_SENSOR1_TYPE]==SENSOR_TYPE_FLOW) {
					write_log(LOGDATA_FLOWSENSE, curr_time);
					uint32_t flow_delta = (flow_count>os.flowcount_log_start)?(flow_count-os.flowcount_log_start):0;
					notif.add(NOTIFY_FLOWSENSOR, flow_delta);
					os.mwdata_add_flow(flow_delta); // accumulate into monthly water counter
					flow_count_persist(); // checkpoint for the pulse water meter sensor (power cut)

					// Pipe burst detection: start monitoring for unexpected flow after all stations off
					pipeburst_check_time = millis() + FLOW_ANOMALY_DELAY_MS;
					pipeburst_flow_snapshot = flow_count;
				}
				// Cancel no-flow check since no station is running
				noflow_check_time = 0;
				noflow_check_sid = -1;

				// in case some options have changed while executing the program
				os.status.mas = os.iopts[IOPT_MASTER_STATION]; // update master station
				os.status.mas2= os.iopts[IOPT_MASTER_STATION_2]; // update master2 station
			}
		}//if_some_program_is_running

		// handle master
		for (unsigned char mas = MASTER_1; mas < NUM_MASTER_ZONES; mas++) {

			unsigned char mas_id = os.masters[mas][MASOPT_SID];

			if (mas_id) { // if this master station is set
				int16_t mas_on_adj = os.get_on_adj(mas);
				int16_t mas_off_adj = os.get_off_adj(mas);

				unsigned char masbit = 0;

				for(sid = 0; sid < os.nstations; sid++) {
					// skip if this is the master station
					if (mas_id == sid + 1) continue;

					if(pd.station_qid[sid] >= pd.nqueue) continue; // skip if station is not in the queue

					q = pd.queue + pd.station_qid[sid];

					if (os.bound_to_master(q->sid, mas)) {
						// check if timing is within the acceptable range
						if (curr_time >= q->st + mas_on_adj &&
							curr_time <= q->st + q->dur + mas_off_adj) {
							masbit = 1;
							break;
						}
					}
				}

				os.set_station_bit(mas_id - 1, masbit);
			}
		}

		if (os.status.pause_state) {
			if (os.pause_timer > 0) {
				os.pause_timer--;
			} else {
				os.clear_all_station_bits();
				pd.clear_pause();
			}
		}
		// process dynamic events
		process_dynamic_events(curr_time);

		// handle master on / off notif events
		for (unsigned char mas = MASTER_1; mas < NUM_MASTER_ZONES; mas++) {
			unsigned char mas_id = os.masters[mas][MASOPT_SID];
			if (mas_id) { // if this master station is defined
				time_os_t laston = os.masters_last_on[mas];
				unsigned char masbit = os.get_station_bit(mas_id - 1);
				if(!laston && masbit) { // master is about to turn on
					notif.add(NOTIFY_STATION_ON, mas_id - 1, 0);
					os.masters_last_on[mas] = curr_time;
				}
				if(laston > 0 && !masbit) { // master is about to turn off
					notif.add(NOTIFY_STATION_OFF, mas_id - 1, (curr_time>laston) ? (curr_time-laston) : 0);
					os.masters_last_on[mas] = 0;
				}
			}
		}

		// activate/deactivate valves
		os.apply_all_station_bits(overcurrent_monitor);
#if defined(USE_DISPLAY)
		// process LCD display
		if (!ui_state) { os.lcd_print_screen(ui_anim_chars[(unsigned long)curr_time%3]); }
#endif

		// handle reboot request
		// check safe_reboot condition
		if (os.status.safe_reboot && (curr_time > reboot_timer)) {
			// if no program is running at the moment
			if (!os.status.program_busy) {
				// and if no program is scheduled to run in the next minute
				bool willrun = false;
				bool will_delete = false;
				for(pid=0; pid<pd.nprograms; pid++) {
					pd.read(pid, &prog);
					if(prog.check_match(curr_time+60, &will_delete)) {
						willrun = true;
						break;
					}
				}
				if (!willrun) {
					os.reboot_dev(os.nvdata.reboot_cause);
				}
			}
		} else if(reboot_timer && (curr_time > reboot_timer)) {
			os.reboot_dev(REBOOT_CAUSE_TIMER);
		}

		LOOP_PROF_MARK(LPS_CTRL);
// perform ntp sync
                // instead of using curr_time, which may change due to NTP sync itself
                // we use Arduino's millis() method
                if (curr_time % NTP_SYNC_INTERVAL == 0) os.status.req_ntpsync = 1;
                perform_ntp_sync();
                LOOP_PROF_MARK(LPS_NTP);

                // Service web clients between potentially blocking operations
                // to keep HTTPS/HTTP response times low on single-core ESP32-C5
                if(otf) otf->loop();
                LOOP_PROF_MARK(LPS_HTTP);

                // check network connection
                // Elapsed-time schedule instead of curr_time % interval: a loop pass that
                // stalls across the matching second (slow HTTP, blocked SPI) skipped the
                // check entirely, so a dead Ethernet link could go unnoticed for hours.
                // millis() also ignores NTP jumps of curr_time.
                if (curr_time && (ulong)(millis() - last_netcheck_ms) >= (ulong)CHECK_NETWORK_INTERVAL*1000UL) {
                        last_netcheck_ms = millis();
                        os.status.req_network = 1;
                }
                check_network();
                LOOP_PROF_MARK(LPS_NETCHK);

                if(otf) otf->loop();
                LOOP_PROF_MARK(LPS_HTTP);

                // check weather
                check_weather();
                LOOP_PROF_MARK(LPS_WEATHER);

                if(otf) otf->loop();
                LOOP_PROF_MARK(LPS_HTTP);

                // process notifier events.
                // Skip the TLS email/push flush during the early-boot quiet
                // window so the web server stays reachable right after a reboot.
                if(os.network_connected() && boot_elapsed >= NOTIF_BOOT_QUIET_MS) {
                        notif.run();
                }
                LOOP_PROF_MARK(LPS_NOTIF);

                if(otf) otf->loop();
                LOOP_PROF_MARK(LPS_HTTP);

                if(os.weather_update_flag & WEATHER_UPDATE_WL) {
                        // at the moment, we only send notification if water level changed
                        // the other changes, such as sunrise, sunset changes are ignored for notification
                        notif.add(NOTIFY_WEATHER_UPDATE, 0, os.iopts[IOPT_WATER_PERCENTAGE]);
                        os.weather_update_flag = 0;
                }

                read_all_sensors(curr_time && os.network_connected());
                LOOP_PROF_MARK(LPS_SENS_READ);

                // Service web clients after sensor reads (can be blocking)
                if(otf) otf->loop();
                LOOP_PROF_MARK(LPS_HTTP);

		static unsigned char reboot_notification = 1;
		if(reboot_notification && os.network_connected() && boot_elapsed >= 10000) {
			reboot_notification = 0;
			notif.add(NOTIFY_REBOOT);
			}
		}

	LOOP_PROF_END();
	#if !defined(ARDUINO)
		delay(1); // For OSPI/LINUX, sleep 1 ms to minimize CPU usage
	#endif
}

/** Check and process special program command */
static bool process_special_program_command(const char* pname, uint32_t curr_time) {
	if(pname[0]==':') {	// special command start with :
		if(strncmp(pname, ":>reboot_now", 12) == 0) {
			os.status.safe_reboot = 0; // reboot regardless of program status
			reboot_timer = curr_time + 65; // set a timer to reboot in 65 seconds
			// this is to avoid the same command being executed again right after reboot
			return true;
		} else if(strncmp(pname, ":>reboot", 8) == 0) {
			os.status.safe_reboot = 1; // by default reboot should only happen when controller is idle
			reboot_timer = curr_time + 65; // set a timer to reboot in 65 seconds
			// this is to avoid the same command being executed again right after reboot
			return true;
		}
	}
	return false;
}


/** Make weather query */
void check_weather() {
	// do not check weather if
	// - the controller is in remote extension mode
	if (os.iopts[IOPT_REMOTE_EXT_MODE]) return;
	if (os.status.program_busy) return;

	if (!os.network_connected()) return;

	// Do not check weather if NTP is enabled but system time is not yet synced
	#if defined(ARDUINO)
	if (os.iopts[IOPT_USE_NTP] && (time(NULL) < 1704067200UL)) {
		return;
	}
	#endif

	// Delay first weather check after boot to ensure network stack is fully ready
	// This is especially important for Zigbee builds where lwIP needs time to stabilize
	#if defined(ESP32)
	if (os.powerup_lasttime && (os.now_tz() < os.powerup_lasttime + 60)) {
		return; // Wait at least 60 seconds after boot before first weather check
	}
	#endif

	time_os_t ntz = os.now_tz();

	// Normally weather is re-checked every CHECK_WEATHER_TIMEOUT (~6h). However, if
	// the most recent attempt did not succeed (e.g. the weather server timed out
	// while forwarding the request to its upstream provider), waiting another 6h
	// would leave the controller "weather offline" for a long time. In that case
	// retry much sooner (CHECK_WEATHER_FAIL_RETRY). A successful attempt updates
	// checkwt_success_lasttime to >= checkwt_lasttime, so success is detected here.
	time_os_t check_interval = CHECK_WEATHER_TIMEOUT;
	if (os.checkwt_lasttime && os.checkwt_success_lasttime < os.checkwt_lasttime) {
		check_interval = CHECK_WEATHER_FAIL_RETRY;
	}

	if (os.checkwt_success_lasttime && (ntz > os.checkwt_success_lasttime + CHECK_WEATHER_SUCCESS_TIMEOUT)) {
		// if last successful weather call timestamp is more than allowed threshold
		// and if the selected adjustment method is not one of the manual methods
		// reset watering percentage to the monthly baseline (instead of hardcoded 100% fail-active)
		os.checkwt_success_lasttime = 0;
		unsigned char method = os.iopts[IOPT_USE_WEATHER];
		if(!(method==WEATHER_METHOD_MANUAL || method==WEATHER_METHOD_AUTORAINDELAY || method==WEATHER_METHOD_MONTHLY)) {
#if defined(ARDUINO)
			unsigned char m = month(ntz) - 1;
#else
			time_os_t ct = ntz;
			struct tm *ti = gmtime(&ct);
			unsigned char m = ti->tm_mon; // tm_mon ranges from [0,11]
#endif
			if (m < 12) {
				os.iopts[IOPT_WATER_PERCENTAGE] = wt_monthly[m];
			} else {
				os.iopts[IOPT_WATER_PERCENTAGE] = 100;
			}
			wt_restricted = 0; // reset wt_rawData, errCode, and md_scales array
			wt_rawData[0] = 0;
			wt_errCode = HTTP_RQT_STALE;
			wt_errReason = WT_REASON_STALE;
			md_N = 0;
		}
	} else if (!os.checkwt_lasttime || (ntz > os.checkwt_lasttime + check_interval)) {
		os.checkwt_lasttime = ntz;
		#if defined(ARDUINO)
		if (!ui_state) {
			os.lcd_print_line_clear_pgm(PSTR("Check Weather..."),1);
		}
		#endif
		GetWeather();
	}
}

/** Pulses per minute over the whole current run (station start to last pulse),
 *  used when the 90 s warm-up window left fewer than two pulses. Needs at least
 *  two pulses; the pipe-fill phase is included, so the value is slightly high. */
static float flow_short_run_rate() {
	if (flow_run_pulses < 2 || flow_stop <= flow_run_start_ms) return 0;
	return 60000.0f * (float)(flow_run_pulses - 1) / (float)(flow_stop - flow_run_start_ms);
}

/** Turn on a station
 * This function turns on a scheduled station
 */
void turn_on_station(unsigned char sid, ulong duration) {
	if (sid < MAX_NUM_STATIONS) {
		station_log_written_on_handoff[sid] = false;
	}

	// RAH implementation of flow sensor
	if (flow_sid >= 0 && flow_sid != sid) {
		// if another station is running, stop its flow measurement
		if (flow_gallons > 1) {
			if(flow_stop <= flow_begin) flow_last_gpm = 0;
			else flow_last_gpm = (float) 60000 / (float)((flow_stop-flow_begin) / (flow_gallons - 1));
		}// RAH calculate GPM, 1 pulse per gallon
		else {flow_last_gpm = flow_short_run_rate();}  // fewer than two pulses after the 90 s window: use the whole run
		flow_last_volume = (float)flow_run_pulses * os.get_flow_volume_per_pulse();
		update_station_flow_average((unsigned char)flow_sid, flow_last_gpm, os.get_flow_volume_per_pulse());

		unsigned char qid = pd.station_qid[flow_sid];
		// ignore request if trying to turn off a zone that's not even in the queue or no flow data to log
		if (flow_last_gpm > 0 && qid < pd.nqueue)  {
			RuntimeQueueStruct *q = pd.queue + qid;
			time_os_t curr_time = os.now_tz();
			if (curr_time >= q->st) {
				// record lastrun log (only for non-master stations)
				if (os.status.mas != (flow_sid + 1) && os.status.mas2 != (flow_sid + 1)) {
					pd.lastrun.station = flow_sid;
					pd.lastrun.program = qpid_decode(q->pid);
					pd.lastrun.duration = curr_time - q->st;
					pd.lastrun.endtime = curr_time;
					write_log(LOGDATA_STATION, curr_time); // LOG_TODO
#if defined(OS_ENABLE_IRRIGATION_EXT)
					irrig_ext_station_off((unsigned char)flow_sid, pd.lastrun.duration, flow_last_volume);
#endif
					if (flow_sid >= 0 && flow_sid < MAX_NUM_STATIONS) {
						station_log_written_on_handoff[flow_sid] = true;
					}
					notif.add(NOTIFY_STATION_OFF, flow_sid, pd.lastrun.duration);
					if (flow_sid >= 0 && flow_sid < MAX_NUM_STATIONS && !flow_alert_sent[flow_sid]) {
						notif.add(NOTIFY_FLOW_ALERT, flow_sid, pd.lastrun.duration);
					}
				}
			}
		}
	}
	flow_start=0;
	//Added flow_gallons reset to station turn on.
	flow_gallons=0;
	flow_run_pulses = 0;
	flow_run_start_ms = millis();
	flow_sid = sid;
	if (sid < MAX_NUM_STATIONS) {
		flow_alert_sent[sid] = false;
	}

	if (os.set_station_bit(sid, 1, duration)) {
		notif.add(NOTIFY_STATION_ON, sid, duration);
#ifdef ENABLE_MATTER
		OSMatter::instance().update_station(sid, true);
		{
			unsigned char tqid = pd.station_qid[sid];
			if (tqid < pd.nqueue) {
				uint8_t pid = pd.queue[tqid].pid;
				if (pid < (uint8_t)pd.nprograms) {
					bool first = true;
					for (unsigned char i = 0; i < pd.nqueue; i++) {
						if (i == tqid) continue;
						if (pd.queue[i].pid == pid && os.is_running(pd.queue[i].sid)) {
							first = false; break;
						}
					}
					if (first) OSMatter::instance().update_program(pid, true);
				}
			}
		}
#endif
#ifdef ENABLE_RAINMAKER
		if (auto *rm = OSRainMaker::get()) {
			rm->update_station(sid, true);
			// Report program start when the first station of a real program begins running
			unsigned char tqid = pd.station_qid[sid];
			if (tqid < pd.nqueue) {
				uint8_t pid = pd.queue[tqid].pid;
				if (pid < (uint8_t)pd.nprograms) {
					bool first = true;
					for (unsigned char i = 0; i < pd.nqueue; i++) {
						if (i == tqid) continue;
						if (pd.queue[i].pid == pid && os.is_running(pd.queue[i].sid)) {
							first = false; break;
						}
					}
					if (first) rm->update_program(pid, true);
				}
			}
		}
#endif
	}

	// No-flow detection: start monitoring if this is a standard station and flow sensor is enabled
	if (os.iopts[IOPT_SENSOR1_TYPE] == SENSOR_TYPE_FLOW && os.get_station_type(sid) == STN_TYPE_STANDARD) {
		noflow_check_time = millis() + FLOW_ANOMALY_DELAY_MS;
		noflow_flow_snapshot = flow_count;
		noflow_check_sid = sid;
			flow_alert_check_sid = sid;
			flow_alert_check_time = millis() + FLOW_ALERT_EVAL_DELAY_MS;
	}
	// Cancel pipe burst check since a station is now running
	pipeburst_check_time = 0;
}

// after removing element q, update remaining stations in its group
void handle_shift_remaining_stations(RuntimeQueueStruct* q, unsigned char gid, time_os_t curr_time) {
	RuntimeQueueStruct *s = pd.queue;
	time_os_t q_end_time = q->st + q->dur;
	ulong remainder = 0;
	unsigned char invert_group_sched = os.iopts[IOPT_INVERT_GROUP_SCHEDULING];
	unsigned char sched_gid = (gid < NUM_SEQ_GROUPS) ? gid : NUM_SEQ_GROUPS;

	if (q_end_time > curr_time) { // remainder is non-zero
		remainder = (q->st < curr_time) ? q_end_time - curr_time : q->dur;
		for ( ; s < pd.queue + pd.nqueue; s++) {
			if (s == q || !os.is_sequential_station(s->sid)) {
				continue;
			}

			if (!invert_group_sched) {
				// Default mode: only shift stations in the same sequential group.
				if (os.get_station_gid(s->sid) != gid) {
					continue;
				}
			} else {
				unsigned char sid_gid = os.get_station_gid(s->sid);
				// In inverted mode, same non-P group runs parallel, so don't shift peers.
				if (gid != PARALLEL_GROUP_ID && sid_gid == gid) {
					continue;
				}
			}

			// only shift stations following current station
			if (s->st >= q_end_time) {
				s->st -= remainder;
				s->deque_time -= remainder;
			}
		}
	}
	if (pd.last_seq_stop_times[sched_gid] > remainder) {
		pd.last_seq_stop_times[sched_gid] -= remainder;
		pd.last_seq_stop_times[sched_gid] += 1;
	} else {
		pd.last_seq_stop_times[sched_gid] = 0;
	}
}

/** Turn off a running station immediately
 * Similar turn_off_station but assuming the station is currently running,
 * and this function does not perform logging, current detection, or notifications
 * Meant to be called in overcurrent situations to turn off a running zone right away
 */
void turn_off_running_station_immediate(unsigned char sid, time_os_t curr_time, unsigned char shift) {
	os.set_station_bit(sid, 0);
	os.apply_all_station_bits();

	unsigned char qid = pd.station_qid[sid];
	if (qid >= pd.nqueue) {
		return;
	}
	RuntimeQueueStruct *q = pd.queue + qid;
	unsigned char gid = os.get_station_gid(q->sid);
	unsigned char sched_gid = (gid < NUM_SEQ_GROUPS) ? gid : NUM_SEQ_GROUPS;
	unsigned char invert_group_sched = os.iopts[IOPT_INVERT_GROUP_SCHEDULING];

	if (shift && !os.iopts[IOPT_REMOTE_EXT_MODE] && (invert_group_sched || os.is_sequential_station(sid))) {
		handle_shift_remaining_stations(q, gid, curr_time);
	}

	int16_t station_delay = water_time_decode_signed(os.iopts[IOPT_STATION_DELAY_TIME]);
	if (q->st + q->dur + station_delay == pd.last_seq_stop_times[sched_gid]) { // if removing last station in group
		pd.last_seq_stop_times[sched_gid] = 0;
	}
	pd.dequeue(qid);
	pd.station_qid[sid] = 0xFF;
}

/** Turn off a station
 * This function turns off a scheduled station
 * writes a log record and determines if
 * the station should be removed from the queue
 */
void turn_off_station(unsigned char sid, time_os_t curr_time, unsigned char shift) {

	unsigned char qid = pd.station_qid[sid];
	// ignore request if trying to turn off a zone that's not even in the queue
	if (qid >= pd.nqueue)  {
		return;
	}
	RuntimeQueueStruct *q = pd.queue + qid;
	unsigned char force_dequeue = 0;
	unsigned char station_bit = os.is_running(sid);
	unsigned char gid = os.get_station_gid(q->sid);
	unsigned char sched_gid = (gid < NUM_SEQ_GROUPS) ? gid : NUM_SEQ_GROUPS;
	unsigned char invert_group_sched = os.iopts[IOPT_INVERT_GROUP_SCHEDULING];

	if (shift && !os.iopts[IOPT_REMOTE_EXT_MODE] && (invert_group_sched || os.is_sequential_station(sid))) {
		handle_shift_remaining_stations(q, gid, curr_time);
	}

	if (curr_time >= q->deque_time) {
		if (station_bit) {
			force_dequeue = 1;
		} else { // if already off just remove from the queue
			pd.dequeue(qid);
			pd.station_qid[sid] = 0xFF;
			return;
		}
	} else if (curr_time >= q->st + q->dur) { // end time and dequeue time are not equal due to master handling
		if (!station_bit) { return; }
	} //else { return; }

	#if defined(ARDUINO)
	int16_t current = (int16_t)os.read_current(true); // use ema value
	int16_t imin = os.get_imin();
	// if current is less than imin threshold and hardware type is AC or DC
	// send an station undercurrent alert
	if((current < imin) && (os.hw_type==HW_TYPE_AC || os.hw_type==HW_TYPE_DC)) {
		notif.add(NOTIFY_CURR_ALERT, sid, current, CURR_ALERT_TYPE_UNDER);
	}
	#endif

	os.set_station_bit(sid, 0);

#ifdef ENABLE_MATTER
	OSMatter::instance().update_station(sid, false);
	{
		uint8_t pid = qpid_decode(q->pid);
		if (pid > 0 && pid <= (uint8_t)pd.nprograms) {
			bool any_remaining = false;
			for (unsigned char i = 0; i < pd.nqueue; i++) {
				if (pd.queue + i == q) continue;
				if (qpid_decode(pd.queue[i].pid) == pid) { any_remaining = true; break; }
			}
			if (!any_remaining) OSMatter::instance().update_program(pid - 1, false);  // 0-based
		}
	}
#endif
#ifdef ENABLE_RAINMAKER
	if (auto *rm = OSRainMaker::get()) {
		rm->update_station(sid, false);
		// Report program done when the last station of a real program finishes
		uint8_t pid = qpid_decode(q->pid);
		if (pid > 0 && pid <= (uint8_t)pd.nprograms) {
			bool any_remaining = false;
			for (unsigned char i = 0; i < pd.nqueue; i++) {
				if (pd.queue + i == q) continue;
				if (qpid_decode(pd.queue[i].pid) == pid) { any_remaining = true; break; }
			}
			if (!any_remaining) rm->update_program(pid - 1, false);  // 0-based
		}
	}
#endif

	// RAH implementation of flow sensor
	if (flow_sid == sid) {
		if (flow_gallons > 1) {
			if(flow_stop <= flow_begin) flow_last_gpm = 0;
			else flow_last_gpm = (float) 60000 / (float)((flow_stop-flow_begin) / (flow_gallons - 1));
		}// RAH calculate GPM, 1 pulse per gallon
		else {flow_last_gpm = flow_short_run_rate();}  // fewer than two pulses after the 90 s window: use the whole run
		flow_last_volume = (float)flow_run_pulses * os.get_flow_volume_per_pulse();
		update_station_flow_average(sid, flow_last_gpm, os.get_flow_volume_per_pulse());
		flow_sid = -1;
			flow_alert_check_sid = -1;
			flow_alert_check_time = 0;
	}
	else { flow_last_gpm = 0; flow_last_volume = 0; } // RAH if not flow zone then record 0 gpm

	// check if the current time is past the scheduled start time,
	// because we may be turning off a station that hasn't started yet
	if (curr_time >= q->st) {
		uint8_t pid = qpid_decode(q->pid);
		if (pid > 0 && pid <= (uint8_t)pd.nprograms) {
			bool any_remaining = false;
			for (unsigned char i = 0; i < pd.nqueue; i++) {
				if (pd.queue + i == q) continue;
				if (qpid_decode(pd.queue[i].pid) == pid) { any_remaining = true; break; }
			}
			if (!any_remaining) {
				notif.add(NOTIFY_PROGRAM_END, pid - 1);
			}
		}
		bool skip_log = (sid < MAX_NUM_STATIONS) ? station_log_written_on_handoff[sid] : false;
		if (sid < MAX_NUM_STATIONS) {
			station_log_written_on_handoff[sid] = false;
		}

		// record lastrun log (only for non-master stations)
		if (!skip_log && os.status.mas != (sid + 1) && os.status.mas2 != (sid + 1)) {
			pd.lastrun.station = sid;
			pd.lastrun.program = qpid_decode(q->pid);
			pd.lastrun.duration = curr_time - q->st;
			pd.lastrun.endtime = curr_time;

			// log station run
			write_log(LOGDATA_STATION, curr_time); // LOG_TODO
#if defined(OS_ENABLE_IRRIGATION_EXT)
			irrig_ext_station_off(sid, pd.lastrun.duration, flow_last_volume);
#endif
			notif.add(NOTIFY_STATION_OFF, sid, pd.lastrun.duration);
			if (sid < MAX_NUM_STATIONS && !flow_alert_sent[sid]) {
				notif.add(NOTIFY_FLOW_ALERT, sid, pd.lastrun.duration);
			}
		}
	}

	// make necessary adjustments to sequential time stamps
	int16_t station_delay = water_time_decode_signed(os.iopts[IOPT_STATION_DELAY_TIME]);
	if (q->st + q->dur + station_delay == pd.last_seq_stop_times[sched_gid]) { // if removing last station in group
		pd.last_seq_stop_times[sched_gid] = 0;
	}

	if (force_dequeue) {
		pd.dequeue(qid);
		pd.station_qid[sid] = 0xFF;
	}
}

/** Process dynamic events
 * such as rain delay, rain sensing
 * and turn off stations accordingly
 */
void process_dynamic_events(time_os_t curr_time) {
	// check if rain is detected
	bool sn1 = false;
	bool sn2 = false;
	bool rd  = os.status.rain_delayed;
	bool en = os.status.enabled;

	if((os.iopts[IOPT_SENSOR1_TYPE] == SENSOR_TYPE_RAIN || os.iopts[IOPT_SENSOR1_TYPE] == SENSOR_TYPE_SOIL)
		 && os.status.sensor1_active)
		sn1 = true;

	if((os.iopts[IOPT_SENSOR2_TYPE] == SENSOR_TYPE_RAIN || os.iopts[IOPT_SENSOR2_TYPE] == SENSOR_TYPE_SOIL)
		 && os.status.sensor2_active)
		sn2 = true;

	unsigned char sid, s, bid, qid, igs, igs2, igrd;
	for(bid=0;bid<os.nboards;bid++) {
		igs = os.attrib_igs[bid];
		igs2= os.attrib_igs2[bid];
		igrd= os.attrib_igrd[bid];

		for(s=0;s<8;s++) {
			sid=bid*8+s;

			// ignore master stations because they are handled separately
			if (os.status.mas == sid+1) continue;
			if (os.status.mas2== sid+1) continue;
			// If this is a normal program (not a run-once or test program)
			// and either the controller is disabled, or
			// if raining and ignore rain bit is cleared
			// FIX ME
			qid = pd.station_qid[sid];
			if(qid >= pd.nqueue) continue;
			RuntimeQueueStruct *q = pd.queue + qid;

			if(q->pid>=99) continue;  // if this is a manually started program, proceed
			if(!en)	{q->deque_time=curr_time; turn_off_station(sid, curr_time);}  // if system is disabled, turn off zone
			if(rd && !(igrd&(1<<s))) {q->deque_time=curr_time; turn_off_station(sid, curr_time);}  // if rain delay is on and zone does not ignore rain delay, turn it off
			if(sn1&& !(igs &(1<<s))) {q->deque_time=curr_time; turn_off_station(sid, curr_time);}  // if sensor1 is on and zone does not ignore sensor1, turn it off
			if(sn2&& !(igs2&(1<<s))) {q->deque_time=curr_time; turn_off_station(sid, curr_time);}  // if sensor2 is on and zone does not ignore sensor2, turn it off
		}
	}
}

/* Scheduler
 * this function determines the appropriate start and dequeue times
 * of stations bound to master stations with on and off adjustments
 */
void handle_master_adjustments(time_os_t curr_time, RuntimeQueueStruct *q, unsigned char gid, ulong *seq_start_times, bool adjust_group_timeline) {

	int16_t start_adj = 0;
	int16_t dequeue_adj = 0;

	for (unsigned char mas = MASTER_1; mas < NUM_MASTER_ZONES; mas++) {

		unsigned char masid = os.masters[mas][MASOPT_SID];

		if (masid && os.bound_to_master(q->sid, mas)) {

			int16_t mas_on_adj = os.get_on_adj(mas);
			int16_t mas_off_adj = os.get_off_adj(mas);

			start_adj = min(start_adj, mas_on_adj);
			dequeue_adj = max(dequeue_adj, mas_off_adj);
		}
	}

	// in case of negative master on adjustment
	// push back station's start time to allow sufficient time to turn on master
	if (q->st - curr_time <= abs(start_adj)) {
		q->st += abs(start_adj);
		if (adjust_group_timeline && gid < NUM_SCHED_GROUPS) {
			seq_start_times[gid] += abs(start_adj);
		}
	}

	q->deque_time = q->st + q->dur + dequeue_adj;
}

/** Scheduler
 * This function loops through the queue
 * and schedules the start time of each station
 * If qo>0, new stations (whose st=0) will be scheduled
 * preemptively, before existing queued stations
 */
void schedule_all_stations(time_os_t curr_time, unsigned char qo) {
	ulong con_start_time = curr_time;   // concurrent start time
	// if the queue is paused, make sure the start time is after the scheduled pause ends
	if (os.status.pause_state) {
		con_start_time += os.pause_timer;
	}
	int16_t station_delay = water_time_decode_signed(os.iopts[IOPT_STATION_DELAY_TIME]);
	unsigned char re = os.iopts[IOPT_REMOTE_EXT_MODE];
	unsigned char invert_group_sched = (os.iopts[IOPT_INVERT_GROUP_SCHEDULING] && !re);

	RuntimeQueueStruct *q = NULL;
	unsigned char gid;

	if (invert_group_sched) {
		unsigned char class_present[NUM_SCHED_GROUPS];
		ulong class_duration[NUM_SCHED_GROUPS];
		ulong class_start[NUM_SCHED_GROUPS];
		ulong class_cursor[NUM_SCHED_GROUPS];
		unsigned char class_order[NUM_SCHED_GROUPS];
		unsigned char class_order_len = 0;
		memset(class_present, 0, sizeof(class_present));
		memset(class_duration, 0, sizeof(class_duration));
		memset(class_start, 0, sizeof(class_start));
		memset(class_cursor, 0, sizeof(class_cursor));

		for (q = pd.queue; q < pd.queue + pd.nqueue; q++) {
			if (q->st || !q->dur) continue;
			unsigned char raw_gid = os.get_station_gid(q->sid);
			unsigned char sched_gid = (raw_gid < NUM_SEQ_GROUPS) ? raw_gid : NUM_SEQ_GROUPS;

			if (!class_present[sched_gid]) {
				class_present[sched_gid] = 1;
				class_order[class_order_len++] = sched_gid;
			}

			if (raw_gid == PARALLEL_GROUP_ID) {
				class_duration[sched_gid] += q->dur + station_delay;
			} else {
				class_duration[sched_gid] = max(class_duration[sched_gid], (ulong)q->dur);
			}
		}

		ulong base_start = con_start_time;
		if (qo > 0) {
			ulong inserted_total = 0;
			for (unsigned char i = 0; i < class_order_len; i++) {
				inserted_total += class_duration[class_order[i]] + station_delay;
			}

			for (q = pd.queue; q < pd.queue + pd.nqueue; q++) {
				if (!q->st || !q->dur) continue;

				if (curr_time >= q->st && curr_time < q->st + q->dur) {
					turn_off_station(q->sid, curr_time);
					ulong remaining = q->dur - (curr_time - q->st);
					q->st = curr_time + inserted_total;
					q->dur = remaining;
					q->deque_time += inserted_total;
				} else if (curr_time < q->st) {
					q->st += inserted_total;
					q->deque_time += inserted_total;
				}
			}
		} else {
			ulong latest_end = 0;
			for (q = pd.queue; q < pd.queue + pd.nqueue; q++) {
				if (!q->st || !q->dur) continue;
				ulong q_end = q->st + q->dur;
				if (q_end > latest_end) latest_end = q_end;
			}
			if (latest_end > curr_time) {
				base_start = latest_end + station_delay;
			}
		}

		ulong cursor = base_start;
		for (unsigned char i = 0; i < class_order_len; i++) {
			unsigned char sched_gid = class_order[i];
			class_start[sched_gid] = cursor;
			class_cursor[sched_gid] = cursor;
			cursor += class_duration[sched_gid] + station_delay;
		}

		for (q = pd.queue; q < pd.queue + pd.nqueue; q++) {
			if (q->st || !q->dur) continue;
			unsigned char raw_gid = os.get_station_gid(q->sid);
			unsigned char sched_gid = (raw_gid < NUM_SEQ_GROUPS) ? raw_gid : NUM_SEQ_GROUPS;

			if (raw_gid == PARALLEL_GROUP_ID) {
				q->st = class_cursor[sched_gid];
				class_cursor[sched_gid] += q->dur + station_delay;
				handle_master_adjustments(curr_time, q, sched_gid, class_cursor, true);
			} else {
				q->st = class_start[sched_gid];
				handle_master_adjustments(curr_time, q, sched_gid, class_cursor, false);
			}

			if (!os.status.program_busy) {
				os.status.program_busy = 1;
				if(os.iopts[IOPT_SENSOR1_TYPE] == SENSOR_TYPE_FLOW) {
					os.flowcount_log_start = flow_count;
					os.sensor1_active_lasttime = curr_time;
				}
			}
		}

		memset(pd.last_seq_stop_times, 0, sizeof(time_os_t) * NUM_SCHED_GROUPS);
		for (unsigned char i = 0; i < class_order_len; i++) {
			unsigned char sched_gid = class_order[i];
			ulong class_end = class_start[sched_gid] + class_duration[sched_gid];
			if (class_end > curr_time) {
				pd.last_seq_stop_times[sched_gid] = class_end;
			}
		}

		return;
	}

	unsigned char stagger[NUM_SEQ_GROUPS]; // different sequential groups will be staggered by 1 second from each other
	memset(stagger, 0, NUM_SEQ_GROUPS);
	// go through the queue and see if there is any scheduled zone for each sequential group
	for(q=pd.queue;q<pd.queue+pd.nqueue;q++) {
		if(q->st || (!q->dur)) continue; // if this element already has a start time or is marked for reset, skip
		gid = os.get_station_gid(q->sid);
		if (gid < NUM_SEQ_GROUPS) {
			stagger[gid] = 1; // mark this group
		}
	}
	for(unsigned char i=1;i<NUM_SEQ_GROUPS;i++) {
		stagger[i] += stagger[i-1]; // accumulate stagger time
	}

	ulong seq_start_times[NUM_SCHED_GROUPS];  // sequential start times
	ulong seq_adjustments[NUM_SEQ_GROUPS];  // adjustment amounts for insert-to-front
	memset(seq_start_times, 0, sizeof(seq_start_times));
	memset(seq_adjustments, 0, sizeof(seq_adjustments));

	// If qo>0, new zones will preempt existing, so calculate adjustment amounts first
	if (qo>0) {
		// First pass: calculate how much time new zones will need for each sequential group
		for(q=pd.queue;q<pd.queue+pd.nqueue;q++) {
			if(q->st) continue; // skip already scheduled zones
			if(!q->dur) continue; // skip zones marked for reset

			gid = os.get_station_gid(q->sid);

			// Only calculate adjustments for sequential stations
			if (os.is_sequential_station(q->sid) && !re && gid < NUM_SEQ_GROUPS) {
				seq_adjustments[gid] += q->dur + station_delay;
			}
		}

		// Second pass: adjust existing queued zones (those with st > 0)
		for(q=pd.queue;q<pd.queue+pd.nqueue;q++) {
			if(!q->st) continue; // skip new zones (will be scheduled later)
			if(!q->dur) continue; // skip zones marked for reset

			// Only adjust sequential stations
			if (!os.is_sequential_station(q->sid) || re) continue;

			gid = os.get_station_gid(q->sid);
			if (gid >= NUM_SEQ_GROUPS) continue;
			ulong adjustment = seq_adjustments[gid] + stagger[gid];
			if (adjustment == 0) continue; // no adjustment needed for this group

			// Only adjust sequential stations in the same group
			// If station is currently running
			if (curr_time >= q->st && curr_time < q->st + q->dur) {
				turn_off_station(q->sid, curr_time); // TODO: double check the logic
				ulong remaining = q->dur - (curr_time - q->st);
				q->st = curr_time + adjustment;
				q->dur = remaining;
				q->deque_time += adjustment;
			}
			// If station is waiting to run
			else if (curr_time < q->st) {
				q->st += adjustment;
				q->deque_time += adjustment;
			}
			// Update last_seq_stop_times
			unsigned char sched_gid = (gid < NUM_SEQ_GROUPS) ? gid : NUM_SEQ_GROUPS;
			if (q->st + q->dur > pd.last_seq_stop_times[sched_gid]) {
				pd.last_seq_stop_times[sched_gid] = q->st + q->dur;
			}
		}

		// Set sequential start times to current time (or after pause)
	for(unsigned char i=0;i<NUM_SEQ_GROUPS;i++) {
			seq_start_times[i] = con_start_time + stagger[i];
		}
	}
	else {
		// Original behavior: append new zones after existing ones
		for(unsigned char i=0;i<NUM_SEQ_GROUPS;i++) {
			seq_start_times[i] = con_start_time + stagger[i];
		// if the sequential queue already has stations running
		if (pd.last_seq_stop_times[i] > curr_time) {
			seq_start_times[i] = pd.last_seq_stop_times[i] + station_delay;
		}
	}
	}

	con_start_time += (stagger[NUM_SEQ_GROUPS-1] + 1); // shift con_start_time to be 1 second after accumulated stagger time

	// Third pass (or second pass if qo==0): schedule new zones (those with st=0)
	for(q=pd.queue;q<pd.queue+pd.nqueue;q++) {
		if(q->st) continue; // if this queue element has already been scheduled, skip
		if(!q->dur) continue; // if the element has been marked to reset, skip
		gid = os.get_station_gid(q->sid);
		unsigned char sched_gid = (gid < NUM_SEQ_GROUPS) ? gid : NUM_SEQ_GROUPS;

		// use sequential scheduling per sequential group
		// apply station delay time
		if (os.is_sequential_station(q->sid) && !re && gid < NUM_SEQ_GROUPS) {
			q->st = seq_start_times[gid];
			seq_start_times[gid] += q->dur;
			seq_start_times[gid] += station_delay; // add station delay time
			handle_master_adjustments(curr_time, q, sched_gid, seq_start_times, true);
		} else {
			// otherwise, concurrent scheduling
			q->st = con_start_time;
			// stagger concurrent stations by 1 second
			con_start_time+=1;
			handle_master_adjustments(curr_time, q, sched_gid, seq_start_times, false);
		}

		if (!os.status.program_busy) {
			os.status.program_busy = 1;  // set program busy bit
			// start flow count
			if(os.iopts[IOPT_SENSOR1_TYPE] == SENSOR_TYPE_FLOW) {  // if flow sensor is connected
				os.flowcount_log_start = flow_count;
				os.sensor1_active_lasttime = curr_time;
			}
		}
	}

	// For debugging: print out queued elements
#if defined(ENABLE_DEBUG)
	DEBUG_PRINTLN("queue:");
	for(q=pd.queue;q<pd.queue+pd.nqueue;q++) {
		DEBUG_PRINT("[");
		DEBUG_PRINT(q->sid);
		DEBUG_PRINT(",pid=");
		DEBUG_PRINT(qpid_decode(q->pid));
		DEBUG_PRINT(",dur=");
		DEBUG_PRINT(q->dur);
		DEBUG_PRINT(",");
		DEBUG_PRINT(q->st);
		DEBUG_PRINT("(");
		DEBUG_PRINT(hour(q->st));
		DEBUG_PRINT(":");
		DEBUG_PRINT(minute(q->st));
		DEBUG_PRINT(":");
		DEBUG_PRINT(second(q->st));
		DEBUG_PRINTLN(")]");
	}
	DEBUG_PRINTLN("");
#endif
}

/** Immediately reset all stations
 * No log records will be written
 * This function is similar to reset_all_stations but is meant for
 * overcurrent situation to quickly turn off zones that are affected
 */
void reset_all_stations_immediate(bool running_ones_only) {
	if(running_ones_only) {
		RuntimeQueueStruct *q = NULL;
		time_os_t currtime = os.now_tz();
		// first round, quickly turn off the zones and mark them for dequeue
		for(q=pd.queue;q<pd.queue+pd.nqueue;q++) {
			unsigned char sid = q->sid;
			if(os.is_running(sid)) { // only turn off running stations
				q->deque_time = currtime;
				os.set_station_bit(sid, 0);
			}
			os.apply_all_station_bits();
		}
		// second round, properly dequeu the marked ones
		// for removing selected elements, must traverse the queue backward
		for(q=pd.queue+pd.nqueue-1;q>=pd.queue;q--) {
			if(q->deque_time == currtime) {
				// shift remaining stations (ssta=1)
				turn_off_running_station_immediate(q->sid, currtime, 0);
			}
		}
	} else {
	os.clear_all_station_bits();
	os.apply_all_station_bits();
	pd.reset_runtime();
	pd.clear_pause();
#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
	// Belt-and-suspenders: re-send OFF to every configured Zigbee station.
	// clear_all_station_bits() already routes through switch_special_station
	// for stations whose bit was set, but a previous send may have failed and
	// left the physical valve open. This sweep ensures recovery; the verify
	// queue confirms delivery and retries on mismatch.
	sensor_zigbee_gw_force_off_all_stations();
#endif
}
}

/** Reset all stations
 * Stations will be logged
 */
void reset_all_stations(bool running_ones_only) {
	if(running_ones_only) {
		RuntimeQueueStruct *q;
		time_os_t currtime = os.now_tz();
		// for removing selected elements, must traverse the queue backward
		for(q=pd.queue+pd.nqueue-1;q>=pd.queue;q--) {
			if(os.is_running(q->sid)) { // only reset running stations
				q->deque_time = currtime;
				// shift remaining stations (ssta=1)
				turn_off_station(q->sid, currtime, 0);
			}
		}
	} else {
		// traverse runtime queue and assign every station's duration to 0
		// which causes them to be dequeued in the next processing cycle
		RuntimeQueueStruct *q;
		for(q=pd.queue;q<pd.queue+pd.nqueue;q++) {
			q->dur = 0;
		}
#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
		// Belt-and-suspenders for the global "Stop All Stations" path: actively
		// resend OFF to every Zigbee station so a previously-failed off frame
		// still gets delivered. Verify queue handles confirmation/retry.
		sensor_zigbee_gw_force_off_all_stations();
#endif

		// Also delete any temporary "Run-Once with repeat" ad-hoc programs
		// when resetting all stations (e.g., /cv?rsn=1). A global stop is an
		// explicit "cancel everything" by the user, so these temporary programs
		// are removed unconditionally - even if they are currently between
		// repeat intervals (not queued right now). Otherwise such a program
		// would re-fire at its next interval and appear to "repeat endlessly".
		for (int i = 0; i < pd.nprograms; i++) {
			ProgramStruct p;
			pd.read(i, &p);
			if (strncmp(p.name, "Run-Once with repeat", 20) == 0) {
				// Mark any still-queued stations of this program for dequeue.
				uint8_t run_once_pid = i + 1;
				for (int j = 0; j < pd.nqueue; j++) {
					if (pd.queue[j].pid == run_once_pid || pd.queue[j].pid == (run_once_pid | 0x80)) {
						pd.queue[j].dur = 0;
					}
				}
				pd.del(i);
				i--;  // adjust index after deletion
			}
		}
	}
}

/**
 * @brief Stop zones of a program
 * pid > 0: stop program pid-1
 *
 * @param pid
 */
void stop_program(unsigned char pid) {
	DEBUG_PRINT("Stopping program ");DEBUG_PRINTLN(pid);
	//time_os_t curr_time = os.now_tz();
	ProgramStruct prog;
	if ((pid>0)&&(pid<255)) {
		pd.read(pid-1, &prog);
		unsigned char sid, bid, s;
		for(sid=0;sid<os.nstations;sid++) {
			if ((os.status.mas==sid+1) || (os.status.mas2==sid+1))
				continue;
			bid=sid>>3;
			s=sid&0x07;
			if (prog.durations[sid] && !(os.attrib_dis[bid]&(1<<s))) {
				DEBUG_PRINT("Stopping station ");DEBUG_PRINTLN(sid);
				// mark stations of this program to have 0 duration
				// match by decoded pid (handles both normal and manually-started programs)
				// or by station id as fallback
				int qi;
				RuntimeQueueStruct *q;
				for(qi=pd.nqueue-1;qi>=0;qi--) {
					q=pd.queue+qi;
					if (qpid_decode(q->pid)==pid || q->sid==sid) {
						q->dur=0;
					}
				}
			}
		}
	}

	// Also delete any temporary "Run-Once with repeat" ad-hoc programs
	// that may have been created from this program's manual start with repetitions
	for (int i = 0; i < pd.nprograms; i++) {
		ProgramStruct p;
		pd.read(i, &p);
		if (strncmp(p.name, "Run-Once with repeat", 20) == 0) {
			// Always remove ad-hoc repeat programs when an explicit stop is
			// requested for a program. Otherwise, a run-once repeat currently
			// between intervals (no queued station right now) survives and fires
			// again at the next interval.
			uint8_t run_once_pid = i + 1;
			for (int j = pd.nqueue - 1; j >= 0; j--) {
				RuntimeQueueStruct *q = &pd.queue[j];
				if (q->pid == run_once_pid || q->pid == (run_once_pid | 0x80)) {
					// Mark for dequeue (duration = 0)
					q->dur = 0;
				}
			}
			pd.del(i);
			i--;  // adjust index after deletion
		}
	}

	DEBUG_PRINTLN("Done");
}

/** Manually start a program
 * If pid==0, this is a test program (1 minute per station)
 * If pid==255, this is a short test program (2 second per station)
 * If pid > 0. run program pid-1
 */
// usa: 1 = apply the program's sensor adjustment, 0 = sensor factor 100 %,
//      255 (default, legacy OpenSprinklerShop behaviour) = always apply it.
void manual_start_program(unsigned char pid, unsigned char uwt, unsigned char qo, unsigned char usa) {
	boolean match_found = false;
	// Track which real program is being run manually so the UI can display correct program name/progress
	pd.current_mpid = (pid > 0 && pid < 255) ? pid : 0;
	if (uwt != 255)
		reset_all_stations_immediate();
	ProgramStruct prog;
	ulong dur;
	unsigned char sid, bid, s;
	unsigned char ns = os.nstations;
	unsigned char order[ns];
	// prefill with default order: ascending by index
	for(sid=0;sid<ns;sid++) {
		order[sid] = sid;
	}

	unsigned char wl = uwt?os.iopts[IOPT_WATER_PERCENTAGE]:100;
	double prog_adjust = 1.0;
	if ((pid>0)&&(pid<255)) {
		pd.read(pid-1, &prog);
		if (uwt == 255) uwt = prog.use_weather;
		if(uwt) wl = os.iopts[IOPT_WATER_PERCENTAGE];
		if (usa != 0) prog_adjust = calc_sensor_watering(pid-1);
		notif.add(NOTIFY_PROGRAM_SCHED, pid-1, wl, 1);
		// get station ordering from program name
		prog.gen_station_runorder(1, order);
	}

	for(unsigned char oi=0;oi<ns;oi++) {
		sid=order[oi];
		bid=sid>>3;
		s=sid&0x07;
		// skip if the station is a master station (because master cannot be scheduled independently
		if ((os.status.mas==sid+1) || (os.status.mas2==sid+1))
			continue;
		dur = 60;
		if(pid==255)  dur=2;
		else if(pid>0)
			dur = water_time_resolve(prog.durations[sid]);
		if(uwt) {
			dur = dur * wl / 100;
		}
		if((pid>0)&&(pid<255)) {
			dur = (ulong)(dur * prog_adjust);
		}
		if(dur>0 && !(os.attrib_dis[bid]&(1<<s))) {
			RuntimeQueueStruct *q = pd.enqueue();
			if (q) {
				q->st = 0;
				q->dur = dur;
				q->sid = sid;
				// Encode real 1-based pid with bit 7 set (manual flag).
				// This preserves the >= 99 sensor/rain bypass check while
				// allowing the /js status output to decode the real program number.
				q->pid = (pid > 0 && pid < 255) ? (pid | 0x80) : 254;
				match_found = true;
			}
		}
	}
	if(match_found) {
		schedule_all_stations(os.now_tz(), qo);
	}
}


// ================================
// ====== LOGGING FUNCTIONS =======
// ================================
#if defined(ARDUINO)
char LOG_PREFIX[] = "/logs/";
#else
char LOG_PREFIX[] = "./logs/";
#endif

/** Generate log file name
 * Log files will be named /logs/xxxxx.txt
 */
void make_logfile_name(char *name) {
#if defined(ARDUINO)
	#if !defined(ESP8266) && !defined(ESP32)
	sd.chdir("/");
	#endif
#endif
	// hack: name usually points into tmp_buffer itself, so park a copy at the
	// end of the buffer first. The parking space holds 9 characters; a longer
	// name (only possible through a malformed request) is cut instead of
	// running past the buffer.
	char *park = tmp_buffer + TMP_BUFFER_SIZE - 10;
	size_t name_len = strnlen(name, 9);
	memmove(park, name, name_len);
	park[name_len] = 0;
	strcpy(tmp_buffer, LOG_PREFIX);
#if defined(ESP8266) || defined(ESP32)
	LittleFS.mkdir(tmp_buffer);
#endif
	strcat(tmp_buffer, park);
	strcat_P(tmp_buffer, PSTR(".txt"));
}

/* To save RAM space, we store log type names
 * in program memory, and each name
 * must be strictly two characters with an ending 0
 * so each name is 3 characters total
 */
static const char log_type_names[] PROGMEM =
	"  \0"
	"s1\0"
	"rd\0"
	"wl\0"
	"fl\0"
	"s2\0"
	"cu\0";

/** Space left in tmp_buffer for an append of at most TMP_BUFFER_SIZE bytes in all:
 *  0 when that much is used, so the size passed to snprintf never wraps around. */
static inline size_t tmp_room() {
	size_t len = strlen(tmp_buffer);
	return len < TMP_BUFFER_SIZE ? TMP_BUFFER_SIZE - len : 0;
}

void write_flow_log(double volume, uint8_t unitid, ulong duration, time_os_t curr_time) {
	if (!os.iopts[IOPT_ENABLE_LOGGING]) return;

	snprintf(tmp_buffer, TMP_BUFFER_SIZE, "%lu", curr_time / 86400);
	make_logfile_name(tmp_buffer);

#if defined(ARDUINO)
	#if defined(ESP8266) || defined(ESP32)
	File file = LittleFS.open(tmp_buffer, "r+");
	if(!file) {
		#if defined(ESP8266)
		FSInfo fs_info;
		LittleFS.info(fs_info);
		if(fs_info.totalBytes < fs_info.usedBytes + fs_info.blockSize * 4) {
			for(unsigned char i=0;i<7;i++) delete_log_oldest();
		}
		#else
		if(fs_free_bytes(2048 * 4) < 2048 * 4) {
			for(unsigned char i=0;i<7;i++) delete_log_oldest();
		}
		#endif
		file = LittleFS.open(tmp_buffer, "w");
		if(!file) return;
	}
	file.seek(0, SeekEnd);
	#else
	sd.chdir("/");
	if (sd.chdir(LOG_PREFIX) == false) {
		if (sd.mkdir(LOG_PREFIX) == false) return;
	}
	SdFile file;
	int ret = file.open(tmp_buffer, O_CREAT | O_WRITE );
	file.seekEnd();
	if(!ret) return;
	#endif
#else
	struct stat st;
	if(stat(get_filename_fullpath(LOG_PREFIX), &st)) {
		if(mkdir(get_filename_fullpath(LOG_PREFIX), S_IRUSR | S_IWUSR | S_IXUSR | S_IRGRP | S_IWGRP | S_IXGRP | S_IROTH | S_IWOTH | S_IXOTH)) return;
	}
	FILE *file;
	file = fopen(get_filename_fullpath(tmp_buffer), "rb+");
	if(!file) {
		file = fopen(get_filename_fullpath(tmp_buffer), "wb");
		if (!file) return;
	}
	fseek(file, 0, SEEK_END);
#endif

	strcpy_P(tmp_buffer, PSTR("["));
#if defined(ARDUINO)
	dtostrf(volume, 0, 2, tmp_buffer + strlen(tmp_buffer));
#else
	snprintf(tmp_buffer + strlen(tmp_buffer), tmp_room(), "%.2f", volume);
#endif
	snprintf(tmp_buffer + strlen(tmp_buffer), tmp_room(), ",\"fl\",%lu,%lu,%u]\r\n", duration, curr_time, unitid);

#if defined(ARDUINO)
	#if defined(ESP8266) || defined(ESP32)
	file.write((const uint8_t*)tmp_buffer, strlen(tmp_buffer));
	file.close();
	#else
	file.write(tmp_buffer);
	file.close();
	#endif
#else
	fputs(tmp_buffer, file);
	fclose(file);
#endif
}

/** write run record to log on SD card */
void write_log(unsigned char type, time_os_t curr_time) {

	if (!os.iopts[IOPT_ENABLE_LOGGING]) return;

	// file name will be logs/xxxxx.tx where xxxxx is the day in epoch time
	snprintf (tmp_buffer, TMP_BUFFER_SIZE, "%lu", curr_time / 86400);
	make_logfile_name(tmp_buffer);

	// Step 1: open file if exists, or create new otherwise,
	// and move file pointer to the end
#if defined(ARDUINO) // prepare log folder for Arduino

	#if defined(ESP8266) || defined(ESP32)
	File file = LittleFS.open(tmp_buffer, "r+");
	if(!file) {
		#if defined(ESP8266)
		FSInfo fs_info;
		LittleFS.info(fs_info);

		// check if we are getting close to run out of space, and delete some oldest files
		if(fs_info.totalBytes < fs_info.usedBytes + fs_info.blockSize * 4) {
			// delete the oldest 7 files (1 week of log)
			for(unsigned char i=0;i<7;i++)	delete_log_oldest();
		}
		#else
		// check if we are getting close to run out of space, and delete some oldest files
		if(fs_free_bytes(2048 * 4) < 2048 * 4) {
			// delete the oldest 7 files (1 week of log)
			for(unsigned char i=0;i<7;i++)	delete_log_oldest();
		}
		#endif
		file = LittleFS.open(tmp_buffer, "w");
		if(!file) return;
	}
	file.seek(0, SeekEnd);
	#else
	sd.chdir("/");
	if (sd.chdir(LOG_PREFIX) == false) {
		// create dir if it doesn't exist yet
		if (sd.mkdir(LOG_PREFIX) == false) {
			return;
		}
	}
	SdFile file;
	int ret = file.open(tmp_buffer, O_CREAT | O_WRITE );
	file.seekEnd();
	if(!ret) {
		return;
	}
	#endif

#else // prepare log folder for RPI/LINUX
	struct stat st;
	if(stat(get_filename_fullpath(LOG_PREFIX), &st)) {
		if(mkdir(get_filename_fullpath(LOG_PREFIX), S_IRUSR | S_IWUSR | S_IXUSR | S_IRGRP | S_IWGRP | S_IXGRP | S_IROTH | S_IWOTH | S_IXOTH)) {
			return;
		}
	}
	FILE *file;
	file = fopen(get_filename_fullpath(tmp_buffer), "rb+");
	if(!file) {
		file = fopen(get_filename_fullpath(tmp_buffer), "wb");
		if (!file)	return;
	}
	fseek(file, 0, SEEK_END);
#endif	// prepare log folder

	// Step 2: prepare data buffer
	strcpy_P(tmp_buffer, PSTR("["));

	if(type == LOGDATA_STATION) {
		size_t size = strlen(tmp_buffer);
		snprintf(tmp_buffer + size, TMP_BUFFER_SIZE - size , "%d", pd.lastrun.program);
		strcat_P(tmp_buffer, PSTR(","));
		size = strlen(tmp_buffer);
		snprintf(tmp_buffer + size, TMP_BUFFER_SIZE - size , "%d", pd.lastrun.station);
		strcat_P(tmp_buffer, PSTR(","));
		// duration is unsigned integer
		size = strlen(tmp_buffer);
		snprintf(tmp_buffer + size, TMP_BUFFER_SIZE - size , "%lu", (ulong)pd.lastrun.duration);

	} else {
		ulong lvalue=0;
		if(type==LOGDATA_FLOWSENSE) {
			lvalue = (flow_count>os.flowcount_log_start)?(flow_count-os.flowcount_log_start):0;
		}

		size_t size = strlen(tmp_buffer);
		snprintf(tmp_buffer + size, TMP_BUFFER_SIZE - size , "%lu", lvalue);
		strcat_P(tmp_buffer, PSTR(",\""));
		strcat_P(tmp_buffer, log_type_names+type*3);
		strcat_P(tmp_buffer, PSTR("\","));

		switch(type) {
			case LOGDATA_FLOWSENSE:
				lvalue = (curr_time>os.sensor1_active_lasttime)?(curr_time-os.sensor1_active_lasttime):0;
				break;
			case LOGDATA_SENSOR1:
				lvalue = (curr_time>os.sensor1_active_lasttime)?(curr_time-os.sensor1_active_lasttime):0;
				break;
			case LOGDATA_SENSOR2:
				lvalue = (curr_time>os.sensor2_active_lasttime)?(curr_time-os.sensor2_active_lasttime):0;
				break;
			case LOGDATA_RAINDELAY:
				lvalue = (curr_time>os.raindelay_on_lasttime)?(curr_time-os.raindelay_on_lasttime):0;
				break;
			case LOGDATA_WATERLEVEL:
				lvalue = os.iopts[IOPT_WATER_PERCENTAGE];
				break;
		}
		size = strlen(tmp_buffer);
		snprintf(tmp_buffer + size, TMP_BUFFER_SIZE - size , "%lu", lvalue);
	}
	strcat_P(tmp_buffer, PSTR(","));
	size_t size = strlen(tmp_buffer);
	snprintf(tmp_buffer + size, TMP_BUFFER_SIZE - size , "%lu", curr_time);
	if((os.iopts[IOPT_SENSOR1_TYPE]==SENSOR_TYPE_FLOW) && (type==LOGDATA_STATION)) {
		// RAH implementation of flow sensor
		strcat_P(tmp_buffer, PSTR(","));
		#if defined(ARDUINO)
		dtostrf(flow_last_gpm,5,2,tmp_buffer+strlen(tmp_buffer));
		#else
		snprintf(tmp_buffer+strlen(tmp_buffer), tmp_room(), "%5.2f", flow_last_gpm);
		#endif
		// metered volume of this run (flow units), 6th field of a station record
		strcat_P(tmp_buffer, PSTR(","));
		#if defined(ARDUINO)
		dtostrf(flow_last_volume,0,2,tmp_buffer+strlen(tmp_buffer));
		#else
		snprintf(tmp_buffer+strlen(tmp_buffer), tmp_room(), "%.2f", flow_last_volume);
		#endif
	}
	strcat_P(tmp_buffer, PSTR("]\r\n"));

#if defined(ARDUINO)
	#if defined(ESP8266) || defined(ESP32)
	file.write((const uint8_t*)tmp_buffer, strlen(tmp_buffer));
	#else
	file.write(tmp_buffer);
	#endif
	file.close();
#else
	fwrite(tmp_buffer, 1, strlen(tmp_buffer), file);
	fclose(file);
#endif
}

#if defined(ESP8266)
bool delete_log_oldest() {
	Dir dir = LittleFS.openDir(LOG_PREFIX);
	time_os_t oldest_t = ULONG_MAX;
	String oldest_fn;
	while (dir.next()) {
		time_os_t t = dir.fileCreationTime();
		if(t<oldest_t) {
			oldest_t = t;
			oldest_fn = dir.fileName();
		}
	}
	if(oldest_fn.length()>0) {
		DEBUG_PRINT(F("deleting "))
		DEBUG_PRINTLN(LOG_PREFIX+oldest_fn);
		LittleFS.remove(LOG_PREFIX+oldest_fn);
		return true;
	} else {
		return false;
	}
}
#elif defined(ESP32)
bool delete_log_oldest() {
	File dir = LittleFS.open(LOG_PREFIX);
	time_os_t oldest_t = ULONG_MAX;
	File oldest;
	if (!dir.isDirectory()) {
		DEBUG_PRINTLN(F("delete_log_oldest: not a directory"));
		return false;
	}
	File file = dir.openNextFile();
	while (file) {
		time_os_t t = file.getLastWrite();
		if(t<oldest_t) {
			oldest_t = t;
			oldest = file;
		}
		file = dir.openNextFile();
	}
	if(oldest.available()) {
		DEBUG_PRINT(F("deleting "))
		DEBUG_PRINTLN(oldest.name());
		LittleFS.remove(dir.name() + String("/") + oldest.name());
		return true;
	} else {
		return false;
	}
}
#endif

/** Delete log file
 * If name is 'all', delete all logs
 */
void delete_log(char *name) {
	if (!os.iopts[IOPT_ENABLE_LOGGING]) return;
#if defined(ARDUINO)

	#if defined(ESP8266)
	if (strncmp(name, "all", 3) == 0) {
		// delete all log files
		Dir dir = LittleFS.openDir(LOG_PREFIX);
		while (dir.next()) {
			LittleFS.remove(LOG_PREFIX+dir.fileName());
		}
	} else {
		// delete a single log file
		make_logfile_name(name);
		if(!LittleFS.exists(tmp_buffer)) return;
		LittleFS.remove(tmp_buffer);
	}
	#elif defined(ESP32)
	if (strncmp(name, "all", 3) == 0) {
		// delete all log files
		File dir = LittleFS.open(LOG_PREFIX);
		if (!dir.isDirectory()) {
			DEBUG_PRINTLN(F("delete_log: not a directory"));
			return;
		}
		File file = dir.openNextFile();
		while (file) {
			LittleFS.remove(dir.name() + String("/") + file.name());
			file = dir.openNextFile();
		}
	} else {
		// delete a single log file
		make_logfile_name(name);
		if(!LittleFS.exists(tmp_buffer)) return;
		LittleFS.remove(tmp_buffer);
	}
	#else
	if (strncmp(name, "all", 3) == 0) {
		// delete the log folder
		SdFile file;

		if (sd.chdir(LOG_PREFIX)) {
			// delete the whole log folder
			sd.vwd()->rmRfStar();
		}
	} else {
		// delete a single log file
		make_logfile_name(name);
		if (!sd.exists(tmp_buffer))  return;
		sd.remove(tmp_buffer);
	}
	#endif

#else // delete_log implementation for RPI/LINUX
	if (strncmp(name, "all", 3) == 0) {
		// delete the log folder
		rmdir(get_filename_fullpath(LOG_PREFIX));
		return;
	} else {
		make_logfile_name(name);
		remove(get_filename_fullpath(tmp_buffer));
	}
#endif
}

/** Perform network check
 * This function pings the router
 * to check if it's still online.
 * If not, it re-initializes Ethernet controller.
 */
/** Perform network check
 * This function pings the router/gateway
 * to check if it's still online.
 * Unified implementation for ESP8266, ESP32, and Linux/OSPi
 */
static void check_network() {
#if defined(OS_AVR)
	// do not perform network checking if the controller has just started, or if a program is running
	if (os.status.program_busy) {return;}

	// check network condition periodically
	if (os.status.req_network) {
		os.status.req_network = 0;
		// change LCD icon to indicate it's checking network
		if (!ui_state) {
			os.lcd.setCursor(LCD_CURSOR_NETWORK, 1);
			os.lcd.write('>');
		}

		boolean failed = false;
		// todo: ping gateway ip
		if (failed)  {
			if(os.status.network_fails<3)  os.status.network_fails++;
		}
		else os.status.network_fails=0;
		// if failed more than 3 times, restart
		if (os.status.network_fails==3) {
			// mark for safe restart
			os.nvdata.reboot_cause = REBOOT_CAUSE_NETWORK_FAIL;
			os.status.safe_reboot = 1;
		} else if (os.status.network_fails>2) {
			// if failed more than twice, try to reconnect
			if (os.start_network())
				os.status.network_fails=0;
		}
	}
#endif
#if defined(ESP8266) || defined(ESP32) || defined(OSPI) || defined(OSBO)
	// A running program used to suppress the whole check. On wired Ethernet the
	// check must keep running (a permanently scheduled zone would otherwise hide
	// a dead W5500 for days); safe_reboot still waits for the controller to be idle.
	if (os.status.program_busy && !useEth) {return;}

	if (os.status.req_network) {
		os.status.req_network = 0;
		DEBUG_PRINTLN(F("[NET_CHECK] Starting network check"));
		// change LCD icon to indicate it's checking network
		if (!ui_state) {
			os.lcd.setCursor(LCD_CURSOR_NETWORK, 1);
			os.lcd.write('>');
		}

		if (!pinger) {
			pinger = new Pinger();
#if defined(ENABLE_DEBUG)
			pinger->OnReceive([](const PingerResponse& response) {
    			if (response.ReceivedResponse) {
#if defined(ARDUINO)
      				Serial.printf(
        				"Reply from %s: bytes=%d time=%ums TTL=%d\r\n",
        			response.DestIPAddress.toString().c_str(),
        			response.EchoMessageSize - sizeof(struct icmp_echo_hdr),
        			response.ResponseTime,
        			response.TimeToLive);
#else
					printf("Reply from %s: bytes=%u time=%ums TTL=%u\n",
						response.DestIPAddress.toString().c_str(),
						response.EchoMessageSize,
						response.ResponseTime,
						response.TimeToLive);
#endif
    			} else {
#if defined(ARDUINO)
      				Serial.printf("Request timed out.\r\n");
#else
					printf("Request timed out.\n");
#endif
    			}

    			// Return true to continue the ping sequence.
    			// If current event returns false, the ping sequence is interrupted.
    			return true;
  			});
#endif

			pinger->OnEnd([](const PingerResponse &response) {
#if defined(ENABLE_DEBUG)
    			// Evaluate lost packet percentage
    			float loss = 100;
    			if(response.TotalReceivedResponses > 0) {
      				loss = (response.TotalSentRequests - response.TotalReceivedResponses) * 100 / response.TotalSentRequests;
    			}

#if defined(ARDUINO)
    			// Print packet trip data
    			Serial.printf("Ping statistics for %s:\r\n",
      			response.DestIPAddress.toString().c_str());
    			Serial.printf("    Packets: Sent = %u, Received = %u, Lost = %u (%.2f%% loss),\r\n",
      				response.TotalSentRequests,
      				response.TotalReceivedResponses,
      				response.TotalSentRequests - response.TotalReceivedResponses,
      				loss);

			    // Print time information
    			if(response.TotalReceivedResponses > 0)
    			{
      				Serial.printf("Approximate round trip times in milli-seconds:\r\n");
      				Serial.printf("    Minimum = %ums, Maximum = %ums, Average = %.2fms\r\n",
        				response.MinResponseTime,
        				response.MaxResponseTime,
        				response.AvgResponseTime);
    			}

    			// Print host data
    			Serial.printf("Destination host data:\r\n");
    			Serial.printf("    IP address: %s\r\n",
					response.DestIPAddress.toString().c_str());
    			if(response.DestMacAddress != nullptr) {
      				Serial.printf("    MAC address: " MACSTR "\r\n",
#if defined(ESP8266)
        			MAC2STR(response.DestMacAddress->addr)); // esp8266-ping: struct eth_addr*
#else
        			MAC2STR(response.DestMacAddress));
#endif
    			}
    			if(response.DestHostname != "") {
      				Serial.printf("    DNS name: %s\r\n",
        			response.DestHostname.c_str());
    			}
#else
				// Linux/OSPi output
				printf("Ping statistics for %s:\n",
					response.DestIPAddress.toString().c_str());
				printf("    Packets: Sent = %u, Received = %u, Lost = %u (%.2f%% loss),\n",
					response.TotalSentRequests,
					response.TotalReceivedResponses,
					response.TotalSentRequests - response.TotalReceivedResponses,
					loss);

				if(response.TotalReceivedResponses > 0) {
					printf("Approximate round trip times in milli-seconds:\n");
					printf("    Minimum = %ums, Maximum = %ums, Average = %.2fms\n",
						response.MinResponseTime,
						response.MaxResponseTime,
						response.AvgResponseTime);
				}

				printf("Destination host data:\n");
				printf("    IP address: %s\n",
					response.DestIPAddress.toString().c_str());
				if(!response.DestHostname.empty()) {
					printf("    DNS name: %s\n",
						response.DestHostname.c_str());
				}
#endif
#endif
				boolean failed = response.TotalSentRequests > response.TotalReceivedResponses;

				//Idee: If we never received a ping response, then the gateway is blocked.
				//      So only reboot if we failed 3 times and we never received any ping response.
				ping_ok += response.TotalReceivedResponses;
				if (!ping_ok)
					return true;

				if (failed)  {
					if(os.status.network_fails<3)  os.status.network_fails++;
#if defined(ESP8266) || defined(ESP32)
					// Link up but the gateway does not answer: typical W5500 PHY hang
					// (link LED on, no traffic, no ARP replies). Recover the chip right
					// away; the reboot below stays as the last resort.
					if (useEth && eth.canRecover() && eth_w5500_link_up()) eth_w5500_recover();
#endif
				}
				else os.status.network_fails=0;
				// if failed more than 3 times, restart
				if (os.status.network_fails==3) {
					// mark for safe restart
					os.nvdata.reboot_cause = REBOOT_CAUSE_NETWORK_FAIL;
					os.status.safe_reboot = 1;
				}

    			return true;
			});
		}
		
#if defined(ARDUINO)
		// ESP8266 / ESP32: Check WiFi or Ethernet connectivity		
		// Also treat a missing own address as lost: after a failed DHCP renewal the
		// gateway can still be set while the interface has 0.0.0.0, and the ping
		// below then fails to start instead of failing, which never led to a reboot.
		if (useEth && (!eth.connected() || !eth.gatewayIP() || !(bool)eth.gatewayIP() || !(uint32_t)eth.localIP())) {
			if (os.status.network_fails < 7) os.status.network_fails++;
			DEBUG_PRINTLN(F("[NET_CHECK] Ethernet connectivity lost"));
			// No address although the W5500 still reports link-up: reset the chip
			// before the reboot fallback (ESP8266: PHY/MAC over SPI, the module
			// has no reset line and a reboot alone does not reset the PHY;
			// ESP32: esp_eth stop/start). With the link really down (cable)
			// there is nothing to recover.
			if (eth.canRecover() && eth_w5500_link_up()) eth_w5500_recover();
			if (os.status.network_fails >= 3) {
				os.nvdata.reboot_cause = REBOOT_CAUSE_NETWORK_FAIL;
				os.status.safe_reboot = 1;
			}
			return;
		}
		if (!useEth && (!WiFi.isConnected() || !WiFi.gatewayIP() || !(bool)WiFi.gatewayIP() || os.get_wifi_mode()==WIFI_MODE_AP)) {
			os.status.network_fails++;
			DEBUG_PRINTF("[NET_CHECK] WiFi check failed (count=%d)\n", os.status.network_fails);
			#if defined(ESP32)
			if (os.status.network_fails >= 2) {
				wifi_reconnect_throttled("net-check", 60000UL);
			}
			#endif
			return;
		}
#else
		// Linux/OSPi: Basic network check (could be enhanced with actual interface checks)
		// For now, we simply proceed to ping test
#endif

		boolean ping_ok = false;
		switch(os.status.network_fails % 3) {
			case 0:
#if defined(ARDUINO)
				DEBUG_PRINTF("[NET_CHECK] Pinging gateway %s\n", (useEth?eth.gatewayIP():WiFi.gatewayIP()).toString().c_str());
				ping_ok = pinger->Ping(useEth?eth.gatewayIP() : WiFi.gatewayIP(), 1);
#else
				// Linux: ping common DNS server (Google DNS) as gateway
				ping_ok = pinger->Ping("8.8.8.8", 1);
#endif
				break;
			case 1:
				DEBUG_PRINTLN(F("[NET_CHECK] Pinging google.com"));
				ping_ok = pinger->Ping("google.com", 1);
				break;
			case 2:
				DEBUG_PRINTLN(F("[NET_CHECK] Pinging opensprinkler.com"));
				ping_ok = pinger->Ping("opensprinkler.com", 1);
				break;
		}
		if(!ping_ok) {
			if (os.status.network_fails < 7) os.status.network_fails++;
			DEBUG_PRINTF("[NET_CHECK] Ping failed to start (fails=%d), recreating pinger\n", os.status.network_fails);
#if defined(ESP8266) || defined(ESP32)
			// On wired Ethernet a ping that cannot even be sent three checks in a row
			// means the interface is unusable: same safe reboot as the paths above.
			// (Not on WiFi: hostname pings also fail to start on a broken DNS.)
			if (useEth && os.status.network_fails >= 3) {
				os.nvdata.reboot_cause = REBOOT_CAUSE_NETWORK_FAIL;
				os.status.safe_reboot = 1;
			}
#endif
			// Pinger may be stuck (e.g. pbuf_alloc failure left m_requestsToSend>0).
			// Destroy and recreate on next check to clear internal state.
			delete pinger;
			pinger = NULL;
  		}
	}
#endif
}
/** Perform NTP sync */
static void perform_ntp_sync() {
#if defined(ARDUINO)
	// do not perform ntp if this option is disabled, or if a program is currently running
	if (!os.iopts[IOPT_USE_NTP] || os.status.program_busy) return;
	// do not perform ntp if network is not connected
	if (!os.network_connected()) return;
	// Delay first NTP sync after boot to ensure network stack is fully ready
	// This is especially important for Zigbee builds where lwIP needs time to stabilize
	//#if defined(ESP32)
	//if (os.powerup_lasttime && (os.now_tz() < os.powerup_lasttime + 30)) {
	//	return; // Wait at least 30 seconds after boot before first NTP sync
	//}
	//#endif

	if (os.status.req_ntpsync) {
		// Failed syncs used to be retried every 5 s forever; with UDP 123
		// blocked (LTE router, firewall) that was ~50k requests a day to the
		// public pool and up to 6 s of blocked loop each time. Back off
		// 5 s -> 10 min on consecutive failures, reset on success.
		static ulong last_ntp_attempt_ms = 0;
		static ulong ntp_retry_ms = 5000L;
		ulong now_ms = millis();
		if (last_ntp_attempt_ms != 0 && (long)(now_ms - last_ntp_attempt_ms) < (long)ntp_retry_ms) {
			return;
		}
		last_ntp_attempt_ms = now_ms;

		if (!ui_state) {
			os.lcd_print_line_clear_pgm(PSTR("NTP Syncing..."),1);
		}
		DEBUG_PRINTLN(F("NTP Syncing..."));
		static ulong last_ntp_result = 0;
		ulong t = getNtpTime();
		if(last_ntp_result>3 && t>last_ntp_result-3 && t<last_ntp_result+3) {
			DEBUG_PRINTLN(F("error: result too close to last"));
			t = 0;	// invalidate the result
		} else {
			last_ntp_result = t;
		}
		if (t>0) {
			os.status.req_ntpsync = 0;
			ntp_retry_ms = 5000L;
			// The boot timestamp was taken from the RTC (or 1970) before this
			// sync. On OS 3.x the RTC stops during a power cut, so the clock
			// resumes at the power-off time and powerup_lasttime showed that
			// instead of the real power-on time (ticket 8V1-8LT-M81W). Shift it
			// by the correction so uptime and "last restart" stay right.
			time_os_t before_sync = now();
			setTime(t);
			if (os.powerup_lasttime && before_sync > 0) {
				long delta = (long)((time_os_t)t - before_sync);
				if (delta > 30 || delta < -30) os.powerup_lasttime += delta;
			}
			RTC.set(t);
			calc_sunrise_sunset();
			DEBUG_PRINTLN(RTC.get());
		} else {
			// Keep the sync request pending so the next retry can try again.
			os.status.req_ntpsync = 1;
			ntp_retry_ms = (ntp_retry_ms >= 300000L) ? 600000L : ntp_retry_ms*2;
		}
	}
#else
	// nothing to do here
	// Linux will do this for you
	if (os.status.req_ntpsync) {
		os.status.req_ntpsync = 0;
		calc_sunrise_sunset();
	}
#endif
}

#if !defined(ARDUINO) // main function for RPI/LINUX
int override_http_port = 0;
int main(int argc, char *argv[]) {
    // Disable buffering to work with systemctl journal
    setvbuf(stdout, NULL, _IOLBF, 0);
	printf("Starting OpenSprinkler\n");

	int opt;
	while(-1 != (opt = getopt(argc, argv, "d:p:"))) {
		switch(opt) {
		case 'd':
			set_data_dir(optarg);
			break;
		case 'p':
			override_http_port = atoi(optarg);
			break;
		default:
			// ignore options we don't understand
			break;
		}
	}

  do_setup();

	while(true) {
		do_loop();
	}
	return 0;
}

#endif

#if defined(ESP32)
void list_partitions() {
		esp_partition_iterator_t _partition = esp_partition_find(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, NULL);
	DEBUG_PRINTLN(F("Partitions:"));
	esp_partition_iterator_t it = _partition;
	while (it != NULL) {
		const esp_partition_t *part = esp_partition_get(it);
		if (part) {
			DEBUG_PRINTF(F("  Found existing partition %s type=0x%x subtype=0x%x at address=0x%x, size=%dKB\n"), part->label, part->type, part->subtype, part->address, part->size / 1024);
		}
		esp_partition_iterator_t next = esp_partition_next(it);
		//esp_partition_iterator_release(it);
		it = next;
	}
	_partition = NULL;
}

bool register_partition() {
	esp_err_t err;

	esp_flash_t* ext_flash;

	esp_flash_spi_device_config_t device_config = {};
	device_config.host_id = SPI2_HOST;
	device_config.cs_io_num = PIN_EXT_FLASH_CS;
	device_config.io_mode = SPI_FLASH_DOUT;	
	device_config.cs_id = 0;
	device_config.freq_mhz = 60;

	err = spi_bus_add_flash_device(&ext_flash, &device_config);
	if (err) { 
		DEBUG_PRINTLN(F("Error adding external flash"));
		DEBUG_PRINT(F("Code: ")); DEBUG_PRINTLN(err);
		return false;
	}

	err = esp_flash_init(ext_flash);
	if (err) {
		DEBUG_PRINTLN(F("Error initializing external flash"));
		DEBUG_PRINT(F("Code: ")); DEBUG_PRINTLN(err);
		return false;
	}

	uint32_t id;
    esp_flash_read_id(ext_flash, &id);
    DEBUG_PRINTF(F("Initialized external Flash, size=%d KB, ID=0x%x\n"), ext_flash->size / 1024, id);

	// Partition layout on external flash:
	// - LittleFS: Complete external flash

	// Register littlefs partition (main storage - complete external flash)
	err = esp_partition_register_external(ext_flash, 0x0000, ext_flash->size, "littlefs_ext",
		ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_LITTLEFS, NULL);
	if (err) {
		DEBUG_PRINTLN(F("Error registering LittleFS partition"));
		return false;
	}
	DEBUG_PRINTF(F("LittleFS partition: %d KB (complete external flash)\n"), ext_flash->size / 1024);

	esp_flash_set_chip_write_protect(ext_flash, false);

	return true;
}

void init_external_flash() // initialize external flash
{
	spi_bus_config_t bus_config = {};

	DEBUG_PRINTLN(F("Initializing external flash..."));
	DEBUG_PRINTF(F("SPI2_HOST=%d\n"), SPI2_HOST);
	DEBUG_PRINTF(F("MOSI=%d, MISO=%d, SCK=%d, CS=%d\n"), OS_SPI_MOSI, OS_SPI_MISO, OS_SPI_SCK, PIN_EXT_FLASH_CS);

#if defined(ESP32C5)
	bus_config.mosi_io_num = OS_SPI_MOSI;
	bus_config.miso_io_num = OS_SPI_MISO;
	bus_config.sclk_io_num = OS_SPI_SCK;
	bus_config.quadwp_io_num = MIO2;
	bus_config.quadhd_io_num = MIO3;
	bus_config.flags = SPICOMMON_BUSFLAG_QUAD;
#else
    bus_config.mosi_io_num = MOSI;
    bus_config.miso_io_num = MISO;
    bus_config.sclk_io_num = SCK;
    bus_config.quadwp_io_num = -1;
    bus_config.quadhd_io_num = -1;
#endif

	esp_err_t err = spi_bus_initialize(SPI2_HOST, &bus_config, SPI_DMA_CH_AUTO);
	if (err) {
		DEBUG_PRINTLN(F("Error bus initialization"));
		return;
	}

  if (!register_partition()) {
		DEBUG_PRINTLN(F("register partition failed, continuing without external flash"));
		return;
  }

  list_partitions();

  DEBUG_PRINTLN(F("External Flash partition created"));
}
#endif