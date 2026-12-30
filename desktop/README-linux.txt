mxl2012-pocket for Linux (x86_64)
=================================

No installer is needed.

1. Unzip this archive into any folder you choose.
2. Start the game by running ./diablo2 from that folder.
3. On the first start, choose two folders:
   - Your own Diablo II 1.14d (Lord of Destruction) folder containing d2data.mpq.
   - Your Median XL folder containing its Patch_D2.mpq.
   Your game and mod files are only read and are never copied or modified.
   The next start remembers both folders and opens straight into the game.
   To switch to a different mod folder later, choose MODS in the title menu.

Display
-------
The game is drawn with OpenGL, and in software if no OpenGL 2.1 context opens.
In game the picture is widescreen (1068x600); the menus are 800x600.
Options for ./diablo2:
  -nogl            software rendering (also over OPENGL=1)
  -opengl          OpenGL only, without falling back to software
  -nowide or -4:3  classic 800x600 (4:3) in game
  -wide            widescreen in game (the default)

System requirements
-------------------
- Linux x86_64 with glibc 2.38 or newer (GLIBC_2.38) and libstdc++ (GLIBCXX_3.4.30)
- OpenGL (libGL.so.1) and libGLU (libGLU.so.1)
  (libSDL3.so.0 is bundled in this archive.)

Settings and saves
------------------
Your settings (Win32Posix.ini), registry file, and saves are kept in:
  ~/.local/share/mxl2012-pocket
(or $XDG_DATA_HOME/mxl2012-pocket if XDG_DATA_HOME is set).
This folder is separate from any other Diablo II installation.

Controller
----------
Mouse and keyboard work right away. Plug in a game controller and press
any button to switch to controller input automatically; use the Escape
menu in game to view controls or remap buttons.

Removing the game
-----------------
Delete the folder you unpacked this zip into.
To also remove your settings and saves, delete ~/.local/share/mxl2012-pocket.

Licence
-------
Licensed under the GNU AGPL-3.0-or-later. See LICENSE, NOTICE,
THIRD_PARTY_LICENSES.txt and SOURCE_OFFER.txt in this folder. No Blizzard or mod files are included.
