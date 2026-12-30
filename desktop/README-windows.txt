@NAME@ for Windows (64-bit, Windows 10 version 1903 or newer)
==============================================================

No installer is needed.

1. Unzip this archive into any folder you choose.
2. Start @NAME@.exe from that folder. The program is not signed, so
   Windows may ask first: choose "More info", then "Run anyway".
3. On the first start, choose two folders:
   - Your own Diablo II 1.14d (Lord of Destruction) folder containing d2data.mpq.
   - Your Median XL folder containing its Patch_D2.mpq.
   Your game and mod files are only read and are never copied or modified.
   The next start remembers both folders and opens straight into the game.

Display
-------
The game is drawn with OpenGL, and in software if no OpenGL 2.1 context opens.
In game the picture is widescreen (1068x600); the menus are 800x600.
Options for @NAME@.exe (add them to the Target of a shortcut):
  -nogl            software rendering (also over OPENGL=1)
  -opengl          OpenGL only, without falling back to software
  -nowide or -4:3  classic 800x600 (4:3) in game
  -wide            widescreen in game (the default)

Settings and saves
------------------
Your settings and characters are kept in %LOCALAPPDATA%\@NAME@
(paste that into the address bar of the file manager). This folder is separate
from any other Diablo II installation, and nothing is written to the registry.

Controller
----------
Mouse and keyboard work right away. Plug in a game controller and press
any button to switch to controller input automatically; use the Escape
menu in game to view controls or remap buttons.

Removing the game
-----------------
Delete the folder you unpacked this zip into.
To also remove your settings and characters, delete %LOCALAPPDATA%\@NAME@.

Licence
-------
Licensed under the GNU AGPL-3.0-or-later. See LICENSE, NOTICE,
THIRD_PARTY_LICENSES.txt and SOURCE_OFFER.txt in this folder. No Blizzard or mod files are included.
