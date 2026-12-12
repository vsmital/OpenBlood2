# Multiplayer bots

Requested by the user on 2026-12-01 as an extension of the
[M9 multiplayer contract](multiplayer_contracts.md). The original Blood 2 ships no
bots and retail multiplayer maps carry no bot navigation data, so everything here
is new engine/game code, not a source port. Progress is recorded in the
[bot report](../implementation/reports/m9_bots.md).

## Decisions

- **A bot is an in-process headless client.** It is admitted through
  `ServerSession::join` and drives its player only through the values an admitted
  peer sends: `MovementReport`, `PlayerCommand` and `WeaponFrame`. It consumes the
  values a peer receives: movement setup, ACK and impulses, private loadout,
  rotation and level-change events, command and weapon-frame ACKs. No ENet,
  encoding or ObjectDLL callback is involved, and bots never read or write server
  objects.
- **Navigation is generated** from the loaded world (lot B2); no per-map content
  is required. Optional override files may follow.
- **Bloodbath first.** Team and CTF behaviour are later lots on the same brain
  (CTF flag goals: lot B6; Team regrouping: 2026-12-09).

## Lots

| Lot | Scope | State |
| --- | --- | --- |
| B1 | Headless bot client, bot lifetime in `ServerSession`, `--bots` | Implemented; tests pass on Windows/MSVC |
| B2 | Generated navigation graph, real-movement edge proofs, route following, roaming | Implemented; tests pass on Windows/MSVC |
| B3 | Bloodbath brain: sight, aim/fire, weapon choice, fight/chase/item goals, `--bot-skill` | Implemented; tests pass on Windows/MSVC |
| B4 | Host page bot rows, in-session add/remove, kept bot count, human-only LAN player count | Implemented; server and setup tests pass on Windows/MSVC (graphical client unbuilt there) |
| B5 | Hearing: enemy noises from the client audio stream turn and send the bot | Implemented; tests pass on Windows/MSVC |
| B6 | CTF goals: take, carry and capture the enemy flag, return the own flag, guard stands | Implemented; tests pass on Windows/MSVC |
| B7 | Alternate fire for eight original weapons | Implemented; tests pass on Windows/MSVC |
| — | Team regrouping, item use (medkits, remote and proximity bombs) | Implemented 2026-12-09; tests pass on Windows/MSVC |

## B1 headless bot client

`ServerSession` owns the bots (`src/server/bots.{h,cpp}`) because the bot needs the
session's private seam, not because it may touch game state. Each `Bot` owns a
`NetworkMovement`: the same CMoveMgr prediction a remote client runs, over one
collision replica shared by all bots.

- **Collision replica.** `capture_client_objects` (the remote-client snapshot
  capture), then `ClientWorld`, then `NetworkCollisionReceiver`, the exact
  reception path of a remote client without encoding. It refreshes on world
  change and every third tick, the 20 Hz snapshot cadence humans receive.
- **Per tick, before `update_match` and the simulation step** (peer input arrives
  through the network pump before a tick), in ServerNetwork's order:
  1. Skip while the original first update is pending.
  2. Read the movement setup and impulses, publish the loadout, then drain private
     events and command ACKs.
  3. Feed the ACK, setup and impulses to the prediction, like a NetworkClient pump.
  4. Run one `NetworkMovement::update` at `NetworkInput::step`.
  5. Queue a weapon frame (current-force loadout, inside the ACK window), then the
     movement report, then ordered commands.
- **Respawn.** A bot whose private loadout reports death requests USE after one
  second, then once per second. Slow death keeps the loadout alive, so the bot
  waits for the original confirmation like an idle human. Slow-death rescue is
  not attempted.
- **Intent.** `BotIntent` (movement input, optional aim, primary/alternate fire)
  is the brain's output; B1 keeps it idle. `set_bot_intent` refuses non-finite
  values and unknown players. `queue_bot_command` is bounded by the client
  command limit.
- **Failures.** A refused report, frame or command, a failed prediction beyond the
  client hold limit, or a server-side player failure removes that bot with a
  warning (`bot_failures`). The match continues, as for a failing peer.
- **Lifetime.**
  - `rules.bots` bots join at start.
  - Rotation clears all players, then the same bot profiles rejoin the new world
    at once with fresh identities.
  - `remove_bot` removes the newest bot.
  - At Ready, a human who finds the server full replaces bots until a slot is
    free (after the profile check).
  - Since B4, evicted bots return when a slot frees up (see B4 below).
- **Profiles.**
  - By default bots play the original Chosen in character order: `Caleb (bot)`,
    `Ophelia (bot)`, and so on, then `Caleb (bot 2)` for the second round.
  - A `characters=` line in the user `bots_customization.cfg` (2026-12-10) replaces that
    order: 1–16 comma-separated names (`caleb`, `ophelia`, `ishmael`, `gabriella`
    or `gabby`, `malecultist`, `femalecultist`, `souldrudge`, `prophet`; case,
    spaces, `-` and `_` ignored), repeated as needed; bot *i* plays entry *i* mod
    the count. A bot is numbered among earlier bots of the same character
    (`Ishmael (bot 2)`). The line follows the file's all-or-nothing rule (an
    unknown name, an empty entry, a second line or a 17th entry discards the
    file). Add-on characters are dropped outside a Nightmares game
    (`character_available`) with a session warning; if none remain, the four
    Chosen are used. Add-on character files are read only in Nightmares games.
  - Each bot carries its character's retail character file (`Players/Caleb.b2c`,
    `Ophelia.b2c`, `Ishmael.b2c`, `Gabby.b2c`): its attributes and the weapon of
    every slot, read once when the session starts, exactly as a human client sends
    them. A missing or unusable file is a session warning, and that character's
    bots keep the original absent-file fallback (weapons 1–9, 5/3/3/1). Bots use
    the automatic team and the default skin.
  - The wire roster carries no bot flag; the name identifies the bot. A roster
    bit would need a protocol revision.
- **Options.**
  - `--bots N` (0–15) is a `MultiplayerRules` match option, shared by the
    dedicated server and the app's `--host`.
  - The dedicated server requires `--bots` below `--max-players`, so one slot
    always stays for a human.
  - The host listens for 16 players, so its own client always fits.
