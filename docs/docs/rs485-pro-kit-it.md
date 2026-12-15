# OpenSprinkler Pro con sensori RS485 – Guida al montaggio e all'uso

Questa guida descrive un'installazione professionale completa: **OpenSprinkler Pro (DC, Ethernet)** con la
**scheda RS485 OpenSprinkler**, sensori di umidità del suolo **Truebner SMT100**, un sensore di
temperatura/umidità dell'aria **Truebner TH100**, una scatola di derivazione **TrueCon100** e un sensore pioggia **Hunter Rain-Clik**.

Pagine correlate: [Configurazione sensore analogico](analog-sensor-config-it.md), [Automazione sensori e monitor](sensor-automation-it.md),
[OpenSprinkler Pro](opensprinklerpro_it.md).

!!! tip "Guida rapida (PDF, 2 pagine)"
    [Scarica la guida rapida (inglese)](assets/rs485-pro-kit/rs485-pro-kit-quickref-en.pdf) ·
    [Guida rapida (tedesco)](assets/rs485-pro-kit/rs485-pro-kit-quickref-de.pdf)

## 1. Componenti

| Qtà | Componente | Funzione |
|---|---|---|
| 1 | OpenSprinkler Pro, variante DC, Ethernet + antenna esterna | Controller, 8 zone, ingressi sensore SN1/SN2, bus di espansione EXT |
| 1 | Alimentatore DC + cavo adattatore 7,5–12 V DC (ADPK12VDC) | Alimentazione di controller e valvole |
| 1–2 | Scheda RS485 OpenSprinkler (adattatore RS485 Truebner) | I²C → RS485/Modbus RTU, 4 morsettiere |
| 4 | Truebner SMT100 (RS485 Modbus) | Umidità del suolo, temperatura del suolo, permittività |
| 1 | Truebner TH100 (RS485 Modbus) | Temperatura dell'aria e umidità relativa |
| 1 | Truebner TrueCon100 (RS485) | Scatola di derivazione da campo, fino a 10 sensori su un unico cavo bus |
| 1 | Hunter Rain-Clik | Contatto pioggia su SN1 |
| 2+2 | Supporti guida DIN V4 | Montaggio su guida DIN del Pro e della scheda RS485 |
| 20 | Connettori in gel 3M 314 | Collegamento stagno delle valvole nel pozzetto |

!!! warning "Una sola scheda RS485 per controller"
    La scheda RS485 ha l'indirizzo I²C fisso `0x4C`. Il firmware gestisce **una** scheda per
    controller. Una seconda scheda sullo stesso controller non viene rilevata e può disturbare il
    bus I²C. **Tutte e quattro le morsettiere di una scheda sono lo stesso bus** e insieme servono fino a
    64 sensori, quindi quattro SMT100 e il TH100 stanno su una sola scheda. Se il vostro kit contiene una seconda
    scheda, tenetela come ricambio o usatela su un secondo controller.

## 2. Schema di cablaggio

![Schema di cablaggio](assets/rs485-pro-kit/wiring.svg)

## 3. Schema di alimentazione

![Distribuzione dell'alimentazione](assets/rs485-pro-kit/power.svg)

- Il controller è alimentato in **DC (7,5–24 V)** dall'alimentatore. La stessa tensione viene
  commutata sulle uscite di zona, quindi scegliete la tensione dell'alimentatore in base alle bobine delle valvole
  (la variante DC pilota anche le normali valvole a 24 V AC).
- La scheda RS485 prende i 5 V e l'I²C dal **bus EXT** del controller (cavo piatto). Non necessita
  di un'alimentazione separata.
- Il lato bus della scheda RS485 è **isolato galvanicamente**. L'alimentazione dei sensori (+5 V sulle
  morsettiere) viene attivata solo durante una misura (circa 1 s di riscaldamento), quindi i
  sensori non consumano quasi nulla tra una lettura e l'altra.
- Il Rain-Clik è un contatto passivo e necessita solo di **SN1 + GND**.

## 4. Montaggio

