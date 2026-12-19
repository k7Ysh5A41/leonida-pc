#pragma once
/* Keyboard names for the menu's glyph tokens, after pc_pad_read's key map. Rewrites [p, end) in place. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Keep physical pad chords separate from keyboard navigation. The menu
 * checks both the saved combo and the one being edited. */
static uint32_t menu_buttons(uint32_t pad, uint32_t navigation, int open, int toggle,
                             uint32_t combo, uint32_t saved)
{
	if (toggle) return pad | combo;
	if (!open) return pad;
	uint32_t all = pad | navigation;
	if ((all & combo) == combo || (all & saved) == saved) return pad;
	return all;
}

static char* open_key(char* dst, char* end)
{
	if (end - dst >= 3) {
		memcpy(dst, "F4", 3);
		return dst + 2;
	}
	if (dst < end) *dst = 0;
	return dst;
}

/* The game resolves glyphs when the toast is drawn, possibly many frames
 * after it was queued. Use literal pad labels for the configurable chord. */
static const char* pad_combo_name(unsigned index, int second, int ps)
{
	static const char* const first[] = {"D-pad Right", "D-pad Left", "D-pad Up", "D-pad Down", "LB", "LT", "LS"};
	static const char* const first_ps[] = {"D-pad Right", "D-pad Left", "D-pad Up", "D-pad Down", "L1", "L2", "L3"};
	static const char* const other[] = {"RS", "RB", "RT", "X", "Y"};
	static const char* const other_ps[] = {"R3", "R1", "R2", "Square", "Triangle"};
	if (second) return (ps ? other_ps : other)[index < 5 ? index : 0];
	return (ps ? first_ps : first)[index < 7 ? index : 0];
}

static char* key_names(char* p, char* end)
{
	/* A controller-only hotkey must not become a LarpCity keyboard chord. */
	static const char* const names[][2] = {
		{"LB", "PgUp"}, {"RB", "PgDn"}, {"LT", "Home"}, {"RT", "End"}, {"LS", "F2"}, {"RLEFT", "Ins"}, {"RUP", "Del"},
	};
	static const char* const pad_names[][2] = {
		{"RS", "R3"}, {"LS", "L3"}, {"LB", "LB"}, {"RB", "RB"}, {"LT", "LT"}, {"RT", "RT"},
		{"RLEFT", "X"}, {"RUP", "Y"}, {"RDOWN", "A"}, {"RRIGHT", "B"},
		{"PAD_RIGHT", "D-pad Right"}, {"PAD_LEFT", "D-pad Left"}, {"PAD_UP", "D-pad Up"}, {"PAD_DOWN", "D-pad Down"},
	};
	static const char rs[] = "~INPUT_SCRIPT_RS~";
	int pad = 0;
	for (char* i = p; end - i >= (ptrdiff_t)sizeof(rs) - 1; ++i)
		if (!memcmp(i, rs, sizeof(rs) - 1)) { pad = 1; break; }
	const char* const (*labels)[2] = pad ? pad_names : names;
	size_t count = pad ? sizeof(pad_names) / sizeof(*pad_names) : sizeof(names) / sizeof(*names);
	static const char tok[] = "~INPUT_SCRIPT_";
	char* o = p;
	for (char* i = p; i < end;) {
		if ((size_t)(end - i) > sizeof(tok) && !memcmp(i, tok, sizeof(tok) - 1)) {
			char* n = i + sizeof(tok) - 1;
			char* close = memchr(n, '~', (size_t)(end - n));
			size_t k = 0;
			while (close && k < count &&
			       (strlen(labels[k][0]) != (size_t)(close - n) || memcmp(n, labels[k][0], (size_t)(close - n))))
				++k;
			if (close && k < count) {
				size_t l = strlen(labels[k][1]);
				memmove(o, labels[k][1], l), o += l, i = close + 1;
				continue;
			}
		}
		*o++ = *i++;
	}
	*o = 0;
	return o;
}
