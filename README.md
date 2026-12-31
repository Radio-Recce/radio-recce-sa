# Radio Recce SA

**[RadioRecce.com](https://radiorecce.com/) · [YouTube](https://www.youtube.com/@radiorecce) · [Follow on X](https://x.com/RadioRecce)**

**ZS405 and ZS406 only. Do not install on ZS407 or tinySA Basic.**

> **Install and use this beta at your own risk.** You could lose saved work, damage the radio, or leave it unable to start. Back up your files and settings first. We provide no warranty and limit liability as described in the [license](https://github.com/Radio-Recce/radio-recce-sa/blob/main/COPYING#L589-L618), where the law allows.

[![Download Latest Beta for ZS405 and ZS406](docs/images/download-latest-beta.svg)](https://github.com/Radio-Recce/radio-recce-sa/releases/tag/v2.0.0-beta.2)

[Installation guide](docs/Install-Radio-Recce-SA.md) · [Why the ZS407 is on hold](docs/receiver-checks.md#why-the-zs407-is-on-hold)

**[SIGINT for Mere Mortals](https://radiorecce.com/sa/)** · [Try the simulator](https://radiorecce.com/simulator/) · [Field guides](https://radiorecce.com/guides/) · [Report a problem](https://github.com/Radio-Recce/radio-recce-sa/issues/new/choose)

Find out which frequencies are busy, watch a few channels, or see what changed since your last visit. Radio Recce SA replaces the software on your tinySA. Once installed, it works without a phone or computer.

**Check your model first.** On the original software, tap **CONFIG > VERSION**. If you can't confirm your model, stop. The installer can accept the wrong model.

The current download is **Radio Recce SA 2.0 Beta 2**. [Check the version on your radio](docs/Install-Radio-Recce-SA.md#6-check-that-it-worked).

| Pick a task | See which frequencies were active |
| :---: | :---: |
| ![Home with Survey, Watch, Hunt, Compare, Spectrum and Settings](docs/images/home.png) | ![Survey result showing 20 active checks out of 25](docs/images/survey-results.png) |

*Beta 2 screens with simulated readings.* The frequency shows **80%** because it reached the activity level on **20 of 25 checks**. Short signals can come and go between checks, so the percentage can’t tell you how long someone transmitted.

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

## How we use AI

Artificial intelligence plays a significant role in the development of Radio Recce. We use AI tools to write and review code, explore technical approaches, troubleshoot problems, develop documentation and automate testing.

Human judgment, experience, hands-on experimentation and field testing remain essential parts of the development process.

## For developers

[Find your way around the source](BUILDING.md#where-to-find-the-code) · [Build and verify Beta 2](BUILDING.md) · [Source and notices](BUILDING.md#source-and-notices)

Radio Recce SA is an independent modification of [Erik Kaashoek’s tinySA firmware](https://github.com/erikkaashoek/tinySA), with upstream contributions from edy555, hugen79, cho45, DiSlord and others. The tinySA name belongs to its respective owner. Please report beta issues here.

The firmware is distributed under the [GNU GPL version 3 or later](COPYING), without warranty.
