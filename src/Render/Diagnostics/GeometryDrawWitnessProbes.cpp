#include "Render/Diagnostics/GeometryForensicProbes.h"
#include "Core/Platform/Log.h"
#include "Render/Engine/MdiVertexPoolStore.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/Lighting/SectionLightDrawTable.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Mesh/GreedyMeshVertex.h"
#include "World/Diagnostics/JobStageTrace.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <glm/gtc/type_ptr.hpp>
#include <limits>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace cutum::render_diagnostics
{
namespace
{
const UFluidSurfaceMap *g_probe_fluid_map = nullptr;
} // namespace

void SetProbeFluidMap(const UFluidSurfaceMap *map) noexcept
{
  g_probe_fluid_map = map;
}

const UFluidSurfaceMap *GetProbeFluidMap() noexcept
{
  return g_probe_fluid_map;
}

bool DebugTransparentFragmentMarkerEnabled(const glm::vec3 &camera_position)
{
  static const bool enabled = []()
  {
    const char *value = std::getenv("CUBA_DEBUG_MARK_TRANSPARENT_FRAGMENTS");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
  }();
  return enabled && FluidRenderDiagnosticWindowContains(camera_position);
}

bool PixelProbeGpuRangeWitnessEnabled()
{
  static const bool enabled = []()
  {
    const char *value =
        std::getenv("CUBA_VISUAL_BLACK_TRACE_GPU_RANGE_WITNESS");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
  }();
  return enabled;
}

bool PixelProbeGpuDrawStateWindowContains(const glm::vec3 &camera_position)
{
  if (!PixelProbeGpuRangeWitnessEnabled())
  {
    return false;
  }
  static const float min_x =
      ReadPixelProbeEnvFloat("CUBA_VISUAL_BLACK_TRACE_PIXEL_MIN_X",
                             -std::numeric_limits<float>::infinity());
  static const float max_x =
      ReadPixelProbeEnvFloat("CUBA_VISUAL_BLACK_TRACE_PIXEL_MAX_X",
                             std::numeric_limits<float>::infinity());
  return std::isfinite(min_x) && std::isfinite(max_x) && min_x <= max_x &&
         camera_position.x >= min_x && camera_position.x <= max_x;
}



bool IsM483DrawStateTarget(const GreedyGpuBatch &batch, size_t command_slot,
                           const glm::vec3 &camera_position)
{
  if (!PixelProbeGpuRangeWitnessEnabled() || batch.chunkCoord.x != -169 ||
      batch.chunkCoord.y != 3 || batch.chunkCoord.z != 4 ||
      static_cast<int32_t>(batch.blockId) != 573 || batch.batchIndex != 3 ||
      command_slot != 281u)
  {
    return false;
  }
  const glm::vec3 delta =
      camera_position - glm::vec3(-2693.6f, 70.0f, 55.9646f);
  return glm::dot(delta, delta) <= 64.0f;
}

void CaptureGpuOpaqueDrawState(const GreedyGpuPassCache &pass,
                               size_t batch_index, uint8_t path,
                               const glm::mat4 &expected_mvp)
{
  if (batch_index >= pass.batches.size())
  {
    return;
  }
  GpuOpaqueDrawStateWitness witness{};
  const GreedyGpuBatch &batch = pass.batches[batch_index];
  witness.valid = true;
  witness.path = path;
  witness.chunk_coord = batch.chunkCoord;
  witness.block_id = static_cast<int32_t>(batch.blockId);
  witness.batch_index = batch.batchIndex;
  witness.command_slot = static_cast<uint32_t>(batch_index);
  witness.indirect_buffer = pass.IndirectCmdsBuffer;

  GLboolean enabled = GL_FALSE;
  glGetBooleanv(GL_DEPTH_TEST, &enabled);
  witness.depth_test = enabled == GL_TRUE ? 1u : 0u;
  glGetBooleanv(GL_DEPTH_WRITEMASK, &enabled);
  witness.depth_write = enabled == GL_TRUE ? 1u : 0u;
  glGetBooleanv(GL_CULL_FACE, &enabled);
  witness.cull = enabled == GL_TRUE ? 1u : 0u;
  glGetBooleanv(GL_SCISSOR_TEST, &enabled);
  witness.scissor = enabled == GL_TRUE ? 1u : 0u;
  glGetBooleanv(GL_STENCIL_TEST, &enabled);
  witness.stencil = enabled == GL_TRUE ? 1u : 0u;
  glGetBooleanv(GL_RASTERIZER_DISCARD, &enabled);
  witness.rasterizer_discard = enabled == GL_TRUE ? 1u : 0u;
  glGetBooleanv(GL_POLYGON_OFFSET_FILL, &enabled);
  witness.polygon_offset = enabled == GL_TRUE ? 1u : 0u;
  glGetBooleanv(GL_BLEND, &enabled);
  witness.blend = enabled == GL_TRUE ? 1u : 0u;

  GLboolean color_mask[4] = {GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE};
  glGetBooleanv(GL_COLOR_WRITEMASK, color_mask);
  witness.color_mask = (color_mask[0] == GL_TRUE ? 1u : 0u) |
                       (color_mask[1] == GL_TRUE ? 2u : 0u) |
                       (color_mask[2] == GL_TRUE ? 4u : 0u) |
                       (color_mask[3] == GL_TRUE ? 8u : 0u);

  GLint value = 0;
  glGetIntegerv(GL_DEPTH_FUNC, &value);
  witness.depth_func = value;
  glGetIntegerv(GL_CULL_FACE_MODE, &value);
  witness.cull_mode = value;
  glGetIntegerv(GL_FRONT_FACE, &value);
  witness.front_face = value;
  glGetIntegerv(GL_VIEWPORT, witness.viewport.data());
  glGetIntegerv(GL_SCISSOR_BOX, witness.scissor_box.data());
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &witness.framebuffer);
  glGetIntegerv(GL_CURRENT_PROGRAM, &witness.program);
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &witness.vao);
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &witness.array_buffer);
  glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &witness.element_buffer);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &witness.texture_2d);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &witness.active_texture);
  glGetIntegerv(GL_STENCIL_FUNC, &witness.stencil_func);
  glGetIntegerv(GL_STENCIL_REF, &witness.stencil_ref);
  glGetIntegerv(GL_STENCIL_VALUE_MASK, &witness.stencil_value_mask);
  glGetIntegerv(GL_STENCIL_WRITEMASK, &witness.stencil_write_mask);
  GLdouble depth_range[2] = {0.0, 1.0};
  glGetDoublev(GL_DEPTH_RANGE, depth_range);
  witness.depth_range_near = static_cast<float>(depth_range[0]);
  witness.depth_range_far = static_cast<float>(depth_range[1]);
  glGetFloatv(GL_POLYGON_OFFSET_FACTOR, &witness.polygon_offset_factor);
  glGetFloatv(GL_POLYGON_OFFSET_UNITS, &witness.polygon_offset_units);
  const GLint mvp_location =
      glGetUniformLocation(static_cast<GLuint>(witness.program), "mvp_matrix");
  if (mvp_location >= 0)
  {
    GLfloat actual_mvp[16]{};
    glGetUniformfv(static_cast<GLuint>(witness.program), mvp_location,
                   actual_mvp);
    const GLfloat *expected = glm::value_ptr(expected_mvp);
    float max_delta = 0.0f;
    for (size_t index = 0; index < 16u; ++index)
    {
      max_delta =
          std::max(max_delta, std::abs(actual_mvp[index] - expected[index]));
    }
    witness.mvp_matrix_valid = 1u;
    witness.mvp_matrix_max_delta = max_delta;
  }
  const auto get_uniform_int = [&](const char *name, int32_t &value)
  {
    const GLint location =
        glGetUniformLocation(static_cast<GLuint>(witness.program), name);
    if (location >= 0)
    {
      glGetUniformiv(static_cast<GLuint>(witness.program), location, &value);
    }
  };
  int32_t alpha_cutout_uniform = 0;
  get_uniform_int("uAlphaCutout", alpha_cutout_uniform);
  witness.alpha_cutout = alpha_cutout_uniform != 0 ? 1u : 0u;
  const GLint opaque_depth_guard_location = glGetUniformLocation(
      static_cast<GLuint>(witness.program), "uOpaqueDepthGuard");
  if (opaque_depth_guard_location >= 0)
  {
    GLfloat opaque_depth_guard_uniform = 0.0f;
    glGetUniformfv(static_cast<GLuint>(witness.program),
                   opaque_depth_guard_location, &opaque_depth_guard_uniform);
    witness.opaque_depth_guard = opaque_depth_guard_uniform > 0.5f ? 1u : 0u;
  }
  get_uniform_int("uGreedyShaderMode", witness.greedy_mode);
  get_uniform_int("uAnimFrame", witness.anim_frame);
  get_uniform_int("uAnimFrameCount", witness.anim_frame_count);

  if (path == 1u || path == 2u)
  {
    witness.vertex_layout_checked = 1u;
    witness.vertex_layout_match = 1u;
    constexpr std::array<GLint, 7> expected_sizes = {3, 1, 2, 1, 1, 1, 1};
    constexpr std::array<size_t, 7> expected_offsets = {
        0u,
        offsetof(GreedyMeshVertex, faceIndex),
        offsetof(GreedyMeshVertex, u),
        offsetof(GreedyMeshVertex, skyLight),
        offsetof(GreedyMeshVertex, blockLight),
        offsetof(GreedyMeshVertex, wetness),
        offsetof(GreedyMeshVertex, lightPreview)};
    const GLint expected_stride = static_cast<GLint>(sizeof(GreedyMeshVertex));
    const GLint expected_buffer = static_cast<GLint>(pass.poolVbo);
    for (GLuint location = 0; location < expected_sizes.size(); ++location)
    {
      GLint enabled_attrib = 0;
      GLint size = 0;
      GLint type = 0;
      GLint normalized = 0;
      GLint stride = 0;
      GLint buffer = 0;
      GLint integer = 0;
      GLint divisor = 0;
      void *pointer = nullptr;
      glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_ENABLED,
                          &enabled_attrib);
      glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_SIZE, &size);
      glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_TYPE, &type);
      glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED,
                          &normalized);
      glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &stride);
      glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING,
                          &buffer);
      glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_INTEGER, &integer);
      glGetVertexAttribiv(location, GL_VERTEX_ATTRIB_ARRAY_DIVISOR, &divisor);
      glGetVertexAttribPointerv(location, GL_VERTEX_ATTRIB_ARRAY_POINTER,
                                &pointer);
      const std::uintptr_t actual_offset =
          reinterpret_cast<std::uintptr_t>(pointer);
      const bool matches =
          enabled_attrib == GL_TRUE && size == expected_sizes[location] &&
          type == GL_FLOAT && normalized == GL_FALSE &&
          stride == expected_stride && buffer == expected_buffer &&
          integer == GL_FALSE && divisor == 0 &&
          actual_offset == expected_offsets[location];
      if (!matches)
      {
        witness.vertex_layout_match = 0u;
        break;
      }
    }
  }
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  if (witness.texture_2d != 0 && witness.active_texture == GL_TEXTURE0)
  {
    GLint texture_width = 0;
    GLint texture_height = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH,
                             &texture_width);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT,
                             &texture_height);
    const uint64_t texel_count = texture_width > 0 && texture_height > 0
                                     ? static_cast<uint64_t>(texture_width) *
                                           static_cast<uint64_t>(texture_height)
                                     : 0u;
    if (texel_count > 0u && texel_count <= 4u * 1024u * 1024u)
    {
      std::vector<GLubyte> texture_rgba(static_cast<size_t>(texel_count) * 4u);
      glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                    texture_rgba.data());
      uint8_t min_alpha = 255u;
      uint8_t max_alpha = 0u;
      for (size_t offset = 3u; offset < texture_rgba.size(); offset += 4u)
      {
        min_alpha = std::min(min_alpha, texture_rgba[offset]);
        max_alpha = std::max(max_alpha, texture_rgba[offset]);
      }
      witness.texture_alpha_valid = 1u;
      witness.texture_alpha_min = min_alpha;
      witness.texture_alpha_max = max_alpha;
    }
  }
