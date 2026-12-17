#include "Items/FpViewmodelRenderer.h"
#include "Core/Json/JsonVec.h"

#include "App/Platform/IUPlatformPaths.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Visual/BoneSkeleton/BoneSkeletonHierarchy.h"
#include "Creatures/Visual/BoneSkeleton/CreatureAttachmentBounds.h"
#include "Creatures/Visual/BoneSkeleton/CreatureBoneSkeletonCache.h"
#include "Creatures/Visual/CreatureEquipmentFit.h"
#include "Creatures/Visual/CreatureMeshGpuCache.h"
#include "Creatures/Visual/CreaturePartMeshData.h"
#include "Creatures/Visual/CreatureTextureResolver.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Creatures/Visual/Gltf/CreatureGltfLoader.h"
#include "Creatures/Visual/Gltf/CreatureGltfTypes.h"
#include "Game/Inventory/InventoryTypes.h"
#include "Items/ItemDefinitionStorage.h"
#include "Items/ItemGltfTextureCache.h"
#include "Items/ItemInspectionSource.h"
#include "Items/ItemPresentationMath.h"
#include "Items/ItemSurfaceFieldObservation.h"
#include "Items/ItemSurfaceRenderer.h"
#include "Items/ItemVisualDefaults.h"
#include "Items/LegacyVisualAssetCache.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#include "Render/GlIncludes.h"
#include "Render/Pipeline/GlStateMask.h"
#include "Render/Pipeline/GlStateScope.h"
#include "Render/Textures/TextureCube.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace cutum
{

namespace
{

LegacyVisualAssetCache<CreatureGltfMeshAsset> &ViewmodelGltfAssets()
{
  static LegacyVisualAssetCache<CreatureGltfMeshAsset> cache;
  return cache;
}

void ObserveFpHeldCubeIssue(FpHeldBlockAudit &audit);

constexpr float kFovDeg = 72.0f;
constexpr float kNear = 0.05f;
constexpr float kFar = 10.0f;
constexpr float kInertiaBaseX = 0.12f;
constexpr float kInertiaBaseY = -0.08f;
constexpr float kInertiaAmpX = 0.035f;
constexpr float kInertiaAmpY = 0.05f;
constexpr float kSwingSpeed = 3.5f;
constexpr float kBobSpeedScale = 2.0f;
constexpr float kPi = 3.14159265358979323846f;

const glm::vec3 kEye{0.f, 0.0f, 0.0f};
const glm::vec3 kTarget{0.05f, -0.15f, -1.0f};

glm::vec3 ResolveFpItemEuler(const ItemGripProfile &profile, glm::vec3 fallback,
                             bool left, float usePhase)
{
  auto angle = profile.HasFpEuler ? profile.FpEulerDeg : fallback;
  if (profile.HasFpUseEuler && !left)
  {
    const float raised = std::clamp(usePhase * 3.f, 0.f, 1.f);
    const float weight = raised * raised * (3.f - 2.f * raised);
    angle = glm::mix(angle, profile.FpUseEulerDeg, weight);
  }
  return angle;
}

// After idle Rx(+88В°): local -Y = forward (-Z view); local -Z = up (+Y
// view). Previous +Z pushed the held item down under the wrist in frame.
const glm::vec3 kHandSocketR{0.04f, -0.62f, -0.14f};
const glm::vec3 kHandSocketL{-0.04f, -0.62f, -0.14f};

// Classic Steve rightArm UV origin on player_skin_atlas (see human geometry).
constexpr int kArmUvU = 40;
constexpr int kArmUvV = 16;
constexpr int kArmUvW = 4;
constexpr int kArmUvH = 12;
constexpr int kArmUvD = 4;

// Tool JSON is Y-up (handle along +Y). Arm local hangs along -Y; after root
// Rx(+88В°) that is camera-forward. Mapping JSON +Y onto arm -Y made tools
// collinear with the forearm. Wield space: JSON +Y в†’ mostly arm -Z (up
// in FP frame / above palm), with a small lean toward -Y (into the scene).
constexpr float kToolWieldScale = 0.85f;
constexpr float kToolWieldLeanDeg = 28.f;
/// Target longest axis in arm-local wield space (~matches parts_v1 rod length).
constexpr float kFpWieldTargetExtent = 0.95f;

glm::vec3 ToolJsonOffsetToArm(const glm::vec3 &off)
{
  // Base: (x, y, z)_json в†’ (x, z, -y)_arm  (Y-up в†’ -Z up from
  // palm)
  const glm::vec3 base(off.x, off.z, -off.y);
  const float lean = glm::radians(kToolWieldLeanDeg);
  const float c = std::cos(lean);
  const float sn = std::sin(lean);
  return {base.x, base.y * c - base.z * sn, base.y * sn + base.z * c};
}

glm::vec3 ToolJsonSizeToArm(const glm::vec3 &sz)
{
  // Same axis remap, then AABB extents after Rx(lean).
  const glm::vec3 base(sz.x, sz.z, sz.y);
  const float lean = glm::radians(kToolWieldLeanDeg);
  const float c = std::abs(std::cos(lean));
  const float sn = std::abs(std::sin(lean));
  return {base.x, base.y * c + base.z * sn, base.y * sn + base.z * c};
}

float UnwrapDeltaDeg(float from, float to)
{
  float d = to - from;
  while (d > 180.f)
  {
    d -= 360.f;
  }
  while (d < -180.f)
  {
    d += 360.f;
  }
  return d;
}

struct FaceUvPixels
{
  int u0, v0, u1, v1;
};

enum class UvCorner : uint8_t
{
  Bl,
  Br,
  Tl,
  Tr,
};

constexpr UvCorner kFaceUvCorners[6][4] = {
    {UvCorner::Bl, UvCorner::Br, UvCorner::Tl, UvCorner::Tr},
    {UvCorner::Bl, UvCorner::Br, UvCorner::Tl, UvCorner::Tr},
    {UvCorner::Br, UvCorner::Bl, UvCorner::Tr, UvCorner::Tl},
    {UvCorner::Tr, UvCorner::Br, UvCorner::Tl, UvCorner::Bl},
    {UvCorner::Bl, UvCorner::Br, UvCorner::Tl, UvCorner::Tr},
    {UvCorner::Bl, UvCorner::Br, UvCorner::Tr, UvCorner::Tl},
};

FaceUvPixels ArmFacePixels(int faceIndex)
{
  const int u = kArmUvU;
  const int v = kArmUvV;
  const int w = kArmUvW;
  const int h = kArmUvH;
  const int d = kArmUvD;
  switch (faceIndex)
  {
  case 0:
    return {u + d + w + d, v + d, u + d + w + d + w, v + d + h};
  case 1:
    return {u + d + w, v + d, u + d + w + d, v + d + h};
  case 2:
    return {u + d, v + d, u + d + w, v + d + h};
  case 3:
    return {u, v + d, u + d, v + d + h};
  case 4:
    return {u + d, v, u + d + w, v + d};
  case 5:
    return {u + d + w, v, u + d + w + w, v + d};
  default:
    return {u, v, u + 1, v + 1};
  }
}

void GlUvForCorner(UvCorner corner, float u0, float v0, float u1, float v1,
                   float &outU, float &outV)
{
  switch (corner)
  {
  case UvCorner::Bl:
    outU = u0;
    outV = v1;
    break;
  case UvCorner::Br:
    outU = u1;
    outV = v1;
    break;
  case UvCorner::Tl:
    outU = u0;
    outV = v0;
    break;
  case UvCorner::Tr:
    outU = u1;
    outV = v0;
    break;
  }
}
} // namespace

UFpViewmodelRenderer::UFpViewmodelRenderer(
    std::shared_ptr<UItemDefinitionStorage> items,
    std::shared_ptr<UBlockDefinitionStorage> blocks,
    std::shared_ptr<UTextureCubeStorage> textures,
    std::shared_ptr<UCreatureTextureStorage> creatureTextures,
    std::shared_ptr<UShaderManager> shaderManager)
    : Items(std::move(items)), Blocks(std::move(blocks)),
      Textures(std::move(textures)),
      CreatureTextures(std::move(creatureTextures)),
      ShaderManager(std::move(shaderManager))
{
}

void UFpViewmodelRenderer::InspectVisualAssets(VisualAssetCensus &census) const
{
  census.Add(ArmSource, VisualAssetOwner::Viewmodel);
  if (SurfaceRenderer)
    SurfaceRenderer->InspectVisualAssets(census, VisualAssetOwner::Viewmodel);
}

void UFpViewmodelRenderer::InspectPreviewGpuBuffers(TerrainGpuBufferCensus &out) const
{
  out.Add(TerrainGpuBufferRole::PreviewViewmodelVertices, CubeVbo);
  out.Add(TerrainGpuBufferRole::PreviewViewmodelIndices, CubeEbo);
  out.Add(TerrainGpuBufferRole::PreviewViewmodelVertices, ArmSkinVbo);
  out.Add(TerrainGpuBufferRole::PreviewViewmodelIndices, ArmSkinEbo);
  HeldScratch.InspectGpuBuffers(out, TerrainGpuBufferRole::PreviewViewmodelVertices, TerrainGpuBufferRole::PreviewViewmodelIndices);
  if (SurfaceRenderer)
    SurfaceRenderer->InspectGpuBuffers(out);
}

void UFpViewmodelRenderer::InspectActorGpuBuffers(TerrainGpuBufferCensus &out) const
{
  using Role = TerrainGpuBufferRole;
  out.Add(Role::ActorViewmodelVertices, CubeVbo);
  out.Add(Role::ActorViewmodelIndices, CubeEbo);
  out.Add(Role::ActorViewmodelVertices, ArmSkinVbo);
  out.Add(Role::ActorViewmodelIndices, ArmSkinEbo);
  HeldScratch.InspectGpuBuffers(out, Role::ViewmodelScratchVertices, Role::ViewmodelScratchIndices);
  if (SurfaceRenderer)
    SurfaceRenderer->InspectGpuBuffers(out, Role::ViewmodelSurfaceVertices, Role::ViewmodelSurfaceIndices);
}

void UFpViewmodelRenderer::InspectLegacyVisualAssets(VisualAssetCensus &census)
{
  ViewmodelGltfAssets().Inspect(census, VisualAssetOwner::Viewmodel);
}

UFpViewmodelRenderer::~UFpViewmodelRenderer() { Shutdown(); }

bool UFpViewmodelRenderer::Initialize()
{
  if (!ShaderManager)
  {
    return false;
  }
  Shader = ShaderManager->CreateShader("fp_viewmodel", "shaders/vshader.glsl",
                                       "shaders/fshader.glsl");
  if (!Shader || !Shader->IsValid())
  {
    return false;
  }
  if (!InitCubeMesh())
  {
    return false;
  }
  SkinTex = SolidTex(210, 160, 120);
  SleeveTex = SolidTex(55, 70, 110);
  MetalTex = SolidTex(180, 185, 195);
  WoodTex = SolidTex(158, 107, 56);
  Motion.WieldOffsetX = kInertiaBaseX;
  Motion.WieldOffsetY = kInertiaBaseY;
  SurfaceRenderer = std::make_unique<ItemSurfaceRenderer>();
  if (!SurfaceRenderer->Initialize(*ShaderManager))
    return false;
  return true;
}

void UFpViewmodelRenderer::Shutdown()
{
  HeldScratch.Reset();
  SurfaceRenderer.reset();
  auto delTex = [](GLuint &t)
  {
    if (t != 0)
    {
      glDeleteTextures(1, &t);
      t = 0;
    }
  };
  delTex(SkinTex);
  delTex(SleeveTex);
  delTex(MetalTex);
  delTex(WoodTex);
  auto delBuf = [](GLuint &b)
  {
    if (b != 0)
    {
      glDeleteBuffers(1, &b);
      b = 0;
    }
  };
  auto delVao = [](GLuint &v)
  {
    if (v != 0)
    {
      glDeleteVertexArrays(1, &v);
      v = 0;
    }
  };
  delBuf(CubeEbo);
  delBuf(CubeVbo);
  delVao(CubeVao);
  delBuf(ArmSkinEbo);
  delBuf(ArmSkinVbo);
  delVao(ArmSkinVao);
  ArmSkinTexW = 0;
  ArmSkinTexH = 0;
  Shader.reset();
  ArmSource.reset();
  ArmRequestSeen = false;
}

namespace
{
  constexpr float cubeShift = 1.0f / 6.0f;
  constexpr float kFpCubeVertices[] = {
      -0.5f,
      -0.5f,
      0.5f,
      0.0f,
      1.0f,
      0.5f,
      -0.5f,
      0.5f,
      cubeShift,
      1.0f,
      -0.5f,
      0.5f,
      0.5f,
      0.0f,
      0.0f,
      0.5f,
      0.5f,
      0.5f,
      cubeShift,
      0.0f,
      0.5f,
      -0.5f,
      0.5f,
      cubeShift,
      1.0f,
      0.5f,
      -0.5f,
      -0.5f,
      cubeShift * 2.0f,
      1.0f,
      0.5f,
      0.5f,
      0.5f,
      cubeShift,
      0.0f,
      0.5f,
      0.5f,
      -0.5f,
      cubeShift * 2.0f,
      0.0f,
      0.5f,
      -0.5f,
      -0.5f,
      cubeShift * 2.0f,
      1.0f,
      -0.5f,
      -0.5f,
      -0.5f,
      cubeShift * 3.0f,
      1.0f,
      0.5f,
      0.5f,
      -0.5f,
      cubeShift * 2.0f,
      0.0f,
      -0.5f,
      0.5f,
      -0.5f,
      cubeShift * 3.0f,
      0.0f,
      -0.5f,
      -0.5f,
      -0.5f,
      cubeShift * 3.0f,
      1.0f,
      -0.5f,
      -0.5f,
      0.5f,
      cubeShift * 4.0f,
      1.0f,
      -0.5f,
      0.5f,
      -0.5f,
      cubeShift * 3.0f,
      0.0f,
      -0.5f,
      0.5f,
      0.5f,
      cubeShift * 4.0f,
      0.0f,
      -0.5f,
      0.5f,
      0.5f,
      cubeShift * 4.0f,
      0.0f,
      0.5f,
      0.5f,
      0.5f,
      cubeShift * 5.0f,
      0.0f,
      -0.5f,
      0.5f,
      -0.5f,
      cubeShift * 4.0f,
      1.0f,
      0.5f,
      0.5f,
      -0.5f,
      cubeShift * 5.0f,
      1.0f,
      -0.5f,
      -0.5f,
      -0.5f,
      cubeShift * 5.0f,
      0.0f,
      0.5f,
      -0.5f,
      -0.5f,
      1.0f,
      0.0f,
      -0.5f,
      -0.5f,
      0.5f,
      cubeShift * 5.0f,
      1.0f,
      0.5f,
      -0.5f,
      0.5f,
      1.0f,
      1.0f,
  };
  constexpr unsigned int kFpCubeIndices[] = {
      0,  1,  2,  2,  1,  3,  4,  5,  6,  6,  5,  7,  8,  9,  10, 10, 9,  11,
      12, 13, 14, 14, 13, 15, 16, 17, 18, 18, 17, 19, 20, 21, 22, 22, 21, 23,
  };
} // namespace

bool UFpViewmodelRenderer::InitCubeMesh()
{
  if (CubeVao != 0)
  {
    return true;
  }
  glGenVertexArrays(1, &CubeVao);
  glGenBuffers(1, &CubeVbo);
  glGenBuffers(1, &CubeEbo);
  glBindVertexArray(CubeVao);
  glBindBuffer(GL_ARRAY_BUFFER, CubeVbo);
  glBufferData(GL_ARRAY_BUFFER, sizeof(kFpCubeVertices), kFpCubeVertices, GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, CubeEbo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(kFpCubeIndices), kFpCubeIndices,
               GL_STATIC_DRAW);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), nullptr);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float),
                        reinterpret_cast<void *>(3 * sizeof(float)));
  glEnableVertexAttribArray(1);
  glBindVertexArray(0);
  return true;
}

