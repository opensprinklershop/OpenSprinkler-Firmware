# Zugangsschlüssel pro Person (Firmware, Stufe 3)

Stand: 2026-11-28, Branch `feature/access-keys`. Teil des Konzepts „Kundenlogin,
Einladungslink und Zugangsschlüssel“ (App: Cloud-Sync und Einladung, Server:
`opensprinkler-site-sync`, OS Business: Einwilligung = Schlüssel).

## Ziel

Ein Gerät kennt bisher nur das Gerätepasswort. Wer einer einzelnen Person (Händler,
Gärtner, Familienmitglied) den Zugang entziehen will, muss das Passwort für alle
ändern. Zugangsschlüssel ergänzen das Passwort:

- bis zu 8 Schlüssel pro Gerät, jeweils mit Bezeichnung und Rolle,
- einzeln löschbar,
- das Gerätepasswort bleibt **immer** gültig und ist der Generalschlüssel des
  Eigentümers. Niemand kann sich über Schlüssel aussperren.

Plattform: zunächst nur ESP32 (OpenSprinkler Pro, ESP32-C5), Makro `OS_ACCESS_KEYS`
in `defines.h` (abschaltbar mit `-D OS_ACCESS_KEYS_DISABLE`). ESP8266 und OSPi sind
im Verhalten unverändert; dort wird außer der 1-Byte-Variablen `g_auth_role` nichts
übersetzt.

## Schlüssel und Anmeldung

- Das Gerät erzeugt den Schlüssel (`esp_fill_random`, 15 Byte = 120 Bit) und zeigt
  ihn **genau einmal** in der Antwort von `/kc`. Format:
  `osk-` + Base32 (RFC 4648, Kleinbuchstaben `a–z`, `2–7`) in 6 Vierergruppen, z. B.
  `osk-aaaq-eaye-auda-ocaj-bifq-ydio` (33 Zeichen).
- Anmeldung wie mit einem Passwort: Der Client sendet `pw=md5hex(schlüssel)`.
  Jede bestehende App kann einen Schlüssel also im Passwortfeld verwenden. Der
  Schlüssel muss exakt so eingegeben werden, wie er angezeigt wurde (klein, mit
  Bindestrichen), weil der Client den MD5 bildet.
- Gespeichert wird je Schlüssel ein zufälliger 16-Byte-Salt und
  `sha256(salt || md5hex)` (md5hex in Kleinbuchstaben). Der Schlüssel selbst und
  sein MD5 werden nie gespeichert. Der Vergleich läuft in konstanter Zeit über alle
  Einträge (kein früher Abbruch).
- `process_password()` prüft **zuerst** das Gerätepasswort (Rolle Eigentümer), erst
  danach die Schlüssel. `g_auth_role` hält die Rolle der laufenden Anfrage und wird
  zu Beginn jeder Prüfung zurückgesetzt.

## Rollen

| Rolle | Wert | Darf |
|---|---|---|
| Eigentümer (Gerätepasswort) | 0 (`akr`) | alles |
| Lesen | 1 | alle lesenden Endpunkte |
| Steuern | 2 | Lesen + Stationen/Programme starten, stoppen, bearbeiten, Regenverzögerung, Pause, Neustart, Sensoren, Monitore, Zigbee-/BLE-Kopplung |
| Steuern + Firmware | 3 | Steuern + Firmware- und UI-Update |

Prüfung zentral in `ak_required_role()` (access_keys.cpp) nach Pfad, bei zwei
Endpunkten zusätzlich nach Parameter. Unbekannte Pfade verlangen den Eigentümer
(sicherer Standard), neue Endpunkte sind also erst nach Eintrag in die Tabelle für
Schlüssel erreichbar.

| Mindestrolle | Endpunkte |
|---|---|
| 1 Lesen | `jc jp jo js jn je jl ja jw su sl sg so sd se sf du sh ap ml mt nl ir zs zd bd jm rk uc us ul` (nur Status), `jsn jsd jsl jpa` |
| 2 Steuern | `cv` (außer `update`, `ap`, `ethpd`), `dp cp cr mp up cm cs dl pq sc sr sa sn sb sx db dg au mc od zj zl zg zo zc bs bc fy gl csn dsn dsl`, `ul?check=1` |
| 3 Steuern + Firmware | `uu`, `iw`, `cv?update=1`, `ul?install=1`, `ul?remove=1`, Port 8080 `/update` und `/uf` |
| nur Eigentümer | `sp co cu is ig ub fc ga tg tl td ta tc tx mm md mk rp ru ka kc kd`, `cv?ap=1`, `cv?ethpd=`, alle nicht aufgeführten Pfade, MQTT-Befehle, `/mcp` |

