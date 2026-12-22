# Compatibility audit (CAP-01)

Date: 2026-12-22 (Europe/Moscow).

This audit does **not** claim hardware verification from host compilation.
A row is **verified on Switch 2** only when this machine's project already
has on-device evidence, or when the row is limited to that evidence.

## Classification labels

| Label | Meaning |
| --- | --- |
| verified on Switch 2 | On-device evidence already recorded for this project |
| present in headers but not runtime-tested | Public declaration and usually a linked symbol; no capture/telemetry probe yet |
| needs extra privileges | Service or ioctl is a system/sysmodule/plugin interface, or homebrew access is doubtful |
| needs kaiHEN changes | Working designs currently replace kaiHEN, hbloader, or load hooks into games |
| unavailable/unknown | No public API, or Switch 2 behavior is not known |

A capability can pick up a second label in notes. The **primary** label is
the one that gates implementation.

## Installed SDK on this machine

Read from Docker image `ounce-devkit:latest` (read-only `docker run`).
Headers and libraries live in that image, not as a host `/opt/devkitpro`
tree.

| Package | Version |
| --- | --- |
| libounce | `20261127-1` |
| ouncevk | `20261123.1-1` |
| libkaihen | `20261201.1-1` |
| switch-sdl2 | `2.28.5-4` |
| switch-mesa | `20.1.0-5` (Switch 1 portlibs; OunceVK overlays Switch 2 EGL/Vulkan) |

`libnx.a` is an 18-byte linker stub. Real objects are in `libounce.a` /
`libounce_core.a`. Capture-related symbols below were confirmed with
`aarch64-none-elf-nm` on `libounce_core.a`.

## Upstream revisions audited

Shallow clones on 2026-12-22:

| Repo | Commit | License |
| --- | --- | --- |
| calbeeb/OunceDVR | `cdcbd7279b24c0d6332e60de159b1f08e0bc8834` | Mixed MIT / GPL-2.0 / ISC |
| exelix11/SysDVR | `69dadcdf9b3a56c34e6fe1b8f5f08f756a78da68` | GPL-2.0 |
| masagrator/Status-Monitor-Overlay | `0434c0bac70f4fd2a82db85179f283fb9c504d77` | GPL-2.0; archived |
| Olmectron/nx2-flow | `0ed2574d29201d25871f5cb5e028d317a158c180` | Mixed; GitHub license unset |
| ouncebrew/ounce-devkit | `707bcc9f2ce4042bd34eff03b6d3f7eb2670aa2b` | MIT |

Also read: ouncebrew/libounce (ISC), ouncebrew/ouncevk (Mesa notices;
GitHub SPDX unset), installed kaiHEN ISC notice.

## Existing on-device evidence (this project)

| Evidence | What it proves | What it does not prove |
| --- | --- | --- |
| VulkanHello hardware success, NRO SHA-256 `24326c9f8dbc3dc3ff8331e8f1f9cc64d5fe3564a2683f8178d6100c5dbbdd00` | Vulkan NRO can run and present | Swapchain readback |
| VulkanBindlessDiag log, 2026-12-22, GPU `Switch 2 GPU (NVK model 0x808) api=1.4.0`, swapchain `1280x720` format 37 | VI surface, device, offscreen draw, **GPU readback match** | Swapchain `TRANSFER_SRC`, SDL readback, USB, encode, telemetry |
| SDL2Hello first boot photo | SDL2/GLES drawing | `SDL_RenderReadPixels` |

BindlessDiag log line of record: offscreen tests report
`submit/readback -> VK_SUCCESS` and matching sampled colors.

## Capability matrix

### Vulkan framebuffer and swapchain readback

| Capability | Primary class | Evidence |
| --- | --- | --- |
| Vulkan instance, `VK_NN_vi_surface`, swapchain present | verified on Switch 2 | VulkanHello success; BindlessDiag log `vkCreateViSurfaceNN OK` |
| Offscreen color image GPU→CPU readback (`TRANSFER_SRC` + `vkCmdCopyImageToBuffer` + host-visible map) | verified on Switch 2 | BindlessDiag matching readback |
| Swapchain image copy to CPU | present in headers but not runtime-tested | `TRANSFER_SRC` is a standard usage bit. Current samples do not request it. Surface support is unknown until queried on device. |
| Query `supportedUsageFlags` | verified on Switch 2 (partial) | VulkanHello source queries flags; BindlessDiag created a swapchain. `TRANSFER_SRC` itself was not logged. Treat **TRANSFER_SRC support** as not runtime-tested. |
| Vulkan Video encode (`VK_KHR_video_encode_*`) | unavailable/unknown | Khronos headers present. OunceVK README lists only surface/swapchain/`VK_NN_vi_surface` as driver WSI. No device enum on hardware. |

### SDL2 framebuffer readback

