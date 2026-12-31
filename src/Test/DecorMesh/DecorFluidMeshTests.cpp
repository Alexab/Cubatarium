#include "Test/DecorMesh/DecorMeshTestCommon.h"

namespace decor_mesh_test
{

#if defined(SECTION_LIGHT_BINDING_DRIVER)
void TestFluidSilhouetteCoverage(const std::string &directory)
{
  const std::string source = cutum::UShaderProgram::LoadShaderSource(directory + "fshader_greedy.glsl");
  const auto begin = source.find("uniform highp usampler3D uFluidMediumPages;");
  const auto end = source.find("float computeUnderwaterFogFactor(");
  Expect(begin < end && end != std::string::npos, "desktop fluid trace source present");
  const std::string version = "#version 330 core\n";
  const auto vertex = version +
      "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.-1.,0,1);}";
  // The centre ray just clips the top corner of the step at (7.5, 8.5).
  // Its negative X subsample reaches the lower floor through clear water.
  const auto fragment = version + source.substr(begin, end - begin) + R"(
    uniform float uValue;
    uniform int expected;
    // Keep the disabled path dynamic as in the main shader. NVIDIA folds a
    // literal -1 into the unreachable surface lookup and rejects the program.
    uniform int disabledAxis;
    out vec4 color;
    bool visible(float x, int axis) {
        float wet, dry, full;
        uint kind, visits, signature;
        bool starts, pending;
        return traceFluidPixel(vec3(9.625,10.625,8), vec3(x,7.5,8),
            vec3(0.02,0,0), vec3(0,0,0.02), axis, wet, dry, full, kind, starts,
            visits, signature, pending) && wet > 0.0 && !pending;
    }
    bool roofPrefix() {
        float wet, dry, full;
        uint kind, visits, signature;
        bool starts, pending;
        bool complete = traceFluidPixel(vec3(9,15,8), vec3(9,16.5,8),
            vec3(0), vec3(0), 1, wet, dry, full, kind, starts, visits, signature, pending);
        return !complete && !pending && starts && kind == 1u &&
            abs(wet - 0.375) < 0.0001 && abs(dry - 0.125) < 0.0001 &&
            abs(full - 1.5) < 0.0001;
    }
    void main() {
        bool ok = !visible(6.5001, disabledAxis) && !visible(6.52, 1)
                  && visible(6.5001, 1) == (expected == 1);
        if (uFluidMediumSections.y > 1)
            ok = ok && (roofPrefix() == (expected == 1));
        color = vec4(ok ? uValue : 0.0, 0, 0, 1);
    })";
  cutum::UShaderProgram program;
  Expect(program.CreateFromStrings(vertex, fragment), "fluid silhouette probe links");
  GLuint textures[2]{};
  glGenTextures(2, textures);
  const auto upload = [&](int slot, int side, const uint16_t *data) {
    glActiveTexture(GL_TEXTURE1 + slot);
    glBindTexture(GL_TEXTURE_3D, textures[slot]);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_R16UI, side, side, side, 0,
                 GL_RED_INTEGER, GL_UNSIGNED_SHORT, data);
  };
  const uint16_t tag = 1;
  upload(0, 1, &tag);
  program.Use();
  program.SetInt("uFluidMediumPageTags", 1);
  program.SetInt("uFluidMediumPages", 2);
  program.SetInt("disabledAxis", -1);
  glUniform3i(program.GetUniformLocation("uFluidMediumSections"), 1, 1, 1);
  glUniform1ui(program.GetUniformLocation("uFluidMediumTag"), tag);
  for (int mode = 0; mode < 4; ++mode)
  {
    std::array<uint16_t, 4096> cells{};
    for (int z = 0; z < 16; ++z)
      for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x)
        {
          const bool floor = y == 7 && mode != 3;
          const bool step = y == 8 && (x >= 8 || mode == 0);
          cells[x + 16 * (y + 16 * z)] = floor ? 2 : step ? (mode == 2 ? 0 : 2) : 384;
        }
    upload(1, 16, cells.data());
    program.Use();
    program.SetInt("expected", mode == 1);
    ProbeWorkingProgram(program, "uValue", "fluid silhouette, full wall, unknown and absent floor");
    // Same view after an X/Z slide. Only the wrapped physical slot
    // contains water and the wall. A logical lookup would read unknown.
    std::array<uint16_t, 8> tags{};
    tags[0] = tag;
    upload(0, 2, tags.data());
    std::vector<uint16_t> ring(32 * 32 * 32);
    for (int z = 0; z < 16; ++z)
      for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x)
          ring[x + 16 + 32 * (y + 32 * (z + 16))] = cells[x + 16 * (y + 16 * z)];
    // Under a missing ceiling page the source surface is 1/8 below
    // the boundary. Only water contributes a verified wet segment.
    const std::array<uint16_t, 4> cap{2, 0x170, 0, 1};
    ring[25 + 32 * (15 + 32 * 24)] = cap[mode];
    upload(1, 32, ring.data());
    program.Use();
    glUniform3i(program.GetUniformLocation("uFluidMediumSections"), 2, 2, 2);
    glUniform3i(program.GetUniformLocation("uFluidMediumCellOffset"), 16, 0, 16);
    ProbeWorkingProgram(program, "uValue", "fluid silhouette and solid endpoint use the same ring slot");
    program.Use();
    glUniform3i(program.GetUniformLocation("uFluidMediumSections"), 1, 1, 1);
    glUniform3i(program.GetUniformLocation("uFluidMediumCellOffset"), 0, 0, 0);
    program.Unuse();
    upload(0, 1, &tag);
  }
  glDeleteTextures(2, textures);
}
#endif

#if defined(SECTION_LIGHT_BINDING_DRIVER)
void TestFluidPageCheck(const std::string &directory)
{
  using namespace cutum;
  const std::string source = cutum::UShaderProgram::LoadShaderSource(directory + "fshader_greedy.glsl");
  const auto begin = source.find("uniform highp usampler3D uFluidMediumPages;");
  const auto end = source.find("float computeUnderwaterFogFactor(");
  const std::string version = "#version 330 core\n";
  const auto vertex = version +
      "void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);"
      "gl_Position=vec4(p*2.-1.,0,1);}";
  const auto fragment = version + source.substr(begin, end - begin) + R"(
    uniform sampler2D uStart;
    uniform sampler2D uEnd;
    layout(location = 0) out uvec4 result;
    layout(location = 1) out uvec4 sums;
    void main() {
        ivec2 p = ivec2(gl_FragCoord.xy);
        vec3 a = texelFetch(uStart, p, 0).xyz, b = texelFetch(uEnd, p, 0).xyz;
        float wet, dry, full; uint kind, visits, signature;
        bool starts, pending, blocked; ivec3 blocker;
        bool complete = traceFluidMedium(a, b, wet, dry, full, kind, starts,
                                         visits, signature, pending, blocked, blocker);
        bool matters = rayMayMeetFluid(a, b);
        result = uvec4(floatBitsToUint(wet), kind,
                       uint(complete) | uint(starts) << 1 | uint(pending) << 2 |
                       uint(blocked) << 3 | uint(matters) << 4, visits);
        // A second ray a quarter pixel aside, as the silhouette retry sends
        // it. Where the crossing test drops it, the walk has to fail.
        vec3 c = b + (fract(b * 7.31) - 0.5) * 0.12;
        float wet2, dry2, full2; uint kind2, visits2, signature2;
        bool starts2, pending2, blocked2; ivec3 blocker2;
        bool complete2 = traceFluidMedium(a, c, wet2, dry2, full2, kind2, starts2,
                                          visits2, signature2, pending2, blocked2, blocker2);
        bool pruned = blocked && crossesFluidCell(a, c, blocker);
        sums = uvec4(floatBitsToUint(dry), floatBitsToUint(full), uint(pruned), uint(complete2));
    })";
  UShaderProgram program;
  Expect(program.CreateFromStrings(vertex, fragment), "fluid page check probe links");

  constexpr int kPages = 5, kSide = kPages * CHUNK_SIZE, kRays = 128;
  std::mt19937 random(20261222);
  const auto chance = [&](double p) { return std::bernoulli_distribution(p)(random); };
  std::vector<uint16_t> cells(static_cast<size_t>(kSide) * kSide * kSide, kMediumDry);
  std::vector<uint32_t> flagged(kPages * kPages * kPages), plain(flagged.size());
  constexpr uint32_t kTag = 7;
  for (int pz = 0; pz < kPages; ++pz)
    for (int py = 0; py < kPages; ++py)
      for (int px = 0; px < kPages; ++px)
      {
        std::vector<uint16_t> page(CHUNK_VOLUME, kMediumDry);
        const int content = std::uniform_int_distribution<int>(0, 9)(random);
        for (int i = 0; i < CHUNK_VOLUME; ++i)
        {
          const int y = i / CHUNK_SIZE % CHUNK_SIZE;
          if (content == 7 && y < 6)
            page[i] = static_cast<uint16_t>(0x100 | (y == 5 ? 112 : 128));
          else if (content == 8 && chance(0.02))
            page[i] = kMediumBlocked;
          else if (content == 9 && y < 9)
            page[i] = chance(0.01) ? kMediumUnknown : uint16_t(0x180);
        }
        for (int i = 0; i < CHUNK_VOLUME; ++i)
          cells[(px * CHUNK_SIZE + i % CHUNK_SIZE) +
                kSide * ((py * CHUNK_SIZE + i / CHUNK_SIZE % CHUNK_SIZE) +
                         kSide * (pz * CHUNK_SIZE + i / (CHUNK_SIZE * CHUNK_SIZE)))] = page[i];
        const size_t index = px + kPages * (py + kPages * pz);
        const bool missing = chance(0.04);
        plain[index] = missing ? 0u : kTag;
        flagged[index] = missing ? 0u : kTag | MediumPageFlags(page.data(), page.size());
      }

  std::vector<glm::vec4> starts(kRays * kRays), ends(kRays * kRays);
  std::uniform_real_distribution<float> anywhere(-0.4f, kSide - 0.6f);
  std::uniform_int_distribution<int> whole(0, kSide - 1), kind(0, 7);
  for (size_t i = 0; i < starts.size(); ++i)
  {
    glm::vec3 a(anywhere(random), anywhere(random), anywhere(random));
    glm::vec3 b(anywhere(random), anywhere(random), anywhere(random));
    const int k = kind(random);
    if (k == 0) // both ends on cell faces: ties on every axis
      a = glm::vec3(whole(random), whole(random), whole(random)) + 0.5f,
      b = glm::vec3(whole(random), whole(random), whole(random)) + 0.5f;
    if (k == 1) // the usual target: a point on a block face
      b[i % 3] = static_cast<float>(whole(random)) + 0.5f;
    if (k == 2) // axis parallel
      b[(i + 1) % 3] = a[(i + 1) % 3], b[(i + 2) % 3] = a[(i + 2) % 3];
    if (k == 3) // exact diagonal through edges and corners
    {
      a = glm::vec3(whole(random), whole(random), whole(random));
      const int reach = std::min({whole(random), kSide - 1 - int(a.x), kSide - 1 - int(a.y),
                                  kSide - 1 - int(a.z)});
      b = a + glm::vec3(static_cast<float>(reach));
    }
    starts[i] = glm::vec4(a, 0.f);
    ends[i] = glm::vec4(b, 0.f);
  }

  GLuint textures[4]{}, targets[2]{}, framebuffer{}, vao{};
  glGenTextures(4, textures);
  glGenTextures(2, targets);
  glGenFramebuffers(1, &framebuffer);
  glGenVertexArrays(1, &vao);
  const auto nearest = [](GLenum target)
  {
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  };
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_3D, textures[0]);
  nearest(GL_TEXTURE_3D);
  glTexImage3D(GL_TEXTURE_3D, 0, GL_R16UI, kSide, kSide, kSide, 0, GL_RED_INTEGER,
               GL_UNSIGNED_SHORT, cells.data());
  for (int n = 0; n < 2; ++n)
  {
    glActiveTexture(GL_TEXTURE3 + n);
    glBindTexture(GL_TEXTURE_2D, textures[2 + n]);
    nearest(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, kRays, kRays, 0, GL_RGBA, GL_FLOAT,
                 (n ? ends : starts).data());
  }
  glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
  for (int n = 0; n < 2; ++n)
  {
    glActiveTexture(GL_TEXTURE5);
    glBindTexture(GL_TEXTURE_2D, targets[n]);
    nearest(GL_TEXTURE_2D);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI, kRays, kRays, 0, GL_RGBA_INTEGER,
                 GL_UNSIGNED_INT, nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + n, GL_TEXTURE_2D,
                           targets[n], 0);
  }
  const GLenum buffers[] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
  glDrawBuffers(2, buffers);
  Expect(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
         "fluid page check target complete");
  using Pixels = std::vector<glm::uvec4>;
  const auto trace = [&](const std::vector<uint32_t> &tags, Pixels &result, Pixels &sums)
  {
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_3D, textures[1]);
    nearest(GL_TEXTURE_3D);
    glTexImage3D(GL_TEXTURE_3D, 0, GL_R32UI, kPages, kPages, kPages, 0, GL_RED_INTEGER,
                 GL_UNSIGNED_INT, tags.data());
    program.Use();
    program.SetInt("uFluidMediumPages", 1);
    program.SetInt("uFluidMediumPageTags", 2);
    program.SetInt("uStart", 3);
    program.SetInt("uEnd", 4);
    glUniform3i(program.GetUniformLocation("uFluidMediumSections"), kPages, kPages, kPages);
    glUniform1ui(program.GetUniformLocation("uFluidMediumTag"), kTag);
    glBindVertexArray(vao);
    glViewport(0, 0, kRays, kRays);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    result.resize(kRays * kRays);
    sums.resize(kRays * kRays);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glReadPixels(0, 0, kRays, kRays, GL_RGBA_INTEGER, GL_UNSIGNED_INT, result.data());
    glReadBuffer(GL_COLOR_ATTACHMENT1);
    glReadPixels(0, 0, kRays, kRays, GL_RGBA_INTEGER, GL_UNSIGNED_INT, sums.data());
  };
  Pixels bare, bareSums, described, describedSums;
  trace(plain, bare, bareSums);
  trace(flagged, described, describedSums);
  const auto real = [](uint32_t bits)
  {
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
  };
  size_t wet = 0, complete = 0, dropped = 0, missed = 0, undescribed = 0, differ = 0;
  size_t pruned = 0, lost = 0;
  for (size_t i = 0; i < bare.size(); ++i)
  {
    const bool effect = (bare[i].z & 1u) && real(bare[i].x) > 0.f;
    const bool drop = !(described[i].z & 16u);
    wet += effect;
    complete += bare[i].z & 1u;
    dropped += drop;
    missed += effect && drop;
    undescribed += !(bare[i].z & 16u);
    pruned += bareSums[i].z;
    lost += bareSums[i].z && bareSums[i].w;
    differ += bare[i].x != described[i].x || bare[i].y != described[i].y ||
              (bare[i].z & 15u) != (described[i].z & 15u) || bareSums[i] != describedSums[i];
  }
  std::cout << "fluid_page_check rays=" << bare.size() << " complete=" << complete
            << " wet=" << wet << " dropped=" << dropped << " missed=" << missed
            << " differ=" << differ << " pruned=" << pruned << " lost=" << lost << std::endl;
  Expect(lost == 0 && pruned > 300, "a dropped silhouette retry could not have completed");
  Expect(missed == 0, "the page check never drops a ray with a wet part");
  Expect(undescribed == 0, "pages without a description are always walked");
  Expect(differ == 0, "page descriptions do not change the walk");
  Expect(wet > 500 && complete > 2000 && dropped > 1000,
         "the rays cover water and walks that can be dropped");
  program.Unuse();
  glBindVertexArray(0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &framebuffer);
  glDeleteVertexArrays(1, &vao);
  glDeleteTextures(4, textures);
  glDeleteTextures(2, targets);
  glActiveTexture(GL_TEXTURE0);
  Expect(glGetError() == GL_NO_ERROR, "fluid page check probe leaves no GL errors");
}
#endif

