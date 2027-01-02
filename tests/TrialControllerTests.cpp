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
    // Step through RESET (64t) -> AIM (24t) -> THROW (2..4t) -> FAST_FORWARD -> WAIT_DETONATE
    for (int Tick = 0; Tick < 100; ++Tick) {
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
    Controller.StartSearch(Vec3{0.0f, 0.0f, 0.0f}, Vec3{1000.0f, 0.0f, 0.0f}, {});

    InputButtons Buttons{};
    Angle View{};
    for (int Tick = 0; Tick < 20; ++Tick) {
        Controller.OnTick(Buttons, View, 0.5f); // Exceeds 6s timeout
    }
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
