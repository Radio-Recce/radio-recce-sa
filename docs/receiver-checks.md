# Check your radio before and after an update

**ZS405 or ZS406?** [Run the built-in test](#before-and-after-an-update) before changing any settings. Keep a photo so you can compare the results afterward.

**ZS407 or tinySA Basic? Do not install Beta 2.** Keep the original software.

[Installation steps](Install-Radio-Recce-SA.md) · [All guides](README.md)

## Why the ZS407 is on hold

Two ZS407 radios had the same problem. They could pick up a known test signal. When we switched on the part that boosts weak signals (the amplifier), the signal nearly disappeared.

The replacement radio passed its first tests. After the problem appeared, we put back the original software and calibration settings. The problem remained.

We don't know what caused it or how common it is. We haven't confirmed a faulty part. We're checking how the software turns the amplifier on and off, how it reduces strong signals and what happens when a command fails. These checks can't tell us whether the hardware is protected.

**Keep the original software on your ZS407.** If you've seen a failure, save the test numbers, exact messages and software versions. Please don't install this beta to try to reproduce the problem.

## Before and after an update

1. Save your work. Photograph the version screen and write down the start and stop frequencies. The test can change your range.
2. Switch the radio off. Remove the antenna and all other connections to the two round sockets. Join **CAL** to **RF** on this radio with the short screw-on cable. Turn it back on.
3. On the original software tap **CONFIG > SELF TEST**. On Radio Recce SA, use the wide screen layout and tap **Settings > RF calibration > Self test > Run self test**.
4. Follow the prompts. Photograph the results before closing the screen. **All 14 lines must say Pass**, including 10 and 14. “Self test complete” only means the test ended.
5. If everything passed, follow the [installation steps](Install-Radio-Recce-SA.md#2-keep-a-way-back). After installing, repeat the test with the same cable. Compare the results with your first photo. After a pass, switch off, remove the cable and select your original range when you turn the radio back on.

**Saw Fail, Critical, Waiting or an unclear result?** Stop. Switch off and check the cable. Repeat with a cable you know works. If the problem remains, keep both photos. Don't install an update, erase calibration or rely on new readings until you know why the test failed.

## What we verified

One ZS405 and one ZS406 running Radio Recce SA 2.0 Beta 2 each passed all 14 internal tests twice, including a repeat after restart. We also checked each receiver's own 30 MHz reference through the jumper with the input amplifier off. We compared 20 readings with the reference on and six with it off. On each receiver, even the weakest reading with the reference on was more than 40 dB stronger than the strongest nearby reading with it off.

These checks show that both test units responded to a known change. They cannot certify absolute accuracy, sensitivity, overload protection or the condition of another receiver. A self-test is separate from level calibration.

We also verified Home Help, Back and all three display modes on both test units indoors. The Sunlight setting survived a restart. Direct sunlight visibility still needs an outdoor check.

## Can I trust a peak?

A peak may come from an outside signal, interference or the receiver itself. The experimental [Check signal](Use-your-radio.md#check-signal) action gives one clue. Even a real signal can give **Inconclusive**. The jumper check above used separate computer measurements and does not establish how accurately the handheld classifies peaks.

Keep transmitters, powered feeds and sources of unknown strength disconnected. Automatic attenuation can react only after a reading. If the screen freezes or shows **RF error**, disconnect the RF feed, switch off and keep a record of the fault. Avoid further measurements until you have resolved it.

## Earlier tests

<details>
<summary>Test results from older software versions</summary>


| Test build | Evidence |
| --- | --- |
| 2.0 Beta 1 (build 572) | One ZS405 and one ZS406 each passed all 14 internal checks twice. This tells us how those two units performed. |
| RR573 and RR576 | We checked 889.8 MHz on the same ZS406 with both radio ports empty. Across 20 accepted sweeps on each version we found no steady peak strong enough to judge. An open input can still pick up nearby signals. |
| RR573 with CAL connected to RF | On the same ZS406, the built-in 30 MHz signal stayed within a 0.5 dB range across 20 checks. It dropped by more than 43 dB when switched off. The experimental computer check did not flag it as a false peak. |
| RR576 on one ZS406 | All 14 internal tests passed before and after the update. The median reading for the same 30 MHz signal changed by 0.09 dB. The settings and calibration data stayed unchanged. |
| RR576 with an external antenna | None of 40 sweeps on the ZS406 showed a peak strong enough to classify near 889.8 MHz. We still cannot explain the earlier peak on a ZS407. |
| RR575 and RR576 in simulation | The software starts with the amplifier switched out, reduces the input level and turns off the calibration signal. We also tested how it handles failed commands and a lost USB connection. We have yet to measure how the physical switches respond. |

These later changes are outside Beta 1. Software cannot protect the receiver before it starts or guarantee that a strong input is safe. Follow the [manufacturer's input limits](https://tinysa.org/wiki/pmwiki.php?n=TinySA4.Specification).

</details>
