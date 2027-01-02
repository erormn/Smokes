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
constexpr float kFastTimescale = 4.0f;
constexpr float kNormalTimescale = 1.0f;
constexpr float kMaxFlightSeconds = 10.0f;
constexpr float kResetSettleSeconds = 1.25f;
constexpr float kPinPullSeconds = 0.45f;
constexpr float kJumpReleaseDelaySeconds = 0.025f;
constexpr float kJumpHoldSeconds = 0.10f;
constexpr float kThrowReleaseSeconds = 0.14f;
constexpr float kTickSeconds = 1.0f / 64.0f;
constexpr auto kSimTickBudget = std::chrono::milliseconds(3);

[[nodiscard]] Vec3 ResolvePickAnchor(const Optimizer::TraceHit& Hit,
                                     const Optimizer::IWorldTracer* Tracer) noexcept {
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
    // a vertical wall/crate, snap the anchor off the wall and down onto the floor beneath it.
    if (N.Z <= 0.7f) {
        const Vec3 OffWall{Hit.EndPos.X + N.X * 6.0f, Hit.EndPos.Y + N.Y * 6.0f,
                           Hit.EndPos.Z + 4.0f};
        if (Tracer != nullptr) {
            const Vec3 FloorEnd{OffWall.X, OffWall.Y, OffWall.Z - 160.0f};
            const auto FloorHit = Tracer->TraceHull(OffWall, FloorEnd, 0.0f);
            if (FloorHit.Fraction < 1.0f) {
                return FloorHit.EndPos;
            }
        }
        return OffWall;
    }
    return Hit.EndPos;
}

