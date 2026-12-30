#include "Render/Engine/LegacyHudPass.h"

#include "Creatures/Core/Creature.h"
#include "Creatures/Player/User.h"
#include "Render/Camera/Camera.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#include "Render/Engine/TextRenderer.h"
#include "Render/Pipeline/GlStateMask.h"
#include "Render/Pipeline/GlStateScope.h"
#include "Render/Pipeline/GlVertexBufferScope.h"
#include "Render/Textures/TextureCube.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Interfaces/IUWorldRenderReadModel.h"
#include "World/Math/GridMath.h"
#include "World/Physics/LiquidDebugTrace.h"
#include "WorldGen/Sampling/BiomeRegistry.h"
#include "WorldGen/Sampling/BiomeSampler.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace cutum
{
namespace
{

struct OverlaySection
{
  const char *Title{nullptr};
  std::vector<std::string> Lines;
};

size_t OverlaySectionLineCount(const OverlaySection &section)
{
  return section.Lines.empty() ? 0 : 1 + section.Lines.size();
}

void AppendOverlaySection(std::vector<std::string> &out,
                          const OverlaySection &section)
{
  if (section.Lines.empty())
  {
    return;
  }
  out.emplace_back(section.Title);
  out.insert(out.end(), section.Lines.begin(), section.Lines.end());
}

size_t CountOverlayLines(const std::vector<OverlaySection> &sections)
{
  size_t total = 0;
  for (const OverlaySection &section : sections)
  {
    total += OverlaySectionLineCount(section);
  }
  return total;
}

OverlaySection BuildStreamingSection(const WorldMovementDiagnostics &md)
{
  OverlaySection streaming{"Streaming:", {}};
  streaming.Lines.push_back(
      "Flat: " + std::to_string(md.flatRebuildMs).substr(0, 5) + " ms" +
      " Greedy: " + std::to_string(md.greedyCacheEntries) +
      " Dirty: " + std::to_string(md.dirtyChunksPending) +
      " MeshAsync: " + std::to_string(md.asyncMeshInFlight) +
      " GenQ: " + std::to_string(md.genQueuePending) + "/" +
      std::to_string(md.genInFlight));
  streaming.Lines.push_back(
      "Populate: " + std::to_string(md.populateMsLast).substr(0, 5) + " ms" +
      " ema " + std::to_string(md.populateMsEma).substr(0, 5) + " (t " +
      std::to_string(md.populateTerrainMs).substr(0, 4) + " c " +
      std::to_string(md.populateCarveMs).substr(0, 4) + " p " +
      std::to_string(md.populatePostMs).substr(0, 4) + ")");
  streaming.Lines.push_back(
      "Relight: bg=" + std::to_string(md.pendingBgRelights) +
      " inflight=" + std::to_string(md.asyncRelightInflight) +
      " late=" + std::to_string(md.relightDiscardedLate));
  streaming.Lines.push_back(
      "rebuilt: " + std::to_string(md.meshRebuildsThisFrame) +
      " hitch: " + (md.hitchDetected ? "yes" : "no"));
  if (md.streamingGenMs > 0.01 || md.meshRebuildMs > 0.01 ||
      md.streamingIoMs > 0.01)
  {
    streaming.Lines.push_back(
        "Gen: " + std::to_string(md.streamingGenMs).substr(0, 5) + " ms" +
        " Mesh: " + std::to_string(md.meshRebuildMs).substr(0, 5) + " ms" +
        " IO: " + std::to_string(md.streamingIoMs).substr(0, 5) + " ms");
  }
  return streaming;
}

OverlaySection BuildPhysicsSection(const IUWorldRenderReadModel &world,
                                   const WorldMovementDiagnostics &md)
{
  OverlaySection physics{"Physics:", {}};
  const bool collisionReady =
      md.feetChunkLoaded && !md.feetInUnloadList && !md.fallThroughSuspected;
  physics.Lines.push_back(
      std::string("Phys: ") + cutum::ToString(world.GetPhysicsProfile()) +
      " CollReady: " + (collisionReady ? "yes" : "no"));
  physics.Lines.push_back(
      "BlockQ: " + std::to_string(md.physicsBlockQueueDepth) +
      " LiqQ: " + std::to_string(md.physicsLiquidQueueDepth) +
      " Purged: " + std::to_string(md.physicsPurgedUpdates));
  physics.Lines.push_back(
      "RemeshQ: " + std::to_string(md.physicsVisualRemeshBacklog) +
      " CollQ: " + std::to_string(md.physicsCollisionRebuildBacklog));
  physics.Lines.push_back(
      "BP rej: " + std::to_string(md.physicsCollisionBroadphaseRejects) +
      " fb: " + std::to_string(md.physicsCollisionBroadphaseFallbacks) +
      " wait: " +
      std::to_string(md.physicsCollisionReadyWaitMs).substr(0, 6) + "ms");
  if (world.GetPhysicsFeatureFlags().LiquidDebugTrace)
  {
    std::vector<cutum::LiquidDebugEntry> liquidTrace;
    cutum::ULiquidDebugTrace::Instance().CopyRecent(liquidTrace);
    const size_t start = liquidTrace.size() > 3 ? liquidTrace.size() - 3 : 0;
    for (size_t i = start; i < liquidTrace.size(); ++i)
    {
      const cutum::LiquidDebugEntry &entry = liquidTrace[i];
      physics.Lines.push_back(
          "Liq " + std::string(entry.Reason) + " (" +
          std::to_string(entry.From.x) + "," + std::to_string(entry.From.y) +
          "," + std::to_string(entry.From.z) + ")->(" +
          std::to_string(entry.To.x) + "," + std::to_string(entry.To.y) +
          "," + std::to_string(entry.To.z) + ")");
    }
  }
  return physics;
}

OverlaySection BuildWorldSection(const IUWorldRenderReadModel &world,
                                 const WorldMovementDiagnostics &md)
{
  OverlaySection section{"World:", {}};
  section.Lines.push_back("Weather: " + world.GetWeatherName());
  const glm::vec3 cameraPos = [&]()
  {
    if (auto camera = world.GetCurrentUserCamera())
    {
      return camera->GetRenderPosition();
    }
    return glm::vec3(0.0f);
  }();
  const glm::ivec3 eyeBlock(WorldCoordToBlockIndex(cameraPos.x),
                            WorldCoordToBlockIndex(cameraPos.y),
                            WorldCoordToBlockIndex(cameraPos.z));
  const glm::ivec3 eyeChunk = UChunkManager::WorldToChunk(eyeBlock);
  section.Lines.push_back(
      "Pos: (" + std::to_string(eyeBlock.x) + "," +
      std::to_string(eyeBlock.y) + "," + std::to_string(eyeBlock.z) +
      ") chunk (" + std::to_string(eyeChunk.x) + "," +
      std::to_string(eyeChunk.y) + "," + std::to_string(eyeChunk.z) + ")");

  float temperature = 0.0f;
  float moisture = 0.0f;
  const ProceduralSettings settings = world.GetProceduralSettings();
  ComputeBiomeClimate(md.feetBlock.x, md.feetBlock.z, settings.Seed,
                      temperature, moisture);
  const float localHeightNorm = std::clamp(
      static_cast<float>(md.feetBlock.y - settings.SeaLevel) /
          static_cast<float>(std::max(1, settings.MaxHeight - settings.SeaLevel)),
      0.0f, 1.0f);
  const BiomeId biome = ClassifyBiome(temperature, moisture, localHeightNorm);
  section.Lines.push_back(std::string("Biome: ") + BiomeIdToString(biome) +
                          " T:" + std::to_string(temperature).substr(0, 4) +
                          " M:" + std::to_string(moisture).substr(0, 4));
  return section;
}

} // namespace

void ULegacyHudPass::SetOverlayMargins(int left, int right, int top)
{
  OverlayMarginLeft = std::max(10, left);
  OverlayMarginRight = std::max(10, right);
  OverlayMarginTop = std::max(30, top);
}

void ULegacyHudPass::ShowTransientMessage(const std::string &msg,
                                          double seconds)
{
  TransientMessage = msg;
  TransientMessageUntil =
      std::chrono::duration<double>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count() +
      seconds;
}

void ULegacyHudPass::InspectGpuBuffers(TerrainGpuBufferCensus &out) const
{
  using Role = TerrainGpuBufferRole;
  out.Add(Role::GeometryPreviewVertices, previewVBO);
  out.Add(Role::GeometryPreviewIndices, previewEBO);
  out.Add(Role::GeometryCrosshairVertices, crosshairVBO);
  out.Add(Role::GeometryChargeVertices, chargeBarVBO);
}

void ULegacyHudPass::DestroyGpuResources()
{
  DestroyPreviewBuffers();
  if (crosshairVAO)
  {
    glDeleteVertexArrays(1, &crosshairVAO);
    crosshairVAO = 0;
  }
  if (crosshairVBO)
  {
    glDeleteBuffers(1, &crosshairVBO);
    crosshairVBO = 0;
  }
  if (chargeBarVAO)
  {
    glDeleteVertexArrays(1, &chargeBarVAO);
    chargeBarVAO = 0;
  }
  if (chargeBarVBO)
  {
    glDeleteBuffers(1, &chargeBarVBO);
    chargeBarVBO = 0;
  }
}

void ULegacyHudPass::RenderPerformanceText(
    const std::shared_ptr<UTextRenderer> &textRenderer,
    const IUWorldRenderReadModel &world, int widthSize, int heightSize,
    double viewDuration, const PerformanceOverlayTimings &timings) const
{
  if (!textRenderer)
  {
    return;
  }
  textRenderer->SetWindowSize(widthSize, heightSize);

  constexpr float kScale = 0.7f;
  constexpr float kLineHeight = 18.0f;
  const glm::vec3 textColor(1.0f, 1.0f, 0.0f);

  const PhysicsTelemetry &phys = world.GetPhysicsTelemetry();
  const double simMs = phys.PhysicsStepMs + (viewDuration / 1000.0) +
                       (timings.DrawSceneMks / 1000.0);
  const double wallMs = world.GetWallFrameDelta() * 1000.0;
  const double simFps = simMs > 0.0 ? 1000.0 / simMs : 0.0;
  const double wallFps = wallMs > 0.0 ? 1000.0 / wallMs : simFps;
  const auto &md = world.GetMovementDiagnostics();

  OverlaySection frame{
      "Frame:",
      {"Wall FPS: " + std::to_string(wallFps).substr(0, 6),
       "Sim FPS: " + std::to_string(simFps).substr(0, 6),
       "Swap: " + std::to_string(world.GetLastSwapWaitMs()).substr(0, 6) + " ms",
       "Blocks: " + std::to_string(world.GetCachedBlockCount()) +
           " draw: " + std::to_string(world.GetRenderInstanceCount())}};

  OverlaySection timing{
      "Timing:",
      {"Phys: " + std::to_string(phys.PhysicsStepMs).substr(0, 6) + " ms" +
           " steps: " + std::to_string(phys.SimulationStepsThisFrame),
       "Move: " + std::to_string(phys.MovementStepMs).substr(0, 6) + " ms" +
           " Block: " + std::to_string(phys.BlockStepMs).substr(0, 6) + " ms" +
           " Drain: " + std::to_string(phys.DrainStepMs).substr(0, 6) + " ms",
       "Scene: " + std::to_string(timings.DrawSceneMks / 1000.0).substr(0, 6) +
           " ms View: " + std::to_string(viewDuration / 1000.0).substr(0, 6) +
           " ms",
       "Weather: streak " +
           std::to_string(timings.WeatherStreakMks).substr(0, 5) + " ms" +
           " particle " +
           std::to_string(timings.WeatherParticleMks).substr(0, 5) + " ms" +
           " sky " + std::to_string(timings.SkyGradientMks).substr(0, 5) +
           " ms n=" + std::to_string(timings.ActiveWeatherParticles)}};

  OverlaySection creatures{
      "Creatures:",
      {"Creatures: " + std::to_string(timings.CreatureStats.CreaturesDrawn) +
       "/" + std::to_string(timings.CreatureStats.CreaturesConsidered) +
       " culled: " + std::to_string(timings.CreatureStats.CreaturesCulled) +
       " draws: " + std::to_string(timings.CreatureStats.CreatureDrawCalls) +
       " bone uploads: " +
       std::to_string(timings.CreatureStats.CreatureBoneMatrixUploads)}};

  OverlaySection safety{"Safety:", {}};
  if (md.fallThroughSuspected || md.feetInUnloadList)
  {
    safety.Lines.push_back(
        "Dt: " + std::to_string(md.deltaTime).substr(0, 5) +
        " yDrop: " + std::to_string(md.playerYDrop).substr(0, 5));
    safety.Lines.push_back(
        std::string("Feet chunk: ") + (md.feetChunkLoaded ? "OK" : "MISSING") +
        (md.feetIsAir ? " AIR" : " SOLID") +
        " unloads: " + std::to_string(md.streamingUnloads));
    if (md.fallThroughSuspected)
    {
      safety.Lines.emplace_back("!! fall-through suspected !!");
    }
  }

  std::vector<OverlaySection> rightSections = {
      std::move(frame), std::move(timing), BuildStreamingSection(md)};
  std::vector<OverlaySection> leftSections = {
      BuildPhysicsSection(world, md), BuildWorldSection(world, md),
      std::move(creatures), std::move(safety)};

  const float availH = static_cast<float>(heightSize) -
                       static_cast<float>(OverlayMarginTop) -
                       static_cast<float>(OverlayMarginBottom);
  const size_t maxLines =
      availH > 0.0f ? static_cast<size_t>(availH / kLineHeight) : 0;
  const size_t totalLines =
      CountOverlayLines(rightSections) + CountOverlayLines(leftSections);
  const bool useDualColumn = totalLines > maxLines && maxLines > 0;

  if (!useDualColumn)
  {
    leftSections.insert(leftSections.begin(),
                        std::make_move_iterator(rightSections.begin()),
                        std::make_move_iterator(rightSections.end()));
    rightSections.clear();
    rightSections.swap(leftSections);
  }
  else
  {
    while (CountOverlayLines(rightSections) > maxLines &&
           rightSections.size() > 1)
    {
      leftSections.insert(leftSections.begin(),
                          std::move(rightSections.back()));
      rightSections.pop_back();
    }
  }

  auto renderColumn =
      [&](const std::vector<OverlaySection> &sections, bool rightAlign)
  {
    std::vector<std::string> lines;
    for (const OverlaySection &section : sections)
    {
      AppendOverlaySection(lines, section);
    }
    if (maxLines > 0 && lines.size() > maxLines)
    {
      lines.resize(maxLines);
    }

    float y =
        static_cast<float>(heightSize) - static_cast<float>(OverlayMarginTop);
    for (const std::string &line : lines)
    {
      const glm::vec2 textSize = textRenderer->GetTextSize(line, kScale);
      const float x = rightAlign ? static_cast<float>(widthSize) - textSize.x -
                                       static_cast<float>(OverlayMarginRight)
                                 : static_cast<float>(OverlayMarginLeft);
      textRenderer->RenderText(line, x, y, kScale, textColor);
      y -= kLineHeight;
    }
  };

  if (useDualColumn)
  {
    renderColumn(leftSections, false);
  }
  renderColumn(rightSections, true);
}

void ULegacyHudPass::RenderCrosshair(
    const std::shared_ptr<UShaderProgram> &uiShader, int widthSize,
    int heightSize)
{
  if (!uiShader || !uiShader->IsValid())
  {
    std::cerr << "UI shader is not valid" << std::endl;
    return;
  }

  UGlStateScope glGuard(kGlMaskOverlay2D);
  glDisable(GL_DEPTH_TEST);

  uiShader->Use();
  uiShader->SetVec2("screenSize", glm::vec2(widthSize, heightSize));
  uiShader->SetVec4("color", glm::vec4(1.0f, 1.0f, 1.0f, 1.0f));
  GLint savedBlend[4] = {GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                         GL_ONE_MINUS_SRC_ALPHA};
  glGetIntegerv(GL_BLEND_SRC_RGB, &savedBlend[0]);
  glGetIntegerv(GL_BLEND_DST_RGB, &savedBlend[1]);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &savedBlend[2]);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &savedBlend[3]);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE_MINUS_DST_COLOR, GL_ZERO);
  struct RestoreBlendFunc
  {
    const GLint *Saved;
    ~RestoreBlendFunc()
    {
      glBlendFuncSeparate(Saved[0], Saved[1], Saved[2], Saved[3]);
    }
  } restoreBlendFunc{savedBlend};

  const float scale = std::clamp(OverlayUiScale, 0.5f, 4.0f);
  const float centerX = std::floor(static_cast<float>(widthSize) * 0.5f);
  const float centerY = std::floor(static_cast<float>(heightSize) * 0.5f);
  const float crosshairSize = std::round(10.0f * scale);
  const float lineThickness = std::max(2.0f, std::round(2.0f * scale));
  const float halfThick = lineThickness * 0.5f;

  const float vertices[] = {
      centerX - crosshairSize, centerY - halfThick,     centerX + crosshairSize,
      centerY - halfThick,     centerX - crosshairSize, centerY + halfThick,
      centerX + crosshairSize, centerY + halfThick,
      centerX - halfThick,     centerY - crosshairSize, centerX + halfThick,
      centerY - crosshairSize, centerX - halfThick,     centerY - halfThick,
      centerX + halfThick,     centerY - halfThick,
      centerX - halfThick,     centerY + halfThick,     centerX + halfThick,
      centerY + halfThick,     centerX - halfThick,     centerY + crosshairSize,
      centerX + halfThick,     centerY + crosshairSize,
  };

  const GlVertexBufferScope restore;
  if (!crosshairVAO)
  {
    glGenVertexArrays(1, &crosshairVAO);
    glGenBuffers(1, &crosshairVBO);
    if (crosshairVAO && crosshairVBO)
    {
      glBindVertexArray(crosshairVAO);
      glBindBuffer(GL_ARRAY_BUFFER, crosshairVBO);
      glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_DYNAMIC_DRAW);
      glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
      glEnableVertexAttribArray(0);
    }
    const auto error = glGetError();
    if (!crosshairVAO || !crosshairVBO || error != GL_NO_ERROR)
    {
      glDeleteVertexArrays(1, &crosshairVAO);
      glDeleteBuffers(1, &crosshairVBO);
      crosshairVAO = crosshairVBO = 0;
      uiShader->Unuse();
      return;
    }
  }
  else
  {
    glBindVertexArray(crosshairVAO);
    glBindBuffer(GL_ARRAY_BUFFER, crosshairVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(vertices), vertices);
    if (glGetError() != GL_NO_ERROR)
    {
      uiShader->Unuse();
      return;
    }
  }
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glDrawArrays(GL_TRIANGLE_STRIP, 4, 4);
  glDrawArrays(GL_TRIANGLE_STRIP, 8, 4);

  uiShader->Unuse();
}

