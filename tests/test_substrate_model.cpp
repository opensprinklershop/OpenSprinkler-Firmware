/* Host tests for substrate_model.h (no controller needed).
 *
 * Build and run:
 *   g++ -std=gnu++14 -Wall -I. -o tests/test_substrate_model tests/test_substrate_model.cpp -lm
 *   ./tests/test_substrate_model
 * or: make test
 */
#include <stdio.h>
#include <math.h>
#include "../substrate_model.h"

static int g_fail = 0, g_run = 0;

#define CHECK(cond) do { g_run++; if (!(cond)) { g_fail++; \
	printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_NEAR(a, b, tol) do { g_run++; double _a = (a), _b = (b); \
	if (fabs(_a - _b) > (tol)) { g_fail++; \
	printf("FAIL %s:%d: %s = %.4f, expected %.4f +- %.4f\n", __FILE__, __LINE__, #a, _a, _b, (double)(tol)); } } while (0)

int main() {
	// water permittivity (Malmberg & Maryott): 80.1 at 20 deg C, 87.7 at 0 deg C
	CHECK_NEAR(substrate_water_permittivity(20.0f), 80.10, 0.05);
	CHECK_NEAR(substrate_water_permittivity(0.0f), 87.74, 0.01);
	CHECK(substrate_water_permittivity(30.0f) < substrate_water_permittivity(10.0f));

	// Topp = SMT100 factory value: bench reading e = 6.24 -> 10.9 %
	CHECK_NEAR(substrate_vwc(6.24f, NAN, SUBSTRATE_MINERAL), 10.9, 0.1);
	CHECK_NEAR(substrate_topp_vwc(80.0f), 96.46, 0.05);
	CHECK(substrate_vwc(1.0f, NAN, SUBSTRATE_MINERAL) == 0.0f); // never negative

	// raw SMT100 register value (e * 100) is normalised
	CHECK_NEAR(substrate_normalize_permittivity(624.0f), 6.24, 1e-4);
	CHECK_NEAR(substrate_normalize_permittivity(6.24f), 6.24, 1e-4);
	CHECK_NEAR(substrate_normalize_permittivity(0.0f), 1.0, 1e-6);

	// CRIM: dry medium reads 0 %, pure water reaches the porosity bound
	for (uint8_t s = 1; s < SUBSTRATE_COUNT; s++) {
		const SubstrateParams &p = SUBSTRATE_PRESETS[s];
		float ed = substrate_dry_permittivity(p.phi, p.es);
		CHECK(ed > 1.0f && ed < 4.0f);
		CHECK_NEAR(substrate_vwc(ed, 20.0f, s), 0.0, 0.01);
		CHECK_NEAR(substrate_vwc(80.1f, 20.0f, s), p.phi * 100.0, 0.01);
		// monotonic
		CHECK(substrate_vwc(20.0f, 20.0f, s) > substrate_vwc(10.0f, 20.0f, s));
	}

	// CRIM by hand for coir at e = 35, 20 deg C:
	// sqrt(e_dry) = 0.06 * sqrt(2.5) + 0.94 = 1.03487; (5.9161 - 1.03487) / (8.9499 - 1) = 0.6140
	CHECK_NEAR(substrate_vwc(35.0f, 20.0f, SUBSTRATE_COIR), 61.40, 0.05);
	// Topp reads the same coir as about 48 % (under-reading in the wet range)
	CHECK_NEAR(substrate_vwc(35.0f, 20.0f, SUBSTRATE_MINERAL), 47.9, 0.3);

	// warmer water has a lower permittivity -> same reading means more water
	CHECK(substrate_vwc(30.0f, 30.0f, SUBSTRATE_ROCKWOOL) > substrate_vwc(30.0f, 10.0f, SUBSTRATE_ROCKWOOL));

	// custom medium
	CHECK_NEAR(substrate_vwc(1.5f, 20.0f, SUBSTRATE_CUSTOM, 1.5f, 0.9f), 0.0, 0.01);
	CHECK_NEAR(substrate_vwc(80.1f, 20.0f, SUBSTRATE_CUSTOM, 1.5f, 0.6f), 60.0, 0.01);
	CHECK(substrate_vwc(20.0f, 20.0f, SUBSTRATE_CUSTOM, 0.0f, 0.0f) > 0.0f); // defaults

	// unknown id falls back to coir
	CHECK_NEAR(substrate_vwc(35.0f, 20.0f, 200), substrate_vwc(35.0f, 20.0f, SUBSTRATE_COIR), 1e-4);

	// ---- power law model -------------------------------------------------
	// alpha = 0.5 without points is CRIM: bit-identical to substrate_vwc()
	{
		const float es[] = {1.0f, 1.3f, 2.0f, 3.7f, 6.24f, 12.5f, 20.0f, 35.0f, 51.3f, 80.1f, 88.0f};
		const float ts[] = {NAN, 0.0f, 7.5f, 20.0f, 31.0f, 60.0f};
		for (uint8_t sub = 0; sub < SUBSTRATE_COUNT; sub++) {
			SubstrateModel m = substrate_model_setup(sub, 0.0f, 0.0f, 0.5f, true, NULL, 0);
			CHECK(m.n_used == 0 && !m.alpha_fitted && m.alpha == 0.5f);
			for (float e : es) for (float t : ts)
				CHECK(substrate_model_vwc(m, e, t) == substrate_vwc(e, t, sub));
		}
		SubstrateModel c = substrate_model_setup(SUBSTRATE_CUSTOM, 1.5f, 0.6f, 0.5f, true, NULL, 0);
		for (float e : es) CHECK(substrate_model_vwc(c, e, 25.0f) == substrate_vwc(e, 25.0f, SUBSTRATE_CUSTOM, 1.5f, 0.6f));
		// an exponent that is not allowed falls back to CRIM
		SubstrateModel z = substrate_model_setup(SUBSTRATE_COIR, 0.0f, 0.0f, 0.0f, true, NULL, 0);
		CHECK(z.alpha == 0.5f);
		z = substrate_model_setup(SUBSTRATE_COIR, 0.0f, 0.0f, 1.5f, true, NULL, 0);
		CHECK(z.alpha == 0.5f);
	}
	CHECK(substrate_alpha_ok(0.5f) && substrate_alpha_ok(1.0f) && substrate_alpha_ok(-1.0f) && substrate_alpha_ok(0.05f));
	CHECK(!substrate_alpha_ok(0.0f) && !substrate_alpha_ok(0.04f) && !substrate_alpha_ok(1.01f) && !substrate_alpha_ok(NAN));

	// other exponents: dry medium 0 %, water = pore volume, monotonic; inversion matches the forward formula
	{
		const float alphas[] = {1.0f / 3.0f, 0.2f, 0.65f, 1.0f, -0.5f, -1.0f};
		for (float a : alphas) {
			SubstrateModel m = substrate_model_setup(SUBSTRATE_COIR, 0.0f, 0.0f, a, false, NULL, 0);
			CHECK_NEAR(substrate_model_vwc(m, m.e_dry, NAN), 0.0, 0.02);
			CHECK_NEAR(substrate_model_vwc(m, 80.1f, NAN), 94.0, 0.05);
			CHECK(substrate_model_vwc(m, 30.0f, NAN) > substrate_model_vwc(m, 15.0f, NAN));
			// forward: e^a = th*ew^a + (1-phi)*es^a + (phi-th)
			float th = 0.40f, phi = 0.94f, esol = 2.5f, ew = substrate_water_permittivity(20.0f);
			float ea = th * powf(ew, a) + (1.0f - phi) * powf(esol, a) + (phi - th);
			CHECK_NEAR(substrate_model_vwc(m, powf(ea, 1.0f / a), NAN), 40.0, 0.05);
		}
		// Looyenga by hand for rock wool at e = 30: e_dry^(1/3) = 0.05*5^(1/3)+0.95 = 1.03550
		// (3.10723 - 1.03550) / (4.31070 - 1) = 0.62577
		SubstrateModel l = substrate_model_setup(SUBSTRATE_ROCKWOOL, 0.0f, 0.0f, 1.0f / 3.0f, false, NULL, 0);
		CHECK_NEAR(substrate_model_vwc(l, 30.0f, NAN), 62.58, 0.05);
		// a lower exponent reads the same permittivity wetter in the mid range
		SubstrateModel h = substrate_model_setup(SUBSTRATE_ROCKWOOL, 0.0f, 0.0f, 0.5f, false, NULL, 0);
		CHECK(substrate_model_vwc(l, 30.0f, NAN) > substrate_model_vwc(h, 30.0f, NAN));
	}

	// temperature correction switched off: 20 deg C whatever the sensor says
	{
		SubstrateModel off = substrate_model_setup(SUBSTRATE_PEAT, 0.0f, 0.0f, 0.5f, false, NULL, 0);
		SubstrateModel on = substrate_model_setup(SUBSTRATE_PEAT, 0.0f, 0.0f, 0.5f, true, NULL, 0);
		CHECK(substrate_model_vwc(off, 30.0f, 5.0f) == substrate_model_vwc(off, 30.0f, 35.0f));
		CHECK(substrate_model_vwc(off, 30.0f, 5.0f) == substrate_model_vwc(on, 30.0f, 20.0f));
		CHECK(substrate_model_vwc(on, 30.0f, 35.0f) > substrate_model_vwc(on, 30.0f, 5.0f));
	}

	// one calibration point: the curve goes through it, alpha stays
	{
		SubstrateCalPoint p1[1] = {{22.0f, 44.0f, NAN}};
		SubstrateModel m = substrate_model_setup(SUBSTRATE_COIR, 0.0f, 0.0f, 0.5f, false, p1, 1);
		CHECK(m.n_used == 1 && !m.alpha_fitted && m.alpha == 0.5f);
		CHECK_NEAR(substrate_model_vwc(m, 22.0f, NAN), 44.0, 0.02);
		// without the point coir reads 22 as 46.0 %: the dry permittivity went up
		SubstrateModel m0 = substrate_model_setup(SUBSTRATE_COIR, 0.0f, 0.0f, 0.5f, false, NULL, 0);
		CHECK(m.e_dry > m0.e_dry);
		CHECK_NEAR(substrate_model_vwc(m0, 22.0f, NAN), 46.0, 0.1);
		// two points too close together: still only the intercept
		SubstrateCalPoint p2[2] = {{22.0f, 44.0f, NAN}, {23.0f, 46.0f, NAN}};
		m = substrate_model_setup(SUBSTRATE_COIR, 0.0f, 0.0f, 0.5f, false, p2, 2);
		CHECK(m.n_used == 2 && !m.alpha_fitted);
	}

	// points generated with a known model are found again (alpha and dry permittivity)
	{
		const float alphas[] = {0.33f, 0.5f, 0.7f};
		for (float a : alphas) {
			float ed = 1.8f, ew = substrate_water_permittivity(20.0f);
			SubstrateCalPoint pts[4];
			const float th[4] = {0.15f, 0.35f, 0.55f, 0.70f};
			for (int i = 0; i < 4; i++) {
				float ea = powf(ed, a) + th[i] * (powf(ew, a) - 1.0f);
				pts[i].e = powf(ea, 1.0f / a); pts[i].vwc = th[i] * 100.0f; pts[i].t = NAN;
			}
			SubstrateModel m = substrate_model_setup(SUBSTRATE_PEAT, 0.0f, 0.0f, 0.5f, false, pts, 4);
			CHECK(m.alpha_fitted && m.n_used == 4);
			CHECK_NEAR(m.alpha, a, 0.011);
			CHECK_NEAR(m.e_dry, ed, 0.05);
			for (int i = 0; i < 4; i++) CHECK_NEAR(substrate_model_vwc(m, pts[i].e, NAN), pts[i].vwc, 0.3);
		}
		// points taken at 10 deg C with the correction on are found as well
		float a = 0.5f, ed = 2.2f, ew = substrate_water_permittivity(10.0f);
		SubstrateCalPoint pt[2];
		const float th[2] = {0.20f, 0.60f};
		for (int i = 0; i < 2; i++) {
			float ea = powf(ed, a) + th[i] * (powf(ew, a) - 1.0f);
			pt[i].e = powf(ea, 1.0f / a); pt[i].vwc = th[i] * 100.0f; pt[i].t = 10.0f;
		}
		SubstrateModel m = substrate_model_setup(SUBSTRATE_PEAT, 0.0f, 0.0f, 0.5f, true, pt, 2);
		CHECK_NEAR(m.alpha, 0.5, 0.011);
		CHECK_NEAR(substrate_model_vwc(m, pt[1].e, 10.0f), 60.0, 0.3);
	}

	// mineral soil with points leaves Topp; a point above the pore volume moves the bound
	{
		SubstrateCalPoint p[1] = {{20.0f, 38.0f, NAN}};
		SubstrateModel m = substrate_model_setup(SUBSTRATE_MINERAL, 0.0f, 0.0f, 0.5f, false, p, 1);
		CHECK(!m.topp);
		CHECK_NEAR(substrate_model_vwc(m, 20.0f, NAN), 38.0, 0.02);
		SubstrateCalPoint q[1] = {{30.0f, 55.0f, NAN}};
		m = substrate_model_setup(SUBSTRATE_SAND, 0.0f, 0.0f, 0.5f, false, q, 1);
		CHECK_NEAR(m.phi, 0.55, 1e-4);
		// a point that would need a medium drier than air is held at e_dry = 1
		SubstrateCalPoint r[1] = {{2.0f, 60.0f, NAN}};
		m = substrate_model_setup(SUBSTRATE_COIR, 0.0f, 0.0f, 0.5f, false, r, 1);
		CHECK_NEAR(m.e_dry, 1.0, 1e-4);
	}

	// calibration points as text
	{
		SubstrateCalPoint p[SUBSTRATE_CAL_MAX];
		CHECK(substrate_cal_parse(NULL, p, SUBSTRATE_CAL_MAX) == 0);
		CHECK(substrate_cal_parse("", p, SUBSTRATE_CAL_MAX) == 0);
		CHECK(substrate_cal_parse("22.5:48;35:61.4:21.5", p, SUBSTRATE_CAL_MAX) == 2);
		CHECK_NEAR(p[0].e, 22.5, 1e-4); CHECK_NEAR(p[0].vwc, 48.0, 1e-4); CHECK(isnan(p[0].t));
		CHECK_NEAR(p[1].e, 35.0, 1e-4); CHECK_NEAR(p[1].vwc, 61.4, 1e-4); CHECK_NEAR(p[1].t, 21.5, 1e-4);
		// register value (e * 100) is normalised, bad points are skipped
		CHECK(substrate_cal_parse("2250:48;abc;12:120;15:30;:5;9", p, SUBSTRATE_CAL_MAX) == 2);
		CHECK_NEAR(p[0].e, 22.5, 1e-4);
		CHECK_NEAR(p[1].e, 15.0, 1e-4);
		// never more than the array holds
		CHECK(substrate_cal_parse("5:10;6:12;7:14;8:16;9:18;10:20;11:22;12:24", p, SUBSTRATE_CAL_MAX) == SUBSTRATE_CAL_MAX);
	}

	printf("%d checks, %d failed\n", g_run, g_fail);
	return g_fail ? 1 : 0;
}
