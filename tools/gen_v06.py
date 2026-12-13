#!/usr/bin/env python3
"""LeonidaPC v0.6: turns the PS5 menu (from LeonidaLoader_v0.6.elf) into patch data for the Win64 loader.

    uv run --with capstone --with keystone-engine python -I gen_v06.py LeonidaLoader_v0.6.elf OUTDIR

Writes OUTDIR/menu.so, anims.bin, data.bin, spawn.bin, lhm.bin (the loader's embedded files) and
OUTDIR/patch.bin (format: see src/v06.c). Every PS5 game address the menu's code uses is rewritten:
  native handler (vaddr, the menu's invoker adds 0x400000)  -> SysV->Win64 thunk to the Xbox handler
  game function (runtime address)                           -> thunk to the Xbox function, or a stub returning 0
  game data                                                 -> Xbox address (64-bit, through a code cave),
                                                               or a zeroed low area when not ported yet
Mappings live in data/map_v06.tsv (PS5 runtime -> Xbox RVA). Thunks, stubs and the zero area sit in one
"low" block below 4 GiB, so their addresses fit the 32-bit `mov r32, imm32` the menu calls through; all data
references (also the zero area and the low block's variables) go through caves with 64-bit addresses.
"""
import collections, gzip, hashlib, json, os, struct, sys
from capstone import Cs, CS_ARCH_X86, CS_MODE_64, x86
from keystone import Ks, KS_ARCH_X86, KS_MODE_64

HERE = os.path.dirname(os.path.abspath(__file__))
MENU_BASE = 0x9200400000
CAVE_BASE = 0x9200600000  # menu span is 0x192000; caves follow
TEXT_SIZE = 0xbcce7
PS5_CODE = (0x400000, 0x93692dc)
PS5_DATA = (0x936c000, 0xebc54f0)

# low block layout
LOW_ONE, LOW_FAKESLOT, LOW_MISSBITS, LOW_THUNKS = 0x0, 0x100, 0x200, 0x1000
LOW_WORLDS = 0xa00
LOW_TRACE = 0x30000  # two bytes per function, entry and return
LOW_POOLS = 0x120  # src/v06.c refresh_pools: views of the title pools in pool_rva[]
ZERO_SIZE = 0x1000000  # separate zeroed area for game data not ported yet

ks = Ks(KS_ARCH_X86, KS_MODE_64)
md = Cs(CS_ARCH_X86, CS_MODE_64)
md.detail = True


def fam(r):
    """64-bit register a sub-register belongs to."""
    legacy = {'al': 'rax', 'ax': 'rax', 'eax': 'rax', 'cl': 'rcx', 'cx': 'rcx', 'ecx': 'rcx', 'dl': 'rdx', 'dx': 'rdx',
              'edx': 'rdx', 'bl': 'rbx', 'bx': 'rbx', 'ebx': 'rbx', 'sil': 'rsi', 'si': 'rsi', 'esi': 'rsi', 'dil': 'rdi',
              'di': 'rdi', 'edi': 'rdi', 'bpl': 'rbp', 'bp': 'rbp', 'ebp': 'rbp', 'spl': 'rsp', 'sp': 'rsp', 'esp': 'rsp'}
    if r in legacy:
        return legacy[r]
    return r.rstrip('dwb') if r.startswith('r') and r[1:2].isdigit() else r


def asm(text, addr):
    enc, _ = ks.asm(text, addr)
    return bytes(enc)


# ---- loader parts (Kyty modMenu.cpp ExtractLoaderImpl) ------------------------------------------------
def extract(f):
    u32 = lambda o: struct.unpack_from('<I', f, o)[0]
    for o in range(16, len(f) - 64):
        if f[o:o + 7] != b'\x7fELF\x02\x01\x01':
            continue
        typ, mach = struct.unpack_from('<HH', f, o + 16)
        shoff, = struct.unpack_from('<Q', f, o + 40)
        phent, phnum, shent, shnum = struct.unpack_from('<HHHH', f, o + 54)
        if typ != 3 or mach != 62 or phent != 56 or not 0 < phnum <= 16 or shent != 64 or not shnum or shoff < 64:
            continue
        n = shoff + shent * shnum
        if o + n <= len(f) and n >= 0x10000:
            menu = f[o:o + n]
            break
    else:
        sys.exit('no embedded menu ELF')
    anims = (o + n + 15) & ~15
    assert f[anims:anims + 4] == b'LAN1'
    data = next(p for p in range(anims + 16, len(f) - 16, 16)
                if f[p:p + 4] == b'LDT1' and u32(p + 12) == 0x200 and u32(p + 4) >= 0x1000)
    alen = u32(anims + 0x1c)
    if (alen + 15) & ~15 != data - anims:
        raise ValueError("unexpected LAN1 size")
    files = {'anims.bin': f[anims:anims + alen], 'data.bin': f[data:data + u32(data + 4)]}
    pos = (data + u32(data + 4) + 15) & ~15
    for magic, name in ((b'LSP1', 'spawn.bin'), (b'LHM1', 'lhm.bin')):
        if f[pos:pos + 4] != magic:
            break
        files[name] = f[pos:pos + u32(pos + 8)]
        pos = (pos + u32(pos + 8) + 15) & ~15
    return menu, files


