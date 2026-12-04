"""Turrican: the supported builds and the per-instruction changes gen.py applies to main.

HOOKS:   guest address -> (original instruction word, branch targets, name): the instruction calls rt_hook().
PATCHES: guest address -> function(gen, addr) returning the C that replaces that one instruction.

The three games (Turrican Flashback, Turrican Anthology Vol. I and Vol. II) share one engine, so the sites are
found in each build's own code (for_module): from a string the site uses, then the instruction pattern next to it.
A site that isn't found is reported and left out (the game then runs without that change).
"""
import struct
import sys

# main's NSO build ID (module id, first 8 bytes) -> the game and release it is. Another build is refused.
VERSIONS = {
    '995E954E8606F40F': 'Turrican Flashback 1.0',
    '42197C234FA9AF6D': 'Turrican Flashback',
    '10B0517E984211B0': 'Turrican Anthology Vol. I',
    '1639C5E84854A6DF': 'Turrican Anthology Vol. II',
}


def select_build_id(build_id):
    want = build_id.upper()[:16]
    if want in VERSIONS:
        return VERSIONS[want]
    raise SystemExit(f'main: unknown build {want} (supported: {", ".join(VERSIONS)})')


# ---- finding sites ---------------------------------------------------------------------------------------------
def _strings(m, text):
    """Image offsets of a NUL-terminated string in the module's read-only data."""
    img, lo, n = m.nso.image, m.nso.rodata[0], m.nso.rodata[1]
    out, at = [], img.find(text, lo, lo + n)
    while at >= 0:
        out.append(at)
        at = img.find(text, at + 1, lo + n)
    return out


def _adrp_add(m, off):
    """(adrp image offset, add image offset, register) for every adrp + add that makes image offset `off`."""
    img, t0, tn = m.nso.image, m.nso.text[0], m.nso.text[1]
    out = []
    for a in range(t0, t0 + tn - 4, 4):
        w = struct.unpack_from('<I', img, a)[0]
        if (w & 0x9F000000) != 0x90000000:
            continue
        imm = ((w >> 29) & 3) | (((w >> 5) & 0x7FFFF) << 2)
        if imm & (1 << 20):
            imm -= 1 << 21
        page = (a & ~0xFFF) + (imm << 12)
        rd = w & 31
        for b in range(a + 4, min(a + 64, t0 + tn), 4):  # (the add may come a few instructions later)
            w2 = struct.unpack_from('<I', img, b)[0]
            if (w2 & 0xFFC00000) == 0x91000000 and (w2 >> 5) & 31 == rd and page + ((w2 >> 10) & 0xFFF) == off:
                out.append((a, b, rd))
                break
    return out


def _cstr(m, off):
    img = m.nso.image
    end = img.find(b'\0', off)
    return bytes(img[off:end])


def _add_parts(w):
    return w & 31, (w >> 5) & 31, (w >> 10) & 0xFFF  # rd, rn, imm12


def _button_folder_sites(m, base):
    """The frontend loads its 30 button icons from romfs buttons/<platform>/<name>.png with the platform "nx"; the
    Switch releases ship the PlayStation (ps4) and Xbox (xbox) sets too, under the same names (by position: CROSS is
    the bottom button). The add that makes the "nx" string's address asks runtime/hle/button_icons.c instead, which
    picks the set of the connected controller (or the prompts setting)."""
    sites = {}
    img = m.nso.image
    lo, n = m.nso.rodata
    fmts, at = [], img.find(b'buttons/%s/', lo, lo + n)  # (Flashback: buttons/%s/%s.png, Anthology: buttons/%s/%s%s.png)
    while at >= 0:
        if img[at - 1] == 0:
            fmts.append(at)
        at = img.find(b'buttons/%s/', at + 1, lo + n)
    for fmt in fmts:
        for _, add_at, _ in _adrp_add(m, fmt):
            # the platform string's adrp + add within the next 16 instructions: a 2-letter string ("nx")
            for a in range(add_at + 4, add_at + 64, 4):
                w = struct.unpack_from('<I', img, a)[0]
                if (w & 0x9F000000) != 0x90000000:
                    continue
                rd = w & 31
                imm = ((w >> 29) & 3) | (((w >> 5) & 0x7FFFF) << 2)
                if imm & (1 << 20):
                    imm -= 1 << 21
                page = (a & ~0xFFF) + (imm << 12)
                for b in range(a + 4, a + 32, 4):
                    w2 = struct.unpack_from('<I', img, b)[0]
                    if (w2 & 0xFFC00000) == 0x91000000 and (w2 >> 5) & 31 == rd and \
                            _cstr(m, page + ((w2 >> 10) & 0xFFF)) == b'nx':
                        prd, prn, pimm = _add_parts(w2)

                        def emit(gen, at, word=w2, rd=prd, rn=prn, imm=pimm):
                            if gen.word(at) != word:
                                raise ValueError(f'button folder patch {at:#x}: instruction changed')
                            return (f'{{ extern uint64_t rt_button_folder(uint64_t); c->x[{rd}] = '
                                    f'rt_button_folder(c->x[{rn}] + {imm:#x}ull); }}'
                                    '  /* "nx" in buttons/%s/%s.png: runtime/hle/button_icons.c */')
                        sites[base + b] = emit
                        break
    return sites


