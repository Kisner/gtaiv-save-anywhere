# IVSaveAnywhere

Save GTA IV anywhere, any time, and continue from exactly that spot when you load the save, including the next time you start the game.

Made for the **Complete Edition (1.2.0.x)** with **FusionFix**. It's tested on 1.2.0.59 with FusionFix 5.1.2.

## Use

| Do this | What happens |
|---|---|
| Open the pause menu (**Start** or **Esc**), go to **Game**, choose **Save** | The pause menu closes and the game's own save screen opens. Pick a slot as usual |
| Or press **F5** while playing | Same as above, without the pause menu |
| Load that save, or start the game (it loads your latest save) | You're put back where you were when you paused: same spot, same direction, same room, in the car you were driving |

**Save** is the first entry in the pause menu's Game tab, above Load. No key binding is needed: it works with the controller or the keyboard like the rest of the menu.

When you load a save made with the mod, it also restores your health, armour, wanted level, selected weapon, the clock and the weather. If you were driving, it recreates the car with its colours, damage and dirt, and puts you in the driver's seat.

Saves made the normal way (at a safehouse, or by autosave) load exactly as before. The mod only acts on saves it made, and only while the save file is unchanged.

### What it can't do

- **Save during a mission.** GTA IV save files have no room for a mission in progress, so the mod refuses and shows a message. You can allow it with `AllowDuringMission=1`, but loading such a save puts you at the spot with the mission gone, as if you had failed it.
- **Restore everything in the world.** It doesn't keep traffic, pedestrians, a car you were a passenger in (you're placed where the car was), or a car's speed.

## Install

Run **Install.cmd**. It finds GTA IV in your Steam libraries or the Rockstar Games Launcher folder, builds the plugin if needed, and copies it to `GTAIV\plugins\`.

The installer needs:
- An ASI loader. FusionFix includes one (`dinput8.dll`).
- To build from source, the LLVM-MinGW compiler, installed with `winget install MartinStorsjo.LLVM-MinGW.UCRT`.

To remove it, run **Uninstall.cmd**. Add `-RemoveRecords` to also delete the position records. Your saves are never touched.

## Settings

`GTAIV\plugins\IVSaveAnywhere.ini`:

| Setting | Default | |
|---|---|---|
| `PauseMenuEntry` | `1` | The **Save** entry in the pause menu's Game tab |
| `SaveKey` | `F5` | For example `F9`, `Insert`, `Ctrl+S`, `MediaStop` |
| `ControllerCombo` | empty (off) | Buttons to hold together, for example `Back+DpadDown` |
| `ControllerHoldMs` | `800` | How long to hold the combo, in milliseconds |
| `RestoreVehicle` | `1` | |
| `RestoreWantedLevel` | `1` | |
| `RestoreClockAndWeather` | `1` | |
| `AllowDuringMission` | `0` | See above |
| `Messages` | `1` | On-screen messages |

You don't need a controller binding: use **Save** in the pause menu. If you'd also like a one-button save, bind a Steam Guide Button Chord (for example Steam + Y) to **Keyboard F5**, the same setup as GamePause.

## Updates

| What happens | Effect on the mod |
|---|---|
| A **game update** from Steam or Rockstar | Steam only replaces its own files, so `plugins\IVSaveAnywhere.asi` stays. The mod finds game code by byte patterns, not fixed addresses, so code moving inside the executable doesn't break it. If an update removes code the mod needs, it logs `not supported`, turns itself off, and the game runs normally. Your saves are safe either way |
| **Verify integrity of game files** | Doesn't delete files Steam doesn't know about. If anything goes missing, run **Install.cmd** again |
| **FusionFix updates through Vortex** | Don't affect the mod. If FusionFix is removed, the ASI loader goes with it. Install any ASI loader again |
| **Your position records** | Kept in `Documents\Rockstar Games\GTA IV\IVSaveAnywhere\`, outside the game folder. They survive a reinstall |

## How it works

| Step | What the mod does |
|---|---|
| **Pause menu entry** | The pause menu comes from `frontend_menus.xml`; FusionFix ships its own copy. When the game opens that file, the mod hands it a copy with one more row in the Game tab: **Save**, using the game's own Resume action, so choosing it closes the menu. A small thread watches the menu screen and selected row, the same way FusionFix reads them. When the menu closes because Save was chosen, the mod opens the save screen, as F5 does. The original file is never changed, so FusionFix updates keep working. The save screen can't be opened from inside the pause menu, because there the game treats it as the Load screen |
| **Save** | Reads the game state through the game's own script functions (natives), opens the save menu, waits for the game to write the save file, and stores a small record next to it. The record holds a hash of the save file's contents |
| **Load** | Watches which save file the game reads. If that file still matches a record, and the loaded game agrees with it (episode, money, clock), it moves you back once the game is playable |
| **Hooks** | Hooks `CGame::Process` and the game's file opens and reads. Game addresses are found with the same byte patterns FusionFix uses |

The log is at `GTAIV\plugins\IVSaveAnywhere.log`. It records every save, every load, and the reason whenever it does nothing.

`tools/pattern_test.cpp` checks a `GTAIV.exe` for the patterns without starting the game. The patterns for the pause flags and the menu are only present after the game decrypts its code at startup, so the test can't check those.

## Credits

Byte patterns and native hashes come from [GTAIV.EFLC.FusionFix](https://github.com/ThirteenAG/GTAIV.EFLC.FusionFix) by ThirteenAG (MIT). The empty script thread used when calling natives comes from [IV-SDK](https://github.com/Zolika1351/iv-sdk) by Zolika1351.
