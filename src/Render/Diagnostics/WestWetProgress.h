#pragma once

#include <cstdint>
#include <glm/vec3.hpp>

namespace cutum::west_wet_progress
{

inline bool Selected(glm::ivec3 ground)
{
  return ground.x == 1 && ground.y == 0 && ground.z == 3;
}

enum SourceChange : unsigned
{
  World = 1u << 0,
  Epoch = 1u << 1,
  Ground = 1u << 2,
  Catalog = 1u << 3,
  ScanBand = 1u << 4,
  VerticalProfile = 1u << 5,
  Sections = 1u << 6,
  FinalValidation = 1u << 7,
};

struct ScanProgress
{
  unsigned Steps{}, Starts{}, Resets{}, ResetMask{}, AcceptedColumns{}, CpuComplete{};
  int FirstCursor{-1}, LastCursor{-1};
  unsigned EstimateRefusals{}, ClockRefusals{}, SharedDeadlineRefusals{};
  double LastEstimateLeftMs{-1.0}, LastLocalLeftMs{-1.0};
  double LastSharedBudgetMs{-1.0}, LastSharedRemainingMs{-1.0};
};

struct OtherScan
{
  bool Observed{};
  glm::ivec3 Key{0};
  ScanProgress Progress;
};

struct Paint
{
  unsigned RefreshCalls{};
  glm::ivec3 EarlyGround{0};
  int EarlyCursorBefore{-1}, EarlyCursorAfter{-1};
  int EarlyColumns{}, CombinedColumns{};
  unsigned RefreshesUsingEarlyBudget{};
  double EarlySharedRemainingMs{-1.0};
  double RefreshSharedBudgetMs{-1.0}, RefreshSharedRemainingMs{-1.0};
  glm::ivec3 ActiveBefore{0}, ActiveAfter{0};
  bool HadActiveBefore{}, HadActiveAfter{};
  unsigned Offers{}, OtherOffers{}, BlockedByOther{}, Cached{};
  unsigned DirtyInvalidations{}, DirtyResets{}, Cancellations{}, WorldClears{};
  ScanProgress SelectedScan;
  OtherScan LastOther, BlockingScan;
  int BlockingCursorOnOffer{-1};
  ScanProgress *CurrentStep{};
  unsigned CacheInstall{}, CacheRefusal{}, StageRefusal{};
  unsigned StageAcknowledged{}, DirtyUploads{}, FullUploadsOfStagedTile{};
  uint64_t Probe{};
  unsigned BeginCalls{};
  const char *Begin{"not_called"};
  bool LocalStateObserved{};
  unsigned LocalFlags{};
  glm::vec3 Eye{0.0f};
  int Viewport[4]{};
  bool ViewObserved{};
  unsigned DirectTargetCalls{}, TargetAttempts{};
  bool Armed{}, WordsRead{}, DrawFinished{};
  uint32_t FragmentInvocations{};
  char DrawRefusal[80]{};
  const char *DrawResult{"not_attempted"};
  const char *Write{"not_attempted"};

  ScanProgress &BeginScan(glm::ivec3 key)
  {
    if (Selected(key))
      return SelectedScan;
    if (!LastOther.Observed || LastOther.Key!=key)
      LastOther={true,key,{}};
    return LastOther.Progress;
  }

  void RecordBlocked(glm::ivec3 owner,int cursor)
  {
    ++BlockedByOther;
    BlockingCursorOnOffer=cursor;
    BlockingScan=LastOther.Observed && LastOther.Key==owner
        ? LastOther : OtherScan{true,owner,{}};
  }
};

// Only the opted-in desktop window owns the receipt. Worker threads and
// ordinary game frames do not allocate, query or write diagnostic state.
inline thread_local Paint *Active{};

inline Paint *ForGround(glm::ivec3 ground)
{
  return Active && Selected(ground) ? Active : nullptr;
}

struct CpuStep
{
  Paint *Row;
  ScanProgress *Progress;
  const int &Cursor;
  const int ColumnsBefore;

  CpuStep(Paint *row,glm::ivec3 key,const int &cursor,int totalStarted)
      : Row(row), Progress(Row?&Row->BeginScan(key):nullptr),
        Cursor(cursor), ColumnsBefore(totalStarted)
  {
    if (Progress)
    {
      if (Progress->Steps++==0)
        Progress->FirstCursor=cursor;
      Row->CurrentStep=Progress;
    }
  }

  void RecordColumns(int totalStarted)
  {
    if (Progress)
      Progress->AcceptedColumns+=static_cast<unsigned>(totalStarted-ColumnsBefore);
  }

  ~CpuStep()
  {
    if (Progress)
    {
      Progress->LastCursor=Cursor;
      Row->CurrentStep=nullptr;
      // Preserve the last matching real step for the recorded blocking key.
      // Another key later in this paint cannot overwrite this witness.
      if (Progress==&Row->LastOther.Progress && Row->BlockingScan.Observed &&
          Row->BlockingScan.Key==Row->LastOther.Key)
        Row->BlockingScan=Row->LastOther;
    }
  }

  CpuStep(const CpuStep &)=delete;
  CpuStep &operator=(const CpuStep &)=delete;
};

} // namespace cutum::west_wet_progress
