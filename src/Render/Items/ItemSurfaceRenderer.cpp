#include "Core/Memory/VisualCacheKeys.h"
#include "Render/Items/ItemSurfaceRenderer.h"
#include "Render/Items/ItemSurfaceUpload.h"
#include "Diagnostics/MemoryAccounting/VisualAssetCensus.h"

#include "Render/Items/ItemGltfTextureCache.h"
#include "Items/ItemSurfaceFieldObservation.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Render/Engine/ShaderManager.h"
#include "Gpu/GlIncludes.h"
#include <glm/gtc/type_ptr.hpp>
#include <limits>
#include <stdexcept>
#include <utility>

namespace cutum
{
namespace
{
void RecordFieldIssue(ItemSurfaceFieldFrame &frame, size_t index,
                       const ItemRenderPrimitive &primitive)
{
  GLint program = 0, texture = 0, activeUnit = 0;
  glGetIntegerv(GL_CURRENT_PROGRAM, &program);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &activeUnit);
  auto &draw = frame.Draws.emplace_back();
  draw.Primitive = index;
  draw.Node = primitive.Node;
  draw.Material = primitive.Material;
  draw.Indices = primitive.Indices.size();
  draw.Program = static_cast<unsigned>(program);
  draw.Texture = static_cast<unsigned>(texture);
  draw.ActiveTextureUnit = activeUnit - GL_TEXTURE0;
  draw.UniformsPresent = program != 0;
  const auto location = [&](const char *name)
  {
    const auto uniform = program != 0 ? glGetUniformLocation(draw.Program, name) : -1;
    if (uniform < 0)
      draw.UniformsPresent = false;
    return uniform;
  };
  const auto read = [&](const char *name, float *value)
  {
    if (const auto uniform = location(name); uniform >= 0)
      glGetUniformfv(draw.Program, uniform, value);
  };
  if (const auto uniform = location("uAlbedo"); uniform >= 0)
    glGetUniformiv(draw.Program, uniform, &draw.AlbedoUnit);
  if (const auto uniform = location("uInspectionMode"); uniform >= 0)
    glGetUniformiv(draw.Program, uniform, &draw.InspectionMode);
  read("uModel", glm::value_ptr(draw.Model));
  read("uMvp", glm::value_ptr(draw.Mvp));
  read("uColor", glm::value_ptr(draw.Color));
  read("uCamera", glm::value_ptr(draw.Camera));
  read("uLightDirection", glm::value_ptr(draw.LightDirection));
  read("uFogColor", glm::value_ptr(draw.FogColor));
  read("uEmissive", glm::value_ptr(draw.Emissive));
  read("uAmbient", &draw.Ambient);
  read("uLightIntensity", &draw.UniformGain);
  read("uFog", &draw.Fog);
  read("uMetallic", &draw.Metallic);
  read("uRoughness", &draw.Roughness);
#ifdef GL_FRAMEBUFFER_SRGB
  frame.FramebufferSrgb = glIsEnabled(GL_FRAMEBUFFER_SRGB) == GL_TRUE;
#endif
}
} // namespace

ItemSurfaceRenderer::Buffer::Buffer(Buffer &&other) noexcept
    : Vao(std::exchange(other.Vao, 0)), Vbo(std::exchange(other.Vbo, 0)),
      Ebo(std::exchange(other.Ebo, 0))
{
}

ItemSurfaceRenderer::Buffer::~Buffer()
{
  if (Vao)
    glDeleteVertexArrays(1, &Vao);
  if (Vbo)
    glDeleteBuffers(1, &Vbo);
  if (Ebo)
    glDeleteBuffers(1, &Ebo);
}

ItemSurfaceRenderer::~ItemSurfaceRenderer() { Clear(); }

bool ItemSurfaceRenderer::Initialize(UShaderManager &manager)
{
  Shader = manager.CreateShader("item_surface", "shaders/item_surface.vert",
                                "shaders/item_surface.frag");
  return Shader && Shader->IsValid();
}

void ItemSurfaceRenderer::Clear()
{
  Geometry.clear();
  BatchProfile.reset();
  BatchMaterial.reset();
}

void ItemSurfaceRenderer::InspectVisualAssets(VisualAssetCensus &census, VisualAssetOwner owner) const
{
  for (const auto &entry : Geometry)
    census.Add(entry.second.Asset, owner);
}

