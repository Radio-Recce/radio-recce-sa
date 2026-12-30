# Receiver checks and known limits

**RR580 is for the tinySA Ultra ZS405 and Ultra+ ZS406 only. Do not install on the ZS407 or tinySA Basic.** Two ZS407 units had trouble measuring a known signal with the input amplifier on. The cause is unresolved. Keep the factory firmware on the ZS407.

## Why the ZS407 is on hold

We saw the same symptom on two ZS407 receivers. With the input amplifier switched on, a known signal became too weak to measure reliably. The replacement passed its initial factory checks. When it later failed, restoring its original firmware and calibration did not clear the fault.

We have not identified a failed component or established whether hardware, firmware or conditions at the antenna contributed. Two receivers cannot tell us how common this is.

We now record a factory self-test before changing a receiver and repeat it after the update. We also check how the software starts the amplifier, sets the input level and handles errors. Those checks cannot prove the hardware is protected. We are keeping the ZS407 out of the beta while we investigate.

**If you own a ZS407, keep the factory firmware.** If you already saw a failure, save the test numbers, exact messages and firmware versions. Please do not install this beta to reproduce it.

## Before and after an update

1. Record the model, hardware revision and firmware. Save open work and note your sweep limits. **Leaving self-test resets the live sweep to the model's default range.** Select your original range again afterward.
2. With power off, disconnect the antenna and all other RF connections. Connect **CAL** directly to **RF** on the same receiver with a short SMA jumper. Leave it connected through the test.
3. Before changing firmware, settings or calibration, run the factory **CONFIG > SELF TEST**. On Radio Recce SA, use landscape and open **Settings > RF calibration > Self test > Run self test**. Let it run. If it pauses, note the message and follow the prompt.
4. Photograph the results before dismissing them. **Self test complete** means the sequence ended. Check that all 14 rows say **Pass**, including tests 10 and 14. Stop on **Fail**, **Critical**, **Waiting** or any unreadable result. Check the jumper before repeating with a known-good cable. Do not erase calibration to clear a failure.
5. After a clean baseline, follow the [installation and recovery guide](FLASHING-RR580.md). Repeat the test with the same jumper and compare all rows. If a result gets worse, stop and keep both records. When finished, dismiss the results, switch off and remove the jumper before connecting an antenna.

## What we verified

One ZS405 and one ZS406 running RR580 each passed all 14 internal tests twice, including a repeat after restart. We also checked each receiver's own 30 MHz reference through the jumper with the input amplifier off. We compared 20 readings with the reference on and six with it off. On each receiver, even the weakest reading with the reference on was more than 40 dB stronger than the strongest nearby reading with it off.

These checks show that both test units responded to a known change. They cannot certify absolute accuracy, sensitivity, overload protection or the condition of another receiver. A self-test is separate from level calibration.

We also verified Home Help, Back and all three display modes on both test units indoors. The Sunlight setting survived a restart. Direct sunlight visibility still needs an outdoor check.

## Can I trust a peak?

A peak may come from an outside signal, interference or the receiver itself. The experimental [Check signal](SA-2.md#check-signal) action gives one clue. Even a real signal can give **Inconclusive**. The jumper check above used separate computer measurements and does not establish how accurately the handheld classifies peaks.

Keep transmitters, powered feeds and sources of unknown strength disconnected. Automatic attenuation can react only after a reading. If the screen freezes or shows **RF error**, disconnect the RF feed, switch off and keep a record of the fault. Avoid further measurements until you have resolved it.

## Earlier tests

| Version | Evidence |
| --- | --- |
| RR572 | One ZS405 and one ZS406 each passed all 14 internal checks twice. This tells us how those two units performed. |
| RR573 and RR576 | We checked 889.8 MHz on the same ZS406 with both radio ports empty. Across 20 accepted sweeps on each version we found no steady peak strong enough to judge. An open input can still pick up nearby signals. |
| RR573 with CAL connected to RF | On the same ZS406, the built-in 30 MHz signal stayed within a 0.5 dB range across 20 checks. It dropped by more than 43 dB when switched off. The experimental computer check did not flag it as a false peak. |
| RR576 on one ZS406 | All 14 internal tests passed before and after the update. The median reading for the same 30 MHz signal changed by 0.09 dB. The settings and calibration data stayed unchanged. |
| RR576 with an external antenna | None of 40 sweeps on the ZS406 showed a peak strong enough to classify near 889.8 MHz. We still cannot explain the earlier peak on a ZS407. |
| RR575 and RR576 in simulation | The software starts with the amplifier switched out, reduces the input level and turns off the calibration signal. We also tested how it handles failed commands and a lost USB connection. We have yet to measure how the physical switches respond. |

These later changes are outside Beta 1. Software cannot protect the receiver before it starts or guarantee that a strong input is safe. Follow the [manufacturer's input limits](https://tinysa.org/wiki/pmwiki.php?n=TinySA4.Specification).
