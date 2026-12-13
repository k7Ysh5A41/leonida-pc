#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/pspad.h"

int main(void)
{
	PsState s;
	uint8_t ds4[64] = {0x01, 128, 128, 200, 20, 0x22, 0x80, 0, 0, 255};
	assert(ps_parse(PS_DS4, ds4, 64, &s) && s.buttons == (0x20 | 0x4000 | 0x0004) && s.rx == 200 && s.r2 == 255);
	uint8_t bt[78] = {0x11, 0xc0, 0x00, 128, 128, 128, 128, 0x08, 0x01, 0, 7, 0};
	assert(ps_parse(PS_DS4, bt, 78, &s) && s.buttons == 0x0400 && s.l2 == 7);
	uint8_t ds5[64] = {0x01, 1, 2, 3, 4, 50, 60, 9, 0x10 | 6, 0x20};
	assert(ps_parse(PS_DS5, ds5, 64, &s) && s.buttons == (0x80 | 0x8000 | 0x0008) && s.l2 == 50 && s.ly == 2);
	uint8_t ds5bt[78] = {0x31, 0x10, 128, 128, 128, 128, 0, 0, 0, 0x88, 0x40};
	assert(ps_parse(PS_DS5, ds5bt, 78, &s) && s.buttons == (0x1000 | 0x0002));
	assert(!ps_parse(PS_DS4, ds5bt, 78, &s) && ps_kind(0x054c, 0x09cc) == PS_DS4 && !ps_kind(0x045e, 0x02ea));
	puts("pspad ok");
	return 0;
}
