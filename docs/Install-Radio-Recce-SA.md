# Install Radio Recce SA on your tinySA

This guide is for **Radio Recce SA 2.0 Beta 2**. If **About device** already shows **RR580-SAT3**, you have Beta 2. No update is needed.

> **Install and use this beta at your own risk.** You could lose saved work, damage the radio, or leave it unable to start. Back up your files and settings first. We provide no warranty and limit liability as described in the [license](https://github.com/Radio-Recce/radio-recce-sa/blob/main/COPYING#L589-L618), where the law allows.

[Print the installation guide (PDF)](https://github.com/Radio-Recce/radio-recce-sa/releases/download/v2.0.0-beta.2/RadioRecce-SA-Installation-Guide.pdf)

## Can I install it?

Turn on your radio. On the original software, tap **CONFIG > VERSION**. Already using Radio Recce SA? Tap **Home > Settings > Device > About device**.

| What you see | What to do |
| --- | --- |
| **Ultra ZS405** or **Ultra+ ZS406** | Continue below. Take a photo of the version screen. |
| **ZS407** | **Stop. Keep the original software.** Two of our radios had trouble receiving a test signal with the amplifier on. We don't know why. [What happened to our ZS407s](receiver-checks.md#why-the-zs407-is-on-hold) |
| **tinySA Basic**, any other model, or unsure | **Stop.** The name “Ultra+” alone isn't enough. Check the model number before you download anything. |

The update replaces the software that runs your radio. The installer can accept a file meant for another model, so check the number yourself.

**Just want to see how it works?** [Try the simulator](https://radiorecce.com/simulator/) without changing your radio.

## Get ready

You'll need a charged radio, a computer, a USB cable that carries data, and the radio's microSD memory card. Use a card reader or the radio's USB file transfer option. Find the short screw-on cable that came with the radio. You'll use it to test the radio twice.

Save any work in progress. Write down the start and stop frequencies on your screen. The test can change them. Close SA Remote and connect only the radio you plan to update.

[Test the radio](#1-test-your-radio-first) · [Back up](#2-keep-a-way-back) · [Download](#3-get-the-two-download-files) · [Copy files](#4-put-the-files-on-the-memory-card) · [Install](#5-install-the-update-once) · [Check the result](#6-check-that-it-worked)

## 1. Test your radio first

1. Switch off the radio. Remove the antenna and anything connected to the two round metal sockets.
2. Use the short cable to join **CAL** to **RF** on the same radio. Tighten both ends with your fingers. Leave it connected until you finish the second test.
3. Turn the radio on. On the original software, tap **CONFIG > SELF TEST**. On Radio Recce SA, turn the screen sideways into landscape mode and tap **Home > Settings > RF calibration > Self test > Run self test**.
4. Follow the prompts. Take a photo of the results before closing the screen.

**Look for Pass on all 14 lines**, including 10 and 14. “Self test complete” only means the test ended. If a line says **Fail**, **Critical** or **Waiting**, or you can't read it, stop. Switch off, check the cable and try the test again with a cable you know works. If it still fails, leave the software and calibration alone.

## 2. Keep a way back

1. Save your settings. On Radio Recce SA, tap **Settings > Device > Backup and recovery > Save backup**. This includes calibration, the adjustments that keep readings accurate. On the original software, photograph your custom settings and corrections. Use its backup option if available.
2. Copy everything on the memory card to a dated folder for this radio on your computer. Switch off before removing the card. To leave it in the radio, use **STORAGE > MORE > USB DRIVE** if available, or **Settings > Storage > USB file transfer** on Radio Recce SA.
3. Keep a separate copy of the [original tinySA4 software for your exact model](https://dfu.tinydevices.org/tinySA4/DFU/). A card copy alone doesn't save the installed software or the radio's internal adjustments. An update may change those settings.
4. Read the [USB recovery steps](#go-back-to-the-original-software) before you continue. If you can't identify the right factory file or can't use USB to recover the radio, stop here.

## 3. Get the two download files

Open [Beta 2 on GitHub](https://github.com/Radio-Recce/radio-recce-sa/releases/tag/v2.0.0-beta.2). Save the two files listed below in the same folder. Skip the older filenames and both **Source code** downloads.

| File | What it's for |
| --- | --- |
| **RadioRecce-SA-2.0-Beta-2.zip** | The update, the on-screen Help pages and the startup picture. |
| **RadioRecce-SA-2.0-Beta-2.sha256** | A short text file that lets you check the download. It stays on your computer. |

### Check the download before opening it

Use **one** of the following checks. It reads the ZIP on your computer and leaves the radio alone.

<details>
<summary>Windows · Check the ZIP with PowerShell</summary>

Open the folder with the two downloads. Right-click an empty spot and select **Open in Terminal**. In PowerShell, paste the following lines together and press Enter.

```powershell
& {
$ErrorActionPreference = 'Stop'
$expected = ((Get-Content -LiteralPath .\RadioRecce-SA-2.0-Beta-2.sha256 -TotalCount 1) -split '\s+')[0]
$actual = (Get-FileHash -LiteralPath .\RadioRecce-SA-2.0-Beta-2.zip -Algorithm SHA256).Hash
if ($actual -eq $expected) { 'Match' } else { 'STOP. Download both files again.' }
}
```

Continue only if you see **Match**. If you see an error, make sure both files are in this folder with the exact names above.

</details>

<details>
<summary>Mac or Linux · Check the ZIP with Terminal</summary>

Open Terminal in the download folder. Run the line for your computer.

- Mac · `shasum -a 256 RadioRecce-SA-2.0-Beta-2.zip`
- Linux · `sha256sum RadioRecce-SA-2.0-Beta-2.zip`

Compare the first 64 characters with the first line in **RadioRecce-SA-2.0-Beta-2.sha256**. Capital letters don't matter. The correct result appears below.

```text
410d370d1ccadc96ab52dcc71b172eada3b771b8d985ea19092d9f6ed6ad9e42
```

</details>

**If the check fails, stop.** Download both files again before trying the check again.

## 4. Put the files on the memory card

1. Extract the ZIP. The update inside is named **RR580.bin**. Keep that name. On Windows, right-click it and choose **Extract All**. Keep the extracted folder on your computer.
2. Open the memory card on your computer as you did in step 2. Copy **RR580.bin** and the entire **RRSA** folder onto the card, even if you plan to install over USB. Keep your existing folders and logs. Merge the folders and replace only the supplied Help and logo files.
3. Open the card. You should see **RR580.bin** and **RRSA** immediately, without opening another folder first.

```text
RR580.bin             The update for the radio (240,560 bytes)
RRSA/
    LOGO.RLE          The startup picture
    HELP/
        00.TXT through 16.TXT   The 17 Help files
```

4. Eject the drive on the computer. Exit USB file transfer or put the card back in the switched-off radio. Turn it on normally.

## 5. Install the update once

Choose **one** route. Go to [step 6](#6-check-that-it-worked) as soon as the radio restarts successfully.

- [Memory card](#use-the-memory-card) if your radio has an update button.
- [Windows USB](#use-a-windows-computer-and-usb) if you use the tinySA-App.
- [Mac or Linux USB](#use-a-mac-or-linux-computer-and-usb) if you use Terminal.

We installed this version over USB on one ZS405 and one ZS406. We checked the card files in a simulator. We haven't installed from the card or used the Windows app on these test radios. The Windows steps follow the [manufacturer's instructions](https://tinysa.org/wiki/pmwiki.php?n=Main.UpdatingTheFirmware).

### Use the memory card

1. Charge the radio first if the battery is low. Stop any running task. Use landscape mode.
2. On the original software, tap **STORAGE > MORE > UPDATE FIRMWARE**. On Radio Recce SA, tap **Home > Settings > Device > Firmware update**. If you can't find the option, use USB instead.
3. Select **RR580.bin**. Look for **RR580** and **RadioRecceSA**. Cancel if the name or version differs.
4. Tap **UPDATE** once. Keep power connected and leave the card in until the radio restarts. If it rejects the file, recheck step 3 and the card. If the current software can't read the update, use USB.

### Use a Windows computer and USB

1. Install [tinySA-App](https://tinysa.org/wiki/pmwiki.php?n=Main.TinySAApp) and its driver for **DFU**, the radio's update mode. Connect the radio by USB. In the app, choose **Tools > Firmware update**.
2. Switch the radio off. Press the side wheel inward and keep it pressed while switching the radio on. Release the wheel. **A black screen is normal now.** Check that the app sees the radio in DFU mode. If menus appear, repeat this step. If the app can't find it, check the driver, USB data cable and port before continuing.
3. Click **Browse**. Choose **RR580.bin** from the extracted folder on the computer. Check the name and click **Upload** once. Leave power and USB connected. Never choose a full erase or change protection settings.
4. Wait for the app to report success. Click **Leave DFU** if the screen stays black in update mode. Let the radio start normally without pressing the wheel.

### Use a Mac or Linux computer and USB

1. Install [dfu-util](https://dfu-util.sourceforge.net/). Open Terminal in the extracted folder. Connect the radio by USB and switch it off. Hold the side wheel inward as you switch it on, then release it. A black screen means the radio may be in update mode (DFU).
2. Run `dfu-util -l`. Look for a single physical STM32 device with ID `0483:df11` and alternate 0 for internal flash. One radio can list several alternate settings. Stop if you can't tell which device you're about to change.
3. Save the original contents first. Make sure there is no earlier `before-RR580.bin` in this folder. Run these two commands.

   ```sh
   dfu-util -d 0483:df11 -a 0 -s 0x08000000:262144 -U before-RR580.bin
   wc -c < before-RR580.bin
   ```

   Expect **262144** bytes. Stop if the read fails or the size differs. Keep this file private. Move it to the receiver's backup folder.
4. Run `dfu-util -l` again. Confirm the same radio and update only its application.

   ```sh
   dfu-util -d 0483:df11 -a 0 -s 0x08000000:leave -D RR580.bin
   ```


5. Wait for the transfer to finish. Keep power and USB connected. The radio should restart. If you're unsure whether it finished, check the installed version before trying again.

## 6. Check that it worked

1. Tap **Home > Settings > Device > About device**. Check your model. Look for **RR580-SAT3** in the version line. That means **2.0 Beta 2**. If Spectrum opens first, tap **Home**.
2. Tap **Home > Help**. Missing pages? Check the card layout in step 4. You can fix the card without installing again.
3. With the cable still joining **CAL** and **RF**, repeat [the self-test](#1-test-your-radio-first). Compare all 14 lines with your photo. If the test pauses, write down the message before continuing. If anything fails, save a photo, check the cable and stop taking measurements. Don't erase calibration to clear a failure.
4. Once every line passes, switch off and remove the short cable. Turn the radio back on. Check **Settings > Device > Date and time** against a clock showing UTC (world time). Check both the date and time even if there's no warning. Reselect your original frequency range.

**You're ready to use the radio.** [Run your first survey](Use-your-radio.md#run-a-survey).

A passing test can't guarantee accuracy or protect the radio from a strong signal. Keep transmitters, powered antenna feeds and signals of unknown strength disconnected. See the [manufacturer's input limits](https://tinysa.org/wiki/pmwiki.php?n=TinySA4.Specification).

## Go back to the original software

1. Save your files and settings if the radio still starts. If an update was interrupted and the radio won't start, use USB recovery directly.
2. Follow the [Windows](#use-a-windows-computer-and-usb) or [Mac and Linux](#use-a-mac-or-linux-computer-and-usb) steps using the **factory tinySA4 file for this model** from step 2 instead of **RR580.bin**. For dfu-util, keep your original backup safe, use a fresh folder for any new backup and replace only the filename after `-D`. Never install another radio's backup.
3. Restart. Check **CONFIG > VERSION** and repeat the original self-test with the short cable. Compare with your first photo. Restore only backups meant for this radio and software. Keep the card copy until you've checked your files.
4. If USB can't find the radio or the test still fails, stop and see the [factory troubleshooting guide](https://tinysa.org/wiki/pmwiki.php?n=TinySA4.FaultFinding). To [report a beta problem](https://github.com/Radio-Recce/radio-recce-sa/issues/new/choose), include the model, versions, method, exact message and before-and-after results. Keep serial numbers, backups and private recordings out of public reports.
