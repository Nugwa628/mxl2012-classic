// SPDX-License-Identifier: AGPL-3.0-or-later
// Online realm front-end screens: sign-in chooser, existing account login, PC link code,
// invite code, owner file, error screens, Licences & Source viewer, and realm character select guard helper.
#pragma once

#include <cstdint>
#include <string>

#include "Source/D2Headers/d2_platform.h"

#if D2_BACKEND_POSIX
struct D2ControlStrc;
struct FORMS_PredefinedFormStrc;

namespace D2Launch::MainMenus {
D2ControlStrc* AddScreenForm(FORMS_PredefinedFormStrc* ptForm);  // freed with the screen, by FormsFreeLists
bool IsBoxOpen();                                                // one of the original's boxes lies over the screen
void ShowTextBox(const char* szText);                            // such a box, with OK
void ShowTextBox(const char* szText, void(__stdcall* pfnOnOk)());  // what its OK does instead of closing it
}  // namespace D2Launch::MainMenus
#endif

namespace D2Launch::Src::RealmScreens {

// Opens the Online Realm sign-in chooser from the title menu.
void OpenRealm();

// Between two frames of the title's message loop. The engine's characters have a message loop of their own, which frees
// controls: opened while the screen is drawn, they would free what is being drawn.
void Frame();

// Ends the realm's session: first the engine's connections, then the library, then the flag. Nothing without the realm.
// MainMenus::UIMenuMainMenu calls it, so every way to the title does.
void EndSession();

// Back to the title from the engine's screens. When a connection was lost, the player reads why.
void LeaveToTitle();
std::string EndWords(int32_t nXpReason, uint32_t nDetail);

// Why the realm's characters or games can't be used: the reason of a connection that ended, else what an answer's result means.
std::string TroubleWords(int32_t nResult);

// Opens the scrollable Licenses & Source viewer directly, returning to the title menu on Back.
void OpenLicencesFromTitle();

// True if a RealmScreens screen is currently active on the front end.
bool IsOpen();

// Clears any in-memory codes/passwords and dismisses the phone soft keyboard if active.
void ClearSensitiveState();

}  // namespace D2Launch::Src::RealmScreens
