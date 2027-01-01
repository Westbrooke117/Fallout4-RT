// Motion vectors: what rhi\f4rhi.cpp needs besides the passes of mv_debug.inl (docs/port/CHANGES.md 3.10; dev notes motion_vectors.md).
// Included into rhi\f4rhi.cpp just above F4RHI_DlssGame, after mv_debug.inl. Uses from there: g (device11, context11),
// g_presentIndex, ReadCameraCache, FgReadCamera, ClipToWorld, Invert4, FgMul, GameDepthMin, Log.
//
//   F4RHI_MV=<mask>   1 wind clock of the previous frame for trees and grass      (game side, include/f4rhi_mv.h)
//                     2 previous transform for the instanced distant objects      (game side)
//                     4 the motion target is cleared when the G-buffer is bound   (game side)
//                     8 vectors that are exactly zero outside first person take the camera's motion (here, MvFill)
//   F4RHI_MVDEBUG=<n> / Scroll Lock: the debug views of mv_debug.inl

static unsigned MvEnv() { char e[16]; return f4opt::Env("F4RHI_MV", e, sizeof e) ? (unsigned)strtoul(e, nullptr, 0) & 0xfu : 0; }
static std::atomic<unsigned> g_mvFlags{ 0 };
static void MvTick() { static UINT n = 0; if (n++ % 30) return; const unsigned v = MvEnv(); if (v == g_mvFlags.load(std::memory_order_relaxed)) return; g_mvFlags.store(v, std::memory_order_relaxed); Log("motion of leaves, grass and what the game leaves out (F4RHI_MV): %u", v); }   // once a frame; read again while the game runs
// Asked by the game's patched functions (include/f4rhi_mv.h), once each: a plain read.
extern "C" __declspec(dllexport) unsigned int __cdecl F4RHI_MvFlags(void) { return g_mvFlags.load(std::memory_order_relaxed) & 7u; }

// This frame's unjittered clip space -> the same world point's clip position a frame ago, from the world camera's cache
// entry and this file's own copy of last frame's (the game's own "previous" matrices are shifted a second time on
// frames where Interface3D renders deferred). Row-major, for column vectors; the depth range is not in it (the shader
// of mv_debug.inl takes depthMin out). Null when there is no previous frame or the camera jumped.
static struct MvCam { bool have = false, valid = false; double prevVp[16] = {}; float prevPos[3] = {}; UINT64 at = 0; float m[16] = {}; } mvcam;
static const float* MvCamera()
{
    if (mvcam.have && mvcam.at == g_presentIndex) return mvcam.valid ? mvcam.m : nullptr;   // a second call in one frame
    mvcam.valid = false;
    CameraRead cam = {}; CameraPick pick = {}; FgCam c = {};
    if (!ReadCameraCache(&cam, &pick) || !FgReadCamera(pick.picked, &c)) { mvcam.have = false; return nullptr; }
    float unused[16]; const int reading = ClipToWorld(c.unjittered, c.dir, unused, nullptr);
    double vp[16], inv[16];
    for (int r = 0; r < 4; ++r) for (int k = 0; k < 4; ++k) vp[r * 4 + k] = reading == 1 ? c.unjittered[r * 4 + k] : c.unjittered[k * 4 + r];
    if (!reading || !Invert4(vp, inv)) { mvcam.have = false; return nullptr; }
    const float delta[3] = { c.pos[0] - mvcam.prevPos[0], c.pos[1] - mvcam.prevPos[1], c.pos[2] - mvcam.prevPos[2] };
    const bool jumped = delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2] > 4000.0f * 4000.0f;
    if (mvcam.have && g_presentIndex <= mvcam.at + 2 && !jumped) {
        const double T[16] = { 1, 0, 0, delta[0],  0, 1, 0, delta[1],  0, 0, 1, delta[2],  0, 0, 0, 1 }; double toPrev[16];
        FgMul(mvcam.prevVp, T, toPrev); FgMul(toPrev, inv, toPrev);
        for (int i = 0; i < 16; ++i) mvcam.m[i] = (float)toPrev[i];
        mvcam.valid = true;
    }
    memcpy(mvcam.prevVp, vp, sizeof vp); memcpy(mvcam.prevPos, c.pos, sizeof mvcam.prevPos); mvcam.have = true; mvcam.at = g_presentIndex;
    return mvcam.valid ? mvcam.m : nullptr;
}

static bool MvWanted() { return MvDebugMode() != 0 || (g_mvFlags.load(std::memory_order_relaxed) & 8u) != 0; }
// Before anything reads the frame's motion (DLSS, frame generation): the frame, and the fill when it is asked for.
static MvFrame MvBefore(ID3D11Texture2D* colour, ID3D11Texture2D* depth, ID3D11Texture2D* motion, ID3D11Texture2D* output, UINT renderW, UINT renderH)
{
    MvFrame f; f.colour = colour; f.depth = depth; f.motion = motion; f.output = output; f.renderWidth = renderW; f.renderHeight = renderH;
    f.depthMin = GameDepthMin(); f.clipToPrevClip = MvCamera();
    if (g_mvFlags.load(std::memory_order_relaxed) & 8u) MvFill(g.device11.Get(), g.context11.Get(), f);
    return f;
}
// After the anti-aliasing pass (the game's or DLSS) has written the output: the view over it.
static int MvAfter(const MvFrame& f) { return MvDebugDraw(g.device11.Get(), g.context11.Get(), f); }
