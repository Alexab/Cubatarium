#include "Render/Mesh/GpuGreedyOpaqueEmit.h"
#include "Render/Mesh/GeometryWorkObservation.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#include "Gpu/ComputeBufferBindings.h"
#include "Gpu/GlIncludes.h"
#include "Render/Mesh/FaceMaskComputeSource.h"
#include "Render/Mesh/GpuGreedyFaceExtract.h"
#include "World/Chunks/Chunk.h"
#include "glog/logging.h"
#include <array>
#include <cstring>
#include <unordered_map>
#include <vector>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace cutum
{
namespace
{

uint64_t gOpaqueEmitGpu = 0;

constexpr uint32_t kGpuPlaneWorkgroups = 102u;
constexpr int kGpuVertFloats = 10;

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)

// Binary greedy merge: 1 workgroup per plane (102 total = 3 axes × 2 signs × 17 slices).
// Uses uint16 bitmasks for row scanning — findLSB/popcount for fast run detection.
// Single thread per workgroup: planes are independent and 102 is enough parallelism.
const char *kGreedyRectCompute = R"(#version 430
layout(local_size_x = 1) in;
layout(std430, binding = 0) readonly buffer Mask { uint mask[]; };
layout(std430, binding = 1) readonly buffer Blocks { uint blocks[]; };
layout(std430, binding = 2) readonly buffer Lights { uint lights[]; };
struct GpuRect {
  uint axis, faceSign, slice, u, v, width, height, blockId, lightPacked;
};
layout(std430, binding = 3) buffer Rects { GpuRect rects[]; };
layout(std430, binding = 4) buffer Counters { uint rectCount; };
uniform uint side;
uniform uint lightPad;
uniform uint bakedLight;
uint readBlock(uint index) {
  uint word = blocks[index >> 1u];
  return (word >> ((index & 1u) * 16u)) & 0xFFFFu;
}
uint readLightPad(ivec3 local) {
  int pi = ((local.y + 2) * int(lightPad) + (local.z + 2)) * int(lightPad) + (local.x + 2);
  uint word = lights[uint(pi) >> 2u];
  return (word >> ((uint(pi) & 3u) * 8u)) & 0xFFu;
}
uint sampleFaceLight(ivec3 air, ivec3 solid) {
  if (bakedLight == 0u) return 0u;
  uint face = readLightPad(air);
  if (face != 0u) return face;
  const ivec3 horizontal[4] = ivec3[4](
      ivec3(1,0,0), ivec3(-1,0,0), ivec3(0,0,1), ivec3(0,0,-1));
  uint best = 0u;
  uint bestSum = 0u;
  for (int i = 0; i < 4; ++i) {
    uint packedLight = readLightPad(air + horizontal[i]);
    uint sum = (packedLight & 0x0Fu) + ((packedLight >> 4u) & 0x0Fu);
    if (sum > bestSum) { bestSum = sum; best = packedLight; }
  }
  return best != 0u ? best : readLightPad(solid);
}
void main() {
  uint plane = gl_WorkGroupID.x;
  if (plane >= 102u) return;
  uint axisU = plane / 34u, rem = plane % 34u;
  uint signIdx = rem / 17u, sliceU = rem % 17u;
  int faceSign = signIdx == 0u ? -1 : 1;
  int axis = int(axisU);
  int uAxis = (axis + 1) % 3, vAxis = (axis + 2) % 3;
  int slice = int(sliceU);
  // Build grid: blockId|light per cell, 0 = no face
  uint grid[256];
  for (int v = 0; v < 16; ++v) {
    for (int u = 0; u < 16; ++u) {
      ivec3 local;
      local[axis] = faceSign > 0 ? slice - 1 : slice;
      local[uAxis] = u; local[vAxis] = v;
      uint val = 0u;
      if (local[axis] >= 0 && local[axis] < int(side)) {
        // Face masks follow the padded occupancy buffer's x/z/y linear order.
        int maskIndex = (local.y * int(side) + local.z) * int(side) + local.x;
        // Block palettes follow Chunk::LocalIndex: x + side*y + side^2*z.
        int blockIndex = (local.z * int(side) + local.y) * int(side) + local.x;
        uint bit = uint(axis) * 2u + (faceSign > 0 ? 1u : 0u);
        if ((mask[maskIndex] & (1u << bit)) != 0u) {
          uint bid = readBlock(uint(blockIndex));
          if (bid != 0u) {
            ivec3 air = local; air[axis] += faceSign;
            uint light = sampleFaceLight(air, local);
            val = bid | (light << 10u);
          }
        }
      }
      grid[v * 16 + u] = val;
    }
  }
  // Binary greedy: build uint16 presence bitmask per row, find runs with LSB scan
  for (int v = 0; v < 16; ++v) {
    uint rowPresence = 0u;
    for (int u = 0; u < 16; ++u)
      if (grid[v * 16 + u] != 0u) rowPresence |= (1u << u);
    while (rowPresence != 0u) {
      int u = findLSB(rowPresence);
      uint val = grid[v * 16 + u];
      // Scan run of same value
      int width = 1;
      while (u + width < 16 && grid[v * 16 + u + width] == val) ++width;
      // Build run mask and extend vertically
      uint runMask = ((1u << width) - 1u) << u;
      int height = 1;
      for (int dv = 1; v + dv < 16; ++dv) {
        bool ok = true;
        for (int du = 0; du < width; ++du)
          if (grid[(v + dv) * 16 + u + du] != val) { ok = false; break; }
        if (!ok) break;
        ++height;
      }
      // Clear merged cells
      for (int dv = 0; dv < height; ++dv)
        for (int du = 0; du < width; ++du)
          grid[(v + dv) * 16 + u + du] = 0u;
      rowPresence &= ~runMask;
      // Emit rect
      uint idx = atomicAdd(rectCount, 1u);
      if (idx >= 16384u) return;
      rects[idx].axis = axisU; rects[idx].faceSign = signIdx;
      // sliceU is the plane index 0..16 (a + face of voxel k lies on plane
      // k+1). Store the VOXEL coordinate like GreedyQuad::slice so the vertex
      // and packed emitters (slice +/- 0.5) place the face on the right plane.
      rects[idx].slice = faceSign > 0 ? sliceU - 1u : sliceU;
      rects[idx].u = uint(u); rects[idx].v = uint(v);
      rects[idx].width = uint(width); rects[idx].height = uint(height);
      rects[idx].blockId = val & 0x3FFu; rects[idx].lightPacked = (val >> 10u) & 0xFFu;
    }
  }
}
)";

