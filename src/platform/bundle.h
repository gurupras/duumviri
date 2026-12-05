#ifndef PLATFORM_BUNDLE_H
#define PLATFORM_BUNDLE_H

/**
 * @file
 * The single Windows program (DUUMVIRI_PORTABLE) carries its assets and maps inside it
 * and unpacks them under the user's local application data, one folder for each different
 * set of files.
 */

/**
 * Unpacks the files carried inside the program, unless they are there already, and
 * removes what earlier versions left, all but the one used last.
 * @return 1 if the files are ready, 0 if they could not be unpacked
 */
int platform_bundle_prepare(void);

/**
 * @return The directory of the unpacked assets, empty before platform_bundle_prepare() succeeds
 */
const char *platform_bundle_assets_directory(void);

#endif // PLATFORM_BUNDLE_H
