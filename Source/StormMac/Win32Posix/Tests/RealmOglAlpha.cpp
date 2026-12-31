// SPDX-License-Identifier: AGPL-3.0-or-later
// D2OpenGL's frame must stay opaque: blends over it (water, shadows) once left its alpha below 255.
#include <SDL3/SDL.h>
#include <stdio.h>

#include "Source/D2OpenGL/Src/MacSdkOnWin32.h"
#include "Source/D2OpenGL/Src/globals.h"
#include "Source/D2OpenGL/Src/oglCore.h"
#include "Source/D2OpenGL/Src/oglMac.h"
#include "Source/D2OpenGL/Src/oglSdl.h"
#include "Source/D2OpenGL/Src/oglVertex.h"
#include "Source/D2gfx/Src/D2GFX.h"
#include "Source/Fog/Src/LogManager.h"

namespace {

constexpr int kWidth = 640, kHeight = 480;
constexpr const char * kShot = "d2_realm_ogl_alpha.bmp";

SDL_Window * gpWindow;
bool gbShotWanted;

}  // namespace

// What the two renderer units ask of the rest of the game.
BOOL BOOL_005e9e30 = 0;
uint32_t DAT_00552b24 = 0, DAT_003ce7e8 = 0, DAT_003ce7ec = 0x20;
uint8_t DAT_00552b20 = 0;
short SHORT_ARRAY_00552b38[2] = {};
HWND D2gfx::D2GFX::GetHwnd() { return nullptr; }
void D2gfx::D2GFX::GetWindowSizeByResolutionMode(int, int * pnWidth, int * pnHeight) { *pnWidth = kWidth, *pnHeight = kHeight; }
void Fog::Src::LogManager::LogFileWriteStringToFile(char * szFormat, ...) { printf("log: %s\n", szFormat); }
void D2OpenGL::oglVertex::OGL_SetGlobalLight(BYTE, BYTE, BYTE) {}
SDL_Window * Win32Posix_GetSdlWindow(HWND) { return gpWindow; }
BOOL Win32Posix_GetViewport(HWND, int *, int *, int *, int *) { return 0; }
int Win32Posix_GetScaleMode() { return 0; }
int Win32Posix_ScaleMultiple(int, int, int, int) { return 1; }
bool Win32Posix_TakeShotRequest(char * szPath, size_t nSize) {
    if (!gbShotWanted) {
        return false;
    }
    gbShotWanted = false;
    snprintf(szPath, nSize, "%s", kShot);
    return true;
}
bool Win32Posix_TakeWindowShotRequest(char *, size_t) { return false; }
LONG ChangeDisplaySettingsA(DEVMODEA *, DWORD) { return 0; }

namespace {

void Quad(int nX, float fAlpha, float fGrey) {
    ::glColor4f(fGrey, fGrey, fGrey, fAlpha);
    ::glBegin(GL_QUADS);
    ::glVertex2f((float)nX, 0.0f);
    ::glVertex2f((float)nX + 64.0f, 0.0f);
    ::glVertex2f((float)nX + 64.0f, (float)kHeight);
    ::glVertex2f((float)nX, (float)kHeight);
    ::glEnd();
}

struct FrameResult {
    int nSeeThrough;
    Uint8 nProbeR, nProbeG, nProbeB, nProbeA;
};

void SeedNonOpaqueFramebuffer() {
    ::glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    ::glClearColor(0.5f, 0.25f, 0.125f, 0.25f);
    ::glClear(GL_COLOR_BUFFER_BIT);
    ::glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
}

bool CloseByte(Uint8 nGot, Uint8 nWant) {
    int nDiff = (int)nGot - (int)nWant;
    return nDiff >= -2 && nDiff <= 2;
}

// One frame of the renderer's blends; records pixels with alpha below 255 and an untouched probe pixel.
FrameResult Frame(BOOL bClear) {
    namespace Core = D2OpenGL::oglCore;
    Core::OGL_BeginScene(bClear, 0, 0, 0);
    Core::OGL_SetBlendMode(4);
    Quad(0, 0.25f, 1.0f);   // river water
    Quad(64, 0.50f, 0.0f);  // shadow
    Core::OGL_SetBlendMode(3);
    Quad(128, 0.50f, 0.5f);
    Core::OGL_SetBlendMode(2);
    Quad(192, 0.50f, 0.25f);
    Core::OGL_SetBlendMode(1);
    Quad(256, 0.25f, 1.0f);
    Core::OGL_EndScene1();
    gbShotWanted = true;
    D2OpenGL::oglMac::OGL_MacSwapBuffers();

    FrameResult tResult = {-1, 0, 0, 0, 0};
    SDL_Surface * pShot = SDL_LoadBMP(kShot);
    if (!pShot) {
        return tResult;
    }
    tResult.nSeeThrough = 0;
    for (int y = 0; y < pShot->h; ++y) {
        for (int x = 0; x < pShot->w; ++x) {
            Uint8 r, g, b, a;
            SDL_ReadSurfacePixel(pShot, x, y, &r, &g, &b, &a);
            tResult.nSeeThrough += a != 255;
        }
    }
    SDL_ReadSurfacePixel(pShot, 400, 240, &tResult.nProbeR, &tResult.nProbeG, &tResult.nProbeB, &tResult.nProbeA);
    SDL_DestroySurface(pShot);
    remove(kShot);
    return tResult;
}

}  // namespace