bool UFpViewmodelRenderer::EnsureArmSkinMesh(int texW, int texH)
{
  if (texW <= 0 || texH <= 0)
  {
    return false;
  }
  if (ArmSkinVao != 0 && ArmSkinTexW == texW && ArmSkinTexH == texH)
  {
    return true;
  }
  if (ArmSkinEbo != 0)
  {
    glDeleteBuffers(1, &ArmSkinEbo);
    ArmSkinEbo = 0;
  }
  if (ArmSkinVbo != 0)
  {
    glDeleteBuffers(1, &ArmSkinVbo);
    ArmSkinVbo = 0;
  }
  if (ArmSkinVao != 0)
  {
    glDeleteVertexArrays(1, &ArmSkinVao);
    ArmSkinVao = 0;
  }

  float posUv[24 * 5];
  int idx = 0;
  const float tw = static_cast<float>(texW);
  const float th = static_cast<float>(texH);
  constexpr float kUvInsetPx = 0.5f;
  for (int face = 0; face < 6; ++face)
  {
    const FaceUvPixels px = ArmFacePixels(face);
    const float u0 = (static_cast<float>(px.u0) + kUvInsetPx) / tw;
    const float v0 = (static_cast<float>(px.v0) + kUvInsetPx) / th;
    const float u1 = (static_cast<float>(px.u1) - kUvInsetPx) / tw;
    const float v1 = (static_cast<float>(px.v1) - kUvInsetPx) / th;
    const int base = face * 4;
    for (int i = 0; i < 4; ++i)
    {
      posUv[idx++] = kCreaturePartPositions[(base + i) * 3 + 0];
      posUv[idx++] = kCreaturePartPositions[(base + i) * 3 + 1];
      posUv[idx++] = kCreaturePartPositions[(base + i) * 3 + 2];
      float tu = 0.f;
      float tv = 0.f;
      GlUvForCorner(kFaceUvCorners[face][i], u0, v0, u1, v1, tu, tv);
      posUv[idx++] = tu;
      posUv[idx++] = tv;
    }
  }
  const unsigned int indices[] = {
      0,  1,  2,  2,  1,  3,  4,  5,  6,  6,  5,  7,  8,  9,  10, 10, 9,  11,
      12, 13, 14, 14, 13, 15, 16, 17, 18, 18, 17, 19, 20, 21, 22, 22, 21, 23,
  };

  glGenVertexArrays(1, &ArmSkinVao);
  glGenBuffers(1, &ArmSkinVbo);
  glGenBuffers(1, &ArmSkinEbo);
  glBindVertexArray(ArmSkinVao);
  glBindBuffer(GL_ARRAY_BUFFER, ArmSkinVbo);
  glBufferData(GL_ARRAY_BUFFER, sizeof(posUv), posUv, GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ArmSkinEbo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices,
               GL_STATIC_DRAW);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), nullptr);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float),
                        reinterpret_cast<void *>(3 * sizeof(float)));
  glEnableVertexAttribArray(1);
  glBindVertexArray(0);
  ArmSkinTexW = texW;
  ArmSkinTexH = texH;
  return ArmSkinVao != 0;
}

GLuint UFpViewmodelRenderer::SolidTex(unsigned char r, unsigned char g,
                                      unsigned char b)
{
  const unsigned char rgba[4] = {r, g, b, 255};
  GLuint tex = 0;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               rgba);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glBindTexture(GL_TEXTURE_2D, 0);
  return tex;
}

std::vector<UFpViewmodelRenderer::Part>
UFpViewmodelRenderer::ArmPartsRight() const
{
  // Local -Y hang: sleeve then hand; skin atlas on both when available.
  Part sleeve{0.0f, -0.26f, 0.0f, 0.18f, 0.52f, 0.18f, 55, 70, 110};
  sleeve.useSkinAtlas = true;
  Part hand{0.0f, -0.55f, 0.02f, 0.16f, 0.16f, 0.16f, 210, 160, 120};
  hand.useSkinAtlas = true;
  return {sleeve, hand};
}

std::vector<UFpViewmodelRenderer::Part>
UFpViewmodelRenderer::ArmPartsLeft() const
{
  auto parts = ArmPartsRight();
  for (Part &p : parts)
  {
    p.ox = -p.ox;
  }
  return parts;
}

void UFpViewmodelRenderer::Update(float dt, float cameraYawDeg,
                                  float cameraPitchDeg, float moveSpeedHint)
{
  FrameDt = std::clamp(dt, 0.f, .1f);
  BowPoseAdvanced = false;
  if (dt < 0.f)
  {
    dt = 0.f;
  }
  Motion.BobPhase += dt * (1.5f + moveSpeedHint * kBobSpeedScale);
  BobX = 0.008f * std::sin(Motion.BobPhase);
  BobY = 0.006f * std::sin(Motion.BobPhase * 2.f);

  if (!Motion.HaveLastAngles)
  {
    Motion.LastYaw = cameraYawDeg;
    Motion.LastPitch = cameraPitchDeg;
    Motion.HaveLastAngles = true;
    Motion.WieldOffsetX = kInertiaBaseX;
    Motion.WieldOffsetY = kInertiaBaseY;
  }
  else
  {
    const float dYaw = UnwrapDeltaDeg(Motion.LastYaw, cameraYawDeg);
    const float dPitch = cameraPitchDeg - Motion.LastPitch;
    const float velX = std::fabs(dYaw) / std::max(dt, 0.001f) * 0.01f;
    const float velY = std::fabs(dPitch) / std::max(dt, 0.001f);
    const float gapX = std::fabs(kInertiaBaseX - Motion.WieldOffsetX);
    const float gapY = std::fabs(kInertiaBaseY - Motion.WieldOffsetY);
    if (velX > 1.f || velY > 1.f)
    {
      if (velX > 1.f)
      {
        const float acc = 0.12f * (velX - gapX * 0.1f) * 0.001f;
        Motion.WieldOffsetX += (dYaw < 0.f) ? acc : -acc;
        Motion.WieldOffsetX =
            std::clamp(Motion.WieldOffsetX, kInertiaBaseX - kInertiaAmpX * 0.5f,
                       kInertiaBaseX + kInertiaAmpX * 0.5f);
      }
      if (velY > 1.f)
      {
        const float acc = 0.12f * (velY - gapY * 0.1f) * 0.001f;
        Motion.WieldOffsetY += (dPitch > 0.f) ? acc : -acc;
        Motion.WieldOffsetY =
            std::clamp(Motion.WieldOffsetY, kInertiaBaseY - kInertiaAmpY * 0.5f,
                       kInertiaBaseY + kInertiaAmpY * 0.5f);
      }
    }
    else
    {
      const float decX = 0.35f * dt * 0.05f;
      const float decY = 0.25f * dt * 0.05f;
      if (Motion.WieldOffsetX > kInertiaBaseX)
      {
        Motion.WieldOffsetX =
            std::max(kInertiaBaseX, Motion.WieldOffsetX - decX);
      }
      else
      {
        Motion.WieldOffsetX =
            std::min(kInertiaBaseX, Motion.WieldOffsetX + decX);
      }
      if (Motion.WieldOffsetY > kInertiaBaseY)
      {
        Motion.WieldOffsetY =
            std::max(kInertiaBaseY, Motion.WieldOffsetY - decY);
      }
      else
      {
        Motion.WieldOffsetY =
            std::min(kInertiaBaseY, Motion.WieldOffsetY + decY);
      }
    }
    Motion.LastYaw = cameraYawDeg;
    Motion.LastPitch = cameraPitchDeg;
  }

  if (Motion.Anim.T >= 0.f && !Motion.Anim.Holding)
  {
    const float dur = std::max(0.05f, Motion.Anim.Duration);
    Motion.Anim.T += dt / dur;
    if (Motion.Anim.T >= 1.f)
    {
      if (Motion.Anim.HoldAtEnd)
      {
        Motion.Anim.T = 1.f;
        Motion.Anim.Holding = true;
      }
      else
      {
        Motion.Anim.T = -1.f;
        Motion.Anim.HaveSnapshot = false;
        Motion.DigButton = -1;
      }
    }
  }
  else if (Motion.DigAnim >= 0.f && Motion.Anim.T < 0.f)
  {
    Motion.DigAnim += dt * kSwingSpeed;
    if (Motion.DigAnim >= 1.f)
    {
      Motion.DigAnim = -1.f;
      Motion.DigButton = -1;
    }
  }
}