# The rewinder keeps up to 1 GB of LZ4-compressed states (about 30 minutes of play). It evicts the oldest while the
# total is above 0x40000000. Its allocator maps a 64 KB page per 128 KB of address space, so that means more than
# 2 GB of address space on top of the ~2.3 GB the game already uses, and 1 GB of the PC's memory. 256 MB is still
# about 7 minutes of rewind. Both instructions that make the limit, `movk wN, #0x4000, lsl #16` (with a `mov wN, #1`
# before it: 0x40000001, the "above" test) and `mov wN, #0x40000000` (the eviction loop's), give 0x10000000 instead.
REWIND_LIMIT = 0x10000000


def _rewind_limit_sites(m, base):
    sites = {}
    img = m.nso.image
    for s in _strings(m, b'FAILED LZ4 COMPR IN REWINDER\0'):
        for _, add_at, _ in _adrp_add(m, s):
            # (Flashback: the limit is 0x14c-0x130 bytes before the error message's address)
            for a in range(add_at - 0x400, add_at, 4):
                w = struct.unpack_from('<I', img, a)[0]
                if (w & 0xFFFFFFE0) == 0x72A80000:  # movk wN, #0x4000, lsl #16
                    def test(gen, at, word=w):
                        if gen.word(at) != word:
                            raise ValueError(f'rewind limit patch {at:#x}: instruction changed')
                        rd = word & 31
                        return (f'c->x[{rd}] = (uint32_t)(((uint32_t)c->x[{rd}] & 0xffffu) | {REWIND_LIMIT:#x}u);'
                                '  /* the rewinder\'s limit: tools/patches.py REWIND_LIMIT */')
                    sites[base + a] = test
                elif (w & 0xFFFFFFE0) == 0x320203E0:  # mov wN, #0x40000000
                    def evict(gen, at, word=w):
                        if gen.word(at) != word:
                            raise ValueError(f'rewind limit patch {at:#x}: instruction changed')
                        return f'c->x[{word & 31}] = {REWIND_LIMIT:#x}u;  /* the rewinder\'s limit: tools/patches.py REWIND_LIMIT */'
                    sites[base + a] = evict
            if sites:
                continue
            # Turrican Anthology (512 MB, `lsr xN, xM, #29`: total >> 29 != 0) and the newer Flashback build (1 GB,
            # `lsr #30`): twice, after the compressor's last branch to its error (the error's adrp is a cold block of
            # its own). They shift by 28 instead (256 MB).
            err, t0, tn = add_at - 4, m.nso.text[0], m.nso.text[1]
            for a in range(t0, t0 + tn, 4):
                w = struct.unpack_from('<I', img, a)[0]
                if (w & 0x7F000000) != 0x34000000 and (w & 0xFF000010) != 0x54000000:  # cbz, b.cond
                    continue
                imm = (w >> 5) & 0x7FFFF
                if imm & (1 << 18):
                    imm -= 1 << 19
                if a + imm * 4 != err:
                    continue
                for b in range(a + 4, a + 0x100, 4):
                    w2 = struct.unpack_from('<I', img, b)[0]
                    # lsr xd, xn, #29 / #30 (ubfm xd, xn, #sh, #63)
                    if (w2 & 0xFFFFFC00) in (0xD35DFC00, 0xD35EFC00):
                        def shift(gen, at, word=w2):
                            if gen.word(at) != word:
                                raise ValueError(f'rewind limit patch {at:#x}: instruction changed')
                            rd, rn = word & 31, (word >> 5) & 31
                            return (f'c->x[{rd}] = c->x[{rn}] >> 28;  /* the rewinder\'s limit, 256 MB '
                                    '(tools/patches.py _rewind_limit_sites) */')
                        sites[base + b] = shift
    return sites


