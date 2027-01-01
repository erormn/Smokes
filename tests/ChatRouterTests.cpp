#include "Commands/ChatRouter.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using Catch::Approx;
using namespace Smokes;
using namespace Smokes::Commands;

TEST_CASE("ParseChatCommand handles all valid commands and defaults", "[Commands]") {
    REQUIRE(ParseChatCommand("!target").Kind == CommandKind::SetTargetCrosshair);
    REQUIRE(ParseChatCommand("!target here").Kind == CommandKind::SetTargetHere);
    REQUIRE(ParseChatCommand("!stop").Kind == CommandKind::Stop);
    REQUIRE(ParseChatCommand("!demo").Kind == CommandKind::Demo);
    REQUIRE(ParseChatCommand("!status").Kind == CommandKind::Status);
    REQUIRE(ParseChatCommand("!help").Kind == CommandKind::Help);
    REQUIRE(ParseChatCommand("hello team").Kind == CommandKind::None);

    const auto SearchDefault = ParseChatCommand("!search");
    REQUIRE(SearchDefault.Kind == CommandKind::Search);
    REQUIRE(SearchDefault.Tolerance == Approx(25.0));
    REQUIRE(SearchDefault.Depth == 2);

    const auto SearchCustom = ParseChatCommand("!search 4");
    REQUIRE(SearchCustom.Kind == CommandKind::Search);
    REQUIRE(SearchCustom.Depth == 4);
}

TEST_CASE("ParseChatCommand rejects invalid numeric arguments cleanly", "[Commands]") {
    const auto Bad1 = ParseChatCommand("!search -5 abc");
    REQUIRE(Bad1.Kind == CommandKind::None);
    REQUIRE(!Bad1.Error.empty());

    const auto Bad2 = ParseChatCommand("!search 0");
    REQUIRE(Bad2.Kind == CommandKind::None);
    REQUIRE(!Bad2.Error.empty());

    const auto BadFloat = ParseChatCommand("!search 2.5");
    REQUIRE(BadFloat.Kind == CommandKind::None);
    REQUIRE(!BadFloat.Error.empty());

    const auto BadNan = ParseChatCommand("!search nan");
    REQUIRE(BadNan.Kind == CommandKind::None);
    REQUIRE(!BadNan.Error.empty());
}

TEST_CASE("FormatLineupSummary outputs setpos, setang, throw mode, and stability warning",
          "[Commands]") {
    TrialResult Best{};
    Best.Spec.Origin = Vec3{100.0f, -200.0f, 64.0f};
    Best.Spec.ViewAngle = Angle{-32.5f, 45.25f};
    Best.Spec.Mode = ThrowMode{ButtonMode::Lmb, MoveMode::Jump};
    Best.Loss = 12.4;

    const auto Fragile = FormatLineupSummary(Best, Optimizer::StabilityReport{2, 4, false});
    REQUIRE(Fragile.find("setpos") != std::string::npos);
    REQUIRE(Fragile.find("setang") != std::string::npos);
    REQUIRE(Fragile.find("LMB+Jump") != std::string::npos);
    REQUIRE(Fragile.find("2/4") != std::string::npos);
    REQUIRE(Fragile.find("fragile") != std::string::npos);
}
