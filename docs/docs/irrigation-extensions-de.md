# Wasserbilanz, Leckerkennung, Durchfluss-Statistik und Crop Steering

Ab Firmware 2.4.0(231), **ESP32 (OpenSprinkler Pro) und OSPi/Linux**. Auf dem ESP8266 (OS 3.x) gibt es davon nur die Wassermenge im Stationslog.

Alle Funktionen sind **aus, bis sie eingerichtet werden**. Ein Update behält Programme, Optionen und Logs; ohne Konfiguration verhält sich der Controller wie bisher. Die Konfiguration liegt in `irrig.json`, der Stand der Wasserbilanz in `irrigst.dat`.

!!! note "Versionen"
    **Firmware:** ab 2.4.0(231). Diese Version ist noch nicht veröffentlicht (Stand Dezember 2026); veröffentlicht ist 2.4.0(230). **App:** Die unten gezeigten Seiten kommen mit der App-Version, die auf 2.4.236 folgt. Die Menüeinträge erscheinen nur, wenn der Controller die Funktionen unterstützt. Auf einem ESP32-C5 (OpenSprinkler Pro) getestet; OSPi wurde nur übersetzt.

## Bedienung in der App

Seitenmenü → **Erweitert**: *Wasserbilanz*, *Leckage-Erkennung*, *Crop Steering* und *Wasserverbrauch je Kreis*.

| Seite | Ansicht |
|---|---|
| Seitenmenü mit den neuen Einträgen | ![Seitenmenü](assets/screenshots/pro/de/irrigation-menu.png){ .mobile-screenshot } |
| **Wasserbilanz**: Wetterdaten des Tages, je Zone Defizit mit Schwelle und TAW, Laufzeit zum Auffüllen, Einstellungen | ![Wasserbilanz](assets/screenshots/pro/de/irrigation-water-balance.png){ .mobile-screenshot } |
| Zone der Wasserbilanz bearbeiten | ![Zone bearbeiten](assets/screenshots/pro/de/irrigation-water-balance-zone.png){ .mobile-screenshot } |
| **Leckage-Erkennung**: aktueller Zustand, Schwellen, Verzögerungen, Aktionen | ![Leckage-Erkennung](assets/screenshots/pro/de/irrigation-leak.png){ .mobile-screenshot } |
| Alarm mit **Quittieren** (Beispielanzeige) | ![Leckalarm](assets/screenshots/pro/de/irrigation-leak-alarm.png){ .mobile-screenshot } |
| **Crop Steering**: Zonen mit Zeitfenster P1/P2/Ende, Phase und Gaben des Tages | ![Crop Steering](assets/screenshots/pro/de/irrigation-crop-steering.png){ .mobile-screenshot } |
| Crop-Steering-Zone bearbeiten | ![Crop-Steering-Zone](assets/screenshots/pro/de/irrigation-crop-steering-zone.png){ .mobile-screenshot } |
| **Wasserverbrauch je Kreis**: Läufe, Laufzeit, Menge und mittlerer Durchfluss (Beispielwerte) | ![Wasserverbrauch](assets/screenshots/pro/de/irrigation-water-use.png){ .mobile-screenshot } |
| Protokoll: Spalte *Wassermenge* mit der gemessenen Menge je Lauf | ![Protokoll](assets/screenshots/pro/de/irrigation-log-volume.png){ .mobile-screenshot } |
| Matter-Variante: Gerätetypen im Matter-Dialog (Beispielanzeige) | ![Matter-Optionen](assets/screenshots/pro/de/irrigation-matter-options.png){ .mobile-screenshot } |

Alles lässt sich auch ohne App über die folgenden API-Aufrufe einrichten (`pw` = MD5-Hash des Gerätepassworts, `json` = URL-kodiertes JSON-Objekt). Jeder Aufruf antwortet mit Konfiguration und aktuellem Stand seines Bereichs.

## 1. Wassermenge und Durchfluss je Station (`/jl`, `/fs`)

