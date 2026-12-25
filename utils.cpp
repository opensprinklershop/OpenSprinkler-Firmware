/* OpenSprinkler Unified Firmware
 * Copyright (C) 2015 by Ray Wang (ray@opensprinkler.com)
 *
 * Utility functions
 * Feb 2015 @ OpenSprinkler.com
 *
 * This file is part of the OpenSprinkler library
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see
 * <http://www.gnu.org/licenses/>
 */

#include "utils.h"
#include "types.h"
#include "OpenSprinkler.h"
#include "ArduinoJson.hpp"
#include <ctype.h>
extern OpenSprinkler os;

// ── Platform-independent helpers ───────────────────────────────────────────
static void trim_in_place(char *str) {
	if (!str) return;
	char *start = str;
	while (*start && isspace((unsigned char)*start)) start++;
	char *end = start + strlen(start);
	while (end > start && isspace((unsigned char)*(end - 1))) end--;
	*end = 0;
	if (start != str) memmove(str, start, (size_t)(end - start) + 1);
}

void normalize_json_fragment(char *fragment) {
	if (!fragment) return;
	trim_in_place(fragment);
	size_t len = strlen(fragment);
	if (len >= 2 && fragment[0] == '{' && fragment[len - 1] == '}') {
		memmove(fragment, fragment + 1, len - 2);
		fragment[len - 2] = 0;
		trim_in_place(fragment);
	}
	len = strlen(fragment);
	while (len > 0 && fragment[len - 1] == ',') {
		fragment[--len] = 0;
		trim_in_place(fragment);
		len = strlen(fragment);
	}
	if (strchr(fragment, ':') == NULL) {
		fragment[0] = 0;
	}
}

bool normalize_json_object_fragment(char *fragment, size_t capacity) {
	if (!fragment || capacity == 0) return false;

	normalize_json_fragment(fragment);
	if (!fragment[0]) {
		return true;
	}

	char json[MAX_SOPTS_SIZE + 3];
	size_t len = strlen(fragment);
	if (len + 3 > sizeof(json)) {
		fragment[0] = 0;
		return false;
	}

	memmove(json + 1, fragment, len + 1);
	json[0] = '{';
	json[len + 1] = '}';
	json[len + 2] = 0;

	ArduinoJson::JsonDocument doc;
	ArduinoJson::DeserializationError error = ArduinoJson::deserializeJson(doc, json);
	if (error || doc.isNull() || !doc.as<ArduinoJson::JsonVariantConst>().is<ArduinoJson::JsonObjectConst>()) {
		fragment[0] = 0;
		return false;
	}

	size_t written = ArduinoJson::serializeJson(doc, json, sizeof(json));
	if (written < 2 || written >= sizeof(json) || written - 1 > capacity) {
		fragment[0] = 0;
		return false;
	}

	memmove(fragment, json + 1, written - 2);
	fragment[written - 2] = 0;
	return true;
}
// ── End platform-independent helpers ───────────────────────────────────────

#if defined(ARDUINO)  // Arduino

	#if defined(ESP8266) || defined(ESP32)
		#include <FS.h>
		#include <LittleFS.h>
		#include <Esp.h>
	#else
		#include <avr/eeprom.h>
		#include "SdFat.h"
		extern SdFat sd;
	#endif

#else // RPI/LINUX

#include <stdio.h>

char* get_runtime_path() {
	static char path[PATH_MAX];
	static unsigned char query = 1;

	#ifdef __APPLE__
		strcpy(path, "./");
		return path;
	#endif

	if(query) {
		if(readlink("/proc/self/exe", path, PATH_MAX ) <= 0) {
			return NULL;
		}
		char* path_end = strrchr(path, '/');
		if(path_end == NULL) {
			return NULL;
		}
		path_end++;
		*path_end=0;
		query = 0;
	}
	return path;
}

static const char *data_dir = NULL;

const char* get_data_dir(void) {
	if (data_dir) {
		return data_dir;
	} else {
		return get_runtime_path();
	}
}

void set_data_dir(const char *new_data_dir) {
	data_dir = new_data_dir;
}

char* get_filename_fullpath(const char *filename) {
	static char fullpath[PATH_MAX];
	strcpy(fullpath, get_data_dir());
	if ('/' != fullpath[strlen(fullpath) - 1]) {
		strcat(fullpath, "/");
	}
	strcat(fullpath, filename);
	return fullpath;
}