void TestCrossGrassVisibleWithFrustum(cutum::UBlockWorld &world,
                                             cutum::UBlockRegistry &registry)
{
  for (int x = 0; x < 4; ++x)
  {
    for (int z = 0; z < 4; ++z)
    {
      world.SetBlock(glm::ivec3(x, 10, z), kStone);
      world.SetBlock(glm::ivec3(x, 11, z), kTallGrass);
    }
  }

  cutum::UChunkMeshCache cache;
  cache.SetRenderSettings(MakeFrustumMeshSettings());
  cache.SetRenderDistanceChunks(4);

  const glm::vec3 camera_pos(2.0f, 12.5f, 6.0f);
  RebuildAndCull(cache, world, registry, camera_pos);

  const std::vector<cutum::CrossInstanceBatch> &cross_batches =
      cache.GetCrossBatches();
  if (cross_batches.empty())
  {
    std::cerr << "decor diagnostics: greedy_cache="
              << cache.GetGreedyCacheSize()
              << " vertices=" << cache.GetGreedyVertexCount()
              << " dirty=" << cache.GetDirtyCount() << '\n';
  }
  Expect(!cross_batches.empty(), "cross batches should not be empty");
  Expect(CountCrossInstances(cross_batches) >= 4,
         "cross grass instances should be present with frustum culling");
}

void TestCrossUnrelatedDemand(cutum::UBlockRegistry &registry)
{
  using namespace cutum;
  for (const bool retain_grass : {false, true})
  {
    UBlockWorld world;
    world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    world.SetLightingConfigurationIdentity(static_cast<uint64_t>(LightingMode::Flat));
    UChunkMeshCache cache;
    auto settings = MakeFrustumMeshSettings();
    settings.Lighting = LightingMode::Flat;
    settings.FrustumCulling = false;
    cache.SetRenderSettings(settings);
    for (int x : {0, 2})
    {
      world.SetBlock({x * CHUNK_SIZE + 4, 3, 4}, kStone);
      if (retain_grass)
        world.SetBlock({x * CHUNK_SIZE + 4, 4, 4}, kTallGrass);
      cache.RebuildChunkImmediate(world, registry, {x, 0, 0});
    }
    const auto visible = [&]()
    {
      cache.UpdateVisibleInstances(Frustum{}, glm::mat4(1), glm::vec3(0));
      return CountCrossInstances(cache.GetCrossBatches());
    };
    Expect(cache.GetGreedyCacheSize() == 2 && visible() == (retain_grass ? 2 : 0),
           "publish two separated sections before advancing demand");

    // Choose the unrelated section by actual iteration order on this STL.
    // Only the other section publishes a new plant before the next flatten.
    const auto stale = ChunkMeshCaptureAdmissionTestAccess::FirstGreedySection(cache);
    const glm::ivec3 peer(2 - stale.x, 0, 0);
    world.SetBlock({peer.x * CHUNK_SIZE + 7, 4, 4}, kTallGrass);
    cache.MarkDirty(peer);
    cache.RebuildChunkImmediate(world, registry, peer);
    Expect(ChunkMeshCaptureAdmissionTestAccess::FirstGreedySection(cache) == stale,
           "replacing an existing peer preserves the first section");
    const auto *chunk = world.GetChunkManager().GetChunk(stale);
    cache.GetRenderDemandStore().NoteDemand(
        stale, cache.GetChunkMeshRevision(stale) + 1, chunk->GetLightFieldRevision(),
        0, 1.0, cache.GetCaptureStore().WorldEpoch(), chunk->GetIncarnation());
    Expect(visible() == (retain_grass ? 3 : 1),
           retain_grass ? "pending replacement keeps its prior grass alongside the new peer plant"
                        : "pending stone-only section cannot suppress grass in another section");
    if (retain_grass && kChunkDemandShadow())
    {
      // Inject an actual publication mismatch, then repair it without
      // moving the camera or installing a new mesh.
      auto &demand = cache.GetRenderDemandStore();
      const auto installed = cache.GetMeshPublishRevs(stale);
      demand.NotePublishedRevs(stale, installed.geom_rev + 1, installed.light_rev);
      ChunkMeshCaptureAdmissionTestAccess::InvalidateCrossList(cache);
      Expect(visible() == 2, "bad publication must reject only its own plants");
      const auto key = cache.GetCullRevision();
      demand.NotePublishedRevs(stale, installed.geom_rev, installed.light_rev);
      Expect(visible() == 3 && cache.GetCullRevision() != key,
             "recovered contributor must invalidate the partial GPU selection");
    }
  }
}

void TestCampfireStoneMesh(cutum::UBlockWorld &world,
                                  cutum::UBlockRegistry &registry)
{
  const glm::ivec3 anchor(20, 11, 20);
  world.SetBlock(anchor + glm::ivec3(-1, 0, 0), kStone);
  world.SetBlock(anchor + glm::ivec3(0, 0, -1), kStone);
  world.SetBlock(anchor + glm::ivec3(0, 0, 1), kStone);
  world.SetBlock(anchor + glm::ivec3(1, 0, 0), kStone);
  world.SetBlock(anchor + glm::ivec3(0, 1, 0), kFire);

  cutum::UChunkMeshCache cache;
  cache.SetRenderSettings(MakeFrustumMeshSettings());
  cache.SetRenderDistanceChunks(4);

  const glm::vec3 camera_pos(glm::vec3(anchor) + glm::vec3(0.5f, 2.5f, 4.0f));
  RebuildAndCull(cache, world, registry, camera_pos);

  const auto &refs = cache.GetGreedyOpaqueCutoutRefs();
  Expect(CountGreedyVerticesForBlock(cache, refs, kStone) > 0,
         "campfire stone ring should produce opaque greedy vertices");
}

void
TestGreedyAlphaCutoutIsMaterialScoped(cutum::UBlockWorld &world,
                                      cutum::UBlockRegistry &registry)
{
  using cutum::ShouldUseGreedyAlphaCutout;
  Expect(!ShouldUseGreedyAlphaCutout(false, true, false),
         "opaque alpha discard must stay disabled for ordinary materials");
  Expect(ShouldUseGreedyAlphaCutout(false, false, true),
         "opaque alpha discard must follow the cutout material flag");
  Expect(ShouldUseGreedyAlphaCutout(true, true, false),
         "transparent passes must retain their pass-wide alpha policy");
  Expect(!ShouldUseGreedyAlphaCutout(true, false, true),
         "transparent passes must not inherit opaque material cutout state");

  const glm::ivec3 stone_pos(32, 10, 32);
  const glm::ivec3 leaves_pos(32, 11, 32);
  world.SetBlock(stone_pos, kStone);
  world.SetBlock(leaves_pos, kCutoutLeaves);

  cutum::UChunkMeshCache cache;
  cache.SetRenderSettings(MakeFrustumMeshSettings());
  cache.SetRenderDistanceChunks(4);
  RebuildAndCull(cache, world, registry, glm::vec3(32.5f, 13.5f, 36.0f));

  const auto &opaque_refs = cache.GetGreedyOpaqueCutoutRefs();
  const auto *stone_batch = FindGreedyBatchForBlock(cache, opaque_refs, kStone);
  const auto *leaves_batch =
      FindGreedyBatchForBlock(cache, opaque_refs, kCutoutLeaves);
  Expect(stone_batch != nullptr && !stone_batch->AlphaCutout,
         "ordinary stone batches must not request alpha discard");
  Expect(leaves_batch != nullptr && leaves_batch->AlphaCutout,
         "cutout leaves batches must preserve their alpha discard flag");
}

