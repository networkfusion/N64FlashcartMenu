# Compatibility and Support

Use this page to choose the correct menu file and understand which features are
available for your flashcart.

## Support summary

| Flashcart | Status | Menu file | Notes |
| --- | --- | --- | --- |
| SummerCart64 | Supported | `sc64menu.n64` | Full menu support, 64DD emulation, disk swapping is experimental |
| 64Drive | Supported | `menu.bin` | Requires compatible installed firmware/FPGA revision |
| EverDrive-64 X / V series | Work in progress | `OS64.v64` / `OS64P.v64` | Expect missing or unvalidated behavior |
| EverDrive-64 Pro | Work in progress | See release notes | Under active compatibility work |
| DaisyDrive | Work in progress | See project status | Help and hardware testing needed |
| ED64P / clone hardware | Work in progress | Varies | Identify the exact model before requesting support |
| Doctor V64 / PicoCart | Not planned | — | Not currently in the support roadmap |

> [!IMPORTANT]
> Flashcart firmware is separate from N64FlashcartMenu. Updating one does not
> update the other.

## Which file should I install?

- **SummerCart64:** download `sc64menu.n64`.
- **64Drive:** download `menu.bin`.
- **EverDrive-related hardware:** only use files listed for that specific
  model; an interchangeable filename is not proof of compatibility.

Download files from the
[official releases page](https://github.com/n64brew/N64FlashcartMenu/releases/).

## Feature support

| Feature | SummerCart64 | 64Drive | Other carts |
| --- | --- | --- | --- |
| ROM browsing and launch | Yes | Yes | Varies |
| EEPROM / SRAM / FlashRAM saves | Yes | Yes | Varies |
| 64DD emulation | Yes | No | Varies |
| 64DD disk swapping | Experimental (NTSC only) | No | Varies |
| Controller Pak backup/restore | Yes | Yes | Varies |
| Shadow Controller Pak | Experimental | Experimental | Varies |
| RTC | Yes | Yes | Varies |
| Emulator cores | Yes | Yes | Varies |
| Fast reset/reboot | Yes | Yes | Varies |

“Varies” means the feature must be validated on the exact hardware and firmware.
Do not use another model's instructions as a guarantee.

## Hardware requirements

- A controller in Controller 1 is required for normal menu navigation.
- A working power supply is important for flashcarts, especially with USB,
  HDMI, or other N64 modifications attached.
- Controller Pak and 64DD features still require the corresponding accessory
  or flashcart capability. Fast reboot and RTC are available on SummerCart64
  and 64Drive.

## Before reporting a compatibility problem

Record:

1. Flashcart model and board/revision if known
2. Flashcart firmware version
3. N64FlashcartMenu version
4. N64 region
5. ROM region and exact filename
6. Whether the problem occurs with/without Expansion Pak or Controller Pak
7. Whether a known-good commercial ROM works

See [Troubleshooting](./81_faq.md) before opening an issue.
