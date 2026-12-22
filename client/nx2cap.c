/* Linux nx2cap client for NX2Capture USB transport.
 * Host build is not Switch 2 hardware USB verification.
 */
#include "nx2/usb_proto.h"
#include "nx2/video.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifdef NX2CAP_HAVE_LIBUSB
#include <libusb-1.0/libusb.h>
#endif

#define NX2CAP_TIMEOUT_MS 5000
#define NX2CAP_SHOT_TIMEOUT_MS 15000

static void usage(void)
{
    fprintf(stderr,
            "Usage:\n"
            "  nx2cap status\n"
            "  nx2cap screenshot [-o file.png] [--rgba file.rgba]\n"
            "  nx2cap telemetry [-n count]\n"
            "  nx2cap record start [-o file.avi] [-n frames] [--fps 30|60]\n"
            "  nx2cap record stop\n"
            "  nx2cap clip save [-o file.avi] [-n frames] [--fps 30|60]\n"
            "  nx2cap stream [-n frames] [-o file.avi] [--frames dir] [--log file.log] [--fps 30|60]\n"
            "      omit -n to record until Ctrl-C, then finish clip.avi\n"
            "      omit --fps to stamp the clip from the real capture rate\n"
            "      --fps writes that constant rate; duration still matches real capture time\n"
            "      --log writes USB logs in the same session; do not start nx2cap logs too\n"
            "  nx2cap logs [-o file.log]\n");
}

static int offline(void)
{
    fprintf(stderr, "%s\n", nx2_usb_offline_message());
    return 2;
}

#ifdef NX2CAP_HAVE_LIBUSB
typedef struct {
    libusb_context *ctx;
    libusb_device_handle *handle;
    int iface;
    unsigned char ep_in;
    unsigned char ep_out;
    uint32_t seq;
} Nx2Usb;

static int find_endpoints(libusb_device *dev, int *iface, unsigned char *ep_in,
                          unsigned char *ep_out)
{
    struct libusb_config_descriptor *cfg = NULL;
    int rc = libusb_get_active_config_descriptor(dev, &cfg);
    int i, e;
    if (rc != 0)
        rc = libusb_get_config_descriptor(dev, 0, &cfg);
    if (rc != 0 || !cfg)
        return -1;
    for (i = 0; i < cfg->bNumInterfaces; i++) {
        const struct libusb_interface *itf = &cfg->interface[i];
        int a;
        for (a = 0; a < itf->num_altsetting; a++) {
            const struct libusb_interface_descriptor *alt = &itf->altsetting[a];
            unsigned char in = 0, out = 0;
            for (e = 0; e < alt->bNumEndpoints; e++) {
                const struct libusb_endpoint_descriptor *ep = &alt->endpoint[e];
                if ((ep->bmAttributes & 0x3) != LIBUSB_TRANSFER_TYPE_BULK)
                    continue;
                if (ep->bEndpointAddress & LIBUSB_ENDPOINT_IN)
                    in = ep->bEndpointAddress;
                else
                    out = ep->bEndpointAddress;
            }
            if (in && out) {
                *iface = alt->bInterfaceNumber;
                *ep_in = in;
                *ep_out = out;
                libusb_free_config_descriptor(cfg);
                return 0;
            }
        }
    }
    libusb_free_config_descriptor(cfg);
    return -1;
}

enum {
    NX2CAP_OPEN_OK = 0,
    NX2CAP_OPEN_MISSING = -1,
    NX2CAP_OPEN_ACCESS = -2,
    NX2CAP_OPEN_INTERFACE = -3
};

static int usb_open(Nx2Usb *usb)
{
    libusb_device **list = NULL;
    ssize_t n, i;
    int saw_id = 0;
    int saw_access = 0;
    int saw_interface = 0;
    memset(usb, 0, sizeof(*usb));
    if (libusb_init(&usb->ctx) != 0)
        return NX2CAP_OPEN_MISSING;
    n = libusb_get_device_list(usb->ctx, &list);
    if (n < 0) {
        libusb_exit(usb->ctx);
        usb->ctx = NULL;
        return NX2CAP_OPEN_MISSING;
    }
    for (i = 0; i < n; i++) {
        struct libusb_device_descriptor desc;
        int rc;
        if (libusb_get_device_descriptor(list[i], &desc) != 0)
            continue;
        if (desc.idVendor != NX2_USB_VID || desc.idProduct != NX2_USB_PID)
            continue;
        saw_id = 1;
        if (find_endpoints(list[i], &usb->iface, &usb->ep_in, &usb->ep_out) != 0) {
            saw_interface = 1;
            continue;
        }
        rc = libusb_open(list[i], &usb->handle);
        if (rc != 0) {
            if (rc == LIBUSB_ERROR_ACCESS)
                saw_access = 1;
            usb->handle = NULL;
            continue;
        }
        if (libusb_kernel_driver_active(usb->handle, usb->iface) == 1)
            libusb_detach_kernel_driver(usb->handle, usb->iface);
        if (libusb_claim_interface(usb->handle, usb->iface) != 0) {
            libusb_close(usb->handle);
            usb->handle = NULL;
            saw_interface = 1;
            continue;
        }
        libusb_clear_halt(usb->handle, usb->ep_in);
        libusb_clear_halt(usb->handle, usb->ep_out);
        {
            unsigned char stale[4096];
            int drain;
            for (drain = 0; drain < 64; drain++) {
                int transferred = 0;
                libusb_bulk_transfer(usb->handle, usb->ep_in, stale, (int)sizeof(stale),
                                     &transferred, 20);
                if (transferred <= 0)
                    break;
            }
        }
        libusb_free_device_list(list, 1);
        usb->seq = 1;
        return NX2CAP_OPEN_OK;
    }
    libusb_free_device_list(list, 1);
    libusb_exit(usb->ctx);
    usb->ctx = NULL;
    if (saw_access)
        return NX2CAP_OPEN_ACCESS;
    if (saw_id || saw_interface)
        return NX2CAP_OPEN_INTERFACE;
    return NX2CAP_OPEN_MISSING;
}