void
TestNoSurfaceGeometryProof(cutum::UBlockRegistry &registry,
                           const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  UBlockWorld world;
  world.SetFluidDefinitions(definitions);
  const glm::ivec3 center(0, -3, 0);
  for (int x = -1; x <= CHUNK_SIZE; ++x)
    for (int y = -49; y <= -32; ++y)
      for (int z = -1; z <= CHUNK_SIZE; ++z)
        world.SetBlock({x, y, z}, kStone);
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  const auto classify = [&]()
  { return UGreedyMesher::CaptureNoSurface(world, center, registry, catalog); };
  if (std::getenv("CUBA_TEST_TIME_NO_SURFACE"))
  {
    for (int sample = 0; sample < 5; ++sample)
    {
      const auto start = std::chrono::steady_clock::now();
      for (int i = 0; i < 32; ++i)
        Expect(classify().has_value(), "enclosed section remains occluded");
      const auto elapsed = std::chrono::steady_clock::now() - start;
      std::cout << "no_surface_32_us="
                << std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()
                << std::endl;
    }
  }
  const auto proof = classify();
  Expect(proof.has_value(),
         "enclosed geometry has a NoSurface proof before light calculation");
  Expect(!world.HasCompleteLightSamplingCalculation(center, catalog),
         "NoSurface does not synthesize a physical light calculation");
  Expect(proof->Matches(world.CaptureGeometryRenderInputs(center, catalog)),
         "NoSurface carries current complete geometry inputs");
  world.GetChunkManager().GetChunk(center)->SetLightLocal({8, 8, 8}, 15, 15);
  Expect(proof->Matches(world.CaptureGeometryRenderInputs(center, catalog)),
         "light bytes do not invalidate geometry-only proof");
  const glm::ivec3 opening(16, -40, 8);
  world.SetBlock(opening, BLOCK_AIR);
  Expect(!proof->Matches(world.CaptureGeometryRenderInputs(center, catalog)) &&
             !classify(),
         "neighbor opening invalidates NoSurface and requires surface "
         "publication");
  Expect(!UGreedyMesher::BuildChunkMesh(world, center, registry, catalog.get())
              .empty(),
         "independent actual mesher emits the exposed neighbor wall");
  world.SetBlock(opening, kStone);
  Expect(classify().has_value(), "closing neighbor restores geometry proof");
  for (int axis = 0; axis < 3; ++axis)
    for (int sign : {-1, 1})
    {
      auto edge = center * CHUNK_SIZE + glm::ivec3(CHUNK_SIZE - 1);
      edge[axis] = center[axis] * CHUNK_SIZE + (sign < 0 ? -1 : CHUNK_SIZE);
      for (const auto id : {BLOCK_AIR, kSolidGlass, kWater, kSolidCross, kCubeLiquid})
      {
        world.SetBlock(edge, id);
        Expect(!classify(), "all six faces include their last shell cell");
      }
      world.SetBlock(edge, kStone);
      Expect(classify().has_value(), "closed shell restores proof on every face");
    }
  const glm::ivec3 interior(8, -40, 8);
  for (BlockId id : {kTallGrass, kCutoutLeaves, kSolidGlass, kWater, kCubeLiquid, BlockId(65000)})
  {
    world.SetBlock(interior, id);
    Expect(!classify(),
           "sprites, cutouts and unknown materials cannot certify NoSurface");
  }
  world.SetBlock(interior, BLOCK_AIR);
  Expect(!classify(),
         "interior cavity has visible walls even with closed outer boundary");
  world.SetFluidState(interior,
                      FluidCellState::Source().WithKind(FluidKind::Water));
  Expect(!classify(), "active fluid in AIR cannot certify NoSurface");
  world.SetFluidState(interior, FluidCellState{});
  world.SetBlock(interior, kStone);
  const auto origin = center * CHUNK_SIZE;
  world.SetBlock(origin, BLOCK_AIR);
  Expect(!classify(), "a cavity at the first voxel still exposes interior faces");
  world.SetBlock(origin, kStone);
  const auto current = classify();
  Expect(current.has_value(), "restored solid section is certified");
  NoSurfaceCacheEntry resident{world.CaptureGeometryRenderInputs(center, catalog), current};
  resident.RememberResidentInputs(world, 17);
  Expect(resident.CanReuseInputs(world, catalog, 17) &&
             !resident.CanReuseInputs(world, catalog, 18),
         "resident geometry validation is limited to the sampled frame");
  if (std::getenv("CUBA_TEST_TIME_NO_SURFACE"))
  {
    for (int pass = 0; pass < 6; ++pass)
    {
      const auto begin = std::chrono::steady_clock::now();
      const bool reuse = pass == 1 || pass == 2 || pass == 5;
      for (int i = 0; i < 2048; ++i)
      {
        if (reuse && resident.CanReuseInputs(world, catalog, 17))
          Expect(current->Matches(resident.inputs), "cached resident geometry");
        else
        {
          const auto fresh = world.CaptureGeometryRenderInputs(center, catalog);
          Expect(resident.inputs.Matches(fresh) && current->Matches(fresh), "full geometry");
        }
      }
      const auto elapsed = std::chrono::steady_clock::now() - begin;
      std::cout << "resident_geometry_2048_us="
                << std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count()
                << " reuse=" << reuse << std::endl;
    }
  }
  auto other_catalog = std::make_shared<BlockDefinitionCatalog>(*catalog);
  Expect(!resident.CanReuseInputs(world, other_catalog, 17),
         "a catalog change rechecks resident geometry");
  Expect(!current->Matches(
             world.CaptureGeometryRenderInputs(center, other_catalog)),
         "catalog identity invalidates retained NoSurface evidence");
  UBlockWorld other;
  Expect(!resident.CanReuseInputs(other, catalog, 17),
         "a different manager cannot inherit a same-frame geometry validation");
  Expect(!current->Matches(other.CaptureGeometryRenderInputs(center, catalog)),
         "another world cannot reuse the proof");
  const auto profile = world.GetVerticalProfile();
  for (int component = 0; component < 5; ++component)
  {
    auto changed = profile;
    switch (component)
    {
    case 0:
      --changed.MinY;
      break;
    case 1:
      ++changed.MaxY;
      break;
    case 2:
      ++changed.SeaLevelY;
      break;
    case 3:
      ++changed.BedrockTopY;
      break;
    case 4:
      ++changed.DatumY;
      break;
    }
    world.SetVerticalProfile(changed);
    Expect(!resident.CanReuseInputs(world, catalog, 17),
           "profile changes recheck resident geometry");
    Expect(
        !current->Matches(world.CaptureGeometryRenderInputs(center, catalog)),
        "each vertical profile component invalidates retained evidence");
  }
  world.SetVerticalProfile(profile);
  Expect(resident.CanReuseInputs(world, catalog, 17),
         "the original profile still matches the resident inputs");
  world.GetChunkManager().RemoveChunk({1, -3, 0});
  Expect(!resident.CanReuseInputs(world, catalog, 17),
         "same-frame neighbor removal invalidates the resident check");
  world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
  NoSurfaceCacheEntry absent{world.CaptureGeometryRenderInputs(center, catalog), std::nullopt};
  absent.RememberResidentInputs(world, 17);
  Expect(absent.inputs.valid && !absent.CanReuseInputs(world, catalog, 17),
         "AIR evidence from callbacks must always be revalidated");
  world.SetKnownOpenSkyAbsentQuery({});
  Expect(!classify(),
         "unknown face neighbor cannot masquerade as occluded geometry");
  Expect(!current->Matches(world.CaptureGeometryRenderInputs(center, catalog)),
         "neighbor unload invalidates retained geometry evidence");
  for (int y = -48; y <= -33; ++y)
    for (int z = 0; z < CHUNK_SIZE; ++z)
      world.SetBlock({16, y, z}, kStone);
  Expect(
      classify().has_value() &&
          !current->Matches(world.CaptureGeometryRenderInputs(center, catalog)),
      "same-coordinate neighbor reload produces fresh evidence");
  for (int y = -48; y <= -33; ++y)
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int x = 0; x < CHUNK_SIZE; ++x)
        world.SetBlock({x, y, z}, BLOCK_AIR);
  Expect(classify().has_value(),
         "resident AIR proves no draw before calculating light");
  NoSurfaceCacheEntry air{world.CaptureGeometryRenderInputs(center, catalog), classify()};
  air.RememberResidentInputs(world, 17);
  Expect(air.CanReuseInputs(world, catalog, 17), "resident AIR inputs can be reused");
  world.SetFluidState(interior,
                      FluidCellState::Source().WithKind(FluidKind::Water));
  Expect(!air.CanReuseInputs(world, catalog, 17),
         "same-frame fluid edits invalidate geometry even with unchanged block IDs");
  Expect(!classify(), "fluid rejects a previously certified AIR-only section");
}

void
TestSecondPlaneGeometryParity(cutum::UBlockRegistry &registry,
                              const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  int mismatches = 0;
  for (int axis = 0; axis < 3; ++axis)
    for (int sign : {-1, 1})
    {
      UBlockWorld world;
      world.SetFluidDefinitions(definitions);
      world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      const glm::ivec3 coord(0, -3, 0);
      const auto origin = coord * CHUNK_SIZE;
      glm::ivec3 local(8), direction(0);
      local[axis] = sign < 0 ? 0 : CHUNK_SIZE - 1;
      direction[axis] = sign;
      const auto pos = origin + local;
      const auto beyond = pos + 2 * direction;
      world.SetBlock(pos, kStone);
      world.SetBlock(pos + direction, kSolidGlass);
      world.SetBlock(beyond, kStone);
      const auto catalog = registry.GetDefinitionsCatalogSnapshot();
      const auto face_count = [&](const std::vector<GreedyQuad> &quads)
      {
        return std::count_if(quads.begin(), quads.end(),
                             [&](const GreedyQuad &q)
                             {
                               return q.Id == kStone && q.axis == axis &&
                                      q.faceSign == sign &&
                                      q.slice == local[axis];
                             });
      };
      const auto live =
          UGreedyMesher::BuildChunkMesh(world, coord, registry, catalog.get());
      Expect(face_count(live) == 1,
             "live mesher emits thin-wall face against backed solid glass");
      const auto snapshot = ChunkMeshSnapshot::Capture(world, coord, 0);
      const auto captured =
          UGreedyMesher::BuildChunkMesh(snapshot, registry, catalog.get());
      if (face_count(captured) != face_count(live))
      {
        ++mismatches;
        std::cerr << "second-plane face mismatch axis=" << axis
                  << " sign=" << sign << " live=" << face_count(live)
                  << " snapshot=" << face_count(captured) << '\n';
        continue;
      }
      Expect(snapshot.GetBlock(beyond) == kStone &&
                 snapshot.GetBlockIgnoringOverlay(beyond) == kStone,
             "both snapshot geometry readers expose the captured second plane");
      Expect(snapshot.InputsStillValid(world),
             "unmodified second-plane snapshot is current");
      auto overlay = snapshot;
      BoundaryOverlaySetMissingFaces(
          overlay.boundaryOverlay,
          static_cast<uint8_t>(1u << (axis * 2 + (sign > 0 ? 1 : 0))));
      Expect(overlay.GetBlock(beyond) == BLOCK_AIR &&
                 overlay.GetBlockIgnoringOverlay(beyond) == kStone,
             "second-plane geometry respects the same face overlay as its "
             "adjacent plane");
      auto edge = beyond;
      edge[(axis + 1) % 3] = origin[(axis + 1) % 3] - 1;
      Expect(
          snapshot.GetBlockIgnoringOverlay(edge) == BLOCK_AIR &&
              snapshot.GetBlockIgnoringOverlay(pos + 3 * direction) ==
                  BLOCK_AIR,
          "axial second-plane access never wraps edges or farther coordinates");
      world.SetBlock(beyond, BLOCK_AIR);
      Expect(snapshot.GetBlock(beyond) == kStone &&
                 !snapshot.InputsStillValid(world),
             "second-plane edit invalidates provenance without changing "
             "retained bytes");
      const auto opened = ChunkMeshSnapshot::Capture(world, coord, 1);
      Expect(
          face_count(UGreedyMesher::BuildChunkMesh(world, coord, registry,
                                                   catalog.get())) == 1 &&
              face_count(UGreedyMesher::BuildChunkMesh(opened, registry,
                                                       catalog.get())) == 1,
          "opening behind glass preserves the opaque surface in both readers");
    }
  Expect(mismatches == 0, "all six section seams preserve the live mesher "
                          "second-plane face decision");
}

using FaceCells = std::set<std::tuple<int, int, int, int, int>>;
FaceCells ExpandFaceCells(const std::vector<cutum::GreedyQuad> &quads)
{
  FaceCells cells;
  for (const auto &q : quads)
    for (int u = q.u; u < q.u + q.width; ++u)
      for (int v = q.v; v < q.v + q.height; ++v)
      {
        glm::ivec3 p;
        p[q.axis] = q.slice;
        p[(q.axis + 1) % 3] = u;
        p[(q.axis + 2) % 3] = v;
        cells.emplace(q.axis, q.faceSign, p.x, p.y, p.z);
      }
  return cells;
}

