/* LeonidaPC v0.6: runs the original PS5 Leonida menu (menu.so from LeonidaLoader_v0.6.elf) inside LarpCity's
 * Xbox GTA VI process. Install sequence after Kyty's src/loader/modMenu.cpp (the PS5 loader's behaviour);
 * the Xbox side (addresses, ABI) comes from tools/gen_v06.py, which writes leonida-v06/patch.bin.
 *
 * The menu is SysV code mapped at its fixed address 0x9200400000. Everything it calls in the game goes through
 * SysV->Win64 thunks in the "low" block; everything that calls the menu here uses sysv_abi function pointers. */
#include <windows.h>
#include <tlhelp32.h>
#include <io.h>
#include <fcntl.h>
#include <direct.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <sys/stat.h>
#include "pools.h"
#include "vehicle.h"
#include "compat.h"
#include "inventory.h"
#include "hud.h"
#include "text_entry.h"
#include "files.h"
#include "keys.h"
#include "pspad.h"
#include <setupapi.h>
#include <hidsdi.h>

#define SYSV __attribute__((sysv_abi))

#define MENU_BASE 0x9200400000ull
#define CAVE_BASE 0x9200600000ull
#define CTRL_BASE 0x9200000000ull
#define CTRL_SIZE 0x100000
#define LOW_SIZE 0x40000 /* thunks and stubs; must sit below 4 GiB */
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

