#pragma once

#include <cmath>
#include <optional>

namespace Smokes {

constexpr double kElevationPenalty = 1.5;
constexpr double kTimeoutLoss = 9999.0;

struct Vec3 {
    float X = 0.0f;
    float Y = 0.0f;
    float Z = 0.0f;
};

struct Angle {
    float Pitch = 0.0f;
    float Yaw = 0.0f;
};

enum class ButtonMode {
    Lmb,
    Rmb,
    LmbRmb
};

enum class MoveMode {
    Stand,
    Jump,
    WJump,
    Run,
    RunJump
};

struct ThrowMode {
    ButtonMode Button = ButtonMode::Lmb;
    MoveMode Move = MoveMode::Stand;

    [[nodiscard]] constexpr bool operator==(const ThrowMode&) const noexcept = default;
};

struct ThrowSpec {
    Vec3 Origin{};
    Angle ViewAngle{};
    ThrowMode Mode{};
    int RunTicks = 0;
};

struct TrialResult {
    ThrowSpec Spec{};
    std::optional<Vec3> DetonationPos{};
    double Loss = kTimeoutLoss;
    bool TimedOut = false;
};

[[nodiscard]] inline double ComputeLoss(const Vec3& Landing, const Vec3& Target) noexcept {
    const double Dx = static_cast<double>(Landing.X) - static_cast<double>(Target.X);
    const double Dy = static_cast<double>(Landing.Y) - static_cast<double>(Target.Y);
    const double Dz = static_cast<double>(Landing.Z) - static_cast<double>(Target.Z);
    return std::hypot(Dx, Dy) + kElevationPenalty * std::abs(Dz);
}

[[nodiscard]] inline float NormalizeYaw(float Yaw) noexcept {
    float Wrapped = std::fmod(Yaw + 180.0f, 360.0f);
    if (Wrapped < 0.0f) {
        Wrapped += 360.0f;
    }
    Wrapped -= 180.0f;
    if (Wrapped == -180.0f && Yaw > 0.0f) {
        return 180.0f;
    }
    return Wrapped;
}

} // namespace Smokes
