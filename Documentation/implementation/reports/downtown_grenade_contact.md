# Downtown grenade contact — 2026-10-25

Reported: `13_downtown`, time 5.600331791, M16 alternate fire at two enemies,
`CGrenade: Grenade box flight unavailable/invalid (including embedded starts)`.
That message groups several failure causes; the exact reported encounter has
not been reproduced.

## Reproduced defect and correction

A controlled two-character test reproduces the flight refusal: a character moves
into a nonsolid grenade before its next projectile step. The solver rejected the
overlapping start before `CGrenade::HandleContact` could run. The original
`GameProjectiles.cpp:139` explodes an unbounced grenade on a living character.

The replacement solver now delivers precisely that contact without moving the
grenade. Original deferred explosion/damage, both sequential passes, owner
exclusion, stable first-hit selection and callback removal remain intact. Other
embedded starts stay refused. Failure diagnostics include the query, substep,
position, velocity, penetration, polygon, obstacle and remaining bounces.

## Verification

- `assault.overlapping_contact` fails before the correction and passes after it:
  two overlapping actors, unchanged grenade position, one touch, damage to both,
  two explosion passes, plus removal from an overlapping target's touch callback.
- `assault.failure` retains embedded-world refusal even with a living character
  at the same location, and checks the detailed failure diagnostic.
- Release: 44 focused tests passed (M16, proximity/remote bombs, inventory use,
  service coverage and private data), plus all 14 object-contract tests. The game
  executable builds; the final M16/object run passes all 30 tests.
- Clang ASan/UBSan: 27 synthetic M16/object-lifetime tests passed. Leak detection
  is disabled on this macOS sanitizer runtime; invalid memory and UB halt the run.
- `assault.downtown` fires two alternate M16 shots toward authored enemies from
  level entry and advances ten seconds. This smoke passed before the correction
  too; it is not a reproduction of the player's precise encounter.

An exploratory direct-fire stress probe (13 shots in 3.22 seconds) instead hit
`Smoke-trail particle capacity exceeded`. That separate VFX limit remains open;
no pool limit was increased or failure suppressed here. M2/M3 acceptance is unchanged.

## Grenade held under a standing character (2026-12-03)

A Bloodbath play-test on bb_cabana stopped the match with `Model projectile sweep
failed: CGrenade ... start_solid=1 penetration=2 bounces_left=1 obstacle=CPlayerObj`.
A bounced M16 grenade lay on the floor and a player stood on it. The bounced-grenade
separation pushes the grenade out along the contact normal; here that is down into
the floor, so it was refused and the embedded start failed the server simulation.

When that separation is refused against a living character, the solver now delivers
the contact where the grenade lies (the original touch: a bounced grenade stops, and
spends a bounce while it has any) and holds it still with zero velocity until the
character leaves or the fuse runs out. `CGrenade::held_contacts` counts these
contacts. Unbounced first contact, successful separation, dead or non-character
obstacles and embedded world starts are unchanged.

`assault.held_under_character` places a bounced grenade between a character above
and another body just below (blocking the push-out): two flight steps deliver two
contacts in place, keep the position and zero velocity, keep touching with no
bounces left, and after the character is removed the grenade falls onto the body
below. All 1,154 public headless tests pass; the private-data M16, explosion and
network tests pass (the multi-process network tests run serially).

## Crease contact in the world (2026-12-04)

A CTF bot match (`network.bot_ctf`, ctf_cabana) stopped when a bot's M16 grenade
started a flight substep 8.2e-5 units inside world polygon 2388. It was falling
with almost no horizontal speed after a contact. The `+0.001` normal offset after
one face had left it a hair inside an adjoining face, the float-rounded crease case
the [contact overlap policy](../../contracts/contact_overlap_contracts.md) already
tolerates for MoveObject. Bots made it visible by firing M16 alternates (lot B7),
but a human's grenade can do the same.

Model projectile flight now opts in narrowly:
- **When.** Only a start overlap of at most 0.01 (world or object) retries the
  substep with that tolerance. In the same run, a ctf_cabana lift stopped at
  depth 0 against a grenade.
- **Result.** The overlap becomes an ordinary contact at fraction zero: never
  deeper, free to leave or slide. `CProjectile::tolerated_overlaps` counts these.
- **Bounced M16 grenades and any object.** The separation and hold-in-place rules
  above now cover any obstacle object, not only a living character. The full
  headless run found a bounced grenade 2 units inside a dead player's body on
  bb_crypt (Team).
- **Unchanged.** Unbounced first contact with a living character, and deeper world
  overlaps, still fail as before.

The old embedded-start check in `assault.failure` placed the grenade box exactly
flush with a 2×2×2 wall box (half-size 1 inside half-size 1, depth 0), which is
this tolerated case. It now uses a wall face 0.5 units inside the grenade box,
which still fails. `assault.held_under_character` adds a bounced grenade inside a dead character and
an unbounced one 0.005 inside an object, and neither fails. A new check in
`assault.failure` shows that the same grenade 8e-5 deep in a
floor while falling makes a contact and no failure, and that 0.05 deep still
fails.
