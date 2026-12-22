/**
 * @file usb_device.h
 * @brief Device-side USB transport for an NX2Capture NRO.
 *
 * Starts libnx usbComms in a worker thread. The render loop must not block
 * on USB reads or writes. Hardware USB is unverified until a console run.
 */
#ifndef NX2_USB_DEVICE_H
#define NX2_USB_DEVICE_H

#include <stdint.h>

#include "nx2/telemetry.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 0 if usbComms started. Non-zero leaves USB offline; the NRO can continue. */
int nx2_usb_device_start(uint16_t width, uint16_t height);
void nx2_usb_device_stop(void);
int nx2_usb_device_ready(void);

void nx2_usb_device_publish_stats(const nx2_tel_stats *stats);
void nx2_usb_device_publish_log(const char *line);

/** 1 if the host asked for a screenshot. `want_rgba` is 1 for raw RGBA. */
int nx2_usb_device_take_shot_request(int *want_rgba);

void nx2_usb_device_submit_shot(const uint8_t *rgba, uint32_t width, uint32_t height);
void nx2_usb_device_fail_shot(uint32_t code, const char *message);

#ifdef __cplusplus
}
#endif

#endif /* NX2_USB_DEVICE_H */
