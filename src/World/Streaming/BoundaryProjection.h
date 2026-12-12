#pragma once
#include "World/Streaming/BoundaryOwnerDomain.h"

namespace cutum
{
// Per-operation upper bounds for the horizontal projection and the section
// footprint. Never collapse matching keys across owners or generations.
// Build a fresh contribution at the call site. A previous contribution can
// only increase the total; it cannot certify a later input.
struct BoundaryProjection
{
  using Owner = BoundaryOwnerDomain;
  using Spatial = BoundarySpatialDomain;
  using Bounds = Spatial::Bounds;
  using Result = std::optional<Bounds>;

  static Result Join(Result left, Result right)
  {
    if (!left || !right) return std::nullopt;
    return Spatial::Add(*left, *right);
  }

  static Result Plan(const LitApplyPlan &plan, glm::ivec2 col, glm::ivec3 ground)
  {
    // Entry and the possible first-mesh handoff share the primary XZ.
    return Join(Owner::Relit(plan, col, ground), Bounds{1, 1, 1});
  }

  // One MarkRelitChunksForMesh call. Each section belongs to one XZ
  // band. Even with repeated coordinates, at most four plan lists plus
  // the input, primary handoff, seam prefetch and section prefetch apply
  // per slice. An empty result can still repair every primary ground.
  template<class World>
  static Result RelitBatch(World &world, const std::vector<glm::ivec3> &chunks,
                           const std::vector<glm::ivec2> &grounds)
  {
    const auto &settings = world.GetProceduralSettings();
    if (settings.MinHeight > settings.MaxHeight ||
        !ColumnRelitRecordDomain::BatchUpper(world.GetColumnRecords(), chunks, grounds,
                                             true, false, true))
      return std::nullopt;
    return RelitFootprint(chunks.size(), grounds.size(), settings.MinHeight,
                          settings.MaxHeight, settings.SeaLevel);
  }

  // Also usable before the worker returns its vectors, with the capture
  // bounds in place of actual list lengths.
  static Result RelitFootprint(uint64_t n, uint64_t g, int minimum, int maximum, int sea)
  {
    if (minimum > maximum) return std::nullopt;
    const auto low = RepairBlockBandLower(sea, CHUNK_SIZE, minimum);
    const auto high = RepairBlockBandUpper(sea, 2 * CHUNK_SIZE, maximum);
    const uint64_t band = Spatial::Seamed(glm::ivec3(0), low, high, false).sections;
    if (n > UINT64_MAX / 8 || g > UINT64_MAX / (band + 1)) return std::nullopt;
    const auto orphan = g * (band + 1);
    return Join(Bounds{n, 8 * n, 8 * n}, Bounds{g, orphan, orphan});
  }

  static Result Changes(const std::vector<glm::ivec3> &geometry,
                        const std::vector<glm::ivec3> &light)
  {
    // The dependency reason may be upgraded while the stale-light ticket
    // remains live. Reserve both passes even for identical input vectors.
    return Join(Spatial::Dependencies(geometry), Spatial::Dependencies(light));
  }

  static Bounds Removal(int first_slice, int last_slice)
  {
    if (first_slice > last_slice) return {};
    const uint64_t count = uint64_t(int64_t(last_slice) - first_slice) + 1;
    return {1, count, count};
  }

  struct Stamp
  {
    const void *world{}, *owner{};
    glm::ivec3 target{}, publisher{};
    int face{};
    uint64_t epoch{}, target_id{}, peer_id{}, target_light{}, peer_coverage{};
    uint64_t desired{}, published{}, attempted_peer{}, attempted_coverage{}, attempted_light{};
    unsigned mask{}, attempted{};
    auto Fields() const
    {
      return std::tie(world, owner, target, publisher, face, epoch, target_id, peer_id,
                      target_light, peer_coverage, desired, published, attempted_peer,
                      attempted_coverage, attempted_light, mask, attempted);
    }
    bool operator==(const Stamp &other) const { return Fields() == other.Fields(); }
  };

  struct Frame
  {
    Stamp stamp;
    Bounds retained, drain, approach, callbacks;
    Result Total() const
    {
      return Join(Join(retained, drain), Join(approach, callbacks));
    }
  };

  // Charge the actual predecessor separately from the work that can be
  // admitted. A drain can duplicate one front during push-before-pop.
  template<class World>
  static std::optional<Frame> Read(World &world, glm::ivec3 target, int face,
                                    glm::ivec3 publisher, int budget,
                                    const Stamp *expected = nullptr)
  {
    const auto source = Owner::Read(world, target, face, publisher, budget);
    if (!source) return std::nullopt;
    const auto &v = *source;
    const auto peer = OffsetChunkForRepair(target, ChunkMeshFaceNeighborDelta(face));
    if (!peer || v.epoch == UINT64_MAX) return std::nullopt;
    const auto *chunk = world.GetBlockWorld().GetChunkManager().GetChunk(target);
    const auto &store = world.GetRenderDemandStore();
    const auto *demand = store.Find(target);
    const auto *neighbor = store.Find(*peer);
    const Stamp stamp{v.world, v.coordinator, target, publisher, face, v.epoch,
      v.target_incarnation, v.peer_incarnation, chunk ? chunk->GetLightFieldRevision() : 0,
      neighbor ? neighbor->published_coverage_gen : 0, v.desired, v.published,
      v.attempted_peer, v.attempted_coverage,
      demand ? demand->overlay_repair_target_light_rev[face] : 0, v.mask, v.attempted};
    if (expected && !(*expected == stamp)) return std::nullopt;

    // Old queue entries remain a cost even when the next tick resets them.
    const auto entries = v.retained.Entries();
    if (!entries) return std::nullopt;
    Bounds retained{*entries, *entries, 0, v.retained.dependencies, v.retained.stale};
    // Each pending-light call can issue three record operations. Each
    // dependency touches its target, already in the two-level face set.
    const uint64_t extra = v.drain.transient_fronts - v.drain.retained;
    const auto drain = Join(v.drain.touched, Bounds{extra + v.peer_light_notes,
        extra + v.peer_light_notes, v.peer_record_calls});
    // A neighbor may be a different XZ for each inspected section.
    const Bounds approach{v.scan_columns + v.scan_neighbors,
        v.scan_sections + v.scan_neighbors, v.scan_sections + v.scan_neighbors};
    // A callback pair can visit the publisher, four horizontal neighbors
    // and their six face inputs, plus the vertical pair and sea-band slices.
    // Charge both coalescing paths before any successful insertion.
    const auto halo = Spatial::FaceFront(publisher);
    const uint64_t additional = v.coalesce_calls + v.seam_sections + v.vertical;
    const auto callbacks = Join(Join(halo, halo),
        Bounds{additional, additional, additional, v.vertical, 0});
    if (!drain || !callbacks) return std::nullopt;
    Frame result{stamp, retained, *drain, approach, *callbacks};
    if (!result.Total()) return std::nullopt;
    return result;
  }
};
}
