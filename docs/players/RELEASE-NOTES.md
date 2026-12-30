# Project Oʻahu player preview 0.1.7

## [Download Project Oʻahu 0.1.7 for Windows](https://github.com/Anniiki/project-oahu/releases/download/v0.1.7/ProjectOahu-0.1.7-windows.zip)

**This ZIP is the only file you need.** The other files in the list below are for the launcher's automatic updates. If you already have the launcher, it updates itself when it opens.

This is a repair version. It is 0.1.6 plus one fix and a better test report.

### What changes

- **"Could not write license data!"** One player still had this message with 0.1.6, although their game starts normally without Project Oʻahu. Their log showed us why: **our mod made every file write of the game fail on their computer**, 982 out of 982. Our mod opens each file with a safety option of Windows. On Windows 11 it works on our computers. **Windows 10 refuses that option for every file on a drive**, and that player has Windows 10 (22H2). So this fault probably concerned everyone on Windows 10. The mod now sees this answer, checks that the real place is not your original game or your original saves, and opens the file the normal way.
- **Two similar faults are fixed too.** Files that Windows redirects when an old game writes in a protected folder now go through, and so do files in folders that you moved to another drive.
- **Controllers:** the same safety option could have blocked a controller on such a computer. It has the same fix.
- **What is not proven yet:** we made a test version that refuses files as that computer does. Without the fix, its writes fail with the same error codes; with the fix, they all work. We have no Windows 10 computer to try the real game on, and that player has not tried this version yet. If you had this message, please tell us whether it works or not.
- **A test report that says why.** If a file of the game cannot be written, the report now says who refused it (Windows or our mod), in which kind of folder, and whether the file is read-only. It gives no file name, no folder and no user name.

