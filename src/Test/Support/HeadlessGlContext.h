#pragma once

#include "Gpu/GlIncludes.h"
#include <GLFW/glfw3.h>

namespace cutum::test
{

struct HeadlessGlOptions
{
  int Major{3};
  int Minor{3};
  bool Gles{false};
  bool RequireCompute{false};
  int Width{32};
  int Height{32};
  int DepthBits{-1};
  int Samples{-1};
  const char *Title{"Cubatarium headless GL test"};
};

/// RAII desktop GLFW + GLEW offscreen context for GPU driver tests.
/// Callers return exit code 77 (CTest SKIP_RETURN_CODE) when Init() returns
/// false.
class UScopedHeadlessGlContext
{
public:
  UScopedHeadlessGlContext() = default;
  UScopedHeadlessGlContext(const UScopedHeadlessGlContext &) = delete;
  UScopedHeadlessGlContext &
  operator=(const UScopedHeadlessGlContext &) = delete;

  ~UScopedHeadlessGlContext() { Reset(); }

  bool Init(const HeadlessGlOptions &opts = {})
  {
    Reset();
    if (!glfwInit())
    {
      return false;
    }
    GlfwInitialized = true;
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CLIENT_API,
                   opts.Gles ? GLFW_OPENGL_ES_API : GLFW_OPENGL_API);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, opts.Major);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, opts.Minor);
    glfwWindowHint(GLFW_OPENGL_PROFILE, opts.Gles ? GLFW_OPENGL_ANY_PROFILE
                                                  : GLFW_OPENGL_CORE_PROFILE);
    if (opts.DepthBits >= 0)
    {
      glfwWindowHint(GLFW_DEPTH_BITS, opts.DepthBits);
    }
    if (opts.Samples >= 0)
    {
      glfwWindowHint(GLFW_SAMPLES, opts.Samples);
    }
    Window = glfwCreateWindow(opts.Width, opts.Height,
                              opts.Title ? opts.Title : "Cubatarium GL test",
                              nullptr, nullptr);
    if (!Window)
    {
      Reset();
      return false;
    }
    glfwMakeContextCurrent(Window);
    glewExperimental = GL_TRUE;
    if (glewInit() != GLEW_OK)
    {
      Reset();
      return false;
    }
    while (glGetError() != GL_NO_ERROR)
    {
    }
    if (opts.RequireCompute &&
        (!glDispatchCompute || !glMemoryBarrier || !glBindBufferBase))
    {
      Reset();
      return false;
    }
    return true;
  }

  GLFWwindow *GetWindow() const noexcept { return Window; }

  /// Release window ownership when a callee destroys the window itself
  /// (GLFW will still be terminated on destruction unless KeepGlfwAlive).
  GLFWwindow *DetachWindow() noexcept
  {
    GLFWwindow *detached = Window;
    Window = nullptr;
    return detached;
  }

  void Reset() noexcept
  {
    if (Window)
    {
      glfwDestroyWindow(Window);
      Window = nullptr;
    }
    if (GlfwInitialized)
    {
      glfwTerminate();
      GlfwInitialized = false;
    }
  }

private:
  GLFWwindow *Window{nullptr};
  bool GlfwInitialized{false};
};

} // namespace cutum::test
