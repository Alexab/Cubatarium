#pragma once

#include <iostream>

namespace cutum::test
{
// For tests that report every failed check before returning an exit code.
// Keep the counter with the caller, including when a fixture takes a callback.
struct Expectations
{
  int failures{0};

  Expectations() = default;
  Expectations(const Expectations &) = delete;
  Expectations &operator=(const Expectations &) = delete;

  void operator()(bool condition, const char *message)
  {
    if (!condition)
    {
      std::cerr << "FAIL: " << message << "\n";
      ++failures;
    }
  }
};
} // namespace cutum::test
