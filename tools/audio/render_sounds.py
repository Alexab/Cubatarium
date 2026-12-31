"""Author Cubatarium's procedural Foley and animal calls (Python, NumPy, SciPy).

No recordings or third-party models are used by this synthesizer. Output is
mono PCM at 22050 Hz. The older local recordings are separate, see README.md.
"""

import argparse
from concurrent.futures import ProcessPoolExecutor
import hashlib
from pathlib import Path
import json
import os
import wave
import numpy as np
from scipy import signal

RATE = 22050
TAU = np.pi * 2
ROOT = Path(__file__).resolve().parents[2]
AUDIO = ROOT / "content/audio"


def time(seconds):
    return np.arange(max(1, round(seconds * RATE))) / RATE


def unit(x):
    return x / max(np.std(x), 1e-8)


def band(x, lo, hi):
    return unit(
        signal.sosfilt(
            signal.butter(2, (lo, hi), btype="bandpass", fs=RATE, output="sos"), x
        )
    )


def noise(t, rng, lo, hi):
    return band(rng.standard_normal(len(t)), lo, hi)


def curve(t, values):
    return np.interp(t, np.linspace(0, t[-1], len(values)), values)


def window(t, attack=0.006, release=0.025):
    return np.clip(t / attack, 0, 1) * np.clip((t[-1] - t) / release, 0, 1)


def add(track, start, data):
    begin = int(start * RATE)
    dest = track[begin : begin + len(data)]
    dest += data[: len(dest)]


# Resonant modes, contact noise band, ringing time. The same material is
# struck, placed or broken with different impulses and fragment patterns.
SURFACES = {
    "stone": ([128, 246, 641, 1385], 220, 3600, 0.029),
    "metal": ([372, 723, 1214, 1927, 3210], 350, 5400, 0.143),
    "wood": ([154, 292, 488, 943], 220, 2250, 0.041),
    "glass": ([891, 1612, 2491, 4382, 5540], 900, 8100, 0.108),
    "ceramic": ([467, 1221, 1675, 2700], 530, 6150, 0.071),
    "cloth": ([], 350, 3900, 0.058),
    "soil": ([], 130, 1300, 0.033),
    "sand": ([], 510, 6100, 0.063),
    "snow": ([], 310, 2350, 0.093),
    "gravel": ([226, 523], 201, 5190, 0.034),
    "leaf": ([], 1010, 7300, 0.046),
    "grass": ([], 610, 4200, 0.039),
    "ice": ([570, 1198, 1510], 300, 7410, 0.081),
    "soft": ([], 178, 2150, 0.039),
}


def impact(material, action, rng):
    modes, lo, hi, decay = SURFACES[material]
    broken = action in ("dug", "break")
    hard = material in ("metal", "glass", "ice", "ceramic")
    step = action == "footstep"
    t = time(0.64 if broken else 0.32)
    x = np.zeros_like(t)
    pitch = rng.uniform(0.87, 1.14) * dict(
        place=0.76, footstep=0.62, dig=1.18, **{"break": 1.45}
    ).get(action, 1.0)
    # Low, short body impulse. No ringing for earth, cloth or leaves.
    f = rng.uniform(73, 119) * pitch
    x += (
        (1.55 if action == "place" or step else 0.7)
        * (
            np.sin(TAU * f * t * (1.55 - 0.48 * np.minimum(1, t / 0.052)))
            + 0.7 * noise(t, rng, 65, 260)
        )
        * np.exp(-t / 0.038)
    )
    if not modes:
        x *= 0.53 if step else 0.25
        # A soft surface gives progressively under pressure.
        x += (
            0.66
            * noise(t, rng, lo, hi)
            * curve(t, [0, 0.76, 1, 0.6, 0.21, 0.08, 0, 0, 0]) ** 1.7
        )
    fragments = (14 if hard else 9) if broken else (4 if not modes else 2)
    for i in range(fragments):
        s = 0 if i == 0 else rng.uniform(0.013, 0.36 if broken else 0.10)
        u = time(min(0.36, 5 * decay))
        k = (
            (1 if modes else 0.31)
            if not i
            else rng.uniform(0.19, 0.62) * np.exp(-2 * s)
        )
        grain = noise(u, rng, lo, hi) * np.exp(-u / (decay * (0.24 if hard else 0.87)))
        if modes:
            detune = pitch * (1 if not i else rng.uniform(0.74, 1.57))
            for j, hz in enumerate(modes):
                freq = min(9200, hz * detune)
                grain += (
                    0.86
                    / (1 + 0.24 * j)
                    * np.sin(TAU * freq * u)
                    * np.exp(-u * (1 + j * 0.21) / decay)
                )
        add(x, s, grain * k * window(u, 0.0005, 0.015))
    if broken and material in ("wood", "cloth", "ice"):
        x += (
            0.58
            * noise(t, rng, 730, 5100)
            * curve(t, [0, 1, 0.1, 0.4, 0, 0, 0])
            * (0.55 + 0.45 * np.sin(TAU * (42 + 95 * t) * t))
        )
    if action == "break":
        add(x, 0.14, 0.67 * impact(material, "dig", rng))
    return x * window(t, 0.001, 0.04)