| Capability | Primary class | Evidence |
| --- | --- | --- |
| SDL2 window and GLES draw | verified on Switch 2 | SDL2Hello first-boot photo |
| `SDL_RenderReadPixels` | present in headers but not runtime-tested | Declared in installed `SDL_render.h`. No device log. |
| `SDL_GetWindowSurface` | present in headers but not runtime-tested | Valid for software renderer; Switch default is accelerated GLES2. |
| GLES `glReadPixels` of the current backbuffer | unavailable/unknown | Not probed. Swap buffers may discard the backbuffer. |

### Async GPU-to-CPU transfers

| Capability | Primary class | Evidence |
| --- | --- | --- |
| Synchronous copy + fence + map | verified on Switch 2 | BindlessDiag readback path |
| Pipelined staging buffers / overlapped copy | present in headers but not runtime-tested | Fences and host-visible memory exist. No async capture probe. |
| GSV sync session / producer counters | present in headers but not runtime-tested | `gsv.h` documents sync sessions used with OunceVK. Not needed for P0 Vulkan copy. |

### libounce CPU framebuffer

| Capability | Primary class | Evidence |
| --- | --- | --- |
| `framebufferCreate` / `Begin` / `End` / `MakeLinear` | present in headers but not runtime-tested | Headers plus `T framebufferCreate` / `framebufferBegin` in `libounce_core.a` |

### System screenshot and game recording

| Capability | Primary class | Evidence |
| --- | --- | --- |
| `caps:sc` raw/JPEG screenshot | needs extra privileges | Headers and `capsscInitialize` exist. Switch 1 capture service; NRO access on Switch 2 untested and historically privileged. |
| `caps:c` album save | needs extra privileges | Album writer; not a live framebuffer API. |
| `grc:d` H.264/PCM stream | needs extra privileges | SysDVR sysmodule path. `grcdInitialize` is in the library. Not an NRO default. |
| `grc` MovieMaker | needs extra privileges | Official recording helper; not probed. |
| Public VI2 capture of the composed display | unavailable/unknown | Installed `vi2.h` is present/query/layer management. No capture command. |
| OunceDVR HOME tiled MJPEG via `gsv:t` + VI2 TIPC | needs kaiHEN changes | Plugin NSO, `smGetServiceOriginal`, patched kaiHEN for global subsdk load. |
| OunceDVR in-game H.264 from a title encoder session | needs kaiHEN changes | exlaunch-ounce subsdk plus patched hbloader for homebrew H.264. |
| SysDVR game capture | unavailable/unknown | Switch 1 only. `grc:d` on Switch 2 is untested here. |

### USB device communication

| Capability | Primary class | Evidence |
| --- | --- | --- |
| `usb:ds` / `usbDsInitialize` | present in headers but not runtime-tested | Header + `T usbDsInitialize`. NRO probe not run. |
| `usbComms*` | present in headers; CAP-05 NRO starts it, hardware unverified | Header + symbols. Probe uses synchronous `usbCommsRead`/`Write` on a worker thread. |
| USB from a kaiHEN plugin | needs kaiHEN changes | OunceDVR `s2_usb.h` talks `usb:ds` from `AppletType_None` plugin. Upstream README reports USB-C streaming. Not re-tested here. |
| SysDVR USB | unavailable/unknown | Switch 1; USB unavailable when docked per SysDVR README. |
| `usb:hs` host | present in headers but not runtime-tested | Host API; wrong direction for PC export. nx2-flow uses USB **drive** reading under GPL USB code. |

If an NRO probe later shows `usb:ds` denied, reclassify as
**needs extra privileges**.

### Network export

| Capability | Primary class | Evidence |
| --- | --- | --- |
| `socketInitialize` / `nifmInitialize` / `bsdInitialize` | present in headers but not runtime-tested | Symbols present. No capture NRO used sockets in this project. |
| TCP from kaiHEN plugin | needs kaiHEN changes | OunceDVR plugin listens on 9090–9092. |

### Hardware video encoding

| Capability | Primary class | Evidence |
| --- | --- | --- |
| Public hardware encoder API | unavailable/unknown | No encode header under `libounce/include/switch2`. Only `viddec` / `video/decoder.h`. |
| Hardware decode | present in headers but not runtime-tested | Public decoder; useful for playback, not capture. |
| OS encoder used by OunceDVR (1080p, up to 120 fps claimed) | needs kaiHEN changes | Reached from plugin/subsdk, not from a documented NRO API. Upstream claim, not re-verified here. |
| CPU MJPEG/JPEG of owned frames | present in headers but not runtime-tested | CAP-06 host-tested JPEG/AVI path. Switch portlibs include `libjpeg.a`. No device run. |

### CPU utilization

| Capability | Primary class | Evidence |
| --- | --- | --- |
| App FPS from present timing | verified on Switch 2 (display path only) | VulkanHello/SDL2Hello ran a frame loop. An FPS **counter** was not separately logged as a capture metric. |
| `svcGetInfo(InfoType_IdleTickCount)` | present in headers but not runtime-tested | Documented as current core only. Status-Monitor-Overlay uses this on Switch 1 with one thread per core. |
| `svcGetInfo(InfoType_ThreadTickCount)` | present in headers but not runtime-tested | nx2-flow overlay uses this inside the game loader. |
| Per-core sampling threads | unavailable/unknown | Needs confirmation that an NRO can pin threads and read idle ticks on Switch 2. |

