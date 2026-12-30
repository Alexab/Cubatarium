#include "Render/Mesh/GreedyMesher.h"
#include "Render/Mesh/GeometryWorkObservation.h"
#include "Gpu/GlCaps.h"

#include "Blocks/BlockCatalogQueries.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"

#include "World/Mesh/Contracts/ChunkMeshSnapshot.h"
#include "World/Mesh/Contracts/CubeFaceVisibility.h"
#include "World/Mesh/Contracts/MeshNeighborPolicy.h"

#include "World/Mesh/IUChunkMeshReader.h"

#include "World/Chunks/Chunk.h"

#include "World/Chunks/ChunkManager.h"

#include "World/Core/BlockWorld.h"

#include "World/Lighting/LightUtil.h"
#include "World/Math/FluidCellState.h"
#include "World/Physics/FluidBlockResolver.h"
#include "World/Physics/FluidKindPresetUtil.h"

#include <algorithm>
#include <array>
#include <limits>
#include <cstdlib>

#include <cstring>

namespace cutum

{

namespace

{

class UBlockWorldChunkReader : public IUChunkMeshReader

{

public:
  UBlockWorldChunkReader(const UBlockWorld &world, glm::ivec3 chunk_coord,

                         const UChunk *chunk)

      : World(world), ChunkCoordValue(chunk_coord), Chunk(chunk),
        SamplingVolume(world.GetCurrentLightSamplingVolume(chunk_coord))

  {
  }

  glm::ivec3 ChunkCoord() const override { return ChunkCoordValue; }

  BlockId GetBlockLocal(glm::ivec3 local) const override

  {

    return Chunk ? Chunk->GetBlockLocal(local) : BLOCK_AIR;
  }

  BlockId GetBlock(glm::ivec3 world_pos) const override

  {

    return World.GetBlock(world_pos);
  }

  uint8_t GetLightPackedLocal(glm::ivec3 local) const override
  {
    if (SamplingVolume)
      return SamplingVolume
          ->cells[SectionLightVolume::Index(local.x, local.y, local.z)];
    return Chunk ? Chunk->GetLightPackedLocal(local) : 0;
  }

  uint8_t GetLightPacked(glm::ivec3 world_pos) const override
  {
    const auto local = world_pos - ChunkCoordValue * CHUNK_SIZE;
    if (SamplingVolume && local.x >= -2 && local.y >= -2 && local.z >= -2 &&
        local.x < 18 && local.y < 18 && local.z < 18)
      return SamplingVolume
          ->cells[SectionLightVolume::Index(local.x, local.y, local.z)];
    const glm::ivec3 chunk_coord = UChunkManager::WorldToChunk(world_pos);
    const UChunk *chunk = World.GetChunkManager().GetChunk(chunk_coord);
    if (!chunk)
    {
      // Absent slice above a resident column = open sky (see snapshot).
      return ChunkMeshSnapshot::IsAbsentOpenSkyChunk(World, chunk_coord)
                 ? PackLight(kMaxLightLevel, 0)
                 : 0;
    }
    return chunk->GetLightPackedLocal(UChunkManager::WorldToLocal(world_pos));
  }

  uint8_t GetFluidPackedLocal(glm::ivec3 local) const override

  {

    return Chunk ? PackFluidCellState(Chunk->GetFluidLocal(local)) : 0;
  }

  FluidCellState GetFluid(glm::ivec3 world_pos) const override
  {
    return World.GetFluidState(world_pos);
  }

  NeighborLoadState GetNeighborLoadState(glm::ivec3 world_pos) const override
  {
    const glm::ivec3 chunk_coord = UChunkManager::WorldToChunk(world_pos);
    if (!World.GetChunkManager().GetChunk(chunk_coord))
    {
      const glm::ivec3 delta = chunk_coord - ChunkCoordValue;
      const int axis = delta.x != 0 ? 0 : (delta.y != 0 ? 1 : 2);
      const int sign = delta[axis] < 0 ? -1 : 1;
      const int manhattan =
          std::abs(delta.x) + std::abs(delta.y) + std::abs(delta.z);
      // Same policy as ChunkMeshSnapshot: an absent +Y slice is open air.
      if (manhattan == 1 && axis == 1 && sign > 0)
      {
        return NeighborLoadState::Air;
      }
      if (manhattan == 1 && ChunkMeshSnapshot::IsKnownAirAbsentFaceNeighbor(
                                World, chunk_coord, axis, sign))
      {
        return NeighborLoadState::Air;
      }
      return NeighborLoadState::Unknown;
    }
    return NeighborLoadState::Loaded;
  }

private:
  const UBlockWorld &World;

