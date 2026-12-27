#include "Gui/Core/GuiOwnerAction.h"
#include "Gui/Widgets/WorldGenSettingsForm.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Core/UiText.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiCheckbox.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiListView.h"
#include "Gui/Widgets/GuiPanel.h"
#include "Gui/Widgets/GuiSliderField.h"
#include "Gui/Widgets/GuiTabBar.h"
#include "Gui/Widgets/GuiTextInput.h"
#include "Gui/Widgets/GuiWidget.h"
#include "WorldGen/Core/WorldGeneratorDescriptor.h"
#include "WorldGen/Core/WorldSeedParser.h"
#include <algorithm>
#include <sstream>

namespace cutum
{

namespace
{
int PresetIndexFromId(const std::string &id)
{
  if (id == "realistic")
  {
    return 1;
  }
  if (id == "sparse_structures")
  {
    return 2;
  }
  if (id == "smooth")
  {
    return 3;
  }
  return 0;
}

std::string PresetIdFromIndex(int index)
{
  switch (index)
  {
  case 1:
    return "realistic";
  case 2:
    return "sparse_structures";
  case 3:
    return "smooth";
  default:
    return "balanced";
  }
}

void SetWidgetVisible(UGuiWidget *widget, bool visible)
{
  if (widget)
  {
    widget->SetVisible(visible);
  }
}

bool IsCompactGenerator(ProceduralGenerator generator)
{
  return generator == ProceduralGenerator::Flat ||
         generator == ProceduralGenerator::Heightmap;
}

/// Defaults for the generator + preset currently shown in the form; used as the
/// target of every "Reset" button.
ProceduralSettings DefaultsFor(const ProceduralSettings &current)
{
  ProceduralSettings defaults;
  defaults.Generator = current.Generator;
  ResetToGeneratorDefaults(defaults);
  defaults.WorldGenProfileVersion = current.WorldGenProfileVersion;
  defaults.TerrainBackendMode = current.TerrainBackendMode;
  ApplyWorldGenPreset(defaults, current.WorldGenPresetId);
  ResolveProceduralDefaults(defaults);
  return defaults;
}

} // namespace

UWorldGenSettingsForm::UWorldGenSettingsForm(const GuiTheme *theme,
                                             UiLanguage language)
    : Theme(theme), Language(language)
{
}

const char *UWorldGenSettingsForm::Tr(const char *label) const
{
  return UiText::Translate(Language, label);
}

void UWorldGenSettingsForm::WireTerrainQualityHint(UGuiCheckbox &box,
                                                   const char *description)
{
  box.SetDescription(description);
  box.SetOnDescriptionHover(
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, const std::string &text) {
        if (self->TerrainQualityHintLabel)
        {
          self->TerrainQualityHintLabel->SetText(text);
        }
      }});
}

void UWorldGenSettingsForm::SetHintText(const std::string &text)
{
  if (HintLabel)
  {
    HintLabel->SetText(text);
  }
}

void UWorldGenSettingsForm::SetForNewWorldDefaults()
{
  ForNewWorldScreen = true;
  FormSettings.Generator = ProceduralGenerator::Overworld;
  ResetToGeneratorDefaults(FormSettings);
  FormSettings.TerrainBackendMode = TerrainBackend::Density3D;
  FormSettings.WorldGenProfileVersion = 3;
  // "Balanced" is the preset the worldgen quality gates are calibrated on.
  ApplyWorldGenPreset(FormSettings, "balanced");
  // A fresh world should not reuse the seed saved in config.json: leave the
  // box empty so every new world gets its own random seed.
  FormSettings.SeedText.clear();
  SeedBlank = true;
  SetHintText("Choose generator and tuning for this new world.");
}

void UWorldGenSettingsForm::SetOnLayoutChanged(std::function<void()> handler)
{
  OnLayoutChanged = std::move(handler);
}

void UWorldGenSettingsForm::ConfigureRangesAndDefaults()
{
  const ProceduralSettings d = DefaultsFor(FormSettings);
  const bool compact = IsCompactGenerator(FormSettings.Generator);
  const auto setup = [](UGuiSliderField *field, float min, float max,
                        float step, int decimals, float def)
  {
    if (field)
    {
      field->Configure(min, max, step, decimals);
      field->SetDefault(def);
    }
  };
  setup(SeaLevelField, compact ? 2.f : 16.f, compact ? 13.f : 160.f, 1.f, 0,
        static_cast<float>(d.SeaLevel));
  setup(MaxHeightField, compact ? 8.f : 96.f, compact ? 15.f : 319.f, 1.f, 0,
        static_cast<float>(d.MaxHeight));
  setup(BedrockTopYField, static_cast<float>(d.MinHeight),
        static_cast<float>(d.MinHeight + (compact ? 4 : 16)), 1.f, 0,
        static_cast<float>(d.BedrockTopY));
  setup(FlatYField, 1.f, static_cast<float>(std::max(2, d.MaxHeight)), 1.f, 0,
        static_cast<float>(d.FlatSurfaceY));
  setup(VegetationDensityField, 0.f, 2.f, 0.05f, 2,
        d.Tuning.vegetationDensity);
  setup(DecorationDensityField, 0.f, 2.f, 0.05f, 2,
        d.Tuning.decorationDensity);
  setup(StructureDensityField, 0.f, 2.f, 0.05f, 2, d.Tuning.structureDensity);
  setup(TerrainRoughnessField, 0.25f, 2.f, 0.05f, 2, d.Tuning.terrainRoughness);
  setup(BiomeForestField, 0.f, 2.f, 0.05f, 2, d.Tuning.biomeForestWeight);
  setup(BiomeDesertField, 0.f, 2.f, 0.05f, 2, d.Tuning.biomeDesertWeight);
  setup(BiomePlainsField, 0.f, 2.f, 0.05f, 2, d.Tuning.biomePlainsWeight);
  setup(BiomeHillsField, 0.f, 2.f, 0.05f, 2, d.Tuning.biomeHillsWeight);
  setup(BiomeTundraField, 0.f, 2.f, 0.05f, 2, d.Tuning.biomeTundraWeight);
  setup(BiomeBlendField, 0.f, 16.f, 1.f, 0, d.Tuning.biomeBlendRadius);
  setup(OreDensityField, 0.f, 2.f, 0.05f, 2, d.Tuning.oreDensity);
  setup(TerrainErosionField, 0.f, 1.f, 0.01f, 2, d.Tuning.terrainErosion);
  setup(CaveThresholdField, 0.f, 1.f, 0.01f, 2, d.Caves.threshold);
  setup(CaveMinYField, static_cast<float>(d.MinHeight), 120.f, 1.f, 0,
        static_cast<float>(d.Caves.minY));
  setup(CaveScaleField, 0.01f, 0.2f, 0.005f, 3, d.Caves.scale);
  setup(CaveMaxDepthField, 0.f, 96.f, 1.f, 0,
        static_cast<float>(d.Caves.maxDepthBelowSurface));
  setup(RavineRarityField, 100.f, 2000.f, 50.f, 0,
        static_cast<float>(d.Ravines.rarity));
  setup(RavineAquaticMaxDepthField, 0.f, 16.f, 1.f, 0,
        static_cast<float>(d.Ravines.aquaticMaxDepth));
}

