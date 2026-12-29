#include "Gui/Preview/CreaturePreviewRenderer.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Visual/CreatureBonePaletteGpu.h"
#include "Creatures/Visual/CreaturePartMeshData.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Diagnostics/MemoryAccounting/VisualAssetCensus.h"
#include "Gpu/GlIncludes.h"
#include "Gui/Preview/PreviewRendererStorage.h"
#include "Render/Items/ItemSurfaceRenderer.h"
#include "Render/Engine/RenderImageStorage.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/Pipeline/GlStateMask.h"
#include "Render/Pipeline/GlStateScope.h"
#include "Render/Textures/GlTextureOwner.h"
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace cutum
{

namespace
{

bool UploadIconCubeMesh(PreviewCubeMesh &mesh, const float *texCoords)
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
  return mesh.Initialize(vertices, kCreaturePartIndices);
}

} // namespace

UCreaturePreviewRenderer::UCreaturePreviewRenderer(
    std::shared_ptr<UCreatureDefinitionStorage> species,
    std::shared_ptr<USkinDefinitionStorage> skins,
    std::shared_ptr<UCreatureTextureStorage> textures,
    std::shared_ptr<UShaderManager> shaderManager)
    : Species(std::move(species)), Skins(std::move(skins)),
      Textures(std::move(textures)), ShaderManager(std::move(shaderManager))
{
}

UCreaturePreviewRenderer::~UCreaturePreviewRenderer() { Shutdown(); }

std::shared_ptr<UCreaturePreviewRenderer> UCreaturePreviewRenderer::Create(
    std::shared_ptr<UCreatureDefinitionStorage> species,
    std::shared_ptr<USkinDefinitionStorage> skins,
    std::shared_ptr<UCreatureTextureStorage> textures,
    std::shared_ptr<UShaderManager> shaderManager)
{
  auto renderer = std::make_shared<UCreaturePreviewRenderer>(
      std::move(species), std::move(skins), std::move(textures),
      std::move(shaderManager));
  renderer->FactoryOwner = true;
  return renderer;
}

void UCreaturePreviewRenderer::InspectVisualAssets(
    VisualAssetCensus &census) const
{
  if (Species)
    Species->InspectVisualAssets(census, VisualAssetOwner::Preview);
  for (const auto &entry : GltfBoundsCache)
    census.Add(entry.second.asset, VisualAssetOwner::Preview);
  if (ItemRenderer)
    ItemRenderer->InspectVisualAssets(census, VisualAssetOwner::Preview);
}

void UCreaturePreviewRenderer::InspectGpuBuffers(
    TerrainGpuBufferCensus &out) const
{
  for (const auto *mesh : {&Cube, &HeadCube, &BodyCube, &RigidHeadCube})
    mesh->InspectGpuBuffers(out);
  if (ItemRenderer)
    ItemRenderer->InspectGpuBuffers(out);
}

void UCreaturePreviewRenderer::InspectRenderImages(RenderImageCensus &out) const
{
  out.Add(RenderImageRole::CreaturePreviewColor, GL_TEXTURE_2D, Target.Color);
  out.Add(RenderImageRole::CreaturePreviewDepth, GL_RENDERBUFFER, Target.Depth);
}

PreviewRendererStorage UCreaturePreviewRenderer::InspectOwnedStorage(
    const UCreatureDefinitionStorage *species,
    const USkinDefinitionStorage *skins,
    const UCreatureTextureStorage *textures,
    const UShaderManager *shaders) const noexcept
{
  PreviewRendererStorage out;
  out.present = true;
  out.factoryOwner = FactoryOwner;
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  if (FactoryOwner)
    out.requestBytes = sizeof(std::_Ref_count_obj2<UCreaturePreviewRenderer>);
#endif
  StlSourceStorage tables, total;
  tables.Hash(GltfBoundsCache);
  for (const auto &[key, bounds] : GltfBoundsCache)
  {
    tables.Text(key);
    out.assetReferences += bool(bounds.asset);
  }
  tables.Hash(ProceduralBoundsCache);
  for (const auto &bounds : ProceduralBoundsCache)
    tables.Text(bounds.first);
  if (ItemRenderer)
    out.surface = ItemRenderer->InspectOwnedStorage();
  out.tableBytes = tables.bytes.requested;
  total.Add(out.requestBytes);
  total.Add(out.tableBytes);
  total.Add(out.surface.cpuBytes);
  out.cpuBytes = total.bytes.requested;
  const bool target = InspectPreviewTarget(out, Target, FboSize);
  bool meshes = true;
  for (const auto *mesh : {&Cube, &HeadCube, &BodyCube, &RigidHeadCube})
    meshes &= InspectPreviewCube(out, *mesh);
  out.supported = species == Species.get() && skins == Skins.get() &&
                  textures == Textures.get() &&
                  shaders == ShaderManager.get() && FactoryOwner && target &&
                  meshes && (out.meshes == 0 || out.meshes == 4) &&
                  (!ItemRenderer || out.surface.supported) &&
                  !AttachmentObserver && !AttachmentBoundsObserver &&
                  !QaSubmissionObserver && !ItemSurfaceObserver &&
                  !SkeletonPoseObserver && tables.bytes.supported &&
                  total.bytes.supported;
  return out;
}

