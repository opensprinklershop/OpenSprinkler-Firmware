# CH390 Ethernet (WCH CH390H/D)

Stand: 2.4.0(231), Branch `feature/ch390-ethernet`. Vorlage: Upstream-Firmware 2.2.1(7)
(`OpenSprinkler/OpenSprinkler-Firmware`, Tag `221(7)`).

Das CH390-Modul ist pinkompatibel zum W5500-Modul und soll es bei OpenSprinkler ablösen.
Die Firmware erkennt den Chip beim Start selbst; es gibt keine Option dafür.

## Erkennung

Vor der W5500-Erkennung werden die Register `0x28..0x2B` gelesen (VID `1C00`, PID `9151`),
mit 1 MHz und ohne einen Schreibzugriff. Ein W5500, ein ENC28J60 oder ein leerer Bus liefern
andere Werte und laufen wie bisher weiter.

| Plattform | Reihenfolge | Stelle |
|---|---|---|
| OS 3.x (ESP8266), `hw_rev==2` | ENC28J60 → CH390 → W5500 | `init_CH390()` in `OpenSprinkler.cpp` |
| OS 3.x (ESP8266), `hw_rev>=3` | CH390 → W5500 | `init_CH390()` |
| OS 4 Pro (ESP32-C5) | CH390 → W5500 | `eth_ch390_probe()` in `start_ether()` |

Auf dem ESP8266 stellt `init_CH390()` nach einem Fehlschlag den 20-MHz-Takt wieder her
(`endTransaction()` setzt den Bus dort nicht zurück).

## Treiber

| | ESP8266 | ESP32-C5 |
|---|---|---|
| Code | `eth_ch390.cpp` (`CH390Raw` unter `LwipIntfDev`) | `lib/ch390` (Espressif `esp_eth`-Treiber 0.4.1 + Upstream-Patches) + `CH390Interface` in `eth_ch390.cpp` |
| Empfang | Polling durch `LwipIntfDev` | IRQ (`PIN_ETHER_IRQ`), zusätzlich periodische Kontrolle |
| SPI | Arduino-`SPI` mit Transaktionen, 10 MHz | ESP-IDF-Gerät auf `SPI2_HOST` (geteilt mit dem externen Flash), 10 MHz |
| Speicher | Netif wird nur bei erkanntem Chip per `new` angelegt | statisches `CH390Interface`, Treiber-Task wie beim W5500 |
| MAC-Adresse | wie W5500 (`load_hardware_mac(…, true)`) | wie W5500 (`ESP_MAC_ETH`, lokal abgeleitet) |
| Link | Auto-Negotiation | Auto-Negotiation (das erzwungene 100M-Vollduplex gilt nur für den W5500) |

`OSEthernet` (`OSEthernet.h`) verteilt alle Aufrufe über `isCH390`/`isW5500`.

## Selbstheilung

Die Regeln stehen in `lib/ch390/include/ch390_health.h` und gelten für beide Plattformen
(Details: `lib/ch390/PATCHES.md`):

- Empfangspfad zurücksetzen höchstens einmal pro Sekunde (ungültiges Ready-Byte, ungültiger
  Frame-Kopf, festhängender RX-Ring).
- MAC neu initialisieren nach drei Fehlern in zehn Sekunden oder drei fehlgeschlagenen
  Registerprüfungen (1 Hz: Chip-ID, MAC-Adresse, RX-Enable); frühestens alle 30 s, nach
  Fehlschlägen verdoppelt bis 5 min. Netif, DHCP-Zustand und IP bleiben erhalten.
- Kein Neustart des Controllers, kein Eingriff in die Bewässerung; ein gezogenes Kabel zählt
  nicht als Chipfehler.

ESP8266: `eth_ch390_loop()` in `do_loop()` führt Prüfung und Neuinitialisierung aus und fordert
danach einen MQTT-Neustart an. ESP32: läuft im Treiber-Task. Die W5500-Routinen
(`eth_w5500_phy_reset()`, `eth_w5500_recover()`, `/cv?ethpd=`) fassen einen CH390 auf dem
ESP8266 nicht an; auf dem ESP32 gilt `esp_eth_stop()/start()` aus `eth_w5500_loop()` (Netzwerk-Check,
`/cv?ethrst=1`) für beide Chips.

## Diagnose (`/db`)

Bei aktivem Ethernet zusätzlich `isCH390` (ESP32 jetzt auch `isW5500`). Mit CH390:
`ch_diag_valid`, `ch_bad_ready`, `ch_bad_header`, `ch_rx_errors`, `ch_rx_resets`,
`ch_tx_timeouts`, `ch_health_failures`, `ch_recoveries`, `ch_recovery_failures`, `ch_fault`
(1 Ready, 2 Kopf, 3 TX-Timeout, 4 Registerprüfung, 5 RX-Ring), `ch_fault_ms`, `ch_pending`,
`ch_rx_deferred`, `ch_empty_ready`, `ch_rx_incomplete`. Feldnamen wie Upstream.

## Unterschiede zu Upstream

- Upstream (OS 4, ESP32-C6) fährt den CH390 über Arduino-`SPIClass` mit eigenem SPI-Callback und
  senkt die Treiberstärke von SCK/MOSI (`GPIO_DRIVE_CAP_0`). Der OS 4 Pro nutzt den
  ESP-IDF-Bus direkt; die Treiberstärke bleibt unverändert, weil der externe Flash am selben Bus
  hängt. Bei SPI-Fehlern am Modul zuerst hier ansetzen.
- Upstream pulst beim OS 4 die RESET-Leitung vor der Erkennung. Beim OS 4 Pro hängt RESET fest
  an EN (`PIN_ETHER_RESET -1`), der Treiber setzt nur per Software zurück.
- Upstreams `ManagedEthernet`/`GatedEthernetRaw` (Netif beim WLAN-Rückfall stilllegen) und die
  `OS_ETH_DIAGNOSTICS`-Bench-Kommandos sind nicht übernommen.
- Upstream wartet beim Start bis zu 10 s auf den Link; hier bleibt der Start nicht blockierend.

## Offen

Mit echter Hardware noch nicht geprüft (Stand 13.12.2026, Muster von Ray unterwegs): Erkennung,
DHCP, Dauerlast, Kabel ziehen/stecken auf OS 3.x und OS 4 Pro, OTA über CH390.