Voraussetzung ist ein Durchflusssensor an SN1 (Option „Sensor 1 Typ“ = Durchfluss).

Stationseinträge im Log (`/jl`) bekommen ein sechstes Feld mit der gemessenen Wassermenge des Laufs:

```
[Programm, Station, Dauer, Endzeit, Durchflussrate, Menge]
[3,5,600,1765000000, 4.25,42.00]
```

- `Durchflussrate`: Impulse pro Minute, wie bisher (mit dem Volumen je Impuls multiplizieren).
- `Menge`: Impulse des ganzen Laufs mal Volumen je Impuls, in der am Controller eingestellten Durchflusseinheit (Liter oder Gallonen). Die Füllphase der Leitung zählt mit. Einträge älterer Firmware haben fünf Felder.
- Laufen mehrere Stationen gleichzeitig, kann der Zähler sie nicht trennen; die Menge wird der zuletzt eingeschalteten Station gutgeschrieben, die anderen erhalten `0.00`.
- MQTT: Die Nachricht `station/<n>` für „aus“ enthält zusätzlich `"volume"`.

Summen je Station und Zeitraum:

`GET /fs?pw=...&hist=30` (die letzten 30 Tage) oder `GET /fs?pw=...&start=<Epoche>&end=<Epoche>` (ganze Tage), optional `&sid=<Station>`.

```json
{"start":1762387200,"end":1765065599,"fpr":100,
 "stations":[{"sid":0,"n":12,"dur":7200,"vol":504.00,"avg":4.20,"est":0}],
 "total":{"n":12,"dur":7200,"vol":504.00}}
```

| Feld | Bedeutung |
|---|---|
| `n` | Anzahl der Läufe |
| `dur` | Laufzeit in Sekunden |
| `vol` | Wassermenge in der Durchflusseinheit |
| `avg` | mittlerer Durchfluss, Menge pro Minute |
| `est` | Läufe ohne Mengenfeld (ältere Firmware); ihre Menge ist aus Durchflussrate × Laufzeit geschätzt |
| `fpr` | Impulsrate × 100, wie in `/jo` |

## 2. Leckerkennung (`/lk`)

Voraussetzung ist ein Durchflusssensor an SN1. Die Firmware hatte bereits drei Prüfungen, die unverändert bleiben: Durchflussalarm je Station (Sollwert über `/cs`), „kein Durchfluss“ 10 s nach dem Öffnen und „Rohrbruch“, sobald 10 s nach dem letzten Schließen ein einzelner Impuls eintrifft. Neu sind Schwellwerte, Verzögerungen und Aktionen:

| Schlüssel | Standard | Bedeutung |
|---|---|---|
| `en` | 0 | 1 = Leckerkennung ein |
| `ithr` | 0 | Leerlauf-Schwellwert: tolerierter Durchfluss (Menge pro Minute) bei geschlossenen Ventilen; 0 = aus. Ist er gesetzt, ersetzt er die alte Ein-Impuls-Prüfung „Rohrbruch“. |
| `idly` | 120 | Wartezeit in Sekunden nach dem letzten Schließen (Leitung läuft leer, Druck beruhigt sich) |
| `iwin` | 300 | Messfenster in Sekunden; der mittlere Durchfluss im Fenster wird mit `ithr` verglichen |
| `hi` | 0 | erlaubte Überschreitung des gelernten Stationsdurchflusses in Prozent; 0 = aus |
| `lo` | 0 | erlaubte Unterschreitung des gelernten Stationsdurchflusses in Prozent; 0 = aus |
| `ddly` | 180 | Sekunden, in denen der Durchfluss nach dem Öffnen oder Schließen eines Ventils ignoriert wird (der Wert direkt nach dem Öffnen taugt nicht) |
| `hold` | 30 | die Abweichung muss so viele Sekunden anhalten |
| `act` | 0 | Aktionen als Bits: 1 = laufende Zone(n) bei Abweichung schließen, 2 = alle Stationen stoppen (Masterventile schließen mit), 4 = Sperre: kein Programm startet, bis der Alarm quittiert ist |

