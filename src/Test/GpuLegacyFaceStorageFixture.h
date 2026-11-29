#pragma once

#include "Blocks/BlockDefinitionStorage.h"
#include "Render/Backend/RenderBackendCaps.h"
#include "Render/Engine/TerrainGpuBuffers.h"
#include "Render/Gl/ComputeBufferBindings.h"
#include "Render/Gl/ComputeProgram.h"
#include "Render/Mesh/FaceMaskComputeSource.h"
#include "Render/Mesh/GpuGreedyFaceStorage.h"
#include "Render/Mesh/GpuGreedyMesher.h"
#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <optional>
#include <set>
#include <tuple>

// Included after OrdinaryNewObservation.h by the existing Decor driver.
namespace cutum::gpu_legacy_face_fixture
{
constexpr size_t kVisibilityBytes = kGpuFaceVisibilityVolume * sizeof(uint32_t);
constexpr size_t kMaskBytes = CHUNK_VOLUME * sizeof(uint32_t);

struct MaskEnvironment
{
  static constexpr const char *Key = "CUBATARIUM_GPU_MASK_READBACK";
  std::optional<std::string> Previous;
  MaskEnvironment()
  {
    if (const char *value = std::getenv(Key))
      Previous = value;
    Set("1");
  }
  ~MaskEnvironment() { Set(Previous ? Previous->c_str() : nullptr); }
  static void Set(const char *value)
  {
#if defined(_WIN32)
    _putenv_s(Key, value ? value : "");
#else
    if (value)
      setenv(Key, value, 1);
    else
      unsetenv(Key);
#endif
  }
};

struct Objects
{
  GLuint shader{}, program{};
  std::array<GLuint, 2> names{};
};

struct DriverCalls
{
  Objects created;
  GLuint deleted_program{};
  std::array<GLuint, 2> deleted_buffers{};
  size_t deletes{};
  size_t generated{}, uploads{}, dispatches{}, reads{};
  std::array<size_t, 2> upload_bytes{}, upload_live{};
  std::array<bool, 2> upload_data{};
  std::array<GLuint, 3> groups{};
  size_t dispatch_live{}, read_live{}, read_bytes{};
  GLintptr read_offset{};
  std::array<uint32_t, CHUNK_VOLUME> mask{};
};

class DriverObserver
{
public:
  DriverCalls Calls;
  DriverObserver()
  {
    Active = this;
    __glewCreateShader = CreateShader;
    __glewCreateProgram = CreateProgram;
    __glewGenBuffers = Gen;
    __glewDeleteBuffers = DeleteBuffers;
    __glewDeleteProgram = DeleteProgram;
    __glewBufferData = Upload;
    __glewDispatchCompute = Dispatch;
    __glewGetBufferSubData = Read;
  }
  ~DriverObserver()
  {
    __glewCreateShader = OriginalShader;
    __glewCreateProgram = OriginalProgram;
    __glewGenBuffers = OriginalGen;
    __glewDeleteBuffers = OriginalDeleteBuffers;
    __glewDeleteProgram = OriginalDeleteProgram;
    __glewBufferData = OriginalUpload;
    __glewDispatchCompute = OriginalDispatch;
    __glewGetBufferSubData = OriginalRead;
    Active = nullptr;
  }

private:
  PFNGLCREATESHADERPROC OriginalShader = __glewCreateShader;
  PFNGLCREATEPROGRAMPROC OriginalProgram = __glewCreateProgram;
  PFNGLGENBUFFERSPROC OriginalGen = __glewGenBuffers;
  PFNGLDELETEBUFFERSPROC OriginalDeleteBuffers = __glewDeleteBuffers;
  PFNGLDELETEPROGRAMPROC OriginalDeleteProgram = __glewDeleteProgram;
  PFNGLBUFFERDATAPROC OriginalUpload = __glewBufferData;
  PFNGLDISPATCHCOMPUTEPROC OriginalDispatch = __glewDispatchCompute;
  PFNGLGETBUFFERSUBDATAPROC OriginalRead = __glewGetBufferSubData;
  static inline DriverObserver *Active{};