#endif
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  GLint polygon_mode[2] = {0, 0};
  glGetIntegerv(GL_POLYGON_MODE, polygon_mode);
  witness.polygon_mode_front = polygon_mode[0];
  witness.polygon_mode_back = polygon_mode[1];
#endif
  detail::CallingRenderThreadState().GpuCurrent = witness;
}

void AppendGpuOpaqueDrawStateRangeWitness(
    const GpuOpaqueDrawStateWitness &state, const GreedyGpuPassCache &pass,
    size_t begin, size_t end, uint64_t frame_epoch, uint8_t path,
    bool submitted)
{
  if (!state.valid || begin >= end || end > pass.batches.size())
  {
    return;
  }
  for (size_t index = begin; index < end; ++index)
  {
    const GreedyGpuBatch &batch = pass.batches[index];
    if (batch.blockId != static_cast<BlockId>(573) || batch.indexCountGl <= 0 ||
        batch.drawInstanceCount == 0 ||
        detail::CallingRenderThreadState().GpuFrames.size() >= 8192u)
    {
      continue;
    }
    GpuOpaqueDrawStateWitness witness = state;
    witness.submitted = submitted;
    witness.frame_epoch = frame_epoch;
    witness.path = path;
    witness.chunk_coord = batch.chunkCoord;
    witness.block_id = static_cast<int32_t>(batch.blockId);
    witness.batch_index = batch.batchIndex;
    witness.command_slot = static_cast<uint32_t>(index);
    detail::CallingRenderThreadState().GpuFrames.push_back(witness);
  }
}

