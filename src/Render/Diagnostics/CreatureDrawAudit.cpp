#include "Render/Diagnostics/CreatureDrawAudit.h"
#include "Creatures/Visual/BoneSkeleton/BoneSkeletonCubeMeshBuilder.h"
#include "Creatures/Visual/CreatureBonePaletteGpu.h"
#include "Creatures/Visual/CreatureMeshGpuHash.h"
#include "Creatures/Visual/CreaturePartMeshData.h"
#include "Creatures/Visual/Gltf/CreatureGltfTypes.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <glm/gtc/type_ptr.hpp>
#include <vector>

namespace cutum
{
namespace render_diagnostics
{
void CheckCarrierBodyKeys(LegacyHeldCarrierOcclusionAudit &occlusion,
                          const std::vector<CreatureDrawRequest> &requests)
{
  if (occlusion.Refusal)
    return;
  for (const auto &draw : occlusion.Body)
  {
    const auto issues = std::count_if(requests.begin(), requests.end(), [&](const auto &request)
    {
      if (request.Texture != draw.SubmittedTexture || request.Mvp != draw.SubmittedMvp)
        return false;
      return draw.Mesh ? request.Kind == CreatureDrawKind::SkeletalMesh && request.SkeletalMesh.get() == draw.Mesh
                       : request.Kind == CreatureDrawKind::TexturedPart && request.PartMesh == draw.Part;
    });
    if (issues != 1)
    {
      occlusion.Refusal = "target actor draw key is ambiguous in the actual render queue";
      return;
    }
  }
}

void RecordCarrierBodyIssue(LegacyHeldCarrierOcclusionAudit &occlusion,
                            const glm::mat4 &mvp, GLuint texture,
                            const BoneSkeletonCubeMeshCpu *mesh, CreaturePartMesh part)
{
  if (occlusion.Refusal)
    return;
  for (auto &draw : occlusion.Body)
  {
    if (draw.Mesh != mesh || (!mesh && draw.Part != part) ||
        draw.SubmittedMvp != mvp || draw.SubmittedTexture != texture)
      continue;
    ++draw.Issues;
    GLint program = 0, boundTexture = 0, samplerUnit = -1, activeTexture = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    draw.Program = static_cast<GLuint>(program);
    const GLint mvpLocation = program > 0 ? glGetUniformLocation(draw.Program, "mvp_matrix") : -1;
    const GLint samplerLocation = program > 0 ? glGetUniformLocation(draw.Program, "texture0") : -1;
    if (mvpLocation >= 0)
      glGetUniformfv(draw.Program, mvpLocation, glm::value_ptr(draw.BoundMvp));
    if (samplerLocation >= 0)
      glGetUniformiv(draw.Program, samplerLocation, &samplerUnit);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
    draw.UniformsPresent = mvpLocation >= 0 && samplerUnit == 0 && activeTexture == GL_TEXTURE0;
    if (draw.UniformsPresent)
      glGetIntegerv(GL_TEXTURE_BINDING_2D, &boundTexture);
    draw.Texture = static_cast<GLuint>(boundTexture);
    GLboolean depthWrite = GL_FALSE;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWrite);
    draw.DepthWrite = depthWrite == GL_TRUE;
    draw.DepthTest = glIsEnabled(GL_DEPTH_TEST) == GL_TRUE;
    draw.FaceCull = glIsEnabled(GL_CULL_FACE) == GL_TRUE;
    glGetIntegerv(GL_DEPTH_FUNC, &draw.DepthFunc);
    glGetIntegerv(GL_CULL_FACE_MODE, &draw.CullFaceMode);
    glGetIntegerv(GL_FRONT_FACE, &draw.FrontFace);
  }
}

void RecordCreatureDrawUniforms(LegacyLoosePrimitiveDrawAudit &draw, int *samplerUnit)
{
  GLint program = 0, boundTexture = 0;
  glGetIntegerv(GL_CURRENT_PROGRAM, &program);
  draw.Program = static_cast<GLuint>(program);
  const GLint samplerLocation =
      program != 0 ? glGetUniformLocation(draw.Program, "texture0") : -1;
  bool uniformsPresent = samplerLocation >= 0;
  if (uniformsPresent)
  {
    GLint unit = 0, previous = GL_TEXTURE0;
    glGetUniformiv(draw.Program, samplerLocation, &unit);
    if (samplerUnit)
      *samplerUnit = unit;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previous);
    glActiveTexture(GL_TEXTURE0 + unit);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &boundTexture);
    glActiveTexture(static_cast<GLenum>(previous));
  }
  draw.Texture = static_cast<GLuint>(boundTexture);
  const auto read = [&](const char *name, float *value)
  {
    const GLint location = program != 0 ? glGetUniformLocation(draw.Program, name) : -1;
    if (location < 0)
      uniformsPresent = false;
    else
      glGetUniformfv(draw.Program, location, value);
  };
  read("mvp_matrix", glm::value_ptr(draw.Mvp));
  read("uCreatureLight", glm::value_ptr(draw.Light));
  read("uCreatureLitEnabled", &draw.LitEnabled);
  read("uTint", glm::value_ptr(draw.Tint));
  read("uCreatureFogFactor", &draw.FogFactor);
  read("uFogEnabled", &draw.FogEnabled);
  read("uFogColor", glm::value_ptr(draw.FogColor));
  read("uEnvMinAmbient", &draw.EnvMinAmbient);
  read("uEnvDayFactor", &draw.EnvDayFactor);
  read("uEnvNightFactor", &draw.EnvNightFactor);
  read("uEnvSkyLightScale", &draw.EnvSkyLightScale);
  draw.UniformsPresent = uniformsPresent;
}

