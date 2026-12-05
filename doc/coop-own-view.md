# Co-op: each player turns their own view

Status: built (2026-12-02). Headless runs of every save give equal hashes at all four views. The visual trade-off was accepted by the user for now.

## Goal

Either player can rotate their own view of the shared city without turning the other's. Today a
rotation is a command and both views turn (see `coop-design.md`, "Map rotation").

## What the code does today

`city_view_orientation()` is one global, and the code uses it for three different things:

1. **Drawing.** Tile images, which corner of a multi-tile building is the draw tile, figure
   sprites, missiles, bridge and wall pictures. Rotating recomputes the images
   (`map_orientation_change`). Current saves do not store the image grid; loading recomputes it.
2. **Placing.** A click or drag on screen becomes a map tile, and a multi-tile building's anchor,
   its rotation, its variant, a bridge's direction and a fort's offset depend on the side the
   player looks from (`construction.c`, `construction_building.c`, `rotation.c`, `variant.c`,
   `bridge.c`). Stored values are absolute; drawing subtracts the view.
3. **Simulating.** Some game rules read it: tower sentries' tile (`figuretype/wall.c`), where
   hippodrome horses run (`figuretype/animal.c`), wall passability in routing
   (`map/routing_terrain.c`), and the fix-ups run at each rotation (sentry and horse reroute,
   `map_routing_update_walls`, `map_natives_check_land`). Here a different orientation on two
   machines is a desync.

## Design

Split the one global into three roles.

| Role | Used for | Value |
|---|---|---|
| View orientation | drawing, screen to tile | this machine's own, `city_view_orientation()` as now |
| Placement orientation | geometry of a build or a placement-dependent command | the issuer's view; this machine's own while the player is dragging, the command's field while a command runs |
| Simulation orientation | every game rule that reads it | rule on: always `DIR_0_TOP`. Rule off: the view orientation, as now |

