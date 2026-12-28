# Project Oʻahu | Player Guide

Use a controller with your own PC copy of Test Drive Unlimited. The launcher prepares a separate copy for the preview. We checked preparing, playing and removing separately with test tools, not yet with the launcher's own buttons in one run.

## What you need

- x64 Windows. Designed for Windows 10 (version 1703 or later) and Windows 11. Our in-game tests so far were on Windows 11 only.
- Your own PC copy of Test Drive Unlimited: an installed game, a disc or an ISO file. The game must run from the original 1.66 A files. If your copy is older or was changed, the launcher can rebuild them (see below).
- 13 GB free on a local drive (the game copy itself uses about 8 GB). Allow 8 GB more if the launcher also has to install the game.

The download includes no game executable or original game archives. The preview is designed to read your original files and make changes only in its own copy.

The project drew the Xbox and PlayStation button icons. Their tables use texture names, dimensions and hashes read from the game. The icons contain no pixels from the game.

## 1. Install and prepare the game

1. On the [Releases page](https://github.com/Anniiki/project-oahu/releases), download the player preview ZIP containing the launcher. Skip the source code files.
2. In File Explorer, right-click the ZIP and choose **Extract All**. Pick a new folder outside the game folder. Keep all the files together.
3. In the new folder, double-click `ProjetOahu.exe`. An installation page opens and looks for your game by itself: an installed copy, a disc or an ISO file. Check line 1 and the language. **Game copy and launcher** lets you pick another location.
4. Choose **Install**. This can take several minutes. The launcher makes a separate copy of the game. The first time, it also copies the game saves available locally in Windows Documents into your preview profile. If it finds none, you start with an empty profile. No game at hand? **Install launcher only** lets you add the game later.
5. The launcher opens. If the game is not ready yet, choose **Prepare the game**. Look for **Project Oʻahu** on your desktop or Start menu. If neither shortcut can be created, a message shows where the program is installed.

### No game installed yet, or the launcher refuses your copy?

The launcher can install the original 1.66 A files from what you own: a PC disc, your own ISO file, or a game already installed, even one changed by a repack or a mod pack. Your own copy is only read, never changed.

1. Use the installation page above. Later, the same page is in the launcher under **Gameplay** > **Install the game from my copy**, until the launcher has prepared a game.
2. On line 1, choose the disc, the ISO file or the folder of the installed game.
3. Line 2 is only for a copy that is not 1.66 A: choose the official 1.66A patch file you own. If it is in a ZIP, extract it first. The launcher reads the original files in it and never runs it.
4. On line 3, choose an empty folder. **Create a folder here** makes one for you. Allow about 8 GB there, on top of the space for the launcher's own copy.
5. Choose the language of the game, then **Install**. The launcher checks every file against version 1.66 A.
6. Choose **Prepare game**. The game asks for your own product key when it starts.

If files are missing, the launcher names them and keeps the right ones. On a hard drive, this can take several minutes. Add the patch or choose another copy, then **Resume a stopped installation** with the same folder. You can also stop at any time and resume later. European discs were tried. Discs from other regions were not.

Windows may warn you because the programs have no Windows publisher signature. Check that you downloaded the archive from the project’s release page. If Windows blocks it, stop and note the exact message. The launcher's separate check verifies updates from the project.

## 2. Play and find your saves

Open the **Project Oʻahu** shortcut on your desktop or Start menu. In the launcher, choose **Play** when the game is ready.

You can review graphics, gameplay and controls before you play. If you use a controller, connect it before starting the game. Quit through the game's own menu.

If Discord is running, your friends can see what you do in the game and which car you drive. To turn this off, choose **Preferences** > **Discord status** > **Off**.

To find the installed folder, paste `%LOCALAPPDATA%\ProjetOahu` into the File Explorer address bar and press Enter. If you installed on another drive, right-click the **Project Oʻahu** desktop shortcut and choose **Open file location**.

In the installed ProjetOahu folder, open `joueur\documents\Test Drive Unlimited\savegame` to find your preview saves. Your regular saves stay in Documents under `Test Drive Unlimited\savegame`. See the [FAQ](FAQ.md) if progress appears to be missing.

### Frame cap and performance panel

In **Graphics** > **Frame cap**, choose your screen's rate, **VRR display: just below its rate** for G-SYNC, FreeSync or Adaptive-Sync screens, a preset from 60 to 240, or no cap.

In game, press **F9** to show, change or hide the performance panel. It shows the frame rate, the time of each frame, the video memory by use and what limits the speed. **Shift+F9** saves a text report on your PC. Nothing is sent.

**Graphics** > **Texture filtering** keeps roads sharp in the distance: 16x by default, 8x, 4x or the game’s own.

### Settings in the game

Press **F10**, or both sticks of the controller together, to open a page over the game: view distance, texture filtering, frame cap and performance panel. Use the arrows, or the directional pad, to change them. Press **Escape** or **B** to close. The change is immediate and the launcher keeps your choices. To turn this page off, choose **Graphics** > **In-game graphics settings (F10)** > **Off**.

### Sharper picture and game language

- **Graphics** > **Render scale** computes the picture at 125, 150 or 200 % and brings it back to your screen size. Trees and fences look smoother. It works with the direct renderer only and needs a graphics card with room to spare. If the game slows down, go back to 100 %.
- The game language you choose in the launcher also applies to a profile that already exists.

### Trials

You can turn both off at any time.

- **Graphics** > **Direct D3D12 rendering (trial)** draws the game with our own code, on a second processor thread. It is on **Automatic** by default. The launcher checks your graphics card before the game, and goes back to the usual renderer by itself after a problem. The first start prepares it from your copy of the game, for a little over a minute. If you cancel, or if that fails, the game starts with the usual renderer. Choose **Off** to stop trying it. To try it again after a problem, select **Automatic** once more.
- **Gameplay** > **64-bit version (trial)** is off by default. It opens the game we are rebuilding: free drive on a copy of your profile. Its progress is saved separately and never goes back to your game.

## 3. Use a controller

The default button layout follows the Xbox 360 controller. Choose **Modern** or **Xbox 360 (HD)** icons in **Controls** > **Button icons**. We still need to check PlayStation controllers and their button icons in the game.

In the launcher, try these buttons on an Xbox controller. Press **A** to select, **B** to go back, **LB** or **RB** to switch pages and **Start** to play. You can also use the keyboard or mouse.

The preview tries to hide the pointer during controller use. If you need it again, move the mouse a few pixels.

At login, try pressing **Start** or **A** to switch to a second controller. We still need to verify this in the game.

### Use a steering wheel

No real wheel has been tried yet, so please tell us what happens with yours.

1. Install the driver of your wheel. Plug the wheel into the PC and the mains, and set it to **PC mode** if it has a switch.
2. Keep the wheel straight and your feet off the pedals. In the launcher, open **Wheel** and choose **Set up my wheel**.
3. Follow each step. **Skip** passes a control you do not have. Skipping first gear skips the whole H-pattern shifter.
4. Move each control and check the bars of the page.
5. Leave force feedback at 30% for your first drive, and keep your hands off the rim when the car appears on the road.

With an H-pattern shifter, you change gears yourself, with the clutch if you set one up. Paddles are then off. Stopping without the clutch stalls the engine. Your saved profile is not changed, and the controller keeps working. **Controls** > **Wheel** turns the wheel off.

## 4. Update or rebuild the copy

By default, the launcher checks for updates when it opens. It installs them automatically while the game is closed. To approve each update first, choose **Preferences** > **Install updates** > **Ask me**. If a new launcher fails its startup check, it may restore the previous version. This can take several attempts and requires the previous version to be available.

If the launcher asks you to rebuild the game copy, choose **Prepare the game**. This is designed to keep your progress. Leave `joueur` in place.

## 5. Return to the original game or uninstall

1. Close the game and launcher. To use your regular saves, start the original game as usual. To remove the preview, leave both closed and continue below.
2. Open Windows Settings, select **Apps**, find **Project Oʻahu** and choose **Uninstall**.
3. Leave progress set to **kept**. If it says **removed**, select it once to switch back. Check that it says **kept** before choosing **Uninstall Project Oʻahu**. Note the folder shown at the end.

Keeping progress does not move it to your regular game. A small uninstaller copy can remain in the Windows temporary folder until the next removal. If you installed on another drive, the files prepared for the direct renderer can remain in `%LOCALAPPDATA%\ProjetOahu\programs`. You can delete that folder.

## 6. If the game does not start

- Check that you selected your original PC game folder with the unmodified 1.66 A executable. Its `TestDriveUnlimited.exe` is 16,797,696 bytes. Repacks and mod packs such as Platinum use a different file. **Gameplay** > **Install the game from my copy** can rebuild the original files from what you own.
- If the launcher names missing DLL files, add them to your game folder from your original installation. The next launch copies them.
- If the game says "Could not write license data!", check that you have version 0.1.3 or later. If the message comes back, report it with a test report (section 7).
- If the game is already running, close it before you try **Play** again.
- If the launcher cannot find a location, check for 13 GB free on a local drive (the game copy itself uses about 8 GB). The preview needs a short folder path on a fixed drive, without spaces or accents. Leave your original game folder where it is.
- If the game stays in a window with a title bar, or if its picture is cut, check that you have version 0.1.5 or later. If it comes back, send a test report (section 7): it says the scale of your screens and the window the game got.
- If your Discord status does not appear, open Discord before the game and check **Preferences** > **Discord status**. It needs version 0.1.5 or later.
- If Windows blocks the launcher, see section 1. If the launcher reports that Direct2D is unavailable, check your Windows display drivers.
- If the game copy is damaged, follow section 4. Read any message below **Play** and write it down before trying again.

## 7. Report a problem

If the game stops unexpectedly, diagnostic files may be available on your PC. They are not sent automatically.

To find launcher logs, open **Preferences** and choose **Open the logs folder**. To find a game session, look in `joueur\sessions` under the installed ProjetOahu folder. Match the time or use the folder named in the last session message, if shown.

In the launcher, choose **Preferences** > **Create a test report**. Read the file, then attach it to your report.

Describe the problem. Include the last session message if available, your Windows version and controller model. Remove names and personal paths. Keep crash files private. They can contain personal information.

Open a [project issue](https://github.com/Anniiki/project-oahu/issues).
