#include "Core/EnvironmentRegistry.h"

#include <iostream>
#include <utility>
#include <vector>

int main()
{
  using namespace cutum::environment;
  using Entries = std::vector<std::pair<std::string, Kind>>;
  Entries observed;
  const auto collect = [&](const std::string &name, Kind kind)
  {
    observed.emplace_back(name, kind);
  };
  Inspect("CUBA_NO_REPAIR_GUARD=0", false, collect);
  Inspect("CUBA_FLIGHT_QA_FOLLOW=", false, collect);
  Inspect("CUBA_FIXED_TIME=123", false, collect);
  Inspect(L"cubAtarium_log_DIR=C:\\private", true, collect);
  Inspect("CUBA_UNKNOWN\nX=private=value", false, collect);
  Inspect("CUBA_FIXED_TIME", false, collect);
  Inspect("CUB", false, collect);
  Inspect("unrelated=CUBA_FLIGHT_QA_FOLLOW", false, collect);
  Inspect("cuba_fixed_time=0", false, collect);
  Inspect(L"=C:=C:\\private", true, collect);
  const Entries expected{
      {"CUBA_NO_REPAIR_GUARD", Kind::GuardOverride},
      {"CUBA_FLIGHT_QA_FOLLOW", Kind::QA},
      {"CUBA_FIXED_TIME", Kind::Behavior},
      {"CUBATARIUM_LOG_DIR", Kind::Trace},
      {"CUBA_UNKNOWN?X", Kind::Unregistered},
  };
  if (observed != expected)
  {
    std::cerr << "unexpected environment name, category or value disclosure\n";
    return 1;
  }
  return 0;
}
