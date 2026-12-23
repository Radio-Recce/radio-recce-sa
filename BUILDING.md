# Build RR572-SAT3

**Want to install the beta?** [Use the installation guide](docs/FLASHING-RR572.md). You can skip the developer tools below.

## Where to find the code

The top level follows the [tinySA project](https://github.com/erikkaashoek/tinySA). The build uses these paths directly. The two board directories reflect the original project. Beta 1 builds only for **F303**.

| If you’re looking for | Start with |
| --- | --- |
| Installer instructions and handheld controls | [Installation](docs/FLASHING-RR572.md) and [handheld guide](docs/SA-2.md) |
| Startup and USB commands | [main.c](main.c), [sa_cmd.c](sa_cmd.c) |
| Screen controls, surveys and Watch | [ui.c](ui.c), [sigint_ui.c](sigint_ui.c), [survey.inc](survey.inc), [watch_core.h](watch_core.h) |
| Receiver and graphs | [sa_core.c](sa_core.c), [plot.c](plot.c), [waterfall.c](waterfall.c) |
| Build settings and board support | [Makefile](Makefile), [F303 board](NANOVNA_STM32_F303/), [memory layout](STM32F303xC.ld) |
| Card updates, simulator and tests | [fw_update.c](fw_update.c), [tools](tools/), [simulator](tools/sa_sim.py) |
| External code | [Dependencies](.gitmodules), [FatFs](FatFs/), [source and notices](#source-and-notices) |

## Build the release

Use Linux or Ubuntu under Windows Subsystem for Linux (WSL) with Git, GNU Make, Python 3, a Python virtual environment, and Arm bare-metal GCC **14.2.1** with matching binutils, newlib-nano and nano.specs. Use an empty checkout. The following commands build and test offline after fetching dependencies. They never open a receiver.

```sh
git clone --branch v2.0.0-beta.1 https://github.com/Radio-Recce/radio-recce-sa.git
cd radio-recce-sa
git submodule update --init ChibiOS tinySA
python3 -m venv .venv
. .venv/bin/activate
python3 -m pip install pyelftools==0.33 unicorn==2.1.4 Pillow==13.0.0
arm-none-eabi-gcc -dumpfullversion
```

Check that the compiler prints **14.2.1**. Bring in the original receiver headers using the pinned tinySA source and check all 19 hashes before building.

```sh
set -e
while read -r digest name; do cp "tinySA/$name" "./$name"; done < tools/receiver-headers.sha256
sha256sum -c tools/receiver-headers.sha256
export SOURCE_DATE_EPOCH=1797940800
make -j6 TARGET=F303 SA_TIME_LAB=3 GIT_VERSION=v1.4-RR572 SD_STEM=RR572 sd-package
python3 -B tools/firmware_budget.py build --reserve 5120
python3 -B tools/test_sd_update.py build/tinySA4.elf build/package/RadioRecceSA-RR572.zip
python3 -B tools/test_selftest_screen.py build/tinySA4.elf
sha256sum build/tinySA4.bin build/package/RR572.bin build/package/RadioRecceSA-RR572.zip
```

Use only **build/package/RR572.bin** for installation. The intermediate **build/tinySA4.bin** lacks the final integrity check (CRC). The application is 240,564 bytes. Its partition has 5,196 bytes left. Never use a full-chip erase. Compare SHA-256 values before considering an image equivalent to the published one. Toolchain and compression library differences can affect output.

```text
6b966373b95327e5fc0db34d0a7e6bdcd8834107b974472f4e06e55c60fddfb1  build/tinySA4.bin
c0928e16a1c1b5af8a5a53117118bc0716be3c9f636e35b6218082785624a7d2  build/package/RR572.bin
8c39a24954289d4e363e1299c3f12f9264121e1acce0dd6b22244a15b5783ab4  build/package/RadioRecceSA-RR572.zip
```

The update test exercises the linked ARM checks against simulated card sectors. It stops before the flash writer. The screen test checks Day and Night in both orientations. Neither is a physical RF test.

## Source and notices

This 22 December 2026 snapshot contains the Radio Recce SA modifications for the six-task interface, surveys, comparisons, Watch, Hunt, Spectrum, USB handling, storage, receiver state and self-test display. The release uses a clean public history. The application code corresponds to the RR572 firmware revision fc674d5. Build output is verified by hash.

- [Original tinySA sources](https://github.com/erikkaashoek/tinySA/tree/f38c7d75db1f38bee05df9c418efb8d3890309e8) supply the unchanged Si446x receiver headers, configuration and patch data listed in [the hash manifest](tools/receiver-headers.sha256). Their original Silicon Laboratories notices remain in those files. The tinySA submodule pins this reference for the headers.
- [ChibiOS](https://github.com/edy555/ChibiOS/tree/0cfe7f528599d634c7e77b27984b24b9ad0c4d4c) is pinned separately. See its license.txt and individual source notices.
- [FatFs](FatFs/ff.c) retains ChaN's copyright, conditions and disclaimer.
- B612 Mono and Barlow Semi Condensed are included with their [B612](tools/sigint_assets/fonts/OFL-B612.txt) and [Barlow](tools/sigint_assets/fonts/OFL-Barlow.txt) SIL Open Font License notices. The build uses the checked-in glyphs. Font and logo generation tools are included for maintainers.
- See [COPYING](COPYING) and the original file notices for licensing and warranty terms.
