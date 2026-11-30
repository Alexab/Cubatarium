#pragma once

#include "Render/GlIncludes.h"
#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <cstddef>

namespace cutum
{
struct EffectBillboardFieldAudit
{
  size_t Issues{};
  unsigned Program{}, Texture{};
  int ActiveUnit{-1}, SamplerUnit{-1};
  float LitEnabled{-1.f};
  float MinAmbient{}, DayFactor{}, NightFactor{}, SkyScale{};
  glm::vec2 Light{-1.f};
  glm::vec4 Tint{0.f};
  glm::mat4 Mvp{0.f};
  bool UniformsPresent{}, FramebufferSrgb{};
};

class UEffectBillboardFieldAuditScope
{
public:
  explicit UEffectBillboardFieldAuditScope(EffectBillboardFieldAudit *audit) noexcept
      : Previous(Current) { Current = audit; }
  ~UEffectBillboardFieldAuditScope() { Current = Previous; }
  UEffectBillboardFieldAuditScope(const UEffectBillboardFieldAuditScope &) = delete;
  UEffectBillboardFieldAuditScope &operator=(const UEffectBillboardFieldAuditScope &) = delete;
  static inline thread_local EffectBillboardFieldAudit *Current{};
private:
  EffectBillboardFieldAudit *Previous;
};

/// Called after the ordinary effect draw, before its lighting state restore.
inline void RecordEffectBillboardFieldIssue()
{
  auto *audit = UEffectBillboardFieldAuditScope::Current;
  if (!audit)
    return;
  ++audit->Issues;
  GLint program{}, texture{}, unit{};
  glGetIntegerv(GL_CURRENT_PROGRAM, &program);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
  audit->Program = program;
  audit->Texture = texture;
  audit->ActiveUnit = unit - GL_TEXTURE0;
#ifdef GL_FRAMEBUFFER_SRGB
  audit->FramebufferSrgb = glIsEnabled(GL_FRAMEBUFFER_SRGB) == GL_TRUE;
#endif
  audit->UniformsPresent = program > 0;
  const auto location = [&](const char *name)
  {
    const auto value = program > 0 ? glGetUniformLocation(program, name) : -1;
    audit->UniformsPresent &= value >= 0;
    return value;
  };
  const auto read = [&](const char *name, float *value)
  {
    if (const auto index = location(name); index >= 0)
      glGetUniformfv(program, index, value);
  };
  read("uCreatureLitEnabled", &audit->LitEnabled);
  read("uEnvMinAmbient", &audit->MinAmbient);
  read("uEnvDayFactor", &audit->DayFactor);
  read("uEnvNightFactor", &audit->NightFactor);
  read("uEnvSkyLightScale", &audit->SkyScale);
  read("uCreatureLight", glm::value_ptr(audit->Light));
  read("uTint", glm::value_ptr(audit->Tint));
  read("mvp_matrix", glm::value_ptr(audit->Mvp));
  if (const auto index = location("texture0"); index >= 0)
    glGetUniformiv(program, index, &audit->SamplerUnit);
}
} // namespace cutum