Everything else is the same as in 0.1.6. The [0.1.6 page](https://github.com/Anniiki/project-oahu/releases/tag/v0.1.6) lists what that version changed.

**The game must run from original 1.66 A files.** The original `TestDriveUnlimited.exe` is 16,797,696 bytes. Repacks and mod packs use a different file, even if the menu shows 1.66 A. If the launcher refuses your game, use **Gameplay** > **Install the game from my copy**: it can rebuild the original files from what you own.

### Steering wheels: please read this first

**No real wheel has been tried yet**, only a simulated one.

- Keep your hands off the rim the first time the car appears on the road. If the wheel pulls hard, pause the game or unplug the wheel, then lower the strength.
- If the launcher recognizes your wheel but you have not set it up yet, the original game does not see it. Set it up on the **Wheel** page first.
- Set your wheel to **PC mode** if it has one. The setup now also looks for wheels in Xbox mode, but without force feedback. If yours looks like an ordinary controller, unplug the other controllers and confirm it on the **Wheel** page.

### How we tested it

The [release page](https://github.com/Anniiki/project-oahu/releases/tag/v0.1.7) lists the tests of this version.

### Still to be checked

- Any version of Windows 10, with this fix. The game program needs a part of Windows that old versions of Windows 10 may not have: keep yours up to date.
- HDR. Windows scales of 125 % and 150 %, and two screens, worked for two players with 0.1.5.
- The list of games played on Discord. The Discord status worked for two players with 0.1.5.
- The "Could not write license data!" fix of this version, on the computer of a player who had the message.
- Every real steering wheel, pedal set, shifter and force feedback.
- The direct D3D12 renderer on Intel cards, and switching windows while it runs.
- A frame cap above the refresh rate of your screen. With a cap at 240 on a 160 Hz screen and the game behind another window, the panel showed about 225. We have not checked it with the game in front.
- Vibration with this exact build, and PlayStation controllers with their button prompts.
- Variable refresh rate on real G-SYNC and FreeSync displays.
- RTSS and Xbox Game Bar overlays with this build. They were last checked with 0.1.0.
- OBS capture with the direct renderer, and in the windowed and exclusive full screen modes.
- The performance panel on screens that are not 16:9.

### Install

Requires 64-bit Windows. Designed for Windows 10 (version 1703 or later) and Windows 11. Our in-game tests so far were on Windows 11 only. You need your own PC copy of Test Drive Unlimited and 13 GB free on a local drive (the launcher's copy of the game uses about 8 GB). If the launcher also has to install the game, allow 8 GB more.

1. Download the launcher ZIP with the link at the top of this page. You do not need the source code.
2. Extract the **whole archive** into a new folder outside the game folder. Keep all the files together.
3. Double-click `ProjetOahu.exe` in the extracted folder. An installation page opens and looks for your game by itself: an installed copy, a disc or an ISO file. Check line 1 and the language.
4. Choose **Install**. This can take several minutes. The launcher makes a separate copy of the game. The first time, it also copies the game saves available locally in Windows Documents into your preview profile. If it finds none, you start with an empty profile. No game at hand? **Install launcher only** lets you add it later.
5. In the launcher, connect your controller, or set up your wheel on the **Wheel** page, and choose **Play**.

Your preview progress stays separate. To go back, close the preview and start your original game as usual. To remove the preview, close the launcher and choose **Project Oʻahu** > **Uninstall** in Windows **Apps**. Leave progress set to **kept**. See the [Player Guide](https://github.com/Anniiki/project-oahu/blob/main/docs/players/PLAYER-GUIDE.md) for save locations.

Windows may warn you because the programs have no Windows publisher signature. Check that you downloaded the archive from the project's release page. If Windows blocks it, stop and note the exact message. The launcher checks the signature of its own updates before it installs them.

### Discord

If Discord is running, your friends can see what you do in the game and which car you drive. To turn this off, choose **Preferences** > **Discord status** > **Off**.

### Updates

By default, the launcher checks for updates when it opens. It installs them automatically while the game is closed. To approve each update first, choose **Preferences** > **Install updates** > **Ask me**. If a new launcher fails its startup check, it may restore the previous version. This can take several attempts and requires the previous version to be available.

### Known issues

- With the usual renderer, the game itself limits the frame rate on fast PCs. The performance panel (**F9**) says so.
- **NVIDIA with the direct renderer:** one player with an RTX 2080 SUPER played for 20 minutes, then the graphics card stopped responding in another session. We do not know the cause yet. If it happens to you, send us a test report.
- **Screens wider than 16:9** (21:9, 32:9): menus, map and gauges are still stretched. This is our next work.
- Do not open an old ZIP again after the update. Use the shortcut. The 0.1.3 ZIP would create a second installation next to the first one.
- If the game still shows a message about its **license**, close it and send us a test report made right after. We never ask for your key, and the report does not contain it.
- Some pauses remain, while loading and when the game changes screens. One test report of 0.1.4 shows pauses of one to two and a half seconds during loading; we do not know yet if this version shortens them on that computer.
- Leaving the menu of the Escape key stops the game for about three seconds. It comes from the original game.
- With a controller, **binding a key** in the options still shows a mouse icon.
- With a frame cap and the direct renderer, some frames still arrive late, so the graph is not flat.
- There is no confirmed general fix for traffic stutter.

### Report a problem

Choose **Preferences** > **Create a test report** and attach the file. It holds your hardware, your free disk space, whether some parts of Windows are present, your screens and their scale, the versions of the launcher, your options, your wheel setup, how your last games ended, the troubles of your last three games and a summary with one line per minute (frame rate, game mode, car). It also holds the last lines of the launcher's own log. It leaves out names, folders and serial numbers. Read it before you post it. For stutter, press **Shift+F9** when it happens: the measure joins the report.

Keep crash files private. They can contain personal information.

Open a [project issue](https://github.com/Anniiki/project-oahu/issues).

### Files

- `ProjectOahu-0.1.7-windows.zip` contains the launcher and mod.
- Use `SHA256SUMS.txt` to check that your download matches the published files.
- Matching public source: tag `v0.1.7`. This build also contains parts that are not in the public repository, such as the 64-bit trial, the controller and wheel layers in the game, the button icons, the code that places the performance panel in the game, the settings page in the game, the code that places the game window, the record of the current game for Discord, the lighter steps for trees, lights and signs, the exact frame cap, the adaptive gearbox, the fix that keeps the graphics settings, the view distance, the program that copies the game, the brightness for the default renderer, and the fixes for RTSS and OBS.

The download includes no game executable, original game archives, saves or product keys.

The project drew the Xbox and PlayStation button icons. Their tables use texture names, dimensions and hashes read from the game. The icons contain no pixels from the game.
