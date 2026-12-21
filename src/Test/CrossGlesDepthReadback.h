#pragma once

#include "Render/Engine/ShaderManager.h"
#include "Render/GlIncludes.h"
#include <array>
#include <cstdint>
#include <cstring>

namespace cutum::test::cross_material_reference
{
/// Reads the fixture's actual single-sample D24 attachment through an
/// independent RGBA32UI target. Keep the exact sampled float through readback.
template <size_t Width>
class GlesDepthReadback
{
public:
  GlesDepthReadback() = default;
  GlesDepthReadback(const GlesDepthReadback &) = delete;
  GlesDepthReadback &operator=(const GlesDepthReadback &) = delete;

  bool Initialize(GLuint depth, GLuint sourceFramebuffer)
  {
    GLint bits = 0, component = 0, attachment = 0;
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                                          GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE, &bits);
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                                          GL_FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE, &component);
    glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                                          GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &attachment);
    if (glGetError() != GL_NO_ERROR || bits != 24 || component != GL_UNSIGNED_NORMALIZED ||
        static_cast<GLuint>(attachment) != depth)
      return false;
    SourceDepth = depth;
    SourceFramebuffer = sourceFramebuffer;
    if (!Program.CreateFromStrings(R"(#version 300 es
void main() {
    vec2 corner = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
})", R"(#version 300 es
precision highp float;
precision highp int;
uniform highp sampler2D uDepth;
layout(location = 0) out highp uvec4 encoded;
void main() {
    highp float d = texelFetch(uDepth, ivec2(gl_FragCoord.xy), 0).r;
    // Re-quantizing to D24 can add an extra unit at the midpoint if
    // d * 16777215.0 + 0.5 is contracted to a single multiply-add.
    encoded = uvec4(floatBitsToUint(d), 0u, 0u, 255u);
})"))
      return false;
    const State previous = State::Capture();
    if (glGetError() != GL_NO_ERROR || previous.DrawFramebuffer != static_cast<GLint>(sourceFramebuffer))
      return false;
    bool complete = false;
    {
      const Restore restore{previous};
      glGenVertexArrays(1, &VertexArray);
      glGenTextures(1, &Encoded);
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, Encoded);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI, static_cast<GLsizei>(Width), 1,
                   0, GL_RGBA_INTEGER, GL_UNSIGNED_INT, nullptr);
      glGenFramebuffers(1, &Framebuffer);
      glBindFramebuffer(GL_FRAMEBUFFER, Framebuffer);
      glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, Encoded, 0);
      complete = VertexArray && Encoded && Framebuffer &&
                 glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }
    return complete && Restored(previous);
  }

  bool Read(std::array<float, Width> &depths)
  {
    const State previous = State::Capture();
    if (glGetError() != GL_NO_ERROR || !Framebuffer ||
        previous.DrawFramebuffer != static_cast<GLint>(SourceFramebuffer))
      return false;
    std::array<uint32_t, Width * 4> rgba{};
    GLenum readError = GL_NO_ERROR;
    {
      const Restore restore{previous};
      glBindFramebuffer(GL_FRAMEBUFFER, Framebuffer);
      glViewport(0, 0, static_cast<GLsizei>(Width), 1);
      glDisable(GL_DEPTH_TEST);
      glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, SourceDepth);
      glBindSampler(0, 0);
      glBindVertexArray(VertexArray);
      Program.Use();
      Program.SetInt("uDepth", 0);
      glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
      glPixelStorei(GL_PACK_ALIGNMENT, 1);
      glPixelStorei(GL_PACK_ROW_LENGTH, 0);
      glPixelStorei(GL_PACK_SKIP_ROWS, 0);
      glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
      const GLuint clear[4]{};
      glClearBufferuiv(GL_COLOR, 0, clear); // Each covered texel must overwrite the alpha sentinel.
      glDrawArrays(GL_TRIANGLES, 0, 3);
      glReadPixels(0, 0, static_cast<GLsizei>(Width), 1, GL_RGBA_INTEGER, GL_UNSIGNED_INT, rgba.data());
      readError = glGetError();
    }
    if (!Restored(previous) || readError != GL_NO_ERROR)
      return false;
    for (size_t i = 0; i < Width; ++i)
    {
      if (rgba[i * 4 + 3] != 255)
        return false;
      static_assert(sizeof(float) == sizeof(uint32_t));
      std::memcpy(&depths[i], &rgba[i * 4], sizeof(float));
    }
    return true;
  }

  ~GlesDepthReadback()
  {
    if (Framebuffer) glDeleteFramebuffers(1, &Framebuffer);
    if (Encoded) glDeleteTextures(1, &Encoded);
    if (VertexArray) glDeleteVertexArrays(1, &VertexArray);
  }

