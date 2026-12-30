#pragma once

#include "World/Streaming/ColumnEmergeState.h"

#include <glm/glm.hpp>

namespace cutum
{

class UBlockWorld;
class UWorldMeshService;
class UColumnFlowExecutor;
struct ProceduralSettings;
struct PhysicsTelemetry;

/// Narrow read/coordination view of UWorld for streaming subsystems.
class IUStreamingWorldAccess
{
public:
  virtual ~IUStreamingWorldAccess() = default;
  virtual UBlockWorld &GetBlockWorld() = 0;
  virtual const UBlockWorld &GetBlockWorld() const = 0;
  virtual UWorldMeshService &GetMeshService() = 0;
  virtual UColumnFlowExecutor &GetColumnFlowExecutor() = 0;
  virtual const ProceduralSettings &GetProceduralSettings() const = 0;
  virtual const PhysicsTelemetry &GetPhysicsTelemetry() const = 0;
  virtual PhysicsTelemetry &GetPhysicsTelemetryMutable() = 0;
  virtual int GetStreamingFocusRadius() const = 0;
  virtual bool IsColumnBusyForUnload(glm::ivec2 col) const = 0;
};

/// Narrow read/coordination view of UWorld for relight subsystems.
class IURelightWorldAccess
{
public:
  virtual ~IURelightWorldAccess() = default;
  virtual UBlockWorld &GetBlockWorld() = 0;
  virtual const UBlockWorld &GetBlockWorld() const = 0;
  virtual UWorldMeshService &GetMeshService() = 0;
  virtual UColumnFlowExecutor &GetColumnFlowExecutor() = 0;
  virtual bool IsPendingLightBeforeMesh(glm::ivec2 col) const = 0;
  virtual bool IsColumnLitReady(glm::ivec3 ground) const = 0;
  virtual void SetColumnEmergeState(glm::ivec3 ground,
                                    ColumnEmergeState state) = 0;
};

} // namespace cutum