bool UCreaturePreviewRenderer::InitCubeMesh()
{
  if (Cube.Vao != 0)
  {
    return true;
  }
  float boxUv[48];
  float headUv[48];
  float bodyUv[48];
  float rigidHeadUv[48];
  BuildCreatureBoxTexCoords(boxUv);
  BuildCreatureHeadTexCoords(headUv);
  BuildCreatureBodyTexCoords(bodyUv);
  BuildCreatureRigidHeadTexCoords(rigidHeadUv);
  PreviewCubeMesh cube, head, body, rigidHead;
  if (!UploadIconCubeMesh(cube, boxUv) || !UploadIconCubeMesh(head, headUv) ||
      !UploadIconCubeMesh(body, bodyUv) ||
      !UploadIconCubeMesh(rigidHead, rigidHeadUv))
    return false;
  Cube.Swap(cube);
  HeadCube.Swap(head);
  BodyCube.Swap(body);
  RigidHeadCube.Swap(rigidHead);
  return true;
}

bool UCreaturePreviewRenderer::Initialize()
{
  if (!ShaderManager || !Species || !Skins || !Textures)
  {
    return false;
  }
  Shader =
      ShaderManager->CreateShader("creature_preview", "shaders/vshader.glsl",
                                  "shaders/fshader_creature.glsl");
  SkinnedShader = ShaderManager->CreateShader(
      "creature_preview_skinned", "shaders/vshader_creature_skinned.glsl",
      "shaders/fshader_creature_skinned.glsl");
  if (!Shader || !Shader->IsValid() || !SkinnedShader ||
      !SkinnedShader->IsValid() || !InitCubeMesh())
  {
    return false;
  }
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  InitCreatureBonePaletteGpu();
  BindCreatureBonePaletteBlock(SkinnedShader->GetProgramID(),
                               kCreatureBonePaletteBindingPoint);
#endif
  ItemRenderer = std::make_unique<ItemSurfaceRenderer>();
  return ItemRenderer->Initialize(*ShaderManager) && EnsureFboSize(256);
}

void UCreaturePreviewRenderer::Invalidate()
{
  if (ItemRenderer)
    ItemRenderer->Clear();
  GltfBoundsCache.clear();
  ProceduralBoundsCache.clear();
  Target.Reset();
  FboSize = 0;
}

void UCreaturePreviewRenderer::Shutdown()
{
  Invalidate();
  ItemRenderer.reset();
  Shader.reset();
  SkinnedShader.reset();
  Cube.Reset();
  HeadCube.Reset();
  BodyCube.Reset();
  RigidHeadCube.Reset();
}

bool UCreaturePreviewRenderer::EnsureFboSize(int size)
{
  const int clamped = std::clamp(size, 64, 512);
  if (Target.Framebuffer && FboSize == clamped)
    return true;
  if (!Target.Initialize(clamped))
    return false;
  FboSize = clamped;
  return true;
}

glm::mat4 UCreaturePreviewRenderer::OrbitView(float yawDeg, float pitchDeg,
                                              float distance) const
{
  const float yaw = glm::radians(yawDeg);
  const float pitch = glm::radians(pitchDeg);
  const float cosPitch = std::cos(pitch);
  const glm::vec3 eye(distance * cosPitch * std::sin(yaw),
                      distance * std::sin(pitch),
                      distance * cosPitch * std::cos(yaw));
  // Exact top/bottom inspection must not use an up vector parallel to view.
  const glm::vec3 up = std::abs(cosPitch) < .001f
                           ? glm::vec3(0.f, 0.f, pitchDeg > 0.f ? -1.f : 1.f)
                           : glm::vec3(0.f, 1.f, 0.f);
  return glm::lookAt(eye, glm::vec3(0.0f), up);
}

