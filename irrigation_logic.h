/* OpenSprinkler Unified Firmware
 * Copyright (C) 2026 by OpenSprinklerShop
 * Stefan Schmaltz (info@opensprinklershop.de)
 *
 * Irrigation logic: reference evapotranspiration (FAO-56), daily soil water
 * balance, leak decision and crop steering state machine.
 *
 * This file and irrigation_logic.cpp are deliberately free of any Arduino,
 * OpenSprinkler or filesystem dependency so the same code runs on the
 * controller and in the host tests (tests/test_irrigation_logic.cpp).
 * All state is passed in by the caller; nothing here allocates memory.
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

#ifndef _IRRIGATION_LOGIC_H
#define _IRRIGATION_LOGIC_H

#include <stdint.h>

// ===================================================================
// Reference evapotranspiration ET0 (FAO Irrigation and Drainage Paper 56)
// ===================================================================

/** Day of the year (1..366) for a calendar date. */
int irl_day_of_year(int year, int month, int day);

/** Extraterrestrial radiation Ra in MJ/m2/day (FAO-56 eq. 21).
 *  lat_deg: latitude in degrees (north positive), doy: day of the year. */
float irl_extraterrestrial_radiation(float lat_deg, int doy);

/** ET0 after Hargreaves-Samani in mm/day (FAO-56 eq. 52).
 *  Needs only daily min/max air temperature in degrees Celsius. */
float irl_et0_hargreaves(float tmin_c, float tmax_c, float lat_deg, int doy);

/** Input for the FAO-56 Penman-Monteith equation (eq. 6). */
struct IrlPmInput {
	float tmin_c;      // daily minimum air temperature [deg C]
	float tmax_c;      // daily maximum air temperature [deg C]
	float rh_mean;     // mean relative humidity [%]
	float wind2_ms;    // wind speed at 2 m height [m/s]
	float rs_mj;       // solar radiation [MJ/m2/day]; < 0: estimate from the temperature range (eq. 50)
	float lat_deg;     // latitude [deg]
	float elev_m;      // elevation above sea level [m]
	int   doy;         // day of the year
};

/** ET0 after FAO-56 Penman-Monteith in mm/day (never negative). */
float irl_et0_penman_monteith(const IrlPmInput &in);

// ===================================================================
// Daily soil water balance per zone (FAO-56 chapter 8, root zone depletion)
// ===================================================================

/** Total available water TAW in mm from field capacity and wilting point
 *  (volumetric water content in %) and the root depth in mm. */
float irl_wb_taw(float fc_pct, float wp_pct, float root_mm);

/** One daily step of the root zone depletion Dr in mm:
 *  Dr = Dr + ET0*Kc - rain*rain_eff, limited to 0..TAW (surplus rain is lost
 *  as runoff / deep percolation). rain_eff is a fraction 0..1. */
float irl_wb_daily(float depletion_mm, float et0_mm, float kc, float rain_mm, float rain_eff, float taw_mm);

/** Water depth in mm applied by one run. With a measured volume and a known
 *  area the depth is volume/area, otherwise duration * precipitation rate. */
float irl_wb_applied_mm(uint32_t duration_s, float precip_rate_mmh, float volume_l, float area_m2);

/** Credit an irrigation of applied_mm (gross) with the given application
 *  efficiency (fraction 0..1) to the depletion. Result is limited to 0..TAW. */
float irl_wb_irrigate(float depletion_mm, float applied_mm, float efficiency, float taw_mm);

/** Depletion in mm derived from a measured volumetric water content. */
float irl_wb_depletion_from_vwc(float vwc_pct, float fc_pct, float root_mm, float taw_mm);

/** Blend modelled and measured depletion. weight 0 = model only, 1 = sensor only. */
float irl_wb_blend(float model_mm, float measured_mm, float weight);

/** Run time in seconds needed to refill the depletion, or 0 when the zone is
 *  still wetter than the allowed depletion (mad = fraction of TAW) and the
 *  run is to be skipped. The result is limited to max_pct percent of the
 *  programmed run time (max_pct 0 = no limit). */
