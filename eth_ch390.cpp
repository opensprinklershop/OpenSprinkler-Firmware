/* OpenSprinkler Unified Firmware
 *
 * WCH CH390H/D wired Ethernet support. See eth_ch390.h.
 *
 * The ESP8266 raw-frame driver is ported from the upstream OpenSprinkler
 * firmware 2.2.1(7) (drivers/ch390_raw.cpp); its register setup and frame
 * handling follow Espressif's Apache-2.0 CH390 driver:
 * https://github.com/espressif/esp-eth-drivers/tree/master/ch390
 * The ESP32 part wraps that driver (lib/ch390) in an Arduino NetworkInterface.
 */
#include "defines.h"

#if defined(ESP8266) || defined(ESP32)

#include "eth_ch390.h"
#include "OpenSprinkler.h"

extern bool useEth;

namespace {
constexpr uint8_t kVidLowReg = 0x28;   // VIDL, VIDH, PIDL, PIDH = 00 1C 51 91
inline bool ch390_id_matches(const uint8_t *id) {
	return id[0] == 0x00 && id[1] == 0x1C && id[2] == 0x51 && id[3] == 0x91;
}
}

#if defined(ESP8266)

namespace {

constexpr uint32_t kSpiClockHz = CH390_SPI_CLOCK_HZ;

constexpr uint8_t kNcr = 0x00;
constexpr uint8_t kNsr = 0x01;
constexpr uint8_t kTcr = 0x02;
constexpr uint8_t kRcr = 0x05;
constexpr uint8_t kEpcr = 0x0B;
constexpr uint8_t kEpar = 0x0C;
constexpr uint8_t kEpdrl = 0x0D;
constexpr uint8_t kEpdrh = 0x0E;
constexpr uint8_t kWcr = 0x0F;
constexpr uint8_t kPar = 0x10;
constexpr uint8_t kMar = 0x16;
constexpr uint8_t kGpr = 0x1F;
constexpr uint8_t kRxWriteLow = 0x24;
constexpr uint8_t kRxWriteHigh = 0x25;
constexpr uint8_t kVidLow = 0x28;
constexpr uint8_t kVidHigh = 0x29;
constexpr uint8_t kPidLow = 0x2A;
constexpr uint8_t kPidHigh = 0x2B;
constexpr uint8_t kTcr2 = 0x2D;
constexpr uint8_t kTxChecksumControl = 0x31;
constexpr uint8_t kRxChecksumControl = 0x32;
constexpr uint8_t kInterruptControl = 0x39;
constexpr uint8_t kRxLengthControl = 0x52;
constexpr uint8_t kBroadcastControl = 0x53;
constexpr uint8_t kInterruptClockControl = 0x54;
constexpr uint8_t kMemoryPointerControl = 0x55;
constexpr uint8_t kMemoryReadNoIncrement = 0x70;
constexpr uint8_t kMemoryRead = 0x72;
constexpr uint8_t kRxReadLow = 0x74;
constexpr uint8_t kRxReadHigh = 0x75;
constexpr uint8_t kMemoryWrite = 0x78;
constexpr uint8_t kTxLengthLow = 0x7C;
constexpr uint8_t kTxLengthHigh = 0x7D;
constexpr uint8_t kInterruptStatus = 0x7E;
constexpr uint8_t kInterruptMask = 0x7F;

constexpr uint8_t kNcrReset = 0x01;
constexpr uint8_t kNsrLink = 0x40;
constexpr uint8_t kTcrTxRequest = 0x01;
constexpr uint8_t kRcrDiscardCrcError = 0x10;
constexpr uint8_t kRcrAllMulticast = 0x08;
constexpr uint8_t kRcrReceiveEnable = 0x01;
constexpr uint8_t kTcr2RetryLateCollision = 0x40;
constexpr uint8_t kPointerResetTx = 0x02;
constexpr uint8_t kPointerResetRx = 0x01;
constexpr uint8_t kInterruptPointerAutoReturn = 0x80;
constexpr uint8_t kClearInterruptStatus = 0x2F;
constexpr uint8_t kReceiveErrorMask = 0xBF;

constexpr uint8_t kPhySelect = 0x40;
constexpr uint8_t kPhyBmcr = 0x00;
constexpr uint8_t kPhyId1 = 0x02;
constexpr uint8_t kPhyId2 = 0x03;
constexpr uint16_t kBmcrReset = 0x8000;
constexpr uint16_t kBmcrAutoNegotiation = 0x1000;
constexpr uint16_t kBmcrPowerDown = 0x0800;
constexpr uint16_t kBmcrIsolate = 0x0400;
constexpr uint16_t kBmcrRestartAutoNegotiation = 0x0200;

constexpr uint16_t kEthernetCrcLength = 4;
constexpr uint16_t kMaximumWireFrameLength = 1522;

struct RxHeader {
	uint8_t flag;
	uint8_t status;
	uint8_t lengthLow;
	uint8_t lengthHigh;
};

}  // namespace