GLuint UCreaturePreviewRenderer::TryGetDirectSpeciesIcon(
    const std::string &speciesId) const
{
  if (!Species || !Textures || speciesId.empty())
  {
    return 0;
  }
  const CreatureDefinition *def = Species->Get(speciesId);
  if (!def)
  {
    return 0;
  }
  const GLuint iconTex = Textures->GetTexture(speciesId + "/icon");
  if (iconTex == 0)
  {
    return 0;
  }
  // Respect per-species icon mode: species/skin texture icons can be used
  // directly regardless of visual backend.
  if (def->visual.iconMode == "species_texture" ||
      def->visual.iconMode == "skin_texture")
  {
    return iconTex;
  }
  return 0;
}

GLuint UCreaturePreviewRenderer::CreateSolidColorTexture(int size, float r,
                                                         float g, float b,
                                                         float a)
{
  const int clamped = std::max(1, std::min(size, 512));
  UGlStateScope glState(kGlMaskIconFbo | GlStateBit::DepthMask);
  if (!EnsureFboSize(FboSize > 0 ? FboSize : 256))
  {
    return 0;
  }

  GLuint tex = 0;
  glGenTextures(1, &tex);
  UGlTextureOwner texture(tex);
  if (!tex)
    return 0;
  glBindTexture(GL_TEXTURE_2D, tex);
  if (!AllocatePreviewColor(clamped))
    return 0;
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

  UGlIconColorAttachment attachment(Target.Framebuffer, tex, Target.Color,
                                    Target.Depth, clamped, FboSize);
  if (!attachment.Ready() ||
      glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    return 0;
  glViewport(0, 0, clamped, clamped);
  const GLfloat color[]{r, g, b, a};
  glClearBufferfv(GL_COLOR, 0, color);

  return texture.Release();
}

GLuint UCreaturePreviewRenderer::Render(const std::string &speciesId,
                                        const std::string &skinId, int size,
                                        float yawDeg, float pitchDeg)
{
  if (speciesId.empty() || !Shader || !EnsureFboSize(size))
  {
    return 0;
  }

  UGlStateScope glState(kGlMaskIconFbo | GlStateBit::DepthMask);
  glBindFramebuffer(GL_FRAMEBUFFER, Target.Framebuffer);
  glViewport(0, 0, FboSize, FboSize);
  glEnable(GL_DEPTH_TEST);
  glDepthMask(GL_TRUE);
  glDisable(GL_CULL_FACE);

  if (!DrawSpeciesParts(speciesId, skinId, FboSize, yawDeg, pitchDeg))
  {
    return 0;
  }
  return Target.Color;
}

GLuint UCreaturePreviewRenderer::RenderToUniqueTexture(
    const std::string &speciesId, const std::string &skinId, int size,
    float yawDeg, float pitchDeg, float animTimeSec, bool animateWalk,
    const std::array<WornArmorPreviewSlot, kWornArmorSlotCount> *armor,
    const std::string *mainItemId, const std::string *offhandItemId,
    const HumanAppearance *human, const ItemVisualInputs *mainInputs,
    const ItemVisualInputs *offInputs)
{
  if (speciesId.empty() || !Shader)
  {
    return 0;
  }
  const int clamped = std::max(64, std::min(size, 512));

  UGlStateScope glState(kGlMaskIconFbo | GlStateBit::DepthMask);
  if (Target.Framebuffer == 0 && !EnsureFboSize(clamped))
    return 0;
  GLuint tex = 0;
  glGenTextures(1, &tex);
  UGlTextureOwner texture(tex);
  if (!tex)
    return 0;
  glBindTexture(GL_TEXTURE_2D, tex);
  if (!AllocatePreviewColor(clamped))
    return 0;
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

  UGlIconColorAttachment attachment(Target.Framebuffer, tex, Target.Color,
                                    Target.Depth, clamped, FboSize);
  if (!attachment.Ready() ||
      glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    return 0;
  glViewport(0, 0, clamped, clamped);
  glEnable(GL_DEPTH_TEST);
  glDepthMask(GL_TRUE);
  glDisable(GL_CULL_FACE);

  if (!DrawSpeciesParts(speciesId, skinId, clamped, yawDeg, pitchDeg,
                        animTimeSec, animateWalk, armor, mainItemId,
                        offhandItemId, human, mainInputs, offInputs))
    return 0;
  return texture.Release();
}

} // namespace cutum
