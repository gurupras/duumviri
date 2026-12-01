#ifndef GAME_HEADLESS_PREVIEW_H
#define GAME_HEADLESS_PREVIEW_H

#include "game/headless.h"

/**
 * Tests building in a shared city: that a drag issued as a build command changes the city exactly
 * like the same drag placed directly, that bad or refused commands leave no trace, and that a
 * player's drag previews leave no trace either.
 *
 * For many building tools, plays the same ticks twice: once with nobody previewing anything, and
 * once while a player hovers over the map and holds a drag, lifting the preview before every tick
 * and redrawing it afterwards. In both runs the other player builds and issues commands, and at the
 * end the dragging player's own building is placed. The saved game and the passability grids have to
 * be the same after every tick. Each drag is also played without lifting the preview, to show how
 * often that would have been noticed.
 *
 * Before that it also checks that each player of a shared city can undo their own last build, which
 * then has to do exactly what undo does for a lone player, without touching what the other has built.
 * It also checks building where animals rest, and makes drags with the mouse through the
 * city window, answering the confirmation dialog both ways: a shared city must not change before the
 * command arrives, and then has to end up like a lone player's. Every tool of the build menu is then
 * played with at random through the mouse and keys, where the city may only change through commands.
 *
 * @return 0 if the checks passed, 1 if one failed, 2 if the run could not be done
 */
int game_headless_preview_run(const headless_options *options);

#endif // GAME_HEADLESS_PREVIEW_H
