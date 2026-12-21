# Basic Controls

All navigation uses a standard controller in Controller 1.

![Controller button layout](./images/controller.png "Controller button layout")

<!-- SCREENSHOT NEEDED: annotated browser screen showing START, R, and tab controls. -->

## Quick reference

| Screen/action | Control |
| --- | --- |
| Select or open | `A` |
| Back or cancel | `B` |
| Change files/settings | D-pad or C buttons |
| Fast scroll through lists | `C-Up` / `C-Down` |
| Switch browser tabs | `C-Left` / `C-Right` |
| Open the main menu | `START` |
| Open file or ROM options | `R` |
| Show extra ROM information | `L` or `Z` |

## File Browser

- Highlight a file or folder with the directional buttons.
- Press `A` to open a folder or launch a supported file.
- Press `C-Left` / `C-Right` to switch between Files, Favorites, and History.
- Press `R` for file operations such as properties, delete, default folder, or archive extraction.
- Press `START` to open the main menu.

See [File Browser](./31_file_browser.md) for supported files and detailed operations.

## ROM information screen

- Press `A` to launch the selected ROM.
- Press `B` to return to the browser.
- Press `L` or `Z` for additional ROM details.
- Press `START` for ROM-specific information and options.

## Settings Editor

- Press `START` in the File Browser.
- Choose **Menu settings**.
- Switch tabs with D-pad/C Left and Right.
- Select settings with Up and Down.
- Press `A` to review and confirm a change.
- Press `B` to leave without applying it.

## Controller Pak Manager

The Manager supports switching controllers with D-pad/C Left and Right, selecting
notes with Up and Down, and backing up/restoring data through on-screen actions.
See [Controller Paks](./15_controller_paks.md) for the full workflow.

## 64DD expansion disks

For a ROM plus expansion disk:

1. Open the base ROM information screen, but do not launch it.
2. Return to the browser and select the expansion disk.
3. Press `L` or `Z` to start the paired ROM and disk.

When a 64DD disk is running, place up to three compatible `.ndd` swap disks in
the same folder as the primary disk. N64FlashcartMenu discovers and loads them
automatically. Press the flashcart button to eject the current disk, select the
next disk, and reboot when the new disk is ready.

> [!WARNING]
> Disk swapping is experimental and currently requires an NTSC-region console.