void UFpViewmodelRenderer::BeginPresetAnim(const std::string &presetId,
                                           bool holdAtEnd)
{
  Motion.Anim.PresetId = presetId;
  Motion.Anim.T = 0.f;
  Motion.Anim.Holding = false;
  Motion.Anim.HoldAtEnd = holdAtEnd;
  Motion.Anim.HaveSnapshot = false;
  Motion.Anim.Duration = 0.28f;
  if (Items)
  {
    if (const ItemVisualPreset *p = Items->VisualPresets().Get(presetId))
    {
      Motion.Anim.Snapshot = *p;
      Motion.Anim.HaveSnapshot = true;
      Motion.Anim.Duration = std::max(0.05f, p->Duration);
      Motion.Anim.HoldAtEnd = holdAtEnd || p->HoldAtEnd;
    }
  }
}

void UFpViewmodelRenderer::NotifySwing(FpSwingKind kind)
{
  // Place always restarts; Dig/Melee ignored while a one-shot swing plays.
  if (kind != FpSwingKind::Place && Motion.Anim.T >= 0.f &&
      !Motion.Anim.Holding)
  {
    return;
  }
  Motion.DigButton = (kind == FpSwingKind::Place) ? 1 : 0;
  Motion.DigAnim = 0.f;
  std::string preset = "dig_tool";
  if (Items && !Motion.ActiveItemHint.empty())
  {
    if (const ItemDefinition *def = Items->Get(Motion.ActiveItemHint))
    {
      preset = DefaultSwingPreset(*def, kind);
    }
  }
  else if (kind == FpSwingKind::Place)
  {
    preset = "place_block";
  }
  else if (kind == FpSwingKind::Melee)
  {
    preset = "slash_weapon";
  }
  BeginPresetAnim(preset, false);
}

void UFpViewmodelRenderer::NotifyUseVisual(const std::string &presetId,
                                           bool holdAtEnd)
{
  if (presetId.empty())
  {
    return;
  }
  BeginPresetAnim(presetId, holdAtEnd);
}

void UFpViewmodelRenderer::ClearHeldVisual()
{
  EndUseVisual();
  BowPoseInitialized = false;
  BowPoseAdvanced = false;
  BowPoseWeight = 0;
  HasBowSupport = false;
  BowPoseKey.clear();
}
void UFpViewmodelRenderer::EndUseVisual()
{
  Motion.Anim.T = -1.f;
  Motion.Anim.Holding = false;
  Motion.Anim.HaveSnapshot = false;
  Motion.DigAnim = -1.f;
  Motion.DigButton = -1;
}

void UFpViewmodelRenderer::SetActiveItemHint(const std::string &itemId)
{
  Motion.ActiveItemHint = itemId;
}

FpToolMotionAudit UFpViewmodelRenderer::InspectToolMotionForQa() const noexcept
{
  FpToolMotionAudit audit;
  audit.ActiveItem = Motion.ActiveItemHint;
  audit.PresetId = Motion.Anim.PresetId;
  audit.Snapshot = Motion.Anim.HaveSnapshot ? &Motion.Anim.Snapshot : nullptr;
  audit.WieldOffset = {Motion.WieldOffsetX, Motion.WieldOffsetY};
  audit.Bob = {BobX, BobY};
  audit.LastAngles = {Motion.LastYaw, Motion.LastPitch};
  audit.BobPhase = Motion.BobPhase;
  audit.Animation = Motion.Anim.T;
  audit.Duration = Motion.Anim.Duration;
  audit.Dig = Motion.DigAnim;
  audit.FrameDt = FrameDt;
  audit.DigButton = Motion.DigButton;
  audit.HaveLastAngles = Motion.HaveLastAngles;
  audit.HoldAtEnd = Motion.Anim.HoldAtEnd;
  audit.Holding = Motion.Anim.Holding;
  return audit;
}

float UFpViewmodelRenderer::SampleEasing(float t, ItemVisualEasing easing) const
{
  t = std::clamp(t, 0.f, 1.f);
  switch (easing)
  {
  case ItemVisualEasing::Linear:
    return t;
  case ItemVisualEasing::Smoothstep:
    return t * t * (3.f - 2.f * t);
  case ItemVisualEasing::SinPi:
  default:
    return std::sin(t * kPi);
  }
}

void UFpViewmodelRenderer::ApplyPresetToOffsets(const ItemVisualArmKeys &arm,
                                                float eased, float &ox,
                                                float &oy, float &oz,
                                                glm::mat4 &swing) const
{
  auto lerp2 = [eased](const float v[2], bool has)
  { return has ? (v[0] + (v[1] - v[0]) * eased) : 0.f; };
  if (arm.HasTx)
  {
    ox += lerp2(arm.Tx, true);
  }
  if (arm.HasTy)
  {
    oy += lerp2(arm.Ty, true);
  }
  if (arm.HasTz)
  {
    oz += lerp2(arm.Tz, true);
  }
  const float rx = glm::radians(lerp2(arm.RxDeg, arm.HasRx));
  const float ry = glm::radians(lerp2(arm.RyDeg, arm.HasRy));
  const float rz = glm::radians(lerp2(arm.RzDeg, arm.HasRz));
  glm::quat punch = glm::quat(1.f, 0.f, 0.f, 0.f);
  if (arm.HasRx)
  {
    punch = glm::angleAxis(rx, glm::vec3(1.f, 0.f, 0.f)) * punch;
  }
  if (arm.HasRy)
  {
    punch = glm::angleAxis(ry, glm::vec3(0.f, 1.f, 0.f)) * punch;
  }
  if (arm.HasRz)
  {
    punch = glm::angleAxis(rz, glm::vec3(0.f, 0.f, 1.f)) * punch;
  }
  swing = glm::mat4_cast(punch);
}

glm::mat4 UFpViewmodelRenderer::BuildRootMatrix(bool mirrorX) const
{
  float ox = (mirrorX ? -Motion.WieldOffsetX : Motion.WieldOffsetX) +
             (mirrorX ? -BobX : BobX);
  float oy = Motion.WieldOffsetY + BobY;
  float oz = 0.f;
  glm::mat4 swing(1.f);
  const ItemVisualPreset *heldPreset = nullptr;
  if (DrawingUseHeld && DrawingUsePhase > 0 && Items && !mirrorX)
    if (const auto *definition = Items->Get(Motion.ActiveItemHint))
    {
      const bool drink = definition->Use.Action == ItemUseActionKind::Drink;
      if (drink || definition->Use.Action == ItemUseActionKind::Eat)
        heldPreset = Items->VisualPresets().Get(
            DefaultUsePreset(*definition, drink ? "drink" : "eat"));
    }
  if (heldPreset)
  {
    // Raise during the first third, then hold until release. A one-shot sin(pi)
    // preset would otherwise lower the item before its authoritative duration.
    const float raised = std::clamp(DrawingUsePhase * 3.f, 0.f, 1.f);
    const float eased = raised * raised * (3.f - 2.f * raised);
    ApplyPresetToOffsets(heldPreset->Arm, eased, ox, oy, oz, swing);
  }
  else if (!DrawingAuthoredBow && Motion.Anim.T >= 0.f && !mirrorX &&
           Motion.Anim.HaveSnapshot)
  {
    const float eased =
        SampleEasing(Motion.Anim.T, Motion.Anim.Snapshot.Easing);
    ApplyPresetToOffsets(Motion.Anim.Snapshot.Arm, eased, ox, oy, oz, swing);
  }
  else if (!DrawingAuthoredBow && Motion.DigAnim >= 0.f && !mirrorX)
  {
    const float f = Motion.DigAnim;
    ox += -0.10f * std::sin(std::pow(f, 0.8f) * kPi);
    oy += 0.05f * std::sin(f * 1.8f * kPi);
    oz += 0.025f;
    const float t = std::sin(f * kPi);
    const glm::quat idle = glm::quat(1.f, 0.f, 0.f, 0.f);
    const glm::quat punch =
        glm::angleAxis(glm::radians(-35.f * t), glm::vec3(1.f, 0.f, 0.f)) *
        glm::angleAxis(glm::radians(20.f * t), glm::vec3(0.f, 1.f, 0.f));
    swing = glm::mat4_cast(glm::slerp(idle, punch, t));
  }

  // Idle: local -Y в†’ camera forward (-Z). Shoulder sits below the frame
  // so the arm enters from the bottom edge (MC/Luanti FP framing). Small yaw so
  // left/right hands share nearly the same depth.
  // Held socket uses local -Z for "above palm" after this orient.
  const glm::quat orient =
      glm::angleAxis(glm::radians(88.f), glm::vec3(1.f, 0.f, 0.f)) *
      glm::angleAxis(glm::radians(mirrorX ? -6.f : 6.f),
                     glm::vec3(0.f, 1.f, 0.f));
  const float basex = (mirrorX ? -0.40f : 0.40f) + ox;
  const float basey = -0.78f + oy;
  const float basez = -0.30f + oz;
  glm::mat4 root =
      glm::translate(glm::mat4(1.f), glm::vec3(basex, basey, basez)) *
      glm::mat4_cast(orient) * swing;
  if (mirrorX)
  {
    root = root * glm::scale(glm::mat4(1.f), glm::vec3(-1.f, 1.f, 1.f));
  }
  return root;
}