void ULegacyHudPass::RenderSimpleText(
    const std::shared_ptr<UTextRenderer> &textRenderer,
    const IUWorldRenderReadModel &world, int widthSize, int heightSize) const
{
  if (!textRenderer)
  {
    std::cerr << "TextRenderer is not available" << std::endl;
    return;
  }

  UGlStateScope glGuard(kGlMaskOverlay2D);
  glDisable(GL_DEPTH_TEST);

  textRenderer->SetWindowSize(widthSize, heightSize);

  const float scale = 0.8f;
  const glm::vec3 helpColor(1.0f, 1.0f, 1.0f);
  const glm::vec3 headerColor(0.0f, 1.0f, 1.0f);

  const std::string header =
      world.GetCurrentUserName() + " [" + world.GetWorldName() + "]";
  textRenderer->RenderTextCentered(
      header, static_cast<float>(heightSize) - 28.0f, scale, headerColor);

  const std::vector<std::string> helpLines = {
      "WASD - Movement",
      "Ctrl - Sprint (hold)",
      "Space - Jump / Fly up",
      "Shift - Crouch / Fly down",
      "2xSpace - Toggle flight",
      "0-9 / mouse wheel - Active hotbar; Alt - Free cursor",
      "Classic: mouse look, hold LMB break, RMB place/use slot",
      "Cubatarium: RMB drag look, LMB tap place/use slot / hold break",
      "Creative: Delete - Instant break, F8 - Weather",
  };

  constexpr float helpX = 20.0f;
  float y = 20.0f;
  for (const std::string &line : helpLines)
  {
    textRenderer->RenderText(line, helpX, y, scale, helpColor);
    y += 20.0f;
  }

  const WorldEnvironmentState &env = world.GetEnvironmentState();
  const auto &lighting = world.GetLightingSettings();
  const std::vector<std::string> weatherLines = {
      "Weather: " + WorldWeatherTypeToString(env.Weather) + " -> " +
          WorldWeatherTypeToString(env.TargetWeather),
      "Precip: " + std::to_string(env.PrecipitationIntensity).substr(0, 4) +
          " Overlay: " + (lighting.WeatherOverlayEnabled ? "on" : "off") +
          " Particles: " + (lighting.WeatherParticlesEnabled ? "on" : "off")};
  float weatherY = static_cast<float>(heightSize) - 52.0f;
  for (const std::string &line : weatherLines)
  {
    const glm::vec2 textSize = textRenderer->GetTextSize(line, 0.75f);
    const float weatherX = static_cast<float>(widthSize) - textSize.x - 16.0f;
    textRenderer->RenderText(line, weatherX, weatherY, 0.75f,
                             glm::vec3(0.9f, 0.95f, 1.0f));
    weatherY -= 18.0f;
  }
}

