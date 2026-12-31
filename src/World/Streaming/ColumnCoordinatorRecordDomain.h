#pragma once
#include "Core/Memory/MemberCallbackStorage.h"
#include "World/Math/ChunkRepairEnvelope.h"
#include "World/Streaming/ColumnFlowRecordDomain.h"

namespace cutum
{
// Direct ColumnRecord operations per installed callback. Chunk demand,
// dirty work, and later notifications have independent owners and inputs.
struct ColumnCoordinatorRecordDomain
{
  using Cell = MemberCallbackCell;
  inline static constexpr std::array<glm::ivec3, 4> Horizontal{{
      {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}}};
  static constexpr size_t First = size_t(Cell::DeferMesh);
  static constexpr size_t End = size_t(Cell::Resident) + 1;
  static constexpr uint64_t Slots = (uint64_t{1} << End) - (uint64_t{1} << First);
  struct Limits
  {
    uint64_t calls{}, keys{}, peers{}, nodes{}, bytes{};
  };
  ColumnRecordBirthSource predecessor;
  const void *coordinator{}, *mesh{};
  uint64_t mesh_epoch{};
  bool installed{};

  bool Same(const ColumnCoordinatorRecordDomain &other) const noexcept
  {
    return installed && other.installed && coordinator == other.coordinator &&
           mesh == other.mesh && mesh_epoch == other.mesh_epoch &&
           predecessor.Same(other.predecessor);
  }

  std::optional<Limits> Upper(Cell cell, glm::ivec3 coord, uint8_t mask = 63) const noexcept
  {
    const auto previous = predecessor.TypedNodesUpper();
    if (!installed || !coordinator || !mesh || mesh_epoch == UINT64_MAX || !previous)
      return std::nullopt;
    Limits v;
    constexpr auto flow = ColumnFlowRecordDomain::ExternalCalls(true);
    switch (cell)
    {
      case Cell::LitPending: v.calls = 3 + flow; break; // lighting + pending + intent
      case Cell::SoftHeld: v.calls = 1 + flow; break;
      case Cell::LitCommitted:
        // Lit obligation and optional face clear, then at most one
        // RenderReady transition (prepare, mirror, reset) and flow stage.
        v.calls = 2 + 3 + 1;
        break;
      case Cell::FaceDebt: v.calls = 1; break;
      case Cell::FaceMask: v.calls = mask != 0; break;
      case Cell::GpuProgress: v.calls = 2; break; // progress and followup
      case Cell::FirstCoverage:
        for (const auto &delta : Horizontal)
          if (OffsetChunkForRepair(coord, delta)) ++v.peers;
        v.calls = 1 + v.peers;
        break;
      case Cell::DeferMesh:
      case Cell::LightRepair:
      case Cell::FaceDirty:
      case Cell::Boundary:
      case Cell::MeshColumnDirty:
      case Cell::FlowContains:
      case Cell::Resident: break;
      default: return std::nullopt;
    }
    v.keys = (v.calls != 0) + v.peers;
    if (v.keys >= UINT64_MAX - *previous) return std::nullopt;
    v.nodes = *previous + v.keys;
    if (v.nodes >= SIZE_MAX / predecessor.node_request_bytes) return std::nullopt;
    v.bytes = (v.nodes + 1) * predecessor.node_request_bytes;
    return v;
  }
};
}