  static GLuint GLAPIENTRY CreateShader(GLenum kind)
  {
    return Active->Calls.created.shader = Active->OriginalShader(kind);
  }
  static GLuint GLAPIENTRY CreateProgram()
  {
    return Active->Calls.created.program = Active->OriginalProgram();
  }
  static void GLAPIENTRY Gen(GLsizei count, GLuint *names)
  {
    Active->OriginalGen(count, names);
    auto &calls = Active->Calls;
    for (GLsizei i = 0; i < count; ++i)
    {
      const size_t slot = calls.generated++;
      if (slot < calls.created.names.size())
        calls.created.names[slot] = names[i];
    }
  }
  static void GLAPIENTRY DeleteBuffers(GLsizei count, const GLuint *names)
  {
    auto &calls = Active->Calls;
    for (GLsizei i = 0; i < count; ++i)
      if (names[i])
      {
        const size_t slot = calls.deletes++;
        if (slot < calls.deleted_buffers.size())
          calls.deleted_buffers[slot] = names[i];
      }
    Active->OriginalDeleteBuffers(count, names);
  }
  static void GLAPIENTRY DeleteProgram(GLuint program)
  {
    Active->Calls.deleted_program = program;
    Active->OriginalDeleteProgram(program);
  }
  static void GLAPIENTRY Upload(GLenum target, GLsizeiptr bytes, const void *data, GLenum usage)
  {
    auto &calls = Active->Calls;
    if (target == GL_SHADER_STORAGE_BUFFER)
    {
      const size_t slot = calls.uploads++;
      if (slot < calls.upload_bytes.size())
      {
        calls.upload_bytes[slot] = static_cast<size_t>(bytes);
        calls.upload_live[slot] = observation::Snapshot().live;
        calls.upload_data[slot] = data != nullptr;
      }
    }
    Active->OriginalUpload(target, bytes, data, usage);
  }
  static void GLAPIENTRY Dispatch(GLuint x, GLuint y, GLuint z)
  {
    auto &calls = Active->Calls;
    ++calls.dispatches;
    calls.groups = {x, y, z};
    calls.dispatch_live = observation::Snapshot().live;
    Active->OriginalDispatch(x, y, z);
  }
  static void GLAPIENTRY Read(GLenum target, GLintptr offset, GLsizeiptr bytes, void *data)
  {
    Active->OriginalRead(target, offset, bytes, data);
    if (target != GL_SHADER_STORAGE_BUFFER)
      return;
    auto &calls = Active->Calls;
    ++calls.reads;
    calls.read_offset = offset;
    calls.read_bytes = static_cast<size_t>(bytes);
    calls.read_live = observation::Snapshot().live;
    if (bytes == static_cast<GLsizeiptr>(kMaskBytes))
      std::memcpy(calls.mask.data(), data, kMaskBytes);
  }
};

struct Bindings
{
  GLint program{}, generic{};
  std::array<GLuint, 2> indexed{};
  bool operator==(const Bindings &other) const
  {
    return program == other.program && generic == other.generic && indexed == other.indexed;
  }
};

inline Bindings ReadBindings()
{
  Bindings values;
  glGetIntegerv(GL_CURRENT_PROGRAM, &values.program);
  glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &values.generic);
  for (GLuint i = 0; i < values.indexed.size(); ++i)
  {
    GLint name{};
    glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, i, &name);
    values.indexed[i] = static_cast<GLuint>(name);
  }
  return values;
}

struct Attempt
{
  DriverCalls gl;
  observation::Counts host;
  Bindings bindings;
  size_t readbacks{};
  uint64_t dispatch_delta{};
  bool refused{};
};

inline Attempt Build(UGpuGreedyMesher &mesher, const ChunkMeshSnapshot &snapshot,
                     UBlockRegistry &registry, std::vector<GreedyQuad> &output,
                     size_t fail_after = SIZE_MAX)
{
  (void)UGpuGreedyMesher::ConsumeMaskReadbackCount();
  (void)UGpuGreedyMesher::ConsumeMeshVboDispatchCount();
  const auto before = mesher.GetComputeDispatchCount();
  DriverObserver driver;
  Attempt result;
  {
    observation::Scope observe(fail_after);
    try { output = mesher.BuildChunkMesh(snapshot, registry); }
    catch (const std::bad_alloc &) { result.refused = true; }
    result.host = observation::Snapshot();
  }
  result.gl = driver.Calls;
  result.bindings = ReadBindings();
  result.readbacks = UGpuGreedyMesher::ConsumeMaskReadbackCount();
  result.dispatch_delta = mesher.GetComputeDispatchCount() - before;
  (void)UGpuGreedyMesher::ConsumeMeshVboDispatchCount();
  return result;
}