# ---- layout (Kyty modMenu.cpp DetectLayoutImpl) -------------------------------------------------------
def layout(T):
    find = lambda h, lo=0, hi=len(T): T.find(bytes.fromhex(h), lo, hi)
    tgt = lambda p, opoff, ilen: p + ilen + struct.unpack_from('<i', T, p + opoff)[0]
    L = {}
    g = find('4883bb80feffff000f95c0')
    e = g
    while T[e:e + 4] != b'\x55\x48\x89\xe5':
        e -= 1
    L['guard'], L['entry'] = g, e
    L['flag'] = tgt(find('48833d', e + 0x40, e + 0x140), 3, 8)
    t = find('4c8935', e, e + 0x200)
    L['tramp'] = tgt(t, 3, 7)
    L['open'] = tgt(find('833d', t, t + 0x80), 2, 7)
    for i, (a, n) in enumerate((('488bb080a73e0a488b0d', 7), ('488b3425a0f57d0a488b0d', 8), ('488b3425f0af6c0a488b0d', 8))):
        p = find(a)
        mc = p + n
        L[f'chain{i}'] = tgt(mc, 3, 7)
        end = find('31c0e8', mc, mc + 0x40)
        lo = max([q + 4 for q in range(p - 0x30, p) if T[q:q + 3] == b'\x31\xc0\xe8'] or [p - 0x10])
        picks = [q for q in range(lo, end) if T[q:q + 3] == b'\x48\x8d\x15' and tgt(q, 3, 7) < len(T)]
        L[f'ours{i}'] = tgt(picks[-1] if i == 0 else picks[0], 3, 7)
    for i in range(len(T) - 30):
        if (T[i:i + 3] == b'\x48\x8d\x05' and T[i + 7:i + 9] == b'\x49\xbe' and T[i + 17:i + 23] == bytes.fromhex('488b30488d05')
                and T[i + 27:i + 30] == b'\x48\x8b\x10'):
            L['impA'], L['impB'] = tgt(i, 3, 7), tgt(i + 20, 3, 7)
            break
    L['impTable'] = L['impA'] + 0x18
    return L


# ---- address knowledge --------------------------------------------------------------------------------
def load_tables():
    natives = {}
    for l in open(os.path.join(HERE, 'data/natives_v06.tsv')):
        if not l.startswith('#'):
            h, p, x = l.split()
            natives[int(p, 16)] = int(x, 16)
    fnstarts = {int(l, 16) for l in open(os.path.join(HERE, 'data/ps5_fnstarts.txt')) if not l.startswith('#')}
    xmap = {}  # ps5 runtime -> (kind, xbox rva, sig)
    for l in open(os.path.join(HERE, 'data/map_v06.tsv')):
        l = l.split('#')[0].split()
        if l:
            xmap[int(l[0], 16)] = (l[1], int(l[2], 16), l[3] if len(l) > 3 else '')
    for v, (kind, rva, _) in xmap.items():
        if kind == 'pool' and not 0 <= rva < 16:
            raise ValueError(f'unknown pool index {rva}')
        if kind == 'native':
            natives[v] = rva  # apply overrides to tables as well as instruction operands
    return natives, fnstarts, xmap


class Low:
    """The block below 2 GiB: thunks, stubs, special variables. Offsets are relative to its runtime base."""

    def __init__(self):
        self.code = bytearray(LOW_THUNKS)
        self.code[LOW_ONE] = 1
        self.relocs = []  # (offset, type, value)
        self.thunks = {}
        self.missing = {}

    def _add(self, b):
        off = len(self.code)
        self.code += b
        self.code += b'\xcc' * (-len(self.code) % 16)
        return off

    def thunk(self, xrva, sig, target='xbox64', source=None):
        """SysV -> Win64 call of title+xrva. sig: one char per parameter, i (integer) or f (float/double)."""
        key = (xrva, sig, target, source)
        if key in self.thunks:
            return self.thunks[key]
        sig = sig or 'i' * 10  # unknown: 6 register + 4 stack integers
        F = 0xd8  # shadow 0x20 | win stack args 0x20..0x5f | int spill 0x60 | xmm spill 0x90 ; entry rsp%16 == 8
        lines = [f'sub rsp, {F:#x}']
        ints = ['rdi', 'rsi', 'rdx', 'rcx', 'r8', 'r9']
        lines += [f'mov [rsp+{0x60 + 8 * i:#x}], {r}' for i, r in enumerate(ints)]
        lines += [f'movq [rsp+{0x90 + 8 * i:#x}], xmm{i}' for i in range(8)]
        ni = nf = ns = 0
        for k, c in enumerate(sig):
            if c == 'f' and nf < 8:
                src, nf = f'[rsp+{0x90 + 8 * nf:#x}]', nf + 1
            elif c != 'f' and ni < 6:
                src, ni = f'[rsp+{0x60 + 8 * ni:#x}]', ni + 1
            else:
                src, ns = f'[rsp+{F + 8 + 8 * ns:#x}]', ns + 1
            if k < 4:
                lines.append(f'movq xmm{k}, {src}' if c == 'f' else f'mov {["rcx", "rdx", "r8", "r9"][k]}, {src}')
            else:
                lines += [f'mov rax, {src}', f'mov [rsp+{0x20 + 8 * (k - 4):#x}], rax']
        assert len(sig) <= 12
        descriptor = target == 'adapter64' and xrva == 4
        if descriptor:
            lines += ['mov r8d, edx', 'mov rdx, rcx', 'lea rcx, [rsp+0x40]']
        lines += ['movabs rax, 0x1122334455667788', 'call rax']
        if descriptor:
            lines += ['mov rax, [rsp+0x40]', 'mov edx, [rsp+0x48]']
        lines += [f'add rsp, {F:#x}', 'ret']
        b = asm('; '.join(lines), 0)
        i = b.index(struct.pack('<Q', 0x1122334455667788))
        # Two RIP-relative byte stores preserve flags and all return registers.
        idx = len(self.thunks)
        assert idx < 1024
        def mark(at, slot):
            return b'\xc6\x05' + struct.pack('<iB', LOW_TRACE + 2 * idx + slot - (at + 7), 1)
        off = len(self.code)
        tail = i + 10  # after the 8-byte address and call rax
        assert b[tail-2:tail] == b'\xff\xd0'
        b = mark(off, 0) + b[:tail] + mark(off + 7 + tail, 1) + b[tail:]
        i += 7
        self._add(b)
        self.relocs.append((off + i, target, xrva))
        self.thunks[key] = off
        return off

    def stub(self, ps5):
        """A game function not ported yet: records that it was called (bit in LOW_MISSBITS) and returns 0."""
        if ps5 not in self.missing:
            idx = len(self.missing)
            assert idx < 0x800 * 8 // 8 * 8  # bitmap 0x200..0xa00
            off = len(self.code)
            b = asm(f'mov eax, {idx}; lock bts dword ptr [rip + {LOW_MISSBITS - (off + 5 + 8):#x}], eax; '
                    'xor eax, eax; xor edx, edx; vxorps xmm0, xmm0, xmm0; ret', off)
            self._add(b)
            self.missing[ps5] = (off, idx)
        return self.missing[ps5][0]