void UFpViewmodelRenderer::DrawParts(UShaderProgram &program,
                                     const std::vector<Part> &parts,
                                     const glm::mat4 &mvpBase, GLuint skinAtlas,
                                     FpProceduralHeldAudit *audit)
{
  GLint skinW = 0;
  GLint skinH = 0;
  const bool haveSkin = skinAtlas != 0;
  if (haveSkin)
  {
    glBindTexture(GL_TEXTURE_2D, skinAtlas);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &skinW);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &skinH);
    EnsureArmSkinMesh(skinW, skinH);
  }

  for (const Part &p : parts)
  {
    const bool skinPart = p.useSkinAtlas && haveSkin && ArmSkinVao != 0;
    GLuint tex = MetalTex;
    GLuint vao = CubeVao;
    const char *textureRole = "metal_solid";
    if (skinPart)
    {
      tex = skinAtlas;
      vao = ArmSkinVao;
      textureRole = "skin_atlas";
    }
    else if (p.g > 140 && p.b < 140)
    {
      tex = SkinTex;
      textureRole = "skin_solid";
    }
    else if (p.b > 90 && p.r < 90)
    {
      tex = SleeveTex;
      textureRole = "sleeve_solid";
    }
    else if (p.r > 140 && p.g < 120)
    {
      tex = WoodTex;
      textureRole = "wood_solid";
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex != 0 ? tex : MetalTex);
    glBindVertexArray(vao);
    const glm::mat4 model =
        glm::translate(glm::mat4(1.f), glm::vec3(p.ox, p.oy, p.oz)) *
        glm::scale(glm::mat4(1.f), glm::vec3(p.sx, p.sy, p.sz));
    program.SetMat4("mvp_matrix", mvpBase * model);
    glDrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_INT, nullptr);
    if (audit)
    {
      if (++audit->IssuedParts == 1)
      {
        audit->PartOffset = {p.ox, p.oy, p.oz};
        audit->PartSize = {p.sx, p.sy, p.sz};
        audit->SelectorRgb = {p.r, p.g, p.b};
        audit->TextureRole = tex ? textureRole : "metal_solid";
        auto &draw = audit->Draw;
        draw.CatalogAtlas = tex ? tex : MetalTex;
        ObserveFpHeldCubeIssue(draw);
        draw.Unsupported |= !vao || vao != CubeVao || !draw.CatalogAtlas;
      }
      else
      {
        // Continue issuing all normal parts. Only the evidence row is bounded.
        audit->Draw.Overflow = true;
      }
    }
    if (ActiveAudit && p.useSkinAtlas)
      ActiveAudit->Arms.push_back(
          {DrawingLeftArm, "legacy_right_arm_atlas", tex, mvpBase * model, 0});
  }
  glBindVertexArray(0);
}

std::vector<UFpViewmodelRenderer::Part>
UFpViewmodelRenderer::ToolParts(const std::string &itemId,
                                const glm::vec3 &socket,
                                FpProceduralHeldAudit *audit) const
{
  std::vector<Part> parts;
  if (!Items || itemId.empty())
  {
    return parts;
  }
  const auto *def = Items->Get(itemId);
  if (def && !def->ModelPath.empty())
  {
    IUPlatformPaths *paths = IUPlatformPaths::TryGet();
    std::string jsonText;
    const bool sourceRead = paths && paths->ReadAssetText(def->ModelPath, jsonText);
    if (audit)
    {
      audit->ModelPath = def->ModelPath;
      audit->SourceRead = sourceRead;
    }
    if (sourceRead)
    {
      try
      {
        const nlohmann::json data = nlohmann::json::parse(jsonText);
        if (data.contains("parts") && data["parts"].is_array())
        {
          for (const auto &partJson : data["parts"])
          {
            const glm::vec3 off =
                ReadVec3(partJson.value("offset", nlohmann::json::array()),
                         glm::vec3(0.f));
            const glm::vec3 sz =
                ReadVec3(partJson.value("size", nlohmann::json::array()),
                         glm::vec3(0.2f));
            Part p;
            const glm::vec3 armOff = ToolJsonOffsetToArm(off) * kToolWieldScale;
            const glm::vec3 armSz = ToolJsonSizeToArm(sz) * kToolWieldScale;
            p.ox = socket.x + armOff.x;
            p.oy = socket.y + armOff.y;
            p.oz = socket.z + armOff.z;
            p.sx = std::max(0.04f, armSz.x);
            p.sy = std::max(0.04f, armSz.y);
            p.sz = std::max(0.04f, armSz.z);
            p.r = 185;
            p.g = 190;
            p.b = 200;
            if (itemId.find("wood") != std::string::npos)
            {
              p.r = 158;
              p.g = 107;
              p.b = 56;
            }
            else if (itemId.find("stone") != std::string::npos)
            {
              p.r = 140;
              p.g = 140;
              p.b = 132;
            }
            parts.push_back(p);
          }
        }
      }
      catch (...)
      {
      }
    }
  }
  if (audit)
    audit->ParsedPartCount = parts.size();
  if (parts.empty())
  {
    // Fallback rod: long axis along arm -Z (up from palm), not along the arm.
    const glm::vec3 armOff =
        ToolJsonOffsetToArm(glm::vec3(0.f, 0.18f, 0.f)) * kToolWieldScale;
    const glm::vec3 armSz =
        ToolJsonSizeToArm(glm::vec3(0.07f, 0.38f, 0.07f)) * kToolWieldScale;
    parts.push_back(Part{socket.x + armOff.x, socket.y + armOff.y,
                         socket.z + armOff.z, std::max(0.04f, armSz.x),
                         std::max(0.04f, armSz.y), std::max(0.04f, armSz.z),
                         185, 190, 200});
    if (audit)
      audit->FallbackRod = true;
  }
  return parts;
}

void UFpViewmodelRenderer::DrawHeld(const InventoryEntryRef *entry,
                                    const glm::vec3 &socket,
                                    const glm::mat4 &mvpBase, bool light_world_item)
{
  if (!entry || entry->empty || entry->Id.empty())
  {
    return;
  }
  if (entry->kind == InventoryEntryKind::Item && !entry->broken)
  {
    if (TryDrawGltfHeld(*entry, socket, mvpBase, light_world_item))
      return;
    auto *audit = ActiveAudit && !DrawingLeftArm ? ActiveAudit->Procedural : nullptr;
    if (audit && audit->Draw.Requested)
    {
      audit->Draw.Overflow = true;
      audit = nullptr;
    }
    const auto parts = ToolParts(entry->Id, socket, audit);
    const auto program = light_world_item ? GetWorldItemProgram() : Shader;
    if (audit)
    {
      audit->PartCount = parts.size();
      auto &draw = audit->Draw;
      draw.Requested = true;
      draw.Id = entry->Id;
      draw.Left = DrawingLeftArm;
      draw.WorldRequested = light_world_item;
      draw.WorldProgramReady = light_world_item && bool(program);
      draw.RequestedIntensity = DrawingItemLight;
      draw.ExpectedProgram = program ? program->GetProgramID() : 0;
      draw.UnlitProgram = Shader->GetProgramID();
      draw.RootMvp = mvpBase;
      draw.Socket = socket;
      draw.Unsupported = !program || parts.empty();
    }
    if (!program)
      return;
    if (light_world_item)
    {
      program->Use();
      program->SetInt("texture0", 0);
      program->SetFloat("uLightIntensity", DrawingItemLight);
    }
    DrawParts(*program, parts, mvpBase, 0, audit);
    if (light_world_item)
      Shader->Use();
    return;
  }
  if (entry->kind == InventoryEntryKind::Block)
  {
    DrawBlockCube(entry->Id, socket, mvpBase, light_world_item);
  }
}

glm::mat4 UFpViewmodelRenderer::PoseBowModel(const ItemRenderAsset &asset,
                                             const ItemVisualState &state,
                                             const glm::mat4 &modelWorld,
                                             const glm::mat4 &armWorld,
                                             const glm::vec3 &socket,
                                             const glm::vec3 &grip, float scale)
{
  if (DrawingLeftArm || !ItemHasSupportGrip(asset) || BowPoseWeight <= 0)
    return modelWorld;
  const auto palm = glm::vec3(armWorld * glm::vec4(socket, 1));
  const auto rest = glm::quat_cast(ItemAimRotation(modelWorld));
  const auto aim = glm::quat_cast(DrawingCameraFrame *
                                  ItemEulerMatrix(asset.Grip.FpAimEulerDeg));
  const auto posed = glm::translate(glm::mat4(1), palm) *
                     glm::mat4_cast(glm::slerp(rest, aim, BowPoseWeight)) *
                     glm::scale(glm::mat4(1), glm::vec3(scale)) *
                     glm::translate(glm::mat4(1), -grip);
  if (DrawingBowCharge > 0)
  {
    const auto transforms = ResolveItemNodeTransforms(asset, state);
    DrawingBowSupportPoint =
        glm::vec3(posed * transforms[asset.Grip.SupportGripIndex][3]);
    DrawingBowSupport = true;
  }
  return posed;
}

