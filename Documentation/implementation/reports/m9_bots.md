# Multiplayer bots, lots B1 (2026-12-01), B2–B4 and the navigation cache (2026-12-02)

Contract: [bot contracts](../../contracts/bot_contracts.md).

## Open items (2026-12-02)

Reported from manual play, tracked here until done:

1. **Kill messages show `%s` (fixed 2026-12-02).** The kill notices in the upper-left corner
   print the placeholder instead of the bot's (or victim's) name. Find where the
   notice text is formatted from the original string and why the names are not
   substituted. Cause: retail `cres.dll` stores the two-name kill strings as
   `%%s slagged %%s`, formatted twice by the original; the client now collapses
   `%%` once before the names (multiplayer contract, combat announcements).
2. **Review bot difficulty (done 2026-12-02).** Recheck the five skill levels (`bot_skill` in
   `src/server/bot_brain.cpp`); easy and fair feel too strong. Consider relaxing
   their reaction, aim error, turn rate, vision and hearing, and loading the
   values from an optional bounded config file so they can be tuned without a
   rebuild. Done: easy, fair and normal are softened (bot contract, Skill), and
   an optional `bot_skills.cfg` in the user directory overrides any value
   (`config/bot_skills.example.cfg`). The softer levels have not been judged
   against a human player yet.
3. **Client frame time with several players.** A profile with 6 players on
   `bb_bloodkeep` (client joined to a dedicated server, `dev` build) spends about
   30 % of the frame receiving snapshots (whole-world copies and collision
   re-validation per snapshot), 13 % rebuilding effect sprites and 9 % on model
   lighting; about 116–130 fps against about 980 fps with no other players.
   Partly done: pose batching, sprite batching and silent-voice mixing
   ([client frame cost](client_frame_cost.md)); model lighting remains.
   The in-game host's server now runs on its own thread (2026-12-09): hosting
   with 6 bots went from 118-146 to 276 fps.

