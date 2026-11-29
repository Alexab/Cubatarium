#pragma once

#include "Render/Mesh/FaceMaskComputeSource.h"
#include "Render/Mesh/GpuGreedyFaceStorage.h"
#include "Test/OrdinaryNewObservation.h"
#include <cstring>
#include <iostream>
#include <tuple>

namespace gpu_face_storage_fixture
{
using namespace cutum;

inline auto QuadKey(const GreedyQuad &q)
{
  return std::tuple(q.axis, q.faceSign, q.slice, q.u, q.v, q.width, q.height,
                    q.Id, q.LightPacked, q.FluidPacked, q.FluidSurface);
}

inline bool SameQuads(const std::vector<GreedyQuad> &a,
                      const std::vector<GreedyQuad> &b)
{
  return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                    [](const GreedyQuad &left, const GreedyQuad &right)
                    { return QuadKey(left) == QuadKey(right); });
}

template <class Work, class Inspect>
observation::Counts Observe(Work work, Inspect inspect)
{
  observation::Scope epoch;
  { const auto result = work(); inspect(result, observation::Snapshot()); }
  return observation::Snapshot();
}

template <class Work, class Verify, class Unchanged>
bool RefusalPrefixes(Work work, Verify verify, Unchanged unchanged, size_t attempts)
{
  for (size_t prefix = 0; prefix < attempts; ++prefix)
  {
    bool threw = false;
    observation::Counts state;
    {
      observation::Scope epoch(prefix);
      try { (void)work(); }
      catch (const std::bad_alloc &) { threw = true; }
      state = observation::Snapshot();
    }
    if (!threw || state.attempts != prefix + 1 || state.refusals != 1 ||
        state.live != 0 || state.blocks != 0 || !unchanged())
      return false;
    bool recovered = false;
    const auto recovery = Observe(work, [&](const auto &result, const auto &)
                                  { recovered = verify(result); });
    if (!recovered || recovery.attempts != attempts || recovery.live != 0 ||
        recovery.blocks != 0 || !unchanged())
      return false;
  }
  return true;
}

inline size_t Index(int x, int y, int z)
{
  return static_cast<size_t>(x + CHUNK_SIZE * y + CHUNK_SIZE * CHUNK_SIZE * z);
}

inline bool ExpectedDecode(const ChunkMeshSnapshot &snapshot,
                           const std::vector<GreedyQuad> &quads)
{
  if (quads.size() != kMaxExtractedFaceQuads)
    return false;
  size_t i = 0;
  for (int y = 0; y < CHUNK_SIZE; ++y)
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int x = 0; x < CHUNK_SIZE; ++x)
      {
        const int cell[] = {x, y, z};
        for (int axis = 0; axis < 3; ++axis)
          for (int sign : {-1, 1})
          {
            const auto &q = quads[i++];
            if (q.axis != axis || q.faceSign != sign || q.slice != cell[axis] ||
                q.u != cell[(axis + 1) % 3] || q.v != cell[(axis + 2) % 3] ||
                q.Id != snapshot.blocks[Index(x, y, z)] || q.LightPacked != 0xb7 ||
                q.width != 1 || q.height != 1 || q.FluidPacked != 0 || q.FluidSurface != 0)
              return false;
          }
      }
  return true;
}

