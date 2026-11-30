#include "Render/Engine/CreatureDrawPass.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#include "Core/Memory/VisualAssetCensus.h"
#include "App/Platform/Log.h"
#include "Blocks/BlockRegistry.h"
#include "Core/StallTimer.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureBounds.h"
#include "Creatures/Core/CreatureCatalogTypes.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Locomotion/CreatureLocomotionFacts.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include "Creatures/Stats/CreatureVitals.h"
#include "Creatures/Visual/CarryPresentation.h"
#include "Creatures/Visual/CreatureBonePaletteGpu.h"
#include "Creatures/Visual/CreatureDrawContext.h"
#include "Creatures/Visual/CreatureMeshGpuCache.h"
#include "Creatures/Visual/CreatureMeshGpuHash.h"
#include "Creatures/Visual/CreatureVisibility.h"
#include "Creatures/Visual/CreatureVisual.h"
#include "Creatures/Visual/RigidCreatureFieldAudit.h"
#include "Creatures/Visual/SkinnedCreatureFieldAudit.h"
#include "Items/ItemDefinitionStorage.h"
#include "Items/EffectBillboardFieldAudit.h"
#include "Items/ItemDrawRequest.h"
#include "Items/ItemPresentationMath.h"
#include "Items/ItemSurfaceFieldObservation.h"
#include "Items/LegacyLooseItemDrawAudit.h"
#include "Items/LegacyHeldCarrierDrawAudit.h"
#include "Items/LegacyPhysicalCargoDrawAudit.h"
#include "Items/NaturalWornBodyFieldAudit.h"
#include "Pose/CreaturePoseParams.h"
#include "Pose/IUCreaturePosePresenter.h"
#include "Render/Camera/Camera.h"
#include "Render/Camera/CameraPerspective.h"
#include "Render/Camera/Frustum.h"
#include "Render/Engine/EnvironmentLight.h"
#include "Render/Engine/GeometryEngine.h"
#include "Render/Engine/TextRenderer.h"
#include "Render/GlIncludes.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "World/Chunks/Chunk.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/BlockWorld.h"
#include "World/Core/World.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Lighting/IULightingPipeline.h"
#include "World/Lighting/LightUtil.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Raycast/BlockRaycast.h"
#include "World/View/DistanceFog.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <glm/gtc/type_ptr.hpp>

namespace cutum
{

void UCreatureDrawPass::InspectVisualAssets(VisualAssetCensus &census) const
{
  census.AddQueue(Queue);
  if (ItemRenderer)
    ItemRenderer->InspectVisualAssets(census, VisualAssetOwner::World);
}


namespace
{
void CaptureCarrierBodyKeys(LegacyHeldCarrierOcclusionAudit &occlusion,
                            const std::vector<CreatureDrawRequest> &requests,
                            size_t first, size_t last)
{
  const auto count = last - first;
  // Bounds apply only to the one fixed diagnostic carrier.
  constexpr size_t maxDraws = 64, maxVertices = 8192, maxIndices = 12288;
  if (count == 0 || count > maxDraws)
  {
    occlusion.Refusal = "target actor has no supported bounded rigid prefix";
    return;
  }
  size_t vertices = 0, indices = 0;
  occlusion.Body.reserve(count);
  for (size_t i = first; i < last; ++i)
  {
    const auto &request = requests[i];
    LegacyHeldCarrierBodyIssue draw;
    draw.QueueIndex = i;
    draw.SubmittedMvp = request.Mvp;
    draw.SubmittedTexture = request.Texture;
    if (request.Kind == CreatureDrawKind::SkeletalMesh && request.SkeletalMesh)
    {
      const auto &mesh = *request.SkeletalMesh;
      constexpr size_t stride = 5;
      if (mesh.interleavedPosUv.size() % stride != 0)
      {
        occlusion.Refusal = "target actor rigid mesh has incomplete source vertices";
        return;
      }
      draw.Mesh = &mesh;
      draw.Positions = mesh.interleavedPosUv.data();
      draw.Indices = mesh.indices.data();
      draw.PositionStride = stride;
      draw.VertexCount = mesh.interleavedPosUv.size() / stride;
      draw.IndexCount = mesh.indices.size();
      draw.MeshHash = mesh.GpuHash ? mesh.GpuHash : SkeletalMeshGpuHash(mesh);
    }
    else if (request.Kind == CreatureDrawKind::TexturedPart)
    {
      draw.Part = request.PartMesh;
      draw.Positions = kCreaturePartPositions;
      draw.Indices = kCreaturePartIndices;
      draw.PositionStride = 3;
      draw.VertexCount = std::size(kCreaturePartPositions) / draw.PositionStride;
      draw.IndexCount = std::size(kCreaturePartIndices);
    }
    else
    {
      occlusion.Refusal = "target actor prefix contains an unsupported nonrigid draw";
      return;
    }
    if (draw.VertexCount == 0 || draw.IndexCount == 0 || draw.IndexCount % 3 != 0 ||
        draw.VertexCount > maxVertices - vertices || draw.IndexCount > maxIndices - indices)
    {
      occlusion.Refusal = "target actor rigid geometry exceeds the diagnostic source domain";
      return;
    }
    vertices += draw.VertexCount;
    indices += draw.IndexCount;
    occlusion.Body.push_back(draw);
  }
}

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

void RecordCreatureDrawUniforms(LegacyLoosePrimitiveDrawAudit &draw, int *samplerUnit = nullptr)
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

template <typename Audit>
void RecordLegacyPrimitive(Audit &audit, const glm::mat4 &mvp,
                           GLuint texture, const BoneSkeletonCubeMeshCpu &mesh)
{
  for (auto &draw : audit.Primitives)
  {
    // The keys identify an admitted request before the queue reorders it.
    if (draw.Mesh != &mesh || draw.SubmittedTexture != texture || draw.SubmittedMvp != mvp)
      continue;
    RecordLegacyDrawMaterial(draw, mesh);
#ifdef GL_FRAMEBUFFER_SRGB
    audit.FramebufferSrgb = glIsEnabled(GL_FRAMEBUFFER_SRGB) == GL_TRUE;
#endif
  }
}

NaturalActorTextureAudit ObserveActorTexture(GLuint expected, GLuint creatureProgram = 0)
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


bool UploadCreaturePartMesh(GLuint &vao, GLuint &vbo, GLuint &ebo,
                            const float *texCoords)
{
  float vertices[24 * 5];
  for (int v = 0; v < 24; ++v)
  {
    vertices[v * 5 + 0] = kCreaturePartPositions[v * 3 + 0];
    vertices[v * 5 + 1] = kCreaturePartPositions[v * 3 + 1];
    vertices[v * 5 + 2] = kCreaturePartPositions[v * 3 + 2];
    vertices[v * 5 + 3] = texCoords[v * 2 + 0];
    vertices[v * 5 + 4] = texCoords[v * 2 + 1];
  }

  if (vao == 0)
  {
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glGenBuffers(1, &ebo);
  }
  glBindVertexArray(vao);
  glBindBuffer(GL_ARRAY_BUFFER, vbo);
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(kCreaturePartIndices),
               kCreaturePartIndices, GL_STATIC_DRAW);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)0);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float),
                        (void *)(3 * sizeof(float)));
  glEnableVertexAttribArray(1);
  glBindVertexArray(0);
  return vao != 0;
}

} // namespace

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
             MatchesRigidPart(part, request.Mvp, request.Texture, request.PartMesh);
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

bool UCreatureDrawPass::InitBuffers(UShaderManager &shader_manager)
{
  creatureShader = shader_manager.CreateShader(
      "creature", "shaders/vshader.glsl", "shaders/fshader_creature.glsl");
  if (!creatureShader || !creatureShader->IsValid())
  {
    std::cerr << "Failed to create creature shader" << std::endl;
    return false;
  }

  creatureSkinnedShader = shader_manager.CreateShader(
      "creature_skinned", "shaders/vshader_creature_skinned.glsl",
      "shaders/fshader_creature_skinned.glsl");
  if (!creatureSkinnedShader || !creatureSkinnedShader->IsValid())
  {
    std::cerr << "Failed to create creature skinned shader" << std::endl;
    return false;
  }

  DestroyBuffers();
  InitCreatureBonePaletteGpu();
  BindCreatureBonePaletteBlock(creatureSkinnedShader->GetProgramID(),
                               kCreatureBonePaletteBindingPoint);
  ItemRenderer = std::make_unique<ItemSurfaceRenderer>();
  return ItemRenderer->Initialize(shader_manager) && InitPartBuffers() &&
         InitHeadPartBuffers() && InitBodyPartBuffers();
}