void delay(ulong howLong)
{
	struct timespec sleeper, dummy ;

	sleeper.tv_sec  = (time_os_t)(howLong / 1000) ;
	sleeper.tv_nsec = (long)(howLong % 1000) * 1000000 ;

	nanosleep (&sleeper, &dummy) ;
}

void delayMicroseconds (ulong howLong)
{
	struct timespec sleeper ;
	unsigned int uSecs = howLong % 1000000 ;
	unsigned int wSecs = howLong / 1000000 ;

	/**/ if (howLong ==		0)
		return ;
	else if (howLong < 100)
		delayMicrosecondsHard (howLong) ;
	else
	{
		sleeper.tv_sec  = wSecs ;
		sleeper.tv_nsec = (long)(uSecs * 1000L) ;
		nanosleep (&sleeper, NULL) ;
	}
}

void delayMicrosecondsHard (ulong howLong)
{
	struct timeval tNow, tLong, tEnd ;

	gettimeofday (&tNow, NULL) ;
	tLong.tv_sec  = howLong / 1000000 ;
	tLong.tv_usec = howLong % 1000000 ;
	timeradd (&tNow, &tLong, &tEnd) ;

	while (timercmp (&tNow, &tEnd, <))
		gettimeofday (&tNow, NULL) ;
}

static uint64_t epochMilli, epochMicro ;

void initialiseEpoch()
{
	struct timeval tv ;

	gettimeofday (&tv, NULL) ;
	epochMilli = (uint64_t)tv.tv_sec * (uint64_t)1000    + (uint64_t)(tv.tv_usec / 1000) ;
	epochMicro = (uint64_t)tv.tv_sec * (uint64_t)1000000 + (uint64_t)(tv.tv_usec) ;
}

// millis: returns milliseconds since epoch init
#ifndef HAVE_TINY_WEBSOCKETS
ulong millis (void)
{
	struct timeval tv ;
	uint64_t now ;

	gettimeofday (&tv, NULL) ;
	now  = (uint64_t)tv.tv_sec * (uint64_t)1000 + (uint64_t)(tv.tv_usec / 1000) ;

	return (ulong)(now - epochMilli) ;
}
#endif // HAVE_TINY_WEBSOCKETS

ulong micros (void)
{
	struct timeval tv ;
	uint64_t now ;

	gettimeofday (&tv, NULL) ;
	now  = (uint64_t)tv.tv_sec * (uint64_t)1000000 + (uint64_t)tv.tv_usec ;

	return (ulong)(now - epochMicro) ;
}

#if defined(OSPI)
unsigned int detect_rpi_rev() {
	FILE * filp;
	unsigned int rev;
	char buf[512];
	char term;

	rev = 0;
	filp = fopen ("/proc/cpuinfo", "r");

	if (filp != NULL) {
		while (fgets(buf, sizeof(buf), filp) != NULL) {
			if (!strncasecmp("revision\t", buf, 9)) {
				if (sscanf(buf+strlen(buf)-5, "%x%c", &rev, &term) == 2) {
					if (term == '\n') break;
					rev = 0;
				}
			}
		}
		fclose(filp);
	}
	return rev;
}

route_t get_route() {
	route_t route;
	char iface[16];
	unsigned long dst, gw;
	unsigned int flags, refcnt, use, metric, mask, mtu, window, irtt;

	FILE *filp;
	char buf[512];
	char term;
	filp = fopen("/proc/net/route", "r");
	if(filp) {
		while(fgets(buf, sizeof(buf), filp) != NULL) {
			if(sscanf(buf, "%s %lx %lx %X %d %d %d %lx %d %d %d", iface, &dst, &gw, &flags, &refcnt, &use, &metric, &mask, &mtu, &window, &irtt) == 11) {
				if(flags & RTF_UP) {
					if(dst==0) {
						strcpy(route.iface, iface);
						route.gateway = gw;
						route.destination = dst;
					}
				}
			}
		}
		fclose(filp);
	}
	return route;
}

in_addr_t get_ip_address(char *iface) {
	struct ifaddrs *ifaddr; 
	struct ifaddrs *ifa;
	in_addr_t ip = 0;
	if(getifaddrs(&ifaddr) == -1) {
		return 0;
	}

	ifa = ifaddr;

	while(ifa) {
		if(ifa->ifa_addr && ifa->ifa_addr->sa_family == AF_INET) {
			if(strcmp(ifa->ifa_name, iface)==0) {
				ip = ((struct sockaddr_in *)ifa->ifa_addr)->sin_addr.s_addr;
				break;
			}
		}
		ifa = ifa->ifa_next;
	}
	freeifaddrs(ifaddr);
	return ip;
}
#endif