Beispiel: `GET /lk?pw=...&json={"en":1,"ithr":0.5,"hi":30,"lo":60,"act":5}`

Der gelernte Stationsdurchfluss ist der Wert, den der Controller schon je Station führt (`favg` in `/jn`, Mittel der letzten Läufe). Eine Station ohne gelernten Wert wird nicht geprüft; bei mehreren offenen Stationen werden die gelernten Werte addiert. Ein Lauf, der mit Alarm endete, wird nicht gelernt.

Benachrichtigungen laufen über die vorhandenen Kanäle und die vorhandenen Ereignis-Schalter (MQTT, E-Mail, IFTTT, App-Benachrichtigungen):

- Leck im Leerlauf: Ereignis „Rohrbruch“ (`NOTIFY_PIPE_BURST`), MQTT-Topic `alert/pipe_burst` mit `{"flow_pulses":n,"flow_rate":x.xx}`
- Abweichung: Ereignis „Durchflussalarm“ (`NOTIFY_FLOW_ALERT`), MQTT-Topic `station/<n>/alert/flow` mit `{"flow_rate":x.xx,"learned":y.yy,"deviation":"high"|"low"}`

Stand (`st`): `alarm` (0 keiner, 1 Leerlauf, 2 zu hoch, 3 zu niedrig), `lock`, `sid`, `t`, `rate`, `idle` (Durchfluss des letzten Leerlauf-Fensters), `exp`/`cur` (erwarteter und gemessener Durchfluss jetzt), `flow` (1 = Durchflusssensor eingerichtet). `GET /lk?pw=...&clr=1` quittiert Alarm und Sperre. Die Sperre liegt im RAM; ein Neustart hebt sie auf.

## 3. Wasserbilanz je Zone (`/wb`)

Tägliche Bodenwasserbilanz nach FAO-56: Das Defizit der Wurzelzone `Dr` (mm) jeder eingerichteten Zone wächst um `ET0 × Kc` und sinkt um wirksamen Niederschlag und Beregnung. Startet ein Programm mit **eingeschalteter Wetteranpassung**, läuft eine verwaltete Zone genau so lange, wie zum Auffüllen des Defizits nötig ist, oder wird ausgelassen, solange das Defizit unter dem erlaubten Wert liegt. Für diese Zonen ersetzt die Bilanz die prozentuale Skalierung (Wetter- und Sensoranpassung), damit Regen und Verdunstung nicht doppelt zählen; eine Bewässerungsbeschränkung gilt weiter. Programme ohne Wetteranpassung, manuelle Läufe und Einmal-Programme bleiben unverändert.

Globale Schlüssel:

| Schlüssel | Standard | Bedeutung |
|---|---|---|
| `en` | 0 | 1 = Wasserbilanz ein |
| `et0` | 0 | Sensornummer, die ET0 in mm/Tag liefert (z. B. Sensortyp 109 „Wetterdienst ETO“) |
| `rain` | 0 | Sensornummer, die den Niederschlag des Tages liefert (z. B. Typ 106, mm); der höchste Wert des Tages zählt |
| `temp` | 0 | Lufttemperatur-Sensor für den Ersatzweg: ohne ET0-Sensor ergibt sich ET0 aus Tagesminimum und -maximum nach Hargreaves-Samani (braucht den Gerätestandort) |
| `et0d` | 0 | ET0 in mm/Tag, wenn keine Quelle liefert; 0 = an dem Tag keine Verdunstung |
| `reff` | 80 | wirksamer Anteil des Niederschlags in Prozent |
| `zones` | [] | Liste der verwalteten Zonen |

Je Zone:

| Schlüssel | Standard | Bedeutung |
|---|---|---|
| `sid` | – | Stationsindex (ab 0) |
| `kc` | 1.0 | Pflanzenkoeffizient (Rasen etwa 0,8) |
| `pr` | 0 | Niederschlagsrate der Zone in mm/h. Ohne sie wird die Zone nicht verändert. |
| `area` | 0 | beregnete Fläche in m². Mit Fläche und Durchflusssensor ist die Beregnungsgabe gemessene Menge (Liter) / Fläche statt Laufzeit × `pr`. |
| `fc`, `wp` | 30, 12 | Feldkapazität und Welkepunkt in % VWC |
| `root` | 200 | Wurzeltiefe in mm; TAW = (fc − wp)/100 × root |
| `mad` | 50 | erlaubtes Defizit in Prozent von TAW; darunter wird der Lauf ausgelassen |
| `eff` | 80 | Wirkungsgrad der Beregnung in Prozent |
| `max` | 100 | Obergrenze der Laufzeit in Prozent der programmierten Zeit (0 = keine) |
| `sn` | 0 | Nummer des Bodenfeuchtesensors (VWC in %, z. B. Truebner SMT100) |
| `sw` | 100 | Gewicht des Sensors in Prozent: Defizit = Modell × (1 − sw) + (fc − VWC)/100 × root × sw. Messwerte älter als 6 h werden ignoriert. |

Beispiel (Rasen, SMT100 als Sensor 3, ET0 von Sensor 10, Regen von Sensor 11):

```
GET /wb?pw=...&json={"en":1,"et0":10,"rain":11,"zones":[{"sid":0,"kc":0.8,"pr":15,"fc":30,"wp":12,"root":150,"sn":3}]}
```

Der Tag wird um Mitternacht Ortszeit abgeschlossen. Stand je Zone: `d` Defizit jetzt, `dm` Defizit laut Modell, `taw`, `raw` (Schwelle), `sok` (Sensor verwendet), `rt` (Laufzeit in Sekunden, die jetzt auffüllen würde), `lmm`/`lt` (letzte Beregnung). Globaler Stand `st`: `et0`, `rain`, `src` des letzten Tagesschritts (0 keine, 1 Sensor, 2 Hargreaves, 3 manuell, 4 Standardwert), `cet0`/`crain` heute gesammelt. Der Wert -1 heißt: heute noch nichts erfasst. Direkt nach einem Neustart ist `sok` 0, bis der Bodenfeuchtesensor wieder gelesen wurde; so lange gilt das Defizit laut Modell.

Weitere Parameter: `&et0=4.2&rain=0` gibt die Tageswerte von Hand vor (für einen Tag, hat Vorrang vor den Sensoren), `&sid=0&d=12.5` setzt das Defizit einer Zone, `&step=1` schließt den Tag sofort ab (Test).

## 4. Crop Steering (`/cg`)

Bewässerung nach Substratfeuchte (VWC) in Phasen, für Gewächshaus- und Topfkulturen. Je Zone und Tag:

- **Dryback** (außerhalb des Fensters): keine Bewässerung.
- **P1 Sättigung** (ab `p1`): Shots, bis `vt` erreicht ist, längstens bis `p2`.
- **P2 Erhaltung** (bis `p3`): ein Shot, sobald die VWC unter `vm` fällt.