void RecordLegacyDrawMaterial(LegacyLoosePrimitiveDrawAudit &draw,
                              const BoneSkeletonCubeMeshCpu &mesh)
{
  ++draw.Issues;
  draw.MeshHash = mesh.GpuHash ? mesh.GpuHash : SkeletalMeshGpuHash(mesh);
  draw.IndexCount = mesh.indices.size();
  RecordCreatureDrawUniforms(draw);
}

NaturalActorTextureAudit ObserveActorTexture(GLuint expected, GLuint creatureProgram)
{
  NaturalActorTextureAudit texture;
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES) && defined(GL_FRAMEBUFFER_SRGB)
  GLint unit = 0, bound = 0;
  glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
  texture.ActiveUnit = unit - GL_TEXTURE0;
  if (!expected || static_cast<GLuint>(bound) != expected || texture.ActiveUnit != 0)
    return texture;
  if (creatureProgram)
  {
    const GLint sampler = glGetUniformLocation(creatureProgram, "texture0");
    GLint samplerUnit = -1;
    if (sampler >= 0)
      glGetUniformiv(creatureProgram, sampler, &samplerUnit);
    if (samplerUnit != 0)
      return texture;
  }
  glGetIntegerv(GL_SAMPLER_BINDING, &texture.SamplerBinding);
  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &texture.Width);
  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &texture.Height);
  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &texture.InternalFormat);
  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_RED_SIZE, &texture.RedBits);
  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_GREEN_SIZE, &texture.GreenBits);
  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_BLUE_SIZE, &texture.BlueBits);
  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_ALPHA_SIZE, &texture.AlphaBits);
  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_RED_TYPE, &texture.RedType);
  glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &texture.MinFilter);
  glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &texture.MagFilter);
  glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, &texture.WrapS);
  glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, &texture.WrapT);
  glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, &texture.BaseLevel);
  glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &texture.MaxLevel);
  texture.FramebufferSrgb = glIsEnabled(GL_FRAMEBUFFER_SRGB) == GL_TRUE;
  texture.Observed = true;
#else
  (void)expected;
  (void)creatureProgram;
#endif
  return texture;
}

bool MatchesSkinnedRequest(const SkinnedCreatureFieldAudit &audit,
                           const CreatureDrawRequest &request)
{
  return request.Kind == CreatureDrawKind::SkinnedMesh && audit.Primitive &&
         request.SkinnedPrimitive.get() == audit.Primitive &&
         request.BoneMatrices.get() == audit.Palette &&
         request.Texture == audit.Issue.SubmittedTexture &&
         request.Mvp == audit.Issue.SubmittedMvp;
}

