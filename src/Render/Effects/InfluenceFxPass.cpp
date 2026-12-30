#include "Render/Effects/InfluenceFxPass.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#include "Render/Pipeline/GlVertexBufferScope.h"
#include "Render/Effects/InfluenceFxSystem.h"
#include "Gpu/GlIncludes.h"
#include "Render/Engine/ShaderManager.h"
#include "Render/Pipeline/GlStateScope.h"
#include <algorithm>
#include <iostream>
#include <array>

namespace cutum
{

using InfluenceLineBatch = std::array<float, 6 * 64>;

bool UInfluenceFxPass::InitShaders(
    const std::shared_ptr<UShaderManager> &shader_manager)
{
  if (!shader_manager)
  {
    return false;
  }
  LineShader = shader_manager->CreateShader(
      "influence_fx_line", "shaders/vshader.glsl", "shaders/fshader_2d.glsl");
  if (!LineShader || !LineShader->IsValid())
  {
    std::cerr << "Failed to create influence_fx_line shader" << std::endl;
    return false;
  }
  return EnsureLineBuffers();
}

void UInfluenceFxPass::DestroyGpuResources()
{
  RetireVertexBuffers(LineVao, {&LineVbo});
  LineShader.reset();
}

void UInfluenceFxPass::InspectGpuBuffers(TerrainGpuBufferCensus &out) const
{
  out.Add(TerrainGpuBufferRole::InfluenceLines, LineVbo);
}

bool UInfluenceFxPass::EnsureLineBuffers()
{
  if (LineVao != 0)
  {
    return true;
  }
  const GlVertexBufferScope restore;
  glGenVertexArrays(1, &LineVao);
  glGenBuffers(1, &LineVbo);
  if (!LineVao || !LineVbo)
  {
    RetireVertexBuffers(LineVao, {&LineVbo});
    return false;
  }
  glBindVertexArray(LineVao);
  glBindBuffer(GL_ARRAY_BUFFER, LineVbo);
  glBufferData(GL_ARRAY_BUFFER, sizeof(InfluenceLineBatch), nullptr, GL_DYNAMIC_DRAW);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float),
                        reinterpret_cast<void *>(0));
  glEnableVertexAttribArray(0);
  if (glGetError() != GL_NO_ERROR)
  {
    RetireVertexBuffers(LineVao, {&LineVbo});
    return false;
  }
  return true;
}

void UInfluenceFxPass::UpdateAndRender(const glm::mat4 &view_proj, float dt)
{
  UInfluenceFxSystem &fx = UInfluenceFxSystem::Get();
  fx.Update(dt);
  const auto &beams = fx.GetBeams();
  const auto &bursts = fx.GetBursts();
  if ((beams.empty() && bursts.empty()) || !LineShader ||
      !LineShader->IsValid() || !EnsureLineBuffers())
  {
    return;
  }

  const GlVertexBufferScope restore;
  glBindVertexArray(LineVao);
  glBindBuffer(GL_ARRAY_BUFFER, LineVbo);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE);
  SetClampedGlLineWidth(2.5f);

  LineShader->Use();
  LineShader->SetMat4("mvp_matrix", view_proj);
  // fshader.glsl may use `color` uniform like outline path.
  LineShader->SetVec4("color", glm::vec4(1.f, 0.75f, 0.3f, 0.85f));

  // Keep the original 64-line store and submit the sequence in order.
  InfluenceLineBatch verts;
  size_t used = 0;
  auto flush = [&]() {
    if (!used)
      return true;
    glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(used * sizeof(float)), verts.data());
    if (glGetError() != GL_NO_ERROR)
      return false;
    glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(used / 3));
    used = 0;
    return true;
  };
  auto push_line = [&](const glm::vec3 &a, const glm::vec3 &b) {
    if (used == verts.size() && !flush())
      return false;
    for (float value : {a.x, a.y, a.z, b.x, b.y, b.z})
      verts[used++] = value;
    return true;
  };

  bool ready = true;
  for (const InfluenceFxBeam &b : beams)
    if (!(ready = push_line(b.From, b.To)))
      break;
  for (const InfluenceFxBurst &p : bursts)
  {
    if (!ready)
      break;
    const float s = 0.15f + 0.25f * (1.f - p.Life / p.LifeMax);
    ready = push_line(p.Pos + glm::vec3(-s, 0.f, 0.f), p.Pos + glm::vec3(s, 0.f, 0.f)) &&
            push_line(p.Pos + glm::vec3(0.f, -s, 0.f), p.Pos + glm::vec3(0.f, s, 0.f));
  }
  if (ready)
    flush();
  LineShader->Unuse();
  glDisable(GL_BLEND);
}

} // namespace cutum
