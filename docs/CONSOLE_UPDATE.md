# Updating a Tab5 game console to the console launcher

The console launcher is the P4 Launcher with the driver for the console's own gamepad built in. The stock
launcher has no such driver: a console updated to it shows "0 pads" and its buttons do nothing.

You do this once, from the SD card. After that, **Settings > Update** on the console brings later console
launchers over Wi-Fi and keeps the gamepad working.

Nothing on the card is changed: games, saves and Wi-Fi settings stay.

## What you need

- A computer that can read the console's microSD card.
- Two files from the newest release at <https://github.com/djb-rh/ESP32_P4_Launcher/releases>:
  - `lx_tab5_bridge.bin`
  - `lx_tab5.bin`
- The console on its charger or with a charged battery.

## 1. See which launcher the console has

On the console open **Settings** (the gear, top right) and read the **Launcher** line.

- **v0.38.0 or higher** (with or without `-c1` after it): skip to step 3.
- **Lower than v0.38.0** (v0.34.0, for example): do step 2 first.

## 2. Only for a launcher lower than v0.38.0: the bridge

The newer launcher is too big for the old launcher's storage layout. The bridge is a small in-between launcher
that changes the layout.

1. Switch the console off and take out the microSD card.
2. Put the card in the computer. Open its `update` folder (make one at the top of the card if there is none).
3. Copy `lx_tab5_bridge.bin` into `update` and rename the copy to `launcher.bin`.
4. Eject the card, put it back in the console and switch the console on.
5. The console asks **"Install launcher 0.38.0-c1 from the SD card?"** Choose **Install**. It installs and
   restarts by itself.
6. After the restart it shows **"Moving the launcher to the bigger flash layout. Don't turn the board off
   (about 30 s)."** Leave it alone until it has restarted once more and the home screen is back.

## 3. The console launcher

1. Switch the console off and take out the microSD card.
2. Put the card in the computer and open its `update` folder.
3. Copy `lx_tab5.bin` into `update` and rename the copy to `launcher.bin`.
4. Eject the card, put it back in the console and switch the console on.
5. The console asks **"Install launcher 0.53.0-c1 from the SD card?"** (the number is the release's). Choose
   **Install**. It installs and restarts by itself.

## 4. Check

- The bottom line of the home screen says **1 pad**, and the console's buttons move the highlight.
- **Settings** shows **Launcher v0.53.0-c1** (or the release's number) and **Input: board pad (P1)**.

## Good to know

- The screen may flash white while a launcher is being installed. That is a known quirk; let it finish.
- If the console says **"Update failed: The new launcher did not start, so the previous version was
  restored"**, nothing is lost. It is running what it ran before; say so to whoever gave you these steps.
- If no question appears after switching on, the file is not at `update/launcher.bin` on the card, or it is the
  version the console already has. After an install the console renames the file to `launcher.done`.
- From now on use **Settings > Update** for the launcher. It reads the console releases, not the stock ones.
- The **Store** works as before for games and apps.

---

## For whoever makes the releases

Branches in `djb-rh/ESP32_P4_Launcher`:

- `tab5-console`: an upstream release tag, then two commits: the Tab5 gamepad driver, and the console build
  (version `<upstream>-cN`, update address, `tools/console_release.py`).
- `tab5-console-bridge`: upstream v0.38.0 with the same two changes, version `0.38.0-c1`. It only has to be
  rebuilt if the driver in it must change; it must stay under 3 MB.

A new release:

1. Rebase `tab5-console` onto the new upstream tag (or cherry-pick its two commits onto it) and set
   `LX_LAUNCHER_VERSION` in `components/lx_common/include/lx_common.h` to `<upstream version>-c1`. A second
   build on the same upstream version is `-c2`, and so on.
2. `cd launcher && idf.py -B build_m5stack_tab5 -DLX_BOARD=m5stack_tab5 build` (ESP-IDF v5.5.6).
3. `python3 tools/console_release.py --bridge <bridge image> 0.38.0-c1` writes `build/console-release/`.
4. Put `lx_tab5.bin` on a console here (card or USB) and check the pad, the Store and Settings > Update.
5. Only then publish with the `gh release create` line the tool printed. Every console whose owner presses
   Update gets what is published.