void UCreatureDrawPass::DestroyBuffers()
{
  ItemRenderer.reset();
  ItemRevision = 0;
  FrameBonePalette.reset();
  TimingProbe.Shutdown();
  if (creatureRigidHeadPartEBO)
  {
    glDeleteBuffers(1, &creatureRigidHeadPartEBO);
    creatureRigidHeadPartEBO = 0;
  }
  if (creatureRigidHeadPartVBO)
  {
    glDeleteBuffers(1, &creatureRigidHeadPartVBO);
    creatureRigidHeadPartVBO = 0;
  }
  if (creatureRigidHeadPartVAO)
  {
    glDeleteVertexArrays(1, &creatureRigidHeadPartVAO);
    creatureRigidHeadPartVAO = 0;
  }
  if (creatureBodyPartEBO)
  {
    glDeleteBuffers(1, &creatureBodyPartEBO);
    creatureBodyPartEBO = 0;
  }
  if (creatureBodyPartVBO)
  {
    glDeleteBuffers(1, &creatureBodyPartVBO);
    creatureBodyPartVBO = 0;
  }
  if (creatureBodyPartVAO)
  {
    glDeleteVertexArrays(1, &creatureBodyPartVAO);
    creatureBodyPartVAO = 0;
  }
  if (creatureHeadPartEBO)
  {
    glDeleteBuffers(1, &creatureHeadPartEBO);
    creatureHeadPartEBO = 0;
  }
  if (creatureHeadPartVBO)
  {
    glDeleteBuffers(1, &creatureHeadPartVBO);
    creatureHeadPartVBO = 0;
  }
  if (creatureHeadPartVAO)
  {
    glDeleteVertexArrays(1, &creatureHeadPartVAO);
    creatureHeadPartVAO = 0;
  }
  if (creaturePartEBO)
  {
    glDeleteBuffers(1, &creaturePartEBO);
    creaturePartEBO = 0;
  }
  if (creaturePartVBO)
  {
    glDeleteBuffers(1, &creaturePartVBO);
    creaturePartVBO = 0;
  }
  if (creaturePartVAO)
  {
    glDeleteVertexArrays(1, &creaturePartVAO);
    creaturePartVAO = 0;
  }
  if (creatureBillboardEBO)
  {
    glDeleteBuffers(1, &creatureBillboardEBO);
    creatureBillboardEBO = 0;
  }
  if (creatureBillboardVBO)
  {
    glDeleteBuffers(1, &creatureBillboardVBO);
    creatureBillboardVBO = 0;
  }
  if (creatureBillboardVAO)
  {
    glDeleteVertexArrays(1, &creatureBillboardVAO);
    creatureBillboardVAO = 0;
  }
  DestroyCreatureBonePaletteGpu();
}

bool UCreatureDrawPass::InitPartBuffers()
{
  if (creaturePartVAO != 0)
  {
    return true;
  }
  float texCoords[48];
  BuildCreatureBoxTexCoords(texCoords);
  return UploadCreaturePartMesh(creaturePartVAO, creaturePartVBO,
                                creaturePartEBO, texCoords);
}

bool UCreatureDrawPass::InitHeadPartBuffers()
{
  if (creatureHeadPartVAO != 0)
  {
    return true;
  }
  float texCoords[48];
  BuildCreatureHeadTexCoords(texCoords);
  return UploadCreaturePartMesh(creatureHeadPartVAO, creatureHeadPartVBO,
                                creatureHeadPartEBO, texCoords);
}

bool UCreatureDrawPass::InitBodyPartBuffers()
{
  if (creatureBodyPartVAO != 0)
  {
    return true;
  }
  float texCoords[48];
  BuildCreatureBodyTexCoords(texCoords);
  return UploadCreaturePartMesh(creatureBodyPartVAO, creatureBodyPartVBO,
                                creatureBodyPartEBO, texCoords);
}

bool UCreatureDrawPass::InitRigidHeadPartBuffers()
{
  if (creatureRigidHeadPartVAO != 0)
  {
    return true;
  }
  float texCoords[48];
  BuildCreatureRigidHeadTexCoords(texCoords);
  return UploadCreaturePartMesh(creatureRigidHeadPartVAO,
                                creatureRigidHeadPartVBO,
                                creatureRigidHeadPartEBO, texCoords);
}

bool UCreatureDrawPass::InitBillboardBuffers()
{
  if (creatureBillboardVAO != 0)
  {
    return true;
  }
  const float vertices[] = {
      -0.5f, -0.5f, 0.0f, 0.0f, 1.0f, 0.5f,  -0.5f, 0.0f, 1.0f, 1.0f,
      0.5f,  0.5f,  0.0f, 1.0f, 0.0f, -0.5f, 0.5f,  0.0f, 0.0f, 0.0f,
  };
  const unsigned int indices[] = {0, 1, 2, 0, 2, 3};
  glGenVertexArrays(1, &creatureBillboardVAO);
  glGenBuffers(1, &creatureBillboardVBO);
  glGenBuffers(1, &creatureBillboardEBO);
  glBindVertexArray(creatureBillboardVAO);
  glBindBuffer(GL_ARRAY_BUFFER, creatureBillboardVBO);
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, creatureBillboardEBO);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices,
               GL_STATIC_DRAW);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)0);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float),
                        (void *)(3 * sizeof(float)));
  glEnableVertexAttribArray(1);
  glBindVertexArray(0);
  return creatureBillboardVAO != 0;
}

void UCreatureDrawPass::DrawTexturedPart(const glm::mat4 &mvp, GLuint texture,
                                         CreaturePartMesh mesh)
{
  if (texture == 0 || !creatureShader || !creatureShader->IsValid())
  {
    return;
  }
  GLuint vao = 0;
  switch (mesh)
  {
  case CreaturePartMesh::Head:
    if (creatureHeadPartVAO == 0 && !InitHeadPartBuffers())
    {
      return;
    }
    vao = creatureHeadPartVAO;
    break;
  case CreaturePartMesh::Body:
    if (creatureBodyPartVAO == 0 && !InitBodyPartBuffers())
    {
      return;
    }
    vao = creatureBodyPartVAO;
    break;
  case CreaturePartMesh::RigidHead:
    if (creatureRigidHeadPartVAO == 0 && !InitRigidHeadPartBuffers())
    {
      return;
    }
    vao = creatureRigidHeadPartVAO;
    break;
  case CreaturePartMesh::Box:
  default:
    if (creaturePartVAO == 0 && !InitPartBuffers())
    {
      return;
    }
    vao = creaturePartVAO;
    break;
  }

  glEnable(GL_DEPTH_TEST);
  glEnable(GL_CULL_FACE);

  glBindTexture(GL_TEXTURE_2D, texture);
  creatureShader->Use();
  creatureShader->SetInt("texture0", 0);
  creatureShader->SetVec4("uTint", glm::vec4(1.0f + ActiveHitFlash01,
                                             1.0f + ActiveHitFlash01,
                                             1.0f + ActiveHitFlash01, 1.0f));
  creatureShader->SetMat4("mvp_matrix", mvp);
  creatureShader->SetVec2("uCreatureLight", ActiveLight);
  creatureShader->SetFloat("uCreatureFogFactor", ActiveFog);

  glBindVertexArray(vao);
  auto *rigid = URigidCreatureFieldAuditScope::Current;
  RigidCreatureFieldAudit::PartWitness *rigidPart = nullptr;
  if (rigid && rigid->QueueKeysQualified && !rigid->Refusal)
  {
    const auto part = std::find_if(rigid->Parts.begin(), rigid->Parts.end(), [&](const auto &row) {
      return MatchesRigidPart(row, mvp, texture, mesh);
    });
    if (part != rigid->Parts.end())
    {
      if (part->Issue.Issues || part->FlushIndex != rigid->FlushFirst + rigid->Issues)
        rigid->Refusal = "selected rigid part issued out of the qualified queue order";
      else
        rigidPart = &*part;
    }
  }
  if (rigidPart && !rigid->Issues && rigid->RecordStage)
    rigid->RecordStage(rigid->RecordOwner, RigidCreatureDrawStage::Before);
  glDrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_INT, 0);
  if (rigidPart)
  {
    RecordRigidPartIssue(*rigidPart, creatureShader->GetProgramID(), ActiveHitFlash01);
    rigidPart->IssueOrder = rigid->Issues++;
    if (rigid->Issues == rigid->Parts.size() && rigid->RecordStage)
      rigid->RecordStage(rigid->RecordOwner, RigidCreatureDrawStage::After);
  }
  if (auto *audit = UHeldLegacyCarrierDrawAuditScope::Current; audit && audit->Occlusion)
    RecordCarrierBodyIssue(*audit->Occlusion, mvp, texture, nullptr, mesh);
  if (auto *audit = ULegacyPhysicalCargoDrawAuditScope::Current)
    RecordCarrierBodyIssue(audit->Occlusion, mvp, texture, nullptr, mesh);
  if (auto *audit = UNaturalWornBodyFieldAuditScope::Current)
    RecordCarrierBodyIssue(audit->BodyPrefix, mvp, texture, nullptr, mesh);
  glBindVertexArray(0);

  creatureShader->Unuse();
  glBindTexture(GL_TEXTURE_2D, 0);
  ++Stats.CreatureDrawCalls;
}

void UCreatureDrawPass::DrawBillboard(const glm::mat4 &mvp, GLuint texture,
                                      const glm::vec4 &tint)
{
  if (texture == 0 || !creatureShader || !creatureShader->IsValid())
  {
    return;
  }
  if (creatureBillboardVAO == 0 && !InitBillboardBuffers())
  {
    return;
  }

  GLboolean blendEnabled;
  glGetBooleanv(GL_BLEND, &blendEnabled);
  GLint blendSrcRgb, blendDstRgb, blendSrcAlpha, blendDstAlpha;
  glGetIntegerv(GL_BLEND_SRC_RGB, &blendSrcRgb);
  glGetIntegerv(GL_BLEND_DST_RGB, &blendDstRgb);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &blendSrcAlpha);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &blendDstAlpha);

  glEnable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE);

  glBindTexture(GL_TEXTURE_2D, texture);
  creatureShader->Use();
  creatureShader->SetInt("texture0", 0);
  creatureShader->SetVec4("uTint", tint);
  creatureShader->SetMat4("mvp_matrix", mvp);
  // Glow/effect billboards are not lit by the world.
  creatureShader->SetFloat("uCreatureLitEnabled", 0.0f);
  glBindVertexArray(creatureBillboardVAO);
  glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, 0);
  RecordEffectBillboardFieldIssue();
  glBindVertexArray(0);
  creatureShader->SetFloat("uCreatureLitEnabled", LightingActive ? 1.0f : 0.0f);
  creatureShader->Unuse();
  glBindTexture(GL_TEXTURE_2D, 0);

  glBlendFunc(blendSrcRgb, blendDstRgb);
  glBlendFuncSeparate(blendSrcRgb, blendDstRgb, blendSrcAlpha, blendDstAlpha);
  if (!blendEnabled)
  {
    glDisable(GL_BLEND);
  }
  ++Stats.CreatureDrawCalls;
}

