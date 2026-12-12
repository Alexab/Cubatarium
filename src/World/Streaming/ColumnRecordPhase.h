#pragma once
#include "World/Streaming/ColumnGpuRecordDomain.h"
#include "World/Streaming/ColumnWorldRecordDomain.h"
#include "World/Streaming/ColumnRelightInstallDomain.h"

namespace cutum
{
// Inputs must refer to one quiescent store snapshot. Each producer already
// includes the retained nodes. Only its incremental keys can be added.
// Re-read after every transfer or change in admission, even in one frame.
struct ColumnRecordPhase
{
  struct Limits
  {
    uint64_t retained{}, calls{}, keys{}, nodes{}, bytes{};
  };

  template<class Owner, class Executor>
  static std::optional<Limits> Upper(const UColumnRecordStore &store,
      const ColumnWorldRecordDomain &world, const ColumnFlowRecordDomain &flow,
      int recover_n, const ColumnGpuRecordDomain &gpu, const MeshDeliveryBudget &delivery,
      const MeshScheduleBudget &schedule, const ColumnRelightInstallDomain &install,
      const Owner &owner, const Executor &executor, int apply_cap)
  {
    const auto &source = world.predecessor;
    const auto retained = source.TypedNodesUpper();
    if (!retained || !owner.GetStreamingService() ||
        !world.Same(owner.ReadWorldRecordDomain(world.requested)) ||
        !executor.IsRecordDomainCurrent(owner, flow.requested, flow.focus, flow.radius, flow) ||
        !gpu.Same(owner.GetStreamingService()->GetEmergeCoordinator().ReadGpuRecordDomain(owner)) || !store.IsBirthSourceCurrent(source) ||
        !source.Same(flow.predecessor) || !source.Same(gpu.delivery.source.predecessor) ||
        !source.Same(install.predecessor) || install.mesh_epoch != flow.mesh_epoch ||
        install.mesh_epoch != gpu.delivery.source.mesh_epoch) return std::nullopt;

    const auto focus = world.FocusUpper();
    const auto drain = flow.Upper();
    // Recovery and drain are independently budgeted by the coordinator.
    const auto recovery = executor.ReadRecordDomain(owner, recover_n, flow.focus, flow.radius);
    const auto derived = world.WithDerived(recovery);
    const auto mesh = gpu.Upper(delivery, schedule);
    const auto light = install.Upper(owner, apply_cap);
    if (!focus || !drain || !derived || !mesh || !light) return std::nullopt;
    Limits result{*retained, 0, 0, *retained};
    const auto include = [&](const auto &part) {
      if (part.nodes < *retained || part.calls > UINT64_MAX - result.calls)
        return false;
      const auto delta = part.nodes - *retained;
      if (delta > UINT64_MAX - result.nodes) return false;
      result.nodes += delta;
      result.calls += part.calls;
      return true;
    };
    if (!include(*focus) || !include(*drain) || !include(*derived) ||
        !include(mesh->records) || !include(*light) ||
        result.nodes >= SIZE_MAX / source.node_request_bytes) return std::nullopt;
    result.keys = result.nodes - *retained;
    result.bytes = (result.nodes + 1) * source.node_request_bytes;
    return result;
  }
};
}