void UWorldGenSettingsForm::SetSettings(const ProceduralSettings &settings)
{
  FormSettings = settings;
  if (HintLabel && !ForNewWorldScreen)
  {
    HintLabel->SetText("Defaults for the next new worlds.");
  }
  if (GeneratorList)
  {
    GeneratorList->SetSelectedIndex(
        UWorldGeneratorRegistry::IndexOf(FormSettings.Generator));
  }
  if (PresetList)
  {
    PresetList->SetSelectedIndex(PresetIndexFromId(FormSettings.WorldGenPresetId));
  }
  if (WorldGenPackList)
  {
    int selected = 0;
    for (size_t i = 0; i < PackInfos.size(); ++i)
    {
      if (PackInfos[i].Id == FormSettings.WorldGenPackId)
      {
        selected = static_cast<int>(i);
        break;
      }
    }
    WorldGenPackList->SetSelectedIndex(selected);
    RefreshWorldGenPackDescription();
  }
  if (SeedInput)
  {
    if (SeedBlank && FormSettings.SeedText.empty())
    {
      SeedInput->SetText("");
    }
    else
    {
      SeedInput->SetText(FormSettings.SeedText.empty()
                             ? std::to_string(FormSettings.Seed)
                             : FormSettings.SeedText);
    }
  }
  if (TerrainBackendList)
  {
    TerrainBackendList->SetSelectedIndex(
        FormSettings.TerrainBackendMode == TerrainBackend::Density3D ? 1 : 0);
  }
  if (CaveStyleList)
  {
    CaveStyleList->SetSelectedIndex(
        FormSettings.Caves.style == CaveStyle::Worm ? 1 : 0);
  }

  ConfigureRangesAndDefaults();
  const auto put = [](UGuiSliderField *field, float value)
  {
    if (field)
    {
      field->SetValue(value);
    }
  };
  put(SeaLevelField, static_cast<float>(FormSettings.SeaLevel));
  put(MaxHeightField, static_cast<float>(FormSettings.MaxHeight));
  put(BedrockTopYField, static_cast<float>(FormSettings.BedrockTopY));
  put(FlatYField, static_cast<float>(FormSettings.FlatSurfaceY));
  put(VegetationDensityField, FormSettings.Tuning.vegetationDensity);
  put(DecorationDensityField, FormSettings.Tuning.decorationDensity);
  put(StructureDensityField, FormSettings.Tuning.structureDensity);
  put(TerrainRoughnessField, FormSettings.Tuning.terrainRoughness);
  put(BiomeForestField, FormSettings.Tuning.biomeForestWeight);
  put(BiomeDesertField, FormSettings.Tuning.biomeDesertWeight);
  put(BiomePlainsField, FormSettings.Tuning.biomePlainsWeight);
  put(BiomeHillsField, FormSettings.Tuning.biomeHillsWeight);
  put(BiomeTundraField, FormSettings.Tuning.biomeTundraWeight);
  put(BiomeBlendField, FormSettings.Tuning.biomeBlendRadius);
  put(OreDensityField, FormSettings.Tuning.oreDensity);
  put(TerrainErosionField, FormSettings.Tuning.terrainErosion);
  put(CaveThresholdField, FormSettings.Caves.threshold);
  put(CaveMinYField, static_cast<float>(FormSettings.Caves.minY));
  put(CaveScaleField, FormSettings.Caves.scale);
  put(CaveMaxDepthField,
      static_cast<float>(FormSettings.Caves.maxDepthBelowSurface));
  put(RavineRarityField, static_cast<float>(FormSettings.Ravines.rarity));
  put(RavineAquaticMaxDepthField,
      static_cast<float>(FormSettings.Ravines.aquaticMaxDepth));

  const auto check = [](UGuiCheckbox *box, bool value)
  {
    if (box)
    {
      box->SetChecked(value);
    }
  };
  check(CavesBox, FormSettings.EnableCaves);
  check(RavinesBox, FormSettings.Ravines.enabled);
  check(RavineFillWaterBox, FormSettings.Ravines.fillWater);
  check(OresBox, FormSettings.EnableOres);
  check(TreesBox, FormSettings.EnableTrees);
  check(GroundCoverBox, FormSettings.EnableGroundCover);
  check(DecorationBox, FormSettings.EnableDecoration);
  check(StructuresBox, FormSettings.EnableStructures);
  check(WaterBox, FormSettings.FillWater);
  check(LavaBox, FormSettings.FillLava);
  check(FireBox, FormSettings.FillFire);
  check(UnifiedHeightFieldBox, FormSettings.Tuning.useUnifiedHeightField);
  check(AnalyticValleysBox, FormSettings.Tuning.useAnalyticValleys);
  check(MudflowErosionBox, FormSettings.Tuning.useMudflowErosion);
  check(DensityRefineParityBox, FormSettings.Tuning.useDensityRefineParity);

  RefreshGeneratorDescription();
  UpdateFieldVisibility();
  if (OnLayoutChanged)
  {
    OnLayoutChanged();
  }
}

