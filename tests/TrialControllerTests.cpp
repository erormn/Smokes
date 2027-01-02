#include "Game/TrialController.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

using Catch::Approx;
using namespace Smokes;
using namespace Smokes::Game;

namespace {

class FakeGameBridge final : public IGameBridge {
public:
    void ExecuteCommand(std::string_view Cmd) noexcept override { Commands.emplace_back(Cmd); }
    void SetTimescale(float Scale) noexcept override {
        LastTimescale = Scale;
        Timescales.push_back(Scale);
    }
    void SetMouseButtons(bool LmbDown, bool RmbDown) noexcept override {
        LastLmb = LmbDown;
        LastRmb = RmbDown;
    }
    void ZeroVelocity() noexcept override { ++VelocityZeroCount; }
    void PrintChat(std::string_view Msg) noexcept override { ChatLog.emplace_back(Msg); }
    [[nodiscard]] Vec3 GetPlayerPos() const noexcept override { return PlayerPos; }
    [[nodiscard]] std::optional<Vec3> RaycastTarget() const noexcept override { return RaycastPos; }
    [[nodiscard]] const Optimizer::IWorldTracer* GetWorldTracer() const noexcept override {
        return Tracer;
    }

    const Optimizer::IWorldTracer* Tracer = nullptr;

    std::vector<std::string> Commands;
    std::vector<float> Timescales;
    std::vector<std::string> ChatLog;
    float LastTimescale = 1.0f;
    bool LastLmb = false;
    bool LastRmb = false;
    int VelocityZeroCount = 0;
    Vec3 PlayerPos{0.0f, 0.0f, 0.0f};
    Vec3 RaycastPos{1000.0f, 0.0f, 0.0f};
};

} // namespace

TEST_CASE("TrialController drives state machine, timescale, and practice cvars", "[Game]") {
    FakeGameBridge Bridge;
    TrialController Controller(Bridge);

    Optimizer::OptimizerConfig Cfg{};
    Cfg.Tolerance = 25.0;
    Cfg.Budget = 5;
    Controller.StartSearch(Vec3{0.0f, 0.0f, 0.0f}, Vec3{1000.0f, 0.0f, 0.0f}, Cfg);

    REQUIRE(Controller.IsActive());
    REQUIRE(!Bridge.Commands.empty());

    InputButtons Buttons{};
    Angle View{};
    // Step through RESET (1.25s) -> AIM (0.45s) -> THROW (0.12s) -> FAST_FORWARD -> WAIT_DETONATE
    for (int Tick = 0; Tick < 130; ++Tick) {
        Controller.OnTick(Buttons, View, 1.0f / 64.0f);
    }
    REQUIRE(Bridge.VelocityZeroCount >= 1);
    REQUIRE(Bridge.LastTimescale == Approx(4.0f));

    // Simulate smoke detonation at target -> restores timescale to 1.0
    Controller.OnSmokeDetonated(Vec3{1000.0f, 0.0f, 0.0f});
    REQUIRE(Bridge.LastTimescale == Approx(1.0f));

    // Stop always restores timescale to 1.0
    Controller.Stop();
    REQUIRE_FALSE(Controller.IsActive());
    REQUIRE(Bridge.LastTimescale == Approx(1.0f));
}

TEST_CASE("TrialController restores timescale on flight timeout", "[Game]") {
    FakeGameBridge Bridge;
    TrialController Controller(Bridge);
    Optimizer::OptimizerConfig Cfg{};
    Cfg.Budget = 1;
    Controller.StartSearch(Vec3{0.0f, 0.0f, 0.0f}, Vec3{1000.0f, 0.0f, 0.0f}, Cfg);

    InputButtons Buttons{};
    Angle View{};
    for (int Tick = 0; Tick < 20; ++Tick) {
        Controller.OnTick(Buttons, View, 0.5f); // Exceeds 10s game-time timeout
    }
    REQUIRE_FALSE(Controller.IsActive());
    REQUIRE(Bridge.LastTimescale == Approx(1.0f));
}

