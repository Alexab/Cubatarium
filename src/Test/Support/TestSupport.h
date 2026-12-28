#pragma once

#include <cmath>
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

  template <typename T, typename U>
  void ExpectEq(const T &actual, const U &expected, const char *message)
  {
    if (!(actual == expected))
    {
      std::cerr << "FAIL: " << message << " (actual=" << actual
                << ", expected=" << expected << ")\n";
      ++failures;
    }
  }

  void ExpectNear(double actual, double expected, double tolerance,
                  const char *message)
  {
    if (std::fabs(actual - expected) > tolerance)
    {
      std::cerr << "FAIL: " << message << " (actual=" << actual
                << ", expected=" << expected << ", tol=" << tolerance << ")\n";
      ++failures;
    }
  }
};
} // namespace cutum::test
