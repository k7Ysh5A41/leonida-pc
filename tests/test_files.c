/* config.json and language.json services against a temporary data root. */
#include <assert.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdarg.h>
#include "../src/files.h"

static uint32_t u32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }

static int32_t cf_value(const uint8_t* out, const char* key)
{
	uint32_t h = fnv1a(key, strlen(key));
	for (uint32_t i = 0; i < u32(out); ++i)
		if (u32(out + 8 + 8 * i) == h) return (int32_t)u32(out + 12 + 8 * i);
	return -999;
}


static void quiet(const char* fmt, ...) { (void)fmt; }

static void teleports(void)
{
	static uint8_t block[16096];
	uint32_t len;
	const char* old = "<Teleports><!-- <Location name=\"no\" x=\"1\" y=\"1\" z=\"1\"/> -->\n"
	                  "  <Location name=\"Pier &amp; Co\" author=\"me\" x=\"10.5\" y=\"-20\" z=\"5\" heading=\"90\"/>\n"
	                  "  <Location x=\"1\" y=\"2\"/>\n"
	                  "  <Location x=\"20000\" y=\"2\" z=\"3\"/>\n</Teleports>\n";
	assert(fs_save(TX_OLD, old, strlen(old)) == 0);
	assert(tx_op(10, block, sizeof(block), &len, quiet) == 0);
	assert(!fs_exists(TX_OLD) && fs_exists(TX_OLD ".migrated"));
	uint32_t* h = (uint32_t*)block;
	assert(h[0] == 0x3147414Cu && h[1] == 1 && h[2] == 0 && h[3] == 1 && len == 96 + 80);
	Location l;
	memcpy(&l, block + 96, sizeof(l));
	assert(!strcmp(l.name, "Pier & Co") && !strcmp(l.author, "me") && l.x == 10.5f && l.y == -20.0f);
	assert(fabsf(l.heading - 1.5707963f) < 1e-4f && fs_exists(TX_DIR "/Pier _ Co_by_me.xml"));

	Location add = {100, 200, 30, 3.14159265f / 2, "", "Ana"};
	memcpy(block + 16, &add, sizeof(add));
	assert(tx_op(11, block, sizeof(block), &len, quiet) == 0 && h[1] == 2);
	memcpy(&l, block + 96, sizeof(l));
	assert(!strcmp(l.name, "Location 1") && fabsf(l.heading - 1.5707963f) < 1e-3f);
	assert(fs_exists(TX_DIR "/Location 1_by_Ana.xml") && fs_exists(TX_AUTHOR) && !strcmp((char*)block + 64, "Ana"));

	Location far = {50000, 0, 0, 0, "x", "y"};
	memcpy(block + 16, &far, sizeof(far));
	assert(tx_op(11, block, sizeof(block), &len, quiet) == -33);

	const char* broken = "<Location x=\"1\" y=\"oops\" z=\"1\"/>";
	assert(fs_save(TX_DIR "/broken.xml", broken, strlen(broken)) == 0);
	assert(tx_op(10, block, sizeof(block), &len, quiet) == 0 && h[1] == 2 && h[2] == 1);

	memcpy(&l, block + 96 + 80, sizeof(l));
	assert(!strcmp(l.name, "Pier & Co"));
	memcpy(block + 16, &l, sizeof(l));
	assert(tx_op(12, block, sizeof(block), &len, quiet) == 0 && h[1] == 1 && !fs_exists(TX_DIR "/Pier _ Co_by_me.xml"));
	assert(tx_op(12, block, sizeof(block), &len, quiet) == -3);
}

