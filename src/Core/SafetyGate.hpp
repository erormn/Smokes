#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace Smokes::Core {

inline constexpr std::string_view kExpectedClientVersion = "2000955";

[[nodiscard]] bool HasInsecureFlag(std::wstring_view CommandLine) noexcept;
[[nodiscard]] bool IsSafeEnvironment() noexcept;
[[nodiscard]] std::optional<std::string> ParseSteamInfValue(std::string_view Content,
                                                            std::string_view Key);
[[nodiscard]] std::optional<std::string> ReadCs2ClientVersion();

} // namespace Smokes::Core
