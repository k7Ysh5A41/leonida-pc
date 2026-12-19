#pragma once
/* DualShock 4 and DualSense input reports -> the menu's ScePadData buttons. LarpCity reads these pads over HID,
 * where XInput does not see them, so the menu reads the same HID reports. */
#include <stddef.h>
#include <stdint.h>

enum { PS_DS4 = 4, PS_DS5 = 5 };

/* buttons in ScePadData bits, sticks and triggers 0..255 (sticks centred at 128) */
typedef struct {
	uint16_t buttons;
	uint8_t lx, ly, rx, ry, l2, r2;
} PsState;

static int ps_parse(int kind, const uint8_t* r, size_t n, PsState* out)
{
	size_t base;
	int ds5_layout;
	if (!n) return 0;
	if (kind == PS_DS4 && r[0] == 0x01 && n >= 10) base = 1, ds5_layout = 0;
	else if (kind == PS_DS4 && r[0] == 0x11 && n >= 12) base = 3, ds5_layout = 0;
	else if (kind == PS_DS5 && r[0] == 0x01 && n >= 64) base = 1, ds5_layout = 1;
	else if (kind == PS_DS5 && r[0] == 0x01 && n >= 10) base = 1, ds5_layout = 0; /* Bluetooth simple report */
	else if (kind == PS_DS5 && r[0] == 0x31 && n >= 12) base = 2, ds5_layout = 1;
	else return 0;
	const uint8_t* p = r + base;
	uint8_t b0, b1, l2, r2;
	if (ds5_layout) l2 = p[4], r2 = p[5], b0 = p[7], b1 = p[8];
	else b0 = p[4], b1 = p[5], l2 = p[7], r2 = p[8];
	static const uint16_t hat[8] = {0x10, 0x30, 0x20, 0x60, 0x40, 0xc0, 0x80, 0x90};
	uint16_t b = (b0 & 15) < 8 ? hat[b0 & 15] : 0;
	if (b0 & 0x10) b |= 0x8000; /* Square */
	if (b0 & 0x20) b |= 0x4000; /* Cross */
	if (b0 & 0x40) b |= 0x2000; /* Circle */
	if (b0 & 0x80) b |= 0x1000; /* Triangle */
	if (b1 & 0x01) b |= 0x0400; /* L1 */
	if (b1 & 0x02) b |= 0x0800; /* R1 */
	if (b1 & 0x04) b |= 0x0100; /* L2 */
	if (b1 & 0x08) b |= 0x0200; /* R2 */
	if (b1 & 0x20) b |= 0x0008; /* Options */
	if (b1 & 0x40) b |= 0x0002; /* L3 */
	if (b1 & 0x80) b |= 0x0004; /* R3 */
	*out = (PsState){b, p[0], p[1], p[2], p[3], l2, r2};
	return 1;
}

static int ps_kind(uint16_t vendor, uint16_t product)
{
	if (vendor != 0x054c) return 0;
	if (product == 0x05c4 || product == 0x09cc || product == 0x0ba0) return PS_DS4;
	if (product == 0x0ce6 || product == 0x0df2) return PS_DS5;
	return 0;
}