def _branch_target(w, a):
    """The target of a b/bl at image offset a, or None."""
    if (w & 0x7C000000) != 0x14000000:
        return None
    imm = w & 0x3FFFFFF
    if imm & (1 << 25):
        imm -= 1 << 26
    return a + imm * 4


def _intro_video_sites(m, base):
    """Turrican Anthology opens with splash/inin.mp4 (romfs splash/inin.mp4.ivf, VP9), played through the Switch's
    hardware decoder (the multimedia library, movie::Decoder), which the PC port doesn't have: the decoder's
    configure call is through a vtable the host stub never fills in. The splash step that plays it is skipped
    instead: its constructor doesn't make the player, and its update (vtable slot 2) calls the movie player's update, then reports done when the player is
    gone (`ldr x0, [xN, #0x20]` / cbz) or finished: the call becomes nothing and the player reads as gone.
    Turrican Flashback has no such step (0 sites)."""
    sites = {}
    img = m.nso.image
    rel = {off: add for off, typ, sym, add in m.nso.relocs if typ == 1027}  # R_RELATIVE
    for s in _strings(m, b'splash/inin.mp4\0'):
        if img[s - 1] != 0:
            continue
        for _, add_at, _ in _adrp_add(m, s):
            # the step's constructor call, then its vtable's adrp + add (stored to the object)
            ctor = next((a for a in range(add_at + 4, add_at + 32, 4)
                         if _branch_target(struct.unpack_from('<I', img, a)[0], a) is not None), None)
            if ctor is None:
                continue
            vt = None
            for a in range(ctor + 4, ctor + 32, 4):
                w = struct.unpack_from('<I', img, a)[0]
                if (w & 0x9F000000) == 0x90000000:
                    imm = ((w >> 29) & 3) | (((w >> 5) & 0x7FFFF) << 2)
                    if imm & (1 << 20):
                        imm -= 1 << 21
                    w2 = struct.unpack_from('<I', img, a + 4)[0]
                    if (w2 & 0xFFC00000) == 0x91000000 and (w2 >> 5) & 31 == w & 31:
                        vt = (a & ~0xFFF) + (imm << 12) + ((w2 >> 10) & 0xFFF)
                    break
            update = rel.get(vt + 16) if vt is not None else None
            if update is None:
                continue
            # The constructor makes the player (which opens the .ivf and creates the decoder) with its first call,
            # stores it at +0x20 and calls its slot 12: `bl <make>; str x0, [xN, #0x20]; ldr x8, [x0];
            # ldr x8, [x8, #0x60]; blr x8`. The player stays null instead (the destructor checks for that).
            target = _branch_target(struct.unpack_from('<I', img, ctor)[0], ctor)
            for a in range(target, target + 0x80, 4):
                w = struct.unpack_from('<I', img, a)[0]
                if (w & 0xFC000000) != 0x94000000:
                    continue
                rest = struct.unpack_from('<4I', img, a + 4)
                if (rest[0] & 0xFFFFFC1F) != 0xF9001000 or rest[1:] != (0xF9400008, 0xF9403108, 0xD63F0100):
                    break

                def no_make(gen, at, word=w):
                    if gen.word(at) != word:
                        raise ValueError(f'intro video patch {at:#x}: instruction changed')
                    return 'c->x[0] = 0;  /* the intro video player is not made (tools/patches.py _intro_video_sites) */'
                sites[base + a] = no_make
                for k, word in enumerate(rest[1:]):
                    def nothing(gen, at, word=word):
                        if gen.word(at) != word:
                            raise ValueError(f'intro video patch {at:#x}: instruction changed')
                        return '/* no intro video player: its call is skipped (tools/patches.py) */'
                    sites[base + a + 8 + 4 * k] = nothing
                break
            for a in range(update, update + 32, 4):
                w = struct.unpack_from('<I', img, a)[0]
                if (w & 0xFC000000) != 0x94000000:  # the first bl: the player's update
                    continue
                w2 = struct.unpack_from('<I', img, a + 4)[0]
                if (w2 & 0xFFFFFC1F) != 0xF9401000:  # ldr x0, [xN, #0x20]: the player
                    break

                def skip_call(gen, at, word=w):
                    if gen.word(at) != word:
                        raise ValueError(f'intro video patch {at:#x}: instruction changed')
                    return '/* the intro video\'s player update: skipped (tools/patches.py _intro_video_sites) */'

                def no_player(gen, at, word=w2):
                    if gen.word(at) != word:
                        raise ValueError(f'intro video patch {at:#x}: instruction changed')
                    return 'c->x[0] = 0;  /* no intro video player: the splash step is done (tools/patches.py) */'
                sites[base + a] = skip_call
                sites[base + a + 4] = no_player
                break
    return sites


