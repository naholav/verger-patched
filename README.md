<div align="center">

<img src="docs/logo.png" width="96" alt="">

# Verger, patched

Apple Music on Linux with lossless and Hi-Res audio, up to 24-bit/192 kHz.
The Windows app runs in Wine. This is a fork of [Verger](https://github.com/AnnoyedDev/verger) with fixes.

**English** | The original project's pages, without the changes of this fork: [Français](README.fr.md) | [日本語](README.ja.md)

[![License: PolyForm Noncommercial 1.0.0](https://img.shields.io/badge/license-PolyForm%20Noncommercial%201.0.0-1689C6)](LICENSE)

</div>

> Unofficial and not affiliated with Apple or Microsoft. This repository contains no Apple or Microsoft code: you bring your own copy of the app, and the setup script downloads the rest from official sources.

## What this fork fixes

- **Freezes:** closing the app could leave a hanging copy, and then it did not open again. It could also freeze while minimised or covered, or stop taking mouse clicks after much use of the mini player.
- **Music that stops:** every song left an open sound stream behind. That could stop playback until a restart, and after about 150 songs it silenced the whole computer.
- **Crashes:** when the moving cover background or the mini player's background should appear, and two inside Wine: one during track changes, and one that could strike any program thread at random.
- **No way back after a crash:** Wine kept the dead audio process, so a new start showed only a spinner or an error. Now the app opens and plays again: when you close its "Something went wrong" message, it starts again by itself (if it had run for a minute or more, and not more than twice in ten minutes). A start that stalls is stopped and repeated once, and a stored "minimised" window no longer makes the app open without a window.
- **Blurry picture:** the app now runs on Wine's Wayland driver and is sharp at fractional scaling, also on Ubuntu 24.04.
- **Broken downloads:** a lost connection no longer lowers the quality of the song; the download goes on where it stopped, and a server that does not answer is asked again instead of 20 seconds of silence.
- **Lost settings:** a saved setting could be deleted when the app started.
- **Leftovers on the screen:** the white line around the window, edges of scrolled lists over the title, a line where the side menu was.
- **Mini player and full-screen player:** cover, lyrics and buttons are drawn.
- **Growing use of threads and files,** worst with the mini player open.

New: a [quality display](#quality-display) in the top bar, which also tells you when a song is not lossless.

Causes and repairs, one by one: [CHANGES.md](CHANGES.md). Most of the work is Verger's: the port itself, sign-in, playback, the library and the rest come from [AnnoyedDev](https://github.com/AnnoyedDev/verger).

## Status

Actively maintained: I use this app on Ubuntu for lossless hi-fi listening, so I keep fixing the bugs I run into and updating this repository.

Tested on one computer: Ubuntu 24.04, GNOME 46 on Wayland, 150 % scaling, NVIDIA RTX 5090, app version 1.1792.39942.0. Listened to through a Topping DX5 II (DAC and headphone amplifier) with Focal Clear MG Pro headphones. Reports from other systems are welcome in the [issues](https://github.com/naholav/verger-patched/issues).

Verger lists as working, and this fork does not change: sign-in, library, private playlists, search, radio, lyrics, queue, right-click menus, drag and drop, seeking, media keys and the desktop media controls (MPRIS, needs python-gobject), volume, settings and non-Latin titles. Not every one of them was tried again here.

Known gaps:

- The audio is not bit-perfect. The app sends everything at one fixed rate, see [Sound quality](#sound-quality).
- Coloured emoji need the font that Firefox brings with it: `linux/install.sh` looks for it and makes a copy the app can use. Without Firefox some emoji are drawn in one colour and the rest show as a box, as the newest ones also do with it. Emoji joined from several (a family, for example) appear one after the other in titles. In the search box a sign that is an emoji only on request (☀️, for example) stays in one colour, and a key such as 1️⃣ is a plain digit.
- Hindi and related scripts, Khmer and Burmese are drawn, but Wine does not put all their signs together the right way.
- Rare: the app ended in 1 of 55 test runs of fast scrolling through search results, inside `Microsoft.UI.Xaml.dll`. The cause is found and repaired (see [CHANGES.md](CHANGES.md)). The repaired version ended none of 220 such runs. The unrepaired one ended none of a further 60 either, so the count says little; what says more is that the clash behind it, recorded in two of three slowed runs before, was not recorded in two slowed runs after. If the app ends all the same, the start script opens it again.
- Rare: once in several hundred test starts the app ended right at the start, inside `AMP.Services.dll`. The cause is not known.
- Whether covers from your own library look coarser than those from the catalogue was not checked.
- The moving cover background is a blurred, rotating cover without the wave of the original.
- After you close the mini player, the main window stays minimised until you click it in the dock. That is how the app itself does it.
- Animated covers are missing. Verger also lists that dragging quickly along the progress bar can crash the audio process; about 55,000 such requests in a test without the app did not.
- Menus and the window buttons have a dark box around them where Windows draws a soft shadow. Drawing the page behind them was tried and left out: the menus then became hard to read.
- When the app changes between two lossless rates in the middle of a song, the song can stop early. Seen once, after a broken download; such downloads now go on from the same byte, so this should be rare.
- Memory use can grow: in one stress run about 4 MB per song and 3 MB each time the mini player was opened. In an evening of normal use the audio process went up and down between 626 and 762 MB. The cause is not found; closing the app frees it.
- The crash inside Wine during a track change was seen once. The patch removes the failure that ended the app. What set it off was probably the stray signal described in the next point.
- The audio process crashed at a change of song, at the same place on 17 and on 18 December. The cause was found on 19 December: Wine went on signalling an event that Apple's audio library had closed, and the signal hit a thread that was opening a connection. It is repaired (see [CHANGES.md](CHANGES.md)) and no longer happens in a test that crashed in 5 of 12 runs before, but the repair is new in daily use. If the app still says "Something went wrong", perhaps behind its own window, press "Quit" and it starts again. The log of such a crash is kept (see [Usage](#usage)).
- Sometimes a start stalled without a working window (twice on 18 December, three times in a row on 21 December), a window stopped answering after hours (20 December), or the app hung while closing. In 77 test starts on 21 December 5 had such trouble, of three kinds. Two are repaired (see [CHANGES.md](CHANGES.md)): threads that wait for each other's locks, one case inside Wine, one through this project's shim. In 46 starts after that there was no trouble (the last 36 with both repairs). These counts are too small to prove anything alone, and the two rounds are not strictly comparable: the second one ran on a busier computer, and its last 36 starts with a build that also wrote a trace. The stalls of daily use looked somewhat different from the ones in the test and could not be reproduced; the repair removes the most likely cause of those as well, but that is not proven. A second place in Wine that takes the two locks in the wrong order is repaired as well. A related circle of three locks remains: a test program got there only when several of its threads opened and closed windows without a pause.
- The third kind, 1 of the 77: the pages were built, but the window never answered. Its cause was found on 24 December and is repaired (see [CHANGES.md](CHANGES.md)).
- The start script notices a stalled start after half a minute to a little over a minute, records where the app's threads stand, and starts again, three starts in all; after the third it tells you to click the icon again. A window that answers is left alone, whatever it shows. `linux/hang-watch.sh`, started by the start script, writes down where the threads wait when the window stops answering later on.
- Once, after a restart that followed a crash, the first songs were skipped without sound. The cause is not known.

## Install

### 1. Get the app

You need the Microsoft Store package of Apple Music, version **1.1792.39941.0** or **1.1792.39942.0** (product ID `9PFHDD62MXS1`). On Windows, the Store downloads it for you; from Linux, a site such as store.rg-adguard.net lists the direct links to Microsoft's servers for that product ID. Take the file named like `AppleInc.AppleMusicWin_1.1792.39941.0_neutral_~_nzyj5cx40ttqa.msixbundle`.

This fork was tested with 39942. Verger targets 39941 and checks the bytes before each in-memory patch; the mouse wheel and closing during playback worked here. Any other version may break both.

### 2. Run the setup

```sh
git clone https://github.com/naholav/verger-patched
cd verger-patched
./setup.sh ~/Downloads/AppleInc.AppleMusicWin_1.1792.39941.0_neutral_~_nzyj5cx40ttqa.msixbundle
```

The script does everything in one go and can be run again safely:

1. installs the build tools and libraries through a dependency-only `verger` metapackage (it asks for `sudo`);
2. downloads Wine 11.18 staging-tkg ([Kron4ek](https://github.com/Kron4ek/Wine-Builds), checksum pinned) into `wine/`;
3. unpacks the app into `app/`;
4. fetches the three Microsoft components described in [`stubs/redist/README.md`](stubs/redist/README.md);
5. creates the Wine prefix, builds the shims and installs WebView2;
6. points you to [Apple's terms](https://www.apple.com/legal/internet-services/itunes/), which the app asks you to accept on first launch (`--accept-eula` records your acceptance instead).

About 2 GB of disk space is needed.

### Your distribution

**Arch Linux and derivatives**: nothing to prepare. `setup.sh` installs the standard `base-devel` metapackage when needed, then builds and installs the dependency-only `verger` metapackage from `packaging/arch/PKGBUILD` with `makepkg` and `pacman`. If you have the `rust` package, accept its replacement by `rustup`.

**Debian, Ubuntu and derivatives**: nothing to prepare. `setup.sh` builds a local `verger` metapackage from `packaging/debian/` and installs it with `apt`. When your release has no `rustup` package, the script installs it from rustup.rs.

**NixOS**: `setup.sh`, `env.sh` and `apple-music.sh` enter the FHS environment from `shell.nix` on their own. Add this to `configuration.nix`, then `sudo nixos-rebuild switch`:

```nix
boot.kernelModules = [ "ntsync" ];
services.udev.extraRules = ''KERNEL=="ntsync", MODE="0666"'';
services.pipewire = { enable = true; pulse.enable = true; };
hardware.graphics.enable = true;
fonts.packages = with pkgs; [ noto-fonts noto-fonts-cjk-sans ];
```

**Other distributions**: install the equivalents of `rustup`, the MinGW-w64 cross compiler for x86_64 (gcc, binutils, winpthreads), Python 3 with fontTools, `nm` (binutils), `unzip`, `7z`, `cabextract`, `curl`, `xz`, `pactl`, `zenity` or `kdialog` (for the question when an old copy hangs), Noto fonts, and Wine's runtime libraries (freetype, fontconfig, gnutls, Vulkan loader, Wayland, xkbcommon, PulseAudio, ALSA, Mesa). Then run `./setup.sh --no-deps <msixbundle>`.

### 3. Set up the desktop part

```sh
linux/install.sh --scale 150     # the scale of your monitor in the desktop settings; leave it out for 100 %, or to keep the scale set before
```

This step turns on Wine's Wayland driver, sets the scale and the window frame, adds a font with the signs of the app's buttons (own drawings), patches three of Wine's files inside this folder (`ntdll.dll`, `rpcrt4.dll` and `winewayland.so`) and adds "Apple Music (Verger)" to your app menu. It needs a C compiler (`gcc`). With two screens of different scale, give the larger one: the app is told the scale of the screen it is on. Run it again after `setup.sh` has fetched a new Wine or after you change the scale. `linux/install.sh --undo` takes it back. It was tested on Ubuntu only.

### Updating

Close the app and stop it completely, get the new version, and run both setup steps again. `git pull` alone changes only the scripts, not the repaired files in `prefix/` and `wine/`.

```sh
linux/start.sh --quit
git pull
./setup.sh               # finished steps are skipped; it needs no package file this time (other distributions: add --no-deps)
linux/install.sh
```

## Usage

Start it from the app menu, or:

```sh
linux/start.sh              # start, or recover a copy that hangs
linux/start.sh --quit       # stop everything
```

`./apple-music.sh` starts the app directly: without the check for an old copy and without the settings and the two libraries that `linux/start.sh` loads, so it can freeze (NVIDIA), be blurry (libwayland older than 1.23), and have the wrong size and pointer on a second screen. It also does not start the app again after a crash, repeat a stalled start or copy logs to `logs/kept/`: only the launcher and `linux/start.sh` do.

## Sound quality

1. **In the app:** Settings > Playback > Lossless audio on, Streaming "Hi-Res Lossless (ALAC up to 24-bit/192 kHz)".
2. **Connection:** the app fetches a lossy version when the connection is slow at that moment. One song from a lossless album played as a lossy stereo mix of its Dolby version here; an hour later the same song played lossless (24-bit/88.2 kHz). The quality display below shows which one you get. Dolby Atmos made no difference in this test: the song played lossless with "Automatic", "Always On" and "Off".
3. **PipeWire:** by default it runs at 48 kHz, and Hi-Res songs are reduced to that. For a DAC that takes 192 kHz, write this to `~/.config/pipewire/pipewire.conf.d/10-hifi-rates.conf`:

   ```
   context.properties = {
       default.clock.rate          = 192000
       default.clock.allowed-rates = [ 192000 ]
   }
   ```

   Then run `systemctl --user restart pipewire pipewire-pulse wireplumber`. All programs then play at 192 kHz. Delete the file to go back.

4. **Level:** "Sound Check" (Settings > Playback) and a volume below 100 % in the app multiply every sample. Songs then sound the same apart from the level, but are not bit-identical. On the other hand a very loud 44.1 kHz song can go over full scale when it is converted to 192 kHz (0.7 dB in a test signal made like a loud master). What is above full scale is cut off unless something after it lowers the level; that last step was not measured. A slightly lower level in the app avoids it.
5. **Gaps:** when the computer is so busy that the sound runs dry, Wine writes a line with "Underflow" to the log. `grep -c Underflow logs/last-run.log` counts them. If you have gaps, start the app with `PULSE_LATENCY_MSEC=100`: the buffer grows from 25 to 70 ms. Lyrics and video then run about 45 ms further ahead of the sound.

Measured here:

| What | Result |
| --- | --- |
| Hi-Res song ("Hotel California") | the app fetched 24-bit/192 kHz ALAC; its spectrum has no cut at 22 or 24 kHz |
| 44.1 kHz song sent at 192 kHz | 0.5 dB down at 19 kHz (2.6 dB before), 8 dB at 20 kHz (7 dB before); unwanted images at about -149 dB for a 1 kHz tone (-103 dB before) and about -98 dB for a 19 kHz tone (the same before) |
| 192 kHz song with the sound server at 192 kHz, in Apple's player library outside the app | identical, sample by sample, up to the sound server |
| From the app's output to the DAC, nothing else playing | identical, sample by sample |

### Quality display

While music plays, the top bar shows what the app is decoding: `ALAC 24/88.2` for a lossless stream, `AAC 256` with a warning sign for a lossy one. After 10 seconds of lossy playback you get one notification; the next one comes only after something lossless has played. It needs GNOME with the AppIndicator extension (Ubuntu has it) and the Python GObject module that `setup.sh` installs. On KDE, which was not tried, expect the symbol with the format in its tooltip. To switch it off, set `VERGER_QUALITY=0` in the environment.

The app starts the first song in AAC and changes to lossless after 2 to 5 seconds, because it does not know yet how fast the connection is. This fork remembers how fast the last larger download was. If that was within seven days and at least ten times as fast as the best lossless stream needs, the first song starts lossless (tested with the app's player library, not yet in the app). After a change of song the display can show the old format for up to 3 seconds. Radio is always AAC; it shows no warning.

Logs go to `logs/` and include account traces: read them before sharing. They grow by about 10 MB per hour of playing; only the last two starts are kept. The log of a start that crashed, stalled, or was replaced because its window was frozen is copied to `logs/kept/` (the newest ten stay), for a stall or a freeze with a list of where every thread stood: that is what to attach to a report, after you have read it. When the window stops answering while the app runs, `linux/hang-watch.sh` (started by `linux/start.sh`; it only looks, every 10 seconds) writes such a list to `logs/kept/*-hung.stacks.txt`, and the log of that run next to it after the app has ended; its notes are in `logs/hang-watch.txt`. `./record-audio.sh` saves what the app plays as FLAC in `recordings/`, to check the quality in a spectrum analyzer such as Spek.

To uninstall, run `linux/install.sh --undo` (it removes the launcher), then delete the folder. The system packages that only Verger needed go with `sudo apt autoremove --purge verger` or `sudo pacman -Rs verger`. Everything else, including your Apple session, lives inside it. If you changed PipeWire, delete that file too.

## Troubleshooting

| Symptom | Fix |
| --- | --- |
| The window stays frozen | start it again and choose "Restart", or use "Force quit" in the launcher's menu |
| Nothing appears after a start | wait: a stalled start is stopped and repeated by itself, three starts in all, which can take about four minutes. After that, click the icon again and choose "Restart", or use "Force quit" and start again |
| Blurry picture, or everything too small or too big | close the app and run `linux/install.sh --scale PERCENT` with the scale of your monitor |
| A song does not show the Lossless sign | see [Sound quality](#sound-quality), point 2 |
| No sound | check that PipeWire or PulseAudio runs (`pactl info`) |
| Asian titles show as boxes | install the Noto CJK fonts |
| `setup.sh` stops on a checksum error | delete `.setup-downloads/` and run it again |
| The window that requests an SMS code stays blank | Two things are needed. Keep `msedgewebview2.exe` at Windows 7 (set by `stubs/amshim.reg`); without it WebView2's GPU process aborts on either driver. And WebView2 draws its page in a child window owned by another process, which Wine's Wayland driver cannot paint ([Wine bug 35456](https://bugs.winehq.org/show_bug.cgi?id=35456)); the X11 driver can. So, with the app closed, switch to X11 with `./env.sh wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d x11 /f`, start the app and sign in, then close it and switch back with `./env.sh wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /t REG_SZ /d wayland,x11 /f`. The session is kept |

Lines such as `err:combase:RoGetActivationFactory Failed to find library` or `Wayland compositor doesn't support` are normal Wine noise.

## How it works

Wine lacks parts of WinRT, WinUI 3 and DirectComposition that the app needs. `stubs/amshim` (Rust) provides them, `stubs/pkgshim.c` patches imports Wine gets wrong (listed in `stubs/missing.h`), and `stubs/gen.py` generates empty versions of the WinRT classes the app opens without using. The in-memory patches target the DLLs of version 1.1792.39941.0 and check the bytes before writing.

For development: `stubs/build.sh` rebuilds and reinstalls the shims, `cd stubs/amshim && cargo test --lib --target x86_64-unknown-linux-gnu` runs the tests, and `AMSHIM_TRACE=1` enables detailed traces.

The changes of this fork were written with the help of an AI assistant (Claude) and tested as described under [Status](#status).

## License

[PolyForm Noncommercial 1.0.0](LICENSE): use, modify and share it freely, except for commercial purposes. One file is different: `linux/winefix/rpcfix.c` follows a file of Wine closely and is under the [LGPL 2.1 or later](linux/winefix/COPYING.LIB), as Wine is. Apple Music and Apple are trademarks of Apple Inc.; Windows and WinUI are trademarks of Microsoft.
