/* OpenSprinkler Unified Firmware
 * Copyright (C) 2026 by OpenSprinklerShop
 * Stefan Schmaltz (info@opensprinklershop.de)
 *
 * Irrigation logic: reference evapotranspiration (FAO-56), daily soil water
 * balance, leak decision and crop steering state machine.
 * See irrigation_logic.h. No platform dependencies in this file.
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

#include "irrigation_logic.h"
#include <math.h>

#define IRL_PI 3.14159265358979f

static inline float irl_clamp(float v, float lo, float hi) {
	return v < lo ? lo : (v > hi ? hi : v);
}

// ===================================================================
// ET0
// ===================================================================

int irl_day_of_year(int year, int month, int day) {
	static const uint16_t cum[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
	if (month < 1) month = 1;
	if (month > 12) month = 12;
	int doy = cum[month - 1] + day;
	bool leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
	if (leap && month > 2) doy++;
	return doy;
}

float irl_extraterrestrial_radiation(float lat_deg, int doy) {
	const float gsc = 0.0820f; // solar constant [MJ/m2/min]
	float phi = lat_deg * IRL_PI / 180.0f;
	float dr = 1.0f + 0.033f * cosf(2.0f * IRL_PI * doy / 365.0f);        // eq. 23
	float delta = 0.409f * sinf(2.0f * IRL_PI * doy / 365.0f - 1.39f);    // eq. 24
	float x = -tanf(phi) * tanf(delta);
	x = irl_clamp(x, -1.0f, 1.0f); // polar day / polar night
	float ws = acosf(x);                                                  // eq. 25
	float ra = 24.0f * 60.0f / IRL_PI * gsc * dr *
	           (ws * sinf(phi) * sinf(delta) + cosf(phi) * cosf(delta) * sinf(ws));
	return ra > 0 ? ra : 0;
}

float irl_et0_hargreaves(float tmin_c, float tmax_c, float lat_deg, int doy) {
	if (tmax_c < tmin_c) { float t = tmax_c; tmax_c = tmin_c; tmin_c = t; }
	float tmean = (tmax_c + tmin_c) / 2.0f;
	float ra_mm = irl_extraterrestrial_radiation(lat_deg, doy) * 0.408f; // MJ/m2/day -> mm/day
	float et0 = 0.0023f * (tmean + 17.8f) * sqrtf(tmax_c - tmin_c) * ra_mm;
	return et0 > 0 ? et0 : 0;
}

/** Saturation vapour pressure in kPa (eq. 11). */
static float irl_es(float t_c) {
	return 0.6108f * expf(17.27f * t_c / (t_c + 237.3f));
}

float irl_et0_penman_monteith(const IrlPmInput &in) {
	float tmin = in.tmin_c, tmax = in.tmax_c;
	if (tmax < tmin) { float t = tmax; tmax = tmin; tmin = t; }
	float tmean = (tmax + tmin) / 2.0f;

	float p = 101.3f * powf((293.0f - 0.0065f * in.elev_m) / 293.0f, 5.26f); // eq. 7
	float gamma = 0.000665f * p;                                             // eq. 8
	float delta = 4098.0f * irl_es(tmean) / ((tmean + 237.3f) * (tmean + 237.3f)); // eq. 13

	float es = (irl_es(tmax) + irl_es(tmin)) / 2.0f;                         // eq. 12
	float ea = irl_clamp(in.rh_mean, 0.0f, 100.0f) / 100.0f * es;            // eq. 19

	float ra = irl_extraterrestrial_radiation(in.lat_deg, in.doy);
	float rs = in.rs_mj;
	if (rs < 0) rs = 0.16f * sqrtf(tmax - tmin) * ra;                        // eq. 50, interior location
	float rso = (0.75f + 2e-5f * in.elev_m) * ra;                            // eq. 37
	if (rso > 0 && rs > rso) rs = rso;
	float rns = (1.0f - 0.23f) * rs;                                         // eq. 38

	const float sigma = 4.903e-9f;
	float tmaxk = tmax + 273.16f, tmink = tmin + 273.16f;
	float rel = rso > 0 ? irl_clamp(rs / rso, 0.3f, 1.0f) : 0.3f;
	float eaf = ea > 0 ? ea : 0;
	float rnl = sigma * (tmaxk * tmaxk * tmaxk * tmaxk + tmink * tmink * tmink * tmink) / 2.0f *
	            (0.34f - 0.14f * sqrtf(eaf)) * (1.35f * rel - 0.35f);        // eq. 39
	float rn = rns - rnl;

	float u2 = in.wind2_ms > 0 ? in.wind2_ms : 0;
	float num = 0.408f * delta * rn + gamma * 900.0f / (tmean + 273.0f) * u2 * (es - ea);
	float den = delta + gamma * (1.0f + 0.34f * u2);
	float et0 = num / den;
	return et0 > 0 ? et0 : 0;
}

