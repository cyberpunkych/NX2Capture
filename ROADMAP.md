# Roadmap

CAP-01 delivered architecture only. Later milestones stay in this
repository. Do not modify sibling game ports, demos, kaiHEN, hbloader,
firmware, NAND, or the shared toolchain until the SDK has passed
hardware testing.

Hardware tags are allowed only after a physical Switch 2 run.

## CAP-01 — Research and architecture (this commit)

- Audit capture tools, local libounce/OunceVK, licenses
- Write `ARCHITECTURE.md`, `COMPATIBILITY.md`, `ROADMAP.md`, `LICENSE.md`
- No libraries, no NRO, no remote push required

## CAP-02 — Telemetry library

- C-compatible library in `include/nx2/telemetry.h` and `src/`
- Instant/average FPS, 1% and 0.1% lows, frame-time min/max and
  P50/P95/P99, slow/dropped counts, history, CPU prepare time
- GPU time from Vulkan timestamps when supported
- Process memory when a reader succeeds
- System clocks, temperatures, fan, and GPU load report unavailable
- Host unit test: `make test`
- No per-frame allocation or disk writes

## CAP-03 — Vulkan overlay (current)

- Minimal, Compact, and Full modes
- Toggle, position, and opacity
- Draw after the scene and restore viewport, scissor, and pipeline
- Host layout test: `make test`

## CAP-04 — Screenshots

- Vulkan layout transitions, staging copy, fence poll, row pitch, format
- Swapchain recreate without `vkDeviceWaitIdle` on the normal path
- SDL2 `SDL_RenderReadPixels`, with software-surface fallback
- Manual, API, and optional auto capture on errors (probe default is manual only)
- PNG and optional raw RGBA under `sdmc:/switch/nx2-capture/screenshots/`
- Host procedural pattern check: `make test`

## CAP-08 — Vulkan probe NRO

- `NX2Capture-Vulkan.nro` using the hardware-verified Vulkan present path
- Original synthetic geometry, overlay, Plus to exit
- SD logs under `sdmc:/switch/nx2-capture/`
- Host build is not hardware verification

## CAP-03 (architecture numbering) — P0 capture library

Implement only P0 items that CAP-02 did not reject:

- Vulkan owned-image readback (sync)
- Swapchain readback when usage allows; otherwise offscreen + blit
- SDL renderer readback
- Screenshot to SD
- Self telemetry snapshot

Leave USB, TCP, hardware encode, and system telemetry stubbed as
unsupported.

## CAP-04 — Hardware test of P0

- Screenshot a known pattern from Vulkan and SDL probes
- Compare pixels on device or from copied files
- Record NRO SHA-256 and logs
- Mark verified rows only from that evidence

## CAP-05 — USB capture transport

- Linux client `nx2cap`: connect, screenshot pull, telemetry stream
- Device side started by `NX2Capture-Vulkan` through `usbComms` / `usb:ds`
- Original `NX2U` packet format
- Clear offline error when the console is not connected
- No firmware or kaiHEN changes
- Hardware USB unverified until a console run

## CAP-06 — Video recording and USB streaming

- Software MJPEG AVI of owned Vulkan frames, because no public hardware
  encoder is available to a normal NRO
- Bounded async encode: 30 fps, quality 70, max 1800 frames, 2-slot ring
- USB clip of JPEG frames over the existing `NX2U` transport
- `nx2cap` writes the AVI on the computer; the normal path does not write
  clip files to the SD card
- `nx2cap record start`, `clip save`, and `stream`
- No per-frame blocking SD write on the render loop
- No firmware or kaiHEN changes
- Hardware recording and streaming unverified until a console run

## CAP-07 — Later export

- TCP sink, if an NRO probe shows sockets work
- Do not copy SysDVR or OunceDVR protocols
- Hardware H.264 only if a public encoder API appears or a probe finds a
  usable encoder **without** kaiHEN changes

## CAP-08 — System telemetry (optional)

Enable clocks, temperature, fan read, and GPU load only for services that
CAP-02 opened successfully. Hide failed metrics. Never set clocks or fan
speed.

## Explicitly deferred

- System-wide capture
- Game / HOME streaming
- Patched kaiHEN or hbloader
- nx2-flow or Tesla overlays
- Vendoring GPL capture stacks

## P0 capabilities (no kaiHEN changes)

From the CAP-01 audit, these look implementable in a normal NRO:

- Vulkan owned-image / offscreen readback
- Vulkan swapchain readback if `TRANSFER_SRC` is supported
- SDL2 `SDL_RenderReadPixels`
- Screenshot files of captured pixels
- In-process overlay
- Self telemetry (FPS, process memory, docked/handheld)
- Software dump of owned frames

Still unverified at runtime except Vulkan offscreen readback and present.
