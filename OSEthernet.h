/* OpenSprinkler Unified Firmware
 *
 * Standalone OSEthernet adapter definition for unified Ethernet access
 * on ESP8266 and ESP32 platforms.
 */

#ifndef _OSETHERNET_H
#define _OSETHERNET_H

#include <Arduino.h>
#include "defines.h"

#if defined(ESP8266)
	#include <ENC28J60lwIP.h>
	#include <W5500lwIP.h>
	#include "eth_ch390.h"
	#if OS_ETH_TOE
		#include <EthernetCompat.h>
		extern ArduinoENC28J60lwIP enc28j60;
		extern ArduinoWiznet5500lwIP w5500;
		typedef ArduinoEthernet<CH390Raw> OSCH390lwIP;
	#else
		extern ENC28J60lwIP enc28j60;
		extern Wiznet5500lwIP w5500;
		typedef LwipIntfDev<CH390Raw> OSCH390lwIP;
	#endif
	// CH390 netif: allocated by OpenSprinkler::start_ether() only when the chip
	// is detected, so W5500/ENC28J60/WiFi devices pay no RAM for it.
	extern OSCH390lwIP *ch390;

	// Dispatch to the detected controller: CH390 (isCH390), W5500 (isW5500), else ENC28J60.
	#define OS_ETH_CALL(expr) (isCH390 ? ch390->expr : isW5500 ? w5500.expr : enc28j60.expr)

	struct OSEthernet {
		bool isW5500 = false;
		bool isCH390 = false; // only set together with a valid ch390 pointer
		inline boolean config(const IPAddress& local_ip, const IPAddress& arg1, const IPAddress& arg2, const IPAddress& arg3 = IPADDR_NONE, const IPAddress& dns2 = IPADDR_NONE) {
			return OS_ETH_CALL(config(local_ip, arg1, arg2, arg3, dns2));
		}
		inline boolean begin(const uint8_t *macAddress = nullptr) {
			return OS_ETH_CALL(begin(macAddress));
		}
		inline IPAddress localIP() {
			return OS_ETH_CALL(localIP());
		}
		inline IPAddress subnetMask() {
			return OS_ETH_CALL(subnetMask());
		}
		inline IPAddress gatewayIP() {
			return OS_ETH_CALL(gatewayIP());
		}
		inline void setDefault() {
			OS_ETH_CALL(setDefault());
		}
		inline bool connected() {
			return OS_ETH_CALL(connected());
		}
		inline wl_status_t status() {
			return OS_ETH_CALL(status());
		}
		// eth_w5500_recover() (PHY/MAC reset over SPI) only exists for the W5500;
		// the CH390 driver recovers itself (eth_ch390_loop()).
		inline bool canRecover() const { return isW5500; }
		inline const __FlashStringHelper* controllerName() const {
			return isCH390 ? F("ch390") : isW5500 ? F("w5500") : F("enc28j60");
		}
	};

#elif defined(ESP32)
	#include <ETH.h>
	#include "eth_ch390.h"

	// Dispatch to the CH390 NetworkInterface or the Arduino ETH (W5500) backend.
	#define OS_ETH_CALL(expr) (isCH390 ? ch390.expr : backend.expr)

	struct OSEthernet {
		bool isW5500 = true;
		bool isCH390 = false; // set by OpenSprinkler::start_ether() after the ID probe

		inline boolean config(const IPAddress& local_ip, const IPAddress& arg1, const IPAddress& arg2, const IPAddress& arg3 = IPADDR_NONE, const IPAddress& dns2 = IPADDR_NONE) {
			return OS_ETH_CALL(config(local_ip, arg1, arg2, arg3, dns2));
		}

		inline bool begin(
			eth_phy_type_t type,
			int32_t phy_addr,
			int cs,
			int irq,
			int rst,
			spi_host_device_t spi_host,
			int sck = -1,
			int miso = -1,
			int mosi = -1,
			uint8_t spi_freq_mhz = ETH_PHY_SPI_FREQ_MHZ
		) {
			return backend.begin(type, phy_addr, cs, irq, rst, spi_host, sck, miso, mosi, spi_freq_mhz);
		}

		// CH390: esp_eth driver from lib/ch390 on the same shared SPI bus.
		inline bool beginCH390(int cs, int irq, int rst, spi_host_device_t spi_host, int sck, int miso, int mosi) {
			return ch390.begin(spi_host, cs, irq, rst, sck, miso, mosi);
		}

		inline IPAddress localIP() { return OS_ETH_CALL(localIP()); }
		inline IPAddress subnetMask() { return OS_ETH_CALL(subnetMask()); }
		inline IPAddress gatewayIP() { return OS_ETH_CALL(gatewayIP()); }
		// Mirror ETHClass semantics: connected() reflects link/interface state,
		// not necessarily DHCP completion at that exact moment.
		inline bool connected() { return OS_ETH_CALL(connected()); }
		inline bool linkUp() { return OS_ETH_CALL(linkUp()); }
		inline wl_status_t status() { return connected() ? WL_CONNECTED : WL_DISCONNECTED; }
		inline bool setHostname(const char* name) { return OS_ETH_CALL(setHostname(name)); }
		inline esp_eth_handle_t handle() { return OS_ETH_CALL(handle()); } // ESP-IDF driver handle (eth_w5500.cpp recovery)
		// W5500 only (forced 100M full duplex before begin()); the CH390 keeps auto-negotiation.
		inline bool setAutoNegotiation(bool on) { return backend.setAutoNegotiation(on); }
		inline bool setLinkSpeed(uint16_t speed) { return backend.setLinkSpeed(speed); }
		inline bool setFullDuplex(bool on) { return backend.setFullDuplex(on); }
		// esp_eth_stop()/start() recovery (eth_w5500_recover()) works for both drivers.
		inline bool canRecover() const { return true; }
		inline const char* controllerName() const { return isCH390 ? "ch390" : "w5500"; }

	private:
		ETHClass backend;
	};
#endif

#endif // _OSETHERNET_H