bool eth_ch390_probe(SPIClass &spi, int8_t cs, uint32_t clock_hz) {
	SPISettings settings(clock_hz, MSBFIRST, SPI_MODE0);
	pinMode(cs, OUTPUT);
	digitalWrite(cs, HIGH);

	// Identification is read-only: no CH390 reset commands on W5500/empty buses.
	uint8_t id[4];
	for (uint8_t i = 0; i < 4; i++) {
		spi.beginTransaction(settings);
		digitalWrite(cs, LOW);
		spi.transfer((kVidLowReg + i) & 0x7F);
		id[i] = spi.transfer(0x00);
		digitalWrite(cs, HIGH);
		spi.endTransaction();
	}
	DEBUG_PRINTF("[ETH] CH390 probe: VID=%02X%02X PID=%02X%02X\n", id[1], id[0], id[3], id[2]);
	return ch390_id_matches(id);
}

CH390Raw::CH390Raw(int8_t cs, SPIClass& spi, int8_t intr)
		: _spi(spi),
			_settings(kSpiClockHz, MSBFIRST, SPI_MODE0),
			_cs(cs),
			_pendingWireLength(0) {
	(void)intr;
}

uint8_t CH390Raw::readRegister(uint8_t address) {
	_spi.beginTransaction(_settings);
	digitalWrite(_cs, LOW);
	_spi.transfer(address & 0x7F);
	const uint8_t value = _spi.transfer(0x00);
	digitalWrite(_cs, HIGH);
	_spi.endTransaction();
	return value;
}

void CH390Raw::writeRegister(uint8_t address, uint8_t value) {
	_spi.beginTransaction(_settings);
	digitalWrite(_cs, LOW);
	_spi.transfer(0x80 | (address & 0x7F));
	_spi.transfer(value);
	digitalWrite(_cs, HIGH);
	_spi.endTransaction();
}

void CH390Raw::readMemory(uint8_t* buffer, uint16_t length) {
	_spi.beginTransaction(_settings);
	digitalWrite(_cs, LOW);
	_spi.transfer(kMemoryRead);
	while (length-- != 0) {
		*buffer++ = _spi.transfer(0x00);
	}
	digitalWrite(_cs, HIGH);
	_spi.endTransaction();
}

void CH390Raw::writeMemory(const uint8_t* buffer, uint16_t length) {
	_spi.beginTransaction(_settings);
	digitalWrite(_cs, LOW);
	_spi.transfer(0x80 | kMemoryWrite);
	while (length-- != 0) {
		_spi.transfer(*buffer++);
	}
	digitalWrite(_cs, HIGH);
	_spi.endTransaction();
}

void CH390Raw::discardMemory(uint16_t length) {
	uint8_t scratch[32];
	while (length != 0) {
		const uint16_t chunk = length > sizeof(scratch) ? sizeof(scratch) : length;
		readMemory(scratch, chunk);
		length -= chunk;
	}
}

bool CH390Raw::probe() {
	return eth_ch390_probe(_spi, _cs, CH390_PROBE_SPI_CLOCK_HZ);
}

bool CH390Raw::waitPhyReady(uint32_t timeoutUs) {
	const uint32_t started = micros();
	while ((readRegister(kEpcr) & 0x01) != 0) {
		if (micros() - started >= timeoutUs) {
			return false;
		}
		delayMicroseconds(50);
	}
	return true;
}

bool CH390Raw::readPhy(uint8_t reg, uint16_t& value) {
	if (!waitPhyReady(2000)) {
		return false;
	}
	writeRegister(kEpar, kPhySelect | (reg & 0x1F));
	writeRegister(kEpcr, 0x0C);  // Select PHY and begin a read.
	if (!waitPhyReady(2000)) {
		return false;
	}
	value = (static_cast<uint16_t>(readRegister(kEpdrh)) << 8) |
					readRegister(kEpdrl);
	return true;
}

