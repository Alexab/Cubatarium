#include "Audio/AudioDirector.h"
#include "Audio/AmbienceMix.h"
#include "Audio/AudioCapture.h"
#include <memory>

#include "Core/Platform/Log.h"
#include "Audio/AudioApi.h"
#include "Core/Memory/NativeThreadStack.h"
#include "ThirdParty/miniaudio.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <numeric>

namespace cutum
{

/// Crossfade two music tracks on the audio thread.
struct StreamingLoop
{
  ma_sound Slots[2]{};
  bool Ready[2]{false, false};
  int Active{-1};
  int FadingIn{-1};
  int FadingOut{-1};
  float Fade{0.f};
  std::string SetName; // current source identity (set name or track path)
  /// Last source that failed to open. Stops a missing file from being
  /// probed again on every housekeeping tick.
  std::string MissName;
  float BaseGain{1.f};

  void FreeSlot(int index)
  {
    if (Ready[index])
    {
      ma_sound_stop(&Slots[index]);
      ma_sound_uninit(&Slots[index]);
      Ready[index] = false;
    }
  }
};

// One bed per distinct set. Shared wind or surf is mixed just once.
struct AmbientBed
{
  ma_sound Sound{};
  bool Ready = false;
  AmbientLevel Level;
  ~AmbientBed()
  {
    if (Ready)
      ma_sound_uninit(&Sound);
  }
};

// A sounding place in the world. Several share one file, so each streams.
struct WorldVoice
{
  ma_sound Sound{};
  bool Ready = false;
  float Target = 0.f, Gain = 0.f;
  AmbientLevel Level;
  ~WorldVoice()
  {
    if (Ready)
      ma_sound_uninit(&Sound);
  }
};

const char *EmitterSet(AudioEmitterKind kind)
{
  switch (kind)
  {
  case AudioEmitterKind::Water:
    return "world.water.loop";
  case AudioEmitterKind::Lava:
    return "world.lava.loop";
  case AudioEmitterKind::Fire:
    return "world.fire.loop";
  case AudioEmitterKind::None:
    break;
  }
  return "";
}

/// Streaming music/loop voices + schedulers; all miniaudio objects stay
/// in this struct (audio thread only).
struct UAudioDirector::HousekeepingState
{
  /// Music playlist crossfade pair (non-looping tracks).
  StreamingLoop Music;
  std::vector<std::string> Playlist;
  std::vector<int> PlayOrder;
  std::size_t PlayPos{0};
  std::string Context;
  /// Relative paths last seen under the music root.
  std::vector<std::string> ScannedFiles;
  std::uint64_t ConsumedMusicScanGen{0};
  bool MusicScanned{false};
  bool InitialScanRequested{false};
  float NextMusicScanSec{0.f};
  /// Open failed for every track; wait for the next scan instead of looping.
  bool MusicGiveUp{false};
  std::vector<std::string> Unopenable;

