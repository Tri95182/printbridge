# PrintBridge for CardputerZero

Turn old USB printers into Wi‑Fi printers, and print straight from the Cardputer.

Plug one or more USB printers into the CardputerZero, run Setup once, and every phone and computer on your network can print to them over AirPrint / IPP, even when the app is closed. While the app is open you can also print files and typed notes from the Cardputer, and upload PDFs or photos from any browser.

```
 phone / PC ──AirPrint / IPP (port 631)──┐
                                          ├─► CUPS on CardputerZero ──USB──► printer 1
 browser ──PrintBridge web page (8631)───┤                         └──USB──► printer 2
 Cardputer keyboard (Files / Note) ──────┘
```

## Supported printers

PrintBridge does not hard-code printer models. Setup reads each USB printer's IEEE 1284 ID and picks the best driver from everything installed, the way desktop "Add printer" dialogs do:

- **Free drivers, installed with the app** (recommended packages `printer-driver-all`, `foomatic-db-compressed-ppds`, `openprinting-ppds`): Brother lasers (brlaser), HP (hpcups, foo2zjs), Epson inkjets (escpr), Samsung / Xerox (splix), Gutenprint (many Canon and Epson inkjets), OKI, Fuji Xerox, Kodak, Dymo and Brother P‑touch label printers, plus thousands of PCL / PostScript models from the OpenPrinting database.
- **Generic PostScript / PCL** for printers whose ID says they speak those languages.
- **Maker-only drivers** (for example Canon's UFR II lasers): download the maker's **Linux ARM64** package (`.deb` or `.tar.gz`) and upload it on the web page. Setup installs it. Drivers built only for PCs (x86) cannot run on the Cardputer.

If the automatic pick is wrong, choose a different driver for that printer on the web page (**Set up printers → Choose driver**), then run Setup again.

Tested on hardware: **Canon FAXPHONE L100** (Canon UFR II LT driver, uploaded) and **Brother HL‑2240** (brlaser).

## What you can do

- **Print from any phone or computer** with no app: iPhone/iPad (AirPrint), Android (Default Print Service / Mopria), Mac, Windows and Linux.
- **Print from a browser** at `http://<cardputer-ip>:8631`: pick a printer, upload a PDF, photo or text file, choose copies and pages, or paste a note. Protected by a 6‑digit PIN shown on the Cardputer.
- **Print from the Cardputer**: pick a file in `~/Print`, `~/Documents`, `~/Downloads` or `~/Pictures`, or type a note and press TAB. **F/X** on the Home screen picks which printer.
- **Manage the queue** for all printers (yours, the web page's and your phone's jobs) and cancel jobs.

## Hardware hookup

1. Plug printers into the CardputerZero's **left USB‑A** and **left USB‑C** ports (USB‑C to USB‑B cable, or an adapter). For more printers use a **powered** USB hub, because the two ports share a 1 A limit.
2. Set the **USB‑SW side switch to host mode**.
3. Power the printers on. The Cardputer does not power them.
4. Put the Cardputer on Wi‑Fi (or Ethernet) on the same network as your phone/PC.

## One-time setup

1. **Install PrintBridge** (store, or `sudo apt install ./dist/PrintBridge_*_arm64.deb`). This pulls in CUPS, Avahi and the free driver collection.
2. **Open PrintBridge.** The Home screen lists any new printers and shows `http://<ip>:8631` with a PIN.
3. *(Only for maker-only drivers.)* On your phone or PC, open that address, enter the PIN, and under **Set up printers → Printer needs the maker's driver?** upload the package. For a Canon UFR II laser, that's Canon's **"UFR II/UFRII LT Printer Driver for Linux"** `.tar.gz` from canon.com.
4. On the Cardputer press **8** (Setup), then **Enter**, type the **device password**, and press **Enter** again. For each printer Setup will:
   - install an uploaded driver package, if there is one,
   - find the printer on USB (`lpinfo -v`), skipping fax interfaces of fax/printer combos,
   - pick a driver and create a CUPS queue named after the printer (e.g. `Brother_HL-2240_series`),
   - share every printer on the network (`cupsctl --share-printers`) so Avahi advertises it.
   Printers that already have a queue are left alone, apart from moving a queue off a fax interface or applying a driver you chose on the web page.
5. Press **T** to print a test page on the selected printer.

The password is used only for those commands (`sudo -S -k`), never stored or logged, and wiped from memory afterwards. The app itself runs as your normal user.

## Printing from your devices

| Device | How |
|---|---|
| iPhone / iPad | Share → Print. Printers appear by name (AirPrint). |
| Android | Share → Print → choose the printer (Default Print Service). If none appear, install *Mopria Print Service*. |
| Mac | System Settings → Printers → Add → pick it from the list (Bonjour). |
| Windows 10/11 | Settings → Printers → Add device. If it doesn't show up: *Add manually* → *Select a shared printer by name* → `http://<ip>:631/printers/<queue>` (the web page lists the exact addresses), then choose *Microsoft MS Publisher Imagesetter*. |
| Linux | Usually auto-detected (IPP Everywhere / cups-browsed); otherwise add `ipp://<ip>:631/printers/<queue>`. |
| Any browser | `http://<ip>:8631` (only while the app is open). |

## Keys

| Page | Keys |
|---|---|
| Home | **F/X** choose printer · **4** hold = exit · **5** Files · **6** Note · **7** Queue · **8** Setup · **T** test page · **D** dark mode · **R** refresh |
| Files | **F/X** (↑/↓) pick · **Z/C** (←/→) copies · **Enter** print · **R** rescan · **ESC** back |
| Note | type · **Enter** new line · **TAB** print · **fn+Backspace** clear · **ESC** back (the note is kept) |
| Queue | **F/X** pick · **Backspace** cancel job · **R** refresh · **ESC** back |
| Setup | **Enter** set up all printers · **T** test page · **L** show log · **ESC** back |

`fn+H` shows help on every page; `fn+J` takes a screenshot (saved in `~/Pictures/Screenshots`, which shows up in Files).

## Security

- The web page answers only private-network clients (10/8, 172.16/12, 192.168/16, 169.254/16, 100.64/10, localhost).
- Login uses the PIN on the device screen (a new PIN every launch). After 5 wrong PINs, login locks for 60 s. Sessions use an `HttpOnly; SameSite=Strict` cookie, and every POST needs an `X-PB` header (CSRF guard).
- Uploads are streamed to `~/.cache/printbridge/spool` (mode 0700) and deleted once CUPS has the job. File names are sanitized. Only PDF, PostScript, text and common image types are accepted.
- Commands run without a shell (`fork`/`execvp` with argv), so file names and page ranges can't inject commands.
- CUPS sharing (port 631) follows CUPS's own `@LOCAL` rule, so it's LAN only. To stop sharing: `sudo cupsctl --no-share-printers`.


## Building

This is the CardputerZero Template (C++17, LVGL 9.5, MVVM) with the PrintBridge code added. Cross-build as the template does (`cmake --workflow --preset cp0-cross-package`), or build on the device:

### Building and updating on the device

No cross toolchain needed. On the Cardputer (needs `cmake ninja-build libpng-dev libjpeg62-turbo-dev libfreetype-dev libfmt-dev zlib1g-dev`; the first build takes about 40 minutes, so add swap if RAM is tight):

```sh
cd ~/printbridge && git pull
cmake --preset cp0-native -DCM0_SDK_ROOT=/        # first time only
cmake --build --preset cp0-native-rel -j2
cd build/cp0-native && cpack -C Release -G DEB -B ~/printbridge/dist
sudo apt install -y ~/printbridge/dist/PrintBridge_*_arm64.deb
```

Installing or removing the package closes a running PrintBridge first (`preinst`/`prerm`). Printer sharing through CUPS keeps working. Reopen the app from the launcher afterwards.

Desktop simulator presets (`linux-x86-64`, `darwin-*`) still work. The services run there too, using your desktop's CUPS if it's installed. Windows isn't supported, because the services use POSIX `fork`/`exec`.


### Layout

| Path | What |
|---|---|
| `src/platform/process.*` | Runs CLI tools with argv, stdin, timeout (no shell) |
| `src/platform/cups_client.*` | CUPS CLI wrappers and parsers, USB printer detection (sysfs, IEEE 1284 IDs), driver ranking, queue naming |
| `src/platform/print_controller.*` | Poll + worker threads, multi-printer setup, saved driver choices, events. Owns the web server |
| `src/platform/web_server.*`, `web_ui.*` | LAN HTTP server, PIN auth, uploads, printer and driver APIs, the embedded web page |
| `src/viewmodel/base_viewmodel.*` | Bridges controller snapshots into LVGL subjects; page actions; current printer |
| `src/view/screens/*_screen.*` | Home, Files, Note, Queue, Setup |
| `src/platform/linux_input.*` | Full keyboard map + per-screen key listener |

### Tests

```sh
tests/run_tests.sh
```

Builds the services on any Linux host and runs them against fake `lp`/`lpstat`/`lpinfo`/`lpadmin`/`sudo`/`apt-get` scripts in `tests/fakebin` and a fake USB sysfs tree with a Canon fax/printer combo and a Brother. Covers the parsers and IEEE 1284 handling, driver ranking (including "L100 must not match L1000" and never picking a fax driver), setup (wrong/right password, driver install from a Canon tarball, moving an old queue off the fax interface, adding a second printer, re-running safely, applying a driver chosen on the web), printing to a chosen printer or the default, cancel, web login/CSRF/lockout and the HTTPS-first fallback. `tests/render_harness.cpp` renders the real screens headlessly; the store screenshots come from it.

## Troubleshooting

- **A printer is "not set up" / "no driver"**: open the web page → **Set up printers → Choose driver** to see what's installed for it. If the list is empty, install the right free driver package (the hint says which) or upload the maker's ARM64 Linux driver, then run Setup.
- **"CUPS cannot see it"**: check the USB‑SW switch is in host mode, the cable, and power. `lsusb` should list the printer.
- **Wrong output (garbage pages, nothing prints)**: pick another driver on the web page and re-run Setup. For fax/printer combos, make sure the queue isn't on the fax side: `lpstat -v` should not show `FAX` in the address.
- **Jobs stay in the queue / "Waiting for printer"**: power-cycle the printer, then check `lpstat -t` and `/var/log/cups/error_log`.
- **iPhone doesn't see a printer**: check `systemctl status avahi-daemon` and that the phone is on the same Wi‑Fi (guest networks often block mDNS). As a fallback, use the web page.
- **Remove a printer**: `sudo lpadmin -x <queue>`. **Stop sharing**: `sudo cupsctl --no-share-printers`.

## Before publishing to the store

Fill in `store.author.display_name` and a unique 4‑character `store.share_code` in `app-builder.json`, and `APP_MAINTAINER` in `cmake/cm0-package.cmake`. Test on a real device and record the demo video the store requires.

Store notes: `network`, `additional_hardware` and `background_service` are declared `true`. CUPS keeps sharing printers after the app exits, and the app asks for the device password during setup (the same pattern as the USB Keyboard app's sudo prompt). Installing or removing the package closes a running PrintBridge first.

## License

MIT. The template is MIT (M5Stack). Maker-only drivers are downloaded by the user and are not shipped here.
