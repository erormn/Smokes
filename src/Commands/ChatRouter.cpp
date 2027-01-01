#include "Commands/ChatRouter.hpp"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <vector>

namespace Smokes::Commands {

namespace {

[[nodiscard]] std::vector<std::string_view> SplitTokens(std::string_view Input) {
    std::vector<std::string_view> Tokens;
    std::size_t Pos = 0;
    while (Pos < Input.size()) {
        while (Pos < Input.size() && (Input[Pos] == ' ' || Input[Pos] == '\t')) {
            ++Pos;
        }
        const std::size_t Start = Pos;
        while (Pos < Input.size() && Input[Pos] != ' ' && Input[Pos] != '\t') {
            ++Pos;
        }
        if (Pos > Start) {
            Tokens.push_back(Input.substr(Start, Pos - Start));
        }
    }
    return Tokens;
}

[[nodiscard]] bool ParseDouble(std::string_view Token, double& Out) noexcept {
    const auto [Ptr, Ec] = std::from_chars(Token.data(), Token.data() + Token.size(), Out);
    return Ec == std::errc{} && Ptr == Token.data() + Token.size();
}

[[nodiscard]] bool ParseInt(std::string_view Token, int& Out) noexcept {
    const auto [Ptr, Ec] = std::from_chars(Token.data(), Token.data() + Token.size(), Out);
    return Ec == std::errc{} && Ptr == Token.data() + Token.size();
}

} // namespace

ParsedCommand ParseChatCommand(std::string_view Message) noexcept {
    ParsedCommand Result{};
    try {
        const auto Tokens = SplitTokens(Message);
        if (Tokens.empty() || Tokens[0].empty() || Tokens[0][0] != '!') {
            return Result;
        }

        const std::string_view Cmd = Tokens[0];
        if (Cmd == "!target") {
            if (Tokens.size() >= 2 && Tokens[1] == "here") {
                Result.Kind = CommandKind::SetTargetHere;
            } else {
                Result.Kind = CommandKind::SetTargetCrosshair;
            }
            return Result;
        }
        if (Cmd == "!stop") {
            Result.Kind = CommandKind::Stop;
            return Result;
        }
        if (Cmd == "!demo") {
            Result.Kind = CommandKind::Demo;
            return Result;
        }
        if (Cmd == "!status") {
            Result.Kind = CommandKind::Status;
            return Result;
        }
        if (Cmd == "!find") {
            if (Tokens.size() >= 2) {
                double Tol = 0.0;
                if (!ParseDouble(Tokens[1], Tol) || !std::isfinite(Tol) || Tol <= 0.0) {
                    Result.Error = "Usage: !find [tolerance>0] [budget>0]";
                    return Result;
                }
                Result.Tolerance = Tol;
            }
            if (Tokens.size() >= 3) {
                int Budget = 0;
                if (!ParseInt(Tokens[2], Budget) || Budget <= 0) {
                    Result.Error = "Usage: !find [tolerance>0] [budget>0]";
                    return Result;
                }
                Result.Budget = Budget;
            }
            Result.Kind = CommandKind::Find;
            return Result;
        }
    } catch (...) {
        Result.Kind = CommandKind::None;
        Result.Error = "Internal parse error";
    }
    return Result;
}

std::string FormatThrowMode(ThrowMode Mode) {
    std::string Btn;
    switch (Mode.Button) {
    case ButtonMode::Lmb:
        Btn = "LMB";
        break;
    case ButtonMode::Rmb:
        Btn = "RMB";
        break;
    case ButtonMode::LmbRmb:
        Btn = "LMB+RMB";
        break;
    }

    std::string Move;
    switch (Mode.Move) {
    case MoveMode::Stand:
        Move = "Stand";
        break;
    case MoveMode::Jump:
        Move = "Jump";
        break;
    case MoveMode::WJump:
        Move = "WJump";
        break;
    case MoveMode::Run:
        Move = "Run";
        break;
    case MoveMode::RunJump:
        Move = "RunJump";
        break;
    }
    return Btn + "+" + Move;
}

std::string FormatLineupSummary(
    const TrialResult& Best,
    std::optional<Optimizer::StabilityReport> Stability) {
    char Buf[512];
    const auto ModeStr = FormatThrowMode(Best.Spec.Mode);
    std::string StabStr;
    if (Stability.has_value()) {
        char StabBuf[64];
        std::snprintf(
            StabBuf,
            sizeof(StabBuf),
            " | Stability: %d/%d (%s)",
            Stability->Passed,
            Stability->Total,
            Stability->IsStable ? "stable" : "fragile - warning");
        StabStr = StabBuf;
    }

    std::snprintf(
        Buf,
        sizeof(Buf),
        "[Smokes] Best dist: %.1fu | Mode: %s (run=%dt) | setpos_exact %.2f %.2f %.2f; setang %.3f %.3f 0%s",
        Best.Loss,
        ModeStr.c_str(),
        Best.Spec.RunTicks,
        Best.Spec.Origin.X,
        Best.Spec.Origin.Y,
        Best.Spec.Origin.Z,
        Best.Spec.ViewAngle.Pitch,
        Best.Spec.ViewAngle.Yaw,
        StabStr.c_str());
    return std::string(Buf);
}

} // namespace Smokes::Commands
