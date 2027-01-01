#include "Game/TrialController.hpp"

#include "Commands/ChatRouter.hpp"

#include <cmath>
#include <cstdio>

namespace Smokes::Game {

namespace {
constexpr float kFastTimescale = 10.0f;
constexpr float kNormalTimescale = 1.0f;
constexpr float kMaxFlightSeconds = 6.0f;
constexpr int kResetSettleTicks = 10;
constexpr int kPinPullTicks = 16;
constexpr int kThrowReleaseTicks = 2;
} // namespace

void TrialController::StartSearch(
    Vec3 Origin,
    Vec3 Target,
    Optimizer::OptimizerConfig Config) noexcept {
    std::scoped_lock Lock(m_Mutex);
    m_State = TrialState::Idle;
    m_Target = Target;
    m_IsDemo = false;
    m_Optimizer = std::make_unique<Optimizer::SmokeOptimizer>(Origin, Target, Config);

    m_Bridge.ExecuteCommand("sv_cheats 1");
    m_Bridge.ExecuteCommand("sv_infinite_ammo 1");
    m_Bridge.ExecuteCommand("mp_ignore_round_win_conditions 1");
    m_Bridge.ExecuteCommand("give weapon_smokegrenade");
    m_Bridge.ExecuteCommand("slot8");
    m_Bridge.PrintChat("[Smokes] Search started...");

    BeginNextTrial();
}

void TrialController::StartDemo(const ThrowSpec& Spec) noexcept {
    std::scoped_lock Lock(m_Mutex);
    m_IsDemo = true;
    m_CurrentSpec = Spec;
    m_State = TrialState::Reset;
    m_StateTicks = 0;
    m_FlightElapsed = 0.0f;
    m_Bridge.SetTimescale(kNormalTimescale);
    m_Bridge.PrintChat("[Smokes] Replaying best lineup...");
}

void TrialController::Stop() noexcept {
    std::scoped_lock Lock(m_Mutex);
    m_State = TrialState::Idle;
    m_IsDemo = false;
    m_CurrentSpec.reset();
    m_StateTicks = 0;
    m_FlightElapsed = 0.0f;
    m_Bridge.ExecuteCommand("-attack");
    m_Bridge.ExecuteCommand("-attack2");
    m_Bridge.ExecuteCommand("-jump");
    m_Bridge.ExecuteCommand("-forward");
    m_Bridge.SetTimescale(kNormalTimescale);
}

void TrialController::BeginNextTrial() noexcept {
    if (!m_Optimizer) {
        Stop();
        return;
    }
    const auto Next = m_Optimizer->SuggestNext();
    if (!Next.has_value()) {
        if (const auto Best = m_Optimizer->GetBestResult();
            Best.has_value() && !Best->TimedOut) {
            m_Bridge.PrintChat(
                Commands::FormatLineupSummary(*Best, m_Optimizer->GetStabilityReport()));
        } else {
            m_Bridge.PrintChat("[Smokes] Search finished with no valid smoke.");
        }
        m_State = TrialState::Idle;
        m_IsDemo = false;
        m_CurrentSpec.reset();
        m_Bridge.SetTimescale(kNormalTimescale);
        return;
    }
    m_CurrentSpec = Next;
    m_State = TrialState::Reset;
    m_StateTicks = 0;
    m_FlightElapsed = 0.0f;
}

void TrialController::FinishTrial(std::optional<Vec3> DetonationPos, bool TimedOut) noexcept {
    m_Bridge.SetTimescale(kNormalTimescale);
    if (m_IsDemo) {
        m_State = TrialState::Idle;
        m_IsDemo = false;
        m_CurrentSpec.reset();
        return;
    }
    if (!m_Optimizer || !m_CurrentSpec.has_value()) {
        m_State = TrialState::Idle;
        return;
    }

    const double Loss = (!TimedOut && DetonationPos.has_value())
                            ? ComputeLoss(*DetonationPos, m_Target)
                            : kTimeoutLoss;
    m_Optimizer->Observe(TrialResult{*m_CurrentSpec, DetonationPos, Loss, TimedOut});
    BeginNextTrial();
}

void TrialController::OnTick(
    InputButtons& OutButtons,
    Angle& OutAngle,
    float DeltaTime) noexcept {
    std::scoped_lock Lock(m_Mutex);
    if (m_State == TrialState::Idle || !m_CurrentSpec.has_value()) {
        return;
    }

    const ThrowSpec& Spec = *m_CurrentSpec;
    OutButtons = InputButtons{};
    OutAngle = Spec.ViewAngle;

    switch (m_State) {
    case TrialState::Reset: {
        if (m_StateTicks == 0) {
            m_Bridge.SetTimescale(kNormalTimescale);
            m_Bridge.ExecuteCommand("ent_remove_all smokegrenade_projectile");
            char Cmd[192];
            std::snprintf(
                Cmd,
                sizeof(Cmd),
                "setpos_exact %.3f %.3f %.3f; setang %.4f %.4f 0; slot8",
                Spec.Origin.X,
                Spec.Origin.Y,
                Spec.Origin.Z,
                Spec.ViewAngle.Pitch,
                Spec.ViewAngle.Yaw);
            m_Bridge.ExecuteCommand(Cmd);
            m_Bridge.ZeroVelocity();
        }
        ++m_StateTicks;
        if (m_StateTicks >= kResetSettleTicks) {
            m_State = TrialState::Aim;
            m_StateTicks = 0;
        }
        break;
    }
    case TrialState::Aim: {
        // Hold pin pull long enough for CS2 grenade prime animation before release.
        const bool UseLmb =
            (Spec.Mode.Button == ButtonMode::Lmb || Spec.Mode.Button == ButtonMode::LmbRmb);
        const bool UseRmb =
            (Spec.Mode.Button == ButtonMode::Rmb || Spec.Mode.Button == ButtonMode::LmbRmb);
        OutButtons.Attack = UseLmb;
        OutButtons.Attack2 = UseRmb;
        if (m_StateTicks == 0) {
            if (UseLmb) {
                m_Bridge.ExecuteCommand("+attack");
            }
            if (UseRmb) {
                m_Bridge.ExecuteCommand("+attack2");
            }
        }
        ++m_StateTicks;
        if (m_StateTicks >= kPinPullTicks) {
            m_State = (Spec.RunTicks > 0) ? TrialState::RunHold : TrialState::Throw;
            m_StateTicks = 0;
        }
        break;
    }
    case TrialState::RunHold: {
        OutButtons.Attack = (Spec.Mode.Button == ButtonMode::Lmb || Spec.Mode.Button == ButtonMode::LmbRmb);
        OutButtons.Attack2 = (Spec.Mode.Button == ButtonMode::Rmb || Spec.Mode.Button == ButtonMode::LmbRmb);
        OutButtons.Forward = true;
        if (m_StateTicks == 0) {
            m_Bridge.ExecuteCommand("+forward");
        }
        ++m_StateTicks;
        if (m_StateTicks >= Spec.RunTicks) {
            m_State = TrialState::Throw;
            m_StateTicks = 0;
        }
        break;
    }
    case TrialState::Throw: {
        // Release buttons on throw tick; apply Jump / W+Jump if requested.
        const bool NeedsJump = (Spec.Mode.Move == MoveMode::Jump ||
                                Spec.Mode.Move == MoveMode::WJump ||
                                Spec.Mode.Move == MoveMode::RunJump);
        const bool NeedsForward = (Spec.Mode.Move == MoveMode::WJump ||
                                   Spec.Mode.Move == MoveMode::Run ||
                                   Spec.Mode.Move == MoveMode::RunJump);
        OutButtons.Jump = NeedsJump && (m_StateTicks == 0);
        OutButtons.Forward = NeedsForward && (m_StateTicks == 0);
        if (m_StateTicks == 0) {
            if (NeedsForward) {
                m_Bridge.ExecuteCommand("+forward");
            }
            if (NeedsJump) {
                m_Bridge.ExecuteCommand("+jump");
            }
            if (Spec.Mode.Button == ButtonMode::Lmb || Spec.Mode.Button == ButtonMode::LmbRmb) {
                m_Bridge.ExecuteCommand("-attack");
            }
            if (Spec.Mode.Button == ButtonMode::Rmb || Spec.Mode.Button == ButtonMode::LmbRmb) {
                m_Bridge.ExecuteCommand("-attack2");
            }
        } else {
            if (NeedsJump) {
                m_Bridge.ExecuteCommand("-jump");
            }
            if (NeedsForward) {
                m_Bridge.ExecuteCommand("-forward");
            }
        }
        ++m_StateTicks;
        if (m_StateTicks >= kThrowReleaseTicks) {
            m_State = TrialState::FastForward;
            m_StateTicks = 0;
        }
        break;
    }
    case TrialState::FastForward: {
        if (!m_IsDemo) {
            m_Bridge.SetTimescale(kFastTimescale);
        }
        m_FlightElapsed = 0.0f;
        m_State = TrialState::WaitDetonate;
        break;
    }
    case TrialState::WaitDetonate: {
        if (std::isfinite(DeltaTime) && DeltaTime > 0.0f) {
            m_FlightElapsed += DeltaTime;
        }
        if (m_FlightElapsed >= kMaxFlightSeconds) {
            FinishTrial(std::nullopt, true);
        }
        break;
    }
    case TrialState::Idle:
        break;
    }
}

void TrialController::OnSmokeDetonated(Vec3 Pos) noexcept {
    std::scoped_lock Lock(m_Mutex);
    if (m_State == TrialState::WaitDetonate || m_State == TrialState::FastForward) {
        FinishTrial(Pos, false);
    }
}

std::optional<TrialResult> TrialController::GetBestResult() const noexcept {
    if (!m_Optimizer) {
        return std::nullopt;
    }
    return m_Optimizer->GetBestResult();
}

int TrialController::GetTrialCount() const noexcept {
    if (!m_Optimizer) {
        return 0;
    }
    return m_Optimizer->GetTrialCount();
}

} // namespace Smokes::Game
