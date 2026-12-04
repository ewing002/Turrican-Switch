// What LAS Recomp's removed parts provided and the rest of the runtime still calls. Each is a no-op on purpose:
// Turrican has no start screen, randomizer or menu sound archive (yet).
#include <stdbool.h>

#include "menu_sfx.h"

#define TURRICAN_VERSION "0.0.1-dev"

const char *larecomp_version(void) { return TURRICAN_VERSION; }

// menu sounds: LAS played them from its own game's sound archive
void menu_sfx_set_game_dir(const char *dir) { (void)dir; }
void menu_sfx_load_now(void) {}
