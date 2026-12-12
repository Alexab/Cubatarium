"""I07 current ABI, automatic source values, and actual allocation pricing."""
import copy
import hashlib
import json
import sys
from pathlib import Path

R = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(R / 'tools'))
from engine_build_provenance import source_snapshot, validate_record
B = R / 'build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-creator-c05-i07-r1'
P = B.parent / 'n14-m06-k02-creator-c05-i04-r3'
I = B.parent / 'n14-m06-k02-creator-c05-i05-r1'
refs = {}

def ref(path):
    path = Path(path); data = path.read_bytes()
    value = dict(path=str(path), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
    refs[str(path)] = value
    return value

def exact(value):
    assert ref(value['path']) == value, value['path']

def read(path):
    ref(path)
    return json.loads(Path(path).read_text(encoding='utf-8-sig'))

def layout_checks(layout):
    assert layout['status'] == 'MEASURED_IO_DELIVERY_LAYOUT_ONLY'
    expected = dict(credit_bytes=32, load_job_bytes=248, load_result_bytes=296,
                    buffer_storage_bytes=4680, io_object_bytes=2248,
                    slice_write_source_bytes=56, slice_install_domain_bytes=24,
                    read_source_value_bytes=256, ingress_source_value_bytes=120, scope_value_bytes=24)
    for key, value in expected.items():
        assert layout[key] == value, (key, layout[key])
    for key, value in dict(state_bytes=40, source_bytes=72, manager_bytes=1056,
                           world_bytes=19744, record_payload_bytes=240,
                           block_world_bytes=1608, streamer_bytes=1632).items():
        assert layout['base'][key] == value, key

def main():
    assert not (B / 'verification.json').exists()
    source = source_snapshot(R)
    assert read(B / 'registration.json')['source'] == source
    previous = read(I / 'registration.json')['source']
    delta = sorted(k for k in set(source['files']) | set(previous['files'])
                   if source['files'].get(k) != previous['files'].get(k))
    assert delta == ['src/Test/WorldOwnedStorageTest.cpp'], delta
    for label in ['build', 'layout', 'canonical-build']:
        out = read(B / label / 'outcome.json')
        assert out['exit_code'] == 0 and not out['timeout']
        exact(out['stdout']); exact(out['stderr'])
    for name in ['summary.json', 'canonical-summary.json']:
        value = read(B / name)
        for item in value.values():
            if isinstance(item, dict) and {'path', 'bytes', 'sha256'} <= item.keys():
                exact(item)
    layout = read(B / 'layout/raw.json'); layout_checks(layout)
    prior = read(P / 'registration.json')['source']
    for name in set(prior['files']) | set(source['files']):
        if not name.startswith('src/Test/'):
            assert source['files'].get(name) == prior['files'].get(name), name
    receipt = read(R / 'docs/streaming/S4_02_M06_K02_CREATOR_C05_I04_ACCEPTANCE_2026_12_12.json')
    exact(receipt['verification'])
    verification = read(Path(receipt['verification']['path']))
    accepted = {v['path']: v for v in verification['references']}
    for label in ['async', 'sync', 'original-io', 'original-join']:
        path = P / label / 'raw.json'; exact(accepted[str(path)])
    async_rows = {r['id']: r['detail'] for r in read(P / 'async/raw.json')['cases']}
    sync_rows = {r['id']: r['detail'] for r in read(P / 'sync/raw.json')['cases']}
    assert all(r['ordinary_query_allocations'] == 0 and r['delivery_queries'] == r['preallocation_queries'] == 8 for r in async_rows['A01'])
    assert all(async_rows[k]['ordinary_query_allocations'] == 0 for k in ['A02', 'A03'])
    assert all(sync_rows[k]['ordinary_query_allocations'] == 0 and sync_rows[k]['passive_queries'] == 8 for k in ['S01', 'S02'])
    for label in ['original-io', 'original-join']:
        value = read(P / label / 'raw.json')
        assert value['source_query_count'] == 8 and value['source_query_requests'] == 0
        assert value['strong_owner_counts_unchanged']
    install = sync_rows['S08']['layout']
    assert install['air_ownership_bytes'] == 40
    for key in ['field', 'air', 'chunk', 'decoded', 'counter']:
        assert install[key + '_node_handle_bytes'] == 24
    now = {k: layout[k] for k in ['credit_bytes', 'load_job_bytes', 'load_result_bytes', 'buffer_storage_bytes']}
    before = receipt['layout_before']
    growth = {k: now[k] - before[k] for k in now}
    assert growth == dict(credit_bytes=8, load_job_bytes=16, load_result_bytes=104, buffer_storage_bytes=8)
    assert async_rows['A08']['read_slot_cap'] == 256
    code = {}
    for name in ['src/World/IO/AsyncChunkIO.cpp', 'src/World/IO/AsyncChunkIO.h', 'src/World/Chunks/ChunkBuffer.cpp']:
        ref(R / name); code[name] = (R / name).read_text()
    io = code['src/World/IO/AsyncChunkIO.cpp']; header = code['src/World/IO/AsyncChunkIO.h']; buffer = code['src/World/Chunks/ChunkBuffer.cpp']
    assert 'kMaxOutstandingLoads = 256' in header and 'kMaxOutstandingWrites = 256' in header
    assert 'return NewSharedAllocation(words[1], sizeof(Mutable));' in io
    assert 'Buffer(Result.completed_slots_bytes[index], capacity, sizeof(T));' in io
    assert 'Buffer(Result.returned_slots_bytes[index], batch->capacity(), sizeof(T));' in io
    assert 'Add(decoded_backing, value.decodedBuffer->GetOwnedAllocationBytes());' in io
    assert 'sizeof(Storage)+Payload->Memory.GetSnapshot().live_bytes' in buffer
    assert 'Reserve(*owner.job,sizeof(Storage))' in buffer
    validate_record(read(B / 'release-provenance.json'), source, R / 'bin/Cubatarium.exe')
    assert ref(B / 'tested-Cubatarium.exe')['sha256'] == ref(R / 'bin/Cubatarium.exe')['sha256']
    mutations = 0
    for key in ['credit_bytes', 'load_job_bytes', 'load_result_bytes', 'buffer_storage_bytes',
                'io_object_bytes', 'slice_write_source_bytes', 'slice_install_domain_bytes',
                'read_source_value_bytes', 'ingress_source_value_bytes', 'scope_value_bytes']:
        changed = copy.deepcopy(layout); changed[key] += 1
        try:
            layout_checks(changed)
        except AssertionError:
            mutations += 1
        else:
            raise AssertionError(('reader accepted changed layout', key))
    ref(R / 'docs/streaming/S4_02_M06_K02_CREATOR_C05_I07_PRICING_CONTRACT_2026_12_12.json'); ref(__file__)
    prices = dict(read_ring_extra_bytes=256*growth['load_result_bytes'],
                  common_credit_extra_bytes=(256+256+1+1)*growth['credit_bytes'],
                  queued_load_capture_extra_bytes=256*growth['load_job_bytes'],
                  per_actual_buffer_storage_extra_bytes=growth['buffer_storage_bytes'],
                  synchronous_borrowed_value_extents_bytes=256+120+24,
                  asynchronous_borrowed_value_extents_bytes=256+120+56+24,
                  install_four_node_handle_value_extents_bytes=4*24)
    result = dict(status='PASS_C05_I07_CURRENT_ABI_AND_PRICING_ONLY', source_sha256=source['sha256'],
                  references=list(refs.values()), actual_layout=layout, layout_growth=growth,
                  prices=prices, reader_mutations_rejected=mutations, production_compile_inputs_unchanged=True,
                  full_process_bound_claimed=False, compiler_frame_or_peak_claimed=False,
                  C05_cases_complete=7, C05_cases_total=8, C05_complete=False,
                  K02_complete=False, M06_complete=False, full_S0_S6_complete=False)
    (B / 'verification.json').write_text(json.dumps(result, indent=2)+'\n')
    print(result['status'], 'references', len(refs), 'reader controls', mutations)

if __name__ == '__main__':
    main()