// ===================================================================
// Water balance
// ===================================================================

float irl_wb_taw(float fc_pct, float wp_pct, float root_mm) {
	float taw = (fc_pct - wp_pct) / 100.0f * root_mm;
	return taw > 0 ? taw : 0;
}

float irl_wb_daily(float depletion_mm, float et0_mm, float kc, float rain_mm, float rain_eff, float taw_mm) {
	if (et0_mm < 0) et0_mm = 0;
	if (rain_mm < 0) rain_mm = 0;
	if (kc < 0) kc = 0;
	float d = depletion_mm + et0_mm * kc - rain_mm * irl_clamp(rain_eff, 0.0f, 1.0f);
	return irl_clamp(d, 0.0f, taw_mm > 0 ? taw_mm : 0.0f);
}

float irl_wb_applied_mm(uint32_t duration_s, float precip_rate_mmh, float volume_l, float area_m2) {
	if (volume_l > 0 && area_m2 > 0) return volume_l / area_m2; // 1 l/m2 = 1 mm
	if (precip_rate_mmh <= 0) return 0;
	return precip_rate_mmh * (float)duration_s / 3600.0f;
}

float irl_wb_irrigate(float depletion_mm, float applied_mm, float efficiency, float taw_mm) {
	if (applied_mm < 0) applied_mm = 0;
	float d = depletion_mm - applied_mm * irl_clamp(efficiency, 0.0f, 1.0f);
	return irl_clamp(d, 0.0f, taw_mm > 0 ? taw_mm : 0.0f);
}

float irl_wb_depletion_from_vwc(float vwc_pct, float fc_pct, float root_mm, float taw_mm) {
	float d = (fc_pct - vwc_pct) / 100.0f * root_mm;
	return irl_clamp(d, 0.0f, taw_mm > 0 ? taw_mm : 0.0f);
}

float irl_wb_blend(float model_mm, float measured_mm, float weight) {
	weight = irl_clamp(weight, 0.0f, 1.0f);
	return model_mm * (1.0f - weight) + measured_mm * weight;
}

uint32_t irl_wb_runtime(float depletion_mm, float taw_mm, float mad, float precip_rate_mmh,
                        float efficiency, uint32_t programmed_s, uint16_t max_pct) {
	if (precip_rate_mmh <= 0 || taw_mm <= 0) return programmed_s; // not enough data: leave the program alone
	float raw = taw_mm * irl_clamp(mad, 0.0f, 1.0f);              // readily available water
	if (depletion_mm < raw || depletion_mm <= 0) return 0;         // still wet enough: skip
	efficiency = irl_clamp(efficiency, 0.05f, 1.0f);
	float seconds = depletion_mm / (precip_rate_mmh * efficiency) * 3600.0f;
	if (max_pct > 0) {
		float limit = (float)programmed_s * (float)max_pct / 100.0f;
		if (seconds > limit) seconds = limit;
	}
	if (seconds > 64800.0f) seconds = 64800.0f; // 18 h, limit of a queue element
	if (seconds < 1.0f) return 0;
	return (uint32_t)(seconds + 0.5f);
}

// ===================================================================
// Leak detection
// ===================================================================

int irl_leak_idle_step(const IrlLeakCfg &cfg, IrlLeakIdleState &st, uint32_t now_s,
                       uint32_t pulse_count, bool any_valve_open, float vol_per_pulse, float *rate_out) {
	if (any_valve_open || cfg.idle_thr <= 0) {
		st.idle = 0;
		st.win_open = 0;
		st.alarmed = 0;
		return IRL_LEAK_NONE;
	}
	if (!st.idle) {
		st.idle = 1;
		st.idle_since = now_s;
		st.win_open = 0;
	}
	if (now_s - st.idle_since < cfg.idle_delay_s) return IRL_LEAK_NONE; // pipes still settling
	if (!st.win_open) {
		st.win_open = 1;
		st.win_start = now_s;
		st.win_pulses = pulse_count;
		return IRL_LEAK_NONE;
	}
	uint32_t window = cfg.idle_window_s ? cfg.idle_window_s : 1;
	uint32_t elapsed = now_s - st.win_start;
	if (elapsed < window) return IRL_LEAK_NONE;

	uint32_t pulses = pulse_count - st.win_pulses; // wrap-safe
	float rate = (float)pulses * vol_per_pulse * 60.0f / (float)elapsed;
	if (rate_out) *rate_out = rate;
	st.win_start = now_s;
	st.win_pulses = pulse_count;

	if (rate > cfg.idle_thr) {
		if (!st.alarmed) {
			st.alarmed = 1;
			return IRL_LEAK_IDLE;
		}
	} else {
		st.alarmed = 0; // flow is gone: re-arm
	}
	return IRL_LEAK_NONE;
}

