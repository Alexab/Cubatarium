#ifndef STARTUP_PROGRESS_H
#define STARTUP_PROGRESS_H

#include "App/Platform/IUPlatformWindow.h"
#include "Core/Memory/StlSourceStorage.h"
#include "Core/UiPump.h"
#include "Core/Utf8Util.h"
#include "Gpu/GlIncludes.h"
#include "Render/Engine/TextRenderer.h"
#if !defined(__ANDROID__)
#include "App/Platform/DesktopPlatformWindow.h"
#endif
#include <algorithm>
#include <charconv>
#include <glm/glm.hpp>
#include <string>
#include <string_view>
#include <typeinfo>

namespace cutum
{

// The launcher outlives this borrowed handler. Keep its only dynamic text
// storage stable across PollEvents, all catalog phases and texture upload.
class StartupProgress final
{
  IUPlatformWindow &window;
  UTextRenderer &renderer;
  std::string line;

  bool Paint(const char *label, float fraction)
  {
    window.PollEvents();
    const auto size = window.GetFramebufferSize();
    if (size.x <= 0 || size.y <= 0)
      return false;
    renderer.SetWindowSize(size.x, size.y);
    glViewport(0, 0, size.x, size.y);
    glClearColor(0.06f, 0.07f, 0.09f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    const float h = static_cast<float>(size.y);
    renderer.RenderTextCentered("Cubatarium", h * 0.58f, 1.6f);
    const std::string_view text = label ? label : "Loading";
    const std::string_view clipped = Utf8::TruncateBytes(text, size_t{48});
    line.assign(clipped.data(), clipped.size());
    if (fraction >= 0)
    {
      char digits[4];
      const auto percent =
          static_cast<int>((std::min)(fraction, 1.0f) * 100.0f);
      const auto end = std::to_chars(digits, digits + sizeof(digits), percent).ptr;
      line.push_back(' ');
      line.append(digits, end);
      line.push_back('%');
    }
    renderer.RenderTextCentered(line, h * 0.46f, 0.8f,
                                glm::vec3(0.7f, 0.75f, 0.8f));
    window.SwapBuffers();
    return true;
  }

public:
  StartupProgress(IUPlatformWindow &w, UTextRenderer &t)
      : window(w), renderer(t)
  {
    line.reserve(64);
    StlSourceStorage storage;
    storage.Text(line);
    size_t bytes = 0;
#if !defined(__ANDROID__)
    if (typeid(w) == typeid(UDesktopPlatformWindow) &&
        storage.bytes.supported && !storage.bytes.overflow)
      bytes = storage.bytes.requested;
#endif
    UBlockingWorkPump::Attach(
        this,
        [](void *ctx, const char *label, float fraction)
        { return static_cast<StartupProgress *>(ctx)->Paint(label, fraction); },
        bytes);
    try
    {
      UBlockingWorkPump::Pump("Starting");
    }
    catch (...)
    {
      UBlockingWorkPump::Clear();
      throw;
    }
  }
  StartupProgress(const StartupProgress &) = delete;
  StartupProgress &operator=(const StartupProgress &) = delete;
  ~StartupProgress() { UBlockingWorkPump::Clear(); }
};

} // namespace cutum

#endif
