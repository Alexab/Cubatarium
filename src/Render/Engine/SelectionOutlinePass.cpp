#include "Render/Engine/SelectionOutlinePass.h"

#include "Gpu/GlIncludes.h"
#include "Items/NaturalWornBodyFieldAudit.h"
#include "Render/Blocks/BlockCrackOverlayPass.h"
#include "Render/Camera/Camera.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Pipeline/GlStateMask.h"
#include "Render/Pipeline/GlStateScope.h"
#include "Render/Pipeline/GlVertexBufferScope.h"
#include "World/Core/BlockWorld.h"
#include "World/Interfaces/IUWorldRenderReadModel.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <iterator>
#include <optional>

namespace cutum
{
namespace
{

constexpr float kOutlineHalf = 0.5f + 0.005f;
constexpr float kOutlineVertices[] = {
    -kOutlineHalf, -kOutlineHalf,  kOutlineHalf,
     kOutlineHalf, -kOutlineHalf,  kOutlineHalf,
    -kOutlineHalf,  kOutlineHalf,  kOutlineHalf,
     kOutlineHalf,  kOutlineHalf,  kOutlineHalf,
    -kOutlineHalf, -kOutlineHalf, -kOutlineHalf,
     kOutlineHalf, -kOutlineHalf, -kOutlineHalf,
    -kOutlineHalf,  kOutlineHalf, -kOutlineHalf,
     kOutlineHalf,  kOutlineHalf, -kOutlineHalf,
};
constexpr unsigned kOutlineIndices[] = {
    0, 1, 1, 3, 3, 2, 2, 0,
    4, 5, 5, 7, 7, 6, 6, 4,
    0, 4, 1, 5, 2, 6, 3, 7,
};
constexpr int kHaloEdges[12][2] = {
    {0, 1}, {1, 3}, {3, 2}, {2, 0},
    {4, 5}, {5, 7}, {7, 6}, {6, 4},
    {0, 4}, {1, 5}, {2, 6}, {3, 7},
};
constexpr size_t kHaloVertexFloats = 12 * 8 * 3;
constexpr size_t kHaloIndexCount = 12 * 36;

void RecordOutlineIssue(
    UShaderProgram *shader, GLenum drawMode, size_t indexCount,
    NaturalWornBodyFieldAudit::SelectionOutlineWitness::Issue &issue)
{
  ++issue.Issues;
  issue.DrawMode = drawMode;
  issue.IndexCount = indexCount;
  GLint program = 0;
  GLint vertexArray = 0;
  GLint elementBuffer = 0;
  GLint depthFunc = 0;
  GLboolean depthWrite = GL_FALSE;
  glGetIntegerv(GL_CURRENT_PROGRAM, &program);
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vertexArray);
  glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &elementBuffer);
  glGetIntegerv(GL_DEPTH_FUNC, &depthFunc);
  glGetBooleanv(GL_DEPTH_WRITEMASK, &depthWrite);
  glGetFloatv(GL_LINE_WIDTH, &issue.LineWidth);
  issue.Program = static_cast<GLuint>(program);
  issue.VertexArray = static_cast<GLuint>(vertexArray);
  issue.ElementBuffer = static_cast<GLuint>(elementBuffer);
  issue.DepthFunc = static_cast<GLenum>(depthFunc);
  issue.DepthTest = glIsEnabled(GL_DEPTH_TEST) == GL_TRUE;
  issue.DepthWrite = depthWrite == GL_TRUE;
  if (issue.Program != shader->GetProgramID())
  {
    return;
  }
  const GLint mvpLoc = glGetUniformLocation(issue.Program, "mvp_matrix");
  const GLint colorLoc = glGetUniformLocation(issue.Program, "color");
  issue.UniformsPresent = mvpLoc >= 0 && colorLoc >= 0;
  if (issue.UniformsPresent)
  {
    glGetUniformfv(issue.Program, mvpLoc, glm::value_ptr(issue.BoundMvp));
    glGetUniformfv(issue.Program, colorLoc, glm::value_ptr(issue.BoundColor));
  }
}