void CopyMatchingGpuOpaqueDrawStateWitness(uint64_t frame_epoch,
                                           const glm::ivec3 &chunk_coord,
                                           BlockId block_id,
                                           uint16_t batch_index,
                                           VisualBlackTraceRecord &record)
{
  const auto it = std::find_if(detail::CallingRenderThreadState().GpuFrames.begin(),
                               detail::CallingRenderThreadState().GpuFrames.end(),
                               [&](const GpuOpaqueDrawStateWitness &witness)
                               {
                                 return witness.frame_epoch == frame_epoch &&
                                        witness.chunk_coord == chunk_coord &&
                                        witness.block_id ==
                                            static_cast<int32_t>(block_id) &&
                                        witness.batch_index == batch_index;
                               });
  if (it == detail::CallingRenderThreadState().GpuFrames.end())
  {
    return;
  }
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match = 1;
  CopyGpuOpaqueDrawStateWitness(*it, record);
}

void CopyGpuOpaqueDrawStateWitness(const GpuOpaqueDrawStateWitness &witness,
                                   VisualBlackTraceRecord &record)
{
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_valid =
      witness.valid ? 1u : 0u;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_submitted =
      witness.submitted ? 1u : 0u;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_path = witness.path;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_test =
      witness.depth_test;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_write =
      witness.depth_write;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull = witness.cull;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor = witness.scissor;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil = witness.stencil;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_rasterizer_discard =
      witness.rasterizer_discard;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset =
      witness.polygon_offset;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_blend = witness.blend;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_color_mask =
      witness.color_mask;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_func =
      witness.depth_func;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_cull_mode =
      witness.cull_mode;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_front_face =
      witness.front_face;
  std::copy(witness.viewport.begin(), witness.viewport.end(),
            record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_viewport);
  std::copy(witness.scissor_box.begin(), witness.scissor_box.end(),
            record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_scissor_box);
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_framebuffer =
      witness.framebuffer;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_program = witness.program;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vao = witness.vao;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_array_buffer =
      witness.array_buffer;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_element_buffer =
      witness.element_buffer;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_2d =
      witness.texture_2d;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_checked =
      witness.vertex_layout_checked;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_vertex_layout_match =
      witness.vertex_layout_match;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_valid =
      witness.mvp_matrix_valid;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_valid =
      witness.texture_alpha_valid;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_min =
      witness.texture_alpha_min;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_texture_alpha_max =
      witness.texture_alpha_max;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_alpha_cutout =
      witness.alpha_cutout;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_opaque_depth_guard =
      witness.opaque_depth_guard;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_greedy_mode =
      witness.greedy_mode;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame =
      witness.anim_frame;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_anim_frame_count =
      witness.anim_frame_count;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_active_texture =
      witness.active_texture;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_mvp_matrix_max_delta =
      witness.mvp_matrix_max_delta;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_func =
      witness.stencil_func;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_ref =
      witness.stencil_ref;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_value_mask =
      witness.stencil_value_mask;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_stencil_write_mask =
      witness.stencil_write_mask;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_front =
      witness.polygon_mode_front;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_mode_back =
      witness.polygon_mode_back;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_indirect_buffer =
      witness.indirect_buffer;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_near =
      witness.depth_range_near;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_depth_range_far =
      witness.depth_range_far;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_factor =
      witness.polygon_offset_factor;
  record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_polygon_offset_units =
      witness.polygon_offset_units;
}

