// oglSdl.h - what the Win32Posix build (D2_BACKEND_POSIX) asks of oglSdl.cpp beyond the
// OpenGLMac* bodies oglMac.h declares. Ours, not reconstructed.
#pragma once

#include "Source/D2Headers/d2_platform.h"

#if D2_BACKEND_POSIX

#include "Source/D2gfx/Src/InGameSize.h"

namespace D2OpenGL::oglMac {

enum class SdlGlChoice { Software, OpenGL, Probe };

// What the command line asks of the renderer. -nogl beats -opengl and bAsked (OPENGL=1 in the VIDEO section).
inline SdlGlChoice OGL_SdlChoice(BOOL bAsked, const char * szLine) {
    if (D2gfx::InGameSize::HasArg(szLine, "-nogl")) {
        return SdlGlChoice::Software;
    }
    if (bAsked || D2gfx::InGameSize::HasArg(szLine, "-opengl")) {
        return SdlGlChoice::OpenGL;
    }
    return SdlGlChoice::Probe;
}

// Whether the game opens D2OpenGL (video mode 5) rather than D2Uni (mode 2) where OpenGL is the
// default (Linux and Windows desktop), as OGL_SdlChoice says. A probe tries, on a hidden window,
// the context OGL_MacOpenWindow asks for (OpenGL 2.1, compatibility profile), and a GL that cannot
// give one leaves the game on D2Uni.
BOOL OGL_SdlPreferOpenGL(BOOL bAsked);

// Test hook: toggles offscreen FBO usage before the next OGL_MacOpenWindow so the direct-window
// fallback path can be exercised on GLs that support framebuffer objects.
void OGL_SdlSetFboEnabled(bool bEnabled);

}  // namespace D2OpenGL::oglMac

#endif  // D2_BACKEND_POSIX