template <class Expect>
void Run(UBlockRegistry &registry, BlockId solid, Expect expect)
{
  if (!StlSourceStorage::SupportedProfile())
  {
    expect(!GpuFaceLegacyRequestedHeap(1, 1).supported,
           "unsupported allocator profile refuses requested heap proof");
    return;
  }
  expect(!GpuFaceLegacyRequestedHeap(kMaxExtractedFaceQuads + 1, 0).supported &&
             !GpuFaceMergeRequestedHeap(1, 2).supported &&
             !GpuFaceMaskSourceRequestedHeap(SIZE_MAX).supported,
         "out-of-domain faces, planes and shader-size overflow are rejected");
  const auto upload_only = GpuFaceLegacyRequestedHeap(0, 0);
  const auto zero_cpu = GpuFaceExtractRequestedHeap(0, true);
  const auto zero_masks = GpuFaceExtractRequestedHeap(0, false);
  expect(upload_only.supported && zero_cpu.capacity == kCpuInitialFaceQuadCapacity &&
             zero_masks.capacity == 0 && zero_masks.extraction_peak == 0,
         "empty inputs preserve CPU pre-reservation and empty decode history");

  ChunkMeshSnapshot snapshot;
  snapshot.light_packed.fill(0xb7);
  snapshot.paddedLight.fill(0xb7);
  snapshot.shellNeighborState.fill(static_cast<uint8_t>(NeighborLoadState::Air));
  for (size_t i = 0; i < snapshot.blocks.size(); ++i)
    snapshot.blocks[i] = static_cast<BlockId>(0x8000 + i);
  std::vector<uint32_t> masks(CHUNK_VOLUME + 3, UINT32_MAX);
  const auto decode = [&] { return DecodeFaceMasks(snapshot, registry, masks); };
  const auto dense = GpuFaceExtractRequestedHeap(kMaxExtractedFaceQuads, false);
  const auto dense_faces = decode();
  expect(ExpectedDecode(snapshot, dense_faces),
         "all six faces, 16-bit ids, packed light and coordinates match despite reserved mask bits and extra words");
  const auto dense_decode = Observe(decode, [&](const auto &result, const auto &observed)
  {
    expect(result.capacity() == dense.capacity && observed.live == dense.retained_quads,
           "saturated mask vector capacity matches exact source growth");
  });
  expect(dense_decode.peak == dense.extraction_peak && !dense_decode.live && !dense_decode.blocks,
         "saturated mask decode measures simultaneous old and candidate vector allocations");
  const auto dense_bound = GpuFaceMergeRequestedHeap(dense_faces.size(), dense_faces.size());
  const auto dense_merge = Observe([&] { return MergeOpaqueQuadsStrict(dense_faces); },
      [&](const auto &result, const auto &observed)
      {
        expect(result.size() == kMaxExtractedFaceQuads && observed.live == dense_bound.output_quads,
               "all saturated plane keys and exact output reservation are retained");
      });
  expect(dense_bound.final_buckets == 32768 && dense_merge.peak == dense_bound.additional_peak &&
             !dense_merge.live && !dense_merge.blocks,
         "saturated strict merge accounts for actual plane nodes and both bucket tables");

  const GreedyQuad first = dense_faces[6];
  auto adjacent = first;
  adjacent.u = 1;
  auto other_id = first;
  other_id.u = 2;
  other_id.Id = static_cast<BlockId>(first.Id ^ 0x8000u);
  auto other_light = first;
  other_light.u = 3;
  other_light.LightPacked = 0x6b;
  auto other_sign = first;
  other_sign.faceSign = 1;
  auto other_axis = first;
  other_axis.axis = 2;
  auto malformed = first;
  malformed.v = -1;
  auto rectangle = first;
  rectangle.width = 3;
  auto combined = first;
  combined.width = 2;
  auto actual = MergeOpaqueQuadsStrict(
      {first, adjacent, other_id, other_light, other_sign, other_axis, malformed, rectangle});
  std::vector<GreedyQuad> expected{combined, other_id, other_light, other_sign, other_axis};
  const auto order = [](const GreedyQuad &a, const GreedyQuad &b) { return QuadKey(a) < QuadKey(b); };
  std::sort(actual.begin(), actual.end(), order);
  std::sort(expected.begin(), expected.end(), order);
  expect(SameQuads(actual, expected),
         "strict merge separates full ids, light, sign and axis and skips malformed source cells");

  masks.resize(86);
  const auto masks_copy = masks;
  const auto blocks_copy = snapshot.blocks;
  const auto light_copy = snapshot.light_packed;
  const auto halo_copy = snapshot.paddedLight;
  const auto snapshot_inputs = [&]
  {
    return snapshot.blocks == blocks_copy && snapshot.light_packed == light_copy &&
           snapshot.paddedLight == halo_copy && masks == masks_copy;
  };
  const auto short_faces = decode();
  const auto short_decode = Observe(decode, [&](const auto &result, const auto &)
                                    { expect(SameQuads(result, short_faces), "short mask parity"); });
  expect(short_faces.size() == 86 * 6 && RefusalPrefixes(
             decode, [&](const auto &result) { return SameQuads(result, short_faces); },
             snapshot_inputs, short_decode.attempts),
         "every observed decoded-vector refusal leaves inputs exact and retries");

  auto repeated = short_faces;
  repeated.push_back(short_faces.front());
  const auto input = repeated.data();
  const size_t input_capacity = repeated.capacity();
  std::vector<unsigned char> original_bytes(sizeof(GreedyQuad) * repeated.size());
  std::memcpy(original_bytes.data(), input, original_bytes.size());
  const auto merge = [&] { return MergeOpaqueQuadsStrict(repeated); };
  const auto original = merge();
  const auto plain = Observe([&] { return MergeOpaqueQuadsStrict(short_faces); },
                            [](const auto &, const auto &) {});
  const auto repeated_bound = GpuFaceMergeRequestedHeap(repeated.size(), short_faces.size());
  const auto short_merge = Observe(merge, [](const auto &, const auto &) {});
  observation::Counts before_output;
  {
    observation::Scope epoch(short_merge.attempts - 1);
    try { (void)merge(); }
    catch (const std::bad_alloc &) {}
    before_output = observation::Snapshot();
  }
  expect(before_output.refusals == 1 && before_output.live == 0 &&
             before_output.peak == repeated_bound.table_rehash_peak &&
             before_output.peak > repeated_bound.table_steady,
         "prefix before output witnesses temporally overlapping old and new bucket arrays");
  expect(SameQuads(original, MergeOpaqueQuadsStrict(short_faces)) &&
             short_merge.attempts == plain.attempts && short_merge.peak == repeated_bound.additional_peak &&
             repeated_bound.final_buckets == 1024 && RefusalPrefixes(
                 merge, [&](const auto &result) { return SameQuads(result, original); },
                 [&] { return repeated.data() == input && repeated.capacity() == input_capacity &&
                              std::memcmp(repeated.data(), original_bytes.data(), original_bytes.size()) == 0; },
                 short_merge.attempts),
         "duplicate planes allocate no node; strict merge retries every actual refusal including rehash and output reserve");

  snapshot.blocks.fill(BLOCK_AIR);
  expect(ExtractOpaqueFacesCpu(snapshot, registry).capacity() == zero_cpu.capacity,
         "empty CPU extract retains its historical initial backing");
  for (int y = 0; y < CHUNK_SIZE; ++y)
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int x = 0; x < CHUNK_SIZE; ++x)
        if ((x + y + z) % 2 == 0)
          snapshot.blocks[Index(x, y, z)] = solid;
  const auto cpu_blocks = snapshot.blocks;
  const auto cpu = [&] { return ExtractOpaqueFacesCpu(snapshot, registry); };
  const auto cpu_faces = cpu();
  const auto cpu_bound = GpuFaceExtractRequestedHeap(cpu_faces.size(), true);
  const auto cpu_extract = Observe(cpu, [&](const auto &result, const auto &observed)
  {
    expect(result.capacity() == cpu_bound.capacity && result.size() == kMaxExtractedFaceQuads / 2 &&
               observed.live == cpu_bound.retained_quads &&
               std::all_of(result.begin(), result.end(), [solid](const GreedyQuad &q)
                           { return q.Id == solid && q.LightPacked == 0xb7; }),
           "checkerboard CPU extract preserves its 16-bit material and packed light");
  });
  expect(cpu_extract.peak == cpu_bound.extraction_peak && RefusalPrefixes(
             cpu, [&](const auto &result) { return SameQuads(result, cpu_faces); },
             [&] { return snapshot.blocks == cpu_blocks && snapshot.light_packed == light_copy &&
                          snapshot.paddedLight == halo_copy; },
             cpu_extract.attempts),
         "CPU visibility/LUT and vector overlap match the source and every refusal recovers");

  const size_t cpu_planes = 6 * size_t{CHUNK_SIZE};
  const auto cpu_merged = GpuFaceLegacyRequestedHeap(cpu_faces.size(), cpu_planes);
  const auto cpu_chain = Observe([&] { return MergeOpaqueQuadsStrict(cpu()); },
      [&](const auto &result, const auto &)
      { expect(result.size() == cpu_faces.size(), "checkerboard merge retains separated cells"); });
  expect(cpu_chain.peak == cpu_merged.cpu_pipeline_with_merge_peak && cpu_chain.live == 0,
         "CPU extract and strict merge compose only their simultaneous owners");

  for (bool gles : {false, true})
  {
    const auto source = [gles] { return FaceMaskComputeSource(gles); };
    const auto code = source();
    const auto cap = GpuFaceMaskSourceRequestedHeap(code.size());
    const auto shader = Observe(source, [](const auto &, const auto &) {});
    expect(cap.supported && shader.peak <= cap.requested && RefusalPrefixes(
               source, [&](const std::string &result) { return result == code; },
               [] { return true; }, shader.attempts),
           "fixed cold shader source construction is finite and each CPU refusal is reversible before GL");
    std::cout << "face_shader_source gles=" << gles << " length=" << code.size()
              << " peak=" << shader.peak << " upper=" << cap.requested
              << " refusals=" << shader.attempts << '\n';
  }
  const auto bound = GpuFaceLegacyRequestedHeap(kMaxExtractedFaceQuads, kMaxExtractedFaceQuads);
  std::cout << "face_legacy_storage profile=MSVC_STL_145_202604_win64_release"
            << " faces=" << kMaxExtractedFaceQuads << " snapshot_inline=" << bound.snapshot_inline_bytes
            << " external_catalog=separate" << " masks=" << bound.mask_input
            << " visibility=" << bound.visibility_input << " material_lookup=" << bound.material_lookup
            << " upload=" << bound.upload_staging_peak << " dense_mask_capacity=" << dense.capacity
            << " dense_decode_peak=" << dense_decode.peak << " dense_merge_peak=" << dense_merge.peak
            << " dense_merge_rehash=" << dense_bound.table_rehash_peak
            << " rehash_observed_before_output=" << before_output.peak
            << " desktop_mask_upper=" << bound.desktop_mask_pipeline_peak
            << " cpu_chain_upper=" << bound.cpu_pipeline_with_merge_peak
            << " checkerboard_cpu_peak=" << cpu_extract.peak
            << " checkerboard_cpu_chain_peak=" << cpu_chain.peak
            << " decode_refusals=" << short_decode.attempts << " merge_refusals=" << short_merge.attempts
            << " cpu_refusals=" << cpu_extract.attempts << '\n';
}
} // namespace gpu_face_storage_fixture
