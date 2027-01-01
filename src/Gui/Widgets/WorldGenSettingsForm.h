#pragma once

#include "App/Settings/UiSettings.h"
#include "Gui/Core/GuiTypes.h"
#include "Gui/Layout/GuiLayout.h"
#include "WorldGen/Core/ProceduralSettings.h"
#include "WorldGen/Core/WorldGenPack.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace cutum
{

struct GuiTheme;
class UGuiButton;
class UGuiPanel;
class UGuiLabel;
class UGuiTextInput;
class UGuiCheckbox;
class UGuiListView;
class UGuiTabBar;
class UGuiSliderField;

/// World generation settings form split across a compact General section
/// (generator, preset, seed, core feature toggles) and a sectioned Worldgen
/// customization page (terrain/density, biomes, caves/ravines/fluids, engine).
class UWorldGenSettingsForm
{
public:
  explicit UWorldGenSettingsForm(const GuiTheme *theme,
                                 UiLanguage language = UiLanguage::English);

  void SetLanguage(UiLanguage language) { Language = language; }
  void SetSettings(const ProceduralSettings &settings);
  void SetHintText(const std::string &text);
  void SetForNewWorldDefaults();
  void SetOnLayoutChanged(std::function<void()> handler);
  /// The host window owns the tab bar: the form creates none (call before
  /// BuildInto) and follows SetActiveTab().
  void UseExternalTabs() { ExternalTabs = true; }
  void SetActiveTab(int tab);
  ProceduralSettings ReadSettings() const;

  void BuildInto(UGuiPanel &panel);
  void BuildSplitInto(UGuiPanel &basicPanel, UGuiPanel &advancedPanel);
  int MeasureGridHeight(const GuiRect &area, const GuiGridSpec &spec) const;
  void LayoutGrid(const GuiRect &area, const GuiGridSpec &spec) const;
  int MeasureBasicGridHeight(const GuiRect &area, const GuiGridSpec &spec) const;
  void LayoutBasicGrid(const GuiRect &area, const GuiGridSpec &spec) const;
  int MeasureAdvancedGridHeight(const GuiRect &area,
                                const GuiGridSpec &spec) const;
  void LayoutAdvancedGrid(const GuiRect &area, const GuiGridSpec &spec) const;

  const std::function<void()> &GetOnLayoutChanged() const
  {
    return OnLayoutChanged;
  }
  bool IsResetPresetButton(const UGuiButton *button) const
  {
    return button && button == ResetPresetButton;
  }
  bool IsCaveStyleList(const UGuiListView *list) const
  {
    return list && list == CaveStyleList;
  }
  bool IsOwnedCallbackList(const UGuiListView *list) const
  {
    return list && (list == GeneratorList || list == PresetList ||
                    list == WorldGenPackList || list == TerrainBackendList);
  }
  bool IsTerrainQualityHintCheckbox(const UGuiCheckbox *box) const
  {
    return box && (box == UnifiedHeightFieldBox || box == AnalyticValleysBox ||
                   box == MudflowErosionBox || box == DensityRefineParityBox);
  }

private:
  const char *Tr(const char *label) const;
  void AddBasicWidgetsTo(UGuiPanel &panel);
  void AddAdvancedWidgetsTo(UGuiPanel &panel);
  void OnGeneratorSelected(int index);
  void OnPresetSelected(int index);
  void ResetAllToPreset();
  void OnTerrainBackendSelected(int index);
  void OnWorldGenPackSelected(int index);
  void OnTabChanged(int tab);
  void RefreshGeneratorDescription();
  void RefreshWorldGenPackDescription();
  void UpdateFieldVisibility();
  void ConfigureRangesAndDefaults();

  UGuiLabel *AddLabel(UGuiPanel &panel, const std::string &text);
  UGuiLabel *AddSectionLabel(UGuiPanel &panel, const std::string &text);
  UGuiSliderField *AddSlider(UGuiPanel &panel, const std::string &label,
                             UGuiLabel *&labelOut, float min, float max,
                             float step, int decimals);
  UGuiCheckbox *AddCheckbox(UGuiPanel &panel, const std::string &label,
                            std::function<void(bool)> onChanged);

  const GuiTheme *Theme;
  UiLanguage Language{UiLanguage::English};
  ProceduralSettings FormSettings;
  bool Built{false};
  bool SplitPages{false};
  bool ForNewWorldScreen{false};
  bool SeedBlank{false};
  bool ExternalTabs{false};
  int ActiveTab{0};
  std::function<void()> OnLayoutChanged;

  UGuiTabBar *TabBar{nullptr};
  UGuiLabel *HintLabel{nullptr};
  UGuiButton *ResetPresetButton{nullptr};
  UGuiLabel *TerrainSectionLabel{nullptr};
  UGuiLabel *BiomesSectionLabel{nullptr};
  UGuiLabel *CavesFluidsSectionLabel{nullptr};
  UGuiLabel *EngineSectionLabel{nullptr};
  UGuiLabel *GeneratorCaption{nullptr};
  UGuiLabel *GeneratorDescLabel{nullptr};
  UGuiLabel *PresetLabel{nullptr};
  UGuiListView *GeneratorList{nullptr};
  UGuiListView *PresetList{nullptr};
  UGuiLabel *WorldGenPackIdLabel{nullptr};
  UGuiLabel *WorldGenPackDescLabel{nullptr};
  UGuiListView *WorldGenPackList{nullptr};
  std::vector<WorldGenPackInfo> PackInfos;
  UGuiLabel *SeedLabel{nullptr};
  UGuiTextInput *SeedInput{nullptr};
  UGuiLabel *TerrainBackendLabel{nullptr};
  UGuiListView *TerrainBackendList{nullptr};
  UGuiLabel *CaveStyleLabel{nullptr};
  UGuiListView *CaveStyleList{nullptr};

  // Ranged values (slider + box + reset).
  UGuiLabel *SeaLevelLabel{nullptr};
  UGuiLabel *MaxHeightLabel{nullptr};
  UGuiLabel *BedrockTopYLabel{nullptr};
  UGuiLabel *FlatYLabel{nullptr};
  UGuiLabel *VegetationDensityLabel{nullptr};
  UGuiLabel *DecorationDensityLabel{nullptr};
  UGuiLabel *StructureDensityLabel{nullptr};
  UGuiLabel *TerrainRoughnessLabel{nullptr};
  UGuiLabel *BiomeForestLabel{nullptr};
  UGuiLabel *BiomeDesertLabel{nullptr};
  UGuiLabel *BiomePlainsLabel{nullptr};
  UGuiLabel *BiomeHillsLabel{nullptr};
  UGuiLabel *BiomeTundraLabel{nullptr};
  UGuiLabel *BiomeBlendLabel{nullptr};
  UGuiLabel *OreDensityLabel{nullptr};
  UGuiLabel *TerrainErosionLabel{nullptr};
  UGuiLabel *CaveThresholdLabel{nullptr};
  UGuiLabel *CaveMinYLabel{nullptr};
  UGuiLabel *CaveScaleLabel{nullptr};
  UGuiLabel *CaveMaxDepthLabel{nullptr};
  UGuiLabel *RavineRarityLabel{nullptr};
  UGuiLabel *RavineAquaticMaxDepthLabel{nullptr};
  UGuiSliderField *SeaLevelField{nullptr};
  UGuiSliderField *MaxHeightField{nullptr};
  UGuiSliderField *BedrockTopYField{nullptr};
  UGuiSliderField *FlatYField{nullptr};
  UGuiSliderField *VegetationDensityField{nullptr};
  UGuiSliderField *DecorationDensityField{nullptr};
  UGuiSliderField *StructureDensityField{nullptr};
  UGuiSliderField *TerrainRoughnessField{nullptr};
  UGuiSliderField *BiomeForestField{nullptr};
  UGuiSliderField *BiomeDesertField{nullptr};
  UGuiSliderField *BiomePlainsField{nullptr};
  UGuiSliderField *BiomeHillsField{nullptr};
  UGuiSliderField *BiomeTundraField{nullptr};
  UGuiSliderField *BiomeBlendField{nullptr};
  UGuiSliderField *OreDensityField{nullptr};
  UGuiSliderField *TerrainErosionField{nullptr};
  UGuiSliderField *CaveThresholdField{nullptr};
  UGuiSliderField *CaveMinYField{nullptr};
  UGuiSliderField *CaveScaleField{nullptr};
  UGuiSliderField *CaveMaxDepthField{nullptr};
  UGuiSliderField *RavineRarityField{nullptr};
  UGuiSliderField *RavineAquaticMaxDepthField{nullptr};

  UGuiCheckbox *CavesBox{nullptr};
  UGuiCheckbox *RavinesBox{nullptr};
  UGuiCheckbox *RavineFillWaterBox{nullptr};
  UGuiCheckbox *OresBox{nullptr};
  UGuiCheckbox *TreesBox{nullptr};
  UGuiCheckbox *GroundCoverBox{nullptr};
  UGuiCheckbox *DecorationBox{nullptr};
  UGuiCheckbox *StructuresBox{nullptr};
  UGuiCheckbox *SettlementsBox{nullptr};
  UGuiCheckbox *StructureGridV2Box{nullptr};
  UGuiCheckbox *WaterBox{nullptr};
  UGuiCheckbox *LavaBox{nullptr};
  UGuiCheckbox *FireBox{nullptr};
  UGuiLabel *TerrainQualityLabel{nullptr};
  UGuiCheckbox *UnifiedHeightFieldBox{nullptr};
  UGuiCheckbox *AnalyticValleysBox{nullptr};
  UGuiCheckbox *MudflowErosionBox{nullptr};
  UGuiCheckbox *DensityRefineParityBox{nullptr};
  UGuiLabel *TerrainQualityHintLabel{nullptr};

  std::vector<GuiGridItem> BuildGridItems(const GuiGridSpec &spec) const;
  std::vector<GuiGridItem> BuildBasicGridItems(const GuiGridSpec &spec) const;
  std::vector<GuiGridItem> BuildAdvancedGridItems(const GuiGridSpec &spec) const;
  void WireTerrainQualityHint(UGuiCheckbox &box, const char *description);
};

} // namespace cutum
