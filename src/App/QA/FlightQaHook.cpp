#include "App/QA/FlightQaHook.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace cutum
{

namespace
{

struct UFlightQaHookRegistrar
{
  UFlightQaHookRegistrar() noexcept
  {
    UNativeQaHookRegistry::SetHook(&UFlightQaHook::Instance());
  }
};

UFlightQaHookRegistrar GFlightQaHookRegistrar;

} // namespace

const UFlightQaHook &UFlightQaHook::Instance() noexcept
{
  static const UFlightQaHook Hook;
  return Hook;
}

bool UFlightQaHook::WantsIncompleteTerrainSaveDump() const
{
  return std::getenv("CUBA_FLIGHT_QA_PROGRESS") != nullptr ||
         std::getenv("CUBA_FLIGHT_QA_MENU_CYCLES") != nullptr;
}

void UFlightQaHook::WriteIncompleteTerrainSaveDump(
    const std::string &pretty_json, const std::string &compact_json) const
{
  if (const char *output = std::getenv("CUBA_FLIGHT_QA_PROGRESS"))
  {
    std::ofstream(std::filesystem::path(output) / "incomplete.json")
        << pretty_json;
  }
  else if (const char *trace = std::getenv("CUBA_FLIGHT_QA_MENU_CYCLES"))
  {
    std::ofstream(std::string(trace) + ".terrain", std::ios::app)
        << compact_json << '\n';
  }
}

} // namespace cutum