static int open_or_report(Nx2Usb *usb)
{
    int rc = usb_open(usb);
    if (rc == NX2CAP_OPEN_OK)
        return 0;
    if (rc == NX2CAP_OPEN_ACCESS) {
        fprintf(stderr,
                "NX2Capture USB device 057e:4e58 is present, but this user cannot open it.\n"
                "The USB node is root-only until a udev rule grants access. "
                "Install scripts/99-nx2capture-usb.rules, then unplug and reconnect, "
                "or rerun nx2cap with permission to open the device.\n");
        return 2;
    }
    if (rc == NX2CAP_OPEN_INTERFACE) {
        fprintf(stderr,
                "NX2Capture USB device 057e:4e58 was found, but its bulk interface could not be claimed.\n"
                "Only one nx2cap process can use the device. Stop the other nx2cap command first.\n"
                "To record video and logs together, use: nx2cap stream -o clip.avi --log nx2cap.log\n");
        return 1;
    }
    return offline();
}

static void usb_close(Nx2Usb *usb)
{
    if (usb->handle) {
        libusb_release_interface(usb->handle, usb->iface);
        libusb_close(usb->handle);
    }
    if (usb->ctx)
        libusb_exit(usb->ctx);
    memset(usb, 0, sizeof(*usb));
}

static int usb_write_all(Nx2Usb *usb, const uint8_t *data, int len, int timeout_ms)
{
    int off = 0;
    while (off < len) {
        int transferred = 0;
        int rc = libusb_bulk_transfer(usb->handle, usb->ep_out, (unsigned char *)data + off,
                                      len - off, &transferred, timeout_ms);
        if (rc != 0 || transferred <= 0)
            return -1;
        off += transferred;
    }
    return 0;
}

enum {
    NX2CAP_IO_OK = 0,
    NX2CAP_IO_WAIT = 1,
    NX2CAP_IO_ERR = -1
};

static int usb_read_all(Nx2Usb *usb, uint8_t *data, int len, int timeout_ms)
{
    int off = 0;
    while (off < len) {
        int transferred = 0;
        int rc = libusb_bulk_transfer(usb->handle, usb->ep_in, data + off, len - off,
                                      &transferred, timeout_ms);
        if (rc == 0 && transferred > 0) {
            off += transferred;
            continue;
        }
        if (off == 0 && (rc == LIBUSB_ERROR_TIMEOUT || rc == LIBUSB_ERROR_INTERRUPTED))
            return NX2CAP_IO_WAIT;
        return NX2CAP_IO_ERR;
    }
    return NX2CAP_IO_OK;
}

static int usb_send(Nx2Usb *usb, uint16_t type, const void *payload, uint32_t payload_len,
                    int timeout_ms)
{
    nx2_usb_hdr hdr;
    uint8_t raw[NX2_USB_HDR_SIZE];
    memset(&hdr, 0, sizeof(hdr));
    hdr.version = NX2_USB_VERSION;
    hdr.type = type;
    hdr.seq = usb->seq++;
    hdr.payload_len = payload_len;
    if (nx2_usb_hdr_pack(&hdr, raw) != 0)
        return -1;
    if (usb_write_all(usb, raw, NX2_USB_HDR_SIZE, timeout_ms) != 0)
        return -1;
    if (payload_len && payload &&
        usb_write_all(usb, (const uint8_t *)payload, (int)payload_len, timeout_ms) != 0)
        return -1;
    return 0;
}

static int usb_recv(Nx2Usb *usb, nx2_usb_hdr *hdr, uint8_t **payload, int timeout_ms)
{
    uint8_t raw[NX2_USB_HDR_SIZE];
    *payload = NULL;
    if (usb_read_all(usb, raw, NX2_USB_HDR_SIZE, timeout_ms) != NX2CAP_IO_OK)
        return -1;
    if (nx2_usb_hdr_unpack(raw, hdr) != 0)
        return -1;
    if (hdr->payload_len) {
        *payload = (uint8_t *)malloc(hdr->payload_len);
        if (!*payload)
            return -1;
        if (usb_read_all(usb, *payload, (int)hdr->payload_len, timeout_ms) != NX2CAP_IO_OK) {
            free(*payload);
            *payload = NULL;
            return -1;
        }
    }
    return 0;
}

static int expect_hello(Nx2Usb *usb, nx2_usb_hello *hello)
{
    nx2_usb_hdr hdr;
    uint8_t *payload = NULL;
    if (usb_send(usb, NX2_USB_HELLO_REQ, NULL, 0, NX2CAP_TIMEOUT_MS) != 0)
        return -1;
    if (usb_recv(usb, &hdr, &payload, NX2CAP_TIMEOUT_MS) != 0)
        return -1;
    if (hdr.type == NX2_USB_ERROR) {
        nx2_usb_error err;
        if (payload)
            nx2_usb_error_unpack(payload, hdr.payload_len, &err);
        fprintf(stderr, "device error: %s\n", payload ? err.message : "unknown");
        free(payload);
        return -1;
    }
    if (hdr.type != NX2_USB_HELLO_RSP || !payload ||
        nx2_usb_hello_unpack(payload, hdr.payload_len, hello) != 0) {
        free(payload);
        return -1;
    }
    free(payload);
    return 0;
}