bool CH390Raw::writePhy(uint8_t reg, uint16_t value) {
	if (!waitPhyReady(2000)) {
		return false;
	}
	writeRegister(kEpar, kPhySelect | (reg & 0x1F));
	writeRegister(kEpdrl, value & 0xFF);
	writeRegister(kEpdrh, value >> 8);
	writeRegister(kEpcr, 0x0A);  // Select PHY and begin a write.
	return waitPhyReady(2000);
}

bool CH390Raw::initializePhy() {
	if (!writePhy(kPhyBmcr, kBmcrReset)) {
		return false;
	}

	uint16_t bmcr = 0;
	const uint32_t started = millis();
	do {
		if (!readPhy(kPhyBmcr, bmcr)) {
			return false;
		}
		if ((bmcr & kBmcrReset) == 0) {
			break;
		}
		delay(1);
	} while (millis() - started < 500);

	if ((bmcr & kBmcrReset) != 0) {
		return false;
	}

	bmcr &= ~(kBmcrPowerDown | kBmcrIsolate);
	bmcr |= kBmcrAutoNegotiation | kBmcrRestartAutoNegotiation;
	if (!writePhy(kPhyBmcr, bmcr)) {
		return false;
	}

	uint16_t phyId1 = 0;
	uint16_t phyId2 = 0;
	if (!readPhy(kPhyId1, phyId1) || !readPhy(kPhyId2, phyId2)) {
		return false;
	}
	DEBUG_PRINTF("CH390 PHY ID: 0x%04X 0x%04X\n", phyId1, phyId2);
	const uint32_t oui = (static_cast<uint32_t>(phyId1) << 6) |
							         ((phyId2 >> 10) & 0x3F);
	const uint8_t model = (phyId2 >> 4) & 0x3F;
	if (oui != 0x1CDC64 || model != 0x01) {
		DEBUG_PRINTF("CH390 unexpected PHY: 0x%06lX/%u\n",
							   static_cast<unsigned long>(oui), model);
		return false;
	}
	return true;
}

bool CH390Raw::begin(const uint8_t* macAddress) {
	if (!macAddress || _busy) return false;
	memcpy(_mac, macAddress, sizeof(_mac));
	_busy = true;
	bool ok = initialize();
	_busy = false;
	return ok;
}

bool CH390Raw::initialize() {
	ch390_rx_progress(&_health);
	_pendingWireLength = 0;
	pinMode(_cs, OUTPUT);
	digitalWrite(_cs, HIGH);
	_spi.begin();

	if (!probe()) {
		DEBUG_PRINTLN(F("CH390 identity check failed"));
		return false;
	}

	writeRegister(kNcr, kNcrReset);
	const uint32_t started = millis();
	while (readRegister(kNcr) & kNcrReset) {
		if ((uint32_t)(millis() - started) >= 250) return false;
		delay(1);
	}
	writeRegister(kGpr, 0);
	delay(10);

	// Conservative MAC defaults. lwIP computes checksums, so hardware checksum
	// offload remains disabled. Accept multicast to support common local-network
	// protocols in addition to DHCP broadcast traffic.
	writeRegister(kNcr, 0x00);
	writeRegister(kWcr, 0x00);
	writeRegister(kTcr, 0x00);
	writeRegister(kRcr, kRcrDiscardCrcError | kRcrAllMulticast);
	writeRegister(kTcr2, kTcr2RetryLateCollision);
	writeRegister(kTxChecksumControl, 0x00);
	writeRegister(kRxChecksumControl, 0x00);
	writeRegister(kInterruptControl, 0x00);
	writeRegister(kInterruptClockControl, 0x00);
	writeRegister(kRxLengthControl, 0x98);  // Reject frames longer than 1536 B.
	writeRegister(kNsr, 0x2C);  // Clear wake and completed-transmit status.

	writeRegister(kBroadcastControl, 0x00);
	for (uint8_t i = 0; i < 7; ++i) {
		writeRegister(kMar + i, 0x00);
	}
	writeRegister(kMar + 7, 0x80);  // Accept Ethernet broadcasts.

	for (uint8_t i = 0; i < 6; ++i) {
		writeRegister(kPar + i, _mac[i]);
	}
	DEBUG_PRINTF("CH390 MAC=%02X:%02X:%02X:%02X:%02X:%02X\n",
							 _mac[0], _mac[1], _mac[2], _mac[3], _mac[4], _mac[5]);

	if (!initializePhy()) {
		DEBUG_PRINTLN(F("CH390 PHY initialization failed"));
		return false;
	}

	writeRegister(kMemoryPointerControl, kPointerResetTx | kPointerResetRx);
	writeRegister(kInterruptStatus, kClearInterruptStatus);
	writeRegister(kInterruptMask, kInterruptPointerAutoReturn);
	writeRegister(kRcr, kRcrDiscardCrcError | kRcrAllMulticast |
							            kRcrReceiveEnable);
	DEBUG_PRINTLN(F("CH390 initialized with RX polling"));
	return true;
}

