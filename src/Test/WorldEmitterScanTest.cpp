#include "Audio/WorldEmitterScan.h"
#include <iostream>
#include <stdexcept>
using namespace cutum;
using E = AudioEmitterKind;
static void check(bool ok, const char *what)
{
  if (!ok)
    throw std::runtime_error(what);
}
static int Run()
{
  UWorldEmitterScan scan;
  int reads = 0;
  auto pass = [&](int x, auto classify)
  {
    for (int i = 0; i <= 2 * UWorldEmitterScan::RadiusXZ; ++i)
    {
      reads = 0;
      scan.Step(x, 64, 0, [&](int bx, int by, int bz) { ++reads; return classify(bx, by, bz); });
      check(reads == 21 * 13, "one slice per step");
    }
  };
  auto count = [&](E kind)
  {
    int n = 0;
    for (auto &e : scan.Get())
      n += e.Kind == kind;
    return n;
  };
  pass(0, [](int, int, int) { return E::None; });
  check(!count(E::Water) && scan.Get()[0].Id == 0, "silence");

  // A torch next to the listener wins over a farther one in the same list.
  auto torches = [](int x, int y, int z)
  { return y == 65 && z == -3 && (x == 2 || x == -9) ? E::Fire : E::None; };
  for (int i = 0; i < 5; ++i)
    scan.Step(0, 64, 0, torches);
  check(!count(E::Fire), "a partial pass is not published");
  for (int i = 5; i <= 2 * UWorldEmitterScan::RadiusXZ; ++i)
    scan.Step(0, 64, 0, torches);
  check(count(E::Fire) == 2 && scan.Get()[0].X == 2.f && scan.Get()[1].X == -9.f, "nearest first");
  check(scan.Get()[0].Weight < .6f, "single torch weight");

  // A long stream must not take every voice from lava and fire.
  auto mixed = [](int x, int y, int z)
  {
    if (y == 63 && z == 2)
      return E::Water;
    if (y == 60 && x == 8 && z == 8)
      return E::Lava;
    return E::None;
  };
  pass(0, mixed);
  check(count(E::Water) == int(UWorldEmitterScan::MaxPerKind) && count(E::Lava) == 1, "kind limit");
  const auto before = scan.Get()[0];
  check(before.X == 0.f && before.Z == 2.f, "nearest point of the stream");
  pass(2, mixed);
  bool kept = false;
  for (auto &e : scan.Get())
    kept = kept || (e.Id == before.Id && e.X == 2.f);
  check(kept, "the voice follows the listener along the stream");
  scan.Reset();
  check(!count(E::Water), "reset");
  std::cout << "World emitter checks passed\n";
  return 0;
}
int main()
{
  try
  {
    return Run();
  }
  catch (const std::exception &e)
  {
    std::cerr << "FAILED: " << e.what() << '\n';
    return 1;
  }
}
