#include "Gui/Core/GuiOwnerAction.h"
#include "Gui/Widgets/WorldGenSettingsForm.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiCheckbox.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiListView.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiSliderField.h"
#include "Gui/Widgets/GuiTextInput.h"
#include "WorldGen/Core/WorldGeneratorDescriptor.h"

namespace cutum
{

UGuiLabel *UWorldGenSettingsForm::AddLabel(UGuiPanel &panel,
                                           const std::string &text)
{
  auto label = std::make_unique<UGuiLabel>(Theme, text);
  UGuiLabel *raw = label.get();
  panel.AddChild(std::move(label));
  return raw;
}

UGuiLabel *UWorldGenSettingsForm::AddSectionLabel(UGuiPanel &panel,
                                                  const std::string &text)
{
  auto label = std::make_unique<UGuiLabel>(Theme, text);
  label->SetUseSecondaryColor(true);
  UGuiLabel *raw = label.get();
  panel.AddChild(std::move(label));
  return raw;
}

UGuiSliderField *UWorldGenSettingsForm::AddSlider(UGuiPanel &panel,
                                                  const std::string &label,
                                                  UGuiLabel *&labelOut,
                                                  float min, float max,
                                                  float step, int decimals)
{
  labelOut = AddLabel(panel, label);
  auto field = std::make_unique<UGuiSliderField>(Theme, Tr("Reset"));
  UGuiSliderField *raw = field.get();
  raw->Configure(min, max, step, decimals);
  panel.AddChild(std::move(field));
  return raw;
}

UGuiCheckbox *UWorldGenSettingsForm::AddCheckbox(
    UGuiPanel &panel, const std::string &label,
    std::function<void(bool)> onChanged)
{
  auto box = std::make_unique<UGuiCheckbox>(Theme, label);
  UGuiCheckbox *raw = box.get();
  if (onChanged)
  {
    raw->SetOnChanged(std::move(onChanged));
  }
  panel.AddChild(std::move(box));
  return raw;
}

void UWorldGenSettingsForm::AddBasicWidgetsTo(UGuiPanel &panel)
{
  GeneratorCaption = AddLabel(panel, Tr("Generator:"));
  auto genList = std::make_unique<UGuiListView>(Theme);
  GeneratorList = genList.get();
  std::vector<std::string> names;
  for (size_t i = 0; i < UWorldGeneratorRegistry::Count(); ++i)
  {
    names.push_back(UWorldGeneratorRegistry::Get(i).DisplayName);
  }
  genList->SetItems(std::move(names));
  genList->SetVisibleRowCount(4);
  genList->SetSelectedIndex(
      UWorldGeneratorRegistry::IndexOf(FormSettings.Generator));
  genList->SetOnSelectionChanged(
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, int index)
                           { self->OnGeneratorSelected(index); }});
  panel.AddChild(std::move(genList));

  GeneratorDescLabel = AddLabel(panel, "");
  GeneratorDescLabel->SetUseSecondaryColor(true);

  PresetLabel = AddLabel(panel, Tr("Preset:"));
  auto presetList = std::make_unique<UGuiListView>(Theme);
  PresetList = presetList.get();
  presetList->SetItems({Tr("Balanced"), Tr("Realistic"),
                        Tr("Sparse structures"), Tr("Smooth terrain")});
  presetList->SetVisibleRowCount(4);
  presetList->SetSelectedIndex(0);
  presetList->SetOnSelectionChanged(
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, int index)
                           { self->OnPresetSelected(index); }});
  panel.AddChild(std::move(presetList));

  SeedLabel = AddLabel(panel, Tr("World seed:"));
  auto seedIn = std::make_unique<UGuiTextInput>(Theme);
  SeedInput = seedIn.get();
  seedIn->SetPlaceholder(Tr("Empty = random"));
  seedIn->SetText(std::to_string(FormSettings.Seed));
  panel.AddChild(std::move(seedIn));

  FlatYField =
      AddSlider(panel, Tr("Flat surface Y:"), FlatYLabel, 1.f, 15.f, 1.f, 0);

  TreesBox = AddCheckbox(
      panel, Tr("Trees"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v)
                           { self->FormSettings.EnableTrees = v; }});
  StructuresBox = AddCheckbox(
      panel, Tr("Structures"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v)
                           { self->FormSettings.EnableStructures = v; }});
  SettlementsBox = AddCheckbox(
      panel, Tr("Settlements & POIs"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v)
                           { self->FormSettings.EnableSettlements = v; }});
  StructureGridV2Box = AddCheckbox(
      panel, Tr("Structure Grid v2"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v)
                           { self->FormSettings.StructureGridV2 = v; }});
  CavesBox = AddCheckbox(
      panel, Tr("Caves"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v)
                           { self->FormSettings.EnableCaves = v; }});
  OresBox = AddCheckbox(
      panel, Tr("Ores"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v)
                           { self->FormSettings.EnableOres = v; }});
  WaterBox = AddCheckbox(
      panel, Tr("Fill water (oceans, lakes)"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v)
                           { self->FormSettings.FillWater = v; }});
}

