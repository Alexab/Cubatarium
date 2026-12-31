"""K04.2 input-envelope acceptance; does not qualify whole retry ownership."""
import argparse
import hashlib
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
from engine_build_provenance import source_snapshot, validate_record


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--artifacts', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    b = args.artifacts.resolve()
    refs = {}

    def reference(path):
        path = path.resolve()
        data = path.read_bytes()
        result = dict(path=str(path), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
        refs[str(path)] = result
        return result

    contract_path = ROOT / 'docs/streaming/S4_02_M06_K04_INPUT_ENVELOPE_CONTRACT_2026_12_12.json'
    contract = read(contract_path)
    reference(contract_path)
    old = {}
    for entry in contract['preimages']:
        path = Path(entry['path'])
        actual = reference(path)
        assert actual['bytes'] == entry['bytes'] and actual['sha256'] == entry['sha256']
        name = path.as_posix().split('/preimages/', 1)[1]
        old[name] = path.read_text(encoding='utf-8-sig')
        reference(ROOT / name)

    # Exact original capture and compute loops, with only the pre-input bind.
    name = 'src/World/Lighting/ChunkRelightSnapshot.cpp'
    new = (ROOT / name).read_text(encoding='utf-8-sig')
    insertion = ('  snapshot.AdmittedInputDomain = RelightCaptureInputDomain::Read(\n'
                 '      snapshot.InputProfile, snapshot.Spec, sections);\n')
    assert new.count(insertion) == 1
    assert new.replace(insertion, '') == old[name]
    assert new.index(insertion) < new.index('if (!snapshot.InputContextCaptured')
    assert new.index(insertion) < new.index('std::unordered_set<glm::ivec3, IVec3Hash> targets;')
    name = 'src/World/Lighting/ChunkRelightSnapshot.h'
    header = (ROOT / name).read_text(encoding='utf-8-sig')
    stripped = header.replace('#include "World/Lighting/RelightCaptureInputDomain.h"\n', '')
    stripped = stripped.replace('  const RelightCaptureInputDomain &GetAdmittedInputDomain() const noexcept\n  { return AdmittedInputDomain; }\n', '')
    stripped = stripped.replace('  RelightCaptureInputDomain AdmittedInputDomain;\n', '')
    assert stripped == old[name]
    name = 'src/World/Lighting/AsyncRelightBuilder.cpp'
    assert (ROOT / name).read_text(encoding='utf-8-sig') == old[name]
    descriptor = ROOT / 'src/World/Lighting/RelightCaptureInputDomain.h'
    reference(descriptor)
    reference(ROOT / 'src/Test/RelightCaptureInputDomainFixture.h')
    text = descriptor.read_text()
    for token in ['spec.block_positions.size()', 'spec.known_air_output_sections.size()',
                  'spec.light_sample_output_sections.size()', 'sections?sections->size():0',
                  'profile.IsValid()', 'profile.SliceBounds', 'int64_t(x)-margin',
                  'Multiply(out.columns,9,halo)', 'Multiply(out.targets,27,local)',
                  'Multiply(halo,profile_slices,vertical)', 'std::min(local,vertical)']:
        assert token in text, token
    for forbidden in ['InspectCaptureDomain', 'GetResident', 'ReadSet.size()', 'new ', 'reserve(', 'push_back(']:
        assert forbidden not in text, forbidden

    initial = read(b / 'registration.json')['source']
    assert source_snapshot(ROOT) == initial
    assert read(b / 'unit-build.outcome.json')['exit_code'] == 0
    assert read(b / 'layout.outcome.json')['exit_code'] == 0
    baseline = contract_path.parent.parent.parent / 'build/desktop-msvc/s4-blockmerge-source/n14-m06-k04-input-registration-r1'
    assert read(baseline / 'layout.outcome.json')['exit_code'] == 0
    assert 'UChunkRelightSnapshot\tsize(912)' in (baseline / 'layout.stdout').read_text()
    assert 'UChunkRelightSnapshot\tsize(984)' in (b / 'layout.stdout').read_text()
    for p in [baseline/'layout.outcome.json', baseline/'layout.stdout', b/'layout.outcome.json', b/'layout.stdout', b/'layout.cpp', b/'registration.json', b/'unit-build.outcome.json', b/'unit-build.stdout']:
        reference(p)
    execution = read(b / 'execution.json')
    assert execution['source_sha256'] == initial['sha256'] and execution['source_frozen']
    reference(b / 'execution.json')
    names = ['capture', 'retry', 'ids', 'handoff', 'relight', 'five', 'union', 'marker', 'deferred']
    assert execution['unit_routes'] == names
    for name in names:
        outcome = read(b / (name + '.outcome.json'))
        result = read(b / (name + '.json'))
        assert outcome['exit_code'] == 0 and result['status'] != 'FAIL'
        assert outcome['seconds'] <= 1200
        for suffix in ['.outcome.json', '.json', '.stdout', '.stderr']:
            reference(b / (name + suffix))
    capture = read(b / 'capture.json')
    assert capture['status'] == 'PASS' and capture['captures'] == 30
    assert capture['query_pairs'] == 240 and capture['query_attempts'] == 0
    assert capture['computed_output_sections'] >= 3 and capture['negative_controls'] == 10
    assert capture['layout'] == dict(descriptor=72, snapshot=984)
    assert {(c['profile'], c['shape']) for c in capture['cases']} == {(p,s) for p in range(3) for s in range(10)}
    for case in capture['cases']:
        t, immediate, sky = case['actual']
        bt, bi, br = case['upper']
        assert t <= bt and immediate <= bi and immediate + sky <= br
        assert case['query_attempts'] == 0
        if case['shape'] in [5,6]:
            assert t > 0
        if case['shape'] in [7,8]:
            assert t == immediate == sky == 0
    unit = reference(b / 'tested-world_owned_storage_test.exe')
    assert unit['sha256'] == execution['unit_exe_sha256']
    record = read(b / 'release-provenance.json')
    validate_record(record, initial, b / 'tested-Cubatarium.exe')
    assert read(b / 'desktop.outcome.json')['exit_code'] == 0
    for path in ['release-provenance.json','tested-Cubatarium.exe','desktop.outcome.json','desktop.stdout','desktop.stderr']:
        reference(b / path)
    reference(Path(__file__))
    result = dict(status='PASS_K04_2_ACTUAL_IMMUTABLE_CAPTURE_INPUT_ENVELOPE',
                  source_sha256=initial['sha256'], captures=30, query_pairs=240,
                  query_attempts=0, negative_controls=10, snapshot_fixed_delta=72,
                  original_capture_compute_loops_unchanged=True, original_builder_unchanged=True,
                  gates={k:'PASS' for k in contract['cases']}, references=list(refs.values()),
                  K04_complete=False, whole_N_qualified=False, full_S0_S6_complete=False)
    with args.output.open('x', encoding='utf-8') as stream:
        json.dump(result, stream, indent=2)
        stream.write('\n')
    print(result['status'], len(refs), 'references')


if __name__ == '__main__':
    main()
