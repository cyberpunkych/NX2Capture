# Embedding NX2 Capture in another NRO

The SDK is a set of C sources and headers. A consumer compiles the files
it needs and includes `include/`. There is no separate installed package.

A host build of these sources is not Switch 2 hardware verification.

## Sources a USB consumer usually compiles

USB screenshots, logs, and MJPEG streaming:

```text
src/usb_device.c
src/usb_proto.c
src/video.c
src/capture.c
src/capture_vk.c     # Vulkan swapchain or owned-image readback
```

Optional pieces:

```text
src/telemetry.c
src/telemetry_math.c
src/telemetry_vk.c   # Vulkan timestamps
src/overlay.c
src/overlay_vk.c     # needs generated build/overlay_vk_spv.h
src/capture_sdl.c    # SDL2 renderer readback
```

`src/overlay_vk.c` includes `overlay_vk_spv.h`. Generate it with
`scripts/compile_shaders.sh` (needs `glslangValidator` and `python3`) and
add the directory that contains the generated header to the include path.
The probe Makefile uses `build/`.

Switch 2 link libraries for the USB/video path: `-ljpeg -lz -lm`.
Vulkan capture also needs the app's Vulkan device. SDL capture needs
SDL2.

Compile the C files as C11 (`-std=c11` or `-std=gnu11`). Headers are
`extern "C"`, so a C++ NRO can include them.

## Include path

```text
-I/path/to/NX2Capture/include
```

Vulkan headers:

```c
#include <vulkan/vulkan.h>
#include "nx2/capture_vk.h"
#include "nx2/overlay_vk.h"
#include "nx2/telemetry_vk.h"
```

SDL:

```c
#include <SDL.h>
#include "nx2/capture_sdl.h"
```

## CMake example

Point `NX2_CAPTURE_SDK` at a clone of this repository. This snippet adds
the USB, video, and Vulkan capture sources to an existing NRO target.

```cmake
set(NX2_CAPTURE_SDK "/path/to/NX2Capture" CACHE PATH "NX2 Capture SDK root")
if(NOT EXISTS "${NX2_CAPTURE_SDK}/src/usb_device.c")
    message(FATAL_ERROR "NX2_CAPTURE_SDK is not an NX2 Capture checkout")
endif()

target_sources(your_nro PRIVATE
    ${NX2_CAPTURE_SDK}/src/usb_device.c
    ${NX2_CAPTURE_SDK}/src/usb_proto.c
    ${NX2_CAPTURE_SDK}/src/video.c
    ${NX2_CAPTURE_SDK}/src/capture.c
    ${NX2_CAPTURE_SDK}/src/capture_vk.c
)
target_include_directories(your_nro PRIVATE
    ${NX2_CAPTURE_SDK}/include
)
target_compile_definitions(your_nro PRIVATE __SWITCH__ __SWITCH2__)
target_link_libraries(your_nro PRIVATE jpeg z m)
set_source_files_properties(
    ${NX2_CAPTURE_SDK}/src/usb_device.c
    ${NX2_CAPTURE_SDK}/src/usb_proto.c
    ${NX2_CAPTURE_SDK}/src/video.c
    ${NX2_CAPTURE_SDK}/src/capture.c
    ${NX2_CAPTURE_SDK}/src/capture_vk.c
    PROPERTIES LANGUAGE C
)
```

Keep the capture sources off the target when you do not want USB debug
export in a release build.

## Makefile example

If the NRO already uses a libnx-style Makefile, add the SDK root to
`VPATH` and the public headers to `INCLUDES`:

```make
NX2_CAPTURE_SDK := /path/to/NX2Capture
INCLUDES += $(NX2_CAPTURE_SDK)/include
VPATH    += $(NX2_CAPTURE_SDK)/src
CFILES   += usb_device.c usb_proto.c video.c capture.c capture_vk.c
LIBS     += -ljpeg -lz -lm
```

The probe build lists the same files in `probe/vulkan/Makefile`.

## Start and stop USB

Call start once the framebuffer size is known. A non-zero return means
USB stayed offline; the NRO can continue without capture.

```c
#include "nx2/usb_device.h"
#include "nx2/usb_proto.h"
#include "nx2/video.h"

static int g_usb;
static int g_video;

void app_capture_start(uint16_t width, uint16_t height)
{
    if (nx2_usb_device_start(width, height) != 0)
        return;
    g_usb = 1;
    nx2_usb_device_publish_log("usb transport ready");
    if (nx2_vid_init(width, height) == 0)
        g_video = 1;
}

void app_capture_stop(void)
{
    if (g_video) {
        nx2_vid_record_stop(NULL);
        nx2_vid_shutdown();
        g_video = 0;
    }
    if (g_usb) {
        nx2_usb_device_publish_log("usb transport stop");
        nx2_usb_device_stop();
        g_usb = 0;
    }
}
```

The hello name currently sent on USB is `NX2Capture-Vulkan`. `nx2cap`
talks to any NRO that starts this transport and answers the `NX2U`
protocol.

## Publish logs and telemetry

