/* OpenSprinkler Unified Firmware
 * Per-person access keys, see access_keys.h and docs/as_api_docs/access_keys.md.
 *
 * The pure helpers (role table, key format, hashing glue, file image) are compiled
 * on every platform so the native test (tools/test_access_keys.cpp) can use them;
 * storage and login (OS_ACCESS_KEYS) exist on ESP32 only.
 */

#include "access_keys.h"
#include <string.h>
#include <stdlib.h>
#include <ctype.h>

#if !defined(AK_NATIVE_TEST)
#include "defines.h"
#endif

uint8_t g_auth_role = AK_ROLE_NONE;

// Everything below exists only where access keys are built in (ESP32) or in the
// native test; ESP8266/OSPi builds get nothing but g_auth_role (no RAM for tables).
#if defined(OS_ACCESS_KEYS) || defined(AK_NATIVE_TEST)

// ---------------------------------------------------------------------------
// Role table. One row per API path; the level is the minimum role needed.
// Anything not listed needs the owner. Keep docs/as_api_docs/access_keys.md in sync.
// ---------------------------------------------------------------------------
struct AkPathRole { char path[5]; uint8_t level; };

static const AkPathRole ak_paths[] = {
	// read
	{"/jc", 1}, {"/jp", 1}, {"/jo", 1}, {"/js", 1}, {"/jn", 1}, {"/je", 1},
	{"/jl", 1}, {"/ja", 1}, {"/jw", 1}, {"/su", 1}, {"/sl", 1}, {"/sg", 1},
	{"/so", 1}, {"/sd", 1}, {"/se", 1}, {"/sf", 1}, {"/du", 1}, {"/sh", 1},
	{"/ap", 1}, {"/ml", 1}, {"/mt", 1}, {"/nl", 1}, {"/ir", 1}, {"/zs", 1},
	{"/zd", 1}, {"/bd", 1}, {"/jm", 1}, {"/rk", 1}, {"/uc", 1}, {"/us", 1},
	{"/ul", 1}, // status only; install/remove need AK_ROLE_FIRMWARE (see below)
	{"/jsn", 1}, {"/jsd", 1}, {"/jsl", 1}, {"/jpa", 1},
	{"/fs", 1}, {"/wb", 1}, {"/lk", 1}, {"/cg", 1}, // wb/lk/cg: changes need control (see below)
	// control
	{"/cv", 2}, // reboot, enable, rain delay, reset stations; update/ap see below
	{"/dp", 2}, {"/cp", 2}, {"/cr", 2}, {"/mp", 2}, {"/up", 2}, {"/cm", 2},
	{"/cs", 2}, {"/dl", 2}, {"/pq", 2}, {"/sc", 2}, {"/sr", 2}, {"/sa", 2},
	{"/sn", 2}, {"/sb", 2}, {"/sx", 2}, {"/db", 2}, {"/dg", 2}, {"/au", 2},
	{"/mc", 2}, {"/od", 2}, {"/zj", 2}, {"/zl", 2}, {"/zg", 2}, {"/zo", 2},
	{"/zc", 2}, {"/bs", 2}, {"/bc", 2}, {"/fy", 2}, {"/gl", 2},
	{"/csn", 2}, {"/dsn", 2}, {"/dsl", 2},
	// control + firmware
	{"/uu", 3}, {"/iw", 3},
	// owner only (listed for documentation; unknown paths are owner only anyway)
	{"/sp", 4}, {"/co", 4}, {"/cu", 4}, {"/is", 4}, {"/ig", 4}, {"/ub", 4},
	{"/fc", 4}, {"/ga", 4}, {"/tg", 4}, {"/tl", 4}, {"/td", 4}, {"/ta", 4},
	{"/tc", 4}, {"/tx", 4}, {"/mm", 4}, {"/md", 4}, {"/mk", 4}, {"/rp", 4},
	{"/ru", 4}, {"/ka", 4}, {"/kc", 4}, {"/kd", 4},
};

uint8_t ak_required_role(const char *path, AkParamFn has_param, void *ctx) {
	if (!path) return AK_REQ_OWNER;
	uint8_t level = AK_REQ_OWNER;
	for (size_t i = 0; i < sizeof(ak_paths) / sizeof(ak_paths[0]); i++) {
		if (strcmp(path, ak_paths[i].path) == 0) { level = ak_paths[i].level; break; }
	}
	if (has_param) {
		if (strcmp(path, "/cv") == 0) {
			if (has_param(ctx, "ap") || has_param(ctx, "ethpd")) level = AK_REQ_OWNER; // back to setup AP / debug
			else if (has_param(ctx, "update") && level < AK_ROLE_FIRMWARE) level = AK_ROLE_FIRMWARE;
		} else if (strcmp(path, "/ul") == 0) {
			if (has_param(ctx, "install") || has_param(ctx, "remove")) level = AK_ROLE_FIRMWARE;
			else if (has_param(ctx, "check")) level = AK_ROLE_CONTROL;
		} else if (strcmp(path, "/wb") == 0 || strcmp(path, "/lk") == 0 || strcmp(path, "/cg") == 0) {
			static const char *const changes[] = {"json", "et0", "rain", "d", "step", "clr", "shot", "pause", "fill"};
			for (size_t i = 0; i < sizeof(changes) / sizeof(changes[0]); i++) {
				if (has_param(ctx, changes[i])) { level = AK_ROLE_CONTROL; break; }
			}
		}
	}
	return level;
}

