#pragma once

#include <string_view>

namespace Smokes::Core {

[[nodiscard]] bool HasInsecureFlag(std::wstring_view CommandLine) noexcept;
[[nodiscard]] bool IsSafeEnvironment() noexcept;

} // namespace Smokes::Core