const char *kVertexEmitCompute = R"(#version 430
layout(local_size_x = 64) in;
struct GpuRect {
  uint axis, faceSign, slice, u, v, width, height, blockId, lightPacked;
};
layout(std430, binding = 0) readonly buffer Rects { GpuRect rects[]; };
layout(std430, binding = 1) writeonly buffer Vertices { float verts[]; };
layout(std430, binding = 2) writeonly buffer Indices { uint inds[]; };
uniform uint numRects;
uniform uint lightPreview;
uniform ivec3 chunkCoord;
uniform uint side;
int faceIndexFromGreedy(int axis, int faceSign) {
  if (axis == 2) return faceSign > 0 ? 0 : 2;
  if (axis == 0) return faceSign > 0 ? 1 : 3;
  return faceSign > 0 ? 4 : 5;
}
void writeVert(uint base, uint slot, vec3 p, int fi, float sky, float block) {
  uint o = (base + slot) * 10u;
  verts[o]=p.x; verts[o+1u]=p.y; verts[o+2u]=p.z; verts[o+3u]=float(fi);
  verts[o+4u]=0.0; verts[o+5u]=0.0; verts[o+6u]=sky; verts[o+7u]=block;
  verts[o+8u]=0.0; verts[o+9u]=0.0;
}
void main() {
  uint rid = gl_GlobalInvocationID.x;
  if (rid >= numRects) return;
  GpuRect r = rects[rid];
  int axis = int(r.axis), faceSign = r.faceSign == 1u ? 1 : -1;
  int uAxis = (axis + 1) % 3, vAxis = (axis + 2) % 3;
  float width = float(r.width), height = float(r.height);
  vec3 chunkOrigin = vec3(chunkCoord) * float(side);
  vec3 corner = vec3(0.0);
  corner[axis] = float(r.slice) + (faceSign > 0 ? 0.5 : -0.5);
  corner[uAxis] = float(r.u) - 0.5; corner[vAxis] = float(r.v) - 0.5;
  corner += chunkOrigin;
  vec3 uDir=vec3(0), vDir=vec3(0), nDir=vec3(0);
  uDir[uAxis]=1.0; vDir[vAxis]=1.0; nDir[axis]=float(faceSign);
  vec3 p0=corner, p1=corner+uDir*width, p2=corner+uDir*width+vDir*height, p3=corner+vDir*height;
  int fi = faceIndexFromGreedy(axis, faceSign);
  float sky=float(r.lightPacked&0x0Fu)/15.0, block=float((r.lightPacked>>4u)&0x0Fu)/15.0;
  uint vbase = rid * 4u;
  writeVert(vbase,0u,p0,fi,sky,block); writeVert(vbase,1u,p1,fi,sky,block);
  writeVert(vbase,2u,p2,fi,sky,block); writeVert(vbase,3u,p3,fi,sky,block);
  bool flip = dot(cross(uDir,vDir),nDir) < 0.0;
  uint ibase = rid * 6u;
  if (flip) {
    inds[ibase]=vbase; inds[ibase+1u]=vbase+3u; inds[ibase+2u]=vbase+2u;
    inds[ibase+3u]=vbase; inds[ibase+4u]=vbase+2u; inds[ibase+5u]=vbase+1u;
  } else {
    inds[ibase]=vbase; inds[ibase+1u]=vbase+1u; inds[ibase+2u]=vbase+2u;
    inds[ibase+3u]=vbase; inds[ibase+4u]=vbase+2u; inds[ibase+5u]=vbase+3u;
  }
}
)";