int main() {
    if (!SDL_Init(SDL_INIT_VIDEO) ||
        !(gpWindow = SDL_CreateWindow("alpha", kWidth, kHeight, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN))) {
        printf("SKIP: no OpenGL (%s)\n", SDL_GetError());
        return 0;
    }
    INT_005e9e24 = kWidth;
    INT_005e9e28 = kHeight;
    if (!D2OpenGL::oglMac::OGL_MacOpenWindow(0)) {
        printf("SKIP: no OpenGL (%s)\n", SDL_GetError());
        return 0;
    }
    ::glMatrixMode(GL_PROJECTION);
    ::gluOrtho2D(0.0, kWidth, 0.0, kHeight);
    ::glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    printf("GL_RENDERER %s\n", (const char *)::glGetString(GL_RENDERER));

    int nFailures = 0;
    const auto fnCheck = [&nFailures](const char * szWhat, FrameResult tRes) {
        printf("%s %s: %d pixels with alpha < 255\n", tRes.nSeeThrough ? "FAIL" : "ok  ", szWhat, tRes.nSeeThrough);
        nFailures += tRes.nSeeThrough != 0;
    };
    const auto fnCheckPreservedRgb = [&nFailures](const char * szWhat, FrameResult tRes) {
        bool bRgbOk = CloseByte(tRes.nProbeR, 128) && CloseByte(tRes.nProbeG, 64) && CloseByte(tRes.nProbeB, 32) &&
                      tRes.nProbeA == 255;
        bool bOk = tRes.nSeeThrough == 0 && bRgbOk;
        printf("%s %s: %d pixels with alpha < 255, probe=(%u,%u,%u,%u)\n", bOk ? "ok  " : "FAIL", szWhat,
               tRes.nSeeThrough, tRes.nProbeR, tRes.nProbeG, tRes.nProbeB, tRes.nProbeA);
        nFailures += !bOk;
    };
    fnCheck("fresh framebuffer, no clear", Frame(FALSE));
    fnCheck("cleared scene", Frame(TRUE));
    ::glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    fnCheck("alpha writes left on, no clear", Frame(FALSE));

    SeedNonOpaqueFramebuffer();
    fnCheckPreservedRgb("FBO seeded non-opaque alpha, no clear", Frame(FALSE));

    D2OpenGL::oglMac::OGL_MacCloseWindow();
    D2OpenGL::oglMac::OGL_SdlSetFboEnabled(false);
    if (!D2OpenGL::oglMac::OGL_MacOpenWindow(0)) {
        printf("FAIL no-FBO fallback reopen (%s)\n", SDL_GetError());
        nFailures += 1;
    } else {
        ::glMatrixMode(GL_PROJECTION);
        ::gluOrtho2D(0.0, kWidth, 0.0, kHeight);
        ::glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        GLint nAlphaBits = 0;
        ::glGetIntegerv(GL_ALPHA_BITS, &nAlphaBits);
        printf("no-FBO default framebuffer GL_ALPHA_BITS=%d\n", (int)nAlphaBits);
        SeedNonOpaqueFramebuffer();
        fnCheckPreservedRgb("no-FBO fallback seeded non-opaque alpha, no clear", Frame(FALSE));
    }
    D2OpenGL::oglMac::OGL_SdlSetFboEnabled(true);

    D2OpenGL::oglMac::OGL_MacCloseWindow();
    SDL_DestroyWindow(gpWindow);
    SDL_Quit();
    return nFailures ? 1 : 0;
}
