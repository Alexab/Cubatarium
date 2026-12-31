#pragma once

#include "Blocks/BlockRegistry.h"

#include "Blocks/BlockCatalogQueries.h"
#include "Render/Mesh/GreedyMeshEmitter.h"
#include "World/Core/BlockWorld.h"
#include "World/Chunks/FluidMediumChangeGrid.h"
#include "World/Fluids/FluidSurfaceColumnSlice.h"
#include "World/Physics/FluidKindPresetUtil.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <vector>

namespace cutum
{

inline constexpr uint16_t kMediumUnknown = 0;
inline constexpr uint16_t kMediumDry = 1;
inline constexpr uint16_t kMediumBlocked = 2;

inline constexpr int FluidMediumCellIndex(glm::ivec3 cell)
{
  return cell.x + CHUNK_SIZE * (cell.y + CHUNK_SIZE * cell.z);
}

struct FluidMediumDomain
{
  glm::ivec3 Origin{0}; // section indices
  glm::ivec3 Extent{0}; // section counts
  int Count{0};

  bool operator==(const FluidMediumDomain &other) const
  {
    return Origin == other.Origin && Extent == other.Extent;
  }

  static FluidMediumDomain Make(const WorldVerticalProfile &world, glm::ivec3 eye,
                                int radius, int maxTextureEdge)
  {
    const int64_t depth = int64_t(world.MaxChunkY(CHUNK_SIZE)) -
                          world.MinChunkY(CHUNK_SIZE) + 1;
    const int64_t width = int64_t(radius) * 2 + 1;
    const int64_t maxPages = maxTextureEdge / CHUNK_SIZE;
    if (!world.IsValid() || radius < 0 || depth < 1 || width > maxPages || depth > maxPages)
      return {};
    const int64_t startX = int64_t(FloorDiv(eye.x, CHUNK_SIZE)) - radius;
    const int64_t startZ = int64_t(FloorDiv(eye.z, CHUNK_SIZE)) - radius;
    const auto supportedOrigin = [width](int64_t start)
    {
      return start * CHUNK_SIZE >= std::numeric_limits<int>::min() &&
             (start + width) * CHUNK_SIZE - 1 <= std::numeric_limits<int>::max();
    };
    if (!supportedOrigin(startX) || !supportedOrigin(startZ) ||
        width * width > std::numeric_limits<int>::max() / depth ||
        (2 * width + depth) * CHUNK_SIZE > std::numeric_limits<int>::max())
      return {};
    return {{int(startX), world.MinChunkY(CHUNK_SIZE), int(startZ)},
            {int(width), int(depth), int(width)}, int(width * width * depth)};
  }

  bool Contains(glm::ivec3 page) const
  {
    return glm::all(glm::greaterThanEqual(page, glm::ivec3(0))) &&
           glm::all(glm::lessThan(page, Extent));
  }

  int Index(glm::ivec3 page) const
  {
    return page.x + Extent.x * (page.y + Extent.y * page.z);
  }

  // Enumerate the radius-two box, then its vertical remainder, the
  // remaining Z rows in the central X strip, and finally both X sides.
  // These four disjoint regions partition the domain without a work list.
  int SweepIndex(int rank, int anchorY) const
  {
    const int radius = Extent.x / 2;
    const int start = std::max(0, radius - 2);
    const int width = Extent.x - 2 * start;
    const int bottom = std::max(0, anchorY - 2);
    const int height = std::min(Extent.y - 1, anchorY + 2) - bottom + 1;
    const int columnCount = width * width;
    const int stripCount = width * Extent.y * Extent.z;
    if (rank < columnCount * Extent.y)
    {
      // Keep the eye page first even when the box touches a world edge.
      const int eyeRank = (anchorY - bottom) * columnCount +
                          (radius - start) * (width + 1);
      if (rank == 0)
        rank = eyeRank;
      else if (rank == eyeRank)
        rank = 0;
      const int layer = rank / columnCount;
      const int y = layer < height ? bottom + layer
                                  : (layer - height < bottom ? layer - height : layer);
      return Index({start + rank % width, y, start + rank / width % width});
    }
    if (rank < stripCount)
    {
      rank -= columnCount * Extent.y;
      const int z = rank / (width * Extent.y);
      return Index({start + rank % width, rank / width % Extent.y,
                    z < start ? z : z + width});
    }
    rank -= stripCount;
    const int x = rank / (Extent.y * Extent.z);
    return Index({x < start ? x : x + width, rank / Extent.z % Extent.y,
                  rank % Extent.z});
  }

