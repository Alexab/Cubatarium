#pragma once

#include "Core/QA/IUNativeQaHook.h"

namespace cutum
{

// App-layer QA hook implementing CUBA_FLIGHT_QA_PROGRESS and
// CUBA_FLIGHT_QA_MENU_CYCLES diagnostic dumps without leaking QA env vars into
// World/Core.
class UFlightQaHook final : public IUNativeQaHook
{
public:
  static const UFlightQaHook &Instance() noexcept;

  bool WantsIncompleteTerrainSaveDump() const override;
  void WriteIncompleteTerrainSaveDump(
      const std::string &pretty_json,
      const std::string &compact_json) const override;
};

} // namespace cutum