### GPU utilization

| Capability | Primary class | Evidence |
| --- | --- | --- |
| nvdrv `NVGPU_GPU_IOCTL_PMU_GET_GPU_LOAD` (`0x80044715`) | unavailable/unknown | Used by Status-Monitor-Overlay. Not named in installed `nvidia/ioctl.h`. `nvInitialize` / `nvIoctl` **are** exported. Switch 2 ioctl number may differ. |
| GPU busy time from the caller's own queue | present in headers but not runtime-tested | Can be estimated with timestamps around submits. Not a system GPU load. |
| nx2-flow GPU busy meter | needs extra privileges | Lives in the game loader, observing the title. |

### Memory

| Capability | Primary class | Evidence |
| --- | --- | --- |
| Process total/used (`InfoType_TotalMemorySize` / `UsedMemorySize`) | present in headers but not runtime-tested | Standard `svcGetInfo`. nx2-flow loader reads these; that is not an NRO probe. |
| System pools via `svcGetSystemInfo` | needs extra privileges | Status-Monitor-Overlay requires `svcGetSystemInfo` hint. Symbol exists. |
| Switch 2 info types 31/32 (GPU memory in nx2-flow) | unavailable/unknown | Used by nx2-flow loader; not documented in public Switch 1 `InfoType`. Do not rely on them for P0. |

### Clocks

| Capability | Primary class | Evidence |
| --- | --- | --- |
| `clkrstGetClockRate` CPU/GPU/EMC | present in headers but not runtime-tested | Headers + `clkrstInitialize`. Switch 1 overlay needs this service; NRO access on Switch 2 unknown. |
| `pcvGetClockRate` | present in headers but not runtime-tested | Marked `[1.0.0-7.0.1]` in the header. Prefer `clkrst` on current firmware. |
| `apmGetPerformanceMode` | present in headers but not runtime-tested | Docked/handheld boost mode. |
| Clock **set** | needs extra privileges | Out of SDK scope. |

### Temperature and fan

| Capability | Primary class | Evidence |
| --- | --- | --- |
| `tsGetTemperature` / milliC | present in headers but not runtime-tested | `tsInitialize` exported. |
| `tcGetSkinTemperatureMilliC` | present in headers but not runtime-tested | `tcInitialize` exported. |
| `i2c` SoC/PCB sensors | needs extra privileges | Status-Monitor-Overlay uses I2C TMP451. `i2cInitialize` exists; raw I2C is a privileged hardware path. |
| `fanControllerGetRotationSpeedLevel` | present in headers but not runtime-tested | Read path. Fan **set** is out of scope. `pwm.h` is **not** installed; Status-Monitor-Overlay's PWM duty read is unavailable in this SDK. |
| Battery `psm*` | present in headers but not runtime-tested | `psmInitialize` exported. |

## P0 set (implementable without kaiHEN changes)

These can be built as NRO probes against public APIs. They still need
hardware tests before anyone calls them verified, except where the matrix
already says verified.

1. Vulkan offscreen / owned-image readback (already verified as a
   diagnostic copy; capture wrapper still unwritten).
2. Vulkan swapchain readback **if** `TRANSFER_SRC` is advertised; otherwise
   owned offscreen target plus blit.
3. SDL2 `SDL_RenderReadPixels` before present.
4. Screenshot of those CPU pixels to `sdmc:`.
5. In-process overlay drawn by the same NRO.
6. Self telemetry: FPS, process memory, operation mode.
7. Software frame dump / MJPEG of owned frames.

USB, TCP, system clocks, temperatures, fan, GPU load ioctl, `caps:sc`,
`grc:d`, and hardware H.264 are **not** P0 until probes or public APIs
change their class.

## Upstream design takeaways (no code copied)

- **OunceDVR**: Switch 2 streaming is real in upstream's environment, and
  it currently depends on patched kaiHEN/hbloader plus a privileged plugin.
  USB and TCP transports work there. OS encoder is 1080p-capped per their
  README. Not a template for unmodified NRO capture.
- **SysDVR**: clean split of capture (`grc:d`) vs transport (USB/TCP). That
  split is useful. The capture service is the wrong privilege level for P0.
- **Status-Monitor-Overlay**: best public map of Switch 1 telemetry
  services. Tesla overlay and `svcGetSystemInfo` are the wrong runtime for
  this SDK. Re-probe every service on Switch 2.
- **nx2-flow**: shows a Switch 2 performance panel (FPS, CPU, GPU, RAM)
  inside its game loader. Menu is GPL. Loader is MIT. Overlay injection is
  out of scope; self-telemetry math is a reference only.
- **ounce-devkit / libounce / OunceVK**: the supported NRO graphics and
  service surface. Capture should sit on Vulkan, SDL2, Framebuffer, FS,
  and later sockets/`usb:ds`.