  glm::ivec3 Page(int index) const
  {
    return {index % Extent.x, index / Extent.x % Extent.y, index / (Extent.x * Extent.y)};
  }
};

inline FluidKind MediumKind(const BlockDefinitionCatalog &catalog, BlockId id,
                            uint8_t packed)
{
  const auto *definition = FindCatalogDefinition(&catalog, id);
  if (!definition)
    return FluidKind::None;
  const auto fluid = UnpackFluidCellState(packed);
  if (definition->Physics.IsLiquid)
    return fluid.HasExplicitKind() ? fluid.GetKind() : FluidKindFromDefinition(definition);
  if (CatalogIsFluidPermeable(&catalog, id) && FluidCellHasActiveFluid(packed))
    return fluid.GetKind();
  return FluidKind::None;
}

inline uint16_t MediumCell(const BlockDefinitionCatalog &catalog, BlockId id,
                           uint8_t packed, BlockId above, uint8_t above_packed,
                           bool above_known)
{
  if (id == BLOCK_AIR)
    return FluidCellHasActiveFluid(packed) ? kMediumUnknown : kMediumDry;
  const auto *definition = FindCatalogDefinition(&catalog, id);
  if (!definition)
    return kMediumUnknown;
  const auto kind = MediumKind(catalog, id, packed);
  if (kind == FluidKind::None)
  {
    if (CatalogIsFluidPermeable(&catalog, id) && FluidCellHasActiveFluid(packed))
      return kMediumUnknown;
    return CatalogBlocksMovement(&catalog, id) ? kMediumBlocked : kMediumDry;
  }
  if (!above_known || (above != BLOCK_AIR && !FindCatalogDefinition(&catalog, above)) ||
      (kind != FluidKind::Water && kind != FluidKind::Lava))
    return kMediumUnknown;
  // Source/falling/thin exposed heights are exactly expressible in 1/128 cell.
  const auto typeAbove = MediumKind(catalog, above, above_packed);
  if ((above == BLOCK_AIR && FluidCellHasActiveFluid(above_packed)) ||
      (CatalogIsFluidPermeable(&catalog, above) && FluidCellHasActiveFluid(above_packed) &&
       typeAbove == FluidKind::None) ||
      (typeAbove != FluidKind::None && typeAbove != FluidKind::Water && typeAbove != FluidKind::Lava))
    return kMediumUnknown;
  const bool covered = typeAbove != FluidKind::None;
  const int height = covered ? 128 : static_cast<int>(FluidCellHeight(packed) * 128.f);
  return static_cast<uint16_t>((uint16_t(kind) << 8) | uint16_t(height));
}


enum class MediumSectionKind : uint8_t { Unknown, Air, Resident };

struct FluidMediumSectionStamp
{
  MediumSectionKind Kind{MediumSectionKind::Unknown};
  uint64_t Incarnation{}, Content{};

  bool operator==(const FluidMediumSectionStamp &other) const
  {
    return Kind == other.Kind && Incarnation == other.Incarnation && Content == other.Content;
  }

  static FluidMediumSectionStamp Read(const UBlockWorld &world, glm::ivec3 coord)
  {
    const auto &profile = world.GetVerticalProfile();
    if (coord.y < profile.MinChunkY(CHUNK_SIZE) || coord.y > profile.MaxChunkY(CHUNK_SIZE))
      return {MediumSectionKind::Air};
    const auto &chunks = world.GetChunkManager();
    if (const auto *chunk = chunks.GetChunk(coord))
      return {MediumSectionKind::Resident, chunk->GetIncarnation(), chunk->GetContentRevision()};
    if (chunks.HasLoadedAirSlice(coord))
      return {MediumSectionKind::Air};
    return {};
  }