const char *kPackedEmitCompute = R"(#version 430
layout(local_size_x = 64) in;
struct GpuRect {
  uint axis, faceSign, slice, u, v, width, height, blockId, lightPacked;
};
layout(std430, binding = 0) readonly buffer Rects { GpuRect rects[]; };
layout(std430, binding = 1) writeonly buffer PackedQuads { uvec2 quads[]; };
uniform uint numRects;
uniform uint lightPreview;
void main() {
  uint rid = gl_GlobalInvocationID.x;
  if (rid >= numRects) return;
  GpuRect r = rects[rid];
  // Face mapping: axis0 sign- =2(back), sign+ =0(front)
  //               axis1 sign- =3(left), sign+ =1(right)
  //               axis2 sign- =5(bot),  sign+ =4(top)
  int face;
  if (r.axis == 2u) face = r.faceSign == 1u ? 0 : 2;
  else if (r.axis == 0u) face = r.faceSign == 1u ? 1 : 3;
  else face = r.faceSign == 1u ? 4 : 5;
  // Local position within chunk
  int x, y, z;
  int uAxis = (int(r.axis) + 1) % 3, vAxis = (int(r.axis) + 2) % 3;
  int pos3[3]; pos3[int(r.axis)] = int(r.slice); pos3[uAxis] = int(r.u); pos3[vAxis] = int(r.v);
  x = pos3[0]; y = pos3[1]; z = pos3[2];
  uint w0 = (uint(x) & 0x1Fu)
          | ((uint(y) & 0x1Fu) << 5u)
          | ((uint(z) & 0x1Fu) << 10u)
          | ((uint(r.width) & 0x1Fu) << 15u)
          | ((uint(r.height) & 0x1Fu) << 20u)
          | ((uint(face) & 0x7u) << 25u);
  uint sky = r.lightPacked & 0x0Fu;
  uint blk = (r.lightPacked >> 4u) & 0x0Fu;
  uint w1 = (r.blockId & 0x3FFu)
          | (sky << 10u)
          | (blk << 14u)
          | ((lightPreview & 1u) << 24u);
  quads[rid] = uvec2(w0, w1);
}
)";

