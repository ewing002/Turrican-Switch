"""Write no-op definitions for symbols the trimmed runtime still references (LAS Recomp features that were removed).

Usage: python -I tools/make_stubs.py <undefined.txt> <las_runtime_dir> <out.c> <out.cpp>

For each name, the original definition is looked up in LAS Recomp's sources: its signature is kept and the body
returns a zero value of the return type. Variables keep their type, zero-initialised.
"""
import os
import re
import sys


def sources(root):
    for d, _, files in os.walk(root):
        for f in files:
            if f.endswith(('.c', '.cpp', '.mm')):
                yield os.path.join(d, f)


def find_def(name, files):
    """(kind, text, lang) where kind is 'fn' or 'var'."""
    pat_fn = re.compile(r'^(?!static\b)(?:extern\s+"C"\s+)?([A-Za-z_][\w\s\*]*?[\s\*])' + re.escape(name) +
                        r'\s*\(([^)]*)\)\s*\{', re.M)
    pat_var = re.compile(r'^(?!static\b)((?:_Atomic\s+|volatile\s+|const\s+)*[A-Za-z_][\w\s\*]*?[\s\*])' + re.escape(name) +
                         r'(\s*\[[^\]]*\](?:\s*\[[^\]]*\])*)?\s*(=|;)', re.M)
    for path, text in files:
        m = pat_fn.search(text)
        if m:
            return 'fn', (m.group(1).strip(), m.group(2).strip()), 'cpp' if path.endswith('.mm') else 'c'
    for path, text in files:
        m = pat_var.search(text)
        if m:
            return 'var', (m.group(1).strip(), m.group(2) or ''), 'cpp' if path.endswith('.mm') else 'c'
    return None


def zero_return(ret):
    r = re.sub(r'\bextern\b|\binline\b|"C"', '', ret).strip()
    if r == 'void':
        return ''
    if '*' in r:
        return ' return 0;'
    if r in ('bool', 'int', 'unsigned', 'uint8_t', 'uint16_t', 'uint32_t', 'uint64_t', 'int32_t', 'int64_t', 'float',
             'double', 'size_t', 'char', 'long'):
        return ' return 0;'
    return f' {r} z_; memset(&z_, 0, sizeof z_); return z_;'


# Stubs whose neutral answer isn't zero: pass-through filters, data the caller goes on to use, "no change" factors.
OVERRIDES = {
    'dpad_items_input': 'uint64_t dpad_items_input(uint64_t b) { return b; }\n',
    'pets_menu_input': 'uint64_t pets_menu_input(uint64_t b, int32_t st[4]) { (void)st; return b; }\n',
    'tracker_map_input': 'uint64_t tracker_map_input(uint64_t b, int32_t st[4]) { (void)st; return b; }\n',
    'interp_cbuf': ('const void *interp_cbuf(int stage, int k, int slot, const void *src, uint64_t size, uint64_t used) '
                    '{ (void)stage; (void)k; (void)slot; (void)size; (void)used; return src; }\n'),
    'interp_texentry': ('const void *interp_texentry(int stage, int i, const void *entry, uint32_t size) '
                        '{ (void)stage; (void)i; (void)size; return entry; }\n'),
    'widescreen_present_crop': ('void widescreen_present_crop(uint64_t frame, double shape, float crop[4], double *vx, '
                                'double *vy, double *vw, double *vh) { (void)frame; (void)shape; (void)vx; (void)vy; '
                                '(void)vw; (void)vh; crop[0] = crop[1] = 0, crop[2] = crop[3] = 1; }\n'),
    'widescreen_effect_stretch': 'float widescreen_effect_stretch(uint64_t fs_hash) { (void)fs_hash; return 1.0f; }\n',
    'texpatch_identify': 'int texpatch_identify(const NvnTexture *t) { (void)t; return -1; }\n',
    'world_on_screen': 'bool world_on_screen(void) { return true; }\n',
    'game_level_name': 'const char *game_level_name(void) { return ""; }\n',  # (callers strcmp / walk it)
    'interp_wanted': 'int interp_wanted(void) { return 0; }\n',
    'g_interp_log': 'bool g_interp_log;\n',
    'g_interp_replaying': 'bool g_interp_replaying;\n',
    'g_stick_lx': 'int32_t g_stick_lx, g_stick_ly;\n',
    'g_stick_ly': '',
    'g_test_lx': 'int32_t g_test_lx, g_test_ly;\n',
    'g_test_ly': '',
    'g_test_buttons': 'uint64_t g_test_buttons, g_test_buttons_until;\n',
    'g_test_buttons_until': '',
}
OVERRIDES_CPP = {
    'preview_draw': ('bool preview_draw(float scale, ImFont *font, ImFont *font_big, void (*page)(void)) '
                     '{ (void)scale; (void)font; (void)font_big; (void)page; return false; }\n'),
}


def main():
    undef, las, out_c, out_cpp = sys.argv[1:5]
    files = [(p, open(p, encoding='utf-8', errors='replace').read()) for p in sources(las)]
    c, cpp, missing = [], [], []
    for line in open(undef):
        name = line.strip()
        if not name:
            continue
        cxx = '(' in name
        base = name.split('(')[0]
        if base in OVERRIDES_CPP:
            cpp.append(OVERRIDES_CPP[base])
            continue
        if base in OVERRIDES:
            c.append(OVERRIDES[base])
            continue
        d = find_def(base, files)
        if not d:
            missing.append(name)
            continue
        kind, sig, lang = d
        if cxx:
            lang = 'cpp'
        if kind == 'fn':
            ret, args = sig
            ret = re.sub(r'\bextern\s+"C"\s*', '', ret).strip()
            ret = re.sub(r'^(GAMELIB_EXPORT|__attribute__\(\([^)]*\)\))\s*', '', ret)
            body = zero_return(ret)
            unused = ''.join(f' (void){a};' for a in re.findall(r'(\w+)\s*(?:\[[^\]]*\])?\s*(?:,|$)', args)
                             if args not in ('', 'void') and a not in ('void',))
            text = f'{ret} {base}({args}) {{{unused}{body} }}\n'
        else:
            typ, arr = sig
            typ = re.sub(r'^extern\s+', '', typ)
            text = f'{typ} {base}{arr};\n'
        if lang == 'cpp' and not cxx:
            text = 'extern "C" ' + text  # (called from C, or declared extern "C" by its C++ callers)
        (cpp if lang == 'cpp' else c).append(text)
    hdr = ('// Generated by tools/make_stubs.py: no-op stand-ins for LAS Recomp features that turrican_switch_pc removed.\n'
           '// Each keeps the original signature; delete a stub once nothing calls it any more.\n')
    inc = '#include <stdbool.h>\n#include <stddef.h>\n#include <stdint.h>\n#include <string.h>\n'
    with open(out_c, 'w', newline='\n') as f:
        f.write(hdr + inc + '#include <vulkan/vulkan.h>\n#include "rt.h"\n#include "settings.h"\n#include "nvn/nvn.h"\n'
                '#include "cosmetic_colour.h"\n#include "nvn/texpatch.h"\n#include "nvn/weather.h"\n'
                '#include "nvn/recolour.h"\n\n' + ''.join(c))
    with open(out_cpp, 'w', newline='\n') as f:
        f.write(hdr + inc + '#include "imgui.h"\n\n' + ''.join(cpp))
    print(f'{len(c)} C stubs, {len(cpp)} C++ stubs, {len(missing)} not found: {missing}')


if __name__ == '__main__':
    main()