void CaptureGpuRangeWitness(const GreedyGpuPassCache &pass,
                            const glm::ivec3 &chunk_coord, BlockId block_id,
                            uint16_t batch_index, const GreedyMeshBatch &source,
                            size_t triangle_index_offset,
                            const std::array<uint32_t, 3> &source_indices,
                            VisualBlackTraceRecord &record)
{
  record.renderer_pixel_voxel_mesh_ray_gpu_witness_attempted = 1;
  record.renderer_pixel_voxel_mesh_ray_gpu_batch_index = batch_index;
  record.renderer_pixel_voxel_mesh_ray_gpu_compact_active =
      pass.GpuCompactActive ? 1u : 0u;
  if (triangle_index_offset > std::numeric_limits<uint32_t>::max())
  {
    return;
  }
  record.renderer_pixel_voxel_mesh_ray_gpu_source_index_offset =
      static_cast<uint32_t>(triangle_index_offset);
  record.renderer_pixel_voxel_mesh_ray_gpu_source_index0 = source_indices[0];
  record.renderer_pixel_voxel_mesh_ray_gpu_source_index1 = source_indices[1];
  record.renderer_pixel_voxel_mesh_ray_gpu_source_index2 = source_indices[2];

  const std::array<uint32_t, 3> expected_m483_indices = {56u, 59u, 58u};
  const bool exact_m483_gap =
      chunk_coord == glm::ivec3(-169, 3, 4) &&
      static_cast<int32_t>(block_id) == 573 && batch_index == 3 &&
      triangle_index_offset == 84u && source_indices == expected_m483_indices &&
      record.renderer_pixel_voxel_hit_x == -2701 &&
      record.renderer_pixel_voxel_hit_y == 52 &&
      record.renderer_pixel_voxel_hit_z == 75;

  const GpuOpaqueDrawStateWitness &draw_state = detail::CallingRenderThreadState().GpuCurrent;
  if (exact_m483_gap && draw_state.valid &&
      draw_state.chunk_coord == chunk_coord &&
      draw_state.block_id == static_cast<int32_t>(block_id) &&
      draw_state.batch_index == batch_index && draw_state.command_slot == 281u)
  {
    record.renderer_pixel_voxel_mesh_ray_gpu_draw_state_match = 1;
    CopyGpuOpaqueDrawStateWitness(draw_state, record);
  }

  size_t command_slot = pass.batches.size();
  const GreedyGpuBatch *gpu_batch = nullptr;
  for (size_t index = 0; index < pass.batches.size(); ++index)
  {
    const GreedyGpuBatch &candidate = pass.batches[index];
    if (candidate.chunkCoord == chunk_coord &&
        candidate.batchIndex == batch_index && candidate.blockId == block_id)
    {
      command_slot = index;
      gpu_batch = &candidate;
      break;
    }
  }
  if (!gpu_batch)
  {
    return;
  }
  record.renderer_pixel_voxel_mesh_ray_gpu_batch_found = 1;
  record.renderer_pixel_voxel_mesh_ray_gpu_command_slot =
      static_cast<uint32_t>(command_slot);
  record.renderer_pixel_voxel_mesh_ray_gpu_vbo_byte_offset =
      static_cast<uint64_t>(gpu_batch->vboByteOffset);
  record.renderer_pixel_voxel_mesh_ray_gpu_ebo_byte_offset =
      static_cast<uint64_t>(gpu_batch->eboByteOffset);

#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)source;
  (void)source_indices;
  (void)pass;
  return;
#else
  if (!gpu_batch->pooled || pass.poolVbo == 0 || pass.poolEbo == 0)
  {
    return;
  }

  GLint previous_copy_read_buffer = 0;
  glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &previous_copy_read_buffer);
  const auto buffer_contains =
      [](GLuint buffer, uint64_t offset, size_t byte_count)
  {
    GLint64 size_bytes = 0;
    glBindBuffer(GL_COPY_READ_BUFFER, buffer);
    glGetBufferParameteri64v(GL_COPY_READ_BUFFER, GL_BUFFER_SIZE, &size_bytes);
    return size_bytes >= 0 && offset <= static_cast<uint64_t>(size_bytes) &&
           byte_count <= static_cast<uint64_t>(size_bytes) - offset;
  };

  const uint64_t ebo_triangle_offset =
      static_cast<uint64_t>(gpu_batch->eboByteOffset) +
      static_cast<uint64_t>(triangle_index_offset) * sizeof(uint32_t);
  std::array<uint32_t, 3> gpu_indices{};
  if (buffer_contains(pass.poolEbo, ebo_triangle_offset, sizeof(gpu_indices)))
  {
    glGetBufferSubData(
        GL_COPY_READ_BUFFER, static_cast<GLintptr>(ebo_triangle_offset),
        static_cast<GLsizeiptr>(sizeof(gpu_indices)), gpu_indices.data());
    record.renderer_pixel_voxel_mesh_ray_gpu_indices_readable = 1;
    record.renderer_pixel_voxel_mesh_ray_gpu_actual_index0 = gpu_indices[0];
    record.renderer_pixel_voxel_mesh_ray_gpu_actual_index1 = gpu_indices[1];
    record.renderer_pixel_voxel_mesh_ray_gpu_actual_index2 = gpu_indices[2];
    record.renderer_pixel_voxel_mesh_ray_gpu_indices_match =
        gpu_indices == source_indices ? 1u : 0u;
  }

  bool vertex_ranges_readable = true;
  bool vertices_match = true;
  float max_position_delta = 0.0f;
  for (size_t vertex = 0; vertex < source_indices.size(); ++vertex)
  {
    const uint32_t source_index = source_indices[vertex];
    if (source_index >= source.vertices.size())
    {
      vertex_ranges_readable = false;
      vertices_match = false;
      break;
    }
    const uint64_t vbo_vertex_offset =
        static_cast<uint64_t>(gpu_batch->vboByteOffset) +
        static_cast<uint64_t>(source_index) * sizeof(GreedyMeshVertex);
    GreedyMeshVertex gpu_vertex{};
    if (!buffer_contains(pass.poolVbo, vbo_vertex_offset,
                         sizeof(GreedyMeshVertex)))
    {
      vertex_ranges_readable = false;
      vertices_match = false;
      break;
    }
    glGetBufferSubData(
        GL_COPY_READ_BUFFER, static_cast<GLintptr>(vbo_vertex_offset),
        static_cast<GLsizeiptr>(sizeof(GreedyMeshVertex)), &gpu_vertex);
    const GreedyMeshVertex &source_vertex = source.vertices[source_index];
    max_position_delta = std::max(
        max_position_delta,
        std::max(std::abs(gpu_vertex.px - source_vertex.px),
                 std::max(std::abs(gpu_vertex.py - source_vertex.py),
                          std::abs(gpu_vertex.pz - source_vertex.pz))));
    vertices_match =
        vertices_match &&
        std::memcmp(&gpu_vertex, &source_vertex, sizeof(GreedyMeshVertex)) == 0;
  }
  if (vertex_ranges_readable)
  {
    record.renderer_pixel_voxel_mesh_ray_gpu_vertices_readable = 1;
    record.renderer_pixel_voxel_mesh_ray_gpu_vertices_match =
        vertices_match ? 1u : 0u;
    record.renderer_pixel_voxel_mesh_ray_gpu_vertex_position_max_delta =
        max_position_delta;
  }

  if (pass.GpuCompactActive && pass.IndirectCmdsBuffer != 0 &&
      command_slot <= std::numeric_limits<uint32_t>::max())
  {
    const uint64_t command_offset = static_cast<uint64_t>(command_slot) *
                                    sizeof(DrawElementsIndirectCommand);
    DrawElementsIndirectCommand gpu_command{};
    if (buffer_contains(pass.IndirectCmdsBuffer, command_offset,
                        sizeof(gpu_command)))
    {
      glGetBufferSubData(
          GL_COPY_READ_BUFFER, static_cast<GLintptr>(command_offset),
          static_cast<GLsizeiptr>(sizeof(gpu_command)), &gpu_command);
      record.renderer_pixel_voxel_mesh_ray_gpu_command_readable = 1;
      record.renderer_pixel_voxel_mesh_ray_gpu_command_count =
          gpu_command.count;
      record.renderer_pixel_voxel_mesh_ray_gpu_command_instances =
          gpu_command.instanceCount;
      record.renderer_pixel_voxel_mesh_ray_gpu_command_first_index =
          gpu_command.firstIndex;
      record.renderer_pixel_voxel_mesh_ray_gpu_command_base_vertex =
          gpu_command.baseVertex;
      const bool command_matches =
          gpu_command.count ==
              static_cast<uint32_t>(std::max(0, gpu_batch->indexCountGl)) &&
          gpu_command.instanceCount == gpu_batch->drawInstanceCount &&
          gpu_command.firstIndex ==
              gpu_batch->eboByteOffset / sizeof(uint32_t) &&
          gpu_command.baseVertex ==
              static_cast<int32_t>(gpu_batch->vboByteOffset /
                                   sizeof(GreedyMeshVertex)) &&
          gpu_command.baseInstance ==
              (pass.IndirectUsesLightRows ? command_slot : 0);
      record.renderer_pixel_voxel_mesh_ray_gpu_command_match =
          command_matches ? 1u : 0u;
    }
  }
  glBindBuffer(GL_COPY_READ_BUFFER,
               static_cast<GLuint>(previous_copy_read_buffer));