1. **Fissaggio.** Agganciate due supporti guida DIN V4 all'OpenSprinkler Pro e due alla scheda RS485
   e fissate entrambi sulla guida DIN. Lasciate spazio per il cavo piatto e per i pressacavi.
2. **Cavo piatto.** A tensione spenta, collegate la scheda RS485 al connettore **EXT** del
   Pro. Verificate l'orientamento (pin 1 / marcatura rossa su entrambi i lati).
3. **Ethernet e antenna.** Collegate il cavo di rete. Avvitate l'antenna esterna sulla presa
   SMA; viene usata per WiFi/BLE/Zigbee anche quando l'Ethernet è attivo.
4. **Valvole.** Collegate il filo comune di tutte le valvole a **COM** e il secondo filo di ogni valvola alla
   zona **1 … 8**. Nel pozzetto, unite i fili con i connettori in gel 3M 314
   (non spelare l'isolamento, inserire i fili fino in fondo, premere il cappuccio con una pinza).
5. **Rain-Clik.** Collegate i due fili a **SN1** e **GND**. **Mai collegare a COM.**
6. **Cavo bus.** Dalla **porta 1** della scheda RS485 posate un cavo con una coppia ritorta per A/B più
   due fili per +5 V e GND (ad es. LiYCY 2×2×0,5 mm² o cavo CAT da esterno) fino al TrueCon100.
   Lunghezza totale del cavo per bus fino a 300 m. Posate il cavo in un tubo protettivo, non accanto a cavi di rete.
7. **TrueCon100.** Collegate il cavo bus in ingresso ai morsetti di ingresso e ogni SMT100 a un'
   uscita (+ / GND / A / B, tutti in parallelo). Chiudete la scatola in modo stagno.
8. **TH100.** Collegate il TH100 direttamente alla **porta 2** della scheda RS485 (o a un'uscita libera del TrueCon100).
   Montatelo all'ombra, a 1,5–2 m dal suolo, nel suo schermo antiradiazione.
9. **Installazione degli SMT100.** Inserite i sensori verticalmente o orizzontalmente in terreno indisturbato nella
   zona radicale (di solito a 10–20 cm di profondità), con pieno contatto con il terreno e senza sacche d'aria. Non installateli
   direttamente accanto a un gocciolatore.

**Colori dei fili SMT100 / TH100 (Truebner):** marrone = alimentazione +, bianco = GND, verde = RS485 **A**,
giallo = RS485 **B**. Verificate sempre l'etichetta o la scheda tecnica del vostro lotto di sensori. Se un sensore non
risponde, come primo test invertite A e B.

!!! note "Terminazione"
    La scheda RS485 contiene già una resistenza di terminazione da 120 Ω. Per cavi corti (< 50 m)
    non serve altro. Per cavi lunghi, aggiungete 120 Ω tra A e B all'estremità opposta (nel TrueCon100).

## 5. Messa in servizio

1. Accendete l'alimentatore. Il display OLED mostra l'indirizzo IP (Ethernet).
2. Aprite l'interfaccia web o l'**app OpenSprinklerASB** ed effettuate l'accesso. Aggiornate il firmware tramite
   **Aggiornamento online (Online Update)** se viene proposta una versione più recente.
3. **Sensore pioggia:** *Impostazioni generali (Edit Options) → Sensori → Tipo sensore 1 = Pioggia (Rain)*, impostate **Normalmente Aperto (Normally Open) = disattivato**
   (il Rain-Clik è chiuso quando è asciutto). Provate con il pulsante di test del Rain-Clik (tenere premuto ≥ 30 s).
4. **Verificare la scheda RS485:** dopo aver creato il primo sensore RS485, la diagnostica del sensore non deve
   segnalare *nessun adattatore RS485* (`RS485_NO_ADAPTER`). In caso contrario, controllate il cavo piatto.

### 5.1 Assegnare gli indirizzi Modbus (un sensore alla volta)

I sensori Truebner nuovi vengono di solito consegnati con l'indirizzo Modbus **1**. Ogni sensore sul bus
necessita di un proprio indirizzo. Schema consigliato:

| Sensore | Indirizzo Modbus |
|---|---|
| SMT100 n. 1 … n. 4 | 1, 2, 3, 4 |
| TH100 | 10 |

1. Collegate **un solo sensore** al bus (scollegate gli altri sul TrueCon100).
2. In *Configurazione sensore analogico (Analog Sensor Config)* aggiungete un sensore di tipo *Truebner SMT100 RS485 Modbus, moisture mode*
   (TH100: *Truebner TH100 RS485 Modbus, humidity mode*).
3. Inserite il nuovo indirizzo in **ID Modbus (Modbus ID)** e premete **Imposta l'ID Modbus SMT100 (Set SMT100 Modbus ID)**. Confermate.
4. Etichettate il cavo del sensore con l'indirizzo, collegate il sensore successivo e ripetete.

!!! tip "Firmware 2.4.0(231) e successivi: cambiare l’indirizzo di un singolo sensore"
    Un sensore il cui indirizzo attuale è noto può essere reindirizzato mentre gli altri sensori
    restano collegati: con l’**Assistente sensori** dell’app (opzione *Il sensore ha un indirizzo noto*) oppure
    `/sa?pw=...&nr=<sensor>&id=<new>&from=<current>`. Solo il broadcast per un sensore nello stato di fabbrica
    o con indirizzo sconosciuto richiede ancora che sia l’unico sul bus. Per gli SMT100 nel
    substrato l’assistente crea anche il sensore di umidità del substrato, vedi [Crop Steering](crop-steering-it.md).

### 5.2 Creare i sensori

| Nome (esempio) | Tipo | ID Modbus | Intervallo |
|---|---|---|---|
| Umidità aiuola 1 | Truebner SMT100 RS485 Modbus, moisture mode | 1 | 300 s |
| Temp. suolo aiuola 1 | Truebner SMT100 RS485 Modbus, temperature mode | 1 | 900 s |
| Umidità aiuole 2–4 | … moisture mode | 2, 3, 4 | 300 s |
| Umidità aria | Truebner TH100 RS485 Modbus, humidity mode | 10 | 300 s |
| Temperatura aria | Truebner TH100 RS485 Modbus, temperature mode | 10 | 300 s |

Attivate **Registro (Log)** per i grafici storici. Umidità e temperatura dello stesso SMT100 sono due voci
sensore con lo stesso ID Modbus. Facoltativamente create un **gruppo di sensori** (min/max/media) su più
sensori di umidità.

## 6. Usare i sensori per l'irrigazione

- **Regolazioni programma (Program Adjustments):** collegate un sensore di umidità a un programma. Definite i valori *min/max*: sotto
  *min* il programma funziona al 100 % (o più), sopra *max* viene ridotto allo 0 %. Esempio per terreno franco-sabbioso:
  min 15 %, max 30 % VWC.
- **Monitor (Monitoraggio e controllo):** ad es. fermare o bloccare una zona quando l'umidità supera il 35 %, oppure avvisare quando la temperatura dell'aria
  scende sotto i 2 °C (gelo). Vedere [Automazione sensori e monitor](sensor-automation-it.md).
- Il Rain-Clik funziona in modo indipendente tramite SN1 e ferma tutte le zone per cui non è impostato
  *Ignora Sensore 1 (Ignore Sensor 1)*.

## 7. Risoluzione dei problemi

| Sintomo | Verifica |
|---|---|
| Diagnostica: nessun adattatore RS485 | Orientamento del cavo piatto, una sola scheda RS485 collegata, riavviare il controller |
| Un sensore non mostra alcun valore | A/B invertiti, indirizzo errato o duplicato, +5 V/GND sul TrueCon100, lunghezza del cavo |
| Tutti i sensori in errore | Cortocircuito sul cavo bus, acqua nel TrueCon100, terminazione a entrambe le estremità di un cavo corto |
| Valori di umidità errati | Sacche d'aria intorno al sensore, sensore nella ghiaia o direttamente sul gocciolatore |
| Il Rain-Clik non reagisce | Tipo SN1 = Pioggia, Normalmente Aperto = disattivato, cablaggio SN1 + GND |

Dettagli hardware e API per i tipi RS485: [Configurazione sensore analogico](analog-sensor-config-it.md).
