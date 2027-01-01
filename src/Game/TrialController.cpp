#include "Game/TrialController.hpp"

#include "Commands/ChatRouter.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace Smokes::Game {

namespace {
constexpr float kFastTimescale = 10.0f;
constexpr float kNormalTimescale = 1.0f;
constexpr float kMaxFlightSeconds = 6.0f;
constexpr int kResetSettleTicks = 36;
constexpr int kPinPullTicks = 24;
constexpr int kThrowReleaseTicks = 2;
constexpr auto kSimTickBudget = std::chrono::milliseconds(3);
} // namespace

void TrialController::StartSearch(Vec3 Origin, Vec3 Target,
                                  Optimizer::OptimizerConfig Config) noexcept {
    std::scoped_lock Lock(m_Mutex);
    m_State = TrialState::Idle;
    m_Target = Target;
    m_IsDemo = false;
    m_LastSimBest.reset();
    m_Optimizer = std::make_unique<Optimizer::SmokeOptimizer>(Origin, Target, Config);

    m_Bridge.ExecuteCommand("sv_cheats 1");
    m_Bridge.ExecuteCommand("sv_infinite_ammo 1");
    m_Bridge.ExecuteCommand("mp_ignore_round_win_conditions 1");
    m_Bridge.ExecuteCommand("give weapon_smokegrenade");
    m_Bridge.ExecuteCommand("slot8");
    m_Bridge.PrintChat("[Smokes] Search started...");

    BeginNextTrial();
}

void TrialController::StartSimSearch(Vec3 Origin, Vec3 Target,
                                     Optimizer::OptimizerConfig Config) noexcept {
    std::scoped_lock Lock(m_Mutex);
    if (m_Bridge.GetWorldTracer() == nullptr) {
        return;
    }
    m_State = TrialState::Simulating;
    m_IsDemo = false;
    m_Target = Target;
    m_SimConfig = Config;
    m_SimStage = SimStage::Search;
    m_SimBestSeen = kTimeoutLoss;
    m_SimTrialsSinceImprove = 0;
    m_RefineStep = 2.0f;
    m_RefineEvals = 0;
    m_RefineDirIdx = 0;
    m_RefineImproved = false;
    m_StabIdx = 0;
    m_StabPassed = 0;
    m_SimStartTime = std::chrono::steady_clock::now();
    m_CurrentSpec.reset();
    m_Optimizer = std::make_unique<Optimizer::SmokeOptimizer>(Origin, Target, Config);
    m_Bridge.PrintHudChatOnly(" \x01[Smokes] Searching... (\x04!stop\x01 to cancel)");
}

void TrialController::StartDemo(const ThrowSpec& Spec) noexcept {
    std::scoped_lock Lock(m_Mutex);
    m_State = TrialState::Idle;
    m_IsDemo = false;
    m_CurrentSpec.reset();
    m_Bridge.SetMouseButtons(false, false);
    m_Bridge.SetTimescale(kNormalTimescale);
    char Cmd[224];
    std::snprintf(
        Cmd, sizeof(Cmd), "sv_cheats 1; setpos_exact %.3f %.3f %.3f; setang %.4f %.4f 0; slot8",
        Spec.Origin.X, Spec.Origin.Y, Spec.Origin.Z, Spec.ViewAngle.Pitch, Spec.ViewAngle.Yaw);
    m_Bridge.ExecuteCommand(Cmd);
}

