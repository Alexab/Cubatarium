#include "Gui/Preview/ItemPreviewRenderer.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Diagnostics/MemoryAccounting/VisualAssetCensus.h"
#include "Gpu/GlIncludes.h"
#include "Gui/Preview/PreviewRendererStorage.h"
#include "Render/Items/ItemSurfaceRenderer.h"
#include "Render/Engine/RenderImageStorage.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/Pipeline/GlStateScope.h"
#include "Render/Textures/GlTextureOwner.h"
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace cutum
{

namespace
{

enum class FallbackColor
{
  Wood,
  Leather,
  Iron,
  Stone,
  Gold,
  Diamond,
  Count
};

constexpr unsigned char kFallbackPixels[][4] = {
    {158, 107, 56, 255}, {120, 78, 48, 255},   {185, 190, 200, 255},
    {140, 140, 132, 255}, {225, 170, 60, 255}, {120, 210, 255, 255},
};
static_assert(std::size(kFallbackPixels) ==
              static_cast<size_t>(FallbackColor::Count));

FallbackColor ColorForItem(const std::string &id)
{
  if (id.find("leather") != std::string::npos)
    return FallbackColor::Leather;
  if (id.find("iron") != std::string::npos)
    return FallbackColor::Iron;
  if (id.find("stone") != std::string::npos)
    return FallbackColor::Stone;
  if (id.find("gold") != std::string::npos)
    return FallbackColor::Gold;
  if (id.find("diamond") != std::string::npos)
    return FallbackColor::Diamond;
  return FallbackColor::Wood;
}

} // namespace

UItemPreviewRenderer::UItemPreviewRenderer(
    std::shared_ptr<UItemDefinitionStorage> items,
    std::shared_ptr<UShaderManager> shaderManager)
    : Items(std::move(items)), ShaderManager(std::move(shaderManager))
{
}

UItemPreviewRenderer::~UItemPreviewRenderer() { Shutdown(); }

std::shared_ptr<UItemPreviewRenderer> UItemPreviewRenderer::Create(
    std::shared_ptr<UItemDefinitionStorage> items,
    std::shared_ptr<UShaderManager> shaders)
{
  auto renderer = std::make_shared<UItemPreviewRenderer>(std::move(items),
                                                         std::move(shaders));
  renderer->FactoryOwner = true;
  return renderer;
}

void UItemPreviewRenderer::InspectVisualAssets(VisualAssetCensus &census) const
{
  census.Add(InspectionAsset, VisualAssetOwner::Preview);
  for (const auto &entry : InspectionAssets)
    census.Add(entry.second, VisualAssetOwner::Preview);
  if (SurfaceRenderer)
    SurfaceRenderer->InspectVisualAssets(census, VisualAssetOwner::Preview);
}

void UItemPreviewRenderer::InspectRenderImages(RenderImageCensus &out) const
{
  out.Add(RenderImageRole::ItemPreviewColor, GL_TEXTURE_2D, Target.Color);
  out.Add(RenderImageRole::ItemPreviewDepth, GL_RENDERBUFFER, Target.Depth);
}

void UItemPreviewRenderer::InspectGpuBuffers(TerrainGpuBufferCensus &out) const
{
  Cube.InspectGpuBuffers(out);
  out.Add(TerrainGpuBufferRole::PreviewScratchVertices, ScratchMeshVbo);
  out.Add(TerrainGpuBufferRole::PreviewScratchIndices, ScratchMeshEbo);
  if (SurfaceRenderer)
    SurfaceRenderer->InspectGpuBuffers(out);
}

PreviewRendererStorage UItemPreviewRenderer::InspectOwnedStorage(
    const UItemDefinitionStorage *items,
    const UShaderManager *shaders) const noexcept
{
  PreviewRendererStorage out;
  out.present = true;
  out.factoryOwner = FactoryOwner;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  if (FactoryOwner)
    out.requestBytes = sizeof(std::_Ref_count_obj2<UItemPreviewRenderer>);
#endif
  StlSourceStorage tables, total;
  tables.Hash(InspectionAssets);
  tables.Text(InspectionPath.native());
  out.assetReferences = bool(InspectionAsset);
  for (const auto &[key, asset] : InspectionAssets)
  {
    tables.Text(key);
    out.assetReferences += bool(asset);
  }
  if (SurfaceRenderer)
    out.surface = SurfaceRenderer->InspectOwnedStorage();
  for (const auto &texture : ColorTextures)
    out.fallbackColorTexels += texture.IsOwned();
  out.tableBytes = tables.bytes.requested;
  total.Add(out.requestBytes);
  total.Add(out.tableBytes);
  total.Add(out.surface.cpuBytes);
  out.cpuBytes = total.bytes.requested;
  const bool target = InspectPreviewTarget(out, Target, FboSize);
  const bool mesh = InspectPreviewCube(out, Cube);
  out.resolveFramebuffer = IconResolveFbo;
  out.scratchVertexBytes = ScratchVertexBytes;
  out.scratchIndexBytes = ScratchIndexBytes;
  const bool scratch =
      ScratchMeshVao
          ? ScratchMeshVbo && ScratchMeshEbo && ScratchMeshVbo != ScratchMeshEbo
          : !ScratchMeshVbo && !ScratchMeshEbo && !ScratchVertexBytes &&
                !ScratchIndexBytes;
  out.supported = items == Items.get() && shaders == ShaderManager.get() &&
                  FactoryOwner && target && mesh && scratch &&
                  (!SurfaceRenderer || out.surface.supported) &&
                  !InspectionDrawObserver && tables.bytes.supported &&
                  total.bytes.supported;
  return out;
}

bool UItemPreviewRenderer::Initialize()
{
  if (!ShaderManager || !Items)
  {
    return false;
  }

  Shader = ShaderManager->CreateShader("gui_prefab_icon", "shaders/vshader.glsl",
                                       "shaders/fshader.glsl");
  if (!Shader || !Shader->IsValid())
  {
    return false;
  }
  IconResolveShader = ShaderManager->CreateShader(
      "item_icon_resolve", "shaders/item_icon_resolve.vert",
      "shaders/item_icon_resolve.frag");
  if (!IconResolveShader || !IconResolveShader->IsValid())
    return false;

  if (!InitCubeMesh())
  {
    return false;
  }

  SurfaceRenderer = std::make_unique<ItemSurfaceRenderer>();
  if (!SurfaceRenderer->Initialize(*ShaderManager))
    return false;
  return EnsureFboSize(256);
}

void UItemPreviewRenderer::Shutdown()
{
  Invalidate();
  SurfaceRenderer.reset();
  Cube.Reset();
  Shader.reset();
  IconResolveShader.reset();
}

void UItemPreviewRenderer::Invalidate()
{
  InspectionAssets.clear();
  if (SurfaceRenderer)
    SurfaceRenderer->Clear();
  ReleaseFramebuffer();

  if (ScratchMeshEbo != 0)
  {
    glDeleteBuffers(1, &ScratchMeshEbo);
    ScratchMeshEbo = 0;
  }
  if (ScratchMeshVbo != 0)
  {
    glDeleteBuffers(1, &ScratchMeshVbo);
    ScratchMeshVbo = 0;
  }
  if (ScratchMeshVao != 0)
  {
    glDeleteVertexArrays(1, &ScratchMeshVao);
    ScratchMeshVao = 0;
  }
  ScratchVertexBytes = ScratchIndexBytes = 0;

  for (auto &texture : ColorTextures)
    texture.Reset();
}

bool UItemPreviewRenderer::InitCubeMesh()
{
  if (Cube.Vao != 0)
  {
    return true;
  }

  // Must match UContentPreviewRenderer cube mesh for shader compatibility.
  const float cubeShift = 1.0f / 6.0f;
  const float vertices[] = {
      -0.5f, -0.5f, 0.5f,  0.0f,            1.0f,
      0.5f,  -0.5f, 0.5f,  cubeShift,       1.0f,
      -0.5f, 0.5f,  0.5f,  0.0f,            0.0f,
      0.5f,  0.5f,  0.5f,  cubeShift,       0.0f,
      0.5f,  -0.5f, 0.5f,  cubeShift,       1.0f,
      0.5f,  -0.5f, -0.5f, cubeShift * 2.0f, 1.0f,
      0.5f,  0.5f,  0.5f,  cubeShift,       0.0f,
      0.5f,  0.5f,  -0.5f, cubeShift * 2.0f, 0.0f,
      0.5f,  -0.5f, -0.5f, cubeShift * 2.0f, 1.0f,
      -0.5f, -0.5f, -0.5f, cubeShift * 3.0f, 1.0f,
      0.5f,  0.5f,  -0.5f, cubeShift * 2.0f, 0.0f,
      -0.5f, 0.5f,  -0.5f, cubeShift * 3.0f, 0.0f,
      -0.5f, -0.5f, -0.5f, cubeShift * 3.0f, 1.0f,
      -0.5f, -0.5f, 0.5f,  cubeShift * 4.0f, 1.0f,
      -0.5f, 0.5f,  -0.5f, cubeShift * 3.0f, 0.0f,
      -0.5f, 0.5f,  0.5f,  cubeShift * 4.0f, 0.0f,
      -0.5f, 0.5f,  0.5f,  cubeShift * 4.0f, 0.0f,
      0.5f,  0.5f,  0.5f,  cubeShift * 5.0f, 0.0f,
      -0.5f, 0.5f,  -0.5f, cubeShift * 4.0f, 1.0f,
      0.5f,  0.5f,  -0.5f, cubeShift * 5.0f, 1.0f,
      -0.5f, -0.5f, -0.5f, cubeShift * 5.0f, 0.0f,
      0.5f,  -0.5f, -0.5f, 1.0f,            0.0f,
      -0.5f, -0.5f, 0.5f,  cubeShift * 5.0f, 1.0f,
      0.5f,  -0.5f, 0.5f,  1.0f,            1.0f,
  };

  const unsigned int indices[] = {
      0,  1,  2,  2,  1,  3,  4,  5,  6,  6,  5,  7,  8,  9,  10, 10, 9,  11,
      12, 13, 14, 14, 13, 15, 16, 17, 18, 18, 17, 19, 20, 21, 22, 22, 21, 23,
  };

  return Cube.Initialize(vertices, indices);
}

void UItemPreviewRenderer::ReleaseFramebuffer()
{
  if (IconResolveFbo)
  {
    glDeleteFramebuffers(1, &IconResolveFbo);
    IconResolveFbo = 0;
  }
  Target.Reset();
  FboSize = 0;
}

bool UItemPreviewRenderer::EnsureFboSize(int size)
{
  const int clamped = std::clamp(size, 32, 512);
  if (Target.Framebuffer && FboSize == clamped)
    return true;
  if (!Target.Initialize(clamped))
    return false;
  FboSize = clamped;
  return true;
}

glm::mat4 UItemPreviewRenderer::OrbitView(float yawDeg, float pitchDeg,
                                          float distance) const
{
  const float yaw = glm::radians(yawDeg);
  const float pitch = glm::radians(pitchDeg);
  const float cosPitch = std::cos(pitch);
  const glm::vec3 eye(distance * cosPitch * std::sin(yaw),
                      distance * std::sin(pitch),
                      distance * cosPitch * std::cos(yaw));
  return glm::lookAt(eye, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
}

GLuint UItemPreviewRenderer::GetOrCreateColorTexture(const std::string &itemId)
{
  static_assert(std::tuple_size_v<decltype(ColorTextures)> ==
                std::size(kFallbackPixels));
  const auto color = static_cast<size_t>(ColorForItem(itemId));
  auto &cached = ColorTextures[color];
  if (cached.Get())
    return cached.Get();

  GLuint tex = 0;
  glGenTextures(1, &tex);
  UGlTextureOwner candidate(tex);
  if (!tex)
    return 0;
  glBindTexture(GL_TEXTURE_2D, tex);
  {
    UGlPixelUnpackScope unpack;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 kFallbackPixels[color]);
  }
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  GLint width = 0;
  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
  glBindTexture(GL_TEXTURE_2D, 0);
  if (width != 1)
    return 0;
  cached = std::move(candidate);
  return cached.Get();
}

std::shared_ptr<const ItemRenderAsset>
UItemPreviewRenderer::GetInspectionAsset(const std::filesystem::path &path)
{
  const auto key = std::filesystem::weakly_canonical(path).generic_string();
  auto &asset = InspectionAssets[key];
  if (!asset)
    asset = LoadItemRenderAsset(path, true);
  return asset;
}

GLuint UItemPreviewRenderer::RenderInspectionTexture(
    const std::string &itemId, const std::filesystem::path &path, int size,
    float yaw, float pitch, int mode, float ambient,
    const ItemVisualInputs &inputs)
{
  InspectionAsset = GetInspectionAsset(path);
  InspectionPath = path;
  InspectionMode = std::clamp(mode, 0, 6);
  InspectionAmbient = std::clamp(ambient, 0.f, 1.f);
  try
  {
    const auto texture =
        RenderToUniqueTexture(itemId, size, yaw, pitch, inputs);
    InspectionAsset.reset();
    InspectionMode = 0;
    InspectionAmbient = .65f;
    return texture;
  }
  catch (...)
  {
    InspectionAsset.reset();
    InspectionMode = 0;
    InspectionAmbient = .65f;
    throw;
  }
}

} // namespace cutum
