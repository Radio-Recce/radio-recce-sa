# Radio Recce SA 2.0 handheld guide

**RR580 for tinySA Ultra ZS405 and Ultra+ ZS406 only. Do not install on the ZS407 or tinySA Basic.** If you have a ZS407, keep the factory firmware. See [receiver checks and known limits](receiver-checks.md).

**Before installing**, follow the [installation and recovery guide](FLASHING-RR580.md). Test the receiver on its original firmware first. Stop if any result is unclear or fails.

For detailed [survey limits, comparisons, a Watch exercise, file formats and recovery](field-reference.md), see the field reference.

## Start here

Keep transmitters, powered feeds and signals of unknown strength disconnected from the RF input. Automatic attenuation reduces the input level after a reading. A sudden strong signal can arrive before the receiver reacts.

1. Confirm your model and version in **Home > Settings > Device > About device**.
2. Check the date and time against a trusted UTC clock. **Z** means UTC. **Set UTC in Settings** or **UTC?** warns that the clock may have reset. Check both values even if there is no warning. Plugging in USB alone does not set the clock.
3. If needed, stop recording and logging, then open **Settings > Device > Date and time**. Enter the date as **YYMMDD** and time as **HHMMSS**. Changing the clock leaves old timestamps unchanged.
4. Insert a working microSD card to save results. Check **Settings > Storage > Check space**. Wait for confirmation after every save.