static int pull_logs(Nx2Usb *usb, uint32_t after, uint32_t *next, char **text, uint32_t *text_len);

static int cmd_status(void)
{
    Nx2Usb usb;
    nx2_usb_hello hello;
    if (open_or_report(&usb) != 0)
        return 2;
    if (expect_hello(&usb, &hello) != 0) {
        usb_close(&usb);
        fprintf(stderr, "NX2Capture USB device opened but did not answer hello.\n");
        return 1;
    }
    printf("connected name=%s proto=%u size=%ux%u vid=%04x pid=%04x\n", hello.name,
           hello.proto_version, hello.width, hello.height, NX2_USB_VID, NX2_USB_PID);
    {
        uint32_t next = 0;
        char *text = NULL;
        uint32_t text_len = 0;
        if (pull_logs(&usb, 0, &next, &text, &text_len) == 0 && text_len > 0) {
            printf("recent logs:\n%.*s", (int)text_len, text);
            free(text);
        } else {
            free(text);
        }
    }
    usb_close(&usb);
    return 0;
}

static int pull_logs(Nx2Usb *usb, uint32_t after, uint32_t *next, char **text, uint32_t *text_len)
{
    nx2_usb_hdr hdr;
    uint8_t *payload = NULL;
    uint8_t req[4];
    req[0] = (uint8_t)after;
    req[1] = (uint8_t)(after >> 8);
    req[2] = (uint8_t)(after >> 16);
    req[3] = (uint8_t)(after >> 24);
    *text = NULL;
    *text_len = 0;
    if (usb_send(usb, NX2_USB_LOG_PULL, req, 4, NX2CAP_TIMEOUT_MS) != 0)
        return -1;
    if (usb_recv(usb, &hdr, &payload, NX2CAP_TIMEOUT_MS) != 0)
        return -1;
    if (hdr.type != NX2_USB_LOG_DATA || !payload || hdr.payload_len < 8) {
        free(payload);
        return -1;
    }
    *next = (uint32_t)payload[0] | ((uint32_t)payload[1] << 8) | ((uint32_t)payload[2] << 16) |
            ((uint32_t)payload[3] << 24);
    *text_len = hdr.payload_len - 8u;
    if (*text_len) {
        *text = (char *)malloc(*text_len + 1u);
        if (!*text) {
            free(payload);
            return -1;
        }
        memcpy(*text, payload + 8, *text_len);
        (*text)[*text_len] = '\0';
    }
    free(payload);
    return 0;
}

static int write_file(const char *path, const uint8_t *data, uint32_t len)
{
    FILE *fp = fopen(path, "wb");
    if (!fp)
        return -1;
    if (fwrite(data, 1, len, fp) != len) {
        fclose(fp);
        return -1;
    }
    fclose(fp);
    return 0;
}

static int cmd_screenshot(const char *png_path, const char *rgba_path)
{
    Nx2Usb usb;
    nx2_usb_hello hello;
    nx2_usb_hdr hdr;
    nx2_usb_shot_info info;
    uint8_t *payload = NULL;
    uint8_t fmt = rgba_path && !png_path ? NX2_USB_SHOT_RGBA : NX2_USB_SHOT_PNG;
    const char *out = png_path ? png_path : "nx2cap-shot.png";

    if (rgba_path)
        fmt = NX2_USB_SHOT_RGBA;
    if (open_or_report(&usb) != 0)
        return 2;
    if (expect_hello(&usb, &hello) != 0) {
        usb_close(&usb);
        return 1;
    }
    if (usb_send(&usb, NX2_USB_SCREENSHOT_REQ, &fmt, 1, NX2CAP_SHOT_TIMEOUT_MS) != 0 ||
        usb_recv(&usb, &hdr, &payload, NX2CAP_SHOT_TIMEOUT_MS) != 0) {
        usb_close(&usb);
        fprintf(stderr, "screenshot transfer failed\n");
        return 1;
    }
    if (hdr.type == NX2_USB_ERROR) {
        nx2_usb_error err;
        nx2_usb_error_unpack(payload, hdr.payload_len, &err);
        fprintf(stderr, "screenshot error: %s\n", err.message);
        free(payload);
        usb_close(&usb);
        return 1;
    }
    if (hdr.type != NX2_USB_SCREENSHOT_RSP || !payload || hdr.payload_len < 16 ||
        nx2_usb_shot_info_unpack(payload, hdr.payload_len, &info) != 0 ||
        hdr.payload_len < 16u + info.nbytes) {
        free(payload);
        usb_close(&usb);
        fprintf(stderr, "screenshot reply was invalid\n");
        return 1;
    }
    if (info.format == NX2_USB_SHOT_PNG) {
        if (write_file(out, payload + 16, info.nbytes) != 0) {
            fprintf(stderr, "could not write %s\n", out);
            free(payload);
            usb_close(&usb);
            return 1;
        }
        printf("wrote %s %ux%u png %u bytes\n", out, info.width, info.height, info.nbytes);
    } else {
        const char *raw_out = rgba_path ? rgba_path : "nx2cap-shot.rgba";
        if (write_file(raw_out, payload + 16, info.nbytes) != 0) {
            fprintf(stderr, "could not write %s\n", raw_out);
            free(payload);
            usb_close(&usb);
            return 1;
        }
        printf("wrote %s %ux%u rgba %u bytes\n", raw_out, info.width, info.height, info.nbytes);
    }
    free(payload);
    usb_close(&usb);
    return 0;
}

