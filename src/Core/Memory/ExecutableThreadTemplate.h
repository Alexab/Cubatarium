#pragma once
#include <cstddef>
#include <cstdint>
#if defined(_WIN64) && defined(_M_X64) && defined(_MSC_VER)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
extern "C" const IMAGE_TLS_DIRECTORY64 _tls_used;
#endif

namespace cutum
{
// The linked image declares this payload independently of the CRT's private
// per-thread objects. It is contained in the loader allocation, never additive.
struct ExecutableThreadTemplate
{
  std::size_t initialized{}, zeroFill{}, payload{};
  bool supported{};
};

inline ExecutableThreadTemplate MeasureExecutableThreadTemplate(std::size_t scopes) noexcept
{
#if defined(_WIN64) && defined(_M_X64) && defined(_MSC_VER)
  const auto &image = _tls_used;
  if (!scopes || image.EndAddressOfRawData < image.StartAddressOfRawData)
    return {};
  const auto raw = image.EndAddressOfRawData - image.StartAddressOfRawData;
  if (raw > SIZE_MAX - image.SizeOfZeroFill)
    return {};
  const auto width = raw + image.SizeOfZeroFill;
  if (!width || scopes > SIZE_MAX / width)
    return {};
  return {raw, image.SizeOfZeroFill, scopes * width, true};
#else
  (void)scopes;
  return {};
#endif
}
} // namespace cutum
