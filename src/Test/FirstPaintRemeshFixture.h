#pragma once
#include "Test/AsyncFirstMeshLightFixture.h"

namespace cutum::first_paint_remesh_fixture
{
using Native = ColumnRecordNativeWriterProbe;
using Json = nlohmann::json;
struct Fixture
{
  Native::Fixture physical;
  glm::ivec3 coord{3, -3, 0};
  LightingMode mode{LightingMode::Flat};
  uint64_t predecessor_publication{}, predecessor_digest{}, incarnation{};
  bool synchronous{};
};
inline uint64_t Digest(Fixture &f)
{
  uint64_t hash = 14695981039346656037ull;
  const auto mix = [&](uint32_t bits)
  {
    for (unsigned n = 0; n < 4; ++n)
      hash = (hash ^ ((bits >> (n * 8)) & 255u)) * 1099511628211ull;
  };
  if (const auto *batches = f.physical.world.GetMeshService().GetCache().DebugGetChunkBatches(f.coord))
    for (const auto &batch : *batches)
    {
      mix(batch.blockId); mix(static_cast<uint32_t>(batch.vertices.size()));
      mix(static_cast<uint32_t>(batch.indices.size()));
      for (const auto &vertex : batch.vertices)
        for (float value : {vertex.px, vertex.py, vertex.pz, vertex.skyLight, vertex.blockLight, vertex.lightPreview})
        { uint32_t bits{}; std::memcpy(&bits, &value, sizeof(bits)); mix(bits); }
      for (auto index : batch.indices) mix(index);
    }
  return hash;
}
inline Json Jobs(Fixture &f)
{
  struct Recent { glm::ivec3 coord; Json rows = Json::array(); } recent{f.coord};
  UJobStageTrace::ForEachNewest(1024, [](const JobStageSpan &span, void *opaque)
  {
    auto &r = *static_cast<Recent *>(opaque);
    if (glm::ivec3(span.cx, span.cy, span.cz) != r.coord || r.rows.size() >= 16) return;
    r.rows.push_back({{"job", span.job_id}, {"stage", UJobStageTrace::StageName(span.stage)},
      {"reason", UJobStageTrace::TerminalReasonName(span.terminal_reason)},
      {"source_geom", span.source_geom_rev}, {"source_light", span.source_light_rev},
      {"desired_geom", span.desired_geom_rev}, {"published_geom", span.published_geom_rev}});
  }, &recent);
  return recent.rows;
}
inline Json Inspect(Fixture &f)
{
  auto &w = f.physical.world; auto &mesh = w.GetMeshService(); auto &cache = mesh.GetCache();
  const auto *chunk = w.GetBlockWorld().GetChunkManager().GetChunk(f.coord);
  const auto revs = cache.GetMeshPublishRevs(f.coord);
  const auto *demand = w.GetRenderDemandStore().Find(f.coord);
  return {{"publication", cache.GetPublishCount(f.coord)}, {"digest", Digest(f)},
    {"predecessor_retained", cache.GetPublishCount(f.coord) == f.predecessor_publication && Digest(f) == f.predecessor_digest},
    {"incarnation", chunk ? chunk->GetIncarnation() : 0}, {"world_epoch", cache.GetCaptureStore().WorldEpoch()},
    {"content_revision", chunk ? chunk->GetContentRevision() : 0}, {"field_light", chunk ? chunk->GetLightFieldRevision() : 0},
    {"current_geom", mesh.GetChunkMeshRevision(f.coord)}, {"published_geom", revs.geom_rev}, {"published_light", revs.light_rev},
    {"desired_geom", demand ? demand->desired_geom_rev : 0},
    {"demand_identity_current", demand && chunk && demand->world_epoch == cache.GetCaptureStore().WorldEpoch() && demand->incarnation == chunk->GetIncarnation()},
    {"baked_capture", cache.GetCaptureStore().LightInputsPolicy() == MeshLightInputs::Baked},
    {"actual_flat", w.GetLightingPipeline().GetMode() == LightingMode::Flat &&
      w.GetBlockWorld().GetLightingConfigurationIdentity() == static_cast<uint64_t>(LightingMode::Flat)},
    {"current", w.HasCurrentChunkSlicePublication(f.coord)}, {"inputs_current", cache.IsPublishedMeshCurrentForInputs(f.coord, w.GetBlockWorld())},
    {"settled", w.HasCurrentChunkSliceLightSettlement(f.coord)}, {"provisional", cache.HasProvisionalLightPreview(f.coord)},
    {"drawable", mesh.HasDrawableGreedyMesh(f.coord)}, {"has_lit_face", cache.ChunkHasLitDrawableFace(f.coord)},
    {"dirty", mesh.IsChunkMeshDirty(f.coord)}, {"inflight", mesh.HasInflightMeshBuild(f.coord)},
    {"completed", cache.GetMeshCompletedSize()}, {"jobs", Jobs(f)},
    {"data_preserved", w.GetBlockWorld().GetBlock(f.coord * 16 + glm::ivec3(0, 8, 8)) == 8}};
}
inline Json Pump(Fixture &f, uint64_t previous)
{
  const auto start = std::chrono::steady_clock::now(); size_t ticks = 0;
  auto &w = f.physical.world; auto &mesh = w.GetMeshService();
  while (ticks < 2048 && std::chrono::steady_clock::now() - start < std::chrono::seconds(5))
  {
    UFrameDeadline::Get().BeginFrame(50);
    mesh.RebuildDirtyChunksWithStats(w.GetBlockWorld(), w.GetBlockRegistry(), 4, 4, false, 0, 0.0, false);
    ++ticks;
    if (mesh.GetCache().GetPublishCount(f.coord) > previous) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  return {{"ticks", ticks}, {"actual", Inspect(f)}};
}
inline Json WaitBuilt(Fixture &f)
{
  const auto start = std::chrono::steady_clock::now(); auto &w = f.physical.world;
  for (size_t ticks = 0; ticks < 2048 && std::chrono::steady_clock::now() - start < std::chrono::seconds(5); ++ticks)
  {
    UFrameDeadline::Get().BeginFrame(50);
    w.GetMeshService().RebuildDirtyChunksWithStats(w.GetBlockWorld(), w.GetBlockRegistry(), 0, 4, false, 0, 0.0, false);
    const auto jobs = Jobs(f);
    for (const auto &job : jobs)
      if (job["stage"] == "built" && w.GetMeshService().GetCache().GetMeshCompletedSize() > 0)
        return job;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  throw std::runtime_error("actual target CPU worker Built within original finite bounds");
}
inline void Apply(Fixture &f)
{
  auto &w = f.physical.world; UFrameDeadline::Get().BeginFrame(50);
  w.GetMeshService().RebuildDirtyChunksWithStats(w.GetBlockWorld(), w.GetBlockRegistry(), 4, 0, false, 0, 0.0, false);
}
inline void Configure(Fixture &f, const std::string &kind, Json &out)
{
  Native::Require(kind == "flat-async" || kind == "full-async" || kind == "flat-stale" || kind == "flat-sync", "finite first-paint remesh case");
  f.mode = kind == "full-async" ? LightingMode::Full : LightingMode::Flat; f.synchronous = kind == "flat-sync";
  Native::Configure(f.physical, LightingMode::Flat);
  Native::Require(Native::Finish(f.physical)["complete"], "actual original baseline world publication");
  auto &w = f.physical.world; auto &mesh = w.GetMeshService(); auto &cache = mesh.GetCache();
  auto profile = w.GetProceduralSettings(); profile.MinHeight = -64; profile.MaxHeight = -17;
  w.SetProceduralSettings(profile, false);
  w.GetBlockWorld().SetVerticalProfile({-64, -17, -40});
  auto settings = cache.GetRenderSettings(); settings.Lighting = f.mode; settings.LightingModeExplicit = true;
  settings.AsyncMeshing = !f.synchronous; settings.GpuPackedMeshing = false; w.SetRenderSettings(settings);
  cache.SetRenderDistanceChunks(4); cache.SetMeshRebuildFocus(f.coord, 4);
  w.GetBlockWorld().SetBlock(f.coord * 16 + glm::ivec3(0, 8, 8), 8);
  if (f.synchronous) mesh.RebuildChunkImmediate(w.GetBlockWorld(), w.GetBlockRegistry(), f.coord);
  else { cache.MarkDirtyPriority(f.coord, MeshRevisionBumpReason::PriorityWorldCoreRepair); out["first_mesh"] = Pump(f, 0); }
  const auto first = Inspect(f); out["initial_publication"] = first;
  Native::Require(first["publication"].get<uint64_t>() > 0 && first["drawable"] && first["has_lit_face"] && first["field_light"] == 0 && !bool(first["settled"]), "actual lit predecessor from absent open-sky halo without calculated target field");
  f.incarnation = first["incarnation"].get<uint64_t>(); f.predecessor_publication = first["publication"].get<uint64_t>(); f.predecessor_digest = first["digest"].get<uint64_t>();
  for (int dy = -1; dy <= 1; ++dy) for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx)
  {
    if (dx == 0 && dy == 0 && dz == 0) continue;
    const auto pos = (f.coord + glm::ivec3(dx, dy, dz)) * 16 + glm::ivec3(8, 8, 8);
    w.GetBlockWorld().SetBlock(pos, 8); w.GetBlockWorld().SetBlock(pos, 0);
    const auto *neighbor = w.GetBlockWorld().GetChunkManager().GetChunk(f.coord + glm::ivec3(dx, dy, dz));
    Native::Require(neighbor && neighbor->IsAirOnly() && neighbor->GetLightFieldRevision() == 0, "actual streamed air neighbor with uncomputed zero field");
  }
  const auto before = Inspect(f); out["before_remesh"] = before;
  Native::Require(before["incarnation"] == f.incarnation && before["field_light"] == 0 && before["predecessor_retained"] && before["data_preserved"] && before["baked_capture"] && !bool(before["settled"]), "same actual section/data/predecessor before current halo remesh");
  cache.MarkDirtyPriority(f.coord, MeshRevisionBumpReason::PriorityWorldCoreRepair);
}
inline void Calculate(Fixture &f)
{
  auto &w = f.physical.world; const auto catalog = w.GetBlockRegistry().GetDefinitionsCatalogSnapshot();
  RelightJobSpec spec; spec.min_world_y = -48; spec.max_world_y = -33;
  auto snapshot = UChunkRelightSnapshot::CaptureSections(w.GetBlockWorld(), spec, {f.coord}); snapshot.SetInputCatalog(catalog);
  const auto result = snapshot.Compute(w.GetBlockRegistry());
  Native::Require(result.inputs_complete && result.chunks.size() == 1, "actual complete Full target light calculation");
  InstallComputedLight(w.GetBlockWorld(), result.chunks.front(), true, true);
  Native::Require(w.GetBlockWorld().RecordLightCalculation(result, catalog) == 1, "actual Full calculation certificate");
  w.NoteChunkSliceLightCalculationSettled(f.coord);
  Native::Require(w.HasCurrentChunkSliceLightSettlement(f.coord), "actual current Full settlement");
  w.GetMeshService().GetCache().MarkDirtyPriority(f.coord, MeshRevisionBumpReason::PriorityWorldCoreRepair);
}
inline Json Run(const std::string &kind)
{
  Json out = {{"schema", "first-paint-current-remesh.v1"}, {"status", "FAIL"}, {"case", kind}, {"B03_complete", false}};
  try
  {
    Native::Deadline deadline; Fixture f; Configure(f, kind, out); auto &w = f.physical.world; auto &mesh = w.GetMeshService();
    if (f.synchronous) mesh.RebuildChunkImmediate(w.GetBlockWorld(), w.GetBlockRegistry(), f.coord);
    else
    {
      out["built_candidate"] = WaitBuilt(f); out["before_delivery"] = Inspect(f);
      Native::Require(out["built_candidate"]["source_geom"] == out["before_delivery"]["current_geom"] && out["built_candidate"]["source_light"] == 0, "actual current CPU candidate before delivery");
      if (kind == "flat-stale")
      {
        w.GetBlockWorld().SetBlock(f.coord * 16 + glm::ivec3(9, 8, 8), 8);
        mesh.GetCache().MarkDirtyPriority(f.coord, MeshRevisionBumpReason::PriorityWorldCoreRepair);
      }
      Apply(f);
    }
    out["after_delivery"] = Inspect(f); const auto after = out["after_delivery"];
    if (kind == "full-async" || kind == "flat-stale")
    {
      Native::Require(after["predecessor_retained"] && after["data_preserved"] && after["incarnation"] == f.incarnation && !bool(after["current"]), "actual uncomputed Full or stale Flat retains immutable predecessor");
      out["rejection_control_passed"] = true;
      if (kind == "full-async") Calculate(f);
      out["successor"] = Pump(f, f.predecessor_publication);
    }
    const auto final = Inspect(f); out["final"] = final;
    Native::Require(final["publication"].get<uint64_t>() > f.predecessor_publication && final["current"] && final["inputs_current"] && final["drawable"] && final["data_preserved"] && final["incarnation"] == f.incarnation, "actual current remesh publication completes with original data/incarnation");
    if (f.mode == LightingMode::Flat)
      Native::Require(final["actual_flat"] && final["field_light"] == 0 && !bool(final["settled"]) && !bool(final["provisional"]), "Flat current geometry does not require fabricated Full settlement");
    else Native::Require(!bool(final["actual_flat"]) && final["settled"] && !bool(final["provisional"]), "Full successor uses actual calculated settlement");
    const auto &caps = GetActiveRenderBackendCaps(); out["gl"] = {{"probed", caps.ProbeCompleted}, {"version", caps.GlVersion}, {"renderer", caps.GlRenderer}};
    out["status"] = "PASS_FOCUSED_FIRST_PAINT_REMESH_REQUIRES_NATIVE53_AND_FULL_B03";
  }
  catch (const std::exception &error) { out["exception"] = error.what(); }
  return out;
}
}
