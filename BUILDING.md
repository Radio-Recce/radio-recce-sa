# Build Radio Recce SA 2.0 Beta 2

The radio reports this release as `RR580-SAT3`. The original build commands below produce `RadioRecceSA-RR580.zip`. The public download `RadioRecce-SA-2.0-Beta-2.zip` contains the same bytes and has the same SHA-256. Only the ZIP name on the first line of the download check file changed.

**Target models are ZS405 and ZS406 only. Do not install on the ZS407 or tinySA Basic.**

Use Linux or Ubuntu under WSL with Git, GNU Make, Python 3, a Python virtual environment, and Arm bare-metal GCC **14.2.1** with matching binutils, newlib-nano and nano.specs. Start in the root of a clean Git checkout of the RR580 source. GitHub source archives lack the submodule pointers needed by these commands. The following commands build and test offline after fetching dependencies. They never open a receiver.

```sh
set -e
git submodule update --init ChibiOS tinySA
test "$(git -C ChibiOS rev-parse HEAD)" = 0cfe7f528599d634c7e77b27984b24b9ad0c4d4c
test "$(git -C tinySA rev-parse HEAD)" = f38c7d75db1f38bee05df9c418efb8d3890309e8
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
export SOURCE_DATE_EPOCH=1798580884
make -j6 TARGET=F303 SA_TIME_LAB=3 GIT_VERSION=v1.4-RR580 SD_STEM=RR580 sd-package
python3 -B tools/firmware_budget.py build --reserve 5120
python3 -B tools/test_sd_update.py build/tinySA4.elf build/package/RadioRecceSA-RR580.zip
python3 -B tools/test_selftest_screen.py build/tinySA4.elf
sha256sum build/tinySA4.bin build/package/RR580.bin build/package/RadioRecceSA-RR580.zip
```

The build creates an unsealed intermediate and a separate package with a completed CRC. Install only the packaged image. The application is 240,560 bytes. Its partition has 5,200 bytes left. Never use a full-chip erase. Compare SHA-256 values before considering an image equivalent to the tested package. Toolchain and compression library differences can affect output.

```text
f3463477ca0a14907d433d4d262ad88d6f9d2771268d7c1c30390c009de04ce9  build/tinySA4.bin
9423c79cb966790b3d64385a7787db0cb754365baa64667a4dfa690b38286290  build/package/RR580.bin
410d370d1ccadc96ab52dcc71b172eada3b771b8d985ea19092d9f6ed6ad9e42  build/package/RadioRecceSA-RR580.zip
```

The update test exercises the linked ARM checks against simulated card sectors. It stops before the flash writer. The screen test checks the self-test results in Normal and Night modes in both orientations. Neither is a physical RF test.

## Where to find the code

The top level follows the [tinySA project](https://github.com/erikkaashoek/tinySA). The build uses these paths directly. The two board directories reflect the original project. RR580 builds only for **F303**.

| If you’re looking for | Start with |
| --- | --- |
| Installer instructions and handheld controls | [Installation](docs/Install-Radio-Recce-SA.md) and [handheld guide](docs/Use-your-radio.md) |
| Startup and USB commands | [main.c](main.c), [sa_cmd.c](sa_cmd.c) |
| Screen controls, surveys and Watch | [ui.c](ui.c), [sigint_ui.c](sigint_ui.c), [survey.inc](survey.inc), [watch_core.h](watch_core.h) |
| Receiver and graphs | [sa_core.c](sa_core.c), [plot.c](plot.c), [waterfall.c](waterfall.c) |
| Build settings and board support | [Makefile](Makefile), [F303 board](NANOVNA_STM32_F303/), [memory layout](STM32F303xC.ld) |
| Card updates, simulator and tests | [fw_update.c](fw_update.c), [tools](tools/), [simulator](tools/sa_sim.py) |
| External code | [Dependencies](.gitmodules), [FatFs](FatFs/), [source and notices](#source-and-notices) |

## Source and notices

This 29 December 2026 snapshot contains the Radio Recce SA modifications for the six-task interface, three display modes, surveys, comparisons, Watch, Hunt, Spectrum, USB handling, storage, receiver protection and self-test display. The release uses a clean public history. The application code corresponds to the RR580 firmware revision 327dbc8. Build output is verified by hash.

- [Original tinySA sources](https://github.com/erikkaashoek/tinySA/tree/f38c7d75db1f38bee05df9c418efb8d3890309e8) supply the unchanged Si446x receiver headers, configuration and patch data listed in [the hash manifest](tools/receiver-headers.sha256). Their original Silicon Laboratories notices remain in those files. The tinySA submodule pins this reference for the headers.
- [ChibiOS](https://github.com/edy555/ChibiOS/tree/0cfe7f528599d634c7e77b27984b24b9ad0c4d4c) is pinned separately. See its license.txt and individual source notices.
- [FatFs](FatFs/ff.c) retains ChaN's copyright, conditions and disclaimer.
- B612 Mono and Barlow Semi Condensed are included with their [B612](tools/sigint_assets/fonts/OFL-B612.txt) and [Barlow](tools/sigint_assets/fonts/OFL-Barlow.txt) SIL Open Font License notices. The build uses the checked-in glyphs. Font and logo generation tools are included for maintainers.
- See [COPYING](COPYING) and the original file notices for licensing and warranty terms.
