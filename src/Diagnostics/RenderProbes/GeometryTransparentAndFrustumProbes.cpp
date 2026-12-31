#include "Render/Diagnostics/GeometryForensicProbes.h"
#include "Blocks/BlockRegistry.h"
#include "Render/Camera/Frustum.h"
#include "Render/Engine/EnvironmentLight.h"
#include "Render/Engine/FluidSurfaceMap.h"
#include "Render/Engine/FluidUnderwaterFogLogic.h"
#include "Render/Engine/FramebufferSurfaceCell.h"
#include "Render/Engine/GeometryEngine.h"
#include "Render/Engine/MdiVertexPoolStore.h"
#include "Render/Engine/RgbReferenceMaterialCapture.h"
#include "Render/Engine/UnderwaterFogPass.h"
#include "Render/Lighting/BoundSectionLightProbe.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Mesh/GreedyMeshVertex.h"
#include "Render/Mesh/PackedDrawRange.h"
#include "Render/Mesh/PackedQuadGeometry.h"
#include "Render/Textures/TextureCube.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/World.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Lighting/IULightingPipeline.h"
#include "World/Lighting/LightUtil.h"
#include "World/Math/ChunkMeshFace.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Raycast/BlockRaycast.h"
#include "World/Streaming/ChunkRenderDemand.h"
#include "World/Streaming/ColumnFlowExecutor.h"
#include "World/Streaming/VisualObligationPolicy.h"
#include "World/View/DistanceFog.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <glm/gtc/matrix_transform.hpp>
#include <limits>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum::render_diagnostics
{

namespace
{
float EnvironmentSkyLightScale(const UWorld::EnvironmentState &env)
{
  return SkyLightScaleFromWeather(env.WeatherSkyAttenuation,
                                  env.PrecipitationIntensity);
}
} // namespace
void CaptureTransparentPixelProbe(
    UWorld &world, const UUnderwaterFogPass &fog_pass,
    const UFluidSurfaceMap &fluid_map, const UChunkMeshCache &cache,
    const std::vector<GreedyBatchRef> &opaque_refs,
    const std::vector<GreedyBatchRef> &transparent_refs,
    const std::vector<GreedyBatchRef> &ready_transparent_refs,
    const GreedyGpuPassCache &mdi_opaque_pass,
    const GreedyGpuPassCache &mdi_cutout_pass,
    const GreedyGpuPassCache &mdi_transparent_pass,
    const std::map<size_t, UTextureCube> &textures,
    const glm::mat4 &view_projection, const glm::mat4 &view,
    const glm::mat4 &projection, const glm::vec3 &camera_position,
    uint64_t frame_epoch, const OpaquePixelProbeCapture &opaque_capture,
    const std::vector<PackedOpaqueDrawTrace> &packed_draw_trace)
{
  CaptureRgbReferenceMaterials(world.GetBlockRegistry(), world.GetWorldFolderPath(), textures, frame_epoch);
  const bool marker_mode =
      DebugTransparentFragmentMarkerEnabled(camera_position);

  GLint viewport[4] = {0, 0, 0, 0};
  glGetIntegerv(GL_VIEWPORT, viewport);
  const int width = viewport[2];
  const int height = viewport[3];
  if (width <= 0 || height <= 0)
  {
    return;
  }
  const int rows =
      opaque_capture.rows > 0 ? opaque_capture.rows : PixelProbeRows();
  const bool screen_ray_aligned_rows = opaque_capture.screen_ray_aligned_rows;

  // Match the opaque-depth probe's active scanlines across the view.
  std::vector<GLubyte> pixels(static_cast<size_t>(width) * rows * 4u);
  std::vector<GLubyte> stencil_values(static_cast<size_t>(width) * rows, 255u);
  for (int row = 0; row < rows; ++row)
  {
    const int local_y =
        PixelProbeSampleY(row, height, rows, screen_ray_aligned_rows);
    glReadPixels(viewport[0], viewport[1] + local_y, width, 1, GL_RGBA,
                 GL_UNSIGNED_BYTE,
                 pixels.data() + static_cast<size_t>(row) * width * 4u);
    glReadPixels(viewport[0], viewport[1] + local_y, width, 1, GL_STENCIL_INDEX,
                 GL_UNSIGNED_BYTE,
                 stencil_values.data() + static_cast<size_t>(row) * width);
  }
  if (auto *paint = full_transparent_field::Active; paint && !paint->Logged &&
      rows == 1 && PixelProbeColumns() == 1 && paint->ProbeId == opaque_capture.probe_id &&
      paint->Viewport == glm::ivec4(viewport[0],viewport[1],width,height))
  {
    const int center = PixelProbeSampleX(0, width);
    FinishFullTransparentField(world, *paint, opaque_capture, pixels.data()+4*center,
                               stencil_values[center]);
  }
  ScreenRayTransform ray_transform{};
  if (!BuildScreenRayTransform(view, projection, ray_transform))
  {
    return;
  }
  // An isolated cave can have a local water surface below the ocean.
  // Only steer the diagnostic ray. Do not substitute a nominal height
  // when the requested liquid interval is absent.
  static const float probe_layer = ReadPixelProbeEnvFloat(
      "CUBA_VISUAL_BLACK_TRACE_WATER_LAYER", std::numeric_limits<float>::quiet_NaN());
  float probe_plane_y = static_cast<float>(world.GetProceduralSettings().SeaLevel) + 0.5f;
  if (std::isfinite(probe_layer))
  {
    probe_plane_y = std::numeric_limits<float>::quiet_NaN();
    const auto &profile = world.GetBlockWorld().GetVerticalProfile();
    if (probe_layer >= profile.MinY && probe_layer <= profile.MaxY)
    {
      const auto column = world.FindFluidColumnSurface(
          glm::vec3(camera_position.x, probe_layer, camera_position.z));
      if (column.valid)
        probe_plane_y = column.surfaceY;
    }
  }
  const glm::ivec3 focus_chunk =
      UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());
  const auto &voxel_chunks = world.GetBlockWorld().GetChunkManager();
  // This is an opt-in forensic probe. Limit GPU payload readbacks to three
  // unique ray-mapped fluid chunks per capture; selection is based on CPU fluid
  // surface geometry, not framebuffer color. The explicit checked bit is
  // required because zero MDI fields on an unselected row mean "not sampled",
  // not "no command".
  std::unordered_set<glm::ivec3, IVec3Hash> payload_checked_chunks;
  payload_checked_chunks.reserve(12);
  std::unordered_set<glm::ivec3, IVec3Hash> opaque_ref_chunks;
  std::unordered_set<glm::ivec3, IVec3Hash> transparent_ref_chunks;
  std::unordered_set<glm::ivec3, IVec3Hash> packed_opaque_chunks;
  std::unordered_set<glm::ivec3, IVec3Hash> packed_transparent_chunks;
  opaque_ref_chunks.reserve(opaque_refs.size());
  transparent_ref_chunks.reserve(transparent_refs.size());
  for (const GreedyBatchRef &ref : opaque_refs)
  {
    opaque_ref_chunks.insert(ref.chunkCoord);
  }
  for (const GreedyBatchRef &ref : transparent_refs)
  {
    transparent_ref_chunks.insert(ref.chunkCoord);
  }
  for (const GpuPackedChunkRef &ref : cache.GetGpuPackedOpaqueRefs())
  {
    packed_opaque_chunks.insert(ref.chunkCoord);
  }
  for (const GpuPackedChunkRef &ref : cache.GetGpuPackedTransparentRefs())
  {
    packed_transparent_chunks.insert(ref.chunkCoord);
  }

  struct PackedLightPayload
  {
    struct Quad
    {
      PackedQuad value;
      BlockId material;
      std::shared_ptr<const BoundSectionLightCapture> bound_light;
    };
    std::vector<Quad> quads;
    bool readable{false};
  };
  std::unordered_map<glm::ivec3, PackedLightPayload, IVec3Hash>
      packed_light_payloads;
  constexpr size_t kMaxPackedLightReadbackChunks = 16;
  const auto packed_light_payload =
      [&](glm::ivec3 coord) -> const PackedLightPayload *
  {
    if (const auto found = packed_light_payloads.find(coord);
        found != packed_light_payloads.end())
      return &found->second;
    if (packed_light_payloads.size() >= kMaxPackedLightReadbackChunks)
      return nullptr;
    auto &out = packed_light_payloads[coord];
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
    const auto *pipeline = cache.GetGpuMeshPipeline();
    const auto *slot =
        pipeline ? pipeline->GetAllocator().GetSlot(coord) : nullptr;
    const auto trace =
        std::find_if(packed_draw_trace.begin(), packed_draw_trace.end(),
                     [&](const auto &t) { return t.coord == coord; });
    if (!slot || trace == packed_draw_trace.end() || !trace->slice_ready ||
        trace->drawn_ranges.empty() ||
        slot->QuadCount > UGpuMeshSlotAllocator::kMaxQuadsPerSlot)
      return &out;
    GLint previous = 0;
    glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &previous);
    bool valid = true;
    size_t total = 0;
    for (const auto &range : trace->drawn_ranges)
    {
      const uint64_t slot_end =
          static_cast<uint64_t>(slot->OffsetQuads) + slot->QuadCount;
      if (!range.quad_buffer || range.slot_generation != slot->generation ||
          range.first_quad < slot->OffsetQuads || range.first_quad > slot_end ||
          range.quad_count > slot_end - range.first_quad ||
          total + range.quad_count > UGpuMeshSlotAllocator::kMaxQuadsPerSlot)
      {
        valid = false;
        break;
      }
      glBindBuffer(GL_COPY_READ_BUFFER, range.quad_buffer);
      GLint64 bytes = 0;
      glGetBufferParameteri64v(GL_COPY_READ_BUFFER, GL_BUFFER_SIZE, &bytes);
      const uint64_t offset = range.first_quad * sizeof(PackedQuad);
      const uint64_t count =
          static_cast<uint64_t>(range.quad_count) * sizeof(PackedQuad);
      if (bytes < 0 || offset > static_cast<uint64_t>(bytes) ||
          count > static_cast<uint64_t>(bytes) - offset)
      {
        valid = false;
        break;
      }
      std::vector<PackedQuad> data(range.quad_count);
      glGetBufferSubData(GL_COPY_READ_BUFFER, static_cast<GLintptr>(offset),
                         static_cast<GLsizeiptr>(count), data.data());
      for (const auto &q : data)
        out.quads.push_back(
            {q, static_cast<BlockId>(range.material_id), range.bound_light});
      total += range.quad_count;
    }
    glBindBuffer(GL_COPY_READ_BUFFER, static_cast<GLuint>(previous));
    out.readable = valid && total > 0;
    if (!out.readable)
      out.quads.clear();
#else
    (void)coord;
#endif
    return &out;
  };

  struct PackedSurfaceSource
  {
    GreedyVertexLightMatch match;
    const PackedLightPayload *payload{nullptr};
  };
  const auto packed_surface_source =
      [&](glm::ivec3 coord, glm::vec3 surface, glm::vec3 ray_origin,
          glm::vec3 ray_direction, bool require_ray_hit)
  {
    PackedSurfaceSource source;
    if (!packed_opaque_chunks.count(coord))
      return source;
    source.payload = packed_light_payload(coord);
    const auto *payload = source.payload;
    if (!payload || !payload->readable)
      return source;
    for (const auto &[q, material, bound_light] : payload->quads)
    {
      std::array<glm::vec3, 4> corners;
      if (!DecodePackedQuadCorners(q, coord * CHUNK_SIZE, corners))
        continue;
      for (const auto tri :
           {std::array<int, 3>{0, 1, 2}, std::array<int, 3>{0, 2, 3}})
      {
        glm::vec3 ray_hit_point{};
        if (require_ray_hit)
        {
          RayTriangleHit hit;
          if (!IntersectRayTriangle(ray_origin, ray_direction, corners[tri[0]],
                                    corners[tri[1]], corners[tri[2]], hit))
            continue;
          ray_hit_point = ray_origin + ray_direction * hit.distance;
          const auto delta = ray_hit_point - surface;
          const auto normal = glm::vec3(GreedyFaceNormal(q.Face()));
          if (glm::length(delta) > kOpaqueVertexLightMatchDistance ||
              std::abs(glm::dot(delta, normal)) > 0.002f)
            continue;
        }
        const auto point = ClosestPointOnTriangle(
            surface, corners[tri[0]], corners[tri[1]], corners[tri[2]]);
        const float distance = glm::length(surface - point.point);
        if (!std::isfinite(distance) || distance >= source.match.distance)
          continue;
        source.match.distance = distance;
        source.match.surface = require_ray_hit ? ray_hit_point : point.point;
        source.match.sky = q.SkyLight() / 15.0f;
        source.match.block = q.BlockLight() / 15.0f;
        source.match.preview =
            (q.word1 & kPackedQuadFlagLightPreview) ? 1.0f : 0.0f;
        source.match.face_index = q.Face();
        source.match.block_id = material;
        source.match.bound_light = bound_light;
        source.match.valid = distance <= kOpaqueVertexLightMatchDistance;
      }
    }
    return source;
  };

  struct CpuSurfaceSource
  {
    uint8_t stages{};
    uint16_t depth_steps{65535};
    GreedyVertexLightMatch match;
    uint32_t index_count{0};
  };
  const auto cpu_surface_source =
      [&](glm::ivec3 coord, glm::vec3 surface, glm::vec3 ray_origin,
          glm::vec3 ray_direction, bool require_drawn_ray_hit, float sampled_depth)
  {
    CpuSurfaceSource source;
    if (opaque_capture.light_cap_reached)
      source.stages |= 128;
    const auto collect = [&](const std::vector<GreedyBatchRef> &refs)
    {
      for (const auto &ref : refs)
      {
        if (ref.chunkCoord != coord)
          continue;
        const auto *batch = cache.TryGetGreedyBatch(ref);
        if (!batch)
          continue;
        source.stages |= 1;
        const auto captured = detail::CallingRenderThreadState().CpuWitnesses().find(
            {coord.x, coord.y, coord.z, ref.batchIndex, batch->blockId});
        const auto bound =
            captured != detail::CallingRenderThreadState().CpuWitnesses().end() &&
                    captured->second.first == batch->renderLightBinding
                ? captured->second.second
                : nullptr;
        if (captured != detail::CallingRenderThreadState().CpuWitnesses().end())
          source.stages |= 2;
        if (bound)
          source.stages |= 4;
        // Recovery needs an actual same-frame submitted draw, not merely a
        // resident CPU batch near a voxel guessed from framebuffer depth.
        if (require_drawn_ray_hit &&
            (!bound || !bound->captured || !bound->valid ||
             !bound->cpu_matches || bound->frame_epoch != frame_epoch ||
             bound->world_epoch != cache.GetCaptureStore().WorldEpoch()))
          continue;
        source.stages |= 8;
        source.index_count += static_cast<uint32_t>(batch->indices.size());
        for (size_t i = 0; i + 2 < batch->indices.size(); i += 3)
        {
          const auto ia = batch->indices[i], ib = batch->indices[i + 1],
                     ic = batch->indices[i + 2];
          if (ia >= batch->vertices.size() || ib >= batch->vertices.size() ||
              ic >= batch->vertices.size())
            continue;
          const auto &a = batch->vertices[ia], &b = batch->vertices[ib],
                     &c = batch->vertices[ic];
          glm::vec3 ray_point{};
          if (require_drawn_ray_hit)
          {
            RayTriangleHit hit;
            if (!IntersectRayTriangle(ray_origin, ray_direction,
                                      {a.px, a.py, a.pz}, {b.px, b.py, b.pz},
                                      {c.px, c.py, c.pz}, hit))
              continue;
            ray_point = ray_origin + ray_direction * hit.distance;
            const auto normal = glm::vec3(
                GreedyFaceNormal(static_cast<int>(a.faceIndex + .5f)));
            source.stages |= 16;
            if (glm::length(ray_point - surface) > kOpaqueVertexLightMatchDistance)
              continue;
            source.stages |= 32;
            // Diagnostic only. Project the actual intersection back through
            // the draw matrix, independently of the face-plane acceptance.
            const auto clip = view_projection * glm::vec4(ray_point, 1.f);
            if (clip.w > 0.f)
            {
              const double z = .5 * (double(clip.z) / clip.w + 1.);
              const double steps = std::abs(z - sampled_depth) * 16777215.;
              if (steps < 65534.5)
                source.depth_steps = std::min(source.depth_steps,
                    static_cast<uint16_t>(steps + .5));
            }
            if (std::abs(glm::dot(ray_point - surface, normal)) > .002f)
              continue;
            source.stages |= 64;
          }
          const auto previous = source.match.distance;
          ConsiderGreedyVertexLightTriangle(surface, *batch, a, b, c,
                                            source.match);
          if (source.match.distance < previous)
          {
            source.match.primitive = i/3;
            source.match.indices = {ia,ib,ic};
            source.match.points = {{{a.px,a.py,a.pz},{b.px,b.py,b.pz},{c.px,c.py,c.pz}}};
            source.match.bound_light = bound;
            if (require_drawn_ray_hit)
              source.match.surface = ray_point;
          }
        }
      }
    };
    collect(opaque_refs);
    collect(transparent_refs);
    return source;
  };
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  std::ofstream ownerLog;
  if (opaque_capture.fragments)
    if (const auto *path = std::getenv("CUBA_QHD_OWNER_LOG"))
      ownerLog.open(path,std::ios::app);
