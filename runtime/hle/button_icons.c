// The frontend's button icons follow the controller (as the PS4 port's do). Its 30 icons come from romfs
// buttons/<platform>/<name>.png, loaded once when the game starts, with the platform "nx"; the Switch release also
// ships buttons/ps4 and buttons/xbox under the same names (by position: CROSS is the bottom button, CIRCLE the right
// one). A patch in the generated code (tools/patches.py _button_folder) asks here for the platform string instead.
// The choice: the prompts setting (larecomp.ini prompts = auto|nintendo|xbox|playstation, the launcher's Irányítás
// page), auto by the controller connected at the start (input.c's family: SDL's label of the bottom button), none:
// the Switch's own. LARECOMP_PAD_TYPE (tests) pretends a controller.
#include <SDL3/SDL.h>
#include <stdint.h>
#include <stdio.h>

#include "../hle.h"
#include "../settings.h"

int bind_label_family(void);  // runtime/hle/bindings.c: 0 Nintendo / none, 1 Xbox-like, 2 PlayStation

uint64_t rt_button_folder(uint64_t nx) {
    static const char xbox[] = "xbox", ps4[] = "ps4";
    settings_load();
    int family;
    switch (g_settings.prompts) {
    case PROMPTS_NINTENDO: family = 0; break;
    case PROMPTS_XBOX: family = 1; break;
    case PROMPTS_PLAYSTATION: family = 2; break;
    default:
        // (the icons load right after boot: a controller plugged in before the start is enumerated by then, but give
        // SDL's device scan a moment when the gamepad subsystem has only just started)
        family = 0;
        for (int tries = 0; tries < 10; tries++) {
            if (SDL_WasInit(SDL_INIT_GAMEPAD)) {
                int n = 0;
                SDL_JoystickID *ids = SDL_GetGamepads(&n);
                SDL_free(ids);
                if (n > 0 || tries >= 3) { family = bind_label_family(); break; }
            }
            SDL_Delay(50);
        }
    }
    const char *name = family == 1 ? xbox : family == 2 ? ps4 : NULL;
    if (name) {  // (Turrican Anthology ships only buttons/nx: the Switch's set stays)
        extern const char *g_romfs_dir;  // runtime/main.c
        char path[1200];
        snprintf(path, sizeof path, "%s/buttons/%s/CROSS.png", g_romfs_dir ? g_romfs_dir : ".", name);
        FILE *f = fopen(path, "rb");
        if (f) fclose(f);
        else {
            LOG("[input] button icons: this game has no buttons/%s/: the Switch's\n", name);
            name = NULL;
        }
    }
    LOG("[input] button icons: %s (%s)\n", name ? name : "nx", g_settings.prompts == PROMPTS_AUTO ? "the controller" : "chosen");
    return name ? (uint64_t)(uintptr_t)name : nx;
}