inline bool Linked(const Objects &objects)
{
  if (!glIsProgram(objects.program) || !glIsShader(objects.shader))
    return false;
  GLint linked{}, deleted{};
  glGetProgramiv(objects.program, GL_LINK_STATUS, &linked);
  glGetShaderiv(objects.shader, GL_DELETE_STATUS, &deleted);
  GLsizei count{};
  GLuint attached{};
  glGetAttachedShaders(objects.program, 1, &count, &attached);
  return linked == GL_TRUE && deleted == GL_TRUE && count == 1 && attached == objects.shader;
}

inline bool Retired(const Objects &objects)
{
  return !glIsShader(objects.shader) && !glIsProgram(objects.program) &&
         !glIsBuffer(objects.names[0]) && !glIsBuffer(objects.names[1]);
}

inline bool Stores(const UGpuGreedyMesher &mesher, const Objects &objects, bool filled)
{
  TerrainGpuBufferCensus census;
  mesher.InspectGpuBuffers(census);
  const auto gpu = census.Read();
  if (!gpu.contextAvailable || gpu.failedQueries || gpu.overflow)
    return false;
  if (!objects.program)
    return gpu.references == 0;
  if (!Linked(objects) || !objects.names[0] || !objects.names[1] ||
      objects.names[0] == objects.names[1] || gpu.references != 2)
    return false;
  if (!filled)
    return gpu.total.objects == 0 && gpu.namesWithoutObject == 2;
  const auto role = static_cast<size_t>(TerrainGpuBufferRole::GreedyCompute);
  if (gpu.roles[role].objects != 2 || gpu.roles[role].bytes != kVisibilityBytes + kMaskBytes)
    return false;
  GLint saved{};
  glGetIntegerv(GL_COPY_READ_BUFFER_BINDING, &saved);
  std::array<GLint64, 2> bytes{};
  for (size_t i = 0; i < bytes.size(); ++i)
  {
    glBindBuffer(GL_COPY_READ_BUFFER, objects.names[i]);
    glGetBufferParameteri64v(GL_COPY_READ_BUFFER, GL_BUFFER_SIZE, &bytes[i]);
  }
  glBindBuffer(GL_COPY_READ_BUFFER, static_cast<GLuint>(saved));
  return bytes == std::array<GLint64, 2>{kVisibilityBytes, kMaskBytes};
}

using Cell = std::tuple<int, int, int, int, int, BlockId, uint8_t>;
using Plane = std::tuple<int, int, int, BlockId, uint8_t>;
using Cells = std::multiset<Cell>;

inline Cells Expand(const std::vector<GreedyQuad> &quads)
{
  Cells result;
  for (const auto &quad : quads)
    for (int u = quad.u; u < quad.u + quad.width; ++u)
      for (int v = quad.v; v < quad.v + quad.height; ++v)
        result.emplace(quad.axis, quad.faceSign, quad.slice, u, v, quad.Id, quad.LightPacked);
  return result;
}

inline size_t ChunkIndex(glm::ivec3 p)
{
  return static_cast<size_t>(p.x + CHUNK_SIZE * p.y + CHUNK_SIZE * CHUNK_SIZE * p.z);
}