TEST_CASE("TrialController prints no valid smoke when all trials time out", "[Game]") {
    FakeGameBridge Bridge;
    TrialController Controller(Bridge);
    Optimizer::OptimizerConfig Cfg{};
    Cfg.Budget = 1;
    Controller.StartSearch(Vec3{0.0f, 0.0f, 0.0f}, Vec3{1000.0f, 0.0f, 0.0f}, Cfg);

    InputButtons Buttons{};
    Angle View{};
    // Guard against NaN/negative dt first
    Controller.OnTick(Buttons, View, -1.0f);
    Controller.OnTick(Buttons, View, std::numeric_limits<float>::quiet_NaN());
    for (int Tick = 0; Tick < 120; ++Tick) {
        Controller.OnTick(Buttons, View, 0.5f);
    }
    REQUIRE_FALSE(Controller.IsActive());
    REQUIRE(!Bridge.ChatLog.empty());
    REQUIRE(Bridge.ChatLog.back().find("no valid smoke") != std::string::npos);
}

TEST_CASE("TrialController runs time-sliced sim search across ticks", "[Game]") {
    struct FlatFloorTracer final : Optimizer::IWorldTracer {
        [[nodiscard]] Optimizer::TraceHit TraceHull(Vec3 Start, Vec3 End,
                                                    float /*HalfExtent*/) const noexcept override {
            Optimizer::TraceHit Hit{};
            Hit.EndPos = End;
            if (Start.Z > 0.0f && End.Z <= 0.0f) {
                const float Dz = Start.Z - End.Z;
                const float T = (Dz > 1e-6f) ? (Start.Z / Dz) : 0.0f;
                Hit.Fraction = std::clamp(T, 0.0f, 1.0f);
                Hit.EndPos = {Start.X + (End.X - Start.X) * Hit.Fraction,
                              Start.Y + (End.Y - Start.Y) * Hit.Fraction, 0.0f};
                Hit.Normal = {0.0f, 0.0f, 1.0f};
            }
            return Hit;
        }
    };

    FlatFloorTracer Floor;
    FakeGameBridge Bridge;
    Bridge.Tracer = &Floor;
    TrialController Controller(Bridge);

    Optimizer::OptimizerConfig Cfg{};
    Cfg.Tolerance = 40.0;
    Cfg.Budget = 120;
    Controller.StartSimSearch(Vec3{0.0f, 0.0f, 0.0f}, Vec3{600.0f, 0.0f, 0.0f}, Cfg);
    REQUIRE(Controller.IsActive());

    InputButtons Buttons{};
    Angle View{};
    for (int Tick = 0; Tick < 500 && Controller.IsActive(); ++Tick) {
        Controller.OnTick(Buttons, View, 1.0f / 64.0f);
    }

    REQUIRE_FALSE(Controller.IsActive());
    const auto Best = Controller.GetBestResult();
    REQUIRE(Best.has_value());
    REQUIRE_FALSE(Best->TimedOut);
    REQUIRE(Best->Loss < 80.0);
}

TEST_CASE("TrialController state timing is FPS-independent at 300Hz", "[Game]") {
    FakeGameBridge Bridge;
    TrialController Controller(Bridge);

    Optimizer::OptimizerConfig Cfg{};
    Cfg.Tolerance = 25.0;
    Cfg.Budget = 1;
    Controller.StartSearch(Vec3{0.0f, 0.0f, 0.0f}, Vec3{1000.0f, 0.0f, 0.0f}, Cfg);

    InputButtons Buttons{};
    Angle View{};
    // 100 frames at 300 FPS = 0.333s: must still be in Reset (not Aim/FastForward yet).
    for (int Frame = 0; Frame < 100; ++Frame) {
        Controller.OnTick(Buttons, View, 1.0f / 300.0f);
    }
    REQUIRE(Bridge.LastTimescale == Approx(1.0f));
    REQUIRE_FALSE(Bridge.LastLmb);

    // Advance to 2.2s total (660 frames at 300 FPS): must have completed Reset -> Aim -> Throw -> FastForward.
    for (int Frame = 0; Frame < 560; ++Frame) {
        Controller.OnTick(Buttons, View, 1.0f / 300.0f);
    }
    REQUIRE(Bridge.LastTimescale == Approx(4.0f));
}