def water(name, rng):
    bottom = name == "water.bottom"
    gulp = name == "drink.water"
    t = time(0.66 if gulp else 0.54 if bottom else 0.47)
    wavelet = curve(t, [0, 0.5, 1, 0.5, 0.18, 0.27, 0, 0]) ** 1.5
    x = noise(t, rng, 75, 465 if bottom else 890) * wavelet
    if not bottom:
        x += noise(t, rng, 1250, 5600) * 0.24 * wavelet
    for _ in range(7 if bottom else 19):
        u = time(rng.uniform(0.028, 0.102))
        freq = rng.uniform(270, 790) if bottom else rng.uniform(290, 1800)
        if gulp:
            freq *= 0.48
        y = np.sin(TAU * freq * u * (1 + u * 3.1)) * np.exp(-u / 0.024)
        add(
            x,
            rng.uniform(0.02, t[-1] * 0.83),
            y
            * window(u, 0.001, 0.01)
            * rng.uniform(0.24, 1.08)
            * (1 if bottom or gulp else 0.24),
        )
    if gulp:
        x += 0.76 * noise(t, rng, 150, 360) * curve(t, [0, 0.9, 0.03, 0, 1, 0.12, 0])
    if name == "water.wade":
        add(x, 0.01, 0.58 * impact("soil", "footstep", rng))
    return x * window(t)


# Species: excitation, characteristic pitch, resonances, syllable envelope.
# Explicitly quiet species have movement but no unsolicited calls.
CALLS = {
    "badger": ("growl", 143, 550, 1210, 2),
    "bunny": ("peep", 902, 1540, 3060, 2),
    "chicken": ("cluck", 490, 840, 1640, 4),
    "cow": ("low", 108, 365, 863, 1),
    "crab": ("click", 1120, 1640, 3810, 4),
    "dirt_monster": ("grit", 68, 207, 629, 3),
    "dolphin": ("whistle", 1630, 3100, 5000, 3),
    "dungeon_master": ("roar", 58, 405, 754, 1),
    "fire_spirit": ("air", 370, 1100, 2940, 2),
    "fox": ("bark", 534, 1190, 2480, 3),
    "golem": ("grit", 51, 140, 432, 2),
    "hedgehog": ("snort", 390, 1010, 2010, 3),
    "hermitcrab": ("click", 680, 1210, 2940, 2),
    "kitten": ("mew", 582, 930, 1870, 1),
    "land_guard": ("roar", 89, 447, 1261, 2),
    "lava_flan": ("bubble", 115, 380, 812, 3),
    "lobster": ("click", 310, 750, 1280, 3),
    "manatee": ("whistle", 610, 812, 1690, 1),
    "mese_monster": ("crystal", 320, 890, 2510, 3),
    "oerkki": ("air", 158, 440, 1070, 1),
    "ogre": ("growl", 74, 314, 689, 1),
    "orc": ("bark", 122, 490, 1380, 2),
    "owl": ("hoot", 396, 809, 1380, 2),
    "panda": ("low", 172, 441, 1350, 2),
    "penguin": ("cluck", 366, 591, 1515, 2),
    "pig": ("snort", 171, 511, 985, 3),
    "puffin": ("cluck", 292, 773, 1372, 3),
    "rat": ("peep", 1920, 2680, 3790, 3),
    "sand_monster": ("air", 101, 347, 1910, 3),
    "seal": ("bark", 285, 583, 1114, 2),
    "sheep": ("bleat", 264, 602, 1554, 1),
    "skeleton": ("click", 445, 811, 1540, 5),
    "spider": ("air", 765, 1310, 3313, 3),
    "stone_monster": ("grit", 74, 255, 719, 1),
    "tortoise": ("snort", 212, 391, 763, 1),
    "tree_monster": ("wood", 132, 303, 753, 3),
    "treeman": ("wood", 86, 229, 417, 2),
    "warthog": ("snort", 135, 411, 861, 2),
    "water_dragon": ("roar", 117, 341, 1050, 1),
    "whale": ("whistle", 156, 348, 614, 2),
    "wolf": ("howl", 345, 701, 1352, 1),
    "zombie": ("low", 88, 461, 1006, 2),
    "bee": ("buzz", 241, 714, 1203, 2),
    "wasp": ("buzz", 325, 919, 1545, 3),
    "shark": ("water", 88, 460, 1200, 1),
    "stingray": ("water", 220, 471, 940, 2),
    "seahorse": ("click", 1270, 1600, 2850, 1),
    "trout": ("water", 611, 1179, 2500, 2),
    "squid": ("bubble", 302, 713, 1530, 3),
    "octopus": ("bubble", 176, 500, 1040, 2),
    "butterfly": ("air", 930, 2140, 4960, 2),
}
QUIET = {
    "shark",
    "trout",
    "stingray",
    "squid",
    "octopus",
    "seahorse",
    "butterfly",
    "bee",
    "wasp",
}


