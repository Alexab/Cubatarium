"""Pin the actual relight ownership transitions; this is not runtime acceptance."""
import hashlib
import json
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
OUT = ROOT / 'build/desktop-msvc/s4-blockmerge-source/n14-m06-k02-relight-map-r1'


def reference(path):
    raw = path.read_bytes()
    return dict(path=str(path), bytes=len(raw), sha256=hashlib.sha256(raw).hexdigest())


def main():
    assert not OUT.exists(), 'Append-only output; choose a fresh attempt.'
    rows = []

    def row(ident, path, start, end, tokens, conclusion):
        source = ROOT / path
        text = source.read_text(encoding='utf-8-sig')
        begin = text.index(start)
        finish = text.index(end, begin + len(start))
        body = text[begin:finish]
        for token in tokens:
            assert token in body, (ident, token)
        rows.append(dict(id=ident, source=reference(source),
                         first_line=text[:begin].count('\n') + 1,
                         last_line=text[:finish].count('\n') + 1,
                         required_tokens=tokens, conclusion=conclusion))

    world = 'src/World/Core/World.cpp'
    builder = 'src/World/Lighting/AsyncRelightBuilder.cpp'
    row('L01', world, "// Keep at most one chunk's worth of edit positions", 'const auto t0 =',
        ['HasAsyncRelightAdmissionRoom()', 'block_positions.size() <= CHUNK_VOLUME',
         'EnqueueAsyncPlayerRelight(block_positions, min_world_y)', 'return;'],
        'The normal player-edit caller DOES check admission before the private enqueue helper. '
        'A private helper without a second check is not evidence of an ordinary player bypass.')
    row('L02', world, 'bool UWorld::HasAsyncRelightAdmissionRoom()',
        'bool UWorld::EnqueueAsyncTerrainColumnRelight(',
        ['DeferredRelightRetries.Size()', 'ReturnedRelightResult.has_value()',
         'GetOutstandingRequestCount()', 'queued < kAsyncRelightRequestLimit'],
        '96 is an admission predicate over several owners, not by itself a proved global conservation bound.')
    row('L03', world, 'bool UWorld::EnqueueAsyncTerrainColumnRelight(',
        'bool UWorld::EnqueueAsyncChunkSkylightRelight(',
        ['!HasAsyncRelightAdmissionRoom()', 'IsAsyncRelightColumnInFlight(col)',
         'spec.column_center_only = true', 'spec.job_id = ++NextAsyncRelightJobId',
         'AsyncRelightColumnsInFlight[col] = spec.job_id', 'AsyncRelight->EnqueueJob('],
        'Actual column request declares a map association before builder admission; inactive map keys can remain.')
    row('L04', builder, 'AsyncRelightEnqueueTimings UAsyncRelightBuilder::EnqueueJob(',
        'bool UAsyncRelightBuilder::HasDeferredColumnRequest(',
        ['WorkSlot::TryAcquire(*this)', 'DiscardedJobs.push_back(std::move(spec))',
         'bool UAsyncRelightBuilder::SubmitDeferredJob(', 'if (!work_slot)', 'return false;',
         'EnqueueWithSlot(world, std::move(spec)'],
        'No work slot leaves a new exact request in discarded storage; deferred submission can reject without consumption.')
    row('L05', world, 'DeferredRelightRetries.Drain(', 'const double miss_reserved_ms',
        ['NextAsyncRelightJobId + 1', 'SubmitDeferredJob(', 'NextAsyncRelightJobId = job_id',
         'AsyncRelightColumnsInFlight[{center.x, center.z}] = job_id', 'return true;'],
        'Deferred retry submits first, then updates the map, then acknowledges consumption. '
        'A fallible map insertion after accepted submission needs an explicit ownership/duplication check.')
    row('L06', 'src/World/Lighting/RelightRetryQueue.h',
        'template <typename Submit> void Drain(', '\nprivate:',
        ['if (!submit(Jobs.front())) break;', 'Jobs.pop_front();'],
        'Refusal or an exception in the callback retains the original; no post-acceptance callback throw may be silently ignored in conservation.')
    row('L07', world, '// Keep the original until the builder owns a successor',
        'struct ApplyPreparation',
        ['NextAsyncRelightJobId + 1', 'AsyncRelightColumnsInFlight[{center.x, center.z}] = successor',
         'AsyncRelight->EnqueueJob(', 'catch (const std::bad_alloc &)',
         'ReturnedRelightResult.reset();'],
        'Returned stale-result retry updates the map before builder enqueue and retains the original on bad_alloc; '
        'its ordering differs from deferred retry.')
    row('L08', world, 'bool UWorld::IsAsyncRelightColumnInFlight(',
        'void UWorld::ReleaseInactiveAsyncRelightColumn(',
        ['ReturnedRelightResult && !ApplyingReturnedRelight', 'request.column_center_only',
         'AsyncRelightColumnsInFlight.find(ground_xz)', 'AsyncRelight->HasInFlightJob(it->second)'],
        'Returned result protects at most its own center; map protection checks an ID, '
        'not agreement between the registered request center and the queried map key.')
    row('L09', builder, 'void UAsyncRelightBuilder::RegisterJob(',
        'void UAsyncRelightBuilder::ReturnUnsubmittedJob(',
        ['InFlight.find(job_id)', '*existing->second.retry = std::move(spec)',
         'RetryObligations.push_back', 'InFlight.emplace'],
        'Repeated job IDs replace tracked request data. The ID-to-column injection needed for a numeric map bound is not established by map size.')
    row('L10', builder, 'UAsyncRelightBuilder::DrainCompleted(',
        'UAsyncRelightBuilder::StorageSnapshot',
        ['Completed.DrainUpTo(', 'RetryObligations.erase(submitted->second.retry)',
         'InFlight.erase(submitted)'],
        'Completed delivery removes the registered obligation before World retains its single returned result.')
    row('L11', builder, 'void UAsyncRelightBuilder::CancelPending()',
        'std::vector<glm::ivec3> UAsyncRelightBuilder::TakeDiscardedSourcePositions()',
        ['Epoch.fetch_add', 'Pool.CancelPendingJobs()',
         'DiscardedJobs.splice(DiscardedJobs.end(), RetryObligations)', 'InFlight.clear()'],
        'Cancellation transfers retry obligations and removes active guards; late result epoch filtering is separate.')
    row('L12', builder, 'void UAsyncRelightBuilder::PublishResult(',
        'std::vector<glm::ivec3> UAsyncRelightBuilder::TakeOverflowSourcePositions()',
        ['Completed.PushRetiringOldest(', 'RecordOverflowLocked(dropped)',
         '(std::min)(cap, kMaxCompletedSlots)',
         'OverflowJobs.splice(OverflowJobs.end(), RetryObligations', 'InFlight.erase(found)'],
        'Completed storage has hard ceiling128; overflow retires the tracked obligation into retry storage.')
    OUT.mkdir(parents=True)
    result = dict(status='SOURCE_TRANSITION_MAP_VERIFIED_RUNTIME_BOUND_OPEN',
                  head=subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip(),
                  reader=reference(Path(__file__)), rows=rows,
                  runtime_runs=0, builds=0, numeric_components_complete=3,
                  K02_complete=False, M06_complete=False, N14_complete=False,
                  next_action='Before engine changes, register a finite regression for real deferred submit '
                  'followed by map-allocation refusal, and real job-ID boundary/center association. '
                  'Prove the executing/completed/returned owner union using shared work credits and completed128; '
                  'do not assume96 conservation, unique IDs, or one map key per active job. '
                  'Then implement only the demonstrated missing transition and qualify the relight bound. '
                  'Terrain and final five-source binding remain required.')
    (OUT / 'verification.json').write_text(json.dumps(result, ensure_ascii=False, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(dict(status=result['status'], rows=len(rows), runtime_runs=0)))


if __name__ == '__main__':
    main()
