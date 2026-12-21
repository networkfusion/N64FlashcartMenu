# Getting Started: SD Card Setup

This page gets you from a new download to a bootable menu and your first game.

## What you need

- A supported flashcart: SummerCart64 or 64Drive
- A compatible Micro SD or SD card
- A computer that can read the card
- The latest N64FlashcartMenu release for your flashcart
- At least one compatible N64 ROM

## 1. Prepare the card

Use an MBR-formatted FAT32 or exFAT card. Most cards are already suitable and
do not need reformatting.

> [!IMPORTANT]
> Formatting erases the card. Copy any existing saves, ROMs, and settings to
> your computer before changing the filesystem.

<!-- SCREENSHOT NEEDED: annotated SD-card root for SC64 showing sc64menu.n64 and Games/ menu/ folders. -->

## 2. Install the correct menu file

### SummerCart64

1. Download `sc64menu.n64` from the
   [latest release](https://github.com/n64brew/N64FlashcartMenu/releases/).
2. Put it in the root of the Micro SD card.
3. Check the battery orientation before closing the cartridge.

> [!CAUTION]
> Forcing the battery into SummerCart64 can flatten the positive terminals.
> [Watch the battery installation video](https://www.youtube.com/shorts/LV5Aj_P3U_E).

> [!TIP]
> A [quick installation video](https://www.youtube.com/shorts/IGX0XXf0wgo) is
> also available.

### 64Drive

1. Install the latest compatible
   [64Drive firmware](https://64drive.retroactive.be/support.php).
2. Download `menu.bin` from the
   [latest release](https://github.com/n64brew/N64FlashcartMenu/releases/).
3. Put it in the root of the SD card.

## 3. Add your ROMs

Create folders for your games, such as `Games\` or `Homebrew\`, and copy supported
ROMs into them. You can use nested folders.

Do not put your ROMs inside the reserved `menu\` folder.

## 4. Boot and launch

1. Safely eject the card from the computer.
2. Insert it into the flashcart.
3. Power on the Nintendo 64.
4. Use the controller to select a folder, then a ROM.
5. Press `A` to open the ROM information screen.
6. Press `A` again to launch, or `B` to return.

<!-- SCREENSHOT NEEDED: first browser screen after a successful install, with one folder and one ROM highlighted. -->

See [Basic Controls](./11_menu_controls.md) for the complete control guide.

## Suggested card layout

```plaintext
SD:\
├── sc64menu.n64            (SummerCart64) OR menu.bin (64Drive)
├── Games\
│   ├── Game One.z64
│   ├── Game Two.n64
│   └── saves\
│       ├── Game One.sav
│       └── Game Two.sav
├── Homebrew\
│   └── My Homebrew.z64
└── menu\
    ├── metadata\
    ├── 64ddipl\
    └── emulators\
```

## Recommended feature folders

The menu can launch a ROM with just the menu file and ROMs on the card. The
folders below enable important N64FlashcartMenu features and are recommended
when you want to use them:

- `menu\metadata\` — [box art, descriptions, and game metadata](./19_gamepak_boxart.md)
- `menu\emulators\` — [NES, SNES, Game Boy, and other emulator cores](./18_emulators.md)
- `menu\64ddipl\` — [64DD IPL files and disk emulation](./17_64dd.md)
- Custom background images — [personalize the menu](./16_background_images.md)

Create them as needed; they are enhancements to a basic ROM-only installation.

## Save files

Flash memory, SRAM, and EEPROM saves are stored as `.sav` files. When
**Use Saves Folder** is enabled, the menu creates a `saves\` folder alongside
the ROM:

```plaintext
Games\
├── a_rom.z64
└── saves\
    └── a_rom.sav
```

The save uses the ROM filename and `.sav` extension.

### Moving saves from another device

Rename compatible saves to use the ROM's filename and the `.sav` extension.
For example, `Glover.eep` becomes `Glover.sav`.

> [!CAUTION]
> A save may be incompatible if its ROM revision or region differs. Some
> transfers also require byte-order conversion or padding to the expected size.
> [N64SaveConverter](https://github.com/Ninjiteu/N64SaveConverter) can help.

## Before you play

- Back up the SD card regularly.
- Safely eject it from the computer before inserting it into the N64.
- If a ROM needs special settings, see [ROM Configuration](./12_rom_configuration.md).
- For startup or loading problems, see the [FAQ](./81_faq.md).