#endif

  for (int row = 0; row < rows; ++row)
  {
    const int local_y =
        PixelProbeSampleY(row, height, rows, screen_ray_aligned_rows);
    const int columns = PixelProbeColumns();
    for (int column = 0; column < columns; ++column)
    {
      const int local_x = PixelProbeSampleX(column, width);
      const size_t pixel_offset =
          (static_cast<size_t>(row) * static_cast<size_t>(width) +
           static_cast<size_t>(local_x)) *
          4u;
      const uint32_t red = pixels[pixel_offset + 0];
      const uint32_t green = pixels[pixel_offset + 1];
      const uint32_t blue = pixels[pixel_offset + 2];
      const uint32_t alpha = pixels[pixel_offset + 3];

      VisualBlackTraceRecord record{};
      record.sample_kind = 9;
      record.renderer_pixel_opaque_bound_field.requested =
          BoundSectionLightProbeRequested();
      record.frame_epoch = frame_epoch;
      record.renderer_pixel_sample_time_ms = VisualObligationNowMs();
      record.renderer_pixel_sample_steady_ms =
          std::chrono::duration<double, std::milli>(
              std::chrono::steady_clock::now().time_since_epoch())
              .count();
      record.renderer_pixel_probe_id = opaque_capture.probe_id;
      record.renderer_pixel_probe_trigger_flags = opaque_capture.trigger_flags;
      record.renderer_pixel_probe_event_frame_epoch =
          opaque_capture.visual_hole_event_frame_epoch;
      record.renderer_pixel_x = viewport[0] + local_x;
      record.renderer_pixel_y = viewport[1] + local_y;
      record.renderer_pixel_rgba =
          (red << 24u) | (green << 16u) | (blue << 8u) | alpha;
      const size_t sample = static_cast<size_t>(row * columns + column);
      record.renderer_pixel_pretransparent_rgba = opaque_capture.rgba[sample];
      record.renderer_pixel_pretransparent_depth = opaque_capture.depth[sample];
      record.renderer_pixel_stencil_index =
          stencil_values[static_cast<size_t>(row) * static_cast<size_t>(width) +
                         static_cast<size_t>(local_x)];
      const bool center_marker_visible =
          red >= 240u && green <= 15u && blue >= 240u && alpha >= 240u;
      // 2 is an internal sentinel for the normal-color sample: zero and one
      // retain their meaning as marker miss/hit when diagnostic mode is on.
      record.renderer_pixel_marker_visible =
          marker_mode ? (center_marker_visible ? 1u : 0u) : 2u;

      uint32_t tile_marker_pixels = 0;
      uint32_t tile_pixel_count = 0;
      const size_t scanline_offset =
          static_cast<size_t>(row) * static_cast<size_t>(width) * 4u;
      const int x0 =
          PixelProbeCenterSampleEnabled() ? local_x : column * width / columns;
      const int x1 = PixelProbeCenterSampleEnabled()
                         ? local_x + 1
                         : (column + 1) * width / columns;
      for (int px = x0; px < x1; ++px)
      {
        const size_t offset = scanline_offset + static_cast<size_t>(px) * 4u;
        const uint8_t pr = pixels[offset + 0];
        const uint8_t pg = pixels[offset + 1];
        const uint8_t pb = pixels[offset + 2];
        const uint8_t pa = pixels[offset + 3];
        if (pr >= 240u && pg <= 15u && pb >= 240u && pa >= 240u)
        {
          ++tile_marker_pixels;
        }
        ++tile_pixel_count;
      }
      const float tile_coverage = tile_pixel_count > 0
                                      ? static_cast<float>(tile_marker_pixels) /
                                            static_cast<float>(tile_pixel_count)
                                      : 0.0f;
      const uint8_t coverage7 = static_cast<uint8_t>(
          std::lround(std::clamp(tile_coverage, 0.0f, 1.0f) * 127.0f));
      record.camera_x = static_cast<int32_t>(std::floor(camera_position.x));
      record.camera_y = static_cast<int32_t>(std::floor(camera_position.y));
      record.camera_z = static_cast<int32_t>(std::floor(camera_position.z));
      record.focus_cx = focus_chunk.x;
      record.focus_cz = focus_chunk.z;
      const UWorld::EnvironmentState &shader_env = world.GetEnvironmentState();
      const UWorld::LightingSettings &shader_lighting =
          world.GetLightingSettings();
      record.renderer_pixel_shader_min_ambient = shader_lighting.MinAmbient;
      record.renderer_pixel_shader_day_factor = shader_env.DayNightFactor;
      record.renderer_pixel_shader_night_factor = shader_env.MoonNightFactor;
      record.renderer_pixel_shader_sky_scale =
          EnvironmentSkyLightScale(shader_env);
      record.renderer_pixel_shader_precipitation =
          shader_env.PrecipitationIntensity;
      record.renderer_pixel_shader_wetness = shader_env.SurfaceWetness;
      record.renderer_pixel_shader_light_debug_mode = shader_lighting.DebugMode;
      const glm::vec3 &pixel_fog_color = fog_pass.GetFogColor();
      record.renderer_pixel_fog_state_valid = 1;
      record.renderer_pixel_fog_enabled =
          fog_pass.GetFogEnabled() > 0.5f ? 1u : 0u;
      record.renderer_pixel_air_fog_enabled =
          fog_pass.GetAirFogEnabled() > 0.5f ? 1u : 0u;
      record.renderer_pixel_fog_horizontal =
          fog_pass.GetFogHorizontal() > 0.5f ? 1u : 0u;
      record.renderer_pixel_underwater_fog_enabled =
          fog_pass.GetUnderwaterFogEnabled() > 0.5f ? 1u : 0u;
      record.renderer_pixel_underwater_fog_submerged =
          fog_pass.GetUnderwaterFogSubmerged() > 0.5f ? 1u : 0u;

      record.renderer_pixel_camera_pos_x = camera_position.x;
      record.renderer_pixel_camera_pos_y = camera_position.y;
      record.renderer_pixel_camera_pos_z = camera_position.z;
      record.renderer_pixel_fog_start = fog_pass.GetFogStart();
      record.renderer_pixel_fog_end = fog_pass.GetFogEnd();
      record.renderer_pixel_fog_min_blend = fog_pass.GetFogMinBlend();
      record.renderer_pixel_fog_density = fog_pass.GetFogDensity();
      record.renderer_pixel_fog_env_multiplier =
          shader_env.WeatherFogMultiplier;
      record.renderer_pixel_fog_color_r = pixel_fog_color.r;
      record.renderer_pixel_fog_color_g = pixel_fog_color.g;
      record.renderer_pixel_fog_color_b = pixel_fog_color.b;
      const glm::vec3 &pixel_fog_target_color = fog_pass.GetTargetFogColor();
      record.renderer_pixel_fog_target_color_r = pixel_fog_target_color.r;
      record.renderer_pixel_fog_target_color_g = pixel_fog_target_color.g;
      record.renderer_pixel_fog_target_color_b = pixel_fog_target_color.b;
      record.renderer_pixel_underwater_fog_start =
          fog_pass.GetUnderwaterFogStart();
      record.renderer_pixel_underwater_fog_end = fog_pass.GetUnderwaterFogEnd();
      record.renderer_pixel_underwater_fog_min_blend =
          fog_pass.GetUnderwaterFogMinBlend();

      const float ndc_x = (static_cast<float>(local_x) + 0.5f) /
                              static_cast<float>(width) * 2.0f -
                          1.0f;
      const float ndc_y = (static_cast<float>(local_y) + 0.5f) /
                              static_cast<float>(height) * 2.0f -
                          1.0f;
      CameraSpaceRay camera_ray{};
      if (!ScreenNdcToCameraSpaceRay(ray_transform, ndc_x, ndc_y, camera_ray))
      {
        continue;
      }
      const glm::vec3 voxel_ray_origin = camera_ray.origin;
      const glm::vec3 voxel_ray_direction = camera_ray.direction;
      record.renderer_pixel_ray_origin_x = voxel_ray_origin.x;
      record.renderer_pixel_ray_origin_y = voxel_ray_origin.y;
      record.renderer_pixel_ray_origin_z = voxel_ray_origin.z;
      record.renderer_pixel_ray_direction_x = voxel_ray_direction.x;
      record.renderer_pixel_ray_direction_y = voxel_ray_direction.y;
      record.renderer_pixel_ray_direction_z = voxel_ray_direction.z;
      const float voxel_ray_near_distance = camera_ray.near_distance;
      const float opaque_depth = opaque_capture.depth[sample];
      float opaque_hit_distance = -1.0f;
      if (std::isfinite(opaque_depth) && opaque_depth >= 0.0f &&
          opaque_depth < 0.999999f)
      {
        glm::vec3 opaque_view_point{};
        glm::vec3 opaque_point{};
        if (ScreenNdcDepthToCameraSpacePoint(ray_transform, ndc_x, ndc_y,
                                             opaque_depth, opaque_view_point,
                                             opaque_point))
        {
          opaque_hit_distance =
              camera_ray.perspective
                  ? glm::length(opaque_view_point)
                  : glm::dot(opaque_view_point - camera_ray.view_near,
                             camera_ray.view_direction);
          record.renderer_pixel_opaque_hit_distance = opaque_hit_distance;
          const auto opaque_cells = FramebufferSurfaceCandidateCells(
              opaque_point, voxel_ray_direction);
          glm::ivec3 opaque_chunk =
              UChunkManager::WorldToChunk(opaque_cells.cells[0]);
          auto packed_source = packed_surface_source(
              opaque_chunk, opaque_point, voxel_ray_origin, voxel_ray_direction,
              false);
          const auto primary_cpu = cpu_surface_source(
              opaque_chunk, opaque_point, voxel_ray_origin, voxel_ray_direction,
              BoundSectionLightProbeRequested(), opaque_depth);
          record.renderer_pixel_primary_stages = primary_cpu.stages;
          record.renderer_pixel_primary_depth_steps = primary_cpu.depth_steps;
          std::optional<CpuSurfaceSource> recovered_cpu;
          size_t tried_count = 1;
          // Recover a missing packed source or a primary CPU source whose
          // nearby triangle is not hit by the original ray. Ownership needs
          // an actual same-frame drawn triangle
          // intersected by the original ray, not a voxel/material guess.
          if (!packed_source.match.valid && !primary_cpu.match.valid)
          {
            PackedSurfaceSource recovered;
            std::optional<CpuSurfaceSource> cpu;
            const auto recovery = RecoverFramebufferSurfaceSource(
                opaque_cells,
                [&](glm::ivec3 candidate)
                {
                  auto alternative = packed_surface_source(
                      candidate, opaque_point, voxel_ray_origin,
                      voxel_ray_direction, true);
                  auto vertices = cpu_surface_source(candidate, opaque_point,
                                                     voxel_ray_origin,
                                                     voxel_ray_direction, true, opaque_depth);
                  const size_t matches = size_t(alternative.match.valid) +
                                         size_t(vertices.match.valid);
                  if (matches)
                  {
                    recovered = std::move(alternative);
                    cpu = vertices.match.valid
                              ? std::make_optional(std::move(vertices))
                              : std::nullopt;
                  }
                  return matches;
                });
            tried_count = recovery.tried;
            record.renderer_pixel_opaque_source_neighbor_matches =
                static_cast<uint8_t>(recovery.matches);
            // Multiple plausible owners are not a certificate of this pixel.
            if (recovery.Unique())
            {
              packed_source = std::move(recovered);
              recovered_cpu = std::move(cpu);
              opaque_chunk = recovery.coord;
              record.renderer_pixel_opaque_source_neighbor_recovered = 1;
            }
          }
          record.renderer_pixel_opaque_source_candidate_chunks =
              static_cast<uint8_t>(tried_count);
          record.renderer_pixel_opaque_surface_valid = 1;
          record.renderer_pixel_opaque_surface_x = opaque_point.x;
          record.renderer_pixel_opaque_surface_y = opaque_point.y;
          record.renderer_pixel_opaque_surface_z = opaque_point.z;
          record.renderer_pixel_opaque_chunk_x = opaque_chunk.x;
          record.renderer_pixel_opaque_chunk_y = opaque_chunk.y;
          record.renderer_pixel_opaque_chunk_z = opaque_chunk.z;
          record.renderer_pixel_opaque_ref_flags =
              (opaque_ref_chunks.count(opaque_chunk) != 0 ? 1u << 0 : 0u) |
              (transparent_ref_chunks.count(opaque_chunk) != 0 ? 1u << 1 : 0u) |
              (packed_opaque_chunks.count(opaque_chunk) != 0 ? 1u << 2 : 0u) |
              (packed_transparent_chunks.count(opaque_chunk) != 0 ? 1u << 3
                                                                  : 0u);
          record.renderer_pixel_opaque_drawable =
              cache.HasDrawableGreedyMesh(opaque_chunk) ? 1u : 0u;
          record.renderer_pixel_opaque_draw_ready =
              world.IsChunkSliceRenderReady(opaque_chunk) ? 1u : 0u;
          record.renderer_pixel_opaque_live_gpu =
              cache.HasLiveGpuDraw(opaque_chunk) ? 1u : 0u;
          record.renderer_pixel_opaque_stale_light_remesh_pending =
              cache.HasPendingStaleLightRemesh(opaque_chunk) ? 1u : 0u;
          record.renderer_pixel_opaque_mesh_revision =
              cache.GetChunkMeshRevision(opaque_chunk);
          const MeshPublishRevs opaque_published =
              cache.GetMeshPublishRevs(opaque_chunk);
          record.renderer_pixel_opaque_published_geom_rev =
              opaque_published.geom_rev;
          record.renderer_pixel_opaque_published_light_rev =
              opaque_published.light_rev;
          record.renderer_pixel_opaque_meshed_light_rev =
              cache.GetMeshedLightRevision(opaque_chunk);
          record.renderer_pixel_opaque_preview_shader_override =
              world.ShouldDrawProvisionalLightPreview(opaque_chunk) ? 1u : 0u;
          if (const UChunk *opaque_chunk_data =
                  world.GetBlockWorld().GetChunkManager().GetChunk(
                      opaque_chunk))
          {
            record.renderer_pixel_opaque_incarnation =
                opaque_chunk_data->GetIncarnation();
            record.renderer_pixel_opaque_chunk_nonair =
                opaque_chunk_data->GetNonAirCount();
            record.renderer_pixel_opaque_chunk_content_revision =
                opaque_chunk_data->GetContentRevision();
            record.renderer_pixel_opaque_field_light_rev =
                opaque_chunk_data->GetLightFieldRevision();
            record.renderer_pixel_opaque_field_incarnation =
                opaque_chunk_data->GetSectionLightField().GetIncarnation();
          }

          const auto cpu_source = recovered_cpu ? *recovered_cpu : primary_cpu;
          auto opaque_vertex_light = cpu_source.match;
          record.renderer_pixel_opaque_source_index_count =
              cpu_source.index_count;
          if (opaque_vertex_light.valid)
            record.renderer_pixel_opaque_light_source_kind = 1;
          if (packed_opaque_chunks.count(opaque_chunk))
          {
            opaque_vertex_light = {};
            record.renderer_pixel_opaque_light_source_kind = 0;
            if (const auto *payload = packed_source.payload;
                payload && payload->readable)
            {
              record.renderer_pixel_opaque_packed_light_payload_valid = 1;
              record.renderer_pixel_opaque_packed_light_quad_count =
                  static_cast<uint32_t>(payload->quads.size());
              opaque_vertex_light = packed_source.match;
              if (opaque_vertex_light.valid)
                record.renderer_pixel_opaque_light_source_kind = 2;
            }
          }
          if (std::isfinite(opaque_vertex_light.distance))
          {
            record.renderer_pixel_opaque_vertex_light_distance =
                opaque_vertex_light.distance;
          }
          if (opaque_vertex_light.valid)
          {
            record.renderer_pixel_opaque_vertex_light_valid = 1;
            record.renderer_pixel_opaque_vertex_light_block_id =
                static_cast<int32_t>(opaque_vertex_light.block_id);
            record.renderer_pixel_opaque_vertex_light_face_index =
                opaque_vertex_light.face_index;
            record.renderer_pixel_opaque_vertex_sky_light =
                opaque_vertex_light.sky;
            record.renderer_pixel_opaque_vertex_block_light =
                opaque_vertex_light.block;
            record.renderer_pixel_opaque_vertex_light_preview =
                opaque_vertex_light.preview;
            if (const auto &bound = opaque_vertex_light.bound_light)
            {
              auto &e = record.renderer_pixel_opaque_bound_field;
              e.captured = bound->captured;
              e.cpu_matches = bound->cpu_matches;
              e.program = bound->program;
              e.atlas_texture = bound->atlas_texture;
              e.table_texture = bound->table_texture;
              e.handle = bound->handle;
              e.frame_epoch = bound->frame_epoch;
              e.world_epoch = bound->world_epoch;
              e.field_incarnation = bound->field_incarnation;
              e.field_revision = bound->field_revision;
              e.geometry_incarnation = bound->geometry_incarnation;
              e.geometry_content = bound->geometry_content;
              e.draw_table = bound->draw_table;
              e.draw_table_buffer = bound->draw_table_buffer;
              e.draw_table_row = bound->draw_table_row;
              e.indirect_buffer = bound->indirect_buffer;
              e.indirect_command = bound->indirect_command;
              e.geometry_command = bound->geometry_command;
              if (const auto value =
                      bound->SampleSurface(opaque_vertex_light.surface,
                                           opaque_vertex_light.face_index))
              {
                e.valid = bound->valid;
                e.packed = *value;
              }
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
              if (ownerLog.is_open())
              {
                const auto &m = opaque_vertex_light;
                ownerLog << nlohmann::json{{"probe",opaque_capture.probe_id},{"epoch",frame_epoch},
                    {"x",local_x},{"y",local_y},{"primitive",m.primitive},{"indices",m.indices},
                    {"points",m.points},{"face",m.face_index},{"material",uint32_t(m.block_id)},
                    {"surface",{m.surface.x,m.surface.y,m.surface.z}},{"handle",e.handle},
                    {"valid",e.valid},{"sample",e.packed},{"captured",e.captured},
                    {"matches",e.cpu_matches},{"program",e.program}}.dump() << '\n';
              }
#endif
            }
            const glm::ivec3 face_normal =
                GreedyFaceNormal(opaque_vertex_light.face_index);
            // Voxel centers are integer coordinates. Move just inside the
            // sampled face, then use the world's center-based block mapping;
            // floor() alone assigns positive-normal faces to the previous cell.
            const glm::vec3 face_interior =
                opaque_vertex_light.surface - glm::vec3(face_normal) * 0.501f;
            const glm::ivec3 face_solid = WorldPosToBlock(face_interior);
            const CurrentFaceLightSample live_face_light =
                SampleCurrentFaceLight(world.GetBlockWorld(), face_solid,
                                       opaque_vertex_light.face_index);
            record.renderer_pixel_opaque_live_face_light_valid =
                live_face_light.valid ? 1u : 0u;
            record.renderer_pixel_opaque_live_face_light_packed =
                live_face_light.packed;
            record.renderer_pixel_opaque_live_face_light_source =
                live_face_light.source;
          }
          if (const ChunkRenderDemandRecord *opaque_demand =
                  world.GetRenderDemandStore().Find(opaque_chunk))
          {
            record.renderer_pixel_opaque_world_epoch =
                opaque_demand->world_epoch;
            record.renderer_pixel_opaque_incarnation =
                opaque_demand->incarnation;
            record.renderer_pixel_opaque_demand_present = 1;
            record.renderer_pixel_opaque_demand_has_active_attempt =
                opaque_demand->has_active_attempt ? 1u : 0u;
            record.renderer_pixel_opaque_demand_has_settled_light =
                opaque_demand->has_settled_light ? 1u : 0u;
            record.renderer_pixel_opaque_demand_active_stage =
                static_cast<uint8_t>(opaque_demand->active_stage);
            record.renderer_pixel_opaque_demand_desired_geom_rev =
                opaque_demand->desired_geom_rev;
            record.renderer_pixel_opaque_demand_published_geom_rev =
                opaque_demand->published_geom_rev;
            record.renderer_pixel_opaque_demand_desired_light_rev =
                opaque_demand->desired_light_rev;
            record.renderer_pixel_opaque_demand_published_light_rev =
                opaque_demand->published_light_rev;
            record.renderer_pixel_opaque_demand_settled_light_rev =
                opaque_demand->settled_light_rev;
            const double demand_now_ms = VisualObligationNowMs();
            if (opaque_demand->has_active_attempt &&
                opaque_demand->attempt_created_ms > 0.0)
            {
              record.renderer_pixel_opaque_demand_attempt_age_ms = std::max(
                  0.0, demand_now_ms - opaque_demand->attempt_created_ms);
            }
            if (opaque_demand->has_active_attempt &&
                opaque_demand->last_progress_ms > 0.0)
            {
              record.renderer_pixel_opaque_demand_progress_age_ms = std::max(
                  0.0, demand_now_ms - opaque_demand->last_progress_ms);
            }
          }

          // Reuse the renderer-owner fields for the exact opaque depth-hit
          // slice. Pixel kind 9 also samples the sea plane, so keep
          // renderer_gate_flags reserved for its established sea-plane
          // semantics and put opaque ownership only in these generic fields.
          record.mesh_dirty_queue_kind = cache.GetDirtyQueueTrace(
              opaque_chunk, record.mesh_dirty_queue_index,
              record.mesh_dirty_queue_size);
          record.mesh_dirty_queue_age_frames =
              cache.GetDirtyQueueAgeFrames(opaque_chunk);
          const glm::ivec2 opaque_column(opaque_chunk.x, opaque_chunk.z);
          const bool opaque_dirty = cache.IsChunkMeshDirty(opaque_chunk);
          const bool opaque_mesh_inflight =
              cache.HasInflightMeshBuild(opaque_chunk);
          const bool opaque_gpu_pending = cache.IsPendingGpuApply(opaque_chunk);
          const bool opaque_gpu_queued = cache.IsPendingGpuQueued(opaque_chunk);
          const bool opaque_gpu_kicked =
              cache.IsPendingGpuKickedOrDispatched(opaque_chunk);
          const bool opaque_gpu_extract =
              cache.IsGpuExtractInFlight(opaque_chunk);
          record.mesh_work_owner_flags =
              (opaque_dirty ? 1u << 0 : 0u) |
              (opaque_mesh_inflight ? 1u << 1 : 0u) |
              (cache.IsRemeshAfterApplyPending(opaque_chunk) ? 1u << 2 : 0u) |
              (opaque_gpu_pending ? 1u << 3 : 0u) |
              (opaque_gpu_queued ? 1u << 4 : 0u) |
              (opaque_gpu_kicked ? 1u << 5 : 0u) |
              (opaque_gpu_extract ? 1u << 6 : 0u) |
              (cache.HasPendingCaptureWork(opaque_chunk) ? 1u << 7 : 0u) |
              (cache.IsGeometryAwaitingLight(opaque_chunk) ? 1u << 12 : 0u) |
              (cache.IsPublishedLightRefreshPending(opaque_chunk) ? 1u << 13
                                                                  : 0u);
          const bool opaque_pending_light =
              world.IsPendingLightBeforeMesh(opaque_column);
          const bool opaque_async_relight =
              world.IsAsyncRelightColumnInFlight(opaque_column);
          const ColumnRenderableState opaque_column_state =
              world.GetColumnRenderableState(opaque_column);
          const bool opaque_relight_queued =
              world.IsTerrainColumnRelightQueued(opaque_column);
          const bool opaque_lit_ready = world.IsColumnLitReady(
              glm::ivec3(opaque_column.x, 0, opaque_column.y));
          const bool opaque_lit_gate_required = world.RequiresLightingLitGate();
          record.relight_owner_flags =
              (opaque_pending_light ? 1u << 0 : 0u) |
              (opaque_relight_queued ? 1u << 1 : 0u) |
              (opaque_async_relight ? 1u << 2 : 0u) |
              (cache.IsDeferMeshUntilLit(opaque_chunk) ? 1u << 3 : 0u) |
              (cache.IsSoftDeferHeld(opaque_chunk) ? 1u << 4 : 0u) |
              (opaque_lit_ready ? 1u << 5 : 0u) |
              (opaque_lit_gate_required ? 1u << 6 : 0u) |
              (opaque_column_state.has_repair_ticket ? 1u << 7 : 0u);
          world.PopulateRendererRelightQueueTrace(opaque_column, record);
          record.column_emerge_stage =
              static_cast<uint8_t>(opaque_column_state.stage);

          const auto collect_depth_mdi_state =
              [&](const GreedyGpuPassCache &pass, uint8_t pass_bit)
          {
            for (const GreedyGpuBatch &batch : pass.batches)
            {
              if (batch.chunkCoord != opaque_chunk || batch.indexCountGl <= 0)
              {
                continue;
              }
              record.renderer_pixel_opaque_mdi_resident_pass_flags |= pass_bit;
              record.renderer_pixel_opaque_mdi_index_count +=
                  static_cast<uint32_t>(batch.indexCountGl);
              if (batch.drawInstanceCount == 0)
              {
                continue;
              }
              record.renderer_pixel_opaque_mdi_visible_pass_flags |= pass_bit;
              record.renderer_pixel_opaque_mdi_visible_index_count +=
                  static_cast<uint32_t>(batch.indexCountGl);
            }
          };
          collect_depth_mdi_state(mdi_opaque_pass, 1u << 0);
          collect_depth_mdi_state(mdi_cutout_pass, 1u << 1);
          collect_depth_mdi_state(mdi_transparent_pass, 1u << 2);
        }
      }
      if (glm::length(voxel_ray_direction) > 1e-6f)
      {
        const OpaqueVoxelRayWitness voxel_witness =
            TraceOpaqueVoxelRay(world, voxel_ray_origin, voxel_ray_direction,
                                cache.MaxCullDistance());
        record.renderer_pixel_voxel_ray_state = voxel_witness.state;
        record.renderer_pixel_voxel_known_air_steps =
            voxel_witness.known_air_unloaded_steps;
        if (voxel_witness.state == 2)
        {
          record.renderer_pixel_voxel_unloaded_x =
              voxel_witness.unloaded_cell.x;
          record.renderer_pixel_voxel_unloaded_y =
              voxel_witness.unloaded_cell.y;
          record.renderer_pixel_voxel_unloaded_z =
              voxel_witness.unloaded_cell.z;
          const glm::ivec3 unloaded_chunk =
              UChunkManager::WorldToChunk(voxel_witness.unloaded_cell);
          record.renderer_pixel_voxel_unloaded_chunk_x = unloaded_chunk.x;
          record.renderer_pixel_voxel_unloaded_chunk_y = unloaded_chunk.y;
          record.renderer_pixel_voxel_unloaded_chunk_z = unloaded_chunk.z;
          record.renderer_pixel_voxel_unloaded_distance =
              voxel_witness.distance;
        }
        if (voxel_witness.state == 1)
        {
          record.renderer_pixel_voxel_hit_x = voxel_witness.block.x;
          record.renderer_pixel_voxel_hit_y = voxel_witness.block.y;
          record.renderer_pixel_voxel_hit_z = voxel_witness.block.z;

          record.renderer_pixel_voxel_hit_block_id =
              static_cast<int32_t>(voxel_witness.block_id);
          record.renderer_pixel_voxel_previous_block_id =
              static_cast<int32_t>(voxel_witness.previous_block_id);
          record.renderer_pixel_voxel_entry_face = voxel_witness.entry_face;
          record.renderer_pixel_voxel_hit_distance = voxel_witness.distance;
          // PERF holes: CPU recomputation of the shader's underwater fog inputs
          // at the voxel hit position — attribution of the fog inversion.
          if (const glm::vec3 hit_pos =
                  glm::vec3(record.renderer_pixel_voxel_hit_x,
                            record.renderer_pixel_voxel_hit_y,
                            record.renderer_pixel_voxel_hit_z);
              record.renderer_pixel_voxel_hit_block_id > 0 &&
              std::isfinite(hit_pos.x))
          {
            const float uw_start = fog_pass.GetUnderwaterFogStart();
            const float uw_end = fog_pass.GetUnderwaterFogEnd();
            const float uw_min_blend = fog_pass.GetUnderwaterFogMinBlend();
            const bool submerged = fog_pass.GetUnderwaterFogSubmerged() > 0.5f;
            record.renderer_pixel_fog_submerged = submerged ? 1 : 0;
            const auto &fluid_surface = *GetProbeFluidMap();
            const int sx = static_cast<int>(std::floor(hit_pos.x));
            const int sz = static_cast<int>(std::floor(hit_pos.z));
            float sy = 1e9f;
            bool sy_valid = false;
            if (fluid_surface.SampleSurfaceWorld(glm::ivec2(sx, sz), sy))
            {
              sy_valid = sy < 1e8f;
            }
            record.renderer_pixel_fog_sy_valid = sy_valid ? 1 : 0;
            record.renderer_pixel_fog_sy = sy_valid ? sy : -1.0f;
            const bool below = sy_valid && hit_pos.y < sy;
            record.renderer_pixel_fog_fragment_below = below ? 1 : 0;
            float factor = 0.0f;
            if (below || submerged)
            {
              const float dist =
                  submerged
                      ? glm::length(hit_pos - camera_position)
                      : (sy - hit_pos.y) /
                            std::max(std::abs(glm::normalize(hit_pos -
                                                             camera_position)
                                                  .y),
                                     0.001f);
              factor = glm::clamp((dist - uw_start) /
                                      std::max(uw_end - uw_start, 0.001f),
                                  0.0f, 1.0f);
              factor = std::max(factor, uw_min_blend);
            }
            record.renderer_pixel_fog_factor = factor;
          }
          const glm::ivec3 voxel_chunk =
              UChunkManager::WorldToChunk(voxel_witness.block);
          if (voxel_witness.entry_face < 6u)
          {
            const glm::vec3 expected_face_point =
                glm::vec3(voxel_witness.block) +
                glm::vec3(GreedyFaceNormal(voxel_witness.entry_face)) * 0.5f;
            GreedyVertexLightMatch voxel_face_source{};
            int matched_batch_index = -1;
            float voxel_mesh_ray_distance =
                std::numeric_limits<float>::infinity();
            float voxel_mesh_ray_edge_margin = -1.0f;
            size_t voxel_mesh_ray_index_offset =
                std::numeric_limits<size_t>::max();
            uint16_t voxel_mesh_ray_batch_index = 0;
            const GreedyMeshBatch *voxel_mesh_ray_source_batch = nullptr;
            std::array<uint32_t, 3> voxel_mesh_ray_source_indices{};
            for (const GreedyBatchRef &ref : opaque_refs)
            {
              if (ref.chunkCoord != voxel_chunk ||
                  ref.blockId != voxel_witness.block_id)
              {
                continue;
              }
              record.renderer_pixel_voxel_face_batch_ref = 1;
              const GreedyMeshBatch *batch = cache.TryGetGreedyBatch(ref);
              if (!batch || batch->blockId != voxel_witness.block_id)
              {
                continue;
              }
              GreedyVertexLightMatch candidate{};
              for (size_t index = 0; index + 2u < batch->indices.size();
                   index += 3u)
              {
                const uint32_t ia = batch->indices[index];
                const uint32_t ib = batch->indices[index + 1u];
                const uint32_t ic = batch->indices[index + 2u];
                if (ia >= batch->vertices.size() ||
                    ib >= batch->vertices.size() ||
                    ic >= batch->vertices.size())
                {
                  continue;
                }
                const GreedyMeshVertex &vertex_a = batch->vertices[ia];
                const GreedyMeshVertex &vertex_b = batch->vertices[ib];
                const GreedyMeshVertex &vertex_c = batch->vertices[ic];
                const int triangle_face = static_cast<int>(
                    std::lround((vertex_a.faceIndex + vertex_b.faceIndex +
                                 vertex_c.faceIndex) /
                                3.0f));
                if (triangle_face == static_cast<int>(voxel_witness.entry_face))
                {
                  RayTriangleHit ray_hit{};
                  if (IntersectRayTriangle(
                          voxel_ray_origin, voxel_ray_direction,
                          glm::vec3(vertex_a.px, vertex_a.py, vertex_a.pz),
                          glm::vec3(vertex_b.px, vertex_b.py, vertex_b.pz),
                          glm::vec3(vertex_c.px, vertex_c.py, vertex_c.pz),
                          ray_hit) &&
                      std::abs(ray_hit.distance - voxel_witness.distance) <=
                          0.05f &&
                      ray_hit.distance < voxel_mesh_ray_distance)
                  {
                    voxel_mesh_ray_distance = ray_hit.distance;
                    voxel_mesh_ray_edge_margin = std::min(
                        ray_hit.barycentric.x,
                        std::min(ray_hit.barycentric.y, ray_hit.barycentric.z));
                    voxel_mesh_ray_index_offset = index;
                    voxel_mesh_ray_batch_index = ref.batchIndex;
                    voxel_mesh_ray_source_batch = batch;
                    voxel_mesh_ray_source_indices = {ia, ib, ic};
                  }
                }
                ConsiderGreedyVertexLightTriangle(
                    expected_face_point, *batch, batch->vertices[ia],
                    batch->vertices[ib], batch->vertices[ic], candidate,
                    voxel_witness.entry_face);
              }
              if (candidate.distance < voxel_face_source.distance)
              {
                voxel_face_source = candidate;
                matched_batch_index = static_cast<int>(ref.batchIndex);
              }
            }
            if (std::isfinite(voxel_face_source.distance))
            {
              record.renderer_pixel_voxel_face_source_distance =
                  voxel_face_source.distance;
              record.renderer_pixel_voxel_face_source_valid =
                  voxel_face_source.valid ? 1u : 0u;
            }
            const auto texture =
                textures.find(static_cast<size_t>(voxel_witness.block_id));
            if (texture != textures.end())
            {
              record.renderer_pixel_voxel_face_texture_id =
                  texture->second.GetTextureId();
              record.renderer_pixel_voxel_face_texture_ready =
                  record.renderer_pixel_voxel_face_texture_id != 0 ? 1u : 0u;
            }
            if (matched_batch_index >= 0)
            {
              for (const GreedyGpuBatch &gpu : mdi_opaque_pass.batches)
              {
                if (gpu.chunkCoord != voxel_chunk ||
                    gpu.blockId != voxel_witness.block_id ||
                    gpu.batchIndex !=
                        static_cast<uint16_t>(matched_batch_index))
                {
                  continue;
                }
                record.renderer_pixel_voxel_face_gpu_command =
                    gpu.indexCountGl > 0 ? 1u : 0u;
                record.renderer_pixel_voxel_face_gpu_pooled =
                    gpu.pooled ? 1u : 0u;
                record.renderer_pixel_voxel_face_gpu_index_count =
                    static_cast<uint32_t>(std::max(0, gpu.indexCountGl));
                record.renderer_pixel_voxel_face_gpu_instances =
                    gpu.drawInstanceCount;
                break;
              }
            }
            if (std::isfinite(voxel_mesh_ray_distance))
            {
              record.renderer_pixel_voxel_mesh_ray_intersects = 1;
              record.renderer_pixel_voxel_mesh_ray_distance =
                  voxel_mesh_ray_distance;
              const float sample_x =
                  static_cast<float>(viewport[0] + local_x) + 0.5f;
              const float sample_y =
                  static_cast<float>(viewport[1] + local_y) + 0.5f;
              const auto record_ray_projection_delta =
                  [&](const glm::vec3 &point, float &delta_x, float &delta_y)
              {
                const glm::vec4 clip = view_projection * glm::vec4(point, 1.0f);
                if (std::abs(clip.w) <= 1e-6f)
                {
                  return;
                }
                const float inverse_w = 1.0f / clip.w;
                const float projected_ndc_x = clip.x * inverse_w;
                const float projected_ndc_y = clip.y * inverse_w;
                const float projected_x =
                    static_cast<float>(viewport[0]) +
                    (projected_ndc_x + 1.0f) * static_cast<float>(width) * 0.5f;
                const float projected_y = static_cast<float>(viewport[1]) +
                                          (projected_ndc_y + 1.0f) *
                                              static_cast<float>(height) * 0.5f;
                delta_x = projected_x - sample_x;
                delta_y = projected_y - sample_y;
              };
              record_ray_projection_delta(
                  voxel_ray_origin +
                      voxel_ray_direction * voxel_ray_near_distance,
                  record.renderer_pixel_voxel_mesh_ray_origin_projected_delta_x,
                  record
                      .renderer_pixel_voxel_mesh_ray_origin_projected_delta_y);
              record_ray_projection_delta(
                  voxel_ray_origin +
                      voxel_ray_direction * (voxel_ray_near_distance + 1.0f),
                  record
                      .renderer_pixel_voxel_mesh_ray_direction_projected_delta_x,
                  record
                      .renderer_pixel_voxel_mesh_ray_direction_projected_delta_y);
              const glm::vec3 mesh_ray_hit_point =
                  voxel_ray_origin +
                  voxel_ray_direction * voxel_mesh_ray_distance;
              const glm::vec4 projected_hit =
                  view_projection * glm::vec4(mesh_ray_hit_point, 1.0f);
              if (std::abs(projected_hit.w) > 1e-6f)
              {
                const float inverse_w = 1.0f / projected_hit.w;
                const float projected_ndc_x = projected_hit.x * inverse_w;
                const float projected_ndc_y = projected_hit.y * inverse_w;
                const float projected_ndc_z = projected_hit.z * inverse_w;
                const float projected_x =
                    static_cast<float>(viewport[0]) +
                    (projected_ndc_x + 1.0f) * static_cast<float>(width) * 0.5f;
                const float projected_y = static_cast<float>(viewport[1]) +
                                          (projected_ndc_y + 1.0f) *
                                              static_cast<float>(height) * 0.5f;
                const float projected_depth = projected_ndc_z * 0.5f + 0.5f;
                record.renderer_pixel_voxel_mesh_ray_projected_valid = 1u;
                record.renderer_pixel_voxel_mesh_ray_projected_x = projected_x;
                record.renderer_pixel_voxel_mesh_ray_projected_y = projected_y;
                record.renderer_pixel_voxel_mesh_ray_projected_depth =
                    projected_depth;
                record.renderer_pixel_voxel_mesh_ray_projected_delta_x =
                    projected_x -
                    (static_cast<float>(viewport[0] + local_x) + 0.5f);
                record.renderer_pixel_voxel_mesh_ray_projected_delta_y =
                    projected_y -
                    (static_cast<float>(viewport[1] + local_y) + 0.5f);
                if (std::isfinite(opaque_depth))
                {
                  record.renderer_pixel_voxel_mesh_ray_projected_depth_delta =
                      projected_depth - opaque_depth;
                  record
                      .renderer_pixel_voxel_mesh_ray_projected_depth_would_pass =
                      projected_depth < opaque_depth ? 1u : 0u;
                }
              }
              record.renderer_pixel_voxel_mesh_ray_edge_margin =
                  voxel_mesh_ray_edge_margin;
              const glm::ivec3 face_normal =
                  GreedyFaceNormal(voxel_witness.entry_face);
              const bool camera_facing =
                  glm::dot(voxel_ray_direction, glm::vec3(face_normal)) <
                  -1e-5f;
              record.renderer_pixel_voxel_mesh_ray_interior =
                  camera_facing && voxel_mesh_ray_edge_margin >= 0.02f;
              record.renderer_pixel_voxel_mesh_ray_gap =
                  record.renderer_pixel_voxel_mesh_ray_interior &&
                          (opaque_hit_distance < 0.0f ||
                           opaque_hit_distance >
                               voxel_mesh_ray_distance + 0.75f)
                      ? 1u
                      : 0u;
              if (record.renderer_pixel_voxel_mesh_ray_gap &&
                  PixelProbeGpuRangeWitnessEnabled() &&
                  voxel_mesh_ray_source_batch &&
                  voxel_mesh_ray_index_offset !=
                      std::numeric_limits<size_t>::max())
              {
                CaptureGpuRangeWitness(
                    mdi_opaque_pass, voxel_chunk, voxel_witness.block_id,
                    voxel_mesh_ray_batch_index, *voxel_mesh_ray_source_batch,
                    voxel_mesh_ray_index_offset, voxel_mesh_ray_source_indices,
                    record);
                CopyMatchingGpuOpaqueDrawStateWitness(
                    frame_epoch, voxel_chunk, voxel_witness.block_id,
                    voxel_mesh_ray_batch_index, record);
              }
            }
          }
          record.renderer_pixel_voxel_chunk_x = voxel_chunk.x;
          record.renderer_pixel_voxel_chunk_y = voxel_chunk.y;
          record.renderer_pixel_voxel_chunk_z = voxel_chunk.z;
          const bool voxel_drawable = cache.HasDrawableGreedyMesh(voxel_chunk);
          const bool voxel_satisfying =
              cache.HasMeshSatisfyingColumnReady(voxel_chunk);
          const bool voxel_draw_ready =
              world.IsChunkSliceRenderReady(voxel_chunk);
          const bool voxel_live_gpu = cache.HasLiveGpuDraw(voxel_chunk);
          record.renderer_pixel_voxel_chunk_render_flags =
              (voxel_drawable ? 1u : 0u) | (voxel_satisfying ? 1u << 1 : 0u) |
              (voxel_draw_ready ? 1u << 2 : 0u) |
              (voxel_live_gpu ? 1u << 3 : 0u);
          record.renderer_pixel_voxel_chunk_ref_flags =
              (opaque_ref_chunks.count(voxel_chunk) != 0 ? 1u << 0 : 0u) |
              (transparent_ref_chunks.count(voxel_chunk) != 0 ? 1u << 1 : 0u) |
              (packed_opaque_chunks.count(voxel_chunk) != 0 ? 1u << 2 : 0u) |
              (packed_transparent_chunks.count(voxel_chunk) != 0 ? 1u << 3
                                                                 : 0u);
          record.renderer_pixel_voxel_chunk_gpu_slot_quad_count =
              static_cast<uint32_t>(
                  std::max(0, cache.QueryGreedyGpuQuadCount(voxel_chunk)));
          record.renderer_pixel_voxel_chunk_mesh_revision =
              cache.GetChunkMeshRevision(voxel_chunk);
          const MeshPublishRevs voxel_published =
              cache.GetMeshPublishRevs(voxel_chunk);
          record.renderer_pixel_voxel_chunk_published_geom_rev =
              voxel_published.geom_rev;
          record.renderer_pixel_voxel_chunk_published_light_rev =
              voxel_published.light_rev;
          const UChunk *voxel_chunk_data = voxel_chunks.GetChunk(voxel_chunk);
          if (voxel_chunk_data)
          {
            record.renderer_pixel_voxel_chunk_nonair =
                static_cast<uint32_t>(voxel_chunk_data->GetNonAirCount());
            record.renderer_pixel_voxel_chunk_field_light_rev =
                voxel_chunk_data->GetLightFieldRevision();
          }
          UJobStageTrace::WatchVisualChunk(voxel_chunk.x, voxel_chunk.y,
                                           voxel_chunk.z);
          const glm::ivec2 voxel_column(voxel_chunk.x, voxel_chunk.z);
          record.renderer_pixel_voxel_chunk_pending_light =
              world.IsPendingLightBeforeMesh(voxel_column) ? 1u : 0u;
          record.renderer_pixel_voxel_chunk_async_relight_inflight =
              world.IsAsyncRelightColumnInFlight(voxel_column) ? 1u : 0u;
          VisualBlackTraceRecord voxel_relight_trace{};
          world.PopulateRendererRelightQueueTrace(voxel_column,
                                                  voxel_relight_trace);
          record.renderer_pixel_voxel_chunk_relight_queue_kind =
              voxel_relight_trace.relight_queue_kind;
          record.renderer_pixel_voxel_chunk_relight_y_band_defined =
              voxel_relight_trace.relight_y_band_defined;
          record.renderer_pixel_voxel_chunk_relight_queue_index =
              voxel_relight_trace.relight_queue_index;
          record.renderer_pixel_voxel_chunk_relight_queue_size =
              voxel_relight_trace.relight_queue_size;
          record.renderer_pixel_voxel_chunk_flow_ticket_flags =
              voxel_relight_trace.column_flow_ticket_flags;
          const ColumnRenderableState voxel_column_state =
              world.GetColumnRenderableState(voxel_column);
          record.renderer_pixel_voxel_chunk_column_reason =
              static_cast<uint8_t>(voxel_column_state.reason);
          int voxel_dirty_queue_index = -1;
          int voxel_dirty_queue_size = 0;
          record.renderer_pixel_voxel_chunk_dirty_queue_kind =
              cache.GetDirtyQueueTrace(voxel_chunk, voxel_dirty_queue_index,
                                       voxel_dirty_queue_size);
          record.renderer_pixel_voxel_chunk_dirty_queue_index =
              voxel_dirty_queue_index;
          record.renderer_pixel_voxel_chunk_dirty_queue_size =
              voxel_dirty_queue_size;
          record.renderer_pixel_voxel_chunk_dirty_queue_age_frames =
              cache.GetDirtyQueueAgeFrames(voxel_chunk);
          record.renderer_pixel_voxel_chunk_scheduled_this_frame =
              cache.WasScheduledThisFrame(voxel_chunk) ? 1u : 0u;
          record.renderer_pixel_voxel_chunk_work_owner_flags =
              (cache.IsChunkMeshDirty(voxel_chunk) ? 1u : 0u) |
              (cache.HasInflightMeshBuild(voxel_chunk) ? 1u << 1 : 0u) |
              (cache.IsRemeshAfterApplyPending(voxel_chunk) ? 1u << 2 : 0u) |
              (cache.IsPendingGpuApply(voxel_chunk) ? 1u << 3 : 0u) |
              (cache.IsPendingGpuQueued(voxel_chunk) ? 1u << 4 : 0u) |
              (cache.IsPendingGpuKickedOrDispatched(voxel_chunk) ? 1u << 5
                                                                 : 0u) |
              (cache.IsGpuExtractInFlight(voxel_chunk) ? 1u << 6 : 0u) |
              (cache.HasPendingCaptureWork(voxel_chunk) ? 1u << 7 : 0u) |
              (cache.IsGeometryAwaitingLight(voxel_chunk) ? 1u << 12 : 0u) |
              (cache.IsPublishedLightRefreshPending(voxel_chunk) ? 1u << 13
                                                                 : 0u);
          auto add_voxel_source_indices =
              [&](const std::vector<GreedyBatchRef> &refs)
          {
            for (const GreedyBatchRef &ref : refs)
            {
              if (ref.chunkCoord != voxel_chunk)
              {
                continue;
              }
              if (const GreedyMeshBatch *batch = cache.TryGetGreedyBatch(ref))
              {
                record.renderer_pixel_voxel_chunk_source_index_count +=
                    static_cast<uint32_t>(batch->indices.size());
              }
            }
          };
          add_voxel_source_indices(opaque_refs);
          add_voxel_source_indices(transparent_refs);
          auto collect_voxel_mdi_state = [&](const GreedyGpuPassCache &pass)
          {
            for (const GreedyGpuBatch &batch : pass.batches)
            {
              if (batch.chunkCoord != voxel_chunk || batch.indexCountGl <= 0)
              {
                continue;
              }
              ++record.renderer_pixel_voxel_chunk_mdi_command_count;
              record.renderer_pixel_voxel_chunk_mdi_index_count +=
                  static_cast<uint32_t>(batch.indexCountGl);
              if (batch.drawInstanceCount != 0)
              {
                ++record.renderer_pixel_voxel_chunk_mdi_visible_command_count;
                record.renderer_pixel_voxel_chunk_mdi_visible_index_count +=
                    static_cast<uint32_t>(batch.indexCountGl);
              }
            }
          };
          collect_voxel_mdi_state(mdi_opaque_pass);
          collect_voxel_mdi_state(mdi_cutout_pass);
          collect_voxel_mdi_state(mdi_transparent_pass);
          const auto packed_draw =
              std::find_if(packed_draw_trace.begin(), packed_draw_trace.end(),
                           [&](const PackedOpaqueDrawTrace &entry)
                           { return entry.coord == voxel_chunk; });
          if (packed_draw != packed_draw_trace.end())
          {
            record.renderer_pixel_voxel_chunk_packed_draw_selected =
                packed_draw->selected;
            record.renderer_pixel_voxel_chunk_packed_draw_path_ready =
                packed_draw->draw_path_ready;
            record.renderer_pixel_voxel_chunk_packed_slot_present =
                packed_draw->slot_present;
            record.renderer_pixel_voxel_chunk_packed_slice_ready =
                packed_draw->slice_ready;
            record.renderer_pixel_voxel_chunk_packed_opaque_range_count =
                packed_draw->opaque_range_count;
            record.renderer_pixel_voxel_chunk_packed_texture_ready_range_count =
                packed_draw->texture_ready_range_count;
            record.renderer_pixel_voxel_chunk_packed_draw_call_count =
                packed_draw->draw_call_count;
            record
                .renderer_pixel_voxel_chunk_packed_missing_texture_entry_count =
                packed_draw->missing_texture_entry_count;
            record
                .renderer_pixel_voxel_chunk_packed_zero_texture_id_range_count =
                packed_draw->zero_texture_id_range_count;
            record
                .renderer_pixel_voxel_chunk_packed_first_opaque_range_block_id =
                packed_draw->first_opaque_range_block_id;
            record
                .renderer_pixel_voxel_chunk_packed_first_missing_texture_block_id =
                packed_draw->first_missing_texture_block_id;
            record
                .renderer_pixel_voxel_chunk_packed_first_zero_texture_id_block_id =
                packed_draw->first_zero_texture_id_block_id;
            record.renderer_pixel_voxel_chunk_packed_slot_quad_count =
                packed_draw->slot_quad_count;
            record.renderer_pixel_voxel_chunk_packed_opaque_range_quad_count =
                packed_draw->opaque_range_quad_count;
            record.renderer_pixel_voxel_chunk_packed_drawn_quad_count =
                packed_draw->drawn_quad_count;
            record.renderer_pixel_voxel_chunk_packed_drawn_index_count =
                packed_draw->drawn_index_count;
          }
          if (const ChunkRenderDemandRecord *voxel_demand =
                  world.GetRenderDemandStore().Find(voxel_chunk);
              voxel_demand && voxel_chunk_data &&
              voxel_demand->incarnation == voxel_chunk_data->GetIncarnation())
          {
            record.renderer_pixel_voxel_chunk_face_debt_mask =
                voxel_demand->face_debt_mask;
            record.renderer_pixel_voxel_chunk_demand_has_active_attempt =
                voxel_demand->has_active_attempt ? 1u : 0u;
            record.renderer_pixel_voxel_chunk_demand_active_stage =
                static_cast<uint8_t>(voxel_demand->active_stage);
            record.renderer_pixel_voxel_chunk_demand_desired_geom_rev =
                voxel_demand->desired_geom_rev;
            record.renderer_pixel_voxel_chunk_demand_desired_light_rev =
                voxel_demand->desired_light_rev;
            record.renderer_pixel_voxel_chunk_attempt_id =
                voxel_demand->has_active_attempt
                    ? voxel_demand->active_attempt_id
                    : 0;
            record.renderer_pixel_voxel_chunk_has_settled_light =
                voxel_demand->has_settled_light ? 1u : 0u;
            record.renderer_pixel_voxel_chunk_settled_light_rev =
                voxel_demand->settled_light_rev;
          }
          record.renderer_pixel_voxel_chunk_defer_until_lit =
              cache.IsDeferMeshUntilLit(voxel_chunk) ? 1u : 0u;
          record.renderer_pixel_voxel_chunk_soft_defer_held =
              cache.IsSoftDeferHeld(voxel_chunk) ? 1u : 0u;
          // Compare the voxel witness against the opaque depth snapshot only.
          // Transparent surfaces are drawn after that snapshot and may cover
          // the pixel without appearing in opaque_hit_distance, so this flag
          // is only an opaque-depth mismatch candidate until transparent
          // coverage (or another nearer surface) has been ruled out.
          record.renderer_pixel_voxel_ray_gap =
              opaque_hit_distance < 0.0f ||
                      opaque_hit_distance > voxel_witness.distance + 0.75f
                  ? 1u
                  : 0u;
        }
      }
      if (camera_ray.segment_distance > 0.0f)
      {
        const glm::vec3 near_point = camera_ray.near_origin;
        const glm::vec3 ray =
            camera_ray.direction * camera_ray.segment_distance;
        if (std::abs(ray.y) > 1e-6f)
        {
          const float t = (probe_plane_y - near_point.y) / ray.y;
          if (t >= 0.0f && t <= 1.0f)
          {
            const glm::vec3 surface_point = near_point + ray * t;
            record.renderer_pixel_surface_valid = 1;
            record.renderer_pixel_surface_x = surface_point.x;
            record.renderer_pixel_surface_y = surface_point.y;
            record.renderer_pixel_surface_z = surface_point.z;
            const glm::ivec3 surface_cell(
                static_cast<int>(std::floor(surface_point.x)),
                static_cast<int>(std::floor(surface_point.y)),
                static_cast<int>(std::floor(surface_point.z)));
            const glm::ivec3 surface_chunk =
                UChunkManager::WorldToChunk(surface_cell);
            record.cx = surface_chunk.x;
            record.cy = surface_chunk.y;
            record.cz = surface_chunk.z;
            record.renderer_pixel_fluid_chunk_render_ready =
                world.IsChunkSliceRenderReady(surface_chunk) ? 1u : 0u;

            // Snapshot the exact ray-mapped slice lifecycle beside its pixel
            // color. This makes a transient dark sample useful: it can be
            // joined to the source chunk's current mesh/light/demand versions
            // without borrowing state from a neighboring MDI candidate.
            const UChunk *surface_chunk_data =
                world.GetBlockWorld().GetChunkManager().GetChunk(surface_chunk);
            if (surface_chunk_data)
            {
              record.non_air_blocks = surface_chunk_data->GetNonAirCount();
              record.incarnation = surface_chunk_data->GetIncarnation();
              record.chunk_content_revision =
                  surface_chunk_data->GetContentRevision();
              record.field_light_rev =
                  surface_chunk_data->GetLightFieldRevision();
            }
            record.mesh_revision = cache.GetChunkMeshRevision(surface_chunk);
            const MeshPublishRevs pixel_published =
                cache.GetMeshPublishRevs(surface_chunk);
            record.published_geom_rev = pixel_published.geom_rev;
            record.published_light_rev = pixel_published.light_rev;
            record.meshed_light_rev =
                cache.GetMeshedLightRevision(surface_chunk);
            record.draw_gate_ready =
                world.IsChunkSliceRenderReady(surface_chunk) ? 1u : 0u;
            const bool pixel_drawable =
                cache.HasDrawableGreedyMesh(surface_chunk);
            const bool pixel_satisfying =
                cache.HasMeshSatisfyingColumnReady(surface_chunk);
            const bool pixel_live_gpu = cache.HasLiveGpuDraw(surface_chunk);
            const bool pixel_fully_dark =
                cache.ChunkHasFullyDarkFace(surface_chunk);
            const bool pixel_lit_drawable =
                cache.ChunkHasLitDrawableFace(surface_chunk);
            const bool pixel_stale_dark =
                pixel_fully_dark && !pixel_lit_drawable &&
                cache.ChunkHasStaleDarkFaces(surface_chunk,
                                             world.GetBlockWorld());
            const bool pixel_dirty = cache.IsChunkMeshDirty(surface_chunk);
            const bool pixel_mesh_inflight =
                cache.HasInflightMeshBuild(surface_chunk);
            const bool pixel_gpu_pending =
                cache.IsPendingGpuApply(surface_chunk);
            const bool pixel_gpu_extract =
                cache.IsGpuExtractInFlight(surface_chunk);
            const bool pixel_gpu_queued =
                cache.IsPendingGpuQueued(surface_chunk);
            const bool pixel_gpu_kicked =
                cache.IsPendingGpuKickedOrDispatched(surface_chunk);
            const glm::ivec2 surface_column(surface_chunk.x, surface_chunk.z);
            const bool pixel_pending_light =
                world.IsPendingLightBeforeMesh(surface_column);
            const bool pixel_async_relight =
                world.IsAsyncRelightColumnInFlight(surface_column);
            const bool pixel_sticky_remesh =
                world.IsColumnStickyRemesh(surface_column);
            const bool pixel_repair_progress =
                world.ColumnHasRepairProgress(surface_column);
            const ColumnRenderableState pixel_column_state =
                world.GetColumnRenderableState(surface_column);
            record.renderer_gate_flags =
                (pixel_drawable ? (1u << 0) : 0u) |
                (pixel_satisfying ? (1u << 1) : 0u) |
                (pixel_live_gpu ? (1u << 2) : 0u) |
                (pixel_fully_dark ? (1u << 3) : 0u) |
                (pixel_lit_drawable ? (1u << 4) : 0u) |
                (pixel_stale_dark ? (1u << 5) : 0u) |
                (pixel_dirty ? (1u << 6) : 0u) |
                (pixel_mesh_inflight ? (1u << 7) : 0u) |
                (pixel_gpu_pending ? (1u << 8) : 0u) |
                (pixel_gpu_extract ? (1u << 9) : 0u) |
                (pixel_gpu_queued ? (1u << 10) : 0u) |
                (pixel_gpu_kicked ? (1u << 11) : 0u) |
                (pixel_pending_light ? (1u << 12) : 0u) |
                (pixel_async_relight ? (1u << 13) : 0u) |
                (pixel_sticky_remesh ? (1u << 14) : 0u) |
                (pixel_repair_progress ? (1u << 15) : 0u) |
                (pixel_column_state.draw_ok ? (1u << 16) : 0u) |
                (pixel_column_state.has_repair_ticket ? (1u << 17) : 0u);
            const ChunkRenderDemandRecord *pixel_demand =
                world.GetRenderDemandStore().Find(surface_chunk);
            const bool pixel_demand_identity_current =
                pixel_demand && surface_chunk_data &&
                pixel_demand->incarnation ==
                    surface_chunk_data->GetIncarnation();
            const uint64_t pixel_field_light_rev =
                surface_chunk_data ? surface_chunk_data->GetLightFieldRevision()
                                   : 0;
            const bool pixel_demand_light_current =
                !pixel_demand || (pixel_demand_identity_current &&
                                  pixel_demand->desired_light_rev <=
                                      pixel_demand->published_light_rev);
            const bool pixel_settled_light_current =
                pixel_demand_identity_current &&
                world.HasCurrentChunkSliceLightSettlement(surface_chunk);
            const bool pixel_current_dark_image = CurrentDarkSliceImageMayDraw(
                pixel_fully_dark, pixel_settled_light_current, pixel_stale_dark,
                pixel_demand_light_current, pixel_field_light_rev,
                pixel_published.light_rev, record.meshed_light_rev);
            record.renderer_gate_flags |=
                (pixel_demand && pixel_demand->has_settled_light ? (1u << 18)
                                                                 : 0u) |
                (pixel_settled_light_current ? (1u << 19) : 0u) |
                (pixel_demand_light_current ? (1u << 20) : 0u) |
                (pixel_current_dark_image ? (1u << 21) : 0u) |
                (world.ShouldDrawProvisionalLightPreview(surface_chunk)
                     ? (1u << 22)
                     : 0u);
            if (pixel_demand)
            {
              record.world_epoch = pixel_demand->world_epoch;
              record.demand_incarnation = pixel_demand->incarnation;
              record.attempt_id = pixel_demand->has_active_attempt
                                      ? pixel_demand->active_attempt_id
                                      : 0;
              record.desired_geom_rev = pixel_demand->desired_geom_rev;
              record.desired_light_rev = pixel_demand->desired_light_rev;
              record.desired_coverage_gen = pixel_demand->desired_coverage_gen;
              record.demand_published_geom_rev =
                  pixel_demand->published_geom_rev;
              record.demand_published_light_rev =
                  pixel_demand->published_light_rev;
              record.demand_published_coverage_gen =
                  pixel_demand->published_coverage_gen;
              record.settled_light_rev = pixel_demand->settled_light_rev;
              record.has_settled_light =
                  pixel_demand->has_settled_light ? 1u : 0u;
              record.active_stage =
                  static_cast<uint8_t>(pixel_demand->active_stage);
              const double demand_now_ms = VisualObligationNowMs();
              if (pixel_demand->has_active_attempt &&
                  pixel_demand->attempt_created_ms > 0.0)
              {
                record.demand_attempt_age_ms = std::max(
                    0.0, demand_now_ms - pixel_demand->attempt_created_ms);
              }
              if (pixel_demand->has_active_attempt &&
                  pixel_demand->last_progress_ms > 0.0)
              {
                record.demand_progress_age_ms = std::max(
                    0.0, demand_now_ms - pixel_demand->last_progress_ms);
              }
            }
            record.renderer_gpu_resident_marker =
                cache.QueryGreedyGpuResident(surface_chunk) ? 1u : 0u;
            record.renderer_gpu_slot_quad_count = static_cast<uint32_t>(
                std::max(0, cache.QueryGreedyGpuQuadCount(surface_chunk)));

            // Tie the sampled screen ray to the CPU source vertices for the
            // exact fluid chunk slice under that ray. This distinguishes
            // chunk-local vertex-light/material differences from missing
            // transparent fragments in neighboring chunks.
            float source_sky_min = std::numeric_limits<float>::infinity();
            float source_sky_max = -std::numeric_limits<float>::infinity();
            float source_block_min = std::numeric_limits<float>::infinity();
            float source_block_max = -std::numeric_limits<float>::infinity();
            GreedyVertexLightMatch fluid_vertex_light{};
            for (const GreedyBatchRef &ref : transparent_refs)
            {
              if (ref.chunkCoord != surface_chunk ||
                  world.GetBlockRegistry().GetRenderStyle(ref.blockId) !=
                      BlockRenderStyle::Fluid)
              {
                continue;
              }
              ++record.renderer_pixel_fluid_raw_ref_count;
              const GreedyMeshBatch *source = cache.TryGetGreedyBatch(ref);
              if (!source)
              {
                continue;
              }
              for (size_t index = 0; index + 2u < source->indices.size();
                   index += 3u)
              {
                const uint32_t ia = source->indices[index];
                const uint32_t ib = source->indices[index + 1u];
                const uint32_t ic = source->indices[index + 2u];
                if (ia >= source->vertices.size() ||
                    ib >= source->vertices.size() ||
                    ic >= source->vertices.size())
                {
                  continue;
                }
                const float prior_triangle_distance =
                    fluid_vertex_light.distance;
                ConsiderGreedyVertexLightTriangle(
                    surface_point, *source, source->vertices[ia],
                    source->vertices[ib], source->vertices[ic],
                    fluid_vertex_light, /*required_face_index=*/-1);
                if (fluid_vertex_light.distance < prior_triangle_distance)
                {
                  record.renderer_pixel_fluid_source_batch_index =
                      static_cast<int32_t>(ref.batchIndex);
                }
              }
              const auto texture_it =
                  textures.find(static_cast<size_t>(source->blockId));
              if (record.renderer_mdi_first_block_id == 0xffffu)
              {
                record.renderer_mdi_first_block_id =
                    static_cast<uint16_t>(source->blockId);
                record.renderer_texture_ready =
                    texture_it != textures.end() &&
                            texture_it->second.GetTextureId() != 0
                        ? 1u
                        : 0u;
              }
              for (const GreedyMeshVertex &vertex : source->vertices)
              {
                const int face = static_cast<int>(vertex.faceIndex + 0.5f);
                if (face < 0 || face >= 6)
                {
                  continue;
                }
                record.renderer_source_face_mask |=
                    static_cast<uint8_t>(1u << face);
                if (face != 4)
                {
                  continue;
                }
                ++record.renderer_source_vertex_count;
                if (vertex.lightPreview > 0.5f)
                {
                  ++record.renderer_source_light_preview_vertices;
                }
                source_sky_min = std::min(source_sky_min, vertex.skyLight);
                source_sky_max = std::max(source_sky_max, vertex.skyLight);
                source_block_min =
                    std::min(source_block_min, vertex.blockLight);
                source_block_max =
                    std::max(source_block_max, vertex.blockLight);
              }
            }
            for (const GreedyBatchRef &ref : ready_transparent_refs)
            {
              if (ref.chunkCoord != surface_chunk ||
                  world.GetBlockRegistry().GetRenderStyle(ref.blockId) !=
                      BlockRenderStyle::Fluid)
              {
                continue;
              }
              ++record.renderer_pixel_fluid_ready_ref_count;
              if (fluid_vertex_light.valid &&
                  ref.blockId == fluid_vertex_light.block_id)
              {
                record.renderer_pixel_ready_fluid_triangle_match = 1;
              }
            }
            if (record.renderer_source_vertex_count > 0)
            {
              record.renderer_source_top_face_quads =
                  record.renderer_source_vertex_count / 4u;
              record.renderer_source_index_count =
                  record.renderer_source_top_face_quads * 6u;
              record.renderer_source_sky_light_min = source_sky_min;
              record.renderer_source_sky_light_max = source_sky_max;
              record.renderer_source_block_light_min = source_block_min;
              record.renderer_source_block_light_max = source_block_max;
            }
            if (std::isfinite(fluid_vertex_light.distance))
            {
              record.renderer_pixel_fluid_triangle_match =
                  fluid_vertex_light.valid ? 1u : 0u;
              record.renderer_pixel_fluid_triangle_distance =
                  fluid_vertex_light.distance;
              record.renderer_pixel_fluid_face_index =
                  fluid_vertex_light.face_index;
              record.renderer_pixel_fluid_block_id =
                  static_cast<int32_t>(fluid_vertex_light.block_id);
              record.renderer_pixel_fluid_sky_light = fluid_vertex_light.sky;
              record.renderer_pixel_fluid_block_light =
                  fluid_vertex_light.block;
              record.renderer_pixel_fluid_light_preview =
                  fluid_vertex_light.preview;
              record.renderer_pixel_fluid_wetness = fluid_vertex_light.wetness;
              // PERF holes: record the cell the fluid face is drawn against
              // (one step out of the water along the face normal) — the
              // mesher-vs-voxel-world resolution disagreement attribution.
              if (fluid_vertex_light.face_index >= 0 &&
                  fluid_vertex_light.face_index < 6)
              {
                const glm::vec3 face_normal = glm::vec3(
                    ChunkMeshFaceNeighborDelta(fluid_vertex_light.face_index));
                const glm::vec3 neighbor_pos =
                    fluid_vertex_light.surface + face_normal * 0.5f;
                const glm::ivec3 neighbor_cell = UChunkManager::WorldToChunk(
                    glm::ivec3(glm::floor(neighbor_pos)));
                if (const UChunk *neighbor_chunk =
                        world.GetBlockWorld().GetChunkManager().GetChunk(
                            neighbor_cell))
                {
                  const glm::ivec3 neighbor_local = UChunkManager::WorldToLocal(
                      glm::ivec3(glm::floor(neighbor_pos)));
                  record.renderer_pixel_fluid_face_neighbor_block =
                      static_cast<int32_t>(
                          neighbor_chunk->GetBlockLocal(neighbor_local));
                  record.renderer_pixel_fluid_face_fluid_packed =
                      static_cast<int32_t>(PackFluidCellState(
                          neighbor_chunk->GetFluidLocal(neighbor_local)));
                }
              }
            }

            const uint32_t pretransparent_rgba =
                record.renderer_pixel_pretransparent_rgba;
            const uint32_t pretransparent_red =
                (pretransparent_rgba >> 24u) & 0xffu;
            const uint32_t pretransparent_green =
                (pretransparent_rgba >> 16u) & 0xffu;
            const uint32_t pretransparent_blue =
                (pretransparent_rgba >> 8u) & 0xffu;
            const bool transparent_pass_changed_pixel =
                red != pretransparent_red || green != pretransparent_green ||
                blue != pretransparent_blue;
            const bool mapped_fluid_surface_candidate =
                record.renderer_source_top_face_quads > 0u ||
                transparent_pass_changed_pixel;
            if (mapped_fluid_surface_candidate &&
                record.renderer_mdi_first_block_id != 0xffffu &&
                payload_checked_chunks.size() < 3u &&
                payload_checked_chunks.insert(surface_chunk).second)
            {
              record.renderer_pixel_fluid_mdi_probe_checked = 1;
              const BlockId source_block =
                  record.renderer_pixel_fluid_block_id >= 0
                      ? static_cast<BlockId>(
                            record.renderer_pixel_fluid_block_id)
                      : static_cast<BlockId>(
                            record.renderer_mdi_first_block_id);
              const GreedyMeshBatch *source_batch = nullptr;
              const GreedyGpuBatch *gpu_batch = nullptr;
              size_t gpu_batch_index = 0;
              const GreedyGpuBatch *fallback_gpu_batch = nullptr;
              size_t fallback_gpu_batch_index = 0;
              for (size_t i = 0; i < mdi_transparent_pass.batches.size(); ++i)
              {
                const GreedyGpuBatch &candidate =
                    mdi_transparent_pass.batches[i];
                if (candidate.chunkCoord != surface_chunk ||
                    candidate.blockId != source_block ||
                    candidate.indexCountGl <= 0)
                {
                  continue;
                }
                if (fallback_gpu_batch == nullptr)
                {
                  fallback_gpu_batch = &candidate;
                  fallback_gpu_batch_index = i;
                }
                for (const GreedyBatchRef &ref : transparent_refs)
                {
                  if (ref.chunkCoord != surface_chunk ||
                      ref.batchIndex != candidate.batchIndex ||
                      ref.blockId != source_block ||
                      world.GetBlockRegistry().GetRenderStyle(ref.blockId) !=
                          BlockRenderStyle::Fluid)
                  {
                    continue;
                  }
                  source_batch = cache.TryGetGreedyBatch(ref);
                  if (!source_batch)
                  {
                    continue;
                  }
                  record.renderer_pixel_fluid_source_batch_index =
                      static_cast<int32_t>(ref.batchIndex);
                  gpu_batch = &candidate;
                  gpu_batch_index = i;
                  break;
                }
                if (gpu_batch != nullptr)
                {
                  break;
                }
              }
              if (gpu_batch == nullptr && fallback_gpu_batch != nullptr)
              {
                gpu_batch = fallback_gpu_batch;
                gpu_batch_index = fallback_gpu_batch_index;
              }
              if (source_batch)
              {
                record.renderer_pixel_fluid_source_vertex_count =
                    static_cast<uint32_t>(source_batch->vertices.size());
                record.renderer_pixel_fluid_source_index_count =
                    static_cast<uint32_t>(source_batch->indices.size());
              }

              if (gpu_batch)
              {
                record.renderer_pixel_fluid_gpu_vertex_count =
                    gpu_batch->vertexCount;
                record.renderer_pixel_fluid_gpu_index_count =
                    gpu_batch->indexCount;
                record.renderer_pixel_fluid_gpu_index_count_gl =
                    static_cast<uint32_t>(std::max(gpu_batch->indexCountGl, 0));
                record.renderer_pixel_fluid_gpu_batch_index =
                    static_cast<int32_t>(gpu_batch->batchIndex);
                record.renderer_pixel_fluid_gpu_batch_vector_index =
                    static_cast<int32_t>(gpu_batch_index);
                record.renderer_pixel_fluid_gpu_vbo_byte_offset =
                    static_cast<uint64_t>(gpu_batch->vboByteOffset);
                record.renderer_pixel_fluid_gpu_ebo_byte_offset =
                    static_cast<uint64_t>(gpu_batch->eboByteOffset);
                record.renderer_pixel_fluid_gpu_compact_active =
                    mdi_transparent_pass.GpuCompactActive ? 1u : 0u;
                record.renderer_mdi_resident_pass_flags |= 1u << 2;
                record.renderer_mdi_command_count = 1;
                record.renderer_mdi_index_count =
                    static_cast<uint32_t>(gpu_batch->indexCountGl);
                if (gpu_batch->drawInstanceCount > 0)
                {
                  record.renderer_mdi_visible_pass_flags |= 1u << 2;
                  record.renderer_mdi_visible_command_count = 1;
                  record.renderer_mdi_visible_index_count =
                      static_cast<uint32_t>(gpu_batch->indexCountGl);
                }
                record.renderer_mdi_first_block_id =
                    static_cast<uint16_t>(gpu_batch->blockId);
                record.renderer_mdi_payload_flags |= 1u << 0;
                if (gpu_batch->pooled)
                {
                  record.renderer_mdi_payload_flags |= 1u << 1;
                }
                if (source_batch)
                {
                  record.renderer_pixel_fluid_payload_check_attempted = 1;
                  record.renderer_mdi_payload_flags |= 1u << 2;
                  const bool vertex_count_matches =
                      gpu_batch->vertexCount == source_batch->vertices.size();
                  const bool index_count_matches =
                      gpu_batch->indexCount == source_batch->indices.size() &&
                      gpu_batch->indexCountGl ==
                          static_cast<GLsizei>(source_batch->indices.size());
                  record.renderer_pixel_fluid_vertex_count_matches =
                      vertex_count_matches ? 1u : 0u;
                  record.renderer_pixel_fluid_index_count_matches =
                      index_count_matches ? 1u : 0u;
                  const GLuint vertex_buffer =
                      gpu_batch->pooled ? mdi_transparent_pass.poolVbo
                                        : gpu_batch->vbo;
                  const GLuint index_buffer = gpu_batch->pooled
                                                  ? mdi_transparent_pass.poolEbo
                                                  : gpu_batch->ebo;
                  GLint old_copy_read_buffer = 0;
                  glGetIntegerv(GL_COPY_READ_BUFFER_BINDING,
                                &old_copy_read_buffer);
                  if (vertex_count_matches && vertex_buffer != 0 &&
                      !source_batch->vertices.empty())
                  {
                    std::vector<GreedyMeshVertex> gpu_vertices(
                        source_batch->vertices.size());
                    const GLintptr vertex_offset =
                        gpu_batch->pooled
                            ? static_cast<GLintptr>(gpu_batch->vboByteOffset)
                            : 0;
                    glBindBuffer(GL_COPY_READ_BUFFER, vertex_buffer);
                    GLint64 vertex_buffer_size = 0;
                    glGetBufferParameteri64v(GL_COPY_READ_BUFFER,
                                             GL_BUFFER_SIZE,
                                             &vertex_buffer_size);
                    record.renderer_pixel_fluid_gpu_vbo_buffer_bytes =
                        static_cast<uint64_t>(
                            std::max<GLint64>(vertex_buffer_size, 0));
                    const size_t vertex_read_bytes =
                        gpu_vertices.size() * sizeof(GreedyMeshVertex);
                    const bool vertex_readback_in_bounds =
                        vertex_offset >= 0 && vertex_buffer_size >= 0 &&
                        static_cast<uint64_t>(vertex_offset) <=
                            static_cast<uint64_t>(vertex_buffer_size) &&
                        vertex_read_bytes <=
                            static_cast<uint64_t>(vertex_buffer_size) -
                                static_cast<uint64_t>(vertex_offset);
                    if (vertex_readback_in_bounds)
                    {
                      glGetBufferSubData(
                          GL_COPY_READ_BUFFER, vertex_offset,
                          static_cast<GLsizeiptr>(vertex_read_bytes),
                          gpu_vertices.data());
                      record
                          .renderer_pixel_fluid_vertex_payload_readback_valid =
                          1;
                      if (std::memcmp(gpu_vertices.data(),
                                      source_batch->vertices.data(),
                                      vertex_read_bytes) == 0)
                      {
                        record.renderer_pixel_fluid_vertex_payload_matches = 1;
                        record.renderer_mdi_payload_flags |= 1u << 3;
                      }
                      else
                      {
                        const auto *gpu_bytes =
                            reinterpret_cast<const unsigned char *>(
                                gpu_vertices.data());
                        const auto *source_bytes =
                            reinterpret_cast<const unsigned char *>(
                                source_batch->vertices.data());
                        for (size_t byte = 0; byte < vertex_read_bytes; ++byte)
                        {
                          if (gpu_bytes[byte] != source_bytes[byte])
                          {
                            record
                                .renderer_pixel_fluid_vertex_payload_first_mismatch_byte =
                                static_cast<int32_t>(byte);
                            break;
                          }
                        }
                      }
                    }
                  }
                  if (index_count_matches && index_buffer != 0 &&
                      !source_batch->indices.empty())
                  {
                    std::vector<uint32_t> gpu_indices(
                        source_batch->indices.size());
                    const GLintptr index_offset =
                        gpu_batch->pooled
                            ? static_cast<GLintptr>(gpu_batch->eboByteOffset)
                            : 0;
                    glBindBuffer(GL_COPY_READ_BUFFER, index_buffer);
                    GLint64 index_buffer_size = 0;
                    glGetBufferParameteri64v(GL_COPY_READ_BUFFER,
                                             GL_BUFFER_SIZE,
                                             &index_buffer_size);
                    record.renderer_pixel_fluid_gpu_ebo_buffer_bytes =
                        static_cast<uint64_t>(
                            std::max<GLint64>(index_buffer_size, 0));
                    const size_t index_read_bytes =
                        gpu_indices.size() * sizeof(uint32_t);
                    const bool index_readback_in_bounds =
                        index_offset >= 0 && index_buffer_size >= 0 &&
                        static_cast<uint64_t>(index_offset) <=
                            static_cast<uint64_t>(index_buffer_size) &&
                        index_read_bytes <=
                            static_cast<uint64_t>(index_buffer_size) -
                                static_cast<uint64_t>(index_offset);
                    if (index_readback_in_bounds)
                    {
                      glGetBufferSubData(
                          GL_COPY_READ_BUFFER, index_offset,
                          static_cast<GLsizeiptr>(index_read_bytes),
                          gpu_indices.data());
                      record.renderer_pixel_fluid_index_payload_readback_valid =
                          1;
                      if (std::memcmp(gpu_indices.data(),
                                      source_batch->indices.data(),
                                      index_read_bytes) == 0)
                      {
                        record.renderer_pixel_fluid_index_payload_matches = 1;
                        record.renderer_mdi_payload_flags |= 1u << 4;
                      }
                      else
                      {
                        for (size_t index = 0; index < gpu_indices.size();
                             ++index)
                        {
                          if (gpu_indices[index] !=
                              source_batch->indices[index])
                          {
                            record
                                .renderer_pixel_fluid_index_payload_first_mismatch =
                                static_cast<int32_t>(index);
                            record
                                .renderer_pixel_fluid_index_payload_source_value =
                                source_batch->indices[index];
                            record
                                .renderer_pixel_fluid_index_payload_gpu_value =
                                gpu_indices[index];
                            break;
                          }
                        }
                      }
                    }
                  }
                  glBindBuffer(GL_COPY_READ_BUFFER,
                               static_cast<GLuint>(old_copy_read_buffer));
                }

                if (gpu_batch->pooled &&
                    mdi_transparent_pass.GpuCompactActive &&
                    mdi_transparent_pass.IndirectCmdsBuffer != 0)
                {
                  DrawElementsIndirectCommand command{};
                  GLint old_copy_read_buffer = 0;
                  glGetIntegerv(GL_COPY_READ_BUFFER_BINDING,
                                &old_copy_read_buffer);
                  glBindBuffer(GL_COPY_READ_BUFFER,
                               mdi_transparent_pass.IndirectCmdsBuffer);
                  glGetBufferSubData(
                      GL_COPY_READ_BUFFER,
                      static_cast<GLintptr>(gpu_batch_index * sizeof(command)),
                      static_cast<GLsizeiptr>(sizeof(command)), &command);
                  glBindBuffer(GL_COPY_READ_BUFFER,
                               static_cast<GLuint>(old_copy_read_buffer));
                  record.renderer_mdi_command_flags |= 1u << 0;
                  record.renderer_mdi_command_instance_count =
                      command.instanceCount;
                  record.renderer_mdi_command_first_index = command.firstIndex;
                  record.renderer_mdi_command_base_vertex = command.baseVertex;
                  const uint32_t expected_first_index = static_cast<uint32_t>(
                      gpu_batch->eboByteOffset / sizeof(uint32_t));
                  const int32_t expected_base_vertex = static_cast<int32_t>(
                      gpu_batch->vboByteOffset / sizeof(GreedyMeshVertex));
                  if (command.count ==
                          static_cast<uint32_t>(gpu_batch->indexCountGl) &&
                      command.firstIndex == expected_first_index &&
                      command.baseVertex == expected_base_vertex &&
                      command.baseInstance ==
                          (mdi_transparent_pass.IndirectUsesLightRows
                               ? gpu_batch_index
                               : 0))
                  {
                    record.renderer_mdi_command_flags |= 1u << 1;
                  }
                  if (command.instanceCount == gpu_batch->drawInstanceCount)
                  {
                    record.renderer_mdi_command_flags |= 1u << 2;
                  }
                }
              }
            }
          }
        }
      }
      // Preserve the valid bit and pack seven bits of tile coverage in the
      // upper bits; FramePerfMonitor emits both as separate JSON fields.
      const uint8_t surface_valid =
          record.renderer_pixel_surface_valid != 0 ? 1u : 0u;
      record.renderer_pixel_surface_valid =
          static_cast<uint8_t>(surface_valid | (coverage7 << 1u));
      UJobStageTrace::NoteVisualBlack(record);
    }
  }
}