def voice(species, mood, rng):
    kind, hz, f1, f2, count = CALLS[species]
    span = dict(idle=0.92, alert=0.57, attack=0.45, hurt=0.32, death=0.91)[mood]
    if mood in ("death", "hurt"):
        count = 1
    if kind == "howl" and mood == "idle":
        span = 2.45
    if species == "whale":
        span *= 1.8
    if kind in ("peep", "click", "snort", "bark"):
        span *= 0.64
    span *= rng.uniform(0.81, 1.16)
    sample = np.zeros_like(time(span))
    for j in range(count):
        duration = span / count * rng.uniform(0.63, 0.98)
        t = time(duration)
        if kind in ("click", "grit", "crystal", "wood"):
            mat = dict(click="ceramic", grit="stone", crystal="glass", wood="wood")[
                kind
            ]
            sound = impact(mat, "dig", rng)
            call = signal.resample(sound, len(t)) * window(t, 0.001, 0.015)
            call += np.sin(TAU * f1 * t) * np.exp(-t / 0.042) * 0.34
        elif kind in ("bubble", "water"):
            sound = water("water.bottom" if kind == "bubble" else "water.swim", rng)
            call = signal.resample(sound, len(t)) * window(t, 0.004, 0.014)
        else:
            bend = {
                "idle": [0.86, 1.02, 1.1, 0.94, 0.79],
                "alert": [0.91, 1.26, 1.5, 1.21, 0.97],
                "attack": [0.74, 0.81, 0.65, 0.49, 0.42],
                "hurt": [1.25, 1.72, 1.28, 1.09, 0.79],
                "death": [1.02, 0.92, 0.78, 0.56, 0.34],
            }[mood]
            if kind == "howl" and mood == "idle":
                bend = [
                    0.62,
                    0.86,
                    1.08,
                    1.18,
                    1.16,
                    1.13,
                    1.05,
                    1.08,
                    1.03,
                    0.96,
                    0.8,
                    0.68,
                ]
            if kind == "hoot" and mood == "idle":
                bend = [0.92, 1.03, 1.01, 1, 0.93]
            if kind == "whistle":
                bend = [0.70, 1.17, 1.65, 1.04, 0.81] if mood == "idle" else bend
            if kind == "mew" and mood == "idle":
                bend = [0.63, 0.88, 1.24, 0.84, 0.59]
            if kind == "howl" and mood in ("alert", "attack"):
                kind = "growl"
                hz = 131
            freq = hz * rng.uniform(0.89, 1.1) * curve(t, bend)
            freq *= (
                1
                + 0.023 * np.sin(TAU * rng.uniform(4, 9) * t)
                + curve(t, rng.normal(0, 0.026, 17))
            )
            phase = np.cumsum(freq) * (TAU / RATE)
            pure = kind in ("whistle", "hoot", "howl", "peep")
            rough = (
                kind in ("growl", "roar", "bark", "snort", "air") or mood == "attack"
            )
            if rough:
                phase += 0.36 * noise(t, rng, 30, 138)
            glottis = np.sin(phase)
            for k in range(2, min(32, int(7600 / (hz * 1.6)))):
                glottis += np.sin(k * phase) / (k ** (2.4 if pure else 0.95))
            tonal = (
                glottis
                if pure
                else (
                    0.34 * glottis
                    + 0.65 * band(glottis, 0.82 * f1, 1.13 * f1)
                    + 0.27 * band(glottis, 0.86 * f2, 1.1 * f2)
                )
            )
            breath = noise(t, rng, f1 * 0.52, f2 * 1.4)
            if kind == "air":
                tonal *= 0.14
            call = tonal + breath * (0.54 if rough else 0.035 if pure else 0.12)
            if kind == "howl":
                call += (
                    0.32
                    * np.sin(phase * 2)
                    * curve(t, [0.8, 0.4, 0.18, 0.1, 0.4, 0.61])
                )
                call += 0.12 * breath * curve(t, [1, 0.2, 0.11, 0.21, 0.6, 1])
                call *= curve(t, [0, 0.9, 1, 0.75, 0.68, 0.59, 0.22, 0])
            if kind == "bleat":
                call *= 0.67 + 0.33 * np.sin(TAU * 12 * t)
            if rough:
                call *= 0.73 + 0.27 * np.sin(TAU * 31 * t)
            if kind in ("cluck", "bark", "snort"):
                call *= np.exp(-t * 3 / duration)
            call *= window(t, min(0.058, duration * 0.18), duration * 0.38) * curve(
                t, [0.6, 1, 0.82, 0.90, 0.41]
            )
        add(sample, j * span / count, call * window(t, 0.002, 0.011))
    return sample