void UCreatureDrawPass::DrawBoneSkeletonMesh(
    const glm::mat4 &mvp, GLuint texture, const BoneSkeletonCubeMeshCpu &mesh)
{
  if (texture == 0 || mesh.interleavedPosUv.empty() || mesh.indices.empty() ||
      !creatureShader || !creatureShader->IsValid())
  {
    return;
  }

  const GLuint vao =
      CreatureMeshGpuCache::Instance().GetOrCreateSkeletalMeshVao(mesh);
  if (vao == 0)
  {
    return;
  }

  glEnable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);

  glBindTexture(GL_TEXTURE_2D, texture);
  creatureShader->Use();
  creatureShader->SetInt("texture0", 0);
  creatureShader->SetVec4("uTint", glm::vec4(1.0f + ActiveHitFlash01,
                                             1.0f + ActiveHitFlash01,
                                             1.0f + ActiveHitFlash01, 1.0f));
  creatureShader->SetMat4("mvp_matrix", mvp);
  creatureShader->SetVec2("uCreatureLight", ActiveLight);
  creatureShader->SetFloat("uCreatureFogFactor", ActiveFog);

  glBindVertexArray(vao);
  glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(mesh.indices.size()),
                 GL_UNSIGNED_INT, 0);
  if (const auto *audit = UItemSurfaceDrawAuditScope::Current;
      audit && audit->LegacyLoose)
    RecordLegacyPrimitive(*audit->LegacyLoose, mvp, texture, mesh);
  if (auto *audit = UHeldLegacyCarrierDrawAuditScope::Current)
  {
    RecordLegacyPrimitive(*audit, mvp, texture, mesh);
    if (audit->Occlusion)
      RecordCarrierBodyIssue(*audit->Occlusion, mvp, texture, &mesh, CreaturePartMesh::Box);
  }
  if (auto *audit = ULegacyPhysicalCargoDrawAuditScope::Current)
  {
    RecordLegacyPrimitive(*audit, mvp, texture, mesh);
    RecordCarrierBodyIssue(audit->Occlusion, mvp, texture, &mesh, CreaturePartMesh::Box);
  }
  if (auto *audit = UNaturalWornBodyFieldAuditScope::Current)
  {
    RecordCarrierBodyIssue(audit->BodyPrefix, mvp, texture, &mesh, CreaturePartMesh::Box);
    if (audit->LegacyProfile)
      RecordLegacyWornIssue(audit->LegacyWorn, mvp, texture, mesh);
    auto &torso = audit->Torso;
    if (torso.Mesh == &mesh && torso.Issue.SubmittedMvp == mvp && torso.Issue.SubmittedTexture == texture)
    {
      RecordLegacyDrawMaterial(torso.Issue, mesh);
      torso.Texture = ObserveActorTexture(torso.Issue.Texture, torso.Issue.Program);
    }
  }
  glBindVertexArray(0);

  creatureShader->Unuse();
  glBindTexture(GL_TEXTURE_2D, 0);
  ++Stats.CreatureDrawCalls;
}

void UCreatureDrawPass::DrawItemSurface(const ItemDrawRequest &request,
                                        UWorld &world)
{
  if (!ItemRenderer || !request.Asset)
    return;
  if (ItemRevision != UItemDefinitionStorage::ContentRevision())
  {
    ItemRenderer->Clear();
    ItemRevision = UItemDefinitionStorage::ContentRevision();
  }
  auto light = ActiveLight;
  std::optional<SceneLightSample> own_sample;
  glm::ivec3 sample_cell(0);
  bool rounded_cell_solid = false;
  if (request.LightSamplePosition && ItemLocalLight)
  {
    const auto own_light = UWorldItemSystem::RequestDrawLight(
        world, *request.LightSamplePosition);
    sample_cell = own_light.Cell;
    rounded_cell_solid = own_light.RoundedCellSolid;
    own_sample = own_light.Sample;
    const auto &sample = *own_sample;
    // A previous creature/body light is a presentation fallback only.
    if (sample.IsReady())
    {
      const auto packed = *sample.packed;
      light = glm::vec2(UnpackSky(packed), UnpackBlock(packed)) /
              float(kMaxLightLevel);
    }
  }
  auto profile = ItemFrameProfile;
  const auto &env = world.GetEnvironmentState();
  profile.LightIntensity = ItemWorldLightIntensity(
      light, env.DayNightFactor, env.MoonNightFactor,
      SkyLightScaleFromWeather(env.WeatherSkyAttenuation,
                               env.PrecipitationIntensity),
      world.GetLightingSettings().MinAmbient);
  profile.Fog = ActiveFog;
  if (request.LightSamplePosition)
  {
    auto d = *request.LightSamplePosition - profile.CameraPosition;
    if (ItemFogHorizontal)
      d.y = 0;
    profile.Fog =
        ItemFogEnabled
            ? std::pow(
                  std::clamp((glm::length(d) - ItemFogStart) /
                                 std::max(ItemFogEnd - ItemFogStart, .001f),
                             0.f, 1.f),
                  ItemFogDensity)
            : 0.f;
  }
  glEnable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  ItemSurfaceFieldFrame *fieldFrame = nullptr;
  auto *natural = UNaturalWornBodyFieldAuditScope::Current;
  if (natural && natural->Worn.Request != &request)
    natural = nullptr;
  if (const auto *scope = UItemSurfaceDrawAuditScope::Current;
      scope && scope->Field && scope->Field->Optical &&
      scope->Field->ItemInstance == request.LightSampleInstance &&
      request.LightSamplePosition && own_sample)
  {
    // The opt-in source selector needs raw environment/profile inputs before
    // admitting a phase. No shader state, draw matrix or readback selects it.
    auto &frame = scope->Field->Frame;
    frame.DayFactor = env.DayNightFactor;
    frame.MoonFactor = env.MoonNightFactor;
    frame.SkyAttenuation = env.WeatherSkyAttenuation;
    frame.Precipitation = env.PrecipitationIntensity;
    frame.MinAmbient = world.GetLightingSettings().MinAmbient;
    frame.ProfileCamera = profile.CameraPosition;
    frame.ProfileLightDirection = profile.LightDirection;
    frame.ProfileFogColor = profile.FogColor;
    frame.ProfileAmbient = profile.Ambient;
    frame.FogEnabled = ItemFogEnabled;
    frame.FogHorizontal = ItemFogHorizontal;
    frame.FogStart = ItemFogStart;
    frame.FogEnd = ItemFogEnd;
    frame.FogDensity = ItemFogDensity;
  }
  if (const auto *scope = UItemSurfaceDrawAuditScope::Current;
      scope && scope->Field && scope->Field->ItemInstance == request.LightSampleInstance &&
      request.LightSamplePosition && own_sample &&
      scope->Field->Phase(*own_sample, sample_cell))
  {
    auto &frame = scope->Field->Frame;
    ++frame.MatchingRequests;
    if (frame.Admissions == 1 && frame.MatchingRequests == 1)
    {
      fieldFrame = &frame;
      frame.WorldEpoch = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
      frame.StreamingFrameEpoch = world.GetStreamingFrameEpoch();
      frame.SamplePosition = *request.LightSamplePosition;
      frame.SampleCell = sample_cell;
      frame.RoundedCellSolid = rounded_cell_solid;
      frame.OwnSample = *own_sample;
      frame.Physical = true; // Phase admits only Computed or Transient physical samples.
      frame.OwnSampleUsed = own_sample->IsReady();
      frame.PresentationPair = light;
      frame.ModelPath = request.Path;
      frame.CpuGain = profile.LightIntensity;
      frame.DayFactor = env.DayNightFactor;
      frame.MoonFactor = env.MoonNightFactor;
      frame.SkyAttenuation = env.WeatherSkyAttenuation;
      frame.Precipitation = env.PrecipitationIntensity;
      frame.MinAmbient = world.GetLightingSettings().MinAmbient;
      frame.ProfileCamera = profile.CameraPosition;
      frame.ProfileLightDirection = profile.LightDirection;
      frame.ProfileFogColor = profile.FogColor;
      frame.ProfileAmbient = profile.Ambient;
      frame.FogEnabled = ItemFogEnabled;
      frame.FogHorizontal = ItemFogHorizontal;
      frame.FogStart = ItemFogStart;
      frame.FogEnd = ItemFogEnd;
      frame.FogDensity = ItemFogDensity;
    }
  }
  if (natural)
  {
    auto &worn = natural->Worn;
    ++worn.Flushes;
    worn.OwnSamplePositionPresent = request.LightSamplePosition.has_value();
    auto &frame = worn.Issues;
    frame.WorldEpoch = natural->WorldEpoch;
    frame.StreamingFrameEpoch = natural->FrameEpoch;
    frame.PresentationPair = light;
    frame.ModelPath = request.Path;
    frame.CpuGain = profile.LightIntensity;
    frame.DayFactor = env.DayNightFactor;
    frame.MoonFactor = env.MoonNightFactor;
    frame.SkyAttenuation = env.WeatherSkyAttenuation;
    frame.Precipitation = env.PrecipitationIntensity;
    frame.MinAmbient = world.GetLightingSettings().MinAmbient;
    frame.ProfileCamera = profile.CameraPosition;
    frame.ProfileLightDirection = profile.LightDirection;
    frame.ProfileFogColor = profile.FogColor;
    frame.ProfileAmbient = profile.Ambient;
    frame.FogEnabled = ItemFogEnabled;
    fieldFrame = &frame;
  }
  const auto drawn =
      ItemRenderer->Draw(request.Asset, request.Path, request.ViewProjection,
                         request.Model, request.State, profile, nullptr, fieldFrame);
  if (natural)
  {
    auto &worn = natural->Worn;
    worn.DrawCount = drawn;
    const auto &issues = worn.Issues.Draws;
    if (!issues.empty() && std::all_of(issues.begin(), issues.end(), [&](const auto &issue)
        { return issue.Texture == issues.front().Texture && issue.ActiveTextureUnit == 0 && issue.AlbedoUnit == 0; }))
      worn.Texture = ObserveActorTexture(issues.front().Texture);
  }
  if (own_sample && UJobStageTrace::VisualBlackTraceEnabled())
  {
    const auto packed = own_sample->packed.value_or(0);
    CubatariumLogInfo(
        "WorldItemLightDraw",
        "world_epoch=" +
            std::to_string(world.GetMeshService()
                               .GetCache()
                               .GetCaptureStore()
                               .WorldEpoch()) +
            " frame_epoch=" + std::to_string(world.GetStreamingFrameEpoch()) +
            " item=" + request.Path.parent_path().filename().string() +
            " instance=" + std::to_string(request.LightSampleInstance) +
            " physical=" +
            std::to_string(
                own_sample->state == SceneLightState::FlatConstant ? 0 : 1) +
            " cell=(" + std::to_string(sample_cell.x) + "," +
            std::to_string(sample_cell.y) + "," +
            std::to_string(sample_cell.z) + ")" +
            " ready=" + std::to_string(own_sample->IsReady() ? 1 : 0) +
            " state=" + std::to_string(static_cast<int>(own_sample->state)) +
            " sky=" + std::to_string(UnpackSky(packed)) + " block_light=" +
            std::to_string(UnpackBlock(packed)) + " field_incarnation=" +
            std::to_string(own_sample->field_incarnation) +
            " field_revision=" + std::to_string(own_sample->field_revision) +
            " drawn_primitives=" + std::to_string(drawn));
  }
  Stats.CreatureDrawCalls += drawn;
}