def _extras_sites(m, base):
    """Turrican Anthology's game list (GameProcess::GameSelectMenu) enables its Gallery and Bonus Jukebox from a
    global flag that only the game's hidden debug code sets (it also adds a Debug Menu; Vol. II also opens them with
    three achievements). The constructor stores the result in the menu, `strb wN, [x0, #0x98]`, shortly after
    storing the vtable. That store goes through runtime/hle/cheats.c rt_extras_unlocked (the launcher's
    unlock_extras setting), which leaves the global flag, and with it the Debug Menu, alone. Turrican Flashback has no game list (0 sites)."""
    sites = {}
    img = m.nso.image
    rel = {off: add for off, typ, sym, add in m.nso.relocs if typ == 1027}  # R_RELATIVE
    by_target = {}
    for off, add in rel.items():
        by_target.setdefault(add, []).append(off)
    name = img.find(b'N11GameProcess14GameSelectMenuE\0')
    if name < 0:
        return sites
    for ti_name_slot in by_target.get(name, []):
        for vt_slot in by_target.get(ti_name_slot - 8, []):  # typeinfo {vptr, name}; vtable {offset, typeinfo, fns}
            for _, add_at, _ in _adrp_add(m, vt_slot + 8):
                for a in range(add_at + 4, add_at + 0x80, 4):
                    w = struct.unpack_from('<I', img, a)[0]
                    if (w & 0xFFFFFFE0) != (0x39000000 | (0x98 << 10)):  # strb wN, [x0, #0x98]
                        continue
                    rt = w & 31

                    def store(gen, at, word=w, rt=rt):
                        if gen.word(at) != word:
                            raise ValueError(f'extras patch {at:#x}: instruction changed')
                        return (f'{{ extern uint64_t rt_extras_unlocked(uint64_t); *(uint8_t *)(uintptr_t)(c->x[0] + 0x98) = '
                                f'(uint8_t)rt_extras_unlocked(c->x[{rt}] & 0xff); }}'
                                '  /* Gallery / Bonus Jukebox: runtime/hle/cheats.c */')
                    sites[base + a] = store
                    break
    return sites


def for_module(m, base):
    """(HOOKS, PATCHES) for this build of main."""
    patches = {}
    for name, find, want in (('button icons', _button_folder_sites, (1,)), ('rewind limit', _rewind_limit_sites, (2,)),
                             ('intro video', _intro_video_sites, (0, 6)), ('extras', _extras_sites, (0, 1))):
        found = find(m, base)
        print(f'main: {name}: {len(found)} site(s) {", ".join(f"{a:#x}" for a in sorted(found))}', file=sys.stderr)
        if len(found) not in want:
            print(f'main: {name}: expected {want} site(s): left out', file=sys.stderr)
            continue
        patches.update(found)
    return {}, patches
