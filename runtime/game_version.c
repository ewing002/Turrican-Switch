// The supported Turrican build (game_addresses.h).
#include "game_addresses.h"

#include <stdio.h>
#include <string.h>

// The three games share one engine and one runtime; each build has its own recompiled library (turgame_<build>.dll)
static const GameVersion VERSIONS[] = {
    {"flashback_1_0", "Turrican Flashback 1.0", "995E954E8606F40F"},
    {"flashback", "Turrican Flashback", "42197C234FA9AF6D"},
    {"anthology_1", "Turrican Anthology Vol. I", "10B0517E984211B0"},
    {"anthology_2", "Turrican Anthology Vol. II", "1639C5E84854A6DF"},
};
static const GameVersion *g_version;

// exefs/main's module id (NSO header +0x40), first 8 bytes as upper-case hex; false when it isn't an NSO.
static bool main_build_id(const char *game_dir, char hex[17]) {
    char path[1100];
    unsigned char hdr[0x60];
    snprintf(path, sizeof path, "%s/exefs/main", game_dir);
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    bool ok = fread(hdr, 1, sizeof hdr, f) == sizeof hdr && !memcmp(hdr, "NSO0", 4);
    fclose(f);
    if (!ok) return false;
    for (int i = 0; i < 8; i++) snprintf(hex + i * 2, 3, "%02X", hdr[0x40 + i]);
    return true;
}

const GameVersion *game_version_of(const char *game_dir) {
    char hex[17];
    if (!game_dir || !main_build_id(game_dir, hex)) return NULL;
    for (size_t i = 0; i < sizeof VERSIONS / sizeof *VERSIONS; i++)
        if (!strcmp(VERSIONS[i].build_id, hex)) return &VERSIONS[i];
    return NULL;
}

bool game_version_select(const char *game_dir, char *why, size_t why_size) {
    char hex[17];
    if (!game_dir || !main_build_id(game_dir, hex)) {
        if (why) snprintf(why, why_size, "%s/exefs/main is missing or isn't a Switch program", game_dir ? game_dir : "?");
        return false;
    }
    g_version = game_version_of(game_dir);
    if (!g_version && why) snprintf(why, why_size, "unsupported game build %s", hex);
    return g_version != NULL;
}

const GameVersion *game_version(void) { return g_version; }

const char *game_release_label(const char *exefs_dir, char *buf, size_t size) {
    (void)exefs_dir;
    snprintf(buf, size, "%s", g_version ? g_version->label : "unknown");
    return buf;
}

uint64_t game_romfs_bytes(const GameVersion *v) { (void)v; return 0; }
GameRomfsCheck *game_romfs_check_begin(const GameVersion *v) { (void)v; return NULL; }
bool game_romfs_check_file(GameRomfsCheck *c, const char *rel, uint64_t size, uint64_t *bytes) {
    (void)c; (void)rel;
    if (bytes) *bytes += size;
    return true;
}
int game_romfs_check_end(GameRomfsCheck *c) { (void)c; return 0; }
bool game_romfs_exefs_copy(const char *game_dir, const char *rel, uint64_t size) {
    (void)game_dir; (void)rel; (void)size;
    return false;
}

// The window's title: the running game's name.
const char *rt_window_title(void) { return g_version ? g_version->label : "Turrican"; }
