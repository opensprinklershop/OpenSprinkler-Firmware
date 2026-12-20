// Native test for access_keys.cpp (role table, key format, hash, file image).
// Not part of any PlatformIO build (guarded by AK_NATIVE_TEST).
//
//   g++ -std=c++17 -DAK_NATIVE_TEST -I. tools/test_access_keys.cpp access_keys.cpp -lcrypto -o /tmp/ak_test && /tmp/ak_test
//
// Reference vectors were computed with Python (base64.b32encode, hashlib).
#if defined(AK_NATIVE_TEST)
#include "access_keys.h"
#include <stdio.h>
#include <string.h>
#include <set>
#include <string>

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

struct Params { std::set<std::string> p; };
static bool has(void *ctx, const char *name) { return ((Params *)ctx)->p.count(name) > 0; }
static uint8_t need(const char *path, std::set<std::string> p = {}) { Params x{p}; return ak_required_role(path, has, &x); }

static void hex(const uint8_t *b, size_t n, char *out) { for (size_t i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", b[i]); }

int main() {
	// --- key format
	uint8_t raw[AK_KEY_RAW_BYTES];
	for (int i = 0; i < AK_KEY_RAW_BYTES; i++) raw[i] = (uint8_t)i;
	char key[AK_KEY_STR_LEN + 1];
	ak_format_key(raw, key);
	CHECK(strcmp(key, "osk-aaaq-eaye-auda-ocaj-bifq-ydio") == 0);
	CHECK(strlen(key) == AK_KEY_STR_LEN);
	memset(raw, 0xFF, sizeof(raw));
	ak_format_key(raw, key);
	CHECK(strcmp(key, "osk-7777-7777-7777-7777-7777-7777") == 0);

	// --- md5hex normalisation
	char m[33];
	CHECK(ak_md5hex_normalize("794481E7D54769587C6B597820B6AFF1", m) && strcmp(m, "794481e7d54769587c6b597820b6aff1") == 0);
	CHECK(!ak_md5hex_normalize("794481e7d54769587c6b597820b6aff", m));   // 31 chars
	CHECK(!ak_md5hex_normalize("794481e7d54769587c6b597820b6aff1x", m)); // 33 chars
	CHECK(!ak_md5hex_normalize("z94481e7d54769587c6b597820b6aff1", m));  // not hex
	CHECK(!ak_md5hex_normalize(NULL, m));

	// --- hash = sha256(salt || md5hex)
	uint8_t salt[16]; for (int i = 0; i < 16; i++) salt[i] = (uint8_t)i;
	uint8_t h[32]; char hh[65];
	ak_hash(salt, "794481e7d54769587c6b597820b6aff1", h); hex(h, 32, hh);
	CHECK(strcmp(hh, "68d276f93382b87e9fb32222c91a62698971457fe774b8295263de6459da0512") == 0);
	uint8_t h2[32]; memcpy(h2, h, 32);
	CHECK(ak_ct_equal(h, h2, 32));
	h2[31] ^= 1; CHECK(!ak_ct_equal(h, h2, 32));

	// --- labels
	char l[AK_LABEL_LEN + 1];
	ak_sanitize_label("Pessina \"Lab\"\\\n", l); CHECK(strcmp(l, "Pessina Lab") == 0);
	ak_sanitize_label("abcdefghijklmnopqrstuvwxyz", l); CHECK(strlen(l) == AK_LABEL_LEN);
	ak_sanitize_label("12345678901234567890123\xC3\xA4", l); CHECK(strcmp(l, "12345678901234567890123") == 0); // no half "ä"
	ak_sanitize_label("1234567890123456789012\xC3\xA4", l); CHECK(strcmp(l, "1234567890123456789012\xC3\xA4") == 0);
	ak_sanitize_label(NULL, l); CHECK(l[0] == 0);

	// --- file image
	CHECK(sizeof(AkRecord) == 88);
	CHECK(sizeof(AkFileHeader) == 8);
	AkRecord recs[3]; memset(recs, 0, sizeof(recs));
	for (int i = 0; i < 3; i++) { recs[i].id = (uint8_t)(i + 1); recs[i].role = (uint8_t)(i + 1); snprintf(recs[i].label, sizeof(recs[i].label), "k%d", i); recs[i].created = 1764300000u + i; }
	uint8_t img[8 + 8 * 88];
	size_t n = ak_build_image(recs, 3, img, sizeof(img));
	CHECK(n == 8 + 3 * 88);
	AkRecord back[AK_MAX_KEYS];
	CHECK(ak_parse_image(img, n, back, AK_MAX_KEYS) == 3);
	CHECK(back[2].id == 3 && back[2].role == 3 && strcmp(back[2].label, "k2") == 0 && back[2].created == 1764300002u);
	CHECK(ak_parse_image(img, n - 1, back, AK_MAX_KEYS) == -1);     // truncated
	uint8_t bad[sizeof(img)]; memcpy(bad, img, n); bad[4] = 2;       // unknown version
	CHECK(ak_parse_image(bad, n, back, AK_MAX_KEYS) == -1);
	memcpy(bad, img, n); bad[0] ^= 0xFF;                              // wrong magic
	CHECK(ak_parse_image(bad, n, back, AK_MAX_KEYS) == -1);
	memcpy(bad, img, n); bad[8 + 88 + 1] = 9;                         // record 2 with invalid role is skipped
	CHECK(ak_parse_image(bad, n, back, AK_MAX_KEYS) == 2 && back[1].id == 3);
	CHECK(ak_build_image(recs, 3, img, 100) == 0);                    // buffer too small
	CHECK(ak_parse_image(img, ak_build_image(recs, 0, img, sizeof(img)), back, AK_MAX_KEYS) == 0);

	// --- role matrix
	CHECK(need("/jc") == AK_ROLE_READ);
	CHECK(need("/jo") == AK_ROLE_READ);
	CHECK(need("/jsn") == AK_ROLE_READ);
	CHECK(need("/ul") == AK_ROLE_READ);
	CHECK(need("/ul", {"check"}) == AK_ROLE_CONTROL);
	CHECK(need("/ul", {"install"}) == AK_ROLE_FIRMWARE);
	CHECK(need("/ul", {"remove"}) == AK_ROLE_FIRMWARE);
	CHECK(need("/cm") == AK_ROLE_CONTROL);
	CHECK(need("/cv", {"rd"}) == AK_ROLE_CONTROL);
	CHECK(need("/cv", {"update"}) == AK_ROLE_FIRMWARE);
	CHECK(need("/cv", {"ap"}) == AK_REQ_OWNER);
	CHECK(need("/cv", {"rd", "ap"}) == AK_REQ_OWNER);
	CHECK(need("/csn") == AK_ROLE_CONTROL);
	CHECK(need("/uu") == AK_ROLE_FIRMWARE);
	CHECK(need("/sp") == AK_REQ_OWNER);
	CHECK(need("/co") == AK_REQ_OWNER);
	CHECK(need("/ka") == AK_REQ_OWNER);
	CHECK(need("/kc") == AK_REQ_OWNER);
	CHECK(need("/kd") == AK_REQ_OWNER);
	CHECK(need("/ub") == AK_REQ_OWNER);
	CHECK(need("/xx") == AK_REQ_OWNER);   // unknown: fail safe
	CHECK(need("/jcx") == AK_REQ_OWNER);  // no prefix matching
	CHECK(need("") == AK_REQ_OWNER);
	CHECK(ak_required_role(NULL, NULL, NULL) == AK_REQ_OWNER);
	CHECK(ak_required_role("/cv", NULL, NULL) == AK_ROLE_CONTROL);
	CHECK(need("/fs") == AK_ROLE_READ);
	CHECK(need("/wb") == AK_ROLE_READ);
	CHECK(need("/cg", {"trace"}) == AK_ROLE_READ);
	CHECK(need("/wb", {"json"}) == AK_ROLE_CONTROL);
	CHECK(need("/lk", {"clr"}) == AK_ROLE_CONTROL);
	CHECK(need("/cg", {"shot", "sid"}) == AK_ROLE_CONTROL);

	if (fails) { printf("%d check(s) failed\n", fails); return 1; }
	printf("access_keys native test: all checks passed\n");
	return 0;
}
#endif