ProceduralSettings UWorldGenSettingsForm::ReadSettings() const
{
  // The preset is applied when it is selected (OnPresetSelected), never here:
  // re-applying it on read would silently overwrite every value typed or
  // dragged after the selection.
  ProceduralSettings s = FormSettings;
  if (WorldGenPackList && !PackInfos.empty())
  {
    const int selected = WorldGenPackList->GetSelectedIndex();
    if (selected >= 0 && selected < static_cast<int>(PackInfos.size()))
    {
      s.WorldGenPackId = PackInfos[static_cast<size_t>(selected)].Id;
    }
  }
  if (PresetList)
  {
    s.WorldGenPresetId = PresetIdFromIndex(PresetList->GetSelectedIndex());
  }
  if (SeedInput)
  {
    const WorldSeedResolution resolved = ResolveWorldSeed(SeedInput->GetText());
    s.Seed = resolved.resolved;
    s.SeedText = resolved.raw;
    s.SeedKind = resolved.kind;
  }
  const auto geti = [](const UGuiSliderField *field, int fallback)
  { return field ? field->GetIntValue() : fallback; };
  const auto getf = [](const UGuiSliderField *field, float fallback)
  { return field ? field->GetValue() : fallback; };
  s.SeaLevel = geti(SeaLevelField, s.SeaLevel);
  s.MaxHeight = geti(MaxHeightField, s.MaxHeight);
  s.BedrockTopY = geti(BedrockTopYField, s.BedrockTopY);
  s.FlatSurfaceY = geti(FlatYField, s.FlatSurfaceY);
  s.Tuning.vegetationDensity =
      getf(VegetationDensityField, s.Tuning.vegetationDensity);
  s.Tuning.decorationDensity =
      getf(DecorationDensityField, s.Tuning.decorationDensity);
  s.Tuning.structureDensity =
      getf(StructureDensityField, s.Tuning.structureDensity);
  s.Tuning.terrainRoughness =
      getf(TerrainRoughnessField, s.Tuning.terrainRoughness);
  s.Tuning.biomeForestWeight = getf(BiomeForestField, s.Tuning.biomeForestWeight);
  s.Tuning.biomeDesertWeight = getf(BiomeDesertField, s.Tuning.biomeDesertWeight);
  s.Tuning.biomePlainsWeight = getf(BiomePlainsField, s.Tuning.biomePlainsWeight);
  s.Tuning.biomeHillsWeight = getf(BiomeHillsField, s.Tuning.biomeHillsWeight);
  s.Tuning.biomeTundraWeight = getf(BiomeTundraField, s.Tuning.biomeTundraWeight);
  s.Tuning.biomeBlendRadius = getf(BiomeBlendField, s.Tuning.biomeBlendRadius);
  s.Tuning.oreDensity = getf(OreDensityField, s.Tuning.oreDensity);
  s.Tuning.terrainErosion = getf(TerrainErosionField, s.Tuning.terrainErosion);
  s.Caves.threshold = getf(CaveThresholdField, s.Caves.threshold);
  s.Caves.minY = geti(CaveMinYField, s.Caves.minY);
  s.Caves.scale = getf(CaveScaleField, s.Caves.scale);
  s.Caves.maxDepthBelowSurface =
      geti(CaveMaxDepthField, s.Caves.maxDepthBelowSurface);
  s.Ravines.rarity = std::max(1, geti(RavineRarityField, s.Ravines.rarity));
  s.Ravines.aquaticMaxDepth =
      std::max(0, geti(RavineAquaticMaxDepthField, s.Ravines.aquaticMaxDepth));
  if (TerrainBackendList)
  {
    s.TerrainBackendMode = TerrainBackendList->GetSelectedIndex() == 1
                               ? TerrainBackend::Density3D
                               : TerrainBackend::Heightmap;
  }
  if (CaveStyleList)
  {
    s.Caves.style = CaveStyleList->GetSelectedIndex() == 1 ? CaveStyle::Worm
                                                           : CaveStyle::Noise;
  }
  if (CavesBox)
  {
    s.EnableCaves = CavesBox->IsChecked();
  }
  if (RavinesBox)
  {
    s.Ravines.enabled = RavinesBox->IsChecked();
  }
  if (RavineFillWaterBox)
  {
    s.Ravines.fillWater = RavineFillWaterBox->IsChecked();
  }
  if (OresBox)
  {
    s.EnableOres = OresBox->IsChecked();
  }
  if (TreesBox)
  {
    s.EnableTrees = TreesBox->IsChecked();
  }
  if (GroundCoverBox)
  {
    s.EnableGroundCover = GroundCoverBox->IsChecked();
  }
  if (DecorationBox)
  {
    s.EnableDecoration = DecorationBox->IsChecked();
  }
  if (StructuresBox)
  {
    s.EnableStructures = StructuresBox->IsChecked();
  }
  if (WaterBox)
  {
    s.FillWater = WaterBox->IsChecked();
  }
  if (LavaBox)
  {
    s.FillLava = LavaBox->IsChecked();
  }
  if (FireBox)
  {
    s.FillFire = FireBox->IsChecked();
  }
  if (UnifiedHeightFieldBox)
  {
    s.Tuning.useUnifiedHeightField = UnifiedHeightFieldBox->IsChecked();
  }
  if (AnalyticValleysBox)
  {
    s.Tuning.useAnalyticValleys = AnalyticValleysBox->IsChecked();
  }
  if (MudflowErosionBox)
  {
    s.Tuning.useMudflowErosion = MudflowErosionBox->IsChecked();
  }
  if (DensityRefineParityBox)
  {
    s.Tuning.useDensityRefineParity = DensityRefineParityBox->IsChecked();
  }
  ResolveProceduralDefaults(s);
  return s;
}