private:
  struct State
  {
    GLint DrawFramebuffer{}, ReadFramebuffer{}, Program{}, Vao{}, ActiveUnit{};
    GLint UnitZeroTexture{}, Sampler{}, PackBuffer{};
    std::array<GLint, 4> Viewport{}, Pack{};
    std::array<GLboolean, 4> ColorWrite{};
    GLboolean DepthTest{};

    static State Capture()
    {
      State result;
      glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &result.DrawFramebuffer);
      glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &result.ReadFramebuffer);
      glGetIntegerv(GL_CURRENT_PROGRAM, &result.Program);
      glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &result.Vao);
      glGetIntegerv(GL_ACTIVE_TEXTURE, &result.ActiveUnit);
      glActiveTexture(GL_TEXTURE0);
      glGetIntegerv(GL_TEXTURE_BINDING_2D, &result.UnitZeroTexture);
      glGetIntegerv(GL_SAMPLER_BINDING, &result.Sampler);
      glActiveTexture(static_cast<GLenum>(result.ActiveUnit));
      glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &result.PackBuffer);
      glGetIntegerv(GL_VIEWPORT, result.Viewport.data());
      glGetIntegerv(GL_PACK_ALIGNMENT, &result.Pack[0]);
      glGetIntegerv(GL_PACK_ROW_LENGTH, &result.Pack[1]);
      glGetIntegerv(GL_PACK_SKIP_ROWS, &result.Pack[2]);
      glGetIntegerv(GL_PACK_SKIP_PIXELS, &result.Pack[3]);
      glGetBooleanv(GL_COLOR_WRITEMASK, result.ColorWrite.data());
      result.DepthTest = glIsEnabled(GL_DEPTH_TEST);
      return result;
    }

    bool operator==(const State &b) const
    {
      return DrawFramebuffer == b.DrawFramebuffer && ReadFramebuffer == b.ReadFramebuffer &&
             Program == b.Program && Vao == b.Vao && ActiveUnit == b.ActiveUnit &&
             UnitZeroTexture == b.UnitZeroTexture && Sampler == b.Sampler && PackBuffer == b.PackBuffer &&
             Viewport == b.Viewport && Pack == b.Pack && ColorWrite == b.ColorWrite && DepthTest == b.DepthTest;
    }
  };

  struct Restore
  {
    const State &Previous;
    ~Restore()
    {
      glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(Previous.DrawFramebuffer));
      glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(Previous.ReadFramebuffer));
      glUseProgram(static_cast<GLuint>(Previous.Program));
      glBindVertexArray(static_cast<GLuint>(Previous.Vao));
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(Previous.UnitZeroTexture));
      glBindSampler(0, static_cast<GLuint>(Previous.Sampler));
      glActiveTexture(static_cast<GLenum>(Previous.ActiveUnit));
      glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(Previous.PackBuffer));
      glViewport(Previous.Viewport[0], Previous.Viewport[1], Previous.Viewport[2], Previous.Viewport[3]);
      glPixelStorei(GL_PACK_ALIGNMENT, Previous.Pack[0]);
      glPixelStorei(GL_PACK_ROW_LENGTH, Previous.Pack[1]);
      glPixelStorei(GL_PACK_SKIP_ROWS, Previous.Pack[2]);
      glPixelStorei(GL_PACK_SKIP_PIXELS, Previous.Pack[3]);
      glColorMask(Previous.ColorWrite[0], Previous.ColorWrite[1], Previous.ColorWrite[2], Previous.ColorWrite[3]);
      if (Previous.DepthTest) glEnable(GL_DEPTH_TEST);
      else glDisable(GL_DEPTH_TEST);
    }
  };

  static bool Restored(const State &previous)
  {
    const auto actual = State::Capture();
    return glGetError() == GL_NO_ERROR && actual == previous;
  }

  UShaderProgram Program;
  GLuint SourceDepth{}, SourceFramebuffer{}, Encoded{}, Framebuffer{}, VertexArray{};
};
} // namespace cutum::test::cross_material_reference