bool prefix(const char *pre, const char *str) {
    return strncmp(pre, str, strlen(pre)) == 0;
}

BoardType get_board_type() {
    FILE *file = fopen("/proc/device-tree/compatible", "rb");
    if (file == NULL) {
        return BoardType::Unknown;
    }

    char buffer[100];

    BoardType res = BoardType::Unknown;

    int total = fread(buffer, 1, sizeof(buffer), file);

    if (prefix("raspberrypi", buffer)) {
        res = BoardType::RaspberryPi_Unknown;
        const char *cpu_buf = buffer;
        size_t index = 0;

        // model and cpu is seperated by a null byte
        while (index < (total - 1) && cpu_buf[index]) {
            index += 1;
        }

        cpu_buf += index + 1;  
        
        if (!strcmp("brcm,bcm2712", cpu_buf)) {
            // Pi 5
            res = BoardType::RaspberryPi_bcm2712;
        } else if (!strcmp("brcm,bcm2711", cpu_buf)) {
            // Pi 4
            res = BoardType::RaspberryPi_bcm2711;
        } else if (!strcmp("brcm,bcm2837", cpu_buf)) {
            // Pi 3 / Pi Zero 2
            res = BoardType::RaspberryPi_bcm2837;
        } else if (!strcmp("brcm,bcm2836", cpu_buf)) {
            // Pi 2
            res = BoardType::RaspberryPi_bcm2836;
        } else if (!strcmp("brcm,bcm2835", cpu_buf)) {
            // Pi / Pi Zero
            res = BoardType::RaspberryPi_bcm2835;
        }
    }

    return res;
}

#endif


#if defined(ESP32) || defined(ESP8266)
#if defined(ESP8266)
#define FS_BLOCK_SIZE     8192UL  // eagle.flash.4m2m: LittleFS block = 8 KB
#else
#define FS_BLOCK_SIZE     4096UL
#endif
#define FS_USED_RESYNC_MS (15UL * 60UL * 1000UL)
static size_t   s_fs_total = 0;
static size_t   s_fs_used = 0;
static uint32_t s_fs_used_ms = 0;
static bool     s_fs_used_ok = false;

#if defined(ESP8266)
// ESP8266: no totalBytes()/usedBytes(); one info() walk delivers both.
static void fs_used_measure() {
	FSInfo info;
	LittleFS.info(info);
	s_fs_total = info.totalBytes;
	s_fs_used = info.usedBytes;
	s_fs_used_ms = millis();
	s_fs_used_ok = true;
}

size_t fs_total_bytes() {
	if (!s_fs_total) fs_used_measure();  // constant while mounted
	return s_fs_total;
}
#else
size_t fs_total_bytes() {
	if (!s_fs_total) s_fs_total = LittleFS.totalBytes();  // constant while mounted
	return s_fs_total;
}

static void fs_used_measure() {
	s_fs_used = LittleFS.usedBytes();
	s_fs_used_ms = millis();
	s_fs_used_ok = true;
}
#endif

/** Re-measures when the cache is empty or stale. Returns true if it measured. */
static bool fs_used_refresh() {
	if (s_fs_used_ok && (uint32_t)(millis() - s_fs_used_ms) <= FS_USED_RESYNC_MS) return false;
	fs_used_measure();
	return true;
}

size_t fs_used_bytes() {
	fs_used_refresh();
	return s_fs_used;
}

size_t fs_free_bytes(size_t exact_below) {
	size_t total = fs_total_bytes();
	bool fresh = fs_used_refresh();
	size_t free_b = total > s_fs_used ? total - s_fs_used : 0;
	if (exact_below && !fresh && free_b < exact_below + FS_EXACT_MARGIN) {
		fs_used_measure();  // close to the caller's limit: no estimate
		free_b = total > s_fs_used ? total - s_fs_used : 0;
	}
	return free_b;
}

void fs_used_adjust(long delta) {
	if (!s_fs_used_ok) return;
	if (delta < 0 && (size_t)(-delta) > s_fs_used) s_fs_used = 0;
	else s_fs_used = (size_t)((long)s_fs_used + delta);
	if (s_fs_total && s_fs_used > s_fs_total) s_fs_used = s_fs_total;
}

