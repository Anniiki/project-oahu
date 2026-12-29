# Project Oʻahu player preview 0.1.6

## [Download Project Oʻahu 0.1.6 for Windows](https://github.com/Anniiki/project-oahu/releases/download/v0.1.6/ProjectOahu-0.1.6-windows.zip)

**This ZIP is the only file you need.** The other files in the list below are for the launcher's automatic updates. If you already have the launcher, it updates itself when it opens.

This version repairs the launcher, reduces stutter, and stops the game from freezing when the graphics card fails.

### What changes

- **Updating and installing again now work.** With 0.1.3 to 0.1.5, opening a newer ZIP could end with "This installation could not be opened": the check of the installed version was too strict, and one small difference was enough to refuse everything. Open the new ZIP and choose to install: the launcher now finds a damaged or missing file and, if you agree, puts it back. If the old launcher or the game is still open, it asks you to close it, then goes on. We really updated 0.1.3, 0.1.4 and 0.1.5 to this version on one PC. Progress was kept each time.
- **If your antivirus removed a file**, open the ZIP of this version again: the launcher says which file is missing and offers to put it back.
- **A new look for the launcher**: the logo of the project, and the Earth seen from space.
- **No more endless freeze when the graphics card stops responding** (direct renderer). The game now tells you and closes. If it happens again, the test report says what the card was doing. This does not repair the cause: we are still looking for it. We cannot make a card fail on our PC, so only automatic tests have checked this part.
- **Tearing**: both renderers now wait for the screen by default. On a 160 Hz screen, with the direct renderer, the person who played this build saw no tearing.
- **Police cars that were invisible but solid** now appear. When a person played this build, the fault struck six police cars that stayed on the road: all six became visible, and three of them passed within 7 meters. We then caused the fault on purpose: with 0.1.5, 32 cars out of 32 stayed invisible, three of them police cars; with this version, 25 out of 25 became visible, all of them other cars.
- **The adaptive automatic gearbox works**: it used to change nothing in the game.
- **The right button icons** on the map and in the Options menu.
- **Fewer pauses with the direct renderer.** The picture could stop for a moment when new trees, fences or roadside objects appeared. A good part of these pauses came from our own renderer, which prepared some effects in the middle of a frame. It now does that work aside. On our test PC, on the same road, the longest pauses added up to 0.7 and 1.0 seconds, instead of 1.3 and 1.8 with 0.1.5. The worst one lasted about 0.1 second instead of 0.4. **Stutter is not gone**: some pauses come from the game itself, for example when a race starts.
- **The pause caused by our button icons is gone.** The game stopped for almost a tenth of a second when the car first appeared on the road. For a moment, you may now see the original arrows of the game before our icons.
- **A launcher that fits more screens.** On small screens, on screens turned upright and with a high Windows scale, the window keeps all its buttons within reach. We checked this with pictures made by the program, not on such screens.
- **Your settings are kept** when another program, such as an antivirus or a backup tool, holds the settings file for a moment.
- **A clearer message** when Windows lacks a part the game needs: the launcher now asks you to install the Windows updates.
- **A more useful test report.** It now says how long the short pauses lasted and what the renderer was waiting for. If a vibration is refused, it also says in which situation.
- **The 64-bit trial** (optional, not the real game yet): route guidance on real roads, buildings in their right place, the solo races of the game against the clock, and one race with five opponents.