static int recv_clip_status(Nx2Usb *usb, nx2_usb_clip *clip)
{
    nx2_usb_hdr hdr;
    uint8_t *payload = NULL;
    if (usb_recv(usb, &hdr, &payload, NX2CAP_TIMEOUT_MS) != 0)
        return -1;
    if (hdr.type == NX2_USB_ERROR) {
        nx2_usb_error err;
        if (payload)
            nx2_usb_error_unpack(payload, hdr.payload_len, &err);
        fprintf(stderr, "device error: %s\n", payload ? err.message : "unknown");
        free(payload);
        return -1;
    }
    if (hdr.type != NX2_USB_CLIP_STATUS || !payload ||
        nx2_usb_clip_unpack(payload, hdr.payload_len, clip) != 0) {
        free(payload);
        fprintf(stderr, "clip status reply was invalid\n");
        return -1;
    }
    free(payload);
    return 0;
}

static void print_clip_status(const nx2_usb_clip *clip)
{
    printf("recording=%u streaming=%u frames=%u dropped=%u %ux%u bytes=%u path=%s\n",
           clip->recording, clip->streaming, clip->frames, clip->dropped, clip->width,
           clip->height, clip->nbytes, clip->path);
}

static volatile sig_atomic_t g_record_stop;
static const char *g_record_path = "nx2cap-clip.avi";
static uint64_t g_clip_first_ns;
static uint64_t g_clip_last_ns;

static uint64_t mono_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void note_clip_frame(void)
{
    uint64_t now = mono_ns();
    if (g_clip_first_ns == 0)
        g_clip_first_ns = now;
    g_clip_last_ns = now;
}

static uint32_t g_clip_fps;
static uint8_t *g_clip_hold;
static uint32_t g_clip_hold_len;
static uint32_t g_clip_written;

static void clip_reset(uint32_t fps)
{
    g_clip_fps = fps;
    free(g_clip_hold);
    g_clip_hold = NULL;
    g_clip_hold_len = 0;
    g_clip_written = 0;
    g_clip_first_ns = 0;
    g_clip_last_ns = 0;
}

static int clip_hold_jpeg(const uint8_t *jpeg, uint32_t jpeg_len)
{
    uint8_t *copy = (uint8_t *)malloc(jpeg_len);
    if (!copy)
        return -1;
    memcpy(copy, jpeg, jpeg_len);
    free(g_clip_hold);
    g_clip_hold = copy;
    g_clip_hold_len = jpeg_len;
    return 0;
}

static int clip_append_held(void)
{
    if (!g_clip_hold || g_clip_hold_len == 0)
        return -1;
    if (nx2_vid_avi_append(g_clip_hold, g_clip_hold_len) != 0)
        return -1;
    g_clip_written++;
    return 0;
}

static int clip_flush_due(uint64_t now)
{
    if (g_clip_fps == 0 || !g_clip_hold || g_clip_first_ns == 0)
        return 0;
    while (g_clip_written < 10000000u) {
        uint64_t slot = g_clip_first_ns +
                        ((uint64_t)g_clip_written * 1000000000ull) / (uint64_t)g_clip_fps;
        if (slot >= now)
            break;
        if (clip_append_held() != 0)
            return -1;
    }
    return 0;
}

static int clip_pad_to_now(void)
{
    uint64_t now;
    uint32_t want;
    if (g_clip_fps == 0 || !g_clip_hold || g_clip_first_ns == 0)
        return 0;
    now = mono_ns();
    want = nx2_vid_cfr_frames(now > g_clip_first_ns ? now - g_clip_first_ns : 0, g_clip_fps);
    while (g_clip_written < want) {
        if (clip_append_held() != 0)
            return -1;
    }
    return 0;
}

static int finish_clip_avi(uint32_t frames)
{
    uint64_t elapsed = 0;
    if (g_clip_fps != 0) {
        if (clip_pad_to_now() != 0)
            return -1;
        (void)frames;
        return nx2_vid_avi_finish();
    }
    if (frames > 1 && g_clip_last_ns > g_clip_first_ns)
        elapsed = g_clip_last_ns - g_clip_first_ns;
    if (elapsed > 0)
        nx2_vid_avi_set_timing(frames, elapsed);
    return nx2_vid_avi_finish();
}

static int parse_clip_fps(const char *text, uint32_t *fps)
{
    if (!text || !fps)
        return -1;
    if (strcmp(text, "30") == 0) {
        *fps = 30;
        return 0;
    }
    if (strcmp(text, "60") == 0) {
        *fps = 60;
        return 0;
    }
    return -1;
}

static void on_record_sigint(int sig)
{
    (void)sig;
    g_record_stop = 1;
}

