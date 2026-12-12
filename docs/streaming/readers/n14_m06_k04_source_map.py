"""K04 source-navigation acceptance only; no numeric/global qualification."""
import argparse
import hashlib
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]
DOCS = ROOT / 'docs/streaming'
sys.path.insert(0, str(ROOT / 'tools'))
from engine_build_provenance import source_snapshot
from n14_m06_k02_creator_c08_five_join_verify import function


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    refs = {}

    def reference(path):
        path = path.resolve()
        data = path.read_bytes()
        value = dict(path=str(path), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
        refs[str(path)] = value
        return value

    contract_path = DOCS / 'S4_02_M06_K04_EXECUTION_CONTRACT_2026_12_12.json'
    contract = read(contract_path)
    source = {}
    for entry in contract['preimages']:
        path = Path(entry['path'])
        value = reference(path)
        assert value['bytes'] == entry['bytes'] and value['sha256'] == entry['sha256']
        name = path.as_posix().split('/preimages/', 1)[1]
        assert path.read_bytes() == (ROOT / name).read_bytes(), 'source map must use unchanged owning source'
        source[name] = (ROOT / name).read_text(encoding='utf-8-sig')
        reference(ROOT / name)
    world = source['src/World/Core/World.cpp']
    builder = source['src/World/Lighting/AsyncRelightBuilder.cpp']
    queue = source['src/World/Lighting/RelightRetryQueue.h']
    snapshot = source['src/World/Lighting/ChunkRelightSnapshot.cpp']
    assert 'static constexpr size_t kAsyncRelightRequestLimit = 96;' in source['src/World/Core/World.h']
    entries = []

    def pin(text, signature, tokens, role):
        body = function(text, signature)
        for token in tokens:
            assert token in body, (signature, token)
        entries.append(dict(signature=signature, role=role, lines=len(body.splitlines()), body_sha256=hashlib.sha256(body.encode()).hexdigest()))
        return body

    pin(world, 'bool UWorld::HasAsyncRelightAdmissionRoom(', ['DeferredRelightRetries.Size()', 'ReturnedRelightResult.has_value()', 'GetOutstandingRequestCount()', 'queued < kAsyncRelightRequestLimit'], 'actual root96 gate for new world requests;counts describe occupied slots,not universal builder cap')
    for name in ['EnqueueAsyncPlayerRelight', 'EnqueueAsyncTerrainColumnRelight', 'EnqueueAsyncChunkRelight']:
        pin(world, 'bool UWorld::' + name + '(', ['HasAsyncRelightAdmissionRoom()', '++NextAsyncRelightJobId', 'AsyncRelight->EnqueueJob('], 'new world producer admission')
    assert world.count('AsyncRelight->EnqueueJob(') == 4
    stale = world[world.index('// Keep the original until the builder owns a successor'):world.index('    struct ApplyPreparation', world.index('// Keep the original until the builder owns a successor'))]
    assert 'auto retry = result.retry_spec;' in stale and stale.index('AsyncRelight->EnqueueJob(') < stale.index('ReturnedRelightResult.reset();')
    entries.append(dict(signature='UWorld stale-result successor block', role='same immutable input copied to successor before original returned owner resets;temporary overlap is not new external admission', body_sha256=hashlib.sha256(stale.encode()).hexdigest()))
    pin(builder, 'void UAsyncRelightBuilder::Enqueue(', ['snapshot.GetJobSpec()', 'DiscardedJobs.push_back(', 'RegisterJob('], 'generic snapshot input;may come from explicit CaptureSections')
    pin(builder, 'AsyncRelightEnqueueTimings UAsyncRelightBuilder::EnqueueJob(', ['WorkSlot::TryAcquire', 'DiscardedJobs.push_back('], 'generic spec input;slot refusal preserves exact request but world96 gate absent here')
    pin(builder, 'bool UAsyncRelightBuilder::SubmitDeferredJob(', ['WorkSlot::TryAcquire', 'auto spec = request;', 'EnqueueWithSlot('], 'existing deferred ownership successor;caller retains original on rejection')
    pin(builder, 'void UAsyncRelightBuilder::RegisterJob(', ['RetryObligations.push_back(', 'InFlight.emplace(', 'RetryObligations.erase('], 'one tracked retry from accepted builder admission;rollback on owner-table refusal')
    pin(builder, 'void UAsyncRelightBuilder::RecordOverflowLocked(', ['OverflowJobs.splice(', 'InFlight.erase('], 'completed victim preserves original retry without allocation')
    for name, lane in [('TransferDiscardedJobs', 'DiscardedJobs'), ('TransferOverflowJobs', 'OverflowJobs')]:
        pin(builder, 'void UAsyncRelightBuilder::' + name + '(', ['destination.Append(' + lane + ')'], 'actual no-allocation list handoff to world retry owner')
    pin(builder, 'std::size_t UAsyncRelightBuilder::GetOutstandingRequestCount(', ['RetryObligations.size()', 'OverflowJobs.size()', 'DiscardedJobs.size()'], 'current membership observation,not producer ceiling')
    pin(queue, '  void Append(std::vector<RelightJobSpec>', ['Jobs.push_back(std::move(job))'], 'generic vector input;no world96 admission/provenance inherent in API')
    pin(queue, '  void Append(std::list<RelightJobSpec>', ['Jobs.splice('], 'exact accepted production list handoff')
    pin(queue, 'RetireTerrainColumns(size_t limit', ['Suspended || !limit || Jobs.empty()', 'follows_terrain_column_lifetime', 'Jobs.erase(job)'], 'bounded rotating retirement;explicit requests retain lifetime')
    pin(queue, 'void Drain(size_t limit', ['if (Suspended) return;', 'if (!submit(Jobs.front())) break;', 'Jobs.pop_front();'], 'retains original through rejection/throw;removes only after successor accepts')
    capture = pin(snapshot, 'UChunkRelightSnapshot::CaptureImpl(', ['snapshot.Spec = spec;', 'snapshot.InputProfile = world.GetVerticalProfile()', 'if (sections)', 'spec.column_center_only ? 0 : 1', 'spec.known_air_output_sections', 'spec.light_sample_output_sections', 'target + glm::ivec3(dx, dy, dz)', 'if (spec.include_skylight', 'snapshot.WriteChunks.insert(target)'], 'actual input target/halo/sky/write-domain expansion')
    assert capture.index('if (high_y < low_y)') < capture.index('if (sections)')
    for path in [DOCS / 'S4_02_A05_N14_II_M03_RETRY_SAMPLE_SOURCE_2026_12_04.json', DOCS / 'S4_02_M06_K02_RELIGHT_BOUND_PROGRESS_2026_12_12.json', DOCS / 'S4_02_M06_K02_RELIGHT_RETRY_PROGRESS_2026_12_12.json']:
        assert read(path)['status'].startswith('PASS')
        reference(path)
    reference(contract_path)
    reference(Path(__file__))
    result = dict(status='PASS_K04_1_ACTUAL_RETRY_SAMPLE_SOURCE_MAP_ONLY', source_sha256=source_snapshot(ROOT)['sha256'], method_map=entries, findings={
        'world_admission': 'Three actual new world producers use96;stale returned successor is a transfer with temporary overlap,not another independently admitted world request.',
        'generic_owners': 'Builder Enqueue/EnqueueJob and queue Append have no universal96 ceiling. A world-owned provenance/admitted-input proof is mandatory before using that cap.',
        'input_domains': 'Positions expand1 or9 columns over clipped Y band;explicit AIR/sample targets can lie outside band but within profile. CaptureSections uses another real input vector. Immediate halo is3x3x3;skylight adds vertical context through profile top. These inputs,not produced/current target counts,feed next arithmetic proof.',
        'empty_requests': 'Empty block_positions does not imply no outputs:additional AIR/sample or explicit sections may still exist. Explicit non-terrain lifetime and suspended retry ownership remain obligations even with zero output footprint.',
        'leases': 'Current world epoch/frame/lease serial identify membership and retention;they are not cardinality limits.',
        'next_required': 'K04.2 actual per-request input envelope and production pre-capture binding,then request/queue/lease/phase unions. No numeric K04/global-N PASS.'}, refs=list(refs.values()), K04_cases_complete=1, K04_cases_total=8, K04_complete=False, M06_complete=False, full_S0_S6_complete=False, builds=0, tests=0)
    with args.output.open('x', encoding='utf-8') as output:
        json.dump(result, output, ensure_ascii=False, indent=2)
        output.write('\n')
    print(json.dumps(dict(status=result['status'], refs=len(refs), methods=len(entries))))


if __name__ == '__main__':
    main()