// ---------------------------------------------------------------------------
// Key format: "osk-" + base32 (lower case, RFC 4648 alphabet) of 15 random bytes,
// in 6 groups of 4 characters: osk-abcd-efgh-ijkl-mnop-qrst-uvwx
// ---------------------------------------------------------------------------
void ak_format_key(const uint8_t raw[AK_KEY_RAW_BYTES], char out[AK_KEY_STR_LEN + 1]) {
	static const char alpha[] = "abcdefghijklmnopqrstuvwxyz234567";
	char b32[24];
	uint32_t acc = 0; int bits = 0, n = 0;
	for (int i = 0; i < AK_KEY_RAW_BYTES; i++) {
		acc = (acc << 8) | raw[i]; bits += 8;
		while (bits >= 5) { b32[n++] = alpha[(acc >> (bits - 5)) & 31]; bits -= 5; }
	}
	// 15 bytes = 120 bits = exactly 24 characters, no remainder
	int o = 0;
	memcpy(out, "osk", 3); o = 3;
	for (int g = 0; g < 6; g++) {
		out[o++] = '-';
		for (int c = 0; c < 4; c++) out[o++] = b32[g * 4 + c];
	}
	out[o] = 0;
}

bool ak_md5hex_normalize(const char *in, char out[33]) {
	if (!in) return false;
	for (int i = 0; i < 32; i++) {
		char c = in[i];
		if (!c || !isxdigit((unsigned char)c)) return false;
		out[i] = (char)tolower((unsigned char)c);
	}
	if (in[32] != 0) return false;
	out[32] = 0;
	return true;
}

bool ak_ct_equal(const uint8_t *a, const uint8_t *b, size_t n) {
	uint8_t d = 0;
	for (size_t i = 0; i < n; i++) d |= (uint8_t)(a[i] ^ b[i]);
	return d == 0;
}

void ak_sanitize_label(const char *in, char out[AK_LABEL_LEN + 1]) {
	size_t o = 0;
	if (in) {
		for (const unsigned char *p = (const unsigned char *)in; *p && o < AK_LABEL_LEN; p++) {
			if (*p < 0x20 || *p == '"' || *p == '\\' || *p == 0x7F) continue;
			out[o++] = (char)*p;
		}
	}
	// do not end in the middle of a UTF-8 sequence
	while (o > 0) {
		size_t start = o;
		while (start > 0 && ((unsigned char)out[start - 1] & 0xC0) == 0x80) start--;
		if (start == 0) { o = 0; break; }
		unsigned char lead = (unsigned char)out[start - 1];
		size_t need = (lead >= 0xF0) ? 4 : (lead >= 0xE0) ? 3 : (lead >= 0xC0) ? 2 : 1;
		if (o - (start - 1) >= need) break;
		o = start - 1;
	}
	out[o] = 0;
}

int ak_parse_image(const uint8_t *buf, size_t len, AkRecord *out, uint8_t max) {
	if (!buf || len < sizeof(AkFileHeader)) return -1;
	AkFileHeader h;
	memcpy(&h, buf, sizeof(h));
	if (h.magic != AK_FILE_MAGIC || h.version != AK_FILE_VERSION) return -1;
	if (h.count > AK_MAX_KEYS || len < sizeof(h) + (size_t)h.count * sizeof(AkRecord)) return -1;
	int n = 0;
	for (uint8_t i = 0; i < h.count && n < max; i++) {
		AkRecord r;
		memcpy(&r, buf + sizeof(h) + (size_t)i * sizeof(AkRecord), sizeof(r));
		if (r.id == 0 || r.role < AK_ROLE_READ || r.role > AK_ROLE_FIRMWARE) continue; // skip broken entries
		r.label[AK_LABEL_LEN] = 0;
		out[n++] = r;
	}
	return n;
}

