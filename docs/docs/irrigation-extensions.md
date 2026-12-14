# Water balance, leak detection, flow statistics and crop steering

Firmware 2.4.0(231) and later, **ESP32 (OpenSprinkler Pro) and OSPi/Linux**. Not available on the ESP8266 (OS 3.x), except for the water volume in the station log.

All functions are **off until they are configured**. An update keeps programs, options and logs; without configuration the controller behaves exactly as before. The configuration is stored in `irrig.json`, the water balance state in `irrigst.dat`.

!!! note "Versions"
    **Firmware:** 2.4.0(231) and later. This version is not released yet (as of December 2026); the released version is 2.4.0(230). **App:** the pages shown below come with the app version following 2.4.236. The menu entries only appear when the controller supports the functions. Tested on an ESP32-C5 (OpenSprinkler Pro); OSPi was only compiled.

## Using the app

Side menu → **Advanced**: *Water balance*, *Leak detection*, *Crop steering* and *Water use per station*. The screenshots show the German user interface.

| Page | View |
|---|---|
| Side menu with the new entries | ![Side menu](assets/screenshots/pro/de/irrigation-menu.png){ .mobile-screenshot } |
| **Water balance**: weather data of the day, depletion per zone with threshold and TAW, run time to refill, settings | ![Water balance](assets/screenshots/pro/de/irrigation-water-balance.png){ .mobile-screenshot } |
| Editing a water balance zone | ![Zone editor](assets/screenshots/pro/de/irrigation-water-balance-zone.png){ .mobile-screenshot } |
| **Leak detection**: current state, thresholds, delays, actions | ![Leak detection](assets/screenshots/pro/de/irrigation-leak.png){ .mobile-screenshot } |
| Alarm with **acknowledge** (example view) | ![Leak alarm](assets/screenshots/pro/de/irrigation-leak-alarm.png){ .mobile-screenshot } |
| **Crop steering**: zones with the window P1/P2/end, phase and shots of the day | ![Crop steering](assets/screenshots/pro/de/irrigation-crop-steering.png){ .mobile-screenshot } |
| Editing a crop steering zone | ![Crop steering zone](assets/screenshots/pro/de/irrigation-crop-steering-zone.png){ .mobile-screenshot } |
| **Water use per station**: runs, run time, volume and mean flow (example values) | ![Water use](assets/screenshots/pro/de/irrigation-water-use.png){ .mobile-screenshot } |
| Log: column *water volume* with the metered volume per run | ![Log](assets/screenshots/pro/de/irrigation-log-volume.png){ .mobile-screenshot } |
| Matter variant: device types in the Matter dialog (example view) | ![Matter options](assets/screenshots/pro/de/irrigation-matter-options.png){ .mobile-screenshot } |

Everything can also be set up without the app with the API calls below (`pw` = MD5 hash of the device password, `json` = URL-encoded JSON object). Every call answers with the configuration and the current state of its section.

## 1. Water volume and flow per station (`/jl`, `/fs`)

Needs a flow sensor on SN1 (option "Sensor 1 type" = flow).

Station records in the log (`/jl`) get a sixth field with the metered volume of the run:

```
[program, station, duration, end time, flow rate, volume]
[3,5,600,1765000000, 4.25,42.00]
```

- `flow rate`: pulses per minute, as before (multiply by the volume per pulse).
- `volume`: pulses of the whole run multiplied by the volume per pulse, in the flow unit configured on the controller (litres or gallons). The pipe-fill phase is included. Records written by older firmware have five fields.
- When several stations run at the same time the meter cannot tell them apart; the volume is booked on the station that was switched on last, the others get `0.00`.
- MQTT: the `station/<n>` message for "off" additionally carries `"volume"`.

Totals per station and period:

`GET /fs?pw=...&hist=30` (the past 30 days) or `GET /fs?pw=...&start=<epoch>&end=<epoch>` (whole days), optional `&sid=<station>`.

```json
{"start":1762387200,"end":1765065599,"fpr":100,
 "stations":[{"sid":0,"n":12,"dur":7200,"vol":504.00,"avg":4.20,"est":0}],
 "total":{"n":12,"dur":7200,"vol":504.00}}
```

| Field | Meaning |
|---|---|
| `n` | number of runs |
| `dur` | run time in seconds |
| `vol` | water volume in the flow unit |
| `avg` | mean flow, volume per minute |
| `est` | runs without a volume field (older firmware); their volume is estimated from flow rate × run time |
| `fpr` | flow pulse rate × 100, as in `/jo` |

## 2. Leak detection (`/lk`)