GLuint CompileCompute(const char *src, const char *label)
{
  const GLuint sh = glCreateShader(GL_COMPUTE_SHADER);
  glShaderSource(sh, 1, &src, nullptr);
  glCompileShader(sh);
  GLint ok = 0;
  glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
  if (!ok)
  {
    char log[512];
    glGetShaderInfoLog(sh, 512, nullptr, log);
    LOG(WARNING) << "[GpuGreedyOpaqueEmit] " << label << " compile failed: "
                 << log;
    glDeleteShader(sh);
    return 0;
  }
  const GLuint prog = glCreateProgram();
  glAttachShader(prog, sh);
  glLinkProgram(prog);
  glDeleteShader(sh);
  glGetProgramiv(prog, GL_LINK_STATUS, &ok);
  if (!ok)
  {
    LOG(WARNING) << "[GpuGreedyOpaqueEmit] " << label << " link failed";
    glDeleteProgram(prog);
    return 0;
  }
  return prog;
}

void PackBytes(const uint8_t *bytes, size_t count, std::vector<uint32_t> &out)
{
  out.assign((count + 3) / 4, 0);
  for (size_t i = 0; i < count; ++i)
  {
    out[i >> 2] |= static_cast<uint32_t>(bytes[i]) << ((i & 3u) * 8u);
  }
}

void PackHalfWords(const uint16_t *values, size_t count,
                   std::vector<uint32_t> &out)
{
  out.assign((count + 1u) / 2u, 0u);
  for (size_t i = 0; i < count; ++i)
  {
    out[i >> 1u] |= static_cast<uint32_t>(values[i])
                    << (static_cast<unsigned>(i & 1u) * 16u);
  }
}

constexpr GLsizeiptr kVertexStoreBytes = kMaxGpuRects * 4 * kGpuVertFloats * sizeof(float);
constexpr GLsizeiptr kIndexStoreBytes = kMaxGpuRects * 6 * sizeof(uint32_t);
constexpr GLsizeiptr kMaskStoreBytes = CHUNK_VOLUME * sizeof(uint32_t);
using CounterWords = std::array<uint32_t, 4>;

struct GpuRectCpu
{
  uint32_t axis, faceSign, slice, u, v, width, height, blockId, lightPacked;
};
static_assert(sizeof(GpuRectCpu) == 9 * sizeof(uint32_t));

struct MaterialBatch
{
  GreedyMeshBatch geometry;
  size_t rectangles{};
};
using MaterialBatches = std::unordered_map<BlockId, MaterialBatch>;

bool PrepareBatchInputStores(GpuGreedyEmitState &state)
{
  if (state.BatchInputStoresReady)
    return true;
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, state.RectsSsbo);
  GLint64 rect_bytes{};
  glGetBufferParameteri64v(GL_SHADER_STORAGE_BUFFER, GL_BUFFER_SIZE, &rect_bytes);
  if (glGetError() != GL_NO_ERROR || rect_bytes != kGpuRectsSsboBytes)
    return false;

  // Only the synchronous readback route emits into these vertex and index stores.
  glGenBuffers(1, &state.VertSsbo);
  glGenBuffers(1, &state.IndexSsbo);
  const std::array stores{
      std::pair{state.VertSsbo, kVertexStoreBytes},
      std::pair{state.IndexSsbo, kIndexStoreBytes}};
  for (const auto &[name, bytes] : stores)
  {
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, name);
    glBufferData(GL_SHADER_STORAGE_BUFFER, bytes, nullptr, GL_DYNAMIC_DRAW);
    if (glGetError() != GL_NO_ERROR)
      return false;
  }
  state.BatchInputStoresReady = true;
  return true;
}

