#include "Game/TrialController.hpp"

#include "Commands/ChatRouter.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <random>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace Smokes::Game {

namespace {
constexpr float kFastTimescale = 10.0f;
constexpr float kNormalTimescale = 1.0f;
constexpr float kMaxFlightSeconds = 10.0f;
constexpr int kResetSettleTicks = 36;
constexpr int kPinPullTicks = 24;
constexpr int kThrowReleaseTicks = 2;
constexpr int kMaxJumpWaitTicks = 12;
constexpr float kJumpLiftThreshold = 0.5f;
constexpr auto kSimTickBudget = std::chrono::milliseconds(3);

void DrawConformingRing(IGameBridge& Bridge, const Optimizer::TraceHit& Hit, float Radius, int R,
                        int G, int B, bool DrawSmokeWall = false) noexcept {
    const auto* Tracer = Bridge.GetWorldTracer();

    // Normalize surface normal (fallback to +Z).
    Vec3 N = Hit.Normal;
    const float NLen = std::sqrt(N.X * N.X + N.Y * N.Y + N.Z * N.Z);
    if (NLen > 1e-4f) {
        N.X /= NLen;
        N.Y /= NLen;
        N.Z /= NLen;
    } else {
        N = Vec3{0.0f, 0.0f, 1.0f};
    }

    // Both smoke destinations and player throw zones sit upright on the floor; if aiming at
    // a vertical wall/crate, snap the ring center off the wall and down onto the floor beneath it.
    Vec3 BasePos = Hit.EndPos;
    if (N.Z <= 0.7f) {
        Vec3 OffWall{Hit.EndPos.X + N.X * 6.0f, Hit.EndPos.Y + N.Y * 6.0f, Hit.EndPos.Z + 4.0f};
        if (Tracer != nullptr) {
            const Vec3 FloorEnd{OffWall.X, OffWall.Y, OffWall.Z - 160.0f};
            const auto FloorHit = Tracer->TraceHull(OffWall, FloorEnd, 0.0f);
            if (FloorHit.Fraction < 1.0f) {
                BasePos = FloorHit.EndPos;
            } else {
                BasePos = OffWall;
            }
        } else {
            BasePos = OffWall;
        }
        N = Vec3{0.0f, 0.0f, 1.0f};
    }

    // Build orthonormal tangent basis (U, V) in the surface plane.
    const Vec3 Ref = (std::fabs(N.Z) < 0.9f) ? Vec3{0.0f, 0.0f, 1.0f} : Vec3{1.0f, 0.0f, 0.0f};
    Vec3 U{Ref.Y * N.Z - Ref.Z * N.Y, Ref.Z * N.X - Ref.X * N.Z, Ref.X * N.Y - Ref.Y * N.X};
    const float ULen = std::sqrt(U.X * U.X + U.Y * U.Y + U.Z * U.Z);
    if (ULen > 1e-4f) {
        U.X /= ULen;
        U.Y /= ULen;
        U.Z /= ULen;
    }
    const Vec3 V{N.Y * U.Z - N.Z * U.Y, N.Z * U.X - N.X * U.Z, N.X * U.Y - N.Y * U.X};

    const bool IsFloor = (N.Z > 0.7f);
    const Vec3 CenterAir{BasePos.X + N.X * 2.0f, BasePos.Y + N.Y * 2.0f, BasePos.Z + N.Z * 2.0f};
    auto ProjectOntoSurface = [&](Vec3 Raw, float Rad) noexcept -> Vec3 {
        if (Tracer != nullptr) {
            if (IsFloor) {
                // Floor/ramp mode: trace at step-up height (+20u) to clear curbs & stairs,
                // stop cleanly at real walls, then snap down onto the ground/sidewalk.
                const Vec3 StepStart{BasePos.X, BasePos.Y, BasePos.Z + 20.0f};
                const Vec3 StepEnd{Raw.X, Raw.Y, Raw.Z + 20.0f};
                const auto WallHit = Tracer->TraceHull(StepStart, StepEnd, 0.0f);
                const Vec3 DropTop =
                    (WallHit.Fraction < 1.0f)
                        ? Vec3{WallHit.EndPos.X + WallHit.Normal.X * 2.0f,
                               WallHit.EndPos.Y + WallHit.Normal.Y * 2.0f, WallHit.EndPos.Z}
                        : StepEnd;
                const Vec3 DropBot{DropTop.X, DropTop.Y, DropTop.Z - 72.0f};
                const auto FloorHit = Tracer->TraceHull(DropTop, DropBot, 0.0f);
                if (FloorHit.Fraction < 1.0f) {
                    return Vec3{FloorHit.EndPos.X + FloorHit.Normal.X * 1.5f,
                                FloorHit.EndPos.Y + FloorHit.Normal.Y * 1.5f,
                                FloorHit.EndPos.Z + FloorHit.Normal.Z * 1.5f};
                }
                return Vec3{DropTop.X, DropTop.Y, Hit.EndPos.Z + 1.5f};
            }

            // Wall/steep-surface mode: radial trace catches concave corners and folds onto them.
            const Vec3 TargetAir{Raw.X + N.X * 2.0f, Raw.Y + N.Y * 2.0f, Raw.Z + N.Z * 2.0f};
            const auto RadHit = Tracer->TraceHull(CenterAir, TargetAir, 0.0f);
            if (RadHit.Fraction < 1.0f) {
                const float Rem = Rad * (1.0f - RadHit.Fraction);
                const Vec3 WN = RadHit.Normal;
                Vec3 FoldDir{N.X, N.Y, N.Z};
                const float Dot = FoldDir.X * WN.X + FoldDir.Y * WN.Y + FoldDir.Z * WN.Z;
                FoldDir.X -= WN.X * Dot;
                FoldDir.Y -= WN.Y * Dot;
                FoldDir.Z -= WN.Z * Dot;
                const float FLen = std::sqrt(FoldDir.X * FoldDir.X + FoldDir.Y * FoldDir.Y +
                                             FoldDir.Z * FoldDir.Z);
                const Vec3 CornerAir{RadHit.EndPos.X + WN.X * 2.0f, RadHit.EndPos.Y + WN.Y * 2.0f,
                                     RadHit.EndPos.Z + WN.Z * 2.0f};
                if (FLen > 1e-4f && Rem > 0.5f) {
                    const float Inv = Rem / FLen;
                    const Vec3 FoldEnd{CornerAir.X + FoldDir.X * Inv, CornerAir.Y + FoldDir.Y * Inv,
                                       CornerAir.Z + FoldDir.Z * Inv};
                    const auto FoldHit = Tracer->TraceHull(CornerAir, FoldEnd, 0.0f);
                    return (FoldHit.Fraction < 1.0f)
                               ? Vec3{FoldHit.EndPos.X + FoldHit.Normal.X * 1.5f,
                                      FoldHit.EndPos.Y + FoldHit.Normal.Y * 1.5f,
                                      FoldHit.EndPos.Z + FoldHit.Normal.Z * 1.5f}
                               : FoldEnd;
                }
                return CornerAir;
            }

            const Vec3 DownEnd{Raw.X - N.X * 26.0f, Raw.Y - N.Y * 26.0f, Raw.Z - N.Z * 26.0f};
            const auto SurfHit = Tracer->TraceHull(TargetAir, DownEnd, 0.0f);
            if (SurfHit.Fraction < 1.0f) {
                return Vec3{SurfHit.EndPos.X + SurfHit.Normal.X * 1.5f,
                            SurfHit.EndPos.Y + SurfHit.Normal.Y * 1.5f,
                            SurfHit.EndPos.Z + SurfHit.Normal.Z * 1.5f};
            }
        }
        return Vec3{Raw.X + N.X * 1.5f, Raw.Y + N.Y * 1.5f, Raw.Z + N.Z * 1.5f};
    };

    constexpr float kLineDur = 0.017f;
    constexpr int kMaxSegments = 96;
    const int Segments = DrawSmokeWall ? 96 : ((Radius > 80.0f) ? 48 : 32);
    constexpr float kTwoPi = 6.28318530717958647692f;
    const int RingR = DrawSmokeWall ? 255 : R;
    const int RingG = DrawSmokeWall ? 55 : G;
    const int RingB = DrawSmokeWall ? 55 : B;

    Vec3 OuterPts[kMaxSegments]{};
    const float BaseRadii[4] = {Radius - 2.4f, Radius - 1.2f, Radius, Radius + 1.2f};
    const int NumBaseRings = DrawSmokeWall ? 4 : 2;
    const int StartIdx = DrawSmokeWall ? 0 : 1;
    for (int Ri = StartIdx; Ri < StartIdx + NumBaseRings; ++Ri) {
        const float RScale = BaseRadii[Ri];
        const bool IsOuter = (Ri == 2);
        const int CurR = (DrawSmokeWall && Ri == 1) ? 255 : RingR;
        const int CurG = (DrawSmokeWall && Ri == 1) ? 140 : RingG;
        const int CurB = (DrawSmokeWall && Ri == 1) ? 120 : RingB;
        Vec3 RingPts[kMaxSegments]{};
        for (int I = 0; I < Segments; ++I) {
            const float AngleRad = (kTwoPi * static_cast<float>(I)) / static_cast<float>(Segments);
            const float Ca = std::cos(AngleRad) * RScale;
            const float Sa = std::sin(AngleRad) * RScale;
            const Vec3 Raw{BasePos.X + U.X * Ca + V.X * Sa, BasePos.Y + U.Y * Ca + V.Y * Sa,
                           BasePos.Z + U.Z * Ca + V.Z * Sa};
            RingPts[I] = ProjectOntoSurface(Raw, RScale);
        }
        for (int I = 0; I < Segments; ++I) {
            Bridge.DrawLine(RingPts[I], RingPts[(I + 1) % Segments], CurR, CurG, CurB, kLineDur,
                            false);
        }
        if (IsOuter) {
            for (int I = 0; I < Segments; ++I) {
                OuterPts[I] = RingPts[I];
            }
        }
    }

    // Valorant-style glowing holographic vertical-rib smoke wall (depth-tested).
    if (DrawSmokeWall && N.Z > 0.7f) {
        const float WallHeight = std::clamp(Radius, 48.0f, 144.0f);
        const float LevelTopZ = BasePos.Z + WallHeight;
        constexpr int kGradSteps = 6;

        for (int I = 0; I < Segments; ++I) {
            const Vec3 Base = OuterPts[I];
            const float Theta = (kTwoPi * static_cast<float>(I)) / static_cast<float>(Segments);
            // Soft wispy top rim wave (+-6% height).
            const float Wisp = 1.0f + 0.06f * std::sin(Theta * 3.0f) * std::cos(Theta * 5.0f);
            float PillarH = (std::max)(0.0f, (LevelTopZ - Base.Z) * Wisp);
            if (Tracer != nullptr && PillarH > 1.0f) {
                const Vec3 CeilEnd{Base.X, Base.Y, Base.Z + PillarH};
                const auto CeilHit = Tracer->TraceHull(Base, CeilEnd, 0.0f);
                if (CeilHit.Fraction < 1.0f) {
                    PillarH = (std::max)(0.0f, PillarH * CeilHit.Fraction - 1.0f);
                }
            }
            if (PillarH <= 1.0f) {
                continue;
            }
            for (int S = 0; S < kGradSteps; ++S) {
                const float T0 = static_cast<float>(S) / static_cast<float>(kGradSteps);
                const float T1 = static_cast<float>(S + 1) / static_cast<float>(kGradSteps);
                const float TMid = 0.5f * (T0 + T1);
                // Bright red-coral core near base, vivid crimson mid, deep dark-red top fade.
                int SR = 0;
                int SG = 0;
                int SB = 0;
                if (TMid < 0.25f) {
                    SR = 255;
                    SG = 110;
                    SB = 95;
                } else if (TMid < 0.70f) {
                    const float K = (TMid - 0.25f) / 0.45f;
                    SR = static_cast<int>(255.0f - 45.0f * K);
                    SG = static_cast<int>(90.0f - 55.0f * K);
                    SB = static_cast<int>(80.0f - 50.0f * K);
                } else {
                    const float K = (TMid - 0.70f) / 0.30f;
                    SR = static_cast<int>(210.0f - 110.0f * K);
                    SG = static_cast<int>(35.0f - 25.0f * K);
                    SB = static_cast<int>(30.0f - 20.0f * K);
                }
                const Vec3 P0{Base.X, Base.Y, Base.Z + PillarH * T0};
                const Vec3 P1{Base.X, Base.Y, Base.Z + PillarH * T1};
                Bridge.DrawLine(P0, P1, SR, SG, SB, kLineDur, false);
            }
        }
    }

    // Center dot (two tight tangent rings) + short normal stem.
    for (const float DotR : {1.5f, 3.0f}) {
        constexpr int kDotSegs = 8;
        Vec3 DotPts[kDotSegs]{};
        for (int I = 0; I < kDotSegs; ++I) {
            const float A = (kTwoPi * static_cast<float>(I)) / static_cast<float>(kDotSegs);
            const float Ca = std::cos(A) * DotR;
            const float Sa = std::sin(A) * DotR;
            DotPts[I] = Vec3{BasePos.X + U.X * Ca + V.X * Sa + N.X * 1.5f,
                             BasePos.Y + U.Y * Ca + V.Y * Sa + N.Y * 1.5f,
                             BasePos.Z + U.Z * Ca + V.Z * Sa + N.Z * 1.5f};
        }
        for (int I = 0; I < kDotSegs; ++I) {
            Bridge.DrawLine(DotPts[I], DotPts[(I + 1) % kDotSegs], R, G, B, kLineDur, false);
        }
    }
    const Vec3 Center{BasePos.X + N.X * 1.5f, BasePos.Y + N.Y * 1.5f, BasePos.Z + N.Z * 1.5f};
    const Vec3 Tip{Center.X + N.X * 10.0f, Center.Y + N.Y * 10.0f, Center.Z + N.Z * 10.0f};
    Bridge.DrawLine(Center, Tip, R, G, B, kLineDur, false);
}
} // namespace