static void LOG(const char* fmt, ...)
{
	char line[600];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(line, sizeof(line) - 2, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	if (n > (int)sizeof(line) - 2) n = sizeof(line) - 2;
	line[n++] = '\n';
	HANDLE f = CreateFileA(g_log_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
	if (f == INVALID_HANDLE_VALUE) return;
	DWORD w;
	WriteFile(f, line, (DWORD)n, &w, NULL);
	CloseHandle(f);
}

static uint8_t* read_file(const char* name, size_t* size)
{
	char p[MAX_PATH];
	snprintf(p, sizeof(p), "%sleonida-v06\\%s", g_dir, name);
	HANDLE f = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (f == INVALID_HANDLE_VALUE) return NULL;
	DWORD n = GetFileSize(f, NULL), got = 0;
	uint8_t* b = VirtualAlloc(NULL, n + 1, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
	if (b && (!ReadFile(f, b, n, &got, NULL) || got != n)) b = NULL;
	CloseHandle(f);
	if (size) *size = n;
	return b;
}

/* ---- PS5 imports (SysV) ------------------------------------------------------------------------------------ */

#define SCE_ERR(e) ((int)(0x80020000u | (e)))

static void data_path(const char* ps5, char* out, size_t n)
{
	/* /data/leonida/... -> mods\leonida-v06\data\leonida\... */
	snprintf(out, n, "%sleonida-v06%s", g_dir, ps5);
	for (char* p = out + strlen(g_dir); *p; ++p)
		if (*p == '/') *p = '\\';
}

static SYSV int imp_gettimeofday(int64_t* tv)
{
	FILETIME ft;
	GetSystemTimeAsFileTime(&ft);
	uint64_t t = ((uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime) - 116444736000000000ull;
	tv[0] = (int64_t)(t / 10000000);
	tv[1] = (int64_t)(t % 10000000 / 10);
	return 0;
}

static SYSV int imp_utc_to_local(int64_t utc, int64_t* local, int64_t* tz, int64_t* dst)
{
	TIME_ZONE_INFORMATION z;
	DWORD r = GetTimeZoneInformation(&z);
	LONG bias = z.Bias + (r == TIME_ZONE_ID_DAYLIGHT ? z.DaylightBias : r == TIME_ZONE_ID_STANDARD ? z.StandardBias : 0);
	if (local) *local = utc - (int64_t)bias * 60;
	if (tz) tz[0] = -(int64_t)bias * 60;
	if (dst) *dst = 0;
	return 0;
}

static SYSV int imp_open(const char* path, int flags, int mode)
{
	(void)mode;
	char p[MAX_PATH];
	data_path(path, p, sizeof(p));
	int f = _O_BINARY | ((flags & 3) == 0 ? _O_RDONLY : (flags & 3) == 1 ? _O_WRONLY : _O_RDWR);
	if (flags & 0x8) f |= _O_APPEND;
	if (flags & 0x200) f |= _O_CREAT;
	if (flags & 0x400) f |= _O_TRUNC;
	if (flags & 0x800) f |= _O_EXCL;
	int fd = _open(p, f, _S_IREAD | _S_IWRITE);
	return fd < 0 ? SCE_ERR(2) : fd;
}
static SYSV int64_t imp_write(int fd, const void* b, uint64_t n) { int r = _write(fd, b, (unsigned)n); return r < 0 ? SCE_ERR(9) : r; }
static SYSV int64_t imp_read(int fd, void* b, uint64_t n) { int r = _read(fd, b, (unsigned)n); return r < 0 ? SCE_ERR(9) : r; }
static SYSV int imp_close(int fd) { return _close(fd) < 0 ? SCE_ERR(9) : 0; }
static SYSV int64_t imp_lseek(int fd, int64_t off, int whence) { int64_t r = _lseeki64(fd, off, whence); return r < 0 ? SCE_ERR(22) : r; }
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
	return MoveFileExA(a, b, MOVEFILE_REPLACE_EXISTING) ? 0 : SCE_ERR(2);
}

/* ---- input: XInput + keyboard -> ScePadData ----------------------------------------------------------------- */

typedef struct {
	DWORD packet;
	WORD buttons;
	BYTE lt, rt;
	SHORT lx, ly, rx, ry;
} XState;
static DWORD(WINAPI* g_xinput)(DWORD, XState*);
/* Button names in menu texts: game glyphs (larp draws Xbox or PlayStation ones) unless the keyboard was used last. */
static volatile int g_key_prompts;
static int key(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }
static uint8_t axis(SHORT v, int invert) { int a = (v >> 8) + 128; return (uint8_t)(invert ? 255 - a : a); }


/* ---- PlayStation pads over HID (LarpCity's own path for them, XInput does not see them) ---------------------- */

static volatile LONG64 g_ps_state; /* PsState packed */
static volatile LONG64 g_ps_time;  /* GetTickCount64 of the last report */

static HANDLE open_ps_pad(int* kind)
{
	GUID guid;
	HidD_GetHidGuid(&guid);
	HDEVINFO set = SetupDiGetClassDevsA(&guid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
	if (set == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;
	HANDLE found = INVALID_HANDLE_VALUE;
	SP_DEVICE_INTERFACE_DATA itf = {.cbSize = sizeof(itf)};
	for (DWORD i = 0; found == INVALID_HANDLE_VALUE && SetupDiEnumDeviceInterfaces(set, NULL, &guid, i, &itf); ++i) {
		union { SP_DEVICE_INTERFACE_DETAIL_DATA_A d; char raw[1024]; } detail;
		detail.d.cbSize = sizeof(detail.d);
		if (!SetupDiGetDeviceInterfaceDetailA(set, &itf, &detail.d, sizeof(detail), NULL, NULL)) continue;
		HANDLE h = CreateFileA(detail.d.DevicePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
		                       OPEN_EXISTING, 0, NULL);
		if (h == INVALID_HANDLE_VALUE) continue;
		HIDD_ATTRIBUTES a = {.Size = sizeof(a)};
		int k = HidD_GetAttributes(h, &a) ? ps_kind(a.VendorID, a.ProductID) : 0;
		if (k) {
			*kind = k;
			found = h;
			LOG("PlayStation pad: %s %04x:%04x", k == PS_DS4 ? "DualShock 4" : "DualSense", a.VendorID, a.ProductID);
		} else
			CloseHandle(h);
	}
	SetupDiDestroyDeviceInfoList(set);
	return found;
}

static DWORD WINAPI ps_reader(void* unused)
{
	(void)unused;
	for (;; Sleep(2000)) {
		int kind = 0;
		HANDLE h = open_ps_pad(&kind);
		if (h == INVALID_HANDLE_VALUE) continue;
		uint8_t report[1024];
		DWORD n;
		while (ReadFile(h, report, sizeof(report), &n, NULL)) {
			PsState st;
			if (!ps_parse(kind, report, n, &st)) continue;
			LONG64 packed = 0;
			memcpy(&packed, &st, sizeof(st));
			InterlockedExchange64(&g_ps_state, packed);
			InterlockedExchange64(&g_ps_time, (LONG64)GetTickCount64());
		}
		LOG("PlayStation pad: read failed (%lu), looking again", GetLastError());
		CloseHandle(h);
		InterlockedExchange64(&g_ps_time, 0);
	}
}

static int ps_read(PsState* st)
{
	LONG64 t = g_ps_time;
	if (!t || GetTickCount64() - (uint64_t)t > 1000) return 0;
	LONG64 packed = g_ps_state;
	memcpy(st, &packed, sizeof(*st));
	return 1;
}

static SYSV int pc_pad_read(int handle, uint8_t* pad)
{
	(void)handle;
	static const struct { WORD x; uint32_t ps; } map[] = {
	    {0x0040, 0x0002}, {0x0080, 0x0004}, {0x0010, 0x0008}, {0x0001, 0x0010}, {0x0008, 0x0020}, {0x0002, 0x0040},
	    {0x0004, 0x0080}, {0x0100, 0x0400}, {0x0200, 0x0800}, {0x8000, 0x1000}, {0x2000, 0x2000}, {0x1000, 0x4000},
	    {0x4000, 0x8000},
	};
	uint32_t b = 0;
	uint8_t lx = 128, ly = 128, rx = 128, ry = 128, l2 = 0, r2 = 0;
	XState s;
	if (g_xinput && g_xinput(0, &s) == 0) {
		for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); ++i)
			if (s.buttons & map[i].x) b |= map[i].ps;
		l2 = s.lt, r2 = s.rt;
		if (l2 > 30) b |= 0x100;
		if (r2 > 30) b |= 0x200;
		lx = axis(s.lx, 0), ly = axis(s.ly, 1), rx = axis(s.rx, 0), ry = axis(s.ry, 1);
	} else {
		PsState ps;
		if (ps_read(&ps)) {
			b |= ps.buttons;
			lx = ps.lx, ly = ps.ly, rx = ps.rx, ry = ps.ry, l2 = ps.l2, r2 = ps.r2;
		}
	}
	DWORD pid = 0;
	GetWindowThreadProcessId(GetForegroundWindow(), &pid);
	if (g_entry_quiet && !key(VK_RETURN) && !key(VK_ESCAPE) && !key(VK_SPACE) && !key(VK_BACK))
		InterlockedExchange(&g_entry_quiet, 0);
	if (pid == GetCurrentProcessId() && *(volatile LONG*)(g_low + ENTRY_STATUS) && !g_entry_quiet) {
		uint32_t nav = 0;
		if (key(VK_UP)) nav |= 0x0010;
		if (key(VK_RIGHT)) nav |= 0x0020;
		if (key(VK_DOWN)) nav |= 0x0040;
		if (key(VK_LEFT)) nav |= 0x0080;
		if (key(VK_RETURN)) nav |= 0x4000;
		if (key(VK_BACK)) nav |= 0x2000;
		if (key(VK_PRIOR)) nav |= 0x0400;
		if (key(VK_NEXT)) nav |= 0x0800;
		if (key(VK_HOME)) nav |= 0x0100;
		if (key(VK_END)) nav |= 0x0200;
		if (key(VK_INSERT)) nav |= 0x8000;
		if (key(VK_DELETE)) nav |= 0x1000;
		if (key(VK_F2)) nav |= 0x0002; /* L3 */
		int toggle = key(VK_F4) && !key(VK_MENU);
		if (nav || toggle) {
			typedef SYSV uint32_t (*ComboButton)(int);
			ComboButton button = (ComboButton)(MENU_BASE + 0x9cac3);
			uint32_t combo = button(0) | button(1);
			const uint16_t* masks = (const uint16_t*)(MENU_BASE + 0x1022ae);
			const uint32_t* saved = (const uint32_t*)(MENU_BASE + 0x1847b0);
			uint32_t prior = saved[0] < 7 && saved[1] < 5 ? masks[5 + saved[0]] | masks[saved[1]] : combo;
			b = menu_buttons(b, nav, *(uint32_t*)(MENU_BASE + L.open), toggle, combo, prior);
		}
	}
	/* The first open loads the HUD blur surface. Doing that while the world is still appearing (load screen,
	 * camera cut right after it) hangs the GPU (Xid 109). Hold the first open until play has run for 5 s. */
	static int opened;
	static ULONGLONG live_since;
	if (!opened) {
		if (*(volatile uint32_t*)(MENU_BASE + L.open)) opened = 1;
		else if (*(volatile uint32_t*)(MENU_BASE + 0x11a360)) live_since = 0;
		else if (!live_since) live_since = GetTickCount64();
		if (!opened && (!live_since || GetTickCount64() - live_since < 5000)) {
			typedef SYSV uint32_t (*ComboButton)(int);
			ComboButton button = (ComboButton)(MENU_BASE + 0x9cac3);
			uint32_t combo = button(0) | button(1);
			if ((b & combo) == combo) b &= ~combo;
		}
	}
	memset(pad, 0, 0x60);
	memcpy(pad, &b, 4);
	pad[4] = lx, pad[5] = ly, pad[6] = rx, pad[7] = ry, pad[8] = l2, pad[9] = r2;
	pad[0x4c] = 1; /* connected */
	return 0;
}

/* ---- calls into the menu (SysV) ----------------------------------------------------------------------------- */

typedef SYSV int (*PadHook)(int, void*);
typedef SYSV void (*AcqHook)(intptr_t);
typedef SYSV void (*Entry)(void);
static Entry g_entry_stub;

static volatile LONG g_busy;
static LARGE_INTEGER g_freq, g_last;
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
		MEMORY_BASIC_INFORMATION m;
		uintptr_t p = view->base + bytes;
		if (!VirtualQuery((void*)p, &m, sizeof(m)) || m.State != MEM_COMMIT ||
		    (m.Protect & (PAGE_NOACCESS | PAGE_GUARD))) break;
		size_t span = m.RegionSize - (p - (uintptr_t)m.BaseAddress);
		if (!span) break;
		bytes += span;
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


void pc_script_tick(void)
{
	if (InterlockedCompareExchange(&g_busy, 1, 0)) return;
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	/* one menu frame per >= 14 ms of PLAYER_PED_ID calls */
	if ((now.QuadPart - g_last.QuadPart) * 1000 >= g_freq.QuadPart * 14) {
		g_last = now;
		refresh_pools();
		refresh_catalog();
		uint8_t pad[0x80];
		{ /* button names follow the device the game shows prompts for (LarpCity: the last one used) */
			uint64_t group = 0, using_kbm = 0;
			NativeContext ctx = {&group, &using_kbm, 1};
			((NativeHandler)(g_game + 0x4BD2520))(&ctx); /* IS_USING_KEYBOARD_AND_MOUSE */
			g_key_prompts = (uint32_t)using_kbm != 0;
		}
		((PadHook)(MENU_BASE + L.ours[0]))(1, pad);
		g_entry_stub();
		++g_ticks;
	}
	InterlockedExchange(&g_busy, 0);
}

/* ---- HUD movie (see pc.c): the PS5 loader's find_hud test on what OnAcquire and the HUD list show ---------- */

static int readable(uintptr_t p, size_t n)
{
	MEMORY_BASIC_INFORMATION m;
	if (p < 0x10000 || !VirtualQuery((void*)p, &m, sizeof(m)) || m.State != MEM_COMMIT) return 0;
	if (m.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return 0;
	return p + n <= (uintptr_t)m.BaseAddress + m.RegionSize;
}
static uintptr_t rd(uintptr_t p) { return readable(p, 8) ? *(uintptr_t*)p : 0; }
static uint64_t g_cf_guard;

static uintptr_t pc_lookup_table(uintptr_t token, uint32_t hash)
{
	typedef uintptr_t (*Lookup)(uintptr_t, uint32_t);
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
		typedef void (*LockOp)(uintptr_t);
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

static void pc_enter(uintptr_t addr) { pc_sync(addr, 1); }
static void pc_leave(uintptr_t addr) { pc_sync(addr, 0); }

static void pc_release(uintptr_t p)
{
	typedef void (*Release)(uintptr_t);
	if (!p) return;
	if (p - g_low < LOW_SIZE || p - g_zero < ZERO_SIZE ||
	    p - CTRL_BASE < CAVE_BASE + 0x100000 - CTRL_BASE || !readable(p, 1)) {
		LOG("rejected invalid title free %p", (void*)p);
		return;
	}
	((Release)(g_game + 0x4D9C150))(p);
}

static int pc_category(uintptr_t context, uint32_t id)
{
	(void)context;
	return accepts_category(id);
}

static uint8_t pc_request_slot(uint32_t handle, uint8_t mode)
{
	typedef uint8_t (*Request)(uint32_t, uint8_t, void*, void*);
	_Alignas(32) uint8_t callbacks[2][32] = {0};
	return ((Request)(g_game + 0x27993D0))(handle, mode, callbacks[0], callbacks[1]);
}

static void pc_inventory_request(uint32_t* out, uintptr_t inventory, void* request, void* callback)
{
	typedef void (*Submit)(uintptr_t, uint32_t*, void*, void*);
	if (!out) return;
	*out = *(uint32_t*)(g_game + X_INVALID_TRANSACTION);
	if (inventory && request && callback)
		((Submit)(g_game + 0x2EE4C60))(inventory, out, request, callback);
}

static uintptr_t pc_hud(uintptr_t hud, const uint8_t* src, unsigned type, uintptr_t rva)
{
	typedef uintptr_t (*Enqueue)(uintptr_t, const HudMessage*);
	HudMessage message;
	if (!hud || !convert_hud(&message, src, type)) return 0;
	return ((Enqueue)(g_game + rva))(hud, &message);
}

static uintptr_t pc_ticker(uintptr_t h, const uint8_t* p) { return pc_hud(h, p, 12, 0x225CFC0); }
static uintptr_t pc_help(uintptr_t h, const uint8_t* p) { return pc_hud(h, p, 4, 0x225CB60); }
static uintptr_t pc_center(uintptr_t h, const uint8_t* p) { return pc_hud(h, p, 1, 0x225C6F0); }
static uintptr_t pc_update(uintptr_t h, const uint8_t* p) { return pc_hud(h, p, 3, 0x225C8C0); }

static uintptr_t pc_transaction(uintptr_t inventory, uint32_t flags, uint32_t reason, uint8_t mode)
{
	typedef uintptr_t (*Create)(uintptr_t, uint32_t, uint8_t, uint32_t);
	return ((Create)(g_game + 0x2EC2410))(inventory, reason, mode, flags);
}

static void pc_delete_transaction(uintptr_t tx)
{
	typedef void (*Destroy)(uintptr_t, int);
	((Destroy)(g_game + 0xBFE4E0))(tx, 1);
}

static uint32_t pc_use_action(uintptr_t ped, uint32_t hash)
{
	typedef void (*Resolve)(uint32_t*, uintptr_t, uint32_t);
	uint32_t action = 0;
	if (ped && rd(g_game + 0x9DF78E0))
		((Resolve)(g_game + 0x24B7410))(&action, ped, hash);
	return action;
}

static uintptr_t pc_first_component(uint32_t handle)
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

static void pc_refresh_focus(uint32_t handle)
{
	typedef uintptr_t (*Component)(uint32_t);
	typedef void (*Refresh)(uintptr_t);
	uintptr_t component = ((Component)(g_game + 0x5049640))(handle);
	uintptr_t state = component ? rd(component + 32) : 0;
	uintptr_t meter = state ? rd(state + 104) : 0;
	if (meter) ((Refresh)(g_game + 0x186A7B0))(meter);
}

/* The thunk moves the full low qword for each XMM input. On Win64
 * the two float pairs become a pointer to a single rectangle. */
static void* pc_build_image(void* manager, void* image, uint32_t hash, uint32_t flags,
                      uint32_t mask, void* owner, uint64_t origin, uint64_t size)
{
	typedef void* (*Build)(void*, void*, uint32_t, uint32_t, uint32_t, void*, const void*);
	_Alignas(16) uint64_t rect[2] = {origin, size};
	return ((Build)(g_game + 0x4036F20))(manager, image, hash, flags, mask, owner, rect);
}

static uintptr_t pc_property(void* component, uint64_t key, uint32_t owner, uint32_t flags, uint64_t value)
{
	typedef uintptr_t (*Set)(void*, uint64_t, const uint64_t*, uint32_t, uint32_t);
	_Alignas(16) uint64_t packed[2] = {value, 0};
	return ((Set)(g_game + 0x5299A50))(component, key, packed, flags, owner);
}

static uintptr_t pc_filter(uintptr_t inventory, const uint32_t* key, uint32_t first, uint32_t second)
{
	typedef uintptr_t (*Find)(uintptr_t, const uint32_t*, const uint32_t*, const uint32_t*);
	return ((Find)(g_game + 0x1AEEB20))(inventory, key, &first, &second);
}

static uintptr_t pc_set_state(uint32_t capacity, void* buckets, uint8_t* state)
{
	typedef uintptr_t (*Set)(uint32_t, void*, uint32_t, uint8_t*);
	return ((Set)(g_game + 0xA00FB0))(capacity, buckets, 0x4DCE2F16, state);
}

/* ---- text entry: the menu asks for typed text (PS5 system keyboard). The game window's keys go to
 * entry_proc while it is open, and pc_overlay draws the box with the menu's own GFx text fields. */
static TextEntry g_entry;
static CRITICAL_SECTION g_entry_lock;
static volatile LONG g_entry_open;
static HWND g_entry_window;
static WNDPROC g_entry_prior;

static void entry_close(int result)
{
	char* out = (char*)(g_low + ENTRY_OUTPUT);
	if (result == 1) entry_utf8(g_entry.text, out, ENTRY_LIMIT + 1, 0);
	else out[0] = 0;
	InterlockedExchange(&g_entry_open, 0);
	InterlockedExchange(&g_entry_quiet, 1);
	InterlockedExchange((volatile LONG*)(g_low + ENTRY_STATUS), result);
}

static void entry_paste(void)
{
	if (!OpenClipboard(g_entry_window)) return;
	HANDLE h = GetClipboardData(CF_UNICODETEXT);
	const WCHAR* t = h ? GlobalLock(h) : NULL;
	for (unsigned i = 0; t && t[i] && t[i] != '\r' && t[i] != '\n'; ++i) entry_char(&g_entry, t[i]);
	if (t) GlobalUnlock(h);
	CloseClipboard();
}

static LRESULT CALLBACK entry_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	WNDPROC prior = g_entry_prior;
	if (!g_entry_open) {
		if (GetWindowLongPtrW(w, GWLP_WNDPROC) == (LONG_PTR)entry_proc) SetWindowLongPtrW(w, GWLP_WNDPROC, (LONG_PTR)prior);
		return CallWindowProcW(prior, w, msg, wp, lp);
	}
	if (msg == WM_CHAR || msg == WM_SYSCHAR || msg == WM_DEADCHAR) return 0;
	if (msg != WM_KEYDOWN) return CallWindowProcW(prior, w, msg, wp, lp);
	int result = 0;
	EnterCriticalSection(&g_entry_lock);
	if (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_BACK) result = entry_char(&g_entry, wp == VK_RETURN ? ENTRY_ENTER : wp == VK_ESCAPE ? ENTRY_ESC : ENTRY_BACK);
	else if (wp == 'V' && GetKeyState(VK_CONTROL) < 0) entry_paste();
	else {
		BYTE keys[256];
		WCHAR typed[4];
		int n = GetKeyboardState(keys) ? ToUnicode((UINT)wp, (lp >> 16) & 0xff, keys, typed, 4, 0) : 0;
		for (int i = 0; i < n; ++i) entry_char(&g_entry, typed[i]);
	}
	if (result) entry_close(result);
	LeaveCriticalSection(&g_entry_lock);
	return 0;
}

static void pc_text_entry(const uint8_t* request)
{
	volatile LONG* status = (volatile LONG*)(g_low + ENTRY_STATUS);
	if (!request || !*status || g_entry_open) return;
	HWND w = GetForegroundWindow();
	DWORD pid = 0;
	GetWindowThreadProcessId(w, &pid);
	if (pid != GetCurrentProcessId()) {
		InterlockedExchange(status, 3);
		return;
	}
	EnterCriticalSection(&g_entry_lock);
	entry_start(&g_entry, *(const uint16_t* const*)(request + 8), *(const uint16_t* const*)(request + 24),
	            *(const uint32_t*)(request + 32));
	LeaveCriticalSection(&g_entry_lock);
	InterlockedExchange(status, 0);
	InterlockedExchange(&g_entry_open, 1);
	if (GetWindowLongPtrW(w, GWLP_WNDPROC) != (LONG_PTR)entry_proc) {
		g_entry_window = w;
		g_entry_prior = (WNDPROC)SetWindowLongPtrW(w, GWLP_WNDPROC, (LONG_PTR)entry_proc);
	}
}

/* GFx values are 48 bytes. The menu keeps its stage root at CTRL+0x1018 and a scratch value at CTRL+0x10a8.
 * The stage is 3840 x 2160. */
enum { OV_DIM, OV_CARD, OV_MASK, OV_TITLE, OV_TEXT, OV_HINT, OV_N };
typedef SYSV int (*GfxCreate)(uintptr_t, void*, const char*, uint64_t, uint64_t, uint64_t);
typedef SYSV int (*GfxField)(uintptr_t, void*, void*, uintptr_t);
typedef SYSV int (*GfxSet)(uintptr_t, void*, const char*, uint64_t, uint64_t);
typedef SYSV int (*GfxObj)(uintptr_t, void*, const char*, void*);
typedef SYSV int (*GfxCall)(uintptr_t, void*, const char*, void*, uint64_t);
typedef SYSV uint32_t (*ThemeColor)(uint64_t);
typedef SYSV uint8_t* (*Theme)(void);

static uint64_t num(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }

/* graphics.<method>(numbers...) */
static void gfx_draw(uintptr_t movie, void* g, const char* method, int n, ...)
{
	_Alignas(16) uint8_t v[6][48];
	va_list a;
	va_start(a, n);
	for (int i = 0; i < n; ++i) {
		memset(v[i], 0xff, 16), memset(v[i] + 16, 0, 32);
		*(uint32_t*)(v[i] + 24) = 5;
		*(uint64_t*)(v[i] + 32) = num(va_arg(a, double));
	}
	va_end(a);
	((GfxCall)(MENU_BASE + 0xadc32))(movie, g, method, v, n);
}

static uint32_t mix(uint32_t a, uint32_t b, double t)
{
	uint32_t r = 0;
	for (int s = 0; s < 24; s += 8) r |= (uint32_t)((a >> s & 0xff) * (1 - t) + (b >> s & 0xff) * t + 0.5) << s;
	return r;
}

enum { OV_W = 1360, OV_H = 400, OV_HEAD = 116, OV_X = (3840 - OV_W) / 2, OV_Y = (2160 - OV_H) / 2 };
enum { OV_BX = OV_X + 44, OV_BY = OV_Y + OV_HEAD + 44, OV_BW = OV_W - 88, OV_BH = 124 };

/* Shapes for the dimmed screen, the card (clipped to rounded corners by the mask) and the input box. */
static int overlay_make(uintptr_t movie, uint8_t (*obj)[48], uint32_t accent, uint32_t deep)
{
	GfxCreate create = (GfxCreate)(uintptr_t)*(uint32_t*)(MENU_BASE + 0xb4664); /* the menu's own thunk */
	GfxObj get = (GfxObj)(MENU_BASE + 0xae848);
	void* root = (void*)(CTRL_BASE + 0x1018);
	_Alignas(16) uint8_t g[48];
	for (int i = 0; i < OV_N; ++i) {
		if (i >= OV_TITLE) {
			if (!((GfxField)(MENU_BASE + 0xb4644))(movie, root, obj[i], CTRL_BASE + 0x10a8)) return 0;
			continue;
		}
		memcpy(obj[i], (void*)(MENU_BASE + 0xd3ea0), 32), memset(obj[i] + 32, 0, 16);
		if (!create(movie, obj[i], "flash.display.Shape", 0, 0, 0) || !get(movie, obj[i], "graphics", g)) return 0;
		((GfxCall)(MENU_BASE + 0xadc32))(movie, root, "addChild", obj[i], 1);
		if (i == OV_DIM) {
			gfx_draw(movie, g, "beginFill", 2, 0.0, 0.5);
			gfx_draw(movie, g, "drawRect", 4, 0.0, 0.0, 3840.0, 2160.0);
		} else if (i == OV_MASK) {
			gfx_draw(movie, g, "beginFill", 2, 0.0, 1.0);
			gfx_draw(movie, g, "drawRoundRect", 6, (double)OV_X, (double)OV_Y, (double)OV_W, (double)OV_H, 56.0, 56.0);
		} else {
			gfx_draw(movie, g, "beginFill", 2, (double)0x0e0e14, 0.97);
			gfx_draw(movie, g, "drawRect", 4, (double)OV_X, (double)OV_Y, (double)OV_W, (double)OV_H);
			gfx_draw(movie, g, "endFill", 0);
			for (int s = 0; s < 64; ++s) { /* header: the menu's gradient, light to deep */
				gfx_draw(movie, g, "beginFill", 2, (double)mix(accent, deep, s / 63.0), 1.0);
				gfx_draw(movie, g, "drawRect", 4, OV_X + s * (OV_W / 64.0), (double)OV_Y, OV_W / 64.0 + 1, (double)OV_HEAD);
				gfx_draw(movie, g, "endFill", 0);
			}
			gfx_draw(movie, g, "lineStyle", 3, 3.0, (double)accent, 1.0);
			gfx_draw(movie, g, "beginFill", 2, (double)0x1a1a24, 1.0);
			gfx_draw(movie, g, "drawRoundRect", 6, (double)OV_BX, (double)OV_BY, (double)OV_BW, (double)OV_BH, 36.0, 36.0);
		}
		gfx_draw(movie, g, "endFill", 0);
	}
	((GfxObj)(MENU_BASE + 0xae8ae))(movie, obj[OV_CARD], "mask", obj[OV_MASK]);
	return 1;
}

static SYSV void pc_overlay(uintptr_t view)
{
	static _Alignas(16) uint8_t obj[OV_N][48];
	static uintptr_t movie_of;
	static int made, shown;
	static char shown_text[1600];
	GfxSet set = (GfxSet)(MENU_BASE + 0xaf8b8);
	if (!g_entry_open && !shown) return;
	uintptr_t state = rd(view + 192), movie = state ? rd(state + 24) : 0;
	if (!movie || *(uint64_t*)(CTRL_BASE + 0x1000) != 0x5546584647584647ull || *(uintptr_t*)(CTRL_BASE + 0x1008) != view)
		return;
	if (movie != movie_of) movie_of = movie, made = shown = 0, shown_text[0] = 0;
	ThemeColor color = (ThemeColor)(MENU_BASE + 0x84a01);
	uint32_t accent = color(0), deep = color(1);
	if (!made) {
		if (!overlay_make(movie, obj, accent, deep)) {
			if (g_entry_open) LOG("text entry: cannot make the overlay");
			return;
		}
		made = 1;
	}
	if (!g_entry_open) {
		for (int i = 0; i < OV_N; ++i) set(movie, obj[i], "visible", 2, 0);
		shown = 0, shown_text[0] = 0;
		return;
	}
	static const double field[3][4] = {{OV_X + 48, OV_Y + 30, OV_W - 96, 70},
	                                   {OV_BX + 30, OV_BY + 26, OV_BW - 60, 80},
	                                   {OV_X + 44, OV_BY + OV_BH + 34, OV_W - 88, 50}};
	for (int i = 0; i < 3; ++i) {
		void* f = obj[OV_TITLE + i];
		set(movie, f, "x", 5, num(field[i][0])), set(movie, f, "y", 5, num(field[i][1]));
		set(movie, f, "width", 5, num(field[i][2])), set(movie, f, "height", 5, num(field[i][3]));
	}
	unsigned font = *(uint32_t*)(((Theme)(MENU_BASE + 0x84b04))() + 16);
	char title[200], typed[48 * 6 + 1], html[1600];
	EnterCriticalSection(&g_entry_lock);
	entry_utf8(g_entry.title[0] ? g_entry.title : (const uint16_t*)L"Leonida", title, sizeof(title), 1);
	unsigned from = g_entry.len > 40 ? g_entry.len - 40 : 0; /* ponytail: the tail is what fits */
	entry_utf8(g_entry.text + from, typed, sizeof(typed), 1);
	LeaveCriticalSection(&g_entry_lock);
	int caret = GetTickCount64() / 530 % 2 == 0;
	snprintf(html, sizeof(html),
	         "<font face=\"$font%u\" size=\"46\" color=\"#FFFFFF\">%s</font>\x1f"
	         "<font face=\"$font%u\" size=\"54\" color=\"#FFFFFF\">%s<font color=\"#%06X\">|</font>%s</font>\x1f"
	         "<p align=\"center\"><font face=\"$font%u\" size=\"30\" color=\"#8A8A96\"><font color=\"#FFFFFF\">ENTER</font>"
	         "  confirm          <font color=\"#FFFFFF\">ESC</font>  cancel          "
	         "<font color=\"#FFFFFF\">CTRL+V</font>  paste</font></p>",
	         font, title, font, typed, caret ? accent : 0x1a1a24,
	         typed[0] ? "" : "<font color=\"#5C5C68\"> start typing</font>", font);
	if (strcmp(html, shown_text)) {
		strcpy(shown_text, html);
		char* part = html;
		for (int i = 0; i < 3; ++i) {
			char* next = strchr(part, '\x1f');
			if (next) *next++ = 0;
			set(movie, obj[OV_TITLE + i], "htmlText", 6, (uint64_t)part);
			part = next;
		}
	}
	GfxCall call = (GfxCall)(MENU_BASE + 0xadc32);
	for (int i = 0; i < OV_N; ++i) {
		call(movie, (void*)(CTRL_BASE + 0x1018), "addChild", obj[i], 1); /* above the menu */
		set(movie, obj[i], "visible", 2, 1);
	}
	shown = 1;
}

static void pc_draw(const void* request)
{
	typedef void (*Draw)(const void*);
	/* Xbox copies a full vector through +111. PS5 stops at +107. */
	_Alignas(32) uint8_t aligned[112] = {0};
	memcpy(aligned, request, 108);
	((Draw)(g_game + 0x39FF910))(aligned);
}

static void pc_grant(uint32_t* out, void* inventory, uint32_t hash, int64_t amount, uint32_t reason, uint8_t flags)
{
	grant_item((ItemGrant)(g_game + 0x11FC930), *(uint32_t*)(g_game + X_INVALID_TRANSACTION),
	           out, inventory, hash, amount, reason, flags);
}

static void pc_payment(uint32_t* out, void* inventory, const void* request, uint8_t flags)
{
	submit_payment((Payment)(g_game + 0x1BDFAB0), *(uint32_t*)(g_game + X_INVALID_TRANSACTION),
	               out, inventory, request, flags);
}

static int pc_item_count(uintptr_t component, uint32_t hash)
{
	typedef int (*Count)(uintptr_t, uint32_t);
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

static void pc_acq(intptr_t obj)
{
	if (*(uintptr_t*)(g_block + 0x100) != (uintptr_t)obj) consider((uintptr_t)obj);
	/* Hundreds of movie acquisitions per script frame while streaming.
	 * Until the first live frame the script pad poll can be seconds apart. */
	if (*(uint32_t*)(MENU_BASE + 0x11a360) & 0x0c)
		*(uint32_t*)(MENU_BASE + 0x11a3f4) = 0;
	((AcqHook)(MENU_BASE + L.ours[2]))(obj);
}

/* The normal img:// handler expects a TXD. Leonida also asks for the
 * engine's live HUD blur surface by name, with no dictionary. Use the
 * title's special-image path, with the Xbox manager and rect ABI. */
typedef void* (*ImageLoader)(void* self, void* request, const uintptr_t* url);
typedef void* (*SpecialImage)(void* manager, uint32_t hash, uint32_t flags, const float* rect);

static void* pc_image(void* self, void* request, const uintptr_t* url)
{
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
static const char* pc_label(void* context, uint32_t hash)
{
	typedef const char* (*Lookup)(void*, uint32_t, int);
	return ((Lookup)(g_game + 0xB85CF0))(context, hash, 1);
}

typedef int (*CreateVehicle)(VehicleRequest*, const void*, int32_t*);

static int pc_create_vehicle(const uint8_t* src, const void* callbacks, int32_t* status)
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
static void pc_model(ModelDesc* out, uint64_t model, uint32_t key)
{
	typedef const ModelVariants* (*Variants)(uint64_t);
	typedef void (*MakeDesc)(ModelDesc*, uint64_t, uint32_t);
	if (!key) {
		const ModelVariants* variants = ((Variants)(g_game + 0xFB4C70))(model);
		if (variants && variants->count && variants->entries) key = variants->entries[0];
	}
	if (key) ((MakeDesc)(g_game + 0x27946F0))(out, model, key);
	else *out = (ModelDesc){.flags = 0xff030025};
}

static uintptr_t pc_request_model(ModelDesc* desc, unsigned mode, void* request)
{
	typedef uintptr_t (*Request)(ModelDesc*, unsigned, void*, void*, void*);
	_Alignas(32) uint8_t callbacks[64] = {0};
	uintptr_t ticket = ((Request)(g_game + 0x7A0F00))(desc, mode, request, callbacks, callbacks + 32);
	return ticket;
}

/* Object request fields match through the variant at +176. The menu
 * supplies four empty 32-byte callback descriptors on the SysV stack.
 * The Win64 submitter takes pointers to four separate descriptors. */
static int pc_object(void* queue, const void* request, uint16_t flags, const void* owner, void* result)
{
	typedef int (*Submit)(void*, const void*, uint16_t, const void*, void*, void*, void*, void*, void*);
	_Alignas(32) uint8_t callbacks[4][32] = {0};
	int id = ((Submit)(g_game + 0x12772B0))(queue, request, flags, owner, result,
	                                      callbacks[0], callbacks[1], callbacks[2], callbacks[3]);
	return id;
}

static void pc_wanted(NativeContext* ctx)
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
	int status = read_range(&req, g_files, g_file_size, MENU_BASE + 0x110000, g_menu_end);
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
static int menu_buffer(uint64_t p, uint32_t n)
{
	if (p < 0x10000 || p + n < p) return 0;
	for (uint64_t a = p, end = p + n; a < end;) {
		MEMORY_BASIC_INFORMATION m;
		if (!VirtualQuery((void*)(uintptr_t)a, &m, sizeof(m)) || m.State != MEM_COMMIT ||
		    !(m.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY)) ||
		    (m.Protect & PAGE_GUARD))
			return 0;
		a = (uint64_t)(uintptr_t)m.BaseAddress + m.RegionSize;
	}
	return 1;
}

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
		MEMORY_BASIC_INFORMATION m = {0};
		VirtualQuery((void*)(uintptr_t)r->ptr, &m, sizeof(m));
		LOG("helper: op %u buffer %llx cap %u refused (first %08x, region %p+%llx state %lx protect %lx type %lx)", r->op,
		    (unsigned long long)r->ptr, r->cap, menu_buffer(r->ptr, 4) ? *(uint32_t*)buf : 0, m.BaseAddress, (unsigned long long)m.RegionSize, m.State, m.Protect, m.Type);
		return FS_EINVAL;
	}
	int line = 0, col = 0;
	if (r->op == 5) {
		static uint8_t out[0x20000];
		unsigned dropped;
		if (r->cap > 0x20000) return FS_EINVAL;
		int s = lg_build(out, r->cap, len, &line, &col, &dropped);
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

static DWORD WINAPI helper(void* unused)
{
	(void)unused;
	volatile uint8_t* box = g_zeros + 0xfca0;
	for (;; Sleep(1)) {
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
}


/* ---- crash report: faults in the menu, its caves and thunks, this DLL, or the title when called from them ---- */

static uintptr_t g_dll_base, g_dll_end;

static const char* where(uintptr_t a, uintptr_t* off)
{
	if (a - MENU_BASE < g_menu_end - MENU_BASE) return *off = a - MENU_BASE, "menu";
	if (a - CAVE_BASE < 0x100000) return *off = a - CAVE_BASE, "cave";
	if (g_low && a - g_low < LOW_SIZE) return *off = a - g_low, "low";
	if (a - g_dll_base < g_dll_end - g_dll_base) return *off = a - g_dll_base, "dll";
	if (g_game && a - g_game < 0xC000000) return *off = a - g_game, "title";
	return *off = a, "?";
}

static LONG WINAPI crash_report(EXCEPTION_POINTERS* e)
{
	static volatile LONG reports;
	DWORD code = e->ExceptionRecord->ExceptionCode;
	if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_PRIV_INSTRUCTION &&
	    code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_STACK_OVERFLOW && code != EXCEPTION_ARRAY_BOUNDS_EXCEEDED)
		return EXCEPTION_CONTINUE_SEARCH;
	CONTEXT* c = e->ContextRecord;
	uintptr_t off, rip = c->Rip;
	const char* in = where(rip, &off);
	char frames[400] = "";
	size_t n = 0;
	int ours = strcmp(in, "title") && strcmp(in, "?");
	uintptr_t* sp = (uintptr_t*)c->Rsp;
	for (int i = 0; i < 512 && n < sizeof(frames) - 40 && readable((uintptr_t)(sp + i), 8); ++i) {
		uintptr_t o;
		const char* w = where(sp[i], &o);
		if (!strcmp(w, "menu") || !strcmp(w, "cave") || !strcmp(w, "low") || !strcmp(w, "dll")) {
			n += (size_t)snprintf(frames + n, sizeof(frames) - n, " %s+%llx", w, (unsigned long long)o);
			ours = 1;
		}
	}
	if (!ours || InterlockedIncrement(&reports) > 20) return EXCEPTION_CONTINUE_SEARCH;
	uintptr_t fault = code == EXCEPTION_ACCESS_VIOLATION ? e->ExceptionRecord->ExceptionInformation[1] : 0;
	LOG("CRASH %08lx at %s+%llx (fault addr %p) rax %llx rcx %llx rdx %llx rsi %llx rdi %llx r8 %llx; stack:%s",
	    code, in, (unsigned long long)off, (void*)fault, c->Rax, c->Rcx, c->Rdx, c->Rsi, c->Rdi, c->R8, frames);
	return EXCEPTION_CONTINUE_SEARCH;
}


/* ---- hang report: when the script tick stops, log where every thread of the process is ------------------- */

static void dump_threads(const char* why)
{
	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	if (snap == INVALID_HANDLE_VALUE) return;
	THREADENTRY32 te = {.dwSize = sizeof(te)};
	DWORD self = GetCurrentThreadId(), pid = GetCurrentProcessId();
	LOG("HANG %s: threads of the process", why);
	for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
		if (te.th32OwnerProcessID != pid || te.th32ThreadID == self) continue;
		HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
		if (!t) continue;
		if (SuspendThread(t) != (DWORD)-1) {
			CONTEXT c = {.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER};
			if (GetThreadContext(t, &c)) {
				uintptr_t off;
				const char* in = where(c.Rip, &off);
				char frames[300] = "";
				size_t n = 0;
				uintptr_t* sp = (uintptr_t*)c.Rsp;
				for (int i = 0; i < 1024 && n < sizeof(frames) - 40 && readable((uintptr_t)(sp + i), 8); ++i) {
					uintptr_t o;
					const char* w = where(sp[i], &o);
					if (strcmp(w, "?") && strcmp(w, "title"))
						n += (size_t)snprintf(frames + n, sizeof(frames) - n, " %s+%llx", w, (unsigned long long)o);
				}
				if (strcmp(in, "?") || n)
					LOG("  thread %lu at %s+%llx rcx %llx rdx %llx;%s", te.th32ThreadID, in, (unsigned long long)off,
					    c.Rcx, c.Rdx, frames);
			}
			ResumeThread(t);
		}
		CloseHandle(t);
	}
	CloseHandle(snap);
}

static DWORD WINAPI watchdog(void* unused)
{
	(void)unused;
	uint64_t last = 0, reported = 0;
	for (;; Sleep(4000)) {
		uint64_t now = g_ticks;
		if (now > 900 && now == last && reported != now) {
			dump_threads("script tick stopped for 4 s");
			reported = now;
		}
		last = now;
	}
}


/* ---- install ------------------------------------------------------------------------------------------------ */

static int patch(void* at, const void* bytes, size_t n)
{
	DWORD old;
	if (!VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old)) return 0;
	memcpy(at, bytes, n);
	VirtualProtect(at, n, old, &old);
	FlushInstructionCache(GetCurrentProcess(), at, n);
	return 1;
}

static void* alloc_at(uintptr_t a, size_t n) { return VirtualAlloc((void*)a, n, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE); }


/* ---- button names: the menu writes ~INPUT_SCRIPT_x~ glyph tokens. On the keyboard larp draws its own key
 * bindings for them, which are not the keys this port reads. Write this port's key names instead. */

typedef SYSV char* (*ButtonText)(char*, char*, const char*);
static ButtonText g_button_text;

/* The start notice is the first caller: add the port credit under the menu's own lines. */
static SYSV char* pc_open_combo(char* dst, char* end)
{
	static int noticed;
	const uint32_t* combo = (const uint32_t*)(MENU_BASE + 0x13ee74);
	XState x;
	PsState ps;
	int xbox = g_xinput && g_xinput(0, &x) == 0;
	int sony = !xbox && ps_read(&ps);
	char* r = open_key(dst, end);
	if (sony || xbox || noticed) {
		char chord[64];
		int n = snprintf(chord, sizeof(chord), " / %s + %s", pad_combo_name(combo[1], 1, sony),
		                 pad_combo_name(combo[0], 0, sony));
		if (n > 0 && (size_t)n < sizeof(chord) && end - r > n) memcpy(r, chord, n + 1), r += n;
	}
	if (!noticed) {
		static const char credit[] = "~n~~COLOR_GREY~PC port by wiktorekdev~s~";
		if (end - r >= (ptrdiff_t)sizeof(credit)) memcpy(r, credit, sizeof(credit)), r += sizeof(credit) - 1;
		noticed = 1;
	}
	return r;
}

static SYSV char* pc_button_text(char* dst, char* end, const char* src)
{
	char* r = g_button_text(dst, end, src);
	return g_key_prompts ? key_names(dst, r) : r;
}

/* Entry hook for a SysV function starting with push rbp; mov rbp, rsp; push r15; push r14 (8 bytes). */
static void* hook_menu(uint64_t rva, void* fn, uint8_t* stub)
{
	static const uint8_t prologue[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56};
	uint8_t* at = (uint8_t*)(MENU_BASE + rva);
	if (memcmp(at, prologue, sizeof(prologue))) {
		LOG("button names: unexpected code at menu+%llx", (unsigned long long)rva);
		return NULL;
	}
	uint8_t* tramp = stub + 16;
	memcpy(stub, "\xff\x25\0\0\0\0", 6), memcpy(stub + 6, &fn, 8);
	memcpy(tramp, prologue, 8);
	uint64_t back = (uint64_t)(at + 8);
	memcpy(tramp + 8, "\xff\x25\0\0\0\0", 6), memcpy(tramp + 14, &back, 8);
	int32_t rel = (int32_t)((intptr_t)stub - (intptr_t)(at + 5));
	uint8_t jmp[8] = {0xe9, 0, 0, 0, 0, 0x90, 0x90, 0x90};
	memcpy(jmp + 1, &rel, 4);
	if (!patch(at, jmp, sizeof(jmp))) return NULL;
	return tramp;
}

static uint8_t* alloc_near(uintptr_t target, size_t n)
{
	for (uintptr_t a = (target & ~0xffffull) - 0x10000; a > target - 0x70000000; a -= 0x10000) {
		void* p = alloc_at(a, n);
		if (p) return p;
	}
	return NULL;
}

static HMODULE find_title(void)
{
	HMODULE found = NULL;
	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
	if (snap == INVALID_HANDLE_VALUE) return NULL;
	MODULEENTRY32W me = {.dwSize = sizeof(me)};
	for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me))
		if (_wcsnicmp(me.szModule, L"larp-image-", 11) == 0) {
			found = me.hModule;
			break;
		}
	CloseHandle(snap);
	return found;
}

/* Maps menu.so at MENU_BASE and applies patch.bin. Returns 0 on failure. */
static int map_menu(void)
{
	size_t n, pn;
	uint8_t* f = read_file("menu.so", &n);
	uint8_t* pb = read_file("patch.bin", &pn);
	if (!f || !pb || pn < 148 || memcmp(pb, "LPC7", 4)) {
		LOG("leonida-v06\\menu.so or patch.bin missing or incompatible, rebuild with LEONIDA_ELF");
		return 0;
	}
	uint64_t phoff = *(uint64_t*)(f + 32);
	uint16_t phnum = *(uint16_t*)(f + 56);
	uint64_t top = 0, dyn = 0;
	for (int i = 0; i < phnum; ++i) {
		uint32_t* ph = (uint32_t*)(f + phoff + 56 * i);
		uint64_t vaddr = *(uint64_t*)(ph + 4), memsz = *(uint64_t*)(ph + 10);
		if (ph[0] == 1 && vaddr + memsz > top) top = vaddr + memsz;
		if (ph[0] == 2) dyn = vaddr;
	}
	size_t span = (top + 0xffff) & ~0xffffull;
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
	uint8_t* cave = alloc_at(CAVE_BASE, (ncave + 0xfff) & ~0xfffu);
	/* the low block must sit below 4 GiB (mov r32, imm32) and above 0x400000 (native constants are thunk - 0x400000) */
	MEMORY_BASIC_INFORMATION m;
	for (uintptr_t a = 0x1000000; !g_low && a < 0xfff00000 && VirtualQuery((void*)a, &m, sizeof(m)); a = (uintptr_t)m.BaseAddress + m.RegionSize) {
		uintptr_t start = ((uintptr_t)m.BaseAddress + 0xffff) & ~0xffffull;
		if (m.State == MEM_FREE && start + LOW_SIZE <= (uintptr_t)m.BaseAddress + m.RegionSize && start + LOW_SIZE < 0xffff0000)
			g_low = (uintptr_t)alloc_at(start, LOW_SIZE);
	}
	if (!g_low) {
		size_t big = 0;
		uintptr_t at = 0;
		for (uintptr_t a = 0x10000; a < 0x100000000 && VirtualQuery((void*)a, &m, sizeof(m)); a = (uintptr_t)m.BaseAddress + m.RegionSize)
			if (m.State == MEM_FREE && m.RegionSize > big) big = m.RegionSize, at = (uintptr_t)m.BaseAddress;
		LOG("no free 0x%x bytes below 4 GiB; largest free region %p + 0x%zx", LOW_SIZE, (void*)at, big);
	}
	g_zero = (uintptr_t)VirtualAlloc(NULL, ZERO_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
	if (!cave || !g_low || !g_zero || nlow > LOW_SIZE) {
		LOG("cannot allocate caves (%p) or low block (%p)", cave, (void*)g_low);
		return 0;
	}
	memcpy(cave, p, ncave), p += ncave;
	for (unsigned i = 0; i < sizeof(mirror_locks) / sizeof(*mirror_locks); ++i)
		InitializeCriticalSection(&mirror_locks[i]);
	InitializeCriticalSection(&g_entry_lock);
	memcpy((void*)g_low, p, nlow), p += nlow;
	*(LONG*)(g_low + ENTRY_STATUS) = 2;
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
	FlushInstructionCache(GetCurrentProcess(), (void*)MENU_BASE, span);
	LOG("menu mapped: %llu relocations, %u patches, cave %u, low %p (%u), %u fixups", (unsigned long long)nrel, npatch,
	    ncave, (void*)g_low, nlow, nreloc);
	return 1;
}

/* Xbox camera director vtable +0x68. The post-update filter in the
 * menu takes the same object using the SysV calling convention. */
static void pc_camera(void* director)
{
	typedef SYSV void (*CameraFilter)(void*);
	((void (*)(void*))(g_game + 0x737b90))(director);
	((CameraFilter)(MENU_BASE + 0x7560b))(director);
}

static DWORD WINAPI install(void* unused)
{
	(void)unused;
	HMODULE title;
	while (!(title = find_title())) Sleep(10);
	g_game = (uintptr_t)title;
	LOG("title at %p", (void*)g_game);
	uintptr_t* slot = (uintptr_t*)(g_game + X_ONACQUIRE_SLOT);
	while (*slot != g_game + X_ONACQUIRE_ORIG) Sleep(100);
	while (!*(volatile uintptr_t*)(g_game + X_HUD_OBJECT)) Sleep(250);
	LOG("game ready");

	if (!alloc_at(CTRL_BASE, CTRL_SIZE) || !map_menu()) return 1;
	static const char* names[4] = {"anims.bin", "data.bin", "spawn.bin", "lhm.bin"};
	for (int i = 0; i < 4; ++i) g_files[i] = read_file(names[i], &g_file_size[i]);

	/* the menu's thread check (fs:-0x180, PS5 TLS) -> always the script thread: we only call it from there */
	static const uint8_t want[] = {0x64, 0x48, 0x8b, 0x1c, 0x25, 0, 0, 0, 0};
	uint8_t* g = (uint8_t*)(MENU_BASE + L.entry + 0x22);
	if (L.guard == L.entry + 0x4a && !memcmp(g, want, sizeof(want))) {
		uint8_t jmp[4] = {0xb0, 0x01, 0xeb, (uint8_t)(L.guard + 0xb - (L.entry + 0x22 + 4))}; /* mov al,1; jmp past setnz */
		memcpy(g, jmp, 4);
	} else
		LOG("warn: thread check not found");

	/* imports */
	*(void**)(MENU_BASE + L.impA) = (void*)imp_gettimeofday;
	*(void**)(MENU_BASE + L.impB) = (void*)imp_utc_to_local;
	void* imps[7] = {imp_open, imp_write, imp_close, imp_mkdir, imp_rename, imp_lseek, imp_read};
	memcpy((void*)(MENU_BASE + L.impTable), imps, sizeof(imps));
	char dir[MAX_PATH];
	snprintf(dir, sizeof(dir), "%sleonida-v06\\data", g_dir);
	_mkdir(dir);
	snprintf(fs_root, sizeof(fs_root), "%sleonida-v06", g_dir);
	fs_mkdirs();

	/* state block, zero region, control page (Kyty Install) */
	g_block = VirtualAlloc(NULL, 0x4000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
	g_zeros = VirtualAlloc(NULL, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
	memcpy(g_block, "BBSMENL2", 8);
	*(uint64_t*)(g_block + 0x10) = 0; /* game base: PS5 base-relative operands were rewritten to absolute */
	*(uint64_t*)(g_block + 0x20) = MENU_BASE;
	*(uint64_t*)(g_block + 0x30) = (uint64_t)pc_pad_read;
	*(uint64_t*)(g_block + 0x38) = g_low + L.acq_orig;
	*(void**)(CTRL_BASE + 0x800) = g_zeros;
	*(uint32_t*)(CTRL_BASE + 0x83c) = 1;
	*(uint32_t*)(g_zeros + 0xfc50) = 0x31464f48u; /* HOF1 */
	*(uint32_t*)(g_zeros + 0xfc78) = 0x314e4148u; /* HAN1 */
	*(uint32_t*)(g_zeros + 0xfca0) = 0x31544448u; /* HDT1 */
	*(void**)(MENU_BASE + L.flag) = g_block;
	CloseHandle(CreateThread(NULL, 0, helper, NULL, 0, NULL));

	XState pad;
	CloseHandle(CreateThread(NULL, 0, ps_reader, NULL, 0, NULL));
	CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
	Sleep(300);
	PsState ps;
	g_key_prompts = !(g_xinput && g_xinput(0, &pad) == 0) && !ps_read(&ps);
	uint8_t* stubs = (uint8_t*)(CTRL_BASE + 0xF0000);
	*(void**)(stubs + 0x100) = (void*)pc_camera;
	hook_menu(0x6352f, (void*)pc_open_combo, stubs);
	g_button_text = (ButtonText)hook_menu(0x6db62, (void*)pc_button_text, stubs + 0x40);
	/* The HUD movie hook draws the menu with sub_4C21C(view): draw the text entry after it, on the same thread. */
	uint8_t* hud = (uint8_t*)(MENU_BASE + 0x46695), *draw = stubs + 0x80;
	if (hud[0] == 0xe8 && hud + 5 + *(int32_t*)(hud + 1) == (uint8_t*)(MENU_BASE + 0x4c21c)) {
		int32_t back = (int32_t)(MENU_BASE + 0x4c21c - (uintptr_t)(draw + 6)), to = (int32_t)((intptr_t)draw - (intptr_t)(hud + 5));
		void* fn = (void*)pc_overlay;
		memcpy(draw, "\x57\xe8\0\0\0\0\x5f\xff\x25\0\0\0\0", 13), memcpy(draw + 2, &back, 4), memcpy(draw + 13, &fn, 8);
		uint8_t call[5] = {0xe8};
		memcpy(call + 1, &to, 4);
		patch(hud, call, 5);
	} else LOG("text entry: unexpected code at menu+46695, no overlay");

	/* hooks: chain slots hold what the menu calls as "original" (SysV) */
	*(uint64_t*)(MENU_BASE + L.chain[0]) = (uint64_t)pc_pad_read;
	*(uint64_t*)(MENU_BASE + L.chain[1]) = 0; /* pc_image handles the Xbox ABI directly */
	*(uint64_t*)(MENU_BASE + L.chain[2]) = g_low + L.acq_orig;
	for (int i = 0; i < 3; ++i) *(uint64_t*)(g_low + LOW_FAKESLOT + 8 * i) = MENU_BASE + L.ours[i]; /* what its watchdog reads */

	/* script entry stub, as the PS5 loader lays it out: the menu reads its page from the return address */
	uint8_t* page = VirtualAlloc(NULL, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
	static const uint8_t stub[] = {0x57, 0xff, 0x15, 0x39, 0, 0, 0, 0x5f, 0xc3}; /* push rdi; call [rip+0x39]; pop rdi; ret */
	memcpy(page, stub, sizeof(stub));
	*(uint64_t*)(page + 0x40) = MENU_BASE + L.entry;
	g_entry_stub = (Entry)page;

	uintptr_t* image_slot = (uintptr_t*)(g_game + X_IMAGE_SLOT);
	uintptr_t image_hook = (uintptr_t)pc_image;
	if (*image_slot != g_game + X_IMAGE_ORIG || !patch(image_slot, &image_hook, sizeof(image_hook))) {
		LOG("HUD blur disabled: image loader slot unavailable");
		*(uintptr_t*)(g_low + LOW_FAKESLOT + 8) = 0;
	}

	uintptr_t hook = (uintptr_t)pc_acq;
	if (!patch(slot, &hook, 8)) LOG("OnAcquire slot write failed");

	uint8_t* site = (uint8_t*)(g_game + X_PPID_LOCK_CALL);
	uint8_t* tramp = alloc_near(g_game, 0x1000);
	if (!tramp || site[0] != 0xe8 || (uintptr_t)(site + 5 + *(int32_t*)(site + 1)) != g_game + X_NATIVE_LOCK) {
		LOG("PLAYER_PED_ID lock call not found");
		return 1;
	}
	static const uint8_t t[] = {0x51, 0x48, 0x83, 0xec, 0x20, 0xff, 0x15, 0x35, 0, 0, 0, 0x48,
	                            0x83, 0xc4, 0x20, 0x59, 0xff, 0x25, 0x32, 0, 0, 0};
	memcpy(tramp, t, sizeof(t));
	*(uintptr_t*)(tramp + 0x40) = (uintptr_t)pc_script_tick;
	*(uintptr_t*)(tramp + 0x48) = g_game + X_NATIVE_LOCK;
	int32_t rel = (int32_t)((intptr_t)tramp - (intptr_t)(site + 5));
	patch(site + 1, &rel, 4);
	LOG("Leonida v0.6 installed: F4 opens the menu on keyboard");

	/* HUD detection and missing-function report */
	uint8_t seen_bits[0x800] = {0};
	for (;; Sleep(2000)) {
		uintptr_t list = rd(g_game + X_HUD_LIST), entries = list ? rd(list + 0x20) : 0;
		uint32_t count = list && readable(list + 0x1c, 4) ? *(uint32_t*)(list + 0x1c) : 0;
		for (uint32_t i = 0; entries && i < count && i < 64; ++i) {
			uintptr_t obj = rd(rd(entries + 8 * i) + 0x1348);
			if (obj) consider(obj);
		}
		pick_hud();
		uint8_t* bits = (uint8_t*)(g_low + LOW_MISSBITS);
		for (int i = 0; i < 0x800; ++i)
			if (bits[i] & ~seen_bits[i]) {
				for (int b = 0; b < 8; ++b)
					if ((bits[i] & ~seen_bits[i]) >> b & 1) LOG("missing game function called: stub %d (see patch.json)", i * 8 + b);
				seen_bits[i] = bits[i];
			}
	}
	return 0;
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, void* reserved)
{
	(void)reserved;
	if (reason != DLL_PROCESS_ATTACH) return TRUE;
	DisableThreadLibraryCalls(self);
	DWORD n = GetModuleFileNameA(self, g_dir, MAX_PATH - 64);
	while (n && g_dir[n - 1] != '\\' && g_dir[n - 1] != '/') --n;
	g_dir[n] = 0;
	snprintf(g_log_path, sizeof(g_log_path), "%sleonida-v06.log", g_dir);

	char exe[MAX_PATH];
	n = GetModuleFileNameA(NULL, exe, MAX_PATH);
	const char* base = exe;
	for (DWORD i = 0; i < n; ++i)
		if (exe[i] == '\\' || exe[i] == '/') base = exe + i + 1;
	if (_stricmp(base, "larp.exe") != 0) return TRUE;

	HMODULE x = LoadLibraryA("xinput1_4.dll");
	if (!x) x = LoadLibraryA("xinput1_3.dll");
	if (x) g_xinput = (void*)GetProcAddress(x, "XInputGetState");
	QueryPerformanceFrequency(&g_freq);
	MEMORY_BASIC_INFORMATION mb;
	VirtualQuery((void*)crash_report, &mb, sizeof(mb));
	g_dll_base = (uintptr_t)mb.AllocationBase;
	IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(g_dll_base + ((IMAGE_DOS_HEADER*)g_dll_base)->e_lfanew);
	g_dll_end = g_dll_base + nt->OptionalHeader.SizeOfImage;
	AddVectoredExceptionHandler(1, crash_report);
	LOG("LeonidaPC v0.6 loaded");
	CloseHandle(CreateThread(NULL, 0, install, NULL, 0, NULL));
	return TRUE;
}