static void xml_records(void)
{
	static uint8_t block[19752];
	uint32_t len, *h = (uint32_t*)block;
	CxRec r;
	const char* car = "<?xml version=\"1.0\"?>\n<!-- <Vehicle model=\"1\"> -->\n"
	                  "<Vehicle version=\"1\" name=\"Komodo &amp; GT\" author='Ana' model=\"0x1122334455667788\" neon=\"2\">\n"
	                  "  <Part hash=\"0x12345678\"/>\n  <Part hash=\"99\" />\n</Vehicle>\n";
	assert(fs_save("/data/leonida/xml/garage/a.xml", car, strlen(car)) == 0);
	assert(fs_save("/data/leonida/xml/garage/bad.xml", "<Vehicle model=\"1\"><Part hash=\"0\"/></Vehicle>", 45) == 0);
	assert(fs_save("/data/leonida/xml/garage/open.xml", "<Vehicle model=\"1\">", 19) == 0);
	memset(block, 0, sizeof(block));
	h[0] = 0x3147414Cu;
	block[16 + 0x53] = 2;
	assert(cx_op(13, block, sizeof(block), &len, quiet) == 0);
	assert(h[1] == 1 && h[2] == 2 && h[3] == 1 && len == 2152 + 88);
	memcpy(&r, block + 2152, 88);
	assert(!strcmp(r.name, "Komodo & GT") && !strcmp(r.author, "Ana") && r.model == 0x1122334455667788ull);
	assert(r.neon == 2 && r.count == 2 && r.kind == 2);

	memcpy(block + 16, &r, 88); /* read it back */
	assert(cx_op(14, block, sizeof(block), &len, quiet) == 0 && len == 104 + 16);
	uint32_t it[2][2];
	memcpy(it, block + 104, 16);
	assert(it[0][0] == 0x12345678 && it[1][0] == 99);

	CxRec n = {"", "Bo", 0xAABBCCDDEEFF0011ull, 0x55, 0, 1, 0, 1, 0}; /* an outfit, no name */
	uint32_t items[1][2] = {{0xF00D, 7}};
	memset(block, 0, sizeof(block));
	h[0] = 0x3147414Cu;
	memcpy(block + 16, &n, 88);
	memcpy(block + 104, items, 8);
	assert(cx_op(15, block, sizeof(block), &len, quiet) == 0 && h[1] == 1);
	memcpy(&r, block + 2152, 88);
	assert(!strcmp(r.name, "Outfit 1") && !strcmp(r.author, "Bo") && r.base == 0x55 && r.count == 1);
	assert(fs_exists("/data/leonida/xml/outfits/Outfit 1_by_Bo.xml"));
	memcpy(block + 16, &r, 88); /* the same again: nothing written */
	memcpy(block + 104, items, 8);
	assert(cx_op(15, block, sizeof(block), &len, quiet) == 0 && h[1] == 1);
	memcpy(block + 16, &r, 88);
	assert(cx_op(16, block, sizeof(block), &len, quiet) == 0 && h[1] == 0);
	assert(!fs_exists("/data/leonida/xml/outfits/Outfit 1_by_Bo.xml"));

	CxRec f = {"Gang", "Bo", 0, 0, 0, 1, 0, 3, 0}; /* favorites: 64-bit models */
	uint32_t m[1][2] = {{0xD6180FB1u, 0x3907B800u}};
	memset(block, 0, sizeof(block));
	h[0] = 0x3147414Cu;
	memcpy(block + 16, &f, 88);
	memcpy(block + 104, m, 8);
	assert(cx_op(15, block, sizeof(block), &len, quiet) == 0 && h[1] == 1);
	char t[512];
	long k = fs_load("/data/leonida/xml/favorites/Gang_by_Bo.xml", t, sizeof(t) - 1);
	assert(k > 0 && (t[k] = 0, strstr(t, "<Model hash=\"0x3907B800D6180FB1\"/>")));
}