bool UploadBatchInputs(const GpuGreedyEmitState &state,
                       const ChunkMeshSnapshot &snapshot, UBlockRegistry &registry,
                       const BlockDefinitionCatalog *catalog, std::vector<BlockId> &palette)
{
  std::vector<uint16_t> palette_indices;
  if (!BuildGpuBlockTypePalette(snapshot, palette, palette_indices))
    return false;

  std::vector<uint32_t> occ_words;
  BuildPaddedFaceVisibility(snapshot, registry, catalog, occ_words);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, state.OccSsbo);
  glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                  static_cast<GLsizeiptr>(occ_words.size() * sizeof(uint32_t)), occ_words.data());

  std::vector<uint32_t> block_words;
  PackHalfWords(palette_indices.data(), palette_indices.size(), block_words);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, state.BlocksSsbo);
  glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                  static_cast<GLsizeiptr>(block_words.size() * sizeof(uint32_t)), block_words.data());

  std::vector<uint8_t> padded_lights;
  BuildPaddedLight(snapshot, padded_lights);
  std::vector<uint32_t> light_words;
  PackBytes(padded_lights.data(), padded_lights.size(), light_words);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, state.LightsSsbo);
  glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                  static_cast<GLsizeiptr>(light_words.size() * sizeof(uint32_t)), light_words.data());

  const CounterWords zero_counters{};
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, state.CountersSsbo);
  glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(zero_counters), zero_counters.data());
  return glGetError() == GL_NO_ERROR;
}

bool ReadBatchMaterials(const GpuGreedyEmitState &state, UBlockRegistry &registry,
                        const std::vector<BlockId> &palette, MaterialBatches &batches,
                        std::vector<MaterialBatch *> &by_rectangle)
{
  std::vector<GpuRectCpu> rects(by_rectangle.size());
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, state.RectsSsbo);
  glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                     static_cast<GLsizeiptr>(rects.size() * sizeof(GpuRectCpu)), rects.data());
  if (glGetError() != GL_NO_ERROR)
    return false;
  for (size_t r = 0; r < rects.size(); ++r)
  {
    BlockId id;
    if (!TryResolveGpuBlockTypePaletteIndex(palette, rects[r].blockId, id))
      return false;
    // Insert in rectangle order to retain the existing batch order. Hash
    // rehash may move buckets, but references to entries remain valid.
    auto &batch = batches[id];
    ++batch.rectangles;
    batch.geometry.blockId = id;
    batch.geometry.Transparent = registry.IsTransparent(id);
    batch.geometry.AlphaCutout = registry.GetRenderStyle(id) == BlockRenderStyle::Cutout;
    by_rectangle[r] = &batch;
  }
  return true;
}

bool ReadBatchVertices(const GpuGreedyEmitState &state, MaterialBatches &batches,
                       const std::vector<MaterialBatch *> &by_rectangle)
{
  constexpr size_t floats_per_rect = 4 * kGpuVertFloats;
  std::vector<float> data(by_rectangle.size() * floats_per_rect);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, state.VertSsbo);
  glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                     static_cast<GLsizeiptr>(data.size() * sizeof(float)), data.data());
  if (glGetError() != GL_NO_ERROR)
    return false;
  for (auto &[id, batch] : batches)
    batch.geometry.vertices.reserve(4 * batch.rectangles);
  for (size_t r = 0; r < by_rectangle.size(); ++r)
  {
    auto &vertices = by_rectangle[r]->geometry.vertices;
    for (size_t v = 0; v < 4; ++v)
    {
      const size_t offset = r * floats_per_rect + v * kGpuVertFloats;
      vertices.push_back({data[offset], data[offset + 1], data[offset + 2],
                          data[offset + 3], data[offset + 4], data[offset + 5],
                          data[offset + 6], data[offset + 7], data[offset + 8]});
    }
  }
  return true;
}

bool ReadBatchIndices(const GpuGreedyEmitState &state, MaterialBatches &batches,
                      const std::vector<MaterialBatch *> &by_rectangle)
{
  std::vector<uint32_t> data(6 * by_rectangle.size());
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, state.IndexSsbo);
  glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                     static_cast<GLsizeiptr>(data.size() * sizeof(uint32_t)), data.data());
  if (glGetError() != GL_NO_ERROR)
    return false;
  for (auto &[id, batch] : batches)
    batch.geometry.indices.reserve(6 * batch.rectangles);
  for (size_t r = 0; r < by_rectangle.size(); ++r)
  {
    auto &indices = by_rectangle[r]->geometry.indices;
    const auto base = static_cast<uint32_t>((indices.size() / 6) * 4);
    const auto source_base = static_cast<uint32_t>(r * 4);
    for (size_t i = 0; i < 6; ++i)
    {
      const uint32_t relative = data[6 * r + i] - source_base;
      if (relative >= 4)
        return false;
      indices.push_back(base + relative);
    }
  }
  return true;
}