  glm::ivec3 ChunkCoordValue;

  const UChunk *Chunk;
  std::shared_ptr<const SectionLightVolume> SamplingVolume;
};

class USnapshotChunkReader : public IUChunkMeshReader

{

public:
  explicit USnapshotChunkReader(const ChunkMeshSnapshot &snapshot)

      : Snapshot(snapshot)

  {
  }

  glm::ivec3 ChunkCoord() const override { return Snapshot.coord; }
  MeshLightInputs LightInputsPolicy() const override { return Snapshot.lightInputs; }

  BlockId GetBlockLocal(glm::ivec3 local) const override

  {

    return Snapshot.GetBlockLocal(local);
  }

  BlockId GetBlock(glm::ivec3 world_pos) const override

  {

    return Snapshot.GetBlock(world_pos);
  }

  BlockId GetBlockIgnoringOverlay(glm::ivec3 world_pos) const override
  {
    return Snapshot.GetBlockIgnoringOverlay(world_pos);
  }

  uint8_t GetLightPackedLocal(glm::ivec3 local) const override
  {
    return Snapshot.GetLightPackedLocal(local);
  }

  uint8_t GetLightPacked(glm::ivec3 world_pos) const override
  {
    return Snapshot.GetLightPacked(world_pos);
  }

  uint8_t GetFluidPackedLocal(glm::ivec3 local) const override

  {

    return Snapshot.GetFluidPackedLocal(local);
  }

  FluidCellState GetFluid(glm::ivec3 world_pos) const override

  {

    return Snapshot.GetFluid(world_pos);
  }

