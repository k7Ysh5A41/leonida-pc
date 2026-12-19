#pragma once
#include <stdint.h>
#include <string.h>

/* The menu's text entry, typed into an overlay drawn in the game. ENTRY_STATUS: 0 while typing, 1 accepted,
 * 2 cancelled, 3 failed. The accepted text goes to ENTRY_OUTPUT as UTF-8. */
enum { ENTRY_STATUS = 0xb00, ENTRY_OUTPUT = 0xb20, ENTRY_LIMIT = 159 };
enum { ENTRY_BACK = 8, ENTRY_ENTER = 13, ENTRY_ESC = 27 };

typedef struct {
	uint16_t title[64], text[ENTRY_LIMIT + 1];
	unsigned len, limit;
} TextEntry;

static unsigned entry_copy(uint16_t* dst, const uint16_t* src, unsigned max)
{
	unsigned n = 0;
	while (src && src[n] && n < max) dst[n] = src[n], ++n;
	dst[n] = 0;
	return n;
}

static void entry_start(TextEntry* e, const uint16_t* title, const uint16_t* initial, unsigned limit)
{
	e->limit = limit && limit < ENTRY_LIMIT ? limit : ENTRY_LIMIT;
	entry_copy(e->title, title, 63);
	e->len = entry_copy(e->text, initial, e->limit);
}

/* One typed character. Returns 1 to accept, 2 to cancel, 0 while typing. */
static int entry_char(TextEntry* e, unsigned c)
{
	if (c == ENTRY_ENTER) return 1;
	if (c == ENTRY_ESC) return 2;
	if (c == ENTRY_BACK) {
		if (e->len) e->len -= e->len > 1 && (e->text[e->len - 1] & 0xfc00) == 0xdc00 ? 2 : 1;
		e->text[e->len] = 0;
	} else if (c >= 0x20 && c != 0x7f && c <= 0xffff && e->len < e->limit) {
		e->text[e->len++] = (uint16_t)c;
		e->text[e->len] = 0;
	}
	return 0;
}

/* UTF-16 to UTF-8, cut at a whole character to fit size bytes with the terminator. html escapes <, > and &. */
static unsigned entry_utf8(const uint16_t* s, char* out, unsigned size, int html)
{
	unsigned n = 0;
	for (; *s; ++s) {
		uint32_t c = *s;
		if ((c & 0xfc00) == 0xd800 && (s[1] & 0xfc00) == 0xdc00) c = 0x10000 + ((c - 0xd800) << 10) + (*++s - 0xdc00);
		else if ((c & 0xf800) == 0xd800) c = 0xfffd;
		char b[8];
		const char* esc = html ? (c == '<' ? "&lt;" : c == '>' ? "&gt;" : c == '&' ? "&amp;" : NULL) : NULL;
		unsigned k = 0;
		if (esc) k = (unsigned)strlen(esc), memcpy(b, esc, k);
		else if (c < 0x80) b[k++] = (char)c;
		else if (c < 0x800) b[k++] = (char)(0xc0 | c >> 6), b[k++] = (char)(0x80 | (c & 0x3f));
		else if (c < 0x10000)
			b[k++] = (char)(0xe0 | c >> 12), b[k++] = (char)(0x80 | (c >> 6 & 0x3f)), b[k++] = (char)(0x80 | (c & 0x3f));
		else
			b[k++] = (char)(0xf0 | c >> 18), b[k++] = (char)(0x80 | (c >> 12 & 0x3f)),
			b[k++] = (char)(0x80 | (c >> 6 & 0x3f)), b[k++] = (char)(0x80 | (c & 0x3f));
		if (n + k >= size) break;
		memcpy(out + n, b, k), n += k;
	}
	if (size) out[n] = 0;
	return n;
}
