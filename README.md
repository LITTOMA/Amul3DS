# Amul3DS

![GitHub Downloads (all assets, all releases)](https://img.shields.io/github/downloads/LITTOMA/Amul3DS/total)
![License](https://img.shields.io/badge/License-GPLv3-blue.svg)

*Another Modified Unofficial Luma — Nintendo 3DS "Custom Firmware" with Direct ROM Launching*

> **Notice (GPLv3 §5a / §7b–c):** **Amul3DS** (*Another Modified Unofficial Luma* — yes, also "LUMA" spelled backwards) is an **unofficial, modified fork** based on [Luma3DS](https://github.com/LumaTeam/Luma3DS) by LumaTeam (modified 2026). It is not affiliated with or supported by LumaTeam. Please report Amul3DS-specific issues to this repository, not upstream Luma3DS.

![Boot menu screenshot](img/boot_menu_v1321.png)
![Rosalina menu screenshot](img/rosalina_menu_v1321.png)

## Description
**Amul3DS** builds on **Luma3DS** to add direct, install-free `.3ds` / `.cxi` / `.cia` launching from `sdmc:/games` with per-ROM save isolation and live variant switching, while staying drop-in compatible with the standard `/luma/` directory layout and 3DS homebrew ecosystem.

Alongside everything upstream Luma3DS provides:
* **Direct ROM Launcher** (Amul3DS addition):
    * Launch `.3ds`, `.cxi`, and base-game `.cia` files directly from `sdmc:/games` on HOME Menu without installing them (CIA files only require an unencrypted outer title-key layer; inner NCCH/CXI standard AES-CTR, fixed/zero-key, and no-crypto formats are all supported)
    * Works on the very first boot even on a brand-new SD card with no title database
    * Switch between multiple ROM variants sharing a TitleID on the fly in Rosalina without rebooting
    * Automatic per-variant save directory isolation under `sdmc:/luma/saves/<TitleID>/<RomId>`
* **First-class support for homebrew applications**
* **Rosalina**, an overlay menu (triggered by <kbd>L+Down+Select</kbd> by default), allowing things like:
    * Taking screenshots while in game
    * Blue light filters and other screen filters
    * Input redirection to play with external devices, such as controllers
    * Using cheat codes
    * Setting time and date accurately from the network (NTP)
    * ... and much more!
* **Many game modding features**, such as, but not limited to:
    * Game plugins (in 3GX format)
    * Per-game language overrides ("locale emulation")
    * Asset content path redirection ("LayeredFS")
* **Support for user-provided patches and/or full "system modules" replacements**, an essential feature for Nintendo Network replacements (amongst other projects)
* A **fully-fledged GDB stub**, allowing homebrew developers and reverse-engineers alike to work much more efficiently
* Ability to chainload other firmware files, including other versions of itself

## Installation and upgrade
Amul3DS requires [boot9strap](https://github.com/SciresM/boot9strap) to run.

Download the [latest release archive](https://github.com/LITTOMA/Amul3DS/releases/latest) (or copy `boot.firm` to the root of your SD card) alongside the [homebrew menu and certs bundle](https://github.com/devkitPro/3ds-hbmenu). Amul3DS intentionally keeps the standard `/luma/` directory structure and internal compatibility interface so existing LayeredFS patches, 3GX plugins, payloads, and configs continue to work seamlessly.

## Basic usage
**The main Amul3DS configuration menu** can be accessed by pressing <kbd>Select</kbd> at boot. The configuration file is stored in `/luma/config.ini` on the SD card (or `/rw/luma/config.ini` on the CTRNAND partition if Amul3DS has been launched from CTRNAND when the SD card is missing).

### Direct ROM launcher

Amul3DS scans the top level of `sdmc:/games` at boot and exposes up to 32 unique TitleIDs from as many as 96 executable `.3ds`, `.cxi`, or `.cia` images directly to HOME Menu. On a fresh SD card with no SD title database yet, Amul3DS initializes the database and briefly holds HOME Menu's initial SD title query until the raw catalog is published, so games appear on the first boot without needing an extra reboot.

Images sharing a real TitleID are grouped as ROM variants and appear as one HOME Menu title. The stable default is the first normalized full path; an explicit choice is stored in `sdmc:/luma/config/romlauncher.cfg`.

Use **Rosalina → ROM Launcher → Select ROM variant** to switch between variants:
* On 11.8–11.17 firmware (lazy Process9 backend), switching takes effect **immediately without rebooting** (up to 16 live switches per boot) — the next time you launch the game, it runs the newly selected ROM and its isolated save directory. (The HOME Menu icon/title still refreshes on the next reboot.)
* Switching is rejected while that title is currently running or suspended; close the game first and select the variant again.
* In the variant list, `*` marks the variant active in the current boot and `+` marks a selection saved for the next reboot (when live switching is unavailable or the per-boot slot limit is reached).

Each image has a stable `RomId` derived from its normalized path, file size, and container/NCCH identity. Directory saves are isolated under `sdmc:/luma/saves/<TitleID>/<RomId>`.

Inner NCCH/CXI content (whether inside `.3ds`, `.cxi`, or `.cia`) may use standard retail AES-CTR encryption, fixed/zero-key encryption, or the NCCH no-crypto format. CIA files are read without installation as long as their outer CIA content layer does not use title-key AES-CBC encryption; this outer-layer restriction is independent of the encryption mode used by the inner NCCH/CXI. A CIA is accepted only when it is a normal `00040000` application and TMD content index 0 is an executable CXI; update (`0004000E`) and DLC (`0004008C`) CIAs are not exposed as games.

Installed updates still use the normal system launch composition. The raw image supplies the base title, while an installed update with the matching low TitleID continues through the official installed-content path. The update ExeFS/exheader therefore supplies the running program and the base RomFS remains available; update RomFS, when present, is exposed through the normal update-RomFS path.

**The chainloader menu** is accessed by pressing <kbd>Start</kbd> at boot, or from the configuration menu. Payloads are expected to be located in `/luma/payloads` with the `.firm` extension; if there is only one such payload, the aforementioned selection menu will be skipped. Hotkeys can be assigned to payload, for example `x_test.firm` will be chainloaded when <kbd>X</kbd> is pressed at boot.

**The overlay menu, Rosalina**, has a default button combination: <kbd>L+Down+Select</kbd>. For greater flexibility, most Rosalina menu settings aren't saved automatically, hence the "Save settings" option.

**GDB ports**, when enabled, are `4000-4002` for the normal ports. Use of `attach` in "extended-remote" mode, alongside `info os processes` is supported and encouraged (for reverse-engineering, also check out `monitor getmemregions`). The port for the break-on-start feature is `4003` without "extended-remote". Both devkitARM-patched GDB and IDA Pro (without "stepping support" enabled) are actively supported.

## Components

Amul3DS inherits Luma3DS's multi-component architecture:

* **arm9**, **arm11**: baremetal main settings menu, chainloader, and firmware loader. Responsible for patching official `NATIVE_FIRM` / `Process9` (including the bounded-LRU raw NCCH source runtime) and injecting custom components.
* **k11_extension**: code extending the Arm11 `NATIVE_FIRM` kernel (`Kernel11`) with custom SVCs, IPC hooks, process pause support for Rosalina, and game plugin hooks.
* **sysmodules**: reimplementations of initial system modules (KIPs):
    * **loader**: loads non-KIP processes, applies IPS/BPS/LayeredFS/locale patches, handles 3DSX loading, and redirects raw-ROM save directories by `RomId`.
    * ***rosalina***: overlay menu, ROM Launcher variant selector & boot catalog preparation, GDB server, `err:f` handler, cheat engine, screen filters, and more.
    * **pxi**: Arm11<>Arm9 communication KIP, extended with virtual-title AM injection and boot-time SD query hold.
    * **sm**: service manager KIP without service access control restrictions.
    * **pm**: process manager KIP supporting break-on-start GDB and lifted FS access restrictions.

## Upstream Luma3DS Maintainers

Amul3DS is built upon the work of the [Luma3DS](https://github.com/LumaTeam/Luma3DS) maintainers:

* **[@TuxSH](https://github.com/TuxSH)**: lead developer of Luma3DS, created and maintains most features of the project.
* **[@AuroraWright](https://github.com/AuroraWright)**: original author of Luma3DS, created the project in 2015.
* **[@PabloMK7](https://github.com/PabloMK7)**: maintainer of the plugin loader feature merged for Luma3DS v13.0.

## Known issues

* **Cheat engine crashes with some applications, in particular Pokémon games**: inherited from upstream Luma3DS (`Kernel11` `KDebugThread` race condition). Use a dedicated game plugin as a workaround.
* **Applications reacting to Rosalina menu button combo**: Rosalina polls button input at an interval. You can **change the menu combo** in the "Miscellaneous options" submenu (then save it with "Save settings" in the main menu) to work around this.

## Building from source

To build Amul3DS, the following is needed:
* git
* [makerom](https://github.com/jakcron/Project_CTR) in `$PATH`
* [firmtool](https://github.com/TuxSH/firmtool) installed
* up-to-date devkitARM and libctru:
    * install `dkp-pacman` (or, for distributions that already provide pacman, add repositories): https://devkitpro.org/wiki/devkitPro_pacman
    * install packages from `3ds-dev` metapackage: `sudo dkp-pacman -S 3ds-dev --needed`
    * while libctru and Luma3DS releases are kept in sync, you may have to build libctru from source for non-release commits

Amul3DS compiles into one single file: `boot.firm`. Copy it to the root of your SD card (e.g., via [ftpd](https://github.com/mtheall/ftpd)), and you're done.

## Licensing
This software is licensed under the terms of the GPLv3 (with Additional Terms 7(b) and 7(c)). You can find a copy of the license in the [LICENSE](LICENSE) file.

Files in the GDB stub are instead triple-licensed as MIT or "GPLv2 or any later version", in which case it's specified in the file header. PM, SM, and PXI reimplementations are also licensed under MIT.

## Credits

Amul3DS would not exist without **Luma3DS** and all of its upstream contributors:

* **LumaTeam** (**[@TuxSH](https://github.com/TuxSH)**, **[@AuroraWright](https://github.com/AuroraWright)**, **[@PabloMK7](https://github.com/PabloMK7)**) for creating and maintaining Luma3DS
* **[@devkitPro](https://github.com/devkitPro)** (especially **[@fincs](https://github.com/fincs)**, **[@WinterMute](https://github.com/WinterMute)** and **[@mtheall](https://github.com/mtheall)**) for providing quality and easy-to-use toolchains with bleeding-edge GCC, and for their continued technical advice
* **[@Nanquitas](https://github.com/Nanquitas)** for the initial version of the game plugin loader code as well as very useful contributions to the GDB stub
* **[@piepie62](https://github.com/piepie62)** for the current implementation of the Rosalina cheat engine, **Duckbill** for its original implementation
* **[@panicbit](https://github.com/panicbit)** for the original implementation of screen filters in Rosalina
* **[@jasondellaluce](https://github.com/jasondellaluce)** for LayeredFS
* **[@LiquidFenrir](https://github.com/LiquidFenrir)** for the memory viewer inside Rosalina's "Process List"
* **ChaN** for [FatFs](http://elm-chan.org/fsw/ff/00index_e.html)
* Everyone who has contributed to the Luma3DS repository
* Everyone who has assisted with troubleshooting end-users
* Everyone who has provided constructive feedback to Luma3DS