TEST_CASE("TrialController delays LMB release after +jump for jump-throws", "[Game]") {
    // Use a flat-floor tracer with StartFuzz(..., JumpOnly=true) to force an LMB+Jump trial.
    struct FlatFloorTracer final : Optimizer::IWorldTracer {
        [[nodiscard]] Optimizer::TraceHit TraceHull(Vec3 Start, Vec3 End,
                                                    float /*HalfExtent*/) const noexcept override {
            Optimizer::TraceHit Hit{};
            Hit.EndPos = End;
            if (Start.Z > 0.0f && End.Z <= 0.0f) {
                const float Dz = Start.Z - End.Z;
                const float T = (Dz > 1e-6f) ? (Start.Z / Dz) : 0.0f;
                Hit.Fraction = std::clamp(T, 0.0f, 1.0f);
                Hit.EndPos = {Start.X + (End.X - Start.X) * Hit.Fraction,
                              Start.Y + (End.Y - Start.Y) * Hit.Fraction, 0.0f};
                Hit.Normal = {0.0f, 0.0f, 1.0f};
            }
            return Hit;
        }
    };

    struct FuzzBridge final : IGameBridge {
        const Optimizer::IWorldTracer* Tracer = nullptr;
        std::vector<std::string> Events;
        void ExecuteCommand(std::string_view Cmd) noexcept override {
            if (Cmd == "+jump" || Cmd == "-jump") {
                Events.emplace_back(Cmd);
            }
        }
        void SetTimescale(float) noexcept override {}
        void SetMouseButtons(bool LmbDown, bool) noexcept override {
            Events.emplace_back(LmbDown ? "lmb_down" : "lmb_up");
        }
        void ZeroVelocity() noexcept override {}
        void PrintChat(std::string_view) noexcept override {}
        [[nodiscard]] Vec3 GetPlayerPos() const noexcept override { return {}; }
        [[nodiscard]] std::optional<Vec3> RaycastTarget() const noexcept override {
            return std::nullopt;
        }
        [[nodiscard]] const Optimizer::IWorldTracer* GetWorldTracer() const noexcept override {
            return Tracer;
        }
    };

    FlatFloorTracer Floor;
    FuzzBridge FBridge;
    FBridge.Tracer = &Floor;
    TrialController FController(FBridge);
    FController.StartFuzz(Vec3{0.0f, 0.0f, 0.0f}, 1, true);
    REQUIRE(FController.IsActive());

    InputButtons Buttons{};
    Angle View{};
    // Run 2.0s at 300 FPS (600 frames).
    for (int Frame = 0; Frame < 600; ++Frame) {
        FController.OnTick(Buttons, View, 1.0f / 300.0f);
    }

    // Expected order in Throw: lmb_down (Aim) -> +jump -> lmb_up (delayed 25ms) -> -jump (100ms).
    const auto ItDown = std::find(FBridge.Events.begin(), FBridge.Events.end(), "lmb_down");
    REQUIRE(ItDown != FBridge.Events.end());
    const auto ItJump = std::find(ItDown, FBridge.Events.end(), "+jump");
    REQUIRE(ItJump != FBridge.Events.end());
    const auto ItUp = std::find(ItJump, FBridge.Events.end(), "lmb_up");
    REQUIRE(ItUp != FBridge.Events.end());
    const auto ItUnjump = std::find(ItUp, FBridge.Events.end(), "-jump");
    REQUIRE(ItUnjump != FBridge.Events.end());
}