void UWorldGenSettingsForm::OnGeneratorSelected(int index)
{
  if (index < 0 || index >= static_cast<int>(UWorldGeneratorRegistry::Count()))
  {
    return;
  }
  const uint32_t seed = FormSettings.Seed;
  const std::string seedText = SeedInput ? SeedInput->GetText() : std::string();
  const std::string presetId = FormSettings.WorldGenPresetId;
  FormSettings.Generator =
      UWorldGeneratorRegistry::Get(static_cast<size_t>(index)).Id;
  ResetToGeneratorDefaults(FormSettings);
  FormSettings.Seed = seed;
  FormSettings.WorldGenProfileVersion = std::max(
      FormSettings.WorldGenProfileVersion, ForNewWorldScreen ? 3 : 0);
  if (ForNewWorldScreen)
  {
    FormSettings.TerrainBackendMode = TerrainBackend::Density3D;
  }
  // Keep the selected preset across generator changes.
  ApplyWorldGenPreset(FormSettings, presetId);
  SetSettings(FormSettings);
  if (SeedInput)
  {
    SeedInput->SetText(seedText);
  }
}

void UWorldGenSettingsForm::OnPresetSelected(int index)
{
  const std::string seedText = SeedInput ? SeedInput->GetText() : std::string();
  ProceduralSettings current = ReadSettings();
  ApplyWorldGenPreset(current, PresetIdFromIndex(index));
  SetSettings(current);
  if (SeedInput)
  {
    SeedInput->SetText(seedText);
  }
}

void UWorldGenSettingsForm::ResetAllToPreset()
{
  const std::string seedText = SeedInput ? SeedInput->GetText() : std::string();
  ProceduralSettings defaults = DefaultsFor(FormSettings);
  defaults.Seed = FormSettings.Seed;
  defaults.SeedText = FormSettings.SeedText;
  defaults.WorldGenPackId = FormSettings.WorldGenPackId;
  defaults.WorldGenPresetId = FormSettings.WorldGenPresetId;
  SetSettings(defaults);
  if (SeedInput)
  {
    SeedInput->SetText(seedText);
  }
}

void UWorldGenSettingsForm::OnTerrainBackendSelected(int index)
{
  FormSettings.TerrainBackendMode =
      index == 1 ? TerrainBackend::Density3D : TerrainBackend::Heightmap;
  UpdateFieldVisibility();
  if (OnLayoutChanged)
  {
    OnLayoutChanged();
  }
}

void UWorldGenSettingsForm::SetActiveTab(int tab)
{
  tab = tab == 0 ? 0 : 1;
  if (TabBar)
  {
    TabBar->SetActiveTab(tab);
  }
  ActiveTab = tab;
  UpdateFieldVisibility();
}

void UWorldGenSettingsForm::OnTabChanged(int tab)
{
  ActiveTab = tab;
  UpdateFieldVisibility();
  if (OnLayoutChanged)
  {
    OnLayoutChanged();
  }
}

void UWorldGenSettingsForm::OnWorldGenPackSelected(int index)
{
  if (index < 0 || index >= static_cast<int>(PackInfos.size()))
  {
    return;
  }
  FormSettings.WorldGenPackId = PackInfos[static_cast<size_t>(index)].Id;
  RefreshWorldGenPackDescription();
}

void UWorldGenSettingsForm::RefreshWorldGenPackDescription()
{
  if (!WorldGenPackDescLabel || !WorldGenPackList)
  {
    return;
  }
  const int index = WorldGenPackList->GetSelectedIndex();
  if (index < 0 || index >= static_cast<int>(PackInfos.size()))
  {
    WorldGenPackDescLabel->SetText("");
    return;
  }
  const WorldGenPackInfo &info = PackInfos[static_cast<size_t>(index)];
  if (!info.Description.empty())
  {
    WorldGenPackDescLabel->SetText(info.Description);
  }
  else
  {
    WorldGenPackDescLabel->SetText("Pack: " + info.Id);
  }
}

void UWorldGenSettingsForm::RefreshGeneratorDescription()
{
  if (!GeneratorDescLabel)
  {
    return;
  }
  if (const WorldGeneratorDescriptor *descriptor =
          UWorldGeneratorRegistry::Find(FormSettings.Generator))
  {
    GeneratorDescLabel->SetText(descriptor->Description);
  }
}