bool MatchesRigidPart(const RigidCreatureFieldAudit::PartWitness &part,
                      const glm::mat4 &mvp, GLuint texture, CreaturePartMesh mesh)
{
  return part.MeshKind == mesh && part.Issue.SubmittedTexture == texture &&
         part.Issue.SubmittedMvp == mvp;
}

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
SkinnedCreatureFieldAudit::GlErrors ObserveSkinnedGlErrors()
{
  SkinnedCreatureFieldAudit::GlErrors errors;
  for (auto &code : errors.Codes)
  {
    const auto value = glGetError();
    if (value == GL_NO_ERROR)
      return errors;
    code = value;
    ++errors.Count;
  }
  errors.Truncated = true;
  return errors;
}

SkinnedCreatureFieldAudit::VertexAttribute ObserveSkinnedAttribute(GLuint index)
{
  SkinnedCreatureFieldAudit::VertexAttribute row;
  GLint name = 0, flag = 0;
  glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &name);
  row.Buffer = static_cast<GLuint>(name);
  glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_SIZE, &row.Size);
  glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_TYPE, &row.Type);
  glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &row.Stride);
  glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &flag);
  row.Enabled = flag == GL_TRUE;
  glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &flag);
  row.Normalized = flag == GL_TRUE;
  glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_INTEGER, &flag);
  row.Integer = flag == GL_TRUE;
  void *pointer = nullptr;
  glGetVertexAttribPointerv(index, GL_VERTEX_ATTRIB_ARRAY_POINTER, &pointer);
  row.Offset = reinterpret_cast<uintptr_t>(pointer);
  return row;
}

void HashSkinnedBytes(uint64_t &hash, const void *source, size_t byteCount)
{
  const auto *bytes = static_cast<const unsigned char *>(source);
  for (size_t i = 0; i < byteCount; ++i)
  {
    hash ^= bytes[i];
    hash *= 1099511628211ull;
  }
}

void ObserveRigidPartBuffers(RigidCreatureFieldAudit::PartWitness &part)
{
  constexpr size_t stride = 5 * sizeof(float);
  constexpr size_t vertexBytes = RigidCreatureFieldAudit::kVertices * stride;
  constexpr size_t indexBytes = sizeof(kCreaturePartIndices);
  static_assert(sizeof(float) == 4 && sizeof(unsigned int) == 4 && vertexBytes >= indexBytes);
  auto &gpu = part.Gpu;
  if (!gpu.PriorErrors.Clear() || !gpu.SnapshotErrors.Clear() || !gpu.VertexArray ||
      !gpu.ElementBuffer || !part.Issue.UniformsPresent || part.Issue.Program != gpu.ExpectedProgram ||
      !gpu.Attributes[0].Buffer ||
      (part.MeshKind != CreaturePartMesh::Box && part.MeshKind != CreaturePartMesh::RigidHead))
    return;
  for (size_t i = 0; i < gpu.Attributes.size(); ++i)
  {
    const auto &attr = gpu.Attributes[i];
    if (attr.Buffer != gpu.Attributes[0].Buffer || !attr.Enabled || attr.Normalized || attr.Integer ||
        attr.Size != (i == 0 ? 3 : 2) || attr.Offset != (i == 0 ? 0 : 3 * sizeof(float)) ||
        attr.Stride != static_cast<int>(stride) || attr.Type != GL_FLOAT)
      return;
  }
  std::array<float, RigidCreatureFieldAudit::kVertices * 2> uv{};
  if (part.MeshKind == CreaturePartMesh::RigidHead)
    BuildCreatureRigidHeadTexCoords(uv.data());
  else
    BuildCreatureBoxTexCoords(uv.data());
  gpu.CpuHashes.fill(14695981039346656037ull);
  for (size_t vertex = 0; vertex < RigidCreatureFieldAudit::kVertices; ++vertex)
  {
    HashSkinnedBytes(gpu.CpuHashes[0], kCreaturePartPositions + vertex * 3, 3 * sizeof(float));
    HashSkinnedBytes(gpu.CpuHashes[0], uv.data() + vertex * 2, 2 * sizeof(float));
  }
  HashSkinnedBytes(gpu.CpuHashes[1], kCreaturePartIndices, indexBytes);

  bool transferred = false;
  {
    struct RestoreArrayBuffer
    {
      GLint Name;
      ~RestoreArrayBuffer() { glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(Name)); }
    } restore{gpu.BeforeArrayBuffer};
    glBindBuffer(GL_ARRAY_BUFFER, gpu.Attributes[0].Buffer);
    glGetBufferParameteri64v(GL_ARRAY_BUFFER, GL_BUFFER_SIZE, &gpu.VertexBufferBytes);
    glGetBufferParameteri64v(GL_ELEMENT_ARRAY_BUFFER, GL_BUFFER_SIZE, &gpu.IndexBufferBytes);
    if (gpu.VertexBufferBytes == static_cast<int64_t>(vertexBytes) &&
        gpu.IndexBufferBytes == static_cast<int64_t>(indexBytes))
    {
      std::array<unsigned char, vertexBytes> scratch{};
      gpu.GpuHashes.fill(14695981039346656037ull);
      glGetBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(vertexBytes), scratch.data());
      HashSkinnedBytes(gpu.GpuHashes[0], scratch.data(), vertexBytes);
      glGetBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(indexBytes), scratch.data());
      HashSkinnedBytes(gpu.GpuHashes[1], scratch.data(), indexBytes);
      transferred = true;
    }
    gpu.TransferErrors = ObserveSkinnedGlErrors();
  }
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &gpu.AfterArrayBuffer);
  GLint vao = 0, element = 0;
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
  glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &element);
  gpu.RestoreErrors = ObserveSkinnedGlErrors();
  gpu.BufferStateRestored = gpu.BeforeArrayBuffer == gpu.AfterArrayBuffer &&
                            gpu.VertexArray == static_cast<GLuint>(vao) &&
                            gpu.ElementBuffer == static_cast<GLuint>(element) && gpu.RestoreErrors.Clear();
  gpu.Readback = transferred && gpu.TransferErrors.Clear() && gpu.BufferStateRestored;
}