void CH390Raw::end() {
	writeRegister(kInterruptMask, 0x00);
	writeRegister(kRcr, readRegister(kRcr) & ~kRcrReceiveEnable);
}

bool CH390Raw::isLinked() {
	if (_busy || _health.diag.pending) return false;
	const uint8_t nsr = readRegister(kNsr);
	return nsr != 0xFF && (nsr & kNsrLink) != 0;
}

bool CH390Raw::service() {
	const uint32_t now = millis();
	if (_busy || (uint32_t)(now - _lastHealthCheck) < 1000) return false;
	_lastHealthCheck = now;
	ch390_health_sample(&_health, healthy(), now);
	if (!ch390_recovery_due(&_health, now)) return false;
	// Guard cooperative lwIP callbacks during initialize()'s bounded waits.
	// Reinitialize only RawDev; the existing netif, DHCP state and callbacks stay.
	_busy = true;
	const bool ok = initialize() && healthy();
	_busy = false;
	ch390_recovery_result(&_health, ok);
	return ok;
}

bool CH390Raw::healthy() {
	// No link/IP/cloud tests here: only stable identity and configured MAC state.
	bool good = readRegister(kVidLow) == 0 && readRegister(kVidHigh) == 0x1C &&
							readRegister(kPidLow) == 0x51 && readRegister(kPidHigh) == 0x91 &&
							(readRegister(kRcr) & kRcrReceiveEnable);
	for (uint8_t i = 0; i < 6; ++i) good = (readRegister(kPar + i) == _mac[i]) && good;
	return good;
}

uint16_t CH390Raw::sendFrame(const uint8_t* data, uint16_t length) {
	if (_busy || _health.diag.pending) return 0;
	if (!isLinked()) { _health.tx_busy = false; return 0; }
	if (length == 0 || length > 1518) {
		return 0;
	}

	const uint32_t started = micros();
	while ((readRegister(kTcr) & kTcrTxRequest) != 0) {
		if (micros() - started > 20000) {
			DEBUG_PRINTLN(F("CH390 TX busy timeout"));
			ch390_tx_timeout(&_health, isLinked(), millis());
			return 0;
		}
		delayMicroseconds(10);
	}

	_health.tx_busy = false;
	writeMemory(data, length);
	writeRegister(kTxLengthLow, length & 0xFF);
	writeRegister(kTxLengthHigh, length >> 8);
	writeRegister(kTcr, readRegister(kTcr) | kTcrTxRequest);
	return length;
}

void CH390Raw::resetReceivePath() {
	ch390_rx_progress(&_health);
	_pendingWireLength = 0;
	if (!ch390_allow_rx_reset(&_health, millis())) return;
	const uint8_t rcr = readRegister(kRcr);
	writeRegister(kRcr, rcr & ~kRcrReceiveEnable);
	delayMicroseconds(1000);
	writeRegister(kMemoryPointerControl, kPointerResetRx);
	writeRegister(kInterruptStatus, kClearInterruptStatus);
	writeRegister(kRcr, rcr | kRcrReceiveEnable);
	_pendingWireLength = 0;
}

bool CH390Raw::receivePointers(uint16_t& read, uint16_t& write) {
	read = (uint16_t(readRegister(kRxReadHigh)) << 8) | readRegister(kRxReadLow);
	for (unsigned attempt = 0; attempt < 3; ++attempt) {
		uint8_t high = readRegister(kRxWriteHigh);
		uint8_t low = readRegister(kRxWriteLow);
		if (high == readRegister(kRxWriteHigh)) {
			write = (uint16_t(high) << 8) | low;
			return true;
		}
	}
	++_health.diag.rx_deferred;
	ch390_rx_progress(&_health);
	return false;
}

