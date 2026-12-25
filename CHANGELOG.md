# Changelog

All notable changes to the OpenSprinkler Firmware are documented in this file.  
Format follows [Keep a Changelog](https://keepachangelog.com/en/1.0.0/).  
Versions: `<FW_VERSION>.<FW_MINOR>` — e.g. `2.4.0 (187)` means `OS_FW_VERSION=240`, `OS_FW_MINOR=187`.

---

## [2.4.0(232)] — veröffentlicht 2026-12-25

### Added
- **Zugangsschlüssel je Person, `/ka` `/kc` `/kd` (ESP32, abschaltbar mit `-D OS_ACCESS_KEYS_DISABLE`)**: Zusätzlich zum Gerätepasswort bis zu 8 Schlüssel (`osk-…`) mit Bezeichnung und Rolle (1 Lesen, 2 Steuern, 3 Steuern + Firmware), einzeln löschbar, z. B. für Händler, Gärtner oder Familie. Schlüssel werden wie ein Passwort eingegeben (`pw=md5(key)`), das Gerät speichert nur einen gesalzenen Hash. Verwalten darf nur das Gerätepasswort; `/jo` meldet die Rolle der Anmeldung als `akr`. `/fs` sowie die Abfrage von `/wb` `/lk` `/cg` brauchen Lesen, Änderungen daran Steuern. Details: `docs/as_api_docs/access_keys.md`.
- **Ethernet-Modul mit CH390 (WCH CH390H/D)**: Die Firmware erkennt das zum W5500 pinkompatible CH390-Modul beim Start an seiner Chip-ID (nur lesend, vor der W5500-Erkennung) und nutzt es ohne Einstellung; W5500 und ENC28J60 laufen unverändert. OS 3.x (ESP8266): eigener Rohtreiber unter `LwipIntfDev` (`eth_ch390.cpp`, Polling, 10 MHz), das Netif wird nur bei erkanntem Chip angelegt und kostet sonst kein RAM. OS 4 Pro (ESP32-C5): Espressif-`esp_eth`-Treiber in `lib/ch390` am geteilten `SPI2_HOST`, eingebunden über `CH390Interface`. Beide Treiber heilen sich selbst (Empfangspfad-Reset, MAC-Neuinitialisierung mit Mindestabstand, kein Controller-Neustart); `/db` meldet `isCH390` und die Zähler `ch_*`. Übernommen aus der Upstream-Firmware 2.2.1(7). Anzeige beim Start: `[ch390]`. Details: `docs/as_api_docs/ethernet_ch390.md`.
- **Hauptfunktionen: „Ohne Zusammenfassung starten“ (mitgelieferte Oberfläche)**: Mit „Zonen und Programme“ und „Sensoren und Monitoring“ öffnet die Oberfläche direkt die Stationsseite statt der Zusammenfassung. Nach dem Upgrade ist das voreingestellt, wenn keine Auswahl oder genau diese beiden Funktionen gespeichert sind; mit Crop Steering oder Wasserbilanz bleibt die Zusammenfassung. Umschalten im Seitenmenü unter „Hauptfunktionen“.

### Changed
- **Schnellere API-Antworten auf dem ESP32-C5 (Lesecache für Konfigurationsdateien)**: `sopts.dat`, `stns.dat`, `stns2.dat`, `stns3.dat` und `prog.dat` liegen nach dem ersten Zugriff im PSRAM (`utils.cpp`); bisher kostete jeder einzelne Lesezugriff auf den externen Flash rund 45 ms, je Option, Station, Programm und Passwortprüfung. Schreibzugriffe gehen weiter sofort in die Datei und aktualisieren die Kopie. Gemessen am Testgerät: `/ja` 1,7–2,7 s → 0,12 s, `/jp` 0,77 s → 0,012 s, `/jn` 0,42 s → 0,011 s, `/jc` 0,56–0,79 s → 0,06–0,34 s. Alle Plattformen mit LittleFS: das überflüssige `exists()` vor jedem Öffnen entfällt.
- **Schnellerer HTTPS-Aufbau auf dem ESP32-C5**: Der Schlüsselaustausch läuft über P-256/P-384 (Hardware-Beschleuniger) statt X25519 (Software), auch für Browser, die zuerst X25519 anbieten: neue Verbindung im Mittel 140 ms statt 427 ms, wiederaufgenommen 112 ms statt 567 ms. TLS 1.3 und 1.2 bleiben unverändert verfügbar; Clients, die ausschließlich X25519 können, werden abgewiesen. Änderung in der OTF-Bibliothek (`Esp32LocalServer.cpp`).
- **Startseite nennt den Build (`fwm`)**: `/` gibt neben `ver` auch `fwm` aus, der Lader der Oberfläche spart damit die `/jo`-Abfrage.

### Fixed
- **RS485-Sensoren behielten bei Ausfall ihren letzten Wert**: Antwortete ein Sensor oder Modul am RS485-Bus nicht mehr (I²C-RS485-Board, alter Truebner-Adapter, USB-RS485 am OSPi), blieb der letzte Messwert dauerhaft gültig. *Failsafe nach (s)* der Monitore griff nie, eine gerade eingeschaltete Zone (z. B. Heizung) lief weiter. Ein erfolgloser Abruf zählt jetzt als Fehlversuch; nach `ftol` Fehlversuchen in Folge (Standard 3, Wiederholung nach etwa 60 s) gilt der Sensor als ungültig. Monitore ohne Failsafe (0) halten ihren Zustand wie bisher.
- **Netzwerkprüfung konnte ausfallen**: Die Prüfung alle 601 s wurde über `curr_time % 601 == 0` ausgelöst und fiel aus, wenn ein Schleifendurchlauf genau diese Sekunde übersprang (langsame HTTP-Anfragen, blockiertes SPI). Ein toter Ethernet-Link (IP 0.0.0.0) blieb dann unbemerkt, Treiber-Neustart und Netzwerk-Reboot griffen erst spät oder nie. Jetzt zeitbasiert über `millis()` (`last_netcheck_ms`), unabhängig von NTP-Sprüngen.
- **Kein Netzwerk-Reboot bei Ethernet ohne Adresse (0.0.0.0)**: Nach verlorenem DHCP-Lease konnte das Gateway noch gesetzt sein, während die Schnittstelle 0.0.0.0 hatte. Die Prüfung lief dann in den Ping-Pfad, der Ping ließ sich nicht starten, und dieser Pfad zählte nur hoch, ohne je `safe_reboot` zu setzen (Gerät blieb im Feldtest über 60 min offline). Jetzt gilt eine fehlende eigene Adresse auf Ethernet als Verbindungsverlust (W5500-Recovery, Reboot nach 3 Prüfungen), und auf Ethernet führen auch 3 nicht startbare Pings zum Reboot. `network_fails` (3-Bit-Feld) läuft nicht mehr über.
- **Oberfläche auf dem Gerät ließ sich nicht installieren („Signature download failed (403)“)**: Der Webserver sperrte `ui.tar` und die Signatur. Serverseitig behoben, wirkt auch für 2.4.0(231).

## [2.4.0(231)] — veröffentlicht 2026-12-15

### Added
- **Wasserbilanz je Zone (FAO-56), `/wb` (ESP32, OSPi)**: Tägliche Bodenwasserbilanz der Wurzelzone je Zone (`irrigation_ext.cpp`, Rechenkern `irrigation_logic.cpp`): Defizit + ET0 × Kc − wirksamer Niederschlag − Beregnungsgabe, begrenzt auf 0..TAW. ET0 kommt von einem Sensor (z. B. Wetterdienst ETO, Typ 109), ersatzweise aus Tagesminimum/-maximum eines Temperatursensors nach Hargreaves-Samani (Breitengrad aus dem Standort) oder aus einem Standardwert; Niederschlag von einem Sensor (Tagesmaximum) oder per `/wb?et0=&rain=`. Die Beregnungsgabe ist Laufzeit × Niederschlagsrate oder, mit Fläche und Durchflusssensor, gemessene Menge / Fläche. Ein zugeordneter Bodenfeuchtesensor (VWC, z. B. SMT100) korrigiert das Defizit mit einstellbarem Gewicht. Programme mit Wetteranpassung lassen eine verwaltete Zone aus, solange das Defizit unter MAD × TAW liegt, sonst läuft sie Defizit / (Rate × Wirkungsgrad), höchstens `max` % der programmierten Zeit; die prozentuale Skalierung entfällt für diese Zonen. Stand in `irrigst.dat`, Tagesabschluss um Mitternacht Ortszeit. Die am Tag gesammelten bzw. eingespeisten Werte (ET0, Regen, Temperaturspanne) überstehen einen Neustart.
- **Leckerkennung mit Schwellwerten, `/lk` (ESP32, OSPi)**: Leerlauf-Schwellwert (Menge/min bei geschlossenen Ventilen) mit Wartezeit nach dem Schließen und Messfenster, ersetzt bei Nutzung die bisherige Ein-Impuls-Prüfung „Rohrbruch“; Abweichung vom gelernten Stationsdurchfluss (`favg`) nach oben/unten in Prozent mit Verzögerung nach dem Öffnen (Standard 180 s) und Haltezeit. Meldung über die vorhandenen Ereignisse „Rohrbruch“ und „Durchflussalarm“ (MQTT, E-Mail, IFTTT, App), MQTT-Payload mit `flow_rate` bzw. `learned`/`deviation`. Aktionen: Zone schließen, alles stoppen (Master schließt mit), Sperre bis zur Quittierung (`/lk?clr=1`). Ein Lauf mit Alarm geht nicht in den gelernten Durchfluss ein.
- **Wassermenge je Stationslauf im Log, Summen über `/fs`**: Stationseinträge (`/jl`) haben bei Durchflusssensor ein sechstes Feld mit der gemessenen Menge des Laufs (alle Plattformen), die MQTT-Nachricht `station/<n>` enthält `volume`. `/fs?hist=n` bzw. `start=`/`end=` summiert Läufe, Laufzeit, Menge und mittleren Durchfluss je Station (ESP32, OSPi); ältere Einträge ohne Mengenfeld werden aus Rate × Laufzeit geschätzt (`est`).
- **Crop Steering nach VWC/EC, `/cg` (ESP32, OSPi)**: Je Zone ein Tagesfenster mit Sättigungsphase (Shots bis Ziel-VWC), Erhaltungsphase (Shot unter Erhaltungsschwelle) und Dryback außerhalb des Fensters; Shot-Größe, Pause, Tageshöchstzahl, optional EC-Grenze mit Shot-Vergrößerung. Ohne gültigen Messwert kein Shot. Läufe erscheinen mit Programmnummer 253.
- **Substrat-Feuchte aus der Permittivität, Sensortyp 70 (alle Plattformen)**: Der VWC-Wert des SMT100 ist ab Werk für Mineralböden kalibriert (Topp) und zeigt in Substraten im feuchten Bereich viel zu wenig (Kokos bei ε = 35: 61 % statt 48 %). Der neue Sensortyp rechnet die Permittivität eines SMT100 im Permittivitäts-Modus (`psn`) nach dem CRIM-Mischmodell in den Wassergehalt des gewählten Substrats um (`sub`: Torf, Kokos, Rinde, Perlite, Steinwolle, Living Soil, Grow-Erde, Blumenerde, Sand, Bims, Blähton, Mineralboden/Werkskalibrierung oder benutzerdefiniert mit gemessener Trocken-Permittivität `edry` und Porosität `por`), mit temperaturabhängiger Wasser-Permittivität aus einem optionalen Temperatursensor (`tsn`). Ergebnis in %, nutzbar für Crop Steering, Wasserbilanz, Monitore und Programmanpassungen. Registerwerte (ε × 100, I²C-/USB-Adapter) werden erkannt. Rechenkern `substrate_model.h`, Klasse `sensor_substrate.cpp`, Tests `tests/test_substrate_model.cpp` (`make test`). App: Sensoreditor mit Substrat- und Sensorauswahl.
- **Substrat-Feuchte: Exponent, Kalibrierpunkte, Temperaturkorrektur abschaltbar (Sensortyp 70)**: Nach Hinweisen des Sensorherstellers ist der Exponent α des Mischmodells je Sensor einstellbar (`alpha`, 0,5 = CRIM wie bisher, 0,33 = Looyenga), und der Sensor lässt sich mit bis zu 6 Messpunkten kalibrieren (`cal`, Messwert gegen gravimetrisch bestimmte Feuchte): ein Punkt legt die Trockenpermittivität fest, ab zwei Punkten mit mindestens 5 Vol.-% Abstand wird auch α angepasst. Die Temperaturkorrektur der Wasser-Permittivität ist abschaltbar (`tc`), weil sie nur für freies Wasser gilt; bestehende Sensoren rechnen unverändert, die App legt neue ohne Korrektur an. `/sl` zeigt die verwendeten Werte (`fa`, `fed`, `fn`). Der Einfluss der Leitfähigkeit (EC) wird nicht korrigiert.
- **Matter: Ausweichdarstellung, Flow Sensor, Irrigation System**: `/jm?stn=1` stellt Stationen als On/Off Plug-in Unit statt Water Valve dar (für Zentralen ohne Water-Valve-Unterstützung), `flow=1` ergänzt einen Flow-Sensor-Endpunkt, `irr=1` einen Endpunkt mit dem Matter-1.5-Gerätetyp Irrigation System (0x0040), an dem Ventile und Flow Sensor als Teile hängen. Alle drei sind aus und wirken nach einem Neustart. Soil Sensor (0x0045) fehlt, weil das esp-matter der Build-Bibliotheken den Soil-Measurement-Cluster nicht kennt.
- **Crop Steering als Betriebsmodus: Strategie, Eingriffe, Tagesverlauf (`/cg`, ESP32, OSPi)**: Je Zone eine Strategie (keine/vegetativ/generativ) mit Zielband für den Dryback über Nacht in % des Tageshöchstwerts (`str`, `dbl`, `dbh`); der Dryback der letzten Nacht wird zu Beginn von P1 festgestellt und gegen das Band bewertet (`ndb`, `dbr`). Die Strategie verschiebt keine P2-Parameter. Eingriffe je Zone: Shot jetzt (`sid`+`shot=1`), Pausieren bis zu einer Uhrzeit und Fortsetzen (`pause`), Zum Ziel auffüllen mit Obergrenze `fmax` (`fill`); abgelehnte Eingriffe nennen den Grund (`act.r`). Neu abrufbar mit `sid`+`trace=1`: VWC-Werte des Tages im 5-Minuten-Raster, Shot-Liste mit VWC vorher/nachher und gemessener Menge sowie Dryback und mittlere EC der letzten 7 Tage. Shots des Tages, Pause und 7-Tage-Verlauf überstehen jetzt einen Neustart (`irrigcs.dat`); der Tagesverlauf liegt im RAM (rund 1,1 KB je Zone, höchstens 16 Zonen). Bestehende Konfigurationen bleiben gültig, ab Werk ist alles aus. Die App erhält dazu eine Crop-Steering-Hauptseite, die als Startseite gewählt werden kann.
- **App-Seiten und Gerätetest zu Wasserbilanz, Leckerkennung, Crop Steering und Verbrauch**: Die App erhält die Seiten *Wasserbilanz*, *Leckage-Erkennung*, *Crop Steering* und *Wasserverbrauch je Kreis*, die Mengen-Spalte im Protokoll nutzt das neue Feld, der Matter-Dialog zeigt die drei Gerätetyp-Optionen (OpenSprinkler-App PR 7, noch nicht verteilt). Anleitung mit Bildschirmfotos: `docs/docs/irrigation-extensions-de.md` / `irrigation-extensions.md`. Geprüft auf einem ESP32-C5 (Zigbee- und Matter-Variante); Leckalarm mit echtem Durchfluss, Matter-Kopplung und OSPi sind ungeprüft.
- **Tests der Rechenlogik**: `tests/test_irrigation_logic.cpp` (`make test`) prüft ET0 gegen die FAO-56-Beispiele 8, 18 und 20, die Bilanz, die Leck-Entscheidung und den Crop-Steering-Automaten auf dem Entwicklungsrechner. Anleitung: `docs/docs/irrigation-extensions.md` / `-de.md`.
- **Wasserquellen-Umschaltung per Monitor (SET MASTER, Typ 5)**: Neuer Monitor-Typ, der die Stationsbindungen von Master 1 bzw. 2 auf den jeweils anderen Master umleitet, solange ein Quell-Monitor aktiv ist (z. B. Zisterne unter 10 % → Stadtwasserventil statt Zisternenpumpe). Die Umschaltung erfolgt sofort, auch mitten im Lauf; der Ziel-Master läuft mit seinen eigenen Vor-/Nachlaufzeiten, Stationsattribute bleiben unverändert. Ohne SET-MASTER-Monitor ist die Master-Steuerung unverändert (`OpenSprinkler::bound_to_master()`, volatiles `master_redirect`). `/mc` Parameter `master` (1|2), `/ml` Felder `monitor`/`master`, `/mt` listet `SET MASTER`, `/jc` meldet `masrd`; MCP `configure_monitor` kennt `master`. App: Monitor-Editor, Statuszeile „Wasserquelle umgeschaltet“. Test in `test_monitors.py` Schritt 8.
- **Web-UI auf dem Gerät (ESP32-C5, OSPi)**: Die App-Oberfläche wird als signiertes Paket (`ui.tar`, ECDSA P-256, `tools/mkuipack.py`, Schlüssel `ui-update-signing.pem`) auf dem Controller gespeichert (`/ui/<Version>/`, externer 16-MB-Flash des OS4 Pro bzw. `<data dir>/ui/` auf dem OSPi) und vom Controller selbst ausgeliefert (`ui_local.cpp`). Dateien liegen vorkomprimiert und werden mit `Content-Encoding: gzip` und `immutable`-Caching gestreamt; die Module sind zu einer `bundle.js` zusammengefasst. Eine lokale UI wird nur ausgeliefert, wenn ihre Version exakt der Firmware entspricht; sonst greift die externe URL. Installation läuft nach `/ui/.new` mit SHA-256 und Signaturprüfung und wird atomar umbenannt; Pakete ohne gültige Signatur werden verworfen. Die externe UI bleibt der Normalfall, weil sie schneller lädt; die Gerätekopie ist der Rückfall für Offline- und Inselbetrieb: Die Startseite lädt den externen Loader mit Fehlerbehandlung und Wächter und wechselt per `/?ui=local` auf die Gerätekopie, wenn er fehlschlägt oder nach `uifb` Sekunden (Standard 6, 0 = nur bei Fehler) nicht gelaufen ist; `/?ui=ext` erzwingt extern. Neue Optionen `uisr` (UI-Quelle: 0 extern, Gerät bei Offline; 1 immer Gerät; 2 nur extern) und `uifb` (Wartezeit in Sekunden); beim ersten Start bleibt eine selbst gesetzte `jsp`-URL „nur extern“, die Standard-URL bekommt den Offline-Rückfall. Neue Endpoints `/ul` (Status, `install=1[&url=]`, `remove=1`, `check=1`), `/uf` (Upload eines Pakets auf Port 8080, ESP32) und `/ui/*`; `/jo` liefert `uiv`, `uia`, `uist`. Der tägliche Manifest-Check und das Ende der OTA-Phase 2 installieren das zur Firmware passende Paket (`upgrade/archive/v<fw>_<minor>/ui.tar`, Manifest-Felder `ui_url`, `ui_version`, `ui_size`, `ui_sha256`, `ui_sig`; `fw.sh release` baut und signiert es). Es bleiben höchstens zwei Versionen liegen (aktive + vorherige für Rollback und zweiten OTA-Slot).
- **`/su`-Seite**: Auswahl Gerät/externer Server, Ausfall-Fallback, Installations-/Entfernen-Buttons mit Fortschritt (`/ul`), `hasher.js` wird jetzt von der Firmware selbst ausgeliefert (`/js/hasher.js`), damit die Seite auch ohne Internet funktioniert (bisher fest von `ui.opensprinkler.com`).

- **RS485-Adresse eines einzelnen Truebner-Sensors ändern, `/sa` mit `from`**: Bisher ging die neue Adresse immer an die Rundruf-Adresse 253, der jeder Truebner-Sensor am Bus folgt; hingen mehrere am Bus, bekamen alle dieselbe Adresse. Mit dem neuen Parameter `from` (aktuelle Adresse) ändert nur dieser eine Sensor seine Adresse, die anderen dürfen angeschlossen bleiben. Ohne `from` bleibt es beim Rundruf. Unterstützt an der I2C-RS485- und der USB-RS485-Schnittstelle. Mit `find=1` liest `/sa` die gespeicherte Adresse eines Sensors (per Rundruf bei unbekannter Adresse oder gezielt, um zu prüfen, ob eine Adresse belegt ist). Grundlage für den Sensor-Assistenten der App.

### Changed
- **Zigbee-Sendeleistung 12 dBm (OpenSprinkler Pro, CE)**: Koordinator und Endgerät senden auf IEEE 802.15.4 mit 12 dBm statt 20 dBm (`OS_ZB_TX_POWER_DBM` in `defines.h`). Mit dieser Einstellung hat VDE die Funkprüfung nach EN 300 328 durchgeführt (Bericht 348067-TL7-1, EIRP 7,0 dBm); nur sie ist von der EU-Konformitätserklärung OSPRO-EU-001 erfasst. Die Reichweite zu den Zigbee-Geräten sinkt etwas, die Richtung Gerät → Controller bleibt unverändert.

### Fixed
- **RS485-Adresse setzen scheiterte mit „Bus belegt“ (I2C-RS485)**: Solange ein anderer Sensor am Bus gelesen wurde, brach `/sa` nach 2 s ab, weil das Warten im HTTP-Aufruf die Lesung nie zu Ende kommen ließ. Der Aufruf übernimmt den Bus jetzt und der unterbrochene Sensor liest danach neu. Außerdem bekam ein gerade eingeschalteter Sensor nur 10 ms Anlaufzeit statt einer Sekunde. Geht das Echo des Sensors verloren, fragt die Firmware die neue Adresse ab und meldet eine erfolgte Änderung nicht mehr als Fehler. Beim Rundruf antwortet der Sensor mit seiner gespeicherten Adresse im ersten Byte; diese Antwort wird jetzt als Erfolg erkannt.
- **App: Menüpunkt „Wasserverbrauch je Kreis“ doppelt**: stand im Seitenmenü und im Schnellmenü; jetzt nur noch im Seitenmenü bei den anderen Bewässerungsseiten.
- **Crop Steering schoss nach jedem Neustart sofort**: Der Zustand liegt nur im RAM, daher gab jede Zone direkt nach dem Start einen Shot, ohne die Pause `gap` abzuwarten; bei einer Neustart-Schleife wäre im Takt der Neustarts gegossen worden. Nach dem Start wartet jede Zone jetzt zuerst `gap` ab.
- **Hauptschleife hing bei langen JSON-Parametern (alle Plattformen)**: `strReplace()` zählte mit einem 8-Bit-Index; bei Texten ab 256 Zeichen lief die Schleife endlos, das Gerät antwortete nicht mehr auf HTTP und startete über den Loop-Guard neu. Betroffen waren alle Aufrufe mit `urlDecodeAndUnescape()` bzw. `strReplaceQuoteBackslash()`, etwa das Speichern der App-Konfiguration und die neuen `json`-Parameter von `/wb`, `/lk`, `/cg`. Gefunden beim Gerätetest der Wasserbilanz mit fünf Zonen.
- **OpenThings Cloud nicht erreichbar bei unvollständiger gespeicherter Konfiguration**: Enthielt die gespeicherte OTC-Konfiguration keinen `port` oder keinen `server` (z. B. nur `{"en":1,"token":"…"}`), ergab `parse_otc_config()` Port 0 bzw. einen leeren Servernamen, und das Gerät erreichte das Relay nie. Fehlende oder ungültige Werte fallen jetzt auf den Standardserver und -port zurück.
- **Hauptschleife minutenlang blockiert durch die Wochen-/Monatsverdichtung der Sensorlogs (ESP8266)**: `calc_sensorlogs()` holte alle offenen 6-h- bzw. 48-h-Blöcke in einem Stück nach, las das Quell-Log für jeden Block und jeden Sensor neu (je Block eine binäre Suche) und ermittelte für jeden geschriebenen Datensatz zweimal den freien Platz über `LittleFS.info()` (~150 ms, ganzes Dateisystem). Leere Blöcke (Gerät aus, Log-Lücke) wurden bei jedem Aufruf erneut durchsucht, weil kein Datensatz entstand. Nach dem Start (direkt nach „Check Weather…“) stand die Schleife dadurch auf dem Bench-OS-3.2 mit 11.000 Logeinträgen über 45 s, HTTP antwortete nicht. Jetzt: ein Lesedurchlauf pro Block für alle Sensoren, Leseposition und Fortschritt im RAM, leere Bereiche werden übersprungen, Datensätze eines Blocks in einem Append, Zeitbudget mit Pause beim Aufholen; `diskFree()` nutzt auf dem ESP8266 denselben Belegungs-Cache wie der ESP32 (`fs_free_bytes()`). Ergebnis auf .174: ein Block 0,2–2 s statt 1,7–6 s, Aufholen ohne HTTP-Ausfall, Wochenwerte identisch nachgerechnet. Anlass: Neustart-Schleife eines OS 3.3 mit W5500 kurz nach „Check Weather…“.
- **Sensor-Historie reichte bei vollem Dateisystem nur eine Stunde zurück (v. a. ESP8266)**: Das stündliche Sichern der Sensor-Konfiguration (und das Sichern nach jedem Lesen eines Impuls-Wasserzählers) rief `ensureConfigSpace()` auf; bei weniger als 32 KB frei verwarf das im letzten Schritt auch die laufenden Log-Ringe, zuerst das Standard-Log. Auf einem vollen 2-MB-Dateisystem eines OS 3.x begann die Historie dadurch jede Stunde neu, die Diagramme zeigten trotz „letzte 48h“ nur etwa eine Stunde. Routine-Speicherungen (`sensor_save_routine()`) kürzen jetzt nur noch die inaktiven Halbringe; die laufenden Ringe werden nur noch bei einer echten Konfigurationsänderung oder Wiederherstellung geopfert. Das atomare Speichern behält bei Platzmangel die bisherige Konfigurationsdatei. Anlass: Ticket DT3-LDN-X6ZV.

### Changed
- **Platz-Reserve für die Sensorlogs**: Auf großen Dateisystemen (externer Flash ≥ 8 MB, OSPi) lassen die Log-Ringe jetzt 6 MB frei (`ensureLogSpace()`, `LOG_SPACE_FLOOR_LARGE`); unterhalb werden erst die inaktiven Halbringe (Monat, Woche, Standard), dann der aktive Ring des betroffenen Logs verworfen. Bisher wuchsen die Logs ohne Untergrenze bis der Flash voll war (Bench-Gerät: 13,9 von 16 MB).

## [2.4.0(230)] — veröffentlicht 2026-11-01

### Added
- **Gardena smart system: Einrichtung nur mit Application Key und Secret, gemeinsamer Cache, Ventile auch auf OSPi**: Der Gardena-Client (`sensor_gardena.cpp`) authentifiziert sich jetzt per OAuth `client_credentials` mit Application Key und Application Secret aus dem Husqvarna Developer Portal, genau wie ioBroker/Home Assistant; der Browser-Login-Assistent mit Refresh-Token bleibt als Alternative (der von Husqvarna rotierte Refresh-Token wird jetzt zurückgeschrieben). Das Access-Token liegt nur noch im RAM und wird 5 Minuten vor Ablauf erneuert; bisher wurde es in den 320-Byte-Optionsslot geschrieben, dabei abgeschnitten und die Konfiguration damit ungültig („Zugangsdaten weg“, Ticket 4QU-39X-1SNH). Alle Gardena-Sensoren und -Stationen teilen sich eine zwischengespeicherte Geräteliste: höchstens ein Standort-Abruf pro `poll` Sekunden (Standard 30 min, min. 5 min, Option `poll`), die Standort-ID wird einmal ermittelt und gespeichert, Fehler lösen exponentiellen Backoff aus (5 min bis 1 h, bei HTTP 429 1 h), die Sensoren liefern währenddessen die letzten gültigen Werte (bis 6 h). Damit bleibt eine Installation mit mehreren Sensoren weit unter dem Husqvarna-Wochenlimit (700–1000 Anfragen pro Application, Sperre 24 h). Der Stationstyp „Gardena“ (Water Control/Irrigation Control) schaltet jetzt auch auf dem OSPi; die Laufzeit wird auf volle Minuten gerundet. `/ga` liefert das Secret nicht mehr zurück (nur `has_secret`), `/co?gardena=` mischt die Felder in die gespeicherte Konfiguration (fehlende Felder bleiben erhalten, `reset:1` löscht), `/gl` liefert Diagnose (`token`, `requests`, `http`, `cache_age`, `poll`, `fails`, `error`; `refresh=1` erzwingt einen Abruf, `locations=1` listet die Standorte) (Ticket P7H-B89-Q79Q).
- **Wassermenge des laufenden Zyklus in der Statuszeile**: `/jc` liefert bei Durchflusssensor zusätzlich `flcrun`, die Impulse seit Beginn des aktuellen Bewässerungszyklus (genau der Wert, den der nächste Durchfluss-Logeintrag schreibt; 0 im Leerlauf). Die App zeigt daraus neben dem Durchfluss „Volumen: x L“ an; bei kurzen Läufen innerhalb eines langen Zyklus war bisher nur die Momentanrate (meist 0 L/min) sichtbar (Ticket DE1-PA5-PDDV).

### Fixed
- **Wasserzähler-Sensor (Impulse, Typ 97) verlor nach einem Stromausfall die Impulse seit der letzten Ablesung**: Der Impulszähler lag nur im RAM und wurde bisher nur vor einem Software-Neustart gesichert. Ein Stromausfall oder eine nächtliche Zeitschaltuhr zwischen Ablesung und Morgen löschte alles, was seit der Ablesung gezählt war; bei einer 24-h-Ablesung um 01:06 und Abschaltung um 04:45 fehlte täglich der Nachtlauf, der Tageswert lag unter dem Durchfluss-Log, an Tagen ohne Nachtlauf stimmte er exakt. Der Zählerstand wird jetzt zusätzlich am Ende jedes Bewässerungszyklus (beim Schreiben des Durchfluss-Logeintrags) und nach jeder Ablesung des Sensors in `flowcnt.dat` gesichert und beim Start wieder geladen; nach einem Stromausfall fehlen nur noch Impulse nach dem letzten Sicherungspunkt. Der Sensor behält dabei seine gespeicherte Basis (`nativedata`) statt bei 0 anzufangen (Ticket 8V1-8LT-M81W).
- **Verbrauchssensoren: gleiche Messwerte wurden nicht protokolliert**: Der Sensorlog schreibt einen Eintrag nur bei geändertem Wert (Schwelle 0,01) oder nach mehr als 24 h. Für Verbrauchseinheiten (L/gal pro Intervall) ist das falsch: Zwei gleiche Tageswerte sind zweimal diese Menge; der zweite fehlte im Log und damit in den Wochen-/Monatssummen (`calc_sensorlogs`). Verbrauchswerte größer 0 werden jetzt immer protokolliert, Pegelsensoren wie bisher nur bei Änderung (Ticket M9W-TM2-3S17).
- **NTP-Abgleich ohne Antwort alle 5 s wiederholt**: Scheiterte der Abgleich (z. B. UDP 123 durch Router/Firewall blockiert), versuchte `perform_ntp_sync()` es ohne Ende alle 5 s mit bis zu drei Servern, rund 50.000 Anfragen am Tag an den öffentlichen Pool und jedes Mal bis zu 6 s blockierte Hauptschleife. Der Abstand verdoppelt sich jetzt nach jedem Fehlschlag von 5 s bis höchstens 10 min und springt nach einem erfolgreichen Abgleich zurück (Ticket PVS-7BB-J63B).
- **Absturz beim Speichern eines kopierten Sensors (ESP8266)**: `/sr` (Sensor sofort lesen) führte die Abfrage synchron im HTTP-Handler aus; bei HTTP-/Cloud-Sensoren lief der komplette Client auf dem OTF-/WebSocket-Stack und riss den ESP8266 in einen Watchdog-Neustart, der in der Diagnose als „Einschalten“ erschien, alle Sensoren blieben danach bis zur nächsten Ablesung ungültig. `/sr` terminiert die Ablesung jetzt nur noch für den nächsten Durchlauf der Hauptschleife und antwortet mit `status -5` (ausstehend) (Tickets 8V1-8LT-M81W, JE4-T69-22RQ).
- **Neustartgrund „Einschalten“ bei Abstürzen**: Die Firmware setzt den gespeicherten Grund beim Start vorsorglich auf „Einschalten“; nach einer Exception oder einem Watchdog stand deshalb „Einschalten“ in der Diagnose. Fehlt ein aufgezeichneter Grund, wird jetzt der Reset-Grund des SoC ausgewertet: neue Codes 13 Absturz (Exception/Panic), 14 Watchdog, 15 Brownout (ESP32), 16 Software-Neustart ohne Grund; die App zeigt sie an (Ticket 8V1-8LT-M81W).
- **`file_read_block()` hinter dem Dateiende**: Ein fehlgeschlagenes `seek()` ließ die Position bei 0, der Aufruf lieferte stillschweigend den ersten Block der Datei. Bei einer `sopts.dat` aus einem älteren Build mit weniger Slots erschien so der Passwort-Hash (Slot 0) als Slot 15 in `/ub`, auch mit genulltem Puffer. Lesen hinter dem Dateiende liefert jetzt 0 Byte (Ticket YXH-BU6-G5P6).
- **Gardena-Sensoren lieferten nie Werte**: Beim Übernehmen der Gardena-Antwort stand `attrs["soilHumidity"]["value"] | nullptr`; in ArduinoJson 7 ergibt `| nullptr` immer null, die Feuchte- und Temperaturwerte kamen also nie bei den Sensoren an (lila markiert, 0 %). Die Werte werden jetzt direkt übernommen (Ticket P7H-B89-Q79Q).
- **Durchfluss 0 L/min bei kurzen Stationsläufen**: Die Stationsmessung ignoriert die ersten 90 s eines Laufs (Rohrfüllung, Verhalten aus der Original-Firmware) und braucht danach zwei Impulse; Läufe unter etwa zwei Minuten, wie sie bei wetterbedingt verkürzten Programmen üblich sind, ergaben immer 0. Liefert das Fenster weniger als zwei Impulse, wird die Rate jetzt aus allen Impulsen des Laufs gebildet (leicht erhöht durch die Füllphase, statt 0) (Ticket 6RM-3W9-ATH4).
- **W5500-SPI auf dem ESP8266 mit 20 statt 40 MHz**: Der Adapter sitzt auf einem Steckverbinder ohne Terminierung; 40 MHz lagen für die Leitungsführung an der Grenze (Ticket JE4-T69-22RQ).
- **Programmverweise in Monitoren und Programmanpassungen beim Verschieben/Löschen**: Monitore (`prog`) und Sensor-Programmanpassungen speichern die Programmnummer. Beim Verschieben nach oben (`/up`), Löschen (`/dp`, auch Run-once-Programme nach dem Lauf) und „alle löschen“ wurden die Nummern bisher nicht mitgezogen, der Monitor startete oder stoppte danach ein anderes Programm (`replace_pid()` existierte, wurde aber nie aufgerufen). `ProgramData::del()/moveup()/eraseall()` rufen jetzt `sensors_program_deleted()/_swapped()/_erased()`; ein gelöschtes Programm wird im Monitor auf „keins“ gesetzt (Ticket DE1-PA5-PDDV).
- **Sensorwerte nach Neustart „ungültig“**: `sensor_load()` setzte beim Start alle Sensoren auf ungültig; ein Sensor mit 24-h-Leseintervall (Tageswasserzähler) blieb damit nach jedem Neustart bis zur nächsten Ablesung lila markiert, Monitore sahen keinen Wert. Sensoren mit gespeicherter Ablesung starten jetzt gültig, die Fehlertoleranz entscheidet weiterhin über den Verfall (Ticket 8V1-8LT-M81W).
- **Startzeitpunkt nach Stromausfall**: `powerup_lasttime` wurde vor dem ersten NTP-Abgleich aus der RTC übernommen; auf OS 3.x bleibt die RTC bei einem Stromausfall stehen, die Diagnose zeigte daher die Ausschalt- statt der Einschaltzeit und die Boot-Verzögerungen liefen zu früh ab. Der erste NTP-Abgleich verschiebt den Startzeitpunkt um die Korrektur (Ticket 8V1-8LT-M81W).
- **Wasserzähler (Impuls) nach Stromausfall**: Der Neustart wird jetzt am Zeitstempel erkannt (`powerup_lasttime` nach der letzten Ablesung) statt nur am kleineren Zählerstand; ein Tag mit mehr Wasser als der Vortag lieferte sonst nach einem täglichen Stromzyklus einen zu kleinen Wert. Nach jeder erfolgreichen Ablesung wird die Sensorkonfiguration gespeichert, damit das Abfrageraster (`last`) und die Zählerbasis einen Stromausfall vor der nächsten stündlichen Sicherung überleben (Ticket 8V1-8LT-M81W).
- **`/dl` mit überlangem `day`-Parameter setzte das Gerät zurück**: `make_logfile_name()` parkte den Namen in den letzten 10 Bytes von `tmp_buffer`; ab 310 Zeichen lief die Kopie über das Pufferende. Der Handler akzeptiert nur noch `all` oder bis zu 8 Ziffern, der Helfer kürzt auf 9 Zeichen (Ticket YXH-BU6-G5P6, Finding 8).
- **W5500-Ethernet-Hänger auf OpenSprinkler 3.x (ESP8266)**: Der W5500 des Ethernet-Adapters blieb sporadisch in einem Zustand hängen, in dem die Link-LED leuchtet, aber keine Frames mehr gesendet oder empfangen werden (Router sieht keine ARP-Antworten, Gerät zeigt weiter seine IP). Weil die RESET-Leitung des Moduls nicht an einen GPIO geführt ist, half auch ein Neustart nicht: `eth.begin()` löst nur den MR-Software-Reset aus, der die PHY unberührt lässt, DHCP endete danach in 169.254.x.x. Neu (`eth_w5500.cpp`): Die PHY wird per SPI über `PHYCFGR` zurückgesetzt (Power-down-Zyklus, damit der Switch den Link fallen sieht, dann Auto-Negotiation), Socket 0 wird im MACRAW-Modus neu geöffnet und ein Gratuitous ARP gesendet. Das passiert einmal beim Start der Ethernet-Verbindung und im Netzwerk-Check, sobald der Gateway-Ping fehlschlägt oder der Link verloren geht; der Neustart nach drei Fehlschlägen bleibt als letzte Stufe. Der Netzwerk-Check läuft auf Ethernet jetzt auch während eines laufenden Programms (ein dauerhaft geplanter Kreis hatte ihn bisher komplett unterdrückt), der Neustart wartet weiterhin auf Leerlauf. Auf dem ESP32-C5 (ESP-IDF-Treiber mit eigener Task und Timeouts, PHY-Reset beim Treiberstart) gibt es dasselbe Verhalten ohne Neustart über `esp_eth_stop()`/`esp_eth_start()`, das die PHY per Autonegotiation-Restart zurücksetzt und DHCP neu anstößt. `/jc` liefert die Anzahl der Wiederherstellungen seit dem Start als `ethrst`; `/cv?ethrst=1` stößt die Wiederherstellung manuell an (ESP8266; die Antwort geht vor dem Reset raus, `item` = Link-Status davor). Dazu ersetzt eine gepatchte Kopie des Core-Treibers (`lib/lwIP_w5500`) die Version aus dem ESP8266-Core: `setSn_CR()` und `sendFrame()` warteten unbegrenzt auf das Kommandoregister bzw. SENDOK, was bei fehlendem PHY-Link (Kabel gezogen, PHY-Hänger) jede lwIP-Sendung in einen Soft-WDT-Reset laufen ließ, direkt nach `begin()` sogar in eine Boot-Schleife. Jetzt verwirft `sendFrame()` Frames ohne Link sofort, alle Warteschleifen sind auf 20 bis 50 ms begrenzt. Auf dem Benchgerät (OS 3.2, W5500) überlebt die Firmware 5 bzw. 10 s PHY-Power-down bei laufendem System ohne Neustart (Debug-Trigger `/cv?ethpd=<ms>`) (Tickets JE4-T69-22RQ, 6RM-3W9-ATH4).

### Security
Die Punkte in diesem Abschnitt gehen auf den Bericht von Zach (github.com/zstinnett, Ticket YXH-BU6-G5P6) zurück, danke dafür.

Hinweis zum Update von 229 auf 230: Das Online-Update von Build 229 lädt noch ungeprüft über HTTP; dieses eine Update bitte aus einem vertrauenswürdigen Netz anstoßen. Ab 230 ist jedes weitere ESP8266-Update signiert.

- **ESP8266 Online-Update: signierte Firmware**: Das Online-Update auf dem ESP8266 lädt Manifest und Binary über Klartext-HTTP (BearSSL kann die Serverkette auf dem RAM-knappen ESP8266 nicht prüfen); bisher wurde dabei nur die vom selben Server gelieferte `x-MD5`-Prüfsumme verglichen, die SHA-256 aus dem Manifest wurde gar nicht ausgewertet. Release-Binaries für den ESP8266 tragen jetzt eine RSA-2048/SHA-256-Signatur im Format des ESP8266-Arduino-Cores (`fw.sh` signiert beim Kopieren ins Upgrade-Verzeichnis, Schlüssel `ESP8266_SIGNING_KEY` in `.env`). Der Updater installiert den öffentlichen Schlüssel (`online_update_pubkey.h`) als `BearSSL::SigningVerifier`, prüft zusätzlich die SHA-256 aus dem Manifest über den gesamten Download und verwirft Images, die nicht beide Prüfungen bestehen. Manuelle Uploads über `/update` und serielles Flashen bleiben unverändert möglich. `fw.sh` verweigert die Veröffentlichung unsignierter ESP8266-Binaries (Ticket YXH-BU6-G5P6).
- **Login-Sperre auf allen Plattformen**: Die Brute-Force-Sperre (5 Fehlversuche in 5 Minuten sperren die API für 30 s) gilt jetzt auch auf ESP8266 und OSPi, nicht nur in EN18031-Builds, und schützt neben den HTTP-Endpunkten auch `/update` und die MCP-Authentifizierung (`pw`, `X-OS-Password`, Bearer). Die Option „Passwort ignorieren“ bleibt außerhalb von EN18031-Builds wählbar (Ticket YXH-BU6-G5P6).
- **CORS nur noch für bekannte Oberflächen (Finding 3)**: `Access-Control-Allow-Origin: *` auf jeder Antwort erlaubte jeder im Browser des Besitzers geöffneten Webseite, API-Antworten zu lesen. Der Header wird jetzt nur noch für `*.opensprinklershop.de`, `*.opensprinkler.com`, `localhost`/`127.0.0.1` und den Host der konfigurierten UI-Quelle (`jsp`) gesetzt (`Vary: Origin`); die vom Gerät selbst ausgelieferte Seite braucht keinen CORS-Header. Der Upload-Server (`/update`, Port 8080) behält den Wildcard, da er nur mit Passwort schreibt und nichts Lesbares liefert.
- **Login-Sperre pro Quelladresse**: Die Sperre nach fünf Fehlversuchen gilt jetzt je Client-IP (Tabelle mit 8 Einträgen; Cloud-Relay, MCP und `/update` teilen sich den Eintrag „unbekannt“), damit ein Gerät im LAN den Besitzer nicht dauerhaft aussperren kann. Dazu reicht das OpenThings-Framework die Peer-Adresse (`Request::getRemoteIP()`, auf OSPi per `getpeername`) an die Handler durch.
- **`/db` nur noch mit Passwort (Finding 9)**: Build-Datum, Heap, IP- und WLAN-Details werden ohne gültiges `pw` nicht mehr ausgegeben; `fw.sh`, die App und der externe MCP-Server senden das Passwort bereits.
- **UI-/Wetter-URL geprüft (Finding 6)**: `/cu` akzeptiert für `jsp` und `wsp` nur noch `http(s)://`-URLs ohne Anführungszeichen, spitze Klammern, Leer- und Steuerzeichen (sonst `result 17`), da der Wert unmaskiert in das `<script src>` der Geräteseite eingesetzt wird.
- **Geheimnisse, zweite Runde (Finding 5)**: `/jc`/`/ja` maskieren jetzt auch den Wetter-API-Schlüssel (`wto.key`); `/ub` lässt den IFTTT-Schlüssel weg und maskiert Wetter-Schlüssel, MQTT-/E-Mail-Passwort, FYTA-Token und Gardena-Secret/Refresh-Token je Slot, der OTC-Token bleibt (er ist ohne das Gerätepasswort wertlos und wird für die Wiederherstellung gebraucht). `/ub` nullt den Lesepuffer vor jedem Slot: Bei einer älteren, kürzeren `sopts.dat` lieferte ein Slot hinter dem Dateiende den vorherigen Heap-Inhalt, bei einem Tester war das der Passwort-Hash in Slot 15.
- **Upload-Server (`/update`, Port 8080) mit derselben CORS-Allowlist** wie die API (`Origin` wird per `collectHeaders` erfasst).
- **Optionale SHA-256-Prüfung beim manuellen Upload**: `/update` nimmt ein Formularfeld `sha256` (64 Hex-Zeichen) entgegen, berechnet den Digest über den Stream und verwirft das Image vor der Aktivierung bei Abweichung (`result 64`, `item sha256`). Ohne Feld bleibt der Upload wie bisher.
- **Keine gespeicherten Geheimnisse mehr in der API (Finding 5)**: `/jc` liefert MQTT- und E-Mail-Passwort sowie InfluxDB-Token (`/ig`) als `********` und den IFTTT-Schlüssel nur noch als gesetzt/leer; schickt die App die Maske zurück, bleibt der gespeicherte Wert erhalten, ein neuer Wert ersetzt ihn. `/ub` enthält weder den Passwort-Hash noch das WLAN-Passwort mehr (beides ist über die API ohnehin nicht wiederherstellbar). Der OTC-Token bleibt, er ist der Fernzugriffsschlüssel des Besitzers.
- **Stationsnamen in der App escaped (Finding 7)**: Dashboard, Statuszeile und Master-Auswahl zeigen Stationsnamen HTML-escaped an.
- **Build kompilierte eine veraltete Kopie des OpenThings-Frameworks**: `lib_deps = file://…` ließ PlatformIO die Bibliothek nach `.pio/libdeps` kopieren und die Kopie (Stand März) weiterverwenden; Änderungen im Checkout kamen nie in die Binaries, darunter das Content-Length-Limit der Beta vom 13.10. Jetzt `symlink://…`, die Kopien wurden gelöscht.
- **Anfragegröße begrenzt (OpenThings-Framework)**: Der HTTP-Server reservierte für jeden Request-Body einen Heap-Puffer in Höhe der angegebenen `Content-Length` ohne Obergrenze; eine unauthentifizierte Anfrage mit ~24 KB Content-Length ließ den ESP8266 mangels Heap neu starten. Bodies über `OTF_MAX_BODY_LENGTH` (ESP8266 8 KB, sonst 64 KB) werden mit 413 abgewiesen, ein fehlgeschlagenes `new` mit 503 statt Absturz (Ticket YXH-BU6-G5P6, Finding 10).

---

## [2.4.0(229)] — veröffentlicht 2026-10-08

### Added
- **Fehlertoleranz für Sensorabrufe (`ftol`)**: Ein fehlgeschlagener Abruf macht einen Sensor nicht mehr sofort ungültig. Hält der Sensor gültige Daten, bleiben Wert und Zeitstempel erhalten, der Abruf wird nach etwa 60 s wiederholt, und erst nach `ftol` aufeinanderfolgenden Fehlversuchen (Standard 3, 0 = sofort wie bisher, max. 20) gilt der Sensor als ungültig. Das Feld wird mit der Sensorkonfiguration gespeichert (`/sc`), die Sensorliste liefert zusätzlich `fails` (laufende Fehlversuche). Monitore bleiben davon unberührt, sie werten weiterhin nur gültige Daten aus (Tickets UMN-VJU-EVE4, QRH-T17-TBNL).
- **`/jc`-Feld `eth`** (ESP8266/ESP32): 1 bei aktiver Ethernet-Verbindung, sonst 0. Die App zeigt damit die Verbindungsart in der Systemdiagnose und blendet die bei LAN veraltete WLAN-Signalstärke aus (Ticket QRH-T17-TBNL).
- **Loop-Stall-Guard (ESP32)**: Ein Timer überwacht einen Heartbeat der Hauptschleife (`loop_guard.cpp`). Steht die Schleife 60 s, wird eine Diagnose (Task-Zustand, PC/RA, Stack-Adressen für `addr2line`, Halter des HTTP-Mutex) auch im Release-Build über die serielle Schnittstelle ausgegeben; nach 5 Minuten startet der Controller mit neuer Neustart-Ursache `REBOOT_CAUSE_LOOP_STALL` (12) neu, statt mit möglicherweise offenen Ventilen stehen zu bleiben.
- **DNS-Negativcache (ESP32)**: Ein fehlgeschlagener Hostname-Lookup wird 60 s gemerkt, damit ein toter DNS-Server nicht jede weitere HTTP-Anfrage erneut für die komplette lwIP-Retry-Sequenz (bis ~20 s) blockiert. `send_http_request()` wiederholt die Auflösung nicht mehr im `connect()`.

### Changed
- **Remote-Monitore (`MONITOR_REMOTE`)**: Abfrage nur noch alle 10 s statt jede Sekunde; bei Fehlern exponentieller Backoff 30 s → 10 min, Reset beim Anlegen/Ändern/Löschen des Monitors. Auf dem ESP32 läuft die Abfrage zusätzlich asynchron im HTTP-Task, das Ergebnis wird im nächsten Durchlauf von `check_monitors()` übernommen. Bisher blockierte ein Remote-Monitor auf eine nicht mehr erreichbare IP die Hauptschleife für den vollen Connect-Timeout (~2,5 s pro Poll) und legte Web-UI, OTC-Verbindung, Wetterabruf und OTA-Download lahm ("30 s nach dem Neustart geht nichts mehr").
- **Wetter-Sensoren (ESP32)**: `sensor_weather.cpp` holt die Wetterdaten über `send_http_request_async()`; der Zustand wird im Callback aktualisiert. Fehlgeschlagene Abrufe werden nach 5 Minuten wiederholt, ohne die zuletzt gültigen Werte zu verwerfen; eine Antwort, die nach 40 s nicht eingetroffen ist, zählt als Fehlschlag.
- **IPv6-RDNSS (ESP32)**: lwIP ersetzt DNS-Slot 0 (den per DHCP erhaltenen IPv4-Server) durch die RDNSS-Adresse aus IPv6 Router Advertisements; WLAN-Geräte ohne routbare IPv6-Adresse scheiterten dann bei jedem Lookup (`wtreason=11`). `os_ensure_ipv4_dns_server()` setzt den IPv4-Server alle 5 s und vor jedem Lookup zurück und behält den IPv6-Eintrag als Backup.

### Fixed
- **Gerätegehostete Seite ohne Zeichensatz**: Der HTML-Header der Startseite (`/`) trägt jetzt `charset=utf-8`. Die von ui.opensprinklershop.de nachgeladenen Skripte übernehmen die Kodierung des Dokuments; ohne Angabe wurden Nicht-ASCII-Zeichen in Texten der Oberfläche (z. B. „…“ in „Loading program adjustments…“) als „â€¦“ dargestellt (Ticket GAP-EMX-DMY3).
- **Wasserzähler (Impuls, Typ 97) liefert nach Neustart 0**: Der Impulszähler beginnt nach jedem Neustart bei 0, der Sensor behandelte das wie "keine Daten" und meldete im ersten Intervall danach 0 L; bei 24-h-Abfrage war damit jeder Tag mit einem Neustart verloren. Jetzt zählt er nach einem Neustart ab 0 weiter, nur die Impulse zwischen letzter Abfrage und Neustart fehlen. Außerdem wird das Abfrageraster über den Neustart hinweg beibehalten (bisher wurde Sekunden nach dem Start gelesen und das Raster verschoben) (Ticket 8V1-8LT-M81W).
- **Remote-Monitore auf OSPi**: Die Antwort wird über den Callback aus dem transienten Puffer gelesen statt aus `ether_buffer`.

## [2.4.0(228)] — veröffentlicht 2026-09-14

### Added
- **Sensor-API (kompatibel zur offiziellen Firmware 2.2.1(5))**: Die "Expanded Sensor"-Endpunkte `/jsn`, `/csn`, `/dsn`, `/jsd`, `/jsl`, `/dsl` und `/jpa` sowie `snadj` in `/cp`/`/jp` und `usa` in `/mp` werden als Fassade über den vorhandenen Sensorspeicher bereitgestellt (`sensor_compat.cpp`). Die offizielle OpenSprinkler-App und Drittanbieter-Clients arbeiten damit unverändert; `/ja` liefert zusätzlich `sensors`.
- **Neue Sensortypen**: Analog stückweise-linear (Typ 12), Onboard-Digitaleingang SN1/SN2 (Typ 56), Gruppen MEDIAN (1004) und RANGE (1005) sowie der Programm-Anpassungstyp PIECEWISE (5). Alle Sensoren unterstützen jetzt lineare Skalierung/Offset und Min/Max-Clamping.
- **Zigbee-Batteriemeldung**: Standard-ZCL-Schlafgeräte (Third Reality, Sonoff, Aqara, ...) werden nach dem Beitritt an den Power-Configuration-Cluster gebunden, Reporting wird konfiguriert und der Ladestand initial gelesen (zweiter Leseversuch nach 45 s).
- **Zigbee-Binding**: Der Koordinator bindet Sensor-Cluster gestaffelt und setzt für Schlafgeräte ein Standard-Reporting-Intervall von 15 Minuten.
- **Beta-Kanal**: `fw.sh release beta` baut alle Varianten in ein getrenntes Beta-Verzeichnis inkl. eigenem Manifest/Katalog und deployt es nach IONOS.
- **MCP**: Der eingebettete `/mcp`-Server streamt große Antworten (`get_weather_data`, `get_sensor_values`, `get_sensor_chart_data`) mit vorab berechneter Content-Length statt sie dreifach im RAM zu halten. Der externe Node.js-MCP-Server (`tools/mcp-server`) benennt fehlende plattformspezifische Endpunkte (Zigbee/BLE/RainMaker/IEEE 802.15.4 auf ESP8266/OSPi) jetzt im Fehlertext.
- **`/db`** meldet auf dem ESP8266 zusätzlich `iram_free` und `arp_size`.

### Changed
- **Zigbee-Stationssteuerung**: Pro Station ist nur noch ein Befehl unterwegs; ein Retry oder ein Richtungswechsel (EIN→AUS) ersetzt den noch nicht gesendeten Befehl statt sich dahinter einzureihen. Globaler Mindestabstand zwischen Tuya-Sendungen, sofortiger Versand, sobald ein Schlafgerät wach ist (eigener Frame empfangen), und Discovery-Verkehr konkurriert nicht mehr mit Stationsbefehlen um den Poll-Slot. Behebt "EIN klappt, AUS springt zurück, dann nichts mehr" bei GIEX/Tuya-Batterieventilen.
- **Zigbee-Laufzeit-Rolle**: Logische Geräte kennen aus der Gerätedatenbank, welcher Tuya-DP die EIN-Dauer entgegennimmt; das Ventil schließt dann selbst, auch wenn der AUS-Befehl verloren geht.
- **Zigbee-Koordinator**: MAC-Transaktionspersistenz bleibt beim 802.15.4-Standard (7,68 s); längere Werte erschöpften den ZBOSS-Pufferpool. Keepalive-Methode und Standard-End-Device-Timeout sind konfigurierbar.
- **ESP8266-Speicher**: Statischer DRAM-Bedarf von 51,6 KB auf 43,3 KB gesenkt (PROGMEM-Migration von Strings/Tabellen, MQTT- und Debug-Puffer im IRAM-Heap, `std::map` statt `unordered_map`, keine Switch-Lookup-Tabellen). Freier Heap im Leerlauf steigt von ~13 KB auf ~25 KB. Der eingebettete `/mcp`-Server ist auf dem ESP8266 deaktiviert (`DISABLE_MCP`, antwortet 404); der externe Node.js-MCP-Server bleibt nutzbar.
- **ESP8266 ARP**: Gratuitous ARP wird nur noch auf aktiven Schnittstellen mit IPv4-Adresse gesendet (bisher auch auf abgeschalteten WiFi-netifs mit 0.0.0.0 bzw. vor DHCP-Abschluss auf dem W5500).
- **E-Mail-Versand**: Puffer werden transient auf dem Heap angelegt und früh freigegeben (ESP8266: ~965 B dauerhaftes DRAM gespart); ESP32 blockiert den Versand bei knappem internem Heap nicht mehr hart.
- **InfluxDB**: Client ohne externes Submodul neu implementiert; Fehler beim Schreiben behoben.
- **RS485/I2C (SC16IS752)**: Sensorlogik refaktoriert; FYTA- und Gardena-Anbindung angepasst.
- **Backup**: `/ja`-ähnliche Konfigurationssicherung als Blob für die App; String-Optionen werden gestreamt, damit der kleine ESP8266-Ether-Puffer nicht überläuft.
- **Bibliotheken**: ArduinoJson auf 7.4.3; `OSPinger.h`, `EMailSender` und AES-Software-Fallback entfernt, ESP8266 nutzt `esp8266-ping`.
- **OTA**: OTA-Passwort wird nur während eines Uploads auf dem Heap gehalten; im AP-Modus ist nur die einfache API-Tabelle (ohne MCP/Zigbee-Handler) erreichbar.

### Fixed
- **Sensoren**: Nullzeiger-Prüfungen in der Sensorverarbeitung ergänzt.
- **OSPi**: Kompilierfehler und RS485-USB-Initialisierung behoben.
- **BLE**: Name/Hersteller/Modell aus Advertisements werden vor der JSON-Ausgabe escaped.
- **Externer MCP-Server**: `get_monitor_log` brach mit "require is not defined" ab (ESM-Build).
- **Build**: Versehentlich gelöschte Python-Build-Skripte (`fix_linker.py`, `pre_build_sdkconfig.py`, ...) wiederhergestellt.

## [2.4.0(227)] — veröffentlicht 2026-08-22

### Added
- **OTF/Netzwerk**: Unterstützung für TLS-Verschlüsselung bei Cloud-Verbindungen (OTC) über Port 443 hinzugefügt und Push-URL aktualisiert.
- **Stationsnamen**: Stationsnamen (Zonen) können nun Leerzeichen enthalten, da ein historischer Fehler bei der Verarbeitung behoben ist.

### Changed
- **RS485-Sensoren**: Verbesserte Bus-Zuteilung und zuverlässigere Erkennung des SC16IS752-Chips. Bei erfolgreicher Adressänderung wird die konfigurierte ID jetzt gespeichert.
- **OTA/Zigbee**: Während eines Firmware-Uploads werden Hintergrunddienste nun bei allen Verbindungstypen pausiert, um Ressourcen zu schonen; konsumierte Zigbee-Report-Slots werden freigegeben.
- **OTA/Speicher**: Der OTA-Update-Prozess für ESP8266 wurde überarbeitet, um Stack-Overflows und Out-of-Memory-Fehler (OOM) zu vermeiden. ACME- und BLE-Puffer auf ESP32 wurden in den PSRAM verlagert, um internen Speicher zu sparen.
- **Zigbee**: Bei allen Tuya-Befehlen wird nun standardmäßig eine Bestätigungsantwort (Default Response) gesendet, um Netzwerk-Flutungen durch wiederholte Anfragen der Endgeräte zu verhindern. Zudem werden "Active/MCU"-Reports jetzt unterstützt.
- **Monitore**: Periodische Sensor-Aufgaben und die Auswertung von Monitoren wurden an den Anfang der Leseschleife verschoben, was zu einer schnelleren und korrekteren Verarbeitung führt.

### Fixed
- **Monitore**: Initialisierungsfehler (Init Bug) bei den Monitoren behoben.
- **App/UI (Geräte-Fallback)**: Behebt einen schwarzen Bildschirm bzw. ein Einfrieren beim Zurückkehren aus der Analog-Sensor-Konfiguration unter Android.

## [2.4.0(226)] — veröffentlicht 2026-08-15

### Added
- **Vollständiges Zigbee-Toolset im MCP-Server**: Der MCP-Server (`tools/mcp-server`) bietet nun ein komplettes Set an Zigbee-Werkzeugen, mit denen KI-Assistenten die am Gateway angebundenen Zigbee-Geräte abfragen und verwalten können (u. a. Geräteliste, Pairing/Join und logische Geräte).

### Changed
- **Speicheroptimierung (DRAM/Stack) durch dynamische Sensor-Eigenschaften und transiente Puffer**: Sensor-Eigenschaften werden nun bedarfsgerecht dynamisch verwaltet, und zahlreiche zuvor statisch reservierte Puffer (u. a. für Sensor-, E-Mail- und Konfigurationsverarbeitung) werden nur noch temporär (transient) alloziert. Das senkt den dauerhaften DRAM- und Stack-Verbrauch spürbar und verschafft besonders den RAM-knappen Boards (ESP32-C5, ESP8266) mehr freien Speicher im laufenden Betrieb.
- **Entprelltes Speichern (Debounce)**: Häufige Konfigurationsschreibvorgänge werden zusammengefasst, um Flash-Schreiblast und kurzzeitige Speicherspitzen zu reduzieren.
- **Zustandsloser InfluxDB-Writer**: Die InfluxDB-Anbindung wurde auf einen zustandslosen Writer umgestellt, der keine langlebigen Puffer mehr vorhält. Das reduziert den Speicherbedarf und macht die Datenübertragung robuster.
- **ESP8266-Heap-Optimierung**: Reduzierter Speicherbedarf auf dem ESP8266 sowie zusätzliche Heap-/Cont-Stack-Diagnose.
- **Zuverlässigeres Zigbee-Pairing**: Der Kopplungsvorgang am Zigbee-Gateway wurde robuster gestaltet.

### Fixed
- **Monitor-Min/Max-Prüfung korrigiert**: Die Schwellenwertauswertung von Min-/Max-Monitoren war fehlerhaft und wurde korrigiert.
- **Monitor-Zonen-Reaktivierung korrigiert**: Eine zeitgesteuerte Monitor-Aktion, die eine Zone erneut aktivieren soll, greift nun wieder zuverlässig.
- **Backup/Restore: Speichermangel (OOM) behoben**: Das Wiederherstellen großer Konfigurationen scheiterte auf RAM-knappen Geräten an Speichermangel; dank der transienten Pufferverwaltung läuft der Restore nun mit deutlich geringerem Spitzenspeicher durch.

---

## [2.4.0(225)] — veröffentlicht 2026-08-13

### Added
- **Detaillierte Wetter-Diagnosegründe (`wtreason`) inkl. DNS-Vorabprüfung**: Zusätzlich zum bisherigen `wt_errCode` liefert die Firmware jetzt einen zweiten Diagnosewert `wt_errReason` (Feld `"wtreason"`, ausgegeben in `/jc`, Matter- und Zigbee-Status), der bei **jedem** Fehlschlag gesetzt wird und erklärt, *warum* der Wetterdienst „Fehler" meldet: kein Netz, wenig Speicher, keine Wetter-URL konfiguriert, Verbindung fehlgeschlagen, Timeout, leere/keine Antwort, Serverfehler, veraltete Daten oder **DNS-Lookup fehlgeschlagen**. Vor dem Senden führt `GetWeather()` zusätzlich eine DNS-Vorabprüfung durch, um DNS-Probleme sauber von TLS-/Verbindungsfehlern zu unterscheiden. Die App zeigt den Grund im System-Diagnose-Bereich als Klartext an.
- **Persistente „Zuletzt gesehen"-Erfassung für Zigbee-Geräte**: Jedes Zigbee-Gerät führt nun einen Zeitstempel des letzten Kontakts mit, sodass die App zuverlässig erkennen kann, welche Geräte aktiv bzw. offline sind.
- **Ausgehende Benachrichtigungs-Drosselung (Offline-Backoff)**: Bei verbundenem lokalem Netz **ohne** Internet blockierten synchron gesendete Ereignisse (IFTTT, E-Mail, InfluxDB, Push-Weiterleitung) bisher den Hauptloop bei jedem Verbindungs-Timeout — nach einigen Stunden war das Gerät nicht mehr erreichbar und nur ein Reset half. Nach drei aufeinanderfolgenden Verbindungsfehlern pausiert die Firmware die internetgebundenen Kanäle jetzt für 5 Minuten; lokale Kanäle (MQTT-Broker) und das In-Memory-Benachrichtigungslog (`/nl`) bleiben unberührt, sodass die App nichts verpasst. Jeder erfolgreiche Sendevorgang hebt die Pause sofort wieder auf.

### Changed
- **Zigbee-Gateway: robustere und sparsamere Geräteerkennung**: Die Tuya-Geräteerkennung wurde optimiert (weniger redundante Abfragen, sinnvollere Standard-Freundlichnamen). Unidentifizierte Geräte werden zudem periodisch „aufgeweckt", damit schlafende Tuya-Endgeräte (z. B. GIEX-Ventile/-Timer) doch noch Hersteller/Modell melden und korrekt identifiziert werden.
- **Zigbee-Freundlichname bevorzugt die DB-Beschreibung**: Beim Auflösen des Anzeigenamens über die Geräte-Datenbank wird nun die Beschreibung (z. B. „GIEX GX03 2-Zonen-Bewässerungstimer") bevorzugt, statt eines generischen Hersteller-/Modellnamens.
- **influxdb-cpp-Submodul aktualisiert**.

### Fixed
- **WLAN-Reset im Matter-Modus verursachte Boot-Schleife**: Ein WLAN-Reset per Tastenkombination im Matter-Modus startete das Gerät in eine Endlos-Boot-Schleife, weil der Matter-/CHIP-Stack im reinen Access-Point-Modus initialisiert wurde (auf dem ESP32-C5 ein Absturz). Die Matter-Initialisierung wird im WiFi-AP-Modus jetzt übersprungen, sodass die AP-Konfigurationsseite („OSAP-…") normal erscheint.
- **Zigbee: Geräte-Verwechslung (Hersteller-/Modell-Kreuzkontamination) verhindert**: Antworten schlafender Tuya-Geräte auf Basic-Cluster-Abfragen ohne Quelladresse wurden teils dem falschen Gerät zugeordnet, sodass mehrere unterschiedliche Geräte denselben Hersteller-/Modellnamen erhielten. Die Zuordnung erfolgt jetzt anhand der eindeutigen IEEE-Adresse; es wird zudem kein Hersteller mehr „erfunden".
- **Zigbee: Puffer-Überlauf in Gerätelisten behoben (`/zg`, `/zd`, `/bd`, `/fy`)**: Große Listen (z. B. GX02 mit vielen logischen Geräten) überschritten den 8-KB-Ethernet-Puffer und wurden mitten im JSON abgeschnitten, worauf die App „Fehler beim Verbinden mit dem Gerät" meldete. Die Ausgabe wird nun während der Erzeugung strömend geleert (Flush je Eintrag).
- **Zigbee: doppelte Registrierung logischer Geräte bei Hintergrund-Lookups verhindert**.
- **Zigbee: Absturz/Endlos-Wiederholung bei Hintergrund-Datenbank-Lookups verhindert (baumelnde Geräte-Referenz)**: Ein gleichzeitiges Geräte-Announce während eines blockierenden HTTP-Lookups konnte den internen Gerätevektor umlagern und eine baumelnde Referenz hinterlassen — das Ergebnis wurde in freigegebenen Speicher geschrieben, wodurch das Gerät endlos neu abgefragt wurde. Der Lookup merkt sich jetzt die IEEE-Adresse und holt das Gerät nach dem Aufruf frisch.
- **Zigbee: große Datenbank-Antworten werden nicht mehr abgeschnitten**: Die Geräte-DB-Antwort für Geräte mit vielen Sensoren (z. B. GX03) überschritt 4 KB und wurde abgeschnitten, sodass der Name nicht aufgelöst werden konnte. Für Lookups steht nun ein größerer (PSRAM-)Antwortpuffer bereit.
- **E-Mail-Darstellung korrigiert (Thunderbird zeigte leere Mails)**: Eine fehlende Leerzeile vor der ersten MIME-Boundary sowie eine falsche Content-Transfer-Encoding-Deklaration führten dazu, dass strenge Clients (Thunderbird) den Nachrichtentext nicht anzeigten. Klartext-Benachrichtigungen werden nun als `text/plain` versendet (ohne HTML-Rahmen).
- **Nicht-Arduino-Build (OSPi/Linux) repariert**: Die `resolve_host`-Deklaration wird jetzt korrekt für Nicht-Arduino-Plattformen abgeschirmt, sodass die native Kompilierung wieder durchläuft.

---

## [2.4.0(224)] — veröffentlicht 2026-08-09

### Added
- **Programm-Ende-Benachrichtigungen**: Programme können nun ein Ende als eigenes Ereignis melden, damit die App und externe Kanäle den Abschluss eines Laufs sauber als eigenes Signal erhalten.
- **Firmwareseitige Push-Benachrichtigungen**: Die Firmware kann Push-Ereignisse jetzt direkt auslösen und mit den Push-Optionen konfigurieren; Benachrichtigungen bleiben auch dann im In-Memory-Log erhalten, wenn externe Kanäle deaktiviert sind.
- **Sensor-Log-Barriere (Anlagedatum als Zeitfilter)**: Jeder Sensor erhält beim **Neuanlegen** einen Zeitstempel (`log_barrier`, JSON-Feld `lb`) mit dem aktuellen Anlagedatum. Alle Log-Ausgaben (Sensor-Log-API `/so`, Trend-Berechnung) blenden Einträge aus, die **älter** als dieses Datum sind. Damit „erbt" ein neu angelegter Sensor, der eine zuvor freigegebene Sensor-Nummer wiederverwendet, **nicht** mehr die Log-Daten des gelöschten Vorgängers – ganz ohne den teuren, minutenlangen Flash-Rewrite, den ein physisches Löschen der Alt-Einträge auf dem W5500-geteilten SPI-Bus verursachte. Bestandssensoren ohne Datum (`lb=0`) bleiben **unbeschränkt** (alle Einträge sichtbar). Das Feld wird in Backup/Restore (`/sx` bzw. `/sc`) mitgeführt, sodass eine wiederhergestellte Konfiguration ihre Barriere behält. Eine UI-Darstellung ist nicht erforderlich.

### Changed
- **Konfigurations-Restore mit letzter Reserve**: `ensureConfigSpace()` trimmt bei Bedarf nicht nur die inaktiven, sondern als letzte Reserve auch die aktuellen Log-Ringe. Dadurch haben Konfigurationsdaten Vorrang vor regenerierbarer Log-Historie, wenn der Flash fast voll ist.
- **Manuelle Programmstarts übernehmen Wetter- und Sensoranpassungen korrekt**: Anpassungen werden jetzt einmal sauber auf den Lauf angewendet, statt sich über einzelne Stationen hinweg zu vervielfachen.
- **Wetter-Refresh und Cache robuster**: Sensor-Refreshs werden bei API-Aktualisierung sofort angestoßen, und Antwortdaten werden vor dem Caching geprüft, damit fehlerhafte Upstream-Antworten nicht als gültige Wetterdaten hängen bleiben.
- **Push-Weiterleitung mit besserer Diagnostik**: Die Weiterleitung meldet jetzt mehr Diagnoseinformationen und bleibt auch unter knappem Heap nutzbar, statt Ereignisse still zu verschlucken.

### Fixed
- **AI Assistant-Menüpunkt verschwindet jetzt vollständig, wenn der Assistent deaktiviert ist**: Der linke Menüeintrag wird an denselben Enable-Status wie der schwebende Button gekoppelt und bleibt bei `AI Assistant = Off` ausgeblendet, statt als tote Leiche im Seitenmenü zu stehen.
- **Restore auf (fast) vollem Flash: aktueller Log-Ring wird als letzte Reserve getrimmt**: `ensureConfigSpace()` gab bisher nur die **inaktive** Hälfte der Log-Ringe (`getlogfile2()`) frei. Füllte der **aktive** Ring allein die Partition (z. B. 12 „laute" Sensoren + viele Monitore), blieb der Speicher voll und das Wiederherstellen aller Sensoren scheiterte reproduzierbar mit „nicht genug Speicher" (nur 9 von 12 Sensoren angelegt). Reicht das Trimmen der Alt-Ringe nicht, werden nun als **letzte Reserve** auch die aktuellen Ringe verworfen – am wenigsten wertvolle zuerst (hochauflösender Std-Log vor Wochen- vor Monats-Aggregat), sodass Konfigurationsdaten Vorrang vor regenerierbarer Log-Historie haben. (UI-seitig werden beim Restore zudem die nicht mehr benötigten „Phantom"-Einträge **zuerst** gelöscht und die Backup-Einträge erst danach angelegt, damit auf einem vollen Gerät vor dem Neuanlegen Platz frei wird.)
- **Zeit-Monitor: `Bis`-Zeit ist jetzt exklusiv (sekundengenauer Übergang)**: Ein Zeitfenster wie `09:00–12:00` schaltet nun exakt um **12:00:00** ab (vorher lief es durch die ganze Minute bis 12:01:00). Da die interne Uhrzeit auf die Minute genau als `HHMM` verglichen wird, war die obere Grenze bisher inklusiv. Angrenzende Fenster (`…–17:00` / `17:00–…`) gehen dadurch **nahtlos** ineinander über – ohne Überlappung und ohne Lücke. Der bisherige Workaround mit `16:59`/`22:59` entfällt.
- **Monatliche Wasserstatistik bleibt über OTA-Backup/Restore erhalten**: Der `/ub`-App-Backup-Payload enthält jetzt auch die `mwater.dat`-Daten (Monatszähler + laufender Monat). Die Wiederherstellung über den OTA/App-Backup-Flow schreibt diese Daten nach `mwater.dat` zurück, damit jährliche Verbrauchsübersichten und Monatsstände nicht mehr bei einem Firmware-Update verschwinden.

---

## [2.4.0(223)] — veröffentlicht 2026-07-29

### Added
- **Monitor-Sichtbarkeit auf der Hauptseite (`show`, Ticket 305)**: Monitore haben nun – analog zu Sensoren – ein persistentes `show`-Flag. In der Monitor-Konfiguration (`/mc`, Parameter `show`) und in der Ausgabe (`"show"`) mitgeführt; Standard `1` (sichtbar, abwärtskompatibel). Damit lassen sich einzelne (auch aktive) Monitore aus der überladenen Hauptseiten-Anzeige ausblenden, ohne sie zu deaktivieren.
- **Pro-Sensor Mindest-Log-Intervall (`li`, Ticket 305)**: Neues Sensorfeld `log_interval` (Sekunden, `0` = aus). Ist es gesetzt, wird pro Sensor höchstens ein Log-Eintrag je `li` Sekunden geschrieben – auch bei ständigem Wertwechsel. Das begrenzt das Log-Volumen „lauter" Sensoren (z. B. ein Timer, der alle paar Minuten schaltet), die sonst den gemeinsamen, größenbegrenzten Log-Ring fluten. Der Tages-Heartbeat (>86400 s) bleibt unberührt.
- **HTTP-JSON-Filter: dynamischer Array-Index `[now±N]` (Ticket 305)**: Neben festen Indizes (`[3]`) versteht der Remote-JSON-Filter jetzt den Platzhalter `[now]`, `[now+N]` bzw. `[now-N]`. Er löst sich zur aktuellen lokalen Stunde des Tages (0–23) plus Offset auf, sodass stündliche Vorhersage-Arrays (z. B. Open-Meteo) relativ zur aktuellen Stunde adressiert werden können (z. B. `hourly|temperature_2m[now+1]`). Verfügbar auf ESP8266/ESP32/ESP32-C5 (Streaming-Parser).

### Changed
- **Robusteres Firmware-Update: Dienste vor dem Flashen anhalten (Ticket 305)**: Zu Beginn eines OTA-Uploads (STA-Modus, nicht ESP32-C5) wird der MQTT-Client jetzt via `OSMqtt::suspend()` angehalten (gibt auf dem ESP8266 ~7 KB Heap frei) und offene UDP-Sockets (NTP/mDNS) werden geschlossen. Zuvor konkurrierten diese Dienste um das WLAN-Funkmodul, wodurch der **erste** Upload-Versuch auf dem RAM-knappen ESP8266 hängenblieb und erst ein zweiter Anlauf erfolgreich war. Bei Abbruch oder Fehlschlag des Updates werden die Dienste wieder aufgenommen (ein erfolgreiches Update startet ohnehin neu).
- **W5500-Bring-up-Diagnose hinter `ETH_DIAG` gekapselt (ESP32-C5)**: Die Low-Level-SPI-Diagnose (`w5500_spi_diag`) wird nur noch kompiliert und ausgeführt, wenn `ETH_DIAG` definiert ist (standardmäßig aus). Im Normalbetrieb entfällt damit der zusätzliche SPI-Probe-Zugriff vor `eth.begin()`; das feste 100BASE-TX-Full-Duplex-Setup bleibt unverändert aktiv.

## [2.4.0(222)] — veröffentlicht 2026-07-29

### Added
- **Persistente Anzeigereihenfolge für Sensoren/Monitore/Programm-Anpassungen (`/od`, #295)**: Neuer Endpunkt `GET /od?t=<s|m|p>&o=<nr1,nr2,…>`, der die vom Nutzer festgelegte Sortierreihenfolge geräteseitig speichert (1-basierter `order`-Index je Eintrag) und den betroffenen Abschnitt genau einmal schreibt. Die Reihenfolge übersteht damit Reloads, Browser-/Gerätewechsel und Stromausfälle. Das neue Feld `order` wird in Sensor-, Monitor- und Programm-Anpassungs-JSON (`toJson`/`fromJson`) sowie in der Monitor-Konfigurationsausgabe (`"order"`) mitgeführt; `0` bedeutet „nicht gesetzt → Sortierung nach `nr`".

### Changed
- **E-Mail über ESMTP/EHLO statt HELO**: Der Versand nutzt jetzt `setEHLOCommand(true)`. `AUTH LOGIN` ist eine ESMTP-Erweiterung, die viele Provider (z. B. GMX, Zoho) nur nach `EHLO` anbieten und nach einem einfachen `HELO` ablehnen. Die mehrzeilige EHLO-Antwort wird korrekt anhand des `250 ` (Schluss) vs. `250-` (Fortsetzung) Indikators ausgewertet.
- **E-Mail-TLS-Speicherschwelle plattformabhängig**: Auf ESP32 wird der benötigte interne Heap für den TLS-Handshake von 16000 auf **10000 Bytes** gesenkt (identisch zur Wetter-/HTTPS-Schwelle), da mbedTLS nach Netzstart in den PSRAM umgeleitet wird; die 16000-Byte-Anforderung blockierte auf dem RAM-knappen ESP32-C5 während aktiver Bewässerung fälschlich den Mailversand. ESP8266 (BearSSL, kein PSRAM) behält weiterhin 16000 Bytes.
- **W5500-Ethernet-Bring-up robuster (ESP32-C5)**: Vor `eth.begin()` läuft nun eine Low-Level-SPI-Diagnose (`w5500_spi_diag`), die direkt über den geteilten `SPI2_HOST`-Bus die Chip-Identität (`VERSIONR`, erwartet `0x04`) und `PHYCFGR` liest, um „Chip antwortet nicht" (Power/CS/MISO/RESET-Verdrahtung) von „Chip lebt, aber PHY-Link down" (Kabel/Magnetics/PHY) zu unterscheiden. Zusätzlich wird die Verbindung vor `begin()` fest auf **100BASE-TX Full-Duplex** gesetzt (`setAutoNegotiation(false)`/`setLinkSpeed(100)`/`setFullDuplex(true)`), damit der Link auch bei fehleranfälliger Auto-Negotiation zustande kommt (neue Wrapper in `OSEthernet.h`).
- **Hardware-Selbsttest: stabile Prüfsummen-Anzeige**: Die „x/y checks OK"-Anzeige zählt nur noch **erforderliche** Prüfungen. Optionale Geräte (RTC/EEPROM) können bestückt sein oder nicht und ihre I2C-Erkennung kann zwischen Boots schwanken, wodurch die angezeigte Gesamtzahl bisher zwischen z. B. 18/18 und 19/19 sprang.

### Fixed
- **Konfigurationsverlust auf vollem Dateisystem verhindert (#295)**: Vor dem Anlegen eines **neuen** Sensors, Monitors, Programms oder einer Programm-Anpassung prüft `config_space_for_new_entry()`, ob genug Platz für das atomare Neuschreiben der Konfigurationsdatei (Temp-Kopie) plus Sicherheitsmarge frei ist; alte, entbehrliche Log-Ringe werden zuvor getrimmt. Reicht der Platz nicht, wird die Anfrage mit `HTML_NOT_ENOUGH_SPACE` bzw. `HTTP_RQT_NOT_ENOUGH_SPACE` abgewiesen, statt eine abgeschnittene/fehlgeschlagene Konfiguration zu schreiben.
- **E-Mail-Ereignisse gehen bei Speichermangel nicht mehr verloren**: Reicht der kontinuierliche Heap für den TLS-Aufbau gerade nicht (typisch während aktiver Bewässerung auf RAM-knappen Boards), wird **nur** der SMTP-Versand übersprungen — kein vorzeitiges `return` mehr. Das Ereignis wird weiterhin im In-Memory-Benachrichtigungslog (`/nl`) erfasst und an InfluxDB gemeldet; zuvor verschwanden Programmstart-/Station-Aus-Ereignisse bei Speicherknappheit vollständig (keine Mail, keine App-Benachrichtigung).
- **Monitor-Timer robust gegen rückwärts springende Uhr (#295)**: `os.now_tz()` kann rückwärts springen (NTP-Resync, RTC-Glitch oder eine volle Konfig-Partition, die das Persistieren der Zeit verhindert). Eine `reset_time`, die gegen einen älteren, größeren Uhrwert berechnet wurde, läge dann unerreichbar weit in der Zukunft, sodass eine zeitgesteuerte Monitor-Aktion (z. B. eine „Nur-Abschalten"-Zone oder ein geplanter Lauf) nie ablaufen würde – eine Station könnte stundenlang weiterlaufen. Eine `reset_time`, die weiter als ihr eigenes Reset-Fenster in der Zukunft liegt, wird nun neu verankert.

## [2.4.0(221)] — veröffentlicht 2026-07-28

### Added
- **In-Memory-Benachrichtigungsprotokoll (`/nl`-Endpunkt)**: Ein neuer ringförmiger In-Memory-Log hält die letzten Benachrichtigungsereignisse vor (bis zu 24 Einträge). Die Mobile-App kann ihn über den neuen Endpunkt `GET /nl?pw=…[&after=N][&max=M]` pollen und die konfigurierten Ereignisse (IFTTT/MQTT/E-Mail) zusätzlich als Push-/lokale Benachrichtigungen auf iOS und Android anzeigen. Jeder Eintrag enthält eine fortlaufende ID, die lokale Zeit, den Ereignistyp, eine Priorität (hoch/mittel/niedrig, z. B. Flow-/Strom-/Pipe-Burst-Alarme = hoch) und einen kompakten englischen Klartext. Der Log ist speicherneutral (fester Ringpuffer ohne dynamische Allokation); die Text-/Float-Aufbereitung kommt ohne `%f` aus und bleibt damit auch auf den AVR-Toolchains (klassischer OpenSprinkler) kompatibel.
- **ESP32-C5: Silicon-Revision-Erkennung beim Boot**: Die Chip-Revision wird beim Start erkannt, protokolliert (`v1.xx`) und in `os.hw_chip_rev` hinterlegt. Ab Revision ≥ v1.02 ist der PSRAM-MSPI-Memory-Barrier-Fix bereits in Hardware vorhanden (der Software-Workaround bleibt kompiliert, ist dann aber inert); auf älteren Chips < v1.02 bleibt der Workaround aktiv. Die Mindest-Revision der vorkompilierten Framework-Libs bleibt bewusst bei v1.0, damit ein einziges Binary auf allen C5-Revisionen ab v1.0 startet.

### Changed
- **ESP32-C5 Hardware-Selbsttest: Ausführung vor dem Dateisystem-Mount**: Der über **B1+B2 beim Booten** gestartete Selbsttest läuft nun garantiert **vor** dem Mounten des externen Flash-Dateisystems, sodass sich auch ein Board mit defektem Flash noch diagnostizieren lässt. Zusätzlich wurde die Prüfung benachbarter Pads auf Lötbrücken (adjacent-pad bridge checks) überarbeitet.
- **ESP32-C5 Firmware-Upload zuverlässiger & schneller (`fw.sh`)**: Schreib-/Erase-Region-Operationen nutzen jetzt den ROM-Loader (`--no-stub`) mit standardmäßig **921600 Baud**. Der esptool-Stub konnte auf manchen C5-Boards beim Baud-Wechsel die Verbindung verlieren („Invalid head of packet" / „chip stopped responding"); der ROM-Loader flasht auch bei hoher Baudrate zuverlässig. Ein Vollchip-`erase_flash` benötigt weiterhin den Stub und bleibt unverändert.

### Fixed
- **E-Mail-Versand: Hänger/Timeout bei Nicht-Gmail-Providern (GMX, Zoho)**: Der SMTP-Handshake der `EMailSender`-Bibliothek las eine **fest kodierte Anzahl** an EHLO-/Begrüßungs-Antwortzeilen (`DEFAULT_EHLO_RESPONSE_COUNT = 6`). Gmail sendet zufällig genau diese Zeilenanzahl, während GMX (`smtp.gmx.net`) und Zoho (`smtp.zoho.eu`) **weniger** Zeilen liefern – die Bibliothek wartete dann auf nicht existierende Zeilen bis zum 2500-ms-Timeout und brach mit „Timeout! Reduce additional HELO response line count" ab, ohne die Mail zu versenden. Das Ende der mehrzeiligen SMTP-Antwort wird jetzt gemäß RFC 5321 erkannt (Fortsetzungszeile `NNN-text` mit Bindestrich, Schlusszeile `NNN text` mit Leerzeichen an Position 3) und die Schleife bricht sofort nach der Schlusszeile ab. Die feste Zeilenzahl dient nur noch als obere Sicherheitsgrenze; der Versand funktioniert damit providerunabhängig.

---

## [2.4.0(220)] — veröffentlicht 2026-07-19

### Added
- **ESP32-C5 Hardware-Selbsttest (Board-Bring-up/QC)**: Handbestückte ESP32-C5-Boards können jetzt einen zerstörungsfreien Hardware-Selbsttest ausführen. Er wird durch **gleichzeitiges Halten von B1+B2 beim Booten** gestartet und läuft **noch vor dem Mounten des externen Flash-Dateisystems** (direkt nach Display-/IO-Expander-Initialisierung) – so lässt sich selbst ein Board mit defektem Flash noch diagnostizieren; es erfolgt kein Dateisystem-Zugriff. Geprüft werden On-Board-Peripherie und GPIOs: I2C-Geräte (OLED, IO-Expander, optional RTC/EEPROM) werden geprobt, das IO-Expander-Konfigregister wird gelesen/zurückgeschrieben, das Schieberegister mit „alles AUS" getaktet (keine Station aktiv), Taster und Sensor-Eingänge auf Ruhepegel geprüft, freie GPIOs per interner Pull-ups/-downs auf Kurzschluss getestet und – anhand des physischen ESP32-C5-WROOM-1-Pad-Layouts – benachbarte Pads auf Lötbrücken (Kurzschluss zwischen Kontakten) geprüft (die USB-Serial-Leitungen IO11/IO12 sind ausgenommen). Das Ergebnis erscheint auf dem OLED (fehlerhafte Geräte/Pins, bei mehreren Seiten automatisch durchlaufend). Der Test ist speicherneutral (keine statischen Puffer) und **beendet sich immer über einen Reset** – ein beliebiger Tastendruck löst den Neustart aus.

### Changed
- **Monitor-Speicherung: OOM-/Datenverlust-Schutz (#272)**: Die Monitor-Liste wird beim Speichern nun Monitor für Monitor gestreamt serialisiert, statt das gesamte JSON-Array in einem einzigen `JsonDocument` aufzubauen. Auf dem speicherarmen ESP8266 konnte der Komplett-Aufbau bei bereits fragmentiertem Heap (viele HTTP/HTTPS-Sensoren) fehlschlagen und dabei stillschweigend Monitore verlieren. Die per-Monitor-Serialisierung hält die Spitzen-Allokation minimal; die vorhandene gültige Datei bleibt bei einem Fehler unangetastet (Validierung: Datei endet mit `]`, kein Overflow).
- **ESP8266: Konfigurations-Headroom auf vollem Dateisystem sichern (#293)**: Auf dem knappen LittleFS teilen sich Sensor-Logs und Konfigurationsdateien (Sensoren/Monitore/Programm-Anpassungen) eine kleine Partition. Füllen die Logs das Dateisystem, konnte eine Konfig-Speicherung fehlschlagen (Temp-Datei nicht schreibbar) und die Änderung ging verloren – ein abgebrochener Rewrite unter ENOSPC konnte sogar bestehende Konfiguration beschädigen. Vor jeder Konfig-Speicherung (`sensor_save`, `monitor_save`, `prog_adjust_save`) werden nun bei Bedarf die ältesten Log-Ring-Dateien getrimmt (32 KB reservierter Headroom, `LOG_MONTH` → `LOG_WEEK` → `LOG_STD`), wobei die aktuellen Log-Daten erhalten bleiben.

### Fixed
- **Station-Flags: Out-of-Bounds-Zugriff behoben**: Die stationsbezogenen Flag-Arrays (`station_log_written_on_handoff`, `flow_alert_sent`) waren als Bitmaske dimensioniert (`(MAX_NUM_STATIONS+7)/8` Bytes), wurden aber überall direkt byteweise per `[sid]` indiziert. Auf Controllern mit mehr als 8 Stationen führte dies bei jedem Stationsstart zu einem Schreibzugriff außerhalb des Arrays und konnte benachbarte globale Variablen beschädigen. Die Arrays sind nun byteweise (`[MAX_NUM_STATIONS]`) dimensioniert; die ungenutzten Bit-Helfer wurden entfernt.

---

## [2.4.0(219)] — veröffentlicht 2026-07-14

### Added
- **Remote-JSON-/MQTT-Sensor: Array-Index in verschachtelten Pfaden**: Die `[N]`-Array-Index-Adressierung funktioniert jetzt auch auf **nicht-letzten** Segmenten eines Filters, z. B. `ch_soil[3]|humidity`. Intern wird die Auswahl des N-ten Array-Elements durch wiederholte Segment-Suche emuliert; die abschließende `[N]`-Variante (z. B. `hourly|wind_gusts_10m[3]`) bleibt weiterhin gültig.
- **OTA-Fähigkeits-Erkennung (Dual-OTA)**: Der Update-Server meldet nun seine Plattform-Fähigkeiten als JSON (`dualOta`, `uploadPort`, `platform`). ESP32-C5 meldet `dualOta:1`, ESP32/ESP8266 `dualOta:0`, sodass das UI den passenden Upload-Weg wählen kann.

### Changed
- **Sensor-Gruppen: Mehrfachzuordnung über Gruppen-Nr**: Ein Gruppen-Sensor (MIN/MAX/AVG/SUM) kann jetzt selbst eine Gruppen-Nr besitzen. Ist diese gesetzt (≠ 0), fließen **alle** Sensoren mit derselben Gruppen-Nr in die Berechnung ein – dadurch können mehrere Gruppen-Sensoren (z. B. AVG und MIN) dieselben Mitglieder auswerten und ein Sensor lässt sich mehreren Gruppen zuordnen. Andere Gruppen-Sensoren werden dabei übersprungen, damit sich Gruppen nicht gegenseitig aufsummieren. Bleibt die Gruppen-Nr des Gruppen-Sensors leer bzw. `0`, gilt weiterhin das bisherige Verhalten: Mitglieder verweisen über ihre Gruppen-Nr auf die Sensor-Nr des Gruppen-Sensors (verschachtelte Gruppen bleiben erhalten).
- **ESP32-C5: Optimierung des internen RAM**: Sobald Ethernet + RainMaker aktiv sind, wird die WiFi-STA abgeschaltet, um ~24 KB knappen internen RAM freizugeben (und das 2,4-GHz-Radio an Zigbee/BLE zu übergeben). Zusätzlich wurde der Task-Stack des `local_ctrl`-HTTPD von 10 KB auf 6 KB verkleinert – der Transport ist reines HTTP, der volle TLS-Stack wird nicht benötigt.
- **Speicherschonende JSON-Erzeugung**: Große Konfigurations-/JSON-Puffer werden nicht mehr auf dem Stack gehalten; das `ArduinoJson::JsonDocument` wird jetzt heap-basiert (`new (std::nothrow)`) angelegt. Die Sensor-Liste (`/sl`) und weitere Endpunkte bleiben auch unter Speicherdruck bedienbar (Notfall-Fallback mit `"warnings":["LOW_MEMORY"]`), statt den Webserver hängen zu lassen.

### Fixed
- **ESP32-C5 Zigbee-Gateway: Absturz (Load-Access-Fault) verhindert**: Nach einem fehlgeschlagenen `Zigbee.begin()` (typisch bei erschöpftem internen RAM) wird **kein erneuter** `begin()`-Versuch mehr unternommen. Ein zweiter Aufruf hätte auf bereits an `ZigbeeCore` übergebene, veraltete Endpoint-Zustände zugegriffen und das System zum Absturz gebracht. Der Gateway degradiert nun kontrolliert (bis zum nächsten Reboot deaktiviert), statt zu paniken.
- **`ESP_ERR_HTTPD_TASK` beim Boot (ESP32-C5)**: Behebt das Fehlschlagen der HTTPD-Task-Erzeugung, wenn das Zigbee-Gateway beim Start bereits den Großteil des internen RAM belegt hatte (siehe Stack-Right-Sizing oben).
- **Stack-Overflow unter Speichermangel**: Beseitigt mögliche Stack-Überläufe durch die Auslagerung großer Puffer vom Stack in den Heap.

---

## [2.4.0(218)] — veröffentlicht 2026-07-08

### Changed
- **Entfernung des veralteten Ethernet-TOE-Modus**: Der Legacy-„TCP/IP Offload Engine"-Pfad wurde vollständig entfernt (`defines.h`, `OpenSprinkler.h/.cpp`, `main.cpp`), um die Ethernet-Initialisierung zu vereinheitlichen und zu vereinfachen.

### Fixed
- **Ausfall/Blockade durch Remote-JSON-Sensor**: Behebt eine Endlosschleife (Busy-Spinning) mit 100% CPU-Überlastung im HTTP-JSON-Sensor-Parser (`sensor_remote_json.cpp`), wenn keine Daten am Stream anlagen (`stream->available() == 0`), der Puffer aber nicht leer war (`bufferLen > 0`). Die Blockade fror den gesamten Loop-Task des Controllers ein, was zu extrem trägem Verhalten (Minutenlangen Delays), fehlerhaften zeitgesteuerten Starts und nicht erreichbarem Webserver / Timeouts im Interface führte.
- **W5500-SPI-Bus-Konflikt (ESP32-C5)**: Der W5500-Ethernet-MAC teilt sich den `SPI2_HOST`-Bus mit dem externen Flash. `SPI.begin()` (Arduino-HAL-Registerzugriff) kollidierte mit dem ESP-IDF-`spi_bus`-Treiber; die Initialisierung erfolgt nun ausschließlich über `eth.begin()` mit SPI-Host- und Pin-Nummern.
- **UTC-Zeitzonen-Fix**: Korrigiert die Zeitbehandlung im UTC-/Zeitzonen-Pfad.
- **Kompilierungsfehler auf 64-Bit-Systemen (OSPi)**: Behebt den Konflikt zwischen dem Submodul `OpenThings-Framework-Firmware-Library` und den Firmware-Definitionen bezüglich des Rückgetyps von `millis()` (`uint32_t` vs `unsigned long` / `ulong`) auf 64-Bit Linux-Systemen (wie z.B. Debian Bookworm 64-bit auf RPi 4/5). Das Submodul `OpenThings-Framework-Firmware-Library` sollte auf die neueste Revision `4243385` aktualisiert werden, um die Typübereinstimmung sicherzustellen.

---

## [2.4.0(217)] — veröffentlicht 2026-07-06

### Added
- **Monitor-Ausgangsmodus „Nur abschalten" (`om`)**: Ein Monitor kann jetzt so konfiguriert werden, dass er seine Zone bzw. sein Programm ausschließlich **abschaltet** und niemals startet (`output_mode`/`om`). Wird der Monitor aktiv, schaltet er die Zone ab und hält sie – auch gegen den normalen Zeitplan – ausgeschaltet; wird er inaktiv, übernimmt wieder der normale Scheduler. Damit lässt sich ein Kreis zuverlässig als reiner Sicherheits-/Abschalt-Watchdog überwachen, ohne dass der Monitor ihn selbst startet.
- **Monitor-Failsafe bei ungültigem Eingang (`stt`/`fsa`)**: Neue Optionen „Failsafe nach (s)" (`stale_timeout`) und „Failsafe-Zustand" (`failsafe_active`). Liefert der zugehörige Sensor länger als die eingestellte Zeit keine gültigen Daten, wechselt der Monitor-Ausgang zwangsweise in den definierten Failsafe-Zustand, statt den letzten Wert unbegrenzt zu halten. `stale_timeout = 0` behält das bisherige Verhalten bei.
- **JSON-/MQTT-Sensor: Array-Index-Adressierung**: JSON-Filter unterstützen jetzt eine abschließende `[N]`-Angabe, um das N-te Element eines JSON-Arrays zu lesen (0-basiert), z. B. `hourly|wind_gusts_10m[3]` für `{"hourly":{"wind_gusts_10m":[14.8,18.7,20.5,22.3,…]}}`. Ohne `[N]` bleibt das Verhalten unverändert (erster Zahlenwert nach dem Schlüssel).

### Fixed
- **Verwaiste Sensor-Logs**: Beim Löschen eines Sensors werden nun auch dessen Log-Einträge (Standard/Woche/Monat) entfernt. Ein neu angelegter Sensor, der dieselbe Nummer wiederverwendet, erbt so keine alten Logs des gelöschten Sensors mehr (wirkt sich auch positiv auf Backup/Restore aus).
- **Monitor `stop_monitor_action` Out-of-Bounds**: Behebt einen möglichen Schreibzugriff außerhalb der Queue, wenn eine Monitor-Zone abgeschaltet werden sollte, obwohl sie nicht in der Laufzeit-Queue steht (`station_qid == 0xFF`).
- **„Run-Once mit Wiederholung"-Leichen**: Beim globalen Stopp aller Stationen (`/cv?rsn=1`) werden temporäre „Run-Once with repeat"-Programme jetzt bedingungslos entfernt – auch solche, die gerade zwischen zwei Wiederholungsintervallen warten. Dadurch feuern sie nach dem Stoppen nicht mehr erneut.

---

## [2.4.0(216)] — veröffentlicht 2026-07-01

### Added
- **ZigBee Gateway über WLAN (reduzierter Modus)**: Der ZigBee-Gateway lässt sich jetzt generell aktivieren – auch ohne Ethernet. Im reduzierten WLAN-Modus funktioniert die Ansteuerung der ZigBee-Zonen (Senden), der Empfang von ZigBee-Sensor-Reports ist wegen der WLAN/ZigBee-Funk-Koexistenz jedoch unzuverlässig. Ein Hinweis erscheint oben in der Analog-Sensor-Liste; der Zustand ist über `/zs` und `iw` als `gw_reduced`/`eth` abrufbar. Mit Ethernet läuft der Gateway weiterhin im vollen Modus (Empfang + Steuerung).
- **Verlustfreie ZigBee-NVRAM-Rollentrennung**: Gateway- (Coordinator) und Client- (End-Device) Netzwerkdaten werden nun getrennt als LittleFS-Snapshots gehalten und bei Rollenwechsel automatisch in die `zb_storage`-Partition ein-/ausgetauscht. Der Wechsel zwischen Gateway und Client (auch über Matter/Boot-Menü/Update hinweg) erfolgt ohne Verlust der jeweils gepairten Geräte und ohne Partitionstabellen-Änderung.

### Changed
- **Gateway-Fallback ohne Ethernet**: Statt den Gateway abzuschalten bzw. auf den Client-Modus umzuschalten, bleibt er nun im reduzierten Modus aktiv (nur Zonensteuerung). Der bisherige Reboot-Fallback entfällt.
- **Monitor-Konfiguration (JSON-Escaping)**: Die JSON-Ausgabe der Monitor-Konfiguration verwendet nun bedingte Kompilierung für korrektes Escaping.

### Fixed
- **ZigBee-Rollenwechsel-Absturz**: Behebt `Zigbee stack assertion failed secur/zdo_secur.c:512` (in `secur_authenticate_child`), der auftrat, wenn der ZigBee-Stack als End-Device mit im NVRAM verbliebenen Coordinator-Kind-/Security-Records startete (z. B. nach Gateway→Client-Umschaltung).
- **„Run-Once mit Wiederholung"-Programme**: Temporäre „Run-Once with repeat"-Programme werden bei Resets nun zuverlässig gelöscht.

---

## [2.4.0(215)] — veröffentlicht 2026-06-28

### Added
- **Sensor JSON Recovery**: Added robust parsing and fallback recovery for `sensors.json`. If the primary file is missing/corrupt, firmware now attempts loading from `sensors.json.bak` and restores a valid primary file automatically.

### Changed
- **Atomic JSON Persistence (Sensors/Monitors)**: Sensor and monitor/program-adjust JSON saves now use temp-file + validation + backup rotation (`.tmp`/`.bak`) to prevent data loss from interrupted writes or partial serialization.
- **OTA Diagnostics**: Online update checks now log additional network and memory diagnostics (RSSI, heap/internal/PSRAM stats, clearer HTTP/connection errors) to improve troubleshooting.

### Fixed
- **ESP8266 WiFi TX Power Regression**: Ensured `WiFi.setOutputPower(20.5)` is applied *after* `WiFi.mode(...)` calls, because mode switches reset TX power on ESP8266 and previously caused weaker signal behavior.
- **Flow Average Update on Zone Stop**: Flow average tracking is now updated when a flow station finishes, improving consistency of recorded flow metrics.

---

## [2.4.0(214)] — veröffentlicht 2026-06-21

### Fixed
- **Weather service stuck "offline"**: The weather server forwards each request to an upstream provider, so a cold-cache response can occasionally exceed the firmware's request timeout. Two issues amplified a single timeout into a permanent "offline" state: (1) the per-request timeout was only 12 s, and (2) after *any* attempt — including a failed/timed-out one — the controller waited the full ~6 h check interval before retrying, so a reboot triggered just one attempt and then went quiet for hours. Now the weather request timeout is raised to 20 s, and a failed/timed-out check is retried after ~15 min (`CHECK_WEATHER_FAIL_RETRY`) instead of ~6 h, while successful checks keep the normal ~6 h cadence.
- **Zigbee gateway (device identity cross-contamination)**: Basic Cluster (0x0000) responses are now matched to the originating device by its IEEE address (`ieee_override`) instead of the lossy short-address fallback. For sleepy Tuya devices (GIEX GX02/GX03/GX04) the Basic Cluster reply often arrives via the no-address callback where re-deriving the short address can fail (`0xFFFF → 0`), which previously wrote one device's manufacturer/model string onto another record (e.g. every device ending up with the GX02's `_TZE200_sh1btabb` manufacturer and an identical name in the UI/database).
- **PCF8591 analog sensor (OSPi)**: Zero/null raw readings are now discarded instead of being averaged in, preventing false low values. If no valid sample is received during an interval the sensor falls back to the last valid reading rather than reporting a stale zero, and ADC resources are now released via a new `deinit()` on destruction.

---

## [2.4.0(213)] — veröffentlicht 2026-06-15

### Added
- **Remote JSON Sensor**: Implemented support for Remote JSON sensors, allowing values to be fetched asynchronously from remote HTTP JSON APIs and integrated seamlessly into the sensor framework.
- **Gardena Cloud API & GPIO Simulation (OSPi)**: Integrated Gardena Smart Gateway Cloud integration and robust GPIO simulation support into the native Linux (OSPi) target, enhancing remote board bringing-up and simulation capabilities.
- **OSPi Version Reporting & Versioning**: Enhanced OSPi reporting structures, simplifying native platform firmware version and metadata handling within JSON system resource schemas.
- **Station Program Blocking**: Added capability for logic monitors to block/prevent scheduled watering programs dynamically based on threshold states.

### Changed
- **PCF8591 I2C Optimization**: Refactored the PCF8591 pipeline and ADC reading loop to minimize I2C bus traffic, reducing bus load and CPU overhead.
- **G++ Compiler Flags**: Cleaned up compilation overhead by removing redundant linking options in compile commands.

---

## [2.4.0(212)] — veröffentlicht 2026-06-12

### Fixed
- **Logic Monitors (Hysteresis & Loop Protection)**: Implemented robust boundary handling for value hysteresis. Min/Max thresholds (`value1` and `value2`) are now dynamically matched to avoid state-toggling oscillation even when bounds are misconfigured, swapped, or a zero hysteresis is specified (resolving overlaps in Ticket #231).
- **Web UI (Monitor Save Synchronization)**: Corrected saving of edit/add actions in the logic monitor configuration, ensuring the newly updated logical state (`active` flags and attributes) of the monitors are fetched in correct serial callback order directly after updating (Ticket #231).
- **Boundary Checks**: Hardened array index limits on runtime queue access and station status arrays.

---

## [2.4.0(211)] — 2026-06-10

### Fixed
- **Logic Monitors**: Improved sensor reading logic and monitor activation conditions.
- **Station queue**: Fixed start/stop last zone issues.

---

## [2.4.0(210)] — 2026-06-06

### Added
- **Web UI**: High-precision flow meter configuration option scale support when using a flow divisor greater than 1 (Ticket #205).
- **Web UI**: Localized/timezone-shifted date formatting inside the analog sensory data table (Ticket #212).

### Fixed
- **MQTT Subsystem**: Strict exact word-boundary matching in JSON payload key filtering to prevent subword collisions (e.g. matching `temperature` inside `max_temperature`) (Ticket #222).

---

## [2.4.0(209)] (veröffentlicht 2026-06-06)

### Fixed
- **MONITOR_TIME (Time-based monitor)**: Corrected behavior of the Time-based monitor when reset seconds (`reset_seconds`) is set to 0. It now correctly remains active (`true`) throughout the defined time window and only goes inactive (`false`) at the end of the window.

---

## [2.4.0(208)] — 2026-06-03

### Fixed
- **Zigbee Station Control & State Routing**: Resolved physical valve close failures and mismatched state display bugs (red/grey error badge sequence) on the Tuya GX02 Smart Water Valve and other custom DP devices. Station control configurations now prioritize full logical device definition maps first. Added a fallback mechanism that automatically maps status verification to the primary control DP (`tuya_dp_value`) if the status DP's ID is missing or negative.
- **Zigbee Global Battery Routing**: Restored missing battery percentage indicators on multi-sensor Zigbee and Tuya systems (such as the GX02 valve when only its auxiliary temperature sensor is registered). Multi-sensor batteries reported via DP 108 or ZCL Power Configuration endpoints are now immediately propagated to all active virtual and logical sensors sharing the reporting device's IEEE address.

---

## [2.4.0(207)] — 2026-06-02

### Added
- **High-Precision Flow Meter**: Added support for up to 5-decimal flow precision to accurately track micro-drip setups. Integrated across history timelines, summaries, and rates. (Ticket #205)
- **Boot Zimmerman Fail-safe**: Fall back to the user's monthly budget baseline instead of defaulting to 100% when weather checks timeout/fail on boot. (Ticket #207)

### Fixed
- **Logic Monitor "NICHT" saving**: Resolved Modal elements overlapping selectors in jQuery Mobile to ensure "NOT" state saves correctly in Safari and Firefox. (Ticket #215)
- **Zimmerman Adjustment Bounds**: Extended sliders and input bounds to 250% (previously 100%) for custom terraces. (Ticket #207)
- **Virtual Sensor Offsets**: Resolved non-hour timezone minute sum corruption in `getTimezoneOffsetOS()`, preventing shifted/future-logged virtual sensor points, and protected logs from recording invalid times before NTP synchronization completes. (Tickets #212, #214)

---

## [2.4.0(206)] — 2026-06-01

### Fixed
- **Zigbee one-shot device discovery** (GX02 invisible after join): newly-announced devices were only added to the discovered-devices list once they answered a Basic Cluster read. Sleepy/slow devices such as the GIEX GX02 valve usually respond via the address-less `zbReadBasicCluster` callback (or miss the single query entirely) and were therefore lost, while livelier devices like the GX04 came through fine.
  - `findEndpoint()` now pre-registers the device immediately on `DEVICE_ANNCE` using the IEEE resolved from its new short address.
  - `zbReadBasicCluster()` now correlates the response with the pending Basic Cluster read context and registers the device (plus stores manufacturer/model strings) even when no source address is provided.
- **Diagnostic**: `sensor_zigbee_gw_open_network()` now logs the actual `esp_zb_bdb_open_network()` return value, current channel and PAN, plus stack `started/connected` flags so failed permit-join attempts can be diagnosed from the serial monitor.

---

## [2.4.0(205)] — 2026-06-01

### Fixed
- **Zigbee pairing window too short**: `/zo` capped duration at 10 s, which was insufficient to pair physical devices such as the GX02 valve. Raised the upper clamp to 180 s and increased the default to 60 s. `duration=0` still acts as an explicit close.
- **UI Zigbee scanner**: increased the permit-join window and scan timeout from 10 s to 60 s so the GX02 (and similar Tuya/Zigbee devices) actually has time to be discovered and joined.

---

## [2.4.0(204)] — 2026-06-01

### Added
- **Zigbee Logical Devices**: decoupled Zigbee sensor configuration from raw cluster/attribute/DP parameters by introducing a Logical Device abstraction. Sensors now reference Logical Devices by IEEE address + name, enabling multi-output devices (e.g., GX03 with 2 separate valves) to be properly configured as independent sensors.
- **Sensor-to-Logical-Device Migration**: automatic on-boot migration of legacy sensors with deprecated direct cluster/attribute parameters into new Logical Device references, ensuring seamless upgrades for existing installations.
- **Logical Device Registry**: firmware-side registry and lookup infrastructure for Logical Devices with O(1) string-based access (IEEE#LogicalDeviceName keys).

### Changed
- **UI ZigBee Device Editor**: updated `_rebuildLogicalDevices()` to save new reference fields (`zb_ieee_ref`, `zb_logical_name`) alongside deprecated fields for backward compatibility during transition.
- **Sensor Persistence**: sensors now store logical device references instead of raw ZigBee parameters (cluster_id, attr_id, endpoint, Tuya DPs); fallback mechanism ensures old sensors continue to work during migration.

---

## [2.4.0(203)] — 2026-05-26

### Fixed
- **Zigbee Gateway: Newly-joined devices stayed labelled as "Unknown"** because the Basic Cluster (manufacturer 0x0004 / model 0x0005) read responses were dispatched to a handler that only cleared the pending flag but never stored the strings. `zbAttributeRead` now routes Basic Cluster string attributes through `gw_handleBasicClusterResponse`, so devices such as the GIEX GX02 single-zone valve are correctly identified after joining and surface their real manufacturer/model in `/zd` and the sensor / station editors.
- **GX02 valve switching in zone control**: added runtime fallback in Zigbee zone switching so `_TZE200_sh1btabb|TS0601` (and already-detected Tuya devices) are controlled via Tuya DP writes even if the stored zone mode is still Standard ZCL. This fixes cases where pairing/identification worked but turning the zone on/off did not actuate the valve.

---

## [2.4.0(202)] — 2026-05-25

### Added
- **Gardena API Integration (ESP32 only)**: added support for Gardena Smart Gateway cloud connectivity on ESP32, allowing remote valve coordination via Gardena's Cloud API. Gardena soil moisture and temperature sensors are now fully accessible in the UI.
- **Native Zigbee & Tuya Zone Control**: implemented direct and native control of Zigbee and Tuya zones, allowing the firmware to directly manage wireless valves, relays, smart plugs, and switches over the Zigbee/Matter networks.
- **RS485, Zigbee & Tuya Water Meters**: added support for RS485 (Modbus), Zigbee, and Tuya-based water meters, enabling precise water consumption logging and flow sensors integration.
- **Special Station Zone Icons**: introduced dedicated dashboard vector-style badges for specialized station zones (RS485 / Modbus, Zigbee, Gardena). These icons remain permanently visible in both active and idle states to guarantee persistent diagnostics.
- **Gardena Credentials Assistant**: added an comprehensive, localized "Setup Gardena Credentials" help wizard in the Analog Sensor options pane, complete with interactive guides and an automated OAuth 2.0 login hook.

### Changed
- **Gated Special Zone Selection**: station editor choices for Gardena and Zigbee zones are now filtered dynamically, hiding options when the target controller lacks the required hardware capabilities or runs older firmware.
- **Improved Matter & Zigbee Detection**: optimized version and option-based runtime checks to reliably detect when Matter or Zigbee features are active on the board.

### Fixed
- **Zone Style Desynchronization**: fixed a bug where changing a zone's station type would not update the dashboard icon immediately or would revert after a device reboot. The UI now bypasses stale settings cache and calls `/je` directly.
- **RS485 Hex Payload Crash Preventer**: added defensive padding to string boundaries during RS485 Modbus configuration parsing, resolving a runtime crash when parsing short hex buffers.
- **Platform-specific Overheads**: optimized Gardena overheads; ESP8266 and OSPi builds contain zero Gardena libraries or memory footprints.

## [2.4.0(201)] — 2026-05-20

### Fixed
- **Zigbee client battery contamination**: in `zigbee_attribute_callback`, battery reports (`POWER_CONFIG/0x0021`) in client mode no longer overwrite the sensor's `last_data`. An early-exit guard now updates only `last_battery` and `last_lqi` and skips the rest of the update path, so the battery percentage can never be logged or displayed as the soil-moisture / temperature / humidity value.
- **Tuya DP14 soil state priority**: added `dp_soil_exact_received` flag so that DP3 (exact soil moisture %) always takes priority over DP14 (categorical dry/moist/wet state) within the same Tuya report frame.
- **Zigbee Soil battery contamination (gateway)**: in `gw_updateSensorFromReport`, battery reports (`POWER_CONFIG/0x0021` or Tuya DP 15) no longer overwrite the sensor's `last_data` / `last_native_data` / `flags.data_ok` / `last_read`. A short-circuit at the top of the function now updates only `last_battery` and `last_lqi` and returns early, so the battery percentage (50/76/100/…) can never be logged or displayed as the soil-moisture / temperature / humidity value.

## [2.4.0(200)] — 2026-05-19

### Added
- **Stale sensor handling**: added timeout and fallback policies so stale sensor readings can be handled predictably instead of silently influencing adjustments indefinitely
- **Flow pulse sensor support**: added pulse-based flow sensing and water-consumption logging, including unit handling and Zigbee gateway integration hooks
- **Matter maintenance controls**: added firmware-side support to remove Matter commissioning data/fabrics and to write Matter KVS partition data for provisioning workflows
- **Monitor logs via MCP**: added `get_monitor_log` support so live serial monitor logs can be retrieved through the MCP tooling after deploy/monitor runs

### Changed
- **ESP32-C5 Matter support**: improved Matter integration for Ethernet and sensor capabilities, including linker/build compatibility updates for the C5 release environments
- **Firmware release workflow**: expanded `fw.sh` release/full-flash handling, Matter KVS sync, online deploy behavior, and GitHub release automation
- **Async HTTP handling**: improved asynchronous request handling and related firmware-management paths to reduce blocking behavior during network operations
- **ESP32-C5 boot menu**: refactored boot-menu option setup and improved legacy reset-path handling

### Fixed
- **PCF8591 fresh-data reads (OSPi)**: adjusted the PCF8591 read pipeline so fresh conversion data is handled correctly with a smaller buffer path
- **Truebner RS485 timeout recovery**: removed an unnecessary `data_ok` reset on transient timeouts so the last valid sensor state is preserved correctly
- **Zigbee Tuya data handling**: cached Tuya DP reports in the gateway path to improve handling of manufacturer-specific reports
- **ESP32-C5 OTA/update flow**: improved OTA update handling and firmware upload behavior for C5 builds

## [2.4.0(199)] — 2026-05-09

### Fixed
- **Group sensors restored**: fixed regression where `SENSOR_GROUP_MIN/MAX/AVG/SUM` stopped producing values after `sensor_update_groups()` had been turned into a no-op; aggregation + `data_ok` + sensor logging are active again
- **ESP32-C5 startup boot menu**: added firmware-type selection as first boot option (ZigBee/Matter), including OTF boot-slot selection, persisted IEEE 802.15.4 mode, and reboot into selected variant
- **Matter sensor update spam before commissioning**: sensor attribute updates are now gated by commissioning state to avoid repeated failed updates while device is still in pairing mode
- **W5500 MAC address display**: the MAC shown on the OLED display (button B2) and reported via API now uses `esp_read_mac(ESP_MAC_ETH)` — identical to the MAC assigned by the W5500 Ethernet driver — instead of the previously wrong eFuse base MAC with an inverted last byte (ESP32)
- **NTP sync no longer freezes the display**: removed the blocking `delay(1000) × 3` polling loop in `getNtpTime()` (ESP32); ESP32 SNTP is asynchronous and syncs in the background — the function now checks `time()` once and returns 0 if not yet synced, letting the scheduler retry without stalling the main loop
- **UI: Irrigation Database 404**: the in-app irrigation database lookup was calling `/irrigationdb/api.php` as a device-relative URL (not implemented in firmware); corrected to `https://opensprinklershop.de/irrigationdb/api.php`

---

## [2.4.0(198)] — 2026-05-03

### Added
- **UI: Sensor name heading in Analog Sensor Chart**: when opening the chart from a specific sensor (e.g. via a dashboard click), the sensor's name is now shown as a heading above the charts

### Fixed
- **PCF8591 A/D conversion (OSPi)**: the read function now issues a correct conversion-trigger write before reading, fixing stale/incorrect ADC values on the PCF8591 chip
- **ESP8266 online update HTTP fallback**: the firmware now falls back from HTTPS to plain HTTP when the TLS handshake fails during OTA download, improving update reliability on ESP8266 devices with limited TLS support
- **Firmware version sync on boot**: `OS_FW_VERSION` and `OS_FW_MINOR` constants are now written to NV options on every startup, preventing stale version numbers being reported after OTA updates
- **MQTT buffer handling**: improved buffer size management in the MQTT client reduces the risk of truncated messages on constrained devices
- **`fw.sh deploy all` OTA boot order**: after flashing all variants, `otadata` is now erased so the bootloader always selects OTA0 (zigbee) — previously the device could boot into the Matter firmware after a full deploy

---

## [2.4.0(197)] — 2026-04-24

### Fixed
- **Memory leak in e-mail sender**: fixed heap corruption caused by an allocator mismatch (`strdup`/`delete[]`) in `EMailSender::setSMTPServer()` and a missing `delete[]` for temporary recipient arrays in the `send()` overloads — improves long-term stability on ESP8266

---

## [2.4.0(196)] — 2026-04-17

### Added
- **Valve current measurement (ESP32-C5)**: new dynamic baseline tracking and valve-only current calculation — the firmware continuously measures idle system current and subtracts it from the total when a valve is running, displaying only the solenoid current draw
- **API fields `vcurr` and `blcurr`**: the `/jc` endpoint now returns `vcurr` (valve-only current in mA) and `blcurr` (baseline idle current in mA) alongside the existing `curr` (total current)
- **UI: valve current display**: the status bar shows "Valve Current: X mA (Total: Y mA)" when the firmware supports it; falls back to the classic "Current: X mA" for older firmware versions
- **German locale**: added translations for "Valve Current" → "Ventilstrom" and "Total" → "Gesamt"

### Changed
- **ESP32-C5 current sense scale factor**: calibrated to 15.0 (AC) / 21.2 (DC) for the ESP32-C5 board's current sense circuit (was using the ESP32 OS 3.0 scale of 2.85)
- **Multi-sample ADC averaging (ESP32-C5)**: `read_current()` now averages 20 ADC samples over one full 50 Hz AC cycle (20 ms) for phase-independent readings — eliminates the large noise swings from single random-phase samples
- **Two-stage EMA smoothing (ESP32-C5)**: first-stage EMA in `read_current()` uses α=0.05 (was α=0.2); a second-stage display EMA (α=0.2) in `get_valve_current()` provides stable UI output with ±7% variance (was ±22%)

### Fixed
- **Baseline current no longer hardcoded**: replaced the fixed `baseline_current = 80` with a dynamic EMA-based measurement that adapts to the actual idle current of each individual board

## [2.4.0(194)] — 2026-04-06

### Added
- **Inverse group scheduling**: new inverted logic mode for station groups. When enabled, stations in the same group can run in parallel, while different groups run one after another; group `P` always remains sequential
- **MCP control by name**: the MCP server can now start saved programs and watering zones directly by name, making voice assistants and AI workflows easier to use

### Changed
- **MCP documentation expanded**: the built-in MCP endpoint and the external MCP server now describe program encoding, sensor configuration, program adjustments, monitor behavior, and inverse logic more clearly
- **Automatic certificate handling (ESP32)**: self-generated HTTPS certificates are now checked after time sync and regenerated automatically when expired

### Fixed
- **More stable MCP requests on ESP8266**: improved memory handling reduces fragmentation and avoids failed MCP calls on low-memory devices
- **Network reliability**: ESP32 and OSPi now use a unified ping implementation, improving network checks and reducing platform-specific issues
- **Weather updates after transient network errors**: weather requests are no longer blocked by stale generic network-failure counters
- **HTTPS fallback on low memory**: if there is not enough memory for SSL, requests now fall back to HTTP instead of failing outright
- **OSPi build compatibility**: Linux build scripts now detect Debian-like and non-Debian systems more robustly

## [2.4.0(193)] — 2026-04-03

### Added
- **Sensor interface warnings (`/sl` API)**: new `emit_sensor_warnings()` emits a `"warnings"` array in the sensor list response; warns when configured sensor interfaces are unavailable (I2C board missing, RS485 adapter missing, MQTT disabled/disconnected, Zigbee wrong mode, BLE not available)
- **`sensor_request_save()` API**: public function to schedule a deferred sensor config save (~5 s) instead of saving immediately — avoids heap pressure from rapid-fire `/sc` requests

### Changed
- **MQTT lazy allocation**: MQTT client and WiFiClient are no longer allocated in `_init()` but lazily in `_connect()` on first use; `suspend()` on ESP8266 now frees both objects (~7 KB), `resume()` recreates them on next connect
- **MQTT buffer size (ESP32)**: increased from 4 KB to 8 KB for larger payloads
- **Network check improvements**: ping now uses single-packet (`Ping(…, 1)`); pinger is recreated after failure to clear stuck internal state; added debug logging for gateway/WiFi checks
- **ESP8266 HTTP timeout**: `client->setTimeout(2000)` now also applied on ESP8266 (was ESP32-only)
- **Web client servicing**: additional `otf->loop()` calls inserted between blocking operations in the main loop (after sensor reads, after sensor/radio maintenance) to improve HTTP responsiveness
- **Reboot notification timing**: deferred until network is connected and boot elapsed ≥ 10 s (was immediate)

### Fixed
- **ESP8266 stack smashing on `/sc`**: replaced 320-byte stack-local `decoded_value[TMP_BUFFER_SIZE]` with global `tmp_buffer` in `server_sensor_config()` — the previous allocation plus `JsonDocument` on the stack exceeded ESP8266's 4 KB continuation stack
- **ESP8266 OOM crash on sensor save**: `sensor_save()` refactored to stream-serialize one sensor at a time instead of building a full in-memory `JsonDocument` of all sensors — peak heap drops from O(all sensors) to O(one sensor)
- **ESP8266 `/sc` deferred save**: `server_sensor_config()` now calls `sensor_define(config, false)` + `sensor_request_save()` instead of `sensor_define(config, true)` — prevents rapid-fire requests from each triggering a full file write that OOMs
- **MQTT suspend null-check**: `suspend()` now checks `mqtt_client` before calling `_connected()` to avoid null pointer dereference

---

## [2.4.0(187)] — 2026-03-20

### Added
- **ESP RainMaker integration**: new `opensprinkler_rainmaker.cpp/h` exposes irrigation zones as RainMaker Switch devices and sensor data (rain, flow, temperature, soil moisture) as RainMaker devices for Alexa & Google Home (ESP32 only, `ENABLE_RAINMAKER`) (e8a5397)
- **MCP Server — session management**: MCP Streamable HTTP transport now generates a persistent `Mcp-Session-Id` header (chip-ID + uptime) returned on every MCP response (e8a5397)
- **MCP Server — RainMaker tool**: added `get_rainmaker_status` tool exposing ESP RainMaker node/cloud state via MCP (e8a5397)
- **InfluxDB suspend/resume**: added `suspend()` / `resume()` methods to InfluxDB class for controlled pausing during resource-intensive operations (36d9504)
- **lgpio support (OSPi)**: added support for `lgpio` library on Debian 13+ (Trixie) with automatic fallback from `libgpiod` → `lgpio` → `sysfs` (52cd0a6)
- **Zigbee notifications**: trigger Zigbee notification after sensor updates (36d9504)
- **fw.sh dist copy**: all builds now automatically copy firmware binaries to `.pio/dist/` for easy access
- **fw.sh all-platform builds**: `build`, `deploy`, and `upload` without variant parameter now include ESP8266 alongside Matter and ZigBee

### Changed
- **MCP Server — auth headers**: fixed header name lookup to use lowercase (OTF lowercases header names during parsing); affects `x-os-password` and `authorization` headers (e8a5397)
- **BLE sensor debug counters**: refactored to use cleaner structure (36d9504)
- **Modbus RTU**: streamlined IP handling for Modbus RTU sensors (36d9504)
- **Remote sensor**: improved IP extraction logic (36d9504)
- **Weather requests**: SSL handling now adapts based on available memory (36d9504)
- **Sensor JSON output**: removed duplicate `factor`/`divider` fields from JSON serialization; only `fac`/`div` are emitted (backward-compatible on read)

### Fixed
- **ASB sensor scheduling**: fixed critical bug where SENSOR_USERDEF (type 49) sensors stopped being read after the first averaging period — scheduler's `last_read` overwrite conflicted with the averaging period check; introduced independent `period_start` field (e8a5397)
- **ASB sensor first read**: fixed regression where sensors produced no data until the first full `read_interval` elapsed after boot; now returns first sample immediately when no prior data exists (e8a5397)
- **ASB sensor error handling**: improved error handling in ASB sensor read path (36d9504)
- **InfluxDB data handling**: optimized InfluxDB data submission flow (36d9504)
- OSPi: fixed PCF8591 sensor compile error (3cfa17a, 2026-03-19)
- OSPi: fixed startup failure introduced in prior refactoring (b53ae07, 2026-03-16)
- OSPi: fixed compile error after sensor refactoring (e3a98cf, 2026-03-16)

---

## [2.4.0(186)] — 2026-03-15

### Added
- **OTA Online Update**: implemented online firmware update functionality — pull firmware directly from the upgrade server without USB (1470e9e)
- **OTA Logging**: enhanced OTA update process with detailed progress logging; progress jumps to 100 % only after confirmed device completion (5a7f9e2)
- **MCP Server** (`tools/mcp-server`): new Node.js MCP server that exposes the full OpenSprinkler REST API as MCP tools for AI assistants (4013b9c)
- **Matter (CHIP) protocol**: added initial Matter/Thread protocol support for ESP32-C5; `esp32-c5-matter` PlatformIO environment (d2f11de)
- **IEEE 802.15.4 / Zigbee**: full ZigBee support for ESP32-C5 — join network, device discovery, cluster database, vendor API lookups; `esp32-c5-zigbee` environment (04721d0, 26bab15)
- **Zigbee client mode**: local data exposure via HTTP endpoint; enriched device info structure (5822c4b, fac89e6)
- **BLE coexistence manager**: radio coexistence layer (WiFi / BLE / Zigbee) with PTI yield during BLE scans; predictive boost for MQTT (74d1791, 14c6fb8)
- **BLE Basic Cluster support**: extended BLE and Zigbee sensor capabilities with Basic Cluster attribute reads (e4ecb06)
- **BLE discovery diagnostics**: added volatile debug counters (`ble_dbg_disc_*`) and `ble_dbg_get_json()` API for lock/miss/add/update statistics (5a7f9e2)
- **Unified Pinger**: cross-platform ICMP ping implementation for ESP32 and Linux/OSPi (2268540)
- **PSRAM utilities**: added PSRAM memory analysis helpers and `analyze_psram.py` tooling (49c0a67, 5b577c3)
- **TLS 1.3 optimizations** for ESP32-C5 to reduce heap usage (5133fad)
- **Modbus RTU** sensor type and support for new RS485 boards (cbd3f9a)
- **API Documentation**: REST API docs added under `docs/as_api_docs/` (de2fee1, 009359a)
- **ESP32-C5 build environment**: new `espc5-12` PlatformIO target with Matter and Zigbee variants

### Changed
- **Sensor storage format**: refactored storage to JSON-based format for sensor and program adjustment data (295c4c6)
- **Sensor unit ID mapping**: updated sensor unit IDs; boot variant configuration improved (3b3e44f)
- **Notification handling**: refactored notification dispatch and sensor event handling (1a7399c)
- **Sensor detection & JSON handling**: enhanced type detection and JSON payload parsing (67e479f)
- **Zigbee + Matter firmware handling**: updated firmware variant selection logic; added ESP8266 pin definitions (7ce4c29)
- **MQTT**: removed non-persistent MQTT fields; fixed MQTT option handling; deferred messaging with predictive boost (87e4dcf, cbd3f9a, 0a2dfd7)
- **Weather options**: improved persistence of weather configuration; fixed config saving (2d443a1, 70553ae)
- **Memory management**: refactored heap/PSRAM allocation for ESP32-C5; lazy-loading sensor interface (148f018, 6a051f1)
- **OTF library**: fixed long-message CRLF insertion bug (b4c16e5)
- **BLE device info**: enriched with UUID and human-readable name fields (87e4dcf)
- **WiFi state machine**: fixed logic error in `OS_STATE_CONNECTED` transition (0083ef8)
- **Code structure**: multiple readability and maintainability refactoring passes (e67642f, ee4cef9, 540d786, cf60284)

### Fixed
- Pinger: fixed `IPAddress` private-member access incompatibility with Arduino native class (538f778, 9bcb985)
- InfluxDB: fixed compile error (e1bddbc)
- `tmp_buffer` declaration conflict fixed (8541d2e)
- RS485 I2C address fix (7ccda85)
- Debug output verbosity fixed (fc78f5b)
- Memory reduction for ESP32-C5 constrained flash (efdb03)
- ESP8266 compile errors fixed (3641fe7)
- BLE hard-timeout added to prevent scanner from stalling indefinitely (7c90b1e)

### Removed
- SSL optimization flags removed — caused connectivity issues (331f16b)

---

## [2.3.3 (175)] — 2025-04-06 `tag: v233_175`

### Added
- New monitor type: **Time**
- InfluxDB always-active option

### Fixed
- OSPi: fixed compile error
- ADS1115: fixed "too many open files" leak
- MQTT subscribe fix
- Docker: added `libgpiod2`; fixed linking error
- AVR: fixed large-packet handling in option writes
- FlowPulseRateFactor calculation (credit: Ray)
- Floating-point `printf` for AVR (`snprintf_P` does not support `%f`)
- Flow alert message formatting

---

## [2.3.3 (168)] — 2025-02-18 `tag: v233_168`  

### Added
- Master-off notification events
- `lcd_dimming` support for OSPi
- `/boot/firmware/config.txt` handling

### Fixed
- Firmware update rejection when "ignore password" is set
- Flow pulse rate calculation (use `strtod` instead of `sscanf` on AVR)
- Notification message spacing
- Linux compilation error

---

## [2.3.2 (167)] — `tag: v232_167`

See git log `v231_166..v232_167` for details.

---

## Older releases

For releases prior to v2.3.2, refer to the upstream repository history at  
https://github.com/OpenSprinkler/OpenSprinkler-Firmware
