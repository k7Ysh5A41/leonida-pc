// K7 patch.bin begins its stub section with 1 KiB of mutable flags.
// Offset 0x400 already holds instructions. The first page cannot be RW
// without also making those instructions writable. Keep state on its own
// non-executable page and relocate the verified K7 flag references instead.
#define K7_CODE_BYTES 0xb000u
#define K7_FLAGS_BYTES 0x400u
static int separate_state(uint8_t *cave, size_t n)
{
    // Only called on the SHA-256 checked K7 patch before external fixups.
    if (n != 42608) return 0;
    unsigned stores = 0, reads = 0, decs = 0;
    memcpy(cave + K7_CODE_BYTES, cave, K7_FLAGS_BYTES);
    for (size_t i = K7_FLAGS_BYTES; i + 7 <= n; ++i) {
        uint8_t *p = cave + i;
        int store = p[0] == 0xc6 && p[1] == 0x05;
        int cmp = p[0] == 0x80 && p[1] == 0x3d;
        int dec = p[0] == 0xfe && p[1] == 0x0d;
        if (!store && !cmp && !dec) continue;
        int32_t delta;
        memcpy(&delta, p + 2, 4);
        int64_t target = (int64_t)i + (dec ? 6 : 7) + delta;
        if (target < 0 || target >= K7_FLAGS_BYTES) continue;
        delta += (int32_t)K7_CODE_BYTES;
        memcpy(p + 2, &delta, 4);
        stores += store;
        reads += cmp;
        decs += dec;
    }
    LOG("R3 flags: stores=%u compares=%u decrements=%u", stores, reads, decs);
    return stores == 656 && reads == 1 && decs == 1;
}
