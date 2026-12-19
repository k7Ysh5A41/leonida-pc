/* PengVIn K7 adaptation based on wiktorekdev/leonida-pc, src/v06.c */
#include "linux.h"
#include "pools.h"
#include "vehicle.h"
#include "compat.h"
#include "inventory.h"
#include "hud.h"
#include "text_entry.h"
#include "files.h"
#include "keys.h"
#define SYSV __attribute__((sysv_abi))

#define MENU_BASE 0x9200400000ull
#define CAVE_BASE 0x9200800000ull
#define CTRL_BASE 0x9200000000ull
#define CTRL_SIZE 0x100000
#define LOW_SIZE 0x40000 /* thunks and stubs; use wide islands above 4 GiB */
#define ZERO_SIZE 0x1000000
#define LOW_ONE 0x0
#define LOW_FAKESLOT 0x100
#define LOW_POOLS 0x120
#define LOW_CATALOG 0x1a0
#define LOW_MISSBITS 0x200
#define LOW_WORLDS 0xa00
#define LOW_TRACE 0x30000

/* Xbox title RVAs (NOTES.md) */
#define X_IMAGE_SLOT 0x6568698u
#define X_IMAGE_ORIG 0x4036E60u
#define X_SPECIAL_IMAGE 0x4037AA0u
#define X_RENDER_SIZE 0x99FECF8u
#define X_ONACQUIRE_SLOT 0x6568938u
#define X_ONACQUIRE_ORIG 0x4E735D0u
#define X_PPID_LOCK_CALL 0x450449Au
#define X_NATIVE_LOCK 0x4B40u
#define X_HUD_OBJECT 0x78AEF28u
#define X_HUD_LIST 0x999ABA0u

typedef struct {
	uint64_t entry, guard, flag, tramp, open, chain[3], ours[3], impA, impB, impTable, acq_orig, reserved;
} Layout;

static uintptr_t g_game, g_low, g_zero, g_menu_end;
/* Set when a text entry closes: Enter or Escape is still down, and the menu would take it as a new press.
 * Keyboard navigation waits until they are up. */
static volatile LONG g_entry_quiet;
static Layout L;
static uint8_t* g_block;
static uint8_t* g_zeros;
static uint8_t* g_files[4];
static size_t g_file_size[4];
static char g_dir[MAX_PATH]; /* ...\mods\ */
static char g_log_path[MAX_PATH];

#include "check.h"
static SYSV int imp_open(const char* path, int flags, int mode)
{
	(void)mode;
	char p[MAX_PATH];
	data_path(path, p, sizeof(p));
	int f = 0 | ((flags & 3) == 0 ? O_RDONLY : (flags & 3) == 1 ? O_WRONLY : O_RDWR);
	if (flags & 0x8) f |= O_APPEND;
	if (flags & 0x200) f |= O_CREAT;
	if (flags & 0x400) f |= O_TRUNC;
	if (flags & 0x800) f |= O_EXCL;
	int fd = open(p, f, 0600);
	return fd < 0 ? SCE_ERR(2) : fd;
}
static SYSV int64_t imp_write(int fd, const void* b, uint64_t n) { int r = write(fd, b, (unsigned)n); return r < 0 ? SCE_ERR(9) : r; }
static SYSV int64_t imp_read(int fd, void* b, uint64_t n) { int r = read(fd, b, (unsigned)n); return r < 0 ? SCE_ERR(9) : r; }
static SYSV int imp_close(int fd) { return close(fd) < 0 ? SCE_ERR(9) : 0; }
static SYSV int64_t imp_lseek(int fd, int64_t off, int whence) { int64_t r = lseek(fd, off, whence); return r < 0 ? SCE_ERR(22) : r; }
static SYSV int imp_mkdir(const char* path, int mode)
{
	(void)mode;
	char p[MAX_PATH];
	data_path(path, p, sizeof(p));
	return _mkdir(p) == 0 ? 0 : SCE_ERR(17); /* EEXIST: the menu creates its folders every start */
}
static SYSV int imp_rename(const char* from, const char* to)
{
	char a[MAX_PATH], b[MAX_PATH];
	data_path(from, a, sizeof(a));
	data_path(to, b, sizeof(b));
	return !rename(a,b) ? 0 : SCE_ERR(2);
}
#include "input.h"
/* ---- calls into the menu (SysV) ----------------------------------------------------------------------------- */

typedef SYSV int (*PadHook)(int, void*);
typedef SYSV void (*AcqHook)(intptr_t);
typedef SYSV void (*Entry)(void);
static Entry g_entry_stub;
static uint64_t g_ticks;

static int readable(uintptr_t p, size_t n);
/* 65FB0 selects the table, 3E24460 searches its 208-byte buckets.
 * Mirror just the header so the menu follows a relocated Xbox array. */
