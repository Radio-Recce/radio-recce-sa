# Radio Recce SA

**[SIGINT for Mere Mortals](https://radiorecce.com/sa/)** · [Try the simulator](https://radiorecce.com/simulator/) · [Field guides](https://radiorecce.com/guides/) · [Report a problem](https://github.com/Radio-Recce/radio-recce-sa/issues/new/choose)

Find out which frequencies are busy, watch a few channels, or see what changed since your last visit. Radio Recce SA replaces the software on your tinySA. Once installed, it works without a phone or computer.

**Check your model first.** On the original software, tap **CONFIG > VERSION**.

- **ZS405 or ZS406** · [Install Radio Recce SA](docs/Install-Radio-Recce-SA.md) or [download Beta 2](https://github.com/Radio-Recce/radio-recce-sa/releases/tag/v2.0.0-beta.2). The file name includes **RR580**, the version number.
- **ZS407 or tinySA Basic** · **Do not install.** Keep the original software. [What happened when we tested two ZS407s](docs/receiver-checks.md#why-the-zs407-is-on-hold)
- **Unsure?** Stop here. The installer can accept the wrong model. [Try it in your browser](https://radiorecce.com/simulator/) without changing your radio.

| Pick a task | See which frequencies were active |
| :---: | :---: |
| ![Home with Survey, Watch, Hunt, Compare, Spectrum and Settings](docs/images/home.png) | ![Survey result showing 20 active checks out of 25](docs/images/survey-results.png) |

*RR580 screens with simulated readings.* The frequency shows **80%** because it reached the activity level on **20 of 25 checks**. Short signals can come and go between checks, so the percentage can’t tell you how long someone transmitted.

## What would you like to do?

| I want to… | Start here |
| --- | --- |
| See what's busy | [Run my first survey](docs/Use-your-radio.md#run-a-survey) |
| Understand a number like −75 dBm | [Read the results](docs/Use-your-radio.md#read-the-results) |
| Keep an eye on a few frequencies | [Watch channels](docs/Use-your-radio.md#watch-channels) |
| See if a signal is getting stronger | [Use Hunt](docs/Use-your-radio.md#compare-signal-strength-with-hunt) |
| See what changed since last time | [Compare two surveys](docs/Use-your-radio.md#compare-two-surveys) |
| Look back at a signal that just disappeared | [Pause Spectrum](docs/Use-your-radio.md#review-a-brief-signal) |
| Find my recordings or copy them to a computer | [Find saved files](docs/Understand-results-and-files.md#files-and-usb) |

[All guides](docs/README.md) · [Check the radio before and after an update](docs/receiver-checks.md) · [Restore the original software](docs/Install-Radio-Recce-SA.md#go-back-to-the-original-software)

## Before you connect an antenna

Keep transmitters, powered antenna feeds and signals of unknown strength disconnected. The radio may react too late to protect itself. Check the [manufacturer's input limits](https://tinysa.org/wiki/pmwiki.php?n=TinySA4.Specification).

We tested one ZS405 and one ZS406. Both passed their built-in checks twice. We haven't independently verified accuracy or protection from strong signals. Outdoor testing of Hunt is still open. A stronger reading alone can't tell you distance or direction.

**Auto ID** suggests a possible signal type. It can't identify a person or read a message. **Check signal** looks for signs that the radio itself produced a peak. Both features are experimental.

## For developers

[Find your way around the source](BUILDING.md#where-to-find-the-code) · [Build and verify RR580](BUILDING.md) · [Source and notices](BUILDING.md#source-and-notices)

Radio Recce SA is an independent modification of [Erik Kaashoek’s tinySA firmware](https://github.com/erikkaashoek/tinySA), with upstream contributions from edy555, hugen79, cho45, DiSlord and others. The tinySA name belongs to its respective owner. Please report beta issues here.

The firmware is distributed under the [GNU GPL version 3 or later](COPYING), without warranty.
