/* OpenSprinkler Unified Firmware
 * Copyright (C) 2026 by OpenSprinklerShop
 * Stefan Schmaltz (info@opensprinklershop.de)
 *
 * Changing the Modbus address of a Truebner RS485 sensor (SMT100, TH100):
 * request frame and argument checks, free of platform code so that the host
 * tests cover them (tests/test_rs485_address.cpp).
 *
 * The sensor stores its address in holding register 4. Every Truebner sensor
 * answers to address 253 whatever its own address is: a write to 253 reaches
 * all sensors on the bus at once (broadcast). A write to the current address
 * reaches only that sensor.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#ifndef _RS485_ADDRESS_H
#define _RS485_ADDRESS_H

#include <stdint.h>

#define RS485_ADDR_BROADCAST 253  // every Truebner sensor answers to this address
#define RS485_ADDR_MIN 1
#define RS485_ADDR_MAX 247        // Modbus unit addresses

/** New address must be a Modbus unit address. */
static inline bool rs485_new_address_ok(unsigned long addr) {
	return addr >= RS485_ADDR_MIN && addr <= RS485_ADDR_MAX;
}

/** Address the request goes to: the current unit address or the broadcast address. */
static inline bool rs485_from_address_ok(unsigned long addr) {
	return addr == RS485_ADDR_BROADCAST || (addr >= RS485_ADDR_MIN && addr <= RS485_ADDR_MAX);
}

/** Fills the 6 bytes of "write holding register 4 = new address" (without CRC). */
static inline void rs485_set_address_request(uint8_t *request, uint8_t from_address, uint8_t new_address) {
	request[0] = from_address;
	request[1] = 0x06; // write single register
	request[2] = 0x00;
	request[3] = 0x04; // register: unit address
	request[4] = 0x00;
	request[5] = new_address;
}

/** The sensor echoes the request. A targeted request is answered with the
 *  address it went to. To a broadcast the sensor answers with its stored
 *  address in the first byte (Truebner AN002), so any first byte is taken. */
static inline bool rs485_set_address_reply_ok(const uint8_t *response, int len, uint8_t from_address) {
	if (len < 6 || response[1] != 0x06 || response[2] != 0x00 || response[3] != 0x04) return false;
	return from_address == RS485_ADDR_BROADCAST || response[0] == from_address;
}

/** Fills the 6 bytes of "read holding register 4" (the stored unit address). */
static inline void rs485_find_request(uint8_t *request, uint8_t from_address) {
	request[0] = from_address;
	request[1] = 0x03; // read holding registers
	request[2] = 0x00;
	request[3] = 0x04; // register: unit address
	request[4] = 0x00;
	request[5] = 0x01; // one register
}

/** Reply to rs485_find_request (CRC is checked by the caller): returns the
 *  stored address 1..247, or 0 when the reply is not a clean answer. Two
 *  sensors answering a broadcast at once garble the frame, which ends here
 *  or at the CRC. */
static inline uint8_t rs485_find_reply_address(const uint8_t *response, int len, uint8_t from_address) {
	if (len != 7 || response[1] != 0x03 || response[2] != 0x02 || response[3] != 0x00) return 0;
	if (from_address != RS485_ADDR_BROADCAST && response[0] != from_address) return 0;
	uint8_t a = response[4];
	if (a < RS485_ADDR_MIN || a > RS485_ADDR_MAX) return 0;
	// a targeted answer must come from the address it reports
	if (from_address != RS485_ADDR_BROADCAST && a != from_address) return 0;
	return a;
}

/** Fills the 6 bytes of "read holding register 0" (temperature), a request
 *  every Truebner sensor answers. Used to find out whether a sensor listens
 *  at an address. */
static inline void rs485_probe_request(uint8_t *request, uint8_t address) {
	request[0] = address;
	request[1] = 0x03; // read holding registers
	request[2] = 0x00;
	request[3] = 0x00; // register 0
	request[4] = 0x00;
	request[5] = 0x01; // one register
}

/** Reply to rs485_probe_request: address, function, two data bytes (CRC is checked by the caller). */
static inline bool rs485_probe_reply_ok(const uint8_t *response, int len, uint8_t address) {
	return len == 7 && response[0] == address && response[1] == 0x03 && response[2] == 0x02;
}

#endif // _RS485_ADDRESS_H
