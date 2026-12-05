#ifndef PLATFORM_BUNDLED_MAPS_H
#define PLATFORM_BUNDLED_MAPS_H

/**
 * Copies the maps that come with the game into the player's own folders, if a directory
 * of them lies beside the assets. A file that is already there is left alone, and a map
 * that was copied once is not copied again, so that one the player deletes stays deleted.
 * Does nothing after the first call.
 */
void platform_bundled_maps_install(void);

#endif // PLATFORM_BUNDLED_MAPS_H
