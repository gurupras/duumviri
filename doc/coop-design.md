# Two-player co-op for Augustus: design proposal

Written 2026-11-28 against Augustus `fc4b71cb3`, after reading
[haris44/julius-multiplayer](https://github.com/haris44/julius-multiplayer) at `518bec3d`.
The proposal came from code reading only. julius-multiplayer was not built or run.
Action counts are approximate. For progress, see "Build order".

## Goal

Two players govern the same city, through the full campaign. Games can be saved and resumed.
The second player can join at any time.

## Decisions

| Topic | Choice |
|---|---|
| Base | Augustus. Port the fork's command and sync design; do not build on the fork. |
| Authority | One player's game is the host. A headless server can come later. |
| Sync | Lockstep: the host orders commands, both machines simulate. |
| Join, resume, resync, new mission | One mechanism: every machine, host included, loads the same snapshot. |
| Saves | Normal Augustus saves on the host. Extra hidden state travels beside the snapshot. |
| Campaign | Host drives campaign screens and owns progress; the guest waits or watches. |
| Pause and speed | One shared pause and speed. Windows, dragging and scrolling never stop time. Commands still run while paused. |
| Popups | Never stop time. Messages show to both. Mission-level decisions belong to the host. |
| Map rotation | Each player turns their own view (host rule `coop_own_view`, on by default). With the rule off, as in older recordings, it is shared: a command turns both views. |
| Undo | Each player undoes their own last build, for as long as a lone player could. |
| Rules | Difficulty, gods and all `CONFIG_GP_*` settings come from the host. |
| Network | Over the internet with a code, through a play server anyone can run; checked and encrypted. Or by address (LAN, VPN or any the players choose), which has no checks; hosting that way is the host's choice. |

Everyone reloading the snapshot matters: loading recomputes some state and loses other state, so a
host that carries on while a guest loads fresh would diverge.

## Reuse from the fork (AGPL, both projects)

- Command queue ordered by tick, player and sequence (`src/mp/command.*`, `session.*`).
- Lockstep turns over TCP, host stamping the player id (`src/mp/lockstep.c`, `src/platform/net.c`).
- Handshake that checks protocol version and game data, then sends the save.
- State checksum covering the save plus hidden globals (`src/mp/checksum.c`, `src/game/extra_state.c`).
- Lifting the build preview off the map before ticks and commands, then redrawing it.
- Tests: direct call equals command; reload determinism; a sweep opening every window and
  asserting the state is unchanged; two real instances.

## Mistakes to avoid

| In the fork | Our rule |
|---|---|
| Shared city runs as competitive mode, which disables victory, requests, Caesar and favour | A "networked" flag that changes no game rules |
| Guest's player id does not match the shared city (salary, gift, ratings views) | One city, one governor; player id used only for command origin |
| Shared games have no multiplayer autosave and no in-game lobby | Save, resume and lobby are tested from the first network build |
| No join or rejoin | Join is part of the handshake design |
| Relative and toggle commands (tax +1, cycle storage) | Absolute values only |
| Weak argument checks | Validate every command, including coordinates |
| Full command queue drops silently | Report or disconnect |
| A build can silently do nothing while an undoable building is pending (inferred) | Placement depends only on what every machine holds alike |
| A stalled peer may freeze the game | Non-blocking sends with a timeout |
| UI drawing changed simulation state | Simulation changes only in ticks and commands |

## Augustus work items

**Determinism**
- `random_from_stdlib()` / `rand()` in game logic (done): game logic uses `random_for_game()`, seeded
  from the clock at each load or new scenario. The host sets the seed for all players
  (`random_set_next_game_seed()`). Graphics and music stay on `rand()`.
- Core RNG (done): pool and current values are derived from the two saved seeds on load.
- Wall-clock reads (done): route finding (`map/routing.c`), immigrants looking for a house
  (`figuretype/migrant.c`) and house evolution (`building/house_evolution.c`) cached or marked work
  by the computer's clock, so two machines could choose differently. Game logic must not read it.
- The point the last map search found (`map/point.c`) is not saved, and screen code searches too. A
  legionary whose target vanished during the throw aimed at it; it now throws nothing (done).
- Unsaved state: most of `city_data.games`, tourism fields, `map/soldier_strength.c`,
  `scenario/invasion.c` (last army action), `scenario/earthquake.c` (delays), `building/figure.c`
  (beggar counter), `building/maintenance.c` (fire direction), `city/labor.c` (round robin),
  tavern and arena coverage, `building/granary.c` cache, victory state, cheat flags.
  The list is not proven complete; the reload test has to confirm it. Unattended reload tests
  match after resetting what they exposed. A rare difference after a rejoin came from the first random
  pool value surviving a load. Another came from a warning posted during a load
  popping up, and so being read, on one machine only; popups now wait until the load is done.
  A custom earthquake's tick count towards its next tile survived a load; every load and new
  scenario now restarts it, so a load makes the earthquake advance at the next tick. A third
  came from a building still naming a figure that had died: after a load that slot could lie past
  the last saved figure, in memory still holding the earlier city's figure, so one machine saw it
  alive and did not send a new one. The blocks of all game arrays are now zeroed (`core/array.c`).
  Not addressed: `building/granary.c` cache. A shared city
  ignores the cheat flags.
- Scheduled and running games are lost on every load (upstream bug). Stage 3 must send them with
  the snapshot.

**UI writes to remove or turn into commands**
A hover or drag preview no longer moves sheep and zebras aside in a shared city (it did so in one
copy only); the build command does it. Looking up a campaign mission, which the victory and mission
windows do while drawing, no longer promotes the governor of a shared city to a fixed mission rank;
accepting a victory or going on to govern does that, on both machines at the same step.
Left: animation fields written by drawing and mission briefing loading the scenario while drawing.
Showing a message popup marks the message read through a command; the queue of waiting popups is
each player's own.
Showing where a building's walkers would go (a personal option) searches real routes, so it puts
back the count of routes searched and the list of paths, which are saved with the city.
Scenario events count bridges by the shapes in the sprite grid, where other buildings keep the
animation frames that drawing advances, so the count looks at bridge tiles only.
An earthquake opening under a burning ruin removes the ruin's frame with it: on bare land the state
hash would see what only one player had watched. Drawing no longer clears a value left on a land
tile, as older versions could leave there.

**Commands (roughly 100, against 35 in the fork)**
Construction about 10, building settings 33, military 15, trade 13, imperial requests 6,
governance 16, messages 7, plus campaign steps, map rotation, pause, speed and cheats.
Building rotation, clipboard and other placement inputs travel inside the command.

**Command layer** (`src/game/command.*`, in progress) A command is a type and integer arguments.
`game_command_execute()` checks every argument and leaves the city unchanged when it refuses.
Windows call `game_command_issue()`, which applies the command at once; stage 3 queues it instead,
so a window must not rely on the result. What a player is still choosing stays in the window, and
the command carries the final values.

- Done: tax rate, wages, labor priority, salary, donation, gift, festival. Gift costs are computed
  when needed, so drawing no longer stores them. The saved donation amount, gift and festival choice
  now change only when confirmed; cancelling forgets the choice.
- Done: opening the advisors or a building, the message list and the cart depot panel. What a window
  needs recalculated is a command (city figures, one advisor's figures, message order, depot order).
  Drawing no longer writes: house evolution text, figure speech, warehouse totals, road access,
  resource availability and the trade ledger work on local values.
- Done: trade. Stockpiling, industry mothballing, importing, exporting and the amounts kept, trade
  policies and opening a trade route. A command refuses a policy already in force and a route
  already open, so two players making the same choice pay once. The windows play their sound or
  show their confirmation without waiting for the result.
- Done: imperial requests, the military empire service switch, and reading and deleting messages.
  Messages are named by sequence number, because their positions move. A request or troop dispatch
  that can no longer be met is refused, so goods are sent once. The daily tick, not the sidebar or
  advisor, announces that a request can be met. The message list keeps its position to itself.
- Done: construction with the build menu's tools, including clearing and repairing (see "Build
  command"). A command now carries up to seven arguments.
- Done: building orders and legions. Mothballing (also halting a monument), warehouse and granary
  orders, market and dock goods, stockpiling a raw material, roadblock permissions, dock trade
  routes, barracks priority and delivery, and moving, recalling and reshaping legions. A command
  carries the wanted value, never a toggle. A pair of small values shares the second argument.
- Done: the sidebar's next problem area no longer reorders the message list, and the rating a
  player is reading about is no longer written to the city.
- Done: map rotation (keys and sidebar). See below.
- Done: cart depot orders, one command per field, and pasting copied building settings. What was
  copied stays with the player who copied it: the paste command carries the settings, packed into
  its arguments, and is refused if they do not suit the building. Pasted depot orders lose a source
  or destination that no longer takes the goods.
- Left: everything else listed above. Not reached or not covered by the fuzzer: construction through
  the interface, and the campaign and mission windows.
- Done: accepting a victory and going on to govern (see "Campaign").
- Done: cheats that change the city (Alt+C, Alt+V, Alt+K on a message, the console), as one command
  that names the cheat and checks its values. Only the host may cheat. A shared city refuses the
  cheats that set something saved games do not hold (filled markets, more legions, legions eating
  nothing, no invasions), ignores them if they were switched on before, and does not open the
  scenario editor, which changes the city as it goes. Tooltips and the weather stay with the player
  who asked.

**View state** The empire map's scroll and selection, the city view's scroll position and bookmarks,
the population graph shown, the animation frames that drawing advances and the copy of them taken
before building (including the colosseum's picture) sit in the save but differ per player, so the
state hash leaves them out. Bridges keep their shape where other buildings keep their frame, and
that stays in the hash. A repair keeps the guest's scroll positions, empire map selection,
bookmarks and graph. Joining, rejoining and a new mission start the guest with the host's.

**Connection** (`src/net/coop.*`, over the transports described in
[network-transports.md](network-transports.md)) "Play together" in the main
menu (`src/window/coop.*`) hosts on port 7733 on every network address of the computer and, with a
play server set, also gives a code for the other player to type. A guest joins with the code, or by
an address typed in; the port may be left out, and the address is remembered. Hosting does not wait for
anyone: the host chooses a city and plays, and the other player joins now or later. Until then the
host's screen lists up to four IPv4 addresses
of this computer (interfaces that are up; no loopback or self-assigned ones): first the one used to reach
other networks, which is the one to type on a home network, then any in 100.64.0.0/10 (Tailscale and
similar VPNs), then other tunnels, then the rest. "Choose a city" leads to the main menu, to start a
mission or load a game as usual; a guest who joins earlier waits on that screen for the city. In a
hosted city the File menu opens the same screen again, over the city and without disturbing it, and a
message on first reaching the map points there. The same is
available from the command line: `--host [ADDRESS:]PORT` waits for a guest while the host plays,
`--join HOST:PORT` joins. A message in the city says when the other player joins or leaves, when
the host is lost, and when the cities were repaired.

Playing by address has no password and no encryption: on a port reachable from the internet, anyone
who finds it can join as the guest (and so get the city and play in it) or take the place of a guest
that has been quiet for 4 s, and anyone on the way can read or change what passes.

Each player has a name for the other to see (`src/net/coop_name.*`), set on that screen before
hosting or joining and kept in the settings. Without one, the player name from the options counts.
It names the other player on joining and leaving, on the connection screens and in the messages about
waiting; for a player without a name the wording stays "the other player" or "the host". The guest
sends its name with the handshake and the host answers an accepted one with its own, so a change
takes effect at the next connection. A received name is not trusted: it has a fixed size, is always
terminated, and keeps only characters the game's font can draw. It travels as UTF-8, as the two may
play in different languages, and a long one is cut short to fit the message.

Until a guest has had a city, the host's screen offers to keep time stopped until the other player
has joined (off when hosting begins). A city then pauses as the host reaches its map, and building
works. Once the guest has loaded it, a pause command starts time on both. The host can start time by
hand before that, and clearing the choice does too, as does ending co-op; a city the host had paused
stays paused. The choice means nothing after a guest has been there, so a guest leaving changes
nothing.

The city goes to the guest only while the host is on the map, since loading it shows the map. Should
the host be anywhere else while a city is in play, a label at the top of the screen says the other
player is waiting, except over an open menu (`coop_guest_is_kept_out()`, drawn with the warnings).

Once the host is looking at the
city it saves a snapshot, picks a new random seed, and both load them. The host then sends steps
(commands, then usually one tick) and runs at most 128 steps ahead of the guest. The guest sends
back a state hash every 25 steps. That limit also caps the speed over a slow link, at about 128
steps per round trip. A step carries at most 256 commands and the others wait for the next one. No
command is thrown away: should 16384 ever be waiting, the host ends the connection, telling the
player, and applies them all itself.

When a hash differs, the host stops the city, saves it again once it is looking at the map, and both
reload it, as at joining. The rules stay, the guest keeps its view, and commands that arrive
meanwhile are applied afterwards. After three such repairs in a row, each less than 2000 steps after
the last, the host ends the connection. After a lost connection the host plays on, and the guest can
join again. As in a solo game, the city then waits while a player has a drag in progress.

Each end sends something at least every second, also in a paused game, and an end that hears
nothing for 30 seconds ends the connection. A guest whose connection died can join again sooner: a
new connection takes the place of a guest the host has not heard from for 4 seconds. A hidden or
minimized window stops being drawn, but its shared city keeps running.

**Partner cursor** (`MESSAGE_CURSOR`, either way) Each player sees the tile the other points at, tinted
blue with the other's name above it. The city widget gives its mouse tile to `coop_share_cursor` every
frame; a moving cursor goes out at most ten times a second, one that stays once a second, and one that
leaves the map is sent as none. The receiver checks the tile against its map and stops showing one it has
not heard of for 3 seconds. It is not a command: it touches nothing in the city, the hash or a recording,
and a recording or split replay sends none. The protocol number stays, as both ends must have the same
build to join anyway.

Joining compares a fingerprint of the code both games were built from (`cmake/build_id.cmake`,
all of `src/`), so copies built from the same code match on any computer, with or without
version history, and others are refused. It also compares the numbering of pictures (asset names and
frame counts, original graphics groups).

Not there yet: other data files are not compared; a guest's direct changes to the city are not
blocked.

**Shared files** (`src/net/coop_files.*`) A city may use files that did not come with the game: its
custom campaign, packed or in a folder, and from the community folder the videos, sounds and
pictures named by its custom messages and the picture of its trade map. A custom map that uses none
of these needs nothing, as the city arrives whole. Whoever joins decides beforehand whether the host
may send what they lack: "Accept maps and videos the host sends" on the multiplayer screen, on
unless cleared, and kept in the settings.

- Before a city that uses such files, the host lists them with their sizes and a fingerprint of
  each. The guest answers with the ones it lacks, which go over in pieces, and the city follows.
  Until then the host plays on, and the city is sent as it is by then. The same files are not offered
  again on one connection, also not for a repair.
- A guest that has not allowed it, and lacks something, is told the name (of the campaign, or the
  path under the user folder) and that it must be fetched first; the connection ends and the host is
  told the same name.
- A campaign has to be the same on both sides. A guest with a different one under that name is told
  to move it away, and nothing is overwritten. A community file the guest already has is kept,
  whatever is in it, as these only change what is seen and heard.
- What a host offers is not trusted. A list is refused as a whole unless every path leads into the
  campaigns folder (one campaign) or the community image, audio and video folders, ends in a kind of
  file the game reads as data, and is a plain name on every system; it may hold 4096 files and 1 GiB.
  A guest takes only the pieces it asked for, in order. A campaign is gathered in
  `campaigns/.receiving` and a community file as `*.coop-part`, put in place once all have arrived
  and match their fingerprints, and removed otherwise. The fingerprint finds damage; it is no
  protection against a host who means harm.
- Sharing a city still means reading data from the other player: only join people you trust.
- Nothing is offered while recording or when a recording is played between two, where each player
  needs the files beforehand.
- A guest already in a city who is sent files for the next one sees a message, without the progress
  the multiplayer screen shows.

**Rules** (`src/game/rules.*`) The host's difficulty, gods setting, gameplay options and the two
interface options the city logic reads (paved roads near granaries, deleting old messages) travel
with each snapshot. Both machines use them, host included, until the connection ends. Each player's
own settings are kept, and are what the options window shows, changes and saves; changes take effect
in single player. The autosave options stay local. Changing rules during a shared
game needs a command and is not done.
A fix that changes how the city behaves goes in this list too, so that a recording made before it,
which holds 0 for it, still plays: `CONFIG_GP_FIX_SHARED_RUBBLE` (on by default) keeps clearing the
rubble of a wall or aqueduct from marking the one record of all of them as deleted, and
`CONFIG_GP_FIX_AQUEDUCT_REPAIR` (on by default) lets the repair tool put a ruined aqueduct tile back
for the price it shows. Without it nothing is rebuilt. A road or highway that ran under the tile is
not brought back: the rubble does not record it.
`CONFIG_GP_FIX_DEPOT_CART` (on by default) sends a loaded depot cart home when its source storage is
destroyed or refuses the goods, and the goods are lost. Without it the cart keeps heading back there:
it ends up on the ruins, blocks their repair and ignores a recall.
The game speed and the campaign savings kept in `c3.inf` follow the shared city, so the player who
joined has them set aside: they come back when the connection ends, and quitting mid-game saves
them rather than the city's (`setting_keep_own_progress()`). The host's are its own and follow the
city. A crash saves no settings. Winning a mission together does not advance the joined player's own
progress in a custom campaign (`campaign_player_data.xml`).

**Build previews** (`src/building/construction.*`) A
preview writes into the live map: terrain, building ids, the aqueduct and bridge grids and their
backups, property bitfields and routing grids.

- `building_construction_set_shared(1)` also turns the single-player undo off, which is one
  machine's own and would decide which building slots are free (a shared city has its own, below),
  and lets time run in any window and during drags and scrolling. Only pause stops it. Either
  player can pause or change the speed, with commands. Both travel with each
  snapshot, as loading a city would reset them, and the checksum covers them.
- `building_construction_lift_preview()` restores the map from a copy taken when the drag started.
  `building_construction_redraw_preview()` continues the drag on the city as it is then. Ticks,
  commands, state hashes and snapshots must happen in between. The network code switches sharing on
  when the city is first sent or loaded and off when the other player goes, lifts before a step,
  redraws when `coop_run()` is done, and cancels a drag before loading.
- Lift or cancel the drag before loading a city, or the old city's map is written over the new one.
- The build sound is played when the command is applied, so a refused build is silent.
- Popups and windows asking about something that no longer applies close as if cancelled: a temple's
  upgrade (chosen, or the temple gone), a trade policy (changed, or its monument stops working),
  opening a trade route (opened), sending goods or troops (sent, or no longer possible), the city
  mint's output (changed, or the mint gone), the festival and games windows (one ordered) and the
  gift window (a gift sent). The donation and race bet windows lower their amount to what is left in
  savings; a bet window showing a placed bet is free again once the race is run.
- The cart depot's lists of storage buildings follow the city while open, so a click picks the
  storage shown. A resource chosen after a cart has set off is refused with the usual warning.
- Since time runs during a drag, message popups wait until the player lets go. Should another window
  open over a drag all the same, such as the victory dialog or one opened with a key, the drag is
  dropped on return to the city, so a later click cannot build from where it started.
- A shared drag is never cancelled through undo, which restored too little: roads and walls the
  other player built meanwhile disappeared, and the saved aqueduct backup, bridge backup and
  routing counters stayed changed.

**Undo** (`src/game/shared_undo.*`, `GAME_COMMAND_UNDO`) Every machine keeps the same record of
each player's last build, made as the build command runs, so undoing is a command like any other.

- A record holds what the single-player undo would, plus the tiles the build changed, as they were
  before and after. Taking it back puts only those tiles back, so the other player's work stays.
  Where the other has changed nothing nearby since, the ground comes back exactly as a lone player's
  undo leaves it. Otherwise the ground around is redrawn to fit.
- It lasts as long as a lone player's: so many ticks, ending early when something in the city ends
  that one too (a building burning, collapsing or being destroyed, houses merging or changing, the
  homeless moving into a house, the road to Rome being blocked, a new year).
- Bringing back what was cleared is refused if the other player has since changed a tile it would
  put back, built again the only one a city may have, or the number of homeless has changed. Taking
  back a build is refused if the other has changed or removed what it built.
- Rubble never comes back naming a building that is no longer a ruin: clearing it again would
  destroy whatever had taken that building's number. So where a building's ruin still names it, and
  one player clears part of it and the other repairs the rest, the clearing cannot be undone, even
  once the repaired building is gone. The rubble of walls and aqueducts names one record that stands
  for all of them, and comes back with that name.
- While a record may need a building or storage slot, nothing else takes it. Records are dropped
  whenever the city is loaded or sent, and when the map turns.
- It is a rule of the host's, `CONFIG_COOP_OWN_UNDO`, on by default. Cities in recordings made
  before it existed have it off.

**Build command** (`GAME_COMMAND_BUILD`) In a shared city, releasing a drag lifts the preview and
issues a command instead of placing directly.

- It carries the building type, the first and last tile, the player's rotation, variant and road
  orientation, and the confirmation the player gave. Bridge length and direction are worked out from
  the last tile when it runs.
- Clearing a fort, monument or bridge, and repairing, ask before the command is issued. When it runs
  nothing asks; what needs a yes is only done if the command carries the answer to that question. The
  repair cost shown can differ from the cost paid if the city changed in between.
- Running it uses nothing of this machine's selection, rotation or preview, and leaves them as they
  were. Automatic cycling to the next variant happens for the releasing player at release.
- It is refused if the type is not in the city's build menu or an argument is out of range, and
  returns 0 when nothing was built. A placement that fails may still have cleared vegetation and
  charged for it, as for a lone player.
- Hovering no longer moves animals out of the way in a shared city. A build that places nothing
  asks the resting sheep and zebras where the building would stand to move, on both machines, so
  building again later succeeds. The command then returns 1. Only buildings that animals can block
  matter here: single buildings and reservoirs.
- City warnings raised while it runs, such as why nothing was built, show only to the player who gave it: each command in a step says whether the guest gave it, and the other machine runs it with those warnings muted (city message alerts still show to both).
- Open windows redraw after every command that changes the city, so they show what the other player
  chose.
- Message and confirmation popups also redraw once the city's time has moved on. A popup draws the
  map behind itself only when all of it is redrawn, which was enough while an open popup stopped time.
  Other windows that stay still over the map, such as building info and the message list, redraw only
  after commands.
- A building info window closes when the other player removes or replaces the building it is about,
  so its orders cannot reach another one (a new building can take the freed number and is told apart
  by `created_sequence`).
- Orders name a legion by its number and its fort (`formation_legion_order_id`, added when the command
  is issued), so an order still on its way when the legion is disbanded is refused instead of reaching a
  new legion with that number. A player who has that legion selected leaves the military view, and its
  info window closes.
- The rubble window's Repair button issues this command for its one tile. The other buttons of the
  building windows and popups that change the city have commands of their own: the city mint's output,
  a grand temple's module (charged once even if both players pick one), recalling depot carts,
  holding games (which games are selected is the window's own until then) and the race bet (the
  first one counts: an open bet window shows it, and a second bet given in the same moment gets a
  warning).
- Placement reads gameplay options (clearing trees, gates, roads under warehouses, bridges,
  wolves, grand temples, barracks), which are the host's on both machines (see "Rules").
- The tile numbers are absolute map tiles. A build command carries the side its issuer looked from, because where a multi-tile building lands depends on it (`doc/coop-own-view.md`).

**Map rotation**
With the host rule `coop_own_view` on (the default), each player turns their own view and nothing is
sent. The simulation always looks from the top; only drawing, and the geometry of a build, use a side.
A build command carries the side its issuer looked from, packed with the road orientation. The
state checksum ignores what depends on the view: draw-tile bits, figure pictures, bridge sprites and
the orientation itself. Tower sentries and hippodrome horses follow the top view, so from the other
sides they can look off their tower or track. See `doc/coop-own-view.md`. What follows is the older,
shared rotation, still used with the rule off (old recordings) and in a city not played together.

Rotating rewrites map data and game logic reads the orientation, so it is a command and both
machines rotate on the same step. The command names the direction to put at the top: if both players
turn the same way at once, the map turns once, and so does it on a second key press made before the
first has been applied. Each player keeps their own scroll and zoom, around the tile in the middle
of their screen. The network code lifts the build preview around each step, so the other player's
turn leaves a drag in progress. The rotation keys still do nothing during one's own drag. A guest
joining takes the host's orientation.

**Campaign**
Synchronise campaign start and rank, province choice, briefing start, victory accept or continue,
defeat and restart. Progress lives outside saves (`c3.inf` savings, `campaign_player_data.xml`).
A guest gets a custom campaign's files before the city (see "Shared files"), and so can later host
its own save and go on to the next mission. A city needs none of them to arrive complete: a save
whose campaign is not there loads all the same, without the campaign's videos, sounds and pictures
and without a next mission, and still names it, so a player with the files who loads it is back in
the campaign. The name is left out of the comparison.

- Accepting a victory and going on to govern for two or five years are commands, which only the host
  may give (`game_command_is_host_only()`; the host drops them if the guest sends one). From the victory
  until the decision, and once the mission is over, ticks do nothing, because a shared city's clock
  runs in any window. The other player's dialog closes when the decision is applied. This state is
  not saved: both machines reach it by the same ticks, and loading a city leaves it.
- Starting rank, province choice and briefing start need no command: they happen between two
  cities, on the host, and reach the guest with the new city. While the host prepares that city,
  looking a mission up sets the governor's rank as it does alone. Reviewing the briefing no longer
  processes the scenario's events again.
- A guest receiving a city that has not run since the briefing is shown that briefing, as its review,
  and then the messages the city already holds, such as the governor's new rank, as popups. Both are
  on its own screen; closing a popup marks the message read through the usual command. A new city
  drops popups still waiting from the last one, and so does leaving a mission end screen, so a firing
  already seen is not announced again. A repair, or joining a city already running, shows none of
  this.
- The start of a mission is saved by both players after the same step, since the city records that
  it was done. Each writes its own file and never overwrites one.
- Before the host loads a game or starts a scenario, and before it leaves the city (the mission end
  screens, replaying the mission, the main menu), it calls `coop_city_replaced()`: the shared city
  stops at once, commands given in it are dropped, the guest is told it is waiting for the host, and
  the host sends the next city when it is next looking at the map. This is not counted as a repair, the
  host's rules stay, and the guest looks where the host does.
- Resuming needs nothing of its own: a save made in a shared city, by either player or by an
  autosave, is an ordinary save, which holds the campaign, mission, ranks and savings. Either player
  can host it later. The city sent between the two (`coop-host.svx`, `coop-guest.svx` among the saved
  games) is deleted once loaded, so that quickload and the load dialog show only the player's games.
  A drag in progress is drawn into the map, so it is lifted while a shared city is saved. A city a
  guest got from the host, also one it plays on alone after the connection ends, is autosaved as
  `autosave-coop.svx` and `autosave-coop-year.svx` (backups `autosave-coop-year-bak-N.svx`, by the
  year, without moving on the guest's own backup count), and the save at a mission's start has
  ` (co-op)` added to its name, so the guest's own autosaves stay as they were.
- Only the host replaces the city. A guest is refused loading or quickloading a game and restarting
  or replaying a mission, and a guest who leaves the city leaves the co-op game. A new city takes
  the guest out of whatever it was watching.
- On the victory dialog a guest can only put the dialog away, and on the mission end screens it goes
  back to the city, which stays held until the host's next one arrives. A guest who loses the host
  while the city is held gets the decision or the end screen again and plays on alone.

**Recording** (`src/net/recording_file.*`) A player alone can record a game, to be replayed by two
machines later. "Record my game" in the multiplayer window starts it, and it uses what co-op uses
with a file in the guest's place.

- The player's city becomes a shared one: commands go through the queue and run between steps, a
  drag in progress is previewed apart from the city, undo is the shared city's, the cheats a shared
  city refuses are refused, and the rules are fixed as they stand when each city is first taken.
  Menus still stop time as when playing alone.
- Recording begins when the player is looking at a city, and goes on through loading other games,
  starting missions and the main menu until it is stopped or the game exits. Each new city is written
  whole, as a guest would be sent it. Before the city is replaced, commands still waiting are
  applied and written, and the city is compared once more.
- The file is `recording-YYYY-MM-DD HH-MM-SS.augrec` among the saved games. Its header holds the
  protocol version, the build id and the picture fingerprint. Entries, each with its time since the
  start: a city, a step with its commands, a hash of the city (every so many steps, with a hash of
  each saved piece in every tenth), what the player was looking at (scroll position, zoom and view
  size, written when it changes) and an end mark.
- It is flushed every frame, so after a crash it lacks at most the last moments. A file without the
  end mark is reported as cut short. A failed write, or reaching 512 MB, ends the recording with a
  warning; the city plays on.
- It holds a game of one player. A two-player game is not recorded.

A replay by one machine exists only in the headless test run: it loads each city, runs the steps as a
guest runs the host's, and compares the hashes, stopping at the first difference. It reads files of
its own protocol version only. Another build or other pictures are only logged, since the comparisons
tell whether it mattered.

**Playing a recording between two** (`src/net/split_replay.*`) Two machines play a recorded game
again as a co-op game: one is started with `--host`, the other with `--join`, both with
`--split-replay FILE` and the same file. The guest sends a fingerprint of its recording; the host
turns away a different one, or a guest without one, and goes on waiting.

- The host sends each city as it was recorded, with the recorded rules. Until the recording is over,
  nothing a player clicks changes the city.
- The recorded commands are dealt out: pausing, speed and what only a host may do stay with the
  host, an undo goes to whoever got the build before it, and the others take turns. Each side gives
  its own once it has run as many ticks as had run when the command was recorded and, with time
  stopped, once the recorded time after that tick has passed (`--hurry N` divides it). Recorded
  commands are sent as they are, not issued again.
- **Exact** (the default): the host runs the recorded steps, waiting for the guest's commands where
  they belong, and compares the city with the recording at every recorded hash. A difference ends
  it, so a replay that reaches the end has played the recorded game.
- **Realistic** (`--realistic` on the host): commands take effect when they arrive, as in any co-op
  game, so the city may drift from the recording. The two machines compare with each other and
  repair as usual; only the start of each city is compared with the recording.
- After the last city the host sends its hash, the guest compares, and the two go on playing that
  city together.
- Where the recording player was looking is not followed.
- Both save the cities under the names a guest's saves get, so neither player's own autosaves are
  replaced.

**Testing** `augustus --headless SAVE DATA_DIR` runs a save twice and compares a hash of every
saved piece. `--snapshot TICK FILE` saves and reloads mid-run, so a second process loading FILE can
be compared with it. `--commands` also issues a fixed list of player commands during each run, after
checking that commands with out of range arguments change nothing. `--sweep` instead opens and draws
the windows with commands discarded, and fails if any of them changes the state. It does not click or
hover. It then fails if drawing the whole map changes the saved city, if drawing a land tile with a
left over animation value does, or if an earthquake under a burning ruin leaves a different city
once the ruin has been watched. `--fuzz N` does: it first rests the mouse all over each window it reaches (a command given by
that alone is reported too), then feeds each window N random
hovers, clicks, drags, scrolls and keys with commands discarded, and reports the input after which
the state differs (`--fuzz-seed`,
`--fuzz-window NAME`, `--fuzz-trace`). It skips construction. `--fixtures` first gives the loaded
city what the rarer commands need (trade policy buildings, requests, a distant battle, a
warehouse, a cart depot) and checks that those, the building, depot and legion orders, pasted
settings and map rotation are applied or refused. It also checks which files may travel between
players and that they arrive whole or not at all, writing and removing files named `coop-fixture` in
the campaigns and community folders.

Adding `--host` or `--join` to `--headless` plays a test game between two processes: both issue
random commands (map turns more often than the rest), start, move, release and give up build drags,
and draw the city now and then, the guest scrolls around, and the host stops after
`--ticks N` steps. `--snapshot TICK` makes the host play alone for TICK ticks before the guest
joins. The host exits with 1 if the cities ever differ. Given to both, `--desync STEP` makes the
guest run an extra tick, which must be repaired exactly once, and `--rejoin STEP` makes it leave
and join again, while the host lags so far behind that the guest is back before it has read all the
guest said before leaving. `--new-city STEP` on the host loads SAVE again at that step, after which both must
play the given number of steps in the new city. `--wait` on the host checks the choice to keep time
stopped before anyone has joined, that time starts once the guest has the city, and, if the guest
leaves during the run, that the choice no longer stops it. Both sides check that each is told the
other's name, and the host also checks what is made of names that are broken, too long or random.

Given to both, `--builds` instead has the guest place everything the build menu offers, in each
rotation, and demolish it again (the host first enables the whole menu), reporting what could not be
placed or demolished. The host runs a tick only when the guest is close behind, so that answers come
soon on a busy computer too. A command counts as lost when many more steps than the guest can be
behind have run without it. Since the city lives on meanwhile, only what appears where the guest
clicked is taken for what it built, and a case fails only after several attempts. A game that gets no
processor time for half a minute loses the connection and the check does not finish.

Random commands soon ruin a city. `--tame` on both keeps to roads, house lots, gardens (only
while there is money) and settings that cost nothing, never pauses, governs on after a victory (the first two campaign ranks cannot, and then stand still),
and has the host print how the city is doing every 10000 steps, for long runs on a living city.

Given to both, `--saves` checks saving for a later game. The host waits for the guest before
loading, as from the menu, and autosaves are on, so each side needs a data and user directory of its
own. The host at the end, and the guest half way through, save by name (`resume-host.svx`,
`resume-guest.svx`) and by quicksave while dragging a road, and the file must equal one saved with
the drag put away. A guest also fails if one of its own autosaves or its backup count changed. A host prints the campaign, ranks, savings and size of the city it loads, and each
side the same when saving. To check resuming, host each saved file in a new run and compare these
lines.

`--campaign NAME` on the host makes the loaded city part of that custom campaign, and
`--new-campaign NAME` does so for the city `--new-city` loads. `--no-files` on the guest refuses the
host's files. Each side then needs its own data directory, which is where the headless run looks for
campaigns.

`--record FILE` plays the test game of one machine, doing what the two would, and records it;
`--ticks`, `--clock-seed`, `--hash-interval`, `--new-city` and `--desync` (an extra tick the
recording does not know of) apply. `--replay FILE` replays it, given any save to start the game
with, and exits with 0 only if it reached the end with every comparison matching. `--split-replay`
works headless too, with `--host` and `--join`: each side exits with 0 only if the recording was
played to its end with no difference left, and the host only if it had nothing to repair.

`--previews` first places drags of many building tools both directly and as build commands, with
the executing side holding another tool's preview, and compares the saved city and passability grids.
It also checks that bad build commands, and random ones that are refused, change neither, and
that building over resting sheep moves them. It shows the walkers' paths of every building in the
save, which may change neither, and gives other buildings animation frames, which may not change
the number of bridges counted. With every tool of the build menu it also moves,
drags, presses keys and answers questions at random, where the city may only change through the
commands this issues. Then it plays drags twice, with and without
previewing, while a second player builds and issues commands, and compares the same after every
tick.

`--round-trip FILE` saves the loaded city to FILE and loads it again, several times, and fails if
the scenario's events, formulas or texts change. It then adds formulas and texts and repeats this,
and loads them in the layout of early development saves. FILE is removed afterwards. (The formula and
text lists used to grow by an empty entry with every load. Saves that already have such entries keep
them, since their numbers are taken, but gain no more.)

**Saving to memory** does not exist (loading from memory does).

## Build order

| Stage | Work | Done when |
|---|---|---|
| 0 (done) | Build on Linux; headless runner and state hash (Augustus has no test suite) | A save runs N ticks headless |
| 1 (done, unattended runs only) | Determinism | Repeat runs and mid-run reloads match over many game years |
| 2 | Command layer, UI writes | Single-player behaves the same; window sweep passes |
| 3 (in progress) | Host, join, snapshot, lockstep, checksum, resync, pause, shared rotation | Two instances stay in sync; guest joins mid-game |
| 4 | Campaign, save and resume, disconnect and rejoin | A mission transition and a resume work with two players |
| 5 | Undo, partner cursor (done); independent rotation, headless server | Optional |

Both machines must run the same build with the same `assets` folder: a run without
the Augustus assets diverges from one with them, so the join handshake compares
how pictures are numbered and refuses a mismatch. With identical assets, gcc and clang builds on one Linux machine produced the same
state on the test cities. A Windows build
(MSVC) and a Linux build of the same code stayed in step on every test city with either one
hosting, forced differences and rejoins included.