  // A column keeps no section for the open sky above its terrain. The proof of
  // air that meshing and physics use is enough to know where the water below
  // ends. It does not make the sky a page of its own: seen from above, the sea
  // would then change its tint chunk by chunk while those pages arrive.
  static FluidMediumSectionStamp ReadAbove(const UBlockWorld &world, glm::ivec3 coord)
  {
    const auto stamp = Read(world, coord);
    return stamp.Kind == MediumSectionKind::Unknown && world.IsKnownAbsentAirChunk(coord)
               ? FluidMediumSectionStamp{MediumSectionKind::Air}
               : stamp;
  }
};

/// The high bits of a page tag (see fshader_greedy.glsl): one plus the number of
/// cell layers up to the highest fluid. Zero stays "not described".
inline constexpr uint32_t kMediumPageTagMask = 0x03ffffffu;
inline constexpr int kMediumPageTopShift = 26;

inline uint32_t MediumPageFlags(const uint16_t *cells, size_t count)
{
  int layers = 0;
  for (size_t i = 0; i < count; ++i)
  {
    if (cells[i] >= 256)
    {
      layers = std::max(layers, static_cast<int>(i / CHUNK_SIZE % CHUNK_SIZE) + 1);
    }
  }
  return static_cast<uint32_t>(layers + 1) << kMediumPageTopShift;
}

struct FluidMediumPageSource
{
  glm::ivec3 Page{};
  uint32_t Flags{};
  FluidMediumSectionStamp Here, Above;

  static FluidMediumPageSource Capture(const UBlockWorld &world, glm::ivec3 page)
  {
    return {page, 0u, FluidMediumSectionStamp::Read(world, page),
            FluidMediumSectionStamp::ReadAbove(world, page + glm::ivec3(0, 1, 0))};
  }

  bool Matches(const UBlockWorld &world) const
  {
    return Here == FluidMediumSectionStamp::Read(world, Page) &&
           Above == FluidMediumSectionStamp::ReadAbove(world, Page + glm::ivec3(0, 1, 0));
  }
};

// One normal render domain. A whole page is captured in one accepted finite
// area of the existing deadline so active physics cannot keep resetting a scan.
class FluidMediumVolume
{
public:
  using CellArray = std::array<uint16_t, CHUNK_VOLUME>;
  static constexpr int kPageSourceReads = 2 * (CHUNK_VOLUME + CHUNK_SIZE * CHUNK_SIZE);
  static constexpr double kPageCostMs = kPageSourceReads * FluidSurfaceCpuBudget::kEstimatePerReadMs;
  // Two stamp lookups for each own/above key, including a committed AIR lookup
  // on a nonresident key. Additional rechecks are charged in the page request.
  static constexpr int kHeaderReads = 4;

  void ResetOrdered()
  {
    Reset();
    Tag = 0;
    Wrapped = false;
  }

  void Reset()
  {
    World = nullptr;
    Catalog.reset();
    Changes.reset();
    RemapPending = false;
    StorageOffset = {};
    std::vector<FluidMediumPageSource>().swap(PublishedSources);
    Active = -1;
  }

