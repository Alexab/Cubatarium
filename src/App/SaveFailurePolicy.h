#pragma once

#include <chrono>
#include <system_error>

namespace cutum
{
// Use the first retry interval already used for background save metadata.
inline constexpr auto kSaveRetryDelay = std::chrono::milliseconds(250);

inline bool SaveFailureNeedsNewLocation(const std::error_code &error) noexcept
{
  // Access denied can also be reported for a temporary-file name or sharing
  // conflict. Only a typed destination failure can stop automatic retry.
  return error == std::errc::no_space_on_device ||
         error == std::errc::read_only_file_system ||
         error == std::errc::file_too_large ||
         error == std::errc::filename_too_long ||
         error == std::errc::not_a_directory;
}
} // namespace cutum
