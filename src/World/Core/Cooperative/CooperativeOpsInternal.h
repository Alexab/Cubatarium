#pragma once

#include "World/Core/WorldCooperativeOps.h"

#include <glm/glm.hpp>

namespace cutum
{

class UWorld;

namespace cooperative_ops_internal
{

inline constexpr float kPhaseWeightMetadata = 0.01f;
inline constexpr float kPhaseWeightEntities = 0.01f;
inline constexpr float kPhaseWeightChunks = 0.12f;
inline constexpr float kPhaseWeightSpatial = 0.04f;
inline constexpr float kPhaseWeightRelight = 0.18f;
inline constexpr float kPhaseWeightMeshWarmup = 0.58f;
inline constexpr float kPhaseWeightPrepareView = 0.06f;

inline constexpr float kProceduralFillWeightGenerate = 0.28f;
inline constexpr float kProceduralFillWeightMeshWarmup = 0.46f;

inline constexpr float kCreateWeightInit = 0.02f;
inline constexpr float kCreateWeightGenerate = 0.30f;
inline constexpr float kCreateWeightRelight = 0.16f;
inline constexpr float kCreateWeightMeshWarmup = 0.48f;
inline constexpr float kCreateWeightPrepare = 0.04f;

inline constexpr int kMeshWarmupMaxTicks = 50000;
inline constexpr int kMeshWarmupMaxWallMs = 75000;
inline constexpr int kRelightColumnsMaxWallMs = 60000;
inline constexpr int kStreamUnloadMarginChunks = 1;

static_assert(kPhaseWeightMetadata + kPhaseWeightEntities + kPhaseWeightChunks +
                      kPhaseWeightSpatial + kPhaseWeightRelight +
                      kPhaseWeightMeshWarmup + kPhaseWeightPrepareView ==
                  1.0f,
              "load progress weights must sum to 1");

static_assert(kCreateWeightInit + kCreateWeightGenerate + kCreateWeightRelight +
                      kCreateWeightMeshWarmup + kCreateWeightPrepare ==
                  1.0f,
              "create progress weights must sum to 1");

inline float CooperativeLoadProgressBase()
{
  return kPhaseWeightMetadata + kPhaseWeightEntities + kPhaseWeightChunks +
         kPhaseWeightSpatial;
}

inline float CooperativeLoadProgressAfterMesh()
{
  return CooperativeLoadProgressBase() + kPhaseWeightRelight +
         kPhaseWeightMeshWarmup;
}

inline float CooperativeLoadMeshProgressBase()
{
  return CooperativeLoadProgressBase() + kPhaseWeightRelight;
}

inline float ProceduralFillProgressBase()
{
  return kPhaseWeightMetadata + kPhaseWeightEntities;
}

inline float ProceduralFillProgressAfterGenerate()
{
  return ProceduralFillProgressBase() + kProceduralFillWeightGenerate;
}

inline float ProceduralFillMeshProgressBase()
{
  return ProceduralFillProgressAfterGenerate() + kPhaseWeightRelight;
}

inline float CooperativeCreateMeshProgressBase()
{
  return kCreateWeightInit + kCreateWeightGenerate + kCreateWeightRelight;
}

bool IsWorldColumnSourceTraceEnabled();
void ParkSpawnRingMeshWhileRelightDeferred(UWorld &world);
int CooperativeGenerationSampleBudget(int budget);
glm::ivec3 ResolveSpatialLoadCenter(const UWorld &world);
bool UseParallelChunkGeneration(const UWorld &world);
bool CooperativeTerrainMeshesIncomplete(const UWorld &world, int patch_min_x,
                                        int patch_max_x, int patch_min_z,
                                        int patch_max_z);
bool CooperativeTerrainMeshesIncompleteInPatch(const UWorld &world,
                                               int patch_min_x, int patch_max_x,
                                               int patch_min_z,
                                               int patch_max_z);
bool IsCreateSpawnWarmupSettled(const UWorld &world);
void TickCreateSpawnMeshWarmup(UWorld &world, int budget);
float ComputeRelightLoadProgress(float progress_base, float relight_weight,
                                 size_t chunk_index, size_t chunk_total,
                                 size_t column_done, size_t column_total,
                                 int async_in_flight);
void MarkSpawnAreaPreparedAfterCooperativeLoad(UWorld &world,
                                               WorldCoopKind kind);
void FinalizeCooperativeLoadForEnterGame(UWorld &world, WorldCoopKind kind,
                                         bool spatial_load);
void NoteColumnLightCalculationSettled(UWorld &world,
                                       glm::ivec2 column_block_xz,
                                       int min_world_y, int max_world_y);

} // namespace cooperative_ops_internal

} // namespace cutum