#endif
}


void ResetOpaqueDrawWitness()
{
  // This frame-local handoff joins an opaque draw snapshot to a later
  // post-transparent pixel/ray trace. Both the legacy M483 exact-target
  // witness and the bounded per-frame pixel-probe witness use this handoff.
  detail::CallingRenderThreadState().GpuCurrent = {};
  detail::CallingRenderThreadState().GpuFrames.clear();
  detail::CallingRenderThreadState().CaptureGpu = false;
  detail::CallingRenderThreadState().CaptureFluid = false;
}

bool DebugDisableOpaqueDepthGuard()
{
  static const bool enabled = []()
  {
    const char *value = std::getenv("CUBA_DEBUG_DISABLE_OPAQUE_DEPTH_GUARD");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
  }();
  return enabled;
}

bool EnvironmentFlagEnabled(const char *name)
{
  // Process-lifetime cache: getenv scans (and locks) the whole environment
  // block and this is polled from per-frame draw paths.
  static std::mutex cache_mutex;
  static std::unordered_map<std::string, bool> cache;
  std::lock_guard<std::mutex> lock(cache_mutex);
  const auto it = cache.find(name);
  if (it != cache.end())
  {
    return it->second;
  }
  const char *value = std::getenv(name);
  const bool enabled = value != nullptr && value[0] != '\0' && value[0] != '0';
  cache.emplace(name, enabled);
  return enabled;
}