void ObserveSkinnedBuffers(SkinnedCreatureFieldAudit &audit, const GltfPrimitiveCpu &primitive)
{
  auto &gpu = audit.Gpu;
  auto &palette = audit.PaletteGpu;
  const auto &mesh = primitive.mesh;
  constexpr size_t stride = 40;
  constexpr auto vertexBytes = SkinnedCreatureFieldAudit::kVertices * stride;
  constexpr auto indexBytes = SkinnedCreatureFieldAudit::kIndices * sizeof(uint32_t);
  constexpr auto paletteBytes = kCreatureBonePaletteMaxBones * sizeof(glm::mat4);
  static_assert(sizeof(float) == 4 && sizeof(unsigned int) == 4 && sizeof(glm::mat4) == 64);
  static_assert(SkinnedCreatureFieldAudit::kReadbackChunkBytes % stride == 0 &&
                SkinnedCreatureFieldAudit::kReadbackChunkBytes >= indexBytes);
  if (!gpu.PriorErrors.Clear() || !gpu.SnapshotErrors.Clear() || !gpu.VertexArray ||
      !gpu.ElementBuffer || !gpu.Attributes[0].Buffer || !palette.Buffer ||
      audit.Issue.Program != gpu.ExpectedProgram || !audit.Issue.UniformsPresent ||
      gpu.IndexCount != SkinnedCreatureFieldAudit::kIndices ||
      gpu.VertexCount != SkinnedCreatureFieldAudit::kVertices ||
      mesh.interleavedPosUv.size() != gpu.VertexCount * 5 ||
      primitive.jointIndices.size() != gpu.VertexCount * 4 ||
      primitive.jointWeights.size() != gpu.VertexCount * 4 ||
      mesh.indices.size() != gpu.IndexCount || palette.CpuCount != SkinnedCreatureFieldAudit::kBones ||
      palette.BindingPoint != static_cast<int>(kCreatureBonePaletteBindingPoint) ||
      palette.DeclaredBytes != static_cast<int>(paletteBytes) || palette.IndexedStart != 0 ||
      (palette.IndexedBytes != 0 && palette.IndexedBytes != static_cast<int64_t>(paletteBytes)))
    return;
  constexpr std::array<int, 4> sizes{3, 2, 4, 4};
  constexpr std::array<uintptr_t, 4> offsets{0, 12, 20, 24};
  for (size_t i = 0; i < gpu.Attributes.size(); ++i)
  {
    const auto &attr = gpu.Attributes[i];
    if (attr.Buffer != gpu.Attributes[0].Buffer || !attr.Enabled || attr.Normalized ||
        attr.Size != sizes[i] || attr.Offset != offsets[i] || attr.Stride != static_cast<int>(stride) ||
        attr.Integer != (i == 2) || attr.Type != (i == 2 ? GL_UNSIGNED_BYTE : GL_FLOAT))
      return;
  }

  gpu.CpuHashes.fill(14695981039346656037ull);
  HashSkinnedBytes(gpu.CpuHashes[0], mesh.interleavedPosUv.data(), mesh.interleavedPosUv.size() * sizeof(float));
  HashSkinnedBytes(gpu.CpuHashes[1], primitive.jointIndices.data(), primitive.jointIndices.size());
  HashSkinnedBytes(gpu.CpuHashes[2], primitive.jointWeights.data(), primitive.jointWeights.size() * sizeof(float));
  HashSkinnedBytes(gpu.CpuHashes[3], mesh.indices.data(), indexBytes);
  bool transferred = false;
  {
    struct RestoreBindings
    {
      const std::array<int, 2> &Names;
      ~RestoreBindings()
      {
        glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(Names[0]));
        glBindBuffer(GL_UNIFORM_BUFFER, static_cast<GLuint>(Names[1]));
      }
    } restore{gpu.BeforeBindings};
    glBindBuffer(GL_ARRAY_BUFFER, gpu.Attributes[0].Buffer);
    glBindBuffer(GL_UNIFORM_BUFFER, palette.Buffer);
    glGetBufferParameteri64v(GL_ARRAY_BUFFER, GL_BUFFER_SIZE, &gpu.VertexBufferBytes);
    glGetBufferParameteri64v(GL_ELEMENT_ARRAY_BUFFER, GL_BUFFER_SIZE, &gpu.IndexBufferBytes);
    glGetBufferParameteri64v(GL_UNIFORM_BUFFER, GL_BUFFER_SIZE, &palette.BufferBytes);
    if (gpu.VertexBufferBytes == static_cast<int64_t>(vertexBytes) &&
        gpu.IndexBufferBytes == static_cast<int64_t>(indexBytes) &&
        palette.BufferBytes == static_cast<int64_t>(paletteBytes))
    {
      std::array<unsigned char, SkinnedCreatureFieldAudit::kReadbackChunkBytes> scratch{};
      gpu.GpuHashes.fill(14695981039346656037ull);
      for (size_t offset = 0; offset < vertexBytes; offset += scratch.size())
      {
        const auto bytes = std::min(scratch.size(), vertexBytes - offset);
        glGetBufferSubData(GL_ARRAY_BUFFER, static_cast<GLintptr>(offset),
                           static_cast<GLsizeiptr>(bytes), scratch.data());
        for (size_t vertex = 0; vertex < bytes; vertex += stride)
        {
          HashSkinnedBytes(gpu.GpuHashes[0], scratch.data() + vertex, 20);
          HashSkinnedBytes(gpu.GpuHashes[1], scratch.data() + vertex + 20, 4);
          HashSkinnedBytes(gpu.GpuHashes[2], scratch.data() + vertex + 24, 16);
        }
      }
      glGetBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(indexBytes), scratch.data());
      HashSkinnedBytes(gpu.GpuHashes[3], scratch.data(), indexBytes);
      glGetBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof(palette.Matrices), palette.Matrices.data());
      transferred = true;
    }
    gpu.TransferErrors = ObserveSkinnedGlErrors();
  }
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &gpu.AfterBindings[0]);
  glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &gpu.AfterBindings[1]);
  gpu.RestoreErrors = ObserveSkinnedGlErrors();
  gpu.BufferStateRestored = gpu.BeforeBindings == gpu.AfterBindings && gpu.RestoreErrors.Clear();
  gpu.Readback = transferred && gpu.TransferErrors.Clear() && gpu.BufferStateRestored;
  if (gpu.Readback)
    palette.ReadCount = palette.Matrices.size();
}
#endif