uint32_t irl_wb_runtime(float depletion_mm, float taw_mm, float mad, float precip_rate_mmh,
                        float efficiency, uint32_t programmed_s, uint16_t max_pct);

// ===================================================================
// Leak detection
// ===================================================================

enum {
	IRL_LEAK_NONE = 0,
	IRL_LEAK_IDLE,  // flow although every valve is closed
	IRL_LEAK_HIGH,  // flow above the learned station flow
	IRL_LEAK_LOW    // flow below the learned station flow (clogged, closed supply)
};

struct IrlLeakCfg {
	float    idle_thr;      // volume per minute tolerated with all valves closed; <= 0: check off
	uint16_t idle_delay_s;  // settle time after the last valve closed
	uint16_t idle_window_s; // measuring window for the idle flow
	uint8_t  dev_high_pct;  // allowed excess over the learned flow in percent; 0: check off
	uint8_t  dev_low_pct;   // allowed shortfall below the learned flow in percent; 0: check off
	uint16_t dev_delay_s;   // ignore the flow for this long after a valve opened
	uint16_t dev_hold_s;    // deviation must persist this long before it counts
};

struct IrlLeakIdleState {
	uint32_t idle_since;   // time the system became idle
	uint32_t win_start;    // start of the current measuring window
	uint32_t win_pulses;   // pulse counter at win_start
	uint8_t  idle;         // system is idle
	uint8_t  win_open;     // a measuring window is running
	uint8_t  alarmed;      // alarm raised and not yet re-armed
};

/** Idle (all valves closed) leak check, call about once per second.
 *  pulse_count: running flow pulse counter, vol_per_pulse: volume of a pulse.
 *  rate_out (optional) receives the flow of the last completed window.
 *  Returns IRL_LEAK_IDLE once when the flow over a window exceeds the
 *  threshold; re-arms after a window below the threshold or after watering. */
int irl_leak_idle_step(const IrlLeakCfg &cfg, IrlLeakIdleState &st, uint32_t now_s,
                       uint32_t pulse_count, bool any_valve_open, float vol_per_pulse, float *rate_out);

struct IrlLeakDevState {
	uint32_t high_since;
	uint32_t low_since;
	uint8_t  high_active;
	uint8_t  low_active;
	uint8_t  alarmed;      // IRL_LEAK_HIGH / IRL_LEAK_LOW once raised for this run
};

/** Deviation from the learned flow while stations run, call about once per second.
 *  open_for_s: seconds since the last valve change, expected: learned flow
 *  (volume/min, <= 0: unknown), measured: current flow (volume/min).
 *  Returns IRL_LEAK_HIGH or IRL_LEAK_LOW once per run. */
int irl_leak_dev_step(const IrlLeakCfg &cfg, IrlLeakDevState &st, uint32_t now_s,
                      uint32_t open_for_s, float expected, float measured);

// ===================================================================
// Crop steering (VWC / EC driven shots)
// ===================================================================

enum {
	IRL_CS_DRYBACK = 0,     // outside the irrigation window: no shots, substrate dries back
	IRL_CS_SATURATION,      // P1: shots until the target VWC is reached
	IRL_CS_MAINTENANCE      // P2: shots whenever the VWC falls below the maintenance level
};

struct IrlCsCfg {
	uint16_t t_p1;          // start of the irrigation window / saturation phase [minute of day]
	uint16_t t_p2;          // latest start of the maintenance phase [minute of day]
	uint16_t t_p3;          // end of the irrigation window, start of the dryback [minute of day]
	float    vwc_target;    // P1 target VWC [%]
	float    vwc_maint;     // P2: shot when the VWC is below this [%]
	uint16_t shot_s;        // shot size [s]
	uint16_t gap_s;         // minimum pause after a shot (soak time) [s]
	uint8_t  max_shots;     // safety limit of shots per day; 0: no limit
	float    ec_max;        // EC limit; <= 0: EC not used
	uint8_t  ec_boost_pct;  // shot enlargement in percent while the EC is above ec_max
	uint8_t  strategy;      // IRL_CS_STRAT_*: sets the target band of the overnight dryback
	uint8_t  db_lo;         // overnight dryback target, lower bound [% of the peak of the day before]
	uint8_t  db_hi;         // overnight dryback target, upper bound
	uint8_t  fill_max;      // upper limit of shots of one "fill to target" run
};