void
TestMaterialVisibilityParity(cutum::UBlockRegistry &registry,
                             const cutum::UBlockDefinitionStorage *definitions,
                             bool gpu, bool gles)
{
  using namespace cutum;
  ChunkMeshSnapshot unsupported;
  unsupported.blocks[0] = kCubeLiquid;
  const auto pinned = registry.GetDefinitionsCatalogSnapshot();
  Expect(
      !SnapshotIsGpuExtractEligible(unsupported, registry) &&
          !SnapshotIsGpuExtractEligible(unsupported, pinned.get()),
      "physical liquid remains on the fluid path even with cube render style");
  unsupported.blocks[0] = kStone;
  unsupported.fluid_packed[0] =
      PackFluidCellState(FluidCellState::Source().WithKind(FluidKind::Water));
  Expect(!SnapshotIsGpuExtractEligible(unsupported, registry) &&
             !SnapshotIsGpuExtractEligible(unsupported, pinned.get()),
         "supplementary fluid geometry must not be lost through opaque GPU "
         "eligibility");
  int cases = 0, mismatches = 0;
  uint64_t physical_hash = 1469598103934665603ull;
  int physical_mismatches = 0;
  uint64_t canonical_hash = 1469598103934665603ull;
  const auto hash_value = [&](int value)
  {
    const auto bits = static_cast<uint32_t>(value);
    for (int shift = 0; shift < 32; shift += 8)
    {
      canonical_hash ^= (bits >> shift) & 255u;
      canonical_hash *= 1099511628211ull;
    }
  };
#if defined(SECTION_LIGHT_BINDING_DRIVER)
  GpuGreedyEmitState state;
  if (gpu && !gles)
    Expect(EnsureGpuOpaqueEmit(state),
           "actual production compute programs compile");
  if (gpu && gles)
  {
    const auto source = FaceMaskComputeSource(true);
    const auto *bytes = source.c_str();
    const auto shader = glCreateShader(GL_COMPUTE_SHADER);
    glShaderSource(shader, 1, &bytes, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok)
    {
      char message[4096];
      glGetShaderInfoLog(shader, sizeof(message), nullptr, message);
      std::cerr << message << '\n';
    }
    Expect(ok == GL_TRUE,
           "production GLES mask source compiles on actual ES context");
    state.MaskProgram = glCreateProgram();
    glAttachShader(state.MaskProgram, shader);
    glLinkProgram(state.MaskProgram);
    glDeleteShader(shader);
    glGetProgramiv(state.MaskProgram, GL_LINK_STATUS, &ok);
    Expect(ok == GL_TRUE, "production GLES mask source links");
    glGenBuffers(1, &state.OccSsbo);
    glGenBuffers(1, &state.MaskSsbo);
  }
#endif
  for (auto source : {kStone, kSolidGlass, kSolidCutout, kTransparentCutout})
    for (auto neighbor :
         {BlockId(BLOCK_AIR), kStone, kSolidGlass, kSolidCutout,
          kTransparentCutout, kSolidCross, kWater, kCutoutLeaves})
      for (int backing = 0; backing < 4; ++backing)
        for (int axis = 0; axis < 3; ++axis)
          for (int sign : {-1, 1})
          {
            UBlockWorld world;
            world.SetFluidDefinitions(definitions);
            world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
            const glm::ivec3 coord(0, -3, 0);
            glm::ivec3 local(8), direction(0);
            local[axis] = sign < 0 ? 0 : CHUNK_SIZE - 1;
            direction[axis] = sign;
            const auto position = coord * CHUNK_SIZE + local;
            world.SetBlock(position, source);
            world.SetBlock(position + direction, neighbor);
            if (backing & 1)
              world.SetBlock(position - direction, kStone);
            if (backing & 2)
              world.SetBlock(position + 2 * direction, kStone);
            const auto snap = ChunkMeshSnapshot::Capture(world, coord, 1);
            const auto catalog = registry.GetDefinitionsCatalogSnapshot();
            const auto expected = ExpandFaceCells(UGreedyMesher::BuildChunkMesh(
                world, coord, registry, catalog.get()));
            Expect(expected == ExpandFaceCells(UGreedyMesher::BuildChunkMesh(
                                   snap, registry, catalog.get())),
                   "live/snapshot reference parity in material matrix");
            hash_value(cases);
            hash_value(static_cast<int>(expected.size()));
            for (const auto &cell : expected)
            {
              const auto [a, face_sign, x, y, z] = cell;
              for (int value : {a, face_sign, x, y, z})
                hash_value(value);
            }
            // Independent correction to the captured legacy oracle: every
            // opaque cube/cutout face behind a transparent solid must exist.
            // Collision occupancy and cells beyond that neighbor cannot make
            // the transparent material an opaque occluder.
            auto physical = expected;
            for (int z = 0; z < CHUNK_SIZE; ++z)
              for (int y = 0; y < CHUNK_SIZE; ++y)
                for (int x = 0; x < CHUNK_SIZE; ++x)
                {
                  const glm::ivec3 cell(x, y, z);
                  const auto id = snap.GetBlockLocal(cell);
                  if (id == BLOCK_AIR ||
                      CatalogIsTransparent(catalog.get(), id) ||
                      CatalogIsLiquid(catalog.get(), id))
                    continue;
                  for (int a = 0; a < 3; ++a)
                    for (int face_sign : {-1, 1})
                    {
                      glm::ivec3 offset(0);
                      offset[a] = face_sign;
                      const auto other =
                          snap.GetBlock(snap.ChunkOrigin() + cell + offset);
                      const auto style =
                          CatalogGetRenderStyle(catalog.get(), other);
                      if (CatalogIsTransparent(catalog.get(), other) &&
                          CatalogBlocksMovement(catalog.get(), other) &&
                          style != BlockRenderStyle::Cross &&
                          style != BlockRenderStyle::Fluid)
                        physical.emplace(a, face_sign, x, y, z);
                    }
                }
            const auto physical_value = [&](int value)
            {
              const auto bits = static_cast<uint32_t>(value);
              for (int shift = 0; shift < 32; shift += 8)
              {
                physical_hash ^= (bits >> shift) & 255u;
                physical_hash *= 1099511628211ull;
              }
            };
            physical_value(cases);
            physical_value(static_cast<int>(physical.size()));
            for (const auto &cell : physical)
            {
              const auto [a, fs, x, y, z] = cell;
              for (int value : {a, fs, x, y, z})
                physical_value(value);
            }
            FaceCells actual;
            if (!gpu)
              actual = ExpandFaceCells(ExtractOpaqueFacesCpu(snap, registry));
#if defined(SECTION_LIGHT_BINDING_DRIVER)
            else
            {
              std::vector<uint32_t> words, mask(CHUNK_VOLUME);
              BuildPaddedFaceVisibility(snap, registry, catalog.get(), words);
              glBindBuffer(GL_SHADER_STORAGE_BUFFER, state.OccSsbo);
              glBufferData(GL_SHADER_STORAGE_BUFFER,
                           words.size() * sizeof(uint32_t), words.data(),
                           GL_DYNAMIC_DRAW);
              glBindBuffer(GL_SHADER_STORAGE_BUFFER, state.MaskSsbo);
              glBufferData(GL_SHADER_STORAGE_BUFFER,
                           mask.size() * sizeof(uint32_t), nullptr,
                           GL_DYNAMIC_DRAW);
              glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, state.OccSsbo);
              glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, state.MaskSsbo);
              glUseProgram(state.MaskProgram);
              glUniform1ui(glGetUniformLocation(state.MaskProgram, "volume"),
                           CHUNK_VOLUME);
              glUniform1ui(glGetUniformLocation(state.MaskProgram, "side"),
                           CHUNK_SIZE);
              glUniform1ui(glGetUniformLocation(state.MaskProgram, "pad"),
                           kGpuFaceVisibilityPad);
              glDispatchCompute((CHUNK_VOLUME + 63) / 64, 1, 1);
              glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT |
                              GL_BUFFER_UPDATE_BARRIER_BIT);
              const auto *mapped =
                  static_cast<const uint32_t *>(glMapBufferRange(
                      GL_SHADER_STORAGE_BUFFER, 0,
                      mask.size() * sizeof(uint32_t), GL_MAP_READ_BIT));
              Expect(mapped != nullptr,
                     "actual compute result maps for driver reference");
              std::copy_n(mapped, mask.size(), mask.begin());
              Expect(glUnmapBuffer(GL_SHADER_STORAGE_BUFFER) == GL_TRUE,
                     "visibility readback remains valid");
              Expect(glGetError() == GL_NO_ERROR,
                     "actual compute visibility readback succeeds");
              for (int n = 0; n < CHUNK_VOLUME; ++n)
                for (int face = 0; face < 6; ++face)
                  if (mask[n] & (1u << face))
                    actual.emplace(face / 2, face % 2 ? 1 : -1, n % CHUNK_SIZE,
                                   n / (CHUNK_SIZE * CHUNK_SIZE),
                                   (n / CHUNK_SIZE) % CHUNK_SIZE);
            }
#endif
            if (actual != physical)
              ++physical_mismatches;
            ++cases;
            if (actual != expected)
            {
              if (++mismatches <= 4)
                std::cerr << "visibility mismatch gpu=" << gpu
                          << " source=" << source << " neighbor=" << neighbor
                          << " backing=" << backing << " axis=" << axis
                          << " sign=" << sign << '\n';
            }
          }
  std::cout << "material visibility cases=" << cases
            << " mismatches=" << mismatches << " gpu=" << gpu << '\n';
  // Frozen independently from the original live oracle plus the explicit
  // opaque-behind-transparent correction, before changing the shared rules.
  Expect(canonical_hash == 6223292245338193327ull,
         "material rules match the independent corrected visibility oracle");
  std::cout << "canonical_material_visibility_hash=" << canonical_hash << '\n';
  std::cout << "physical_visibility_hash=" << physical_hash
            << " physical_mismatches=" << physical_mismatches << '\n';
  Expect(physical_mismatches == 0,
         "transparent solid must not erase opaque surfaces");
  Expect(mismatches == 0,
         "GPU eligible material faces match canonical live mesher");
#if defined(SECTION_LIGHT_BINDING_DRIVER)
  if (gpu && !gles)
  {
    TestDenseCutoutFallback(state, registry, definitions);
    TestGpuPendingByteAdmission(registry, definitions);
    TestGpuPendingByteAdmission(registry, definitions, true);
    TestGpuEnqueueQuotaLifetime(registry, definitions);
    TestGpuPendingCancellationLifetime(registry, definitions);
    TestOldGpuNewCpuOwner(registry, definitions);
    TestOldGpuNewGpuOwner(registry, definitions);
    TestPackedLightArtifactOwnership(registry, definitions);
  }
#endif
}

void TestCooperativeFluidCache(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage &definitions)
{
  using namespace cutum;
  struct FrameRestore
  {
    UFrameDeadline Saved = UFrameDeadline::Get();
    ~FrameRestore() { UFrameDeadline::Get() = Saved; }
  } restore;
  UFrameDeadline::Get().BeginFrame(0.0);
  UBlockWorld world;
  world.SetFluidDefinitions(&definitions);
  UWorldMeshService service;
  auto &cache = service.GetCache();
  const glm::ivec3 cell(18, -43, 52);
  const glm::ivec3 ground(1, 0, 3);
  const glm::ivec3 neighbor(2, 0, 3);
  world.SetBlock(cell, kWater);
  service.NotifyFluidSurfaceDirtyAtBlock(world, &registry, cell);
  FluidSurfaceCpuBudget refused(0.0);
  auto advance = [&](glm::ivec3 key, FluidSurfaceCpuBudget &budget)
  {
    return cache.AdvanceFluidSurfaceSlice(world, registry, key, cell.y, budget);
  };
  const auto pending = advance(ground, refused);
  Expect(pending.State == FluidSurfaceSliceState::Pending && !pending.Slice &&
             cache.PendingCpuFluidSurfaceGround() == ground &&
             cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
         "CPU scan refusal retains the actual dirty owner without a slice");
  Expect(advance(neighbor, refused).State == FluidSurfaceSliceState::Pending &&
             cache.PendingCpuFluidSurfaceGround() == ground,
         "another tile cannot replace the in-progress owner");
  const auto finish = [&]()
  {
    for (int frame = 0; frame < CHUNK_SIZE * CHUNK_SIZE; ++frame)
    {
      FluidSurfaceCpuBudget budget;
      const auto step = advance(ground, budget);
      if (step.State == FluidSurfaceSliceState::Completed)
      {
        return step.Slice;
      }
      Expect(!step.Slice && cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
             "inclusive dirty debt survives each unfinished CPU step");
    }
    return static_cast<const FluidSurfaceColumnSlice *>(nullptr);
  };
  const auto *wet = finish();
  Expect(wet && wet->HasSurface(2, 4) &&
             cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
         "completion has exact fluid and keeps debt until map adoption");
  const auto retry = advance(ground, refused);
  Expect(retry.State == FluidSurfaceSliceState::Completed &&
             retry.Slice == wet && refused.ColumnsStarted() == 0,
         "a refused staging owner can retry completion without rescanning");
  cache.AcknowledgeFluidSurfaceStaging(ground);
  Expect(!cache.PendingCpuFluidSurfaceGround() &&
             !cache.GetFluidSurfaceDirtyGroundChunks().count(ground) &&
             advance(ground, refused).State == FluidSurfaceSliceState::Cached,
         "staging adoption retires the candidate and exposes the warm cache");

  world.SetBlock(cell, BLOCK_AIR);
  service.NotifyFluidSurfaceDirtyAtBlock(world, &registry, cell);
  FluidSurfaceCpuBudget one(0.1);
  Expect(advance(ground, one).State == FluidSurfaceSliceState::Pending &&
             one.ColumnsStarted() == 1,
         "last-fluid mutation invalidates the warm wet tile");
  cache.RemoveColumn(ground, -3, -3);
  Expect(!cache.PendingCpuFluidSurfaceGround(),
         "column retirement releases partial scan ownership");

  service.NotifyFluidSurfaceDirtyAtBlock(world, &registry, cell);
  const auto *dry = finish();
  Expect(dry && !dry->HasSurface(2, 4) &&
             cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
         "real removal settles dry through a new complete source read");
  const auto epoch = cache.GetCaptureStore().WorldEpoch();
  cache.MarkAllDirty();
  Expect(!cache.PendingCpuFluidSurfaceGround() &&
             cache.GetCaptureStore().WorldEpoch() != epoch &&
             advance(ground, refused).State == FluidSurfaceSliceState::Pending,
         "world cache epoch retirement rejects the prior complete candidate");
  cache.CancelCpuFluidSurfaceBuild();
  std::cout << "cpu_fluid_surface_progress: PASS slice_bytes="
            << sizeof(FluidSurfaceColumnSlice) << " candidate_inline_bytes="
            << sizeof(FluidSurfaceCpuBuild) << " cache_inline_bytes="
            << sizeof(UChunkMeshCache) << '\n';
}