Needs a flow sensor on SN1. The firmware already had three checks, which stay as they are: flow alert per station (`/cs` set point), "no flow" 10 s after a valve opened, and "pipe burst" when a single pulse arrives 10 s after the last valve closed. New are thresholds, delays and actions:

| Key | Default | Meaning |
|---|---|---|
| `en` | 0 | 1 = leak detection on |
| `ithr` | 0 | idle threshold: tolerated flow (volume per minute) while all valves are closed; 0 = off. When set, it replaces the old one-pulse "pipe burst" check. |
| `idly` | 120 | seconds to wait after the last valve closed (pipes drain, pressure settles) |
| `iwin` | 300 | measuring window in seconds; the mean flow over the window is compared with `ithr` |
| `hi` | 0 | allowed excess over the learned station flow in percent; 0 = off |
| `lo` | 0 | allowed shortfall below the learned station flow in percent; 0 = off |
| `ddly` | 180 | seconds to ignore the flow after a valve opened or closed (the value right after opening is useless) |
| `hold` | 30 | the deviation must persist this many seconds |
| `act` | 0 | action bits: 1 = close the running zone(s) on a deviation, 2 = stop all stations (master valves close with them), 4 = lockout: no program starts until the alarm is cleared |

Example: `GET /lk?pw=...&json={"en":1,"ithr":0.5,"hi":30,"lo":60,"act":5}`

The learned station flow is the value the controller already keeps per station (`favg` in `/jn`, mean of the last runs). A station without a learned value is not checked; with several open stations the learned values are added up. A run that ended with an alarm is not learned.

Notifications use the existing channels and the existing event switches (MQTT, e-mail, IFTTT, app notifications):

- idle leak: event "pipe burst" (`NOTIFY_PIPE_BURST`), MQTT topic `alert/pipe_burst` with `{"flow_pulses":n,"flow_rate":x.xx}`
- deviation: event "flow alert" (`NOTIFY_FLOW_ALERT`), MQTT topic `station/<n>/alert/flow` with `{"flow_rate":x.xx,"learned":y.yy,"deviation":"high"|"low"}`

State (`st`): `alarm` (0 none, 1 idle, 2 too high, 3 too low), `lock`, `sid`, `t`, `rate`, `idle` (flow of the last idle window), `exp`/`cur` (expected and measured flow now), `flow` (1 = flow sensor configured). `GET /lk?pw=...&clr=1` clears alarm and lockout. The lockout is kept in RAM; a restart clears it.

## 3. Water balance per zone (`/wb`)

Daily soil water balance after FAO-56: the root zone depletion `Dr` (mm) of every configured zone grows by `ET0 × Kc` and shrinks by effective rain and irrigation. When a program with **weather adjustment enabled** starts, a managed zone runs just long enough to refill the depletion, or is skipped while the depletion is below the allowed value. For these zones the balance replaces the percentage scaling (weather and sensor adjustment), so rain and ET are not counted twice; a watering restriction still applies. Programs without weather adjustment, manual runs and run-once programs are not changed.

Global keys:

| Key | Default | Meaning |
|---|---|---|
| `en` | 0 | 1 = water balance on |
| `et0` | 0 | sensor number that delivers ET0 in mm/day (e.g. sensor type 109 "weather service ETO") |
| `rain` | 0 | sensor number that delivers the rain of the day (e.g. type 106, mm); the highest value of the day counts |
| `temp` | 0 | air temperature sensor for the fallback: without ET0 sensor the day's minimum and maximum give ET0 after Hargreaves-Samani (needs the device location) |
| `et0d` | 0 | ET0 in mm/day to use when no source delivers; 0 = no ET that day |
| `reff` | 80 | effective share of the rain in percent |
| `zones` | [] | list of managed zones |

Per zone:

| Key | Default | Meaning |
|---|---|---|
| `sid` | – | station index (0-based) |
| `kc` | 1.0 | crop coefficient (lawn about 0.8) |
| `pr` | 0 | precipitation rate of the zone in mm/h. Without it the zone is not changed. |
| `area` | 0 | irrigated area in m². With area and flow sensor the irrigation depth is metered volume (litres) / area instead of run time × `pr`. |
| `fc`, `wp` | 30, 12 | field capacity and wilting point in % VWC |
| `root` | 200 | root depth in mm; TAW = (fc − wp)/100 × root |
| `mad` | 50 | allowed depletion in percent of TAW; below it the run is skipped |
| `eff` | 80 | application efficiency in percent |
| `max` | 100 | run time limit in percent of the programmed time (0 = no limit) |
| `sn` | 0 | soil moisture sensor number (VWC in %, e.g. Truebner SMT100) |
| `sw` | 100 | weight of the sensor in percent: depletion = model × (1 − sw) + (fc − VWC)/100 × root × sw. Readings older than 6 h are ignored. |

