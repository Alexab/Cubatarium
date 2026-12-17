#include "World/Streaming/DirectTerrainWorldSource.h"
#include "World/Core/World.h"
#include "World/Streaming/WorldStreaming.h"

namespace cutum
{
DirectTerrainWorldSource ReadDirectTerrainWorldSource(const UWorld &world) noexcept
{
  DirectTerrainWorldSource out;out.world=&world;out.manager=&world.GetBlockWorld().GetChunkManager();
  out.creation=world.GetBlockWorld().GetChunkManager().ReadTerrainCreationSource();out.covered|=1;
  const auto *streaming=world.GetStreamingService();out.streaming=streaming;if(!streaming)return out;
  const auto context=streaming->ReadCooperativeTerrainHandoffSource(world);
  out.streamer=context.streamer;out.persistence=context.persistence;out.registry=context.registry;out.operation=context.operation;
  out.populator=context.populator;out.registry_lifetime=context.registry_lifetime;out.covered|=2;
  out.frame=context.frame;out.streaming_revision=context.streaming_revision;out.operation_revision=context.operation_revision;
  out.entry_phase=context.entry_phase;out.operation_kind=context.input.kind;out.operation_phase=context.input.phase;out.covered|=4;
  out.admission=context.admission;out.ingress_epoch=context.ingress.epoch;out.ingress_revision=context.ingress.revision;out.covered|=8;
  out.streaming_enabled=context.streaming_enabled;out.streamer_enabled=context.streamer_enabled;out.fill_allowed=context.fill_allowed;
  out.quiesce_finished=context.quiesce_finished;out.scheduler_replacement=context.scheduler_replacement;out.world_retirement=context.world_retirement;out.covered|=16;
  out.cooperative=context.cooperative;out.blocks_streaming=context.blocks_streaming;out.has_worldgen=context.has_worldgen;
  out.peer_handoff_complete=context.Complete();out.covered|=32;
  out.owned_service=context.owned_service;out.covered|=64; // Actual direct contribution world-owned binding row.
  return out;
}
bool IsDirectTerrainWorldSourceCurrent(const UWorld &world,const DirectTerrainWorldSource &source) noexcept
{
  return source.Complete()&&world.GetBlockWorld().GetChunkManager().IsTerrainCreationSourceCurrent(source.creation)&&
    source.Same(ReadDirectTerrainWorldSource(world));
}
}
