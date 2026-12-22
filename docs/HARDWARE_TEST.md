# Hardware test plan — NX2Capture-Vulkan

**Status:** host-built NRO. USB, recording, and streaming are not hardware-verified.

A host compile or structural NRO check is not Switch 2 hardware verification.

## Artifact under test

| Field | Value |
| --- | --- |
| Path | `dist/NX2Capture-Vulkan.nro` |
| Deploy | `dist/deploy/switch/NX2Capture-Vulkan.nro` |
| Build | `./scripts/build.sh` (ounce-devkit Docker) |
| Logs on device | `sdmc:/switch/nx2-capture/NX2Capture-Vulkan.log` and `NX2Capture-Vulkan-stats.log` |
| Screenshots | `sdmc:/switch/nx2-capture/screenshots/` |
| Clips | written by `nx2cap` on the computer, not on the SD card |

Fill size and SHA-256 from the machine under test after copy.

## SD install

1. Copy `dist/deploy/switch/NX2Capture-Vulkan.nro` to `sdmc:/switch/NX2Capture-Vulkan.nro`.
2. The app creates `sdmc:/switch/nx2-capture/` and `screenshots/` on launch.

## Launch

1. Boot kaiHEN on Switch 2.
2. Hold **R** on a native Switch 2 title to enter hbmenu.
3. Start **NX2Capture-Vulkan**.
4. If **+** was held while launching from hbmenu, release it first.
5. If **R** was held at launch, release it before testing opacity. After
   release, **R** raises overlay opacity.

## Expected picture and controls

- Dark background with a rotating colored hexagonal bipyramid.
- Blue overlay panel in the top-left. Compact mode shows FPS and `OPA 100%`.
- **Y** toggles the overlay. **X** cycles modes. D-pad nudges.
- **L** lowers opacity by 25 percent. **R** raises it by 25 percent.
  The panel and `OPA nn%` should change immediately. Floor is 15%.
- Idle overlay FPS stays near 60. No `shot-*.png` appears until **A** or **B**.
- **A** writes one PNG screenshot. **B** writes one PNG plus raw RGBA.
- Stats log instant `fps` and `ft` match the overlay and stay near 60 / 16.7 ms.
- Log line `usb transport ready vid=057e pid=4e58` or `usb transport unavailable`.
- With the NRO running, `lsusb` shows `057e:4e58`. Stock console USB is `057e:2060`.
- With the NRO running and USB connected, `build/nx2cap status` prints `connected`
  and recent log lines. `build/nx2cap logs -o nx2cap.log` writes those logs on
  the computer without reading the SD card.
- **+** returns to hbmenu. If the USB node is `root:root` and `nx2cap`
  cannot open it, install `scripts/99-nx2capture-usb.rules`.
- `build/nx2cap screenshot` pulls a PNG. `build/nx2cap telemetry` prints FPS samples.
- With the console disconnected, `build/nx2cap status` prints the offline error.
- **ZR** logs that video is USB-only and does not write an SD clip.
- **A** and **B** still write screenshots while not mid-readback.
- With USB connected: `build/nx2cap record start -o clip.avi -n 90`.
  The AVI is written on the computer. Idle FPS should stay playable.
- `build/nx2cap clip save -o clip.avi -n 90` also writes the AVI on the computer.
- `build/nx2cap stream -o clip.avi` records until Ctrl-C, then writes one
  `clip.avi` on the computer. `-n 30` is an optional frame limit. The clip
  is not written to the SD card.
- `build/nx2cap stream -o clip.avi --log nx2cap.log` records video and USB
  logs in one session until Ctrl-C. Do not also run `nx2cap logs`.
- Omit `--fps` to keep the real capture rate. `--fps 30` or `--fps 60`
  writes that rate; clip duration should still match the real capture
  time.
- USB screenshot pull should not require an SD screenshot file.
- **+** returns to hbmenu.

## Checklist (fill on device)

| # | Test | Expected | Result (HW) |
| --- | --- | --- | --- |
| B1 | hbmenu lists NX2Capture-Vulkan | Title present | |
| B2 | Launch | No crash; log directory created | |
| G1 | Synthetic geometry | Rotating prism | |
| G2 | Overlay | Blue panel, `OPA 100%` | |
| I1 | **L** | Panel more transparent, `OPA 75%`, log line | |
| I2 | **R** | Panel more solid, opacity rises, log line | |
| I3 | **+** | Clean return to hbmenu | |
| L1 | SD logs | `overlay opacity L` / `R` lines | |
| V1 | **ZR** | Logs USB-only; no SD clip | |
| V2 | USB record | `nx2cap record start -o clip.avi -n 90` writes the computer file | |
| V3 | USB stream | `nx2cap stream -o clip.avi` records until Ctrl-C and writes one computer AVI | |
