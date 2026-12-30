#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Core/BlockWorld.h"
#include "World/Lighting/ChunkRelightSolver.h"
#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <tuple>
#include <unordered_map>

namespace cutum
{
namespace
{

using Geometry = std::array<BlockId, CHUNK_VOLUME>;
using LightData = std::array<uint8_t, CHUNK_VOLUME>;
using ColumnBottoms = std::unordered_map<glm::ivec3, int, IVec3Hash>;

bool CoordLess(glm::ivec3 a, glm::ivec3 b)
{
  return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z);
}

bool InChunkLocal(glm::ivec3 p)
{
  return p.x >= 0 && p.x < CHUNK_SIZE && p.y >= 0 && p.y < CHUNK_SIZE &&
         p.z >= 0 && p.z < CHUNK_SIZE;
}

} // namespace

UChunkRelightSnapshot::ComputeStorageLayout
UChunkRelightSnapshot::GetComputeStorageLayout() noexcept
{
  return UChunkRelightSolver::GetComputeStorageLayout();
}

BlockId UChunkRelightSnapshot::GetBlock(glm::ivec3 p) const
{
  const auto *data = GeometryData(UChunkManager::WorldToChunk(p));
  return data ? (*data)[static_cast<size_t>(
                    UChunk::LocalIndex(UChunkManager::WorldToLocal(p)))]
              : BLOCK_AIR;
}

const Geometry *UChunkRelightSnapshot::GeometryData(glm::ivec3 c) const
{
  return Data.GeometryData(c);
}

bool UChunkRelightSnapshot::HasChunk(glm::ivec3 c) const
{
  return Data.WriteChunks.count(c) != 0;
}

bool UChunkRelightSnapshot::HasComputeChunk(glm::ivec3 c) const
{
  return Data.ComputeChunks.count(c) != 0;
}

bool UChunkRelightSnapshot::IsKnownGeometry(glm::ivec3 c) const
{
  return Data.IsKnownGeometry(c);
}

bool UChunkRelightSnapshot::HasLight(glm::ivec3 c) const
{
  return Data.Light.count(c) != 0;
}

int UChunkRelightSnapshot::GetSkyLight(glm::ivec3 p) const
{
  return GetSkyLightLocal(UChunkManager::WorldToChunk(p),
                          UChunkManager::WorldToLocal(p));
}

int UChunkRelightSnapshot::GetBlockLight(glm::ivec3 p) const
{
  return GetBlockLightLocal(UChunkManager::WorldToChunk(p),
                            UChunkManager::WorldToLocal(p));
}

int UChunkRelightSnapshot::GetSkyLightLocal(glm::ivec3 c, glm::ivec3 p) const
{
  const auto it = Data.Light.find(c);
  return it == Data.Light.end() || !InChunkLocal(p)
             ? 0
             : UnpackSky(it->second[UChunk::LocalIndex(p)]);
}

int UChunkRelightSnapshot::GetBlockLightLocal(glm::ivec3 c, glm::ivec3 p) const
{
  const auto it = Data.Light.find(c);
  return it == Data.Light.end() || !InChunkLocal(p)
             ? 0
             : UnpackBlock(it->second[UChunk::LocalIndex(p)]);
}

void UChunkRelightSnapshot::SetLightLocal(glm::ivec3 c, glm::ivec3 p, int sky,
                                          int block)
{
  const auto it = Data.Light.find(c);
  if (it != Data.Light.end() && InChunkLocal(p))
    it->second[UChunk::LocalIndex(p)] = PackLight(sky, block);
}

void UChunkRelightSnapshot::WriteSkyLight(glm::ivec3 p, int level)
{
  SetLightLocal(UChunkManager::WorldToChunk(p), UChunkManager::WorldToLocal(p),
                level, GetBlockLight(p));
}

void UChunkRelightSnapshot::WriteBlockLight(glm::ivec3 p, int level)
{
  SetLightLocal(UChunkManager::WorldToChunk(p), UChunkManager::WorldToLocal(p),
                GetSkyLight(p), level);
}