void UWorldGenSettingsForm::AddAdvancedWidgetsTo(UGuiPanel &panel)
{
  auto resetBtn = std::make_unique<UGuiButton>(Theme, Tr("Reset to preset"));
  ResetPresetButton = resetBtn.get();
  resetBtn->SetOnClick(
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self)
                           { self->ResetAllToPreset(); }});
  panel.AddChild(std::move(resetBtn));

  // ---- Terrain & Density -----------------------------------------------
  TerrainSectionLabel = AddSectionLabel(panel, Tr("Terrain & Density"));
  TerrainRoughnessField = AddSlider(panel, Tr("Terrain roughness:"),
                                    TerrainRoughnessLabel, 0.25f, 2.f, 0.05f, 2);
  TerrainErosionField = AddSlider(panel, Tr("Terrain erosion:"),
                                  TerrainErosionLabel, 0.f, 1.f, 0.01f, 2);
  VegetationDensityField = AddSlider(panel, Tr("Vegetation density:"),
                                     VegetationDensityLabel, 0.f, 2.f, 0.05f, 2);
  StructureDensityField = AddSlider(panel, Tr("Structure density:"),
                                    StructureDensityLabel, 0.f, 2.f, 0.05f, 2);
  DecorationDensityField = AddSlider(panel, Tr("Decoration density:"),
                                     DecorationDensityLabel, 0.f, 2.f, 0.05f, 2);
  OreDensityField =
      AddSlider(panel, Tr("Ore density:"), OreDensityLabel, 0.f, 2.f, 0.05f, 2);
  SeaLevelField =
      AddSlider(panel, Tr("Sea level:"), SeaLevelLabel, 16.f, 160.f, 1.f, 0);
  MaxHeightField =
      AddSlider(panel, Tr("Max height:"), MaxHeightLabel, 96.f, 319.f, 1.f, 0);
  BedrockTopYField = AddSlider(panel, Tr("Bedrock top Y:"), BedrockTopYLabel,
                               -64.f, -48.f, 1.f, 0);
  GroundCoverBox = AddCheckbox(
      panel, Tr("Ground cover"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v)
                           { self->FormSettings.EnableGroundCover = v; }});
  DecorationBox = AddCheckbox(
      panel, Tr("Decoration"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v)
                           { self->FormSettings.EnableDecoration = v; }});

  // ---- Biomes ----------------------------------------------------------
  BiomesSectionLabel = AddSectionLabel(panel, Tr("Biomes"));
  BiomeBlendField = AddSlider(panel, Tr("Biome blend radius:"), BiomeBlendLabel,
                              0.f, 16.f, 1.f, 0);
  BiomeForestField = AddSlider(panel, Tr("Forest biome weight:"),
                               BiomeForestLabel, 0.f, 2.f, 0.05f, 2);
  BiomeDesertField = AddSlider(panel, Tr("Desert biome weight:"),
                               BiomeDesertLabel, 0.f, 2.f, 0.05f, 2);
  BiomePlainsField = AddSlider(panel, Tr("Plains biome weight:"),
                               BiomePlainsLabel, 0.f, 2.f, 0.05f, 2);
  BiomeHillsField = AddSlider(panel, Tr("Hills biome weight:"), BiomeHillsLabel,
                              0.f, 2.f, 0.05f, 2);
  BiomeTundraField = AddSlider(panel, Tr("Tundra biome weight:"),
                               BiomeTundraLabel, 0.f, 2.f, 0.05f, 2);

  // ---- Caves, Ravines & Fluids -----------------------------------------
  CavesFluidsSectionLabel =
      AddSectionLabel(panel, Tr("Caves, Ravines & Fluids"));
  CaveMinYField =
      AddSlider(panel, Tr("Cave min Y:"), CaveMinYLabel, -64.f, 120.f, 1.f, 0);
  CaveMaxDepthField = AddSlider(panel, Tr("Cave max depth below surface:"),
                                CaveMaxDepthLabel, 0.f, 96.f, 1.f, 0);
  RavinesBox = AddCheckbox(
      panel, Tr("Ravines (shallow dells)"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v)
                           { self->FormSettings.Ravines.enabled = v; }});
  RavineRarityField = AddSlider(panel, Tr("Ravine rarity (higher = rarer):"),
                                RavineRarityLabel, 100.f, 2000.f, 50.f, 0);
  RavineAquaticMaxDepthField =
      AddSlider(panel, Tr("Ravine max depth in water:"),
                RavineAquaticMaxDepthLabel, 0.f, 16.f, 1.f, 0);
  RavineFillWaterBox = AddCheckbox(
      panel, Tr("Fill ravines with water"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v)
                           { self->FormSettings.Ravines.fillWater = v; }});
  LavaBox = AddCheckbox(
      panel, Tr("Fill lava"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v)
                           { self->FormSettings.FillLava = v; }});
  FireBox = AddCheckbox(
      panel, Tr("Fill fire"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v)
                           { self->FormSettings.FillFire = v; }});

  // ---- Engine & Compatibility ------------------------------------------
  EngineSectionLabel = AddSectionLabel(panel, Tr("Engine & Compatibility"));
  WorldGenPackIdLabel = AddLabel(panel, Tr("Worldgen pack:"));
  PackInfos = UWorldGenPack::ListPackInfos();
  std::vector<std::string> pack_items;
  pack_items.reserve(PackInfos.size());
  for (const WorldGenPackInfo &info : PackInfos)
  {
    pack_items.push_back(info.Id);
  }
  if (pack_items.empty())
  {
    pack_items.push_back(FormSettings.WorldGenPackId.empty()
                             ? "default"
                             : FormSettings.WorldGenPackId);
    PackInfos.push_back({pack_items.front(), ""});
  }
  auto packList = std::make_unique<UGuiListView>(Theme);
  WorldGenPackList = packList.get();
  packList->SetItems(std::move(pack_items));
  packList->SetVisibleRowCount(3);
  int pack_selected = 0;
  for (size_t i = 0; i < PackInfos.size(); ++i)
  {
    if (PackInfos[i].Id == FormSettings.WorldGenPackId)
    {
      pack_selected = static_cast<int>(i);
      break;
    }
  }
  packList->SetSelectedIndex(pack_selected);
  packList->SetOnSelectionChanged(
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, int index)
                           { self->OnWorldGenPackSelected(index); }});
  panel.AddChild(std::move(packList));
  WorldGenPackDescLabel = AddLabel(panel, "");
  WorldGenPackDescLabel->SetUseSecondaryColor(true);
  RefreshWorldGenPackDescription();

  TerrainBackendLabel = AddLabel(panel, Tr("Terrain backend:"));
  auto backendList = std::make_unique<UGuiListView>(Theme);
  TerrainBackendList = backendList.get();
  backendList->SetItems({Tr("Heightmap (legacy)"), Tr("3D density")});
  backendList->SetVisibleRowCount(2);
  backendList->SetSelectedIndex(
      FormSettings.TerrainBackendMode == TerrainBackend::Density3D ? 1 : 0);
  backendList->SetOnSelectionChanged(
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, int index)
                           { self->OnTerrainBackendSelected(index); }});
  panel.AddChild(std::move(backendList));

  CaveThresholdField = AddSlider(panel, Tr("Cave threshold (legacy):"),
                                 CaveThresholdLabel, 0.f, 1.f, 0.01f, 2);
  CaveScaleField = AddSlider(panel, Tr("Cave noise scale (legacy):"),
                             CaveScaleLabel, 0.01f, 0.2f, 0.005f, 3);
  CaveStyleLabel = AddLabel(panel, Tr("Cave style (legacy):"));
  auto caveStyle = std::make_unique<UGuiListView>(Theme);
  CaveStyleList = caveStyle.get();
  caveStyle->SetItems({Tr("Noise"), Tr("Worm")});
  caveStyle->SetVisibleRowCount(2);
  caveStyle->SetSelectedIndex(
      FormSettings.Caves.style == CaveStyle::Worm ? 1 : 0);
  panel.AddChild(std::move(caveStyle));

  TerrainQualityLabel = AddLabel(panel, Tr("Terrain quality:"));
  UnifiedHeightFieldBox = AddCheckbox(
      panel, Tr("Unified height field (legacy)"),
      GuiOwnerAction{
          this, +[](UWorldGenSettingsForm *self, bool v)
                { self->FormSettings.Tuning.useUnifiedHeightField = v; }});
  WireTerrainQualityHint(
      *UnifiedHeightFieldBox,
      "Legacy heightmap pipeline: blend biome height profiles into one "
      "continuous surface before coast and erosion passes.");
  AnalyticValleysBox = AddCheckbox(
      panel, Tr("Rivers and valleys"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v)
                           { self->FormSettings.Tuning.useAnalyticValleys = v; }});
  WireTerrainQualityHint(
      *AnalyticValleysBox,
      "Meandering river valleys carved on lowlands. Off = no rivers carved "
      "after the terrain pass.");
  MudflowErosionBox = AddCheckbox(
      panel, Tr("Mudflow erosion"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v)
                           { self->FormSettings.Tuning.useMudflowErosion = v; }});
  WireTerrainQualityHint(
      *MudflowErosionBox,
      "Chunk post-pass: moves dirt/gravel/sand one block down steep slopes "
      "(max 2 iterations) before fluid fill.");
  DensityRefineParityBox = AddCheckbox(
      panel, Tr("Density refine parity (legacy)"),
      GuiOwnerAction{
          this, +[](UWorldGenSettingsForm *self, bool v)
                { self->FormSettings.Tuning.useDensityRefineParity = v; }});
  WireTerrainQualityHint(
      *DensityRefineParityBox,
      "Worldgen profiles before 3 only: apply the heightmap refinement chain "
      "(rivers, coast, smoothing) to the 3D density surface.");
  TerrainQualityHintLabel =
      AddLabel(panel, Tr("Hover a terrain quality option above for details."));
  TerrainQualityHintLabel->SetUseSecondaryColor(true);
}

} // namespace cutum
