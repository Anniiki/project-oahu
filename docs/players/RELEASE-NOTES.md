# Project Oʻahu player preview 0.1.4

## [Download Project Oʻahu 0.1.4 for Windows](https://github.com/Anniiki/project-oahu/releases/download/v0.1.4/ProjectOahu-0.1.4-windows.zip)

**This ZIP is the only file you need.** The other files in the list below are for the launcher's automatic updates. If you already have the launcher, it updates itself when it opens.

**The game must run from original 1.66 A files.** The original `TestDriveUnlimited.exe` is 16,797,696 bytes. Repacks and mod packs such as Platinum use a different file, even if the menu shows 1.66 A. If the launcher refuses your game, use **Gameplay** > **Install the game from my copy**: it can rebuild the original files from what you own.

### What changes for you

- **Many more frames per second, if your PC can use the direct renderer.** The launcher now tries our direct D3D12 renderer by itself. On our test PC, on the same road, without a frame cap, the game went from about 70 to about 300 frames per second. Only one PC with an AMD card has been tried, so yours will differ.
- **It goes back by itself after a problem.** Before the game starts, the launcher checks your graphics card and driver. If the check fails, or if the game crashed, froze or lost the graphics card last time, it uses the usual renderer and says why. **Graphics** > **Direct D3D12 rendering (trial)** shows the reason and lets you choose **Automatic**, **On** or **Off**.
- **The first start is longer, once.** The launcher prepares the direct renderer from your copy of the game. It took a little over a minute on our test PC. You can cancel: the game then starts with the usual renderer.
- **Your copy of the game does not have to be perfect any more.** The installation page, also under **Gameplay** > **Install the game from my copy** until a game is prepared, starts from what you own: a PC disc, your own ISO file, or a game already installed, even one changed by a repack or a mod pack. It checks each of the 6,697 files against version 1.66 A (four of them by size only), keeps the right ones and leaves the others. If your copy is older or its program was changed, add the official 1.66A patch file you own: the launcher reads the original files in it and never runs it. If something is still missing, it tells you what, and you can resume with another copy. On a hard drive, this answer can take several minutes. Your own copy is never changed. Allow about 8 GB for the new folder, on top of the space listed under **Install**. The game still asks for your own product key. We tried it with two European discs, from February 2007 and 1.66 A, and with an installed game we had damaged on purpose. Discs from other regions have not been tried.
- **Settings without leaving the game.** Press **F10**, or both sticks of the controller together, to open a page over the game: view distance, texture filtering, frame cap and performance panel. The change is immediate and the launcher keeps your choices. We tried it with a controller, not yet with the F10 key in a full game. To turn it off: **Graphics** > **In-game graphics settings (F10)**.
- **The performance panel no longer covers the GPS.** The **F9** panel now stops above the map at every resolution. We checked its position on 16:9 screens only. It also appears in OBS game captures now, checked with the usual renderer. In its full view, it still hides the left part of the menus: press **F9** to change the view.
- **The launcher speaks seven languages.** English, French, German, Portuguese, Spanish, Italian and Russian. The translations have not been reviewed by native speakers yet: tell us what sounds wrong.
- **Trees, lights and roadside signs cost less.** With the direct renderer, three slow steps of the game were made lighter. On our test PC, the slowest frames on the road became shorter. The average frame rate stays about the same.
- **A steadier game rhythm with a frame cap.** The game now restarts at almost exactly the same interval for each frame. The frame time graph is still not flat with a cap: on our test PC, about one frame in twenty is still late. The delay seems to come from the graphics card when it has little to do. We are still working on it.
- **Smoother trees and fences.** **Graphics** > **Render scale** computes the picture at 125, 150 or 200 % and brings it back to your screen size. It works with the direct renderer only. On our test PC, 150 % on a 2560 x 1440 screen kept the same frame rate, because the graphics card had room to spare. On a slower card, stay at 100 %.
- **Your game language is respected.** The language you choose in the launcher now applies to a profile that already exists. We checked the menus and the texts of a race in English on a French profile.

### Steering wheels: please read this first

**No real wheel has been tried yet**, only a simulated one.

- Keep your hands off the rim the first time the car appears on the road. If the wheel pulls hard, pause the game or unplug the wheel, then lower the strength.
- If the launcher recognizes your wheel but you have not set it up yet, the original game does not see it. Set it up on the **Wheel** page first.
- Set your wheel to **PC mode** if it has one. The setup now also looks for wheels in Xbox mode, but without force feedback. If yours looks like an ordinary controller, unplug the other controllers and confirm it on the **Wheel** page.

### How we tested it

Five sessions with the exact game files of this release, on one Windows 11 PC with an AMD card, on a test profile, with captures reviewed one by one:

- **Full tour with a simulated Xbox controller, usual renderer:** home, garage, car interior, road, radio, windows, map, GPS target, race start, driving, pause, options and QUIT, in English on a French profile.
- **The same tour with the direct D3D12 renderer:** no visible difference in the picture. In the same race, the panel showed 63 to 75 frames per second with the usual renderer and 152 to 159 with the direct one, with a cap at 160.
- **Simulated wheel with pedals and H-pattern shifter, direct renderer:** pulling away, stalling and restarting, reverse, unplugging and replugging. No gear change at speed was seen with this build.
- **OBS game capture, usual renderer:** right picture at home, on the road, on the map and after a race, with the performance panel.
- **The settings page, direct renderer:** opened with both sticks, each setting changed and saved, car held still while the page is open even with the throttle pressed, normal driving after it closes.

The game closed normally each time and the original saves were unchanged. In these sessions the direct renderer was turned on by us. The launcher's automatic choice, the installer for your own copy of the game and the render scale were tried with test builds of this version, not again with these exact files.

These are our own tests. No player has tried this build yet.

### Still to be checked in game

- The "Could not write license data!" fix, on a computer that showed the message.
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
- The direct renderer has only been tried on one PC with an AMD card. If something looks wrong, set it to **Off** and send us a test report.
- With a controller, **binding a key** in the options still shows a mouse icon.
- With a frame cap and the direct renderer, some frames still arrive late, so the graph is not flat.
- There is no confirmed general fix for traffic stutter.

### Report a problem

Choose **Preferences** > **Create a test report** and attach the file. It holds your hardware, your options, your wheel setup, how your last games ended, the troubles of your last three games and a summary with one line per minute (frame rate, game mode, car). It leaves out names, folders and serial numbers. Read it before you post it. For stutter, press **Shift+F9** when it happens: the measure joins the report.

Keep crash files private. They can contain personal information.

Open a [project issue](https://github.com/Anniiki/project-oahu/issues).

### Files

- `ProjectOahu-0.1.4-windows.zip` contains the launcher and mod.
- Use `SHA256SUMS.txt` to check that your download matches the published files.
- Matching public source: tag `v0.1.4`. This build also contains parts that are not in the public repository, such as the 64-bit trial, the controller and wheel layers in the game, the button icons, the code that places the performance panel in the game, the settings page in the game, the lighter steps for trees, lights and signs, the exact frame cap, the fix that keeps the graphics settings, the view distance, the program that copies the game, the brightness for the default renderer, and the fixes for RTSS and OBS.

The download includes no game executable, original game archives, saves or product keys.

The project drew the Xbox and PlayStation button icons. Their tables use texture names, dimensions and hashes read from the game. The icons contain no pixels from the game.
