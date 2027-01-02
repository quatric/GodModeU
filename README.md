# GodModeU

A text-mode file manager for the **Wii U**, in the style of [GodMode9](https://github.com/d0k3/GodMode9). It is a native
Cafe OS homebrew app and a port of [GodModeWii](https://github.com/quatric/GodModeWii). You get a text grid on the TV, a
cursor and a lot of power: copy, cut, paste and delete files between every drive the Wii U can mount, see how full each
one is, and (only if you really mean it) change the protected storage.

By quatric & cmyksoda.

> [!CAUTION]
> **GodModeU can permanently brick your console.** Writing, deleting or renaming files on the internal storage (MLC),
> the Wii U NAND (SLC) or the vWii NAND can leave it unbootable.
>
> * Protected drives are **locked by default**. Copying *from* them is always safe.
> * The first time you try to change one (delete, paste, cut, rename, new folder...) you get a warning and have to enter
>   the **Konami code** (Up, Up, Down, Down, Left, Right, Left, Right, B, A). Each protected drive asks for its own code
>   and stays unlocked until you exit or lock it again from the HOME menu.
> * **Make a full NAND / MLC backup first** and keep a copy off the console. See [NAND backup](#nand-backup).
> * There is no warranty. What you do with it is your responsibility. If you don't know what a file does, leave it
>   alone.

## Install

* **Aroma:** copy `GodModeU.wuhb` to `sd:/wiiu/apps/`.
* **Homebrew Launcher:** copy the `GodModeU` folder from the release zip (`GodModeU.rpx`, `meta.xml`, `icon.png`) to
  `sd:/wiiu/apps/GodModeU/`.

You need Aroma for USB drives the Wii U didn't format and for both NANDs, because they are reached through Aroma's
Mocha.

Settings, themes, drawings and memos are kept in `sd:/wiiu/apps/GodModeU/`.

## Status

It has been tested on a real Wii U with Aroma: SD, WFS, FAT32, NTFS and ext4 USB drives, MLC and both NANDs, copying,
the GamePad, a Wii Remote, the FTP server, Export Miis and Save Wii U keys. What hasn't been tried on a console yet is
listed in [Not yet tested](#not-yet-tested). Reports from real hardware are very welcome.

## Drives

| Drive | Path | Notes |
| --- | --- | --- |
| SD card | `sd:/` | FAT32 read / write, through the system. exFAT / NTFS (read / write) and ext2 / ext3 / ext4 (read-only) cards are mounted by GodModeU itself; Aroma only starts from a FAT32 card, so swap the card while GodModeU runs and pick *Remount*. |
| USB drives | `usb1:/` to `usb8:/` | Wii U (WFS) drives, FAT32 / exFAT / NTFS (read / write) and ext2 / ext3 / ext4 (read-only). More partitions take the next free `usbN:`. |
| USB CD Drive | the first free `usbN:/` | An audio CD in a USB CD / DVD drive, its tracks as `.wav` files named after the songs. Read-only. |
| vWii NAND | `nand:/` | Wii Menu, IOS, Wii channels and saves. Protected. Needs Aroma. |
| Wii U NAND (SLC) | `slc:/` | The Wii U's own system NAND. Protected, with an extra red warning, because a mistake can stop the console booting at all. Needs Aroma. |
| Wii U storage (MLC) | `mlc:/` | The internal storage. Protected. |

FAT32 has the usual 4 GiB file limit; exFAT and NTFS don't. An NTFS drive that Windows didn't shut down cleanly is left
alone. Remount drives from the HOME menu after plugging one in or out. A card or drive GodModeU mounted itself that
is swapped for another without remounting is left alone (reads and writes are refused) until you remount. USB drives
hidden from the Wii U with uStealth (FAT32, exFAT, NTFS and ext) are mounted too, and stay hidden.

## Controls

| Button | In the file browser |
| --- | --- |
| **+** | Copy the marked items (or the one under the cursor) |
| **-** | Cut the marked items |
| **A** | Open a folder, archive or file. Paste on the green `Paste` row. |
| **B** | Go up one folder (back to the drive list at the top) |
| D-Pad Left / Right | Page up / down |
| D-Pad Up / Down | Move (hold to scroll) |
| **HOME** | HOME menu (HOME or B closes it) |
| Touch screen | Tap to point (a tap is **A**) |
| **X** (Wii Remote **2**) | Actions menu |
| **Y** (Wii Remote **1**) | Mark / unmark the item and move down. Clears the clipboard on the `Paste` row. |
| **Y** + **X** together (Wii Remote **1** + **2**) | Screenshot, saved as `GodModeU/screenshots/shot_NNN.png` |

Every controller [libwiiuinput](https://github.com/quatric/libwiiuinput) reads works, with its buttons mapped to the Wii
Remote's: GamePad, Wii Remotes (with Nunchuk or Classic Controller), Pro Controllers, the GameCube adapter, USB game
controllers, keyboards and mice. They can be plugged in at any time.

### Write permission levels

Like GodMode9, the tag at the right of the top bar says what GodModeU is allowed to change. Only the tag takes the
colour; the bar keeps your theme's.

| Tag | Colour | Means |
| --- | --- | --- |
| `SAFE` | Green | Only the SD card and USB drives can be written |
| `UNLOCKED` | Yellow | A protected drive (MLC, the vWii NAND...) was unlocked with the code and can be changed |
| `CONSOLE DATA` | Magenta | Unlocked, and you're in console-unique data (the SLC, the SEEPROM, the keys, the vWii NAND's `/sys`) |
| `FORCED` | Red | Risky Mode was forced on at start-up: nothing asks first |

## Features

### Files and drives

* SD card, USB drives, the Wii U storage (MLC), the vWii NAND and the Wii U NAND in one text interface, with free space
  and a usage bar for each drive
* Widescreen: the whole 16:9 screen on the TV and the GamePad, with room for long file names
* WFS (Wii U), FAT32, exFAT and NTFS USB drives read / write; ext2, ext3 and ext4 read-only
* Copy, cut, paste and delete with progress (**hold B to cancel**)
* Multi-select, select all, deselect all and invert selection
* Rename, new folder, new file, info, folder size and disk usage
* Text and hex viewers, and in-place text and hex editors
* **Find files** (Actions): every name under the folder that has the text in it, any case, with `*` and `?` as wildcards
* Zip files and folders from the Actions menu (onto the SD card or USB drive they're on, else the SD card)
* Hex compare against the copied file (the differing bytes in red), replace a file with the copied one, or inject it at
  an offset
* Title info for Wii U and Wii TMDs and tickets, WADs and NAND titles: title ID, version, region, contents and
  signatures
* Development console (RVT) WADs and discs open with the dev common key
* ISO 9660 and Joliet data discs and `.iso` files, and UDF discs (DVD-Video, UDF bridge discs), open as folders, read-only
* WBFS drives and images open as folders of games, and a USB drive that isn't FAT can be formatted as FAT32 from the
  HOME menu
* Protected drives locked behind a Konami code, each with its own code
* A brick guard: what would stop the Wii U or vWii from starting (IOSU, system.xml, the Wii U Menu and the other system
  titles, the title the Wii U boots, the Wii Menu and its IOS) is refused even with the code or in Risky Mode
* **Forced risky mode:** enter the Konami code on the logo screen at start-up to switch "dangerous permissions always
  on" on or off. It is saved as `sd:/wiiu/apps/GodModeU/force.cfg`.

### Viewing and playing

The viewer is chosen from what is inside the file, not its name. Everything GodModeWii opens opens here too: archives,
disc images and disk partitions, WADs, images, audio, MIDI, video, text, PDF, EPUB and Miis. On top of that, the Wii U
formats (more in [docs/FORMATS.md](docs/FORMATS.md)):

*Archives* (open like folders)

| Format | What you see |
| --- | --- |
| BARS | Each asset's FWAV / FSTP |
| BFSAR | Every internal file, a *Sequences* folder that plays, and an *External* folder for streams beside it |
| BFWAR | Its waves |
| NUS3AUDIO | Its tracks |
| SARC (`.sarc`, `.pack`, `.szs`) | Its files. `.szs` is unpacked from Yaz0 first |

*Images*

| Format | What you see |
| --- | --- |
| BFFNT | The glyph sheets |
| BFLIM | The image |
| BFRES | Its textures |
| DDS | The image |
| GTX | Every texture |
| NUT | Smash Bros. for Wii U textures |
| Retro Studios TXTR | Donkey Kong Country: Tropical Freeze textures |

*3D models and layouts*

| Format | What you see |
| --- | --- |
| BFLAN | Animations, played on their layout |
| BFLYT | The layout drawn in software |
| BFRES (v3 / v4) | Every model, drawn in software, with skinning and skeletal animations |

*Audio*

| Format | What you hear |
| --- | --- |
| BFSEQ | Sequences from a BFSAR |
| BFSTM | Streams |
| BFWAV | Waves |
| BTSND | The boot sound |
| IDSP | NUS3AUDIO's DSP-ADPCM tracks |

*Text views*

| Format | What you see |
| --- | --- |
| AAMP | Parameters, lists and objects |
| BFLAN | What each pane and material animates |
| BFLYT | Textures, fonts, materials and the pane tree |
| BFSEQ | Its labels |
| BGLPBD | Light probes |
| BYAML / BYML | A YAML-style tree |
| XMB | Elements and attributes |

* **Mail:** a MIME message (Wii Message Board mail, an `.eml` / `.msg`, or any file that starts with mail headers) opens
  in the text viewer as its From / To / Date / Subject and its decoded text (base64 or quoted-printable; UTF-8, UTF-16
  or Latin-1; HTML without its tags), with its attachments listed.
* **Visualizers:** Up / Down in the audio player switches between a spectrum, an oscilloscope, a scrolling spectrogram,
  a stereo goniometer with level meters and MilkDrop, drawn from whatever is playing. MilkDrop plays
  [projectM](https://github.com/projectM-visualizer/projectm) presets: the 547 that WiiJukebox ships are built in,
  and any `.milk` files you copy to `sd:/wiiu/apps/GodModeU/presets/` are added to them. It starts on a random one,
  moves on every 30 seconds, and **2** skips to the next. projectM is drawn on the CPU, on a core of its own (`libpmsoft/`).

### Audio CDs

Cafe OS doesn't handle USB CD / DVD drives, so GodModeU drives one itself, over the USB host, the same way the CD player
in [vibribbon-wii](https://github.com/quatric/vibribbon-wii) does on a Wii. An audio CD shows up as the *USB CD Drive*,
with its tracks as `.wav` files named after the songs, such as `03 Nicotine.wav`. The names come from MusicBrainz,
looked up the first time you open the disc, and are kept in `sd:/wiiu/apps/GodModeU/cdnames/` so each disc is looked up
only once. The disc's CD-TEXT fills in anything MusicBrainz doesn't have.

Playing a track plays the disc from there:

* **-** / **+**: previous / next track. **-** in a track's first 3 seconds goes to the track before it; after that it
  restarts the track.
* Left / Right: rewind / fast-forward.
* **1** (**Y**): repeat off / all / one.
* **2** (**X**): shuffle.
* Up / Down: the visualizer, in place of the track list.

Copying a track to the SD card rips it, with its tags. A frame the drive can't read plays as silence. Tools has *Look up
an audio CD's names on MusicBrainz again* (if no drive is found, it says why) and *Eject the disc in a USB CD / DVD
drive*. Plug the drive in, then *Remount drives*. A bus-powered drive may need a Y cable into two ports.

### Installing and backing up

* Install Wii U titles from WUP folders and WUD / WUX disc images. See [Installing Wii U
  titles](#installing-wii-u-titles).
* **Wii U game discs**: the disc in the console's drive shows up as *Wii U Disc* (`disc:/`) to browse and copy from,
  and *Dump the Wii U disc* writes it out as wudump does. See [Wii U game discs](#wii-u-game-discs).
* Back up installed titles as WADs, the way YABDM does
* **Split a DLC WAD** into small WADs the way [dlc-wad-splitter](https://github.com/DarkMatterCore/dlc-wad-splitter)
  does (Actions on a DLC `.wad`, or mark several). Each one holds the TMD as it is (still signed), content 0 and the
  next 1, 5, 10, 20 or 50 contents, named `<title id>_split_<n>.wad`, in `GodModeU/wad-split/` on the SD card or a USB
  drive. They install on the vWii with GodModeWii or any WAD manager.
* Export all vWii saves
* **Export Wii U Miis** (HOME menu): pick Miis by name and save them as `<Name>.ffsd` in `/savemiis/` on the SD card or
  a USB drive. The Mii database is only read.
* **Save Wii U keys for GodModeWii** (HOME menu): writes this console's two WFS keys to `sd:/wfs/` so GodModeWii can
  read the Wii U drive from vWii. They are unique to your console, so keep them private.
* NAND / MLC backup instructions in the HOME menu. See [NAND backup](#nand-backup).

### Network

* **FTP server**, read / write or read-only, and an FTP install server that unpacks `.zip`,
  `.7z` and `.rar` uploads. See [FTP server](#ftp-server).
* **Wiiload:** `.rpx` / `.wuhb` homebrew sent over the network is installed to `wiiu/apps/` on the SD card or a USB
  drive. See [Installing with Wiiload](#installing-with-wiiload).

### Input

* GamePad buttons and touch screen
* Wii Remotes with a Nunchuk or Classic Controller
* Wii U Pro Controllers and the GameCube adapter
* USB game controllers, keyboards, mice and pen tablets
* **Typing names** uses the Wii U's own on-screen keyboard on the GamePad. If it can't start, GodModeWii's character
  roller is used. A Pro or Classic Controller's right stick moves the text cursor, as the GamePad's does.
* **Aroma's plugin menu** opens over the app with its usual combo (L + Down + Minus).

### Launching

* **Launch** (HOME > *Launch...*): the Wii U Homebrew Launcher (when it is on the SD card), and on the vWii the Wii Menu
  (Priiloader runs first when it is installed), the Homebrew Channel and a GodModeWii channel (one whose banner is named
  GodModeWii). Each starts straight through CMPT or, for the channels, through
  [hbl2hbc](https://github.com/FIX94/hbl2hbc) (FIX94) when a `.wuhb` / `.rpx` build of it is in `wiiu/apps/`, which
  skips Nintendo's screen and controller prompts. GodModeU writes `sd:/hbl2hbc.txt` for that launch and puts your own
  back the next time it starts. Aroma's plugin menu is there too. Wii U programs start through Aroma's RPXLoader.
* **Favorite apps:** Actions on a `.wuhb` / `.rpx` (or its folder) on the SD card adds it to HOME > *Favorite apps*, to
  start from anywhere (by its `meta.xml` name), through RPXLoader.

### HOME menu extras

The HOME menu has the FTP server, Wiiload and Remount drives up top, then the groups: titles and saves, console and
Miis, tools, settings, and exit and power.

* Miis: the vWii's Mii Channel plaza and its Mii Parade (the Miis it has met), with name, creator, gender, birthday,
  favourite colour, height and weight, and each Mii's face and shoulders, drawn on the CPU (**2** changes the
  expression). The face models come from the Wii Menu on the vWii NAND and the bodies from the Mii Channel; without
  them, copy `RFL_Res.dat`, `maleBody.brres` and `femaleBody.brres` to `sd:/mii/`. **-** shows a Mii as a QR code of
  its 74 bytes, or saves the QR code as a PNG
* Sketchpad
* Voice memos
* IR remote: TV, receiver and set-top box codes from the GamePad's IR window, on any controller's buttons, in named
  presets. See [IR remote](#ir-remote).
* Alarm clock
* Calculator
* Safe zone test (Tools): full-screen patterns that show where the corners and edges of the picture land on the TV
  (overscan), in red, yellow and green
* Controller test (Tools): every controller's buttons, sticks, triggers and pointer, lit while held, with the raw
  button bits
* Clock and calendar
* Colour themes
* Sound effects (off until you turn them on in Settings), on the GamePad or the TV
* Screensaver: after a few idle minutes (Settings), or now from Settings; the screen comes back as it was
* Lock the protected drives again, remount, reboot Aroma (relaunches it without restarting the console), reboot the console, power off, exit to the Homebrew Launcher or Wii U Menu
* A TiVo sound mode, as an easter egg

## Installing Wii U titles

### WUP folders

A WUP folder holds `title.tmd`, `title.tik`, `title.cert`, the `.app` contents and their `.h3` hashes. GodModeU installs
it with the system's own installer (MCP), the way [WUP Installer
GX2](https://github.com/Fangal-Airbag/wup-installer-gx2) does.

1. Copy the folder to the SD card, for example `sd:/install/<name>/`.
2. Press **A** on its `title.tmd`, or put the cursor on the folder (or mark several) and pick *Install Wii U title
   (WUP)*.
3. Choose internal storage or a USB drive. A progress bar shows the bytes written.

Games, updates, DLC and demos can be installed. System titles are refused. Titles that aren't signed by Nintendo for
your console (eShop dumps, DLC, homebrew) need **signature patches** (Aroma's sigpatches module). Common errors are
explained when they happen: no USB drive, not enough space, a bad or foreign ticket, an SD card problem (format it FAT32
with 32 KB clusters).

### WUD / WUX disc images

Press **A** on a `.wud`, a `.wux` or wudump's `game_part1.wud`. GodModeU reads the disc, writes it out as a WUP folder
in `sd:/install/<disc name>/` the way FIX94's [wud2app](https://github.com/FIX94/wud2app) does, then installs that
folder and offers to delete it. *Show the partitions* lists what is on the disc. You need:

* the **disc key**: wudump's `game.key` next to the image, or `<image name>.key`
* the **Wii U common key**: under Aroma with Mocha it is read from the console itself. Otherwise `common.key` (16
  bytes, or 32 hex digits) or the `otp.bin` from a NAND backup, in `sd:/wiiu/apps/GodModeU/`, at the root of the SD
  card, or next to the image. Every key found is tried until the game's file table decrypts, so a wrong key is
  reported, never used.
* room on the SD card for the whole game (no file in a game is over 4 GB, so FAT32 is fine)

Hold **B** to cancel. The HOME menu's *Install Wii U titles (WUP / WUD help)* shows these steps on the console.

### Wii U game discs

Both of these need Aroma with Mocha, which reads the drive raw and gives the disc key, as
[wudump](https://github.com/wiiu-env/wudd) does.

* **Browse**: put the disc in, wait for the drive to stop, then *Remount drives*. *Wii U Disc* (`disc:/`) lists the
  game partition's files, read-only, to open or copy to the SD card or a USB drive. A disc that can't be read is still
  listed, with why (not a Wii U disc, no disc key).
* **Dump**: HOME menu, *Titles and saves*, *Dump the Wii U disc in the drive*. Pick the SD card or a USB drive, and the
  dump goes to `wudump/<disc ID>/` there with the disc's `game.key`:
  * `game.wux`: the whole disc with every distinct sector stored once, so the empty space takes almost nothing
  * `game.wud`: the whole disc, sector for sector (23.3 GB)
  * on a FAT32 drive, which can't hold a file over 4 GB: `game_part1.wud`, `game_part2.wud` ... of 2 GB each

  A sector the drive can't read is tried again, then filled with zeros and listed in `dump.log`. Hold **B** to stop.
  Press **A** on the dump afterwards to install the game or browse it.

## Installing with Wiiload

Wiiload sends homebrew to the Wii U over the network and puts it on the **SD card or a USB drive** (press **1** on the
Wii U to switch). On the Wii U, open HOME → *Wiiload*, then from your computer:

```sh
WIILOAD=tcp:192.168.1.23 wiiload MyApp.wuhb
```

* A `.rpx` goes to `wiiu/apps/<name>/`, and a `.wuhb` to `wiiu/apps/`, where Aroma and the Homebrew Launcher look.
* A `.zip`, `.7z` or `.rar` is unpacked into `wiiu/apps/`.
* Hold **B** to cancel.

## NAND backup

Cafe OS doesn't let an app read the NAND chips raw, so GodModeU only copies files. To make a full backup, use
[nanddumper](https://github.com/GaryOderNichts/nanddumper) under Aroma (see
[wiiu.hacks.guide](https://wiiu.hacks.guide/)):

1. Put nanddumper in `sd:/wiiu/apps/` and start it.
2. Set SLC, SLCCMPT, OTP and SEEPROM to *Yes*. Add MLC too if the card has room (8 GB or 32 GB more).
3. Press **A**.
4. Copy `slc.bin`, `slccmpt.bin`, `otp.bin`, `seeprom.bin` and `mlc.bin.part*` off the card and keep them safe.

The HOME menu's *Back up the NAND / MLC (how to)* has the same steps. The `otp.bin` also holds the Wii U common key
for WUD images, which GodModeU otherwise reads from the console under Aroma with Mocha.

## IR remote

HOME menu → *IR remote* sends TV, receiver, set-top box (and fan, AC, projector...) codes from the GamePad's IR window,
the one its TV remote uses.

* **New preset** picks a device from `irdb.dat` (the [Logitech Harmony IR
  archive](https://github.com/pickysysadmin/logitech-harmony-ir-archive)'s 259,000 remotes, by category and
  manufacturer, or found by maker and model), then each of its buttons gets a button on any controller: the GamePad, a
  Wii Remote, Nunchuk, Classic, Pro Controller, GameCube adapter port or USB pad, each by its own buttons. **Send it
  now** tries a code.
* In the remote, a mapped button sends its code and repeats it while held. **HOME + Left / Right** switches preset, and
  the controller buzzes once per preset number, so you can change it with the TV on another input. **HOME** on its own
  leaves.
* Presets can be renamed, moved and deleted, and are saved in `wiiu/apps/GodModeU/ir_presets.txt`.
* Hold **Y** on the GamePad (1 on a Wii Remote) while GodModeU starts to go straight to the remote.
* Your own devices and buttons go in `wiiu/apps/GodModeU/irdb_custom.xml`, made on first use with commented examples
  to copy; updates never replace it. No sounds play in the remote.

## FTP server

HOME menu → *FTP server* → *Read/write* or *Read-only* shows the address. Connect with any FTP client, with any user
name and password (or none). Every drive appears as a folder (`/sd`, `/usb1`, `/mlc`, `/nand`, `/slc`...).

* It listens on port 21, or **2121** if Aroma's ftpiiu already uses 21.
* There is no login: any user name and password is accepted, so use it on a trusted network only.
* Local network only: connections from outside private / link-local ranges are refused.
* Changing MLC or the NANDs still needs the Konami code on the console, even in *Read/write*.
* Uploads go to a temporary name and only replace the target when complete.
* `RMD` only removes empty folders, so nothing is deleted recursively over the network.
* FTP bounce is blocked: `PORT` must point back at the client, and passive connections must come from the client's
  address.

The **FTP install server** (HOME menu → *FTP server* → *Install server*) unpacks uploaded `.zip`, `.7z` and `.rar` files
onto the SD card or the first USB drive.

## Not yet tested

These couldn't be checked without a console:

* exFAT USB drives, NTFS / ext SD cards, more than one non-WFS USB drive at once, and the WFS reader on a dump
  of a real Wii U drive
* the screen: an 852x480 widescreen picture (106 columns of text) drawn 1.5x on the TV and 1:1 on the GamePad
  (`source/wiiu/screen.c`), and the screens shared with GodModeWii, which was laid out for 640 pixels and 76 columns
* sound: GodModeWii's sound voices mixed onto AX voices for the TV and the GamePad (`source/wiiu/asnd.c`)
* installing to the SD card through MCP's `/vol/app_sd/...` path (`source/wiiu_install.c`)
* Wii U game discs (`source/wiiu_install.c`, `source/vfs.c`): reading the drive raw through Mocha and the disc key from
  it were written from wudump's code, and the WUX writer was checked on a PC against GodModeU's own WUX reader, but no
  disc has been browsed or dumped yet. How fast a dump runs, and whether a read error stops it, are unknown.
* the IR remote: the GamePad's IR port is driven as IrDA at the code's carrier rate (see
  [libwiiuir](https://github.com/quatric/libwiiuir)), which still has to be tried on a GamePad
* USB CD / DVD drives (`source/usbcd.c`): talking to the drive through nsysuhs, and whether Cafe OS lets an app take one
  at all. If it doesn't, *Look up an audio CD's names on MusicBrainz again* says what failed.
* the MilkDrop visualizer: projectM renders all 547 built-in presets on a PC, but how many pictures a second the Wii
  U's CPU manages is unknown
* Mii faces: drawn on a PC from a sample model only, since the console's face models (`RFL_Res.dat`) and the Mii
  Channel's bodies aren't files that come with GodModeU
* Wii U texture tiling: checked against sample files on a PC, but BFFNT sheets after the first use a guessed swizzle,
  and NUT files from the Wii U use tile mode 4
* the ISO 9660 / UDF readers on a real disc or USB drive (`source/arc_iso9660.c`, `source/arc_udf.c`), and the safe zone and
  controller test screens (`source/safezone.c`, `source/padtest.c`). They were checked on images and by compiling, not on a console

## What GodModeWii has that this doesn't

These need the Wii's IOS or hardware, or GX, and have no equivalent in a native Cafe OS app:

* the GX 3D viewer for Wii formats (BRRES, BMD...) and the drawn BRLYT viewer. Wii U BFRES models, BFLYT layouts and
  vWii Mii faces have their own software viewers. Wii BRLYT layouts fall back to text.
* installing WADs to the NAND, wad2bin, WAD backups and Wii Menu themes
* the Wii NAND through IOS, raw NAND dumping, the SEEPROM / OTP readers and the `keys:/` drive
* the Wii disc drive, TinyLoad, SD Gecko, GameCube memory cards and the disc slot light

## Building

You need [devkitPro](https://devkitpro.org/) with devkitPPC and wut, plus these portlibs:

```sh
dkp-pacman -S wut wut-tools ppc-libpng ppc-libjpeg-turbo ppc-libwebp ppc-libvorbisidec ppc-libogg ppc-bzip2 ppc-zlib ppc-faad2
git submodule update --init --recursive
./scripts/build_libmocha.sh   # builds libmocha, libdvm, libntfs and lwext4 into ./portlibs, once each
./scripts/build_libdvm.sh
./scripts/build_libntfs.sh
./scripts/build_libext4.sh
export DEVKITPRO=/opt/devkitpro DEVKITPPC=/opt/devkitpro/devkitPPC
make
```

`make` builds the `libwiiuinput` and `libwiiuupdate` submodules and `libpmsoft` (projectM, with its own C++ flags)
first (and compiles `libwiiuir`'s sources in), then
`GodModeU.rpx` and `GodModeU.wuhb`. CI builds every push (download the `GodModeU` artifact), and pushing a tag like
`v0.5.0` publishes a GitHub Release with the zip.

## License

GodModeU is released under the **GNU General Public License v3.0 or later** (see `LICENSE`), which also covers the
LGPL-3.0 / GPL-3.0 / Apache-2.0 code it is built with (libmocha, unarr, libwiiuinput, libwiiuupdate, libwiiuir), and
projectM's LGPL-2.1-or-later code in `libpmsoft/projectm` (its changes are listed in `libpmsoft/CHANGES.md`). The
MilkDrop presets in `libpmsoft/presets` keep their authors' names; `libpmsoft/presets/README.md` says where they come
from.

## Credits

GodModeU is by quatric & cmyksoda, with ideas and testing from 1nicboy and Sowden, and it stands on a lot of other
people's work. Thank you!

**Code included**

* [dr_libs](https://github.com/mackron/dr_libs) (David Reid): WAV, MP3 and FLAC decoding
  * [minimp3](https://github.com/lieff/minimp3) (lieff)
* [GodModeWii](https://github.com/quatric/GodModeWii) (quatric & cmyksoda): the code this port is made of, and all its
  credits
* [libdvm](https://github.com/devkitPro/libdvm) (fincs / devkitPro) with [FatFs](https://github.com/devkitPro/fatfs-mod)
  (ChaN): FAT32 and exFAT drives
* [libmocha](https://github.com/wiiu-env/libmocha) (Maschell, LGPL-3.0): reaches USB drives, internal storage and both
  NANDs through Aroma's Mocha
* [libntfs](https://github.com/extremscorner/libntfs) (Extrems) on NTFS-3G (Tuxera and the NTFS-3G authors): NTFS drives
* libpng, libjpeg-turbo, libwebp, zlib, bzip2 and libogg (devkitPro portlibs); zlib's deflate also makes the zips
* [libwiiuinput](https://github.com/quatric/libwiiuinput) (quatric): every controller
  * after snes9xgx's Wii U driver (Daryl Borth) and RiftWii's GameCube adapter code
* [libwiiuir](https://github.com/quatric/libwiiuir) (quatric, Apache-2.0): the IR remote, based on
  [WiiIR](https://github.com/dakotath/WiiIR), SingIR and OptimizeIR by Dakota Thorpe (used with permission): its
  `irdb.xml` schema, and OptimizeIR's whole-cycle marks on an absolute timeline for the GamePad's IR LED
* [libwiiuupdate](https://github.com/quatric/libwiiuupdate) (quatric): checks GitHub for a newer release at start and
  installs it in place
* [Logitech Harmony IR archive](https://github.com/pickysysadmin/logitech-harmony-ir-archive) (CC0): the IR remote's
  devices, packed as `irdb.dat` when a release is built
* [lwext4](https://github.com/gkostka/lwext4) (Grzegorz Kostka; Extrems' big-endian fork) and Extrems' libdvm ext4
  driver: ext2/3/4 drives
* [MoonShell](https://www.gamebrew.org/wiki/Moonshell) (Moonlight): the interface sound effects
* [TinySoundFont](https://github.com/schellingb/TinySoundFont) (Bernhard Schelling): MIDI playback
  * [SFZero](https://github.com/stevefolta/SFZero) (Steve Folta)
* TiVo: the easter-egg interface sounds (`res/tivo.bin`). The last credits page has a hint, and the code also works on
  the drive list.
* [unarr](https://github.com/selmf/unarr) (selmf and contributors, LGPL-3.0): zip, 7z and RAR readers
  * LZMA SDK (Igor Pavlov) and The Unarchiver's XADMaster code
* [Wii Turbo FTP](https://github.com/soapdishbandit/wii-turbo-ftp) (soapdishbandit): the fast wired FTP server
* [wii-mobiclip-player](https://github.com/quatric/wii-mobiclip-player) (quatric, MIT): the Mobiclip, THP and Flipnote
  players
  * FFmpeg's Mobiclip decoder (Florian Nouwt, Adib Surani, Paul B Mahol; LGPL 2.1+)
  * NanoJPEG (Martin J. Fiedler) and Tremor
* [wut](https://github.com/devkitPro/wut) and devkitPPC (devkitPro): the toolchain and the Cafe OS libraries
* [Zstandard](https://github.com/facebook/zstd) (Meta): RVZ decoding, with xxHash and Finite State Entropy (Yann Collet)

**Formats and references**

* [dlc-wad-splitter](https://github.com/DarkMatterCore/dlc-wad-splitter) and
  [wad2bin](https://github.com/DarkMatterCore/wad2bin) (DarkMatterCore): the split DLC WAD layout, and finding the
  contents of a partial DLC WAD
* [hbl2hbc](https://github.com/FIX94/hbl2hbc) (FIX94): vWii channels started without Nintendo's prompts
* [jaames' mii-qr.py](https://gist.github.com/jaames/96ce8daa11b61b758b6b0227b55f9f78): how the 3DS / Wii U Mii QR code
  is encrypted; [3dbrew](https://www.3dbrew.org/wiki/Mii): their Mii format;
  [MiiJS](https://www.npmjs.com/package/miijs) (Stewared, ISC): the Wii to 3DS face features
* [libwbfs](https://github.com/kwiirk/wbfs) (Kwiirk, Waninkoko and others): the WBFS layout, read by GodModeU's own code
* [lzo](https://www.oberhumer.com/opensource/lzo/) / lzop (Markus Oberhumer): LZO1X
* [MII-FLOOD-2](https://github.com/fartbumpoopturd-bit/MII-FLOOD-2): the Mii Parade's layout in `RFL_DB.dat`; mii-qr:
  the idea of carrying a Mii as a QR code
* [MiiKit](https://github.com/cmyksoda/MiiKit) (cmyksoda; public domain, CC0): the Mii database and Mii Parade reader
  (`source/rfl/rflkit.c`), and the Mii face and body models (`rfldraw.c`, `rflbody.c`), drawn here by a software
  renderer after its GX setup (`rflsoft.c`)
* [mobipeg](https://github.com/quatric/mobipeg) (quatric): the audio and texture formats, and the AJPG / ODH codec
* [nanddumper](https://github.com/GaryOderNichts/nanddumper) (GaryOderNichts) and
  [wiiu.hacks.guide](https://wiiu.hacks.guide/): the NAND backup steps
* [nintoolbox](https://github.com/quatric/nintoolbox) (quatric): file type detection and the Wii U format readers
  * GX2 tiling after aboood40091's addrlib.py, and decaf-emu's AddrLib
  * BFRES, GTX, BFLIM, BFFNT, SARC, BFSAR, BARS, NUS3AUDIO, BYML, XMB, AAMP, BFLYT
* [projectM](https://github.com/projectM-visualizer/projectm) 2.0.1 (the projectM Team, LGPL 2.1): MilkDrop presets
  in the audio player, drawn through softgl, a small software OpenGL written for it (`libpmsoft/`)
  * the MilkDrop presets are the set [WiiJukebox](https://github.com/cmyksoda/wiijukebox) (cmyksoda) bundles: presets from Scanff's
    [WiiRadio](https://github.com/scanff/wiiradio) and from projectM's own releases, by their many authors
* [QR Code generator library](https://www.nayuki.io/page/qr-code-generator-library) (Project Nayuki, MIT): the Mii QR
  codes
* [RiftWii](https://github.com/KakarottoCake/RiftWii) (KakarottoCake) and Dolphin's format description: the RVZ / WIA
  reader
* [RPXLoader](https://github.com/wiiu-env/RPXLoader) (Maschell): Wii U homebrew started from the app, through its
  module's own `RL_LaunchHomebrew` export
* RVT2RVL and WiiBrew's key list: the development console common key for RVT WADs and discs
* ShowMiiWads (Leathl) and NUSD: what the title info screen lists for TMDs and tickets
* [VGMTrans](https://github.com/vgmtrans/vgmtrans): the RSEQ sequence layouts
* [wfslib / wfs-tools](https://github.com/koolkdev/wfs-tools) (koolkdev): the WFS layout
* [wud2app](https://github.com/FIX94/wud2app) (FIX94, MIT) and JWUDTool (Maschell): the WUD layout and how it becomes a
  WUP folder
* [wudump / wudd](https://github.com/wiiu-env/wudd) (Maschell): reading the Wii U disc drive raw, its disc key, and the
  wudump folder, WUX and dump log layout
* [WUP Installer GX2](https://github.com/xhp-creations/WUP-Installer-GX2) (Dimok, Crediar, FIX94, xhp-creations; the
  [WUHB fork](https://github.com/Fangal-Airbag/wup-installer-gx2) by Fangal-Airbag) and [WUP Installer Y
  Mod](https://github.com/Yardape8000/wupinstaller) (Yardape8000): the MCP install sequence and its error messages

**Inspiration**

* [ftpii](https://code.google.com/p/ftpii/source/list) (Joseph Jordan and contributors): the FTP idea
* [GodMode9](https://github.com/d0k3/GodMode9) (d0k3) and [GodMode9i](https://github.com/DS-Homebrew/GodMode9i)
  (DS-Homebrew): the look, feel and workflow, and the write permission colours
* MoonCalc and Morning Timer (for MoonShell): the calculator and the alarm
* [WiiXplorer](https://github.com/niuus/wiixplorer) (Dimok, niuus and contributors): the file manager reference

## Contact

* Email: [quatricsoftware@gmail.com](mailto:quatricsoftware@gmail.com)
* Discord: [discord.gg/GDsUqK498S](https://discord.gg/GDsUqK498S)

---

More open-source projects from [quatric software](https://quatricsoftware.com/).