void UCreatureDrawPass::InspectGpuBuffers(TerrainGpuBufferCensus &out) const
{
  using Role = TerrainGpuBufferRole;
  for (const auto name : {creaturePartVBO, creatureHeadPartVBO, creatureBodyPartVBO,
                         creatureRigidHeadPartVBO, creatureBillboardVBO})
    out.Add(Role::CreaturePartVertices, name);
  for (const auto name : {creaturePartEBO, creatureHeadPartEBO, creatureBodyPartEBO,
                         creatureRigidHeadPartEBO, creatureBillboardEBO})
    out.Add(Role::CreaturePartIndices, name);
  if (ItemRenderer)
    ItemRenderer->InspectGpuBuffers(out, Role::WorldHeldSurfaceVertices, Role::WorldHeldSurfaceIndices);
}

void UCreatureDrawPass::DrawSkinnedMesh(
    const glm::mat4 &mvp, GLuint texture, const GltfPrimitiveCpu &mesh,
    const std::shared_ptr<const std::vector<glm::mat4>> &boneMatrices)
{
  if (texture == 0 || mesh.mesh.interleavedPosUv.empty() ||
      mesh.mesh.indices.empty() || !creatureSkinnedShader ||
      !creatureSkinnedShader->IsValid() || !boneMatrices ||
      boneMatrices->empty())
  {
    return;
  }

  size_t indexCount = 0;
  const GLuint vao =
      CreatureMeshGpuCache::Instance().GetOrCreateGltfSkinnedMeshVao(
          mesh, indexCount);
  if (vao == 0)
  {
    return;
  }

  glEnable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);

  glBindTexture(GL_TEXTURE_2D, texture);
  creatureSkinnedShader->Use();
  creatureSkinnedShader->SetInt("texture0", 0);
  creatureSkinnedShader->SetVec4(
      "uTint", glm::vec4(1.0f + ActiveHitFlash01, 1.0f + ActiveHitFlash01,
                         1.0f + ActiveHitFlash01, 1.0f));
  creatureSkinnedShader->SetMat4("mvp_matrix", mvp);
  creatureSkinnedShader->SetVec2("uCreatureLight", ActiveLight);
  creatureSkinnedShader->SetFloat("uCreatureFogFactor", ActiveFog);
  BindCreatureBonePaletteBlock(creatureSkinnedShader->GetProgramID(),
                               kCreatureBonePaletteBindingPoint);
  // All primitives of one creature share the palette pointer; upload it once
  // per creature per frame instead of once per primitive (audit V7).
  if (boneMatrices != FrameBonePalette)
  {
    const size_t boneCount = UploadCreatureBonePaletteGpu(*boneMatrices);
    if (boneCount > 0)
    {
      ++Stats.CreatureBoneMatrixUploads;
    }
    FrameBonePalette = boneMatrices;
  }

  glBindVertexArray(vao);
  auto *audit = USkinnedCreatureFieldAuditScope::Current;
  if (audit && (!audit->QueueKeyQualified || audit->QueuedMatches != 1 || audit->Issues != 0 ||
                audit->Primitive != &mesh || audit->Palette != boneMatrices.get() ||
                audit->Issue.SubmittedMvp != mvp || audit->Issue.SubmittedTexture != texture))
    audit = nullptr;
  if (audit && audit->RecordStage)
    audit->RecordStage(audit->RecordOwner, SkinnedCreatureDrawStage::Before);
  glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(indexCount),
                 GL_UNSIGNED_INT, 0);
  if (audit)
  {
    RecordSkinnedIssue(*audit, mesh, creatureSkinnedShader->GetProgramID(), indexCount);
    if (audit->RecordStage)
      audit->RecordStage(audit->RecordOwner, SkinnedCreatureDrawStage::After);
  }
  glBindVertexArray(0);

  creatureSkinnedShader->Unuse();
  glBindTexture(GL_TEXTURE_2D, 0);
  ++Stats.CreatureDrawCalls;
}

static void RecordCreatureLightBench(bool lightBench, int lightSamples,
                                     double lightSampleMs, bool localLight)
{
  if (lightBench && lightSamples > 0)
  {
    static int benchFrames = 0;
    static double benchTotalMs = 0.0;
    static int benchSamples = 0;
    benchTotalMs += lightSampleMs;
    benchSamples += lightSamples;
    if (++benchFrames % 300 == 0)
    {
      char line[200];
      std::snprintf(line, sizeof(line),
                    "local=%d avg %.4f ms/frame, %.2f us/creature "
                    "(%d creatures last frame)",
                    localLight ? 1 : 0, benchTotalMs / 300.0,
                    benchSamples > 0 ? benchTotalMs * 1000.0 / benchSamples
                                     : 0.0,
                    lightSamples);
      StallLogLine("CreatureLightBench", line, 0.0);
      benchTotalMs = 0.0;
      benchSamples = 0;
    }
  }
}

void UCreatureDrawPass::FinishCreatureFrame(
    UWorld &world, const glm::mat4 &viewProj, UGeometryEngine &engine,
    bool labels, bool lightBench, int lightSamples, double lightSampleMs,
    bool localLight)
{
  // Other users of the creature programs (GUI previews) draw unlit.
  LightingActive = false;
  ApplyCreatureLightUniforms(world, false);
  ActiveLight = glm::vec2(1.0f, 0.0f);

  RecordCreatureLightBench(lightBench, lightSamples, lightSampleMs, localLight);

  if (labels)
  {
    DrawCreatureLabels(world, viewProj, engine);
  }
  TimingProbe.EndFrame(Stats);
}

