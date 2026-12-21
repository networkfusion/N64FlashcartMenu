# Troubleshooting

Start with the symptom that matches your problem. Keep the SD card and ROM
unchanged until you have collected the information needed to diagnose it.

## Before troubleshooting

1. Confirm the flashcart model and menu file match the
   [compatibility guide](./09_compatibility.md).
2. Try a known-good commercial ROM.
3. Check the SD card has free space and is not write-protected.
4. Remove optional accessories and retry.
5. Back up the card before reformatting or editing saves/configuration.

## The menu does not appear

### Check

- The correct menu file is in the SD card root.
- The name is exactly `sc64menu.n64` for SummerCart64 or `menu.bin` for 64Drive.
- The card filesystem is readable by the flashcart.
- The flashcart firmware is compatible.
- The menu file is not a zero-byte or incomplete download.

### Then

Replace the menu file with a fresh copy from the official release page. If the
menu still does not appear, test the card and a second known-good ROM on that
flashcart.

## A ROM does not boot

### Check

- Test a known-good commercial ROM from the same region.
- Verify the ROM file is not corrupt and opens in a trusted emulator.
- Make sure the ROM is not a partial extraction or a firmware/BIOS file.
- Confirm whether the ROM requires an Expansion Pak or specific save type.

### Then

1. Open the ROM information screen.
2. Confirm the detected CIC, save type, and TV region.
3. Use [ROM Configuration](./12_rom_configuration.md) only if the detected
   values are wrong.
4. Delete the adjacent ROM override `.ini` if a previous manual override is
   causing the issue.

> [!WARNING]
> A wrong save type can damage existing save data. Back up the `.sav` file before
> changing it.

## A ROM hack or homebrew title does not work

- Confirm the hack supports real Nintendo 64 hardware.
- Check whether it requires an Expansion Pak.
- Verify it uses a valid N64 homebrew header.
- Old hacks may require a CIC or save-type override.
- Patches should target the exact ROM version and region.

## Saves are missing

### Check

- **Use Saves Folder** setting.
- The `.sav` filename matches the ROM filename.
- The save is beside the ROM, or in the ROM folder's `saves\` directory.
- The ROM and save share the same region/revision.

### Then

Copy the save elsewhere, change only the filename or location, and retry. Do not
overwrite the only copy.

## Saving fails or files cannot be created

- Check free SD space.
- Check FAT hidden/read-only attributes.
- Confirm the card is not physically locked.
- Use a PC to safely copy the data and run a read/write check.
- Reformat only after backing up the entire card.

## The menu shows low voltage or the game later goes blank

Flashcarts use more power than a stock cartridge. USB devices, HDMI, audio mods,
and other accessories can increase demand.

- Use a known-good N64 power supply.
- Disconnect optional accessories.
- Test a stock game and a simple ROM.
- Check the flashcart’s low-voltage indication.

## RTC time resets

- Confirm the compatible battery is installed correctly.
- Verify the flashcart supports RTC.
- Check the clock setting after power cycling without the console.
- Do not flatten or force the battery contacts.

## Filenames display incorrectly

Keep SD filenames simple when possible. Western European and many Japanese
characters are supported, but some Unicode character sets may not display
correctly on the menu font.

## ROM loading is slower than expected

The first launch may create a save file. Some launch-time work also depends on
ROM metadata, available SD space, and flashcart firmware.

> [!TIP]
> Try a known-good SD card before changing filesystem settings. Formatting is
> destructive and is not the first remedy for a single slow ROM.

## Shadow Controller Pak problems

- The feature is experimental.
- The original Pak must be in Controller 1 for recovery.
- A wrong Pak is deliberately rejected.
- If recovery fails, insert the original Pak and retry from the error screen.
- B opens an explicit discard warning; do not confirm it if the game session's
  changes are needed.

See [Controller Paks](./15_controller_paks.md).

## 64DD problems

- SummerCart64 is required.
- Put IPL files in `sd:\menu\64ddipl\`.
- Swap disks must be valid compatible `.ndd` files in the same directory.
- Disk swapping is experimental and currently NTSC-only.

## macOS/Linux metadata files

The menu filters common shadow files, but clutter can be removed on the host.
On macOS, `dot_clean -m /Volumes/<card>` can clear AppleDouble metadata.

## If you still need help

Open a repository issue with:

- exact flashcart and menu version;
- firmware version;
- reproduction steps;
- exact error text;
- ROM/game and region;
- supported-feature status from the compatibility page;
- a redacted screenshot or photo when useful.

Do not post copyrighted ROMs or save dumps containing sensitive user data.
