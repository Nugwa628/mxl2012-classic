// SPDX-License-Identifier: AGPL-3.0-or-later
// PhoneSetupSavesTest by itself: the rest of PhoneSetupTest is the server of the phone's setup, which Windows has not.
#include <stdio.h>

int PhoneSetupSavesTests();

int main() {
    const int n = PhoneSetupSavesTests();
    printf("%d failures\n", n);
    return n != 0;
}
