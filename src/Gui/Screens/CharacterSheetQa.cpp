#include "Gui/Screens/CharacterSheetScreen.h"
#include "Game/Inventory/SlotInteraction.h"
#include "Gui/Core/GuiContext.h"
#include "Gui/Interfaces/IUCharacterStatsViewModel.h"
#include "Gui/Widgets/GuiButton.h"
#include "Gui/Widgets/GuiSlot.h"
#include "Gui/Widgets/GuiTabBar.h"
#include "Gui/Widgets/GuiTextInput.h"
#include <array>
#include <fstream>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace cutum
{

void UCharacterSheetScreen::RunInventoryQa(const std::string &path)
{
  nlohmann::json report;
  report["layouts"] = nlohmann::json::array();
  bool passed = true;
  const auto scale = Context->GetUiScale();
  const int width = ViewportW, height = ViewportH;
  SetVisible(true);
  for (auto size :
       std::array<std::pair<int, int>, 2>{{{1280, 720}, {1920, 1080}}})
    for (float ui : {1.f, 1.5f, 2.f})
    {
      Context->ApplyUiScale(ui);
      OnMetricsChanged(Context->GetMetrics());
      OnViewportChanged(size.first, size.second);
      for (int section = 0; section < 4; ++section)
      {
        SetSection(section);
        Relayout();
        bool ok = true;
        int controls = 0;
        auto test = [&](UGuiWidget *widget)
        {
          auto b = widget->GetBounds();
          ++controls;
          ok = ok && b.W > 0 && b.H > 0 && b.X >= 0 && b.Y >= 0 &&
               b.X + b.W <= size.first && b.Y + b.H <= size.second &&
               Root->HitTest(b.X + b.W / 2, b.Y + b.H / 2) == widget;
        };
        if (section < 2)
        {
          for (auto *slot : Widgets.BagSlots)
            test(slot);
          test(Widgets.Search);
          test(Widgets.SortButton);
          test(Widgets.DropButton);
        }
        if (section == 1)
        {
          for (auto *slot : Widgets.ArmorSlots)
            test(slot);
          for (auto *slot : Widgets.ToolSlots)
            test(slot);
        }
        if (section == 3)
        {
          for (auto *button : Widgets.AppearanceButtons)
            test(button);
          test(Widgets.AppearanceRandomize);
          test(Widgets.AppearanceApply);
          test(Widgets.AppearanceCancel);
        }
        report["layouts"].push_back({{"width", size.first},
                                     {"height", size.second},
                                     {"scale", ui},
                                     {"section", section},
                                     {"controls", controls},
                                     {"passed", ok}});
        passed = passed && ok;
      }
    }
  Context->ApplyUiScale(scale);
  OnMetricsChanged(Context->GetMetrics());
  OnViewportChanged(width, height);
  bool activeRowHandDrag = false;
  if (Stats)
  {
    size_t oldBar = 0, oldSlot = 0;
    uint64_t expectedInstanceId = 0;
    if (Stats->PrepareActiveRowHandDragQa(2, 1, oldBar, oldSlot,
                                          expectedInstanceId))
    {
      SetSection(1);
      RefreshLabels();
      auto bounds = Widgets.ToolSlots[0]->GetBounds();
      GuiMouseEvent event;
      event.X = bounds.X + bounds.W / 2;
      event.Y = bounds.Y + bounds.H / 2;
      Widgets.ToolSlots[0]->OnMouseDown(event);
      event.X += 32;
      Widgets.ToolSlots[0]->OnMouseMove(event);
      const DragState *drag = Stats->GetActiveDrag();
      activeRowHandDrag = Stats->IsDragging() && drag &&
                          drag->source.bar == 2 && drag->source.slot == 1 &&
                          drag->entry.instanceId == expectedInstanceId;
      Stats->CancelDrag();
      Widgets.ToolSlots[0]->ClearPressState();
      Stats->RestoreActiveRowHandDragQa(oldBar, oldSlot);
    }
  }
  report["active_row_hand_drag"] = activeRowHandDrag;
  passed = passed && activeRowHandDrag;
  SetSection(0);
  report["passed"] = passed;
  std::ofstream output(path);
  output << report.dump(2) << '\n';
}

void UCharacterSheetScreen::RunAppearanceQa(const std::string &reportPath)
{
  if (!Stats || Stats->GetCharacterLookSnapshot().typeId != "human")
    throw std::runtime_error("Appearance UI QA requires controlled human");
  const auto original = Stats->GetCharacterLookSnapshot();
  SetVisible(true);
  if (Hosted)
    SetSection(3);
  else
    Widgets.AppearanceToggle->Activate();
  Widgets.AppearanceTabs->SetActiveTab(0);
  AppearanceCategory = 0;
  Widgets.AppearanceButtons[0]->Activate();
  Widgets.AppearanceButtons[1]->Activate();
  Widgets.AppearanceButtons[2]->Activate();
  Widgets.AppearanceButtons[2]->Activate();
  Widgets.AppearanceButtons[3]->Activate();
  const auto desired = DraftAppearance;
  const auto outfit = DraftSkin;
  const bool draftIsolated =
      Stats->GetCharacterLookSnapshot().humanAppearance.Key() ==
          original.humanAppearance.Key() &&
      Stats->GetCharacterLookSnapshot().skinId == original.skinId;
  const bool previewWorks = PreviewTexture != 0;
  Widgets.AppearanceApply->Activate();
  auto applied = Stats->GetCharacterLookSnapshot();
  const bool appliedOk =
      applied.humanAppearance.Key() == desired.Key() && applied.skinId == outfit;
  const bool userSaved =
      Stats && Stats->SaveAndVerifyAppearanceQa(reportPath + ".users.json",
                                                desired, outfit);
  if (Hosted)
    SetSection(3);
  else
    Widgets.AppearanceToggle->Activate();
  Widgets.AppearanceButtons[2]->Activate();
  Widgets.AppearanceCancel->Activate();
  const bool cancelled =
      Stats->GetCharacterLookSnapshot().humanAppearance.Key() ==
          desired.Key() &&
      Stats->GetCharacterLookSnapshot().skinId == outfit;
  nlohmann::json layouts = nlohmann::json::array();
  if (Hosted)
    SetSection(3);
  else
    Widgets.AppearanceToggle->Activate();
  for (auto size :
       std::array<std::pair<int, int>, 2>{{{1280, 720}, {640, 480}}})
  {
    OnViewportChanged(size.first, size.second);
    bool valid = true;
    auto checkBtn = [&](UGuiButton *b)
    {
      const auto rect = b->GetBounds();
      valid =
          valid && rect.W > 0 && rect.H > 0 && rect.X >= 0 && rect.Y >= 0 &&
          rect.X + rect.W <= size.first && rect.Y + rect.H <= size.second &&
          Root->HitTestFocusable(rect.X + rect.W / 2, rect.Y + rect.H / 2) == b;
    };
    for (auto *b : Widgets.AppearanceButtons)
      checkBtn(b);
    checkBtn(Widgets.AppearanceRandomize);
    checkBtn(Widgets.AppearanceApply);
    checkBtn(Widgets.AppearanceCancel);
    layouts.push_back({{"width", size.first},
                       {"height", size.second},
                       {"controls_reachable", valid}});
  }
  const bool restored =
      Stats->ApplyHumanAppearance(original.humanAppearance, original.skinId);
  EditingAppearance = false;
  DraftInitialized = false;
  OnViewportChanged(1280, 720);
  RefreshLabels();
  if (Hosted)
    SetSection(3);
  else
    Widgets.AppearanceToggle->Activate();
  Widgets.AppearanceButtons[0]->Activate();
  Widgets.AppearanceButtons[2]->Activate();
  Widgets.AppearanceButtons[2]->Activate();
  bool passed = draftIsolated && previewWorks && appliedOk && cancelled &&
                restored && userSaved;
  for (const auto &layout : layouts)
    passed = passed && layout["controls_reachable"].get<bool>();
  nlohmann::json report = {{"passed", passed},
                           {"draft_isolated", draftIsolated},
                           {"preview_rendered", previewWorks},
                           {"apply", appliedOk},
                           {"cancel", cancelled},
                           {"original_selection_restored", restored},
                           {"user_save_serialized", userSaved},
                           {"layouts", layouts}};
  std::ofstream file(reportPath);
  file << report.dump(2) << '\n';
  file.close();
  if (!passed)
    throw std::runtime_error("Appearance UI QA failed");
}

} // namespace cutum