| From Home | Use it to |
| --- | --- |
| [Survey](#run-a-survey) | Find the busiest ranges and frequencies. |
| [Watch](#watch-channels) | Check up to eight selected frequencies repeatedly. |
| [Hunt](#compare-signal-strength-with-hunt) | Compare a live reading with the strongest one so far. |
| [Compare](#compare-two-surveys) | See what changed between surveys. |
| [Spectrum](#live-spectrum) | View live signals, review recent sweeps or record a range. |
| [Settings](#choose-a-display-mode) | Adjust the display, receiver, alerts, storage and clock. |

On Home, **Help** is at the top right. On most menus, **Back** is at the top right, **Home** at the bottom left and **Help** at the bottom right. **Prev** and **Next** move through pages or readings. A dimmed button is unavailable.

**Home can leave work running.** Tap **Back to Watch**, **Back to Hunt**, **Continue survey** or **Spectrum** to return. On a busy receiver, **Back** keeps the existing task. **Stop all and switch** can interrupt a recording or log.

## Run a survey

1. With a suitable antenna connected, tap **Survey > All ranges > Quick** for a first look. Wait for results or tap **End** to keep completed checks. Overlapping ranges can show the same signal twice.
2. Tap a busy range and choose **30 Sec**. If you already know the range, start with **Survey > One range**. **Spectrum range** uses the live limits. **Custom range** changes those limits as you edit them.
3. Tap a frequency in the ranked results. Read the activity count and peak strength. **Details** shows the background and threshold. **Live spectrum** opens a fresh view around that frequency. Tap **Back** at the lower left to return.
4. Choose **Save survey > Save to SD**. The receiver saves a spreadsheet file (CSV) and a survey file (RRS) that you can reopen on the same model. Wait for the save to finish.

### Read the results

A **check** is one complete pass across the range. A survey counts a reading as active when it reaches the higher of −80 dBm or 10 dB above the middle reading of the first full pass. A range counts once per check if any point qualifies.

- **3 of 100 checks** means the receiver saw activity on three passes. Brief signals can fall between checks. This percentage cannot tell you how long someone transmitted.
- **0%** means no checks reached the cutoff for that reading. **No data** means no full checks finished. **Partial** means a timed survey ended early.
- **Repeated** flags a weaker peak that stood out several times below the cutoff. It adds no active checks.
- **Peak strength** is the strongest reading seen. A less negative number is stronger. For example, −75 dBm is stronger than −90 dBm.
- **Typical background** averages the middle reading across the range from each pass. A peak at −75 dBm is **35 dB above** a background of −110 dBm. That comparison covers the whole range.
- **Resolution bandwidth** is the width of the receiver filter. A narrower filter can help separate nearby peaks. 30,000 Hz equals 30 kHz.

**Report** counts checks with any activity. Several frequencies can be active during one check, so adding the rows can overcount.

### Find earlier work

Look for the small clock on buttons. **Survey > Recent** holds the latest single-range and all-range results. **RAM only** means switching off loses that result. **Survey > Saved surveys** reopens a saved copy. Check the range and UTC start time before replacing anything. **Cancel** keeps your work.

## Check a signal with Auto ID

For an ordinary single-range survey, tap **Auto ID Off** on the duration page to turn it on, then choose a time. The receiver can spend about 22 seconds on each of up to three eligible peaks after the survey. **Stop Auto ID** keeps completed checks. Automatic checks skip comparisons, all-range surveys, early endings and ranges with sample spacing over 400 kHz.

On a result, tap **Identify** or **Recheck** for a fresh reading. Tap the label for an explanation. A **Likely** label suggests a signal pattern. It cannot establish who sent it or decode a message. The activity percentage tells you how often the receiver saw activity. It gives no confidence score. Saved surveys retain the readings without the ID labels.

### When reception is poor

A survey can record a peak that has faded by the time you tap **Identify**.

| Result | What to try |
| --- | --- |
| Peak too weak | Wait for a stronger reading. |
| Peak blends in | Look for a clearer gap between the peak and the surrounding background. |
| Cannot isolate signal | Check the marker position and nearby peaks in Spectrum. |
| Unrecognized signal | Leave the type unknown. The receiver found no supported pattern it could confirm. |

**Practice with a weak signal.** Open **Live spectrum** and compare the peak with the background on either side. Change one thing, such as your location or antenna position. Compare the same frequency again. When the peak stands out steadily, return to the result and tap **Recheck**. If it remains unclear, record the frequency, time and strength as **Signal detected, type unknown**. Changing the Watch cutoff cannot improve reception.

## Compare two surveys

For a fresh comparison, open **Compare > Saved surveys**, select a survey and choose a duration. Keep the antenna, location and receiver settings consistent. Use the same duration when possible.

For two saved single-range surveys, open the first in **Survey > Saved surveys**. Choose **Saved > Set as Previous** or **Replace Previous**. Open the second and choose **Saved > Compare to Previous**. The limits, resolution and cutoff must match.

**What changed?** shows Current first. Check both UTC times. **Current only**, **Previous only** and **Both** tell you which survey flagged each reading. A signal could have been weaker or missed during the other run. Tap a row to compare peak levels. **Compare > View changes** reopens the compatible pair in memory without a new scan. Save each survey you want to keep before switching off.

## Live Spectrum

Tap the band name or frequency at the top center to select a preset. For your own limits, choose **Custom range**, enter **Start** and **Stop** in MHz, then tap **Start scanning**. Check the two endpoints below the graph. The band name suggests a possible use based on frequency alone.

- **AUTO** follows peaks. Tap **Lock marker** to hold the current frequency. Tap a peak or turn the jog wheel to choose another frequency and lock it.
- **LOCKED** holds the frequency while the level changes. Tap **Unlock marker** to resume tracking. When a computer changes tracking over USB, the label and button update while Spectrum stays open.
- **Zoom in** narrows the live sweep around the marker. **Full range** restores the original limits. Give the waterfall time to refill.
- Tap the strength bars at the top right to enlarge the frequency and level. Tap again to restore the band name.

### Review a brief signal

The waterfall shows recent sweeps, one row per pass. Tap a blip to pause at its frequency and time. You can also tap **Pause** or press the wheel once. New readings stop while paused.

1. In **TIME**, turn the wheel to move between rows. An unlocked marker follows the strongest point on each row.
2. Press once for **FREQ**. Turn the wheel to move across the same row and lock a frequency.
3. Press once for **TIME** again to follow that frequency through earlier rows. Tap **Unlock marker** to follow the strongest point again.
4. Tap **Resume** or double-press the wheel quickly to return to live sweeps.

With no waterfall history, a single press resumes. Paused zoom enlarges existing samples. Only the strongest point in each row retains a numeric level. A range change or a full menu page can clear the history.

### Check signal

On a live, steady peak, lock the marker. Tap the upper-left icons or hold the wheel for half a second. Choose **Check signal**. Sweeping pauses briefly. Read the short result at the bottom of the handheld as live sweeping resumes.

- **Level consistent** means the peak responded as expected when the receiver reduced the input.
- **Possible internal peak** means the receiver may be producing the peak. Keep the reading and check again.
- **Inconclusive** means the readings were too weak, crowded or variable to judge.

This experimental check cannot prove the source of a peak. If the button is missing, resume live sweeps and finish recording or listening. If asked to center the peak, try **Zoom in**. Leave the input protection in place.

### Listen, save a frequency or lock touch

Tap the upper-left icons during live sweeps or hold the wheel to open frequency actions.

- **Listen** stops sweeping and plays live receiver audio. Start with headphones off your ears. **Stop listening** resumes the sweep. Digital signals can sound like noise or beeps.
- **Add to Watch** saves the selected frequency to the list.
- **Tools > Keep peaks** holds the highest reading at each frequency. Select it again to return to current levels.
- **Tools > Lock touch** prevents accidental taps. **Press and release the physical jog wheel once to unlock.** If the toolbar simply disappeared, tap its usual location to show it again.

### Record a range

Tap **Record** on live Spectrum to save measurements across the entire displayed range. **Pause** stops new samples. **Home** leaves recording active. Return to Spectrum, tap **Stop rec** and wait for confirmation.

**Settings > Storage > Record interval** starts at **Each sweep**. Longer intervals use less card space and can miss brief activity. The recording follows the displayed trace, including **Keep peaks**. It contains no audio or video. Open **Tools > Recordings** for file details and read the CSV on a computer.

## Watch channels

1. Choose **Watch > My channels > Type frequency** or add a reading from Spectrum. The list uses the SD card and holds up to eight entries.
2. Tap **Start watch**. **Meters** shows one bar per channel. The lower number shows the latest reading and the upper number holds the strongest reading. A reading at or above the cutoff counts as active.
3. Tap **Last 20 s** to see the strongest check each second, newest on the right. A blank column means no check that second. Tap a channel for **Channel details**. The activity percentage covers the entire run.
4. Tap **End watch** to finish. **Save CSV** adds a summary to `SUMMARY.CSV`. **Watch > Watch results** recalls the last run in memory. Save before changing channels, starting a new run or turning off.

Set **Settings > Watch & alerts > Activity cutoff** before starting. The default is −80 dBm. **Log new watches** controls future runs. **Log this run** changes the current one. **SD ERROR** or **Log incomplete** means entries may be missing. Discarding results leaves existing log files on the card.

## Compare signal strength with Hunt

Open **Hunt**, check the frequency and tap **Start hunt**. **dB from best** shows how much weaker the current peak is than the strongest reading so far. Zero means they match. **Reset best** starts a new comparison. Watch the peak frequency because a nearby signal can take over. Strength alone cannot establish direction or distance. **Stop hunt** restores the earlier sweep.

## Choose a display mode

Open **Settings > Display** and tap **Normal**, **Sunlight** or **Night**. Each mode remembers its own brightness after power-off.

- **Normal** has gold highlights on a dark background.
- **Sunlight** uses dark text on a light background. The waterfall runs from pale blue for weaker readings through blue, green and orange to red for stronger ones. Check visibility in your actual light.
- **Night** uses red on black. Set **Brightness** separately for low light.

Use **Layout** for orientation, **Graph style** for waterfall size and **Touch calibration** to align taps. **Settings > Receiver Info** shows battery voltage and estimated charge. The battery icon cannot confirm that the unit is charging.

## Files and recovery

**Settings > Storage > Data files** lists recordings, CSV files and activity logs. **Manage CSV files** can rename or delete files. Check the filename before confirming. **Settings > Storage > USB file transfer** stops measurements. Finish recording first and eject the drive on the computer before exiting.

**Settings > Device > Backup and recovery** saves settings and calibration. Restore only a trusted backup from this receiver. Copy recordings, surveys and channel lists separately.

If the screen freezes or reports an RF error, disconnect the RF feed and switch off. Treat affected readings as unreliable. Read [receiver checks and known limits](receiver-checks.md) before using the receiver again.