template <class Expect>
void Run(Expect expect)
{
  expect(StlSourceStorage::SupportedProfile() &&
             GetActiveRenderBackendCaps().Platform == RenderPlatformKind::Desktop,
         "legacy GL storage proof needs the named Windows Release profile");
  const MaskEnvironment mask_environment;
  expect(std::getenv(MaskEnvironment::Key) && std::getenv(MaskEnvironment::Key)[0] == '1',
         "legacy mask environment is explicitly enabled");
  const ComputeBufferBindings<2> restore;
  UComputeProgram sentinel_program;
  expect(sentinel_program.CompileSource("#version 430\nlayout(local_size_x=1) in; void main() {}"),
         "legacy test compiles its own caller sentinel program");
  GLuint sentinel_buffer{};
  glGenBuffers(1, &sentinel_buffer);
  glBindBuffer(GL_SHADER_STORAGE_BUFFER, sentinel_buffer);
  glBufferData(GL_SHADER_STORAGE_BUFFER, 64, nullptr, GL_STATIC_DRAW);
  const auto bind_caller = [&]
  {
    glUseProgram(sentinel_program.Program());
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, sentinel_buffer);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, sentinel_buffer);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, sentinel_buffer);
  };
  bind_caller();
  const auto caller = ReadBindings();
  expect(caller.program && caller.generic && caller.indexed[0] == sentinel_buffer &&
             caller.indexed[1] == sentinel_buffer && glGetError() == GL_NO_ERROR,
         "caller program and both indexed slots are nonzero sentinels");

  constexpr BlockId high = 0xc542;
  constexpr uint8_t packed_light = 0xb7;
  auto definitions = std::make_shared<UBlockDefinitionStorage>();
  BlockDefinition stone;
  stone.Name = "gpu_legacy_face_fixture";
  stone.Physics = BlockPhysicsProfile::Solid();
  definitions->ReplaceAll({{high, stone}}, {{stone.Name, high}});
  UBlockRegistry registry(nullptr, definitions);
  const auto catalog = registry.GetDefinitionsCatalogSnapshot();
  ChunkMeshSnapshot snap;
  snap.coord = {-2, -3, 4};
  snap.light_packed.fill(packed_light);
  snap.paddedLight.fill(packed_light);
  for (int y : {2, 6})
    for (int z : {3, 7, 12})
      for (int x : {2, 5, 8})
        snap.blocks[ChunkIndex({x, y, z})] = high;
  snap.blocks[ChunkIndex({3, 2, 3})] = high;
  expect(SnapshotIsGpuExtractEligible(snap, registry), "signed snapshot is eligible for actual mask compute");
  std::array<unsigned char, sizeof(ChunkMeshSnapshot)> input{};
  std::memcpy(input.data(), &snap, input.size());
  const auto input_exact = [&]
  {
    return std::memcmp(input.data(), &snap, input.size()) == 0 &&
           registry.GetDefinitionsCatalogSnapshot() == catalog;
  };
  // Independent opaque islands. Every neighbor of an occupied voxel is
  // strictly inside the authored snapshot, so no shell inference is needed.
  std::array<uint32_t, CHUNK_VOLUME> expected_masks{};
  Cells expected_cells;
  std::set<Plane> expected_planes;
  for (int y = 1; y < CHUNK_SIZE - 1; ++y)
    for (int z = 1; z < CHUNK_SIZE - 1; ++z)
      for (int x = 1; x < CHUNK_SIZE - 1; ++x)
      {
        const glm::ivec3 local(x, y, z);
        if (snap.blocks[ChunkIndex(local)] != high)
          continue;
        for (int axis = 0; axis < 3; ++axis)
          for (int sign : {-1, 1})
          {
            auto neighbor = local;
            neighbor[axis] += sign;
            if (snap.blocks[ChunkIndex(neighbor)] != BLOCK_AIR)
              continue;
            expected_masks[x + CHUNK_SIZE * z + CHUNK_SIZE * CHUNK_SIZE * y] |=
                1u << (axis * 2 + (sign > 0));
            expected_cells.emplace(axis, sign, local[axis], local[(axis + 1) % 3],
                                   local[(axis + 2) % 3], high, packed_light);
            expected_planes.emplace(axis, sign, local[axis], high, packed_light);
          }
      }
  const auto cpu = ExtractOpaqueFacesCpu(snap, registry);
  const auto expected_output = MergeOpaqueQuadsStrict(cpu);
  expect(!expected_cells.empty() && Expand(cpu) == expected_cells &&
             Expand(expected_output) == expected_cells, "CPU extraction and merge agree with authored cells");
  const auto limit = GpuFaceLegacyRequestedHeap(expected_cells.size(), expected_planes.size());
  const auto shader = GpuFaceMaskSourceRequestedHeap(FaceMaskComputeSource(false).size());
  const auto cold_bound = std::max(shader.requested, limit.desktop_mask_pipeline_peak);
  expect(limit.supported && shader.supported, "actual GL inputs have a finite requested heap envelope");

  const auto release_output = [&](std::vector<GreedyQuad> &output)
  {
    std::vector<GreedyQuad>().swap(output);
    const auto after = observation::Snapshot();
    expect(after.live == 0 && after.blocks == 0, "output release retires every tracked host request");
  };
  const auto check_dispatch = [&](const Attempt &a, const Objects &owner)
  {
    expect(a.gl.uploads == 2 && a.gl.dispatches == 1 && a.gl.reads == 1 &&
               a.readbacks == 1 && a.dispatch_delta == 1 &&
               a.gl.upload_bytes == std::array<size_t, 2>{kVisibilityBytes, kMaskBytes} &&
               a.gl.upload_data == std::array<bool, 2>{true, false} &&
               a.gl.groups == std::array<GLuint, 3>{(CHUNK_VOLUME + 63u) / 64u, 1, 1} &&
               a.gl.read_offset == 0 && a.gl.read_bytes == kMaskBytes && a.gl.mask == expected_masks,
           "actual legacy upload, dispatch and complete raw mask match the authored oracle");
    expect(a.gl.upload_live == std::array<size_t, 2>{limit.visibility_input + limit.mask_input, limit.mask_input} &&
               a.gl.dispatch_live == limit.mask_input && a.gl.read_live == limit.mask_input,
           "legacy staging retires LUT before upload and visibility before dispatch");
    expect(a.bindings == Bindings{0, 0, owner.names} && glGetError() == GL_NO_ERROR,
           "legacy draw clears program/generic binding and retains its existing indexed bindings");
  };
  const auto check_success = [&](const Attempt &a, const Objects &owner, std::vector<GreedyQuad> &output,
                                 size_t upper, const UGpuGreedyMesher &mesher)
  {
    check_dispatch(a, owner);
    expect(!a.refused && a.host.attempts && a.host.peak <= upper &&
               a.host.live == GpuFaceMergeRequestedHeap(expected_cells.size(), expected_planes.size()).output_quads &&
               Expand(output) == expected_cells && input_exact() && Stores(mesher, owner, true) &&
               std::all_of(output.begin(), output.end(), [](const GreedyQuad &quad)
                           { return quad.FluidPacked == 0 && quad.FluidSurface == 0; }),
           "assembled quads preserve full ids/light and fit the measured/requested envelope with exact GL owners");
    release_output(output);
  };

  Attempt cold, warm;
  {
    UGpuGreedyMesher mesher;
    std::vector<GreedyQuad> output;
    expect(Stores(mesher, {}, false), "cold owner starts without any legacy GL buffers");
    bind_caller();
    cold = Build(mesher, snap, registry, output);
    const auto owner = cold.gl.created;
    expect(cold.gl.generated == 2 && owner.shader && owner.program, "cold legacy pass creates actual shader/program and two names");
    check_success(cold, owner, output, cold_bound, mesher);
    bind_caller();
    warm = Build(mesher, snap, registry, output);
    expect(!warm.gl.generated && !warm.gl.created.program && !warm.gl.created.shader,
           "warm legacy pass reuses the initialization owner");
    check_success(warm, owner, output, limit.desktop_mask_pipeline_peak, mesher);
  }
  expect(Retired(cold.gl.created), "destruction retires actual legacy shaders, program and stores");
  expect(cold.host.attempts > warm.host.attempts, "cold execution includes shader-source allocation requests");

  size_t cold_before_create{}, cold_before_buffers{}, cold_after_read{}, warm_before_dispatch{}, warm_after_read{};
  std::array<size_t, 3> cancellation{SIZE_MAX, SIZE_MAX, SIZE_MAX};
  for (bool cold_case : {true, false})
    for (size_t prefix = 0; prefix < (cold_case ? cold.host.attempts : warm.host.attempts); ++prefix)
    {
      Objects owner;
      {
        UGpuGreedyMesher mesher;
        std::vector<GreedyQuad> output = expected_output;
        if (!cold_case)
        {
          bind_caller();
          std::vector<GreedyQuad> prepared;
          const auto initial = Build(mesher, snap, registry, prepared);
          owner = initial.gl.created;
          check_success(initial, owner, prepared, cold_bound, mesher);
        }
        const auto *old = output.data();
        const auto size = output.size();
        const auto capacity = output.capacity();
        std::vector<unsigned char> previous(size * sizeof(GreedyQuad));
        std::memcpy(previous.data(), old, previous.size());
        bind_caller();
        const auto failed = Build(mesher, snap, registry, output, prefix);
        expect(failed.refused && failed.host.attempts == prefix + 1 && failed.host.refusals == 1 &&
                   failed.host.live == 0 && failed.host.blocks == 0 && input_exact() &&
                   output.data() == old && output.size() == size && output.capacity() == capacity &&
                   std::memcmp(previous.data(), output.data(), previous.size()) == 0,
               "a real allocation refusal retires acquired host storage and preserves snapshot and previous output");
        if (cold_case)
          owner = failed.gl.created;
        if (failed.gl.reads)
        {
          check_dispatch(failed, owner);
          if (cold_case)
          {
            if (cold_after_read++ == 0)
              cancellation[2] = prefix;
          }
          else
            ++warm_after_read;
        }
        else
        {
          expect(!failed.gl.dispatches && !failed.gl.uploads &&
                     !failed.dispatch_delta && !failed.readbacks && failed.bindings == caller,
                 "pre-dispatch allocation refusal leaves caller GL bindings untouched");
          if (!cold_case)
            ++warm_before_dispatch;
          else if (owner.program)
          {
            if (cold_before_buffers++ == 0)
              cancellation[1] = prefix;
          }
          else if (cold_before_create++ == 0)
            cancellation[0] = prefix;
        }
        expect(Stores(mesher, owner, !cold_case || failed.gl.reads),
               "failed prefix retains its exact cold/reserved/warm GL owner state");
        const bool had_owner = owner.program != 0;
        bind_caller();
        const auto retry = Build(mesher, snap, registry, output);
        if (!had_owner)
          owner = retry.gl.created;
        expect(had_owner ? retry.gl.generated == 0 && !retry.gl.created.program && !retry.gl.created.shader
                         : retry.gl.generated == 2 && owner.program && owner.shader,
               "same-instance retry creates owners only if source construction was refused before initialization");
        check_success(retry, owner, output, had_owner ? limit.desktop_mask_pipeline_peak : cold_bound, mesher);
      }
      expect(Retired(owner) && glGetError() == GL_NO_ERROR,
             "every recovered cold or warm owner retires its actual driver objects");
    }
  expect(cold_before_create && cold_before_buffers && cold_after_read &&
             warm_before_dispatch && warm_after_read,
         "actual refusals exercise all initialization, staging and post-read owner phases");
  for (size_t stage = 0; stage < cancellation.size(); ++stage)
  {
    auto abandoned = std::make_unique<UGpuGreedyMesher>();
    std::vector<GreedyQuad> pending;
    bind_caller();
    const auto failed = Build(*abandoned, snap, registry, pending, cancellation[stage]);
    const auto owner = failed.gl.created;
    expect(failed.refused && failed.host.live == 0 && pending.empty() && input_exact() &&
               Stores(*abandoned, owner, stage == 2) &&
               bool(owner.program) == (stage != 0) && bool(failed.gl.reads) == (stage == 2),
           "abandonment starts at the exact observed cold prefix and has no retained host result");
    DriverObserver retirement;
    abandoned.reset();
    expect(retirement.Calls.deletes == (stage ? 2u : 0u) &&
               retirement.Calls.deleted_buffers == owner.names &&
               retirement.Calls.deleted_program == owner.program &&
               Retired(owner) && glGetError() == GL_NO_ERROR,
           "abandonment deletes the exact shader owner and both reserved or populated buffer names");
  }
  glUseProgram(0);
  glDeleteBuffers(1, &sentinel_buffer);
  expect(glGetError() == GL_NO_ERROR, "driver fixture releases its own sentinels");
  std::cout << "gpu_legacy_face_storage faces=" << expected_cells.size()
            << " plane_keys=" << expected_planes.size() << " logical_ssbo_bytes=" << kVisibilityBytes + kMaskBytes
            << " visibility_ssbo_bytes=" << kVisibilityBytes << " mask_ssbo_bytes=" << kMaskBytes
            << " cold_heap_peak=" << cold.host.peak << " warm_heap_peak=" << warm.host.peak
            << " cold_heap_upper=" << cold_bound << " warm_heap_upper=" << limit.desktop_mask_pipeline_peak
            << " occupancy_upload_live=" << cold.gl.upload_live[0]
            << " dispatch_live=" << cold.gl.dispatch_live << " readback_live=" << cold.gl.read_live
            << " cold_prefixes=" << cold.host.attempts << " warm_prefixes=" << warm.host.attempts
            << " cold_before_create=" << cold_before_create << " cold_before_buffers=" << cold_before_buffers
            << " cold_after_read=" << cold_after_read << " warm_before_dispatch=" << warm_before_dispatch
            << " warm_after_read=" << warm_after_read << " cold_cancel_phases=" << cancellation.size() << '\n';
}
} // namespace cutum::gpu_legacy_face_fixture
