// Loads the recompiled game code library (runtime/gamelib.h).
#include "gamelib.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "paths.h"
#include "rt.h"

static const GameLibTables *g_tables;
static char g_error[256];

// The library's id file (<library>.id, written next to it by the build): its id (gamelib_full_id), read without
// loading it.
static bool id_matches(const char *lib, const char *want) {
    char path[1100], id[128] = {0};
    snprintf(path, sizeof path, "%s.id", lib);
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    size_t n = fread(id, 1, sizeof id - 1, f);
    fclose(f);
    while (n && (id[n - 1] == '\n' || id[n - 1] == '\r')) id[--n] = 0;
    return !strcmp(id, want);
}

static bool exists(const char *p) {
    FILE *f = fopen(p, "rb");
    if (f) fclose(f);
    return f != NULL;
}

// The library this CPU runs: the x86-64-v3 build, or on an older CPU (or LARECOMP_CPU_COMPAT=1) the v2 one
static const char *lib_name(void) {
#if defined(GAMELIB_NAME_COMPAT) && (defined(__x86_64__) || defined(_M_X64))
    static int compat = -1;
    if (compat < 0) {
        const char *e = getenv("LARECOMP_CPU_COMPAT");
        __builtin_cpu_init();
        compat = e && *e ? atoi(e) != 0
                         : !(__builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") && __builtin_cpu_supports("bmi2"));
        if (compat) LOG("[gamelib] CPU without AVX2/FMA/BMI2 (or LARECOMP_CPU_COMPAT): %s\n", GAMELIB_NAME_COMPAT);
    }
    return compat ? GAMELIB_NAME_COMPAT : GAMELIB_NAME;
#else
    return GAMELIB_NAME;
#endif
}

// The places to look, in order (gamelib.h). Returns how many were filled.
static int candidates(const char *game_dir, char out[5][1100]) {
    int n = 0;
    const char *env = getenv("LARECOMP_GAME_LIB");
    if (env && *env) snprintf(out[n++], 1100, "%s", env);
    char exe_side[1024];
#if !PLAT_IOS && defined(_WIN32)
    // Each game (Turrican Flashback, Anthology Vol. I, Vol. II) has its own library, named after its main's build id
    // (tools/build_game.sh): turgame_<id>.dll / turgame_<id>_v2.dll next to the exe, before the plain turgame.dll
    char full[GAMELIB_FULL_ID_SIZE];
    const char *dash = game_dir && gamelib_full_id(game_dir, full, sizeof full) ? strrchr(full, '-') : NULL;
    if (dash) {
        char name[64];
        snprintf(name, sizeof name, "turgame_%s%s.dll", dash + 1, strcmp(lib_name(), GAMELIB_NAME) ? "_v2" : "");
        if (rt_resource(name, NULL, exe_side, sizeof exe_side) && exists(exe_side)) snprintf(out[n++], 1100, "%s", exe_side);
    }
#endif
#if PLAT_IOS
    // the embedded framework (tools/bundle_ios.sh): the only place iOS runs code from
    if (rt_resource("Frameworks/LASGame.framework/LASGame", NULL, exe_side, sizeof exe_side))
        snprintf(out[n++], 1100, "%s", exe_side);
    (void)game_dir;
#else
    if (rt_resource(lib_name(), NULL, exe_side, sizeof exe_side) && exists(exe_side))
        snprintf(out[n++], 1100, "%s", exe_side);
    if (game_dir) snprintf(out[n++], 1100, "%s/%s", game_dir, lib_name());
#endif
    return n;
}

bool gamelib_present(const char *game_dir) {
    if (g_tables) return true;
    char want[GAMELIB_FULL_ID_SIZE];
    if (!game_dir || !gamelib_full_id(game_dir, want, sizeof want)) return false;
    char c[5][1100];
    int n = candidates(game_dir, c);
    for (int i = 0; i < n; i++)
        if (exists(c[i]) && id_matches(c[i], want)) return true;
    return false;
}

#ifdef __ANDROID__
// Android mounts shared storage (the data folder, where the setup builds the library) noexec: dlopen refuses a library
// there. It is loaded from a copy in the app's internal storage, made again when the built one changed (its size and
// time, kept next to the copy).
#include <SDL3/SDL.h>
#include <sys/stat.h>
static const char *loadable_copy(const char *path) {
    static char dst[1100];
    const char *in = SDL_GetAndroidInternalStoragePath();
    struct stat st;
    if (!in || stat(path, &st) != 0) return path;
    snprintf(dst, sizeof dst, "%s/%s", in, GAMELIB_NAME);
    if (!strcmp(dst, path)) return path;
    char stamp[1200], want[64], have[64] = "";
    snprintf(stamp, sizeof stamp, "%s.from", dst);
    snprintf(want, sizeof want, "%lld:%lld", (long long)st.st_size, (long long)st.st_mtime);
    FILE *f = fopen(stamp, "rb");
    if (f) { size_t n = fread(have, 1, sizeof have - 1, f); have[n] = 0; fclose(f); }
    if (strcmp(have, want) || !exists(dst)) {
        char tmp[1200];
        snprintf(tmp, sizeof tmp, "%s.tmp", dst);
        FILE *a = fopen(path, "rb"), *b = fopen(tmp, "wb");
        bool ok = a && b;
        static char buf[1 << 20];
        for (size_t n; ok && (n = fread(buf, 1, sizeof buf, a)) > 0;) ok = fwrite(buf, 1, n, b) == n;
        if (a) fclose(a);
        if (b) ok &= fclose(b) == 0;
        if (!ok || rename(tmp, dst) != 0) { remove(tmp); LOG("[gamelib] couldn't copy %s to %s\n", path, dst); return path; }
        if ((f = fopen(stamp, "wb"))) { fputs(want, f); fclose(f); }
        LOG("[gamelib] copied to internal storage to load it: %s\n", dst);
    }
    return dst;
}
#endif

#if PLAT_IOS
bool gamelib_built_for(char *out, size_t size) {
    char c[5][1100];
    int n = candidates(NULL, c);
    for (int i = 0; i < n; i++) {
        char path[1100], id[128] = {0};
        snprintf(path, sizeof path, "%s.id", c[i]);
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        size_t k = fread(id, 1, sizeof id - 1, f);
        fclose(f);
        while (k && (id[k - 1] == '\n' || id[k - 1] == '\r')) id[--k] = 0;
        char *dash = strrchr(id, '-');
        if (!dash || (size_t)(dash - id) != strlen(GAMELIB_ID) || strncmp(id, GAMELIB_ID, dash - id)) continue;
        snprintf(out, size, "%s", dash + 1);
        return true;
    }
    return false;
}
#endif

static const GameLibTables *open_lib(const char *path, const char *want) {
#ifdef __ANDROID__
    path = loadable_copy(path);
#endif
#ifdef _WIN32
    HMODULE h = LoadLibraryA(path);
    if (!h) { snprintf(g_error, sizeof g_error, "can't load %s (error %lu)", path, GetLastError()); return NULL; }
    GameLibEntry entry = (GameLibEntry)(void *)GetProcAddress(h, GAMELIB_ENTRY);
#else
    void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!h) { snprintf(g_error, sizeof g_error, "%s", dlerror()); return NULL; }
    GameLibEntry entry = (GameLibEntry)dlsym(h, GAMELIB_ENTRY);
#endif
    if (!entry) { snprintf(g_error, sizeof g_error, "%s: not game code", path); return NULL; }
    const GameLibTables *t = entry();
    if (!t || t->abi != GAMELIB_ABI || !t->id || strcmp(t->id, want)) {
        snprintf(g_error, sizeof g_error, "%s was built for another version", path);
        return NULL;  // (left loaded: nothing of it runs)
    }
#if defined(LARECOMP_DYN_BASE) && !defined(_WIN32)
    // its addresses follow the guest window wherever it is (gen.py --dyn-base: lasgame_gb; rt.h)
    void (*set_base)(uint64_t) = (void (*)(uint64_t))dlsym(h, "lasgame_set_guest_base");
    if (!set_base) {
        snprintf(g_error, sizeof g_error, "%s wasn't generated for a moving guest window (gen.py --dyn-base)", path);
        return NULL;
    }
    set_base(GUEST_LO);
#endif
    return t;
}