- **Libraries.** `network_collision.cpp` and `network_movement.cpp` form
  `blood2_client_control` (device-free). Both `blood2_client_network` and
  `blood2_server_runtime` link it.

Preserve:
- the single CMoveMgr integration (the bot's is its client one; the server only
  replays);
- no bot-only rules or authority;
- no bots in solo or non-network game types;
- unstarted bot audio/effect streams;
- source RNG sequences (B1 draws none);
- isolation of a failing bot.

## B2 navigation

`NavigationGraph` (`src/engine/navigation.{h,cpp}`, engine code with no ObjectDLL
dependency) is a waypoint graph generated from the loaded world. No per-map data
file is read; generated graphs are cached in the user directory (below).

- **Agent.** The graph is built for one body, taken from the first ready standing
  bot:
  - half extents: the largest of the setup, the predicted body and its replicated
    collider, plus 0.5;
  - step: the stair rule's half body height, as in `ClientCollisionWorld::predict`;
  - jump rise: `jump_speed² / 2g`;
  - drop limit: 320;
  - flight values: CMoveMgr gravity, jump impulse and running speed
    (`move_speed * 1.5`).
- **Geometry.**
  - Nodes sample the primary world's walkable triangles (`normal.y >= .5`) on
    a grid one body wide (at least 32 units).
  - Since generator 2 (2026-12-03) they also sample the walkable triangles of the
    fixed world models the sweep collides with (catwalks, grates, crates,
    pillars), offset into world space as `sweep_shape` does. `Door`s that move
    (move distance above zero), sky objects (cloud layers) and models narrower
    than a body in x or z (fence and sign edges, where a box body could balance
    but no route belongs) are left out; a static `Door` is a floor (bb_area15's
    upper level). Before that, no world model was a floor for planning.
  - Each node is a standing body dropped from one step above the sample, so a
    stair tread narrower than the body keeps the node it rests on.
  - The original CMoveMgr "steep" ground (`normal.x + normal.z > normal.y`, a
    directional quirk that refuses jumps and pushes the body down) holds no node.
  - Every body sweep also tests the static solid world models: solid, not a
    container, volume, attachment or dynamic body, in their pose at generation.
    Fences and grates block; doors count as they stand then.
  - Since 2026-12-03 solid, non-pushable `CDestructableModel` props (crates,
    barrels, gravestones; 105 on 6 Bloodbath maps) are obstacles too, in their
    settled pose at generation, although the replica marks them dynamic (model
    bodies): in a network game they only settle or are destroyed, and a destroyed
    one leaves a needless detour rather than a wall walked into. A prop's box top
    is a floor when a body fits on it both ways. Obstacles are sorted by slot, as
    the scene requires.
- **Edges.** Each edge goes to a neighbouring cell. The second ring of cells is
  used only for jumps and drops, because a ledge face leaves a band about one body
  wide with no node. An edge is accepted by body sweeps:
  - **Walk:** a supported straight segment (level ground, ramps), or a lift of one
    step, a crossing and a landing (stairs).
  - **Jump:** a rise above the step that a lift of the jump height clears.
  - **Drop:** a fall deeper than the step and at most the drop limit.
  - Jumps and drops must also survive a 60 Hz flight with CMoveMgr's impulse,
    gravity and air control (drag 15, steering toward the target).
- **Bounds and determinism.** Generation is deterministic for the same geometry and
  agent, and bounded by node, edge and probe limits. Exceeding a limit keeps no
  partial graph. Weakly connected components are recorded per node. The limits
  (2026-12-09) are 1,048,576 nodes, eight edges per node and 32M probes: the 2014
  community megapack needs up to 744,000 nodes, 5.9M edges and 12.7M probes
  (`bbhelltechnotronic`), and 13 of its maps exceeded the former 65,536 nodes or 4M
  probes. Such a map takes 10–77 s to generate the first time (worker thread, bots
  wait without a route), then loads from the cache. The limits are part of the
  cache key, so older caches regenerate once; retail graphs are unchanged.