static void refresh_catalog(void)
{
	uintptr_t base = *(uintptr_t*)(g_game + 0xAB566C0);
	CatalogView* view = (CatalogView*)(g_low + LOW_CATALOG);
	*view = (CatalogView){0};
	if (!readable(base, 48)) return;
	CatalogView src;
	memcpy(&src, (void*)(base + 16), sizeof(src));
	if (!catalog_valid(&src) || !readable(src.rows, 88) ||
	    !readable(src.buckets, 208u * src.count)) return;
	*view = src;
}

/* Readable bytes from the start of a pool's array, up to its full size.
 * VirtualQuery is slow under Wine: rescan a pool about once a second, or when it moves or grows. */
typedef struct { uintptr_t base; size_t total, bytes; uint64_t tick; } Committed;

static size_t committed_bytes(const MenuPool* view, Committed* c)
{
	size_t bytes = 0, total = (size_t)view->stride * view->capacity;
	if (c->base == view->base && c->total == total && g_ticks - c->tick < 64 &&
	    (size_t)view->stride * view->count <= c->bytes)
		return c->bytes;
	while (bytes < total) {
size_t span=span_at(view->base+bytes);
 if(!span)break;
 bytes+=span;
 }
*c = (Committed){view->base, total, bytes, g_ticks};
	return bytes;
}

static void refresh_pools(void)
{
	/* indexes are the "pool N" entries of tools/data/map_v06.tsv */
	static const uint32_t rva[] = {0xABB6918, 0xABBE8C8, 0xABBE2E8, 0x99AAF70, 0x7BC6828, 0x9A631F0, 0x98F84A0};
	static MenuPool views[sizeof(rva) / sizeof(*rva)];
	static Committed seen[sizeof(rva) / sizeof(*rva)], world_seen[32];
	const MenuPool** slots = (const MenuPool**)(g_low + LOW_POOLS);
	for (unsigned i = 0; i < sizeof(rva) / sizeof(*rva); ++i) {
		const TitlePool* pool = *(const TitlePool* const*)(g_game + rva[i]);
		const MenuPool* view = readable((uintptr_t)pool, sizeof(*pool)) ? pool_view(&views[i], pool) : NULL;
		if (view) {
			view = committed_pool_view(&views[i], committed_bytes(view, &seen[i]));
		}
		slots[i] = view;
	}
	static MenuPool worlds[32];
	const TitlePool* const* table = (const TitlePool* const*)(g_game + 0xABBE7C0);
	const MenuPool** mapped = (const MenuPool**)(g_low + LOW_WORLDS);
	for (unsigned i = 0; i < 32; ++i) {
		const MenuPool* view = readable((uintptr_t)table[i], sizeof(TitlePool)) ? pool_view(&worlds[i], table[i]) : NULL;
		mapped[i] = view ? committed_pool_view(&worlds[i], committed_bytes(view, &world_seen[i])) : NULL;
	}
}
static int readable(uintptr_t p,size_t n){return p>=65536&&host.memory.is_readable(p,n);}
static uintptr_t rd(uintptr_t p) { return readable(p, 8) ? *(uintptr_t*)p : 0; }
static uint64_t g_cf_guard;

static MS uintptr_t pc_lookup_table(uintptr_t token, uint32_t hash)
{
	typedef uintptr_t (MS *Lookup)(uintptr_t, uint32_t);
	uintptr_t offset = token - 0xE95FB08;
	uint32_t count = *(uint32_t*)(g_game + 0xAB566BC);
	if (offset >= 3 * 48 || offset % 48 || offset / 48 >= count) return 0;
	uintptr_t base = *(uintptr_t*)(g_game + 0xAB566C0);
	if (!base) return 0;
	return ((Lookup)(g_game + 0x3E24460))(base + offset, hash);
}

/* The script, package and wanted history locks have title addresses. Locks in the local data
 * mirror must never be passed to the game's lock implementation. */
static CRITICAL_SECTION mirror_locks[1];

static void pc_sync(uintptr_t addr, int enter)
{
	if (addr == g_game + 0xAAD44E0 || addr == g_game + 0xAB444B8 || addr == g_game + 0x7C332A0) {
		typedef void (MS *LockOp)(uintptr_t);
		((LockOp)(g_game + (enter ? X_NATIVE_LOCK : 0x4D9DAB0u)))(addr);
		return;
	}
	static const uint32_t ps[] = {0xC318A20};
	for (unsigned i = 0; i < sizeof(ps) / sizeof(*ps); ++i) {
		if (addr != g_zero + (ps[i] - 0x936C000u) % ZERO_SIZE) continue;
		if (enter) EnterCriticalSection(&mirror_locks[i]);
		else LeaveCriticalSection(&mirror_locks[i]);
		return;
	}
	LOG("unrecognized lock %p", (void*)addr);
}

static MS void pc_enter(uintptr_t addr) { pc_sync(addr, 1); }
static MS void pc_leave(uintptr_t addr) { pc_sync(addr, 0); }

