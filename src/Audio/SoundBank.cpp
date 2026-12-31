#include "Audio/SoundBank.h"

#include "Audio/AudioEngine.h"
#include "Audio/SoundManifest.h"
#include "ThirdParty/miniaudio.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <iostream>

namespace cutum
{

namespace
{

// Split the overlap budget across files. Two copies of each let a group of
// creatures share a set without cutting each other off. Copies share PCM.
constexpr std::size_t kVoicesPerSet = 4;
constexpr std::size_t kMinCopies = 2;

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
  // Gain at the listener when each voice started, for replacement decisions.
  std::vector<float> Audible;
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
          std::max(kMinCopies,
                   (kVoicesPerSet + def.Files.size() - 1) / def.Files.size());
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
            ma_sound_set_attenuation_model(&sound,
                                           ma_attenuation_model_inverse);
            ma_sound_set_min_distance(&sound, set.BaseDistance * 0.5f);
            ma_sound_set_max_distance(&sound, kMaxDistance);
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

  State_->Audible.assign(State_->Voices.size(), 0.f);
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
  float gain = set->BaseGain * gainMul * strength;
  float audible = gain;
  if (set->BaseDistance > 0.f)
  {
    const float dx = x - Ear[0], dy = y - Ear[1], dz = z - Ear[2];
    const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (distance >= kMaxDistance)
      return nullptr;
    gain *= EdgeFade(distance);
    const float nearest = set->BaseDistance * .5f;
    audible = gain * std::min(1.f, nearest / std::max(distance, 1e-3f));
  }
  const auto playing = [&](std::size_t i)
  { return ma_sound_is_playing(&State_->Voices[i]) == MA_TRUE; };
  // At the limit a louder sound replaces the faintest one, a fainter is lost.
  std::size_t active = 0, faintest = State_->Voices.size();
  for (std::size_t i = 0; i < State_->Voices.size(); ++i)
    if (playing(i))
    {
      ++active;
      if (faintest == State_->Voices.size() ||
          State_->Audible[i] < State_->Audible[faintest])
        faintest = i;
    }
  if (active >= kMaxPlaying)
  {
    if (State_->Audible[faintest] >= audible)
      return nullptr;
    ma_sound_stop(&State_->Voices[faintest]);
  }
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
  // Prefer an idle copy, then the faintest busy one.
  std::size_t voice = clip.First + clip.Next;
  for (std::size_t i = 0; i < clip.Count; ++i)
  {
    const auto candidate = clip.First + (clip.Next + i) % clip.Count;
    if (!playing(candidate))
    {
      voice = candidate;
      break;
    }
    if (State_->Audible[candidate] < State_->Audible[voice])
      voice = candidate;
  }
  if (playing(voice) && State_->Audible[voice] > audible)
    return nullptr;
  clip.Next = (voice - clip.First + 1) % clip.Count;
  auto &sound = State_->Voices[voice];
  State_->Audible[voice] = audible;
  ma_sound_set_pitch(&sound, pitch);
  ma_sound_set_volume(&sound, gain);
  if (set->BaseDistance > 0.f)
    ma_sound_set_position(&sound, x, y, z);
  if (ma_sound_seek_to_pcm_frame(&sound, 0) != MA_SUCCESS ||
      ma_sound_start(&sound) != MA_SUCCESS)
    return nullptr;
  return clip.File.c_str();
}

float USoundBank::EdgeFade(float distance)
{
  return std::clamp((kMaxDistance - distance) / (kMaxDistance - kFadeStart), 0.f,
                    1.f);
}

std::size_t USoundBank::CountPlaying() const
{
  std::size_t count = 0;
  if (State_)
    for (const auto &voice : State_->Voices)
      count += ma_sound_is_playing(&voice) == MA_TRUE;
  return count;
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
