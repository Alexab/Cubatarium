#pragma once

#include "World/Core/World.h"
#include "World/Streaming/VisualObligationPolicy.h"

#include <cstdint>
#include <glm/glm.hpp>
#include <unordered_map>

namespace cutum
{

struct FirstMeshAdmissionSignature
{
  uint8_t Outcome{0};
  int32_t TargetChunkY{0};
  bool QueuedAfter{false};
  bool AsyncAfter{false};
  bool DeferredVisible{false};
  bool Priority{false};
  bool YBandDefined{false};
  int32_t MinWorldY{0};
  int32_t MaxWorldY{0};
  bool FlowTicket{false};
  uint64_t Incarnation{0};

  bool operator==(const FirstMeshAdmissionSignature &other) const
  {
    return Outcome == other.Outcome && TargetChunkY == other.TargetChunkY &&
           QueuedAfter == other.QueuedAfter && AsyncAfter == other.AsyncAfter &&
           DeferredVisible == other.DeferredVisible &&
           Priority == other.Priority && YBandDefined == other.YBandDefined &&
           MinWorldY == other.MinWorldY && MaxWorldY == other.MaxWorldY &&
           FlowTicket == other.FlowTicket && Incarnation == other.Incarnation;
  }
  bool operator!=(const FirstMeshAdmissionSignature &other) const
  {
    return !(*this == other);
  }
};

struct DemandReclaimState
{
  double LastMs{-1e9};
  int Fruitless{0};
};

struct UWorld::WorldDiagnosticState
{
  std::unordered_map<glm::ivec2, FirstMeshAdmissionSignature,
                     UWorld::GroundColumnHash>
      LastFirstMeshAdmissionSignatures;
  std::unordered_map<glm::ivec2, DemandReclaimState, UWorld::GroundColumnHash>
      DemandReclaimStates;
  std::unordered_map<uint64_t, uint64_t> TerrainIncompleteFirstFrames;
  VisualObligationShadowCounters VisualObligationShadow{};
};

} // namespace cutum