void CH390Raw::deferReceive(uint16_t read, uint16_t write, uint8_t ready) {
	if (ch390_rx_defer(&_health, read, write, ready, millis())) {
		ch390_fault(&_health, 5, millis());
		resetReceivePath();
	}
}

uint16_t CH390Raw::readFrameSize() {
	if (_busy || _health.diag.pending) return 0;
	if (_pendingWireLength != 0) {
		return _pendingWireLength - kEthernetCrcLength;
	}

	uint16_t read, write;
	if (!receivePointers(read, write)) return 0;
	if (!ch390_rx_pointer_valid(read) || !ch390_rx_pointer_valid(write)) {
		ch390_fault(&_health, 5, millis());
		resetReceivePath();
		return 0;
	}
	const uint16_t available = ch390_rx_available(read, write);
	// The first MRCMDX read initiates prefetch; the second returns fresh state.
	(void)readRegister(kMemoryReadNoIncrement);
	const uint8_t ready = readRegister(kMemoryReadNoIncrement);
	if (!available) {
		if (ready == 1) ++_health.diag.empty_ready;
		ch390_rx_progress(&_health);
		return 0;
	}
	if (available < sizeof(RxHeader) || ready == 0) {
		deferReceive(read, write, ready);
		return 0;
	}
	if ((ready & 0xFE) != 0) {
		DEBUG_PRINTF("CH390 invalid RX-ready value 0x%02X\n", ready);
		++_health.diag.bad_ready;
		ch390_fault(&_health, 1, millis());
		resetReceivePath();
		return 0;
	}
	if ((ready & 0x01) == 0) {
		return 0;
	}

	RxHeader header{};
	readMemory(reinterpret_cast<uint8_t*>(&header), sizeof(header));
	const uint16_t wireLength =
			(static_cast<uint16_t>(header.lengthHigh) << 8) | header.lengthLow;

	if (header.flag != 1 || !ch390_valid_wire_length(wireLength, kMaximumWireFrameLength)) {
		++_health.diag.bad_header;
		ch390_fault(&_health, 2, millis());
		resetReceivePath();
		return 0;
	}
	if (!ch390_rx_frame_fits(available, wireLength)) {
		// Header reads advance MRR. Roll back before waiting for the full frame.
		writeRegister(kRxReadHigh, read >> 8);
		writeRegister(kRxReadLow, read & 0xff);
		++_health.diag.rx_incomplete;
		deferReceive(read, write, ready);
		return 0;
	}
	ch390_rx_progress(&_health);
	if ((header.status & kReceiveErrorMask) != 0) {
		++_health.diag.rx_errors;
		DEBUG_PRINTF("CH390 dropping RX frame: status=0x%02X length=%u\n",
							   header.status, wireLength);
		discardMemory(wireLength);
		return 0;
	}

	_pendingWireLength = wireLength;
	return wireLength - kEthernetCrcLength;
}

uint16_t CH390Raw::readFrameData(uint8_t* frame, uint16_t frameSize) {
	if (_pendingWireLength == 0 ||
			frameSize + kEthernetCrcLength != _pendingWireLength) {
		resetReceivePath();
		return 0;
	}

	readMemory(frame, frameSize);
	discardMemory(kEthernetCrcLength);
	_pendingWireLength = 0;
	return frameSize;
}

void CH390Raw::discardFrame(uint16_t frameSize) {
	(void)frameSize;
	if (_pendingWireLength != 0) {
		discardMemory(_pendingWireLength);
		_pendingWireLength = 0;
	}
}

uint16_t CH390Raw::readFrame(uint8_t* buffer, uint16_t bufferSize) {
	const uint16_t frameSize = readFrameSize();
	if (frameSize == 0) {
		return 0;
	}
	if (frameSize > bufferSize) {
		discardFrame(frameSize);
		return 0;
	}
	return readFrameData(buffer, frameSize);
}


bool eth_ch390_diagnostics(CH390Diagnostics &d) {
	if (!eth.isCH390 || !ch390) return false;
	d = ch390->diagnostics();
	return true;
}

bool eth_ch390_loop() {
	return useEth && eth.isCH390 && ch390 && ch390->service();
}

