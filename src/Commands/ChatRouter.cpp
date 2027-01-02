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
        if (Cmd == "!go") {
            Result.Kind = CommandKind::Demo;
            return Result;
        }
        if (Cmd == "!next") {
            Result.Kind = CommandKind::Next;
            return Result;
        }
        if (Cmd == "!status") {
            Result.Kind = CommandKind::Status;
            return Result;
        }
        if (Cmd == "!help") {
            Result.Kind = CommandKind::Help;
            return Result;
        }
        if (Cmd == "!fuzz") {
            std::size_t CountIdx = 1;
            if (Tokens.size() >= 2 && (Tokens[1] == "jump" || Tokens[1] == "j")) {
                Result.FuzzJumpOnly = true;
                CountIdx = 2;
            }
            if (Tokens.size() > CountIdx) {
                int Count = 0;
                if (!ParseInt(Tokens[CountIdx], Count) || Count < 1 || Count > 150) {
                    Result.Error = "Usage: !fuzz [jump] [1..150]";
                    return Result;
                }
                Result.FuzzCount = Count;
            }
            Result.Kind = CommandKind::Fuzz;
            return Result;
        }
        if (Cmd == "!pick") {
            if (Tokens.size() >= 2 && (Tokens[1] == "origin" || Tokens[1] == "from" ||
                                       Tokens[1] == "throw" || Tokens[1] == "pos")) {
                Result.Kind = CommandKind::PickOrigin;
            } else {
                Result.Kind = CommandKind::Pick;
            }
            return Result;
        }
        if (Cmd == "!search") {
            if (Tokens.size() >= 2) {
                int Depth = 0;
                if (!ParseInt(Tokens[1], Depth) || Depth <= 0) {
                    Result.Error = "Usage: !search [ndepth>0]";
                    return Result;
                }
                Result.Depth = Depth;
            }
            Result.Kind = CommandKind::Search;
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

std::string FormatLineupSummary(const TrialResult& Best,
                                std::optional<Optimizer::StabilityReport> Stability) {
    char Buf[512];
    const auto ModeStr = FormatThrowMode(Best.Spec.Mode);
    std::string StabStr;
    if (Stability.has_value()) {
        char StabBuf[64];
        std::snprintf(StabBuf, sizeof(StabBuf), " | Stability: %d/%d (%s)", Stability->Passed,
                      Stability->Total, Stability->IsStable ? "stable" : "fragile - warning");
        StabStr = StabBuf;
    }

    std::string TimeStr;
    if (Best.FlightSeconds > 0.0f) {
        char TimeBuf[32];
        std::snprintf(TimeBuf, sizeof(TimeBuf), " | Bloom: %.2fs",
                      static_cast<double>(Best.FlightSeconds));
        TimeStr = TimeBuf;
    }

    std::snprintf(
        Buf, sizeof(Buf),
        "[SmokeFish] Best dist: %.1fu | Mode: %s (run=%dt)%s | setpos_exact %.2f %.2f %.2f; "
        "setang %.3f %.3f 0%s",
        Best.Loss, ModeStr.c_str(), Best.Spec.RunTicks, TimeStr.c_str(), Best.Spec.Origin.X,
        Best.Spec.Origin.Y, Best.Spec.Origin.Z, Best.Spec.ViewAngle.Pitch, Best.Spec.ViewAngle.Yaw,
        StabStr.c_str());
    return std::string(Buf);
}

} // namespace Smokes::Commands
