#include "Render/Engine/CaveFog.h"

#include <iostream>

using cutum::CaveFogState;

static int Failures = 0;
static void Check(bool ok, const char *what)
{
  if (!ok)
  {
    std::cerr << "FAIL: " << what << '\n';
    ++Failures;
  }
}

int main()
{
  Check(CaveFogState::EnclosureFor(15) == 0.0f, "open sky is not enclosed");
  Check(CaveFogState::EnclosureFor(0) == 1.0f, "darkness is enclosed");
  for (int light = 1; light <= 15; ++light)
    Check(CaveFogState::EnclosureFor(light) <=
              CaveFogState::EnclosureFor(light - 1),
          "more sky light never encloses more");

  Check(CaveFogState::ColorScale(0.0f, 0.0f) == 1.0f,
        "the surface picture keeps the exact fog colour");
  Check(CaveFogState::ColorScale(0.0f, 1.0f) < 0.03f, "dark rock fades to dark");
  Check(CaveFogState::ColorScale(1.0f, 1.0f) == 1.0f,
        "terrain beyond the cave mouth keeps the sky colour");

  Check(CaveFogState::EnclosureUnderWater(1.0f) == 0.0f,
        "open water keeps the exact fog colour at any depth");
  Check(CaveFogState::EnclosureUnderWater(0.0f) == 1.0f,
        "water under a closed roof is enclosed");

  CaveFogState state;
  state.UpdateEnclosure(std::nullopt);
  Check(!state.Settled && state.Enclosure == 0.0f, "unknown light changes nothing");
  state.UpdateEnclosure(1.0f);
  Check(state.Enclosure == 1.0f, "a world entered in a cave starts dark");
  state.UpdateEnclosure(0.0f);
  Check(state.Enclosure > 0.8f && state.Enclosure < 1.0f, "leaving is gradual");
  state.UpdateEnclosure(std::nullopt);
  Check(state.Enclosure > 0.8f, "unknown light keeps the state");
  for (int i = 0; i < 200; ++i)
    state.UpdateEnclosure(0.0f);
  Check(state.Enclosure == 0.0f, "the surface state is reached exactly");

  for (int i = 0; i < CaveFogState::Directions; ++i)
    state.SetNextSlope(static_cast<float>(i));
  Check(state.Slopes[5] == 5.0f && state.NextDirection().x == 1.0f,
        "slopes fill in the order of the directions");
  return Failures == 0 ? 0 : 1;
}
