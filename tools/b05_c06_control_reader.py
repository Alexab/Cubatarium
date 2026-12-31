"""Read exact B05 C06 evidence; does not execute engine or qualify C08."""
import argparse
import copy
import hashlib
import json
import pathlib
import subprocess


def reference(path):
    value = path.read_bytes()
    return dict(path=str(path.resolve()), sha256=hashlib.sha256(value).hexdigest(), bytes=len(value))


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def verify(ref):
    path = pathlib.Path(ref['path'])
    assert reference(path) == ref, str(path)
    return path


def intent_ok(value):
    h = value.get('hold_intent', {})
    slots = h.get('slots', [])
    first = [s for s in slots if s.get('first_mesh')]
    return (h.get('present') is True and h.get('epoch') == h.get('expected_epoch') and
            h.get('generation', 0) > 0 and h.get('generation') == h.get('expected_generation') and
            h.get('visual_owned') is True and h.get('visual_attempt', 0) > 0 and
            h.get('visual_deadline_ms', 0) > 0 and h.get('scheduler_live') == 0 and
            len(slots) == 4 and len({s['kind'] for s in slots}) == 4 and len(first) == 1 and
            first[0]['pending'] is True and first[0]['cy'] == 0 and
            first[0]['priority'] == 100 and first[0]['scan_full_focus'] is False and
            all(s['pending'] is False for s in slots if not s['first_mesh']))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--controls', type=pathlib.Path, required=True)
    parser.add_argument('--output', type=pathlib.Path, required=True)
    args = parser.parse_args()
    assert not args.output.exists(), 'fresh reader output required'
    root = pathlib.Path.cwd()
    docs = root / 'docs/streaming'
    base = args.controls.resolve()
    summary = read(base / 'summary.json')
    assert summary['status'] == 'PASS_SCOPED_E01_OMISSION_RESTORATION_AND_COMMON_FIXTURE'
    source = root / 'src/World/Streaming/ChunkEmergeCoordinator.cpp'
    original = (base / 'original-coordinator.cpp').read_bytes()
    omitted = (base / 'omitted-coordinator.cpp').read_bytes()
    marker = b'  const auto &store=world.GetColumnRecords();'
    assert original.count(marker) == 1
    assert omitted == original.replace(marker, b'  if(kind==ColumnRecordProducerKind::CoordinatorSoftHeld)return {};\n' + marker, 1)
    assert source.read_bytes() == original
    verify(read(base / 'source-restoration.json')['source'])
    for label in ['omission-build', 'restoration-build', 'restored', 'common-birth']:
        outcome = read(base / label / 'outcome.json')
        assert outcome['exit_code'] == 0 and not outcome['timeout'], label
        verify(outcome['stdout'])
        verify(outcome['stderr'])
    negative = read(base / 'omission.json')
    restored = read(base / 'restored.json')
    omitted_outcome = read(base / 'omission/outcome.json')
    assert omitted_outcome['exit_code'] == 1 and not omitted_outcome['timeout']
    verify(omitted_outcome['stdout'])
    verify(omitted_outcome['stderr'])
    assert negative['status'] == 'FAIL' and negative['passed'] is False
    assert negative['semantic_source_before_node'] is False
    assert restored['passed'] is True and restored['semantic_source_before_node'] is True
    for value in [negative, restored]:
        assert 'exception' not in value and value['common_source_before_node'] is True
        assert value['data_preserved'] is True and value['consumer']['held'] is True
        assert value['request_sizes'] == [32, 32, 304] and intent_ok(value)
    assert negative['hold_intent']['slots'] == restored['hold_intent']['slots']
    mutations = []
    for field, replacement in [('priority', 101), ('pending', False), ('cy', 1), ('scan_full_focus', True)]:
        changed = copy.deepcopy(restored)
        next(s for s in changed['hold_intent']['slots'] if s['first_mesh'])[field] = replacement
        assert not intent_ok(changed)
        mutations.append(field)
    for field in ['generation', 'epoch', 'visual_attempt', 'scheduler_live']:
        changed = copy.deepcopy(restored)
        changed['hold_intent'][field] = 0 if field == 'visual_attempt' else changed['hold_intent'][field] + 1
        assert not intent_ok(changed)
        mutations.append(field)
    common = read(base / 'common-birth.json')
    assert [x['id'] for x in common['cases'] if x['passed']] == ['D1', 'D2', 'D3', 'D4', 'D5']
    layout = common['layout_before_gate']
    assert layout['root_supported'] and layout['stl_update'] == 202609
    assert layout['node'] == layout['sentinel'] == 304 and layout['fixed_source'] == 344
    assert layout['root_objects'][0] == 19744 and layout['root_coallocated'][0] == 19760
    context_path = docs / 'S4_02_B05_C06_COORDINATOR_CONTEXT_PROGRESS_2026_12_11.json'
    context = read(context_path)
    raw_context = read(verify(context['raw']))
    verify(context['outcome'])
    verify(context['binary'])
    assert all(x['passed'] for x in raw_context['cases']) and len(raw_context['cases']) == 6
    groups = {x['id']: x['detail'] for x in raw_context['cases']}
    assert len(groups['K02']['rejected']) == 23 and len(groups['K05']['factory_states']) == 12
    assert all(x['rejected'] and x['query_requests'] == 0 for x in groups['K05']['factory_states'])
    assert groups['K01']['passive_requests'] == groups['K04']['foreign_requests'] == groups['K04']['missing_requests'] == groups['K06']['expired_query_requests'] == 0
    dependencies = ['src/World/Streaming/ChunkEmergeCoordinator.cpp', 'src/World/Streaming/ColumnRecord.h',
                    'src/World/Streaming/ColumnRecordBirthSource.h', 'src/World/Streaming/ColumnFlowExecutor.cpp',
                    'src/World/Core/World.cpp', 'src/Core/Memory']
    assert not subprocess.check_output(['git', 'diff', context['tested_head'], '--', *dependencies], text=True).strip()
    abi_path = docs / 'STL_202609_QUALIFICATION_PROGRESS_2026_12_11.json'
    abi = read(abi_path)
    for ref in abi['sources']:
        verify(ref)
    verify(abi['summary'])
    for row in abi['rows']:
        assert row['process_ok'] and row['status'].startswith('PASS')
        verify(row['raw'])
        verify(row['outcome'])
    result = dict(status='PASS_B05_C06_CONTROLS_CONTEXTS_PASSIVE_PRICING', C06_complete=True,
                  B05_complete=False, C08_complete=False, full_S0_S6_complete=False,
                  controls=reference(base / 'summary.json'), context=reference(context_path),
                  abi=reference(abi_path), source=reference(source), layout=layout,
                  control_artifacts=[reference(base / name) for name in [
                      'omission.json', 'restored.json', 'common-birth.json',
                      'original-coordinator.cpp', 'omitted-coordinator.cpp',
                      'omitted-world-owned-storage.exe', 'restored-world-owned-storage.exe',
                      'source-restoration.json', 'omission/outcome.json', 'restored/outcome.json',
                      'common-birth/outcome.json', 'omission-build/outcome.json', 'restoration-build/outcome.json']],
                  negative_intent=negative['hold_intent'], restored_intent=restored['hold_intent'],
                  reader_negative_controls=mutations, dependency_join='Exact relevant production source unchanged since context receipt',
                  original_contract=reference(docs / 'S4_02_A05_N14_M04_II_B05_COORDINATOR_WRITERS_CONTRACT_2026_12_11.json'))
    args.output.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(result['status'])


if __name__ == '__main__':
    main()