void DrawBlockOutline(
    UShaderProgram *shader, GLuint vao, const glm::mat4 &mvp,
    const glm::vec4 &color,
    NaturalWornBodyFieldAudit::SelectionOutlineWitness::Issue *issue = nullptr)
{
  if (!shader || !shader->IsValid() || vao == 0)
  {
    return;
  }
  shader->Use();
  shader->SetMat4("mvp_matrix", mvp);
  shader->SetVec4("color", color);
  glBindVertexArray(vao);
  constexpr GLenum drawMode = GL_LINES;
  constexpr auto indexCount = std::size(kOutlineIndices);
  glDrawElements(drawMode, static_cast<GLsizei>(indexCount), GL_UNSIGNED_INT,
                 nullptr);
  if (issue)
  {
    RecordOutlineIssue(shader, drawMode, indexCount, *issue);
  }
  glBindVertexArray(0);
  shader->Unuse();
}

void FillHaloEdgePrisms(float half, float (&vertices)[kHaloVertexFloats])
{
  for (int e = 0; e < 12; ++e)
  {
    const glm::vec3 p0(kOutlineVertices[kHaloEdges[e][0] * 3 + 0],
                       kOutlineVertices[kHaloEdges[e][0] * 3 + 1],
                       kOutlineVertices[kHaloEdges[e][0] * 3 + 2]);
    const glm::vec3 p1(kOutlineVertices[kHaloEdges[e][1] * 3 + 0],
                       kOutlineVertices[kHaloEdges[e][1] * 3 + 1],
                       kOutlineVertices[kHaloEdges[e][1] * 3 + 2]);
    const glm::vec3 lo = glm::min(p0, p1) - glm::vec3(half);
    const glm::vec3 hi = glm::max(p0, p1) + glm::vec3(half);
    for (int c = 0; c < 8; ++c)
    {
      const glm::vec3 v((c & 1) ? hi.x : lo.x, (c & 2) ? hi.y : lo.y,
                        (c & 4) ? hi.z : lo.z);
      float *out = vertices + (e * 8 + c) * 3;
      out[0] = v.x;
      out[1] = v.y;
      out[2] = v.z;
    }
  }
}

NaturalWornBodyFieldAudit::SelectionOutlineWitness::Issue *PrepareOutlineIssue(
    NaturalWornBodyFieldAudit *audit, const IUWorldRenderReadModel &world,
    const glm::ivec3 &cell, const glm::vec3 &center, const glm::mat4 &mvp,
    const glm::vec4 &color, bool breakTarget)
{
  if (!audit)
  {
    return nullptr;
  }
  auto &outline = audit->Outline;
  if (breakTarget)
  {
    outline.BreakTarget = true;
  }
  else
  {
    outline.PlaceTarget = true;
  }
  const size_t order = outline.IssueCount++;
  if (order >= outline.Issues.size())
  {
    return nullptr;
  }
  auto &issue = outline.Issues[order];
  issue.Order = order;
  issue.BreakTarget = breakTarget;
  issue.Cell = cell;
  issue.Block = world.GetBlockWorld().GetBlock(cell);
  issue.Low = center - glm::vec3(kOutlineHalf);
  issue.High = center + glm::vec3(kOutlineHalf);
  issue.SubmittedMvp = mvp;
  issue.SubmittedColor = color;
  issue.BeforeBody = audit->Torso.Admissions == 0 &&
                     audit->Worn.Admissions == 0 &&
                     audit->LegacyWorn.Admissions == 0 &&
                     audit->BodyPrefix.Body.empty();
  return &issue;
}

} // namespace

bool USelectionOutlinePass::InitOutlineBuffers()
{
  if (outlineVAO)
  {
    return true;
  }
  const GlVertexBufferScope restore;

  if (!outlineVAO.Create() || !outlineVBO.Create() || !outlineEBO.Create())
  {
    DestroyOutlineBuffers();
    return false;
  }

  glBindVertexArray(outlineVAO.Id());
  glBindBuffer(GL_ARRAY_BUFFER, outlineVBO.Id());
  glBufferData(GL_ARRAY_BUFFER, sizeof(kOutlineVertices), kOutlineVertices,
               GL_STATIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, outlineEBO.Id());
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(kOutlineIndices),
               kOutlineIndices, GL_STATIC_DRAW);

  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);
  glEnableVertexAttribArray(0);

  if (glGetError() != GL_NO_ERROR)
  {
    DestroyOutlineBuffers();
    return false;
  }
  return true;
}

