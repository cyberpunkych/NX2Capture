# Video recording and USB stream

Host tests are not Switch 2 hardware verification. Recording and USB
streaming stay unverified until a console run.

## Encoder choice

No public Switch 2 hardware encoder is available to a normal NRO. The
installed headers expose decode (`viddec`) only. Vulkan Video encode is
not documented by OunceVK. The kaiHEN / OunceDVR encoder path is out of
scope.

CAP-06 therefore uses the low-cost software path already in the Switch
portlibs: libjpeg-turbo MJPEG.

## Format

- Clip container: AVI with `MJPG` video, written by `nx2cap` on the computer
- Frame codec: JPEG, quality 70
- Target rate: at most 30 captures per real second, using elapsed time
- Default clip playback rate is stamped from the real capture interval, so a
  slower game does not play back fast
- `--fps 30` or `--fps 60` writes that constant rate. Extra frames are
  held copies of the latest capture so AVI duration still matches real
  capture time. Unique motion stays at the device capture rate.
- Resolution: current swapchain size, typically 1280x720
- USB stream: one MJPEG AVI written by `nx2cap stream` on the computer

The console encodes frames and sends them over USB. The normal video path
does not write clip files to the SD card.

## Limits

- Device-side recording stops at 1800 frames, about 60 seconds at 30 fps
- `nx2cap stream` without `-n` keeps receiving until Ctrl-C, then finishes
  one AVI on the computer
- Encode runs on a worker thread
- The render loop copies a completed GPU readback into a 2-slot ring and
  returns. If both slots are full, the frame is dropped
- The USB JPEG queue holds 8 frames. If the client falls behind, later
  frames are dropped
- Screenshot requests take priority over video readback
- There is no per-frame blocking SD write on the render loop
- **ZR** does not record. Video is USB-only, including when the cable is
  unplugged. There is no SD fallback.

## Linux client

Build with `make nx2cap`. USB setup is in [USB.md](USB.md). The full
command list is in [COMMANDS.md](COMMANDS.md).

Start `NX2Capture-Vulkan` and connect USB first.

```sh
build/nx2cap record start -o clip.avi -n 90
build/nx2cap clip save -o clip.avi -n 90
build/nx2cap stream -o clip.avi
build/nx2cap stream -n 30 -o clip.avi
build/nx2cap stream -o clip.avi --log nx2cap.log
build/nx2cap stream -o clip.avi --fps 30 --log nx2cap.log
build/nx2cap stream -o clip.avi --fps 60 --log nx2cap.log
```

`record start`, `clip save`, and `stream` receive JPEG frames over USB and
write one AVI on the computer. Omit `--fps` to stamp the AVI from the
elapsed capture time. `--fps 30` or `--fps 60` writes that constant rate
and holds frames as needed so duration still matches real capture time.
Omit `-n` on record to continue until Ctrl-C, up to 1800 frames. Omit
`-n` on `stream` to continue until Ctrl-C; the client then stops the USB
stream and finishes the computer AVI. `-n` remains an optional stream frame limit. `record stop` only
tells the console to stop sending frames. `--frames dir` is an optional
debug dump of separate JPEG files; it is not the default. Stream does
not write the clip to the SD card. `--log` writes USB logs in the same
session. Only one `nx2cap` process can claim the bulk interface.

USB screenshot pull encodes the PNG in memory and does not require an SD
screenshot file. Local **A**/**B** screenshots can still write SD files.