- **Route start (2026-12-03).** A route starts at the closest node (two cells
  around, the `nearest` height window, `NavigationGraph::near`) that a body sweep
  from where the bot stands reaches, lifted by a step so stairs are not walls; at
  most eight are tried, and none reachable keeps `nearest`. The plain nearest node
  can stand behind a thin wall when the near side has none in the window
  (bb_bridge's poster panel): a bot then pushed into the wall without leaving its
  start node, so no edge was ever blocked (one bot for 200 s).
- **Runtime proofs.** Before a bot relies on a route, each jump or drop edge on it
  is flown once with the real client movement: a scratch `ClientCollisionWorld`
  holding the primary world, the static obstacles and a copy of the bot's collider,
  and a `NetworkMovement` fed the bot's own setup at the start node. A failed edge
  is blocked for the rest of that graph and the route is replanned. Results are
  cached per edge. Walk edges are trusted: the generator replicates the stair rule.
- **Lifts (2026-12-03).** When a graph arrives, `add_bot_lifts` adds one runtime
  `NavigationLink::Lift` edge per rideable lift (`NavigationGraph::add_links`:
  edges regrouped by node, weak components recomputed, never cached), before the
  strongly connected regions are computed.
  - A lift is a vertical, self-triggered, touch-activated, unlocked `Door` with
    its spawned trigger (map knowledge, like item spots). Its stops are the door's
    closed and open positions; its footprint and walkable top come from the shell
    offset into world space (`position - origin`).
  - Its trigger box (the Trigger's position plus or minus its dimensions, where the
    door was authored) must touch a body standing on the lowered lift. A lift
    resting at the top must also be callable: its trigger must reach the bottom
    stop's height beside the footprint.
  - The edge joins the node beside the footprint at the bottom stop's height to
    the node beside it at the top (within three cells: nodes stop about a body
    short of a ledge). It is added only when the top can route back to the
    bottom, so no bot is stranded. Its cost is the call, wait and ride time at
    running speed (at least the horizontal distance).
  - Riding (`steer_bot_lift`) uses inputs and the lift's replicated pose: board
    it while its top is within half a step above the bottom stop, stand while it
    rises, walk to the top node once it stands at the top stop. A trigger spanning
    the shaft (bb_area15) starts the lift 0.01 s after a body comes near, so a bot
    steps onto it as it begins to rise, as a walking player does. Riding means
    being over the footprint at the lift's top height: a body carried by a moving
    lift is not reported standing. A lift resting at the top is called by walking into
    its side; one resting at the bottom that is away has another rider, so the bot
    waits at the bottom node (walking in would drop it into the open shaft, under
    the returning lift: bb_bloodarena's first run had nine stalls that way). The edge is skipped by the
    flight proofs and by the 1.5 s progress rule; after twice the lift's cycle plus
    six seconds it is blocked and the route replanned.
  - Counters: `bot_lift_links`, `bot_lift_rides` (reached the top),
    `bot_lift_failures`; `bot_lifts()` lists the lifts. `network.bot_lift`
    (private data) sends one bot beside a bb_area15 lift and then to its top,
    which only the lift reaches, and requires one ride and no give-up;
    `network.bot_navigation` checks `add_links`. Not handled: use-triggered lifts (bb_midgard's
    `powerlift`, `maindoor`), riding down, doors on routes.
- **Doors (2026-12-03).** `bot_usable_doors` lists the doors a body opens where it
  stands: unlocked `Door`s that slide sideways or `RotatingDoor`s turning about the
  vertical axis only (a pitch or roll rotation is a hatch, such as bb_bridge's
  `lid01`, and stays an obstacle), triggered by use or touch through their own
  SelfTrigger or through a map `Trigger` sending them `TRIGGER` whose box lies on
  the door (within 8 units; bb_jgrave, bb_brownstar, bb_chosenarena's arena
  doors). A sliding door must open at least 32 units (bb_midgard's 4-unit wall
  buttons are not doors). Usable doors are left out
  of the generation obstacles, so routes pass their doorways; the graph's cache
  key follows the changed obstacle set. Movers behind a remote switch (bb_midgard's
  `powerlift` and `maindoor`, sent by triggers on `switch1..4`) are not handled.
  - Following a route, a bot whose progress has stalled for a third of a second
    casts the eye ray toward the next node; meeting a usable door within 80 units
    (the original USE reach is 82), it sends USE aimed along that ray, which the
    original branch relays through the door's trigger. At most four uses per
    route, 0.75 s apart, each restarting the progress clock; a door that stays
    shut is then blocked like any edge.
  - Counters: `bot_doors`, `bot_door_uses`. `network.bot_door` (private data)
    waits for bb_bridge's `door02` to close, then sends one bot through it and
    requires a use. A body standing in a door's swing keeps it from closing, as
    a player does.
- **Ladders (2026-12-04).** `add_bot_ladders` adds runtime `NavigationLink::Ladder`
  edges (never generated or cached, so no generator version change) for each
  visible `CC_LADDER` volume of the bot replica, posed in world space:
  - The foot node is the lowest node whose body centre lies within two cells of
    the volume's footprint and whose feet are no lower than a step or half a body
    (the larger) under it, so a body standing there still overlaps a volume that
    starts above the floor (ctf_deadcities: 27 units); the
    top node is the highest such node with its feet no higher than a step above
    it (within two units of height the nearer node wins). A ladder whose rise is
    at most two steps, whose top the graph already reaches from the foot, or whose
    foot/top pair another volume already joined (bb_bloodarena splits some
    ladders in two) adds nothing. Otherwise it adds an up link, and a down link
    unless a generated edge already drops from the top to the foot. The cost is
    the rise at the running ladder speed (400, CMoveMgr `m_fLadderVel`) plus one
    second, at the running land speed, plus the horizontal distance.
  - The entry is the middle of the open floor over the volume: the footprint
    samples (4 units apart, close enough for the body box to overlap the volume)
    where a body standing at the volume's top can sink 10 units; their centroid
    when it is open too, else the open sample nearest the top node. bb_dustbowl's
    shaft is barely wider than the body.
  - Climbing (`steer_bot_ladder`), by inputs only, follows CMoveMgr: no gravity in
    the volume, jump climbs, crouch descends while off the ground. Up: walk into
    the volume toward its middle and hold jump while the body box overlaps it,
    then walk to the top node once within half a step of its height. Down: walk
    to the entry (the last 24 units at walking speed), and once held in the volume
    hold crouch with no sideways input (moving sideways in a shaft meets its rim
    and the stair rule lifts the body back onto the floor); the crouch test allows
    one unit of slack, because a body whose feet hover a fraction above the
    volume's top is still held there. Within a step of the foot node's height,
    walk to it. The end of a ladder edge is reached only standing.
  - A walk or drop edge that passes through a ladder volume leaves a body held
    there without gravity (bb_condemned): off the ground and inside a volume, a bot
    on any other edge holds crouch, with no sideways input, toward a node more
    than a step below it, or jump toward one more than a step above. A route
    planned by a bot held in a volume starts at that ladder's foot node (no node
    lies within a body height of a body halfway up).
  - The flight proofs and the 1.5 s progress rule skip ladder edges; after the rise
    at 200 units a second (half the running ladder speed) plus three seconds the
    edge is blocked for every bot and the route
    replanned.
  - Counters: `bot_ladder_links`, `bot_ladder_climbs` (ladder edges completed, up
    or down), `bot_ladder_failures`; `bot_ladders()` lists them. `network.bot_ladder`
    (bb_cabana) and `network.bot_ladder_shaft` (bb_dustbowl), private data, send
    one bot to the foot of the first ladder whose shortest route up is its ladder
    link, then to the top and back down, and require a climb and no give-up.
- **Generation thread.** The graph is generated on a worker thread over copies of
  the primary geometry and the obstacle scene, so a map start never stalls the
  60 Hz tick. Bots stand until the graph arrives. A result for a replaced world is
  discarded. A failed build is reported once.
- **Cache.** A built graph is stored in the user directory under
  `cache/navigation/<key>.b2nav` and reused by later sessions on the same inputs:
  - The key is a SHA-256 over everything generation reads: the generator version
    (`navigation_generator_version`), the agent, the limits, every primary
    triangle (points, polygon, texture flags) in index order, each static
    obstacle's pose, dimensions, flags, kind and posed geometry, and the floor
    triangles (which obstacles are floors depends on server facts). Object ids are
    left out. Any change in geometry, body or obstacle pose (a door left open)
    gives a new key, so a reused graph is the one generation would produce.
  - The image is little-endian, carries its key and format, and is read on the
    worker thread with a size bound (`NavigationGraph::image_limit`). It is
    refused unless the key and format match, the counts fit the limits and the
    exact size, edge ranges are contiguous in node order, edge targets,
    kinds and components are in range, positions and costs are finite, and each
    node's cell matches its position. A refused graph is empty.
  - A refused or unreadable file is reported once ("Bot navigation cache:
    refused …"), counted, regenerated and replaced. A failed write is reported and
    counted; the generated graph is still used. Writes are atomic.
  - Runtime state stays out of the cache: blocked edges and edge probes start
    empty for every graph, loaded or generated.
  - `set_bot_navigation_cache(false)` turns it off. Counters cover loads, writes
    and failures, also on the dedicated server's stop line. Tests use their own
    `BLOOD2_USER_DIR`.
- **Following.**
  - Steering is ordinary input: forward, run and the yaw toward the next node. An
    explicit `BotIntent::aim` keeps the view instead.
  - A node counts as reached within one body width horizontally and one step
    vertically. A body that fell below a ledge node has not reached it.
  - A jump edge presses jump while the bot stands at its start node's height.
  - Stuck means no 4-unit gain in 1.5 s. The steered edge is then blocked and the
    bot replans from where it stands. The third failure drops the goal.
- **Roaming.** A bot without a route (and without an enemy or item) roams after a
  half-second pause. Regions are the graph's strongly connected regions (nodes a
  bot can reach and come back from; drops are one-way), computed once per graph
  by an iterative Tarjan pass and never cached. A region of at least an eighth of
  the largest (or 64 nodes) is large.
  - In a large region: a random node of that region.
  - In a small region (a pit or island): a random node of a large region if a
    route reaches one, else a random node among those reachable from here (a
    bounded search of at most 4,096 nodes over unblocked edges).
  - With no node in reach, or at a dead end: the bot walks directly toward one of
    the three nearest nodes of another region no higher than a jump, jumping when
    the target is higher than a step or progress stops. It gives up after five
    seconds without a 4-unit gain and ends on reaching the target's region.
  - A walk route starts at its second node when the body is within one grid cell
    and one step of the first (the nearest node can stand behind a rail).
  - The draws come from a per-bot `std::minstd_rand` seeded by the bot index,
    never from a game, client or FX sequence.
- **API.** `set_bot_destination`, `set_bot_roaming`, `bot_position`, `bot_body`,
  `bot_routing`, `bot_route` and `bot_navigation`. Counters cover builds,
  failures, routes, arrivals, replans, route failures, jumps, blocked edges,
  probes, rejections and obstacles. The dedicated server's stop line reports nodes,
  routes, arrivals and route failures.

Preserve:
- steering by inputs only (no teleport, no velocity writes, no server objects);
- one CMoveMgr integration per bot (the edge probes run a separate scratch
  prediction whose reports go nowhere);
- the steep rule and the step from the original movement;
- deterministic generation, and a cache key covering every generation input;
- `navigation_generator_version` raised with any change to generation output;
- refused cache files regenerated, never partly used;
- bounded failures that keep no partial graph;
- the worker thread touching copies only;
- bot draws kept off game RNG sequences.

## B3 Bloodbath brain

The brain (`src/server/bot_think.cpp`, tables in `src/server/bot_brain.{h,cpp}`)
decides what an autonomous bot does each tick. It reads only what a client
receives, plus its own line-of-sight rays, and writes only client inputs and
commands. None of its values come from the original game, which ships no bots;
they are tuning kept in `bot_brain.cpp`.

- **What it reads.**
  - The private `PlayerRoster` (player to object, team) and `PlayerStats` (health,
    armor, the weapon type in each slot).
  - The private `WeaponLoadout`: the held hands' ammunition and whether the bot
    is alive.
  - The bot replica of the 20 Hz snapshot: player and pickup models, positions,
    `FLAG_VISIBLE`.
  - Item locations come from the snapshot (map knowledge, as a player learns a
    level). Enemies must be seen or heard.
  - The audio stream a network client plays (sound starts with their emitter
    and position).
- **Sight.**
  - Checked at 10 Hz.
  - An enemy is a roster player other than the bot whose object is visible.
    Team modes skip teammates. Dead players are invisible; a slow-dying player
    stays a target.
  - It must lie inside a 160° view (the enemy already fought is tracked all
    round), within the skill's vision range, and be reachable by a
    `ClientCollisionWorld::intersect` ray from the eye to its body center or head.
  - The nearest wins, with a bonus for the current target. The target's velocity
    is measured between sightings.
- **Hearing (B5).**
  - A bot starts the same audio stream a network peer starts at its baseline
    (`begin_audio` on join and rejoin) and drains `take_audio_events` every
    tick. Each `SoundStart` carries its emitter object and position.
  - A sound counts only when its emitter is an enemy roster player (teammates
    skipped in team modes), it is not local, and its loudness at the bot's eye
    reaches the skill's `hearing` threshold (0.35 easy to 0.08 expert).
    Loudness mirrors the client mixer: volume times full gain inside the inner
    radius, silence past the outer one, linear between. Walls do not muffle
    client audio either, so a bot hears what a human in its place would hear.
  - The loudest such noise of the tick is remembered (`heard`, `heard_at`). With
    no enemy in view and at least 35 % health, it becomes the target: the bot
    turns toward the noise for half a second and chases its position, and sight
    takes over from there. A new enemy's noise replaces a target unseen for two
    seconds; the same enemy's noise refreshes the chase (replanned past 256
    units). Hearing alone never fires.
  - Counters: `bot_sounds_heard` (ticks with a perceived noise) and
    `bot_hearings` (targets taken from noise).