  std::map<std::string, AmbientBed> Beds;
  std::map<std::uint32_t, WorldVoice> Emitters;
  std::map<std::string, std::size_t> LastClip;
  AmbientMix Mix;
  AmbientLevel Water;
  float NextStingerSec = 0.f, NextThunder = 0.f, NextTorch = 0.f,
        NextContext = 0.f;
  std::string LastBiomeId, LastDetail;
};

namespace
{

/// Housekeeping cadence for ambience/music scheduling (block in seconds).
constexpr std::uint32_t kIdleTickMs = 20;
/// How often an empty music context rechecks the disk for new files.
constexpr float kMusicRescanSec = 3.f;

bool IsMusicFile(const std::filesystem::path &path)
{
  std::string ext = path.extension().string();
  for (char &ch : ext)
  {
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  }
  return ext == ".mp3" || ext == ".wav" || ext == ".flac";
}

std::vector<std::string> ListMusicFiles(const std::filesystem::path &root)
{
  std::vector<std::string> files;
  std::error_code error;
  if (!std::filesystem::exists(root, error) || error)
  {
    return files;
  }
  std::filesystem::recursive_directory_iterator it(
      root, std::filesystem::directory_options::skip_permission_denied, error);
  const std::filesystem::recursive_directory_iterator end;
  for (; !error && it != end; it.increment(error))
  {
    std::error_code fileError;
    if (!it->is_regular_file(fileError) || fileError ||
        !IsMusicFile(it->path()))
    {
      continue;
    }
    const std::filesystem::path relative =
        std::filesystem::relative(it->path(), root, fileError);
    if (fileError)
    {
      continue;
    }
    files.push_back(relative.generic_string());
  }
  std::sort(files.begin(), files.end());
  return files;
}

bool ContainsPath(const std::vector<std::string> &paths,
                  const std::string &path)
{
  return std::find(paths.begin(), paths.end(), path) != paths.end();
}

void AdvanceLoopFade(StreamingLoop &loop, float fadeStep)
{
  if (loop.FadingOut < 0)
  {
    return;
  }
  loop.Fade = std::min(1.f, loop.Fade + fadeStep);
  const float outGain = loop.BaseGain * (1.f - loop.Fade);
  const float inGain = loop.BaseGain * loop.Fade;
  if (loop.FadingOut >= 0 && loop.Ready[loop.FadingOut])
  {
    ma_sound_set_volume(&loop.Slots[loop.FadingOut], outGain);
  }
  if (loop.FadingIn >= 0 && loop.Ready[loop.FadingIn])
  {
    ma_sound_set_volume(&loop.Slots[loop.FadingIn], inGain);
  }
  if (loop.Fade >= 1.f)
  {
    const int done = loop.FadingOut;
    loop.FadingOut = -1;
    loop.FadingIn = -1;
    if (done >= 0)
    {
      loop.FreeSlot(done);
      if (loop.Active == done)
      {
        loop.Active = loop.Ready[1 - done] ? 1 - done : -1;
      }
    }
  }
}

bool StartLoopCrossfade(UAudioEngine &engine, ma_engine *maEngine,
                        StreamingLoop &loop, const std::string &setName,
                        const std::filesystem::path &file, bool looping,
                        float gain, AudioBus bus)
{
  if (looping && loop.SetName == setName &&
      (loop.Active >= 0 || loop.FadingIn >= 0 || loop.FadingOut >= 0))
  {
    return true;
  }
  if (loop.MissName == setName)
  {
    return false;
  }
  const int freeSlot = loop.Active < 0 ? 0 : 1 - loop.Active;
  loop.FreeSlot(freeSlot);
  ma_sound_group *group =
      static_cast<ma_sound_group *>(engine.GetRawGroup(bus));
  const ma_sound_flags flags = static_cast<ma_sound_flags>(
      MA_SOUND_FLAG_STREAM | MA_SOUND_FLAG_NO_SPATIALIZATION);
  const ma_result result =
      ma_sound_init_from_file(maEngine, file.string().c_str(), flags, group,
                              nullptr, &loop.Slots[freeSlot]);
  if (result != MA_SUCCESS)
  {
    loop.Ready[freeSlot] = false;
    loop.MissName = setName;
    return false;
  }
  loop.Ready[freeSlot] = true;
  loop.MissName.clear();
  ma_sound_set_looping(&loop.Slots[freeSlot], looping ? MA_TRUE : MA_FALSE);
  loop.BaseGain = gain;
  ma_sound_set_volume(&loop.Slots[freeSlot], loop.Active >= 0 ? 0.f : gain);
  ma_sound_set_start_time_in_pcm_frames(&loop.Slots[freeSlot],
                                        ma_engine_get_time(maEngine));
  ma_sound_start(&loop.Slots[freeSlot]);
  if (loop.Active >= 0 && loop.Ready[loop.Active])
  {
    loop.FadingOut = loop.Active;
    loop.FadingIn = freeSlot;
    loop.Fade = 0.f;
  }
  else
  {
    loop.Active = freeSlot;
    loop.FadingOut = -1;
    loop.FadingIn = -1;
  }
  loop.SetName = setName;
  return true;
}

/// Fades a loop out from its current gain and clears its source.
void StopStreamingLoop(StreamingLoop &loop)
{
  if (loop.SetName.empty())
  {
    loop.MissName.clear();
    return;
  }
  if (loop.Active >= 0 && loop.FadingOut < 0)
  {
    loop.FadingOut = loop.Active;
    loop.FadingIn = -1;
    loop.Fade = 0.f;
  }
  else if (loop.FadingOut < 0)
  {
    loop.SetName.clear();
    loop.MissName.clear();
    loop.FreeSlot(0);
    loop.FreeSlot(1);
    loop.Active = -1;
  }
}

/// Seconds between retries after a failed device open (no-device machines).
constexpr float kDeviceRetrySeconds = 5.f;
/// Random one-shot ambience window (birds, drips — the "living world" layer).
constexpr float kStingerMinSec = 7.f;
constexpr float kStingerMaxSec = 28.f;

bool IsMaterialEvent(AudioEventKind kind)
{
  switch (kind)
  {
  case AudioEventKind::Footstep:
  case AudioEventKind::Land:
  case AudioEventKind::DigHit:
  case AudioEventKind::DigComplete:
  case AudioEventKind::Place:
    return true;
  default:
    return false;
  }
}

} // namespace

namespace
{

/// Event.Archetype carries the raw LocomotionArchetype value
/// (Creatures/Locomotion/LocomotionTypes.h) to keep Audio decoupled from
/// creature headers. Order must match that enum.
const char *ArchetypeKey(std::uint8_t value)
{
  switch (value)
  {
  case 0:
    return "terrestrial_biped";
  case 1:
    return "terrestrial_quadruped";
  case 2:
    return "aerial";
  case 3:
    return "aquatic";
  case 4:
    return "serpentine";
  default:
    return "";
  }
}

const CreatureSoundDefaultDef *FindCreatureFlavor(std::uint8_t archetype)
{
  if (archetype == 255)
  {
    return nullptr;
  }
  const UMaterialSoundMap *materialMap = GetAudioMaterialMap();
  return materialMap ? materialMap->FindCreatureDefault(ArchetypeKey(archetype))
                     : nullptr;
}

/// Last-resort set per event kind when no material/creature mapping hit —
/// keeps generic gameplay feedback (UI, hurt, swing) alive without per-call
/// material resolution.
const char *KindFallbackSet(AudioEventKind kind)
{
  switch (kind)
  {
  case AudioEventKind::Footstep:
  case AudioEventKind::Land:
    return "footstep.grass";
  case AudioEventKind::DigHit:
    return "dig.soft";
  case AudioEventKind::DigComplete:
    return "dug.soft";
  case AudioEventKind::Place:
    return "place.block";
  case AudioEventKind::MeleeSwing:
    return "melee.swing";
  case AudioEventKind::MeleeHit:
    return "melee.hit";
  case AudioEventKind::RangedShot:
    return "ranged.shot";
  case AudioEventKind::Eat:
    return "eat.food";
  case AudioEventKind::Pickup:
    return "pickup.item";
  case AudioEventKind::Equip:
    return "equip.armor";
  case AudioEventKind::Unequip:
    return "unequip.armor";
  case AudioEventKind::UiClick:
    return "ui.click";
  case AudioEventKind::UiOpen:
    return "ui.open";
  case AudioEventKind::UiClose:
    return "ui.close";
  case AudioEventKind::CreatureHurt:
    return "creature.hurt";
  case AudioEventKind::CreatureDeath:
    return "creature.death";
  case AudioEventKind::Splash:
  case AudioEventKind::Surface:
    return "splash.water";
  case AudioEventKind::Craft:
    return "craft.item";
  case AudioEventKind::Throw:
    return "melee.swing";
  case AudioEventKind::ItemLand:
    return "place.block";
  case AudioEventKind::ArrowImpact:
    return "impact.arrow";
  case AudioEventKind::Wade:
    return "water.wade";
  case AudioEventKind::Flutter:
    return "motion.wings";
  case AudioEventKind::Slither:
    return "motion.slither";
  case AudioEventKind::Drink:
    return "drink.water";
  case AudioEventKind::Torch:
    return "ambient.torch.crackle";
  case AudioEventKind::BreakItem:
    return "break.wood";
  case AudioEventKind::CreatureVoice:
  case AudioEventKind::CreatureAttack:
  case AudioEventKind::CreatureAlert:
    return "";
  }
  return "";
}

} // namespace

UAudioDirector::~UAudioDirector()
{
  if (Running.load())
  {
    Stop();
  }
  StopMusicScanner();
  ResetHousekeeping();
}

void UAudioDirector::Start(const AudioSettings &settings,
                           const std::filesystem::path &contentAudioDir,
                           const std::filesystem::path &soundsRoot,
                           const std::filesystem::path &musicRoot)
{
  if (Running.load())
  {
    return;
  }
  {
    std::lock_guard<std::mutex> lock(SettingsMutex);
    SettingsSnapshot = ClampAudioSettings(settings);
  }
  ContentAudioDir = contentAudioDir;
  SoundsRoot = soundsRoot;
  MusicRoot = musicRoot;
  ContentLoaded = false;
  UAudioApi::UpdateAmbience({});
  UAudioApi::Bind(&Queue);
  Running.store(true);
  Worker = std::thread([this]() { Run(); });
}

void UAudioDirector::Stop()
{
  if (!Running.load())
  {
    StopMusicScanner();
    return;
  }
  Running.store(false);
  if (Worker.joinable())
  {
    Worker.join();
  }
  StopMusicScanner();
  ResetHousekeeping();
  UAudioApi::Bind(nullptr);
}

void UAudioDirector::ApplySettings(const AudioSettings &settings)
{
  {
    std::lock_guard<std::mutex> lock(SettingsMutex);
    SettingsSnapshot = ClampAudioSettings(settings);
  }
}

void UAudioDirector::SetFocusMuted(bool muted) { FocusMuted.store(muted); }

void UAudioDirector::ApplyEffectiveVolumes()
{
  AudioSettings effective;
  {
    std::lock_guard<std::mutex> lock(SettingsMutex);
    effective = SettingsSnapshot;
  }
  if (FocusMuted.load() && !(Capture && Capture->Ready))
  {
    effective.Enabled = false;
  }
  Engine.ApplyVolumes(effective);
}

AudioSettings UAudioDirector::ReadSettingsSnapshot() const
{
  std::lock_guard<std::mutex> lock(SettingsMutex);
  return SettingsSnapshot;
}

void UAudioDirector::LoadContent()
{
  ContentLoaded = true;
  if (!Manifest.LoadFromFile((ContentAudioDir / "sounds.json").string()))
  {
    return;
  }
  LoadAudioMaterialMap((ContentAudioDir / "material_sounds.json").string());
  if (!MusicManifest.LoadFromFile(
          (ContentAudioDir / "music_manifest.json").string()))
  {
    CubatariumLogInfo("Audio", "music: no manifest — running without music");
  }

  const auto started = std::chrono::steady_clock::now();
  const std::size_t usableSets = Bank.Init(&Engine, Manifest, SoundsRoot);
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - started);
  const auto oneShots =
      std::count_if(Manifest.GetSets().begin(), Manifest.GetSets().end(),
                    [](const SoundSetDef &s) { return !s.Loop; });
  CubatariumLogInfo("Audio", "sound bank: " + std::to_string(usableSets) + "/" +
                                 std::to_string(oneShots) +
                                 " one-shot sets with files, " +
                                 std::to_string(elapsed.count()) + " ms");
  if (!Hk)
  {
    Hk = new HousekeepingState();
  }
}

