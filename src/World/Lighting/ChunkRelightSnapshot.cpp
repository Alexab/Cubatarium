#include "World/Lighting/ChunkRelightSnapshot.h"
#include "World/Lighting/DenseSkyRows.h"
#include "World/Diagnostics/FlightFrameTiming.h"

#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "World/Core/BlockWorld.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <exception>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <unordered_map>

namespace cutum
{
namespace
{
std::atomic<uint64_t> cpuCompleted{0}, gpuCompleted{0}, fallbackCompleted{0};
using Geometry = std::array<BlockId, CHUNK_VOLUME>;
using LightData = std::array<uint8_t, CHUNK_VOLUME>;
using ColumnBottoms = std::unordered_map<glm::ivec3, int, IVec3Hash>;
using TileIndices = std::unordered_map<glm::ivec3, size_t, IVec3Hash>;


// Preserve the persisted byte order within each section. Interleaving
// independent light domains lets the CPU overlap consecutive multiplications.
constexpr uint64_t kSectionHashBasis = 14695981039346656037ull;
inline uint64_t AppendContentByte(uint64_t hash, uint8_t value)
{
  return (hash ^ value) * 1099511628211ull;
}

// CaptureRelightInputStamp identifies the immutable block ID array copied
// from a resident chunk. Reuse and managed assignment create new incarnations.
// Never cache a pointer into the snapshot or a light-readiness decision.
struct GeometryHashEntry
{
  uint64_t incarnation, revision, sum;
};

GeometryHashEntry *GeometryHashSlot(const ChunkInputStamp &stamp)
{
  if (!stamp.incarnation || stamp.contentInput != ChunkContentInput::BlockIds)
    return nullptr;
  // Fixed 12 KiB per thread. Collisions only evict an older result.
  static thread_local std::array<GeometryHashEntry, 512> cache{};
  return &cache[stamp.incarnation % cache.size()];
}

std::array<uint64_t, 4> PaddedLightHashes(const SectionLightVolume &a,
                                          const SectionLightVolume &b)
{
  std::array<uint64_t, 4> sums;
  sums.fill(kSectionHashBasis);
  for (size_t i = 0; i < a.cells.size(); ++i)
  {
    sums[0] = AppendContentByte(sums[0], a.cells[i] & 0x0f);
    sums[1] = AppendContentByte(sums[1], a.cells[i] & 0xf0);
    sums[2] = AppendContentByte(sums[2], b.cells[i] & 0x0f);
    sums[3] = AppendContentByte(sums[3], b.cells[i] & 0xf0);
  }
  return sums;
}

struct Tile
{
  glm::ivec3 coord;
  const Geometry *geometry;
  LightData *light;
  int min_local_y;
  int max_local_y;
  std::array<Tile *, 6> neighbors{};
  bool saturated_sky{false};
  uint8_t sky_seed_planes{0};
};

bool CoordLess(glm::ivec3 a, glm::ivec3 b)
{
  return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z);
}

bool InChunkLocal(glm::ivec3 p)
{
  return p.x >= 0 && p.x < CHUNK_SIZE && p.y >= 0 && p.y < CHUNK_SIZE &&
         p.z >= 0 && p.z < CHUNK_SIZE;
}

// One immutable material view for the whole computation. Registry lookups
// during a flood could otherwise observe different catalogs after a reload.
// Fast table fits on the stack (4 KiB, 1 byte per BlockId < 4096) with zero
// heap allocation; IDs >= 4096 spill lazily to OverflowEntries.
class LightMaterials
{
public:
  struct Info
  {
    bool transparent{false};
    bool liquid{false};
    uint8_t emission{0};
    bool known{false};
  };

  static constexpr size_t kFastTableSize = 4096;

  LightMaterials(std::shared_ptr<const BlockDefinitionCatalog> catalog,
                 const UBlockRegistry &fallback)
      : Catalog(std::move(catalog)), Fallback(fallback)
  {
    FastEntries.fill(0);
    FastEntries[BLOCK_AIR] = Pack(true, false, 0, true);
    if (Catalog)
      for (const auto &entry : Catalog->ById)
      {
        if (entry.first == BLOCK_AIR)
          continue;
        const auto &d = entry.second;
        const uint8_t packed = Pack(
            d.Physics.IsLiquid || d.Render.Style == BlockRenderStyle::Cross ||
                !(d.Physics.Movement.Occupancy >= 1.0f),
            d.Physics.IsLiquid,
            static_cast<uint8_t>(
                std::clamp(d.Lighting.Emission, 0, kMaxLightLevel)),
            true);
        if (entry.first < kFastTableSize)
          FastEntries[entry.first] = packed;
        else
        {
          if (!OverflowEntries)
            OverflowEntries =
                std::make_unique<std::unordered_map<BlockId, uint8_t>>();
          (*OverflowEntries)[entry.first] = packed;
        }
      }
  }
  Info Get(BlockId id)
  {
    if (id < kFastTableSize)
    {
      uint8_t &packed = FastEntries[id];
      if ((packed & kKnownBit) == 0 && !Catalog)
      {
        packed = Pack(
            IsLightTransparent(Fallback, id), Fallback.IsLiquid(id),
            static_cast<uint8_t>(
                std::clamp(Fallback.GetLightEmission(id), 0, kMaxLightLevel)),
            true);
      }
      if ((packed & kKnownBit) == 0)
        UnknownMaterialRead = true;
      return Unpack(packed);
    }
    if (OverflowEntries)
    {
      const auto it = OverflowEntries->find(id);
      if (it != OverflowEntries->end())
      {
        if ((it->second & kKnownBit) == 0)
          UnknownMaterialRead = true;
        return Unpack(it->second);
      }
    }
    if (!Catalog)
    {
      const uint8_t packed = Pack(
          IsLightTransparent(Fallback, id), Fallback.IsLiquid(id),
          static_cast<uint8_t>(
              std::clamp(Fallback.GetLightEmission(id), 0, kMaxLightLevel)),
          true);
      if (!OverflowEntries)
        OverflowEntries =
            std::make_unique<std::unordered_map<BlockId, uint8_t>>();
      (*OverflowEntries)[id] = packed;
      return Unpack(packed);
    }
    UnknownMaterialRead = true;
    return Info{};
  }
  bool Complete() const { return Catalog && !UnknownMaterialRead; }

private:
  static constexpr uint8_t kEmissionMask = 0x0Fu;
  static constexpr uint8_t kTransparentBit = 0x10u;
  static constexpr uint8_t kLiquidBit = 0x20u;
  static constexpr uint8_t kKnownBit = 0x40u;