void NoteFrustumCoverageGaps(
    UWorld &world, const UUnderwaterFogPass &fog_pass,
    const UChunkMeshCache &cache, const Frustum &frustum,
    const glm::vec3 &camera_position,
    const std::vector<GreedyBatchRef> &opaque_refs,
    const std::vector<GreedyBatchRef> &transparent_refs,
    const std::vector<GreedyBatchRef> &ready_opaque_refs,
    const std::vector<GreedyBatchRef> &ready_transparent_refs,
    GreedyGpuPassCache &mdi_opaque_pass, GreedyGpuPassCache &mdi_cutout_pass,
    GreedyGpuPassCache &mdi_transparent_pass, UMdiVertexPoolStore *mdi_store,
    const std::map<size_t, UTextureCube> &textures,
    const glm::mat4 &view_projection, const glm::mat4 &view,
    const glm::mat4 &projection, const OpaquePixelProbeCapture &opaque_capture,
    const std::vector<PackedOpaqueDrawTrace> &packed_draw_trace)
{
  if (!UJobStageTrace::VisualBlackTraceEnabled() || !opaque_capture.active)
  {
    return;
  }
  const uint64_t frame_epoch = world.GetStreamingFrameEpoch();
  // GPU compact culling keeps the SSBO result on-device and leaves the CPU
  // mirror stale. On this opt-in diagnostic sample only, read back visibility
  // so the trace reports the command that was actually submitted this frame.
  if (mdi_store)
  {
    mdi_store->SyncCompactVisToCpu(mdi_opaque_pass);
    mdi_store->SyncCompactVisToCpu(mdi_cutout_pass);
    mdi_store->SyncCompactVisToCpu(mdi_transparent_pass);
  }
  CaptureTransparentPixelProbe(
      world, fog_pass, *GetProbeFluidMap(), cache, opaque_refs, transparent_refs,
      ready_transparent_refs, mdi_opaque_pass, mdi_cutout_pass,
      mdi_transparent_pass, textures, view_projection, view, projection,
      camera_position, frame_epoch, opaque_capture, packed_draw_trace);

  std::unordered_set<glm::ivec3, IVec3Hash> draw_refs;
  draw_refs.reserve(opaque_refs.size() + transparent_refs.size() +
                    cache.GetGpuPackedOpaqueRefs().size() +
                    cache.GetGpuPackedTransparentRefs().size());
  std::unordered_set<glm::ivec3, IVec3Hash> cpu_refs;
  cpu_refs.reserve(opaque_refs.size() + transparent_refs.size());
  for (const GreedyBatchRef &ref : opaque_refs)
  {
    draw_refs.insert(ref.chunkCoord);
    cpu_refs.insert(ref.chunkCoord);
  }
  std::unordered_set<glm::ivec3, IVec3Hash> ready_refs;
  ready_refs.reserve(ready_opaque_refs.size() + ready_transparent_refs.size());
  for (const GreedyBatchRef &ref : ready_opaque_refs)
  {
    ready_refs.insert(ref.chunkCoord);
  }
  for (const GreedyBatchRef &ref : ready_transparent_refs)
  {
    ready_refs.insert(ref.chunkCoord);
  }
  for (const GreedyBatchRef &ref : transparent_refs)
  {
    draw_refs.insert(ref.chunkCoord);
    cpu_refs.insert(ref.chunkCoord);
  }
  std::unordered_set<glm::ivec3, IVec3Hash> packed_refs;
  packed_refs.reserve(cache.GetGpuPackedOpaqueRefs().size() +
                      cache.GetGpuPackedTransparentRefs().size());
  const glm::ivec3 camera_chunk = UChunkManager::WorldToChunk(
      glm::ivec3(static_cast<int>(std::floor(camera_position.x)),
                 static_cast<int>(std::floor(camera_position.y)),
                 static_cast<int>(std::floor(camera_position.z))));
  for (const GpuPackedChunkRef &ref : cache.GetGpuPackedOpaqueRefs())
  {
    if (!InPackedDrawRange(ref.chunkCoord, camera_chunk,
                           world.GetEffectiveRenderDistance()))
    {
      continue;
    }
    draw_refs.insert(ref.chunkCoord);
    packed_refs.insert(ref.chunkCoord);
    if (world.IsChunkSliceRenderReady(ref.chunkCoord))
    {
      ready_refs.insert(ref.chunkCoord);
    }
  }
  for (const GpuPackedChunkRef &ref : cache.GetGpuPackedTransparentRefs())
  {
    draw_refs.insert(ref.chunkCoord);
    packed_refs.insert(ref.chunkCoord);
    if (world.IsChunkSliceRenderReady(ref.chunkCoord))
    {
      ready_refs.insert(ref.chunkCoord);
    }
  }

  struct PeakTarget
  {
    glm::ivec3 coord{0};
    uint8_t sample_kind{0};
  };
  struct Candidate
  {
    glm::ivec3 coord{0};
    // 1=no drawable mesh, 2=drawable mesh missing from CPU/packed refs,
    // 3=CPU/packed ref rejected by render-ready gate, 4=ready ref sampled to
    // inspect its actual MDI command after culling.
    uint8_t state{0};
    uint8_t peak_kind{0};
    bool drawable{false};
    bool exact_frustum{false};
    bool resident{true};
    float distance_sq{0.0f};
  };
  std::vector<Candidate> candidates;
  candidates.reserve(64);
  auto &chunks = world.GetBlockWorld().GetChunkManager();
  uint32_t resident_non_air_chunk_count = 0;
  uint32_t exact_frustum_candidate_count = 0;

  struct PeakFrustumSummary
  {
    const Frustum *frustum{nullptr};
    const glm::vec3 *camera_position{nullptr};
    std::vector<PeakTarget> targets;
    uint16_t no_drawable_count{0};
    uint16_t no_drawable_in_view_count{0};
    uint16_t unowned_count{0};
    uint16_t unowned_in_view_count{0};
  } peak_frustum_summary{&frustum, &camera_position};
  const auto count_peak_frustum_membership =
      [](const VisualBlackTraceRecord &peak, void *opaque)
  {
    auto *summary = static_cast<PeakFrustumSummary *>(opaque);
    if (!summary || !summary->frustum || !summary->camera_position)
    {
      return;
    }
    const glm::ivec3 coord(peak.cx, peak.cy, peak.cz);
    const bool in_exact_frustum = summary->frustum->IntersectsAABB(
        ChunkAABBMin(coord), ChunkAABBMax(coord), *summary->camera_position);
    if (peak.sample_kind == 12)
    {
      ++summary->no_drawable_count;
      summary->no_drawable_in_view_count += in_exact_frustum;
    }
    else if (peak.sample_kind == 13)
    {
      ++summary->unowned_count;
      summary->unowned_in_view_count += in_exact_frustum;
    }
    const auto existing = std::find_if(
        summary->targets.begin(), summary->targets.end(),
        [&](const PeakTarget &target) { return target.coord == coord; });
    if (existing == summary->targets.end())
    {
      summary->targets.push_back({coord, peak.sample_kind});
    }
    else if (existing->sample_kind != 12 && peak.sample_kind == 12)
    {
      existing->sample_kind = peak.sample_kind;
    }
  };
  UJobStageTrace::ForEachCameraBandPeakTraceForFrame(
      frame_epoch, count_peak_frustum_membership, &peak_frustum_summary);

  chunks.ForEachChunk(
      [&](const UChunk &chunk)
      {
        if (chunk.IsAirOnly() || chunk.GetNonAirCount() == 0)
        {
          return;
        }
        ++resident_non_air_chunk_count;
        const glm::ivec3 coord = chunk.GetCoord();
        // This probe answers whether geometry is actually inside the camera
        // clip volume. The runtime chunk culler intentionally skips
        // near/top/bottom planes and may admit by distance, which is useful for
        // avoiding false negatives in draw submission but too permissive for a
        // visual-gap census.
        const bool exact_frustum = frustum.IntersectsAABB(
            ChunkAABBMin(coord), ChunkAABBMax(coord), camera_position);
        const auto peak_target = std::find_if(
            peak_frustum_summary.targets.begin(),
            peak_frustum_summary.targets.end(),
            [&](const PeakTarget &target) { return target.coord == coord; });
        const uint8_t peak_kind =
            peak_target == peak_frustum_summary.targets.end()
                ? 0u
                : peak_target->sample_kind;
        if (!exact_frustum && peak_kind == 0)
        {
          return;
        }
        if (exact_frustum)
        {
          ++exact_frustum_candidate_count;
        }
        const bool drawable = cache.HasDrawableGreedyMesh(coord);
        const glm::vec3 center =
            (ChunkAABBMin(coord) + ChunkAABBMax(coord)) * 0.5f;
        const bool in_draw_refs = draw_refs.count(coord) != 0;
        const bool in_ready_refs = ready_refs.count(coord) != 0;
        const uint8_t state = in_ready_refs  ? 4u
                              : in_draw_refs ? 3u
                              : drawable     ? 2u
                                             : 1u;
        candidates.push_back(
            {coord, state, peak_kind, drawable, exact_frustum, true,
             glm::dot(center - camera_position, center - camera_position)});
      });
  for (const PeakTarget &target : peak_frustum_summary.targets)
  {
    const bool already_added = std::any_of(
        candidates.begin(), candidates.end(), [&](const Candidate &candidate)
        { return candidate.coord == target.coord; });
    if (already_added)
    {
      continue;
    }
    const glm::vec3 center =
        (ChunkAABBMin(target.coord) + ChunkAABBMax(target.coord)) * 0.5f;
    candidates.push_back(
        {target.coord, 0u, target.sample_kind, false,
         frustum.IntersectsAABB(ChunkAABBMin(target.coord),
                                ChunkAABBMax(target.coord), camera_position),
         false, glm::dot(center - camera_position, center - camera_position)});
  }

  constexpr size_t kMaxFrustumCoverageTraces = 12;
  constexpr size_t kMaxFrustumCoverageTracesPerState = 3;
  std::sort(candidates.begin(), candidates.end(),
            [](const Candidate &a, const Candidate &b)
            { return a.distance_sq < b.distance_sq; });
  // Keep nearest examples from each pipeline failure stage. Without this
  // quota, many draw-list gate rejects could starve samples where non-air
  // voxel data has no drawable mesh at all.
  std::array<size_t, 5> sampled_per_state{};
  std::vector<Candidate> sampled_candidates;
  sampled_candidates.reserve(kMaxFrustumCoverageTraces +
                             peak_frustum_summary.targets.size());
  size_t sampled_peak_target_count = 0;
  for (const Candidate &candidate : candidates)
  {
    if (candidate.peak_kind == 0)
    {
      continue;
    }
    sampled_candidates.push_back(candidate);
    ++sampled_peak_target_count;
  }
  for (const Candidate &candidate : candidates)
  {
    if (candidate.peak_kind != 0)
    {
      continue;
    }
    if (candidate.state == 0 || candidate.state >= sampled_per_state.size())
    {
      continue;
    }
    size_t &state_count = sampled_per_state[candidate.state];
    if (state_count >= kMaxFrustumCoverageTracesPerState)
    {
      continue;
    }
    ++state_count;
    sampled_candidates.push_back(candidate);
    if (sampled_candidates.size() - sampled_peak_target_count >=
        kMaxFrustumCoverageTraces)
    {
      break;
    }
  }
  const size_t sampled_generic_candidate_count =
      sampled_candidates.size() - sampled_peak_target_count;
  const glm::ivec3 focus =
      UChunkManager::WorldToChunk(world.GetPreferredLoadFocusBlock());

  GLint viewport[4] = {0, 0, 0, 0};
  glGetIntegerv(GL_VIEWPORT, viewport);
  const auto fill_projected_screen_rect =
      [&](const glm::ivec3 &coord, VisualBlackTraceRecord &record)
  {
    record.renderer_viewport_width = viewport[2];
    record.renderer_viewport_height = viewport[3];
    const glm::vec3 aabb_min = ChunkAABBMin(coord);
    const glm::vec3 aabb_max = ChunkAABBMax(coord);
    float min_ndc_x = std::numeric_limits<float>::max();
    float min_ndc_y = std::numeric_limits<float>::max();
    float max_ndc_x = std::numeric_limits<float>::lowest();
    float max_ndc_y = std::numeric_limits<float>::lowest();
    for (int corner = 0; corner < 8; ++corner)
    {
      const glm::vec3 point((corner & 1) ? aabb_max.x : aabb_min.x,
                            (corner & 2) ? aabb_max.y : aabb_min.y,
                            (corner & 4) ? aabb_max.z : aabb_min.z);
      const glm::vec4 clip = view_projection * glm::vec4(point, 1.0f);
      if (!(clip.w > 1.0e-5f))
      {
        continue;
      }
      const float ndc_x = clip.x / clip.w;
      const float ndc_y = clip.y / clip.w;
      if (!std::isfinite(ndc_x) || !std::isfinite(ndc_y))
      {
        continue;
      }
      ++record.renderer_projected_corner_count;
      min_ndc_x = std::min(min_ndc_x, ndc_x);
      min_ndc_y = std::min(min_ndc_y, ndc_y);
      max_ndc_x = std::max(max_ndc_x, ndc_x);
      max_ndc_y = std::max(max_ndc_y, ndc_y);
    }
    if (record.renderer_projected_corner_count == 0 || viewport[2] <= 0 ||
        viewport[3] <= 0 || max_ndc_x < -1.0f || min_ndc_x > 1.0f ||
        max_ndc_y < -1.0f || min_ndc_y > 1.0f)
    {
      return;
    }
    min_ndc_x = std::clamp(min_ndc_x, -1.0f, 1.0f);
    max_ndc_x = std::clamp(max_ndc_x, -1.0f, 1.0f);
    min_ndc_y = std::clamp(min_ndc_y, -1.0f, 1.0f);
    max_ndc_y = std::clamp(max_ndc_y, -1.0f, 1.0f);
    record.renderer_projected_screen_min_x =
        viewport[0] +
        static_cast<int>(std::floor((min_ndc_x * 0.5f + 0.5f) * viewport[2]));
    record.renderer_projected_screen_max_x =
        viewport[0] +
        static_cast<int>(std::ceil((max_ndc_x * 0.5f + 0.5f) * viewport[2]));
    // Captured PNG coordinates use a top-left origin.
    record.renderer_projected_screen_min_y =
        viewport[1] + static_cast<int>(std::floor(
                          (1.0f - (max_ndc_y * 0.5f + 0.5f)) * viewport[3]));
    record.renderer_projected_screen_max_y =
        viewport[1] + static_cast<int>(std::ceil(
                          (1.0f - (min_ndc_y * 0.5f + 0.5f)) * viewport[3]));
    record.renderer_projected_screen_rect_valid = 1u;
  };

  VisualBlackTraceRecord summary{};
  summary.sample_kind = 15;
  summary.focus_cx = focus.x;
  summary.focus_cz = focus.z;
  summary.camera_x = static_cast<int32_t>(std::floor(camera_position.x));
  summary.camera_y = static_cast<int32_t>(std::floor(camera_position.y));
  summary.camera_z = static_cast<int32_t>(std::floor(camera_position.z));
  summary.frame_epoch = frame_epoch;
  summary.renderer_cpu_index_count = resident_non_air_chunk_count;
  summary.renderer_gpu_quad_count = exact_frustum_candidate_count;
  summary.renderer_mdi_command_count = static_cast<uint16_t>(
      std::min<size_t>(sampled_generic_candidate_count, 0xffffu));
  summary.renderer_mdi_visible_command_count =
      static_cast<uint16_t>(std::count_if(
          sampled_candidates.begin(), sampled_candidates.end(),
          [](const Candidate &candidate)
          { return candidate.peak_kind == 0 && candidate.drawable; }));
  summary.frustum_peak_no_drawable_slice_count =
      peak_frustum_summary.no_drawable_count;
  summary.frustum_peak_no_drawable_in_view_count =
      peak_frustum_summary.no_drawable_in_view_count;
  summary.frustum_peak_unowned_slice_count = peak_frustum_summary.unowned_count;
  summary.frustum_peak_unowned_in_view_count =
      peak_frustum_summary.unowned_in_view_count;
  summary.flags = opaque_capture.active ? 1u : 0u;
  UJobStageTrace::NoteVisualBlack(summary);

  for (const Candidate &candidate : sampled_candidates)
  {
    const glm::ivec3 coord = candidate.coord;
    const UChunk *chunk = chunks.GetChunk(coord);
    if (!chunk)
    {
      if (candidate.peak_kind != 0)
      {
        VisualBlackTraceRecord record{};
        record.sample_kind = 16;
        record.focus_state = candidate.state;
        record.camera_band_peak_kind = candidate.peak_kind;
        record.cx = coord.x;
        record.cy = coord.y;
        record.cz = coord.z;
        record.focus_cx = focus.x;
        record.focus_cz = focus.z;
        record.camera_x = static_cast<int32_t>(std::floor(camera_position.x));
        record.camera_y = static_cast<int32_t>(std::floor(camera_position.y));
        record.camera_z = static_cast<int32_t>(std::floor(camera_position.z));
        record.frame_epoch = frame_epoch;
        record.renderer_target_resident = 0u;
        record.renderer_exact_frustum_intersects =
            candidate.exact_frustum ? 1u : 0u;
        fill_projected_screen_rect(coord, record);
        UJobStageTrace::NoteVisualBlack(record);
      }
      continue;
    }
    const glm::ivec2 column(coord.x, coord.z);
    const bool in_draw_refs = draw_refs.count(coord) != 0;
    const bool in_cpu_refs = cpu_refs.count(coord) != 0;
    const bool in_packed_refs = packed_refs.count(coord) != 0;
    const bool satisfying = cache.HasMeshSatisfyingColumnReady(coord);
    const bool draw_ready = ready_refs.count(coord) != 0;
    const ColumnRenderableState column_state =
        world.GetColumnRenderableState(column);

    VisualBlackTraceRecord record{};
    record.sample_kind = candidate.peak_kind == 0 ? 8u : 16u;
    record.focus_state = candidate.state;
    record.camera_band_peak_kind = candidate.peak_kind;
    record.renderer_target_resident = 1u;
    record.renderer_exact_frustum_intersects =
        candidate.exact_frustum ? 1u : 0u;
    record.cx = coord.x;
    record.cy = coord.y;
    record.cz = coord.z;
    record.focus_cx = focus.x;
    record.focus_cz = focus.z;
    record.camera_x = static_cast<int32_t>(std::floor(camera_position.x));
    record.camera_y = static_cast<int32_t>(std::floor(camera_position.y));
    record.camera_z = static_cast<int32_t>(std::floor(camera_position.z));
    record.frame_epoch = frame_epoch;
    record.stable_published_face_debt =
        world.HasStablePublishedFaceDebt(coord) ? 1u : 0u;
    if (candidate.peak_kind != 0)
    {
      fill_projected_screen_rect(coord, record);
    }
    record.non_air_blocks = chunk->GetNonAirCount();
    record.chunk_content_revision = chunk->GetContentRevision();
    record.incarnation = chunk->GetIncarnation();
    record.mesh_revision = cache.GetChunkMeshRevision(coord);
    record.draw_gate_ready = draw_ready ? 1u : 0u;
    // Bit 0=drawable mesh, 1=column-satisfying mesh, 2=live GPU mesh,
    // 3=prepared CPU ref, 4=passed the render-ready gate, 5=GPU-packed ref.
    record.renderer_gate_flags =
        (candidate.drawable ? 1u : 0u) | (satisfying ? 1u << 1 : 0u) |
        (cache.HasLiveGpuDraw(coord) ? 1u << 2 : 0u) |
        (in_cpu_refs ? 1u << 3 : 0u) | (draw_ready ? 1u << 4 : 0u) |
        (in_packed_refs ? 1u << 5 : 0u);
    record.renderer_runtime_cull_visible =
        frustum.IntersectsChunkAABB(ChunkAABBMin(coord), ChunkAABBMax(coord),
                                    camera_position, cache.MaxCullDistance(),
                                    cache.UseHorizontalCullDistance())
            ? 1u
            : 0u;
    record.renderer_gpu_resident_marker =
        cache.QueryGreedyGpuResident(coord) ? 1u : 0u;
    record.renderer_gpu_slot_quad_count = static_cast<uint32_t>(
        std::max(0, cache.QueryGreedyGpuQuadCount(coord)));
    auto collect_mdi_state =
        [&](const GreedyGpuPassCache &pass, uint8_t pass_bit)
    {
      for (const GreedyGpuBatch &batch : pass.batches)
      {
        if (batch.chunkCoord != coord || batch.indexCountGl <= 0)
        {
          continue;
        }
        record.renderer_mdi_resident_pass_flags |= pass_bit;
        ++record.renderer_mdi_command_count;
        record.renderer_mdi_index_count +=
            static_cast<uint32_t>(batch.indexCountGl);
        if (record.renderer_mdi_first_block_id == 0xffffu)
        {
          record.renderer_mdi_first_block_id =
              static_cast<uint16_t>(batch.blockId);
        }
        if (batch.drawInstanceCount == 0)
        {
          continue;
        }
        record.renderer_mdi_visible_pass_flags |= pass_bit;
        ++record.renderer_mdi_visible_command_count;
        record.renderer_mdi_visible_index_count +=
            static_cast<uint32_t>(batch.indexCountGl);
      }
    };
    collect_mdi_state(mdi_opaque_pass, 1u << 0);
    collect_mdi_state(mdi_cutout_pass, 1u << 1);
    collect_mdi_state(mdi_transparent_pass, 1u << 2);
    if (candidate.peak_kind == 0 &&
        record.renderer_mdi_first_block_id != 0xffffu)
    {
      const auto texture_it = textures.find(
          static_cast<size_t>(record.renderer_mdi_first_block_id));
      record.renderer_texture_ready =
          texture_it != textures.end() && texture_it->second.GetTextureId() != 0
              ? 1u
              : 0u;

      bool has_source_vertex = false;
      const GreedyMeshBatch *source_batch = nullptr;
      auto collect_source_light = [&](const std::vector<GreedyBatchRef> &refs)
      {
        for (const GreedyBatchRef &ref : refs)
        {
          if (ref.chunkCoord != coord)
          {
            continue;
          }
          const GreedyMeshBatch *source = cache.TryGetGreedyBatch(ref);
          if (!source ||
              source->blockId !=
                  static_cast<BlockId>(record.renderer_mdi_first_block_id))
          {
            continue;
          }
          if (!source_batch)
          {
            source_batch = source;
          }
          record.renderer_source_index_count +=
              static_cast<uint32_t>(source->indices.size());
          record.renderer_source_vertex_count +=
              static_cast<uint32_t>(source->vertices.size());
          for (const GreedyMeshVertex &vertex : source->vertices)
          {
            const int face = static_cast<int>(vertex.faceIndex + 0.5f);
            if (face >= 0 && face < 6)
            {
              record.renderer_source_face_mask |=
                  static_cast<uint8_t>(1u << face);
              if (face == 4)
              {
                ++record.renderer_source_top_face_quads;
              }
            }
            if (vertex.lightPreview > 0.5f)
            {
              ++record.renderer_source_light_preview_vertices;
            }
            if (!has_source_vertex)
            {
              record.renderer_source_sky_light_min = vertex.skyLight;
              record.renderer_source_sky_light_max = vertex.skyLight;
              record.renderer_source_block_light_min = vertex.blockLight;
              record.renderer_source_block_light_max = vertex.blockLight;
              has_source_vertex = true;
            }
            else
            {
              record.renderer_source_sky_light_min = std::min(
                  record.renderer_source_sky_light_min, vertex.skyLight);
              record.renderer_source_sky_light_max = std::max(
                  record.renderer_source_sky_light_max, vertex.skyLight);
              record.renderer_source_block_light_min = std::min(
                  record.renderer_source_block_light_min, vertex.blockLight);
              record.renderer_source_block_light_max = std::max(
                  record.renderer_source_block_light_max, vertex.blockLight);
            }
          }
        }
      };
      collect_source_light(opaque_refs);
      collect_source_light(transparent_refs);
      // In GreedyMesher's convention face 4 is +Y and face 5 is -Y. Each
      // top-face quad contributes four source vertices. Store the actual
      // quad count rather than vertex count so the JSON is easy to compare.
      record.renderer_source_top_face_quads /= 4u;

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
      const GreedyGpuPassCache *payload_pass = nullptr;
      const GreedyGpuBatch *payload_batch = nullptr;
      size_t payload_index = 0;
      auto find_payload_batch = [&](const GreedyGpuPassCache &pass)
      {
        for (size_t i = 0; i < pass.batches.size(); ++i)
        {
          const GreedyGpuBatch &batch = pass.batches[i];
          if (batch.chunkCoord == coord && batch.indexCountGl > 0 &&
              batch.blockId ==
                  static_cast<BlockId>(record.renderer_mdi_first_block_id))
          {
            payload_pass = &pass;
            payload_batch = &batch;
            payload_index = i;
            return true;
          }
        }
        return false;
      };
      find_payload_batch(mdi_opaque_pass) ||
          find_payload_batch(mdi_cutout_pass) ||
          find_payload_batch(mdi_transparent_pass);
      if (payload_pass && payload_batch)
      {
        record.renderer_mdi_payload_flags |= 1u << 0;
        if (payload_batch->pooled)
        {
          record.renderer_mdi_payload_flags |= 1u << 1;
        }
        if (source_batch)
        {
          record.renderer_mdi_payload_flags |= 1u << 2;
          const bool vertex_count_matches =
              payload_batch->vertexCount == source_batch->vertices.size();
          const bool index_count_matches =
              payload_batch->indexCount == source_batch->indices.size() &&
              payload_batch->indexCountGl ==
                  static_cast<GLsizei>(source_batch->indices.size());
          const GLuint vertex_buffer = payload_batch->pooled
                                           ? payload_pass->poolVbo
                                           : payload_batch->vbo;
          const GLuint index_buffer = payload_batch->pooled
                                          ? payload_pass->poolEbo
                                          : payload_batch->ebo;
          if (vertex_count_matches && vertex_buffer != 0 &&
              !source_batch->vertices.empty())
          {
            std::vector<GreedyMeshVertex> gpu_vertices(
                source_batch->vertices.size());
            const GLintptr vertex_offset =
                payload_batch->pooled
                    ? static_cast<GLintptr>(payload_batch->vboByteOffset)
                    : 0;
            GLint old_copy_read_buffer = 0;
            glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &old_copy_read_buffer);
            glBindBuffer(GL_COPY_READ_BUFFER, vertex_buffer);
            glGetBufferSubData(
                GL_COPY_READ_BUFFER, vertex_offset,
                static_cast<GLsizeiptr>(gpu_vertices.size() *
                                        sizeof(GreedyMeshVertex)),
                gpu_vertices.data());
            glBindBuffer(GL_COPY_READ_BUFFER,
                         static_cast<GLuint>(old_copy_read_buffer));
            if (std::memcmp(gpu_vertices.data(), source_batch->vertices.data(),
                            gpu_vertices.size() * sizeof(GreedyMeshVertex)) ==
                0)
            {
              record.renderer_mdi_payload_flags |= 1u << 3;
            }
          }
          if (index_count_matches && index_buffer != 0 &&
              !source_batch->indices.empty())
          {
            std::vector<uint32_t> gpu_indices(source_batch->indices.size());
            const GLintptr index_offset =
                payload_batch->pooled
                    ? static_cast<GLintptr>(payload_batch->eboByteOffset)
                    : 0;
            GLint old_copy_read_buffer = 0;
            glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &old_copy_read_buffer);
            glBindBuffer(GL_COPY_READ_BUFFER, index_buffer);
            glGetBufferSubData(
                GL_COPY_READ_BUFFER, index_offset,
                static_cast<GLsizeiptr>(gpu_indices.size() * sizeof(uint32_t)),
                gpu_indices.data());
            glBindBuffer(GL_COPY_READ_BUFFER,
                         static_cast<GLuint>(old_copy_read_buffer));
            if (std::memcmp(gpu_indices.data(), source_batch->indices.data(),
                            gpu_indices.size() * sizeof(uint32_t)) == 0)
            {
              record.renderer_mdi_payload_flags |= 1u << 4;
            }
          }
        }

        if (payload_batch->pooled && payload_pass->GpuCompactActive &&
            payload_pass->IndirectCmdsBuffer != 0)
        {
          DrawElementsIndirectCommand command{};
          GLint old_copy_read_buffer = 0;
          glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &old_copy_read_buffer);
          glBindBuffer(GL_COPY_READ_BUFFER, payload_pass->IndirectCmdsBuffer);
          glGetBufferSubData(
              GL_COPY_READ_BUFFER,
              static_cast<GLintptr>(payload_index * sizeof(command)),
              static_cast<GLsizeiptr>(sizeof(command)), &command);
          glBindBuffer(GL_COPY_READ_BUFFER,
                       static_cast<GLuint>(old_copy_read_buffer));
          record.renderer_mdi_command_flags |= 1u << 0;
          record.renderer_mdi_command_instance_count = command.instanceCount;
          record.renderer_mdi_command_first_index = command.firstIndex;
          record.renderer_mdi_command_base_vertex = command.baseVertex;
          const uint32_t expected_first_index = static_cast<uint32_t>(
              payload_batch->eboByteOffset / sizeof(uint32_t));
          const int32_t expected_base_vertex = static_cast<int32_t>(
              payload_batch->vboByteOffset / sizeof(GreedyMeshVertex));
          if (command.count ==
                  static_cast<uint32_t>(payload_batch->indexCountGl) &&
              command.firstIndex == expected_first_index &&
              command.baseVertex == expected_base_vertex &&
              command.baseInstance ==
                  (payload_pass->IndirectUsesLightRows ? payload_index : 0))
          {
            record.renderer_mdi_command_flags |= 1u << 1;
          }
          if (command.instanceCount == payload_batch->drawInstanceCount)
          {
            record.renderer_mdi_command_flags |= 1u << 2;
          }
        }
      }
