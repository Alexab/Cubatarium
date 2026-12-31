"""Join selected visual owners within each pinned Release observation only."""
import hashlib
import json
from copy import deepcopy
from pathlib import Path
from a09_gl_owner_join import BUFFERS, IMAGES, desktop
from a09_dynamic_stores import join

DOC = Path(__file__).resolve().parents[1]
ROOT = DOC.parents[1]
SPEC = json.loads((DOC / 'S4_02_A09_VISUAL_WINDOW_2026_12_13.json').read_bytes())


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def pinned(path, digest):
    raw = path.read_bytes()
    check(hashlib.sha256(raw).hexdigest() == digest, path.name)
    return json.loads(raw.decode('utf-8-sig'))


def total(row, fields):
    return sum(row[key] for key in fields.split())


def compose(v, phase):
    check(v['phase'] == phase and v['entrypoint'] == 'flight', 'phase')
    actors = v['actor_storage']
    models = v['shared_visual_source_storage']
    owners = v['retained_visual_asset_storage']
    textures = v['shared_texture_source_storage']
    icons = v['creature_item_icon_storage']
    objects = v['object_icon_storage']
    service = v['inventory_icon_service_storage']
    check(all(r['status'] == 'PASS' for r in (models, owners, textures, icons, objects, service))
          and not owners['unmeasured_references'] and not owners['nonowning_meshes'], 'coverage')
    check(actors['supported'] and actors['unique_sources'] ==
          actors['cache_sources'] + actors['sources'] - actors['shared_sources']
          and actors['selected_bytes'] == total(actors, 'local_bytes shared_backing poses matrices bounds '
              'cache_bytes control_bytes scratch_bytes hierarchy_bytes skin_bytes clip_bytes name_bytes'), 'actor')
    assets = owners['assets']
    palette = assets['palette']
    check(palette['detached'] == actors['palettes'] == palette['references']['world']
          and not palette['cached'] and palette['references']['queue'] <= palette['detached'], 'palette')
    cached = 0
    for kind in ('gltf', 'rigid', 'items', 'bones'):
        m, row = models[kind], assets[kind]
        check(m['supported'] and m['live'] == row['cached'] == row['references']['cache']
              and m['cpu_bytes'] == total(m, 'table_bytes control_bytes payload_bytes'), 'cache')
        external = sum(row['references'].values()) - row['references']['cache']
        check(row['shared'] <= row['cached'] and row['shared'] + row['detached'] <= external
              and (not external or row['shared'] or row['detached']), 'alias')
        cached += m['cpu_bytes']
    check(textures['geometry_shares_creature_storage'] and
          all(textures[k]['supported'] for k in ('creature', 'items')), 'texture')
    check(all(x['bindings_match'] for x in (objects, icons, service))
          and service['factory_owner'] and service['aliases'] == 3 and objects['owners'] == 1
          and service['cpu_bytes'] == total(service, 'service_request path_bytes manifest_bytes job_bytes '
                                               'readback_state_bytes pack_buffer_bytes')
          and objects['cpu_bytes'] == total(objects, 'block_queue_bytes block_table_bytes cache_bytes '
                                                'object_queue_bytes object_table_bytes source_bytes')
          and icons['cpu_bytes'] == sum(icons[k]['cpu_bytes'] for k in
                                      ('creature', 'item', 'creature_preview', 'item_preview')), 'icons')
    gpu = models['creature_gpu']
    cpu = dict(actors=actors['selected_bytes'], model_caches=cached,
               detached=sum(total(r, 'detached_control_bytes detached_payload_bytes') for r in assets.values()),
               queue=owners['queue_bytes'], legacy_tables=owners['legacy_table_bytes'],
               mesh_tables=gpu['table_bytes'],
               texture_tables=sum(total(textures[k], 'table_bytes control_bytes') for k in ('creature', 'items')),
               icon_service=service['cpu_bytes'], object_icons=objects['cpu_bytes'], other_icons=icons['cpu_bytes'])
    return dict(cpu=cpu, selected_cpu=sum(cpu.values()), observer_excluded=owners['observer_bytes'],
                palette_owners=palette['detached'], palette_queue_refs=palette['references']['queue'],
                mesh_buffer_bytes=total(gpu, 'vertex_bytes index_bytes'),
                texture_rgba_bytes={k: textures[k]['rgba_bytes'] for k in ('creature', 'items')})