void ULegacyHudPass::RenderGameplayFeedback(
    const std::shared_ptr<UTextRenderer> &textRenderer,
    const std::shared_ptr<UShaderProgram> &uiShader,
    const IUWorldRenderReadModel *world, int width, int height,
    float diagnosticAnimationSeconds)
{
  if (diagnosticAnimationSeconds >= 0.0f)
  {
    return;
  }
  RenderChargeBar(uiShader, world, width, height);
  const double now = std::chrono::duration<double>(
                         std::chrono::steady_clock::now().time_since_epoch())
                         .count();
  if (textRenderer && !TransientMessage.empty() && now < TransientMessageUntil)
  {
    UGlStateScope glGuard(kGlMaskOverlay2D);
    glDisable(GL_DEPTH_TEST);
    textRenderer->SetWindowSize(width, height);
    const glm::vec3 statusColor(1.0f, 0.85f, 0.2f);
    const float uiScale = std::clamp(OverlayUiScale, 0.5f, 4.0f);
    textRenderer->RenderTextCentered(TransientMessage, 8.0f * uiScale, uiScale,
                                     statusColor);
  }
}

void ULegacyHudPass::RenderHotbarLabels(
    const std::shared_ptr<UTextRenderer> &textRenderer,
    const IUWorldRenderReadModel &world, int widthSize, int heightSize) const
{
  if (!textRenderer)
  {
    return;
  }

  UGlStateScope glGuard(kGlMaskOverlay2D);
  glDisable(GL_DEPTH_TEST);

  textRenderer->SetWindowSize(widthSize, heightSize);
  auto user = world.GetCurrentUser();
  if (!user)
  {
    return;
  }

  constexpr int kPreviewSize = 80;
  constexpr int kPreviewMargin = 10;
  const float labelX = static_cast<float>(kPreviewMargin + kPreviewSize + 8);
  const float previewBottom =
      static_cast<float>(heightSize - kPreviewSize - kPreviewMargin);
  const float labelScale = 0.75f;

  const float blockY =
      previewBottom + static_cast<float>(kPreviewSize) * 0.5f - 6.0f;
  std::string activeBlock;
  std::string prefabName;
  if (const UCreature *controlled = world.GetControlledCreature())
  {
    activeBlock = controlled->GetInventory().GetActiveBlockTypeName();
    prefabName = controlled->GetInventory().GetActiveObjectName();
  }
  textRenderer->RenderText(activeBlock, labelX, blockY, labelScale,
                           glm::vec3(1.0f, 1.0f, 1.0f));
  if (!prefabName.empty())
  {
    textRenderer->RenderText(
        "UObject: " + prefabName, static_cast<float>(kPreviewMargin),
        previewBottom - 18.0f, labelScale, glm::vec3(0.85f, 1.0f, 0.85f));
  }
}