Other known gaps (alternate fire, item use, world-model floors, ladders, Team
and CTF goals) are listed in each lot's known limits below. Team regrouping was
added on 2026-12-09 ([bot contracts](../../contracts/bot_contracts.md#team-regrouping-2026-12-09)):
teams stay closer on bb_bodies, bb_jgrave and bb_bloodkeep, not on bb_crypt.
Item use followed the same day ([bot contracts](../../contracts/bot_contracts.md#item-use-2026-12-09)):
medkits, thrown and detonated remote bombs, and proximity bombs laid at pickups.
Mine avoidance followed ([bot contracts](../../contracts/bot_contracts.md#mine-avoidance-2026-12-09)):
bots remember the proximity and time bombs they see and keep out of them; in
`network.bot_mines` they set off 3-42 of 32-74 planted bombs, against 171-189 of
194-211 blind.

## Delivered

- `src/server/bots.{h,cpp}`:
  - `Bot` (an in-process headless client) and `BotIntent`.
  - `bot_profile`.
  - `ServerSession` bot lifetime: `add_bot`, `remove_bot`, rejoin after rotation,
    failure isolation.
  - The per-tick client pump (`run_bots`/`run_bot`) and the shared 20 Hz
    collision replica.
- `ServerSession::tick` runs the bots before `update_match`. `start` admits
  `rules.bots`, and `rotate` rejoins them.
- `ServerNetwork` admission replaces bots when a human finds the server full.
- `MultiplayerRules::bots` and `--bots N`, accepted by the dedicated server and
  by the app's `--host`. The dedicated server's stop line reports bot counters.
- CMake: new `blood2_client_control` library (`network_collision.cpp`,
  `network_movement.cpp`), linked by the client network library and the server
  runtime.
- Tests (`tests/network/server_bot_tests.cpp`):
  - `network.bot_profiles` (headless): names, profile validity, option bounds.
  - `network.server_bots` (private data; a second session for rotation, since one
    process binds one game session at a time), covering:
    - three bots on `multi/bb_crypt`, with collision frames, replayed reports and
      weapon frames;
    - ACK-confirmed walking;
    - original damage death and the bot's own USE respawn;
    - ordered commands;
    - a coexisting human and bot removal;
    - rotation to `multi/bb_fields` with fresh identities and continued reports.

## Verification (2026-12-01, Windows 10, MSVC 19.44, retail data)

The `debug` build of `blood2_server` and the network tests, with retail private
data:
- `network.bot_profiles` passed.
- `network.server_bots` passed (90 s), covering both its bot-session scenario and
  its rotation scenario.
- `network.server_death`, `network.rotation_session` and `network.match_rules`
  passed.

The `dev` (RelWithDebInfo) build ran `ctest -L network -LE gpu`: 171 of 176
passed.
- Four UI tests (`scoreboard_state`, `scoreboard_controls`, `player_notices`,
  `scoreboard_private`) were not run, because the graphical `engine` target does
  not compile with MSVC (see below).
- `network.ctf_capture_processes` failed, also when re-run alone. Its scripted
  runner stops at route point 116/280 on its map. No bots are involved. Before the
  registration workaround below, no multiplayer server could start with this
  compiler at all, so this route never ran on this platform before. It is a newly
  exposed Windows/MSVC behaviour, not a B1 regression.

`blood2-server --world multi/bb_crypt --bots 4 --max-players 8 --ticks 1800` ran
30 s with `bot_reports=3600` and `bot_failures=0`. `--bots 8 --max-players 8` is
refused.

GPU, sanitizer, Linux/macOS and human LAN results are not covered.

## Windows/MSVC findings outside the bots

- **Class registration (fixed).** With MSVC 19.44, in both Debug and
  RelWithDebInfo, some `ClassInfo` records in `src/game/registration.cpp`
  (`ClientLightFX`, `AI_Mgr`, and others) were still zero after static
  initialization when their property list came from an immediately invoked lambda.
  `register_original_classes` then failed, and every `ServerSession` reported
  "Cannot bind original server objects".
  - What fixed it: routing every lambda-built property list through the
    non-constexpr `runtime_properties` makes all records initialize correctly.
    The property values are unchanged.
  - What did not: adding a defaulted member to `ClassInfo` that calls an
    out-of-line function.
  - The exact compiler mechanism is not established.
- **Metal shader headers (fixed 2026-12-02).** MSVC refused the long string
  literals in the generated `src/engine/shaders/pbr_*_frag_msl.h` (C2026), so the
  graphical `engine` target, the app and the UI tests did not build with this
  compiler. The generator now splits each MSL text into adjacent pieces of under
  12,000 bytes with identical bytes ([Metal contract](../../contracts/metal_shader_contracts.md#header-layout-msvc)).
  All 2,852 targets build; the full suite passes 1,641 of 1,644. The three
  failures (`world.destination_private` 39,724 versus 39,745 CityHub triangles,
  `coverage.catalog` exiting 0xc0000409, `train_session.audit` absent blood
  sounds) fail identically on v0.7.0 built with this fix (plus the registration
  fix for the first, to reach its check): tests never run under MSVC before, not
  regressions.

## Known limits

- B1 alone left bots idle; B2 makes them roam (see below). They do not yet aim,
  fire or choose goals: that is the brain (B3).
- There is no wire bot flag; the name suffix identifies bots.
- Replaced bots were not re-added (fixed in B4: evicted bots return).
- The bot collision replica builds its own copy of the primary `CollisionWorld`
  per map, like a remote client. Sharing the server's copy is a possible later
  optimisation.
- The plan's loopback equivalence test (a bot versus a NetworkClient fed the
  same inputs over ENet) is not written yet.

## B2 navigation (2026-12-02)

Contract: [B2 navigation](../../contracts/bot_contracts.md#b2-navigation).

### Delivered

- `src/engine/navigation.{h,cpp}`: `NavigationGraph` covers grid sampling of
  walkable primary triangles, standing-body nodes (steep ground excluded),
  walk/jump/drop edges by body sweeps, a 60 Hz flight check for jumps and drops,
  components, A* with a blocked-edge set, `nearest` and limits. An optional
  `NavigationSweep` adds obstacles.
- `CollisionWorld::triangle(i)`: a read-only triangle copy, for the generator.
- `ServerSession`:
  - generation on a worker thread from the first ready bot's body (it waits for
    the graph);
  - the static world-model obstacle scene;
  - real-movement proofs of jump/drop edges, the blocked-edge set, route
    following, stuck replans and roaming;
  - diagnostics and counters.
- Tests:
  - `network.bot_navigation` (headless, synthetic arena with a floor, step, ledge
    and tower) covers walk/jump/drop classes, a one-way tower, no ledge without a
    jump, determinism, limits and invalid agents.
  - `network.server_bots` (private data) adds the B2 checks on `multi/bb_crypt`:
    one generated graph, a routed walk of about 1,300 units that arrives using only
    the bot's inputs (jump/drop edges proven first), then 30 s of roaming with
    arrivals and no failures.
  - `network_server_bot_tests roam <data> <world> <seconds>` is a diagnostic mode,
    not a CTest case. It reports replans with the steered edge and the world models
    near stalled bots.

### Findings that shaped the design

- **Jump height alone does not prove a jump.** On bb_crypt, a ledge passed a
  vertical-lift test and a simplified flight, yet the real player failed it from
  a 45° slope. The original CMoveMgr marks ground steep when
  `normal.x + normal.z > normal.y`, which refuses the jump and pushes the body down.
  Steep ground now holds no node, and every jump/drop edge a route uses is first
  flown with the real client movement. Bad edges are blocked; on bb_crypt a quarter
  to a half of the probed jump/drop edges are rejected.
- **World models are obstacles.** On bb_fields, bots crept along fences that are
  solid world models outside the primary world, with damage volumes behind them.
  Arrivals went from 8 of 180 routes to 83 of 93 once static solid world models
  joined the sweeps.
- **The body can be larger than the setup.** The setup said 41 half-height while
  the replicated body was 42. The agent takes the largest value, plus 0.5, and
  probes align bodies by their feet.

### Verification (2026-12-02, Windows 10, MSVC 19.44, retail data)

- `dev` and `debug`: `ctest -L bots` passed 3/3. `network.server_bots` took 26 s
  in `dev` and 206 s in `debug`.
- `blood2-server --bots 6 --max-players 8 --ticks 3600` (60 s) results:

  | Map | Nodes | Routes | Arrivals | Route failures | Discarded ticks | Bot failures |
  | --- | ---: | ---: | ---: | ---: | ---: | ---: |
  | `bb_crypt` | 3,992 | 68 | 48 | 2 | 0 | 0 |
  | `bb_fields` | 13,393 | 87 | 77 | 0 | 0 | 0 |

  Before the worker thread, the inline build discarded 71 and 137 ticks.
- Roam diagnostic, 6 bots, 45 s per map (four maps generated at once, so build
  times include contention):
  - All 18 `multi/bb_*` maps the repository names build a graph with no bot failure:
    16 in this run, plus bb_crypt and bb_fields in the server runs. The 2,263- to
    21,939-node graphs took 1.7–35 s in the background.
  - Arrivals per route were high on bloodarena, bloodkeep, chosenarena, drain,
    dustbowl and midgard, and lower on area15, bridge and jgrave, where some
    replans and up to 8 route failures remain.
  - bb_deathcanyon alone took 34.6 s to build; once built, it had 17 arrivals from
    23 routes.

GPU, sanitizer, Linux/macOS and human LAN results are not covered.

### Known limits

- Bots stand until their graph exists the first time a map and body are met: up
  to about 35 s on the largest maps (in `dev`). Later sessions load it from the
  navigation cache (see "Navigation cache" below).
- Doors, platforms and other movers count in their pose at generation (or not at
  all if dynamic). A bot that a mover defeats blocks that edge until the next
  world. Ladders, swimming and teleporters have no edges.
- Nodes sample only primary-world triangles: floors that are world models
  (bridges, platforms) have no nodes.
- Optional per-map override files and the inspector overlay are not written yet.
- Other players are not avoided; a bot that bumps one may replan.

## B3 Bloodbath brain (2026-12-02)

Contract: [B3 Bloodbath brain](../../contracts/bot_contracts.md#b3-bloodbath-brain).

### Delivered

- `src/server/bot_brain.{h,cpp}`:
  - the skill table (levels 1–5);
  - the weapon table: preference and preferred band, with projectile speed, range
    and splash taken from the original `weapon_definition`;
  - pickup recognition from `Models/Powerups/<name>_pu.abc`;
  - angle helpers.
- `src/server/bot_think.cpp`: ray-checked sight and the target memory with
  measured velocity, skill-limited aim with lead and noise, fire gating, weapon
  slot choice, and the fight/chase/item/roam goals. Route following moves
  relative to the aimed view.
- `BotMind` per bot. Private roster and stats events now feed it.
- `MultiplayerRules::bot_skill` and `--bot-skill 1..5`, for the dedicated server
  and the app's `--host`.
- Counters and wall-time diagnostics (`bot_seconds`, `bot_think_seconds`,
  `step_seconds`, `player_seconds`), and `bot_mind(player)`.
- Tests:
  - `network.bot_brain` (headless) covers the skill ordering, weapon scores and
    splash band, pickup model parsing and angle wrapping.
  - `network.bot_profiles` adds `--bot-skill` bounds.
  - `network.server_bots` adds a 90 s autonomous match: 4 bots at skill 4 on
    `multi/bb_crypt`, needing sightings, shots, chases, at least two original
    frags and respawns, and no failures. One run gave 11 sightings, 1,086 shots,
    12 switches, 8 item goals, 25 chases and 5 frags.
- The `roam` diagnostic takes a bot count and now prints combat and timing lines,
  the pickups in view, and each bot's stats and graph component.
  `BLOOD2_BOT_TRACE` prints the first bot's route twice a second.

### Findings

- **Stats slots are not ammunition.** Retail Bloodbath profiles carry a weapon
  type in every slot (knife plus types 1–9) whether loaded or not. Weapon pickups
  therefore count unless that slot is the held one and loaded. Empty held slots
  are remembered for a minute, until an item is collected or until respawn.
- **Large maps are slow to fill.** On `bb_bloodarena` (12,719 nodes), six bots
  met only a few times in three minutes. Roaming toward pickups helps; hearing
  would need bot audio streams, which B1 keeps unstarted.
- **Server capacity, not bot logic, limits the bot count.** At 60 Hz on the
  test machine (`dev`), per-tick wall time on `bb_crypt` was:

  | Players | Simulation step | Bot pump | of which brain |
  | ---: | ---: | ---: | ---: |
  | 1, roaming | 3 ms | | |
  | 6, fighting | 9.4 ms | | |
  | 10, roaming | 14 ms | | |
  | 10, fighting | 16 ms | 2.4 ms | 0.7 ms |
  | 15, fighting | 26 ms | 4.4 ms | 1.6 ms |

  Holding fire or skipping weapon frames hardly changes the step. With ten
  players, movement replay (`player_seconds`) takes about 5 ms; the rest is the
  original object update. So about 1.2 ms per player per tick goes to simulating
  each player, human or bot. With 15 bots, the dedicated server discarded 4,384
  of 5,400 ticks on `bb_crypt` and 5,542 ticks on `bb_bloodarena` (more than the
  ticks run).

### Verification (2026-12-02, Windows 10, MSVC 19.44, retail data)

- `ctest -L bots` passed 4/4 in `dev` (server_bots 70 s) and in `debug`
  (server_bots 540 s).
- Six-bot, 90 s roam diagnostics (`dev`), skill 3:

  | Map | Frags |
  | --- | ---: |
  | `bb_fields` | 39 |
  | `bb_rooftop` | 31 |
  | `bb_jgrave` | 35 |
  | `bb_power` | 42 |
  | `bb_dustbowl` | 28 |
  | `bb_crypt` | 13 |
  | `bb_bridge` | 7 |
  | `bb_midgard` | 5 |
  | `bb_condemned` | 3 |

  `bb_bloodarena` reached 3 frags in 180 s. None of these runs had a bot failure,
  a movement failure or a warning. Deaths exceed frags slightly: splash
  suicides, as in the original rules.

GPU, sanitizer, Linux/macOS and human-versus-bot LAN play are not covered (the
graphical client does not build with MSVC here).

### Known limits

- No hearing, no alternate fire, no inventory items, no dodging of projectiles
  and no ledge awareness while strafing (a bot can strafe off a ledge).
- One skill level per server.
- No Team or CTF goals; teammates are excluded as targets and, since
  2026-12-03, a ready shot waits while a teammate is in the line of fire.
- About 15 players exceed the 60 Hz server step on this machine; a profile of
  the per-player object update is the follow-up.
- Bots wait for their navigation graph the first time a map is met (B2 limit;
  cached afterwards).

## B4 host controls (2026-12-02)

Contract: [B4 host controls](../../contracts/bot_contracts.md#b4-host-controls).

### Delivered

- `MultiplayerSetup::bots` / `bot_skill`, validated in `request` and mapped to
  `MultiplayerRules`.
- Host page rows `Bots` (number) and `Bot skill` (Easy/Fair/Normal/Hard/Expert),
  in `src/app/multiplayer_screen.{h,cpp}`.
- Host pause-menu rows `Add bot` / `Remove bot`, in `src/app/network_frontend.cpp`.
- `ServerSession`:
  - a kept bot count (`bot_target`) and `evict_bot` for network admission;
  - `set_bot_capacity`, called by `ServerNetwork::listen`;
  - rate-limited returns of missing bots (`bot_refills`), with returning bots
    reusing the lowest free profile;
  - `bot_names()`.
- LAN discovery offers count humans only.
- Tests:
  - `network.multiplayer_setup` covers the bot rows' rules mapping and bounds.
  - `network.server_bots` adds the kept count: capacity four; a second human
    evicts a bot, which does not return while the server is full, then returns
    with its old name once the human leaves. An explicit removal lowers the count
    for good.

### Verification (2026-12-02, Windows 10, MSVC 19.44, `dev`, retail data)

- `ctest -R 'bot|multiplayer_setup|rotation_session|server_death|match_rules|admission'`
  passed 13/13.
- `network.server_bots`, `network.admission_processes` and `network.discovery`
  passed after the final link.
- The graphical client still does not link with MSVC (shader header C2026), so
  the new menu rows were compiled (the `network_frontend.cpp` and
  `multiplayer_screen.cpp` objects) but not run here. The menu needs a manual
  check on a platform where the client builds.

### Known limits

- Host-page bot values are not saved between runs, like the other host fields.
- The in-session rows add or remove one bot at a time; no skill change in
  session.
- Bots are marked only by their name suffix (no roster bit).

## Navigation cache and stalled item choice (2026-12-02)

### Delivered

- `NavigationGraph::serialize`/`deserialize` write and check a little-endian
  image of a built graph. `navigation_key` hashes (SHA-256) the generator
  version, agent, limits and every primary triangle; the server adds each
  static obstacle's pose, dimensions, flags, kind and posed geometry.
- The navigation worker loads `cache/navigation/<key>.b2nav` from the user
  directory when present and valid, else generates and writes it atomically. A
  refused file is reported, regenerated and replaced; a failed write is
  reported and the generated graph still used. Counters cover loads, writes and
  failures, also on the dedicated server's stop line.
  `set_bot_navigation_cache(false)` turns it off.
- Item choice no longer stalls bots. Before, a bot whose best pickup was
  unreachable cleared its current route before trying to plan to it. The plan
  failed and only that one pickup was remembered as unreachable. With two such
  pickups the bot alternated between them four times a second and wiped every
  roaming route, so it stood still. Now:
  - a failed item plan keeps the current route;
  - every unreachable pickup is skipped for 10 s;
  - pickups in another graph component are not considered at all.

### Findings

- The cache made the start of the `network.server_bots` match repeatable,
  which exposed the stall. In the old start the graph arrived after a varying
  wall-clock delay, and runs usually passed. From the cache, all four bots froze
  after the first fight: the same totals at 90 s and at 180 s, with one bot left
  at 9.8 health beside unreachable health pickups.
- `bb_crypt` has 83 graph components, so pickups out of a bot's reach are
  common there.

### Verification (2026-12-02, Windows 10, MSVC 19.44, `dev`, retail data)

- `ctest -L bots` passed 4/4 twice in a row. The second run checks that
  `network.server_bots` clears its own cache directory, since CTest keeps test
  user directories between runs.
- `network.bot_navigation` covers:
  - an exact round trip (nodes, edges, costs, nearest, routes, re-serialized
    bytes);
  - keys that change with the agent, the limits and the geometry;
  - refusal of a wrong key, truncation, trailing bytes, magic, format, edge
    target, edge kind, edge range, node cell and limit violations, each leaving
    an empty graph.
- `network.server_bots`:
  - `bb_crypt` generated in 1.55 s, then loaded from the cache in 0.08 s with
    the same nodes and edges;
  - a damaged file was refused, regenerated and replaced.
- The 4-bot, 90 s skill-4 match on `bb_crypt`, before and after the item fix:

  | Start | Frags before | Frags after | Sightings after |
  | --- | ---: | ---: | ---: |
  | Cached graph | 1 | 18 | 53 |
  | Generated graph | 5 | 20 | 119 |

- `bb_deathcanyon` (4 bots, 10 s): the first run generated the graph (33.5 s)
  and wrote a 1.6 MB file. The second run loaded it at once; the whole run took
  4.6 s of wall time.
- The graphical client still fails to build with MSVC (shader header C2026), so
  only the server and test targets were built.

### Known limits

- The cache is never pruned: one file per map, body and obstacle pose (about
  0.1–1.6 MB each).
- A change to the generator that keeps `navigation_generator_version` would
  reuse stale graphs. The version must be raised with any change to generation
  output.

## All-maps soak (2026-12-02)

`network_server_bot_tests soak <data> [seconds=300] [bots=6] [stuck limit=0]
[map filter]` runs every retail `bb_*` map in one process. A bot is **stuck**
when it is alive, sees no enemy and stays within 64 units for 10 s; each stall
counts once and is printed with the bot's state (`BLOOD2_BOT_TRACE` adds a 5 s
trace). The run fails on any bot, movement or control failure, any bot warning,
a missing graph or too many stalls on one map. `-DBLOOD2_BOT_SOAK=ON` registers
it as `network.bot_soak` (6 bots, 300 s, at most 5 stalls per map; about 35
minutes). The `probe <data> <world> x y z hx hy hz` mode reports what a box
overlaps (primary world, objects, floor below).

### Bot fixes

- **Pickups out of reach.** A route ending about 45 units short of a raised
  pickup counted as "reached", dropped the item and picked it again. The bot now
  walks the rest for 2 s (jumping if it is higher), then skips the pickup for
  30 s if it is still there.
- **Islands and pits.** Roaming drew random nodes from the whole graph, so a bot
  on a small or one-way-entered area found no route and stood. Roaming now uses
  strongly connected regions (drops are one-way): a large region roams itself; a
  small one routes into a large region, else roams what it can reach. Only a bot
  with no node, or at a dead end, walks directly toward a nearby node. A first
  attempt that walked straight at the nearest large-region node made `bb_bridge`
  worse (120 escapes into walls, frags 60 to 37) and was replaced.
- **Unreachable first node.** A walk route now starts at its second node when the
  body is within a cell and a step of the first.

### Server fixes found by the soak

These affect human players too:

- **Session strings ran out.** Every map created 30,000–37,000 strings a minute
  with six players while about 20 were live. Each took a permanent token, so
  string creation failed after about two minutes; on `bb_bloodkeep` this showed
  as bots unable to rejoin ("session string token limit"). Released handles are
  now reused after a 16,384-release quarantine
  ([contract](../../contracts/message_lifetime_contracts.md#session-strings)).
- **Embedded tall spawns.** Three `bb_bloodkeep` markers sit in niches too low for
  Gabriella; the body entered embedded and both the client prediction and the
  server replay failed until the player was removed. `MoveObjectToGround` now
  refuses an embedded network player, which takes the existing next-marker retry
  ([contract](../../contracts/multiplayer_contracts.md)).
- **Firing against a wall.** A player eye pressed against a surface made the
  eye-alignment ray hit at the muzzle; the zero direction was refused as
  `Invalid`, which removed the network player. The spread direction is now kept
  ([contract](../../contracts/weapon_contracts.md)).
- Failure messages now name the fire result, weapon and hand, and a removed bot's
  warning includes its client and server body.

### Results (Windows 10, MSVC 19.44, `dev`, retail data, 6 bots, 300 s per map)

| Map | Frags before | Stalls before | Frags after | Stalls after |
| --- | ---: | ---: | ---: | ---: |
| `bb_area15` | 204 | 0 | 209 | 0 |
| `bb_bloodarena` | 82 | 9 | 95 | 0 |
| `bb_bloodkeep` | 70 | 22 | 157 | 0 |
| `bb_bodies` | 152 | 0 | 159 | 0 |
| `bb_bridge` | 71 | 14 | 55 | 5 |
| `bb_brownstar` | 176 | 0 | 183 | 0 |
| `bb_cabana` | 123 | 8 | 134 | 0 |
| `bb_chosenarena` | 123 | 1 | 119 | 0 |
| `bb_condemned` | 93 | 7 | 84 | 1 |
| `bb_crypt` | 132 | 0 | 135 | 0 |
| `bb_deathcanyon` | 125 | 3 | 128 | 0 |
| `bb_drain` | 140 | 0 | 124 | 0 |
| `bb_dustbowl` | 127 | 2 | 130 | 0 |
| `bb_fields` | 156 | 0 | 162 | 0 |
| `bb_jgrave` | 151 | 3 | 140 | 0 |
| `bb_midgard` | 142 | 0 | 118 | 0 |
| `bb_power` | 167 | 0 | 174 | 0 |
| `bb_rooftop` | 129 | 3 | 110 | 0 |
| **Total** | **2,363** | **72** | **2,416** | **6** |

- "Before" also had bot removals on `bb_bloodkeep` (prediction failures, then
  rejoins refused by the string limit); "after" has no failure or warning on any
  map.
- `ctest -L network`: 175/179 passed; the 4 not run are UI tests whose program
  needs the graphical engine (MSVC shader header C2026).
- Results depend on the maps run before in the same process (a lone
  `bb_chosenarena` run had no stall where the full run once had six), but each
  full sequence repeats exactly.

### Known limits

- `bb_bridge` keeps 5 stalls: bots that reach the bridge deck stand on a
  world-model floor with no nodes (B2 samples only primary-world triangles), and
  routes along a wall at z = −652 make no progress.
- (Fixed 2026-12-02.) `bb_chosenarena`, `bb_dustbowl`, `bb_fields` and `bb_midgard`
  showed no item goals. The pickups were recognised, but a pickup's origin sits
  near the floor and `nearest()` refuses nodes more than a step above the query,
  so most pickups on every map found no node (191 of 207 on five maps checked).
  Pickups are now looked up at standing body height. A soak afterwards: pickup
  goals 1,349 to 2,640 over all maps, stalls 5 to 2 (`bb_bridge` 5 to 0), frags
  2,251 to 2,195. `bb_fields` still has about one: on its open ground the
  distance falloff leaves little worth the walk (tuning, not a lookup failure).
- The soak counts standing still, not wandering without purpose; frags are the
  only quality signal.

## Hearing, lot B5 (2026-12-02)

Bots now hear enemies through the audio stream a network client plays (contract:
[bot contracts, Hearing](../../contracts/bot_contracts.md#b3-bloodbath-brain)).

### Delivered

- A bot starts its peer audio stream on join (`begin_audio`) and drains it every
  tick. A sound counts when its emitter is an enemy roster player and its
  loudness at the bot's eye, as the client mixer computes it, reaches the skill
  threshold (0.35 easy to 0.08 expert). The loudest such noise of a tick is
  remembered.
- With no enemy in view and at least 35 % health, a new noise becomes the
  target: the bot turns toward it and chases its position; sight then takes
  over. Hearing never fires.
- A chase that no route reaches now drops the target at once and ignores noises
  for three seconds. Without this, hearing raised soak stalls from 6 to 48: bots
  on islands kept unreachable targets and stood until they forgot them.

### Verification (Windows 10, MSVC 19.44, `dev`, retail data)

- `ctest -L bots` 4/4. In `network.server_bots` both listening bots heard a
  bot's shots, attributed to its object and position; the 90 s match perceived
  2,184 noises and took 23 targets from them (frags 23 before the chase fix,
  29 after; 18 without hearing).
- All-maps soak, 6 bots, 300 s each: passed.

  | | Before hearing | With hearing |
  | --- | ---: | ---: |
  | Frags | 2,416 | 2,604 |
  | Sightings | 14,031 | 15,175 |
  | Stalls | 6 | 3 |

  `bb_bloodkeep` rose from 157 to 177 frags and `bb_bridge` from 55 to 72. The
  stalls left are one blocked route on `bb_bridge` and an off-graph ledge on
  `bb_deathcanyon`. `network.bot_soak` allowed at most 3 stalls per map; the retuned skills (2026-12-02) put bb_bridge at 5, its run-to-run range, so the limit is 5 again.

### Known limits

- Only noises a player makes count: an explosion's emitter is the projectile,
  not its shooter, so distant explosions are not investigated.
- No memory of several noises: the loudest of each tick wins.

## Teammates in the line of fire (2026-12-03)

Team modes already skipped teammates as targets and noises. Bots still fired
through teammates standing between them and an enemy, and splash weapons hit
teammates near the target.

- `bot_shot_blocked` (`bot_brain.cpp`) tests one teammate box against the shot:
  across the eye-to-aim segment, widened by 16 units plus 0.06 per unit along it
  for spread, or, for a splash weapon with team damage on, inside the original
  damage radius (`BotWeapon::radius`, from `m_nDamageRadius`) around the aim point.
- `bot_teammate_in_fire` (`bot_think.cpp`) applies it to every visible roster
  teammate when a shot is otherwise ready; a held shot counts in
  `bot_friendly_holds`.
- `network.bot_team` (private data): 6 bots, skill 4, Team on bb_crypt for 90 s.
  Kills and damage are classified from each player's original last-damage record.

  Most runs started from an empty user directory, where the navigation graph is
  generated first; the match then differs from run to run.

  | Totals | Hold disabled (5 runs) | Hold (7 runs) |
  | --- | ---: | ---: |
  | Enemy kills | 144 | 203 |
  | Team kills | 10 | 3 |
  | Damage to enemies | 16,155 | 22,836 |
  | Damage to teammates | 819 (164 a run) | 251 (36 a run) |
  | Teammate share per run | 1/13 to 1/38 | none to 1/27 |

  One match cannot separate the two (their per-run shares overlap; a first limit
  of 1/30 failed the seventh run with the hold), so the test is a regression
  guard: teammate damage at most 1/10 of enemy damage, team kills at most 1/5 of
  enemy kills and at least one held shot. `network.bot_brain` checks the geometry (in the
  line, spread room, beside, overhead, behind the shooter, behind the target,
  inside the splash radius, a degenerate line).

### Stacked players (a server bug)

The first Team runs removed a bot deterministically: "Remote player position
collision failed". The replay now appends the engine's reason, which named a
start overlap of 0.0101357 against another player, normal straight up: one
player stood on another's head. A body's own sweeps leave its top 0.01 out
(the head skin, contact overlap contract), so the lower player can rise until
its real head is that skin inside the upper player's feet, and float rounding put
the upper player just past the 0.01 tolerance. Humans stacked the same way would
be removed too. Tolerant sweeps now accept another head-skinned body's skin on
top of their tolerance (contact overlap contract, Stacked bodies).

All-maps soak after both changes (Bloodbath, 6 bots, 300 s per map): passed, frags
2,242, stalls 2 (both `bb_bridge`, as before), no bot warning.

### Known limits

- No regrouping, covering or flag goals: bots still play Team as Bloodbath with
  the other team as enemies.
- The test uses straight-line geometry; a teammate behind a wall next to the line
  can hold a shot that would have hit the wall first.

## Moving floors and ladders survey (2026-12-03)

`network_server_bot_tests survey <data>` lists, per Bloodbath map, the world
models and volumes bots can meet (movers with direction, distance and trigger
mode; solid fixed models with a walkable top), then waits for the map's graph and
searches forward from the node under each spawn point. A pickup counts as missed
when no reached node lies within 96 units horizontally of it. The session exposes
`bot_regions()` (strongly connected regions) for such diagnostics.

Navigation nodes sample only the primary world, so no world model is ever a
floor for planning, fixed or moving. Nodes also cover walkable tops outside the
play area, which is why reach is measured from the spawns, not by region size.

| Map | Reached | Missed pickups | Lifts | Ladders | Fixed world-model floors |
| --- | ---: | ---: | ---: | ---: | --- |
| `bb_area15` | 60 % | 18 / 41 | 5 | | |
| `bb_bloodarena` | 86 % | 1 / 67 | 5 | 14 | |
| `bb_bloodkeep` | 98 % | 0 / 38 | | | |
| `bb_bodies` | 100 % | 1 / 36 (by the lift) | 1 | 1 | |
| `bb_bridge` | 87 % | 2 / 83 | | 13 | grates, crates (deck at y 184) |
| `bb_brownstar` | 96 % | 6 / 78 | 1 (640 travel) | | step, crates |
| `bb_cabana` | 97 % | 1 / 42 | 2 | 2 | |
| `bb_chosenarena` | 65 % | 7 / 79 | | | four pillars |
| `bb_condemned` | 61 % | 9 / 97 | | 3 | |
| `bb_crypt` | 95 % | 5 / 35 | | | |
| `bb_deathcanyon` | 98 % | 0 / 26 | | | |
| `bb_drain` | 99 % | 2 / 32 | | | |
| `bb_dustbowl` | 98 % | 0 / 66 | | 1 | |
| `bb_fields` | 50 % | 0 / 39 | | | (fences) |
| `bb_jgrave` | 78 % | 1 / 62 | | | |
| `bb_midgard` | 89 % | 6 / 42 | 5 (2 use-triggered) | | |
| `bb_power` | 96 % | 1 / 44 | | | catwalks, floor plates |
| `bb_rooftop` | 23 % | 6 / 54 | | 4 | grated roof, boxes |

- 66 of 961 pickups (7 %) are out of reach, and about 25 of them are the
  valuable ones (mega health, invulnerability, anger, stealth, wards), which
  designers put on lifts, ladders and ledges.
- Lifts: 19 vertical `Door`s on 6 maps. All but midgard's two are self-, touch- and
  use-triggered, mostly start open and wait 0.5–3 s. `bb_area15` alone misses 18
  pickups and has only lifts; `bb_midgard` and `bb_bodies` misses lie by lifts.
- Ladders: 38 `Ladder` volumes on 7 maps (14 on `bb_bloodarena`, 13 on
  `bb_bridge`). No missed pickup lies within 64 units of one, so their share of the
  misses is unproven; they matter more for routes than for items.
- Fixed world-model floors: real on `bb_power`, `bb_bridge`, `bb_chosenarena`,
  `bb_brownstar` and `bb_rooftop`; most of their area is also reachable on primary
  floors around them. `bb_bridge`'s deck is where its remaining stalls happen.
- Not attributed yet: the misses on `bb_condemned`, `bb_crypt`, `bb_chosenarena`,
  `bb_drain` and `bb_rooftop` may need ladders, jumps the graph rejects or
  world-model floors.

### Fixed world-model floors (generator 2, 2026-12-03)

Graph nodes now also sample the walkable tops of the fixed world models the
obstacle sweep collides with (bot contract, B2 Geometry). Doors, sky objects and
models narrower than a body are left out; a first run without the width rule put
routes along bb_bridge's 4-unit fences.

| Map | Reached before | Reached after | Missed pickups |
| --- | ---: | ---: | --- |
| `bb_bridge` | 87 % | 89 % | 2 → 2 |
| `bb_condemned` | 61 % | 62 % | 9 → 8 |
| `bb_rooftop` | 23 % | 23 % | 6 → 5 |
| `bb_fields` | 50 % | 100 % | 0 → 0 |
| `bb_power` | 2,288 nodes | 2,345 nodes | 1 → 1 |

Gain is small: most fixed floors also have primary floor around them. On
bb_fields the fence tops link the arena to the area beyond (a one-way drop, no
pickups there). bb_power gains about 1,200 nodes on a ceiling grating that no spawn
reaches.

All-maps soak with the width rule: passed, frags 2,215 (2,242 before), pickup goals
2,683 (2,587), stalls 4 (bb_bridge 2, bb_deathcanyon 2).

**bb_bridge's panel stall.** Its traced stall (one bot pushing for 200 s) is a
4 × 128 × 128 panel at 3038, -88, -1216 (object 69) across a walk edge. This
paragraph first called it a closed `RotatingDoor`; the probe's class column
(added with the door step) shows it is `pr0n03`, a `CDestructableBrush` poster.
A suspected client/server collision mismatch was ruled out: the panel is in the
graph's obstacles and a body sweep stops at it (`crossing` diagnostic). The cause is
the route's start node: against the panel's near face (x 3052) no node lies within
the nearest-node window on that side, so `nearest` picked one at x 3008 behind the
panel. The bot steered straight at it, never left its start node (so no edge could
be blocked) and replanned the same route for 200 s. Since 2026-12-03 a route starts
at the closest node a body sweep reaches (`bot_start_node`, below). Without floors
the same stall appeared (125 s); whether a run met it decided much of the map's
score (25 to 64 frags across runs).

### Lifts (2026-12-03)

Runtime `Lift` links join the node beside a lift's bottom stop to the node beside
its top (bot contract, B2 Lifts); bots ride them by inputs only. Static `Door`s
(move distance 0) became floors in the same change, which gave bb_area15 its upper
level.

Three mistakes found on the way, each by a trace:

- World-model shells are stored in their authored frame (`position - origin`
  offsets them, as in `sweep_shape`); the first lift table, and the survey's mover
  boxes, read them unshifted, so every stop height was wrong.
- bb_area15's lifts rest at the bottom and are triggered by a box spanning the whole
  shaft: a bot waiting beside it starts the lift at once. Boarding now needs the
  lift top within half a step above the bottom stop, so a bot steps on as it
  begins to rise.
- Walking into a lift that rests low while it is away (another rider) dropped bots
  into the open shaft under the returning lift: bb_bloodarena had nine stalls and
  72 frags. Such a lift is now waited for beside the shaft.

| | Before lifts | With lifts |
| --- | ---: | ---: |
| Missed pickups (survey, 18 maps) | 64 | 47 |
| `bb_area15` missed pickups | 18 | 0 |
| Lift links | | 18 on 6 maps |

`bb_bodies`' lift is not linked: its top has no way back down (a 380-unit drop).
`bb_midgard`'s `powerlift` and `maindoor` are use-triggered and not handled.

All-maps soak: passed, frags 2,212, pickup goals 2,677, stalls 8; 32 rides (area15
5, bloodarena 10, cabana 9, midgard 8), one given up (bb_brownstar's 640-unit lift,
whose top was already reachable on foot). `network.bot_lift` checks a single ride on
bb_area15 (about two seconds from boarding to the top node).

### Doors (2026-12-03)

The graph recorded doors as they stood at generation, so the doorways of closed
doors had no edges and bots never planned through them. Usable doors (bot contract,
B2 Doors) are now left out of the obstacles, and a bot stalled at one sends USE
along its route, which the original branch relays through the door's trigger.

- Usable doors per map: bb_jgrave 6 (`door12`, `door13`, `Door12`, `Door16`,
  `rdoor1`, `rdoor2`, through their own or a covering map trigger), bb_bridge 2
  (`door01`, `door02`), bb_chosenarena 2 (arena doors, a covering touch trigger),
  bb_brownstar 1 (`secret`), bb_condemned 1. bb_bridge's `lid01` hatches rotate
  about pitch and stay obstacles: the first version left them out, routes dropped
  through the closed lids, and a single bot could not leave its spawn.
- Survey: bb_brownstar's invulnerability behind `secret` comes within reach (46
  pickups out of reach in all, from 47).
- All-maps soak: passed, frags 2,231, stalls 10; 100 door uses (bb_jgrave 40,
  bb_condemned 25, bb_bridge 16, bb_chosenarena 12, bb_brownstar 7). bb_jgrave
  alone, after the 32-unit sliding rule: 61 uses, frags 141.
- `network.bot_door` waits for bb_bridge's `door02` to close (a body in its swing
  keeps it open), then sends a bot through: one use, then passed.
- Found on the way: bb_bridge's remaining stall is not a door (see the corrected
  panel paragraph above); a solid model prop (object 21, OT_MODEL, near a spawn)
  is invisible to the graph, which only knows world models, so a fixed goal there
  can fail until the bot picks another.

Not handled: bb_midgard's `powerlift` and `maindoor`, sent by triggers on wall
buttons elsewhere.

### Route start behind a wall (2026-12-03)

bb_bridge's long stall (the poster panel paragraph above) was not a collision
mismatch but a route starting at a node behind the panel. Routes now start at the
closest node a body sweep reaches (bot contract, B2 Route start). The `crossing`
diagnostic (`network_server_bot_tests crossing <data> <world> x y z x y z`) prints
the nodes and route near a segment and a body sweep along it in the graph's
obstacle scene; `bot_static_scene()` exposes that scene.

All-maps soak: passed, frags 2,254, pickup goals 2,718, stalls 4 (bb_bridge 3, the
longest 13.7 s instead of 84 to 200 s; bb_brownstar 1). bb_deathcanyon's off-graph
ledge stall no longer appears. bb_bridge scored 78 frags in two runs on the same
graph (25 to 64 before).

### Button lifts on bb_midgard (2026-12-03, not merged)

A "remote lift" link was prototyped: a vertical Door resting at its top that a map
Trigger fired by USE lowers (bb_midgard's `powerlift`, `maindoor`); the link ran
from the node where the button is used to the node beside the top stop (press,
walk the route to the bottom side while it descends, board, ride). It built and
ran, but bb_midgard's layout does not fit it, so it was not merged (the patch was
kept outside the repository):

- `maindoor` lowers the main floor (top 0) into a basement (-176) for six seconds.
  Its useful trip is down: press a main-floor button, run to the lowered platform
  and drop into the basement, where the four missed proximity bombs lie. Both
  links built ran from a main-floor button to the main floor. The basement button
  (`switch4`) gave no link because nothing on the graph reaches the basement.
- `powerlift` carries the mega health and necro ward on its own top (224), next
  to an upper walkway; moving doors are not floors, so the graph has no node on
  it. Its button is about 1,300 units away on that walkway.

Covering them would need a press-then-drop link into the lowered platform's shaft
and nodes on the top of a lift that rests up (falling off it is a drop when it
lowers). The six pickups stay out of reach.

### Solid props (2026-12-03)

The survey's prop line lists solid model objects the graph did not see: 105
`CDestructableModel` props on 6 maps (bb_jgrave 28, bb_fields 24, bb_condemned 24,
bb_bridge 17, bb_crypt 10, bb_rooftop 2), all model bodies the replica marks
dynamic. Non-pushable ones are now generation obstacles, and a box top a body fits
on is a floor (bot contract, B2 Geometry). The first build failed every map with a
prop ("Invalid client collider identity or state"): the obstacle scene needs its
colliders in slot order, so the list is now sorted.

All-maps soak: passed, frags 2,193, stalls 2 (4 before), route failures 6 (9).

| Prop map | Frags before | Frags after | Stalls before | Stalls after |
| --- | ---: | ---: | ---: | ---: |
| `bb_bridge` | 78 | 92 | 3 | 0 |
| `bb_condemned` | 95 | 101 | 0 | 0 |
| `bb_crypt` | 125 | 134 | 0 | 0 |
| `bb_rooftop` | 100 | 111 | 0 | 0 |
| `bb_jgrave` | 138 | 140 | 0 | 1 |
| `bb_fields` | 126 | 126 | 0 | 0 |

Pickup goals fell overall (2,718 to 2,487), including on maps with no props and an
unchanged graph (bb_deathcanyon 102 to 75). A run repeats exactly only when bots
start on the same tick, which depends on how long the cached graph takes to load on
the worker thread: bb_bloodarena and bb_brownstar repeated exactly, bb_area15,
bb_bloodkeep and bb_bodies did not. Those differences are run variation, not props.

### Ladders (2026-12-04)

`add_bot_ladders` turns each visible `CC_LADDER` volume of the bot replica into
runtime `Ladder` links (bot contract, B2 Ladders): one up link from the lowest
node by the volume to the highest, and a down link unless the top already drops to
the foot. Climbing is by inputs only, as CMoveMgr allows a player: jump climbs and
crouch descends inside the volume, where there is no gravity.

Found while testing, map by map (`network_server_bot_tests ladder <data> <world>
[index]`):

- **bb_condemned**: a generated drop edge passes through a ladder volume, and the
  bot hung there for ever (no gravity, and the stuck rule needs a standing body).
  Off the ground in a volume, a bot on any edge now crouches toward a lower node
  (straight down) or jumps toward a higher one. A bot that plans while held halfway
  up starts its route at that ladder's foot, since no node lies within reach.
- **bb_dustbowl**: the ladder rises through a shaft barely wider than the body.
  Descending, the bot walked past the opening; it now walks to the middle of the
  open floor over the volume (`BotLadder::entry`, found by sinking a body 10 units
  at footprint samples), the last 24 units at walking speed. Once in, it crouches
  with no sideways input: moving sideways met the rim and the stair rule lifted it
  back onto the floor. Its feet then hovered 0.4 units above the volume's top while
  the engine still held it there, so the crouch test allows one unit of slack. The
  up test allows none: with slack the bot pressed jump while still on the ground and
  climbed at 8 units a second.
- The end of a ladder edge counts only standing; arriving within a step of the
  top node while still in the volume left the bot hanging.
- bb_condemned's second ladder is reached from its foot node only at a wall corner,
  where the bot stands touching the volume and does not climb. Requiring a standing
  spot that overlaps the volume refused good ladders too (bb_rooftop's volumes sit
  flush in their wall and the engine counts touching as inside), so that check was
  dropped. The edge is given up instead, now after the rise at 200 units a second
  plus three seconds (it was 100 plus six, longer than the soak's stall window),
  and stays blocked for every bot.

Ladder test (one bot, foot, top and back down; retail data): passes on
`bb_cabana`, `bb_bloodarena`, `bb_bridge`, `bb_condemned`, `bb_rooftop`,
`bb_dustbowl` and `bb_bodies`. `network.bot_ladder` (bb_cabana) and
`network.bot_ladder_shaft` (bb_dustbowl) run it under CTest.

| Map | Ladder links | Climbs (up or down) | Given up |
| --- | ---: | ---: | ---: |
| `bb_bloodarena` | 12 | 47 | 0 |
| `bb_bodies` | 1 | 0 | 0 |
| `bb_bridge` | 8 | 6 | 0 |
| `bb_cabana` | 2 | 3 | 0 |
| `bb_condemned` | 4 | 2 | 1 |
| `bb_dustbowl` | 2 | 1 | 0 |
| `bb_rooftop` | 3 | 0 | 0 |

All-maps soak (6 bots, 300 s per map): passed, frags 2,268 (2,193 before),
pickup goals 2,627 (2,487), route failures 4 (6), stalls 1 (2; bb_brownstar, no
ladder). The first soak run, before the held-in-volume route start and the shorter
give-up, had 9 stalls, 5 of them on bb_condemned.

The 38 surveyed volumes give 32 links: split volumes share one pair, and some
tops the graph already reaches. Unverified: whether bots use ladders to reach
pickups (the survey's missed pickups lie away from them).

### bb_brownstar's lift stall (2026-12-04, not merged)

The one stall left in the ladder soak sits at bb_brownstar's `lift1` (128 × 128,
rising 640 units, touch-started), reproducible at 6, 8 and 10 bots:

- A bot that boards at a corner stands still waiting for the ride; one not touching
  the lift's trigger never starts it. A bot standing on the corner with its centre
  just past the footprint is also not counted as riding.
- The graph was generated with the lift resting over its 16-unit pit, so walk edges
  cross its top as if it were floor. With the lift up, bots following them drop into
  the pit and keep chasing nodes on its rim they cannot reach.

Tried, then dropped: boarding at the centre, counting a corner as riding and stepping
out of the shaft got the lift ridden; leaving riding lifts out of the generation
obstacles and blocking edges into their shaft cleared bb_brownstar (0 stalls at 6, 8
and 10 bots); blocking edges across the lift with the generation unchanged did not
(1–3 stalls). Every variant jammed bb_cabana's column lift (256 units tall, rising 496)
at 6 bots, which the committed code runs clean at 6 and 10: the lift stops halfway down
on a bot below it.

The Door port never pushes or crushes a body under a descending mover; it retries
each update (door contract, crushing pending). Any body in a lift shaft, human or bot,
freezes the lift until it leaves. That engine gap, not bot steering, is the fix to make
first; the committed code keeps its single bb_brownstar stall, within the soak limit.

### CTF goals (lot B6, 2026-12-04)

Bots now play CTF ([contract](../../contracts/bot_contracts.md#b6-ctf-goals)):
grab the enemy flag, carry it to the own stand, capture when the own flag is home,
return the own dropped flag by touch, and guard (every third team member, or a
carrier waiting for the own flag). Stands are found once per graph from the
replica's `flagbase.abc` skins. Each team's flag is bound by identity at that
point, because ctf_jam's scenery reuses the flag models. A flag's status comes
from the replica, but its position away from the stand only from the bot's own
sight.

Findings along the way:

- **Retry tick.** A once-a-second retry written as `ticks_ % 60` never fired:
  brains think every 15 ticks from an arbitrary offset. It is now an explicit
  retry tick.
- **ctf_jam scenery.** The first visible flag model was taken as the team flag.
  On ctf_jam, scenery flags in midfield then looked "dropped", and every bot
  went to return them (0 grabs).
- **ctf_deadcities stacked stands.** The two stands sit 1,400 units above one
  another. A direct approach judged by flat distance kept bots standing above or
  below the flag, so a direct walk now needs the same level (96 units).
- **Midfield duels.** On ctf_dmx, stopping to duel every enemy in view left no
  grab in 300 s. Attackers, the carrier and a nearby returner now keep their
  route while aiming and firing (9 grabs and 3 captures in the next soak).

`network.bot_ctf` (ctf_cabana, 8 bots, skill 4, 240 s) passes on Windows/MSVC
with all ten bot CTests. The final CTF soak (`soak ... 300 8 5 ctf`) passed:

| Map | Grabs | Returns | Drops | Capture points | Frags | Stuck |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `ctf_cabana` | 12 | 11 | 8 | 20 | 59 | 1 |
| `ctf_deadcities` | 0 | 0 | 0 | 0 | 1 | 0 |
| `ctf_dmx` | 4 | 3 | 3 | 0 | 136 | 0 |
| `ctf_jam` | 12 | 10 | 7 | 15 | 63 | 0 |

Capture points are 5 per capture. Results vary between runs: the earlier soak
gave ctf_dmx 9 grabs and 15 points.

ctf_deadcities is not playable for bots. Its halves are joined by three
trigger-operated Doors (button lifts) and ladders. Bots support only touch-started
lifts (the bb_midgard gap above), so no attacker reaches the enemy stand and the
teams barely meet. The Bloodbath soak was not rerun: every CTF path is behind
`GAMETYPE_CTF`, and the steering changes act only while a CTF objective is set.

### ctf_deadcities survey and ladder feet (2026-12-04)

`survey <data> <filter>` now takes a map filter; a filter starting `ctf` surveys
the CTF maps in CTF mode and adds each team's spawns, the stands' nodes, the
routes between the stands, and the graph nodes at every ladder, fixed floor and
lift stop. Map triggers also list their slot delays and reset.

ctf_deadcities is one base built twice, 1,408 units apart: team 1's stand is in
the lower copy, team 2's in the upper one. The only way between them is:

1. From the lower base into its pit (y -1632).
2. Up ladder 7 or 8 to the level of the `platform` Door (-1248).
3. Up the platform, 1,008 units, into the upper copy's pit (-240).

The platform has no trigger of its own: three touch-and-use map Triggers
(`plattrig` beside its bottom, `plattrig2/3` on the top level, reset 7 s) send
it `Trigger`; it opens after a 2-second delay and waits one second at the top.

- **Ladder feet (fixed).** Its ladder volumes start 27 units above the floor, so
  no node had its feet within a step of the volume's bottom: each volume picked
  one node as both foot and top and the map got no ladder link. A foot node's
  feet may now be a step or half a body (the larger) under the volume, so a body
  standing there still overlaps it. ctf_deadcities gets 10 ladder links and the
  platform's bottom level now joins stand 1 both ways; bb_bridge gains two
  links (`bobladder2`, `ladder99`) and `climbdamnu` now starts from the floor
  (-110) instead of a ledge (14).
- **The platform cannot move (not fixed).** Three decorative chain brushes
  (`chain1-3`, solid, no GOTHRUWORLD) pass through it from -1280 to -96. Under
  the door contract's rule (a GOTHRUWORLD mover passes only world models that
  also carry the flag), the first move starts inside a chain and is refused,
  every update, for humans too. Map-trigger lift links (ride up touching
  `plattrig` from the platform rim, call it with `plattrig2/3` and ride down)
  were built and gave routes between the stands (358/357 nodes), but were
  dropped with the lift: changing the mover rule for one CTF map would change
  solo doors. ctf_deadcities stays unplayable for bots.

All-maps Bloodbath soak with the ladder rule: passed, 18 maps, stalls 0-4 per
map. bb_bridge (4 stalls, bots against walls while chasing) and bb_cabana (2)
rerun alone gave 0 stalls each (98 and 130 frags); bb_deathcanyon's 3 stalls
were on its off-graph spot, as before ladders.

| Ladder map | Links before | Links after | Climbs before | Climbs after |
| --- | ---: | ---: | ---: | ---: |
| `bb_bloodarena` | 12 | 12 | 47 | 35 |
| `bb_bridge` | 8 | 10 | 6 | 16 |
| `bb_cabana` | 2 | 2 | 3 | 5 |
| `bb_condemned` | 4 | 4 | 2 | 3 |
| `bb_dustbowl` | 2 | 2 | 1 | 1 |
| `bb_rooftop` | 3 | 4 | 0 | 0 |

### Alternate fire (lot B7, 2026-12-04)

Bots now fire the original alternates of the shotgun, M16, Tesla cannon,
Howitzer, napalm cannon, flare gun, Life Leech and knife (and the Nightmares
Combat shotgun). The choice and aim rules are in the
[bot contracts](../../contracts/bot_contracts.md#b7-alternate-fire).

- **Reserves were tuned to hold at least one shot.** A Life Leech reserve of 1.5
  shots needed 150 focus, but magic 1 holds 100, so the push never fired. A
  Howitzer reserve of 2 needed 10 shells, but strength 1 holds 5. Both reserves
  are now 1.
- **Combat shotgun is not tested.** It is weapon 52, a Nightmares add-on, so
  retail data cannot give it.

`network_server_bot_tests alternate` on bb_crypt (4 bots, skill 5, 40 s per
weapon, single weapon with infinite ammunition):

| Weapon | Server alternate fires | Bot firing ticks |
| --- | ---: | ---: |
| Shotgun | 23 | 3127 |
| M16 | 10 | 2647 |
| Tesla cannon | 33 | 1773 |
| Howitzer | 15 | 1833 |
| Napalm cannon | 14 | 1785 |
| Flare gun | 25 | 3637 |
| Life leech | 11 | 3616 |
| Knife | 34 | 2525 |

9,367 of 20,943 firing ticks used the alternate. A tick holding the button
counts once, so fires are far fewer than ticks: the original reload and charge
timers set the real rate. There were no bot, movement or control failures.

The first `network.bot_ctf` run with alternates stopped the server on a bot M16
grenade resting 8e-5 inside a ctf_cabana crease. This was a server bug that hits
humans too. With more grenades in play, the full run then found a bounced grenade
inside a dead player (bb_crypt Team) and a lift stopped flush on one. Model
projectile flight now takes the 0.01 contact overlap tolerance, and a bounced
grenade separates from or is held against any obstacle object (see the
[grenade contact report](downtown_grenade_contact.md#crease-contact-in-the-world-2026-12-04)).

All-maps Bloodbath soak with alternates and the grenade fix: passed, 18 maps, 6
bots, 300 s each, 0-3 stalls per map (bb_brownstar's lift and bb_deathcanyon's
off-graph spot, as before), 2,202 frags in all. The full headless suite passes;
`network.ctf_capture_processes` failed once only when run in parallel with
everything else and passes alone.

### Character loadouts (2026-12-08)

Testing the v0.7.0-bots.3 release showed every network player and bot with the
same weapons, the M16 on key 0, and no Tesla, Minigun, Death Ray, Voodoo, Orb or
Life Leech. The original client sends the attributes and slot weapons of its
`Players/*.b2c` character file; the port always sent the reference client's
absent-file fallback (weapons 1–9, 5/3/3/1). Pickups give only ammunition in
network games, so the fallback was all anyone could carry.

Clients and bots now read the retail file of their character (`net/character_files`):

| Character | Attributes | Keys 2–0 |
| --- | --- | --- |
| Caleb | 5/3/3/1 | Beretta, Flare, Shotgun, M16, Napalm, Bug Spray, Tesla, Howitzer, Singularity |
| Ophelia | 2/5/1/4 | Beretta, Sniper, Mac-10, Napalm, Bug Spray, Flare, Death Ray, Voodoo, Orb |
| Ishmael | 1/3/3/5 | Orb, Shotgun, M16, Howitzer, Sniper, Tesla, Death Ray, Voodoo, Life Leech |
| Gabriella | 5/1/5/1 | M16, Shotgun, Napalm, Howitzer, Tesla, Minigun, Singularity, Mac-10, Death Ray |

An unusable file keeps the fallback with a warning. Tests:
`network.character_files_decode`/`_lookup` (headless), `network.character_files_private`
(the four retail files) and `network.bot_loadouts` (four bots join bb_crypt with
their files' attributes and every slot's weapon).

### Long-match cost (2026-12-08)

A host plays the server and its own client on one thread. Measured with eight
bots on bb_bloodkeep, the server took about 6.5 ms of every 60 Hz tick (physics
3.5 ms, players 1.7 ms, bots 1.6 ms), so the host was near one full core. A
slow frame then has to run several server ticks, so the game stays choppy until
the load drops; a compile alongside the match dropped it to 13 fps.

Most physics time was resting pickups and gibs re-sweeping the same floor every
substep. The new `SweepMemo` (collision traversal contracts) returns those
identical primary-world sweeps from a cache: physics fell from 3.5 to 2.2 ms and
the server step from 5.5 to 4.3 ms per tick, with unchanged results.

A clean 10-minute host match then held 60 fps with the server at about 5.3 ms
per frame and no growth. Scene cost rises from 3.5 to about 4.3 ms while the
bounded original pools fill (ballistic marks reuse the oldest of 300; blood
splats then stopped at 256 after about 30 seconds of combat; since 2026-12-09
they follow the original list eviction, at most 80 live plus 50 shrinking) and
then stays flat. The host
logs `Network performance` every 30 s (fps, worst frame, server/client/scene
milliseconds per frame).