static void spooner(void)
{
	static uint8_t block[34888];
	static SxRec x;
	uint32_t len, *h = (uint32_t*)block;
	CxRec r;
	const char* map =
	    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<SpoonerPlacements version=\"1\" name=\"Ramp park\" author=\"AlexZero\">\n"
	    "  <ReferenceCoords><X>-1155.7462</X><Y>-127.0007</Y><Z>2.0410</Z></ReferenceCoords>\n"
	    "  <Placement><ModelHash>0x54FB846B4B7D7821</ModelHash><Type>3</Type><HashName>Bike ramp</HashName>\n"
	    "    <InitialHandle>2</InitialHandle><FrozenPos>true</FrozenPos><IsVisible>false</IsVisible><Scale>1.50</Scale>\n"
	    "    <PositionRotation><X>-1150.2</X><Y>-130.0</Y><Z>1.1</Z><Pitch>0</Pitch><Roll>0</Roll><Yaw>90</Yaw></PositionRotation>\n"
	    "    <Attachment isAttached=\"false\"/></Placement>\n"
	    "  <Placement><ModelHash>0x81BDC927EE9C8D03</ModelHash><Type>2</Type><InitialHandle>1</InitialHandle>\n"
	    "    <VehicleProperties neon=\"3\"><Part hash=\"0x12345678\"/><Part hash=\"7\"/></VehicleProperties>\n"
	    "    <PositionRotation><X>1</X><Y>2</Y><Z>3</Z></PositionRotation><Attachment isAttached=\"false\"/></Placement>\n"
	    "  <Placement><ModelHash>5</ModelHash><Type>3</Type><Dynamic>x</Dynamic>\n"
	    "    <Attachment isAttached=\"true\"><AttachedTo>1</AttachedTo><CollisionWhileAttached>true</CollisionWhileAttached>\n"
	    "      <X>-0.6</X><Y>1.2</Y><Z>1.2</Z><Pitch>20</Pitch><Roll>0</Roll><Yaw>45</Yaw></Attachment></Placement>\n"
	    "  <Placement><ModelHash>6</ModelHash><Type>3</Type><PositionRotation><X>99999</X></PositionRotation></Placement>\n"
	    "  <Placement><ModelHash>7</ModelHash><Type>3</Type><Attachment isAttached=\"true\"><AttachedTo>4</AttachedTo></Attachment></Placement>\n"
	    "</SpoonerPlacements>\n";
	assert(fs_save("/data/leonida/xml/spooner/maps/park.xml", map, strlen(map)) == 0);
	assert(fs_save("/data/leonida/xml/spooner/maps/cdata.xml", "<SpoonerPlacements><![CDATA[x]]></SpoonerPlacements>", 51) == 0);
	memset(block, 0, sizeof(block));
	h[0] = 0x3147414Cu;
	block[16 + 0x53] = 4;
	assert(cx_op(13, block, sizeof(block), &len, quiet) == 0);
	assert(h[1] == 1 && h[2] == 1 && len == 2152 + 88);
	memcpy(&r, block + 2152, 88);
	assert(!strcmp(r.name, "Ramp park") && r.count == 3 && r.kind == 4 && r.model == 0);
	memcpy(block + 16, &r, 88);
	assert(cx_op(14, block, sizeof(block), &len, quiet) == 0 && len == 34888);
	memcpy(&x, block + 19752, sizeof(x));
	assert(x.count == 3 && fabsf(x.ref[0] + 1155.7462f) < 1e-3f);
	SxEnt* e = x.e;
	assert(e[0].model == 0x54FB846B4B7D7821ull && e[0].type == 3 && e[0].scale == 150 && e[0].flags == (1 | 4));
	assert(!strcmp(e[0].hname, "Bike_ramp") && e[0].attach == 0xff && e[0].pos[5] == 90.0f);
	assert(e[1].type == 2 && e[1].neon == 3 && e[1].pcount == 2 && x.parts[e[1].pstart + 1] == 7 && e[1].scale == 100);
	assert(e[2].attach == 1 && (e[2].flags & 16) && e[2].att[3] == 20.0f);

	/* save it back under a new name: written, listed, the same entries */
	strcpy(r.name, "Copy");
	memcpy(block + 16, &r, 88);
	assert(cx_op(15, block, sizeof(block), &len, quiet) == 0 && h[1] == 2);
	CxRec c;
	memcpy(&c, block + 2152, 88);
	assert(!strcmp(c.name, "Copy") && c.count == 3);
	memcpy(block + 16, &c, 88);
	memset(block + 19752, 0, sizeof(x));
	assert(cx_op(14, block, sizeof(block), &len, quiet) == 0);
	SxRec y;
	memcpy(&y, block + 19752, sizeof(y));
	assert(y.count == 3 && y.e[2].attach == 1 && y.e[0].scale == 150 && y.parts[y.e[1].pstart] == 0x12345678);

	const char* build = "<Vehicle name=\"Ramp truck\" author=\"A\"><ModelHash>0x81BDC927EE9C8D03</ModelHash><Type>2</Type>"
	                    "<PlayerInvisible>true</PlayerInvisible><PlayerAlpha>40</PlayerAlpha>"
	                    "<VehicleProperties neon=\"0\"><Part hash=\"0x1\"/></VehicleProperties><SpoonerAttachments>"
	                    "<Attachment><ModelHash>9</ModelHash><Type>3</Type><Attachment isAttached=\"true\"><AttachedTo>VEHICLE</AttachedTo>"
	                    "<Y>-1.5</Y></Attachment></Attachment>"
	                    "<Attachment><ModelHash>10</ModelHash><Type>3</Type></Attachment>"
	                    "</SpoonerAttachments></Vehicle>";
	assert(fs_save("/data/leonida/xml/spooner/vehicles/t.xml", build, strlen(build)) == 0);
	memset(block, 0, sizeof(block));
	h[0] = 0x3147414Cu;
	block[16 + 0x53] = 5;
	assert(cx_op(13, block, sizeof(block), &len, quiet) == 0 && h[1] == 1);
	memcpy(&r, block + 2152, 88);
	assert(r.count == 2 && r.model == 0x81BDC927EE9C8D03ull);
	memcpy(block + 16, &r, 88);
	assert(cx_op(14, block, sizeof(block), &len, quiet) == 0);
	memcpy(&x, block + 19752, sizeof(x));
	assert(x.flags == 1 && x.alpha == 40 && x.e[0].pcount == 1 && x.e[1].attach == 0 && x.e[1].att[1] == -1.5f);
	memcpy(block + 16, &r, 88);
	assert(cx_op(16, block, sizeof(block), &len, quiet) == 0 && h[1] == 0);
}

