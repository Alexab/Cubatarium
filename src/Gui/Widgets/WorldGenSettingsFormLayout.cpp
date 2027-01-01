#include "Gui/Widgets/WorldGenSettingsForm.h"
#include "Gui/Core/GuiTheme.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiCheckbox.h"
#include "Gui/Widgets/GuiLabel.h"
#include "Gui/Widgets/GuiListView.h"
#include "Gui/Widgets/GuiSliderField.h"
#include "Gui/Widgets/GuiTabBar.h"
#include "Gui/Widgets/GuiTextInput.h"
#include "Gui/Widgets/GuiWidget.h"
#include <algorithm>

namespace cutum
{

namespace
{

struct UWorldGenGridBuilder
{
  std::vector<GuiGridItem> Items;
  int Row = 0;
  int Cols = 1;
  int LabelH = 28;
  int CheckH = 28;

  static bool Shown(const UGuiWidget *w) { return w && w->IsVisible(); }

  void Pair(UGuiWidget *label, UGuiWidget *control, int minH)
  {
    if (!Shown(label) && !Shown(control))
    {
      return;
    }
    if (Cols > 1)
    {
      Items.push_back({label, Row, 0, 1, 1, LabelH});
      Items.push_back({control, Row, 1, 1, 1, minH});
      ++Row;
      return;
    }
    Items.push_back({label, Row++, 0, 1, 1, LabelH});
    Items.push_back({control, Row++, 0, 1, 1, minH});
  }

  void Span(UGuiWidget *w, int minH)
  {
    if (!Shown(w))
    {
      return;
    }
    Items.push_back({w, Row++, 0, 1, Cols, minH});
  }

  void Twin(UGuiWidget *a, UGuiWidget *b)
  {
    if (!Shown(a) && !Shown(b))
    {
      return;
    }
    if (Cols > 1)
    {
      Items.push_back({a, Row, 0, 1, 1, CheckH});
      Items.push_back({b, Row, 1, 1, 1, CheckH});
      ++Row;
      return;
    }
    if (Shown(a))
    {
      Items.push_back({a, Row++, 0, 1, 1, CheckH});
    }
    if (Shown(b))
    {
      Items.push_back({b, Row++, 0, 1, 1, CheckH});
    }
  }
};

} // namespace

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

std::vector<GuiGridItem>
UWorldGenSettingsForm::BuildBasicGridItems(const GuiGridSpec &spec) const
{
  const int fieldH = Theme ? Theme->FontSizeBody + Theme->Padding * 2 : 32;
  const int descH = Theme ? Theme->FontSizeBody * 2 + Theme->Padding : 36;
  UWorldGenGridBuilder b;
  b.Cols = std::max(1, spec.columns);
  b.LabelH = Theme ? Theme->FontSizeBody + Theme->Padding : 28;
  b.CheckH = b.LabelH;

  b.Pair(GeneratorCaption, GeneratorList,
         GeneratorList ? GeneratorList->GetPreferredHeight() : fieldH * 3);
  b.Span(GeneratorDescLabel, descH);
  b.Pair(PresetLabel, PresetList,
         PresetList ? PresetList->GetPreferredHeight() : fieldH * 3);
  b.Pair(SeedLabel, SeedInput, fieldH);
  b.Pair(FlatYLabel, FlatYField, fieldH);
  b.Twin(TreesBox, StructuresBox);
  b.Twin(SettlementsBox, StructureGridV2Box);
  b.Twin(CavesBox, OresBox);
  b.Twin(WaterBox, nullptr);
  return std::move(b.Items);
}

std::vector<GuiGridItem>
UWorldGenSettingsForm::BuildAdvancedGridItems(const GuiGridSpec &spec) const
{
  const int labelH = Theme ? Theme->FontSizeBody + Theme->Padding : 28;
  const int fieldH = Theme ? Theme->FontSizeBody + Theme->Padding * 2 : 32;
  const int checkH = labelH;
  const int descH = Theme ? Theme->FontSizeBody * 2 + Theme->Padding : 36;
  const int hintH = Theme ? Theme->FontSizeBody * 3 + Theme->Padding : 48;
  UWorldGenGridBuilder b;
  b.Cols = std::max(1, spec.columns);
  b.LabelH = labelH;
  b.CheckH = checkH;

  b.Span(ResetPresetButton, fieldH);

  b.Span(TerrainSectionLabel, labelH);
  b.Pair(TerrainRoughnessLabel, TerrainRoughnessField, fieldH);
  b.Pair(TerrainErosionLabel, TerrainErosionField, fieldH);
  b.Pair(VegetationDensityLabel, VegetationDensityField, fieldH);
  b.Pair(StructureDensityLabel, StructureDensityField, fieldH);
  b.Pair(DecorationDensityLabel, DecorationDensityField, fieldH);
  b.Pair(OreDensityLabel, OreDensityField, fieldH);
  b.Pair(SeaLevelLabel, SeaLevelField, fieldH);
  b.Pair(MaxHeightLabel, MaxHeightField, fieldH);
  b.Pair(BedrockTopYLabel, BedrockTopYField, fieldH);
  b.Twin(GroundCoverBox, DecorationBox);

  b.Span(BiomesSectionLabel, labelH);
  b.Pair(BiomeBlendLabel, BiomeBlendField, fieldH);
  b.Pair(BiomeForestLabel, BiomeForestField, fieldH);
  b.Pair(BiomeDesertLabel, BiomeDesertField, fieldH);
  b.Pair(BiomePlainsLabel, BiomePlainsField, fieldH);
  b.Pair(BiomeHillsLabel, BiomeHillsField, fieldH);
  b.Pair(BiomeTundraLabel, BiomeTundraField, fieldH);

  b.Span(CavesFluidsSectionLabel, labelH);
  b.Pair(CaveMinYLabel, CaveMinYField, fieldH);
  b.Pair(CaveMaxDepthLabel, CaveMaxDepthField, fieldH);
  b.Span(RavinesBox, checkH);
  b.Pair(RavineRarityLabel, RavineRarityField, fieldH);
  b.Pair(RavineAquaticMaxDepthLabel, RavineAquaticMaxDepthField, fieldH);
  b.Span(RavineFillWaterBox, checkH);
  b.Twin(LavaBox, FireBox);

  b.Span(EngineSectionLabel, labelH);
  b.Pair(WorldGenPackIdLabel, WorldGenPackList,
         WorldGenPackList ? WorldGenPackList->GetPreferredHeight() : fieldH * 2);
  b.Span(WorldGenPackDescLabel, descH);
  b.Pair(TerrainBackendLabel, TerrainBackendList,
         TerrainBackendList ? TerrainBackendList->GetPreferredHeight()
                            : fieldH * 2);
  b.Pair(CaveThresholdLabel, CaveThresholdField, fieldH);
  b.Pair(CaveScaleLabel, CaveScaleField, fieldH);
  b.Pair(CaveStyleLabel, CaveStyleList,
         CaveStyleList ? CaveStyleList->GetPreferredHeight() : fieldH * 2);
  b.Span(TerrainQualityLabel, labelH);
  b.Twin(UnifiedHeightFieldBox, DensityRefineParityBox);
  b.Twin(AnalyticValleysBox, MudflowErosionBox);
  b.Span(TerrainQualityHintLabel, hintH);
  return std::move(b.Items);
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
