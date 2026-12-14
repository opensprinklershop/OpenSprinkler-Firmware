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

#endif // _SUBSTRATE_MODEL_H
