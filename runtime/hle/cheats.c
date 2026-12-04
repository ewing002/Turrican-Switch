// Cheats applied once per frame on the game's main thread (runtime/hle/input.c fill_state).
//
// LARECOMP_POKE8="<main offset hex>=<byte hex>,..." (diagnostics): writes those bytes of main's image every frame.
#include <stdlib.h>
#include <string.h>

#include "../rt.h"
#include "../settings.h"

// Turrican Anthology's game list enables its Gallery and Bonus Jukebox from a flag only the game's hidden debug code
// sets (the same flag also adds a Debug Menu). The list's constructor reads that flag through here
// (tools/patches.py _extras_sites): with unlock_extras on (the launcher's "Minden extra feloldása") the two open,
// and the Debug Menu stays away.
uint64_t rt_extras_unlocked(uint64_t game_flag) {
    static int logged;
    if (g_settings.unlock_extras && !logged++) LOG("[cheats] Gallery and Bonus Jukebox unlocked (unlock_extras)\n");
    return g_settings.unlock_extras ? 1 : game_flag;
}

void cheats_tick(void) {
    static int parsed;
    static struct { uint64_t off; uint8_t val; } pokes[16];
    static int npokes;
    if (!parsed) {
        parsed = 1;
        const char *e = getenv("LARECOMP_POKE8");
        while (e && *e && npokes < 16) {
            char *end;
            uint64_t off = strtoull(e, &end, 16);
            if (*end != '=') break;
            pokes[npokes].off = off;
            pokes[npokes].val = (uint8_t)strtoul(end + 1, &end, 16);
            LOG("[cheats] poke main+%llx = %02x\n", (unsigned long long)off, pokes[npokes].val);
            npokes++;
            e = *end == ',' ? end + 1 : end;
        }
    }
    for (int i = 0; i < npokes; i++) *(volatile uint8_t *)(uintptr_t)(MAIN_BASE + pokes[i].off) = pokes[i].val;
}
