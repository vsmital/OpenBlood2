# Network VolumeBrush surfaces (2026-12-09)

Contract: [network VolumeBrush surfaces](../../contracts/multiplayer_contracts.md#network-volumebrush-surfaces-protocol-25-2026-12-09).

## Finding

Network clients drew no water, blood or acid surfaces: the server published every
PolyGrid into its own never-presented client pool, and the snapshot carried only
owner identities. A survey of all 22 retail multiplayer maps (Bloodbath, 30 server
ticks after load) found:

| Map | PolyGrids |
| --- | --- |
| `bb_bodies`, `bb_jgrave`, `ctf_dmx` | 2 each |
| `bb_crypt`, `bb_drain`, `bb_dustbowl`, `bb_power`, `ctf_jam` | 1 each |
| the other 14 maps | 0 |

No map authors a WarpGate, ClientLightFX or GlowingLight, so those families were
left out.

## Delivered (protocol 25)

- `src/game/polygrid_settings.h`: the settings, `valid_polygrid` and `same_polygrid`,
  header-only so the network codec validates without the game library.
- `src/net/polygrid_codec.h` and `ObjectState::polygrid` / `ClientObject::polygrid`:
  bounded encoding on reliable object membership; patches cannot change a recipe.
- `ServerSession::capture_polygrid` through `ServerAdapter::remote_polygrid_sink`.
- `NetworkEffects`: one CPolyGridFX per owner, advanced every client tick and drawn
  by the existing PolyGrid presentation.

## Verification (Windows/MSVC, retail data)

- `network.polygrid_codec`: every truncated prefix, 10,000 byte mutations
  (canonical re-encoding), bounds and the 128-surface cap.
- `network.polygrid_runtime`: start on membership, owner pose and visibility, no
  restart from later snapshots, immutable recipe, late join, owner retirement,
  generation reuse, a missing sprite counted once and epoch cleanup.
- `network.server_streams`: all 22 maps send 11 surfaces in the first and late
  baselines, and the server builds none.
- Full headless suite at 8 jobs; multi-process tests that time out under that load
  pass when rerun alone.

Not checked: a GPU frame of a network client over water, human LAN play,
Linux/macOS.
