#include "../src/text_entry.h"
#undef NDEBUG
#include <assert.h>

static int type(TextEntry* e, const char* keys)
{
	int r = 0;
	for (; *keys && !r; ++keys) r = entry_char(e, (unsigned char)*keys);
	return r;
}

int main(void)
{
	TextEntry e;
	char out[ENTRY_LIMIT + 1];
	const uint16_t title[] = {'M', 'o', 'd', 'e', 'l', 0}, initial[] = {'a', 'd', 0};
	entry_start(&e, title, initial, 8);
	assert(e.len == 2 && e.title[4] == 'l');
	assert(type(&e, "derX\b\r") == 1);
	entry_utf8(e.text, out, sizeof(out), 0);
	assert(!strcmp(out, "adder"));
	assert(type(&e, "123456\x1b") == 2 && e.len == 8); /* limit 8 */

	entry_start(&e, NULL, NULL, 0);
	assert(e.limit == ENTRY_LIMIT && e.len == 0 && !e.title[0]);
	assert(type(&e, "\b\x01\x7f") == 0 && e.len == 0);
	const unsigned lodz[] = {0x141, 0xf3, 'd', 0x17a, 0xd83d, 0xde00, '<', '&'};
	for (unsigned i = 0; i < 8; ++i) entry_char(&e, lodz[i]);
	entry_utf8(e.text, out, sizeof(out), 1);
	assert(!strcmp(out, "\xc5\x81\xc3\xb3" "d\xc5\xba\xf0\x9f\x98\x80&lt;&amp;"));
	assert(entry_utf8(e.text, out, 6, 0) == 5 && !strcmp(out, "\xc5\x81\xc3\xb3" "d")); /* no cut characters */
	entry_char(&e, ENTRY_BACK), entry_char(&e, ENTRY_BACK), entry_char(&e, ENTRY_BACK);
	assert(e.len == 4 && e.text[3] == 0x17a); /* the emoji goes in one press */
	return 0;
}