struct FluidRenderDiagnosticWindow
{
  bool enabled = false;
  bool valid = true;
  float min_x = -std::numeric_limits<float>::infinity();
  float max_x = std::numeric_limits<float>::infinity();
};

const FluidRenderDiagnosticWindow &GetFluidRenderDiagnosticWindow()
{
  static const FluidRenderDiagnosticWindow window = []
  {
    FluidRenderDiagnosticWindow result{};
    const auto read_bound = [&](const char *name, float &bound)
    {
      const char *value = std::getenv(name);
      if (value == nullptr || value[0] == '\0')
      {
        return false;
      }
      char *end = nullptr;
      bound = std::strtof(value, &end);
      if (end == value || *end != '\0' || !std::isfinite(bound))
      {
        result.valid = false;
      }
      return true;
    };
    const bool has_min = read_bound("CUBA_FLUID_RENDER_MIN_X", result.min_x);
    const bool has_max = read_bound("CUBA_FLUID_RENDER_MAX_X", result.max_x);
    result.enabled = has_min || has_max;
    if (result.min_x > result.max_x)
    {
      result.valid = false;
    }
    return result;
  }();
  return window;
}

bool FluidRenderDiagnosticWindowContains(const glm::vec3 &camera_position)
{
  const FluidRenderDiagnosticWindow &window = GetFluidRenderDiagnosticWindow();
  if (!window.enabled)
  {
    return true;
  }
  return window.valid && std::isfinite(camera_position.x) &&
         camera_position.x >= window.min_x && camera_position.x <= window.max_x;
}

bool FluidRenderTraceEnabled(const glm::vec3 &camera_position)
{
  static const bool enabled =
      EnvironmentFlagEnabled("CUBA_FLUID_RENDER_TRACE") ||
      EnvironmentFlagEnabled("CUBA_DEBUG_FLUID_FRAGMENT_MARKER");
  return enabled && FluidRenderDiagnosticWindowContains(camera_position);
}

bool DebugFluidFragmentMarkerEnabled(const glm::vec3 &camera_position)
{
  static const bool enabled =
      EnvironmentFlagEnabled("CUBA_DEBUG_FLUID_FRAGMENT_MARKER");
  return enabled && FluidRenderDiagnosticWindowContains(camera_position);
}