  NeighborLoadState GetNeighborLoadState(glm::ivec3 world_pos) const override
  {
    return Snapshot.GetNeighborLoadState(world_pos);
  }

private:
  const ChunkMeshSnapshot &Snapshot;
};

bool MeshIsLiquid(UBlockRegistry &registry,
                  const BlockDefinitionCatalog *catalog, BlockId id)
{
  if (catalog)
  {
    return CatalogIsLiquid(catalog, id);
  }
  return registry.IsLiquid(id);
}

bool MeshBlocksMovement(UBlockRegistry &registry,
                        const BlockDefinitionCatalog *catalog, BlockId id)
{
  if (catalog)
  {
    return CatalogBlocksMovement(catalog, id);
  }
  return registry.BlocksMovement(id);
}

bool MeshIsFluidPermeable(UBlockRegistry &registry,
                          const BlockDefinitionCatalog *catalog, BlockId id)
{
  if (catalog)
  {
    return CatalogIsFluidPermeable(catalog, id);
  }
  return registry.IsFluidPermeable(id);
}

bool CellHasRenderableFluid(IUChunkMeshReader &reader, UBlockRegistry &registry,
                            const BlockDefinitionCatalog *catalog,
                            glm::ivec3 world_pos)
{
  const BlockId id = reader.GetBlock(world_pos);
  if (MeshIsLiquid(registry, catalog, id))
  {
    return true;
  }
  if (MeshIsFluidPermeable(registry, catalog, id) &&
      FluidCellHasActiveFluid(PackFluidCellState(reader.GetFluid(world_pos))))
  {
    return true;
  }
  // R06 residual: overlay forces GetBlock=AIR while shellBlocks/shellFluid
  // keep water / waterlogged occupancy for hide decisions.
  if (id == BLOCK_AIR)
  {
    const BlockId raw = reader.GetBlockIgnoringOverlay(world_pos);
    if (raw != BLOCK_AIR && MeshIsLiquid(registry, catalog, raw))
    {
      return true;
    }
    if (raw != BLOCK_AIR && MeshIsFluidPermeable(registry, catalog, raw) &&
        FluidCellHasActiveFluid(PackFluidCellState(reader.GetFluid(world_pos))))
    {
      return true;
    }
  }
  return false;
}

bool NeighborHidesFace(IUChunkMeshReader &reader, UBlockRegistry &registry,
                       const BlockDefinitionCatalog *catalog, BlockId face_id,
                       glm::ivec3 block_pos, glm::ivec3 neighbor_offset)

{

  const glm::ivec3 neighbor_pos = block_pos + neighbor_offset;

  if (ShouldSkipFaceForNeighbor(reader.GetNeighborLoadState(neighbor_pos)))
  {
    // Sysreset v2: Unknown (true unloaded) always hides — including liquid.
    // Void-emit into unloaded was the distant water-wall root. Overlay-missing
    // (shell present, GetBlock forced AIR) still hides via raw≠AIR check below
    // only when neighbor is classified Unknown for other reasons; for liquid
    // toward true void we no longer emit closing sheets.
    return true;
  }

  const BlockId neighbor = reader.GetBlock(neighbor_pos);

  const BlockRenderStyle face_style =
      catalog ? CatalogGetRenderStyle(catalog, face_id)
              : registry.GetRenderStyle(face_id);
  const BlockRenderStyle neighbor_style =
      catalog ? CatalogGetRenderStyle(catalog, neighbor)
              : registry.GetRenderStyle(neighbor);

  if (face_style != BlockRenderStyle::Fluid &&
      !MeshIsLiquid(registry, catalog, face_id))
  {
    const auto decision =
        DecideCubeFace(CubeFaceMaterialWord(face_id, registry, catalog),
                       CubeFaceMaterialWord(neighbor, registry, catalog));
    return decision == CubeFaceDecision::Hidden;
  }

  // Cross plants are separate card geometry. Their movement occupancy (which
  // may be explicitly solid for unusual content) must never hide the cube
  // face beneath or beside the sprite. Exception: a FLUID face toward a
  // waterlogged cross plant (kelp inside the ocean) is fluid-fluid — it must
  // cull, or every plant renders as a water box/shell (user report:
  // "водоросли в блоках воды"; the Cross early-return used to shadow the
  // fluid-waterlogged hide rules below).
  if (neighbor_style == BlockRenderStyle::Cross)
  {
    if (face_style == BlockRenderStyle::Fluid &&
        CellHasRenderableFluid(reader, registry, catalog, neighbor_pos))
    {
      return true;
    }
    return false;
  }

  if (neighbor == BLOCK_AIR)
  {
    // R06 overlay: GetBlock forced AIR while shellBlocks/shellFluid stay
    // voxel-true. Source water often packs fluid=0 (Level/Kind unset), so also
    // check raw shell block id; shellFluid active covers waterlogged permeable.
    if (MeshIsLiquid(registry, catalog, face_id) ||
        face_style == BlockRenderStyle::Fluid)
    {
      if (FluidCellHasActiveFluid(
              PackFluidCellState(reader.GetFluid(neighbor_pos))))
      {
        return true;
      }
      const BlockId raw = reader.GetBlockIgnoringOverlay(neighbor_pos);
      if (raw == face_id || MeshIsLiquid(registry, catalog, raw))
      {
        return true;
      }
    }
    return false;
  }

  if (face_style == BlockRenderStyle::Cutout)

  {

    if (neighbor_style == BlockRenderStyle::Cutout)

    {

      return false;
    }
  }

  if (neighbor == face_id && !MeshBlocksMovement(registry, catalog, face_id))

  {

    return true;
  }

  if (face_style == BlockRenderStyle::Fluid &&
      CellHasRenderableFluid(reader, registry, catalog, neighbor_pos))
  {
    // The neighbor cell presents the water surface itself. Hide the face
    // against a real waterlogged permeable block (leaves/plants in water):
    // the separating plane was the floating water rectangle inside flooded
    // crowns. But an overlay-hidden liquid (GetBlock=AIR, raw=liquid, R06)
    // must KEEP its surface face — the surface renders through that cell.
    if (MeshIsLiquid(registry, catalog, neighbor) && neighbor == face_id)
    {
      return true;
    }
    if (neighbor != BLOCK_AIR &&
        MeshIsFluidPermeable(registry, catalog, neighbor))
    {
      return true;
    }
    return false;
  }

  const bool face_transparent = catalog ? CatalogIsTransparent(catalog, face_id)
                                        : registry.IsTransparent(face_id);

  const bool neighbor_transparent =
      catalog ? CatalogIsTransparent(catalog, neighbor)
              : registry.IsTransparent(neighbor);

  if (face_transparent && neighbor_transparent)
  {
    if (face_style == BlockRenderStyle::Fluid &&
        MeshIsFluidPermeable(registry, catalog, neighbor))
    {
      return false;
    }
    return true;
  }

  const BlockRenderStyle neighbor_render_style =
      catalog ? CatalogGetRenderStyle(catalog, neighbor)
              : registry.GetRenderStyle(neighbor);

  if (face_style == BlockRenderStyle::Fluid && !neighbor_transparent)

  {

    return true;
  }

  if (!face_transparent && neighbor_render_style == BlockRenderStyle::Fluid)

  {

    return false;
  }

  if (!face_transparent && neighbor_transparent &&

      MeshBlocksMovement(registry, catalog, neighbor))

  {

    if (neighbor_render_style == BlockRenderStyle::Fluid)

    {

      return false;
    }

    const glm::ivec3 beyond_pos = neighbor_pos + neighbor_offset;

    const glm::ivec3 before_pos = block_pos - neighbor_offset;

    const BlockId beyond = reader.GetBlock(beyond_pos);

    const BlockId before = reader.GetBlock(before_pos);

    const bool beyond_open =

        (beyond == BLOCK_AIR || !MeshBlocksMovement(registry, catalog, beyond));

    const bool before_solid =

        (before != BLOCK_AIR && MeshBlocksMovement(registry, catalog, before));

    if (beyond_open && before_solid)

    {

      return false;
    }

    if (beyond_open)

    {

      return true;
    }

    return false;
  }

  if (MeshBlocksMovement(registry, catalog, neighbor))

  {

    return true;
  }

  return false;
}

bool WaterloggedNeighborHidesFace(IUChunkMeshReader &reader,
                                  UBlockRegistry &registry,
                                  const BlockDefinitionCatalog *catalog,
                                  BlockId fluid_id, glm::ivec3 block_pos,
                                  glm::ivec3 neighbor_offset)
{
  // A waterlogged cell's fluid faces follow the SAME visibility rules as
  // fluid blocks: toward fluid-bearing neighbors (same-id cull, permeable
  // hide) AND toward opaque/air (fluid→opaque hides, fluid→air draws). The
  // old fluid-neighbor-only gate returned "not hidden" for every other
  // neighbor, drawing water planes into seabed walls and floors around
  // submerged plants (user report: "блоки воды" на глубине).
  return NeighborHidesFace(reader, registry, catalog, fluid_id, block_pos,
                           neighbor_offset);
}

uint8_t FaceLightPacked(IUChunkMeshReader &reader, glm::ivec3 block_pos,
                        glm::ivec3 neighbor_offset)
{
  if (reader.LightInputsPolicy() == MeshLightInputs::PhysicalField) return 0;
  const glm::ivec3 face_air = block_pos + neighbor_offset;
  const uint8_t face_light = reader.GetLightPacked(face_air);
  if (face_light != 0)
  {
    return face_light;
  }
  // Side-wall place: underside (−Y) air can be wiped to 0 by sky remove while
  // horizontal neighbors still carry skylight — sample them before solid.
  static constexpr glm::ivec3 kHoriz[] = {
      {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
  uint8_t best = 0;
  int best_sum = 0;
  for (const glm::ivec3 &o : kHoriz)
  {
    const uint8_t packed = reader.GetLightPacked(face_air + o);
    const int sum = UnpackSky(packed) + UnpackBlock(packed);
    if (sum > best_sum)
    {
      best_sum = sum;
      best = packed;
    }
  }
  if (best != 0)
  {
    return best;
  }
  return reader.GetLightPacked(block_pos);
}

void AppendWaterloggedFluidQuads(IUChunkMeshReader &reader,
                                 UBlockRegistry &registry,
                                 const BlockDefinitionCatalog *catalog,
                                 std::vector<GreedyQuad> &quads, int max_mesh_y)
{
  const UBlockDefinitionStorage *definitions = registry.GetDefinitions();
  if (definitions == nullptr)
  {
    return;
  }

  const glm::ivec3 chunk_coord = reader.ChunkCoord();
  // The host block, fluid level and resolved material are identical for
  // all six faces. Resolve each wet cell once for this mesh. Occlusion
  // and lighting still use the actual neighbor of each emitted face.
  const auto origin = chunk_coord * CHUNK_SIZE;
  const auto cell_index = [](glm::ivec3 p)
  { return p.x + CHUNK_SIZE * (p.y + CHUNK_SIZE * p.z); };
  std::array<BlockId, CHUNK_VOLUME> fluid_ids{};
  std::array<uint8_t, CHUNK_VOLUME> levels{};
  bool has_fluid = false;
  for (int z = 0; z < CHUNK_SIZE; ++z)
    for (int y = 0; y < CHUNK_SIZE; ++y)
      for (int x = 0; x < CHUNK_SIZE; ++x)
      {
        const glm::ivec3 local(x, y, z);
        if (!MeshIsFluidPermeable(registry, catalog, reader.GetBlockLocal(local)))
          continue;
        const auto pos = origin + local;
        const uint8_t packed = PackFluidCellState(reader.GetFluid(pos));
        if (!FluidCellHasActiveFluid(packed))
          continue;
        const auto id = UFluidBlockResolver::ResolveFluidBlockIdForMesh(
            reader, *definitions, pos);
        if (id == BLOCK_AIR)
          continue;
        const auto index = cell_index(local);
        fluid_ids[index] = id;
        levels[index] = packed;
        has_fluid = true;
      }
  if (!has_fluid)
    return;

  BlockId mask[CHUNK_SIZE][CHUNK_SIZE];
  const bool baked_light = reader.LightInputsPolicy() == MeshLightInputs::Baked;
  uint8_t fluid_mask[CHUNK_SIZE][CHUNK_SIZE];
  uint8_t light_mask[CHUNK_SIZE][CHUNK_SIZE];

  for (int axis = 0; axis < 3; ++axis)
  {
    const int u_axis = (axis + 1) % 3;
    const int v_axis = (axis + 2) % 3;
    for (int sign = -1; sign <= 1; sign += 2)
    {
      for (int slice = 0; slice < CHUNK_SIZE; ++slice)
      {
        if (axis == 1 && max_mesh_y >= 0 && slice > max_mesh_y)
        {
          continue;
        }

        std::memset(mask, 0, sizeof(mask));
        std::memset(fluid_mask, 0, sizeof(fluid_mask));
        std::memset(light_mask, 0, sizeof(light_mask));

        for (int v = 0; v < CHUNK_SIZE; ++v)
        {
          for (int u = 0; u < CHUNK_SIZE; ++u)
          {
            glm::ivec3 local(0);
            local[axis] = slice;
            local[u_axis] = u;
            local[v_axis] = v;

            const auto index = cell_index(local);
            const auto fluid_id = fluid_ids[index];
            if (fluid_id == BLOCK_AIR)
              continue;
            const auto packed = levels[index];
            const auto world_pos = origin + local;
            glm::ivec3 neighbor_offset(0);
            neighbor_offset[axis] = sign;
            if (WaterloggedNeighborHidesFace(reader, registry, catalog,
                                             fluid_id, world_pos,
                                             neighbor_offset))
            {
              continue;
            }

            mask[v][u] = fluid_id;
            fluid_mask[v][u] = packed;
            light_mask[v][u] =
                FaceLightPacked(reader, world_pos, neighbor_offset);
          }
        }

        for (int v = 0; v < CHUNK_SIZE; ++v)
        {
          for (int u = 0; u < CHUNK_SIZE; ++u)
          {
            const BlockId id = mask[v][u];
            if (id == BLOCK_AIR)
            {
              continue;
            }

            int width = 1;
            while (u + width < CHUNK_SIZE && mask[v][u + width] == id &&
                   fluid_mask[v][u + width] == fluid_mask[v][u] &&
                   (!baked_light || light_mask[v][u + width] == light_mask[v][u]))
            {
              ++width;
            }

            int height = 1;
            bool done = false;
            while (v + height < CHUNK_SIZE && !done)
            {
              for (int k = 0; k < width; ++k)
              {
                if (mask[v + height][u + k] != id ||
                    fluid_mask[v + height][u + k] != fluid_mask[v][u] ||
                    (baked_light && light_mask[v + height][u + k] != light_mask[v][u]))
                {
                  done = true;
                  break;
                }
              }
              if (!done)
              {
                ++height;
              }
            }

            GreedyQuad quad;
            quad.axis = axis;
            quad.slice = slice;
            quad.u = u;
            quad.v = v;
            quad.width = width;
            quad.height = height;
            quad.Id = id;
            quad.faceSign = sign;
            quad.LightPacked = light_mask[v][u];
            quad.FluidPacked = fluid_mask[v][u];
            quads.push_back(quad);

            for (int dv = 0; dv < height; ++dv)
            {
              for (int du = 0; du < width; ++du)
              {
                mask[v + dv][u + du] = BLOCK_AIR;
              }
            }
          }
        }
      }
    }
  }
}

int MaxMeshLocalY(IUChunkMeshReader &reader, UBlockRegistry &registry,
                  const BlockDefinitionCatalog *catalog)

{

  int max_y = -1;
  const glm::ivec3 chunk_coord = reader.ChunkCoord();

  for (int z = 0; z < CHUNK_SIZE; ++z)

  {

    for (int y = 0; y < CHUNK_SIZE; ++y)

    {

      for (int x = 0; x < CHUNK_SIZE; ++x)

      {

        const glm::ivec3 local(x, y, z);
        const BlockId id = reader.GetBlockLocal(local);

        const BlockRenderStyle style = catalog
                                           ? CatalogGetRenderStyle(catalog, id)
                                           : registry.GetRenderStyle(id);
        if (id != BLOCK_AIR && style != BlockRenderStyle::Cross)

        {

          max_y = std::max(max_y, y);
        }
        else if (MeshIsFluidPermeable(registry, catalog, id))
        {
          const glm::ivec3 world_pos(chunk_coord.x * CHUNK_SIZE + local.x,
                                     chunk_coord.y * CHUNK_SIZE + local.y,
                                     chunk_coord.z * CHUNK_SIZE + local.z);
          if (PackFluidCellState(reader.GetFluid(world_pos)) != 0)
          {
            max_y = std::max(max_y, y);
          }
        }
      }
    }
  }

  return max_y;
}

// An open source top ends 1/8 block below an opaque neighbour's underside.
// Close just that exposed edge. A full face between the two water cells
// would leave a visible sheet throughout the lake.
void AppendSourceRoofEdges(IUChunkMeshReader &reader, UBlockRegistry &registry,
                           const BlockDefinitionCatalog *catalog, BlockId id,
                           glm::ivec3 pos, glm::ivec3 local, uint8_t packed,
                           uint8_t light, std::vector<GreedyQuad> &quads)
{
  const auto fallback = catalog ? nullptr : registry.GetDefinitionsCatalogSnapshot();
  const auto *def = FindCatalogDefinition(catalog ? catalog : fallback.get(), id);
  if (!IsWaterFluidDefinition(def) || !UnpackFluidCellState(packed).IsSource())
    return;
  for (int axis : {0, 2})
    for (int sign : {-1, 1})
    {
      glm::ivec3 adjacent = pos;
      adjacent[axis] += sign;
      const auto roof = adjacent + glm::ivec3(0, 1, 0);
      if (reader.GetBlock(adjacent) != id)
        continue;
      // The snapshot includes axial neighbours only. At a top corner
      // the diagonal roof is outside the geometry stamps. Resolve it
      // against the live tagged medium instead of guessing it is solid.
      const bool corner = local.y == CHUNK_SIZE - 1 &&
                          (local[axis] + sign < 0 || local[axis] + sign >= CHUNK_SIZE);
      if constexpr (GlCaps::IsGlesBuild())
      {
        if (corner)
          continue; // GLES has no tagged medium.
      }
      if (!corner)
      {
        if (ShouldSkipFaceForNeighbor(reader.GetNeighborLoadState(roof)))
          continue;
        const auto above = reader.GetBlock(roof);
        if (above == BLOCK_AIR || (catalog ? CatalogIsTransparent(catalog, above)
                                          : registry.IsTransparent(above)))
          continue;
      }
      quads.push_back({axis, local[axis], local[(axis + 1) % 3],
                       local[(axis + 2) % 3], 1, 1, id, sign, light,
                       packed ? packed : uint8_t{1},
                       corner ? GreedyQuad::RoofCorner : GreedyQuad::RoofEdge});
    }
}

std::vector<GreedyQuad>
BuildChunkMeshImpl(IUChunkMeshReader &reader, UBlockRegistry &registry,
                   const BlockDefinitionCatalog *catalog)

{
  GeometryWorkObservation::NoteCpuMeshBuild();
  const bool baked_light = reader.LightInputsPolicy() == MeshLightInputs::Baked;
  std::vector<GreedyQuad> quads;

  quads.reserve(512);

  const glm::ivec3 chunk_coord = reader.ChunkCoord();

  const int max_mesh_y = MaxMeshLocalY(reader, registry, catalog);

  BlockId mask[CHUNK_SIZE][CHUNK_SIZE];

  uint8_t fluid_mask[CHUNK_SIZE][CHUNK_SIZE];
  uint8_t light_mask[CHUNK_SIZE][CHUNK_SIZE];
  uint8_t fluid_surface_mask[CHUNK_SIZE][CHUNK_SIZE];

  for (int axis = 0; axis < 3; ++axis)

  {

    const int u_axis = (axis + 1) % 3;

    const int v_axis = (axis + 2) % 3;

    for (int sign = -1; sign <= 1; sign += 2)

    {

      for (int slice = 0; slice < CHUNK_SIZE; ++slice)

      {

        if (axis == 1 && max_mesh_y >= 0 && slice > max_mesh_y)

        {

          continue;
        }

        std::memset(mask, 0, sizeof(mask));

        std::memset(fluid_mask, 0, sizeof(fluid_mask));
        std::memset(light_mask, 0, sizeof(light_mask));
        std::memset(fluid_surface_mask, 0, sizeof(fluid_surface_mask));

        for (int v = 0; v < CHUNK_SIZE; ++v)

        {

          for (int u = 0; u < CHUNK_SIZE; ++u)

          {

            glm::ivec3 local(0);

            local[axis] = slice;

            local[u_axis] = u;

            local[v_axis] = v;

            const glm::ivec3 world_pos(chunk_coord.x * CHUNK_SIZE + local.x,

                                       chunk_coord.y * CHUNK_SIZE + local.y,

                                       chunk_coord.z * CHUNK_SIZE + local.z);

            const BlockId id = reader.GetBlockLocal(local);

            if (id == BLOCK_AIR)

            {

              continue;
            }

            const BlockRenderStyle id_style =
                catalog ? CatalogGetRenderStyle(catalog, id)
                        : registry.GetRenderStyle(id);
            if (id_style == BlockRenderStyle::Cross)

            {

              continue;
            }

            glm::ivec3 neighbor_offset(0);

            neighbor_offset[axis] = sign;

            if (NeighborHidesFace(reader, registry, catalog, id, world_pos,

                                  neighbor_offset))

            {

              continue;
            }

            mask[v][u] = id;
            light_mask[v][u] =
                FaceLightPacked(reader, world_pos, neighbor_offset);

            // Liquid quads carry the real packed fluid state (level bits feed
            // the W4 surface height); legacy sources that pack to 0 keep the
            // old nonzero marker so shell/fluid passes still see them.
            const uint8_t packed_fluid =
                PackFluidCellState(reader.GetFluid(world_pos));
            if (MeshIsLiquid(registry, catalog, id))
            {
              fluid_mask[v][u] =
                  packed_fluid != 0 ? packed_fluid : static_cast<uint8_t>(1);
              if (axis == 1 && sign > 0)
                AppendSourceRoofEdges(reader, registry, catalog, id, world_pos,
                                      local, packed_fluid, light_mask[v][u], quads);
              // W4: liquid cells with no renderable fluid above carry the
              // fluid surface; their quads are truncated to FluidCellHeight.
              fluid_surface_mask[v][u] =
                  CellHasRenderableFluid(reader, registry, catalog,
                                         world_pos + glm::ivec3(0, 1, 0))
                      ? static_cast<uint8_t>(0)
                      : (packed_fluid != 0 ? static_cast<uint8_t>(1)
                                           : static_cast<uint8_t>(2));
            }
            else
            {
              fluid_mask[v][u] = packed_fluid;
            }
          }
        }

        for (int v = 0; v < CHUNK_SIZE; ++v)

        {

          for (int u = 0; u < CHUNK_SIZE; ++u)

          {

            const BlockId id = mask[v][u];

            if (id == BLOCK_AIR)

            {

              continue;
            }

            int width = 1;

            while (u + width < CHUNK_SIZE && mask[v][u + width] == id &&
                   (!baked_light || light_mask[v][u + width] == light_mask[v][u]) &&

                   fluid_mask[v][u + width] == fluid_mask[v][u] &&
                   fluid_surface_mask[v][u + width] == fluid_surface_mask[v][u])

            {

              ++width;
            }

            int height = 1;

            bool done = false;

            while (v + height < CHUNK_SIZE && !done)

            {

              for (int k = 0; k < width; ++k)

              {

                if (mask[v + height][u + k] != id ||
                    (baked_light && light_mask[v + height][u + k] != light_mask[v][u]) ||

                    fluid_mask[v + height][u + k] != fluid_mask[v][u] ||
                    fluid_surface_mask[v + height][u + k] !=
                        fluid_surface_mask[v][u])

                {

                  done = true;

                  break;
                }
              }

              if (!done)

              {

                ++height;
              }
            }

            GreedyQuad quad;

            quad.axis = axis;

            quad.slice = slice;

            quad.u = u;

            quad.v = v;

            quad.width = width;

            quad.height = height;

            quad.Id = id;

            quad.faceSign = sign;

            quad.LightPacked = light_mask[v][u];

            quad.FluidPacked = fluid_mask[v][u];
            quad.FluidSurface = fluid_surface_mask[v][u];

            quads.push_back(quad);

            for (int dv = 0; dv < height; ++dv)

            {

              for (int du = 0; du < width; ++du)

              {

                mask[v + dv][u + du] = BLOCK_AIR;
              }
            }
          }
        }
      }
    }
  }

  AppendWaterloggedFluidQuads(reader, registry, catalog, quads, max_mesh_y);

  return quads;
}

} // namespace

std::vector<GreedyQuad>
UGreedyMesher::BuildChunkMesh(const UBlockWorld &world, glm::ivec3 chunk_coord,
                              UBlockRegistry &registry,
                              const BlockDefinitionCatalog *catalog)

{

  const UChunk *chunk = world.GetChunkManager().GetChunk(chunk_coord);

  if (!chunk)

  {

    return {};
  }

  UBlockWorldChunkReader reader(world, chunk_coord, chunk);

  return BuildChunkMeshImpl(reader, registry, catalog);
}

std::vector<GreedyQuad>

UGreedyMesher::BuildChunkMesh(const ChunkMeshSnapshot &snapshot,
                              UBlockRegistry &registry,
                              const BlockDefinitionCatalog *catalog)

{

  USnapshotChunkReader reader(snapshot);

  return BuildChunkMeshImpl(reader, registry, catalog);
}

std::optional<SectionNoSurfaceProof> UGreedyMesher::CaptureNoSurface(
    const UBlockWorld &world, glm::ivec3 coord, UBlockRegistry &registry,
    std::shared_ptr<const BlockDefinitionCatalog> catalog)
{
  for (int axis = 0; axis < 3; ++axis)
  {
    const int64_t origin = int64_t(coord[axis]) * CHUNK_SIZE;
    if (origin < int64_t(std::numeric_limits<int>::min()) + 1 ||
        origin > int64_t(std::numeric_limits<int>::max()) - CHUNK_SIZE)
      return std::nullopt;
  }
  const auto inputs = world.CaptureGeometryRenderInputs(coord, catalog);
  if (!inputs.valid || !world.GetChunkManager().GetChunk(coord))
    return std::nullopt;
  const auto snapshot = ChunkMeshSnapshot::CaptureGeometry(world, coord);
  if (!inputs.Matches(snapshot.GeometryRenderInputs(catalog)))
    return std::nullopt;
  // The interior is six-connected. A mix of air and cubes necessarily
  // exposes a face at an air/cube transition. Otherwise it is either all
  // air, or every cell must be an opaque solid cube. DecideCubeFace hides
  // every interior face between such cubes, even with different block IDs.
  BlockId last_opaque = BLOCK_AIR;
  const auto opaque_cube = [&](BlockId id)
  {
    if (id == BLOCK_AIR)
      return false;
    if (id == last_opaque)
      return true;
    if (!FindCatalogDefinition(catalog.get(), id) ||
        CatalogGetRenderStyle(catalog.get(), id) != BlockRenderStyle::UCube ||
        CatalogIsTransparent(catalog.get(), id) ||
        MeshIsLiquid(registry, catalog.get(), id) ||
        !MeshBlocksMovement(registry, catalog.get(), id))
      return false;
    last_opaque = id;
    return true;
  };
  const bool empty = snapshot.blocks.front() == BLOCK_AIR;
  for (size_t i = 0; i < snapshot.blocks.size(); ++i)
  {
    const auto id = snapshot.blocks[i];
    if (FluidCellHasActiveFluid(snapshot.fluid_packed[i]) ||
        (empty ? id != BLOCK_AIR : !opaque_cube(id)))
      return std::nullopt;
  }
  if (!empty)
  {
    // All six planes must close the section. GetBlock treats an overlaid
    // missing face as air even if its raw shell still contains solid blocks.
    if (snapshot.boundaryOverlay.active && snapshot.boundaryOverlay.missingNeighborFaces)
      return std::nullopt;
    for (const auto id : snapshot.shellBlocks)
      if (!opaque_cube(id))
        return std::nullopt;
  }
  if (!inputs.Matches(world.CaptureGeometryRenderInputs(coord, catalog)))
    return std::nullopt;
  return SectionNoSurfaceProof(inputs);
}

} // namespace cutum
