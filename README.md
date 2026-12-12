# OpenBlood2 — multiplayer bots fork

**Blood II: The Chosen** rebuilt on its original game code and a portable C++20
engine (SDL3/SDL_GPU). This is a fork of
[demonixis/OpenBlood2](https://github.com/demonixis/OpenBlood2) that adds
**server-side bots** to network multiplayer. Everything else follows upstream.

[Downloads](https://github.com/vsmital/OpenBlood2/releases) ·
[Setup and controls](Documentation/getting_started.md) ·
[Bot design](Documentation/contracts/bot_contracts.md) ·
[Documentation](Documentation/readme.md) · [Roadmap](Documentation/roadmap.md)

## What this fork adds

- **Bots for Bloodbath, Team and CTF.** Bots fill a hosted or dedicated match
  and play by the same rules as people. They join like a network client and send
  only movement, commands and weapon input.
- **No per-map data.** Each map gets a navigation graph, generated on first use
  and cached. Its jumps and drops are proven by real player movement. Bots use
  stairs, lifts, ladders and doors.
- **Fair senses.** Bots see enemies only along a clear line of sight and hear the
  sounds a player would. Five skill levels change reaction time, aim, turn rate
  and hearing.
- **Combat.**
  - Bots choose weapons by distance and ammunition, and lead projectiles.
  - They use the original alternate fire of eight weapons, such as M16 grenades,
    double-barrel shotgun and Life Leech push.
  - In team games they hold fire when a teammate is in the way.
- **CTF.** Bots take, carry and capture the enemy flag, return their own, and
  about a third of each team defends.
- **Controls.**
  - **Host page:** `Bots` (0–15) and `Bot skill` rows.
  - **Pause menu:** `Add bot` and `Remove bot`.
  - **Command line:** `--bots N` and `--bot-skill 1..5`, for the game and
    `blood2-server`.
  - A joining player takes a bot's slot, and the bot returns when a slot is free.
- **Customizable.** An optional `bots_customization.cfg` picks the bots'
  characters and changes any value of any skill level (see
  [Bot customization](#bot-customization)).
- **Character loadouts.** As in the original, each character joins a network game
  with the weapons and attributes of its file in the game's `Players` folder
  (`Caleb.b2c`, `Ophelia.b2c`, `Ishmael.b2c`, `Gabby.b2c`); pickups only add
  ammunition. Players and bots both use them, so Tesla, Minigun, Death Ray,
  Voodoo, Orb and Life Leech are in play. Key 1 is the knife; the file's nine
  slots are keys 2–0.
- **Nightmares and custom maps.** Network games also run on the four Bloodbath
  maps of the *Nightmares* add-on, its Soccer mode and its four multiplayer
  characters, and on community maps from REZ mods, bots included (see
  [below](#nightmares-and-custom-maps)).
- **Chat and pings.** Press **T** in a network game to type a message (Enter
  sends, Esc cancels); everyone sees `name:message`. The scoreboard (Tab) shows
  each player's ping in brackets, as the original did.

## Play

1. Download the archive for your system from
   [Releases](https://github.com/vsmital/OpenBlood2/releases):
   - **Desktop game:** `OpenBlood2-<version>-windows-x64.zip`, `…-linux-x64.tar.gz`
     or `…-macos-arm64.tar.gz`.
   - **Dedicated server:** `OpenBlood2-server-…`.
   - **Android / Meta Quest:** `…-android-arm64.apk` / `…-quest-arm64.apk`.
2. Extract it anywhere and run `blood2` (`blood2.exe` on Windows). On macOS,
   clear the download quarantine first: `xattr -d com.apple.quarantine blood2`.
3. The setup screen asks for your Blood II folder. It accepts a retail
   installation (GOG/Steam/CD), or downloads the free 1998 demo for you.
4. For a bot match, open **BLOODBATH** > **Host**, set `Bots` and `Bot skill`,
   pick a map and mode, and choose **Start game**.

From the command line:

```sh
blood2 --data-dir "/path/to/Blood II" --host multi/bb_crypt --bots 5 --bot-skill 3
blood2-server --data-dir "/path/to/Blood II" --world multi/ctf_cabana --mode ctf --bots 8
```

### Dedicated server

`blood2-server` runs a match, its bots included, in its own console process
without a window. A long or busy match plays more smoothly this way than when
the game hosts it, because the game then simulates the server on the same
thread that draws your frames. Run it on another PC, or beside the game on the
same one:

```sh
blood2-server --data-dir "/path/to/Blood II" --world multi/bb_bloodkeep --bots 8 --bot-skill 2 --end never
```

Then join it from the game, either through **BLOODBATH** > **Join** (the server
answers LAN discovery) or directly:

```sh
blood2 --data-dir "/path/to/Blood II" --connect 127.0.0.1
```

Use the server's address instead of `127.0.0.1` from another PC, with
`:port` appended for a non-default port.

- **Maps and modes:** `--world` takes a retail `multi/bb_*` map (`--mode bloodbath`
  or `team`) or a `multi/ctf_*` map (`--mode ctf`). Repeat `--map` to add up to
  50 maps to the rotation.
- **Match end:** `--end frags|time|either|never` picks the rule (default `frags`),
  with `--frag-limit` (default 25) and `--time-limit` in minutes (default 10).
- **Players and bots:**
  - `--max-players` (1–16) sets the player limit, and `--bots` must stay below it.
  - When the server is full, a joining player replaces a bot.
  - Unlike an in-game host, the bot count can't be changed during the match.
- **Network:** gameplay uses UDP 27888 (`--port`, `--bind`). LAN discovery uses
  UDP 27889; `--no-lan` turns it off. Allow both through the firewall for other PCs.
- **Stopping:** Ctrl+C stops the server, or `--ticks N` stops it after N ticks
  (60 per second). `blood2-server --help` lists every option.

### Bot customization

Optional: `bots_customization.cfg` in the user directory. Start from
`config/bots_customization.example.cfg` (shipped in every archive, it lists every
built-in value) and keep only the lines you change. The user directory is:

- Windows: `%APPDATA%\OpenBlood2\Blood2`
- Linux: `~/.local/share/OpenBlood2/Blood2`
- macOS: `~/Library/Application Support/OpenBlood2/Blood2`

One `key=value` per line; `#` starts a comment; spaces around `=` don't matter.
The file is read whenever a match starts, on the graphical host or
`blood2-server`. If any line is not understood, a key appears twice or a value
is out of its range, the **whole file is ignored**, the match plays with the
built-in values and the log names the line (`Bot customization unchanged: …`).
An older `bot_skills.cfg` is still read when the new file is absent.

| Key | Values | Meaning |
|---|---|---|
| `characters` | 1–16 names, comma-separated | characters bots join as, in order and repeating (default `caleb, ophelia, ishmael, gabriella`) |
| `<level>.<value>` | see below | changes one value of one skill level, e.g. `3.reaction=0.4` |

Character names are `caleb`, `ophelia`, `ishmael`, `gabriella` (or `gabby`) and
the *Nightmares* characters `malecultist`, `femalecultist`, `souldrudge` and
`prophet`; capitals, spaces, `-` and `_` are ignored. The add-on characters play
only in a Nightmares game and are skipped otherwise. Bots are named after their
character, numbered when several play the same one (`Ishmael (bot 2)`).

The number of bots and their level are not in the file: use the host page's
`Bots` and `Bot skill` rows or `--bots N` and `--bot-skill 1..5`. One level
applies to every bot of a match.

#### Skill levels

Each level 1 (easy) to 5 (expert) is a set of eight values. Angles are in
radians (1 radian = 57 degrees); distances are in game units.

| Value | Range | What it does | 1 | 2 | 3 | 4 | 5 |
|---|---|---|---|---|---|---|---|
| `reaction` | 0.05–5 s | time an enemy must be in sight before the first shot; starts again when the bot picks a new enemy or loses sight of it for a second | 1.8 | 1.15 | 0.5 | 0.3 | 0.2 |
| `aim_error` | 0–0.6 rad | largest random aim offset, drawn anew every 0.3–0.6 s (sideways the full value, up/down half of it), larger against a running enemy | 0.3 (17°) | 0.17 (10°) | 0.065 (4°) | 0.032 (2°) | 0.018 (1°) |
| `turn_rate` | 0.5–30 rad/s | how fast the bot can turn its view, in fights and while moving around | 2 (115°/s) | 3.2 | 6 | 9 | 12 (690°/s) |
| `fire_cone` | 0–0.5 rad | how far from where it means to aim (the target plus its aim error) the view may still be when the bot fires, on top of the target's own width | 0.015 | 0.025 | 0.035 | 0.05 | 0.06 |
| `vision` | 200–10000 units | farthest distance at which the bot notices an enemy; it also needs a clear line of sight and the enemy within 160° of where it looks, unless already fighting it | 1200 | 1800 | 3000 | 4000 | 5000 |
| `awareness` | 0–1 | how much the bot wants items (health, armor, weapons, ammo; low values take only what it needs most), how far it leads moving targets with projectiles, and how often it uses alternate fire and throws remote bombs | 0.15 | 0.3 | 0.65 | 0.85 | 1 |
| `hearing` | 0–1 | quietest enemy sound the bot turns towards (1 = deaf); it never fires at a sound alone | 0.55 | 0.4 | 0.22 | 0.14 | 0.08 |
| `agility` | 0–1 | in a fight, the chance of strafing (otherwise it stands or only keeps its distance) and of running instead of walking, decided every 0.6–3.2 s; also how often it jumps | 0.1 | 0.3 | 0.65 | 0.85 | 1 |

Tips: a lower `aim_error` and a shorter `reaction` make bots hit harder; a
larger `fire_cone` makes them fire more often but miss more; `agility` decides
how hard they are to hit; `vision` mostly matters on large open maps.

Example:

```ini
# Two Calebs, then Ophelia and the Prophet (Nightmares only), repeating.
characters=caleb, caleb, ophelia, prophet
# Easy bots react even slower; expert bots see across any map.
1.reaction=2.0
5.vision=10000
```

Bots build a navigation graph for each map the first time it is played (a few
seconds, during which they may stand still); it is kept in the user directory's
`cache/navigation` folder.

### Nightmares and custom maps

**Nightmares add-on.** Your Blood II folder needs `BLOOD2NM.REZ` from the add-on.
In the setup screen (or **Options** > **SETUP**), tick **Launch Nightmares** under
the folder's *The Chosen* row. From the command line, add `--nightmares` to
`blood2` or `blood2-server`. The host page then lists the add-on maps beside the
retail ones: `worlds_ao/multi_ao/bb_techno`, `bb_sewers`, `bb_dungeon` and
`bb_grayskull`. The add-on's four multiplayer characters join the character list:
Male Cultist, Female Cultist, Soul Drudge and Prophet, each with the add-on's weapons
and attributes from its file in the `Players` folder (the cultists carry the Combat
Shotgun and Flayer). The **Soccer** mode plays the add-on's zombie-head soccer on
`soc_kickthehead1` and `soc_kickthehead2`: two teams, run into the ball to kick it into
the other team's goal. Everyone must play the same edition; a server refuses players of
the other one.

```sh
blood2-server --data-dir "/path/to/Blood II" --nightmares --world worlds_ao/multi_ao/bb_techno --bots 6
blood2-server --data-dir "/path/to/Blood II" --nightmares --mode soccer --world worlds_ao/multi_ao/soc_kickthehead1
```

**Custom maps.** A map pack is a REZ archive holding its maps in `Worlds\Multi`;
names starting with `BB` play as Bloodbath or Team, names starting with `CTF` as CTF.
- Put the `.rez` file in a `mods` folder inside your Blood II folder. The setup
  screen lists it, disabled; tick it to load it. You can also add a file from
  anywhere with the setup screen, or pass `--rez <absolute path>` to `blood2` or
  `blood2-server` (repeat it for several packs).
- The host page lists the pack's maps. On the command line, name them like
  retail maps, in quotes when they contain spaces or brackets: `--world multi/bb_darock`.
- Nothing is downloaded: every player needs the same packs, in the same order.
  A player with a missing or different pack is refused when joining.
- Community maps were made with other editors. Objects OpenBlood2 can't create
  (unknown classes, broken positions, missing files) are left out of the map,
  so a map may lack a decoration, sound or pickup. A map whose geometry can't be
  read is refused when it starts.
- A bot match on a large map for the first time can take up to about a minute
  before the bots move, while their navigation graph is built. It is cached for
  later games.

**The 2014 megapack.** `B2_MEGAPACK2014.REZ` (76 maps, made for Nightmares) is a
large collection of community maps. 72 of them play, bots included. The other
four don't (`bb_badstreets`, `bb_roadhouse` and `bb_hang'em high2` can't be read,
and `bb_polygontastic` has no usable spawn point). [rezfilter](https://github.com/vsmital/rezfilter)
(Python 3) writes a copy of the pack without them:

```sh
python rezfilter.py B2_MEGAPACK2014.REZ B2_MEGAPACK2014_PLAYABLE.REZ "worlds/multi/bb_badstreets.dat" "worlds/multi/bb_roadhouse.dat" "worlds/multi/bb_hang'em high2.dat" "worlds/multi/bb_polygontastic.dat"
```

Then use `B2_MEGAPACK2014_PLAYABLE.REZ` as the mod instead of the original, and
give the same file to everyone who joins.

Releases are pre-releases tagged `v<upstream version>-bots.<n>`. Each release lists
its changes; full multiplayer qualification is still in progress upstream. See
[setup and controls](Documentation/getting_started.md) for hosting, joining,
ports, Team/CTF rules and controls.

## Build

Install CMake 3.28+, Ninja, Git, a C++20 compiler and the SDL platform
development packages; on Linux, also the OpenSSL development files. On Windows,
use an x64 Visual Studio developer shell. With a non-English Visual Studio,
install its English language pack and set `VSLANG=1033` before the first
configure, or Ninja misses header changes (see
[testing](Documentation/testing.md#non-english-msvc-and-ninja)). The first
configure downloads pinned dependencies.

```sh
cmake --preset dev
cmake --build --preset dev --parallel
./build/dev/blood2
```

The presets are:
- `release`: optimized, without the inspector.
- `debug`: for debugging.
- `server`: the dedicated server only.

The bot tests need your retail data (`BLOOD2_TEST_DATA_DIR`); see
[testing](Documentation/testing.md). Pushing a `v<version>-bots.<n>` tag builds
every platform and publishes the release ([CI builds](Documentation/ci_builds.md)).

## Contributing and license

Read [AGENTS.md](AGENTS.md) and [contributing](Documentation/contributing.md).
Reuse original rules, record adaptations, test behaviour and keep commercial assets
external. Changes that work for the whole game are offered back upstream.
AI-assisted changes require the same review and verification.

Original contributions use the [Apache License 2.0](LICENSE) (see
[NOTICE](NOTICE)); imported material keeps its own notices. See
[provenance](Documentation/implementation/provenance.md).

OpenBlood2 is an independent, unofficial project and is not affiliated with or
endorsed by the rights holders of *Blood II: The Chosen*. No commercial game assets
are included; playing the full game requires your own legal copy, and third-party
distributions ("repacks") bundling commercial assets are not authorized, endorsed
or supported.