void NoteFluidGpuDrawWitness(const GreedyGpuPassCache &cache,
                             const GreedyGpuBatch &batch,
                             const glm::vec3 &camera_position,
                             uint64_t frame_epoch, GreedyShaderMode mode,
                             uint8_t pass_ordinal, uint8_t submit_path,
                             bool mdi_eligible)
{
  if (!detail::CallingRenderThreadState().CaptureFluid ||
      !UJobStageTrace::VisualBlackTraceEnabled() ||
      !FluidRenderDiagnosticWindowContains(camera_position) ||
      pass_ordinal > 2 ||
      (pass_ordinal == 0 && mode != GreedyShaderMode::ShellDepthPrepass) ||
      (pass_ordinal > 0 && mode != GreedyShaderMode::TransparentColor))
  {
    return;
  }

  auto &last_epoch=detail::CallingRenderThreadState().FluidEpochs;
  const size_t pass_slot = pass_ordinal;
  if (last_epoch[pass_slot] == frame_epoch)
  {
    return;
  }
  last_epoch[pass_slot] = frame_epoch;

  VisualBlackTraceRecord record{};
  record.sample_kind = 19;
  record.frame_epoch = frame_epoch;
  record.camera_x = static_cast<int32_t>(std::floor(camera_position.x));
  record.camera_y = static_cast<int32_t>(std::floor(camera_position.y));
  record.camera_z = static_cast<int32_t>(std::floor(camera_position.z));
  record.cx = batch.chunkCoord.x;
  record.cy = batch.chunkCoord.y;
  record.cz = batch.chunkCoord.z;
  record.renderer_fluid_draw_witness_valid = 1;
  record.renderer_fluid_draw_witness_pass = static_cast<uint8_t>(mode);
  record.renderer_fluid_draw_witness_pass_ordinal = pass_ordinal;
  record.renderer_fluid_draw_witness_submit_path = submit_path;
  record.renderer_fluid_draw_witness_use_mdi = mdi_eligible ? 1u : 0u;
  record.renderer_fluid_draw_witness_pooled = batch.pooled ? 1u : 0u;
  record.renderer_fluid_draw_witness_block_id = batch.blockId;
  record.renderer_fluid_draw_witness_pool_vbo = cache.poolVbo;
  record.renderer_fluid_draw_witness_pool_ebo = cache.poolEbo;
  record.renderer_fluid_draw_witness_pool_live_vbo =
      cache.VertexPool.VertexBuffer();
  record.renderer_fluid_draw_witness_pool_live_ebo =
      cache.VertexPool.IndexBuffer();
  const GLuint vertex_buffer = batch.pooled ? cache.poolVbo : batch.vbo;
  const GLuint index_buffer = batch.pooled ? cache.poolEbo : batch.ebo;
  record.renderer_fluid_draw_witness_vbo = vertex_buffer;
  record.renderer_fluid_draw_witness_ebo = index_buffer;
  record.renderer_fluid_draw_witness_vbo_is_buffer =
      vertex_buffer != 0 && glIsBuffer(vertex_buffer) == GL_TRUE ? 1u : 0u;
  record.renderer_fluid_draw_witness_ebo_is_buffer =
      index_buffer != 0 && glIsBuffer(index_buffer) == GL_TRUE ? 1u : 0u;
  record.renderer_fluid_draw_witness_gl_error_after_submit =
      static_cast<int32_t>(glGetError());

  GLboolean enabled = GL_FALSE;
  glGetBooleanv(GL_STENCIL_TEST, &enabled);
  record.renderer_fluid_draw_witness_stencil_test =
      enabled == GL_TRUE ? 1u : 0u;
  glGetIntegerv(GL_STENCIL_FUNC,
                &record.renderer_fluid_draw_witness_stencil_func);
  glGetIntegerv(GL_STENCIL_REF,
                &record.renderer_fluid_draw_witness_stencil_ref);
  glGetIntegerv(GL_STENCIL_VALUE_MASK,
                &record.renderer_fluid_draw_witness_stencil_value_mask);
  glGetIntegerv(GL_STENCIL_WRITEMASK,
                &record.renderer_fluid_draw_witness_stencil_write_mask);
  glGetIntegerv(GL_STENCIL_FAIL,
                &record.renderer_fluid_draw_witness_stencil_fail);
  glGetIntegerv(GL_STENCIL_PASS_DEPTH_FAIL,
                &record.renderer_fluid_draw_witness_stencil_depth_fail);
  glGetIntegerv(GL_STENCIL_PASS_DEPTH_PASS,
                &record.renderer_fluid_draw_witness_stencil_depth_pass);
  glGetBooleanv(GL_DEPTH_TEST, &enabled);
  record.renderer_fluid_draw_witness_depth_test = enabled == GL_TRUE ? 1u : 0u;
  glGetBooleanv(GL_DEPTH_WRITEMASK, &enabled);
  record.renderer_fluid_draw_witness_depth_write = enabled == GL_TRUE ? 1u : 0u;
  glGetIntegerv(GL_DEPTH_FUNC, &record.renderer_fluid_draw_witness_depth_func);
  GLboolean color_mask[4] = {GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE};
  glGetBooleanv(GL_COLOR_WRITEMASK, color_mask);
  for (size_t channel = 0; channel < 4; ++channel)
  {
    if (color_mask[channel] == GL_TRUE)
    {
      record.renderer_fluid_draw_witness_color_write_mask |=
          static_cast<uint8_t>(1u << channel);
    }
  }
  GLint state_value = 0;
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &state_value);
  record.renderer_fluid_draw_witness_vao =
      static_cast<uint32_t>(std::max(state_value, 0));
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &state_value);
  record.renderer_fluid_draw_witness_array_buffer =
      static_cast<uint32_t>(std::max(state_value, 0));
  glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &state_value);
  record.renderer_fluid_draw_witness_element_buffer =
      static_cast<uint32_t>(std::max(state_value, 0));
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &state_value);
  record.renderer_fluid_draw_witness_draw_framebuffer =
      static_cast<uint32_t>(std::max(state_value, 0));

  GLint old_copy_read_buffer = 0;
  glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &old_copy_read_buffer);
  const auto query_buffer = [&](GLuint buffer, uint64_t &size_out,
                                int32_t &bind_error_out,
                                int32_t &query_error_out)
  {
    if (buffer == 0)
    {
      return;
    }
    glBindBuffer(GL_COPY_READ_BUFFER, buffer);
    bind_error_out = static_cast<int32_t>(glGetError());
    GLint64 size = 0;
    glGetBufferParameteri64v(GL_COPY_READ_BUFFER, GL_BUFFER_SIZE, &size);
    query_error_out = static_cast<int32_t>(glGetError());
    size_out = static_cast<uint64_t>(std::max<GLint64>(size, 0));
  };
  query_buffer(vertex_buffer, record.renderer_fluid_draw_witness_vbo_bytes,
               record.renderer_fluid_draw_witness_vbo_bind_error,
               record.renderer_fluid_draw_witness_vbo_query_error);
  query_buffer(index_buffer, record.renderer_fluid_draw_witness_ebo_bytes,
               record.renderer_fluid_draw_witness_ebo_bind_error,
               record.renderer_fluid_draw_witness_ebo_query_error);
  glBindBuffer(GL_COPY_READ_BUFFER,
               static_cast<GLuint>(std::max(old_copy_read_buffer, 0)));
  UJobStageTrace::NoteVisualBlack(record);
}