void USelectionOutlinePass::DestroyOutlineBuffers()
{
  outlineEBO.Reset();
  outlineVBO.Reset();
  outlineVAO.Reset();
}

bool USelectionOutlinePass::InitOutlineHaloBuffers()
{
  if (outlineHaloVAO)
  {
    return true;
  }
  const GlVertexBufferScope restore;
  if (!outlineHaloVAO.Create() || !outlineHaloVBO.Create() ||
      !outlineHaloEBO.Create())
  {
    DestroyOutlineHaloBuffers();
    return false;
  }
  static constexpr unsigned kBox[36] = {
      0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5, 0, 4, 5, 0, 5, 1,
      2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3};
  unsigned indices[kHaloIndexCount];
  for (unsigned e = 0; e < 12; ++e)
  {
    for (unsigned i = 0; i < 36; ++i)
    {
      indices[e * 36 + i] = e * 8 + kBox[i];
    }
  }
  glBindVertexArray(outlineHaloVAO.Id());
  glBindBuffer(GL_ARRAY_BUFFER, outlineHaloVBO.Id());
  glBufferData(GL_ARRAY_BUFFER, kHaloVertexFloats * sizeof(float), nullptr,
               GL_DYNAMIC_DRAW);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, outlineHaloEBO.Id());
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices,
               GL_STATIC_DRAW);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);
  glEnableVertexAttribArray(0);
  if (glGetError() != GL_NO_ERROR)
  {
    DestroyOutlineHaloBuffers();
    return false;
  }
  return true;
}

void USelectionOutlinePass::DestroyOutlineHaloBuffers()
{
  outlineHaloEBO.Reset();
  outlineHaloVBO.Reset();
  outlineHaloVAO.Reset();
}

void USelectionOutlinePass::DestroyGpuResources()
{
  DestroyOutlineBuffers();
  DestroyOutlineHaloBuffers();
}

void USelectionOutlinePass::InspectGpuBuffers(TerrainGpuBufferCensus &out) const
{
  using Role = TerrainGpuBufferRole;
  out.Add(Role::GeometryOutlineVertices, outlineVBO.Id());
  out.Add(Role::GeometryOutlineIndices, outlineEBO.Id());
  out.Add(Role::GeometryOutlineVertices, outlineHaloVBO.Id());
  out.Add(Role::GeometryOutlineIndices, outlineHaloEBO.Id());
}

void USelectionOutlinePass::DrawBoxWireframe(
    const std::shared_ptr<UShaderProgram> &outlineShader, const glm::mat4 &mvp,
    const glm::vec4 &color)
{
  if (!outlineShader || !outlineShader->IsValid())
  {
    if (!InitOutlineBuffers())
    {
      return;
    }
  }
  if (!outlineVAO && !InitOutlineBuffers())
  {
    return;
  }

  const UGlStateScope glGuard(GlStateBit::CullFace | GlStateBit::LineWidth);
  glDisable(GL_CULL_FACE);
  SetClampedGlLineWidth(2.5f);

  outlineShader->Use();
  outlineShader->SetMat4("mvp_matrix", mvp);
  outlineShader->SetVec4("color", color);

  glBindVertexArray(outlineVAO.Id());
  glDrawElements(GL_LINES, 24, GL_UNSIGNED_INT, nullptr);
  glBindVertexArray(0);

  outlineShader->Unuse();
}