static MS void pc_release(uintptr_t p)
{
	typedef void (MS *Release)(uintptr_t);
	if (!p) return;
	if (p - g_low < LOW_SIZE || p - g_zero < ZERO_SIZE ||
	    p - CTRL_BASE < CAVE_BASE + 0x100000 - CTRL_BASE || !readable(p, 1)) {
		LOG("rejected invalid title free %p", (void*)p);
		return;
	}
	((Release)(g_game + 0x4D9C150))(p);
}

static MS int pc_category(uintptr_t context, uint32_t id)
{
	(void)context;
	return accepts_category(id);
}

static MS uint8_t pc_request_slot(uint32_t handle, uint8_t mode)
{
	typedef uint8_t (MS *Request)(uint32_t, uint8_t, void*, void*);
	_Alignas(32) uint8_t callbacks[2][32] = {0};
	return ((Request)(g_game + 0x27993D0))(handle, mode, callbacks[0], callbacks[1]);
}

static MS void pc_inventory_request(uint32_t* out, uintptr_t inventory, void* request, void* callback)
{
	typedef void (MS *Submit)(uintptr_t, uint32_t*, void*, void*);
	if (!out) return;
	*out = *(uint32_t*)(g_game + X_INVALID_TRANSACTION);
	if (inventory && request && callback)
		((Submit)(g_game + 0x2EE4C60))(inventory, out, request, callback);
}

static uintptr_t pc_hud(uintptr_t hud, const uint8_t* src, unsigned type, uintptr_t rva)
{
	typedef uintptr_t (MS *Enqueue)(uintptr_t, const HudMessage*);
	HudMessage message;
	if (!hud || !convert_hud(&message, src, type)) return 0;
	return ((Enqueue)(g_game + rva))(hud, &message);
}

static MS uintptr_t pc_ticker(uintptr_t h, const uint8_t* p) { return pc_hud(h, p, 12, 0x225CFC0); }
static MS uintptr_t pc_help(uintptr_t h, const uint8_t* p) { return pc_hud(h, p, 4, 0x225CB60); }
static MS uintptr_t pc_center(uintptr_t h, const uint8_t* p) { return pc_hud(h, p, 1, 0x225C6F0); }
static MS uintptr_t pc_update(uintptr_t h, const uint8_t* p) { return pc_hud(h, p, 3, 0x225C8C0); }

static MS uintptr_t pc_transaction(uintptr_t inventory, uint32_t flags, uint32_t reason, uint8_t mode)
{
	typedef uintptr_t (MS *Create)(uintptr_t, uint32_t, uint8_t, uint32_t);
	return ((Create)(g_game + 0x2EC2410))(inventory, reason, mode, flags);
}

static MS void pc_delete_transaction(uintptr_t tx)
{
	typedef void (MS *Destroy)(uintptr_t, int);
	((Destroy)(g_game + 0xBFE4E0))(tx, 1);
}

static MS uint32_t pc_use_action(uintptr_t ped, uint32_t hash)
{
	typedef void (MS *Resolve)(uint32_t*, uintptr_t, uint32_t);
	uint32_t action = 0;
	if (ped && rd(g_game + 0x9DF78E0))
		((Resolve)(g_game + 0x24B7410))(&action, ped, hash);
	return action;
}

static MS uintptr_t pc_first_component(uint32_t handle)
{
	uintptr_t world = g_game + 0xABBF3B0 + 568 * ((handle >> 17) & 31);
	uint32_t stride = *(uint32_t*)(world + 20);
	uint8_t slot = *(uint8_t*)(world + 56);
	if (!stride || slot == 255 || slot >= stride) return 0;
	uintptr_t indices = rd(world + 32), rows = rd(world + 48);
	if (!indices || !rows) return 0;
	uintptr_t entry = indices + 2ull * (slot + (uint64_t)stride * (handle & 0x1ffffu));
	if (!readable(entry, 2)) return 0;
	uint16_t row = *(uint16_t*)entry;
	uintptr_t table = rows + 16 * slot;
	uintptr_t base = rd(table);
	return row == 0xffff || !base ? 0 : base + row * rd(table + 8);
}

static MS void pc_refresh_focus(uint32_t handle)
{
	typedef uintptr_t (MS *Component)(uint32_t);
	typedef void (MS *Refresh)(uintptr_t);
	uintptr_t component = ((Component)(g_game + 0x5049640))(handle);
	uintptr_t state = component ? rd(component + 32) : 0;
	uintptr_t meter = state ? rd(state + 104) : 0;
	if (meter) ((Refresh)(g_game + 0x186A7B0))(meter);
}

/* The thunk moves the full low qword for each XMM input. On Win64
 * the two float pairs become a pointer to a single rectangle. */
static MS void* pc_build_image(void* manager, void* image, uint32_t hash, uint32_t flags,
                      uint32_t mask, void* owner, uint64_t origin, uint64_t size)
{
	typedef void* (MS *Build)(void*, void*, uint32_t, uint32_t, uint32_t, void*, const void*);
	_Alignas(16) uint64_t rect[2] = {origin, size};
	return ((Build)(g_game + 0x4036F20))(manager, image, hash, flags, mask, owner, rect);
}