TEST_CASE("Preview ring conforms cleanly on uneven surfaces", "[Game]") {
    struct DrawnLine {
        Vec3 A;
        Vec3 B;
    };
    struct RingProbeBridge final : IGameBridge {
        const Optimizer::IWorldTracer* Tracer = nullptr;
        Optimizer::TraceHit FixedHit{};
        std::vector<DrawnLine> Lines;
        void ExecuteCommand(std::string_view) noexcept override {}
        void SetTimescale(float) noexcept override {}
        void SetMouseButtons(bool, bool) noexcept override {}
        void ZeroVelocity() noexcept override {}
        void PrintChat(std::string_view) noexcept override {}
        [[nodiscard]] Vec3 GetPlayerPos() const noexcept override { return {}; }
        [[nodiscard]] std::optional<Vec3> RaycastTarget() const noexcept override {
            return std::nullopt;
        }
        [[nodiscard]] std::optional<Optimizer::TraceHit>
        RaycastFromView(Angle) const noexcept override {
            return FixedHit;
        }
        void DrawLine(Vec3 Start, Vec3 End, int, int, int, float, bool) noexcept override {
            Lines.push_back(DrawnLine{Start, End});
        }
        [[nodiscard]] const Optimizer::IWorldTracer* GetWorldTracer() const noexcept override {
            return Tracer;
        }
    };

    auto RunPickerOnce = [](const Optimizer::IWorldTracer& Tracer, Optimizer::TraceHit Hit,
                            PickKind Kind, int ScrollNotches) {
        RingProbeBridge Bridge;
        Bridge.Tracer = &Tracer;
        Bridge.FixedHit = Hit;
        TrialController Ctrl(Bridge);
        Ctrl.ToggleTargetPick(Kind, [](Vec3, float) {});
        if (ScrollNotches != 0) {
            Ctrl.OnPickScroll(ScrollNotches);
        }
        InputButtons Btns{};
        Angle Ang{};
        Ctrl.OnTick(Btns, Ang, 1.0f / 64.0f);
        return Bridge.Lines;
    };

    // 1. Low ceiling (Z=40) must NOT collapse a 96u ring.
    {
        struct LowCeiling final : Optimizer::IWorldTracer {
            [[nodiscard]] Optimizer::TraceHit TraceHull(Vec3 S, Vec3 E,
                                                        float) const noexcept override {
                Optimizer::TraceHit H{};
                H.EndPos = E;
                if (S.Z < 40.0f && E.Z >= 40.0f) {
                    const float T = (40.0f - S.Z) / (E.Z - S.Z);
                    H.Fraction = std::clamp(T, 0.0f, 1.0f);
                    H.EndPos = {S.X + (E.X - S.X) * H.Fraction, S.Y + (E.Y - S.Y) * H.Fraction,
                                40.0f};
                    H.Normal = {0.0f, 0.0f, -1.0f};
                    return H;
                }
                if (S.Z >= 40.0f) {
                    H.Fraction = 0.0f;
                    H.EndPos = S;
                    H.Normal = {0.0f, 0.0f, -1.0f};
                    return H;
                }
                if (S.Z > 0.0f && E.Z <= 0.0f) {
                    const float T = S.Z / (S.Z - E.Z);
                    H.Fraction = std::clamp(T, 0.0f, 1.0f);
                    H.EndPos = {S.X + (E.X - S.X) * H.Fraction, S.Y + (E.Y - S.Y) * H.Fraction,
                                0.0f};
                    H.Normal = {0.0f, 0.0f, 1.0f};
                }
                return H;
            }
        } World;
        Optimizer::TraceHit Hit{};
        Hit.Fraction = 0.5f;
        Hit.EndPos = {0.0f, 0.0f, 0.0f};
        Hit.Normal = {0.0f, 0.0f, 1.0f};
        const auto Lines = RunPickerOnce(World, Hit, PickKind::Origin, 0);
        float MaxR = 0.0f;
        for (const auto& L : Lines) {
            MaxR = (std::max)(MaxR, std::hypot(L.A.X, L.A.Y));
        }
        REQUIRE(MaxR == Approx(96.0f).margin(2.0f));
    }

    // 2. 35-deg slanted ramp must preserve circular XY radius (no ellipse foreshortening).
    {
        constexpr float kSlope = 0.7002075f;
        struct RampWorld final : Optimizer::IWorldTracer {
            [[nodiscard]] Optimizer::TraceHit TraceHull(Vec3 S, Vec3 E,
                                                        float) const noexcept override {
                Optimizer::TraceHit H{};
                H.EndPos = E;
                const float F0 = S.Z - S.X * kSlope;
                const float F1 = E.Z - E.X * kSlope;
                if (F0 > 0.0f && F1 <= 0.0f) {
                    const float T = F0 / (F0 - F1);
                    H.Fraction = std::clamp(T, 0.0f, 1.0f);
                    H.EndPos = {S.X + (E.X - S.X) * H.Fraction, S.Y + (E.Y - S.Y) * H.Fraction,
                                S.Z + (E.Z - S.Z) * H.Fraction};
                    const float Inv = 1.0f / std::sqrt(kSlope * kSlope + 1.0f);
                    H.Normal = {-kSlope * Inv, 0.0f, Inv};
                }
                return H;
            }
        } World;
        const float Inv = 1.0f / std::sqrt(kSlope * kSlope + 1.0f);
        Optimizer::TraceHit Hit{};
        Hit.Fraction = 0.5f;
        Hit.EndPos = {0.0f, 0.0f, 0.0f};
        Hit.Normal = {-kSlope * Inv, 0.0f, Inv};
        const auto Lines = RunPickerOnce(World, Hit, PickKind::Origin, 0);
        float MaxX = 0.0f, MaxY = 0.0f;
        for (const auto& L : Lines) {
            MaxX = (std::max)(MaxX, std::fabs(L.A.X));
            MaxY = (std::max)(MaxY, std::fabs(L.A.Y));
        }
        REQUIRE(MaxX == Approx(96.0f).margin(3.0f));
        REQUIRE(MaxY == Approx(96.0f).margin(3.0f));
    }

    // 3. Tall ledge (>128u drop) must NOT draw floating ring or rib lines over empty air.
    {
        struct TallLedge final : Optimizer::IWorldTracer {
            [[nodiscard]] Optimizer::TraceHit TraceHull(Vec3 S, Vec3 E,
                                                        float) const noexcept override {
                Optimizer::TraceHit H{};
                H.EndPos = E;
                if (S.X <= 20.0f && E.X <= 20.0f && S.Z > 200.0f && E.Z <= 200.0f) {
                    const float T = (S.Z - 200.0f) / (S.Z - E.Z);
                    H.Fraction = std::clamp(T, 0.0f, 1.0f);
                    H.EndPos = {S.X + (E.X - S.X) * H.Fraction, S.Y + (E.Y - S.Y) * H.Fraction,
                                200.0f};
                    H.Normal = {0.0f, 0.0f, 1.0f};
                }
                return H;
            }
        } World;
        Optimizer::TraceHit Hit{};
        Hit.Fraction = 0.5f;
        Hit.EndPos = {0.0f, 0.0f, 200.0f};
        Hit.Normal = {0.0f, 0.0f, 1.0f};
        const auto Lines = RunPickerOnce(World, Hit, PickKind::Target, 2);
        int Floating = 0;
        for (const auto& L : Lines) {
            if (L.A.X > 22.0f || L.B.X > 22.0f) {
                ++Floating;
            }
        }
        REQUIRE(Floating == 0);
    }

    // 4. 36u half-wall at X in [20, 32] must stop the ring instead of bleeding onto the far side.
    {
        struct HalfWall final : Optimizer::IWorldTracer {
            [[nodiscard]] Optimizer::TraceHit TraceHull(Vec3 S, Vec3 E,
                                                        float) const noexcept override {
                Optimizer::TraceHit H{};
                H.EndPos = E;
                if (S.Z < 36.0f && E.Z < 36.0f && S.X < 20.0f && E.X >= 20.0f) {
                    const float T = (20.0f - S.X) / (E.X - S.X);
                    H.Fraction = std::clamp(T, 0.0f, 1.0f);
                    H.EndPos = {20.0f, S.Y + (E.Y - S.Y) * H.Fraction,
                                S.Z + (E.Z - S.Z) * H.Fraction};
                    H.Normal = {-1.0f, 0.0f, 0.0f};
                    return H;
                }
                if (S.X >= 20.0f && S.X <= 32.0f && S.Z > 36.0f && E.Z <= 36.0f) {
                    const float T = (S.Z - 36.0f) / (S.Z - E.Z);
                    H.Fraction = std::clamp(T, 0.0f, 1.0f);
                    H.EndPos = {S.X, S.Y, 36.0f};
                    H.Normal = {0.0f, 0.0f, 1.0f};
                    return H;
                }
                if (S.Z > 0.0f && E.Z <= 0.0f) {
                    const float T = S.Z / (S.Z - E.Z);
                    H.Fraction = std::clamp(T, 0.0f, 1.0f);
                    H.EndPos = {S.X + (E.X - S.X) * H.Fraction, S.Y + (E.Y - S.Y) * H.Fraction,
                                0.0f};
                    H.Normal = {0.0f, 0.0f, 1.0f};
                }
                return H;
            }
        } World;
        Optimizer::TraceHit Hit{};
        Hit.Fraction = 0.5f;
        Hit.EndPos = {0.0f, 0.0f, 0.0f};
        Hit.Normal = {0.0f, 0.0f, 1.0f};
        const auto Lines = RunPickerOnce(World, Hit, PickKind::Origin, 0);
        int FarSide = 0;
        for (const auto& L : Lines) {
            if (L.A.X > 22.0f || L.B.X > 22.0f) {
                ++FarSide;
            }
        }
        REQUIRE(FarSide == 0);
    }

    // 5 & 6. Stairs (+12u per 16u X): zero riser-clipping chords & uniform uphill/downhill ribs.
    {
        auto StairZ = [](float X) noexcept -> float { return std::floor(X / 16.0f) * 12.0f; };
        struct StairWorld final : Optimizer::IWorldTracer {
            [[nodiscard]] Optimizer::TraceHit TraceHull(Vec3 S, Vec3 E,
                                                        float) const noexcept override {
                Optimizer::TraceHit H{};
                H.EndPos = E;
                if (std::fabs(S.X - E.X) < 1e-3f && std::fabs(S.Y - E.Y) < 1e-3f && S.Z > E.Z) {
                    const float Z = std::floor(S.X / 16.0f) * 12.0f;
                    if (S.Z >= Z && E.Z <= Z) {
                        H.Fraction = (S.Z - Z) / (S.Z - E.Z);
                        H.EndPos = {S.X, S.Y, Z};
                        H.Normal = {0.0f, 0.0f, 1.0f};
                    }
                }
                return H;
            }
        } World;
        Optimizer::TraceHit Hit{};
        Hit.Fraction = 0.5f;
        Hit.EndPos = {8.0f, 0.0f, 0.0f};
        Hit.Normal = {0.0f, 0.0f, 1.0f};
        const auto Lines = RunPickerOnce(World, Hit, PickKind::Target, 2); // Radius=49u
        int Clipped = 0;
        float MaxUphillH = 0.0f, MaxDownhillH = 0.0f;
        for (const auto& L : Lines) {
            const float Dx = L.B.X - L.A.X;
            const float Dy = L.B.Y - L.A.Y;
            const float Dz = L.B.Z - L.A.Z;
            const bool IsVertRib =
                (std::hypot(Dx, Dy) < 0.1f && Dz > 1.0f && std::hypot(L.A.X - 8.0f, L.A.Y) > 10.0f);
            if (IsVertRib) {
                const float H = L.B.Z - StairZ(L.A.X);
                if (L.A.X > 40.0f) {
                    MaxUphillH = (std::max)(MaxUphillH, H);
                } else if (L.A.X < -24.0f) {
                    MaxDownhillH = (std::max)(MaxDownhillH, H);
                }
            } else if (std::fabs(Dz) > 2.0f && std::hypot(Dx, Dy) > 1.0f) {
                const float MidX = 0.5f * (L.A.X + L.B.X);
                const float MidZ = 0.5f * (L.A.Z + L.B.Z);
                if (MidZ < StairZ(MidX) - 0.5f) {
                    ++Clipped;
                }
            }
        }
        REQUIRE(Clipped == 0);
        REQUIRE(MaxUphillH == Approx(MaxDownhillH).margin(8.0f));
    }
}