void UAudioDirector::EnsureEngine(const AudioSettings &settings)
{
  if (settings.Enabled)
  {
    if (Engine.IsReady())
    {
      return;
    }
    if (DeviceRetryCooldownSec > 0.f)
    {
      return;
    }
    if (!Engine.Init(settings, Capture && Capture->Requested))
    {
      // Headless machine / no device: retry rarely, keep the game running.
      DeviceRetryCooldownSec = kDeviceRetrySeconds;
      return;
    }
    if (!ContentLoaded)
    {
      LoadContent();
    }
    return;
  }
  if (Engine.IsReady())
  {
    ResetHousekeeping();
    // Voices refer to the engine's node graph and must be freed first.
    Bank.Shutdown();
    Engine.Shutdown();
    ContentLoaded = false;
  }
}

std::uint32_t UAudioDirector::ResolveEventSet(const UAudioEvent &event) const
{
  using K = AudioEventKind;
  const auto *map = GetAudioMaterialMap();
  const auto *species =
      map && event.Subject[0] ? map->FindSpecies(event.Subject) : nullptr;
  if (event.Kind == K::BreakItem)
  {
    const std::string_view id(event.Subject);
    const auto prefix = id.substr(0, id.find('_'));
    const auto material = prefix == "wood"      ? "wood"
                          : prefix == "stone"   ? "stone"
                          : prefix == "leather" ? "cloth"
                                                : "metal";
    return Bank.ResolveId(std::string("break.") + material);
  }
  if (species)
  {
    if (event.Kind == K::Flutter)
      return Bank.ResolveId(species->Motion);
    const char *suffix = nullptr;
    switch (event.Kind)
    {
    case K::CreatureVoice:
      suffix = "idle";
      break;
    case K::CreatureAlert:
      suffix = "alert";
      break;
    case K::CreatureAttack:
      suffix = "attack";
      break;
    case K::CreatureHurt:
      suffix = "hurt";
      break;
    case K::CreatureDeath:
      suffix = "death";
      break;
    default:
      break;
    }
    if (suffix && !species->Voice.empty())
    {
      auto id = Bank.ResolveId(species->Voice + "." + suffix);
      if (id)
        return id;
    }
  }
  if (IsMaterialEvent(event.Kind) && event.MaterialId != 0)
  {
    const UMaterialSoundMap *materialMap = GetAudioMaterialMap();
    const SurfaceMaterialDef *material =
        materialMap ? materialMap->GetMaterial(event.MaterialId) : nullptr;
    if (material)
    {
      std::string setName;
      switch (event.Kind)
      {
      case AudioEventKind::Footstep:
      case AudioEventKind::Land:
        setName = material->FootstepSet;
        break;
      case AudioEventKind::DigHit:
        setName = material->DigSet;
        break;
      case AudioEventKind::Place:
        setName = material->PlaceSet;
        break;
      case AudioEventKind::DigComplete:
        setName =
            material->DugSet.empty() ? material->DigSet : material->DugSet;
        break;
      default:
        break;
      }
      if (!setName.empty())
      {
        return Bank.ResolveId(setName);
      }
    }
    // Fall through to the creature default set for unknown surfaces.
    if (event.Kind != AudioEventKind::Footstep &&
        event.Kind != AudioEventKind::Land)
    {
      return 0;
    }
  }
  if ((event.Kind == AudioEventKind::Footstep ||
       event.Kind == AudioEventKind::Land) &&
      event.Archetype != 255)
  {
    const CreatureSoundDefaultDef *def = FindCreatureFlavor(event.Archetype);
    if (def && !def->FootstepSet.empty())
    {
      return Bank.ResolveId(def->FootstepSet);
    }
  }
  return event.SetId;
}