void UCreatureDrawPass::Render(UWorld &world, UGeometryEngine &engine,
                               const RenderSettings &render)
{
  auto camera = world.GetCurrentUserCamera();
  if (!camera)
  {
    return;
  }
  const glm::mat4 viewProj = camera->GetProjection() * camera->GetViewMatrix();
  const float dt = static_cast<float>(camera->GetDeltaTime());
  const CreatureId controlledId = world.GetControlledCreatureId();
  Stats.Reset();
  Queue.Clear();
  FrameBonePalette.reset();

  const Frustum frustum = Frustum::FromViewProjection(viewProj);
  const glm::vec3 cameraPos = camera->GetRenderPosition();
  TimingProbe.BeginFrame(dt, cameraPos.x, cameraPos.y, cameraPos.z);

  // Narrow draw context for the visual backends: queue, textures, settings,
  // camera position and item definitions (audit V13/V9).
  CreatureDrawContext drawContext;
  drawContext.Queue = &Queue;
  drawContext.Textures = engine.GetCreatureTextureStorage().get();
  drawContext.Settings = &engine.GetRenderSettings();
  drawContext.CameraPosition = cameraPos;
  drawContext.Items = world.GetItemDefinitionStorage();

  // Creature visibility must not exceed world visibility: terrain fades out
  // at the distance-fog horizon, which the world can pull tighter than the
  // visual render distance (near water, streaming holes). Cull creatures at
  // that same horizon and fade them with the same fog — they used to draw
  // crisp beyond the fog wall (user report).
  float maxDistBlocks = static_cast<float>(world.GetEffectiveRenderDistance()) *
                        static_cast<float>(CHUNK_SIZE);
  DistanceFogParams creatureFog;
  bool creatureFogEnabled = false;
  if (render.DistanceFog)
  {
    creatureFog = ComputeDistanceFog(
        world.GetEffectiveFogRenderDistance(),
        engine.GetUnderwaterFogPass().GetFogColor(),
        render.DistanceFogStartRatio, world.GetEffectiveFogStartRatio(),
        render.DistanceFogDensity,
        world.GetEffectiveFogEndMarginBlocks(render.DistanceFogEndMarginBlocks),
        world.GetPresentedFogHorizonBlocks(),
        world.GetPresentedFogStartBlocks());
    maxDistBlocks = std::min(maxDistBlocks, creatureFog.End);
    creatureFogEnabled = true;
    ApplyCreatureFogUniforms(render,
                             engine.GetUnderwaterFogPass().GetFogColor());
  }

  ++FrameCounter;
  LightingActive = true;
  ApplyCreatureLightUniforms(world, LightingActive);
  // Env overrides for QA runs (CUBA_CREATURE_LABELS=1,
  // CUBA_CREATURE_LOCAL_LIGHT=0).
  static const bool envLabels = std::getenv("CUBA_CREATURE_LABELS") != nullptr;
  static const char *envLocal = std::getenv("CUBA_CREATURE_LOCAL_LIGHT");
  const bool localLight =
      envLocal ? std::atoi(envLocal) != 0 : render.CreatureLocalLight;
  ItemFrameProfile.CameraPosition = cameraPos;
  ItemDrawDistance = maxDistBlocks;
  ItemFrameProfile.FogColor = engine.GetUnderwaterFogPass().GetFogColor();
  ItemLocalLight = localLight;
  ItemFogEnabled = creatureFogEnabled;
  ItemFogHorizontal = render.DistanceFogHorizontal;
  ItemFogStart = creatureFog.Start;
  ItemFogEnd = creatureFog.End;
  ItemFogDensity = std::max(
      .1f,
      creatureFog.Density *
          std::max(.05f, world.GetEnvironmentState().WeatherFogMultiplier));
  if (const auto *scope = UItemSurfaceDrawAuditScope::Current;
      scope && scope->LegacyLoose)
  {
    auto &audit = *scope->LegacyLoose;
    const auto &env = world.GetEnvironmentState();
    audit.WorldEpoch = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    audit.FrameEpoch = world.GetStreamingFrameEpoch();
    audit.DistanceFog = render.DistanceFog;
    audit.FogColor = render.DistanceFog ? ItemFrameProfile.FogColor
                                       : glm::vec3(.7f, .8f, 1.f);
    audit.DayNightFactor = env.DayNightFactor;
    audit.MoonNightFactor = env.MoonNightFactor;
    audit.WeatherSkyAttenuation = env.WeatherSkyAttenuation;
    audit.PrecipitationIntensity = env.PrecipitationIntensity;
    audit.MinAmbient = world.GetLightingSettings().MinAmbient;
  }
  if (auto *audit = UHeldLegacyCarrierDrawAuditScope::Current)
  {
    const auto &env = world.GetEnvironmentState();
    audit->WorldEpoch = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    audit->FrameEpoch = world.GetStreamingFrameEpoch();
    audit->DistanceFog = render.DistanceFog;
    audit->FogColor = ItemFrameProfile.FogColor;
    audit->DayNightFactor = env.DayNightFactor;
    audit->MoonNightFactor = env.MoonNightFactor;
    audit->WeatherSkyAttenuation = env.WeatherSkyAttenuation;
    audit->PrecipitationIntensity = env.PrecipitationIntensity;
    audit->MinAmbient = world.GetLightingSettings().MinAmbient;
  }
  if (auto *audit = USkinnedCreatureFieldAuditScope::Current)
  {
    audit->WorldEpoch = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    audit->FrameEpoch = world.GetStreamingFrameEpoch();
    audit->CreatureGeneration = world.GetCreatureGeneration();
    audit->LocalLight = localLight;
    auto &light = audit->Light;
    const auto &env = world.GetEnvironmentState();
    light.DistanceFog = render.DistanceFog;
    light.FogColor = ItemFrameProfile.FogColor;
    light.DayNightFactor = env.DayNightFactor;
    light.MoonNightFactor = env.MoonNightFactor;
    light.WeatherSkyAttenuation = env.WeatherSkyAttenuation;
    light.PrecipitationIntensity = env.PrecipitationIntensity;
    light.MinAmbient = world.GetLightingSettings().MinAmbient;
  }
  if (auto *audit = URigidCreatureFieldAuditScope::Current)
  {
    audit->WorldEpoch = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    audit->FrameEpoch = world.GetStreamingFrameEpoch();
    audit->CreatureGeneration = world.GetCreatureGeneration();
    audit->LocalLight = localLight;
    auto &light = audit->Light;
    const auto &env = world.GetEnvironmentState();
    light.DistanceFog = render.DistanceFog;
    light.FogColor = ItemFrameProfile.FogColor;
    light.DayNightFactor = env.DayNightFactor;
    light.MoonNightFactor = env.MoonNightFactor;
    light.WeatherSkyAttenuation = env.WeatherSkyAttenuation;
    light.PrecipitationIntensity = env.PrecipitationIntensity;
    light.MinAmbient = world.GetLightingSettings().MinAmbient;
  }
  if (auto *audit = UNaturalWornBodyFieldAuditScope::Current)
  {
    const auto &env = world.GetEnvironmentState();
    audit->WorldEpoch = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    audit->FrameEpoch = world.GetStreamingFrameEpoch();
    audit->Carrier.DistanceFog = render.DistanceFog;
    audit->Carrier.FogColor = ItemFrameProfile.FogColor;
    audit->Carrier.DayNightFactor = env.DayNightFactor;
    audit->Carrier.MoonNightFactor = env.MoonNightFactor;
    audit->Carrier.WeatherSkyAttenuation = env.WeatherSkyAttenuation;
    audit->Carrier.PrecipitationIntensity = env.PrecipitationIntensity;
    audit->Carrier.MinAmbient = world.GetLightingSettings().MinAmbient;
  }
  if (auto *audit = ULegacyPhysicalCargoDrawAuditScope::Current)
  {
    const auto &env = world.GetEnvironmentState();
    audit->WorldEpoch = world.GetMeshService().GetCache().GetCaptureStore().WorldEpoch();
    audit->FrameEpoch = world.GetStreamingFrameEpoch();
    audit->CreatureGeneration = world.GetCreatureGeneration();
    audit->DistanceFog = render.DistanceFog;
    audit->DayNightFactor = env.DayNightFactor;
    audit->MoonNightFactor = env.MoonNightFactor;
    audit->WeatherSkyAttenuation = env.WeatherSkyAttenuation;
    audit->PrecipitationIntensity = env.PrecipitationIntensity;
    audit->MinAmbient = world.GetLightingSettings().MinAmbient;
  }
  const bool debugLabels = envLabels || render.CreatureDebugLabels;
  const bool nameLabels = render.CreatureNameLabels;
  const bool labels = debugLabels || nameLabels;
  // Names only for creatures this close (keeps a crowd readable).
  constexpr float kNameLabelMaxDistance = 32.0f;
  PendingLabels.clear();
  static const bool lightBench =
      std::getenv("CUBA_CREATURE_LIGHT_BENCH") != nullptr;
  double lightSampleMs = 0.0;
  int lightSamples = 0;

  world.ForEachCreature(
      [&](UCreature &creature)
      {
        ++Stats.CreaturesConsidered;
        const bool controlled_first_person =
            creature.GetId() == controlledId &&
            (camera->GetPerspective() == CameraPerspective::FirstPerson ||
             camera->ShouldHideLocalBody()) &&
            !camera->IsIsometricProjection();

        auto draw_debug_bounds = [&]()
        {
          DrawCreatureDebugBounds(creature, world, viewProj, engine,
                                  render.CreatureDebugBounds);
        };

        if (controlled_first_person)
        {
          if (creature.CarryHandCount > 0 && creature.GetTypeId() == "human")
          {
            auto arms = drawContext;
            arms.ArmsOnly = true;
            arms.SkipWieldedItems = true;
            const auto first = Queue.Size();
            if (const auto *definition = world.GetCreatureDefinition(
                    world.ResolveAnimationTypeId(creature)))
              SubmitCreatureVisual(world, creature, *definition, dt, arms,
                                   viewProj);
            if (Queue.Size() > first)
            {
              Queue.StampLight(
                  first, SampleCreatureLight(world, creature, dt, localLight));
              if (auto *audit = ULegacyPhysicalCargoDrawAuditScope::Current;
                  audit && audit->Actor == creature.GetId())
              {
                audit->ActorRangeFirst = first;
                audit->ActorRangeEnd = Queue.Size();
                CaptureCarrierBodyKeys(audit->Occlusion, Queue.InspectRequests(), first, Queue.Size());
              }
              ++Stats.CreaturesDrawn;
              return;
            }
          }
          draw_debug_bounds();
          ++Stats.CreaturesCulled;
          return;
        }

        const glm::vec3 sizeBlocks = creature.GetBounds().profile.maxSizeBlocks;
        if (!CreatureBoundsIntersectsFrustum(frustum, creature.GetBodyOrigin(),
                                             sizeBlocks, cameraPos,
                                             maxDistBlocks, false))
        {
          ++Stats.CreaturesCulled;
          return;
        }
        const std::string animType = world.ResolveAnimationTypeId(creature);
        const CreatureDefinition *def = world.GetCreatureDefinition(animType);
        CreatureDefinition fallback;
        if (!def)
        {
          fallback.Id = animType;
          def = &fallback;
        }
        const glm::vec3 collisionCenter =
            BoundsCollisionCenter(creature.GetBodyOrigin(), sizeBlocks);
        glm::vec3 visualLow = collisionCenter - BoundsHalfExtents(sizeBlocks);
        glm::vec3 visualHigh = collisionCenter + BoundsHalfExtents(sizeBlocks);
        bool hasConservativeEnvelope = false;
        const size_t firstRequest = Queue.Size();
        bool alreadySubmitted = false;
        if (auto *visual = creature.GetVisual())
        {
          visual->SetAppearanceShared(
              world.GetResolvedAppearanceShared(creature));
          hasConservativeEnvelope = visual->GetConservativeWorldBounds(
              creature, *def, visualLow, visualHigh);
        }
        if (render.FrustumCulling && hasConservativeEnvelope &&
            !CreatureAabbIntersectsFrustum(frustum, visualLow, visualHigh))
        {
          ++Stats.CreaturesCulled;
          return;
        }
        if (render.FrustumCulling && !hasConservativeEnvelope)
        {
          // B/R/sprite: test actual posed body + equipment requests, never a
          // collision proxy or last frame's palette. Pose is advanced once.
          SubmitCreatureVisual(world, creature, *def, dt, drawContext,
                               viewProj);
          alreadySubmitted = true;
          if (!Queue.RangeIntersectsClip(firstRequest))
          {
            Queue.DiscardSince(firstRequest);
            ++Stats.CreaturesCulled;
            return;
          }
        }
        ++Stats.CreaturesDrawn;
        glm::vec2 light(1.0f, 0.0f);
        {
          const auto lightBegin = lightBench
                                      ? std::chrono::steady_clock::now()
                                      : std::chrono::steady_clock::time_point{};
          light = SampleCreatureLight(world, creature, dt, localLight);
          if (lightBench)
          {
            lightSampleMs += std::chrono::duration<double, std::milli>(
                                 std::chrono::steady_clock::now() - lightBegin)
                                 .count();
            ++lightSamples;
          }
        }
        if (!alreadySubmitted)
          SubmitCreatureVisual(world, creature, *def, dt, drawContext,
                               viewProj);
        Queue.StampLight(firstRequest, light);
        if (creatureFogEnabled)
        {
          // Same distance metric and curve as the terrain fog fragment
          // shader: horizontal distance when the settings request it, then
          // the weather-scaled density exponent.
          const glm::vec3 fogCenter =
              BoundsCollisionCenter(creature.GetBodyOrigin(),
                                    creature.GetBounds().profile.maxSizeBlocks);
          const glm::vec3 toCam = fogCenter - cameraPos;
          const float fogDist = render.DistanceFogHorizontal
                                    ? glm::length(glm::vec2(toCam.x, toCam.z))
                                    : glm::length(toCam);
          const float fogRange =
              std::max(creatureFog.End - creatureFog.Start, 0.001f);
          float fogFactor =
              std::clamp((fogDist - creatureFog.Start) / fogRange, 0.0f, 1.0f);
          const float envMul = world.GetEnvironmentState().WeatherFogMultiplier;
          fogFactor = std::pow(
              fogFactor,
              std::max(creatureFog.Density * std::max(envMul, 0.05f), 0.1f));
          Queue.StampFog(firstRequest, fogFactor);
        }
        if (auto *audit = USkinnedCreatureFieldAuditScope::Current;
            audit && audit->Actor == creature.GetId())
        {
          audit->HitFlash = creature.GetHitFlash01();
          audit->ActorRangeFirst = firstRequest;
          audit->ActorRangeEnd = Queue.Size();
          const auto &requests = Queue.InspectRequests();
          if (audit->PoseUpdates == 1 && audit->Admissions == 1 &&
              firstRequest <= audit->QueueIndex && audit->QueueIndex < requests.size() &&
              MatchesSkinnedRequest(*audit, requests[audit->QueueIndex]))
          {
            audit->StampedLight = requests[audit->QueueIndex].Light;
            audit->StampedFog = requests[audit->QueueIndex].Fog;
            ++audit->Stamps;
          }
        }
        if (auto *audit = URigidCreatureFieldAuditScope::Current;
            audit && audit->Actor == creature.GetId())
        {
          audit->HitFlash = creature.GetHitFlash01();
          audit->ActorRangeFirst = firstRequest;
          audit->ActorRangeEnd = Queue.Size();
        }
        if (auto *audit = UHeldLegacyCarrierDrawAuditScope::Current;
            audit && audit->Actor == creature.GetId() && audit->Submissions == 1 &&
            audit->HeldRangeFirst >= firstRequest && audit->HeldRangeEnd <= Queue.Size() &&
            audit->HeldRangeEnd - audit->HeldRangeFirst == audit->Primitives.size())
        {
          audit->ActorRangeFirst = firstRequest;
          audit->ActorRangeEnd = Queue.Size();
          if (audit->Occlusion)
            CaptureCarrierBodyKeys(*audit->Occlusion, Queue.InspectRequests(), firstRequest, audit->HeldRangeFirst);
          for (size_t i = 0; i < audit->Primitives.size(); ++i)
          {
            const auto &request = Queue.InspectRequests()[audit->HeldRangeFirst + i];
            if (audit->Primitives[i].Mesh != request.SkeletalMesh.get())
              continue;
            audit->StampedLights[i] = request.Light;
            audit->StampedFog[i] = request.Fog;
            ++audit->Stamps;
          }
        }
        if (auto *audit = UNaturalWornBodyFieldAuditScope::Current;
            audit && audit->Actor == creature.GetId())
        {
          audit->ActorRangeFirst = firstRequest;
          audit->ActorRangeEnd = Queue.Size();
          const auto &requests = Queue.InspectRequests();
          const bool torsoBeforeWorn = audit->Torso.Admissions == 1 && firstRequest <= audit->Torso.QueueIndex &&
                                       audit->Torso.QueueIndex < audit->WornRangeFirst &&
                                       audit->WornRangeFirst < audit->WornRangeEnd && audit->WornRangeEnd == Queue.Size();
          if (torsoBeforeWorn && audit->LegacyProfile)
          {
            auto &legacy = audit->LegacyWorn;
            if (legacy.Admissions == 1 && legacy.AttachmentCount == legacy.Attachments.size() &&
                audit->WornRangeEnd - audit->WornRangeFirst == legacy.Primitives.size())
            {
              for (size_t i = 0; i < legacy.Primitives.size(); ++i)
              {
                auto &primitive = legacy.Primitives[i];
                const size_t index = audit->WornRangeFirst + i;
                const auto &request = requests[index];
                if (primitive.QueueIndex != index || !MatchesLegacyWornRequest(primitive.Issue, request))
                  continue;
                primitive.StampedLight = request.Light;
                primitive.StampedFog = request.Fog;
                ++legacy.Stamps;
              }
              if (legacy.Stamps == legacy.Primitives.size())
                CaptureCarrierBodyKeys(audit->BodyPrefix, requests, firstRequest, audit->WornRangeFirst);
            }
          }
          if (torsoBeforeWorn && !audit->LegacyProfile && audit->Worn.Admissions == 1 &&
              audit->WornRangeEnd - audit->WornRangeFirst == 1 &&
              requests[audit->WornRangeFirst].ItemSurface.get() == audit->Worn.Request)
          {
            const auto &worn = requests[audit->WornRangeFirst];
            audit->Worn.StampedLight = worn.Light;
            audit->Worn.StampedFog = worn.Fog;
            CaptureCarrierBodyKeys(audit->BodyPrefix, requests, firstRequest, audit->WornRangeFirst);
          }
        }

        if (labels && !creature.IsPlayerCharacter() &&
            (debugLabels || glm::distance(creature.GetBodyOrigin(),
                                          cameraPos) <= kNameLabelMaxDistance))
        {
          // The debug label reports the collision box.
          const glm::vec3 size = creature.GetCollisionSize();
          PendingLabel label;
          label.World =
              creature.GetBodyOrigin() + glm::vec3(0.0f, size.y + 0.6f, 0.0f);
          bool labelVisible = true;
          if (debugLabels)
          {
            const CreatureLocomotionFacts &facts =
                creature.GetLocomotionFacts();
            char text[160];
            std::snprintf(text, sizeof(text),
                          "%s #%llu %s v=%.1f box %.2fx%.2fx%.2f",
                          creature.GetTypeId().c_str(),
                          static_cast<unsigned long long>(creature.GetId()),
                          ToString(facts.state), facts.horizontalSpeed, size.x,
                          size.y, size.z);
            label.Text = text;
          }
          else
          {
            // Name labels must not read through terrain: the label is drawn
            // with depth test off (screen-space text), so hide it when a
            // solid block stands between the camera and the label anchor
            // (user report: подписи видны сквозь стены).
            const glm::vec3 toLabel = label.World - cameraPos;
            const float labelDist = glm::length(toLabel);
            const bool occluded =
                labelDist > 0.01f &&
                RaycastSolidBlocks(world.GetBlockWorld(),
                                   world.GetBlockRegistry(), cameraPos,
                                   toLabel / labelDist, labelDist)
                    .has_value();
            if (occluded)
            {
              labelVisible = false;
            }
            else
            {
              const CreatureDefinition *labelDef = def;
              label.Text = (labelDef && !labelDef->displayName.empty())
                               ? labelDef->displayName
                               : creature.GetTypeId();
            }
          }
          if (labelVisible)
          {
            PendingLabels.push_back(std::move(label));
          }
        }

        DrawCreatureHealthBar(creature, viewProj, engine);

        draw_debug_bounds();
      });
  FlushDrawQueue(world, engine, viewProj);

  FinishCreatureFrame(world, viewProj, engine, labels, lightBench, lightSamples,
                      lightSampleMs, localLight);
}