void ItemSurfaceRenderer::InspectGpuBuffers(TerrainGpuBufferCensus &out) const
{
  InspectGpuBuffers(out, TerrainGpuBufferRole::PreviewSurfaceVertices, TerrainGpuBufferRole::PreviewSurfaceIndices);
}

void ItemSurfaceRenderer::InspectGpuBuffers(TerrainGpuBufferCensus &out, TerrainGpuBufferRole vertices,
                                          TerrainGpuBufferRole indices) const
{
  for (const auto &entry : Geometry)
  {
    out.Add(vertices, entry.second.GeometryBuffer.Vbo);
    out.Add(indices, entry.second.GeometryBuffer.Ebo);
  }
}

ItemSurfaceRendererStorage ItemSurfaceRenderer::InspectOwnedStorage() const noexcept
{
  ItemSurfaceRendererStorage out;
  out.present = true;
  out.shaderPresent = Shader && Shader->IsValid();
  StlSourceStorage table, offsets, total, vertices, indices;
  table.Hash(Geometry);
  for (const auto &[key, upload] : Geometry)
  {
    table.bytes.supported &= key && key == upload.Asset.get() && upload.GeometryBuffer.Vao &&
        upload.GeometryBuffer.Vbo && upload.GeometryBuffer.Ebo &&
        upload.IndexByteOffsets.size() == upload.Asset->Primitives.size();
    offsets.Buffer(upload.IndexByteOffsets.capacity(), sizeof(size_t));
    vertices.Add(upload.VertexBytes);
    indices.Add(upload.IndexBytes);
  }
  out.tableBytes = table.bytes.requested;
  out.offsetBytes = offsets.bytes.requested;
  total.Add(sizeof(*this));
  total.Add(out.tableBytes);
  total.Add(out.offsetBytes);
  out.cpuBytes = total.bytes.requested;
  out.assets = Geometry.size();
  out.vertexBytes = vertices.bytes.requested;
  out.indexBytes = indices.bytes.requested;
  out.supported = table.bytes.supported && offsets.bytes.supported && total.bytes.supported &&
                  vertices.bytes.supported && indices.bytes.supported && (Geometry.empty() || out.shaderPresent);
  return out;
}

UItemSurfaceBatchScope::UItemSurfaceBatchScope(ItemSurfaceRenderer &renderer)
    : Renderer(renderer)
{
  if (Renderer.BatchActive)
    throw std::logic_error("Nested item draw batches are not supported");
  Renderer.BatchActive = true;
  Renderer.BatchProfile.reset();
  Renderer.BatchMaterial.reset();
}
UItemSurfaceBatchScope::~UItemSurfaceBatchScope()
{
  Renderer.BatchActive = false;
  Renderer.BatchProfile.reset();
  Renderer.BatchMaterial.reset();
}

