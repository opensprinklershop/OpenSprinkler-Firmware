/* OpenSprinkler Unified Firmware
 * Copyright (C) 2026 by OpenSprinklerShop
 * Stefan Schmaltz (info@opensprinklershop.de)
 *
 * Irrigation extensions: water balance per zone, leak detection and crop
 * steering. See irrigation_ext.h.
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

#include "irrigation_ext.h"

#if defined(OS_ENABLE_IRRIGATION_EXT)

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "OpenSprinkler.h"
#include "program.h"
#include "notifier.h"
#include "sensors.h"
#include "SensorBase.hpp"
#include "main.h"
#include "utils.h"
#include "irrigation_logic.h"
#if defined(ESP32)
#include <esp_heap_caps.h>
#endif

using ArduinoJson::JsonDocument;
using ArduinoJson::JsonObject;
using ArduinoJson::JsonObjectConst;
using ArduinoJson::JsonArray;
using ArduinoJson::JsonArrayConst;
using ArduinoJson::JsonVariantConst;

// main.cpp
extern volatile ulong flow_count;
extern int32_t flow_rt_period;

#define IRRIG_STATE_MAGIC   0x42575249UL  // "IRWB"
#define IRRIG_CONFIG_MAX    8192          // upper bound of the configuration file
#define IRRIG_MAX_ZONES     MAX_NUM_STATIONS
#define IRRIG_SENSOR_MAX_AGE 21600UL      // water balance: soil sensor reading older than 6 h is ignored
#define IRRIG_CS_INTERVAL   5             // crop steering is evaluated every 5 s
#define IRRIG_CS_STATE_MAGIC 0x53435249UL // "IRCS"
#define IRRIG_CS_SAMPLE_MIN 5             // course of the day: one VWC sample per 5 minutes
#define IRRIG_CS_SAMPLES    (1440 / IRRIG_CS_SAMPLE_MIN)
#define IRRIG_CS_SHOTS      32            // shot list of the day per zone
#define IRRIG_CS_TRACE_ZONES 16           // zones that get a course of the day (about 1.1 KB heap each)
#define IRRIG_CS_HIST_DAYS  7
#define IRRIG_CS_AFTER_MAX  1800          // "VWC after the shot" is the highest value within shot + pause, at most 30 min

// ------------------------------------------------------------------
// Configuration and state (heap, only allocated when zones are configured)
// ------------------------------------------------------------------

struct WbZone {
	uint8_t  sid;
	uint8_t  sw;        // weight of the soil sensor in percent (0..100)
	uint16_t max_pct;   // run time limit in percent of the programmed time, 0 = none
	uint16_t sn;        // soil moisture sensor nr, 0 = none
	float kc;           // crop coefficient
	float pr;           // precipitation rate of the zone [mm/h]
	float area;         // irrigated area [m2], 0 = unknown (flow meter not used)
	float fc;           // field capacity [% VWC]
	float wp;           // wilting point [% VWC]
	float root;         // root depth [mm]
	float mad;          // management allowed depletion, fraction of TAW
	float eff;          // application efficiency, fraction
	// state
	float depletion;    // root zone depletion [mm]
	float last_mm;      // depth of the last irrigation [mm]
	time_os_t last_irr; // end of the last irrigation
};

struct CsShotRec {
	uint16_t minute;    // minute of the day
	uint16_t dur;       // shot length [s]
	uint16_t before;    // VWC before, 1/100 %
	uint16_t after;     // highest VWC after, 1/100 %; 0 = not known yet
	float    vol;       // metered volume, < 0 = none
	uint8_t  kind;      // IRL_CS_SHOT_*
	uint8_t  open;      // "after" is still being followed
	uint16_t reserved;
};
/** Course of the day of one zone, RAM only. */
struct CsTrace {
	uint16_t day;
	uint8_t  n_shots;
	uint8_t  dropped;   // shots that no longer fitted into the list
	uint32_t after_until;
	uint16_t vwc[IRRIG_CS_SAMPLES];  // 1/100 % + 1, 0 = no reading
	CsShotRec shots[IRRIG_CS_SHOTS];
};
struct CsHist {
	uint16_t day;       // local day number, 0 = unused
	int16_t  db10;      // overnight dryback, 1/10 % of the peak; < 0 = not rated
	uint16_t ec100;     // mean EC of the day, 1/100; 0xFFFF = none
};

struct CsZone {
	uint8_t  sid;
	uint16_t sn;        // VWC sensor nr
	uint16_t ecsn;      // EC sensor nr, 0 = none
	uint16_t stale_s;   // readings older than this are not used
	IrlCsCfg cfg;
	IrlCsState st;
	float last_vwc;
	uint8_t vwc_ok;
	uint32_t vwc_seen;  // time of the last valid reading
	float last_ec;
	uint8_t ec_ok;
	float ec_sum;       // EC of the day, for the mean
	uint32_t ec_n;
	uint16_t ec_day;
	CsHist hist[IRRIG_CS_HIST_DAYS];
	CsTrace *tr;        // NULL: no course of the day for this zone
};

struct IrrigData {
	// water balance
	uint8_t  wb_en;
	uint16_t wb_et0_sn;   // sensor delivering ET0 [mm/day], 0 = none
	uint16_t wb_rain_sn;  // sensor delivering the rain of the day, 0 = none
	uint16_t wb_temp_sn;  // air temperature sensor for the Hargreaves fallback, 0 = none
	float    wb_reff;     // effective share of the rain, fraction
	float    wb_et0d;     // default ET0 when no source delivers [mm/day], 0 = pause the balance
	uint16_t n_wb;
	WbZone  *wb;
	// daily collection
	uint32_t wb_day;      // local day the collection belongs to (0 = not started)
	float    et0_sensor;  // latest ET0 of the day from the sensor
	float    rain_sensor; // highest rain value of the day from the sensor
	float    tmin, tmax;  // temperature range of the day
	float    et0_manual, rain_manual; // fed by API, < 0 = not set
	uint8_t  has_et0, has_rain, has_temp;
	// result of the last step
	float    last_et0, last_rain;
	uint8_t  last_src;    // 0 none, 1 sensor, 2 Hargreaves, 3 manual, 4 default
	uint8_t  wb_dirty;
	// leak
	uint8_t  lk_en;
	uint8_t  lk_act;
	IrlLeakCfg lk;
	IrlLeakIdleState lk_idle;
	IrlLeakDevState lk_dev;
	uint32_t lk_sig;          // signature of the running stations
	time_os_t lk_changed;     // time of the last valve change
	uint8_t  lk_alarm;        // IRL_LEAK_* of the pending alarm
	uint8_t  lk_lock;         // lockout active
	int16_t  lk_alarm_sid;    // station of the alarm, -1 = none
	time_os_t lk_alarm_time;
	float    lk_alarm_rate;
	float    lk_idle_rate;    // flow of the last idle window
	float    lk_expected, lk_measured;
	// crop steering
	uint8_t  cs_en;
	uint8_t  cs_dirty;
	uint16_t n_cs;
	CsZone  *cs;
	// Matter
	IrrigMatterOpts mt;
};

static IrrigData irr;                 // zero initialised
static uint8_t *irr_noavg = NULL;     // bit per station: do not learn the flow of the last run

static const char irr_cfg_tmp[] = IRRIG_CONFIG_FILENAME ".tmp";

static void cs_station_off(unsigned char sid, uint32_t duration, float volume);
static void cs_state_save();
static void cs_state_load();

// ------------------------------------------------------------------
// Helpers
// ------------------------------------------------------------------

static float jf(JsonVariantConst v, float def) {
	return v.is<float>() ? v.as<float>() : def;
}
static long ji(JsonVariantConst v, long def) {
	return v.is<long>() ? v.as<long>() : (v.is<float>() ? (long)v.as<float>() : def);
}
static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static long clampl(long v, long lo, long hi) { return v < lo ? lo : (v > hi ? hi : v); }
static float round2(float v) { return roundf(v * 100.0f) / 100.0f; }