void UWorldGenSettingsForm::UpdateFieldVisibility()
{
  const WorldGeneratorDescriptor *descriptor =
      UWorldGeneratorRegistry::Find(FormSettings.Generator);
  const uint32_t flags = descriptor ? descriptor->FeatureFlags : 0u;

  const bool showFlat = (flags & kFeatureFlatSurfaceY) != 0;
  const bool showCaves = (flags & kFeatureCaves) != 0;
  const bool showTrees = (flags & kFeatureTrees) != 0;
  const bool showFluids = (flags & kFeatureFluids) != 0;
  const bool showTuning = (flags & kFeatureTuning) != 0;
  const bool showBiomeTuning = (flags & kFeatureBiomes) != 0;
  const bool showStructures = (flags & kFeatureStructures) != 0;
  const bool showOres = (flags & kFeatureOres) != 0;

  const bool basic = SplitPages || ActiveTab == 0;
  const bool advanced = SplitPages || ActiveTab != 0;
  const auto vis = [](UGuiWidget *w, bool flag, bool inTab)
  { SetWidgetVisible(w, flag && inTab); };

  // The explicit carver parameters are dead when caves come from the density
  // field (every Overworld pack); only show them for generators that use them.
  const bool legacyCaves = showCaves && !FormSettings.Caves.useDensityField;
  // "Unified height field" and "Density refine parity" only act on the
  // heightmap pipeline / worldgen profiles before 3.
  const bool legacyTerrainFlags =
      FormSettings.TerrainBackendMode == TerrainBackend::Heightmap ||
      FormSettings.WorldGenProfileVersion < 3;

  // General / Basic section: generator, preset, seed, core feature toggles.
  SetWidgetVisible(HintLabel, !SplitPages && (!ExternalTabs || advanced));
  vis(GeneratorCaption, true, basic);
  vis(GeneratorList, true, basic);
  vis(GeneratorDescLabel, true, basic);
  vis(PresetLabel, showTuning, basic);
  vis(PresetList, showTuning, basic);
  vis(SeedLabel, true, basic);
  vis(SeedInput, true, basic);
  vis(FlatYLabel, showFlat, basic);
  vis(FlatYField, showFlat, basic);
  vis(TreesBox, showTrees, basic);
  vis(StructuresBox, showStructures, basic);
  vis(CavesBox, showCaves, basic);
  vis(OresBox, showOres, basic);
  vis(WaterBox, showFluids, basic);

  // Worldgen / Advanced section: fine-grained sliders & engine knobs.
  vis(ResetPresetButton, true, advanced);
  vis(TerrainSectionLabel, true, advanced);
  vis(TerrainRoughnessLabel, showTuning, advanced);
  vis(TerrainRoughnessField, showTuning, advanced);
  vis(TerrainErosionLabel, showBiomeTuning, advanced);
  vis(TerrainErosionField, showBiomeTuning, advanced);
  vis(VegetationDensityLabel, showTrees, advanced);
  vis(VegetationDensityField, showTrees, advanced);
  vis(StructureDensityLabel, showStructures, advanced);
  vis(StructureDensityField, showStructures, advanced);
  vis(DecorationDensityLabel, showTrees, advanced);
  vis(DecorationDensityField, showTrees, advanced);
  vis(OreDensityLabel, showOres, advanced);
  vis(OreDensityField, showOres, advanced);
  vis(SeaLevelLabel, true, advanced);
  vis(SeaLevelField, true, advanced);
  vis(MaxHeightLabel, true, advanced);
  vis(MaxHeightField, true, advanced);
  vis(BedrockTopYLabel, showTuning, advanced);
  vis(BedrockTopYField, showTuning, advanced);
  vis(GroundCoverBox, showTrees, advanced);
  vis(DecorationBox, showTrees, advanced);

  vis(BiomesSectionLabel, showBiomeTuning, advanced);
  vis(BiomeBlendLabel, showBiomeTuning, advanced);
  vis(BiomeBlendField, showBiomeTuning, advanced);
  vis(BiomeForestLabel, showBiomeTuning, advanced);
  vis(BiomeForestField, showBiomeTuning, advanced);
  vis(BiomeDesertLabel, showBiomeTuning, advanced);
  vis(BiomeDesertField, showBiomeTuning, advanced);
  vis(BiomePlainsLabel, showBiomeTuning, advanced);
  vis(BiomePlainsField, showBiomeTuning, advanced);
  vis(BiomeHillsLabel, showBiomeTuning, advanced);
  vis(BiomeHillsField, showBiomeTuning, advanced);
  vis(BiomeTundraLabel, showBiomeTuning, advanced);
  vis(BiomeTundraField, showBiomeTuning, advanced);

  vis(CavesFluidsSectionLabel, showCaves || showFluids, advanced);
  vis(CaveMinYLabel, showCaves, advanced);
  vis(CaveMinYField, showCaves, advanced);
  vis(CaveMaxDepthLabel, showCaves, advanced);
  vis(CaveMaxDepthField, showCaves, advanced);
  vis(RavinesBox, showCaves, advanced);
  vis(RavineRarityLabel, showCaves, advanced);
  vis(RavineRarityField, showCaves, advanced);
  vis(RavineAquaticMaxDepthLabel, showCaves, advanced);
  vis(RavineAquaticMaxDepthField, showCaves, advanced);
  vis(RavineFillWaterBox, showCaves, advanced);
  vis(LavaBox, showFluids, advanced);
  vis(FireBox, showFluids, advanced);

  vis(EngineSectionLabel, true, advanced);
  vis(WorldGenPackIdLabel, showBiomeTuning, advanced);
  vis(WorldGenPackList, showBiomeTuning, advanced);
  vis(WorldGenPackDescLabel, showBiomeTuning, advanced);
  vis(TerrainBackendLabel, showTuning, advanced);
  vis(TerrainBackendList, showTuning, advanced);
  vis(CaveThresholdLabel, legacyCaves, advanced);
  vis(CaveThresholdField, legacyCaves, advanced);
  vis(CaveScaleLabel, legacyCaves, advanced);
  vis(CaveScaleField, legacyCaves, advanced);
  vis(CaveStyleLabel, legacyCaves, advanced);
  vis(CaveStyleList, legacyCaves, advanced);
  vis(TerrainQualityLabel, true, advanced);
  vis(UnifiedHeightFieldBox, legacyTerrainFlags, advanced);
  vis(DensityRefineParityBox, legacyTerrainFlags, advanced);
  vis(AnalyticValleysBox, true, advanced);
  vis(MudflowErosionBox, true, advanced);
  vis(TerrainQualityHintLabel, true, advanced);
}

