/* OpenSprinkler Unified Firmware
 * Copyright (C) 2026 by OpenSprinklerShop
 * Stefan Schmaltz (info@opensprinklershop.de)
 *
 * Substrate model: volumetric water content (VWC) of a growing medium from
 * the relative permittivity measured by a TDR/FDR probe (e.g. Truebner
 * SMT100, permittivity mode).
 *
 * The factory VWC of the SMT100 uses the Topp equation, which is fitted to
 * mineral soils. Organic and inorganic substrates (peat, coir, rock wool,
 * perlite, ...) have a much lower dry permittivity and a much higher pore
 * volume, so Topp under-reads them strongly in the wet range.
 *
 * For substrates the three phase CRIM mixing model is used:
 *
 *   sqrt(e) = theta * sqrt(e_w) + (1 - phi) * sqrt(e_s) + (phi - theta) * sqrt(e_a)
 *
 *   => theta = (sqrt(e) - sqrt(e_dry)) / (sqrt(e_w(T)) - 1)
 *      sqrt(e_dry) = (1 - phi) * sqrt(e_s) + phi        (e_a = 1)
 *
 * The slope depends on water only (with its temperature dependence), the
 * medium enters through its dry permittivity e_dry and its porosity phi,
 * which is also the upper bound of theta. The presets below are typical
 * values; a custom medium is calibrated by measuring the permittivity of
 * the dry substrate once.
 *
 * CRIM is the case alpha = 1/2 of the power law mixing model (Lichtenecker /
 * Birchak; Kaatze & Huebner, Electromagnetic Moisture Measurement, 2016,
 * eq. 176/177):
 *
 *   e^alpha = theta * e_w^alpha + (1 - phi) * e_s^alpha + (phi - theta) * e_a^alpha
 *
 *   => theta = (e^alpha - e_dry^alpha) / (e_w^alpha - 1)
 *
 * with -1 <= alpha <= 1, alpha != 0 (alpha = 1/3: Looyenga). No fixed model
 * fits every medium, so SubstrateModel takes alpha as a parameter and can be
 * calibrated with measured points (permittivity reading against the water
 * content found by weighing): one point fixes the dry permittivity, two or
 * more points with enough spread fix alpha as well.
 *
 * Temperature: e_w(T) below holds for free water. Water bound to the medium
 * (much of it in peat and coir) behaves differently, so the correction can be
 * switched off (e_w at 20 deg C). The probe itself does not compensate.
 *
 * Not modelled: the conductivity of the pore water raises the apparent
 * permittivity (same reference, eq. 155). Calibrate with the nutrient
 * solution that is used.
 *
 * Platform independent (no Arduino headers), covered by tests/test_substrate_model.cpp.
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

#ifndef _SUBSTRATE_MODEL_H
#define _SUBSTRATE_MODEL_H

#include <math.h>
#include <stdint.h>

/** Substrate presets (persisted as "sub" of the substrate sensor, keep the numbers stable). */
enum SubstrateId : uint8_t {
	SUBSTRATE_MINERAL     = 0,  // mineral soil, Topp equation (= SMT100 factory calibration)
	SUBSTRATE_PEAT        = 1,  // Torf
	SUBSTRATE_COIR        = 2,  // Kokos
	SUBSTRATE_BARK        = 3,  // Rinde / Pinienrinde
	SUBSTRATE_PERLITE     = 4,  // Perlite
	SUBSTRATE_ROCKWOOL    = 5,  // Steinwolle
	SUBSTRATE_LIVING_SOIL = 6,  // Living Soil (organic soil mix with compost and mineral parts)
	SUBSTRATE_GROW_SOIL   = 7,  // Grow-Erde (peat based, with perlite)
	SUBSTRATE_POTTING     = 8,  // Blumenerde
	SUBSTRATE_SAND        = 9,  // Sand (quartz)
	SUBSTRATE_PUMICE      = 10, // Bims
	SUBSTRATE_EXP_CLAY    = 11, // Blähton
	SUBSTRATE_COUNT       = 12,
	SUBSTRATE_CUSTOM      = 255 // dry permittivity and porosity given by the user
};

struct SubstrateParams {
	float phi;  // water accessible porosity, fraction (upper bound of theta)
	float es;   // relative permittivity of the solid phase
};

