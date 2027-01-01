#include "Core/SafetyGate.hpp"
#include "Game/Interfaces.hpp"
#include "Game/Offsets.hpp"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstddef>

using namespace Smokes::Core;
using namespace Smokes::Game;

TEST_CASE("HasInsecureFlag requires exact -insecure token", "[Core]") {
    REQUIRE(HasInsecureFlag(L"cs2.exe -insecure"));
    REQUIRE(HasInsecureFlag(L"\"C:\\Steam\\cs2.exe\" -novid -insecure -console"));
    REQUIRE(HasInsecureFlag(L"cs2.exe -INSECURE"));
    REQUIRE_FALSE(HasInsecureFlag(L"cs2.exe"));
    REQUIRE_FALSE(HasInsecureFlag(L"cs2.exe -insecure_fake"));
    REQUIRE_FALSE(HasInsecureFlag(L"cs2.exe foo-insecure"));
    REQUIRE_FALSE(HasInsecureFlag(L"cs2.exe \"-insecure\"_fake"));
}

TEST_CASE("ScanPattern finds exact and wildcard byte sequences", "[Game]") {
    const std::array<std::byte, 10> Buf = {
        std::byte{0x90}, std::byte{0x48}, std::byte{0x89}, std::byte{0x5C}, std::byte{0x24},
        std::byte{0x08}, std::byte{0x57}, std::byte{0x48}, std::byte{0x83}, std::byte{0xEC},
    };

    const auto Hit = ScanPattern(Buf, "48 89 5C 24 ? 57");
    REQUIRE(Hit.has_value());
    REQUIRE(*Hit == 1);

    const auto Miss = ScanPattern(Buf, "48 89 5C 24 ? 58");
    REQUIRE_FALSE(Miss.has_value());

    const auto Empty = ScanPattern(Buf, "");
    REQUIRE_FALSE(Empty.has_value());
}

TEST_CASE("ParseSteamInfValue extracts ClientVersion and handles missing keys", "[Core]") {
    constexpr std::string_view Sample = "ClientVersion=2000955\r\nPatchVersion=1.42.0.2\n";
    const auto ClientVer = Smokes::Core::ParseSteamInfValue(Sample, "ClientVersion");
    REQUIRE(ClientVer.has_value());
    REQUIRE(*ClientVer == "2000955");
    REQUIRE_FALSE(Smokes::Core::ParseSteamInfValue(Sample, "MissingKey").has_value());
}

TEST_CASE("BuildSource2Ray matches CS2 Ray_t binary layout for line and hull", "[Game]") {
    const auto LineRay = BuildSource2Ray(0.0f);
    REQUIRE(LineRay.Type == 0);
    REQUIRE(LineRay.Mins.X == 0.0f);
    REQUIRE(LineRay.Maxs.X == 0.0f);

    const auto HullRay = BuildSource2Ray(2.0f);
    REQUIRE(HullRay.Type == 2);
    REQUIRE(HullRay.Mins.X == -2.0f);
    REQUIRE(HullRay.Mins.Y == -2.0f);
    REQUIRE(HullRay.Mins.Z == -2.0f);
    REQUIRE(HullRay.Maxs.X == 2.0f);
    REQUIRE(HullRay.Maxs.Y == 2.0f);
    REQUIRE(HullRay.Maxs.Z == 2.0f);
}