def classify(results, separate, extra):
    observed = {}
    for kind, names in [('buffers', BUFFERS), ('images', IMAGES)]:
        rows = {}
        for name in sorted(names):
            runs = [k for k, r in results.items() if name in r['active_' + kind]]
            if runs:
                rows[name] = dict(shutdown=runs)
            elif separate.get(name):
                rows[name] = dict(separate=separate[name])
            elif name == 'greedy_batch':
                pool = extra[name]
                check(pool['shared_pool']['objects'] > 0 and not pool['separate_objects'], 'pool')
                rows[name] = dict(alias=pool['scope'])
            else:
                check(extra.get(name, 0) > 0, 'missing role')
                rows[name] = dict(separate_bytes=extra[name])
        observed[kind] = rows
    return observed


def graphics(inputs, rejected):
    historical = inputs['GL_OWNER_JOIN']['result']
    extra = inputs['GL_ROLES']['result']['observed']
    ref, = (r for r in inputs['ITEM_FRAME']['logs'] if r['path'].endswith('desktop-normal-shutdown.json'))
    report = pinned(Path(ref['path']), ref['sha256'])
    results = dict(historical['results'], item_frame=desktop(report))
    check(len(results) == 8 and len(BUFFERS) == 66 and len(IMAGES) == 25, 'role set')
    separate = historical['separate_observations']
    roles = classify(results, separate, extra)
    for reason in ('missing role', 'pool'):
        bad = deepcopy(extra)
        if reason == 'pool':
            bad['greedy_batch']['separate_objects'] = 2
        else:
            del bad['greedy_compute']
        try:
            classify(results, separate, bad)
        except ValueError as exc:
            check(str(exc) == reason, 'unexpected role failure')
            rejected.append(reason)
        else:
            raise RuntimeError(reason)
    counts = {key: sum(key in r for rows in roles.values() for r in rows.values())
              for key in ('shutdown', 'separate', 'separate_bytes', 'alias')}
    return dict(roles=roles, counts=counts, item_frame=results['item_frame'],
                dynamic_subset=join(report), physical_retirement='W58 FAIL')


def main():
    inputs = {k: pinned(DOC / f'S4_02_A09_{k}_PROGRESS_2026_12_13.json', h)
              for k, h in SPEC['inputs'].items()}
    groups = inputs['PROVIDER_WINDOW']['result']['groups']
    ids = groups['W38-W50']['ids'] + groups['W59-W71']['ids']
    check(len(ids) == 26 and set(ids) == set(SPEC['rows']), 'groups')
    original = {}
    for key in ids:
        ref = SPEC['rows'][key]
        cert = pinned(DOC / ref['certificate'], ref['sha256'])
        check(f'_{key}_' in ref['certificate'] and 'SCOPED_' in cert['status']
              and 'PASS' in cert['status'] and cert['remaining'], key)
        original[key] = cert['status']
    rig = inputs['RIGS']['result']
    base = ROOT / 'build/desktop-msvc/s4-blockmerge-source/a09-rigs-r1'
    phases = {}
    for phase in SPEC['phases']:
        name = f'actor-domain/flight-{phase}.json'
        v = pinned(base / name, rig['hashes'][name.replace('/', chr(92))])
        check(v['actor_storage'] == rig['phases'][phase], 'rig')
        phases[phase] = compose(v, phase)
    check(phase == 'terminal' and phases[phase]['palette_queue_refs'] > 0, 'terminal')
    rejected = []
    for reason, path in {
        'phase': 'phase', 'palette': 'retained_visual_asset_storage.assets.palette.detached',
        'alias': 'retained_visual_asset_storage.assets.gltf.shared',
        'cache': 'shared_visual_source_storage.gltf.cpu_bytes',
        'actor': 'actor_storage.selected_bytes', 'icons': 'inventory_icon_service_storage.cpu_bytes',
        'texture': 'shared_texture_source_storage.geometry_shares_creature_storage'
    }.items():
        bad = deepcopy(v)
        node = bad
        *parents, field = path.split('.')
        for parent in parents:
            node = node[parent]
        node[field] = 'menu' if reason == 'phase' else 0
        try:
            compose(bad, phase)
        except ValueError as exc:
            check(str(exc) == reason, 'unexpected failure')
            rejected.append(reason)
        else:
            raise RuntimeError(reason)
    result = dict(phases=phases, graphics=graphics(inputs, rejected), rejected=rejected, certificates=original,
                  legacy_pass=rig['legacy_pass'], exit_code=rig['exit_code'],
                  gates={k: groups[k]['gate'] for k in ('W38-W50', 'W59-W71')},
                  scope='Selected CPU requests per historical probe. No transient, physical or cross-run total.')
    out = ROOT / SPEC['artifacts'] / 'result.json'
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(result, indent=2) + '\n', encoding='utf8')
    print({k: r['selected_cpu'] for k, r in phases.items()}, rejected)


if __name__ == '__main__':
    main()