void TraceSurfaceDrawState(const std::shared_ptr<UShaderProgram> &shader,
                          const GreedyGpuPassCache &cache, size_t row,
                          uint64_t frame, unsigned path,
                          const UChunkMeshCache *source)
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  static unsigned writes = 0;
  static const bool enabled = [] {
    const auto *value = std::getenv("CUBA_SURFACE_LIGHT_DIAGNOSTICS");
    return value && value[0] == '1';
  }();
  if (!enabled || frame < 1 || frame > 5 ||
      writes >= 10 || row >= cache.batches.size())
    return;
  const auto &batch = cache.batches[row];
  if (batch.chunkCoord != glm::ivec3(1, -3, 3))
    return;
  ++writes;
  std::ostringstream out;
  out << "frame=" << frame << " path=" << path << " row=" << row
      << " block=" << batch.blockId << " old_error=" << glGetError();
  GLint active_program = 0, active_texture = 0;
  glGetIntegerv(GL_CURRENT_PROGRAM, &active_program);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &active_texture);
  out << " program=" << active_program << " expected_program=" << shader->GetProgramID();
  const auto uniform = [&](const char *name)
  {
    GLint value = -1;
    const auto at = shader->GetUniformLocation(name);
    if (at >= 0) glGetUniformiv(shader->GetProgramID(), at, &value);
    out << ' ' << name << '=' << value;
    return value;
  };
  uniform("uUseSurfaceSectionLight");
  uniform("uUseSurfaceSectionLightDrawTable");
  const GLint atlas_unit = uniform("uSectionLightAtlas");
  const GLint table_unit = uniform("uSectionLightBindings");
  const auto words = batch.renderLightBinding ? batch.renderLightBinding->ShaderWords()
                                             : SectionLightDrawTable::Words{};
  out << " lease=" << bool(batch.renderLightBinding);
  if (source)
  {
    const GreedyBatchRef ref{batch.chunkCoord, batch.batchIndex, batch.blockId};
    const auto *cpu = source->TryGetGreedyBatch(ref);
    out << " cpu_batch=" << bool(cpu)
        << " cpu_lease=" << (cpu && bool(cpu->renderLightBinding))
        << " section_lease=" << bool(source->GetPublishedRenderLightBinding(batch.chunkCoord))
        << " published_geom=" << source->GetChunkMeshRevision(batch.chunkCoord);
  }
  for (auto word : words) out << " expected_word=" << word;
  std::array<GLuint, 4> incarnation{};
  const auto inc_at = shader->GetUniformLocation("uSectionLightTableIncarnation");
  if (inc_at >= 0) glGetUniformuiv(shader->GetProgramID(), inc_at, incarnation.data());
  out << " shader_inc=" << incarnation[0] << ',' << incarnation[1];
  GLint attrib_buffer = 0, divisor = 0, stride = 0, array_enabled = 0;
  glGetVertexAttribiv(7, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &attrib_buffer);
  glGetVertexAttribiv(7, GL_VERTEX_ATTRIB_ARRAY_DIVISOR, &divisor);
  glGetVertexAttribiv(7, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &stride);
  glGetVertexAttribiv(7, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &array_enabled);
  out << " attribute=" << array_enabled << ',' << attrib_buffer << ',' << divisor << ',' << stride;
  if (attrib_buffer && array_enabled)
  {
    void *offset = nullptr;
    glGetVertexAttribPointerv(7, GL_VERTEX_ATTRIB_ARRAY_POINTER, &offset);
    GLint old_copy = 0;
    glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &old_copy);
    glBindBuffer(GL_COPY_READ_BUFFER, attrib_buffer);
    SectionLightDrawTable::Words actual{};
    glGetBufferSubData(GL_COPY_READ_BUFFER,
        static_cast<GLintptr>(reinterpret_cast<uintptr_t>(offset) + row * stride),
        sizeof(actual), actual.data());
    glBindBuffer(GL_COPY_READ_BUFFER, old_copy);
    for (auto word : actual) out << " actual_word=" << word;
  }
  for (const auto unit : {atlas_unit, table_unit})
  {
    if (unit < 0 || unit >= 16) continue;
    glActiveTexture(GL_TEXTURE0 + unit);
    GLint texture = 0, width = 0, format = 0;
    const GLenum target = unit == atlas_unit ? GL_TEXTURE_3D : GL_TEXTURE_2D;
    glGetIntegerv(unit == atlas_unit ? GL_TEXTURE_BINDING_3D : GL_TEXTURE_BINDING_2D, &texture);
    if (texture)
    {
      glGetTexLevelParameteriv(target, 0, GL_TEXTURE_WIDTH, &width);
      glGetTexLevelParameteriv(target, 0, GL_TEXTURE_INTERNAL_FORMAT, &format);
    }
    out << " texture=" << unit << ',' << texture << ',' << width << ',' << format;
  }
  glActiveTexture(active_texture);
  glValidateProgram(shader->GetProgramID());
  GLint valid = 0;
  glGetProgramiv(shader->GetProgramID(), GL_VALIDATE_STATUS, &valid);
  char log[512]{};
  if (!valid) glGetProgramInfoLog(shader->GetProgramID(), sizeof(log), nullptr, log);
  out << " valid=" << valid << " error=" << glGetError() << " log=" << log;
  CubatariumLogInfo("SurfaceLightDrawState", out.str());
#endif
}
} // namespace cutum::render_diagnostics
