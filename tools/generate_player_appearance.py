"""Own block character variants, modular layers, 3D role accessories, and role presets.
Does not modify the shared creature generator or other species.
Run: python tools/generate_player_appearance.py [--output directory]
"""
from pathlib import Path
import argparse, copy, hashlib, json, struct
from PIL import Image
from creaturegen import pipeline
from creaturegen.anatomy import build_model, Bone, Cube
from creaturegen.export_bone import export_geometry
from creaturegen.surface_materials import bake_surface_atlas, surface_point
from creaturegen.provenance import source_context

ROOT = Path(__file__).resolve().parents[1]
BODIES = ('male', 'female')
HAIR = (
    'none', 'short', 'bob', 'long', 'ponytail', 'curly',
    'braid', 'mohawk', 'bun', 'side_part', 'shaggy', 'buzz',
)
COLORS = {
    'black': (35, 31, 33),
    'chestnut': (78, 46, 31),
    'brown': (113, 82, 53),
    'blond': (205, 174, 102),
    'ginger': (159, 73, 34),
}

# Each hair box occupies its own UV island in v >= 128, shared by every body/outfit/color.
BOXES = {
    'cap': ([-4.5, 32.02, -4.5], [9, 1, 9]),
    'back': ([-4.5, 27, 3.25], [9, 5, 1]),
    'fringe': ([-4.5, 29, -4.25], [5, 3, 1]),
    'side_l': ([-4.3, 26, -3], [1, 6, 7]),
    'side_r': ([3.3, 26, -3], [1, 6, 7]),
    'long_back': ([-4.5, 20, 3.25], [9, 7, 1]),
    'tail': ([-1.5, 22, 4.25], [3, 8, 3]),
    'curl_l': ([-5.25, 28, -3.5], [2, 4, 7]),
    'curl_r': ([3.25, 28, -3.5], [2, 4, 7]),
    'curl_top': ([-2.5, 33.03, -2.5], [5, 1, 5]),
    'short_l': ([-4.25, 29, -3.25], [1, 3, 7]),
    'short_r': ([3.25, 29, -3.25], [1, 3, 7]),
    # Phase 2 modular hairstyles
    'braid_l': ([-4.5, 19, 1.5], [2, 8, 2]),
    'braid_r': ([2.5, 19, 1.5], [2, 8, 2]),
    'mohawk_ridge': ([-1.5, 32.02, -4.5], [3, 3, 9]),
    'bun_back': ([-2, 27, 4.25], [4, 4, 3]),
    'side_sweep': ([-4.5, 29, -4.25], [7, 2, 1]),
    'shaggy_l': ([-5, 25, -3.5], [2, 6, 7]),
    'shaggy_r': ([3, 25, -3.5], [2, 6, 7]),
    'buzz_cap': ([-4, 32.02, -4], [8, 1, 8]),
}

SETS = {
    'none': [],
    'short': ['cap', 'back', 'fringe', 'short_l', 'short_r'],
    'bob': ['cap', 'back', 'fringe', 'side_l', 'side_r'],
    'long': ['cap', 'back', 'fringe', 'side_l', 'side_r', 'long_back'],
    'ponytail': ['cap', 'back', 'fringe', 'short_l', 'short_r', 'tail'],
    'curly': ['cap', 'back', 'fringe', 'curl_l', 'curl_r', 'curl_top'],
    'braid': ['cap', 'back', 'fringe', 'short_l', 'short_r', 'braid_l', 'braid_r'],
    'mohawk': ['mohawk_ridge', 'back'],
    'bun': ['cap', 'back', 'fringe', 'short_l', 'short_r', 'bun_back'],
    'side_part': ['cap', 'back', 'side_sweep', 'short_l', 'short_r'],
    'shaggy': ['cap', 'back', 'fringe', 'shaggy_l', 'shaggy_r'],
    'buzz': ['buzz_cap'],
}

FACE_STYLES = ('calm', 'smiling', 'stern', 'freckles', 'scar', 'aged')
FACIAL_HAIRS = ('stubble', 'mustache', 'short_beard', 'full_beard')
TOPS = ('tunic', 'shirt', 'vest', 'apron', 'brigandine', 'gambeson', 'cloak_tunic', 'robe')
BOTTOMS = ('trousers', 'breeches', 'skirt', 'reinforced')
FOOTWEARS = ('shoes', 'boots', 'heavy_boots', 'sandals')
OUTERWEARS = ('belt', 'sash', 'cloak', 'leather_apron', 'bandolier', 'shoulder_cape')


def hair_cubes():
    result = {}
    u = 1
    v = 130
    row = 0
    for name, (origin, size) in BOXES.items():
        w, h, d = size
        width = 2 * (w + d)
        height = h + d
        if u + width > 256:
            u = 1
            v += row + 2
            row = 0
        result[name] = Cube(origin, size, 'accent', (u, v), 'hair_' + name)
        u += width + 2
        row = max(row, height)
    return result


def model_for(body, style):
    m = build_model(pipeline.load_recipe('human'))
    m.texture_size = (256, 256)
    if body == 'female':
        for b in m.bones:
            for c in b.cubes:
                if b.name in ('rightArm', 'leftArm'):
                    c.size[0] = 3
                    c.origin[0] = -6.5 if b.name == 'rightArm' else 3.5
                if b.name == 'body':
                    c.origin[0] += .5
                    c.size[0] = 7
    # Articulated human v2: legs attach to pelvis, independently of torso lean.
    extra = [Bone('spine', 'waist', [0, 12, 0], [])]
    for b in m.bones:
        if b.name == 'body':
            b.parent = 'spine'
        if b.name in ('rightLeg', 'leftLeg'):
            b.parent = 'waist'
        if b.name in ('rightArm', 'leftArm', 'rightLeg', 'leftLeg'):
            arm = 'Arm' in b.name
            side = 'right' if b.name.startswith('right') else 'left'
            joint = 18 if arm else 6
            lower_name = side + ('Forearm' if arm else 'Shin')
            lower = []
            for c in b.cubes:
                bottom = c.origin[1]
                top = bottom + c.size[1]
                lo = copy.deepcopy(c)
                lo.size[1] = joint - bottom
                c.origin[1] = joint
                c.size[1] = top - joint
                lower.append(lo)
            extra.append(Bone(lower_name, b.name, [b.pivot[0], joint, 0], lower))
            end = []
            if not arm:
                for c in lower:
                    sole = copy.deepcopy(c)
                    sole.size[1] = 2
                    end.append(sole)
                    c.origin[1] = 2
                    c.size[1] -= 2
            extra.append(Bone(side + ('Hand' if arm else 'Foot'), lower_name,
                              [b.pivot[0], 12 if arm else 2, 0], end))
            width = int(lower[0].size[0]) - 1
            lower.append(Cube([lower[0].origin[0] + .5, joint - 1, -1.5],
                              [width, 2, 3], lower[0].role, (0, 0), lower[0].name))
        if b.name in ('rightItem', 'leftItem'):
            b.parent = ('right' if b.name.startswith('right') else 'left') + 'Hand'
    m.bones.extend(extra)
    # Dedicated integer UV islands preserve pixel density after segmentation.
    u = 1
    v = 65
    row = 0
    for b in m.bones:
        if b.name.endswith(('Arm', 'Forearm', 'Leg', 'Shin', 'Foot')):
            for c in b.cubes:
                w, h, d = c.size
                width = int(2 * (w + d))
                height = int(h + d)
                if u + width > 255:
                    u = 1
                    v += row + 1
                    row = 0
                c.uv = (u, v)
                u += width + 1
                row = max(row, height)
    cubes = hair_cubes()
    m.bones.append(Bone('hair', 'head', [0, 24, 0], [cubes[n] for n in SETS[style]]))
    return m