void fs_used_invalidate() { s_fs_used_ok = false; }
#endif

#if defined(ESP32) && defined(BOARD_HAS_PSRAM)
/* Read cache for the small configuration files. LittleFS on the external flash
 * needs ~45 ms per file_read_block() (open + seek + first read), and /jc, /jn, /jp
 * issue one read per option, station and program: 0.3-0.5 s per request, plus
 * ~35 ms for every password check. Each file is loaded into PSRAM on first use;
 * the helpers below write through. Code that changes these files without the
 * helpers must call file_cache_invalidate(). */
#define FILE_CACHE_MAX_SIZE (64UL * 1024UL)

struct FileCacheEntry {
	const char *fn;
	uint8_t *data;
	ulong size;
};

static FileCacheEntry s_file_cache[] = {
	{ SOPTS_FILENAME, NULL, 0 },
	{ STATIONS_FILENAME, NULL, 0 },
	{ STATIONS2_FILENAME, NULL, 0 },
	{ STATIONS3_FILENAME, NULL, 0 },
	{ PROG_FILENAME, NULL, 0 },
};

/** Entry of a cacheable file, locked for the lifetime of the object. */
class FileCacheLock {
public:
	explicit FileCacheLock(const char *fn) : entry(NULL) {
		for (FileCacheEntry &e : s_file_cache) {
			if (strcmp(fn, e.fn) == 0) { entry = &e; break; }
		}
		if (entry) xSemaphoreTake(mutex(), portMAX_DELAY);
	}
	~FileCacheLock() { if (entry) xSemaphoreGive(mutex()); }
	FileCacheLock(const FileCacheLock&) = delete;
	FileCacheLock& operator=(const FileCacheLock&) = delete;

	static SemaphoreHandle_t mutex() {
		static SemaphoreHandle_t m = xSemaphoreCreateMutex();
		return m;
	}

	static void drop(FileCacheEntry &e) {
		if (e.data) heap_caps_free(e.data);
		e.data = NULL;
		e.size = 0;
	}
	void drop() { if (entry) drop(*entry); }

	/** Loads the file if needed. False: not cacheable, missing, empty or no memory. */
	bool load() {
		if (!entry) return false;
		if (entry->data) return true;
		File f = LittleFS.open(entry->fn, "r");
		if (!f) return false;
		ulong size = (ulong)f.size();
		if (size > 0 && size <= FILE_CACHE_MAX_SIZE) {
			uint8_t *buf = (uint8_t*)heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
			if (buf && (ulong)f.read(buf, size) == size) {
				entry->data = buf;
				entry->size = size;
			} else if (buf) {
				heap_caps_free(buf);
			}
		}
		f.close();
		return entry->data != NULL;
	}

	/** Mirrors a write that reached the file; anything unusual drops the copy. */
	void written(const void *src, ulong pos, ulong len, bool ok) {
		if (!entry || !entry->data) return;
		if (ok && pos <= entry->size && len <= entry->size - pos) memcpy(entry->data + pos, src, len);
		else drop();
	}

	const uint8_t *data() const { return entry->data; }
	ulong size() const { return entry->size; }

private:
	FileCacheEntry *entry;
};

void file_cache_invalidate() {
	xSemaphoreTake(FileCacheLock::mutex(), portMAX_DELAY);
	for (FileCacheEntry &e : s_file_cache) FileCacheLock::drop(e);
	xSemaphoreGive(FileCacheLock::mutex());
}
#define FILE_CACHE_LOCK(fn)                      FileCacheLock fcache(fn)
#define FILE_CACHE_DROP()                        fcache.drop()
#define FILE_CACHE_WRITTEN(src, pos, len, ok)    fcache.written(src, pos, len, ok)
#else
void file_cache_invalidate() {}
#define FILE_CACHE_LOCK(fn)
#define FILE_CACHE_DROP()
#define FILE_CACHE_WRITTEN(src, pos, len, ok)    (void)(ok)
#endif