void UCreatureDrawPass::FlushDrawQueue(UWorld &world, UGeometryEngine &engine,
                                       const glm::mat4 &viewProj)
{
  if (auto *audit = USkinnedCreatureFieldAuditScope::Current;
      audit && audit->Stamps == 1)
  {
    const auto &requests = Queue.InspectRequests();
    audit->QueuedMatches = std::count_if(requests.begin(), requests.end(),
        [audit](const auto &request) { return MatchesSkinnedRequest(*audit, request); });
    audit->QueueKeyQualified = audit->QueuedMatches == 1;
  }
  struct LitSink final : ICreatureDrawSink
  {
    LitSink(UCreatureDrawPass &pass, UGeometryEngine &engine, UWorld &world)
        : Pass(pass), Engine(engine), World(world)
    {
    }
    void DrawTexturedPart(const glm::mat4 &mvp, GLuint texture,
                          CreaturePartMesh mesh) override
    {
      Pass.DrawTexturedPart(mvp, texture, mesh);
    }
    void DrawBoneSkeletonMesh(const glm::mat4 &mvp, GLuint texture,
                              const BoneSkeletonCubeMeshCpu &mesh) override
    {
      Pass.DrawBoneSkeletonMesh(mvp, texture, mesh);
    }
    void DrawSkinnedMesh(const glm::mat4 &mvp, GLuint texture,
                         const GltfPrimitiveCpu &mesh,
                         const std::shared_ptr<const std::vector<glm::mat4>>
                             &boneMatrices) override
    {
      Pass.DrawSkinnedMesh(mvp, texture, mesh, boneMatrices);
    }
    void DrawBoxWireframe(const glm::mat4 &mvp, const glm::vec4 &color) override
    {
      Engine.DrawBoxWireframe(mvp, color);
    }
    void DrawBillboard(const glm::mat4 &mvp, GLuint texture,
                       const glm::vec4 &tint) override
    {
      Pass.DrawBillboard(mvp, texture, tint);
    }
    void DrawItemSurface(const ItemDrawRequest &request) override
    {
      Pass.DrawItemSurface(request, World);
    }
    void SetCreatureLight(const glm::vec2 &skyBlock) override
    {
      Pass.SetActiveLight(skyBlock);
    }
    void SetCreatureFog(float fogFactor) override
    {
      Pass.SetActiveFog(fogFactor);
    }
    UCreatureDrawPass &Pass;
    UGeometryEngine &Engine;
    UWorld &World;
  } sink(*this, engine, world);
  TimingProbe.BeginGpuDraw();
  UWorldItemSystem::Instance().Draw(
      world, engine.GetCreatureDrawQueue(), viewProj,
      engine.GetRenderSettings().FrustumCulling,
      ItemFrameProfile.CameraPosition, ItemDrawDistance, ItemLocalLight);
  if (auto *audit = UHeldLegacyCarrierDrawAuditScope::Current; audit && audit->Occlusion)
    CheckCarrierBodyKeys(*audit->Occlusion, Queue.InspectRequests());
  if (auto *audit = ULegacyPhysicalCargoDrawAuditScope::Current)
    CheckCarrierBodyKeys(audit->Occlusion, Queue.InspectRequests());
  if (auto *audit = URigidCreatureFieldAuditScope::Current)
    VerifyRigidCreatureQueue(*audit, Queue);
  if (auto *audit = UNaturalWornBodyFieldAuditScope::Current)
  {
    CheckCarrierBodyKeys(audit->BodyPrefix, Queue.InspectRequests());
    if (audit->LegacyProfile)
      CheckLegacyWornQueueKeys(audit->LegacyWorn, Queue.InspectRequests());
  }
  if (ItemRenderer)
  {
    UItemSurfaceBatchScope batch(*ItemRenderer);
    Queue.Flush(sink);
  }
  else
    Queue.Flush(sink);
  TimingProbe.EndGpuDraw();
}

