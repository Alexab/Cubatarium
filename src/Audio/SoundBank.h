#pragma once

#include "Audio/AudioEvent.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

namespace cutum
{

class UAudioEngine;
class USoundManifest;

/// Runtime playback bank for one-shot sets (footsteps, hits, UI...).
/// Owned by the director thread only. Pools of preloaded voices per set,
/// shuffle bags without direct repeats. Pitch/gain variation is applied
/// by the director before Play(). Missing files warn once and stay silent —
/// the game keeps running without assets (PlaceholderTextureCache pattern).
class USoundBank
{
public:
  USoundBank() = default;
  ~USoundBank();

  USoundBank(const USoundBank &) = delete;
  USoundBank &operator=(const USoundBank &) = delete;

  /// Loads the manifest and creates voice pools on the engine's resource
  /// manager. @p soundsRoot is the absolute directory holding set folders.
  /// Returns the number of sets that resolved at least one existing file.
  std::size_t Init(UAudioEngine *engine, const USoundManifest &manifest,
                   const std::filesystem::path &soundsRoot);
  void Shutdown();

  bool IsReady() const { return Ready; }

  /// Resolves a set name to a bank id (0 = unknown); stable after Init.
  std::uint32_t ResolveId(const std::string &name) const;
  const char *GetName(std::uint32_t bankId) const;

  /// Starts one voice of the set at a world position. @p pitch and
  /// @p gainMul already include their random variation.
  // Successful playback returns the relative file for audio diagnostics.
  // A distant or crowded-out sound returns nullptr and leaves no trace.
  const char *Play(std::uint32_t bankId, float x, float y, float z, float pitch,
                   float gainMul, float strength);

  /// Listener position used for culling and for choosing the voice to replace.
  void SetListener(float x, float y, float z) { Ear = {x, y, z}; }

  /// Extra gain on top of the inverse distance model: 1 nearby, then a linear
  /// fade that reaches silence at the audible limit.
  static float EdgeFade(float distance);
  static constexpr float kFadeStart = 48.f;
  static constexpr float kMaxDistance = 72.f;
  /// Total one-shot voices mixed at once.
  static constexpr std::size_t kMaxPlaying = 48;
  std::size_t CountPlaying() const;

  /// Machine-gun protection for rapid-fire sets (dig hits, footsteps).
  /// @p intervalMul scales the set's min interval (heavier creatures).
  bool IsOnCooldown(std::uint32_t bankId, float nowSec, float intervalMul = 1.f,
                    std::uint32_t source = 0) const;
  void MarkPlayed(std::uint32_t bankId, float nowSec, std::uint32_t source = 0);

  std::size_t GetSetCount() const { return Sets.size(); }

private:
  /// Header-safe metadata; all miniaudio objects live in the pimpl state.
  struct BankSet
  {
    std::string Name;
    AudioBus Bus{AudioBus::Sfx};
    float BaseGain{1.f};
    float BaseDistance{0.f};
    struct Variant
    {
      std::string File;
      std::size_t First = 0, Count = 0, Next = 0;
    };
    std::vector<Variant> Variants;
    std::vector<std::size_t> Order;
    std::size_t Cursor = 0, Last = ~std::size_t{0};
    // Keep source cooldowns bounded even after a world change.
    struct Stamp
    {
      std::uint32_t Id = 0;
      float Time = -1000.f;
    };
    std::array<Stamp, 16> Recent{};
    float MinIntervalSec{0.f};
  };

  BankSet *GetSet(std::uint32_t bankId);
  const BankSet *GetSet(std::uint32_t bankId) const;

  struct State;
  State *State_{nullptr};
  std::vector<BankSet> Sets;
  std::array<float, 3> Ear{};
  std::unordered_map<std::string, std::uint32_t> IdsByName;
  std::mt19937 Random{0x534658};
  bool Ready{false};
};

} // namespace cutum