bool ULegacyHudPass::InitPreviewBuffers(
    const std::shared_ptr<UTextureCubeStorage> &textureCubeStorage)
{
  if (previewVAO)
  {
    return true;
  }
  const GlVertexBufferScope restore;
  const float scale = 0.3f;
  const float cubeShift = 1.0f / 6.0f;
  const float vertices[] = {
      -scale, -scale,  scale, 0.0f,            1.0f,
       scale, -scale,  scale, cubeShift * 1.0f, 1.0f,
      -scale,  scale,  scale, 0.0f,            0.0f,
       scale,  scale,  scale, cubeShift * 1.0f, 0.0f,

       scale, -scale,  scale, cubeShift * 1.0f, 1.0f,
       scale, -scale, -scale, cubeShift * 2.0f, 1.0f,
       scale,  scale,  scale, cubeShift * 1.0f, 0.0f,
       scale,  scale, -scale, cubeShift * 2.0f, 0.0f,

       scale, -scale, -scale, cubeShift * 2.0f, 1.0f,
      -scale, -scale, -scale, cubeShift * 3.0f, 1.0f,
       scale,  scale, -scale, cubeShift * 2.0f, 0.0f,
      -scale,  scale, -scale, cubeShift * 3.0f, 0.0f,

      -scale, -scale, -scale, cubeShift * 3.0f, 1.0f,
      -scale, -scale,  scale, cubeShift * 4.0f, 1.0f,
      -scale,  scale, -scale, cubeShift * 3.0f, 0.0f,
      -scale,  scale,  scale, cubeShift * 4.0f, 0.0f,

      -scale,  scale,  scale, cubeShift * 4.0f, 0.0f,
       scale,  scale,  scale, cubeShift * 5.0f, 0.0f,
      -scale,  scale, -scale, cubeShift * 4.0f, 1.0f,
       scale,  scale, -scale, cubeShift * 5.0f, 1.0f,

      -scale, -scale, -scale, cubeShift * 5.0f, 0.0f,
       scale, -scale, -scale, 1.0f,            0.0f,
      -scale, -scale,  scale, cubeShift * 5.0f, 1.0f,
       scale, -scale,  scale, 1.0f,            1.0f};

  const unsigned int indices[] = {
      0,  1,  2,  2,  1,  3,  4,  5,  6,  6,  5,  7,
      8,  9,  10, 10, 9,  11, 12, 13, 14, 14, 13, 15,
      16, 17, 18, 18, 17, 19, 20, 21, 22, 22, 21, 23};

  glGenVertexArrays(1, &previewVAO);
  glGenBuffers(1, &previewVBO);
  glGenBuffers(1, &previewEBO);
  if (!previewVAO || !previewVBO || !previewEBO)
  {
    DestroyPreviewBuffers();
    return false;
  }

  glBindVertexArray(previewVAO);
  glBindBuffer(GL_ARRAY_BUFFER, previewVBO);
  glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, previewEBO);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices,
               GL_STATIC_DRAW);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), nullptr);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float),
                        reinterpret_cast<void *>(3 * sizeof(float)));
  glEnableVertexAttribArray(1);

  if (glGetError() != GL_NO_ERROR)
  {
    DestroyPreviewBuffers();
    return false;
  }

  if (textureCubeStorage)
  {
    const auto &texMap = textureCubeStorage->GetTextures();
    GLuint texId = 0;
    for (const auto &kv : texMap)
    {
      if (kv.second.GetName() == std::string("stone"))
      {
        texId = kv.second.GetTexture();
        break;
      }
    }
    if (texId == 0 && !texMap.empty())
    {
      texId = texMap.begin()->second.GetTexture();
    }
    previewTexture = texId;
  }
  return true;
}

