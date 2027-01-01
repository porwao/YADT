# YADT – Yet Another Dumper Tool

A dumper for the Nintendo Switch 2, as homebrew for [kaiHEN](https://github.com/ouncebrew/kaihen) and OkaiHEN: games, updates, DLC, firmware, NAND, saves and more, to the SD card, over USB, or over WiFi and LAN.

> **This is a prototype.** On a console, the interface, the file browser, "System data, decrypted" and "System save data" are known to work so far, and an NSD of Celeste came out the same as nsd-dump's. Not yet tried on one: reading games other than the running one and the NAND as files (new in 0.5.0), the data of system programs, the system sounds, and dumps as TAR (new in 0.6.0), the code signatures in an NSD (new in 0.6.1), the [viewer for textures and sounds](#looking-into-files) (new in 0.7.0), and [downloads](#downloads) (new in 0.8.0). Saves that the system is using at that moment (2002-0007) are left out; "Play history" and "Error reports" ask the system for what is in two of them. The network, the downloads, the USB protocol, `yadt.py`, YOLO Dump and the interface are tested on a PC, with a made-up console behind them. If something fails, the message on the screen and `sdmc:/yadt/yadt.log` say what. Every start of YADT begins a new log, so copy it before.

> **Do not use version 0.1.0.** Saving or sharing the firmware with it can take all connections of the system's content service. The HOME Menu then waits for ever, and only a restart helps. Since 0.2.0, YADT shares one connection for each storage.

Only dump what you own, and do not share it.

## What it can dump

| | What | Notes |
|---|---|---|
| **Games** | Switch 1 and Switch 2, digital and cartridge: exefs, romfs, NACP, icons, logo, manual | Decrypted, as folders, as TAR, or with `romfs.bin` |
| | Base game, with or without the update, with or without DLC | You choose which program of a collection or a Switch 2 Edition |
| | NSD: the whole game in one compressed file | [Always complete](#nsd), by Ben216k |
| | Single files or folders of a game | "Look into the game" [shows what is inside](#looking-into-files). Goes to `sdmc:/yadt/Files` |
| | NUP | [Not recommended](#nup) |
| **Encrypted** | The installed update as NSP | The console's own system hands it out, as in ShareBridge |
| | Game, update and DLC as NSP or NCA | Experimental: whether a Switch 2 allows this is unknown |
| **Firmware** | All NCAs of the installed firmware, each checked against its ID | |
| | System data and system programs, decrypted | Of a program both its files (exefs) and its data (romfs) |
| | The system's sounds as WAV | [HOME Menu, settings, keyboard and the other apps](#system-sounds) |
| | Single files or folders | "Look into the firmware" |
| **NAND, raw** | Boot partitions, user data, and every other partition that can be read | Read-only, after cheeky-nands |
| **NAND, decrypted** | The partitions as files: system, user, calibration, safe mode, all or one | Read-only. Which ones open is [up to the console](#nand-as-files) |
| | Single files or folders of the NAND | "Look into the NAND" is a browser like the one for games |
| **Extras** | Saves, system saves, album, cartridge parts, icons, list of games, play time, play history, error reports, user pictures, fonts, console report | Reading the parts of a cartridge switches it to raw reading. If a game on it does not start afterwards, take it out and put it in again |
| **[YOLO Dump](#yolo-dump)** | All of the above at once | Shows its size first. Cannot be stopped |

And it can **install a saved update** again. The console's own system does that, for that one game, after you confirm it.

It also [downloads files](#downloads) from links to the SD card, and keeps links as bookmarks.

## What it never does

- It does not change a game's files. The viewer shows them, and has no way to edit anything.
- YADT does not write to the NAND, to the console's database of titles, or to any game. An update that you install yourself is the only change, and the system makes it.
- It has no keys inside.
- It contacts nothing on the internet by itself. Only a download that you start does, and only the servers that its link leads to, plus your network's name server.
- It dumps only what you pick.

## Installing

Copy `yadt.nro` to `sdmc:/switch/` and start it from the homebrew menu.

YADT reads every game, whichever one kaiHEN was started through. The one exception is the **data (romfs) of an update**: the console puts it together with the game's only while that game runs. For another game, YADT saves the whole base game in `game`, and the update's program files, icons and logo next to it in `game_update`. To get the updated data as well, start kaiHEN through that very game, and YADT from there.

The buttons and the touchscreen both work.

## Getting the dumps

**SD card.** Everything goes to `sdmc:/yadt`. Every dump has the SHA-256 of its files. On FAT32 cards, files over 4 GiB are split; `python3 yadt.py join <folder>` puts them together.

An SD card takes long for thousands of small files. **"Folders as TAR"** in the settings packs the firmware, extras, NAND files and every part of a YOLO Dump into one TAR each. "Save all of it in one TAR file" does that for the whole firmware right away. A file that cannot be read has zeros in its place there, and `<name>.tar.PROBLEMS.txt` names it. Every common program for archives unpacks a TAR; if it is in pieces, join them first.

**USB.** Connect the console to the PC. It shows up like a phone (MTP) on Windows, macOS (with an MTP program) and Linux.

**WiFi and LAN.** The console shows an address for the browser and for FTP, and a code. Without the code nobody gets in. Turn it off in the settings only in your own network.

**`yadt.py`** needs Python 3.8 and nothing else. It goes on where it stopped when the connection breaks.

```
python3 yadt.py 192.168.1.20 --code 123456 list Games
python3 yadt.py 192.168.1.20 --code 123456 get "Games/My Game [...]" dumps
python3 yadt.py 192.168.1.20 --code 123456 nand backup
python3 yadt.py 192.168.1.20 --code 123456 yolo dumps
python3 yadt.py 192.168.1.20 --code 123456 update 0400123412340000 dumps
python3 yadt.py 192.168.1.20 --code 123456 install "My Game [...][v65536].nsp"
python3 yadt.py check dumps
```

`nand` compares the copy with the console afterwards. The scripts of cheeky-nands work as well, but know no code, so they need it turned off.

## Downloads

The tab "Downloads, updates" saves files from the internet straight to the SD card, in `sdmc:/yadt/Downloads`.

- **Download a link:** type it with the buttons or the touchscreen. It stays in the keyboard until you close YADT, so a typing mistake is quickly fixed.
- **Bookmarks** keep the links that you need again. A downloads one. X changes its link or its name, or deletes it.
- **On a phone or PC:** YADT shows an address and a code. Open it in a browser in the same network to paste links, and to change all bookmarks at once. This page is only there while the console shows its address.
- On a PC, `sdmc:/yadt/bookmarks.txt` can be edited with any text editor: one bookmark in each line, the link first, then a space and a name.

For homebrew on GitHub, a link like `https://github.com/<owner>/<project>/releases/latest/download/<file>` always leads to the newest version, as long as the file keeps its name.

What to know about it:

- **It needs the link of the file itself.** YADT is no browser: it cannot log in, click buttons or run scripts. If a link leads to a web page, it says so and saves nothing. Links that a site makes for one visitor often stop working after a while.
- **Being online is up to you.** YADT does not contact Nintendo, but a console with internet does so by itself. If yours is offline for a reason, leave it that way: a PC in the same network can hand out files without any internet, for example with `python3 -m http.server`, and then the link is `http://<address of the PC>:8000/<file>`.
- If the connection breaks, YADT goes on where it stopped when the server allows it. If you stop a download, nothing of it is left. A file that is there already is never overwritten: the new one gets a number.
- Encrypted links (`https`) are checked against the same list of authorities that Firefox uses. If the console's clock is wrong, that check fails. Plain `http` works too, and YADT tells you when a part of the way was not encrypted.
- It shows the SHA-256 at the end, to compare it with the one on the site. YADT only saves files. It neither opens nor installs them, and cannot tell whether they are safe.
- On FAT32 cards, files over 4 GiB are split; `python3 yadt.py join <folder>` puts them together.

## YOLO Dump

One button that tries to dump absolutely everything that YADT can dump, to the PC or to the SD card. Its tab calculates how large that would be, and compares it with the free space on the SD card, before you start anything. YADT asks several times before it begins.

**It can fail at any point, and it can take many hours.** Before you start:

- Plug the console into the wall, and set Auto-Sleep to "Never" in the System Settings under Sleep Mode.
- Do not touch the console while it runs: not the cable, the SD card, a cartridge or the POWER button.
- **There is no way to stop it, and the HOME button does nothing until it is over.** The only exception: if nothing at all has moved for five minutes, the HOME button works again, so that a hanging YADT can be closed without shutting the console down.

A part that cannot be read or does not fit is left out, and the next one follows. Small parts come first and the large NAND partitions last. `YOLO report.txt` says what became of each part. If you start it again, YADT can go on with what is missing.

- **PC:** copy the folder "YOLO Dump" over USB, or use `python3 yadt.py <address> --code <code> yolo dumps`. The command fetches everything by itself, warns when the PC has too little space, and goes on after a break. The console is locked from the first byte until the PC has everything, or has asked for nothing for two minutes.
- **SD card:** goes to `sdmc:/yadt/YOLO Dump`. YADT warns when the space is not enough. On FAT32, files over 4 GiB are split.

Games come decrypted and encrypted, and the one that YADT was started through once more without its update. The same data in other packings (NUP, `romfs.bin`) is left out. The size is an estimate: how large a game is decrypted shows only while dumping it.

## Looking into files

"Look into the game", "Look into the firmware" and "Look into the NAND" show what is inside, folder by folder, on the console itself. A opens a folder or a file, and X saves it to the SD card. YADT knows a file by its content, not by its name, and can show:

- **Textures**, in BNTX files and inside models, effects and fonts (BFRES and others). L and R go to the next one, ZL and ZR or two fingers zoom, the sticks or one finger move, and Y shows the colors without transparency or one by one. X saves a PNG, and "Save all of them as PNG" every texture of a file.
- **Pictures**: PNG, JPEG, BMP and GIF.
- **Sounds**: WAV, BFWAV, BWAV and BFSTM. Left and right jump five seconds, L and R play the next one. X saves a WAV.
- **Archives** open like folders: SARC (also SZS, ARC and PACK), sound archives, and everything packed with Yaz0 or Zstandard, also with the dictionaries of newer Zelda games.

What to know about it:

- **New and not tried with a real game yet.** The textures of Switch 1 games are in an order that is well known. The one of Switch 2 games is after what Mesa knows about newer graphics chips, and was only tested with textures made for that. If a texture looks scrambled, please open an issue with the name of the game and the file, and with `sdmc:/yadt/yadt.log`, but without the file itself: it belongs to the game's makers.
- It shows **no models yet**, only their textures. Those are next, then animations and texts.
- It knows the formats of Nintendo's own games. Most other games are made with Unity, Unreal or an engine of their own, which pack their files in other ways. Those can be saved, but not shown.
- Textures with more than 4096 pixels on a side look a little coarser on the screen. Saved, they have all of their pixels.

## System sounds

YADT looks through the data of all programs and data titles of the firmware, and saves every sound that it finds as a WAV file, in a folder for each app. Next to them, in `Original files`, are the unchanged archives. `Overview.txt` lists what was found where, and in which format.

- It reads BFSAR, BFWAR, BFGRP, BARS, BFWAV, BWAV and BFSTM, also inside SARC, Zstandard and Yaz0. The sounds keep the names that the archive has for them. Those without one get a number.
- It takes the plain recording. What the system changes while playing, such as pitch, volume or an order of notes, is only in the original.
- Sounds in a codec that YADT does not know, such as Opus, are saved as they are. [vgmstream](https://github.com/vgmstream/vgmstream) plays most of them.
- Which formats the apps of a Switch 2 use was not known when this was written. If something is missing, please open an issue with your `Overview.txt`, but without the sounds: they belong to Nintendo.

## NSD

[NSD](https://github.com/Ben216k/NSD) is a new format by Ben216k that keeps a whole game in one compressed file: every program, icon and manual of the base game, its update and its DLC, each exactly as it was. An update is stored as the difference to the game, so it takes little room, and there are hashes to tell a good dump from a bad one. YADT writes it with that project's own library, so the same game gives the same file in every tool.

- **It is always complete.** If one thing cannot be read, there is no file, and YADT says why. So a game with an update needs kaiHEN started through that game. For the game without its update, any start will do.
- It has the signature of each program's code, as NSD 1.1.0 and newer do. Nothing needs it to read a game, but without it, a tool that installs games has to take the signature of another one. Files from YADT 0.5.0 and 0.6.0 are valid but do not have it. Dump the game again, or add it with NSD's `nsd-sigs` and `nsdtool legacy add-sig`.
- Mods must not be active. YADT refuses, and names them.
- It has to be made on the SD card. After that, the PC gets it under "Connections" as well.
- The format is young, so few tools read it yet. Its `nsdtool` unpacks it on a PC.

## NAND as files

The console encrypts most partitions of its storage, and does not give out raw decrypted copies of them. It does open some of them as files, which it decrypts by itself. On a real Switch 2, [All That Is Kept There](https://github.com/CriticalThinkingHorizon/AllThatIsKeptThereNX2) has read the system partition and the calibration files that way. For the user and safe mode partitions, nobody has written down yet whether it works. YADT tries, and says so if the console refuses.

Files that the console is using at that moment, such as open system saves, stay locked and are left out. Games and firmware in there are NCAs with an encryption of their own; to read those, dump the game or the firmware instead.

## NAND dumps are personal

Raw or as files, they have your console's own keys, its calibration data and your personal data. Never upload one, not even to get help. YADT cannot write a dump back.

## NUP

NUP is a file format made with the help of AI that is mostly used by pirates, and it is **not recommended**. It compresses badly: most game data is compressed already, so a NUP often saves next to no space. The option is only here for completeness. Choose folders or TAR to keep your games.

## Known limits

- Nobody has found a way to read the data of an update while another game runs, KaiDump and nsd-dump included. See "Installing".
- NUP files have not been compared with another NUP reader yet.
- Mods in kaiHEN's `contents` folder can end up in a dump. YADT warns you before. The modules that kaiHEN and its plugins add to a game's program files (`subsdk`) are left out.
- **Updates of Switch 1 games cannot be read decrypted**, as KaiDump found out: the console joins them with the game only while it runs, and kaiHEN runs in Switch 2 games only. The same goes for the Switch 1 version of a Switch 2 Edition. Turn "With update" off to dump the base game. The update itself can still be saved as an encrypted NSP.
- Games that keep all their data in the update cannot be dumped while the update cannot be read.
- Updates of DLC are only in an NSD.
- Of a downloaded game, the console can delete the files that its update replaces. Then the base game alone cannot be dumped any more, and YADT says so.
- Save an update before the console offers a newer one: only the installed one can be had.

## Building

The app needs devkitA64, libounce and the Switch 2 graphics libraries. `ci/install-ounce.sh` installs them in the container `devkitpro/devkita64:20260219`; see `.github/workflows/build.yml`.

```
git clone --recursive https://github.com/porwao/YADT
make -j4
make -C tests pc progress yolo records browse nsd added sounds pictures download
```

The tests need zlib, OpenSSL and Mbed TLS (`zlib1g-dev libssl-dev libmbedtls-dev`).

`source/core` does not depend on the console, `source/console` asks it for data, `source/usb` drives its USB port, `source/ui` is the interface.

## Thanks to

- [borealis](https://github.com/HamletDuFromage/borealis) and the Locale Switcher by HamletDuFromage, for the interface (GPL-3.0)
- cheeky-nands by ave, for the NAND (MIT)
- ShareBridge by Cristonimus, for updates (MIT)
- OunceMTP, for USB (ISC)
- [NSD](https://github.com/Ben216k/NSD) by Ben216k, for the format, its library, and what nsd-dump knows about opening a game's files (MIT)
- nup by a55uka, for the NUP format (MIT)
- [tegra_slopemu](https://github.com/Malev0/tegra_slopemu) and Ozone by Malev0, for what they found out about the Switch 2's system services, such as its new cartridge commands, and to Malev0 for the list of the system's apps that have sounds
- [ns2-fwftp](https://github.com/onijuiku-rgb/NS2-FWFTP) by onijuiku, for showing how the data of system programs opens on 23.0.1 (MIT)
- Kinnay's [descriptions of Nintendo's file formats](https://github.com/Kinnay/Nintendo-File-Formats/wiki), [vgmstream](https://github.com/vgmstream/vgmstream) and [libpulsar](https://github.com/p-sam/switch-libpulsar) by p-sam, for what is known about the sound formats
- [Switch Toolbox](https://github.com/KillzXGaming/Switch-Toolbox) and [BntxLibrary](https://github.com/KillzXGaming/BntxLibrary) by KillzXGaming, [BNTX Extractor](https://github.com/aboood40091/BNTX-Extractor) by AboodXD, [tegra_swizzle](https://github.com/ScanMountGoat/tegra_swizzle) by ScanMountGoat and [Mesa](https://mesa3d.org), for what is known about the textures of the Switch and the Switch 2
- [bcdec](https://github.com/iOrange/bcdec) by Sergii Kudlai (MIT), android_astc_decomp from [Basis Universal](https://github.com/BinomialLLC/basis_universal) (Apache-2.0) and [stb_image](https://github.com/nothings/stb) by Sean Barrett (MIT), which unpack textures and pictures
- [Mbed TLS](https://github.com/Mbed-TLS/mbedtls) for encrypted downloads (used under the GPL), and Mozilla for its list of certificate authorities (MPL-2.0)
- [All That Is Kept There](https://github.com/CriticalThinkingHorizon/AllThatIsKeptThereNX2) by Critical Thinking Horizon, for finding out how a Switch 2 gives out its error reports and play history, and the system partition. A good choice to look at them on the console itself.
- KaiDump, for showing the ways to a game's files. YADT's code is written anew.

Their licences are in `licenses/` and `lib/`. YADT is under the [GPL-3.0](LICENSE).