void TestEarlyCpuFluidSurfaceBudget(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage &definitions)
{
  using namespace cutum;
  struct DeadlineRestore
  {
    UFrameDeadline Saved = UFrameDeadline::Get();
    ~DeadlineRestore() { UFrameDeadline::Get() = Saved; }
  } restore;
  auto &deadline = UFrameDeadline::Get();
  constexpr double sharedMs = 5.0;
  const auto exhaust = [&]
  {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    Expect(deadline.Exhausted(), "ordinary late admission reaches the existing deadline");
  };

  UBlockWorld world;
  world.SetFluidDefinitions(&definitions);
  UWorldMeshService service;
  auto &cache = service.GetCache();
  const glm::ivec3 ground(1, 0, 3);
  const glm::ivec3 cell(16, -43, 48);
  const glm::vec3 eye(cell);
  world.SetBlock(cell, kWater);
  service.NotifyFluidSurfaceDirtyAtBlock(world, &registry, cell);
  const auto advance = [&](FluidSurfaceCpuBudget &budget)
  {
    return cache.AdvanceFluidSurfaceSlice(world, registry, ground, cell.y, budget);
  };
  const auto expect_pending = [&](const FluidSurfaceSliceStep &step)
  {
    Expect(step.State == FluidSurfaceSliceState::Pending && !step.Slice &&
               cache.PendingCpuFluidSurfaceGround() == ground &&
               cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
           "fluid scan retains its actual dirty owner without publication");
  };

  deadline.BeginFrame(sharedMs);
  Expect(cache.ResumePendingCpuFluidSurfaceScan(world, registry, eye, 1) == 0 &&
             !cache.GetEarlyFluidSurfaceBudget(1),
         "early handoff cannot choose a tile before the ordinary owner");
  exhaust();
  FluidSurfaceCpuBudget late;
  expect_pending(advance(late));
  Expect(late.ColumnsStarted() == 0 && deadline.CriticalUnitsUsed() == 0,
         "the late-only schedule scans no column after the shared deadline");

  cache.ResetEarlyFluidSurfaceBudget();
  deadline.BeginFrame(sharedMs);
  const int early = cache.ResumePendingCpuFluidSurfaceScan(world, registry, eye, 2);
  Expect(early > 0 && early <= CHUNK_SIZE,
         "early resume scans an actual bounded row before the shared deadline");
  auto *shared = cache.GetEarlyFluidSurfaceBudget(2);
  Expect(shared && shared->ColumnsStarted() == early &&
             !cache.GetEarlyFluidSurfaceBudget(1) &&
             cache.ResumePendingCpuFluidSurfaceScan(world, registry, eye, 2) == 0,
         "the exact epoch has one shared allowance and no duplicate producer");
  Expect(cache.PendingCpuFluidSurfaceGround() == ground &&
             cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
         "early column progress leaves the ordinary publication owner pending");

  // Mutate a column actually visited early. Leave the old candidate present to
  // exercise Step's source-stamp revalidation independently of the notification.
  world.SetBlock(cell, BLOCK_AIR);
  exhaust();
  expect_pending(advance(*shared));
  auto *same = cache.GetEarlyFluidSurfaceBudget(2);
  Expect(same == shared, "source change must not replace the same-frame allowance");
  expect_pending(advance(*same));
  Expect(same->ColumnsStarted() == early && deadline.CriticalUnitsUsed() == 0,
         "two late calls and a source restart cannot refund the early allowance");

  // Finish the dry source entirely in the early candidate without a late
  // publication, then invalidate one of its scanned columns before adoption.
  constexpr int tileColumns = CHUNK_SIZE * CHUNK_SIZE;
  uint64_t frame = 3;
  int earlyOnlyColumns = 0;
  for (; frame < 3 + tileColumns; ++frame)
  {
    cache.ResetEarlyFluidSurfaceBudget();
    deadline.BeginFrame(sharedMs);
    earlyOnlyColumns += cache.ResumePendingCpuFluidSurfaceScan(world, registry, eye, frame);
    if (earlyOnlyColumns == tileColumns)
      break;
  }
  auto *completeBudget = cache.GetEarlyFluidSurfaceBudget(frame);
  Expect(earlyOnlyColumns == tileColumns && completeBudget &&
             cache.PendingCpuFluidSurfaceGround() == ground &&
             cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
         "full early scan still leaves the actual publication owner pending");
  const int completeCharge = completeBudget->ColumnsStarted();
  world.SetBlock(cell, kWater);
  exhaust();
  expect_pending(advance(*completeBudget));
  Expect(completeBudget->ColumnsStarted() == completeCharge,
         "full early candidate is restamped and rejected without new reads after mutation");

  const FluidSurfaceColumnSlice *wet = nullptr;
  const uint64_t endFrame = ++frame + tileColumns;
  for (; frame < endFrame; ++frame)
  {
    cache.ResetEarlyFluidSurfaceBudget();
    deadline.BeginFrame(sharedMs);
    cache.ResumePendingCpuFluidSurfaceScan(world, registry, eye, frame);
    FluidSurfaceCpuBudget fallback;
    auto *frameBudget = cache.GetEarlyFluidSurfaceBudget(frame);
    const auto step = advance(frameBudget ? *frameBudget : fallback);
    if (step.State == FluidSurfaceSliceState::Completed)
    {
      wet = step.Slice;
      break;
    }
    expect_pending(step);
  }
  Expect(wet && wet->HasSurface(0, 0) &&
             cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
         "late adoption publishes the fresh wet source and rejects the old dry candidate");
  cache.AcknowledgeFluidSurfaceStaging(ground);
  Expect(!cache.PendingCpuFluidSurfaceGround() &&
             !cache.GetFluidSurfaceDirtyGroundChunks().count(ground),
         "only ordinary staging acknowledgement retires candidate and dirty debt");

  world.SetBlock(cell, BLOCK_AIR);
  service.NotifyFluidSurfaceDirtyAtBlock(world, &registry, cell);
  FluidSurfaceCpuBudget seed(0.0);
  expect_pending(advance(seed));
  const uint64_t retainedFrame = 1000;
  cache.ResetEarlyFluidSurfaceBudget();
  deadline.BeginFrame(sharedMs);
  cache.ResumePendingCpuFluidSurfaceScan(world, registry, eye, retainedFrame);
  Expect(cache.GetEarlyFluidSurfaceBudget(retainedFrame),
         "the persistent world holds a real previous-frame allowance");
  const auto worldEpoch = cache.GetCaptureStore().WorldEpoch();
  world.Clear();
  cache.MarkAllDirty();
  Expect(cache.GetCaptureStore().WorldEpoch() != worldEpoch &&
             cache.GetEarlyFluidSurfaceBudget(retainedFrame),
         "ordinary data or cache invalidation does not refund a live frame");
  // Same address and nonzero streaming epoch across the real platform boundary.
  cache.ResetEarlyFluidSurfaceBudget();
  Expect(!cache.GetEarlyFluidSurfaceBudget(retainedFrame) &&
             !cache.GetEarlyFluidSurfaceBudget(0),
         "the next loading paint cannot borrow the previous world's allowance");
  std::cout << "early_cpu_fluid_surface_budget: PASS early=" << early
            << " budget_bytes=" << sizeof(FluidSurfaceCpuBudget)
            << " optional_budget_bytes=" << sizeof(std::optional<FluidSurfaceCpuBudget>)
            << " optional_budget_align=" << alignof(std::optional<FluidSurfaceCpuBudget>)
            << " candidate_align=" << alignof(FluidSurfaceCpuBuild)
            << " cache_bytes=" << sizeof(UChunkMeshCache)
            << " cache_align=" << alignof(UChunkMeshCache)
            << " world_mesh_service_bytes=" << sizeof(UWorldMeshService)
            << " world_mesh_service_align=" << alignof(UWorldMeshService) << '\n';
}

