#include "Audio/SoundBank.h"

#include "Audio/AudioEngine.h"
#include "Audio/SoundManifest.h"
#include "ThirdParty/miniaudio.h"

#include <algorithm>
#include <deque>
#include <iostream>

namespace cutum
{

namespace
{

// Split the overlap budget across files, retaining at least one per variant.
constexpr std::size_t kVoicesPerSet = 4;
/// World sounds fade to nothing this far out regardless of the set's
/// reference distance (linear distance model).
constexpr float kMaxSoundDistance = 72.f;

std::filesystem::path ResolveVariantPath(const std::filesystem::path &root,
                                         const std::string &relative)
{
  return root / std::filesystem::path(relative);
}

} // namespace

struct USoundBank::State
{
  // Initialized ma_sound nodes cannot move. Only successful loads stay here.
  std::deque<ma_sound> Voices;
};

USoundBank::~USoundBank()
{
  if (Ready)
  {
    Shutdown();
  }
}

std::size_t USoundBank::Init(UAudioEngine *engine,
                             const USoundManifest &manifest,
                             const std::filesystem::path &soundsRoot)
{
  Shutdown();
  ma_engine *maEngine = static_cast<ma_engine *>(engine->GetRawEngine());
  if (!maEngine)
  {
    return 0;
  }

  Sets.clear();
  IdsByName.clear();
  State_ = new State();

  std::size_t usableSets = 0;
  for (const SoundSetDef &def : manifest.GetSets())
  {
    if (def.Loop || def.Files.empty() || def.Name.empty() ||
        ResolveId(def.Name))
    {
      // Ambience loops stream through the director's loop pairs, not the
      // one-shot voice pool.
      continue;
    }
    BankSet set;
    set.Name = def.Name;
    set.Bus = def.Bus;
    set.BaseGain = def.BaseGain;
    set.BaseDistance = def.BaseDistance;
    set.MinIntervalSec = def.MinIntervalSec;

    ma_sound_group *group =
        static_cast<ma_sound_group *>(engine->GetRawGroup(def.Bus));
    const ma_sound_flags flags = static_cast<ma_sound_flags>(
        (set.BaseDistance > 0.f)
            ? MA_SOUND_FLAG_DECODE
            : (MA_SOUND_FLAG_DECODE | MA_SOUND_FLAG_NO_SPATIALIZATION));

    for (const auto &variant : def.Files)
    {
      BankSet::Variant clip{variant, State_->Voices.size()};
      const std::filesystem::path fullPath =
          ResolveVariantPath(soundsRoot, variant);
      const std::string pathStr = fullPath.string();

      const auto copies =
          (kVoicesPerSet + def.Files.size() - 1) / def.Files.size();
      for (std::size_t i = 0; i < copies; ++i)
      {
        State_->Voices.emplace_back();
        ma_sound &sound = State_->Voices.back();
        const ma_result result = ma_sound_init_from_file(
            maEngine, pathStr.c_str(), flags, group, nullptr, &sound);
        if (result == MA_SUCCESS)
        {
          if (set.BaseDistance > 0.f)
          {
            ma_sound_set_min_distance(&sound, set.BaseDistance * 0.5f);
            ma_sound_set_max_distance(&sound, kMaxSoundDistance);
          }
          ++clip.Count;
        }
        else
        {
          State_->Voices.pop_back();
          std::cerr << "WARN: Audio: unreadable sound: " << pathStr
                    << std::endl;
          break;
        }
      }
      if (clip.Count)
      {
        set.Order.push_back(set.Variants.size());
        set.Variants.push_back(std::move(clip));
      }
    }
    if (!set.Variants.empty())
    {
      ++usableSets;
      set.Cursor = set.Order.size();
      IdsByName[set.Name] = static_cast<std::uint32_t>(Sets.size() + 1);
      Sets.push_back(std::move(set));
    }
  }

  Ready = true;
  return usableSets;
}

void USoundBank::Shutdown()
{
  if (State_)
  {
    for (auto &voice : State_->Voices)
      ma_sound_uninit(&voice);
    delete State_;
    State_ = nullptr;
  }
  Sets.clear();
  IdsByName.clear();
  Ready = false;
}

std::uint32_t USoundBank::ResolveId(const std::string &name) const
{
  auto it = IdsByName.find(name);
  return it == IdsByName.end() ? 0 : it->second;
}

const char *USoundBank::GetName(std::uint32_t bankId) const
{
  if (bankId == 0 || bankId > Sets.size())
  {
    return "";
  }
  return Sets[bankId - 1].Name.c_str();
}

USoundBank::BankSet *USoundBank::GetSet(std::uint32_t bankId)
{
  if (bankId == 0 || bankId > Sets.size())
  {
    return nullptr;
  }
  return &Sets[bankId - 1];
}

const USoundBank::BankSet *USoundBank::GetSet(std::uint32_t bankId) const
{
  if (bankId == 0 || bankId > Sets.size())
  {
    return nullptr;
  }
  return &Sets[bankId - 1];
}

const char *USoundBank::Play(std::uint32_t bankId, float x, float y, float z,
                             float pitch, float gainMul, float strength)
{
  auto *set = GetSet(bankId);
  if (!set || !State_)
    return nullptr;
  // Shuffle each bag once. Never repeat at the boundary when alternatives
  // exist.
  auto &order = set->Order;
  if (set->Cursor == order.size())
  {
    std::shuffle(order.begin(), order.end(), Random);
    if (order.size() > 1 && order.front() == set->Last)
      std::swap(order[0], order[1]);
    set->Cursor = 0;
  }
  set->Last = order[set->Cursor++];
  auto &clip = set->Variants[set->Last];
  auto &sound = State_->Voices[clip.First + clip.Next];
  clip.Next = (clip.Next + 1) % clip.Count;
  ma_sound_set_pitch(&sound, pitch);
  ma_sound_set_volume(&sound, set->BaseGain * gainMul * strength);
  if (set->BaseDistance > 0.f)
    ma_sound_set_position(&sound, x, y, z);
  if (ma_sound_seek_to_pcm_frame(&sound, 0) != MA_SUCCESS ||
      ma_sound_start(&sound) != MA_SUCCESS)
    return nullptr;
  return clip.File.c_str();
}

bool USoundBank::IsOnCooldown(std::uint32_t bankId, float nowSec,
                              float intervalMul, std::uint32_t source) const
{
  const auto *set = GetSet(bankId);
  if (!set || set->MinIntervalSec <= 0)
    return false;
  for (const auto &stamp : set->Recent)
    if (stamp.Id == source &&
        nowSec - stamp.Time < set->MinIntervalSec * intervalMul)
      return true;
  return false;
}

void USoundBank::MarkPlayed(std::uint32_t bankId, float nowSec,
                            std::uint32_t source)
{
  if (auto *set = GetSet(bankId))
  {
    auto *oldest = &set->Recent.front();
    for (auto &stamp : set->Recent)
    {
      if (stamp.Id == source)
      {
        oldest = &stamp;
        break;
      }
      if (stamp.Time < oldest->Time)
        oldest = &stamp;
    }
    *oldest = {source, nowSec};
  }
}

} // namespace cutum