- **Aim and fire.**
  - Aim tracks the chest, leading projectile weapons by the measured velocity
    (projectile speed from the original weapon definitions).
  - Aim noise is resampled about three times a second and grows with target
    speed. The view turns at the skill's turn rate.
  - Primary fire waits the skill's reaction time after acquisition. It needs the
    target in view, in range, loaded hands (or melee) and the view within the
    target's angular size plus the skill's cone of the *intended* aim (the target
    plus the current aim noise). Alternate fire: lot B7.
  - **Aim noise makes misses (2026-12-12).** Until then the cone was measured to
    the true target, so a bot whose noise exceeded the cone held fire until a
    small error was drawn: aim noise only delayed shots, and every level hit
    about as often per round. Measured by `network.bot_accuracy` (4 bots,
    bb_crypt, Beretta only, 60 s per level), damage per round fired went from
    3.4 / 2.8 / 3.6 / 3.5 / 3.1 at levels 1–5 to 1.6 / 2.0 / 3.0 / 3.8 / 3.1.
    Lower levels now fire more often (easy: 187 → 478 rounds a minute in that
    test) and miss more; total damage per minute moved from 633 / 801 / 1479 /
    1521 / 1187 to 777 / 882 / 1218 / 1219 / 1200. The same fix was found in
    another bot project's development.
  - **Teammates in the way (team modes, 2026-12-03).** A ready shot is held
    (`bot_friendly_holds`, counted per tick) when a visible teammate's box,
    widened by 16 units plus 0.06 per unit of distance for spread, crosses the
    segment from the eye to the aim point (`bot_shot_blocked`), or, for a splash
    weapon while team damage is on, stands within the weapon's original damage
    radius of the aim point. Teammates come from the roster and their positions
    from the bot replica; the host's friendly-fire setting is a match rule every
    joining player is shown. Strafing usually clears the line within a moment.
    Over 6-bot bb_crypt Team matches (90 s, skill 4) teammate damage fell from 819
    in 5 runs (10 team kills) to 251 in 7 runs (3), with similar enemy damage per run.
