#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace Smokes {

DWORD WINAPI RunSmokesThread(LPVOID ModuleParam) noexcept;

} // namespace Smokes