int irl_leak_dev_step(const IrlLeakCfg &cfg, IrlLeakDevState &st, uint32_t now_s,
                      uint32_t open_for_s, float expected, float measured) {
	if (open_for_s < cfg.dev_delay_s || expected <= 0) {
		st.high_active = 0;
		st.low_active = 0;
		return IRL_LEAK_NONE;
	}
	if (st.alarmed) return IRL_LEAK_NONE; // one alarm per run

	if (cfg.dev_high_pct > 0 && measured > expected * (1.0f + cfg.dev_high_pct / 100.0f)) {
		if (!st.high_active) { st.high_active = 1; st.high_since = now_s; }
		if (now_s - st.high_since >= cfg.dev_hold_s) {
			st.alarmed = IRL_LEAK_HIGH;
			return IRL_LEAK_HIGH;
		}
	} else {
		st.high_active = 0;
	}

	if (cfg.dev_low_pct > 0 && measured < expected * (1.0f - cfg.dev_low_pct / 100.0f)) {
		if (!st.low_active) { st.low_active = 1; st.low_since = now_s; }
		if (now_s - st.low_since >= cfg.dev_hold_s) {
			st.alarmed = IRL_LEAK_LOW;
			return IRL_LEAK_LOW;
		}
	} else {
		st.low_active = 0;
	}
	return IRL_LEAK_NONE;
}

// ===================================================================
// Crop steering
// ===================================================================

float irl_cs_dryback_pct(float peak, float vwc) {
	if (peak <= 0) return -1;
	float db = (peak - vwc) * 100.0f / peak;
	return db < 0 ? 0 : db;
}

int irl_cs_dryback_rating(const IrlCsCfg &cfg, float night_db) {
	if (cfg.strategy == IRL_CS_STRAT_NONE || night_db < 0 || cfg.db_hi <= cfg.db_lo) return 2;
	if (night_db < cfg.db_lo) return -1;
	if (night_db > cfg.db_hi) return 1;
	return 0;
}

static uint16_t cs_shot_len(const IrlCsCfg &cfg, bool ec_high) {
	uint32_t shot = cfg.shot_s;
	if (ec_high) shot += shot * cfg.ec_boost_pct / 100;
	if (shot > 65535) shot = 65535;
	return (uint16_t)shot;
}

static void cs_count_shot(const IrlCsCfg &cfg, IrlCsState &st, const IrlCsInput &in, uint16_t shot, uint8_t kind) {
	if (st.shots < 255) st.shots++;
	st.has_shot = 1;
	st.next_shot_time = in.now_s + shot + cfg.gap_s;
	st.last_kind = kind;
}

/** Day change, peak, end of a pause: shared by the step and the interventions. */
static void cs_roll(IrlCsState &st, const IrlCsInput &in) {
	if (st.day != in.day) { // new day: new counters
		st.day = in.day;
		st.peak_prev = st.vwc_peak; // 0 when yesterday had no reading
		st.shots = 0;
		st.target_reached = 0;
		st.vwc_peak = 0;
		st.night_done = 0;
		st.fill_left = 0;
	}
	if (in.vwc_ok && in.vwc > st.vwc_peak) st.vwc_peak = in.vwc;
	if (st.pause_until && (int32_t)(in.now_s - st.pause_until) >= 0) st.pause_until = 0;
}

