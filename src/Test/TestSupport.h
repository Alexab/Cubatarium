#pragma once

#include <cstdlib>
#include <iostream>

namespace cutum::test
{
// For tests that stop at the first failure. The callable is safe to pass by
// value to a fixture because the test name has static storage duration.
struct FatalExpectations
{
  const char *test_name;

  void operator()(bool condition, const char *message) const
  {
    if (!condition)
    {
      std::cerr << test_name << ": " << message << std::endl;
      std::exit(1);
    }
  }
};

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