def motion(name, rng):
    t = time(0.48)
    if name in ("bee", "wasp"):
        freq = (228 if name == "bee" else 317) * rng.uniform(0.91, 1.08)
        phase = (
            np.cumsum(
                freq
                * (1 + 0.043 * np.sin(TAU * 8 * t) + curve(t, rng.normal(0, 0.026, 11)))
            )
            * TAU
            / RATE
        )
        x = np.sin(phase) + 0.69 * np.sin(phase * 2) + 0.32 * np.sin(phase * 3)
        x += noise(t, rng, 280, 1300) * 0.24
        return x * window(t, 0.042, 0.065) * (0.75 + 0.25 * np.sin(t * TAU * 13))
    flutter = name == "wings"
    x = noise(t, rng, 94 if flutter else 420, 1550 if flutter else 5100)
    x *= curve(
        t, [0, 1, 0.6, 0.07, 0.45, 0.21, 0] if flutter else [0, 0.5, 1, 0.37, 0.11, 0]
    )
    x += 0.25 * noise(t, rng, 1200, 6200) * curve(t, [0, 0.64, 0.26, 0.45, 0.02, 0])
    return x * window(t)


# Filtered air, leaf textures and gusts. Overlap the end with the beginning
# before encoding so each sampled loop is a circle with no amplitude dip.
BEDS = {
    "meadow": (170, 720, 2440),
    "alpine": (68, 325, 1130),
    "steppe": (117, 1340, 3800),
    "snow": (74, 325, 5900),
    "storm": (42, 182, 1630),
    "deep": (41, 104, 803),
    "dripstone": (82, 211, 1080),
    "lush": (135, 710, 1540),
    "forest": (230, 1360, 3630),
    "dune": (196, 803, 4820),
    "tundra": (74, 421, 1401),
    "scrub": (285, 1940, 4173),
    "underwater": (38, 170, 620),
    "water": (320, 1250, 4200),
    "lava": (36, 120, 480),
    "fire": (95, 420, 2100),
}


def texture(key, x, t, rng):
    """Bubbles and crackle over the steady part of a point source or a dive."""
    if key == "fire":
        for i in range(150):
            u = time(0.063)
            pop = noise(u, rng, 670, 5300) * np.exp(-u * rng.uniform(76, 295))
            add(x, rng.uniform(0, t[-1]), pop * rng.uniform(0.1, 1.3))
        return
    count, lo, hi, level = {
        "underwater": (55, 140, 420, 0.5),
        "water": (170, 480, 1500, 0.35),
        "lava": (60, 52, 170, 1.4),
    }[key]
    for i in range(count):
        u = time(rng.uniform(0.05, 0.16) * (2.2 if key == "lava" else 1))
        hz = rng.uniform(lo, hi) * curve(u, [0.8, 1, 1.45])
        bubble = np.sin(TAU * np.cumsum(hz) / RATE) * window(u, 0.008, len(u) / RATE * 0.6)
        add(x, rng.uniform(0, t[-1]), bubble * level * rng.uniform(0.2, 1))