void ULegacyHudPass::DestroyPreviewBuffers()
{
  if (previewVAO)
  {
    glDeleteVertexArrays(1, &previewVAO);
    previewVAO = 0;
  }
  if (previewVBO)
  {
    glDeleteBuffers(1, &previewVBO);
    previewVBO = 0;
  }
  if (previewEBO)
  {
    glDeleteBuffers(1, &previewEBO);
    previewEBO = 0;
  }
}

void ULegacyHudPass::RenderActiveObjectPreview(
    const std::shared_ptr<UShaderProgram> &defaultShader,
    const IUWorldRenderReadModel *world,
    const std::shared_ptr<UTextureCubeStorage> &textureCubeStorage,
    int widthSize, int heightSize)
{
  (void)widthSize;
  if (!defaultShader || !defaultShader->IsValid() ||
      !InitPreviewBuffers(textureCubeStorage))
  {
    return;
  }

  GLint prevViewport[4];
  glGetIntegerv(GL_VIEWPORT, prevViewport);

  constexpr int kPreviewSize = 80;
  glViewport(10, heightSize - kPreviewSize - 10, kPreviewSize, kPreviewSize);
  glEnable(GL_DEPTH_TEST);

  const glm::mat4 projection = glm::ortho(-1.0f, 1.0f, -1.0f, 1.0f, 0.1f, 10.0f);
  const glm::mat4 view = glm::lookAt(glm::vec3(2.0f, 2.0f, 2.0f),
                                     glm::vec3(0.0f, 0.0f, 0.0f),
                                     glm::vec3(0.0f, 1.0f, 0.0f));
  const glm::mat4 mvp = projection * view;

  defaultShader->Use();
  defaultShader->SetMat4("mvp_matrix", mvp);
  defaultShader->SetInt("texture0", 0);

  GLuint texId = previewTexture;
  if (world && textureCubeStorage)
  {
    std::string activeName;
    if (const UCreature *controlled = world->GetControlledCreature())
    {
      activeName = controlled->GetInventory().GetActiveBlockTypeName();
    }
    if (!activeName.empty())
    {
      for (const auto &kv : textureCubeStorage->GetTextures())
      {
        if (kv.second.GetName() == activeName)
        {
          texId = kv.second.GetTexture();
          break;
        }
      }
    }
  }

  if (texId)
  {
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texId);
  }

  glBindVertexArray(previewVAO);
  glDrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_INT, nullptr);
  glBindVertexArray(0);

  glViewport(prevViewport[0], prevViewport[1], prevViewport[2],
             prevViewport[3]);
  glDisable(GL_DEPTH_TEST);
  defaultShader->Unuse();
}