#endif

} // namespace

void DestroyGpuOpaqueEmit(GpuGreedyEmitState &state)
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  for (const auto name : {state.MaskProgram, state.GreedyProgram, state.EmitProgram, state.PackedEmitProgram})
    if (name)
      glDeleteProgram(name);
  for (const auto name : {state.OccSsbo, state.MaskSsbo, state.BlocksSsbo, state.LightsSsbo, state.RectsSsbo,
                          state.CountersSsbo, state.VertSsbo, state.IndexSsbo})
    if (name)
      glDeleteBuffers(1, &name);
#endif
  state = {};
}

void InspectGpuOpaqueEmitBuffers(const GpuGreedyEmitState &state, TerrainGpuBufferRole role,
                                 TerrainGpuBufferCensus &out)
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  for (const auto name : {state.OccSsbo, state.MaskSsbo, state.BlocksSsbo, state.LightsSsbo, state.RectsSsbo,
                          state.CountersSsbo, state.VertSsbo, state.IndexSsbo})
    out.Add(role, name);
#else
  (void)state;
  (void)role;
  (void)out;
#endif
}

bool EnsureGpuOpaqueEmit(GpuGreedyEmitState &state)
{
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)state;
  return false;
#else
  if (state.InitAttempted)
  {
    return state.MaskProgram != 0 && state.GreedyProgram != 0 &&
           state.EmitProgram != 0;
  }
  const auto mask_source = FaceMaskComputeSource(false);
  state.InitAttempted = true;
  state.MaskProgram = CompileCompute(mask_source.c_str(), "mask");
  state.GreedyProgram = CompileCompute(kGreedyRectCompute, "greedy");
  state.EmitProgram = CompileCompute(kVertexEmitCompute, "emit");
  state.PackedEmitProgram = CompileCompute(kPackedEmitCompute, "packed_emit");
  if (!state.MaskProgram || !state.GreedyProgram || !state.EmitProgram)
  {
    return false;
  }
  state.MaskVolumeLocation = glGetUniformLocation(state.MaskProgram, "volume");
  state.MaskSideLocation = glGetUniformLocation(state.MaskProgram, "side");
  state.MaskPadLocation = glGetUniformLocation(state.MaskProgram, "pad");
  state.GreedyBakedLightLocation = glGetUniformLocation(state.GreedyProgram, "bakedLight");
  state.GreedySideLocation = glGetUniformLocation(state.GreedyProgram, "side");
  state.GreedyLightPadLocation = glGetUniformLocation(state.GreedyProgram, "lightPad");
  state.EmitNumRectsLocation = glGetUniformLocation(state.EmitProgram, "numRects");
  state.EmitChunkCoordLocation = glGetUniformLocation(state.EmitProgram, "chunkCoord");
  state.EmitSideLocation = glGetUniformLocation(state.EmitProgram, "side");
  if (state.PackedEmitProgram)
  {
    state.PackedEmitNumRectsLocation = glGetUniformLocation(state.PackedEmitProgram, "numRects");
    state.PackedEmitLightPreviewLocation = glGetUniformLocation(state.PackedEmitProgram, "lightPreview");
  }
  glGenBuffers(1, &state.OccSsbo);
  glGenBuffers(1, &state.MaskSsbo);
  glGenBuffers(1, &state.BlocksSsbo);
  glGenBuffers(1, &state.LightsSsbo);
  glGenBuffers(1, &state.RectsSsbo);
  glGenBuffers(1, &state.CountersSsbo);
  const std::array input_stores{
      std::pair{state.OccSsbo, GLsizeiptr{kGpuFaceVisibilityVolume * sizeof(uint32_t)}},
      std::pair{state.MaskSsbo, kMaskStoreBytes},
      std::pair{state.BlocksSsbo, GLsizeiptr{((CHUNK_VOLUME + 1) / 2) * sizeof(uint32_t)}},
      std::pair{state.LightsSsbo, GLsizeiptr{((kGpuLightPadVolume + 3) / 4) * sizeof(uint32_t)}},
      std::pair{state.RectsSsbo, kGpuRectsSsboBytes},
      std::pair{state.CountersSsbo, GLsizeiptr{sizeof(CounterWords)}}};
  for (const auto &[name, bytes] : input_stores)
  {
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, name);
    glBufferData(GL_SHADER_STORAGE_BUFFER, bytes, nullptr, GL_DYNAMIC_DRAW);
  }
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
  return true;
