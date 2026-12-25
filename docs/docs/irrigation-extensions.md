# Leak detection, flow statistics, substrate sensor and Matter

The **water balance** and **crop steering** have their own pages: [Water balance per zone](water-balance.md) and [Crop steering](crop-steering.md). This page describes the other extensions of 2.4.0(231) and the technical details of the substrate moisture sensor.

Firmware 2.4.0(231) and later, **ESP32 (OpenSprinkler Pro) and OSPi/Linux**. Not available on the ESP8266 (OS 3.x), except for the water volume in the station log.

All functions are **off until they are configured**. An update keeps programs, options and logs; without configuration the controller behaves exactly as before. The configuration is stored in `irrig.json`, the water balance state in `irrigst.dat`.

!!! note "Versions"
    **Firmware:** 2.4.0(231) and later. **App:** the pages shown below come with the app version following 2.4.236. The menu entries only appear when the controller supports the functions. Tested on an ESP32-C5 (OpenSprinkler Pro); OSPi was only compiled.

## Using the app

- **Main Functions** (side menu → **Advanced** → *Main Functions*): select *Zones and Programs*, *Crop Steering*, *Water Balance* and *Sensors*. The choice switches the water balance and crop steering on or off in the controller and decides what the start page shows; water balance and crop steering are opened from the start page.
- **Start without the overview** (page *Main Functions*, shown when *Zones and Programs* and *Sensors and Monitoring* are selected): the app opens the station page with zones, programs, sensors and monitors right away instead of the summary. As long as no selection is saved, for instance after an upgrade from a firmware without main functions, both functions and this option are on. A selection of just these two functions saved earlier starts directly as well; with further functions the summary stays the start page until the option is switched on. With crop steering or the water balance active as well, the summary stays available in the side menu.
- **Leak Detection**: side menu → **Advanced** → *Leak Detection*.
- **Water Use per Station**: menu at the bottom right of the start page.
- **Crop Steering Setup**: from the crop steering page (*Set up tables and phases*); only with firmware without the crop steering page the entry is in the side menu.

The screenshots show the German user interface.

| Page | View |
|---|---|
| **Leak detection**: current state, thresholds, delays, actions | ![Leak detection](assets/screenshots/pro/de/irrigation-leak.png){ .mobile-screenshot } |
| Alarm with **acknowledge** (example view) | ![Leak alarm](assets/screenshots/pro/de/irrigation-leak-alarm.png){ .mobile-screenshot } |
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

Daily soil water balance after FAO-56 per zone; programs with weather adjustment skip a managed zone while the depletion is below the threshold and otherwise refill it exactly. Guide, guide values, worked example and API: **[Water balance per zone](water-balance.md)**.

## 4. Crop steering (`/cg`)

Irrigation by substrate moisture (VWC) in the phases P1 saturation, P2 maintenance and dryback, with strategy (vegetative/generative), interventions, course of the day and 7-day history. Guide, sensor assistant and API: **[Crop steering](crop-steering.md)**.

## Substrate moisture from permittivity (sensor type 70) { #substrate-moisture-sensor-type-70 }

Use from the grower's point of view, substrates, calibration and installation: [Crop steering, section 6](crop-steering.md#substrate-sensor). Here the keys and the model.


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

### Mixing model, calibration and limits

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
