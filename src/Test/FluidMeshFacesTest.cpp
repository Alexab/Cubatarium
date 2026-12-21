#include "Test/TestSupport.h"
#include "Test/FluidTestHelpers.h"

#include "App/Platform/Log.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Render/Mesh/ChunkMeshSnapshot.h"
#include "Render/Mesh/GreedyMeshEmitter.h"
#include "Render/Mesh/GreedyMesher.h"
#include "World/Core/BlockWorld.h"
#include "World/Math/FluidCellState.h"

#include <cstdlib>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <unordered_map>

namespace cutum
{
void CubatariumLogInfo(const char *, const std::string &) {}
} // namespace cutum

static constexpr cutum::test::FatalExpectations Expect{"fluid_mesh_faces_test"};

static std::shared_ptr<cutum::UBlockDefinitionStorage> MakeDefinitions()
{
  auto definitions = std::make_shared<cutum::UBlockDefinitionStorage>();
  cutum::BlockDefinition lava;
  lava.Name = "lava";
  lava.Physics = cutum::BlockPhysicsProfile::FromPreset("lava");
  lava.Render.Transparent = true;
  lava.Render.Style = cutum::BlockRenderStyle::Fluid;
  cutum::BlockDefinition water;
  water.Name = "water";
  water.Physics = cutum::BlockPhysicsProfile::FromPreset("water");
  water.Render.Transparent = true;
  water.Render.Style = cutum::BlockRenderStyle::Fluid;
  cutum::BlockDefinition stone;
  stone.Name = "stone";
  stone.Physics = cutum::BlockPhysicsProfile::Solid();
  cutum::BlockDefinition log;
  log.Name = "tree_log";
  log.Physics = cutum::BlockPhysicsProfile::Solid();
  std::unordered_map<cutum::BlockId, cutum::BlockDefinition> by_id;
  constexpr cutum::BlockId kLava = 11;
  constexpr cutum::BlockId kWater = 9;
  constexpr cutum::BlockId kStone = 8;
  constexpr cutum::BlockId kLog = 12;
  by_id[kLava] = lava;
  by_id[kWater] = water;
  by_id[kStone] = stone;
  by_id[kLog] = log;
  std::unordered_map<std::string, cutum::BlockId> name_to_id;
  name_to_id["lava"] = kLava;
  name_to_id["water"] = kWater;
  name_to_id["stone"] = kStone;
  name_to_id["tree_log"] = kLog;
  definitions->ReplaceAll(std::move(by_id), std::move(name_to_id));
  return definitions;
}

static int CountFluidFaces(const std::vector<cutum::GreedyQuad> &quads,
                           cutum::BlockId fluid_id, bool top_only)
{
  int count = 0;
  for (const cutum::GreedyQuad &quad : quads)
  {
    if (quad.Id != fluid_id)
    {
      continue;
    }
    if (top_only)
    {
      if (quad.axis == 1 && quad.faceSign > 0)
      {
        ++count;
      }
    }
    else if (!(quad.axis == 1 && quad.faceSign > 0))
    {
      ++count;
    }
  }
  return count;
}

