#pragma once

#include <atomic>
#include <string>

namespace cutum
{

// Narrow hook interface decoupling World/Core from App/QA environment flags
// (such as CUBA_FLIGHT_QA_PROGRESS and CUBA_FLIGHT_QA_MENU_CYCLES).
class IUNativeQaHook
{
public:
  virtual ~IUNativeQaHook() = default;

  virtual bool WantsIncompleteTerrainSaveDump() const = 0;
  virtual void WriteIncompleteTerrainSaveDump(
      const std::string &pretty_json,
      const std::string &compact_json) const = 0;
};

class UNativeQaHookRegistry
{
public:
  static void SetHook(const IUNativeQaHook *hook) noexcept
  {
    Hook.store(hook, std::memory_order_release);
  }

  static const IUNativeQaHook *GetHook() noexcept
  {
    return Hook.load(std::memory_order_acquire);
  }

private:
  static inline std::atomic<const IUNativeQaHook *> Hook{nullptr};
};

} // namespace cutum
