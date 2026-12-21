#include "Audio/MotionAudio.h"
#include <iostream>
#include <stdexcept>
using namespace cutum;
using K = AudioEventKind;
int main()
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
  step(K::BottomStep);
  f.onGround = false;
  f.swimming = true;
  step(K::BottomStep); // Supported, although UpdateSwimming clears OnGround.
  f.verticalSpeed = .6f;
  step(K::Swim); // Leaving the bottom.
  f.verticalSpeed = 0;
  f.horizontalSpeed = 0;
  step({});
  f.swimming = true;
  f.onGround = f.onFluidBottom = false;
  step({});
  f.verticalSpeed = .4f;
  step(K::Swim);
  f.verticalSpeed = 0;
  f.horizontalSpeed = 2;
  for (int i = 0; i < 60; ++i)
  {
    const auto sound = MotionSound(f, s, .1f);
    if (sound && sound != K::Swim)
      throw std::runtime_error("step while swimming");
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
  std::cout << "Motion checks passed\n";
}