static MS uintptr_t pc_property(void* component, uint64_t key, uint32_t owner, uint32_t flags, uint64_t value)
{
	typedef uintptr_t (MS *Set)(void*, uint64_t, const uint64_t*, uint32_t, uint32_t);
	_Alignas(16) uint64_t packed[2] = {value, 0};
	return ((Set)(g_game + 0x5299A50))(component, key, packed, flags, owner);
}

static MS uintptr_t pc_filter(uintptr_t inventory, const uint32_t* key, uint32_t first, uint32_t second)
{
	typedef uintptr_t (MS *Find)(uintptr_t, const uint32_t*, const uint32_t*, const uint32_t*);
	return ((Find)(g_game + 0x1AEEB20))(inventory, key, &first, &second);
}

static MS uintptr_t pc_set_state(uint32_t capacity, void* buckets, uint8_t* state)
{
	typedef uintptr_t (MS *Set)(uint32_t, void*, uint32_t, uint8_t*);
	return ((Set)(g_game + 0xA00FB0))(capacity, buckets, 0x4DCE2F16, state);
}

static TextEntry g_entry;
static CRITICAL_SECTION g_entry_lock;
static volatile LONG g_entry_open;
static void entry_close(int result)
{
	char* out = (char*)(g_low + ENTRY_OUTPUT);
	if (result == 1) entry_utf8(g_entry.text, out, ENTRY_LIMIT + 1, 0);
	else out[0] = 0;
	InterlockedExchange(&g_entry_open, 0);
	InterlockedExchange(&g_entry_quiet, 1);
	InterlockedExchange((volatile LONG*)(g_low + ENTRY_STATUS), result);
}


static MS void pc_text_entry(const uint8_t*request){
 if(!request||g_entry_open)return;
 entry_start(&g_entry,*(const uint16_t*const*)(request+8),*(const uint16_t*const*)(request+24),*(const uint32_t*)(request+32));
 *(LONG*)(g_low+ENTRY_STATUS)=0;g_entry_open=1;
}
static MS void pc_draw(const void* request)
{
	typedef void (MS *Draw)(const void*);
	/* Xbox copies a full vector through +111. PS5 stops at +107. */
	_Alignas(32) uint8_t aligned[112] = {0};
	memcpy(aligned, request, 108);
	((Draw)(g_game + 0x39FF910))(aligned);
}

static MS void pc_grant(uint32_t* out, void* inventory, uint32_t hash, int64_t amount, uint32_t reason, uint8_t flags)
{
	grant_item((ItemGrant)(g_game + 0x11FC930), *(uint32_t*)(g_game + X_INVALID_TRANSACTION),
	           out, inventory, hash, amount, reason, flags);
}

static MS void pc_payment(uint32_t* out, void* inventory, const void* request, uint8_t flags)
{
	submit_payment((Payment)(g_game + 0x1BDFAB0), *(uint32_t*)(g_game + X_INVALID_TRANSACTION),
	               out, inventory, request, flags);
}

static MS int pc_item_count(uintptr_t component, uint32_t hash)
{
	typedef int (MS *Count)(uintptr_t, uint32_t);
	/* Some menu callers add 400 to a null player inventory. */
	if (component < 0x10000) return 0;
	return ((Count)(g_game + 0xD15860))(component, hash);
}

static uintptr_t g_seen[64], g_cand[16];
static unsigned g_seen_n, g_cand_n;

static uint32_t score_of(uintptr_t obj)
{
	uintptr_t desc = rd(obj + 0xc0), p = desc ? rd(rd(desc + 0x58) + 0xd8) : 0;
	if (p && (p = rd(p)) != 0 && readable(p + 0xe0, 4)) return *(uint32_t*)(p + 0xe0);
	return 0;
}

static void consider(uintptr_t obj)
{
	for (unsigned i = 0; i < g_seen_n; ++i)
		if (g_seen[i] == obj) return;
	uintptr_t desc = rd(obj + 0xc0);
	if (!desc) return;
	if (g_seen_n < 64) g_seen[g_seen_n++] = obj;
	uintptr_t info = rd(desc + 0x48), name = info ? rd(info + 0x68) : 0;
	char s[0x80] = "";
	if (name && readable(name, sizeof(s) - 1)) memcpy(s, (void*)name, sizeof(s) - 1);
	if ((strstr(s, ",824569,") || strstr(s, ",824949,")) && g_cand_n < 16) g_cand[g_cand_n++] = obj;
}

static void pick_hud(void)
{
	uint32_t best = 0;
	uintptr_t hud = 0;
	for (unsigned i = 0; i < g_cand_n; ++i) {
		uint32_t sc = score_of(g_cand[i]);
		if (sc >= best) best = sc, hud = g_cand[i];
	}
	if (hud && best >= 10 && *(uintptr_t*)(g_block + 0x100) != hud) {
		*(uintptr_t*)(g_block + 0x100) = hud;
	}
}