size_t ak_build_image(const AkRecord *recs, uint8_t count, uint8_t *buf, size_t len) {
	size_t need = sizeof(AkFileHeader) + (size_t)count * sizeof(AkRecord);
	if (!buf || len < need || count > AK_MAX_KEYS) return 0;
	AkFileHeader h; h.magic = AK_FILE_MAGIC; h.version = AK_FILE_VERSION; h.count = count; h.rsv = 0;
	memcpy(buf, &h, sizeof(h));
	if (count) memcpy(buf + sizeof(h), recs, (size_t)count * sizeof(AkRecord));
	return need;
}

// ---------------------------------------------------------------------------
// Platform glue
// ---------------------------------------------------------------------------
#if defined(AK_NATIVE_TEST)
#include <openssl/sha.h>
void ak_hash(const uint8_t salt[16], const char md5hex[33], uint8_t out[32]) {
	uint8_t tmp[48];
	memcpy(tmp, salt, 16); memcpy(tmp + 16, md5hex, 32);
	SHA256(tmp, sizeof(tmp), out);
}
#elif defined(ESP32)
#include <mbedtls/sha256.h>
void ak_hash(const uint8_t salt[16], const char md5hex[33], uint8_t out[32]) {
	mbedtls_sha256_context c;
	mbedtls_sha256_init(&c);
	mbedtls_sha256_starts(&c, 0);
	mbedtls_sha256_update(&c, salt, 16);
	mbedtls_sha256_update(&c, (const unsigned char *)md5hex, 32);
	mbedtls_sha256_finish(&c, out);
	mbedtls_sha256_free(&c);
}
#endif

// ---------------------------------------------------------------------------
// Storage and login (ESP32)
// ---------------------------------------------------------------------------
#if defined(OS_ACCESS_KEYS) && !defined(AK_NATIVE_TEST)
#include "utils.h"
#include "OpenSprinkler.h"
#include <esp_random.h>
#include <mbedtls/md5.h>

#define AK_FILENAME     "/akeys.dat"
#define AK_TMP_FILENAME "/akeys.tmp"
#define AK_FLUSH_MS     3600000UL   // persist last-use time at most hourly

static AkRecord *s_keys = NULL;      // heap, only while keys exist
static uint8_t   s_count = 0;
static bool      s_loaded = false;
static bool      s_foreign = false;  // file of unknown version/format: never overwrite
static bool      s_used_dirty = false;
static unsigned long s_last_flush = 0;

static void ak_load() {
	if (s_loaded) return;
	s_loaded = true;
	s_count = 0; s_foreign = false;
	if (!file_exists(AK_FILENAME)) return;
	ulong sz = file_size(AK_FILENAME);
	if (sz < sizeof(AkFileHeader) || sz > sizeof(AkFileHeader) + AK_MAX_KEYS * sizeof(AkRecord)) {
		s_foreign = true;
		DEBUG_PRINTLN(F("[AK] akeys.dat has unknown size, ignored"));
		return;
	}
	uint8_t *img = (uint8_t *)malloc(sz);
	AkRecord *recs = (AkRecord *)malloc(AK_MAX_KEYS * sizeof(AkRecord));
	if (!img || !recs) { free(img); free(recs); s_loaded = false; return; }
	file_read_block(AK_FILENAME, img, 0, sz);
	int n = ak_parse_image(img, sz, recs, AK_MAX_KEYS);
	free(img);
	if (n < 0) {
		free(recs);
		s_foreign = true;
		DEBUG_PRINTLN(F("[AK] akeys.dat of unknown version, ignored"));
		return;
	}
	if (n == 0) { free(recs); return; }
	s_keys = (AkRecord *)realloc(recs, n * sizeof(AkRecord));
	if (!s_keys) s_keys = recs;
	s_count = (uint8_t)n;
	DEBUG_PRINTF("[AK] %d access key(s) loaded\n", n);
}

static bool ak_save() {
	if (s_foreign) return false;
	if (s_count == 0) {
		remove_file(AK_FILENAME);
		remove_file(AK_TMP_FILENAME);
		return true;
	}
	size_t len = sizeof(AkFileHeader) + (size_t)s_count * sizeof(AkRecord);
	uint8_t *img = (uint8_t *)malloc(len);
	if (!img) return false;
	ak_build_image(s_keys, s_count, img, len);
	// Write a fresh file and rename it over the old one, so a deleted key's hash
	// does not linger in a longer old file and a power cut never leaves half a file.
	remove_file(AK_TMP_FILENAME);
	file_write_block(AK_TMP_FILENAME, img, 0, len);
	free(img);
	if (file_size(AK_TMP_FILENAME) != len) { remove_file(AK_TMP_FILENAME); return false; }
	if (!rename_file(AK_TMP_FILENAME, AK_FILENAME)) {
		remove_file(AK_FILENAME);
		if (!rename_file(AK_TMP_FILENAME, AK_FILENAME)) return false;
	}
	s_used_dirty = false;
	s_last_flush = millis();
	return true;
}