| Schlüssel | Standard | Bedeutung |
|---|---|---|
| `en` | 0 | 1 = Crop Steering ein (global) |
| `sid` | – | Stationsindex (ab 0) |
| `sn` | 0 | Nummer des VWC-Sensors (%) |
| `ec` | 0 | Nummer des EC-Sensors, 0 = keiner |
| `p1`, `p2`, `p3` | 480, 660, 960 | Minuten nach Mitternacht: Beginn P1, spätester Beginn P2, Ende des Fensters. Das Fenster darf nicht über Mitternacht reichen. |
| `vt`, `vm` | 45, 40 | Ziel-VWC und Erhaltungsschwelle in % |
| `shot` | 30 | Shot-Größe in Sekunden |
| `gap` | 900 | Pause nach einem Shot in Sekunden |
| `max` | 20 | höchstens so viele Shots pro Tag (0 = keine Grenze) |
| `ecm` | 0 | EC-Grenze; ab ihr wird der Shot vergrößert und das Substrat auf `vt` gehalten (Spülen). 0 = EC nicht verwendet |
| `ecb` | 25 | Vergrößerung des Shots in Prozent, solange die EC zu hoch ist |
| `stale` | 1800 | Messwerte, die älter sind als so viele Sekunden, werden nicht verwendet |
| `str` | 0 | Strategie: 0 = keine, 1 = vegetativ, 2 = generativ. Legt das Zielband für den Dryback über Nacht fest |
| `dbl`, `dbh` | 10/20 bzw. 25/35 | untere und obere Grenze des Dryback-Ziels in % des Tageshöchstwerts. Standard 10–20 (vegetativ, keine Strategie) bzw. 25–35 (generativ) |
| `fmax` | 6 | höchstens so viele Shots in einem Lauf „Zum Ziel auffüllen" (1–30) |

Beispiel: `GET /cg?pw=...&json={"en":1,"zones":[{"sid":2,"sn":5,"p1":480,"p2":660,"p3":960,"vt":45,"vm":40,"shot":30,"gap":900}]}`

Ohne gültigen VWC-Wert gibt es keinen Shot. Keine Shots, solange der Controller deaktiviert oder pausiert ist oder ein Leckalarm sperrt. Shots erscheinen im Log mit Programmnummer 253 (dieselbe Nummer wie bei Sensor-Monitoren). Eine gesteuerte Zone nicht zusätzlich in ein Programm aufnehmen.

Stand je Zone in der Antwort:

| Feld | Bedeutung |
|---|---|
| `ph` | Phase: 0 Dryback, 1 P1, 2 P2 |
| `n` | Shots heute (automatische, manuelle und Auffüll-Shots) |
| `ok`, `vwc` | gültiger Messwert vorhanden, VWC in % |
| `peak`, `db` | Höchstwert heute und bisheriger Dryback in %-Punkten VWC |
| `next` | frühester Zeitpunkt des nächsten Shots (Ortszeit als Epoch-Sekunden), 0 = noch kein Shot |
| `ecok`, `ecv` | gültiger EC-Wert vorhanden, EC |
| `pk1` | Höchstwert des Vortags |
| `ndb` | Dryback der letzten Nacht in % des Vortags-Höchstwerts, -1 = nicht bekannt |
| `dbr` | Lage von `ndb` zum Zielband: -1 darunter, 0 im Band, 1 darüber, 2 nicht bewertet |
| `pau` | pausiert bis (Ortszeit als Epoch-Sekunden), 0 = nicht pausiert |
| `fill` | verbleibende Shots eines laufenden Auffüllens, 0 = keins |

### Strategie und Dryback über Nacht

Der Dryback der Nacht ist der Höchstwert des Vortags gegen die VWC zu Beginn von P1, in Prozent des Höchstwerts. Er wird einmal am Tag festgestellt, vor dem ersten Shot und innerhalb der ersten Stunde von P1; fehlt dann der Messwert oder gab es vorher schon einen Shot, bleibt die Nacht unbewertet (`ndb` = -1). Die Strategie legt nur das Zielband fest, gegen das dieser Wert bewertet wird (`dbr`). Sie verändert **keine** Parameter von P2: Shot-Größe, Erhaltungsschwelle und Ende des Fensters stellt der Anwender weiter selbst ein. Wer einen kräftigeren Dryback will, legt `p3` früher oder senkt `vm`; für einen geringeren umgekehrt.

### Eingriffe