enum { IRL_CS_STRAT_NONE = 0, IRL_CS_STRAT_VEGETATIVE, IRL_CS_STRAT_GENERATIVE };

/** Kind of a shot, for the shot list. */
enum { IRL_CS_SHOT_NONE = 0, IRL_CS_SHOT_P1, IRL_CS_SHOT_P2, IRL_CS_SHOT_MANUAL, IRL_CS_SHOT_FILL };

/** Why an intervention was not carried out. */
enum {
	IRL_CS_ACT_OK = 0,
	IRL_CS_ACT_NO_READING,  // no valid, fresh VWC reading: never water blind
	IRL_CS_ACT_BUSY,        // zone runs or is queued, or the controller blocks watering
	IRL_CS_ACT_LIMIT,       // shots of the day used up
	IRL_CS_ACT_PAUSED,      // zone is paused
	IRL_CS_ACT_NO_SHOT,     // shot size is 0
	IRL_CS_ACT_AT_TARGET    // fill: the VWC already is at the target
};

struct IrlCsState {
	uint16_t day;           // day the counters belong to
	uint8_t  phase;         // IRL_CS_*
	uint8_t  shots;         // shots today
	uint8_t  target_reached;// P1 target reached today
	uint8_t  has_shot;      // next_shot_time is valid
	uint32_t next_shot_time;// earliest time of the next shot
	float    vwc_peak;      // highest VWC seen today
	float    peak_prev;     // highest VWC of the day before, 0 = unknown
	float    night_db;      // dryback of the last night [% of peak_prev], < 0 = unknown
	uint8_t  night_done;    // night_db was settled today
	uint8_t  night_new;     // set for one step when night_db was settled (the caller clears it)
	uint8_t  fill_left;     // shots left of a running "fill to target", 0 = none
	uint8_t  last_kind;     // IRL_CS_SHOT_* of the shot the last step returned
	uint32_t pause_until;   // no shots before this time, 0 = not paused
};

struct IrlCsInput {
	uint32_t now_s;         // local time [s]
	uint16_t day;           // local day number
	uint16_t minute;        // local minute of the day
	float    vwc;           // volumetric water content [%]
	bool     vwc_ok;        // VWC reading is valid and fresh
	float    ec;            // EC reading
	bool     ec_ok;         // EC reading is valid and fresh
	bool     zone_busy;     // the zone is running or queued
};

/** One step of the crop steering automaton, call every few seconds.
 *  Returns the shot length in seconds to start now, or 0. */
uint16_t irl_cs_step(const IrlCsCfg &cfg, IrlCsState &st, const IrlCsInput &in);

/** Dryback in percent of the peak: 100 * (peak - vwc) / peak, never negative; -1 without a peak. */
float irl_cs_dryback_pct(float peak, float vwc);

/** Position of the overnight dryback against the target band of the strategy:
 *  -1 below, 0 inside, 1 above, 2 not rated (no strategy or no value). */
int irl_cs_dryback_rating(const IrlCsCfg &cfg, float night_db);

/** Manual shot now. Counts as a shot of the day and restarts the pause; the
 *  pause since the last shot is not awaited. Returns the shot length or 0 and
 *  the reason in *why (IRL_CS_ACT_*). */
uint16_t irl_cs_manual_shot(const IrlCsCfg &cfg, IrlCsState &st, const IrlCsInput &in, uint8_t *why);

/** Start "fill to target": shots in the distance of the pause until the target
 *  VWC is reached, at most cfg.fill_max shots, also outside the irrigation
 *  window. Returns IRL_CS_ACT_*. */
uint8_t irl_cs_fill_start(const IrlCsCfg &cfg, IrlCsState &st, const IrlCsInput &in);

/** Pause the zone until the given local time (0 = resume). A running fill ends. */
void irl_cs_pause(IrlCsState &st, uint32_t until_s);

#endif // _IRRIGATION_LOGIC_H
