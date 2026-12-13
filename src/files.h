#pragma once
/* The loader helper's file services, after helper.elf (cfg_save, cf_op, cf_merge, lg_build).
 * The menu posts requests in the HOF1 mailbox. Paths are the PS5 ones under fs_root. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#include <strings.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define FS_MKDIR(p) _mkdir(p)
#define FS_REPLACE(from, to) (MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING) ? 0 : -1)
#else
#include <sys/stat.h>
#define FS_MKDIR(p) mkdir(p, 0777)
#define FS_REPLACE(from, to) rename(from, to)
#endif

#define FS_EINVAL (-22)
#define FS_EIO (-5)
#define FS_ENOENT (-2)
#define FS_EFBIG (-27)
#define FS_EBADJSON (-86)

static char fs_root[260];

static void fs_path(char* out, size_t n, const char* ps5) { snprintf(out, n, "%s%s", fs_root, ps5); }

/* The folders the PS5 helper creates, plus the ones the menu points users to. */
static void fs_mkdirs(void)
{
	static const char* const dirs[] = {
		"/data", "/data/leonida", "/data/leonida/config", "/data/leonida/lang", "/data/leonida/logs",
		"/data/leonida/data", "/data/leonida/xml", "/data/leonida/xml/teleports", "/data/leonida/xml/spooner",
		"/data/leonida/xml/outfits", "/data/leonida/xml/garage", "/data/leonida/xml/favorites",
		"/data/leonida/xml/spooner/maps", "/data/leonida/xml/spooner/vehicles", "/data/leonida/player",
		"/data/leonida/music",
	};
	char p[300];
	for (size_t i = 0; i < sizeof(dirs) / sizeof(*dirs); ++i) {
		fs_path(p, sizeof(p), dirs[i]);
		FS_MKDIR(p);
	}
}

static int fs_save(const char* ps5, const void* data, size_t n)
{
	char p[300], t[310];
	fs_path(p, sizeof(p), ps5);
	snprintf(t, sizeof(t), "%s.tmp", p);
	FILE* f = fopen(t, "wb");
	if (!f) {
		fs_mkdirs();
		f = fopen(t, "wb");
		if (!f) return -errno;
	}
	int ok = fwrite(data, 1, n, f) == n;
	if (fclose(f) || !ok) {
		remove(t);
		return FS_EIO;
	}
	return FS_REPLACE(t, p) ? -errno : 0;
}

/* Returns bytes read, or a negative errno. A missing file is FS_ENOENT. */
static long fs_load(const char* ps5, void* buf, size_t cap)
{
	char p[300];
	fs_path(p, sizeof(p), ps5);
	FILE* f = fopen(p, "rb");
	if (!f) return errno == ENOENT ? FS_ENOENT : -errno;
	size_t n = fread(buf, 1, cap, f);
	int bad = ferror(f);
	fclose(f);
	return bad ? FS_EIO : (long)n;
}

static int fs_exists(const char* ps5)
{
	char p[300];
	fs_path(p, sizeof(p), ps5);
	FILE* f = fopen(p, "rb");
	if (f) fclose(f);
	return f != NULL;
}

static uint32_t fnv1a(const char* s, size_t n)
{
	uint32_t h = 2166136261u;
	for (size_t i = 0; i < n; ++i) h = (h ^ (uint8_t)s[i]) * 16777619u;
	return h;
}

/* ---- flat JSON objects -------------------------------------------------------------------------------------- */

typedef struct {
	const char *p, *end;
} Json;