def main():
    loader, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    menu, files = extract(open(loader, 'rb').read())
    if hashlib.sha256(menu).hexdigest() != '3c08933dc6c2945386f8c0bc01f639c0fb9bea43d670e6ebad1486fc06fb1e76':
        raise ValueError("instruction offsets require Leonida v0.6")
    open(os.path.join(out, 'menu.so'), 'wb').write(menu)
    for k, v in files.items():
        open(os.path.join(out, k), 'wb').write(v)
    T = menu[0x1000:0x1000 + TEXT_SIZE]
    L = layout(T)
    natives, fnstarts, xmap = load_tables()
    low = Low()
    calls = {}
    def binding(v, kind, rva, sig):
        if not rva:
            off = low.stub(v)
        elif kind == 'native' and v == 0x6bbfef0:
            assert rva == 0x3e881f0
            off = low.thunk(3, 'i', 'adapter64', v)
        else:
            off = low.thunk(rva, sig, 'adapter64' if kind == 'adapter' else 'xbox64', v)
        row = calls.setdefault(hex(v), dict(kind=kind, target=rva, offset=off, sites=0))
        assert row['offset'] == off
        row['sites'] += 1
        return off

    menu_patches = []  # (menu offset, bytes)
    menu_relocs = []   # (menu offset, type, value)
    # RIP-relative flags for live accesses to unmapped data. Keep the last
    # byte separate for the script-thread payout retry counter.
    cave = bytearray(1024)
    data_trace = {}
    cave_relocs = []
    stats = collections.Counter()
    todo = collections.Counter()

    def cave_add(text, back):
        nonlocal cave
        addr = CAVE_BASE + len(cave)
        b = asm(text + f'; jmp {MENU_BASE + back:#x}', addr)
        off = len(cave)
        cave += b + b'\xcc' * (-len(b) % 8)
        return off, b

    def jmp_to_cave(site, size, cave_off):
        b = asm(f'jmp {CAVE_BASE + cave_off:#x}', MENU_BASE + site)
        menu_patches.append((site, b + b'\x90' * (size - len(b))))

    def patch_operand(sites, old, new, *, immediate=False):
        for site in sites:
            ins = next(md.disasm(T[site:site + 15], site, count=1))
            off, size = (ins.imm_offset, ins.imm_size) if immediate else (ins.disp_offset, ins.disp_size)
            if not size or int.from_bytes(ins.bytes[off:off+size], 'little', signed=True) != old:
                raise ValueError(f'unexpected operand at {site:#x}')
            data = bytearray(ins.bytes)
            data[off:off+size] = new.to_bytes(size, 'little', signed=True)
            if ins.size < 5:  # include the complete following instruction
                follow = next(md.disasm(T[site+ins.size:site+ins.size+15], site+ins.size))
                if (follow.mnemonic, follow.size) not in (('jne', 2), ('sete', 4)):
                    raise ValueError(f'unexpected instruction after {site:#x}')
                data.extend(follow.bytes)
            menu_patches.append((site, bytes(data)))

    # 47CCB0 compares both the record and its linked definition at +32.
    patch_operand([0x387df, 0x3881b], 0x1c, 0x20)

    # Replay conditions. The first array in 287E7D43 starts at +24
    # instead of +16. Load it only on that branch. 2EF4A7B5 still uses
    # the original count/pointer. Type 09C6852F also retains its layout.
    assert T[0x14b73:0x14b7b] == bytes.fromhex('488b8c2480000000')
    array = asm('mov rcx, [r13+32]; mov esi, [r13+28]', MENU_BASE + 0x14b73)
    assert len(array) == 8
    menu_patches.append((0x14b73, array))
    # D5347BCF, 9E68A6C0 and 4E2F4A04 have a 16-byte base on Xbox.
    assert T[0x14a2b:0x14a33] == bytes.fromhex('458b7d0c418b5510')
    menu_patches.append((0x14a2b, asm('mov r15d, [r13+16]; mov edx, [r13+20]', MENU_BASE + 0x14a2b)))
    patch_operand([0x14ae4], 24, 28)
    # The second reflected field of both 84F5099B and C328E66E moves to +20.
    assert T[0x64254:0x64259] == bytes.fromhex('75038b4610')
    menu_patches.append((0x64254, bytes.fromhex('75038b4614')))

    # Xbox registry objects keep the definition pointer at +16 and
    # flags at +24 but copy the definition key to +32 (2010480 etc).
    patch_operand([0x14fc3, 0x63f5b, 0x63f73, 0x63ffe, 0x64406, 0x6475b], 0x1c, 0x20)
    for site, old, new in ((0x64302, '8b4b1c4189c4', '8b4b204189c4'),
                           (0x644bd, '458b5a1ceb03', '458b5a20eb03')):
        assert T[site:site+6] == bytes.fromhex(old)
        menu_patches.append((site, bytes.fromhex(new)))

    # Gameplay camera. Only install on the verified Xbox director and
    # post-update function. MSVC's slot is one pointer earlier (+0x68).
    assert T[0x20385:0x20389] == bytes.fromhex('488b4a70')
    fail = MENU_BASE + 0x20398
    off, code = cave_add(f'movabs rax, 0x1122334455667788; cmp rdx, rax; jne {fail:#x}; '
                         f'mov rcx, [rdx+0x68]; movabs rax, 0x2233445566778899; '
                         f'cmp rcx, rax; jne {fail:#x}', 0x203de)
    for marker, target in ((0x1122334455667788, 0x65b6020), (0x2233445566778899, 0x737b90)):
        cave_relocs.append((off + code.index(struct.pack('<Q', marker)), 'xbox64', target))
    jmp_to_cave(0x20376, 0x20398 - 0x20376, off)
    # pc_camera calls the title first using Win64, then the original SysV
    # filter. Keep the menu's vtable restoration and director-change logic.
    assert T[0x2040d:0x20414] == bytes.fromhex('488d05f7510500')
    assert T[0x7561b:0x75621] == bytes.fromhex('ff1517d10e00')
    slot = 0x92000f0100
    menu_patches.append((0x2040d, bytes.fromhex('488b05') + struct.pack('<i', slot - (MENU_BASE + 0x20414))))
    patch_operand([0x20429], 0x1623a0 - 0x20430, 0x162398 - 0x20430)
    menu_patches.append((0x7561b, bytes([0x90]) * 6))

    # Xbox wanted component. 081740 selects a 480-byte record at 0x56f0.
    # 1ABE680 initializes its two appearance blocks and the vehicle snapshot.
    for field, sites in (
        (0x56e0, [0xd431, 0x69690]), (0x5740, [0xd445]),
        (0x573e, [0xd62b, 0xd7b4, 0xd7e1, 0x696de]),
        (0x57a0, [0xd2f4]), (0x57e0, [0xd4ff, 0xd539, 0xd65e, 0xd807]),
        (0x5894, [0xcbfc, 0xd055, 0xe605]),
    ):
        patch_operand(sites, field, field + 0x30)
    patch_operand([0xd636, 0xd7ea], 0x56e0, 0x5710, immediate=True)

    # 1ABE5E0 selects the history at 0x5fb0. 1ACFBC0 returns entry i
    # at +16 + i*384. 3013BF0 and 3022D00 identify the entry fields.
    entry = 0x5fb0 + 16
    patch_operand([0xd382, 0xd462, 0xd54d, 0xd674, 0x69780], 0x5f81, 0x5fb1)
    patch_operand([0xd471], 0x5f98, entry + 16, immediate=True)
    patch_operand([0xd56e], 0x6038, entry + 112 + 64)
    patch_operand([0x697a9], 0x6068, entry + 224)
    patch_operand([0x697b4], 0x60da, entry + 348)
    patch_operand([0x697bf], 0x60db, entry + 349)
    # The reverse walk starts one stride before the first partner byte.
    patch_operand([0xd3a5], 0x5f6b, entry + 349 - 384)
    patch_operand([0xd3d7, 0xd3e7], -0x73, 224 - 349)
    patch_operand([0xd3b5, 0xd48f, 0xd562, 0xd577, 0x69792, 0x697da], 368, 384, immediate=True)
    patch_operand([0xd3fe], -368, -384, immediate=True)

    # These settings change only the physical pad chord. The keyboard
    # shortcut stays F4, including while a new pad chord is being tested.
    for site, old, new in (
        (0xd7988, b'Open menu: left button', b'Pad combo (first)'),
        (0xea35b, b'Open menu: right button', b'Pad combo (second)'),
        (0xd8e6c, b'Settings (Open menu: left / right button)', b'Settings (Pad combo)'),
    ):
        assert menu[site+0x1000:site+0x1001+len(old)] == old + b'\0'
        menu_patches.append((site, new.ljust(len(old), b'\0')))

    # Xbox item rows are sorted by the primary hash at +0 (B1ED80).
    # Keep the existing type gate and "not found" path.
    if T[0x68c9d:0x68ca2] != bytes.fromhex('468b4c0110'):
        raise ValueError('unexpected inventory lookup')
    menu_patches.append((0x68c9d, bytes.fromhex('468b4c0100')))

    # The Xbox capacity query reads count, entries and item id at 280,
    # 272 and 32. Keep the menu's null and empty-array checks intact.
    for offset, old, new in (
        # Two text consumers used an unrelated base plus 0x2385970.
        # Their base operands are redirected to the local result below.
        (0x7ff9, '408abc0a70593802', '408abc0a00000000'),
        (0x1d147, '408ab40170593802', '408ab40100000000'),
        # State table, verified against 0xA00F00.
        (0x8ce5e, '8bbf28660000', '8bbfb8670000'),
        (0x8ce68, '488bb330660000', '488bb3c0670000'),
        (0x8cec3, '8bbb28660000', '8bbbb8670000'),
        # Focus index, previous values, definition and displayed value.
        (0x678b6, '0fb6475431f6', '0fb6474431f6'),
        (0x67988, 'c5fa104748', 'c5fa104738'),
        (0x6798d, 'c5fa104f50', 'c5fa104f40'),
        (0x67ab9, '498b47704885c0', '498b47604885c0'),
        (0x67af2, 'c4c17a104750', 'c4c17a104740'),
        (0x6e44a, '6683b81001000000', '6683b81801000000'),
        (0x6e458, '488b8008010000', '488b8010010000'),
        (0x6e4a6, '448b781c4585ff', '448b78204585ff'),
    ):
        expected = bytes.fromhex(old)
        if T[offset:offset+len(expected)] != expected:
            raise ValueError(f'unexpected menu field at {offset:#x}')
        menu_patches.append((offset, bytes.fromhex(new)))

    # No active player inventory (for example during a character switch)
    # is distinct from a missing catalog key. Use the existing No player path.
    if T[0xc159:0xc15f] != bytes.fromhex('0f84b5000000'):
        raise ValueError('unexpected inventory availability branch')
    menu_patches.append((0xc159, asm('jz 0xc287', 0xc159)))

    # A refused automatic payment leaves its balance pending. Back off for
    # 120 script frames. Successful installments and manual payments are unchanged.
    if T[0x8b25:0x8b2a] != bytes.fromhex('e8f8d30500') or T[0x8b63:0x8b68] != bytes.fromhex('4585f67426'):
        raise ValueError('unexpected automatic payment loop')
    retry = CAVE_BASE + 1023
    skip = MENU_BASE + 0x8b8e
    gate, _ = cave_add(f'cmp byte ptr [rip + {retry-CAVE_BASE-len(cave)-7}], 0; je submit; '
                       f'dec byte ptr [rip + {retry-CAVE_BASE-len(cave)-15}]; jmp {skip:#x}; '
                       f'submit: call {MENU_BASE + 0x65f22:#x}', 0x8b2a)
    jmp_to_cave(0x8b25, 5, gate)
    refused, _ = cave_add(f'test r14d, r14d; jnz {MENU_BASE + 0x8b68:#x}; '
                          f'mov byte ptr [rip + {retry-CAVE_BASE-len(cave)-16}], 120', 0x8b8e)
    jmp_to_cave(0x8b63, 5, refused)

    # The Xbox HUD exports a different class prefix. Store it separately
    # because the Xbox name is one byte longer than the original literal.
    if T[0xb565f:0xb5666] != bytes.fromhex('488d3514170300'):
        raise ValueError('unexpected input icon reference')
    glyphs = CAVE_BASE + len(cave)
    cave += b'platform_xbsx.input_icons.Main_Button_\0'
    cave += bytes(-len(cave) % 8)
    # Hide the PS5-only VI-Patches rows (FPS, Resolution, PS5 Pro preset, Ultrawide, Skip intro logos): the page
    # descriptor at 0xbf000 points at 18 rows of 64 bytes from 0xcd080; start it 5 rows later.
    assert menu[0xbf000 + 0x1000:0xbf000 + 0x1010] == struct.pack('<QQ', 0xcd080, 18)
    menu_patches.append((0xb565f, b'\x48\x8d\x35' + struct.pack('<i', glyphs - (MENU_BASE + 0xb5666))))

    # v0.6 ships the handlers and state for these settings, but its page
    # descriptor ends at Police difficulty. Keep the existing status rows.
    def label(value):
        address = CAVE_BASE + len(cave)
        cave.extend(value.encode('ascii') + b'\0')
        return address

    def option(name, offset, choices=()):
        title = label(name)
        values = [label(v) for v in choices]
        cave.extend(bytes(-len(cave) % 8))
        table = CAVE_BASE + len(cave) if values else 0
        for v in values:
            cave.extend(struct.pack('<Q', v))
        return struct.pack('<8Q', 4 if values else 2, title, MENU_BASE + offset,
                           max(0, len(values) - 1) << 32, 0, table, 0, 0)

    def page_rows(first, count):
        rows = bytearray()
        for pos in range(first, first + count * 64, 64):
            row = list(struct.unpack_from('<8Q', menu, pos + 0x1000))
            for column in (1, 2, 5, 6):
                if row[column]:
                    row[column] += MENU_BASE
            rows.extend(struct.pack('<8Q', *row))
        return rows

    # Expose Notifications without the hidden Debug page and add a shortcut
    # to the same Layout page as Settings.
    rows = page_rows(0xcd1c0, 13)
    for page, title in ((21, 'Notification Menu'), (60, 'Layout')):
        rows.extend(struct.pack('<8Q', 1 | (page << 8), label(title), 0, 0, 0, 0, 0, 0))
    cave += bytes(-len(cave) % 8)
    menu_patches.append((0xbf000, struct.pack('<QQ', CAVE_BASE + len(cave), len(rows) // 64)))
    cave += rows

    # ViceOnline is not ported: drop its Misc row (page 67) from the Misc page descriptor.
    assert menu[0xbe610 + 0x1000:0xbe620 + 0x1000] == struct.pack('<QQ', 0xc26e0, 9)
    assert menu[0xc26e0 + 4 * 64 + 0x1000] == 1 and menu[0xc26e0 + 4 * 64 + 0x1001] == 67
    rows = page_rows(0xc26e0, 4) + page_rows(0xc26e0 + 5 * 64, 4)
    cave += bytes(-len(cave) % 8)
    menu_patches.append((0xbe610, struct.pack('<QQ', CAVE_BASE + len(cave), len(rows) // 64)))
    cave += rows

    assert menu[0xbf730:0xbf740] == struct.pack('<QQ', 0xc4e00, 13)
    rows = page_rows(0xc4e00, 13)
    rows.extend(option('Disable random cops', 0x14f018))
    rows.extend(option('Disable law response', 0x14f014))
    rows.extend(option('Enable dispatch', 0x14f010))
    rows.extend(option('Response preset', 0x14f01c, ('Game', '1', '2', '3')))
    rows.extend(option('Crime values', 0x14f020, ('Game', '0x', '0.5x', '2x', '5x')))
    rows.extend(option('Partner heat', 0x14f06c))
    menu_patches.append((0xbe730, struct.pack('<QQ', CAVE_BASE + len(cave), len(rows) // 64)))
    cave += rows

    # After constructing a ped the menu releases an optional title object.
    # This particular call site has aligned RSP, and the next instruction
    # discards RAX. Win64 passes this in RCX and needs 32 bytes of shadow space.
    if T[0x5d26a:0x5d270] != bytes.fromhex('488b07ff5010'):
        raise ValueError('unexpected ped cleanup')
    cleanup, _ = cave_add('mov rax, [rdi]; mov rcx, rdi; sub rsp, 32; call [rax+16]; add rsp, 32', 0x5d270)
    jmp_to_cave(0x5d26a, 6, cleanup)

    # Virtual calls on objects that may belong to the title (entity skeleton getter, texture
    # releases, ...). The menu passes SysV arguments, title methods want Win64 ones. vcall gets
    # the target in r11: menu, cave and low thunks keep SysV, anything else is called as Win64
    # with up to five arguments.
    cave += bytes(-len(cave) % 8)
    vcall = CAVE_BASE + len(cave)
    assert MENU_BASE >> 28 == (CAVE_BASE + 0xffffff) >> 28
    cave += asm(f'mov r10, r11; shr r10, 32; jz sysv; mov r10, r11; shr r10, 28; cmp r10, {MENU_BASE >> 28:#x}; je sysv; '
                'push rbp; mov rbp, rsp; and rsp, -16; sub rsp, 48; mov [rsp+32], r8; '
                'mov r9, rcx; mov r8, rdx; mov rdx, rsi; mov rcx, rdi; call r11; '
                'mov rsp, rbp; pop rbp; ret; sysv: jmp r11', vcall)
    assert T[0x46242:0x46244] == b'\xeb\x03'  # its jump into the call goes to the reload before it
    for start, end in ((0x2868, 0x2870), (0x23c18, 0x23c27), (0x46244, 0x4624a), (0x4638e, 0x46397),
                       (0x4ddd4, 0x4dddd), (0x6496e, 0x64979), (0x661e3, 0x661ec), (0x683ba, 0x683c6),
                       (0x9ce0e, 0x9ce1a), (0xaae42, 0xaae4b), (0xbb59b, 0xbb5a1)):
        text = []
        for ins in md.disasm(T[start:end], start):
            if ins.mnemonic == 'call':
                assert ins.address + ins.size == end and ins.op_str.startswith('qword ptr [r'), hex(start)
                text.append(f'mov r11, {ins.op_str}; call {vcall:#x}')
            else:
                text.append(f'{ins.mnemonic} {ins.op_str}')
        off, _ = cave_add('; '.join(text), end)
        if start == 0x46244:  # one patch with the jump before it (patches are at least 5 bytes)
            menu_patches.append((0x46242, b'\xeb\x00' + asm(f'jmp {CAVE_BASE + off:#x}', MENU_BASE + start) + b'\x90'))
        else:
            jmp_to_cave(start, end - start, off)

    # Vehicle mod component (lookup 30): each entry holds its mod hash at +28 on PS5, +32 on Xbox
    # (Xbox 3D1E9B0 / PS5 2D44E80). The slot pointer at +16 is the same.
    for site in (0x14001, 0x343d5, 0x6da4d, 0x8c226, 0x8e537, 0x94bce, 0xa8279, 0x8789c):
        ins = next(md.disasm(T[site:site + 15], site, count=1))
        assert ins.mnemonic == 'mov' and ins.disp_size == 1 and ins.bytes[ins.disp_offset] == 0x1c, hex(site)
        data = bytearray(ins.bytes)
        data[ins.disp_offset] = 0x20
        while len(data) < 5:  # patches are at least 5 bytes: carry the next instruction along unchanged
            data += next(md.disasm(T[site + len(data):site + len(data) + 15], site + len(data), count=1)).bytes
        menu_patches.append((site, bytes(data)))

    heads = json.load(gzip.open(os.path.join(HERE, 'data/heads.json.gz')))
    insns = []
    for h in heads:
        ins = next(md.disasm(T[h:h + 16], h), None)
        if ins:
            insns.append(ins)
    used_by_call = set()  # 'mov reg, imm' whose register is called within the next few instructions
    for i, ins in enumerate(insns):
        if ins.mnemonic == 'mov' and len(ins.operands) == 2 and ins.operands[1].type == x86.X86_OP_IMM \
                and ins.operands[0].type == x86.X86_OP_REG:
            r = fam(ins.reg_name(ins.operands[0].reg))
            for nx in insns[i + 1:i + 8]:
                if nx.mnemonic in ('call', 'jmp') and nx.operands and nx.operands[0].type == x86.X86_OP_REG \
                        and fam(nx.reg_name(nx.operands[0].reg)) == r:
                    used_by_call.add(ins.address)
                    break

    # Literal IDs in the numeric range of PS5 memory. Verify the exact
    # instruction sites so a genuine address is never skipped by value.
    literals = {
        0xa38c0: 0x985827f,  # Undo last change, icon hash in the row at +56
        # Both sub_8e602 and sub_8d187 take a 32-bit property hash in esi.
        0x8877e: 0xe83633c, 0x88a0b: 0xe83633c, 0x8cb24: 0xe83633c, 0x8cf99: 0xe83633c,
        0x7f9dc: 0xb100252, 0x7faa4: 0xb100252, 0x80ff6: 0xb100252,
        0x82caa: 0xb100252,  # ViceOnline layout, 2432 bytes per direction
        0xa1e21: 0xd109c91,  # joaat("toggle_character")
        0xa1f4d: 0xc8d8754,  # joaat("activity_completed")
        0x68c0d: 0xc6e5db4,  # item category hash switch in sub_68bca
    }

    def classify(v, ins):
        if literals.get(ins.address) == v and ins.operands[-1].type == x86.X86_OP_IMM:
            return None
        if v in xmap:
            return 'map'
        if v in natives and ins.address not in used_by_call:
            return 'native'
        if v in fnstarts:
            return 'fn'
        if PS5_DATA[0] <= v < PS5_DATA[1]:
            return 'data'
        if PS5_CODE[0] <= v < PS5_CODE[1]:
            unknown[v] += 1
        return None

    def scratch(ins, n):
        used = set()
        for r in list(ins.regs_access()[0]) + list(ins.regs_access()[1]):
            used.add(ins.reg_name(r))
        pool = ['r11', 'r10', 'r9', 'r8', 'rax', 'rcx', 'rdx', 'rbx', 'rsi', 'rdi']
        busy = {fam(r) for r in used}
        return [r for r in pool if r not in busy][:n]

    handled = {}
    zeros = collections.Counter()
    unknown = collections.Counter()
    for ins in insns:
        for op in ins.operands:
            if op.type == x86.X86_OP_IMM:
                v = op.imm & 0xffffffffffffffff
            elif op.type == x86.X86_OP_MEM and op.mem.base != x86.X86_REG_RIP:
                v = op.mem.disp & 0xffffffffffffffff
            else:
                continue
            if not PS5_CODE[0] <= v < PS5_DATA[1]:
                continue
            if ins.address in (0x7fde, 0x1d131):
                if v != 0xa3efea0:
                    raise ValueError('unexpected text buffer base')
                v = 0xc775810
            if ins.address == 0xb910:
                # The preceding mov eax, 0xbf800000 and this lea form
                # prop config hash 0xc9843c43 for 0CA3380A0F4B08A6.
                assert ins.mnemonic == 'lea' and v == 0xa043c43 and op.mem.base == x86.X86_REG_RAX
                continue
            kind = classify(v, ins)
            if kind is None:
                continue
            form = 'imm' if op.type == x86.X86_OP_IMM else ('abs' if op.mem.base == 0 and op.mem.index == 0 else 'idx')
            movimm = ins.mnemonic == 'mov' and form == 'imm' and ins.operands[0].type == x86.X86_OP_REG and ins.size in (5, 6)
            # target
            if kind == 'map':
                mk, rva, sig = xmap[v]
            elif kind == 'native':
                mk, rva, sig = 'native', natives[v], 'i'
            elif kind == 'fn':
                mk, rva, sig = 'stub', 0, ''
            else:
                mk, rva, sig = 'zero', 0, ''
                zeros[v] += 1
            if mk == 'token':
                # The menu uses the inline array address as an iterator. Its
                # only consumer is pc_lookup_table. Never dereference it here.
                if form != 'imm' or ins.mnemonic not in ('mov', 'cmp'):
                    raise ValueError(f'unsafe table operand at {ins.address:#x}')
                continue
            if mk == 'fn' and rva and ins.mnemonic == 'cmp' and form == 'imm':
                mk = 'data'  # a vtable entry compared with a game function: its Xbox address, not a SysV stub
            stats[(kind, mk, form, movimm)] += 1
            if mk in ('fn', 'native', 'stub', 'adapter'):
                if not movimm:
                    todo[f'{ins.address:#x} {ins.mnemonic} {ins.op_str} ({mk})'] += 1
                    continue
                if mk == 'native':  # handler value: the invoker adds 0x400000; rva 0 = not ported yet
                    menu_relocs.append((ins.address + ins.imm_offset, 'low32n', binding(v, mk, rva, sig or 'i')))
                elif mk in ('fn', 'adapter'):
                    menu_relocs.append((ins.address + ins.imm_offset, 'low32', binding(v, mk, rva, sig)))
                else:
                    menu_relocs.append((ins.address + ins.imm_offset, 'low32', binding(v, mk, 0, '')))
            else:  # data: a 64-bit address, always through a cave (nothing below 2 GiB is free in larp's process)
                if handled.get(ins.address):
                    todo[f'{ins.address:#x} {ins.mnemonic} {ins.op_str} (second operand)'] += 1
                    continue
                rtype, rval = {'data': ('xbox64', rva), 'zero': ('zero64', (v - PS5_DATA[0]) % ZERO_SIZE),
                               'local': ('low64', rva), 'pool': ('low64', LOW_POOLS + 8 * rva),
                               'worlds': ('low64', LOW_WORLDS),
                               'one': ('low64', LOW_ONE), 'fakeslot': ('low64', LOW_FAKESLOT + rva)}[mk]
                if movimm:
                    r64 = fam(ins.reg_name(ins.operands[0].reg))
                    text = f'movabs {r64}, 0x1122334455667788'
                else:
                    s1, s2 = scratch(ins, 2)
                    push = ['lea rsp, [rsp-0x80]', f'push {s1}', f'push {s2}', f'movabs {s1}, 0x1122334455667788']
                    pop = [f'pop {s2}', f'pop {s1}', 'lea rsp, [rsp+0x80]']
                    ops = ins.op_str
                    if form in ('abs', 'idx'):
                        memtxt = ops[ops.index('['):ops.index(']') + 1]
                        parts = [ins.reg_name(op.mem.base)] if op.mem.base else []
                        if op.mem.index:
                            parts.append(f'{ins.reg_name(op.mem.index)}*{op.mem.scale}')
                        assert 'rsp' not in parts and 'rip' not in parts, ins
                        if parts:
                            push += [f'lea {s2}, [{" + ".join(parts)}]', f'lea {s1}, [{s1} + {s2}]']
                        body = push + [ins.mnemonic + ' ' + ops.replace(memtxt, f'[{s1}]')] + pop
                    elif ins.mnemonic in ('add', 'sub') and ins.operands[0].type == x86.X86_OP_REG and \
                            ins.reg_name(ins.operands[0].reg).startswith('r'):
                        body = push + [f'{ins.mnemonic} {ins.reg_name(ins.operands[0].reg)}, {s1}'] + pop
                    elif ins.mnemonic == 'mov' and ins.operands[0].type == x86.X86_OP_MEM and ops.startswith('qword ptr'):
                        dst = ops[:ops.index(']') + 1]
                        if ins.operands[0].mem.base == x86.X86_REG_RSP:  # the pushes moved rsp
                            m0 = ins.operands[0].mem
                            dst = f'qword ptr [rsp + {m0.disp + 0x90:#x}]' if not m0.index else None
                        if dst is None:
                            todo[f'{ins.address:#x} {ins.mnemonic} {ins.op_str} ({mk})'] += 1
                            continue
                        body = push + [f'mov {dst}, {s1}'] + pop
                    elif ins.mnemonic == 'cmp' and form == 'imm' and mk != 'zero' and ins.operands[0].size == 8:
                        # a vtable / object check against a mapped address: compare with the 64-bit value in a
                        # scratch register; pop and lea keep the flags
                        a0 = ins.operands[0]
                        if a0.type == x86.X86_OP_REG:
                            lhs = ins.reg_name(a0.reg)
                        elif a0.mem.index:
                            # scratch() excludes both input registers. A stack
                            # base or relative displacement needs adjustment.
                            lhs = (ops.split(',', 1)[0] if a0.mem.base not in
                                   (0, x86.X86_REG_RIP, x86.X86_REG_RSP) else None)
                        else:
                            base = ins.reg_name(a0.mem.base) if a0.mem.base else None
                            disp = a0.mem.disp + (0x90 if a0.mem.base == x86.X86_REG_RSP else 0)
                            lhs = f'qword ptr [{base} + {disp:#x}]' if base else None
                        if lhs is None or a0.type == x86.X86_OP_MEM and a0.mem.base == x86.X86_REG_RIP:
                            todo[f'{ins.address:#x} {ins.mnemonic} {ins.op_str} ({mk})'] += 1
                            continue
                        body = push + [f'cmp {lhs}, {s1}'] + pop
                    else:  # compares against unmapped game vtables and the like: left as they are
                        todo[f'{ins.address:#x} {ins.mnemonic} {ins.op_str} ({mk})'] += 1
                        continue
                    text = '; '.join(body)
                if mk == 'zero':
                    idx = data_trace.setdefault(hex(v), len(data_trace))
                    if idx >= 1023:
                        raise ValueError('data trace overflow')
                    text = f'mov byte ptr [rip + {idx - len(cave) - 7}], 1; ' + text
                off, b = cave_add(text, ins.address + ins.size)
                cave_relocs.append((off + b.index(struct.pack('<Q', 0x1122334455667788)), rtype, rval))
                jmp_to_cave(ins.address, ins.size, off)
                handled[ins.address] = True

    # thunks the runtime calls through the menu's chain slots
    extra = {'acq_orig': low.thunk(0x4E735D0, 'i')}  # Xbox OnAcquire (this)

    # native handler tables in the menu's data (qwords the menu hands to its invoker)
    data_relocs = []
    for o in range(0xbdcf0, 0xbdcf0 + 0x5ab38 - 7, 8):
        v = int.from_bytes(menu[o:o + 8], 'little')
        if v in natives:
            data_relocs.append((o - 0x1000, 'low64n', binding(v, 'native', natives[v], 'i')))
        elif xmap.get(v, ('',))[0] == 'data':  # pointer tables into game data (blackout's region indices)
            data_relocs.append((o - 0x1000, 'xbox64', xmap[v][1]))

    for k, n in sorted(stats.items(), key=lambda kv: -kv[1]):
        print(f'{n:5} {k}')
    print('not rewritten:', sum(todo.values()))
    for k in list(todo)[:60]:
        print('   ', k)
    print('thunks', len(low.thunks), 'stubs', len(low.missing), 'cave', hex(len(cave)), 'low', hex(len(low.code)),
          'menu patches', len(menu_patches), 'relocs', len(menu_relocs), 'data relocs', len(data_relocs))
    if len(low.code) > LOW_TRACE:
        raise ValueError("low block overlaps coverage")
    for idx, ((rva, sig, target, source), off) in enumerate(low.thunks.items()):
        if source is not None:
            calls[hex(source)].update(trace=idx, reloc=target, value=rva)
    report = {'layout': L, 'data_trace': data_trace, 'missing': {hex(k): v[1] for k, v in low.missing.items()},
              'zero': {hex(k): n for k, n in zeros.most_common()}, 'unhandled': list(todo),
              'unknown': {hex(k): n for k, n in unknown.most_common()}, 'calls': calls}
    # Include code and data edits even when the thunk list is unchanged.
    payload = hashlib.sha256(cave)
    for site, data in menu_patches:
        payload.update(struct.pack('<IH', site, len(data)) + data)
    report['edits'] = payload.hexdigest()
    tag = int(hashlib.sha256(json.dumps(report, sort_keys=True).encode()).hexdigest()[:8], 16)
    report['tag'] = '%08x' % tag

    # patch.bin
    T_ = {'low32': 0, 'low32n': 1, 'xbox64': 2, 'low64': 3, 'low64n': 4, 'zero64': 5, 'adapter64': 6}
    W = {'menu': 0, 'cave': 1, 'low': 2}
    relocs = [(W['menu'], o, T_[t], v) for o, t, v in menu_relocs + data_relocs] + \
             [(W['cave'], o, T_[t], v) for o, t, v in cave_relocs] + [(W['low'], o, T_[t], v) for o, t, v in low.relocs]
    keys = ['entry', 'guard', 'flag', 'tramp', 'open', 'chain0', 'chain1', 'chain2', 'ours0', 'ours1', 'ours2', 'impA', 'impB',
            'impTable']
    b = bytearray(b'LPC7')
    b += struct.pack('<16Q', *[L[k] for k in keys], extra['acq_orig'], tag << 32 | len(low.thunks))
    b += struct.pack('<IIII', len(menu_patches), len(cave), len(low.code), len(relocs))
    for o, p in menu_patches:
        b += struct.pack('<IH', o, len(p)) + p
    b += cave + bytes(low.code)
    for w, o, t, v in relocs:
        b += struct.pack('<BBxxIQ', w, t, o, v)
    report['sha256'] = hashlib.sha256(b).hexdigest()
    with open(os.path.join(out, 'patch.json'), 'w') as f:
        json.dump(report, f, indent=1)
    open(os.path.join(out, 'patch.bin'), 'wb').write(b)


if __name__ == '__main__':
    main()