void USelectionOutlinePass::DrawOutlineHalo(
    const std::shared_ptr<UShaderProgram> &outlineShader,
    const glm::mat4 &viewProj, const glm::ivec3 &cell, float widthPx,
    const glm::vec4 &color)
{
  if (!outlineShader || !outlineShader->IsValid() || !InitOutlineHaloBuffers())
  {
    return;
  }
  GLint viewport[4] = {0, 0, 0, 0};
  glGetIntegerv(GL_VIEWPORT, viewport);
  if (viewport[2] <= 0 || viewport[3] <= 0)
  {
    return;
  }
  const glm::vec3 center = BlockCenter(cell);
  const glm::vec3 right = glm::normalize(
      glm::vec3(viewProj[0][0], viewProj[1][0], viewProj[2][0]));
  const glm::vec4 a = viewProj * glm::vec4(center, 1.0f);
  const glm::vec4 b = viewProj * glm::vec4(center + right, 1.0f);
  if (a.w <= 1e-4f || b.w <= 1e-4f)
  {
    return;
  }
  const glm::vec2 ndc = glm::vec2(b) / b.w - glm::vec2(a) / a.w;
  const float pixelsPerUnit =
      glm::length(ndc * glm::vec2(viewport[2], viewport[3]) * 0.5f);
  if (!(pixelsPerUnit > 1e-3f) || !std::isfinite(pixelsPerUnit))
  {
    return;
  }
  const float half = std::clamp(widthPx * 0.5f / pixelsPerUnit, 0.002f, 0.08f);

  float vertices[kHaloVertexFloats];
  FillHaloEdgePrisms(half, vertices);

  const UGlStateScope glGuard(GlStateBit::DepthMask | GlStateBit::Blend |
                              GlStateBit::BlendFunc |
                              GlStateBit::PolygonOffset);
  const GlVertexBufferScope restore;
  glDepthMask(GL_FALSE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glEnable(GL_POLYGON_OFFSET_FILL);
  glPolygonOffset(-1.0f, -1.0f);
  outlineShader->Use();
  outlineShader->SetMat4(
      "mvp_matrix", viewProj * glm::translate(glm::mat4(1.0f), center));
  outlineShader->SetVec4("color", color);
  glBindVertexArray(outlineHaloVAO.Id());
  glBindBuffer(GL_ARRAY_BUFFER, outlineHaloVBO.Id());
  glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(vertices), vertices);
  glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(kHaloIndexCount),
                 GL_UNSIGNED_INT, nullptr);
  if (auto *audit = UNaturalWornBodyFieldAuditScope::Current)
  {
    ++audit->Outline.HaloDraws;
  }
}

