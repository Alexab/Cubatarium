#pragma once

#include "Creatures/Core/HumanAppearance.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <list>
#include <string>
#include <unordered_map>
#include <vector>

namespace cutum
{

struct DecodedLayerRgba
{
  int Width{0};
  int Height{0};
  std::vector<uint8_t> Pixels; // RGBA8, size == Width * Height * 4
};

/// Value-owned CPU cache of decoded modular layer PNGs. Cleared on resource
/// reload or cache clear. No global state.
class UHumanAtlasLayerCache
{
public:
  static constexpr size_t kMaxCachedLayers = 96;

  const DecodedLayerRgba *LoadLayer(const std::filesystem::path &path);
  void Clear() noexcept
  {
    Index.clear();
    Lru.clear();
  }
  size_t Count() const noexcept { return Index.size(); }
  size_t TotalPixelBytes() const noexcept;

private:
  struct Entry
  {
    std::string Key;
    DecodedLayerRgba Data;
  };
  std::list<Entry> Lru;
  std::unordered_map<std::string, std::list<Entry>::iterator> Index;
};

struct HumanAtlasCompositeResult
{
  int Width{256};
  int Height{256};
  std::vector<uint8_t> Pixels; // RGBA8 (256 * 256 * 4)
  bool Valid{false};
};

/// Pure CPU 256x256 RGBA modular human atlas compositor (zero OpenGL calls).
class UHumanAtlasCompositor
{
public:
  static constexpr int kAtlasSize = 256;

  /// True when the modular layer directory contains the required base sheets.
  static bool HasModularLayers(const std::filesystem::path &layersRoot)
  {
    return std::filesystem::is_regular_file(layersRoot / "base/male_skin.png") &&
           std::filesystem::is_regular_file(layersRoot / "base/hair_all.png");
  }

  /// Palette RGB lookup helpers (exposed for tests and tooling parity).
  static std::array<uint8_t, 3> ResolveSkinToneRgb(const std::string &skinToneId);
  static std::array<uint8_t, 3> ResolveEyeColorRgb(const std::string &eyeColorId);
  static std::array<uint8_t, 3> ResolveHairColorRgb(const std::string &hairColorId);
  static std::array<uint8_t, 3>
  ResolveClothingColorRgb(const std::string &colorId,
                          const std::array<uint8_t, 3> &fallback);

  /// Composites a 256x256 RGBA atlas from `layersRoot` using `look` and
  /// optional `effectiveSkinId` defaults.
  static HumanAtlasCompositeResult
  Composite(const std::filesystem::path &layersRoot,
            const HumanAppearance &look,
            const std::string &effectiveSkinId = {},
            UHumanAtlasLayerCache *layerCache = nullptr);
};

} // namespace cutum