void UCreatureDrawPass::ApplyCreatureLightUniforms(const UWorld &world,
                                                   bool enabled)
{
  const UWorld::EnvironmentState &env = world.GetEnvironmentState();
  const UWorld::LightingSettings &lighting = world.GetLightingSettings();
  const float skyScale = SkyLightScaleFromWeather(env.WeatherSkyAttenuation,
                                                  env.PrecipitationIntensity);
  for (const std::shared_ptr<UShaderProgram> &shader :
       {creatureShader, creatureSkinnedShader})
  {
    if (!shader || !shader->IsValid())
    {
      continue;
    }
    shader->Use();
    shader->SetFloat("uCreatureLitEnabled", enabled ? 1.0f : 0.0f);
    shader->SetFloat("uEnvMinAmbient", lighting.MinAmbient);
    shader->SetFloat("uEnvDayFactor", env.DayNightFactor);
    shader->SetFloat("uEnvNightFactor", env.MoonNightFactor);
    shader->SetFloat("uEnvSkyLightScale", skyScale);
    shader->Unuse();
  }
}

void UCreatureDrawPass::ApplyCreatureFogUniforms(const RenderSettings &render,
                                                 const glm::vec3 &fogColor)
{
  const float enabled = render.DistanceFog ? 1.0f : 0.0f;
  for (const std::shared_ptr<UShaderProgram> &shader :
       {creatureShader, creatureSkinnedShader})
  {
    if (!shader || !shader->IsValid())
    {
      continue;
    }
    shader->Use();
    shader->SetVec3("uFogColor", fogColor);
    shader->SetFloat("uFogEnabled", enabled);
    shader->Unuse();
  }
}

glm::vec2 UCreatureDrawPass::SampleCreatureLight(UWorld &world,
                                                 const UCreature &creature,
                                                 float dt, bool localLight)
{
  if (!localLight)
  {
    return glm::vec2(1.0f, 0.0f);
  }
  const auto generation = world.GetCreatureGeneration();
  UCreatureLightCache::State &state = LightStates.Acquire(
      creature.GetId(), generation, FrameCounter);
  auto *heldAudit = UHeldLegacyCarrierDrawAuditScope::Current;
  if (heldAudit && heldAudit->Actor != creature.GetId())
    heldAudit = nullptr;
  if (heldAudit)
  {
    heldAudit->CreatureGeneration = generation;
    heldAudit->CacheFrame = state.LastSeenFrame;
    heldAudit->Before = state.Current;
    heldAudit->SeededBefore = state.Seeded;
    heldAudit->Dt = dt;
  }
  auto *natural = UNaturalWornBodyFieldAuditScope::Current;
  if (natural && natural->Actor != creature.GetId())
    natural = nullptr;
  if (natural)
  {
    natural->CreatureGeneration = generation;
    natural->Carrier.Before = state.Current;
    natural->Carrier.SeededBefore = state.Seeded;
    natural->Carrier.Dt = dt;
  }
  auto *skinned = USkinnedCreatureFieldAuditScope::Current;
  if (skinned && skinned->Actor != creature.GetId())
    skinned = nullptr;
  if (skinned)
  {
    skinned->Light.Before = state.Current;
    skinned->Light.SeededBefore = state.Seeded;
    skinned->Light.Dt = dt;
  }
  auto *rigid = URigidCreatureFieldAuditScope::Current;
  if (rigid && rigid->Actor != creature.GetId())
    rigid = nullptr;
  if (rigid)
  {
    rigid->CacheFrame = state.LastSeenFrame;
    rigid->Light.Before = state.Current;
    rigid->Light.SeededBefore = state.Seeded;
    rigid->Light.Dt = dt;
  }
  const glm::vec3 size = creature.GetBounds().currentSizeBlocks;
  const glm::vec3 center =
      creature.GetBodyOrigin() + glm::vec3(0.0f, size.y * 0.5f, 0.0f);
  const UBlockWorld &blocks = world.GetBlockWorld();
  const UBlockRegistry &registry = world.GetBlockRegistry();
  const glm::ivec3 cell = CreatureLightSampleCell(
      center, [&](const glm::ivec3 &c)
      {
        const bool solid = registry.BlocksMovement(blocks.GetBlock(c));
        if (heldAudit)
          heldAudit->RoundedCellSolid = solid;
        if (natural)
          natural->Carrier.RoundedCellSolid = solid;
        if (skinned)
          skinned->Light.RoundedCellSolid = solid;
        if (rigid)
          rigid->Light.RoundedCellSolid = solid;
        return solid;
      });
  // Renew every drawn frame, including while a physical field is pending.
  // Certification is memoized against exact world inputs by UBlockWorld.
  const auto sample = world.RequestSceneLightSample(
      cell, SceneLightConsumer::Creature, creature.GetId());
  state.Cell = cell;
  if (sample.IsReady())
  {
    const uint8_t packed = *sample.packed;
    UCreatureLightCache::SetTarget(
        state,
        glm::vec2(static_cast<float>(UnpackSky(packed)) / kMaxLightLevel,
                  static_cast<float>(UnpackBlock(packed)) / kMaxLightLevel));
  }
  // Pending samples retain the previous presentation target without seeding
  // physical readiness. Before the first sample the fallback is ambient-only.
  const glm::vec2 light = UCreatureLightCache::Ease(state, dt);
  if (heldAudit)
  {
    ++heldAudit->SampleRequests;
    heldAudit->BodyOrigin = creature.GetBodyOrigin();
    heldAudit->BodySize = size;
    heldAudit->BodyCenter = center;
    heldAudit->Cell = cell;
    heldAudit->Sample = sample;
    heldAudit->Physical = world.GetLightingPipeline().GetMode() != LightingMode::Flat;
    heldAudit->Target = state.Target;
    heldAudit->Eased = light;
  }
  if (natural)
  {
    auto &carrier = natural->Carrier;
    ++carrier.Requests;
    carrier.BodyOrigin = creature.GetBodyOrigin();
    carrier.BodySize = size;
    carrier.BodyCenter = center;
    carrier.Cell = cell;
    carrier.Sample = sample;
    carrier.Physical = world.GetLightingPipeline().GetMode() != LightingMode::Flat;
    carrier.Target = state.Target;
    carrier.Eased = light;
  }
  if (skinned)
  {
    auto &witness = skinned->Light;
    ++witness.Requests;
    witness.BodyOrigin = creature.GetBodyOrigin();
    witness.BodySize = size;
    witness.BodyCenter = center;
    witness.Cell = cell;
    witness.Sample = sample;
    witness.Physical = world.GetLightingPipeline().GetMode() != LightingMode::Flat;
    witness.Target = state.Target;
    witness.Eased = light;
  }
  if (rigid)
  {
    auto &witness = rigid->Light;
    ++witness.Requests;
    witness.BodyOrigin = creature.GetBodyOrigin();
    witness.BodySize = size;
    witness.BodyCenter = center;
    witness.Cell = cell;
    witness.Sample = sample;
    witness.Physical = world.GetLightingPipeline().GetMode() != LightingMode::Flat;
    witness.Target = state.Target;
    witness.Eased = light;
  }

  // Drop state of creatures not drawn for a while (cheap, amortized).
  if ((FrameCounter & 255u) == 0)
  {
    LightStates.Prune(FrameCounter, 600);
  }
  return light;
}

