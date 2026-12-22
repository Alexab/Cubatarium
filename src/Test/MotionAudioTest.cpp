#include "Audio/MotionAudio.h"
#include <iostream>
#include <stdexcept>
using namespace cutum;
using K = AudioEventKind;
static int Run()
{
  CreatureLocomotionFacts f;
  CreatureFootstepAudioState s;
  auto step = [&](std::optional<K> expected)
  {
    f.animPhase += 3.15f;
    if (MotionSound(f, s, .5f) != expected)
      throw std::runtime_error("motion mismatch");
  };
  f.horizontalSpeed = 2.f;
  step({});
  step(K::Footstep);
  f.inWater = f.inFluid = f.onFluidBottom = true;
  step(K::Splash);
  step(K::Wade);
  f.headInWater = true;
  step({}); // Walking on the bottom with the head under water is silent.
  f.onGround = false;
  f.swimming = true;
  step({});
  f.headInWater = false;
  f.verticalSpeed = 0;
  f.onFluidBottom = true;
  step(K::Surface);
  step(K::Wade); // Supported, although UpdateSwimming clears OnGround.
  f.headInWater = true;
  f.verticalSpeed = .6f;
  step({}); // Leaving the bottom.
  f.verticalSpeed = 0;
  f.horizontalSpeed = 0;
  step({});
  f.swimming = true;
  f.onGround = f.onFluidBottom = false;
  step({});
  f.verticalSpeed = .4f;
  step({});
  f.verticalSpeed = 0;
  f.horizontalSpeed = 2;
  for (int i = 0; i < 60; ++i)
  {
    if (MotionSound(f, s, .1f))
      throw std::runtime_error("sound while swimming");
  }
  f.swimming = false;
  f.inWater = false;
  f.onGround = true;
  step({}); // lava
  f.inFluid = false;
  step(K::Footstep);
  f.mode = CreatureMovementMode::Flying;
  f.state = LocomotionState::Fly;
  step(K::Flutter);
  f.state = LocomotionState::Glide;
  step({});
  f = {};
  s = {};
  f.inWater = f.inFluid = f.headInWater = f.swimming = true;
  f.onGround = false;
  step({});
  f.headInWater = false;
  step(K::Surface);
  f.headInWater = true;
  step({});
  f.headInWater = false;
  step({}); // Bobbing.
  // A hunt with a strike every second: one alert, no idle calls.
  CreatureFootstepAudioState calls;
  int alerts = 0, idle = 0;
  auto listen = [&](bool hunting, float seconds, bool player = false)
  {
    alerts = idle = 0;
    for (float t = 0; t < seconds; t += .05f)
    {
      const auto call = CreatureCall(calls, 7, hunting, player, .05f);
      alerts += call == K::CreatureAlert;
      idle += call == K::CreatureVoice;
    }
  };
  listen(false, 31.f);
  if (alerts || !idle)
    throw std::runtime_error("idle calls");
  listen(true, 60.f);
  if (alerts != 1 || idle)
    throw std::runtime_error("one alert per hunt");
  listen(false, 5.f);
  if (alerts || idle)
    throw std::runtime_error("call right after a hunt");
  listen(true, 1.f);
  if (alerts != 1)
    throw std::runtime_error("new hunt");
  calls = {};
  int cries = 0;
  for (int i = 0; i < 600; ++i) // Ten seconds of drowning at 60 Hz.
    cries += HurtIsAudible(calls, 2.f / 60.f);
  if (cries < 5 || cries > 7)
    throw std::runtime_error("drain cries");
  if (!HurtIsAudible(calls, 1.f) || !HurtIsAudible(calls, 1.f))
    throw std::runtime_error("every hit cries");
  calls = {};
  listen(false, 90.f, true);
  if (alerts || idle)
    throw std::runtime_error("player calls");
  std::cout << "Motion checks passed\n";
  return 0;
}
int main()
{
  try
  {
    return Run();
  }
  catch (const std::exception &e)
  {
    std::cerr << "FAILED: " << e.what() << '\n';
    return 1;
  }
}