uint16_t irl_cs_step(const IrlCsCfg &cfg, IrlCsState &st, const IrlCsInput &in) {
	st.last_kind = IRL_CS_SHOT_NONE;
	cs_roll(st, in);

	// dryback of the night: peak of the day before against the VWC when P1
	// begins. Only rated before the first shot of the day, and only in the
	// first hour of P1 - later the value would no longer describe the night.
	if (!st.night_done && in.minute >= cfg.t_p1) {
		if (st.shots == 0 && in.vwc_ok && st.peak_prev > 0 && in.minute < cfg.t_p1 + 60) {
			st.night_db = irl_cs_dryback_pct(st.peak_prev, in.vwc);
		} else {
			st.night_db = -1;
		}
		st.night_done = 1;
		st.night_new = 1;
	}

	// the window must lie inside one day: p1 < p3, p2 is forced in between
	bool in_window = cfg.t_p1 < cfg.t_p3 && in.minute >= cfg.t_p1 && in.minute < cfg.t_p3;
	if (in_window) {
		if (!st.target_reached && in.vwc_ok && in.vwc >= cfg.vwc_target) st.target_reached = 1;
		uint16_t t_p2 = cfg.t_p2;
		if (t_p2 < cfg.t_p1) t_p2 = cfg.t_p1;
		if (t_p2 > cfg.t_p3) t_p2 = cfg.t_p3;
		st.phase = (st.target_reached || in.minute >= t_p2) ? IRL_CS_MAINTENANCE : IRL_CS_SATURATION;
	} else {
		st.phase = IRL_CS_DRYBACK;
	}

	// a running fill ends at the target
	if (st.fill_left && in.vwc_ok && in.vwc >= cfg.vwc_target) st.fill_left = 0;
	bool fill = st.fill_left > 0;
	if (!in_window && !fill) return 0;

	if (st.pause_until) return 0;
	if (!in.vwc_ok) return 0;                  // never water blind
	if (in.zone_busy) return 0;
	if (cfg.shot_s == 0) return 0;
	if (cfg.max_shots && st.shots >= cfg.max_shots) return 0;
	if (st.has_shot && (int32_t)(in.now_s - st.next_shot_time) < 0) return 0; // soak time

	bool ec_high = cfg.ec_max > 0 && in.ec_ok && in.ec >= cfg.ec_max;
	float threshold = (fill || st.phase == IRL_CS_SATURATION) ? cfg.vwc_target : cfg.vwc_maint;
	// high EC: keep the substrate at the target to flush salts
	if (ec_high && cfg.vwc_target > threshold) threshold = cfg.vwc_target;
	if (in.vwc >= threshold) return 0;

	uint16_t shot = cs_shot_len(cfg, ec_high);
	uint8_t kind = st.phase == IRL_CS_SATURATION ? IRL_CS_SHOT_P1 : IRL_CS_SHOT_P2;
	if (fill) { st.fill_left--; kind = IRL_CS_SHOT_FILL; }
	cs_count_shot(cfg, st, in, shot, kind);
	return shot;
}

/** Checks shared by the manual shot and the fill. */
static uint8_t cs_act_check(const IrlCsCfg &cfg, IrlCsState &st, const IrlCsInput &in) {
	cs_roll(st, in);
	if (st.pause_until) return IRL_CS_ACT_PAUSED;
	if (!in.vwc_ok) return IRL_CS_ACT_NO_READING;
	if (cfg.shot_s == 0) return IRL_CS_ACT_NO_SHOT;
	if (cfg.max_shots && st.shots >= cfg.max_shots) return IRL_CS_ACT_LIMIT;
	return IRL_CS_ACT_OK;
}

uint16_t irl_cs_manual_shot(const IrlCsCfg &cfg, IrlCsState &st, const IrlCsInput &in, uint8_t *why) {
	uint8_t r = cs_act_check(cfg, st, in);
	if (r == IRL_CS_ACT_OK && in.zone_busy) r = IRL_CS_ACT_BUSY;
	if (why) *why = r;
	if (r != IRL_CS_ACT_OK) return 0;
	bool ec_high = cfg.ec_max > 0 && in.ec_ok && in.ec >= cfg.ec_max;
	uint16_t shot = cs_shot_len(cfg, ec_high);
	cs_count_shot(cfg, st, in, shot, IRL_CS_SHOT_MANUAL);
	return shot;
}

uint8_t irl_cs_fill_start(const IrlCsCfg &cfg, IrlCsState &st, const IrlCsInput &in) {
	uint8_t r = cs_act_check(cfg, st, in);
	if (r != IRL_CS_ACT_OK) return r;
	// Same rule as the manual shot: a running, queued or blocked zone is no
	// "done", the reply would otherwise promise watering that does not come
	if (in.zone_busy) return IRL_CS_ACT_BUSY;
	if (in.vwc >= cfg.vwc_target) return IRL_CS_ACT_AT_TARGET;
	st.fill_left = cfg.fill_max ? cfg.fill_max : 1;
	return IRL_CS_ACT_OK;
}

void irl_cs_pause(IrlCsState &st, uint32_t until_s) {
	st.pause_until = until_s;
	if (until_s) st.fill_left = 0;
}
