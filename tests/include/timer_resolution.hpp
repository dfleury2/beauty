#pragma once

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <timeapi.h>
#endif

namespace beauty::test {
// --------------------------------------------------------------------------
// Windows timers tick every 15.6 ms by default, 1 ms on Linux: the tests measuring delays need
// the same resolution on both. Link with winmm on Windows.
struct fine_timer_resolution
{
#ifdef _WIN32
    static constexpr UINT resolution_ms = 1;

    fine_timer_resolution() { timeBeginPeriod(resolution_ms); }
    ~fine_timer_resolution() { timeEndPeriod(resolution_ms); }
#endif
};
}