  static constexpr uint8_t Pack(bool transparent, bool liquid, uint8_t emission,
                                bool known) noexcept
  {
    return static_cast<uint8_t>((emission & kEmissionMask) |
                                (transparent ? kTransparentBit : 0u) |
                                (liquid ? kLiquidBit : 0u) |
                                (known ? kKnownBit : 0u));
  }

  static constexpr Info Unpack(uint8_t packed) noexcept
  {
    return Info{(packed & kTransparentBit) != 0, (packed & kLiquidBit) != 0,
                static_cast<uint8_t>(packed & kEmissionMask),
                (packed & kKnownBit) != 0};
  }

  std::shared_ptr<const BlockDefinitionCatalog> Catalog;
  const UBlockRegistry &Fallback;
  std::array<uint8_t, kFastTableSize> FastEntries;
  std::unique_ptr<std::unordered_map<BlockId, uint8_t>> OverflowEntries;
  bool UnknownMaterialRead{false};
};

#if defined(_M_X64) || defined(__x86_64__)
// Only identical block IDs may share a material lookup. Even a uniform
// row must call Get once, so an unknown material invalidates the solve.
bool UniformMaterialRow(const BlockId *blocks)
{
  static_assert(CHUNK_SIZE == 16 && sizeof(BlockId) == 2);
  const auto left = _mm_loadu_si128(reinterpret_cast<const __m128i *>(blocks));
  const auto right = _mm_loadu_si128(reinterpret_cast<const __m128i *>(blocks + 8));
  const auto first = _mm_set1_epi16(static_cast<short>(blocks[0]));
  const auto same = _mm_and_si128(_mm_cmpeq_epi16(left, first), _mm_cmpeq_epi16(right, first));
  return _mm_movemask_epi8(same) == 0xffff;
}

bool SeedUniformSkyRow(const BlockId *blocks, LightMaterials &materials,
                       uint8_t *incoming, uint8_t *output, bool block_light,
                       bool &has_block_frontier)
{
  static_assert(kMaxLightLevel == 15);
  if (!UniformMaterialRow(blocks))
    return false;

  const auto &info = materials.Get(blocks[0]);
  auto sky = info.transparent
                 ? _mm_loadu_si128(reinterpret_cast<const __m128i *>(incoming))
                 : _mm_setzero_si128();
  if (output)
  {
    const int emission = block_light ? info.emission : 0;
    const auto packed = _mm_or_si128(sky, _mm_set1_epi8(static_cast<char>(PackLight(0, emission))));
    _mm_storeu_si128(reinterpret_cast<__m128i *>(output), packed);
    has_block_frontier |= emission > 1;
  }
  // Liquid attenuates the next cell below, after recording its own light.
  if (info.liquid)
    sky = _mm_subs_epu8(sky, _mm_set1_epi8(1));
  _mm_storeu_si128(reinterpret_cast<__m128i *>(incoming), sky);
  return true;
}
#endif


} // namespace

RelightTransportTotals ReadRelightTransportTotals() noexcept
{
  return {cpuCompleted.load(std::memory_order_relaxed),
          gpuCompleted.load(std::memory_order_relaxed),
          fallbackCompleted.load(std::memory_order_relaxed)};
}

UChunkRelightSnapshot::ComputeStorageLayout
UChunkRelightSnapshot::GetComputeStorageLayout() noexcept
{
  StlSourceStorage storage;
  // LightMaterials fast table lives inline on the stack (0 heap bytes for all
  // shipping block IDs < 4096).
  ComputeStorageLayout out{0, sizeof(Tile), 0, 0};
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  using ColumnNode = std::_List_node<ColumnBottoms::value_type, void *>;
  using IndexNode = std::_List_node<TileIndices::value_type, void *>;
  out.column_node = NameStorageBufferRequest(1, sizeof(ColumnNode), storage.bytes);
  out.index_node = NameStorageBufferRequest(1, sizeof(IndexNode), storage.bytes);
#endif
  return out;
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
  const auto main = Blocks.find(c);
  if (main != Blocks.end())
    return &main->second;
  const auto upper = SkyContextBlocks.find(c);
  return upper == SkyContextBlocks.end() ? nullptr : &upper->second;
}
bool UChunkRelightSnapshot::HasChunk(glm::ivec3 c) const
{
  return WriteChunks.count(c) != 0;
}
bool UChunkRelightSnapshot::HasComputeChunk(glm::ivec3 c) const
{
  return ComputeChunks.count(c) != 0;
}
bool UChunkRelightSnapshot::IsKnownGeometry(glm::ivec3 c) const
{
  return KnownGeometry.count(c) != 0;
}
bool UChunkRelightSnapshot::HasLight(glm::ivec3 c) const
{
  return Light.count(c) != 0;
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
  const auto it = Light.find(c);
  return it == Light.end() || !InChunkLocal(p)
             ? 0
             : UnpackSky(it->second[UChunk::LocalIndex(p)]);
}
int UChunkRelightSnapshot::GetBlockLightLocal(glm::ivec3 c, glm::ivec3 p) const
{
  const auto it = Light.find(c);
  return it == Light.end() || !InChunkLocal(p)
             ? 0
             : UnpackBlock(it->second[UChunk::LocalIndex(p)]);
}
void UChunkRelightSnapshot::SetLightLocal(glm::ivec3 c, glm::ivec3 p, int sky,
                                          int block)
{
  const auto it = Light.find(c);
  if (it != Light.end() && InChunkLocal(p))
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
  const auto it = Light.find(c);
  if (it != Light.end())
    it->second.fill(0);
}