| Aufruf | Wirkung |
|---|---|
| `/cg?pw=...&sid=2&shot=1` | Shot jetzt. Zählt als Shot des Tages und startet die Pause neu; die laufende Pause wird nicht abgewartet. Auch außerhalb des Fensters möglich |
| `/cg?pw=...&sid=2&pause=1080` | Zone bis 18:00 pausieren (Minute des Tages; ist die Uhrzeit heute vorbei, gilt sie für morgen). Die Messung läuft weiter, ein laufendes Auffüllen endet |
| `/cg?pw=...&sid=2&pause=-1` | fortsetzen |
| `/cg?pw=...&sid=2&fill=1` | zum Ziel auffüllen: Shots im Abstand der Pause, bis `vt` erreicht ist, höchstens `fmax` Shots, auch außerhalb des Fensters. Endet am Tageswechsel |
| `/cg?pw=...&sid=2&fill=0` | Auffüllen abbrechen |

Die Antwort ist die Konfiguration mit Stand, ergänzt um `"act":{"sid":2,"r":0}`. `r` = 0: ausgeführt. Sonst der Grund: 1 kein gültiger Messwert, 2 Zone läuft oder Controller deaktiviert/pausiert, 3 Shots des Tages aufgebraucht (`max`), 4 Zone pausiert, 5 Shot-Größe 0, 6 Ziel schon erreicht, 100 Station ist keine Crop-Steering-Zone, 101 Crop Steering ausgeschaltet, 102 Leckalarm sperrt, 103 Warteschlange voll.

### Tagesverlauf und 7-Tage-Verlauf

`/cg?pw=...&sid=2&trace=1` liefert für eine Zone:

```json
{"sid":2,"day":20801,"now":822,"int":5,
 "vwc":[41.2,41.1,-1,41.0],
 "shots":[[480,1,38.4,39.6,30,0.72],[822,3,41.9,-1,30,-1]],
 "drop":0,"tr":1,
 "hist":[[20795,27,3.0],[20801,28.4,3.1]]}
```

- `vwc`: ein Wert je `int` Minuten ab 0:00 bis jetzt, -1 = kein Messwert.
- `shots`: `[Minute, Art, VWC vorher, VWC nachher, Dauer in s, Menge]`. Art: 1 P1, 2 P2, 3 manuell, 4 Auffüllen. „VWC nachher" ist der höchste Wert innerhalb von Shot plus Pause (höchstens 30 min), -1 = noch nicht bekannt. Menge in der Einheit des Durchflusssensors, -1 = keine Messung. Höchstens 32 Shots je Tag; `drop` zählt die, die nicht mehr in die Liste passten.
- `hist`: bis zu 7 Tage, ältester zuerst: `[Tag, Dryback der Nacht in %, mittlere EC des Tages]`, -1 = kein Wert.
- `tr`: 0 = für diese Zone wird kein Tagesverlauf geführt (nur die ersten 16 Zonen).

Shots des Tages, Höchstwerte, Pause und der 7-Tage-Verlauf überstehen einen Neustart (Datei `irrigcs.dat`). Der Tagesverlauf mit VWC-Werten und Shot-Liste liegt im RAM (rund 1,1 KB je Zone) und beginnt nach einem Neustart leer.

In der App zeigt die Seite *Crop Steering* (Hauptseite) diese Werte je Tisch; wer möchte, macht sie zur Startseite. Die Einrichtung der Zonen bleibt unter **Erweitert → Crop Steering**.

### Substrat-Feuchte aus der Permittivität (Sensortyp 70)

Der VWC-Wert des SMT100 (Feuchte-Modus) ist ab Werk für Mineralböden kalibriert (Topp-Gleichung). In Torf, Kokos, Steinwolle und anderen Substraten zeigt er im feuchten Bereich viel zu wenig: Kokos mit ε = 35 hat etwa 61 % Wasser, der Werkswert zeigt 48 %. Für Crop Steering in Substraten daher den Sensortyp **„Substrat-Feuchte aus Permittivität“** verwenden und dessen Nummer als `sn` eintragen.

Einrichtung in der App (Sensor hinzufügen):