Example (lawn, SMT100 as sensor 3, ET0 from sensor 10, rain from sensor 11):

```
GET /wb?pw=...&json={"en":1,"et0":10,"rain":11,"zones":[{"sid":0,"kc":0.8,"pr":15,"fc":30,"wp":12,"root":150,"sn":3}]}
```

The day is closed at local midnight. State per zone: `d` depletion now, `dm` modelled depletion, `taw`, `raw` (threshold), `sok` (sensor used), `rt` (run time in seconds that would refill now), `lmm`/`lt` (last irrigation). Global state `st`: `et0`, `rain`, `src` of the last step (0 none, 1 sensor, 2 Hargreaves, 3 manual, 4 default), `cet0`/`crain` collected today (-1 = nothing yet). Right after a restart `sok` is 0 until the soil sensor has been read again; until then the modelled depletion is used.

Other parameters: `&et0=4.2&rain=0` feeds today's values by hand (for one day, overrides the sensors), `&sid=0&d=12.5` sets the depletion of a zone, `&step=1` closes the day immediately (test).

## 4. Crop steering (`/cg`)

Irrigation by substrate water content (VWC) in phases, for greenhouse and container crops. Per zone and day:

- **Dryback** (outside the window): no irrigation.
- **P1 saturation** (from `p1`): shots until `vt` is reached, at the latest until `p2`.
- **P2 maintenance** (until `p3`): a shot whenever the VWC falls below `vm`.

| Key | Default | Meaning |
|---|---|---|
| `en` | 0 | 1 = crop steering on (global) |
| `sid` | – | station index (0-based) |
| `sn` | 0 | VWC sensor number (%) |
| `ec` | 0 | EC sensor number, 0 = none |
| `p1`, `p2`, `p3` | 480, 660, 960 | minutes after midnight: start of P1, latest start of P2, end of the window. The window must not cross midnight. |
| `vt`, `vm` | 45, 40 | target VWC and maintenance threshold in % |
| `shot` | 30 | shot size in seconds |
| `gap` | 900 | pause after a shot in seconds |
| `max` | 20 | at most this many shots per day (0 = no limit) |
| `ecm` | 0 | EC limit; at or above it the shot is enlarged and the substrate is held at `vt` (flush). 0 = EC not used |
| `ecb` | 25 | shot enlargement in percent while the EC is too high |
| `stale` | 1800 | readings older than this many seconds are not used |
| `str` | 0 | strategy: 0 = none, 1 = vegetative, 2 = generative. Sets the target band of the overnight dryback |
| `dbl`, `dbh` | 10/20 or 25/35 | lower and upper bound of the dryback target in % of the peak of the day. Default 10–20 (vegetative, no strategy) or 25–35 (generative) |
| `fmax` | 6 | at most this many shots in one "fill to target" run (1–30) |

Example: `GET /cg?pw=...&json={"en":1,"zones":[{"sid":2,"sn":5,"p1":480,"p2":660,"p3":960,"vt":45,"vm":40,"shot":30,"gap":900}]}`

Without a valid VWC reading no shot is given. No shots while the controller is disabled, paused or locked out by a leak alarm. Shots appear in the log with program number 253 (the same number sensor monitors use). Do not put a steered zone into a program as well.

State per zone in the reply:

| Field | Meaning |
|---|---|
| `ph` | phase: 0 dryback, 1 P1, 2 P2 |
| `n` | shots today (automatic, manual and fill shots) |
| `ok`, `vwc` | valid reading present, VWC in % |
| `peak`, `db` | peak of today and dryback so far in % points VWC |
| `next` | earliest time of the next shot (local time as epoch seconds), 0 = no shot yet |
| `ecok`, `ecv` | valid EC reading present, EC |
| `pk1` | peak of the day before |
| `ndb` | dryback of the last night in % of the peak of the day before, -1 = not known |
| `dbr` | position of `ndb` against the target band: -1 below, 0 inside, 1 above, 2 not rated |
| `pau` | paused until (local time as epoch seconds), 0 = not paused |
| `fill` | shots left of a running fill, 0 = none |

### Strategy and overnight dryback

The dryback of the night is the peak of the day before against the VWC at the start of P1, in percent of the peak. It is settled once a day, before the first shot and within the first hour of P1; when the reading is missing then, or a shot was given before, the night stays unrated (`ndb` = -1). The strategy only sets the target band this value is rated against (`dbr`). It changes **no** P2 parameters: shot size, maintenance threshold and the end of the window remain the grower's settings. For a stronger dryback move `p3` earlier or lower `vm`; for a weaker one the other way round.

