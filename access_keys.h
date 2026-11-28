/* OpenSprinkler Unified (AVR/RPI/BBB/LINUX/ESP8266/ESP32) Firmware
 *
 * Per-person access keys (stage 3 of the customer login concept,
 * docs/as_api_docs/access_keys.md).
 *
 * An access key is a device-generated secret ("osk-xxxx-...") with a label and a
 * role. A client logs in with it exactly like with the device password: it sends
 * pw=md5hex(key). The device password is always checked first and stays the
 * owner's master key; keys are only an addition and can be deleted one by one.
 *
 * Only the salted SHA-256 of md5hex(key) is stored (akeys.dat), never the key.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 */

#ifndef _ACCESS_KEYS_H
#define _ACCESS_KEYS_H

#include <stdint.h>
#include <stddef.h>

#define AK_MAX_KEYS        8
#define AK_LABEL_LEN       24     // max. bytes of a label (without terminator)
#define AK_KEY_RAW_BYTES   15     // 120 bit of entropy
#define AK_KEY_STR_LEN     33     // "osk-" + 6 groups of 4 base32 chars + 5 dashes
#define AK_FILE_MAGIC      0x4B41534FUL  // "OSAK" little endian
#define AK_FILE_VERSION    1

// Role of the current request (g_auth_role). The owner (device password) may do
// everything; key roles are ordered: a higher role includes the lower ones.
#define AK_ROLE_OWNER      0
#define AK_ROLE_READ       1
#define AK_ROLE_CONTROL    2
#define AK_ROLE_FIRMWARE   3
#define AK_ROLE_NONE       0xFF
// Required level returned by ak_required_role(): 1..3 as above, 4 = owner only.
#define AK_REQ_OWNER       4

// On-disk record, little endian, 88 bytes. Do not reorder (binary file format).
struct AkRecord {
	uint8_t  id;                    // 1..255, stable, unique while the key exists
	uint8_t  role;                  // AK_ROLE_READ..AK_ROLE_FIRMWARE
	uint8_t  flags;                 // reserved, 0
	uint8_t  rsv;                   // reserved, 0
	uint32_t created;               // unix time (UTC), 0 if the clock was not set
	uint32_t used;                  // unix time of the last successful login, 0 = never
	char     label[AK_LABEL_LEN+1]; // NUL terminated UTF-8
	uint8_t  pad[3];
	uint8_t  salt[16];
	uint8_t  hash[32];              // sha256(salt || md5hex(key) in lower case)
};

struct AkFileHeader {
	uint32_t magic;                 // AK_FILE_MAGIC
	uint8_t  version;               // AK_FILE_VERSION
	uint8_t  count;                 // number of records that follow
	uint16_t rsv;
};

/** Role of the request being processed. Reset at the start of every
 *  process_password(); AK_ROLE_OWNER for the device password. */
extern uint8_t g_auth_role;

/** Callback used by ak_required_role() to ask whether a query parameter is
 *  present with a value > 0 (atoi) or, for flag-less parameters, present at all. */
typedef bool (*AkParamFn)(void *ctx, const char *name);

/** Minimum role needed for an API path (e.g. "/cv"). Unknown paths need the
 *  owner (fail safe). has_param may be NULL (then parameters are ignored). */
uint8_t ak_required_role(const char *path, AkParamFn has_param, void *ctx);

/** Pure helpers (no I/O), also used by the native test. */
void    ak_format_key(const uint8_t raw[AK_KEY_RAW_BYTES], char out[AK_KEY_STR_LEN + 1]);
bool    ak_md5hex_normalize(const char *in, char out[33]);   // 32 hex chars -> lower case
void    ak_hash(const uint8_t salt[16], const char md5hex[33], uint8_t out[32]);
bool    ak_ct_equal(const uint8_t *a, const uint8_t *b, size_t n);
void    ak_sanitize_label(const char *in, char out[AK_LABEL_LEN + 1]);
/** Parse a file image. Returns number of records (0..AK_MAX_KEYS) or -1 if the
 *  image is not a readable akeys file of a known version (do not overwrite it). */
int     ak_parse_image(const uint8_t *buf, size_t len, AkRecord *out, uint8_t max);
size_t  ak_build_image(const AkRecord *recs, uint8_t count, uint8_t *buf, size_t len);

#if defined(OS_ACCESS_KEYS)
/** Check a pw parameter against the stored keys. Returns the role (1..3) or 0. */
uint8_t ak_verify(const char *pw);
/** Number of stored keys (loads the file on first use). */
uint8_t ak_count();
/** Access a stored key by index (0..ak_count()-1), NULL if out of range. */
const AkRecord *ak_get(uint8_t index);
/** Create a key. Returns the new id (>0) and writes the key string to key_out,
 *  or a negative error: -1 list full, -2 bad role, -3 file of unknown version,
 *  -4 out of memory, -5 write failed. */
int     ak_create(const char *label, uint8_t role, char key_out[AK_KEY_STR_LEN + 1]);
/** Delete a key by id. Returns true if it existed. */
bool    ak_delete(uint8_t id);
/** Remove all keys (factory reset). */
void    ak_clear_all();
/** Persist last-use timestamps (called rarely; at most hourly from ak_verify). */
void    ak_flush();
#endif

#endif // _ACCESS_KEYS_H