#endif
}

bool TryGpuOpaqueEmitToBatches(GpuGreedyEmitState &state,
                               const ChunkMeshSnapshot &snapshot,
                               UBlockRegistry &registry, glm::ivec3 coord,
                               std::vector<GreedyMeshBatch> &out_batches,
                               const BlockDefinitionCatalog *catalog)
{
  out_batches.clear();
#if defined(__ANDROID__) || defined(CUBATARIUM_GLES)
  (void)state;
  (void)snapshot;
  (void)registry;
  (void)coord;
  (void)catalog;
  return false;
#else
#if defined(_WIN32)
  if (wglGetCurrentContext() == nullptr)
  {
    return false;
  }
#endif
  const bool eligible =
      catalog ? SnapshotIsGpuExtractEligible(snapshot, catalog)
              : SnapshotIsGpuExtractEligible(snapshot, registry);
  if (!eligible)
    return false;
  const ComputeBufferBindings<5> restore;
  if (!EnsureGpuOpaqueEmit(state))
    return false;
  if (!PrepareBatchInputStores(state))
  {
    DestroyGpuOpaqueEmit(state);
    return false;
  }

  std::vector<BlockId> block_palette;
  // Only the palette survives the upload. CPU packing sources are retired
  // before GPU dispatch and the CPU readback/mesh assembly.
  if (!UploadBatchInputs(state, snapshot, registry, catalog, block_palette))
    return false;

  const uint32_t volume = static_cast<uint32_t>(CHUNK_VOLUME);
  const uint32_t side = static_cast<uint32_t>(CHUNK_SIZE);

  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, state.OccSsbo);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, state.MaskSsbo);
  glUseProgram(state.MaskProgram);
  glUniform1ui(state.MaskVolumeLocation, volume);
  glUniform1ui(state.MaskSideLocation, side);
  glUniform1ui(state.MaskPadLocation,
               static_cast<uint32_t>(kGpuFaceVisibilityPad));
  GeometryWorkObservation::NoteGpuGeometryDispatch();
  glDispatchCompute((volume + 63u) / 64u, 1, 1);
  glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);

  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, state.MaskSsbo);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, state.BlocksSsbo);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, state.LightsSsbo);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, state.RectsSsbo);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, state.CountersSsbo);
  glUseProgram(state.GreedyProgram);
  glUniform1ui(state.GreedyBakedLightLocation,
               snapshot.lightInputs == MeshLightInputs::Baked ? 1u : 0u);
  glUniform1ui(state.GreedySideLocation, side);
  glUniform1ui(state.GreedyLightPadLocation,
               static_cast<uint32_t>(kGpuLightPad));
  GeometryWorkObservation::NoteGpuGeometryDispatch();
  glDispatchCompute(kGpuPlaneWorkgroups, 1, 1);
  glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);

  CounterWords counters{};
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, state.CountersSsbo);
  glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(counters),
                     counters.data());
  const uint32_t rect_count = counters[0];
  if (glGetError() != GL_NO_ERROR || rect_count == 0)
    return false;
  if (rect_count > kMaxGpuRects)
  {
    LOG(WARNING) << "[GpuGreedyOpaqueEmit] rect overflow " << rect_count;
    return false;
  }

  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, state.RectsSsbo);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, state.VertSsbo);
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, state.IndexSsbo);
  glUseProgram(state.EmitProgram);
  glUniform1ui(state.EmitNumRectsLocation, rect_count);
  glUniform3i(state.EmitChunkCoordLocation, coord.x,
              coord.y, coord.z);
  glUniform1ui(state.EmitSideLocation, side);
  GeometryWorkObservation::NoteGpuGeometryDispatch();
  glDispatchCompute((rect_count + 63u) / 64u, 1, 1);
  glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);

  MaterialBatches batches;
  {
    std::vector<MaterialBatch *> by_rectangle(rect_count);
    if (!ReadBatchMaterials(state, registry, block_palette, batches, by_rectangle))
      return false;
    std::vector<BlockId>().swap(block_palette);
    // Each readback stages only one stream. The finished vertex vectors are
    // retained through index assembly, with their exact reserve unchanged.
    if (!ReadBatchVertices(state, batches, by_rectangle) ||
        !ReadBatchIndices(state, batches, by_rectangle))
      return false;
  }

  out_batches.reserve(batches.size());
  for (auto &[id, batch] : batches)
    out_batches.push_back(std::move(batch.geometry));
  ++gOpaqueEmitGpu;
  return !out_batches.empty();