- **Host rule `CONFIG_COOP_OWN_VIEW`**, in the `RULES` list of `game/rules.c`, on by default for new
  games. Recordings made before it carry 0 there, so they replay exactly as played, with
  `GAME_COMMAND_SET_MAP_ORIENTATION` as now. `PROTOCOL_VERSION` stays 13 (the rule block has
  spare room; see the user's recordings).
- With the rule on, the rotation keys and sidebar buttons rotate this machine only: no command.
  The display half of `map_orientation_change` runs (images, draw tiles, minimap, camera kept
  around the middle tile); the simulation half (sentry and horse reroute, wall routing,
  natives) does not, because the simulation orientation did not change. Single-player and a
  rule-off city rotate as before.
- `GAME_COMMAND_BUILD` and other commands that depend on a view carry the issuer's view
  orientation as one more argument. The executing machine sets the placement orientation for the
  duration of the command (a global that falls back to the view orientation when unset) and
  nothing else. Images written by the command use this machine's own view.
- `GAME_COMMAND_SET_MAP_ORIENTATION` stays for old recordings and for a rule-off city.
- **Checksum.** The state hash must not cover what depends on the view: draw-tile bits of the edge
  grid, the sprite and image grids on building tiles (already masked), the images stored in figures
  and cart images, `city_view_orientation` and camera pieces. Which fields differ is found by
  experiment (step 1), not guessed.
- **Joining, resuming, resync.** The snapshot carries the sender's view orientation as today. After
  loading, each machine returns to its own last view orientation (remembered across loads) and
  runs the display half. A repair of a drifted guest keeps the side the guest was looking from.
- **Turning in a drag.** The preview is taken off the map around the rotation and drawn again
  after it, so it never leaves pictures made for the old side behind.
- **Undo.** Shared undo records restore terrain, buildings and the tile backups, which include
  images made at the then-current view. A local rotation no longer clears undo records. After a
  restore, the machine redraws for its own view: each record notes the side it was made from, and
  taking it back turns the map there, restores, and turns back.
- **Partner cursor and pings** send grid offsets, which are absolute. Unchanged.
- **Placement preview.** Already local.

## Steps

1. **Experiment, no behaviour change** (headless on a test machine): load the same saves with the
   orientation piece set to 0, 2, 4, 6, run N ticks, compare the per-piece hashes. Pieces that
   differ show every simulation read of the view orientation and every view-dependent field. The list
   found here replaces the list above where they differ. This is the go or no-go: if the simulation
   differs in many pieces, stop and report.
2. Add `city_view_sim_orientation()` and `city_view_placement_orientation()` (+ setter for
   commands). Replace the reads one by one: `wall.c`, `animal.c`, `routing_terrain.c` (and its
   `map_routing_update_walls`) use the simulation one; `construction*.c`, `rotation.c`, `variant.c`,
   `bridge.c`, `building_tiles.c` placement paths use the placement one. Image code keeps the view
   one. With the rule off both equal the view orientation, so single-player does not change.
3. Add the rule; split `map_orientation_change` into display and simulation halves; keys and
   sidebar use the display half locally when the rule is on.
4. Add the orientation argument to `GAME_COMMAND_BUILD` and any other command that places by view
   (found in step 2). Refuse a value that is not 0, 2, 4, 6.
5. Hash masking from step 1, then undo redraw, then join/resync remembering the own view.
6. Tests (all on test machines, never here):
   - Headless: same city and commands at four view orientations give equal hashes (rule on).
   - Headless co-op: two instances with different view orientations, both build, both rotate
     mid-run, undo; hashes equal after every step.
   - Recordings: both of the user's recordings still replay (rule off), hash equal as before.
   - `merge-gate.sh` passes; Windows build still compiles.
7. Update `coop-design.md` ("Map rotation", the tile-number caveat) and the tracker status.

## Risks and what would stop us

- A game rule reads an image id or draw-tile bit: it would differ per view. Step 1 shows it; fix
  by reading terrain, or stop if it is widespread.
- Orientation-dependent stored state not found by grep (values saved relative to the view). Step 1
  and the multi-orientation test find these.
- Old recordings: avoided by the rule flag. A replay must be run before merging.
- Cost of full redraw after undo: measured; if slow, redraw only the restored tiles.

## Not in scope

Independent zoom and scroll (already per player), a headless server, connectivity.

## Vet findings folded in (first vet, 2026-12-01)

1. **No spare command argument.** `GAME_COMMAND_MAX_ARGS` is 7 and BUILD uses all (`command.h:82-91`), and the
   wire and recording formats are fixed size. So the issuer's view is packed with the road orientation
   (`GAME_COMMAND_PAIR(view/2, road_orientation)`), decoded only when the rule is on, and the range check at
   `command.c:790` is updated. Old recordings decode to view 0. Protocol stays 13.
2. **The role is chosen per call site, not per file.** Image writes keep the view; geometry uses the placement
   orientation, set the way `build()` already swaps the rotation settings (`construction.c:1692`).
   - Image (local view): `bridge.c:264` sprite turn, `building_tiles.c:27,83`, `water.c:23`, `road_aqueduct.c:39,77`.
   - Placement: `building_tiles.c:242`, `water.c:81,88,137,146,223` (146 decides which side a dock faces: a desync
     if wrong), `orientation.c:92,182` (gatehouse, arch), `construction.c:1142` (fort offset), `construction_building.c:552`,
     `rotation.c:204`, `variant.c:63`, `construction.c:1234`.
3. **Bridge sprites feed the simulation.** Ramp sprites decide figure heights (`figure/movement.c:79`, saved
   `current_height`/`target_height`). Fix: store bridge sprites as for view 0 and turn them only when drawing, or
   compute height from the view-0 value.
4. **The display half of a rotation also writes terrain** (`tiles.c:1519-1560`, `1024`, `1588`, `1641`, `orientation.c:268`,
   `water.c:42`). Either remove those writes from the local path, or a headless check proves terrain, building,
   bitfield and aqueduct grids are byte-identical before and after a local rotation on varied saves. The check is mandatory.
5. **Undo redraw** recomputes from scratch (bridge sprites and draw tiles included), not by turning one step
   (`bridge.c:510` is relative; `undo.c:334-370` restores old-view grids).
6. **Hash masks:** only the draw-tile bit of the edge grid (`multi_tile_xy` is read by `water_supply.c:126`),
   `x_offset_cart`/`y_offset_cart`, figure heights if not fixed by item 3, missile `image_id`.
7. **Co-op check.** Rules default to 1 in single-player, so "rule on" means "rule on and a co-op session is active".
8. **Visual trade-off, fixed in drawing (2026-12-03).** With the simulation fixed at `DIR_0_TOP`, tower sentries stand
   on the tile that is the visible one from the top view (`wall.c:63`), hippodrome horses run lanes chosen for the top
   view (`animal.c:365`), and the wall tiles soldiers may walk are those of the top view (`routing_terrain.c:300`). In
   play, sentries walked down the outer face of walls and chariots looked off. `widget/city/figure.c` now draws sentries
   and ballistas on the tile the player's side shows, and nudges each chariot by the lap point it is at on that side.
   The simulation is unchanged.
9. **Experiment method.** Load, then rotate with `game_orientation_rotate_*` (never edit the saved orientation, it leaves
   edge bits and bridge sprites inconsistent). Compare pieces at tick 0, then find the first differing tick per piece.
   Saves must include bridges with figures on ramps, docks on corners, a hippodrome race, towers with sentries, walls, carts.
