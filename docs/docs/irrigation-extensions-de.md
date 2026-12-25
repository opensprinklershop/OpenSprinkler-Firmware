# Leckerkennung, Durchfluss-Statistik, Substrat-Sensor und Matter

Die **Wasserbilanz** und **Crop Steering** haben eigene Seiten: [Wasserbilanz je Zone](water-balance-de.md) und [Crop Steering](crop-steering-de.md). Diese Seite beschreibt die übrigen Erweiterungen von 2.4.0(231) und die technischen Einzelheiten des Substratfeuchte-Sensors.

Ab Firmware 2.4.0(231), **ESP32 (OpenSprinkler Pro) und OSPi/Linux**. Auf dem ESP8266 (OS 3.x) gibt es davon nur die Wassermenge im Stationslog.

Alle Funktionen sind **aus, bis sie eingerichtet werden**. Ein Update behält Programme, Optionen und Logs; ohne Konfiguration verhält sich der Controller wie bisher. Die Konfiguration liegt in `irrig.json`, der Stand der Wasserbilanz in `irrigst.dat`.

!!! note "Versionen"
    **Firmware:** ab 2.4.0(231). **App:** Die unten gezeigten Seiten kommen mit der App-Version, die auf 2.4.236 folgt. Die Menüeinträge erscheinen nur, wenn der Controller die Funktionen unterstützt. Auf einem ESP32-C5 (OpenSprinkler Pro) getestet; OSPi wurde nur übersetzt.

## Bedienung in der App

- **Hauptfunktionen** (Seitenmenü → **Erweitert** → *Hauptfunktionen*): Hier werden *Zonen und Programme*, *Crop Steering*, *Wasserbilanz* und *Sensoren* ausgewählt. Die Auswahl schaltet Wasserbilanz bzw. Crop Steering im Controller ein oder aus und legt fest, was die Startseite zeigt; Wasserbilanz und Crop Steering werden von der Startseite aus geöffnet.
- **Ohne Zusammenfassung starten** (Seite *Hauptfunktionen*, sichtbar bei gewählten *Zonen und Programme* und *Sensoren und Monitoring*): Die App öffnet direkt die Stationsseite mit Zonen, Programmen, Sensoren und Monitoren statt der Zusammenfassung. Solange keine Auswahl gespeichert ist, also auch nach einem Upgrade von einer Firmware ohne Hauptfunktionen, sind beide Funktionen und diese Option eingeschaltet. Eine früher gespeicherte Auswahl aus genau diesen beiden Funktionen startet ebenfalls direkt; mit weiteren Funktionen bleibt die Zusammenfassung die Startseite, bis die Option eingeschaltet wird. Bei zusätzlich aktivem Crop Steering oder aktiver Wasserbilanz bleibt die Zusammenfassung über das Seitenmenü erreichbar.
- **Leckage-Erkennung**: Seitenmenü → **Erweitert** → *Leckage-Erkennung*.
- **Wasserverbrauch je Kreis**: Menü unten rechts auf der Startseite.
- **Crop Steering einrichten**: von der Crop-Steering-Seite aus (*Tische und Phasen einrichten*); nur bei Firmware ohne Crop-Steering-Seite steht der Eintrag im Seitenmenü.

Die Bildschirmfotos zeigen die deutsche Oberfläche.

| Seite | Ansicht |
|---|---|
| **Leckage-Erkennung**: aktueller Zustand, Schwellen, Verzögerungen, Aktionen | ![Leckage-Erkennung](assets/screenshots/pro/de/irrigation-leak.png){ .mobile-screenshot } |
| Alarm mit **Quittieren** (Beispielanzeige) | ![Leckalarm](assets/screenshots/pro/de/irrigation-leak-alarm.png){ .mobile-screenshot } |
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

Tägliche Bodenwasserbilanz nach FAO-56 je Zone; Programme mit Wetteranpassung lassen eine verwaltete Zone aus, solange das Defizit unter der Schwelle liegt, und füllen es sonst genau auf. Anleitung, Richtwerte, Rechenbeispiel und API: **[Wasserbilanz je Zone](water-balance-de.md)**.

## 4. Crop Steering (`/cg`)

Bewässerung nach Substratfeuchte (VWC) in den Phasen P1 Sättigung, P2 Erhaltung und Dryback, mit Strategie (vegetativ/generativ), Eingriffen, Tagesverlauf und 7-Tage-Historie. Anleitung, Sensor-Assistent und API: **[Crop Steering](crop-steering-de.md)**.

## Substrat-Feuchte aus der Permittivität (Sensortyp 70) { #substrate-moisture-sensor-type-70 }

Bedienung, Substrate, Kalibrierung und Einbau aus Anwendersicht: [Crop Steering, Abschnitt 6](crop-steering-de.md#substrate-sensor). Hier die Schlüssel und das Modell.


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

### Mischmodell, Kalibrierung und Grenzen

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