void RecordRigidPartIssue(RigidCreatureFieldAudit::PartWitness &part, GLuint expectedProgram,
                          float appliedHitFlash)
{
  ++part.Issue.Issues;
  part.Issue.IndexCount = RigidCreatureFieldAudit::kIndices;
  part.AppliedHitFlash = appliedHitFlash;
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  auto &gpu = part.Gpu;
  gpu.Supported = true;
  gpu.PriorErrors = ObserveSkinnedGlErrors();
  RecordCreatureDrawUniforms(part.Issue, &gpu.SamplerUnit);
  part.Texture = ObserveActorTexture(part.Issue.Texture, part.Issue.Program);
  gpu.ExpectedProgram = expectedProgram;
  gpu.Mode = GL_TRIANGLES;
  gpu.IndexType = GL_UNSIGNED_INT;
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &gpu.BeforeArrayBuffer);
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &gpu.DrawFramebuffer);
  glGetIntegerv(GL_VIEWPORT, gpu.Viewport.data());
  GLint vao = 0, element = 0;
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
  glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &element);
  gpu.VertexArray = static_cast<GLuint>(vao);
  gpu.ElementBuffer = static_cast<GLuint>(element);
  for (GLuint i = 0; i < gpu.Attributes.size(); ++i)
    gpu.Attributes[i] = ObserveSkinnedAttribute(i);
  gpu.DepthTest = glIsEnabled(GL_DEPTH_TEST) == GL_TRUE;
  gpu.Cull = glIsEnabled(GL_CULL_FACE) == GL_TRUE;
  gpu.Blend = glIsEnabled(GL_BLEND) == GL_TRUE;
  glGetIntegerv(GL_DEPTH_FUNC, &gpu.DepthFunc);
  glGetIntegerv(GL_CULL_FACE_MODE, &gpu.CullFaceMode);
  glGetIntegerv(GL_FRONT_FACE, &gpu.FrontFace);
  glGetIntegerv(GL_BLEND_SRC_RGB, &gpu.BlendSrcRgb);
  glGetIntegerv(GL_BLEND_DST_RGB, &gpu.BlendDstRgb);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &gpu.BlendSrcAlpha);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &gpu.BlendDstAlpha);
  glGetIntegerv(GL_BLEND_EQUATION_RGB, &gpu.BlendEquationRgb);
  glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &gpu.BlendEquationAlpha);
  GLboolean depthWrite = GL_FALSE, colorWrite[4]{};
  glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWrite);
  glGetBooleanv(GL_COLOR_WRITEMASK, colorWrite);
  gpu.DepthWrite = depthWrite == GL_TRUE;
  for (size_t i = 0; i < gpu.ColorWrite.size(); ++i)
    gpu.ColorWrite[i] = colorWrite[i] == GL_TRUE;
  gpu.SnapshotErrors = ObserveSkinnedGlErrors();
  ObserveRigidPartBuffers(part);