static int append_usb_frame(Nx2Usb *usb, int *avi_open, uint32_t *frames)
{
    nx2_usb_hdr hdr;
    uint8_t *payload = NULL;
    nx2_usb_stream_frame frame;
    if (usb_send(usb, NX2_USB_PING, NULL, 0, NX2CAP_TIMEOUT_MS) != 0)
        return -1;
    if (usb_recv(usb, &hdr, &payload, NX2CAP_TIMEOUT_MS) != 0)
        return -1;
    if (hdr.type == NX2_USB_PONG) {
        free(payload);
        {
            struct timespec ts = {0, 20000000L};
            nanosleep(&ts, NULL);
        }
        return 0;
    }
    if (hdr.type != NX2_USB_STREAM_FRAME || !payload || hdr.payload_len < 12 ||
        nx2_usb_stream_frame_unpack(payload, hdr.payload_len, &frame) != 0 ||
        hdr.payload_len < 12u + frame.nbytes) {
        free(payload);
        return -1;
    }
    if (!*avi_open) {
        uint32_t begin_fps = g_clip_fps ? g_clip_fps : NX2_VID_FPS;
        if (nx2_vid_avi_begin(g_record_path, frame.width, frame.height, begin_fps) != 0) {
            free(payload);
            fprintf(stderr, "could not write %s\n", g_record_path);
            return -1;
        }
        *avi_open = 1;
    }
    note_clip_frame();
    if (g_clip_fps) {
        if (clip_hold_jpeg(payload + 12, frame.nbytes) != 0) {
            free(payload);
            fprintf(stderr, "could not keep frame for %s\n", g_record_path);
            return -1;
        }
        if (g_clip_written == 0 && clip_append_held() != 0) {
            free(payload);
            fprintf(stderr, "could not append frame to %s\n", g_record_path);
            return -1;
        }
        if (clip_flush_due(mono_ns()) != 0) {
            free(payload);
            fprintf(stderr, "could not append frame to %s\n", g_record_path);
            return -1;
        }
    } else if (nx2_vid_avi_append(payload + 12, frame.nbytes) != 0) {
        free(payload);
        fprintf(stderr, "could not append frame to %s\n", g_record_path);
        return -1;
    }
    (*frames)++;
    printf("frame %u %ux%u jpeg %u bytes\n", *frames, frame.width, frame.height, frame.nbytes);
    free(payload);
    return 1;
}

static int cmd_record_stop_only(void)
{
    Nx2Usb usb;
    nx2_usb_hello hello;
    nx2_usb_clip clip;
    if (open_or_report(&usb) != 0)
        return 2;
    if (expect_hello(&usb, &hello) != 0) {
        usb_close(&usb);
        return 1;
    }
    if (usb_send(&usb, NX2_USB_RECORD_STOP, NULL, 0, NX2CAP_TIMEOUT_MS) != 0 ||
        recv_clip_status(&usb, &clip) != 0) {
        usb_close(&usb);
        return 1;
    }
    print_clip_status(&clip);
    usb_close(&usb);
    return 0;
}

static int cmd_record_to_computer(const char *out_path, int max_frames, uint32_t fps)
{
    Nx2Usb usb;
    nx2_usb_hello hello;
    nx2_usb_clip clip;
    int avi_open = 0;
    uint32_t frames = 0;
    int idle = 0;
    if (!out_path)
        out_path = "nx2cap-clip.avi";
    if (max_frames <= 0)
        max_frames = (int)NX2_VID_MAX_FRAMES;
    g_record_path = out_path;
    g_record_stop = 0;
    clip_reset(fps);
    signal(SIGINT, on_record_sigint);
    if (open_or_report(&usb) != 0)
        return 2;
    if (expect_hello(&usb, &hello) != 0) {
        usb_close(&usb);
        return 1;
    }
    if (usb_send(&usb, NX2_USB_RECORD_START, NULL, 0, NX2CAP_TIMEOUT_MS) != 0 ||
        recv_clip_status(&usb, &clip) != 0) {
        usb_close(&usb);
        return 1;
    }
    print_clip_status(&clip);
    printf("recording over USB to %s; Ctrl-C stops and finishes the clip\n", out_path);
    if (fps)
        printf("writing %u fps; duration follows real capture time\n", fps);
    while (!g_record_stop && (int)frames < max_frames && idle < 250) {
        int got = append_usb_frame(&usb, &avi_open, &frames);
        if (got < 0)
            break;
        if (got == 0) {
            idle++;
            if (avi_open && clip_flush_due(mono_ns()) != 0)
                break;
        } else {
            idle = 0;
        }
    }
    usb_send(&usb, NX2_USB_RECORD_STOP, NULL, 0, NX2CAP_TIMEOUT_MS);
    recv_clip_status(&usb, &clip);
    for (idle = 0; idle < 20; idle++) {
        int got = append_usb_frame(&usb, &avi_open, &frames);
        if (got <= 0)
            break;
    }
    usb_close(&usb);
    if (!avi_open || frames == 0) {
        fprintf(stderr, "no USB video frames received\n");
        return 1;
    }
    if (finish_clip_avi(frames) != 0) {
        fprintf(stderr, "could not finish %s\n", out_path);
        return 1;
    }
    if (fps)
        printf("wrote %s %u frames at %u fps\n", out_path, g_clip_written, fps);
    else
        printf("wrote %s %u frames\n", out_path, frames);
    clip_reset(0);
    return 0;
}

static void install_stream_sigint(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_record_sigint;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
}

static int append_stream_frame(const char *out_path, const char *frame_dir, int *avi_open,
                               int *got, const uint8_t *payload, uint32_t payload_len)
{
    nx2_usb_stream_frame frame;
    if (!payload || payload_len < 12 ||
        nx2_usb_stream_frame_unpack(payload, payload_len, &frame) != 0 ||
        payload_len < 12u + frame.nbytes)
        return -1;
    if (!*avi_open) {
        uint32_t begin_fps = g_clip_fps ? g_clip_fps : NX2_VID_FPS;
        if (nx2_vid_avi_begin(out_path, frame.width, frame.height, begin_fps) != 0) {
            fprintf(stderr, "could not write %s\n", out_path);
            return -1;
        }
        *avi_open = 1;
    }
    note_clip_frame();
    if (g_clip_fps) {
        if (clip_hold_jpeg(payload + 12, frame.nbytes) != 0) {
            fprintf(stderr, "could not keep frame for %s\n", out_path);
            return -1;
        }
        if (g_clip_written == 0 && clip_append_held() != 0) {
            fprintf(stderr, "could not append frame to %s\n", out_path);
            return -1;
        }
        if (clip_flush_due(mono_ns()) != 0) {
            fprintf(stderr, "could not append frame to %s\n", out_path);
            return -1;
        }
    } else if (nx2_vid_avi_append(payload + 12, frame.nbytes) != 0) {
        fprintf(stderr, "could not append frame to %s\n", out_path);
        return -1;
    }
    if (frame_dir) {
        char path[512];
        snprintf(path, sizeof(path), "%s/frame-%04d.jpg", frame_dir, *got + 1);
        if (write_file(path, payload + 12, frame.nbytes) != 0)
            fprintf(stderr, "could not write debug frame %s\n", path);
    }
    (*got)++;
    printf("frame %d %ux%u jpeg %u bytes\n", *got, frame.width, frame.height, frame.nbytes);
    return 0;
}

