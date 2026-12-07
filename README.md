# PrintBridge for CardputerZero

Turn an old USB printer into a Wi‑Fi printer, and print straight from the Cardputer.

Built for the **Canon FAXPHONE L100** (label model **F162002**, sold as **i‑SENSYS FAX‑L170** in Europe). The app is generic CUPS underneath, so other Canon UFR II / UFRII LT printers should work by changing the model list in `src/platform/print_controller.h`.

```
 phone / PC ──AirPrint / IPP (port 631)──┐
                                          ├─► CUPS on CardputerZero ──USB──► Canon L100
 browser ──PrintBridge web page (8631)───┤        (Canon UFR II LT driver)
 Cardputer keyboard (Files / Note) ──────┘
```

## What you can do

- **Print from any phone or computer** on your network with no app: iPhone/iPad (AirPrint), Android (Default Print Service / Mopria), Mac, Windows and Linux. This goes straight to CUPS, so it **keeps working when the PrintBridge app is closed**.
- **Print from a browser** at `http://<cardputer-ip>:8631`: upload a PDF, photo or text file, pick copies and pages, or paste a note. It's protected by a 6‑digit PIN shown on the Cardputer.
- **Print from the Cardputer itself**: pick a file in `~/Print`, `~/Documents`, `~/Downloads` or `~/Pictures`, or type a note on the keyboard and press TAB.
- **Watch and manage the queue** (yours, the web page's and your phone's jobs) and cancel jobs.

## Hardware hookup

1. Plug the printer's USB‑B cable into the CardputerZero's **left USB‑A port**.
2. Set the **USB‑SW side switch to host mode** (the printer is a USB device; device/gadget mode turns the left ports off).
3. Power the printer on. The Cardputer doesn't power it.
4. Put the Cardputer on Wi‑Fi (or Ethernet) on the same network as your phone/PC.

## One-time setup

