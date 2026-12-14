/* Host tests for irrigation_logic.cpp (no controller needed).
 *
 * Build and run:
 *   g++ -std=gnu++14 -Wall -I. -o tests/test_irrigation_logic tests/test_irrigation_logic.cpp irrigation_logic.cpp -lm
 *   ./tests/test_irrigation_logic
 * or: make test
 *
 * Reference values for ET0 come from the worked examples in FAO Irrigation
 * and Drainage Paper 56 (examples 8, 18 and 20).
 */
#include <stdio.h>
#include <math.h>
#include <string.h>
#include "../irrigation_logic.h"

static int g_fail = 0, g_run = 0;

#define CHECK(cond) do { g_run++; if (!(cond)) { g_fail++; \
	printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_NEAR(a, b, tol) do { g_run++; double _a = (a), _b = (b); \
	if (fabs(_a - _b) > (tol)) { g_fail++; \
	printf("FAIL %s:%d: %s = %.4f, expected %.4f +- %.4f\n", __FILE__, __LINE__, #a, _a, _b, (double)(tol)); } } while (0)

static void test_et0() {
	CHECK(irl_day_of_year(2026, 1, 1) == 1);
	CHECK(irl_day_of_year(2026, 12, 31) == 365);
	CHECK(irl_day_of_year(2028, 3, 1) == 61); // leap year
	CHECK(irl_day_of_year(2026, 9, 3) == 246);

	// FAO-56 example 8: 20 deg S, 3 September -> Ra = 32.2 MJ/m2/day
	CHECK_NEAR(irl_extraterrestrial_radiation(-20.0f, 246), 32.2, 0.3);
	// polar night must not produce NaN or negative radiation
	float ra = irl_extraterrestrial_radiation(80.0f, 355);
	CHECK(ra >= 0 && ra < 0.5f);

	// FAO-56 example 20: 45.72 deg N, 15 July, Tmax 26.6, Tmin 14.8 -> 5.0 mm/day
	CHECK_NEAR(irl_et0_hargreaves(14.8f, 26.6f, 45.72f, 196), 5.0, 0.2);
	// swapped min/max gives the same result
	CHECK_NEAR(irl_et0_hargreaves(26.6f, 14.8f, 45.72f, 196), irl_et0_hargreaves(14.8f, 26.6f, 45.72f, 196), 0.001);
	// winter day in central Europe: small but not negative
	float w = irl_et0_hargreaves(-8.0f, -2.0f, 51.0f, 15);
	CHECK(w >= 0 && w < 1.0f);

	// FAO-56 example 18: Brussels, 6 July, 50.8 deg N, 100 m, Tmax 21.5, Tmin 12.3,
	// u2 = 2.078 m/s, Rs = 22.07 MJ/m2/day, ea = 1.409 kPa (RH mean about 70.6 %) -> 3.9 mm/day
	IrlPmInput pm;
	pm.tmin_c = 12.3f; pm.tmax_c = 21.5f; pm.rh_mean = 70.6f; pm.wind2_ms = 2.078f;
	pm.rs_mj = 22.07f; pm.lat_deg = 50.8f; pm.elev_m = 100; pm.doy = 187;
	CHECK_NEAR(irl_et0_penman_monteith(pm), 3.9, 0.25);
	// without measured radiation the estimate stays in a plausible range
	pm.rs_mj = -1;
	float est = irl_et0_penman_monteith(pm);
	CHECK(est > 2.0f && est < 5.5f);
}

static void test_water_balance() {
	// loam: FC 30 %, WP 12 %, roots 200 mm -> TAW 36 mm
	float taw = irl_wb_taw(30, 12, 200);
	CHECK_NEAR(taw, 36.0, 0.01);
	CHECK(irl_wb_taw(10, 12, 200) == 0);

	// dry summer day: ET0 5 mm, Kc 0.8 -> 4 mm more depletion
	CHECK_NEAR(irl_wb_daily(10, 5, 0.8f, 0, 0.8f, taw), 14.0, 0.01);
	// 10 mm rain at 80 % efficiency
	CHECK_NEAR(irl_wb_daily(10, 5, 0.8f, 10, 0.8f, taw), 6.0, 0.01);
	// heavy rain refills, never below zero
	CHECK_NEAR(irl_wb_daily(10, 5, 0.8f, 60, 0.8f, taw), 0.0, 0.01);
	// never drier than TAW
	CHECK_NEAR(irl_wb_daily(35, 8, 1.0f, 0, 0.8f, taw), 36.0, 0.01);
	// bad inputs are ignored
	CHECK_NEAR(irl_wb_daily(10, -3, 0.8f, -5, 0.8f, taw), 10.0, 0.01);

	// applied depth: 20 min at 15 mm/h = 5 mm; 120 l on 20 m2 = 6 mm
	CHECK_NEAR(irl_wb_applied_mm(1200, 15, 0, 0), 5.0, 0.01);
	CHECK_NEAR(irl_wb_applied_mm(1200, 15, 120, 20), 6.0, 0.01);
	CHECK_NEAR(irl_wb_applied_mm(1200, 0, 0, 0), 0.0, 0.01);
	CHECK_NEAR(irl_wb_irrigate(14, 5, 0.8f, taw), 10.0, 0.01);
	CHECK_NEAR(irl_wb_irrigate(2, 50, 0.8f, taw), 0.0, 0.01);

	// sensor: VWC 24 % at FC 30 % and 200 mm roots -> 12 mm missing
	CHECK_NEAR(irl_wb_depletion_from_vwc(24, 30, 200, taw), 12.0, 0.01);
	CHECK_NEAR(irl_wb_depletion_from_vwc(35, 30, 200, taw), 0.0, 0.01);  // wetter than FC
	CHECK_NEAR(irl_wb_depletion_from_vwc(5, 30, 200, taw), 36.0, 0.01);  // drier than WP
	CHECK_NEAR(irl_wb_blend(20, 12, 0.5f), 16.0, 0.01);
	CHECK_NEAR(irl_wb_blend(20, 12, 1.0f), 12.0, 0.01);
	CHECK_NEAR(irl_wb_blend(20, 12, 0.0f), 20.0, 0.01);

	// run time: MAD 50 % -> RAW 18 mm
	CHECK(irl_wb_runtime(10, taw, 0.5f, 15, 0.8f, 1800, 100) == 0);       // wet enough: skip
	// 18 mm at 15 mm/h * 0.8 = 1.5 h, limited to the programmed 30 min
	CHECK(irl_wb_runtime(18, taw, 0.5f, 15, 0.8f, 1800, 100) == 1800);
	// limit 400 %: 18 mm / 12 mm/h = 5400 s
	CHECK(irl_wb_runtime(18, taw, 0.5f, 15, 0.8f, 1800, 400) == 5400);
	// no limit
	CHECK(irl_wb_runtime(18, taw, 0.5f, 15, 0.8f, 600, 0) == 5400);
	// missing zone data leaves the program unchanged
	CHECK(irl_wb_runtime(18, taw, 0.5f, 0, 0.8f, 1800, 100) == 1800);
	CHECK(irl_wb_runtime(18, 0, 0.5f, 15, 0.8f, 1800, 100) == 1800);

	// a week without rain triggers a run on the day RAW is reached
	float d = 0; int first = -1;
	for (int day = 0; day < 7; day++) {
		d = irl_wb_daily(d, 5, 0.8f, 0, 0.8f, taw);
		if (first < 0 && irl_wb_runtime(d, taw, 0.5f, 15, 0.8f, 3600, 0) > 0) first = day;
	}
	CHECK(first == 4); // 5 days * 4 mm = 20 mm >= 18 mm
}

static void test_leak_idle() {
	IrlLeakCfg cfg; memset(&cfg, 0, sizeof(cfg));
	cfg.idle_thr = 0.5f; cfg.idle_delay_s = 60; cfg.idle_window_s = 300;
	IrlLeakIdleState st; memset(&st, 0, sizeof(st));
	const float vpp = 1.0f; // 1 litre per pulse
	uint32_t pulses = 1000;
	float rate = -1;

	// valves open: nothing happens
	CHECK(irl_leak_idle_step(cfg, st, 100, pulses, true, vpp, &rate) == IRL_LEAK_NONE);
	// valves close at t=101; water still running out of the pipes for 30 s
	int ev = IRL_LEAK_NONE;
	for (uint32_t t = 101; t < 131; t++) { pulses++; ev |= irl_leak_idle_step(cfg, st, t, pulses, false, vpp, &rate); }
	CHECK(ev == IRL_LEAK_NONE);
	// quiet for 10 minutes: no alarm
	for (uint32_t t = 131; t < 731; t++) ev |= irl_leak_idle_step(cfg, st, t, pulses, false, vpp, &rate);
	CHECK(ev == IRL_LEAK_NONE);
	CHECK_NEAR(rate, 0.0, 0.001);
	// leak: 1 pulse every 30 s = 2 l/min
	int alarms = 0;
	for (uint32_t t = 731; t < 2000; t++) {
		if (t % 30 == 0) pulses++;
		if (irl_leak_idle_step(cfg, st, t, pulses, false, vpp, &rate) == IRL_LEAK_IDLE) alarms++;
	}
	CHECK(alarms == 1); // reported once, not every window
	CHECK_NEAR(rate, 2.0, 0.25);
	// flow stops: re-arm, a new leak is reported again
	for (uint32_t t = 2000; t < 2700; t++) irl_leak_idle_step(cfg, st, t, pulses, false, vpp, &rate);
	CHECK(st.alarmed == 0);
	alarms = 0;
	for (uint32_t t = 2700; t < 3400; t++) {
		if (t % 30 == 0) pulses++;
		if (irl_leak_idle_step(cfg, st, t, pulses, false, vpp, &rate) == IRL_LEAK_IDLE) alarms++;
	}
	CHECK(alarms == 1);
	// a single drip below the threshold is tolerated: 1 pulse in 5 min = 0.2 l/min
	memset(&st, 0, sizeof(st)); alarms = 0;
	for (uint32_t t = 5000; t < 7000; t++) {
		if (t % 300 == 0) pulses++;
		if (irl_leak_idle_step(cfg, st, t, pulses, false, vpp, &rate) == IRL_LEAK_IDLE) alarms++;
	}
	CHECK(alarms == 0);
	// threshold 0 switches the check off
	cfg.idle_thr = 0; memset(&st, 0, sizeof(st)); alarms = 0;
	for (uint32_t t = 8000; t < 9000; t++) {
		pulses++;
		if (irl_leak_idle_step(cfg, st, t, pulses, false, vpp, &rate) == IRL_LEAK_IDLE) alarms++;
	}
	CHECK(alarms == 0);
}

static void test_leak_deviation() {
	IrlLeakCfg cfg; memset(&cfg, 0, sizeof(cfg));
	cfg.dev_high_pct = 30; cfg.dev_low_pct = 50; cfg.dev_delay_s = 180; cfg.dev_hold_s = 30;
	IrlLeakDevState st; memset(&st, 0, sizeof(st));

	// the surge right after opening is ignored
	int ev = IRL_LEAK_NONE;
	for (uint32_t t = 0; t < 180; t++) ev |= irl_leak_dev_step(cfg, st, 1000 + t, t, 10.0f, 25.0f);
	CHECK(ev == IRL_LEAK_NONE);
	// normal flow within +-30 %
	for (uint32_t t = 180; t < 400; t++) ev |= irl_leak_dev_step(cfg, st, 1000 + t, t, 10.0f, 11.5f);
	CHECK(ev == IRL_LEAK_NONE);
	// a short spike (10 s) does not count
	for (uint32_t t = 400; t < 410; t++) ev |= irl_leak_dev_step(cfg, st, 1000 + t, t, 10.0f, 20.0f);
	for (uint32_t t = 410; t < 450; t++) ev |= irl_leak_dev_step(cfg, st, 1000 + t, t, 10.0f, 10.0f);
	CHECK(ev == IRL_LEAK_NONE);
	// burst pipe: 60 % too much for longer than the hold time
	int high = 0; uint32_t when = 0;
	for (uint32_t t = 450; t < 600; t++) {
		if (irl_leak_dev_step(cfg, st, 1000 + t, t, 10.0f, 16.0f) == IRL_LEAK_HIGH) { high++; if (!when) when = t; }
	}
	CHECK(high == 1);
	CHECK(when == 480);

	// low flow / closed supply
	memset(&st, 0, sizeof(st));
	int low = 0;
	for (uint32_t t = 180; t < 300; t++) {
		if (irl_leak_dev_step(cfg, st, 1000 + t, t, 10.0f, 2.0f) == IRL_LEAK_LOW) low++;
	}
	CHECK(low == 1);
	// no learned flow: no decision
	memset(&st, 0, sizeof(st)); ev = IRL_LEAK_NONE;
	for (uint32_t t = 180; t < 300; t++) ev |= irl_leak_dev_step(cfg, st, 1000 + t, t, 0.0f, 50.0f);
	CHECK(ev == IRL_LEAK_NONE);
	// checks switched off
	cfg.dev_high_pct = 0; cfg.dev_low_pct = 0; memset(&st, 0, sizeof(st));
	for (uint32_t t = 180; t < 300; t++) ev |= irl_leak_dev_step(cfg, st, 1000 + t, t, 10.0f, 50.0f);
	CHECK(ev == IRL_LEAK_NONE);
}

/** Simulated substrate: every shot second adds water, time removes it. */
struct CsSim {
	IrlCsCfg cfg; IrlCsState st; float vwc; float ec; bool ec_ok; bool vwc_ok;
	int shots; uint32_t busy_until; int shot_seconds;
	uint8_t phase_at[1440];
	void run_day(uint16_t day) {
		for (uint32_t s = 0; s < 86400; s += 10) {
			uint32_t now = (uint32_t)day * 86400 + s;
			IrlCsInput in;
			in.now_s = now; in.day = day; in.minute = (uint16_t)(s / 60);
			in.vwc = vwc; in.vwc_ok = vwc_ok; in.ec = ec; in.ec_ok = ec_ok;
			in.zone_busy = now < busy_until;
			uint16_t shot = irl_cs_step(cfg, st, in);
			if (shot) { shots++; shot_seconds += shot; busy_until = now + shot; vwc += shot * 0.1f; } // 30 s -> +3 %
			vwc -= 0.0035f; // about 1.26 % per hour
			if (vwc < 5) vwc = 5;
			phase_at[s / 60] = st.phase;
		}
	}
};

static void test_crop_steering() {
	CsSim sim; memset(&sim, 0, sizeof(sim));
	sim.cfg.t_p1 = 8 * 60; sim.cfg.t_p2 = 11 * 60; sim.cfg.t_p3 = 16 * 60;
	sim.cfg.vwc_target = 45; sim.cfg.vwc_maint = 41; sim.cfg.shot_s = 30; sim.cfg.gap_s = 600;
	sim.cfg.max_shots = 30; sim.cfg.ec_max = 0; sim.cfg.ec_boost_pct = 50;
	sim.vwc = 33; sim.vwc_ok = true;

	sim.run_day(100);
	CHECK(sim.phase_at[7 * 60] == IRL_CS_DRYBACK);        // before the window
	CHECK(sim.phase_at[8 * 60 + 5] == IRL_CS_SATURATION); // P1
	CHECK(sim.phase_at[12 * 60] == IRL_CS_MAINTENANCE);   // P2
	CHECK(sim.phase_at[17 * 60] == IRL_CS_DRYBACK);       // P3
	CHECK(sim.st.target_reached == 1);
	CHECK(sim.shots >= 5 && sim.shots <= 12);             // 4-5 ramp-up shots plus maintenance
	CHECK(sim.st.vwc_peak >= 45 && sim.st.vwc_peak < 49); // no overshoot beyond one shot
	CHECK(sim.vwc < 41);                                  // dried back over night
	int day1 = sim.shots;

	// second day starts again with P1 and new counters
	sim.run_day(101);
	CHECK(sim.st.day == 101);
	CHECK(sim.shots > day1);
	CHECK(sim.st.shots == sim.shots - day1);

	// soak time: two shots are never closer than shot + gap
	{
		IrlCsState st; memset(&st, 0, sizeof(st));
		IrlCsInput in; memset(&in, 0, sizeof(in));
		in.day = 1; in.minute = 9 * 60; in.now_s = 86400 + 9 * 3600; in.vwc = 30; in.vwc_ok = true;
		CHECK(irl_cs_step(sim.cfg, st, in) == 30);
		in.now_s += 100; CHECK(irl_cs_step(sim.cfg, st, in) == 0);
		in.now_s += 529; CHECK(irl_cs_step(sim.cfg, st, in) == 0);
		in.now_s += 1;   CHECK(irl_cs_step(sim.cfg, st, in) == 30);
		// busy zone blocks
		in.now_s += 5000; in.zone_busy = true; CHECK(irl_cs_step(sim.cfg, st, in) == 0);
		in.zone_busy = false;
		// stale sensor: no blind watering
		in.vwc_ok = false; CHECK(irl_cs_step(sim.cfg, st, in) == 0);
		in.vwc_ok = true;
		// outside the window
		in.minute = 17 * 60; CHECK(irl_cs_step(sim.cfg, st, in) == 0);
		CHECK(st.phase == IRL_CS_DRYBACK);
	}

	// daily shot limit
	{
		IrlCsCfg cfg = sim.cfg; cfg.max_shots = 3; cfg.gap_s = 0;
		IrlCsState st; memset(&st, 0, sizeof(st));
		IrlCsInput in; memset(&in, 0, sizeof(in));
		in.day = 5; in.minute = 9 * 60; in.vwc = 20; in.vwc_ok = true;
		int n = 0;
		for (int i = 0; i < 50; i++) { in.now_s = 432000 + 32400 + i * 60; if (irl_cs_step(cfg, st, in)) n++; }
		CHECK(n == 3);
		// the next day the limit starts again
		in.day = 6; in.now_s += 86400;
		CHECK(irl_cs_step(cfg, st, in) == 30);
	}

	// EC above the limit: larger shots and the substrate is held at the target
	{
		IrlCsCfg cfg = sim.cfg; cfg.ec_max = 3.0f;
		IrlCsState st; memset(&st, 0, sizeof(st));
		IrlCsInput in; memset(&in, 0, sizeof(in));
		in.day = 7; in.minute = 13 * 60; in.now_s = 7 * 86400 + 13 * 3600; // P2 by time
		in.vwc = 43; in.vwc_ok = true; in.ec = 2.0f; in.ec_ok = true;
		CHECK(irl_cs_step(cfg, st, in) == 0);       // 43 % >= maintenance level
		in.ec = 3.5f;
		CHECK(irl_cs_step(cfg, st, in) == 45);      // flush: below target, shot +50 %
		in.now_s += 10000; in.ec_ok = false;
		CHECK(irl_cs_step(cfg, st, in) == 0);       // EC sensor gone: back to plain VWC control
	}

	// window that would wrap midnight is rejected (stays in dryback)
	{
		IrlCsCfg cfg = sim.cfg; cfg.t_p1 = 20 * 60; cfg.t_p3 = 6 * 60;
		IrlCsState st; memset(&st, 0, sizeof(st));
		IrlCsInput in; memset(&in, 0, sizeof(in));
		in.day = 9; in.minute = 22 * 60; in.now_s = 1000; in.vwc = 10; in.vwc_ok = true;
		CHECK(irl_cs_step(cfg, st, in) == 0);
	}
}

/** Strategy / overnight dryback, manual shot, pause, fill to target. */
static void test_crop_steering_main() {
	CsSim sim; memset(&sim, 0, sizeof(sim));
	sim.cfg.t_p1 = 8 * 60; sim.cfg.t_p2 = 11 * 60; sim.cfg.t_p3 = 16 * 60;
	sim.cfg.vwc_target = 45; sim.cfg.vwc_maint = 41; sim.cfg.shot_s = 30; sim.cfg.gap_s = 600;
	sim.cfg.max_shots = 30; sim.cfg.ec_boost_pct = 50;
	sim.cfg.strategy = IRL_CS_STRAT_GENERATIVE; sim.cfg.db_lo = 25; sim.cfg.db_hi = 35; sim.cfg.fill_max = 6;
	sim.vwc = 33; sim.vwc_ok = true;

	// first day: nothing known about the night before
	sim.run_day(200);
	CHECK(sim.st.night_done == 1);
	CHECK(sim.st.night_db < 0);
	CHECK(irl_cs_dryback_rating(sim.cfg, sim.st.night_db) == 2);
	float peak1 = sim.st.vwc_peak;

	// second day: peak of day one against the VWC at the start of P1
	sim.st.night_new = 0;
	sim.run_day(201);
	CHECK(sim.st.peak_prev == peak1);
	CHECK(sim.st.night_new == 1);
	// 16 h of drying at 1.26 %/h from about 41 %: roughly 20 points, 40-50 % of the peak
	CHECK(sim.st.night_db > 35 && sim.st.night_db < 55);
	CHECK(irl_cs_dryback_rating(sim.cfg, sim.st.night_db) == 1);   // above 25-35
	sim.cfg.db_lo = 35; sim.cfg.db_hi = 55;
	CHECK(irl_cs_dryback_rating(sim.cfg, sim.st.night_db) == 0);
	sim.cfg.db_lo = 60; sim.cfg.db_hi = 70;
	CHECK(irl_cs_dryback_rating(sim.cfg, sim.st.night_db) == -1);
	sim.cfg.strategy = IRL_CS_STRAT_NONE;
	CHECK(irl_cs_dryback_rating(sim.cfg, sim.st.night_db) == 2);

	CHECK(irl_cs_dryback_pct(50, 40) > 19.99f && irl_cs_dryback_pct(50, 40) < 20.01f);
	CHECK(irl_cs_dryback_pct(50, 55) == 0);
	CHECK(irl_cs_dryback_pct(0, 40) < 0);

	// the night is not rated when the reading is missing at the start of P1,
	// and a later reading does not make up for it
	{
		IrlCsState st; memset(&st, 0, sizeof(st));
		IrlCsInput in; memset(&in, 0, sizeof(in));
		st.day = 299; st.vwc_peak = 48;
		in.day = 300; in.now_s = 300u * 86400 + 8 * 3600; in.minute = 8 * 60; in.vwc_ok = false;
		irl_cs_step(sim.cfg, st, in);
		CHECK(st.peak_prev == 48);
		CHECK(st.night_done == 1 && st.night_db < 0);
		in.vwc_ok = true; in.vwc = 30; in.now_s += 60; in.minute++;
		irl_cs_step(sim.cfg, st, in);
		CHECK(st.night_db < 0);
	}

	// manual shot: counts, restarts the pause, ignores the running pause between shots
	{
		IrlCsCfg cfg = sim.cfg; cfg.max_shots = 3;
		IrlCsState st; memset(&st, 0, sizeof(st));
		IrlCsInput in; memset(&in, 0, sizeof(in));
		uint8_t why = 99;
		in.day = 400; in.now_s = 400u * 86400 + 12 * 3600; in.minute = 12 * 60; in.vwc = 40; in.vwc_ok = true;
		CHECK(irl_cs_step(cfg, st, in) == 30);                       // P2 shot, vwc < 41
		CHECK(st.last_kind == IRL_CS_SHOT_P2);
		in.now_s += 60;
		CHECK(irl_cs_step(cfg, st, in) == 0);                        // soak time
		CHECK(irl_cs_manual_shot(cfg, st, in, &why) == 30 && why == IRL_CS_ACT_OK);
		CHECK(st.shots == 2 && st.last_kind == IRL_CS_SHOT_MANUAL);
		CHECK(st.next_shot_time == in.now_s + 30 + 600);
		in.now_s += 629; CHECK(irl_cs_step(cfg, st, in) == 0);       // pause restarted
		in.now_s += 1;   CHECK(irl_cs_step(cfg, st, in) == 30);
		CHECK(irl_cs_manual_shot(cfg, st, in, &why) == 0 && why == IRL_CS_ACT_LIMIT);
		cfg.max_shots = 0;
		in.zone_busy = true;
		CHECK(irl_cs_manual_shot(cfg, st, in, &why) == 0 && why == IRL_CS_ACT_BUSY);
		in.zone_busy = false; in.vwc_ok = false;
		CHECK(irl_cs_manual_shot(cfg, st, in, &why) == 0 && why == IRL_CS_ACT_NO_READING);
		in.vwc_ok = true; cfg.shot_s = 0;
		CHECK(irl_cs_manual_shot(cfg, st, in, &why) == 0 && why == IRL_CS_ACT_NO_SHOT);
		cfg.shot_s = 30;
		// high EC enlarges the manual shot like an automatic one
		cfg.ec_max = 3; in.ec = 3.5f; in.ec_ok = true;
		CHECK(irl_cs_manual_shot(cfg, st, in, &why) == 45);
		// outside the window a manual shot still works
		in.minute = 20 * 60; in.now_s = 400u * 86400 + 20 * 3600; cfg.ec_max = 0;
		CHECK(irl_cs_manual_shot(cfg, st, in, &why) == 30 && why == IRL_CS_ACT_OK);
	}

	// pause: no shots until the time is reached, then the automatic goes on
	{
		IrlCsCfg cfg = sim.cfg;
		IrlCsState st; memset(&st, 0, sizeof(st));
		IrlCsInput in; memset(&in, 0, sizeof(in));
		uint8_t why = 0;
		in.day = 500; in.now_s = 500u * 86400 + 12 * 3600; in.minute = 12 * 60; in.vwc = 38; in.vwc_ok = true;
		irl_cs_pause(st, in.now_s + 1800);
		CHECK(irl_cs_step(cfg, st, in) == 0);
		CHECK(st.phase == IRL_CS_MAINTENANCE);                       // phase still follows the clock
		CHECK(irl_cs_manual_shot(cfg, st, in, &why) == 0 && why == IRL_CS_ACT_PAUSED);
		CHECK(irl_cs_fill_start(cfg, st, in) == IRL_CS_ACT_PAUSED);
		in.now_s += 1799; in.minute += 29; CHECK(irl_cs_step(cfg, st, in) == 0);
		in.now_s += 1;    in.minute += 1;  CHECK(irl_cs_step(cfg, st, in) == 30);
		CHECK(st.pause_until == 0);
		// resume by hand
		irl_cs_pause(st, in.now_s + 7200);
		irl_cs_pause(st, 0);
		in.now_s += 700; CHECK(irl_cs_step(cfg, st, in) == 30);
	}

	// fill to target: also outside the window, in the distance of the pause, bounded
	{
		IrlCsCfg cfg = sim.cfg; cfg.fill_max = 3;
		IrlCsState st; memset(&st, 0, sizeof(st));
		IrlCsInput in; memset(&in, 0, sizeof(in));
		in.day = 600; in.now_s = 600u * 86400 + 18 * 3600; in.minute = 18 * 60; in.vwc = 30; in.vwc_ok = true;
		CHECK(irl_cs_step(cfg, st, in) == 0);                        // dryback: nothing on its own
		in.zone_busy = true;                                         // zone runs or is blocked
		CHECK(irl_cs_fill_start(cfg, st, in) == IRL_CS_ACT_BUSY);
		CHECK(st.fill_left == 0);
		in.zone_busy = false;
		CHECK(irl_cs_fill_start(cfg, st, in) == IRL_CS_ACT_OK);
		CHECK(st.fill_left == 3);
		CHECK(irl_cs_step(cfg, st, in) == 30 && st.last_kind == IRL_CS_SHOT_FILL);
		in.now_s += 300; CHECK(irl_cs_step(cfg, st, in) == 0);       // soak time
		in.now_s += 330; CHECK(irl_cs_step(cfg, st, in) == 30);
		in.now_s += 630; CHECK(irl_cs_step(cfg, st, in) == 30);
		CHECK(st.fill_left == 0 && st.shots == 3);
		in.now_s += 630; CHECK(irl_cs_step(cfg, st, in) == 0);       // limit of the run reached
		// ends at the target
		CHECK(irl_cs_fill_start(cfg, st, in) == IRL_CS_ACT_OK);
		in.vwc = 45.5f; in.now_s += 630;
		CHECK(irl_cs_step(cfg, st, in) == 0);
		CHECK(st.fill_left == 0);
		CHECK(irl_cs_fill_start(cfg, st, in) == IRL_CS_ACT_AT_TARGET);
		// a pause ends a running fill
		in.vwc = 30;
		CHECK(irl_cs_fill_start(cfg, st, in) == IRL_CS_ACT_OK);
		irl_cs_pause(st, in.now_s + 600);
		CHECK(st.fill_left == 0);
		irl_cs_pause(st, 0);
		// and it respects the shots of the day
		cfg.max_shots = 3;
		CHECK(irl_cs_fill_start(cfg, st, in) == IRL_CS_ACT_LIMIT);
		// a fill does not survive the day change
		cfg.max_shots = 0;
		CHECK(irl_cs_fill_start(cfg, st, in) == IRL_CS_ACT_OK);
		in.day = 601; in.now_s = 601u * 86400 + 60; in.minute = 1;
		CHECK(irl_cs_step(cfg, st, in) == 0);
		CHECK(st.fill_left == 0);
	}
}

int main() {
	test_et0();
	test_water_balance();
	test_leak_idle();
	test_leak_deviation();
	test_crop_steering();
	test_crop_steering_main();
	printf("%d checks, %d failed\n", g_run, g_fail);
	return g_fail ? 1 : 0;
}