1. Den SMT100 zusätzlich im **Permittivitäts-Modus** anlegen (gleiche Modbus-ID wie der Feuchte-Sensor).
2. Einen Sensor vom Typ *Substrat-Feuchte aus Permittivität* anlegen, Substrat wählen, den Permittivitäts-Sensor auswählen, optional einen Temperatursensor im Substrat (z. B. den SMT100 im Temperatur-Modus).
3. Diesen Sensor bei Crop Steering als VWC-Sensor eintragen.

| Schlüssel (`/sc`) | Standard | Bedeutung |
|---|---|---|
| `psn` | – | Nummer des Permittivitäts-Sensors (Pflicht) |
| `tsn` | 0 | Nummer eines Temperatursensors im Substrat (°C oder °F), 0 = 20 °C |
| `sub` | 2 | Substrat: 0 Mineralboden (Werkskalibrierung), 1 Torf, 2 Kokos, 3 Rinde, 4 Perlite, 5 Steinwolle, 6 Living Soil, 7 Grow-Erde, 8 Blumenerde, 9 Sand, 10 Bims, 11 Blähton, 255 benutzerdefiniert |
| `edry` | 1.1 | nur `sub=255`: Permittivität des trockenen Substrats |
| `por` | 90 | nur `sub=255`: Porosität in %, Obergrenze der VWC |
| `alpha` | 0.5 | Exponent α des Mischmodells, 0,05 ≤ \|α\| ≤ 1. 0,5 = CRIM, 0,33 = Looyenga |
| `tc` | 1 | 1 = Permittivität des Wassers folgt der Temperatur von `tsn`, 0 = fest 20 °C. Fehlt der Schlüssel in einer bestehenden Konfiguration, bleibt die Korrektur an; die App legt neue Sensoren mit 0 an |
| `cal` | leer | Kalibrierpunkte `ε:VWC[:T];…`, höchstens 6. Leer = keine |

Nur lesbar in `/sl`: `fa`, `fed`, `fn` = Exponent, Trockenpermittivität und Zahl der Kalibrierpunkte, mit denen gerechnet wird.

Rechnung (CRIM-Mischmodell): θ = (√ε − √ε_trocken) / (√ε_Wasser(T) − 1), begrenzt auf 0 … Porosität. Die Steigung hängt nur vom Wasser ab (ε_Wasser = 80,1 bei 20 °C, temperaturabhängig nach Malmberg & Maryott); das Substrat geht über ε_trocken = ((1 − φ)·√ε_Feststoff + φ)² und die Porosität φ ein.

| Substrat | Porosität φ | ε Feststoff |
|---|---|---|
| Torf | 92 % | 2,5 |
| Kokos | 94 % | 2,5 |
| Rinde | 80 % | 2,5 |
| Perlite | 65 % | 3,5 |
| Steinwolle | 95 % | 5,0 |
| Living Soil | 65 % | 3,5 |
| Grow-Erde | 85 % | 3,0 |
| Blumenerde | 80 % | 3,0 |
| Sand | 38 % | 4,7 |
| Bims | 70 % | 5,0 |
| Blähton | 50 % | 5,0 |

Die Werte sind typische Richtwerte. Genauer wird es mit **Benutzerdefiniert**: den Sensor in das trockene Substrat stecken, die angezeigte Permittivität als `edry` eintragen und die Porosität aus dem Datenblatt des Substrats als `por`. Feinabgleich über die lineare Korrektur (`lscale`/`loffset`) des Sensors. Hohe Salzgehalte (EC) erhöhen die gemessene Permittivität und damit die angezeigte Feuchte.

Manche SMT100-Schnittstellen liefern die Permittivität als Registerwert (ε × 100, z. B. 624 statt 6,24); Werte ab 100 werden automatisch durch 100 geteilt. Der Rohwert `nativedata` des Substrat-Sensors ist ε × 100.

#### Mischmodell, Kalibrierung und Grenzen