def _cube_regions(c):
    u, v = c.uv
    w, h, d = [int(k) for k in c.size]
    return {
        'west': (u, v + d, d, h),
        'north': (u + d, v + d, w, h),
        'east': (u + d + w, v + d, d, h),
        'south': (u + 2 * d + w, v + d, w, h),
        'up': (u + d, v, w, d),
        'down': (u + d + w, v, w, d),
    }


def _iter_bone_texels(m, bone_filter):
    for b in m.bones:
        if not bone_filter(b.name):
            continue
        for c in b.cubes:
            for face, (ox, oy, fw, fh) in _cube_regions(c).items():
                for j in range(fh):
                    for i in range(fw):
                        x, y, z = surface_point(c, face, (i + .5) / fw, (j + .5) / fh)
                        yield b.name, c, face, ox + i, oy + j, x, y, z


def _shade_rgba(lum, alpha=255):
    v = max(0, min(255, int(lum)))
    return (v, v, v, max(0, min(255, int(alpha))))


def paint(body, outfit, color):
    # Paint the union once; UVs of every hairstyle are a subset of this atlas.
    m = model_for(body, 'none')
    m.bones[-1].cubes = list(hair_cubes().values())
    recipe = pipeline.load_recipe('human')
    palette = pipeline.palette_for_recipe(recipe, pipeline._load_palettes())
    if outfit == 'human_adventurer':
        palette.update(body=[120, 86, 50], belly=[210, 190, 145], limb=[63, 73, 62])
    if outfit == 'human_guard':
        palette.update(body=[75, 86, 108], belly=[171, 166, 145], limb=[51, 57, 70], mark=[119, 105, 78])
    image = bake_surface_atlas(m, palette, 'traveler')
    pixels = image.load()
    for c in m.cubes():
        if c.name != 'head' and not c.name.startswith('hair_'):
            continue
        for face, (ox, oy, fw, fh) in _cube_regions(c).items():
            for j in range(fh):
                for i in range(fw):
                    x, y, z = surface_point(c, face, (i + .5) / fw, (j + .5) / fh)
                    if c.name.startswith('hair_'):
                        shade = 5 if int(x + z) % 3 == 0 else -3 if face == 'down' else 0
                        rgb = tuple(max(0, min(255, k + shade)) for k in COLORS[color])
                    else:
                        rgb = tuple(palette['face'])
                        if face == 'north':
                            if 28 <= y < 29 and 1 <= abs(x) < 3:
                                rgb = (232, 222, 198) if abs(x) >= 2 else (61, 84, 72)
                            elif 29 <= y < 30 and 2 <= abs(x) < 3:
                                rgb = (174, 125, 92) if body == 'male' else (167, 116, 86)
                            elif 27 <= y < 28 and 0 < x < 1:
                                rgb = (176, 124, 90)
                            elif 26 <= y < 27 and abs(x) < 1:
                                rgb = (165, 105, 88) if body == 'female' else (171, 118, 89)
                        elif face == 'down':
                            rgb = (169, 118, 89)
                    pixels[ox + i, oy + j] = tuple(rgb) + (255,)
    return image


def _new_layer():
    return Image.new('RGBA', (256, 256), (0, 0, 0, 0))