/** Day of the year of a local timestamp without touching the C library time zone. */
static int local_doy(time_os_t t) {
	uint32_t days = (uint32_t)(t / 86400UL);
	int year = 1970;
	while (true) {
		bool leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
		uint32_t len = leap ? 366 : 365;
		if (days < len) break;
		days -= len;
		year++;
	}
	return (int)days + 1;
}

static float device_latitude() {
	char loc[48];
	os.sopt_load(SOPT_LOCATION, loc, sizeof(loc) - 1);
	loc[sizeof(loc) - 1] = 0;
	return (float)atof(loc); // "lat,lon"
}

/** Current value of a sensor. max_age 0 = no age check. */
static bool sensor_value(uint16_t nr, ulong max_age, float *out, unsigned char *unit = NULL) {
	if (!nr) return false;
	SensorBase *s = sensor_by_nr(nr);
	if (!s || !s->flags.enable || !s->flags.data_ok) return false;
	if (max_age) {
		ulong now = os.now_tz();
		if (!s->last_read || (now > s->last_read && now - s->last_read > max_age)) return false;
	}
	*out = (float)s->last_data;
	if (unit) *unit = getSensorUnitId(s);
	return true;
}

static bool station_is_master(unsigned char sid) {
	return os.status.mas == sid + 1 || os.status.mas2 == sid + 1;
}

static WbZone *wb_find(unsigned char sid) {
	for (uint16_t i = 0; i < irr.n_wb; i++) if (irr.wb[i].sid == sid) return irr.wb + i;
	return NULL;
}

static float wb_taw(const WbZone &z) { return irl_wb_taw(z.fc, z.wp, z.root); }

/** Depletion with the soil sensor mixed in (if there is a fresh reading). */
static float wb_effective_depletion(const WbZone &z, bool *used_sensor = NULL) {
	float vwc;
	if (used_sensor) *used_sensor = false;
	if (z.sn && z.sw && sensor_value(z.sn, IRRIG_SENSOR_MAX_AGE, &vwc)) {
		float taw = wb_taw(z);
		float meas = irl_wb_depletion_from_vwc(vwc, z.fc, z.root, taw);
		if (used_sensor) *used_sensor = true;
		return irl_wb_blend(z.depletion, meas, z.sw / 100.0f);
	}
	return z.depletion;
}

// ------------------------------------------------------------------
// Persistence
// ------------------------------------------------------------------

struct WbStateHeader {
	uint32_t magic;
	uint32_t day;
	uint16_t n;
	uint16_t reserved;
};
struct WbStateRec {
	uint8_t sid;
	uint8_t reserved[3];
	float depletion;
};
// Collection of the running day, stored behind the zone records when
// WbStateHeader.reserved == 1 (files written before that have no trailer).
struct WbStateDay {
	float et0_sensor, rain_sensor, tmin, tmax, et0_manual, rain_manual;
	uint8_t has_et0, has_rain, has_temp, reserved;
};

static void wb_state_save() {
	if (!irr.n_wb) { irr.wb_dirty = 0; return; }
	size_t len = sizeof(WbStateHeader) + irr.n_wb * sizeof(WbStateRec) + sizeof(WbStateDay);
	uint8_t *buf = (uint8_t*)malloc(len);
	if (!buf) return;  // keep wb_dirty set: retried on the next save slot
	memset(buf, 0, len);
	WbStateHeader *h = (WbStateHeader*)buf;
	h->magic = IRRIG_STATE_MAGIC;
	h->day = irr.wb_day;
	h->n = irr.n_wb;
	h->reserved = 1; // day trailer present
	WbStateRec *r = (WbStateRec*)(buf + sizeof(WbStateHeader));
	for (uint16_t i = 0; i < irr.n_wb; i++) {
		r[i].sid = irr.wb[i].sid;
		r[i].depletion = irr.wb[i].depletion;
	}
	WbStateDay *d = (WbStateDay*)(buf + sizeof(WbStateHeader) + irr.n_wb * sizeof(WbStateRec));
	d->et0_sensor = irr.et0_sensor; d->rain_sensor = irr.rain_sensor;
	d->tmin = irr.tmin; d->tmax = irr.tmax;
	d->et0_manual = irr.et0_manual; d->rain_manual = irr.rain_manual;
	d->has_et0 = irr.has_et0; d->has_rain = irr.has_rain; d->has_temp = irr.has_temp;
	// the file never shrinks below what is read back: n in the header bounds the read
	file_write_block(IRRIG_STATE_FILENAME, buf, 0, len);
	free(buf);
	irr.wb_dirty = 0;
}

static void wb_state_load() {
	if (!file_exists(IRRIG_STATE_FILENAME)) return;
	WbStateHeader h;
	memset(&h, 0, sizeof(h));
	file_read_block(IRRIG_STATE_FILENAME, &h, 0, sizeof(h));
	if (h.magic != IRRIG_STATE_MAGIC || h.n > IRRIG_MAX_ZONES) return;
	irr.wb_day = h.day;
	for (uint16_t i = 0; i < h.n; i++) {
		WbStateRec r;
		file_read_block(IRRIG_STATE_FILENAME, &r, sizeof(h) + i * sizeof(r), sizeof(r));
		WbZone *z = wb_find(r.sid);
		if (z && r.depletion >= 0 && r.depletion < 10000.0f) z->depletion = r.depletion;
	}
	if (h.reserved == 1) {
		// values collected or fed today survive a restart
		WbStateDay d;
		memset(&d, 0, sizeof(d));
		file_read_block(IRRIG_STATE_FILENAME, &d, sizeof(h) + h.n * sizeof(WbStateRec), sizeof(d));
		if (d.has_et0 && d.et0_sensor >= 0 && d.et0_sensor < 30) { irr.et0_sensor = d.et0_sensor; irr.has_et0 = 1; }
		if (d.has_rain && d.rain_sensor >= 0 && d.rain_sensor < 1000) { irr.rain_sensor = d.rain_sensor; irr.has_rain = 1; }
		if (d.has_temp && d.tmin > -80 && d.tmax < 80 && d.tmin <= d.tmax) { irr.tmin = d.tmin; irr.tmax = d.tmax; irr.has_temp = 1; }
		if (d.et0_manual >= 0 && d.et0_manual <= 30) irr.et0_manual = d.et0_manual;
		if (d.rain_manual >= 0 && d.rain_manual <= 1000) irr.rain_manual = d.rain_manual;
	}
}

// Crop steering: counters of the day, pause and the 7 day history survive a
// restart. The course of the day (VWC samples, shot list) is RAM only.
struct CsStateHeader {
	uint32_t magic;
	uint16_t n;
	uint16_t rec_size;
};
struct CsStateRec {
	uint8_t  sid;
	uint8_t  shots;
	uint8_t  target_reached;
	uint8_t  night_done;
	uint16_t day;
	uint16_t ec_day;
	float    vwc_peak, peak_prev, night_db;
	uint32_t pause_until;
	uint32_t next_shot_time; // 0 = no shot yet
	float    ec_sum;
	uint32_t ec_n;
	CsHist   hist[IRRIG_CS_HIST_DAYS];
};

static void cs_state_save() {
	if (!irr.n_cs) {
		irr.cs_dirty = 0;
		if (file_exists(IRRIG_CS_STATE_FILENAME)) remove_file(IRRIG_CS_STATE_FILENAME);
		return;
	}
	size_t len = sizeof(CsStateHeader) + irr.n_cs * sizeof(CsStateRec);
	uint8_t *buf = (uint8_t*)calloc(1, len);
	if (!buf) return;  // keep cs_dirty set: retried on the next save slot
	irr.cs_dirty = 0;
	CsStateHeader *h = (CsStateHeader*)buf;
	h->magic = IRRIG_CS_STATE_MAGIC;
	h->n = irr.n_cs;
	h->rec_size = sizeof(CsStateRec);
	CsStateRec *r = (CsStateRec*)(buf + sizeof(CsStateHeader));
	for (uint16_t i = 0; i < irr.n_cs; i++) {
		const CsZone &z = irr.cs[i];
		r[i].sid = z.sid;
		r[i].shots = z.st.shots;
		r[i].target_reached = z.st.target_reached;
		r[i].night_done = z.st.night_done;
		r[i].day = z.st.day;
		r[i].ec_day = z.ec_day;
		r[i].vwc_peak = z.st.vwc_peak;
		r[i].peak_prev = z.st.peak_prev;
		r[i].night_db = z.st.night_db;
		r[i].pause_until = z.st.pause_until;
		r[i].next_shot_time = z.st.has_shot ? z.st.next_shot_time : 0;
		r[i].ec_sum = z.ec_sum;
		r[i].ec_n = z.ec_n;
		memcpy(r[i].hist, z.hist, sizeof(z.hist));
	}
	file_write_block(IRRIG_CS_STATE_FILENAME, buf, 0, len);
	free(buf);
}

