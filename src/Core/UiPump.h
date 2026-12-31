#ifndef UIPUMP_H
#define UIPUMP_H

#include <chrono>
#include <cstdint>
#include <functional>

namespace cutum
{

/// Keeps the window alive during unavoidable long blocking work on the main
/// thread (startup, resource pack application). Whoever owns the window
/// installs a handler once; long loops call Pump() as they make progress. The
/// handler only runs while installed and at most every `MinIntervalMs`, so
/// calling Pump() from a hot loop is cheap. With no handler it is a no-op.
class UBlockingWorkPump
{
public:
  using Handler = std::function<void(const char *label, float fraction)>;

  static void Install(Handler handler, double min_interval_ms = 33.0)
  {
    Clear();
    State &s = Get();
    s.Fn = std::move(handler);
    s.MinIntervalMs = min_interval_ms;
    s.Last = std::chrono::steady_clock::time_point{};
  }

  static void Clear()
  {
    auto &s=Get();
    if (s.Epoch) ++s.Epoch;
    s.Draw=nullptr;
    s.Context=nullptr;
    s.Bytes=s.Calls=s.Frames=0;
    s.Fn=nullptr;
  }

  // A foreign handler can perform arbitrary work. Source qualification may
  // inspect its presence without copying, invoking or disabling the handler.
  static bool HasInstalledHandler() noexcept { return Get().Draw || Get().Fn; }

  // Only a borrowed launcher renderer or an empty slot can be measured.
  struct Source
  {
    uint64_t epoch{};
    size_t bytes{},calls{},frames{};
    bool Current() const noexcept
    {
      const auto now=ReadSource();
      return epoch && epoch==now.epoch && bytes==now.bytes;
    }
  };
  static Source ReadSource() noexcept
  {
    const auto &s=Get();
    if (s.InHandler || s.Fn || (s.Draw && !s.Bytes)) return {};
    return {s.Epoch,s.Bytes,s.Calls,s.Frames};
  }

  /// `fraction` < 0 means "unknown".
  static void Pump(const char *label, float fraction = -1.0f)
  {
    State &s = Get();
    if ((!s.Fn && !s.Draw) || s.InHandler)
    {
      return;
    }
    if (s.Draw) ++s.Calls;
    const auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration<double, std::milli>(now - s.Last).count() <
        s.MinIntervalMs)
    {
      return;
    }
    s.Last = now;
    s.InHandler = true;
    struct ResetHandlerFlag {bool &Flag;~ResetHandlerFlag(){Flag=false;}} reset{s.InHandler};
    if (s.Draw)
    {
      const auto epoch=s.Epoch;
      if (s.Draw(s.Context,label,fraction) && epoch==s.Epoch) ++s.Frames;
    }
    else s.Fn(label, fraction);
  }

private:
  friend class StartupProgress;
  using Paint=bool (*)(void *,const char *,float);
  static void Attach(void *context,Paint draw,size_t bytes)
  {
    Clear();
    auto &s=Get();
    s.Draw=draw;
    s.Context=context;
    s.Bytes=bytes;
    s.Last={};
    s.MinIntervalMs=33.0;
  }
  struct State
  {
    Paint Draw{};
    void *Context{};
    uint64_t Epoch{1};
    size_t Bytes{},Calls{},Frames{};
    Handler Fn;
    double MinIntervalMs{33.0};
    std::chrono::steady_clock::time_point Last{};
    bool InHandler{false};
  };
  static State &Get()
  {
    static State s;
    return s;
  }
};

} // namespace cutum

#endif
