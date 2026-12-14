/* OpenSprinkler Unified Firmware
 * Copyright (C) 2026 by OpenSprinklerShop
 * Stefan Schmaltz (info@opensprinklershop.de)
 *
 * Irrigation extensions: water balance per zone, leak detection and crop
 * steering. This is the glue between the controller (stations, sensors,
 * flow meter, notifications, files) and the platform independent logic in
 * irrigation_logic.cpp.
 *
 * Everything is off until it is configured: without the configuration file
 * (IRRIG_CONFIG_FILENAME) the controller behaves exactly as before.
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

#ifndef _IRRIGATION_EXT_H
#define _IRRIGATION_EXT_H

#include "defines.h"

#if defined(OS_ENABLE_IRRIGATION_EXT)

#include "types.h"
#include "ArduinoJson.hpp"

/** q->pid of runs started by the crop steering (shared with the monitors). */
#define IRRIG_PID_SENSOR_RUN 253

/** Leak actions (bit mask, option "act"). */
#define IRRIG_LEAK_ACT_CLOSE_ZONE 0x01  // close the running zone(s) on a flow deviation
#define IRRIG_LEAK_ACT_STOP_ALL   0x02  // stop everything (master valves close with the zones)
#define IRRIG_LEAK_ACT_LOCKOUT    0x04  // start no program until the alarm is cleared

/** bval of NOTIFY_FLOW_ALERT / NOTIFY_PIPE_BURST raised by the leak detection. */
#define IRRIG_NOTIF_LEAK_IDLE 1  // NOTIFY_PIPE_BURST: fval = flow (volume/min)
#define IRRIG_NOTIF_FLOW_HIGH 2  // NOTIFY_FLOW_ALERT: fval = flow (volume/min)
#define IRRIG_NOTIF_FLOW_LOW  3  // NOTIFY_FLOW_ALERT: fval = flow (volume/min)

/** Load configuration and state. Call once after the options are loaded. */
void irrig_ext_init();

/** Call once per second from the main loop with the local time. */
void irrig_ext_second(time_os_t curr_time);

/** Call when a (non-master) station run ended. volume is the metered volume
 *  of the run in flow units, 0 when unknown. */
void irrig_ext_station_off(unsigned char sid, uint32_t duration, float volume);

/** Run time in seconds for a scheduled program run of a zone managed by the
 *  water balance (0 = skip the run), or -1 when the zone is not managed. */
long irrig_wb_program_runtime(unsigned char sid, uint32_t programmed_s);

/** True when the idle flow threshold is configured; the legacy one-shot
 *  "pipe burst" check (any pulse 10 s after the last valve closed) is then
 *  replaced by the threshold check. */
bool irrig_leak_idle_enabled();

/** True while a leak alarm with the lockout action is pending. */
bool irrig_leak_lockout();

/** True when the last run of this station ended with a flow alarm, so the
 *  measured flow must not be learned as the normal flow. */
bool irrig_leak_skip_learning(unsigned char sid);

/** Matter presentation options (read by opensprinkler_matter.cpp at start). */
struct IrrigMatterOpts {
	uint8_t stn;   // 0 = stations as Water Valve (default), 1 = as On/Off Plug-in Unit
	uint8_t flow;  // 1 = add a Flow Sensor endpoint
	uint8_t irr;   // 1 = add an Irrigation System (Matter 1.5) endpoint
};
const IrrigMatterOpts &irrig_matter_opts();

// ---- API helpers (opensprinkler_server.cpp) ----
// section: "wb" (water balance), "lk" (leak), "cs" (crop steering), "mt" (Matter)

/** Replace one section of the configuration. Returns false on invalid data
 *  or when the file could not be written. */
bool irrig_ext_set(const char *section, ArduinoJson::JsonVariantConst value);

/** Configuration and current state of one section. */
void irrig_ext_get(const char *section, ArduinoJson::JsonObject out);

/** Water balance: feed today's ET0 / rain by hand (value < 0 = leave). */
void irrig_wb_feed(float et0_mm, float rain_mm);
/** Water balance: set the depletion of a zone in mm. */
bool irrig_wb_set_depletion(unsigned char sid, float depletion_mm);
/** Water balance: run the daily step now (test / catch up). */
void irrig_wb_step_now();
/** Leak: clear a pending alarm and the lockout. */
void irrig_leak_clear();

// Crop steering interventions. They return IRL_CS_ACT_* of irrigation_logic.h
// or one of the codes below; 0 = done.
#define IRRIG_CS_ACT_NO_ZONE    100  // station is not a crop steering zone
#define IRRIG_CS_ACT_OFF        101  // crop steering is switched off
#define IRRIG_CS_ACT_LOCKED     102  // leak lockout
#define IRRIG_CS_ACT_QUEUE_FULL 103  // no free slot in the run queue
/** Shot now: counts as a shot of the day and restarts the pause between shots. */
uint8_t irrig_cs_shot(unsigned char sid);
/** Pause the zone until the given minute of the day (today, or tomorrow when
 *  that time has passed); minute < 0 resumes. */
uint8_t irrig_cs_pause(unsigned char sid, long minute);
/** Start (on) or stop "fill to target". */
uint8_t irrig_cs_fill(unsigned char sid, bool on);
/** Course of the day of one zone: VWC samples, shot list, 7 day history.
 *  Returns false when the station is not a crop steering zone. */
bool irrig_cs_trace(unsigned char sid, ArduinoJson::JsonObject out);

#endif // OS_ENABLE_IRRIGATION_EXT
#endif // _IRRIGATION_EXT_H
