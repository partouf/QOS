/* NetSurf on QOS: the screen and the keyboard for libnsfb's surface "qos"
 * (qos_surface.c), in C, from QOS's C++ interfaces (qos_screen.cpp) */
#ifndef QOS_SCREEN_H
#define QOS_SCREEN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Whether the program can show a picture; then the screen's size */
int qos_screen_size(int *width, int *height);

/* Rows of 32-bit pixels (0x00RRGGBB) into the program's picture, offset
 * bytes from its start; then shown at once, as a whole picture. Whether
 * all of them went in */
int qos_screen_put(size_t offset, const void *pixels, size_t length);

/* A key of the program's terminal that went down (is_down 1; 2: again, as
 * it is held) or up (0), as its
 * USB HID usage (keyboard page): waits at most timeout milliseconds for one
 * (0: not at all; below 0: for good). Whether there was one */
int qos_screen_key(int timeout, int *is_down, uint32_t *key);

#ifdef __cplusplus
}
#endif

#endif
