#pragma once

#include "AuditTypes.hpp"
#include "Optimizer/GrenadeSim.hpp"

#include <filesystem>
#include <vector>

namespace Smokes::Audit {

struct CsvLoadResult {
    std::vector<GroundTruthRow> Rows;
    int SkippedRows = 0;
};

[[nodiscard]] CsvLoadResult LoadGroundTruthCsv(const std::filesystem::path& CsvPath);

[[nodiscard]] std::vector<Scenario> LoadScenariosCsv(const std::filesystem::path& CsvPath);

[[nodiscard]] ReplaySummary RunGroundTruthReplay(const CsvLoadResult& Loaded,
                                                 const Optimizer::IWorldTracer& Tracer);

} // namespace Smokes::Audit