int main(void)
{
	char tmpl[] = "/var/tmp/leonida-files.XXXXXX";
	assert(mkdtemp(tmpl));
	snprintf(fs_root, sizeof(fs_root), "%s", tmpl);
	fs_mkdirs();

	static uint8_t out[0x20000];
	uint32_t len = 0;
	int line, col;
	unsigned dropped;
	assert(cf_read(out, sizeof(out), &len, &line, &col) == 0 && len == 8 && u32(out) == 0);
	assert(cf_merge("loadOnStart=true\nspeed=12\nname=\"x\"\n", 35) == 0);
	assert(cf_merge("speed=-3\nfast=false", 19) == 0);
	assert(cf_read(out, sizeof(out), &len, &line, &col) == 0);
	assert(u32(out) == 3 && len == 8 + 8 * 3);
	assert(cf_value(out, "loadOnStart") == 1 && cf_value(out, "speed") == -3 && cf_value(out, "fast") == 0);
	for (uint32_t i = 1; i < u32(out); ++i) assert(u32(out + 8 * i) < u32(out + 8 + 8 * i));
	assert(fnv1a("loadOnStart", 11) == 0xf0a5eb38u);
	assert(fs_exists(CF_FILE) && !fs_exists("/data/leonida/none"));

	assert(fs_save(CF_FILE, "{\"a\": 1,", 8) == 0);
	assert(cf_read(out, sizeof(out), &len, &line, &col) == FS_EBADJSON && line == 1);

	assert(lg_build(out, sizeof(out), &len, &line, &col, &dropped) == FS_ENOENT);
	const char* lang = "\xef\xbb\xbf{\"Back\": \"Wr\\u00f3\\u0107 <x>\", \"_note\": \"skip\", \"Leonida Menu\": \"Menu\","
	                   " \"Empty\": \"\", \"Back\": \"dup\"}";
	assert(fs_save(LG_FILE, lang, strlen(lang)) == 0);
	assert(lg_build(out, sizeof(out), &len, &line, &col, &dropped) == 0);
	assert(u32(out) == 1 && u32(out + 4) == len && dropped == 1);
	assert(u32(out + 8) == fnv1a("Back", 4) && !strcmp((char*)out + u32(out + 12), "Wr\xc3\xb3\xc4\x87 (x)"));

	teleports();
	xml_records();
	spooner();

	char cmd[300];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", tmpl);
	assert(system(cmd) == 0);
	puts("files ok");
	return 0;
}