### Interventions

| Call | Effect |
|---|---|
| `/cg?pw=...&sid=2&shot=1` | Shot now. Counts as a shot of the day and restarts the pause; the running pause is not awaited. Also possible outside the window |
| `/cg?pw=...&sid=2&pause=1080` | Pause the zone until 18:00 (minute of the day; when that time has passed today it means tomorrow). Measuring goes on, a running fill ends |
| `/cg?pw=...&sid=2&pause=-1` | resume |
| `/cg?pw=...&sid=2&fill=1` | fill to target: shots in the distance of the pause until `vt` is reached, at most `fmax` shots, also outside the window. Ends at the change of day |
| `/cg?pw=...&sid=2&fill=0` | stop filling |

The reply is the configuration with state, plus `"act":{"sid":2,"r":0}`. `r` = 0: done. Otherwise the reason: 1 no valid reading, 2 zone is running or the controller is disabled/paused, 3 shots of the day used up (`max`), 4 zone is paused, 5 shot size 0, 6 already at the target, 100 station is not a crop steering zone, 101 crop steering is off, 102 leak lockout, 103 run queue full.

### Course of the day and 7 day history

`/cg?pw=...&sid=2&trace=1` returns for one zone:

```json
{"sid":2,"day":20801,"now":822,"int":5,
 "vwc":[41.2,41.1,-1,41.0],
 "shots":[[480,1,38.4,39.6,30,0.72],[822,3,41.9,-1,30,-1]],
 "drop":0,"tr":1,
 "hist":[[20795,27,3.0],[20801,28.4,3.1]]}
```

- `vwc`: one value per `int` minutes from 0:00 until now, -1 = no reading.
- `shots`: `[minute, kind, VWC before, VWC after, duration in s, volume]`. Kind: 1 P1, 2 P2, 3 manual, 4 fill. "VWC after" is the highest value within shot plus pause (at most 30 min), -1 = not known yet. Volume in the unit of the flow sensor, -1 = not metered. At most 32 shots per day; `drop` counts those that no longer fitted into the list.
- `hist`: up to 7 days, oldest first: `[day, overnight dryback in %, mean EC of the day]`, -1 = no value.
- `tr`: 0 = no course of the day is kept for this zone (only the first 16 zones).

Shots of the day, peaks, pause and the 7 day history survive a restart (file `irrigcs.dat`). The course of the day with VWC values and the shot list lives in RAM (about 1.1 KB per zone) and starts empty after a restart.

In the app the page *Crop Steering* (main page) shows these values per table; it can be made the start page. Setting up the zones stays under **Advanced → Crop Steering**.

### Substrate moisture from permittivity (sensor type 70)

The VWC of the SMT100 (moisture mode) is factory calibrated for mineral soils (Topp equation). In peat, coco coir, rock wool and other growing media it reads far too low in the wet range: coir at ε = 35 holds about 61 % water, the factory value shows 48 %. For crop steering in substrates use the sensor type **"Substrate moisture from permittivity"** and enter its number as `sn`.

Setup in the app (add sensor):

1. Add the SMT100 in **permittivity mode** as well (same Modbus ID as the moisture sensor).
2. Add a sensor of type *Substrate moisture from permittivity*, choose the substrate, select the permittivity sensor and optionally a temperature sensor in the medium (e.g. the SMT100 in temperature mode).
3. Use this sensor as the VWC sensor of the crop steering zone.

| Key (`/sc`) | Default | Meaning |
|---|---|---|
| `psn` | – | number of the permittivity sensor (required) |
| `tsn` | 0 | number of a temperature sensor in the medium (°C or °F), 0 = 20 °C |
| `sub` | 2 | substrate: 0 mineral soil (factory calibration), 1 peat, 2 coco coir, 3 bark, 4 perlite, 5 rock wool, 6 living soil, 7 grow soil, 8 potting soil, 9 sand, 10 pumice, 11 expanded clay, 255 custom |
| `edry` | 1.1 | `sub=255` only: permittivity of the dry medium |
| `por` | 90 | `sub=255` only: porosity in %, upper bound of the VWC |
| `alpha` | 0.5 | exponent α of the mixing model, 0.05 ≤ \|α\| ≤ 1. 0.5 = CRIM, 0.33 = Looyenga |
| `tc` | 1 | 1 = the permittivity of water follows the temperature of `tsn`, 0 = fixed 20 °C. An existing configuration without the key keeps the correction; the app creates new sensors with 0 |
| `cal` | empty | calibration points `ε:VWC[:T];…`, at most 6. Empty = none |