static void js_ws(Json* j)
{
	while (j->p < j->end && (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' || *j->p == '\r')) ++j->p;
}

static int js_hex4(Json* j, unsigned* v)
{
	if (j->end - j->p < 4) return -1;
	*v = 0;
	for (int i = 0; i < 4; ++i) {
		char c = *j->p++;
		*v <<= 4;
		if (c >= '0' && c <= '9') *v |= (unsigned)(c - '0');
		else if ((c | 32) >= 'a' && (c | 32) <= 'f') *v |= (unsigned)((c | 32) - 'a' + 10);
		else return -1;
	}
	return 0;
}

/* Unescapes a string into out (UTF-8, NUL-terminated). Returns its length or -1. */
static int js_str(Json* j, char* out, size_t cap)
{
	size_t n = 0;
	if (j->p >= j->end || *j->p != '"') return -1;
	++j->p;
	while (j->p < j->end) {
		unsigned c = (uint8_t)*j->p++;
		if (c == '"') {
			if (out) out[n] = 0;
			return (int)n;
		}
		if (c < 0x20) return -1;
		if (c == '\\') {
			if (j->p >= j->end) return -1;
			c = (uint8_t)*j->p++;
			switch (c) {
			case 'b': c = 8; break;
			case 'f': c = 12; break;
			case 'n': c = 10; break;
			case 'r': c = 13; break;
			case 't': c = 9; break;
			case '"': case '\\': case '/': break;
			case 'u': {
				unsigned lo;
				if (js_hex4(j, &c)) return -1;
				if ((c & 0xfc00) == 0xd800) {
					if (j->end - j->p < 6 || j->p[0] != '\\' || j->p[1] != 'u') return -1;
					j->p += 2;
					if (js_hex4(j, &lo) || (lo & 0xfc00) != 0xdc00) return -1;
					c = 0x10000 + ((c - 0xd800) << 10) + (lo - 0xdc00);
				}
				uint8_t u[4];
				int k;
				if (c < 0x80) u[0] = (uint8_t)c, k = 1;
				else if (c < 0x800) u[0] = (uint8_t)(0xc0 | c >> 6), u[1] = (uint8_t)(0x80 | (c & 63)), k = 2;
				else if (c < 0x10000)
					u[0] = (uint8_t)(0xe0 | c >> 12), u[1] = (uint8_t)(0x80 | (c >> 6 & 63)),
					u[2] = (uint8_t)(0x80 | (c & 63)), k = 3;
				else
					u[0] = (uint8_t)(0xf0 | c >> 18), u[1] = (uint8_t)(0x80 | (c >> 12 & 63)),
					u[2] = (uint8_t)(0x80 | (c >> 6 & 63)), u[3] = (uint8_t)(0x80 | (c & 63)), k = 4;
				for (int i = 0; i < k; ++i) {
					if (out && n + 1 < cap) out[n] = (char)u[i];
					++n;
				}
				continue;
			}
			default: return -1;
			}
		}
		if (out && n + 1 < cap) out[n] = (char)c;
		++n;
	}
	return -1;
}

static int js_skip(Json* j, int depth)
{
	js_ws(j);
	if (j->p >= j->end || depth > 64) return -1;
	char c = *j->p;
	if (c == '"') return js_str(j, NULL, 0) < 0 ? -1 : 0;
	if (c == '{' || c == '[') {
		char close = c == '{' ? '}' : ']';
		++j->p;
		js_ws(j);
		if (j->p < j->end && *j->p == close) return ++j->p, 0;
		for (;;) {
			if (c == '{') {
				js_ws(j);
				if (js_str(j, NULL, 0) < 0) return -1;
				js_ws(j);
				if (j->p >= j->end || *j->p++ != ':') return -1;
			}
			if (js_skip(j, depth + 1)) return -1;
			js_ws(j);
			if (j->p >= j->end) return -1;
			if (*j->p == ',') { ++j->p; continue; }
			if (*j->p == close) return ++j->p, 0;
			return -1;
		}
	}
	const char* s = j->p;
	while (j->p < j->end && !strchr(",}] \t\r\n", *j->p)) ++j->p;
	return j->p == s ? -1 : 0;
}

typedef struct {
	char key[64];
	const char* value; /* raw JSON text */
	int value_len;
	unsigned order;
} JsonMember;

/* Parses {"k": value, ...}. Returns the member count, or FS_EBADJSON with *line, *col set. */
static int js_object(const char* text, size_t n, JsonMember* m, int cap, int* line, int* col)
{
	Json j = {text, text + n};
	int count = 0;
	if (n >= 3 && !memcmp(text, "\xef\xbb\xbf", 3)) j.p += 3;
	js_ws(&j);
	if (j.p == j.end) return 0;
	if (*j.p++ != '{') goto bad;
	js_ws(&j);
	if (j.p < j.end && *j.p == '}') {
		++j.p;
		goto done;
	}
	for (;;) {
		js_ws(&j);
		char key[64];
		if (js_str(&j, key, sizeof(key)) < 0) goto bad;
		js_ws(&j);
		if (j.p >= j.end || *j.p++ != ':') goto bad;
		js_ws(&j);
		const char* v = j.p;
		if (js_skip(&j, 0)) goto bad;
		if (count < cap) {
			memcpy(m[count].key, key, sizeof(key));
			m[count].value = v;
			m[count].value_len = (int)(j.p - v);
			m[count].order = (unsigned)count;
			++count;
		}
		js_ws(&j);
		if (j.p >= j.end) goto bad;
		if (*j.p == ',') { ++j.p; continue; }
		if (*j.p++ == '}') break;
		goto bad;
	}
done:
	js_ws(&j);
	if (j.p == j.end) return count;
bad:
	*line = 1, *col = 1;
	for (const char* q = text; q < j.p && q < j.end; ++q) {
		if (*q == '\n') ++*line, *col = 1;
		else ++*col;
	}
	return FS_EBADJSON;
}

/* ---- config.json (ops 6 to 9) -------------------------------------------------------------------------------- */

#define CF_FILE "/data/leonida/config/config.json"
#define CF_GUARD "/data/leonida/config/config.applying"
#define CJ_MAX 0x240
#define CJ_TEXT 0x100001

static int by_key_then_newest(const void* a, const void* b)
{
	const JsonMember *x = a, *y = b;
	int r = strcmp(x->key, y->key);
	return r ? r : x->order < y->order ? 1 : x->order > y->order ? -1 : 0;
}

/* Merges "key=value" lines (values are raw JSON) into config.json. The newest value of a key wins. */
static int cf_merge(const char* lines, size_t n)
{
	static char text[CJ_TEXT], out[CJ_TEXT + 0x4000];
	static JsonMember m[CJ_MAX];
	int line, col;
	long len = fs_load(CF_FILE, text, sizeof(text));
	if (len == FS_ENOENT) len = 0;
	if (len < 0) return (int)len;
	if (len >= CJ_TEXT) return FS_EFBIG;
	int count = js_object(text, (size_t)len, m, CJ_MAX, &line, &col);
	if (count < 0) return count;
	for (const char *p = lines, *end = lines + n; p < end && count < CJ_MAX;) {
		const char* nl = memchr(p, '\n', (size_t)(end - p));
		if (!nl) nl = end;
		const char* eq = memchr(p, '=', (size_t)(nl - p));
		if (eq && eq > p) {
			size_t k = (size_t)(eq - p) < 63 ? (size_t)(eq - p) : 63;
			memcpy(m[count].key, p, k);
			m[count].key[k] = 0;
			m[count].value = eq + 1;
			m[count].value_len = (int)(nl - eq - 1);
			m[count].order = 0x80000000u | (unsigned)count;
			++count;
		}
		p = nl + 1;
	}
	qsort(m, (size_t)count, sizeof(*m), by_key_then_newest);
	size_t o = 0;
	out[o++] = '{';
	for (int i = 0, first = 1; i < count; ++i) {
		if (i && !strcmp(m[i].key, m[i - 1].key)) continue;
		size_t need = strlen(m[i].key) * 2 + (size_t)m[i].value_len + 16;
		if (o + need > sizeof(out)) return FS_EFBIG;
		o += (size_t)sprintf(out + o, "%s\n  \"", first ? "" : ",");
		for (const char* k = m[i].key; *k; ++k) {
			if (*k == '"' || *k == '\\') out[o++] = '\\';
			out[o++] = *k;
		}
		o += (size_t)sprintf(out + o, "\": ");
		memcpy(out + o, m[i].value, (size_t)m[i].value_len);
		o += (size_t)m[i].value_len;
		first = 0;
	}
	o += (size_t)sprintf(out + o, "%s}\n", o > 1 ? "\n" : "");
	return fs_save(CF_FILE, out, o);
}

typedef struct { uint32_t hash; int32_t value; } CfPair;

static int cf_pair_cmp(const void* a, const void* b)
{
	uint32_t x = ((const CfPair*)a)->hash, y = ((const CfPair*)b)->hash;
	return x < y ? -1 : x > y;
}

/* Writes {count, 0, {fnv1a(key), value}...} for the boolean and numeric members. */
static int cf_read(uint8_t* out, uint32_t cap, uint32_t* len, int* line, int* col)
{
	static char text[CJ_TEXT];
	static JsonMember m[0x200];
	long n = fs_load(CF_FILE, text, sizeof(text));
	if (n == FS_ENOENT) n = 0;
	if (n < 0) return (int)n;
	if (n >= CJ_TEXT) return FS_EFBIG;
	int count = js_object(text, (size_t)n, m, 0x200, line, col);
	if (count < 0) return count;
	qsort(m, (size_t)count, sizeof(*m), by_key_then_newest);
	uint32_t pairs = 0;
	CfPair* p = (CfPair*)(out + 8);
	for (int i = 0; i < count; ++i) {
		if (i && !strcmp(m[i].key, m[i - 1].key)) continue;
		char c = m[i].value[0];
		int32_t v;
		if (c == 't' || c == 'f') v = c == 't';
		else if (c == '-' || (c >= '0' && c <= '9')) {
			double d = strtod(m[i].value, NULL);
			v = d >= 2147483647.0 ? INT32_MAX : d <= -2147483648.0 ? INT32_MIN : (int32_t)d;
		} else continue;
		if (8u * pairs + 16 > cap) return FS_EFBIG;
		p[pairs].hash = fnv1a(m[i].key, strlen(m[i].key));
		p[pairs].value = v;
		++pairs;
	}
	qsort(p, pairs, sizeof(*p), cf_pair_cmp);
	memcpy(out, &pairs, 4);
	memset(out + 4, 0, 4);
	*len = 8 * pairs + 8;
	return 0;
}

/* ---- language.json (op 5) ------------------------------------------------------------------------------------ */

#define LG_FILE "/data/leonida/lang/language.json"

typedef struct { uint32_t hash, order, offset; } LgEntry;

static int lg_cmp(const void* a, const void* b)
{
	const LgEntry *x = a, *y = b;
	if (x->hash != y->hash) return x->hash < y->hash ? -1 : 1;
	return x->order < y->order ? -1 : x->order > y->order;
}

/* Output: {count, total length, {hash, string offset}...} then the strings. */
static int lg_build(uint8_t* out, uint32_t cap, uint32_t* len, int* line, int* col, unsigned* dropped)
{
	static char text[0x100001], values[0x100001];
	static LgEntry e[0x2000];
	*dropped = 0;
	long n = fs_load(LG_FILE, text, sizeof(text));
	if (n < 0) return (int)n;
	if (n >= (long)sizeof(text)) return FS_EFBIG;
	if (cap > 0x20000) cap = 0x20000;
	Json j = {text, text + n};
	unsigned count = 0, used = 0;
	if (n >= 3 && !memcmp(text, "\xef\xbb\xbf", 3)) j.p += 3;
	js_ws(&j);
	if (j.p >= j.end || *j.p++ != '{') goto bad;
	js_ws(&j);
	if (j.p < j.end && *j.p == '}') ++j.p;
	else for (unsigned order = 0;; ++order) {
		char key[256];
		js_ws(&j);
		if (js_str(&j, key, sizeof(key)) < 0) goto bad;
		js_ws(&j);
		if (j.p >= j.end || *j.p++ != ':') goto bad;
		js_ws(&j);
		char* v = values + used;
		int vl = js_str(&j, v, sizeof(values) - used);
		if (vl < 0 || used + (unsigned)vl + 1 >= sizeof(values)) goto bad;
		for (char* c = v; *c; ++c) *c = *c == '<' ? '(' : *c == '>' ? ')' : *c;
		static const char* const brands[] = {"Leonida", "LEONIDA", "AlexZero", "goodfeelings"};
		for (unsigned b = 0; *v && b < 4; ++b)
			if (strstr(key, brands[b]) && !strstr(v, brands[b])) *v = 0, ++*dropped;
		if (key[0] == '_') *v = 0;
		if (count < 0x2000) e[count++] = (LgEntry){fnv1a(key, strlen(key)), order, used};
		used += (unsigned)vl + 1;
		js_ws(&j);
		if (j.p >= j.end) goto bad;
		if (*j.p == ',') { ++j.p; continue; }
		if (*j.p++ == '}') break;
		goto bad;
	}
	js_ws(&j);
	if (j.p != j.end) goto bad;
	qsort(e, count, sizeof(*e), lg_cmp);
	unsigned kept = 0;
	for (unsigned i = 0; i < count; ++i)
		if ((!i || e[i].hash != e[i - 1].hash) && values[e[i].offset]) e[kept++] = e[i];
	uint32_t o = 8 * kept + 8;
	if (o > cap) return FS_EFBIG;
	for (unsigned i = 0; i < kept; ++i) {
		size_t l = strlen(values + e[i].offset) + 1;
		if (o + l > cap) return FS_EFBIG;
		memcpy(out + o, values + e[i].offset, l);
		memcpy(out + 8 + 8 * i, &e[i].hash, 4);
		memcpy(out + 12 + 8 * i, &o, 4);
		o += (uint32_t)l;
	}
	memcpy(out, &kept, 4);
	memcpy(out + 4, &o, 4);
	*len = o;
	return 0;
bad:
	*line = 1, *col = 1;
	for (const char* q = text; q < j.p && q < j.end; ++q) {
		if (*q == '\n') ++*line, *col = 1;
		else ++*col;
	}
	return FS_EBADJSON;
}

/* ---- saved locations: /data/leonida/xml/teleports (ops 10 to 12, helper tx_*) ------------------------------ */

#include <dirent.h>
#include <math.h>
#include <sys/stat.h>

#define TX_DIR "/data/leonida/xml/teleports"
#define TX_OLD "/data/leonida/xml/teleports.xml"
#define TX_AUTHOR "/data/leonida/config/teleport_author.txt"
#define TX_MAX 200
#define TX_NO_HEADING 1000000000.0f

typedef struct {
	float x, y, z, heading;
	char name[32], author[32];
} Location;

typedef struct { size_t start, end; } Span;

/* At most 31 bytes of valid UTF-8, control characters as spaces, invalid sequences as '?'. */
static void tx_name(char out[32], const char* s)
{
	size_t o = 0;
	memset(out, 0, 32);
	while (*s) {
		uint8_t c = (uint8_t)*s;
		int n = c < 0x80 ? 0 : c >= 0xc2 && c < 0xe0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : c >= 0xf0 && c < 0xf5 ? 3 : -1;
		uint32_t cp = n < 0 ? 0 : c & (0x3fu >> n);
		int ok = n >= 0;
		for (int i = 1; ok && i <= n; ++i) {
			if (((uint8_t)s[i] & 0xc0) != 0x80) ok = 0;
			else cp = cp << 6 | ((uint8_t)s[i] & 0x3f);
		}
		if (ok && n == 2 && (cp < 0x800 || (cp & 0xfffff800u) == 0xd800)) ok = 0;
		if (ok && n == 3 && (cp < 0x10000 || cp > 0x10ffff)) ok = 0;
		if (!ok) {
			if (o + 1 > 31) return;
			out[o++] = '?';
			++s;
			while (((uint8_t)*s & 0xc0) == 0x80) ++s;
			continue;
		}
		if (o + (size_t)n + 1 > 31) return;
		if (!n) out[o++] = c < 0x21 || c == 127 ? ' ' : (char)c;
		else memcpy(out + o, s, (size_t)n + 1), o += (size_t)n + 1;
		s += n + 1;
	}
}

/* XML attribute text: entities and numeric references decoded, control characters as spaces, 255 bytes max. */
static void tx_unesc(const char* s, size_t n, char out[256])
{
	static const struct { const char* name; char c; } ents[] = {{"amp;", '&'}, {"lt;", '<'}, {"gt;", '>'}, {"quot;", '"'}, {"apos;", '\''}};
	size_t o = 0;
	for (size_t i = 0; i < n && o < 255;) {
		char buf[5] = {s[i], 0};
		size_t used = 1;
		if (s[i] == '&') {
			for (size_t e = 0; e < 5; ++e) {
				size_t l = strlen(ents[e].name);
				if (n - i - 1 >= l && !memcmp(s + i + 1, ents[e].name, l)) buf[0] = ents[e].c, used = l + 1;
			}
			if (used == 1 && i + 1 < n && s[i + 1] == '#') {
				int hex = i + 2 < n && (s[i + 2] | 32) == 'x';
				const char* p = s + i + 2 + hex;
				char* end;
				unsigned long cp = strtoul(p, &end, hex ? 16 : 10);
				if (end > p && end < s + n && *end == ';' && cp >= 1 && cp <= 0x10ffff) {
					if (cp < 0x80) buf[0] = (char)cp;
					else if (cp < 0x800) buf[0] = (char)(0xc0 | cp >> 6), buf[1] = (char)(0x80 | (cp & 63));
					else if (cp < 0x10000)
						buf[0] = (char)(0xe0 | cp >> 12), buf[1] = (char)(0x80 | (cp >> 6 & 63)), buf[2] = (char)(0x80 | (cp & 63));
					else
						buf[0] = (char)(0xf0 | cp >> 18), buf[1] = (char)(0x80 | (cp >> 12 & 63)),
						buf[2] = (char)(0x80 | (cp >> 6 & 63)), buf[3] = (char)(0x80 | (cp & 63));
					used = (size_t)(end - (s + i)) + 1;
				}
			}
		}
		for (char* b = buf; *b && o < 255; ++b) out[o++] = (uint8_t)*b < 0x21 ? ' ' : *b;
		if (!buf[0]) break;
		i += used;
	}
	out[o] = 0;
}

static int tx_number(const char* s, float* v)
{
	char* end;
	float f = strtof(s, &end);
	while (*end == ' ') ++end;
	if (end == s || *end || !(fabsf(f) <= 100000.0f)) return 0;
	*v = f;
	return 1;
}

static int is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

/* Collects valid <Location> elements. good counts all of them, bad the rejected ones;
 * line is where the first bad one starts. Returns how many were stored. */
static int tx_parse(const char* t, size_t n, Location* out, int cap, int* good, int* bad, int* line, Span* spans)
{
	int stored = 0;
	*good = *bad = *line = 0;
	for (size_t i = 0; i < n;) {
		if (n - i >= 4 && !memcmp(t + i, "<!--", 4)) {
			const char* e = NULL;
			for (size_t k = i + 4; k + 3 <= n; ++k)
				if (!memcmp(t + k, "-->", 3)) { e = t + k; break; }
			i = e ? (size_t)(e - t) + 3 : n;
			continue;
		}
		if (n - i < 10 || memcmp(t + i, "<Location", 9) || !(is_space(t[i + 9]) || t[i + 9] == '/' || t[i + 9] == '>')) {
			++i;
			continue;
		}
		Location l = {0, 0, 0, TX_NO_HEADING, {0}, {0}};
		unsigned flags = 0;
		size_t p = i + 9, end = n;
		for (;;) {
			while (p < n && is_space(t[p])) ++p;
			if (p >= n) break;
			if (n - p >= 2 && t[p] == '/' && t[p + 1] == '>') { end = p + 2; break; }
			if (t[p] == '>') {
				const char* c = NULL;
				for (size_t k = p; k + 11 <= n; ++k)
					if (!memcmp(t + k, "</Location>", 11)) { c = t + k; break; }
				end = c ? (size_t)(c - t) + 11 : p + 1;
				break;
			}
			size_t a = p;
			while (p < n && (isalnum((uint8_t)t[p]) || t[p] == '-' || t[p] == '_' || t[p] == '.' || t[p] == ':')) ++p;
			size_t alen = p - a;
			while (p < n && (t[p] == ' ' || t[p] == '\t')) ++p;
			if (!alen || p >= n || t[p] != '=') {
				while (p < n && t[p] != '>') ++p;
				end = p < n ? p + 1 : n;
				flags |= 8;
				break;
			}
			++p;
			while (p < n && (t[p] == ' ' || t[p] == '\t')) ++p;
			if (p >= n || (t[p] != '"' && t[p] != '\'')) {
				while (p < n && t[p] != '>') ++p;
				end = p < n ? p + 1 : n;
				flags |= 8;
				break;
			}
			char q = t[p++];
			size_t v = p;
			while (p < n && t[p] != q) ++p;
			if (p >= n) { end = n; flags |= 8; break; }
			char val[256];
			tx_unesc(t + v, p - v, val);
			++p;
			if (alen == 1 && t[a] == 'x') flags |= tx_number(val, &l.x) ? 1 : 8;
			else if (alen == 1 && t[a] == 'y') flags |= tx_number(val, &l.y) ? 2 : 8;
			else if (alen == 1 && t[a] == 'z') flags |= tx_number(val, &l.z) ? 4 : 8;
			else if (alen == 4 && !memcmp(t + a, "name", 4)) tx_name(l.name, val);
			else if (alen == 6 && !memcmp(t + a, "author", 6)) tx_name(l.author, val);
			else if (alen == 7 && !memcmp(t + a, "heading", 7) && !tx_number(val, &l.heading)) flags |= 8;
		}
		if (flags == 7 && fabsf(l.x) <= 12000.0f && fabsf(l.y) <= 12000.0f && l.z >= -200.0f && l.z <= 3000.0f) {
			if (!l.name[0]) snprintf(l.name, sizeof(l.name), "Location %d", *good + 1);
			if (stored < cap) {
				if (out) out[stored] = l;
				if (spans) spans[stored] = (Span){i, end};
				++stored;
			}
			++*good;
		} else if (!(*bad)++) {
			*line = 1;
			for (size_t k = 0; k < i; ++k) *line += t[k] == '\n';
		}
		i = end > i ? end : i + 1;
	}
	return stored;
}

static int tx_cmp(const void* a, const void* b)
{
	const Location *x = a, *y = b;
	int r = strcasecmp(x->name, y->name);
	return r ? r : strcasecmp(x->author, y->author);
}

static int tx_same(const Location* a, const Location* b)
{
	return !strncmp(a->name, b->name, 32) && !strncmp(a->author, b->author, 32) && a->x == b->x && a->y == b->y && a->z == b->z;
}

static long tx_read(const char* ps5, char* buf)
{
	long n = fs_load(ps5, buf, 0x10001);
	if (n > 0x10000) return FS_EFBIG;
	if (n >= 0) buf[n] = 0;
	return n;
}

/* Lists the folder into list (sorted), or with find set, puts the file holding find in path and returns 1. */
static int tx_scan(Location* list, int cap, int* total, int* bad_files, char* first_bad, const Location* find, char* path)
{
	static char text[0x10001];
	static Location found[TX_MAX];
	char dir[300];
	fs_path(dir, sizeof(dir), TX_DIR);
	DIR* d = opendir(dir);
	*total = *bad_files = 0;
	if (first_bad) *first_bad = 0;
	if (!d) return -errno;
	int count = 0;
	struct dirent* e;
	for (int files = 0; files < 2000 && (e = readdir(d)); ++files) {
		size_t l = strlen(e->d_name);
		if (e->d_name[0] == '.' || l < 5 || l > 200 || strcasecmp(e->d_name + l - 4, ".xml")) continue;
		char ps5[300];
		snprintf(ps5, sizeof(ps5), "%s/%s", TX_DIR, e->d_name);
		long n = tx_read(ps5, text);
		int good = 0, bad = 0, line, got = 0;
		if (n >= 0) got = tx_parse(text, (size_t)n, found, TX_MAX, &good, &bad, &line, NULL);
		if (n < 0 || !good || bad) {
			if (first_bad && !(*bad_files))
				snprintf(first_bad, 300, "%s: %s", e->d_name,
				         n == FS_EFBIG ? "over 64 KB" : n < 0 ? "not readable" : bad ? "a <Location> not understood" : "no <Location>");
			++*bad_files;
		}
		for (int i = 0; i < got; ++i) {
			if (find && tx_same(&found[i], find)) {
				snprintf(path, 300, "%s", ps5);
				closedir(d);
				return 1;
			}
			if (list && count < cap) list[count++] = found[i];
		}
		*total += good;
	}
	closedir(d);
	if (find) return 0;
	qsort(list, (size_t)count, sizeof(*list), tx_cmp);
	return count;
}

/* Lowercase-free file name part: letters, digits, _ and -, spaces collapsed, others as one _. */
static void tx_fpart(char* out, const char* s, const char* fallback)
{
	size_t n = 0;
	for (; *s && n < 40; ++s) {
		uint8_t c = (uint8_t)*s;
		if (((c | 32) >= 'a' && (c | 32) <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-') out[n++] = (char)c;
		else if ((c & 0xc0) == 0x80) continue;
		else if (c == ' ') { if (n && out[n - 1] != ' ') out[n++] = ' '; }
		else if (!n || out[n - 1] != '_') out[n++] = '_';
	}
	while (n && out[n - 1] == ' ') --n;
	if (!n) n = (size_t)sprintf(out, "%s", fallback);
	out[n] = 0;
}

static void xml_escape(char** o, const char* s)
{
	for (; *s; ++s) {
		const char* r = *s == '"' ? "&quot;" : *s == '&' ? "&amp;" : *s == '<' ? "&lt;" : *s == '>' ? "&gt;" : NULL;
		if (r) *o += sprintf(*o, "%s", r);
		else *(*o)++ = (uint8_t)*s < 0x21 ? ' ' : *s;
	}
}

static int tx_exists(const char* ps5)
{
	char p[300];
	struct stat st;
	fs_path(p, sizeof(p), ps5);
	return !stat(p, &st) || errno != ENOENT;
}

static int tx_new(Location* l, char* path)
{
	static Location list[TX_MAX];
	if (!(fabsf(l->x) <= 12000.0f) || !(fabsf(l->y) <= 12000.0f) || !(l->z >= -200.0f && l->z <= 3000.0f)) return -33;
	char t[32];
	memcpy(t, l->name, 32), t[31] = 0, tx_name(l->name, t);
	memcpy(t, l->author, 32), t[31] = 0, tx_name(l->author, t);
	if (!l->author[0]) strcpy(l->author, "unknown");
	if (!l->name[0]) {
		int total, bad, n = tx_scan(list, TX_MAX, &total, &bad, NULL, NULL, NULL);
		for (int k = 1; !l->name[0]; ++k) {
			snprintf(t, sizeof(t), "Location %d", k);
			int used = 0;
			for (int i = 0; i < n && !used; ++i) used = !strcmp(list[i].name, t);
			if (!used) strcpy(l->name, t);
		}
	}
	char a[48], b[48];
	tx_fpart(a, l->name, "Location");
	tx_fpart(b, l->author, "unknown");
	snprintf(path, 300, "%s/%s_by_%s.xml", TX_DIR, a, b);
	for (int k = 2; tx_exists(path); ++k) {
		if (k == 100) return -17;
		snprintf(path, 300, "%s/%s_by_%s (%d).xml", TX_DIR, a, b, k);
	}
	char doc[1024], *o = doc;
	o += sprintf(o, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
	                "<!-- Leonida saved location (XML_TELEPORTS.md). Share it: copy this file into /data/leonida/xml/teleports/ -->\n"
	                "<Teleports version=\"2\">\n  <Location name=\"");
	xml_escape(&o, l->name);
	o += sprintf(o, "\" author=\"");
	xml_escape(&o, l->author);
	o += sprintf(o, "\" x=\"%.2f\" y=\"%.2f\" z=\"%.2f\"", l->x, l->y, l->z);
	if (fabsf(l->heading) <= 360.0f) o += sprintf(o, " heading=\"%.1f\"", l->heading);
	o += sprintf(o, "/>\n</Teleports>\n");
	return fs_save(path, doc, (size_t)(o - doc));
}

/* Moves the v0.5 single file into the folder, one file per location. */
static void tx_migrate(void (*log)(const char*, ...))
{
	static char text[0x10001];
	static Location list[TX_MAX];
	long n = tx_read(TX_OLD, text);
	if (n < 0) return;
	char from[300], to[300], ps5[320], path[300];
	fs_path(from, sizeof(from), TX_OLD);
	snprintf(ps5, sizeof(ps5), "%s.migrated", TX_OLD);
	for (int k = 2; tx_exists(ps5) && k < 100; ++k) snprintf(ps5, sizeof(ps5), "%s.migrated%d", TX_OLD, k);
	fs_path(to, sizeof(to), ps5);
	if (rename(from, to)) {
		log("helper: %s not moved into %s/: errno %d", TX_OLD, TX_DIR, errno);
		return;
	}
	int good, bad, line, got = tx_parse(text, (size_t)n, list, TX_MAX, &good, &bad, &line, NULL), moved = 0;
	for (int i = 0; i < got; ++i) moved += !tx_new(&list[i], path);
	log("helper: %s: %d of %d locations moved into %s/ (%d not understood), the old file kept as %s", TX_OLD, moved, got,
	    TX_DIR, bad, ps5);
}

static int tx_delete(const Location* find, char* path)
{
	static char text[0x10001], out[0x10001];
	static Location list[TX_MAX];
	static Span spans[TX_MAX];
	int total, bad;
	int r = tx_scan(NULL, 0, &total, &bad, NULL, find, path);
	if (r <= 0) return r ? r : -3;
	long n = tx_read(path, text);
	if (n < 0) return (int)n;
	int good, line, got = tx_parse(text, (size_t)n, list, TX_MAX, &good, &bad, &line, spans), i = 0;
	while (i < got && !tx_same(&list[i], find)) ++i;
	if (i == got) return -3;
	size_t s = spans[i].start, e = spans[i].end;
	size_t ls = s, le = e;
	while (ls && (text[ls - 1] == ' ' || text[ls - 1] == '\t')) --ls;
	while (le < (size_t)n && (text[le] == ' ' || text[le] == '\t' || text[le] == '\r')) ++le;
	if ((!ls || text[ls - 1] == '\n') && (le == (size_t)n || text[le] == '\n')) s = ls, e = le < (size_t)n ? le + 1 : le;
	size_t m = (size_t)n - (e - s);
	memcpy(out, text, s);
	memcpy(out + s, text + e, (size_t)n - e);
	tx_parse(out, m, NULL, 0, &good, &bad, &line, NULL);
	if (good) return fs_save(path, out, m);
	char p[300];
	fs_path(p, sizeof(p), path);
	return remove(p) ? -errno : 0;
}

/* The menu's 16096-byte block: {magic, count, bad files, total, 48 zero bytes, author[32], Location[200]}. */
static int tx_op(unsigned op, uint8_t* block, uint32_t cap, uint32_t* len, void (*log)(const char*, ...))
{
	static Location list[TX_MAX];
	char path[300] = "", bad_first[300];
	int r = 0;
	*len = 0;
	if (cap != 16096) return FS_EINVAL;
	fs_mkdirs();
	tx_migrate(log);
	if (op == 11 || op == 12) {
		Location l;
		memcpy(&l, block + 16, sizeof(l));
		if (op == 12) {
			r = tx_delete(&l, path);
			if (r == -3) log("helper: %s: that location is not in the folder any more (FTP edit?): Reload folder", TX_DIR);
			else if (!r) log("helper: saved location deleted from %s", path);
		} else {
			l.heading = fabsf(l.heading) <= 7.0f ? l.heading * 57.29578f : TX_NO_HEADING;
			if (l.heading != TX_NO_HEADING && l.heading < 0) l.heading += 360.0f;
			r = tx_new(&l, path);
			if (!r) {
				log("helper: saved location written: %s", path);
				if (strcmp(l.author, "unknown")) fs_save(TX_AUTHOR, l.author, strlen(l.author));
			}
		}
		if (r == -33) log("helper: %s: position outside the map: not saved", TX_DIR);
		if (r) return r;
	}
	int total, bad;
	int n = tx_scan(list, TX_MAX, &total, &bad, bad_first, NULL, NULL);
	if (n < 0) return n;
	if (bad) log("helper: %s: %d file(s) skipped or with a bad <Location>, the first: %s", TX_DIR, bad, bad_first);
	if (total > n) log("helper: %s: %d locations, the menu lists %d", TX_DIR, total, n);
	for (int i = 0; i < n; ++i)
		if (list[i].heading != TX_NO_HEADING) list[i].heading *= 0.01745329f;
	uint32_t head[4] = {0x3147414Cu, (uint32_t)n, (uint32_t)bad, (uint32_t)total};
	memcpy(block, head, 16);
	memset(block + 16, 0, 80);
	char a[64];
	long k = fs_load(TX_AUTHOR, a, 31);
	if (k > 0) a[k] = 0, tx_name((char*)block + 64, a);
	memcpy(block + 96, list, sizeof(Location) * (size_t)n);
	*len = 96 + 80 * (uint32_t)n;
	return 0;
}

/* ---- XML records (helper cx_op): outfits, garage cars, model favorites ---------------------------------------- */
/* Kinds 1-3. The menu's block: {magic, count, bad files, total} + CxRec (request / header) at +16, items at +104
 * (8 bytes each), the folder list (CxRec[200], sorted by name then author) at +2152: 19752 bytes. */
#define CX_LIST 200
#define CX_ITEMS 256

typedef struct {
	char name[32], author[32];
	uint64_t model;
	uint32_t base, fnv; /* base: outfit's ready outfit; fnv: FNV-1a of the items */
	uint16_t count;
	uint8_t neon, kind;
	uint32_t zero;
} CxRec;
_Static_assert(sizeof(CxRec) == 88, "the menu's record");

typedef struct { const char *dir, *root, *item, *label; int max; } CxKind;
static const CxKind cx_k[6] = {{0}, {"outfits", "Outfit", "Item", "Outfit", 255}, {"garage", "Vehicle", "Part", "Car", 250},
                               {"favorites", "Favorites", "Model", "Favorites", 255},
                               {"spooner/maps", "SpoonerPlacements", "Placement", "Map", 72},
                               {"spooner/vehicles", "Vehicle", "Attachment", "Build", 72}};

static uint32_t fnv_bytes(const void* p, size_t n)
{
	uint32_t h = 2166136261u;
	for (size_t i = 0; i < n; ++i) h = (h ^ ((const uint8_t*)p)[i]) * 16777619u;
	return h;
}

/* cx_num: spaces, a decimal or 0x number, spaces; at most max. */
static int cx_num(const char* s, uint64_t* v, uint64_t max)
{
	while (*s == ' ') ++s;
	if (*s < '0' || *s > '9') return 0;
	char* e;
	errno = 0;
	unsigned long long x = strtoull(s, &e, s[0] == '0' && (s[1] | 32) == 'x' ? 16 : 10);
	while (*e == ' ') ++e;
	if (*e || errno || x > max) return 0;
	*v = x;
	return 1;
}

static int cx_delim(uint8_t c) { return !c || c == '\t' || c == '\n' || c == '\r' || c == ' ' || c == '/' || c == '>'; }
static int cx_ws(uint8_t c) { return !c || c == '\t' || c == '\n' || c == '\r' || c == ' '; }

/* One attribute from t[*i]: 1 = name at t+*an (length *al), unescaped value in val; 0 = end of tag (*closed: "/>"); -1 = bad. */
static int cx_attr(const char* t, size_t n, size_t* i, size_t* an, size_t* al, char val[256], int* closed)
{
	size_t p = *i;
	while (p < n && cx_ws((uint8_t)t[p])) ++p;
	if (p >= n) return -1;
	if (n - p >= 2 && t[p] == '/' && t[p + 1] == '>') return *i = p + 2, *closed = 1, 0;
	if (t[p] == '>') return *i = p + 1, *closed = 0, 0;
	size_t s = p;
	while (p < n && (isalnum((uint8_t)t[p]) || t[p] == '-' || t[p] == ':' || t[p] == '_')) ++p;
	if (p == s) return -1;
	*an = s, *al = p - s;
	while (p < n && (t[p] == ' ' || t[p] == '\t')) ++p;
	if (p >= n || t[p] != '=') return -1;
	++p;
	while (p < n && (t[p] == ' ' || t[p] == '\t')) ++p;
	if (p >= n || (t[p] != '"' && t[p] != '\'')) return -1;
	char q = t[p++];
	size_t v = p;
	while (p < n && t[p] != q) ++p;
	if (p >= n) return -1;
	tx_unesc(t + v, p - v, val);
	*i = p + 1;
	return 1;
}

#define CX_IS(name) (al == sizeof(name) - 1 && !memcmp(t + an, name, al))

/* Parses one file of kind k into r and items; NULL or why it is not loaded. */
static const char* cx_parse(const char* t, size_t n, int k, CxRec* r, uint32_t (*items)[2])
{
	const CxKind* K = &cx_k[k];
	size_t rl = strlen(K->root), il = strlen(K->item), an = 0, al = 0;
	char val[256];
	int state = 0, closed = 0, a;
	memset(r, 0, sizeof(*r));
	r->kind = (uint8_t)k;
	for (size_t i = 0; i < n; ++i) {
		if (n - i >= 4 && !memcmp(t + i, "<!--", 4)) {
			size_t j = i + 4;
			while (j + 3 <= n && memcmp(t + j, "-->", 3)) ++j;
			if (j + 3 > n) return "a comment is not closed";
			i = j + 2;
			continue;
		}
		if (t[i] != '<') continue;
		if (!state) {
			if (n - i <= rl + 1 || memcmp(t + i + 1, K->root, rl) || !cx_delim((uint8_t)t[i + 1 + rl])) continue;
			size_t p = i + 1 + rl;
			uint64_t v;
			while ((a = cx_attr(t, n, &p, &an, &al, val, &closed)) > 0) {
				if (CX_IS("name")) tx_name(r->name, val);
				else if (CX_IS("author")) tx_name(r->author, val);
				else if (CX_IS("model") && k != 3) {
					if (!cx_num(val, &v, UINT64_MAX)) return "bad model";
					r->model = v;
				} else if (CX_IS("base") && k == 1) {
					if (!cx_num(val, &v, UINT32_MAX)) return "bad base";
					r->base = (uint32_t)v;
				} else if (CX_IS("neon") && k == 2) {
					if (!cx_num(val, &v, 255)) return "bad neon";
					r->neon = (uint8_t)v;
				}
			}
			if (a < 0) return "the root element is not understood";
			if (closed) { state = 2; break; }
			state = 1, i = p - 1;
			continue;
		}
		if (n - i > il + 1 && !memcmp(t + i + 1, K->item, il) && cx_delim((uint8_t)t[i + 1 + il])) {
			size_t p = i + 1 + il;
			uint64_t h = 0, var = 0, v;
			int has = 0;
			while ((a = cx_attr(t, n, &p, &an, &al, val, &closed)) > 0) {
				if (CX_IS("hash")) {
					if (!cx_num(val, &v, k == 3 ? UINT64_MAX : UINT32_MAX)) return "bad hash";
					h = v, has = 1;
				} else if (CX_IS("variant") && k == 1) {
					if (!cx_num(val, &v, UINT32_MAX)) return "bad variant";
					var = v;
				}
			}
			if (a || !closed || !has || !h) return "an entry is not understood (hash, \"/>\")";
			if (r->count >= K->max) return "too many entries";
			items[r->count][0] = (uint32_t)h;
			items[r->count][1] = k == 3 ? (uint32_t)(h >> 32) : (uint32_t)var;
			++r->count;
			i = p - 1;
			continue;
		}
		if (n - i >= rl + 3 && t[i + 1] == '/' && !memcmp(t + i + 2, K->root, rl) && t[i + 2 + rl] == '>') { state = 2; break; }
	}
	if (!state) return k == 1 ? "no <Outfit>" : k == 2 ? "no <Vehicle>" : "no <Favorites>";
	if (state < 2) return "the root element is not closed";
	if (!r->model && k != 3) return "no model";
	r->fnv = fnv_bytes(items, 8u * r->count);
	return NULL;
}


/* ---- Spooner maps (kind 4) and vehicle builds (kind 5): the menu's 15136-byte sx record at block +19752 ---------- */
#define SX_MAX 72
#define SX_PARTS 2048
typedef struct {
	uint64_t model;
	float pos[6], att[6]; /* X Y Z Pitch Roll Yaw; att: offset from the parent */
	uint16_t scale, pstart, pcount; /* scale x100 */
	uint8_t type, flags, bone, neon, attach; /* flags: 1 frozen, 2 collision proof, 4 hidden, 8 invincible, 16 collision while attached */
	uint8_t pad[5];                         /* attach: 0xff none, 0xfe player, 0xfd vehicle, else the entry index */
	char hname[24];
} SxEnt;
typedef struct {
	uint32_t count, flags, pad, alpha; /* flags 1: player invisible (build) */
	float ref[3];
	uint32_t pad2;
	SxEnt e[SX_MAX];
	uint32_t parts[SX_PARTS];
} SxRec;
_Static_assert(sizeof(SxEnt) == 96 && sizeof(SxRec) == 15136, "the menu's sx record");

static const char* const sx_bones[6] = {"root", "skel_head", "skel_spine3", "skel_l_hand", "skel_r_hand", "skel_pelvis"};

static void sx_hname(char out[24], const char* s)
{
	int i = 0;
	for (; s[i] && i < 23; ++i) out[i] = isalnum((uint8_t)s[i]) || strchr("_.-", s[i]) ? s[i] : '_';
	memset(out + i, 0, (size_t)(24 - i));
}

/* true/1 or false/0; with inv, true clears the bit (IsVisible). */
static int sx_bool(const char* v, uint8_t* flags, uint8_t bit, int inv)
{
	int t = !strcasecmp(v, "true") || !strcmp(v, "1");
	if (!t && strcasecmp(v, "false") && strcmp(v, "0")) return 0;
	if (t != inv) *flags |= bit;
	else *flags &= (uint8_t)~bit;
	return 1;
}

static int sx_flt(const char* v, float* out)
{
	if (!*v || strchr(v, 'x') || strchr(v, 'X')) return 0;
	char* e;
	errno = 0;
	float f = strtof(v, &e);
	while (*e == ' ') ++e;
	if (*e || errno || !(fabsf(f) <= 3.4e38f)) return 0;
	*out = f;
	return 1;
}

static int sx_axis(const char* n, size_t l)
{
	static const char* const ax[6] = {"X", "Y", "Z", "Pitch", "Roll", "Yaw"};
	for (int i = 0; i < 6; ++i)
		if (strlen(ax[i]) == l && !memcmp(n, ax[i], l)) return i;
	return -1;
}

typedef struct { uint32_t handle, target; uint8_t kind, attached, vp; const char* err; } SxTmp;

/* Parses a map / build into out (valid entries only, attachments re-indexed). NULL or why the file is skipped;
 * *left = entries left out, why_entry = the first one. */
static const char* sx_parse(const char* t, size_t n, int k, SxRec* out, CxRec* r, int* left, char why_entry[128])
{
	static SxEnt P[SX_MAX + 1];
	static SxTmp T[SX_MAX + 1];
	static uint32_t parts[SX_PARTS];
	const char* root = k == 4 ? "SpoonerPlacements" : "Vehicle";
	size_t stack[16], slen[16], body[16], an, al;
	int depth = 0, ne = 0, cur = -1, edepth = -1, sub = 0, closed_root = 0, a, closed;
	uint32_t np = 0;
	char val[256];
	memset(out, 0, sizeof(*out));
	*left = 0, *why_entry = 0;
	memset(r, 0, sizeof(*r));
	r->kind = (uint8_t)k;
#define SX_ERR(e, m) do { if (!T[e].err) T[e].err = (m); } while (0)
#define SX_NEW(d) do { int e_ = ne < SX_MAX ? ne : SX_MAX; memset(&P[e_], 0, sizeof(P[e_])); memset(&T[e_], 0, sizeof(T[e_])); \
	P[e_].scale = 100, P[e_].attach = 0xff, P[e_].pstart = (uint16_t)np; if (ne >= SX_MAX) T[e_].err = "too many entries (72)"; \
	++ne, cur = e_, edepth = (d), sub = 0; } while (0)
	for (size_t i = 0; i < n && !closed_root; ++i) {
		if (t[i] != '<') continue;
		if (n - i >= 4 && !memcmp(t + i, "<!--", 4)) {
			size_t j = i + 4;
			while (j + 3 <= n && memcmp(t + j, "-->", 3)) ++j;
			if (j + 3 > n) return "a comment is not closed";
			i = j + 2;
			continue;
		}
		if (n - i >= 2 && t[i + 1] == '?') {
			size_t j = i + 2;
			while (j + 2 <= n && memcmp(t + j, "?>", 2)) ++j;
			if (j + 2 > n) return "<? is not closed";
			i = j + 1;
			continue;
		}
		if (n - i >= 2 && t[i + 1] == '!') return "<! (CDATA / DOCTYPE) is not understood";
		int end = n - i >= 2 && t[i + 1] == '/';
		size_t ns = i + 1 + (size_t)end, p = ns;
		while (p < n && (isalnum((uint8_t)t[p]) || strchr("_-:.", t[p]))) ++p;
		if (p == ns) return "a tag is not understood";
		const char* nm = t + ns;
		size_t nl = p - ns;
#define NM(s) (nl == sizeof(s) - 1 && !memcmp(nm, s, nl))
		if (end) {
			if (!depth || slen[depth - 1] != nl || memcmp(t + stack[depth - 1], nm, nl)) return "an end tag does not match its start tag";
			while (p < n && cx_ws((uint8_t)t[p])) ++p;
			if (p >= n || t[p] != '>') return "an end tag is not understood";
			/* the text of a leaf element, trimmed */
			size_t b = body[depth - 1], e = i;
			while (b < e && cx_ws((uint8_t)t[b])) ++b;
			while (e > b && cx_ws((uint8_t)t[e - 1])) --e;
			tx_unesc(t + b, e - b, val);
			int d = depth - 1;
			uint64_t v;
			const char* pn = d ? t + stack[d - 1] : "";
			size_t pl = d ? slen[d - 1] : 0;
			if (k == 4 && d == 2 && pl == 15 && !memcmp(pn, "ReferenceCoords", 15)) {
				int x = sx_axis(nm, nl);
				float f;
				if (x >= 0 && x < 3 && sx_flt(val, &f)) out->ref[x] = f;
			} else if (cur >= 0 && d == edepth + 1) {
				SxEnt* E = &P[cur];
				if (NM("ModelHash")) {
					if (cx_num(val, &v, UINT64_MAX) && v) E->model = v;
					else SX_ERR(cur, "bad ModelHash");
				} else if (NM("Type")) {
					if (cx_num(val, &v, 3) && v) E->type = (uint8_t)v;
					else SX_ERR(cur, "bad Type (1 ped, 2 vehicle, 3 object)");
				} else if (NM("HashName")) sx_hname(E->hname, val);
				else if (NM("InitialHandle")) {
					if (cx_num(val, &v, UINT32_MAX)) T[cur].handle = (uint32_t)v;
					else SX_ERR(cur, "bad InitialHandle");
				} else if (NM("FrozenPos")) { if (!sx_bool(val, &E->flags, 1, 0)) SX_ERR(cur, "bad FrozenPos"); }
				else if (NM("IsVisible")) { if (!sx_bool(val, &E->flags, 4, 1)) SX_ERR(cur, "bad IsVisible"); }
				else if (NM("IsInvincible")) { if (!sx_bool(val, &E->flags, 8, 0)) SX_ERR(cur, "bad IsInvincible"); }
				else if (NM("IsCollisionProof")) { if (!sx_bool(val, &E->flags, 2, 0)) SX_ERR(cur, "bad IsCollisionProof"); }
				else if (NM("Scale")) {
					float f;
					if (sx_flt(val, &f) && f >= 0.1f && f <= 10.0f) E->scale = (uint16_t)(int)(f * 100.0f + 0.5f);
					else SX_ERR(cur, "Scale is not 0.1 - 10");
				} else if (k == 5 && cur == 0 && NM("PlayerInvisible")) {
					uint8_t f = (uint8_t)out->flags;
					if (sx_bool(val, &f, 1, 0)) out->flags = f;
				} else if (k == 5 && cur == 0 && NM("PlayerAlpha")) {
					if (cx_num(val, &v, UINT32_MAX)) out->alpha = (uint32_t)v;
				} else if (NM("PositionRotation") || NM("Attachment") || NM("VehicleProperties")) sub = 0;
			} else if (cur >= 0 && d == edepth + 2 && (sub == 1 || sub == 2)) {
				SxEnt* E = &P[cur];
				int x = sx_axis(nm, nl);
				float f;
				if (x >= 0) {
					if (sx_flt(val, &f)) (sub == 1 ? E->pos : E->att)[x] = f;
					else SX_ERR(cur, "a coordinate is not a number");
				} else if (sub == 2 && NM("AttachedTo")) {
					T[cur].kind = !strcasecmp(val, "PLAYER") ? 1 : !strcasecmp(val, "VEHICLE") ? 2 : cx_num(val, &v, UINT32_MAX) ? 3 : 0;
					if (T[cur].kind == 3) T[cur].target = (uint32_t)v;
					if (!T[cur].kind) SX_ERR(cur, "AttachedTo is not PLAYER, VEHICLE or an InitialHandle");
				} else if (sub == 2 && NM("Bone")) {
					int b = -1;
					for (int j = 0; j < 6; ++j)
						if (!strcasecmp(val, sx_bones[j])) b = j;
					if (b < 0) SX_ERR(cur, "unknown Bone");
					else E->bone = (uint8_t)b;
				} else if (sub == 2 && NM("CollisionWhileAttached")) {
					if (!sx_bool(val, &E->flags, 16, 0)) SX_ERR(cur, "bad CollisionWhileAttached");
				}
			}
			if (cur >= 0 && d == edepth) {
				if (k == 5 && cur > 0) cur = 0, edepth = 0, sub = 0;
				else cur = -1, edepth = -1;
			}
			if (d == 0) closed_root = 1;
			--depth;
			i = p;
			continue;
		}
		/* a start tag */
		if (!depth && !(nl == strlen(root) && !memcmp(nm, root, nl))) return k == 4 ? "no <SpoonerPlacements>" : "no <Vehicle>";
		if (depth >= 15) return "nested too deep";
		int d = depth;
		const char* pn = d ? t + stack[d - 1] : "";
		size_t pl = d ? slen[d - 1] : 0;
		if (k == 5 && d == 0) { SX_NEW(0); P[0].type = 2; }
		else if (k == 4 && d == 1 && NM("Placement")) SX_NEW(1);
		else if (k == 5 && d == 2 && NM("Attachment") && pl == 18 && !memcmp(pn, "SpoonerAttachments", 18)) SX_NEW(2);
		else if (cur >= 0 && d == edepth + 1) {
			sub = NM("PositionRotation") ? 1 : NM("Attachment") ? 2 : NM("VehicleProperties") ? 3 : 0;
			if (sub == 2) T[cur].attached = 0;
			if (sub == 3) ++T[cur].vp, P[cur].pstart = (uint16_t)np, P[cur].pcount = 0;
		}
		int is_part = cur >= 0 && d == edepth + 2 && sub == 3 && NM("Part"), has = 0;
		uint64_t h = 0, v;
		while ((a = cx_attr(t, n, &p, &an, &al, val, &closed)) > 0) {
			if (!d && CX_IS("name")) tx_name(r->name, val);
			else if (!d && CX_IS("author")) tx_name(r->author, val);
			if (cur < 0) continue;
			if (sub == 2 && d == edepth + 1 && CX_IS("isAttached")) {
				uint8_t f = 0;
				if (sx_bool(val, &f, 1, 0)) T[cur].attached = f;
			} else if (sub == 3 && d == edepth + 1 && CX_IS("neon")) {
				if (cx_num(val, &v, 10)) P[cur].neon = (uint8_t)v;
				else SX_ERR(cur, "bad neon");
			} else if (is_part && CX_IS("hash") && cx_num(val, &v, UINT32_MAX)) h = v, has = 1;
		}
		if (a < 0) return d ? "a tag is not understood" : "the root element is not understood";
		if (is_part) {
			if (!has || !h) SX_ERR(cur, "a Part has no valid hash");
			else if (P[cur].pcount >= 250) SX_ERR(cur, "too many Parts (250 per vehicle)");
			else if (np >= SX_PARTS) SX_ERR(cur, "too many Parts in the file (2048)");
			else parts[np++] = (uint32_t)h, ++P[cur].pcount;
		}
		if (closed) {
			if (!d) closed_root = 1;
			if (cur >= 0 && d == edepth) {
				if (k == 5 && cur > 0) cur = 0, edepth = 0, sub = 0;
				else cur = -1, edepth = -1;
			}
			i = p - 1;
			continue;
		}
		stack[depth] = ns, slen[depth] = nl, body[depth] = p, ++depth;
		i = p - 1;
	}
#undef NM
	if (!ne && !closed_root) return depth ? "the root element is not closed" : k == 4 ? "no <SpoonerPlacements>" : "no <Vehicle>";
	if (!closed_root) return "the root element is not closed";
	int cnt = ne < SX_MAX ? ne : SX_MAX, kinds[4] = {0};
	static const int cap[4] = {0, 32, 8, 32};
	*left = ne - cnt;
	for (int e = 0; e < cnt; ++e) {
		SxEnt* E = &P[e];
		SxTmp* X = &T[e];
		if (!E->model) SX_ERR(e, "no ModelHash");
		if (E->type < 1 || E->type > 3) SX_ERR(e, "no Type");
		int placed = !(k == 5 && e == 0);
		const char* many = "too many objects (32)";
		if (!placed && E->type != 2) SX_ERR(e, "the build's car is not a vehicle");
		if (E->type != 3) E->scale = 100, many = "too many vehicles (8)";
		if (E->type != 2) E->pcount = 0, E->neon = 0, many = E->type == 1 ? "too many peds (32)" : "too many objects (32)";
		if (fabsf(E->pos[3]) > 360 || fabsf(E->pos[4]) > 360 || fabsf(E->pos[5]) > 360) SX_ERR(e, "a rotation is not -360 - 360");
		if (!X->attached || !placed) X->kind = 0;
		if (k == 5 && e > 0 && !X->kind) SX_ERR(e, "not attached (a vehicle build holds attachments only)");
		if (X->kind) {
			if (fabsf(E->att[0]) > 500 || fabsf(E->att[1]) > 500 || fabsf(E->att[2]) > 500) SX_ERR(e, "an attachment offset is over 500 m");
			if (fabsf(E->att[3]) > 360 || fabsf(E->att[4]) > 360 || fabsf(E->att[5]) > 360)
				SX_ERR(e, "an attachment rotation is not -360 - 360");
			if (X->kind == 1) E->attach = 0xfe;
			else {
				E->bone = 0;
				E->attach = X->kind == 2 ? (k == 5 ? 0 : 0xfd) : 0xff;
				if (X->kind == 3) {
					for (int j = 0; j < cnt; ++j)
						if (j != e && T[j].handle && T[j].handle == X->target) E->attach = (uint8_t)j;
					if (E->attach == 0xff) SX_ERR(e, "AttachedTo: no entry has that InitialHandle");
				}
			}
			if (E->attach == e) SX_ERR(e, "attached to itself");
		} else {
			E->bone = 0, E->flags &= (uint8_t)~16, E->attach = 0xff;
			if (placed && (fabsf(E->pos[0]) > 12000 || fabsf(E->pos[1]) > 12000 || !(E->pos[2] >= -200 && E->pos[2] <= 3000)))
				SX_ERR(e, "the position is outside the map");
		}
		if (E->type >= 1 && E->type <= 3 && !X->err && kinds[E->type]++ >= cap[E->type]) SX_ERR(e, many);
	}
	for (int e = 0; e < cnt; ++e) /* chains: a left-out parent or a loop */
		for (int j = (P[e].attach < 0xfd ? P[e].attach : -1), steps = 0; j >= 0 && j < cnt; j = (P[j].attach < 0xfd ? P[j].attach : -1)) {
			if (++steps > cnt) { SX_ERR(e, "attachments make a loop"); break; }
			if (T[j].err) { SX_ERR(e, "attached to an entry that was left out"); break; }
		}
	if (k == 5 && T[0].err) return T[0].err;
	if (*left) snprintf(why_entry, 128, "more than %d entries", SX_MAX);
	int map[SX_MAX], m = 0;
	uint32_t used = 0;
	for (int e = 0; e < cnt; ++e) {
		if (T[e].err) {
			if (!(*left)++ || !strncmp(why_entry, "more", 4))
				snprintf(why_entry, 128, "entry %d (%s): %s", e + 1, P[e].hname[0] ? P[e].hname : "no HashName", T[e].err);
			map[e] = -1;
			continue;
		}
		map[e] = m;
		out->e[m] = P[e];
		memcpy(out->parts + used, parts + P[e].pstart, 4u * P[e].pcount);
		out->e[m].pstart = (uint16_t)used;
		used += P[e].pcount;
		++m;
	}
	for (int e = 0; e < m; ++e)
		if (out->e[e].attach < 0xfd) out->e[e].attach = (uint8_t)map[out->e[e].attach];
	out->count = (uint32_t)m;
	if (!m) return "no valid entry";
	r->count = (uint16_t)m;
	if (k == 5) r->model = out->e[0].model;
	return NULL;
#undef SX_NEW
#undef SX_ERR
}


static uint32_t sx_fnv(const SxRec* x)
{
	uint32_t c = x->count < SX_MAX ? x->count : SX_MAX, end = 0;
	for (uint32_t i = 0; i < c; ++i) {
		uint32_t e = (uint32_t)x->e[i].pstart + x->e[i].pcount;
		if (e <= SX_PARTS && e > end) end = e;
	}
	uint32_t h = 2166136261u;
	const uint8_t* b = (const uint8_t*)x;
	for (size_t i = 0; i < 32 + 96u * c; ++i) h = (h ^ b[i]) * 16777619u;
	for (size_t i = 0; i < 4u * end; ++i) h = (h ^ ((const uint8_t*)x->parts)[i]) * 16777619u;
	return h;
}

/* sx_fix: the menu's record before it is written. 0 or -22. */
static int sx_fix(SxRec* x, int k)
{
	if (x->count < 1 || x->count > SX_MAX || (k == 5 && x->e[0].type != 2)) return FS_EINVAL;
	for (uint32_t i = 0; i < x->count; ++i) {
		SxEnt* E = &x->e[i];
		char t[24];
		memcpy(t, E->hname, 24), t[23] = 0, sx_hname(E->hname, t);
		memset(E->pad, 0, sizeof(E->pad));
		if (E->type < 1 || E->type > 3 || !E->model) return FS_EINVAL;
		if (E->type != 2 || E->pcount > 250 || E->pstart + E->pcount > SX_PARTS) E->pcount = 0;
		for (int j = 0; j < E->pcount; ++j)
			if (!x->parts[E->pstart + j]) return FS_EINVAL;
		if ((i || k != 5) && !(E->attach != i && (E->attach >= 0xfd || E->attach < x->count))) E->attach = 0xff;
		if (!i && k == 5) E->attach = 0xff;
		if (E->bone >= 6) E->bone = 0;
		if (E->scale < 10 || E->scale > 1000) E->scale = 100;
	}
	if (x->alpha > 100) x->alpha = 100;
	return 0;
}

static void sx_ent(char** o, const SxRec* x, unsigned i, int k, const char* in)
{
	const SxEnt* E = &x->e[i];
	const char* tf[2] = {"false", "true"};
	*o += sprintf(*o, "%s<ModelHash>0x%016llX</ModelHash>\n%s<Type>%u</Type>\n", in, (unsigned long long)E->model, in, E->type);
	if (E->hname[0]) *o += sprintf(*o, "%s<HashName>%.23s</HashName>\n", in, E->hname);
	*o += sprintf(*o, "%s<InitialHandle>%u</InitialHandle>\n", in, i + 1);
	*o += sprintf(*o, "%s<FrozenPos>%s</FrozenPos>\n%s<IsVisible>%s</IsVisible>\n", in, tf[E->flags & 1], in, tf[!(E->flags & 4)]);
	*o += sprintf(*o, "%s<IsInvincible>%s</IsInvincible>\n%s<IsCollisionProof>%s</IsCollisionProof>\n", in, tf[!!(E->flags & 8)], in,
	              tf[!!(E->flags & 2)]);
	if (E->type == 3) *o += sprintf(*o, "%s<Scale>%.2f</Scale>\n", in, E->scale / 100.0);
	int root = k == 5 && !i;
	if (root)
		*o += sprintf(*o, "%s<PlayerInvisible>%s</PlayerInvisible>\n%s<PlayerAlpha>%u</PlayerAlpha>\n", in, tf[x->flags & 1], in,
		              x->alpha < 100 ? x->alpha : 100);
	if (E->type == 2) {
		*o += sprintf(*o, "%s<VehicleProperties neon=\"%u\">\n", in, E->neon);
		for (unsigned j = 0; j < E->pcount && E->pstart + j < SX_PARTS; ++j)
			*o += sprintf(*o, "%s  <Part hash=\"0x%08X\"/>\n", in, x->parts[E->pstart + j]);
		*o += sprintf(*o, "%s</VehicleProperties>\n", in);
	}
	if (root) return;
	static const char* const ax[6] = {"X", "Y", "Z", "Pitch", "Roll", "Yaw"};
	*o += sprintf(*o, "%s<PositionRotation>", in);
	for (int j = 0; j < 6; ++j) *o += sprintf(*o, "<%s>%.4f</%s>", ax[j], E->pos[j], ax[j]);
	*o += sprintf(*o, "</PositionRotation>\n");
	if (E->attach == 0xff) {
		*o += sprintf(*o, "%s<Attachment isAttached=\"false\"/>\n", in);
		return;
	}
	*o += sprintf(*o, "%s<Attachment isAttached=\"true\">\n%s  <AttachedTo>", in, in);
	if (E->attach == 0xfe) *o += sprintf(*o, "PLAYER");
	else if (E->attach == 0xfd || (k == 5 && !E->attach)) *o += sprintf(*o, "VEHICLE");
	else *o += sprintf(*o, "%d", E->attach + 1);
	*o += sprintf(*o, "</AttachedTo>\n");
	if (E->attach == 0xfe) *o += sprintf(*o, "%s  <Bone>%s</Bone>\n", in, sx_bones[E->bone < 6 ? E->bone : 0]);
	*o += sprintf(*o, "%s  <CollisionWhileAttached>%s</CollisionWhileAttached>\n%s  ", in, tf[!!(E->flags & 16)], in);
	for (int j = 0; j < 6; ++j) *o += sprintf(*o, "<%s>%.4f</%s>", ax[j], E->att[j], ax[j]);
	*o += sprintf(*o, "\n%s</Attachment>\n", in);
}

static size_t sx_text(char* doc, const CxRec* r, const SxRec* x)
{
	int k = r->kind;
	char* o = doc;
	o += sprintf(o, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
	                "<!-- Leonida Spooner %s (XML_COMMUNITY.md, \"Spooner maps and vehicles\"). Share it: copy this file into "
	                "/data/leonida/xml/%s/ -->\n<%s version=\"1\" name=\"", k == 4 ? "map" : "vehicle build", cx_k[k].dir, cx_k[k].root);
	xml_escape(&o, r->name);
	o += sprintf(o, "\" author=\"");
	xml_escape(&o, r->author);
	o += sprintf(o, "\">\n");
	unsigned c = x->count < SX_MAX ? x->count : SX_MAX;
	if (k == 4) {
		o += sprintf(o, "  <ReferenceCoords><X>%.4f</X><Y>%.4f</Y><Z>%.4f</Z></ReferenceCoords>\n", x->ref[0], x->ref[1], x->ref[2]);
		for (unsigned i = 0; i < c; ++i) {
			o += sprintf(o, "  <Placement>\n");
			sx_ent(&o, x, i, k, "    ");
			o += sprintf(o, "  </Placement>\n");
		}
	} else if (c) {
		sx_ent(&o, x, 0, k, "  ");
		o += sprintf(o, "  <SpoonerAttachments>\n");
		for (unsigned i = 1; i < c; ++i) {
			o += sprintf(o, "    <Attachment>\n");
			sx_ent(&o, x, i, k, "      ");
			o += sprintf(o, "    </Attachment>\n");
		}
		o += sprintf(o, "  </SpoonerAttachments>\n");
	}
	o += sprintf(o, "</%s>\n", cx_k[k].root);
	return (size_t)(o - doc);
}

static int cx_cmp(const void* a, const void* b)
{
	const CxRec *x = a, *y = b;
	int c = strcasecmp(x->name, y->name);
	return c ? c : strcasecmp(x->author, y->author);
}

static int cx_same(const CxRec* a, const CxRec* b)
{
	return a->kind == b->kind && a->model == b->model && a->count == b->count && a->fnv == b->fnv &&
	       !strncmp(a->name, b->name, 32) && !strncmp(a->author, b->author, 32);
}

/* Lists folder k into list (sorted), or with find set: the file holding find in path, its items (kinds 1-3, 8 bytes
 * each) or its SxRec (kinds 4-5) in found, 1. why_entry: entries a map / build left out, the first one. */
static int cx_scan(int k, CxRec* list, int cap, int* total, int* bad_files, char* first_bad, CxRec* find, void* found,
                   char* path)
{
	static char text[0x60001];
	static uint32_t items[CX_ITEMS][2];
	static SxRec sx;
	size_t limit = k >= 4 ? 0x60000 : 0x10000;
	char dir[300], ps5[64], why_entry[128];
	snprintf(ps5, sizeof(ps5), "/data/leonida/xml/%s", cx_k[k].dir);
	fs_path(dir, sizeof(dir), ps5);
	*total = *bad_files = 0;
	if (first_bad) *first_bad = 0;
	DIR* d = opendir(dir);
	if (!d) return -errno;
	int count = 0, left = 0;
	struct dirent* e;
	for (int files = 0; files < 2000 && (e = readdir(d)); ++files) {
		size_t l = strlen(e->d_name);
		if (e->d_name[0] == '.' || l < 5 || l > 200 || strcasecmp(e->d_name + l - 4, ".xml")) continue;
		char file[300];
		snprintf(file, sizeof(file), "%s/%.200s", ps5, e->d_name);
		long n = fs_load(file, text, limit + 1);
		CxRec r;
		const char* why = n < 0 ? "not readable" : (size_t)n > limit ? (k >= 4 ? "over 384 KB" : "over 64 KB") : NULL;
		if (!why) {
			text[n] = 0;
			why = k >= 4 ? sx_parse(text, (size_t)n, k, &sx, &r, &left, why_entry) : cx_parse(text, (size_t)n, k, &r, items);
		}
		if (why) {
			if (first_bad && !*bad_files) snprintf(first_bad, 300, "%s: %s", e->d_name, why);
			++*bad_files;
			continue;
		}
		if (k >= 4) r.fnv = sx_fnv(&sx);
		if (!r.name[0]) {
			char t[40];
			snprintf(t, 32, "%.*s", (int)(l - 4), e->d_name);
			tx_name(r.name, t);
		}
		++*total;
		if (find) {
			if (!cx_same(&r, find)) continue;
			*find = r;
			if (found && k >= 4) memcpy(found, &sx, sizeof(sx));
			else if (found) memcpy(found, items, 8u * r.count);
			if (path) snprintf(path, 300, "%s", file);
			if (k >= 4 && left && first_bad) snprintf(first_bad, 300, "%d entries left out, the first: %s", left, why_entry);
			closedir(d);
			return 1;
		}
		if (list && count < cap) list[count++] = r;
	}
	closedir(d);
	if (find) return 0;
	qsort(list, (size_t)count, sizeof(*list), cx_cmp);
	return count;
}

/* items: kinds 1-3 the 8-byte entries, kinds 4-5 an SxRec (after sx_fix). 0 written, 1 the same file is there. */
static int cx_new(CxRec* r, void* data, char* path)
{
	static CxRec list[CX_LIST];
	static uint32_t old[CX_ITEMS][2];
	static SxRec oldsx;
	uint32_t (*items)[2] = data;
	SxRec* sx = data;
	int k = r->kind, total, bad;
	if (k < 1 || k > 5 || r->count > cx_k[k].max || (!r->model && (k < 3 || k == 5))) return FS_EINVAL;
	if (k >= 4 && (sx->count != r->count || (k == 5 && r->model != sx->e[0].model))) return FS_EINVAL;
	for (int i = 0; k < 4 && i < r->count; ++i)
		if (!items[i][0] && !(k == 3 && items[i][1])) return FS_EINVAL;
	if (k != 1) r->base = 0;
	if (k != 2) r->neon = 0;
	if (k == 3 || k == 4) r->model = 0;
	char t[32];
	memcpy(t, r->name, 32), t[31] = 0, tx_name(r->name, t);
	memcpy(t, r->author, 32), t[31] = 0, tx_name(r->author, t);
	if (!r->author[0]) strcpy(r->author, "unknown");
	r->fnv = k >= 4 ? sx_fnv(sx) : fnv_bytes(items, 8u * r->count);
	r->zero = 0;
	if (r->name[0]) {
		CxRec f = *r;
		if (cx_scan(k, NULL, 0, &total, &bad, NULL, &f, k >= 4 ? (void*)&oldsx : (void*)old, NULL) == 1 && f.base == r->base &&
		    f.neon == r->neon && (k >= 4 || !memcmp(old, items, 8u * r->count)))
			return 1;
	} else {
		int n = cx_scan(k, list, CX_LIST, &total, &bad, NULL, NULL, NULL, NULL);
		for (int j = 1; !r->name[0]; ++j) {
			snprintf(t, sizeof(t), "%s %d", cx_k[k].label, j);
			int used = 0;
			for (int i = 0; i < n && !used; ++i) used = !strcmp(list[i].name, t);
			if (!used) strcpy(r->name, t);
		}
	}
	char a[48], b[48];
	tx_fpart(a, r->name, cx_k[k].label);
	tx_fpart(b, r->author, "unknown");
	snprintf(path, 300, "/data/leonida/xml/%s/%s_by_%s.xml", cx_k[k].dir, a, b);
	for (int j = 2; tx_exists(path); ++j) {
		if (j == 100) return -17;
		snprintf(path, 300, "/data/leonida/xml/%s/%s_by_%s (%d).xml", cx_k[k].dir, a, b, j);
	}
	static char doc[0x60000];
	if (k >= 4) return fs_save(path, doc, sx_text(doc, r, sx));
	char* o = doc;
	o += sprintf(o, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
	                "<!-- Leonida %s (XML_COMMUNITY.md). Share it: copy this file into /data/leonida/xml/%s/ -->\n"
	                "<%s version=\"1\" name=\"", cx_k[k].label, cx_k[k].dir, cx_k[k].root);
	xml_escape(&o, r->name);
	o += sprintf(o, "\" author=\"");
	xml_escape(&o, r->author);
	*o++ = '"';
	if (k != 3) o += sprintf(o, " model=\"0x%016llX\"", (unsigned long long)r->model);
	if (k == 1 && r->base) o += sprintf(o, " base=\"0x%08X\"", r->base);
	if (k == 2 && r->neon) o += sprintf(o, " neon=\"%u\"", r->neon);
	o += sprintf(o, ">\n");
	for (int i = 0; i < r->count; ++i) {
		if (k == 2) o += sprintf(o, "  <Part hash=\"0x%08X\"/>\n", items[i][0]);
		else if (k == 1) o += sprintf(o, "  <Item hash=\"0x%08X\" variant=\"0x%08X\"/>\n", items[i][0], items[i][1]);
		else o += sprintf(o, "  <Model hash=\"0x%016llX\"/>\n", (unsigned long long)items[i][1] << 32 | items[i][0]);
	}
	o += sprintf(o, "</%s>\n", cx_k[k].root);
	return fs_save(path, doc, (size_t)(o - doc));
}

/* ops 13 list, 14 read one, 15 save, 16 delete; block as above. */
static int cx_op(unsigned op, uint8_t* block, uint32_t cap, uint32_t* len, void (*log)(const char*, ...))
{
	static CxRec list[CX_LIST];
	static uint32_t items[CX_ITEMS][2];
	static SxRec sx;
	CxRec r;
	char path[300] = "", bad_first[300] = "";
	int total, bad, s = 0;
	*len = 0;
	memcpy(&r, block + 16, sizeof(r));
	int k = r.kind;
	if (k < 1 || k > 5) return FS_EINVAL;
	if (cap != (k >= 4 ? 34888u : 19752u)) return FS_EINVAL;
	r.name[31] = r.author[31] = 0;
	fs_mkdirs();
	const char* what = cx_k[k].dir;
	if (op == 14) {
		s = cx_scan(k, NULL, 0, &total, &bad, bad_first, &r, k >= 4 ? (void*)&sx : (void*)items, path);
		if (s <= 0) {
			if (!s) log("helper: %s: that file is not in the folder any more (FTP edit?): Reload folder", what);
			return s ? s : -3;
		}
		log("helper: read %s (%u entries)", path, r.count);
		memcpy(block + 16, &r, sizeof(r));
		if (k >= 4) {
			if (bad_first[0]) log("helper: %s: %s", path, bad_first);
			memcpy(block + 19752, &sx, sizeof(sx));
			*len = 34888;
			return 0;
		}
		memcpy(block + 104, items, 8u * r.count);
		*len = 104 + 8u * r.count;
		return 0;
	}
	if (op == 15) {
		if (r.count > cx_k[k].max) return FS_EINVAL;
		if (k >= 4) {
			memcpy(&sx, block + 19752, sizeof(sx));
			if (sx_fix(&sx, k)) {
				log("helper: %s: the menu's record is not valid: nothing written", what);
				return FS_EINVAL;
			}
		} else memcpy(items, block + 104, 8u * r.count);
		s = cx_new(&r, k >= 4 ? (void*)&sx : (void*)items, path);
		if (s < 0) {
			log("helper: %s op %u: error %d", what, op, s);
			return s;
		}
		log(s ? "helper: already saved as %s: nothing written" : "helper: written %s", s ? r.name : path);
		if (strcmp(r.author, "unknown")) fs_save(TX_AUTHOR, r.author, strlen(r.author));
	} else if (op == 16) {
		s = cx_scan(k, NULL, 0, &total, &bad, NULL, &r, NULL, path);
		if (s <= 0) {
			if (!s) log("helper: %s: that file is not in the folder any more (FTP edit?): Reload folder", what);
			return s ? s : -3;
		}
		char p[300];
		fs_path(p, sizeof(p), path);
		if (remove(p)) return -errno;
		log("helper: deleted %s", path);
	} else if (op != 13) return FS_EINVAL;
	int n = cx_scan(k, list, CX_LIST, &total, &bad, bad_first, NULL, NULL, NULL);
	if (n < 0) return n;
	if (bad) log("helper: %s: %d file(s) skipped, the first: %s", what, bad, bad_first);
	if (total > n) log("helper: %s: %d files, the menu lists %d", what, total, n);
	uint32_t head[4] = {0x3147414Cu, (uint32_t)n, (uint32_t)bad, (uint32_t)total};
	memcpy(block, head, 16);
	memset(block + 16, 0, 88);
	block[16 + 0x53] = (uint8_t)k;
	char a[64];
	long m = fs_load(TX_AUTHOR, a, 31);
	if (m > 0) a[m] = 0, tx_name((char*)block + 48, a);
	memcpy(block + 2152, list, sizeof(CxRec) * (size_t)n);
	*len = 2152 + 88u * (uint32_t)n;
	return 0;
}