static int recv_stream_message(Nx2Usb *usb, int timeout_ms, nx2_usb_hdr *hdr, uint8_t **payload)
{
    uint8_t raw[NX2_USB_HDR_SIZE];
    int rc;
    *payload = NULL;
    rc = usb_read_all(usb, raw, NX2_USB_HDR_SIZE, timeout_ms);
    if (rc != NX2CAP_IO_OK)
        return rc;
    if (nx2_usb_hdr_unpack(raw, hdr) != 0)
        return NX2CAP_IO_ERR;
    if (hdr->payload_len) {
        *payload = (uint8_t *)malloc(hdr->payload_len);
        if (!*payload)
            return NX2CAP_IO_ERR;
        if (usb_read_all(usb, *payload, (int)hdr->payload_len, NX2CAP_TIMEOUT_MS) !=
            NX2CAP_IO_OK) {
            free(*payload);
            *payload = NULL;
            return NX2CAP_IO_ERR;
        }
    }
    return NX2CAP_IO_OK;
}

static int append_pulled_logs(Nx2Usb *usb, FILE *log_fp, uint32_t *cursor)
{
    uint32_t next = *cursor;
    char *text = NULL;
    uint32_t text_len = 0;
    if (!log_fp)
        return 0;
    if (pull_logs(usb, *cursor, &next, &text, &text_len) != 0) {
        free(text);
        return -1;
    }
    if (text_len) {
        fwrite(text, 1, text_len, log_fp);
        fflush(log_fp);
    }
    free(text);
    *cursor = next;
    return 0;
}

static int cmd_stream(int count, const char *out_path, const char *frame_dir, const char *log_path,
                     uint32_t fps)
{
    Nx2Usb usb;
    nx2_usb_hello hello;
    nx2_usb_clip clip;
    FILE *log_fp = NULL;
    uint32_t log_cursor = 0;
    uint64_t last_log_ns = 0;
    int got = 0;
    int avi_open = 0;
    int usb_ok = 1;
    if (!out_path)
        out_path = "clip.avi";
    if (frame_dir && mkdir(frame_dir, 0777) != 0 && errno != EEXIST) {
        fprintf(stderr, "could not create %s\n", frame_dir);
        return 1;
    }
    g_record_stop = 0;
    clip_reset(fps);
    install_stream_sigint();
    if (open_or_report(&usb) != 0)
        return 2;
    if (expect_hello(&usb, &hello) != 0) {
        usb_close(&usb);
        return 1;
    }
    if (usb_send(&usb, NX2_USB_STREAM_START, NULL, 0, NX2CAP_TIMEOUT_MS) != 0 ||
        recv_clip_status(&usb, &clip) != 0) {
        usb_close(&usb);
        return 1;
    }
    if (log_path) {
        log_fp = fopen(log_path, "w");
        if (!log_fp) {
            usb_send(&usb, NX2_USB_STREAM_STOP, NULL, 0, NX2CAP_TIMEOUT_MS);
            usb_close(&usb);
            fprintf(stderr, "could not write %s\n", log_path);
            return 1;
        }
    }
    if (count > 0)
        printf("streaming over USB to %s until %d frames or Ctrl-C\n", out_path, count);
    else
        printf("streaming over USB to %s; Ctrl-C stops and finishes the clip\n", out_path);
    if (log_fp)
        printf("writing USB logs to %s in the same session\n", log_path);
    if (fps)
        printf("writing %u fps; duration follows real capture time\n", fps);
    {
        int pending = 0;
        while (!g_record_stop && (count <= 0 || got < count)) {
            nx2_usb_hdr hdr;
            uint8_t *payload = NULL;
            int rc;
            if (!pending) {
                if (usb_send(&usb, NX2_USB_PING, NULL, 0, NX2CAP_TIMEOUT_MS) != 0) {
                    usb_ok = 0;
                    break;
                }
                pending = 1;
            }
            rc = recv_stream_message(&usb, 250, &hdr, &payload);
            if (rc == NX2CAP_IO_WAIT) {
                if (avi_open && clip_flush_due(mono_ns()) != 0) {
                    usb_ok = 0;
                    break;
                }
                continue;
            }
            pending = 0;
            if (rc != NX2CAP_IO_OK) {
                usb_ok = 0;
                break;
            }
            if (hdr.type == NX2_USB_PONG) {
                free(payload);
                if (avi_open && clip_flush_due(mono_ns()) != 0) {
                    usb_ok = 0;
                    break;
                }
                {
                    struct timespec ts = {0, 20000000L};
                    nanosleep(&ts, NULL);
                }
            } else if (hdr.type != NX2_USB_STREAM_FRAME ||
                       append_stream_frame(out_path, frame_dir, &avi_open, &got, payload,
                                           hdr.payload_len) != 0) {
                free(payload);
                usb_ok = 0;
                break;
            } else {
                free(payload);
            }
            if (log_fp) {
                uint64_t now = mono_ns();
                if (last_log_ns == 0 || now - last_log_ns >= 200000000ull) {
                    if (append_pulled_logs(&usb, log_fp, &log_cursor) != 0) {
                        usb_ok = 0;
                        break;
                    }
                    last_log_ns = now;
                }
            }
        }
        if (usb_ok && pending) {
            nx2_usb_hdr hdr;
            uint8_t *payload = NULL;
            int rc = recv_stream_message(&usb, NX2CAP_TIMEOUT_MS, &hdr, &payload);
            if (rc == NX2CAP_IO_OK && hdr.type == NX2_USB_STREAM_FRAME)
                append_stream_frame(out_path, frame_dir, &avi_open, &got, payload,
                                    hdr.payload_len);
            free(payload);
            if (rc != NX2CAP_IO_OK)
                usb_ok = 0;
        }
    }
    if (usb_ok) {
        int idle;
        usb_send(&usb, NX2_USB_STREAM_STOP, NULL, 0, NX2CAP_TIMEOUT_MS);
        for (idle = 0; idle < 20; idle++) {
            nx2_usb_hdr hdr;
            uint8_t *payload = NULL;
            int rc = recv_stream_message(&usb, NX2CAP_TIMEOUT_MS, &hdr, &payload);
            if (rc != NX2CAP_IO_OK)
                break;
            if (hdr.type == NX2_USB_STREAM_FRAME) {
                if (append_stream_frame(out_path, frame_dir, &avi_open, &got, payload,
                                        hdr.payload_len) != 0) {
                    free(payload);
                    break;
                }
                free(payload);
                continue;
            }
            free(payload);
            if (hdr.type == NX2_USB_CLIP_STATUS)
                break;
        }
    }
    if (log_fp)
        append_pulled_logs(&usb, log_fp, &log_cursor);
    usb_close(&usb);
    if (log_fp) {
        fclose(log_fp);
        printf("wrote %s\n", log_path);
    }
    if (!avi_open || got == 0) {
        fprintf(stderr, "no USB video frames received\n");
        return 1;
    }
    if (finish_clip_avi((uint32_t)got) != 0) {
        fprintf(stderr, "could not finish %s\n", out_path);
        return 1;
    }
    if (fps)
        printf("wrote %s %u frames at %u fps\n", out_path, g_clip_written, fps);
    else
        printf("wrote %s %d frames\n", out_path, got);
    clip_reset(0);
    if (!usb_ok && !g_record_stop && !(count > 0 && got >= count))
        return 1;
    return 0;
}