void remove_file(const char *fn) {
	FILE_CACHE_LOCK(fn);
	FILE_CACHE_DROP();
#if defined(ESP8266) || defined(ESP32)
	if(!LittleFS.exists(fn)) return;
#if defined(ESP32) || defined(ESP8266)
	if (s_fs_used_ok) {
		File f = LittleFS.open(fn, "r");
		ulong sz = f ? (ulong)f.size() : 0;
		if (f) f.close();
		if (LittleFS.remove(fn)) fs_used_adjust(-(long)(((sz + FS_BLOCK_SIZE - 1) / FS_BLOCK_SIZE) * FS_BLOCK_SIZE));
		return;
	}
#endif
	LittleFS.remove(fn);

#elif defined(ARDUINO)

	sd.chdir("/");
	if (!sd.exists(fn))  return;
	sd.remove(fn);

#else

	remove(get_filename_fullpath(fn));

#endif
}

bool file_exists(const char *fn) {
#if defined(ESP8266)
	//return LittleFS.exists(fn);
	File f = LittleFS.open(fn, "r");
	if (f) {
		f.close();
		return true;
	}
	return false;
#elif defined(ESP32)
	return LittleFS.exists(fn);

#elif defined(ARDUINO)

	sd.chdir("/");
	return sd.exists(fn);

#else

	FILE *file;
	file = fopen(get_filename_fullpath(fn), "rb");
	if(file) {fclose(file); return true;}
	else {return false;}

#endif
}

// file functions
ulong file_size(const char *fn) {
	ulong size = 0;
#if defined(ESP8266) || defined(ESP32)
	// do not use File.readBytes or readBytesUntil because it's very slow  
	// No exists() first: it costs as much as the open() itself
	File f = LittleFS.open(fn, "r");
	if(f) {
		size = f.size();
		f.close();
	}

#elif defined(ARDUINO)

	sd.chdir("/");
	SdFile file;
	if(file.open(fn, O_READ)) {
		size = file.size();
		file.close();
	}

#else

	FILE *fp = fopen(get_filename_fullpath(fn), "rb");
	if(fp) {
		fseek(fp, 0, SEEK_END);
		size = ftell(fp);
		fclose(fp);
	}  

#endif
	return size;
}

bool rename_file(const char *fn_old, const char *fn_new) {
#if defined(ESP8266) || defined(ESP32)
	bool ok = LittleFS.rename(fn_old, fn_new);
	file_cache_invalidate();
	return ok;
#elif defined(ARDUINO)
	SdFile file(fn_old, O_READ);
	return file.rename(fn_new);
#else
	return rename(fn_old, fn_new) == 0;
#endif
}

// file functions
ulong file_read_block(const char *fn, void *dst, ulong pos, ulong len) {
	ulong result = 0;
#if defined(ESP8266) || defined(ESP32)
#if defined(ESP32) && defined(BOARD_HAS_PSRAM)
	FileCacheLock fcache(fn);
	if (fcache.load()) {
		if (pos >= fcache.size()) return 0;
		result = fcache.size() - pos;
		if (result > len) result = len;
		memcpy(dst, fcache.data() + pos, result);
		return result;
	}
#endif
	// do not use File.read_byte or read_byteUntil because it's very slow
	// No exists() first: it costs as much as the open() itself
	File f = LittleFS.open(fn, "r");
	if(f) {
		// A seek beyond the end of the file fails and leaves the position at 0;
		// the read then silently returned the first block (the password hash
		// for sopts.dat written by an older build with fewer slots, ticket
		// YXH-BU6-G5P6). Treat it as "nothing stored".
		if ((ulong)f.size() > pos && f.seek(pos, SeekSet)) {
			result = f.read((unsigned char*)dst, len);
		}
		f.close();
	}

#elif defined(ARDUINO)

	sd.chdir("/");
	SdFile file;
	if(file.open(fn, O_READ)) {
		if (file.seekSet(pos)) result = file.read(dst, len);
		file.close();
	}

#else

	FILE *fp = fopen(get_filename_fullpath(fn), "rb");
	if(fp) {
		fseek(fp, pos, SEEK_SET);
		result = fread(dst, 1, len, fp);
		fclose(fp);
	}

#endif
	return result;
}