bool UFpViewmodelRenderer::TryDrawGltfHeld(const InventoryEntryRef &entry,
                                           const glm::vec3 &socket,
                                           const glm::mat4 &mvpBase, bool light_world_item)
{
  const auto &itemId = entry.Id;
  if (!Items || !Shader || itemId.empty())
  {
    return false;
  }
  const auto *def = Items->Get(itemId);
  IUPlatformPaths *paths = IUPlatformPaths::TryGet();
  if (!paths || !def)
  {
    return false;
  }

  const auto *inspection = FindItemInspectionSource(itemId);
  std::string gltfRel =
      inspection ? inspection->Path.generic_string() : def->ModelPath;
  auto extension = std::filesystem::path(gltfRel).extension().string();
  std::transform(extension.begin(), extension.end(), extension.begin(),
                 [](unsigned char c) { return char(std::tolower(c)); });
  const bool isGltf = extension == ".gltf" || extension == ".glb";
  if (!isGltf)
  {
    const std::filesystem::path sibling =
        std::filesystem::path("models/items") / itemId / "model.gltf";
    if (paths->AssetExists(sibling.generic_string()))
    {
      gltfRel = sibling.generic_string();
    }
    else
    {
      return false;
    }
  }
  else if (!inspection && !paths->AssetExists(gltfRel))
  {
    return false;
  }

  const std::filesystem::path absGltf = paths->AssetRoot() / gltfRel;
  const auto surface =
      inspection ? inspection->Asset
                 : FindItemSurfaceAsset(
                       absGltf, UItemDefinitionStorage::ContentRevision());

  std::shared_ptr<CreatureGltfMeshAsset> asset;
  if (!surface)
    asset = ViewmodelGltfAssets().Get(itemId, [&]()
    {
      return CreatureGltfLoader::LoadFromFile(absGltf.string());
    });
  if (!surface && (!asset || asset->primitives.empty()))
  {
    return false;
  }

  glm::vec3 minV(1e9f), maxV(-1e9f);
  if (asset)
    for (const GltfPrimitiveCpu &prim : asset->primitives)
    {
      const auto &posUv = prim.mesh.interleavedPosUv;
      for (size_t i = 0; i + 4 < posUv.size(); i += 5)
      {
        const glm::vec3 p(posUv[i], posUv[i + 1], posUv[i + 2]);
        minV = glm::min(minV, p);
        maxV = glm::max(maxV, p);
      }
    }
  if (!surface && minV.x > maxV.x)
  {
    return false;
  }
  if (surface)
  {
    // Wield fitting uses the default silhouette, cached during asset load.
    // Current bow/fill/use state is evaluated separately for the draw below.
    minV = surface->Low;
    maxV = surface->High;
  }
  const glm::vec3 center = (minV + maxV) * 0.5f;
  const glm::vec3 ext = maxV - minV;
  float fitExtent = std::max(ext.x, std::max(ext.y, ext.z));
  if (def->Visual.FitAxis == "x")
  {
    fitExtent = ext.x;
  }
  else if (def->Visual.FitAxis == "y")
  {
    fitExtent = ext.y;
  }
  else if (def->Visual.FitAxis == "z")
  {
    fitExtent = ext.z;
  }
  fitExtent = std::max(1e-5f, fitExtent);
  float poseOff[3];
  float poseEuler[3];
  std::string fitFromPose;
  ResolveWieldPose(*def, poseOff, poseEuler, fitFromPose);
  if (def->Visual.FitAxis == "longest" || def->Visual.FitAxis.empty())
  {
    if (fitFromPose == "x")
    {
      fitExtent = ext.x;
    }
    else if (fitFromPose == "y")
    {
      fitExtent = ext.y;
    }
    else if (fitFromPose == "z")
    {
      fitExtent = ext.z;
    }
    fitExtent = std::max(1e-5f, fitExtent);
  }
  // Legacy fit axes describe the old mesh orientation. Authored item assets
  // use their complete silhouette and an independent FP scale instead.
  if (surface)
    fitExtent = std::max(1e-5f, std::max(ext.x, std::max(ext.y, ext.z)));
  const float fitScale = kFpWieldTargetExtent / fitExtent;
  if (surface)
  {
    const auto angle = ResolveFpItemEuler(
        surface->Grip, {poseEuler[0], poseEuler[1], poseEuler[2]},
        DrawingLeftArm, DrawingUsePhase);
    for (int i = 0; i < 3; ++i)
      poseEuler[i] = angle[i];
  }
  const float wieldScale = DefaultWieldScale(*def) * def->Visual.FpScale *
                           (surface ? surface->Grip.FpScale : 1.f);
  const glm::vec3 visualOff(poseOff[0], poseOff[1], poseOff[2]);
  // kToolWieldLeanDeg is an arm-local bias applied in `orient` below.
  // poseEuler is the tool-local grip (family default or
  // visual.wield_euler_deg).
  const glm::mat4 visualRot =
      glm::rotate(glm::mat4(1.f), glm::radians(poseEuler[0]),
                  glm::vec3(1.f, 0.f, 0.f)) *
      glm::rotate(glm::mat4(1.f), glm::radians(poseEuler[1]),
                  glm::vec3(0.f, 1.f, 0.f)) *
      glm::rotate(glm::mat4(1.f), glm::radians(poseEuler[2]),
                  glm::vec3(0.f, 0.f, 1.f));

  // Same Y-up в†’ arm remap as parts; lean so blade sits above palm.
  const glm::mat4 orient =
      glm::rotate(glm::mat4(1.f), glm::radians(kToolWieldLeanDeg),
                  glm::vec3(1.f, 0.f, 0.f)) *
      glm::mat4(glm::vec4(1, 0, 0, 0), glm::vec4(0, 0, -1, 0),
                glm::vec4(0, 1, 0, 0), glm::vec4(0, 0, 0, 1));
  glm::vec3 gripCenter = center;
  if (surface)
  {
    if (DrawingLeftArm && surface->Grip.HasLeftGrip)
      gripCenter = surface->Grip.LeftGrip;
    else if (surface->Grip.HasRightGrip)
      gripCenter = surface->Grip.RightGrip;
  }
  const glm::vec3 gripOffset =
      (surface && (surface->Grip.HasRightGrip ||
                   (DrawingLeftArm && surface->Grip.HasLeftGrip)))
          ? glm::vec3(0)
          : visualOff;
  const glm::mat4 model =
      glm::translate(glm::mat4(1.f), socket) * orient * visualRot *
      glm::scale(glm::mat4(1.f),
                 glm::vec3(fitScale * kToolWieldScale * wieldScale)) *
      glm::translate(glm::mat4(1.f), -gripCenter + gripOffset);
  glm::mat4 mvp = mvpBase * model;

  if (surface)
  {
    ItemPresentationProfile profile;
    profile.CameraPosition = DrawingCameraPosition;
    profile.LightDirection = DrawingItemLightDirection;
    profile.LightIntensity = DrawingItemLight;
    profile.InspectionMode = DrawingInspectionMode;
    profile.Ambient = DrawingItemAmbient;
    const auto inputs = MakeItemVisualInputs(
        &entry, DrawingLeftArm ? 0.f : DrawingBowCharge,
        DrawingLeftArm ? 0.f : DrawingUsePhase, DrawingHasAmmo);
    const auto visualState = EvaluateItemVisualState(*surface, inputs);
    auto modelWorld = glm::inverse(DrawingViewProjection) * mvpBase * model;
    modelWorld =
        PoseBowModel(*surface, visualState, modelWorld,
                     glm::inverse(DrawingViewProjection) * mvpBase, socket,
                     gripCenter, fitScale * kToolWieldScale * wieldScale);
    mvp = DrawingViewProjection * modelWorld;
    auto *field = ActiveAudit && !DrawingLeftArm && !inspection
                      ? ActiveAudit->MainHandField
                      : nullptr;
    if (field)
    {
      ++field->MatchingRequests;
      field->ModelPath = absGltf;
      ActiveAudit->MainHandInstance = entry.instanceId;
    }
    SurfaceRenderer->Draw(surface, absGltf, DrawingViewProjection, modelWorld,
                          visualState, profile, nullptr, field);
    if (ActiveAudit)
    {
      FpItemDrawAudit record;
      record.Id = itemId;
      record.ModelWorld = modelWorld;
      record.Left = DrawingLeftArm;
      record.Inputs = inputs;
      record.GripClip = mvp * glm::vec4(gripCenter, 1);
      const auto transforms = ResolveItemNodeTransforms(*surface, visualState);
      for (const auto &p : surface->Primitives)
        if (ItemNodeVisible(*surface, visualState, p.Node))
        {
          ++record.VisiblePrimitives;
          const glm::mat4 clip = mvp * transforms[p.Node];
          for (size_t v = 0; v + 7 < p.Vertices.size(); v += 8)
          {
            const glm::vec4 projected =
                clip * glm::vec4(p.Vertices[v], p.Vertices[v + 1],
                                 p.Vertices[v + 2], 1.f);
            if (projected.w <= 1e-5f)
            {
              record.AllInFront = false;
              continue;
            }
            const glm::vec2 ndc = glm::vec2(projected) / projected.w;
            record.NdcLow = glm::min(record.NdcLow, ndc);
            record.NdcHigh = glm::max(record.NdcHigh, ndc);
          }
        }
      ActiveAudit->Items.push_back(std::move(record));
    }
    return true;
  }

  GLuint fallbackTex = MetalTex;
  if (itemId.find("wood") != std::string::npos)
  {
    fallbackTex = WoodTex != 0 ? WoodTex : MetalTex;
  }

  auto program = Shader;
  if (light_world_item)
  {
    program = GetWorldItemProgram();
    if (!program)
      return false;
  }
  struct RestoreArmProgram
  {
    UShaderProgram *Previous;
    ~RestoreArmProgram() { if (Previous) Previous->Use(); }
  } restore_program{light_world_item ? Shader.get() : nullptr};

  bool drew = false;
  for (const GltfPrimitiveCpu &prim : asset->primitives)
  {
    const auto &mesh = prim.mesh;
    if (mesh.interleavedPosUv.empty() || mesh.indices.empty())
    {
      continue;
    }
    GLuint tex =
        ItemGltfTextureCache::Instance().Get(absGltf, prim.textureStem);
    if (tex == 0)
    {
      tex = fallbackTex;
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex != 0 ? tex : fallbackTex);
    program->Use();
    program->SetInt("texture0", 0);
    if (light_world_item)
      program->SetFloat("uLightIntensity", DrawingItemLight);
    else
    {
      program->SetInt("uAnimFrame", 0);
      program->SetInt("uAnimFrameCount", 1);
    }
    program->SetMat4("mvp_matrix", mvp);
    if (!HeldScratch.Draw(mesh))
      continue;
    drew = true;
    if (ActiveAudit)
    {
      GLint active_program = 0, active_texture = 0;
      glGetIntegerv(GL_CURRENT_PROGRAM, &active_program);
      glGetIntegerv(GL_TEXTURE_BINDING_2D, &active_texture);
      ActiveAudit->LegacyItems.push_back({itemId, mvp, prim.GpuHash, mesh.indices.size(),
          static_cast<GLuint>(active_program), static_cast<GLuint>(active_texture),
          DrawingLeftArm, light_world_item});
    }
  }
  return drew;
}

const UTextureCube *
UFpViewmodelRenderer::ResolveBlockAtlas(const std::string &typeName) const
{
  if (!Blocks || !Textures || typeName.empty())
  {
    return nullptr;
  }
  const BlockDefinition *def = Blocks->GetByName(typeName);
  if (!def)
  {
    return nullptr;
  }
  const size_t typeId = Textures->GetTypeIdByName(def->Name);
  const auto &texMap = Textures->GetTextures();
  const auto it = texMap.find(typeId);
  if (it != texMap.end())
  {
    return &it->second;
  }
  for (const auto &kv : texMap)
  {
    if (kv.second.GetName() == def->Name)
    {
      return &kv.second;
    }
  }
  return nullptr;
}

GLuint UFpViewmodelRenderer::ResolvePlayerSkin(
    const std::string &speciesId,
    const ResolvedCreatureAppearance *appearance) const
{
  if (!CreatureTextures)
  {
    return 0;
  }
  return ResolveCreatureSpeciesTexture(*CreatureTextures, speciesId, "diffuse",
                                       "body", appearance);
}

