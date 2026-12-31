#pragma once

#include "Core/Memory/ScopedPngEncoder.h"

#include <climits>
#include <cstddef>

namespace cutum
{
// The consumer borrows the encoded PNG until the call returns.
using InventoryIconPngConsumer = PngConsumer;

inline bool EncodeInventoryIconPng(const unsigned char *rgba, int size,
                                   void *context,
                                   InventoryIconPngConsumer consume)
{
  if (size <= 0 || size > (INT_MAX / 16) / size)
    return false;
  return EncodeRgbaPng({rgba, RgbaPngInputBytes(size, size), size, size,
                        IsRgbaPngFlipVerticallyOnWrite()},
                       context, consume);
}
} // namespace cutum