CRIM ist der Fall α = ½ des Potenzgesetzes ε^α = θ·ε_Wasser^α + (1 − φ)·ε_Feststoff^α + (φ − θ) (Kaatze/Hübner, *Electromagnetic Moisture Measurement*, 2016, Gl. 176/177), aufgelöst: θ = (ε^α − ε_trocken^α) / (ε_Wasser^α − 1). Kein festes Modell passt auf jedes Substrat. Deshalb ist α einstellbar, und der Sensor lässt sich mit Messpunkten kalibrieren:

1. Probe mit bekanntem Volumen entnehmen (z. B. Stechzylinder 100 ml) und den angezeigten Messwert notieren – in der App „Messpunkt erfassen“.
2. Probe wiegen, trocknen (105 °C bis zur Gewichtskonstanz), wieder wiegen. Vol.-% = Gewichtsverlust in g / Volumen in ml × 100.
3. Den Wert zum Messpunkt eintragen.

Ein Punkt legt die Trockenpermittivität fest (die Kurve geht durch den Punkt). Ab zwei Punkten, die mindestens 5 Vol.-% auseinanderliegen, wird zusätzlich α angepasst (Suche 0,20 … 1,00, kleinste Fehlerquadrate). Liegt ein Punkt über der Porosität der Voreinstellung, wandert die Obergrenze mit. Mit Punkten rechnet auch „Mineralboden“ nach dem Potenzgesetz statt nach Topp. Laut Datenblatt erreicht der SMT100 ab Werk ±3 % (mineralische Böden) und mit materialspezifischer Kalibrierung ±1 %.

Grenzen, nach Auskunft des Herstellers:

- **Temperatur**: Der SMT100 kompensiert die Temperatur nicht. Die Korrektur `tc` gilt für freies Wasser; an das Substrat gebundenes Wasser (viel davon in Torf und Kokos) verhält sich anders, eine allgemeine Kompensation gibt es nicht. Im Zweifel `tc=0`.
- **Leitfähigkeit**: Düngelösung mit 2–4 mS/cm erhöht die gemessene Permittivität merklich, der Sensor korrigiert das nicht, die Firmware auch nicht. Mit der eigenen Nährlösung kalibrieren.
- **Einbau**: Das Messfeld reicht bis etwa 1 Liter. Gefäß oder Substratblock mindestens 1 Liter, mindestens 5 cm Substrat rund um den Sensor; kleine Steinwollwürfel sind zu klein. Keine Luftspalte; grobes Material (Kokos-Chips, Blähton) verfälscht. Sensor waagerecht und hochkant einbauen, das schwarze Gehäuse mit dem Temperaturfühler mit ins Substrat, kein Kabelstoß unter der Oberfläche. Bei Frost gibt es keine gültige Feuchte.

## 5. Matter (`/jm`, nur Matter-Variante der Firmware)

Die Matter-Variante stellt bereits jede Station als Water Valve, Programme als On/Off Plug-in Unit und Bodenfeuchtesensoren als Humidity Sensor bereit. Neue Optionen, gesetzt mit `GET /jm?pw=...&stn=0|1&flow=0|1&irr=0|1` und nach einem Neustart wirksam:

| Option | Bedeutung |
|---|---|
| `stn=1` | Stationen als On/Off Plug-in Unit statt Water Valve, für Steuerzentralen, die den Gerätetyp Water Valve nicht anzeigen |
| `flow=1` | zusätzlicher Flow-Sensor-Endpunkt (Flow Measurement in 0,1 m³/h, berechnet aus dem Durchflusssensor; setzt Liter als Durchflusseinheit voraus) |
| `irr=1` | zusätzlicher Endpunkt mit dem Matter-1.5-Gerätetyp Irrigation System (0x0040); Water-Valve- und Flow-Sensor-Endpunkte hängen als Teile daran. Nicht zusammen mit `stn=1`. |

Der Matter-1.5-Gerätetyp Soil Sensor wird noch nicht angeboten: Das esp-matter in den aktuellen Build-Bibliotheken kennt den Soil-Measurement-Cluster nicht. Jede Option belegt einen der 15 dynamischen Endpunkte.
