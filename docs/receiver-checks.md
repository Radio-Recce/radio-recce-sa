# Receiver checks and known limits

Updated 29 December 2026

**ZS407 owners should keep the factory firmware.** Two ZS407 receivers had trouble measuring a known signal with the input amplifier switched on. The replacement passed its original checks, then failed later. Restoring its original firmware and calibration did not clear the fault. We still don't know the cause or how often it happens.

## Before changing a ZS405 or ZS406

1. Write down the model, hardware revision and factory firmware version.
2. Run the [factory self-test](FLASHING-RR572.md#1-check-the-receiver-before-changing-anything) before changing any settings or calibration. Keep a photo of the results.
3. Stop if a result fails, says **Critical** or is unclear. An update cannot be relied on to fix a failed receiver.
4. After an update, repeat the same test with the same cable. If anything gets worse, stop and keep both sets of results.

## What we tested

| Version | Evidence |
| --- | --- |
| Beta 1 (RR572) | One ZS405 and one ZS406 each passed all 14 internal checks twice. This tells us how those two units performed. |
| RR573 and RR576 | We checked 889.8 MHz on the same ZS406 with both radio ports empty. Across 20 accepted sweeps on each version we found no steady peak strong enough to judge. An open input can still pick up nearby signals. |
| RR573 with CAL connected to RF | On the same ZS406, the built-in 30 MHz signal stayed within a 0.5 dB range across 20 checks. It dropped by more than 43 dB when switched off. The experimental computer check did not flag it as a false peak. |
| RR576 on one ZS406 | All 14 internal tests passed before and after the update. The median reading for the same 30 MHz signal changed by 0.09 dB. The settings and calibration data stayed unchanged. |
| RR576 with an external antenna | None of 40 sweeps on the ZS406 showed a peak strong enough to classify near 889.8 MHz. We still cannot explain the earlier peak on a ZS407. |
| RR575 and RR576 in simulation | The software starts with the amplifier switched out, reduces the input level and turns off the calibration signal. We also tested how it handles failed commands and a lost USB connection. We have yet to measure how the physical switches respond. |

These later changes are outside Beta 1. Software cannot protect the receiver before it starts or guarantee that a strong input is safe. Follow the [manufacturer's input limits](https://tinysa.org/wiki/pmwiki.php?n=TinySA4.Specification).

## Can I trust a peak?

A peak can come from a real signal, the receiver itself or a second copy of a strong signal. The [tinySA Ultra guide](https://tinysa.org/wiki/pmwiki.php?n=TinySA4.Ultra) explains why the built-in filter can struggle with brief or wide signals.

We are testing two checks on a computer using saved readings. One looks for a peak that changes when we reduce the input level. The other looks for two peaks that repeatedly rise and fall together at a spacing expected for that receiver model.

Neither check can prove where a signal came from. **Inconclusive** means we need more evidence. The checks keep the original readings intact. There is no Check Signal button on the handheld yet.
