#ifndef GAME_HEADLESS_FIXTURES_FILES_H
#define GAME_HEADLESS_FIXTURES_FILES_H

/**
 * Checks what the co-op players do with each other's files: which names may travel, which lists
 * are refused, that files arrive whole or not at all, and that a city keeps naming a trade map
 * picture which is not here.
 *
 * Writes files named coop-fixture into the campaigns and community folders and removes them
 * again. A city with custom messages of its own keeps one more, which uses those files.
 *
 * @return Whether every check passed
 */
int game_headless_fixtures_check_files(void);

#endif // GAME_HEADLESS_FIXTURES_FILES_H
