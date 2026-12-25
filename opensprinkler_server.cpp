/* OpenSprinkler Unified Firmware
 * Copyright (C) 2015 by Ray Wang (ray@opensprinkler.com)
 *
 * Server functions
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

#include "types.h"
#include "OpenSprinkler.h"
#include "program.h"
template<typename T>
static void emit_monthly_water_backup_json(T &bfill) {
	bfill.emit_p(PSTR(",\"mwater\":{\"pr\":$D,\"pd\":$D,\"curr\":{\"ym\":$D,\"flow\":$L},\"records\":["),
		os.get_flow_pulse_rate_100(),
		os.get_flow_pulse_divisor(),
		os.mwdata.curr_ym,
		(unsigned long)os.mwdata.curr_flow);

	for (uint8_t i = 0; i < os.mwdata.nrecords; i++) {
		if (i) bfill.emit_p(PSTR(","));
		bfill.emit_p(PSTR("{\"ym\":$D,\"flow\":$L}"),
			os.mwdata.records[i].ym,
			(unsigned long)os.mwdata.records[i].flow_count);
	}

	bfill.emit_p(PSTR("]}"));
}

#include "opensprinkler_server.h"
#include "eth_w5500.h"
#include "eth_ch390.h"
#include "weather.h"
#include "mqtt.h"
#include "main.h"
#if defined(ESP32)
#include <esp_heap_caps.h>
#endif
#include "sensors.h"
#include "rs485_address.h"
#include "sensor_compat.h"
#include "osinfluxdb.h"
#include "ArduinoJson.hpp"
#include "sensor_fyta.h"
#if defined(ESP32) || defined(OSPI)
#include "sensor_gardena.h"
#endif
#include "mcp_server.h"
#if defined(ESP8266) && defined(MMU_IRAM_HEAP)
#include <umm_malloc/umm_heap_select.h>
#endif
#include "sensor_mqtt.h"
#include "sensor_remote_json.h"
#include "LinkedMap.h"
#include <new>
#include <stdlib.h>

#if defined(ESP32) && defined(OS_ENABLE_BLE)
#include "sensor_ble.h"
#endif

#if defined(ESP32)
	#include <esp_mac.h>
#endif

#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
#include "sensor_zigbee.h"
#include "sensor_zigbee_gw.h"
#endif

#include "ieee802154_config.h"
#include "online_update.h"
#include "ui_local.h"
#include "irrigation_ext.h"
#include "loop_prof.h"
#include "access_keys.h"

#if defined(ESP32) && defined(USE_OTF)
#include "cert.h"  // for /ca.der cert download endpoint
#if defined(ESP8266)
#include <bearssl/bearssl_hash.h>
#elif defined(ESP32)
#include <mbedtls/sha256.h>
#endif
#include "custom_cert.h"  // for custom certificate management endpoints
#include "acme_client.h"  // for Let's Encrypt ACME certificate management
#endif
#if defined(ESP32) && defined(ENABLE_MATTER)
#include "opensprinkler_matter.h"
#endif

#if defined(ESP32) && defined(ENABLE_RAINMAKER)
extern "C" {
#include <esp_rmaker_core.h>
#include <esp_rmaker_mqtt.h>
#include <esp_rmaker_user_mapping.h>
#include <esp_rmaker_utils.h>
#include "managed_components/espressif__esp_rainmaker/src/core/esp_rmaker_client_data.h"
}
#include "opensprinkler_rainmaker.h"
#endif

// External variables defined in main ion file
	extern OTF::OpenThingsFramework *otf;
	#define OTF_PARAMS_DEF const OTF::Request &req,OTF::Response &res
	#define OTF_PARAMS req,res
	#define FKV_SOURCE req
// Portable append for String (Arduino) / std::string (Linux)
#if defined(ARDUINO)
  #define MCP_BUF_APPEND(buf, data, len) (buf).concat((data), (unsigned int)(len))
#else
  #define MCP_BUF_APPEND(buf, data, len) (buf).append((data), (size_t)(len))
#endif
	#define handle_return(x) { if(g_mcp_capture_active){if((x)==HTML_OK){int _l=(int)bfill.position();if(_l>0)MCP_BUF_APPEND(g_mcp_capture_buf,ether_buffer,_l);}rewind_ether_buffer();return;} if((x)==HTML_OK)res.writeBodyData(ether_buffer,(int)bfill.position());else otf_send_result(req,res,(x));return;}

#if defined(ARDUINO)
	#if defined(ESP8266)
		#include <FS.h>
		#include <LittleFS.h>
		#include "espconnect.h"
		extern ESP8266WebServer *update_server;
#if OS_ETH_TOE
		extern ArduinoENC28J60lwIP enc28j60;
		extern ArduinoWiznet5500lwIP w5500;
#else
		extern ENC28J60lwIP enc28j60;
		extern Wiznet5500lwIP w5500;
#endif
		extern OSEthernet eth;
	#elif defined(ESP32)
		#include <FS.h>
		#include <LittleFS.h>
		#include "espconnect.h"
		#include <HTTPClient.h>
		#include <WiFiClientSecure.h>
		#include <Update.h>
		#include <ETH.h>
		extern WebServer *update_server;
		extern OSEthernet eth;
	#else
		#include "SdFat.h"
		extern SdFat sd;
	#endif
#else
	#include <stdarg.h>
	#include <stdlib.h>
	#include "etherport.h"
#endif

using ArduinoJson::JsonDocument;
using ArduinoJson::DeserializationError;


// ── MCP capture-mode globals (used by mcp_server.cpp) ──────────────────────
// When g_mcp_capture_active is true, send_packet() appends ether_buffer to
// g_mcp_capture_buf instead of writing to the OTF response.  This lets the
// embedded MCP server reuse all existing _main() helper functions.
bool   g_mcp_capture_active = false;
String g_mcp_capture_buf;
using ArduinoJson::JsonArray;
using ArduinoJson::JsonVariant;

// ether_buffer and tmp_buffer declared in sensors.h
extern OpenSprinkler os;
extern ProgramData pd;
extern volatile ulong flow_count;


BufferFiller bfill;

/* Check available space (number of bytes) in the Ethernet buffer */
int available_ether_buffer() {
	return ETHER_BUFFER_SIZE - (int)bfill.position();
}

// Define return error code
#define HTML_OK               0x00
#define HTML_SUCCESS          0x01
#define HTML_UNAUTHORIZED     0x02
#define HTML_MISMATCH         0x03
#define HTML_DATA_MISSING     0x10
#define HTML_DATA_OUTOFBOUND  0x11
#define HTML_DATA_FORMATERROR 0x12
#define HTML_RFCODE_ERROR     0x13
#define HTML_PAGE_NOT_FOUND   0x20
#define HTML_NOT_PERMITTED    0x30
#define HTML_UPLOAD_FAILED    0x40
#define HTML_NOT_ENOUGH_SPACE 0x41
#define HTML_REDIRECT_HOME    0xFF


static const char htmlMobileHeader[] PROGMEM =
	"<meta name=\"viewport\" content=\"width=device-width,initial-scale=1.0,minimum-scale=1.0,user-scalable=no\">"
;

static const char htmlReturnHome[] PROGMEM =
	"<script>window.location=\"/\";</script>\n"
;

unsigned char findKeyVal (const OTF::Request &req,char *strbuf, uint16_t maxlen,const char *key,bool key_in_pgm=false,uint8_t *keyfound=NULL) {
#if defined(ARDUINO)
	char* result = key_in_pgm ? req.getQueryParameter((const __FlashStringHelper *)key) : req.getQueryParameter(key);
#else
	char* result = req.getQueryParameter(key);
#endif
	if(result!=NULL) {
		strncpy(strbuf, result, maxlen);
		strbuf[maxlen-1]=0;
		if(keyfound) *keyfound=1;
		return strlen(strbuf);
	} else {
		if(keyfound) *keyfound=0;
	}
	return 0;
}
unsigned char findKeyVal (const char *str,char *strbuf, uint16_t maxlen,const char *key,bool key_in_pgm=false,uint8_t *keyfound=NULL) {
	uint8_t found=0;
	uint16_t i=0;
	const char *kp;
	if(str==NULL||strbuf==NULL||key==NULL) {return 0;}
	kp=key;
	if (key_in_pgm) {
		// key is in program memory space
		while(*str &&  *str!=' ' && *str!='\n' && found==0){
			if (*str == pgm_read_byte(kp)){
				kp++;
				if (pgm_read_byte(kp) == '\0'){
					str++;
					kp=key;
					if (*str == '='){
						found=1;
					}
				}
			} else {
				kp=key;
			}
			str++;
		}
	}	else {
		while(*str &&  *str!=' ' && *str!='\n' && found==0){
			if (*str == *kp){
				kp++;
				if (*kp == '\0'){
					str++;
					kp=key;
					if (*str == '='){
						found=1;
					}
				}
			} else {
				kp=key;
			}
			str++;
		}
	}
	if (found==1){
		// copy the value to a buffer and terminate it with '\0'
		while(*str &&  *str!=' ' && *str!='\n' && *str!='&' && i<maxlen-1){
			*strbuf=*str;
			i++;
			str++;
			strbuf++;
		}
		if (!(*str) || *str == ' ' || *str == '\n' || *str == '&') {
			*strbuf = '\0';
		} else {
			found = 0;	// Ignore partial values i.e. value length is larger than maxlen
			i = 0;
		}
	}
	// return the length of the value
	if (keyfound) *keyfound = found;
	return(i);
}

void rewind_ether_buffer() {
    bfill = BufferFiller(ether_buffer, ETHER_BUFFER_SIZE_L);
	ether_buffer[0] = 0;
}

#if defined(ARDUINO)
static String normalize_json_fragment(String fragment) {
	fragment.trim();
	if (fragment.length() == 0) {
		return fragment;
	}
	// Accept both "a":1 and {"a":1} storage formats.
	if (fragment[0] == '{' && fragment.endsWith("}")) {
		fragment = fragment.substring(1, fragment.length() - 1);
		fragment.trim();
	}
	// Strip trailing commas to keep JSON valid.
	while (fragment.length() > 0 && fragment[fragment.length() - 1] == ',') {
		fragment.remove(fragment.length() - 1);
		fragment.trim();
	}
	// If it doesn't look like key:value pairs, clear it.
	if (fragment.indexOf(':') < 0) {
		fragment = "";
	}

	return fragment;
}
#endif

static void emit_json_object_value_or_empty(const char* raw_value, size_t capacity) {
	if (!raw_value || !raw_value[0]) {
		bfill.emit_p(PSTR("{}"));
		return;
	}

	char json_buf[TMP_BUFFER_SIZE];
	strncpy(json_buf, raw_value, sizeof(json_buf) - 1);
	json_buf[sizeof(json_buf) - 1] = 0;

	if (!normalize_json_object_fragment(json_buf, capacity) || !json_buf[0]) {
		bfill.emit_p(PSTR("{}"));
		return;
	}

	bfill.emit_p(PSTR("{$S}"), json_buf);
}

void send_packet(OTF_PARAMS_DEF) {
	int len = (int)bfill.position();
	if (len > 0) {
		if (g_mcp_capture_active) {
			// MCP capture mode: accumulate into string instead of HTTP response
#if defined(ARDUINO)
			g_mcp_capture_buf.concat(ether_buffer, (unsigned int)len);
#else
			g_mcp_capture_buf.append(ether_buffer, (size_t)len);
#endif
		} else {
			res.writeBodyData(ether_buffer, len);
		}
	}
	if (otf != nullptr) {
		otf->pollCloud();
	}
	rewind_ether_buffer();
}

/** Emit a string into bfill with JSON escaping (newlines, quotes, backslashes, control chars). */
static void bfill_emit_json_escaped(const char* s) {
	if (!s) return;
	while (*s) {
		char c = *s++;
		switch (c) {
			case '"':  bfill.append("\\\"", 2); break;
			case '\\': bfill.append("\\\\", 2); break;
			case '\n': bfill.append("\\n", 2); break;
			case '\r': bfill.append("\\r", 2); break;
			case '\t': bfill.append("\\t", 2); break;
			default:
				if ((unsigned char)c < 0x20) break;
				bfill.append(&c, 1);
				break;
		}
	}
}

/** Emit a quoted, JSON-escaped string ("..."). Use this for every string that
 *  originates from a device, a cloud service or the user (names, model ids,
 *  BLE advertisements, ...) instead of the raw $S placeholder. */
static void bfill_emit_json_str(const char* s) {
	bfill.append("\"", 1);
	bfill_emit_json_escaped(s);
	bfill.append("\"", 1);
}

char dec2hexchar(unsigned char dec) {
	if(dec<10) return '0'+dec;
	else return 'A'+(dec-10);
}

/** CORS: Access-Control-Allow-Origin used to be "*" on every reply, which let
 *  any web page the owner visits read API responses (ticket YXH-BU6-G5P6,
 *  finding 3). The header is now echoed only for the official UI hosts, local
 *  development origins and the host configured as UI source (jsp), so a
 *  self-hosted UI keeps working. Same-origin use (page served by the device)
 *  needs no CORS header at all. */
static char cors_jsp_host[64] = {0};
static bool cors_jsp_host_loaded = false;

static size_t cors_origin_host(const char* origin, const char** host) {
	const char* p = strstr(origin, "://");
	if(!p) return 0;
	p += 3;
	size_t n = 0;
	while(p[n] && p[n] != ':' && p[n] != '/') n++;
	*host = p;
	return n;
}

void cors_refresh_jsp_host() {
	cors_jsp_host[0] = 0;
	cors_jsp_host_loaded = true;
	char* buf = (char*)malloc(MAX_SOPTS_SIZE + 1);
	if(!buf) return;
	os.sopt_load(SOPT_JAVASCRIPTURL, buf, MAX_SOPTS_SIZE);
	buf[MAX_SOPTS_SIZE] = 0;
	const char* host; size_t n = cors_origin_host(buf, &host);
	if(n > 0 && n < sizeof(cors_jsp_host)) { memcpy(cors_jsp_host, host, n); cors_jsp_host[n] = 0; }
	free(buf);
}

static bool cors_host_suffix(const char* host, size_t n, const char* suffix) {
	size_t sl = strlen(suffix);
	if(n == sl) return strncasecmp(host, suffix, n) == 0;
	return n > sl && host[n - sl - 1] == '.' && strncasecmp(host + n - sl, suffix, sl) == 0;
}

static bool cors_origin_allowed(const char* origin);
static const char* cors_allowed_origin(const OTF::Request &req) {
	const char* origin = req.getHeader("origin");
	return cors_origin_allowed(origin) ? origin : NULL;
}

static bool cors_origin_allowed(const char* origin) {
	if(!origin || !origin[0] || strcmp(origin, "null") == 0) return false;
	const char* host; size_t n = cors_origin_host(origin, &host);
	if(n == 0 || n > 128) return false;
	if(!cors_jsp_host_loaded) cors_refresh_jsp_host();
	if(cors_host_suffix(host, n, "localhost") || cors_host_suffix(host, n, "127.0.0.1") ||
	   cors_host_suffix(host, n, "opensprinklershop.de") || cors_host_suffix(host, n, "opensprinkler.com") ||
	   (cors_jsp_host[0] && n == strlen(cors_jsp_host) && strncasecmp(host, cors_jsp_host, n) == 0)) {
		return true;
	}
	return false;
}

static void print_cors_header(OTF_PARAMS_DEF) {
	const char* origin = cors_allowed_origin(req);
	if(origin) {
		res.writeHeader(F("Access-Control-Allow-Origin"), origin);
		res.writeHeader(F("Vary"), F("Origin"));
	}
}

/** Stored secrets (MQTT/e-mail passwords, IFTTT key, InfluxDB token) are no
 *  longer returned by the API (finding 5): the JSON string field is replaced by
 *  SECRET_MASK. A client that sends the mask back keeps the stored value, a new
 *  value replaces it. */
#define SECRET_MASK "********"

static bool json_find_string_value(char* json, const char* key, char** vstart, char** vend) {
	char pat[24];
	snprintf(pat, sizeof(pat), "\"%s\"", key);
	char* p = strstr(json, pat);
	if(!p) return false;
	p += strlen(pat);
	while(*p == ' ') p++;
	if(*p != ':') return false;
	p++;
	while(*p == ' ') p++;
	if(*p != '"') return false;
	p++;
	char* e = p;
	while(*e && !(*e == '"' && e[-1] != '\\')) e++;
	if(*e != '"') return false;
	*vstart = p; *vend = e;
	return true;
}

static void mask_json_string_field(char* json, size_t size, const char* key) {
	char *vs, *ve;
	if(!json_find_string_value(json, key, &vs, &ve) || ve == vs) return;
	size_t len = strlen(json), vlen = (size_t)(ve - vs), mlen = strlen(SECRET_MASK);
	if(len - vlen + mlen >= size) mlen = size - 1 - (len - vlen);
	if(mlen == 0) return;
	memmove(vs + mlen, ve, len - (size_t)(ve - json) + 1);
	memcpy(vs, SECRET_MASK, mlen);
}

static bool json_field_is_mask(char* json, const char* key) {
	char *vs, *ve;
	if(!json_find_string_value(json, key, &vs, &ve)) return false;
	return (size_t)(ve - vs) == strlen(SECRET_MASK) && strncmp(vs, SECRET_MASK, ve - vs) == 0;
}

static void restore_masked_json_field_from(char* json, size_t size, const char* key, const char* stored) {
	char *vs, *ve;
	if(!json_field_is_mask(json, key) || !json_find_string_value(json, key, &vs, &ve)) return;
	char *ss, *se;
	if(!json_find_string_value((char*)stored, key, &ss, &se)) return;
	size_t len = strlen(json), mlen = (size_t)(ve - vs), vlen = (size_t)(se - ss);
	if(len - mlen + vlen >= size) return;
	memmove(vs + vlen, ve, len - (size_t)(ve - json) + 1);
	memcpy(vs, ss, vlen);
}

static void restore_masked_json_field(char* json, size_t size, const char* key, unsigned char sopt) {
	if(!json_field_is_mask(json, key)) return;
	char* stored = (char*)malloc(MAX_SOPTS_SIZE + 1);
	if(!stored) return;
	os.sopt_load(sopt, stored, MAX_SOPTS_SIZE);
	stored[MAX_SOPTS_SIZE] = 0;
	restore_masked_json_field_from(json, size, key, stored);
	free(stored);
}

static bool sopt_is_set(unsigned char sopt) {
	char c = 0;
	file_read_block(SOPTS_FILENAME, &c, (ulong)sopt * MAX_SOPTS_SIZE, 1);
	return c != 0;
}

void print_header(OTF_PARAMS_DEF, bool isJson=true, int len=0) {
	if (g_mcp_capture_active) return;
	 // Signal radio coex: WiFi is serving a request
	res.writeStatus(200, F("OK"));
	// charset on the HTML page: scripts the page loads from the UI host inherit the
	// document encoding, non-ASCII literals in them were shown as mojibake otherwise.
	res.writeHeader(F("Content-Type"), isJson?F("application/json"):F("text/html; charset=utf-8"));
	if(len>0)
		res.writeHeader(F("Content-Length"), len);
	print_cors_header(OTF_PARAMS);
	res.writeHeader(F("Cache-Control"), F("max-age=0, no-cache, no-store, must-revalidate"));
	res.writeHeader(F("Connection"), F("close"));
}

void print_header_compressed_html(OTF_PARAMS_DEF, int len) {
	res.writeStatus(200, F("OK"));
	res.writeHeader(F("Content-Type"), F("text/html; charset=utf-8"));
	print_cors_header(OTF_PARAMS);
	res.writeHeader(F("Content-Length"), len);
	res.writeHeader(F("Vary"), F("Accept-Encoding"));
	res.writeHeader(F("Content-Encoding"), F("gzip"));
	res.writeHeader(F("Connection"), F("close"));
}

void print_header_download(OTF_PARAMS_DEF, int len=0) {
	res.writeStatus(200, F("OK"));
	res.writeHeader(F("Content-Type"), F("text/plain"));
	res.writeHeader(F("Content-Disposition"), F("attachment; filename=\"log.csv\";"));
	if(
	len>0)
		res.writeHeader(F("Content-Length"), len);
	print_cors_header(OTF_PARAMS);
	res.writeHeader(F("Cache-Control"), F("max-age=0, no-cache, no-store, must-revalidate"));
	res.writeHeader(F("Connection"), F("close"));
}

/** Build the small {"result":N,"item":"..."} reply into a stack buffer
 *  (no heap String; this runs on every short/failed request). */
static int format_result_json(char* buf, size_t buflen, unsigned char code, const char* item) {
	int len = snprintf(buf, buflen, "{\"result\":%u,\"item\":\"%s\"}", (unsigned)code, item ? item : "");
	if (len < 0) len = 0;
	if ((size_t)len >= buflen) len = (int)buflen - 1;
	return len;
}

void otf_send_result(OTF_PARAMS_DEF, unsigned char code, const char *item = NULL) {
	char json[96];
	int len = format_result_json(json, sizeof(json), code, item);
	print_header(OTF_PARAMS, true, len);
	res.writeBodyData(json, len);
}

#if defined(ESP8266) || defined(ESP32)
/** Same CORS allowlist as the API, for the separate upload server on port 8080
 *  (the Origin header is collected via collectHeaders in OpenSprinkler.cpp). */
static void update_server_send_cors() {
	String origin = update_server->header("Origin");
	if(origin.length() && cors_origin_allowed(origin.c_str())) {
		update_server->sendHeader("Access-Control-Allow-Origin", origin);
		update_server->sendHeader("Vary", "Origin");
	}
}

void update_server_send_result(unsigned char code, const char* item = NULL) {
	char json[96];
	format_result_json(json, sizeof(json), code, item);
	update_server_send_cors();
	update_server->send(200, "application/json", json);
}

String get_ap_ssid() {
	static String ap_ssid;
	auto is_all_zero_mac = [](const unsigned char* m) -> bool {
		for (unsigned char i = 0; i < 6; i++) {
			if (m[i] != 0) return false;
		}
		return true;
	};

	// Build once, but never cache an all-zero MAC result (would stick as OS_000000).
	if(!ap_ssid.length()) {
		unsigned char mac[6] = {0};

		#if defined(ARDUINO)
			// Use controller helper: on ESP32 this is eFuse-based and works before WiFi init.
			os.load_hardware_mac(mac, false);
		#endif

		#if defined(ESP32)
			if (is_all_zero_mac(mac)) {
				// Prefer IDF MAC read; works even before WiFi is fully initialized.
				esp_read_mac((uint8_t*)mac, ESP_MAC_WIFI_SOFTAP);
			}
			if (is_all_zero_mac(mac)) {
				uint64_t efuse_mac = ESP.getEfuseMac();
				mac[0] = (efuse_mac >> 40) & 0xFF;
				mac[1] = (efuse_mac >> 32) & 0xFF;
				mac[2] = (efuse_mac >> 24) & 0xFF;
				mac[3] = (efuse_mac >> 16) & 0xFF;
				mac[4] = (efuse_mac >> 8) & 0xFF;
				mac[5] = (efuse_mac >> 0) & 0xFF;
			}
			if (is_all_zero_mac(mac)) {
				WiFi.macAddress(mac);
			}
		#else
			WiFi.macAddress(mac);
		#endif

		if (!is_all_zero_mac(mac)) {
			ap_ssid = "OS_";
			for(unsigned char i=3;i<6;i++) {
				ap_ssid += dec2hexchar((mac[i]>>4)&0x0F);
				ap_ssid += dec2hexchar(mac[i]&0x0F);
			}
		}
	}
	return ap_ssid;
}

static String scanned_ssids;

#if defined(USE_OTF) && defined(ESP32)
// Serve the self-signed CA certificate in DER format so browsers/iOS can install it.
// iOS: navigate to http://<device-ip>/ca.der in Safari, then install via Settings.
// Android: install via Settings → Security → Install from storage.
void on_serve_cert(OTF_PARAMS_DEF) {
	const unsigned char* cert_data = custom_cert_get_cert_data();
	uint16_t cert_len = custom_cert_get_cert_len();
	res.writeStatus(200, F("OK"));
	res.writeHeader(F("Content-Type"), F("application/x-x509-ca-cert"));
	res.writeHeader(F("Content-Length"), (int)cert_len);
	res.writeHeader(F("Content-Disposition"), F("attachment; filename=\"opensprinkler.cer\""));
	print_cors_header(OTF_PARAMS);
	res.writeHeader(F("Cache-Control"), F("max-age=86400"));
	res.writeBodyData((const char*)cert_data, cert_len);
}
#endif

void on_ap_home(OTF_PARAMS_DEF) {
	if(os.get_wifi_mode()!=WIFI_MODE_AP) return;
	print_header_compressed_html(OTF_PARAMS, ap_home_html_gz_len);
	res.writeBodyData((const __FlashStringHelper*)ap_home_html_gz, ap_home_html_gz_len);
}

void on_ap_scan(OTF_PARAMS_DEF) {
	if(os.get_wifi_mode()!=WIFI_MODE_AP) return;
	print_header(OTF_PARAMS, true, scanned_ssids.length());
	res.writeBodyData(scanned_ssids.c_str(), scanned_ssids.length());
}

void on_ap_change_config(OTF_PARAMS_DEF) {
	if(os.get_wifi_mode()!=WIFI_MODE_AP) return;
	char *ssid = req.getQueryParameter("ssid");
	if(ssid!=NULL&&strlen(ssid)!=0) {
		os.wifi_ssid = ssid;
		os.wifi_pass = req.getQueryParameter("pass");
		char *extra = req.getQueryParameter("extra");
		if(extra!=NULL) { // bssid and channel are in the format of xx:xx:xx:xx:xx:xx@ch
			char *mac = strchr(extra, '@'); // search for symbol @
			if(mac==NULL || !isValidMAC(extra)) { // if not found or if MAC is invalid
				otf_send_result(OTF_PARAMS, HTML_DATA_FORMATERROR, "bssid");
				return;
			}
			int chl = atoi(mac+1); // convert ch to integer
			if(!(chl>=0 && chl<=255)) { // chl must be less than 255
				otf_send_result(OTF_PARAMS, HTML_DATA_OUTOFBOUND, "channel");
				return;
			}
			os.sopt_save(SOPT_STA_BSSID_CHL, extra); // save string to flash first
			*mac=0; // terminate bssid string
			str2mac(extra, os.wifi_bssid); // update controller variables
			os.wifi_channel = chl;
		} else {
			os.sopt_save(SOPT_STA_BSSID_CHL, DEFAULT_EMPTY_STRING); // if extra is not present, write empty string
		}
		os.sopt_save(SOPT_STA_SSID, os.wifi_ssid.c_str());
		os.sopt_save(SOPT_STA_PASS, os.wifi_pass.c_str());
		otf_send_result(OTF_PARAMS, HTML_SUCCESS, nullptr);
		os.state = OS_STATE_TRY_CONNECT;
		os.lcd.setCursor(0, 2);
		os.lcd.print(F("Connecting..."));
	} else {
		otf_send_result(OTF_PARAMS, HTML_DATA_MISSING, "ssid");
	}
}

void reboot_in(uint32_t ms, uint8_t cause);
void reboot_in(uint32_t ms);

void on_ap_try_connect(OTF_PARAMS_DEF) {
	if(os.get_wifi_mode()!=WIFI_MODE_AP) return;
	String json = "{";
	json += F("\"ip\":");
	json += (WiFi.status() == WL_CONNECTED) ? (uint32_t)WiFi.localIP() : 0;
	json += F("}");
	print_header(OTF_PARAMS,true,json.length());
	res.writeBodyData(json.c_str(), json.length());
	if(WiFi.status() == WL_CONNECTED && WiFi.localIP()) {
		os.iopts[IOPT_WIFI_MODE] = WIFI_MODE_STA;
		os.iopts_save();
		DEBUG_PRINTLN(F("IP received by client, restart."));
		reboot_in(1000, REBOOT_CAUSE_WIFIDONE);
	}
}
#endif


/** Brute-force protection (EN 18031-1 ACM/AUM, active on all platforms). After
 *  EN18031_LOGIN_MAX_FAILS failed password checks within EN18031_LOGIN_FAIL_WINDOW_MS
 *  the client is rejected for EN18031_LOGIN_LOCK_MS. The state is kept per client
 *  address in a small table (slot 0 = unknown address: cloud relay, OSPi without
 *  peer info, /update, MCP), so a host on the LAN sending wrong passwords every
 *  30 s cannot keep the owner locked out (ticket YXH-BU6-G5P6). */
#define EN18031_LOGIN_SLOTS 8
struct LoginSlot {
	uint32_t ip;
	uint8_t  fails;
	bool     locked;
	ulong    fail_time;
	ulong    lock_until;
};
static LoginSlot login_slots[EN18031_LOGIN_SLOTS];

static LoginSlot* login_slot(uint32_t ip, bool create) {
	if(ip == 0) return &login_slots[0];
	LoginSlot* free_slot = NULL;
	LoginSlot* oldest = NULL;
	for(uint8_t i = 1; i < EN18031_LOGIN_SLOTS; i++) {
		LoginSlot* sl = &login_slots[i];
		if(sl->ip == ip) return sl;
		if(!sl->ip || (!sl->fails && !sl->locked)) { if(!free_slot) free_slot = sl; }
		else if(!sl->locked && (!oldest || (long)(sl->fail_time - oldest->fail_time) < 0)) oldest = sl;
	}
	if(!create) return NULL;
	LoginSlot* sl = free_slot ? free_slot : (oldest ? oldest : &login_slots[1]);
	sl->ip = ip; sl->fails = 0; sl->locked = false; sl->fail_time = 0; sl->lock_until = 0;
	return sl;
}

bool en18031_login_locked(uint32_t ip) {
	LoginSlot* sl = login_slot(ip, false);
	if(!sl || !sl->locked) return false;
	if((long)(millis() - sl->lock_until) < 0) return true;
	sl->locked = false;
	return false;
}
void en18031_login_fail(uint32_t ip) {
	LoginSlot* sl = login_slot(ip, true);
	ulong now = millis();
	if(sl->fails && (long)(now - sl->fail_time) > (long)EN18031_LOGIN_FAIL_WINDOW_MS) sl->fails = 0;
	sl->fails++;
	sl->fail_time = now;
	if(sl->fails >= EN18031_LOGIN_MAX_FAILS) {
		sl->fails = 0;
		sl->lock_until = now + EN18031_LOGIN_LOCK_MS;
		sl->locked = true;
		DEBUG_PRINTF("[PW] too many failed logins from %u.%u.%u.%u, client locked\n",
			(unsigned)(ip & 0xFF), (unsigned)((ip >> 8) & 0xFF), (unsigned)((ip >> 16) & 0xFF), (unsigned)((ip >> 24) & 0xFF));
	}
}
void en18031_login_ok(uint32_t ip) {
	LoginSlot* sl = login_slot(ip, false);
	if(sl) sl->fails = 0;
}

#if defined(OS_ACCESS_KEYS)
static bool ak_req_has_param(void *ctx, const char *name) {
	const OTF::Request *r = (const OTF::Request *)ctx;
	return r->getQueryParameter(name) != NULL;
}
#endif

/** Check and verify password.
 *  The device password is always checked first and grants everything (owner).
 *  With OS_ACCESS_KEYS an access key (pw=md5hex(key)) is accepted as well, but
 *  only for the endpoints its role allows (ak_required_role); g_auth_role holds
 *  the role of the current request. */
boolean process_password(OTF_PARAMS_DEF, boolean fwv_on_fail=false)
{
	g_auth_role = AK_ROLE_NONE;
#if defined(DEMO)
	g_auth_role = AK_ROLE_OWNER;
	return true;
#endif
	// MCP capture mode: auth already verified by the MCP handler (device password only)
	if (g_mcp_capture_active) { g_auth_role = AK_ROLE_OWNER; return true; }
	// Locked out after repeated failures (all platforms, per client address)
	const uint32_t client_ip = req.getRemoteIP();
	if (en18031_login_locked(client_ip)) {
		otf_send_result(OTF_PARAMS, HTML_UNAUTHORIZED);
		return false;
	}
#if !EN18031_COMPLIANCE
	if (os.iopts[IOPT_IGNORE_PASSWORD]) { g_auth_role = AK_ROLE_OWNER; return true; }
#endif
	// EN 18031-1 builds: IOPT_IGNORE_PASSWORD is not honoured

	/*if(req.isCloudRequest()){ // password is not required if this is coming from cloud connection
		return true;
	}*/

	// Check password parameter
	const char *pw = req.getQueryParameter("pw");
	bool pw_valid = (pw != NULL && os.password_verify(pw));
	if(pw_valid) {
		en18031_login_ok(client_ip);
		g_auth_role = AK_ROLE_OWNER;
		return true;
	}
#if defined(OS_ACCESS_KEYS)
	if(pw != NULL) {
		uint8_t role = ak_verify(pw);
		if(role) {
			en18031_login_ok(client_ip); // a valid key is a successful login, even if this endpoint is denied
			uint8_t need = ak_required_role(req.getPath(), ak_req_has_param, (void *)&req);
			if(role >= need) {
				g_auth_role = role;
				return true;
			}
			otf_send_result(OTF_PARAMS, HTML_NOT_PERMITTED, "role");
			return false;
		}
	}
#endif
	if(pw != NULL) en18031_login_fail(client_ip); // missing pw (UI probing fwv) is not an attempt

	/* if fwv_on_fail is true, output fwv if password check has failed */
	if(fwv_on_fail) {
		rewind_ether_buffer();
		bfill.emit_p(PSTR("{\"$F\":$D}"), iopt_json_names+0, os.iopts[0]);
		print_header(OTF_PARAMS,true,strlen(ether_buffer));
		res.writeBodyData(ether_buffer, strlen(ether_buffer));
	} else {
		otf_send_result(OTF_PARAMS, HTML_UNAUTHORIZED);
	}
	return false;
}

/** Common handler prologue: verify the password, reset the output buffer and
 *  send the JSON response header. Returns false when the request was rejected
 *  (the 401 reply has already been sent). */
static bool api_begin(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return false;
	rewind_ether_buffer();
	print_header(OTF_PARAMS);
	return true;
}

void server_json_board_attrib(const char* name, unsigned char *attrib)
{
	bfill.emit_p(PSTR("\"$F\":["), name);
	for(unsigned char i=0;i<os.nboards;i++) {
		bfill.emit_p(PSTR("$D"), attrib[i]);
		if(i!=os.nboards-1)
			bfill.emit_p(PSTR(","));
	}
	bfill.emit_p(PSTR("],"));
}

void server_json_stations_attrib(const char* name, unsigned char *attrib)
{
	bfill.emit_p(PSTR("\"$F\":["), name);
	for(unsigned char bid=0;bid<os.nboards;bid++) {
		for (unsigned char s = 0; s < 8; s++) {
			bfill.emit_p(PSTR("$D"), attrib[bid * 8 + s]);
			if(bid != os.nboards-1 || s < 7) {
				bfill.emit_p(PSTR(","));
			}
		}
	}
	bfill.emit_p(PSTR("],"));
}

void server_json_stations_attrib16(const char* name, uint16_t *attrib)
{
	bfill.emit_p(PSTR("\"$F\":["), name);
	for(unsigned char bid=0;bid<os.nboards;bid++) {
		for (unsigned char s = 0; s < 8; s++) {
			bfill.emit_p(PSTR("$D"), attrib[bid * 8 + s]);
			if(bid != os.nboards-1 || s < 7) {
				bfill.emit_p(PSTR(","));
			}
		}
	}
	bfill.emit_p(PSTR("],"));
}

void server_json_stations_main(OTF_PARAMS_DEF) {
	server_json_board_attrib(PSTR("masop"), os.attrib_mas);
	server_json_board_attrib(PSTR("masop2"), os.attrib_mas2);
	server_json_board_attrib(PSTR("ignore_rain"), os.attrib_igrd);
	server_json_board_attrib(PSTR("ignore_sn1"), os.attrib_igs);
	server_json_board_attrib(PSTR("ignore_sn2"), os.attrib_igs2);
	server_json_board_attrib(PSTR("stn_dis"), os.attrib_dis);
	server_json_board_attrib(PSTR("stn_spe"), os.attrib_spe);
	server_json_stations_attrib(PSTR("stn_grp"), os.attrib_grp);
	server_json_stations_attrib16(PSTR("stn_fas"), os.attrib_fas);
	server_json_stations_attrib16(PSTR("stn_favg"), os.attrib_favg);

	bfill.emit_p(PSTR("\"snames\":["));
	unsigned char sid;
	for(sid=0;sid<os.nstations;sid++) {
		os.get_station_name(sid, tmp_buffer);
		bfill_emit_json_str(tmp_buffer);
		if(sid!=os.nstations-1)
			bfill.emit_p(PSTR(","));
		if (available_ether_buffer() <=0 ) {
			send_packet(OTF_PARAMS);
		}
	}
	bfill.emit_p(PSTR("],\"maxlen\":$D}"), STATION_NAME_SIZE);
}

/** Output stations data */
void server_json_stations(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	bfill.emit_p(PSTR("{"));
	server_json_stations_main(OTF_PARAMS);
	handle_return(HTML_OK);
}

/** Output station special attribute */
void server_json_station_special(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	unsigned char sid;
	unsigned char comma=0;
	StationData *data = (StationData*)tmp_buffer;

	bfill.emit_p(PSTR("{"));
	for(sid=0;sid<os.nstations;sid++) {
		unsigned char bid=sid>>3,s=sid&0x07;
		if(os.attrib_spe[bid]&(1<<s)) { // check if this is a special station
			os.get_station_data(sid, data);
			if (comma) bfill.emit_p(PSTR(","));
			else {comma=1;}
			bfill.emit_p(PSTR("\"$D\":{\"st\":$D,\"sd\":\"$S\"}"), sid, data->type, data->sped);
		}
		if (available_ether_buffer() <=0 ) {
			send_packet(OTF_PARAMS);
		}
	}
	bfill.emit_p(PSTR("}"));
	handle_return(HTML_OK);
}

void server_change_board_attrib(const OTF::Request &req, char header, unsigned char *attrib)
{
	char tbuf2[6] = {0};
	unsigned char bid;
	tbuf2[0]=header;
	for(bid=0;bid<os.nboards;bid++) {
		snprintf(tbuf2+1, 4, "%d", bid);
          if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, tbuf2)) {
            attrib[bid] = atoi(tmp_buffer);
          }
	}
}

void server_change_stations_attrib(const OTF::Request &req, char header, unsigned char *attrib)
{
	char tbuf2[6] = {0};
	unsigned char bid, s, sid;
	tbuf2[0]=header;
	for(bid=0;bid<os.nboards;bid++) {
		for(s=0;s<8;s++) {
			sid=bid*8+s;
			snprintf(tbuf2+ 1, 4, "%d", sid);
			if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, tbuf2)) {
				attrib[sid] = atoi(tmp_buffer);
			}
		}
	}
}

void server_change_stations_attrib16(const OTF::Request &req, char header, uint16_t *attrib)
{
	char tbuf2[6] = {0};
	unsigned char bid, s, sid;
	tbuf2[0]=header;
	for(bid=0;bid<os.nboards;bid++) {
		for(s=0;s<8;s++) {
			sid=bid*8+s;
			snprintf(tbuf2+1, 3, "%hhu", (int)sid);
			if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, tbuf2)) {
				attrib[sid] = atoi(tmp_buffer);
			}
		}
	}
}

/**Change Station Name and Attributes
 * Command: /cs?pw=xxx&s?=x&m?=x&i?=x&n?=x&d?=x
 *
 * pw: password
 * s?: station name (? is station index, starting from 0)
 * m?: master operation bit field (? is board index, starting from 0)
 * i?: ignore rain bit field
 * n?: master2 operation bit field
 * d?: disable sation bit field
 * q?: station sequential bit field
 * p?: station special flag bit field
 * g?: sequential group id
 * f?: flow alert setpoint value
 */
void server_change_stations(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	unsigned char sid;
	char tbuf2[5] = {'s', 0, 0, 0, 0};
	// process station names
	for(sid=0;sid<os.nstations;sid++) {
		snprintf(tbuf2+1, 4, "%d", sid);
		if(findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, tbuf2)) {
			strReplaceQuoteBackslash(tmp_buffer);
			os.set_station_name(sid, tmp_buffer);
		}
	}

	server_change_board_attrib(FKV_SOURCE, 'm', os.attrib_mas); // master1
	server_change_board_attrib(FKV_SOURCE, 'i', os.attrib_igrd); // ignore rain delay
	server_change_board_attrib(FKV_SOURCE, 'j', os.attrib_igs); // ignore sensor1
	server_change_board_attrib(FKV_SOURCE, 'k', os.attrib_igs2); // ignore sensor2
	server_change_board_attrib(FKV_SOURCE, 'n', os.attrib_mas2); // master2
	server_change_board_attrib(FKV_SOURCE, 'd', os.attrib_dis); // disable
	server_change_stations_attrib(FKV_SOURCE, 'g', os.attrib_grp); // sequential groups
	server_change_stations_attrib16(FKV_SOURCE, 'f', os.attrib_fas); // flow alert setpoint
	server_change_stations_attrib16(FKV_SOURCE, 'a', os.attrib_favg); // flow avg values
	/* handle special data */
	if(findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("sid"), true)) {
		sid = atoi(tmp_buffer);
		if(sid<0 || sid>=os.nstations) handle_return(HTML_DATA_OUTOFBOUND);
		if(findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("st"), true) &&
			findKeyVal(FKV_SOURCE, tmp_buffer+1, TMP_BUFFER_SIZE-1, PSTR("sd"), true)) {

			tmp_buffer[0]-='0';
			tmp_buffer[STATION_SPECIAL_DATA_SIZE] = 0;

			if(tmp_buffer[0] == STN_TYPE_GPIO) {
				// check that pin does not clash with OSPi pins
				unsigned char gpio = (tmp_buffer[1] - '0') * 10 + tmp_buffer[2] - '0';
				unsigned char activeState = tmp_buffer[3] - '0';

				unsigned char gpioList[] = PIN_FREE_LIST;
				bool found = false;
				for (unsigned char i = 0; i < sizeof(gpioList) && found == false; i++) {
					if (gpioList[i] == gpio) found = true;
				}
				if (!found || activeState > 1) {
					handle_return(HTML_DATA_OUTOFBOUND);
				}
			} else if ((tmp_buffer[0] == STN_TYPE_HTTP) || (tmp_buffer[0] == STN_TYPE_HTTPS) || (tmp_buffer[0] == STN_TYPE_REMOTE_OTC)) {
				if (strlen(tmp_buffer+1) > sizeof(HTTPStationData)) {
					handle_return(HTML_DATA_OUTOFBOUND);
				}
			} else if (tmp_buffer[0] == STN_TYPE_ZIGBEE) {
				if (strlen(tmp_buffer+1) > STATION_SPECIAL_DATA_SIZE) {
					handle_return(HTML_DATA_OUTOFBOUND);
				}
			}
			// write spe data
			file_write_block(STATIONS_FILENAME, tmp_buffer,
				(uint32_t)sid*sizeof(StationData)+offsetof(StationData,type), STATION_SPECIAL_DATA_SIZE+1);

		} else {

			handle_return(HTML_DATA_MISSING);

		}
	}
	// handle special attribute after parameters have been processed
	server_change_board_attrib(FKV_SOURCE, 'p', os.attrib_spe);

	os.attribs_save();
#if defined(ESP32) && defined(ENABLE_RAINMAKER)
	if (auto *rm = OSRainMaker::get()) rm->sync_zones();
#endif
	handle_return(HTML_SUCCESS);
}

/** Parse one number from a comma separate list */
uint16_t parse_listdata(char **p) {
	char* pv;
	int i=0;
	tmp_buffer[i]=0;
	// copy to tmp_buffer until a non-number is encountered
	for(pv=(*p);pv<(*p)+10;pv++) {
		if ((*pv)=='-' || (*pv)=='+' || ((*pv)>='0'&&(*pv)<='9'))
			tmp_buffer[i++] = (*pv);
		else
			break;
	}
	tmp_buffer[i]=0;
	*p = pv+1;
	return (uint16_t)atol(tmp_buffer);
}

void manual_start_program(unsigned char, unsigned char, unsigned char, unsigned char usa);
// upstream "Expanded Sensor" API helpers (defined further below)
static bool compat_parse_snadj(char *buf, uint8_t &flag, uint16_t &uuid, SensorPoint_t *points, uint8_t &n);
static bool compat_parse_points(char *buf, SensorPoint_t *points, uint8_t &n, bool require_nonneg_y);
static unsigned char compat_result_to_html(CompatResult r);
void server_json_sensors_main(OTF_PARAMS_DEF);
void stop_program(unsigned char);

/** Manual start program
 * Command: /mp?pw=xxx&pid=xx&uwt=x&qo=x
 *
 * pw:	password
 * pid: program index (0 refers to the first program)
 * uwt: use weather (i.e. watering percentage)
 * qo: queue option (0: append; 1: insert at front; 2: replace (default) )
 */
void server_manual_program(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("pid"), true))
		handle_return(HTML_DATA_MISSING);

	int pid=atoi(tmp_buffer);
	if (pid < 0 || pid >= pd.nprograms) {
		handle_return(HTML_DATA_OUTOFBOUND);
	}

	unsigned char uwt = 255;  // default: use the program's own weather setting
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("uwt"), true)) {
		uwt = atoi(tmp_buffer);
	}

	// usa: upstream 2.2.1(5) "use sensor adjustment" (1/0). When absent the
	// OpenSprinklerShop behaviour is kept: the adjustment is always applied.
	unsigned char usa = 255;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("usa"), true)) {
		usa = (tmp_buffer[0]=='1') ? 1 : 0;
	}

	unsigned char qo = QUEUE_OPTION_REPLACE;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("qo"), true)) {
		qo=(unsigned char)atoi(tmp_buffer);
	}
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("stop"), true)) {
		int16_t stop = atoi(tmp_buffer);
		if (stop) {
			stop_program(pid+1);
			handle_return(HTML_SUCCESS);
		}
	}

	if (qo == QUEUE_OPTION_REPLACE) {
		// reset all stations and clear queue
		reset_all_stations_immediate();
	}

	// reset all stations and prepare to run one-time program
	//reset_all_stations_immediate();

	manual_start_program(pid+1, uwt, qo, usa);

	handle_return(HTML_SUCCESS);
}

/**
 * Change run-once program
 * Command: /cr?pw=xxx&t=[x,x,x...]&cnt?=xxx&int?=xxx&uwt?=xxx&&anno?=xxx
 *
 * pw: password
 * t:  station water time
 * cnt?: repeat count
 * int?: repeat interval
 * uwt?: use weather adjustment
 * anno?: annotation for station ordering (refer to program name annotation)
 */
void server_change_runonce(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;
	if(!findKeyVal(FKV_SOURCE,tmp_buffer,TMP_BUFFER_SIZE, "t", false)) handle_return(HTML_DATA_MISSING);
	char *pv = tmp_buffer+1;

	ProgramStruct prog, annoprog;
	unsigned char ns = os.nstations;

	uint16_t dur;
	for(int i=0;i<ns;i++) {
		dur = parse_listdata(&pv);
		prog.durations[i] = dur > 0 ? dur : 0;
	}

	unsigned char order[ns];
	annoprog.name[0] = 0;
	// check if anno parameter is provided
	if(findKeyVal(FKV_SOURCE,tmp_buffer,PROGRAM_NAME_SIZE-1,PSTR("anno"),true)){
		tmp_buffer[PROGRAM_NAME_SIZE-1] = 0; // make sure it ends properly
		strcpy(annoprog.name, tmp_buffer);
	}
	annoprog.gen_station_runorder(1, order);

	//check if repeat count is defined and create program to perform the repetitions
	if(findKeyVal(FKV_SOURCE,tmp_buffer,TMP_BUFFER_SIZE,PSTR("cnt"),true)){
		prog.starttimes[1] = (uint16_t)atol(tmp_buffer) - 1;
		if(prog.starttimes[1] >= 0){
			if(findKeyVal(FKV_SOURCE,tmp_buffer,TMP_BUFFER_SIZE,PSTR("int"),true)){
				prog.starttimes[2] = (uint16_t)atol(tmp_buffer);
			}else{
				handle_return(HTML_DATA_MISSING);
			}
			//check for positive interval length
			if(prog.starttimes[2] < 1){
				handle_return(HTML_DATA_OUTOFBOUND);
			}
			unsigned long curr_time = os.now_tz();

			curr_time = (curr_time / 60) + prog.starttimes[2] + 1; //time in minutes for one interval past current time
			uint16_t epoch_t = curr_time / 1440;

			//if repeat count and interval are defined --> complete program
			prog.enabled = 1;
			prog.use_weather = 0;
			if(findKeyVal(FKV_SOURCE,tmp_buffer,TMP_BUFFER_SIZE,PSTR("uwt"),true)){
				if((uint16_t)atol(tmp_buffer)){
					prog.use_weather = 1;
				}
			}
			prog.oddeven = 0;
			prog.type = 1;
			prog.starttime_type = 0;
			prog.en_daterange = 0;
			prog.days[0] = (epoch_t >> 8) & 0b11111111; //one interval past current day in epoch time
			prog.days[1] = epoch_t & 0b11111111; //one interval past current day in epoch time
			prog.starttimes[0] = curr_time % 1440; //one interval past current time
			strcpy_P(prog.name, PSTR("Run-Once with repeat"));
			strncat(prog.name, annoprog.name, PROGRAM_NAME_SIZE-strlen(prog.name)-1);
			prog.name[PROGRAM_NAME_SIZE-1]=0;

			//if no more repeats, remove interval to flag for deletion
			if(prog.starttimes[1] == 0){
				prog.starttimes[2] = 0;
			}

			if(!pd.add(&prog)){
				handle_return(HTML_DATA_OUTOFBOUND);
			}
		}
	}

	//No repeat count defined or first repeat --> use old API
	unsigned char sid, bid, s;
	boolean match_found = false;

	unsigned char wl = 100;
	if(findKeyVal(FKV_SOURCE,tmp_buffer,TMP_BUFFER_SIZE,PSTR("uwt"),true)){
		if(tmp_buffer[0]=='1') wl = os.iopts[IOPT_WATER_PERCENTAGE];
	}

	unsigned char qo = QUEUE_OPTION_REPLACE;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("qo"), true)) {
		qo=(unsigned char)atoi(tmp_buffer);
	}
	if (qo == QUEUE_OPTION_REPLACE) {
		// reset all stations and clear queue
		reset_all_stations_immediate();
	}

	for(unsigned char oi=0;oi<ns;oi++) {
		sid=order[oi];
		dur=prog.durations[sid]*wl/100;
		bid=sid>>3;
		s=sid&0x07;
		// if non-zero duration is given
		// and if the station has not been disabled
		if (dur>0 && !(os.attrib_dis[bid]&(1<<s))) {
			RuntimeQueueStruct *q = pd.enqueue();
			if (q) {
				q->st = 0;
				q->dur = water_time_resolve(dur);
				q->pid = 254;
				q->sid = sid;
				match_found = true;
			}
		}
	}
	if(match_found) {
		schedule_all_stations(os.now_tz(), qo);
		handle_return(HTML_SUCCESS);
	}

	handle_return(HTML_DATA_MISSING);
}


/**
 * Delete a program
 * Command: /dp?pw=xxx&pid=xxx
 *
 * pw: password
 * pid:program index (-1 will delete all programs)
 */
void server_delete_program(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;
	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("pid"), true))
		handle_return(HTML_DATA_MISSING);

	int pid=atoi(tmp_buffer);
	if (pid == -1) {
		pd.eraseall();
	} else if (pid < pd.nprograms) {
		pd.del(pid);
	} else {
		handle_return(HTML_DATA_OUTOFBOUND);
	}

#if defined(ESP32) && defined(ENABLE_RAINMAKER)
	if (auto *rm = OSRainMaker::get()) rm->sync_programs();
#endif
	handle_return(HTML_SUCCESS);
}

/**
 * Move up a program
 * Command: /up?pw=xxx&pid=xxx
 *
 * pw:	password
 * pid: program index (must be 1 or larger, because we can't move up program 0)
*/
void server_moveup_program(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("pid"), true))
		handle_return(HTML_DATA_MISSING);

	int pid=atoi(tmp_buffer);
	if (!(pid>=1 && pid< pd.nprograms))
		handle_return(HTML_DATA_OUTOFBOUND);

	pd.moveup(pid);
#if defined(ESP32) && defined(ENABLE_RAINMAKER)
	if (auto *rm = OSRainMaker::get()) rm->sync_programs();
#endif
	handle_return(HTML_SUCCESS);
}

/**
 * Change a program
 * Command: /cp?pw=xxx&pid=x&v=[flag,days0,days1,[start0,start1,start2,start3],[dur0,dur1,dur2..]]
 *              &name=x&from=x&to=x
 *
 * pw:		password
 * pid:		program index
 * flag:	program flag
 * start?:up to 4 start times
 * dur?:	station water time
 * name:	program name
 * from:  start date of the program: an integer that's (month*32+day)
 * to:    end date of the program, same format as from
*/
const char _str_program[] PROGMEM = "Program ";
void server_change_program(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	unsigned char i;

	ProgramStruct prog;

	// parse program index
	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("pid"), true)) handle_return(HTML_DATA_MISSING);

	int pid=atoi(tmp_buffer);
	if (!(pid>=-1 && pid< pd.nprograms)) handle_return(HTML_DATA_OUTOFBOUND);

	// check if "en" parameter is present
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("en"), true)) {
		if(pid<0) handle_return(HTML_DATA_OUTOFBOUND);
		pd.set_flagbit(pid, PROGRAMSTRUCT_EN_BIT, (tmp_buffer[0]=='0')?0:1);
		handle_return(HTML_SUCCESS);
	}

	// check if "uwt" parameter is present
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("uwt"), true)) {
		if(pid<0) handle_return(HTML_DATA_OUTOFBOUND);
		pd.set_flagbit(pid, PROGRAMSTRUCT_UWT_BIT, (tmp_buffer[0]=='0')?0:1);
		handle_return(HTML_SUCCESS);
	}

	// parse program name
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("name"), true)) {
		strReplaceQuoteBackslash(tmp_buffer);
		strncpy(prog.name, tmp_buffer, PROGRAM_NAME_SIZE);
	} else {
		strcpy_P(prog.name, _str_program);
		snprintf(prog.name+8, PROGRAM_NAME_SIZE - 8, "%d", (pid==-1)? (pd.nprograms+1): (pid+1));
	}

	// parse program start date and end date
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("from"), true)) {
		int16_t date = atoi(tmp_buffer);
		if(!isValidDate(date)) handle_return(HTML_DATA_OUTOFBOUND);
		prog.daterange[0] = date;
		if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("to"), true)) {
			date = atoi(tmp_buffer);
			if(!isValidDate(date)) handle_return(HTML_DATA_OUTOFBOUND);
			prog.daterange[1] = date;
		} else {
			handle_return(HTML_DATA_MISSING);
		}
	}

	// snadj=flag,uuid,x0,y0,x1,y1,... (upstream 2.2.1(5) sensor adjustment).
	// Absent: the existing adjustment is left untouched.
	bool has_snadj = false;
	uint8_t snadj_flag = 0;
	uint16_t snadj_uuid = 0;
	uint8_t snadj_n = 0;
	SensorPoint_t snadj_points[SENSOR_MAX_POINTS];
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("snadj"), true)) {
		if (!compat_parse_snadj(tmp_buffer, snadj_flag, snadj_uuid, snadj_points, snadj_n)) handle_return(HTML_DATA_FORMATERROR);
		has_snadj = true;
	}

	if(!findKeyVal(FKV_SOURCE,tmp_buffer,TMP_BUFFER_SIZE, "v",false)) handle_return(HTML_DATA_MISSING);
	char *pv = tmp_buffer+1;

	// parse headers
	*(char*)(&prog) = parse_listdata(&pv);
	prog.days[0]= parse_listdata(&pv);
	prog.days[1]= parse_listdata(&pv);

	if (prog.type == PROGRAM_TYPE_INTERVAL) {
		if (prog.days[1] == 0) handle_return(HTML_DATA_OUTOFBOUND)
		else if (prog.days[1] >= 1) {
			// process interval day remainder (relative-> absolute)
			pd.drem_to_absolute(prog.days);
		}
	}

	// parse start times
	pv++; // this should be a '['
	for (i=0;i<MAX_NUM_STARTTIMES;i++) {
		prog.starttimes[i] = parse_listdata(&pv);
	}
	pv++; // this should be a ','
	pv++; // this should be a '['
	for (i=0;i<os.nstations;i++) {
		uint16_t pre = parse_listdata(&pv);
		prog.durations[i] = pre;
	}
	pv++; // this should be a ']'
	pv++; // this should be a ']'
	// parse program name

	// i should be equal to os.nstations at this point
	for(;i<MAX_NUM_STATIONS;i++) {
		prog.durations[i] = 0;		 // clear unused field
	}

	if (pid==-1) {
		// Reject a new program when the filesystem is too full to store it safely (#295)
		if(!config_space_for_new_entry(PROG_FILENAME)) handle_return(HTML_NOT_ENOUGH_SPACE);
		if(!pd.add(&prog)) handle_return(HTML_DATA_OUTOFBOUND);
		pid = pd.nprograms - 1;
#if defined(ESP32) && defined(ENABLE_RAINMAKER)
		if (auto *rm = OSRainMaker::get()) rm->sync_programs();
#endif
	} else {
		// If this program is currently running / queued with repeat instances,
		// invalidate all queued entries before applying the new definition so
		// stale repeats do not keep running with old settings.
		unsigned char target_pid = (unsigned char)pid + 1;
		for (int qi = (int)pd.nqueue - 1; qi >= 0; qi--) {
			RuntimeQueueStruct *q = pd.queue + qi;
			if (qpid_decode(q->pid) == target_pid) {
				q->dur = 0;
			}
		}

		if(!pd.modify(pid, &prog)) handle_return(HTML_DATA_OUTOFBOUND);
#if defined(ESP32) && defined(ENABLE_RAINMAKER)
		if (auto *rm = OSRainMaker::get()) rm->update_program_name((uint8_t)pid);
#endif
	}
	if (has_snadj) {
		CompatResult r = compat_snadj_apply((uint8_t)pid, snadj_flag, snadj_uuid, snadj_points, snadj_n);
		if (r != COMPAT_OK) handle_return(compat_result_to_html(r));
	}
	handle_return(HTML_SUCCESS);
}

void server_json_options_main() {
	unsigned char oid;
	for(oid=0;oid<NUM_IOPTS;oid++) {
		#if !defined(ARDUINO) // do not send the following parameters for non-Arduino platforms
		if (oid==IOPT_USE_NTP			|| oid==IOPT_USE_DHCP		 ||
				(oid>=IOPT_STATIC_IP1	&& oid<=IOPT_STATIC_IP4) ||
				(oid>=IOPT_GATEWAY_IP1 && oid<=IOPT_GATEWAY_IP4) ||
				(oid>=IOPT_DNS_IP1 && oid<=IOPT_DNS_IP4) ||
				(oid>=IOPT_SUBNET_MASK1 && oid<=IOPT_SUBNET_MASK4) ||
				(oid==IOPT_FORCE_WIRED))
				continue;
		#endif

		#if !(defined(ESP8266) || defined(ESP32) || defined(PIN_SENSOR2))
		// only OS 3.x or controllers that have PIN_SENSOR2 defined support sensor 2 options
		if (oid==IOPT_SENSOR2_TYPE || oid==IOPT_SENSOR2_OPTION || oid==IOPT_SENSOR2_ON_DELAY || oid==IOPT_SENSOR2_OFF_DELAY)
			continue;
		#endif

		int32_t v=os.iopts[oid];
		if (oid==IOPT_MASTER_OFF_ADJ || oid==IOPT_MASTER_OFF_ADJ_2 ||
				oid==IOPT_MASTER_ON_ADJ  || oid==IOPT_MASTER_ON_ADJ_2 ||
				oid==IOPT_STATION_DELAY_TIME) {
			v=water_time_decode_signed(v);
		}

		#if defined(ARDUINO)
		if (oid==IOPT_BOOST_TIME) {
			if (os.hw_type==HW_TYPE_AC || os.hw_type==HW_TYPE_UNKNOWN) continue;
			else v<<=2;
		}

		if (oid==IOPT_I_MIN_THRESHOLD || oid==IOPT_I_MAX_LIMIT) {
			if (os.hw_type==HW_TYPE_AC || os.hw_type==HW_TYPE_DC ) v*=10;
			else continue;
		}

		if (oid==IOPT_LATCH_ON_VOLTAGE || oid==IOPT_LATCH_OFF_VOLTAGE) {
			if (os.hw_type!=HW_TYPE_LATCH) continue;
		}

		if (oid==IOPT_TARGET_PD_VOLTAGE) {
			if (!(os.hw_rev==4 && os.hw_type==HW_TYPE_DC)) continue;
		}
		#else
		if (oid==IOPT_BOOST_TIME || oid==IOPT_I_MIN_THRESHOLD || oid==IOPT_I_MAX_LIMIT || oid==IOPT_LATCH_ON_VOLTAGE || oid==IOPT_LATCH_OFF_VOLTAGE || oid==IOPT_TARGET_PD_VOLTAGE) continue;
		#endif

		#if defined(ESP8266)
		if (oid==IOPT_HW_VERSION) {
			v+=os.hw_rev;	// for OS3.x, add hardware revision number
		}
		#endif

		if (oid==IOPT_SEQUENTIAL_RETIRED || oid==IOPT_URS_RETIRED || oid==IOPT_RSO_RETIRED) continue;

#if defined(ARDUINO)
		#if defined(ESP8266) || defined(ESP32)
		// for SSD1306, we can't adjust contrast or backlight
		if(oid==IOPT_LCD_CONTRAST || oid==IOPT_LCD_BACKLIGHT) continue;
		#else
		if (os.lcd.type() == LCD_I2C) {
			// for I2C type LCD, we can't adjust contrast or backlight
			if(oid==IOPT_LCD_CONTRAST || oid==IOPT_LCD_BACKLIGHT) continue;
		}
		#endif
#else
		// for Linux-based platforms, we can't adjust contrast or backlight
		if(oid==IOPT_LCD_CONTRAST || oid==IOPT_LCD_BACKLIGHT) continue;
#endif

		// each json name takes 5 characters
		strncpy_P0(tmp_buffer, iopt_json_names+oid*5, 5);
		bfill.emit_p(PSTR("\"$S\":$D"), tmp_buffer, v);
		if(oid!=NUM_IOPTS-1)
			bfill.emit_p(PSTR(","));
	}

	//feature flag Analog Sensor API
	bfill.emit_p(PSTR(",\"feature\":\"ASB"));
	#if defined(ESP32)
	bfill.emit_p(PSTR(",ESP32"));
	#endif
	#if defined(OS_ENABLE_BLE)
	bfill.emit_p(PSTR(",BLE"));
	#endif
	#if defined(OS_ENABLE_ZIGBEE)
	bfill.emit_p(PSTR(",ZIGBEE"));
	#endif
	#if defined(ENABLE_MATTER)
	bfill.emit_p(PSTR(",MATTER"));
	#endif
	#if defined(ENABLE_RAINMAKER)
	bfill.emit_p(PSTR(",RAINMAKER"));
	#endif
	#if defined(ENABLE_DEBUG)
	bfill.emit_p(PSTR(",DEBUG"));
	#endif
	bfill.emit_p(PSTR("\""));

	bfill.emit_p(PSTR(",\"dexp\":$D,\"mexp\":$D,\"hwt\":$D,"), os.detect_exp(), MAX_EXT_BOARDS, os.hw_type);
	#if EN18031_COMPLIANCE
	// EN 18031-1: 1 while the factory default password ('opendoor') is still active (UI should ask for a new one)
	bfill.emit_p(PSTR("\"pwdef\":$D,"), os.password_is_default() ? 1 : 0);
	#endif
#if defined(OS_ACCESS_KEYS)
	// role of the current login: 0 = device password (owner), 1 read, 2 control, 3 control+firmware
	bfill.emit_p(PSTR("\"akr\":$D,"), (g_auth_role == AK_ROLE_NONE) ? 0 : (int)g_auth_role);
#endif

	// print master array
	unsigned char masid, optidx;
	bfill.emit_p(PSTR("\"ms\":["));
	for (masid = 0; masid < NUM_MASTER_ZONES; masid++) {
		for (optidx = 0; optidx < NUM_MASTER_OPTS; optidx++) {
			bfill.emit_p(PSTR("$D"), os.masters[masid][optidx]);
			bfill.emit_p((masid == NUM_MASTER_ZONES - 1 && optidx == NUM_MASTER_OPTS - 1) ? PSTR("]}") : PSTR(","));
		}
	}
}

/** Output Options */
void server_json_options(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS,true)) return;
	rewind_ether_buffer();
	print_header(OTF_PARAMS);
	bfill.emit_p(PSTR("{"));
	server_json_options_main();
	handle_return(HTML_OK);
}

void server_json_programs_main(OTF_PARAMS_DEF) {

	bfill.emit_p(PSTR("\"nprogs\":$D,\"nboards\":$D,\"mnp\":$D,\"mnst\":$D,\"pnsize\":$D,\"pd\":["),
							 pd.nprograms, os.nboards, MAX_NUM_PROGRAMS, MAX_NUM_STARTTIMES, PROGRAM_NAME_SIZE);
	unsigned char pid, i;
	ProgramStruct prog;
	for(pid=0;pid<pd.nprograms;pid++) {
		pd.read(pid, &prog);
		if (prog.type == PROGRAM_TYPE_INTERVAL && prog.days[1] >= 1) {
			pd.drem_to_relative(prog.days);
		}

		unsigned char bytedata = *(char*)(&prog);
		bfill.emit_p(PSTR("[$D,$D,$D,["), bytedata, prog.days[0], prog.days[1]);
		// start times data
		for (i=0;i<(MAX_NUM_STARTTIMES-1);i++) {
			bfill.emit_p(PSTR("$D,"), prog.starttimes[i]);
		}
		bfill.emit_p(PSTR("$D],["), prog.starttimes[i]);	// this is the last element
		// station water time
		for (i=0; i<os.nstations-1; i++) {
			bfill.emit_p(PSTR("$L,"),(uint32_t)prog.durations[i]);
		}
		bfill.emit_p(PSTR("$L],\""),(uint32_t)prog.durations[i]); // this is the last element
		// program name
		strncpy(tmp_buffer, prog.name, PROGRAM_NAME_SIZE);
		tmp_buffer[PROGRAM_NAME_SIZE] = 0;	// make sure the string ends
		bfill.emit_p(PSTR("$S\",[$D,$D,$D],"), tmp_buffer,prog.en_daterange,prog.daterange[0],prog.daterange[1]);
		// upstream 2.2.1(5): sensor adjustment object as 8th element ({} when none)
		compat_emit_program_adjust_json(bfill, pid);
		bfill.emit_p(PSTR("]"));
		if(pid!=pd.nprograms-1) {
			bfill.emit_p(PSTR(","));
		}
		// push out a packet if available
		// buffer size is getting small
		if (available_ether_buffer() <= 0) {
			send_packet(OTF_PARAMS);
		}
	}
	bfill.emit_p(PSTR("]}"));
}

/** Output program data */
void server_json_programs(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;
	bfill.emit_p(PSTR("{"));
	server_json_programs_main(OTF_PARAMS);
	handle_return(HTML_OK);
}

/** Output script url form */
void server_view_scripturl(OTF_PARAMS_DEF) {
	rewind_ether_buffer();
	print_header(OTF_PARAMS,false,strlen(ether_buffer));
#if defined(UI_LOCAL_SUPPORTED)
	// UI source selector (ui_local.cpp): device copy or external server, with
	// installation controls. hasher.js is served by the firmware itself
	// (/js/hasher.js) so the page works without Internet access.
	uint8_t uis = os.iopts[IOPT_UI_SOURCE];
	const char* uiv = ui_local_version();
	bfill.emit_p(PSTR(R"SU(<form name=of action=cu method=get><table cellspacing=12>
<tr><td><b>UI Source</b>:</td><td><label><input type=radio name=uis value=0 $S> External server, copy on this device when offline (recommended)</label><br>
<label><input type=radio name=uis value=1 $S> Always the copy on this device</label><br>
<label><input type=radio name=uis value=2 $S> External server only</label><br>
URL: <input type=text size=40 maxlength=$D value='$O' id=jsp name=jsp> <button type=button onclick='rst_jsp()'>Default</button><br>
Switch to the device copy after <input type=number min=0 max=60 size=3 name=uifb value=$D> s without the external loader (0 = only on error). Installed on device: <span id=uiv>$S</span></td></tr>
<tr><td></td><td><button type=button onclick="ul('install=1')">Install/update UI on device</button> <button type=button onclick="if(confirm('Remove the UI from the device?'))ul('remove=1')">Remove</button> <span id=uist></span></td></tr>
<tr><td><b>Weather</b>:</td><td><input type=text size=40 maxlength=$D value='$O' id=wsp name=wsp> <button type=button onclick='rst_wsp()'>Default</button></td></tr>
<tr><td><b>Password</b>:</td><td><input type=password size=32 name=pw id=pw value=''><input type=submit value=Save></td></tr>
</table></form>
<script src=/js/hasher.js></script>
<script>function rst_jsp(){document.getElementById('jsp').value='$S';}
function rst_wsp(){document.getElementById('wsp').value='$S';}
var st=document.getElementById('uist'),uv=document.getElementById('uiv'),tm=0;
function pwh(){var p=document.getElementById('pw').value;return /^[a-f0-9]{32}$/i.test(p)?p:md5(p);}
function ul(a){clearTimeout(tm);fetch('ul?pw='+pwh()+(a?'&'+a:'')).then(function(r){return r.json();}).then(function(j){
if(j.result==2){st.textContent='Invalid password';return;}
var m=['','Downloading','Verifying','Activating','Done','Error'][j.state]||'';
st.textContent=(m?m+' '+(j.state<4?j.progress+'%':''):'')+' '+(j.msg||'')+' (free: '+Math.round(j.free/1024)+' kB)';
uv.textContent=j.installed||'none';if(j.state>0&&j.state<4)tm=setTimeout(function(){ul('');},2000);});}
</script>)SU"),
	uis == UI_SOURCE_AUTO ? "checked" : "", uis == UI_SOURCE_LOCAL_ONLY ? "checked" : "", uis == UI_SOURCE_EXTERNAL ? "checked" : "",
	MAX_SOPTS_SIZE, SOPT_JAVASCRIPTURL, (int)os.iopts[IOPT_UI_FALLBACK], uiv[0] ? uiv : "none",
	MAX_SOPTS_SIZE, SOPT_WEATHERURL, DEFAULT_JAVASCRIPT_URL, DEFAULT_WEATHER_URL);
#else
	bfill.emit_p(PSTR(R"SU(<form name=of action=cu method=get><table cellspacing=12>
<tr><td><b>UI Source</b>:</td><td><input type=text size=40 maxlength=$D value='$O' id=jsp name=jsp></td></tr>
<tr><td></td><td><button type=button onclick='rst_jsp()'>Reset UI Source</button></td></tr>
<tr><td><b>Weather</b>:</td><td><input type=text size=40 maxlength=$D value='$O' id=wsp name=wsp></td></tr>
<tr><td></td><td><button type=button onclick='rst_wsp()'>Reset Weather Server</button></td></tr>
<tr><td><b>Password</b>:</td><td><input type=password size=32 name=pw value=''><input type=submit value=submit></tr>
</table></form>
<script src=/js/hasher.js></script>
<script>function rst_jsp() {document.getElementById('jsp').value='$S';}
function rst_wsp() {document.getElementById('wsp').value='$S';}</script>)SU"),
	MAX_SOPTS_SIZE, SOPT_JAVASCRIPTURL, MAX_SOPTS_SIZE, SOPT_WEATHERURL, DEFAULT_JAVASCRIPT_URL, DEFAULT_WEATHER_URL);
#endif
	handle_return(HTML_OK);
}

#if defined(ARDUINO)
/** MD5 helper for the firmware pages (/su), embedded so it works offline. */
void on_hasher_js(OTF_PARAMS_DEF) {
	res.writeStatus(200, F("OK"));
	res.writeHeader(F("Content-Type"), F("application/javascript; charset=utf-8"));
	print_cors_header(OTF_PARAMS);
	res.writeHeader(F("Content-Length"), (int)hasher_js_gz_len);
	res.writeHeader(F("Vary"), F("Accept-Encoding"));
	res.writeHeader(F("Content-Encoding"), F("gzip"));
	res.writeHeader(F("Cache-Control"), F("public, max-age=86400"));
	res.writeHeader(F("Connection"), F("close"));
	res.writeBodyData((const __FlashStringHelper*)hasher_js_gz, hasher_js_gz_len);
}
#elif defined(UI_LOCAL_SUPPORTED)
/** OSPi has no embedded copy: serve hasher.js from the on-device UI, or send
 *  the browser to the external UI host. */
void on_hasher_js(OTF_PARAMS_DEF) {
	if (ui_local_version()[0]) { ui_local_serve_path("/ui/js/hasher.js", res); return; }
	char *url = (char*)malloc(MAX_SOPTS_SIZE + 32);
	if (!url) return;
	os.sopt_load(SOPT_JAVASCRIPTURL, url, MAX_SOPTS_SIZE);
	url[MAX_SOPTS_SIZE] = 0;
	strcat(url, "/js/hasher.js");
	res.writeStatus(302, F("Found"));
	res.writeHeader(F("Location"), url);
	res.writeHeader(F("Content-Length"), 0);
	res.writeHeader(F("Connection"), F("close"));
	free(url);
}
#endif

#if defined(UI_LOCAL_SUPPORTED)
/** Everything that is not a registered route: /ui/* is the on-device UI,
 *  anything else answers like OTF's default (404 with CORS headers). */
void on_missing_page(OTF_PARAMS_DEF) {
	const char* p = req.getPath();
	if (p && strncmp(p, "/ui/", 4) == 0) { ui_local_serve(req, res); return; }
	res.writeStatus(404, F("Not found"));
	res.writeHeader(F("Content-Type"), F("text/plain"));
	res.writeHeader(F("Access-Control-Allow-Origin"), F("*"));
	res.writeHeader(F("Cache-Control"), F("max-age=0, no-cache, no-store, must-revalidate"));
	res.writeHeader(F("Connection"), F("close"));
	const char* msg = "The requested page does not exist";
	res.writeBodyData(msg, strlen(msg));
}

/** On-device UI status and control.
 * GET /ul?pw=xxx[&install=1[&url=...]][&remove=1[&ver=x.y.z.n]][&check=1]
 */
void server_ui_local(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;
	int action_result = -1;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("install"), true) && atoi(tmp_buffer) > 0) {
		char* url = NULL;
		if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("url"), true) && tmp_buffer[0]) {
			urlDecode(tmp_buffer);
			url = tmp_buffer;
		}
		action_result = ui_local_install_from_url(url, true) ? 1 : 0;
	} else if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("remove"), true) && atoi(tmp_buffer) > 0) {
		char ver[UI_LOCAL_VERSION_LEN] = "";
		if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("ver"), true)) {
			strncpy(ver, tmp_buffer, sizeof(ver) - 1);
		}
		action_result = ui_local_remove(ver[0] ? ver : NULL) ? 1 : 0;
	} else if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("check"), true) && atoi(tmp_buffer) > 0) {
		ui_local_request_check();
		action_result = 1;
	}
	char fw[UI_LOCAL_VERSION_LEN];
	ui_local_firmware_version(fw, sizeof(fw));
	char versions[160];
	ui_local_list_versions(versions, sizeof(versions));
	UiInstallState st = ui_local_install_state();
	char url[UI_LOCAL_URL_LEN];
	ui_local_default_url(url, sizeof(url));
	bfill.emit_p(PSTR("{\"fw\":\"$S\",\"installed\":\"$S\",\"exact\":$D,\"use\":$D,\"stale\":$D,\"src\":$D,\"fb\":$D,\"versions\":\"$S\","
	                  "\"state\":$D,\"progress\":$D,\"received\":$L,\"total\":$L,\"free\":$L,\"fs\":$L,\"busy\":$D,\"action\":$D,\"url\":\"$S\",\"msg\":\""),
		fw, ui_local_version(), ui_local_available() ? 1 : 0, ui_local_use() ? 1 : 0, ui_local_stale() ? 1 : 0,
		(int)os.iopts[IOPT_UI_SOURCE], (int)os.iopts[IOPT_UI_FALLBACK], versions,
		(int)st.status, (int)st.progress, (unsigned long)st.received, (unsigned long)st.total,
		(unsigned long)ui_local_free_bytes(), (unsigned long)ui_local_total_bytes(),
		ui_local_install_busy() ? 1 : 0, action_result, url);
	bfill_emit_json_escaped(st.message);
	bfill.emit_p(PSTR("\"}"));
	handle_return(HTML_OK);
}
#endif // UI_LOCAL_SUPPORTED

#if defined(OS_ACCESS_KEYS)
// ---- Access keys (docs/as_api_docs/access_keys.md) -------------------------
// All three endpoints are owner only (device password); process_password()
// rejects key logins for them via ak_required_role().

/** /ka: list access keys (never the key or its hash) */
void server_access_keys_list(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;
	bfill.emit_p(PSTR("{\"keys\":["));
	uint8_t n = ak_count();
	for (uint8_t i = 0; i < n; i++) {
		const AkRecord *k = ak_get(i);
		if (!k) break;
		bfill.emit_p(PSTR("$S{\"id\":$D,\"label\":\""), i ? "," : "", (int)k->id);
		bfill_emit_json_escaped(k->label);
		bfill.emit_p(PSTR("\",\"role\":$D,\"created\":$L,\"used\":$L}"),
			(int)k->role, (unsigned long)k->created, (unsigned long)k->used);
	}
	bfill.emit_p(PSTR("],\"max\":$D}"), AK_MAX_KEYS);
	handle_return(HTML_OK);
}

/** /kc?label=<urlenc>&role=1|2|3: create an access key. The key is returned
 *  exactly once and is not stored on the device. */
void server_access_keys_create(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;
	char label[AK_LABEL_LEN * 3 + 1];
	label[0] = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("label"), true)) {
		urlDecode(tmp_buffer);
		strncpy(label, tmp_buffer, sizeof(label) - 1);
		label[sizeof(label) - 1] = 0;
	}
	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("role"), true)) {
		otf_send_result(OTF_PARAMS, HTML_DATA_MISSING, "role");
		return;
	}
	int role = atoi(tmp_buffer);
	if (role < AK_ROLE_READ || role > AK_ROLE_FIRMWARE) {
		otf_send_result(OTF_PARAMS, HTML_DATA_OUTOFBOUND, "role");
		return;
	}
	char key[AK_KEY_STR_LEN + 1];
	int id = ak_create(label, (uint8_t)role, key);
	if (id == -1) { otf_send_result(OTF_PARAMS, HTML_DATA_OUTOFBOUND, "max"); return; }
	if (id == -3) { otf_send_result(OTF_PARAMS, HTML_DATA_FORMATERROR, "file"); return; }
	if (id < 0)   { otf_send_result(OTF_PARAMS, HTML_NOT_ENOUGH_SPACE, "write"); return; }
	rewind_ether_buffer();
	print_header(OTF_PARAMS);
	bfill.emit_p(PSTR("{\"result\":1,\"id\":$D,\"key\":\"$S\"}"), id, key);
	memset(key, 0, sizeof(key));
	handle_return(HTML_OK);
}

/** /kd?id=<n>: delete an access key */
void server_access_keys_delete(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;
	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("id"), true)) {
		otf_send_result(OTF_PARAMS, HTML_DATA_MISSING, "id");
		return;
	}
	int id = atoi(tmp_buffer);
	if (id <= 0 || id > 255 || !ak_delete((uint8_t)id)) {
		otf_send_result(OTF_PARAMS, HTML_DATA_OUTOFBOUND, "id");
		return;
	}
	otf_send_result(OTF_PARAMS, HTML_SUCCESS);
}
#endif // OS_ACCESS_KEYS

void server_json_controller_main(OTF_PARAMS_DEF) {
	unsigned char bid, sid;
	time_os_t curr_time = os.now_tz();
	bfill.emit_p(PSTR("\"masrd\":$D,"), os.master_redirect); // active master redirect (MONITOR_SET_MASTER), 0 = none
	bfill.emit_p(PSTR("\"devt\":$L,\"nbrd\":$D,\"en\":$D,\"sn1\":$D,\"sn2\":$D,\"rd\":$D,\"rdst\":$L,"
										"\"sunrise\":$D,\"sunset\":$D,\"eip\":$L,\"lwc\":$L,\"lswc\":$L,"
									"\"lupt\":$L,\"lrbtc\":$D,\"lrun\":[$D,$D,$D,$L],\"pq\":$D,\"pt\":$L,\"nq\":$D,\"ocs\":$D,\"ocma\":$D,"),
							(uint32_t)curr_time,
							os.nboards,
							os.status.enabled,
							os.status.sensor1_active,
							os.status.sensor2_active,
							os.status.rain_delayed,
							(uint32_t)os.nvdata.rd_stop_time,
							os.nvdata.sunrise_time,
							os.nvdata.sunset_time,
							os.nvdata.external_ip,
							(uint32_t)os.checkwt_lasttime,
							(uint32_t)os.checkwt_success_lasttime,
							(uint32_t)os.powerup_lasttime,
							os.last_reboot_cause,
							pd.lastrun.station,
							pd.lastrun.program,
							pd.lastrun.duration,
							pd.lastrun.endtime,
							os.status.pause_state,
							os.pause_timer,
							pd.nqueue,
							os.status.overcurrent_sid,
							os.status.overcurrent_ma);

#if defined(ESP8266) || defined(ESP32)
	bfill.emit_p(PSTR("\"RSSI\":$D,"), (int16_t)WiFi.RSSI());
	// Active network interface: 1 = wired Ethernet, 0 = WiFi. The UI uses it to
	// label the connection and to hide the (stale) WiFi strength on Ethernet.
	bfill.emit_p(PSTR("\"eth\":$D,"), useEth ? 1 : 0);
	// W5500 Ethernet recoveries since boot (eth_w5500.cpp); 0 on WiFi or ENC28J60.
	bfill.emit_p(PSTR("\"ethrst\":$D,"), eth_w5500_recover_count());
	bfill.emit_p(PSTR("\"apdv\":$D,"), os.actual_pd_voltage);
#endif

	char otc_buf[MAX_SOPTS_SIZE + 1];
	os.sopt_load(SOPT_OTC_OPTS, otc_buf, MAX_SOPTS_SIZE);
	normalize_json_object_fragment(otc_buf, sizeof(otc_buf));
#if defined(OS_ACCESS_KEYS)
	// The OTC token is the device's cloud identity: key logins do not see it.
	if (g_auth_role >= AK_ROLE_READ && g_auth_role <= AK_ROLE_FIRMWARE) mask_json_string_field(otc_buf, sizeof(otc_buf), "token");
#endif
	bfill.emit_p(PSTR("\"otc\":{$S},\"otcs\":$D,"), otc_buf, otf->getCloudStatus());

	unsigned char mac[6] = {0};
#if defined(ARDUINO)
	os.load_hardware_mac(mac, useEth);
#else
	os.load_hardware_mac(mac, true);
#endif

	bfill.emit_p(PSTR("\"mac\":\"$X:$X:$X:$X:$X:$X\","), mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

	{
		char opt_buf[MAX_SOPTS_SIZE + 1];
		os.sopt_load(SOPT_WEATHER_OPTS, opt_buf, MAX_SOPTS_SIZE);
		normalize_json_object_fragment(opt_buf, sizeof(opt_buf));
		mask_json_string_field(opt_buf, sizeof(opt_buf), "key"); // weather provider API key
		// Secrets are masked (finding 5): the IFTTT key is reported as set/unset,
		// the MQTT and e-mail passwords as SECRET_MASK; sending the mask back keeps them.
		// on-device UI: installed version served locally, whether the home page
		// uses it, and whether it is an older version (local-only mode)
#if defined(UI_LOCAL_SUPPORTED)
		bfill.emit_p(PSTR("\"uiv\":\"$S\",\"uia\":$D,\"uist\":$D,"), ui_local_version(), ui_local_use() ? 1 : 0, ui_local_stale() ? 1 : 0);
#endif
		bfill.emit_p(PSTR("\"loc\":\"$O\",\"jsp\":\"$O\",\"wsp\":\"$O\",\"wto\":{$S},\"ifkey\":\"$S\",\"mqtt\":"),
					 SOPT_LOCATION,
					 SOPT_JAVASCRIPTURL,
					 SOPT_WEATHERURL,
					 opt_buf,
					 sopt_is_set(SOPT_IFTTT_KEY) ? SECRET_MASK : "");

		os.sopt_load(SOPT_MQTT_OPTS, opt_buf, MAX_SOPTS_SIZE);
		normalize_json_object_fragment(opt_buf, sizeof(opt_buf));
		mask_json_string_field(opt_buf, sizeof(opt_buf), "pass");
		bfill.emit_p(PSTR("{$S},\"wtdata\":"), opt_buf);

		emit_json_object_value_or_empty(wt_rawData, TMP_BUFFER_SIZE);
		bfill.emit_p(PSTR(",\"wterr\":$D,\"wtreason\":$D,\"wtrestr\":$D,\"dname\":\"$O\","),
					 wt_errCode,
					 wt_errReason,
					 wt_restricted,
					 SOPT_DEVICE_NAME);
	}

#if defined(SUPPORT_EMAIL)
	{
		char email_buf[MAX_SOPTS_SIZE + 1];
		os.sopt_load(SOPT_EMAIL_OPTS, email_buf, MAX_SOPTS_SIZE);
		mask_json_string_field(email_buf, sizeof(email_buf), "pass");
		bfill.emit_p(PSTR("\"email\":"));
		emit_json_object_value_or_empty(email_buf, sizeof(email_buf));
		bfill.emit_p(PSTR(","));
	}
#endif

	{
		char push_buf[MAX_SOPTS_SIZE + 1];
		os.sopt_load(SOPT_PUSH_OPTS, push_buf, MAX_SOPTS_SIZE);
		bfill.emit_p(PSTR("\"push\":"));
		emit_json_object_value_or_empty(push_buf, sizeof(push_buf));
		bfill.emit_p(PSTR(","));
	}

	bfill.emit_p(PSTR("\"wls\":["));
	if (md_N == 0) {
		bfill.emit_p(PSTR("],"));
	}
	for (unsigned char idx = 0; idx < md_N; idx++) {
		bfill.emit_p(PSTR("$D"), (int)md_scales[idx]);
		bfill.emit_p((idx == md_N-1) ? PSTR("],") : PSTR(","));
	}

#if defined(ARDUINO)
	uint16_t current = os.read_current_cached(true); // main loop polls it; a fresh C5 read blocks 20 ms
		if(!os.status.program_busy) current=0; // show 0 at idle; baseline noise can be significant
		uint16_t valve_current = os.get_valve_current();
		bfill.emit_p(PSTR("\"curr\":$D,\"vcurr\":$D,\"blcurr\":$D,"), current, valve_current, os.baseline_current);
#endif
	if(os.iopts[IOPT_SENSOR1_TYPE]==SENSOR_TYPE_FLOW) {
		bfill.emit_p(PSTR("\"flcrt\":$L,\"flwrt\":$D,\"flcto\":$L,"), os.flowcount_rt, FLOWCOUNT_RT_WINDOW, flow_count);
		// pulses since the current watering cycle started (what the next flow log entry will report)
		ulong flcrun = (os.status.program_busy && flow_count>os.flowcount_log_start) ? (flow_count-os.flowcount_log_start) : 0;
		bfill.emit_p(PSTR("\"flcrun\":$L,"), flcrun);
	}

	bfill.emit_p(PSTR("\"sbits\":["));
	// print sbits
	for(bid=0;bid<os.nboards;bid++)
		bfill.emit_p(PSTR("$D,"), os.station_bits[bid]);
	bfill.emit_p(PSTR("0],\"ps\":["));
	// print ps
	for(sid=0;sid<os.nstations;sid++) {
		// if available ether buffer is getting small
		// send out a packet
		if(available_ether_buffer() <= 0) {
			send_packet(OTF_PARAMS);
		}
		unsigned long rem = 0;
		unsigned char qid = pd.station_qid[sid];
		RuntimeQueueStruct *q = pd.queue + qid;
		if (qid<255) {
			rem = (curr_time >= q->st) ? (q->st+q->dur-curr_time) : q->dur;
			if(rem>65535) rem = 0;
		}
		bfill.emit_p(PSTR("[$D,$L,$L,$D]"),
		(qid<255)?qpid_decode(q->pid):0, (uint32_t)rem, (uint32_t)((qid<255)?q->st:0), os.attrib_grp[sid]);
		bfill.emit_p((sid<os.nstations-1)?PSTR(","):PSTR("]"));
	}

	unsigned char gpioList[] = PIN_FREE_LIST;
	bfill.emit_p(PSTR(",\"gpio\":["));
	for (unsigned char i = 0; i < sizeof(gpioList); ++i)
	{
		if(i != sizeof(gpioList) - 1) {
			bfill.emit_p(PSTR("$D,"), gpioList[i]);
		} else {
			bfill.emit_p(PSTR("$D"), gpioList[i]);
		}
	}
	bfill.emit_p(PSTR("]"));

	//influxdb
	if (available_ether_buffer() <=0 ) {
		send_packet(OTF_PARAMS);
	}
	bfill.emit_p(PSTR(",\"influxdb\":"));
	server_influx_get_main();
	//end influxdb

	//belowmode
	if (available_ether_buffer() <=0 ) {
		send_packet(OTF_PARAMS);
	}
	uint16_t below_value = os.iopts[IOPT_BELOW2] | os.iopts[IOPT_BELOW1] << 8;
	bfill.emit_p(PSTR(",\"belowmode\":$D,\"belowvalue\":$D"), os.iopts[IOPT_BELOW_HANDLING], below_value);
	//end belowmode

	// Currently manually-running program id (1-based pid, 0 = none in manual execution)
	bfill.emit_p(PSTR(",\"nqpid\":$D"), pd.current_mpid);

	bfill.emit_p(PSTR("}"));
}

/** Output controller variables in json */
void server_json_controller(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	bfill.emit_p(PSTR("{"));
	server_json_controller_main(OTF_PARAMS);
	handle_return(HTML_OK);
}

/** Output homepage */
void server_home(OTF_PARAMS_DEF)
{
#if defined(UI_LOCAL_SUPPORTED)
	// Read the query before anything is written: request and response share
	// the buffer (see the note in server_change_options), the parameters are
	// gone once print_header() has run.
	bool force_local = false, force_ext = false;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("ui"), true)) {
		force_local = strcmp(tmp_buffer, "local") == 0 && ui_local_version()[0];
		force_ext = strcmp(tmp_buffer, "ext") == 0;
	}
#endif
	rewind_ether_buffer();
	print_header(OTF_PARAMS,false,strlen(ether_buffer));
	bfill.emit_p(PSTR("<!DOCTYPE html><html><head>$F</head><body><script>"), htmlMobileHeader);
	// send server variables and javascript packets
	bfill.emit_p(PSTR("var ver=$D,fwm=$D,ipas=$D;"),
							 OS_FW_VERSION, OS_FW_MINOR, os.iopts[IOPT_IGNORE_PASSWORD]);

#if defined(UI_LOCAL_SUPPORTED)
	// On-device UI (ui_local.cpp). The external UI is faster, so it stays the
	// default; the device copy is for offline / island operation. The browser
	// decides: the external loader gets an onerror handler and a watchdog, and
	// when it fails or has not run after IOPT_UI_FALLBACK seconds the page
	// reloads itself as /?ui=local, which serves only the local loader (no
	// second loader in the same document, the pending download is dropped by
	// the navigation). ?ui=ext forces the external loader. Relative URLs so it
	// also works behind the OTC relay prefix; home.js derives the UI root by
	// cutting "js/home.js" off its own URL, so the local loader lives at
	// ui/js/home.js (root = ui/).
	if ((ui_local_use() || force_local) && !force_ext) {
		bfill.emit_p(PSTR("</script><script src=\"ui/js/home.js\"></script></body></html>"));
	} else if (ui_local_fallback() && !force_ext) {
		bfill.emit_p(PSTR("function osUiL(){if(window.osUiD||window.currLocal)return;window.osUiD=1;location.replace(location.pathname+'?ui=local'+location.hash);}"
		                  "if($D)setTimeout(osUiL,$D000);</script>"
		                  "<script src=\"$O/home.js\" onerror=\"osUiL()\"></script></body></html>"),
		             (int)os.iopts[IOPT_UI_FALLBACK], (int)os.iopts[IOPT_UI_FALLBACK], SOPT_JAVASCRIPTURL);
	} else
#endif
	bfill.emit_p(PSTR("</script><script src=\"$O/home.js\"></script></body></html>"), SOPT_JAVASCRIPTURL);

	handle_return(HTML_OK);
}

/**
 * Change controller variables
 * Command: /cv?pw=xxx&rsn=x&rrsn=x&rbt=x&en=x&rd=x&rocs=x&re=x&ap=x
 *
 * pw:	password
 * rsn: reset all stations (0 or 1)
 * rrsn:reset all running stations (0 or 1)
 * rbt: reboot controller (0 or 1)
 * en:	enable (0 or 1)
 * rd:	rain delay hours (0 turns off rain delay)
 * re:	remote extension mode
 * rocs: reset overcurrent status (0 or 1)
 * ap:	reset to ap (ESP8266 only)
 * update: launch update script (for OSPi/Linux only)
 */
void server_change_values(OTF_PARAMS_DEF)
{
	extern uint32_t reboot_timer;
	if(!process_password(OTF_PARAMS)) return;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("rsn"), true) && atoi(tmp_buffer) > 0) {
		reset_all_stations();
	}

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("rrsn"), true) && atoi(tmp_buffer) > 0) {
		reset_all_stations(true);
	}

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("rocs"), true) && atoi(tmp_buffer) > 0) {
		os.status.overcurrent_sid = 0; // clear overcurrent status
		os.status.overcurrent_ma = 0;
	}

#if !defined(ARDUINO)
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("update"), true) && atoi(tmp_buffer) > 0) {
		os.update_dev();
	}
#endif

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("rbt"), true) && atoi(tmp_buffer) > 0) {
			os.status.safe_reboot = 0;
			reboot_timer = os.now_tz() + 1;
			handle_return(HTML_SUCCESS);
	}

#if defined(ESP8266) || defined(ESP32)
	// ethrst=1: run the W5500 Ethernet recovery now (support/diagnostics; the
	// network check triggers the same routine automatically). Result is "item":
	// the link state before the reset, 0 = no W5500 in use.
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("ethrst"), true) && atoi(tmp_buffer) > 0) {
			// Reply first: the recovery drops the link for a moment and blocks
			// until it is back, so the response must leave the chip before that.
			rewind_ether_buffer();
			bfill.emit_p(PSTR("{\"result\":$D,\"item\":$D}"), HTML_SUCCESS, eth_w5500_link_up() ? 1 : 0);
			print_header(OTF_PARAMS, true, strlen(ether_buffer));
			res.writeBodyData(ether_buffer, strlen(ether_buffer));
			eth_w5500_recover();
			return;
	}
#if defined(ENABLE_DEBUG) && defined(ESP8266)
	// ethpd=<ms>: ESP8266 debug builds only, see eth_w5500_test_linkdown()
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("ethpd"), true) && atoi(tmp_buffer) > 0) {
			uint32_t ms = (uint32_t)atoi(tmp_buffer);
			if (ms > 20000) ms = 20000;
			rewind_ether_buffer();
			bfill.emit_p(PSTR("{\"result\":$D,\"item\":$D}"), HTML_SUCCESS, (int)ms);
			print_header(OTF_PARAMS, true, strlen(ether_buffer));
			res.writeBodyData(ether_buffer, strlen(ether_buffer));
			eth_w5500_test_linkdown(ms);
			return;
	}
#endif
#endif

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("en"), true)) {
		if (tmp_buffer[0]=='1' && !os.status.enabled)  os.enable();
		else if (tmp_buffer[0]=='0' &&	os.status.enabled)	os.disable();
	}

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("rd"), true)) {
		int rd = atoi(tmp_buffer);
		if (rd>0) {
			os.nvdata.rd_stop_time = os.now_tz() + (unsigned long) rd * 3600;
			os.raindelay_start();
		} else if (rd==0){
			os.raindelay_stop();
		} else	handle_return(HTML_DATA_OUTOFBOUND);
	}

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("re"), true)) {
		if (tmp_buffer[0]=='1' && !os.iopts[IOPT_REMOTE_EXT_MODE]) {
			os.iopts[IOPT_REMOTE_EXT_MODE] = 1;
			os.iopts_save();
		} else if(tmp_buffer[0]=='0' && os.iopts[IOPT_REMOTE_EXT_MODE]) {
			os.iopts[IOPT_REMOTE_EXT_MODE] = 0;
			os.iopts_save();
		}
	}

	#if defined(ESP8266) || defined(ESP32)
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("ap"), true)) {
		os.reset_to_ap();
	}
	#endif
	handle_return(HTML_SUCCESS);
}

// remove spaces from a string
void string_remove_space(char *src) {
	char *dst = src;
	while(1) {
		if (*src != ' ') {
			*dst++ = *src;
		}
		if (*src == 0) break;
		src++;
	}
}


/**
 * Change script url
 * Command: /cu?pw=xxx&jsp=x
 *
 * pw:	password
 * jsp: Javascript path
 */
/** jsp/wsp end up unescaped in the <script src> of the device page (finding 6):
 *  accept only plain http(s) URLs without quotes, angle brackets, whitespace or
 *  control characters. */
static bool valid_script_url(const char* url) {
	size_t n = strlen(url);
	if (n < 8 || n >= MAX_SOPTS_SIZE) return false;
	if (strncasecmp(url, "http://", 7) != 0 && strncasecmp(url, "https://", 8) != 0) return false;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)url[i];
		if (c <= ' ' || c >= 127) return false;
		if (c == '"' || c == '\'' || c == '<' || c == '>' || c == '`' || c == '\\') return false;
	}
	return true;
}

void server_change_scripturl(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

#if defined(DEMO)
	handle_return(HTML_REDIRECT_HOME);
#endif
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("jsp"), true)) {
		tmp_buffer[TMP_BUFFER_SIZE-1]=0;	// make sure we don't exceed the maximum size
		// trim unwanted space characters
		string_remove_space(tmp_buffer);
		if (!valid_script_url(tmp_buffer)) handle_return(HTML_DATA_OUTOFBOUND);
		os.sopt_save(SOPT_JAVASCRIPTURL, tmp_buffer);
		cors_refresh_jsp_host();
	}
#if defined(UI_LOCAL_SUPPORTED)
	{
		bool ui_change = false;
		if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("uis"), true)) {
			int v = atoi(tmp_buffer);
			if (v < 0 || v > UI_SOURCE_EXTERNAL) handle_return(HTML_DATA_OUTOFBOUND);
			if (os.iopts[IOPT_UI_SOURCE] != (unsigned char)v) { os.iopts[IOPT_UI_SOURCE] = (unsigned char)v; ui_change = true; }
		}
		if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("uifb"), true)) {
			int fb = atoi(tmp_buffer);   // seconds until the browser falls back to the device copy
			if (fb < 0 || fb > 60) handle_return(HTML_DATA_OUTOFBOUND);
			if (os.iopts[IOPT_UI_FALLBACK] != (unsigned char)fb) { os.iopts[IOPT_UI_FALLBACK] = (unsigned char)fb; ui_change = true; }
		}
		if (ui_change) { os.iopts_save(); ui_local_refresh(); }
	}
#endif
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("wsp"), true)) {
		tmp_buffer[TMP_BUFFER_SIZE-1]=0;
		string_remove_space(tmp_buffer);
		if (!valid_script_url(tmp_buffer)) handle_return(HTML_DATA_OUTOFBOUND);
		os.sopt_save(SOPT_WEATHERURL, tmp_buffer);
	}
	rewind_ether_buffer();
	print_header(OTF_PARAMS,false,strlen(ether_buffer));
	bfill.emit_p(PSTR("$F"), htmlReturnHome);
	handle_return(HTML_OK);
}

/**
 * Change options
 * Command: /co?pw=xxx&o?=x&loc=x&ttt=x
 *
 * pw:	password
 * o?:	option name (? is option index)
 * loc: location
 * ttt: manual time (applicable only if ntp=0)
 */
void server_change_options(OTF_PARAMS_DEF)
{
	if(!process_password(OTF_PARAMS)) return;

	// temporarily save some old options values
	bool time_change = false;
	bool weather_change = false;
	bool sensor_change = false;
	bool tpdv_change = false;
	bool ui_change = false;

	// !!! p and bfill share the same buffer, so don't write
	// to bfill before you are done analyzing the buffer !!!
	// process option values
	unsigned char err = 0;
	unsigned char prev_value;
	unsigned char max_value;
	for (unsigned char oid=0; oid<NUM_IOPTS; oid++) {

		// skip options that cannot be set through /co command
		if (oid==IOPT_FW_VERSION || oid==IOPT_HW_VERSION || oid==IOPT_SEQUENTIAL_RETIRED ||
				oid==IOPT_DEVICE_ENABLE || oid==IOPT_FW_MINOR || oid==IOPT_REMOTE_EXT_MODE ||
				oid==IOPT_RESET || oid==IOPT_WIFI_MODE || oid==IOPT_URS_RETIRED || oid==IOPT_RSO_RETIRED)
			continue;
		prev_value = os.iopts[oid];
		max_value = pgm_read_byte(iopt_max+oid);

		// will no longer support oxx option names
		// json name only
		char tbuf2[6];
		strncpy_P0(tbuf2, iopt_json_names+oid*5, 5);
		if(findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, tbuf2)) {
			int32_t v = atol(tmp_buffer);
			if (oid==IOPT_MASTER_OFF_ADJ || oid==IOPT_MASTER_OFF_ADJ_2 ||
					oid==IOPT_MASTER_ON_ADJ  || oid==IOPT_MASTER_ON_ADJ_2  ||
					oid==IOPT_STATION_DELAY_TIME) {
				v=water_time_encode_signed(v);
			} // encode station delay time
			if(oid==IOPT_BOOST_TIME) {
				 v>>=2;
			}
			if(oid==IOPT_I_MIN_THRESHOLD || oid==IOPT_I_MAX_LIMIT) {
				v/=10;
			}
			if (oid==IOPT_UI_SOURCE && v>2) v = -1; // 3 = "unset" is internal (first-boot migration)
			if (v>=0 && v<=max_value) {
				os.iopts[oid] = v;
			} else {
				DEBUG_PRINTF("/co: OUTOFBOUND oid=%d key=%s val=%d max=%d\n", oid, tbuf2, (int)v, (int)max_value);
				err = 1;
			}
		}

		if (os.iopts[oid] != prev_value) {	// if value has changed
			if (oid==IOPT_UI_SOURCE || oid==IOPT_UI_FALLBACK) ui_change = true;
			if (oid==IOPT_TIMEZONE || oid==IOPT_USE_NTP)		time_change = true;
			if (oid>=IOPT_NTP_IP1 && oid<=IOPT_NTP_IP4)			time_change = true;
			if (oid==IOPT_USE_WEATHER) {
				weather_change = true;
				// California restriction is now indicated in wto and no longer by the highest bit of uwt. So we force that bit to 0
				os.iopts[oid] &= 0x7F;
			}
			if (oid>=IOPT_SENSOR1_TYPE && oid<=IOPT_SENSOR2_OFF_DELAY) sensor_change = true;
			if (oid==IOPT_TARGET_PD_VOLTAGE) tpdv_change = true;
		}
	}

	// Flow pulse divisor must be a positive integer.
	if (os.iopts[IOPT_FLOW_PULSE_DIV_0] == 0 && os.iopts[IOPT_FLOW_PULSE_DIV_1] == 0) {
		os.iopts[IOPT_FLOW_PULSE_DIV_0] = 1;
	}

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("loc"), true)) {
		strReplaceQuoteBackslash(tmp_buffer);
		DEBUG_PRINTF("/co: loc='%s'\n", tmp_buffer);
		if (os.sopt_save(SOPT_LOCATION, tmp_buffer)) { // if location string has changed
			weather_change = true;
		}
	}
	uint8_t keyfound = 0;
	if(findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("wto"), true)) {
		DEBUG_PRINTF("/co: wto='%s'\n", tmp_buffer);
		restore_masked_json_field(tmp_buffer, TMP_BUFFER_SIZE, "key", SOPT_WEATHER_OPTS);
		if (!parse_wto(tmp_buffer)) {
			tmp_buffer[0] = 0;
		}
		if (os.sopt_save(SOPT_WEATHER_OPTS, tmp_buffer)) {
			apply_monthly_adjustment(os.now_tz());
			weather_change = true;
		}
	}

	keyfound = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("ifkey"), true, &keyfound)) {
		strReplaceQuoteBackslash(tmp_buffer);
		if (strcmp(tmp_buffer, SECRET_MASK) != 0) os.sopt_save(SOPT_IFTTT_KEY, tmp_buffer); // mask = keep
	} else if (keyfound) {
		tmp_buffer[0]=0;
		os.sopt_save(SOPT_IFTTT_KEY, tmp_buffer);
	}

	keyfound = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("otc"), true, &keyfound)) {
		if (!normalize_json_object_fragment(tmp_buffer, TMP_BUFFER_SIZE)) {
			tmp_buffer[0] = 0;
		}
		os.sopt_save(SOPT_OTC_OPTS, tmp_buffer);
	} else if (keyfound) {
		tmp_buffer[0]=0;
		os.sopt_save(SOPT_OTC_OPTS, tmp_buffer);
	}

	keyfound = 0;
	if(findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("mqtt"), true, &keyfound)) {
		if (!normalize_json_object_fragment(tmp_buffer, TMP_BUFFER_SIZE)) {
			tmp_buffer[0] = 0;
		}
		restore_masked_json_field(tmp_buffer, TMP_BUFFER_SIZE, "pass", SOPT_MQTT_OPTS);
		os.sopt_save(SOPT_MQTT_OPTS, tmp_buffer);
		os.status.req_mqtt_restart = true;
	} else if (keyfound) {
		tmp_buffer[0]=0;
		os.sopt_save(SOPT_MQTT_OPTS, tmp_buffer);
		os.status.req_mqtt_restart = true;
	}

	//influxdb set
	keyfound = 0;
	if(findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("influxdb"), true, &keyfound)) {
		if (json_field_is_mask(tmp_buffer, "token")) {
			char* stored = (char*)malloc(TMP_BUFFER_SIZE_L);
			if (stored) {
				os.influxdb.get_influx_config(stored);
				restore_masked_json_field_from(tmp_buffer, TMP_BUFFER_SIZE, "token", stored);
				free(stored);
			}
		}
		os.influxdb.set_influx_config(tmp_buffer);
	} else if (keyfound) {
		tmp_buffer[0]=0;
		os.influxdb.set_influx_config(tmp_buffer);
	}
	//end influxdb set

	//below mode
	if(findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("belowmode"), true)) {
		os.iopts[IOPT_BELOW_HANDLING] = atoi(tmp_buffer);
	}
	if(findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("belowvalue"), true)) {
		uint16_t below_value = atoi(tmp_buffer);
		os.iopts[IOPT_BELOW1] = (below_value >> 8) & 0xFF;
		os.iopts[IOPT_BELOW2] = below_value & 0xFF;
	}
	//end below mode

	keyfound = 0;
	if(findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("email"), true, &keyfound)) {
		if (!normalize_json_object_fragment(tmp_buffer, TMP_BUFFER_SIZE)) {
			tmp_buffer[0] = 0;
		}
		restore_masked_json_field(tmp_buffer, TMP_BUFFER_SIZE, "pass", SOPT_EMAIL_OPTS);
		os.sopt_save(SOPT_EMAIL_OPTS, tmp_buffer);
	} else if (keyfound) {
		tmp_buffer[0]=0;
		os.sopt_save(SOPT_EMAIL_OPTS, tmp_buffer);
	}

	keyfound = 0;
	if(findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("push"), true, &keyfound)) {
		if (!normalize_json_object_fragment(tmp_buffer, TMP_BUFFER_SIZE)) {
			tmp_buffer[0] = 0;
		}
		os.sopt_save(SOPT_PUSH_OPTS, tmp_buffer);
	} else if (keyfound) {
		tmp_buffer[0]=0;
		os.sopt_save(SOPT_PUSH_OPTS, tmp_buffer);
	}

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("dname"), true)) {
		strReplaceQuoteBackslash(tmp_buffer);
		os.sopt_save(SOPT_DEVICE_NAME, tmp_buffer);
	}

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("fyta"), true, &keyfound)) {
		DEBUG_PRINTLN(tmp_buffer);
		os.sopt_save(SOPT_FYTA_OPTS, tmp_buffer);
	} else if (keyfound) {
		tmp_buffer[0]=0;
		os.sopt_save(SOPT_FYTA_OPTS, tmp_buffer);
	}

    if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("gardena"), true, &keyfound)) {
	#if defined(ESP32) || defined(OSPI)
		// Merge into the stored object: keys that are present are replaced,
		// missing keys are kept (the app never sends the secret back, it only
		// sends a new one). "reset":1 clears everything. The access token is
		// never persisted (RAM only, see GardenaClient).
		JsonDocument incoming;
		if (!deserializeJson(incoming, tmp_buffer) && incoming.is<JsonObject>()) {
			JsonDocument stored;
			if (incoming["reset"] | 0) {
				stored.to<JsonObject>();
			} else if (deserializeJson(stored, os.sopt_load(SOPT_GARDENA_OPTS)) || !stored.is<JsonObject>()) {
				stored.clear();
				stored.to<JsonObject>();
			}
			static const char *const gardena_keys[] = {"api_key", "client_id", "client_secret", "refresh_token", "location_id", "poll"};
			for (unsigned k = 0; k < sizeof(gardena_keys) / sizeof(gardena_keys[0]); k++) {
				const char *key = gardena_keys[k];
				if (!incoming.containsKey(key)) continue;
				JsonVariantConst v = incoming[key];
				if (strcmp(key, "poll") == 0) {
					unsigned long poll = v.as<unsigned long>();
					if (poll == 0) stored.remove(key); else stored[key] = poll;
				} else {
					const char *str = v | "";
					if (strcmp(key, "client_secret") == 0 && str[0] == 0) continue; // keep the stored secret
					if (str[0] == 0) stored.remove(key); else stored[key] = str;
				}
			}
			stored.remove("access_token");
			stored.remove("locationId");
			size_t n = serializeJson(stored, tmp_buffer, TMP_BUFFER_SIZE);
			if (n < (size_t)MAX_SOPTS_SIZE - 1) {
				os.sopt_save(SOPT_GARDENA_OPTS, tmp_buffer);
				GardenaClient::instance().reloadConfig();
			}
		}
	} else if (keyfound) {
		strcpy(tmp_buffer, "{}");
		os.sopt_save(SOPT_GARDENA_OPTS, tmp_buffer);
		GardenaClient::instance().reloadConfig();
	#endif
	}

	// if not using NTP and manually setting time
	if (!os.iopts[IOPT_USE_NTP] && findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("ttt"), true)) {
#if defined(ARDUINO)
		unsigned long t;
		t = strtoul(tmp_buffer, NULL, 0);
#endif
		// before chaging time, reset all stations to avoid messing up with timing
		reset_all_stations_immediate();
#if defined(ARDUINO)
		setTime(t);
		RTC.set(t);
#endif
	}
	if (err) { DEBUG_PRINTLN(F("/co: returning HTML_DATA_OUTOFBOUND due to err")); handle_return(HTML_DATA_OUTOFBOUND); }

	os.iopts_save();
	os.populate_master();
#if defined(UI_LOCAL_SUPPORTED)
	if (ui_change) ui_local_refresh();
#else
	(void)ui_change;
#endif

#if defined(ESP8266)
	if (tpdv_change) {
		os.setup_pd_voltage();
	}
#endif

	if(time_change) {
		os.status.req_ntpsync = 1;
	}

	if(weather_change) {
		DEBUG_PRINTLN(F("weather change happened"));
		//os.iopts[IOPT_WATER_PERCENTAGE] = 100;  // reset watering percentage to 100%
		wt_restricted = 0; // reset wt_restrcited, wt_rawData and errCode
		wt_rawData[0] = 0;
		wt_errCode = HTTP_RQT_NOT_RECEIVED;
		os.checkwt_lasttime = 0;  // force weather update
	}

	if(sensor_change) {
		os.sensor_resetall();
	}

	handle_return(HTML_SUCCESS);
}

/**
 * Change password
 * Command: /sp?pw=xxx&npw=x&cpw=x
 *
 * pw:	password
 * npw: new password
 * cpw: confirm new password
 */
void server_change_password(OTF_PARAMS_DEF) {
#if defined(DEMO)
	handle_return(HTML_SUCCESS);  // do not allow chnaging password for demo
	return;
#endif

	if(!process_password(OTF_PARAMS)) return;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("npw"), true)) {
		const int pwBufferSize = TMP_BUFFER_SIZE/2;
		char *tbuf2 = tmp_buffer + pwBufferSize;	// use the second half of tmp_buffer
		if (findKeyVal(FKV_SOURCE, tbuf2, pwBufferSize, PSTR("cpw"), true) && strncmp(tmp_buffer, tbuf2, pwBufferSize) == 0) {
			DEBUG_PRINTF("[PW] /sp writing password slot: npw='%.*s' cpw='%.*s'\n", 16, tmp_buffer, 16, tbuf2);
			os.sopt_save(SOPT_PASSWORD, tmp_buffer);
			#if EN18031_COMPLIANCE
			os.genpw_clear(); // user-defined password replaces the generated one
			#endif
			handle_return(HTML_SUCCESS);
		} else {
			handle_return(HTML_MISMATCH);
		}
	}
	handle_return(HTML_DATA_MISSING);
}

void server_json_status_main() {
	bfill.emit_p(PSTR("\"sn\":["));
	unsigned char sid;

	for (sid=0;sid<os.nstations;sid++) {
		bfill.emit_p(PSTR("$D"), (os.station_bits[(sid>>3)]>>(sid&0x07))&1);
		if(sid!=os.nstations-1) bfill.emit_p(PSTR(","));
	}
	bfill.emit_p(PSTR("]"));
#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
	bfill.emit_p(PSTR(",\"zst\":["));
	for (sid=0;sid<os.nstations;sid++) {
		bfill.emit_p(PSTR("$D"), sensor_zigbee_station_status_code(sid));
		if(sid!=os.nstations-1) bfill.emit_p(PSTR(","));
	}
	bfill.emit_p(PSTR("]"));
#endif
	bfill.emit_p(PSTR(",\"nstations\":$D}"), os.nstations);
}

/** Output station status */
void server_json_status(OTF_PARAMS_DEF)
{
	if(!api_begin(OTF_PARAMS)) return;

	bfill.emit_p(PSTR("{"));
	server_json_status_main();
	handle_return(HTML_OK);
}

/**
 * Test station (previously manual operation)
 * Command: /cm?pw=xxx&sid=x&en=x&t=x&ssta=x&qo=x
 *
 * pw: password
 * sid:station index (starting from 0)
 * en: enable (0 or 1)
 * t:  timer (required if en=1)
 * ssta: shift remaining stations
 * qo: queuing option (0: append after others; 1: run now and pause others)
 */
void server_change_manual(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	int sid=-1;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("sid"), true)) {
		sid=atoi(tmp_buffer);
		if (sid<0 || sid>=os.nstations) handle_return(HTML_DATA_OUTOFBOUND);
	} else {
		handle_return(HTML_DATA_MISSING);
	}

	unsigned char en=0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("en"), true)) {
		en=atoi(tmp_buffer);
	} else {
		handle_return(HTML_DATA_MISSING);
	}

	uint16_t timer=0;
	unsigned long curr_time = os.now_tz();
	if (en) { // if turning on a station, must provide timer
		if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("t"), true)) {
			timer=(uint16_t)atol(tmp_buffer);
			if (timer==0 || timer>64800) {
				handle_return(HTML_DATA_OUTOFBOUND);
			}

			unsigned char qo = 0;
			if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("qo"), true)) {
				qo=(unsigned char)atoi(tmp_buffer);
			}
			// schedule manual station
			// skip if the station is a master station
			// (because master cannot be scheduled independently)
			if ((os.status.mas==sid+1) || (os.status.mas2==sid+1))
				handle_return(HTML_NOT_PERMITTED);

			unsigned char bid = sid >> 3;
			unsigned char s = sid & 0x07;
			if (os.attrib_dis[bid] & (1 << s))
				handle_return(HTML_NOT_PERMITTED);

			RuntimeQueueStruct *q = NULL;
			unsigned char sqi = pd.station_qid[sid];
			// check if the station already has a schedule
			if (sqi!=0xFF) { // if so, do nothing

			} else {  // otherwise create a new queue element
				q = pd.enqueue();
			}
			// if the queue is not full (and the station doesn't already have a schedule
			if (q) {
				q->st = 0;
				q->dur = timer;
				q->sid = sid;
				q->pid = 99;  // testing stations are assigned program index 99
				schedule_all_stations(curr_time, qo);
			} else {
				handle_return(HTML_NOT_PERMITTED);
			}
		} else {
			handle_return(HTML_DATA_MISSING);
		}
	} else {	// turn off station
		unsigned char ssta = 0;
		if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("ssta"), true)) {
			ssta = atoi(tmp_buffer);
		}
		// mark station for removal
		if(pd.station_qid[sid]==255) {
			// Station is already stopped (not in queue) - desired state achieved, return success
			handle_return(HTML_SUCCESS);
		} else {
			RuntimeQueueStruct *q = pd.queue + pd.station_qid[sid];
			q->deque_time = curr_time;
			turn_off_station(sid, curr_time, ssta);
		}
	}
	handle_return(HTML_SUCCESS);
}


#if defined(ESP8266) || defined(ESP32)
int file_fgets(File file, char* buf, int maxsize) {
	int index=0;
	while(index<maxsize) {
		int c = file.read();
		if(c<0||c=='\n') break;
		if(c=='\r') continue; // skip \r
		*buf++ = (char)c;
		index++;
	}
	return index;
}
#endif

/**
 * Get log data
 * Command: /jl?start=x&end=x&hist=x&type=x
 *
 * hist:  history (past n days)
 *        when hist is speceified, the start
 *        and end parameters below will be ignored
 * start: start time (epoch time)
 * end:   end time (epoch time)
 * type:  type of log records (optional)
 *        rs, rd, wl
 *        if unspecified, output all records
 */
void server_json_log(OTF_PARAMS_DEF) {

	if(!process_password(OTF_PARAMS)) return;

	unsigned int start, end;

	// past n day history
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("hist"), true)) {
		int hist = atoi(tmp_buffer);
		if (hist< 0 || hist > 365) handle_return(HTML_DATA_OUTOFBOUND);
		end = os.now_tz() / 86400L;
		start = (end > (unsigned int)hist) ? end - hist : 0;  // clock not set yet: no unsigned wrap-around
	}
	else
	{
		if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("start"), true)) handle_return(HTML_DATA_MISSING);

		start = strtoul(tmp_buffer, NULL, 0) / 86400L;

		if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("end"), true)) handle_return(HTML_DATA_MISSING);

		end = strtoul(tmp_buffer, NULL, 0) / 86400L;

		// start must be prior to end, and can't retrieve more than 365 days of data
		if ((start>end) || (end-start)>365)  handle_return(HTML_DATA_OUTOFBOUND);
	}

	// extract the type parameter
	char type[4] = {0};
	bool type_specified = false;
	if (findKeyVal(FKV_SOURCE, type, 4, PSTR("type"), true))
		type_specified = true;

	// as the log data can be large, we will use ESP8266's sendContent function to
	// send multiple packets of data, instead of the standard way of using send().
	rewind_ether_buffer();
	print_header(OTF_PARAMS);

	bfill.emit_p(PSTR("["));

	bool comma = 0;
	for(unsigned int i=start;i<=end;i++) {
		snprintf(tmp_buffer, TMP_BUFFER_SIZE_L , "%d", i);
		make_logfile_name(tmp_buffer);

#if defined(ESP8266) || defined(ESP32)
		File file = LittleFS.open(tmp_buffer, "r");
		if(!file) continue;
#elif defined(ARDUINO)
		if (!sd.exists(tmp_buffer)) continue;
		SdFile file;
		file.open(tmp_buffer, O_READ);
#else // prepare to open log file for Linux
		FILE *file = fopen(get_filename_fullpath(tmp_buffer), "rb");
		if(!file) continue;
#endif // prepare to open log file
		int result;
		while(true) {
		#if defined(ESP8266) || defined(ESP32)
			// do not use file.read_byte or read_byteUntil because it's very slow
			result = file_fgets(file, tmp_buffer, TMP_BUFFER_SIZE);
			if (result <= 0) {
				file.close();
				break;
			}
			tmp_buffer[result]=0;
		#elif defined(ARDUINO)
			result = file.fgets(tmp_buffer, TMP_BUFFER_SIZE);
			if (result <= 0) {
				file.close();
				break;
			}
		#else
			if(fgets(tmp_buffer, TMP_BUFFER_SIZE, file)) {
				result = strlen(tmp_buffer);
			} else {
				result = 0;
			}
			if (result <= 0) {
				fclose(file);
				break;
			}
		#endif
			// check record type
			// records are all in the form of [x,"xx",...]
			// where x is program index (>0) if this is a station record
			// and "xx" is the type name if this is a special record (e.g. wl, fl, rs)

			// search string until we find the first comma
			char *ptype = tmp_buffer;
			tmp_buffer[TMP_BUFFER_SIZE-1]=0; // make sure the search will end
			while(*ptype && *ptype != ',') ptype++;
			if(*ptype != ',') continue; // didn't find comma, move on
			ptype++;  // move past comma

			const bool has_quoted_type = (*ptype == '"');
			const char *type_value = ptype;
			if (has_quoted_type) {
				type_value++;
				char *type_end = const_cast<char*>(type_value);
				while(*type_end && *type_end != '"') type_end++;
				if (!*type_end) continue;
				if (type_specified) {
					if (type_end - type_value < 2 || strncmp(type, type_value, 2))
						continue;
				} else if (type_end - type_value >= 2 && (!strncmp("wl", type_value, 2) || !strncmp("fl", type_value, 2))) {
					continue;
				}
			} else if (type_specified) {
				continue;
			}
			// if this is the first record, do not print comma
			if (comma)	bfill.emit_p(PSTR(","));
			else {comma=1;}
			bfill.emit_p(PSTR("$S"), tmp_buffer);
			// if the available ether buffer size is getting small
			// push out a packet
			if (available_ether_buffer() <= 0) {
				send_packet(OTF_PARAMS);
			}
		}
	}

	bfill.emit_p(PSTR("]"));
	handle_return(HTML_OK);
}
/**
 * Delete log
 * Command: /dl?pw=xxx&day=xxx
 *          /dl?pw=xxx&day=all
 *
 * pw: password
 * day:day (epoch time / 86400)
 * if day=all: delete all log files)
 */
void server_delete_log(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("day"), true))
		handle_return(HTML_DATA_MISSING);

	// Accept only "all" or a day number: make_logfile_name() builds the file
	// name inside tmp_buffer and an overlong value overran it (device reset).
	if (strcmp(tmp_buffer, "all") != 0) {
		size_t len = strlen(tmp_buffer);
		if (len == 0 || len > 8) handle_return(HTML_DATA_OUTOFBOUND);
		for (size_t i = 0; i < len; i++) {
			if (tmp_buffer[i] < '0' || tmp_buffer[i] > '9') handle_return(HTML_DATA_OUTOFBOUND);
		}
	}

	delete_log(tmp_buffer);

	handle_return(HTML_SUCCESS);
}

/**
 * Command: "/pq?pw=x&dur=x&repl=x"
 * dur: duration (in units of seconds)
 * repl: replace (in units of seconds) (New UI allows for replace, extend, and pause using this)
 */
void server_pause_queue(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	ulong duration = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("repl"), true)) {
		duration = strtoul(tmp_buffer, NULL, 0);
		pd.resume_stations();
		os.status.pause_state = 0;
		if(duration != 0){
			os.pause_timer = duration;
			pd.set_pause();
			os.status.pause_state = 1;
		}

		handle_return(HTML_SUCCESS);
	}

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("dur"), true)) {
		duration = strtoul(tmp_buffer, NULL, 0);
	}

	pd.toggle_pause(duration);

	handle_return(HTML_SUCCESS);
}

// ===========================================================================
// Upstream "Expanded Sensor" API (official firmware 2.2.1(5)):
//   /jsn /csn /dsn /jsd /jsl /dsl /jpa  (+ "snadj" in /cp, /jp; "usa" in /mp)
// Thin HTTP glue over the OpenSprinklerShop sensor subsystem; the mapping
// lives in sensor_compat.cpp. Documented in docs/docs/pro-api-endpoints.md.
// ===========================================================================

static unsigned char compat_result_to_html(CompatResult r) {
	switch (r) {
		case COMPAT_OK:             return HTML_SUCCESS;
		case COMPAT_ERR_MISSING:    return HTML_DATA_MISSING;
		case COMPAT_ERR_FORMAT:     return HTML_DATA_FORMATERROR;
		case COMPAT_ERR_NOSPACE:    return HTML_NOT_ENOUGH_SPACE;
		case COMPAT_ERR_OUTOFBOUND:
		default:                    return HTML_DATA_OUTOFBOUND;
	}
}

static bool compat_parse_i32(const char *buf, int32_t &v) {
	char *end;
	long l = strtol(buf, &end, 10);
	if (end == buf || *end != '\0') return false;
	v = (int32_t)l;
	return true;
}

static bool compat_parse_u32(const char *buf, uint32_t &v) {
	char *end;
	if (buf[0] == '-') return false;
	unsigned long l = strtoul(buf, &end, 10);
	if (end == buf || *end != '\0') return false;
	v = (uint32_t)l;
	return true;
}

static bool compat_parse_double(const char *buf, double &v) {
	char *end;
	v = strtod(buf, &end);
	if (end == buf || *end != '\0') return false;
	return isfinite(v);
}

// "x0,y0,x1,y1,..." with nondecreasing x; y >= 0 when require_nonneg_y
static bool compat_parse_points(char *buf, SensorPoint_t *points, uint8_t &n, bool require_nonneg_y) {
	char *ptr = buf;
	char *end;
	n = 0;
	float last_x = -1e38f;
	while (*ptr != '\0') {
		if (n >= SENSOR_MAX_POINTS) return false;
		float x = strtof(ptr, &end);
		if (end == ptr || *end != ',') return false;
		ptr = end + 1;
		float y = strtof(ptr, &end);
		if (end == ptr || (*end != ',' && *end != '\0')) return false;
		if (!isfinite(x) || !isfinite(y) || x < last_x) return false;
		if (require_nonneg_y && y < 0) return false;
		points[n].x = x;
		points[n].y = y;
		n++;
		last_x = x;
		ptr = (*end == ',') ? end + 1 : end;
	}
	return true;
}

// "flag,uuid,x0,y0,x1,y1,..."
static bool compat_parse_snadj(char *buf, uint8_t &flag, uint16_t &uuid, SensorPoint_t *points, uint8_t &n) {
	char *ptr = buf;
	char *end;
	n = 0;
	uuid = 0;
	unsigned long v = strtoul(ptr, &end, 10);
	if (end == ptr || (*end != ',' && *end != '\0') || v > 0xFF) return false;
	flag = (uint8_t)v;
	if (*end != ',') return true;
	ptr = end + 1;
	v = strtoul(ptr, &end, 10);
	if (end == ptr || (*end != ',' && *end != '\0') || v > 0xFFFF) return false;
	uuid = (uint16_t)v;
	if (*end != ',') return true;
	return compat_parse_points(end + 1, points, n, true);
}

struct CompatFlushCtx {
	const OTF::Request *req;
	OTF::Response *res;
};

static void compat_flush_cb(void *ctx) {
	CompatFlushCtx *c = (CompatFlushCtx*)ctx;
	if (available_ether_buffer() < 700) send_packet(*c->req, *c->res);
}

/** jsn: body of the sensor list ("sn":[...],"count":N}) */
void server_json_sensors_main(OTF_PARAMS_DEF) {
	bfill.emit_p(PSTR("\"sn\":["));
	ulong now = os.now_tz();
	uint count = 0;
	for (auto it = sensors_iterate_begin(); ; ) {
		SensorBase *s = sensors_iterate_next(it);
		if (!s) break;
		if (available_ether_buffer() < 700) send_packet(OTF_PARAMS);
		if (count) bfill.emit_p(PSTR(","));
		compat_emit_sensor_json(bfill, s, now);
		count++;
	}
	bfill.emit_p(PSTR("],\"count\":$D}"), count);
}

/**
 * jsn
 * Get Expanded Sensors (upstream 2.2.1(5))
 */
void server_json_sensors(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;
	bfill.emit_p(PSTR("{"));
	server_json_sensors_main(OTF_PARAMS);
	handle_return(HTML_OK);
}

/**
 * csn
 * Add or change an Expanded Sensor (upstream 2.2.1(5))
 * /csn?pw=xxx&[uuid=xxx|sid=xxx]&type=xxx&name=&min=&max=&interval=&unit=&flag=
 *   Aggregate: children=uuid,scale,offset;...  action=
 *   ADS1115:   pin= scale= offset= subtype= points=x0,y0,...
 *   Weather:   action=      SystemInternal: metric=      OnboardDigital: input=
 *   Native(5): ntype=<OpenSprinklerShop sensor type>
 */
void server_change_sensor(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	CompatCsnParams p;
	memset(&p, 0, sizeof(p));
	int32_t iv;
	uint32_t uv;
	double dv;

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("uuid"), true)) {
		if (!compat_parse_i32(tmp_buffer, iv)) handle_return(HTML_DATA_FORMATERROR);
		if (iv == -1) p.is_new = true;
		else {
			if (iv < 1 || iv > 0xFFFF) handle_return(HTML_DATA_OUTOFBOUND);
			if (!sensor_by_nr((uint)iv)) handle_return(HTML_DATA_OUTOFBOUND);
			p.nr = (uint)iv;
		}
	} else if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("sid"), true)) {
		if (!compat_parse_i32(tmp_buffer, iv)) handle_return(HTML_DATA_FORMATERROR);
		if (iv == -1) p.is_new = true;
		else {
			SensorBase *s = (iv >= 0) ? compat_sensor_by_sid((uint)iv) : nullptr;
			if (!s) handle_return(HTML_DATA_OUTOFBOUND);
			p.nr = s->nr;
		}
	} else {
		handle_return(HTML_DATA_MISSING);
	}

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("type"), true)) handle_return(HTML_DATA_MISSING);
	if (!compat_parse_u32(tmp_buffer, uv)) handle_return(HTML_DATA_FORMATERROR);
	if (uv >= (uint32_t)CompatSensorType::MAX_VALUE) handle_return(HTML_DATA_OUTOFBOUND);
	p.type = (CompatSensorType)uv;

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("name"), true)) {
		strReplaceQuoteBackslash(tmp_buffer);
		strncpy(p.name, tmp_buffer, COMPAT_NAME_LEN - 1);
		p.name[COMPAT_NAME_LEN - 1] = 0;
		p.has_name = true;
	}
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("min"), true)) {
		if (!compat_parse_double(tmp_buffer, dv)) handle_return(HTML_DATA_FORMATERROR);
		p.min = dv; p.has_min = true;
	}
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("max"), true)) {
		if (!compat_parse_double(tmp_buffer, dv)) handle_return(HTML_DATA_FORMATERROR);
		p.max = dv; p.has_max = true;
	}
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("interval"), true)) {
		if (!compat_parse_u32(tmp_buffer, uv)) handle_return(HTML_DATA_FORMATERROR);
		if (uv < 1) handle_return(HTML_DATA_OUTOFBOUND);
		p.interval = uv; p.has_interval = true;
	}
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("unit"), true)) {
		if (!compat_parse_u32(tmp_buffer, uv)) handle_return(HTML_DATA_FORMATERROR);
		if (uv >= (uint32_t)CompatUnit::MAX_VALUE) handle_return(HTML_DATA_OUTOFBOUND);
		p.unit = (CompatUnit)uv; p.has_unit = true;
	}
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("flag"), true)) {
		if (!compat_parse_u32(tmp_buffer, uv)) handle_return(HTML_DATA_FORMATERROR);
		p.flag = (uint8_t)uv; p.has_flag = true;
	}

	// Aggregate
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("children"), true)) {
		const char *ptr = tmp_buffer;
		uint8_t i = 0;
		while (*ptr != '\0') {
			if (i >= COMPAT_CHILDREN) handle_return(HTML_DATA_FORMATERROR);
			int d; float d1, d2;
			if (sscanf(ptr, "%d,%f,%f", &d, &d1, &d2) != 3) handle_return(HTML_DATA_FORMATERROR);
			p.child_uuid[i] = (d >= 1 && d <= 0xFFFF) ? (uint16_t)d : COMPAT_UUID_NONE;
			p.child_scale[i] = d1;
			p.child_offset[i] = d2;
			i++;
			while (*ptr != '\0' && *(ptr++) != ';') {}
		}
		p.nchildren = i; p.has_children = true;
	}
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("action"), true)) {
		if (!compat_parse_u32(tmp_buffer, uv)) handle_return(HTML_DATA_FORMATERROR);
		if (uv > 0xFF) handle_return(HTML_DATA_OUTOFBOUND);
		p.action = (uint8_t)uv; p.has_action = true;
	}

	// ADS1115
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("pin"), true)) {
		if (!compat_parse_u32(tmp_buffer, uv)) handle_return(HTML_DATA_FORMATERROR);
		if (uv < 1 || uv > 16) handle_return(HTML_DATA_OUTOFBOUND);
		p.pin = (uint8_t)uv; p.has_pin = true;
	}
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("scale"), true)) {
		if (!compat_parse_double(tmp_buffer, dv)) handle_return(HTML_DATA_FORMATERROR);
		p.scale = dv; p.has_scale = true;
	}
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("offset"), true)) {
		if (!compat_parse_double(tmp_buffer, dv)) handle_return(HTML_DATA_FORMATERROR);
		p.offset = dv; p.has_offset = true;
	}
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("subtype"), true)) {
		if (!compat_parse_u32(tmp_buffer, uv)) handle_return(HTML_DATA_FORMATERROR);
		if (uv >= (uint32_t)CompatAds1115Subtype::MAX_VALUE) handle_return(HTML_DATA_OUTOFBOUND);
		p.subtype = (uint8_t)uv; p.has_subtype = true;
	}
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("points"), true)) {
		if (!compat_parse_points(tmp_buffer, p.points, p.npoints, false)) handle_return(HTML_DATA_FORMATERROR);
		p.has_points = true;
	}

	// SystemInternal / OnboardDigital / Native
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("metric"), true)) {
		if (!compat_parse_u32(tmp_buffer, uv)) handle_return(HTML_DATA_FORMATERROR);
		if (uv >= (uint32_t)CompatSystemMetric::MAX_VALUE) handle_return(HTML_DATA_OUTOFBOUND);
		p.metric = (uint8_t)uv; p.has_metric = true;
	}
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("input"), true)) {
		if (!compat_parse_u32(tmp_buffer, uv)) handle_return(HTML_DATA_FORMATERROR);
		if (uv >= (uint32_t)CompatOnboardInput::MAX_VALUE) handle_return(HTML_DATA_OUTOFBOUND);
		p.input = (uint8_t)uv; p.has_input = true;
	}
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("ntype"), true)) {
		if (!compat_parse_u32(tmp_buffer, uv)) handle_return(HTML_DATA_FORMATERROR);
		if (uv < 1 || uv > 0xFFFF) handle_return(HTML_DATA_OUTOFBOUND);
		p.ntype = uv; p.has_ntype = true;
	}

	uint nr = 0;
	CompatResult r = compat_change_sensor(p, &nr);
	handle_return(compat_result_to_html(r));
}

/**
 * dsn
 * Delete an Expanded Sensor: /dsn?pw=xxx&[uuid=xxx|sid=xxx]  (-1 = all)
 */
void server_delete_sensor(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;
	int32_t iv;
	uint nr = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("uuid"), true)) {
		if (!compat_parse_i32(tmp_buffer, iv)) handle_return(HTML_DATA_FORMATERROR);
		if (iv != -1) {
			if (iv < 1 || iv > 0xFFFF) handle_return(HTML_DATA_OUTOFBOUND);
			nr = (uint)iv;
		}
	} else if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("sid"), true)) {
		if (!compat_parse_i32(tmp_buffer, iv)) handle_return(HTML_DATA_FORMATERROR);
		if (iv != -1) {
			SensorBase *s = (iv >= 0) ? compat_sensor_by_sid((uint)iv) : nullptr;
			if (!s) handle_return(HTML_DATA_OUTOFBOUND);
			nr = s->nr;
		}
	} else {
		handle_return(HTML_DATA_MISSING);
	}
	CompatResult r = compat_delete_sensor(nr);   // handle_return() evaluates its argument twice
	handle_return(compat_result_to_html(r));
}

/**
 * jsd
 * Get Expanded Sensor descriptions (types, units, enums, common args, flags)
 */
void server_json_sensor_desc(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;
	bfill.emit_p(PSTR("{"));
	CompatFlushCtx ctx = { &req, &res };
	compat_emit_sensor_desc_json(bfill, compat_flush_cb, &ctx);
	handle_return(HTML_OK);
}

/**
 * jpa
 * Per-program weather (wa), sensor (sa) and total (ta) adjustment factors.
 */
void server_json_program_adj(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;
	bfill.emit_p(PSTR("{\"jpa\":["));
	ProgramStruct prog;
	char nb[3][24];
	for (unsigned char pid = 0; pid < pd.nprograms; pid++) {
		pd.read(pid, &prog);
		double wa = prog.use_weather ? os.iopts[IOPT_WATER_PERCENTAGE] / 100.0 : 1.0;
		double sa = calc_sensor_watering(pid);
		snprintf(nb[0], sizeof(nb[0]), "%g", wa);
		snprintf(nb[1], sizeof(nb[1]), "%g", sa);
		snprintf(nb[2], sizeof(nb[2]), "%g", wa * sa);
		if (pid) bfill.emit_p(PSTR(","));
		bfill.emit_p(PSTR("{\"wa\":$S,\"sa\":$S,\"ta\":$S}"), nb[0], nb[1], nb[2]);
		if (available_ether_buffer() < 128) send_packet(OTF_PARAMS);
	}
	// RuntimeQueueStruct::dur is 16 bit: effective station runtime cap
	bfill.emit_p(PSTR("],\"maxrt\":$L}"), (ulong)65535);
	handle_return(HTML_OK);
}

// first log index whose timestamp is >= t (log is chronological)
static ulong compat_log_lower_bound(ulong total, ulong t) {
	ulong lo = 0, hi = total;
	SensorLog_t rec;
	while (lo < hi) {
		ulong mid = lo + (hi - lo) / 2;
		sensorlog_load(LOG_STD, mid, &rec);
		if (rec.time < t) lo = mid + 1; else hi = mid;
	}
	return lo;
}

// first log index whose timestamp is > t
static ulong compat_log_upper_bound(ulong total, ulong t) {
	ulong lo = 0, hi = total;
	SensorLog_t rec;
	while (lo < hi) {
		ulong mid = lo + (hi - lo) / 2;
		sensorlog_load(LOG_STD, mid, &rec);
		if (rec.time <= t) lo = mid + 1; else hi = mid;
	}
	return lo;
}

/**
 * jsl
 * Get Expanded Sensor log (upstream 2.2.1(5))
 * /jsl?pw=xxx&[uuid=xxx|sid=xxx]&count=xxx&before=xxx&after=xxx&cursor=xxx&fmt=json|csv|binary&page=1
 * Records: json [[uuid,ts,value],...]; csv uuid,timestamp,value; binary
 * packed {uint32 ts, float value, uint16 uuid}. Reads the standard sensor log
 * (LOG_STD); cursor/count address physical record slots of that log.
 */
void server_json_sensor_log(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	int32_t iv;
	uint32_t uv;
	ulong total_slots = sensorlog_size(LOG_STD);

	bool page_mode = false;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("page"), true)) {
		if (strcmp(tmp_buffer, "1") == 0) page_mode = true;
		else if (strcmp(tmp_buffer, "0") != 0) handle_return(HTML_DATA_FORMATERROR);
	}

	ulong max_count = 100;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("count"), true)) {
		if (strcmp(tmp_buffer, "max") == 0 || strcmp(tmp_buffer, "all") == 0) {
			max_count = total_slots;
		} else {
			if (!compat_parse_u32(tmp_buffer, uv)) handle_return(HTML_DATA_FORMATERROR);
			if (uv == 0) handle_return(HTML_DATA_OUTOFBOUND);
			max_count = uv;
		}
	}
	if (max_count > total_slots) max_count = total_slots;

	ulong cursor = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("cursor"), true)) {
		if (!compat_parse_u32(tmp_buffer, uv)) handle_return(HTML_DATA_FORMATERROR);
		if (uv > total_slots) handle_return(HTML_DATA_OUTOFBOUND);
		cursor = uv;
	}

	ulong before = 0xFFFFFFFFUL;
	bool has_before = false;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("before"), true)) {
		if (!compat_parse_u32(tmp_buffer, uv)) handle_return(HTML_DATA_FORMATERROR);
		if (uv == 0) handle_return(HTML_DATA_OUTOFBOUND);
		before = uv; has_before = true;
	}
	ulong after = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("after"), true)) {
		if (!compat_parse_u32(tmp_buffer, uv)) handle_return(HTML_DATA_FORMATERROR);
		if ((ulong)uv >= before) handle_return(HTML_DATA_OUTOFBOUND);
		after = uv;
	}

	int32_t target_uuid = -1;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("uuid"), true)) {
		if (!compat_parse_i32(tmp_buffer, iv)) handle_return(HTML_DATA_FORMATERROR);
		if (iv != -1 && (iv < 1 || iv > 0xFFFF)) handle_return(HTML_DATA_OUTOFBOUND);
		target_uuid = iv;
	} else if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("sid"), true)) {
		if (!compat_parse_i32(tmp_buffer, iv)) handle_return(HTML_DATA_FORMATERROR);
		if (iv != -1) {
			SensorBase *s = (iv >= 0) ? compat_sensor_by_sid((uint)iv) : nullptr;
			if (!s) handle_return(HTML_DATA_OUTOFBOUND);
			target_uuid = (int32_t)s->nr;
		}
	}

	enum { FMT_JSON, FMT_CSV, FMT_BINARY } logfmt = FMT_JSON;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("fmt"), true)) {
		if      (strcmp(tmp_buffer, "csv") == 0)    logfmt = FMT_CSV;
		else if (strcmp(tmp_buffer, "binary") == 0) logfmt = FMT_BINARY;
		else if (strcmp(tmp_buffer, "json") != 0)   handle_return(HTML_DATA_FORMATERROR);
	}

	// time window in physical slots
	ulong window_start = 0;
	ulong window_end = total_slots;
	if (after && total_slots) window_start = compat_log_lower_bound(total_slots, after);
	if (has_before && total_slots) window_end = compat_log_upper_bound(total_slots, before);
	if (window_start > window_end) window_start = window_end;

	ulong scan = cursor;
	if (scan < window_start) scan = window_start;
	if (scan > window_end) scan = window_end;
	ulong page_end = window_end;
	if (page_mode) {
		ulong remaining = window_end - scan;
		page_end = scan + (max_count < remaining ? max_count : remaining);
	}

	rewind_ether_buffer();
	res.writeStatus(200, F("OK"));
	res.writeHeader(F("Content-Type"), logfmt == FMT_BINARY ? F("application/octet-stream") :
	                                   logfmt == FMT_CSV ? F("text/csv") : F("application/json"));
	print_cors_header(OTF_PARAMS);
	res.writeHeader(F("Cache-Control"), F("max-age=0, no-cache, no-store, must-revalidate"));
	res.writeHeader(F("Connection"), F("close"));
	if (page_mode) {
		res.writeHeader(F("X-OS-Next-Cursor"), (int)page_end);
		res.writeHeader(F("X-OS-Total-Slots"), (int)total_slots);
		res.writeHeader(F("X-OS-Window-Start"), (int)window_start);
		res.writeHeader(F("X-OS-Window-End"), (int)window_end);
		res.writeHeader(F("X-OS-Page-Done"), page_end >= window_end ? 1 : 0);
		res.writeHeader(F("Access-Control-Expose-Headers"),
			F("X-OS-Next-Cursor, X-OS-Total-Slots, X-OS-Window-Start, X-OS-Window-End, X-OS-Page-Done"));
	}
	if (logfmt == FMT_CSV)
		res.writeHeader(F("Content-Disposition"), F("attachment; filename=\"sensor_log.csv\""));

	if (logfmt == FMT_JSON) bfill.emit_p(PSTR("["));
	if (logfmt == FMT_CSV)  bfill.emit_p(PSTR("uuid,timestamp,value\n"));

#if defined(ESP8266)
	const int block = 32;
#else
	const int block = 128;
#endif
#if defined(ESP32) && defined(BOARD_HAS_PSRAM)
	SensorLog_t *buf = (SensorLog_t*)heap_caps_malloc(sizeof(SensorLog_t) * block, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
	SensorLog_t *buf = (SensorLog_t*)malloc(sizeof(SensorLog_t) * block);
#endif
	if (!buf) handle_return(HTML_DATA_OUTOFBOUND);

	SensorBase *sensor = NULL;
	ulong idx = scan;
	ulong count = 0;
	bool done = false;
	while (!done && idx < page_end) {
		int want = (page_end - idx) < (ulong)block ? (int)(page_end - idx) : block;
		int n = sensorlog_load2(LOG_STD, idx, want, buf);
		if (n <= 0) break;
#if defined(USE_OTF) && defined(ARDUINO)
		delay(1);
#endif
		for (int i = 0; i < n; i++) {
			idx++;
			SensorLog_t &rec = buf[i];
			if (rec.nr == 0 || rec.time == 0) continue;            // deleted / empty slot
			if (target_uuid > -1 && rec.nr != (uint)target_uuid) continue;
			if (rec.time < after || rec.time > before) continue;
			if (!sensor || sensor->nr != rec.nr) sensor = sensor_by_nr(rec.nr);
			if (sensor && sensor->log_barrier && rec.time < sensor->log_barrier) continue;

			switch (logfmt) {
				case FMT_JSON: {
					char vb[24];
					snprintf(vb, sizeof(vb), "%g", rec.data);
					bfill.emit_p(count ? PSTR(",[$D,$L,$S]") : PSTR("[$D,$L,$S]"), rec.nr, rec.time, vb);
					break;
				}
				case FMT_CSV: {
					char vb[24];
					snprintf(vb, sizeof(vb), "%g", rec.data);
					bfill.emit_p(PSTR("$D,$L,$S\n"), rec.nr, rec.time, vb);
					break;
				}
				case FMT_BINARY: {
					struct __attribute__((packed)) { uint32_t ts; float value; uint16_t uuid; } r;
					r.ts = (uint32_t)rec.time;
					r.value = (float)rec.data;
					r.uuid = (uint16_t)rec.nr;
					bfill.append((const char*)&r, sizeof(r));
					break;
				}
			}
			count++;
			if (available_ether_buffer() < 64) send_packet(OTF_PARAMS);
			if (!page_mode && count >= max_count) { done = true; break; }
		}
	}
	free(buf);

	if (logfmt == FMT_JSON) bfill.emit_p(PSTR("]"));
	handle_return(HTML_OK);
}

/**
 * dsl
 * Delete Expanded Sensor log records: /dsl?pw=xxx&uuid=xxx[&page=1&cursor=&count=]
 * uuid=-1 clears the whole sensor log. The per-sensor delete is done in one
 * pass (our log clear is block based), so a paginated request completes
 * immediately (done=1).
 */
void server_delete_sensor_log(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;
	int32_t uuid;
	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("uuid"), true)) handle_return(HTML_DATA_MISSING);
	if (!compat_parse_i32(tmp_buffer, uuid)) handle_return(HTML_DATA_FORMATERROR);
	if (uuid != -1 && (uuid < 1 || uuid > 0xFFFF)) handle_return(HTML_DATA_OUTOFBOUND);

	bool page_mode = false;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("page"), true)) {
		if (strcmp(tmp_buffer, "1") == 0) page_mode = true;
		else if (strcmp(tmp_buffer, "0") != 0) handle_return(HTML_DATA_FORMATERROR);
	}

	if (uuid == -1) {
		if (page_mode) handle_return(HTML_DATA_FORMATERROR);
		sensorlog_clear_all();
		handle_return(HTML_SUCCESS);
	}

	ulong total = sensorlog_size(LOG_STD);
	ulong deleted = sensorlog_clear_sensor((uint)uuid, LOG_STD, false, 0, false, 0, 0, 0);
	sensorlog_clear_sensor((uint)uuid, LOG_WEEK, false, 0, false, 0, 0, 0);
	sensorlog_clear_sensor((uint)uuid, LOG_MONTH, false, 0, false, 0, 0, 0);

	if (!page_mode) handle_return(HTML_SUCCESS);

	rewind_ether_buffer();
	print_header(OTF_PARAMS);
	bfill.emit_p(PSTR("{\"result\":1,\"next\":$L,\"total\":$L,\"deleted\":$L,\"done\":1}"), total, total, deleted);
	handle_return(HTML_OK);
}


/** Output all JSON data, including jc, jp, jo, js, jn */
void server_json_all(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS,true)) return;
	rewind_ether_buffer();
	print_header(OTF_PARAMS);
	bfill.emit_p(PSTR("{\"settings\":{"));
	server_json_controller_main(OTF_PARAMS);
	send_packet(OTF_PARAMS);
	bfill.emit_p(PSTR(",\"programs\":{"));
	server_json_programs_main(OTF_PARAMS);
	send_packet(OTF_PARAMS);
	bfill.emit_p(PSTR(",\"options\":{"));
	server_json_options_main();
	send_packet(OTF_PARAMS);
	bfill.emit_p(PSTR(",\"status\":{"));
	server_json_status_main();
	send_packet(OTF_PARAMS);
	bfill.emit_p(PSTR(",\"stations\":{"));
	server_json_stations_main(OTF_PARAMS);
	send_packet(OTF_PARAMS);
	bfill.emit_p(PSTR(",\"sensors\":{"));
	server_json_sensors_main(OTF_PARAMS);
	bfill.emit_p(PSTR("}"));
	handle_return(HTML_OK);
}

#if defined(ARDUINO)

#if defined(OS_AVR)
static int freeHeap () {
	extern int __heap_start, *__brkval;
	int v;
	return (int) &v - (__brkval == 0 ? (int) &__heap_start : (int) __brkval);
}
#endif
#else
#include <sys/sysinfo.h>
static unsigned long freeHeap() {
	//return sysconf(_SC_AVPHYS_PAGES) * sysconf(_SC_PAGESIZE);
	struct sysinfo info;
	if (sysinfo(&info) == 0) {
		return info.freeram;
	} else {
		return 0;
	}
}
#endif

#if defined(ESP8266) || defined(ESP32)
/** /db: CH390 driver counters (same field names as upstream 2.2.1(7)), without
 *  surrounding commas. Emits only "ch_diag_valid":0 if the driver has no data. */
static void emit_ch390_diag() {
	CH390Diagnostics d = {};
	const bool valid = eth_ch390_diagnostics(d);
	bfill.emit_p(PSTR("\"ch_diag_valid\":$D"), valid ? 1 : 0);
	if (!valid) return;
	bfill.emit_p(PSTR(",\"ch_bad_ready\":$L,\"ch_bad_header\":$L,\"ch_rx_errors\":$L,"
		"\"ch_rx_resets\":$L,\"ch_tx_timeouts\":$L,\"ch_health_failures\":$L,"
		"\"ch_recoveries\":$L,\"ch_recovery_failures\":$L,\"ch_fault\":$D,"
		"\"ch_fault_ms\":$L,\"ch_pending\":$D"),
		(unsigned long)d.bad_ready, (unsigned long)d.bad_header, (unsigned long)d.rx_errors,
		(unsigned long)d.rx_resets, (unsigned long)d.tx_timeouts, (unsigned long)d.health_failures,
		(unsigned long)d.recoveries, (unsigned long)d.recovery_failures, (int)d.last_fault,
		(unsigned long)d.last_fault_ms, d.pending ? 1 : 0);
	bfill.emit_p(PSTR(",\"ch_rx_deferred\":$L,\"ch_empty_ready\":$L,\"ch_rx_incomplete\":$L"),
		(unsigned long)d.rx_deferred, (unsigned long)d.empty_ready, (unsigned long)d.rx_incomplete);
}
#endif

void server_json_debug(OTF_PARAMS_DEF) {
	// Build, heap and network details are only for the owner (finding 9).
	if(!process_password(OTF_PARAMS)) return;
	rewind_ether_buffer();
	print_header(OTF_PARAMS);
#if defined(LOOP_PROF)
	// lp=1: main-loop section profile, lp=2: return it and reset the counters, lp=3: filesystem benchmark
	if(findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("lp"), true)) {
		int lp = atoi(tmp_buffer);
		const size_t lp_len = 8192;
		char *lp_buf = (char*)heap_caps_malloc(lp_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
		if(!lp_buf) lp_buf = (char*)malloc(lp_len);
		if(!lp_buf) { bfill.emit_p(PSTR("{\"result\":0}")); handle_return(HTML_OK); }
		size_t lp_n = (lp == 3) ? loop_prof_fsbench(lp_buf, lp_len) : loop_prof_json(lp_buf, lp_len);
		if(lp == 2) loop_prof_reset();
		// larger than ether_buffer on ESP32 (4 KB): write the body directly
		if(g_mcp_capture_active) {
			MCP_BUF_APPEND(g_mcp_capture_buf, lp_buf, (int)lp_n);
			free(lp_buf);
			rewind_ether_buffer();
			return;
		}
		res.writeBodyData(lp_buf, lp_n);
		free(lp_buf);
		return;
	}
#endif
	bfill.emit_p(PSTR("{\"date\":\"$S\",\"time\":\"$S\",\"heap\":$L,\"debug_build\":$D"), __DATE__, __TIME__,
#if defined(ESP8266) || defined(ESP32)
	(unsigned long)ESP.getFreeHeap(),
#if defined(ENABLE_DEBUG)
	1);
#else
	0);
#endif

	#if defined(ESP8266)
	FSInfo fs_info;
	LittleFS.info(fs_info);
	bfill.emit_p(PSTR(",\"flash\":$D,\"used\":$D,\"devip\":\"$S\","), fs_info.totalBytes, fs_info.usedBytes, (useEth?eth.localIP():WiFi.localIP()).toString().c_str());
	if(useEth) {
		bfill.emit_p(PSTR("\"isW5500\":$D,\"isCH390\":$D,\"spi_clock\":$L,\"arp_size\":$D"), eth.isW5500, eth.isCH390,
			(unsigned long)(eth.isCH390 ? CH390_SPI_CLOCK_HZ : ETHER_SPI_CLOCK), ARP_TABLE_SIZE);
		if (eth.isCH390) { bfill.emit_p(PSTR(",")); emit_ch390_diag(); }
#if defined(MMU_IRAM_HEAP)
		{
			// Free bytes in the secondary IRAM heap (MQTT/debug buffers live there).
			HeapSelectIram ephemeral;
			bfill.emit_p(PSTR(",\"iram_free\":$L"), (unsigned long)ESP.getFreeHeap());
		}
#endif
		bfill.emit_p(PSTR("}"));
	} else {
		bfill.emit_p(PSTR("\"rssi\":$D,\"bssid\":\"$S\",\"bssidchl\":\"$O\"}"),
		WiFi.RSSI(), WiFi.BSSIDstr().c_str(), SOPT_STA_BSSID_CHL);
	}
	#elif defined(ESP32)
	bfill.emit_p(PSTR(",\"flash\":$D,\"used\":$D,"), (int)fs_total_bytes(), (int)fs_used_bytes());
	if(useEth) {
		bfill.emit_p(PSTR("\"isW5500\":$D,\"isCH390\":$D,"), eth.isW5500, eth.isCH390);
		if (eth.isCH390) { emit_ch390_diag(); bfill.emit_p(PSTR(",")); }
		#if defined(OS_ENABLE_BLE)
		bfill.emit_p(PSTR("\"ETH\":$D,\"ble_ok\":$D,\"ble_scan\":$D,\"ble_found\":$D,\"ble_sens\":$D,\"ble_rx\":$D,\"coex\":\"$S\",\"sensor_count\":$D,\"sensor_file_sz\":$L}"),
			1, sensor_ble_is_active()?1:0, sensor_ble_is_scanning()?1:0, sensor_ble_discovered_count(), sensor_ble_managed_count(), sensor_ble_onresult_total(), "disabled",
			(int)sensor_count(), (unsigned long)file_size(SENSOR_FILENAME_JSON));
		#else
		bfill.emit_p(PSTR("\"ETH\":$D}"), 1);
		#endif
	} else {
		bfill.emit_p(PSTR("\"rssi\":$D,\"bssid\":\"$S\",\"bssidchl\":\"$O\"}"),
		WiFi.RSSI(), WiFi.BSSIDstr().c_str(), SOPT_STA_BSSID_CHL);
	}
	#endif
#else
	(unsigned long)freeHeap(),
#if defined(ENABLE_DEBUG)
	1);
#else
	0);
#endif
	bfill.emit_p(PSTR("}"));
#endif
	handle_return(HTML_OK);
}

void server_json_debug_log(OTF_PARAMS_DEF) {
	rewind_ether_buffer();
	if(!process_password(OTF_PARAMS)) return;
	print_header(OTF_PARAMS, false);

#if defined(ENABLE_DEBUG)
	const char* buf = debug_buffer.get_buffer();
	size_t head = debug_buffer.get_head();
	size_t sz = debug_buffer.get_size();
	bool wrapped = debug_buffer.is_wrapped();

	if (buf && sz > 0) {
		if (wrapped) {
			size_t len1 = sz - head;
			size_t offset = 0;
			while (offset < len1) {
				size_t avail = available_ether_buffer();
				if (avail == 0) {
					send_packet(OTF_PARAMS);
					avail = available_ether_buffer();
					if (avail == 0) break;
				}
				size_t chunk = (len1 - offset < avail) ? (len1 - offset) : avail;
				bfill.append(buf + head + offset, chunk);
				offset += chunk;
			}
			size_t len2 = head;
			offset = 0;
			while (offset < len2) {
				size_t avail = available_ether_buffer();
				if (avail == 0) {
					send_packet(OTF_PARAMS);
					avail = available_ether_buffer();
					if (avail == 0) break;
				}
				size_t chunk = (len2 - offset < avail) ? (len2 - offset) : avail;
				bfill.append(buf + offset, chunk);
				offset += chunk;
			}
		} else {
			size_t len1 = head;
			size_t offset = 0;
			while (offset < len1) {
				size_t avail = available_ether_buffer();
				if (avail == 0) {
					send_packet(OTF_PARAMS);
					avail = available_ether_buffer();
					if (avail == 0) break;
				}
				size_t chunk = (len1 - offset < avail) ? (len1 - offset) : avail;
				bfill.append(buf + offset, chunk);
				offset += chunk;
			}
		}
	} else {
		bfill.emit_p(PSTR("Debug log is empty.\n"));
	}
#else
	bfill.emit_p(PSTR("Debug log not enabled. Please compile with ENABLE_DEBUG.\n"));
#endif

	handle_return(HTML_OK);
}

#if defined(ESP32) && defined(ENABLE_MATTER)
#include "ieee802154_config.h"
/** Output Matter pairing information in JSON */
void server_json_matter(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

#if defined(OS_ENABLE_IRRIGATION_EXT)
	// Presentation options (take effect after a restart):
	//   stn=1  stations as On/Off Plug-in Unit instead of Water Valve
	//   flow=1 additional Flow Sensor endpoint
	//   irr=1  additional Irrigation System endpoint (Matter 1.5), valves attached as parts
	{
		IrrigMatterOpts mo = irrig_matter_opts();
		bool changed = false;
		if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("stn"), true)) { mo.stn = atoi(tmp_buffer) ? 1 : 0; changed = true; }
		if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("flow"), true)) { mo.flow = atoi(tmp_buffer) ? 1 : 0; changed = true; }
		if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("irr"), true)) { mo.irr = atoi(tmp_buffer) ? 1 : 0; changed = true; }
		if (changed) {
			JsonDocument doc;
			doc["stn"] = mo.stn;
			doc["flow"] = mo.flow;
			doc["irr"] = mo.irr;
			irrig_ext_set("mt", doc.as<ArduinoJson::JsonVariantConst>());
		}
	}
#endif

	bfill.emit_p(PSTR("{"));

	// Check if Matter mode is active
	bool matter_enabled = ieee802154_is_matter();
	bfill.emit_p(PSTR("\"matter_enabled\":$D"), matter_enabled ? 1 : 0);

	if (matter_enabled) {
		// Get Matter pairing information
		String qr_url = OSMatter::instance().get_qr_code_url();
		String pairing_code = OSMatter::instance().get_manual_pairing_code();
		bool commissioned = OSMatter::instance().is_commissioned();

		bfill.emit_p(PSTR(",\"commissioned\":$D"), commissioned ? 1 : 0);

		if (!commissioned && qr_url.length() > 0) {
			bfill.emit_p(PSTR(",\"qr_url\":\""));
			bfill.emit_p(qr_url.c_str());
			bfill.emit_p(PSTR("\""));
		}

		if (!commissioned && pairing_code.length() > 0) {
			bfill.emit_p(PSTR(",\"pairing_code\":\""));
			bfill.emit_p(pairing_code.c_str());
			bfill.emit_p(PSTR("\""));
		}
	}

	// SN1/SN2 binary sensor status (if rain or soil sensor)
	if (os.iopts[IOPT_SENSOR1_TYPE] == SENSOR_TYPE_RAIN || os.iopts[IOPT_SENSOR1_TYPE] == SENSOR_TYPE_SOIL) {
		bfill.emit_p(PSTR(",\"sn1t\":$D,\"sn1\":$D"), os.iopts[IOPT_SENSOR1_TYPE], os.status.sensor1_active);
	}
	if (os.iopts[IOPT_SENSOR2_TYPE] == SENSOR_TYPE_RAIN || os.iopts[IOPT_SENSOR2_TYPE] == SENSOR_TYPE_SOIL) {
		bfill.emit_p(PSTR(",\"sn2t\":$D,\"sn2\":$D"), os.iopts[IOPT_SENSOR2_TYPE], os.status.sensor2_active);
	}
	// Weather data
	bfill.emit_p(PSTR(",\"rd\":$D,\"wl\":$D,\"wtdata\":"),
	             os.status.rain_delayed,
	             os.iopts[IOPT_WATER_PERCENTAGE]);
	emit_json_object_value_or_empty(wt_rawData, TMP_BUFFER_SIZE);
	bfill.emit_p(PSTR(",\"wterr\":$D,\"wtreason\":$D"), wt_errCode, wt_errReason);
#if defined(OS_ENABLE_IRRIGATION_EXT)
	bfill.emit_p(PSTR(",\"opts\":{\"stn\":$D,\"flow\":$D,\"irr\":$D}"),
	             irrig_matter_opts().stn, irrig_matter_opts().flow, irrig_matter_opts().irr);
#endif

	bfill.emit_p(PSTR("}"));
	handle_return(HTML_OK);
}
#endif

#if defined(ESP32) && defined(ENABLE_MATTER)
/** Open Matter commissioning window to allow a new controller to pair.
 * GET /mm?pw=xxx[&t=300]
 *   t  – window timeout in seconds (default 300)
 * Response: {"result":1} on success, {"result":0} on failure.
 */
void server_matter_commission(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	uint16_t timeout = 300;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("t"), true)) {
		int v = atoi(tmp_buffer);
		if (v > 0 && v <= 900) timeout = (uint16_t)v;
	}

	bool ok = OSMatter::instance().open_commissioning_window(timeout);
	bfill.emit_p(PSTR("{\"result\":$D}"), ok ? 1 : 0);
	handle_return(HTML_OK);
}

/** Remove all Matter fabrics so the device can be paired again.
 * GET /md?pw=xxx
 * Response: {"result":1,"commissioned":0} on success.
 */
void server_matter_decommission(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	if (!ieee802154_is_matter()) {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"Matter is not active\"}"));
		handle_return(HTML_OK);
		return;
	}

	bool ok = OSMatter::instance().remove_commissioning();
	bfill.emit_p(PSTR("{\"result\":$D,\"commissioned\":$D}"), ok ? 1 : 0,
	             OSMatter::instance().is_commissioned() ? 1 : 0);
	handle_return(HTML_OK);
}

/** Download and write Matter KVS partition.
 * GET /mk?pw=xxx[&u=<url>]
 *   u  – optional URL of matter_kvs.bin; defaults to OpenSprinkler upgrade URL.
 * Response: {"result":1,"written":N} on success, {"result":0,"error":"..."} on failure.
 */
void server_matter_write_kvs(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	const char *default_url = "https://ui.opensprinklershop.de/upgrade/matter_kvs.bin";
	String url(default_url);
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("u"), true) && tmp_buffer[0]) {
		url = String(tmp_buffer);
	}

	const esp_partition_t *part = esp_partition_find_first(
		ESP_PARTITION_TYPE_DATA,
		ESP_PARTITION_SUBTYPE_DATA_NVS,
		"matter_kvs"
	);
	if (!part) {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"matter_kvs partition not found\"}"));
		handle_return(HTML_OK);
		return;
	}

	if (part->size == 0) {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"matter_kvs partition size is zero\"}"));
		handle_return(HTML_OK);
		return;
	}

	HTTPClient http;
	int httpCode = 0;
	bool opened = false;
	WiFiClientSecure client_secure;
	WiFiClient client_plain;

	if (url.startsWith("https://")) {
		client_secure.setInsecure();
		if (http.begin(client_secure, url)) {
			httpCode = http.GET();
			opened = true;
		}
	} else {
		if (http.begin(client_plain, url)) {
			httpCode = http.GET();
			opened = true;
		}
	}

	if (!opened || httpCode != HTTP_CODE_OK) {
		if (opened) http.end();
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"download failed\",\"http\":$D}"), opened ? httpCode : -1);
		handle_return(HTML_OK);
		return;
	}

	int contentLen = http.getSize();
	if (contentLen > 0 && (size_t)contentLen > part->size) {
		http.end();
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"binary too large\",\"size\":$D,\"max\":$D}"), contentLen, (int)part->size);
		handle_return(HTML_OK);
		return;
	}

	WiFiClient *stream = http.getStreamPtr();
	if (!stream) {
		http.end();
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"no response stream\"}"));
		handle_return(HTML_OK);
		return;
	}

	size_t part_size = part->size;
	uint8_t *download_buf = (uint8_t *)heap_caps_malloc(part_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
	if (!download_buf) {
		http.end();
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"out of memory (need SPIRAM)\"}"));
		handle_return(HTML_OK);
		return;
	}

	size_t bytes_received = 0;
	unsigned long deadline = millis() + 60000UL;

	while (http.connected() || stream->available()) {
		int avail = stream->available();
		if (avail <= 0) {
			if ((long)(millis() - deadline) > 0) {
				free(download_buf);
				http.end();
				bfill.emit_p(PSTR("{\"result\":0,\"error\":\"download timeout\"}"));
				handle_return(HTML_OK);
				return;
			}
			delay(5);
			continue;
		}

		int toRead = avail;
		if (toRead > 1024) toRead = 1024;
		if (bytes_received + (size_t)toRead > part_size) {
			free(download_buf);
			http.end();
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"partition overflow\"}"));
			handle_return(HTML_OK);
			return;
		}

		int n = stream->readBytes((char*)(download_buf + bytes_received), toRead);
		if (n <= 0) continue;

		bytes_received += (size_t)n;
		deadline = millis() + 60000UL;

		if (contentLen > 0 && bytes_received >= (size_t)contentLen) break;
	}

	http.end();

	if (bytes_received == 0) {
		free(download_buf);
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"empty download\"}"));
		handle_return(HTML_OK);
		return;
	}

	// Pad the written size to a multiple of 4 bytes for aligned esp_partition_write
	size_t write_size = (bytes_received + 3) & ~3;
	if (write_size > part_size) {
		write_size = part_size;
	}
	for (size_t i = bytes_received; i < write_size; ++i) {
		download_buf[i] = 0xFF;
	}

	esp_err_t err = esp_partition_erase_range(part, 0, part->size);
	if (err != ESP_OK) {
		free(download_buf);
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"erase failed\",\"esp\":$D}"), (int)err);
		handle_return(HTML_OK);
		return;
	}

	err = esp_partition_write(part, 0, download_buf, write_size);
	free(download_buf);

	if (err != ESP_OK) {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"write failed\",\"esp\":$D}"), (int)err);
		handle_return(HTML_OK);
		return;
	}

	bfill.emit_p(PSTR("{\"result\":1,\"written\":$D}"), (int)bytes_received);
	handle_return(HTML_OK);
}
#endif

#if defined(ESP32) && defined(ENABLE_RAINMAKER)
/** Output ESP RainMaker status in JSON.
 * GET /rk?pw=xxx
 * GET /rk?pw=xxx&reset_mapping=1  — reset user-node mapping (device stays claimed)
 * GET /rk?pw=xxx&factory_reset=1  — full RainMaker factory reset (erase certs, reboot)
 * Response: {"enabled":0|1, "node_id":"...", "name":"...", "type":"...",
 *            "fw_version":"...", "model":"...", "mqtt_connected":0|1,
 *            "user_mapping":N, "use_eth":0|1, "pop":"...",
 *            "local_ctrl_active":0|1, "prov_service":"...",
 *            "cert_exists":0|1, "key_exists":0|1, "mqtt_host":"..."}
 * Claiming diagnostics: cert_exists=0 & key_exists=0 → claiming never ran;
 *   cert_exists=0 & key_exists=1 → key generated but claiming failed/incomplete;
 *   cert_exists=1 → claiming complete; mqtt_connected=0 → MQTT connection issue.
 */
void server_json_rainmaker(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	// ── Action: reset_mapping=1 → reset user-node mapping only ──────────
	char tmp_buf[4] = {};
	if (findKeyVal(FKV_SOURCE, tmp_buf, sizeof(tmp_buf), PSTR("reset_mapping"), true)
	    && tmp_buf[0] == '1') {
		auto *rm_rm = OSRainMaker::get();
		int rc = rm_rm ? rm_rm->reset_mapping() : -1;
		bfill.emit_p(PSTR("{\"result\":$D,\"action\":\"reset_mapping\"}"),
			(rc == 0) ? 1 : 0);
		handle_return(HTML_OK);
		return;
	}

	// ── Action: factory_reset=1 → erase certs + mapping, reboot ─────────
	if (findKeyVal(FKV_SOURCE, tmp_buf, sizeof(tmp_buf), PSTR("factory_reset"), true)
	    && tmp_buf[0] == '1') {
		auto *rm_fr = OSRainMaker::get();
		int rc = rm_fr ? rm_fr->factory_reset(2) : -1;
		bfill.emit_p(PSTR("{\"result\":$D,\"action\":\"factory_reset\",\"rebooting\":1}"),
			(rc == 0) ? 1 : 0);
		handle_return(HTML_OK);
		return;
	}

	auto *rm = OSRainMaker::get();
	if (!rm || !rm->is_initialized()) {
		bfill.emit_p(PSTR("{\"enabled\":0,\"feature_enabled\":$D,\"needs_claiming\":$D}"),
			os.iopts[IOPT_RAINMAKER_ENABLE],
			(rm && rm->is_ble_claiming()) ? 1 : 0);
		handle_return(HTML_OK);
		return;
	}

	// If unlink was triggered, report transitional state (device will reboot)
	if (rm->is_unlinking()) {
		bfill.emit_p(PSTR("{\"enabled\":1,\"feature_enabled\":1,\"unlinking\":1,\"mqtt_connected\":0,\"user_mapping\":0}"));
		handle_return(HTML_OK);
		return;
	}
	const esp_rmaker_node_t *node = esp_rmaker_get_node();

	bfill.emit_p(PSTR("{\"enabled\":1,\"feature_enabled\":1"));

	char *node_id = esp_rmaker_get_node_id();
	if (node_id) {
		bfill.emit_p(PSTR(",\"node_id\":\"$S\""), node_id);
	}

	esp_rmaker_node_info_t *info = esp_rmaker_node_get_info(node);
	if (info) {
		if (info->name)       { bfill.emit_p(PSTR(",\"name\":"));       bfill_emit_json_str(info->name); }
		if (info->type)       { bfill.emit_p(PSTR(",\"type\":"));       bfill_emit_json_str(info->type); }
		if (info->fw_version) { bfill.emit_p(PSTR(",\"fw_version\":")); bfill_emit_json_str(info->fw_version); }
		if (info->model)      { bfill.emit_p(PSTR(",\"model\":"));      bfill_emit_json_str(info->model); }
		if (info->subtype)    bfill.emit_p(PSTR(",\"subtype\":\"$S\""), info->subtype);
	}

	bfill.emit_p(PSTR(",\"mqtt_connected\":$D"), esp_rmaker_is_mqtt_connected() ? 1 : 0);
	bfill.emit_p(PSTR(",\"user_mapping\":$D"), (int)esp_rmaker_user_node_mapping_get_state());
	bfill.emit_p(PSTR(",\"local_ctrl_active\":$D"), rm->is_local_ctrl_started() ? 1 : 0);

	// Provisioning / claiming state
	bfill.emit_p(PSTR(",\"provisioning\":$D"), rm->is_provisioning() ? 1 : 0);
	bfill.emit_p(PSTR(",\"ble_claiming\":$D"), rm->is_ble_claiming() ? 1 : 0);
	bfill.emit_p(PSTR(",\"sensors_deferred\":$D"), rm->sensors_deferred() ? 1 : 0);

	// Ethernet / WiFi mode
	bfill.emit_p(PSTR(",\"use_eth\":$D"), rm->is_ethernet() ? 1 : 0);

	// PoP — always available (derived from eFuse)
	const char *pop = rm->get_pop();
	if (pop && pop[0]) {
		bfill.emit_p(PSTR(",\"pop\":\"$S\""), pop);
	}

	// Service name (for On Network discovery)
	const char *svc = rm->get_prov_service_name();
	if (svc && svc[0]) {
		bfill.emit_p(PSTR(",\"prov_service\":\"$S\""), svc);
	}

	// NVS claiming diagnostics: cert_exists / key_exists / mqtt_host
	{
		char *cert = esp_rmaker_get_client_cert();
		bfill.emit_p(PSTR(",\"cert_exists\":$D"), cert ? 1 : 0);
		if (cert) free(cert);

		char *key = esp_rmaker_get_client_key();
		bfill.emit_p(PSTR(",\"key_exists\":$D"), key ? 1 : 0);
		if (key) free(key);

		char *mqtt_host = esp_rmaker_get_mqtt_host();
		if (mqtt_host) {
			bfill.emit_p(PSTR(",\"mqtt_host\":\"$S\""), mqtt_host);
			free(mqtt_host);
		}
	}

	bfill.emit_p(PSTR("}"));
	handle_return(HTML_OK);
}

/** Start ESP RainMaker user-node mapping (provisioning).
 * GET /rp?pw=xxx&uid=USER_ID&key=SECRET_KEY
 * Response: {"result":1} on success, {"result":0,"error":"..."} on failure.
 *
 * The user_id and secret_key must be obtained from the ESP RainMaker
 * phone app or CLI. This triggers the async user-node mapping workflow;
 * check mapping state via /rk (user_mapping field).
 */
void server_rainmaker_provision(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	if (!OSRainMaker::get() || !OSRainMaker::get()->is_initialized()) {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"RainMaker not initialized\"}"));
		handle_return(HTML_OK);
		return;
	}

	char uid_buf[128] = {};
	char key_buf[128] = {};

	if (!findKeyVal(FKV_SOURCE, uid_buf, sizeof(uid_buf), PSTR("uid"), true) ||
	    !findKeyVal(FKV_SOURCE, key_buf, sizeof(key_buf), PSTR("key"), true) ||
	    uid_buf[0] == 0 || key_buf[0] == 0) {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"uid and key required\"}"));
		handle_return(HTML_OK);
		return;
	}

	esp_err_t err = esp_rmaker_start_user_node_mapping(uid_buf, key_buf);
	if (err == ESP_OK) {
		bfill.emit_p(PSTR("{\"result\":1}"));
	} else {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"mapping failed: $S\"}"), esp_err_to_name(err));
	}
	handle_return(HTML_OK);
}

/** Remove ESP RainMaker cloud linkage (unlink account mapping).
 * GET /ru?pw=xxx
 *
 * This schedules a RainMaker factory reset which clears the cloud mapping
 * and reboots the device. Wi-Fi credentials and other RainMaker credentials
 * are reset by the RainMaker stack.
 *
 * Response: {"result":1,"rebooting":1} on success.
 */
void server_rainmaker_unlink(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	auto *rm_ul = OSRainMaker::get();
	if (!rm_ul) {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"RainMaker not enabled\"}"));
		handle_return(HTML_OK);
		return;
	}

	bool ok = rm_ul->unlink();
	if (ok) {
		bfill.emit_p(PSTR("{\"result\":1,\"rebooting\":1,\"delay\":7}"));
	} else {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"unlink failed\"}"));
	}
	handle_return(HTML_OK);
}
#endif

#if defined(ESP32) || defined(ESP8266)
/** Check for online firmware update.
 * GET /uc?pw=xxx
 * Response: {"status":N,"fw_version":V,"fw_minor":M,"cur_version":CV,"cur_minor":CM,"changelog":"...","available":0|1}
 */
void server_update_check(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	if (online_update_in_progress()) {
		bfill.emit_p(PSTR("{\"result\":0,\"message\":\"Update in progress\"}"));
		handle_return(HTML_OK);
		return;
	}

	OnlineUpdateManifest manifest;
	bool newer = online_update_check_safe(manifest);

	if (manifest.valid) {
		online_update_cache_manifest(manifest);
	}

	bfill.emit_p(PSTR("{\"status\":$D,\"fw_version\":$D,\"fw_minor\":$D,\"cur_version\":$D,\"cur_minor\":$D,\"versions_url\":\"" OTA_UPDATE_BASE_URL "/versions.json\",\"changelog\":\""),
		(int)online_update_get_state().status,
		manifest.valid ? manifest.fw_version : 0,
		manifest.valid ? manifest.fw_minor : 0,
		(int)OS_FW_VERSION,
		(int)OS_FW_MINOR);
	if (manifest.valid) bfill_emit_json_escaped(manifest.changelog);
	bfill.emit_p(PSTR("\",\"available\":$D}"), newer ? 1 : 0);
	handle_return(HTML_OK);
}

/** Start online firmware update (downloads & flashes both partitions).
 * GET /uu?pw=xxx[&zu=<zigbee_url>&mu=<matter_url>]
 * Optional zu/mu params override the URLs from the cached manifest,
 * enabling reinstall of the current version or downgrade to an older one.
 * Response: {"result":1} on success, {"result":0} if already running.
 */
void server_update_upgrade(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	if (online_update_in_progress()) {
		bfill.emit_p(PSTR("{\"result\":0,\"message\":\"Update already in progress\"}"));
		handle_return(HTML_OK);
		return;
	}

	// Optional URL override: zu=zigbee_url, mu=matter_url (ESP32)
	// or fu=firmware_url (ESP8266 direct update)
	// When provided, build a synthetic manifest and cache it so the OTA task
	// fetches the caller-specified binaries instead of the latest manifest.
	// NOTE: the parse buffers + OnlineUpdateManifest total ~1.8 KB. On ESP8266
	// this handler runs deep in the WebSocket/OTF call chain where the 4 KB
	// cont stack is already nearly full; keeping them on the stack overflows it
	// and corrupts the cont context, triggering a __yield panic on the next
	// yield(). Allocate the scratch space on the heap instead.
	struct OtaOverrideScratch {
		char zu_buf[200];
		char mu_buf[200];
		char fu_buf[200];
		char zs_buf[65];   // zigbee sha256 (64 hex chars + NUL)
		char ms_buf[65];   // matter sha256
		OnlineUpdateManifest manifest;
	};
	OtaOverrideScratch* sc = new (std::nothrow) OtaOverrideScratch();
	if (sc) {
		memset(sc, 0, sizeof(*sc));
		bool has_zu = findKeyVal(FKV_SOURCE, sc->zu_buf, sizeof(sc->zu_buf), PSTR("zu"), true) && sc->zu_buf[0];
		bool has_mu = findKeyVal(FKV_SOURCE, sc->mu_buf, sizeof(sc->mu_buf), PSTR("mu"), true) && sc->mu_buf[0];
		bool has_fu = findKeyVal(FKV_SOURCE, sc->fu_buf, sizeof(sc->fu_buf), PSTR("fu"), true) && sc->fu_buf[0];
		bool has_zs = findKeyVal(FKV_SOURCE, sc->zs_buf, sizeof(sc->zs_buf), PSTR("zs"), true) && strlen(sc->zs_buf) == 64;
		bool has_ms = findKeyVal(FKV_SOURCE, sc->ms_buf, sizeof(sc->ms_buf), PSTR("ms"), true) && strlen(sc->ms_buf) == 64;
		if (has_zu || has_mu || has_fu) {
			strncpy(sc->manifest.zigbee_url,
				has_fu ? sc->fu_buf : (has_zu ? sc->zu_buf : ""),
				sizeof(sc->manifest.zigbee_url) - 1);
			strncpy(sc->manifest.matter_url, has_mu ? sc->mu_buf : "", sizeof(sc->manifest.matter_url) - 1);
			if (has_zs) strncpy(sc->manifest.zigbee_sha256, sc->zs_buf, sizeof(sc->manifest.zigbee_sha256) - 1);
			if (has_ms) strncpy(sc->manifest.matter_sha256, sc->ms_buf, sizeof(sc->manifest.matter_sha256) - 1);
			sc->manifest.fw_version = 0;  // not checked by the task
			sc->manifest.fw_minor   = 0;
			sc->manifest.valid      = (sc->manifest.zigbee_url[0] != 0);
			online_update_cache_manifest(sc->manifest);
		}
		delete sc;
	}

	// Optional variant override: vt=zigbee|matter — selects boot target after OTA
	char vt_buf[8] = {0};
	if (findKeyVal(FKV_SOURCE, vt_buf, sizeof(vt_buf), PSTR("vt"), true) && vt_buf[0]) {
		online_update_set_variant(vt_buf);
	} else {
		online_update_set_variant(NULL); // clear any stale override
	}

	// Flush the response BEFORE starting the OTA sequence, then start OTA.
	// We cannot use handle_return() here because its macro contains `return;`
	// which would make the online_update_start() call unreachable.
	bfill.emit_p(PSTR("{\"result\":1}"));
	res.writeBodyData(ether_buffer, (int)bfill.position());
	online_update_start();
}

/** Get online update status (for progress polling).
 * GET /us?pw=xxx
 * Response: {"status":N,"progress":P,"message":"..."}
 */
void server_update_status(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	OnlineUpdateState st = online_update_get_state();
	bfill.emit_p(PSTR("{\"status\":$D,\"progress\":$D,\"message\":\""),
		(int)st.status, (int)st.progress);
	bfill_emit_json_escaped(st.message);
	bfill.emit_p(PSTR("\"}"));
	handle_return(HTML_OK);
}

#if defined(ESP32)

/** Get HTTPS certificate info.
 * GET /tg?pw=xxx
 * Response: {"type":"internal"|"custom","subject":"...","issuer":"...","not_before":"...","not_after":"..."}
 */
void server_cert_get(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	CertInfo info = custom_cert_get_info();
	const char* ctype = "internal";
	if (info.is_custom) {
		AcmeConfig acfg = acme_get_config();
		ctype = (acfg.enabled && acme_get_status() >= ACME_STATUS_ACTIVE) ? "acme" : "custom";
	}
	bfill.emit_p(PSTR("{\"type\":\"$S\",\"subject\":\""), ctype);
	if (info.valid) bfill.emit_p(info.subject);
	bfill.emit_p(PSTR("\",\"issuer\":\""));
	if (info.valid) bfill.emit_p(info.issuer);
	bfill.emit_p(PSTR("\",\"not_before\":\""));
	if (info.valid) bfill.emit_p(info.not_before);
	bfill.emit_p(PSTR("\",\"not_after\":\""));
	if (info.valid) bfill.emit_p(info.not_after);
	bfill.emit_p(PSTR("\"}"));
	handle_return(HTML_OK);
}

/** Parse a URL-encoded parameter from a form body.
 * Handles %XX percent-decoding and '+' to space conversion.
 * Returns a newly allocated string that the caller must free(), or nullptr if not found.
 */
static char* get_form_body_param(const char* body, size_t body_len, const char* key) {
	if (!body || body_len == 0 || !key) return nullptr;
	size_t key_len = strlen(key);
	const char* p = body;
	const char* end = body + body_len;
	while (p < end) {
		// Check for "key=" match at start of a param
		if ((size_t)(end - p) > key_len &&
		    strncmp(p, key, key_len) == 0 && p[key_len] == '=') {
			p += key_len + 1; // skip "key="
			const char* val_end = p;
			while (val_end < end && *val_end != '&') val_end++;
			size_t val_len = val_end - p;
			char* decoded = (char*)malloc(val_len + 1);
			if (!decoded) return nullptr;
			size_t di = 0;
			for (size_t i = 0; i < val_len; ) {
				if (p[i] == '%' && i + 2 < val_len) {
					char hex[3] = { p[i+1], p[i+2], '\0' };
					decoded[di++] = (char)strtol(hex, nullptr, 16);
					i += 3;
				} else if (p[i] == '+') {
					decoded[di++] = ' ';
					i++;
				} else {
					decoded[di++] = p[i++];
				}
			}
			decoded[di] = '\0';
			return decoded;
		}
		// Skip to next parameter
		while (p < end && *p != '&') p++;
		if (p < end) p++; // skip '&'
	}
	return nullptr;
}

/** Upload custom HTTPS certificate and key (PEM format).
 * Accepts GET or POST. For POST, send ?pw=xxx in the URL and cert/key as
 * application/x-www-form-urlencoded body to avoid 1536-byte URL length limit.
 * Response: {"result":1} on success, {"result":0,"error":"..."} on failure.
 * Requires device reboot to take effect.
 */
void server_cert_upload(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	char *cert_pem = req.getQueryParameter("cert");
	char *key_pem = req.getQueryParameter("key");

	// For POST requests the cert/key are in the body to avoid URL length limits
	char *cert_body_alloc = nullptr, *key_body_alloc = nullptr;
	if ((!cert_pem || !key_pem) && req.getBody() && req.getBodyLength() > 0) {
		cert_body_alloc = get_form_body_param(req.getBody(), req.getBodyLength(), "cert");
		key_body_alloc  = get_form_body_param(req.getBody(), req.getBodyLength(), "key");
		if (cert_body_alloc) cert_pem = cert_body_alloc;
		if (key_body_alloc)  key_pem  = key_body_alloc;
	}

	if (!cert_pem || !key_pem || strlen(cert_pem) < 50 || strlen(key_pem) < 50) {
		if (cert_body_alloc) free(cert_body_alloc);
		if (key_body_alloc)  free(key_body_alloc);
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"Missing or too short cert/key parameters\"}"));
		handle_return(HTML_OK);
		return;
	}

	char error_buf[128] = {0};
	bool ok = custom_cert_upload(cert_pem, key_pem, error_buf, sizeof(error_buf));

	if (cert_body_alloc) free(cert_body_alloc);
	if (key_body_alloc)  free(key_body_alloc);

	if (ok) {
		bfill.emit_p(PSTR("{\"result\":1}"));
	} else {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\""));
		bfill.emit_p(error_buf);
		bfill.emit_p(PSTR("\"}"));
	}
	handle_return(HTML_OK);
}

/** Delete custom HTTPS certificate, reverting to internal cert.
 * GET /td?pw=xxx
 * Response: {"result":1}
 * Requires device reboot to take effect.
 */
void server_cert_delete(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	custom_cert_delete();
	bfill.emit_p(PSTR("{\"result\":1}"));
	handle_return(HTML_OK);
}

/** Get ACME / Let's Encrypt config and status.
 * GET /ta?pw=xxx
 * Response: {"enabled":bool,"domain":"...","email":"...","server":"...",
 *            "status":0-5,"error":"...","days_left":-1..N}
 */
void server_acme_get(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	AcmeConfig cfg = acme_get_config();
	AcmeStatus st = acme_get_status();
	int days = acme_days_until_expiry();
	const char* err = acme_get_last_error();

	bfill.emit_p(PSTR("{\"enabled\":$D,\"domain\":\""), cfg.enabled ? 1 : 0);
	bfill.emit_p(cfg.domain);
	bfill.emit_p(PSTR("\",\"email\":\""));
	bfill.emit_p(cfg.email);
	bfill.emit_p(PSTR("\",\"server\":\""));
	bfill.emit_p(cfg.acme_server);
	bfill.emit_p(PSTR("\",\"status\":$D,\"days_left\":$D,\"error\":\""), (int)st, days);
	if (err && err[0]) bfill.emit_p(err);
	bfill.emit_p(PSTR("\"}"));
	handle_return(HTML_OK);
}

/** Set ACME config and optionally request a certificate.
 * POST /tc?pw=xxx  body: domain=xxx&email=xxx&server=xxx&enabled=1&request=1
 * Response: {"result":1} on success, {"result":0,"error":"..."} on failure.
 */
void server_acme_set(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	// Read params from query string or body
	char *domain = req.getQueryParameter("domain");
	char *email = req.getQueryParameter("email");
	char *server = req.getQueryParameter("server");
	char *enabled_s = req.getQueryParameter("enabled");
	char *request_s = req.getQueryParameter("request");

	// Also check body for POST
	char *domain_alloc = nullptr, *email_alloc = nullptr, *server_alloc = nullptr;
	char *enabled_alloc = nullptr, *request_alloc = nullptr;
	if (req.getBody() && req.getBodyLength() > 0) {
		if (!domain) { domain_alloc = get_form_body_param(req.getBody(), req.getBodyLength(), "domain"); domain = domain_alloc; }
		if (!email) { email_alloc = get_form_body_param(req.getBody(), req.getBodyLength(), "email"); email = email_alloc; }
		if (!server) { server_alloc = get_form_body_param(req.getBody(), req.getBodyLength(), "server"); server = server_alloc; }
		if (!enabled_s) { enabled_alloc = get_form_body_param(req.getBody(), req.getBodyLength(), "enabled"); enabled_s = enabled_alloc; }
		if (!request_s) { request_alloc = get_form_body_param(req.getBody(), req.getBodyLength(), "request"); request_s = request_alloc; }
	}

	bool enabled = enabled_s && atoi(enabled_s) != 0;
	bool do_request = request_s && atoi(request_s) != 0;

	if (!domain || strlen(domain) < 3) {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"Domain required\"}"));
	} else {
		bool ok = acme_set_config(domain, email ? email : "", server, enabled);
		if (ok && do_request) {
			acme_request_certificate();
		}
		if (ok) {
			bfill.emit_p(PSTR("{\"result\":1}"));
		} else {
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"Failed to save config\"}"));
		}
	}

	free(domain_alloc); free(email_alloc); free(server_alloc);
	free(enabled_alloc); free(request_alloc);
	handle_return(HTML_OK);
}

/** Delete all ACME data and revert to internal certificate.
 * GET /tx?pw=xxx
 * Response: {"result":1}
 */
void server_acme_delete(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	acme_delete();
	bfill.emit_p(PSTR("{\"result\":1}"));
	handle_return(HTML_OK);
}

#endif // ESP32

/** Get OTA backup data as JSON (for app-side storage before firmware update).
 * GET /ub?pw=xxx
 * Response: JSON with all config data that should be backed up before OTA.
 */
void server_backup_get(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	// Return the controller configuration similar to /ja but as a backup blob.
	// The app stores this in localStorage.
	bfill.emit_p(PSTR("{\"backup\":1"));

	// Integer options (iopts)
	bfill.emit_p(PSTR(",\"iopts\":["));
	for (int i = 0; i < NUM_IOPTS; i++) {
		if (i > 0) bfill.emit_p(PSTR(","));
		bfill.emit_p(PSTR("$D"), (int)os.iopts[i]);
	}
	bfill.emit_p(PSTR("]"));

	// String options (sopts); the WiFi-related ones are always included.
	bfill.emit_p(PSTR(",\"sopts\":{"));
	bool first = true;
	char *buf = (char*)malloc(MAX_SOPTS_SIZE + 1); // transient (no permanent DRAM)
	if (buf) {
		for (int i = 0; i < NUM_SOPTS; i++) {
			// Clear before reading: a slot beyond the end of an older, shorter
			// sopts.dat returns nothing and the heap buffer kept whatever was
			// there before (a password hash showed up as slot 15, finding 5).
			memset(buf, 0, MAX_SOPTS_SIZE + 1);
			file_read_block(SOPTS_FILENAME, buf, i * MAX_SOPTS_SIZE, MAX_SOPTS_SIZE);
			buf[MAX_SOPTS_SIZE] = 0;
			// The password hash, the WiFi password and the IFTTT key are not part
			// of the backup (finding 5); the other secrets are masked like in
			// /jc and restored from the stored value when the mask comes back.
			if (i == SOPT_PASSWORD || i == SOPT_STA_PASS || i == SOPT_IFTTT_KEY) continue;
			switch (i) {
				case SOPT_WEATHER_OPTS: mask_json_string_field(buf, MAX_SOPTS_SIZE + 1, "key"); break;
				case SOPT_MQTT_OPTS:
				case SOPT_EMAIL_OPTS:   mask_json_string_field(buf, MAX_SOPTS_SIZE + 1, "pass"); break;
				case SOPT_FYTA_OPTS:    mask_json_string_field(buf, MAX_SOPTS_SIZE + 1, "token");
				                        mask_json_string_field(buf, MAX_SOPTS_SIZE + 1, "password"); break;
				case SOPT_GARDENA_OPTS: mask_json_string_field(buf, MAX_SOPTS_SIZE + 1, "client_secret");
				                        mask_json_string_field(buf, MAX_SOPTS_SIZE + 1, "refresh_token"); break;
				default: break;
			}
			if (strlen(buf) > 0 || i <= SOPT_STA_PASS) {
				if (!first) bfill.emit_p(PSTR(","));
				bfill.emit_p(PSTR("\"$D\":"), i);
				bfill_emit_json_str(buf);
				first = false;
			}
			// Stream partial output so a full set of 320-byte options cannot
			// overflow (and truncate) the small ESP8266 ether buffer.
			if (available_ether_buffer() <= 0) {
				send_packet(OTF_PARAMS);
			}
		}
		free(buf);
	}
	bfill.emit_p(PSTR("}"));
	emit_monthly_water_backup_json(bfill);

	bfill.emit_p(PSTR("}"));
	handle_return(HTML_OK);
}
#endif // ESP32 || ESP8266

char* urlDecodeAndUnescape(char *buf) {
	strReplace(buf, '\"', '\'');
	strReplace(buf, '\\', '/');
	return buf;
}

/**
 * sc
 * Sensor config
 * {"nr":1,"type":1,"group":0,"name":"myname","ip":123456789,"port":3000,"id":1,"ri":1000,"enable":1,"log":1}
 */
void server_sensor_config(OTF_PARAMS_DEF)
{
	if(!process_password(OTF_PARAMS)) return;

	DEBUG_PRINTLN(F("server_sensor_config"));

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("nr"), true))
		handle_return(HTML_DATA_MISSING);
	uint nr = strtoul(tmp_buffer, NULL, 0); // Sensor nr
	if (nr == 0) handle_return(HTML_DATA_MISSING);

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("type"), true))
		handle_return(HTML_DATA_MISSING);
	uint type = strtoul(tmp_buffer, NULL, 0); // Sensor type

	if (type == 0) {
		bool is_restore = false;
		if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("restore"), true))
			is_restore = strtoul(tmp_buffer, NULL, 0) > 0;

		int dret = sensor_delete(nr, !is_restore);
		if (dret == HTTP_RQT_SUCCESS && is_restore) {
			// During restore batches multiple deletes arrive back-to-back. Defer
			// persistence to the request-save path to avoid rewriting sensor.json
			// for every single delete under tight flash/RAM conditions.
			sensor_request_save();
		}
		handle_return(HTML_SUCCESS);
	}

	DEBUG_PRINTLN(F("server_sensor_config2"));

	// Build JSON configuration off the loop stack; ArduinoJson v7's
	// JsonDocument object is large enough to trip stack protection here.
	JsonDocument *doc = new (std::nothrow) JsonDocument();
	if (!doc) handle_return(HTML_DATA_MISSING);
	JsonObject config = doc->to<JsonObject>();

	const OTF::LinkedMapNode<char *> * qp = FKV_SOURCE.getQueryParameters();
	while (qp) {
		const char* key = qp->key;
		const char* value = qp->value;
		if (key && value) {
			// Reuse global tmp_buffer instead of stack-local buffer
			// to reduce stack pressure on ESP8266 (saves 320 bytes)
			strncpy(tmp_buffer, value, TMP_BUFFER_SIZE-1);
			tmp_buffer[TMP_BUFFER_SIZE-1] = '\0';
			urlDecodeAndUnescape(tmp_buffer);
			config[key] = String(tmp_buffer);  // ArduinoJson copies char* (isLinked=false)
		}
		qp = qp->next;
	}
	// Call sensor_define with JSON (don't save immediately to avoid OOM
	// when rapid-fire requests arrive — schedule deferred save instead)
	int ret = sensor_define(config, false);
	delete doc;
	if (ret == HTTP_RQT_SUCCESS) sensor_request_save();

	ret = ret == HTTP_RQT_SUCCESS ? HTML_SUCCESS :
	      (ret == HTTP_RQT_NOT_ENOUGH_SPACE ? HTML_NOT_ENOUGH_SPACE : HTML_DATA_MISSING);
	handle_return(ret);

	DEBUG_PRINTLN(F("server_sensor_config5"));

}

/**
 * sa
 * Modbus RS485 sensor: set the address of a Truebner sensor (SMT100, TH100)
 * Command: /sa?pw=xxx&nr=x&id=x[&from=x]
 *
 * nr: sensor number, id: new address (1..247)
 * from: address the request is sent to. Omitted or 253: broadcast, every
 *       Truebner sensor on the bus takes the new address, so only one sensor
 *       may be connected. 1..247: current address of the sensor, only that
 *       sensor changes (I2C-RS485 and USB-RS485 interfaces).
 *
 * Reading the stored address: /sa?pw=xxx&nr=x&find=1[&from=x]
 * Reply {"result":1,"addr":x}. Without from the request is a broadcast (only
 * one sensor may be connected; several answering at once give result 16).
 * With from the reply tells whether a sensor answers at that address.
 */
void server_set_sensor_address(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	DEBUG_PRINTLN(F("server_set_sensor_address"));

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("nr"), true))
		handle_return(HTML_DATA_MISSING);
	uint nr = strtoul(tmp_buffer, NULL, 0); // Sensor nr

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("find"), true) && atoi(tmp_buffer) > 0) {
		uint ffrom = RS485_ADDR_BROADCAST;
		if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("from"), true))
			ffrom = strtoul(tmp_buffer, NULL, 0);
		if (!rs485_from_address_ok(ffrom)) handle_return(HTML_DATA_OUTOFBOUND);
		uint8_t addr = 0;
		if (find_sensor_address(sensor_by_nr(nr), (uint8_t)ffrom, &addr) != HTTP_RQT_SUCCESS)
			handle_return(HTML_DATA_MISSING);
		rewind_ether_buffer();
		print_header(OTF_PARAMS);
		bfill.emit_p(PSTR("{\"result\":1,\"addr\":$D}"), (int)addr);
		handle_return(HTML_OK);
	}

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("id"), true))
		handle_return(HTML_DATA_MISSING);
	uint id = strtoul(tmp_buffer, NULL, 0); // Sensor modbus id

	uint from = RS485_ADDR_BROADCAST;
	bool has_from = findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("from"), true);
	if (has_from) from = strtoul(tmp_buffer, NULL, 0);
	// checked before the sensor is looked up: with from=999 a client finds out
	// whether the firmware knows the parameter, without touching the bus
	if (!rs485_from_address_ok(from)) handle_return(HTML_DATA_OUTOFBOUND);
	// always: the address travels on as one byte, so 999 would arrive as 231
	if (!rs485_new_address_ok(id)) handle_return(HTML_DATA_OUTOFBOUND);

	int ret = set_sensor_address(sensor_by_nr(nr), (uint8_t)id, (uint8_t)from);
	ret = ret == HTTP_RQT_SUCCESS?HTML_SUCCESS:HTML_DATA_MISSING;
	handle_return(ret);
}

/**
 * sg
 * @brief return one or all last sensor values
 *
 */
void server_sensor_get(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	DEBUG_PRINTLN(F("server_sensor_get"));

	uint nr = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("nr"), true))
		nr = strtoul(tmp_buffer, NULL, 0); // Sensor nr

	// as the log data can be large, we will use ESP8266's sendContent function to
	// send multiple packets of data, instead of the standard way of using send().
	rewind_ether_buffer();
	print_header(OTF_PARAMS);

	bfill.emit_p(PSTR("{\"datas\":["));
	bool first = true;

	for (auto it = sensors_iterate_begin(); ; ) {
		SensorBase *sensor = sensors_iterate_next(it);
		if (!sensor) break;

		if (nr != 0 && nr != sensor->nr)
			continue;

		if (first) first = false; else bfill.emit_p(PSTR(","));

		bfill.emit_p(PSTR("{\"nr\":$D,\"nativedata\":$L,\"data\":$E,\"unit\":\"$S\",\"unitid\":$D,\"last\":$L}"),
			sensor->nr,
			sensor->last_native_data,
			sensor->last_data,
			getSensorUnit(sensor),
			getSensorUnitId(sensor),
			sensor->last_read);
		send_packet(OTF_PARAMS);
	}
	bfill.emit_p(PSTR("]}"));
	handle_return(HTML_OK);
}

/**
 * sr
 * @brief read now and return status and last data
 *
 */
void server_sensor_readnow(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	DEBUG_PRINTLN(F("server_sensor_readnow"));

	uint nr = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("nr"), true))
		nr = strtoul(tmp_buffer, NULL, 0); // Sensor nr

	// as the log data can be large, we will use ESP8266's sendContent function to
	// send multiple packets of data, instead of the standard way of using send().
	rewind_ether_buffer();
	print_header(OTF_PARAMS);

	bfill.emit_p(PSTR("{\"datas\":["));
	bool first = true;
	ulong time = os.now_tz();

	for (auto it = sensors_iterate_begin(); ; ) {
		SensorBase *sensor = sensors_iterate_next(it);
		if (!sensor) break;

		if (nr != 0 && nr != sensor->nr)
			continue;

		// Only schedule the read: a synchronous HTTP/cloud read inside this
		// handler ran on the OTF/WebSocket stack and crashed the ESP8266
		// (stack overflow -> watchdog, seen as "power on" restart after copying
		// a sensor, tickets 8V1-8LT-M81W / JE4-T69-22RQ). The main loop reads
		// the sensor on its next pass; the app refreshes the list afterwards.
		if (sensor->type != SENSOR_ZIGBEE && sensor->repeat_read == 0) {
			sensor->last_read = 0;
		}
		int status = HTTP_RQT_PENDING;

		if (first) first = false; else bfill.emit_p(PSTR(","));

		bfill.emit_p(PSTR("{\"nr\":$D,\"status\":$D,\"nativedata\":$L,\"data\":$E,\"unit\":\"$S\",\"unitid\":$D}"),
			sensor->nr,
			status,
			sensor->last_native_data,
			sensor->last_data,
			getSensorUnit(sensor),
			getSensorUnitId(sensor));

		send_packet(OTF_PARAMS);
	}
	bfill.emit_p(PSTR("]}"));
	handle_return(HTML_OK);
}

void sensorconfig_json(OTF_PARAMS_DEF) {
	bool first = true;
	uint8_t batch_count = 0;
	ArduinoJson::JsonDocument *doc = new (std::nothrow) ArduinoJson::JsonDocument();
	for (auto it = sensors_iterate_begin(); ; ) {
		SensorBase *sensor = sensors_iterate_next(it);
		if (!sensor) break;

		if (first) first = false; else bfill.emit_p(PSTR(","));

		if (!doc) {
			// Keep the response usable even under memory pressure.
			sensor->emitJson(bfill);
			batch_count++;
			if (bfill.avail() < 128 || batch_count >= 8) {
				send_packet(OTF_PARAMS);
				batch_count = 0;
				#if defined(ARDUINO)
				yield();
				#endif
			}
			continue;
		}

		doc->clear();
		ArduinoJson::JsonObject obj = doc->to<ArduinoJson::JsonObject>();
		sensor->toJson(obj);
		const size_t json_len = ArduinoJson::measureJson(*doc);

		if (json_len <= bfill.avail()) {
			const size_t written = ArduinoJson::serializeJson(*doc, bfill.cursor(), bfill.avail() + 1);
			bfill.advance(written);
		} else {
			send_packet(OTF_PARAMS);

			if (json_len <= bfill.avail()) {
				const size_t written = ArduinoJson::serializeJson(*doc, bfill.cursor(), bfill.avail() + 1);
				bfill.advance(written);
			} else {
				char *json_buf = (char*)malloc(json_len + 1);
				if (json_buf) {
					const size_t written = ArduinoJson::serializeJson(*doc, json_buf, json_len + 1);
					const char *src = json_buf;
					size_t remaining = written;
					while (remaining) {
						if (bfill.avail() == 0) {
							send_packet(OTF_PARAMS);
						}
						const size_t chunk = (remaining < bfill.avail()) ? remaining : bfill.avail();
						bfill.append(src, chunk);
						src += chunk;
						remaining -= chunk;
					}
					free(json_buf);
				} else {
					// Fallback keeps response working even on temporary allocation failure.
					sensor->emitJson(bfill);
				}
			}
		}
		// Avoid flushing after every sensor: HTTPS/TLS suffers from many tiny
		// packets. Flush only when buffer is almost full or after a small batch.
		batch_count++;
		if (bfill.avail() < 128 || batch_count >= 8) {
			send_packet(OTF_PARAMS);
			batch_count = 0;
			#if defined(ARDUINO)
			yield();
			#endif
		}
	}
	if (doc) delete doc;
}

/**
 * Emit interface warnings for configured sensors.
 * Checks if required interfaces (I2C/ASB, RS485, MQTT, Zigbee, BLE) are
 * available for the sensor types currently configured.
 */
void emit_sensor_warnings(bool mqtt_suspended_for_lowmem = false) {
	bool has_asb = false, has_rs485 = false, has_mqtt = false;
	bool has_zigbee = false, has_ble = false;
	uint16_t detected = get_asb_detected_boards();
	time_os_t now = os.now_tz();
	bool mqtt_sensor_recent_data = false;
	const time_os_t MQTT_SENSOR_GRACE_SECONDS = 15 * 60;

	for (auto it = sensors_iterate_begin(); ; ) {
		SensorBase *sensor = sensors_iterate_next(it);
		if (!sensor) break;
		int t = sensor->type;
		if (t >= ASB_SENSORS_START && t <= ASB_SENSORS_END) has_asb = true;
		else if (t >= RS485_SENSORS_START && t <= RS485_SENSORS_END) has_rs485 = true;
		else if (t == SENSOR_MQTT) {
			has_mqtt = true;
			if (sensor->flags.data_ok && sensor->last_read > 0 && now >= sensor->last_read && (now - sensor->last_read) <= MQTT_SENSOR_GRACE_SECONDS) {
				mqtt_sensor_recent_data = true;
			}
		}
		else if (t == SENSOR_ZIGBEE) has_zigbee = true;
		else if (t == SENSOR_BLE) has_ble = true;
	}

	bfill.emit_p(PSTR("\"warnings\":["));
	bool first = true;

	// ASB/I2C sensor but no board detected
	if (has_asb && !(detected & (ASB_BOARD1 | ASB_BOARD2 | OSPI_PCF8591 | OSPI_ADS1115))) {
		bfill.emit_p(PSTR("\"I2C_NO_BOARD\""));
		first = false;
	}

	// RS485 sensor but no adapter detected
	if (has_rs485 && !(detected & (RS485_TRUEBNER1 | RS485_TRUEBNER2 | RS485_TRUEBNER3 | RS485_TRUEBNER4 | OSPI_USB_RS485 | ASB_I2C_RS485))) {
		if (!first) bfill.emit_p(PSTR(","));
		bfill.emit_p(PSTR("\"RS485_NO_ADAPTER\""));
		first = false;
	}

	// MQTT sensor but MQTT not connected
	if (has_mqtt) {
		// On ESP8266, /sl temporarily suspends MQTT to free heap; in that case
		// _enabled/connected are transiently false, so skip the warnings here to
		// avoid a bogus MQTT_DISABLED (MQTT is actually enabled/connected).
		if (mqtt_suspended_for_lowmem) {
			// MQTT known-enabled but suspended for this response: no warning.
		} else if (!os.mqtt.enabled()) {
			if (!first) bfill.emit_p(PSTR(","));
			bfill.emit_p(PSTR("\"MQTT_DISABLED\""));
			first = false;
		} else if (!os.mqtt.connected() && !mqtt_sensor_recent_data) {
			if (!first) bfill.emit_p(PSTR(","));
			bfill.emit_p(PSTR("\"MQTT_DISCONNECTED\""));
			first = false;
		}
	}

	// Zigbee sensor checks
	if (has_zigbee) {
#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
		if (!ieee802154_is_zigbee()) {
			if (!first) bfill.emit_p(PSTR(","));
			bfill.emit_p(PSTR("\"ZIGBEE_WRONG_MODE\""));
			first = false;
		} else if (ieee802154_is_zigbee_gw() && !(useEth && eth.linkUp())) {
			// Gateway on WiFi (no Ethernet): sending/zone control works, but
			// Zigbee sensor report reception is unreliable (radio coexistence).
			if (!first) bfill.emit_p(PSTR(","));
			bfill.emit_p(PSTR("\"ZIGBEE_GW_REDUCED\""));
			first = false;
		}
#else
		if (!first) bfill.emit_p(PSTR(","));
		bfill.emit_p(PSTR("\"ZIGBEE_NOT_AVAILABLE\""));
		first = false;
#endif
	}

	// BLE sensor checks
	if (has_ble) {
#if !defined(OS_ENABLE_BLE)
		if (!first) bfill.emit_p(PSTR(","));
		bfill.emit_p(PSTR("\"BLE_NOT_AVAILABLE\""));
		first = false;
#endif
	}

	bfill.emit_p(PSTR("],"));
	(void)first; // suppress unused warning
}

/**
 * @brief Focused weather summary (subset of /ja) for lightweight clients (MCP).
 */
void server_weather_summary(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;
	char opt_buf[MAX_SOPTS_SIZE + 1];
	os.sopt_load(SOPT_WEATHER_OPTS, opt_buf, MAX_SOPTS_SIZE);
	normalize_json_object_fragment(opt_buf, sizeof(opt_buf));
	bfill.emit_p(PSTR("{\"loc\":\"$O\",\"wsp\":\"$O\",\"wto\":{$S},\"wl\":$D,\"rd\":$D,\"wtdata\":"),
				 SOPT_LOCATION, SOPT_WEATHERURL, opt_buf,
				 os.iopts[IOPT_WATER_PERCENTAGE], os.status.rain_delayed);
	emit_json_object_value_or_empty(wt_rawData, TMP_BUFFER_SIZE);
	bfill.emit_p(PSTR(",\"wterr\":$D,\"wtreason\":$D,\"wtrestr\":$D,\"sunrise\":$D,\"sunset\":$D}"),
				 wt_errCode, wt_errReason, wt_restricted,
				 os.nvdata.sunrise_time, os.nvdata.sunset_time);
	handle_return(HTML_OK);
}

/**
 * sl
 * @brief Lists all sensors
 *
 */
void server_sensor_list(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	//DEBUG_PRINTLN(F("server_sensor_list"));
	//DEBUG_PRINT(F("server_count: "));
	//DEBUG_PRINTLN(sensor_count());
	
	bool sl_suspended_services = false;
#if defined(ESP8266)
	// On ESP8266, /sl can run out of heap after long uptimes or large restores.
	// Free the MQTT heap only (sensors stay live) to build the JSON response.
	sl_suspended_services = free_tmp_memory_light();
#endif

	uint test = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("test"), true))
		test = strtoul(tmp_buffer, NULL, 0); // Sensor nr

	// as the log data can be large, we will use ESP8266's sendContent function to
	// send multiple packets of data, instead of the standard way of using send().
	rewind_ether_buffer();
	print_header(OTF_PARAMS);

	if (test) {
		bfill.emit_p(PSTR("{\"test\":$D,"), test);
		bfill.emit_p(PSTR("\"detected\":$D}"), get_asb_detected_boards());
	} else {
		// Emergency fallback for extremely low-memory situations: keep endpoint
		// responsive so the UI can recover instead of hanging indefinitely.
#if defined(ESP8266)
		if (freeMemory() < 3072) {
			bfill.emit_p(PSTR("{\"count\":$D,\"detected\":$D,\"warnings\":[\"LOW_MEMORY\"],\"sensors\":[]}"),
				sensor_count(), get_asb_detected_boards());
		} else
#endif
		{
		bfill.emit_p(PSTR("{\"count\":$D,"), sensor_count());
		bfill.emit_p(PSTR("\"detected\":$D,"), get_asb_detected_boards());
		emit_sensor_warnings(sl_suspended_services);
		bfill.emit_p(PSTR("\"sensors\":["));
		sensorconfig_json(OTF_PARAMS);
		bfill.emit_p(PSTR("]"));
		bfill.emit_p(PSTR("}"));
		}
	}

#if defined(ESP8266)
	if (sl_suspended_services) {
		restore_tmp_memory_light(sl_suspended_services);
	}
#endif
	handle_return(HTML_OK);
}

/** Shared sensor-log emitter used by /so and the MCP get_sensor_chart_data tool.
 *  Emits header + entries + footer into bfill (chunked via send_packet). */
void server_sensorlog_emit(OTF_PARAMS_DEF, uint8_t log, ulong log_size, ulong startAt,
						   ulong maxResults, uint nr, uint type, ulong after, ulong before,
						   ulong lastHours, bool isjson, bool shortcsv) {
	if (isjson) {
		bfill.emit_p(PSTR("{\"logtype\":$D,\"logsize\":$D,\"filesize\":$D,\"log\":["),
			log, log_size, sensorlog_filesize(log));
	} else {
		if (shortcsv)
			bfill.emit_p(PSTR("nr;time;data\r\n"));
		else
			bfill.emit_p(PSTR("nr;type;time;nativedata;data;unit;unitid\r\n"));
	}

#if defined(ESP8266)
	#define BLOCKSIZE 64
#else
	#define BLOCKSIZE 256
#endif
	ulong count = 0;
#if defined(ESP32) && defined(BOARD_HAS_PSRAM)
 	SensorLog_t *sensorlog = (SensorLog_t*)heap_caps_malloc(sizeof(SensorLog_t)*BLOCKSIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
 	SensorLog_t *sensorlog = (SensorLog_t*)malloc(sizeof(SensorLog_t)*BLOCKSIZE);
#endif
	SensorBase *sensor = NULL;

	//lastHours: find limit for this
	if (lastHours > 0 && log_size > 0) {
		after = os.now_tz() - lastHours * 60 * 60; //seconds
		DEBUG_PRINT(F("lastHours="));
		DEBUG_PRINTLN(lastHours);

		ulong a = 0;
		ulong b = log_size-1;
		ulong lastIdx = 0;
		while (true) {
			ulong idx = (b-a)/2+a;
			sensorlog_load(log, idx, sensorlog);
			if (sensorlog->time < after) {
				a = idx;
			} else if (sensorlog->time > after) {
				b = idx;
			}
			if (a >= b || idx == lastIdx) break;
			lastIdx = idx;
		}
		startAt = lastIdx;
	}
	if (maxResults > 0 && maxResults < log_size)
	{
		DEBUG_PRINT(F("max="));
		DEBUG_PRINTLN(maxResults);
		ulong startAt2 = log_size-maxResults;
		if (startAt2 > startAt)
			startAt = startAt2;
	}

	uint sensor_type = 0;

	DEBUG_PRINTLN(F("start so"));
	ulong idx = startAt;
	while (idx < log_size) {
		int n = sensorlog_load2(log, idx, BLOCKSIZE, sensorlog);
		if (n <= 0) break;

#if defined(USE_OTF) && defined(ARDUINO)
		// Yield slightly to prevent watchdogs and allow background network tasks to run
		delay(2);
#endif

		for (int i = 0; i < n; i++) {
			idx++;
			if (nr && sensorlog[i].nr != nr)
				continue;

			if (after && sensorlog[i].time <= after)
				continue;

			if (before && sensorlog[i].time >= before)
				continue;

			// Refresh cached sensor for this entry's nr (needed for the barrier
			// check as well as the type/unit output below).
			if (!sensor || sensor->nr != sensorlog[i].nr)
				sensor = sensor_by_nr(sensorlog[i].nr);

			// Temporal barrier: hide log entries older than the sensor's creation
			// date so a re-created sensor re-using a freed nr does not surface the
			// previous sensor's leftover entries (log_barrier==0 -> existing
			// sensor -> unlimited; a 0 timestamp is never filtered).
			if (sensor && sensor->log_barrier && sensorlog[i].time &&
			    sensorlog[i].time < sensor->log_barrier)
				continue;

			if (!shortcsv || type) {
				sensor_type = sensor?sensor->type:0;
				if (type && sensor_type != type)
					continue;
			}

			if (count > 0 && isjson) {
				bfill.emit_p(PSTR(","));
			}

			if (isjson) {
				bfill.emit_p(PSTR("{\"nr\":$D,\"type\":$D,\"time\":$L,\"nativedata\":$L,\"data\":$E,\"unit\":\"$S\",\"unitid\":$D}"),
				sensorlog[i].nr,          //sensor-nr
				sensor_type,           //sensor-type
				sensorlog[i].time,        //timestamp
				sensorlog[i].native_data, //native data
				sensorlog[i].data,
				getSensorUnit(sensor),
				getSensorUnitId(sensor));
			} else {
				if (shortcsv)
					bfill.emit_p(PSTR("$D;$L;$E\r\n"),
						sensorlog[i].nr,          //sensor-nr
						sensorlog[i].time,        //timestamp
						sensorlog[i].data);
				else
					bfill.emit_p(PSTR("$D;$D;$L;$L;$E;$S;$D\r\n"),
						sensorlog[i].nr,          //sensor-nr
						sensor_type,           //sensor-type
						sensorlog[i].time,        //timestamp
						sensorlog[i].native_data, //native data
						sensorlog[i].data,
						getSensorUnit(sensor),
						getSensorUnitId(sensor));
			}
			// if available ether buffer is getting small
			// send out a packet
			if (available_ether_buffer() <=0 ) {
				send_packet(OTF_PARAMS);
			}
			if (++count >= maxResults) {
				break;
			}
		}
		if (count >= maxResults)
			break;
	}
	DEBUG_PRINTLN(F("end so"));

	if (isjson)
		bfill.emit_p(PSTR("]}"));
	else
		bfill.emit_p(PSTR("\r\n"));
	free(sensorlog);
#undef BLOCKSIZE

	DEBUG_PRINTLN(F("finish so"));
}

/**
 * so
 * @brief output sensorlog
 *
 */
void server_sensorlog_list(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	DEBUG_PRINTLN(F("server_sensorlog_list"));

	uint8_t log = LOG_STD;

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("log"), true)) // Log type 0=DAY 1=WEEK 2=MONTH
		log = strtoul(tmp_buffer, NULL, 0);
	if (log > LOG_MONTH)
		log = LOG_STD;
	ulong log_size = sensorlog_size(log);

	//start / max:
	ulong startAt = 0;
	ulong maxResults = log_size;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("start"), true)) // Log start
		startAt = strtoul(tmp_buffer, NULL, 0);

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("max"), true)) // Log Lines count
		maxResults = strtoul(tmp_buffer, NULL, 0);

	//Filters:
	uint nr = 0;
	uint type = 0;
	ulong after = 0;
	ulong before = 0;
	ulong lastHours = 0;
	bool isjson = true;
	bool shortcsv = false;

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("nr"), true)) // Filter log for sensor-nr
		nr = strtoul(tmp_buffer, NULL, 0);

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("type"), true)) // Filter log for sensor-type
		type = strtoul(tmp_buffer, NULL, 0);

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("after"), true)) // Filter time after
		after = strtoul(tmp_buffer, NULL, 0);

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("before"), true)) // Filter time before
		before = strtoul(tmp_buffer, NULL, 0);

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("lasthours"), true)) // Filter last hours
		lastHours = strtoul(tmp_buffer, NULL, 0);

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("lastdays"), true)) // Filter last days
		lastHours = strtoul(tmp_buffer, NULL, 0) * 24 + lastHours;

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("csv"), true)) { // Filter last days
		int csv = atoi(tmp_buffer);
		isjson = csv == 0;
		shortcsv = csv == 2;
	}

	// as the log data can be large, we will use ESP8266's sendContent function to
	// send multiple packets of data, instead of the standard way of using send().
	rewind_ether_buffer();
	if (isjson)	print_header(OTF_PARAMS); else print_header_download(OTF_PARAMS);

	server_sensorlog_emit(OTF_PARAMS, log, log_size, startAt, maxResults,
						  nr, type, after, before, lastHours, isjson, shortcsv);

	handle_return(HTML_OK);
}

/**
 * sn
 * @brief Delete/Clear Sensor log
 *
 */
void server_sensorlog_clear(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;
	int log = -1;
	uint nr = 0;
	double under = 0;
	bool use_under = false;
	double over = 0;
	bool use_over = false;
	ulong before = 0;
	ulong after = 0;

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("log"), true)) // Filter log for sensor-nr
		log = atoi(tmp_buffer);
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("nr"), true)) // Filter log for sensor-nr
		nr = strtoul(tmp_buffer, NULL, 0);
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("under"), true)) // values lower than
		use_under = sscanf(tmp_buffer, "%lf", &under) == 1;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("over"), true)) // values higher than
		use_over = sscanf(tmp_buffer, "%lf", &over) == 1;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("before"), true)) // values higher than
		sscanf(tmp_buffer, "%lu", &before);
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("after"), true)) // values higher than
		sscanf(tmp_buffer, "%lu", &after);

	DEBUG_PRINTLN(F("server_sensorlog_clear"));

	// as the log data can be large, we will use ESP8266's sendContent function to
	// send multiple packets of data, instead of the standard way of using send().
	rewind_ether_buffer();
	print_header(OTF_PARAMS);

	DEBUG_PRINTLN(F("start log cleaning"));
	if (nr > 0 || use_under || use_over || before || after) {
		ulong n = 0;
		if (log == -1) {
			n += sensorlog_clear_sensor(nr, LOG_STD, use_under, under, use_over, over, before, after);
			n += sensorlog_clear_sensor(nr, LOG_WEEK, use_under, under, use_over, over, before, after);
			n += sensorlog_clear_sensor(nr, LOG_MONTH, use_under, under, use_over, over, before, after);
		} else {
			n += sensorlog_clear_sensor(nr, log, use_under, under, use_over, over, before, after);
		}
		bfill.emit_p(PSTR("{\"deleted\":$L}"), n);
	} else {
		ulong log_size = sensorlog_size(LOG_STD);
		ulong log_sizeW = sensorlog_size(LOG_WEEK);
		ulong log_sizeM = sensorlog_size(LOG_MONTH);

		if (log == -1) {
			sensorlog_clear_all();
			bfill.emit_p(PSTR("{\"deleted\":$L,\"deleted_week\":$L,\"deleted_month\":$L}"), log_size, log_sizeW, log_sizeM);
		}
		else {
			sensorlog_clear(log==LOG_STD, log==LOG_WEEK, log==LOG_MONTH);
			bfill.emit_p(PSTR("{\"deleted\":$L}"), log==LOG_STD?log_size:log=LOG_WEEK?log_sizeW:log_sizeM);
		}
	}
	DEBUG_PRINTLN(F("end log cleaning"));
	handle_return(HTML_OK);
}

#if defined(ESP8266) || defined(ESP32) || defined(OSPI)
void server_fyta_get_credentials(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	DEBUG_PRINTLN(F("server_fyta_get_credentials"));

	// as the log data can be large, we will use ESP8266's sendContent function to
	// send multiple packets of data, instead of the standard way of using send().
	rewind_ether_buffer();
	print_header(OTF_PARAMS);

	JsonDocument doc;
	DeserializationError error = deserializeJson(doc, os.sopt_load(SOPT_FYTA_OPTS));
	if (error || (!doc.containsKey("token") && !doc.containsKey("email"))) {
		strcpy(tmp_buffer, "{\"token\":\"\"}");
		os.sopt_save(SOPT_FYTA_OPTS, tmp_buffer);
	}

//FYTA Options
	bfill.emit_p(PSTR("{"));
        bfill.emit_p(PSTR("\"fyta\":$O"), SOPT_FYTA_OPTS);
        bfill.emit_p(PSTR("}"));

        handle_return(HTML_OK);
        DEBUG_PRINTLN(F("server_fyta_get_credentials done"));
}

void server_fyta_query_plants(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	DEBUG_PRINTLN(F("server_fyta_query_plants"));

	// as the log data can be large, we will use ESP8266's sendContent function to
	// send multiple packets of data, instead of the standard way of using send().
	rewind_ether_buffer();
	print_header(OTF_PARAMS);

    FytaApi fytaapi(os.sopt_load(SOPT_FYTA_OPTS));

    JsonDocument doc;
    if (!fytaapi.getPlantList(doc)) {
      DEBUG_PRINTLN(F("No fyta plants found!"));
	  bfill.emit_p(PSTR("{\"token\":\"$S\",\"error\":\"$S\",\"plants\":[]}"), fytaapi.authToken.c_str(), doc["error"].as<const char*>());
	  handle_return(HTML_OK);
	  return;
    }

    DEBUG_PRINT(F("found plants: "));
    DEBUG_PRINTLN(doc["plants"].size());

	bfill.emit_p(PSTR("{\"token\":\"$S\",\"plants\":["), fytaapi.authToken.c_str());
	bool first = true;
	for (JsonVariant plant : doc["plants"].as<JsonArray>()) {
		if (plant.containsKey("sensor") && plant["sensor"]["has_sensor"].as<bool>()) {
			if (first) first = false; else bfill.emit_p(PSTR(","));
			ulong id = plant["id"];

		#if defined(ESP8266) || defined(ESP32)
			String nickname = plant["nickname"];
			String scientific_name = plant["scientific_name"];
			String thumb = plant["thumb_path"];
		#elif defined(OSPI)
			string nickname = plant["nickname"];
			string scientific_name = plant["scientific_name"];
			string thumb = plant["thumb_path"];
		#endif
			bfill.emit_p(PSTR("{\"id\":$L,\"nickname\":"), id);
			bfill_emit_json_str(nickname.c_str());
			bfill.emit_p(PSTR(",\"scientific_name\":"));
			bfill_emit_json_str(scientific_name.c_str());
			bfill.emit_p(PSTR(",\"thumb\":"));
			bfill_emit_json_str(thumb.c_str());
			bfill.emit_p(PSTR("}"));
			// Stream partial output so a long plant list cannot overflow (and
			// truncate) the fixed ether buffer, which would yield invalid JSON.
			if (available_ether_buffer() <= 0) {
				send_packet(OTF_PARAMS);
			}
		}
	}
	bfill.emit_p(PSTR("]}"));

	handle_return(HTML_OK);
	DEBUG_PRINTLN(F("server_fyta_query_plants done"));
}

#if defined(ESP32) || defined(OSPI)
// Serialize a JsonDocument into the response, chunked through the ether buffer.
static void gardena_emit_json(OTF_PARAMS_DEF, JsonDocument &doc) {
	const size_t json_len = measureJson(doc);
	if (json_len <= bfill.avail()) {
		const size_t written = serializeJson(doc, bfill.cursor(), bfill.avail() + 1);
		bfill.advance(written);
		return;
	}
	char *json_buf = (char*)malloc(json_len + 1);
	if (!json_buf) {
		bfill.emit_p(PSTR("{\"error\":\"out of memory\"}"));
		return;
	}
	const size_t written = serializeJson(doc, json_buf, json_len + 1);
	const char *src = json_buf;
	size_t remaining = written;
	while (remaining) {
		if (bfill.avail() == 0) send_packet(OTF_PARAMS);
		const size_t chunk = (remaining < bfill.avail()) ? remaining : bfill.avail();
		bfill.append(src, chunk);
		src += chunk;
		remaining -= chunk;
	}
	free(json_buf);
}

/**
 * ga: Gardena configuration for the setup dialog. The application secret is
 * never returned, only whether one is stored ("has_secret").
 */
void server_gardena_get_credentials(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	rewind_ether_buffer();
	print_header(OTF_PARAMS);

	JsonDocument doc;
	DeserializationError error = deserializeJson(doc, os.sopt_load(SOPT_GARDENA_OPTS));
	if (error || !doc.is<JsonObject>()) {
		doc.clear();
		doc.to<JsonObject>();
	}
	JsonDocument out;
	JsonObject g = out["gardena"].to<JsonObject>();
	const char *api_key = doc["api_key"] | "";
	const char *client_id = doc["client_id"] | "";
	if (api_key[0] == 0) api_key = client_id;
	g["api_key"] = api_key;
	g["client_id"] = client_id[0] ? client_id : api_key;
	g["has_secret"] = (strlen(doc["client_secret"] | "") > 0) ? 1 : 0;
	g["refresh_token"] = doc["refresh_token"] | "";
	g["location_id"] = doc["location_id"] | "";
	g["poll"] = doc["poll"] | (unsigned long)GARDENA_DEFAULT_POLL_S;
	gardena_emit_json(OTF_PARAMS, out);
	handle_return(HTML_OK);
}

/**
 * gl: discovered Gardena sensors and valves plus client diagnostics.
 * Parameters: refresh=1 forces a fresh location fetch (otherwise the cache is
 * used when younger than the poll interval), locations=1 also lists the
 * locations of the account (one extra API request).
 */
void server_gardena_query_locations(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	rewind_ether_buffer();
	print_header(OTF_PARAMS);

	GardenaClient &gardena = GardenaClient::instance();
	bool force = findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("refresh"), true) && atoi(tmp_buffer) > 0;
	bool listLocations = findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("locations"), true) && atoi(tmp_buffer) > 0;

	JsonDocument out;
	JsonArray result = out["locations"].to<JsonArray>();
	out["configured"] = gardena.configured() ? 1 : 0;
	bool ok = false;
	if (gardena.configured()) {
		ok = gardena.refreshLocation(force);
		if (listLocations) {
			JsonDocument locations;
			if (gardena.getLocationList(locations)) {
				JsonArrayConst data = locations["data"].as<JsonArrayConst>();
				for (JsonVariantConst variant : data) {
					JsonObjectConst item = variant.as<JsonObjectConst>();
					JsonObject entry = result.add<JsonObject>();
					entry["id"] = item["id"] | "";
					entry["name"] = item["attributes"]["name"] | "";
				}
			}
		}
	} else {
		out["error"] = "not configured";
	}
	if (ok) {
		out["sensors"] = gardena.sensors();
		out["valves"] = gardena.valves();
	} else {
		out["sensors"].to<JsonArray>();
		out["valves"].to<JsonArray>();
	}
	out["location_id"] = gardena.locationIdStr().c_str();
	out["token"] = gardena.tokenValid() ? 1 : 0;
	out["requests"] = (unsigned long)gardena.requestCount;
	out["http"] = gardena.lastHttpStatus;
	out["cache_age"] = (unsigned long)gardena.cacheAge();
	out["poll"] = (unsigned long)gardena.pollSeconds;
	out["fails"] = gardena.failCount;
	if (gardena.lastError && gardena.lastError[0]) out["error"] = gardena.lastError;

	gardena_emit_json(OTF_PARAMS, out);
	handle_return(HTML_OK);
}
#endif
#endif

/**
 * mt
 * supported monitor types
 */
void server_monitor_types(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	DEBUG_PRINTLN(F("server_monitor_types"));

	// as the log data can be large, we will use ESP8266's sendContent function to
	// send multiple packets of data, instead of the standard way of using send().
	rewind_ether_buffer();
	print_header(OTF_PARAMS);

	bfill.emit_p(PSTR("{\"monitortypes\": ["));
	bfill.emit_p(PSTR("{\"name\":\"Min\",\"type\":$D},"), MONITOR_MIN);
	bfill.emit_p(PSTR("{\"name\":\"Max\",\"type\":$D},"), MONITOR_MAX);
	bfill.emit_p(PSTR("{\"name\":\"SN 1/2\",\"type\":$D},"), MONITOR_SENSOR12);
	bfill.emit_p(PSTR("{\"name\":\"SET SN 1/2\",\"type\":$D},"), MONITOR_SET_SENSOR12);
	bfill.emit_p(PSTR("{\"name\":\"SET MASTER\",\"type\":$D},"), MONITOR_SET_MASTER);
	bfill.emit_p(PSTR("{\"name\":\"AND\",\"type\":$D},"), MONITOR_AND);
	bfill.emit_p(PSTR("{\"name\":\"OR\",\"type\":$D},"), MONITOR_OR);
	bfill.emit_p(PSTR("{\"name\":\"XOR\",\"type\":$D},"), MONITOR_XOR);
	bfill.emit_p(PSTR("{\"name\":\"NOT\",\"type\":$D}," ), MONITOR_NOT);
	bfill.emit_p(PSTR("{\"name\":\"TIME\",\"type\":$D}," ), MONITOR_TIME);
	bfill.emit_p(PSTR("{\"name\":\"REMOTE\",\"type\":$D}" ), MONITOR_REMOTE);
	bfill.emit_p(PSTR("]}"));
	handle_return(HTML_OK);
}

/**
 * mc
 * define a monitor
 */
void server_monitor_config(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	DEBUG_PRINTLN(F("server_monitor_config"));

	// Parse HH:MM / HHMM into monitor TIME format (HHMM). Accept 24:00 as a
	// valid day-end marker, reject any other out-of-range values.
	auto parse_hhmm = [](const char *s, uint16_t *out) -> bool {
		if (!s || !*s || !out) return false;
		int h = 0;
		int m = 0;
		const char *colon = strchr(s, ':');
		if (colon) {
			h = (int)strtoul(s, NULL, 10);
			m = (int)strtoul(colon + 1, NULL, 10);
		} else {
			unsigned long raw = strtoul(s, NULL, 10);
			h = (int)(raw / 100UL);
			m = (int)(raw % 100UL);
		}

		if (h == 24 && m == 0) {
			*out = 2400;
			return true;
		}
		if (h < 0 || h > 23 || m < 0 || m > 59) return false;
		*out = (uint16_t)(h * 100 + m);
		return true;
	};

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("nr"), true))
		handle_return(HTML_DATA_MISSING);
	uint16_t nr = strtoul(tmp_buffer, NULL, 0); // Adjustment nr
	if (nr == 0)
		handle_return(HTML_DATA_MISSING);

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("type"), true))
		handle_return(HTML_DATA_MISSING);
	uint16_t type = strtoul(tmp_buffer, NULL, 0); // Adjustment type

	if (type == 0) {
		monitor_delete(nr);
		handle_return(HTML_SUCCESS);
	}

	uint16_t sensor = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("sensor"), true))
		sensor = strtoul(tmp_buffer, NULL, 0); // Sensor nr

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("prog"), true))
		handle_return(HTML_DATA_MISSING);
	uint16_t prog = strtoul(tmp_buffer, NULL, 0); // Program nr

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("zone"), true))
		handle_return(HTML_DATA_MISSING);
	uint16_t zone = strtoul(tmp_buffer, NULL, 0); // Zone

	char name[30] = {0};
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("name"), true))
		strncpy(name, tmp_buffer, sizeof(name)-1);

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("maxrun"), true))
		handle_return(HTML_DATA_MISSING);
	ulong maxRuntime = strtoul(tmp_buffer, NULL, 0); // Zone

	uint8_t prio = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("prio"), true))
		prio = strtoul(tmp_buffer, NULL, 0); // prio

	//type-dependend parameters:
	//type = MIN/MAX of sensor value:
	double value1 = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("value1"), true))
		value1 = atof(tmp_buffer); // Value 1

	double value2 = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("value2"), true))
		value2 = atof(tmp_buffer); // Value 2

	//type = SENSOR12
	uint16_t sensor12 = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("sensor12"), true))
		sensor12 = strtoul(tmp_buffer, NULL, 0);
	bool invers = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("invers"), true))
		invers = strtoul(tmp_buffer, NULL, 0) > 0;

	//type = AND/OR/XOR:
	uint16_t monitor1 = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("monitor1"), true))
		monitor1 = strtoul(tmp_buffer, NULL, 0);
	uint16_t monitor2 = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("monitor2"), true))
		monitor2 = strtoul(tmp_buffer, NULL, 0);
	uint16_t monitor3 = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("monitor3"), true))
		monitor3 = strtoul(tmp_buffer, NULL, 0);
	uint16_t monitor4 = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("monitor4"), true))
		monitor4 = strtoul(tmp_buffer, NULL, 0);

	bool invers1 = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("invers1"), true))
		invers1 = strtoul(tmp_buffer, NULL, 0) > 0;
	bool invers2 = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("invers2"), true))
		invers2 = strtoul(tmp_buffer, NULL, 0) > 0;
	bool invers3 = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("invers3"), true))
		invers3 = strtoul(tmp_buffer, NULL, 0) > 0;
	bool invers4 = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("invers4"), true))
		invers4 = strtoul(tmp_buffer, NULL, 0) > 0;

	//type = NOT / SET_SENSOR12 / SET_MASTER
	uint16_t monitor = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("monitor"), true))
		monitor = strtoul(tmp_buffer, NULL, 0);

	//type = SET_MASTER: which master's bindings are redirected (1|2)
	uint8_t master = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("master"), true))
		master = strtoul(tmp_buffer, NULL, 0);

	//type = TIME
	uint16_t time_from = 0;
	uint16_t time_to = 2400;
	uint8_t wdays = 0xFF;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("from"), true)) { //Format: HHMM or HH:MM
		if (!parse_hhmm(tmp_buffer, &time_from)) handle_return(HTML_DATA_FORMATERROR);
	}
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("to"), true)) { //Format: HHMM or HH:MM
		if (!parse_hhmm(tmp_buffer, &time_to)) handle_return(HTML_DATA_FORMATERROR);
	}
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("wdays"), true)) //0=Monday
		wdays = strtoul(tmp_buffer, NULL, 0);

	//type = REMOTE ip
	uint16_t rmonitor = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("rmonitor"), true))
		rmonitor = strtoul(tmp_buffer, NULL, 0);
	uint32_t ip = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("ip"), true))
		ip = strtoul(tmp_buffer, NULL, 0);
	uint16_t port = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("port"), true))
		port = strtoul(tmp_buffer, NULL, 0);

	ulong reset_seconds = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("rs"), true))
		reset_seconds = strtoul(tmp_buffer, NULL, 0);

	uint8_t output_mode = 0; // MONITOR_OUTPUT_STARTSTOP
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("om"), true))
		output_mode = strtoul(tmp_buffer, NULL, 0);

	ulong stale_timeout = 0; // 0 = disabled (keep last state)
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("stt"), true))
		stale_timeout = strtoul(tmp_buffer, NULL, 0);
	uint8_t failsafe_active = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("fsa"), true))
		failsafe_active = strtoul(tmp_buffer, NULL, 0) > 0;

	uint order = 0; // 0 = keep existing / sort by nr
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("order"), true))
		order = strtoul(tmp_buffer, NULL, 0);

	uint8_t show = 1; // 1 = show on main page (default), 0 = hidden
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("show"), true))
		show = strtoul(tmp_buffer, NULL, 0) > 0;

	Monitor_Union_t m;
	if (!monitor_union_build(m, type, value1, value2, sensor12, invers,
	                         monitor1, monitor2, monitor3, monitor4, invers1, invers2, invers3, invers4,
	                         monitor, time_from, time_to, wdays, rmonitor, ip, port, master)) {
		handle_return(HTML_DATA_FORMATERROR);
	}
	int ret = monitor_define(nr, type, sensor, prog, zone, m, name, maxRuntime, prio, reset_seconds, output_mode, stale_timeout, failsafe_active, order, show);
	ret = ret == HTTP_RQT_SUCCESS ? HTML_SUCCESS :
	      (ret == HTTP_RQT_NOT_ENOUGH_SPACE ? HTML_NOT_ENOUGH_SPACE : HTML_DATA_MISSING);
	handle_return(ret);
}

/**
 * od
 * Persist the display order of sensors / monitors / program adjustments on the
 * device so it survives reloads, browser changes and power cycles (#295).
 * Params:
 *   t = section: 's'=sensors, 'm'=monitors, 'p'=program adjustments
 *   o = comma-separated list of entry numbers (nr) in the desired display order
 * A 1-based order index is stored per entry and the affected section is saved
 * exactly once (keeps flash writes minimal).
 */
void server_config_order(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("t"), true))
		handle_return(HTML_DATA_MISSING);
	char section = tmp_buffer[0];
	if (section != 's' && section != 'm' && section != 'p')
		handle_return(HTML_DATA_FORMATERROR);

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("o"), true))
		handle_return(HTML_DATA_MISSING);

	// Parse the comma-separated nr list and assign a 1-based order to each entry.
	uint pos = 0;
	char *saveptr = NULL;
	char *tok = strtok_r(tmp_buffer, ",", &saveptr);
	while (tok) {
		uint nr = strtoul(tok, NULL, 0);
		if (nr) {
			pos++;
			if (section == 's') { SensorBase *s = sensor_by_nr(nr); if (s) s->order = pos; }
			else if (section == 'm') { Monitor_t *mon = monitor_by_nr(nr); if (mon) mon->order = pos; }
			else { ProgSensorAdjust *pa = prog_adjust_by_nr(nr); if (pa) pa->order = pos; }
		}
		tok = strtok_r(NULL, ",", &saveptr);
	}

	if (section == 's') sensor_save();
	else if (section == 'm') monitor_save();
	else prog_adjust_save();

	handle_return(HTML_SUCCESS);
}

#if defined(ARDUINO) || defined(USE_OTF)
/** Emit a string into bfill with JSON escaping for monitor config output. */
static void bfill_emit_json_escaped_monitor_name(const char* s) {
	if (!s) return;
	while (*s) {
		char c = *s++;
		switch (c) {
			case '"':  bfill.append("\\\"", 2); break;
			case '\\': bfill.append("\\\\", 2); break;
			case '\n': bfill.append("\\n", 2); break;
			case '\r': bfill.append("\\r", 2); break;
			case '\t': bfill.append("\\t", 2); break;
			default:
				if ((unsigned char)c < 0x20) break;
				bfill.append(&c, 1);
				break;
		}
	}
}

void monitorconfig_json(Monitor_t *mon) {
	bfill.emit_p(PSTR("{\"nr\":$D,\"type\":$D,\"sensor\":$D,\"prog\":$D,\"zone\":$D,\"name\":\""),
				mon->nr,
				mon->type,
				mon->sensor,
				mon->prog,
				mon->zone);
	// Emit the name JSON-escaped so special characters (backslash, quote, …) do
	// not produce invalid JSON that breaks the UI/app monitor list (#263).
	bfill_emit_json_escaped_monitor_name(mon->getName());
	bfill.emit_p(PSTR("\",\"maxrun\":$L,\"prio\":$D,\"active\":$D,\"time\":$L,\"rs\":$L,\"ts\":$L,\"om\":$D,\"stt\":$L,\"fsa\":$D,\"order\":$D,\"show\":$D,"),
				mon->maxRuntime,
				mon->prio,
				mon->active,
				mon->time,
				mon->reset_seconds,
			    mon->reset_time? mon->reset_time-os.now_tz():0,
				mon->output_mode,
				mon->stale_timeout,
				mon->failsafe_active,
				mon->order,
				mon->show);

	switch(mon->type) {
		case MONITOR_MIN:
		case MONITOR_MAX:
			bfill.emit_p(PSTR("\"value1\":$E,\"value2\":$E}"),
				isnan(mon->m.minmax.value1)?0:mon->m.minmax.value1,
				isnan(mon->m.minmax.value2)?0:mon->m.minmax.value2);
			break;
		case MONITOR_SENSOR12:
			bfill.emit_p(PSTR("\"sensor12\":$D,\"invers\":$D}"),
				mon->m.sensor12.sensor12,
				mon->m.sensor12.invers);
			break;
		case MONITOR_SET_SENSOR12:
			bfill.emit_p(PSTR("\"monitor\":$D,\"sensor12\":$D}"),
				mon->m.set_sensor12.monitor,
				mon->m.set_sensor12.sensor12);
			break;
		case MONITOR_SET_MASTER:
			bfill.emit_p(PSTR("\"monitor\":$D,\"master\":$D}"),
				mon->m.set_master.monitor,
				mon->m.set_master.master);
			break;
		case MONITOR_AND:
		case MONITOR_OR:
		case MONITOR_XOR:
			bfill.emit_p(PSTR("\"monitor1\":$D,\"monitor2\":$D,\"monitor3\":$D,\"monitor4\":$D,\"invers1\":$D,\"invers2\":$D,\"invers3\":$D,\"invers4\":$D}"),
				mon->m.andorxor.monitor1, mon->m.andorxor.monitor2, mon->m.andorxor.monitor3, mon->m.andorxor.monitor4,
				mon->m.andorxor.invers1, mon->m.andorxor.invers2,  mon->m.andorxor.invers3,  mon->m.andorxor.invers4);
			break;
		case MONITOR_NOT:
			bfill.emit_p(PSTR("\"monitor\":$D}"),
				mon->m.mnot.monitor);
			break;
		case MONITOR_TIME:
			bfill.emit_p(PSTR("\"from\":$D,\"to\":$D,\"wdays\":$D}"), mon->m.mtime.time_from, mon->m.mtime.time_to, mon->m.mtime.weekdays);
			break;
		case MONITOR_REMOTE:
			bfill.emit_p(PSTR("\"rmonitor\":$D,\"ip\":$L,\"port\":$D}"),
				mon->m.remote.rmonitor,
				mon->m.remote.ip,
				mon->m.remote.port);
			break;

	}
}

void monitorconfig_json(OTF_PARAMS_DEF) {
	bool first = true;
	for (auto it = monitor_iterate_begin(); ; ) {
		Monitor_t *mon = monitor_iterate_next(it);
		if (!mon) break;

		if (!first) bfill.emit_p(PSTR(","));
		first = false;
		monitorconfig_json(mon);
		send_packet(OTF_PARAMS);
	}
}
#endif  // defined(ARDUINO) || defined(USE_OTF)

/**
 * ml
 * list monitors
 */
void server_monitor_list(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	//DEBUG_PRINTLN(F("server_monitor_list"));

	uint nr = 0;
	int prog = -1;
	uint sensor_nr = 0;

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("nr"), true))
		nr = strtoul(tmp_buffer, NULL, 0);

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("prog"), true))
		prog = strtoul(tmp_buffer, NULL, 0);

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("sensor"), true))
		 sensor_nr = strtoul(tmp_buffer, NULL, 0);

	// as the log data can be large, we will use ESP8266's sendContent function to
	// send multiple packets of data, instead of the standard way of using send().
	rewind_ether_buffer();
	print_header(OTF_PARAMS);

	bfill.emit_p(PSTR("{\"monitors\": ["));
	bool first = true;

	for (auto it = monitor_iterate_begin(); ; ) {
		Monitor_t *mon = monitor_iterate_next(it);
		if (!mon) break;

		if (nr > 0 && mon->nr != nr)
			continue;
		if (prog >= 0 && mon->prog != (uint)prog)
			continue;
		if (sensor_nr > 0 && mon->sensor != sensor_nr)
			continue;

		if (!first)
			bfill.emit_p(PSTR(","));
		first = false;
		monitorconfig_json(mon);
		send_packet(OTF_PARAMS);
	}
	bfill.emit_p(PSTR("]}"));
	handle_return(HTML_OK);
}



/**
 * nl
 * Notification event log (for the mobile app to poll and display as push/local
 * notifications). Returns the most recent events, optionally only those with an
 * id greater than `after`.
 * GET /nl?pw=xxx[&after=N][&max=M]
 * Response: {"last":<highest id>,"events":[{"id":N,"t":<localtime>,"type":T,"prio":P,"text":"..."}]}
 */
void server_notification_log(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	uint32_t after = 0;
	uint32_t maxn = NOTIF_LOG_MAXSIZE;

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("after"), true))
		after = strtoul(tmp_buffer, NULL, 0);
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("max"), true)) {
		maxn = strtoul(tmp_buffer, NULL, 0);
		if (maxn == 0 || maxn > NOTIF_LOG_MAXSIZE) maxn = NOTIF_LOG_MAXSIZE;
	}

	rewind_ether_buffer();
	print_header(OTF_PARAMS);

	bfill.emit_p(PSTR("{\"last\":$D,\"events\":["), (int)notif_log_lastid());

	uint8_t total = notif_log_count();
	// Determine how many of the newest records to emit (bounded by maxn).
	uint32_t emitted = 0;
	bool first = true;
	char text[TMP_BUFFER_SIZE];
	for (uint8_t i = 0; i < total; i++) {
		const NotifLogRecord *rec = notif_log_at(i);
		if (!rec) continue;
		if (rec->id <= after) continue;
		// Respect the max limit by only keeping the newest maxn records.
		if ((total - i) > maxn) continue;
		if (emitted >= maxn) break;

		notif_render_text(rec->type, rec->lval, rec->fval, rec->bval, text, sizeof(text));

		if (!first) bfill.emit_p(PSTR(","));
		first = false;
		bfill.emit_p(PSTR("{\"id\":$D,\"t\":$L,\"type\":$L,\"prio\":$D,\"text\":\""),
			(int)rec->id, (uint32_t)rec->time, (uint32_t)rec->type, (int)notif_priority(rec->type));
		bfill_emit_json_escaped_monitor_name(text);
		bfill.emit_p(PSTR("\"}"));
		emitted++;
		send_packet(OTF_PARAMS);
	}
	bfill.emit_p(PSTR("]}"));
	handle_return(HTML_OK);
}



/**
 * sb
 * define a program adjustment
*/
void server_sensorprog_config(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	//DEBUG_PRINTLN(F("server_sensorprog_config"));

	// Build JSON object from request parameters
	ArduinoJson::JsonDocument doc;
	ArduinoJson::JsonObject obj = doc.to<ArduinoJson::JsonObject>();

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("nr"), true))
		handle_return(HTML_DATA_MISSING);
	uint nr = strtoul(tmp_buffer, NULL, 0);
	if (nr == 0)
		handle_return(HTML_DATA_MISSING);
	obj["nr"] = nr;

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("type"), true))
		handle_return(HTML_DATA_MISSING);
	uint type = strtoul(tmp_buffer, NULL, 0);
	obj["type"] = type;

	if (type == 0) {
		// Delete request
		prog_adjust_delete(nr);
		handle_return(HTML_SUCCESS);
	}

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("sensor"), true))
		handle_return(HTML_DATA_MISSING);
	obj["sensor"] = strtoul(tmp_buffer, NULL, 0);

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("prog"), true))
		handle_return(HTML_DATA_MISSING);
	obj["prog"] = strtoul(tmp_buffer, NULL, 0);

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("factor1"), true))
		handle_return(HTML_DATA_MISSING);
	obj["factor1"] = atof(tmp_buffer);

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("factor2"), true))
		handle_return(HTML_DATA_MISSING);
	obj["factor2"] = atof(tmp_buffer);

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("min"), true))
		handle_return(HTML_DATA_MISSING);
	obj["min"] = atof(tmp_buffer);

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("max"), true))
		handle_return(HTML_DATA_MISSING);
	obj["max"] = atof(tmp_buffer);

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("stale_timeout"), true))
		obj["stale_timeout"] = strtoul(tmp_buffer, NULL, 0);
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("stale_policy"), true))
		obj["stale_policy"] = strtoul(tmp_buffer, NULL, 0);
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("stale_fallback"), true))
		obj["stale_fallback"] = atof(tmp_buffer);

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("name"), true))
		obj["name"] = tmp_buffer;

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("order"), true))
		obj["order"] = strtoul(tmp_buffer, NULL, 0);

	// points=x0,y0,x1,y1,... (PROG_PIECEWISE curve, nondecreasing x, y = factor)
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("points"), true)) {
		SensorPoint_t pts[SENSOR_MAX_POINTS];
		uint8_t n = 0;
		if (!compat_parse_points(tmp_buffer, pts, n, true)) handle_return(HTML_DATA_FORMATERROR);
		if (type == PROG_PIECEWISE && n < 2) handle_return(HTML_DATA_MISSING);
		ArduinoJson::JsonArray arr = obj["points"].to<ArduinoJson::JsonArray>();
		for (uint8_t i = 0; i < n; i++) {
			ArduinoJson::JsonArray pt = arr.add<ArduinoJson::JsonArray>();
			pt.add(pts[i].x);
			pt.add(pts[i].y);
		}
	} else if (type == PROG_PIECEWISE) {
		handle_return(HTML_DATA_MISSING);
	}

	int ret = prog_adjust_define(obj);
	ret = ret == HTTP_RQT_SUCCESS ? HTML_SUCCESS :
	      (ret == HTTP_RQT_NOT_ENOUGH_SPACE ? HTML_NOT_ENOUGH_SPACE : HTML_DATA_MISSING);
	handle_return(ret);
}

void progconfig_json(ProgSensorAdjust *p, double current) {
	ArduinoJson::JsonDocument doc;
	ArduinoJson::JsonObject obj = doc.to<ArduinoJson::JsonObject>();

	// Use toJson() method to serialize all fields
	p->toJson(obj);

	// Add calculated current value
	obj["current"] = current;
	obj["stale"] = prog_adjust_is_stale(p) ? 1 : 0;
	obj["fallback"] = prog_adjust_uses_fallback(p) ? 1 : 0;

	// Serialize to string and emit
	String jsonStr;
	ArduinoJson::serializeJson(doc, jsonStr);
	bfill.emit_p(PSTR("$S"), jsonStr.c_str());
}

void progconfig_json(OTF_PARAMS_DEF) {
	bool first = true;
	for (auto it = prog_adjust_iterate_begin(); ; ) {
		ProgSensorAdjust *p = prog_adjust_iterate_next(it);
		if (!p) break;

		double current = calc_sensor_watering_by_nr(p->nr);

		if (!first) bfill.emit_p(PSTR(","));
		first = false;

		progconfig_json(p, current);
		send_packet(OTF_PARAMS);
	}
}

/**
 * se
 * define a program adjustment
*/
void server_sensorprog_list(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	//DEBUG_PRINTLN(F("server_sensorprog_list"));

	uint nr = 0;
	int prog = -1;
	uint sensor_nr = 0;

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("nr"), true))
		nr = strtoul(tmp_buffer, NULL, 0);

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("prog"), true))
		prog = strtoul(tmp_buffer, NULL, 0);

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("sensor"), true))
		 sensor_nr = strtoul(tmp_buffer, NULL, 0);

	// as the log data can be large, we will use ESP8266's sendContent function to
	// send multiple packets of data, instead of the standard way of using send().
	rewind_ether_buffer();
	print_header(OTF_PARAMS);

	uint count = 0;
	for (auto it = prog_adjust_iterate_begin(); ; ) {
		ProgSensorAdjust *p = prog_adjust_iterate_next(it);
		if (!p) break;

		if (nr > 0 && p->nr != nr)
			continue;
		if (prog >= 0 && p->prog != (uint)prog)
			continue;
		if (sensor_nr > 0 && p->sensor != sensor_nr)
			continue;
		count++;
	}

	bfill.emit_p(PSTR("{\"count\": $D,"), count);

	bfill.emit_p(PSTR("\"progAdjust\": ["));
	bool first = true;

	for (auto it = prog_adjust_iterate_begin(); ; ) {
		ProgSensorAdjust *p = prog_adjust_iterate_next(it);
		if (!p) break;

		if (nr > 0 && p->nr != nr)
			continue;
		if (prog >= 0 && p->prog != (uint)prog)
			continue;
		if (sensor_nr > 0 && p->sensor != sensor_nr)
			continue;

		double current = calc_sensor_watering_by_nr(p->nr);

		if (!first)
			bfill.emit_p(PSTR(","));
		first = false;
		progconfig_json(p, current);
		send_packet(OTF_PARAMS);
	}
	bfill.emit_p(PSTR("]}"));
	handle_return(HTML_OK);
}

static const int sensor_types[] PROGMEM = {
	SENSOR_SMT100_MOIS,
	SENSOR_SMT100_TEMP,
	SENSOR_SMT100_PMTY,
	SENSOR_SUBSTRATE_VWC,
	SENSOR_TH100_MOIS,
	SENSOR_TH100_TEMP,
	SENSOR_MODBUS_RTU,
#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
	SENSOR_ZIGBEE,
#endif
#if defined(ESP32)
	SENSOR_BLE,
#endif
	SENSOR_FLOW_PULSE,
#if defined(ESP8266) || defined(ESP32)
	SENSOR_ANALOG_EXTENSION_BOARD,
	SENSOR_ANALOG_EXTENSION_BOARD_P,
	SENSOR_SMT50_MOIS,
	SENSOR_SMT50_TEMP,
	SENSOR_SMT100_ANALOG_MOIS,
	SENSOR_SMT100_ANALOG_TEMP,
	SENSOR_VH400,
	SENSOR_THERM200,
	SENSOR_AQUAPLUMB,
	SENSOR_USERDEF,
	SENSOR_ANALOG_PIECEWISE,
#endif
#if defined ADS1115||PCF8591
	SENSOR_OSPI_ANALOG,
	SENSOR_OSPI_ANALOG_P,
	SENSOR_OSPI_ANALOG_SMT50_MOIS,
	SENSOR_OSPI_ANALOG_SMT50_TEMP,
#endif
#if defined (OSPI) || defined(ESP32)
	SENSOR_INTERNAL_TEMP,
#endif
	SENSOR_ONBOARD_DIGITAL,

#if defined(ESP8266) || defined(ESP32) || defined(OSPI)
    SENSOR_FYTA_MOISTURE,
    SENSOR_FYTA_TEMPERATURE,
#endif
#if defined(ESP32) || defined(OSPI)
	SENSOR_GARDENA_MOISTURE,
	SENSOR_GARDENA_TEMPERATURE,
#endif
	SENSOR_MQTT,
	SENSOR_REMOTE_JSON,
	SENSOR_REMOTE,
	SENSOR_WEATHER_TEMP_F,
	SENSOR_WEATHER_TEMP_C,
	SENSOR_WEATHER_HUM,
	SENSOR_WEATHER_PRECIP_IN,
	SENSOR_WEATHER_PRECIP_MM,
	SENSOR_WEATHER_WIND_MPH,
	SENSOR_WEATHER_WIND_KMH,
	SENSOR_WEATHER_ETO,
	SENSOR_WEATHER_RADIATION,
	SENSOR_GROUP_MIN,
	SENSOR_GROUP_MAX,
	SENSOR_GROUP_AVG,
	SENSOR_GROUP_SUM,
	SENSOR_GROUP_MEDIAN,
	SENSOR_GROUP_RANGE,
#if defined(ESP8266) || defined(ESP32)
	SENSOR_FREE_MEMORY,
	SENSOR_FREE_STORE,
#endif
};

// Sensor names as one PROGMEM blob ('\0'-separated, same order and #if guards
// as sensor_types[]). Keeps ~1.3 KB of literals plus the pointer table out of
// DRAM on ESP8266. Read with sensor_name_at().
static const char sensor_names_p[] PROGMEM =
	"Truebner SMT100 RS485 Modbus, moisture mode\0"
	"Truebner SMT100 RS485 Modbus, temperature mode\0"
	"Truebner SMT100 RS485 Modbus, permittivity mode\0"
	"Substrate moisture from permittivity\0"
	"Truebner TH100 RS485 Modbus, humidity mode\0"
	"Truebner TH100 RS485 Modbus, temperature mode\0"
	"RS485/MODBUS RTU generic sensor / water meter\0"
#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
	"Zigbee sensor\0"
#endif
#if defined(ESP32)
	"BLE sensor\0"
#endif
	"Integrated pulse water meter\0"
 #if defined(ESP8266) || defined(ESP32)
	"ASB - voltage mode 0..5V\0"
	"ASB - 0..3.3V to 0..100%\0"
	"ASB - SMT50 moisture mode\0"
	"ASB - SMT50 temperature mode\0"
	"ASB - SMT100-analog moisture mode\0"
	"ASB - SMT100-analog temperature mode\0"
	"ASB - Vegetronix VH400\0"
	"ASB - Vegetronix THERM200\0"
	"ASB - Vegetronix AquaPlumb\0"
	"ASB - user defined sensor\0"
	"ASB - piecewise linear curve\0"
#endif
#if defined ADS1115||PCF8591
	"OSPi analog input - voltage mode 0..3.3V\0"
	"OSPi analog input - 0.3.3V to 0..100%\0"
	"OSPi analog input - SMT50 moisture mode\0"
	"OSPi analog input - SMT50 temperature mode\0"
#endif
#if defined(OSPI)
	"Internal Raspbery Pi temperature\0"
#endif
#if defined(ESP32)
	"Internal ESP32 temperature\0"
#endif
	"Onboard digital input SN1/SN2\0"
#if defined(ESP8266) || defined(ESP32) || defined(OSPI)
	"FYTA moisture sensor\0"
	"FYTA temperature sensor\0"
#endif
#if defined(ESP32) || defined(OSPI)
	"Gardena moisture sensor\0"
	"Gardena temperature sensor\0"
#endif
	"MQTT subscription\0"
	"Remote JSON Data\0"
	"Remote opensprinkler sensor\0"
	"Weather data - temperature (°F)\0"
	"Weather data - temperature (°C)\0"
	"Weather data - humidity (%)\0"
	"Weather data - precip (inch)\0"
	"Weather data - precip (mm)\0"
	"Weather data - wind (mph)\0"
	"Weather data - wind (kmh)\0"
	"Weather data - ETO\0"
	"Weather data - radiation\0"
	"Sensor group with min value\0"
	"Sensor group with max value\0"
	"Sensor group with avg value\0"
	"Sensor group with sum value\0"
	"Sensor group with median value\0"
	"Sensor group with range (max-min) value\0"
#if defined(ESP8266) || defined(ESP32)
	"Free Memory\0"
	"Free Storage\0"
#endif
	;

/** Copy the i-th sensor name (index into sensor_types[]) from PROGMEM into buf. */
static const char* sensor_name_at(uint idx, char *buf, size_t len) {
	PGM_P p = sensor_names_p;
	for (uint i = 0; i < idx; i++) {
		size_t l = strlen_P(p);
		if (l == 0) break;
		p += l + 1;
	}
	strncpy_P(buf, p, len - 1);
	buf[len - 1] = 0;
	return buf;
}

// Tracks whether free_tmp_memory() actually released resources
static bool _memory_freed_for_op = false;

// Returns the size of the largest contiguous free heap block (fragmentation indicator)
static size_t get_max_free_block() {
#if defined(ESP8266)
	return (size_t)ESP.getMaxFreeBlockSize();
#elif defined(ESP32)
	return (size_t)ESP.getMaxAllocHeap();
#else
	return SIZE_MAX;
#endif
}

bool free_tmp_memory(size_t needed) {
#if defined(ESP8266) || defined(ESP32)
	size_t free_heap = freeMemory();
	size_t max_block = get_max_free_block();

	// Already enough: total free and largest contiguous block both cover needed
	// Note: require max_block >= needed * 0.75 (75% contiguous) to avoid fragmentation
	// issues during TCP buffer allocation. This prevents heap corruption when maxblock
	// is smaller than peak allocation needs during response serialization + transmission.
	if (free_heap >= needed && max_block >= (needed * 3 / 4)) {
		return true;
	}

	DEBUG_PRINTF("[MEM] Freeing: need=%u, free=%u, maxblock=%u\n",
	             (unsigned)needed, (unsigned)free_heap, (unsigned)max_block);

	// Suspend MQTT and InfluxDB to reclaim their heap
	if (OSMqtt::enabled()) {
		OSMqtt::suspend();
	}
	os.influxdb.suspend();

#if defined(ESP8266)
	// Save and release sensor subsystem (significant heap savings on ESP8266)
	sensor_save_all();
	sensor_api_free();
#endif

	_memory_freed_for_op = true;

	// Let the heap consolidator run
	delay(10);

	free_heap = freeMemory();
	max_block = get_max_free_block();
	bool ok = (free_heap >= needed && max_block >= (needed * 3 / 4));
	DEBUG_PRINTF("[MEM] After free: free=%u, maxblock=%u -> %s\n",
	             (unsigned)free_heap, (unsigned)max_block, ok ? "ok" : "insufficient");
	return ok;
#else
	(void)needed;
	return true;
#endif
}

void restore_tmp_memory(size_t needed) {
	(void)needed;  // parameter kept for API symmetry; release guard is the static flag
#if defined(ESP8266) || defined(ESP32)
	if (!_memory_freed_for_op) return;
	_memory_freed_for_op = false;

#if defined(ESP8266)
	// Restore sensor subsystem
	sensor_api_init(false);
#endif

	// Re-enable MQTT and InfluxDB
	OSMqtt::resume();
	os.influxdb.resume();

	DEBUG_PRINTF("[MEM] Restored: free=%u\n", (unsigned)freeMemory());
#endif
}

// Lightweight variant for read-only endpoints (/sl): only frees the MQTT client
// heap (~7 KB on ESP8266) under memory pressure. Unlike free_tmp_memory() it does
// NOT save+release the sensor subsystem, so there is no flash I/O or sensor
// re-init cost per request. InfluxDB is stateless (holds no heap) and needs no
// suspend. Returns true if MQTT was suspended (caller must restore it).
bool free_tmp_memory_light() {
#if defined(ESP8266)
	if (freeMemory() >= 8192) return false;
	if (!OSMqtt::enabled()) return false;
	OSMqtt::suspend();
	delay(5);
	yield();
	return true;
#else
	return false;
#endif
}

void restore_tmp_memory_light(bool was_suspended) {
#if defined(ESP8266)
	if (was_suspended) OSMqtt::resume();
#else
	(void)was_suspended;
#endif
}

/**
 * sf
 * List supported sensor types
 **/
void server_sensor_types(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	DEBUG_PRINTLN(F("server_sensor_types"));

	// as the log data can be large, we will use ESP8266's sendContent function to
	// send multiple packets of data, instead of the standard way of using send().
	rewind_ether_buffer();
	print_header(OTF_PARAMS);

	int count = 0;
	for (uint i = 0; i < sizeof(sensor_types)/sizeof(int); i++)
	{
		int type = pgm_read_dword(&sensor_types[i]);
		if (sensor_type_supported(type))
			count++;
	}

	bfill.emit_p(PSTR("{\"count\":$D,\"detected\":$D,\"sensorTypes\":["), count, get_asb_detected_boards());

	char namebuf[64];
	for (uint i = 0; i < sizeof(sensor_types)/sizeof(int); i++)
	{
		int type = pgm_read_dword(&sensor_types[i]);
		if (!sensor_type_supported(type))
			continue;
		if (i > 0)
			bfill.emit_p(PSTR(","));
		unsigned char unitid = getSensorUnitId(type);
		bfill.emit_p(PSTR("{\"type\":$D,\"name\":\"$S\",\"unit\":\"$S\",\"unitid\":$D}"),
			type, sensor_name_at(i, namebuf, sizeof(namebuf)), getSensorUnit(unitid), unitid);
		send_packet(OTF_PARAMS);
	}
	bfill.emit_p(PSTR("]}"));

	handle_return(HTML_OK);
}

/**
 * jw
 * Monthly water usage data
 * Command: /jw
 * Returns JSON: {"pr":pulse_rate_100, "pd":pulse_divisor, "curr":{"ym":X,"flow":X}, "records":[{"ym":X,"flow":X},...]}
 * If the optional `mwater` parameter is present, restore that payload instead.
 */
void server_json_water(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("mwater"), true)) {
		urlDecodeAndUnescape(tmp_buffer);
		JsonDocument doc;
		DeserializationError error = deserializeJson(doc, tmp_buffer);
		if (error || !doc.is<JsonObject>()) {
			handle_return(HTML_DATA_MISSING);
		}

		JsonObject obj = doc.as<JsonObject>();
		JsonObject curr = obj["curr"] | JsonObject();
		JsonArray records = obj["records"] | JsonArray();
		const uint16_t MIN_VALID_YM = (uint16_t)(2020U * 12U);

		memset(&os.mwdata, 0, sizeof(os.mwdata));
		os.mwdata.curr_ym = curr["ym"] | 0;
		os.mwdata.curr_flow = curr["flow"] | 0;
		if (os.mwdata.curr_ym != 0 && os.mwdata.curr_ym < MIN_VALID_YM) {
			os.mwdata.curr_ym = 0;
		}

		uint8_t n = 0;
		for (JsonVariantConst rec : records) {
			if (n >= MONTHLY_WATER_NMONTHS) break;
			uint16_t ym = rec["ym"] | 0;
			if (ym < MIN_VALID_YM) continue;
			os.mwdata.records[n].ym = ym;
			os.mwdata.records[n].flow_count = rec["flow"] | 0;
			n++;
		}
		os.mwdata.nrecords = n;
		os.mwdata_save();
		bfill.emit_p(PSTR("{\"result\":1}"));
		handle_return(HTML_OK);
	}

	bfill.emit_p(PSTR("{\"pr\":$D,\"pd\":$D,\"curr\":{\"ym\":$D,\"flow\":$L},\"records\":["),
		os.get_flow_pulse_rate_100(), os.get_flow_pulse_divisor(), os.mwdata.curr_ym, (unsigned long)os.mwdata.curr_flow);

	for(uint8_t i = 0; i < os.mwdata.nrecords; i++) {
		if(i) bfill.emit_p(PSTR(","));
		bfill.emit_p(PSTR("{\"ym\":$D,\"flow\":$L}"),
			os.mwdata.records[i].ym, (unsigned long)os.mwdata.records[i].flow_count);
	}
	bfill.emit_p(PSTR("]}"));

	handle_return(HTML_OK);
}

/**
 * du
 * system resources status
 **/
void server_usage(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	DEBUG_PRINTLN(F("server_usage"));

	// as the log data can be large, we will use ESP8266's sendContent function to
	// send multiple packets of data, instead of the standard way of using send().
	rewind_ether_buffer();
	print_header(OTF_PARAMS);

extern uint32_t ping_ok;

#if defined(ESP8266)

	struct FSInfo fsinfo;

	boolean ok = LittleFS.info(fsinfo);

	bfill.emit_p(PSTR("{\"status\":$D,\"freeMemory\":$D,\"totalBytes\":$D,\"usedBytes\":$D,\"freeBytes\":$D,\"blockSize\":$D,\"pageSize\":$D,\"maxOpenFiles\":$D,\"maxPathLength\":$D,\"pingok\":$D,\"mqtt\":$D,\"ifttt\":$L"),
		ok,
		freeMemory(),
		fsinfo.totalBytes,
		fsinfo.usedBytes,
		fsinfo.totalBytes-fsinfo.usedBytes,
		fsinfo.blockSize,
		fsinfo.pageSize,
		fsinfo.maxOpenFiles,
		fsinfo.maxPathLength,
		ping_ok,
		os.mqtt.connected(),
		(unsigned long)get_notif_enabled());
#elif defined(ESP32)
	bfill.emit_p(PSTR("{\"status\":$D,\"freeMemory\":$D,\"totalBytes\":$D,\"usedBytes\":$D,\"freeBytes\":$D,\"pingok\":$D,\"mqtt\":$D,\"ifttt\":$L"),
		1,
		freeMemory(),
		(int)fs_total_bytes(),
		(int)fs_used_bytes(),
		(int)fs_free_bytes(),
		ping_ok,
		os.mqtt.connected(),
		(unsigned long)get_notif_enabled());
#else
	bfill.emit_p(PSTR("{\"status\":$D,\"mqtt\":$D,\"ifttt\":$L"), 1, os.mqtt.connected(), (unsigned long)get_notif_enabled());

#endif

	bfill.emit_p(PSTR(",\"logfiles\":{\"l01\":$D,\"l02\":$D,\"l11\":$D,\"l12\":$D,\"l21\":$D,\"l22\":$D}"),
		file_size(SENSORLOG_FILENAME1) / sizeof(SensorLog_t),
		file_size(SENSORLOG_FILENAME2) / sizeof(SensorLog_t),
		file_size(SENSORLOG_FILENAME_WEEK1) / sizeof(SensorLog_t),
		file_size(SENSORLOG_FILENAME_WEEK2) / sizeof(SensorLog_t),
		file_size(SENSORLOG_FILENAME_MONTH1) / sizeof(SensorLog_t),
		file_size(SENSORLOG_FILENAME_MONTH2) / sizeof(SensorLog_t));

	bfill.emit_p(PSTR("}"));


	handle_return(HTML_OK);
}

/**
 * sd
 * Program calc
 **/
void server_sensorprog_calc(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	DEBUG_PRINTLN(F("server_sensorprog_calc"));
	//uint nr or uint prog

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("nr"), true)) {
		uint nr = strtoul(tmp_buffer, NULL, 0); // Adjustment nr
		double adj = calc_sensor_watering_by_nr(nr);
		bfill.emit_p(PSTR("{\"adjustment\":$E}"), adj);
		handle_return(HTML_OK);
	}

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("prog"), true)) {
		uint prog = strtoul(tmp_buffer, NULL, 0); // Adjustment nr
    	double adj = calc_sensor_watering(prog);
		bfill.emit_p(PSTR("{\"adjustment\":$E}"), adj);
		handle_return(HTML_OK);
	}

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("type"), true))
		handle_return(HTML_DATA_MISSING);
	uint type = strtoul(tmp_buffer, NULL, 0); // Adjustment type
	if (type == 0) {
		handle_return(HTML_DATA_MISSING);
	}

	//methods for visual calculation:
	ProgSensorAdjust progAdj;
	progAdj.type = type;

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("sensor"), true))
		handle_return(HTML_DATA_MISSING);
	progAdj.sensor = strtoul(tmp_buffer, NULL, 0);
	SensorBase *sensor = sensor_by_nr(progAdj.sensor); // Sensor nr
	if (!sensor)
		handle_return(HTML_DATA_MISSING);

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("factor1"), true))
		handle_return(HTML_DATA_MISSING);
	progAdj.factor1 = atof(tmp_buffer); // Factor 1

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("factor2"), true))
		handle_return(HTML_DATA_MISSING);
	progAdj.factor2 = atof(tmp_buffer); // Factor 2

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("min"), true))
		handle_return(HTML_DATA_MISSING);
	progAdj.min = atof(tmp_buffer); // Min value

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("max"), true))
		handle_return(HTML_DATA_MISSING);
	progAdj.max = atof(tmp_buffer); // Max value

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("points"), true)) {
		SensorPoint_t pts[SENSOR_MAX_POINTS];
		uint8_t n = 0;
		if (!compat_parse_points(tmp_buffer, pts, n, true)) handle_return(HTML_DATA_FORMATERROR);
		progAdj.setPoints(pts, n);
		if (n >= 2) {
			// preview range from the curve when min/max were not given explicitly
			if (progAdj.min == progAdj.max) { progAdj.min = pts[0].x; progAdj.max = pts[n - 1].x; }
		}
	}
	if (progAdj.type == PROG_PIECEWISE && progAdj.pw_n < 2) handle_return(HTML_DATA_MISSING);

	unsigned char unitId = getSensorUnitId(sensor);

	int diff = progAdj.max-progAdj.min;
	int minEx = progAdj.min - diff/2;
	if (minEx < 0 && (unitId == UNIT_PERCENT || (unitId >= UNIT_VOLT && unitId < UNIT_USERDEF)))
		minEx = 0;
	int maxEx = progAdj.max + diff/2;

	// as the log data can be large, we will use ESP8266's sendContent function to
	// send multiple packets of data, instead of the standard way of using send().
	rewind_ether_buffer();
	print_header(OTF_PARAMS);

	bfill.emit_p(PSTR("{\"adjustment\":{\"min\":$D,\"max\":$D,\"current\":$E,\"adjust\":$E,\"unit\":\"$S\","), minEx, maxEx,
		sensor->last_data, calc_sensor_watering_int(&progAdj, sensor->last_data), getSensorUnit(sensor));

	int nvalues = max(11, maxEx-minEx+1);
	double inVal[nvalues];
	double outVal[nvalues];
	for (int i = 0; i < nvalues; i++) {
		inVal[i] = (double)(maxEx - minEx) * (double)i / (nvalues-1) + minEx;
		outVal[i] = calc_sensor_watering_int(&progAdj, inVal[i]);
	}

	bfill.emit_p(PSTR("\"inval\":["));
	for (int i = 0; i < nvalues; i++) {
		if(i > 0) bfill.emit_p(PSTR(","));
		bfill.emit_p(PSTR("$E"), inVal[i]);
	}
	bfill.emit_p(PSTR("],\"outval\":["));
	for (int i = 0; i < nvalues; i++) {
		if(i > 0) bfill.emit_p(PSTR(","));
		bfill.emit_p(PSTR("$E"), outVal[i]);
	}
	bfill.emit_p(PSTR("]}}"));

	handle_return(HTML_OK);
}

const int prog_types[] = {
	PROG_NONE,
	PROG_LINEAR,
	PROG_DIGITAL_MIN,
	PROG_DIGITAL_MAX,
	PROG_DIGITAL_MINMAX,
	PROG_PIECEWISE,
};

const char* prog_names[] = {
	"No Adjustment",
	"Linear scaling",
	"Digital under min",
	"Digital over max",
	"Digital under min or over max",
	"Piecewise linear curve",
};

/**
 * sh
 * List supported adjustment types
 */
void server_sensorprog_types(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	DEBUG_PRINTLN(F("server_sensorprog_types"));

	// as the log data can be large, we will use ESP8266's sendContent function to
	// send multiple packets of data, instead of the standard way of using send().
	rewind_ether_buffer();
	print_header(OTF_PARAMS);

	bfill.emit_p(PSTR("{\"count\":$D,\"progTypes\":["), sizeof(prog_types)/sizeof(int));

	for (uint i = 0; i < sizeof(prog_types)/sizeof(int); i++)
	{

		if (i > 0)
			bfill.emit_p(PSTR(","));
		bfill.emit_p(PSTR("{\"type\":$D,\"name\":\"$S\"}"), prog_types[i], prog_names[i]);

		send_packet(OTF_PARAMS);
	}
	bfill.emit_p(PSTR("]}"));

	handle_return(HTML_OK);
}

/**
 * sx
 * @brief backup sensor configuration
 *
 */
void server_sensorconfig_backup(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

#define BACKUP_SENSORS 1
#define BACKUP_ADJUSTMENTS 2
#define BACKUP_MONITORS 4

	//Backup type: 0=no backup 1=Sensors 2=Adjustments 3=Sensors+Adjustments
	int backup = BACKUP_SENSORS|BACKUP_ADJUSTMENTS|BACKUP_MONITORS;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("backup"), true)) {
		backup = strtol(tmp_buffer, NULL, 0);
	}


	// as the log data can be large, we will use ESP8266's sendContent function to
	// send multiple packets of data, instead of the standard way of using send().
	rewind_ether_buffer();
	print_header(OTF_PARAMS);

	ulong time = os.now_tz();
	bfill.emit_p(PSTR("{\"backup\":$D,\"time\":$L,\"os-version\":$D,\"minor\":$D"), backup, time, OS_FW_VERSION, OS_FW_MINOR);
	if (backup & BACKUP_SENSORS) {
		bfill.emit_p(PSTR(",\"sensors\":["));
		sensorconfig_json(OTF_PARAMS);
		bfill.emit_p(PSTR("]"));
		send_packet(OTF_PARAMS);
	}
	if (backup & BACKUP_ADJUSTMENTS)  {
		bfill.emit_p(PSTR(",\"progadjust\":["));
		progconfig_json(OTF_PARAMS);
		bfill.emit_p(PSTR("]"));
		send_packet(OTF_PARAMS);
	}
	send_packet(OTF_PARAMS);
	if (backup & BACKUP_MONITORS)  {
		bfill.emit_p(PSTR(",\"monitors\":["));
		monitorconfig_json(OTF_PARAMS);
		bfill.emit_p(PSTR("]"));
	}
	bfill.emit_p(PSTR("}"));
	send_packet(OTF_PARAMS);

	handle_return(HTML_OK);
}

// Maximum size of the universal app/UI config store (JSON object). Keeps the
// blob small enough to serve in a single response and to bound flash use.
#define APP_CONFIG_MAX_SIZE 2048

/**
 * ap
 * Universal, forward-compatible app/UI config store — return the stored JSON
 * object as-is (or an empty object if nothing has been saved yet). The device
 * treats the content opaquely: any keys the UI/HTTP client defines are kept.
 */
void server_app_config_get(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	ulong sz = file_exists(APP_CONFIG_FILENAME) ? file_size(APP_CONFIG_FILENAME) : 0;
	if (sz == 0 || sz > APP_CONFIG_MAX_SIZE) {
		bfill.emit_p(PSTR("{}"));
		handle_return(HTML_OK);
	}

	// Stream the file in chunks so it never overflows the output buffer.
	ulong pos = 0;
	char chunk[257];
	while (pos < sz) {
		ulong n = (sz - pos) < (sizeof(chunk) - 1) ? (sz - pos) : (sizeof(chunk) - 1);
		file_read_block(APP_CONFIG_FILENAME, chunk, pos, n);
		chunk[n] = 0;
		bfill.emit_p(PSTR("$S"), chunk);
		send_packet(OTF_PARAMS);
		pos += n;
	}
	handle_return(HTML_OK);
}

/**
 * au
 * Update the universal app/UI config store. Accepts a JSON object in the
 * `json` parameter that is MERGED into the stored object: existing keys are
 * overwritten, a key whose value is null is removed. `reset=1` clears the whole
 * store. This is intentionally schema-less so new UI/HTTP settings (e.g. 24h
 * clock, AI off, hidden panels, sort order, …) need no firmware change.
 */
void server_app_config_set(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	// Full reset clears the store.
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("reset"), true) &&
	    strtoul(tmp_buffer, NULL, 0) > 0) {
		if (file_exists(APP_CONFIG_FILENAME)) remove_file(APP_CONFIG_FILENAME);
		handle_return(HTML_SUCCESS);
	}

	char *jbuf = (char*)malloc(APP_CONFIG_MAX_SIZE);
	if (!jbuf) handle_return(HTML_DATA_MISSING);

	if (!findKeyVal(FKV_SOURCE, jbuf, APP_CONFIG_MAX_SIZE, PSTR("json"), true)) {
		free(jbuf);
		handle_return(HTML_DATA_MISSING);
	}
	urlDecodeAndUnescape(jbuf);

	JsonDocument *incoming = new (std::nothrow) JsonDocument();
	if (!incoming) { free(jbuf); handle_return(HTML_DATA_MISSING); }
	if (deserializeJson(*incoming, jbuf) != DeserializationError::Ok || !incoming->is<JsonObject>()) {
		delete incoming;
		free(jbuf);
		handle_return(HTML_DATA_FORMATERROR);
	}
	free(jbuf);

	// Load the existing store (start empty if missing/corrupt).
	JsonDocument *store = new (std::nothrow) JsonDocument();
	if (!store) { delete incoming; handle_return(HTML_DATA_MISSING); }

	ulong sz = file_exists(APP_CONFIG_FILENAME) ? file_size(APP_CONFIG_FILENAME) : 0;
	if (sz > 0 && sz <= APP_CONFIG_MAX_SIZE) {
		char *existing = (char*)malloc(sz + 1);
		if (existing) {
			file_read_block(APP_CONFIG_FILENAME, existing, 0, sz);
			existing[sz] = 0;
			if (deserializeJson(*store, existing) != DeserializationError::Ok || !store->is<JsonObject>()) {
				store->clear();
			}
			free(existing);
		}
	}
	if (!store->is<JsonObject>()) store->to<JsonObject>();

	// Merge: null value removes a key, any other value overwrites/adds it.
	JsonObject root = store->as<JsonObject>();
	for (JsonPairConst kv : incoming->as<JsonObjectConst>()) {
		if (kv.value().isNull()) {
			root.remove(kv.key());
		} else {
			root[kv.key()] = kv.value();
		}
	}
	delete incoming;

	if (store->overflowed()) { delete store; handle_return(HTML_NOT_ENOUGH_SPACE); }

	char *out = (char*)malloc(APP_CONFIG_MAX_SIZE);
	if (!out) { delete store; handle_return(HTML_DATA_MISSING); }
	size_t len = serializeJson(*store, out, APP_CONFIG_MAX_SIZE);
	delete store;
	if (len < 2 || len >= APP_CONFIG_MAX_SIZE) { free(out); handle_return(HTML_NOT_ENOUGH_SPACE); }

	ensureConfigSpace();  // config takes priority over old logs on a full FS

	// Atomic write: temp file first, validate size, then swap in.
	const char *tmpfile = APP_CONFIG_FILENAME ".tmp";
	if (file_exists(tmpfile)) remove_file(tmpfile);
	file_write_block(tmpfile, out, 0, len);
	free(out);
	if (file_size(tmpfile) != (ulong)len) {
		remove_file(tmpfile);
		handle_return(HTML_NOT_ENOUGH_SPACE);
	}
	if (file_exists(APP_CONFIG_FILENAME)) remove_file(APP_CONFIG_FILENAME);
	if (!rename_file(tmpfile, APP_CONFIG_FILENAME)) {
		remove_file(tmpfile);
		handle_return(HTML_DATA_MISSING);
	}

	handle_return(HTML_SUCCESS);
}

/**
 * is
 * @brief influx set config
 *
 */
void server_influx_set(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	int enabled = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("en"), true)) {
		enabled = strtol(tmp_buffer, NULL, 0);
	}

	char *url = NULL;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("url"), true)) {
		urlDecodeAndUnescape(tmp_buffer);
		DEBUG_PRINTLN(tmp_buffer);
		url = strdup(tmp_buffer);
	}

	int port = 8086;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("port"), true)) {
		DEBUG_PRINTLN(tmp_buffer);
		port = strtol(tmp_buffer, NULL, 0);
	}

	char *org = NULL;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("org"), true)) {
		urlDecodeAndUnescape(tmp_buffer);
		DEBUG_PRINTLN(tmp_buffer);
		org = strdup(tmp_buffer);
	}

	char *bucket = NULL;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("bucket"), true)) {
		urlDecodeAndUnescape(tmp_buffer);
		DEBUG_PRINTLN(tmp_buffer);
		bucket = strdup(tmp_buffer);
	}

	char *token = NULL;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("token"), true)) {
		urlDecodeAndUnescape(tmp_buffer);
		DEBUG_PRINTLN(tmp_buffer);
		token = strdup(tmp_buffer);
	}

	// as the log data can be large, we will use ESP8266's sendContent function to
	// send multiple packets of data, instead of the standard way of using send().
	rewind_ether_buffer();
	print_header(OTF_PARAMS);

	os.influxdb.set_influx_config(enabled, url, port, org, bucket, token);

	handle_return(HTML_OK);
}


/**
 * ig
 * @brief influx get config
 *
 */
void server_influx_get(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	// as the log data can be large, we will use ESP8266's sendContent function to
	// send multiple packets of data, instead of the standard way of using send().
	rewind_ether_buffer();
	print_header(OTF_PARAMS);
	server_influx_get_main();

	send_packet(OTF_PARAMS);
	handle_return(HTML_OK);
}

void server_influx_get_main() {
	os.influxdb.get_influx_config(tmp_buffer);
	mask_json_string_field(tmp_buffer, TMP_BUFFER_SIZE, "token");
	bfill.emit_p(tmp_buffer);
}

// ====== IEEE 802.15.4 Radio Configuration API ======
#if defined(ESP32C5)

/**
 * ir
 * @brief Get IEEE 802.15.4 radio configuration
 * Returns JSON with all available modes and derived flags by default:
 *   {"activeMode":1, "activeModeName":"matter",
 *    "bootVariant":1, "bootVariantName":"otf1",
 *    "modes":[{"id":0,"name":"disabled"},{"id":1,"name":"matter"},
 *             {"id":2,"name":"zigbee_gateway"},{"id":3,"name":"zigbee_client"}],
 *    "enabled":1, "matter":1, "zigbee":0, "zigbee_gw":0, "zigbee_client":0}
 * With verbose=0, returns compact JSON:
 *   {"activeMode":1,"bootVariant":2}
 */
void server_ieee802154_get(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	IEEE802154Mode mode = ieee802154_get_mode();
	IEEE802154BootVariant boot_variant = ieee802154_get_boot_variant();
	bool verbose = true;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("verbose"), true)) {
		verbose = atoi(tmp_buffer) != 0;
	}

	if (!verbose) {
		bfill.emit_p(PSTR("{\"activeMode\":$D,\"bootVariant\":$D}"),
		             static_cast<uint8_t>(mode),
		             static_cast<uint8_t>(boot_variant));
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);
	}

	bfill.emit_p(PSTR("{\"activeMode\":$D,\"activeModeName\":\"$S\","
	                   "\"bootVariant\":$D,\"bootVariantName\":\"$S\","
	                   "\"modes\":["),
	             static_cast<uint8_t>(mode),
	             ieee802154_mode_name(mode),
	             static_cast<uint8_t>(boot_variant),
	             ieee802154_boot_variant_name(boot_variant));

	// List all possible IEEE 802.15.4 modes
	for (uint8_t i = 0; i <= 3; i++) {
		IEEE802154Mode m = static_cast<IEEE802154Mode>(i);
		if (i > 0) bfill.emit_p(PSTR(","));
		bfill.emit_p(PSTR("{\"id\":$D,\"name\":\"$S\"}"),
		             i, ieee802154_mode_name(m));
	}

	bfill.emit_p(PSTR("],\"enabled\":$D,"
	                   "\"matter\":$D,"
	                   "\"zigbee\":$D,"
	                   "\"zigbee_gw\":$D,"
	                   "\"zigbee_client\":$D,"
	                   "\"coex\":\"$S\""),
	             ieee802154_is_enabled() ? 1 : 0,
	             ieee802154_is_matter() ? 1 : 0,
	             ieee802154_is_zigbee() ? 1 : 0,
	             ieee802154_is_zigbee_gw() ? 1 : 0,
	             ieee802154_is_zigbee_client() ? 1 : 0,
	             "disabled");

	{
		bool eth_link = false;
#if defined(ESP32)
		eth_link = useEth && eth.linkUp();
#endif
		bfill.emit_p(PSTR(",\"eth\":$D,\"gw_reduced\":$D}"),
		             eth_link ? 1 : 0,
		             (ieee802154_is_zigbee_gw() && !eth_link) ? 1 : 0);
	}

	send_packet(OTF_PARAMS);
	handle_return(HTML_OK);
}

/**
 * iw
 * @brief Set IEEE 802.15.4 radio mode and reboot
 * Parameters: mode (0=disabled, 1=matter, 2=zigbee_gw, 3=zigbee_client)
 * Returns JSON: {"result":1, "mode":N, "reboot":1} on success
 * The device will reboot after ~2 seconds to apply the new mode.
 */
void server_ieee802154_set(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("mode"), true)) {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"missing mode parameter\"}"));
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);
		return;
	}

	int mode_val = atoi(tmp_buffer);
	if (mode_val < 0 || mode_val > 3) {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"invalid mode (0-3)\"}"));
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);
		return;
	}

	IEEE802154Mode new_mode = static_cast<IEEE802154Mode>(mode_val);

	// ZigBee gateway requires Ethernet — WiFi shares the 2.4GHz radio
	if (new_mode == IEEE802154Mode::IEEE_ZIGBEE_GATEWAY && !useEth) {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"ZigBee gateway requires Ethernet connection\"}"));
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);
		return;
	}

	IEEE802154BootVariant target_boot_variant = ieee802154_boot_variant_for_mode(new_mode);

	if (!ieee802154_select_otf_boot_variant(target_boot_variant)) {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"failed to select boot variant\"}"));
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);
		return;
	}

	if (!ieee802154_save_config(new_mode, target_boot_variant)) {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"failed to save config\"}"));
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);
		return;
	}

	bfill.emit_p(PSTR("{\"result\":1,\"mode\":$D,\"mode_name\":\"$S\","
	                   "\"bootVariant\":$D,\"bootVariantName\":\"$S\",\"reboot\":1}"),
	             mode_val,
	             ieee802154_mode_name(new_mode),
	             static_cast<uint8_t>(target_boot_variant),
	             ieee802154_boot_variant_name(target_boot_variant));
	send_packet(OTF_PARAMS);

	// Schedule reboot after sending the response
	reboot_in(2000, REBOOT_CAUSE_WEB);
	handle_return(HTML_OK);
}

#endif // ESP32C5

#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)

/**
 * zj
 * @brief ZigBee Client: Join/search for a ZigBee network
 * Only available when mode == ZIGBEE_CLIENT
 * Parameters: duration (seconds, default 60)
 * Returns JSON: {"result":1, "duration":N, "status":"searching"}
 */
void server_zigbee_join_network(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	if (!ieee802154_is_zigbee_client()) {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"not in zigbee_client mode\"}"));
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);
		return;
	}

	uint16_t duration = 60;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("duration"), true)) {
		duration = atoi(tmp_buffer);
		if (duration < 1) duration = 1;
		if (duration > 120) duration = 120;
	}

	bool do_factory_reset = false;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("reset"), true)) {
		do_factory_reset = (atoi(tmp_buffer) == 1);
	}

	// Optional reset request (must happen before ensure_started call)
	if (do_factory_reset) {
		sensor_zigbee_factory_reset();
		bool active_before = sensor_zigbee_is_active();
		bool connected_before = sensor_zigbee_is_connected();
		bool leave_requested = sensor_zigbee_leave_network();

		bfill.emit_p(PSTR("{\"result\":1,\"duration\":$D,\"status\":\"resetting\","
		                   "\"active_before\":$D,\"connected_before\":$D,"
		                   "\"leave_requested\":$D,\"reset_requested\":1,\"reboot\":1}"),
		             duration,
		             active_before ? 1 : 0,
		             connected_before ? 1 : 0,
		             leave_requested ? 1 : 0);
		send_packet(OTF_PARAMS);
		reboot_in(1500, REBOOT_CAUSE_WEB);
		handle_return(HTML_OK);
		return;
	}

	// Ensure Zigbee is started, then trigger network search
	bool started = sensor_zigbee_ensure_started();
	if (!started) {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"zigbee not started\"}"));
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);
		return;
	}

	// Client mode: start BDB network steering directly at runtime.
	bool steering_started = sensor_zigbee_open_network(duration);
	if (!steering_started) {
		bfill.emit_p(PSTR("{\"result\":0,\"duration\":$D,\"status\":\"not_started\","
		                   "\"error\":\"network steering not started; leave/reset stale network first\","
		                   "\"active\":$D,\"connected\":$D,\"reset_requested\":$D,\"reboot\":0}"),
		             duration,
		             sensor_zigbee_is_active() ? 1 : 0,
		             sensor_zigbee_is_connected() ? 1 : 0,
		             do_factory_reset ? 1 : 0);
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);
		return;
	}

	bfill.emit_p(PSTR("{\"result\":1,\"duration\":$D,\"status\":\"searching\","
	                   "\"active\":$D,\"connected\":$D,\"reset_requested\":$D,\"reboot\":0}"),
	             duration,
	             sensor_zigbee_is_active() ? 1 : 0,
	             sensor_zigbee_is_connected() ? 1 : 0,
	             do_factory_reset ? 1 : 0);

	send_packet(OTF_PARAMS);
	handle_return(HTML_OK);
}

/**
 * zs
 * @brief ZigBee Client: Get join/connection status
 * Only available when mode == ZIGBEE_CLIENT
 * Returns JSON: {"active":0|1, "connected":0|1}
 */
void server_zigbee_status(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	DEBUG_PRINTF(F("[ZIGBEE] /zs request\n"));

	if (!ieee802154_is_zigbee()) {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"not in zigbee mode\"}"));
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);
		return;
	}

	bfill.emit_p(PSTR("{\"result\":1,\"active\":$D,\"connected\":$D,\"factory_new\":$D,"
	                   "\"mode\":\"$S\",\"coex\":\"$S\",\"join_window_remaining\":$D,"
	                   "\"channel\":$D,\"configured_channel\":$D"),
	             sensor_zigbee_is_active() ? 1 : 0,
	             sensor_zigbee_is_connected() ? 1 : 0,
	             sensor_zigbee_client_factory_new() ? 1 : 0,
	             ieee802154_is_zigbee_gw() ? "gateway" : "client",
	             "disabled",
	             sensor_zigbee_get_join_window_remaining(),
	             (int)sensor_zigbee_gw_get_channel(),
	             (int)sensor_zigbee_gw_get_configured_channel());

	// Gateway reduced-mode indicator: gateway runs on WiFi without Ethernet.
	// In this state Zigbee zone control (sending) works, but report reception
	// (sensors) is unreliable. The UI analog sensor config uses gw_reduced to
	// show a warning for Zigbee sensors.
	{
		bool eth_link = false;
#if defined(ESP32)
		eth_link = useEth && eth.linkUp();
#endif
		bfill.emit_p(PSTR(",\"eth\":$D,\"gw_reduced\":$D"),
		             eth_link ? 1 : 0,
		             (ieee802154_is_zigbee_gw() && !eth_link) ? 1 : 0);
	}

	// SN1/SN2 binary sensor status (if rain or soil sensor)
	if (os.iopts[IOPT_SENSOR1_TYPE] == SENSOR_TYPE_RAIN || os.iopts[IOPT_SENSOR1_TYPE] == SENSOR_TYPE_SOIL) {
		bfill.emit_p(PSTR(",\"sn1t\":$D,\"sn1\":$D"), os.iopts[IOPT_SENSOR1_TYPE], os.status.sensor1_active);
	}
	if (os.iopts[IOPT_SENSOR2_TYPE] == SENSOR_TYPE_RAIN || os.iopts[IOPT_SENSOR2_TYPE] == SENSOR_TYPE_SOIL) {
		bfill.emit_p(PSTR(",\"sn2t\":$D,\"sn2\":$D"), os.iopts[IOPT_SENSOR2_TYPE], os.status.sensor2_active);
	}
	// Weather data
	bfill.emit_p(PSTR(",\"rd\":$D,\"wl\":$D,\"wtdata\":"),
	             os.status.rain_delayed,
	             os.iopts[IOPT_WATER_PERCENTAGE]);
	emit_json_object_value_or_empty(wt_rawData, TMP_BUFFER_SIZE);
	bfill.emit_p(PSTR(",\"wterr\":$D,\"wtreason\":$D"), wt_errCode, wt_errReason);

	bfill.emit_p(PSTR("}"));
	send_packet(OTF_PARAMS);
	handle_return(HTML_OK);
}

/**
 * zl
 * @brief ZigBee Client: Leave/disconnect from the current ZigBee network
 * Only available when mode == ZIGBEE_CLIENT
 * Parameters: reboot=0|1 (default 1)
 * Returns JSON: {"result":1, "action":"leave", "reboot":1}
 */
void server_zigbee_leave_network(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	if (!ieee802154_is_zigbee_client()) {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"not in zigbee_client mode\"}"));
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);
		return;
	}

	bool do_reboot = true;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("reboot"), true)) {
		do_reboot = (atoi(tmp_buffer) != 0);
	}

	bool active_before = sensor_zigbee_is_active();
	bool connected_before = sensor_zigbee_is_connected();
	bool factory_new_before = sensor_zigbee_client_factory_new();
	if (active_before && !connected_before && factory_new_before) {
		DEBUG_PRINTLN(F("[ZIGBEE-CLIENT] /zl ignored: already factory-new and not connected"));
		bfill.emit_p(PSTR("{\"result\":1,\"action\":\"leave\",\"status\":\"already_factory_new\","
		                   "\"active_before\":$D,\"connected_before\":$D,\"factory_new\":1,\"reboot\":0}"),
		             active_before ? 1 : 0,
		             connected_before ? 1 : 0);
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);
		return;
	}
	bool requested = sensor_zigbee_leave_network();

	bfill.emit_p(PSTR("{\"result\":$D,\"action\":\"leave\",\"active_before\":$D,"
	                   "\"connected_before\":$D,\"factory_new\":$D,\"reboot\":$D}"),
	             requested ? 1 : 0,
	             active_before ? 1 : 0,
	             connected_before ? 1 : 0,
	             factory_new_before ? 1 : 0,
	             do_reboot ? 1 : 0);
	send_packet(OTF_PARAMS);

	if (requested && do_reboot) {
		reboot_in(1500, REBOOT_CAUSE_WEB);
	}
	handle_return(HTML_OK);
}

/**
 * zg
 * @brief ZigBee Gateway: Manage devices (list, permit join, remove)
 * Only available when mode == ZIGBEE_GATEWAY
 * Parameters:
 *   action=list      - List all known devices
 *   action=permit&duration=N - Open network for N seconds (default 60)
 *   action=remove&ieee=0x... - Remove a device by IEEE address
 *   action=clear_logical_devices[&ieee=0x...] - Wipe persisted logical-device
 *       registry (full registry, or only entries for one IEEE)
 * Returns JSON with device list or action result
 */

/** Returns true if a ZigbeeSensor with the given IEEE address is registered. */
static bool zigbee_device_is_registered(uint64_t ieee_addr) {
	if (ieee_addr == 0) return false;
	SensorIterator it = sensors_iterate_begin();
	SensorBase* sensor;
	while ((sensor = sensors_iterate_next(it)) != NULL) {
		if (sensor->type == SENSOR_ZIGBEE) {
			ZigbeeSensor* zb = static_cast<ZigbeeSensor*>(sensor);
			if (zb->device_ieee == ieee_addr) return true;
		}
	}
	return false;
}

static bool zigbee_contains_ci(const char* haystack, const char* needle) {
	if (!needle || !needle[0]) return true;
	if (!haystack || !haystack[0]) return false;
	size_t needle_len = strlen(needle);
	if (needle_len == 0) return true;
	for (const char* p = haystack; *p; ++p) {
		if (strncasecmp(p, needle, needle_len) == 0) return true;
	}
	return false;
}

static bool zigbee_logical_matches_search(uint64_t ieee_addr, const char* search) {
	if (!search || !search[0]) return true;
	char ieee_str[17];
	snprintf(ieee_str, sizeof(ieee_str), "%016llX", (unsigned long long)ieee_addr);
	auto* map = OpenSprinkler::zigbee_logical_devices_map;
	if (!map) return false;
	for (const auto& entry : *map) {
		const ZigBeeLogicalDevice& dev = entry.second.device;
		if (strncmp(dev.ieee, ieee_str, 16) != 0) continue;
		if (zigbee_contains_ci(dev.name, search)) return true;
		if (zigbee_contains_ci(dev.unit, search)) return true;
	}
	return false;
}

static bool zigbee_device_matches_search(const ZigbeeDeviceInfo& dev, const char* search) {
	if (!search || !search[0]) return true;
	char ieee_str[20];
	snprintf(ieee_str, sizeof(ieee_str), "0x%016llX",
	         (unsigned long long)dev.ieee_addr);
	if (zigbee_contains_ci(ieee_str, search)) return true;
	if (zigbee_contains_ci(dev.model_id, search)) return true;
	if (zigbee_contains_ci(dev.manufacturer, search)) return true;
	if (zigbee_contains_ci(dev.vendor, search)) return true;
	if (zigbee_contains_ci(dev.date_code, search)) return true;
	if (zigbee_contains_ci(dev.sw_build_id, search)) return true;
	return zigbee_logical_matches_search(dev.ieee_addr, search);
}

static const char* zigbee_logical_kind_reg(const ZigBeeLogicalDevice& dev) {
	if (dev.is_tuya) {
		if (dev.tuya_dp_status >= 0) return "switch";
		if (dev.tuya_dp_value >= 0) return "value";
		return "tuya";
	}
	switch (dev.cluster_id) {
		case 0x0402: return "temperature";
		case 0x0405: return "humidity";
		case 0x0408: return "soil_moisture";
		case 0x0400: return "illuminance";
		case 0x0403: return "pressure";
		case 0x0702: return "metering";
		case 0x0001: return "battery";
		default:     return "unknown";
	}
}

static void emit_zigbee_logical_devices(OTF_PARAMS_DEF, uint64_t ieee_addr) {
	bfill.emit_p(PSTR("\"logical_devices\":["));
	bool first = true;
	char ieee_str[17];
	snprintf(ieee_str, sizeof(ieee_str), "%016llX", (unsigned long long)ieee_addr);
	auto* map = OpenSprinkler::zigbee_logical_devices_map;
	if (map) {
		int nr = 0;
		for (const auto& entry : *map) {
			const ZigBeeLogicalDevice& dev = entry.second.device;
			if (strncmp(dev.ieee, ieee_str, 16) != 0) continue;
			if (!first) bfill.emit_p(PSTR(","));
			first = false;
			bfill.emit_p(PSTR("{\"nr\":$D,\"name\":"), nr++);
			bfill_emit_json_str(dev.name);
			bfill.emit_p(PSTR(",\"desc\":"));
			bfill_emit_json_str(dev.desc);
			bfill.emit_p(PSTR(",\"kind\":\"$S\",\"endpoint\":$D,"
			                  "\"cluster_id\":$D,\"attribute_id\":$D,\"unit\":$D,"
			                  "\"value_dp\":$D,\"battery_dp\":$D,\"unit_dp\":$D,\"status_dp\":$D,\"consumption_dp\":$D,"
			                  "\"status_on\":"),
			             zigbee_logical_kind_reg(dev),
			             (int)dev.endpoint,
			             (int)dev.cluster_id,
			             (int)dev.attr_id,
			             (int)dev.unitid,
			             (int)dev.tuya_dp_value,
			             (int)dev.tuya_dp_battery,
			             (int)dev.tuya_dp_unit,
			             (int)dev.tuya_dp_status,
			             (int)dev.tuya_dp_consumption);
			bfill_emit_json_str(dev.tuya_status_on);
			bfill.emit_p(PSTR(",\"status_off\":"));
			bfill_emit_json_str(dev.tuya_status_off);
			bfill.emit_p(PSTR(",\"control_mode\":$D,\"factor\":$D,\"divider\":$D,\"offset\":$D,"
			                  "\"role\":$D,\"channel\":$D,\"runtime_unit\":$D,\"runtime_max\":$D,\"prereq_dp\":$D,\"prereq_value\":$D}"),
			             dev.is_tuya ? 1 : 0,
			             (int)dev.factor,
			             (int)dev.divider,
			             (int)dev.offset,
			             (int)dev.role,
			             (int)dev.channel,
			             (int)dev.runtime_unit,
			             (int)dev.runtime_max,
			             (int)dev.prereq_dp,
			             (int)dev.prereq_value);
			// Flush partial response so a device with many logical entries
			// cannot overflow (and truncate) the fixed ether buffer.
			if (available_ether_buffer() <= 0) {
				send_packet(OTF_PARAMS);
			}
		}
	}
	bfill.emit_p(PSTR("]"));
}

/** Emit the leading part of a discovered-device JSON object up to and
 *  including "is_new". Device-supplied strings are JSON-escaped. */
static void emit_zigbee_device_json_head(const ZigbeeDeviceInfo& d, const char* ieee_str) {
	bfill.emit_p(PSTR("{\"ieee\":\"$S\",\"short_addr\":$D,\"model\":"), ieee_str, d.short_addr);
	bfill_emit_json_str(d.model_id);
	bfill.emit_p(PSTR(",\"manufacturer\":"));
	bfill_emit_json_str(d.manufacturer);
	bfill.emit_p(PSTR(",\"vendor\":"));
	bfill_emit_json_str(d.vendor);
	bfill.emit_p(PSTR(",\"endpoint\":$D,\"device_id\":$D,\"is_new\":$D,"),
	             d.endpoint, d.device_id, d.is_new ? 1 : 0);
}

/** Emit the version/battery/name part of a discovered-device JSON object
 *  (ends with a trailing comma so the caller can append more fields). */
static void emit_zigbee_device_json_tail(const ZigbeeDeviceInfo& d) {
	bfill.emit_p(PSTR("\"app_version\":$D,\"stack_version\":$D,\"hw_version\":$D,\"date_code\":"),
	             d.app_version, d.stack_version, d.hw_version);
	bfill_emit_json_str(d.date_code);
	bfill.emit_p(PSTR(",\"sw_build_id\":"));
	bfill_emit_json_str(d.sw_build_id);
	bfill.emit_p(PSTR(",\"battery\":$D,\"lqi\":$D,\"rssi\":$D,\"friendly_name\":"), (int)d.battery, (int)d.lqi, (int)d.rssi);
	bfill_emit_json_str(d.friendly_name);
	bfill.emit_p(PSTR(",\"is_custom_name\":$D,"), d.is_custom_name ? 1 : 0);
}

void server_zigbee_gw_manage(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	if (!ieee802154_is_zigbee_gw()) {
		bfill.emit_p(PSTR("{\"result\":0,\"error\":\"not in zigbee_gateway mode\"}"));
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);
		return;
	}

	// Default action is "list"
	char action[32] = "list";
	findKeyVal(FKV_SOURCE, action, sizeof(action), PSTR("action"), true);

	if (strcmp(action, "permit") == 0) {
		// Open network for device joining
		uint16_t duration = 60;
		if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("duration"), true)) {
			duration = atoi(tmp_buffer);
			if (duration < 1) duration = 1;
			if (duration > 600) duration = 600;
		}
		sensor_zigbee_open_network(duration);
		bfill.emit_p(PSTR("{\"result\":1,\"action\":\"permit\",\"duration\":$D}"), duration);

	} else if (strcmp(action, "query_basic") == 0) {
		char ieee_str[24] = "";
		if (!findKeyVal(FKV_SOURCE, ieee_str, sizeof(ieee_str), PSTR("ieee"), true) || !ieee_str[0]) {
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"missing ieee parameter\"}"));
			send_packet(OTF_PARAMS);
			handle_return(HTML_OK);
			return;
		}
		uint64_t addr = ZigbeeSensor::parseIeeeAddress(ieee_str);
		if (addr == 0) {
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"invalid ieee address\"}"));
			send_packet(OTF_PARAMS);
			handle_return(HTML_OK);
			return;
		}
		uint8_t endpoint = 1;
		if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("endpoint"), true)) {
			endpoint = (uint8_t)atoi(tmp_buffer);
			if (endpoint == 0) endpoint = 1;
		}
		bool ok = sensor_zigbee_gw_query_basic_cluster_queued(addr, endpoint);
		bfill.emit_p(PSTR("{\"result\":$D,\"action\":\"query_basic\",\"ieee\":\"$S\",\"endpoint\":$D}"),
		             ok ? 1 : 0, ieee_str, endpoint);

	} else if (strcmp(action, "query_device_data") == 0) {
		char ieee_str[24] = "";
		if (!findKeyVal(FKV_SOURCE, ieee_str, sizeof(ieee_str), PSTR("ieee"), true) || !ieee_str[0]) {
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"missing ieee parameter\"}"));
			send_packet(OTF_PARAMS);
			handle_return(HTML_OK);
			return;
		}
		uint64_t addr = ZigbeeSensor::parseIeeeAddress(ieee_str);
		if (addr == 0) {
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"invalid ieee address\"}"));
			send_packet(OTF_PARAMS);
			handle_return(HTML_OK);
			return;
		}
		uint8_t endpoint = 1;
		if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("endpoint"), true)) {
			endpoint = (uint8_t)atoi(tmp_buffer);
			if (endpoint == 0) endpoint = 1;
		}
		bool queued = sensor_zigbee_gw_query_device_data(addr, endpoint);
		bfill.emit_p(PSTR("{\"result\":$D,\"action\":\"query_device_data\",\"ieee\":\"$S\",\"endpoint\":$D,\"queued\":$D}"),
		             queued ? 1 : 0, ieee_str, endpoint, queued ? 1 : 0);

	} else if (strcmp(action, "send_logical") == 0) {
		char ieee_str[24] = "";
		char logical_name[32] = "";
		char value_str[24] = "";

		if (!findKeyVal(FKV_SOURCE, ieee_str, sizeof(ieee_str), PSTR("ieee"), true) || !ieee_str[0]) {
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"missing ieee parameter\"}"));
			send_packet(OTF_PARAMS);
			handle_return(HTML_OK);
			return;
		}
		if (!findKeyVal(FKV_SOURCE, logical_name, sizeof(logical_name), PSTR("logical"), true) || !logical_name[0]) {
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"missing logical parameter\"}"));
			send_packet(OTF_PARAMS);
			handle_return(HTML_OK);
			return;
		}
		if (!findKeyVal(FKV_SOURCE, value_str, sizeof(value_str), PSTR("value"), true)) {
			strcpy(value_str, "0");
		}

		uint64_t addr = ZigbeeSensor::parseIeeeAddress(ieee_str);
		if (addr == 0) {
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"invalid ieee address\"}"));
			send_packet(OTF_PARAMS);
			handle_return(HTML_OK);
			return;
		}

		const char* ieee_key = ieee_str;
		if (ieee_key[0] == '0' && (ieee_key[1] == 'x' || ieee_key[1] == 'X')) {
			ieee_key += 2;
		}

		ZigBeeLogicalDevice* logdev = OpenSprinkler::zigbee_logical_lookup(ieee_key, logical_name);
		if (!logdev) {
			bfill.emit_p(PSTR("{\"result\":0,\"action\":\"send_logical\",\"error\":\"logical device not found\"}"));
			send_packet(OTF_PARAMS);
			handle_return(HTML_OK);
			return;
		}

		int32_t value = atoi(value_str);
		bool turn_on = (value != 0);
		uint8_t endpoint = logdev->endpoint ? logdev->endpoint : 1;
		bool sent = false;
		const char* mode = "standard";
		int32_t tx_value = value;

		auto parse_first_status_value = [](const char* status_list, int32_t fallback) -> int32_t {
			if (!status_list || !status_list[0]) return fallback;
			char buf[32];
			size_t i = 0;
			while (status_list[i] && status_list[i] != ',' && status_list[i] != ';' && i < sizeof(buf) - 1) {
				buf[i] = status_list[i];
				i++;
			}
			buf[i] = '\0';
			char* endptr = nullptr;
			long parsed = strtol(buf, &endptr, 10);
			if (endptr == buf) return fallback;
			return (int32_t)parsed;
		};

		if (logdev->is_tuya) {
			int dp_val = logdev->tuya_dp_value;
			int dp_status = logdev->tuya_dp_status;

			if (value == 1 && logdev->tuya_status_on[0]) {
				tx_value = parse_first_status_value(logdev->tuya_status_on, value);
			} else if (value == 0 && logdev->tuya_status_off[0]) {
				tx_value = parse_first_status_value(logdev->tuya_status_off, value);
			}

			if (dp_val >= 0 && dp_val <= 255) {
				sent = sensor_zigbee_send_tuya_dp_value_write(addr, endpoint, (uint8_t)dp_val, (uint32_t)tx_value);
				mode = "tuya_value";
			} else if (dp_status >= 0 && dp_status <= 255) {
				sent = sensor_zigbee_send_tuya_dp_write(addr, endpoint, (uint8_t)dp_status, turn_on);
				mode = "tuya_status";
			} else {
				bfill.emit_p(PSTR("{\"result\":0,\"action\":\"send_logical\",\"error\":\"invalid tuya dp\"}"));
				send_packet(OTF_PARAMS);
				handle_return(HTML_OK);
				return;
			}
		} else {
			sent = sensor_zigbee_send_on_off(addr, endpoint, turn_on);
		}

		bfill.emit_p(PSTR("{\"result\":$D,\"action\":\"send_logical\",\"ieee\":\"$S\",\"logical\":\"$S\",\"value\":$D,\"tx_value\":$D,\"endpoint\":$D,\"mode\":\"$S\"}"),
		             sent ? 1 : 0,
		             ieee_str,
		             logical_name,
		             (int)value,
		             (int)tx_value,
		             (int)endpoint,
		             mode);

	} else if (strcmp(action, "remove") == 0) {
		// Remove a device by IEEE address
		char ieee_str[24] = "";
		if (!findKeyVal(FKV_SOURCE, ieee_str, sizeof(ieee_str), PSTR("ieee"), true) || !ieee_str[0]) {
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"missing ieee parameter\"}"));
			send_packet(OTF_PARAMS);
			handle_return(HTML_OK);
			return;
		}
		// Unbind all sensors using this device
		uint64_t addr = ZigbeeSensor::parseIeeeAddress(ieee_str);
		if (addr == 0) {
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"invalid ieee address\"}"));
			send_packet(OTF_PARAMS);
			handle_return(HTML_OK);
			return;
		}
		// Find and unbind sensors referencing this device
		SensorIterator it = sensors_iterate_begin();
		SensorBase* sensor;
		int unbound = 0;
		while ((sensor = sensors_iterate_next(it)) != NULL) {
			if (sensor && sensor->type == SENSOR_ZIGBEE) {
				ZigbeeSensor* zb = static_cast<ZigbeeSensor*>(sensor);
				if (zb->device_ieee == addr) {
					zb->device_ieee = 0;
					zb->device_bound = false;
					zb->flags.data_ok = false;
					unbound++;
				}
			}
		}
		int cleared_runtime = 0;
		bool removed = sensor_zigbee_gw_remove_device_from_stack(addr);
		// Reset Tuya sequence when removing a device
		sensor_zigbee_gw_reset_tuya_seq();
		bfill.emit_p(PSTR("{\"result\":$D,\"action\":\"remove\",\"ieee\":\"$S\",\"unbound_sensors\":$D,\"cleared_runtime\":$D,\"seq_reset\":true}"),
		             removed ? 1 : 0, ieee_str, unbound, cleared_runtime);
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);

	} else if (strcmp(action, "rejoin_device") == 0) {
		// Force rejoin + sequence reset for a device
		char ieee_str[24] = "";
		if (!findKeyVal(FKV_SOURCE, ieee_str, sizeof(ieee_str), PSTR("ieee"), true) || !ieee_str[0]) {
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"missing ieee parameter\"}"));
			send_packet(OTF_PARAMS);
			handle_return(HTML_OK);
			return;
		}
		uint64_t addr = ZigbeeSensor::parseIeeeAddress(ieee_str);
		if (addr == 0) {
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"invalid ieee address\"}"));
			send_packet(OTF_PARAMS);
			handle_return(HTML_OK);
			return;
		}
		// Trigger rejoin + sequence reset
		bool ok = sensor_zigbee_gw_rejoin_device(addr);
		bfill.emit_p(PSTR("{\"result\":$D,\"action\":\"rejoin_device\",\"ieee\":\"$S\",\"message\":\"$S\"}"),
		             ok ? 1 : 0, ieee_str, ok ? "Device rejoin initiated with seq reset (60s window)" : "Failed to initiate rejoin");
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);

	} else if (strcmp(action, "clear_identity") == 0) {
		// Clear cached identity (manufacturer/model/logical devices) WITHOUT a
		// physical leave/rejoin — repairs a cross-contaminated manufacturer.
		char ieee_str[24] = "";
		if (!findKeyVal(FKV_SOURCE, ieee_str, sizeof(ieee_str), PSTR("ieee"), true) || !ieee_str[0]) {
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"missing ieee parameter\"}"));
			send_packet(OTF_PARAMS);
			handle_return(HTML_OK);
			return;
		}
		uint64_t addr = ZigbeeSensor::parseIeeeAddress(ieee_str);
		if (addr == 0) {
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"invalid ieee address\"}"));
			send_packet(OTF_PARAMS);
			handle_return(HTML_OK);
			return;
		}
		bool ok = sensor_zigbee_gw_clear_device_identity(addr);
		bfill.emit_p(PSTR("{\"result\":$D,\"action\":\"clear_identity\",\"ieee\":\"$S\",\"message\":\"$S\"}"),
		             ok ? 1 : 0, ieee_str, ok ? "Device identity cleared; will re-identify" : "Device not found");
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);

	} else if (strcmp(action, "rename") == 0) {
		char ieee_str[24] = "";
		if (!findKeyVal(FKV_SOURCE, ieee_str, sizeof(ieee_str), PSTR("ieee"), true) || !ieee_str[0]) {
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"missing ieee parameter\"}"));
			send_packet(OTF_PARAMS);
			handle_return(HTML_OK);
			return;
		}
		uint64_t addr = ZigbeeSensor::parseIeeeAddress(ieee_str);
		if (addr == 0) {
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"invalid ieee address\"}"));
			send_packet(OTF_PARAMS);
			handle_return(HTML_OK);
			return;
		}
		char new_name[48] = "";
		findKeyVal(FKV_SOURCE, new_name, sizeof(new_name), PSTR("name"), true);
		bool ok = sensor_zigbee_gw_rename_device(addr, new_name);
		bfill.emit_p(PSTR("{\"result\":$D,\"action\":\"rename\",\"ieee\":\"$S\",\"name\":"),
		             ok ? 1 : 0, ieee_str);
		bfill_emit_json_str(new_name);
		bfill.emit_p(PSTR("}"));
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);

	} else if (strcmp(action, "clear_logical_devices") == 0) {
		// Clear the persisted logical-device registry. Optional ieee=<16hex>
		// limits the operation to a single device; without ieee the full
		// registry is wiped (use to recover from orphan / stale entries).
		char ieee_param[24] = "";
		findKeyVal(FKV_SOURCE, ieee_param, sizeof(ieee_param), PSTR("ieee"), true);
		const char* ieee_str = ieee_param;
		if (ieee_str[0] == '0' && (ieee_str[1] == 'x' || ieee_str[1] == 'X')) ieee_str += 2;
		if (ieee_str[0]) {
			if (strlen(ieee_str) != 16) {
				bfill.emit_p(PSTR("{\"result\":0,\"error\":\"invalid ieee\",\"action\":\"clear_logical_devices\"}"));
				send_packet(OTF_PARAMS);
				handle_return(HTML_OK);
				return;
			}
			OpenSprinkler::zigbee_logical_clear_ieee(ieee_str);
			bfill.emit_p(PSTR("{\"result\":1,\"action\":\"clear_logical_devices\",\"ieee\":\"$S\"}"), ieee_str);
		} else {
			OpenSprinkler::zigbee_logical_clear_all();
			bfill.emit_p(PSTR("{\"result\":1,\"action\":\"clear_logical_devices\",\"scope\":\"all\"}"));
		}
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);

	} else if (strcmp(action, "save_logical_devices") == 0) {
		// Save logical device registry entries for a device.
		// Params: ieee=0x<16hex>, n=<count>,
		//         ld{i}_name, ld{i}_ep, ld{i}_cluster, ld{i}_attr,
		//         ld{i}_tuya, ld{i}_dp_val, ld{i}_dp_bat, ld{i}_dp_unit,
		//         ld{i}_dp_stat, ld{i}_dp_cons, ld{i}_factor, ld{i}_div, ld{i}_offset, ld{i}_unitid
		char ieee_param[24] = "";
		findKeyVal(FKV_SOURCE, ieee_param, sizeof(ieee_param), PSTR("ieee"), true);
		const char* ieee_str = ieee_param;
		if (ieee_str[0] == '0' && (ieee_str[1] == 'x' || ieee_str[1] == 'X')) ieee_str += 2;
		if (strlen(ieee_str) != 16) {
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"invalid ieee\",\"action\":\"save_logical_devices\"}"));
			send_packet(OTF_PARAMS);
			handle_return(HTML_OK);
			return;
		}
		findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("n"), true);
		int n = atoi(tmp_buffer);
		if (n < 0 || n > 15) n = 0;

		OpenSprinkler::zigbee_logical_clear_ieee(ieee_str);
		int registered = 0;
		char key[24];
		for (int i = 0; i < n; i++) {
			ZigBeeLogicalDevice dev = {};
			strncpy(dev.ieee, ieee_str, sizeof(dev.ieee) - 1);
			dev.tuya_dp_value = -1;
			dev.tuya_dp_battery = -1;
			dev.tuya_dp_unit = -1;
			dev.tuya_dp_status = -1;
			dev.tuya_dp_consumption = -1;

			snprintf(key, sizeof(key), "ld%d_name", i);
			if (!findKeyVal(FKV_SOURCE, dev.name, sizeof(dev.name), key, true)) continue;
			if (!dev.name[0]) continue;

			snprintf(key, sizeof(key), "ld%d_desc", i);
			findKeyVal(FKV_SOURCE, dev.desc, sizeof(dev.desc), key, true);

			snprintf(key, sizeof(key), "ld%d_ep", i);
			findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, key);
			dev.endpoint = tmp_buffer[0] ? (uint8_t)atoi(tmp_buffer) : 1;

			snprintf(key, sizeof(key), "ld%d_cluster", i);
			findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, key);
			dev.cluster_id = tmp_buffer[0] ? (uint16_t)atoi(tmp_buffer) : 0;

			snprintf(key, sizeof(key), "ld%d_attr", i);
			findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, key);
			dev.attr_id = tmp_buffer[0] ? (uint16_t)atoi(tmp_buffer) : 0;

			snprintf(key, sizeof(key), "ld%d_tuya", i);
			findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, key);
			dev.is_tuya = tmp_buffer[0] && (atoi(tmp_buffer) != 0);

			snprintf(key, sizeof(key), "ld%d_dp_val", i);
			if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, key)) dev.tuya_dp_value = (int16_t)atoi(tmp_buffer);
			snprintf(key, sizeof(key), "ld%d_dp_bat", i);
			if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, key)) dev.tuya_dp_battery = (int16_t)atoi(tmp_buffer);
			snprintf(key, sizeof(key), "ld%d_dp_unit", i);
			if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, key)) dev.tuya_dp_unit = (int16_t)atoi(tmp_buffer);
			snprintf(key, sizeof(key), "ld%d_dp_stat", i);
			if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, key)) dev.tuya_dp_status = (int16_t)atoi(tmp_buffer);
			snprintf(key, sizeof(key), "ld%d_dp_cons", i);
			if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, key)) dev.tuya_dp_consumption = (int16_t)atoi(tmp_buffer);

			snprintf(key, sizeof(key), "ld%d_status_on", i);
			findKeyVal(FKV_SOURCE, dev.tuya_status_on, sizeof(dev.tuya_status_on), key, true);
			snprintf(key, sizeof(key), "ld%d_status_off", i);
			if (!findKeyVal(FKV_SOURCE, dev.tuya_status_off, sizeof(dev.tuya_status_off), key, true)) {
				snprintf(key, sizeof(key), "ld%d_status_of", i);
				findKeyVal(FKV_SOURCE, dev.tuya_status_off, sizeof(dev.tuya_status_off), key, true);
			}

			snprintf(key, sizeof(key), "ld%d_factor", i);
			findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, key);
			dev.factor = tmp_buffer[0] ? (int16_t)atoi(tmp_buffer) : 0;
			snprintf(key, sizeof(key), "ld%d_div", i);
			findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, key);
			dev.divider = tmp_buffer[0] ? (int16_t)atoi(tmp_buffer) : 0;
			snprintf(key, sizeof(key), "ld%d_offset", i);
			findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, key);
			dev.offset = tmp_buffer[0] ? (int16_t)atoi(tmp_buffer) : 0;
			snprintf(key, sizeof(key), "ld%d_unitid", i);
			findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, key);
			dev.unitid = tmp_buffer[0] ? (uint8_t)atoi(tmp_buffer) : 0;

			if (OpenSprinkler::zigbee_logical_register(dev)) registered++;
		}
		OpenSprinkler::zigbee_logical_save();
		bfill.emit_p(PSTR("{\"result\":1,\"action\":\"save_logical_devices\",\"ieee\":\"$S\",\"registered\":$D}"),
		             ieee_param, registered);
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);

	} else {
		// Default: list devices
		const int max_devices = 64;
		ZigbeeDeviceInfo *devices = new (std::nothrow) ZigbeeDeviceInfo[max_devices];
		if (devices) {
			int count = sensor_zigbee_get_discovered_devices(devices, max_devices);

			char search[64] = "";
			findKeyVal(FKV_SOURCE, search, sizeof(search), PSTR("name"), true);
			if (!search[0]) findKeyVal(FKV_SOURCE, search, sizeof(search), PSTR("search"), true);
			if (!search[0]) findKeyVal(FKV_SOURCE, search, sizeof(search), PSTR("q"), true);

			// Allow callers (UI sensor editor AND zone editor) to choose between
			// "only devices already bound to a sensor" and the full discovery list.
			// Default = full list, so the Zone editor can find a paired valve that
			// does not yet have a sensor configured (e.g. GX02 single-zone valve).
			bool only_registered = false;
			if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("only_registered"), true)) {
				only_registered = (atoi(tmp_buffer) != 0);
			}
			bfill.emit_p(PSTR("{\"result\":1,\"action\":\"list\",\"devices\":["));
			int out_count = 0;
			for (int i = 0; i < count; i++) {
				if (only_registered && !zigbee_device_is_registered(devices[i].ieee_addr)) continue;
				if (!zigbee_device_matches_search(devices[i], search)) continue;
				if (out_count > 0) bfill.emit_p(PSTR(","));
				char ieee_str[20];
				snprintf(ieee_str, sizeof(ieee_str), "0x%016llX",
				         (unsigned long long)devices[i].ieee_addr);
				emit_zigbee_device_json_head(devices[i], ieee_str);
				emit_zigbee_device_json_tail(devices[i]);
				// Status lamp fields: wall-clock last-seen age (survives reboots).
				{
					uint32_t now_unix = (uint32_t)os.now_tz();
					bool time_ok = now_unix > 1704067200UL;
					unsigned long last_rx_s = 4294967295UL; // sentinel: unknown
					if (devices[i].last_seen > 0 && time_ok && now_unix >= devices[i].last_seen) {
						last_rx_s = now_unix - devices[i].last_seen;
					}
					int online = (last_rx_s < 15UL * 60UL) ? 1 : 0;
					bfill.emit_p(PSTR("\"last_seen\":$L,\"last_rx_s\":$L,\"online\":$D,"),
					             (unsigned long)devices[i].last_seen, last_rx_s, online);
				}
				emit_zigbee_logical_devices(OTF_PARAMS, devices[i].ieee_addr);
				bfill.emit_p(PSTR("}"));
				out_count++;
				// Stream partial output so a long device list cannot overflow
				// (and truncate) the fixed ether buffer, which would yield
				// invalid JSON and a "connection error" in the app.
				if (available_ether_buffer() <= 0) {
					send_packet(OTF_PARAMS);
				}
			}
			bfill.emit_p(PSTR("],\"count\":$D,\"channel\":$D,\"configured_channel\":$D,\"use_eth\":$D}"), out_count, (int)sensor_zigbee_gw_get_channel(), (int)sensor_zigbee_gw_get_configured_channel(), useEth ? 1 : 0);
			delete[] devices;
		} else {
			bfill.emit_p(PSTR("{\"result\":0,\"error\":\"out of memory\"}"));
		}
	}

	send_packet(OTF_PARAMS);
	handle_return(HTML_OK);
}

/**
 * zd
 * @brief Get list of discovered Zigbee devices
 * Returns JSON array of discovered devices
 */
void server_zigbee_discovered_devices(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	const int max_devices = 64;
	ZigbeeDeviceInfo *devices = new (std::nothrow) ZigbeeDeviceInfo[max_devices];
	if (devices) {
		int count = sensor_zigbee_get_discovered_devices(devices, max_devices);
		char search[64] = "";
		findKeyVal(FKV_SOURCE, search, sizeof(search), PSTR("name"), true);
		if (!search[0]) findKeyVal(FKV_SOURCE, search, sizeof(search), PSTR("search"), true);
		if (!search[0]) findKeyVal(FKV_SOURCE, search, sizeof(search), PSTR("q"), true);

		bfill.emit_p(PSTR("{\"devices\":["));
		bool first = true;
		int out_count = 0;
		for (int i = 0; i < count; i++) {
			if (!zigbee_device_matches_search(devices[i], search)) continue;
			if (!first) bfill.emit_p(PSTR(","));
			first = false;
			char ieee_str[20];
			snprintf(ieee_str, sizeof(ieee_str), "0x%016llX",
			         (unsigned long long)devices[i].ieee_addr);
			unsigned long last_rx_age_s = (devices[i].last_rx_at_ms > 0)
			    ? (millis() - devices[i].last_rx_at_ms) / 1000UL : 65535UL;
			int is_online = (devices[i].last_rx_at_ms > 0) &&
			    (millis() - devices[i].last_rx_at_ms) < 15UL * 60UL * 1000UL ? 1 : 0;
			emit_zigbee_device_json_head(devices[i], ieee_str);
			bfill.emit_p(PSTR("\"discovered_at\":$L,\"last_rx_s\":$L,\"online\":$D,"),
			             (unsigned long)devices[i].discovered_at, last_rx_age_s, is_online);
			emit_zigbee_device_json_tail(devices[i]);
			emit_zigbee_logical_devices(OTF_PARAMS, devices[i].ieee_addr);
			bfill.emit_p(PSTR("}"));
			send_packet(OTF_PARAMS);
			out_count++;
		}
		bfill.emit_p(PSTR("],\"count\":$D}"), out_count);
		delete[] devices;
	} else {
		bfill.emit_p(PSTR("{\"error\":\"out of memory\"}"));
	}

	send_packet(OTF_PARAMS);
	handle_return(HTML_OK);
}

/**
 * zo
 * @brief Open Zigbee network for pairing
 * Parameters: duration (seconds, default 60)
 */
void server_zigbee_open_network(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	uint16_t duration = 60;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("duration"), true)) {
		int parsed = atoi(tmp_buffer);
		if (parsed < 0) parsed = 0;
		// duration=0 keeps semantics of explicit close (handled in
		// sensor_zigbee_open_network). Pairing physical devices like the
		// GX02 valve typically needs 30-90s, so cap at 180s.
		if (parsed > 180) parsed = 180;
		duration = (uint16_t)parsed;
	}

	bool channel_changed = false;
	uint8_t requested_channel = 0;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("channel"), true)) {
		int parsed = atoi(tmp_buffer);
		if (parsed == 0 || (parsed >= 11 && parsed <= 26)) {
			requested_channel = (uint8_t)parsed;
			uint8_t current_conf = sensor_zigbee_gw_get_configured_channel();
			if (requested_channel != current_conf) {
				channel_changed = true;
				sensor_zigbee_gw_set_configured_channel(requested_channel);
				// Erase NVRAM to force network creation/rebuild on new channel
				sensor_zigbee_gw_factory_reset();
			}
		}
	}

	if (channel_changed) {
		bfill.emit_p(PSTR("{\"result\":1,\"rebooting\":1,\"channel\":$D}"), (int)requested_channel);
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);
		reboot_in(1500, REBOOT_CAUSE_WEB);
		return;
	}

	// wifi_off=1 requests a WiFi-off join: only honoured on a WiFi-connected
	// Zigbee gateway (Ethernet gateways keep WiFi irrelevant and never need it).
	bool wifi_off = false;
	if (duration > 0 && findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("wifi_off"), true)) {
		wifi_off = (atoi(tmp_buffer) != 0);
	}

	if (wifi_off && ieee802154_is_zigbee_gw() && !useEth) {
		sensor_zigbee_gw_start_wifi_off_join(duration);
		bfill.emit_p(PSTR("{\"result\":1,\"wifi_off\":1,\"duration\":$D}"), duration);
		send_packet(OTF_PARAMS);
		handle_return(HTML_OK);
		return;
	}

	sensor_zigbee_open_network(duration);

	bfill.emit_p(PSTR("{\"result\":1,\"duration\":$D,\"channel\":$D}"), duration, (int)sensor_zigbee_gw_get_channel());

	send_packet(OTF_PARAMS);
	handle_return(HTML_OK);
}

/**
 * zc
 * @brief Clear new device flags
 */
void server_zigbee_clear_flags(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	sensor_zigbee_clear_new_device_flags();
	if (ieee802154_is_zigbee_gw()) {
		// Also close permit-join window so UI scanner cleanup really ends joining.
		sensor_zigbee_open_network(0);
	}

	bfill.emit_p(PSTR("{\"result\":1}"));

	send_packet(OTF_PARAMS);
	handle_return(HTML_OK);
}

#endif // ESP32C5 && OS_ENABLE_ZIGBEE

#if defined(ESP32) && defined(OS_ENABLE_BLE)
/**
 * bd
 * @brief Get list of discovered BLE devices
 * Returns JSON array of discovered devices
 */
void server_ble_discovered_devices(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	BLEDeviceInfo devices[20];
	int count = sensor_ble_get_discovered_devices(devices, 20);
	DEBUG_PRINTF("[BLE][API] /bd count=%d scanning=%d onresult_total=%d discovered_total=%d\n",
	             count,
	             sensor_ble_is_scanning() ? 1 : 0,
	             sensor_ble_onresult_total(),
	             sensor_ble_discovered_count());

	bfill.emit_p(PSTR("{\"devices\":["));

	for (int i = 0; i < count; i++) {
		if (i > 0) bfill.emit_p(PSTR(","));

		char addr_str[18];
		snprintf(addr_str, sizeof(addr_str), "%02X:%02X:%02X:%02X:%02X:%02X",
		         devices[i].address[0], devices[i].address[1], devices[i].address[2],
		         devices[i].address[3], devices[i].address[4], devices[i].address[5]);

		const char* svc_uuid = devices[i].service_uuid;
		if (!svc_uuid) svc_uuid = "";
		const char* svc_name = "";
		if (svc_uuid[0]) {
			svc_name = ble_uuid_to_name(svc_uuid);
		}

		const char* mfr = devices[i].manufacturer;
		if (!mfr) mfr = "";
		const char* mdl = devices[i].model;
		if (!mdl) mdl = "";

		// Name/manufacturer/model come straight from BLE advertisements
		// (unauthenticated radio input) and must be escaped.
		bfill.emit_p(PSTR("{\"address\":\"$S\",\"name\":"), addr_str);
		bfill_emit_json_str(devices[i].name);
		bfill.emit_p(PSTR(",\"rssi\":$D,\"is_new\":$D,\"service_uuid\":"), devices[i].rssi, devices[i].is_new ? 1 : 0);
		bfill_emit_json_str(svc_uuid);
		bfill.emit_p(PSTR(",\"service_name\":"));
		bfill_emit_json_str(svc_name);
		bfill.emit_p(PSTR(",\"manufacturer\":"));
		bfill_emit_json_str(mfr);
		bfill.emit_p(PSTR(",\"model\":"));
		bfill_emit_json_str(mdl);
		bfill.emit_p(PSTR(",\"battery\":$D}"), devices[i].has_adv_data ? devices[i].adv_battery : 0);
		// Stream partial output so a long device list cannot overflow (and
		// truncate) the fixed ether buffer, which would yield invalid JSON.
		if (available_ether_buffer() <= 0) {
			send_packet(OTF_PARAMS);
		}
	}

	bfill.emit_p(PSTR("],\"count\":$D}"), count);

	send_packet(OTF_PARAMS);
	handle_return(HTML_OK);
}

/**
 * bs
 * @brief Start BLE scanning
 * Parameters: duration (seconds, default 10)
 */
void server_ble_start_scan(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	uint16_t duration = 10;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("duration"), true)) {
		duration = atoi(tmp_buffer);
		if (duration < 1) duration = 1;
		if (duration > 300) duration = 300; // Max 5 minutes
	}

	sensor_ble_start_scan(duration);

	bfill.emit_p(PSTR("{\"result\":1,\"duration\":$D}"), duration);

	send_packet(OTF_PARAMS);
	handle_return(HTML_OK);
}

/**
 * bc
 * @brief Clear new device flags
 */
void server_ble_clear_flags(OTF_PARAMS_DEF) {
	if(!api_begin(OTF_PARAMS)) return;

	sensor_ble_clear_new_device_flags();

	bfill.emit_p(PSTR("{\"result\":1}"));

	send_packet(OTF_PARAMS);
	handle_return(HTML_OK);
}
#endif // ENABLE_BLE_SENSOR

typedef void (*URLHandler)(OTF_PARAMS_DEF);

/* Server function urls
 * To save RAM space, each GET command keyword is exactly
 * 2 characters long, with no ending 0
 * The order must exactly match the order of the
 * handler functions below
 */
#if defined(OS_ENABLE_IRRIGATION_EXT)
#define IRRIG_JSON_PARAM_MAX 6144  // upper bound of the url-encoded "json" parameter

static void server_irrig_send(OTF_PARAMS_DEF, const char *section, int sid, int act, bool trace);

/** Shared body of /wb, /lk and /cg: optional "json" parameter replaces the
 *  configuration of the section, the reply is always configuration + state. */
static void server_irrig_section(OTF_PARAMS_DEF, const char *section) {
	char *jbuf = (char*)malloc(IRRIG_JSON_PARAM_MAX);
	if (!jbuf) handle_return(HTML_DATA_MISSING);
	if (findKeyVal(FKV_SOURCE, jbuf, IRRIG_JSON_PARAM_MAX, PSTR("json"), true)) {
		urlDecodeAndUnescape(jbuf);
		bool ok = false;
		{
			JsonDocument doc;
			if (deserializeJson(doc, jbuf) == DeserializationError::Ok) {
				ok = irrig_ext_set(section, doc.as<ArduinoJson::JsonVariantConst>());
			}
		}
		free(jbuf);
		if (!ok) handle_return(HTML_DATA_FORMATERROR);
	} else {
		free(jbuf);
	}

	server_irrig_send(OTF_PARAMS, section, -1, -1, false);
}

/** Sends a section (configuration + state), with the result of an
 *  intervention when act >= 0, or the course of the day of one crop steering zone. */
static void server_irrig_send(OTF_PARAMS_DEF, const char *section, int sid, int act, bool trace) {
	char *out = NULL;
	size_t len = 0;
	bool found = true;
	{
		JsonDocument doc;
		ArduinoJson::JsonObject root = doc.to<ArduinoJson::JsonObject>();
		if (trace) {
			found = irrig_cs_trace((unsigned char)sid, root);
		} else {
			irrig_ext_get(section, root);
			if (act >= 0) {
				ArduinoJson::JsonObject a = root["act"].to<ArduinoJson::JsonObject>();
				a["sid"] = sid;
				a["r"] = act;
			}
		}
		if (found) {
			len = measureJson(doc);
			out = (char*)malloc(len + 1);
			if (out) serializeJson(doc, out, len + 1);
		}
	}
	if (!found) handle_return(HTML_DATA_OUTOFBOUND);
	if (!out) handle_return(HTML_DATA_MISSING);

	rewind_ether_buffer();
	print_header(OTF_PARAMS);
	// send in chunks so the reply never overflows the output buffer
	char chunk[257];
	size_t pos = 0;
	while (pos < len) {
		size_t n = (len - pos) < (sizeof(chunk) - 1) ? (len - pos) : (sizeof(chunk) - 1);
		memcpy(chunk, out + pos, n);
		chunk[n] = 0;
		bfill.emit_p(PSTR("$S"), chunk);
		send_packet(OTF_PARAMS);
		pos += n;
	}
	free(out);
	handle_return(HTML_OK);
}

/**
 * wb
 * Water balance per zone (FAO-56): get/set configuration, state
 * Command: /wb?pw=xxx[&json={...}][&et0=x&rain=x][&sid=x&d=x][&step=1]
 *
 * json: replaces the configuration (url-encoded JSON object)
 * et0, rain: feed today's ET0 / rain in mm by hand (override the sensors for one day)
 * sid, d: set the depletion of zone sid to d mm
 * step=1: close the day now (runs the daily balance step)
 */
void server_irrig_wb(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	float et0 = -1, rain = -1;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("et0"), true)) et0 = atof(tmp_buffer);
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("rain"), true)) rain = atof(tmp_buffer);
	if (et0 >= 0 || rain >= 0) irrig_wb_feed(et0, rain);

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("sid"), true)) {
		int sid = atoi(tmp_buffer);
		if (sid < 0 || sid >= os.nstations) handle_return(HTML_DATA_OUTOFBOUND);
		if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("d"), true)) handle_return(HTML_DATA_MISSING);
		if (!irrig_wb_set_depletion((unsigned char)sid, atof(tmp_buffer))) handle_return(HTML_DATA_OUTOFBOUND);
	}

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("step"), true) && atoi(tmp_buffer) > 0) {
		irrig_wb_step_now();
	}

	server_irrig_section(OTF_PARAMS, "wb");
}

/**
 * lk
 * Leak detection: get/set configuration, state
 * Command: /lk?pw=xxx[&json={...}][&clr=1]
 *
 * json: replaces the configuration (url-encoded JSON object)
 * clr=1: clear a pending alarm and the lockout
 */
void server_irrig_leak(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("clr"), true) && atoi(tmp_buffer) > 0) {
		irrig_leak_clear();
	}
	server_irrig_section(OTF_PARAMS, "lk");
}

/**
 * cg
 * Crop steering: get/set configuration, state, interventions, course of the day
 * Command: /cg?pw=xxx[&json={...}][&sid=x&shot=1][&sid=x&pause=m][&sid=x&fill=x][&sid=x&trace=1]
 *
 * json: replaces the configuration (url-encoded JSON object)
 * sid, shot=1: shot now for zone sid
 * sid, pause=m: pause the zone until minute m of the day (0..1439), pause=-1 resumes
 * sid, fill=1: shots until the target VWC is reached, fill=0 stops that
 * sid, trace=1: reply is the course of the day of the zone instead of the configuration
 *
 * An intervention adds "act":{"sid":x,"r":code} to the reply; r = 0: done,
 * otherwise the reason it was not carried out.
 */
void server_irrig_crop(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	int sid = -1, act = -1;
	bool trace = false;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("sid"), true)) {
		// Interventions start watering: take digits only, not atoi's 0 for "abc" or "".
		// At most 3 digits (stations < 256), so the conversion cannot overflow.
		if (!tmp_buffer[0]) handle_return(HTML_DATA_FORMATERROR);
		for (const char *c = tmp_buffer; *c; c++) {
			if (*c < '0' || *c > '9') handle_return(HTML_DATA_FORMATERROR);
		}
		if (strlen(tmp_buffer) > 3) handle_return(HTML_DATA_OUTOFBOUND);
		sid = (int)strtoul(tmp_buffer, NULL, 10);
		if (sid >= os.nstations) handle_return(HTML_DATA_OUTOFBOUND);
		if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("shot"), true) && atoi(tmp_buffer) > 0) {
			act = irrig_cs_shot((unsigned char)sid);
		} else if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("pause"), true)) {
			long m = atol(tmp_buffer);
			if (m > 1439) handle_return(HTML_DATA_OUTOFBOUND);
			act = irrig_cs_pause((unsigned char)sid, m);
		} else if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("fill"), true)) {
			act = irrig_cs_fill((unsigned char)sid, atoi(tmp_buffer) > 0);
		} else if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("trace"), true) && atoi(tmp_buffer) > 0) {
			trace = true;
		} else {
			handle_return(HTML_DATA_MISSING);
		}
	}
	if (trace) {
		server_irrig_send(OTF_PARAMS, "cs", sid, -1, true);
		return;
	}
	if (act >= 0) {
		server_irrig_send(OTF_PARAMS, "cs", sid, act, false);
		return;
	}
	server_irrig_section(OTF_PARAMS, "cs");
}

/**
 * fs
 * Flow statistics: runs, run time and water volume per station over a period,
 * summed up from the station records of the log.
 * Command: /fs?pw=xxx&hist=n            (the past n days)
 *          /fs?pw=xxx&start=xxx&end=xxx (epoch times, whole days)
 *          optional &sid=x              (one station only)
 *
 * Station records written before this firmware have no volume field; their
 * volume is estimated from flow rate * run time ("est" counts these runs).
 */
void server_flow_stats(OTF_PARAMS_DEF) {
	if(!process_password(OTF_PARAMS)) return;

	unsigned int start, end;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("hist"), true)) {
		int hist = atoi(tmp_buffer);
		if (hist < 0 || hist > 365) handle_return(HTML_DATA_OUTOFBOUND);
		end = os.now_tz() / 86400L;
		start = (end > (unsigned int)hist) ? end - hist : 0;  // clock not set yet: no unsigned wrap-around
	} else {
		if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("start"), true)) handle_return(HTML_DATA_MISSING);
		start = strtoul(tmp_buffer, NULL, 0) / 86400L;
		if (!findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("end"), true)) handle_return(HTML_DATA_MISSING);
		end = strtoul(tmp_buffer, NULL, 0) / 86400L;
		if ((start>end) || (end-start)>365)  handle_return(HTML_DATA_OUTOFBOUND);
	}
	int only_sid = -1;
	if (findKeyVal(FKV_SOURCE, tmp_buffer, TMP_BUFFER_SIZE, PSTR("sid"), true)) {
		only_sid = atoi(tmp_buffer);
		if (only_sid < 0 || only_sid >= MAX_NUM_STATIONS) handle_return(HTML_DATA_OUTOFBOUND);
	}

	struct FlowStat { uint32_t dur; float vol; uint16_t n; uint16_t est; };
	FlowStat *stats = (FlowStat*)calloc(MAX_NUM_STATIONS, sizeof(FlowStat));
	if (!stats) handle_return(HTML_DATA_MISSING);
	const float vpp = os.get_flow_volume_per_pulse();

	for(unsigned int i=start;i<=end;i++) {
		snprintf(tmp_buffer, TMP_BUFFER_SIZE_L , "%d", i);
		make_logfile_name(tmp_buffer);

#if defined(ESP8266) || defined(ESP32)
		File file = LittleFS.open(tmp_buffer, "r");
		if(!file) continue;
#else
		FILE *file = fopen(get_filename_fullpath(tmp_buffer), "rb");
		if(!file) continue;
#endif
		while(true) {
		#if defined(ESP8266) || defined(ESP32)
			int result = file_fgets(file, tmp_buffer, TMP_BUFFER_SIZE);
			if (result <= 0) { file.close(); break; }
			tmp_buffer[result]=0;
		#else
			if(!fgets(tmp_buffer, TMP_BUFFER_SIZE, file)) { fclose(file); break; }
		#endif
			// station record: [pid,sid,duration,endtime(,flow rate(,volume))]
			// every other record has a quoted type name in the second field
			char *p = tmp_buffer;
			if (*p != '[') continue;
			char *e;
			strtol(p + 1, &e, 10);                 // program
			if (*e != ',' || e[1] == '"') continue;
			long sid = strtol(e + 1, &e, 10);
			if (*e != ',' || sid < 0 || sid >= MAX_NUM_STATIONS) continue;
			if (only_sid >= 0 && sid != only_sid) continue;
			unsigned long dur = strtoul(e + 1, &e, 10);
			if (*e != ',') continue;
			strtoul(e + 1, &e, 10);                // end time
			FlowStat &fs = stats[sid];
			if (fs.n < 0xFFFF) fs.n++;
			fs.dur += dur;
			if (*e != ',') continue;               // no flow sensor at that time
			float rate = strtod(e + 1, &e);        // pulses per minute
			if (*e == ',') {
				fs.vol += strtod(e + 1, &e);
			} else if (rate > 0) {
				fs.vol += rate * vpp * (float)dur / 60.0f;
				if (fs.est < 0xFFFF) fs.est++;
			}
		}
	}

	rewind_ether_buffer();
	print_header(OTF_PARAMS);
	bfill.emit_p(PSTR("{\"start\":$L,\"end\":$L,\"fpr\":$D,\"stations\":["),
		(unsigned long)start * 86400UL, (unsigned long)end * 86400UL + 86399UL, os.get_flow_pulse_rate_100());
	unsigned long tn = 0, tdur = 0;
	float tvol = 0;
	bool comma = false;
	char vbuf[24], abuf[24];
	for (int sid = 0; sid < MAX_NUM_STATIONS; sid++) {
		const FlowStat &fs = stats[sid];
		if (!fs.n) continue;
		tn += fs.n; tdur += fs.dur; tvol += fs.vol;
		snprintf(vbuf, sizeof(vbuf), "%.2f", fs.vol);
		snprintf(abuf, sizeof(abuf), "%.2f", fs.dur ? fs.vol * 60.0f / (float)fs.dur : 0.0f);
		if (comma) bfill.emit_p(PSTR(","));
		comma = true;
		bfill.emit_p(PSTR("{\"sid\":$D,\"n\":$D,\"dur\":$L,\"vol\":$S,\"avg\":$S,\"est\":$D}"),
			sid, (int)fs.n, (unsigned long)fs.dur, vbuf, abuf, (int)fs.est);
		if (available_ether_buffer() <= 0) send_packet(OTF_PARAMS);
	}
	free(stats);
	snprintf(vbuf, sizeof(vbuf), "%.2f", tvol);
	bfill.emit_p(PSTR("],\"total\":{\"n\":$L,\"dur\":$L,\"vol\":$S}}"), tn, tdur, vbuf);
	handle_return(HTML_OK);
}
#endif // OS_ENABLE_IRRIGATION_EXT

const char _url_keys[] PROGMEM =
	"cv"
	"jc"
	"dp"
	"cp"
	"cr"
	"mp"
	"up"
	"jp"
	"co"
	"jo"
	"sp"
	"js"
	"cm"
	"cs"
	"jn"
	"je"
	"jl"
	"dl"
	"su"
	"cu"
	"ja"
	"jw"
	"pq"
	"sc"
	"sl"
	"sg"
	"sr"
	"sa"
	"so"
	"sn"
	"sb"
	"sd"
	"se"
	"sf"
	"du"
	"sh"
	"sx"
    "db"
    "dg"
	"is"
	"ig"
	"ap"  // universal app/UI config store: get JSON
	"au"  // universal app/UI config store: merge/update JSON
	"mc"
	"ml"
	"mt"
	"od"  // persist display order of sensors/monitors/program adjustments
	"nl"  // notification event log (mobile app push/local notifications)
#if defined(ESP32C5)
	"ir"  // IEEE 802.15.4: get radio config
	"iw"  // IEEE 802.15.4: set radio mode (+ reboot)
#endif
#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
	"zj"  // Zigbee Client: join/search network
	"zs"  // Zigbee: get connection status
	"zl"  // Zigbee Client: leave/disconnect network
	"zg"  // Zigbee Gateway: manage devices
	"zd"  // Zigbee: get discovered devices
	"zo"  // Zigbee: open network
	"zc"  // Zigbee: clear new device flags
#endif
#if defined(ESP32) && defined(OS_ENABLE_BLE)
	"bd"  // BLE: get discovered devices
	"bs"  // BLE: start scan
	"bc"  // BLE: clear new device flags
#endif
#if defined(ESP32) && defined(ENABLE_MATTER)
	"jm"  // Matter: get pairing information
	"mm"  // Matter: open commissioning window
	"md"  // Matter: remove commissioning/fabrics
	"mk"  // Matter: write matter_kvs partition
#endif
#if defined(ESP32) && defined(ENABLE_RAINMAKER)
	"rk"  // RainMaker: get status
	"rp"  // RainMaker: start user-node provisioning
	"ru"  // RainMaker: unlink account mapping
#endif
#if defined(ESP32) || defined(ESP8266)
	"uc"  // Online update: check for update
	"uu"  // Online update: start update
	"us"  // Online update: get status
	#endif
#if defined(ESP32)
	"tg"  // TLS cert: get certificate info
	"tl"  // TLS cert: upload custom cert+key (PEM)
	"td"  // TLS cert: delete custom cert
	"ta"  // ACME/Let's Encrypt: get config+status
	"tc"  // ACME/Let's Encrypt: set config
	"tx"  // ACME/Let's Encrypt: delete all ACME data
#endif
#if defined(ESP32) || defined(ESP8266)
	"ub"  // OTA backup: get config backup JSON
#endif
#if defined(ESP32) || defined(OSPI)
	"fy"
	"fc"
	"gl"
	"ga"
	"ul"  // on-device web UI: status, install, remove
#elif defined(ESP8266)
	"fy"
	"fc"
#endif
#if defined(OS_ENABLE_IRRIGATION_EXT)
	"wb"  // water balance per zone: configuration and state
	"lk"  // leak detection: configuration and state
	"cg"  // crop steering: configuration and state
	"fs"  // flow statistics per station and period
#endif
#if defined(OS_ACCESS_KEYS)
	"ka"  // access keys: list
	"kc"  // access keys: create
	"kd"  // access keys: delete
#endif
	;

// Server function handlers
// PROGMEM: keeps the 216-byte handler table out of DRAM on ESP8266.
const URLHandler urls[] PROGMEM = {
	server_change_values,   // cv
	server_json_controller, // jc
	server_delete_program,  // dp
	server_change_program,  // cp
	server_change_runonce,  // cr
	server_manual_program,  // mp
	server_moveup_program,  // up
	server_json_programs,   // jp
	server_change_options,  // co
	server_json_options,    // jo
	server_change_password, // sp
	server_json_status,     // js
	server_change_manual,   // cm
	server_change_stations, // cs
	server_json_stations,   // jn
	server_json_station_special,// je
	server_json_log,        // jl
	server_delete_log,      // dl
	server_view_scripturl,  // su
	server_change_scripturl,// cu
	server_json_all,        // ja
	server_json_water,      // jw
	server_pause_queue,     // pq
	server_sensor_config,//sc
	server_sensor_list,//sl
	server_sensor_get,//sg
	server_sensor_readnow,//sr
	server_set_sensor_address,//sa
	server_sensorlog_list,//so
	server_sensorlog_clear,//sn
	server_sensorprog_config,//sb
	server_sensorprog_calc,//sd
	server_sensorprog_list,//se
	server_sensor_types,//sf
	server_usage,//du
	server_sensorprog_types,//sh
	server_sensorconfig_backup,//sx
	server_json_debug,      // db
	server_json_debug_log,  // dg
	server_influx_set,// is
	server_influx_get,// ig
	server_app_config_get,// ap
	server_app_config_set,// au
	server_monitor_config, // mc
	server_monitor_list, // ml
	server_monitor_types, // mt
	server_config_order, // od
	server_notification_log, // nl
#if defined(ESP32C5)
	server_ieee802154_get, // ir
	server_ieee802154_set, // iw
#endif
#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
	server_zigbee_join_network, // zj
	server_zigbee_status, // zs
	server_zigbee_leave_network, // zl
	server_zigbee_gw_manage, // zg
	server_zigbee_discovered_devices, // zd
	server_zigbee_open_network, // zo
	server_zigbee_clear_flags, // zc
#endif
#if defined(ESP32) && defined(OS_ENABLE_BLE)
	server_ble_discovered_devices, // bd
	server_ble_start_scan, // bs
	server_ble_clear_flags, // bc
#endif
#if defined(ESP32) && defined(ENABLE_MATTER)
	server_json_matter, // jm
	server_matter_commission, // mm
	server_matter_decommission, // md
	server_matter_write_kvs, // mk
#endif
#if defined(ESP32) && defined(ENABLE_RAINMAKER)
	server_json_rainmaker, // rk
	server_rainmaker_provision, // rp
	server_rainmaker_unlink, // ru
#endif
#if defined(ESP32) || defined(ESP8266)
	server_update_check, // uc
	server_update_upgrade, // uu
	server_update_status, // us
	#endif
#if defined(ESP32)
	server_cert_get, // tg
	server_cert_upload, // tl
	server_cert_delete, // td
	server_acme_get, // ta
	server_acme_set, // tc
	server_acme_delete, // tx
#endif
#if defined(ESP32) || defined(ESP8266)
	server_backup_get, // ub
#endif
#if defined(ESP32) || defined(OSPI)
	server_fyta_query_plants, // fy
	server_fyta_get_credentials, //fc
	server_gardena_query_locations, // gl
	server_gardena_get_credentials, // ga
	server_ui_local, // ul
#elif defined(ESP8266)
	server_fyta_query_plants, // fy
	server_fyta_get_credentials, //fc
#endif
#if defined(OS_ENABLE_IRRIGATION_EXT)
	server_irrig_wb,    // wb
	server_irrig_leak,  // lk
	server_irrig_crop,  // cg
	server_flow_stats,  // fs
#endif
#if defined(OS_ACCESS_KEYS)
	server_access_keys_list,   // ka
	server_access_keys_create, // kc
	server_access_keys_delete, // kd
#endif
};

void server_api_dispatch(OTF_PARAMS_DEF);

static int find_url_handler_index(char k0, char k1) {
	for (unsigned char i = 0; i < sizeof(urls) / sizeof(URLHandler); i++) {
		if (pgm_read_byte(_url_keys + 2 * i) == k0 &&
			pgm_read_byte(_url_keys + 2 * i + 1) == k1) {
			return i;
		}
	}
	return -1;
}

/** Register the two-letter API table on the OTF router and, if requested,
 *  the platform-specific extra endpoints (MCP, IEEE 802.15.4, Zigbee).
 *  Shared by start_server_client(), start_server_ap() and initialize_otf(). */
static void register_api_handlers(bool with_platform_handlers) {
	if (with_platform_handlers) {
#if !defined(DISABLE_MCP)
		// MCP (Model Context Protocol) JSON-RPC endpoint
		otf->on("/mcp", server_mcp_handler, OTF::OTF_HTTP_POST);
		otf->on("/mcp", server_mcp_get_handler, OTF::OTF_HTTP_GET);
		otf->on("/mcp", server_mcp_options_handler, OTF::OTF_HTTP_OPTIONS);
		otf->on("/mcp", server_mcp_delete_handler, OTF::OTF_HTTP_DELETE);
#endif
#if defined(ESP32C5)
		otf->on("/ir", server_ieee802154_get);
		otf->on("/iw", server_ieee802154_set);
#endif
#if defined(ESP32C5) && defined(OS_ENABLE_ZIGBEE)
		otf->on("/zj", server_zigbee_join_network);
		otf->on("/zs", server_zigbee_status);
		otf->on("/zl", server_zigbee_leave_network);
		otf->on("/zg", server_zigbee_gw_manage);
		otf->on("/zd", server_zigbee_discovered_devices);
		otf->on("/zo", server_zigbee_open_network);
		otf->on("/zc", server_zigbee_clear_flags);
#endif
	}
	// all two-letter handlers go through the dispatcher
	char uri[4];
	uri[0]='/';
	uri[3]=0;
	for(unsigned char i=0;i<sizeof(urls)/sizeof(URLHandler);i++) {
		uri[1]=pgm_read_byte(_url_keys+2*i);
		uri[2]=pgm_read_byte(_url_keys+2*i+1);
		otf->on(uri, server_api_dispatch);
	}
	// three-letter endpoints of the upstream "Expanded Sensor" API (2.2.1(5))
	otf->on("/jsn", server_json_sensors);
	otf->on("/csn", server_change_sensor);
	otf->on("/dsn", server_delete_sensor);
	otf->on("/jsl", server_json_sensor_log);
	otf->on("/dsl", server_delete_sensor_log);
	otf->on("/jsd", server_json_sensor_desc);
	otf->on("/jpa", server_json_program_adj);
}

void server_api_dispatch(OTF_PARAMS_DEF) {
	const char* path = req.getPath();

	if (!path || path[0] != '/' || path[1] == 0 || path[2] == 0) {
		otf_send_result(OTF_PARAMS, HTML_PAGE_NOT_FOUND);
		return;
	}

	const int idx = find_url_handler_index(path[1], path[2]);
	if (idx < 0) {
		otf_send_result(OTF_PARAMS, HTML_PAGE_NOT_FOUND);
		return;
	}

#if defined(LOOP_PROF)
	char lp_path[16];  // the handler reuses the buffer path points into
	strncpy(lp_path, path, sizeof(lp_path) - 1);
	lp_path[sizeof(lp_path) - 1] = 0;
	uint32_t lp_t0 = millis();
#endif
	((URLHandler)pgm_read_ptr(&urls[idx]))(OTF_PARAMS);
	LOOP_PROF_HTTP(lp_path, millis() - lp_t0, req.isCloudRequest());
}

// handle Ethernet request
#if defined(ESP8266) || defined(ESP32)
void on_firmware_update(OTF_PARAMS_DEF) {
	if(req.isCloudRequest()) {
		otf_send_result(OTF_PARAMS, HTML_NOT_PERMITTED, "fw update");
		return;
	}
	print_header_compressed_html(OTF_PARAMS, update_html_gz_len);
	res.writeBodyData((const __FlashStringHelper*)update_html_gz, update_html_gz_len);
}

// Selected OTA partition label for current upload ("matter" | "zigbee" | "").
// Stored here so on_firmware_upload_fin can access it after the multipart is done.
// Accepted slot args from UI/client: ota0|ota1 (preferred), zigbee|matter (legacy).
static const char* s_ota_slot = "";   // points to a string literal

// Captures the submitted password from the multipart upload request so the
// completion callback can still verify auth after the upload body has been parsed.
static char* s_ota_password = NULL;   // heap copy, only alive during an upload

static void ota_set_password(const char* pw) {
	free(s_ota_password);
	s_ota_password = (pw && pw[0]) ? strdup(pw) : NULL;
}

// Tracks whether we suspended MQTT (to free RAM / stop WiFi contention) at the
// start of a firmware upload so it is only resumed when the update is aborted or
// fails (a successful update reboots the device). See on_firmware_upload().
static bool s_ota_services_suspended = false;

// Resume services suspended for the duration of a firmware upload. Safe to call
// unconditionally; only acts if we actually suspended. OSMqtt::resume() defers
// the reconnect to the main loop, so it is safe from inside an HTTP handler.
static void ota_resume_services() {
	if (s_ota_services_suspended) {
		OSMqtt::resume();
		s_ota_services_suspended = false;
	}
}

#if defined(ESP32C5)
#include <esp_ota_ops.h>
#include <esp_partition.h>
static esp_ota_handle_t s_esp_ota_handle = 0;
static const esp_partition_t* s_esp_ota_partition = nullptr;
static bool s_esp_ota_running = false;
static bool s_esp_ota_error = false;
#endif

static const char* normalize_ota_slot_arg(const String& slotArgRaw) {
	String slotArg = slotArgRaw;
	slotArg.toLowerCase();
	if (slotArg == "ota0" || slotArg == "zigbee") return "zigbee";
	if (slotArg == "ota1" || slotArg == "matter") return "matter";
	return "";
}

/** Optional integrity check for manual uploads (/update): the client may pass
 *  sha256=<64 hex> as a form field; the digest is computed over the stream and
 *  compared before the image is activated (ticket YXH-BU6-G5P6). Unsigned and
 *  unhashed uploads stay possible. */
#if defined(ESP8266)
static br_sha256_context s_upload_sha_ctx;
#elif defined(ESP32)
static mbedtls_sha256_context s_upload_sha_ctx;
#endif
static bool s_upload_sha_active = false;
static char s_upload_sha_hex[65] = {0};

static void upload_sha_begin() {
#if defined(ESP8266)
	br_sha256_init(&s_upload_sha_ctx);
	s_upload_sha_active = true;
#elif defined(ESP32)
	mbedtls_sha256_init(&s_upload_sha_ctx);
	s_upload_sha_active = (mbedtls_sha256_starts(&s_upload_sha_ctx, 0) == 0);
#endif
	s_upload_sha_hex[0] = 0;
}
static void upload_sha_update(const uint8_t* data, size_t len) {
	if (!s_upload_sha_active) return;
#if defined(ESP8266)
	br_sha256_update(&s_upload_sha_ctx, data, len);
#elif defined(ESP32)
	mbedtls_sha256_update(&s_upload_sha_ctx, data, len);
#endif
}
static void upload_sha_finish() {
	if (!s_upload_sha_active) return;
	unsigned char digest[32];
#if defined(ESP8266)
	br_sha256_out(&s_upload_sha_ctx, digest);
#elif defined(ESP32)
	mbedtls_sha256_finish(&s_upload_sha_ctx, digest);
	mbedtls_sha256_free(&s_upload_sha_ctx);
#endif
	for (int i = 0; i < 32; i++) snprintf(s_upload_sha_hex + i * 2, 3, "%02x", digest[i]);
	s_upload_sha_active = false;
}

void on_firmware_upload_fin() {
	String submitted_pw = s_ota_password ? s_ota_password : "";
	if (submitted_pw.length() == 0 && update_server->hasArg("pw")) {
		submitted_pw = update_server->arg("pw");
	}
	DEBUG_PRINTF("[OTA] auth check: saved_pw=%d has_arg_pw=%d pw_len=%u\n",
		s_ota_password != NULL, update_server->hasArg("pw"), (unsigned int)submitted_pw.length());
	if (update_server->args() > 0) {
		for (int i = 0; i < update_server->args(); ++i) {
			DEBUG_PRINTF("[OTA] arg[%d] name='%s' value='%s'\n", i,
				update_server->argName(i).c_str(), update_server->arg(i).c_str());
		}
	}

	bool upd_locked = en18031_login_locked();
	bool upd_pw_ok = !upd_locked && submitted_pw.length() > 0 && os.password_verify(submitted_pw.c_str());
#if defined(OS_ACCESS_KEYS)
	// an access key with role "control + firmware" may update the firmware too
	if(!upd_pw_ok && !upd_locked && submitted_pw.length() > 0 && ak_verify(submitted_pw.c_str()) >= AK_ROLE_FIRMWARE) upd_pw_ok = true;
#endif
	if(upd_pw_ok) en18031_login_ok(); else if(!upd_locked && submitted_pw.length() > 0) en18031_login_fail();
#if !EN18031_COMPLIANCE
	if (!upd_locked && os.iopts[IOPT_IGNORE_PASSWORD]) upd_pw_ok = true; // password check disabled by the user
#endif
	if (!upd_pw_ok) {
		update_server_send_result(HTML_UNAUTHORIZED);
#if defined(ESP32C5)
		if (s_esp_ota_running) {
			esp_ota_abort(s_esp_ota_handle);
			s_esp_ota_running = false;
		}
#else
		Update.end(false);
#endif
		ota_resume_services();
		ota_set_password(NULL);
		s_ota_slot = "";
		return;
	}

	// Optional SHA-256 supplied by the client: reject the image before activation.
	if (update_server->hasArg("sha256")) {
		String want = update_server->arg("sha256");
		want.trim();
		if (want.length() == 64 && (s_upload_sha_hex[0] == 0 || strcasecmp(want.c_str(), s_upload_sha_hex) != 0)) {
			DEBUG_PRINTF("[OTA] SHA-256 mismatch: expected %s got %s\n", want.c_str(), s_upload_sha_hex);
			update_server_send_result(HTML_UPLOAD_FAILED, "sha256");
#if defined(ESP32C5)
			if (s_esp_ota_running) {
				esp_ota_abort(s_esp_ota_handle);
				s_esp_ota_running = false;
			}
#else
			Update.end(false);
#endif
			ota_resume_services();
			ota_set_password(NULL);
			s_ota_slot = "";
			delay(250);
			return;
		}
	}

#if defined(ESP32C5)
	if (s_esp_ota_error || !s_esp_ota_running) {
		update_server_send_result(HTML_UPLOAD_FAILED);
		if (s_esp_ota_running) {
			esp_ota_abort(s_esp_ota_handle);
			s_esp_ota_running = false;
		}
		delay(250);
		return;
	}

	esp_err_t err = esp_ota_end(s_esp_ota_handle);
	s_esp_ota_running = false;
	if (err != ESP_OK) {
		DEBUG_PRINTF("[OTA-C5] esp_ota_end failed: %d\n", err);
		update_server_send_result(HTML_UPLOAD_FAILED);
		delay(250);
		return;
	}
#else
	// finish update and check error
	if(!Update.end(true) || Update.hasError()) {
		update_server_send_result(HTML_UPLOAD_FAILED);
		ota_resume_services();
		delay(250); // allow UI to receive the error code
		return;
	}
#endif

#if defined(ESP32C5)
	// Update the boot-variant config to match the slot that was just flashed
	if (strcmp(s_ota_slot, "zigbee") == 0) {
		ieee802154_select_otf_boot_variant(IEEE802154BootVariant::ZIGBEE);
	} else if (strcmp(s_ota_slot, "matter") == 0) {
		ieee802154_select_otf_boot_variant(IEEE802154BootVariant::MATTER);
	}
#endif

	ota_set_password(NULL);
	s_ota_slot = "";
	update_server_send_result(HTML_SUCCESS);
	delay(1000); // so the UI has time to receive the success code
	os.reboot_dev(REBOOT_CAUSE_FWUPDATE);
}

void on_update_options() {
	update_server_send_cors();
	update_server->sendHeader(F("Access-Control-Max-Age"), F("10000"));
	update_server->sendHeader(F("Access-Control-Allow-Methods"), F("POST,GET,OPTIONS"));
	update_server->sendHeader(F("Access-Control-Allow-Headers"), F("Origin, X-Requested-With, Content-Type, Accept"));
	update_server->send_P(200, PSTR("text/plain"), PSTR(""));
}

void on_update_capabilities() {
	update_server_send_cors();
#if defined(ESP32C5)
	update_server->send_P(200, PSTR("application/json"), PSTR("{\"dualOta\":1,\"uploadPort\":8080,\"platform\":\"esp32c5\"}"));
#elif defined(ESP32)
	update_server->send_P(200, PSTR("application/json"), PSTR("{\"dualOta\":0,\"uploadPort\":8080,\"platform\":\"esp32\"}"));
#else
	update_server->send_P(200, PSTR("application/json"), PSTR("{\"dualOta\":0,\"uploadPort\":8080,\"platform\":\"esp8266\"}"));
#endif
}

void on_firmware_upload() {
	HTTPUpload& upload = update_server->upload();
	if(upload.status == UPLOAD_FILE_START){
		upload_sha_begin();
#if !defined(ESP32C5)
		// Free RAM and stop network contention before flashing. On the
		// memory-tight ESP8266 an active MQTT client (PubSubClient buffer +
		// WiFiClient, ~7 KB) competing for the network made the FIRST upload
		// attempt stall while a later retry succeeded (ticket 305). On wired
		// (W5500 TOE) units this was originally gated behind WIFI_MODE_STA and
		// therefore skipped, so MQTT/sensors kept running during the flash write
		// and made the OTA upload flaky (random "aborted"/hang mid-transfer).
		// Free the RAM regardless of WiFi vs Ethernet. Suspend MQTT (frees heap)
		// and close UDP sockets (NTP/mDNS). resume() is deferred to the main loop
		// and only runs if the update is aborted/failed; a successful update
		// reboots the device.
		if (OSMqtt::enabled()) {
			OSMqtt::suspend();
			s_ota_services_suspended = true;
		}
#if defined(ESP8266)
		WiFiUDP::stopAll();
#endif
#endif
		DEBUG_PRINT(F("upload: "));
		DEBUG_PRINTLN(upload.filename);
		// Read target OTA slot from UI/client and normalize it.
		// Preferred values: ota0|ota1. Legacy values: zigbee|matter.
		String slotArg = update_server->hasArg("slot") ? update_server->arg("slot") : "";
		s_ota_slot = normalize_ota_slot_arg(slotArg);
		ota_set_password(update_server->hasArg("pw") ? update_server->arg("pw").c_str() : NULL);
#if defined(ESP32C5)
		// On the dual-OTA ESP32-C5 board, target explicit OTA slots:
		// ota0 -> zigbee partition @ 0x10000
		// ota1 -> matter partition @ 0x3A0000
		const bool slot_zigbee = (strcmp(s_ota_slot, "zigbee") == 0);
		const char* partLabel = slot_zigbee ? "zigbee" : "matter";
		esp_partition_subtype_t subtype = slot_zigbee
			? ESP_PARTITION_SUBTYPE_APP_OTA_0
			: ESP_PARTITION_SUBTYPE_APP_OTA_1;
		s_esp_ota_partition = esp_partition_find_first(ESP_PARTITION_TYPE_APP, subtype, nullptr);
		s_esp_ota_running = false;
		s_esp_ota_error = false;
		s_esp_ota_handle = 0;

		DEBUG_PRINT(F("OTA target partition: "));
		DEBUG_PRINTLN(partLabel);
		if (s_esp_ota_partition) {
			DEBUG_PRINTF("OTA target address: 0x%06x\n", (unsigned)s_esp_ota_partition->address);
			esp_err_t err = esp_ota_begin(s_esp_ota_partition, OTA_SIZE_UNKNOWN, &s_esp_ota_handle);
			if (err == ESP_OK) {
				s_esp_ota_running = true;
				DEBUG_PRINTLN(F("[OTA-C5] esp_ota_begin OK"));
			} else {
				s_esp_ota_error = true;
				DEBUG_PRINTF("[OTA-C5] esp_ota_begin failed: %d\n", err);
			}
		} else {
			s_esp_ota_error = true;
			DEBUG_PRINTLN(F("OTA target partition lookup failed"));
		}
#else
		uint32_t maxSketchSpace = (ESP.getFreeSketchSpace()-0x1000)&0xFFFFF000;
		if(!Update.begin(maxSketchSpace)) {
			DEBUG_PRINT(F("begin failed "));
			DEBUG_PRINTLN(maxSketchSpace);
		}
#endif

	} else if(upload.status == UPLOAD_FILE_WRITE) {
		DEBUG_PRINT(F("."));
		upload_sha_update(upload.buf, upload.currentSize);
#if defined(ESP32C5)
		if (s_esp_ota_running && !s_esp_ota_error) {
			esp_err_t err = esp_ota_write(s_esp_ota_handle, upload.buf, upload.currentSize);
			if (err != ESP_OK) {
				s_esp_ota_error = true;
				DEBUG_PRINTF("\n[OTA-C5] esp_ota_write failed: %d\n", err);
			}
		}
#else
		if(Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
			DEBUG_PRINTLN(F("size mismatch"));
		}
#endif
#if (defined(ESP8266) || defined(ESP32)) && defined(USE_SSD1306)
		// Render a throttled full-screen progress bar directly here: the upload
		// runs inside this HTTP handler so do_loop() (and its OTA display hook)
		// does not run until the transfer completes.
		{
			static uint32_t last_up_disp = 0;
			if(millis() - last_up_disp > 400) {
				last_up_disp = millis();
				size_t total = 0;
				#if defined(ESP32)
				total = update_server ? (size_t)update_server->clientContentLength() : 0;
				#elif defined(ESP8266)
				// ESP8266WebServer exposes multipart request length via HTTPUpload.
				total = upload.contentLength;
				#endif
				int pct = (total > 0) ? (int)((uint64_t)upload.totalSize * 100 / total) : -1;
				if(pct > 100) pct = 100;
				os.lcd_print_ota_progress(pct, "Uploading");
			}
		}
#endif

	} else if(upload.status == UPLOAD_FILE_END) {
		upload_sha_finish();

		DEBUG_PRINTLN(F("completed"));
#if (defined(ESP8266) || defined(ESP32)) && defined(USE_SSD1306)
		os.lcd_print_ota_progress(100, "Flashing");
#endif

	} else if(upload.status == UPLOAD_FILE_ABORTED){
#if defined(ESP32C5)
		if (s_esp_ota_running) {
			esp_ota_abort(s_esp_ota_handle);
			s_esp_ota_running = false;
		}
#else
		Update.end();
#endif
		ota_resume_services();  // update abandoned: bring MQTT back
		DEBUG_PRINTLN(F("aborted"));
	}
	delay(0);
}

#if defined(ESP32) && defined(UI_LOCAL_SUPPORTED)
// ---- /uf: upload of a signed UI package (ui.tar) on the update server --------
// Same pattern as /update: the multipart body is streamed into the installer
// (ui_local_install_write), the password and the base64 signature arrive as
// form fields and are checked when the upload is complete. Nothing is
// activated unless the password is right and the signature verifies.
static char* s_uf_password = NULL;   // heap copy, alive only during an upload
static bool  s_uf_failed = false;

static void uf_set_password(const char* pw) {
	free(s_uf_password);
	s_uf_password = (pw && pw[0]) ? strdup(pw) : NULL;
}

void on_ui_upload() {
	HTTPUpload& upload = update_server->upload();
	if (upload.status == UPLOAD_FILE_START) {
		s_uf_failed = false;
		uf_set_password(update_server->hasArg("pw") ? update_server->arg("pw").c_str() : NULL);
		DEBUG_PRINT(F("[UI] upload: "));
		DEBUG_PRINTLN(upload.filename);
		size_t total = update_server->clientContentLength();
		if (ui_local_install_busy() || !ui_local_install_begin(total > 1024 ? (uint32_t)(total - 1024) : 0, "upload")) {
			s_uf_failed = true;
		}
	} else if (upload.status == UPLOAD_FILE_WRITE) {
		if (!s_uf_failed && !ui_local_install_write(upload.buf, upload.currentSize)) s_uf_failed = true;
	} else if (upload.status == UPLOAD_FILE_END) {
		DEBUG_PRINTLN(F("[UI] upload complete"));
	} else if (upload.status == UPLOAD_FILE_ABORTED) {
		if (!s_uf_failed) ui_local_install_abort("Upload aborted");
		s_uf_failed = true;
	}
	delay(0);
}

void on_ui_upload_fin() {
	String submitted_pw = s_uf_password ? s_uf_password : "";
	if (submitted_pw.length() == 0 && update_server->hasArg("pw")) submitted_pw = update_server->arg("pw");
	uf_set_password(NULL);
	bool locked = en18031_login_locked();
	bool pw_ok = !locked && submitted_pw.length() > 0 && os.password_verify(submitted_pw.c_str());
#if defined(OS_ACCESS_KEYS)
	if (!pw_ok && !locked && submitted_pw.length() > 0 && ak_verify(submitted_pw.c_str()) >= AK_ROLE_FIRMWARE) pw_ok = true;
#endif
	if (pw_ok) en18031_login_ok(); else if (!locked && submitted_pw.length() > 0) en18031_login_fail();
#if !EN18031_COMPLIANCE
	if (!locked && os.iopts[IOPT_IGNORE_PASSWORD]) pw_ok = true;
#endif
	if (!pw_ok) {
		if (!s_uf_failed) ui_local_install_abort("Unauthorized");
		update_server_send_result(HTML_UNAUTHORIZED);
		return;
	}
	if (s_uf_failed) {
		update_server_send_result(HTML_UPLOAD_FAILED, ui_local_install_state().message);
		return;
	}
	String sig = update_server->hasArg("sig") ? update_server->arg("sig") : String();
	if (ui_local_install_finish(sig.length() ? sig.c_str() : NULL)) {
		update_server_send_result(HTML_SUCCESS, ui_local_version());
	} else {
		update_server_send_result(HTML_UPLOAD_FAILED, ui_local_install_state().message);
	}
}
#endif // ESP32 && UI_LOCAL_SUPPORTED

void start_server_client() {
	DEBUG_PRINTLN(F("[SERVER] start_server_client() called"));
	if(!otf) {
		DEBUG_PRINTLN(F("[SERVER] ERROR: otf is NULL!"));
		return;
	}
	DEBUG_PRINTLN(F("[SERVER] otf is valid"));
	static bool callback_initialized = false;

	if(!callback_initialized) {
		DEBUG_PRINTLN(F("[SERVER] Registering callbacks..."));
		otf->on("/", server_home);  // handle home page
		otf->on("/index.html", server_home);
		otf->on("/update", on_firmware_update, OTF::OTF_HTTP_GET); // handle firmware update
		update_server->on("/update", HTTP_POST, on_firmware_upload_fin, on_firmware_upload);
		update_server->on("/update", HTTP_OPTIONS, on_update_options);
		update_server->on("/upcap", HTTP_GET, on_update_capabilities);
		update_server->on("/upcap", HTTP_OPTIONS, on_update_options);
		otf->on("/js/hasher.js", on_hasher_js);  // MD5 helper for /su (offline)
#if defined(ESP32)
		otf->on("/ca.der", on_serve_cert);  // CA cert download for HTTPS trust setup
		otf->onMissingPage(on_missing_page); // /ui/* = on-device web UI
		update_server->on("/uf", HTTP_POST, on_ui_upload_fin, on_ui_upload);  // UI package upload
		update_server->on("/uf", HTTP_OPTIONS, on_update_options);
#endif
		register_api_handlers(true);
		callback_initialized = true;

		// Start HTTP/HTTPS server (WICHTIG: nach Callbacks registrieren!)
		DEBUG_PRINTLN(F("[SERVER] Calling otf->getServer()->begin()..."));
		if(otf->getServer()) {
			otf->getServer()->begin();
			DEBUG_PRINTLN(F("[SERVER] HTTP/HTTPS server started!"));
		} else {
			DEBUG_PRINTLN(F("[SERVER] ERROR: getServer() returned NULL!"));
		}
	}
	DEBUG_PRINTLN(F("[SERVER] Starting update_server..."));
	update_server->begin();
	DEBUG_PRINTLN(F("[SERVER] start_server_client() completed"));
}

void start_server_ap() {
	DEBUG_PRINTLN(F("[SERVER-AP] start_server_ap() called"));
	if(!otf) {
		DEBUG_PRINTLN(F("[SERVER-AP] ERROR: otf is NULL!"));
		return;
	}
	DEBUG_PRINTLN(F("[SERVER-AP] otf is valid"));

	scanned_ssids = scan_network();
	String ap_ssid = get_ap_ssid();
	start_network_ap(ap_ssid.c_str(), NULL);
	delay(500);
	#if EN18031_COMPLIANCE
	// EN 18031-1 ACM: entering setup (AP) mode issues a random device password unless one
	// generated earlier is still pending. It is shown on the display and the setup page
	// (the setup AP itself stays open, it only exists for first-time configuration).
	if(!os.genpw_load()) os.genpw_generate();
	{
		int brace = scanned_ssids.lastIndexOf('}');
		if(brace > 0) {
			String gpw = F(",\"gpw\":\"");
			gpw += os.genpw;
			gpw += F("\"");
			scanned_ssids = scanned_ssids.substring(0, brace) + gpw + scanned_ssids.substring(brace);
		}
	}
	#endif
	otf->on("/", on_ap_home);
	otf->on("/jsap", on_ap_scan);
	otf->on("/ccap", on_ap_change_config);
	otf->on("/jtap", on_ap_try_connect);
	otf->on("/update", on_firmware_update, OTF::OTF_HTTP_GET);
	update_server->on("/update", HTTP_POST, on_firmware_upload_fin, on_firmware_upload);
	update_server->on("/update", HTTP_OPTIONS, on_update_options);
	update_server->on("/upcap", HTTP_GET, on_update_capabilities);
	update_server->on("/upcap", HTTP_OPTIONS, on_update_options);
	otf->onMissingPage(on_ap_home);
	update_server->begin();

	// AP mode only exposes the plain API table (no MCP/Zigbee handlers)
	register_api_handlers(false);

	// Start HTTP/HTTPS server (WICHTIG: nach Callbacks registrieren!)
	DEBUG_PRINTLN(F("[SERVER-AP] Calling otf->getServer()->begin()..."));
	if(otf->getServer()) {
		otf->getServer()->begin();
		DEBUG_PRINTLN(F("[SERVER-AP] HTTP/HTTPS server started!"));
	} else {
		DEBUG_PRINTLN(F("[SERVER-AP] ERROR: getServer() returned NULL!"));
	}

	DEBUG_PRINTLN(F("[SERVER-AP] start_server_ap() completed"));
	os.lcd.setCursor(0, -1);
	os.lcd.print(F("OSAP:"));
	os.lcd.print(ap_ssid);
	#if EN18031_COMPLIANCE
	os.lcd.setCursor(0, 1);
	os.lcd.print(F("PW:"));
	os.lcd.print(os.genpw);
	#endif
	os.lcd.setCursor(0, 2);
	os.lcd.print(WiFi.softAPIP());
}

#endif

#if defined(USE_OTF) && !defined(ARDUINO)
void initialize_otf() {
	if(!otf) return;
	static bool callback_initialized = false;

	if(!callback_initialized) {
		otf->on("/", server_home);  // handle home page
		otf->on("/index.html", server_home);
		otf->on("/js/hasher.js", on_hasher_js);  // MD5 helper for /su
		otf->onMissingPage(on_missing_page); // /ui/* = on-device web UI

		register_api_handlers(true);
		callback_initialized = true;
	}
}
#endif


#if defined(ARDUINO)
#define NTP_NTRIES 3
/** NTP sync request */
#if defined(ESP8266) || defined(ESP32)
// Use esp_sntp API for SNTP synchronization
#if defined(ESP32)
#include "esp_sntp.h"
#endif

static bool ntp_is_valid_ipv4(const unsigned char ip[4]) {
	if ((ip[0] == 0 && ip[1] == 0 && ip[2] == 0 && ip[3] == 0) ||
		(ip[0] == 255 && ip[1] == 255 && ip[2] == 255 && ip[3] == 255)) {
		return false;
	}
	if (ip[0] == 127) return false;
	if (ip[0] == 169 && ip[1] == 254) return false;
	return true;
}

static bool ntp_resolve_primary_server(char* out, size_t out_len, const unsigned char ntpip[4]) {
	if (!out || out_len == 0) return false;
	out[0] = 0;

	if (ntp_is_valid_ipv4(ntpip)) {
		String ntp = IPAddress(ntpip[0], ntpip[1], ntpip[2], ntpip[3]).toString();
		strncpy(out, ntp.c_str(), out_len - 1);
		out[out_len - 1] = 0;
		return true;
	}

	return false;
}

static bool ntp_resolve_gateway_server(char* out, size_t out_len) {
	if (!out || out_len == 0) return false;
	out[0] = 0;

	IPAddress gwip;
	if (useEth) {
		gwip = eth.gatewayIP();
	} else {
		gwip = WiFi.gatewayIP();
	}

	if (!gwip) return false;
	String gw = gwip.toString();
	if (gw.length() == 0 || gw == F("0.0.0.0")) return false;
	strncpy(out, gw.c_str(), out_len - 1);
	out[out_len - 1] = 0;
	return true;
}

ulong getNtpTime() {
	static bool configured = false;
	static char customAddress[16];
	if(!configured) {
		unsigned char ntpip[4] = {
		os.iopts[IOPT_NTP_IP1],
		os.iopts[IOPT_NTP_IP2],
		os.iopts[IOPT_NTP_IP3],
		os.iopts[IOPT_NTP_IP4]};	// todo: handle changes to ntpip dynamically

#if defined(ESP32) && !defined(ESP8266)
		// Stop any existing SNTP client (e.g. started by RainMaker via legacy esp_sntp_init)
		// before reconfiguring with our preferred servers
		if (esp_sntp_enabled()) {
			esp_sntp_stop();
		}
		if (!ntp_resolve_primary_server(customAddress, sizeof customAddress, ntpip)) {
			if (ntp_resolve_gateway_server(customAddress, sizeof customAddress)) {
				DEBUG_PRINT(F("using gateway time server (esp_sntp): "));
				DEBUG_PRINTLN(customAddress);
				esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
				esp_sntp_setservername(0, customAddress);
				esp_sntp_setservername(1, "time.google.com");
				esp_sntp_setservername(2, "time.nist.gov");
				esp_sntp_init();
			} else {
				DEBUG_PRINTLN(F("using default time servers (esp_sntp)"));
				esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
				esp_sntp_setservername(0, "time.google.com");
				esp_sntp_setservername(1, "time.nist.gov");
				esp_sntp_setservername(2, "time.windows.com");
				esp_sntp_init();
			}
		} else {
			DEBUG_PRINT(F("using primary time server (esp_sntp): "));
			DEBUG_PRINTLN(customAddress);
			esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
			esp_sntp_setservername(0, customAddress);
			esp_sntp_setservername(1, "time.google.com");
			esp_sntp_setservername(2, "time.nist.gov");
			esp_sntp_init();
		}
#else
		// ESP8266 uses configTime
		if (!ntp_resolve_primary_server(customAddress, sizeof customAddress, ntpip)) {
			if (ntp_resolve_gateway_server(customAddress, sizeof customAddress)) {
				DEBUG_PRINT(F("using gateway time server: "));
				DEBUG_PRINTLN(customAddress);
				configTime(0, 0, customAddress, "time.google.com", "time.nist.gov");
			} else {
				DEBUG_PRINTLN(F("using default time servers"));
				configTime(0, 0, "time.google.com", "time.nist.gov", "time.windows.com");
			}
		} else {
			DEBUG_PRINT(F("using primary time server: "));
			DEBUG_PRINTLN(customAddress);
			configTime(0, 0, customAddress, "time.google.com", "time.nist.gov");
		}
#endif
		configured = true;
	}
	// SNTP is asynchronous on ESP32 — the sync happens in the background via FreeRTOS tasks.
	// Do NOT use delay() here: it blocks the main loop and freezes the display.
	// Simply check if the system clock has been set; if not, return 0 so the caller retries.
	ulong gt = time(NULL);
	if (gt <= 1577836800UL) gt = 0;
	return gt;
}
#else	// AVR
ulong getNtpTime() {

	// only proceed if we are connected
	if(!os.network_connected()) return 0;

	uint16_t port = (uint16_t)(os.iopts[IOPT_HTTPPORT_1]<<8) + (uint16_t)os.iopts[IOPT_HTTPPORT_0];
	port = (port==8000) ? 8888:8000; // use a different port than http port
	EthernetUDP udp;

	#define NTP_PACKET_SIZE 48
	#define NTP_PORT 123
	#define N_PUBLIC_SERVERS 5

	static const char* public_ntp_servers[] = {
		"time.google.com",
		"time.nist.gov",
		"time.windows.com",
		"time.cloudflare.com",
		"pool.ntp.org" };
	static uint8_t sidx = 0;

	static unsigned char packetBuffer[NTP_PACKET_SIZE];
	unsigned char ntpip[4] = {
		os.iopts[IOPT_NTP_IP1],
		os.iopts[IOPT_NTP_IP2],
		os.iopts[IOPT_NTP_IP3],
		os.iopts[IOPT_NTP_IP4]};
	unsigned char tries=0;
	ulong gt = 0;
	ulong startt = millis();
	// A custom NTP IP that does not answer (old LAN after a WiFi reset, router
	// still booting after a power cut) used to be the only server tried, three
	// times 2 s per call, every 5 s, forever: "NTP Syncing..." with the web
	// server starved (ticket VPX-842-T3XP). Now the custom IP gets one try per
	// call, the remaining tries go to the public pool. After three calls in a
	// row without an answer from the custom IP it is skipped and retried once
	// every 10 minutes.
	static uint8_t custom_fail_calls = 0;
	static ulong custom_retry_ms = 0;
	bool custom_valid = ntp_is_valid_ipv4(ntpip);
	bool custom_allowed = custom_valid &&
		(custom_fail_calls < 3 || (long)(millis() - custom_retry_ms) >= 0);
	bool custom_tried = false;
	while(tries<NTP_NTRIES) {
		// sendNtpPacket
		udp.begin(port);

		memset(packetBuffer, 0, NTP_PACKET_SIZE);
		packetBuffer[0] = 0b11100011;  // LI, Version, Mode
		packetBuffer[1] = 0;  // Stratum, or type of clock
		packetBuffer[2] = 6;  // Polling Interval
		packetBuffer[3] = 0xEC;  // Peer Clock Precision
		// 8 bytes of zero for Root Delay & Root Dispersion
		packetBuffer[12] = 49;
		packetBuffer[13] = 0x4E;
		packetBuffer[14] = 49;
		packetBuffer[15] = 52;

		// use one of the public NTP servers if ntp ip is unset

		DEBUG_PRINT(F("ntp: "));
		int ret;
		bool use_custom = custom_allowed && !custom_tried;
		if (use_custom) {
			custom_tried = true;
			DEBUG_PRINTLN(IPAddress(ntpip[0],ntpip[1],ntpip[2],ntpip[3]));
			ret = udp.beginPacket(ntpip, NTP_PORT);
		} else {
			DEBUG_PRINT(public_ntp_servers[sidx]);
			ret = udp.beginPacket(public_ntp_servers[sidx], NTP_PORT);
		}
		if(ret!=1) {
			DEBUG_PRINT(F(" not available (ret: "));
			DEBUG_PRINT(ret);
			DEBUG_PRINTLN(F(")"));
			udp.stop();
			tries++;
			sidx=(sidx+1)%N_PUBLIC_SERVERS;
			continue;
		} else {
			DEBUG_PRINTLN(F(" connected"));
		}
		udp.write(packetBuffer, NTP_PACKET_SIZE);
		udp.endPacket();
		// end of sendNtpPacket

		// process response
		ulong timeout = millis()+2000;
		while((long)(millis()-timeout)<0) {
			if(udp.parsePacket()) {
				udp.read(packetBuffer, NTP_PACKET_SIZE);
				ulong highWord = word(packetBuffer[40], packetBuffer[41]);
				ulong lowWord = word(packetBuffer[42], packetBuffer[43]);
				ulong secsSince1900 = highWord << 16 | lowWord;
				ulong seventyYears = 2208988800UL;
				ulong gt = secsSince1900 - seventyYears;
				// check validity: has to be larger than 1/1/2020 12:00:00
				if(gt>1577836800UL) {
					if (use_custom) custom_fail_calls = 0;
					udp.stop();
					DEBUG_PRINT(F("took "));
					DEBUG_PRINT(millis()-startt);
					DEBUG_PRINTLN(F("ms"));
					return gt;
				}
			}
		}
		tries++;
		udp.stop();
		sidx=(sidx+1)%N_PUBLIC_SERVERS;
	}
	if(tries==NTP_NTRIES) {DEBUG_PRINTLN(F("NTP failed!!"));}
	if (custom_tried) {
		// The custom server did not answer in this call (otherwise we returned above).
		if (custom_fail_calls < 255) custom_fail_calls++;
		if (custom_fail_calls >= 3) custom_retry_ms = millis() + 600000UL;
	}
	udp.stop();
	return 0;
}
#endif
#endif