void TestFluidMediumVolume(cutum::UBlockRegistry &registry,
                                  const cutum::UBlockDefinitionStorage &definitions)
{
  using namespace cutum;
  struct DeadlineRestore
  {
    UFrameDeadline Saved = UFrameDeadline::Get();
    ~DeadlineRestore() { UFrameDeadline::Get() = Saved; }
  } restore;
  UFrameDeadline::Get().BeginFrame(0);
  {
    for (int side : {1, 3, 5, 7, 9, 17})
      for (int depth : {1, 2, 3, 4, 5, 6, 24})
        for (int anchor = 0; anchor < depth; ++anchor)
        {
          const FluidMediumDomain grid{{0, 0, 0}, {side, depth, side}, side * depth * side};
          std::vector<bool> seen(grid.Count);
          const glm::ivec3 pivot(side / 2, anchor, side / 2);
          const int width = std::min(side, 5);
          const int height = 1 + std::min(anchor, 2) + std::min(depth - 1 - anchor, 2);
          for (int rank = 0; rank < grid.Count; ++rank)
          {
            const int page = grid.SweepIndex(rank, anchor);
            Expect(page >= 0 && page < grid.Count && !seen[page],
                   "full sweep visits each page exactly once");
            Expect(rank != 0 || grid.Page(page) == pivot, "eye page first");
            seen[page] = true;
            const auto delta = glm::abs(grid.Page(page) - pivot);
            Expect((std::max({delta.x, delta.y, delta.z}) <= 2) ==
                       (rank < width * width * height),
                   "clipped nearby box precedes all outer pages");
          }
        }
    UBlockWorld scene;
    scene.SetVerticalProfile(WorldVerticalProfile(-64, 319));
    scene.SetFluidDefinitions(&definitions);
    const glm::ivec3 camera(22, -43, 51);
    const glm::ivec3 center(1, -3, 3);
    const glm::ivec3 distantPage = center + glm::ivec3(-4, 0, -4);
    for (int z = -2; z <= 2; ++z)
      for (int y = -1; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x)
          scene.SetBlock((center + glm::ivec3(x, y, z)) * CHUNK_SIZE, kWater);
    scene.SetBlock(distantPage * CHUNK_SIZE, kWater);
    FluidMediumVolume local;
    Expect(local.RefreshDomain(scene, registry, 1, camera, 4, 1024) &&
               local.GetDomain().Count == 1944, "full-height medium fixture");
    for (int tick = 1; tick <= 2592; ++tick)
    {
      FluidSurfaceCpuBudget budget;
      local.Advance(scene, budget);
      if (local.CanUpload(scene))
        Expect(local.Publish(scene), "admitted medium publication");
      if (tick == 2)
        Expect(local.SourceOf(center) && local.SourceOf(center - glm::ivec3(0,0,1)),
               "the closest section across the cave wall boundary is second");
      if (tick == 27)
        for (int z = -1; z <= 1; ++z)
          for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x)
              Expect(local.SourceOf(center + glm::ivec3(x, y, z)) != nullptr,
                     "all adjacent pages precede distant layers at startup");
      if (tick == 134)
        for (int z = -2; z <= 2; ++z)
          for (int y = -1; y <= 2; ++y)
            for (int x = -2; x <= 2; ++x)
              Expect(local.SourceOf(center + glm::ivec3(x, y, z)) != nullptr,
                     "clipped second ring published within 134 funded ticks");
      if (tick == 108)
        for (int z = -1; z <= 1; ++z)
          for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x)
              Expect(local.SourceOf(center + glm::ivec3(x, y, z)) != nullptr,
                     "near water pages published within 108 funded ticks");
    }
    Expect(local.SourceOf(distantPage) != nullptr, "full domain retains fair service");
    const auto slot = local.PhysicalPage(center - local.GetDomain().Origin);
    const auto firstTag = local.CurrentTag();
    const auto edited = center + glm::ivec3(0, 1, 1);
    scene.SetBlock(edited * CHUNK_SIZE, kStone);
    const auto shifted = camera + glm::ivec3(CHUNK_SIZE, 0, -CHUNK_SIZE);
    Expect(local.RefreshDomain(scene, registry, 1, shifted, 4, 1024) &&
               local.CurrentTag() != firstTag && local.NeedsTagRemap() &&
               local.SourceOf(center) && local.SourceOf(center)->Page == center &&
               local.PhysicalPage(center - local.GetDomain().Origin) == slot,
           "camera crossing retains a ready underwater page in the same physical slot");
    Expect(!local.SourceOf(edited) && !local.SourceOf(edited - glm::ivec3(0,1,0)) &&
               !local.SourceOf(distantPage + glm::ivec3(9,0,0)),
           "neither invalidated halos nor newly exposed slots inherit old tags");
    local.AcceptTagRemap();
    Expect(local.RefreshDomain(scene, registry, 1, camera, 4, 1024) &&
               local.SourceOf(center) && !local.SourceOf(distantPage) &&
               local.PhysicalPage(center - local.GetDomain().Origin) == slot,
           "reverse crossing keeps the overlap and cannot revive an evicted page");
    Expect(local.RefreshDomain(scene, registry, 2, shifted, 4, 1024) &&
               !local.SourceOf(center) && !local.NeedsTagRemap(),
           "a different world epoch never inherits a medium page");
  }
  UBlockWorld world;
  world.SetVerticalProfile(WorldVerticalProfile(-64, -6));
  world.SetFluidDefinitions(&definitions);
  auto &manager = world.GetChunkManager();
  const glm::ivec3 eye(14, -41, 51);
  const glm::ivec3 a(15, -41, 51), b(16, -41, 51), roofFluid(14, -6, 51);
  const glm::ivec3 aKey(0, -3, 3), bKey(1, -3, 3), airKey(-1, -3, 3), roofKey(0,-1,3);
  const glm::ivec3 unknownKey(2, -3, 3);
  const std::array keys{aKey, bKey, airKey, roofKey};
  int floorCalls = 0;
  world.SetKnownAirColumnFloorQuery([&](glm::ivec3) -> std::optional<int>
  {
    ++floorCalls;
    return -100; // the renderer must not call or assume this expensive upstream proof
  });
  const auto air = [&]
  {
    UChunk detached(airKey);
    UBinaryChunkSerializer serializer;
    const auto blob = serializer.Serialize(airKey, detached, registry);
    return serializer.Deserialize(blob.bytes, airKey, registry).GetDecodedAirSlice(airKey);
  }();
  Expect(air && manager.InstallLoadedAirSlice(*air, {{airKey.x,0,airKey.z},1},1,false),
         "fixture loads real committed decoded AIR with the normal token");
  world.SetBlock(a, kWater);
  world.SetBlock(b, kWater);
  world.SetBlock(roofFluid, kWater);
  auto *roofChunk = manager.GetChunk(roofKey);
  Expect(roofChunk != nullptr, "legal top source is resident");
  roofChunk->SetBlockLocal({14,11,3}, kWater); // stored outside the legal MaxY
  world.SetBlock({15,-33,51}, kWater);
  world.SetBlock({15,-32,51}, kWater);
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  Expect(catalog && MediumCell(*catalog,kWater,0x10,kTallGrass,0x01,true)==kMediumUnknown,
         "malformed upper waterlogged source cannot establish covered or exposed water");

  FluidMediumVolume volume;
  const auto refresh = [&](uint64_t epoch)
  {
    Expect(volume.RefreshDomain(world, registry, epoch, eye, 2, 1024),
           "ordinary medium domain uses entire configured world profile");
  };
  refresh(1);
  const auto domain = volume.GetDomain();
  Expect(domain.Extent == glm::ivec3(5,4,5), "ordinary full render reach");
  using Cells = FluidMediumVolume::CellArray;
  std::array<std::optional<Cells>,4> saved;
  const auto index = [&](glm::ivec3 page) { return domain.Index(page - domain.Origin); };
  const auto clear = [&]
  {
    while (volume.HasPendingClears())
      volume.AcceptClear(); // models only the acknowledged GPU-zero leg
  };
  const auto publish = [&]
  {
    if (!volume.CanUpload(world))
      return false;
    const auto page = volume.UploadPage() + domain.Origin;
    for (size_t n = 0; n < keys.size(); ++n)
      if (page == keys[n])
        saved[n] = volume.GetCells();
    Expect(volume.Publish(world), "accepted page keeps exact current source");
    return true;
  };
  const auto fill = [&]
  {
    for (int tick = 0; tick < domain.Count * 2; ++tick)
    {
      if (std::all_of(keys.begin(),keys.end(),
                      [&](glm::ivec3 page){return volume.Ready(index(page));}))
        return;
      FluidSurfaceCpuBudget budget;
      volume.Advance(world, budget);
      publish();
    }
  };
  FluidSurfaceCpuBudget tooLittle(3);
  volume.Advance(world, tooLittle);
  Expect(!volume.CanUpload(world), "the atomic actual source unit refuses inadequate allowance");
  UFrameDeadline::Get().BeginFrame(3);
  FluidSurfaceCpuBudget fullLocalShortShared;
  volume.Advance(world, fullLocalShortShared);
  Expect(!volume.CanUpload(world), "short live shared deadline refuses the entire source unit");
  UFrameDeadline::Get().BeginFrame(0);
  const auto initialTag = volume.CurrentTag();
  fill();
  Expect(volume.Ready(index(aKey)) && volume.Ready(index(bKey)) &&
             volume.Ready(index(airKey)) && volume.Ready(index(roofKey)) &&
             !volume.Ready(index(unknownKey)) && floorCalls == 0,
         "explicit decoded AIR and resident pages publish while unknown and expensive inference do not");
  const auto ray = [&](const glm::dvec3 &end)
  {
    const glm::dvec3 origin = glm::dvec3(domain.Origin * CHUNK_SIZE);
    return TraceFluidMediumSegment(glm::dvec3(eye) - origin, end - origin,
        domain.Extent * CHUNK_SIZE, [&](glm::ivec3 cell)
        {
          const glm::ivec3 page = cell / CHUNK_SIZE + domain.Origin;
          if (!volume.Ready(index(page)))
            return kMediumUnknown;
          for (size_t n = 0; n < keys.size(); ++n)
            if (page == keys[n] && saved[n])
              return (*saved[n])[FluidMediumCellIndex(cell % CHUNK_SIZE)];
          return kMediumUnknown;
        });
  };
  // The endpoint belongs to the visible surface. Only a positive
  // interval in the solid voxel rejects the optical path.
  for (int axis = 0; axis < 3; ++axis)
    for (int direction : {-1, 1})
    {
      glm::dvec3 start(4.0), end(4.0);
      start[axis] += direction * 0.173;
      end[axis] += direction * 2.5;
      const auto sample = [&](glm::ivec3 cell) -> uint16_t {
        return (cell[axis] - 4) * direction > 2 ? kMediumBlocked : 0x0180u;
      };
      const auto surface = TraceFluidMediumSegment(start, end, {9, 9, 9}, sample);
      Expect(surface.Complete && std::abs(surface.Wet - 2.327) < 1e-12,
             "wet segment may end on an opaque face from either direction");
      end[axis] += direction * 0.0001;
      Expect(!TraceFluidMediumSegment(start, end, {9, 9, 9}, sample).Complete,
             "the first real interval behind a solid face blocks the ray");
    }
  const auto original = ray({17.,-41.,51.});
  Expect(original.Complete && std::abs(original.Wet-2.) < 1e-12 &&
             std::abs(original.Dry-1.) < 1e-12 && std::abs(original.Full-3.) < 1e-12,
         "two real sections contribute wet dry full");
  Expect(!ray({34.,-41.,51.}).Complete && !ray({80.,-41.,51.}).Complete,
         "extended rays refuse unresolved sections and rays outside render reach");
  const auto topCell = FluidMediumCellIndex({15,15,3});
  const auto roof = FluidMediumCellIndex({14,10,3});
  Expect(saved[0] && saved[3] && ((*saved[0])[topCell]&255u)==128u &&
             ((*saved[3])[roof]&255u)==112u,
         "actual upper page covers interior top but legal MaxY sees exterior AIR");

  auto *lower = manager.GetChunk(aKey);
  const auto oldBlockRevision = lower->GetBlockIdRevision();
  world.SetFluidState(a,FluidCellState::Flowing(7).WithKind(FluidKind::Water));
  Expect(lower->GetBlockIdRevision()==oldBlockRevision && !volume.Ready(index(aKey)) &&
             volume.Ready(index(bKey)) && volume.CurrentTag()==initialTag && volume.HasPendingClears(),
         "exact packed-fluid mutation demotes only its affected pages");
  clear();
  fill();
  const auto edited = ray({17.,-41.,51.});
  Expect(edited.Complete && std::abs(edited.Wet-1.) < 1e-12 &&
             std::abs(edited.Dry-2.) < 1e-12,
         "unchanged block ID can change true optical fill");
  const auto lowerRevision = lower->GetContentRevision();
  world.SetBlock({15,-32,51},BLOCK_AIR);
  Expect(lower->GetContentRevision()==lowerRevision && !volume.Ready(index(aKey)) &&
             volume.Ready(index(bKey)), "actual +Y edit demotes its dependent lower page only");
  clear();
  fill();
  Expect(((*saved[0])[topCell]&255u)==112u, "actual removed top exposes source fluid fill");

  world.GetChunkManager().RemoveChunk(airKey);
  Expect(!volume.Ready(index(airKey)) && volume.Ready(index(bKey)),
         "committed AIR retirement does not retain a stale dry tag");
  clear();
  Expect(!volume.Ready(index(airKey)), "physical zero acknowledgement does not mint AIR");

  // Give the ordinary source cursor an active changing page on every phase.
  // The actual fluid simulation runs before this admission in DoMovement.
  int hotPublications=0;
  for (int tick=0; tick<domain.Count*3; ++tick)
  {
    world.SetFluidState(a,FluidCellState::Flowing(static_cast<uint8_t>(tick%7+1)).WithKind(FluidKind::Water));
    manager.GetChunk(bKey)->SetLightLocal({0,0,0},tick%16,0);
    world.SetBlock({160,-41,51}, tick%2 ? kStone : BLOCK_AIR);
    clear();
    FluidSurfaceCpuBudget budget;
    volume.Advance(world,budget);
    if (volume.CanUpload(world) && volume.UploadPage()+domain.Origin==aKey)
      ++hotPublications;
    publish();
    Expect(volume.Ready(index(bKey)) && volume.CurrentTag()==initialTag,
           "ongoing hot and unrelated light revisions preserve unchanged peer readiness");
  }
  Expect(hotPublications>1 && floorCalls==0,
         "normal fair cursor publishes coherent repeated hot generations without floor/disk queries");

  // A refused tag from the current real bank is unavailable until zero transfer
  // is acknowledged. Subsequent mutation cannot revive its candidate authority.
  refresh(2);
  FluidSurfaceCpuBudget budget;
  volume.Advance(world,budget);
  Expect(volume.CanUpload(world), "fresh world epoch captures a real source candidate");
  const int current = domain.Index(volume.UploadPage());
  volume.RefuseUncertainPublication();
  Expect(!volume.Ready(current) && volume.HasPendingClears(),
         "successful tag attempt with refused restore requires a physical clear");
  clear();
  Expect(!volume.Ready(current), "old tag never returns on retirement acknowledgement");

  UBlockWorld other;
  other.SetVerticalProfile(world.GetVerticalProfile());
  other.SetFluidDefinitions(&definitions);
  other.SetBlock(a,kWater);
  Expect(volume.QualificationStillCurrent(world,registry,2) &&
             !volume.QualificationStillCurrent(other,registry,2),
         "independent live world cannot bind this domain");
  FluidMediumVolume secondView;
  Expect(!secondView.RefreshDomain(world,registry,2,eye,2,1024),
         "a second view cannot replace the live change owner");
  world.GetChunkManager().Clear();
  Expect(!volume.QualificationStillCurrent(world,registry,2),
         "real same-address world clear disarms all shader authority");
  volume.ResetOrdered();
  Expect(!volume.CurrentTag() &&
             secondView.RefreshDomain(world,registry,2,eye,2,1024),
         "ordered retirement permits fresh source attachment, without a dangling mutation target");
#if defined(_MSVC_STL_VERSION) && _ITERATOR_DEBUG_LEVEL == 0
  UBlockWorld dormant;
  const auto defaultClocks = UBlockWorld::GetPipelineScratchStorageLayout()[2];
  const auto beforeCensus = dormant.InspectPipelineScratchStorage(true);
  Expect(beforeCensus.supported && beforeCensus.controls == defaultClocks &&
             defaultClocks == sizeof(std::_Ref_count_obj2<ChunkInputRevisionClock>) +
               sizeof(std::_Ref_count_obj2<uint64_t>) + sizeof(std::_Ref_count_obj2<const int>),
         "default owner census charges the widened real input clock");
  FluidMediumVolume dormantView;
  Expect(dormantView.RefreshDomain(dormant, registry, 3, eye, 2, 1024),
         "default source qualifies a real transient medium change owner");
  dormantView.ResetOrdered();
  Expect(!dormant.InspectPipelineScratchStorage(true).supported,
         "expired weak grid owner still retains a coallocation outside default profile");
  std::cout << "fluid_medium_volume: default_clocks=" << defaultClocks << '\n';
#endif
  std::cout << "fluid_medium_volume: PASS pages=" << domain.Count
            << " hot_publications=" << hotPublications
            << " volume_inline=" << sizeof(FluidMediumVolume)
            << " page_metadata=" << FluidMediumVolume::PageMetadataBytes()
            << " change_grid=" << sizeof(FluidMediumChangeGrid)
            << " clock=" << sizeof(ChunkInputRevisionClock) << '\n';
}

