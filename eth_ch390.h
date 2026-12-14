/* OpenSprinkler Unified Firmware
 *
 * WCH CH390H/D wired Ethernet support (pin compatible successor of the W5500
 * module, introduced upstream with firmware 2.2.1(7)).
 *
 * ESP8266 (OS 3.x): raw-frame driver beneath the Arduino core's LwipIntfDev,
 *   polling only (no IRQ, no RESET line), ported from upstream
 *   drivers/ch390_raw.{h,cpp}.
 * ESP32 (OS 4 Pro): NetworkInterface around the Espressif esp_eth CH390
 *   MAC/PHY driver in lib/ch390 (upstream external/ch390, with the
 *   OpenSprinkler health/recovery patches, see lib/ch390/PATCHES.md), attached
 *   to the shared ESP-IDF SPI2_HOST bus like the W5500.
 *
 * The chip is identified read-only by its vendor/product ID (1C00:9151), so
 * probing is safe on a W5500, an ENC28J60 or an empty bus.
 *
 * The health policy (lib/ch390/include/ch390_health.h) is shared by both
 * platforms: local RX path resets at most once per second, a full MAC
 * re-initialisation after three faults in ten seconds or three failed register
 * checks, at most every 30 s (doubling up to 5 min after failures). It never
 * reboots the controller and never treats a missing cable as a chip fault.
 */
#ifndef _ETH_CH390_H
#define _ETH_CH390_H

#include "defines.h"

#if defined(ESP8266) || defined(ESP32)

#include <Arduino.h>
#include "lib/ch390/include/ch390_health.h"

#define CH390_PROBE_SPI_CLOCK_HZ 1000000UL   // identification only
#define CH390_SPI_CLOCK_HZ       10000000UL  // upstream runs both platforms at 10 MHz

/** Fill `d` with the driver counters. False if no CH390 is active. */
bool eth_ch390_diagnostics(CH390Diagnostics &d);

/** Main-loop hook. ESP8266: runs the once-per-second register check and a due
 *  MAC re-initialisation; returns true right after a successful recovery (the
 *  caller should restart MQTT). ESP32: no-op, the MAC task does this itself. */
bool eth_ch390_loop();

#if defined(ESP8266)

#include <SPI.h>

/** Read-only identification on the Arduino SPI bus (SPI.begin() done by the
 *  caller). Leaves the bus at `clock_hz`: ESP8266 endTransaction() does not
 *  restore the previous settings. */
bool eth_ch390_probe(SPIClass &spi, int8_t cs, uint32_t clock_hz = CH390_PROBE_SPI_CLOCK_HZ);

// Raw Ethernet-frame driver used beneath ESP8266 Arduino's LwipIntfDev.
// IRQ is intentionally unsupported: LwipIntfDev polls readFrameSize().
class CH390Raw {
public:
	CH390Raw(int8_t cs = SS, SPIClass &spi = SPI, int8_t intr = -1);

	bool begin(const uint8_t *macAddress);
	void end();

	uint16_t sendFrame(const uint8_t *data, uint16_t length);
	uint16_t readFrame(uint8_t *buffer, uint16_t bufferSize);

	bool probe();
	bool isLinked();
	bool service();
	CH390Diagnostics diagnostics() const { return _health.diag; }
	constexpr bool isLinkDetectable() const { return true; }

protected:
	static constexpr bool interruptIsPossible() { return false; }

	uint16_t readFrameSize();
	void discardFrame(uint16_t frameSize);
	uint16_t readFrameData(uint8_t *frame, uint16_t frameSize);

private:
	uint8_t readRegister(uint8_t address);
	void writeRegister(uint8_t address, uint8_t value);
	void readMemory(uint8_t *buffer, uint16_t length);
	void writeMemory(const uint8_t *buffer, uint16_t length);
	void discardMemory(uint16_t length);

	bool initializePhy();
	bool readPhy(uint8_t reg, uint16_t &value);
	bool writePhy(uint8_t reg, uint16_t value);
	bool waitPhyReady(uint32_t timeoutUs);
	void resetReceivePath();
	bool receivePointers(uint16_t &read, uint16_t &write);
	void deferReceive(uint16_t read, uint16_t write, uint8_t ready);
	bool initialize();
	bool healthy();

	SPIClass &_spi;
	SPISettings _settings;
	int8_t _cs;
	uint16_t _pendingWireLength;
	uint8_t _mac[6] = {};
	bool _busy = false;
	uint32_t _lastHealthCheck = 0;
	CH390Health _health = {};
};

#elif defined(ESP32)

#include <Network.h>
#include <NetworkInterface.h>
#include <driver/spi_master.h>
#include <esp_eth.h>

/** Read-only identification through a temporary device on the (already or
 *  newly initialised) ESP-IDF SPI bus. Must run before any Ethernet driver is
 *  installed on that chip select. */
bool eth_ch390_probe(spi_host_device_t spi_host, int cs, int sck, int miso, int mosi);

class CH390Interface : public NetworkInterface {
public:
	/** Installs the esp_eth driver on `spi_host` (bus is initialised if it is
	 *  not yet), creates the netif and starts the link. `irq` < 0 selects 10 ms
	 *  RX polling. `rst` < 0: no hardware reset line. */
	bool begin(spi_host_device_t spi_host, int cs, int irq, int rst,
		int sck, int miso, int mosi, uint32_t spi_clock_hz = CH390_SPI_CLOCK_HZ);
	void end();
	esp_eth_handle_t handle() const { return _handle; }
	bool diagnostics(CH390Diagnostics &out) const;

protected:
	size_t printDriverInfo(Print &out) const override { return out.print("CH390"); }

private:
	static void event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data);

	esp_eth_handle_t _handle = nullptr;
	esp_eth_mac_t *_mac = nullptr;
	esp_eth_phy_t *_phy = nullptr;
	esp_eth_netif_glue_handle_t _glue = nullptr;
	esp_event_handler_instance_t _event_instance = nullptr;
};

extern CH390Interface ch390;

#endif // ESP32

#endif // ESP8266 || ESP32
#endif // _ETH_CH390_H
