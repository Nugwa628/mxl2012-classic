// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>

#include "Source/D2Headers/d2_platform.h"

#if D2_BACKEND_POSIX
struct D2ControlStrc;
struct FORMS_PredefinedFormStrc;

namespace D2Launch::MainMenus {
D2ControlStrc* AddScreenForm(FORMS_PredefinedFormStrc* ptForm);
bool IsBoxOpen();
void ShowTextBox(const char* szText);
void ShowTextBox(const char* szText, void(__stdcall* pfnOnOk)());
}  // namespace D2Launch::MainMenus
#endif

namespace D2Launch::Src::RealmScreens {

void OpenRealm();
void Frame();
void EndSession();
void LeaveToTitle();
std::string EndWords(int32_t nXpReason, uint32_t nDetail);
std::string TroubleWords(int32_t nResult);
void OpenLicencesFromTitle();
bool IsOpen();
void ClearSensitiveState();

}  // namespace D2Launch::Src::RealmScreens