void UWorldGenSettingsForm::BuildInto(UGuiPanel &panel)
{
  if (!Built)
  {
    SplitPages = false;
    HintLabel = AddLabel(panel, "Defaults for the next new worlds.");
    if (!ExternalTabs)
    {
      auto tabs = std::make_unique<UGuiTabBar>(Theme);
      TabBar = tabs.get();
      tabs->SetTabs({Tr("Basic"), Tr("Advanced")});
      tabs->SetActiveTab(ActiveTab);
      tabs->SetOnTabChanged([this](int tab) { OnTabChanged(tab); });
      panel.AddChild(std::move(tabs));
    }
    AddBasicWidgetsTo(panel);
    AddAdvancedWidgetsTo(panel);
    Built = true;
  }
  SetSettings(FormSettings);
}

void UWorldGenSettingsForm::BuildSplitInto(UGuiPanel &basicPanel,
                                           UGuiPanel &advancedPanel)
{
  if (!Built)
  {
    SplitPages = true;
    ExternalTabs = true;
    AddBasicWidgetsTo(basicPanel);
    AddAdvancedWidgetsTo(advancedPanel);
    Built = true;
  }
  SetSettings(FormSettings);
}

int UWorldGenSettingsForm::MeasureGridHeight(const GuiRect &area,
                                             const GuiGridSpec &spec) const
{
  return UGuiLayout::GridMeasure(area, spec, BuildGridItems(spec));
}

void UWorldGenSettingsForm::LayoutGrid(const GuiRect &area,
                                       const GuiGridSpec &spec) const
{
  UGuiLayout::GridPlace(area, spec, BuildGridItems(spec));
}

int UWorldGenSettingsForm::MeasureBasicGridHeight(
    const GuiRect &area, const GuiGridSpec &spec) const
{
  return UGuiLayout::GridMeasure(area, spec, BuildBasicGridItems(spec));
}

void UWorldGenSettingsForm::LayoutBasicGrid(const GuiRect &area,
                                            const GuiGridSpec &spec) const
{
  UGuiLayout::GridPlace(area, spec, BuildBasicGridItems(spec));
}

int UWorldGenSettingsForm::MeasureAdvancedGridHeight(
    const GuiRect &area, const GuiGridSpec &spec) const
{
  return UGuiLayout::GridMeasure(area, spec, BuildAdvancedGridItems(spec));
}

void UWorldGenSettingsForm::LayoutAdvancedGrid(const GuiRect &area,
                                               const GuiGridSpec &spec) const
{
  UGuiLayout::GridPlace(area, spec, BuildAdvancedGridItems(spec));
}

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
  genList->SetOnSelectionChanged(GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, int index) { self->OnGeneratorSelected(index); }});
  panel.AddChild(std::move(genList));

  GeneratorDescLabel = AddLabel(panel, "");
  GeneratorDescLabel->SetUseSecondaryColor(true);

  PresetLabel = AddLabel(panel, Tr("Preset:"));
  auto presetList = std::make_unique<UGuiListView>(Theme);
  PresetList = presetList.get();
  presetList->SetItems({Tr("Balanced"), Tr("Realistic"),
                        Tr("Sparse structures"), Tr("Smooth terrain")});
  presetList->SetVisibleRowCount(4);
  presetList->SetSelectedIndex(PresetIndexFromId(FormSettings.WorldGenPresetId));
  presetList->SetOnSelectionChanged(GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, int index) { self->OnPresetSelected(index); }});
  panel.AddChild(std::move(presetList));

  SeedLabel = AddLabel(panel, Tr("World seed:"));
  auto seedIn = std::make_unique<UGuiTextInput>(Theme);
  SeedInput = seedIn.get();
  seedIn->SetPlaceholder(Tr("Empty = random"));
  seedIn->SetText(std::to_string(FormSettings.Seed));
  panel.AddChild(std::move(seedIn));

  FlatYField = AddSlider(panel, Tr("Flat surface Y:"), FlatYLabel, 1.f, 15.f, 1.f, 0);

  TreesBox = AddCheckbox(panel, Tr("Trees"),
                         GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v) { self->FormSettings.EnableTrees = v; }});
  StructuresBox = AddCheckbox(panel, Tr("Structures"),
                              GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v) { self->FormSettings.EnableStructures = v; }});
  CavesBox = AddCheckbox(panel, Tr("Caves"),
                         GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v) { self->FormSettings.EnableCaves = v; }});
  OresBox = AddCheckbox(panel, Tr("Ores"),
                        GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v) { self->FormSettings.EnableOres = v; }});
  WaterBox = AddCheckbox(panel, Tr("Fill water (oceans, lakes)"),
                         GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v) { self->FormSettings.FillWater = v; }});
}

