#include "Audio/SoundBank.h"
#include "Audio/AudioApi.h"
#include "Audio/AudioDirector.h"
#include "Audio/AudioEngine.h"
#include "Audio/SoundManifest.h"
#include "ThirdParty/miniaudio.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <set>
#include <stdexcept>

namespace cutum
{
void CubatariumSetWorkerJobKind(const char *) {}
void CubatariumLogInfo(const char *, const std::string &) {}
void CubatariumLogError(const char *, const std::string &s)
{
  std::cerr << s << '\n';
}
} // namespace cutum

using namespace cutum;
using json = nlohmann::json;
namespace fs = std::filesystem;
static void check(bool result, const std::string &label)
{
  if (!result)
    throw std::runtime_error(label);
}

struct Clips
{
  fs::path dir =
      fs::temp_directory_path() /
      ("cubatarium-audio-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  Clips()
  {
    check(fs::create_directory(dir), "test folder");
    for (int n = 1; n <= 5; ++n)
    {
      ma_encoder enc;
      auto config = ma_encoder_config_init(ma_encoding_format_wav,
                                           ma_format_s16, 1, 44100);
      check(ma_encoder_init_file(
                (dir / (std::to_string(n) + ".wav")).string().c_str(), &config,
                &enc) == MA_SUCCESS,
            "wav init");
      short wave[4096];
      for (int i = 0; i < 4096; ++i)
        wave[i] = short(3000 * std::sin(0.03 * n * i));
      check(ma_encoder_write_pcm_frames(&enc, wave, 4096, nullptr) ==
                MA_SUCCESS,
            "write");
      ma_encoder_uninit(&enc);
    }
  }
  ~Clips()
  {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};
// Optional, with the real local sound pack. This exercises the same director,
// buses and miniaudio graph as the game without opening an output device.
static void CaptureRoute(const fs::path &sounds, const fs::path &dir)
{
  using namespace std::chrono_literals;
  using K = AudioEventKind;
  check(fs::create_directories(dir), "capture folder must be new");
#ifdef _WIN32
  check(!_putenv_s("CUBATARIUM_AUDIO_QA", dir.string().c_str()), "qa env");
#else
  check(!setenv("CUBATARIUM_AUDIO_QA", dir.string().c_str(), 1), "qa env");
#endif
  UMaterialSoundMap map;
  check(map.LoadFromFile("content/audio/material_sounds.json"), "materials");
  UAudioDirector audio;
  audio.Start(AudioSettings{}, "content/audio", sounds, dir / "music");
  AudioListenerSnapshot listener;
  listener.FwdY = 0;
  listener.FwdZ = -1;
  listener.Valid = true;
  UAudioApi::UpdateListener(listener);
  auto post = [&](K kind, std::string material = "", std::string subject = "",
                  unsigned id = 1)
  {
    UAudioEvent ev;
    ev.Kind = kind;
    ev.EntityId = id;
    ev.SetSubject(subject);
    if (!material.empty())
    {
      for (unsigned i = 1; i <= map.GetMaterialCount(); ++i)
        if (map.GetMaterial(i)->Name == material)
          ev.MaterialId = i;
      check(ev.MaterialId != 0, material);
    }
    ev.Z = -1.f;
    if (subject == "wolf" || subject == "cow")
    {
      ev.Archetype = 1;
      ev.Size = subject == "wolf" ? .65f : 1.55f;
    }
    UAudioApi::Post(ev);
  };
  auto pause = [](int ms)
  { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
  post(K::UiOpen);
  for (int i = 0; i < 500 && !audio.GetEventsHandled(); ++i)
    pause(20);
  check(audio.GetEventsHandled() == 1, "director startup");
  pause(400);
  post(K::Footstep, "stone");
  pause(440);
  post(K::Splash);
  pause(650);
  post(K::Wade);
  pause(500);
  post(K::BottomStep, "stone");
  pause(540);
  post(K::BottomStep, "sand");
  pause(540);
  post(K::Swim);
  pause(900);
  for (auto mat :
       {"stone", "wood", "metal", "glass", "soil", "sand", "snow", "leaf"})
  {
    post(K::DigHit, mat);
    pause(300);
    post(K::DigComplete, mat);
    pause(530);
    post(K::Place, mat);
    pause(400);
  }
  post(K::DigComplete, "stone");
  post(K::BreakItem, "", "iron_pickaxe");
  pause(740);
  for (auto item : {"wood_bow", "stone_sword", "iron_shield", "leather_legs"})
  {
    post(K::BreakItem, "", item);
    pause(640);
  }
  for (auto species : {"wolf", "cow"})
  {
    post(K::Footstep, "grass", species, 2);
    pause(420);
    post(K::Footstep, "stone", species, 2);
    pause(420);
    post(K::CreatureVoice, "", species, 2);
    pause(2050);
  }
  post(K::CreatureVoice, "", "wolf", 3);
  pause(600);
  post(K::Flutter, "", "owl", 4);
  pause(560);
  post(K::Flutter, "", "bee", 5);
  pause(660);
  post(K::Slither, "", "tortoise", 6);
  pause(520);
  for (auto k :
       {K::CreatureAlert, K::CreatureAttack, K::CreatureHurt, K::CreatureDeath})
  {
    post(k, "", "wolf", 2);
    pause(900);
  }
  post(K::CreatureVoice, "", "trout", 8); // Quiet by design.
  pause(540);
  for (auto k : {K::Pickup, K::UiClick, K::Eat, K::Drink, K::Equip, K::Unequip,
                 K::MeleeSwing, K::MeleeHit, K::RangedShot, K::ArrowImpact,
                 K::ItemLand, K::Craft, K::Surface, K::UiClose})
  {
    post(k);
    pause(570);
  }
  AudioAmbienceSnapshot amb{};
  amb.Valid = amb.InGame = true;
  amb.Wind = .55f;
  amb.Biomes[0] = {"forest", 1.f};
  auto mix = [&](const char *weather, float rain, float snow, int ms)
  {
    std::snprintf(amb.BiomeId, sizeof amb.BiomeId, "%s", amb.Biomes[0].Id);
    amb.Storm = std::string(weather) == "storm";
    amb.Rain = rain;
    amb.Snow = snow;
    UAudioApi::UpdateAmbience(amb);
    pause(ms);
  };
  mix("clear", 0, 0, 3500);
  amb.Biomes[0] = {"plains", 1.f};
  mix("cloudy", 0, 0, 1200);
  amb.Biomes[0] = {"forest", 1.f};
  amb.IsNight = true;
  amb.Torch = true;
  mix("cloudy", 0, 0, 2200);
  amb.Torch = false;
  mix("rain", .3f, 0, 1400);
  mix("rain", 1.f, 0, 2700);
  mix("storm", 1.f, 0, 3500);
  mix("snow", 1.f, 1, 3600);
  amb.Biomes[0] = {"deep_dark", 1.f};
  mix("storm", 1.f, 0, 3400);
  amb.Biomes[0] = {"forest", 1.f};
  mix("clear", 0, 0, 3400);
  // Walk past a stream and a torch, dive, then come back.
  amb.Emitters[0] = {11, AudioEmitterKind::Water, 2.f, 0.f, -2.f, 1.f};
  amb.Emitters[1] = {12, AudioEmitterKind::Fire, -2.f, 1.f, -1.f, .6f};
  amb.Emitters[2] = {13, AudioEmitterKind::Lava, 0.f, -1.f, 4.f, .8f};
  mix("clear", 0, 0, 2000);
  amb.Submerged = true;
  mix("clear", 0, 0, 1800);
  amb.Submerged = false;
  mix("clear", 0, 0, 900);
  UAudioApi::UpdateAmbience({});
  pause(4400);
  audio.Stop();
  check(!audio.GetQueueOverflow() && !UAudioApi::IsBound(), "audio shutdown");
}
static int Run(int argc, char **argv)
{
  Clips clips;
  UAudioEngine engine;
  check(engine.Init(AudioSettings{}, true), "offline mixer");
  USoundBank bank;
  USoundManifest manifest;
  json root;
  std::ifstream("content/audio/sounds.json") >> root;
  auto defs = root["sets"];
  for (auto &s : root["sets"])
    s["files"] = {"1.wav"};
  for (int pass = 0; pass < 2; ++pass)
  {
    auto &sets = root["sets"];
    std::reverse(sets.begin(), sets.end());
    check(manifest.Load(&root), "load manifest");
    bank.Init(&engine, manifest, clips.dir);
    unsigned count = 0;
    for (auto &d : manifest.GetSets())
    {
      auto id = bank.ResolveId(d.Name);
      if (d.Loop)
      {
        check(!id, "stream in bank");
        continue;
      }
      ++count;
      check(id && bank.GetName(id) == d.Name, d.Name);
    }
    check(count >= 33 && bank.GetSetCount() == count &&
              bank.ResolveId("unknown") == 0,
          "set count");
  }
  for (int n : {1, 2, 3, 5})
  {
    json files = json::array({"missing.wav"});
    for (int i = 1; i <= n; ++i)
    {
      files.push_back(std::to_string(i) + ".wav");
      if (i == 2)
        files.push_back("missing2.wav");
    }
    files.push_back("missing3.wav");
    root["sets"] = json::array(
        {{{"name", "absent"}, {"files", {"absent.wav"}}},
         {{"name", "hit"}, {"files", files}, {"min_interval_sec", .2}},
         {{"name", "next"}, {"files", {"1.wav"}}}});
    check(manifest.Load(&root) && bank.Init(&engine, manifest, clips.dir) == 2,
          "partial bank");
    check(!bank.ResolveId("absent") && bank.ResolveId("next") == 2, "ids");
    auto id = bank.ResolveId("hit");
    bank.MarkPlayed(id, 1, 7);
    check(bank.IsOnCooldown(id, 1.1f, 1, 7) &&
              !bank.IsOnCooldown(id, 1.1f, 1, 8) &&
              !bank.IsOnCooldown(id, 1.25f, 1, 7),
          "source cooldown");
    std::string last;
    for (int bag = 0; bag < 3; ++bag)
    {
      std::set<std::string> filesPlayed;
      for (int i = 0; i < n; ++i)
      {
        auto *file = bank.Play(id, 0, 0, 0, 1, 1, 1);
        check(file && (n == 1 || last != file), "adjacent repeat");
        filesPlayed.insert(file);
        last = file;
        float pcm[4096]{};
        check(ma_engine_read_pcm_frames(
                  static_cast<ma_engine *>(engine.GetRawEngine()), pcm, 2048,
                  nullptr) == MA_SUCCESS,
              "decode");
        check(*std::max_element(pcm, pcm + 4096) > .005f, "empty mixer output");
      }
      check(filesPlayed.size() == n, "unreachable variation");
    }
  }
  {
    auto *mixer = static_cast<ma_engine *>(engine.GetRawEngine());
    auto drain = [&]()
    {
      float pcm[4096]{};
      for (int i = 0; i < 4; ++i)
        ma_engine_read_pcm_frames(mixer, pcm, 2048, nullptr);
    };
    root["sets"] = json::array(
        {{{"name", "world"}, {"files", {"1.wav"}}, {"distance", 10}},
         {{"name", "crowd"},
          {"files", {"1.wav", "2.wav", "3.wav", "4.wav", "5.wav"}},
          {"distance", 10}},
         {{"name", "ui"}, {"files", {"2.wav"}}, {"distance", 0}}});
    check(manifest.Load(&root) && bank.Init(&engine, manifest, clips.dir) == 3,
          "voice sets");
    const auto world = bank.ResolveId("world"), ui = bank.ResolveId("ui");
    drain();
    bank.SetListener(100, 0, 0);
    check(USoundBank::EdgeFade(10) == 1 && USoundBank::EdgeFade(72) == 0 &&
              USoundBank::EdgeFade(60) == .5f,
          "edge fade");
    check(!bank.Play(world, 0, 0, 0, 1, 1, 1) && !bank.CountPlaying(),
          "beyond the audible limit");
    check(bank.Play(ui, 0, 0, 0, 1, 1, 1) != nullptr, "flat sounds never cull");
    check(bank.Play(world, 40, 0, 0, 1, 1, 1) != nullptr, "within the limit");
    // Four copies: more sources overlap, then a louder one wins the faintest.
    drain();
    for (int i = 0; i < 4; ++i)
      check(bank.Play(world, 80.f + i, 0, 0, 1, 1, 1) != nullptr, "overlap");
    check(bank.CountPlaying() == 4, "no voice was cut");
    check(!bank.Play(world, 50, 0, 0, 1, 1, 1), "faint sound cut a loud one");
    check(bank.Play(world, 100, 0, 0, 1, 1, 1) && bank.CountPlaying() == 4,
          "loud sound replaces the faintest");
    drain();
    check(!bank.CountPlaying(), "voices end");
    json many = json::array();
    for (int i = 0; i < 20; ++i)
      many.push_back({{"name", "m" + std::to_string(i)},
                      {"files", {"1.wav"}},
                      {"distance", 10}});
    root["sets"] = many;
    check(manifest.Load(&root) && bank.Init(&engine, manifest, clips.dir) == 20,
          "many sets");
    for (int i = 0; i < 80; ++i)
      bank.Play(1 + i % 20, 90, 0, 0, 1, 1, 1);
    check(bank.CountPlaying() == USoundBank::kMaxPlaying, "global limit");
    check(bank.Play(1, 100, 0, 0, 1, 1, 1) &&
              bank.CountPlaying() <= USoundBank::kMaxPlaying,
          "a close sound still plays");
    check(SurvivesBankLoad(AudioEventKind::UiOpen) &&
              !SurvivesBankLoad(AudioEventKind::Footstep),
          "events from loading");
    bank.SetListener(0, 0, 0);
  }
  {
    // A bright tone nearly disappears under water, a low one stays.
    auto *mixer = static_cast<ma_engine *>(engine.GetRawEngine());
    auto level = [&](float pitch)
    {
      root["sets"] = json::array({{{"name", "tone"}, {"files", {"5.wav"}}}});
      check(manifest.Load(&root) &&
                bank.Init(&engine, manifest, clips.dir) == 1 &&
                bank.Play(1, 0, 0, 0, pitch, 1, 1),
            "tone");
      float pcm[2048]{};
      check(ma_engine_read_pcm_frames(mixer, pcm, 1024, nullptr) == MA_SUCCESS,
            "tone mix");
      double sum = 0;
      for (int i = 512; i < 2048; ++i)
        sum += pcm[i] * pcm[i];
      return std::sqrt(sum / 1536);
    };
    const double high = level(4.f), low = level(.25f);
    engine.SetSubmerged(1.f);
    check(level(4.f) < .15 * high && level(.25f) > .7 * low, "water filter");
    engine.SetSubmerged(0.f);
    check(std::abs(level(4.f) - high) < .01 * high, "dry route is unchanged");
  }
  root["sets"] = json::array();
  check(manifest.Load(&root) && bank.Init(&engine, manifest, clips.dir) == 0 &&
            !bank.Play(1, 0, 0, 0, 1, 1, 1),
        "empty");
  if (argc > 1)
  {
    root["sets"] = defs;
    check(manifest.Load(&root), "real packs");
    bank.Init(&engine, manifest, argv[1]);
    for (const auto &d : manifest.GetSets())
    {
      if (d.Loop)
        continue;
      auto id = bank.ResolveId(d.Name);
      check(id != 0, d.Name);
      std::set<std::string> actual;
      for (auto &f : d.Files)
      {
        auto *played = bank.Play(id, 0, 0, 0, 1, 1, 1);
        check(played != nullptr, f);
        actual.insert(played);
      }
      check(actual == std::set<std::string>(d.Files.begin(), d.Files.end()),
            "files " + d.Name);
      // Let the set finish, otherwise the voice limit refuses the next ones.
      float pcm[8192];
      while (bank.CountPlaying())
        check(ma_engine_read_pcm_frames(
                  static_cast<ma_engine *>(engine.GetRawEngine()), pcm, 4096,
                  nullptr) == MA_SUCCESS,
              "finish " + d.Name);
    }
    std::cout << "Verified actual one-shot sets: " << bank.GetSetCount()
              << '\n';
  }
  bank.Shutdown();
  engine.Shutdown();
  if (argc > 2)
    CaptureRoute(argv[1], argv[2]);
  std::cout << "Sound bank checks passed\n";
  return 0;
}
int main(int argc, char **argv)
{
  try
  {
    return Run(argc, argv);
  }
  catch (const std::exception &e)
  {
    std::cerr << "FAILED: " << e.what() << '\n';
    return 1;
  }
}