float UAudioDirector::SampleJitter() { return Jitter(Random); }

void UAudioDirector::Run()
{
  const NativeThreadStackOwner nativeStack(NativeThreadKind::Audio);
  CubatariumSetWorkerJobKind("AudioDirector");
  const std::chrono::steady_clock::time_point start =
      std::chrono::steady_clock::now();
  std::vector<UAudioEvent> drained;
  drained.reserve(Queue.Capacity());
  AudioCapture capture;
  Capture = &capture;
  NowSec = DeviceRetryCooldownSec = 0.f;
  while (Running.load())
  {
    Queue.DrainWait(drained, kIdleTickMs);
    const float previous = NowSec;
    NowSec =
        std::chrono::duration<float>(std::chrono::steady_clock::now() - start)
            .count();
    const float dt = NowSec - previous;
    DeviceRetryCooldownSec = std::max(0.f, DeviceRetryCooldownSec - dt);
    const AudioSettings settings = ReadSettingsSnapshot();
    const bool hadContent = ContentLoaded;
    EnsureEngine(settings);
    if (!hadContent && ContentLoaded)
      DropEventsFromLoading(drained);
    if (Engine.IsReady())
    {
      ApplyEffectiveVolumes();
      const auto listener = UAudioApi::ReadListener();
      Engine.SetListener(listener);
      if (listener.Valid)
        Bank.SetListener(listener.X, listener.Y, listener.Z);
      capture.Render(static_cast<ma_engine *>(Engine.GetRawEngine()), dt);
      for (const auto &event : drained)
        HandleEvent(event, settings);
      TickHousekeeping(dt);
    }
    drained.clear();
  }
  if (capture.Ready)
    capture.Trace << "end\t" << capture.Frames << '\t' << capture.Peak << '\t'
                  << GetQueueOverflow() << '\t' << capture.Failed << '\n';
  Capture = nullptr;
  ResetHousekeeping();
  Bank.Shutdown();
  if (Engine.IsReady())
  {
    Engine.Shutdown();
  }
}

