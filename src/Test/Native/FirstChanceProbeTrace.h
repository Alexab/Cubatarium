#pragma once
#include <array>
#include <cstdint>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace cutum
{
// Opt-in QA scope only. Capture before C++ unwinding, then symbolize the
// recorded image offsets offline against the matching Release PDB.
struct FirstChanceProbeTrace
{
  std::array<void *, 48> Frames{};
  unsigned Count{};
  uintptr_t ImageBase{};
};

class ScopedFirstChanceProbeTrace
{
public:
  explicit ScopedFirstChanceProbeTrace(FirstChanceProbeTrace &trace)
  {
#ifdef _WIN32
    trace = {};
    trace.ImageBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    Previous = Active;
    Active = &trace;
    Handler = AddVectoredExceptionHandler(1, &Capture);
#else
    (void)trace;
#endif
  }
  ~ScopedFirstChanceProbeTrace()
  {
#ifdef _WIN32
    if (Handler)
      RemoveVectoredExceptionHandler(Handler);
    Active = Previous;
#endif
  }
  ScopedFirstChanceProbeTrace(const ScopedFirstChanceProbeTrace &) = delete;
  ScopedFirstChanceProbeTrace &operator=(const ScopedFirstChanceProbeTrace &) = delete;

private:
#ifdef _WIN32
  static LONG CALLBACK Capture(EXCEPTION_POINTERS *exception) noexcept
  {
    if (Active && exception->ExceptionRecord->ExceptionCode == 0xe06d7363)
      Active->Count = CaptureStackBackTrace(0, static_cast<DWORD>(Active->Frames.size()),
                                            Active->Frames.data(), nullptr);
    return EXCEPTION_CONTINUE_SEARCH;
  }
  inline static thread_local FirstChanceProbeTrace *Active{};
  FirstChanceProbeTrace *Previous{};
  void *Handler{};
#endif
};
}