typedef void* (MS *ImageLoader)(void* self, void* request, const uintptr_t* url);
typedef void* (MS *SpecialImage)(void* manager, uint32_t hash, uint32_t flags, const float* rect);

static MS void* pc_image(void* self, void* request, const uintptr_t* url)
{
 if(!active||!url||!*url)return ((ImageLoader)(g_game+X_IMAGE_ORIG))(self,request,url);
	const char* name = (const char*)(*url & ~(uintptr_t)3) + 12;
	if (strcmp(name, "img://0/-583927178") != 0)
		return ((ImageLoader)(g_game + X_IMAGE_ORIG))(self, request, url);

	void* manager = *(void**)((uint8_t*)self + 0x18);
	const int32_t* size = (const int32_t*)(g_game + X_RENDER_SIZE);
	if (!manager || size[0] <= 0 || size[1] <= 0 || size[0] > 8192 || size[1] > 8192) {
		LOG("HUD blur unavailable: %dx%d manager %p", size[0], size[1], manager);
		return NULL;
	}
	_Alignas(16) float rect[4] = {0, 0, (float)size[0], (float)size[1]};
	uint32_t flags = *(uint32_t*)((uint8_t*)request + 0x10);
	void* image = ((SpecialImage)(g_game + X_SPECIAL_IMAGE))(manager, 0xDD31FA76u, flags, rect);
	return image;
}

/* The Xbox label lookup has a third argument selecting the empty-string
 * fallback that the PS5 routine always uses. */
static MS const char* pc_label(void* context, uint32_t hash)
{
	typedef const char* (MS *Lookup)(void*, uint32_t, int);
	return ((Lookup)(g_game + 0xB85CF0))(context, hash, 1);
}

typedef int (MS *CreateVehicle)(VehicleRequest*, const void*, int32_t*);

static MS int pc_create_vehicle(const uint8_t* src, const void* callbacks, int32_t* status)
{
	VehicleRequest request;
	convert_vehicle_request(&request, src);
	/* All four v0.6 callers pass three empty 32-byte callback descriptors.
	 * A non-empty descriptor would contain SysV functions, not Win64. */
	static const uint8_t empty[0x60] = {0};
	if (memcmp(callbacks, empty, sizeof(empty))) {
		LOG("Unsupported vehicle request callback");
		*status = 4;
		return -1;
	}
	return ((CreateVehicle)(g_game + 0x4ABE250))(&request, callbacks, status);
}

/* ---- data helper: serves anims/data/spawn/lhm to the menu (Kyty HelperThread) ------------------------------- */

/* PS5 returns a 12-byte descriptor in RAX:EDX. The Win64 routines take
 * an explicit output pointer. Match the first model variation used on PS5. */
typedef struct { uint32_t key, group, flags; } ModelDesc;
typedef struct { uint32_t reserved, count; const uint32_t* entries; } ModelVariants;
static MS void pc_model(ModelDesc* out, uint64_t model, uint32_t key)
{
	typedef const ModelVariants* (MS *Variants)(uint64_t);
	typedef void (MS *MakeDesc)(ModelDesc*, uint64_t, uint32_t);
	if (!key) {
		const ModelVariants* variants = ((Variants)(g_game + 0xFB4C70))(model);
		if (variants && variants->count && variants->entries) key = variants->entries[0];
	}
	if (key) ((MakeDesc)(g_game + 0x27946F0))(out, model, key);
	else *out = (ModelDesc){.flags = 0xff030025};
}

static MS uintptr_t pc_request_model(ModelDesc* desc, unsigned mode, void* request)
{
	typedef uintptr_t (MS *Request)(ModelDesc*, unsigned, void*, void*, void*);
	_Alignas(32) uint8_t callbacks[64] = {0};
	uintptr_t ticket = ((Request)(g_game + 0x7A0F00))(desc, mode, request, callbacks, callbacks + 32);
	return ticket;
}

/* Object request fields match through the variant at +176. The menu
 * supplies four empty 32-byte callback descriptors on the SysV stack.
 * The Win64 submitter takes pointers to four separate descriptors. */
static MS int pc_object(void* queue, const void* request, uint16_t flags, const void* owner, void* result)
{
	typedef int (MS *Submit)(void*, const void*, uint16_t, const void*, void*, void*, void*, void*, void*);
	_Alignas(32) uint8_t callbacks[4][32] = {0};
	int id = ((Submit)(g_game + 0x12772B0))(queue, request, flags, owner, result,
	                                      callbacks[0], callbacks[1], callbacks[2], callbacks[3]);
	return id;
}

static MS void pc_wanted(NativeContext* ctx)
{
	wanted_query(ctx, (NativeHandler)(g_game + 0x3E881F0));
}

