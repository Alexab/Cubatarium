#include "Core/FrameStageWatchdog.h"
#include <filesystem>
#include <iostream>

namespace
{
using namespace cutum;
using Clock = std::chrono::steady_clock;
Clock::time_point leaving;
std::filesystem::path output;
int interval;

auto Counts()
{
  using namespace native_thread_stack_detail;
  const RegistryLock lock;
  return Rows[static_cast<size_t>(NativeThreadKind::FrameWatchdog)];
}

// Registered before the watchdog singleton so its destructor runs first.
void CheckExit()
{
  const auto elapsed = Clock::now() - leaving;
  const auto row = Counts();
  const size_t expected = interval ? 1 : 0;
  if (row.active || row.entered != expected || row.retired != expected ||
      elapsed >= std::chrono::seconds(3))
    std::_Exit(3);
  if (interval)
  {
    std::ifstream log(output);
    std::string line;
    bool started = false, beat = false;
    while (std::getline(log, line))
    {
      started |= line.find("watchdog_start") != std::string::npos;
      beat |= line.find("stage=test.render ") != std::string::npos;
    }
    if (!started || (interval == 10 && !beat))
      std::_Exit(4);
    log.close();
    std::filesystem::remove(output);
  }
  std::cout << "entered=" << row.entered << " retired=" << row.retired
            << " exit_ms=" << std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() << std::endl;
}
}

int main(int argc, char **argv)
{
  if (argc != 2)
    return 1;
  interval = std::stoi(argv[1]);
  output = "watchdog-" + std::to_string(GetCurrentProcessId()) + "-" +
           std::to_string(Clock::now().time_since_epoch().count()) + ".log";
  if (_putenv_s("CUBA_STAGE_WATCHDOG_PATH", interval ? output.string().c_str() : "") ||
      _putenv_s("CUBA_STAGE_WATCHDOG_THRESHOLD_MS", "1") ||
      _putenv_s("CUBA_STAGE_WATCHDOG_INTERVAL_MS", argv[1]) || std::atexit(CheckExit))
    return 2;
  {
    UFrameStageWatchdog::Scope stage("test.render");
    const auto deadline = Clock::now() + std::chrono::seconds(2);
    while (interval && !Counts().active && Clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (Counts().active != (interval ? 1u : 0u))
      return 5;
    if (interval)
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  leaving = Clock::now();
}