void UAudioDirector::DropEventsFromLoading(std::vector<UAudioEvent> &events)
{
  std::vector<UAudioEvent> late;
  Queue.DrainWait(late, 0);
  events.insert(events.end(), late.begin(), late.end());
  const auto last = std::find_if(events.rbegin(), events.rend(),
                                 [](const UAudioEvent &event)
                                 { return SurvivesBankLoad(event.Kind); });
  if (last == events.rend())
  {
    events.clear();
    return;
  }
  const UAudioEvent keep = *last;
  events.assign(1, keep);
}

void UAudioDirector::HandleEvent(const UAudioEvent &event,
                                 const AudioSettings & /*settings*/)
{
  if (!Engine.IsReady() || !Bank.IsReady())
  {
    return;
  }
  if (event.MaterialId && IsMaterialEvent(event.Kind))
  {
    const auto *map = GetAudioMaterialMap();
    auto *surface = map ? map->GetMaterial(event.MaterialId) : nullptr;
    if (surface && surface->Name == "fluid")
      return; // Fluids have their own movement cues, no solid impact.
  }
  const std::uint32_t bankId = [&]()
  {
    std::uint32_t id = ResolveEventSet(event);
    if (id == 0)
    {
      id = Bank.ResolveId(KindFallbackSet(event.Kind));
    }
    return id;
  }();
  if (bankId == 0)
  {
    // Unresolved sets (no SoundBank entry / mapping) drop silently: gameplay
    // must never pay for audio content gaps.
    return;
  }
  // Creature flavor reshapes the surface sound (heavier bodies pitch down
  // and repeat slower) — the "sound matches creature AND surface" rule.
  float pitchMul = 1.f;
  float intervalMul = 1.f;
  if (const CreatureSoundDefaultDef *flavor =
          FindCreatureFlavor(event.Archetype))
  {
    pitchMul = flavor->PitchMul;
    intervalMul = flavor->IntervalMul;
  }
  using K = AudioEventKind;
  const float size = std::clamp(event.Size, .25f, 2.5f);
  auto play = [&](uint32_t id, float gain, float pitch)
  {
    if (!id || Bank.IsOnCooldown(id, NowSec, intervalMul, event.EntityId))
      return false;
    const char *file = Bank.Play(id, event.X, event.Y, event.Z,
                                 pitch * pitchMul * (1.f + SampleJitter()),
                                 gain * (1.f + SampleJitter()), event.Strength);
    if (!file)
      return false;
    Bank.MarkPlayed(id, NowSec, event.EntityId);
    if (Capture && Capture->Ready)
      Capture->Trace << NowSec << '\t' << event.EntityId << '\t'
                     << event.Subject << '\t' << int(event.Kind) << '\t'
                     << event.MaterialId << '\t' << Bank.GetName(id) << '\t'
                     << file << '\t'
                     << int(Manifest.FindByName(Bank.GetName(id))->Bus) << '\t'
                     << gain << '\t' << pitch << '\n';
    return true;
  };
  if (event.Kind == K::Footstep || event.Kind == K::Land)
  {
    const auto *map = GetAudioMaterialMap();
    const auto *species = map ? map->FindSpecies(event.Subject) : nullptr;
    auto layer = species ? Bank.ResolveId(species->Motion) : 0;
    if (event.Archetype == 2)
      layer = 0;
    const auto weight = std::sqrt(size);
    const float pitch = std::clamp(1.13f - .15f * size, .79f, 1.15f);
    if (layer && layer != bankId)
      play(layer, .65f * weight, pitch);
    play(bankId, (layer ? .62f : 1.f) * weight, pitch);
  }
  else if (!play(bankId, 1.f, 1.f))
    return;
  EventsHandled.fetch_add(1);
}