size_t
ItemSurfaceRenderer::Draw(const std::shared_ptr<const ItemRenderAsset> &asset,
                          const std::filesystem::path &path,
                          const glm::mat4 &viewProjection,
                          const glm::mat4 &model, const ItemVisualState &state,
                          const ItemPresentationProfile &profile, bool *geometryReady,
                          ItemSurfaceFieldFrame *fieldFrame)
{
  if (geometryReady)
    *geometryReady = false;
  if (!asset || !Shader || !Shader->IsValid())
    return 0;
  // Asset invalidation may happen away from the GL thread. Retire only
  // this renderer's uploads, in its owning context, before staging new ones.
  const auto generation = ItemSurfaceAssetGeneration();
  if (GeometryGeneration != generation)
  {
    Clear();
    GeometryGeneration = generation;
  }
  std::optional<Uploaded> transient;
  auto found = Geometry.find(asset.get());
  if (found == Geometry.end())
  {
    auto &uploaded = transient.emplace();
    uploaded.Asset = asset;
    auto &buffer = uploaded.GeometryBuffer;
    constexpr auto maxBytes = static_cast<size_t>(std::numeric_limits<GLsizeiptr>::max());
    glGenVertexArrays(1, &buffer.Vao);
    glGenBuffers(1, &buffer.Vbo);
    glGenBuffers(1, &buffer.Ebo);
    if (!buffer.Vao || !buffer.Vbo || !buffer.Ebo)
      return 0;
    {
      struct RestoreBindings
      {
        GLint Vao{}, Array{};
        RestoreBindings()
        {
          glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &Vao);
          glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &Array);
        }
        ~RestoreBindings()
        {
          glBindVertexArray(GLuint(Vao));
          glBindBuffer(GL_ARRAY_BUFFER, GLuint(Array));
        }
      } restore;
      glBindVertexArray(buffer.Vao);
      glBindBuffer(GL_ARRAY_BUFFER, buffer.Vbo);
      glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffer.Ebo);
      const auto upload = [](GLenum target, size_t &bytes)
      {
        return [target, &bytes](const auto &data, size_t offset, size_t total)
        {
          const size_t count = data.size() * sizeof(data.front());
          if (!offset)
          {
            glBufferData(target, GLsizeiptr(total), count == total ? data.data() : nullptr, GL_STATIC_DRAW);
            GLint64 actual = -1;
            glGetBufferParameteri64v(target, GL_BUFFER_SIZE, &actual);
            if (actual != GLint64(total))
              return false;
            bytes = total;
          }
          if (count != total)
            glBufferSubData(target, GLintptr(offset), GLsizeiptr(count), data.data());
          return true;
        };
      };
      if (!StageItemSurface(*asset, maxBytes, uploaded.IndexByteOffsets,
              upload(GL_ARRAY_BUFFER, uploaded.VertexBytes),
              upload(GL_ELEMENT_ARRAY_BUFFER, uploaded.IndexBytes)))
        return 0;
      constexpr unsigned offsets[] = {0, 3, 5};
      constexpr int widths[] = {3, 2, 3};
      for (unsigned i = 0; i < 3; ++i)
      {
        glVertexAttribPointer(i, widths[i], GL_FLOAT, GL_FALSE, 8 * sizeof(float),
                              reinterpret_cast<void *>(size_t(offsets[i]) * sizeof(float)));
        glEnableVertexAttribArray(i);
      }
    }
    // Keep an oversized upload only through this draw. Commit smaller
    // replacements before retiring any previous successful upload.
    if (visual_cache::FitsUpload(uploaded.VertexBytes, uploaded.IndexBytes))
    {
      found = Geometry.emplace(asset.get(), std::move(uploaded)).first;
      size_t bytes = 0;
      for (const auto &entry : Geometry)
        bytes += entry.second.VertexBytes + entry.second.IndexBytes;
      while (Geometry.size() > visual_cache::MaxUploads || bytes > visual_cache::MaxUploadBytes)
      {
        auto oldest = Geometry.end();
        for (auto it = Geometry.begin(); it != Geometry.end(); ++it)
          if (it != found && (oldest == Geometry.end() || it->second.LastUse < oldest->second.LastUse))
            oldest = it;
        bytes -= oldest->second.VertexBytes + oldest->second.IndexBytes;
        Geometry.erase(oldest);
      }
    }
  }
  auto &geometry = found == Geometry.end() ? *transient : found->second;
  geometry.LastUse = ++DrawSerial;
  if (geometryReady)
    *geometryReady = true;
  Shader->Use();
  const auto *previous = BatchActive && BatchProfile ? &*BatchProfile : nullptr;
  if (!previous)
    Shader->SetInt("uAlbedo", 0);
  if (!previous || previous->InspectionMode != profile.InspectionMode)
    Shader->SetInt("uInspectionMode", profile.InspectionMode);
#if !defined(__ANDROID__)
  GLint polygonMode[2] = {GL_FILL, GL_FILL};
  if (profile.InspectionMode == 6)
  {
    glGetIntegerv(GL_POLYGON_MODE, polygonMode);
    glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
  }