void DrawConformingRing(IGameBridge& Bridge, const Optimizer::TraceHit& Hit, float Radius, int R,
                        int G, int B, bool DrawSmokeWall = false) noexcept {
    const auto* Tracer = Bridge.GetWorldTracer();
    const Vec3 BasePos = ResolvePickAnchor(Hit, Tracer);

    // Measure overhead clearance above BasePos so low ceilings/overhangs never trap the radial
    // trace inside solid geometry.
    float ProbeLift = 48.0f;
    if (Tracer != nullptr) {
        const Vec3 UpStart{BasePos.X, BasePos.Y, BasePos.Z + 2.0f};
        const Vec3 UpEnd{BasePos.X, BasePos.Y, BasePos.Z + 48.0f};
        const auto CeilHit = Tracer->TraceHull(UpStart, UpEnd, 0.0f);
        if (CeilHit.Fraction < 1.0f) {
            ProbeLift = (std::max)(4.0f, (CeilHit.EndPos.Z - BasePos.Z) - 2.0f);
        }
    }
    const float ProbeZ = BasePos.Z + ProbeLift;
    const float LowZ = BasePos.Z + (std::min)(ProbeLift, 22.0f);

    auto ProjectOntoSurface = [&](Vec3 Raw) noexcept -> std::optional<Vec3> {
        if (Tracer == nullptr) {
            return Vec3{Raw.X, Raw.Y, BasePos.Z + 1.5f};
        }

        // First trace at low step height (22u, just above CS2's 18u max step) to catch half-walls,
        // crates, and railings. If hit, distinguish a walkable stair riser (<= 20u jump) from a
        // solid barrier (> 20u jump).
        const Vec3 LowStart{BasePos.X, BasePos.Y, LowZ};
        const Vec3 LowEnd{Raw.X, Raw.Y, LowZ};
        const auto LowHit = Tracer->TraceHull(LowStart, LowEnd, 0.0f);

        Vec3 DropTop{Raw.X, Raw.Y, ProbeZ};
        bool ClampedToBarrier = false;
        if (LowHit.Fraction < 1.0f) {
            const Vec3 BeforeTop{LowHit.EndPos.X + LowHit.Normal.X * 4.0f,
                                 LowHit.EndPos.Y + LowHit.Normal.Y * 4.0f, ProbeZ};
            const Vec3 BeforeBot{BeforeTop.X, BeforeTop.Y, BasePos.Z - 64.0f};
            const auto BeforeFloor = Tracer->TraceHull(BeforeTop, BeforeBot, 0.0f);
            const float ZBefore =
                (BeforeFloor.Fraction < 1.0f) ? BeforeFloor.EndPos.Z : BasePos.Z;

            const Vec3 PastTop{LowHit.EndPos.X - LowHit.Normal.X * 6.0f,
                               LowHit.EndPos.Y - LowHit.Normal.Y * 6.0f, ProbeZ};
            const Vec3 PastBot{PastTop.X, PastTop.Y, BasePos.Z - 64.0f};
            const auto PastFloor = Tracer->TraceHull(PastTop, PastBot, 0.0f);
            const bool IsWalkableStep =
                (PastFloor.Fraction < 1.0f) && ((PastFloor.EndPos.Z - ZBefore) <= 20.0f);

            if (!IsWalkableStep) {
                DropTop = Vec3{LowHit.EndPos.X + LowHit.Normal.X * 2.0f,
                               LowHit.EndPos.Y + LowHit.Normal.Y * 2.0f, ProbeZ};
                ClampedToBarrier = true;
            }
        }

        if (!ClampedToBarrier) {
            const Vec3 StepStart{BasePos.X, BasePos.Y, ProbeZ};
            const Vec3 StepEnd{Raw.X, Raw.Y, ProbeZ};
            const auto WallHit = Tracer->TraceHull(StepStart, StepEnd, 0.0f);
            if (WallHit.Fraction < 1.0f) {
                DropTop = Vec3{WallHit.EndPos.X + WallHit.Normal.X * 2.0f,
                               WallHit.EndPos.Y + WallHit.Normal.Y * 2.0f, WallHit.EndPos.Z};
            }
        }

        const Vec3 DropBot{DropTop.X, DropTop.Y, DropTop.Z - 128.0f};
        const auto FloorHit = Tracer->TraceHull(DropTop, DropBot, 0.0f);
        if (FloorHit.Fraction < 1.0f) {
            return Vec3{FloorHit.EndPos.X + FloorHit.Normal.X * 1.5f,
                        FloorHit.EndPos.Y + FloorHit.Normal.Y * 1.5f,
                        FloorHit.EndPos.Z + FloorHit.Normal.Z * 1.5f};
        }
        // Empty air (>128u drop off a tall ledge): omit instead of floating in mid-air.
        return std::nullopt;
    };

    constexpr float kLineDur = 0.035f;
    constexpr int kMaxSegments = 64;
    const int Segments = DrawSmokeWall ? 64 : ((Radius > 80.0f) ? 48 : 32);
    constexpr float kTwoPi = 6.28318530717958647692f;
    const int RingR = DrawSmokeWall ? 255 : R;
    const int RingG = DrawSmokeWall ? 55 : G;
    const int RingB = DrawSmokeWall ? 55 : B;

    // Sample in world-horizontal XY so ramps never foreshorten the circle into an ellipse.
    std::optional<Vec3> OuterPts[kMaxSegments];
    for (int I = 0; I < Segments; ++I) {
        const float AngleRad = (kTwoPi * static_cast<float>(I)) / static_cast<float>(Segments);
        const Vec3 Raw{BasePos.X + std::cos(AngleRad) * Radius,
                       BasePos.Y + std::sin(AngleRad) * Radius, BasePos.Z};
        OuterPts[I] = ProjectOntoSurface(Raw);
    }

    auto DrawStepConformingSeg = [&](Vec3 PtA, Vec3 PtB, int Cr, int Cg, int Cb) noexcept {
        if (std::fabs(PtB.Z - PtA.Z) > 2.0f) {
            // L-bend over stair risers so lines never cut diagonally through solid steps.
            const Vec3 Corner =
                (PtB.Z > PtA.Z) ? Vec3{PtA.X, PtA.Y, PtB.Z} : Vec3{PtB.X, PtB.Y, PtA.Z};
            Bridge.DrawLine(PtA, Corner, Cr, Cg, Cb, kLineDur, false);
            Bridge.DrawLine(Corner, PtB, Cr, Cg, Cb, kLineDur, false);
        } else {
            Bridge.DrawLine(PtA, PtB, Cr, Cg, Cb, kLineDur, false);
        }
    };

    // Derive inner ring from outer ring (1.5u inward in XY) so the two rings never split across
    // stair risers and we avoid duplicating TraceHull work.
    const float ArcStep = (kTwoPi * Radius) / static_cast<float>(Segments);
    const float MaxSegLenSq = (ArcStep * 2.5f + 8.0f) * (ArcStep * 2.5f + 8.0f);
    for (int Ri = 0; Ri < 2; ++Ri) {
        const float Inset = (Ri == 0) ? 1.5f : 0.0f;
        const int CurR = (DrawSmokeWall && Ri == 0) ? 255 : RingR;
        const int CurG = (DrawSmokeWall && Ri == 0) ? 140 : RingG;
        const int CurB = (DrawSmokeWall && Ri == 0) ? 120 : RingB;

        auto OffsetInward = [&](Vec3 Pt) noexcept -> Vec3 {
            if (Inset <= 0.0f) {
                return Pt;
            }
            const float Rx = BasePos.X - Pt.X;
            const float Ry = BasePos.Y - Pt.Y;
            const float Len = std::hypot(Rx, Ry);
            if (Len < 1e-3f) {
                return Pt;
            }
            const float Step = (std::min)(Inset, Len * 0.5f);
            return Vec3{Pt.X + (Rx / Len) * Step, Pt.Y + (Ry / Len) * Step, Pt.Z};
        };

        for (int I = 0; I < Segments; ++I) {
            if (!OuterPts[I].has_value() || !OuterPts[(I + 1) % Segments].has_value()) {
                continue;
            }
            const Vec3 PtA = OffsetInward(*OuterPts[I]);
            const Vec3 PtB = OffsetInward(*OuterPts[(I + 1) % Segments]);
            const float Dx = PtB.X - PtA.X;
            const float Dy = PtB.Y - PtA.Y;
            const float Dz = PtB.Z - PtA.Z;
            const float DistSq = Dx * Dx + Dy * Dy + Dz * Dz;
            if (DistSq > MaxSegLenSq || std::fabs(Dz) > 40.0f || DistSq < 0.25f) {
                continue;
            }
            DrawStepConformingSeg(PtA, PtB, CurR, CurG, CurB);
        }
    }

    // Valorant-style glowing holographic vertical-rib smoke wall (depth-tested).
    if (DrawSmokeWall) {
        const float WallHeight = std::clamp(Radius, 48.0f, 144.0f);
        constexpr int kGradSteps = 4;
        const float MinRibSpacing =
            (std::max)(6.0f, ((kTwoPi * Radius) / static_cast<float>(Segments)) * 0.7f);
        const float MinRibSpacingSq = MinRibSpacing * MinRibSpacing;
        bool HasPrevRib = false;
        Vec3 PrevRib{};
        Vec3 FirstRib{};

        for (int I = 0; I < Segments; ++I) {
            if (!OuterPts[I].has_value()) {
                continue;
            }
            const Vec3 Base = *OuterPts[I];
            // Skip ribs that pile up on the same wall/door edge.
            if (HasPrevRib) {
                const float Dx = Base.X - PrevRib.X;
                const float Dy = Base.Y - PrevRib.Y;
                if (Dx * Dx + Dy * Dy < MinRibSpacingSq) {
                    continue;
                }
                if (I == Segments - 1) {
                    const float Fx = Base.X - FirstRib.X;
                    const float Fy = Base.Y - FirstRib.Y;
                    if (Fx * Fx + Fy * Fy < MinRibSpacingSq) {
                        continue;
                    }
                }
            } else {
                FirstRib = Base;
            }
            PrevRib = Base;
            HasPrevRib = true;

            const float Theta = (kTwoPi * static_cast<float>(I)) / static_cast<float>(Segments);
            // Soft wispy top rim wave (+-6% height), surface-conforming on stairs/ramps.
            const float Wisp = 1.0f + 0.06f * std::sin(Theta * 3.0f) * std::cos(Theta * 5.0f);
            float PillarH = WallHeight * Wisp;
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

    // Center dot (two tight horizontal rings) + short vertical stem.
    for (const float DotR : {1.5f, 3.0f}) {
        constexpr int kDotSegs = 8;
        Vec3 DotPts[kDotSegs]{};
        for (int I = 0; I < kDotSegs; ++I) {
            const float A = (kTwoPi * static_cast<float>(I)) / static_cast<float>(kDotSegs);
            DotPts[I] = Vec3{BasePos.X + std::cos(A) * DotR, BasePos.Y + std::sin(A) * DotR,
                             BasePos.Z + 1.5f};
        }
        for (int I = 0; I < kDotSegs; ++I) {
            Bridge.DrawLine(DotPts[I], DotPts[(I + 1) % kDotSegs], R, G, B, kLineDur, false);
        }
    }
    const Vec3 Center{BasePos.X, BasePos.Y, BasePos.Z + 1.5f};
    const Vec3 Tip{Center.X, Center.Y, Center.Z + 10.0f};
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
    m_VerifiedLineups.clear();
    m_SavedLineups.clear();
    m_CurrentLineupIdx = 0;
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
    float LiftZ = 24.0f;
    if (const auto* Tracer = m_Bridge.GetWorldTracer(); Tracer != nullptr) {
        const Vec3 HeadStart{Spec.Origin.X, Spec.Origin.Y, Spec.Origin.Z + 72.0f};
        const Vec3 HeadEnd{Spec.Origin.X, Spec.Origin.Y, Spec.Origin.Z + 72.0f + LiftZ};
        const auto CeilHit = Tracer->TraceHull(HeadStart, HeadEnd, 0.0f);
        if (CeilHit.Fraction < 1.0f) {
            LiftZ = (std::max)(4.0f, LiftZ * CeilHit.Fraction - 2.0f);
        }
    }
    char Cmd[224];
    std::snprintf(Cmd, sizeof(Cmd),
                  "sv_cheats 1; noclip 0; setpos_exact %.3f %.3f %.3f; setang %.4f %.4f 0; slot8",
                  Spec.Origin.X, Spec.Origin.Y, Spec.Origin.Z + LiftZ, Spec.ViewAngle.Pitch,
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
                  " \x01[SmokeFish] Fuzzing \x04%zu\x01 throws at %.0fx timescale (\x09!stop\x01 to "
                  "cancel)...",
                  m_FuzzQueue.size(), static_cast<double>(kFastTimescale));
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
    m_StateElapsed = 0.0f;
    m_StateSubStep = 0;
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
        m_StateElapsed = 0.0f;
        m_StateSubStep = 0;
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
    m_StateElapsed = 0.0f;
    m_StateSubStep = 0;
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
                if (std::ofstream Out("d:/Projects/Smokes/fuzz_results.csv", std::ios::app); Out) {
                    Out << (m_FuzzIdx + 1) << "," << ModeStr << "," << Case.Spec.Origin.X << ","
                        << Case.Spec.Origin.Y << "," << Case.Spec.Origin.Z << ","
                        << Case.Spec.ViewAngle.Pitch << "," << Case.Spec.ViewAngle.Yaw << ","
                        << Case.SimLand.X << "," << Case.SimLand.Y << "," << Case.SimLand.Z
                        << ",0,0,0,-1\n";
                }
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
                if (m_SimRefined.Loss <= m_SimConfig.Tolerance) {
                    // Already refined + stability-centered by ParallelSearch; skip greedy
                    // loss-only Refine so we don't pull the aim back onto an unstable edge.
                    m_StabIdx = 0;
                    m_StabPassed = 0;
                    m_StabNudgeDir = Angle{};
                    m_StabNudged = false;
                    m_SimStage = SimStage::Stability;
                } else {
                    m_RefineStep = 2.0f;
                    m_RefineEvals = 0;
                    m_RefineDirIdx = 0;
                    m_RefineImproved = false;
                    m_SimStage = SimStage::Refine;
                }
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
                    const TrialResult Verified{CandSpec, Landing, Loss, false, FlightSec};
                    if (CandInTol && FlightSec <= 6.5f) {
                        m_VerifiedLineups.push_back(Verified);
                    }
                    // Preserve ParallelSearch's stability/landmark/robustness/flight ranking:
                    // take the first candidate that verifies in-tolerance; otherwise best loss.
                    const bool Better =
                        m_SimRefined.TimedOut || (CandInTol && !BestInTol) ||
                        (!BestInTol && !CandInTol && Loss < m_SimRefined.Loss);
                    if (Better) {
                        m_SimRefined = Verified;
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
                if (m_SimRefined.Loss <= m_SimConfig.Tolerance) {
                    // Already refined + stability-centered by ParallelSearch; skip greedy
                    // loss-only Refine so we don't pull the aim back onto an unstable edge.
                    m_StabIdx = 0;
                    m_StabPassed = 0;
                    m_StabNudgeDir = Angle{};
                    m_StabNudged = false;
                    m_SimStage = SimStage::Stability;
                } else {
                    m_RefineStep = 2.0f;
                    m_RefineEvals = 0;
                    m_RefineDirIdx = 0;
                    m_RefineImproved = false;
                    m_SimStage = SimStage::Refine;
                }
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
                Cand.ViewAngle.Pitch = std::clamp(Cand.ViewAngle.Pitch + Off.Pitch, -89.0f, 45.0f);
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
                std::clamp(P.ViewAngle.Pitch + StabOffs[m_StabIdx].Pitch, -89.0f, 45.0f);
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
                        Nudged.ViewAngle.Pitch + m_StabNudgeDir.Pitch * 1.5f, -89.0f, 45.0f);
                    Nudged.ViewAngle.Yaw =
                        NormalizeYaw(Nudged.ViewAngle.Yaw + m_StabNudgeDir.Yaw * 1.5f);
                    float NudgedFlight = 0.0f;
                    if (const auto NL = Optimizer::SimulateSmoke(Nudged, *Tracer, &NudgedFlight);
                        NL.has_value() && ComputeLoss(*NL, m_Target) <= m_SimConfig.Tolerance) {
                        int NudgedPassed = 0;
                        for (const auto& Off : StabOffs) {
                            ThrowSpec NP = Nudged;
                            NP.ViewAngle.Pitch =
                                std::clamp(NP.ViewAngle.Pitch + Off.Pitch, -89.0f, 45.0f);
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
    constexpr float kMaxReliableFlightSec = 6.5f;
    if (m_SimRefined.TimedOut || !m_SimRefined.DetonationPos.has_value() ||
        m_SimRefined.Loss > m_SimConfig.Tolerance || m_StabPassed < 3 ||
        m_SimRefined.FlightSeconds > kMaxReliableFlightSec) {
        m_LastSimBest.reset();
        m_SavedLineups.clear();
        m_Bridge.PrintHudChatOnly(" \x01[SmokeFish] \x02Impossible position.\x01");
        m_Bridge.PrintConsoleOnly("[SmokeFish] Impossible position (no reliable lineup).");
        return;
    }

    m_LastSimBest = m_SimRefined;
    m_SavedLineups.clear();
    m_SavedLineups.push_back(m_SimRefined);
    for (const auto& Cand : m_VerifiedLineups) {
        if (m_SavedLineups.size() >= 5) {
            break;
        }
        bool Dup = false;
        for (const auto& Kept : m_SavedLineups) {
            if (Kept.Spec.Mode.Button == Cand.Spec.Mode.Button &&
                Kept.Spec.Mode.Move == Cand.Spec.Mode.Move) {
                const float Ox = Kept.Spec.Origin.X - Cand.Spec.Origin.X;
                const float Oy = Kept.Spec.Origin.Y - Cand.Spec.Origin.Y;
                const float Dyaw = std::fabs(Kept.Spec.ViewAngle.Yaw - Cand.Spec.ViewAngle.Yaw);
                const float Dpitch =
                    std::fabs(Kept.Spec.ViewAngle.Pitch - Cand.Spec.ViewAngle.Pitch);
                if (Ox * Ox + Oy * Oy < 24.0f * 24.0f && Dyaw < 3.0f && Dpitch < 3.0f) {
                    Dup = true;
                    break;
                }
            }
        }
        if (!Dup) {
            m_SavedLineups.push_back(Cand);
        }
    }
    m_CurrentLineupIdx = 0;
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
    if (m_SavedLineups.size() > 1) {
        std::snprintf(HudBuf, sizeof(HudBuf),
                      " \x01[SmokeFish] Found \x04%s\x01 (\x04%.1fu\x01 off, %s%d/4 %s\x01, "
                      "\x04%.2fs\x01 bloom) in \x04%lldms\x01 (\x04#1/%zu\x01, !next).",
                      ModeStr.c_str(), m_SimRefined.Loss, StabColor, Stab.Passed, StabLabel,
                      static_cast<double>(m_SimRefined.FlightSeconds), static_cast<long long>(Ms),
                      m_SavedLineups.size());
    } else {
        std::snprintf(HudBuf, sizeof(HudBuf),
                      " \x01[SmokeFish] Found \x04%s\x01 (\x04%.1fu\x01 off, %s%d/4 %s\x01, "
                      "\x04%.2fs\x01 bloom) in \x04%lldms\x01.",
                      ModeStr.c_str(), m_SimRefined.Loss, StabColor, Stab.Passed, StabLabel,
                      static_cast<double>(m_SimRefined.FlightSeconds), static_cast<long long>(Ms));
    }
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
                PickedPos = ResolvePickAnchor(*Hit, m_Bridge.GetWorldTracer());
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
        m_VerifiedLineups.clear();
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
    const float SafeDt = (std::isfinite(DeltaTime) && DeltaTime > 0.0f) ? DeltaTime : 0.0f;
    OutButtons = InputButtons{};
    OutAngle = Spec.ViewAngle;

    switch (m_State) {
    case TrialState::Reset: {
        if (m_StateSubStep == 0) {
            m_Bridge.SetTimescale(kNormalTimescale);
            m_Bridge.SetMouseButtons(false, false);
            m_Bridge.ExecuteCommand("-jump");
            m_Bridge.ExecuteCommand("ent_remove_all smokegrenade_projectile");
            char Cmd[192];
            std::snprintf(Cmd, sizeof(Cmd),
                          "noclip 0; setpos_exact %.3f %.3f %.3f; setang %.4f %.4f 0",
                          Spec.Origin.X, Spec.Origin.Y, Spec.Origin.Z + 14.0f, Spec.ViewAngle.Pitch,
                          Spec.ViewAngle.Yaw);
            m_Bridge.ExecuteCommand(Cmd);
            m_Bridge.ZeroVelocity();
            m_Bridge.ExecuteCommand("slot8");
            m_StateSubStep = 1;
        } else if (m_StateSubStep == 1 && m_StateElapsed >= 0.15f) {
            m_Bridge.ExecuteCommand("slot8");
            m_StateSubStep = 2;
        } else if (m_StateSubStep == 2 && m_StateElapsed >= 0.35f) {
            m_Bridge.ExecuteCommand("slot8");
            m_StateSubStep = 3;
        }
        m_StateElapsed += SafeDt;
        if (m_StateElapsed >= kResetSettleSeconds) {
            m_State = TrialState::Aim;
            m_StateElapsed = 0.0f;
            m_StateSubStep = 0;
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
        if (m_StateSubStep == 0) {
            m_Bridge.SetMouseButtons(UseLmb, UseRmb);
            m_StateSubStep = 1;
        }
        m_StateElapsed += SafeDt;
        if (m_StateElapsed >= kPinPullSeconds) {
            m_State = (Spec.RunTicks > 0) ? TrialState::RunHold : TrialState::Throw;
            m_StateElapsed = 0.0f;
            m_StateSubStep = 0;
        }
        break;
    }
    case TrialState::RunHold: {
        OutButtons.Attack =
            (Spec.Mode.Button == ButtonMode::Lmb || Spec.Mode.Button == ButtonMode::LmbRmb);
        OutButtons.Attack2 =
            (Spec.Mode.Button == ButtonMode::Rmb || Spec.Mode.Button == ButtonMode::LmbRmb);
        OutButtons.Forward = true;
        if (m_StateSubStep == 0) {
            m_Bridge.ExecuteCommand("+forward");
            m_StateSubStep = 1;
        }
        m_StateElapsed += SafeDt;
        if (m_StateElapsed >= static_cast<float>(Spec.RunTicks) * kTickSeconds) {
            m_State = TrialState::Throw;
            m_StateElapsed = 0.0f;
            m_StateSubStep = 0;
        }
        break;
    }
    case TrialState::Throw: {
        const bool NeedsJump =
            (Spec.Mode.Move == MoveMode::Jump || Spec.Mode.Move == MoveMode::WJump ||
             Spec.Mode.Move == MoveMode::RunJump);
        const bool NeedsForward =
            (Spec.Mode.Move == MoveMode::WJump || Spec.Mode.Move == MoveMode::Run ||
             Spec.Mode.Move == MoveMode::RunJump);

        if (NeedsJump) {
            if (m_StateSubStep == 0) {
                OutButtons.Jump = true;
                OutButtons.Forward = NeedsForward;
                if (NeedsForward) {
                    m_Bridge.ExecuteCommand("+forward");
                }
                m_Bridge.ExecuteCommand("+jump");
                m_StateSubStep = 1;
            } else if (m_StateSubStep == 1 && m_StateElapsed >= kJumpReleaseDelaySeconds) {
                m_Bridge.SetMouseButtons(false, false);
                m_StateSubStep = 2;
            } else if (m_StateSubStep == 2 && m_StateElapsed >= kJumpHoldSeconds) {
                m_Bridge.ExecuteCommand(NeedsForward ? "-jump; -forward" : "-jump");
                m_StateSubStep = 3;
            }
            m_StateElapsed += SafeDt;
            if (m_StateElapsed >= kThrowReleaseSeconds) {
                m_State = TrialState::FastForward;
                m_StateElapsed = 0.0f;
                m_StateSubStep = 0;
            }
        } else {
            OutButtons.Forward = NeedsForward && (m_StateSubStep == 0);
            if (m_StateSubStep == 0) {
                if (NeedsForward) {
                    m_Bridge.ExecuteCommand("+forward");
                }
                m_Bridge.SetMouseButtons(false, false);
                m_StateSubStep = 1;
            } else if (m_StateSubStep == 1 && NeedsForward && m_StateElapsed >= 0.05f) {
                m_Bridge.ExecuteCommand("-forward");
                m_StateSubStep = 2;
            }
            m_StateElapsed += SafeDt;
            if (m_StateElapsed >= kThrowReleaseSeconds) {
                m_State = TrialState::FastForward;
                m_StateElapsed = 0.0f;
                m_StateSubStep = 0;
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
        const float Scale = m_IsDemo ? kNormalTimescale : kFastTimescale;
        m_FlightElapsed += SafeDt * Scale;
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

bool TrialController::NextLineup(std::size_t& OutIndex, std::size_t& OutTotal,
                                 TrialResult& OutResult) noexcept {
    std::scoped_lock Lock(m_Mutex);
    if (m_SavedLineups.empty()) {
        if (!m_LastSimBest.has_value() || m_LastSimBest->TimedOut) {
            return false;
        }
        m_SavedLineups.push_back(*m_LastSimBest);
        m_CurrentLineupIdx = 0;
    } else {
        m_CurrentLineupIdx = (m_CurrentLineupIdx + 1) % m_SavedLineups.size();
    }
    m_LastSimBest = m_SavedLineups[m_CurrentLineupIdx];
    OutIndex = m_CurrentLineupIdx + 1;
    OutTotal = m_SavedLineups.size();
    OutResult = *m_LastSimBest;
    return true;
}

int TrialController::GetTrialCount() const noexcept {
    std::scoped_lock Lock(m_Mutex);
    if (!m_Optimizer) {
        return 0;
    }
    return m_Optimizer->GetTrialCount();
}

} // namespace Smokes::Game