void UAudioDirector::TickMusic(const AudioAmbienceSnapshot &amb, float fadeStep)
{
  ma_engine *maEngine = static_cast<ma_engine *>(Engine.GetRawEngine());
  if (!maEngine || !Hk)
  {
    return;
  }
  // Consume completed background music directory scan without blocking on I/O.
  {
    std::lock_guard<std::mutex> lock(MusicScan.Mutex);
    if (MusicScan.PublishedGeneration != Hk->ConsumedMusicScanGen)
    {
      Hk->ScannedFiles = MusicScan.PublishedFiles;
      Hk->ConsumedMusicScanGen = MusicScan.PublishedGeneration;
      Hk->MusicScanned = true;
      Hk->NextMusicScanSec = NowSec + kMusicRescanSec;
    }
  }
  // Music never stands in for a biome bed: an empty context fades the
  // music bus out and leaves ambience running on its own bus.
  const std::string biomeId =
      amb.Valid && amb.InGame ? std::string(amb.BiomeId) : std::string();
  const bool isNight = amb.Valid && amb.InGame && amb.IsNight;
  MusicSelection selection =
      MusicManifest.Select(Hk->ScannedFiles, biomeId, isNight);
  const bool contextChanged = selection.Context != Hk->Context;
  const bool scanDue = !Hk->InitialScanRequested || NowSec >= Hk->NextMusicScanSec;
  if ((contextChanged || !Hk->InitialScanRequested ||
       (selection.Files.empty() && scanDue)) &&
      (contextChanged || scanDue))
  {
    Hk->InitialScanRequested = true;
    Hk->NextMusicScanSec = NowSec + kMusicRescanSec;
    RequestMusicScan();
  }
  const bool selectionChanged =
      selection.Context != Hk->Context || selection.Files != Hk->Playlist;
  if (selectionChanged)
  {
    Hk->Context = selection.Context;
    Hk->Playlist = selection.Files;
    Hk->PlayOrder.resize(Hk->Playlist.size());
    std::iota(Hk->PlayOrder.begin(), Hk->PlayOrder.end(), 0);
    if (!Hk->PlayOrder.empty())
    {
      std::shuffle(Hk->PlayOrder.begin(), Hk->PlayOrder.end(), Random);
    }
    Hk->PlayPos = 0;
    Hk->MusicGiveUp = false;
    Hk->Unopenable.clear();
    CubatariumLogInfo("Audio", "music: context '" + Hk->Context + "' tracks=" +
                                   std::to_string(Hk->Playlist.size()));
    if (Hk->Playlist.empty())
    {
      StopStreamingLoop(Hk->Music);
    }
  }
  if (!Hk->Playlist.empty() && !Hk->MusicGiveUp)
  {
    const bool finished = Hk->Music.FadingOut < 0 && Hk->Music.Active >= 0 &&
                          Hk->Music.Ready[Hk->Music.Active] &&
                          ma_sound_at_end(&Hk->Music.Slots[Hk->Music.Active]);
    const bool idle = Hk->Music.Active < 0 && Hk->Music.FadingOut < 0 &&
                      Hk->Music.FadingIn < 0;
    if (selectionChanged || finished || idle)
    {
      bool started = false;
      for (std::size_t attempt = 0; attempt < Hk->Playlist.size(); ++attempt)
      {
        if (Hk->PlayPos >= Hk->PlayOrder.size())
        {
          std::shuffle(Hk->PlayOrder.begin(), Hk->PlayOrder.end(), Random);
          if (Hk->PlayOrder.size() > 1 &&
              Hk->Music.SetName == Hk->Playlist[Hk->PlayOrder.front()])
          {
            std::swap(Hk->PlayOrder.front(), Hk->PlayOrder.back());
          }
          Hk->PlayPos = 0;
        }
        const std::string &trackFile = Hk->Playlist[Hk->PlayOrder[Hk->PlayPos]];
        ++Hk->PlayPos;
        if (ContainsPath(Hk->Unopenable, trackFile))
        {
          continue;
        }
        if (StartLoopCrossfade(Engine, maEngine, Hk->Music, trackFile,
                               MusicRoot / trackFile, false,
                               MusicManifest.GetGain(), AudioBus::Music))
        {
          started = true;
          break;
        }
        Hk->Unopenable.push_back(trackFile);
        CubatariumLogInfo("Audio", "music: failed to open " + trackFile);
      }
      if (!started)
      {
        Hk->MusicGiveUp = true;
        CubatariumLogInfo("Audio", "music: context '" + Hk->Context +
                                       "' has no playable files");
        StopStreamingLoop(Hk->Music);
      }
    }
  }
  else if (Hk->Playlist.empty())
  {
    StopStreamingLoop(Hk->Music);
  }
  AdvanceLoopFade(Hk->Music, fadeStep);
}

