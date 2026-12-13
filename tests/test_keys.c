#include <assert.h>
#include <stdio.h>
#include "../src/keys.h"

static void check(const char* in, const char* want)
{
	char b[200];
	snprintf(b, sizeof(b), "%s", in);
	char* e = key_names(b, b + strlen(b));
	assert(!strcmp(b, want) && e == b + strlen(want));
}

int main(void)
{
	assert(!strcmp(pad_combo_name(0, 1, 1), "R3"));
	assert(!strcmp(pad_combo_name(4, 1, 0), "Y"));
	assert(!strcmp(pad_combo_name(99, 0, 1), "D-pad Right"));
	char hint[4] = "abc";
	assert(open_key(hint, hint + 3) == hint + 2 && !strcmp(hint, "F4"));
	assert(open_key(hint, hint + 2) == hint && !hint[0]);
	assert(menu_buttons(0, 0x4020, 0, 0, 0x24, 0x24) == 0);
	assert(menu_buttons(0, 0x4000, 1, 0, 0x24, 0x24) == 0x4000);
	assert(menu_buttons(0, 0, 0, 1, 0x24, 0x24) == 0x24);
	assert(menu_buttons(0, 0, 1, 1, 0x810, 0x24) == 0x810);
	assert(menu_buttons(0, 0x810, 1, 0, 0x810, 0x24) == 0);
	assert(menu_buttons(4, 0x20, 1, 0, 0x810, 0x24) == 4);
	assert(menu_buttons(0x24, 0, 0, 0, 0x24, 0x24) == 0x24);
	check("Hold ~INPUT_SCRIPT_RS~ + ~INPUT_SCRIPT_RUP~", "Hold R3 + Y");
	check("~INPUT_SCRIPT_LB~/~INPUT_SCRIPT_RB~ ~INPUT_FRONTEND_ACCEPT~ ~INPUT_SCRIPT_", "PgUp/PgDn ~INPUT_FRONTEND_ACCEPT~ ~INPUT_SCRIPT_");
	check("~INPUT_SCRIPT_XYZ~ plain", "~INPUT_SCRIPT_XYZ~ plain");
	puts("keys ok");
	return 0;
}