void file_write_block(const char *fn, const void *src, ulong pos, ulong len) {
#if defined(ESP8266) || defined(ESP32)
	FILE_CACHE_LOCK(fn);
	File f = LittleFS.open(fn, "r+");
	if(!f) f = LittleFS.open(fn, "w");
	if(f) {
#if defined(ESP32) || defined(ESP8266)
		ulong old_size = (ulong)f.size();
#endif
		if (strcmp(fn, SOPTS_FILENAME) == 0) {
			DEBUG_PRINTF("[FILE] write %s pos=%lu len=%lu first='%.*s'\n", fn, (unsigned long)pos, (unsigned long)len, 16, (const char*)src);
		}
		if ((ulong)f.size() < pos) {
			static const uint8_t zeros[32] = {0};
			if (!f.seek(f.size(), SeekSet)) {
				DEBUG_PRINTF("[FILE] seek-end failed %s size=%lu pos=%lu len=%lu\n", fn, (unsigned long)f.size(), (unsigned long)pos, (unsigned long)len);
			}
			ulong gap = pos - (ulong)f.size();
			while (gap > 0) {
				ulong chunk = (gap > sizeof(zeros)) ? sizeof(zeros) : gap;
				f.write(zeros, chunk);
				gap -= chunk;
			}
		}
		bool ok = f.seek(pos, SeekSet);
		if (!ok) {
			DEBUG_PRINTF("[FILE] seek failed %s pos=%lu len=%lu\n", fn, (unsigned long)pos, (unsigned long)len);
		}
		if ((ulong)f.write((unsigned char*)src, len) != len) ok = false;
#if defined(ESP32) || defined(ESP8266)
		if ((ulong)f.size() > old_size) fs_used_adjust((long)((ulong)f.size() - old_size));
#endif
		f.close();
		FILE_CACHE_WRITTEN(src, pos, len, ok);
	}

#elif defined(ARDUINO)

	sd.chdir("/");
	SdFile file;
	int ret = file.open(fn, O_CREAT | O_RDWR);
	if(!ret) return;
	file.seekSet(pos);
	file.write(src, len);
	file.close();

#else

	FILE *fp = fopen(get_filename_fullpath(fn), "rb+");
	if(!fp) {
		fp = fopen(get_filename_fullpath(fn), "wb+");
	}
	if(fp) {
		fseek(fp, pos, SEEK_SET); //this fails silently without the above change
		fwrite(src, 1, len, fp);
		fclose(fp);
	}

#endif

}

void file_append_block(const char *fn, const void *src, ulong len) {
#if defined(ESP8266) || defined(ESP32)
	FILE_CACHE_LOCK(fn);
	FILE_CACHE_DROP();
	File f = LittleFS.open(fn, "r+");
	if(!f) f = LittleFS.open(fn, "w");
	if(f) {
		f.seek(0, SeekEnd);
		size_t w = f.write((byte*)src, len);
#if defined(ESP32) || defined(ESP8266)
		fs_used_adjust((long)w);
#else
		(void)w;
#endif
		f.close();
	}

#elif defined(ARDUINO)

	sd.chdir("/");
	SdFile file;
	int ret = file.open(fn, O_CREAT | O_RDWR);
	if(!ret) return;
	file.seekEnd(0);
	file.write(src, len);
	file.close();

#else

	FILE *fp = fopen(get_filename_fullpath(fn), "rb+");
	if(!fp) {
		fp = fopen(get_filename_fullpath(fn), "wb+");
	}
	if(fp) {
		fseek(fp, 0, SEEK_END); //this fails silently without the above change
		fwrite(src, 1, len, fp);
		fclose(fp);
	}

#endif

}

void file_copy_block(const char *fn, ulong from, ulong to, ulong len, void *tmp) {
	// assume tmp buffer is provided and is larger than len
	// todo future: if tmp buffer is not provided, do unsigned char-to-unsigned char copy
	if(tmp==NULL) { return; }
#if defined(ESP8266) || defined(ESP32)
	FILE_CACHE_LOCK(fn);
	FILE_CACHE_DROP();
	File f = LittleFS.open(fn, "r+");
	if(!f) return;
	f.seek(from, SeekSet);
	f.read((unsigned char*)tmp, len);
	f.seek(to, SeekSet);
	f.write((unsigned char*)tmp, len);
	f.close();

#elif defined(ARDUINO)

	sd.chdir("/");
	SdFile file;
	int ret = file.open(fn, O_RDWR);
	if(!ret) return;
	file.seekSet(from);
	file.read(tmp, len);
	file.seekSet(to);
	file.write(tmp, len);
	file.close();

#else

	FILE *fp = fopen(get_filename_fullpath(fn), "rb+");
	if(!fp) return;
	fseek(fp, from, SEEK_SET);
	fread(tmp, 1, len, fp);
	fseek(fp, to, SEEK_SET);
	fwrite(tmp, 1, len, fp);
	fclose(fp);

#endif

}