namespace
{
void ObserveFpArmSkin(FpArmMaterialAudit &audit,
                      const UCreatureTextureStorage &textures,
                      const std::string &species,
                      const ResolvedCreatureAppearance *appearance)
{
  if (!audit.SkinTexture)
    return;
  if (appearance)
  {
    const auto mapped = appearance->skinTextureOverrides.find("diffuse");
    if (mapped != appearance->skinTextureOverrides.end() &&
        textures.GetTexture(mapped->second) == audit.SkinTexture)
      audit.SkinKey = mapped->second;
  }
  if (audit.SkinKey.empty())
  {
    for (const auto &key : {species + "/diffuse", species + "/body"})
    {
      if (textures.GetTexture(key) == audit.SkinTexture)
      {
        audit.SkinKey = key;
        break;
      }
    }
  }
  // Catalog names can be supplied by overlays. This path is the shipped
  // source candidate for the observed key, not a claim about uploaded bytes.
  const auto *paths = IUPlatformPaths::TryGet();
  if (paths && !audit.SkinKey.empty())
  {
    const bool is_skin = audit.SkinKey.compare(0, 5, "skin/") == 0;
    const std::filesystem::path key(is_skin ? audit.SkinKey.substr(5) : audit.SkinKey);
    audit.SkinSourceCandidatePath =
        (paths->AssetRoot() / (is_skin ? "models/skins" : "models/creatures") /
         key.parent_path() / "textures" / (key.filename().string() + ".png")).string();
  }
}

#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
void ObserveFpMaterialBinder(FpArmMaterialIssue &row, GLuint program, GLuint texture)
{
  row.PrimitiveMode = GL_TRIANGLES;
  row.IndexType = GL_UNSIGNED_INT;
  row.Program = program;
  row.Texture = texture;
  const auto getName = [](GLenum parameter) {
    GLint value = 0;
    glGetIntegerv(parameter, &value);
    return static_cast<GLuint>(value);
  };
  row.Vao = getName(GL_VERTEX_ARRAY_BINDING);
  row.ElementBuffer = getName(GL_ELEMENT_ARRAY_BUFFER_BINDING);
  const auto getAttribute = [](GLuint attribute, GLuint &buffer, int &type,
                               int &size, int &stride, uintptr_t &offset,
                               bool &enabled, bool &normalized, bool &integer) {
    GLint name = 0, flag = 0;
    glGetVertexAttribiv(attribute, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &name);
    buffer = static_cast<GLuint>(name);
    glGetVertexAttribiv(attribute, GL_VERTEX_ATTRIB_ARRAY_TYPE, &type);
    glGetVertexAttribiv(attribute, GL_VERTEX_ATTRIB_ARRAY_SIZE, &size);
    glGetVertexAttribiv(attribute, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &stride);
    glGetVertexAttribiv(attribute, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &flag);
    enabled = flag == GL_TRUE;
    glGetVertexAttribiv(attribute, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &flag);
    normalized = flag == GL_TRUE;
    glGetVertexAttribiv(attribute, GL_VERTEX_ATTRIB_ARRAY_INTEGER, &flag);
    integer = flag == GL_TRUE;
    void *pointer = nullptr;
    glGetVertexAttribPointerv(attribute, GL_VERTEX_ATTRIB_ARRAY_POINTER, &pointer);
    offset = reinterpret_cast<uintptr_t>(pointer);
  };
  getAttribute(0, row.PositionBuffer, row.PositionType, row.PositionSize,
               row.PositionStride, row.PositionOffset, row.PositionEnabled,
               row.PositionNormalized, row.PositionInteger);
  getAttribute(1, row.UvBuffer, row.UvType, row.UvSize, row.UvStride,
               row.UvOffset, row.UvEnabled, row.UvNormalized, row.UvInteger);

  if (row.Program)
  {
    GLint linked = 0;
    glGetProgramiv(row.Program, GL_LINK_STATUS, &linked);
    row.Linked = linked == GL_TRUE;
    if (row.Linked)
    {
      row.SamplerLocation = glGetUniformLocation(row.Program, "texture0");
      row.LightLocation = glGetUniformLocation(row.Program, "uLightIntensity");
      row.AnimFrameLocation = glGetUniformLocation(row.Program, "uAnimFrame");
      row.AnimFrameCountLocation = glGetUniformLocation(row.Program, "uAnimFrameCount");
      if (row.SamplerLocation >= 0)
        glGetUniformiv(row.Program, row.SamplerLocation, &row.SamplerValue);
      if (row.LightLocation >= 0)
        glGetUniformfv(row.Program, row.LightLocation, &row.LightIntensity);
      if (row.AnimFrameLocation >= 0)
        glGetUniformiv(row.Program, row.AnimFrameLocation, &row.AnimFrameValue);
      if (row.AnimFrameCountLocation >= 0)
        glGetUniformiv(row.Program, row.AnimFrameCountLocation, &row.AnimFrameCountValue);
    }
  }
  glGetIntegerv(GL_ACTIVE_TEXTURE, &row.ActiveTexture);
  glGetIntegerv(GL_SAMPLER_BINDING, &row.SamplerBinding);
  if (row.Texture)
  {
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &row.TextureWidth);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &row.TextureHeight);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &row.InternalFormat);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_RED_TYPE, &row.RedType);
    constexpr GLenum sizes[] = {GL_TEXTURE_RED_SIZE, GL_TEXTURE_GREEN_SIZE,
                                GL_TEXTURE_BLUE_SIZE, GL_TEXTURE_ALPHA_SIZE};
    for (size_t i = 0; i < row.ColorBits.size(); ++i)
      glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, sizes[i], &row.ColorBits[i]);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &row.MinFilter);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &row.MagFilter);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, &row.WrapS);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, &row.WrapT);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, &row.BaseLevel);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &row.MaxLevel);
  }
  row.DepthTest = glIsEnabled(GL_DEPTH_TEST) == GL_TRUE;
  row.Cull = glIsEnabled(GL_CULL_FACE) == GL_TRUE;
  row.Blend = glIsEnabled(GL_BLEND) == GL_TRUE;
  row.FramebufferSrgb = glIsEnabled(GL_FRAMEBUFFER_SRGB) == GL_TRUE;
  GLboolean depthWrite = GL_FALSE, colorWrite[4]{};
  glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWrite);
  glGetBooleanv(GL_COLOR_WRITEMASK, colorWrite);
  row.DepthWrite = depthWrite == GL_TRUE;
  for (size_t i = 0; i < row.ColorWrite.size(); ++i)
    row.ColorWrite[i] = colorWrite[i] == GL_TRUE;
  glGetIntegerv(GL_DEPTH_FUNC, &row.DepthFunc);
  glGetIntegerv(GL_BLEND_SRC_RGB, &row.BlendSrcRgb);
  glGetIntegerv(GL_BLEND_DST_RGB, &row.BlendDstRgb);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &row.BlendSrcAlpha);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &row.BlendDstAlpha);
  glGetIntegerv(GL_BLEND_EQUATION_RGB, &row.BlendEquationRgb);
  glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &row.BlendEquationAlpha);
}
#endif

void ObserveFpArmMaterialIssue(FpArmMaterialAudit &audit, size_t issueIndex,
                               const BoneSkeletonCubeMeshCpu &cube,
                               const FpToolArmIssue &arm)
{
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  if (audit.IssueCount == audit.Issues.size())
  {
    audit.Overflow = true;
    return;
  }
  auto &row = audit.Issues[audit.IssueCount++];
  row.ArmIssueIndex = issueIndex;
  if (cube.interleavedPosUv.size() != (row.SourceUv.size() / 2) * 5 ||
      cube.indices.size() != row.SourceIndices.size())
  {
    audit.Unsupported = true;
    return;
  }
  for (size_t vertex = 0; vertex < row.SourceUv.size() / 2; ++vertex)
  {
    row.SourceUv[2 * vertex] = cube.interleavedPosUv[5 * vertex + 3];
    row.SourceUv[2 * vertex + 1] = cube.interleavedPosUv[5 * vertex + 4];
  }
  std::copy(cube.indices.begin(), cube.indices.end(), row.SourceIndices.begin());
  ObserveFpMaterialBinder(row, arm.Program, arm.Texture);
#else
  (void)issueIndex;
  (void)cube;
  (void)arm;
  audit.Unsupported = true;
#endif
}

void ObserveFpHeldCubeIssue(FpHeldBlockAudit &audit)
{
  audit.Issued = true;
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  static_assert(sizeof(float) == 4 && sizeof(unsigned int) == 4);
  static_assert(sizeof(kFpCubeVertices) / sizeof(float) == 24 * 5);
  static_assert(sizeof(kFpCubeIndices) / sizeof(unsigned int) == 36);
  for (size_t vertex = 0; vertex < 24; ++vertex)
  {
    std::copy_n(kFpCubeVertices + vertex * 5, 3, audit.SourcePositions.begin() + vertex * 3);
    std::copy_n(kFpCubeVertices + vertex * 5 + 3, 2, audit.Binder.SourceUv.begin() + vertex * 2);
  }
  std::copy_n(kFpCubeIndices, audit.Binder.SourceIndices.size(), audit.Binder.SourceIndices.begin());
  audit.SourceMeshHash = 14695981039346656037ull;
  const auto hashBytes = [&audit](const void *source, size_t bytes) {
    const auto *data = static_cast<const unsigned char *>(source);
    for (size_t i = 0; i < bytes; ++i)
    {
      audit.SourceMeshHash ^= data[i];
      audit.SourceMeshHash *= 1099511628211ull;
    }
  };
  hashBytes(kFpCubeVertices, sizeof(kFpCubeVertices));
  hashBytes(kFpCubeIndices, sizeof(kFpCubeIndices));
  GLint program = 0, texture = 0;
  glGetIntegerv(GL_CURRENT_PROGRAM, &program);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
  ObserveFpMaterialBinder(audit.Binder, static_cast<GLuint>(program), static_cast<GLuint>(texture));
  if (audit.Binder.Linked)
    audit.MvpLocation = glGetUniformLocation(audit.Binder.Program, "mvp_matrix");
  if (audit.MvpLocation >= 0)
    glGetUniformfv(audit.Binder.Program, audit.MvpLocation, &audit.BoundMvp[0][0]);
#else
  audit.Unsupported = true;
#endif
}
} // namespace

std::shared_ptr<UShaderProgram> UFpViewmodelRenderer::GetWorldItemProgram() const
{
  auto program = ShaderManager->GetShader("fp_legacy_item");
  if (!program)
    program = ShaderManager->CreateShader("fp_legacy_item", "shaders/vshader.glsl",
                                          "shaders/fshader_fp_legacy_item.glsl");
  return program && program->IsValid() ? program : nullptr;
}

void UFpViewmodelRenderer::PrepareArmSource(
    const CreatureDefinition *definition,
    const ResolvedCreatureAppearance *appearance)
{
  if (!definition || ParseCreatureVisualBackend(definition->visual.backend) !=
                         CreatureVisualBackend::BoneSkeleton)
  {
    ArmSource.reset();
    HasArmPalm[0] = HasArmPalm[1] = false;
    ArmRequestSeen = false;
    return;
  }
  const auto &spec = definition->visual.boneSkeleton;
  auto &cache = CreatureBoneSkeletonCache::Instance();
  const auto revision = cache.GetRevision();
  static const std::string defaultFile = "geometry.geo.json";
  const auto &file = appearance && !appearance->geometryFileOverride.empty()
                         ? appearance->geometryFileOverride
                     : spec.geometryFile.empty() ? defaultFile
                                                 : spec.geometryFile;
  if (ArmRequestSeen && ArmRevision == revision &&
      ArmSpecies == definition->Id && ArmFile == file &&
      ArmGeometry == spec.geometryId &&
      ArmDirectory == definition->visual.sourceDirectory)
    return;
  ArmRequestSeen = true;
  ArmRevision = revision;
  ArmSpecies = definition->Id;
  ArmFile = file;
  ArmGeometry = spec.geometryId;
  ArmDirectory = definition->visual.sourceDirectory;
  ArmSource = cache.Load(ArmSpecies, ArmFile, ArmGeometry, ArmDirectory);
  for (int side = 0; side < 2; ++side)
  {
    HasArmPalm[side] = false;
    ArmIndices[side] = static_cast<size_t>(-1);
    ArmSegments[side].clear();
    if (!ArmSource)
      continue;
    const auto found =
        ArmSource->geometry.boneIndexByName.find(side ? "leftArm" : "rightArm");
    if (found == ArmSource->geometry.boneIndexByName.end())
      continue;
    const auto index = found->second;
    glm::vec3 low(std::numeric_limits<float>::max()),
        high(std::numeric_limits<float>::lowest());
    BoneSkeletonHierarchy hierarchy(ArmSource->geometry);
    BoneSkeletonPose rest;
    const auto shoulderInverse =
        glm::inverse(hierarchy.ComputeBoneMatrix(index, rest));
    for (size_t i = 0; i < ArmSource->boneMeshes.size(); ++i)
    {
      size_t ancestor = i;
      for (size_t depth = 0; depth < ArmSource->geometry.bones.size(); ++depth)
      {
        if (ancestor == index)
        {
          ArmSegments[side].push_back(
              {i, shoulderInverse * hierarchy.ComputeBoneMatrix(i, rest)});
          break;
        }
        const auto parent = ArmSource->geometry.boneIndexByName.find(
            ArmSource->geometry.bones[ancestor].parent);
        if (parent == ArmSource->geometry.boneIndexByName.end())
          break;
        ancestor = parent->second;
      }
    }
    bool any = false;
    for (const auto &[segment, transform] : ArmSegments[side])
      for (const auto &cube : ArmSource->boneMeshes[segment].cubes)
        for (size_t v = 0; v + 4 < cube.interleavedPosUv.size(); v += 5)
        {
          const auto &values = cube.interleavedPosUv;
          const glm::vec3 p(
              transform * cube.restLocalMatrix *
              glm::vec4(values[v], values[v + 1], values[v + 2], 1.f));
          low = glm::min(low, p);
          high = glm::max(high, p);
          any = true;
        }
    if (!any || high.y - low.y < 1e-5f)
      continue;
    // Retarget the authored arm's shoulder-to-palm extent into FP space.
    // Uniform scale preserves the skeleton's thin arm and cube proportions;
    // positions/UV/indices and per-cube rest transforms remain source data.
    ArmScales[side] = .63f / (high.y - low.y);
    const glm::vec3 shoulder((low.x + high.x) * .5f, high.y,
                             (low.z + high.z) * .5f);
    ArmFits[side] = glm::scale(glm::mat4(1.f), glm::vec3(ArmScales[side])) *
                    glm::translate(glm::mat4(1.f), -shoulder);
    ArmIndices[side] = index;
    glm::vec3 palmLow, palmHigh;
    const std::string itemBone = side ? "leftItem" : "rightItem";
    if (ResolveCreatureAttachmentBounds(*ArmSource, hierarchy, itemBone,
                                        palmLow, palmHigh))
    {
      const auto found = ArmSource->geometry.boneIndexByName.find(itemBone);
      const auto intoArm =
          glm::inverse(hierarchy.ComputeBoneMatrix(index, rest)) *
          hierarchy.ComputeBoneMatrix(found->second, rest);
      auto point =
          glm::vec3(ArmFits[side] * intoArm *
                    glm::vec4(CreaturePalmGripPosition(palmLow, palmHigh), 1));
      if (side)
        point.x = -point.x;
      ArmPalms[side] = point;
      HasArmPalm[side] = true;
    }
  }
}
glm::vec3 UFpViewmodelRenderer::HandSocket(bool left) const
{
  const auto side = left ? 1 : 0;
  return HasArmPalm[side] ? ArmPalms[side]
                          : (left ? kHandSocketL : kHandSocketR);
}

