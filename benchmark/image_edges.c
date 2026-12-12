/*
 * Grayscale edge detection on four deterministic 720p frames.
 * Regenerate the QBE input with:
 *   cproc -emit-qbe benchmark/image_edges.c -o benchmark/image_edges.qbe
 * The optional argument is the number of frames to process.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum {
	Width = 1280,
	Height = 720,
	Frames = 4,
	Bins = 256,
};

typedef uint8_t Row[Width];

static Row source[Frames][Height];
static Row horizontal[Height];
static Row blurred[Height];

static void
make_frames(void)
{
	uint32_t noise = 1;

	for (int f = 0; f < Frames; f++)
		for (int y = 0; y < Height; y++)
			for (int x = 0; x < Width; x++) {
				int dx = x - (Width / 3 + 100 * f);
				int dy = y - Height / 2;
				int circle = dx * dx + dy * dy < 190 * 190;
				int tiles = ((x / 96) ^ (y / 72)) & 1;

				noise = noise * 1664525u + 1013904223u;
				source[f][y][x] = 24 + x * 48 / Width
					+ 32 * tiles + 96 * circle + (noise >> 28);
			}
}

static uint8_t
smooth(int a, int b, int c)
{
	return (a + 2 * b + c + 2) >> 2;
}

static void
blur_frame(Row *frame)
{
	for (int y = 0; y < Height; y++) {
		const uint8_t *row = frame[y];

		horizontal[y][0] = smooth(row[0], row[0], row[1]);
		for (int x = 1; x < Width - 1; x++)
			horizontal[y][x] = smooth(row[x-1], row[x], row[x+1]);
		horizontal[y][Width-1] =
			smooth(row[Width-2], row[Width-1], row[Width-1]);
	}
	for (int y = 0; y < Height; y++) {
		const uint8_t *top = horizontal[y > 0 ? y - 1 : y];
		const uint8_t *mid = horizontal[y];
		const uint8_t *bot = horizontal[y < Height - 1 ? y + 1 : y];

		for (int x = 0; x < Width; x++)
			blurred[y][x] = smooth(top[x], mid[x], bot[x]);
	}
}

/* Use the L1 magnitude of the Sobel gradient and saturate to eight bits. */
static unsigned
magnitude(int gx, int gy)
{
	unsigned n = (gx < 0 ? -gx : gx) + (gy < 0 ? -gy : gy);
	return n < Bins ? n : Bins - 1;
}

static unsigned
sobel(const uint8_t *top, const uint8_t *mid, const uint8_t *bot, int x)
{
	int gx = top[x+1] - top[x-1] + 2 * (mid[x+1] - mid[x-1])
		+ bot[x+1] - bot[x-1];
	int gy = bot[x-1] - top[x-1] + 2 * (bot[x] - top[x])
		+ bot[x+1] - top[x+1];

	return magnitude(gx, gy);
}

static void
edge_row(const uint8_t *top, const uint8_t *mid, const uint8_t *bot,
	unsigned *hist)
{
	for (int x = 1; x < Width - 1; x++)
		hist[sobel(top, mid, bot, x)]++;
}

static uint64_t
edge_checksum(Row *frame)
{
	unsigned hist[Bins] = {0};
	uint64_t checksum = 0;

	blur_frame(frame);
	for (int y = 1; y < Height - 1; y++)
		edge_row(blurred[y-1], blurred[y], blurred[y+1], hist);
	for (int i = 0; i < Bins; i++)
		checksum = checksum * 33 + hist[i];
	return checksum;
}

int
main(int argc, char **argv)
{
	long frames = 120;
	uint64_t checksum = 0;
	clock_t start;

	if (argc == 2) {
		char *end;

		frames = strtol(argv[1], &end, 10);
		if (*end || frames < 1 || frames > 1000000)
			frames = 0;
	}
	if (argc > 2 || frames == 0) {
		fprintf(stderr, "usage: %s [frames from 1 to 1000000]\n", argv[0]);
		return 2;
	}

	make_frames();
	start = clock();
	for (long f = 0; f < frames; f++)
		checksum = checksum * 31 + edge_checksum(source[f % Frames]);
	double seconds = (double)(clock() - start) / CLOCKS_PER_SEC;

	printf("frames=%ld checksum=%016llx cpu_seconds=%.6f frames_per_second=%.2f\n",
		frames, (unsigned long long)checksum, seconds,
		seconds > 0 ? frames / seconds : 0.0);
	return 0;
}
