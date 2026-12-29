# Radio Recce SA 2.0 | Handheld guide

**Beta 1 · RR572** · [Install or restore the original software](FLASHING-RR572.md) · [Try the simulator](https://radiorecce.com/simulator/) · [Choose a task](../README.md#what-would-you-like-to-do)

## Start here

If you still have the original software, [check your model and run the factory self-test](FLASHING-RR572.md#1-check-the-receiver-before-changing-anything) before you change anything. We tested this version on ZS405 and ZS406 handhelds. **Do not install on ZS407.** [Read about receiver checks and known limits](receiver-checks.md).

**Protect the RF input.** RF is the antenna socket. Keep transmitters, powered feeds and sources of unknown strength disconnected. The receiver can reduce a strong signal only after it takes a reading. Check the [manufacturer's limits](https://tinysa.org/wiki/pmwiki.php?n=TinySA4.Specification). Independent protection and accuracy tests are still pending.

## Your first survey

Follow these steps after installation and a successful self-test. Remove the test cable and use a suitable receive antenna. [Check the clock](#check-utc-before-recording) before saving results.

1. From **Home**, tap **Survey > One range > UHF WIDE**. This checks frequencies from 400 to 512 MHz.
2. Leave **Auto ID Off** for now. Tap **30 Sec**. Wait for **Survey results**.
3. Look at the first row. It shows the frequency that met the activity level most often. Tap the frequency to see the strongest reading. Tap **Back** to return.
4. To keep the result, tap **Save survey > Save to SD** and wait for confirmation. Find it later under **Home > Survey > Saved surveys**.

![Sample results from the RR572 simulator with three frequencies](images/survey-results.png)

In this example the first row shows **20 of 25 checks**. The receiver found activity on 80% of its passes. That leaves five passes below the cutoff. It doesn’t tell you how many seconds the signal was on. The **~** means the frequency is approximate.

**No active readings?** Check the count. **No data** means the receiver never finished a pass. Zero active checks means nothing reached the cutoff during the completed passes. Try **Survey > All ranges > Quick** to look across the presets, then tap a busy range for a closer look.

### Words on the screen

| Term | How to read it |
| --- | --- |
| MHz or kHz | Units of frequency. 1 MHz equals 1,000 kHz. |
| Sweep or check | A sweep is one pass across a range. Survey counts a finished pass as a check. Watch counts checks separately for each channel. |
| Cutoff | The level a reading has to reach to count as active. Survey and Watch use different rules. |
| Peak | The strongest reading. A strong peak may have appeared only once. |
| dBm | Signal strength at the receiver. A number closer to zero, such as -49 dBm, is stronger than -80 dBm. |
| dB | A difference between two levels. Going from -80 to -74 dBm is 6 dB stronger. |
| Waterfall | A picture of recent sweeps. Left to right shows frequency. Each row is a different time. |
| UTC or Z | A shared clock used for saved times. It may differ from local time. |
| CSV | A file of readings you can open in a spreadsheet on a computer. |

### Where to go next

[Survey results](#how-surveys-work) · [Auto ID](#check-a-signal-with-auto-id) · [Compare](#compare-a-single-range) · [Watch](#watch) · [Hunt](#hunt) · [Spectrum](#live-spectrum) · [Record](#record-a-range) · [Files](#recording-files-and-host-control) · [Self-test](#check-the-receiver-before-level-calibration)

### Check UTC before recording

Before starting a survey, Watch, a recording or a log, compare the receiver's **date and time** with a trusted UTC clock. **Z** means UTC. You can use the receiver without setting the clock, but saved times may be wrong.

- **Set UTC in Settings** on Home and **UTC?** on Spectrum mean the year is earlier than 2026. A wrong date or time can pass this check.
- To correct the clock, go to **Home > Settings > Device > Date and time**. Look for **UTC and boot** under Device. Neither warning opens the editor.
- **Finish recording and logging before making a correction.** Use **End watch** for a running Watch. If you paused a Survey and Settings asks **End survey?**, **Resume** continues that survey. **End / switch** ends it, keeps completed checks and opens Settings.
- On the **UTC - stop logging first** page, use **Set date** (YYMMDD) and **Set time** (HHMMSS). Recheck both values. Earlier timestamps stay unchanged. If a date correction split a Watch run, [keep both daily logs](#watch-log-dates).

Home updates the displayed time in place. The logging reminder appears even when no log is open. The handheld does not set itself from USB when plugged in.

If Home shows **Continue survey**, its **Help** explains the pause. **Back** and **Home** both return to the paused screen. Choose **Continue survey** to resume. To set UTC now, choose **Settings > End / switch** only if you want to end this run. Check the date and time before the next run.

### Start a task

The handheld normally starts at **Home**. If it opens on the graph, tap **Home**. Change the startup screen under **Settings > Device > Boot to Spectrum**.

- For instructions, tap **Help**. Look at the top right on Home and the bottom right on task menus. **Back** returns to your place. **Home** takes you to the six tasks.
- On **Receiver busy**, **Back** keeps the current task running. **Stop all and switch** can end recording, logging, listening, Hunt and alarms. Save anything you need first.
- When entering a number, **Cancel** keeps the old value. In a file browser, hold the jog wheel to leave. If the card changes, reopen the list and check the filename before you confirm.
- From a survey reading, tap **Live spectrum** for a fresh view of a 1 MHz range around the reading. **Back** at the lower left returns to the reading. Tap **Back** again for the list. **Inspect** also offers **Add to watch list** and **Start hunt**.

### Find earlier results

Home has six buttons. When you leave a task, its button stays in the same place. Tap **Continue survey**, **Back to Watch** or **Back to Hunt** to return. Tap **Spectrum** to go back to a recording. If you see **SD ERROR**, check the card before relying on the file.

Look for a **clock** on a button to find completed work.

| What you need | Where to find it | What is available |
|---|---|---|
| Latest survey or note | **Survey > Recent** | Latest single range and latest All ranges in memory, plus **My note** if tagged. |
| Survey on SD | **Survey > Saved surveys** | Saved copies. The short label **Saved** appears when space is limited in portrait. |
| Last Watch run | **Watch > Watch results** | Most recent channel results still in memory. |
| Last comparison | **Compare > View changes** | The compatible single-range pair still in memory. No new scan starts. |
| Recorded sweeps | **Spectrum > upper-left status area > Tools > Recordings** | File details on SD. Read the CSV on a computer. |
| Activity logs and CSVs | **Settings > Storage > Data files** | Read-only lists. **Manage CSV files** in Storage handles root file changes. Backup and firmware pickers only select files. |

Use **Prev** and **Next** to change pages. On range and file pickers, **Back** at the top right leaves the list from any page. On results, the first page names the return route when available. Opening a reading preserves your place in the list.

**Survey > Recent** marks each result **Saved** or **RAM only**. Powering off loses a RAM-only result. In **Report**, each sweep counts once if any point was active. The ranked rows group nearby peaks, so adding their counts can give a different total.

## Check a signal with Auto ID

Auto ID looks for patterns that resemble digital radio formats such as DMR, P25 or NXDN. A match is an experimental clue. During this check the software requests less amplification, so weak signals may be harder to classify. Review the [input precautions](#start-here) before trying them.

1. From **Home > Survey > One range**, choose **UHF Wide**. Tap **Auto ID Off** at the bottom so it reads **Auto ID On**. Then tap **30 Sec**. The choice lasts until you switch it off or restart.
2. Let the survey finish. The receiver can spend about 22 seconds per signal checking up to three eligible peaks. A brief signal may be gone by then. **Stop Auto ID** keeps completed checks.
3. Tap a label for its meaning. Use **Identify** or **Recheck** on a row to try again. The inline controls leave the ranked results visible.

**When will it run?** Use an ordinary single-range survey with sample points no more than 400 kHz apart. All ranges, guided searches, comparisons and surveys ended early skip Auto ID.

**What gets saved?** Saving a survey keeps the readings. The labels disappear when you reopen it. **ID attempts** includes failures. **ID check failed** leaves the original reading intact. The activity percentage is separate from the label and says nothing about how reliable the match is.

## How surveys work

### Choose a range

- Quick, Standard and Long visit each range once, twice or six times. Each visit takes about five seconds plus time to finish the sweep. With 28 ranges the estimates are 2:48, 5:36 and 16:48. Preset coverage depends on enabled receiver limits. Full spans are available in Spectrum. Survey omits an exact duplicate of the 902 to 928 MHz span. Overlaps remain, so a single signal can appear in multiple ranges.
- **One range** checks a preset. Pick 30 seconds, 1 minute, 5 minutes, **Custom time** or **Until stopped**. Picking a preset here leaves the live Spectrum frequencies alone. To check MURS again, tap **Repeat survey** on its results. From Home, open **Survey > Recent**, then **MURS**, then **Repeat survey** while it is still the latest single-range result.
- **Custom range** changes the live Spectrum limits. Set **Start frequency** to the low end and **Stop frequency** to the high end. Check both values, then tap **Choose duration**. Back returns to the editor. Changing a frequency takes effect even if you leave without starting a survey.
- **Spectrum range** uses the frequencies shown on its button. They come from the live Spectrum view. Disable offsets and multiple windows first. A survey started here keeps its label until you open a file. Saved files retain both frequency limits and reopen as **Custom range** because the file format does not record how you selected them.
- **Survey > Help** explains the detection criteria. On the range list and timing pages, tap **Help** at bottom right for that step. Use **Back** at top right to return or **Home** at bottom left to leave.

### Follow the survey

- **All ranges** shows the current range, visit number and estimated time left. The three busiest ranges update after each visit. The current range can have checks before its first visit ends. A revisit changes the ranking only when it finishes.
- Some presets overlap. UHF Wide covers 400 to 512 MHz and UHF LMR covers 450 to 470 MHz. Each uses 301 sample points. The narrower preset checks more closely spaced frequencies at a different time. Treat them as separate checks of overlapping spectrum. A count of checked ranges counts presets, not unique portions of spectrum.
- On the **All ranges** results screen, **Page** tells you where you are in the list. **2 of 28 checked partial** means the survey ended early and two of the 28 ranges had at least one completed check. Repeated visits still count as one range. **No data** means the range had no completed checks. **0 of 5** means five checks found no activity. A range can have checks even if the planned visits were cut short. In a comparison, **Current unchecked** means no full sweep finished this time. **Current 0%** means checks finished and none reached the cutoff.
- **One range**, **Custom range**, **Spectrum range** and **Find in range** show the top three sampled frequencies as checks finish. The count above the list covers the whole range. Each row counts only that reading. The bar and percentage show how often a check found activity. Go to **Spectrum** for the live graph and waterfall.
- Tap a live row to pause and read its counts. **Back** restores the previous running or paused state. **Home** pauses the survey. Use **Continue survey** to return with the remaining time or select a new task and choose whether to end the survey. **End** keeps completed checks, including any from the current visit. On the results page, tap a range to survey it or a frequency to inspect it.

### Repeat or clear a survey

- **Save survey > Discard survey** names the result and its start time. Confirm to clear just that unsaved result. **Cancel** keeps it. **Saved > Close results** clears a saved result from the screen and leaves the SD copy alone. Neither action clears your temporary comparison copy.
- **Repeat survey** runs a fresh survey of the same range without a comparison. Choose the duration again. If there is already an unsaved result of that kind, the screen names the previous survey and the next one. **Save & start** writes both files for the previous survey before continuing. If either write fails, the previous result stays in memory. **Discard & start** replaces that unsaved result. **Cancel** returns to the previous result for Repeat or to the timing choices for a new survey.

### Read the results

- **One check** covers 301 points. The receiver skips any initial pass it needs to settle.
- **Active** means a reading reached both -80 dBm and 10 dB above the background. Survey sets that background once, using the middle value when it sorts the first full pass by strength. Watch has its own cutoff.
- **Range or frequency?** One active point makes that pass count for the whole range. Each frequency earns its own count. A wider range can look busier. A result of 50% means half the checks saw activity. Short signals can fall between checks.
- If no reading reached the cutoff, results show the number of completed checks, the cutoff and the strongest reading. Tap it for details. **No data** means no completed checks. **<1%** means at least one check reached the cutoff but the percentage would round to zero.
- **Worth checking** and **Repeated** flag a weaker peak in a fresh single-range survey. Tap it to inspect the reading. It stood out on at least three of ten consecutive checks at the same sampled frequency, at least 16 dB above the band background and 10 dB above the local median. The indicator can also pick up interference or an instrument artifact. It does not add to active counts. Active readings come first, with room for up to 24 rows total.
- Reopen a single-range survey to see the same repeated readings, peaks, activity counts and original range label.

#### What the Details screen means

| On screen | Meaning |
| --- | --- |
| Frequency | The point the receiver checked, in MHz. Extra digits help you tell close readings apart. |
| Typical background | For each pass, the receiver takes the middle value when it sorts the readings by strength. It averages those middle values across the survey. |
| Above background | A peak of -75 dBm against a background of -110 dBm is 35 dB above the background. This compares the peak with the whole range. It can’t tell you how clear a message would sound. |
| Activity threshold | The cutoff for counting a check as active. |
| Resolution bandwidth | The width of the receiver’s filter. For example, 30,000 Hz equals 30 kHz. A narrower filter helps separate nearby signals. |

Tap **Summary** for the simpler view. **How to verify** gives suggestions. Choose **Live spectrum** to see what’s there now. A band label is a clue to possible uses of that frequency. It cannot tell you who transmitted.

### Choose a survey time

For one preset, a custom range or the Spectrum range, **Custom time** starts at one minute and remembers your last choice during this power session. Adjust by minutes, tens of seconds or seconds from 0:01 to 99:59, then tap **Start survey** or **Run and compare**. The SA finishes the current sweep when a timer expires.

Use **Until stopped** to wait for occasional activity. **Live** replaces the countdown. **Pause** stops sampling. **Stop** keeps completed checks and opens results. A stopped run with completed checks is complete because there was no deadline. Stopping before any check yields no data. The instrument stops at 10 million checks to keep counters and saved results valid. The run is then marked partial. Saving remains manual.

## Save, compare and report

**Report** counts sweeps with activity anywhere in the range. The results list shows selected peaks. Several peaks can be active on one sweep, and closely spaced readings can share a row. Adding the rows cannot tell you the total active sweeps.

**Save survey > Save to SD** writes a CSV for a computer and a same-model RRS survey that the instrument can reopen. The **Report** page summarizes the result. Check the device clock first. Times are in UTC.

The handheld reopens its own RRS2 files. Older RRS1 files won’t open. The single-range CSV adds a final column called `repeated_below_cutoff`. A 1 means the sampled point met the repetition rule, a 0 means it did not, and a blank means no completed checks. Several adjacent points may appear as one row on screen. The files retain the flags without storing every sweep.

For **All ranges**, **Report** counts checked and unchecked ranges. It names a most active range only when a check found activity. Any quiet result applies only to completed checks. **Pause** freezes the countdown and sampling. **Resume** continues with the remaining time. Saved surveys keep the start time, check counts and early-end status. They do not record elapsed time or pauses.

**Survey > Recent** appears when a result is available. Select the range and UTC start time. Unsaved results can be lost when you replace or discard them or switch off. Save anything you want to keep.

**Survey > Saved surveys** lists files by modification time, newest first. Identify a run by range and UTC start time (Z). **Partial** means it ended early. If opening a file would replace unsaved work, the prompt names the survey in memory and shows its start time.

- **Cancel** returns to the file list and keeps your work.
- **Save & open** saves the current survey to SD before opening the selected file. A failed save keeps the current survey in memory so you can retry.
- **Discard & open** replaces the current survey only after the selected file passes its checks. Saved files stay on the card.

**Back** leaves the saved survey list. **Help > Back** keeps the same page. Opening a file from Compare takes you to the duration choices if the saved survey has usable checks. **Back** there returns to the same file page.

### Compare a single range

**Previous** is the survey you chose as your starting point. **Current** is the one you compare with it. If neither is in memory, **Compare** opens your saved surveys. Check the start times before reading the differences.

**View changes** is available when the current single-range result and a distinct Previous copy have matching limits, resolution and cutoff. Powering off clears the pair. Saved surveys remain on the card. **Custom time > Help > Back** keeps your adjustments. **Back** from Custom time returns to the preset choices without starting a run.

#### Run another survey and compare it

Choose the row that matches where you are. Each starts a new measurement once you choose a duration and confirm any prompt.

| Starting point | What to tap |
| --- | --- |
| Home | **Compare**, then choose a saved survey. If a previous choice appears, **Run again** uses it. **Saved surveys** lets you pick another. |
| A survey you just saved | **Compare this survey**. |
| A survey you reopened | **Compare** on the results page. |
| First unsaved result | **Compare**, then **Save & start** to keep a card copy or **Keep & compare** to keep it in memory until power-off. |

Check the range and UTC time. For a fair comparison, use the same duration, location, antenna and receiver settings. When the run ends, **What changed?** opens.

If you already have a compatible pair, **Compare** on a fresh result can show the difference immediately. **Save survey > Replace Previous** changes your starting point. **Home > Compare > View changes** reopens the pair without measuring again.

#### Read What changed?

**Current** appears above **Previous**. The list, graph and Details show the survey start times in UTC. When both started on the same day, the landscape list shows the date once. Details describes Current.

| Group | What the receiver flagged | Order within the group |
| --- | --- | --- |
| Current only (gold in Day mode) | This time only | Highest Current percentage first |
| Previous only (gray) | Earlier only | Highest Previous percentage first |
| Both (white) | Both times | Highest Current percentage first |

Ties go in frequency order. Nearby rows may be parts of one signal. **Repeated** means a weaker reading stood out several times. It can appear even at 0% activity. A reading flagged only once may still have been measured in both surveys.

Tap a frequency to see both peaks. A change from -41 to -88 dBm means **47 dB weaker**. It doesn’t tell you why. Use **Live spectrum** to check the approximate frequency, or choose **Add to Watch** on Summary or Details to open Watch setup.

- **Back** returns to the same comparison page. **Survey results** shows Current on its own. Tap **Compare** to switch back.
- **Save current** saves Current only. **Discard current** asks before clearing it. Both leave Previous alone. The comparison itself is temporary.
- **Compare again** keeps Previous and measures the same range again. Check its time before choosing a duration. Save or discard Current if asked. **Cancel** keeps both. For a separate survey, choose **Survey results > Repeat survey**.

#### Compare two saved surveys

To compare two stored surveys, open the first and choose **Saved > Set as Previous** (or **Replace Previous**). Open the second and tap **Saved > Compare to Previous**. The **Compare** button on a newly opened file prepares a fresh run of the same range. The selected order determines the direction of the change, so check both UTC times. Range, resolution and cutoff must match. **Partial** means at least one run ended early.

**Home > Compare** recalls Previous. If both kinds are set, use **Run range** or **Run all**. You can also select a saved **All ranges** survey from Compare and choose a duration. Compare only ranges with completed checks in both surveys. **Previous unchecked** means that range had no completed check in Previous.

**Inspect > Tag familiar** adds a note that you often see this reading here. One tag fits in each single-range survey. A new tag replaces it. **Survey > Recent > My note** shows the tag if present. To undo it, inspect the same reading and choose **Remove tag**. Save the survey to keep the change. This personal note never hides a result, identifies a source, sets a Spectrum marker or adds a Watch channel.

## Live Spectrum

In **Simple mode**, the band label sits above the live marker frequency. Read the strength word and five bars at the upper right. The label describes a possible use of the band. It cannot identify a transmitter. Look below the waterfall for the numeric level. **AUTO** follows peaks. **LOCKED** holds a frequency and turns it gold.

**Check a reading.** On **Survey results** or **What changed?**, tap a frequency, then **Live spectrum**. The graph opens around that sample. **Hint** gives a possible use of the frequency. The live meter shows what the receiver sees now. Use **Identify** separately to check a signal pattern. Tap **Back** at the lower left to return to the same reading. Tap **Back** again for the same list page. **Home** returns to the main menu.

**Explore a range.** From **Home**, tap **Spectrum**, then tap either the band name or the frequency at the top center. Tap a preset to view it live, or choose **More** for additional presets. **Back** in the upper right goes up one page. Tap a peak or turn the wheel to move the marker and lock it. Tap **Unlock marker** to resume tracking. Tap **Zoom in** to narrow the live sweep around the marker. Tap **Full range** to restore the original limits. The band name remains available while zoomed in.

**Set your own limits.** Tap the band name, then **Custom range**. Tap **Start**, enter the lower frequency and tap **MHz** to accept a value in MHz. Repeat with **Stop** for the upper frequency. Tap **Start scanning** and check the endpoints below the waterfall. The centered frequency follows the marker. For a timed survey of the same limits, use **Home > Survey > Spectrum range**.

### Review a brief signal

Tap the blip in the waterfall. Spectrum pauses and places both crosshairs on that frequency and time. To start on the strongest point of the latest sweep instead, tap **Pause** or press the wheel once. A paused receiver stops collecting. With recent sweeps visible, the header shows the age of the selected row relative to the newest row. The horizontal line marks time and the vertical line marks frequency. They meet at a gold cross in Day mode and a brighter red cross at night.

1. **TIME** is the starting mode. Turn the wheel one row at a time or tap **Older** and **Newer** to move four rows. An unlocked marker follows the strongest sampled point in each row.
2. Press once for **FREQ**. Turn to move across the same row. Moving the marker locks that frequency.
3. Press once for **TIME** again. Turn to check that fixed frequency at other times. Tap **Unlock marker** to follow the strongest sample in each row again.
4. Double-press the wheel quickly while paused or tap **Resume** to go live. Holding the wheel for half a second opens frequency actions.

Tap the **TIME** or **FREQ** label below the battery to switch axes by touch. The axis label is independent of marker lock.

- Tap another point to jump there. Drag vertically to review one frequency over time, sideways to change frequency or diagonally to move both. **Unlock marker** follows the strongest sample on each row. **Resume** returns to live sweeps.
- Paused **Zoom in** enlarges both graphs 4x around the marker, stopping at the band edges. The frequency labels show the enlarged section. Tap either graph to place the marker. **Full range** restores the original history. **Resume** returns to the live range you paused. This enlarges existing samples. To collect finer detail, use **Zoom in** while live and let the waterfall refill.
- The history graph comes from the displayed colors and shows relative strength. Only the strongest sample in each row has a saved level. Other positions show no numeric level or strength estimate. Up to 128 visible rows are available. Duration depends on sweep speed and waterfall size. Changing ranges or opening a full page can clear history.
- With the waterfall off or no rows yet, Pause stops the sweep and a single press resumes it. Use a normal live trace for history. Large meter, Watch scans and Hunt use their own displays.

### Frequency actions

Tap the upper-left icons while live, tap the center of the header while reviewing history or hold the wheel for half a second. Choose **Add to Watch** by touch or turn one step from **Listen** and press. Choose **Back** to leave without adding. If Watch has completed checks, end it before changing channels. Pick **Save CSV and change**, **Change and clear results** or **Cancel**. A failed write keeps the old channels and results available. A full list or duplicate leaves the list unchanged. The shortcut adds a frequency, not the sweep history.

**Listen.** Start with headphones off your ears. Choose **Listen** to hold the selected frequency and hear live receiver audio. The speaker turns gold. Sweeping stops during listening. This cannot play historical audio or decode digital traffic. Tap **Stop listening** to resume sweeping.

**Read the level.** Tap the strength bars to enlarge the centered frequency and level. Tap again to restore the band name or wait eight seconds during live sweeps.

- Tap the upper-left status area while live, then **Tools**. You can also hold the jog wheel and choose **Tools**. **Keep peaks** retains the highest level at each frequency. Choose it again for live levels. The waterfall keeps showing fresh sweeps with the standard trace settings.
- Tap **Record** to save the current range. Tap **Stop rec** to finish. End active receiver tasks before returning to a survey reading.
- **Tools > Lock touch** replaces the toolbar with **Touch locked. Press jog**. Press the wheel once to restore touch. **Lock marker** only holds the selected frequency. **Tools > Help** explains the controls. **Tools > Hide controls** gives the graph more room. Tap a waterfall point above the toolbar area to restore the controls and pause on that point. A jog or a tap in the hidden button area only restores controls. Opening a full page can clear waterfall history.
- In portrait, **Lock marker**, **Zoom in** and **Record** sit above **Home** and **Pause**. On a reading, **Back** takes the place of **Home**.

### Record a range

1. Open **Home > Spectrum**. Check the limits below the graph. If paused or listening, resume live sweeps first.
2. Tap **Record**. The timer starts and the button changes to **Stop rec**. With **Each sweep** selected, the receiver saves the readings from every completed pass to the card. The marker selects a point for inspection. Recording covers the entire displayed range.
3. **Pause** stops new samples. **Resume** continues the same file. While reviewing history during recording, **Stop rec** takes the place of Zoom. Hold the jog wheel to reach Zoom. A live zoom changes the frequencies measured on subsequent passes. **Home** keeps the recording active. Tap **Spectrum** on Home to return to the recording.
4. Tap **Stop rec** and wait for confirmation. If you see **No complete sweeps**, the file contains timing information only. A card failure can leave a partial file. Check the card before trying again.
5. Open **Spectrum > upper-left status area > Tools > Recordings** for file details. Read the CSV on a computer. Each completed pass is a single sweep you can inspect separately. The file contains no audio, screen video or tap history. Short signals can fall between sweeps.

**Settings > Storage > Record interval** starts at **Each sweep**. Tap to cycle through 1, 5, 30 or 60 seconds and back to Each sweep. The receiver remembers the choice. Longer intervals save space. The first complete sweep is always saved, then the receiver waits at least the selected interval between saved sweeps. For example, **Every 1s** waits at least one second and then saves the next completed pass. A wide range can take longer. Card writes can slow the next pass.

When matching files from different devices, allow for clock differences. In one 30-minute test the elapsed timer and UTC differed by about four seconds.

**Manual log** in Storage starts a separate events-only file when you turn it on. Watch has its own logging preference.

### Spectrum tools and Settings

**Home > Settings > Receiver Info** shows receiver settings. Tap an arrow to change a setting. **Resolution Auto** shows the bandwidth the receiver chose. **Sweep speed** opens the speed choices. Normal is a good starting point. Precise gives the receiver longer to settle and Fast favors shorter sweeps. Battery is read-only. Tap the filter to cycle its available choices. Find firmware information in **Settings > Device > About device**.

**Settings > Display > Graph style** selects Trace only, Small waterfall, Medium waterfall, Large waterfall or Large meter. **Day / Night** sets separate brightness levels. **Level line** shows or hides the Watch cutoff without changing it. Use **Touch calibration** to align the touchscreen.

**Spectrum tools > Lock touch** prevents accidental taps. **Press the physical jog wheel once to unlock.** The first press unlocks without choosing a tool.

The handheld saves readings to the card. For screenshots, use compatible software connected over USB.

**Battery.** Look at the upper left on Home and the main task menus. In Day mode green means more than 50% remaining, gold means 21 to 50% and red means 20% or less. **Settings > Receiver Info** shows voltage and estimated charge. The screen cannot confirm charging or cable presence. According to the [tinySA charging guide](https://www.tinysa.org/wiki/pmwiki.php?n=Main.FirstUse), the physical red LED lights during charging and goes out when charging finishes. An unlit LED alone cannot confirm a full battery.

**SD card.** The receiver checks the card at startup and after insertion on idle Home. Gray means no card. Green means more than half free, gold means 11 to 50% free and red means 10% or less free. A solid red icon flags a card or logging problem. White means a check is pending. Return to idle Home after changing cards. **Settings > Storage > Check space** refreshes the estimate manually. A full count can take a few seconds. Wait for save confirmation. Night mode uses shades of red.

## Watch

To get started, tap **Watch > My channels > Type frequency**. Enter a frequency you know, tap **MHz**, then **Start watch**. To use a survey result instead, tap the reading and choose **Inspect > Add to watch list**.

### Build your list

- **Find in range** in Watch or Hunt starts the same timed check as a one-range survey. It uses the single-range result slot and asks before replacing unsaved results. Pick a range, duration and reading. A preset covers a span, so a reading inside it can be unrelated to the named service. The displayed frequency is a sample. Use the exact channel frequency if you know it.
- From **Watch > Find in range**, choose a reading and tap **Add to list**. From a comparison graph, tap **Add to Watch**.
- In **My channels**, choose **Add from Spectrum** to use the marker on the live graph. To enter a frequency by hand, type 146.520 and tap **MHz**, or type 146520000 and tap **Apply Hz**.
- The card holds up to eight channels. The receiver stores each frequency in Hz and displays it rounded to the nearest kHz. Two entries less than 8 kHz apart count as duplicates.
- To remove a channel, end the watch and tap the entry twice. Opening Help cancels a pending removal. **Back** returns to the reading if you started there.
- **Settings > Watch & alerts > Activity cutoff** sets the level that counts as active. It starts at -80 dBm.
- **Watch > Start watch** checks the full list. An empty list opens **My channels** so you can add a frequency. Tap **Back** at the upper right to return.

### Read the meters and graphs

- **Watching** starts in **Meters**. One frequency gives you one horizontal meter. With up to eight frequencies, each has its own meter. The lower number on the right and the bar show the latest completed check in dBm. The center line is the cutoff. The bar and lower number turn gold at or above it in Day mode. Night mode uses red. **No data** means no completed check yet.
- The upper number and capped tick hold the strongest reading since you started Watch, even on a quiet channel. Gold on the upper number alone does not mean activity. The meter spans 30 dB on each side of the cutoff. Read the numbers for peaks beyond the scale.
- **48%** means the channel reached the cutoff on about 48% of its completed checks. For example, 26 of 54 checks rounds to 48%. The header shows **54 checks** once when all channels have the same count. **Checks vary** means the totals differ. Tap any channel for its exact counts. A new run resets the peak and counts.
- **<1%** means some activity was detected and **>99%** means a few checks fell below the cutoff. **0%** and **100%** mean none or all of the completed checks reached the cutoff.
- Tap **Last 20 s** to see a rolling graph for each channel. Read from left to right, newest second on the right. Each column shows the strongest check in that second. A blank means there was no check. Tap **Meters** to return to the live bars, even with one channel. Both views keep checking and logging if enabled. The percentage and peak cover the entire run.
- Tap a frequency in either view for **Channel details**. The page shows its running graph, strongest reading, first and last activity and longest wait between checks. Times run from the start of Watch. The counts cannot tell you how long a channel was in use. **Coarse** warns that adjacent channels may overlap. Tap **Back** to return to the view you were using.

### End a watch and save results

- **Home** leaves Watch running. **Back to Watch** returns to the selected view. Tap **Back** at the upper right to reach Watch controls. **End watch** beside Help stops checking and shows the final 20 seconds with the totals. The device ignores extra taps on **Save CSV** and **Discard** for half a second to prevent accidental actions. **Back** keeps the result in memory. Reopen it with **Watch results** before starting another run, editing the list or powering off.
- **Discard > Discard run** clears the finished Watch results from memory. It leaves your channels, saved files and surveys alone. **Cancel** or **Back** on the confirmation screen keeps the results.
- **Save CSV** appends one row per channel to **SUMMARY.CSV**. It records UTC save time, frequency in Hz, cutoff, hits, checks, strongest reading, last hit in seconds from the start, elapsed seconds and the coarse flag. No checks leaves peak blank. No hits leaves last hit blank. The graph stays on screen only.

### Alerts and logging

- **Settings > Watch & alerts > Reset level** restores -80 dBm. A lower level such as -90 dBm includes weaker readings. Stop Watch before changing the cutoff. **Alarm beep** sounds when a live sweep peak reaches or exceeds the level and audio is free. Alarm events go into the active recording or ALARMS.CSV.
- **Settings > Watch & alerts > Log new watches** is on by default. Your choice survives power-off. **Start watch** logs detected activity on the listed channels. **Home** keeps it running. **End watch** closes the Watch log. **Discard** leaves it on the card. You only need **Save CSV** if you also want a channel summary.
- **Logging** in the header means Watch is recording activity events to the SD card. **Log off** means you switched it off. **SD ERROR** means Watch cannot write the log. Check the card. Watch keeps checking loaded channels and retries writing after 30 seconds. **Log incomplete** means some entries may be missing, even if you see a file. This warning stays with the results after logging recovers.
- Read the daily file `RRSA/LOGS/EVyyyymmdd.CSV` on a computer. It records detected starts and ends in UTC. Short bursts can fall between checks. Several peaks on one channel can produce separate entries.
- Outside Watch, **Settings > Storage > Manual log** starts a manual log across the sweep. Watch pauses that log and resumes it when you end Watch. During Watch, use **Home > Back to Watch > Back > Log this run** to change only the current log. The saved choice applies to future runs. Record interval has no effect on Watch timing.

### Watch log dates

**End watch** closes the Watch log. Going Home leaves it open. If a manual log resumes, stop it in **Settings > Storage** before correcting UTC.

If you already changed the date during Watch, **preserve both daily files** in `RRSA/LOGS`. In a simulated run, the start marker (`log,on`) stayed in `EV20000101.CSV` and the stop marker (`log,off`) went to `EV20261220.CSV`. Note the correction alongside the originals. Earlier entries keep the old timestamps. The two markers alone cannot establish whether checks continued during the correction.

### Exercise | Which channel was active most often?

To follow along on the receiver, [check UTC](#check-utc-before-recording) first, then open **Home > Watch > Start watch** with a saved list. Tap **Help** on the running screen for a reminder. The exercise uses eight simulated channels and a cutoff of -96 dBm. Leave your own cutoff unchanged.

1. In **Meters**, find the highest percentage. Check the latest reading against the cutoff.
2. Tap **Last 20 s**. Look for recent activity on that same channel. Check the logging status at the top left.
3. Tap the frequency for **Channel details**. Read the exact count and the last time it reached the cutoff.
4. Tap **Back**. Confirm the graph is still showing. Tap **Meters** and then **End watch** when finished.

| Question | Where to look | What the example shows |
|---|---|---|
| How often did it reach the cutoff? | Percentage under the frequency | 146.570 MHz leads this group at 44%. Tap it to confirm 14 of 32 checks. |
| How strong did it get? | Upper-right number and short tick | Its peak was -83 dBm. Another channel peaked at -70 dBm but reached the cutoff on only 9% of checks. |
| When did it last reach the cutoff? | Last in Channel details | At 29 seconds into the 32-second run. |
| Did the latest check reach the cutoff? | Lower-right number and horizontal bar | The latest reading was -107 dBm, below the cutoff. The earlier peak is still visible. |

Report the count, cutoff and peak together. For example, "At 146.570 MHz, 14 of 32 checks reached -96 dBm or higher. The peak was -83 dBm."

A higher percentage means a larger share of the completed checks reached the cutoff. It cannot establish airtime, who was transmitting or how important the activity was. Brief signals can fall between checks. Before comparing two runs, check their duration, cutoff, receiver settings, antenna and location. If **Checks vary** appears, tap each channel to see how many checks support its percentage.

## Hunt

Use Hunt to check whether one signal has grown stronger or weaker.

1. Open **Home > Hunt**. **Start hunt** uses the frequency printed on the tile. To choose a new reading, tap **Find in range**, choose a range and duration, tap a result and select **Start hunt**. From a regular survey reading, use **Inspect > Start hunt**.
2. Check the frequency at the top. Hunt looks for the strongest peak in a window around it. A survey reading uses a 50 kHz window. The marker shortcut uses up to 1 MHz. **Current peak** can differ from the selected frequency. A nearby signal can take over. On a fine frequency grid, Hunt temporarily uses a 3 kHz filter with automatic bandwidth. That speeds up the meter but can combine close peaks. Manual filters stay as selected and a narrow one can be slow.
3. Read **dB from best**. Zero means the current level matches the best so far. A 6 dB drop means the peak is 6 dB weaker. Dashes mean no usable reading. **Reset best** begins a fresh comparison at the same center. Keep the antenna and receiver settings consistent. Strength alone gives no distance or direction.
4. **Mute tone** and **Turn tone on** change the audio cue. A short jog press toggles it. Hold the jog control or tap **Home** to leave Hunt running. Use **Back to Hunt** to return.
5. **Stop hunt** restores your earlier sweep and returns to the selected reading or the Hunt menu.

Use **Marker tools** before starting to adjust the marker or view. **Queued** confirms only a local write to the connection. **Saved locally** refers to the log or recording. Neither confirms a second receiver received the frequency.

## Receiver settings

- **Spectrum > Full High** and other presets above the normal limit ask before turning on Ultra. **Enable and scan** saves Ultra mode and opens the requested range. **Cancel** keeps the original sweep. Ultra stays enabled across restarts until you turn it off under **Settings > RF calibration**. Brief or wide signals can produce false peaks. Recheck a narrower range before drawing conclusions. Survey lists only ranges available in the current mode.
- **Settings > Device** includes the UTC clock, startup choice, backup, firmware update and About. Use landscape for firmware updates. **Settings > RF calibration** includes self-test, level calibration, receiver corrections and Ultra mode. Changing Ultra mode resets receiver settings.

## Recording, files and host control

| Choice | Output |
|---|---|
| Spectrum > Record | One REC CSV per session. F rows give frequencies in Hz for the following S rows of trace levels. E rows include UTC, timing, settings, pauses and changes. An interval_ms value of 0 means every completed sweep. Keep peaks affects values. Relative levels use dB. |
| Activity log | Daily event CSV in RRSA/LOGS. Use Settings > Storage > Data files > Activity logs for file details. |
| Watch results | SUMMARY.CSV. The channel list uses WATCH.CSV with the previous version retained as WATCH.BAK after replacement. |
| Survey | RA or RS CSV plus RRS, for all ranges or one range. |

**Settings > Storage > Data files** opens read-only lists. **Recordings** lists REC files, **All CSV files** includes other or renamed CSVs in the card root, and **Activity logs** lists daily files. Recording tiles show the UTC start date and time. Tap to see the filename, modification time and size. Read the measurements on a computer. These lists and **Saved surveys** sort by the newest file modification time, which can differ from the start time if a file was copied.

An empty list shows **No files**, including before the first activity log exists. A card read error still needs attention. **Help** cancels any pending delete or rename selection. Return to the same list with **Back**.

**Settings > Storage > Manage CSV files** lets you rename or delete root CSVs after ending active tasks. Tap the same file twice to confirm deletion. **Back** cancels. During a USB measurement stream the local recording can have a gap. A gap or incomplete log means the activity during that interval is unknown.

**Settings > Storage > USB file transfer** makes the SD card available as a drive on your computer. Finish recording first. Measurements stop during transfer. Eject the drive on the computer before returning to the device. A transfer opened from Storage returns there after exit. For Remote, leave the receiver in its normal USB mode.

**Settings > Device > Backup and recovery** saves or restores device settings including calibration. Only use a trusted backup made on this unit. Tap the same file twice to restore. Restart after a successful restore. These backups do not contain surveys, recordings or the channel list.

### Using a computer or phone

The receiver works on its own. Connecting a charger leaves the controls available. If a remote app disconnects, check the screen before repeating a tap.

A continuous scan displays **Controlled by app**. Stop the scan in the connected app to regain the live Spectrum. After a continuous scan ends, the device returns to live Spectrum and restores its sweep range. If a USB transfer stalls, allow the output queue to time out. Reconnect the app if necessary. An interrupted survey keeps completed checks under **Survey > Recent**. A recording can have a gap while the app controls the receiver.

## Check the receiver before level calibration

Use landscape. Stop any active task, disconnect the antenna and connect **CAL** directly to **RF** on the same receiver with a short SMA jumper. Open **Settings > RF calibration > Self test > Run self test**. Let it run without touching the screen.

**On RR572**, the self-test has a full page with 14 rows. **Waiting** means a result is still pending. If you see **Self test paused**, note the test number and message, then tap once to continue. Earlier failures stay on the page. If you see **Check CAL to RF cable**, check both connections before starting another test.

**Self test complete** means the sequence ended. Check that all 14 rows say **Pass**, including Test 14 for the low-noise amplifier. A **Fail**, **Critical** or **Waiting** row means you do not have a clean pass. Keep the jumper connected until you tap to leave the results.

After a clean pass, if level calibration is needed, back up the settings and use **Settings > RF calibration > Level calibration > CAL to RF** with the jumper still connected. Check the range shown on the device. **External signal** requires a separate reference. Wait for **Calibration complete**, dismiss the message, restart and repeat the self-test. Remove the jumper when finished. These checks alone cannot establish absolute measurement accuracy.