/** Typical values. phi: pore volume that can hold water; es: solid phase
 *  (organic matter ~2.5-3, quartz ~4.7, silicate glass / mineral wool ~5). */
static const SubstrateParams SUBSTRATE_PRESETS[SUBSTRATE_COUNT] = {
	{0.50f, 4.7f},  // mineral (only used for the upper bound, the value comes from Topp)
	{0.92f, 2.5f},  // peat
	{0.94f, 2.5f},  // coir
	{0.80f, 2.5f},  // bark
	{0.65f, 3.5f},  // perlite (inner closed pores do not take up water)
	{0.95f, 5.0f},  // rock wool
	{0.65f, 3.5f},  // living soil
	{0.85f, 3.0f},  // grow soil
	{0.80f, 3.0f},  // potting soil
	{0.38f, 4.7f},  // sand
	{0.70f, 5.0f},  // pumice
	{0.50f, 5.0f},  // expanded clay (water accessible part)
};

/** Relative permittivity of free water at temperature t [deg C]
 *  (Malmberg & Maryott 1956, valid 0..100 deg C). */
static inline float substrate_water_permittivity(float t_c) {
	if (t_c < 0.0f) t_c = 0.0f;
	if (t_c > 60.0f) t_c = 60.0f;
	return 87.740f - 0.40008f * t_c + 9.398e-4f * t_c * t_c - 1.410e-6f * t_c * t_c * t_c;
}

/** Permittivity of the dry medium from porosity and solid permittivity (CRIM, e_air = 1). */
static inline float substrate_dry_permittivity(float phi, float es) {
	float s = (1.0f - phi) * sqrtf(es) + phi;
	return s * s;
}

/** Topp et al. (1980), VWC in percent. */
static inline float substrate_topp_vwc(float e) {
	float th = -5.3e-2f + 2.92e-2f * e - 5.5e-4f * e * e + 4.3e-6f * e * e * e;
	return th * 100.0f;
}

/** Normalise a permittivity reading: some SMT100 interfaces deliver the
 *  register value (permittivity * 100). Water has e < 90, so anything at or
 *  above 100 is the raw register value. */
static inline float substrate_normalize_permittivity(float e) {
	if (e >= 100.0f) e /= 100.0f;
	if (e < 1.0f) e = 1.0f;
	return e;
}

/**
 * VWC in percent (0..100 * phi) of a medium.
 * @param e      relative permittivity (already normalised)
 * @param t_c    substrate temperature [deg C], NAN = 20 deg C
 * @param sub    SubstrateId
 * @param e_dry  dry permittivity for SUBSTRATE_CUSTOM (<= 1: 1.1)
 * @param phi_c  porosity for SUBSTRATE_CUSTOM, fraction (<= 0: 0.9)
 */
static inline float substrate_vwc(float e, float t_c, uint8_t sub, float e_dry = 0.0f, float phi_c = 0.0f) {
	if (e < 1.0f) e = 1.0f;
	float phi;
	float ed;
	if (sub == SUBSTRATE_MINERAL) {
		float v = substrate_topp_vwc(e);
		if (v < 0.0f) v = 0.0f;
		if (v > 100.0f) v = 100.0f;
		return v;
	} else if (sub == SUBSTRATE_CUSTOM) {
		phi = (phi_c > 0.0f && phi_c <= 1.0f) ? phi_c : 0.9f;
		ed = e_dry > 1.0f ? e_dry : 1.1f;
	} else {
		if (sub >= SUBSTRATE_COUNT) sub = SUBSTRATE_COIR;
		phi = SUBSTRATE_PRESETS[sub].phi;
		ed = substrate_dry_permittivity(phi, SUBSTRATE_PRESETS[sub].es);
	}
	if (isnan(t_c)) t_c = 20.0f;
	float ew = substrate_water_permittivity(t_c);
	float th = (sqrtf(e) - sqrtf(ed)) / (sqrtf(ew) - 1.0f);
	if (th < 0.0f) th = 0.0f;
	if (th > phi) th = phi;
	return th * 100.0f;
}

// ---------------------------------------------------------------------------
// Power law model with adjustable exponent and calibration points
// ---------------------------------------------------------------------------

#include <stdlib.h>