void UWorldGenSettingsForm::AddAdvancedWidgetsTo(UGuiPanel &panel)
{
  auto resetBtn = std::make_unique<UGuiButton>(Theme, Tr("Reset to preset"));
  ResetPresetButton = resetBtn.get();
  resetBtn->SetOnClick(GuiOwnerAction{this, +[](UWorldGenSettingsForm *self) { self->ResetAllToPreset(); }});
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
  GroundCoverBox = AddCheckbox(panel, Tr("Ground cover"),
                               GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v) { self->FormSettings.EnableGroundCover = v; }});
  DecorationBox = AddCheckbox(panel, Tr("Decoration"),
                              GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v) { self->FormSettings.EnableDecoration = v; }});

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
  CavesFluidsSectionLabel = AddSectionLabel(panel, Tr("Caves, Ravines & Fluids"));
  CaveMinYField =
      AddSlider(panel, Tr("Cave min Y:"), CaveMinYLabel, -64.f, 120.f, 1.f, 0);
  CaveMaxDepthField = AddSlider(panel, Tr("Cave max depth below surface:"),
                                CaveMaxDepthLabel, 0.f, 96.f, 1.f, 0);
  RavinesBox = AddCheckbox(panel, Tr("Ravines (shallow dells)"),
                           GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v) { self->FormSettings.Ravines.enabled = v; }});
  RavineRarityField = AddSlider(panel, Tr("Ravine rarity (higher = rarer):"),
                                RavineRarityLabel, 100.f, 2000.f, 50.f, 0);
  RavineAquaticMaxDepthField = AddSlider(panel, Tr("Ravine max depth in water:"),
                                         RavineAquaticMaxDepthLabel, 0.f, 16.f,
                                         1.f, 0);
  RavineFillWaterBox = AddCheckbox(panel, Tr("Fill ravines with water"),
                                   GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v) { self->FormSettings.Ravines.fillWater = v; }});
  LavaBox = AddCheckbox(panel, Tr("Fill lava"),
                        GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v) { self->FormSettings.FillLava = v; }});
  FireBox = AddCheckbox(panel, Tr("Fill fire"),
                        GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v) { self->FormSettings.FillFire = v; }});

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
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, int index) { self->OnWorldGenPackSelected(index); }});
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
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, int index) { self->OnTerrainBackendSelected(index); }});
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
  caveStyle->SetSelectedIndex(FormSettings.Caves.style == CaveStyle::Worm ? 1 : 0);
  panel.AddChild(std::move(caveStyle));

  TerrainQualityLabel = AddLabel(panel, Tr("Terrain quality:"));
  UnifiedHeightFieldBox = AddCheckbox(
      panel, Tr("Unified height field (legacy)"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v) { self->FormSettings.Tuning.useUnifiedHeightField = v; }});
  WireTerrainQualityHint(
      *UnifiedHeightFieldBox,
      "Legacy heightmap pipeline: blend biome height profiles into one "
      "continuous surface before coast and erosion passes.");
  AnalyticValleysBox = AddCheckbox(
      panel, Tr("Rivers and valleys"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v) { self->FormSettings.Tuning.useAnalyticValleys = v; }});
  WireTerrainQualityHint(
      *AnalyticValleysBox,
      "Meandering river valleys carved on lowlands. Off = no rivers carved "
      "after the terrain pass.");
  MudflowErosionBox = AddCheckbox(
      panel, Tr("Mudflow erosion"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v) { self->FormSettings.Tuning.useMudflowErosion = v; }});
  WireTerrainQualityHint(
      *MudflowErosionBox,
      "Chunk post-pass: moves dirt/gravel/sand one block down steep slopes "
      "(max 2 iterations) before fluid fill.");
  DensityRefineParityBox = AddCheckbox(
      panel, Tr("Density refine parity (legacy)"),
      GuiOwnerAction{this, +[](UWorldGenSettingsForm *self, bool v) { self->FormSettings.Tuning.useDensityRefineParity = v; }});
  WireTerrainQualityHint(
      *DensityRefineParityBox,
      "Worldgen profiles before 3 only: apply the heightmap refinement chain "
      "(rivers, coast, smoothing) to the 3D density surface.");
  TerrainQualityHintLabel =
      AddLabel(panel, Tr("Hover a terrain quality option above for details."));
  TerrainQualityHintLabel->SetUseSecondaryColor(true);
}

std::vector<GuiGridItem>
UWorldGenSettingsForm::BuildBasicGridItems(const GuiGridSpec &spec) const
{
  const int cols = std::max(1, spec.columns);
  const int labelH = Theme ? Theme->FontSizeBody + Theme->Padding : 28;
  const int fieldH = Theme ? Theme->FontSizeBody + Theme->Padding * 2 : 32;
  const int checkH = Theme ? Theme->FontSizeBody + Theme->Padding : 28;
  const int descH = Theme ? Theme->FontSizeBody * 2 + Theme->Padding : 36;
  std::vector<GuiGridItem> items;
  int row = 0;
  const auto shown = [](const UGuiWidget *w) { return w && w->IsVisible(); };
  const auto pair = [&](UGuiWidget *label, UGuiWidget *control, int minH)
  {
    if (!shown(label) && !shown(control))
    {
      return;
    }
    if (cols > 1)
    {
      items.push_back({label, row, 0, 1, 1, labelH});
      items.push_back({control, row, 1, 1, 1, minH});
      ++row;
    }
    else
    {
      items.push_back({label, row++, 0, 1, 1, labelH});
      items.push_back({control, row++, 0, 1, 1, minH});
    }
  };
  const auto span = [&](UGuiWidget *w, int minH)
  {
    if (!shown(w))
    {
      return;
    }
    items.push_back({w, row++, 0, 1, cols, minH});
  };
  const auto twin = [&](UGuiWidget *a, UGuiWidget *b)
  {
    if (!shown(a) && !shown(b))
    {
      return;
    }
    if (cols > 1)
    {
      items.push_back({a, row, 0, 1, 1, checkH});
      items.push_back({b, row, 1, 1, 1, checkH});
      ++row;
    }
    else
    {
      if (shown(a))
      {
        items.push_back({a, row++, 0, 1, 1, checkH});
      }
      if (shown(b))
      {
        items.push_back({b, row++, 0, 1, 1, checkH});
      }
    }
  };

  pair(GeneratorCaption, GeneratorList,
       GeneratorList ? GeneratorList->GetPreferredHeight() : fieldH * 3);
  span(GeneratorDescLabel, descH);
  pair(PresetLabel, PresetList,
       PresetList ? PresetList->GetPreferredHeight() : fieldH * 3);
  pair(SeedLabel, SeedInput, fieldH);
  pair(FlatYLabel, FlatYField, fieldH);
  twin(TreesBox, StructuresBox);
  twin(CavesBox, OresBox);
  twin(WaterBox, nullptr);
  return items;
}

