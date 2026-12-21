"""Verify the installed Cubatarium sound pack and optional offline route."""

import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import subprocess
import numpy as np
import soundfile as sf

ROOT = Path(__file__).resolve().parents[2]


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def require(ok, detail):
    if not ok:
        raise ValueError(detail)


def coverage(sets, bindings):
    mats = bindings["surface_materials"]
    blocks = {}
    prefixes = {}
    for key, m in mats.items():
        for name in m["blocks"]:
            require(name not in blocks, name)
            blocks[name] = key
        for prefix in m.get("prefixes", []):
            require(prefix not in prefixes, prefix)
            prefixes[prefix] = key
        for action in ("dig", "dug", "place", "footstep"):
            s = m[action + "_set"]
            if key == "fluid":
                require(not s, s)
            else:
                require(s == action + "." + key and s in sets, s)
    # Only tracked packs ship. A developer may keep others next to them.
    tracked = subprocess.check_output(
        ["git", "ls-files", "-z", "--", "resource_packs/*/blocks/*.json"], cwd=ROOT
    )
    names = {
        read(ROOT / rel)["name"] for rel in tracked.decode("utf-8").split("\0") if rel
    }
    table = {}
    for name in sorted(names):
        matches = {k for prefix, k in prefixes.items() if name.startswith(prefix)}
        require(name in blocks or len(matches) == 1, f"ambiguous/missing block: {name}")
        table[name] = blocks[name] if name in blocks else matches.pop()
    require(len(table) >= 1757, "missing block packs")
    for block, mat in (
        ("anvil", "metal"),
        ("mtg_tree", "wood"),
        ("tree_log", "wood"),
        ("mtg_dirt_with_snow", "snow"),
    ):
        require(blocks.get(block) == mat, block)
    species = bindings["species"]
    require(
        set(species)
        == {read(p)["id"] for p in (ROOT / "models/creatures").glob("*/creature.json")},
        "species mismatch",
    )
    for key, row in species.items():
        require(row["motion"] in sets or key in ("human", "bot"), key)
        if row["voice"]:
            require(row["voice"] == "voice." + key, key)
            for mood in ("idle", "attack", "hurt", "alert", "death"):
                name = row["voice"] + "." + mood
                require(name in sets or (mood == "idle" and row.get("note")), name)
        else:
            require(row.get("note"), key)
    biomes = bindings["biomes"]
    require(
        (set(biomes) - {"caves"})
        == {
            p.stem
            for p in (ROOT / "content/worldgen_packs/default/biomes").glob("*.json")
        },
        "biome mismatch",
    )
    for key, row in biomes.items():
        require(sets[row["loop_set"]].get("loop"), key)
        for period in ("day_stingers", "night_stingers"):
            require(len(set(row[period])) >= 2, key)
            for name in row[period]:
                require(
                    sets[name]["bus"] == "ambient" and not sets[name].get("loop"), name
                )
    for key in ("rain", "snow", "storm"):
        require(sets[bindings["weather"][key]]["loop"], key)
    return table


def audit(root, manifest):
    defs = read(manifest / "sounds.json")["sets"]
    sets = {s["name"]: s for s in defs}
    require(len(sets) == len(defs), "duplicate set")
    bindings = read(manifest / "material_sounds.json")
    table = coverage(sets, bindings)
    hashes = {}
    sound_info = {}
    for name, s in sets.items():
        require(s["files"], name)
        for rel in s["files"]:
            path = root / rel
            require(
                path.resolve().is_relative_to(root.resolve()) and path.is_file(), rel
            )
            samples, rate = sf.read(path, dtype="float32", always_2d=True)
            require(len(samples) > 0 and rate > 0 and np.isfinite(samples).all(), rel)
            peak = float(np.abs(samples).max())
            require(0.0001 < peak < 1, (rel, peak))
            digest = hashlib.sha256(samples.tobytes()).hexdigest()
            require(digest not in hashes, (rel, hashes.get(digest)))
            hashes[digest] = rel
            sound_info[rel] = dict(
                set=name,
                sha256=hashlib.sha256(path.read_bytes()).hexdigest(),
                rms_db=round(float(20 * np.log10(samples.std() * s["gain"])), 2),
                seconds=round(len(samples) / rate, 4),
            )
    return sets, dict(
        sets=len(sets),
        loops=sum(bool(s.get("loop")) for s in defs),
        files=len(sound_info),
        unique_pcm=len(hashes),
        species=len(bindings["species"]),
        biomes=len(set(bindings["biomes"]) - {"caves"}),
        blocks=len(table),
        silent_blocks=[k for k, v in table.items() if v == "fluid"],
        materials=dict(Counter(table.values())),
        block_map=table,
        clips=sound_info,
    )