#elif defined(ESP32)

#include <driver/gpio.h>
#include <esp_eth_mac_ch390.h>
#include <esp_eth_phy_ch390.h>
#include <esp_event.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_netif_defaults.h>

CH390Interface ch390;

namespace {
// Same tolerant bus setup as ETHClass::begin(): the bus is shared with the
// external flash and normally already initialised (ESP_ERR_INVALID_STATE).
bool ch390_spi_bus_ready(spi_host_device_t spi_host, int sck, int miso, int mosi) {
	if (sck < 0 || miso < 0 || mosi < 0) return true;
	spi_bus_config_t buscfg = {};
	buscfg.mosi_io_num = mosi;
	buscfg.miso_io_num = miso;
	buscfg.sclk_io_num = sck;
	buscfg.quadwp_io_num = -1;
	buscfg.quadhd_io_num = -1;
	buscfg.data4_io_num = -1;
	buscfg.data5_io_num = -1;
	buscfg.data6_io_num = -1;
	buscfg.data7_io_num = -1;
	buscfg.max_transfer_sz = -1;
	esp_err_t err = spi_bus_initialize(spi_host, &buscfg, SPI_DMA_CH_AUTO);
	return err == ESP_OK || err == ESP_ERR_INVALID_STATE;
}
}

bool eth_ch390_probe(spi_host_device_t spi_host, int cs, int sck, int miso, int mosi) {
	if (cs < 0 || !ch390_spi_bus_ready(spi_host, sck, miso, mosi)) return false;

	spi_device_interface_config_t devcfg = {};
	devcfg.mode = 0;
	devcfg.command_bits = 1;   // 0 = read, 1 = write
	devcfg.address_bits = 7;   // register
	devcfg.clock_speed_hz = CH390_PROBE_SPI_CLOCK_HZ;
	devcfg.spics_io_num = cs;
	devcfg.queue_size = 1;
	spi_device_handle_t dev = nullptr;
	if (spi_bus_add_device(spi_host, &devcfg, &dev) != ESP_OK) return false;

	// Identification is read-only: no CH390 reset commands on W5500/empty buses.
	uint8_t id[4] = {0xFF, 0xFF, 0xFF, 0xFF};
	bool ok = true;
	for (uint8_t i = 0; i < 4 && ok; i++) {
		spi_transaction_t t = {};
		t.cmd = 0;
		t.addr = kVidLowReg + i;
		t.length = 8;
		t.flags = SPI_TRANS_USE_RXDATA;
		ok = spi_device_polling_transmit(dev, &t) == ESP_OK;
		id[i] = t.rx_data[0];
	}
	spi_bus_remove_device(dev);
	DEBUG_PRINTF("[ETH] CH390 probe: VID=%02X%02X PID=%02X%02X\n", id[1], id[0], id[3], id[2]);
	return ok && ch390_id_matches(id);
}

void CH390Interface::event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data) {
	CH390Interface *interface = static_cast<CH390Interface *>(arg);
	if (!interface || event_base != ETH_EVENT || !event_data) return;
	esp_eth_handle_t handle = *static_cast<esp_eth_handle_t *>(event_data);
	if (handle != interface->_handle) return;

	switch (event_id) {
	case ETHERNET_EVENT_START:
		interface->setStatusBits(ESP_NETIF_STARTED_BIT);
		break;
	case ETHERNET_EVENT_CONNECTED:
		interface->setStatusBits(ESP_NETIF_CONNECTED_BIT);
		break;
	case ETHERNET_EVENT_DISCONNECTED:
		interface->clearStatusBits(ESP_NETIF_CONNECTED_BIT | ESP_NETIF_HAS_IP_BIT |
			ESP_NETIF_HAS_LOCAL_IP6_BIT | ESP_NETIF_HAS_GLOBAL_IP6_BIT);
		break;
	case ETHERNET_EVENT_STOP:
		interface->clearStatusBits(ESP_NETIF_STARTED_BIT | ESP_NETIF_CONNECTED_BIT |
			ESP_NETIF_HAS_IP_BIT | ESP_NETIF_HAS_LOCAL_IP6_BIT |
			ESP_NETIF_HAS_GLOBAL_IP6_BIT | ESP_NETIF_HAS_STATIC_IP_BIT);
		break;
	default:
		break;
	}
}

