#include "World/Lighting/ChunkRelightSolver.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "World/Diagnostics/FlightFrameTiming.h"
#include "World/Lighting/DenseSkyRows.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <exception>
#include <limits>
#include <memory>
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

constexpr uint64_t kSectionHashBasis = 14695981039346656037ull;
inline uint64_t AppendContentByte(uint64_t hash, uint8_t value)
{
  return (hash ^ value) * 1099511628211ull;
}

struct GeometryHashEntry
{
  uint64_t incarnation, revision, sum;
};

GeometryHashEntry *GeometryHashSlot(const ChunkInputStamp &stamp)
{
  if (!stamp.incarnation || stamp.contentInput != ChunkContentInput::BlockIds)
    return nullptr;
  static thread_local std::array<GeometryHashEntry, 2048> cache{};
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

class ULightMaterials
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

  ULightMaterials(std::shared_ptr<const BlockDefinitionCatalog> catalog,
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
bool UniformMaterialRow(const BlockId *blocks)
{
  static_assert(CHUNK_SIZE == 16 && sizeof(BlockId) == 2);
  const auto left = _mm_loadu_si128(reinterpret_cast<const __m128i *>(blocks));
  const auto right =
      _mm_loadu_si128(reinterpret_cast<const __m128i *>(blocks + 8));
  const auto first = _mm_set1_epi16(static_cast<short>(blocks[0]));
  const auto same =
      _mm_and_si128(_mm_cmpeq_epi16(left, first), _mm_cmpeq_epi16(right, first));
  return _mm_movemask_epi8(same) == 0xffff;
}

bool SeedUniformSkyRow(const BlockId *blocks, ULightMaterials &materials,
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
    const auto packed = _mm_or_si128(
        sky, _mm_set1_epi8(static_cast<char>(PackLight(0, emission))));
    _mm_storeu_si128(reinterpret_cast<__m128i *>(output), packed);
    has_block_frontier |= emission > 1;
  }
  if (info.liquid)
    sky = _mm_subs_epu8(sky, _mm_set1_epi8(1));
  _mm_storeu_si128(reinterpret_cast<__m128i *>(incoming), sky);
  return true;
}
#endif

void SeedDirectLight(ChunkRelightSnapshotData &data, ULightMaterials &materials,
                     bool &has_block_frontier)
{
  if (data.Spec.include_skylight)
  {
    ColumnBottoms bottoms;
    for (const auto c : data.ComputeChunks)
    {
      auto [it, inserted] = bottoms.try_emplace(glm::ivec3(c.x, 0, c.z), c.y);
      if (!inserted)
        it->second = (std::min)(it->second, c.y);
    }
    for (const auto &bottom : bottoms)
    {
      std::array<uint8_t, CHUNK_SIZE * CHUNK_SIZE> incoming;
      incoming.fill(kMaxLightLevel);
      bool sky_blocked = false;
      for (int cy = data.InputProfile.MaxChunkY(CHUNK_SIZE);
           cy >= bottom.second; --cy)
      {
        const glm::ivec3 c(bottom.first.x, cy, bottom.first.z);
        if (!data.IsKnownGeometry(c))
        {
          if (!data.Spec.include_block_light)
            break;
          sky_blocked = true;
          incoming.fill(0);
          continue;
        }
        const auto light = data.Light.find(c);
        if (sky_blocked && light == data.Light.end())
          continue;
        const auto *geom = data.GeometryData(c);
        if (!geom && light == data.Light.end())
          continue;
        const auto bounds = data.InputProfile.SliceBounds(cy, CHUNK_SIZE);
        if (!bounds)
          continue;
        const int base_y = cy * CHUNK_SIZE;
        auto *output = light == data.Light.end() ? nullptr : light->second.data();
        if (!geom)
        {
          for (int z = 0; z < CHUNK_SIZE; ++z)
            for (int y = bounds->first - base_y; y <= bounds->second - base_y;
                 ++y)
              std::copy_n(incoming.data() + z * CHUNK_SIZE, CHUNK_SIZE,
                          output + CHUNK_SIZE * (y + CHUNK_SIZE * z));
          continue;
        }
        for (int y = bounds->second - base_y; y >= bounds->first - base_y; --y)
          for (int z = 0; z < CHUNK_SIZE; ++z)
          {
            const int row = CHUNK_SIZE * (y + CHUNK_SIZE * z);
#if defined(_M_X64) || defined(__x86_64__)
            if (SeedUniformSkyRow(geom->data() + row, materials,
                                  incoming.data() + z * CHUNK_SIZE,
                                  output ? output + row : nullptr,
                                  data.Spec.include_block_light,
                                  has_block_frontier))
              continue;
#endif
            for (int x = 0; x < CHUNK_SIZE; ++x)
            {
              auto &level = incoming[x + CHUNK_SIZE * z];
              const auto &info = materials.Get((*geom)[row + x]);
              if (!info.transparent)
                level = 0;
              if (output)
              {
                const int emission =
                    data.Spec.include_block_light ? info.emission : 0;
                output[row + x] = PackLight(level, emission);
                has_block_frontier |= emission > 1;
              }
              if (info.liquid && level)
                --level;
            }
          }
      }
    }
    return;
  }

  if (!data.Spec.include_block_light)
    return;
  for (const auto c : data.ComputeChunks)
  {
    const auto *geom = data.GeometryData(c);
    if (!geom)
      continue;
    const auto light = data.Light.find(c);
    for (int y = 0; y < CHUNK_SIZE; ++y)
    {
      if (!data.InputProfile.ContainsY(c.y * CHUNK_SIZE + y))
        continue;
      for (int z = 0; z < CHUNK_SIZE; ++z)
      {
        const int row = CHUNK_SIZE * (y + CHUNK_SIZE * z);
        for (int x = 0; x < CHUNK_SIZE; ++x)
        {
          const auto &info = materials.Get((*geom)[row + x]);
          if (info.emission && light != data.Light.end())
          {
            light->second[row + x] = PackLight(0, info.emission);
            has_block_frontier |= info.emission > 1;
          }
        }
      }
    }
  }
}

bool TryDenseLightTransport(ChunkRelightSnapshotData &data,
                            ULightMaterials &materials, bool has_block_frontier,
                            GpuLightTransportExecutor gpu,
                            RelightComputeResult &result)
{
  const bool fast_sky_rows =
      ScopedPhysicsLight::Active() || ScopedEditFastLight::Active();
  if ((!gpu && !(fast_sky_rows && !has_block_frontier)) || data.Light.empty())
    return false;
  if (gpu)
    result.transport = RelightComputeResult::Transport::CpuFallback;
  auto low = data.Light.begin()->first;
  auto high = low;
  for (const auto &entry : data.Light)
  {
    low = glm::min(low, entry.first);
    high = glm::max(high, entry.first);
  }
  const uint64_t width = (int64_t(high.x) - low.x + 1) * CHUNK_SIZE;
  const uint64_t full_height = (int64_t(high.y) - low.y + 1) * CHUNK_SIZE;
  const uint64_t depth = (int64_t(high.z) - low.z + 1) * CHUNK_SIZE;
  constexpr uint64_t max_cells = 1u << 20;
  const uint64_t max_height = max_cells / width / depth;
  const bool gpu_admitted = gpu && full_height <= max_height;
  if (gpu && !gpu_admitted)
  {
    result.transport_fallback_reason = "snapshot_dense_domain_over_budget";
    if (flight_timing::Active && ScopedPhysicsLight::Active())
      ++flight_timing::Active->physics_light_over_budget;
  }
  if (gpu_admitted || (fast_sky_rows && !has_block_frontier &&
                       max_height >= CHUNK_SIZE))
  {
    static_assert(CHUNK_SIZE >= kMaxLightLevel);
    int first_seed = high.y;
    int last_seed = low.y;
    for (const auto &[coord, cells] : data.Light)
    {
      if (coord.y >= first_seed && coord.y <= last_seed)
        continue;
      if (std::any_of(cells.begin(), cells.end(),
                      [](uint8_t cell) { return cell != 0; }))
      {
        first_seed = (std::min)(first_seed, coord.y);
        last_seed = (std::max)(last_seed, coord.y);
      }
    }
    if (first_seed <= last_seed)
    {
      low.y = (std::max)(low.y, first_seed - 1);
      high.y = (std::min)(high.y, last_seed + 1);
    }
  }
  const uint64_t height = (int64_t(high.y) - low.y + 1) * CHUNK_SIZE;
  if (height > max_height)
    return false;

  const auto in_range = [&](glm::ivec3 coord)
  { return coord.y >= low.y && coord.y <= high.y; };
  LightTransportInput input;
  input.width = static_cast<uint32_t>(width);
  input.height = static_cast<uint32_t>(height);
  input.depth = static_cast<uint32_t>(depth);
  input.seeds.resize(static_cast<size_t>(width * height * depth));
  input.transmission.resize(input.seeds.size(), 0);
  const auto dense_index = [&](glm::ivec3 coord, int x, int y, int z)
  {
    const auto offset = (coord - low) * CHUNK_SIZE;
    return size_t(offset.x + x) +
           size_t(width) *
               (size_t(offset.y + y) + size_t(height) * size_t(offset.z + z));
  };
  for (const auto &entry : data.Light)
  {
    if (!in_range(entry.first))
      continue;
    const auto *geometry = data.GeometryData(entry.first);
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int y = 0; y < CHUNK_SIZE; ++y)
      {
        if (!data.InputProfile.ContainsY(entry.first.y * CHUNK_SIZE + y))
          continue;
        const int row = CHUNK_SIZE * (y + CHUNK_SIZE * z);
        const auto index = dense_index(entry.first, 0, y, z);
        std::copy_n(entry.second.data() + row, CHUNK_SIZE,
                    input.seeds.data() + index);
        auto *transmission = input.transmission.data() + index;
        if (!geometry)
        {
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
    sky_rows = fast_sky_rows && TryDenseSkyRows(input, transported);
    transported_ok =
        sky_rows || (gpu_admitted && gpu(input, transported,
                                         result.transport_work,
                                         result.transport_fallback_reason));
  }
  catch (const std::exception &)
  {
    result.transport_fallback_reason = "gpu_transport_exception";
  }
  if (transported_ok && transported.size() == input.seeds.size() &&
      (sky_rows ||
       (result.transport_work.dispatches && result.transport_work.readbacks)))
  {
    for (auto &entry : data.Light)
    {
      if (!in_range(entry.first))
        continue;
      for (int z = 0; z < CHUNK_SIZE; ++z)
        for (int y = 0; y < CHUNK_SIZE; ++y)
          std::copy_n(transported.data() + dense_index(entry.first, 0, y, z),
                      CHUNK_SIZE,
                      entry.second.data() + CHUNK_SIZE * (y + CHUNK_SIZE * z));
    }
    result.transport = sky_rows ? RelightComputeResult::Transport::Cpu
                                : RelightComputeResult::Transport::Gpu;
    if (sky_rows && flight_timing::Active)
    {
      ++flight_timing::Active->sky_rows;
      if (!gpu_admitted)
        ++flight_timing::Active->sky_rows_trimmed;
    }
    result.transport_fallback_reason.clear();
    return true;
  }
  if (gpu && result.transport_fallback_reason.empty())
    result.transport_fallback_reason = "invalid_or_incomplete_gpu_readback";
  return false;
}

void RunSparseCpuFlood(ChunkRelightSnapshotData &data,
                       ULightMaterials &materials, bool has_block_frontier,
                       RelightComputeResult &result)
{
  std::vector<Tile> tiles;
  tiles.reserve(data.Light.size());
  {
    TileIndices tile_indices;
    for (auto &entry : data.Light)
    {
      const auto bounds = data.InputProfile.SliceBounds(entry.first.y, CHUNK_SIZE);
      if (!bounds)
        continue;
      tile_indices.emplace(entry.first, tiles.size());
      tiles.push_back({entry.first, data.GeometryData(entry.first),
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
  if (data.Spec.include_skylight)
  {
    for (auto &tile : tiles)
      tile.saturated_sky = std::all_of(
          tile.light->begin(), tile.light->end(),
          [](uint8_t packed) { return UnpackSky(packed) == kMaxLightLevel; });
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
  struct Step
  {
    int axis, edge, stride;
  };
  std::array<Step, 6> steps;
  for (size_t face = 0; face < steps.size(); ++face)
  {
    const auto d = NEIGHBOR_OFFSETS[face];
    const int axis = d.x ? 0 : d.y ? 1 : 2;
    const int scale =
        axis == 0 ? 1 : axis == 1 ? CHUNK_SIZE : CHUNK_SIZE * CHUNK_SIZE;
    steps[face] = {axis, d[axis] > 0 ? CHUNK_SIZE - 1 : 0, scale * d[axis]};
  }
  const auto flood = [&](bool sky)
  {
    auto &work = sky ? result.sky_flood_work : result.block_flood_work;
    std::array<std::vector<size_t>, kMaxLightLevel + 1> buckets;
    size_t pending_nodes = 0;
    size_t retained_requests = 0;
    const auto request = [](size_t capacity)
    {
      const size_t bytes = capacity * sizeof(size_t);
      return bytes + NameStorageAlignmentSlack(bytes);
    };
    const auto enqueue = [&](const Tile *tile, int local, int level)
    {
      auto &bucket = buckets[level];
      const size_t before = bucket.capacity();
      bucket.push_back(static_cast<size_t>(tile - tiles.data()) * CHUNK_VOLUME +
                       local);
      work.peak_pending_nodes =
          (std::max)(work.peak_pending_nodes, static_cast<uint64_t>(++pending_nodes));
      const size_t after = bucket.capacity();
      if (after != before)
      {
        const size_t next_request = request(after);
        work.peak_queue_requested_bytes = (std::max)(
            work.peak_queue_requested_bytes,
            static_cast<uint64_t>(retained_requests + next_request));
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
        if (level <= 1)
          continue;
        ++work.candidate_seeds;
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
          constexpr int side = CHUNK_SIZE;
          constexpr int plane = side * side;
          const int x = i % side;
          const int y = (i / side) % side;
          const int z = i / plane;
          const auto &cells = *tile.light;
          const int limit = level - 1;
          if (x > 0 && x < side - 1 && y > 0 && y < side - 1 && z > 0 &&
              z < side - 1 && UnpackSky(cells[i - 1]) >= limit &&
              UnpackSky(cells[i + 1]) >= limit &&
              UnpackSky(cells[i - side]) >= limit &&
              UnpackSky(cells[i + side]) >= limit &&
              UnpackSky(cells[i - plane]) >= limit &&
              UnpackSky(cells[i + plane]) >= limit)
            continue;
        }
        ++work.queued_seeds;
        enqueue(&tile, i, level);
      }
    }
    for (int level = kMaxLightLevel; level > 1; --level)
    {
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
  if (data.Spec.include_skylight)
    flood(true);
  if (has_block_frontier)
    flood(false);
}

void BuildPaddedOutputs(const ChunkRelightSnapshotData &data,
                        RelightComputeResult &result)
{
  std::vector<glm::ivec3> targets(data.WriteChunks.begin(),
                                  data.WriteChunks.end());
  std::sort(targets.begin(), targets.end(), CoordLess);
  result.chunks.reserve(targets.size());
  for (const auto c : targets)
  {
    const auto it = data.Light.find(c);
    if (it == data.Light.end())
      continue;
    auto padded = std::make_shared<SectionLightVolume>();
    constexpr int radius = SectionLightVolume::Radius;
    static_assert(radius > 0 && radius <= CHUNK_SIZE);
    constexpr int edges[] = {-radius, 0, CHUNK_SIZE, CHUNK_SIZE + radius};
    for (int dz = -1; dz <= 1; ++dz)
      for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
        {
          const auto source = data.Light.find(c + glm::ivec3(dx, dy, dz));
          const int x = edges[dx + 1];
          const int count = edges[dx + 2] - x;
          for (int z = edges[dz + 1]; z < edges[dz + 2]; ++z)
            for (int y = edges[dy + 1]; y < edges[dy + 2]; ++y)
            {
              auto *dest =
                  padded->cells.data() + SectionLightVolume::Index(x, y, z);
              const int world_y = c.y * CHUNK_SIZE + y;
              if (world_y > data.InputProfile.MaxY && data.Spec.include_skylight)
                std::fill_n(dest, count, PackLight(kMaxLightLevel, 0));
              else if (data.InputProfile.ContainsY(world_y) &&
                       source != data.Light.end())
              {
                const int start = UChunk::LocalIndex(
                    {x - dx * CHUNK_SIZE, y - dy * CHUNK_SIZE,
                     z - dz * CHUNK_SIZE});
                std::copy_n(source->second.data() + start, count, dest);
              }
            }
        }
    result.chunks.push_back({c, it->second, std::move(padded)});
  }
}

} // namespace

void UChunkRelightSolver::BuildContentCertificate(
    const ChunkRelightSnapshotData &data, RelightComputeResult &result)
{
  if (!result.inputs_complete || result.chunks.empty() ||
      (!result.include_skylight && !result.include_block_light) ||
      data.ReadSet.size() > RelightContentCertificate::MaxInputs ||
      result.chunks.size() > RelightContentCertificate::MaxOutputs ||
      !std::all_of(data.ReadSet.begin(), data.ReadSet.end(),
                   [&](const ChunkInputStamp &stamp)
                   {
                     return stamp.readsContent && !stamp.readsLight &&
                            data.IsKnownGeometry(stamp.coord);
                   }))
  {
    return;
  }

  auto certificate = std::shared_ptr<RelightContentCertificate>(
      new RelightContentCertificate);
  certificate->Stamps = data.ReadSet;
  certificate->Profile = result.input_profile;
  certificate->Configuration = result.input_lighting_configuration;
  certificate->Catalog = result.input_catalog;
  certificate->Sky = result.include_skylight;
  certificate->Block = result.include_block_light;
  auto *const profile = flight_timing::Active;
  using ProfileClock = std::chrono::steady_clock;
  const auto input_begin =
      profile ? ProfileClock::now() : ProfileClock::time_point{};
  certificate->Contents.reserve(data.ReadSet.size());
  std::array<const Geometry *, 4> sections;
  std::array<size_t, 4> indices;
  const auto publish_sum = [&](size_t index, uint64_t sum)
  {
    certificate->Contents[index].content = sum;
    const auto &stamp = data.ReadSet[index];
    if (auto *slot = GeometryHashSlot(stamp))
      *slot = {stamp.incarnation, stamp.content, sum};
  };
  size_t pending = 0;
  for (const auto &stamp : data.ReadSet)
  {
    const auto *blocks = data.GeometryData(stamp.coord);
    const size_t index = certificate->Contents.size();
    certificate->Contents.push_back(
        {stamp.coord, SectionGeometryContentHash(nullptr)});
    if (!blocks)
      continue;
    if (profile)
      ++profile->certificate_sections;
    if (const auto *slot = GeometryHashSlot(stamp);
        slot && slot->incarnation == stamp.incarnation &&
        slot->revision == stamp.content)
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

  const auto output_begin =
      profile ? ProfileClock::now() : ProfileClock::time_point{};
  size_t i = 0;
  for (; i + 1 < result.chunks.size(); i += 2)
  {
    const auto &a = result.chunks[i];
    const auto &b = result.chunks[i + 1];
    const auto sums = PaddedLightHashes(*a.padded_light, *b.padded_light);
    certificate->Outputs.emplace(a.coord,
                                 std::array<uint64_t, 2>{sums[0], sums[1]});
    certificate->Outputs.emplace(b.coord,
                                 std::array<uint64_t, 2>{sums[2], sums[3]});
  }
  if (i < result.chunks.size())
  {
    const auto &chunk_data = result.chunks[i];
    certificate->Outputs.emplace(
        chunk_data.coord,
        std::array<uint64_t, 2>{
            SectionLightDomainHash(*chunk_data.padded_light, 0),
            SectionLightDomainHash(*chunk_data.padded_light, 1)});
  }
  if (profile)
  {
    profile->certificate_inputs_ms +=
        flight_timing::Milliseconds(output_begin - input_begin);
    profile->certificate_outputs_ms +=
        flight_timing::Milliseconds(ProfileClock::now() - output_begin);
  }
  result.content_certificate = std::move(certificate);
}

RelightTransportTotals ReadRelightTransportTotals() noexcept
{
  return {cpuCompleted.load(std::memory_order_relaxed),
          gpuCompleted.load(std::memory_order_relaxed),
          fallbackCompleted.load(std::memory_order_relaxed)};
}

UChunkRelightSnapshot::ComputeStorageLayout
UChunkRelightSolver::GetComputeStorageLayout() noexcept
{
  StlSourceStorage storage;
  UChunkRelightSnapshot::ComputeStorageLayout out{0, sizeof(Tile), 0, 0};
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  using ColumnNode = std::_List_node<ColumnBottoms::value_type, void *>;
  using IndexNode = std::_List_node<TileIndices::value_type, void *>;
  out.column_node =
      NameStorageBufferRequest(1, sizeof(ColumnNode), storage.bytes);
  out.index_node =
      NameStorageBufferRequest(1, sizeof(IndexNode), storage.bytes);
#endif
  return out;
}

RelightComputeResult UChunkRelightSolver::Compute(
    ChunkRelightSnapshotData &data, const UBlockRegistry &registry,
    GpuLightTransportExecutor gpu)
{
  RelightComputeResult result;
  result.input_profile = data.InputProfile;
  result.input_lighting_configuration = data.InputLightingConfiguration;
  result.input_context_captured = data.InputContextCaptured;
  result.input_catalog = data.InputCatalogPinned
                             ? data.InputCatalog
                             : registry.GetDefinitionsCatalogSnapshot();
  result.job_id = data.Spec.job_id;
  result.finalize_pending_gate = data.Spec.finalize_pending_gate;
  result.visible_draw_gate_repair = data.Spec.visible_draw_gate_repair;
  result.include_skylight = data.Spec.include_skylight;
  result.include_block_light = data.Spec.include_block_light;
  result.work_token = data.CapturedWorkToken;
  result.dependency_stamp = data.CapturedDepStamp;
  for (const auto &stamp : data.ReadSet)
    if (stamp.incarnation == 0 &&
        stamp.missingEvidence != MissingChunkEvidence::KnownAir)
      ++result.unknown_input_chunks;
  for (auto &entry : data.Light)
    entry.second.fill(0);
  {
    ULightMaterials materials(result.input_catalog, registry);
    bool has_block_frontier = false;
    SeedDirectLight(data, materials, has_block_frontier);
    if (!TryDenseLightTransport(data, materials, has_block_frontier, gpu,
                                result))
    {
      RunSparseCpuFlood(data, materials, has_block_frontier, result);
    }
    result.inputs_complete = data.InputContextCaptured && !data.ReadSet.empty() &&
                             result.unknown_input_chunks == 0 &&
                             materials.Complete();
  }
  result.read_set = data.ReadSet;
  result.retry_spec = data.Spec;
  BuildPaddedOutputs(data, result);
  BuildContentCertificate(data, result);
  if (!data.Light.empty())
  {
    using Transport = RelightComputeResult::Transport;
    auto &counter = result.transport == Transport::Gpu ? gpuCompleted
                    : result.transport == Transport::CpuFallback
                        ? fallbackCompleted
                        : cpuCompleted;
    counter.fetch_add(1, std::memory_order_relaxed);
  }
  return result;
}

} // namespace cutum