void UCreatureDrawPass::DrawCreatureLabels(UWorld &world,
                                           const glm::mat4 &viewProj,
                                           UGeometryEngine &engine)
{
  (void)world;
  UTextRenderer *text = engine.GetTextRenderer();
  if (!text || PendingLabels.empty())
  {
    return;
  }
  GLint viewport[4] = {0, 0, 1, 1};
  glGetIntegerv(GL_VIEWPORT, viewport);
  const GLboolean depthWas = glIsEnabled(GL_DEPTH_TEST);
  glDisable(GL_DEPTH_TEST);
  for (const PendingLabel &label : PendingLabels)
  {
    const glm::vec4 clip = viewProj * glm::vec4(label.World, 1.0f);
    if (clip.w <= 0.05f)
    {
      continue;
    }
    const glm::vec3 ndc = glm::vec3(clip) / clip.w;
    if (std::abs(ndc.x) > 1.0f || std::abs(ndc.y) > 1.0f)
    {
      continue;
    }
    const float x = (ndc.x * 0.5f + 0.5f) * static_cast<float>(viewport[2]);
    const float y = (ndc.y * 0.5f + 0.5f) * static_cast<float>(viewport[3]);
    const float scale = 0.5f;
    const glm::vec2 extent = text->GetTextSize(label.Text, scale);
    text->RenderText(label.Text, x - extent.x * 0.5f, y, scale,
                     glm::vec3(1.0f, 0.95f, 0.45f));
  }
  if (depthWas)
  {
    glEnable(GL_DEPTH_TEST);
  }
}

void UCreatureDrawPass::SubmitCreatureVisual(UWorld &world, UCreature &creature,
                                             const CreatureDefinition &def,
                                             float dt,
                                             const CreatureDrawContext &ctx,
                                             const glm::mat4 &viewProj)
{
  IUCreatureVisual *visual = creature.GetVisual();
  if (!visual)
  {
    return;
  }
  visual->SetAppearanceShared(world.GetResolvedAppearanceShared(creature));
  const CreatureLocomotionFacts &facts = creature.GetLocomotionFacts();
  CreaturePoseParams pose;
  // Procedural pose parameters are only consumed by the rigid backend;
  // skeleton/gltf backends derive pose from locomotion facts themselves.
  const LocomotionArchetype poseArchetype =
      ResolveCreaturePoseArchetype(def.visual.rig.templateId, facts.archetype);
  if (ParseCreatureVisualBackend(def.visual.backend) ==
      CreatureVisualBackend::RigidVoxels)
  {
    auto *audit = URigidCreatureFieldAuditScope::Current;
    if (audit && audit->Actor == creature.GetId())
      audit->Pose.PoseArchetype = poseArchetype;
    if (IUCreaturePosePresenter *presenter =
            world.GetPosePresenterRegistry().Get(poseArchetype))
    {
      pose = presenter->Compute(facts, def, dt);
      if (audit && audit->Actor == creature.GetId())
        audit->Pose.PresenterRan = true;
    }
  }
  if (creature.CarryHandCount > 0 &&
      ResolveCarryContacts(world, creature, pose.CarryContacts[0],
                           pose.CarryContacts[1]))
    pose.CarryHands = creature.CarryHandCount;
  const bool timePose = TimingProbe.Enabled();
  const auto poseBegin = timePose ? std::chrono::steady_clock::now()
                                  : std::chrono::steady_clock::time_point{};
  visual->UpdatePose(creature, facts, pose, def, dt);
  if (timePose)
    TimingProbe.RecordPose(facts.state,
                           std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - poseBegin)
                               .count());
  ActiveHitFlash01 = creature.GetHitFlash01();
  visual->SubmitDraw(ctx, viewProj);
  ActiveHitFlash01 = 0.f;
}

void UCreatureDrawPass::DrawCreatureHealthBar(const UCreature &creature,
                                              const glm::mat4 &viewProj,
                                              UGeometryEngine &engine)
{
  // World-space mob health bar (fade ~2s after damage).
  if (creature.IsPlayerCharacter() || creature.GetHealthBarVisibleSec() <= 0.f)
  {
    return;
  }
  const CreatureVitals &vitals = creature.GetVitals();
  const float ratio =
      vitals.maxHealth > 0.f
          ? std::clamp(vitals.health / vitals.maxHealth, 0.f, 1.f)
          : 0.f;
  const glm::vec3 bodyOrigin = creature.GetBodyOrigin();
  const glm::vec3 sizeBlocks = creature.GetBounds().currentSizeBlocks;
  const float topY =
      BoundsFeetY(bodyOrigin) + std::max(0.6f, sizeBlocks.y) + 0.25f;
  const glm::vec3 barCenter(bodyOrigin.x, topY, bodyOrigin.z);
  const float barW = std::max(0.6f, sizeBlocks.x * 0.9f);
  glm::mat4 bg = glm::translate(glm::mat4(1.0f), barCenter);
  bg = glm::scale(bg, glm::vec3(barW, 0.08f, 0.08f));
  engine.DrawBoxWireframe(viewProj * bg, glm::vec4(0.15f, 0.15f, 0.15f, 0.9f));
  if (ratio > 0.01f)
  {
    const float fillW = barW * ratio;
    const glm::vec3 fillCenter =
        barCenter + glm::vec3(-(barW - fillW) * 0.5f, 0.f, 0.f);
    glm::mat4 fill = glm::translate(glm::mat4(1.0f), fillCenter);
    fill = glm::scale(fill, glm::vec3(fillW, 0.06f, 0.06f));
    glm::vec4 color{0.2f, 0.85f, 0.25f, 1.f};
    if (ratio < 0.35f)
    {
      color = glm::vec4(0.9f, 0.2f, 0.15f, 1.f);
    }
    else if (ratio < 0.65f)
    {
      color = glm::vec4(0.9f, 0.85f, 0.15f, 1.f);
    }
    engine.DrawBoxWireframe(viewProj * fill, color);
  }
}

void UCreatureDrawPass::DrawCreatureDebugBounds(const UCreature &creature,
                                                const UWorld &world,
                                                const glm::mat4 &viewProj,
                                                UGeometryEngine &engine,
                                                bool enabled)
{
  if (!enabled)
  {
    return;
  }
  const glm::vec3 bodyOrigin = creature.GetBodyOrigin();
  // Debug box = the box collision actually uses (the stance size differed
  // from it for a crouching body).
  const glm::vec3 sizeBlocks = creature.GetCollisionSize();
  const glm::vec3 center = BoundsCollisionCenter(bodyOrigin, sizeBlocks);
  glm::mat4 model = glm::translate(glm::mat4(1.0f), center);
  model = glm::scale(model, sizeBlocks);
  engine.DrawBoxWireframe(viewProj * model, glm::vec4(0.2f, 0.85f, 1.0f, 1.0f));

  // Ground-contact marker under the feet (green when grounded).
  const int gx = static_cast<int>(std::floor(bodyOrigin.x));
  const int gz = static_cast<int>(std::floor(bodyOrigin.z));
  const float feetY = BoundsFeetY(bodyOrigin);
  float groundY = feetY;
  float delta = 0.0f;
  if (const std::optional<float> queryY =
          world.QueryGroundFeetYUnder(gx, gz, feetY))
  {
    groundY = *queryY;
    delta = feetY - groundY;
  }
  const glm::vec3 groundCenter(static_cast<float>(gx) + 0.5f, groundY,
                               static_cast<float>(gz) + 0.5f);
  glm::mat4 groundModel = glm::translate(glm::mat4(1.0f), groundCenter);
  groundModel = glm::scale(groundModel, glm::vec3(1.02f, 0.02f, 1.02f));
  const float groundColor = std::abs(delta) < 0.05f ? 0.2f : 1.0f;
  engine.DrawBoxWireframe(
      viewProj * groundModel,
      glm::vec4(groundColor, 1.0f - groundColor * 0.5f, 0.15f, 1.0f));
}

} // namespace cutum
