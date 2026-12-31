#include "Test/TestSupport.h"
#include "World/Physics/PhysicsProfile.h"

#include <cstdlib>
#include <iostream>

static constexpr cutum::test::FatalExpectations Expect{"physics_profile_parse_test"};

int main()
{
  using cutum::PhysicsProfile;
  Expect(cutum::PhysicsProfileFromString("primitive") ==
             PhysicsProfile::Primitive,
         "primitive parse failed");
  Expect(cutum::PhysicsProfileFromString("standard") ==
             PhysicsProfile::Standard,
         "standard parse failed");
  Expect(cutum::PhysicsProfileFromString("advanced") ==
             PhysicsProfile::Advanced,
         "advanced parse failed");
  Expect(cutum::PhysicsProfileFromString("unknown") ==
             PhysicsProfile::Primitive,
         "fallback parse failed");
  std::cout << "physics_profile_parse_test: OK" << std::endl;
  return 0;
}
