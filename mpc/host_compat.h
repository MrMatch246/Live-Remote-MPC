/* host_compat.h: the parts of <linux/input.h> that lrmpc.c uses, for a build on macOS (LR_HOST) that runs lrmpc
 * without the MPC's hardware. There the touchscreen is never opened: touches arrive through lr_touch. */
#pragma once
#include <stdint.h>
#include <sys/time.h>
struct input_event { struct timeval time; uint16_t type, code; int32_t value; };
struct input_absinfo { int32_t value, minimum, maximum, fuzz, flat, resolution; };
#define EV_SYN 0x00
#define EV_ABS 0x03
#define SYN_REPORT 0
#define ABS_MT_SLOT 0x2f
#define ABS_MT_POSITION_X 0x35
#define ABS_MT_POSITION_Y 0x36
#define ABS_MT_TRACKING_ID 0x39
#define EVIOCGABS(a) (0x80184540UL + (a))
#define EVIOCGMTSLOTS(len) (0x8000450aUL | ((unsigned long)(len) << 16))