#define SUBSTRATE_ALPHA_DEFAULT 0.5f   // CRIM
#define SUBSTRATE_ALPHA_FIT_MIN 0.20f  // range searched when alpha is fitted
#define SUBSTRATE_ALPHA_FIT_MAX 1.00f
#define SUBSTRATE_CAL_MAX 6            // calibration points per sensor
#define SUBSTRATE_CAL_MIN_SPAN 5.0f    // % VWC between driest and wettest point to fit alpha
#define SUBSTRATE_T_REF 20.0f

/** A measured point: reading of the probe and the water content found by weighing. */
struct SubstrateCalPoint {
	float e;    // relative permittivity (normalised)
	float vwc;  // volumetric water content in percent
	float t;    // temperature of the medium [deg C], NAN = not known
};

/** Exponent of the mixing model: -1..1 without the surroundings of 0. */
static inline bool substrate_alpha_ok(float a) {
	float m = fabsf(a);
	return m >= 0.05f && m <= 1.0f;
}

/** x^alpha. alpha = 1/2 takes sqrtf(), which keeps CRIM bit-identical to substrate_vwc(). */
static inline float substrate_pow(float x, float a) {
	return a == 0.5f ? sqrtf(x) : powf(x, a);
}

/** Permittivity of the dry medium from porosity and solid permittivity for exponent a (e_air = 1). */
static inline float substrate_dry_permittivity_a(float phi, float es, float a) {
	if (a == 0.5f) return substrate_dry_permittivity(phi, es);
	float s = (1.0f - phi) * powf(es, a) + phi;
	return powf(s, 1.0f / a);
}

/** Parameters the conversion runs with (result of substrate_model_setup). */
struct SubstrateModel {
	bool    topp;     // mineral soil without calibration points: Topp equation
	bool    tc;       // use e_w(T) of the measured temperature, else e_w(20 deg C)
	float   alpha;    // exponent in use
	float   e_dry;    // dry permittivity in use
	float   phi;      // upper bound of theta, fraction
	uint8_t n_used;   // calibration points that went into e_dry / alpha
	bool    alpha_fitted;
};

static inline float substrate_model_ew(bool tc, float t_c) {
	if (!tc || isnan(t_c)) t_c = SUBSTRATE_T_REF;
	return substrate_water_permittivity(t_c);
}

/** Least squares for a given alpha: e_dry^alpha is the mean intercept. Returns the sum of squared errors [fraction^2]. */
static inline float substrate_fit_intercept(const SubstrateCalPoint *pts, uint8_t n, bool tc, float a, float *e_dry) {
	float sum = 0.0f;
	for (uint8_t i = 0; i < n; i++) {
		float w = substrate_pow(substrate_model_ew(tc, pts[i].t), a);
		sum += substrate_pow(pts[i].e, a) - pts[i].vwc / 100.0f * (w - 1.0f);
	}
	float d = sum / n;       // e_dry^alpha
	// the dry medium is never below air (e = 1)
	if (a > 0.0f ? d < 1.0f : d > 1.0f) d = 1.0f;
	float ed = a == 0.5f ? d * d : powf(d, 1.0f / a);
	float da = substrate_pow(ed, a);
	float sse = 0.0f;
	for (uint8_t i = 0; i < n; i++) {
		float w = substrate_pow(substrate_model_ew(tc, pts[i].t), a);
		float err = (substrate_pow(pts[i].e, a) - da) / (w - 1.0f) - pts[i].vwc / 100.0f;
		sse += err * err;
	}
	*e_dry = ed;
	return sse;
}

/**
 * Builds the model for a sensor.
 * @param sub     SubstrateId
 * @param e_dry_c dry permittivity for SUBSTRATE_CUSTOM (<= 1: 1.1)
 * @param phi_c   porosity for SUBSTRATE_CUSTOM, fraction (<= 0: 0.9)
 * @param alpha   exponent (not valid: 0.5)
 * @param tc      temperature correction of the water permittivity
 * @param pts,n   calibration points (may be NULL / 0)
 */
