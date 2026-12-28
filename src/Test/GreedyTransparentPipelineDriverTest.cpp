#include "Blocks/BlockRegistry.h"
#include "Core/Platform/Log.h"
#include "Gpu/GlIncludes.h"
#include "Gpu/RenderBackendCaps.h"
#include "Render/Mesh/ChunkMeshCache.h"
#include "Render/Pipeline/GreedyTransparentPipeline.h"

#include <GLFW/glfw3.h>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>

using cutum::GreedyBatchRef;
using cutum::GreedyShaderMode;
using cutum::GreedyTransparentDrawContext;
using cutum::GreedyTransparentSettings;
using cutum::IUGreedyTransparentBackend;
using cutum::RenderBackendCaps;
using cutum::UBlockRegistry;
using cutum::UChunkMeshCache;
using cutum::UGreedyTransparentPipeline;
using cutum::UTextureCube;

namespace
{

struct RecordedTransparentPass
{
  GreedyShaderMode Mode{GreedyShaderMode::TransparentColor};
  float ShellAlpha{0.0f};
  bool StencilEnabled{false};
  bool BlendEnabled{false};
  bool CullEnabled{false};
  bool ColorWrite{false};
  bool DepthWrite{false};
  GLint DepthFunc{0};
  GLint StencilFunc{0};
  GLint StencilRef{0};
};

class RecordingTransparentBackend final : public IUGreedyTransparentBackend
{
public:
  int PrepareCount{0};
  std::vector<RecordedTransparentPass> Passes;

  void PrepareTransparent(const GreedyTransparentDrawContext &) override
  {
    ++PrepareCount;
  }

  void DrawPreparedTransparent(GreedyShaderMode mode,
                               float shellAlpha) override
  {
    RecordedTransparentPass rec{};
    rec.Mode = mode;
    rec.ShellAlpha = shellAlpha;
    rec.StencilEnabled = glIsEnabled(GL_STENCIL_TEST) == GL_TRUE;
    rec.BlendEnabled = glIsEnabled(GL_BLEND) == GL_TRUE;
    rec.CullEnabled = glIsEnabled(GL_CULL_FACE) == GL_TRUE;
    GLboolean colorMask[4]{};
    glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
    rec.ColorWrite = colorMask[0] == GL_TRUE;
    GLboolean depthMask = GL_FALSE;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
    rec.DepthWrite = depthMask == GL_TRUE;
    glGetIntegerv(GL_DEPTH_FUNC, &rec.DepthFunc);
    glGetIntegerv(GL_STENCIL_FUNC, &rec.StencilFunc);
    glGetIntegerv(GL_STENCIL_REF, &rec.StencilRef);
    Passes.push_back(rec);
  }
};

struct HiddenGlWindow
{
  GLFWwindow *Window{nullptr};

  bool Init()
  {
    if (!glfwInit())
    {
      return false;
    }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_STENCIL_BITS, 8);
    Window = glfwCreateWindow(64, 64, "greedy_transparent_pipeline_driver_test",
                              nullptr, nullptr);
    if (!Window)
    {
      glfwTerminate();
      return false;
    }
    glfwMakeContextCurrent(Window);
    glewExperimental = GL_TRUE;
    if (glewInit() != GLEW_OK)
    {
      glfwDestroyWindow(Window);
      Window = nullptr;
      glfwTerminate();
      return false;
    }
    while (glGetError() != GL_NO_ERROR)
    {
    }
    return true;
  }

  ~HiddenGlWindow()
  {
    if (Window)
    {
      glfwDestroyWindow(Window);
      glfwTerminate();
    }
  }
};

int gFailures = 0;

void Expect(bool cond, const char *msg)
{
  if (!cond)
  {
    std::cerr << "FAIL [greedy_transparent_pipeline_driver_test]: " << msg
              << std::endl;
    ++gFailures;
  }
}

} // namespace