void UAudioDirector::TickHousekeeping(float dt)
{
  if (!Engine.IsReady() || !Hk)
  {
    return;
  }
  ma_engine *maEngine = static_cast<ma_engine *>(Engine.GetRawEngine());
  if (!maEngine)
  {
    return;
  }

  const AudioAmbienceSnapshot amb = UAudioApi::ReadAmbience();
  const float crossfadeSec =
      std::max(0.5f, MusicManifest.GetCrossfadeSeconds());
  // Music and environmental layers have separate clocks. Do not query
  // playlists or rebuild the mix on every gameplay event.
  if (NowSec >= Hk->NextContext)
  {
    const auto previous = Hk->NextContext;
    Hk->NextContext = NowSec + .1f;
    if (!Capture || !Capture->Requested || ReadSettingsSnapshot().Music > 0)
      TickMusic(amb,
                previous > 0 ? (NowSec - previous + .1f) / crossfadeSec : 0);
    const auto *map = GetAudioMaterialMap();
    Hk->Mix = map ? AmbientMix::From(amb, *map) : AmbientMix{};
    if (Hk->LastBiomeId != amb.BiomeId)
    {
      Hk->LastBiomeId = amb.BiomeId;
      CubatariumLogInfo("Audio", "biome '" + Hk->LastBiomeId + "' ambience: " +
                                     std::to_string(Hk->Mix.Layers.size()) +
                                     " layers");
    }
    for (const auto &[name, amount] : Hk->Mix.Layers)
    {
      if (Hk->Beds.count(name))
        continue;
      auto *set = Manifest.FindByName(name);
      if (!set || !set->Loop || set->Files.empty())
        continue;
      auto &bed = Hk->Beds[name];
      // Retain a failed bed until leaving its context to avoid retry storms.
      const auto count = set->Files.size();
      auto &last = Hk->LastClip[name];
      auto first =
          std::uniform_int_distribution<std::size_t>(0, count - 1)(Random);
      if (count > 1 && last == first + 1)
        first = (first + 1) % count;
      for (std::size_t i = 0; i < count; ++i)
      {
        auto index = (first + i) % count;
        const auto &file = set->Files[index];
        auto *group = static_cast<ma_sound_group *>(
            Engine.GetRawGroup(AudioBus::Ambient));
        if (ma_sound_init_from_file(
                maEngine, (SoundsRoot / file).string().c_str(),
                MA_SOUND_FLAG_STREAM | MA_SOUND_FLAG_NO_SPATIALIZATION, group,
                nullptr, &bed.Sound) != MA_SUCCESS)
          continue;
        ma_sound_set_looping(&bed.Sound, MA_TRUE);
        ma_sound_set_volume(&bed.Sound, 0.f);
        if (ma_sound_start(&bed.Sound) != MA_SUCCESS)
        {
          ma_sound_uninit(&bed.Sound);
          continue;
        }
        last = index + 1;
        bed.Ready = true;
        if (Capture && Capture->Ready)
          Capture->Trace << NowSec << "\tstart\t" << name << '\t' << file
                         << '\n';
        break;
      }
    }
  }

  TickEmitters(amb, maEngine, dt);
  // The surface closes over the listener's head within a fifth of a second.
  Engine.SetSubmerged(Hk->Water.Advance(
      amb.Valid && amb.InGame && amb.Submerged ? 1.f : 0.f,
      dt * AmbientLevel::TransitionSeconds / .2f));
  for (auto it = Hk->Beds.begin(); it != Hk->Beds.end();)
  {
    auto &bed = it->second;
    const auto found = Hk->Mix.Layers.find(it->first);
    const float target = found == Hk->Mix.Layers.end() ? 0.f : found->second;
    const float before = bed.Level.Value;
    const float level = bed.Level.Advance(target, dt);
    if (bed.Ready && level != before)
    {
      const auto *def = Manifest.FindByName(it->first);
      ma_sound_set_volume(&bed.Sound, level * def->BaseGain);
      if (Capture && Capture->Ready)
        Capture->Trace << NowSec << "\tlevel\t" << it->first << '\t' << level
                       << '\n';
    }
    if (!level && !target)
      it = Hk->Beds.erase(it);
    else
      ++it;
  }
  if (!amb.Valid || !amb.InGame)
  {
    Hk->NextStingerSec = Hk->NextThunder = 0;
    return;
  }
  const auto listener = UAudioApi::ReadListener();
  auto detail = [&](const std::string &name, float radius, float gain = 1.f)
  {
    auto id = Bank.ResolveId(name);
    if (!id)
      return;
    std::uniform_real_distribution<float> offset(-radius, radius);
    auto file = Bank.Play(id, listener.X + offset(Random), listener.Y,
                          listener.Z + offset(Random), 1.f, gain, 1.f);
    if (file && Capture && Capture->Ready)
      Capture->Trace << NowSec << "\tdetail\t" << name << '\t' << file << '\n';
  };
  if (amb.Torch && NowSec >= Hk->NextTorch)
  {
    detail("ambient.torch.crackle", .45f);
    Hk->NextTorch =
        NowSec + std::uniform_real_distribution<float>(1.2f, 3.8f)(Random);
  }
  if (amb.Storm && Hk->Mix.Outside > .4f)
  {
    if (!Hk->NextThunder)
      Hk->NextThunder = NowSec + 2.f;
    if (NowSec >= Hk->NextThunder)
    {
      // Low thunder passes through walls better than rain.
      detail("ambient.thunder", 15.f, std::sqrt(Hk->Mix.Weather));
      Hk->NextThunder =
          NowSec + std::uniform_real_distribution<float>(9.f, 32.f)(Random);
    }
  }
  else
    Hk->NextThunder = 0;
  if (!Hk->NextStingerSec)
    Hk->NextStingerSec = NowSec + 4.f;
  if (NowSec >= Hk->NextStingerSec)
  {
    Hk->NextStingerSec = NowSec + std::uniform_real_distribution<float>(
                                      kStingerMinSec, kStingerMaxSec)(Random);
    const auto *map = GetAudioMaterialMap();
    // Pick a biome in proportion to its contribution, including near seams.
    float total = 0.f;
    std::string key = amb.BiomeId;
    for (const auto &b : amb.Biomes)
      if (b.Weight > 0)
      {
        total += b.Weight;
        if (std::uniform_real_distribution<float>(0, total)(Random) < b.Weight)
          key = b.Id;
      }
    auto *biome = map ? map->ResolveBiome(key) : nullptr;
    if (biome)
    {
      const auto &pool =
          amb.IsNight ? biome->NightStingers : biome->DayStingers;
      if (!pool.empty())
      {
        auto index = std::uniform_int_distribution<std::size_t>(
            0, pool.size() - 1)(Random);
        if (pool.size() > 1 && Hk->LastDetail == pool[index])
          index = (index + 1) % pool.size();
        Hk->LastDetail = pool[index];
        detail(Hk->LastDetail, 8.f, Hk->Mix.Weather);
      }
    }
  }
}

