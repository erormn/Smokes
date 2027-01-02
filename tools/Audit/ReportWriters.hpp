#pragma once

#include "AuditTypes.hpp"

#include <filesystem>
#include <vector>

namespace Smokes::Audit {

[[nodiscard]] bool WriteCs2VerifyCfg(const AuditReport& Report,
                                     const std::filesystem::path& OutPath);

[[nodiscard]] bool SaveBaselineJson(const AuditReport& Report,
                                    const std::filesystem::path& OutPath);

[[nodiscard]] std::vector<BaselineDiff> LoadAndDiffBaseline(
    const AuditReport& Current, const std::filesystem::path& BaselinePath);

} // namespace Smokes::Audit
