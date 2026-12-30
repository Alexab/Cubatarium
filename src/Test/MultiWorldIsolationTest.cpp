#include "World/Core/World.h"
#include "World/Streaming/ChunkEmergeCoordinator.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "World/Streaming/MeshWorkAdmission.h"
#include "World/Streaming/WorldStreaming.h"

#include <iostream>
#include <memory>

namespace cutum_test
{
namespace
{

int Failures = 0;

void Check(bool cond, const char *msg)
{
  if (!cond)
  {
    std::cerr << "FAIL [multi_world_isolation]: " << msg << "\n";
    ++Failures;
  }
}

void TestIndependentFlowExecutors()
{
  auto world_a = std::make_unique<cutum::UWorld>(nullptr, nullptr);
  auto world_b = std::make_unique<cutum::UWorld>(nullptr, nullptr);

  auto &flow_a = world_a->GetColumnFlowExecutor();
  auto &flow_b = world_b->GetColumnFlowExecutor();
  Check(&flow_a != &flow_b,
        "Concurrent worlds own distinct UColumnFlowExecutor instances");

  const glm::ivec2 col(4, -7);
  flow_a.BindDecideWorld(world_a.get());
  flow_a.EnqueueForWorld(*world_a, col, cutum::ColumnWorkKind::FirstMesh, 90);
  flow_a.SetColumnJobStage(*world_a, col, cutum::ColumnJobStage::Meshing);

  Check(flow_a.HasTicketForWorld(*world_a, col,
                                 cutum::ColumnWorkKind::FirstMesh),
        "World A owns its admitted FirstMesh ticket");
  Check(flow_a.Scheduler().LiveCount() == 1,
        "World A scheduler has one live ticket");
  Check(!flow_b.HasTicketForWorld(*world_b, col,
                                  cutum::ColumnWorkKind::FirstMesh),
        "World A ticket does not leak into World B");
  Check(!flow_b.HasRepairTicket(col),
        "World B has no repair ticket for World A column");
  Check(flow_b.Scheduler().LiveCount() == 0,
        "World B scheduler remains empty");

  flow_b.BindDecideWorld(world_b.get());
  flow_b.EnqueueForWorld(*world_b, col,
                         cutum::ColumnWorkKind::RelightThenMesh, 50);
  Check(flow_b.HasTicketForWorld(*world_b, col,
                                 cutum::ColumnWorkKind::RelightThenMesh),
        "World B admits an independent ticket for the same XZ column");
  Check(flow_a.HasTicketForWorld(*world_a, col,
                                 cutum::ColumnWorkKind::FirstMesh),
        "World B admission does not disturb World A ticket");

  // Destroying World B must not retire or clear World A's flow executor.
  world_b.reset();
  Check(flow_a.Scheduler().LiveCount() == 1,
        "Destroying World B preserves World A scheduler");
  Check(flow_a.GetColumnJobStage(col) == cutum::ColumnJobStage::Meshing,
        "Destroying World B preserves World A column job stage");
}

void TestIndependentAdmissionStates()
{
  cutum::MeshWorkAdmissionState state_a{};
  cutum::MeshWorkAdmissionState state_b{};

  cutum::MeshWorkAdmissionInput in{};
  in.moving = false;
  in.visible_black_focus_n = 25;
  in.visible_black_no_ticket_n = 3;
  in.visual_holes = true;
  in.dirty_fm_n = 0;

  for (int i = 0; i < 5; ++i)
  {
    (void)cutum::ComputeMeshWorkAdmission(in, state_a);
  }
  const auto out_a = cutum::ComputeMeshWorkAdmission(in, state_a);
  const auto out_b = cutum::ComputeMeshWorkAdmission(in, state_b);

  Check(out_a.stop_vb_drain_frames_report == 6,
        "Admission state A accumulates hysteresis frames independently");
  Check(out_b.stop_vb_drain_frames_report == 1,
        "Admission state B is unaffected by state A calls");

  state_a.Reset();
  const auto out_a_reset = cutum::ComputeMeshWorkAdmission(in, state_a);
  Check(out_a_reset.stop_vb_drain_frames_report == 1,
        "MeshWorkAdmissionState::Reset restores clean hysteresis state");
}

void TestStreamingRuntimeStateReset()
{
  auto world_a = std::make_unique<cutum::UWorld>(nullptr, nullptr);
  auto world_b = std::make_unique<cutum::UWorld>(nullptr, nullptr);

  auto *stream_a = const_cast<cutum::UWorldStreaming *>(
      world_a->GetStreamingService());
  auto *stream_b = const_cast<cutum::UWorldStreaming *>(
      world_b->GetStreamingService());
  Check(stream_a != nullptr && stream_b != nullptr && stream_a != stream_b,
        "Concurrent worlds own distinct UWorldStreaming instances");

  stream_a->ResetRuntimeState();
  Check(stream_a->GetEffectiveLitRingOrBaseline(4) == 4,
        "ResetRuntimeState leaves RingReadiness baseline intact");
  Check(&stream_a->GetEmergeCoordinator() != &stream_b->GetEmergeCoordinator(),
        "Concurrent worlds own distinct UChunkEmergeCoordinator instances");
}

} // namespace

int RunMultiWorldIsolationTests()
{
  Failures = 0;
  TestIndependentFlowExecutors();
  TestIndependentAdmissionStates();
  TestStreamingRuntimeStateReset();
  return Failures;
}

} // namespace cutum_test