  bool RefreshDomain(const UBlockWorld &world, const UBlockRegistry &registry,
                     uint64_t epoch, glm::ivec3 eye, int radius, int maxTextureEdge)
  {
    const auto &profile = world.GetVerticalProfile();
    const auto domain = FluidMediumDomain::Make(profile, eye, radius, maxTextureEdge);
    const auto catalog = registry.GetDefinitionsCatalogSnapshot();
    if (domain.Count == 0 || !catalog || Wrapped)
    {
      Reset();
      return false;
    }
    EyePageY = std::clamp(FloorDiv(eye.y, CHUNK_SIZE) - domain.Origin.y,
                          0, domain.Extent.y - 1);
    const auto &chunks = world.GetChunkManager();
    const bool sameSource = World == &world && Epoch == epoch && Catalog == catalog &&
        Domain.Extent == domain.Extent && MinY == profile.MinY && MaxY == profile.MaxY &&
        Changes && !Changes->WasCleared() && chunks.OwnsFluidMediumChanges(Changes);
    if (sameSource && Domain == domain)
      return true;

    // On a horizontal shift keep the overlapping cells at their existing
    // physical addresses. Only the logical tag table needs to move.
    const auto delta = domain.Origin - Domain.Origin;
    const bool slide = sameSource && std::abs(delta.x) < domain.Extent.x &&
                       std::abs(delta.z) < domain.Extent.z;
    std::shared_ptr<FluidMediumChangeGrid> next;
    std::vector<FluidMediumPageSource> stamps;
    try
    {
      next = std::make_shared<FluidMediumChangeGrid>(domain.Origin, domain.Extent, domain.Count);
      if (slide || PublishedSources.size() != static_cast<size_t>(domain.Count))
        stamps.resize(static_cast<size_t>(domain.Count));
    }
    catch (const std::bad_alloc &)
    {
      return false;
    }
    catch (const std::length_error &)
    {
      return false;
    }
    bool retained = false;
    if (slide)
      for (int i = 0; i < domain.Count; ++i)
      {
        const auto old = domain.Page(i) + delta;
        if (!Domain.Contains(old))
          continue;
        const int from = Domain.Index(old);
        // Ready excludes changed own/above sources, pending clears and
        // candidates which have not completed both GL transfers.
        if (!Changes->Ready(from))
          continue;
        stamps[i] = PublishedSources[from];
        next->Publish(i);
        retained = true;
      }
    if (!chunks.AttachFluidMediumChanges(Changes, next))
      return false;
    StorageOffset = retained ? (StorageOffset + delta + domain.Extent) % domain.Extent
                             : glm::ivec3(0);
    RemapPending = retained;
    if (!stamps.empty())
      PublishedSources.swap(stamps);
    World = &world;
    Epoch = epoch;
    Catalog = catalog;
    Changes = std::move(next);
    Domain = domain;
    MinY = profile.MinY;
    MaxY = profile.MaxY;
    Active = -1;
    SweepAnchorY = EyePageY;
    Next = 0;
    VisitPhase = 0;
    // A cold sweep used to visit two whole layers below the eye before
    // reaching adjacent water. Start at the eye and visit the immediate
    // neighbours by distance to their nearest block, within the same budget.
    // Freeze this order for the initial pass so motion cannot restart it.
    NearCount = 0;
    NearNext = 0;
    const auto center = glm::ivec3(radius, EyePageY, radius);
    const auto localEye = glm::clamp(eye - (domain.Origin + center) * CHUNK_SIZE,
                                     glm::ivec3(0), glm::ivec3(CHUNK_SIZE - 1));
    std::array<int, 27> distances{};
    for (int n = 0; n < 27; ++n)
    {
      const auto offset = Neighbour(n);
      if (!domain.Contains(center + offset))
        continue;
      const auto low = offset * CHUNK_SIZE;
      const auto d = localEye - glm::clamp(localEye, low, low + (CHUNK_SIZE - 1));
      distances[n] = d.x * d.x + d.y * d.y + d.z * d.z;
      NearOrder[NearCount++] = static_cast<uint8_t>(n);
    }
    std::sort(NearOrder.begin(), NearOrder.begin() + NearCount,
              [&](uint8_t a, uint8_t b) {
                return distances[a] != distances[b] ? distances[a] < distances[b] : a < b;
              });
    if (Tag == kMediumPageTagMask)
    {
      Wrapped = true;
      Tag = 0;
      return false;
    }
    ++Tag;
    return true;
  }

  bool MatchesDomain(const UBlockWorld &world, const UBlockRegistry &registry,
                     uint64_t epoch, glm::ivec3 eye, int radius, int maxTextureEdge) const
  {
    return QualificationStillCurrent(world, registry, epoch) &&
           Domain == FluidMediumDomain::Make(world.GetVerticalProfile(), eye, radius, maxTextureEdge);
  }