bool UFpViewmodelRenderer::TryDrawAuthoredArm(UShaderProgram &armProgram,
                                              const glm::mat4 &mvpBase,
                                              bool leftHand, GLuint skinAtlas)
{
  const int side = leftHand ? 1 : 0;
  const auto index = ArmIndices[side];
  if (!ArmSource || !skinAtlas || index >= ArmSource->boneMeshes.size())
    return false;
  // The left source mesh already has its own authored UV/mirror policy.
  // Cancel the generic right-hand reflection only for this left arm. Held
  // items retain the established root, wield orientation and animation.
  const glm::mat4 root =
      leftHand ? mvpBase * glm::scale(glm::mat4(1.f), glm::vec3(-1.f, 1.f, 1.f))
               : mvpBase;
  bool drew = false;
  for (const auto &[segment, transform] : ArmSegments[side])
  {
    const auto &bone = ArmSource->boneMeshes[segment];
    for (size_t cubeIndex = 0; cubeIndex < bone.cubes.size(); ++cubeIndex)
    {
      const auto &cube = bone.cubes[cubeIndex];
      if (cube.interleavedPosUv.empty() || cube.indices.empty())
        continue;
      const GLuint vao =
          CreatureMeshGpuCache::Instance().GetOrCreateSkeletalMeshVao(cube);
      if (!vao)
        continue;
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, skinAtlas);
      glBindVertexArray(vao);
      const glm::mat4 mvp =
          root * ArmFits[side] * transform * cube.restLocalMatrix;
      armProgram.SetMat4("mvp_matrix", mvp);
      glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(cube.indices.size()),
                     GL_UNSIGNED_INT, nullptr);
      if (ActiveAudit)
      {
        uint64_t hash = 14695981039346656037ull;
        const auto *data = reinterpret_cast<const unsigned char *>(
            cube.interleavedPosUv.data());
        for (size_t i = 0; i < cube.interleavedPosUv.size() * sizeof(float);
             ++i)
        {
          hash ^= data[i];
          hash *= 1099511628211ull;
        }
        GLint buffer = 0;
        glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &buffer);
        FpArmDrawAudit record{leftHand,
                              "bone/" + bone.boneName,
                              skinAtlas, mvp, hash};
        record.VertexBuffer = static_cast<GLuint>(buffer);
        record.VertexFloatCount = cube.interleavedPosUv.size();
        record.SourceScale = ArmScales[side];
        record.RootMvp = mvpBase;
        GLint program = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        record.ProgramActive = program != 0;
        record.PalmLocal = HandSocket(leftHand);
        ActiveAudit->Arms.push_back(std::move(record));
        if (auto *occlusion = ActiveAudit->ToolOcclusion)
        {
          auto &issue = occlusion->Arms.emplace_back();
          issue.Bone = bone.boneName;
          issue.Cube = cubeIndex;
          issue.Indices = cube.indices.size();
          issue.MeshHash = hash;
          issue.Program = static_cast<GLuint>(program);
          GLint texture = 0;
          glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
          issue.Texture = static_cast<GLuint>(texture);
          issue.Left = leftHand;
          if (issue.Program)
            issue.MvpLocation = glGetUniformLocation(issue.Program, "mvp_matrix");
          if (issue.MvpLocation >= 0)
            glGetUniformfv(issue.Program, issue.MvpLocation, &issue.BoundMvp[0][0]);
          if (!leftHand && occlusion->ArmMaterial)
            ObserveFpArmMaterialIssue(*occlusion->ArmMaterial,
                                     occlusion->Arms.size() - 1, cube, issue);
        }
      }
      drew = true;
    }
  }
  glBindVertexArray(0);
  return drew;
}

void UFpViewmodelRenderer::DrawBlockCube(const std::string &typeName,
                                         const glm::vec3 &socket,
                                         const glm::mat4 &mvpBase,
                                         bool light_world_item)
{
  auto *audit = ActiveAudit && !DrawingLeftArm ? ActiveAudit->HeldBlock : nullptr;
  if (audit)
  {
    if (audit->Requested)
    {
      audit->Overflow = true;
      audit = nullptr;
    }
    else
    {
      audit->Requested = true;
      audit->Id = typeName;
      audit->Left = DrawingLeftArm;
      audit->WorldRequested = light_world_item;
      audit->RequestedIntensity = DrawingItemLight;
      audit->UnlitProgram = Shader ? Shader->GetProgramID() : 0;
      audit->RootMvp = mvpBase;
      audit->Socket = socket;
    }
  }
  const auto *cube = ResolveBlockAtlas(typeName);
  const GLuint atlas = cube ? cube->GetTexture() : 0;
  if (!atlas || !CubeVao || !Shader)
  {
    if (audit)
      audit->Unsupported = true;
    return;
  }
  const auto program = light_world_item ? GetWorldItemProgram() : Shader;
  if (audit)
  {
    audit->AtlasName = cube->GetName();
    audit->CatalogAtlas = atlas;
    audit->WorldProgramReady = light_world_item && bool(program);
    audit->ExpectedProgram = program ? program->GetProgramID() : 0;
  }
  if (!program)
  {
    if (audit)
      audit->Unsupported = true;
    return;
  }
  if (light_world_item)
  {
    program->Use();
    program->SetInt("texture0", 0);
    program->SetFloat("uLightIntensity", DrawingItemLight);
  }
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, atlas);
  glBindVertexArray(CubeVao);
  const float s = 0.22f;
  const glm::mat4 tilt =
      glm::rotate(glm::mat4(1.f), glm::radians(-18.f),
                  glm::vec3(1.f, 0.f, 0.f)) *
      glm::rotate(glm::mat4(1.f), glm::radians(28.f), glm::vec3(0.f, 1.f, 0.f));
  const glm::mat4 model = glm::translate(glm::mat4(1.f), socket) * tilt *
                          glm::scale(glm::mat4(1.f), glm::vec3(s, s, s));
  program->SetMat4("mvp_matrix", mvpBase * model);
  glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(sizeof(kFpCubeIndices) / sizeof(unsigned int)),
                 GL_UNSIGNED_INT, nullptr);
  if (audit)
    ObserveFpHeldCubeIssue(*audit);
  glBindVertexArray(0);
  if (light_world_item)
    Shader->Use();
}

// Keep the authored arm length/scale while placing its grip at the payload's
// projected contact. World and viewmodel FOVs can differ, hence the NDC
// handoff.
static glm::mat4 AlignCarryPalm(const glm::mat4 &root, const glm::mat4 &pv,
                                const glm::vec3 &socket,
                                const glm::vec2 &contact)
{
  const glm::vec4 palm = root * glm::vec4(socket, 1.f);
  const glm::vec4 clip = pv * palm;
  if (std::abs(clip.w) < .0001f)
    return root;
  glm::vec4 target =
      glm::inverse(pv) * glm::vec4(contact, clip.z / clip.w, 1.f);
  if (std::abs(target.w) < .0001f)
    return root;
  const glm::vec3 delta = glm::vec3(target) / target.w - glm::vec3(palm);
  return glm::translate(glm::mat4(1.f), delta) * root;
}

