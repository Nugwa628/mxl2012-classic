// SPDX-License-Identifier: AGPL-3.0-or-later
// Online realm front-end screens: sign-in chooser, PC link code, invite code, owner file,
// error screens, Licences & Source viewer, and realm character select guard helper.
#pragma once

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