void TrialController::Stop() noexcept {
    std::scoped_lock Lock(m_Mutex);
    m_State = TrialState::Idle;
    m_IsDemo = false;
    m_CurrentSpec.reset();
    m_StateTicks = 0;
    m_FlightElapsed = 0.0f;
    m_Bridge.SetMouseButtons(false, false);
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
        if (const auto Best = m_Optimizer->GetBestResult(); Best.has_value() && !Best->TimedOut) {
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

void TrialController::StepSimSearch() noexcept {
    const auto* Tracer = m_Bridge.GetWorldTracer();
    if (Tracer == nullptr || !m_Optimizer) {
        m_State = TrialState::Idle;
        return;
    }

    const auto SliceStart = std::chrono::steady_clock::now();
    constexpr int kRefineMaxEvals = 32;

    while (m_State == TrialState::Simulating) {
        if (m_SimStage == SimStage::Search) {
            bool SearchDone = (m_Optimizer->GetPhase() == Optimizer::SearchPhase::Done);
            if (!SearchDone) {
                const auto Spec = m_Optimizer->SuggestNext();
                if (!Spec.has_value()) {
                    SearchDone = true;
                } else {
                    const auto Landing = Optimizer::SimulateSmoke(*Spec, *Tracer);
                    const bool TimedOut = !Landing.has_value();
                    const double Loss = TimedOut ? kTimeoutLoss : ComputeLoss(*Landing, m_Target);
                    m_Optimizer->Observe(TrialResult{*Spec, Landing, Loss, TimedOut});
                    if (Loss + 1.0 < m_SimBestSeen) {
                        m_SimBestSeen = Loss;
                        m_SimTrialsSinceImprove = 0;
                    } else {
                        ++m_SimTrialsSinceImprove;
                    }
                    if (m_SimBestSeen <= m_SimConfig.Tolerance ||
                        (m_Optimizer->GetTrialCount() >= 80 && m_SimTrialsSinceImprove >= 120) ||
                        m_Optimizer->GetPhase() == Optimizer::SearchPhase::Done) {
                        SearchDone = true;
                    }
                }
            }
            if (SearchDone) {
                const auto Best = m_Optimizer->GetBestResult();
                if (!Best.has_value() || Best->TimedOut) {
                    m_State = TrialState::Idle;
                    m_Bridge.PrintChat("[Smokes] No valid smoke found in simulation.");
                    return;
                }
                m_SimRefined = *Best;
                m_RefineStep = 2.0f;
                m_RefineEvals = 0;
                m_RefineDirIdx = 0;
                m_RefineImproved = false;
                m_SimStage = SimStage::Refine;
            }
        } else if (m_SimStage == SimStage::Refine) {
            if (m_RefineEvals >= kRefineMaxEvals || m_RefineStep < 0.05f) {
                m_StabIdx = 0;
                m_StabPassed = 0;
                m_SimStage = SimStage::Stability;
            } else {
                const Angle Offsets[4] = {
                    {m_RefineStep, 0.0f},
                    {-m_RefineStep, 0.0f},
                    {0.0f, m_RefineStep},
                    {0.0f, -m_RefineStep},
                };
                const auto& Off = Offsets[m_RefineDirIdx];
                ThrowSpec Cand = m_SimRefined.Spec;
                Cand.ViewAngle.Pitch = std::clamp(Cand.ViewAngle.Pitch + Off.Pitch, -89.0f, 10.0f);
                Cand.ViewAngle.Yaw = NormalizeYaw(Cand.ViewAngle.Yaw + Off.Yaw);

                ++m_RefineEvals;
                if (const auto Landing = Optimizer::SimulateSmoke(Cand, *Tracer);
                    Landing.has_value()) {
                    const double Loss = ComputeLoss(*Landing, m_Target);
                    if (Loss < m_SimRefined.Loss) {
                        m_SimRefined = TrialResult{Cand, Landing, Loss, false};
                        m_RefineImproved = true;
                    }
                }

                ++m_RefineDirIdx;
                if (m_RefineDirIdx >= 4) {
                    if (!m_RefineImproved) {
                        m_RefineStep *= 0.5f;
                    }
                    m_RefineDirIdx = 0;
                    m_RefineImproved = false;
                }
            }
        } else {
            if (m_StabIdx >= 4) {
                FinishSimSearch();
                return;
            }
            const Angle StabOffs[4] = {{0.2f, 0.0f}, {-0.2f, 0.0f}, {0.0f, 0.2f}, {0.0f, -0.2f}};
            ThrowSpec P = m_SimRefined.Spec;
            P.ViewAngle.Pitch =
                std::clamp(P.ViewAngle.Pitch + StabOffs[m_StabIdx].Pitch, -89.0f, 10.0f);
            P.ViewAngle.Yaw = NormalizeYaw(P.ViewAngle.Yaw + StabOffs[m_StabIdx].Yaw);
            if (const auto L = Optimizer::SimulateSmoke(P, *Tracer);
                L.has_value() && ComputeLoss(*L, m_Target) <= m_SimConfig.Tolerance * 1.5) {
                ++m_StabPassed;
            }
            ++m_StabIdx;
            if (m_StabIdx >= 4) {
                FinishSimSearch();
                return;
            }
        }

        if (std::chrono::steady_clock::now() - SliceStart >= kSimTickBudget) {
            break;
        }
    }
}

void TrialController::FinishSimSearch() noexcept {
    m_State = TrialState::Idle;
    if (!m_Optimizer) {
        return;
    }

    m_LastSimBest = m_SimRefined;
    const auto Ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - m_SimStartTime)
                        .count();
    const Optimizer::StabilityReport Stab{m_StabPassed, 4, m_StabPassed == 4};

    char DoneBuf[192];
    const Vec3 SimLand = m_SimRefined.DetonationPos.value_or(Vec3{});
    std::snprintf(DoneBuf, sizeof(DoneBuf),
                  "[Smokes] Simulated %d throws + refine in %lld ms! "
                  "SimLand=(%.1f, %.1f, %.1f)",
                  m_Optimizer->GetTrialCount(), static_cast<long long>(Ms), SimLand.X, SimLand.Y,
                  SimLand.Z);
    m_Bridge.PrintConsoleOnly(DoneBuf);
    m_Bridge.PrintConsoleOnly(Commands::FormatLineupSummary(m_SimRefined, Stab));

    const std::string ModeStr = Commands::FormatThrowMode(m_SimRefined.Spec.Mode);
    const char* StabColor = Stab.IsStable ? "\x04" : "\x09";
    const char* StabLabel = Stab.IsStable ? "stable" : "fragile";
    char HudBuf[256];
    std::snprintf(HudBuf, sizeof(HudBuf),
                  " \x01[Smokes] Found \x04%s\x01 (\x04%.1fu\x01 off, %s%d/4 %s\x01) in "
                  "\x04%lldms\x01.",
                  ModeStr.c_str(), m_SimRefined.Loss, StabColor, Stab.Passed, StabLabel,
                  static_cast<long long>(Ms));
    m_Bridge.PrintHudChatOnly(HudBuf);
}

void TrialController::OnTick(InputButtons& OutButtons, Angle& OutAngle, float DeltaTime) noexcept {
    std::scoped_lock Lock(m_Mutex);
    if (m_State == TrialState::Simulating) {
        StepSimSearch();
        return;
    }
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
            std::snprintf(Cmd, sizeof(Cmd),
                          "setpos_exact %.3f %.3f %.3f; setang %.4f %.4f 0; slot8", Spec.Origin.X,
                          Spec.Origin.Y, Spec.Origin.Z, Spec.ViewAngle.Pitch, Spec.ViewAngle.Yaw);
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
            m_Bridge.SetMouseButtons(UseLmb, UseRmb);
        }
        ++m_StateTicks;
        if (m_StateTicks >= kPinPullTicks) {
            m_State = (Spec.RunTicks > 0) ? TrialState::RunHold : TrialState::Throw;
            m_StateTicks = 0;
        }
        break;
    }
    case TrialState::RunHold: {
        OutButtons.Attack =
            (Spec.Mode.Button == ButtonMode::Lmb || Spec.Mode.Button == ButtonMode::LmbRmb);
        OutButtons.Attack2 =
            (Spec.Mode.Button == ButtonMode::Rmb || Spec.Mode.Button == ButtonMode::LmbRmb);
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
        const bool NeedsJump =
            (Spec.Mode.Move == MoveMode::Jump || Spec.Mode.Move == MoveMode::WJump ||
             Spec.Mode.Move == MoveMode::RunJump);
        const bool NeedsForward =
            (Spec.Mode.Move == MoveMode::WJump || Spec.Mode.Move == MoveMode::Run ||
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
            m_Bridge.SetMouseButtons(false, false);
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
    case TrialState::Simulating:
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
    std::scoped_lock Lock(m_Mutex);
    if (m_LastSimBest.has_value()) {
        return m_LastSimBest;
    }
    if (!m_Optimizer) {
        return std::nullopt;
    }
    return m_Optimizer->GetBestResult();
}

int TrialController::GetTrialCount() const noexcept {
    std::scoped_lock Lock(m_Mutex);
    if (!m_Optimizer) {
        return 0;
    }
    return m_Optimizer->GetTrialCount();
}

} // namespace Smokes::Game