  void Advance(const UBlockWorld &world, FluidSurfaceCpuBudget &budget)
  {
    if (World != &world || !Tag || !Changes || Changes->WasCleared())
      return;
    if (Active >= 0)
    {
      if (!Changes->CandidateChanged())
        return;
      // The cursor already moved past this owner. A hot edit cannot rewind it.
      Changes->StopCandidate();
      Active = -1;
    }

    for (int checked = 0; checked < CHUNK_SIZE; ++checked)
    {
      // A ray into nearby water can cross several section boundaries.
      // Reserve one of four visits for a 3x3x3 box, including retries after
      // late terrain arrival. The full cursor never rewinds on camera motion.
      const bool local = Domain.Count > 27 && VisitPhase % 4 == 3;
      const int regular = Domain.SweepIndex(Next, SweepAnchorY);
      int index = regular;
      const bool initial = NearNext < NearCount;
      if (initial || local)
      {
        const int n = initial ? NearOrder[NearNext] : VisitPhase / 4;
        const int radius = Domain.Extent.x / 2;
        const auto page = glm::ivec3(radius, initial ? SweepAnchorY : EyePageY, radius)
                          + Neighbour(n);
        if (Domain.Contains(page))
          index = Domain.Index(page);
      }
      // Refusing a budget leaves both cursors on the same candidate.
      const auto consumed = [&]()
      {
        if (initial)
        {
          ++NearNext;
          return;
        }
        if (index == regular)
        {
          Next = (Next + 1) % Domain.Count;
          // Re-anchor only between complete sweeps. Vertical motion
          // cannot cause a page to be skipped or restart the cursor.
          if (Next == 0)
            SweepAnchorY = EyePageY;
        }
        VisitPhase = (VisitPhase + 1) % 108;
      };
      // The proof of air above a page arrives without a block change. Look
      // again at a page whose top layer was built without it.
      const bool provisional = Changes->Ready(index) &&
          PublishedSources[index].Above.Kind == MediumSectionKind::Unknown;
      if ((Changes->Ready(index) && !provisional) || Changes->Pending(index))
      {
        consumed();
        continue;
      }
      if (!budget.TryStartMediumReads(kHeaderReads))
        return;
      const auto source = FluidMediumPageSource::Capture(world, Domain.Origin + Domain.Page(index));
      if (source.Here.Kind == MediumSectionKind::Unknown ||
          (provisional && source.Above.Kind == MediumSectionKind::Unknown))
      {
        consumed();
        continue;
      }
      // This admission charges one full page and all bounded stamp/read
      // separation, with no deferred split or forbidden over-budget unit.
      if (!budget.TryStartMediumReads(kPageSourceReads + 2 * kHeaderReads))
        return;
      consumed();
      BuildPage(world, source);
      if (!source.Matches(world))
        return;
      Candidate = source;
      Candidate.Flags = MediumPageFlags(Cells.data(), Cells.size());
      Active = index;
      Changes->WatchCandidate(index);
      return;
    }
  }

  bool CanUpload(const UBlockWorld &world) const
  {
    return World == &world && Tag && Changes && !Changes->WasCleared() &&
           Active >= 0 && !Changes->Pending(Active) && !Changes->CandidateChanged();
  }

  bool Publish(const UBlockWorld &world)
  {
    if (!CanUpload(world))
      return false;
    PublishedSources[Active] = Candidate;
    Changes->Publish(Active);
    Changes->StopCandidate();
    Active = -1;
    return true;
  }

  void RefuseUncertainPublication()
  {
    if (Active >= 0)
    {
      Changes->Uncertain(Active);
      Changes->StopCandidate();
      Active = -1;
    }
  }

  bool HasPendingClears() const { return Changes && Changes->HasPending(); }
  glm::ivec3 FrontClearPage() const { return Domain.Page(Changes->Front()); }
  void AcceptClear() { Changes->AcceptClear(); }
  bool Ready(int index) const
  {
    return Tag && Changes && index >= 0 && index < Domain.Count && Changes->Ready(index);
  }

  bool QualificationStillCurrent(const UBlockWorld &world,
                                 const UBlockRegistry &registry, uint64_t epoch) const
  {
    const auto &profile = world.GetVerticalProfile();
    return World == &world && Tag && Epoch == epoch && MinY == profile.MinY &&
           MaxY == profile.MaxY && Catalog == registry.GetDefinitionsCatalogSnapshot() &&
           Changes && !Changes->WasCleared() && world.GetChunkManager().OwnsFluidMediumChanges(Changes);
  }

  bool ReadySectionBox(glm::ivec3 low, glm::ivec3 high) const
  {
    // Diagnostic fixed near ray only; ordinary per-fragment domain is unrestricted.
    low -= Domain.Origin;
    high -= Domain.Origin;
    if (!Domain.Contains(low) || !Domain.Contains(high) ||
        glm::any(glm::greaterThan(high - low, glm::ivec3(1))))
      return false;
    for (int z = low.z; z <= high.z; ++z)
      for (int y = low.y; y <= high.y; ++y)
        for (int x = low.x; x <= high.x; ++x)
          if (!Ready(Domain.Index({x, y, z})))
            return false;
    return true;
  }

