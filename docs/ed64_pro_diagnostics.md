# EverDrive-64 Pro diagnostics

Open **Settings > Flashcart**, then press **Z** to show the Diagnostics overlay.
Press **Z** or **B** to close it.

The overlay shows:

- The physical cartridge button's Pressed/Released state.
- The cartridge battery voltage in millivolts, refreshed once per second.

The Pro firmware reports battery voltage separately from the N64 input voltage.
It is therefore a diagnostic reading only and is not used by the startup
low-voltage warning.

## Testing

No USB tools or capture hardware are required. Build and install the menu using
the [normal development workflow](99_developer_guide.md), then:

1. Open Diagnostics and check that the battery voltage is displayed in millivolts.
2. Press and release the cartridge's physical button. Check that the displayed
   state follows it.
3. Leave the overlay open for several seconds to check that readings refresh.
   The value can stay the same when the battery is stable.
4. Close with Z, reopen with Z, and close with B.
5. Return to the file browser and launch a ROM.

The [host tests](../tests/README.md) cover battery-voltage decoding, refresh
timing, failed reads, button state, and diagnostic callbacks.
