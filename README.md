# Windows 11 look for Windows 10 (Windhawk mods)

Five [Windhawk](https://windhawk.net) mods that give Windows 10 a blurred, glass look with smooth animations.

| Mod | What it does | Version |
| --- | --- | --- |
| [Taskbar Dock](mods/taskbar-dock-w10.wh.cpp) | Blurred, centred taskbar with sharp icons that grow under the pointer, glass previews and a glass hidden-icons menu | 2.14 |
| [Glass Start menu](mods/start-glass-w10.wh.cpp) | Dark glass for the Start menu, search, taskbar right-click lists and notification panel | 1.3 |
| [Glass menus](mods/menu-glass-w10.wh.cpp) | Dark glass for the standard Windows menus of other programs, such as tray icons. Programs with their own menus stay as they are | 1.0 |
| [Translucent Windows for Windows 10](mods/translucent-windows-w10.wh.cpp) | Glass folder windows, desktop menus, Notepad and classic Windows dialogs | 2.10|
| [Windows Animations + Windows 11 style](mods/windows-animations-local.wh.cpp) | Smooth opening, closing, minimising and restoring | 1.3.8 |

## Preview

![Glass taskbar, Start menu and folders on Windows 10](demo.gif)


## Before you start

- Made and tested on **one PC with Windows 10 22H2 (build 19045)**. Other versions are untested. These are not for Windows 11.
- Create a restore point first. The mods change how Explorer draws, so a Windows update can break one.
- Turn on dark mode and **Transparency effects** in Settings > Personalization > Colors.

## Install

1. Install [Windhawk](https://windhawk.net).
2. Open a mod in the table above and press **Copy raw file**.
3. In Windhawk choose **Create a New Mod**, delete everything in the editor, paste, and press **Compile Mod**.
4. When it is done, press **Exit Editing Mode**. Repeat for each mod you want. Each one works without the others.

Do not run "Windows Animations + Windows 11 style" together with the original "Windows Animations". It replaces it.

If something looks wrong, switch the mod off in Windhawk and Windows goes back to normal.

## Games and anti-cheat

The mods that load into other programs exclude common game folders and anti-cheat programs. That list cannot cover every
game, and nobody here can promise how an anti-cheat will react. Add your game to the exclusions in Windhawk, or close
Windhawk before playing, if you want to be sure.

## Optional extras

For the same setup as mine, also install these from **Explore** in Windhawk. They are not part of this repository.

- **Dark Mode for Notepad** by m417z
- **Taskbar auto-hide speed** by m417z (show animation curve: Ease-out, frame rate: 240)
- **Middle click to close on the taskbar** by m417z
- **Taskbar Volume Control** by m417z
- **Alt+Tab per monitor** by L3r0y

Also turn on "Automatically hide the taskbar" in Settings > Personalization > Taskbar.

## Credits

- **Translucent Windows for Windows 10** is a changed version of
  [Translucent Windows](https://windhawk.net/mods/translucent-windows) 1.8.2 by
  [Undisputed00x](https://github.com/Undisputed00x). The original credits WinExperiments (Rectify11 theme), Maplespe,
  ALTaleX531 and m417z. A few helper functions point to
  [TranslucentFlyouts](https://github.com/ALTaleX531/TranslucentFlyouts) by ALTaleX531 (LGPL-3.0); the links are in the code.
- **Windows Animations + Windows 11 style** is a changed version of
  [Windows Animations](https://windhawk.net/mods/windows-animations) by [ReDrag](https://github.com/redrag2105) (MIT),
  with the Classic Genie animation by [Abdullah Masood](https://github.com/Abdullah-Masood-05).
- The other three mods are by Phenomenal, written with the help of Claude.

Please report problems with these versions here, not to the original authors.

## License

MIT, see [LICENSE](LICENSE). Parts by other authors stay under their own terms, listed there.