static void serve_range(volatile RangeRequest* box)
{
	uint32_t seq = box->seq;
	if ((seq & 1) || seq == box->ack) return;
	MemoryBarrier();
	RangeRequest req = *box;
	if (req.seq != seq || box->seq != seq) return;
	int status = read_range(&req, g_files, g_file_size, MENU_BASE + 0x17b000, g_menu_end);
	box->actual = req.actual;
	box->status = status;
	MemoryBarrier();
	box->ack = seq;
	if (status)
		LOG("HAN1 op %u file %u offset %u bytes %u/%u status %d", req.op, req.source >> 28, req.source & 0xfffffff,
		    req.actual, req.length, status);
}

/* ---- HOF1 mailbox: the PS5 helper's file services (helper.elf helper_poll) --------------------------------- */

typedef struct {
	uint32_t magic, op, seq, ack;
	uint64_t ptr;
	uint32_t cap, len;
	int32_t status;
} Mailbox;

/* A menu buffer can span several regions (image sections, heap blocks). Each must be committed and writable. */
static int menu_buffer(uint64_t p,uint32_t n){return p>=MENU_BASE+0x17b000&&p<=g_menu_end&&n<=g_menu_end-p;}
#include "favorites.h"
static int32_t serve_files(volatile Mailbox* box, Mailbox* r, uint32_t* len)
{
	uint8_t* buf = (uint8_t*)(uintptr_t)r->ptr;
	*len = 0;
	if (r->op >= 1 && r->op <= 4) {
		const char* path = r->op >= 3 ? "/data/leonida/config/garage.cfg" : "/data/leonida/config/outfits.cfg";
		if (r->cap > 0x4000 || r->len > r->cap || !menu_buffer(r->ptr, r->cap)) return FS_EINVAL;
		if (r->op & 1) {
			long n = fs_load(path, buf, r->cap);
			return n < 0 ? (int32_t)n : 0;
		}
		*len = r->len;
		int s = fs_save(path, buf, r->len);
		return s;
	}
	if (!menu_buffer(r->ptr, 4) || *(uint32_t*)buf != 0x3147414Cu || !menu_buffer(r->ptr, r->cap)) {
		return FS_EINVAL;
	}
 if(r->op==17||r->op==18)return favorites(r,len);
	int line = 0, col = 0;
	if (r->op == 5) {
		static uint8_t out[0x20000];
		unsigned dropped;
		if (r->cap > 0x20000) return FS_EINVAL;
		int s = lg_build(out, r->cap, len, &line, &col, &dropped);
        LOG("language status=%d entries=%u bytes=%u dropped=%u",s,lan_word(out),*len,dropped);
		if (!s) memcpy(buf, out, *len);
		if (s == FS_EBADJSON) LOG("helper: language.json: not valid JSON at line %d, column %d", line, col);
		if (dropped) LOG("helper: language.json: %u translation(s) without the menu's name left in English", dropped);
		return s;
	}
	if (r->op >= 6 && r->op <= 9) {
		static uint8_t out[0x4000];
		int s = 0;
		if (r->cap - 8 >= 0x3ff9) return FS_EINVAL;
		if (r->op == 8) s = fs_save(CF_FILE, "{}\n", 3);
		else if (r->op == 7) s = r->len <= r->cap - 4 ? cf_merge((const char*)buf + 4, r->len) : FS_EIO;
		else if (r->op == 9 && fs_exists(CF_GUARD)) {
			char p[300];
			fs_path(p, sizeof(p), CF_GUARD);
			remove(p);
			cf_merge("loadOnStart=false", 17);
			LOG("helper: config.json NOT applied: the game closed right after applying it last time; loadOnStart=false");
			s = -37;
		} else {
			s = cf_read(out, r->cap, len, &line, &col);
			if (!s) {
				memcpy(buf, out, *len);
				uint32_t n;
				memcpy(&n, out, 4);
				for (uint32_t i = 0; r->op == 9 && i < n; ++i) {
					CfPair e;
					memcpy(&e, out + 8 + 8 * i, 8);
					if (e.hash == 0xf0a5eb38u && e.value) {
						char t[32];
						int k = snprintf(t, sizeof(t), "%lld\n", (long long)time(NULL));
						fs_save(CF_GUARD, t, (size_t)k);
						g_cf_guard = GetTickCount64() | 1;
					}
				}
			}
			if (s == FS_EBADJSON) LOG("helper: config.json: not valid JSON at line %d, column %d: not loaded", line, col);
		}
		return s;
	}
	(void)box;
	if (r->op >= 10 && r->op <= 12) {
		int s = tx_op(r->op, buf, r->cap, len, LOG);
		return s;
	}
	if (r->op >= 13 && r->op <= 16) {
		if (r->cap > 34888) return FS_EINVAL;
		int s = cx_op(r->op, buf, r->cap, len, LOG);
		return s;
	}
	LOG("helper: op %u not implemented", r->op);
	return FS_EINVAL;
}