  const FluidMediumPageSource *SourceOf(glm::ivec3 page) const
  {
    const auto relative = page - Domain.Origin;
    if (!Domain.Contains(relative))
      return nullptr;
    const auto i = Domain.Index(relative);
    return Ready(i) ? &PublishedSources[i] : nullptr;
  }

  const FluidMediumDomain &GetDomain() const { return Domain; }
  const CellArray &GetCells() const { return Cells; }
  glm::ivec3 UploadPage() const { return Domain.Page(Active); }
  glm::ivec3 PhysicalPage(glm::ivec3 page) const
  {
    return (page + StorageOffset) % Domain.Extent;
  }
  bool NeedsTagRemap() const { return RemapPending; }
  void AcceptTagRemap() { RemapPending = false; }
  uint32_t CurrentTag() const { return Tag; }
  /// Texel of the page waiting for upload, and of a published page.
  uint32_t UploadTag() const { return Tag | Candidate.Flags; }
  uint32_t PageTag(int index) const
  {
    return Ready(index) ? Tag | PublishedSources[index].Flags : 0u;
  }
  /// Highest local Y cell layer (in [0, Extent.y * 16]) that may contain fluid
  /// across all tagged pages in the domain, or -1.0f if every tagged page is
  /// verified dry. Untagged pages always abort traceFluidMedium, so an above-
  /// water ray strictly above this ceiling can never complete with wet > 0.
  float MaxWetLocalY() const
  {
    if (Tag == 0 || Domain.Count <= 0)
    {
      return static_cast<float>(Domain.Extent.y * CHUNK_SIZE);
    }
    int maxLocalY = -1;
    const int extentX = Domain.Extent.x;
    const int extentY = Domain.Extent.y;
    for (int i = 0; i < Domain.Count; ++i)
    {
      if (!Ready(i))
      {
        continue;
      }
      const uint32_t flags = PublishedSources[i].Flags;
      const int layers = static_cast<int>(flags >> kMediumPageTopShift) - 1;
      if (layers == 0)
      {
        continue;
      }
      const int py = (i / extentX) % extentY;
      if (layers < 0)
      {
        maxLocalY = std::max(maxLocalY, (py + 1) * CHUNK_SIZE);
      }
      else
      {
        maxLocalY = std::max(maxLocalY, py * CHUNK_SIZE + layers);
      }
    }
    return static_cast<float>(maxLocalY);
  }
  static size_t PageMetadataBytes() { return sizeof(FluidMediumPageSource); }

private:
  struct BlockFluid { BlockId Id{}; uint8_t Packed{}; bool Known{}; };

  void BuildPage(const UBlockWorld &world, const FluidMediumPageSource &source)
  {
    const auto &chunks = world.GetChunkManager();
    const auto *here = chunks.GetChunk(source.Page);
    const auto *above = chunks.GetChunk(source.Page + glm::ivec3(0, 1, 0));
    const auto sample = [](const UChunk *chunk, int index, MediumSectionKind state)
    {
      return chunk ? BlockFluid{chunk->GetData()[index], chunk->GetFluidData()[index], true}
                   : BlockFluid{BLOCK_AIR, 0, state == MediumSectionKind::Air};
    };
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int x = 0; x < CHUNK_SIZE; ++x)
      {
        auto upper = sample(above, FluidMediumCellIndex({x,0,z}), source.Above.Kind);
        for (int y = CHUNK_SIZE - 1; y >= 0; --y)
        {
          const int index = FluidMediumCellIndex({x,y,z});
          const int64_t world_y = int64_t(source.Page.y) * CHUNK_SIZE + y;
          const auto cell = sample(here, index, source.Here.Kind);
          // The exterior beyond legal MaxY is known air regardless of any
          // resident bytes in an otherwise partially supported top section.
          if (world_y == MaxY)
            upper = {BLOCK_AIR, 0, true};
          Cells[index] = !cell.Known || world_y < MinY || world_y > MaxY
              ? kMediumUnknown
              : MediumCell(*Catalog, cell.Id, cell.Packed,
                           upper.Id, upper.Packed, upper.Known);
          upper = cell;
        }
      }
  }

