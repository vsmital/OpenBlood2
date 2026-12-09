# Client frame cost with several players

Snapshot of 2026-12-02. Playing Bloodbath with 6 bots on an RTX 3060 Ti gave
about 116–130 fps (about 980 fps with no other players), while the GPU mostly
waited. This report covers the measurement, the changes and what remains.

## Method

- Windows 10, MSVC 19.44, `dev` build (RelWithDebInfo, `/Ob1`), retail data,
  `multi/bb_bloodkeep`, 6 bots at skill 3.
- Frame rate: `blood2 --connect 127.0.0.1 --frames 3600` against
  `blood2-server --bots 6`, from the log's world-ready and session-end times.
  Fights vary between runs, so single runs spread by 30 % or more.
- Breakdown: a throwaway sampling profiler (suspend the client's main thread
  about every millisecond, `StackWalk64` and DbgHelp symbols, exclusive,
  inclusive and caller tables over 40 s, about 13,000 samples). It is not kept
  in the tree.

## Where the time went (before)

| Share | What |
| ---: | --- |
| 30 % | Pose packets: each (at most seven objects, about 950 a second) copied the whole client world twice, re-validated every object and rebuilt the collision scene |
| 13 % | Effect sprite batching: an out-of-line quaternion rotation per sprite corner |
| 10 % | Audio mixing, including sample loops for voices beyond their outer radius |
| 8–9 % | Model lighting shadow rays through the world tree |
| about 8 % | Heap allocation spread over the above |

Comparison of hosting: in-game host 116 fps, dedicated server 130 fps, so the
in-process server and bots were not the main cost.

## Changes

1. **Pose packets commit once per burst** (`NetworkWorldReceiver::stage` and
   `commit`). Every per-packet check is unchanged; motions and interpolation
   history are staged and applied as one frame, and history advances only on a
   successful commit. `NetworkClient` commits before any other message and after
   its poll loop, so acknowledgements, effects and membership see the same world
   order as before.
2. **Sprite batching uses an inline rotation** (`engine/presentation_math.h`)
   with the same operations in the same order as `rotate_vector`;
   `sprite_view.presentation_math` checks 200,000 rotations bit for bit. The
   shared helpers stay out of line for client/server prediction parity.
3. **Silent in-memory voices skip their sample loop.** Finite samples times a
   zero gain leave every mixed value unchanged; the cursor and loop count still
   advance, and streamed voices still read so archive failures are detected.

A fourth attempt, per-draw world boxes to let shadow rays skip far world
models, did not reduce the lighting cost (the main level's single tree
dominates) and was reverted.

## Results

| Share of the client main thread | Before | After |
| --- | ---: | ---: |
| Pose packets | 29.6 % | 2.1 % |
| Sprite batching (with its rotations) | 13.1 % | 6.2 % |
| Audio mixing | 10.3 % | 4.0 % |
| Whole network client | 50.2 % | 26.0 % |

Frame rate in the same setup: about 130 fps before, 157 and 262 fps in two runs
after. The full suite passes (1,645 tests; `network.ctf_capture_processes` and
`network.ctf_endpoints` can fail under `ctest -j6` load and pass serially).

## Remaining cost and options

- Model lighting is now the largest single item (about 15 % inclusive): every
  moving model resamples all static lights and traces a shadow ray per light
  each frame. Resampling at the network pose rate, or reusing a sample within a
  small movement, would cut it but changes the rendered lighting slightly and
  needs a lighting-contract decision.
- Reliable world updates (`receive(WorldUpdate)`, about 6 %, about 2 % since
  2026-12-03, see below) still rebuild the
  whole world and collision scene per update.
- The `dev` build does not inline small math helpers; a Release build is faster
  without code changes.

## World updates and sprite paths (2026-12-03)

Same setup (dedicated server, 6 bots, `bb_bloodkeep`, `dev` build), now driven
by a script that also prints the direct callees of chosen functions.

- **The world-update size check no longer encodes.** Each reliable update checked
  that the merged world would still fit a snapshot by encoding all of it into a
  buffer and dropping the bytes. `Net::world_snapshot_fits` runs the same
  validation and the same writer calls through a measuring `Writer` (same checks
  and limit, nothing stored). Validation used `resource_path`, which built a
  normalized copy of every model and skin name; `valid_resource_path` applies the
  same rules without building it (audio event validation uses it too).
  `Writer` integers are appended in one step instead of byte by byte, which also
  speeds every server encoder; output bytes are unchanged (golden test), and a
  writer that fails no longer keeps the partial bytes of the failing integer,
  which no caller reads.