void ULegacyHudPass::RenderChargeBar(
    const std::shared_ptr<UShaderProgram> &uiShader,
    const IUWorldRenderReadModel *world, int widthSize, int heightSize)
{
  if (!world || !uiShader || !uiShader->IsValid())
  {
    return;
  }
  const UCreature *actor = world->GetControlledCreature();
  if (!actor)
  {
    return;
  }
  const bool throwing = actor->CarryHandCount > 0 && actor->ThrowCharge > 0.0f;
  const bool bow = actor->BowCharge > 0.0f;
  if (!throwing && !bow)
  {
    return;
  }
  const float charge =
      std::clamp(throwing ? actor->ThrowCharge : actor->BowCharge, 0.0f, 1.0f);

  const float scale = std::clamp(OverlayUiScale, 0.5f, 4.0f);
  float cx = std::floor(static_cast<float>(widthSize) * 0.5f);
  float cy = std::floor(static_cast<float>(heightSize) * 0.5f);
  if (auto camera = world->GetCurrentUserCamera())
  {
    if (camera->IsIsometricProjection() && camera->HasPointerScreenPos())
    {
      cx = std::floor(camera->GetPointerScreenX());
      cy = std::floor(static_cast<float>(heightSize) -
                      camera->GetPointerScreenY());
    }
  }
  const float w = std::round(56.0f * scale);
  const float h = std::max(3.0f, std::round(5.0f * scale));
  const float x0 = cx - w * 0.5f;
  const float y1 = cy - std::round(20.0f * scale);
  const float y0 = y1 - h;
  const float fill = x0 + 1.0f + (w - 2.0f) * charge;
  const float vertices[] = {
      x0,        y0,        x0 + w, y0,
      x0,        y1,        x0 + w, y1,
      x0 + 1.0f, y0 + 1.0f, fill,   y0 + 1.0f,
      x0 + 1.0f, y1 - 1.0f, fill,   y1 - 1.0f};

  UGlStateScope glGuard(kGlMaskOverlay2D);
  glDisable(GL_DEPTH_TEST);
  const GlVertexBufferScope restore;
  if (!chargeBarVAO)
  {
    glGenVertexArrays(1, &chargeBarVAO);
    glGenBuffers(1, &chargeBarVBO);
    if (!chargeBarVAO || !chargeBarVBO)
    {
      if (chargeBarVAO)
      {
        glDeleteVertexArrays(1, &chargeBarVAO);
      }
      if (chargeBarVBO)
      {
        glDeleteBuffers(1, &chargeBarVBO);
      }
      chargeBarVAO = chargeBarVBO = 0;
      return;
    }
    glBindVertexArray(chargeBarVAO);
    glBindBuffer(GL_ARRAY_BUFFER, chargeBarVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_DYNAMIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
    glEnableVertexAttribArray(0);
  }
  else
  {
    glBindVertexArray(chargeBarVAO);
    glBindBuffer(GL_ARRAY_BUFFER, chargeBarVBO);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(vertices), vertices);
  }
  if (glGetError() != GL_NO_ERROR)
  {
    return;
  }
  GLint savedBlend[4] = {GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE,
                         GL_ONE_MINUS_SRC_ALPHA};
  glGetIntegerv(GL_BLEND_SRC_RGB, &savedBlend[0]);
  glGetIntegerv(GL_BLEND_DST_RGB, &savedBlend[1]);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &savedBlend[2]);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &savedBlend[3]);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  uiShader->Use();
  uiShader->SetVec2("screenSize", glm::vec2(widthSize, heightSize));
  uiShader->SetVec4("color", glm::vec4(0.0f, 0.0f, 0.0f, 0.55f));
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  const glm::vec4 fillColor =
      charge >= 0.999f ? glm::vec4(1.0f, 0.85f, 0.2f, 0.95f)
                       : glm::vec4(1.0f, 1.0f, 1.0f, 0.9f);
  uiShader->SetVec4("color", fillColor);
  glDrawArrays(GL_TRIANGLE_STRIP, 4, 4);
  uiShader->Unuse();
  glBlendFuncSeparate(savedBlend[0], savedBlend[1], savedBlend[2],
                      savedBlend[3]);
}

} // namespace cutum
