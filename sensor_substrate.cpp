/* OpenSprinkler Unified Firmware
 * Copyright (C) 2026 by OpenSprinklerShop
 * Stefan Schmaltz (info@opensprinklershop.de)
 *
 * Substrate moisture sensor, see sensor_substrate.h and substrate_model.h.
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

#include "sensor_substrate.h"
#include "substrate_model.h"
#include "OpenSprinkler.h"

extern OpenSprinkler os;

/** A source reading is used while it is valid and not older than this
 *  (three read intervals of the source, at least 15 minutes). */
static bool substrate_source_value(uint16_t nr, ulong now, float *out, unsigned char *unit) {
	if (!nr) return false;
	SensorBase *s = sensor_by_nr(nr);
	if (!s || !s->flags.enable || !s->flags.data_ok) return false;
	ulong max_age = (ulong)s->read_interval * 3;
	if (max_age < 900) max_age = 900;
	if (!s->last_read || (now > s->last_read && now - s->last_read > max_age)) return false;
	*out = (float)s->last_data;
	if (unit) *unit = getSensorUnitId(s);
	return true;
}

int SubstrateSensor::read(unsigned long time) {
	float e = 0.0f;
	if (psn == nr || !substrate_source_value(psn, time, &e, NULL)) {
		flags.data_ok = false;
		return HTTP_RQT_NOT_RECEIVED;
	}
	e = substrate_normalize_permittivity(e);

	float t = NAN;
	unsigned char tunit = UNIT_NONE;
	if (tsn && tsn != nr && substrate_source_value(tsn, time, &t, &tunit)) {
		if (tunit == UNIT_FAHRENHEIT) t = (t - 32.0f) * 5.0f / 9.0f;
		else if (tunit != UNIT_DEGREE) t = NAN; // not a temperature: use 20 deg C
	}

	last_native_data = (uint32_t)(e * 100.0f + 0.5f); // permittivity * 100
	last_data = substrate_model_vwc(model, e, t);
	flags.data_ok = true;
	return HTTP_RQT_SUCCESS;
}

void SubstrateSensor::fromJson(ArduinoJson::JsonVariantConst obj) {
	SensorBase::fromJson(obj);
	if (obj.containsKey(F("psn"))) psn = (uint16_t)obj[F("psn")].as<unsigned int>();
	if (obj.containsKey(F("tsn"))) tsn = (uint16_t)obj[F("tsn")].as<unsigned int>();
	if (obj.containsKey(F("sub"))) {
		unsigned int v = obj[F("sub")].as<unsigned int>();
		sub = (v < SUBSTRATE_COUNT || v == SUBSTRATE_CUSTOM) ? (uint8_t)v : (uint8_t)SUBSTRATE_COIR;
	}
	if (obj.containsKey(F("edry"))) {
		float v = obj[F("edry")].as<float>();
		edry = (v >= 1.0f && v <= 30.0f) ? v : 1.1f;
	}
	if (obj.containsKey(F("por"))) {
		float v = obj[F("por")].as<float>();
		por = (v > 0.0f && v <= 100.0f) ? v : 90.0f;
	}
	if (obj.containsKey(F("alpha"))) {
		float v = obj[F("alpha")].as<float>();
		alpha = substrate_alpha_ok(v) ? v : SUBSTRATE_ALPHA_DEFAULT;
	}
	if (obj.containsKey(F("tc"))) tc = obj[F("tc")].as<unsigned int>() ? 1 : 0;
	if (obj.containsKey(F("cal"))) n_cal = substrate_cal_parse(obj[F("cal")].as<const char *>(), cal, SUBSTRATE_CAL_MAX);
	rebuild();
}

void SubstrateSensor::rebuild() {
	model = substrate_model_setup(sub, edry, por / 100.0f, alpha, tc != 0, cal, n_cal);
}

void SubstrateSensor::toJson(ArduinoJson::JsonObject obj) const {
	SensorBase::toJson(obj);
	obj[F("psn")] = psn;
	obj[F("tsn")] = tsn;
	obj[F("sub")] = sub;
	obj[F("edry")] = edry;
	obj[F("por")] = por;
	obj[F("alpha")] = alpha;
	obj[F("tc")] = tc;
	char buf[SUBSTRATE_CAL_MAX * 24 + 1];
	size_t pos = 0;
	buf[0] = 0;
	for (uint8_t i = 0; i < n_cal && pos < sizeof(buf) - 24; i++) {
		if (isnan(cal[i].t))
			pos += snprintf(buf + pos, sizeof(buf) - pos, "%s%.2f:%.1f", i ? ";" : "", (double)cal[i].e, (double)cal[i].vwc);
		else
			pos += snprintf(buf + pos, sizeof(buf) - pos, "%s%.2f:%.1f:%.1f", i ? ";" : "", (double)cal[i].e, (double)cal[i].vwc, (double)cal[i].t);
	}
	obj[F("cal")] = String(buf);
	// what the conversion runs with (read only)
	obj[F("fa")] = model.alpha;
	obj[F("fed")] = model.e_dry;
	obj[F("fn")] = model.n_used;
}
