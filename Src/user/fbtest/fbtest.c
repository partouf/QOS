/* fbtest: draws in /dev/fb0 with write, as a Linux program: bands of red,
   green, blue and white, a white border, a moving square for a second. Built
   for Linux (tools/make_test_disk.sh), to run there on a text console and
   with bin/linux. Exits with 42 if every call did what it should. */
#include <fcntl.h>
#include <linux/fb.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

int main(void)
{
	struct fb_var_screeninfo variable;
	struct fb_fix_screeninfo fixed;
	const int screen = open("/dev/fb0", O_RDWR);
	if (screen < 0 || ioctl(screen, FBIOGET_VSCREENINFO, &variable) || ioctl(screen, FBIOGET_FSCREENINFO, &fixed)) {
		perror("/dev/fb0");
		return 1;
	}
	const unsigned width = variable.xres, height = variable.yres, pitch = fixed.line_length / 4;
	printf("%ux%u, %u bits, %u bytes a row\n", width, height, variable.bits_per_pixel, fixed.line_length);
	if (variable.bits_per_pixel != 32)
		return 2;
	const size_t size = (size_t)fixed.line_length * height;
	unsigned *const picture = malloc(size);
	const unsigned colours[] = {255u << variable.red.offset, 255u << variable.green.offset, 255u << variable.blue.offset,
		255u << variable.red.offset | 255u << variable.green.offset | 255u << variable.blue.offset};
	for (unsigned frame = 0; frame < 50; ++frame) {
		for (unsigned y = 0; y < height; ++y)
			for (unsigned x = 0; x < width; ++x)
				picture[y * pitch + x] = x < 2 || y < 2 || x >= width - 2 || y >= height - 2 ? colours[3]
					: y - 100 < 80 && x - 20 * frame - 50 < 80 ? colours[3] : colours[y * 4 / height] >> 1 & 0x7F7F7F;
		if (lseek(screen, 0, SEEK_SET) != 0 || write(screen, picture, size) != (ssize_t)size) {
			perror("write");
			return 3;
		}
		const struct timespec rest = {0, 20000000};
		nanosleep(&rest, NULL);
	}
	return 42;
}
