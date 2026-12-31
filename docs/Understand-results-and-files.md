# Understand results and saved files

For **ZS405 and ZS406** running Radio Recce SA 2.0 Beta 2. Do not install on ZS407 or tinySA Basic. [Use your radio](Use-your-radio.md) · [All guides](README.md)

- [Which survey should I choose?](#survey-options)
- [How often did the radio hear a signal?](#understand-the-counts)
- [How do I keep earlier results?](#protect-earlier-results)
- [What changed since my last survey?](#compare-results)
- [Which channel was busier?](#watch-exercise)
- [Why are there two log files?](#watch-log-dates)
- [Which files should I copy?](#files-and-usb)
- [What if a file is missing?](#recovery)

## Survey options

| Choose | How it works |
| --- | --- |
| All ranges | **Quick** visits each range once, **Standard** twice and **Long** six times. Allow about five seconds per visit plus time to finish the sweep. The top three ranges update after each visit. |
| One range | Pick a preset. The live Spectrum limits stay unchanged. |
| Custom range | Enter the lower and upper frequencies, then **Choose duration**. Edits change Spectrum immediately, even if you leave the survey setup. |
| Spectrum range | Check the limits shown on the button. Clear offsets and multiple windows first. The saved survey reopens as **Custom range** with the same limits. |
| Find in range | Available from Watch and Hunt. This uses the same place in memory as a single-range survey. Save earlier work when prompted. |

For a single range, choose **30 Sec**, **1 min**, **5 min**, **Custom time** or **Until stopped**. Custom time runs from one second to 99 minutes 59 seconds. The receiver remembers your choice until power-off. A timed run finishes the sweep in progress.

Tap a live row to pause and inspect it. **Back** restores the earlier running or paused state. **Home** pauses a survey. Tap **Continue survey** to return. Ending early keeps completed checks. For **Until stopped**, **Stop** completes the run if at least one check finished. A limit of ten million checks ends the run as partial. Saving is manual.

### Understand the counts

One **check** is one complete pass across a range. The radio measures 301 points on each pass. A narrow range puts the points closer together. If the radio needs a pass to settle, it leaves that first pass out.

For example, **UHF Wide** covers 400 to 512 MHz. **UHF LMR** covers 450 to 470 MHz. Both include 460 MHz, but the radio visits them at different times. The results can differ.

### How strong does a signal need to be?

The **cutoff** is the weakest signal the survey counts as active. The radio sets it on the first complete pass. It usually starts at −80 dBm. In a noisy range, it can be higher. Changing the Watch cutoff has no effect on Survey.

| Background on the first pass | What counts as active |
| --- | --- |
| −95 dBm | −80 dBm or stronger |
| −85 dBm | −75 dBm or stronger |

To get the background, put the readings in order from weakest to strongest and take the middle one. The cutoff is 10 dB above that reading or −80 dBm, whichever is higher. **Typical background** on the details page averages those middle readings across all completed passes.

### What do the labels mean?

| Reading | Interpretation |
| --- | --- |
| 2 of 28 checked partial | The survey ended early. Only two ranges had a completed check. |
| No data | No check finished. |
| 0 of 5 | Five checks finished and none reached the cutoff. |
| Less than 1% | At least one check reached the cutoff, but rounding would hide it. |
| Repeated or Worth checking | A weaker peak repeatedly stood out below the cutoff. Its appearances add no active checks. |

A single range shows up to 24 results, with active ones first. **Repeated** means a weaker peak kept standing out. Interference can do this too.

<details>
<summary>How the radio decides a peak is repeated</summary>

The same point must stand out on at least three of ten consecutive checks. It must be at least 16 dB above the range background and 10 dB above the middle of the nearby readings.

</details>

**Report** counts each sweep once if any point was active. Several points may qualify together, and adjacent peaks can share a row. Use the report for a range total and individual rows for frequency counts. In **All ranges**, the report counts checked and unchecked presets. Saved surveys retain start time, check counts and early endings. Keep separate notes on pauses and elapsed time.

### Protect earlier results

- **Repeat survey** starts a separate run of the same range. **Save & start** saves the previous result before starting. **Discard & start** replaces it. **Cancel** keeps it.
- Opening a file over unsaved work offers **Save & open**, **Discard & open** or **Cancel**. If saving fails, the current survey stays in memory. Check the card and try again.
- **Saved > Close results** leaves the card copy intact. **Save survey > Discard survey** clears the named unsaved result after confirmation.
- **Inspect > Tag familiar** marks one reading per single-range survey. A new tag replaces the old one. Find it under **Survey > Recent > My note**. Use **Remove tag** to undo it. Save the survey to retain the change.

## Compare results

**Previous** is the survey you chose as a starting point. **Current** is the one you compare it with. The radio shows Current first. Check the UTC start times to make sure you are reading the change in the intended direction. For a fair repeat, keep the duration, location, antenna and receiver settings consistent.

| Goal | Action |
| --- | --- |
| Repeat from a saved result | Tap **Compare this survey** just after saving, or **Compare** on a reopened survey. Select a duration. |
| Compare from a first unsaved result | Tap **Compare**. **Save & start** writes a card copy. **Keep & compare** holds Previous in memory until power-off. |
| Compare two saved single ranges without scanning | Open the first and tap **Saved > Set as Previous** or **Replace Previous**. Open the second and tap **Saved > Compare to Previous**. |
| Revisit the current pair | Choose **Home > Compare > View changes**. Two distinct results with matching limits, resolution and cutoff must still be in memory. |
| Keep Previous and run again | Tap **Compare again**. Save Current first if you need it. **Save current** saves only that run. |

**What changed?** groups readings by which survey flagged them. **Current only** and **Both** show the highest Current percentage first. **Previous only** uses the earlier percentage. A weaker repeat can qualify at 0%. A reading flagged only this time may still have been measurable earlier.

Tap a row for both peaks. A change from −41 dBm to −88 dBm means 47 dB weaker. Check **Live spectrum** for the present reading. **Back** restores the same list page. **Survey results** shows Current by itself. Powering off clears the temporary pair.

For **All ranges**, choose a saved all-range survey and a duration. If both types of Previous are available, use **Run range** or **Run all**. Compare only ranges with checks in both runs. **Previous unchecked** means no sweep finished in that range during the earlier survey.

## Watch exercise

Use **Watch > My channels** to enter a frequency. For example, enter 146.520 and tap **MHz**, or enter 146520000 and tap **Apply Hz**. The card holds eight channels. The list rounds to the nearest kHz. Frequencies less than 8 kHz apart count as duplicates. End Watch and save results before editing the list. Tap a channel twice to remove it.

**Which channel reached the cutoff more often?** These example readings use a cutoff of −96 dBm. Leave your own setting unchanged.

| Channel | Checks at or above cutoff | Peak | Latest |
| --- | --- | --- | --- |
| A | 14 of 32 | −83 dBm | −107 dBm |
| B | 3 of 32 | −70 dBm | −103 dBm |

Channel A led at 44% even though B had the stronger peak. Both were below the cutoff on the latest check. A useful note would be “Channel A reached −96 dBm or higher on 14 of 32 checks. Its peak was −83 dBm.”

1. On your receiver, choose **Watch > Start watch**. Compare the percentages in **Meters**. The lower number and bar show the latest check. The upper number and short tick hold the peak since the run began.
2. Tap **Last 20 s**. The newest second is on the right. Each column shows the strongest reading that second. A blank means no check finished. The percentages still cover the full run.
3. Tap a channel to see the exact counts, first and last activity and longest gap between checks. Times run from the start of Watch. **Checks vary** means the channel totals differ. **Coarse** warns that nearby channels may overlap.
4. Tap **Back**, then **End watch**. **Save CSV** appends one row per channel to the summary. The graph stays on the device. **Discard run** leaves saved files and the channel list alone.

## Watch log dates

The radio uses UTC (world time) for file dates. If a watch crosses midnight UTC, look for two files.

**Settings > Watch & alerts > Log new watches** controls future runs. It starts on. For the current run use **Home > Back to Watch > Back > Log this run**. **Logging** means activity events are being recorded. **SD ERROR** or **Log incomplete** means entries may be missing even if writing resumes. The Spectrum recording interval has no effect on Watch.

Daily files use UTC in `RRSA/LOGS/EVyyyymmdd.CSV`. **Home** leaves Watch running. **End watch** closes its log. A manual log that paused during Watch can resume afterward. Stop that log under **Settings > Storage** before correcting the clock.

If you changed the date during a run, keep both daily files. The start entry can be in one file and the stop entry in another. Note the correction alongside the originals. The two entries alone cannot establish continuous coverage.

## Files and USB

**To open a survey again on the radio, keep the RRS file. To read the results on a computer, open the CSV in a spreadsheet.** Copy both when you back up the card.

| File | What it contains |
| --- | --- |
| Survey CSV and RRS | CSV holds the summary. RRS reopens the survey on the same model. Beta 2 opens RRS2 files. Older RRS1 files cannot be reopened. |
| REC CSV | One Spectrum session. F rows list frequencies in Hz, S rows hold levels and E rows describe events such as pauses or changes. |
| SUMMARY.CSV | Watch totals, cutoff, peak and timing. A blank peak means no checks. A blank last hit means no active checks. |
| WATCH.CSV and WATCH.BAK | The channel list and its previous copy after replacement. |

In a single-range CSV, `repeated_below_cutoff` is 1 when the repetition rule was met, 0 otherwise and blank when no checks finished. The survey saves a summary. Use **Spectrum > Record** if you need individual sweeps.

**Settings > Storage > Record interval** sets the minimum time between saved sweeps. The first full sweep is saved. With a one-second interval and 0.87-second sweeps, the next saved sweep could arrive after about 1.74 seconds. **Each sweep** saves each completed pass. **Keep peaks** affects the values recorded.

**USB file transfer** stops measurements and presents the card as a drive. Finish logging first. Eject the drive on the computer before leaving transfer mode. The files list sorts by modification time, so a copied file can appear ahead of a newer run. Check the UTC start time.

For live control, leave USB file transfer off. **Controlled by app** means a connected application owns the scan. Stop the scan in the app before closing it. After a disconnect, check the screen before repeating a tap. Look in **Survey > Recent** for completed checks. Treat gaps in a recording as unknown activity.

## Recovery

1. For a missing file, check **Settings > Storage > Data files** and **Check space**. Return to Home and reopen the list after a card change. **No files** means the list is empty. A card error needs investigation.
2. Back up the entire card separately from **Settings > Device > Backup and recovery**. A settings backup includes calibration. Restore only a trusted backup from the same unit. Tapping the same file twice confirms the restore. Restart afterward.
3. For a failed update, see [how to restore the original software](Install-Radio-Recce-SA.md#go-back-to-the-original-software). For a failed self-test, follow [receiver checks and known limits](receiver-checks.md). Never erase calibration to clear a failure. Self-test resets the live sweep limits. Select your range again before recording.
