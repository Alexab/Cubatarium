# Audio content manifests

This folder holds the **committed** audio manifests. The actual sound files
live in `bin/audio/` (gitignored) and are installed locally:

- `bin/audio/sounds/<set folders>/*.wav|mp3|flac` — CC0 SFX packs (footsteps,
  dig, UI, hits, nature loops).
- `bin/audio/music/*.mp3` — user-supplied music (Ragnarok Online OST picks).
  **Never commit these files** (Gravity copyright).

Missing files are warned once at startup and stay silent — the game runs
fine without any audio files installed.

## Sound pack and authoring

The runtime uses the paths declared in `sounds.json`. The clips are pinned in
`packaging/audio/sounds.zip` (Git LFS) with the SHA-256 of each file in
`packaging/audio/manifest.json`. The archive stays outside `content/` because
that tree is copied into every build.

```powershell
git lfs pull --include "packaging/audio/sounds.zip"
python -B tools/audio/sound_pack.py --install
```

Installation keeps a local clip that differs from the pack unless `--replace`
is given. G0 verifies the archive, and `stage.py` refuses to assemble an
installer when a declared clip is missing or changed. After adding a set,
render or record its files, then pin the result with
`sound_pack.py --build bin/audio/sounds`. No user playlist is needed.

A loop with a non-zero `distance` is a positional emitter in the world
(`world.water`, `world.lava`, `world.fire`). Other loops are ambience beds.

| Path under sounds | Source and processing |
|---|---|
| `original/` | Cubatarium procedural synthesis, deterministic per set and variant in `tools/audio/render_sounds.py`. No sampled or third-party models. Covered by the repository license. |
| `field/` | Freesound CC0 1.0 calls. See [sources.json](sources.json) for each author, original page, source hash and cut times. Mono, band-pass, amplitude envelope and levelling. The two kitten variants use the same call with different tuning and contour. |
| `leveled/` | Level-adjusted recordings from the legacy CC0 library below. Strip the first directory to find the source file. |
| Other WAV paths | Unmodified legacy CC0 recordings or locally synthesized loops from that library. |

For local authoring use Python with NumPy, SciPy and SoundFile. The
recording step reads the old pack from `--legacy` or from the destination.
It leaves the originals in place. The six CC0 downloads require an explicit
flag. A populated `--cache` works offline. A changed input digest fails the
recording step. Keep the legacy sources separate from distribution archives.

```powershell
python -B tools/audio/render_sounds.py bin/audio/sounds   # --only SET for a few
python -B tools/audio/prepare_recordings.py bin/audio/sounds --download
python -B tools/audio/audit_pack.py bin/audio/sounds --report build/audio-pack.json
```

The audit checks every WAV, rejects duplicate decoded audio, checks
the shipped creature and biome lists, and writes the resolved block map.
Exact names precede prefixes and mining groups. Water, lava, fire and the
flowing variants have no solid impact. Water movement has separate events.
`caves` is a fallback family alongside the 17 default biome ids.

## Windows Release verification

Run the following from the root with a configured Release build. Use fresh
directories for captures. The optional sound bank arguments exercise the
installed manifest, the real mixer and a scripted sequence. The regular
CTest run needs no installed recordings.

```powershell
cmake --build build/desktop-msvc --config Release --target audio_sound_bank_test audio_motion_test audio_ambience_test --parallel 8
build/desktop-msvc/Release/audio_sound_bank_test.exe bin/audio/sounds build/audio-scene
python -B tools/audio/audit_pack.py bin/audio/sounds --route build/audio-scene --report build/scene.json
```

For a game recording use `tools/flight_sim_run.py --audio-check <new-dir>`
with a disposable world. This enables normal shutdown and the offline
stereo game mix at 44.1 kHz. Music stays muted. A flight without this flag
keeps all audio disabled. The runner restores the original audio settings.
Never include a player's worlds, logs or personal music in the sound pack.

`events.tsv` contains time, entity, subject, event kind, material id, set,
file, bus (0 music, 1 ambience, 2 SFX, 3 UI), relative gain and pitch
before jitter. Rows with `start`, `level` or `detail` describe the ambient
mixer, and `emitter` a positional loop. The last row contains `end`, stereo frames, absolute peak,
queue overflows and capture errors. Check the matching `mix.wav` for
timbre, perceived transitions and balance. A different PCM hash alone does
not establish perceptual variety.