static void serve_mailbox(volatile Mailbox* box)
{
	if (g_cf_guard && GetTickCount64() - g_cf_guard > 60000) {
		char p[300];
		fs_path(p, sizeof(p), CF_GUARD);
		remove(p);
		g_cf_guard = 0;
		LOG("helper: saved settings applied 60 s ago, game still running: guard removed");
	}
	uint32_t seq = box->seq;
	if ((seq & 1) || seq == box->ack) return;
	MemoryBarrier();
	Mailbox r = *box;
	if (r.seq != seq) return;
	uint32_t len = 0;
	int32_t status = serve_files(box, &r, &len);
	box->len = len;
	box->status = status;
	MemoryBarrier();
	box->ack = seq;
}

static void*helper(void*unused){
 volatile uint8_t*box=g_zeros+0xfca0;
 for(;running;usleep(1500)){
		serve_range((volatile RangeRequest*)(g_zeros + 0xfc78));
		serve_mailbox((volatile Mailbox*)(g_zeros + 0xfc50));
		uint8_t hdr[0x80], hdr2[0x80];
		memcpy(hdr, (void*)box, sizeof(hdr));
		uint32_t magic, seq1, seq2, file, count;
		memcpy(&magic, hdr, 4);
		memcpy(&seq1, hdr + 4, 4);
		memcpy(&seq2, hdr + 8, 4);
		if (magic != 0x31544448u || (seq1 & 1) || seq1 == seq2) continue;
		memcpy(hdr2, (void*)box, sizeof(hdr2));
		if (memcmp(hdr, hdr2, sizeof(hdr))) continue;
		memcpy(&file, hdr + 0xc, 4);
		memcpy(&count, hdr + 0x18, 4);
		uint64_t dest_base;
		memcpy(&dest_base, hdr + 0x10, 8);
		int32_t status = file < 4 && g_files[file] && count <= 16 ? 0 : -22;
		for (uint32_t i = 0; !status && i < count; ++i) {
			uint32_t page;
			uint16_t slot;
			memcpy(&page, hdr + 0x20 + 4 * i, 4);
			memcpy(&slot, hdr + 0x60 + 2 * i, 2);
			uint64_t dest = dest_base + ((uint64_t)slot << 9), off = (uint64_t)page << 9;
			if (dest < MENU_BASE || dest > g_menu_end - 0x200 || off >= g_file_size[file]) {
				status = -22;
				break;
			}
			size_t n = g_file_size[file] - off < 0x200 ? g_file_size[file] - off : 0x200;
			memset((void*)dest, 0, 0x200);
			memcpy((void*)dest, g_files[file] + off, n);
		}
		*(volatile int32_t*)(box + 0x1c) = status;
		MemoryBarrier();
		*(volatile uint32_t*)(box + 8) = seq1;
		if (status) LOG("helper: request %u file %u pages %u status %d", seq1, file, count, status);
	}
return NULL;
}
#include "wide.h"
#include "state.h"
static int map_menu(void)
{
	size_t n, pn;
	uint8_t* f = read_file("menu.so", &n);
	uint8_t* pb = read_file("patch.bin", &pn);
	if (!f || !pb || pn < 148 || memcmp(pb, "LPC7", 4)) {
		LOG("leonida-v06\\menu.so or patch.bin missing or incompatible, rebuild with LEONIDA_ELF");
		return 0;
	}
	if(!seal(f,n))return 0;
 uint64_t phoff = *(uint64_t*)(f + 32);
	uint16_t phnum = *(uint16_t*)(f + 56);
	uint64_t top = 0, dyn = 0;
	for (int i = 0; i < phnum; ++i) {
		uint32_t* ph = (uint32_t*)(f + phoff + 56 * i);
		uint64_t vaddr = *(uint64_t*)(ph + 4), memsz = *(uint64_t*)(ph + 10);
		if (ph[0] == 1 && vaddr + memsz > top) top = vaddr + memsz;
		if (ph[0] == 2) dyn = vaddr;
	}
	size_t span=0x2f0000; top=span;
	if ((uintptr_t)alloc_at(MENU_BASE, span) != MENU_BASE || MENU_BASE + span > CAVE_BASE) {
		LOG("cannot map the menu at %llx (span %zx)", MENU_BASE, span);
		return 0;
	}
	for (int i = 0; i < phnum; ++i) {
		uint32_t* ph = (uint32_t*)(f + phoff + 56 * i);
		if (ph[0] == 1) memcpy((void*)(MENU_BASE + *(uint64_t*)(ph + 4)), f + *(uint64_t*)(ph + 2), *(uint64_t*)(ph + 8));
	}
	g_menu_end = MENU_BASE + top;
	uint64_t relr = 0, relrsz = 0;
	for (uint64_t* d = (uint64_t*)(MENU_BASE + dyn); d[0]; d += 2) {
		if (d[0] == 36) relr = d[1];
		if (d[0] == 35) relrsz = d[1];
	}
	uint64_t where = 0, nrel = 0;
	for (uint64_t i = 0; i < relrsz / 8; ++i) {
		uint64_t e = ((uint64_t*)(MENU_BASE + relr))[i];
		if (!(e & 1)) {
			*(uint64_t*)(MENU_BASE + e) += MENU_BASE;
			where = e + 8, ++nrel;
		} else {
			for (uint64_t bits = e >> 1, b = 0; bits; ++b, bits >>= 1)
				if (bits & 1) *(uint64_t*)(MENU_BASE + where + b * 8) += MENU_BASE, ++nrel;
			where += 63 * 8;
		}
	}

	uint8_t* p = pb + 4;
	memcpy(&L, p, sizeof(L));
	p += 16 * 8;
	uint32_t npatch, ncave, nlow, nreloc;
	memcpy(&npatch, p, 4), memcpy(&ncave, p + 4, 4), memcpy(&nlow, p + 8, 4), memcpy(&nreloc, p + 12, 4);
	p += 16;
	uint8_t* patches = p;
	for (uint32_t i = 0; i < npatch; ++i) p += 6 + *(uint16_t*)(p + 4);
	uint8_t* cave = alloc_at(CAVE_BASE, K7_CODE_BYTES + 0x1000);

 reserve_k7();
 g_zero=(uintptr_t)calloc(1,ZERO_SIZE);
	if (!cave || !g_low || !g_zero || nlow > LOW_SIZE) {
		LOG("cannot allocate caves (%p) or low block (%p)", cave, (void*)g_low);
		return 0;
	}
 if(ncave!=42608)return 0;
	memcpy(cave, p, ncave), p += ncave;
 if(!separate_state(cave,ncave)){LOG("STOP K7 flags layout mismatch");return 0;}
	for (unsigned i = 0; i < sizeof(mirror_locks) / sizeof(*mirror_locks); ++i)
		InitializeCriticalSection(&mirror_locks[i]);
	InitializeCriticalSection(&g_entry_lock);
	memcpy((void*)g_low, p, nlow), p += nlow;
	*(LONG*)(g_low + ENTRY_STATUS) = 2;
 uint8_t *records=p;
	for (uint32_t i = 0; i < nreloc; ++i, p += 16) {
		uint8_t w = p[0], t = p[1];
		uint32_t off;
		uint64_t v;
		memcpy(&off, p + 4, 4), memcpy(&v, p + 8, 8);
		uint8_t* at = (uint8_t*)(w == 0 ? MENU_BASE : w == 1 ? CAVE_BASE : g_low) + off;
		uint64_t val = t == 2 ? g_game + v : t == 5 ? g_zero + v : g_low + v - (t == 1 || t == 4 ? 0x400000 : 0);
		if (t == 6) {
			const uintptr_t adapters[] = {0, (uintptr_t)pc_create_vehicle, (uintptr_t)pc_label,
			                              (uintptr_t)pc_wanted, (uintptr_t)pc_model, (uintptr_t)pc_request_model,
			                              (uintptr_t)pc_object, (uintptr_t)pc_grant, (uintptr_t)pc_payment,
			                              (uintptr_t)pc_item_count, (uintptr_t)pc_lookup_table,
			                              (uintptr_t)pc_enter, (uintptr_t)pc_leave, (uintptr_t)pc_release,
			                              (uintptr_t)pc_category, (uintptr_t)pc_request_slot,
			                              (uintptr_t)pc_inventory_request, (uintptr_t)pc_ticker,
			                              (uintptr_t)pc_help, (uintptr_t)pc_center, (uintptr_t)pc_update,
			                              (uintptr_t)pc_transaction, (uintptr_t)pc_delete_transaction,
			                              (uintptr_t)pc_use_action, (uintptr_t)pc_first_component,
			                              (uintptr_t)pc_refresh_focus, (uintptr_t)pc_build_image,
			                              (uintptr_t)pc_property, (uintptr_t)pc_filter, (uintptr_t)pc_set_state,
			                              (uintptr_t)pc_text_entry, (uintptr_t)pc_draw};
			if (v < 1 || v >= sizeof(adapters) / sizeof(*adapters) || w != 2) {
				LOG("Unknown Win64 adapter %llu", (unsigned long long)v);
				return 0;
			}
			val = adapters[v];
		}
		if (t <= 1) *(uint32_t*)at = (uint32_t)val;
		else *(uint64_t*)at = val;
	}
	for (uint32_t i = 0; i < npatch; ++i) {
		uint32_t off = *(uint32_t*)patches;
		uint16_t len = *(uint16_t*)(patches + 4);
		memcpy((void*)(MENU_BASE + off), patches + 6, len);
		patches += 6 + len;
	}
 if(g_low>UINT32_MAX&&!widen_k7(records,nreloc)){LOG("STOP K7 wide relocation mismatch");return 0;}
	LOG("menu mapped: %llu relocations, %u patches, cave %u, low %p (%u), %u fixups", (unsigned long long)nrel, npatch,
	    ncave, (void*)g_low, nlow, nreloc);
	free(f);free(pb);return 1;
}
static MS void pc_camera(void* director)
{
	typedef SYSV void (*CameraFilter)(void*);
	((void (MS *)(void*))(g_game + 0x737b90))(director);
	((CameraFilter)(MENU_BASE + 0xc1b5f))(director);
}

#include "run.h"