static int cmd_telemetry(int count)
{
    Nx2Usb usb;
    nx2_usb_hello hello;
    int i;
    if (count <= 0)
        count = 10;
    if (open_or_report(&usb) != 0)
        return 2;
    if (expect_hello(&usb, &hello) != 0) {
        usb_close(&usb);
        return 1;
    }
    if (usb_send(&usb, NX2_USB_TELEMETRY_START, NULL, 0, NX2CAP_TIMEOUT_MS) != 0) {
        usb_close(&usb);
        return 1;
    }
    for (i = 0; i < count; i++) {
        nx2_usb_hdr hdr;
        nx2_usb_telem telem;
        uint8_t *payload = NULL;
        if (i > 0 && usb_send(&usb, NX2_USB_PING, NULL, 0, NX2CAP_TIMEOUT_MS) != 0)
            break;
        if (usb_recv(&usb, &hdr, &payload, NX2CAP_TIMEOUT_MS) != 0)
            break;
        if (hdr.type != NX2_USB_TELEMETRY_SAMPLE || !payload ||
            nx2_usb_telem_unpack(payload, hdr.payload_len, &telem) != 0) {
            free(payload);
            break;
        }
        printf("frames=%llu fps=%.1f avg=%.1f ft=%.2f cpu=%.2f gpu=%s%.2f\n",
               (unsigned long long)telem.frame_count, telem.instant_fps, telem.average_fps,
               telem.frame_time_ms, telem.cpu_prepare_ms, telem.gpu_available ? "" : "n/a ",
               telem.gpu_available ? telem.gpu_time_ms : 0.0f);
        free(payload);
        {
            struct timespec ts = {0, 250000000L};
            nanosleep(&ts, NULL);
        }
    }
    usb_send(&usb, NX2_USB_TELEMETRY_STOP, NULL, 0, NX2CAP_TIMEOUT_MS);
    usb_close(&usb);
    return i > 0 ? 0 : 1;
}

