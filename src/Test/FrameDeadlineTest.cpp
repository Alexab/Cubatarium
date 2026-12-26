#include "Test/TestSupport.h"
#include "Core/FrameDeadline.h"

#include <chrono>
#include <iostream>
#include <thread>

namespace
{

cutum::test::Expectations Expect;

} // namespace

int main()
{
  auto &deadline = cutum::UFrameDeadline::Get();
  deadline.BeginFrame(50.0);
  Expect(deadline.BudgetMs() == 50.0, "budget set");
  Expect(deadline.RemainingMs() > 40.0, "remaining near budget");
  Expect(!deadline.Exhausted(), "not exhausted");

  deadline.BeginFrame(1.0);
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  Expect(deadline.Exhausted(), "exhausted after sleep");
  Expect(deadline.RemainingMs() == 0.0, "remaining clamped to 0");

  deadline.BeginFrame(0.0);
  Expect(!deadline.Exhausted(), "zero budget means unlimited");
  Expect(!cutum::UFrameDeadline::ShouldDeferProducer(false),
         "unlimited: non-critical not deferred");
  Expect(!cutum::UFrameDeadline::ShouldDeferProducer(true),
         "unlimited: FirstMesh not deferred");

  deadline.BeginFrame(1.0);
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  Expect(cutum::UFrameDeadline::ShouldDeferProducer(false),
         "exhausted: non-critical deferred");
  Expect(!cutum::UFrameDeadline::ShouldDeferProducer(true),
         "exhausted: FirstMesh never hard-killed");
  Expect(cutum::UFrameDeadline::ShouldDeferSecondaryScan(2.0),
         "exhausted: secondary SoftDefer scan deferred");
  cutum::UFrameDeadline::NoteCriticalUnitFinished();
  {
    const cutum::ScopedFrameDeadline loading(100.0);
    Expect(deadline.BudgetMs() == 100.0 && !deadline.CriticalUnitsUsed() &&
               !cutum::UFrameDeadline::ShouldDeferProducer(false),
           "cooperative loading can drain after the old frame expired");
  }
  Expect(deadline.Exhausted() && deadline.CriticalUnitsUsed() == 1,
         "leaving loading restores the original frame and critical unit");

  deadline.BeginFrame(50.0);
  deadline.SetMaxCriticalUnitMs(4.0);
  Expect(deadline.MaxCriticalUnitMs() == 4.0, "critical unit cap set");
  Expect(!cutum::UFrameDeadline::ShouldDeferSecondaryScan(2.0),
         "fresh budget: secondary scan allowed");
  deadline.SetMaxCriticalUnitMs(0.0);

  if (Expect.failures != 0)
  {
    std::cerr << Expect.failures << " test(s) failed\n";
    return 1;
  }
  std::cout << "FrameDeadlineTest: PASS\n";
  return 0;
}
