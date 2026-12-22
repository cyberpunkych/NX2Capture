# NX2 Capture SDK

In-process capture library for Switch 2 homebrew. An NRO that links this
SDK can publish its own frames, screenshots, telemetry, and logs to a
Linux computer over USB. Capture stays inside the calling process: the
library reads images the NRO already owns.

The Linux client is `nx2cap`. The reference console app is
`NX2Capture-Vulkan`.

A host compile is not Switch 2 hardware verification.

## What other projects reuse

| Piece | Role |
| --- | --- |
| `include/nx2/` and `src/` | C library a Switch 2 NRO compiles in |
| `client/nx2cap.c` | Linux USB client |
| `probe/vulkan/` | Reference NRO that starts the USB gadget |
| `scripts/99-nx2capture-usb.rules` | Linux udev rule for VID:PID `057e:4e58` |
| `docs/` | Embedding, USB setup, and client commands |

## Documentation

- [docs/EMBEDDING.md](docs/EMBEDDING.md) — compile the SDK into another NRO, with C and CMake examples
- [docs/USB.md](docs/USB.md) — cable, gadget ID, udev, and connection checks
- [docs/COMMANDS.md](docs/COMMANDS.md) — `nx2cap` commands and options
- [docs/VIDEO.md](docs/VIDEO.md) — MJPEG clip format and limits
- [docs/HARDWARE_TEST.md](docs/HARDWARE_TEST.md) — probe NRO hardware checklist
- [ARCHITECTURE.md](ARCHITECTURE.md), [COMPATIBILITY.md](COMPATIBILITY.md), [ROADMAP.md](ROADMAP.md)
- [LICENSE.md](LICENSE.md)

## Layout

```text
include/nx2/     public headers
src/             library sources
client/nx2cap.c  Linux client
probe/vulkan/    NX2Capture-Vulkan reference NRO
scripts/         probe build, shader embed, udev rule
tests/           host unit tests
docs/            reuse and hardware notes
```

Public headers:

| Header | Purpose |
| --- | --- |
| `nx2/telemetry.h` | Frame and process telemetry |
| `nx2/telemetry_vk.h` | Optional Vulkan timestamps |
| `nx2/overlay.h` | In-process HUD layout |
| `nx2/overlay_vk.h` | Vulkan overlay drawer |
| `nx2/capture.h` | PNG / RGBA screenshots |
| `nx2/capture_vk.h` | Vulkan image readback |
| `nx2/capture_sdl.h` | SDL2 renderer readback |
| `nx2/usb_device.h` | Device-side USB transport |
| `nx2/usb_proto.h` | `NX2U` packet format |
| `nx2/video.h` | MJPEG encode and JPEG stream |

## Build the Linux client

Debian/Ubuntu packages:

```sh
sudo apt-get install build-essential pkg-config libusb-1.0-0-dev libjpeg-dev zlib1g-dev
```

From the repository root:

```sh
make nx2cap
```

The binary is `build/nx2cap`. That target needs `cc`, `libjpeg`, and
`libusb-1.0`. If `pkg-config` does not find libusb, `nx2cap` still
compiles, then prints that it was built without libusb and exits 2.

Host tests:

```sh
make test
```

`make test` builds `nx2cap` and the unit tests. When `057e:4e58` is
absent, it also checks the offline USB error.

## USB setup

1. Install the udev rule once, then reconnect the cable:

```sh
sudo cp scripts/99-nx2capture-usb.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules
sudo udevadm trigger
```

2. Start an NRO that called `nx2_usb_device_start` (the probe, or your
   own app). Stock console USB is `057e:2060`. While the capture NRO is
   running, `lsusb` should show `057e:4e58`.

3. From the same computer:

```sh
build/nx2cap status
```

If the gadget is missing, `nx2cap` prints `NX2Capture USB device not found`
and exits 2. If `057e:4e58` is present but the USB node is root-only,
install the udev rule. Only one `nx2cap` process can claim the interface.

Details: [docs/USB.md](docs/USB.md).

## Main commands

Start the capture NRO and connect USB first.

```sh
build/nx2cap status
build/nx2cap screenshot -o shot.png
build/nx2cap screenshot --rgba shot.rgba
build/nx2cap telemetry -n 10
build/nx2cap record start -o clip.avi -n 90
build/nx2cap record stop
build/nx2cap clip save -o clip.avi -n 90
build/nx2cap stream -o clip.avi
build/nx2cap stream -n 30 -o clip.avi
build/nx2cap stream -o clip.avi --log nx2cap.log
build/nx2cap logs -o nx2cap.log
```

`stream` without `-n` records until Ctrl-C, then finishes one AVI on the
computer. Clips are MJPEG AVI, quality 70, written on the computer. Video
is USB-only; there is no SD clip fallback. Use `stream --log` when you
need video and logs in one session. Do not run `logs` and `stream` at the
same time.

Full option list: [docs/COMMANDS.md](docs/COMMANDS.md).

## Embed in another NRO

Add `include/` to the compile path and compile the library sources your
app needs. A USB screenshot and stream consumer typically needs:

```text
src/usb_device.c
src/usb_proto.c
src/video.c
src/capture.c
src/capture_vk.c
```

Link `jpeg`, `z`, and `m` on Switch 2. Start USB after you know the
surface size:

```c
#include "nx2/usb_device.h"
#include "nx2/usb_proto.h"
#include "nx2/video.h"

if (nx2_usb_device_start(1280, 720) == 0)
    nx2_usb_device_publish_log("usb transport ready");
if (nx2_vid_init(1280, 720) != 0)
    /* video optional; USB status and logs can still run */;
```

On each presented frame, publish logs with `nx2_usb_device_publish_log`,
honor `nx2_usb_device_take_shot_request`, and submit owned RGBA or a
Vulkan `TRANSFER_SRC` copy. Stop video, then call `nx2_usb_device_stop`
before leaving the NRO.

Worked C and CMake examples: [docs/EMBEDDING.md](docs/EMBEDDING.md).
The probe in `probe/vulkan/source/main.c` is the full reference loop.

## Build the probe NRO

The Switch 2 probe needs Docker image `ounce-devkit`:

```sh
./scripts/build.sh
```

Output: `dist/NX2Capture-Vulkan.nro`. Copy
`dist/deploy/switch/NX2Capture-Vulkan.nro` to `sdmc:/switch/`.

Probe controls: **Y** overlay, **X** modes, **L**/**R** opacity,
**A** PNG screenshot, **B** PNG plus raw RGBA, **ZR** reports that video
is USB-only, **+** exit.

## Scope

The SDK captures the calling NRO's own Vulkan images, SDL renderer
targets, or CPU frames. It does not capture HOME, other titles, or the
composed display. It does not patch kaiHEN, hbloader, firmware, or NAND.