def route(path, sets):
    rows = [line.split("\t") for line in (path / "events.tsv").read_text().splitlines()]
    end = rows[-1]
    require(end[0] == "end" and end[3:] == ["0", "0"], end)
    pcm, sr = sf.read(path / "mix.wav")
    require(len(pcm) == int(end[1]) and 0 < np.abs(pcm).max() < 1, "invalid output")
    require(np.abs(pcm[-sr // 2 :]).max() < 1e-5, "menu tail")
    played = [r for r in rows if len(r) == 10]
    for r in played:
        name = r[5]
        require(
            r[6] in sets[name]["files"]
            and int(r[7]) == ["music", "ambient", "sfx", "ui"].index(sets[name]["bus"]),
            r,
        )
        start = round(float(r[0]) * sr)
        require(np.max(np.abs(pcm[start : start + sr // 3])) > 0.0001, r)
    names = [r[5] for r in played]
    expected = "ui.open footstep.stone splash.water water.wade water.bottom footstep.stone water.bottom footstep.sand water.swim".split()
    for material in ("stone", "wood", "metal", "glass", "soil", "sand", "snow", "leaf"):
        expected.extend(x + "." + material for x in ("dig", "dug", "place"))
    expected += "dug.stone break.metal break.wood break.stone break.metal break.cloth footstep.paws footstep.grass footstep.paws footstep.stone voice.wolf.idle footstep.hooves footstep.grass footstep.hooves footstep.stone voice.cow.idle voice.wolf.idle motion.wings motion.bee motion.slither voice.wolf.alert voice.wolf.attack voice.wolf.hurt voice.wolf.death pickup.item ui.click eat.food drink.water equip.armor unequip.armor melee.swing melee.hit ranged.shot impact.arrow place.block craft.item splash.water ui.close".split()
    require(names == expected, names)
    require(
        all(float(played[i][8]) < 0.3 and float(played[i][9]) < 0.75 for i in [5, 7]),
        "bottom gain/pitch",
    )
    starts = [r[2] for r in rows if r[1] == "start"]
    require(
        starts.count("ambient.wind.loop") == starts.count("ambient.forest.loop") == 2,
        starts,
    )
    for k in ("rain", "storm", "snow", "deep", "meadow"):
        require("ambient." + k + ".loop" in starts, k)
    require("ambient.underwater.loop" in starts, "underwater bed")
    emitters = sorted(r[2] for r in rows if r[1] == "emitter")
    require(emitters == ["world.fire.loop", "world.lava.loop", "world.water.loop"], emitters)
    levels = [r for r in rows if r[1:3] == ["level", "ambient.forest.loop"]]
    t = float(next(r[0] for r in levels if float(r[3]) == 1)) - float(levels[0][0])
    require(abs(t - 3) < 0.15, t)
    require(any(r[1:3] == ["detail", "ambient.thunder"] for r in rows), "thunder")
    return dict(
        plays=len(played),
        duration=len(pcm) / sr,
        peak=float(end[2]),
        overflow=int(end[3]),
        forest_fade=t,
        loops=starts,
    )


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("sounds", type=Path)
    ap.add_argument("--manifest", type=Path, default=ROOT / "content/audio")
    ap.add_argument("--route", type=Path)
    ap.add_argument("--report", type=Path)
    args = ap.parse_args()
    sets, result = audit(args.sounds, args.manifest)
    if args.route:
        result["route"] = route(args.route, sets)
    if args.report:
        args.report.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print({k: v for k, v in result.items() if k not in ("block_map", "clips")})


if __name__ == "__main__":
    main()
