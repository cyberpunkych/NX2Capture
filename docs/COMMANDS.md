# nx2cap commands

`nx2cap` is the Linux USB client. Build it from the repository root:

```sh
make nx2cap
```

The binary is `build/nx2cap`. Start a capture NRO and connect USB first.
See [USB.md](USB.md).

```sh
build/nx2cap --help
```

## Exit codes

| Code | Meaning |
| --- | --- |
| 0 | Success, or `--help` |
| 1 | Usage error, or the bulk interface could not be claimed |
| 2 | Device missing, permission denied, or client built without libusb |

## status

```sh
build/nx2cap status
build/nx2cap connect
```

Prints `connected` when the handshake succeeds, plus recent log lines.
`connect` is an alias of `status`.

## screenshot

```sh
build/nx2cap screenshot
build/nx2cap screenshot -o shot.png
build/nx2cap screenshot --rgba shot.rgba
build/nx2cap screenshot -o shot.png --rgba shot.rgba
```

Default PNG name: `nx2cap-shot.png`. `--rgba` writes tightly packed
RGBA. USB screenshot pull encodes in memory and does not require an SD
screenshot file.

## telemetry

```sh
build/nx2cap telemetry
build/nx2cap telemetry -n 10
```

Default sample count is 10. Each line is one FPS / frame-time sample
from the NRO.

## record

```sh
build/nx2cap record start -o clip.avi -n 90
build/nx2cap record start -o clip.avi --fps 30
build/nx2cap record stop
```

`record start` receives JPEG frames over USB and writes one AVI on the
computer. Default output: `nx2cap-clip.avi`. Omit `-n` to continue until
Ctrl-C, up to 1800 frames. `record stop` tells the console to stop
sending frames.

## clip save

```sh
build/nx2cap clip save -o clip.avi -n 90
build/nx2cap clip save -o clip.avi --fps 60
```

Same computer-side AVI write as `record start`. Use this when you want
the save-named command.

## stream

```sh
build/nx2cap stream -o clip.avi
build/nx2cap stream -n 30 -o clip.avi
build/nx2cap stream -o clip.avi --log nx2cap.log
build/nx2cap stream -o clip.avi --fps 30 --log nx2cap.log
build/nx2cap stream -o clip.avi --fps 60 --log nx2cap.log
build/nx2cap stream -o clip.avi --frames /tmp/nx2-frames
```

Without `-n`, stream keeps receiving until Ctrl-C, then stops the USB
stream and finishes one AVI. Default output: `clip.avi`. `-n` is an
optional frame limit.

`--log` writes USB logs in the same session. Do not also run
`nx2cap logs`.

`--frames dir` is an optional debug dump of separate JPEG files. It is
not the default.

## logs

```sh
build/nx2cap logs
build/nx2cap logs -o nx2cap.log
```

Default output: `nx2cap.log`. This pulls the USB log ring. The SD card
is not required.

## Clip rate

Omit `--fps` to stamp the AVI from the real capture interval, so a
slower app does not play back fast.

`--fps 30` or `--fps 60` writes that constant rate. Extra frames are
held copies of the latest capture so AVI duration still matches real
capture time. Unique motion stays at the device capture rate.

Format details: [VIDEO.md](VIDEO.md).

## Typical session

```sh
lsusb -d 057e:4e58
build/nx2cap status
build/nx2cap screenshot -o shot.png
build/nx2cap telemetry -n 10
build/nx2cap stream -o clip.avi --log nx2cap.log
# play the app, then Ctrl-C
```

After Ctrl-C, `clip.avi` and `nx2cap.log` are on the computer.