uint8_t ak_count() { ak_load(); return s_count; }

const AkRecord *ak_get(uint8_t index) {
	ak_load();
	return (index < s_count) ? &s_keys[index] : NULL;
}

uint8_t ak_verify(const char *pw) {
	char md5hex[33];
	if (!ak_md5hex_normalize(pw, md5hex)) return 0;
	ak_load();
	if (!s_count) return 0;
	int match = -1;
	uint8_t h[32];
	for (uint8_t i = 0; i < s_count; i++) {       // no early exit: same work for every key
		ak_hash(s_keys[i].salt, md5hex, h);
		if (ak_ct_equal(h, s_keys[i].hash, 32) && match < 0) match = i;
	}
	memset(h, 0, sizeof(h));
	if (match < 0) return 0;
	uint32_t t = (uint32_t)now(); // UTC
	if (t > 1600000000UL) { s_keys[match].used = t; s_used_dirty = true; }
	if (s_used_dirty && (long)(millis() - s_last_flush) > (long)AK_FLUSH_MS) ak_save();
	return s_keys[match].role;
}

int ak_create(const char *label, uint8_t role, char key_out[AK_KEY_STR_LEN + 1]) {
	if (role < AK_ROLE_READ || role > AK_ROLE_FIRMWARE) return -2;
	ak_load();
	if (s_foreign) return -3;
	if (s_count >= AK_MAX_KEYS) return -1;
	AkRecord *n = (AkRecord *)realloc(s_keys, (s_count + 1) * sizeof(AkRecord));
	if (!n) return -4;
	s_keys = n;

	// next free id (1..255)
	uint8_t id = 0;
	for (uint8_t i = 0; i < s_count; i++) if (s_keys[i].id > id) id = s_keys[i].id;
	id = (uint8_t)(id + 1);
	if (id == 0) {
		for (id = 1; id != 0; id++) {
			bool used = false;
			for (uint8_t i = 0; i < s_count; i++) if (s_keys[i].id == id) { used = true; break; }
			if (!used) break;
		}
	}

	uint8_t raw[AK_KEY_RAW_BYTES];
	esp_fill_random(raw, sizeof(raw));
	ak_format_key(raw, key_out);
	memset(raw, 0, sizeof(raw));

	// md5hex of the key string, exactly as a client computes pw=md5hex(key)
	char md5hex[33];
	{
		static const char hx[] = "0123456789abcdef";
		unsigned char digest[16];
		mbedtls_md5((const unsigned char *)key_out, strlen(key_out), digest);
		for (int i = 0; i < 16; i++) { md5hex[i * 2] = hx[digest[i] >> 4]; md5hex[i * 2 + 1] = hx[digest[i] & 15]; }
		md5hex[32] = 0;
	}

	AkRecord &r = s_keys[s_count];
	memset(&r, 0, sizeof(r));
	r.id = id;
	r.role = role;
	uint32_t t = (uint32_t)now(); // UTC
	r.created = (t > 1600000000UL) ? t : 0;
	ak_sanitize_label(label, r.label);
	esp_fill_random(r.salt, sizeof(r.salt));
	ak_hash(r.salt, md5hex, r.hash);
	memset(md5hex, 0, sizeof(md5hex));
	s_count++;
	if (!ak_save()) {
		s_count--;
		memset(&s_keys[s_count], 0, sizeof(AkRecord));
		memset(key_out, 0, AK_KEY_STR_LEN + 1);
		return -5;
	}
	DEBUG_PRINTF("[AK] key %d created (role %d)\n", id, role);
	return id;
}

bool ak_delete(uint8_t id) {
	ak_load();
	if (s_foreign) return false;
	for (uint8_t i = 0; i < s_count; i++) {
		if (s_keys[i].id != id) continue;
		memmove(&s_keys[i], &s_keys[i + 1], (s_count - i - 1) * sizeof(AkRecord));
		s_count--;
		memset(&s_keys[s_count], 0, sizeof(AkRecord));
		if (s_count == 0) { free(s_keys); s_keys = NULL; }
		ak_save();
		DEBUG_PRINTF("[AK] key %d deleted\n", id);
		return true;
	}
	return false;
}

void ak_clear_all() {
	if (s_keys) { memset(s_keys, 0, s_count * sizeof(AkRecord)); free(s_keys); }
	s_keys = NULL; s_count = 0; s_foreign = false; s_loaded = true; s_used_dirty = false;
	remove_file(AK_FILENAME);
	remove_file(AK_TMP_FILENAME);
}

void ak_flush() {
	if (s_used_dirty) ak_save();
}
#endif // OS_ACCESS_KEYS
#endif // OS_ACCESS_KEYS || AK_NATIVE_TEST
