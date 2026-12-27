#pragma once

#include <cstddef>

namespace cutum::test::world_layout
{
// Exact x64 Release sizes on the reference MSVC 14.52 STL. These are
// independent of sizeof so adding another field still breaks the checks.
inline constexpr std::size_t BeforeRelightProvenance = 19752;
inline constexpr std::size_t RelightAdmission = 168;
inline constexpr std::size_t RelightQueue = 152;
inline constexpr std::size_t WorldAtAa089892e =
    BeforeRelightProvenance + RelightAdmission + RelightQueue;

// Layout deltas measured against aa089892e, then develop at fb6bffde5.
inline constexpr std::size_t BlockWorld = 1616 + 32; // saved-column and write callbacks
inline constexpr std::size_t Streamer = 1632 + 3088; // unload completion ring and cursors
inline constexpr std::size_t Persistence = 1136 + 16; // bound catalog
inline constexpr std::size_t CooperativeSession = 1960 + 32; // unreadable column retry state
inline constexpr std::size_t World =
    WorldAtAa089892e + 32 + // telemetry before fb6bffde5
    (BlockWorld - 1616) + 16 + // embedded block world and returned relight result
    776 + 32 - 8 - 48 + 8; // quarantine, telemetry, removed scheduler & legacy intersection fields, diagnostic state ptr
inline constexpr std::size_t CoallocatedWorld = World + 16; // shared control block
} // namespace cutum::test::world_layout