```c
nx2_usb_device_publish_log("level loaded");

nx2_tel_stats stats;
nx2_tel_snapshot(&tel, &stats);
nx2_usb_device_publish_stats(&stats);
```

The USB log ring holds 48 lines of up to 160 bytes. Publish from the
app's logger; do not block the render loop on USB writes.

## Honor a host screenshot request

```c
int want_rgba = 0;
if (nx2_usb_device_take_shot_request(&want_rgba)) {
    /* want_rgba is 1 when nx2cap asked for raw RGBA */
    /* capture the current owned frame to tightly packed RGBA8 */
    if (pixels_ok)
        nx2_usb_device_submit_shot(rgba, width, height);
    else
        nx2_usb_device_fail_shot(NX2_USB_ERR_CAPTURE, "screenshot failed");
}
```

Screenshot requests take priority over video readback.

## Stream owned CPU frames

Use this when the app already has RGBA pixels, for example a launcher
bitmap. Capture at most `NX2_VID_FPS` (30) frames per real second and
skip when the worker ring is full.

```c
#include "nx2/video.h"

if (g_video && nx2_vid_active() && nx2_vid_can_accept())
    nx2_vid_submit_rgba(rgba, width, height);
```

For pitched Vulkan readback, submit the mapped frame and let the worker
convert:

```c
nx2_vid_submit_frame(frame.pixels, frame.width, frame.height,
                     frame.pitch, (int)frame.format);
```

## Vulkan swapchain capture

Create the swapchain with `VK_IMAGE_USAGE_TRANSFER_SRC_BIT` when
`VkSurfaceCapabilitiesKHR::supportedUsageFlags` allows it. After the app
finishes drawing and before present:

```c
#include <vulkan/vulkan.h>
#include "nx2/capture.h"
#include "nx2/capture_vk.h"

nx2_cap_vk cap;
nx2_cap_vk_init(&cap, physical, device, extent, format);

/* inside the command buffer that will be submitted: */
if (!nx2_cap_vk_busy(&cap) && nx2_cap_vk_reset_fence(&cap) == 0)
    nx2_cap_vk_record(&cap, cmd, swap_image,
                      VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                      VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);

/* after submit: */
nx2_cap_vk_mark_submitted(&cap);

/* later, without vkDeviceWaitIdle: */
nx2_cap_frame frame;
if (nx2_cap_vk_poll(&cap, &frame) == NX2_CAP_OK) {
    uint8_t *rgba = malloc(frame.width * frame.height * 4u);
    nx2_cap_convert_rgba(&frame, rgba, frame.width * frame.height * 4u);
    nx2_usb_device_submit_shot(rgba, frame.width, frame.height);
    free(rgba);
    nx2_cap_vk_release(&cap);
}
```

If the surface does not advertise `TRANSFER_SRC`, render to an owned
color image that has that usage, copy that image, then blit to the
swapchain. The architecture notes in `ARCHITECTURE.md` describe the
fallback.

`nx2_cap_vk_poll` is non-blocking. `NX2_CAP_PENDING` means the fence is
still outstanding.

## SDL2 screenshot

Read pixels after drawing and before `SDL_RenderPresent`:

```c
#include <SDL.h>
#include "nx2/capture.h"
#include "nx2/capture_sdl.h"

uint8_t *dst = malloc((size_t)w * (size_t)h * 4u);
nx2_cap_frame frame;
if (nx2_cap_sdl_read(renderer, window, dst, (uint32_t)w * (uint32_t)h * 4u, &frame) == NX2_CAP_OK)
    nx2_cap_save(&cfg, &frame, "shot", png_path, raw_path);
```

## Telemetry and overlay

```c
#include "nx2/telemetry.h"
#include "nx2/overlay.h"

nx2_tel tel;
nx2_overlay ovl;
nx2_tel_stats stats;

nx2_tel_init(&tel, NULL);
nx2_overlay_init(&ovl);

/* each present: */
nx2_tel_mark_frame(&tel, 0);
nx2_tel_snapshot(&tel, &stats);
nx2_overlay_format(&ovl, &stats);
```

Vulkan overlay drawing uses `nx2_overlay_vk_init` and
`nx2_overlay_vk_draw` after the scene, inside the open render pass.
Pass a restore struct so viewport, scissor, and the app pipeline are
rebound.

## Per-frame rules

- Do not call blocking USB reads or writes on the render thread. The
  device worker owns `usbComms`.
- Do not write a video clip to the SD card. `nx2cap` writes the AVI.
- Keep JPEG encode on the video worker (`nx2_vid_submit_*`).
- Recreate Vulkan staging storage with `nx2_cap_vk_resize` after a
  swapchain resize.
- Join the USB worker with `nx2_usb_device_stop` before process exit.

## Talk to the running NRO

After the NRO is running and USB shows `057e:4e58`:

```sh
build/nx2cap status
build/nx2cap screenshot -o shot.png
build/nx2cap stream -o clip.avi --log nx2cap.log
```

See [USB.md](USB.md) and [COMMANDS.md](COMMANDS.md).
