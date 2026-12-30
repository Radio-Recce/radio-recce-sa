# Radio Recce SA

**[SIGINT for Mere Mortals](https://radiorecce.com/sa/)** · [Try the simulator](https://radiorecce.com/simulator/) · [Field guides](https://radiorecce.com/guides/) · [Report a problem](https://github.com/Radio-Recce/radio-recce-sa/issues/new/choose)

Which radio frequencies are busy here? What’s changed since yesterday? Radio Recce SA helps you answer those questions with a tinySA Ultra or Ultra+. It replaces the software on the handheld and works without a phone or computer once installed.

**Do not install on ZS407 or tinySA Basic.** Keep the factory firmware on those models. Confirm the exact model yourself before updating. The installer may accept the wrong Ultra variant. [See what we tested and why](docs/receiver-checks.md).

[**Install RR580 on ZS405 or ZS406**](docs/FLASHING-RR580.md) · [Download files](https://github.com/Radio-Recce/radio-recce-sa/releases) · [Run your first survey](docs/SA-2.md#run-a-survey)

| Pick a task | See which frequencies were active |
| :---: | :---: |
| ![Home with Survey, Watch, Hunt, Compare, Spectrum and Settings](docs/images/home.png) | ![Survey result showing 20 active checks out of 25](docs/images/survey-results.png) |

*RR580 screens with simulated readings.* The frequency shows **80%** because it reached the activity level on **20 of 25 checks**. Short signals can come and go between checks, so the percentage can’t tell you how long someone transmitted.

## Will it work on my receiver?

Look under **CONFIG > VERSION** on the original firmware. **Stop if you have a tinySA Basic or can’t confirm your model.**

| Model | RR580 status |
| --- | --- |
| Ultra ZS405 and Ultra+ ZS406 | One of each model passed USB installation, two rounds of all 14 internal tests and a 30 MHz reference check. |
| Ultra+ ZS407 | **Do not install.** We are investigating failures with the input amplifier switched on. |

**Before you install**, run the factory self-test and back up your settings and files. If a check fails or you can’t read the result, stop. The [installation guide](docs/FLASHING-RR580.md) walks you through the checks, the update and how to go back.

Under **RR580 > Assets**, choose **RadioRecceSA-RR580.zip** and **RR580.sha256**. The ZIP includes the update, on-screen Help and logo. The two **Source code** downloads are for developers. After installation, look for **RR580-SAT3** under **Settings > Device > About device**.

## What would you like to do?

| Question | Start here |
| --- | --- |
| Which frequencies are busy? | [Survey](docs/SA-2.md#run-a-survey) checks a range for a set time. |
| How often do these signals come back? | [Watch](docs/SA-2.md#watch-channels) checks up to eight frequencies. |
| Is this signal getting stronger? | [Hunt](docs/SA-2.md#compare-signal-strength-with-hunt) compares the latest reading with the strongest so far. |
| What changed since my last visit? | [Compare](docs/SA-2.md#compare-two-surveys) shows how two surveys differ. |
| What’s happening right now? | [Spectrum](docs/SA-2.md#live-spectrum) shows a live graph. Pause to look back or [record readings](docs/SA-2.md#record-a-range) to the card. |
| Where do I change the clock or find files? | [Settings](docs/SA-2.md#start-here) includes the clock, display and [storage](docs/SA-2.md#files-and-recovery). |

Open the [handheld guide](docs/SA-2.md) for step-by-step instructions and a [plain-language guide to the numbers](docs/SA-2.md#read-the-results). The website simulator uses sample data and may show different controls from this beta.

## Before you connect an antenna

Keep transmitters, powered antenna feeds and signals of unknown strength disconnected. Automatic adjustments can’t guarantee protection. Check the [manufacturer’s input limits](https://tinysa.org/wiki/pmwiki.php?n=TinySA4.Specification).

We still need independent checks of accuracy, overload protection and how quickly the receiver switches settings. Outdoor testing of directional Hunt is also pending. Strength alone can’t tell you distance or direction. [Auto ID](docs/SA-2.md#check-a-signal-with-auto-id) suggests possible signal types. It can’t identify a sender or decode a message.

[Check signal](docs/SA-2.md#check-signal) is experimental. An inconclusive result can occur even with a known signal.

## For developers

[Find your way around the source](BUILDING.md#where-to-find-the-code) · [Build and verify RR580](BUILDING.md) · [Source and notices](BUILDING.md#source-and-notices)

Radio Recce SA is an independent modification of [Erik Kaashoek’s tinySA firmware](https://github.com/erikkaashoek/tinySA), with upstream contributions from edy555, hugen79, cho45, DiSlord and others. The tinySA name belongs to its respective owner. Please report beta issues here.

The firmware is distributed under the [GNU GPL version 3 or later](COPYING), without warranty.