static void cs_state_load() {
	if (!irr.n_cs || !file_exists(IRRIG_CS_STATE_FILENAME)) return;
	CsStateHeader h;
	memset(&h, 0, sizeof(h));
	file_read_block(IRRIG_CS_STATE_FILENAME, &h, 0, sizeof(h));
	if (h.magic != IRRIG_CS_STATE_MAGIC || h.rec_size != sizeof(CsStateRec) || h.n > IRRIG_MAX_ZONES) return;
	for (uint16_t i = 0; i < h.n; i++) {
		CsStateRec r;
		memset(&r, 0, sizeof(r));
		file_read_block(IRRIG_CS_STATE_FILENAME, &r, sizeof(h) + i * sizeof(r), sizeof(r));
		for (uint16_t k = 0; k < irr.n_cs; k++) {
			CsZone &z = irr.cs[k];
			if (z.sid != r.sid) continue;
			if (!(r.vwc_peak >= 0 && r.vwc_peak <= 100) || !(r.peak_prev >= 0 && r.peak_prev <= 100)) break;
			z.st.day = r.day;
			z.st.shots = r.shots;
			z.st.target_reached = r.target_reached ? 1 : 0;
			z.st.night_done = r.night_done ? 1 : 0;
			z.st.vwc_peak = r.vwc_peak;
			z.st.peak_prev = r.peak_prev;
			z.st.night_db = (r.night_db >= 0 && r.night_db <= 100) ? r.night_db : -1;
			z.st.pause_until = r.pause_until;
			z.st.has_shot = r.next_shot_time ? 1 : 0;
			z.st.next_shot_time = r.next_shot_time;
			z.ec_day = r.ec_day;
			if (r.ec_sum >= 0 && r.ec_n < 100000UL) { z.ec_sum = r.ec_sum; z.ec_n = r.ec_n; }
			memcpy(z.hist, r.hist, sizeof(z.hist));
			break;
		}
	}
}

static char *config_read(size_t *len_out) {
	ulong sz = file_exists(IRRIG_CONFIG_FILENAME) ? file_size(IRRIG_CONFIG_FILENAME) : 0;
	if (sz < 2 || sz > IRRIG_CONFIG_MAX) return NULL;
	char *buf = (char*)malloc(sz + 1);
	if (!buf) return NULL;
	file_read_block(IRRIG_CONFIG_FILENAME, buf, 0, sz);
	buf[sz] = 0;
	if (len_out) *len_out = sz;
	return buf;
}

// ------------------------------------------------------------------
// Configuration: JSON -> RAM
// ------------------------------------------------------------------

static void apply_wb(JsonObjectConst o) {
	// keep the state of zones that stay configured
	WbZone *old = irr.wb;
	uint16_t n_old = irr.n_wb;
	irr.wb = NULL;
	irr.n_wb = 0;

	irr.wb_en = ji(o["en"], 0) ? 1 : 0;
	irr.wb_et0_sn = (uint16_t)clampl(ji(o["et0"], 0), 0, 65535);
	irr.wb_rain_sn = (uint16_t)clampl(ji(o["rain"], 0), 0, 65535);
	irr.wb_temp_sn = (uint16_t)clampl(ji(o["temp"], 0), 0, 65535);
	irr.wb_reff = clampf(jf(o["reff"], 80), 0, 100) / 100.0f;
	irr.wb_et0d = clampf(jf(o["et0d"], 0), 0, 20);

	JsonArrayConst zones = o["zones"];
	uint16_t n = 0;
	for (JsonVariantConst v : zones) { (void)v; n++; }
	if (n > IRRIG_MAX_ZONES) n = IRRIG_MAX_ZONES;
	if (n) irr.wb = (WbZone*)calloc(n, sizeof(WbZone));
	if (irr.wb) {
		for (JsonVariantConst v : zones) {
			if (irr.n_wb >= n) break;
			long sid = ji(v["sid"], -1);
			if (sid < 0 || sid >= MAX_NUM_STATIONS || wb_find((unsigned char)sid)) continue;
			WbZone &z = irr.wb[irr.n_wb++];
			z.sid = (uint8_t)sid;
			z.kc = clampf(jf(v["kc"], 1.0f), 0, 3);
			z.pr = clampf(jf(v["pr"], 0), 0, 500);
			z.area = clampf(jf(v["area"], 0), 0, 100000);
			z.fc = clampf(jf(v["fc"], 30), 1, 100);
			z.wp = clampf(jf(v["wp"], 12), 0, z.fc);
			z.root = clampf(jf(v["root"], 200), 10, 3000);
			z.mad = clampf(jf(v["mad"], 50), 0, 100) / 100.0f;
			z.eff = clampf(jf(v["eff"], 80), 5, 100) / 100.0f;
			z.max_pct = (uint16_t)clampl(ji(v["max"], 100), 0, 1000);
			z.sn = (uint16_t)clampl(ji(v["sn"], 0), 0, 65535);
			z.sw = (uint8_t)clampl(ji(v["sw"], 100), 0, 100);
			for (uint16_t i = 0; i < n_old; i++) {
				if (old[i].sid == z.sid) {
					z.depletion = old[i].depletion;
					z.last_mm = old[i].last_mm;
					z.last_irr = old[i].last_irr;
					break;
				}
			}
			float taw = wb_taw(z);
			if (z.depletion > taw) z.depletion = taw;
		}
	}
	free(old);
}

static void apply_lk(JsonObjectConst o) {
	irr.lk_en = ji(o["en"], 0) ? 1 : 0;
	irr.lk_act = (uint8_t)clampl(ji(o["act"], 0), 0, 7);
	irr.lk.idle_thr = clampf(jf(o["ithr"], 0), 0, 100000);
	irr.lk.idle_delay_s = (uint16_t)clampl(ji(o["idly"], 120), 0, 3600);
	irr.lk.idle_window_s = (uint16_t)clampl(ji(o["iwin"], 300), 10, 3600);
	irr.lk.dev_high_pct = (uint8_t)clampl(ji(o["hi"], 0), 0, 250);
	irr.lk.dev_low_pct = (uint8_t)clampl(ji(o["lo"], 0), 0, 100);
	irr.lk.dev_delay_s = (uint16_t)clampl(ji(o["ddly"], 180), 0, 3600);
	irr.lk.dev_hold_s = (uint16_t)clampl(ji(o["hold"], 30), 0, 3600);
	memset(&irr.lk_idle, 0, sizeof(irr.lk_idle));
	memset(&irr.lk_dev, 0, sizeof(irr.lk_dev));
	if (!irr.lk_en) { irr.lk_alarm = IRL_LEAK_NONE; irr.lk_lock = 0; irr.lk_alarm_sid = -1; }
}

