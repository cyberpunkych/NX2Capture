# USB setup for NX2 Capture

The console NRO becomes a USB device. The Linux client `nx2cap` opens
that gadget. This page covers the cable, the VID:PID, udev, and the
usual connection failures.

A host `lsusb` sighting is not by itself hardware verification of
screenshots, clips, or logs.

## Requirements

- Switch 2 running an NRO that called `nx2_usb_device_start`
- USB data cable from the console to the Linux computer
- `nx2cap` built with libusb (`make nx2cap`)
- Permission to open the USB node

Wireless debugging is not part of this SDK. TCP export is not implemented.

## Gadget identity

| State | Typical `lsusb` ID |
| --- | --- |
| Stock console USB | `057e:2060` |
| Capture NRO running | `057e:4e58` |

`057e:4e58` appears only while a capture NRO has started `usbComms`.
The probe writes `usb transport ready vid=057e pid=4e58` to
`sdmc:/switch/nx2-capture/NX2Capture-Vulkan.log` when start succeeds.

If start fails, the NRO logs `usb transport unavailable` and continues.
`nx2cap` then reports the device as missing.

## Install the udev rule

Without a rule, the gadget node is often `root:root` and a normal user
cannot open it. `nx2cap` then prints that `057e:4e58` is present but
this user cannot open it.

From the repository root:

```sh
sudo cp scripts/99-nx2capture-usb.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules
sudo udevadm trigger
```

Unplug and reconnect the cable, or restart the NRO, so the new mode
applies. The rule grants `plugdev` and the local session (`uaccess`)
mode `0660` on the USB device.

The installing user should be in `plugdev` if the session tag is not
enough:

```sh
groups
```

The rule file:

```text
SUBSYSTEM=="usb", ENV{DEVTYPE}=="usb_device", ATTR{idVendor}=="057e", ATTR{idProduct}=="4e58", MODE="0660", GROUP="plugdev", TAG+="uaccess"
```

## Connect

1. Copy the capture NRO to the SD card and launch it from hbmenu.
2. Plug the USB cable into the computer.
3. Check the gadget:

```sh
lsusb -d 057e:4e58
```

4. Run the client from the SDK root:

```sh
build/nx2cap status
```

A successful status prints `connected` and recent device log lines.

## One client at a time

libusb claims the bulk interface. A second `nx2cap` process fails with a
claim error. Stop the first command, then start the next one.

To record video and USB logs together, use one session:

```sh
build/nx2cap stream -o clip.avi --log nx2cap.log
```

Do not start `nx2cap logs` while that stream is running.

## Offline and permission errors

| Symptom | Meaning | What to do |
| --- | --- | --- |
| `NX2Capture USB device not found` and exit 2 | No `057e:4e58` | Launch the capture NRO, reseat the cable, confirm `lsusb` |
| Device present, cannot open | Node is root-only | Install the udev rule and reconnect |
| Bulk interface could not be claimed | Another `nx2cap` holds it | Stop the other client |
| `nx2cap was built without libusb-1.0` | Client compiled without libusb | Install `libusb-1.0-0-dev` and rebuild |

## What travels over USB

- Handshake (`NX2U` protocol, version 1)
- Screenshot PNG, or raw RGBA when requested
- Telemetry samples
- MJPEG frames for `record`, `clip save`, and `stream`
- Device log lines

The protocol is original to this SDK. Packet layout is in
`include/nx2/usb_proto.h`.

Clips are written on the computer. The normal video path does not write
an AVI to the SD card.

## Probe NRO controls that affect USB tests

The reference app is `NX2Capture-Vulkan`:

- **A** / **B** still write local SD screenshots
- **ZR** logs that video is USB-only and does not write an SD clip
- **+** exits and stops the USB worker

Host commands are listed in [COMMANDS.md](COMMANDS.md).
