# Server step cost per player

Snapshot of 2026-12-02. A Bloodbath server with 15 fighting bots could not hold
60 Hz: the bot brain and pump cost about 0.3 ms per bot, but the original
server simulation (`GameSession::step_server`) grew by about 1.2 ms per player.
That cost affects human players the same way. This report gives the breakdown,
the fixes and the before/after numbers. Simulation results are unchanged (see
[Equivalence](#equivalence)). The contract is in
[collision traversal](../../contracts/collision_traversal_contracts.md#object-bounds-rejection).

## Method

- Windows 10, MSVC 19.44, `build/dev` (RelWithDebInfo: `/O2 /Ob1`, so small
  helpers in other translation units are real calls), retail data, `multi/bb_crypt`.
- Diagnostic: `network_server_bot_tests roam <data> multi/bb_crypt 60 N`. Its
  `time:` line reports `step` (`step_server`) and `players` (movement/control
  replay inside the step).
- Breakdown: a throwaway sampling profiler (suspend the main thread every ~1 ms,
  `StackWalk64` plus DbgHelp symbols, inclusive/exclusive/children tables), plus
  temporary per-class timers around the `advance_physics` body loop. Neither is
  kept in the tree.
- Other sessions were building on the same machine, so absolute times drift by
  roughly 10 %.

## Breakdown before the change (10 bots)

| Share of the step | Path |
| --- | --- |
| 75 % | `ServerAdapter::MoveObject` (all callers) |
| 57 % | `advance_physics`: generic integration of resting gravity bodies at 120 Hz |
| 37 % | remote movement replay (`HandlePlayerPositionMessage` → `MoveObject`/`GetMovementState`) |
| 38 % | `movement_state` support sweeps (players, rider scans, resting bodies) |
| 10 % | `std::isfinite` (`fdtest`/`fdclass` library calls from `physics_vector`) |
| ~4 % | original object updates (`Objects::advance`: `CPlayerObj`, `RotatingBrush`, pickups) |

Per-class `advance_physics` time over 30 s: `CDestructableModel` 11.2 s (about
eight models, 0.7 ms each per tick), ammo/item pickups about 14 s together,
corpses 1.3 s, gibs 0.4 s.

Why it grows with players: every scene sweep (`sweep_scene`) and every touch scan
in `resolve_object_motion`/`dispatch_world_body` ran the full SAT against every
solid object in the world, with no bounds rejection. More players means more
sweeps (replayed substeps, landing and support queries) and more objects to sweep
against (player bodies, corpses, gibs, dropped weapons), so the cost is
O(players × objects). Each moving `CDestructableModel` (`plan_world_body`)
also ran a full support sweep for every solid object, to find riders: O(objects²)
per moving body per substep.

## Changes

1. `sweep_object_disjoint` (engine `world_model`): a conservative bounds test that
   `sweep_object` and `sweep_scene` run first. With valid operands and a one-unit
   padding, a disjoint object is an exact Miss with no departure. Invalid operands
   still reach the exact query, which reports them.
2. `plan_world_body` skips a candidate rider whose support sweep cannot reach the
   moving body before calling `GetMovementState`. Only a body that the support sweep
   hits can be its `ground_object`.
3. `physics_vector` uses only `abs(c) <= 1e7f` per component. This has the same
   truth table, because NaN compares false and infinities exceed the bound, and
   avoids the MSVC library call for `std::isfinite`.

Nothing changes in object callbacks, CMoveMgr integration, contact order,
`SetNextUpdate` timing or the collision rules. The shared `vector_*` helpers stay
out of line on purpose: inlining them could change floating-point contraction on
other compilers and break client prediction parity with the server.

## Results

Step time per 60 Hz tick, from 60 simulated seconds per row (`dev` build).

| Bots | Step before | Step after | Replay before | Replay after | Bot pump after |
| --- | --- | --- | --- | --- | --- |
| 1 | 2.9 ms | 1.6 ms | 0.24 ms | 0.14 ms | 0.18 ms |
| 10 | 15.4 ms | 6.0 ms | 5.2 ms | 2.6 ms | 2.1 ms |
| 15 | 27.1 ms | 10.2 ms | 10.4 ms | 4.7 ms | 3.8 ms |

With 15 bots the whole server tick (bot pump plus step) goes from 31.4 ms to
14.0 ms, inside the 16.7 ms budget on the `dev` build. The `server` preset is
Release (`/Ob2`) and was not measured; it should be faster.

The per-player slope is now about 0.6 ms on `dev`, down from about 1.7 ms.

## Equivalence

- Cross-check run (temporary): each object rejected by the bounds test was also
  queried exactly, and the process aborted on any Hit, Invalid or departure. Each
  skipped rider was also checked to make sure it did not stand on the moving body.
  A 60 s, 10-bot match showed no mismatch.
- The `roam` diagnostic does not wait for the navigation graph, which is built on a
  worker thread. Bots start routing at whichever tick the graph lands, and that
  depends on wall-clock time per tick. A faster step therefore changes the combat
  totals between builds, while repeated runs of one build are identical.
- With the graph wait made synchronous (temporary switch), the 40 s, 10-bot trace
  is byte-identical between the original and optimized sources: every bot's
  position every half second, health, slots and combat totals. In that run the
  step went from 35.4 s to 13.9 s and the replay from 12.6 s to 5.9 s.
- `ctest --test-dir build/dev -L network -LE gpu -j 8`: 167 of 178 passed. The
  failures were the 4 UI tests that are not run (their engine target fails with
  MSVC C2026 in the shader headers), the known `network.ctf_capture_processes`,
  and six process/endpoint tests (`pvp_processes`, `admission_processes`,
  `fire_processes`, `team_endpoints`, `ctf_endpoints`, `stream_processes`). All six
  pass when run serially, so they failed from parallel contention.
- On this machine the solo collision suites (`services.collision_*`,
  `services.movement_contacts`, door, pushable, container, save tests) are not
  built, for the same MSVC C2026 reason. Only `objects.*` ran there, and it passed.
  Run them on a machine where the engine target builds.

## Remaining cost and options

After the change (15 bots), the step is spread across:

- primary-world BVH sweeps (`CollisionWorld::sweep`, about 24 %);
- the per-object linear scans, which are now cheap per object but still visit
  every object in each sweep and touch scan (about 25 %);
- touch scans in `resolve_object_motion` for moving `FLAG_TOUCH_NOTIFY` bodies
  (pickups, players);
- support queries made twice per replayed movement step (`HandlePlayerPositionMessage`
  and `replay_movement`).

Further options, not taken:

- a per-step spatial index of object bounds, which must stay correct while
  callbacks mutate objects mid-step;
- skipping resting bodies, which would change behaviour unless invalidated
  exactly;
- inlining the vector helpers, which risks client/server parity across compilers.
