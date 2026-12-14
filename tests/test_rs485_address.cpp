/* Host tests for rs485_address.h: g++ -std=gnu++14 -I. tests/test_rs485_address.cpp */
#include <stdio.h>
#include <string.h>
#include "rs485_address.h"

static int g_run = 0, g_fail = 0;
#define CHECK(c) do { g_run++; if (!(c)) { g_fail++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

int main() {
	// new address: Modbus unit addresses only, never the broadcast address
	CHECK(!rs485_new_address_ok(0));
	CHECK(rs485_new_address_ok(1));
	CHECK(rs485_new_address_ok(247));
	CHECK(!rs485_new_address_ok(248));
	CHECK(!rs485_new_address_ok(253));
	CHECK(!rs485_new_address_ok(999));

	// address of the request: a unit address or the broadcast address
	CHECK(!rs485_from_address_ok(0));
	CHECK(rs485_from_address_ok(1));
	CHECK(rs485_from_address_ok(247));
	CHECK(!rs485_from_address_ok(248));
	CHECK(!rs485_from_address_ok(252));
	CHECK(rs485_from_address_ok(253));
	CHECK(!rs485_from_address_ok(254));
	CHECK(!rs485_from_address_ok(999));   // probe value of the app

	// targeted request goes to the current address of the sensor
	uint8_t req[6];
	rs485_set_address_request(req, 1, 5);
	const uint8_t targeted[6] = { 1, 0x06, 0x00, 0x04, 0x00, 5 };
	CHECK(memcmp(req, targeted, 6) == 0);
	// broadcast request is the frame the firmware sent before
	rs485_set_address_request(req, RS485_ADDR_BROADCAST, 7);
	const uint8_t broadcast[6] = { 253, 0x06, 0x00, 0x04, 0x00, 7 };
	CHECK(memcmp(req, broadcast, 6) == 0);

	// the echo must come from the address that was asked
	const uint8_t echo1[8] = { 1, 0x06, 0x00, 0x04, 0x00, 5, 0, 0 };
	CHECK(rs485_set_address_reply_ok(echo1, 8, 1));
	CHECK(!rs485_set_address_reply_ok(echo1, 8, 2));     // another sensor answered
	CHECK(!rs485_set_address_reply_ok(echo1, 8, 253));
	CHECK(!rs485_set_address_reply_ok(echo1, 5, 1));     // too short
	const uint8_t exc[8] = { 1, 0x86, 0x02, 0, 0, 0, 0, 0 };
	CHECK(!rs485_set_address_reply_ok(exc, 8, 1));       // Modbus exception
	const uint8_t wrongreg[8] = { 1, 0x06, 0x00, 0x05, 0x00, 5, 0, 0 };
	CHECK(!rs485_set_address_reply_ok(wrongreg, 8, 1));

	// probe of the new address after a lost echo
	rs485_probe_request(req, 5);
	const uint8_t probe[6] = { 5, 0x03, 0x00, 0x00, 0x00, 0x01 };
	CHECK(memcmp(req, probe, 6) == 0);
	const uint8_t ans[7] = { 5, 0x03, 0x02, 0x27, 0x10, 0, 0 };
	CHECK(rs485_probe_reply_ok(ans, 7, 5));
	CHECK(!rs485_probe_reply_ok(ans, 7, 1));      // answer from another address
	CHECK(!rs485_probe_reply_ok(ans, 6, 5));      // incomplete
	CHECK(!rs485_probe_reply_ok(ans, 0, 5));      // nobody there
	const uint8_t ansexc[7] = { 5, 0x83, 0x02, 0, 0, 0, 0 };
	CHECK(!rs485_probe_reply_ok(ansexc, 7, 5));

	printf("%d checks, %d failed\n", g_run, g_fail);
	return g_fail ? 1 : 0;
}
