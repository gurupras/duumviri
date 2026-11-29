#ifndef BUILDING_CONSTRUCTION_PREVIEW_H
#define BUILDING_CONSTRUCTION_PREVIEW_H

/**
 * Keeps a copy of everything a drag preview can change on the map: every grid it writes to,
 * the aqueduct and sprite backups (which are part of the saved game), the passability grids
 * and the route counters.
 */
void building_construction_preview_save_map(void);

/**
 * Puts back what building_construction_preview_save_map() copied. Only valid while nothing
 * but the preview has changed the map since then.
 */
void building_construction_preview_restore_map(void);

#endif // BUILDING_CONSTRUCTION_PREVIEW_H
