// SPDX-License-Identifier: AGPL-3.0-or-later
// Online realm front-end screens: sign-in chooser, existing account login, PC link code,
// invite code, owner file, error screens, Licences & Source viewer, and realm character select guard helper.
#pragma once

#if D2_BACKEND_POSIX
struct D2ControlStrc;
struct FORMS_PredefinedFormStrc;

namespace D2Launch::MainMenus {
D2ControlStrc* AddScreenForm(FORMS_PredefinedFormStrc* ptForm);  // freed with the screen, by FormsFreeLists
bool IsBoxOpen();                                                // one of the original's boxes lies over the screen
void ShowTextBox(const char* szText);                            // such a box, with OK
}  // namespace D2Launch::MainMenus
#endif

namespace D2Launch::Src::RealmScreens {

// Opens the Online Realm sign-in chooser from the title menu.
void OpenRealm();

// Opens the scrollable Licenses & Source viewer directly, returning to the title menu on Back.
void OpenLicencesFromTitle();

// True if a RealmScreens screen is currently active on the front end.
bool IsOpen();

// Clears any in-memory codes/passwords and dismisses the phone soft keyboard if active.
void ClearSensitiveState();

}  // namespace D2Launch::Src::RealmScreens
