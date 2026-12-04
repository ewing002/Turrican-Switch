// The game build this runtime runs (Turrican's main program, picked by its build ID) and the RomFS check.
// LAS Recomp kept per-version address tables here (GA(NAME)); Turrican has one build and no address table yet.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct GameVersion {
    const char *key;       // "v1_0"
    const char *label;     // "1.0"
    const char *build_id;  // the main program's build ID, upper-case hex (first 16 digits are enough to tell)
} GameVersion;

// The version for the game files in game_dir (exefs/main), or NULL; why says what's wrong.
bool game_version_select(const char *game_dir, char *why, size_t why_size);
const GameVersion *game_version(void);
const GameVersion *game_version_of(const char *game_dir);
const char *game_release_label(const char *exefs_dir, char *buf, size_t size);

// RomFS checks (services/fs.c): Turrican doesn't list its files, so every file counts and none is missing.
uint64_t game_romfs_bytes(const GameVersion *v);  // 0: unknown
typedef struct GameRomfsCheck GameRomfsCheck;
GameRomfsCheck *game_romfs_check_begin(const GameVersion *v);
bool game_romfs_check_file(GameRomfsCheck *c, const char *rel, uint64_t size, uint64_t *bytes);
int game_romfs_check_end(GameRomfsCheck *c);
bool game_romfs_exefs_copy(const char *game_dir, const char *rel, uint64_t size);

#ifdef __cplusplus
}
#endif