bool gamelib_load(const char *game_dir, char *why, size_t why_size) {
    static bool tried;
    if (!tried) {
        tried = true;
        snprintf(g_error, sizeof g_error, "the game code hasn't been built: set up the game files on the start screen");
        char want[GAMELIB_FULL_ID_SIZE] = "";
        if (!game_dir || !gamelib_full_id(game_dir, want, sizeof want)) {
            snprintf(g_error, sizeof g_error, "the game files' exefs/main is missing or unreadable");
            if (why) snprintf(why, why_size, "%s", g_error);
            return false;
        }
        char c[5][1100];
        int n = candidates(game_dir, c);
        const char *env = getenv("LARECOMP_GAME_LIB");
        for (int i = 0; i < n && !g_tables; i++) {
            if (!exists(c[i])) continue;
            bool given = i == 0 && env && *env;  // LARECOMP_GAME_LIB: loaded as given, the library's own id decides
            if (!given && !id_matches(c[i], want)) {
                snprintf(g_error, sizeof g_error, "%s was built for another version", c[i]);
                continue;
            }
            g_tables = open_lib(c[i], want);
            if (g_tables) LOG("[gamelib] %s (%llu + %llu functions)\n", c[i], (unsigned long long)*g_tables->main_count,
                              (unsigned long long)*g_tables->sdk_count);
        }
    }
    if (!g_tables && why) snprintf(why, why_size, "%s", g_error);
    return g_tables != NULL;
}

const GameLibTables *gamelib_tables(void) { return g_tables; }