UChunkRelightSnapshot UChunkRelightSnapshot::Capture(const UBlockWorld &world,
                                                     const RelightJobSpec &spec)
{
  return CaptureImpl(world, spec, nullptr);
}

UChunkRelightSnapshot
UChunkRelightSnapshot::CaptureSections(const UBlockWorld &world,
                                       const RelightJobSpec &spec,
                                       const std::vector<glm::ivec3> &sections)
{
  return CaptureImpl(world, spec, &sections);
}

NameStorageEnvelope UChunkRelightSnapshot::InspectBackingStorage() const noexcept
{
  StlSourceStorage out;
  out.Hash(Blocks);
  out.Hash(SkyContextBlocks);
  out.Hash(Light);
  out.Hash(WriteChunks);
  out.Hash(ComputeChunks);
  out.Hash(KnownGeometry);
  out.VectorBacking(ReadSet);
  Spec.AddBackingStorage(out);
  return out.bytes;
}

UChunkRelightSnapshot
UChunkRelightSnapshot::CaptureImpl(const UBlockWorld &world,
                                   const RelightJobSpec &spec,
                                   const std::vector<glm::ivec3> *sections)
{
  UChunkRelightSnapshot snapshot;
  snapshot.Spec = spec;
  snapshot.InputProfile = world.GetVerticalProfile();
  snapshot.WorldMaxY = snapshot.InputProfile.MaxY;
  snapshot.InputLightingConfiguration =
      world.GetLightingConfigurationIdentity();
  snapshot.InputContextCaptured = snapshot.InputProfile.IsValid();
  snapshot.AdmittedInputDomain = RelightCaptureInputDomain::Read(
      snapshot.InputProfile, snapshot.Spec, sections);
  if (!snapshot.InputContextCaptured || spec.max_world_y < spec.min_world_y)
    return snapshot;
  const int low_y = std::max(spec.min_world_y, snapshot.InputProfile.MinY);
  const int high_y = std::min(spec.max_world_y, snapshot.InputProfile.MaxY);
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
          if (snapshot.InputProfile.SliceBounds(coord.y, CHUNK_SIZE) &&
              !world.GetChunkManager().HasChunk(coord))
            targets.insert(coord);
        for (const auto coord : spec.light_sample_output_sections)
          if (snapshot.InputProfile.SliceBounds(coord.y, CHUNK_SIZE))
            targets.insert(coord);
      }
      snapshot.CaptureTargets = targets.size();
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
          snapshot.WriteChunks.insert(target);
        for (int dx = -1; dx <= 1; ++dx)
          for (int dy = -1; dy <= 1; ++dy)
            for (int dz = -1; dz <= 1; ++dz)
            {
              const auto c = target + glm::ivec3(dx, dy, dz);
              if (snapshot.InputProfile.SliceBounds(c.y, CHUNK_SIZE))
                context.insert(c);
            }
      }
    }

    snapshot.ImmediateReads = context.size();
    if (spec.include_skylight && !context.empty())
    {
      const auto started = std::chrono::steady_clock::now();
      ColumnBottoms bottoms;
      for (const auto c : context)
      {
        auto [it, inserted] = bottoms.try_emplace(glm::ivec3(c.x, 0, c.z), c.y);
        if (!inserted)
          it->second = std::min(it->second, c.y);
      }
      // Each column contributes one stamp per section from its first halo
      // section through the top. Preserve separate sorted halo and sky ranges.
      const int top = snapshot.InputProfile.MaxChunkY(CHUNK_SIZE);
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
      std::sort(ordered.begin() + snapshot.ImmediateReads, ordered.end(), CoordLess);
      snapshot.SkyContextCaptureMs = std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - started).count();
    }
    else
      ordered.assign(context.begin(), context.end());
  }

  const auto sky_begin = ordered.begin() + snapshot.ImmediateReads;
  std::sort(ordered.begin(), sky_begin, CoordLess);
  snapshot.ReadSet.reserve(ordered.size());
  for (auto it = ordered.begin(); it != sky_begin; ++it)
  {
    const auto c = *it;
    snapshot.ReadSet.push_back(world.CaptureRelightInputStamp(c));
    const UChunk *chunk = world.GetChunkManager().GetChunk(c);
    const bool known = chunk || snapshot.ReadSet.back().missingEvidence ==
                                    MissingChunkEvidence::KnownAir;
    if (!known)
      continue;
    snapshot.KnownGeometry.insert(c);
    snapshot.ComputeChunks.insert(c);
    snapshot.Light.emplace(c, LightData{});
    if (chunk)
    {
      if (!chunk->IsAirOnly())
        snapshot.Blocks.emplace(c, chunk->GetData());
      if (snapshot.WriteChunks.count(c))
        ++snapshot.CapturedFullChunks;
      else
        ++snapshot.CapturedGeometryHaloChunks;
    }
  }
  if (sky_begin != ordered.end())
  {
    const auto started = std::chrono::steady_clock::now();
    for (auto it = sky_begin; it != ordered.end(); ++it)
    {
      const auto c = *it;
      snapshot.ReadSet.push_back(world.CaptureRelightInputStamp(c));
      const UChunk *chunk = world.GetChunkManager().GetChunk(c);
      if (chunk || snapshot.ReadSet.back().missingEvidence ==
                       MissingChunkEvidence::KnownAir)
        snapshot.KnownGeometry.insert(c);
      if (chunk && !chunk->IsAirOnly())
      {
        snapshot.SkyContextBlocks.emplace(c, chunk->GetData());
        ++snapshot.CapturedSkyContextChunks;
      }
    }
    snapshot.SkyContextCaptureMs +=
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started)
            .count();
  }
  return snapshot;
}

