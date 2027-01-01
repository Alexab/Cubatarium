"""Player geometry, UV, modular layers, accessories, deterministic generation and regressions."""
import unittest, tempfile, json, hashlib
from PIL import Image
from pathlib import Path
from generate_player_appearance import (
    generate, model_for, hair_cubes, BODIES, HAIR, COLORS,
    FACE_STYLES, FACIAL_HAIRS, TOPS, BOTTOMS, FOOTWEARS, OUTERWEARS, ROOT,
)
from creaturegen import pipeline
from creaturegen.anatomy import build_model


class PlayerAppearanceTests(unittest.TestCase):
    def test_rig_and_physics_contract(self):
        base = build_model(pipeline.load_recipe('human'))
        for body in BODIES:
            for hair in HAIR:
                model = model_for(body, hair)
                by_name = {b.name: b for b in model.bones}
                for b in base.bones:
                    self.assertEqual(b.pivot, by_name[b.name].pivot, b.name)
                for side in ('right', 'left'):
                    self.assertEqual(by_name[side + 'Leg'].parent, 'waist')
                    self.assertEqual(by_name[side + 'Forearm'].parent, side + 'Arm')
                    self.assertEqual(by_name[side + 'Shin'].parent, side + 'Leg')
                    self.assertEqual(by_name[side + 'Item'].parent, side + 'Hand')
                    self.assertEqual(by_name[side + 'Foot'].parent, side + 'Shin')
                self.assertAlmostEqual(
                    max(c.top() for b in model.bones if b.name != 'hair' for c in b.cubes) * .9 / 16, 1.8
                )
                self.assertEqual(model.bones[-1].parent, 'head')
                if hair == 'none':
                    self.assertEqual(len(model.bones[-1].cubes), 0)
                else:
                    self.assertGreater(len(model.bones[-1].cubes), 0)
                for c in model.cubes():
                    u, v = c.uv
                    w, h, d = c.size
                    self.assertLessEqual(u + 2 * (w + d), 256)
                    self.assertLessEqual(v + h + d, 256)
        male = next(b for b in model_for('male', 'short').bones if b.name == 'rightArm').cubes[0]
        female = next(b for b in model_for('female', 'short').bones if b.name == 'rightArm').cubes[0]
        self.assertEqual(male.size[0], 4)
        self.assertEqual(female.size[0], 3)

    def test_hair_uv_islands(self):
        boxes = list(hair_cubes().values())
        for i, a in enumerate(boxes):
            u, v = a.uv
            w, h, d = a.size
            self.assertGreaterEqual(v, 128)
            self.assertLessEqual(u + 2 * (w + d), 256)
            self.assertLessEqual(v + h + d, 256)
            for b in boxes[i + 1:]:
                x, y = b.uv
                bw, bh, bd = b.size
                self.assertFalse(u < x + 2 * (bw + bd) and x < u + 2 * (w + d) and v < y + bh + bd and y < v + h + d)

    def test_segmented_forearms_keep_visible_skin(self):
        recipe = pipeline.load_recipe('human')
        face = pipeline.palette_for_recipe(recipe, pipeline._load_palettes())['face']
        for body in BODIES:
            cube = next(b for b in model_for(body, 'short').bones if b.name == 'rightForearm').cubes[0]
            u, v = cube.uv
            w, h, d = cube.size
            for outfit in ('human', 'human_adventurer', 'human_guard'):
                folder = ROOT / 'models' / ('creatures' if outfit == 'human' else 'skins') / outfit
                with Image.open(folder / 'textures' / f'appearance_{body}_chestnut.png') as image:
                    color = image.getpixel((u + d + w // 2, v + d + h // 2))[:3]
                    self.assertLess(max(abs(a - b) for a, b in zip(color, face)), 25, (body, outfit, color, face))

    def test_modular_layers_and_role_presets_published(self):
        layers = ROOT / 'models/creatures/human/layers'
        self.assertTrue((layers / 'base/hair_all.png').is_file())
        for body in BODIES:
            with Image.open(layers / f'base/{body}_skin.png') as img:
                self.assertEqual(img.size, (256, 256))
            for top in TOPS:
                self.assertTrue((layers / f'top/{body}_{top}_primary.png').is_file())
                self.assertTrue((layers / f'top/{body}_{top}_accent.png').is_file())
            for bottom in BOTTOMS:
                self.assertTrue((layers / f'bottom/{body}_{bottom}.png').is_file())
            for fw in FOOTWEARS:
                self.assertTrue((layers / f'footwear/{body}_{fw}.png').is_file())
            for ow in OUTERWEARS:
                self.assertTrue((layers / f'outerwear/{body}_{ow}.png').is_file())
        for st in FACE_STYLES:
            self.assertTrue((layers / f'face/style_{st}.png').is_file())
        for fh in FACIAL_HAIRS:
            self.assertTrue((layers / f'facial_hair/{fh}.png').is_file())
        presets = list((ROOT / 'models/skins/role_presets').glob('*.json'))
        self.assertGreaterEqual(len(presets), 16)

    def test_deterministic_export_and_published_payload(self):
        with tempfile.TemporaryDirectory() as a, tempfile.TemporaryDirectory() as b:
            x = generate(Path(a))
            y = generate(Path(b))
            self.assertEqual(x, y)
            published = json.loads((ROOT / 'models/creatures/human/appearance_manifest.json').read_text(encoding='utf-8'))
            self.assertEqual(x['files'].keys(), published['files'].keys())
            same_encoder = all(x['toolchain'][key] == published['toolchain'][key] for key in ('Pillow', 'Pillow_zlib'))
            for p, sha in x['files'].items():
                with self.subTest(path=p):
                    expected = ROOT / 'models' / p
                    actual = Path(a) / p
                    self.assertEqual(hashlib.sha256(expected.read_bytes()).hexdigest(), published['files'][p])
                    self.assertEqual(hashlib.sha256(actual.read_bytes()).hexdigest(), sha)
                    self.assertEqual(actual.read_bytes(), (Path(b) / p).read_bytes())
                    if not p.endswith('.png') or same_encoder:
                        self.assertEqual(sha, published['files'][p])
                        continue
                    with Image.open(expected) as original, Image.open(actual) as candidate:
                        for image in (original, candidate):
                            self.assertEqual((image.format, image.mode, image.n_frames), ('PNG', 'RGBA', 1))
                        self.assertEqual(original.size, candidate.size)
                        self.assertEqual(original.info, candidate.info)
                        self.assertEqual(original.tobytes(), candidate.tobytes())

    def test_all_legacy_geometry_atlas_pairs_have_painted_faces(self):
        pairs = 0
        for body in BODIES:
            for hair in HAIR:
                model = model_for(body, hair)
                for outfit in ('human', 'human_adventurer', 'human_guard'):
                    folder = ROOT / 'models' / ('creatures' if outfit == 'human' else 'skins') / outfit
                    for color in COLORS:
                        with Image.open(folder / 'textures' / f'appearance_{body}_{color}.png') as image:
                            self.assertEqual(image.size, model.texture_size)
                            for cube in model.cubes():
                                u, v = cube.uv
                                w, h, d = cube.size
                                centres = [
                                    (u + d // 2, v + d + h // 2),
                                    (u + d + w // 2, v + d + h // 2),
                                    (u + d + w + d // 2, v + d + h // 2),
                                    (u + 2 * d + w + w // 2, v + d + h // 2),
                                    (u + d + w // 2, v + d // 2),
                                    (u + d + w + w // 2, v + d // 2),
                                ]
                                for point in centres:
                                    self.assertEqual(image.getpixel(point)[3], 255, (body, hair, outfit, color, cube.name, point))
                        pairs += 1
        self.assertEqual(pairs, len(BODIES) * len(HAIR) * 3 * len(COLORS))


if __name__ == '__main__':
    unittest.main()