int main()
{
  cutum::CubatariumSetSuppressErrorDialogs(true);
  HiddenGlWindow gl;
  if (!gl.Init())
  {
    std::cerr << "greedy_transparent_pipeline_driver_test: no GL context (skip)"
              << std::endl;
    return 77;
  }

  // Create an explicit FBO with a guaranteed 8-bit stencil attachment so the
  // 3-pass stencil path is deterministic across desktop drivers.
  GLuint fbo = 0, colorTex = 0, depthStencilRbo = 0;
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glGenTextures(1, &colorTex);
  glBindTexture(GL_TEXTURE_2D, colorTex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               nullptr);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         colorTex, 0);
  glGenRenderbuffers(1, &depthStencilRbo);
  glBindRenderbuffer(GL_RENDERBUFFER, depthStencilRbo);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, 64, 64);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
                            GL_RENDERBUFFER, depthStencilRbo);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
  {
    std::cerr << "FBO incomplete" << std::endl;
    return 77;
  }

  UChunkMeshCache cache;
  std::vector<GreedyBatchRef> refs;
  UBlockRegistry registry(nullptr, nullptr);
  std::map<size_t, UTextureCube> textures;
  GreedyTransparentDrawContext ctx{cache,      refs,      glm::mat4(1.0f), 1, 1,
                                   glm::vec3(0.0f), registry, textures};
  GreedyTransparentSettings settings;
  settings.shellAlpha = 0.72f;
  settings.logPassNames = false;

  // Case 1: Desktop stencil 3-pass path (ShellDepth -> BehindShell -> ShellSurface).
  RenderBackendCaps caps{};
  caps.PreferSinglePassTransparent = false;
  cutum::SetActiveRenderBackendCaps(caps);

  RecordingTransparentBackend stencilBackend;
  UGreedyTransparentPipeline::Draw(stencilBackend, ctx, settings);
  Expect(stencilBackend.PrepareCount == 1,
         "3-pass calls PrepareTransparent once");
  Expect(stencilBackend.Passes.size() == 3,
         "desktop stencil FBO executes 3 transparent passes");
  if (stencilBackend.Passes.size() == 3)
  {
    Expect(stencilBackend.Passes[0].Mode == GreedyShaderMode::ShellDepthPrepass &&
               stencilBackend.Passes[0].StencilEnabled &&
               !stencilBackend.Passes[0].ColorWrite &&
               stencilBackend.Passes[0].DepthWrite &&
               stencilBackend.Passes[0].DepthFunc == GL_LESS &&
               stencilBackend.Passes[0].StencilFunc == GL_ALWAYS,
           "pass 0 is ShellDepthPrepass (depthWrite, GL_LESS, stencil ALWAYS)");
    Expect(stencilBackend.Passes[1].Mode == GreedyShaderMode::TransparentColor &&
               stencilBackend.Passes[1].StencilEnabled &&
               stencilBackend.Passes[1].ColorWrite &&
               !stencilBackend.Passes[1].DepthWrite &&
               stencilBackend.Passes[1].DepthFunc == GL_GREATER &&
               stencilBackend.Passes[1].StencilFunc == GL_EQUAL &&
               stencilBackend.Passes[1].StencilRef == 1,
           "pass 1 is BehindShell (colorWrite, GL_GREATER, stencil == 1)");
    Expect(stencilBackend.Passes[2].Mode == GreedyShaderMode::TransparentColor &&
               stencilBackend.Passes[2].StencilEnabled &&
               stencilBackend.Passes[2].ColorWrite &&
               !stencilBackend.Passes[2].DepthWrite &&
               stencilBackend.Passes[2].DepthFunc == GL_LEQUAL &&
               stencilBackend.Passes[2].StencilFunc == GL_EQUAL &&
               stencilBackend.Passes[2].StencilRef == 1 &&
               std::abs(stencilBackend.Passes[2].ShellAlpha - 0.72f) < 1e-5f,
           "pass 2 is ShellSurface (GL_LEQUAL, stencil == 1, forwarded shellAlpha)");
  }

  // Case 2: Single-pass fallback when PreferSinglePassTransparent is enabled.
  caps.PreferSinglePassTransparent = true;
  cutum::SetActiveRenderBackendCaps(caps);

  RecordingTransparentBackend singleBackend;
  UGreedyTransparentPipeline::Draw(singleBackend, ctx, settings);
  Expect(singleBackend.PrepareCount == 1,
         "single-pass calls PrepareTransparent once");
  Expect(singleBackend.Passes.size() == 1,
         "PreferSinglePassTransparent executes exactly 1 pass");
  if (singleBackend.Passes.size() == 1)
  {
    Expect(singleBackend.Passes[0].Mode == GreedyShaderMode::TransparentColor &&
               !singleBackend.Passes[0].StencilEnabled &&
               singleBackend.Passes[0].ColorWrite &&
               !singleBackend.Passes[0].DepthWrite &&
               singleBackend.Passes[0].BlendEnabled &&
               !singleBackend.Passes[0].CullEnabled,
           "single-pass runs TransparentColor with blend on, stencil/depthWrite/cull off");
  }

  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteRenderbuffers(1, &depthStencilRbo);
  glDeleteTextures(1, &colorTex);
  glDeleteFramebuffers(1, &fbo);
  Expect(glGetError() == GL_NO_ERROR, "no GL errors during pipeline driver test");

  if (gFailures != 0)
  {
    std::cerr << gFailures << " failure(s)" << std::endl;
    return 1;
  }
  std::cout << "greedy_transparent_pipeline_driver_test: PASS" << std::endl;
  return 0;
}