- **Weapons.**
  - Every quarter second the best slot by preference and distance band is
    selected with `CommandKind::WeaponSlot` (at most one switch per 1.5 s,
    15 % hysteresis).
  - Splash weapons are discouraged inside their near band.
  - A client sees only the held hands' ammunition, so a held slot without
    ammunition is skipped for a minute, until an item is collected or until
    respawn.
- **Goals,** decided four times a second:
  1. **Fight:** an enemy in view. Out of the weapon's band, the bot approaches
     along the graph while aiming. Inside it, it keeps the range, closes in with
     melee and backs off inside a splash band; by its agility it strafes, runs
     and jumps (see Skill).
  2. **Chase:** an enemy seen within six seconds. The bot routes to the last
     seen place and forgets the enemy there. A chase no route reaches (another
     region, or off the graph) drops the target at once, so the bot roams or
     escapes, and noises are ignored for three seconds.
  3. **Item:** the best pickup in the snapshot, valued by need (health, mega
     health, armor, powerups, weapons not known loaded, ammunition) and divided
     by distance. Pickups in another graph component are not considered; each
     pickup no route reaches is skipped for 10 s (any number at once). A failed
     item plan keeps the route the bot is following. When the route ends short of
     the pickup (a raised stand, a niche), the bot walks the rest directly for two
     seconds, jumping if it is higher than a step; a pickup still there is then
     skipped for 30 s. A pickup counts as collected only when it disappears.
     A pickup is looked up on the graph at standing body height above its origin
     (nodes are body centres; the origin is near the floor), then at the origin.
     Before 2026-12-02 most pickups found no node, which left four large maps
     with no item goals at all.
  4. **Roam:** half the time toward a random pickup (where players meet),
     otherwise the B2 random node.
  - Route following moves relative to the aimed view when the bot is fighting.
- **Skill.** `--bot-skill 1..5` (default 3) is a `MultiplayerRules` option
  accepted by the dedicated server, the app CLI and the host page. One level applies
  to every bot of a server.

  | Level | Reaction | Aim error | Turn rate | Fire cone | Vision | Awareness | Hearing | Agility |
  | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
  | 1 easy | 1.8 s | 0.3 rad | 2 rad/s | 0.015 rad | 1,200 | 0.15 | 0.55 | 0.1 |
  | 2 fair | 1.15 s | 0.17 | 3.2 | 0.025 | 1,800 | 0.3 | 0.4 | 0.3 |
  | 3 normal | 0.5 s | 0.065 | 6 | 0.035 | 3,000 | 0.65 | 0.22 | 0.65 |
  | 4 hard | 0.3 s | 0.032 | 9 | 0.05 | 4,000 | 0.85 | 0.14 | 0.85 |
  | 5 expert | 0.2 s | 0.018 | 12 | 0.06 | 5,000 | 1 | 0.08 | 1 |

  Easy, fair and normal were softened on 2026-12-02 after manual play; easy and
  fair were relaxed again on 2026-12-08.
- **Agility** (2026-12-09, after manual play: easy and fair strafed and ran like
  experienced players and were hard to hit). In the weapon's band a fighting bot
  decides, for each interval of `(36..95 ticks) × (2 − agility)`, whether it
  strafes (probability agility; otherwise it only keeps its range, standing
  still when in band) and whether it runs (0.2 + 0.8 × agility; otherwise it
  walks). It jumps with 0.006 × agility per tick. Before, every level strafed and
  ran all the time. Measured over 90 s, 4 bots on bb_crypt (`bot_fight_ticks`,
  `bot_fight_moves`, `bot_fight_strafes`, `bot_fight_runs`): strafing 9 / 29 /
  61 / 86 / 100 % of fight time and running 20 / 53 / 65 / 89 / 100 % of fight
  moves at levels 1-5.