#else
  (void)expectedProgram;
#endif
}

void RecordSkinnedIssue(SkinnedCreatureFieldAudit &audit, const GltfPrimitiveCpu &primitive,
                        GLuint expectedProgram, size_t indexCount)
{
  ++audit.Issues;
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  auto &gpu = audit.Gpu;
  auto &palette = audit.PaletteGpu;
  gpu.Supported = true;
  gpu.PriorErrors = ObserveSkinnedGlErrors();
  RecordLegacyDrawMaterial(audit.Issue, primitive.mesh);
  audit.Texture = ObserveActorTexture(audit.Issue.Texture, audit.Issue.Program);
  gpu.ExpectedProgram = expectedProgram;
  gpu.VertexCount = primitive.mesh.interleavedPosUv.size() / 5;
  gpu.IndexCount = indexCount;
  gpu.Mode = GL_TRIANGLES;
  gpu.IndexType = GL_UNSIGNED_INT;
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &gpu.BeforeBindings[0]);
  glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &gpu.BeforeBindings[1]);
  GLint vao = 0, element = 0;
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
  glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &element);
  gpu.VertexArray = static_cast<GLuint>(vao);
  gpu.ElementBuffer = static_cast<GLuint>(element);
  for (GLuint i = 0; i < gpu.Attributes.size(); ++i)
    gpu.Attributes[i] = ObserveSkinnedAttribute(i);
  gpu.DepthTest = glIsEnabled(GL_DEPTH_TEST) == GL_TRUE;
  gpu.Cull = glIsEnabled(GL_CULL_FACE) == GL_TRUE;
  gpu.Blend = glIsEnabled(GL_BLEND) == GL_TRUE;
  glGetIntegerv(GL_DEPTH_FUNC, &gpu.DepthFunc);
  glGetIntegerv(GL_BLEND_SRC_RGB, &gpu.BlendSrcRgb);
  glGetIntegerv(GL_BLEND_DST_RGB, &gpu.BlendDstRgb);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &gpu.BlendSrcAlpha);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &gpu.BlendDstAlpha);
  glGetIntegerv(GL_BLEND_EQUATION_RGB, &gpu.BlendEquationRgb);
  glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &gpu.BlendEquationAlpha);
  GLboolean depthWrite = GL_FALSE, colorWrite[4]{};
  glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWrite);
  glGetBooleanv(GL_COLOR_WRITEMASK, colorWrite);
  gpu.DepthWrite = depthWrite == GL_TRUE;
  for (size_t i = 0; i < gpu.ColorWrite.size(); ++i)
    gpu.ColorWrite[i] = colorWrite[i] == GL_TRUE;
  if (audit.Issue.Program)
  {
    const auto sampler = glGetUniformLocation(audit.Issue.Program, "texture0");
    if (sampler >= 0)
      glGetUniformiv(audit.Issue.Program, sampler, &gpu.SamplerUnit);
    palette.BlockIndex = glGetUniformBlockIndex(audit.Issue.Program, "BonePalette");
    if (palette.BlockIndex != GL_INVALID_INDEX)
    {
      glGetActiveUniformBlockiv(audit.Issue.Program, palette.BlockIndex, GL_UNIFORM_BLOCK_BINDING,
                                &palette.BindingPoint);
      glGetActiveUniformBlockiv(audit.Issue.Program, palette.BlockIndex, GL_UNIFORM_BLOCK_DATA_SIZE,
                                &palette.DeclaredBytes);
      if (palette.BindingPoint == static_cast<int>(kCreatureBonePaletteBindingPoint))
      {
        GLint name = 0;
        glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING, kCreatureBonePaletteBindingPoint, &name);
        palette.Buffer = static_cast<GLuint>(name);
        glGetInteger64i_v(GL_UNIFORM_BUFFER_START, kCreatureBonePaletteBindingPoint, &palette.IndexedStart);
        glGetInteger64i_v(GL_UNIFORM_BUFFER_SIZE, kCreatureBonePaletteBindingPoint, &palette.IndexedBytes);
      }
    }
  }
  palette.CpuCount = audit.Palette ? audit.Palette->size() : 0;
  gpu.SnapshotErrors = ObserveSkinnedGlErrors();
  ObserveSkinnedBuffers(audit, primitive);
