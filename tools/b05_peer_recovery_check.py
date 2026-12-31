"""Finite B05 peer-recovery qualification. Run from repository root after LOCAL_ENV.ps1.

--assess-raw reads evidence only. --run builds Release and runs exactly three cases.
Neither mode qualifies the rest of B05 or S0-S6.
"""
import argparse
import hashlib
import json
import pathlib
import shutil
import subprocess
import time


def reference(path):
    payload = path.read_bytes()
    return dict(path=str(path.resolve()), sha256=hashlib.sha256(payload).hexdigest(), bytes=len(payload))


def write(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')


def assess(value, negative=False):
    publication = value.get('publication_after', {})
    target = publication.get('target_demand', {})
    common = {
        'no_exception': 'exception' not in value,
        'original_callback': value.get('passed') is True,
        'original_data': value.get('data_preserved') is True,
        'actual_gl': value.get('actual_gl', {}).get('major', 0) >= 3,
    }
    if negative:
        contexts = target.get('light_input_contexts', [])
        common.update(
            unavailable_input=any(not x.get('present') or x.get('unknown_count', 0) > 0 for x in contexts),
            no_current_publication=publication.get('current_publication') is False,
            no_false_completion=value.get('actual_current_drawable') is False,
        )
    else:
        peers = publication.get('peer_demands', [])
        minus_z = peers[4] if len(peers) == 6 else {}
        handoffs = [peer.get('continuation_owner', {})
                    for stage in value.get('drain_stages', [])
                    for peer in stage.get('publication_operands', {}).get('peer_demands', [])
                    if peer.get('coord') == minus_z.get('coord')]
        common.update({key: publication.get(key) is True for key in
                       ['current_publication', 'current_inputs', 'drawable', 'settled', 'live_binding']})
        common.update(
            peer_edits_preserved=value.get('peer_edits_preserved') is True,
            coverage=target.get('desired_coverage', 0) > 0 and
                     target.get('published_coverage', 0) >= target.get('desired_coverage', 0),
            face_debt_retired=target.get('face_mask') == 0 and target.get('queued_debt') is False,
            both_light_domains=len(target.get('light_input_contexts', [])) == 2 and all(
                x.get('state') == 2 and x.get('input_validation') == 0 and
                x.get('unknown_count') == 0 and x.get('stale_count') == 0
                for x in target.get('light_input_contexts', [])),
            peer_owner_observations=len(publication.get('peer_demands', [])) == 6 and all(
                'continuation_owner' in x for x in publication.get('peer_demands', [])),
            minus_z_recalculated=minus_z.get('settled') is True and minus_z.get('snapshot') is True,
            recovery_handoff=any(x.get('pending_light') or x.get('relight_in_deque') or
                                 x.get('async_light') for x in handoffs),
        )
    return {'pass': all(common.values()), 'gates': common, 'B05_complete': False}


def process(command, directory, timeout):
    started = time.monotonic()
    with (directory / 'stdout.log').open('wb') as stdout, (directory / 'stderr.log').open('wb') as stderr:
        child = subprocess.Popen(command, stdout=stdout, stderr=stderr)
        killed = False
        try:
            code = child.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            killed = True
            child.kill()
            code = child.wait()
    result = dict(command=command, pid=child.pid, exit_code=code, timeout=killed,
                  seconds=time.monotonic() - started,
                  stdout=reference(directory / 'stdout.log'), stderr=reference(directory / 'stderr.log'))
    write(directory / 'outcome.json', result)
    return code == 0 and not killed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--assess-raw', type=pathlib.Path)
    mode.add_argument('--run', type=pathlib.Path, metavar='NEW_ARTIFACT_DIRECTORY')
    parser.add_argument('--negative', action='store_true')
    args = parser.parse_args()
    if args.assess_raw:
        result = assess(json.loads(args.assess_raw.read_text(encoding='utf-8-sig')), args.negative)
        print(json.dumps(result))
        return 0 if result['pass'] else 2
    if args.negative:
        parser.error('--negative applies only to --assess-raw')
    root = pathlib.Path.cwd()
    if subprocess.check_output(['git', 'status', '--porcelain'], text=True).strip():
        parser.error('--run requires committed frozen sources')
    head = subprocess.check_output(['git', 'rev-parse', 'HEAD'], text=True).strip()
    destination = args.run.resolve()
    destination.mkdir(parents=True, exist_ok=False)
    build = destination / 'build'
    build.mkdir()
    command = ['cmake', '--build', 'build/desktop-msvc', '--config', 'Release',
               '--target', 'world_owned_storage_test', '--parallel', '8']
    if not process(command, build, 600):
        write(destination / 'summary.json', dict(status='BUILD_FAILED', tested_head=head, B05_complete=False))
        return 1
    binary = destination / 'tested-world-owned-storage.exe'
    live_binary = root / 'build/desktop-msvc/Release/world_owned_storage_test.exe'
    shutil.copy2(live_binary, binary)
    rows = []
    for label, option, case, negative in [
        ('authority', '--column-coordinator-consumer-edit-halo', 10, False),
        ('cutover', '--column-coordinator-consumer-edit-halo', 11, False),
        ('unknown', '--column-coordinator-consumer-binding', 10, True),
    ]:
        directory = destination / label
        directory.mkdir()
        raw = directory / 'raw.json'
        # Preserve the built executable's DLL lookup directory; the immutable
        # copy is evidence, while this unchanged executable runs the cases.
        ok = process([str(live_binary), option, str(case), '-1', str(raw)], directory, 30)
        result = assess(json.loads(raw.read_text(encoding='utf-8-sig')), negative) if raw.exists() else {'pass': False}
        rows.append(dict(case=label, process_ok=ok, assessment=result,
                         raw=reference(raw) if raw.exists() else None))
    frozen = (head == subprocess.check_output(['git', 'rev-parse', 'HEAD'], text=True).strip() and
              not subprocess.check_output(['git', 'status', '--porcelain'], text=True).strip())
    frozen = frozen and reference(binary)['sha256'] == reference(live_binary)['sha256']
    passed = frozen and all(x['process_ok'] and x['assessment']['pass'] for x in rows)
    write(destination / 'summary.json', dict(status='PASS_PEER_RECOVERY_CASES_ONLY' if passed else 'FAIL',
          tested_head=head, frozen=frozen, executable=reference(binary), rows=rows, B05_complete=False))
    return 0 if passed else 2


if __name__ == '__main__':
    raise SystemExit(main())