static inline SubstrateModel substrate_model_setup(uint8_t sub, float e_dry_c, float phi_c, float alpha, bool tc,
		const SubstrateCalPoint *pts, uint8_t n) {
	SubstrateModel m;
	m.tc = tc;
	m.alpha = substrate_alpha_ok(alpha) ? alpha : SUBSTRATE_ALPHA_DEFAULT;
	m.n_used = 0;
	m.alpha_fitted = false;
	if (!pts) n = 0;
	if (n > SUBSTRATE_CAL_MAX) n = SUBSTRATE_CAL_MAX;
	m.topp = sub == SUBSTRATE_MINERAL && n == 0;

	if (sub == SUBSTRATE_CUSTOM) {
		m.phi = (phi_c > 0.0f && phi_c <= 1.0f) ? phi_c : 0.9f;
		m.e_dry = e_dry_c > 1.0f ? e_dry_c : 1.1f;
	} else {
		if (sub >= SUBSTRATE_COUNT) sub = SUBSTRATE_COIR;
		m.phi = SUBSTRATE_PRESETS[sub].phi;
		m.e_dry = substrate_dry_permittivity_a(m.phi, SUBSTRATE_PRESETS[sub].es, m.alpha);
	}
	if (n == 0) return m;

	float lo = pts[0].vwc, hi = pts[0].vwc;
	for (uint8_t i = 1; i < n; i++) {
		if (pts[i].vwc < lo) lo = pts[i].vwc;
		if (pts[i].vwc > hi) hi = pts[i].vwc;
	}
	if (n >= 2 && hi - lo >= SUBSTRATE_CAL_MIN_SPAN) {
		// alpha: search the range, the intercept follows in closed form
		float best = -1.0f, best_a = m.alpha, best_ed = m.e_dry;
		for (int k = 0; k <= 80; k++) {
			float a = SUBSTRATE_ALPHA_FIT_MIN + 0.01f * k;
			if (k == 30) a = 0.5f; // exact CRIM is one of the candidates
			float ed;
			float sse = substrate_fit_intercept(pts, n, tc, a, &ed);
			if (best < 0.0f || sse < best) { best = sse; best_a = a; best_ed = ed; }
		}
		m.alpha = best_a;
		m.e_dry = best_ed;
		m.alpha_fitted = true;
	} else {
		substrate_fit_intercept(pts, n, tc, m.alpha, &m.e_dry);
	}
	m.n_used = n;
	// a measured water content above the preset pore volume moves the bound
	if (hi / 100.0f > m.phi) m.phi = hi / 100.0f > 1.0f ? 1.0f : hi / 100.0f;
	return m;
}

/** VWC in percent for a normalised permittivity and a temperature (NAN = 20 deg C). */
static inline float substrate_model_vwc(const SubstrateModel &m, float e, float t_c) {
	if (e < 1.0f) e = 1.0f;
	if (m.topp) {
		float v = substrate_topp_vwc(e);
		if (v < 0.0f) v = 0.0f;
		if (v > 100.0f) v = 100.0f;
		return v;
	}
	float ew = substrate_model_ew(m.tc, t_c);
	float th = (substrate_pow(e, m.alpha) - substrate_pow(m.e_dry, m.alpha)) / (substrate_pow(ew, m.alpha) - 1.0f);
	if (th < 0.0f) th = 0.0f;
	if (th > m.phi) th = m.phi;
	return th * 100.0f;
}

/**
 * Reads calibration points from text: "e:vwc[:t];e:vwc[:t];...".
 * Points that are not plausible are skipped. Returns the number of points.
 */
static inline uint8_t substrate_cal_parse(const char *txt, SubstrateCalPoint *pts, uint8_t max) {
	uint8_t n = 0;
	if (!txt) return 0;
	const char *p = txt;
	while (*p && n < max) {
		char *end;
		float e = strtof(p, &end);
		bool ok = end != p && *end == ':';
		float v = 0.0f, t = NAN;
		if (ok) {
			p = end + 1;
			v = strtof(p, &end);
			ok = end != p;
		}
		if (ok && *end == ':') {
			p = end + 1;
			float tt = strtof(p, &end);
			if (end != p && tt > -40.0f && tt < 80.0f) t = tt;
		}
		if (ok) {
			e = substrate_normalize_permittivity(e);
			if (e <= 90.0f && v >= 0.0f && v <= 100.0f) {
				pts[n].e = e; pts[n].vwc = v; pts[n].t = t;
				n++;
			}
		}
		while (*end && *end != ';') end++;
		p = *end ? end + 1 : end;
	}
	return n;
}

#endif // _SUBSTRATE_MODEL_H