#else
  (void)primitive;
  (void)expectedProgram;
  (void)indexCount;
#endif
}

bool MatchesLegacyWornRequest(const LegacyLoosePrimitiveDrawAudit &issue,
                              const CreatureDrawRequest &request)
{
  return request.Kind == CreatureDrawKind::SkeletalMesh &&
         issue.Mesh == request.SkeletalMesh.get() && issue.SubmittedMvp == request.Mvp &&
         issue.SubmittedTexture == request.Texture;
}

void CheckLegacyWornQueueKeys(NaturalWornBodyFieldAudit::LegacyWornWitness &legacy,
                              const std::vector<CreatureDrawRequest> &requests)
{
  if (legacy.Stamps != legacy.Primitives.size())
    return;
  for (const auto &primitive : legacy.Primitives)
  {
    const auto &issue = primitive.Issue;
    const auto sameAdmittedKey = [&](const auto &other)
    {
      return other.Issue.Mesh == issue.Mesh && other.Issue.SubmittedMvp == issue.SubmittedMvp &&
             other.Issue.SubmittedTexture == issue.SubmittedTexture;
    };
    const auto expected = std::count_if(legacy.Primitives.begin(), legacy.Primitives.end(), sameAdmittedKey);
    const auto actual = std::count_if(requests.begin(), requests.end(), [&](const auto &request)
    {
      return MatchesLegacyWornRequest(issue, request);
    });
    if (expected != actual)
      return;
  }
  legacy.QueueKeysQualified = true;
}

