#pragma once

#include "Test/Native/FpToolDepthReadback.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>

namespace cutum
{
inline int RunFpToolDepthReadbackStateFixture(const std::filesystem::path &output)
{
  constexpr int width = 8, height = 4;
  constexpr float nearDepth = .25f, farDepth = .75f, unreadDepth = -17.f;
  constexpr double tolerance = 4.0 / ((1u << 24) - 1u);
  constexpr std::array<GLint, 5> sentinelPack{8, 13, 2, 3, 1};
  const auto loaderErrors = ReadFpDepthGlErrors();
  GLint profile = 0, depthBits = 0, componentType = 0, samples = 0, sampleBuffers = 0,
        drawFbo = -1, readFbo = -1, viewport[4]{};
  glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &profile);
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
  glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFbo);
  glGetIntegerv(GL_SAMPLES, &samples);
  glGetIntegerv(GL_SAMPLE_BUFFERS, &sampleBuffers);
  glGetIntegerv(GL_VIEWPORT, viewport);
  if (drawFbo == 0)
  {
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_DEPTH,
                                          GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE, &depthBits);
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_DEPTH,
                                          GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &componentType);
  }
  const auto profileErrors = ReadFpDepthGlErrors();
  const auto *version = reinterpret_cast<const char *>(glGetString(GL_VERSION));
  const auto *renderer = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
  nlohmann::json report{
      {"schema", "fp-tool-depth-readback-state-driver.v1"}, {"status", "UNTESTED"},
      {"loader_errors", FpDepthErrorsJson(loaderErrors)},
      {"gl_profile", {{"version", version ? version : ""}, {"renderer", renderer ? renderer : ""},
                      {"context_mask", profile}, {"depth_bits", depthBits},
                      {"component_type", componentType}, {"samples", samples}, {"sample_buffers", sampleBuffers},
                      {"draw_framebuffer", drawFbo}, {"read_framebuffer", readFbo},
                      {"viewport", {viewport[0], viewport[1], viewport[2], viewport[3]}},
                      {"query_errors", FpDepthErrorsJson(profileErrors)}}}};
  if (loaderErrors.Truncated || !profileErrors.Clear() ||
      !(profile & GL_CONTEXT_CORE_PROFILE_BIT) || drawFbo != 0 || readFbo != 0 ||
      depthBits != 24 || componentType != GL_UNSIGNED_NORMALIZED || samples != 0 ||
      sampleBuffers != 0 || viewport[0] != 0 || viewport[1] != 0 ||
      viewport[2] < width || viewport[3] < height)
  {
    report["reason"] = "standalone Core D24 UNORM default framebuffer unavailable";
    if (!WriteExclusiveFpDepthJson(output, report))
      throw std::runtime_error("cannot write standalone FP depth profile receipt");
    return 77;
  }

  struct OwnedGl
  {
    GLuint Pack{0}, Incomplete{0};
    ~OwnedGl()
    {
      glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
      glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
      glDeleteFramebuffers(1, &Incomplete);
      glDeleteBuffers(1, &Pack);
    }
  } owned;
  const bool scissorEnabledBefore = glIsEnabled(GL_SCISSOR_TEST) == GL_TRUE;
  std::array<GLint, 4> scissorBefore{}, scissorAfter{};
  glGetIntegerv(GL_SCISSOR_BOX, scissorBefore.data());
  glDepthMask(GL_TRUE);
  glDisable(GL_SCISSOR_TEST);
  glClearDepth(farDepth);
  glClear(GL_DEPTH_BUFFER_BIT);
  glEnable(GL_SCISSOR_TEST);
  glScissor(0, 0, width / 2, height);
  glClearDepth(nearDepth);
  glClear(GL_DEPTH_BUFFER_BIT);
  glScissor(scissorBefore[0], scissorBefore[1], scissorBefore[2], scissorBefore[3]);
  if (scissorEnabledBefore)
    glEnable(GL_SCISSOR_TEST);
  else
    glDisable(GL_SCISSOR_TEST);
  glClearDepth(1.0);
  const bool scissorEnabledAfter = glIsEnabled(GL_SCISSOR_TEST) == GL_TRUE;
  glGetIntegerv(GL_SCISSOR_BOX, scissorAfter.data());
  report["fixture_scissor"] = {{"before", {{"enabled", scissorEnabledBefore}, {"box", scissorBefore}}},
                                {"after", {{"enabled", scissorEnabledAfter}, {"box", scissorAfter}}}};
  if (scissorEnabledBefore != scissorEnabledAfter || scissorBefore != scissorAfter)
  {
    report["status"] = "FAIL";
    report["reason"] = "fixture scissor state was not restored before the depth helper";
    report["fixture_setup_errors"] = FpDepthErrorsJson(ReadFpDepthGlErrors());
    if (!WriteExclusiveFpDepthJson(output, report))
      throw std::runtime_error("cannot write standalone FP depth fixture refusal");
    return 1;
  }

  std::array<uint8_t, 128> sentinel{}, before{}, afterGood{}, afterBad{};
  for (size_t i = 0; i < sentinel.size(); ++i)
    sentinel[i] = static_cast<uint8_t>(i * 37 + 11);
  glGenBuffers(1, &owned.Pack);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, owned.Pack);
  glBufferData(GL_PIXEL_PACK_BUFFER, sentinel.size(), sentinel.data(), GL_STREAM_READ);
  for (size_t i = 0; i < sentinelPack.size(); ++i)
    glPixelStorei(FpDepthPackFields[i], sentinelPack[i]);
  glGetBufferSubData(GL_PIXEL_PACK_BUFFER, 0, before.size(), before.data());
  const auto setup = ReadFpDepthGlErrors();

  std::array<float, width * height> positive{}, negative{};
  positive.fill(unreadDepth);
  negative.fill(unreadDepth);
  const auto accepted = ReadFpToolDepth(0, 0, 0, width, height, positive.data());
  glGetBufferSubData(GL_PIXEL_PACK_BUFFER, 0, afterGood.size(), afterGood.data());
  const auto positiveInspect = ReadFpDepthGlErrors();

  glGenFramebuffers(1, &owned.Incomplete);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, owned.Incomplete);
  const auto incompleteStatus = glCheckFramebufferStatus(GL_READ_FRAMEBUFFER);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
  const auto negativeSetup = ReadFpDepthGlErrors();
  const auto refused = ReadFpToolDepth(owned.Incomplete, 0, 0, width, height, negative.data());
  glGetBufferSubData(GL_PIXEL_PACK_BUFFER, 0, afterBad.size(), afterBad.data());
  const auto negativeInspect = ReadFpDepthGlErrors();

  bool pixelsCorrect = true;
  for (size_t i = 0; i < positive.size(); ++i)
  {
    const float expected = i % width < width / 2 ? nearDepth : farDepth;
    pixelsCorrect &= std::isfinite(positive[i]) && std::abs(positive[i] - expected) <= tolerance;
  }
  const bool noFailedPixels = std::all_of(negative.begin(), negative.end(),
      [unreadDepth](float value) { return value == unreadDepth; });
  const FpDepthGlState seeded{0, static_cast<GLint>(owned.Pack), sentinelPack};
  const bool glReadRefused = !refused.Accepted() && refused.ReadAttempted &&
      refused.Setup.Clear() && refused.StateRestored() && !refused.Read.Truncated &&
      refused.Read.Count == 1 && refused.Read.Codes[0] == GL_INVALID_FRAMEBUFFER_OPERATION;
  const bool passed = owned.Pack && owned.Incomplete && setup.Clear() && positiveInspect.Clear() &&
      negativeSetup.Clear() && negativeInspect.Clear() && accepted.Accepted() &&
      accepted.Before == seeded && refused.Before == seeded && glReadRefused &&
      incompleteStatus == GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT && pixelsCorrect &&
      noFailedPixels && sentinel == before && before == afterGood && before == afterBad;

  report["status"] = passed ? "PASS" : "FAIL";
  report["fixture"] = {{"width", width}, {"height", height}, {"depth_tolerance", tolerance}};
  report["seeded_state"] = FpDepthStateJson(seeded);
  report["fixture_setup_errors"] = FpDepthErrorsJson(setup);
  report["sentinel_before"] = before;
  report["positive"] = {{"source_framebuffer", 0}, {"readback", FpDepthReadbackJson(accepted)},
                          {"payload", positive}, {"sentinel_after", afterGood},
                          {"inspection_errors", FpDepthErrorsJson(positiveInspect)}};
  report["negative"] = {{"source_framebuffer", owned.Incomplete}, {"source_status", incompleteStatus},
                          {"setup_errors", FpDepthErrorsJson(negativeSetup)},
                          {"readback", FpDepthReadbackJson(refused)},
                          {"unmodified_client_sentinel", negative}, {"sentinel_after", afterBad},
                          {"inspection_errors", FpDepthErrorsJson(negativeInspect)}};
  if (!WriteExclusiveFpDepthJson(output, report))
    throw std::runtime_error("cannot write standalone FP depth state receipt");
  if (passed)
    std::cout << "FP tool depth readback state PASS\n";
  else
    std::cerr << "FP tool depth readback state FAIL; see " << output << '\n';
  return passed ? 0 : 1;
}
} // namespace cutum