def bed(key, rng):
    t = time(rng.uniform(14, 22))
    lo, mid, hi = BEDS[{"desert": "dune", "cave": "dripstone"}.get(key, key)]
    base = noise(t, rng, lo, mid)
    # A stream or a fire has no gusts. Only its fine texture varies.
    steady = key in ("water", "lava", "fire", "underwater")
    gust = curve(t, rng.uniform(0.8 if steady else 0.25, 1, 16))
    x = base * gust
    x += noise(t, rng, mid, hi) * curve(t, rng.uniform(0.06, 0.47, 36)) * gust
    if steady:
        texture(key, x, t, rng)
    elif key in ("meadow", "scrub", "forest", "steppe", "lush"):
        for i in range(90):
            u = time(rng.uniform(0.08, 0.51))
            tuft = noise(u, rng, 1640, 6900) * window(u, 0.04, 0.16)
            add(x, rng.uniform(0, t[-1]), tuft * rng.uniform(0.016, 0.16))
    else:
        x += (
            noise(t, rng, mid * 0.83, mid * 1.04)
            * 0.23
            * curve(t, rng.uniform(0.1, 0.94, 9))
        )
    n = RATE
    phase = np.linspace(0, np.pi / 2, n)
    x[:n] = np.sin(phase) * x[:n] + np.cos(phase) * x[-n:]
    return x[:-n]


def detail(key, rng):
    if key == "thunder":
        t = time(5.2)
        x = noise(t, rng, 39, 187) * curve(
            t, [0, 1, 0.1, 0.76, 0.61, 0.16, 0.34, 0.15, 0.13, 0.06, 0]
        )
        x += noise(t, rng, 126, 2870) * np.exp(-t * 6.8) * 0.8
        return x * window(t, 0.016, 0.65)
    if key in ("gull", "owl", "lark", "chirp", "eagle", "frog", "cicada"):
        hz, n, seconds = {
            "gull": (860, 3, 1.67),
            "owl": (405, 2, 1.52),
            "lark": (2550, 7, 1.1),
            "chirp": (3110, 3, 0.83),
            "eagle": (1640, 1, 1.45),
            "frog": (225, 3, 1.2),
            "cicada": (3900, 9, 1.25),
        }[key]
        t = time(seconds)
        x = np.zeros_like(t)
        for i in range(n):
            u = time(seconds / n * rng.uniform(0.41, 0.84))
            shape = [0.93, 1.07, 1.01, 0.92] if key == "owl" else [1, 1.24, 0.91, 0.72]
            phase = (
                TAU * np.cumsum(hz * curve(u, shape) * rng.uniform(0.83, 1.18)) / RATE
            )
            y = (
                np.sin(phase)
                + 0.24 * np.sin(phase * 2)
                + 0.14 * noise(u, rng, hz * 0.7, hz * 1.6)
            )
            if key in ("frog", "cicada"):
                y *= np.sin(64 * TAU * u)
            add(x, i * seconds / n, y * window(u, 0.012, len(u) / RATE * 0.36))
        return x
    if key in ("talus", "twig", "frost", "pebbles"):
        mat = {"talus": "stone", "twig": "wood", "frost": "ice", "pebbles": "gravel"}[
            key
        ]
        t = time(1.41)
        x = np.zeros_like(t)
        for i in range(6):
            add(
                x, rng.uniform(0.01, 1), impact(mat, "dig", rng) * rng.uniform(0.1, 0.9)
            )
        return x
    lo, hi = {
        "gust": (81, 540),
        "sift": (1100, 5700),
        "rustle": (580, 4500),
        "howl": (411, 521),
        "rumble": (57, 147),
        "spray": (482, 1840),
    }[key]
    t = time(rng.uniform(1.3, 2.7))
    return (
        noise(t, rng, lo, hi) * curve(t, [0, 0.24, 0.8, 1, 0.35, 0.48, 0.06, 0]) ** 1.7
    )