## Levels

Loudness is set by the `gain` of each set, not by the volume sliders.
`python -B tools/audio/levels.py` prints the A-weighted level of every set and
its target, and `--apply` rewrites the gains after clips were added or
replaced. The targets per group are at the top of the script. Music is brought
down to a background by `gain` in `music_manifest.json`.

## Legacy source library (2026-11-13)

`third_party/asset_cache/audio-sources/install_sounds.py` (local, gitignored
workspace) downloads the packs below, converts to 44.1 kHz PCM wav, slices
multi-step takes into individual footfalls by transient peaks, synthesizes
the two wind loops, and lays everything out per `sounds.json`. It predates the new manifest.

| Set family | Source (all CC0 unless noted) |
|---|---|
| footstep grass/snow/wood, paws, barefoot, dig/place impacts | Kenney Impact Sounds (kenney.nl) |
| footstep stone | Fantozzi's Footsteps (OGA, qubodup) |
| footstep sand | synthesized for this project as dry grains (2026-12-23), no external license |
| footstep snow/gravel | 42 Snow and Gravel Footsteps (OGA, qubodup) |
| footstep wood/leaf/gravel, dig soft/wood | Different steps... (OGA, TinyWorlds) |
| footstep hooves | Horse gallop on different surfaces (OGA; only the CC0 tracks clicky/grass/ground/muffled) |
| melee swing, ranged shot | Swishes Sound Pack (OGA, artisticdude) |
| melee hit, dug stone/soft | 100 CC0 SFX (OGA, rubberduck) |
| creature hurt/death, eat | 80 CC0 Creature SFX (OGA, rubberduck) |
| pickup, equip, ui open/close | Kenney RPG Audio (kenney.nl) |
| ui click | Kenney UI Audio (kenney.nl) |
| splash | 40 CC0 water/splash/slime SFX (OGA, rubberduck) |
| ocean loop | Calm ocean waves (Freesound, SamsterBirdies, CC0) |
| forest loop | Ambiance_Wind_Forest_Calm_Loop_Stereo (Freesound, Nox_Sound, CC0) |
| bird stingers | Ambient Bird Sounds (OGA, isaiah658) |
| crickets stingers | Cricket sounds (OGA, syncopika) |
| cave loop, drip stingers | Dripping water loop (OGA, qubodup) |
| rain loop | Rain (loopable) (OGA, ylmir) |
| torch crackle | Fire Crackling (OGA, AntumDeluge) |
| wind/desert loops | synthesized by install_sounds.py (no external license) |

The forest and ocean loops in `bin/audio/sounds/` are those CC0 recordings
converted to 44.1 kHz 16-bit PCM. Bird one-shots stay separate from the
forest bed.

## Music (RO OST selection)

Download from https://downloads.khinsider.com/game-soundtracks/album/ragnarok-online-original-soundtrack
(per-track MP3 links are free; bulk download needs a free account) and place
these files in `bin/audio/music/`:

- overworld: `1-08 Theme of Prontera.mp3`, `1-14 Theme of Payon.mp3`,
  `2-04 Be Nice'n Easy.mp3`, `2-05 One Step Closer.mp3`,
  `2-16 Morning Gloomy.mp3`, `2-02 Dreamer's Dream.mp3`
- travel: `1-23 Travel.mp3`, `1-25 Plateau.mp3`, `2-06 Brassy Road.mp3`,
  `2-01 Everlasting Wanderers.mp3`, `1-12 Streamside.mp3`
- forest: `1-03 Peaceful Forest.mp3`
- desert: `1-24 Desert.mp3`, `1-11 Theme of Morroc.mp3`
- caves: `1-19 Under the ground.mp3`, `1-16 Labyrinth.mp3`
- night: `1-07 Wind of Tragedy.mp3`, `2-14 Fear....mp3`

Playlists are mapped to contexts in `music_manifest.json`. A downloaded
file matches its manifest entry when the letters and digits agree, so
khinsider names like `1-08. Theme of Prontera.mp3` satisfy
`1-08 Theme of Prontera.mp3`. Files that match nothing are added only to
the overworld playlist.

Music and biome ambience are separate. A forest, desert or cave context
with none of its own files leaves the music bus silent; the biome loop
keeps playing. `night` replaces the music playlist only when those files
exist and it is night. `overworld` plays in the menu and in biomes without
their own key.