1. **Install PrintBridge** (store, or `sudo apt install ./dist/PrintBridge_*_arm64.deb`). This pulls in `cups`, `cups-filters` and `avahi-daemon`.
2. **Get the Canon driver** (Canon doesn't allow redistributing it):
   - Go to Canon's support page for *FAXPHONE L100* (US) or *i‑SENSYS FAX‑L170* (EU) → Drivers → Linux.
   - Download **"UFR II/UFRII LT Printer Driver for Linux"** (V6.40 at the time of writing). The file is `linux-UFRII-drv-v640-…tar.gz`, about 50 MB. Canon lists "Linux ARM" for this package; the app installs the ARM64 `.deb` from inside it.
3. **Open PrintBridge** on the Cardputer. The home screen shows `http://<ip>:8631` and a PIN.
4. On your phone or PC, open that address, enter the PIN, and under **Finish setup** upload the driver `.tar.gz` (or just the `cnrdrvcups-ufr2-*_arm64.deb` from it).
5. On the Cardputer press **8** (Setup), then **Enter**, type the **device password**, and press **Enter** again. Setup will:
   - install the Canon driver (`apt-get install`),
   - find the printer on USB (`lpinfo -v`),
   - create the CUPS queue `Canon_L100` with the L100/L170 PPD and make it the default,
   - turn on sharing (`cupsctl --share-printers`) so Avahi advertises it on the LAN.
6. Press **T** to print a test page.

The password is used only for those commands (`sudo -S -k`), never stored or logged, and wiped from memory afterwards. The app itself runs as your normal user.

## Printing from your devices

| Device | How |
|---|---|
| iPhone / iPad | Share → Print. The printer appears as *Canon FAXPHONE L100 via CardputerZero* (AirPrint). |
| Android | Share → Print → choose the printer (Default Print Service). If it doesn't appear, install *Mopria Print Service*. |
| Mac | System Settings → Printers → Add → pick it from the list (Bonjour). |
| Windows 10/11 | Settings → Printers → Add device. If it doesn't show up: *Add manually* → *Select a shared printer by name* → `http://<ip>:631/printers/Canon_L100`, then choose the driver *Microsoft MS Publisher Imagesetter*. |
| Linux | It's usually auto-detected (IPP Everywhere / cups-browsed); otherwise add `ipp://<ip>:631/printers/Canon_L100`. |
| Any browser | `http://<ip>:8631` (only while the app is open). |

## Keys

| Page | Keys |
|---|---|
| Home | **4** hold = exit · **5** Files · **6** Note · **7** Queue · **8** Setup · **T** test page · **D** dark mode · **R** refresh |
| Files | **F/X** (↑/↓) pick · **Z/C** (←/→) copies · **Enter** print · **R** rescan · **ESC** back |
| Note | type · **Enter** new line · **TAB** print · **fn+Backspace** clear · **ESC** back (the note is kept) |
| Queue | **F/X** pick · **Backspace** cancel job · **R** refresh · **ESC** back |
| Setup | **Enter** run setup · **T** test page · **L** show log · **ESC** back |

`fn+H` shows help on every page; `fn+J` takes a screenshot (saved in `~/Pictures/Screenshots`, which shows up in Files).

## Security

- The web page answers only private-network clients (10/8, 172.16/12, 192.168/16, 169.254/16, 100.64/10, localhost).
- Login uses the PIN on the device screen (a new PIN every launch). After 5 wrong PINs, login locks for 60 s. Sessions use an `HttpOnly; SameSite=Strict` cookie, and every POST needs an `X-PB` header (CSRF guard).
- Uploads are streamed to `~/.cache/printbridge/spool` (mode 0700) and deleted once CUPS has the job. File names are sanitized. Only PDF, PostScript, text and common image types are accepted.
- Commands run without a shell (`fork`/`execvp` with argv), so file names and page ranges can't inject commands.
- CUPS sharing (port 631) follows CUPS's own `@LOCAL` rule, so it's LAN only. To stop sharing: `sudo cupsctl --no-share-printers`.

## Building

This is the CardputerZero Template (C++17, LVGL 9.5, MVVM) with the PrintBridge code added. Build exactly as the template does:

```sh
cmake --workflow --preset cp0-cross-package   # -> dist/PrintBridge_0.1.0_rev1_arm64.deb
REMOTE_USER=pi REMOTE_HOST=<ip> ./deploy.sh  # copy to a device
```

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
| `src/platform/cups_client.*` | `lp`, `lpq`, `lpstat`, `lpoptions`, `cancel` wrappers and output parsers, USB and PPD detection |
| `src/platform/print_controller.*` | Poll thread + worker thread, setup flow, events. Owns the web server |
| `src/platform/web_server.*`, `web_ui.*` | LAN HTTP server, PIN auth, upload streaming, the embedded web page |
| `src/viewmodel/base_viewmodel.*` | Bridges controller snapshots into LVGL subjects; page actions |
| `src/view/screens/*_screen.*` | Home, Files, Note, Queue, Setup |
| `src/platform/linux_input.*` | Full keyboard map (letters, shift, Enter, Backspace, arrows) + per-screen key listener |

### Tests

```sh
tests/run_tests.sh
```

This builds the services on any Linux host and runs them against fake `lp`/`lpstat`/`sudo`/`lpadmin`/`apt-get` scripts in `tests/fakebin`. It covers the output parsers, setup (wrong and right password, driver install from Canon's tarball, queue creation, sharing), web login/CSRF/lockout, upload → `lp` argument mapping, notes, and cancel. `tests/render_harness.cpp` renders the real screens headlessly. The store screenshots come from it.

## Troubleshooting

- **"Printer not on USB"**: check the USB‑SW switch is in host mode, the cable is in the left USB‑A port, and the printer is on. `lsusb` should list `04a9:…` (Canon).
- **Setup says no ARM64 .deb in the archive**: Canon's tarball layout may have changed. Extract it on a PC and upload the `cnrdrvcups-ufr2-*_arm64.deb` directly.
- **Jobs stay in the queue / "Waiting for printer"**: power-cycle the printer, then on the Cardputer run `lpstat -t` and check `/var/log/cups/error_log`.
- **iPhone doesn't see it**: check `systemctl status avahi-daemon` and that the phone is on the same Wi‑Fi (some guest networks block mDNS). As a fallback, use the web page.
- **Remove everything**: `sudo lpadmin -x Canon_L100 && sudo cupsctl --no-share-printers && sudo apt remove printbridge`.

## Before publishing to the store

Fill in `store.author`, `store.source_repo` and a unique 4‑character `store.share_code` in `app-builder.json`, and `APP_MAINTAINER` in `cmake/cm0-package.cmake`. Test on a real device and record the demo video the store requires.

Store notes: `network`, `additional_hardware` and `background_service` are declared `true`. CUPS keeps sharing the printer after the app exits, and the app asks for the device password once during setup (the same pattern as the USB Keyboard app's sudo prompt).

## License

MIT. The template is MIT (M5Stack). The Canon driver is Canon's and is downloaded by the user, not shipped here.