void UChunkRelightSnapshot::ClearChunkLight(glm::ivec3 c)
{
  const auto it = Data.Light.find(c);
  if (it != Data.Light.end())
    it->second.fill(0);
}

UChunkRelightSnapshot UChunkRelightSnapshot::Capture(const UBlockWorld &world,
                                                     const RelightJobSpec &spec)
{
  return CaptureImpl(world, spec, nullptr);
}

UChunkRelightSnapshot UChunkRelightSnapshot::CaptureSections(
    const UBlockWorld &world, const RelightJobSpec &spec,
    const std::vector<glm::ivec3> &sections)
{
  return CaptureImpl(world, spec, &sections);
}

NameStorageEnvelope UChunkRelightSnapshot::InspectBackingStorage() const noexcept
{
  StlSourceStorage out;
  out.Hash(Data.Blocks);
  out.Hash(Data.SkyContextBlocks);
  out.Hash(Data.Light);
  out.Hash(Data.WriteChunks);
  out.Hash(Data.ComputeChunks);
  out.Hash(Data.KnownGeometry);
  out.VectorBacking(Data.ReadSet);
  Data.Spec.AddBackingStorage(out);
  return out.bytes;
}

UChunkRelightSnapshot UChunkRelightSnapshot::CaptureImpl(
    const UBlockWorld &world, const RelightJobSpec &spec,
    const std::vector<glm::ivec3> *sections)
{
  UChunkRelightSnapshot snapshot;
  auto &d = snapshot.Data;
  d.Spec = spec;
  d.InputProfile = world.GetVerticalProfile();
  d.WorldMaxY = d.InputProfile.MaxY;
  d.InputLightingConfiguration = world.GetLightingConfigurationIdentity();
  d.InputContextCaptured = d.InputProfile.IsValid();
  d.AdmittedInputDomain =
      RelightCaptureInputDomain::Read(d.InputProfile, d.Spec, sections);
  if (!d.InputContextCaptured || spec.max_world_y < spec.min_world_y)
    return snapshot;
  const int low_y = (std::max)(spec.min_world_y, d.InputProfile.MinY);
  const int high_y = (std::min)(spec.max_world_y, d.InputProfile.MaxY);
  if (high_y < low_y)
    return snapshot;

  std::vector<glm::ivec3> ordered;
  {
    std::unordered_set<glm::ivec3, IVec3Hash> context;
    {
      std::unordered_set<glm::ivec3, IVec3Hash> targets;
      if (sections)
      {
        for (const auto c : *sections)
          if (c.y >= FloorDiv(low_y, CHUNK_SIZE) &&
              c.y <= FloorDiv(high_y, CHUNK_SIZE))
            targets.insert(c);
      }
      else
      {
        for (const auto source : spec.block_positions)
        {
          const auto ground = UChunkManager::WorldToChunk(source);
          const int radius = spec.column_center_only ? 0 : 1;
          for (int dx = -radius; dx <= radius; ++dx)
            for (int dz = -radius; dz <= radius; ++dz)
              for (int cy = FloorDiv(low_y, CHUNK_SIZE);
                   cy <= FloorDiv(high_y, CHUNK_SIZE); ++cy)
                targets.insert({ground.x + dx, cy, ground.z + dz});
        }
        for (const auto coord : spec.known_air_output_sections)
          if (d.InputProfile.SliceBounds(coord.y, CHUNK_SIZE) &&
              !world.GetChunkManager().HasChunk(coord))
            targets.insert(coord);
        for (const auto coord : spec.light_sample_output_sections)
          if (d.InputProfile.SliceBounds(coord.y, CHUNK_SIZE))
            targets.insert(coord);
      }
      d.CaptureTargets = targets.size();
      for (const auto target : targets)
      {
        if (world.GetChunkManager().HasChunk(target) ||
            (((sections && spec.include_known_air_outputs) ||
              std::find(spec.known_air_output_sections.begin(),
                        spec.known_air_output_sections.end(),
                        target) != spec.known_air_output_sections.end() ||
              std::find(spec.light_sample_output_sections.begin(),
                        spec.light_sample_output_sections.end(),
                        target) != spec.light_sample_output_sections.end()) &&
             world.CaptureRelightInputStamp(target).missingEvidence ==
                 MissingChunkEvidence::KnownAir))
          d.WriteChunks.insert(target);
        for (int dx = -1; dx <= 1; ++dx)
          for (int dy = -1; dy <= 1; ++dy)
            for (int dz = -1; dz <= 1; ++dz)
            {
              const auto c = target + glm::ivec3(dx, dy, dz);
              if (d.InputProfile.SliceBounds(c.y, CHUNK_SIZE))
                context.insert(c);
            }
      }
    }

    d.ImmediateReads = context.size();
    if (spec.include_skylight && !context.empty())
    {
      const auto started = std::chrono::steady_clock::now();
      ColumnBottoms bottoms;
      for (const auto c : context)
      {
        auto [it, inserted] = bottoms.try_emplace(glm::ivec3(c.x, 0, c.z), c.y);
        if (!inserted)
          it->second = (std::min)(it->second, c.y);
      }
      const int top = d.InputProfile.MaxChunkY(CHUNK_SIZE);
      size_t read_count = 0;
      for (const auto &bottom : bottoms)
      {
        const size_t height = static_cast<size_t>(top - bottom.second) + 1;
        if (height > ordered.max_size() - read_count)
          throw std::length_error("Relight capture coordinate count");
        read_count += height;
      }
      ordered.reserve(read_count);
      ordered.insert(ordered.end(), context.begin(), context.end());
      for (const auto &bottom : bottoms)
        for (int cy = bottom.second; cy <= top; ++cy)
          if (!context.count({bottom.first.x, cy, bottom.first.z}))
            ordered.emplace_back(bottom.first.x, cy, bottom.first.z);
      std::sort(ordered.begin() + d.ImmediateReads, ordered.end(), CoordLess);
      d.SkyContextCaptureMs =
          std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now() - started)
              .count();
    }
    else
      ordered.assign(context.begin(), context.end());
  }

  const auto sky_begin = ordered.begin() + d.ImmediateReads;
  std::sort(ordered.begin(), sky_begin, CoordLess);
  d.ReadSet.reserve(ordered.size());
  for (auto it = ordered.begin(); it != sky_begin; ++it)
  {
    const auto c = *it;
    d.ReadSet.push_back(world.CaptureRelightInputStamp(c));
    const UChunk *chunk = world.GetChunkManager().GetChunk(c);
    const bool known = chunk || d.ReadSet.back().missingEvidence ==
                                    MissingChunkEvidence::KnownAir;
    if (!known)
      continue;
    d.KnownGeometry.insert(c);
    d.ComputeChunks.insert(c);
    d.Light.emplace(c, LightData{});
    if (chunk)
    {
      if (!chunk->IsAirOnly())
        d.Blocks.emplace(c, chunk->GetData());
      if (d.WriteChunks.count(c))
        ++d.CapturedFullChunks;
      else
        ++d.CapturedGeometryHaloChunks;
    }
  }
  if (sky_begin != ordered.end())
  {
    const auto started = std::chrono::steady_clock::now();
    for (auto it = sky_begin; it != ordered.end(); ++it)
    {
      const auto c = *it;
      d.ReadSet.push_back(world.CaptureRelightInputStamp(c));
      const UChunk *chunk = world.GetChunkManager().GetChunk(c);
      if (chunk || d.ReadSet.back().missingEvidence ==
                       MissingChunkEvidence::KnownAir)
        d.KnownGeometry.insert(c);
      if (chunk && !chunk->IsAirOnly())
      {
        d.SkyContextBlocks.emplace(c, chunk->GetData());
        ++d.CapturedSkyContextChunks;
      }
    }
    d.SkyContextCaptureMs +=
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started)
            .count();
  }
  return snapshot;
}

RelightComputeResult UChunkRelightSnapshot::Compute(
    const UBlockRegistry &registry, GpuLightTransportExecutor gpu)
{
  return UChunkRelightSolver::Compute(Data, registry, std::move(gpu));
}

} // namespace cutum
