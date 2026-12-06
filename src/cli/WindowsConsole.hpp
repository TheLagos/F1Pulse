#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace f1_pulse::cli
{
inline auto is_console_handle(HANDLE handle) -> bool
{
    DWORD mode{};
    return GetConsoleMode(handle, &mode) != 0;
}
} // namespace f1_pulse::cli
