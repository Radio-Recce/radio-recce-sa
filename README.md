# Radio Recce SA

Community firmware for the tinySA Ultra and Ultra+. The Home screen has six choices. Survey finds activity over time, Watch checks up to eight frequencies, Hunt follows one signal's strength, Compare shows changes between surveys, Spectrum shows the live trace and waterfall, and Settings controls the receiver.

**[Start here. Install Beta 1 and keep a way back to factory firmware](docs/FLASHING-RR572.md)**

[Download Beta 1](https://github.com/Radio-Recce/radio-recce-sa/releases/tag/v2.0.0-beta.1) · [Handheld guide](docs/SA-2.md) · [Build from source](BUILDING.md) · [Report a problem](https://github.com/Radio-Recce/radio-recce-sa/issues/new/choose)

## Beta 1 compatibility

This release is **RR572-SAT3**. Use **RadioRecceSA-RR572.zip** for all listed models. It includes the application, Help pages and logo. The GitHub source archives omit the compiled firmware and submodule contents.

| Receiver | Evidence for this release |
| --- | --- |
| ZS405 Ultra | USB update verified. Passed all 14 internal self-tests before and after repeatability checks. |
| ZS406 Ultra+ | Same checks passed on the physical receiver. |
| ZS407 Ultra+ | Provisional. Earlier RR570 ran on this model. RR572 has simulator coverage only. Physical confirmation is pending. |

There is no tinySA Basic build. Run the original self-test **before** changing firmware, settings or calibration. Stop if any result fails or is unclear. The [flashing guide](docs/FLASHING-RR572.md) covers backups, USB and card installation, verification and recovery.

## What the results mean

A percentage counts completed checks that met the activity criteria. Short bursts can fall between checks. Automatic signal labels are experimental pattern matches. They cannot establish the sender or decode messages. A stronger reading alone cannot establish distance or direction. See [how surveys work](docs/SA-2.md#how-surveys-work).

Keep transmitters, powered antenna feeds and sources of unknown strength disconnected. Automatic gain changes cannot guarantee input protection. Follow the [manufacturer's limits](https://tinysa.org/wiki/pmwiki.php?n=TinySA4.Specification). Independent checks of overload protection, switching timing and absolute accuracy remain open. Directional Hunt still needs outdoor validation.

## Origin and license

Radio Recce SA is an independent modification of [Erik Kaashoek's tinySA firmware](https://github.com/erikkaashoek/tinySA), with contributions upstream from edy555, hugen79, cho45, DiSlord and others. The tinySA name belongs to its respective owner. Please submit beta issues here.

The firmware is distributed under the [GNU GPL version 3 or later](COPYING), without warranty. See [source and notices](BUILDING.md#source-and-notices) for the modifications, dependency revisions and third-party terms.