bool CH390Interface::begin(spi_host_device_t spi_host, int cs, int irq, int rst,
	int sck, int miso, int mosi, uint32_t spi_clock_hz) {
	if (_esp_netif) return true;
	if (!ch390_spi_bus_ready(spi_host, sck, miso, mosi)) return false;

	Network.begin();
	esp_err_t result = gpio_install_isr_service(0);
	if (result != ESP_OK && result != ESP_ERR_INVALID_STATE) return false;

	eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
	mac_config.sw_reset_timeout_ms = 100;
	eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
	phy_config.phy_addr = 1;
	phy_config.reset_gpio_num = rst;
	phy_config.hw_reset_assert_time_us = 10000;
	phy_config.post_hw_reset_delay_ms = 25;

	// The driver copies this configuration in esp_eth_mac_new_ch390().
	spi_device_interface_config_t devcfg = {};
	devcfg.mode = 0;
	devcfg.clock_speed_hz = (int)spi_clock_hz;
	devcfg.spics_io_num = cs;
	devcfg.queue_size = 20;

	eth_ch390_config_t ch390_config = {};
	ch390_config.int_gpio_num = irq;
	ch390_config.poll_period_ms = irq < 0 ? 10 : 0;
	ch390_config.spi_host_id = spi_host;
	ch390_config.spi_devcfg = &devcfg;

	_mac = esp_eth_mac_new_ch390(&ch390_config, &mac_config);
	_phy = esp_eth_phy_new_ch390(&phy_config);
	if (!_mac || !_phy) {
		end();
		return false;
	}

	esp_eth_config_t driver_config = ETH_DEFAULT_CONFIG(_mac, _phy);
	if (esp_eth_driver_install(&driver_config, &_handle) != ESP_OK || !_handle) {
		end();
		return false;
	}

	// Same address as the W5500 path (OpenSprinkler::load_hardware_mac()).
	uint8_t base_mac[ETH_ADDR_LEN];
	uint8_t ethernet_mac[ETH_ADDR_LEN];
	if (esp_read_mac(base_mac, ESP_MAC_ETH) != ESP_OK) {
		end();
		return false;
	}
	esp_derive_local_mac(ethernet_mac, base_mac);
	if (esp_eth_ioctl(_handle, ETH_CMD_S_MAC_ADDR, ethernet_mac) != ESP_OK) {
		end();
		return false;
	}

	esp_netif_config_t netif_config = ESP_NETIF_DEFAULT_ETH();
	_esp_netif = esp_netif_new(&netif_config);
	if (!_esp_netif) {
		end();
		return false;
	}
	_glue = esp_eth_new_netif_glue(_handle);
	if (!_glue || esp_netif_attach(_esp_netif, _glue) != ESP_OK ||
		!initNetif(ESP_NETIF_ID_ETH0)) {
		end();
		return false;
	}
	if (esp_event_handler_instance_register(ETH_EVENT, ESP_EVENT_ANY_ID,
		event_handler, this, &_event_instance) != ESP_OK) {
		end();
		return false;
	}
	setHostname("esp32-eth0"); // as etherOnEvent() does for the W5500; before DHCP starts
	if (esp_eth_start(_handle) != ESP_OK) {
		end();
		return false;
	}
	return true;
}

void CH390Interface::end() {
	if (_handle) esp_eth_stop(_handle);
	if (_event_instance) {
		esp_event_handler_instance_unregister(ETH_EVENT, ESP_EVENT_ANY_ID, _event_instance);
		_event_instance = nullptr;
	}
	if (_glue) {
		esp_eth_del_netif_glue(_glue);
		_glue = nullptr;
	}
	if (_handle) {
		esp_eth_driver_uninstall(_handle);
		_handle = nullptr;
	}
	if (_mac) {
		_mac->del(_mac);
		_mac = nullptr;
	}
	if (_phy) {
		_phy->del(_phy);
		_phy = nullptr;
	}
	destroyNetif();
}

bool CH390Interface::diagnostics(CH390Diagnostics &out) const {
	return _mac && esp_eth_mac_ch390_diagnostics(_mac, &out) == ESP_OK;
}

bool eth_ch390_diagnostics(CH390Diagnostics &d) {
	return eth.isCH390 && ch390.diagnostics(d);
}

bool eth_ch390_loop() {
	return false; // recovery runs inside the serialized MAC task
}

#endif // ESP32

#endif // ESP8266 || ESP32
