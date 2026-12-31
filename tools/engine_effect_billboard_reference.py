"""Verify the explicit unlit effect helper against its actual framebuffer."""

import argparse
import json
import math
from pathlib import Path

from engine_legacy_fp_reference import decode_png_rgba, require, sha256
from engine_legacy_held_carrier_reference import creature_gain_from_pair, sky_light_scale

PAIRS = ((0, 0), (0, 1), (1, 0), (0, 0))
POINTS = ((159, 77), (189, 128), (87, 179))
ALBEDO = (192, 128, 64, 255)
GLOW = (96, 96, 64, 255)


def check_image(path, expected):
    payload = Path(path).read_bytes()
    width, height, pixels = decode_png_rgba(payload)
    require((width, height) == (256, 256), "effect framebuffer profile mismatch")
    probes = []
    for x, gl_y in POINTS:
        u, v = (x + .5 - 25.6) / 204.8, (gl_y + .5 - 25.6) / 204.8
        margin = min(1-u, u-v, v) if u >= v else min(1-v, v-u, u)
        require(margin >= .12, "effect probe is outside the source triangle interior")
        y = height - 1 - gl_y
        offset = (y * width + x) * 4
        actual = tuple(pixels[offset:offset + 4])
        require(actual[3] == expected[3] and all(abs(a-b) <= 2 for a, b in zip(actual[:3], expected[:3])),
                "normal effect/lit framebuffer disagrees with independent material RGB")
        probes.append(dict(pixel_gl=[x, gl_y], actual_rgba=actual, expected_rgba=expected, margin=margin))
    return dict(sha256=sha256(payload), probes=probes), pixels


def verify(report_path):
    raw = Path(report_path).read_bytes()
    report = json.loads(raw)
    require(report['schema'] == 's5.04.effect-billboard-field-driver.v1' and report['status'] == 'PASS',
            "missing successful actual effect driver")
    effect = report['effect_billboard']
    require(effect['status'] == 'PASS' and effect['authored_albedo'] == list(ALBEDO)
            and effect['authored_tint'] == [.5, .75, 1, 1] and len(effect['rows']) == 4,
            "effect witness source profile differs")
    environment = effect['environment']
    rows, first, last = [], None, None
    program = texture = None
    for index, (row, pair) in enumerate(zip(effect['rows'], PAIRS, strict=True)):
        require(row['phase'] == index and row['preceding_world_pair'] == list(pair)
                and row['actual_effect_pair'] == list(pair) and row['issue_count'] == 1
                and row['actual_effect_lit_enabled'] == 0 and row['restored_world_lit_enabled'] == 1
                and row['draw_and_uniforms_match'] is True and row['passed'] is True,
                "ordinary effect must disable field gain at its issue and restore the lit program")
        require(type(row['actual_program']) is int and row['actual_program'] > 0
                and type(row['actual_texture']) is int and row['actual_texture'] > 0,
                "missing linked program or actual texture")
        if index == 0:
            program, texture = row['actual_program'], row['actual_texture']
        require((program, texture) == (row['actual_program'], row['actual_texture']),
                "field phases changed the source program or material")
        expected_env = dict(min_ambient=environment['min_ambient'], day_factor=environment['day_night_factor'],
                            night_factor=environment['moon_night_factor'], sky_scale=sky_light_scale(environment))
        require(all(math.isfinite(row['actual_environment'][key])
                    and abs(row['actual_environment'][key] - value) <= 1e-6 for key, value in expected_env.items()),
                "actual shader environment differs from authored world inputs")
        gain = creature_gain_from_pair(pair, environment)
        lit = tuple(math.floor(c * gain + .5) for c in ALBEDO[:3]) + (255,)
        before, _ = check_image(row['lit_before_image'], lit)
        glow, pixels = check_image(row['image'], GLOW)
        after, _ = check_image(row['lit_after_image'], lit)
        if index == 0:
            first = pixels
            require(abs(GLOW[0] - math.floor(GLOW[0] * gain + .5)) > 2,
                    "dark world gain cannot distinguish intended unlit output")
        last = pixels
        rows.append(dict(phase=index, preceding_pair=pair, field_gain=gain, lit_before=before, glow=glow, lit_after=after))
    require(first == last and len(first) == 256 * 256 * 4, "full effect framebuffer did not restore exactly")
    return dict(schema='s5.04.effect-billboard-field-reference.v1', passed=True, rows=rows,
                full_frame_exact_restore_bytes=len(first), report_sha256=sha256(raw),
                scope='Actual normal glow/effect helper and explicit field independence only; native admission, other UI/static/fog/backend and full S5.04 remain separate.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--report', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    try:
        result = verify(args.report)
    except (OSError, ValueError, KeyError, TypeError, IndexError) as error:
        result = dict(schema='s5.04.effect-billboard-field-reference.v1', passed=False, error=str(error))
    with args.output.open('x', encoding='utf-8') as output:
        output.write(json.dumps(result, indent=2) + '\n')
    return 0 if result['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
