#pragma once

#include "Common/Types.hpp"
#include "Optimizer/SmokeOptimizer.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace Smokes::Commands {

enum class CommandKind {
    None,
    SetTargetCrosshair,
    SetTargetHere,
    Pick,
    PickOrigin,
    Find,
    Stop,
    Demo,
    Status,
    Help
};

struct ParsedCommand {
    CommandKind Kind = CommandKind::None;
    double Tolerance = 25.0;
    int Budget = 150;
    std::string Error;
};

[[nodiscard]] ParsedCommand ParseChatCommand(std::string_view Message) noexcept;

[[nodiscard]] std::string FormatThrowMode(ThrowMode Mode);

[[nodiscard]] std::string FormatLineupSummary(const TrialResult& Best,
                                              std::optional<Optimizer::StabilityReport> Stability);

} // namespace Smokes::Commands