def _paint_modular_layers(human_dir):
    layers_dir = human_dir / 'layers'
    for sub in ('base', 'face', 'facial_hair', 'top', 'bottom', 'footwear', 'outerwear'):
        (layers_dir / sub).mkdir(parents=True, exist_ok=True)
    written = []

    def save_layer(rel, img):
        path = layers_dir / rel
        img.save(path)
        written.append(path)

    # Shared hair union layer (neutral shade 200)
    m_hair = model_for('male', 'none')
    m_hair.bones[-1].cubes = list(hair_cubes().values())
    hair_img = _new_layer()
    hp = hair_img.load()
    for _, c, face, px, py, x, y, z in _iter_bone_texels(m_hair, lambda n: n == 'hair'):
        lum = 200
        if (int(x * 2 + z * 2 + y)) % 3 == 0:
            lum += 12
        elif (int(x + y)) % 2 == 0:
            lum -= 8
        if face == 'down':
            lum -= 22
        elif face == 'up':
            lum += 10
        hp[px, py] = _shade_rgba(lum)
    save_layer('base/hair_all.png', hair_img)

    # Face layers (head UV is identical for male & female)
    m_head = model_for('male', 'none')
    eyes_white = _new_layer()
    eyes_iris = _new_layer()
    ew = eyes_white.load()
    ei = eyes_iris.load()
    for _, _, face, px, py, x, y, z in _iter_bone_texels(m_head, lambda n: n == 'head'):
        if face == 'north' and 28 <= y < 29 and 1 <= abs(x) < 3:
            if abs(x) >= 2:
                ew[px, py] = (236, 228, 212, 255)
            else:
                ei[px, py] = _shade_rgba(204)
    save_layer('face/eyes_white.png', eyes_white)
    save_layer('face/eyes_iris.png', eyes_iris)

    for style in FACE_STYLES:
        img = _new_layer()
        p = img.load()
        for _, _, face, px, py, x, y, z in _iter_bone_texels(m_head, lambda n: n == 'head'):
            if face != 'north':
                continue
            # Nose subtle shadow
            if 27 <= y < 28 and 0 <= x < 1:
                p[px, py] = (92, 58, 42, 72)
            # Eyebrows
            if 29 <= y < 30 and 1 <= abs(x) < 3:
                if style == 'stern':
                    p[px, py] = (48, 32, 24, 170)
                elif style == 'smiling' and abs(x) >= 2:
                    p[px, py] = (72, 48, 34, 120)
                elif style == 'aged':
                    p[px, py] = (145, 138, 132, 165)
                elif abs(x) >= 2:
                    p[px, py] = (72, 48, 34, 135)
            # Mouth
            if 26 <= y < 27:
                if style == 'smiling' and abs(x) < 2:
                    p[px, py] = (128, 66, 56, 155 if abs(x) < 1 else 105)
                elif style == 'stern' and abs(x) < 2:
                    p[px, py] = (96, 54, 44, 145)
                elif abs(x) < 1:
                    p[px, py] = (124, 68, 56, 135)
            # Style accents
            if style == 'freckles' and 27 <= y < 28 and 2 <= abs(x) < 4:
                p[px, py] = (118, 68, 42, 115)
            if style == 'scar':
                if (29 <= y < 30 and 1 <= x < 2) or (27 <= y < 28 and 2 <= x < 3) or (26 <= y < 27 and 2 <= x < 3):
                    p[px, py] = (168, 102, 92, 175)
            if style == 'aged':
                if (30 <= y < 31 and abs(x) < 2) or (27 <= y < 28 and 2 <= abs(x) < 3):
                    p[px, py] = (78, 54, 42, 85)
        save_layer(f'face/style_{style}.png', img)

    for fh in FACIAL_HAIRS:
        img = _new_layer()
        p = img.load()
        for _, _, face, px, py, x, y, z in _iter_bone_texels(m_head, lambda n: n == 'head'):
            if fh == 'stubble':
                if face == 'north' and 24 <= y < 27 and abs(x) < 3:
                    p[px, py] = _shade_rgba(182, 128)
                elif face == 'down' and z < 0:
                    p[px, py] = _shade_rgba(166, 115)
            elif fh == 'mustache':
                if face == 'north' and 26.5 <= y < 27.6 and abs(x) < 2.5:
                    p[px, py] = _shade_rgba(196, 240)
            elif fh == 'short_beard':
                if face == 'north' and 24 <= y < 26.5 and abs(x) < 3:
                    p[px, py] = _shade_rgba(192 if int(x + y) % 2 == 0 else 178, 250)
                elif face == 'north' and 26 <= y < 27.5 and 1 <= abs(x) < 2.2:
                    p[px, py] = _shade_rgba(194, 240)
                elif face in ('east', 'west') and 24 <= y < 26 and z < 0:
                    p[px, py] = _shade_rgba(176, 235)
                elif face == 'down' and z < 1:
                    p[px, py] = _shade_rgba(162, 245)
            elif fh == 'full_beard':
                if face == 'north' and 24 <= y < 27.5 and abs(x) < 3.6 and not (26 <= y < 26.8 and abs(x) < 1):
                    p[px, py] = _shade_rgba(198 if int(x + y) % 2 == 0 else 176, 255)
                elif face in ('east', 'west') and 24 <= y < 27.5 and z < 1.5:
                    p[px, py] = _shade_rgba(180, 255)
                elif face == 'down':
                    p[px, py] = _shade_rgba(158, 255)
        save_layer(f'facial_hair/{fh}.png', img)

    # Body-dependent layers
    for body in BODIES:
        m = model_for(body, 'none')

        # Base skin
        skin = _new_layer()
        sp = skin.load()
        for bone, c, face, px, py, x, y, z in _iter_bone_texels(m, lambda n: n != 'hair'):
            lum = 200
            if face == 'down':
                lum -= 28
            elif face == 'up':
                lum += 10
            elif face in ('east', 'west'):
                lum -= 8
            if bone == 'head' and y < 25:
                lum -= 10
            if bone.endswith(('Forearm', 'Shin')) and int(y) % 2 == 0:
                lum -= 4
            sp[px, py] = _shade_rgba(lum)
        save_layer(f'base/{body}_skin.png', skin)

        # Tops (primary + accent)
        for top in TOPS:
            prim = _new_layer()
            acc = _new_layer()
            pp, ap = prim.load(), acc.load()
            for bone, c, face, px, py, x, y, z in _iter_bone_texels(
                m, lambda n: n in ('body', 'rightArm', 'leftArm', 'rightForearm', 'leftForearm')
            ):
                lum = 200 + (8 if face == 'up' else -18 if face == 'down' else -6 if face in ('east', 'west') else 0)
                weave = 6 if (int(x + y + z) % 2 == 0) else -6
                if bone == 'body':
                    if top == 'tunic':
                        if face == 'north' and 22 <= y < 24 and abs(x) < 1.5:
                            ap[px, py] = _shade_rgba(lum + 8)
                        elif 12 <= y < 13.2:
                            ap[px, py] = _shade_rgba(lum - 6)
                        else:
                            pp[px, py] = _shade_rgba(lum + weave)
                    elif top == 'shirt':
                        if face == 'north' and 21.5 <= y < 24 and abs(x) < 1:
                            continue  # open neck shows skin
                        elif face == 'north' and 20 <= y < 24 and abs(x) < 1.8:
                            ap[px, py] = _shade_rgba(lum + 10)
                        else:
                            pp[px, py] = _shade_rgba(lum + weave)
                    elif top == 'vest':
                        if face == 'north' and abs(x) < 1.2:
                            ap[px, py] = _shade_rgba(lum + 6)
                        else:
                            pp[px, py] = _shade_rgba(lum + weave - 4)
                    elif top == 'apron':
                        if face == 'north' and 12 <= y < 21.5 and abs(x) < 2.8:
                            ap[px, py] = _shade_rgba(lum - 4 + weave // 2)
                        else:
                            pp[px, py] = _shade_rgba(lum + weave)
                    elif top == 'brigandine':
                        stud = (int(x) % 2 == 0 and int(y) % 2 == 0)
                        if (face == 'north' and 22.5 <= y < 24) or (stud and 14 <= y < 22):
                            ap[px, py] = _shade_rgba(lum + 14)
                        else:
                            pp[px, py] = _shade_rgba(lum - 10 + weave)
                    elif top == 'gambeson':
                        quilt = 10 if (int(x + y) % 2 == 0) else -10
                        if 12 <= y < 13.5 or (face == 'north' and abs(x) < 0.7):
                            ap[px, py] = _shade_rgba(lum + 4)
                        else:
                            pp[px, py] = _shade_rgba(lum + quilt)
                    elif top == 'cloak_tunic':
                        if y >= 21:
                            ap[px, py] = _shade_rgba(lum - 4 + weave)
                        else:
                            pp[px, py] = _shade_rgba(lum + weave)
                    elif top == 'robe':
                        if face == 'north' and abs(x) < 1.1:
                            ap[px, py] = _shade_rgba(lum + 14)
                        elif 12 <= y < 13.2:
                            ap[px, py] = _shade_rgba(lum + 10)
                        else:
                            pp[px, py] = _shade_rgba(lum + weave)
                elif bone in ('rightArm', 'leftArm'):
                    if top == 'vest':
                        ap[px, py] = _shade_rgba(lum + weave)
                    elif top == 'cloak_tunic' and y >= 21:
                        ap[px, py] = _shade_rgba(lum - 4)
                    elif top == 'shirt' and y < 19.5:
                        ap[px, py] = _shade_rgba(lum + 8)
                    else:
                        pp[px, py] = _shade_rgba(lum + weave)
                elif bone in ('rightForearm', 'leftForearm'):
                    # Long sleeves cover upper forearm only, preserving visible skin on hands/wrists
                    if top in ('tunic', 'gambeson', 'robe', 'cloak_tunic') and y >= 15.5:
                        if y < 16.5:
                            ap[px, py] = _shade_rgba(lum + 6)
                        else:
                            pp[px, py] = _shade_rgba(lum + weave)
            save_layer(f'top/{body}_{top}_primary.png', prim)
            save_layer(f'top/{body}_{top}_accent.png', acc)

        # Bottoms
        for bottom in BOTTOMS:
            img = _new_layer()
            p = img.load()
            for bone, c, face, px, py, x, y, z in _iter_bone_texels(
                m, lambda n: n in ('rightLeg', 'leftLeg', 'rightShin', 'leftShin')
            ):
                lum = 200 + (-14 if face == 'down' else -6 if face in ('east', 'west') else 0)
                weave = 5 if int(x + y) % 2 == 0 else -5
                if bottom == 'trousers':
                    p[px, py] = _shade_rgba(lum + weave)
                elif bottom == 'breeches':
                    if bone in ('rightLeg', 'leftLeg') or y >= 4.5:
                        p[px, py] = _shade_rgba(lum + weave + (8 if 4.5 <= y < 5.5 else 0))
                elif bottom == 'skirt':
                    if bone in ('rightLeg', 'leftLeg') or y >= 4.0:
                        pleat = 10 if int(x * 2) % 2 == 0 else -10
                        p[px, py] = _shade_rgba(lum + pleat)
                elif bottom == 'reinforced':
                    knee = (5.5 <= y < 8.0 and face == 'north')
                    p[px, py] = _shade_rgba(lum - (18 if knee else 0) + weave)
            save_layer(f'bottom/{body}_{bottom}.png', img)

        # Footwear
        for fw_name in FOOTWEARS:
            img = _new_layer()
            p = img.load()
            for bone, c, face, px, py, x, y, z in _iter_bone_texels(
                m, lambda n: n in ('rightFoot', 'leftFoot', 'rightShin', 'leftShin')
            ):
                lum = 200 + (-20 if face == 'down' else -8 if face in ('east', 'west') else 0)
                if fw_name == 'shoes':
                    if bone.endswith('Foot'):
                        p[px, py] = _shade_rgba(lum - (12 if y < 0.8 else 0))
                elif fw_name == 'boots':
                    if bone.endswith('Foot') or y < 4.0:
                        cuff = 12 if 3.2 <= y < 4.0 else 0
                        p[px, py] = _shade_rgba(lum + cuff)
                elif fw_name == 'heavy_boots':
                    if bone.endswith('Foot') or y < 5.0:
                        toe = -18 if (bone.endswith('Foot') and face == 'north') else 0
                        cuff = 14 if 4.2 <= y < 5.0 else 0
                        p[px, py] = _shade_rgba(lum + toe + cuff)
                elif fw_name == 'sandals':
                    if bone.endswith('Foot') and (y < 0.9 or (face == 'north' and int(x + y) % 2 == 0)):
                        p[px, py] = _shade_rgba(lum)
            save_layer(f'footwear/{body}_{fw_name}.png', img)

        # Outerwear
        for ow in OUTERWEARS:
            img = _new_layer()
            p = img.load()
            for bone, c, face, px, py, x, y, z in _iter_bone_texels(
                m, lambda n: n in ('body', 'rightArm', 'leftArm')
            ):
                lum = 200 + (-10 if face in ('east', 'west') else 0)
                if ow == 'belt' and bone == 'body' and 12.5 <= y < 14.2:
                    buckle = (face == 'north' and abs(x) < 0.9)
                    p[px, py] = _shade_rgba(232 if buckle else lum - 12)
                elif ow == 'sash' and bone == 'body':
                    if 12.5 <= y < 14.0:
                        p[px, py] = _shade_rgba(lum + 6)
                    elif face in ('north', 'south') and abs((y - 14.0) * 0.65 - (x + 2.5)) < 1.1:
                        p[px, py] = _shade_rgba(lum + 10)
                elif ow == 'cloak' and bone == 'body':
                    if face == 'south' or (face == 'up') or (face == 'north' and y >= 22.2):
                        p[px, py] = _shade_rgba(lum + (6 if int(x + y) % 2 == 0 else -6))
                elif ow == 'leather_apron' and bone == 'body':
                    if (face == 'north' and 12 <= y < 21.5 and abs(x) < 3.0) or (12.8 <= y < 14.0):
                        p[px, py] = _shade_rgba(lum - 8 + (6 if abs(x) > 2.3 else 0))
                elif ow == 'bandolier' and bone == 'body':
                    if face in ('north', 'south') and abs((y - 13.0) * 0.6 - (x + 2.6)) < 1.0:
                        pouch = (15 <= y < 17) or (19 <= y < 21)
                        p[px, py] = _shade_rgba(lum + (18 if pouch else -10))
                elif ow == 'shoulder_cape':
                    if (bone == 'body' and y >= 20.0) or (bone in ('rightArm', 'leftArm') and y >= 21.5):
                        p[px, py] = _shade_rgba(lum + (8 if y >= 23.0 else -4))
            save_layer(f'outerwear/{body}_{ow}.png', img)

    return written


def _build_box_arrays(boxes):
    """Build packed POSITION, NORMAL, TEXCOORD_0, INDICES for a list of (origin, size, color_slot)."""
    positions = []
    normals = []
    uvs = []
    indices = []
    # 6 faces per box, 4 verts per face
    face_defs = [
        ((0, 0, 1),  [(0, 0, 1), (1, 0, 1), (1, 1, 1), (0, 1, 1)]),
        ((0, 0, -1), [(1, 0, 0), (0, 0, 0), (0, 1, 0), (1, 1, 0)]),
        ((1, 0, 0),  [(1, 0, 1), (1, 0, 0), (1, 1, 0), (1, 1, 1)]),
        ((-1, 0, 0), [(0, 0, 0), (0, 0, 1), (0, 1, 1), (0, 1, 0)]),
        ((0, 1, 0),  [(0, 1, 1), (1, 1, 1), (1, 1, 0), (0, 1, 0)]),
        ((0, -1, 0), [(0, 0, 0), (1, 0, 0), (1, 0, 1), (0, 0, 1)]),
    ]
    base = 0
    for (ox, oy, oz), (sx, sy, sz), slot in boxes:
        u0 = (slot * 0.25) + 0.04
        u1 = ((slot + 1) * 0.25) - 0.04
        for nrm, corners in face_defs:
            for idx_c, (cx, cy, cz) in enumerate(corners):
                positions.append((ox + cx * sx, oy + cy * sy, oz + cz * sz))
                normals.append(nrm)
                uvs.append((u0 if idx_c in (0, 3) else u1, 0.2 if idx_c in (0, 1) else 0.8))
            indices.extend([base, base + 1, base + 2, base, base + 2, base + 3])
            base += 4
    return positions, normals, uvs, indices


def _write_accessory_gltf(acc_dir, acc_id, slot, bones, boxes, palette_rgb, ref_low, ref_high, wear_offset):
    acc_dir.mkdir(parents=True, exist_ok=True)
    tex_dir = acc_dir / 'textures'
    tex_dir.mkdir(parents=True, exist_ok=True)

    # 32x16 4-swatch texture with subtle pixel shading
    tex = Image.new('RGBA', (32, 16), (0, 0, 0, 255))
    tp = tex.load()
    for s in range(4):
        rgb = palette_rgb[min(s, len(palette_rgb) - 1)]
        for y in range(16):
            for x in range(s * 8, (s + 1) * 8):
                delta = 6 if (x + y) % 3 == 0 else (-6 if y > 11 else 0)
                tp[x, y] = tuple(max(0, min(255, c + delta)) for c in rgb) + (255,)
    tex_path = tex_dir / 'diffuse.png'
    tex.save(tex_path)

    positions, normals, uvs, indices = _build_box_arrays(boxes)
    pos_bytes = b''.join(struct.pack('<3f', *p) for p in positions)
    nrm_bytes = b''.join(struct.pack('<3f', *n) for n in normals)
    uv_bytes = b''.join(struct.pack('<2f', *t) for t in uvs)
    idx_bytes = b''.join(struct.pack('<H', i) for i in indices)
    if len(idx_bytes) % 4:
        idx_bytes += b'\x00' * (4 - len(idx_bytes) % 4)
    blob = pos_bytes + nrm_bytes + uv_bytes + idx_bytes
    bin_path = acc_dir / 'model.bin'
    bin_path.write_bytes(blob)

    pmin = [min(p[k] for p in positions) for k in range(3)]
    pmax = [max(p[k] for p in positions) for k in range(3)]
    off0 = 0
    off1 = len(pos_bytes)
    off2 = off1 + len(nrm_bytes)
    off3 = off2 + len(uv_bytes)

    gltf = {
        'asset': {'version': '2.0', 'generator': 'cubatarium-player-appearance-v2'},
        'buffers': [{'uri': 'model.bin', 'byteLength': len(blob)}],
        'bufferViews': [
            {'buffer': 0, 'byteOffset': off0, 'byteLength': len(pos_bytes)},
            {'buffer': 0, 'byteOffset': off1, 'byteLength': len(nrm_bytes)},
            {'buffer': 0, 'byteOffset': off2, 'byteLength': len(uv_bytes)},
            {'buffer': 0, 'byteOffset': off3, 'byteLength': len(indices) * 2},
        ],
        'accessors': [
            {'bufferView': 0, 'componentType': 5126, 'count': len(positions), 'type': 'VEC3', 'min': pmin, 'max': pmax},
            {'bufferView': 1, 'componentType': 5126, 'count': len(normals), 'type': 'VEC3', 'min': [-1.0, -1.0, -1.0], 'max': [1.0, 1.0, 1.0]},
            {'bufferView': 2, 'componentType': 5126, 'count': len(uvs), 'type': 'VEC2', 'min': [0.0, 0.0], 'max': [1.0, 1.0]},
            {'bufferView': 3, 'componentType': 5123, 'count': len(indices), 'type': 'SCALAR', 'min': [0], 'max': [len(positions) - 1]},
        ],
        'images': [{'uri': 'textures/diffuse.png'}],
        'samplers': [{'magFilter': 9728, 'minFilter': 9728, 'wrapS': 33071, 'wrapT': 33071}],
        'textures': [{'source': 0, 'sampler': 0}],
        'materials': [{
            'name': 'accessory',
            'emissiveFactor': [0, 0, 0],
            'pbrMetallicRoughness': {
                'baseColorTexture': {'index': 0},
                'metallicFactor': 0.0,
                'roughnessFactor': 0.88,
            },
        }],
        'meshes': [{
            'name': acc_id,
            'primitives': [{
                'attributes': {'POSITION': 0, 'NORMAL': 1, 'TEXCOORD_0': 2},
                'indices': 3,
                'material': 0,
                'mode': 4,
            }],
        }],
        'nodes': [
            {'name': acc_id + '_root', 'children': [1]},
            {'name': acc_id, 'mesh': 0},
        ],
        'scenes': [{'nodes': [0]}],
        'scene': 0,
        'extras': {
            'authoring_source': 'cubatarium-surface-design',
            'design_version': 3,
            'visual_bindings': [],
            'wear_sections': [{
                'node': acc_id,
                'bones': bones,
                'slot': slot,
                'region': 'slot',
                'low': ref_low,
                'high': ref_high,
                'euler_deg': [0, 180, 0],
            }],
        },
    }
    gltf_path = acc_dir / 'model.gltf'
    gltf_path.write_text(json.dumps(gltf, indent=2) + '\n', encoding='utf-8', newline='\n')

    wear = {
        'bones': bones,
        'offset': wear_offset,
        'euler_deg': [0, 0, 0],
        'scale': 1.0,
        'fit_mode': 'bone_volume',
        'model': 'model.gltf',
    }
    wear_path = acc_dir / 'wear.json'
    wear_path.write_text(json.dumps(wear, indent=2) + '\n', encoding='utf-8', newline='\n')
    return [tex_path, bin_path, gltf_path, wear_path]


def _generate_accessories(human_dir):
    root = human_dir / 'accessories'
    written = []
    # Headwear reference volume matches leather_head slot 0 fit
    h_low, h_high = [-0.15, -0.08, -0.14], [0.15, 0.10, 0.14]
    # Backpacks reference volume fits slot 1 ("body" torso bone)
    b_low, b_high = [-0.15, -0.22, -0.10], [0.15, 0.22, 0.10]

    specs = [
        # Headwear (slot 0, bone "hat")
        ('straw_hat', 0, ['hat'], [
            ([-0.26, 0.04, -0.26], [0.52, 0.04, 0.52], 0),   # wide brim
            ([-0.15, 0.08, -0.15], [0.30, 0.09, 0.30], 1),   # crown
            ([-0.155, 0.08, -0.155], [0.31, 0.03, 0.31], 2), # ribbon band
        ], [(212, 184, 108), (196, 166, 92), (146, 56, 44), (168, 138, 72)], h_low, h_high, [0, 0.02, 0]),
        ('wool_cap', 0, ['hat'], [
            ([-0.16, 0.02, -0.16], [0.32, 0.11, 0.32], 0),
            ([-0.17, 0.00, -0.17], [0.34, 0.04, 0.34], 1),   # folded cuff
            ([-0.04, 0.13, -0.04], [0.08, 0.05, 0.08], 2),   # pom
        ], [(118, 128, 108), (94, 104, 88), (196, 188, 168), (82, 88, 76)], h_low, h_high, [0, 0.0, 0]),
        ('hood', 0, ['hat'], [
            ([-0.17, -0.07, -0.15], [0.34, 0.21, 0.33], 0),  # outer cowl
            ([-0.14, 0.10, -0.17], [0.28, 0.04, 0.06], 1),   # brow peak
            ([-0.12, -0.09, 0.12], [0.24, 0.12, 0.08], 2),   # back drape tail
        ], [(64, 82, 62), (52, 68, 50), (46, 58, 44), (82, 98, 76)], h_low, h_high, [0, 0.0, 0]),
        ('bandana', 0, ['hat'], [
            ([-0.165, 0.02, -0.165], [0.33, 0.06, 0.33], 0), # wrap band
            ([-0.05, -0.04, 0.15], [0.10, 0.08, 0.05], 1),   # knot tail
        ], [(142, 46, 46), (112, 34, 34), (168, 62, 58), (82, 26, 26)], h_low, h_high, [0, 0.0, 0]),
        ('smith_goggles', 0, ['hat'], [
            ([-0.165, 0.03, -0.165], [0.33, 0.04, 0.33], 0), # leather strap
            ([-0.11, 0.02, -0.19], [0.09, 0.07, 0.04], 1),   # left brass frame
            ([0.02, 0.02, -0.19], [0.09, 0.07, 0.04], 1),    # right brass frame
            ([-0.09, 0.035, -0.195], [0.05, 0.04, 0.02], 2), # left lens
            ([0.04, 0.035, -0.195], [0.05, 0.04, 0.02], 2),  # right lens
        ], [(78, 52, 36), (186, 146, 62), (108, 162, 184), (62, 42, 28)], h_low, h_high, [0, 0.0, 0]),
        ('ranger_hat', 0, ['hat'], [
            ([-0.24, 0.03, -0.23], [0.48, 0.03, 0.46], 0),   # curved brim
            ([-0.14, 0.06, -0.14], [0.28, 0.11, 0.28], 1),   # tall crown
            ([-0.145, 0.06, -0.145], [0.29, 0.03, 0.29], 2), # leather band
            ([0.13, 0.09, -0.04], [0.03, 0.11, 0.04], 3),    # side feather
        ], [(86, 64, 44), (74, 54, 38), (52, 38, 28), (184, 62, 48)], h_low, h_high, [0, 0.01, 0]),

        # Back accessories (slot 1, bone "body") — sit behind torso (-z after 180 yaw -> +z in local)
        ('quiver', 1, ['body'], [
            ([0.02, -0.10, -0.18], [0.10, 0.28, 0.09], 0),   # leather tube
            ([0.03, 0.18, -0.17], [0.02, 0.08, 0.02], 1),    # arrow shaft 1
            ([0.07, 0.18, -0.15], [0.02, 0.08, 0.02], 1),    # arrow shaft 2
            ([0.02, 0.23, -0.18], [0.04, 0.04, 0.04], 2),    # fletching 1
            ([0.06, 0.23, -0.16], [0.04, 0.04, 0.04], 2),    # fletching 2
        ], [(108, 72, 44), (176, 146, 98), (222, 214, 196), (74, 48, 30)], b_low, b_high, [0, 0, 0]),
        ('travel_pack', 1, ['body'], [
            ([-0.13, -0.14, -0.22], [0.26, 0.30, 0.12], 0),  # main bag
            ([-0.14, 0.14, -0.21], [0.28, 0.07, 0.10], 1),   # bedroll on top
            ([-0.08, -0.04, -0.24], [0.16, 0.11, 0.04], 2),  # flap pocket
        ], [(114, 78, 48), (132, 148, 108), (88, 58, 36), (178, 142, 72)], b_low, b_high, [0, 0, 0]),
        ('shepherd_pack', 1, ['body'], [
            ([-0.12, -0.12, -0.21], [0.24, 0.24, 0.11], 0),  # canvas satchel
            ([-0.14, 0.11, -0.22], [0.28, 0.10, 0.12], 1),   # wool bundle roll
            ([-0.06, -0.06, -0.23], [0.12, 0.08, 0.03], 2),  # leather clasp
        ], [(158, 134, 96), (226, 220, 206), (96, 66, 42), (124, 98, 68)], b_low, b_high, [0, 0, 0]),
        ('merchant_pack', 1, ['body'], [
            ([-0.15, -0.16, -0.26], [0.30, 0.36, 0.16], 0),  # large cargo pack
            ([-0.16, 0.20, -0.25], [0.32, 0.09, 0.14], 1),   # top tapestry roll
            ([-0.11, -0.02, -0.28], [0.22, 0.14, 0.04], 2),  # ornate flap
            ([0.12, 0.02, -0.24], [0.06, 0.12, 0.08], 3),    # side pouch
        ], [(102, 54, 78), (186, 142, 58), (144, 46, 52), (96, 68, 44)], b_low, b_high, [0, 0, 0]),
        ('tool_pack', 1, ['body'], [
            ([-0.13, -0.13, -0.22], [0.26, 0.28, 0.12], 0),  # canvas frame pack
            ([-0.10, 0.14, -0.20], [0.04, 0.14, 0.04], 1),   # protruding handle
            ([0.04, 0.14, -0.20], [0.06, 0.12, 0.04], 2),    # iron head / mallet
            ([-0.11, -0.08, -0.24], [0.22, 0.08, 0.04], 3),  # tool strap
        ], [(126, 112, 92), (138, 98, 58), (118, 124, 134), (82, 58, 38)], b_low, b_high, [0, 0, 0]),
    ]
    for acc_id, slot, bones, boxes, pal, rlow, rhigh, off in specs:
        written.extend(_write_accessory_gltf(root / acc_id, acc_id, slot, bones, boxes, pal, rlow, rhigh, off))
    return written


def _generate_role_presets(output):
    presets_dir = output / 'skins/role_presets'
    presets_dir.mkdir(parents=True, exist_ok=True)
    common = {
        'bodies': ['male', 'female'],
        'skin_tones': ['porcelain', 'fair', 'light', 'warm', 'olive', 'tan', 'brown', 'deep'],
        'eye_colors': ['hazel', 'brown', 'blue', 'green', 'gray', 'amber'],
        'hairstyles': ['short', 'bob', 'long', 'ponytail', 'curly', 'braid', 'bun', 'side_part', 'shaggy'],
        'hair_colors': ['black', 'chestnut', 'brown', 'blond', 'ginger', 'auburn', 'gray'],
        'height_min': 0.96,
        'height_max': 1.03,
    }
    roles = {
        'companion': {
            'display_name': 'Companion', 'base_skin_id': 'human_adventurer',
            'face_styles': ['calm', 'smiling', 'freckles'],
            'facial_hairs': ['none', 'none', 'stubble', 'short_beard'],
            'tops': ['tunic', 'vest', 'cloak_tunic'], 'top_primary_colors': ['forest', 'navy', 'ochre', 'rust', 'sage'],
            'top_accent_colors': ['tan', 'cream', 'gold', 'brown'], 'bottoms': ['trousers', 'breeches'],
            'bottom_colors': ['brown', 'slate', 'charcoal'], 'footwears': ['boots'], 'footwear_colors': ['brown', 'black'],
            'outerwears': ['belt', 'shoulder_cape', 'bandolier'], 'outerwear_colors': ['brown', 'tan', 'forest'],
            'headwear_accessories': ['none', 'ranger_hat', 'hood'], 'back_accessories': ['travel_pack', 'quiver', 'none'],
        },
        'villager': {
            'display_name': 'Villager', 'base_skin_id': '',
            'face_styles': ['calm', 'smiling', 'freckles', 'aged'],
            'facial_hairs': ['none', 'none', 'stubble', 'mustache', 'short_beard'],
            'tops': ['tunic', 'shirt', 'vest'], 'top_primary_colors': ['linen', 'cream', 'sage', 'ochre', 'slate', 'navy', 'rust', 'plum'],
            'top_accent_colors': ['brown', 'tan', 'cream', 'ochre'], 'bottoms': ['trousers', 'breeches', 'skirt'],
            'bottom_colors': ['brown', 'tan', 'slate', 'navy', 'charcoal'], 'footwears': ['shoes', 'boots', 'sandals'],
            'footwear_colors': ['brown', 'tan', 'charcoal'], 'outerwears': ['none', 'belt', 'sash'],
            'outerwear_colors': ['brown', 'tan', 'ochre', 'sage'],
            'headwear_accessories': ['none', 'none', 'wool_cap', 'straw_hat'], 'back_accessories': ['none'],
        },
        'farmer': {
            'display_name': 'Farmer', 'base_skin_id': '',
            'face_styles': ['calm', 'smiling', 'freckles', 'aged'],
            'facial_hairs': ['none', 'stubble', 'short_beard'],
            'tops': ['shirt', 'tunic', 'apron'], 'top_primary_colors': ['linen', 'cream', 'ochre', 'sage'],
            'top_accent_colors': ['brown', 'tan', 'ochre'], 'bottoms': ['trousers', 'breeches'],
            'bottom_colors': ['brown', 'tan', 'slate'], 'footwears': ['boots', 'shoes'], 'footwear_colors': ['brown', 'tan'],
            'outerwears': ['belt', 'leather_apron', 'sash'], 'outerwear_colors': ['brown', 'tan', 'ochre'],
            'headwear_accessories': ['straw_hat', 'straw_hat', 'none'], 'back_accessories': ['none', 'tool_pack'],
        },
        'shepherd': {
            'display_name': 'Shepherd', 'base_skin_id': '',
            'face_styles': ['calm', 'smiling', 'freckles'],
            'facial_hairs': ['none', 'stubble', 'short_beard', 'full_beard'],
            'tops': ['tunic', 'vest', 'cloak_tunic'], 'top_primary_colors': ['cream', 'linen', 'sage', 'tan'],
            'top_accent_colors': ['brown', 'ochre', 'forest'], 'bottoms': ['breeches', 'trousers'],
            'bottom_colors': ['brown', 'tan', 'charcoal'], 'footwears': ['boots', 'shoes'], 'footwear_colors': ['brown', 'tan'],
            'outerwears': ['shoulder_cape', 'cloak', 'sash'], 'outerwear_colors': ['cream', 'tan', 'brown'],
            'headwear_accessories': ['wool_cap', 'straw_hat', 'none'], 'back_accessories': ['shepherd_pack', 'shepherd_pack', 'travel_pack'],
        },
        'hunter': {
            'display_name': 'Hunter', 'base_skin_id': 'human_adventurer',
            'face_styles': ['calm', 'stern', 'scar', 'freckles'],
            'facial_hairs': ['none', 'stubble', 'short_beard'],
            'tops': ['vest', 'cloak_tunic', 'tunic'], 'top_primary_colors': ['forest', 'sage', 'brown', 'tan'],
            'top_accent_colors': ['brown', 'tan', 'charcoal'], 'bottoms': ['breeches', 'trousers', 'reinforced'],
            'bottom_colors': ['brown', 'charcoal', 'forest'], 'footwears': ['boots', 'heavy_boots'], 'footwear_colors': ['brown', 'black'],
            'outerwears': ['cloak', 'bandolier', 'shoulder_cape'], 'outerwear_colors': ['forest', 'brown', 'sage'],
            'headwear_accessories': ['hood', 'ranger_hat', 'none'], 'back_accessories': ['quiver', 'quiver', 'travel_pack'],
        },
        'fisherman': {
            'display_name': 'Fisherman', 'base_skin_id': '',
            'face_styles': ['calm', 'smiling', 'aged', 'freckles'],
            'facial_hairs': ['none', 'stubble', 'short_beard', 'full_beard'],
            'tops': ['shirt', 'vest', 'tunic'], 'top_primary_colors': ['navy', 'slate', 'linen', 'sage'],
            'top_accent_colors': ['cream', 'tan', 'ochre'], 'bottoms': ['breeches', 'trousers'],
            'bottom_colors': ['navy', 'slate', 'brown'], 'footwears': ['boots', 'sandals'], 'footwear_colors': ['brown', 'charcoal'],
            'outerwears': ['belt', 'sash', 'none'], 'outerwear_colors': ['tan', 'navy', 'brown'],
            'headwear_accessories': ['straw_hat', 'wool_cap', 'none'], 'back_accessories': ['none', 'travel_pack'],
        },
        'trader': {
            'display_name': 'Trader', 'base_skin_id': '',
            'face_styles': ['smiling', 'calm', 'aged'],
            'facial_hairs': ['none', 'mustache', 'short_beard'],
            'tops': ['robe', 'vest', 'cloak_tunic'], 'top_primary_colors': ['indigo', 'plum', 'crimson', 'navy', 'gold'],
            'top_accent_colors': ['gold', 'cream', 'ochre'], 'bottoms': ['trousers', 'breeches'],
            'bottom_colors': ['charcoal', 'navy', 'brown', 'plum'], 'footwears': ['boots', 'shoes'], 'footwear_colors': ['brown', 'black', 'tan'],
            'outerwears': ['sash', 'cloak', 'shoulder_cape'], 'outerwear_colors': ['gold', 'crimson', 'indigo', 'ochre'],
            'headwear_accessories': ['wool_cap', 'none'], 'back_accessories': ['merchant_pack', 'none'],
        },
        'wandering_trader': {
            'display_name': 'Wandering Trader', 'base_skin_id': 'human_adventurer',
            'face_styles': ['smiling', 'calm', 'aged'],
            'facial_hairs': ['none', 'mustache', 'short_beard', 'full_beard'],
            'tops': ['cloak_tunic', 'robe', 'vest'], 'top_primary_colors': ['indigo', 'plum', 'crimson', 'navy', 'ochre'],
            'top_accent_colors': ['gold', 'cream', 'ochre'], 'bottoms': ['trousers', 'breeches'],
            'bottom_colors': ['charcoal', 'navy', 'brown'], 'footwears': ['boots'], 'footwear_colors': ['brown', 'black'],
            'outerwears': ['cloak', 'sash', 'shoulder_cape'], 'outerwear_colors': ['indigo', 'crimson', 'gold'],
            'headwear_accessories': ['ranger_hat', 'hood', 'wool_cap'], 'back_accessories': ['merchant_pack'],
        },
        'guard': {
            'display_name': 'Guard', 'base_skin_id': 'human_guard',
            'height_min': 0.99, 'height_max': 1.04,
            'face_styles': ['stern', 'calm', 'scar'],
            'facial_hairs': ['none', 'stubble', 'mustache', 'short_beard'],
            'tops': ['brigandine', 'gambeson'], 'top_primary_colors': ['navy', 'slate', 'crimson'],
            'top_accent_colors': ['gold', 'cream', 'charcoal'], 'bottoms': ['reinforced', 'trousers'],
            'bottom_colors': ['slate', 'charcoal', 'navy'], 'footwears': ['heavy_boots', 'boots'], 'footwear_colors': ['black', 'charcoal', 'brown'],
            'outerwears': ['belt', 'shoulder_cape', 'bandolier'], 'outerwear_colors': ['charcoal', 'navy', 'brown'],
            'headwear_accessories': ['none'], 'back_accessories': ['none', 'travel_pack'],
        },
        'bandit_raider': {
            'display_name': 'Bandit Raider', 'base_skin_id': '',
            'face_styles': ['stern', 'scar', 'calm'],
            'hairstyles': ['short', 'mohawk', 'shaggy', 'buzz', 'ponytail', 'none'],
            'facial_hairs': ['none', 'stubble', 'short_beard', 'full_beard', 'mustache'],
            'tops': ['vest', 'gambeson', 'brigandine'], 'top_primary_colors': ['charcoal', 'black', 'rust', 'crimson', 'brown'],
            'top_accent_colors': ['crimson', 'rust', 'black', 'charcoal'], 'bottoms': ['reinforced', 'trousers', 'breeches'],
            'bottom_colors': ['black', 'charcoal', 'brown'], 'footwears': ['heavy_boots', 'boots'], 'footwear_colors': ['black', 'charcoal'],
            'outerwears': ['bandolier', 'belt', 'cloak'], 'outerwear_colors': ['black', 'crimson', 'charcoal', 'rust'],
            'headwear_accessories': ['bandana', 'hood', 'none'], 'back_accessories': ['none', 'travel_pack'],
        },
        'bandit_archer': {
            'display_name': 'Bandit Archer', 'base_skin_id': '',
            'face_styles': ['stern', 'scar', 'calm'],
            'hairstyles': ['short', 'mohawk', 'shaggy', 'buzz', 'ponytail', 'none'],
            'facial_hairs': ['none', 'stubble', 'short_beard'],
            'tops': ['vest', 'cloak_tunic', 'gambeson'], 'top_primary_colors': ['charcoal', 'black', 'forest', 'rust', 'brown'],
            'top_accent_colors': ['crimson', 'rust', 'charcoal'], 'bottoms': ['breeches', 'reinforced', 'trousers'],
            'bottom_colors': ['black', 'charcoal', 'brown'], 'footwears': ['boots', 'heavy_boots'], 'footwear_colors': ['black', 'charcoal'],
            'outerwears': ['cloak', 'bandolier', 'belt'], 'outerwear_colors': ['black', 'charcoal', 'crimson'],
            'headwear_accessories': ['hood', 'bandana'], 'back_accessories': ['quiver'],
        },
        'bandit_leader': {
            'display_name': 'Bandit Leader', 'base_skin_id': '',
            'height_min': 1.00, 'height_max': 1.04,
            'face_styles': ['scar', 'stern'],
            'hairstyles': ['mohawk', 'long', 'ponytail', 'shaggy', 'short'],
            'facial_hairs': ['short_beard', 'full_beard', 'mustache', 'none'],
            'tops': ['brigandine', 'cloak_tunic'], 'top_primary_colors': ['black', 'crimson', 'charcoal'],
            'top_accent_colors': ['crimson', 'gold', 'rust'], 'bottoms': ['reinforced'],
            'bottom_colors': ['black', 'charcoal'], 'footwears': ['heavy_boots'], 'footwear_colors': ['black'],
            'outerwears': ['cloak', 'shoulder_cape'], 'outerwear_colors': ['crimson', 'black'],
            'headwear_accessories': ['bandana', 'hood', 'ranger_hat'], 'back_accessories': ['travel_pack', 'none'],
        },
        'woodcutter': {
            'display_name': 'Woodcutter', 'base_skin_id': '',
            'height_min': 0.99, 'height_max': 1.04,
            'face_styles': ['calm', 'smiling', 'stern'],
            'facial_hairs': ['stubble', 'short_beard', 'full_beard', 'none'],
            'tops': ['shirt', 'vest', 'tunic'], 'top_primary_colors': ['rust', 'crimson', 'forest', 'ochre'],
            'top_accent_colors': ['brown', 'tan', 'charcoal'], 'bottoms': ['trousers', 'reinforced'],
            'bottom_colors': ['brown', 'charcoal', 'slate'], 'footwears': ['heavy_boots', 'boots'], 'footwear_colors': ['brown', 'black'],
            'outerwears': ['belt', 'bandolier', 'none'], 'outerwear_colors': ['brown', 'tan'],
            'headwear_accessories': ['wool_cap', 'none'], 'back_accessories': ['tool_pack', 'none'],
        },
        'miner': {
            'display_name': 'Miner', 'base_skin_id': '',
            'face_styles': ['stern', 'calm', 'aged'],
            'facial_hairs': ['stubble', 'short_beard', 'full_beard', 'mustache', 'none'],
            'tops': ['shirt', 'vest', 'gambeson'], 'top_primary_colors': ['slate', 'charcoal', 'brown', 'ochre'],
            'top_accent_colors': ['tan', 'ochre', 'charcoal'], 'bottoms': ['reinforced', 'trousers'],
            'bottom_colors': ['charcoal', 'slate', 'brown'], 'footwears': ['heavy_boots', 'boots'], 'footwear_colors': ['black', 'charcoal'],
            'outerwears': ['belt', 'bandolier', 'leather_apron'], 'outerwear_colors': ['brown', 'charcoal'],
            'headwear_accessories': ['smith_goggles', 'bandana', 'wool_cap'], 'back_accessories': ['tool_pack'],
        },
        'blacksmith': {
            'display_name': 'Blacksmith', 'base_skin_id': '',
            'height_min': 0.99, 'height_max': 1.04,
            'face_styles': ['stern', 'calm', 'aged', 'scar'],
            'facial_hairs': ['short_beard', 'full_beard', 'mustache', 'stubble', 'none'],
            'tops': ['apron', 'shirt', 'vest'], 'top_primary_colors': ['charcoal', 'brown', 'slate', 'rust'],
            'top_accent_colors': ['brown', 'ochre', 'tan'], 'bottoms': ['reinforced', 'trousers'],
            'bottom_colors': ['charcoal', 'black', 'brown'], 'footwears': ['heavy_boots', 'boots'], 'footwear_colors': ['black', 'brown'],
            'outerwears': ['leather_apron', 'belt'], 'outerwear_colors': ['brown', 'charcoal', 'tan'],
            'headwear_accessories': ['smith_goggles', 'bandana', 'none'], 'back_accessories': ['none', 'tool_pack'],
        },
        'builder': {
            'display_name': 'Builder', 'base_skin_id': '',
            'face_styles': ['calm', 'smiling', 'stern'],
            'facial_hairs': ['none', 'stubble', 'short_beard'],
            'tops': ['vest', 'shirt', 'apron'], 'top_primary_colors': ['ochre', 'tan', 'linen', 'slate'],
            'top_accent_colors': ['brown', 'ochre', 'charcoal'], 'bottoms': ['trousers', 'reinforced'],
            'bottom_colors': ['brown', 'slate', 'tan'], 'footwears': ['boots', 'heavy_boots'], 'footwear_colors': ['brown', 'tan'],
            'outerwears': ['belt', 'leather_apron'], 'outerwear_colors': ['brown', 'tan'],
            'headwear_accessories': ['bandana', 'wool_cap', 'none'], 'back_accessories': ['tool_pack'],
        },
    }
    written = []
    for role_id, overrides in roles.items():
        data = {'role_id': role_id, **common, **overrides}
        path = presets_dir / f'{role_id}.json'
        path.write_text(json.dumps(data, indent=2) + '\n', encoding='utf-8', newline='\n')
        written.append(path)
    return written


def generate(output):
    human = output / 'creatures/human'
    (human / 'appearance').mkdir(parents=True, exist_ok=True)
    definition = json.loads((ROOT / 'models/creatures/human/creature.json').read_text())
    identifier = definition['visual'].get('geometry', 'geometry.human')
    for body in BODIES:
        for style in HAIR:
            geometry = export_geometry(model_for(body, style), identifier)
            desc = geometry[identifier] if identifier in geometry else geometry['minecraft:geometry'][0]['description']
            desc.update(
                human_rig_version=2,
                model_scale=.9,
                semantic_bindings={
                    'pelvis': 'waist', 'spine': 'spine',
                    'right_elbow': 'rightForearm', 'left_elbow': 'leftForearm',
                    'right_knee': 'rightShin', 'left_knee': 'leftShin',
                    'right_foot': 'rightFoot', 'left_foot': 'leftFoot',
                },
            )
            (human / 'appearance' / f'{body}_{style}.geo.json').write_text(
                json.dumps(geometry, indent=2) + '\n', encoding='utf-8', newline='\n'
            )
        for outfit in ('human', 'human_adventurer', 'human_guard'):
            folder = human if outfit == 'human' else output / 'skins' / outfit
            (folder / 'textures').mkdir(parents=True, exist_ok=True)
            for color in COLORS:
                paint(body, outfit, color).save(folder / 'textures' / f'appearance_{body}_{color}.png')

    layer_files = _paint_modular_layers(human)
    accessory_files = _generate_accessories(human)
    preset_files = _generate_role_presets(output)

    files = [*human.glob('appearance/*'), *human.glob('textures/appearance_*.png'),
             *layer_files, *accessory_files, *preset_files]
    for outfit in ('human_adventurer', 'human_guard'):
        files.extend((output / 'skins' / outfit / 'textures').glob('appearance_*.png'))

    manifest = {
        'schema': 'player-appearance-assets.v2',
        'source_sha256': hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
        **source_context(ROOT, 'human'),
        'files': {p.relative_to(output).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                  for p in sorted(set(files))},
    }
    (human / 'appearance_manifest.json').write_text(
        json.dumps(manifest, indent=2) + '\n', encoding='utf-8', newline='\n'
    )
    return manifest


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--output', type=Path, default=ROOT / 'models')
    a = p.parse_args()
    result = generate(a.output)
    print('Generated', len(result['files']), 'player appearance assets')
