#pragma once
#include <stdint.h>
#include <string.h>

typedef struct { _Alignas(16) uint8_t bytes[200]; } HudMessage;

static int convert_hud(HudMessage* msg, const uint8_t* src, unsigned type)
{
	uint8_t* dst = msg->bytes;
	memset(msg, 0, sizeof(*msg));
	if (!src) return 0;
	/* Both constructors replace the vtables. The menu has no child object. */
	memcpy(dst + 8, src + 8, 8);
	memcpy(dst + 32, src + 32, 4);
	dst[40] = src[36];
	memcpy(dst + 48, src + 40, 36);
	switch (type) {
	case 12:
		memcpy(dst + 88, src + 80, 46);
		memcpy(dst + 136, src + 128, 60);
		break;
	case 1:
		memcpy(dst + 88, src + 80, 24);
		break;
	case 3:
	case 4:
		memcpy(dst + 88, src + 76, 4);
		memcpy(dst + 96, src + 80, type == 3 ? 25 : 8);
		break;
	default:
		return 0;
	}
	return 1;
}