void TestFluidMapMutationDelivery(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const glm::ivec3 cell(15, -33, 15), column(0);
  SetPreferGpuFluidColumnScan(true); // existing deterministic CPU scan backend
  for (const bool waterlogged : {false, true})
  {
    UBlockWorld world;
    world.SetFluidDefinitions(definitions);
    world.SetBlock(cell, waterlogged ? kTallGrass : kWater);
    if (waterlogged)
      world.SetFluidState(cell, FluidCellState::Flowing(3).WithKind(FluidKind::Water));
    UWorldMeshService service;
    const auto *before = service.GetCache().GetFluidSurfaceSlice(
        world, registry, column, cell.y);
    Expect(before && (waterlogged || before->HasSurface(15, 15)),
           "fluid map fixture caches a slice and represents ordinary water");
    if (waterlogged)
      world.SetFluidState(cell, {});
    else
      world.SetBlock(cell, BLOCK_AIR);
    service.NotifyFluidSurfaceDirtyAtBlock(world, &registry, cell);
    Expect(service.GetCache().GetFluidSurfaceDirtyGroundChunks().count(column),
           "last-fluid removal must invalidate its cached surface immediately");
    const auto *after = service.GetCache().GetFluidSurfaceSlice(
        world, registry, column, cell.y);
    Expect(after && !after->HasSurface(15, 15),
           "invalidated surface map removes the last fluid before a mesh rebuild");
  }
  UBlockWorld world;
  UWorldMeshService service;
  std::unordered_set<glm::ivec3, IVec3Hash> modified;
  const std::vector<glm::ivec3> changed{{15,-33,15}, {16,-32,15}, {15,-33,16}};
  service.MarkBlocksChunkDirtyBatchFromEdit(
      world, nullptr, changed, modified, true, false);
  Expect(modified.size() == 3 && !modified.count({1, -3, 0}) &&
             service.GetCache().IsChunkMeshDirty({1, -3, 0}),
         "seam neighbors receive mesh work without a terrain save obligation");
  {
    std::unordered_set<glm::ivec3, IVec3Hash> writes{{7, 0, 7}};
    const glm::ivec3 position(-64, 47, 19);
    service.MarkBlockChunkDirtyFromEdit(world, nullptr, position, writes, true, true);
    Expect(writes.size() == 2 && writes.count({7, 0, 7}) && writes.count({-4, 2, 1}) &&
               !writes.count({-5, 2, 1}) && !writes.count({-5, 3, 1}) &&
               service.GetCache().IsChunkMeshDirty({-5, 2, 1}) &&
               service.GetCache().IsChunkMeshDirty({-5, 3, 1}),
           "light ring keeps left and upper neighbors visual and preserves earlier edits");
  }
  for (const auto pos : changed)
  {
    const auto chunk = UChunkManager::WorldToChunk(pos);
    Expect(service.GetCache().GetFluidSurfaceDirtyGroundChunks().count(
               {chunk.x, 0, chunk.z}) && modified.count(chunk),
           "batch seam mutation retains both fluid-map and dirty-save obligations without immediate meshing");
  }
  {
    // Stage 2 regression: breaking a boundary/depth-2 block with vegetation
    // above (multi-block batch) must keep center + affected boundary neighbor
    // in ImmediateChunks, and PhysicalField CPU immediate meshes must not
    // produce false baked-zero dark-face telemetry.
    UBlockWorld pf_world;
    pf_world.SetFluidDefinitions(definitions);
    pf_world.SetLightingConfigurationIdentity(
        static_cast<uint64_t>(LightingMode::Full));
    pf_world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
    for (int cx = -1; cx <= 2; ++cx)
      for (int cz = -1; cz <= 1; ++cz)
        for (int cy = 0; cy <= 1; ++cy)
          pf_world.SetBlock({cx * CHUNK_SIZE + 8, cy * CHUNK_SIZE + 1,
                             cz * CHUNK_SIZE + 8},
                            kStone);
    pf_world.SetBlock({15, 4, 8}, kStone);
    pf_world.SetBlock({16, 4, 8}, kStone);
    pf_world.SetBlock({15, 5, 8}, kStone);
    const auto relight_pair = [&]()
    {
      RelightJobSpec spec;
      spec.min_world_y = pf_world.GetVerticalProfile().MinY;
      spec.max_world_y = pf_world.GetVerticalProfile().MaxY;
      const auto computed = UChunkRelightSnapshot::CaptureSections(
                                pf_world, spec, {{0, 0, 0}, {1, 0, 0}})
                                .Compute(registry);
      Expect(computed.inputs_complete && computed.chunks.size() == 2,
             "fast-break fixture computes physical light pair");
      for (const auto &data : computed.chunks)
      {
        pf_world.GetChunkManager().ReplaceComputedSectionLightVolume(
            data.coord, *data.padded_light, true, true);
      }
      Expect(pf_world.RecordLightCalculation(
                 computed, registry.GetDefinitionsCatalogSnapshot()) == 2,
             "fast-break fixture records physical light certificates");
    };
    relight_pair();

    UWorldMeshService pf_service;
    RenderSettings pf_settings = pf_service.GetCache().GetRenderSettings();
    pf_settings.Lighting = LightingMode::Full;
    pf_settings.AsyncMeshing = true;
    pf_settings.GreedyMeshing = true;
    pf_service.GetCache().SetPrepareRenderLightFn(
        [](uint64_t epoch, const SectionGeometryRenderInputs &geom,
           const SectionRenderLightSnapshot &light)
        {
          return std::make_shared<TestRenderLightBinding>(epoch, geom, light);
        });
    pf_service.GetCache().SetRenderSettings(pf_settings);
    pf_service.GetCache().DrainPendingGpuMeshes(pf_world, registry, 0, 0);
    Expect(pf_service.GetCache().GetCaptureStore().LightInputsPolicy() ==
               MeshLightInputs::PhysicalField,
           "fast-break regression fixture runs in PhysicalField mode");
    pf_service.RebuildChunkImmediate(pf_world, registry, {0, 0, 0});
    pf_service.RebuildChunkImmediate(pf_world, registry, {1, 0, 0});
    const uint32_t neighbor_pub_before =
        pf_service.GetCache().GetPublishCount({1, 0, 0});

    // Simulate breaking (15,4,8) + vegetation above (15,5,8) -> 2 blocks in
    // mesh_touch_blocks touching the +X chunk seam.
    pf_world.SetBlock({15, 4, 8}, BLOCK_AIR);
    pf_world.SetBlock({15, 5, 8}, BLOCK_AIR);
    relight_pair();
    std::unordered_set<glm::ivec3, IVec3Hash> pf_mod;
    pf_service.MarkBlocksChunkDirtyBatchFromEdit(
        pf_world, &registry, {{15, 4, 8}, {15, 5, 8}}, pf_mod, true, false);
    Expect(pf_service.GetCache().GetPublishCount({1, 0, 0}) > neighbor_pub_before,
           "boundary break with vegetation above rebuilds seam neighbor immediately");

    // Depth-2 interior break (local x == 14) bumps BoundaryContentRevisions
    // and must also rebuild seam neighbor {1,0,0} immediately.
    const uint32_t neighbor_pub_before_d2 =
        pf_service.GetCache().GetPublishCount({1, 0, 0});
    pf_world.SetBlock({14, 4, 8}, kStone);
    relight_pair();
    pf_service.MarkBlocksChunkDirtyBatchFromEdit(
        pf_world, &registry, {{14, 4, 8}}, pf_mod, true, false);
    Expect(pf_service.GetCache().GetPublishCount({1, 0, 0}) >
               neighbor_pub_before_d2,
           "depth-2 PhysicalField edit rebuilds boundary neighbor immediately");

    // PhysicalField CPU immediate batches must not report false dark faces.
    UChunkMeshCache::DarkFaceHit hit{};
    int dark_near = -1;
    int dark_stale = -1;
    int dark_void = -1;
    const bool found_dark = pf_service.GetCache().FindNearestDarkFaceNear(
        glm::vec3(15.5f, 4.5f, 8.5f), 24.0f, 2, hit, &dark_near, &pf_world,
        &dark_stale, &dark_void);
    Expect(!found_dark && dark_near == 0 && dark_stale == 0 && dark_void == 0,
           "PhysicalField immediate CPU meshes report zero false dark faces");
  }
  SetPreferGpuFluidColumnScan(false);
}

void TestEmptyPhysicalFluidPublication(
    cutum::UBlockRegistry &registry,
    const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const glm::ivec3 root(0);
  for (int lane = 0; lane < 3; ++lane)
    for (const bool initially_calculated : {false, true})
    {
      // Headless packed commit has no allocator slot to retain while waiting;
      // actual-slot retention is covered by the GPU lifecycle driver.
      if (lane == 2 && !initially_calculated)
        continue;
      UBlockWorld world;
      world.SetFluidDefinitions(definitions);
      world.SetLightingConfigurationIdentity(
          static_cast<uint64_t>(LightingMode::Full));
      world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      for (const glm::ivec3 coord :
           {root, glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0),
            glm::ivec3(0, -1, 0), glm::ivec3(0, 1, 0), glm::ivec3(0, 0, -1),
            glm::ivec3(0, 0, 1)})
        for (int z = 0; z < CHUNK_SIZE; ++z)
          for (int y = 0; y < CHUNK_SIZE; ++y)
            for (int x = 0; x < CHUNK_SIZE; ++x)
            {
              const auto pos = coord * CHUNK_SIZE + glm::ivec3(x, y, z);
              world.SetBlock(pos, kWater);
              world.SetFluidState(
                  pos, FluidCellState::Source().WithKind(FluidKind::Water));
            }
      const auto catalog = registry.GetDefinitionsCatalogSnapshot();
      Expect(
          UGreedyMesher::BuildChunkMesh(world, root, registry).empty() &&
              !UGreedyMesher::CaptureNoSurface(world, root, registry, catalog),
          "enclosed liquid emits zero quads without an opaque NoSurface proof");
      UChunkMeshCache cache;
      auto settings = MakeFrustumMeshSettings();
      settings.AsyncMeshing = lane == 1;
      settings.FrustumCulling = false;
      cache.SetRenderSettings(settings);
      CountingPhysicalMesher mesher;
      cache.SetMesherBackend(&mesher);
      cache.SetRepairGuardWorld(&world);
      unsigned resource_calls = 0;
      cache.SetPrepareRenderLightFn(
          [&](uint64_t epoch, const SectionGeometryRenderInputs &geometry,
              const SectionRenderLightSnapshot &light)
          {
            ++resource_calls;
            auto binding = std::make_shared<TestRenderLightBinding>(
                epoch, geometry, light);
            binding->refreshable = true;
            return binding;
          });
      cache.MarkDirtyPriority(root);
      const auto snapshot =
          ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(cache, world, root);
      const auto revision = cache.GetChunkMeshRevision(root);
      const auto install_actual_field = [&]()
      {
        world.GetChunkManager().GetChunk(root)->SetLightLocal({8, 8, 8}, 7, 7);
        RelightJobSpec spec;
        spec.min_world_y = world.GetVerticalProfile().MinY;
        spec.max_world_y = world.GetVerticalProfile().MaxY;
        const auto field =
            UChunkRelightSnapshot::CaptureSections(world, spec, {root})
                .Compute(registry);
        Expect(field.inputs_complete && field.chunks.size() == 1,
               "empty liquid fixture calculates complete real field inputs");
        world.GetChunkManager().ReplaceComputedSectionLightVolume(
            root, *field.chunks[0].padded_light, true, true);
        Expect(world.RecordLightCalculation(field, catalog) == 1,
               "empty liquid fixture installs actual field provenance");
        const auto *chunk = world.GetChunkManager().GetChunk(root);
        auto &demand = cache.GetRenderDemandStore();
        demand.NoteDemand(root, cache.GetChunkMeshRevision(root),
                          chunk->GetLightFieldRevision(), 0, 0.0,
                          cache.GetCaptureStore().WorldEpoch(),
                          chunk->GetIncarnation());
        demand.NoteLightCalculationSettled(
            root, cache.GetCaptureStore().WorldEpoch(), chunk->GetIncarnation(),
            chunk->GetLightFieldRevision(), chunk->GetBlockIdRevision());
      };
      if (initially_calculated)
        install_actual_field();
      if (lane == 2)
      {
        Expect(
            ChunkMeshCaptureAdmissionTestAccess::CommitEmptyPacked(
                cache, world, registry, snapshot),
            "empty packed liquid pairs actual field before first publication");
        cache.ClearDirtyAndRemeshAfterApply(root);
      }
      else
      {
        cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
        Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
               "empty liquid actual mesh worker finishes");
        cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
      }
      if (!initially_calculated)
      {
        Expect(mesher.BuildsFor(root) == 1 &&
                   cache.IsGeometryAwaitingLight(root) &&
                   cache.GetPublishCount(root) == 0 && resource_calls == 0,
               "empty liquid geometry retains its owner until actual light");
        for (int tick = 0; tick < 4; ++tick)
          cache.RebuildDirtyChunksWithStats(world, registry, 8, 1, false, 0);
        Expect(mesher.BuildsFor(root) == 1 &&
                   cache.GetChunkMeshRevision(root) == revision,
               "empty liquid field wait cannot rebuild completed geometry");
        install_actual_field();
        cache.ConsumeGpuApplyBacklog(world, registry, 8, 0, 0);
      }
      const unsigned initial_builds = lane == 2 ? 0 : 1;
      Expect(mesher.BuildsFor(root) == initial_builds &&
                 cache.GetPublishCount(root) == 1 &&
                 cache.HasMeshSatisfyingColumnReady(root) &&
                 !cache.HasDrawableGreedyMesh(root) && resource_calls == 1 &&
                 cache.GetPublishedRenderLightBinding(root) &&
                 cache.GetPublishedRenderLightSnapshot(root) &&
                 cache.GetChunkMeshRevision(root) == revision &&
                 snapshot.inputStamps[0].light == 0,
             "calculated field publishes original empty liquid geometry once");
      const auto prior_binding = cache.GetPublishedRenderLightBinding(root);
      world.SetBlock({16, 8, 8}, BLOCK_AIR);
      world.SetFluidState({16, 8, 8}, FluidCellState{});
      Expect(!UGreedyMesher::BuildChunkMesh(world, root, registry).empty(),
             "neighbor opening exposes actual fluid faces");
      cache.MarkDirty(root);
      cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
      Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
             "fluid exposure replacement worker finishes");
      cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
      Expect(mesher.BuildsFor(root) == initial_builds + 1 &&
                 cache.IsGeometryAwaitingLight(root) &&
                 cache.GetPublishCount(root) == 1 &&
                 cache.GetPublishedRenderLightBinding(root) == prior_binding,
             "new fluid faces wait for their current field without losing "
             "predecessor");
      install_actual_field();
      cache.ConsumeGpuApplyBacklog(world, registry, 8, 0, 0);
      Expect(cache.GetPublishCount(root) == 2 &&
                 cache.HasDrawableGreedyMesh(root) && resource_calls == 2,
             "actual successor field publishes exposed fluid geometry");
    }
}