void RecordLegacyWornIssue(NaturalWornBodyFieldAudit::LegacyWornWitness &legacy,
                           const glm::mat4 &mvp, GLuint texture, const BoneSkeletonCubeMeshCpu &mesh)
{
  if (!legacy.QueueKeysQualified)
    return;
  for (auto &primitive : legacy.Primitives)
  {
    auto &issue = primitive.Issue;
    // Identical hat/head keys keep admission order through the stable queue sort.
    if (issue.Issues != 0 || issue.Mesh != &mesh || issue.SubmittedMvp != mvp ||
        issue.SubmittedTexture != texture)
      continue;
    RecordLegacyDrawMaterial(issue, mesh);
    primitive.Texture = ObserveActorTexture(issue.Texture, issue.Program);
    GLboolean depthWrite = GL_FALSE;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWrite);
    glGetIntegerv(GL_DEPTH_FUNC, &primitive.DepthFunc);
    primitive.DepthTest = glIsEnabled(GL_DEPTH_TEST) == GL_TRUE;
    primitive.DepthWrite = depthWrite == GL_TRUE;
    primitive.FaceCull = glIsEnabled(GL_CULL_FACE) == GL_TRUE;
    ++legacy.DrawCount;
    return;
  }
}

} // namespace render_diagnostics

void VerifyRigidCreatureQueue(RigidCreatureFieldAudit &audit, const CreatureDrawQueue &queue)
{
  if (audit.Refusal)
    return;
  const auto &requests = queue.InspectRequests();
  if (audit.PoseUpdates != 1 || audit.Admissions != audit.Parts.size() ||
      audit.ActorRangeFirst > audit.ActorRangeEnd || audit.ActorRangeEnd > requests.size() ||
      audit.ActorRangeEnd - audit.ActorRangeFirst != audit.Parts.size())
  {
    audit.Refusal = "selected rigid actor did not admit its complete textured range";
    return;
  }
  size_t first = requests.size(), last = 0;
  for (size_t i = 0; i < audit.Parts.size(); ++i)
  {
    auto &part = audit.Parts[i];
    const auto matches = [&](const CreatureDrawRequest &request)
    {
      return request.Kind == CreatureDrawKind::TexturedPart &&
             render_diagnostics::MatchesRigidPart(part, request.Mvp, request.Texture, request.PartMesh);
    };
    if (part.QueueIndex != audit.ActorRangeFirst + i || !matches(requests[part.QueueIndex]))
    {
      audit.Refusal = "selected rigid actor queue range does not match its source part admissions";
      return;
    }
    const auto &request = requests[part.QueueIndex];
    part.StampedLight = request.Light;
    part.StampedFog = request.Fog;
    ++audit.Stamps;
    size_t keyMatches = 0, rank = 0;
    for (size_t j = 0; j < requests.size(); ++j)
    {
      const auto &other = requests[j];
      keyMatches += static_cast<size_t>(matches(other));
      rank += static_cast<size_t>(CreatureDrawRequestLess(other, request) ||
                                  (j < part.QueueIndex && !CreatureDrawRequestLess(request, other)));
    }
    if (keyMatches != 1)
    {
      audit.Refusal = "selected rigid part draw key is ambiguous in the actual render queue";
      return;
    }
    part.FlushIndex = rank;
    first = std::min(first, rank);
    last = std::max(last, rank);
  }
  if (last - first + 1 != audit.Parts.size())
  {
    audit.Refusal = "another draw interleaves the selected rigid actor flush range";
    return;
  }
  audit.FlushFirst = first;
  audit.QueueKeysQualified = true;
}

} // namespace cutum
