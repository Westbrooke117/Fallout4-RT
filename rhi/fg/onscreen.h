// How long a picture takes from Present to the display: DXGI says which present was last on the screen and when (GetFrameStatistics); the times of the
// presents are kept here. It shows what no other figure does: pictures waiting behind each other for the display. Works in the foreground, where the
// swap chain flips by itself; a window behind others has no statistics of its own, and then there are none here.
#pragma once
#include <windows.h>
#include <dxgi1_2.h>

struct OnScreen {
    struct At { UINT id; long long t; } at[64] = {}; UINT last = 0, seen = 0, missing = 0; double sum = 0, most = 0;
    void Presented(IDXGISwapChain* swap)   // right after Present, on the thread that presents
    {
        LARGE_INTEGER now, f; QueryPerformanceCounter(&now); QueryPerformanceFrequency(&f); UINT id = 0;
        if (FAILED(swap->GetLastPresentCount(&id))) return;
        at[id & 63] = { id, now.QuadPart };
        DXGI_FRAME_STATISTICS s = {}; if (FAILED(swap->GetFrameStatistics(&s)) || !s.SyncQPCTime.QuadPart) { ++missing; return; }
        if (s.PresentCount == last) return;
        last = s.PresentCount; const At& a = at[last & 63]; if (a.id != last) return;
        const double ms = (s.SyncQPCTime.QuadPart - a.t) * 1000.0 / f.QuadPart; if (ms < -50 || ms > 500) return;
        sum += ms; if (ms > most) most = ms; ++seen;
    }
    unsigned Take(double* mean, double* longest) { const unsigned n = seen; *mean = n ? sum / n : 0; *longest = most; sum = most = 0; seen = missing = 0; return n; }   // (two threads, no lock: a figure of a log line)
};
