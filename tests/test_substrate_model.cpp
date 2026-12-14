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

	printf("%d checks, %d failed\n", g_run, g_fail);
	return g_fail ? 1 : 0;
}