void TrialController::StartSearch(Vec3 Origin, Vec3 Target,
                                  Optimizer::OptimizerConfig Config) noexcept {
    std::scoped_lock Lock(m_Mutex);
    m_State = TrialState::Idle;
    m_IsPicking.store(false, std::memory_order_release);
    m_Target = Target;
    m_IsDemo = false;
    m_LastSimBest.reset();
    m_Optimizer = std::make_unique<Optimizer::SmokeOptimizer>(Origin, Target, Config);

    m_Bridge.ExecuteCommand("sv_cheats 1");
    m_Bridge.ExecuteCommand("sv_infinite_ammo 1");
    m_Bridge.ExecuteCommand("mp_ignore_round_win_conditions 1");
    m_Bridge.ExecuteCommand("give weapon_smokegrenade");
    m_Bridge.ExecuteCommand("slot8");
    m_Bridge.PrintChat("[SmokeFish] Search started...");

    BeginNextTrial();
}

void TrialController::JoinBgThread() noexcept {
    m_BgCancel.store(true, std::memory_order_release);
    if (m_BgThread.joinable()) {
        m_BgThread.join();
    }
    m_BgDone.store(false, std::memory_order_release);
}

void TrialController::StartSimSearch(Vec3 Origin, Vec3 Target,
                                     Optimizer::OptimizerConfig Config) noexcept {
    JoinBgThread();

    std::scoped_lock Lock(m_Mutex);
    if (m_Bridge.GetWorldTracer() == nullptr) {
        return;
    }
    m_IsPicking.store(false, std::memory_order_release);
    m_IsDemo = false;
    m_Target = Target;
    m_SimConfig = Config;
    m_SimBestSeen = kTimeoutLoss;
    m_SimTrialsSinceImprove = 0;
    m_RefineStep = 2.0f;
    m_RefineEvals = 0;
    m_RefineDirIdx = 0;
    m_RefineImproved = false;
    m_StabIdx = 0;
    m_StabPassed = 0;
    m_StabNudgeDir = Angle{};
    m_StabNudged = false;
    m_BgTotalTrials = 0;
    m_BgSpotsSearched = 0;
    m_BgCandidates.clear();
    m_VerifyIdx = 0;
    m_SimStartTime = std::chrono::steady_clock::now();
    m_CurrentSpec.reset();

    if (auto OfflineTracer = m_Bridge.GetOfflineTracer(); OfflineTracer != nullptr) {
        m_State = TrialState::BgSearching;
        m_Optimizer.reset();
        m_BgCancel.store(false, std::memory_order_release);
        m_BgDone.store(false, std::memory_order_release);
        m_BgResult = Optimizer::ParallelSearchResult{};

        Optimizer::ParallelSearchConfig BgCfg{};
        BgCfg.Tolerance = Config.Tolerance;
        BgCfg.BudgetPerSpot = (std::max)(100, Config.Budget);
        BgCfg.SpotRadius = Config.SpotRadius;
        BgCfg.YawMarginDeg = Config.YawMarginDeg;
        BgCfg.MaxCandidates = 5;
        BgCfg.StaticOnly = Config.StaticOnly;

        m_BgThread = std::thread([this, Origin, Target, OfflineTracer, BgCfg]() noexcept {
            m_BgResult =
                Optimizer::RunParallelSearch(Origin, Target, *OfflineTracer, BgCfg, m_BgCancel);
            m_BgDone.store(true, std::memory_order_release);
        });
        m_Bridge.PrintHudChatOnly(" \x01[SmokeFish] Simulating world (\x04!stop\x01 to cancel).");
        return;
    }

    m_State = TrialState::Simulating;
    m_SimStage = SimStage::Search;
    m_Optimizer = std::make_unique<Optimizer::SmokeOptimizer>(Origin, Target, Config);
    m_Bridge.PrintHudChatOnly(" \x01[SmokeFish] Simulating world (\x04!stop\x01 to cancel).");
}