// compare a block of content
unsigned char file_cmp_block(const char *fn, const char *buf, ulong pos) {
#if defined(ESP8266) || defined(ESP32)
#if defined(ESP32) && defined(BOARD_HAS_PSRAM)
	FileCacheLock fcache(fn);
	if (fcache.load()) {
		// Past the end of the file reads as 0xFF, same as File::read() == -1
		#define FCACHE_AT(p) ((p) < fcache.size() ? (char)fcache.data()[p] : (char)0xFF)
		while (*buf && FCACHE_AT(pos) == *buf) { buf++; pos++; }
		return (*buf == FCACHE_AT(pos)) ? 0 : 1;
		#undef FCACHE_AT
	}
#endif
	File f = LittleFS.open(fn, "r");
	if(f) {
		f.seek(pos, SeekSet);
		char c = f.read();
		while(*buf && (c==*buf)) {
			buf++;
			c=f.read();
		}
		f.close();
		return (*buf==c)?0:1;
	}

#elif defined(ARDUINO)

	sd.chdir("/");
	SdFile file;
	if(file.open(fn, O_READ)) {
		file.seekSet(pos);
		char c = file.read();
		while(*buf && (c==*buf)) {
			buf++;
			c=file.read();
		}
		file.close();
		return (*buf==c)?0:1;
	}

#else

	FILE *fp = fopen(get_filename_fullpath(fn), "rb");
	if(fp) {
		fseek(fp, pos, SEEK_SET);
		char c = fgetc(fp);
		while(*buf && (c==*buf)) {
			buf++;
			c=fgetc(fp);
		}
		fclose(fp);
		return (*buf==c)?0:1;
	}

#endif
	return 1;
}

unsigned char file_read_byte(const char *fn, ulong pos) {
	unsigned char v = 0;
	file_read_block(fn, &v, pos, 1);
	return v;
}

void file_write_byte(const char *fn, ulong pos, unsigned char v) {
	file_write_block(fn, &v, pos, 1);
}

// copy n-character string from program memory with ending 0
void strncpy_P0(char* dest, const char* src, int n) {
	unsigned char i;
	for(i=0;i<n;i++) {
		*dest=pgm_read_byte(src++);
		dest++;
	}
	*dest=0;
}

// resolve water time
/* special values:
 * 65534: sunrise to sunset duration
 * 65535: sunset to sunrise duration
 */
ulong water_time_resolve(uint16_t v) {
	if(v==65534) {
		return (os.nvdata.sunset_time-os.nvdata.sunrise_time) * 60L;
	} else if(v==65535) {
		return (os.nvdata.sunrise_time+1440-os.nvdata.sunset_time) * 60L;
	} else	{
		return v;
	}
}

// encode a 16-bit signed water time (-600 to 600)
// to unsigned byte (0 to 240)
unsigned char water_time_encode_signed(int16_t i) {
	i=(i>600)?600:i;
	i=(i<-600)?-600:i;
	return (i+600)/5;
}

// decode a 8-bit unsigned byte (0 to 240)
// to a 16-bit signed water time (-600 to 600)
int16_t water_time_decode_signed(unsigned char i) {
	i=(i>240)?240:i;
	return ((int16_t)i-120)*5;
}


/** Convert a single hex digit character to its integer value */
static unsigned char h2int(char c) {
		if (c >= '0' && c <='9'){
				return((unsigned char)c - '0');
		}
		if (c >= 'a' && c <='f'){
				return((unsigned char)c - 'a' + 10);
		}
		if (c >= 'A' && c <='F'){
				return((unsigned char)c - 'A' + 10);
		}
		return(0);
}

/** Decode a url string in place, e.g "hello%20joe" or "hello+joe" becomes "hello joe"*/
void urlDecode (char *urlbuf) {
	if(!urlbuf) return;
	char c;
	char *dst = urlbuf;
	while ((c = *urlbuf) != 0) {
		if (c == '+') c = ' ';
		if (c == '%') {
			c = *++urlbuf;
			c = (h2int(c) << 4) | h2int(*++urlbuf);
		}
		*dst++ = c;
		urlbuf++;
	}
	*dst = '\0';
}

/** Encode a url string in place, e.g "hello joe" to "hello%20joe"
  * IMPORTANT: assume the buffer is large enough to fit the output
  */