New since 0.1.4? The [0.1.5 page](https://github.com/Anniiki/project-oahu/releases/tag/v0.1.5) explains the fix for the game that stayed in a window, and the Discord status.

**The game must run from original 1.66 A files.** The original `TestDriveUnlimited.exe` is 16,797,696 bytes. Repacks and mod packs such as Platinum use a different file, even if the menu shows 1.66 A. If the launcher refuses your game, use **Gameplay** > **Install the game from my copy**: it can rebuild the original files from what you own.

### Steering wheels: please read this first

**No real wheel has been tried yet**, only a simulated one.

- Keep your hands off the rim the first time the car appears on the road. If the wheel pulls hard, pause the game or unplug the wheel, then lower the strength.
- If the launcher recognizes your wheel but you have not set it up yet, the original game does not see it. Set it up on the **Wheel** page first.
- Set your wheel to **PC mode** if it has one. The setup now also looks for wheels in Xbox mode, but without force feedback. If yours looks like an ordinary controller, unplug the other controllers and confirm it on the **Wheel** page.

### How we tested it

Seven sessions with the exact game files of this release, on one Windows 11 PC with an AMD card and a 2560 x 1440 screen at 100 %. Captures of the automatic sessions were reviewed afterwards:

- **A person played it**, direct D3D12 renderer: about ten minutes of driving and races, then the map. No invisible police car, no tearing seen.
- **Full tour with a simulated Xbox controller, direct D3D12 renderer:** home, garage, car interior, road, radio, windows, map, GPS target, race start, driving, pause, options and QUIT, in English on a French profile. No new fault seen in the picture.
- **The same tour with the usual renderer, while OBS captured the game:** right picture in OBS at home, on the road, on the map and after a race, with the performance panel. 13 seconds into the race, the panel showed 66 frames per second here and 143 with the direct renderer, with a cap at 160.
- **Simulated wheel with pedals and H-pattern shifter, direct renderer:** pulling away, stalling, restarting, reverse, unplugging and replugging.
- **The settings page in the game, direct renderer:** view distance, texture filtering, frame cap and performance panel changed on the road.
- **Two drives to look for invisible cars, direct renderer.** The fault did not come up by itself in the first one. We caused it on purpose in the second one, and in one more drive with 0.1.5 to compare.

**How we measured the pauses.** Four sessions with test builds, two of 0.1.5 and two of an earlier build of 0.1.6, one after the other on the same road, with the direct renderer and the game window in the background. We added up the longest frame of each group of 600 frames on the road, and left out the moments close to our own screenshots. 0.1.6 was better in both pairs, by 45 % and 46 %. A first count on four earlier sessions gave no clear answer, because it also held our screenshots and a loading pause. We then wrote down this rule before the new sessions. One PC only: yours may show another result.

The package was really installed twice from a game folder with an ISO file and an archive in it. Every copied file was identical, the source did not change, and the removal kept the progress.

The window modes were not tried again: exclusive full screen, 3840 x 2160 and a 1280 x 720 window were last checked with trial builds of 0.1.5. **We could not try a Windows scale above 100 % in a real game.**

The game closed normally each time and the original saves were unchanged. These are our own tests. No player outside the project has tried this build yet.

### Still to be checked

- Any version of Windows 10. The game program needs a part of Windows that old versions of Windows 10 may not have: keep yours up to date.
- HDR. Windows scales of 125 % and 150 %, and two screens, worked for two players with 0.1.5.
- The list of games played on Discord. The Discord status worked for two players with 0.1.5.
- The "Could not write license data!" fix of 0.1.3: one player could enter their key with 0.1.4. We are waiting for a second one.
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
- A message about the **license of the game** comes from the original game, not from the launcher, and this project cannot change it.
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

- `ProjectOahu-0.1.6-windows.zip` contains the launcher and mod.
- Use `SHA256SUMS.txt` to check that your download matches the published files.
- Matching public source: tag `v0.1.6`. This build also contains parts that are not in the public repository, such as the 64-bit trial, the controller and wheel layers in the game, the button icons, the code that places the performance panel in the game, the settings page in the game, the code that places the game window, the record of the current game for Discord, the lighter steps for trees, lights and signs, the exact frame cap, the adaptive gearbox, the fix that keeps the graphics settings, the view distance, the program that copies the game, the brightness for the default renderer, and the fixes for RTSS and OBS.

The download includes no game executable, original game archives, saves or product keys.

The project drew the Xbox and PlayStation button icons. Their tables use texture names, dimensions and hashes read from the game. The icons contain no pixels from the game.