- **Sprite frame paths are normalized once.** `SpriteView::material` normalized
  each sprite's frame path on every frame. A bounded cache (8,192 paths, cleared
  with the materials) maps the raw path to its key; the lookup takes a
  `string_view` and allocates nothing.

| Share of the client main thread | Before | After |
| --- | ---: | ---: |
| World updates (`NetworkWorldReceiver::receive`) | 5.9 % | 1.9–2.4 % |
| Sprite materials (`SpriteView::material`) | 4.6 % | 2.4 % |

What remains in a world update is spread over parts under 1 % each (the size
check's validation, local asset lookups, the collision rebuild); going further
means merging updates incrementally. The frame rate stayed about 123–127 fps in
all three runs of this session (9,000 frames in 71–73 s), so in this setup the
saved time does not show as frames; earlier single runs spread from 157 to 262.

Tests: `network.codec` checks the measuring writer against the golden bytes at
and one byte under the limit; `network.wire_collision` checks
`world_snapshot_fits` against a real encode on valid, malformed and growing
worlds past the 1 MiB limit; `world.rez_structure` checks `valid_resource_path`
against `resource_path` on fixed cases and 20,000 random paths.

## The host's server on its own thread (2026-12-09)

Same machine, `dev` build, `multi/bb_bloodkeep`, 6 bots at skill 3, vsync off
(the measurement user directory copies the player's preferences with `vsync=0`;
earlier runs used the real preferences, and vsync may explain why the frame rate
stayed at 123-127 fps after the 2026-12-03 changes).

- **Joined to a dedicated server**: 186 fps. Per frame the client spends 1.0 ms
  in the network client and 3.9 ms preparing and recording the scene. The
  largest items are model lighting (10 % inclusive, two thirds of it shadow
  rays), particle systems (8 %), CPU skinning poses (8 %) and GPU registry
  uploads (4 %); no single item dominates any more.
- **In-game host**: the server ticked inline in the frontend loop, 2.5-3.4 ms of
  each 7-8.5 ms frame (118-146 fps). It now runs on its own thread
  (`server/host_thread.{h,cpp}`, see the
  [multiplayer contracts](../../contracts/multiplayer_contracts.md#scope-and-preservation)):
  **276 fps**, with the server thread spending 0.86 ms per frame of its own
  time and still ticking at 60 Hz (1,799 ticks in 30 s). Session warnings,
  which the inline host never drained, are now logged.

`network.host_thread` checks bot requests through the thread, the published
counts, 60 Hz ticking on its own, the refusal message and handing the session
back after `stop`. The full suite passed except `network.ctf_capture_processes`
under `-j 6` load, which passes serially.

Particle systems now build their corners with the inline element-wise helpers
(`presentation::add`/`subtract`, same values as `vector_add`/`vector_subtract`)
straight into the grown mesh: 8.3 % to 7.2 % of the client thread.

The downloads are Release builds, which inline what `dev` does not. Release,
same setup:

| Setup | `dev` | Release |
| --- | ---: | ---: |
| Joined to a dedicated server | 186-230 fps | 260 fps |
| In-game host | 276 fps | 386 fps |

What remains is client rendering preparation, the same in both cases. The
largest item, model lighting, resamples every moving model each frame because a
sample is reused only at an unchanged centre; reusing it within a small
movement would change the rendered light slightly. Decided 2026-12-09 (user):
model lighting stays exact, sampled at the current centre every frame; speed it
up only in ways that keep the result unchanged.

Exact speed-ups measured the same day, none kept. In a Release build with
symbols (joined, 268 fps), `ModelLighting::sample` is 7.3 % of the client
frame: 5 % shadow rays (`WorldShade::blocked`) and 1.8 % the light term. On
bb_bloodkeep a sampled model casts 2.3 rays, each about 39 box and 12 triangle
tests, 2.0 µs.

- Children ordered by entry distance and triangle edges stored at build:
  answers identical on 29,341 segments, 2.0 µs per ray either way.
- Skipping draws whose padded world box the segment misses: only the primary
  world has shadow faces on these maps, so nothing is skipped.
- Replacing the slab and triangle divisions by reciprocals would be faster
  but changes results at the boundaries, so it is not exact.
- Sampling on helper threads, then applying in entry order: lights bit for bit
  identical to one thread (SubwayA, CityHub), but 0, 1 and 2 helpers all ran at
  218-238 fps on this 4-thread machine, inside the run-to-run spread. At most
  about 0.1 ms of a 4 ms frame is at stake.

Model lighting is therefore not where exact time can be won; the rest of the
frame (vertex staging and uploads, sprite batching, audio mixing) is larger.