#endif
  if (!previous || previous->CameraPosition != profile.CameraPosition)
    Shader->SetVec3("uCamera", profile.CameraPosition);
  if (!previous || previous->LightDirection != profile.LightDirection)
    Shader->SetVec3("uLightDirection", profile.LightDirection);
  if (!previous || previous->Ambient != profile.Ambient)
    Shader->SetFloat("uAmbient", profile.Ambient);
  if (!previous || previous->LightIntensity != profile.LightIntensity)
    Shader->SetFloat("uLightIntensity", profile.LightIntensity);
  if (!previous || previous->Fog != profile.Fog)
    Shader->SetFloat("uFog", profile.Fog);
  if (!previous || previous->FogColor != profile.FogColor)
    Shader->SetVec3("uFogColor", profile.FogColor);
  if (BatchActive)
    BatchProfile = profile;
  const auto transforms = state.NodeTransforms.empty()
                              ? std::vector<glm::mat4>{}
                              : ResolveItemNodeTransforms(*asset, state);
  const ItemStaticWearSection *selection = nullptr;
  if (state.NodeTransforms.empty() && state.HiddenNodes.empty() &&
      state.VisibleRoots.size() == 1)
  {
    const auto foundSection =
        asset->StaticWearSections.find(*state.VisibleRoots.begin());
    if (foundSection != asset->StaticWearSections.end())
      selection = &foundSection->second;
  }
  std::optional<MaterialUniforms> localMaterial;
  size_t drawn = 0;
  size_t lastNode = size_t(-1);
  unsigned lastTexture = 0;
  const auto count =
      selection ? selection->Primitives.size() : asset->Primitives.size();
  glBindVertexArray(geometry.GeometryBuffer.Vao);
  for (size_t entry = 0; entry < count; ++entry)
  {
    const size_t i = selection ? selection->Primitives[entry] : entry;
    const auto &primitive = asset->Primitives[i];
    if (primitive.Indices.empty())
      continue;
    if (!selection && !ItemNodeVisible(*asset, state, primitive.Node))
      continue;
    const glm::mat4 matrix =
        model * (transforms.empty() ? asset->Nodes[primitive.Node].Transform
                                    : transforms[primitive.Node]);
    const auto &material = asset->Materials[primitive.Material];
    const auto texture =
        ItemGltfTextureCache::Instance().GetLinearAlbedo(material.Albedo);
    if (!texture)
      continue;
    if (lastNode != primitive.Node)
    {
      Shader->SetMat4("uModel", matrix);
      Shader->SetMat4("uMvp", viewProjection * matrix);
      lastNode = primitive.Node;
    }
    const auto &cachedMaterial = BatchActive ? BatchMaterial : localMaterial;
    const auto *last = cachedMaterial ? &*cachedMaterial : nullptr;
    if (!last || last->Color != material.Color)
      Shader->SetVec4("uColor", material.Color);
    if (!last || last->Metallic != material.Metallic)
      Shader->SetFloat("uMetallic", material.Metallic);
    if (!last || last->Roughness != material.Roughness)
      Shader->SetFloat("uRoughness", material.Roughness);
    if (!last || last->Emissive != material.Emissive)
      Shader->SetVec3("uEmissive", material.Emissive);
    auto &savedMaterial = BatchActive ? BatchMaterial : localMaterial;
    savedMaterial = MaterialUniforms{material.Color, material.Emissive,
                                     material.Metallic, material.Roughness};
    if (lastTexture != texture)
    {
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, texture);
      lastTexture = texture;
    }
    ++drawn;
    const auto *optical = fieldFrame ? fieldFrame->Optical : nullptr;
    const auto recordOptical = [&](ItemSurfaceOpticalStage stage)
    {
      if (!optical || !optical->Record)
        return;
      const ItemSurfaceOpticalIssue issue{
          asset.get(), &primitive, i, drawn - 1, count,
          geometry.IndexByteOffsets[i], geometry.VertexBytes,
          geometry.IndexBytes, Shader->GetProgramID(),
          geometry.GeometryBuffer.Vao, geometry.GeometryBuffer.Vbo,
          geometry.GeometryBuffer.Ebo};
      optical->Record(optical->Context, stage, *fieldFrame, issue);
    };
    recordOptical(ItemSurfaceOpticalStage::Before);
    glDrawElements(GL_TRIANGLES, GLsizei(primitive.Indices.size()),
                   GL_UNSIGNED_INT,
                   reinterpret_cast<void *>(geometry.IndexByteOffsets[i]));
    if (fieldFrame)
      RecordFieldIssue(*fieldFrame, i, primitive);
    recordOptical(ItemSurfaceOpticalStage::After);
  }
  if (const auto *audit = UItemSurfaceDrawAuditScope::Current;
      audit && audit->ItemSurfaces)
    audit->ItemSurfaces->push_back({path, asset, drawn, model});
  glBindVertexArray(0);
#if !defined(__ANDROID__)
  if (profile.InspectionMode == 6)
    glPolygonMode(GL_FRONT_AND_BACK, polygonMode[0]);
#endif
  Shader->Unuse();
  return drawn;
}
} // namespace cutum
