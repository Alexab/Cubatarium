#include "World/Diagnostics/JobStageTrace.h"
#include "World/Diagnostics/VisualBlackCompactStorage.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <iostream>
#include <thread>
#include <vector>

namespace
{

using cutum::DemandTransitionKind;
using cutum::JobStage;
using cutum::JobStageSpan;
using cutum::JobTerminalReason;
using cutum::MeshRevisionBumpReason;
using cutum::UJobStageTrace;

int Failures = 0;

void Check(bool condition, const char *message)
{
  if (!condition)
  {
    std::cerr << "FAIL: " << message << "\n";
    ++Failures;
  }
}

void TestDisabledFastPathAndReenable()
{
  UJobStageTrace::ResetForTest();
  Check(UJobStageTrace::IsJobTraceEnabled(), "job trace enabled by default");
  Check(UJobStageTrace::Size() == 0, "ring starts empty after reset");

  UJobStageTrace::SetJobTraceEnabled(false);
  Check(!UJobStageTrace::IsJobTraceEnabled(), "job trace can be disabled");

  JobStageSpan span{};
  span.cx = 1;
  span.cy = 2;
  span.cz = 3;
  span.job_id = 42;
  span.stage = JobStage::Built;
  UJobStageTrace::Note(span);
  UJobStageTrace::NoteTerminal(span, JobStage::Cancelled,
                               JobTerminalReason::StaleInputStamp);
  Check(UJobStageTrace::Size() == 0,
        "Note and NoteTerminal record nothing when job trace disabled");

  UJobStageTrace::SetJobTraceEnabled(true);
  Check(UJobStageTrace::IsJobTraceEnabled(), "job trace re-enabled");
  UJobStageTrace::Note(span);
  Check(UJobStageTrace::Size() == 1, "Note records span once re-enabled");

  JobStageSpan out{};
  Check(UJobStageTrace::Get(0, out), "Get(0) succeeds");
  Check(out.job_id == 42 && out.cx == 1 && out.cy == 2 && out.cz == 3 &&
            out.stage == JobStage::Built,
        "Get(0) returns recorded span fields");
  Check(!UJobStageTrace::Get(1, out), "Get(out of range) returns false");
}

void TestRingWrapAroundAndOrdering()
{
  UJobStageTrace::ResetForTest();
  UJobStageTrace::SetStreamingFrameEpoch(777);

  constexpr size_t kTotal = UJobStageTrace::kRingCapacity + 44;
  for (size_t i = 0; i < kTotal; ++i)
  {
    JobStageSpan span{};
    span.job_id = static_cast<uint64_t>(i + 1);
    span.cx = static_cast<int32_t>(i);
    span.stage = JobStage::Published;
    if (i == kTotal - 1)
    {
      span.frame_epoch = 999;
    }
    UJobStageTrace::Note(span);
  }

  Check(UJobStageTrace::Size() == UJobStageTrace::kRingCapacity,
        "ring size saturates at kRingCapacity");

  JobStageSpan newest{};
  Check(UJobStageTrace::Get(0, newest), "Get(0) after wrap succeeds");
  Check(newest.job_id == kTotal, "newest span has last job_id");
  Check(newest.frame_epoch == 999, "explicit frame_epoch is preserved");

  JobStageSpan second{};
  Check(UJobStageTrace::Get(1, second), "Get(1) after wrap succeeds");
  Check(second.job_id == kTotal - 1, "second newest span is kTotal - 1");
  Check(second.frame_epoch == 777,
        "zero frame_epoch is auto-stamped with streaming frame epoch");

  JobStageSpan oldest{};
  Check(UJobStageTrace::Get(UJobStageTrace::kRingCapacity - 1, oldest),
        "Get(oldest) succeeds");
  Check(oldest.job_id == kTotal - UJobStageTrace::kRingCapacity + 1,
        "oldest retained span matches exact wrap boundary");

  std::vector<uint64_t> seen;
  UJobStageTrace::ForEachNewest(
      10, [](const JobStageSpan &sp, void *ctx)
      { static_cast<std::vector<uint64_t> *>(ctx)->push_back(sp.job_id); },
      &seen);
  Check(seen.size() == 10, "ForEachNewest honors max_n");
  bool descending = true;
  for (size_t i = 0; i < seen.size(); ++i)
  {
    if (seen[i] != kTotal - i)
    {
      descending = false;
    }
  }
  Check(descending, "ForEachNewest visits spans in newest-first order");
}

void TestNoteTerminalFields()
{
  UJobStageTrace::ResetForTest();
  JobStageSpan span{};
  span.job_id = 500;
  span.stage_ms = 12.5;
  span.created_ms = 1.0;
  UJobStageTrace::NoteTerminal(span, JobStage::Retired,
                               JobTerminalReason::DarkMeshRejected);

  JobStageSpan out{};
  Check(UJobStageTrace::Get(0, out), "NoteTerminal records span");
  Check(out.stage == JobStage::Retired, "NoteTerminal overrides stage");
  Check(out.terminal_reason == JobTerminalReason::DarkMeshRejected,
        "NoteTerminal stores terminal_reason");
  Check(out.stage_ms == 0.0, "NoteTerminal zeroes stage_ms");
  Check(out.elapsed_ms > 0.0, "NoteTerminal computes elapsed_ms");
}

void TestCullDecisionGatingAndWrapAround()
{
  UJobStageTrace::ResetForTest();
  UJobStageTrace::SetCullDecisionTraceEnabled(false);
  Check(!UJobStageTrace::IsCullDecisionTraceEnabled(),
        "cull decision trace disabled");

  UJobStageTrace::NoteCullDecision(10, 20, 30, 1, 100, 200);
  size_t count = 0;
  UJobStageTrace::ForEachCullDecisionNewest(
      UJobStageTrace::kCullDecisionRingCapacity,
      [](const JobStageSpan &, void *ctx) { ++(*static_cast<size_t *>(ctx)); },
      &count);
  Check(count == 0, "NoteCullDecision records nothing when disabled");

  UJobStageTrace::SetCullDecisionTraceEnabled(true);
  Check(UJobStageTrace::IsCullDecisionTraceEnabled(),
        "cull decision trace enabled");

  constexpr size_t kCullTotal = UJobStageTrace::kCullDecisionRingCapacity + 12;
  for (size_t i = 0; i < kCullTotal; ++i)
  {
    UJobStageTrace::NoteCullDecision(static_cast<int32_t>(i), 0, 0, 1,
                                     static_cast<uint64_t>(i + 1),
                                     static_cast<uint64_t>(i + 100));
  }

  std::vector<uint64_t> attempts;
  UJobStageTrace::ForEachCullDecisionNewest(
      UJobStageTrace::kCullDecisionRingCapacity + 10,
      [](const JobStageSpan &sp, void *ctx)
      { static_cast<std::vector<uint64_t> *>(ctx)->push_back(sp.attempt_id); },
      &attempts);
  Check(attempts.size() == UJobStageTrace::kCullDecisionRingCapacity,
        "cull decision ring caps at kCullDecisionRingCapacity");
  Check(!attempts.empty() && attempts.front() == kCullTotal,
        "cull decision newest attempt_id matches last write");
  Check(!attempts.empty() &&
            attempts.back() ==
                kCullTotal - UJobStageTrace::kCullDecisionRingCapacity + 1,
        "cull decision oldest attempt_id matches wrap boundary");
}

void TestConcurrentProducersAndReader()
{
  UJobStageTrace::ResetForTest();
  UJobStageTrace::SetCullDecisionTraceEnabled(true);

  constexpr int kThreads = 4;
  constexpr int kPerThread = 200;
  std::atomic<bool> done{false};

  std::thread reader(
      [&]()
      {
        while (!done.load(std::memory_order_relaxed))
        {
          const size_t sz = UJobStageTrace::Size();
          if (sz > UJobStageTrace::kRingCapacity)
          {
            ++Failures;
          }
          JobStageSpan tmp{};
          (void)UJobStageTrace::Get(0, tmp);
          UJobStageTrace::ForEachNewest(
              16, [](const JobStageSpan &, void *) {}, nullptr);
        }
      });

  std::vector<std::thread> writers;
  writers.reserve(kThreads);
  for (int t = 0; t < kThreads; ++t)
  {
    writers.emplace_back(
        [t, kPerThread]()
        {
          for (int i = 0; i < kPerThread; ++i)
          {
            JobStageSpan span{};
            span.cx = t;
            span.cy = i;
            span.job_id = static_cast<uint64_t>(t * 10000 + i + 1);
            span.stage = JobStage::Uploaded;
            UJobStageTrace::Note(span);
            UJobStageTrace::NoteCullDecision(t, i, 0, 1, span.job_id, 1);
          }
        });
  }

  for (auto &w : writers)
  {
    w.join();
  }
  done.store(true, std::memory_order_relaxed);
  reader.join();

  Check(UJobStageTrace::Size() == UJobStageTrace::kRingCapacity,
        "concurrent writes fill ring cleanly to kRingCapacity");
}

void TestSummaryAndNames()
{
  UJobStageTrace::ResetForTest();
  const auto summary = UJobStageTrace::GetVisibilityLatencySummary();
  Check(summary.attemptsCreated == 0 && summary.pendingAttempts == 0 &&
            summary.pendingEdits == 0,
        "visibility latency summary zeroes after ResetForTest");

  Check(std::strcmp(UJobStageTrace::StageName(JobStage::Published),
                    "published") == 0,
        "StageName maps Published");
  Check(std::strcmp(UJobStageTrace::DemandTransitionName(
                        DemandTransitionKind::InstallPublished),
                    "install_published") == 0,
        "DemandTransitionName maps InstallPublished");
  Check(std::strcmp(UJobStageTrace::MeshRevisionBumpReasonName(
                        MeshRevisionBumpReason::MarkDirtyEnqueued),
                    "mark_dirty_enqueued") == 0,
        "MeshRevisionBumpReasonName maps MarkDirtyEnqueued");
  Check(std::strcmp(UJobStageTrace::TerminalReasonName(
                        JobTerminalReason::GpuPipelineFailed),
                    "gpu_pipeline_failed") == 0,
        "TerminalReasonName maps GpuPipelineFailed");
}

void TestBoundedLatencyAccumulatorAndFifoEviction()
{
  UJobStageTrace::ResetForTest();
  UJobStageTrace::SetVisibilityLatencyEnabledForTest(1);

  // Exceed kLatencyAccumulatorWindowCapacity (16384) to verify bounded window
  // while preserving exact total count, sum, and global max.
  constexpr size_t kSamples =
      UJobStageTrace::kLatencyAccumulatorWindowCapacity + 512;
  double expectedTotal = 0.0;
  for (size_t i = 0; i < kSamples; ++i)
  {
    JobStageSpan sp{};
    sp.stage = JobStage::Admitted;
    sp.elapsed_ms = (i == 0) ? 9999.0 : 10.0;
    expectedTotal += sp.elapsed_ms;
    UJobStageTrace::Note(sp);
  }
  const auto summary = UJobStageTrace::GetVisibilityLatencySummary();
  Check(summary.meshCreatedToAdmitted.count == kSamples,
        "bounded accumulator preserves exact total sample count");
  Check(std::fabs(summary.meshCreatedToAdmitted.totalMs - expectedTotal) < 1e-3,
        "bounded accumulator preserves exact totalMs");
  Check(std::fabs(summary.meshCreatedToAdmitted.maxMs - 9999.0) < 1e-6,
        "bounded accumulator preserves global maxMs even after window roll");
  Check(std::fabs(summary.meshCreatedToAdmitted.medianMs - 10.0) < 1e-6,
        "windowed median reflects recent steady-state samples");
  Check(std::fabs(summary.meshCreatedToAdmitted.p95Ms - 10.0) < 1e-6,
        "windowed p95 reflects recent steady-state samples");

  // Verify FIFO eviction on edits map (capacity 1024): insert 1050 edits,
  // oldest 26 must be evicted and newest 1024 must remain live.
  UJobStageTrace::ResetVisibilityLatencySummary();
  for (int32_t i = 0; i < 1050; ++i)
  {
    UJobStageTrace::NoteBlockEdit(i, 0, 0, 100.0 + static_cast<double>(i));
  }
  const auto afterEdits = UJobStageTrace::GetVisibilityLatencySummary();
  Check(afterEdits.pendingEdits == 1024,
        "BoundedFifoMap caps pending edits at 1024");

  // Publishing oldest edit (0) should NOT match (evicted by FIFO).
  cutum::DemandTransitionSpan pubOld{};
  pubOld.cx = 0;
  pubOld.cy = 0;
  pubOld.cz = 0;
  pubOld.kind = DemandTransitionKind::InstallPublished;
  pubOld.event_ms = 5000.0;
  UJobStageTrace::NoteDemandTransition(pubOld);
  Check(UJobStageTrace::GetVisibilityLatencySummary().editToPublish.count == 0,
        "oldest edit evicted first under FIFO policy");

  // Publishing newest edit (1049) MUST match with exact latency.
  cutum::DemandTransitionSpan pubNew{};
  pubNew.cx = 1049;
  pubNew.cy = 0;
  pubNew.cz = 0;
  pubNew.kind = DemandTransitionKind::InstallPublished;
  pubNew.event_ms = 5000.0;
  UJobStageTrace::NoteDemandTransition(pubNew);
  const auto afterPub = UJobStageTrace::GetVisibilityLatencySummary();
  Check(afterPub.editToPublish.count == 1,
        "newest edit retained under FIFO policy");
  Check(std::fabs(afterPub.editToPublish.maxMs - (5000.0 - 1149.0)) < 1e-6,
        "newest edit latency computed accurately");

  UJobStageTrace::ResetForTest();
}

void TestLazyZeroAllocationAndCompactStorage()
{
  UJobStageTrace::ResetForTest();
  Check(UJobStageTrace::GetEstimatedTraceRingBytes() == 0,
        "trace rings allocate zero bytes when unused");

  // Iterating empty rings at shutdown must NOT trigger lazy allocation!
  size_t visited = 0;
  UJobStageTrace::ForEachVisualBlackNewest(
      UJobStageTrace::kVisualBlackTraceDumpCapacity,
      [](const cutum::VisualBlackTraceRecord &, void *ctx)
      { ++(*static_cast<size_t *>(ctx)); },
      &visited);
  Check(visited == 0, "empty visual-black rings visit zero records");
  Check(UJobStageTrace::GetEstimatedTraceRingBytes() == 0,
        "iterating empty trace rings preserves zero heap allocation");

  // Verify compact sub-records drastically shrink per-slot RAM vs monolith.
  const size_t fullSize = sizeof(cutum::VisualBlackTraceRecord);
  Check(sizeof(cutum::trace_compact::CompactScreenRayRecord) * 10 < fullSize,
        "CompactScreenRayRecord is >10x smaller than full record");
  Check(sizeof(cutum::trace_compact::CompactFirstMeshFlowRecord) * 10 < fullSize,
        "CompactFirstMeshFlowRecord is >10x smaller than full record");
  Check(sizeof(cutum::trace_compact::CompactPixelProbeRecord) * 2 < fullSize,
        "CompactPixelProbeRecord is >2x smaller than full record");

  // Push one screen-ray record and one bare pixel record and verify tiny RAM.
  cutum::VisualBlackTraceRecord sr{};
  sr.sample_kind = 10;
  sr.cx = 7;
  sr.cy = 8;
  sr.cz = 9;
  sr.screen_ray_x = 123.5f;
  sr.screen_ray_selected = 1;
  UJobStageTrace::NoteVisualBlack(sr);

  cutum::VisualBlackTraceRecord px{};
  px.sample_kind = 9;
  px.cx = -3;
  px.cy = 4;
  px.cz = -5;
  px.renderer_pixel_x = 512;
  px.renderer_pixel_y = 288;
  px.renderer_pixel_rgba = 0xAABBCCDDu;
  UJobStageTrace::NoteVisualBlack(px);

  const size_t activeBytes = UJobStageTrace::GetEstimatedTraceRingBytes();
  Check(activeBytes > 0 && activeBytes < 256 * 1024,
        "lazy compact rings allocate <256 KiB for sparse samples instead of 589 MiB");

  bool matchedScreenRay = false;
  bool matchedPixel = false;
  struct MatchCtx
  {
    bool *Sr;
    bool *Px;
  } mctx{&matchedScreenRay, &matchedPixel};
  UJobStageTrace::ForEachVisualBlackNewest(
      16,
      [](const cutum::VisualBlackTraceRecord &r, void *opaque)
      {
        auto *c = static_cast<MatchCtx *>(opaque);
        if (r.sample_kind == 10 && r.cx == 7 && r.screen_ray_x == 123.5f &&
            r.screen_ray_selected == 1)
        {
          *c->Sr = true;
        }
        if (r.sample_kind == 9 && r.cx == -3 && r.renderer_pixel_x == 512 &&
            r.renderer_pixel_rgba == 0xAABBCCDDu)
        {
          *c->Px = true;
        }
      },
      &mctx);
  Check(matchedScreenRay, "screen-ray record round-trips losslessly");
  Check(matchedPixel, "pixel probe record round-trips losslessly");

  UJobStageTrace::ResetForTest();
  Check(UJobStageTrace::GetEstimatedTraceRingBytes() == 0,
        "ResetForTest releases compact trace ring memory back to zero");
}

} // namespace

int main()
{
  TestDisabledFastPathAndReenable();
  TestRingWrapAroundAndOrdering();
  TestNoteTerminalFields();
  TestCullDecisionGatingAndWrapAround();
  TestConcurrentProducersAndReader();
  TestSummaryAndNames();
  TestBoundedLatencyAccumulatorAndFifoEviction();
  TestLazyZeroAllocationAndCompactStorage();

  if (Failures != 0)
  {
    std::cerr << "job_stage_trace_test: " << Failures << " failure(s)\n";
    return 1;
  }
  std::cout << "job_stage_trace_test: PASS\n";
  return 0;
}
