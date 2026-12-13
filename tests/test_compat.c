#include "../src/compat.h"
#include "../src/pools.h"
#include "../src/vehicle.h"
#include <assert.h>
#include "../src/hud.h"
#include "../src/inventory.h"

static void check_aligned(NativeContext* ctx)
{
	uint8_t* out = (uint8_t*)ctx->args[1];
	assert(((uintptr_t)(out + 24) & 15) == 0);
	out[8] = 9;
	out[109] = 21;
	*ctx->result = ctx->args[2];
}

static void test_wanted(void)
{
	_Alignas(16) uint8_t buf[144] = {0};
	uintptr_t args[3] = {0, (uintptr_t)buf, 0};
	uint64_t result = 0;
	NativeContext ctx = {args, &result, 3};
	wanted_query(&ctx, check_aligned);
	assert(!result && !buf[8] && !buf[109] && args[1]==(uintptr_t)buf);
	for (int offset=0; offset<=8; offset+=8) {
		memset(buf, 0x55, sizeof(buf));
		args[1] = (uintptr_t)(buf + offset);
		args[2] = 1;
		wanted_query(&ctx, check_aligned);
		assert(result && args[1]==(uintptr_t)(buf + offset));
		for (int i=0; i<144; i++)
			assert(buf[i] == (i-offset==8 ? 9 : i-offset==109 ? 21 : 0x55));
	}
}

static void test_files(void)
{
	uint8_t dst[32], src[] = {7,8,9,10};
	uint8_t* files[] = {NULL, NULL, src, NULL};
	size_t sizes[] = {0,0,sizeof(src),0};
	uintptr_t base = (uintptr_t)dst;
	RangeRequest req = {.magic=0x314e4148, .op=3, .source=0x20000001, .dest=base+3, .length=3};
	memset(dst, 0x55, sizeof(dst));
	assert(!read_range(&req, files, sizes, base, base+32));
	assert(req.actual == 3 && dst[2] == 0x55 && dst[3] == 8 && dst[5] == 10 && dst[6] == 0x55);
	req.length=10;
	assert(!read_range(&req, files, sizes, base, base+32) && req.actual == 3);
	req.dest=UINTPTR_MAX-1;
	assert(read_range(&req, files, sizes, base, base+32) == -22 && !req.actual);
	req.dest=base;
	req.source=0x20000005;
	assert(read_range(&req, files, sizes, base, base+32) == -22);
	req.source=0xf0000000;
	assert(read_range(&req, files, sizes, base, base+32) == -22);
}

static void test_clip_names(void)
{
	uint8_t lan[81] = "LAN1";
	lan[16]=1; lan[20]=64; lan[24]=72; lan[28]=sizeof(lan);
	lan[64]=27;
	memcpy(lan+72, "testclip", 9);
	uint8_t buf[2304] = {8};
	buf[252]=27;
	uint8_t* files[4]={lan};
	size_t sizes[4]={sizeof(lan)};
	uintptr_t base=(uintptr_t)buf;
	RangeRequest req={.magic=0x314e4148, .op=4, .length=sizeof(buf), .dest=base};
	assert(!read_range(&req, files, sizes, base, base+sizeof(buf)));
	assert(req.actual==2304 && buf[0]==8 && buf[256]==0 && !strcmp((char*)buf+2272,"testclip"));
	lan[68]=9;
	assert(read_range(&req, files, sizes, base, base+sizeof(buf))==-22 && !req.actual);
	lan[68]=0;
	lan[80]='x';
	assert(read_range(&req, files, sizes, base, base+sizeof(buf))==-22);
	req.length=2303;
	assert(read_range(&req, files, sizes, base, base+sizeof(buf))==-22);
}

static void test_hud(void)
{
	uint8_t src[192];
	for (unsigned i = 0; i < sizeof(src); ++i) src[i] = i + 1;
	HudMessage message;
	uint8_t* d = message.bytes;
	assert(!convert_hud(&message, NULL, 12));
	assert(!convert_hud(&message, src, 2));
	for (unsigned t = 1; t <= 12; ++t) {
		if (t != 1 && t != 3 && t != 4 && t != 12) continue;
		assert(convert_hud(&message, src, t));
		assert(!d[0] && !d[16] && !d[24] && !d[39]);
		assert(!memcmp(d+8, src+8, 8) && !memcmp(d+32, src+32, 4));
		assert(d[40] == src[36] && !memcmp(d+48, src+40, 36));
		if (t == 12) {
			assert(!memcmp(d+88, src+80, 46) && !d[134] && !d[135]);
			assert(!memcmp(d+136, src+128, 60));
		} else if (t == 1) {
			assert(!memcmp(d+88, src+80, 24) && !d[112]);
		} else {
			assert(!memcmp(d+88, src+76, 4) && !d[92]);
			assert(!memcmp(d+96, src+80, t == 4 ? 8 : 25));
			assert(!d[t == 4 ? 104 : 121]);
		}
	}
}

int main(void)
{
	test_hud();
	CatalogView catalog = {.rows=0x10000, .count=0x10000, .buckets=0x20000};
	assert(catalog_valid(&catalog));
	catalog.count = 0x20000;
	assert(!catalog_valid(&catalog));
	catalog.count = 3;
	assert(!catalog_valid(&catalog));
	catalog.count = 0;
	assert(!catalog_valid(&catalog));
	catalog.count = 32;
	catalog.buckets = 0;
	assert(!catalog_valid(&catalog));
	uint32_t rejected = 0;
	grant_item(NULL, 17, &rejected, NULL, 1, 1, 0, 0);
	assert(rejected == 17);
	submit_payment(NULL, 23, &rejected, NULL, NULL, 0);
	assert(rejected == 23);
	for (unsigned i = 0; i < 256; ++i)
		assert(accepts_category(0xc0000000u + i) == (i == 1 || (i >= 6 && i <= 8)));
	assert(accepts_category(0xd0000000u) && accepts_category(0xbfffffffu));
	MenuPool menu;
	uint32_t flags[2]={1,2};
	TitlePool pool={.base=42,.stride=256,.capacity=2,.count=1,.free_list=128,.info=flags,.required=17};
	assert(pool_view(&menu,&pool)==&menu);
	flags[0]=23;
	assert(menu.base==42 && menu.stride==256 && menu.capacity==2 && menu.count==1 && menu.info[0]==23 && menu.required==17);
	MenuPool markers={.stride=336, .capacity=3300, .count=249};
	assert(!committed_pool_view(&markers, 0));
	assert(!committed_pool_view(&markers, 249*336-1));
	assert(committed_pool_view(&markers, 0x20000)==&markers && markers.capacity==390);
	assert(committed_pool_view(&markers, 0x40000)==&markers && markers.capacity==390);
	pool.count=3;
	assert(!pool_view(&menu,&pool) && !pool_view(&menu,NULL));
	VehicleRequest request;
	uint8_t original[0xb0];
	for (unsigned i=0; i<sizeof(original); ++i) original[i]=(uint8_t)(i+1);
	convert_vehicle_request(&request, original);
	for (unsigned i=0; i<sizeof(request.bytes); ++i) {
		uint8_t expected = i<0x58 ? original[i] : i>=0x64 && i<0x70 ? original[i-8] :
		                   i>=0xa0 ? original[i-16] : 0;
		assert(request.bytes[i]==expected);
	}
	test_wanted();
	test_files();
	test_clip_names();
	return 0;
}
