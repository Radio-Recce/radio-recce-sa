# Use your radio

**Radio Recce SA Beta 2 (RR580) is for ZS405 and ZS406 only.** Do not install on a ZS407 or tinySA Basic. [Check your model and install](Install-Radio-Recce-SA.md) · [All guides](README.md)

## Start here

You should see six buttons on **Home**. If you see a graph, tap **Home**. Check your version under **Settings > Device > About device**.

1. **Check the clock.** The radio uses UTC, the same clock worldwide. A **Z** after a time also means UTC. Compare the date and time with a UTC clock, especially if you see **Set UTC in Settings** or **UTC?**. Connecting a USB cable won't set it.
2. **Correct it if needed.** Stop recording and logging first. Open **Settings > Device > Date and time**. For example, enter **260705** for July 5, 2026 and **143000** for 2:30 pm UTC. Older files keep their original times.
3. **Check the memory card.** To save results, insert a microSD card with the radio off. Turn it on and tap **Settings > Storage > Check space**.

Keep transmitters, powered antenna feeds and signals of unknown strength disconnected. The radio may react too late to protect itself.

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

Start with a simple question. **Which frequency did my radio hear most often?**

1. Connect a suitable antenna. Tap **Survey > All ranges > Quick**. Wait for the list. The busiest ranges appear first. If you tap **End**, you keep the checks that finished.
2. Tap a busy range and choose **30 Sec**. If you already know where to listen, start with **Survey > One range** and choose a preset instead.
3. Tap the first frequency. Look at how often it was active and how strong it got. Tap **Details** for more information.
4. To see what's happening there now, tap **Live spectrum**. Tap **Back** at the lower left to return to your survey.
5. Return to the results list. Tap **Save survey > Save to SD** and wait for confirmation. The radio saves two copies. Open the **CSV** in a spreadsheet or reopen the **RRS** on the same radio model.

**No activity?** Check whether the screen says **No data** or shows a number of checks. They mean different things. Overlapping ranges can also show the same signal twice. [More ways to choose a range](Understand-results-and-files.md#survey-options)

### Read the results

![Example survey showing activity on 20 of 25 checks](images/survey-results.png)

**20 of 25 checks** means the radio passed through that range 25 times and saw activity on 20 passes. That's 80% of the checks. It doesn't mean someone talked for 80% of the time. A short signal can come and go between passes.

| On the screen | What it means |
| --- | --- |
| Peak strength | The strongest reading. For numbers below zero, **−75 dBm is stronger than −90 dBm**. |
| Typical background | The usual signal level across the range. A peak at −75 dBm is 35 dB above a background of −110 dBm. |
| Active threshold | How strong a signal has to be to count. A noisy range can raise this limit. |
| Repeated | A weaker peak stood out several times. It didn't reach the level needed to count as active. |
| 0% | Checks finished, but none reached that level. |
| No data | No complete check finished. |
| Partial | A timed survey ended early. |
| Resolution bandwidth | How wide a slice the radio checks at a time. Narrower slices can separate close signals. 30,000 Hz is 30 kHz. |

**Report** counts a pass once even if several frequencies were active. Adding up the rows can count a pass twice. [How the radio counts activity](Understand-results-and-files.md#understand-the-counts)

### Find earlier work

Look for the small clock on buttons. **Survey > Recent** holds the latest single-range and all-range results. **RAM only** means you’ll lose that result when you switch off. Save it first. **Survey > Saved surveys** reopens a saved copy. Check the range and UTC start time before replacing anything. **Cancel** keeps your work.

## Check a signal with Auto ID

**What kind of signal might this be?** Tap **Identify** on a result, or **Recheck** to try again. Tap the answer to read why the radio suggested it. A label like **Likely** is a guess based on a pattern. The radio can't tell you who sent the signal or decode the message.

To try this automatically, choose **Survey > One range**, pick a range and tap **Auto ID Off** to turn it on before choosing a time. After the survey the radio can spend about 22 seconds each on up to three peaks. Tap **Stop Auto ID** to keep the checks that finished.

Auto ID skips comparisons, all-range surveys, surveys you end early and ranges where the radio checks points more than 400 kHz apart. The activity percentage tells you how often the radio saw a signal, not how certain the guess is. Saved surveys keep the readings without these guesses.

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

For two saved single-range surveys, open the first in **Survey > Saved surveys**. Choose **Saved > Set as Previous** or **Replace Previous**. Open the second and choose **Saved > Compare to Previous**. Both surveys must cover the same frequencies and use the same resolution and activity threshold.

**What changed?** shows Current first. Check both UTC times. **Current only**, **Previous only** and **Both** tell you which survey flagged each reading. A signal could have been weaker or missed during the other run. Tap a row to compare peak levels. **Compare > View changes** reopens the compatible pair in memory without a new scan. Save each survey you want to keep before switching off.

## Live Spectrum

Tap the band name or frequency at the top center to select a preset. For your own limits, choose **Custom range**, enter **Start** and **Stop** in MHz, then tap **Start scanning**. Check the two endpoints below the graph. The band name suggests a possible use based on frequency alone.

- **AUTO** follows peaks. Tap **Lock marker** to hold the current frequency. Tap a peak or turn the jog wheel to choose another frequency and lock it.
- **LOCKED** holds the frequency while the level changes. Tap **Unlock marker** to resume tracking. When a computer changes tracking over USB, the label and button update while Spectrum stays open.
- **Zoom in** narrows the live sweep around the marker. **Full range** restores the original limits. Give the waterfall time to refill.
- Tap the strength bars at the top right to enlarge the frequency and level. Tap again to restore the band name.

### Review a brief signal

The scrolling color strip below the graph is the **waterfall**. Each row shows one pass across the range. Tap a blip to pause at its frequency and time. You can also tap **Pause** or press the wheel once. New readings stop while paused.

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

A sweep is one pass across the graph. **Settings > Storage > Record interval** starts at **Each sweep**. Longer intervals use less card space and can miss brief activity. The recording follows the displayed trace, including **Keep peaks**. It contains no audio or video. Open **Tools > Recordings** for file details and read the CSV on a computer.

## Watch channels

1. Choose **Watch > My channels > Type frequency** or add a reading from Spectrum. The list uses the SD card and holds up to eight entries.
2. Tap **Start watch**. **Meters** shows one bar per channel. The lower number shows the latest reading and the upper number holds the strongest reading. The cutoff is the minimum strength that counts as active.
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
