#ifndef CAMERA_LOOK_SETTINGS_H
#define CAMERA_LOOK_SETTINGS_H

#include <algorithm>
#include <cmath>

namespace cutum
{

/// Player look controls (Settings > Controls; `ui.*` config keys). Process-wide
/// like InteractionReach: the camera reads them every look step / pose.
struct CameraLookSettings
{
  /// Multiplier on the base 0.25 deg/px mouse look.
  float SensitivityScale{1.0f};
  /// Mouse up looks down.
  bool InvertY{false};
  /// Vertical field of view in degrees (perspective views).
  float FovDegrees{90.0f};
  /// Unaccelerated mouse motion while the cursor is captured (when supported).
  bool RawMouseInput{true};
};

namespace CameraLook
{

constexpr float kMinSensitivityScale = 0.2f;
constexpr float kMaxSensitivityScale = 3.0f;
constexpr float kMinFovDegrees = 60.0f;
constexpr float kMaxFovDegrees = 110.0f;
/// Reference captures and the flight-sim bot always use this FOV: chunk
/// visibility warm-up and baseline snapshots depend on it.
constexpr float kReferenceFovDegrees = 90.0f;

inline CameraLookSettings Sanitize(CameraLookSettings s)
{
  const CameraLookSettings d;
  s.SensitivityScale = std::isfinite(s.SensitivityScale)
                           ? std::clamp(s.SensitivityScale,
                                        kMinSensitivityScale,
                                        kMaxSensitivityScale)
                           : d.SensitivityScale;
  s.FovDegrees = std::isfinite(s.FovDegrees)
                     ? std::clamp(s.FovDegrees, kMinFovDegrees, kMaxFovDegrees)
                     : d.FovDegrees;
  return s;
}

inline CameraLookSettings &Mutable()
{
  static CameraLookSettings settings;
  return settings;
}

inline const CameraLookSettings &Get() { return Mutable(); }

inline void Apply(const CameraLookSettings &settings)
{
  Mutable() = Sanitize(settings);
}

/// Set by the flight-sim runner: FOV 90 and default look regardless of the
/// player's config, so gate baselines stay comparable.
inline bool &ReferenceLock()
{
  static bool locked = false;
  return locked;
}

inline float EffectiveFovDegrees()
{
  return ReferenceLock() ? kReferenceFovDegrees : Get().FovDegrees;
}

inline float EffectiveSensitivityScale()
{
  return ReferenceLock() ? 1.0f : Get().SensitivityScale;
}

inline bool EffectiveInvertY() { return !ReferenceLock() && Get().InvertY; }

} // namespace CameraLook

} // namespace cutum

#endif