def accessory(group, key, rng):
    if group == "ui":
        t = time(0.18)
        hz = (495, 735) if key == "open" else (730, 400)
        return (
            0.36 * noise(t, rng, 320, 2130) * np.exp(-t * 45)
            + np.sin(TAU * hz[0] * t) * np.exp(-t * 44)
            + np.sin(TAU * hz[1] * t) * curve(t, [0, 0.3, 1, 0.31, 0.08, 0, 0]) * 0.65
        )
    if key == "torch":
        t = time(1.46)
        x = noise(t, rng, 135, 2050) * 0.05
        for i in range(13):
            u = time(0.063)
            add(
                x,
                rng.uniform(0, 1.37),
                noise(u, rng, 670, 5300)
                * np.exp(-u * rng.uniform(76, 295))
                * rng.uniform(0.06, 0.68),
            )
        return x
    t = time(0.46)
    x = noise(t, rng, 140, 2250) * curve(t, [0, 0.5, 0.75, 0.31, 0.86, 0.46, 0.17, 0])
    for i in range(3):
        at = 0.025 + i * 0.079
        add(
            x,
            at if group == "unequip" else 0.23 + at * 0.7,
            impact("metal", "dig", rng) * 0.46,
        )
    if group == "unequip":
        add(x, 0.22, impact("cloth", "place", rng) * 0.67)
    return x


def render(name, index):
    rng = np.random.default_rng(
        int.from_bytes(hashlib.sha256(f"{name}/{index}".encode()).digest()[:8], "big")
    )
    parts = name.split(".")
    group, key = parts[:2]
    loop = parts[-1] == "loop"
    if group in ("equip", "unequip", "ui") or key == "torch":
        x = accessory(group, key, rng)
    elif group == "voice":
        x = voice(key, parts[2], rng)
    elif group in ("water", "drink"):
        x = water(name, rng)
    elif group == "footstep" and key in ("barefoot", "paws"):
        x = impact("soil" if key == "paws" else "soft", group, rng)
        x += 0.43 * impact("leaf" if key == "paws" else "cloth", group, rng)
    elif group == "motion":
        x = motion(key, rng)
    elif loop:
        x = bed(key, rng)
    elif group == "ambient":
        x = detail(key, rng)
    elif name == "craft.item":
        x = np.zeros(round(0.62 * RATE))
        for i, mat in enumerate(("wood", "metal", "wood")):
            add(x, 0.01 + i * 0.17, impact(mat, "dig", rng) * rng.uniform(0.5, 0.9))
    elif name == "impact.arrow":
        x = impact("wood", "dig", rng)
        t = time(len(x) / RATE)
        x += 0.4 * np.sin(TAU * rng.uniform(118, 162) * t) * np.exp(-t * 19)
    else:
        x = impact(key, group, rng)
    x = x - x.mean()
    if not loop:
        x *= window(time(len(x) / RATE), 0.001, 0.012)
    peak = 0.59 if group not in ("ambient", "voice") else 0.48
    rms = {
        "ambient.forest.loop": 0.0066,
        "ambient.cave.loop": 0.011,
        "ambient.torch.crackle": 0.023,
        "equip.armor": 0.051,
        "unequip.armor": 0.051,
        "ui.open": 0.064,
        "ui.close": 0.064,
        "footstep.grass": 0.046,
        "footstep.paws": 0.068,
        "footstep.barefoot": 0.068,
    }.get(name, 0.081 if loop else 0.103)
    x *= min(peak / max(abs(x).max(), 1e-8), rms / max(x.std(), 1e-8))
    return np.round(x * 32767).astype("<i2")


def write(job):
    name, index, path = job
    data = render(name, index)
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), "wb") as w:
        w.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
        w.writeframes(data.tobytes())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path, help="Output sounds folder")
    parser.add_argument("--only", nargs="+", metavar="SET", help="Render these sets")
    parser.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) // 2))
    args = parser.parse_args()
    manifest = json.loads((AUDIO / "sounds.json").read_text(encoding="utf-8"))
    sets = {s["name"]: s["files"] for s in manifest["sets"]}
    unknown = set(args.only or ()) - set(sets)
    if unknown:
        parser.error(f"unknown sets: {sorted(unknown)}")
    # The seed depends only on the set and variant, so the order is free.
    jobs = [
        (name, i, args.destination / rel)
        for name, files in sets.items()
        if not args.only or name in args.only
        for i, rel in enumerate(files)
        if rel.startswith("original/")
    ]
    # Starting a worker costs more than rendering a few short clips.
    workers = max(1, min(args.jobs, -(-len(jobs) // 8)))
    with ProcessPoolExecutor(workers) as pool:
        list(pool.map(write, jobs, chunksize=8))
    print(f"Rendered {len(jobs)} original WAV files")


if __name__ == "__main__":
    main()
