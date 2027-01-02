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
