#include "Test/TestSupport.h"
#include "Activity/Agents/WanderActivityAgent.h"

#include <cstdlib>
#include <filesystem>
#include <iostream>

namespace cutum
{
std::filesystem::path GetExecutableDirectory()
{
  return std::filesystem::temp_directory_path();
}
} // namespace cutum

static constexpr cutum::test::FatalExpectations Expect{"wander_interval_test"};

int main()
{
  float minInterval = 0.0f;
  float maxInterval = 0.0f;

  cutum::NormalizeWanderIntervalRange(-1.0f, -5.0f, minInterval, maxInterval);
  Expect(minInterval == 2.0f && maxInterval == 4.0f,
         "invalid values should fallback to defaults");

  cutum::NormalizeWanderIntervalRange(6.0f, 3.0f, minInterval, maxInterval);
  Expect(minInterval == 3.0f && maxInterval == 6.0f,
         "range should be ordered ascending");

  cutum::NormalizeWanderIntervalRange(1.5f, 2.5f, minInterval, maxInterval);
  Expect(minInterval == 1.5f && maxInterval == 2.5f,
         "valid range should remain untouched");

  Expect(cutum::PickWanderPause(0.0f, 0.0f, 0.7f) == 0.0f,
         "species without a pause keep moving");
  Expect(cutum::PickWanderPause(1.0f, 5.0f, 0.0f) == 1.0f &&
             cutum::PickWanderPause(1.0f, 5.0f, 1.0f) == 5.0f &&
             cutum::PickWanderPause(5.0f, 1.0f, 0.5f) == 3.0f,
         "pause length follows the roll within the ordered range");
  Expect(cutum::PickWanderPause(-3.0f, -1.0f, 0.5f) == 0.0f,
         "negative pauses are ignored");

  std::cout << "wander_interval_test: OK" << std::endl;
  return 0;
}
