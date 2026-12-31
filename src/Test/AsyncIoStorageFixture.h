#pragma once

#include <filesystem>
#include <cstddef>
#include <nlohmann/json_fwd.hpp>

namespace cutum
{
class UAsyncChunkIO;
using AsyncIoAdmissionQueryProbe = bool (*)(const UAsyncChunkIO &, size_t &);
nlohmann::json RunAsyncIoDeliveryProbe(const std::filesystem::path &root);
nlohmann::json RunAsyncIoStorageProbe(const std::filesystem::path &root);
nlohmann::json RunAsyncIoAdmissionSourceProbe(const std::filesystem::path &root,
                                            AsyncIoAdmissionQueryProbe query);
}