  const UBlockWorld *World{};
  std::shared_ptr<const BlockDefinitionCatalog> Catalog;
  std::shared_ptr<FluidMediumChangeGrid> Changes;
  uint64_t Epoch{};
  FluidMediumDomain Domain;
  glm::ivec3 StorageOffset{0};
  bool RemapPending{};
  int MinY{}, MaxY{};
  int Next{}, Active{-1}, EyePageY{}, SweepAnchorY{};
  uint32_t Tag{};
  bool Wrapped{};
  static glm::ivec3 Neighbour(int n)
  {
    return {n % 3 - 1, n / 3 % 3 - 1, n / 9 - 1};
  }
  std::array<uint8_t, 27> NearOrder{};
  uint8_t NearCount{}, NearNext{};
  uint8_t VisitPhase{};
  FluidMediumPageSource Candidate{};
  std::vector<FluidMediumPageSource> PublishedSources;
  CellArray Cells{};
};

struct FluidMediumSegment
{
  bool Complete{false};
  double Wet{}, Dry{}, Full{};
  uint8_t Kind{};
};

// This CPU counterpart uses the same texel format and geometry as the ordinary
// fragment consumer. Caller returns Unknown for unavailable pages.
template <class ReadCell>
FluidMediumSegment TraceFluidMediumSegment(glm::dvec3 start, glm::dvec3 end,
                                          glm::ivec3 dimensions, ReadCell read)
{
  FluidMediumSegment result{};
  const auto delta = end - start;
  const double length = glm::length(delta);
  const auto inside = [dimensions](glm::dvec3 pos)
  {
    for (int k = 0; k < 3; ++k)
      if (!std::isfinite(pos[k]) || pos[k] < -.5 || pos[k] > dimensions[k] - .5)
        return false;
    return true;
  };
  if (!inside(start) || !inside(end) || !std::isfinite(length))
    return {};
  if (length == 0)
    return {true, 0, 0, 0, 0};

  glm::ivec3 cell{}, step{};
  glm::dvec3 next(2.);
  for (int k = 0; k < 3; ++k)
  {
    const double shifted = start[k] + .5;
    cell[k] = static_cast<int>(std::floor(shifted));
    if (delta[k] == 0)
      continue;
    step[k] = delta[k] > 0 ? 1 : -1;
    if (step[k] < 0 && shifted == cell[k])
      --cell[k];
    const double plane = cell[k] + (step[k] > 0 ? .5 : -.5);
    next[k] = (plane - start[k]) / delta[k];
  }

  double t = 0;
  const int bound = dimensions.x + dimensions.y + dimensions.z - 2;
  for (int n = 0; n < bound; ++n)
  {
    if (glm::any(glm::lessThan(cell, glm::ivec3(0))) ||
        glm::any(glm::greaterThanEqual(cell, dimensions)))
      return {};
    const double finish = std::min({1., next.x, next.y, next.z});
    if (finish > t)
    {
      const uint16_t code = read(cell);
      if (code == kMediumUnknown || code == kMediumBlocked)
        return {};
      double wet_fraction = 0;
      if (code != kMediumDry)
      {
        const uint8_t kind = static_cast<uint8_t>(code >> 8);
        const unsigned height = code & 255u;
        if ((kind != 1 && kind != 2) || height == 0 || height > 128)
          return {};
        const double ceiling = cell.y - .5 + double(height) / 128.;
        if (delta.y == 0)
          wet_fraction = start.y < ceiling ? finish - t : 0.;
        else
        {
          const double cut = std::clamp((ceiling - start.y) / delta.y, t, finish);
          wet_fraction = delta.y > 0 ? cut - t : finish - cut;
        }
        if (wet_fraction > 0)
        {
          if (result.Kind != 0 && result.Kind != kind)
            return {}; // mixed-fluid composition profile remains unavailable
          result.Kind = kind;
        }
      }
      result.Wet += wet_fraction * length;
      result.Dry += (finish - t - wet_fraction) * length;
    }
    if (finish == 1.)
    {
      result.Full = result.Wet + result.Dry;
      result.Complete = true;
      return result;
    }
    for (int k = 0; k < 3; ++k)
    {
      if (next[k] == finish)
      {
        cell[k] += step[k];
        const double plane = cell[k] + (step[k] > 0 ? .5 : -.5);
        next[k] = (plane - start[k]) / delta[k];
      }
    }
    t = finish;
  }
  return {};
}
} // namespace cutum
