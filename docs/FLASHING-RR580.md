# Install Radio Recce SA 2.0 (RR580)

For **tinySA Ultra ZS405** and **Ultra+ ZS406** only. **Do not install on ZS407.** [Read why](receiver-checks.md). Stop if the model is uncertain or you have a tinySA Basic. This community firmware changes the menus and replaces the factory application.

We verified a USB installation and all 14 internal tests on one of each supported model. The card update passed file checks in simulation. We have not tested writing RR580 from the card or using the Windows app on these receivers. The Windows app instructions follow the [manufacturer's update guide](https://tinysa.org/wiki/pmwiki.php?n=Main.UpdatingTheFirmware).

**Check the model yourself.** The firmware file identifies the tinySA4 family. An updater accepting the file does not mean your particular Ultra model is supported.

**What you need**

A charged handheld, its working microSD card, a card reader or USB file transfer, a short SMA jumper, a USB data cable and a computer. Allow time for two self-tests. Use one receiver at a time. Close any remote-control software.

## 1. Check the receiver before changing anything

The self-test can reset the live frequency range. Note your start and stop frequencies first.

1. Turn it on normally. On factory firmware, open **CONFIG > VERSION**. On Radio Recce SA, open **Home > Settings > Device > About device**. Record the model, hardware revision and firmware. Photograph the screen.
2. Switch off the receiver. Disconnect the antenna and every other RF connection. Connect **CAL** directly to **RF** on the same handheld with the short jumper. Finger-tighten both ends. Turn the receiver back on. Leave the jumper in place through the final test.
3. Run **CONFIG > SELF TEST** on factory firmware. On Radio Recce SA use **Home > Settings > RF calibration > Self test > Run self test** in landscape. Follow the display prompts and photograph the results before dismissing them.
4. **Stop on a failure or unreadable result.** Check the jumper and repeat with a known-good cable. Resolve any remaining failure before flashing, resetting or recalibrating. A completed test can include failed rows.

## 2. Save a way back

1. Save any open work. On Radio Recce SA use **Settings > Device > Backup and recovery > Save backup**. This saves settings and calibration separately from your recordings. On factory firmware, record custom settings and corrections and use its configuration backup if available.
2. Power off before removing the card. Copy the **entire card** into a dated folder on your computer. Keep backups separate for each receiver. A card copy alone does not back up the installed firmware or internal calibration.
3. Download the matching factory **tinySA4** firmware for your hardware from the [Ultra / Ultra+ archive](https://dfu.tinydevices.org/tinySA4/DFU/). Keep it separate from the beta. Make sure you have a working USB recovery method before proceeding. An update can affect settings or calibration.

## 3. Download and copy the beta

1. Open [Radio Recce SA releases](https://github.com/Radio-Recce/radio-recce-sa/releases). Find **RR580** and expand **Assets**. If the listing or filenames differ, stop. Download **RadioRecceSA-RR580.zip** and **RR580.sha256**. GitHub's automatic source archives are for building the software.
2. Check the ZIP before extracting it. In Windows, open the download folder, right-click the background, select **Open in Terminal** and run this in PowerShell.

   ```powershell
   (Get-FileHash .\RadioRecceSA-RR580.zip -Algorithm SHA256).Hash
   ```

   On macOS use `shasum -a 256 RadioRecceSA-RR580.zip`. On Linux use `sha256sum RadioRecceSA-RR580.zip`. Compare all 64 characters with the first line of **RR580.sha256**, ignoring letter case. Stop on a mismatch.

   ```text
   410d370d1ccadc96ab52dcc71b172eada3b771b8d985ea19092d9f6ed6ad9e42
   ```

3. Choose **Extract All**. Open the extracted folder. Keep a copy of **RR580.bin** on the computer for USB installation.
4. Open the card in your card reader. Alternatively, use **STORAGE > MORE > USB DRIVE** on supported factory versions or **Settings > Storage > USB file transfer** on Radio Recce SA.
5. Copy **RR580.bin** and the **RRSA** folder directly onto the card. Merge the folder and replace the supplied Help and logo files. Keep existing logs. The first level of the card should look like this.

   ```text
   RR580.bin
   RRSA/
       LOGO.RLE
       HELP/
           00.TXT through 16.TXT (17 files)
   ```

   If you see another folder around these items, move them up one level. **RR580.bin** is 240,560 bytes. The card files supply the full Help pages and startup logo even when flashing over USB.
6. Eject the drive on the computer. Exit USB file transfer or put the card back in the powered-off receiver. Turn the receiver on normally.

## 4. Choose one installation method

### A. Update from the card if the menu is available

1. Use landscape mode. Stop any active task. On factory firmware look for **STORAGE > MORE > UPDATE FIRMWARE**. On Radio Recce SA use **Home > Settings > Device > Firmware update**. If the option is missing, use method B.
2. Select **RR580.bin**. Check that the new version shows **RR580** and **RadioRecceSA**. Cancel if the file or version differs. A low-battery warning means you need to charge first.
3. Tap **UPDATE**. Keep power connected and the card inserted until the receiver restarts. If the updater rejects the file, check the download and card. Use method B if your existing firmware cannot read the update.
4. Go straight to step 5 after a successful restart.

### B. USB installation or recovery on Windows

1. Install [tinySA-App](https://tinysa.org/wiki/pmwiki.php?n=Main.TinySAApp) and follow its DFU driver instructions. Connect only the intended receiver by USB. Open **Tools > Firmware update** in tinySA-App. DFU is the receiver's firmware loading mode.
2. Switch the handheld **off**. Press the jog wheel **inward** and hold it while switching power **on**. Release the wheel. **The screen should stay black.** Confirm the updater detects the DFU device. If you see normal menus, repeat this step. If the device is missing, check the driver, data cable and USB port before continuing.
3. Click **Browse** and choose the extracted **RR580.bin** on the computer. Check the filename and click **Upload** once. Keep power and USB connected. Avoid any full-chip erase or changes to protection settings.
4. Wait for success. Click **Leave DFU** if the receiver is still in update mode. Let it start normally without pressing the jog wheel. Continue with step 5.

### B alternative. USB with dfu-util on Linux or macOS

1. Install [dfu-util](https://dfu-util.sourceforge.net/). Open a terminal in the extracted folder. Enter DFU using the jog-wheel sequence above. Run `dfu-util -l`. Confirm a single physical STM32 DFU device with ID `0483:df11` and alternate 0 for internal flash. One device can list several alternate settings. Stop if the target is unclear.
2. To preserve a full recovery copy, use a fresh folder or filename for this unit. Read the flash and check the byte count.

   ```sh
   dfu-util -d 0483:df11 -a 0 -s 0x08000000:262144 -U before-RR580.bin
   wc -c < before-RR580.bin
   ```

   Expect **262144** bytes. Stop if the read fails or the size differs. Keep this file private. Move it to the receiver's backup folder.
3. Check the target again with `dfu-util -l`. Write only the extracted application.

   ```sh
   dfu-util -d 0483:df11 -a 0 -s 0x08000000:leave -D RR580.bin
   ```

4. Wait for the transfer to finish before touching power or USB. On success, the handheld should restart. If the result is unclear, check the installed version before attempting another write.

## 5. Verify the installation

1. At **Home > Settings > Device > About device**, check the model and version. The full build label is `tinySA4_v1.4-RR580-SAT3-RadioRecceSA`. If you started in Spectrum, tap **Home** first.
2. Open **Home > Help**. If full Help is missing, check the card and the folder layout in step 3. Correcting the card files does not require another flash.
3. With only the jumper on CAL and RF, run **Settings > RF calibration > Self test > Run self test**. If paused, record the message before tapping to continue. Check **all 14 rows** for **Pass**, including 10 and 14. Compare with your original results. **Self test complete** alone does not mean every test passed.
4. If anything fails, photograph the screen, check the cable and stop using the receiver for measurements until resolved. Do not erase calibration to clear a failure. A passing internal test does not certify sensitivity, accuracy or overload protection.
5. After a pass, dismiss the results, power off and remove the jumper. Power on, check **Settings > Device > Date and time** against UTC and review your settings. If Home shows **Set UTC in Settings**, set both the date and time before collecting results. Recheck the sweep limits you wrote down in step 1. Keep transmitters, powered feeds and signals of unknown strength disconnected. Follow the [input limits](https://tinysa.org/wiki/pmwiki.php?n=TinySA4.Specification).

## Return to factory firmware

1. Save your files and settings while the receiver is working. If it cannot boot after an interrupted update, go directly to USB recovery. A blank display in DFU mode is expected.
2. Follow method B with the matching factory **tinySA4 .bin** from step 2 in place of **RR580.bin**. For dfu-util, replace only the filename following `-D`. Use the application image for your model. Never flash another unit's backup.
3. Restart, check **CONFIG > VERSION** and repeat the original factory self-test with the jumper. Compare with the original record. Restore only backups explicitly compatible with that firmware and receiver. Keep the card backup until you have verified your files and settings.
4. If USB recovery cannot detect the device, or a test still fails, stop and consult the [factory troubleshooting guide](https://tinysa.org/wiki/pmwiki.php?n=TinySA4.FaultFinding). For beta issues, report your model, software versions, installation route, exact message and before/after results. Keep serial numbers and backups private.