Begründungen:

- `/co` komplett nur Eigentümer: Optionen enthalten Netzwerk, OTC, MQTT, E-Mail,
  JavaScript-URL und EN18031-relevante Einstellungen. Eine Aufteilung nach Feldern
  wäre fehleranfällig. Ein Schlüssel kann also z. B. Standort oder Wetteranpassung
  nicht ändern.
- `/cu` (JavaScript-URL) nur Eigentümer: Wer die UI-Quelle umstellt, kann jede
  Eingabe im Browser mitlesen.
- `/ub`, Zugangsdaten-Endpunkte (`ig`, `fc`, `ga`), Zertifikate und Matter/RainMaker-
  Kopplung nur Eigentümer: Sie geben Geheimnisse heraus oder koppeln Dritte dauerhaft.
- `/jc` maskiert bei Schlüssel-Anmeldung das OTC-Token (`"token":"********"`), weil
  es die Cloud-Identität des Geräts ist.
- `/mcp` und MQTT-Befehle akzeptieren weiterhin nur das Gerätepasswort.

Verweigerung: Ergebnis 48 (`HTML_NOT_PERMITTED`, `{"result":48,"item":"role"}`).
Eine gültige Anmeldung mit zu kleiner Rolle zählt nicht als Fehlversuch.

## Endpunkte

Nur mit dem Gerätepasswort aufrufbar.

| Aufruf | Antwort |
|---|---|
| `/ka?pw=` | `{"keys":[{"id":1,"label":"…","role":2,"created":<unix>,"used":<unix\|0>}],"max":8}` |
| `/kc?pw=&label=<urlenc>&role=1\|2\|3` | `{"result":1,"id":3,"key":"osk-…"}`; 16 = `role` fehlt, 17 = Rolle ungültig oder Liste voll (`item` `role` bzw. `max`), 18 = Datei unbekannter Version, 65 = Schreiben fehlgeschlagen |
| `/kd?pw=&id=3` | `{"result":1}`; 16 = `id` fehlt, 17 = unbekannte id |
| `/jo` | zusätzlich `"akr":0..3` (Rolle der aktuellen Anmeldung, 0 = Gerätepasswort) |

`created` und `used` sind Unix-Zeit (UTC), 0 = Uhr nicht gestellt bzw. nie benutzt.
Bezeichnungen: max. 24 Byte UTF-8, Anführungszeichen, Backslash und Steuerzeichen
werden entfernt, nicht mitten in einem UTF-8-Zeichen abgeschnitten.

Hinweis: Ein über die OTC-Cloud angelegter Schlüssel läuft durch das Relay. Wenn
möglich Schlüssel im LAN anlegen.

## Dateiformat `/akeys.dat` (LittleFS)

Little Endian, Header 8 Byte, danach `count` Datensätze à 88 Byte.

| Feld | Typ | Inhalt |
|---|---|---|
| magic | u32 | `0x4B41534F` („OSAK“) |
| version | u8 | 1 |
| count | u8 | 0–8 |
| rsv | u16 | 0 |
| **Datensatz** | | |
| id | u8 | 1–255, stabil |
| role | u8 | 1–3 |
| flags, rsv | u8, u8 | 0 |
| created | u32 | Unix-Zeit UTC |
| used | u32 | letzte Anmeldung, Unix-Zeit UTC |
| label | char[25] | NUL-terminiert |
| pad | u8[3] | 0 |
| salt | u8[16] | zufällig |
| hash | u8[32] | `sha256(salt \|\| md5hex)` |

- Unbekanntes Magic, unbekannte Version oder unpassende Größe: Die Datei wird
  ignoriert (keine Schlüssel gültig) und **nicht** überschrieben; `/kc` und `/kd`
  melden 18 bzw. 17. Eine spätere Firmware kann sie dann lesen.