void UAudioDirector::TickEmitters(const AudioAmbienceSnapshot &amb,
                                  void *engine, float dt)
{
  for (auto &[id, voice] : Hk->Emitters)
    voice.Target = 0.f;
  if (amb.Valid && amb.InGame)
    for (const auto &source : amb.Emitters)
    {
      const auto *set = Manifest.FindByName(EmitterSet(source.Kind));
      if (!source.Id || !set || !set->Loop || set->Files.empty())
        continue;
      const auto [it, added] = Hk->Emitters.try_emplace(source.Id);
      auto &voice = it->second;
      if (added)
      {
        const auto &file = set->Files[source.Id % set->Files.size()];
        auto *group =
            static_cast<ma_sound_group *>(Engine.GetRawGroup(set->Bus));
        voice.Ready =
            ma_sound_init_from_file(
                static_cast<ma_engine *>(engine),
                (SoundsRoot / file).string().c_str(), MA_SOUND_FLAG_STREAM,
                group, nullptr, &voice.Sound) == MA_SUCCESS;
        if (voice.Ready)
        {
          voice.Gain = set->BaseGain;
          ma_sound_set_looping(&voice.Sound, MA_TRUE);
          ma_sound_set_volume(&voice.Sound, 0.f);
          ma_sound_set_attenuation_model(&voice.Sound,
                                         ma_attenuation_model_inverse);
          ma_sound_set_min_distance(&voice.Sound, set->BaseDistance * .5f);
          ma_sound_set_max_distance(&voice.Sound, USoundBank::kMaxDistance);
          // Neighbours playing the same file must not add up in phase.
          ma_sound_set_pitch(&voice.Sound, .94f + .012f * float(source.Id % 11));
          ma_sound_set_position(&voice.Sound, source.X, source.Y, source.Z);
          ma_sound_start(&voice.Sound);
          if (Capture && Capture->Ready)
            Capture->Trace << NowSec << "\temitter\t" << set->Name << '\t'
                           << file << '\n';
        }
      }
      // A failed voice stays silent until it leaves the list.
      voice.Target = source.Weight;
      if (voice.Ready)
        ma_sound_set_position(&voice.Sound, source.X, source.Y, source.Z);
    }
  // Emitters come and go within the scan radius: fade in half a second.
  const float step = dt * AmbientLevel::TransitionSeconds / .5f;
  for (auto it = Hk->Emitters.begin(); it != Hk->Emitters.end();)
  {
    auto &voice = it->second;
    const float level = voice.Level.Advance(voice.Target, step);
    if (voice.Ready)
      ma_sound_set_volume(&voice.Sound, level * voice.Gain);
    if (level <= 0.f && voice.Target <= 0.f)
      it = Hk->Emitters.erase(it);
    else
      ++it;
  }
}

void UAudioDirector::RequestMusicScan()
{
  std::lock_guard<std::mutex> lock(MusicScan.Mutex);
  MusicScan.Root = MusicRoot;
  if (!MusicScan.Thread.joinable())
  {
    MusicScan.StopRequested = false;
    MusicScan.Thread = std::thread([this]() { RunMusicScanner(); });
  }
  MusicScan.ScanRequested = true;
  MusicScan.Cv.notify_one();
}

void UAudioDirector::StopMusicScanner()
{
  {
    std::lock_guard<std::mutex> lock(MusicScan.Mutex);
    MusicScan.StopRequested = true;
    MusicScan.ScanRequested = false;
  }
  MusicScan.Cv.notify_one();
  if (MusicScan.Thread.joinable())
  {
    MusicScan.Thread.join();
  }
  std::lock_guard<std::mutex> lock(MusicScan.Mutex);
  MusicScan.StopRequested = false;
  MusicScan.ScanInFlight = false;
}

void UAudioDirector::RunMusicScanner()
{
  const NativeThreadStackOwner nativeStack(NativeThreadKind::Audio);
  CubatariumSetWorkerJobKind("AudioMusicScanner");
  for (;;)
  {
    std::filesystem::path rootToScan;
    {
      std::unique_lock<std::mutex> lock(MusicScan.Mutex);
      MusicScan.Cv.wait(lock,
                        [this]() {
                          return MusicScan.StopRequested ||
                                 MusicScan.ScanRequested;
                        });
      if (MusicScan.StopRequested)
      {
        return;
      }
      MusicScan.ScanRequested = false;
      MusicScan.ScanInFlight = true;
      rootToScan = MusicScan.Root;
    }

    std::vector<std::string> files = ListMusicFiles(rootToScan);

    {
      std::lock_guard<std::mutex> lock(MusicScan.Mutex);
      MusicScan.PublishedFiles = std::move(files);
      ++MusicScan.PublishedGeneration;
      MusicScan.ScanInFlight = false;
    }
  }
}

void UAudioDirector::ResetHousekeeping()
{
  StopMusicScanner();
  if (Hk)
  {
    Hk->Music.FreeSlot(0);
    Hk->Music.FreeSlot(1);
    delete Hk;
    Hk = nullptr;
  }
}

} // namespace cutum