#endif
    }
    record.renderer_column_reason = static_cast<uint8_t>(column_state.reason);
    record.renderer_column_draw_ok = column_state.draw_ok ? 1u : 0u;
    record.renderer_column_has_repair_ticket =
        column_state.has_repair_ticket ? 1u : 0u;
    const bool pending_light = world.IsPendingLightBeforeMesh(column);
    const bool relight_queued = world.IsTerrainColumnRelightQueued(column);
    const bool relight_inflight = world.IsAsyncRelightColumnInFlight(column);
    const bool defer_until_lit = cache.IsDeferMeshUntilLit(coord);
    const bool soft_defer_held = cache.IsSoftDeferHeld(coord);
    const bool column_lit_ready =
        world.IsColumnLitReady(glm::ivec3(column.x, 0, column.y));
    const bool lit_gate_required = world.RequiresLightingLitGate();
    record.relight_owner_flags =
        (pending_light ? 1u << 0 : 0u) | (relight_queued ? 1u << 1 : 0u) |
        (relight_inflight ? 1u << 2 : 0u) | (defer_until_lit ? 1u << 3 : 0u) |
        (soft_defer_held ? 1u << 4 : 0u) | (column_lit_ready ? 1u << 5 : 0u) |
        (lit_gate_required ? 1u << 6 : 0u) |
        (column_state.has_repair_ticket ? 1u << 7 : 0u);
    const auto &flow_scheduler = world.GetColumnFlowExecutor().Scheduler();
    record.column_flow_ticket_flags =
        (flow_scheduler.Contains(column, ColumnWorkKind::RelightThenMesh)
             ? 1u << 0
             : 0u) |
        (flow_scheduler.Contains(column, ColumnWorkKind::FirstMesh) ? 1u << 1
                                                                    : 0u) |
        (flow_scheduler.Contains(column, ColumnWorkKind::RemeshSeam) ? 1u << 2
                                                                     : 0u) |
        (flow_scheduler.Contains(column, ColumnWorkKind::PromoteRelight)
             ? 1u << 3
             : 0u);
    record.column_emerge_stage = static_cast<uint8_t>(column_state.stage);
    const MeshPublishRevs published = cache.GetMeshPublishRevs(coord);
    record.published_geom_rev = published.geom_rev;
    record.published_light_rev = published.light_rev;
    record.meshed_light_rev = cache.GetMeshedLightRevision(coord);
    record.field_light_rev = chunk->GetLightFieldRevision();
    record.mesh_dirty_queue_kind = cache.GetDirtyQueueTrace(
        coord, record.mesh_dirty_queue_index, record.mesh_dirty_queue_size);
    record.mesh_dirty_queue_age_frames = cache.GetDirtyQueueAgeFrames(coord);
    const double demand_sample_now_ms = VisualObligationNowMs();
    if (const ChunkRenderDemandRecord *demand =
            cache.GetRenderDemandStore().Find(coord))
    {
      record.world_epoch = demand->world_epoch;
      record.demand_incarnation = demand->incarnation;
      record.attempt_id =
          demand->has_active_attempt ? demand->active_attempt_id : 0;
      record.desired_geom_rev = demand->desired_geom_rev;
      record.desired_light_rev = demand->desired_light_rev;
      record.active_stage = static_cast<uint8_t>(demand->active_stage);
      const bool has_attempt_timestamp =
          demand->has_active_attempt && demand->attempt_created_ms > 0.0;
      record.demand_attempt_age_ms =
          has_attempt_timestamp
              ? std::max(0.0, demand_sample_now_ms - demand->attempt_created_ms)
              : 0.0;
      record.demand_progress_age_ms =
          demand->last_progress_ms > 0.0
              ? std::max(0.0, demand_sample_now_ms - demand->last_progress_ms)
              : 0.0;
    }
    UJobStageTrace::WatchVisualChunk(coord.x, coord.y, coord.z);
    UJobStageTrace::NoteVisualBlack(record);
  }
}

} // namespace cutum::render_diagnostics