void
TestNoSurfaceRepairStability(cutum::UBlockRegistry &registry,
                             const cutum::UBlockDefinitionStorage *definitions)
{
  using namespace cutum;
  const glm::ivec3 root(0);
  for (const bool hidden : {false, true})
    for (int lane = 0; lane < 3; ++lane)
    {
      UBlockWorld world;
      world.SetFluidDefinitions(definitions);
      world.SetLightingConfigurationIdentity(
          static_cast<uint64_t>(LightingMode::Full));
      world.SetKnownOpenSkyAbsentQuery([](glm::ivec3) { return true; });
      world.GetChunkManager().EnsureChunk(root);
      if (hidden)
        for (const glm::ivec3 coord :
             {root, glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0),
              glm::ivec3(0, -1, 0), glm::ivec3(0, 1, 0), glm::ivec3(0, 0, -1),
              glm::ivec3(0, 0, 1)})
          for (int z = 0; z < CHUNK_SIZE; ++z)
            for (int y = 0; y < CHUNK_SIZE; ++y)
              for (int x = 0; x < CHUNK_SIZE; ++x)
                world.SetBlock(coord * CHUNK_SIZE + glm::ivec3(x, y, z),
                               kStone);
      // Install a real nonzero-revision calculation while physical captures
      // retain their light-free worker stamp, as in the native counterexample.
      world.GetChunkManager().GetChunk(root)->SetLightLocal({8, 8, 8}, 7, 7);
      RelightJobSpec spec;
      spec.min_world_y = world.GetVerticalProfile().MinY;
      spec.max_world_y = world.GetVerticalProfile().MaxY;
      const auto field =
          UChunkRelightSnapshot::CaptureSections(world, spec, {root})
              .Compute(registry);
      Expect(field.inputs_complete && field.chunks.size() == 1,
             "NoSurface repair fixture calculates actual complete light");
      world.GetChunkManager().ReplaceComputedSectionLightVolume(
          root, *field.chunks[0].padded_light, true, true);
      Expect(world.RecordLightCalculation(
                 field, registry.GetDefinitionsCatalogSnapshot()) == 1,
             "NoSurface repair fixture installs the actual field proof");
      UChunkMeshCache cache;
      auto settings = MakeFrustumMeshSettings();
      settings.AsyncMeshing = lane == 1;
      settings.FrustumCulling = false;
      cache.SetRenderSettings(settings);
      CountingPhysicalMesher mesher;
      cache.SetMesherBackend(&mesher);
      cache.SetRepairGuardWorld(&world);
      cache.SetPrepareRenderLightFn(
          [](uint64_t, const SectionGeometryRenderInputs &,
             const SectionRenderLightSnapshot &)
              -> std::shared_ptr<SectionRenderLightBinding> { return {}; });
      cache.MarkDirtyPriority(root);
      if (lane == 2)
      {
        const auto snapshot = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(
            cache, world, root);
        Expect(snapshot.inputStamps[0].light == 0 &&
                   world.GetChunkManager()
                           .GetChunk(root)
                           ->GetLightFieldRevision() > 0,
               "packed NoSurface worker and actual field have different light "
               "stamps");
        Expect(ChunkMeshCaptureAdmissionTestAccess::CommitEmptyPacked(
                   cache, world, registry, snapshot),
               "packed NoSurface geometry publishes without a field resource");
        cache.ClearDirtyAndRemeshAfterApply(root);
      }
      else
      {
        cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
        Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
               "NoSurface actual geometry worker finishes");
        cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
      }
      const auto revision = cache.GetChunkMeshRevision(root);
      const auto publications = cache.GetPublishCount(root);
      cache.GetRenderDemandStore().RequestLightSample(
          root, cache.GetCaptureStore().WorldEpoch(), 5, 8);
      Expect(
          publications == 1 &&
              cache.IsPublishedMeshCurrentForInputs(root, world),
          "current NoSurface publication is independent of baked light stamps");
      const auto field_revision =
          world.GetChunkManager().GetChunk(root)->GetLightFieldRevision();
      world.GetChunkManager().GetChunk(root)->SetLightLocal({8, 8, 8}, 13, 11);
      Expect(world.GetChunkManager().GetChunk(root)->GetLightFieldRevision() >
                 field_revision,
             "NoSurface light-only control must actually advance the field");
      cache.ReconcilePublishedMeshInputs(world, 1);
      Expect(cache.IsPublishedMeshCurrentForInputs(root, world) &&
                 !cache.IsChunkMeshDirty(root) &&
                 cache.GetChunkMeshRevision(root) == revision &&
                 cache.GetPublishCount(root) == publications,
             "bounded reconciliation must not rebuild NoSurface for a light-only change");
      for (int tick = 0; tick < 4; ++tick)
      {
        cache.MarkDirtyPriority(
            root, MeshRevisionBumpReason::PriorityChunkEmergeRepair);
        cache.MarkDirty(root, MeshRevisionBumpReason::PriorityWorldCoreRepair);
        cache.MarkDirtyPriority(
            root, MeshRevisionBumpReason::PriorityRelitInstallRepair);
        cache.MarkDirtyPriority(root);
        cache.MarkDirty(root);
        Expect(!cache.IsChunkMeshDirty(root) &&
                   cache.GetChunkMeshRevision(root) == revision &&
                   cache.GetPublishCount(root) == publications,
               "repair hints cannot churn current NoSurface geometry");
      }
      Expect(
          !cache.GetPublishedRenderLightBinding(root) &&
              cache.GetRenderDemandStore().HasLightSampleDemand(
                  root, cache.GetCaptureStore().WorldEpoch(), 5),
          "NoSurface repair retirement preserves independent light consumers");
      world.SetFluidDefinitions(nullptr);
      Expect(!cache.IsPublishedMeshCurrentForInputs(root, world),
             "NoSurface repair proof requires the world's current catalog");
      UBlockDefinitionStorage other_definitions;
      world.SetFluidDefinitions(&other_definitions);
      Expect(!cache.IsPublishedMeshCurrentForInputs(root, world),
             "another installed catalog invalidates NoSurface repair evidence");
      cache.ReconcilePublishedMeshInputs(world, 1);
      Expect(cache.IsChunkMeshDirty(root),
             "bounded reconciliation must repair a NoSurface catalog mismatch");
      world.SetFluidDefinitions(definitions);
      // Restoring a catalog does not erase the admitted geometry obligation.
      // Republish through the same lane before testing a new neighbor edit.
      if (lane == 2)
      {
        const auto restored = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(
            cache, world, root);
        Expect(ChunkMeshCaptureAdmissionTestAccess::CommitEmptyPacked(
                   cache, world, registry, restored),
               "restored catalog republishes certified packed NoSurface");
        cache.ClearDirtyAndRemeshAfterApply(root);
      }
      else
      {
        cache.RebuildDirtyChunksWithStats(world, registry, 0, 1, false, 0);
        Expect(cache.WaitForAsyncMeshIdleFor(std::chrono::seconds(5)),
               "catalog repair geometry worker finishes");
        cache.RebuildDirtyChunksWithStats(world, registry, 8, 0, false, 0);
      }
      Expect(cache.IsPublishedMeshCurrentForInputs(root, world),
             "actual catalog repair publishes current NoSurface before the next edit");
      if (lane == 2)
      {
        UChunkMeshCache epoch_cache;
        epoch_cache.SetRenderSettings(settings);
        epoch_cache.SetPrepareRenderLightFn(
            [](uint64_t, const SectionGeometryRenderInputs &,
               const SectionRenderLightSnapshot &)
                -> std::shared_ptr<SectionRenderLightBinding> { return {}; });
        epoch_cache.MarkDirtyPriority(root);
        const auto snapshot = ChunkMeshCaptureAdmissionTestAccess::CaptureOwned(
            epoch_cache, world, root);
        Expect(ChunkMeshCaptureAdmissionTestAccess::CommitEmptyPacked(
                   epoch_cache, world, registry, snapshot),
               "epoch fixture publishes certified NoSurface geometry");
        epoch_cache.ClearDirtyAndRemeshAfterApply(root);
        Expect(epoch_cache.IsPublishedMeshCurrentForInputs(root, world),
               "NoSurface epoch fixture starts with current evidence");
        epoch_cache.GetCaptureStore().BumpWorldEpoch();
        Expect(!epoch_cache.IsPublishedMeshCurrentForInputs(root, world),
               "NoSurface repair evidence cannot cross a capture epoch");
        epoch_cache.ReconcilePublishedMeshInputs(world, 1);
        Expect(epoch_cache.IsChunkMeshDirty(root),
               "bounded reconciliation must repair a NoSurface epoch mismatch");
      }
      world.SetBlock(hidden ? glm::ivec3(16, 8, 8) : glm::ivec3(4, 4, 4),
                     hidden ? BLOCK_AIR : kStone);
      Expect(!cache.IsPublishedMeshCurrentForInputs(root, world) &&
                 !UGreedyMesher::BuildChunkMesh(world, root, registry).empty(),
             "geometry edit invalidates NoSurface and exposes real faces");
      // No explicit dependency notification: the bounded fallback must retain
      // zero-quad publications as geometry dependencies in all three lanes.
      cache.ReconcilePublishedMeshInputs(world, 1);
      Expect(cache.IsChunkMeshDirty(root),
             "bounded reconciliation independently repairs stale NoSurface geometry");
      cache.MarkDirtyPriority(
          root, MeshRevisionBumpReason::PriorityChunkEmergeRepair);
      Expect(cache.IsChunkMeshDirty(root),
             "NoSurface retirement cannot erase a later geometry obligation");
    }
}

void TestWorldDemandIsolation()
{
  using namespace cutum;
  UChunkMeshCache first_world;
  UChunkMeshCache second_world;
  const glm::ivec3 coord(1, -3, 4);
  auto &first = first_world.GetRenderDemandStore();
  auto &second = second_world.GetRenderDemandStore();
  first.NoteDemand(coord, 7, 11, 0, 1.0, 1, 1);
  Expect(!second.Find(coord), "another world must not inherit section demand");
  second.NoteDemand(coord, 17, 19, 0, 1.0, 1, 1);
  first.NoteLightCalculationSettled(coord, 1, 1, 11, 7);
  Expect(!second.Find(coord)->has_settled_light,
         "another world's lighting proof must remain independent");
  Expect(first.Find(coord)->desired_geom_rev == 7,
         "identical coordinates and generation counters stay world-local");
  second.Clear();
  Expect(first.Find(coord) && first.Find(coord)->desired_light_rev == 11,
         "loading or clearing another world preserves the first world's work");
}

void TestGpuQueueAge()
{
  using Budget = cutum::MeshGpuPacketBudget;
  using namespace std::chrono_literals;
  const auto now = Budget::Clock::time_point{} + 10s;
  enum class Phase { Queued, Dispatched, Kicked };
  struct Packet
  {
    Phase phase;
    Budget::Clock::time_point queuedAt;
    bool missing;
    bool urgent{false};
  };
  const auto choose = [&](auto &packets, int submitted = 0, bool urgent = false)
  {
    return Budget::NextQueued(packets.begin(), packets.end(), now, submitted == 0, urgent,
        [](const Packet &p) { return p.urgent; }, [](const Packet &p) { return p.missing; });
  };
  std::array<Packet, 5> packets{{
      {Phase::Kicked, now - 5s, true, true},
      {Phase::Dispatched, now - 4s, false},
      {Phase::Queued, now - 249ms, false},
      {Phase::Queued, now - 1ms, true},
      {Phase::Queued, {}, false}}};
  Expect(choose(packets) == packets.begin() + 3, "new first mesh beats young replacements");
  packets[2].queuedAt = now - 250ms;
  Expect(choose(packets) == packets.begin() + 2, "replacement ages into the first slot");
  Expect(choose(packets, 1) == packets.begin() + 3, "only one aged packet per drain");
  packets[4].queuedAt = now - 500ms;
  Expect(choose(packets) == packets.begin() + 4, "oldest queued packet wins after reordering");
  packets[2].urgent = true;
  Expect(choose(packets, 0, true) == packets.begin() + 2, "urgent dark repair keeps precedence");
  packets[3].queuedAt = now - 600ms;
  Expect(choose(packets) == packets.begin() + 3, "an older missing mesh cannot be overtaken");
  packets[3].phase = Phase::Dispatched;
  packets[4].queuedAt = packets[2].queuedAt;
  Expect(choose(packets) == packets.begin() + 2, "equal ages preserve queue order");
  packets[2].phase = packets[4].phase = Phase::Kicked;
  Expect(choose(packets) == packets.end(), "only queued work can be kicked");
  Expect(!Budget::Overdue({}, now) && !Budget::Overdue(now + 1s, now),
         "unknown and future enqueue times grant no priority");

  // New missing meshes are inserted at the front on every single-slot pass.
  // Continuous arrivals must not starve a previously queued replacement.
  std::array<Packet, 2> stream{{{Phase::Queued, now, true}, {Phase::Queued, now, false}}};
  for (int wait = 0; wait <= 250; wait += 10)
  {
    stream[1].queuedAt = now - std::chrono::milliseconds(wait);
    Expect(choose(stream) == stream.begin() + (wait == 250),
           "one-slot service under continuous missing-mesh pressure");
  }
}

// Entering a second world can leave only an already drawable replacement.
static_assert(cutum::MeshGpuPacketBudget::ReserveFirstKick(true, false, false, 0));
static_assert(!cutum::MeshGpuPacketBudget::ReserveFirstKick(true, false, false, 1));
static_assert(!cutum::MeshGpuPacketBudget::ReserveFirstKick(false, false, false, 0));
static_assert(!cutum::MeshGpuPacketBudget::ReserveFirstKick(false, true, false, 0));
static_assert(cutum::MeshGpuPacketBudget::ReserveFirstKick(false, true, true, 0));
static_assert(!cutum::MeshGpuPacketBudget::ReserveFirstKick(true, true, true, 1));

} // namespace decor_mesh_test