- **Customization file.** A server session reads the optional
  `bots_customization.cfg` in the user directory at start
  (`config/bots_customization.example.cfg` lists every key and the built-in
  values). It was named `bot_skills.cfg` until 2026-12-10; that name is still read,
  with a warning to rename it, when the new file is absent. Lines are `level.field=value`; missing keys keep the
  built-in value; fields are bounded (reaction 0.05–5 s, aim error 0–0.6 rad,
  turn rate 0.5–30 rad/s, fire cone 0–0.5 rad, vision 200–10,000, awareness,
  hearing and agility 0–1). Any invalid line, duplicate or a file over 16 KiB keeps the whole
  built-in table and adds the warning "Bot customization unchanged: …". `bot_skills()`
  and `bot_skills_file` expose the table in use.
- **Draws.** All draws (strafe, aim noise, jumps, roaming) come from the per-bot
  `std::minstd_rand`.
- **API and counters.**
  - `bot_mind(player)` exposes the memory for diagnostics.
  - Counters: sightings, shots, weapon switches, item goals, chases.
  - Wall-time diagnostics: `bot_seconds`, `bot_think_seconds`, `step_seconds`,
    `player_seconds`.
- **Disabling.** `set_bot_roaming(false)` turns the brain and roaming off; an
  explicit `BotIntent` then drives the bot.

Preserve:
- client-visible inputs only (no wallhacks: enemies need a ray or an audible noise
  from the client audio stream; no server-object
  reads);
- weapon data from the original definitions;
- one weapon switch per decision window;
- per-bot draws kept off game RNG sequences;
- held shots for teammates in the line or splash radius in team modes only;
- item use only through the original item commands (see Item use below);
- unchanged rules for humans.

## B4 host controls

- **Host page.**
  - The desktop BLOODBATH host page adds `Bots [N]` (0–15; arrows or typed like
    the other numbers) and, with any bots, `Bot skill`: Easy, Fair, Normal, Hard
    or Expert (levels 1–5, cycled).
  - `MultiplayerSetup::bots/bot_skill` become `MultiplayerRules::bots/bot_skill`
    through the same checked `request` the CLI options use. Out-of-range values
    refuse the request.
  - The values are not persisted, like the other host fields.
- **In session.** The host's pause menu shows `Add bot` (while a player slot is
  free) and `Remove bot` (while bots exist). They act between network pumps, never
  during a simulation step, and refusals are logged.
- **Kept bot count.**
  - `ServerSession` keeps a target count. It is set by the configured bots and by
    `add_bot`, and lowered only by `remove_bot` (an explicit removal).
  - Network admission calls `evict_bot` instead, which frees a slot for a human
    and keeps the target.
  - A missing bot returns at most once a second while the player count is below
    the listener's capacity (`set_bot_capacity`, from `ServerNetwork::listen`;
    16 without a listener). No return happens during a level change.
  - A returning bot takes the lowest free profile, so it keeps its name and its
    draw sequence.
- **LAN offers** count human players only. A joining human replaces a bot, so a
  server filled with bots never looks full to the browser. Offers stay schema 1;
  no field was added.
- **Roster.** Bots stay identified by their `(bot)` name suffix; the wire roster
  has no bot bit, which would need a protocol revision.

Preserve:
- one checked request path for CLI and menu;
- add/remove only at a pump boundary;
- eviction that keeps the count;
- returns bounded by capacity and rate;
- unchanged offer schema.

## Team regrouping (2026-12-09)

In Team games only (`GAMETYPE_TEAMPLAY`; CTF keeps its flag goals, Bloodbath has no
teams) bots stay near a team leader when nothing more urgent is going on.

- **Leader** (`bot_team_leader`): the first living human teammate in roster
  (admission) order, else the first living bot. Bots are told apart by the
  " (bot" name suffix every roster shows; living means visible in the bot
  replica. Teammate positions come from the replica, as for the teammate fire
  check; enemies still need sight or hearing.
- **Followers.** Fighting, chasing and collecting keep their priority. A bot more
  than 600 units from its leader (or 300 vertically) takes only items worth at
  least 1 (health when hurt, armor, valuable weapons), and with nothing wanted
  routes to the node nearest the leader, planning again once the leader moved
  300 units from that goal. Within 400 units it walks to random nodes within
  500 units of the leader (same graph component, 160 vertically) instead of
  roaming the map. A leader no route reaches turns regrouping off for five
  seconds.
- **A bot leader** waits for its team: while a living teammate is more than 800
  units away it walks around its own place instead of roaming.
- **Counters.** `bot_regroups` (routes planned to a leader), `bot_escort_walks`.
- **Measured** (6 bots, skill 4, 90 s, one deterministic match per map; mean
  horizontal distance between living teammates, with / without regrouping):
  bb_bodies 879 / 1246, bb_jgrave 725 / 1009, bb_bloodkeep 776 / 857, bb_crypt
  1431 / 1144. bb_crypt, the map with the most frags, does not improve: leaders
  die and respawn across the map and followers rarely catch up (no escort walk).
  `network.bot_team` checks that regrouping happens, not how close teams stay.

Preserve:
- teammate positions from the replica only, enemies from sight or hearing;
- no regrouping outside Team games;
- fighting, chasing and needed items before regrouping.

## B6 CTF goals

The same brain (`bot_think.cpp`) gains flag goals in CTF games only
(`GAMETYPE_CTF`); Bloodbath and Team are unchanged.

- **What a bot knows.**
  - The two stands are static map knowledge: `prepare_bot_bases` finds the
    original `flagbase.abc` models in the bot replica (team by skin,
    `flagbaseblue`/`flagbasered`), once per graph, retrying each second until
    both appear. Each base keeps its nearest node and the nodes of that node's
    region within 450 units (160 vertically), walked while guarding. Each
    team's flag is then bound by identity: the one carried, else the nearest
    within 128 units of its stand (ctf_jam's scenery reuses the flag models).
  - Each flag's status is read from the replica (on its stand, carried as an
    attachment, dropped), which every client holds. The original flag notices
    reach only the acting player in this port, so they cannot stand in for it.
  - Where a flag is away from its stand is known only from the bot's own sight
    of the flag or its carrier (`bot_sees`), remembered 15 s. No wallhacks.