void urlEncode(char *urlbuf) {
	if(!urlbuf) return;

	// First, find the original length
	size_t len = strlen(urlbuf);

	// Compute new length
	size_t extra = 0;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = urlbuf[i];
		if (c == ' ' || c == '\"' || c == '\'' || c == '<' || c == '>' || c > 127) {
			extra += 2; // encoded, extra 2
		}
	}

	size_t newlen = len + extra;
	urlbuf[newlen] = 0; // Null-terminate the new string

	// Process in reverse to avoid overwriting
	for (int i = len - 1, j = newlen - 1; i >= 0; i--) {
		unsigned char c = urlbuf[i];
		if (c == ' ' || c == '\"' || c == '\'' || c == '<' || c == '>' || c > 127) {
			static const char hex[] = "0123456789ABCDEF";
			urlbuf[j--] = hex[c & 0xF];
			urlbuf[j--] = hex[(c >> 4) & 0xF];
			urlbuf[j--] = '%';
		} else {
			urlbuf[j--] = c;
		}
	}
}


void peel_http_header(char* buffer) { // remove the HTTP header
	uint16_t i=0;
	bool eol=true;
	while(i<ETHER_BUFFER_SIZE) {
		char c = buffer[i];
		if(c==0)	return;
		if(c=='\n' && eol) {
			// copy
			i++;
			int j=0;
			while(i<ETHER_BUFFER_SIZE) {
				buffer[j]=buffer[i];
				if(buffer[j]==0)	break;
				i++;
				j++;
			}
			return;
		}
		if(c=='\n') {
			eol=true;
		} else if (c!='\r') {
			eol=false;
		}
		i++;
	}
}

void strReplace(char *str, char c, char r) {
	// pointer walk: the former 8-bit index never terminated on strings of 256+ characters
	if(!str) return;
	for(; *str; str++) {
		if(*str==c) *str=r;
	}
}

void strReplaceQuoteBackslash(char *buf) {
	strReplace(buf, '\"', '\'');
	strReplace(buf, '\\', '/');
}

static const unsigned char month_days[] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

bool isLastDayofMonth(unsigned char month, unsigned char day) {
	return day == month_days[month-1];
}

bool isValidDate(unsigned char m, unsigned char d) {
	if(m<1 || m>12) return false;
	if(d<1 || d>month_days[m-1]) return false;
	return true;
}

bool isValidDate(uint16_t date) {
	if (date < MIN_ENCODED_DATE || date > MAX_ENCODED_DATE) {
		return false;
	}
	unsigned char month = date >> 5;
	unsigned char day = date & 31;
	return isValidDate(month, day);
}

bool isLeapYear(uint16_t y){ // Accepts 4 digit year and returns if leap year
	return (y%400==0) || ((y%4==0) && (y%100!=0));
}

#if defined(ESP8266) || defined(ESP32) 
unsigned char hex2dec(const char *hex) {
	return strtol(hex, NULL, 16);
}

bool isHex(char c) {
	if(c>='0' && c<='9') return true;
	if(c>='a' && c<='f') return true;
	if(c>='A' && c<='F') return true;
	return false;
}

bool isValidMAC(const char *_mac) {
	char mac[18], *hex;
	strncpy(mac, _mac, 18);
	mac[17] = 0;
	unsigned char count = 0;
	hex = strtok(mac, ":");
	if(strlen(hex)!=2) return false;
	if(!isHex(hex[0]) || !isHex(hex[1])) return false;
	count++;
	while(true) {
		hex = strtok(NULL, ":");
		if(hex==NULL) break;
		if(strlen(hex)!=2) return false;
		if(!isHex(hex[0]) || !isHex(hex[1])) return false;
		count++;
		yield();
	}
	if(count!=6) return false;
	else return true;
}

void str2mac(const char *_str, unsigned char mac[]) {
	char str[18], *hex;
	strncpy(str, _str, 18);
	str[17] = 0;
	unsigned char count=0;
	hex = strtok(str, ":");
	mac[count] = hex2dec(hex);
	count++;
	while(true) {
		hex = strtok(NULL, ":");
		if(hex==NULL) break;
		mac[count++] = hex2dec(hex);
		yield();
	}
}
#endif

#ifdef ARDUINO

size_t freeMemory() {
	return ESP.getFreeHeap();
}
#else

size_t freeMemory() {
	return -1;
}
#endif