void USelectionOutlinePass::RenderSelectionOutline(
    const std::shared_ptr<UShaderProgram> &outlineShader,
    const IUWorldRenderReadModel &world, float overlayUiScale)
{
  if (!outlineShader || !outlineShader->IsValid() || !outlineVAO)
  {
    return;
  }
  auto camera = world.GetCurrentUserCamera();
  if (!camera)
  {
    return;
  }

  const glm::mat4 viewProj = camera->GetProjection() * camera->GetViewMatrix();
  auto *audit = UNaturalWornBodyFieldAuditScope::Current;
  if (audit)
  {
    auto &outline = audit->Outline;
    ++outline.Passes;
    outline.WorldEpoch =
        world.TryGetMeshService()->GetCache().GetCaptureStore().WorldEpoch();
    outline.FrameEpoch = world.GetStreamingFrameEpoch();
    outline.SourceVertexArray = outlineVAO.Id();
    outline.SourceElementBuffer = outlineEBO.Id();
    std::copy_n(kOutlineVertices, std::size(kOutlineVertices),
                outline.Positions.begin());
    std::copy_n(kOutlineIndices, std::size(kOutlineIndices),
                outline.Indices.begin());
  }

  const UGlStateScope glGuard(GlStateBit::CullFace | GlStateBit::LineWidth);
  glDisable(GL_CULL_FACE);
  constexpr float selectionLinePx = 2.0f;
  SetClampedGlLineWidth(selectionLinePx);

  const bool showBreak = world.IsBreakTargetInReach();
  const bool hasPlaceCell = world.HasPlaceTarget();
  const bool holdingBlock = world.IsHoldingPlaceableBlock();
  const bool showPlace = hasPlaceCell && holdingBlock;
  if (audit)
  {
    audit->Outline.BreakInReach = showBreak;
    audit->Outline.HasPlaceCell = hasPlaceCell;
    audit->Outline.HoldingBlock = holdingBlock;
  }

  const float frameScale = std::clamp(overlayUiScale, 0.5f, 4.0f);
  const float frameWidth = 1.5f * frameScale;
  if (showBreak)
  {
    const auto cell = world.GetBreakBlockPos();
    const float rimWidth = std::max(frameWidth, selectionLinePx) +
                           std::max(2.0f, frameScale);
    DrawOutlineHalo(outlineShader, viewProj, cell, rimWidth,
                    glm::vec4(1.0f, 1.0f, 1.0f, 0.12f));
    DrawOutlineHalo(outlineShader, viewProj, cell, frameWidth,
                    glm::vec4(0.0f, 0.0f, 0.0f, 0.38f));
  }
  if (showPlace)
  {
    DrawOutlineHalo(outlineShader, viewProj, world.GetPlaceBlockPos(),
                    frameWidth, glm::vec4(0.45f, 0.8f, 0.45f, 0.38f));
  }

  const UGlStateScope blendGuard(GlStateBit::Blend | GlStateBit::BlendFunc);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

  const auto draw = [&](const glm::ivec3 &cell, const glm::vec4 &color,
                        bool breakTarget)
  {
    const auto center = BlockCenter(cell);
    const auto mvp = viewProj * glm::translate(glm::mat4(1.0f), center);
    auto *issue = PrepareOutlineIssue(audit, world, cell, center, mvp, color,
                                      breakTarget);
    DrawBlockOutline(outlineShader.get(), outlineVAO.Id(), mvp, color, issue);
  };
  if (showBreak)
  {
    draw(world.GetBreakBlockPos(), glm::vec4(0.0f, 0.0f, 0.0f, 0.6f), true);
  }
  if (showPlace)
  {
    draw(world.GetPlaceBlockPos(), glm::vec4(0.45f, 0.8f, 0.45f, 0.6f), false);
  }
}

void USelectionOutlinePass::RenderBlockCrackOverlay(
    const std::shared_ptr<UShaderProgram> &outlineShader,
    const IUWorldRenderReadModel &world, UBlockCrackOverlayPass &blockCrackPass)
{
  if (!world.HasBreakSession())
  {
    return;
  }
  const std::optional<glm::ivec3> blockPos = world.GetBreakSessionBlockPos();
  auto camera = world.GetCurrentUserCamera();
  if (!blockPos || !camera)
  {
    return;
  }

  const glm::mat4 viewProj = camera->GetProjection() * camera->GetViewMatrix();
  BlockCrackOverlayRequest crackRequest;
  crackRequest.ViewProj = viewProj;
  crackRequest.BlockPos = *blockPos;
  crackRequest.Progress = world.GetBreakProgress();
  if (blockCrackPass.Render(crackRequest))
  {
    return;
  }

  if (!outlineShader || !outlineShader->IsValid() || !outlineVAO)
  {
    return;
  }

  const float progress = world.GetBreakProgress();
  const glm::mat4 mvp =
      viewProj * glm::translate(glm::mat4(1.0f), BlockCenter(*blockPos));

  const UGlStateScope glGuard(GlStateBit::CullFace | GlStateBit::LineWidth |
                              GlStateBit::Blend | GlStateBit::BlendFunc);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  SetClampedGlLineWidth(1.5f + progress * 4.0f);

  const float alpha = 0.35f + progress * 0.55f;
  DrawBlockOutline(outlineShader.get(), outlineVAO.Id(), mvp,
                   glm::vec4(0.25f, 0.25f, 0.25f, alpha));
  if (progress > 0.35f)
  {
    const glm::mat4 inset =
        viewProj * glm::translate(glm::mat4(1.0f), BlockCenter(*blockPos)) *
        glm::scale(glm::mat4(1.0f), glm::vec3(0.92f));
    DrawBlockOutline(outlineShader.get(), outlineVAO.Id(), inset,
                     glm::vec4(0.1f, 0.1f, 0.1f, alpha * 0.85f));
  }
}

} // namespace cutum
