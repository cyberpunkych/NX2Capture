# NX2 Capture SDK architecture

CAP-01 recorded the architecture. CAP-02 adds telemetry. CAP-03 adds an
in-process Vulkan overlay. CAP-08 starts the Vulkan probe NRO. CAP-04 adds
in-process screenshots. CAP-05 adds USB connect, screenshot pull, and a
telemetry stream. CAP-06 adds bounded async MJPEG recording and a USB
JPEG stream.

The SDK is a standalone Switch 2 homebrew library for **this process's own**
frames, screenshots, optional video, USB or TCP export, and local telemetry.
It must not modify kaiHEN, hbloader, firmware, NAND, game ports, demos, or
the shared toolchain until a later hardware-tested SDK says otherwise.

Compatibility classifications live in [COMPATIBILITY.md](COMPATIBILITY.md).
Delivery order lives in [ROADMAP.md](ROADMAP.md).

## Design rules

1. Capture what the calling NRO already owns: Vulkan images, SDL renderer
   targets, or a CPU framebuffer. System-wide and other-process capture are
   out of the default path.
2. Classify every capability before coding it. Host compilation is not
   hardware verification.
3. Prefer public libounce, OunceVK, and SDL2 APIs. Undocumented TIPC, game
   hooks, and patched loaders stay research references.
4. Fail closed. A missing service, usage flag, or permission returns a
   typed error. The SDK does not escalate privilege or patch kaiHEN.
5. Keep GPL capture tools as design references. Do not copy their sources
   into this tree.

## Scope

In scope for the SDK:

- Frame grab of the caller's current picture
- Screenshot to `sdmc:`
- Optional later video encode of those frames
- Optional USB device-mode or TCP export
- In-process overlay / HUD
- Telemetry that a normal NRO can query

Out of scope for P0:

- HOME menu, OS overlays, or other titles
- Game capture through `grc:d` or an encoder session inside a title
- Tesla / nx2-flow in-game overlays that inject into another process
- kaiHEN plugin capture, patched hbloader, or subsdk hooks
- Clock, voltage, or fan **control**

## Runtime placement

```text
NRO (hbmenu / kaiHEN, unmodified)
  |
  +-- app render path (Vulkan / SDL2+GLES / libounce Framebuffer)
  |
  +-- nx2-capture (future library)
        capture -> convert -> optional encode -> sink
        telemetry sampler
        optional in-process overlay
```

The first consumer is a dedicated probe NRO in this repository, not a game
port.

## Capture sources

### Vulkan (OunceVK)

Public path already used on this machine:

- `vkCreateInstance`, `vkCreateViSurfaceNN`, swapchain, present
- Offscreen color image with `VK_IMAGE_USAGE_TRANSFER_SRC_BIT`
- `vkCmdCopyImageToBuffer` into host-visible memory
- Fence wait, `vkMapMemory`, CPU read

Hardware evidence on 2026-12-22 (Europe/Moscow): VulkanBindlessDiag copied
an offscreen color target to the CPU and matched expected pixels. That
verifies **GPU-to-CPU readback of an owned image**. It does not verify
swapchain readback.

Swapchain capture needs `VK_IMAGE_USAGE_TRANSFER_SRC_BIT` on the swapchain
images. VulkanHello requests color attachment and, when advertised,
`TRANSFER_DST`. It does not request `TRANSFER_SRC`. The capture path is:

1. Query `VkSurfaceCapabilitiesKHR::supportedUsageFlags`.
2. If `TRANSFER_SRC` is present, create the swapchain with that usage and
   copy the acquired image after rendering, before present.
3. If `TRANSFER_SRC` is absent, render to an owned color image that has
   `TRANSFER_SRC`, copy that image, then blit or draw it to the swapchain.

P0 uses a synchronous copy plus fence. Async copies (double-buffered
staging, timeline or fence polling, no `vkQueueWaitIdle` on the present
path) are a later performance step after the synchronous path is
hardware-tested.

### SDL2

Installed `switch-sdl2 2.28.5-4` exposes `SDL_RenderReadPixels`. SDL2Hello
on this machine draws through `VIDEO_DRIVER_SWITCH` → NWindow + EGL →
OunceVK GLES. First hardware boot verified drawing, not readback.

P0 SDL capture:

1. After the app finishes drawing and **before** `SDL_RenderPresent`, call
   `SDL_RenderReadPixels` on the default target.
2. Record format, pitch, and whether the renderer is accelerated GLES2 or
   software.
3. If `SDL_RenderReadPixels` fails, fall back only when the app uses the
   software renderer and `SDL_GetWindowSurface` is valid.

Do not assume `SDL_GL_GetDrawableSize` plus `glReadPixels` until a probe
logs the current GLES context.

### libounce Framebuffer

`framebufferCreate` / `framebufferBegin` / `framebufferEnd` and
`framebufferMakeLinear` are in the installed headers and `libounce_core.a`.
A CPU NRO can screenshot the linear shadow buffer it just wrote. This path
is header-and-symbol only until a probe runs on device.

### Paths that are not default capture

| Path | Why it is not P0 |
| --- | --- |
| `caps:sc` raw/JPEG screenshot | System capture service. Likely needs extra privilege. Not runtime-tested here. |
| `grc:d` movie stream | SysDVR's Switch 1 game-recording service. Sysmodule design. |
| VI2 present APIs | Public VI2 is display/present/query, not a documented capture interface. |
| OunceDVR `gsv:t` / `vi2` TIPC (`0083`) | kaiHEN plugin plus patched kaiHEN/hbloader. Needs kaiHEN changes. |
| nx2-flow overlay inside a launched game | Game-loader process, not a normal NRO library. |

## Frame object

A captured frame is owned CPU memory:

| Field | Meaning |
| --- | --- |
| `width`, `height` | Pixel size |
| `format` | RGBA8, BGRA8, or NV12 |
| `pitch` | Bytes per row |
| `timestamp_ns` | Capture time |
| `source` | Vulkan, SDL, or Framebuffer |
| `pixels` | Tight or pitched buffer |

P0 stores uncompressed frames. Color conversion (RGBA ↔ NV12) is a later
CPU step needed by a hardware encoder, if one becomes available.

## Sinks

1. **Screenshot file** on `sdmc:` (PPM or BMP first; JPEG later).
2. **In-process overlay** that draws telemetry on the caller's own target.
3. **TCP** using libounce BSD sockets, after a probe shows sockets work
   from an NRO.
4. **USB device mode** using `usb:ds` / `usbComms`, after a probe shows an
   NRO can enumerate. OunceDVR and SysDVR show the shape of a bulk
   transport; this SDK will use a new protocol, not their packet formats.

USB host mode (`usb:hs`) is for attached devices, not for exporting capture
to a PC.

## Encoding

Hardware **decode** is public: `switch2/video/decoder.h` and `viddec`
(H.264, VP9, AV1, VP8). That is playback, not capture.

Hardware **encode** has no public libounce API in the installed headers.
OunceDVR reports a Switch 2 OS encoder capped at 1080p, reached from a
kaiHEN plugin and game-side hooks. Vulkan Video encode entry points exist
in the Khronos headers shipped with OunceVK; OunceVK documents only
Vulkan 1.0–1.4, `VK_KHR_surface`, `VK_KHR_swapchain`, and
`VK_NN_vi_surface`.

CAP-06 video is CPU-side: libjpeg-turbo MJPEG of owned frames, written as
AVI on a worker. Hardware H.264 stays blocked until a public API or a
runtime probe shows a usable encoder **without** kaiHEN changes.

## Telemetry

Split into two layers:

**Self telemetry (P0, no extra services required in principle)**

- App FPS from present timestamps
- Process memory: `svcGetInfo` `InfoType_TotalMemorySize` /
  `InfoType_UsedMemorySize`
- Thread CPU time: `InfoType_ThreadTickCount` if the kernel allows it
- Idle ticks: `InfoType_IdleTickCount` on the calling core
- Docked vs handheld: `appletGetOperationMode`
- Display refresh: `vi2QueryDisplayRefreshRate` if VI2 init succeeds

**System telemetry (probe first)**

Status-Monitor-Overlay's Switch 1 map, all untested on this Switch 2:

- CPU/GPU/EMC clocks: `clkrst` (or older `pcv`)
- Temperatures: `ts`, `tc` skin, optional `i2c`
- Fan level: `fan` (read only)
- Battery: `psm`
- GPU load: `nv` ioctl `0x80044715` used by Status-Monitor-Overlay; that
  ioctl name is **not** in installed `nvidia/ioctl.h`

nx2-flow's overlay estimates CPU from thread ticks and GPU busy time inside
the game loader. That is a useful algorithm reference, not an NRO API.

Any system service that fails with a permission error is classified
`needs extra privileges` after the probe, not before.

## USB and network

Installed and exported from `libounce_core.a`:

- `usbDsInitialize`, `usbCommsInitialize`
- `socketInitialize`, `nifmInitialize`, `bsdInitialize`

OunceDVR's plugin uses `usb:ds` bulk endpoints on Switch 2 and also TCP.
That is upstream runtime evidence under a kaiHEN plugin, not an NRO test
from this project. SysDVR uses the same `usb:ds` pattern on Switch 1.

P0 export waits for an NRO probe of sockets and `usb:ds`. Until then the
only sink is a local screenshot.

## Async GPU-to-CPU transfers

Vulkan already requires a GPU→CPU copy for readback. P0 waits on a fence.
A later ring of staging buffers can overlap copy and encode:

```text
frame N:   render owned target
frame N:   copy to staging[N % 2]
frame N+1: map staging[(N-1) % 2] after its fence
```

Host compilation of that pattern is not verification. BindlessDiag only
proved a synchronous diagnostic readback.

## Privilege and kaiHEN boundary

| Class | Meaning for this SDK |
| --- | --- |
| NRO default | hbmenu homebrew, unmodified kaiHEN |
| Extra privileges | Service denied to a normal NRO; needs a plugin, sysmodule, or higher `sm` rights |
| kaiHEN changes | Patched kaiHEN, hbloader, or global subsdk load, as OunceDVR currently requires |

P0 stays inside **NRO default**. If a probe shows USB or `caps:sc` needs
more rights, that feature moves off P0 rather than driving a kaiHEN patch.

## Library layout

```text
include/nx2/telemetry.h      CAP-02 public telemetry API
include/nx2/telemetry_vk.h   optional Vulkan timestamp helper
src/telemetry.c
src/telemetry_math.c
src/telemetry_vk.c
tests/test_telemetry_math.c
```

Capture, convert, sink, overlay, and probe NROs are still unimplemented.

Public API sketch:

```c
nx2cap_init(const nx2cap_config *);
nx2cap_capture_vulkan(...);
nx2cap_capture_sdl(...);
nx2cap_screenshot_sdmc(const nx2cap_frame *, const char *path);
nx2cap_telemetry_sample(nx2cap_telemetry *);
nx2cap_exit(void);
```

## Hardware test policy

A capability becomes `verified on Switch 2` only after a physical run with
NRO hash, log, and pass/fail. This CAP-01 audit did not build or launch a
capture NRO.

Existing project evidence reused here:

- Vulkan present path: VulkanHello hardware success; BindlessDiag log
- Vulkan offscreen GPU readback: BindlessDiag copied log
- SDL2 drawing: SDL2Hello first-boot photo
- Everything else in this document is header, symbol, or upstream research