#endif
}

NameStorageEnvelope GpuOpaqueBatchReadbackStorageUpper(size_t rectangles, size_t materials) noexcept
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES) && defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  StlSourceStorage grouping;
  if (!rectangles || rectangles > kMaxGpuRects || !materials ||
      materials > rectangles || materials >= kGpuBlockTypePaletteCapacity)
    return {};
  using Node = std::_List_node<MaterialBatches::value_type, void *>;
  static_assert(sizeof(Node) < std::_Big_allocation_threshold);
  grouping.Add((materials + 1) * sizeof(Node));
  // At most 1023 materials insert into the default table. The pinned STL
  // reaches at most 1024 buckets with a possible overlapping 512-bucket table.
  grouping.Buffer(kGpuBlockTypePaletteCapacity, 2 * sizeof(void *));

  auto materials_phase = grouping;
  materials_phase.Buffer(kGpuBlockTypePaletteCapacity / 2, 2 * sizeof(void *));
  materials_phase.Buffer(kGpuBlockTypePaletteCapacity, sizeof(BlockId));
  materials_phase.Buffer(rectangles, sizeof(MaterialBatch *));
  materials_phase.Buffer(rectangles, sizeof(GpuRectCpu));

  const auto geometry_requests = [=](StlSourceStorage &phase, size_t bytes_per_rect) {
    const auto min_large = (std::_Big_allocation_threshold + bytes_per_rect - 1) / bytes_per_rect;
    phase.Add(rectangles * bytes_per_rect);
    phase.Add((std::min)(materials, rectangles / min_large) * std::_Non_user_size);
  };
  auto vertices_phase = grouping;
  vertices_phase.Buffer(rectangles, sizeof(MaterialBatch *));
  vertices_phase.Buffer(rectangles, 4 * kGpuVertFloats * sizeof(float));
  geometry_requests(vertices_phase, 4 * sizeof(GreedyMeshVertex));

  auto indices_phase = grouping;
  indices_phase.Buffer(rectangles, sizeof(MaterialBatch *));
  indices_phase.Buffer(rectangles, 6 * sizeof(uint32_t));
  geometry_requests(indices_phase, 4 * sizeof(GreedyMeshVertex));
  geometry_requests(indices_phase, 6 * sizeof(uint32_t));

  auto delivery = grouping;
  geometry_requests(delivery, 4 * sizeof(GreedyMeshVertex));
  geometry_requests(delivery, 6 * sizeof(uint32_t));
  delivery.Buffer(materials, sizeof(GreedyMeshBatch));
  return {(std::max)({materials_phase.bytes.requested, vertices_phase.bytes.requested,
                     indices_phase.bytes.requested, delivery.bytes.requested}),
          StlSourceStorage::SupportedProfile(), false};
#else
  (void)rectangles;
  (void)materials;
  return {};
#endif
}

uint64_t ConsumeGpuOpaqueEmitCount()
{
  const uint64_t v = gOpaqueEmitGpu;
  gOpaqueEmitGpu = 0;
  return v;
}

} // namespace cutum