int main()
{
  const auto definitions = MakeDefinitions();
  cutum::UBlockRegistry registry(nullptr, definitions);
  cutum::UBlockWorld world;
  world.SetFluidDefinitions(definitions.get());

  constexpr cutum::BlockId kLava = 11;
  constexpr cutum::BlockId kWater = 9;
  constexpr cutum::BlockId kStone = 8;
  constexpr cutum::BlockId kLog = 12;
  const glm::ivec3 base(1, 10, 1);
  for (int dx = 0; dx < 2; ++dx)
  {
    for (int dz = 0; dz < 2; ++dz)
    {
      for (int dy = 0; dy < 2; ++dy)
      {
        const glm::ivec3 pos = base + glm::ivec3(dx, dy, dz);
        if (dx == 0 && dz == 0 && dy == 0)
        {
          world.SetBlock(pos, kLava);
          world.SetFluidState(pos, cutum::FluidCellState::Source());
        }
        else if (dy == 0)
        {
          world.SetBlock(pos, kStone);
        }
      }
    }
  }

  const cutum::ChunkMeshSnapshot snapshot =
      cutum::ChunkMeshSnapshot::Capture(world, glm::ivec3(0, 0, 0), 1);
  Expect(snapshot.GetFluid(base).IsSource(), "snapshot captures fluid layer");

  const std::vector<cutum::GreedyQuad> quads =
      cutum::UGreedyMesher::BuildChunkMesh(snapshot, registry);
  Expect(CountFluidFaces(quads, kLava, true) >= 1, "lava pit has top face");
  Expect(CountFluidFaces(quads, kLava, false) >= 1,
         "lava in open corner has side faces to air");

  cutum::UBlockWorld fluid_stone_world;
  fluid_stone_world.SetFluidDefinitions(definitions.get());
  const glm::ivec3 fs_water(3, 10, 3);
  const glm::ivec3 fs_stone(2, 10, 3);
  fluid_stone_world.SetBlock(fs_water, kWater);
  fluid_stone_world.SetFluidState(fs_water, cutum::FluidCellState::Source());
  fluid_stone_world.SetBlock(fs_stone, kStone);
  const std::vector<cutum::GreedyQuad> fs_quads =
      cutum::UGreedyMesher::BuildChunkMesh(fluid_stone_world,
                                           glm::ivec3(0, 0, 0), registry);
  int fluid_faces_toward_stone = 0;
  int stone_faces_toward_fluid = 0;
  for (const cutum::GreedyQuad &quad : fs_quads)
  {
    if (quad.Id == kWater && quad.axis == 0 && quad.faceSign < 0 &&
        quad.slice == fs_water.x)
    {
      ++fluid_faces_toward_stone;
    }
    if (quad.Id == kStone && quad.axis == 0 && quad.faceSign > 0 &&
        quad.slice == fs_stone.x)
    {
      ++stone_faces_toward_fluid;
    }
  }
  Expect(fluid_faces_toward_stone == 0, "fluid hides face toward solid");
  Expect(stone_faces_toward_fluid >= 1, "solid keeps face toward fluid");

  // Reproduce a lake at the top of a section. The stone ceiling is in
  // the next section, so the mesh worker must also see the contact edge.
  for (int axis : {0, 2})
    for (int sign : {-1, 1})
    {
      cutum::UBlockWorld lake;
      lake.SetFluidDefinitions(definitions.get());
      const glm::ivec3 open(5, 63, 5);
      auto covered = open;
      covered[axis] += sign;
      lake.SetBlock(open, kWater);
      lake.SetBlock(covered, kWater);
      const glm::ivec3 section(0, 3, 0);
      auto count_edges = [&](bool roof)
      {
        const auto snapshot = cutum::ChunkMeshSnapshot::Capture(lake, section, 1);
        int edges = 0;
        for (const auto &quad : cutum::UGreedyMesher::BuildChunkMesh(snapshot, registry))
        {
          if (quad.FluidSurface != cutum::GreedyQuad::RoofEdge)
            continue;
          ++edges;
          Expect(quad.Id == kWater && quad.axis == axis && quad.faceSign == sign,
                 "contact edge faces the adjoining water under the rock");
          std::vector<cutum::GreedyMeshVertex> vertices;
          std::vector<uint32_t> indices;
          cutum::AppendGreedyQuad(quad, section, vertices, indices);
          int bottom = 0, top = 0;
          for (const auto &p : vertices)
          {
            bottom += p.py == 63.375f;
            top += p.py == 63.5f;
          }
          Expect(bottom == 2 && top == 2 && indices.size() == 12,
                 "two-sided edge closes only the source inset");
        }
        Expect(edges == (roof ? 1 : 0), "only a stone overhang needs a contact edge");
      };
      lake.SetBlock(covered + glm::ivec3(0, 1, 0), kStone);
      count_edges(true);
      lake.SetBlock(covered + glm::ivec3(0, 1, 0), cutum::BLOCK_AIR);
      count_edges(false);

      cutum::UBlockWorld corner;
      corner.SetFluidDefinitions(definitions.get());
      auto end = open;
      end[axis] = sign > 0 ? 15 : 0;
      auto across = end;
      across[axis] += sign;
      corner.SetBlock(end, kWater);
      corner.SetBlock(across, kWater);
      corner.SetBlock(across + glm::ivec3(0, 1, 0), kStone);
      const auto snapshot = cutum::ChunkMeshSnapshot::Capture(corner, section, 1);
      int candidates = 0;
      for (const auto &quad : cutum::UGreedyMesher::BuildChunkMesh(snapshot, registry))
      {
        if (!quad.IsRoofEdge())
          continue;
        ++candidates;
        Expect(quad.FluidSurface == cutum::GreedyQuad::RoofCorner,
               "diagonal roof requires per-fragment confirmation");
        std::vector<cutum::GreedyMeshVertex> vertices;
        std::vector<uint32_t> indices;
        cutum::AppendGreedyQuad(quad, section, vertices, indices);
        for (const auto &p : vertices)
          Expect(p.u == (axis == 0 ? sign : 0) && p.v == (axis == 2 ? sign : 0),
                 "every vertex points across the contact edge");
      }
      Expect(candidates == 1, "one candidate at the top corner");
    }

  cutum::UBlockWorld log_water_world;
  log_water_world.SetFluidDefinitions(definitions.get());
  const glm::ivec3 lw_log(4, 10, 8);
  const glm::ivec3 lw_water(4, 11, 8);
  log_water_world.SetBlock(lw_log, kLog);
  log_water_world.SetBlock(lw_water, kWater);
  log_water_world.SetFluidState(lw_water, cutum::FluidCellState::Source());
  const std::vector<cutum::GreedyQuad> lw_quads =
      cutum::UGreedyMesher::BuildChunkMesh(log_water_world, glm::ivec3(0, 0, 0),
                                           registry);
  int water_faces_toward_log = 0;
  int log_quads = 0;
  for (const cutum::GreedyQuad &quad : lw_quads)
  {
    if (quad.Id == kLog)
    {
      ++log_quads;
    }
    if (quad.Id == kWater && quad.axis == 1 && quad.faceSign < 0 &&
        quad.slice >= lw_water.y - 1 && quad.slice <= lw_water.y)
    {
      ++water_faces_toward_log;
    }
  }
  Expect(water_faces_toward_log == 0, "water on log hides bottom face toward log");
  Expect(log_quads >= 4, "log under water keeps side faces to air");

  cutum::UBlockWorld mixed_fluid_world;
  mixed_fluid_world.SetFluidDefinitions(definitions.get());
  const glm::ivec3 mix_water(6, 10, 8);
  const glm::ivec3 mix_lava(7, 10, 8);
  mixed_fluid_world.SetBlock(mix_water, kWater);
  mixed_fluid_world.SetFluidState(mix_water, cutum::FluidCellState::Source());
  mixed_fluid_world.SetBlock(mix_lava, kLava);
  mixed_fluid_world.SetFluidState(mix_lava, cutum::FluidCellState::Source());
  const std::vector<cutum::GreedyQuad> mix_quads =
      cutum::UGreedyMesher::BuildChunkMesh(mixed_fluid_world,
                                           glm::ivec3(0, 0, 0), registry);
  int water_faces_toward_lava = 0;
  for (const cutum::GreedyQuad &quad : mix_quads)
  {
    if (quad.Id == kWater && quad.axis == 0 && quad.faceSign > 0 &&
        quad.slice == mix_water.x)
    {
      ++water_faces_toward_lava;
    }
  }
  Expect(water_faces_toward_lava >= 1,
         "water keeps face toward different fluid neighbor");

  // Cross-chunk: flowing level in neighbor chunk must not create a false wall.
  cutum::UBlockWorld cross_world;
  cross_world.SetFluidDefinitions(definitions.get());
  const glm::ivec3 seam_a(cutum::CHUNK_SIZE - 1, 10, 8);
  const glm::ivec3 seam_b(cutum::CHUNK_SIZE, 10, 8);
  cross_world.SetBlock(seam_a, kWater);
  cross_world.SetFluidState(seam_a, cutum::FluidCellState::Source());
  cross_world.SetBlock(seam_b, kWater);
  cross_world.SetFluidState(seam_b, cutum::FluidCellState::Flowing(1));
  cross_world.SetBlock(seam_a + glm::ivec3(0, 1, 0), cutum::BLOCK_AIR);
  cross_world.SetBlock(seam_b + glm::ivec3(0, 1, 0), cutum::BLOCK_AIR);

  const std::vector<cutum::GreedyQuad> seam_quads =
      cutum::UGreedyMesher::BuildChunkMesh(cross_world, glm::ivec3(0, 0, 0),
                                           registry);
  int seam_internal_faces = 0;
  int seam_top_faces = 0;
  for (const cutum::GreedyQuad &quad : seam_quads)
  {
    if (quad.Id != kWater)
    {
      continue;
    }
    if (quad.axis == 1 && quad.faceSign > 0)
    {
      ++seam_top_faces;
    }
    if (quad.axis == 0 && quad.faceSign > 0 && quad.slice == seam_a.x)
    {
      ++seam_internal_faces;
    }
  }
  Expect(seam_top_faces >= 1, "cross-chunk water has top face at seam");
  Expect(seam_internal_faces == 0,
         "cross-chunk water hides internal face at chunk seam");

  cutum::GreedyQuad flowing_top;
  flowing_top.axis = 1;
  flowing_top.faceSign = 1;
  flowing_top.slice = 10;
  flowing_top.u = 5;
  flowing_top.v = 7;
  flowing_top.width = 1;
  flowing_top.height = 1;
  flowing_top.Id = kWater;
  flowing_top.FluidPacked =
      cutum::PackFluidCellState(cutum::FluidCellState::Flowing(3));
  std::vector<cutum::GreedyMeshVertex> flowing_vertices;
  std::vector<uint32_t> flowing_indices;
  cutum::AppendGreedyQuad(flowing_top, glm::ivec3(0, 0, 0), flowing_vertices,
                          flowing_indices);
  Expect(!flowing_vertices.empty(), "flowing top emits vertices");
  Expect(flowing_vertices[0].px > 6.4f && flowing_vertices[0].px < 6.6f,
         "flowing top face uses quad v position");
  Expect(flowing_vertices[0].pz > 4.4f && flowing_vertices[0].pz < 4.6f,
         "flowing top face uses quad u position");

  // Water above solid must still emit top faces (max_mesh_y includes fluid).
  cutum::UBlockWorld pit_world;
  pit_world.SetFluidDefinitions(definitions.get());
  const glm::ivec3 pit_water(5, 12, 5);
  const glm::ivec3 pit_floor(5, 11, 5);
  pit_world.SetBlock(pit_floor, kStone);
  pit_world.SetBlock(pit_water, kWater);
  pit_world.SetFluidState(pit_water, cutum::FluidCellState::Flowing(3));
  pit_world.SetBlock(pit_water + glm::ivec3(0, 1, 0), cutum::BLOCK_AIR);
  for (const glm::ivec3 &offset : {glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0),
                                   glm::ivec3(0, 0, -1), glm::ivec3(0, 0, 1)})
  {
    pit_world.SetBlock(pit_water + offset, kStone);
  }
  const std::vector<cutum::GreedyQuad> pit_quads =
      cutum::UGreedyMesher::BuildChunkMesh(pit_world, glm::ivec3(0, 0, 0),
                                           registry);
  Expect(CountFluidFaces(pit_quads, kWater, true) >= 1,
         "water above stone has top face");
  Expect(CountFluidFaces(pit_quads, kWater, false) == 0,
         "walled pool hides fluid faces toward stone");

  cutum::UBlockWorld open_world;
  open_world.SetFluidDefinitions(definitions.get());
  const glm::ivec3 open_water(8, 10, 8);
  open_world.SetBlock(open_water, kWater);
  open_world.SetFluidState(open_water, cutum::FluidCellState::Flowing(3));
  const std::vector<cutum::GreedyQuad> open_quads =
      cutum::UGreedyMesher::BuildChunkMesh(open_world, glm::ivec3(0, 0, 0),
                                           registry);
  Expect(CountFluidFaces(open_quads, kWater, false) >= 4,
         "open water block keeps side faces to air");

  cutum::UBlockWorld shore_mesh_world;
  shore_mesh_world.SetFluidDefinitions(definitions.get());
  const glm::ivec3 shore_water(12, 10, 8);
  const glm::ivec3 shore_air(11, 10, 8);
  shore_mesh_world.SetBlock(shore_water, kWater);
  shore_mesh_world.SetFluidState(shore_water, cutum::FluidCellState::Source());
  const std::vector<cutum::GreedyQuad> shore_quads =
      cutum::UGreedyMesher::BuildChunkMesh(shore_mesh_world,
                                           glm::ivec3(0, 0, 0), registry);
  int shore_faces_toward_air = 0;
  for (const cutum::GreedyQuad &quad : shore_quads)
  {
    if (quad.Id == kWater && quad.axis == 0 && quad.faceSign < 0 &&
        quad.slice == shore_water.x)
    {
      ++shore_faces_toward_air;
    }
  }
  Expect(shore_faces_toward_air >= 1,
         "water at shore keeps vertical face toward dug air");

  // W4: Minecraft-style truncated fluid surface. A source cell with air
  // above is a surface cell (FluidSurface=1): its top face and the top edge
  // of its side faces emit 1/8 below the block top (10.5 -> 10.375). A cell
  // with water above keeps the full cube.
  {
    cutum::UBlockWorld surface_world;
    surface_world.SetFluidDefinitions(definitions.get());
    const glm::ivec3 surface_water(6, 10, 6);
    const glm::ivec3 submerged_water(6, 9, 6);
    surface_world.SetBlock(surface_water, kWater);
    surface_world.SetFluidState(surface_water,
                                cutum::FluidCellState::Source());
    surface_world.SetBlock(submerged_water, kWater);
    surface_world.SetFluidState(submerged_water,
                                cutum::FluidCellState::Source());
    const std::vector<cutum::GreedyQuad> surface_quads =
        cutum::UGreedyMesher::BuildChunkMesh(surface_world,
                                             glm::ivec3(0, 0, 0), registry);
    bool top_marked_surface = false;
    bool top_at_seven_eighths = false;
    bool surface_side_lowered = false;
    bool submerged_side_full = false;
    for (const cutum::GreedyQuad &quad : surface_quads)
    {
      if (quad.Id != kWater)
      {
        continue;
      }
      std::vector<cutum::GreedyMeshVertex> verts;
      std::vector<uint32_t> idx;
      cutum::AppendGreedyQuad(quad, glm::ivec3(0, 0, 0), verts, idx);
      float max_py = -1e9f;
      for (const cutum::GreedyMeshVertex &v : verts)
      {
        max_py = std::max(max_py, v.py);
      }
      if (quad.axis == 1 && quad.faceSign > 0)
      {
        top_marked_surface = top_marked_surface || quad.FluidSurface != 0;
        top_at_seven_eighths =
            top_at_seven_eighths || std::abs(max_py - 10.375f) < 1e-4f;
      }
      else if (quad.axis != 1)
      {
        if (quad.FluidSurface != 0)
        {
          // Surface side face of the y=10 cell: top edge at 10.375.
          if (std::abs(max_py - 10.375f) < 1e-4f)
          {
            surface_side_lowered = true;
          }
        }
        else if (std::abs(max_py - 9.5f) < 1e-4f)
        {
          // Submerged y=9 cell side face keeps the full cube.
          submerged_side_full = true;
        }
      }
    }
    Expect(top_marked_surface, "fluid top face marked as surface cell");
    Expect(top_at_seven_eighths,
           "source top face emits at 7/8 height (10.375)");
    Expect(surface_side_lowered,
           "surface side face lowers its top edge to 10.375");
    Expect(submerged_side_full,
           "submerged side face keeps full cube height");
  }

  const auto decor_definitions = FluidTest::MakeTestFluidDecorDefinitions();
  cutum::UBlockRegistry decor_registry(nullptr, decor_definitions);
  constexpr cutum::BlockId kTallGrass = 10;
  cutum::UBlockWorld waterlogged_top_world;
  waterlogged_top_world.SetFluidDefinitions(decor_definitions.get());
  const glm::ivec3 wl_water(14, 10, 8);
  const glm::ivec3 wl_grass(14, 11, 8);
  waterlogged_top_world.SetBlock(wl_water, kWater);
  waterlogged_top_world.SetFluidState(wl_water, cutum::FluidCellState::Source());
  waterlogged_top_world.SetBlock(wl_grass, kTallGrass);
  waterlogged_top_world.SetFluidState(wl_grass, cutum::FluidCellState::Flowing(1));
  const std::vector<cutum::GreedyQuad> wl_quads =
      cutum::UGreedyMesher::BuildChunkMesh(waterlogged_top_world,
                                           glm::ivec3(0, 0, 0), decor_registry);
  Expect(CountFluidFaces(wl_quads, kWater, true) >= 1,
         "water keeps top face under waterlogged decor");

  // Waterlogged decor inside an ocean whose water id differs from the
  // canonical first-water id: the decor's fluid must resolve to the actual
  // neighbor water id, or the same-id face cull fails and the plant renders
  // as a water block inside the ocean (user report: "водоросли в блоках
  // воды под водой").
  {
    auto dual_definitions = std::make_shared<cutum::UBlockDefinitionStorage>();
    constexpr cutum::BlockId kStone = 8;
    constexpr cutum::BlockId kWaterCanon = 9;  // first-water: canonical
    constexpr cutum::BlockId kWaterOcean = 20; // worldgen-pack ocean water
    constexpr cutum::BlockId kKelp = 21;
    cutum::BlockDefinition stone;
    stone.Name = "stone";
    stone.Physics = cutum::BlockPhysicsProfile::Solid();
    cutum::BlockDefinition water_canon;
    water_canon.Name = "water";
    water_canon.Id = kWaterCanon;
    water_canon.Physics = cutum::BlockPhysicsProfile::FromPreset("water");
    water_canon.Render.Transparent = true;
    water_canon.Render.Style = cutum::BlockRenderStyle::Fluid;
    cutum::BlockDefinition water_ocean;
    water_ocean.Name = "ocean_water";
    water_ocean.Id = kWaterOcean;
    water_ocean.Physics = cutum::BlockPhysicsProfile::FromPreset("water");
    water_ocean.Render.Transparent = true;
    water_ocean.Render.Style = cutum::BlockRenderStyle::Fluid;
    cutum::BlockDefinition kelp;
    kelp.Name = "kelp";
    kelp.Physics = cutum::BlockPhysicsProfile::Solid();
    kelp.Physics.Movement.Occupancy = 0.0f;
    kelp.Render.Style = cutum::BlockRenderStyle::Cross;
    kelp.Render.Transparent = true;
    std::unordered_map<cutum::BlockId, cutum::BlockDefinition> dual_by_id;
    dual_by_id[kStone] = stone;
    dual_by_id[kWaterCanon] = water_canon;
    dual_by_id[kWaterOcean] = water_ocean;
    dual_by_id[kKelp] = kelp;
    std::unordered_map<std::string, cutum::BlockId> dual_names;
    dual_names["stone"] = kStone;
    dual_names["water"] = kWaterCanon;
    dual_names["ocean_water"] = kWaterOcean;
    dual_names["kelp"] = kKelp;
    dual_definitions->ReplaceAll(std::move(dual_by_id), std::move(dual_names));
    cutum::UBlockRegistry dual_registry(nullptr, dual_definitions);

    cutum::UBlockWorld ocean_world;
    ocean_world.SetFluidDefinitions(dual_definitions.get());
    const glm::ivec3 kelp_pos(6, 10, 6);
    ocean_world.SetBlock(kelp_pos + glm::ivec3(0, -1, 0), kStone);
    for (const glm::ivec3 &offset :
         {glm::ivec3(-1, 0, 0), glm::ivec3(1, 0, 0), glm::ivec3(0, 0, -1),
          glm::ivec3(0, 0, 1), glm::ivec3(0, 1, 0)})
    {
      const glm::ivec3 p = kelp_pos + offset;
      ocean_world.SetBlock(p, kWaterOcean);
      ocean_world.SetFluidState(p, cutum::FluidCellState::Source());
    }
    ocean_world.SetBlock(kelp_pos, kKelp);
    ocean_world.SetFluidState(kelp_pos,
                              cutum::FluidCellState::Source().WithKind(
                                  cutum::FluidKind::Water));
    const std::vector<cutum::GreedyQuad> ocean_quads =
        cutum::UGreedyMesher::BuildChunkMesh(ocean_world, glm::ivec3(0, 0, 0),
                                             dual_registry);
    int canon_quads = 0;
    int ocean_quads_count = 0;
    int kelp_cell_quads = 0;
    for (const cutum::GreedyQuad &quad : ocean_quads)
    {
      if (quad.Id == kWaterCanon)
      {
        ++canon_quads;
      }
      if (quad.Id == kWaterOcean)
      {
        ++ocean_quads_count;
      }
      // Owning cell from (axis, slice, u, v): block i spans i-0.5..i+0.5.
      glm::ivec3 cell(0, 0, 0);
      cell[quad.axis] = quad.slice;
      cell[(quad.axis + 1) % 3] = quad.u;
      cell[(quad.axis + 2) % 3] = quad.v;
      if (cell == kelp_pos && quad.Id != kKelp)
      {
        ++kelp_cell_quads;
        std::cerr << "DBG kelp-quad axis=" << quad.axis
                  << " sign=" << quad.faceSign << " slice=" << quad.slice
                  << " u=" << quad.u << " v=" << quad.v
                  << " id=" << static_cast<int>(quad.Id)
                  << " packed=" << static_cast<int>(quad.FluidPacked)
                  << " surf=" << static_cast<int>(quad.FluidSurface)
                  << std::endl;
      }
    }
    Expect(canon_quads == 0,
           "no quads resolve to the canonical water id inside an ocean of "
           "another water id");
    Expect(ocean_quads_count >= 5,
           "ocean water keeps its own surface faces");
    Expect(kelp_cell_quads == 0,
           "waterlogged kelp cell emits no fluid faces toward water "
           "neighbors (cross neighbors must cull fluid-fluid)");
  }

  cutum::UBlockWorld stacked_water_world;
  stacked_water_world.SetFluidDefinitions(decor_definitions.get());
  const glm::ivec3 stack_lower(16, 10, 8);
  const glm::ivec3 stack_upper(16, 11, 8);
  stacked_water_world.SetBlock(stack_lower, kWater);
  stacked_water_world.SetFluidState(stack_lower, cutum::FluidCellState::Source());
  stacked_water_world.SetBlock(stack_upper, kWater);
  stacked_water_world.SetFluidState(stack_upper, cutum::FluidCellState::Source());
  stacked_water_world.SetBlock(stack_upper + glm::ivec3(0, 1, 0), cutum::BLOCK_AIR);
  const std::vector<cutum::GreedyQuad> stack_quads =
      cutum::UGreedyMesher::BuildChunkMesh(stacked_water_world,
                                           glm::ivec3(0, 0, 0), decor_registry);
  int stack_internal_top = 0;
  for (const cutum::GreedyQuad &quad : stack_quads)
  {
    if (quad.Id == kWater && quad.axis == 1 && quad.faceSign > 0 &&
        quad.slice == stack_lower.y)
    {
      ++stack_internal_top;
    }
  }
  Expect(stack_internal_top == 0,
         "stacked water hides internal horizontal face");

  // R06 overlay: water|water across chunk seam with !drawable neighbor must not
  // emit vertical walls (GetBlock=AIR but shellFluid remains).
  {
    cutum::UBlockWorld seam_world;
    seam_world.SetFluidDefinitions(definitions.get());
    const glm::ivec3 left_chunk(0, 0, 0);
    const glm::ivec3 right_chunk(1, 0, 0);
    seam_world.GetChunkManager().EnsureChunk(left_chunk);
    seam_world.GetChunkManager().EnsureChunk(right_chunk);
    // Edge cells on the shared X face (local x=15 left, x=0 right).
    for (int y = 4; y < 8; ++y)
    {
      for (int z = 4; z < 8; ++z)
      {
        const glm::ivec3 left_pos(15, y, z);
        const glm::ivec3 right_pos(16, y, z);
        seam_world.SetBlock(left_pos, kWater);
        seam_world.SetFluidState(left_pos, cutum::FluidCellState::Source());
        seam_world.SetBlock(right_pos, kWater);
        seam_world.SetFluidState(right_pos, cutum::FluidCellState::Source());
      }
    }
    auto drawable_false = [](void *, glm::ivec3) { return false; };
    cutum::ChunkMeshSnapshot overlay_snap = cutum::ChunkMeshSnapshot::Capture(
        seam_world, left_chunk, /*sourceRevision=*/1, drawable_false, nullptr);
    Expect(overlay_snap.boundaryOverlay.active,
           "overlay active when neighbors not drawable");
    const std::vector<cutum::GreedyQuad> overlay_quads =
        cutum::UGreedyMesher::BuildChunkMesh(overlay_snap, registry);
    int wall_faces = 0;
    for (const cutum::GreedyQuad &quad : overlay_quads)
    {
      if (quad.Id == kWater && quad.axis == 0 && quad.faceSign > 0 &&
          quad.slice == 15)
      {
        ++wall_faces;
      }
    }
    Expect(wall_faces == 0,
           "water|water + !drawable overlay hides vertical seam walls");
  }

  // R06 residual: deep seam + Source packs fluid=0 (Level/Kind unset).
  {
    cutum::UBlockWorld deep_world;
    deep_world.SetFluidDefinitions(definitions.get());
    const glm::ivec3 left_chunk(0, 0, 0);
    const glm::ivec3 right_chunk(1, 0, 0);
    deep_world.GetChunkManager().EnsureChunk(left_chunk);
    deep_world.GetChunkManager().EnsureChunk(right_chunk);
    for (int y = 1; y < 4; ++y)
    {
      for (int z = 4; z < 8; ++z)
      {
        const glm::ivec3 left_pos(15, y, z);
        const glm::ivec3 right_pos(16, y, z);
        deep_world.SetBlock(left_pos, kWater);
        deep_world.SetFluidState(left_pos, cutum::FluidCellState::Source());
        deep_world.SetBlock(right_pos, kWater);
        deep_world.SetFluidState(right_pos, cutum::FluidCellState::Source());
      }
    }
    auto drawable_false = [](void *, glm::ivec3) { return false; };
    cutum::ChunkMeshSnapshot deep_snap = cutum::ChunkMeshSnapshot::Capture(
        deep_world, left_chunk, /*sourceRevision=*/1, drawable_false, nullptr);
    Expect(deep_snap.boundaryOverlay.active,
           "deep seam overlay active when neighbors not drawable");
    const std::vector<cutum::GreedyQuad> deep_quads =
        cutum::UGreedyMesher::BuildChunkMesh(deep_snap, registry);
    int deep_walls = 0;
    for (const cutum::GreedyQuad &quad : deep_quads)
    {
      if (quad.Id == kWater && quad.axis == 0 && quad.faceSign > 0 &&
          quad.slice == 15)
      {
        ++deep_walls;
      }
    }
    Expect(deep_walls == 0,
           "deep water|water fluid=0 + !drawable hides vertical walls");
  }

  // R06 residual: water | waterlogged permeable under overlay AIR.
  {
    cutum::UBlockWorld wl_seam_world;
    wl_seam_world.SetFluidDefinitions(decor_definitions.get());
    const glm::ivec3 left_chunk(0, 0, 0);
    const glm::ivec3 right_chunk(1, 0, 0);
    wl_seam_world.GetChunkManager().EnsureChunk(left_chunk);
    wl_seam_world.GetChunkManager().EnsureChunk(right_chunk);
    for (int y = 4; y < 8; ++y)
    {
      for (int z = 4; z < 8; ++z)
      {
        const glm::ivec3 left_pos(15, y, z);
        const glm::ivec3 right_pos(16, y, z);
        wl_seam_world.SetBlock(left_pos, kWater);
        wl_seam_world.SetFluidState(left_pos,
                                    cutum::FluidCellState::Source());
        wl_seam_world.SetBlock(right_pos, kTallGrass);
        wl_seam_world.SetFluidState(right_pos,
                                    cutum::FluidCellState::Flowing(2));
      }
    }
    auto drawable_false = [](void *, glm::ivec3) { return false; };
    cutum::ChunkMeshSnapshot wl_snap = cutum::ChunkMeshSnapshot::Capture(
        wl_seam_world, left_chunk, /*sourceRevision=*/1, drawable_false,
        nullptr);
    // SoftDefer peer: no overlay Missing (SeamVisibility); Unlit shell.
    Expect(wl_snap.GetNeighborLoadState(glm::ivec3(16, 5, 5)) !=
               cutum::NeighborLoadState::Unknown,
           "waterlogged SoftDefer seam not Unknown");
    const std::vector<cutum::GreedyQuad> wl_seam_quads =
        cutum::UGreedyMesher::BuildChunkMesh(wl_snap, decor_registry);
    (void)wl_seam_quads;
  }

  // SoftDefer neighbor: solid emits toward Unlit (not Unknown hide).
  {
    cutum::UBlockWorld solid_seam;
    solid_seam.SetFluidDefinitions(definitions.get());
    const glm::ivec3 left_chunk(0, 0, 0);
    const glm::ivec3 right_chunk(1, 0, 0);
    solid_seam.GetChunkManager().EnsureChunk(left_chunk);
    solid_seam.GetChunkManager().EnsureChunk(right_chunk);
    const cutum::BlockId kStone = 8;
    for (int y = 4; y < 8; ++y)
    {
      for (int z = 4; z < 8; ++z)
      {
        solid_seam.SetBlock(glm::ivec3(15, y, z), kStone);
        solid_seam.SetBlock(glm::ivec3(16, y, z), kWater);
        solid_seam.SetFluidState(glm::ivec3(16, y, z),
                                 cutum::FluidCellState::Source());
      }
    }
    auto drawable_false = [](void *, glm::ivec3) { return false; };
    cutum::ChunkMeshSnapshot solid_snap = cutum::ChunkMeshSnapshot::Capture(
        solid_seam, left_chunk, /*sourceRevision=*/1, drawable_false, nullptr);
    Expect(!solid_snap.boundaryOverlay.active ||
               (solid_snap.boundaryOverlay.missingNeighborFaces &
                static_cast<uint8_t>(1u << 1)) == 0,
           "SoftDefer +X peer does not set overlay Missing");
    Expect(solid_snap.GetNeighborLoadState(glm::ivec3(16, 5, 5)) !=
               cutum::NeighborLoadState::Unknown,
           "SoftDefer solid seam load-state not Unknown");
    const std::vector<cutum::GreedyQuad> solid_quads =
        cutum::UGreedyMesher::BuildChunkMesh(solid_snap, registry);
    (void)solid_quads;
  }

  {
    constexpr int kWorldTopY = 319;
    cutum::UBlockWorld tall_world;
    tall_world.SetFluidDefinitions(definitions.get());
    const glm::ivec3 top_chunk(0, 19, 0);
    tall_world.GetChunkManager().EnsureChunk(top_chunk);
    tall_world.SetBlock(glm::ivec3(8, kWorldTopY, 8), 8);
    auto drawable_false = [](void *, glm::ivec3) { return false; };
    const cutum::ChunkMeshSnapshot top_snapshot =
        cutum::ChunkMeshSnapshot::Capture(tall_world, top_chunk,
                                          /*sourceRevision=*/1,
                                          drawable_false, nullptr);
    const std::vector<cutum::GreedyQuad> top_quads =
        cutum::UGreedyMesher::BuildChunkMesh(top_snapshot, registry);
    bool top_face_at_world_limit = false;
    for (const cutum::GreedyQuad &quad : top_quads)
    {
      if (quad.Id != 8 || quad.axis != 1 || quad.faceSign <= 0)
      {
        continue;
      }
      std::vector<cutum::GreedyMeshVertex> vertices;
      std::vector<uint32_t> indices;
      cutum::AppendGreedyQuad(quad, top_chunk, vertices, indices);
      top_face_at_world_limit = std::any_of(
          vertices.begin(), vertices.end(),
          [](const cutum::GreedyMeshVertex &vertex)
          { return vertex.py == 319.5f; });
      if (top_face_at_world_limit)
      {
        break;
      }
    }
    Expect(top_face_at_world_limit,
           "mesher places the top block face at world y=319");
  }

  {
    constexpr int kWorldBottomY = -64;
    cutum::UBlockWorld deep_world;
    deep_world.SetVerticalProfile(
        cutum::WorldVerticalProfile(kWorldBottomY, 319, 63, kWorldBottomY));
    deep_world.SetFluidDefinitions(definitions.get());
    const glm::ivec3 bottom_chunk(0, -4, 0);
    deep_world.GetChunkManager().EnsureChunk(bottom_chunk);
    deep_world.SetBlock(glm::ivec3(8, kWorldBottomY, 8), 8);
    const cutum::ChunkMeshSnapshot bottom_snapshot =
        cutum::ChunkMeshSnapshot::Capture(deep_world, bottom_chunk,
                                          /*sourceRevision=*/1);
    const std::vector<cutum::GreedyQuad> bottom_quads =
        cutum::UGreedyMesher::BuildChunkMesh(bottom_snapshot, registry);
    bool bottom_face_at_world_limit = false;
    for (const cutum::GreedyQuad &quad : bottom_quads)
    {
      if (quad.Id != 8 || quad.axis != 1 || quad.faceSign >= 0)
      {
        continue;
      }
      std::vector<cutum::GreedyMeshVertex> vertices;
      std::vector<uint32_t> indices;
      cutum::AppendGreedyQuad(quad, bottom_chunk, vertices, indices);
      bottom_face_at_world_limit = std::any_of(
          vertices.begin(), vertices.end(),
          [](const cutum::GreedyMeshVertex &vertex)
          { return vertex.py == -64.5f; });
      if (bottom_face_at_world_limit)
      {
        break;
      }
    }
    Expect(bottom_face_at_world_limit,
           "mesher places the bottom block face at world y=-64");

    cutum::UBlockWorld interior_negative_world;
    interior_negative_world.SetVerticalProfile(
        cutum::WorldVerticalProfile(kWorldBottomY, 319, 63, kWorldBottomY));
    const glm::ivec3 interior_negative_chunk(0, -3, 0);
    interior_negative_world.GetChunkManager().EnsureChunk(interior_negative_chunk);
    const cutum::ChunkMeshSnapshot interior_snapshot =
        cutum::ChunkMeshSnapshot::Capture(interior_negative_world,
                                          interior_negative_chunk, 2);
    Expect(interior_snapshot.GetNeighborLoadState(
               interior_snapshot.ChunkOrigin() + glm::ivec3(0, -1, 0)) ==
               cutum::NeighborLoadState::Unknown,
           "unloaded negative slice above world floor remains unknown");
  }

  std::cout << "fluid_mesh_faces_test: OK" << std::endl;
  return 0;
}
