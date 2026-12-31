#pragma once

#include "World/Core/WorldCooperativeOps.h"

namespace cutum
{

class IUProgressSink;
class UWorld;
class WorldSaveRelocation;

// Strategy interface for cooperative world lifecycle operations (Load, Save,
// Create). Each concrete strategy owns its operation-specific phases while
// UWorldCooperativeSession retains shared state, progress reporting, and
// source-domain accounting without altering session layout.
class IUCooperativeWorldOp
{
public:
  virtual ~IUCooperativeWorldOp() = default;

  virtual WorldCoopKind Kind() const noexcept = 0;

  virtual void HandleInit(UWorldCooperativeSession &session, UWorld &world,
                          IUProgressSink &sink, int budget) const = 0;

  virtual bool HandlePhase(UWorldCooperativeSession &session, UWorld &world,
                           IUProgressSink &sink, int budget,
                           WorldSaveRelocation *relocation) const = 0;
};

class UWorldLoadOp final : public IUCooperativeWorldOp
{
public:
  WorldCoopKind Kind() const noexcept override { return WorldCoopKind::Load; }

  void HandleInit(UWorldCooperativeSession &session, UWorld &world,
                  IUProgressSink &sink, int budget) const override;

  bool HandlePhase(UWorldCooperativeSession &session, UWorld &world,
                   IUProgressSink &sink, int budget,
                   WorldSaveRelocation *relocation) const override;
};

class UWorldSaveOp final : public IUCooperativeWorldOp
{
public:
  WorldCoopKind Kind() const noexcept override { return WorldCoopKind::Save; }

  void HandleInit(UWorldCooperativeSession &session, UWorld &world,
                  IUProgressSink &sink, int budget) const override;

  bool HandlePhase(UWorldCooperativeSession &session, UWorld &world,
                   IUProgressSink &sink, int budget,
                   WorldSaveRelocation *relocation) const override;
};

class UWorldCreateOp final : public IUCooperativeWorldOp
{
public:
  WorldCoopKind Kind() const noexcept override { return WorldCoopKind::Create; }

  void HandleInit(UWorldCooperativeSession &session, UWorld &world,
                  IUProgressSink &sink, int budget) const override;

  bool HandlePhase(UWorldCooperativeSession &session, UWorld &world,
                   IUProgressSink &sink, int budget,
                   WorldSaveRelocation *relocation) const override;
};

const IUCooperativeWorldOp &GetCooperativeWorldOp(WorldCoopKind kind) noexcept;

} // namespace cutum