- Datensätze mit ungültiger Rolle oder id 0 werden übersprungen.
- Schreiben: neue Datei `/akeys.tmp`, dann Umbenennen über `/akeys.dat`. So bleibt
  kein Hash eines gelöschten Schlüssels in einer längeren alten Datei stehen, und
  ein Stromausfall hinterlässt keine halbe Datei. Der letzte Schlüssel gelöscht =
  Datei gelöscht.
- `used` wird im RAM aktualisiert und höchstens stündlich (bei der nächsten
  Anmeldung danach) sowie bei jedem Anlegen/Löschen gespeichert.

## Speicher

Keine statischen Arrays. Der Cache (`8 × 88 = 704` Byte max.) liegt auf dem Heap
und wird erst angelegt, wenn `/akeys.dat` existiert bzw. ein Schlüssel angelegt
wird. Ohne Schlüssel kostet die Funktion nur die Rollentabelle im Flash und einen
`file_exists()` bei der ersten fehlgeschlagenen Passwortprüfung nach dem Start.

## Lebenszyklus

| Ereignis | Schlüssel |
|---|---|
| `/sp` (Passwort ändern) | bleiben gültig |
| Werksreset (`factory_reset()`, auch bei Wechsel der Hauptversion) | werden gelöscht (`ak_clear_all()`), weil ein zurückgesetztes Gerät oft den Besitzer wechselt |
| Firmware-Update gleicher Hauptversion | bleiben erhalten |
| Downgrade auf Firmware ohne Schlüssel | Datei bleibt liegen, wird ignoriert; nur das Gerätepasswort gilt |

## EN 18031 (Bezug zu `EN18031_COMPLIANCE`)

- ACM/AUM: Schlüssel sind zusätzliche, einzeln widerrufbare Authentisierungsmittel
  mit Rollen (geringste Rechte). Das Gerätepasswort bleibt Pflicht für die
  Verwaltung (`/ka /kc /kd`, `/sp`).
- Brute-Force-Sperre: Fehlversuche mit Schlüsseln laufen über dieselbe Sperre
  (`en18031_login_fail`, 5 Fehlversuche in 5 Minuten → 30 s gesperrt).
- SSM: Speicherung nur als gesalzener SHA-256; der Schlüssel wird einmalig
  angezeigt. Die Entropie (120 Bit) macht Offline-Angriffe auf den Hash aussichtslos.
- Werksreset löscht alle Schlüssel (keine Restzugänge des Vorbesitzers).
- `06_EN18031_Selbstbewertung.md` (CE-Ordner) bei Freigabe um diesen Punkt ergänzen.

## Abwärtskompatibilität

- Alte Apps: Schlüssel als Passwort eingeben, sonst nichts nötig. `akr` ist ein
  neues Feld in `/jo`; Clients ignorieren unbekannte Felder.
- Alte Firmware: Die App erkennt Unterstützung an `akr` in `/jo`.
- Eine Schlüssel-Anmeldung in der Web-UI bekommt bei nicht erlaubten Aktionen
  Ergebnis 48; die UI sollte für `akr > 0` Eigentümerfunktionen ausblenden.

## OS Business

Einwilligung des Kunden = Kunde legt für den Händler einen Schlüssel mit der
gewünschten Rolle an (none = kein Schlüssel, read = 1, control = 2,
control+firmware = 3) und übergibt ihn an OS Business. Widerruf = Kunde löscht den
Schlüssel mit `/kd`; der Händler verliert den Zugang sofort, ohne dass sich das
Gerätepasswort ändert. Konten vom Typ `enterprise` (eigene Anlagen) brauchen keinen
Kundenschlüssel und dürfen weiter das Gerätepasswort nutzen.

## Test

- Nativ: `g++ -std=c++17 -DAK_NATIVE_TEST -I. tools/test_access_keys.cpp access_keys.cpp -lcrypto -o /tmp/ak_test && /tmp/ak_test`
  (Schlüsselformat, MD5-Normalisierung, Hash gegen Python-Referenz, Dateiformat
  inkl. unbekannter Version, Bezeichnungen, Rollenmatrix).
- Am Gerät (noch offen): Schlüssel je Rolle anlegen, `/jo` → `akr`, verbotene
  Endpunkte → 48, Löschen → 2 (unauthorized), Werksreset, Sperre nach 5 falschen
  Schlüsseln, Update über Port 8080 nur mit Rolle 3.
