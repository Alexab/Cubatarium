#pragma once

#include "Core/Memory/NameStorageSource.h"
#include "World/Mesh/Contracts/ChunkMeshSnapshot.h"
#include "Render/Mesh/GreedyMeshBatch.h"
#include "Blocks/BlockRegistry.h"
#include "Gpu/GlIncludes.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

namespace cutum
{

struct BlockDefinitionCatalog;
class TerrainGpuBufferCensus;
enum class TerrainGpuBufferRole;

/// Max greedy rects written by compute; Rects SSBO / per-slot hold size.
inline constexpr uint32_t kMaxGpuRects = 16384u;
inline constexpr GLsizeiptr kGpuRectsSsboBytes =
    static_cast<GLsizeiptr>(kMaxGpuRects * 9u * sizeof(uint32_t));

struct GpuGreedyEmitState
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  GLuint MaskProgram{0};
  GLuint GreedyProgram{0};
  GLuint EmitProgram{0};
  GLuint PackedEmitProgram{0};
  // Rebuilt on each successful program link and cleared with this state.
  GLint MaskVolumeLocation{-1}, MaskSideLocation{-1}, MaskPadLocation{-1};
  GLint GreedyBakedLightLocation{-1}, GreedySideLocation{-1}, GreedyLightPadLocation{-1};
  GLint EmitNumRectsLocation{-1}, EmitChunkCoordLocation{-1}, EmitSideLocation{-1};
  GLint PackedEmitNumRectsLocation{-1}, PackedEmitLightPreviewLocation{-1};
  GLuint OccSsbo{0};
  GLuint MaskSsbo{0};
  GLuint BlocksSsbo{0};
  GLuint LightsSsbo{0};
  GLuint RectsSsbo{0};
  GLuint CountersSsbo{0};
  GLuint VertSsbo{0};
  GLuint IndexSsbo{0};
  bool BatchInputStoresReady{false};
#endif
  bool InitAttempted{false};
};

bool EnsureGpuOpaqueEmit(GpuGreedyEmitState &state);
void DestroyGpuOpaqueEmit(GpuGreedyEmitState &state);
void InspectGpuOpaqueEmitBuffers(const GpuGreedyEmitState &state,
                                 TerrainGpuBufferRole role, TerrainGpuBufferCensus &out);

/// GPF1: mask → greedy-rect → vertex/index emit on GPU (desktop GL only).
/// When catalog is non-null, eligibility/occupancy use the pinned catalog (Q4).
bool TryGpuOpaqueEmitToBatches(GpuGreedyEmitState &state,
                               const ChunkMeshSnapshot &snapshot,
                               UBlockRegistry &registry, glm::ivec3 coord,
                               std::vector<GreedyMeshBatch> &out_batches,
                               const BlockDefinitionCatalog *catalog = nullptr);

// Requested allocation upper for material scan, vertex assembly, index
// assembly and delivery. The caller already owns the input snapshot and any
// previous output backing before this work begins.
NameStorageEnvelope GpuOpaqueBatchReadbackStorageUpper(size_t rectangles, size_t materials) noexcept;

uint64_t ConsumeGpuOpaqueEmitCount();

} // namespace cutum
