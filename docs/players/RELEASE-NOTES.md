# Project Oʻahu player preview 0.1.5

## [Download Project Oʻahu 0.1.5 for Windows](https://github.com/Anniiki/project-oahu/releases/download/v0.1.5/ProjectOahu-0.1.5-windows.zip)

**This ZIP is the only file you need.** The other files in the list below are for the launcher's automatic updates. If you already have the launcher, it updates itself when it opens.

This version only fixes problems. A player who tried 0.1.4 reported the first two: thank you.

### What is fixed

- **The game fills the screen again.** With the direct renderer, the game could stay in a window with a title bar and a picture cut on the right and at the bottom, whatever display mode you chose. We could reproduce it with a picture larger than the desktop, which is what the old game sees when Windows enlarges texts and apps (125 %, 150 % and so on). The game now covers the whole screen in both full screen modes on our PC; we have not seen it yet on a Windows set above 100 %. In windowed mode, it opens a whole window in the middle of the screen, and that window stays where you move it.
- **Discord status and the list of games played.** They never worked in any version we published: the launcher was waiting for a file that the game program never wrote. That was our mistake. It writes it now. The status is on by default: to turn it off, use **Preferences** > **Discord status**.
- **The performance panel hides less of the menus.** In its full view, the **F9** panel becomes smaller at home, in the garage and on the map, and comes back in full on the road. It still covers the title of these menus, and it stays in full over the pause and the options opened on the road: press **F9** to change the view.
- **A lighter installation.** The launcher no longer copies disc images and archives (ISO, 7z, ZIP and so on) that lie next to the game program. It also refuses to install inside a game folder before it creates anything there.
- **A more useful test report.** It now also says the scale and position of each screen, the window and the display mode the game really got, and what the launcher did last, Discord included. It still leaves out names and folders, and nothing is sent by itself: you read it, then you choose to post it.

New since 0.1.3? The [0.1.4 page](https://github.com/Anniiki/project-oahu/releases/tag/v0.1.4) lists the direct renderer, the installation from your own copy, the settings in the game and the seven languages.

**The game must run from original 1.66 A files.** The original `TestDriveUnlimited.exe` is 16,797,696 bytes. Repacks and mod packs such as Platinum use a different file, even if the menu shows 1.66 A. If the launcher refuses your game, use **Gameplay** > **Install the game from my copy**: it can rebuild the original files from what you own.

### Steering wheels: please read this first

**No real wheel has been tried yet**, only a simulated one.

- Keep your hands off the rim the first time the car appears on the road. If the wheel pulls hard, pause the game or unplug the wheel, then lower the strength.
- If the launcher recognizes your wheel but you have not set it up yet, the original game does not see it. Set it up on the **Wheel** page first.
- Set your wheel to **PC mode** if it has one. The setup now also looks for wheels in Xbox mode, but without force feedback. If yours looks like an ordinary controller, unplug the other controllers and confirm it on the **Wheel** page.

### How we tested it

Four sessions with the exact game files of this release, on one Windows 11 PC with an AMD card and a 2560 x 1440 screen at 100 %, on a test profile, with captures reviewed one by one:

- **Full tour with a simulated Xbox controller, usual renderer:** home, garage, car interior, road, radio, windows, map, GPS target, race start, driving, pause, options and QUIT, in English on a French profile.
- **The same tour with the direct D3D12 renderer:** no visible difference in the picture. At the same point of the race, the panel showed 74 frames per second with the usual renderer and 156 with the direct one, with a cap at 160.
- **Simulated wheel with pedals and H-pattern shifter, direct renderer:** pulling away, stalling and restarting, reverse, unplugging and replugging.
- **OBS game capture, usual renderer:** right picture at home, on the road, on the map and after a race, with the performance panel.

The window was checked in three more sessions with trial builds of the same code, not again with these exact files: a 3840 x 2160 picture on the 2560 x 1440 screen without borders, which showed the fault before the fix and fills the screen now, exclusive full screen at 1920 x 1080, and a window of 1280 x 720. Each time, the window was measured at the start, at home and on the road. **We could not try a Windows scale above 100 % in a real game**: the placement was only tested by program, from 125 to 300 %.

The package was really installed from a game folder with an ISO file and an archive in it, then removed: every copied file was identical, and the source did not change. After that trial, only the test report of the launcher was changed. The first full installation took nine and a half minutes on a hard drive.

The game closed normally each time and the original saves were unchanged. These are our own tests. No player has tried this build yet.

### Still to be checked

- Any version of Windows 10. The game program needs a part of Windows that old versions of Windows 10 may not have: keep yours up to date.
- The window on a computer with a Windows scale above 100 %, with several screens, or with HDR on.
- The Discord status and the list of games played with a real Discord. Both halves were tested, each on its own.
- The "Could not write license data!" fix of 0.1.3: one player could enter their key with 0.1.4. We are waiting for a second one.
- Every real steering wheel, pedal set, shifter and force feedback.
- The direct D3D12 renderer on NVIDIA and Intel cards, and switching windows while it runs.
- Physical controllers and vibration with this exact build, and PlayStation controllers with their button prompts.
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
- The direct renderer has been tried on two PCs, both with an AMD card. If something looks wrong, set it to **Off** and send us a test report.
- One test report shows pauses of one to two and a half seconds during loading. We have not found the cause yet.
- With a controller, **binding a key** in the options still shows a mouse icon.
- With a frame cap and the direct renderer, some frames still arrive late, so the graph is not flat.
- There is no confirmed general fix for traffic stutter.

### Report a problem

Choose **Preferences** > **Create a test report** and attach the file. It holds your hardware, your screens and their scale, your options, your wheel setup, how your last games ended, the troubles of your last three games and a summary with one line per minute (frame rate, game mode, car). It also holds the last lines of the launcher's own log. It leaves out names, folders and serial numbers. Read it before you post it. For stutter, press **Shift+F9** when it happens: the measure joins the report.

Keep crash files private. They can contain personal information.

Open a [project issue](https://github.com/Anniiki/project-oahu/issues).

### Files

- `ProjectOahu-0.1.5-windows.zip` contains the launcher and mod.
- Use `SHA256SUMS.txt` to check that your download matches the published files.
- Matching public source: tag `v0.1.5`. This build also contains parts that are not in the public repository, such as the 64-bit trial, the controller and wheel layers in the game, the button icons, the code that places the performance panel in the game, the settings page in the game, the code that places the game window, the record of the current game for Discord, the lighter steps for trees, lights and signs, the exact frame cap, the fix that keeps the graphics settings, the view distance, the program that copies the game, the brightness for the default renderer, and the fixes for RTSS and OBS.

The download includes no game executable, original game archives, saves or product keys.

The project drew the Xbox and PlayStation button icons. Their tables use texture names, dimensions and hashes read from the game. The icons contain no pixels from the game.
