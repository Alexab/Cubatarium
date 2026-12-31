#pragma once
#include "Test/WorldStorageLayout.h"
#include "World/Core/World.h"
#include "World/Streaming/WorldStreaming.h"
#include "World/Streaming/ColumnRecordNodeLayout.h"
#include <nlohmann/json.hpp>

namespace cutum
{
inline nlohmann::json ReadTerrainCreatorSourceLayout()
{
  return {{"status","MEASURED_EXISTING_TERRAIN_CREATOR_LAYOUT_ONLY"},
    {"state_bytes",sizeof(TerrainCreationState)},{"state_align",alignof(TerrainCreationState)},
    {"source_bytes",sizeof(TerrainCreationSource)},{"source_align",alignof(TerrainCreationSource)},
    {"manager_bytes",sizeof(UChunkManager)},{"block_world_bytes",sizeof(UBlockWorld)},
    {"world_bytes",sizeof(UWorld)},{"world_bytes_before_request_provenance",test::world_layout::BeforeRelightProvenance},
    {"world_relight_request_provenance_fixed_bytes",sizeof(RelightRequestAdmission)},{"streamer_bytes",sizeof(UChunkStreamer)},
    {"record_payload_bytes",sizeof(ColumnRecord)},
    {"K02_complete",false},{"M06_complete",false}};
}
}
