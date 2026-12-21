#pragma once

#include <cstdint>
#include <cstring>
#include <string_view>

namespace cutum
{

/// Mixer buses; each maps to one ma_sound_group with its own volume slider.
enum class AudioBus : uint8_t
{
  Music,
  Ambient,
  Sfx,
  Ui,
};

/// Gameplay-driven sound events. POD so posting never allocates.
/// Gameplay code only posts these; all playback happens on the audio thread
/// (see AudioDirector), which keeps audio off the frame budget entirely.
enum class AudioEventKind : uint8_t
{
  Footstep,
  Land,
  DigHit,
  DigComplete,
  Place,
  MeleeSwing,
  MeleeHit,
  RangedShot,
  Eat,
  Pickup,
  Equip,
  Unequip,
  UiClick,
  UiOpen,
  UiClose,
  CreatureHurt,
  CreatureDeath,
  CreatureVoice,
  Splash,
  Wade,
  BottomStep,
  Swim,
  Flutter,
  Slither,
  CreatureAlert,
  CreatureAttack,
  BreakItem,
  Drink,
  Torch,
  Surface,
  Craft,
  Throw,
  ItemLand,
  ArrowImpact,
};

/// Loading the sound bank takes a moment. World events from that time are
/// already over, interface feedback for the last action is still wanted.
inline bool SurvivesBankLoad(AudioEventKind kind)
{
  return kind == AudioEventKind::UiClick || kind == AudioEventKind::UiOpen ||
         kind == AudioEventKind::UiClose;
}

struct UAudioEvent
{
  AudioEventKind Kind{AudioEventKind::UiClick};
  /// World-space position of the sound source; UI events may leave this at
  /// the listener position (director falls back when Strength==0).
  float X{0.f};
  float Y{0.f};
  float Z{0.f};
  /// Sound set id inside the SoundBank (stage 2); 0 = unresolved (dropped).
  uint32_t SetId{0};
  /// Surface material id from MaterialSoundMap (footsteps/dig).
  uint32_t MaterialId{0};
  /// LocomotionArchetype value of the emitting creature (flavor pitch/interval
  /// on the director side); 255 = unknown.
  uint8_t Archetype{255};
  /// Emitting creature id (0 = player/world).
  uint32_t EntityId{0};
  /// 0 = walk, 1 = run, 2 = crouch (footsteps); free-form for other kinds.
  uint8_t RunState{0};
  /// Relative loudness multiplier (hit strength, splash depth...).
  float Strength{1.f};
  // Copy the species or item key. The source may disappear before dequeue.
  char Subject[48]{};
  void SetSubject(std::string_view key)
  {
    if (key.size() >= sizeof Subject)
    {
      Subject[0] = 0;
      return;
    }
    if (!key.empty())
      std::memcpy(Subject, key.data(), key.size());
    Subject[key.size()] = 0;
  }
  float Size{1.f};
};

/// Listener pose posted once per frame from the game thread. Copyable POD
/// guarded by a mutex inside AudioApi (tiny, uncontended).
struct AudioListenerSnapshot
{
  float X{0.f};
  float Y{0.f};
  float Z{0.f};
  float FwdX{0.f};
  float FwdY{-1.f};
  float FwdZ{0.f};
  float UpX{0.f};
  float UpY{1.f};
  float UpZ{0.f};
  /// False until the camera posts its first snapshot; director skips
  /// spatialization updates until then.
  bool Valid{false};
};

/// 1..2 walking, 3 running, 4 crouching — mirrors LocomotionState ordering
/// without pulling locomotion headers into Audio.
enum class AudioRunState : uint8_t
{
  Walk = 0,
  Run = 1,
  Crouch = 2,
};

/// Blocks that sound continuously where they stand.
enum class AudioEmitterKind : uint8_t
{
  None,
  Water,
  Lava,
  Fire,
};

struct AudioWorldEmitter
{
  /// Stable for one place in the world, 0 = unused slot.
  uint32_t Id{0};
  AudioEmitterKind Kind{AudioEmitterKind::None};
  float X{}, Y{}, Z{};
  float Weight{};
};

/// World context posted (cheap POD copy) for ambience/music scheduling.
/// Fixed buffers keep this allocation-free; truncated ids are acceptable —
/// prefix containment matching still hits the right playlist family.
struct AudioAmbienceSnapshot
{
  struct Layer
  {
    char Id[48]{};
    float Weight{};
  };
  static constexpr unsigned MaxBiomes = 3;
  Layer Biomes[MaxBiomes]{};
  float Wind{}, Rain{}, Snow{};
  /// 1 under open sky, 0 in a closed room (SampleSkyExposure01).
  float SkyExposure{1.f};
  /// Thunderstorm at the listener, not in the global forecast.
  bool Storm{false};
  /// The listener's head is in a fluid.
  bool Submerged{false};
  static constexpr unsigned MaxEmitters = 6;
  AudioWorldEmitter Emitters[MaxEmitters]{};
  char BiomeId[48]{};
  bool InGame{false};
  bool IsNight{false};
  bool Torch{false};
  bool Valid{false};
};

} // namespace cutum