RelightComputeResult
UChunkRelightSnapshot::Compute(const UBlockRegistry &registry,
                               GpuLightTransportExecutor gpu)
{
  RelightComputeResult result;
  result.input_profile = InputProfile;
  result.input_lighting_configuration = InputLightingConfiguration;
  result.input_context_captured = InputContextCaptured;
  result.input_catalog = InputCatalogPinned
                             ? InputCatalog
                             : registry.GetDefinitionsCatalogSnapshot();
  result.job_id = Spec.job_id;
  result.finalize_pending_gate = Spec.finalize_pending_gate;
  result.visible_draw_gate_repair = Spec.visible_draw_gate_repair;
  result.include_skylight = Spec.include_skylight;
  result.include_block_light = Spec.include_block_light;
  result.work_token = CapturedWorkToken;
  result.dependency_stamp = CapturedDepStamp;
  for (const auto &stamp : ReadSet)
    if (stamp.incarnation == 0 &&
        stamp.missingEvidence != MissingChunkEvidence::KnownAir)
      ++result.unknown_input_chunks;
  for (auto &entry : Light)
    entry.second.fill(0);
  {
    LightMaterials materials(result.input_catalog, registry);
    bool has_block_frontier = false;
    if (Spec.include_skylight)
    {
      // Carry all 256 incoming columns through each upper section once. Empty
      // read-only sections cost one lookup, not 4096 per-cell world lookups.
      ColumnBottoms bottoms;
      for (const auto c : ComputeChunks)
      {
        auto [it, inserted] = bottoms.try_emplace(glm::ivec3(c.x, 0, c.z), c.y);
        if (!inserted)
          it->second = std::min(it->second, c.y);
      }
      for (const auto &bottom : bottoms)
      {
        std::array<uint8_t, CHUNK_SIZE * CHUNK_SIZE> incoming;
        incoming.fill(kMaxLightLevel);
        bool sky_blocked = false;
        for (int cy = InputProfile.MaxChunkY(CHUNK_SIZE); cy >= bottom.second;
             --cy)
        {
          const glm::ivec3 c(bottom.first.x, cy, bottom.first.z);
          if (!IsKnownGeometry(c))
          {
            if (!Spec.include_block_light)
              break;
            // Keep visiting emitters below the gap without admitting sky.
            sky_blocked = true;
            incoming.fill(0);
            continue;
          }
          const auto light = Light.find(c);
          if (sky_blocked && light == Light.end())
            continue;
          const auto *data = GeometryData(c);
          if (!data && light == Light.end())
            continue;
          const auto bounds = InputProfile.SliceBounds(cy, CHUNK_SIZE);
          if (!bounds)
            continue;
          const int base_y = cy * CHUNK_SIZE;
          auto *output = light == Light.end() ? nullptr : light->second.data();
          // Known air has no emitters or attenuation. Copy the incoming
          // levels unchanged, in X-major rows, only within the profile.
          if (!data)
          {
            for (int z = 0; z < CHUNK_SIZE; ++z)
              for (int y = bounds->first - base_y; y <= bounds->second - base_y; ++y)
                std::copy_n(incoming.data() + z * CHUNK_SIZE, CHUNK_SIZE,
                            output + CHUNK_SIZE * (y + CHUNK_SIZE * z));
            continue;
          }
          for (int y = bounds->second - base_y; y >= bounds->first - base_y; --y)
            for (int z = 0; z < CHUNK_SIZE; ++z)
            {
              const int row = CHUNK_SIZE * (y + CHUNK_SIZE * z);
#if defined(_M_X64) || defined(__x86_64__)
              if (ScopedPhysicsLight::Active() &&
                  SeedUniformSkyRow(data->data() + row, materials,
                                    incoming.data() + z * CHUNK_SIZE,
                                    output ? output + row : nullptr,
                                    Spec.include_block_light, has_block_frontier))
                continue;
#endif
              for (int x = 0; x < CHUNK_SIZE; ++x)
              {
                auto &level = incoming[x + CHUNK_SIZE * z];
                const auto &info = materials.Get((*data)[row + x]);
                if (!info.transparent)
                  level = 0;
                if (output)
                {
                  const int emission = Spec.include_block_light ? info.emission : 0;
                  output[row + x] = PackLight(level, emission);
                  has_block_frontier |= emission > 1;
                }
                if (info.liquid && level)
                  --level;
              }
            }
        }
      }
    }
    else if (Spec.include_block_light)
      for (const auto c : ComputeChunks)
      {
        const auto *data = GeometryData(c);
        if (!data)
          continue;
        const auto light = Light.find(c);
        for (int y = 0; y < CHUNK_SIZE; ++y)
        {
          if (!InputProfile.ContainsY(c.y * CHUNK_SIZE + y))
            continue;
          for (int z = 0; z < CHUNK_SIZE; ++z)
          {
            const int row = CHUNK_SIZE * (y + CHUNK_SIZE * z);
            for (int x = 0; x < CHUNK_SIZE; ++x)
            {
              const auto &info = materials.Get((*data)[row + x]);
              if (info.emission && light != Light.end())
              {
                light->second[row + x] = PackLight(0, info.emission);
                has_block_frontier |= info.emission > 1;
              }
            }
          }
        }
      }
    bool dense_complete = false;
    if (gpu && !Light.empty())
    {
      result.transport = RelightComputeResult::Transport::CpuFallback;
      auto low = Light.begin()->first, high = low;
      for (const auto &entry : Light)
      {
        low = glm::min(low, entry.first);
        high = glm::max(high, entry.first);
      }
      const uint64_t width = (int64_t(high.x) - low.x + 1) * CHUNK_SIZE;
      const uint64_t full_height = (int64_t(high.y) - low.y + 1) * CHUNK_SIZE;
      const uint64_t depth = (int64_t(high.z) - low.z + 1) * CHUNK_SIZE;
      constexpr uint64_t max_cells = 1u << 20;
      const uint64_t max_height = max_cells / width / depth;
      const bool gpu_admitted = full_height <= max_height;
      if (!gpu_admitted)
      {
        result.transport_fallback_reason = "snapshot_dense_domain_over_budget";
        if (flight_timing::Active && ScopedPhysicsLight::Active())
          ++flight_timing::Active->physics_light_over_budget;
      }
      // Physics can solve sky-only rows on the CPU. A tall edit halo may
      // exceed the scratch limit even when its active light band fits.
      // Keep the original full-volume requirement for any GPU dispatch.
      if (gpu_admitted || (ScopedPhysicsLight::Active() && !has_block_frontier &&
                           max_height >= CHUNK_SIZE))
      {
        // Direct skylight already followed the full column. From these
        // seeds each transport step costs at least one level in both
        // channels, so no light can cross an entire unseeded section.
        static_assert(CHUNK_SIZE >= kMaxLightLevel);
        int first_seed = high.y, last_seed = low.y;
        for (const auto &[coord, cells] : Light)
        {
          if (coord.y >= first_seed && coord.y <= last_seed)
            continue;
          if (std::any_of(cells.begin(), cells.end(), [](uint8_t cell) { return cell != 0; }))
          {
            first_seed = std::min(first_seed, coord.y);
            last_seed = std::max(last_seed, coord.y);
          }
        }
        if (first_seed <= last_seed)
        {
          low.y = std::max(low.y, first_seed - 1);
          high.y = std::min(high.y, last_seed + 1);
        }
      }
      const uint64_t height = (int64_t(high.y) - low.y + 1) * CHUNK_SIZE;
      if (height <= max_height)
      {
        const auto in_range = [&](glm::ivec3 coord)
        { return coord.y >= low.y && coord.y <= high.y; };
        LightTransportInput input;
        input.width = static_cast<uint32_t>(width);
        input.height = static_cast<uint32_t>(height);
        input.depth = static_cast<uint32_t>(depth);
        input.seeds.resize(static_cast<size_t>(width * height * depth));
        // Holes in the sparse compute topology and out-of-profile cells must not
        // become transparent shortcuts in the bounding box.
        input.transmission.resize(input.seeds.size(), 0);
        const auto dense_index = [&](glm::ivec3 coord, int x, int y, int z)
        {
          const auto offset = (coord - low) * CHUNK_SIZE;
          return size_t(offset.x + x) + size_t(width) *
              (size_t(offset.y + y) + size_t(height) * size_t(offset.z + z));
        };
        for (const auto &entry : Light)
        {
          if (!in_range(entry.first))
            continue;
          const auto *geometry = GeometryData(entry.first);
          for (int z = 0; z < CHUNK_SIZE; ++z)
            for (int y = 0; y < CHUNK_SIZE; ++y)
            {
              if (!InputProfile.ContainsY(entry.first.y * CHUNK_SIZE + y))
                continue;
              const int row = CHUNK_SIZE * (y + CHUNK_SIZE * z);
              const auto index = dense_index(entry.first, 0, y, z);
              std::copy_n(entry.second.data() + row, CHUNK_SIZE, input.seeds.data() + index);
              auto *transmission = input.transmission.data() + index;
              if (!geometry)
              {
                // A captured air section is distinct from an absent tile.
                std::fill_n(transmission, CHUNK_SIZE, uint8_t{1});
                continue;
              }
              const auto *blocks = geometry->data() + row;
              const auto attenuation = [&](BlockId id) -> uint8_t
              {
                const auto &info = materials.Get(id);
                return !info.transparent ? 0 : info.liquid ? 2 : 1;
              };
#if defined(_M_X64) || defined(__x86_64__)
              if (UniformMaterialRow(blocks))
              {
                std::fill_n(transmission, CHUNK_SIZE, attenuation(blocks[0]));
                continue;
              }
#endif
              for (int x = 0; x < CHUNK_SIZE; ++x)
                transmission[x] = attenuation(blocks[x]);
            }
        }
        std::vector<uint8_t> transported;
        bool transported_ok = false;
        bool sky_rows = false;
        try
        {
          sky_rows = ScopedPhysicsLight::Active() && TryDenseSkyRows(input, transported);
          transported_ok = sky_rows ||
              (gpu_admitted && gpu(input, transported, result.transport_work,
                                   result.transport_fallback_reason));
        }
        catch (const std::exception &)
        {
          result.transport_fallback_reason = "gpu_transport_exception";
        }
        if (transported_ok &&
            transported.size() == input.seeds.size() &&
            (sky_rows || (result.transport_work.dispatches && result.transport_work.readbacks)))
        {
          // Publish only a complete dense solve. A failed transfer never
          // overwrites the original seeds needed by the sparse fallback.
          for (auto &entry : Light)
          {
            if (!in_range(entry.first))
              continue; // all seed and output bytes here are zero
            for (int z = 0; z < CHUNK_SIZE; ++z)
              for (int y = 0; y < CHUNK_SIZE; ++y)
                std::copy_n(transported.data() + dense_index(entry.first, 0, y, z),
                            CHUNK_SIZE, entry.second.data() + CHUNK_SIZE * (y + CHUNK_SIZE * z));
          }
          dense_complete = true;
          result.transport = sky_rows ? RelightComputeResult::Transport::Cpu
                                      : RelightComputeResult::Transport::Gpu;
          if (sky_rows && flight_timing::Active)
          {
            ++flight_timing::Active->sky_rows;
            if (!gpu_admitted)
              ++flight_timing::Active->sky_rows_trimmed;
          }
          result.transport_fallback_reason.clear();
        }
        else if (result.transport_fallback_reason.empty())
          result.transport_fallback_reason = "invalid_or_incomplete_gpu_readback";
      }
    }
    if (!dense_complete)
    {
      // Resolve topology once per computation. The flood touches millions of
      // neighbors in a tall band; world-coordinate hashes in that inner loop can
      // otherwise dominate the bounded solver. No map is mutated below.
      std::vector<Tile> tiles;
      tiles.reserve(Light.size());
      {
        TileIndices tile_indices;
        for (auto &entry : Light)
        {
          const auto bounds = InputProfile.SliceBounds(entry.first.y, CHUNK_SIZE);
          if (!bounds)
            continue;
          tile_indices.emplace(entry.first, tiles.size());
          tiles.push_back({entry.first,
                           GeometryData(entry.first),
                           &entry.second,
                           bounds->first - entry.first.y * CHUNK_SIZE,
                           bounds->second - entry.first.y * CHUNK_SIZE,
                           {}});
        }
        for (auto &tile : tiles)
          for (size_t face = 0; face < 6; ++face)
          {
            const auto it = tile_indices.find(tile.coord + NEIGHBOR_OFFSETS[face]);
            if (it != tile_indices.end())
              tile.neighbors[face] = &tiles[it->second];
          }
      }
      if (Spec.include_skylight)
      {
        for (auto &tile : tiles)
          tile.saturated_sky =
              std::all_of(tile.light->begin(), tile.light->end(), [](uint8_t packed)
                          { return UnpackSky(packed) == kMaxLightLevel; });
        for (auto &tile : tiles)
          if (tile.saturated_sky)
            for (size_t face = 0; face < 6; ++face)
              if (tile.neighbors[face] && !tile.neighbors[face]->saturated_sky)
              {
                const auto d = NEIGHBOR_OFFSETS[face];
                const int axis = d.x != 0 ? 0 : d.y != 0 ? 1 : 2;
                tile.sky_seed_planes |=
                    static_cast<uint8_t>(1u << (axis * 2 + (d[axis] > 0 ? 1 : 0)));
              }
      }
      // UChunk::LocalIndex is linear in x, y and z. Derive signed strides
      // once in the same face order used to build the neighbor links.
      struct Step { int axis, edge, stride; };
      std::array<Step, 6> steps;
      for (size_t face = 0; face < steps.size(); ++face)
      {
        const auto d = NEIGHBOR_OFFSETS[face];
        const int axis = d.x ? 0 : d.y ? 1 : 2;
        const int scale = axis == 0 ? 1 : axis == 1 ? CHUNK_SIZE : CHUNK_SIZE * CHUNK_SIZE;
        steps[face] = {axis, d[axis] > 0 ? CHUNK_SIZE - 1 : 0, scale * d[axis]};
      }
      const auto flood = [&](bool sky)
      {
        auto &work = sky ? result.sky_flood_work : result.block_flood_work;
        // Each tile already owns CHUNK_VOLUME addressable light bytes, so a
        // packed tile/local cell index fits in size_t.
        std::array<std::vector<size_t>, kMaxLightLevel + 1> buckets;
        size_t pending_nodes = 0;
        size_t retained_requests = 0;
        const auto request = [](size_t capacity) {
          const size_t bytes = capacity * sizeof(size_t);
          return bytes + NameStorageAlignmentSlack(bytes);
        };
        const auto enqueue = [&](const Tile *tile, int local, int level)
        {
          auto &bucket = buckets[level];
          const size_t before = bucket.capacity();
          bucket.push_back(static_cast<size_t>(tile - tiles.data()) * CHUNK_VOLUME + local);
          work.peak_pending_nodes = std::max<uint64_t>(work.peak_pending_nodes, ++pending_nodes);
          const size_t after = bucket.capacity();
          if (after != before)
          {
            // During growth, the new allocation overlaps the old capacity.
            const size_t next_request = request(after);
            work.peak_queue_requested_bytes = std::max<uint64_t>(
                work.peak_queue_requested_bytes, retained_requests + next_request);
            retained_requests += next_request - request(before);
          }
        };
        for (auto &tile : tiles)
        {
          work.saturated_tiles += sky && tile.saturated_sky;
          if (sky && tile.saturated_sky && tile.sky_seed_planes == 0)
          {
            work.candidate_seeds += CHUNK_VOLUME;
            continue;
          }
          for (int i = 0; i < CHUNK_VOLUME; ++i)
          {
            const auto packed = (*tile.light)[i];
            const int level = sky ? UnpackSky(packed) : UnpackBlock(packed);
            if (level > 1)
            {
              ++work.candidate_seeds;
              // A maximum-light interior cannot improve another cell in this
              // already saturated tile. Only faces adjoining a darker tile can
              // initiate useful transport. Mixed tiles are checked below.
              if (sky && tile.saturated_sky)
              {
                const auto planes = tile.sky_seed_planes;
                if (planes == 0)
                  continue;
                const int x = i % CHUNK_SIZE;
                const int y = (i / CHUNK_SIZE) % CHUNK_SIZE;
                const int z = i / (CHUNK_SIZE * CHUNK_SIZE);
                if (!((x == 0 && (planes & 1u)) ||
                      (x == CHUNK_SIZE - 1 && (planes & 2u)) ||
                      (y == 0 && (planes & 4u)) ||
                      (y == CHUNK_SIZE - 1 && (planes & 8u)) ||
                      (z == 0 && (planes & 16u)) ||
                      (z == CHUNK_SIZE - 1 && (planes & 32u))))
                  continue;
              }
              else if (sky)
              {
                // Transport loses at least one level. A seed surrounded by
                // levels >= level-1 can never improve them as the flood only
                // raises light. A later increase still enqueues this cell.
                // Keep faces for the cross-tile and partial-profile path.
                constexpr int side = CHUNK_SIZE;
                constexpr int plane = side * side;
                const int x = i % side, y = (i / side) % side, z = i / plane;
                const auto &cells = *tile.light;
                const int limit = level - 1;
                if (x > 0 && x < side - 1 && y > 0 && y < side - 1 &&
                    z > 0 && z < side - 1 &&
                    UnpackSky(cells[i - 1]) >= limit && UnpackSky(cells[i + 1]) >= limit &&
                    UnpackSky(cells[i - side]) >= limit && UnpackSky(cells[i + side]) >= limit &&
                    UnpackSky(cells[i - plane]) >= limit && UnpackSky(cells[i + plane]) >= limit)
                  continue;
              }
              ++work.queued_seeds;
              enqueue(&tile, i, level);
            }
          }
        }
        for (int level = kMaxLightLevel; level > 1; --level)
        {
          // Propagation only appends to lower levels. Release this level once
          // consumed while preserving insertion order, including stale seeds.
          std::vector<size_t> bucket;
          bucket.swap(buckets[level]);
          for (const auto cell : bucket)
          {
            --pending_nodes;
            ++work.popped_nodes;
            Tile *const source_tile = &tiles[cell / CHUNK_VOLUME];
            const int source_index = static_cast<int>(cell % CHUNK_VOLUME);
            const auto packed = (*source_tile->light)[source_index];
            if ((sky ? UnpackSky(packed) : UnpackBlock(packed)) != level)
              continue;
            const int x = source_index % CHUNK_SIZE;
            const int y = (source_index / CHUNK_SIZE) % CHUNK_SIZE;
            const int z = source_index / (CHUNK_SIZE * CHUNK_SIZE);
            for (size_t face = 0; face < 6; ++face)
            {
              ++work.neighbor_visits;
              const auto &step = steps[face];
              Tile *tile = source_tile;
              int index = source_index + step.stride;
              const int axis = step.axis == 0 ? x : step.axis == 1 ? y : z;
              if (axis == step.edge)
              {
                tile = tile->neighbors[face];
                if (!tile)
                  continue;
                index -= CHUNK_SIZE * step.stride;
              }
              const int next_y = (index / CHUNK_SIZE) % CHUNK_SIZE;
              if (next_y < tile->min_local_y || next_y > tile->max_local_y)
                continue;
              auto &target = (*tile->light)[index];
              const int current = sky ? UnpackSky(target) : UnpackBlock(target);
              if (current >= level - 1)
                continue;
              const auto &info = materials.Get(
                  tile->geometry ? (*tile->geometry)[index] : BLOCK_AIR);
              if (!info.transparent)
                continue;
              const int next = level - (sky && info.liquid ? 2 : 1);
              if (next <= current)
                continue;
              target = sky ? PackLight(next, UnpackBlock(target))
                           : PackLight(UnpackSky(target), next);
              ++work.propagated_cells;
              if (next > 1)
                enqueue(tile, index, next);
            }
          }
          retained_requests -= request(bucket.capacity());
        }
      };
      if (Spec.include_skylight)
        flood(true);
      // Level one stays in its own cell and cannot seed a neighbor.
      if (has_block_frontier)
        flood(false);
    }
    result.inputs_complete = InputContextCaptured && !ReadSet.empty() &&
                             result.unknown_input_chunks == 0 &&
                             materials.Complete();
  }
  // The snapshot is the sole input owner while solver scratch is live.
  // Make the independent result inputs once the CPU/GPU staging has retired.
  result.read_set = ReadSet;
  result.retry_spec = Spec;
  {
    std::vector<glm::ivec3> targets(WriteChunks.begin(), WriteChunks.end());
    std::sort(targets.begin(), targets.end(), CoordLess);
    result.chunks.reserve(targets.size());
    for (const auto c : targets)
    {
      const auto it = Light.find(c);
      if (it == Light.end())
        continue;
      auto padded = std::make_shared<SectionLightVolume>();
      // The padded volume intersects at most three sections per axis. Resolve
      // each once, then copy contiguous X runs in both X-major layouts.
      constexpr int radius = SectionLightVolume::Radius;
      static_assert(radius > 0 && radius <= CHUNK_SIZE);
      constexpr int edges[] = {-radius, 0, CHUNK_SIZE, CHUNK_SIZE + radius};
      for (int dz = -1; dz <= 1; ++dz)
        for (int dy = -1; dy <= 1; ++dy)
          for (int dx = -1; dx <= 1; ++dx)
          {
            const auto source = Light.find(c + glm::ivec3(dx, dy, dz));
            const int x = edges[dx + 1];
            const int count = edges[dx + 2] - x;
            for (int z = edges[dz + 1]; z < edges[dz + 2]; ++z)
              for (int y = edges[dy + 1]; y < edges[dy + 2]; ++y)
              {
                auto *dest = padded->cells.data() + SectionLightVolume::Index(x, y, z);
                const int world_y = c.y * CHUNK_SIZE + y;
                if (world_y > InputProfile.MaxY && Spec.include_skylight)
                  std::fill_n(dest, count, PackLight(kMaxLightLevel, 0));
                else if (InputProfile.ContainsY(world_y) && source != Light.end())
                {
                  const int start = UChunk::LocalIndex(
                      {x - dx * CHUNK_SIZE, y - dy * CHUNK_SIZE, z - dz * CHUNK_SIZE});
                  std::copy_n(source->second.data() + start, count, dest);
                }
                // Value initialization supplies zero for absent and clipped rows.
              }
          }
      result.chunks.push_back({c, it->second, std::move(padded)});
    }
  }
  if (result.inputs_complete && !result.chunks.empty() &&
      (result.include_skylight || result.include_block_light) &&
      ReadSet.size() <= RelightContentCertificate::MaxInputs &&
      result.chunks.size() <= RelightContentCertificate::MaxOutputs &&
      std::all_of(ReadSet.begin(), ReadSet.end(),
                  [&](const ChunkInputStamp &stamp)
                  {
                    return stamp.readsContent && !stamp.readsLight &&
                           IsKnownGeometry(stamp.coord);
                  }))
  {
    auto certificate = std::shared_ptr<RelightContentCertificate>(
        new RelightContentCertificate);
    certificate->Stamps = ReadSet;
    certificate->Profile = result.input_profile;
    certificate->Configuration = result.input_lighting_configuration;
    certificate->Catalog = result.input_catalog;
    certificate->Sky = result.include_skylight;
    certificate->Block = result.include_block_light;
    auto *const profile = flight_timing::Active;
    using ProfileClock = std::chrono::steady_clock;
    const auto input_begin = profile ? ProfileClock::now() : ProfileClock::time_point{};
    certificate->Contents.reserve(ReadSet.size());
    std::array<const Geometry *, 4> sections;
    std::array<size_t, 4> indices;
    const auto publish_sum = [&](size_t index, uint64_t sum)
    {
      certificate->Contents[index].content = sum;
      const auto &stamp = ReadSet[index];
      if (auto *slot = GeometryHashSlot(stamp))
        *slot = {stamp.incarnation, stamp.content, sum};
    };
    size_t pending = 0;
    for (const auto &stamp : ReadSet)
    {
      const auto *blocks = GeometryData(stamp.coord);
      const size_t index = certificate->Contents.size();
      certificate->Contents.push_back({stamp.coord, SectionGeometryContentHash(nullptr)});
      if (!blocks)
        continue;
      if (profile)
        ++profile->certificate_sections;
      if (const auto *slot = GeometryHashSlot(stamp);
          slot && slot->incarnation == stamp.incarnation && slot->revision == stamp.content)
      {
        certificate->Contents[index].content = slot->sum;
        if (profile)
          ++profile->certificate_hash_hits;
        continue;
      }
      sections[pending] = blocks;
      indices[pending++] = index;
      if (pending == sections.size())
      {
        const auto sums = HashSectionGeometryLanes(sections);
        for (size_t j = 0; j < pending; ++j)
          publish_sum(indices[j], sums[j]);
        pending = 0;
      }
    }
    for (size_t j = 0; j < pending; ++j)
      publish_sum(indices[j], SectionGeometryContentHash(sections[j]));

    const auto output_begin = profile ? ProfileClock::now() : ProfileClock::time_point{};
    size_t i = 0;
    for (; i + 1 < result.chunks.size(); i += 2)
    {
      const auto &a = result.chunks[i];
      const auto &b = result.chunks[i + 1];
      const auto sums = PaddedLightHashes(*a.padded_light, *b.padded_light);
      certificate->Outputs.emplace(a.coord, std::array<uint64_t, 2>{sums[0], sums[1]});
      certificate->Outputs.emplace(b.coord, std::array<uint64_t, 2>{sums[2], sums[3]});
    }
    if (i < result.chunks.size())
    {
      const auto &data = result.chunks[i];
      certificate->Outputs.emplace(
          data.coord, std::array<uint64_t, 2>{
                          SectionLightDomainHash(*data.padded_light, 0),
                          SectionLightDomainHash(*data.padded_light, 1)});
    }
    if (profile)
    {
      profile->certificate_inputs_ms += flight_timing::Milliseconds(output_begin - input_begin);
      profile->certificate_outputs_ms += flight_timing::Milliseconds(ProfileClock::now() - output_begin);
    }
    result.content_certificate = std::move(certificate);
  }
  if (!Light.empty())
  {
    using Transport = RelightComputeResult::Transport;
    auto &counter = result.transport == Transport::Gpu ? gpuCompleted
                  : result.transport == Transport::CpuFallback ? fallbackCompleted
                  : cpuCompleted;
    counter.fetch_add(1, std::memory_order_relaxed);
  }
  return result;
}
} // namespace cutum
