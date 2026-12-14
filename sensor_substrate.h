/* OpenSprinkler Unified Firmware
 * Copyright (C) 2026 by OpenSprinklerShop
 * Stefan Schmaltz (info@opensprinklershop.de)
 *
 * Substrate moisture sensor (SENSOR_SUBSTRATE_VWC = 70): computes the volumetric
 * water content of a growing medium (peat, coir, rock wool, ...) from a
 * permittivity sensor, e.g. a Truebner SMT100 in permittivity mode. The model
 * is in substrate_model.h.
 *
 * Configuration (sensors.json / /sc):
 *   psn   number of the permittivity sensor (required)
 *   tsn   number of a temperature sensor in the medium, 0 = 20 deg C
 *   sub   SubstrateId (0 = mineral soil / Topp, 255 = custom)
 *   edry  custom: permittivity of the dry medium
 *   por   custom: porosity in percent (upper bound of the VWC)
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

#ifndef _SENSOR_SUBSTRATE_H
#define _SENSOR_SUBSTRATE_H

#include "sensors.h"
#include "SensorBase.hpp"

class SubstrateSensor : public SensorBase {
public:
	uint16_t psn = 0;     // permittivity sensor nr
	uint16_t tsn = 0;     // temperature sensor nr, 0 = none
	uint8_t  sub = 2;     // SubstrateId, default coir
	float    edry = 1.1f; // custom: dry permittivity
	float    por = 90.0f; // custom: porosity [%]

	explicit SubstrateSensor(uint type) : SensorBase(type) {}
	virtual ~SubstrateSensor() {}

	virtual int read(unsigned long time) override;
	virtual unsigned char getUnitId() const override { return UNIT_PERCENT; }
	virtual void fromJson(ArduinoJson::JsonVariantConst obj) override;
	virtual void toJson(ArduinoJson::JsonObject obj) const override;
};

#endif // _SENSOR_SUBSTRATE_H