static int cmd_logs(const char *out_path)
{
    Nx2Usb usb;
    nx2_usb_hello hello;
    FILE *fp;
    uint32_t cursor = 0;
    if (!out_path)
        out_path = "nx2cap.log";
    if (open_or_report(&usb) != 0)
        return 2;
    if (expect_hello(&usb, &hello) != 0) {
        usb_close(&usb);
        return 1;
    }
    fp = fopen(out_path, "w");
    if (!fp) {
        usb_close(&usb);
        fprintf(stderr, "could not write %s\n", out_path);
        return 1;
    }
    g_record_stop = 0;
    signal(SIGINT, on_record_sigint);
    printf("writing USB logs to %s; Ctrl-C stops\n", out_path);
    while (!g_record_stop) {
        uint32_t next = cursor;
        char *text = NULL;
        uint32_t text_len = 0;
        if (pull_logs(&usb, cursor, &next, &text, &text_len) != 0) {
            free(text);
            break;
        }
        if (text_len) {
            fwrite(text, 1, text_len, fp);
            fflush(fp);
            fputs(text, stdout);
        }
        free(text);
        cursor = next;
        {
            struct timespec ts = {0, 250000000L};
            nanosleep(&ts, NULL);
        }
    }
    fclose(fp);
    usb_close(&usb);
    printf("wrote %s\n", out_path);
    return 0;
}
#else
static int cmd_status(void)
{
    fprintf(stderr, "nx2cap was built without libusb-1.0.\n");
    return offline();
}
static int cmd_screenshot(const char *png_path, const char *rgba_path)
{
    (void)png_path;
    (void)rgba_path;
    return cmd_status();
}
static int cmd_telemetry(int count)
{
    (void)count;
    return cmd_status();
}
static int cmd_record_stop_only(void)
{
    return cmd_status();
}
static int cmd_record_to_computer(const char *out_path, int max_frames, uint32_t fps)
{
    (void)out_path;
    (void)max_frames;
    (void)fps;
    return cmd_status();
}
static int cmd_stream(int count, const char *out_path, const char *frame_dir, const char *log_path,
                     uint32_t fps)
{
    (void)count;
    (void)out_path;
    (void)frame_dir;
    (void)log_path;
    (void)fps;
    return cmd_status();
}
static int cmd_logs(const char *out_path)
{
    (void)out_path;
    return cmd_status();
}
#endif

int main(int argc, char **argv)
{
    if (argc < 2) {
        usage();
        return offline();
    }
    if (strcmp(argv[1], "status") == 0 || strcmp(argv[1], "connect") == 0)
        return cmd_status();
    if (strcmp(argv[1], "screenshot") == 0) {
        const char *png = "nx2cap-shot.png";
        const char *rgba = NULL;
        int i;
        for (i = 2; i < argc; i++) {
            if (strcmp(argv[i], "-o") == 0 && i + 1 < argc)
                png = argv[++i];
            else if (strcmp(argv[i], "--rgba") == 0 && i + 1 < argc)
                rgba = argv[++i];
            else {
                usage();
                return 1;
            }
        }
        if (rgba && argc == 4)
            png = NULL;
        return cmd_screenshot(png, rgba);
    }
    if (strcmp(argv[1], "telemetry") == 0) {
        int count = 10;
        if (argc >= 4 && strcmp(argv[2], "-n") == 0)
            count = atoi(argv[3]);
        return cmd_telemetry(count);
    }
    if (strcmp(argv[1], "record") == 0) {
        const char *out = "nx2cap-clip.avi";
        int frames = 0;
        uint32_t fps = 0;
        int i;
        if (argc >= 3 && strcmp(argv[2], "stop") == 0)
            return cmd_record_stop_only();
        i = 2;
        if (argc >= 3 && strcmp(argv[2], "start") == 0)
            i = 3;
        else if (argc >= 3 && argv[2][0] != '-') {
            usage();
            return 1;
        }
        for (; i < argc; i++) {
            if (strcmp(argv[i], "-o") == 0 && i + 1 < argc)
                out = argv[++i];
            else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc)
                frames = atoi(argv[++i]);
            else if (strcmp(argv[i], "--fps") == 0 && i + 1 < argc) {
                if (parse_clip_fps(argv[++i], &fps) != 0) {
                    usage();
                    return 1;
                }
            } else {
                usage();
                return 1;
            }
        }
        return cmd_record_to_computer(out, frames, fps);
    }
    if (strcmp(argv[1], "clip") == 0) {
        const char *out = "nx2cap-clip.avi";
        int frames = 0;
        uint32_t fps = 0;
        int i;
        if (argc < 3 || strcmp(argv[2], "save") != 0) {
            usage();
            return 1;
        }
        for (i = 3; i < argc; i++) {
            if (strcmp(argv[i], "-o") == 0 && i + 1 < argc)
                out = argv[++i];
            else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc)
                frames = atoi(argv[++i]);
            else if (strcmp(argv[i], "--fps") == 0 && i + 1 < argc) {
                if (parse_clip_fps(argv[++i], &fps) != 0) {
                    usage();
                    return 1;
                }
            } else {
                usage();
                return 1;
            }
        }
        return cmd_record_to_computer(out, frames, fps);
    }
    if (strcmp(argv[1], "stream") == 0) {
        int count = 0;
        const char *out = "clip.avi";
        const char *frame_dir = NULL;
        const char *log_path = NULL;
        uint32_t fps = 0;
        int i;
        for (i = 2; i < argc; i++) {
            if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
                count = atoi(argv[++i]);
                if (count <= 0) {
                    usage();
                    return 1;
                }
            } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc)
                out = argv[++i];
            else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc)
                frame_dir = argv[++i];
            else if (strcmp(argv[i], "--log") == 0 && i + 1 < argc)
                log_path = argv[++i];
            else if (strcmp(argv[i], "--fps") == 0 && i + 1 < argc) {
                if (parse_clip_fps(argv[++i], &fps) != 0) {
                    usage();
                    return 1;
                }
            } else {
                usage();
                return 1;
            }
        }
        return cmd_stream(count, out, frame_dir, log_path, fps);
    }
    if (strcmp(argv[1], "logs") == 0) {
        const char *out = "nx2cap.log";
        if (argc >= 4 && strcmp(argv[2], "-o") == 0)
            out = argv[3];
        else if (argc > 2) {
            usage();
            return 1;
        }
        return cmd_logs(out);
    }
    if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
        usage();
        return 0;
    }
    usage();
    return 1;
}