std::vector<GuiGridItem>
UWorldGenSettingsForm::BuildAdvancedGridItems(const GuiGridSpec &spec) const
{
  const int cols = std::max(1, spec.columns);
  const int labelH = Theme ? Theme->FontSizeBody + Theme->Padding : 28;
  const int fieldH = Theme ? Theme->FontSizeBody + Theme->Padding * 2 : 32;
  const int checkH = Theme ? Theme->FontSizeBody + Theme->Padding : 28;
  const int descH = Theme ? Theme->FontSizeBody * 2 + Theme->Padding : 36;
  const int hintH = Theme ? Theme->FontSizeBody * 3 + Theme->Padding : 48;
  std::vector<GuiGridItem> items;
  int row = 0;
  const auto shown = [](const UGuiWidget *w) { return w && w->IsVisible(); };
  const auto pair = [&](UGuiWidget *label, UGuiWidget *control, int minH)
  {
    if (!shown(label) && !shown(control))
    {
      return;
    }
    if (cols > 1)
    {
      items.push_back({label, row, 0, 1, 1, labelH});
      items.push_back({control, row, 1, 1, 1, minH});
      ++row;
    }
    else
    {
      items.push_back({label, row++, 0, 1, 1, labelH});
      items.push_back({control, row++, 0, 1, 1, minH});
    }
  };
  const auto span = [&](UGuiWidget *w, int minH)
  {
    if (!shown(w))
    {
      return;
    }
    items.push_back({w, row++, 0, 1, cols, minH});
  };
  const auto twin = [&](UGuiWidget *a, UGuiWidget *b)
  {
    if (!shown(a) && !shown(b))
    {
      return;
    }
    if (cols > 1)
    {
      items.push_back({a, row, 0, 1, 1, checkH});
      items.push_back({b, row, 1, 1, 1, checkH});
      ++row;
    }
    else
    {
      if (shown(a))
      {
        items.push_back({a, row++, 0, 1, 1, checkH});
      }
      if (shown(b))
      {
        items.push_back({b, row++, 0, 1, 1, checkH});
      }
    }
  };

  span(ResetPresetButton, fieldH);

  span(TerrainSectionLabel, labelH);
  pair(TerrainRoughnessLabel, TerrainRoughnessField, fieldH);
  pair(TerrainErosionLabel, TerrainErosionField, fieldH);
  pair(VegetationDensityLabel, VegetationDensityField, fieldH);
  pair(StructureDensityLabel, StructureDensityField, fieldH);
  pair(DecorationDensityLabel, DecorationDensityField, fieldH);
  pair(OreDensityLabel, OreDensityField, fieldH);
  pair(SeaLevelLabel, SeaLevelField, fieldH);
  pair(MaxHeightLabel, MaxHeightField, fieldH);
  pair(BedrockTopYLabel, BedrockTopYField, fieldH);
  twin(GroundCoverBox, DecorationBox);

  span(BiomesSectionLabel, labelH);
  pair(BiomeBlendLabel, BiomeBlendField, fieldH);
  pair(BiomeForestLabel, BiomeForestField, fieldH);
  pair(BiomeDesertLabel, BiomeDesertField, fieldH);
  pair(BiomePlainsLabel, BiomePlainsField, fieldH);
  pair(BiomeHillsLabel, BiomeHillsField, fieldH);
  pair(BiomeTundraLabel, BiomeTundraField, fieldH);

  span(CavesFluidsSectionLabel, labelH);
  pair(CaveMinYLabel, CaveMinYField, fieldH);
  pair(CaveMaxDepthLabel, CaveMaxDepthField, fieldH);
  span(RavinesBox, checkH);
  pair(RavineRarityLabel, RavineRarityField, fieldH);
  pair(RavineAquaticMaxDepthLabel, RavineAquaticMaxDepthField, fieldH);
  span(RavineFillWaterBox, checkH);
  twin(LavaBox, FireBox);

  span(EngineSectionLabel, labelH);
  pair(WorldGenPackIdLabel, WorldGenPackList,
       WorldGenPackList ? WorldGenPackList->GetPreferredHeight() : fieldH * 2);
  span(WorldGenPackDescLabel, descH);
  pair(TerrainBackendLabel, TerrainBackendList,
       TerrainBackendList ? TerrainBackendList->GetPreferredHeight() : fieldH * 2);
  pair(CaveThresholdLabel, CaveThresholdField, fieldH);
  pair(CaveScaleLabel, CaveScaleField, fieldH);
  pair(CaveStyleLabel, CaveStyleList,
       CaveStyleList ? CaveStyleList->GetPreferredHeight() : fieldH * 2);
  span(TerrainQualityLabel, labelH);
  twin(UnifiedHeightFieldBox, DensityRefineParityBox);
  twin(AnalyticValleysBox, MudflowErosionBox);
  span(TerrainQualityHintLabel, hintH);
  return items;
}

std::vector<GuiGridItem>
UWorldGenSettingsForm::BuildGridItems(const GuiGridSpec &spec) const
{
  const int cols = std::max(1, spec.columns);
  const int labelH = Theme ? Theme->FontSizeBody + Theme->Padding : 28;
  const int tabH = Theme ? Theme->TabBarHeight : 28;
  std::vector<GuiGridItem> items;
  int row = 0;
  if (HintLabel && HintLabel->IsVisible())
  {
    items.push_back({HintLabel, row++, 0, 1, cols, labelH});
  }
  if (TabBar && TabBar->IsVisible())
  {
    items.push_back({TabBar, row++, 0, 1, cols, tabH});
  }
  auto append = [&](const std::vector<GuiGridItem> &part)
  {
    int maxLocal = -1;
    for (GuiGridItem item : part)
    {
      maxLocal = std::max(maxLocal, item.row + item.rowSpan - 1);
      item.row += row;
      items.push_back(item);
    }
    if (maxLocal >= 0)
    {
      row += maxLocal + 1;
    }
  };
  append(BuildBasicGridItems(spec));
  append(BuildAdvancedGridItems(spec));
  return items;
}

} // namespace cutum
