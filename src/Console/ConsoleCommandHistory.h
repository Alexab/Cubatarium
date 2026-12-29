#ifndef CONSOLE_COMMAND_HISTORY_H
#define CONSOLE_COMMAND_HISTORY_H

#include <filesystem>
#include <string>
#include <vector>

namespace cutum
{

class UConsoleCommandHistory
{
public:
  static constexpr size_t kMaxEntries = 100;

  UConsoleCommandHistory() = default;
  ~UConsoleCommandHistory();
  UConsoleCommandHistory(const UConsoleCommandHistory &) = delete;
  UConsoleCommandHistory &operator=(const UConsoleCommandHistory &) = delete;
  UConsoleCommandHistory(UConsoleCommandHistory &&) noexcept = default;
  UConsoleCommandHistory &
  operator=(UConsoleCommandHistory &&) noexcept = default;

  void SetFilePath(std::filesystem::path path);
  bool Load();
  bool Save() const;
  bool FlushIfDirty() const;
  bool IsDirty() const noexcept { return Dirty; }

  void Append(std::string line);
  const std::vector<std::string> &Entries() const { return History; }
  const std::filesystem::path &GetFilePath() const noexcept { return FilePath; }

  size_t Size() const { return History.size(); }
  std::string GetFromEnd(size_t indexFromEnd) const;

private:
  std::filesystem::path FilePath;
  std::vector<std::string> History;
  mutable bool Dirty{false};
};

} // namespace cutum

#endif
