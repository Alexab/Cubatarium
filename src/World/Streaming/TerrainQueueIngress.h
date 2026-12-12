#pragma once
#include "World/Core/World.h"
#include "World/Streaming/TerrainQueueStorage.h"
#include "World/Streaming/ColumnCoordinatorRecordDomain.h"

namespace cutum
{
// Borrowed owner-thread projections. A change of input, frame or admission
// requires a fresh read. Repeated delivery sites are separate intervals.
struct TerrainQueueIngress
{
  struct Footprint { size_t seeds{}, shores{}, bands{}; };

  static std::optional<Footprint> Bounds(WorldVerticalProfile profile,size_t columns,
      size_t carried_shores,bool water) noexcept
  {
    if (!profile.IsValid()) return std::nullopt;
    const auto bands=size_t(int64_t(profile.MaxChunkY(CHUNK_SIZE))-
                             profile.MinChunkY(CHUNK_SIZE)+1);
    // Disk restore and generation each address the primary section band.
    // The async path also revisits the four lit neighbors. Each sync or
    // deferred mutation snapshot covers a 3x3 XZ neighborhood. Intra and
    // air passes use the same keys. Include old shores even after a toggle.
    if (water && columns>SIZE_MAX/5) return std::nullopt;
    const auto shores=water ? columns*5 : 0;
    if (shores>SIZE_MAX-carried_shores ||
        carried_shores+shores>(SIZE_MAX-columns)/9) return std::nullopt;
    const auto affected=columns+9*(carried_shores+shores);
    if (affected>SIZE_MAX/bands) return std::nullopt;
    return Footprint{affected*bands,shores,bands};
  }

  static std::optional<TerrainQueueStorage> Terrain(const UWorld &world,
      const TerrainAdmittedUnionSource &packet) noexcept
  {
    const auto *s=world.GetStreamingService();
    if (!s || !s->IsTerrainAdmittedUnionSourceCurrent(world,packet)) return std::nullopt;
    const auto fresh=s->ReadTerrainAdmittedUnionSource(world);
    const auto columns=fresh.ColumnsUpper();
    if (!columns || fresh.Components()!=packet.Components() ||
        !s->IsTerrainAdmittedUnionSourceCurrent(world,fresh)) return std::nullopt;
    // Keep an explicit home coordinate per active request even when the
    // leased output writes nothing. A pending request may have no lease yet.
    const auto &h=fresh.handoff;
    const auto requests=h.generation_enabled ? h.generation.active : 0;
    if (requests>SIZE_MAX-*columns) return std::nullopt;
    const auto pre=TerrainQueueStorage::Read(*s,0,0,0);
    if (!pre) return std::nullopt;
    const auto &settings=world.GetProceduralSettings();
    const auto n=Bounds(settings.GetVerticalProfile(),*columns+requests,pre->shores,settings.FillWater);
    if (!n) return std::nullopt;
    return TerrainQueueStorage::Read(*s,n->seeds,n->shores,0);
  }

  // The three coordinator callbacks address only their argument, even
  // if it is absent or has been evicted since the mesh was built. A new
  // target or a nested callback needs another projection.
  static std::optional<TerrainQueueStorage> Face(const UWorld &world,
      MemberCallbackCell cell,glm::ivec3 target,uint8_t mask) noexcept
  {
    using Cell=MemberCallbackCell;
    const auto *s=world.GetStreamingService();
    if (!s || (cell!=Cell::FaceDebt && cell!=Cell::FaceMask && cell!=Cell::Boundary))
      return std::nullopt;
    const auto domain=s->GetEmergeCoordinator().ReadRecordDomain(world);
    if (!domain.Upper(cell,target,mask)) return std::nullopt;
    return TerrainQueueStorage::Read(*s,0,0,cell==Cell::FaceDebt || mask!=0 ? 1 : 0);
  }
};
}