void UFpViewmodelRenderer::DrawWorldOverlay(const FpViewmodelDrawParams &params)
{
  if (!Shader || params.FramebufferW <= 0 || params.FramebufferH <= 0)
  {
    return;
  }
  const auto revision = UItemDefinitionStorage::ContentRevision();
  if (revision != SurfaceRevision)
  {
    if (SurfaceRenderer)
      SurfaceRenderer->Clear();
    SurfaceRevision = revision;
  }
  if (params.Active && !params.Active->empty &&
      params.Active->kind == InventoryEntryKind::Item)
  {
    SetActiveItemHint(params.Active->Id);
  }
  else if (params.Active && !params.Active->empty &&
           params.Active->kind == InventoryEntryKind::Block)
  {
    SetActiveItemHint({});
  }
  UGlStateScope glState(kGlMaskFpViewmodel3D);
  struct AuditScope
  {
    FpViewmodelDrawAudit *&Slot;
    FpViewmodelDrawAudit *Previous;
    ~AuditScope() { Slot = Previous; }
  } auditScope{ActiveAudit, ActiveAudit};
  const auto *heldDefinition =
      Items && params.Active && !params.Active->empty &&
              !params.Active->broken &&
              params.Active->kind == InventoryEntryKind::Item
          ? Items->Get(params.Active->Id)
          : nullptr;
  const bool bowEquipped = params.CarryHands == 0 && heldDefinition &&
                           heldDefinition->Ranged.Enabled;
  auto bowKey = bowEquipped ? params.Active->Id + ":" +
                                  std::to_string(params.Active->instanceId)
                            : std::string();
  if (bowEquipped)
    bowKey += ":" + std::to_string(params.ActorId) + ":" +
              std::to_string(params.WorldGeneration);
  if (bowKey != BowPoseKey)
  {
    BowPoseKey = bowKey;
    BowPoseInitialized = false;
    HasBowSupport = false;
    BowPoseWeight = 0;
  }
  DrawingBowCharge = bowEquipped ? std::clamp(params.BowCharge, 0.f, 1.f) : 0.f;
  const float bowTarget = DrawingBowCharge > 0 ? 1.f : 0.f;
  if (!bowEquipped)
    BowPoseWeight = 0;
  else if (!BowPoseInitialized)
    BowPoseWeight = bowTarget;
  else if (!BowPoseAdvanced)
    BowPoseWeight =
        glm::mix(BowPoseWeight, bowTarget, 1.f - std::exp(-FrameDt / .05f));
  if (std::abs(BowPoseWeight - bowTarget) < .0001f)
    BowPoseWeight = bowTarget;
  BowPoseInitialized = true;
  BowPoseAdvanced = true;
  DrawingBowSupport = false;
  DrawingAuthoredBow = false;
  if (bowEquipped && BowPoseWeight > 0)
  {
    const auto *inspection = FindItemInspectionSource(params.Active->Id);
    auto *paths = IUPlatformPaths::TryGet();
    const auto asset =
        inspection ? inspection->Asset
        : paths    ? FindItemSurfaceAsset(
                         paths->AssetRoot() / heldDefinition->ModelPath, revision)
                   : nullptr;
    DrawingAuthoredBow = asset && ItemHasSupportGrip(*asset);
  }
  DrawingUsePhase = params.ItemUsePhase;
  DrawingUseHeld = params.ItemUseHeld;
  DrawingItemLight = params.ItemLightIntensity;
  DrawingInspectionMode = params.ItemInspectionMode;
  DrawingItemAmbient = params.ItemAmbient;
  DrawingHasAmmo = params.HasAmmo;
  DrawingItemLightDirection = params.ItemLightDirection;
  ActiveAudit = params.Audit;
  if (ActiveAudit)
  {
    auto *mainHandField = ActiveAudit->MainHandField;
    auto *toolOcclusion = ActiveAudit->ToolOcclusion;
    auto *heldBlock = ActiveAudit->HeldBlock;
    auto *procedural = ActiveAudit->Procedural;
    *ActiveAudit = {};
    ActiveAudit->MainHandField = mainHandField;
    ActiveAudit->ToolOcclusion = toolOcclusion;
    ActiveAudit->HeldBlock = heldBlock;
    ActiveAudit->Procedural = procedural;
    if (heldBlock)
      *heldBlock = {};
    if (procedural)
      *procedural = {};
  }
  glBindFramebuffer(GL_FRAMEBUFFER, params.TargetFramebuffer);
  glViewport(0, 0, params.FramebufferW, params.FramebufferH);
  glClear(GL_DEPTH_BUFFER_BIT);
  glEnable(GL_DEPTH_TEST);
  glDepthMask(GL_TRUE);
  glDepthFunc(GL_LESS);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  const float aspect = static_cast<float>(params.FramebufferW) /
                       static_cast<float>(params.FramebufferH);
  const glm::mat4 projection =
      glm::perspective(glm::radians(kFovDeg), aspect, kNear, kFar);
  const glm::mat4 view = glm::lookAt(kEye, kTarget, glm::vec3(0.f, 1.f, 0.f));
  const glm::mat4 pv = projection * view;
  DrawingViewProjection = pv;
  DrawingCameraPosition = glm::vec3(glm::inverse(view)[3]);
  DrawingCameraFrame = ItemAimRotation(glm::inverse(view));
  if (ActiveAudit)
    ActiveAudit->ViewForward = -glm::vec3(DrawingCameraFrame[2]);
  const GLuint skinAtlas =
      ResolvePlayerSkin(params.SpeciesId, params.Appearance.get());
  if (ActiveAudit)
    ActiveAudit->SkinTexture = skinAtlas;
  PrepareArmSource(params.Definition, params.Appearance.get());
  const auto socketR = HandSocket(false), socketL = HandSocket(true);
  auto *toolOcclusion = ActiveAudit ? ActiveAudit->ToolOcclusion : nullptr;
  const auto armProgram = params.LightWorldArms ? GetWorldItemProgram() : Shader;
  if (toolOcclusion)
  {
    auto &witness = *toolOcclusion;
    witness.Species = ArmSpecies;
    witness.ArmDirectory = ArmDirectory;
    witness.ArmFile = ArmFile;
    witness.Geometry = ArmSource ? ArmSource->geometry.identifier : std::string{};
    witness.Appearance = params.Appearance ? params.Appearance->appearanceKey : std::string{};
    witness.Backend = params.Definition ? params.Definition->visual.backend : std::string{};
    witness.WieldOffset = {Motion.WieldOffsetX, Motion.WieldOffsetY};
    witness.Bob = {BobX, BobY};
    witness.BobPhase = Motion.BobPhase;
    witness.Animation = Motion.Anim.T;
    witness.Dig = Motion.DigAnim;
    witness.UsePhase = DrawingUsePhase;
    witness.BowCharge = DrawingBowCharge;
    witness.BowWeight = BowPoseWeight;
    witness.ThrowCharge = params.ThrowCharge;
    witness.CarryHands = params.CarryHands;
    witness.HasAnimation = Motion.Anim.HaveSnapshot;
    witness.UseHeld = DrawingUseHeld;
    witness.OffhandActive = params.Offhand && !params.Offhand->empty;
    witness.AuthoredBow = DrawingAuthoredBow;
    witness.HasArmSource = ArmSource != nullptr;
    if (auto *material = witness.ArmMaterial)
    {
      *material = {};
      material->WorldRequested = params.LightWorldArms;
      material->WorldProgramReady = params.LightWorldArms && bool(armProgram);
      material->ExpectedProgram = armProgram ? armProgram->GetProgramID() : 0;
      material->UnlitProgram = Shader->GetProgramID();
      material->SkinTexture = skinAtlas;
      material->RequestedIntensity = params.ItemLightIntensity;
      if (CreatureTextures)
        ObserveFpArmSkin(*material, *CreatureTextures, params.SpeciesId,
                         params.Appearance.get());
    }
  }

  Shader->Use();
  Shader->SetInt("texture0", 0);
  Shader->SetInt("uAnimFrame", 0);
  Shader->SetInt("uAnimFrameCount", 1);
  const auto drawArm = [&](const glm::mat4 &mvp, bool left) {
    // If preparing the gameplay program failed, only the arm is deferred.
    // The ordinary held-item path can still run and the next frame can retry.
    if (!armProgram)
      return;
    armProgram->Use();
    if (params.LightWorldArms)
    {
      armProgram->SetInt("texture0", 0);
      armProgram->SetFloat("uLightIntensity", params.ItemLightIntensity);
    }
    if (!TryDrawAuthoredArm(*armProgram, mvp, left, skinAtlas))
      DrawParts(*armProgram, left ? ArmPartsLeft() : ArmPartsRight(), mvp, skinAtlas);
    Shader->Use();
  };

  glm::mat4 rootR = BuildRootMatrix(false);
  auto handProfile = [&](const glm::mat4 &root, const glm::vec3 &socket,
                         const InventoryEntryRef *entry, bool left)
  {
    if (!entry || entry->empty || entry->broken ||
        entry->kind != InventoryEntryKind::Item || !Items)
      return root;
    const auto *definition = Items->Get(entry->Id);
    auto *paths = IUPlatformPaths::TryGet();
    if (!definition || !paths ||
        std::filesystem::path(definition->ModelPath).extension() != ".gltf")
      return root;
    const auto *inspection = FindItemInspectionSource(entry->Id);
    const auto asset =
        inspection ? inspection->Asset
                   : FindItemSurfaceAsset(
                         paths->AssetRoot() / definition->ModelPath, revision);
    if (!asset)
      return root;
    return ApplyItemHandProfile(root, socket, asset->Grip, left,
                                DrawingUsePhase);
  };
  rootR = handProfile(rootR, socketR, params.Active, false);
  if (params.CarryHands > 0)
    rootR = glm::translate(glm::mat4(1),
                           glm::vec3(-.12f, .28f + params.ThrowCharge * .12f,
                                     -.10f + params.ThrowCharge * .08f)) *
            rootR;
  if (BowPoseWeight > 0)
  {
    rootR = glm::translate(rootR, glm::vec3(-.1f, .08f, 0) * BowPoseWeight);
    if (DrawingAuthoredBow)
    {
      // Keep the bow arm outside the string's return path. Rotating around
      // its palm preserves the grip and avoids driving the drawing hand
      // through a forearm parallel to the arrow.
      const auto palm = glm::vec3(rootR * glm::vec4(socketR, 1));
      rootR = glm::translate(glm::mat4(1), palm) *
              glm::rotate(glm::mat4(1), glm::radians(35.f * BowPoseWeight),
                          glm::vec3(0, 1, 0)) *
              glm::translate(glm::mat4(1), -palm) * rootR;
    }
  }
  if (params.CarryHands > 0 && params.HasCarryContacts)
    rootR = AlignCarryPalm(rootR, pv, socketR, params.CarryRightNdc);
  DrawingLeftArm = false;
  drawArm(pv * rootR, false);
  if (toolOcclusion && toolOcclusion->RecordDepth)
    toolOcclusion->RecordDepth(toolOcclusion->DepthOwner, FpToolDepthStage::RightArm);
  DrawHeld(params.Active, socketR, pv * rootR, params.LightLegacyWorldItem);
  if (DrawingBowSupport)
  {
    BowSupportPoint = DrawingBowSupportPoint;
    HasBowSupport = true;
  }

  glm::mat4 rootL = BuildRootMatrix(true);
  rootL = handProfile(rootL, socketL, params.Offhand, true);
  if (BowPoseWeight > 0 && !DrawingAuthoredBow)
    rootL = glm::translate(rootL, glm::vec3(.10f, .10f, -.18f) * BowPoseWeight);
  if (params.CarryHands == 2)
    rootL = glm::translate(glm::mat4(1),
                           glm::vec3(.12f, .28f + params.ThrowCharge * .12f,
                                     -.10f + params.ThrowCharge * .08f)) *
            rootL;
  if (BowPoseWeight > 0 && HasBowSupport && params.CarryHands == 0)
  {
    const auto palm = glm::vec3(rootL * glm::vec4(socketL, 1));
    const auto target = glm::mix(palm, BowSupportPoint, BowPoseWeight);
    const auto shoulder = glm::vec3(rootL[3]);
    const auto turn =
        glm::mat4_cast(ItemTurnBetween(palm - shoulder, target - shoulder));
    rootL = glm::translate(glm::mat4(1), shoulder) * turn *
            glm::translate(glm::mat4(1), -shoulder) * rootL;
    rootL = glm::translate(glm::mat4(1),
                           target - glm::vec3(rootL * glm::vec4(socketL, 1))) *
            rootL;
    if (ActiveAudit)
    {
      ActiveAudit->BowSupport = true;
      ActiveAudit->BowPoseWeight = BowPoseWeight;
      ActiveAudit->BowSupportTarget = BowSupportPoint;
      ActiveAudit->BowSupportPalm = glm::vec3(rootL * glm::vec4(socketL, 1));
    }
  }
  if (params.CarryHands == 2 && params.HasCarryContacts)
    rootL = AlignCarryPalm(rootL, pv, socketL, params.CarryLeftNdc);
  DrawingLeftArm = true;
  // A typed right-hand item can unbind its program before the left arm.
  Shader->Use();
  drawArm(pv * rootL, true);
  if (BowPoseWeight <= .001f)
    DrawHeld(params.Offhand, socketL, pv * rootL, params.LightLegacyWorldItem);

  if (toolOcclusion && toolOcclusion->RecordDepth)
    toolOcclusion->RecordDepth(toolOcclusion->DepthOwner, FpToolDepthStage::FullViewmodel);
  Shader->Unuse();
}

} // namespace cutum