/** Course of the day only while crop steering is on, and only for the first zones. */
static void cs_alloc_traces() {
	for (uint16_t i = 0; i < irr.n_cs; i++) {
		CsZone &z = irr.cs[i];
		if (!irr.cs_en || i >= IRRIG_CS_TRACE_ZONES) {
			free(z.tr);
			z.tr = NULL;
		} else if (!z.tr) {
#if defined(ESP32)
			// the internal heap is scarce: the course of the day belongs into the PSRAM
			z.tr = (CsTrace*)heap_caps_calloc(1, sizeof(CsTrace), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
			if (!z.tr && freeMemory() > 32768) z.tr = (CsTrace*)calloc(1, sizeof(CsTrace));
#else
			z.tr = (CsTrace*)calloc(1, sizeof(CsTrace));
#endif
			// NULL is fine: the zone works without a course of the day
		}
	}
}

static void apply_cs(JsonObjectConst o) {
	CsZone *old = irr.cs;
	uint16_t n_old = irr.n_cs;
	irr.cs = NULL;
	irr.n_cs = 0;
	irr.cs_en = ji(o["en"], 0) ? 1 : 0;

	JsonArrayConst zones = o["zones"];
	uint16_t n = 0;
	for (JsonVariantConst v : zones) { (void)v; n++; }
	if (n > IRRIG_MAX_ZONES) n = IRRIG_MAX_ZONES;
	if (n) irr.cs = (CsZone*)calloc(n, sizeof(CsZone));
	if (irr.cs) {
		for (JsonVariantConst v : zones) {
			if (irr.n_cs >= n) break;
			long sid = ji(v["sid"], -1);
			if (sid < 0 || sid >= MAX_NUM_STATIONS) continue;
			bool dup = false;
			for (uint16_t i = 0; i < irr.n_cs; i++) if (irr.cs[i].sid == sid) dup = true;
			if (dup) continue;
			CsZone &z = irr.cs[irr.n_cs++];
			z.sid = (uint8_t)sid;
			z.sn = (uint16_t)clampl(ji(v["sn"], 0), 0, 65535);
			z.ecsn = (uint16_t)clampl(ji(v["ec"], 0), 0, 65535);
			z.stale_s = (uint16_t)clampl(ji(v["stale"], 1800), 30, 65535);
			z.cfg.t_p1 = (uint16_t)clampl(ji(v["p1"], 480), 0, 1439);
			z.cfg.t_p3 = (uint16_t)clampl(ji(v["p3"], 960), 0, 1440);
			z.cfg.t_p2 = (uint16_t)clampl(ji(v["p2"], 660), z.cfg.t_p1, z.cfg.t_p3 > z.cfg.t_p1 ? z.cfg.t_p3 : z.cfg.t_p1);
			z.cfg.vwc_target = clampf(jf(v["vt"], 45), 0, 100);
			z.cfg.vwc_maint = clampf(jf(v["vm"], 40), 0, z.cfg.vwc_target);
			z.cfg.shot_s = (uint16_t)clampl(ji(v["shot"], 30), 0, 3600);
			z.cfg.gap_s = (uint16_t)clampl(ji(v["gap"], 900), 0, 43200);
			z.cfg.max_shots = (uint8_t)clampl(ji(v["max"], 20), 0, 255);
			z.cfg.ec_max = clampf(jf(v["ecm"], 0), 0, 100000);
			z.cfg.ec_boost_pct = (uint8_t)clampl(ji(v["ecb"], 25), 0, 200);
			// strategy: target band of the overnight dryback in % of the peak
			z.cfg.strategy = (uint8_t)clampl(ji(v["str"], IRL_CS_STRAT_NONE), IRL_CS_STRAT_NONE, IRL_CS_STRAT_GENERATIVE);
			bool gen = z.cfg.strategy == IRL_CS_STRAT_GENERATIVE;
			z.cfg.db_lo = (uint8_t)clampl(ji(v["dbl"], gen ? 25 : 10), 0, 99);
			z.cfg.db_hi = (uint8_t)clampl(ji(v["dbh"], gen ? 35 : 20), z.cfg.db_lo, 100);
			z.cfg.fill_max = (uint8_t)clampl(ji(v["fmax"], 6), 1, 30);
			for (uint16_t i = 0; i < n_old; i++) {
				if (old[i].sid != z.sid) continue;
				// state, history and course of the day stay with the station
				z.st = old[i].st;
				memcpy(z.hist, old[i].hist, sizeof(z.hist));
				z.ec_sum = old[i].ec_sum; z.ec_n = old[i].ec_n; z.ec_day = old[i].ec_day;
				// the last reading stays valid until the next evaluation replaces it
				z.last_vwc = old[i].last_vwc; z.vwc_ok = old[i].vwc_ok; z.vwc_seen = old[i].vwc_seen;
				z.last_ec = old[i].last_ec; z.ec_ok = old[i].ec_ok;
				z.tr = old[i].tr; old[i].tr = NULL;
				break;
			}
			if (z.st.night_db == 0 && !z.st.night_done && z.st.day == 0) z.st.night_db = -1; // fresh zone: nothing known
		}
	}
	for (uint16_t i = 0; i < n_old; i++) free(old[i].tr);
	free(old);
	cs_alloc_traces();
}

static void apply_mt(JsonObjectConst o) {
	irr.mt.stn = ji(o["stn"], 0) ? 1 : 0;
	irr.mt.flow = ji(o["flow"], 0) ? 1 : 0;
	irr.mt.irr = ji(o["irr"], 0) ? 1 : 0;
}

static void apply_all(JsonObjectConst root) {
	apply_wb(root["wb"]);
	apply_lk(root["lk"]);
	apply_cs(root["cs"]);
	apply_mt(root["mt"]);
}

void irrig_ext_init() {
	irr.et0_manual = -1;
	irr.rain_manual = -1;
	irr.lk_alarm_sid = -1;
	irr.lk.idle_delay_s = 120;
	irr.lk.idle_window_s = 300;
	irr.lk.dev_delay_s = 180;
	irr.lk.dev_hold_s = 30;
	irr.wb_reff = 0.8f;

	char *buf = config_read(NULL);
	if (!buf) return; // nothing configured: everything stays off
	JsonDocument doc;
	if (deserializeJson(doc, buf) == ArduinoJson::DeserializationError::Ok && doc.is<JsonObject>()) {
		apply_all(doc.as<JsonObjectConst>());
		wb_state_load();
		cs_state_load();
	}
	free(buf);
	DEBUG_PRINTF("[IRRIG] wb=%d/%d zones, leak=%d, cs=%d/%d zones\n",
		irr.wb_en, irr.n_wb, irr.lk_en, irr.cs_en, irr.n_cs);
}

const IrrigMatterOpts &irrig_matter_opts() { return irr.mt; }

bool irrig_ext_set(const char *section, JsonVariantConst value) {
	if (!value.is<JsonObjectConst>()) return false;
	if (strcmp(section, "wb") && strcmp(section, "lk") && strcmp(section, "cs") && strcmp(section, "mt")) return false;

	JsonDocument doc;
	char *buf = config_read(NULL);
	if (buf) {
		if (deserializeJson(doc, buf) != ArduinoJson::DeserializationError::Ok || !doc.is<JsonObject>()) doc.clear();
		free(buf);
	}
	if (!doc.is<JsonObject>()) doc.to<JsonObject>();
	doc[section] = value;
	if (doc.overflowed()) return false;

	size_t need = measureJson(doc);
	if (need < 2 || need >= IRRIG_CONFIG_MAX) return false;
	char *out = (char*)malloc(need + 1);
	if (!out) return false;
	size_t len = serializeJson(doc, out, need + 1);

	// write to a temporary file first, then swap it in
	if (file_exists(irr_cfg_tmp)) remove_file(irr_cfg_tmp);
	file_write_block(irr_cfg_tmp, out, 0, len);
	free(out);
	if (file_size(irr_cfg_tmp) != (ulong)len) {
		remove_file(irr_cfg_tmp);
		return false;
	}
	if (file_exists(IRRIG_CONFIG_FILENAME)) remove_file(IRRIG_CONFIG_FILENAME);
	if (!rename_file(irr_cfg_tmp, IRRIG_CONFIG_FILENAME)) {
		remove_file(irr_cfg_tmp);
		return false;
	}

	JsonObjectConst o = doc[section];
	if (!strcmp(section, "wb")) { apply_wb(o); wb_state_save(); }
	else if (!strcmp(section, "lk")) apply_lk(o);
	else if (!strcmp(section, "cs")) { apply_cs(o); cs_state_save(); }
	else apply_mt(o);
	return true;
}

// ------------------------------------------------------------------
// Water balance
// ------------------------------------------------------------------

static void wb_collect(time_os_t curr_time) {
	float v;
	unsigned char unit = UNIT_NONE;
	if (sensor_value(irr.wb_et0_sn, 0, &v, &unit)) {
		if (unit == UNIT_INCH) v *= 25.4f;
		if (v >= 0 && v < 30) { irr.et0_sensor = v; irr.has_et0 = 1; }
	}
	if (sensor_value(irr.wb_rain_sn, 0, &v, &unit)) {
		if (unit == UNIT_INCH) v *= 25.4f;
		// daily totals rise during the day and fall back at midnight: keep the highest value
		if (v >= 0 && v < 1000 && (!irr.has_rain || v > irr.rain_sensor)) { irr.rain_sensor = v; irr.has_rain = 1; }
	}
	if (sensor_value(irr.wb_temp_sn, 0, &v, &unit)) {
		if (unit == UNIT_FAHRENHEIT) v = (v - 32.0f) * 5.0f / 9.0f;
		if (v > -60 && v < 70) {
			if (!irr.has_temp) { irr.tmin = irr.tmax = v; irr.has_temp = 1; }
			if (v < irr.tmin) irr.tmin = v;
			if (v > irr.tmax) irr.tmax = v;
		}
	}
	(void)curr_time;
}

/** Close the day: one balance step for every zone with the collected data. */
static void wb_daily_step(time_os_t day_time) {
	float et0 = 0, rain = 0;
	uint8_t src = 0;
	if (irr.et0_manual >= 0) { et0 = irr.et0_manual; src = 3; }
	else if (irr.has_et0) { et0 = irr.et0_sensor; src = 1; }
	else if (irr.has_temp && irr.tmax > irr.tmin) {
		et0 = irl_et0_hargreaves(irr.tmin, irr.tmax, device_latitude(), local_doy(day_time));
		src = 2;
	}
	else if (irr.wb_et0d > 0) { et0 = irr.wb_et0d; src = 4; }

	if (irr.rain_manual >= 0) rain = irr.rain_manual;
	else if (irr.has_rain) rain = irr.rain_sensor;

	irr.last_et0 = et0;
	irr.last_rain = rain;
	irr.last_src = src;

	for (uint16_t i = 0; i < irr.n_wb; i++) {
		WbZone &z = irr.wb[i];
		float taw = wb_taw(z);
		// follow the soil sensor first, then add the day
		z.depletion = wb_effective_depletion(z);
		if (src) z.depletion = irl_wb_daily(z.depletion, et0, z.kc, rain, irr.wb_reff, taw);
		else z.depletion = irl_wb_daily(z.depletion, 0, z.kc, rain, irr.wb_reff, taw); // no ET source: rain only
	}

	irr.has_et0 = irr.has_rain = irr.has_temp = 0;
	irr.et0_manual = irr.rain_manual = -1;
	irr.wb_dirty = 1;
	DEBUG_PRINTF("[IRRIG] water balance step: et0=%.2f rain=%.2f src=%d\n", et0, rain, src);
}

static void wb_second(time_os_t curr_time) {
	if (!irr.wb_en || !irr.n_wb) return;
	uint32_t day = (uint32_t)(curr_time / 86400UL);
	if ((ulong)curr_time < 1577836800UL) return; // clock not set yet
	if (irr.wb_day == 0) { irr.wb_day = day; irr.wb_dirty = 1; }
	if (day != irr.wb_day) {
		// the collected values belong to the day that just ended
		wb_daily_step((time_os_t)irr.wb_day * 86400UL);
		irr.wb_day = day;
	}
	if ((curr_time % 60) == 7) wb_collect(curr_time);
	// write the state while nothing is running, at most once a minute
	// keep the day's collection (rain maximum, temperature range) across a restart
	if ((curr_time % 3600) == 22 && (irr.has_et0 || irr.has_rain || irr.has_temp)) irr.wb_dirty = 1;
	if (irr.wb_dirty && (curr_time % 60) == 23 && !os.status.program_busy) wb_state_save();
}

void irrig_ext_station_off(unsigned char sid, uint32_t duration, float volume) {
	cs_station_off(sid, duration, volume);
	if (!irr.wb_en) return;
	WbZone *z = wb_find(sid);
	if (!z) return;
	// the flow meter counts in the configured flow unit; the balance needs litres.
	// Without an area the metered volume cannot be turned into a depth.
	float mm = irl_wb_applied_mm(duration, z->pr, volume, z->area);
	if (mm <= 0) return;
	z->depletion = irl_wb_irrigate(z->depletion, mm, z->eff, wb_taw(*z));
	z->last_mm = mm;
	z->last_irr = os.now_tz();
	irr.wb_dirty = 1;
}

long irrig_wb_program_runtime(unsigned char sid, uint32_t programmed_s) {
	if (!irr.wb_en) return -1;
	WbZone *z = wb_find(sid);
	if (!z) return -1;
	return (long)irl_wb_runtime(wb_effective_depletion(*z), wb_taw(*z), z->mad, z->pr, z->eff, programmed_s, z->max_pct);
}

void irrig_wb_feed(float et0_mm, float rain_mm) {
	if (et0_mm >= 0) irr.et0_manual = clampf(et0_mm, 0, 30);
	if (rain_mm >= 0) irr.rain_manual = clampf(rain_mm, 0, 1000);
	wb_state_save();
}

bool irrig_wb_set_depletion(unsigned char sid, float depletion_mm) {
	WbZone *z = wb_find(sid);
	if (!z) return false;
	z->depletion = clampf(depletion_mm, 0, wb_taw(*z));
	wb_state_save();
	return true;
}

void irrig_wb_step_now() {
	if (!irr.n_wb) return;
	wb_collect(os.now_tz());
	wb_daily_step(os.now_tz());
	wb_state_save();
}

// ------------------------------------------------------------------
// Leak detection
// ------------------------------------------------------------------

static void noavg_set(unsigned char sid, bool on) {
	if (on && !irr_noavg) irr_noavg = (uint8_t*)calloc(MAX_NUM_BOARDS, 1);
	if (!irr_noavg) return;
	if (on) irr_noavg[sid >> 3] |= (1 << (sid & 7));
	else irr_noavg[sid >> 3] &= ~(1 << (sid & 7));
}

bool irrig_leak_skip_learning(unsigned char sid) {
	if (!irr_noavg || sid >= MAX_NUM_STATIONS) return false;
	bool r = irr_noavg[sid >> 3] & (1 << (sid & 7));
	noavg_set(sid, false); // applies to one run
	return r;
}

bool irrig_leak_idle_enabled() { return irr.lk_en && irr.lk.idle_thr > 0; }

bool irrig_leak_lockout() { return irr.lk_en && irr.lk_lock; }

void irrig_leak_clear() {
	irr.lk_alarm = IRL_LEAK_NONE;
	irr.lk_lock = 0;
	irr.lk_alarm_sid = -1;
	irr.lk_alarm_rate = 0;
	memset(&irr.lk_idle, 0, sizeof(irr.lk_idle));
	memset(&irr.lk_dev, 0, sizeof(irr.lk_dev));
}

static void leak_second(time_os_t curr_time) {
	if (!irr.lk_en || os.iopts[IOPT_SENSOR1_TYPE] != SENSOR_TYPE_FLOW) return;

	// which zones are open, and what flow do they normally take?
	uint32_t sig = 0;
	uint16_t n_open = 0;
	float expected = 0;
	bool all_known = true;
	int16_t first_sid = -1;
	for (unsigned char sid = 0; sid < os.nstations; sid++) {
		if (!os.is_running(sid) || station_is_master(sid)) continue;
		n_open++;
		sig = sig * 31 + sid + 1;
		if (first_sid < 0) first_sid = sid;
		uint16_t avg = os.get_flow_avg_value(sid);
		if (avg) expected += avg / 100.0f;
		else all_known = false;
	}
	if (sig != irr.lk_sig) { // a valve opened or closed: the flow needs time to settle
		irr.lk_sig = sig;
		irr.lk_changed = curr_time;
		memset(&irr.lk_dev, 0, sizeof(irr.lk_dev));
	}

	float vpp = os.get_flow_volume_per_pulse();
	float rate = -1;
	int ev = irl_leak_idle_step(irr.lk, irr.lk_idle, (uint32_t)curr_time, (uint32_t)flow_count,
	                            n_open > 0 || os.status.program_busy, vpp, &rate);
	if (rate >= 0) irr.lk_idle_rate = rate;
	if (ev == IRL_LEAK_IDLE) {
		irr.lk_alarm = IRL_LEAK_IDLE;
		irr.lk_alarm_sid = -1;
		irr.lk_alarm_time = curr_time;
		irr.lk_alarm_rate = rate;
		notif.add(NOTIFY_PIPE_BURST, (uint32_t)(rate * irr.lk.idle_window_s / 60.0f / (vpp > 0 ? vpp : 1.0f) + 0.5f),
		          rate, IRRIG_NOTIF_LEAK_IDLE);
		if (irr.lk_act & IRRIG_LEAK_ACT_LOCKOUT) irr.lk_lock = 1;
		DEBUG_PRINTF("[IRRIG] idle leak: %.2f per min\n", rate);
	}

	if (!n_open) { irr.lk_expected = irr.lk_measured = 0; return; }
	float measured = (flow_rt_period > 0) ? 60000.0f / (float)flow_rt_period * vpp : 0.0f;
	irr.lk_expected = all_known ? expected : 0;
	irr.lk_measured = measured;
	uint32_t open_for = (curr_time >= irr.lk_changed) ? (uint32_t)(curr_time - irr.lk_changed) : 0;
	ev = irl_leak_dev_step(irr.lk, irr.lk_dev, (uint32_t)curr_time, open_for, irr.lk_expected, measured);
	if (ev == IRL_LEAK_HIGH || ev == IRL_LEAK_LOW) {
		irr.lk_alarm = (uint8_t)ev;
		irr.lk_alarm_sid = first_sid;
		irr.lk_alarm_time = curr_time;
		irr.lk_alarm_rate = measured;
		notif.add(NOTIFY_FLOW_ALERT, (uint32_t)first_sid, measured,
		          ev == IRL_LEAK_HIGH ? IRRIG_NOTIF_FLOW_HIGH : IRRIG_NOTIF_FLOW_LOW);
		DEBUG_PRINTF("[IRRIG] flow deviation on station %d: %.2f, expected %.2f\n", first_sid, measured, expected);
		for (unsigned char sid = 0; sid < os.nstations; sid++) {
			if (os.is_running(sid) && !station_is_master(sid)) noavg_set(sid, true);
		}
		if (irr.lk_act & IRRIG_LEAK_ACT_LOCKOUT) irr.lk_lock = 1;
		if (irr.lk_act & IRRIG_LEAK_ACT_STOP_ALL) {
			reset_all_stations();
		} else if (irr.lk_act & IRRIG_LEAK_ACT_CLOSE_ZONE) {
			for (unsigned char sid = 0; sid < os.nstations; sid++) {
				if (!os.is_running(sid) || station_is_master(sid)) continue;
				for (int i = pd.nqueue - 1; i >= 0; i--) {
					if (pd.queue[i].sid == sid) pd.queue[i].deque_time = curr_time;
				}
				turn_off_station(sid, curr_time, 0);
			}
		}
	}
}

// ------------------------------------------------------------------
// Crop steering
// ------------------------------------------------------------------

static bool cs_start_shot(unsigned char sid, uint16_t seconds, time_os_t curr_time) {
	RuntimeQueueStruct *q = pd.enqueue();
	if (!q) return false; // queue is full
	q->st = 0;
	q->dur = seconds;
	q->sid = sid;
	q->pid = IRRIG_PID_SENSOR_RUN;
	schedule_all_stations(curr_time);
	return true;
}

static CsZone *cs_find(unsigned char sid) {
	for (uint16_t i = 0; i < irr.n_cs; i++) if (irr.cs[i].sid == sid) return irr.cs + i;
	return NULL;
}

static uint16_t cs_pack(float vwc) {
	if (vwc < 0) vwc = 0;
	if (vwc > 100) vwc = 100;
	return (uint16_t)lroundf(vwc * 100.0f);
}

/** Entry of the 7 day history for a day; the oldest one is reused. */
static CsHist *cs_hist_day(CsZone &z, uint16_t day) {
	CsHist *oldest = z.hist;
	for (uint8_t i = 0; i < IRRIG_CS_HIST_DAYS; i++) {
		if (z.hist[i].day == day) return z.hist + i;
		if (z.hist[i].day < oldest->day) oldest = z.hist + i;
	}
	oldest->day = day;
	oldest->db10 = -1;
	oldest->ec100 = 0xFFFF;
	return oldest;
}

/** A new day empties the course of the day. */
static void cs_trace_day(CsZone &z, uint16_t day) {
	if (!z.tr || z.tr->day == day) return;
	memset(z.tr, 0, sizeof(CsTrace));
	z.tr->day = day;
}

static void cs_trace_shot(CsZone &z, const IrlCsInput &in, uint16_t shot, uint8_t kind) {
	irr.cs_dirty = 1;
	if (!z.tr) return;
	cs_trace_day(z, in.day);
	CsTrace &t = *z.tr;
	if (t.n_shots) t.shots[t.n_shots - 1].open = 0;
	if (t.n_shots >= IRRIG_CS_SHOTS) { if (t.dropped < 255) t.dropped++; return; }
	CsShotRec &r = t.shots[t.n_shots++];
	r.minute = in.minute;
	r.dur = shot;
	r.before = cs_pack(in.vwc);
	r.after = 0;
	r.vol = -1;
	r.kind = kind;
	r.open = 1;
	uint32_t follow = (uint32_t)shot + z.cfg.gap_s;
	if (follow > IRRIG_CS_AFTER_MAX) follow = IRRIG_CS_AFTER_MAX;
	if (follow < (uint32_t)shot + 60) follow = (uint32_t)shot + 60;
	t.after_until = in.now_s + follow;
}

/** Inputs of one evaluation; false: the station cannot be steered right now. */
static bool cs_input(CsZone &z, time_os_t curr_time, IrlCsInput &in) {
	unsigned char sid = z.sid;
	if (sid >= os.nstations || station_is_master(sid)) return false;
	if (os.attrib_dis[sid >> 3] & (1 << (sid & 7))) return false;
	bool blocked = !os.status.enabled || os.status.pause_state || irrig_leak_lockout();
	in.now_s = (uint32_t)curr_time;
	in.day = (uint16_t)(curr_time / 86400UL);
	in.minute = (uint16_t)((curr_time % 86400UL) / 60);
	in.vwc = 0; in.ec = 0;
	in.vwc_ok = sensor_value(z.sn, z.stale_s, &in.vwc);
	in.ec_ok = sensor_value(z.ecsn, z.stale_s, &in.ec);
	// blocked: keep the phase and the counters up to date, but never shoot
	in.zone_busy = blocked || pd.station_qid[sid] != 0xFF || os.is_running(sid);
	z.last_vwc = in.vwc;
	z.vwc_ok = in.vwc_ok;
	if (in.vwc_ok) z.vwc_seen = in.now_s;
	z.last_ec = in.ec;
	z.ec_ok = in.ec_ok;
	return true;
}

static void cs_second(time_os_t curr_time) {
	if (irr.cs_dirty && (curr_time % 60) == 37 && !os.status.program_busy) cs_state_save();
	if (!irr.cs_en || !irr.n_cs) return;
	if ((curr_time % IRRIG_CS_INTERVAL) != 3) return;
	if ((ulong)curr_time < 1577836800UL) return; // clock not set yet
	// After a restart a zone without a shot today starts with the soak time
	// instead of shooting at once, so that a reboot loop cannot water every few
	// seconds. (Zones with a shot today carry their soak time in irrigcs.dat.)
	static bool cs_boot_guard = false;
	if (!cs_boot_guard) {
		cs_boot_guard = true;
		for (uint16_t i = 0; i < irr.n_cs; i++) {
			IrlCsState &st = irr.cs[i].st;
			if (!st.has_shot && irr.cs[i].cfg.gap_s) {
				st.has_shot = 1;
				st.next_shot_time = (uint32_t)curr_time + irr.cs[i].cfg.gap_s;
			}
		}
	}

	for (uint16_t i = 0; i < irr.n_cs; i++) {
		CsZone &z = irr.cs[i];
		IrlCsInput in;
		if (!cs_input(z, curr_time, in)) continue;
		unsigned char sid = z.sid;

		uint16_t shot = irl_cs_step(z.cfg, z.st, in);

		// EC of the day
		if (z.ec_day != in.day) { z.ec_day = in.day; z.ec_sum = 0; z.ec_n = 0; }
		if (in.ec_ok && in.ec >= 0) { z.ec_sum += in.ec; z.ec_n++; }
		if (z.ec_n || z.st.night_new) {
			CsHist *h = cs_hist_day(z, in.day);
			if (z.ec_n) h->ec100 = (uint16_t)clampl(lroundf(z.ec_sum / z.ec_n * 100.0f), 0, 65534);
			if (z.st.night_new) h->db10 = z.st.night_db >= 0 ? (int16_t)lroundf(z.st.night_db * 10.0f) : -1;
		}
		if (z.st.night_new) { z.st.night_new = 0; irr.cs_dirty = 1; }
		// the running mean of the EC is written once an hour
		if (z.ec_n && (curr_time % 3600) == 3) irr.cs_dirty = 1;

		// course of the day
		cs_trace_day(z, in.day);
		if (z.tr) {
			CsTrace &t = *z.tr;
			if (in.vwc_ok) t.vwc[in.minute / IRRIG_CS_SAMPLE_MIN] = (uint16_t)(cs_pack(in.vwc) + 1);
			if (t.n_shots && t.shots[t.n_shots - 1].open) {
				CsShotRec &r = t.shots[t.n_shots - 1];
				if (in.vwc_ok && cs_pack(in.vwc) > r.after) r.after = cs_pack(in.vwc);
				if ((int32_t)(in.now_s - t.after_until) >= 0) r.open = 0;
			}
		}

		if (shot) {
			DEBUG_PRINTF("[IRRIG] crop steering: station %d shot %d s (vwc %.1f)\n", sid, shot, in.vwc);
			if (cs_start_shot(sid, shot, curr_time)) {
				cs_trace_shot(z, in, shot, z.st.last_kind);
			} else {
				// queue full: the shot did not happen, give it back and try again at the next evaluation
				if (z.st.shots) z.st.shots--;
				z.st.has_shot = 0;
				if (z.st.last_kind == IRL_CS_SHOT_FILL && z.st.fill_left < 255) z.st.fill_left++;
			}
		}
	}
}

/** Volume of a finished run goes to the shot that caused it. */
static void cs_station_off(unsigned char sid, uint32_t duration, float volume) {
	CsZone *z = cs_find(sid);
	if (!z || !z->tr || !z->tr->n_shots || volume <= 0) return;
	CsShotRec &r = z->tr->shots[z->tr->n_shots - 1];
	if (r.vol < 0 && duration <= (uint32_t)r.dur + 5) r.vol = volume;
}

static uint8_t cs_act_zone(unsigned char sid, CsZone **zone, IrlCsInput &in, bool need_enabled) {
	CsZone *z = cs_find(sid);
	if (!z) return IRRIG_CS_ACT_NO_ZONE;
	if (need_enabled && !irr.cs_en) return IRRIG_CS_ACT_OFF;
	time_os_t now = os.now_tz();
	float seen_vwc = z->last_vwc;
	uint32_t seen = z->vwc_seen;
	if (!cs_input(*z, now, in)) return IRRIG_CS_ACT_NO_ZONE;
	// a sensor is not readable for a moment while it is being polled: the
	// reading of the last evaluation still counts for a minute
	if (!in.vwc_ok && seen && (uint32_t)now - seen <= 60) {
		in.vwc = seen_vwc; in.vwc_ok = true;
		z->last_vwc = seen_vwc; z->vwc_ok = 1;
	}
	*zone = z;
	return IRL_CS_ACT_OK;
}

uint8_t irrig_cs_shot(unsigned char sid) {
	CsZone *z = NULL;
	IrlCsInput in;
	uint8_t r = cs_act_zone(sid, &z, in, true);
	if (r != IRL_CS_ACT_OK) return r;
	if (irrig_leak_lockout()) return IRRIG_CS_ACT_LOCKED;
	IrlCsState before = z->st;
	uint8_t why = IRL_CS_ACT_OK;
	uint16_t shot = irl_cs_manual_shot(z->cfg, z->st, in, &why);
	if (!shot) return why;
	if (!cs_start_shot(sid, shot, (time_os_t)in.now_s)) {
		z->st = before;
		return IRRIG_CS_ACT_QUEUE_FULL;
	}
	DEBUG_PRINTF("[IRRIG] crop steering: station %d manual shot %d s\n", sid, shot);
	cs_trace_shot(*z, in, shot, IRL_CS_SHOT_MANUAL);
	return IRL_CS_ACT_OK;
}

uint8_t irrig_cs_pause(unsigned char sid, long minute) {
	CsZone *z = cs_find(sid);
	if (!z) return IRRIG_CS_ACT_NO_ZONE;
	if (minute < 0) {
		irl_cs_pause(z->st, 0);
	} else {
		if (minute > 1439) minute = 1439;
		uint32_t now = (uint32_t)os.now_tz();
		uint32_t until = now - (now % 86400UL) + (uint32_t)minute * 60;
		if (until <= now) until += 86400UL; // that time has passed today: tomorrow
		irl_cs_pause(z->st, until);
	}
	irr.cs_dirty = 1;
	return IRL_CS_ACT_OK;
}

uint8_t irrig_cs_fill(unsigned char sid, bool on) {
	CsZone *z = NULL;
	IrlCsInput in;
	if (!on) {
		z = cs_find(sid);
		if (!z) return IRRIG_CS_ACT_NO_ZONE;
		z->st.fill_left = 0;
		return IRL_CS_ACT_OK;
	}
	uint8_t r = cs_act_zone(sid, &z, in, true);
	if (r != IRL_CS_ACT_OK) return r;
	if (irrig_leak_lockout()) return IRRIG_CS_ACT_LOCKED;
	return irl_cs_fill_start(z->cfg, z->st, in);
}

bool irrig_cs_trace(unsigned char sid, JsonObject out) {
	CsZone *z = cs_find(sid);
	if (!z) return false;
	uint32_t now = (uint32_t)os.now_tz();
	uint16_t today = (uint16_t)(now / 86400UL);
	out["sid"] = z->sid;
	out["day"] = today;
	out["now"] = (uint16_t)((now % 86400UL) / 60);
	out["int"] = IRRIG_CS_SAMPLE_MIN;
	JsonArray vwc = out["vwc"].to<JsonArray>();
	JsonArray shots = out["shots"].to<JsonArray>();
	if (z->tr && z->tr->day == today) {
		const CsTrace &t = *z->tr;
		uint16_t last = (uint16_t)((now % 86400UL) / 60 / IRRIG_CS_SAMPLE_MIN);
		if (last >= IRRIG_CS_SAMPLES) last = IRRIG_CS_SAMPLES - 1;
		for (uint16_t i = 0; i <= last; i++) {
			if (t.vwc[i]) vwc.add(round2((t.vwc[i] - 1) / 100.0f));
			else vwc.add(-1);
		}
		for (uint8_t i = 0; i < t.n_shots; i++) {
			const CsShotRec &r = t.shots[i];
			JsonArray a = shots.add<JsonArray>();
			a.add(r.minute);
			a.add(r.kind);
			a.add(round2(r.before / 100.0f));
			if (r.after) a.add(round2(r.after / 100.0f)); else a.add(-1);
			a.add(r.dur);
			if (r.vol >= 0) a.add(round2(r.vol)); else a.add(-1);
		}
		out["drop"] = t.dropped;
	}
	out["tr"] = z->tr ? 1 : 0; // 0: no course of the day for this zone
	// 7 day history, oldest first: [day, dryback % of peak or -1, EC or -1]
	JsonArray hist = out["hist"].to<JsonArray>();
	for (int d = IRRIG_CS_HIST_DAYS - 1; d >= 0; d--) {
		uint16_t day = (uint16_t)(today - d);
		for (uint8_t i = 0; i < IRRIG_CS_HIST_DAYS; i++) {
			const CsHist &h = z->hist[i];
			if (!h.day || h.day != day) continue;
			JsonArray a = hist.add<JsonArray>();
			a.add(h.day);
			if (h.db10 >= 0) a.add(round2(h.db10 / 10.0f)); else a.add(-1);
			if (h.ec100 != 0xFFFF) a.add(round2(h.ec100 / 100.0f)); else a.add(-1);
		}
	}
	return true;
}

// ------------------------------------------------------------------
// Main loop hook
// ------------------------------------------------------------------

void irrig_ext_second(time_os_t curr_time) {
	wb_second(curr_time);
	leak_second(curr_time);
	cs_second(curr_time);
}

// ------------------------------------------------------------------
// API: RAM -> JSON
// ------------------------------------------------------------------

void irrig_ext_get(const char *section, JsonObject out) {
	if (!strcmp(section, "wb")) {
		out["en"] = irr.wb_en;
		out["et0"] = irr.wb_et0_sn;
		out["rain"] = irr.wb_rain_sn;
		out["temp"] = irr.wb_temp_sn;
		out["reff"] = round2(irr.wb_reff * 100.0f);
		out["et0d"] = round2(irr.wb_et0d);
		JsonObject st = out["st"].to<JsonObject>();
		st["day"] = irr.wb_day;
		st["et0"] = round2(irr.last_et0);
		st["rain"] = round2(irr.last_rain);
		st["src"] = irr.last_src;
		// collected so far today (-1 = nothing yet)
		st["cet0"] = irr.et0_manual >= 0 ? round2(irr.et0_manual) : (irr.has_et0 ? round2(irr.et0_sensor) : -1);
		st["crain"] = irr.rain_manual >= 0 ? round2(irr.rain_manual) : (irr.has_rain ? round2(irr.rain_sensor) : -1);
		if (irr.has_temp) { st["tmin"] = round2(irr.tmin); st["tmax"] = round2(irr.tmax); }
		JsonArray zones = out["zones"].to<JsonArray>();
		for (uint16_t i = 0; i < irr.n_wb; i++) {
			const WbZone &z = irr.wb[i];
			JsonObject o = zones.add<JsonObject>();
			o["sid"] = z.sid;
			o["kc"] = round2(z.kc);
			o["pr"] = round2(z.pr);
			o["area"] = round2(z.area);
			o["fc"] = round2(z.fc);
			o["wp"] = round2(z.wp);
			o["root"] = round2(z.root);
			o["mad"] = round2(z.mad * 100.0f);
			o["eff"] = round2(z.eff * 100.0f);
			o["max"] = z.max_pct;
			o["sn"] = z.sn;
			o["sw"] = z.sw;
			// state
			bool used = false;
			float taw = wb_taw(z);
			float d = wb_effective_depletion(z, &used);
			o["d"] = round2(d);            // depletion now [mm]
			o["dm"] = round2(z.depletion); // modelled depletion [mm]
			o["taw"] = round2(taw);
			o["raw"] = round2(taw * z.mad);
			o["sok"] = used ? 1 : 0;       // soil sensor used
			o["rt"] = (long)irl_wb_runtime(d, taw, z.mad, z.pr, z.eff, 3600, 0); // run time to refill [s]
			o["lmm"] = round2(z.last_mm);
			o["lt"] = (unsigned long)z.last_irr;
		}
	} else if (!strcmp(section, "lk")) {
		out["en"] = irr.lk_en;
		out["act"] = irr.lk_act;
		out["ithr"] = round2(irr.lk.idle_thr);
		out["idly"] = irr.lk.idle_delay_s;
		out["iwin"] = irr.lk.idle_window_s;
		out["hi"] = irr.lk.dev_high_pct;
		out["lo"] = irr.lk.dev_low_pct;
		out["ddly"] = irr.lk.dev_delay_s;
		out["hold"] = irr.lk.dev_hold_s;
		JsonObject st = out["st"].to<JsonObject>();
		st["flow"] = os.iopts[IOPT_SENSOR1_TYPE] == SENSOR_TYPE_FLOW ? 1 : 0; // flow sensor configured
		st["alarm"] = irr.lk_alarm;
		st["lock"] = irr.lk_lock;
		st["sid"] = irr.lk_alarm_sid;
		st["t"] = (unsigned long)irr.lk_alarm_time;
		st["rate"] = round2(irr.lk_alarm_rate);
		st["idle"] = round2(irr.lk_idle_rate);
		st["exp"] = round2(irr.lk_expected);
		st["cur"] = round2(irr.lk_measured);
	} else if (!strcmp(section, "cs")) {
		out["en"] = irr.cs_en;
		JsonArray zones = out["zones"].to<JsonArray>();
		for (uint16_t i = 0; i < irr.n_cs; i++) {
			const CsZone &z = irr.cs[i];
			JsonObject o = zones.add<JsonObject>();
			o["sid"] = z.sid;
			o["sn"] = z.sn;
			o["ec"] = z.ecsn;
			o["stale"] = z.stale_s;
			o["p1"] = z.cfg.t_p1;
			o["p2"] = z.cfg.t_p2;
			o["p3"] = z.cfg.t_p3;
			o["vt"] = round2(z.cfg.vwc_target);
			o["vm"] = round2(z.cfg.vwc_maint);
			o["shot"] = z.cfg.shot_s;
			o["gap"] = z.cfg.gap_s;
			o["max"] = z.cfg.max_shots;
			o["ecm"] = round2(z.cfg.ec_max);
			o["ecb"] = z.cfg.ec_boost_pct;
			o["str"] = z.cfg.strategy;
			o["dbl"] = z.cfg.db_lo;
			o["dbh"] = z.cfg.db_hi;
			o["fmax"] = z.cfg.fill_max;
			// state
			o["ph"] = z.st.phase;
			o["n"] = z.st.shots;
			o["ok"] = z.vwc_ok;
			o["vwc"] = round2(z.last_vwc);
			o["peak"] = round2(z.st.vwc_peak);
			o["ecok"] = z.ec_ok;
			o["ecv"] = z.ec_ok ? round2(z.last_ec) : 0;
			o["pk1"] = round2(z.st.peak_prev);                             // peak of the day before
			o["ndb"] = z.st.night_db >= 0 ? round2(z.st.night_db) : -1;    // dryback of the last night [% of pk1]
			o["dbr"] = irl_cs_dryback_rating(z.cfg, z.st.night_db);        // -1 below, 0 inside, 1 above the target, 2 not rated
			o["pau"] = (unsigned long)z.st.pause_until;                    // paused until (local time), 0 = not paused
			o["fill"] = z.st.fill_left;                                    // shots left of a running fill
			o["db"] = (z.vwc_ok && z.st.vwc_peak > z.last_vwc) ? round2(z.st.vwc_peak - z.last_vwc) : 0; // dryback [% VWC]
			o["next"] = z.st.has_shot ? (unsigned long)z.st.next_shot_time : 0UL;
		}
	} else if (!strcmp(section, "mt")) {
		out["stn"] = irr.mt.stn;
		out["flow"] = irr.mt.flow;
		out["irr"] = irr.mt.irr;
	}
}

#endif // OS_ENABLE_IRRIGATION_EXT