- **Goals** (`choose_bot_objective`, four times a second):
  1. Own flag dropped and known (within 3,000 units, or any distance when
     carrying): **Return** by touching it.
  2. Carrying the enemy flag: **Capture** at the own stand when the own flag is
     on it, otherwise **Guard** the own stand (the original capture needs it).
  3. Under 35 % health: no flag goal (the item goals run).
  4. Every third team member in admission order (rank 1, 4, …) defends:
     **Guard** the own stand, or the enemy stand while an enemy carries the own
     flag (where that carrier must go).
  5. Others: **Grab** the enemy flag on its stand or dropped where seen;
     **Guard** the enemy stand while it is dropped out of sight (it returns
     there) and the own stand while a teammate carries it.
- **Following.** Flag goals plan a graph route to the node nearest the flag or
  stand and walk the rest directly (`approach_until`, as for items), planning
  again after two seconds short of it; the direct walk needs the same level
  (within 96 units vertically: `ctf_deadcities` stacks its stands 1,400 units
  apart). Guards walk between random guard nodes. A goal no route reaches turns
  flag goals off for five seconds.
- **Fighting.** The enemy carrying the own flag scores a third of its distance
  when choosing a target. Attackers (Grab), the carrier (Capture) and a bot
  returning its own flag within 800 units keep their route while aiming and
  firing, without strafing: stopping to duel every enemy in view left no grab on
  `ctf_dmx` in 300 s. Grab, Capture and Return also outrank chasing a lost or
  heard enemy; guards fight in place as in Bloodbath.
- **Counters.** `bot_flag_goals` (new Grab/Capture/Return goals),
  `bot_guard_walks`.
- **Tests.** `network.bot_ctf` runs 8 bots at skill 4 on `ctf_cabana` for 240 s
  and needs at least two grabs and a capture, counted by the original
  `FlagObject` and `CPlayerObj::ctf_score`. With `BLOOD2_BOT_SOAK`,
  `network.bot_soak_ctf` soaks every `ctf_` map in CTF mode (a soak filter
  starting `ctf` selects them).

Preserve:
- flag positions away from a stand only from the bot's own sight;
- captures, returns and grabs only by touch through the original FlagObjects and
  CPlayerObj rules (no bot-only rule);
- unchanged Bloodbath and Team behaviour.

## Soccer (2026-12-10)

In the add-on's Soccer (`GAMETYPE_SOCCER`, a team game) the brain's objective step
(`choose_bot_ball`) gives every bot a ball goal; the team rules (fire checks, team
targets) are the Team ones.

- **What a bot knows.** Each team's goal center (`SoccerGoal` bounds, by TeamID) is
  static map structure read once per map load, like the CTF stands. The ball is the
  replica object whose model is `headball` or `soccerball`; where it is comes only from
  the bot's own sight (`bot_sees`), remembered ten seconds.
- **Goal.** A team attacks the goal with the other TeamID (the original
  `CPlayerObj::SoccerGoal` rule). A bot on the far side of the ball from that goal,
  within 32 units of the line through both, runs to 64 units past the ball toward the
  goal; otherwise it runs to 56 units behind the ball on that line. Running into the
  ball kicks it through the original `SoccerBall::OnTouchNotify` (the player's velocity
  plus a random lift); there is no bot-only kick. Under 35 % health, or with the ball
  unseen for ten seconds, the item and roaming goals run instead.
- **Following** is the CTF Grab one (route, then the direct approach; the route keeps
  while fighting). `bot_ball_goals` counts started ball goals.
- **Test.** `network.nightmares_bots` runs four bots for 120 s on both soccer maps and
  needs ball goals, no bot, movement or control failure, and prints the team scores.

## B7 alternate fire

Bots fire the original alternates of eight weapons (`bot_alternate`,
`bot_brain.cpp`). Bands and reserves are bot tuning. Ammunition use, projectile
speed and damage radius come from the original alternate definitions.

| Weapon | Band (units) | Alternate |
| --- | --- | --- |
| Shotgun | 0–300 | both barrels (16 vectors) |
| Assault rifle (M16) | 260–550 | grenade from the separate pool 5, lobbed |
| Combat shotgun (Nightmares) | 260–550 | gas grenade from pool 5, lobbed |
| Tesla cannon | 250–1500 | bolts, reserve two shots |
| Howitzer | 350–2000 | cluster shell |
| Napalm cannon | 400–1200 | napalm, reserve two shots |
| Flare gun | 200–900 | flare burst, reserve two shots |
| Life leech | 0–300 | push within 450 |
| Knife | 0–70 | heavy slash |

The other alternates are left out:
- the Beretta, Mac-10, Singularity and Vulcan alternates repeat the primary;
- sniper zoom and the Orb's guided camera are views, not shots;
- the Death Ray alternate has a range of 1;
- a Voodoo miss costs 100 self damage;
- the Flayer portal is stationary.

- **Choice.**
  - The alternate fits when the target is visible, inside the alternate band, and
    the held hand's alternate ammunition (from the private loadout) covers
    `reserve` alternate shots.
  - While it fits, the choice is drawn again every second. The alternate is taken
    with probability 0.35 + 0.5 × awareness.
  - The primary rules (band, loaded hands) do not apply to a chosen alternate.
    The teammate check uses the alternate's splash radius.
- **Aim.**
  - Leading uses the alternate projectile speed.
  - Grenades (`lob`) also aim above the target by their drop over the flight
    time, using the bot's own CMoveMgr gravity.
- **Wire.** A chosen alternate sets the weapon frame's `alternate` bit instead of
  `primary`. The server replays it through the same `TimelineWeapon` path as a
  human's, with the original ammunition checks.
- **Counters.**
  - `bot_alternate_shots`: firing ticks on the alternate, part of `bot_shots`.
  - `weapon_alternate_fires`: authoritative alternate fires by every player.
- **Test.** `network.bot_alternate` runs bb_crypt with 4 expert bots for 40 s
  per weapon. Every 30 ticks it gives each living player only that weapon, with
  infinite ammunition, and requires at least one server alternate fire per
  retail weapon. The Combat shotgun is an add-on weapon and is not tested with
  retail data.