Read only in `/sl`: `fa`, `fed`, `fn` = exponent, dry permittivity and number of calibration points the conversion runs with.

Model (CRIM mixing): θ = (√ε − √ε_dry) / (√ε_water(T) − 1), limited to 0 … porosity. The slope depends on water only (ε_water = 80.1 at 20 °C, temperature dependent after Malmberg & Maryott); the medium enters through ε_dry = ((1 − φ)·√ε_solid + φ)² and the porosity φ.

| Substrate | Porosity φ | ε solid |
|---|---|---|
| Peat | 92 % | 2.5 |
| Coco coir | 94 % | 2.5 |
| Bark | 80 % | 2.5 |
| Perlite | 65 % | 3.5 |
| Rock wool | 95 % | 5.0 |
| Living soil | 65 % | 3.5 |
| Grow soil | 85 % | 3.0 |
| Potting soil | 80 % | 3.0 |
| Sand | 38 % | 4.7 |
| Pumice | 70 % | 5.0 |
| Expanded clay | 50 % | 5.0 |

These are typical values. For better accuracy use **Custom**: put the probe into the dry medium, enter the displayed permittivity as `edry` and the porosity from the substrate data sheet as `por`. Fine-tune with the sensor's linear correction (`lscale`/`loffset`). High salinity (EC) raises the measured permittivity and thus the displayed moisture.

Some SMT100 interfaces deliver the permittivity as register value (ε × 100, e.g. 624 instead of 6.24); values of 100 and above are divided by 100 automatically. The raw value `nativedata` of the substrate sensor is ε × 100.

#### Mixing model, calibration and limits

CRIM is the case α = ½ of the power law ε^α = θ·ε_water^α + (1 − φ)·ε_solid^α + (φ − θ) (Kaatze/Hübner, *Electromagnetic Moisture Measurement*, 2016, eq. 176/177), solved: θ = (ε^α − ε_dry^α) / (ε_water^α − 1). No fixed model fits every medium. So α can be set, and the sensor can be calibrated with measured points:

1. Take a sample of known volume (for example a 100 ml core) and note the reading – "capture point" in the app.
2. Weigh the sample, dry it (105 °C to constant weight), weigh again. Vol. % = weight loss in g / volume in ml × 100.
3. Enter the value for the point.

One point fixes the dry permittivity (the curve passes through the point). From two points at least 5 vol. % apart α is fitted as well (search 0.20 … 1.00, least squares). A point above the pore volume of the preset moves the upper bound. With points "mineral soil" uses the power law too instead of Topp. According to the data sheet the SMT100 reaches ±3 % with the factory calibration (mineral soils) and ±1 % with a material specific calibration.

Limits, as stated by the manufacturer:

- **Temperature**: the SMT100 does not compensate temperature. The correction `tc` holds for free water; water bound to the medium (much of it in peat and coir) behaves differently, a general compensation does not exist. When in doubt use `tc=0`.
- **Conductivity**: nutrient solution of 2–4 mS/cm raises the measured permittivity noticeably; neither the sensor nor the firmware corrects that. Calibrate with the nutrient solution in use.
- **Installation**: the measuring field reaches about 1 litre. Pot or slab of at least 1 litre, at least 5 cm of medium around the sensor; small rock wool cubes are too small. No air gaps; coarse material (coco chips, expanded clay) distorts. Mount the sensor horizontally and on edge, the black housing with the temperature probe inside the medium, no cable joint below the surface. No valid moisture in frost.

## 5. Matter (`/jm`, Matter firmware variant only)

The Matter variant already exposed every station as Water Valve, programs as On/Off Plug-in Unit and soil moisture sensors as Humidity Sensor. New options, set with `GET /jm?pw=...&stn=0|1&flow=0|1&irr=0|1` and active after a restart:

| Option | Meaning |
|---|---|
| `stn=1` | stations as On/Off Plug-in Unit instead of Water Valve, for controllers that do not show the Water Valve device type |
| `flow=1` | additional Flow Sensor endpoint (Flow Measurement in 0.1 m³/h, computed from the flow sensor; assumes the flow unit is litres) |
| `irr=1` | additional endpoint with the Matter 1.5 device type Irrigation System (0x0040); Water Valve and Flow Sensor endpoints are attached to it as parts. Not together with `stn=1`. |

The Matter 1.5 Soil Sensor device type is not offered yet: the esp-matter release in the current build libraries has no Soil Measurement cluster support. Each option needs one of the 15 dynamic endpoints.