void TrialController::OnPickScroll(int WheelNotches) noexcept {
    if (WheelNotches == 0 || !m_IsPicking.load(std::memory_order_acquire)) {
        return;
    }
    if (m_ActivePickKind.load(std::memory_order_acquire) == 0) {
        // Red destination ring: clamped to CS2 smoke cloud radius (144u).
        const float Cur = m_PickTargetRadius.load(std::memory_order_acquire);
        const float Next =
            std::clamp(Cur + static_cast<float>(WheelNotches) * 12.0f, 16.0f, 144.0f);
        m_PickTargetRadius.store(Next, std::memory_order_release);
    } else {
        // Blue throw-zone ring: 24u..320u.
        const float Cur = m_PickOriginRadius.load(std::memory_order_acquire);
        const float Next =
            std::clamp(Cur + static_cast<float>(WheelNotches) * 24.0f, 24.0f, 320.0f);
        m_PickOriginRadius.store(Next, std::memory_order_release);
    }
}

void TrialController::ToggleTargetPick(PickKind Kind,
                                       std::function<void(Vec3, float)> OnPicked) noexcept {
    std::scoped_lock Lock(m_Mutex);
    if (m_State == TrialState::PickingTarget && m_PickKind == Kind) {
        m_State = TrialState::Idle;
        m_IsPicking.store(false, std::memory_order_release);
        m_OnTargetPicked = nullptr;
        m_Bridge.PrintHudChatOnly(" \x01[SmokeFish] Picker \x09"
                                  "cancelled\x01.");
        return;
    }
    m_State = TrialState::PickingTarget;
    m_PickKind = Kind;
    m_ActivePickKind.store((Kind == PickKind::Target) ? 0 : 1, std::memory_order_release);
    m_IsPicking.store(true, std::memory_order_release);
    m_IsDemo = false;
    m_CurrentSpec.reset();
    m_OnTargetPicked = std::move(OnPicked);
    m_PickLmbWasDown = (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    m_PickRmbWasDown = (::GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
    m_Bridge.ExecuteCommand("sv_cheats 1");
    if (Kind == PickKind::Target) {
        m_Bridge.PrintHudChatOnly(" \x01[SmokeFish] \x02"
                                  "Destination\x01 picker: \x04LMB\x01=set, \x04Scroll\x01=size "
                                  "(max 144u), \x09RMB/F2\x01=cancel.");
    } else {
        m_Bridge.PrintHudChatOnly(
            " \x01[SmokeFish] \x0BThrow Zone\x01 picker: \x04LMB\x01=set, \x04Scroll\x01=size, "
            "\x09RMB/F3\x01=cancel.");
    }
}

void TrialController::StartDemo(const ThrowSpec& Spec) noexcept {
    std::scoped_lock Lock(m_Mutex);
    m_State = TrialState::Idle;
    m_IsPicking.store(false, std::memory_order_release);
    m_IsDemo = false;
    m_DemoTrackSmoke = true;
    m_CurrentSpec.reset();
    m_Bridge.SetMouseButtons(false, false);
    m_Bridge.ExecuteCommand("-jump");
    m_Bridge.SetTimescale(kNormalTimescale);
    char Cmd[224];
    std::snprintf(Cmd, sizeof(Cmd),
                  "sv_cheats 1; setpos_exact %.3f %.3f %.3f; setang %.4f %.4f 0; slot8",
                  Spec.Origin.X, Spec.Origin.Y, Spec.Origin.Z + 8.0f, Spec.ViewAngle.Pitch,
                  Spec.ViewAngle.Yaw);
    m_Bridge.ExecuteCommand(Cmd);
}

void TrialController::StartFuzz(Vec3 Origin, int Count, bool JumpOnly) noexcept {
    JoinBgThread();
    std::scoped_lock Lock(m_Mutex);
    m_State = TrialState::Idle;
    m_IsPicking.store(false, std::memory_order_release);
    m_IsDemo = false;
    m_DemoTrackSmoke = false;
    m_IsFuzzing = false;
    m_FuzzQueue.clear();
    m_FuzzErrors.clear();
    m_FuzzIdx = 0;
    m_FuzzMaxErr = 0.0;
    m_FuzzWorstLine.clear();
    m_CurrentSpec.reset();

    const auto OfflineTracer = m_Bridge.GetOfflineTracer();
    const Optimizer::IWorldTracer* Tracer =
        OfflineTracer ? OfflineTracer.get() : m_Bridge.GetWorldTracer();
    if (Tracer == nullptr) {
        m_Bridge.PrintChat("[SmokeFish] Cannot fuzz: no world tracer.");
        return;
    }

    Count = std::clamp(Count, 1, 150);
    const auto Spots = Optimizer::SampleWalkableOrigins(Origin, *Tracer, 280.0f);
    if (Spots.empty()) {
        m_Bridge.PrintChat("[SmokeFish] Cannot fuzz: no walkable spots.");
        return;
    }

    std::mt19937 Rng(static_cast<std::uint32_t>(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    std::uniform_int_distribution<std::size_t> SpotDist(0, Spots.size() - 1);
    std::uniform_real_distribution<float> PitchDist(-62.0f, 4.0f);
    std::uniform_real_distribution<float> YawDist(-180.0f, 180.0f);
    static constexpr ThrowMode kModes[] = {
        {ButtonMode::Lmb, MoveMode::Stand},
        {ButtonMode::LmbRmb, MoveMode::Stand},
        {ButtonMode::Rmb, MoveMode::Stand},
        {ButtonMode::Lmb, MoveMode::Jump},
    };
    std::uniform_int_distribution<std::size_t> ModeDist(0, 3);

    m_FuzzQueue.reserve(static_cast<std::size_t>(Count));
    const int MaxAttempts = Count * 6;
    for (int Attempt = 0; Attempt < MaxAttempts && static_cast<int>(m_FuzzQueue.size()) < Count;
         ++Attempt) {
        ThrowSpec Spec{};
        Spec.Origin = Spots[SpotDist(Rng)];
        Spec.ViewAngle = Angle{PitchDist(Rng), YawDist(Rng)};
        Spec.Mode = JumpOnly ? ThrowMode{ButtonMode::Lmb, MoveMode::Jump} : kModes[ModeDist(Rng)];
        Spec.RunTicks = 0;
        float FlightSec = 0.0f;
        if (const auto Land = Optimizer::SimulateSmoke(Spec, *Tracer, &FlightSec);
            Land.has_value()) {
            m_FuzzQueue.push_back(FuzzCase{Spec, *Land, FlightSec});
        }
    }

    if (m_FuzzQueue.empty()) {
        m_Bridge.PrintChat("[SmokeFish] Fuzz failed to generate valid throws.");
        return;
    }

    // Write CSV header.
    if (std::ofstream Out("d:/Projects/Smokes/fuzz_results.csv", std::ios::trunc); Out) {
        Out << "idx,mode,ox,oy,oz,pitch,yaw,sim_x,sim_y,sim_z,real_x,real_y,real_z,err_u\n";
    }

    m_IsFuzzing = true;
    m_Bridge.ExecuteCommand("sv_cheats 1");
    m_Bridge.ExecuteCommand("sv_infinite_ammo 1");
    m_Bridge.ExecuteCommand("mp_ignore_round_win_conditions 1");
    m_Bridge.ExecuteCommand("give weapon_smokegrenade");
    m_Bridge.ExecuteCommand("slot8");

    char Msg[160];
    std::snprintf(Msg, sizeof(Msg),
                  " \x01[SmokeFish] Fuzzing \x04%zu\x01 throws at 10x timescale (\x09!stop\x01 to "
                  "cancel)...",
                  m_FuzzQueue.size());
    m_Bridge.PrintHudChatOnly(Msg);
    m_Bridge.PrintConsoleOnly("[SmokeFish] Fuzz started -> d:/Projects/Smokes/fuzz_results.csv");
    BeginNextTrial();
}

void TrialController::Stop() noexcept {
    JoinBgThread();
    std::scoped_lock Lock(m_Mutex);
    m_State = TrialState::Idle;
    m_IsPicking.store(false, std::memory_order_release);
    m_IsDemo = false;
    m_IsFuzzing = false;
    m_FuzzQueue.clear();
    m_CurrentSpec.reset();
    m_StateTicks = 0;
    m_FlightElapsed = 0.0f;
    m_Bridge.SetMouseButtons(false, false);
    m_Bridge.ExecuteCommand("-jump");
    m_Bridge.SetTimescale(kNormalTimescale);
    m_Bridge.ExecuteCommand("-forward");
    m_Bridge.SetTimescale(kNormalTimescale);
}

void TrialController::BeginNextTrial() noexcept {
    if (m_IsFuzzing) {
        if (m_FuzzIdx >= m_FuzzQueue.size()) {
            m_IsFuzzing = false;
            m_State = TrialState::Idle;
            m_CurrentSpec.reset();
            m_Bridge.SetTimescale(kNormalTimescale);
            double Sum = 0.0;
            for (const double E : m_FuzzErrors) {
                Sum += E;
            }
            std::sort(m_FuzzErrors.begin(), m_FuzzErrors.end());
            const double Avg = m_FuzzErrors.empty() ? 0.0 : Sum / static_cast<double>(m_FuzzErrors.size());
            const double Med = m_FuzzErrors.empty() ? 0.0 : m_FuzzErrors[m_FuzzErrors.size() / 2];
            char SumBuf[224];
            std::snprintf(SumBuf, sizeof(SumBuf),
                          "[SmokeFish] Fuzz done (%zu/%zu): Avg=%.1fu | Med=%.1fu | Max=%.1fu",
                          m_FuzzErrors.size(), m_FuzzQueue.size(), Avg, Med, m_FuzzMaxErr);
            m_Bridge.PrintChat(SumBuf);
            if (!m_FuzzWorstLine.empty()) {
                m_Bridge.PrintConsoleOnly("[SmokeFish] Worst: " + m_FuzzWorstLine);
            }
            return;
        }
        m_CurrentSpec = m_FuzzQueue[m_FuzzIdx].Spec;
        m_State = TrialState::Reset;
        m_StateTicks = 0;
        m_FlightElapsed = 0.0f;
        return;
    }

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
            m_Bridge.PrintChat("[SmokeFish] Search finished with no valid smoke.");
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
    if (m_IsFuzzing) {
        if (m_FuzzIdx < m_FuzzQueue.size()) {
            const auto& Case = m_FuzzQueue[m_FuzzIdx];
            const std::string ModeStr = Commands::FormatThrowMode(Case.Spec.Mode);
            if (!TimedOut && DetonationPos.has_value()) {
                const double Err = ComputeLoss(*DetonationPos, Case.SimLand);
                m_FuzzErrors.push_back(Err);
                char LineBuf[320];
                std::snprintf(LineBuf, sizeof(LineBuf),
                              "#%zu %s pitch=%.2f yaw=%.2f Sim=(%.1f,%.1f,%.1f) "
                              "Real=(%.1f,%.1f,%.1f) Err=%.1fu",
                              m_FuzzIdx + 1, ModeStr.c_str(), Case.Spec.ViewAngle.Pitch,
                              Case.Spec.ViewAngle.Yaw, Case.SimLand.X, Case.SimLand.Y,
                              Case.SimLand.Z, DetonationPos->X, DetonationPos->Y, DetonationPos->Z,
                              Err);
                m_Bridge.PrintConsoleOnly(std::string("[Fuzz] ") + LineBuf);
                if (Err > m_FuzzMaxErr) {
                    m_FuzzMaxErr = Err;
                    m_FuzzWorstLine = LineBuf;
                }
                if (std::ofstream Out("d:/Projects/Smokes/fuzz_results.csv", std::ios::app); Out) {
                    Out << (m_FuzzIdx + 1) << "," << ModeStr << "," << Case.Spec.Origin.X << ","
                        << Case.Spec.Origin.Y << "," << Case.Spec.Origin.Z << ","
                        << Case.Spec.ViewAngle.Pitch << "," << Case.Spec.ViewAngle.Yaw << ","
                        << Case.SimLand.X << "," << Case.SimLand.Y << "," << Case.SimLand.Z << ","
                        << DetonationPos->X << "," << DetonationPos->Y << "," << DetonationPos->Z
                        << "," << Err << "\n";
                }
            } else {
                m_Bridge.PrintConsoleOnly("[Fuzz] #" + std::to_string(m_FuzzIdx + 1) + " TIMEOUT");
            }
            ++m_FuzzIdx;
        }
        BeginNextTrial();
        return;
    }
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
    if (Tracer == nullptr || (m_SimStage == SimStage::Search && !m_Optimizer)) {
        m_State = TrialState::Idle;
        return;
    }

    const auto SliceStart = std::chrono::steady_clock::now();
    constexpr int kRefineMaxEvals = 32;

    while (m_State == TrialState::Simulating) {
        if (m_SimStage == SimStage::VerifyCandidates) {
            if (m_VerifyIdx >= m_BgCandidates.size()) {
                if (m_SimRefined.TimedOut || !m_SimRefined.DetonationPos.has_value()) {
                    m_State = TrialState::Idle;
                    m_LastSimBest.reset();
                    m_Bridge.PrintHudChatOnly(" \x01[SmokeFish] \x02Impossible position.\x01");
                    m_Bridge.PrintConsoleOnly("[SmokeFish] Impossible position.");
                    return;
                }
                m_RefineStep = 2.0f;
                m_RefineEvals = 0;
                m_RefineDirIdx = 0;
                m_RefineImproved = false;
                m_SimStage = SimStage::Refine;
            } else {
                const ThrowSpec& CandSpec = m_BgCandidates[m_VerifyIdx].Spec;
                ++m_VerifyIdx;
                // Live CS2 player-hull clearance check (catches props/playerclip not in offline BVH).
                {
                    constexpr float kR = 20.0f;
                    constexpr float kD = kR * 0.70710678f;
                    static constexpr float kDirs[8][2] = {
                        {kR, 0.0f}, {-kR, 0.0f}, {0.0f, kR},  {0.0f, -kR},
                        {kD, kD},   {kD, -kD},   {-kD, kD},   {-kD, -kD},
                    };
                    bool LiveClear =
                        Tracer
                            ->TraceHull({CandSpec.Origin.X, CandSpec.Origin.Y,
                                         CandSpec.Origin.Z + 12.0f},
                                        {CandSpec.Origin.X, CandSpec.Origin.Y,
                                         CandSpec.Origin.Z + 74.0f},
                                        0.0f)
                            .Fraction >= 0.99f;
                    for (const float ZOff : {18.0f, 54.0f}) {
                        if (!LiveClear) {
                            break;
                        }
                        const Vec3 C{CandSpec.Origin.X, CandSpec.Origin.Y,
                                     CandSpec.Origin.Z + ZOff};
                        for (const auto& D : kDirs) {
                            if (Tracer->TraceHull(C, {C.X + D[0], C.Y + D[1], C.Z}, 0.0f)
                                    .Fraction < 0.99f) {
                                LiveClear = false;
                                break;
                            }
                        }
                    }
                    if (!LiveClear) {
                        continue;
                    }
                }
                float FlightSec = 0.0f;
                if (const auto Landing = Optimizer::SimulateSmoke(CandSpec, *Tracer, &FlightSec);
                    Landing.has_value()) {
                    const double Loss = ComputeLoss(*Landing, m_Target);
                    const bool CandInTol = (Loss <= m_SimConfig.Tolerance);
                    const bool BestInTol =
                        (!m_SimRefined.TimedOut && m_SimRefined.Loss <= m_SimConfig.Tolerance);
                    auto MoveRank = [](MoveMode M) noexcept {
                        switch (M) {
                        case MoveMode::Stand:
                            return 0;
                        case MoveMode::Jump:
                            return 1;
                        case MoveMode::WJump:
                            return 2;
                        case MoveMode::Run:
                            return 3;
                        case MoveMode::RunJump:
                            return 4;
                        }
                        return 5;
                    };
                    bool Better = m_SimRefined.TimedOut;
                    if (!Better) {
                        if (CandInTol != BestInTol) {
                            Better = CandInTol;
                        } else if (CandInTol) {
                            const int CR = MoveRank(CandSpec.Mode.Move);
                            const int BR = MoveRank(m_SimRefined.Spec.Mode.Move);
                            Better = (CR < BR) || (CR == BR && Loss < m_SimRefined.Loss);
                        } else {
                            Better = (Loss < m_SimRefined.Loss);
                        }
                    }
                    if (Better) {
                        m_SimRefined = TrialResult{CandSpec, Landing, Loss, false, FlightSec};
                    }
                }
            }
        } else if (m_SimStage == SimStage::Search) {
            bool SearchDone = (m_Optimizer->GetPhase() == Optimizer::SearchPhase::Done);
            if (!SearchDone) {
                const auto Spec = m_Optimizer->SuggestNext();
                if (!Spec.has_value()) {
                    SearchDone = true;
                } else {
                    float FlightSec = 0.0f;
                    const auto Landing = Optimizer::SimulateSmoke(*Spec, *Tracer, &FlightSec);
                    const bool TimedOut = !Landing.has_value();
                    const double Loss = TimedOut ? kTimeoutLoss : ComputeLoss(*Landing, m_Target);
                    m_Optimizer->Observe(TrialResult{*Spec, Landing, Loss, TimedOut, FlightSec});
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
                    m_LastSimBest.reset();
                    m_Bridge.PrintHudChatOnly(" \x01[SmokeFish] \x02Impossible position.\x01");
                    m_Bridge.PrintConsoleOnly("[SmokeFish] Impossible position.");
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
                m_StabNudgeDir = Angle{};
                m_StabNudged = false;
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
                float FlightSec = 0.0f;
                if (const auto Landing = Optimizer::SimulateSmoke(Cand, *Tracer, &FlightSec);
                    Landing.has_value()) {
                    const double Loss = ComputeLoss(*Landing, m_Target);
                    if (Loss < m_SimRefined.Loss) {
                        m_SimRefined = TrialResult{Cand, Landing, Loss, false, FlightSec};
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
            } else {
                m_StabNudgeDir.Pitch -= StabOffs[m_StabIdx].Pitch;
                m_StabNudgeDir.Yaw -= StabOffs[m_StabIdx].Yaw;
            }
            ++m_StabIdx;
            if (m_StabIdx >= 4) {
                if (!m_StabNudged && m_StabPassed < 4 &&
                    m_SimRefined.Loss <= m_SimConfig.Tolerance &&
                    (m_StabNudgeDir.Pitch != 0.0f || m_StabNudgeDir.Yaw != 0.0f)) {
                    m_StabNudged = true;
                    ThrowSpec Nudged = m_SimRefined.Spec;
                    Nudged.ViewAngle.Pitch = std::clamp(
                        Nudged.ViewAngle.Pitch + m_StabNudgeDir.Pitch * 1.5f, -89.0f, 10.0f);
                    Nudged.ViewAngle.Yaw =
                        NormalizeYaw(Nudged.ViewAngle.Yaw + m_StabNudgeDir.Yaw * 1.5f);
                    float NudgedFlight = 0.0f;
                    if (const auto NL = Optimizer::SimulateSmoke(Nudged, *Tracer, &NudgedFlight);
                        NL.has_value() && ComputeLoss(*NL, m_Target) <= m_SimConfig.Tolerance) {
                        int NudgedPassed = 0;
                        for (const auto& Off : StabOffs) {
                            ThrowSpec NP = Nudged;
                            NP.ViewAngle.Pitch =
                                std::clamp(NP.ViewAngle.Pitch + Off.Pitch, -89.0f, 10.0f);
                            NP.ViewAngle.Yaw = NormalizeYaw(NP.ViewAngle.Yaw + Off.Yaw);
                            if (const auto L2 = Optimizer::SimulateSmoke(NP, *Tracer);
                                L2.has_value() &&
                                ComputeLoss(*L2, m_Target) <= m_SimConfig.Tolerance * 1.5) {
                                ++NudgedPassed;
                            }
                        }
                        if (NudgedPassed > m_StabPassed) {
                            m_SimRefined = TrialResult{Nudged, NL, ComputeLoss(*NL, m_Target),
                                                       false, NudgedFlight};
                            m_StabPassed = NudgedPassed;
                        }
                    }
                }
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
    if (m_SimRefined.TimedOut || !m_SimRefined.DetonationPos.has_value() ||
        m_SimRefined.Loss > m_SimConfig.Tolerance) {
        m_LastSimBest.reset();
        m_Bridge.PrintHudChatOnly(" \x01[SmokeFish] \x02Impossible position.\x01");
        m_Bridge.PrintConsoleOnly("[SmokeFish] Impossible position.");
        return;
    }

    m_LastSimBest = m_SimRefined;
    const auto Ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - m_SimStartTime)
                        .count();
    const Optimizer::StabilityReport Stab{m_StabPassed, 4, m_StabPassed == 4};

    const int Trials =
        (m_BgTotalTrials > 0) ? m_BgTotalTrials : (m_Optimizer ? m_Optimizer->GetTrialCount() : 0);
    char DoneBuf[224];
    const Vec3 SimLand = m_SimRefined.DetonationPos.value_or(Vec3{});
    if (m_BgSpotsSearched > 0) {
        std::snprintf(DoneBuf, sizeof(DoneBuf),
                      "[SmokeFish] Simulated %d throws (%d spots) + live verify/refine in %lld ms! "
                      "SimLand=(%.1f, %.1f, %.1f)",
                      Trials, m_BgSpotsSearched, static_cast<long long>(Ms), SimLand.X, SimLand.Y,
                      SimLand.Z);
    } else {
        std::snprintf(DoneBuf, sizeof(DoneBuf),
                      "[SmokeFish] Simulated %d throws + refine in %lld ms! "
                      "SimLand=(%.1f, %.1f, %.1f)",
                      Trials, static_cast<long long>(Ms), SimLand.X, SimLand.Y, SimLand.Z);
    }
    m_Bridge.PrintConsoleOnly(DoneBuf);
    m_Bridge.PrintConsoleOnly(Commands::FormatLineupSummary(m_SimRefined, Stab));

    const std::string ModeStr = Commands::FormatThrowMode(m_SimRefined.Spec.Mode);
    const char* StabColor = Stab.IsStable ? "\x04" : "\x09";
    const char* StabLabel = Stab.IsStable ? "stable" : "fragile";
    char HudBuf[256];
    std::snprintf(HudBuf, sizeof(HudBuf),
                  " \x01[SmokeFish] Found \x04%s\x01 (\x04%.1fu\x01 off, %s%d/4 %s\x01, "
                  "\x04%.2fs\x01 bloom) in \x04%lldms\x01.",
                  ModeStr.c_str(), m_SimRefined.Loss, StabColor, Stab.Passed, StabLabel,
                  static_cast<double>(m_SimRefined.FlightSeconds), static_cast<long long>(Ms));
    m_Bridge.PrintHudChatOnly(HudBuf);
}

void TrialController::OnTick(InputButtons& OutButtons, Angle& OutAngle, float DeltaTime) noexcept {
    std::function<void(Vec3, float)> PickedCb;
    std::optional<Vec3> PickedPos;
    float PickedRadius = 25.0f;
    {
        std::scoped_lock Lock(m_Mutex);
        if (m_State == TrialState::PickingTarget) {
            const float CurRadius = (m_PickKind == PickKind::Target)
                                        ? m_PickTargetRadius.load(std::memory_order_acquire)
                                        : m_PickOriginRadius.load(std::memory_order_acquire);
            const auto Hit = m_Bridge.RaycastFromView(OutAngle);
            if (Hit.has_value()) {
                if (m_PickKind == PickKind::Target) {
                    DrawConformingRing(m_Bridge, *Hit, CurRadius, 255, 48, 0, true);
                } else {
                    DrawConformingRing(m_Bridge, *Hit, CurRadius, 40, 150, 255, false);
                }
            }

            const bool LmbDown = (::GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
            const bool RmbDown = (::GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
            if (LmbDown && !m_PickLmbWasDown && Hit.has_value()) {
                PickedPos = Hit->EndPos;
                PickedRadius = CurRadius;
                PickedCb = std::move(m_OnTargetPicked);
                m_State = TrialState::Idle;
                m_IsPicking.store(false, std::memory_order_release);
                const auto UntilNs =
                    (std::chrono::steady_clock::now() + std::chrono::milliseconds(250))
                        .time_since_epoch()
                        .count();
                m_PickSwallowUntilNs.store(UntilNs, std::memory_order_release);
            } else if (RmbDown && !m_PickRmbWasDown) {
                m_OnTargetPicked = nullptr;
                m_State = TrialState::Idle;
                m_IsPicking.store(false, std::memory_order_release);
                const auto UntilNs =
                    (std::chrono::steady_clock::now() + std::chrono::milliseconds(250))
                        .time_since_epoch()
                        .count();
                m_PickSwallowUntilNs.store(UntilNs, std::memory_order_release);
                m_Bridge.PrintHudChatOnly(" \x01[SmokeFish] Picker \x09"
                                          "cancelled\x01.");
            }
            m_PickLmbWasDown = LmbDown;
            m_PickRmbWasDown = RmbDown;
            if (!PickedCb) {
                return;
            }
        }
    }
    if (PickedCb && PickedPos.has_value()) {
        PickedCb(*PickedPos, PickedRadius);
        return;
    }

    std::scoped_lock Lock(m_Mutex);
    if (m_State == TrialState::BgSearching) {
        if (!m_BgDone.load(std::memory_order_acquire)) {
            return;
        }
        if (m_BgThread.joinable()) {
            m_BgThread.join();
        }
        m_BgDone.store(false, std::memory_order_release);
        m_BgTotalTrials = m_BgResult.TotalTrials;
        m_BgSpotsSearched = m_BgResult.SpotsSearched;
        m_BgCandidates = std::move(m_BgResult.TopCandidates);
        if (m_BgCandidates.empty()) {
            m_State = TrialState::Idle;
            m_LastSimBest.reset();
            m_Bridge.PrintHudChatOnly(" \x01[SmokeFish] \x02Impossible position.\x01");
            m_Bridge.PrintConsoleOnly("[SmokeFish] Impossible position.");
            return;
        }
        m_VerifyIdx = 0;
        m_SimRefined = TrialResult{};
        m_SimRefined.Loss = kTimeoutLoss;
        m_SimRefined.TimedOut = true;
        m_State = TrialState::Simulating;
        m_SimStage = SimStage::VerifyCandidates;
        StepSimSearch();
        return;
    }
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
            m_Bridge.ExecuteCommand("-jump");
            m_Bridge.ExecuteCommand("ent_remove_all smokegrenade_projectile");
            char Cmd[192];
            std::snprintf(Cmd, sizeof(Cmd),
                          "noclip 0; setpos_exact %.3f %.3f %.3f; setang %.4f %.4f 0; slot8",
                          Spec.Origin.X, Spec.Origin.Y, Spec.Origin.Z + 1.0f, Spec.ViewAngle.Pitch,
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
        // Release buttons on throw tick; for Jump throws, fire +jump 1 tick BEFORE releasing LMB
        // because ExecuteCommand("+jump") applies on the next tick.
        const bool NeedsJump =
            (Spec.Mode.Move == MoveMode::Jump || Spec.Mode.Move == MoveMode::WJump ||
             Spec.Mode.Move == MoveMode::RunJump);
        const bool NeedsForward =
            (Spec.Mode.Move == MoveMode::WJump || Spec.Mode.Move == MoveMode::Run ||
             Spec.Mode.Move == MoveMode::RunJump);
        const bool UseLmb =
            (Spec.Mode.Button == ButtonMode::Lmb || Spec.Mode.Button == ButtonMode::LmbRmb);
        const bool UseRmb =
            (Spec.Mode.Button == ButtonMode::Rmb || Spec.Mode.Button == ButtonMode::LmbRmb);

        if (NeedsJump) {
            if (m_StateTicks == 0) {
                m_JumpStartZ = m_Bridge.GetPlayerPos().Z;
                m_JumpReleaseTick = -1;
                OutButtons.Jump = true;
                OutButtons.Forward = NeedsForward;
                OutButtons.Attack = UseLmb;
                OutButtons.Attack2 = UseRmb;
                if (NeedsForward) {
                    m_Bridge.ExecuteCommand("+forward");
                }
                m_Bridge.ExecuteCommand("+jump");
            } else if (m_JumpReleaseTick < 0) {
                OutButtons.Forward = NeedsForward;
                const float CurrentZ = m_Bridge.GetPlayerPos().Z;
                if (CurrentZ > m_JumpStartZ + kJumpLiftThreshold ||
                    m_StateTicks >= kMaxJumpWaitTicks) {
                    m_Bridge.SetMouseButtons(false, false);
                    m_Bridge.ExecuteCommand("-jump");
                    if (NeedsForward) {
                        m_Bridge.ExecuteCommand("-forward");
                    }
                    m_JumpReleaseTick = m_StateTicks;
                } else {
                    OutButtons.Attack = UseLmb;
                    OutButtons.Attack2 = UseRmb;
                }
            }
            ++m_StateTicks;
            if (m_JumpReleaseTick >= 0 &&
                (m_StateTicks - m_JumpReleaseTick) >= kThrowReleaseTicks) {
                m_State = TrialState::FastForward;
                m_StateTicks = 0;
                m_JumpReleaseTick = -1;
            }
        } else {
            OutButtons.Forward = NeedsForward && (m_StateTicks == 0);
            if (m_StateTicks == 0) {
                if (NeedsForward) {
                    m_Bridge.ExecuteCommand("+forward");
                }
                m_Bridge.SetMouseButtons(false, false);
            } else if (NeedsForward) {
                m_Bridge.ExecuteCommand("-forward");
            }
            ++m_StateTicks;
            if (m_StateTicks >= kThrowReleaseTicks) {
                m_State = TrialState::FastForward;
                m_StateTicks = 0;
            }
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
    case TrialState::PickingTarget:
    case TrialState::BgSearching:
    case TrialState::Simulating:
    case TrialState::Idle:
        break;
    }
}

void TrialController::OnSmokeDetonated(Vec3 Pos) noexcept {
    std::scoped_lock Lock(m_Mutex);
    if (m_State == TrialState::WaitDetonate || m_State == TrialState::FastForward) {
        FinishTrial(Pos, false);
        return;
    }
    if (m_State == TrialState::Idle && m_DemoTrackSmoke && m_LastSimBest.has_value() &&
        m_LastSimBest->DetonationPos.has_value()) {
        const Vec3 Sim = *m_LastSimBest->DetonationPos;
        const float Dx = Pos.X - Sim.X;
        const float Dy = Pos.Y - Sim.Y;
        const float Dz = Pos.Z - Sim.Z;
        const double SimErr = ComputeLoss(Pos, Sim);
        const double TargetErr = ComputeLoss(Pos, m_Target);

        char HudBuf[224];
        std::snprintf(HudBuf, sizeof(HudBuf),
                      " \x01[SmokeFish] Real vs Sim: \x04%.1fu\x01 (dX=%.1f dY=%.1f dZ=%.1f) | "
                      "Target err: \x04%.1fu\x01.",
                      SimErr, Dx, Dy, Dz, TargetErr);
        m_Bridge.PrintHudChatOnly(HudBuf);

        char ConBuf[280];
        std::snprintf(ConBuf, sizeof(ConBuf),
                      "[SmokeFish] [Debug] Real=(%.2f, %.2f, %.2f) Sim=(%.2f, %.2f, %.2f) "
                      "SimErr=%.2fu (dX=%.1f dY=%.1f dZ=%.1f) TargetErr=%.2fu",
                      Pos.X, Pos.Y, Pos.Z, Sim.X, Sim.Y, Sim.Z, SimErr, Dx, Dy, Dz, TargetErr);
        m_Bridge.PrintConsoleOnly(ConBuf);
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