Preserve:
- alternates only through weapon frames and the original timeline (no bot-only
  rule);
- ammunition read from the private loadout only;
- alternate data from the original definitions.

## Item use (2026-12-09)

Bots use the inventory items multiplayer maps hand out through the same commands
and weapon frames as a player (`use_bot_items`, end of `think_bot`). A pickup
survey of the 22 retail `multi/` maps found proximity bombs on every map, remote
bombs on 15, medkits on 9, time bombs on 3, TheEye on 6, night goggles on 3 and
binoculars on 2.

- **What a bot knows.** The charges each item type last showed in SMSG_ITEMCHANGED
  (current, previous and next item around the cursor), cleared on death (original
  DoDeath) and by a refused item command (the command ACK of the last `Item`
  sent). Own remote charges are the new `c4_remote` replica objects within 500
  units of the bot just after its throw; own proximity bombs are where it dropped
  them, followed in the replica (`c4_prox`) and forgotten once gone.
- **Medkit** (item 1) below half health. COMMAND_INVITEM_1 is refused while the
  run key is down (original quirk), so the bot walks for 0.4 s first (applied
  after steering) and then sends the command; at most every 1.5 s.
- **Remote bombs** (item 8): thrown at a visible enemy 300-1000 units away (250
  vertically, at most two charges out), chance per half second scaled by skill.
  The bot waits one second after the loadout shows the bomb in hand (input
  during the draw animation is ignored), holds primary for the speed the distance
  needs (`250 + 1500 * held / .75`, at least 600), aiming above the enemy by the
  fall over the flight, and keeps the bomb selected until its charges drop (a
  weapon switch before the release FIRE_KEY cancels the throw) or two seconds
  pass. Detonation (B) when the enemy last seen (in the last third of a second)
  is within 230 units of an own charge, the bot is more than 260 away (blast 250)
  and, in team games, no teammate is within 280 of it.
- **Proximity bombs** (item 7): dropped with secondary at the body centre beside
  a pickup (within 160 units) on the way elsewhere, moving, with no enemy seen
  for three seconds, at most three laid and 500 units apart. Own bombs are avoided
  like seen ones (see Mine avoidance).
- **Counters.** `bot_medkit_uses`, `bot_bomb_throws`, `bot_mines_laid`,
  `bot_detonations`, `bot_item_refusals`.
- **Not used.** Time bombs (a five-second fuse after sticking), TheEye,
  binoculars, night goggles and the flashlight.
- **Measured** (`network.bot_items`: 4 skill-5 bots on bb_crypt, phases of 40 s
  medkits while wounded, 120 s remote bombs and 60 s proximity bombs, each
  supplying only that item; the match varies with the navigation worker's timing,
  six runs under load): 52-71 medkit commands (0-4 refused), 24-31 remote throws
  with 2-7 detonations, 3-9 proximity bombs laid. Own bombs killed bots 2-6 times
  of 37-42 deaths in the remote phase and 0-4 of 17-28 in the proximity phase:
  a detonation catches a bot that moved back in, a proximity bomb also detects
  its owner (original rule) and fights move directly, not along the avoiding
  routes. (Mine avoidance, added the same day, now also turns fight movement away
  from bombs.)
- **Server fix found by this test.** A remote charge falling after a character
  contact could start a substep 0.04 inside a player who moved onto it and stop
  the match; bombs now separate from or are held against obstacle objects like
  bounced grenades ([contact overlap](contact_overlap_contracts.md#model-projectile-world-creases)).


### Mine avoidance (2026-12-09)

Bots avoid proximity and time bombs they know of: their own and those they saw.

- **Seeing.** Four times a second the brain scans the bot replica for objects
  with the `c4_prox` or `c4_time` skin within its vision (at most 1,500 units).
  One a sight ray from the eye reaches, aimed 6 units above it (a floor step
  must not hide what a player sees), is remembered with its position (at most
  16) and forgotten once gone from the replica. Bombs out of sight stay unknown:
  no wallhack.
- **Routes.** Edges into nodes within 300 units of a known bomb are left out; a
  bot already that close leaves out only nodes closer than itself, so a route
  still leads away.
- **Goals.** A pickup within 250 units of a known bomb is not collected nor
  chosen as a roaming spot.
- **Fights.** Within 400 units of a bomb the fight movement adds a push away
  from it, up to four times the strafe weight.
- **Guard.** After all steering (routes, direct walks, fights), movement within
  280 units (3D; the bomb detects within 225, a running bot needs the margin)
  of a known bomb loses its part toward it and gains a step away, keeping the
  sideways part and the run choice. A bot held in place for 45 ticks (under 24
  units of progress), because its route leads past the bomb, walks for two
  seconds with the guard narrowed to 235 units to slip past.
- **Counters.** `bot_mines_seen`, `bot_mine_dodges` (ticks steered away),
  `bot_mine_passes` (careful passes).
- **Measured** (`network.bot_mines`: 4 skill-4 bots on bb_crypt for 120 s, an
  armed proximity bomb planted on every pickup no player is within 400 units of,
  again 5 s after one goes off; the test requires fewer than two thirds set off):
  without sight bots set off 171-189 of 194-211; with it 3-19 of 32-48 in six
  parallel runs (23-42 of 54-74 in a loaded suite: the match before the planting
  depends on the navigation worker's timing), more than half of them by bots
  reaching a bomb they knew while fighting or airborne. The guard did most of
  it: routes, goals and the fight push alone still set off 70-104 of 94-138,
  mostly by idle bots walking direct moves through bombs they knew. A guard
  reaching only 235 units let 66-98 of 93-127 go off; without the careful pass
  one bot hovered beside a bomb for two minutes (its route dropped past it).

Preserve:
- items known only from SMSG_ITEMCHANGED, command ACKs and the replica;
- the original item commands, run exclusion and throw timing;
- no item use outside network games (bots exist only there).
- bombs known only by the bot's own sight rays or its own drops (no wallhack);
- the movement guard after all steering, inputs only.
