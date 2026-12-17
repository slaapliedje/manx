/*
 * vp8.c - the lossy WebP picture: one VP8 key frame (RFC 6386). 16x16
 * macroblocks of 4:2:0 YUV, each predicted from its neighbours (whole,
 * or in 4x4 blocks) plus a DCT residual whose coefficients come out of
 * a boolean arithmetic decoder with adaptive contexts; then the in-loop
 * deblocking filter, simple or normal; then the chroma is upsampled
 * ("fancy", the bilinear kind the reference decoder uses) and turned to
 * RGB.
 *
 * Decoded a macroblock row at a time into a rolling cache that keeps a
 * few rows of the previous one, since the filter and the upsampler
 * reach back into it; a row of pixels goes to the sink as soon as
 * nothing more can change it. The arithmetic follows the format's
 * reference decoder (libwebp, BSD) exactly, so pixels match it; the
 * tables are the format's.
 */
#include <string.h>
#include "webp_int.h"

#define BPS		32		/* the work area's stride */
#define Y_OFF		(BPS * 1 + 8)
#define U_OFF		(Y_OFF + BPS * 16 + BPS)
#define V_OFF		(U_OFF + 16)
#define WORK_SIZE	(BPS * 26)
#define EXTRA_Y		9		/* rows of the previous MB row kept */
#define EXTRA_UV	5

/* intra prediction modes */
enum {
	B_DC = 0, B_TM, B_VE, B_HE, B_RD, B_VR, B_LD, B_VL, B_HD, B_HU,
	B_DC_NOTOP = 4, B_DC_NOLEFT = 5, B_DC_NOTOPLEFT = 6
};

static const unsigned char bands[17] = {
	0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7, 0
};
static const unsigned char zigzag[16] = {
	0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15
};
static const unsigned char cat3[] = { 173, 148, 140, 0 };
static const unsigned char cat4[] = { 176, 155, 140, 135, 0 };
static const unsigned char cat5[] = { 180, 157, 141, 134, 130, 0 };
static const unsigned char cat6[] = {
	254, 254, 243, 230, 196, 177, 153, 140, 133, 130, 129, 0
};
static const unsigned char *const cats[4] = { cat3, cat4, cat5, cat6 };
/* where each 4x4 block of a macroblock lies in the work area */
static const unsigned short scan[16] = {
	0 + 0 * BPS, 4 + 0 * BPS, 8 + 0 * BPS, 12 + 0 * BPS,
	0 + 4 * BPS, 4 + 4 * BPS, 8 + 4 * BPS, 12 + 4 * BPS,
	0 + 8 * BPS, 4 + 8 * BPS, 8 + 8 * BPS, 12 + 8 * BPS,
	0 + 12 * BPS, 4 + 12 * BPS, 8 + 12 * BPS, 12 + 12 * BPS
};

/* the format's tables (RFC 6386), as the reference decoder has them */

static const unsigned short vp8_dc_q[128] = {
	4, 5, 6, 7, 8, 9, 10, 10, 11, 12, 13, 14, 15, 16, 17, 17,
	18, 19, 20, 20, 21, 21, 22, 22, 23, 23, 24, 25, 25, 26, 27, 28,
	29, 30, 31, 32, 33, 34, 35, 36, 37, 37, 38, 39, 40, 41, 42, 43,
	44, 45, 46, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58,
	59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74,
	75, 76, 76, 77, 78, 79, 80, 81, 82, 83, 84, 85, 86, 87, 88, 89,
	91, 93, 95, 96, 98, 100, 101, 102, 104, 106, 108, 110, 112, 114, 116, 118,
	122, 124, 126, 128, 130, 132, 134, 136, 138, 140, 143, 145, 148, 151, 154, 157,
};

static const unsigned short vp8_ac_q[128] = {
	4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19,
	20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35,
	36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51,
	52, 53, 54, 55, 56, 57, 58, 60, 62, 64, 66, 68, 70, 72, 74, 76,
	78, 80, 82, 84, 86, 88, 90, 92, 94, 96, 98, 100, 102, 104, 106, 108,
	110, 112, 114, 116, 119, 122, 125, 128, 131, 134, 137, 140, 143, 146, 149, 152,
	155, 158, 161, 164, 167, 170, 173, 177, 181, 185, 189, 193, 197, 201, 205, 209,
	213, 217, 221, 225, 229, 234, 239, 245, 249, 254, 259, 264, 269, 274, 279, 284,
};

static const unsigned char vp8_bmode_p[10][10][9] = {
	{
		{ 231, 120, 48, 89, 115, 113, 120, 152, 112 },
		{ 152, 179, 64, 126, 170, 118, 46, 70, 95 },
		{ 175, 69, 143, 80, 85, 82, 72, 155, 103 },
		{ 56, 58, 10, 171, 218, 189, 17, 13, 152 },
		{ 114, 26, 17, 163, 44, 195, 21, 10, 173 },
		{ 121, 24, 80, 195, 26, 62, 44, 64, 85 },
		{ 144, 71, 10, 38, 171, 213, 144, 34, 26 },
		{ 170, 46, 55, 19, 136, 160, 33, 206, 71 },
		{ 63, 20, 8, 114, 114, 208, 12, 9, 226 },
		{ 81, 40, 11, 96, 182, 84, 29, 16, 36 }
	},
	{
		{ 134, 183, 89, 137, 98, 101, 106, 165, 148 },
		{ 72, 187, 100, 130, 157, 111, 32, 75, 80 },
		{ 66, 102, 167, 99, 74, 62, 40, 234, 128 },
		{ 41, 53, 9, 178, 241, 141, 26, 8, 107 },
		{ 74, 43, 26, 146, 73, 166, 49, 23, 157 },
		{ 65, 38, 105, 160, 51, 52, 31, 115, 128 },
		{ 104, 79, 12, 27, 217, 255, 87, 17, 7 },
		{ 87, 68, 71, 44, 114, 51, 15, 186, 23 },
		{ 47, 41, 14, 110, 182, 183, 21, 17, 194 },
		{ 66, 45, 25, 102, 197, 189, 23, 18, 22 }
	},
	{
		{ 88, 88, 147, 150, 42, 46, 45, 196, 205 },
		{ 43, 97, 183, 117, 85, 38, 35, 179, 61 },
		{ 39, 53, 200, 87, 26, 21, 43, 232, 171 },
		{ 56, 34, 51, 104, 114, 102, 29, 93, 77 },
		{ 39, 28, 85, 171, 58, 165, 90, 98, 64 },
		{ 34, 22, 116, 206, 23, 34, 43, 166, 73 },
		{ 107, 54, 32, 26, 51, 1, 81, 43, 31 },
		{ 68, 25, 106, 22, 64, 171, 36, 225, 114 },
		{ 34, 19, 21, 102, 132, 188, 16, 76, 124 },
		{ 62, 18, 78, 95, 85, 57, 50, 48, 51 }
	},
	{
		{ 193, 101, 35, 159, 215, 111, 89, 46, 111 },
		{ 60, 148, 31, 172, 219, 228, 21, 18, 111 },
		{ 112, 113, 77, 85, 179, 255, 38, 120, 114 },
		{ 40, 42, 1, 196, 245, 209, 10, 25, 109 },
		{ 88, 43, 29, 140, 166, 213, 37, 43, 154 },
		{ 61, 63, 30, 155, 67, 45, 68, 1, 209 },
		{ 100, 80, 8, 43, 154, 1, 51, 26, 71 },
		{ 142, 78, 78, 16, 255, 128, 34, 197, 171 },
		{ 41, 40, 5, 102, 211, 183, 4, 1, 221 },
		{ 51, 50, 17, 168, 209, 192, 23, 25, 82 }
	},
	{
		{ 138, 31, 36, 171, 27, 166, 38, 44, 229 },
		{ 67, 87, 58, 169, 82, 115, 26, 59, 179 },
		{ 63, 59, 90, 180, 59, 166, 93, 73, 154 },
		{ 40, 40, 21, 116, 143, 209, 34, 39, 175 },
		{ 47, 15, 16, 183, 34, 223, 49, 45, 183 },
		{ 46, 17, 33, 183, 6, 98, 15, 32, 183 },
		{ 57, 46, 22, 24, 128, 1, 54, 17, 37 },
		{ 65, 32, 73, 115, 28, 128, 23, 128, 205 },
		{ 40, 3, 9, 115, 51, 192, 18, 6, 223 },
		{ 87, 37, 9, 115, 59, 77, 64, 21, 47 }
	},
	{
		{ 104, 55, 44, 218, 9, 54, 53, 130, 226 },
		{ 64, 90, 70, 205, 40, 41, 23, 26, 57 },
		{ 54, 57, 112, 184, 5, 41, 38, 166, 213 },
		{ 30, 34, 26, 133, 152, 116, 10, 32, 134 },
		{ 39, 19, 53, 221, 26, 114, 32, 73, 255 },
		{ 31, 9, 65, 234, 2, 15, 1, 118, 73 },
		{ 75, 32, 12, 51, 192, 255, 160, 43, 51 },
		{ 88, 31, 35, 67, 102, 85, 55, 186, 85 },
		{ 56, 21, 23, 111, 59, 205, 45, 37, 192 },
		{ 55, 38, 70, 124, 73, 102, 1, 34, 98 }
	},
	{
		{ 125, 98, 42, 88, 104, 85, 117, 175, 82 },
		{ 95, 84, 53, 89, 128, 100, 113, 101, 45 },
		{ 75, 79, 123, 47, 51, 128, 81, 171, 1 },
		{ 57, 17, 5, 71, 102, 57, 53, 41, 49 },
		{ 38, 33, 13, 121, 57, 73, 26, 1, 85 },
		{ 41, 10, 67, 138, 77, 110, 90, 47, 114 },
		{ 115, 21, 2, 10, 102, 255, 166, 23, 6 },
		{ 101, 29, 16, 10, 85, 128, 101, 196, 26 },
		{ 57, 18, 10, 102, 102, 213, 34, 20, 43 },
		{ 117, 20, 15, 36, 163, 128, 68, 1, 26 }
	},
	{
		{ 102, 61, 71, 37, 34, 53, 31, 243, 192 },
		{ 69, 60, 71, 38, 73, 119, 28, 222, 37 },
		{ 68, 45, 128, 34, 1, 47, 11, 245, 171 },
		{ 62, 17, 19, 70, 146, 85, 55, 62, 70 },
		{ 37, 43, 37, 154, 100, 163, 85, 160, 1 },
		{ 63, 9, 92, 136, 28, 64, 32, 201, 85 },
		{ 75, 15, 9, 9, 64, 255, 184, 119, 16 },
		{ 86, 6, 28, 5, 64, 255, 25, 248, 1 },
		{ 56, 8, 17, 132, 137, 255, 55, 116, 128 },
		{ 58, 15, 20, 82, 135, 57, 26, 121, 40 }
	},
	{
		{ 164, 50, 31, 137, 154, 133, 25, 35, 218 },
		{ 51, 103, 44, 131, 131, 123, 31, 6, 158 },
		{ 86, 40, 64, 135, 148, 224, 45, 183, 128 },
		{ 22, 26, 17, 131, 240, 154, 14, 1, 209 },
		{ 45, 16, 21, 91, 64, 222, 7, 1, 197 },
		{ 56, 21, 39, 155, 60, 138, 23, 102, 213 },
		{ 83, 12, 13, 54, 192, 255, 68, 47, 28 },
		{ 85, 26, 85, 85, 128, 128, 32, 146, 171 },
		{ 18, 11, 7, 63, 144, 171, 4, 4, 246 },
		{ 35, 27, 10, 146, 174, 171, 12, 26, 128 }
	},
	{
		{ 190, 80, 35, 99, 180, 80, 126, 54, 45 },
		{ 85, 126, 47, 87, 176, 51, 41, 20, 32 },
		{ 101, 75, 128, 139, 118, 146, 116, 128, 85 },
		{ 56, 41, 15, 176, 236, 85, 37, 9, 62 },
		{ 71, 30, 17, 119, 118, 255, 17, 18, 138 },
		{ 101, 38, 60, 138, 55, 70, 43, 26, 142 },
		{ 146, 36, 19, 30, 171, 255, 97, 27, 20 },
		{ 138, 45, 61, 62, 219, 1, 81, 188, 64 },
		{ 32, 41, 20, 117, 151, 142, 20, 21, 163 },
		{ 112, 19, 12, 61, 195, 128, 48, 4, 24 }
	}
};

static const unsigned char vp8_coef_p0[4][8][3][11] = {
	{
		{
			{ 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128 },
			{ 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128 },
			{ 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128 }
		},
		{
			{ 253, 136, 254, 255, 228, 219, 128, 128, 128, 128, 128 },
			{ 189, 129, 242, 255, 227, 213, 255, 219, 128, 128, 128 },
			{ 106, 126, 227, 252, 214, 209, 255, 255, 128, 128, 128 }
		},
		{
			{ 1, 98, 248, 255, 236, 226, 255, 255, 128, 128, 128 },
			{ 181, 133, 238, 254, 221, 234, 255, 154, 128, 128, 128 },
			{ 78, 134, 202, 247, 198, 180, 255, 219, 128, 128, 128 }
		},
		{
			{ 1, 185, 249, 255, 243, 255, 128, 128, 128, 128, 128 },
			{ 184, 150, 247, 255, 236, 224, 128, 128, 128, 128, 128 },
			{ 77, 110, 216, 255, 236, 230, 128, 128, 128, 128, 128 }
		},
		{
			{ 1, 101, 251, 255, 241, 255, 128, 128, 128, 128, 128 },
			{ 170, 139, 241, 252, 236, 209, 255, 255, 128, 128, 128 },
			{ 37, 116, 196, 243, 228, 255, 255, 255, 128, 128, 128 }
		},
		{
			{ 1, 204, 254, 255, 245, 255, 128, 128, 128, 128, 128 },
			{ 207, 160, 250, 255, 238, 128, 128, 128, 128, 128, 128 },
			{ 102, 103, 231, 255, 211, 171, 128, 128, 128, 128, 128 }
		},
		{
			{ 1, 152, 252, 255, 240, 255, 128, 128, 128, 128, 128 },
			{ 177, 135, 243, 255, 234, 225, 128, 128, 128, 128, 128 },
			{ 80, 129, 211, 255, 194, 224, 128, 128, 128, 128, 128 }
		},
		{
			{ 1, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128 },
			{ 246, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128 },
			{ 255, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128 }
		}
	},
	{
		{
			{ 198, 35, 237, 223, 193, 187, 162, 160, 145, 155, 62 },
			{ 131, 45, 198, 221, 172, 176, 220, 157, 252, 221, 1 },
			{ 68, 47, 146, 208, 149, 167, 221, 162, 255, 223, 128 }
		},
		{
			{ 1, 149, 241, 255, 221, 224, 255, 255, 128, 128, 128 },
			{ 184, 141, 234, 253, 222, 220, 255, 199, 128, 128, 128 },
			{ 81, 99, 181, 242, 176, 190, 249, 202, 255, 255, 128 }
		},
		{
			{ 1, 129, 232, 253, 214, 197, 242, 196, 255, 255, 128 },
			{ 99, 121, 210, 250, 201, 198, 255, 202, 128, 128, 128 },
			{ 23, 91, 163, 242, 170, 187, 247, 210, 255, 255, 128 }
		},
		{
			{ 1, 200, 246, 255, 234, 255, 128, 128, 128, 128, 128 },
			{ 109, 178, 241, 255, 231, 245, 255, 255, 128, 128, 128 },
			{ 44, 130, 201, 253, 205, 192, 255, 255, 128, 128, 128 }
		},
		{
			{ 1, 132, 239, 251, 219, 209, 255, 165, 128, 128, 128 },
			{ 94, 136, 225, 251, 218, 190, 255, 255, 128, 128, 128 },
			{ 22, 100, 174, 245, 186, 161, 255, 199, 128, 128, 128 }
		},
		{
			{ 1, 182, 249, 255, 232, 235, 128, 128, 128, 128, 128 },
			{ 124, 143, 241, 255, 227, 234, 128, 128, 128, 128, 128 },
			{ 35, 77, 181, 251, 193, 211, 255, 205, 128, 128, 128 }
		},
		{
			{ 1, 157, 247, 255, 236, 231, 255, 255, 128, 128, 128 },
			{ 121, 141, 235, 255, 225, 227, 255, 255, 128, 128, 128 },
			{ 45, 99, 188, 251, 195, 217, 255, 224, 128, 128, 128 }
		},
		{
			{ 1, 1, 251, 255, 213, 255, 128, 128, 128, 128, 128 },
			{ 203, 1, 248, 255, 255, 128, 128, 128, 128, 128, 128 },
			{ 137, 1, 177, 255, 224, 255, 128, 128, 128, 128, 128 }
		}
	},
	{
		{
			{ 253, 9, 248, 251, 207, 208, 255, 192, 128, 128, 128 },
			{ 175, 13, 224, 243, 193, 185, 249, 198, 255, 255, 128 },
			{ 73, 17, 171, 221, 161, 179, 236, 167, 255, 234, 128 }
		},
		{
			{ 1, 95, 247, 253, 212, 183, 255, 255, 128, 128, 128 },
			{ 239, 90, 244, 250, 211, 209, 255, 255, 128, 128, 128 },
			{ 155, 77, 195, 248, 188, 195, 255, 255, 128, 128, 128 }
		},
		{
			{ 1, 24, 239, 251, 218, 219, 255, 205, 128, 128, 128 },
			{ 201, 51, 219, 255, 196, 186, 128, 128, 128, 128, 128 },
			{ 69, 46, 190, 239, 201, 218, 255, 228, 128, 128, 128 }
		},
		{
			{ 1, 191, 251, 255, 255, 128, 128, 128, 128, 128, 128 },
			{ 223, 165, 249, 255, 213, 255, 128, 128, 128, 128, 128 },
			{ 141, 124, 248, 255, 255, 128, 128, 128, 128, 128, 128 }
		},
		{
			{ 1, 16, 248, 255, 255, 128, 128, 128, 128, 128, 128 },
			{ 190, 36, 230, 255, 236, 255, 128, 128, 128, 128, 128 },
			{ 149, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128 }
		},
		{
			{ 1, 226, 255, 128, 128, 128, 128, 128, 128, 128, 128 },
			{ 247, 192, 255, 128, 128, 128, 128, 128, 128, 128, 128 },
			{ 240, 128, 255, 128, 128, 128, 128, 128, 128, 128, 128 }
		},
		{
			{ 1, 134, 252, 255, 255, 128, 128, 128, 128, 128, 128 },
			{ 213, 62, 250, 255, 255, 128, 128, 128, 128, 128, 128 },
			{ 55, 93, 255, 128, 128, 128, 128, 128, 128, 128, 128 }
		},
		{
			{ 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128 },
			{ 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128 },
			{ 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128 }
		}
	},
	{
		{
			{ 202, 24, 213, 235, 186, 191, 220, 160, 240, 175, 255 },
			{ 126, 38, 182, 232, 169, 184, 228, 174, 255, 187, 128 },
			{ 61, 46, 138, 219, 151, 178, 240, 170, 255, 216, 128 }
		},
		{
			{ 1, 112, 230, 250, 199, 191, 247, 159, 255, 255, 128 },
			{ 166, 109, 228, 252, 211, 215, 255, 174, 128, 128, 128 },
			{ 39, 77, 162, 232, 172, 180, 245, 178, 255, 255, 128 }
		},
		{
			{ 1, 52, 220, 246, 198, 199, 249, 220, 255, 255, 128 },
			{ 124, 74, 191, 243, 183, 193, 250, 221, 255, 255, 128 },
			{ 24, 71, 130, 219, 154, 170, 243, 182, 255, 255, 128 }
		},
		{
			{ 1, 182, 225, 249, 219, 240, 255, 224, 128, 128, 128 },
			{ 149, 150, 226, 252, 216, 205, 255, 171, 128, 128, 128 },
			{ 28, 108, 170, 242, 183, 194, 254, 223, 255, 255, 128 }
		},
		{
			{ 1, 81, 230, 252, 204, 203, 255, 192, 128, 128, 128 },
			{ 123, 102, 209, 247, 188, 196, 255, 233, 128, 128, 128 },
			{ 20, 95, 153, 243, 164, 173, 255, 203, 128, 128, 128 }
		},
		{
			{ 1, 222, 248, 255, 216, 213, 128, 128, 128, 128, 128 },
			{ 168, 175, 246, 252, 235, 205, 255, 255, 128, 128, 128 },
			{ 47, 116, 215, 255, 211, 212, 255, 255, 128, 128, 128 }
		},
		{
			{ 1, 121, 236, 253, 212, 214, 255, 255, 128, 128, 128 },
			{ 141, 84, 213, 252, 201, 202, 255, 219, 128, 128, 128 },
			{ 42, 80, 160, 240, 162, 185, 255, 205, 128, 128, 128 }
		},
		{
			{ 1, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128 },
			{ 244, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128 },
			{ 238, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128 }
		}
	}
};

static const unsigned char vp8_coef_upd[4][8][3][11] = {
	{
		{
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 176, 246, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 223, 241, 252, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 249, 253, 253, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 244, 252, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 234, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 253, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 246, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 239, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 254, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 248, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 251, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 251, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 254, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 254, 253, 255, 254, 255, 255, 255, 255, 255, 255 },
			{ 250, 255, 254, 255, 254, 255, 255, 255, 255, 255, 255 },
			{ 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		}
	},
	{
		{
			{ 217, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 225, 252, 241, 253, 255, 255, 254, 255, 255, 255, 255 },
			{ 234, 250, 241, 250, 253, 255, 253, 254, 255, 255, 255 }
		},
		{
			{ 255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 223, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 238, 253, 254, 254, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 248, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 249, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 253, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 247, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 252, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 253, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 254, 253, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 250, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		}
	},
	{
		{
			{ 186, 251, 250, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 234, 251, 244, 254, 255, 255, 255, 255, 255, 255, 255 },
			{ 251, 251, 243, 253, 254, 255, 254, 255, 255, 255, 255 }
		},
		{
			{ 255, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 236, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 251, 253, 253, 254, 254, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 254, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 254, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		}
	},
	{
		{
			{ 248, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 250, 254, 252, 254, 255, 255, 255, 255, 255, 255, 255 },
			{ 248, 254, 249, 253, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 253, 253, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 246, 253, 253, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 252, 254, 251, 254, 254, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 254, 252, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 248, 254, 253, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 253, 255, 254, 254, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 251, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 245, 251, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 253, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 251, 253, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 252, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 252, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 249, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 255, 253, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 250, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		},
		{
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 },
			{ 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255 }
		}
	}
};

/* the boolean decoder (RFC 6386, 7.3) */
struct bd {
	const unsigned char *p, *end;
	unsigned int value;
	unsigned int range;
	int bit_count;
	int pad;			/* bytes read past the end */
};

struct quant {
	unsigned short y1[2], y2[2], uv[2];	/* DC, AC */
};

struct finfo {
	unsigned char limit, ilevel, hev, inner;
};

struct vp8 {
	struct img_dec *d;
	int w, h, mbw, mbh;
	struct bd hdr;			/* the first partition: modes */
	struct bd part[8];		/* the coefficients */
	int nparts;
	/* the headers */
	int seg_on, seg_map, seg_abs;
	signed char seg_q[4], seg_lf[4];
	unsigned char seg_p[3];
	int filt_simple, filt_level, filt_sharp, lf_delta;
	signed char ref_lf[4], mode_lf[4];
	int filter_type;		/* 0 none, 1 simple, 2 normal */
	struct quant q[4];
	unsigned char coef_p[4][8][3][11];
	int use_skip, skip_p;
	struct finfo fs[4][2];		/* by segment, 4x4-predicted */
	/* this macroblock */
	int segment, skip, i4x4, uvmode;
	unsigned char imodes[16];
	short coeffs[384];
	unsigned int nz_y, nz_uv;	/* which blocks have coefficients */
	/* contexts along the top and the left */
	unsigned char *intra_t;		/* 4 a column */
	unsigned char intra_l[4];
	unsigned char *nz_t, *nzdc_t;	/* a column each */
	unsigned char nz_l, nzdc_l;
	/* the unfiltered bottom samples of the row above, for prediction */
	unsigned char *top_y, *top_u, *top_v;
	unsigned char work[WORK_SIZE];
	/* the rolling cache: EXTRA_Y + 16 luma rows, EXTRA_UV + 8 chroma */
	unsigned char *cy, *cu, *cv;
	int ys, uvs;			/* strides */
	/* output */
	unsigned char *rgba;
	size_t rgba_n;
	const unsigned char *alpha;
	int ox, oy, cw;
	int next_out;			/* the next row to send */
};

/* --- the boolean decoder ---------------------------------------------- */

static void bd_init(struct bd *b, const unsigned char *p, size_t n)
{
	int i;

	b->p = p;
	b->end = p + n;
	b->value = 0;
	b->pad = 0;
	for (i = 0; i < 2; i++) {
		b->value <<= 8;
		if (b->p < b->end)
			b->value |= *b->p++;
		else
			b->pad++;
	}
	b->range = 255;
	b->bit_count = 0;
}

static int bd_bit(struct bd *b, int prob)
{
	unsigned int split = 1 + (((b->range - 1) * (unsigned int)prob) >> 8);
	unsigned int big = split << 8;
	int r;

	if (b->value >= big) {
		r = 1;
		b->range -= split;
		b->value -= big;
	} else {
		r = 0;
		b->range = split;
	}
	while (b->range < 128) {
		b->value <<= 1;
		b->range <<= 1;
		if (++b->bit_count == 8) {
			b->bit_count = 0;
			if (b->p < b->end)
				b->value |= *b->p++;
			else
				b->pad++;
		}
	}
	return r;
}

/* n bits, most significant first, each as likely as not */
static int bd_value(struct bd *b, int n)
{
	int v = 0;

	while (n-- > 0)
		v |= bd_bit(b, 128) << n;
	return v;
}

static int bd_signed(struct bd *b, int n)
{
	int v = bd_value(b, n);

	return bd_bit(b, 128) ? -v : v;
}

/* read further past the end than a valid stream makes a decoder look */
static int bd_eof(const struct bd *b)
{
	return b->pad >= 2;
}

/* --- the headers ------------------------------------------------------ */

static int clip(int v, int hi)
{
	return v < 0 ? 0 : v > hi ? hi : v;
}

static void parse_segments(struct vp8 *v)
{
	struct bd *b = &v->hdr;
	int s;

	v->seg_on = bd_bit(b, 128);
	v->seg_map = 0;
	v->seg_abs = 1;
	memset(v->seg_q, 0, sizeof v->seg_q);
	memset(v->seg_lf, 0, sizeof v->seg_lf);
	memset(v->seg_p, 255, sizeof v->seg_p);
	if (!v->seg_on)
		return;
	v->seg_map = bd_bit(b, 128);
	if (bd_bit(b, 128)) {			/* update the data */
		v->seg_abs = bd_bit(b, 128);
		for (s = 0; s < 4; s++)
			v->seg_q[s] = bd_bit(b, 128) ? bd_signed(b, 7) : 0;
		for (s = 0; s < 4; s++)
			v->seg_lf[s] = bd_bit(b, 128) ? bd_signed(b, 6) : 0;
	}
	if (v->seg_map)
		for (s = 0; s < 3; s++)
			v->seg_p[s] = bd_bit(b, 128) ? bd_value(b, 8) : 255;
}

static void parse_filter(struct vp8 *v)
{
	struct bd *b = &v->hdr;
	int i;

	v->filt_simple = bd_bit(b, 128);
	v->filt_level = bd_value(b, 6);
	v->filt_sharp = bd_value(b, 3);
	v->lf_delta = bd_bit(b, 128);
	memset(v->ref_lf, 0, sizeof v->ref_lf);
	memset(v->mode_lf, 0, sizeof v->mode_lf);
	if (v->lf_delta && bd_bit(b, 128)) {	/* update the deltas */
		for (i = 0; i < 4; i++)
			if (bd_bit(b, 128))
				v->ref_lf[i] = bd_signed(b, 6);
		for (i = 0; i < 4; i++)
			if (bd_bit(b, 128))
				v->mode_lf[i] = bd_signed(b, 6);
	}
	v->filter_type = v->filt_level == 0 ? 0 : v->filt_simple ? 1 : 2;
}

/* the token partitions: their sizes follow the first partition */
static int parse_partitions(struct vp8 *v, const unsigned char *buf, size_t n)
{
	size_t left = n, psize;
	const unsigned char *sz = buf, *start;
	int p;

	v->nparts = 1 << bd_value(&v->hdr, 2);
	if (n < 3 * (size_t)(v->nparts - 1))
		return IMG_BAD;
	start = buf + 3 * (v->nparts - 1);
	left -= 3 * (v->nparts - 1);
	for (p = 0; p < v->nparts - 1; p++, sz += 3) {
		psize = (size_t)sz[0] | (size_t)sz[1] << 8 | (size_t)sz[2] << 16;
		if (psize > left)
			psize = left;
		bd_init(&v->part[p], start, psize);
		start += psize;
		left -= psize;
	}
	bd_init(&v->part[p], start, left);
	return start < buf + n ? IMG_OK : IMG_BAD;
}

static void parse_quant(struct vp8 *v)
{
	struct bd *b = &v->hdr;
	int base = bd_value(b, 7), i;
	int dy1dc = bd_bit(b, 128) ? bd_signed(b, 4) : 0;
	int dy2dc = bd_bit(b, 128) ? bd_signed(b, 4) : 0;
	int dy2ac = bd_bit(b, 128) ? bd_signed(b, 4) : 0;
	int duvdc = bd_bit(b, 128) ? bd_signed(b, 4) : 0;
	int duvac = bd_bit(b, 128) ? bd_signed(b, 4) : 0;

	for (i = 0; i < 4; i++) {
		struct quant *m = &v->q[i];
		int q;

		if (v->seg_on)
			q = v->seg_abs ? v->seg_q[i] : v->seg_q[i] + base;
		else if (i > 0) {
			v->q[i] = v->q[0];
			continue;
		} else
			q = base;
		m->y1[0] = vp8_dc_q[clip(q + dy1dc, 127)];
		m->y1[1] = vp8_ac_q[clip(q, 127)];
		m->y2[0] = vp8_dc_q[clip(q + dy2dc, 127)] * 2;
		m->y2[1] = vp8_ac_q[clip(q + dy2ac, 127)] * 155 / 100;
		if (m->y2[1] < 8)
			m->y2[1] = 8;
		m->uv[0] = vp8_dc_q[clip(q + duvdc, 117)];
		m->uv[1] = vp8_ac_q[clip(q + duvac, 127)];
	}
}

static void parse_proba(struct vp8 *v)
{
	struct bd *b = &v->hdr;
	int t, i, c, p;

	for (t = 0; t < 4; t++)
		for (i = 0; i < 8; i++)
			for (c = 0; c < 3; c++)
				for (p = 0; p < 11; p++)
					v->coef_p[t][i][c][p] = bd_bit(b, vp8_coef_upd[t][i][c][p])
						? bd_value(b, 8) : vp8_coef_p0[t][i][c][p];
	v->use_skip = bd_bit(b, 128);
	v->skip_p = v->use_skip ? bd_value(b, 8) : 0;
}

/* the filter's strength for each segment, with and without 4x4 modes */
static void filter_strengths(struct vp8 *v)
{
	int s, i4;

	for (s = 0; s < 4; s++)
		for (i4 = 0; i4 <= 1; i4++) {
			struct finfo *f = &v->fs[s][i4];
			int level;

			if (v->seg_on) {
				level = v->seg_lf[s];
				if (!v->seg_abs)
					level += v->filt_level;
			} else
				level = v->filt_level;
			if (v->lf_delta) {
				level += v->ref_lf[0];
				if (i4)
					level += v->mode_lf[0];
			}
			level = clip(level, 63);
			if (level > 0) {
				int ilevel = level;

				if (v->filt_sharp > 0) {
					ilevel >>= v->filt_sharp > 4 ? 2 : 1;
					if (ilevel > 9 - v->filt_sharp)
						ilevel = 9 - v->filt_sharp;
				}
				if (ilevel < 1)
					ilevel = 1;
				f->ilevel = ilevel;
				f->limit = 2 * level + ilevel;
				f->hev = level >= 40 ? 2 : level >= 15 ? 1 : 0;
			} else
				f->limit = 0;
			f->inner = i4;
		}
}

int vp8_header(const unsigned char *b, size_t n, int *w, int *h)
{
	unsigned long bits;

	if (n < 10)
		return 0;
	bits = (unsigned long)b[0] | (unsigned long)b[1] << 8 | (unsigned long)b[2] << 16;
	if (bits & 1)
		return 0;		/* not a key frame */
	if (((bits >> 1) & 7) > 3 || !((bits >> 4) & 1))
		return 0;		/* an unknown profile, or not to be shown */
	if (b[3] != 0x9d || b[4] != 0x01 || b[5] != 0x2a)
		return 0;
	*w = (b[7] << 8 | b[6]) & 0x3fff;
	*h = (b[9] << 8 | b[8]) & 0x3fff;
	return *w > 0 && *h > 0;
}

/* --- modes and coefficients ------------------------------------------- */

static void parse_modes(struct vp8 *v, int mbx)
{
	struct bd *b = &v->hdr;
	unsigned char *top = v->intra_t + 4 * mbx, *left = v->intra_l;
	int x, y;

	if (v->seg_map)
		v->segment = !bd_bit(b, v->seg_p[0]) ? bd_bit(b, v->seg_p[1])
			: bd_bit(b, v->seg_p[2]) + 2;
	else
		v->segment = 0;
	v->skip = v->use_skip ? bd_bit(b, v->skip_p) : 0;
	v->i4x4 = !bd_bit(b, 145);
	if (!v->i4x4) {
		int ymode = bd_bit(b, 156) ? (bd_bit(b, 128) ? B_TM : B_HE)
			: (bd_bit(b, 163) ? B_VE : B_DC);

		v->imodes[0] = ymode;
		memset(top, ymode, 4);
		memset(left, ymode, 4);
	} else {
		unsigned char *modes = v->imodes;

		for (y = 0; y < 4; y++) {
			int ymode = left[y];

			for (x = 0; x < 4; x++) {
				const unsigned char *p = vp8_bmode_p[top[x]][ymode];

				ymode = !bd_bit(b, p[0]) ? B_DC
					: !bd_bit(b, p[1]) ? B_TM
					: !bd_bit(b, p[2]) ? B_VE
					: !bd_bit(b, p[3])
					? (!bd_bit(b, p[4]) ? B_HE
						: (!bd_bit(b, p[5]) ? B_RD : B_VR))
					: (!bd_bit(b, p[6]) ? B_LD
						: (!bd_bit(b, p[7]) ? B_VL
							: (!bd_bit(b, p[8]) ? B_HD : B_HU)));
				top[x] = ymode;
			}
			memcpy(modes, top, 4);
			modes += 4;
			left[y] = ymode;
		}
	}
	v->uvmode = !bd_bit(b, 142) ? B_DC : !bd_bit(b, 114) ? B_VE
		: bd_bit(b, 183) ? B_TM : B_HE;
}

static int large_value(struct bd *b, const unsigned char *p)
{
	int v;

	if (!bd_bit(b, p[3])) {
		if (!bd_bit(b, p[4]))
			v = 2;
		else
			v = 3 + bd_bit(b, p[5]);
	} else if (!bd_bit(b, p[6])) {
		if (!bd_bit(b, p[7]))
			v = 5 + bd_bit(b, 159);
		else {
			v = 7 + 2 * bd_bit(b, 165);
			v += bd_bit(b, 145);
		}
	} else {
		int bit1 = bd_bit(b, p[8]);
		int bit0 = bd_bit(b, p[9 + bit1]);
		int cat = 2 * bit1 + bit0;
		const unsigned char *tab;

		v = 0;
		for (tab = cats[cat]; *tab; tab++)
			v += v + bd_bit(b, *tab);
		v += 3 + (8 << cat);
	}
	return v;
}

/*
 * One block's coefficients from position n on, dequantized into out in
 * natural order: the position after the last nonzero one.
 */
static int get_coeffs(struct bd *b, const unsigned char (*probs)[3][11],
	int ctx, const unsigned short *dq, int n, short *out)
{
	const unsigned char *p = probs[bands[n]][ctx];

	for (; n < 16; n++) {
		int v;

		if (!bd_bit(b, p[0]))
			return n;		/* end of block */
		while (!bd_bit(b, p[1])) {	/* zeros */
			p = probs[bands[++n]][0];
			if (n == 16)
				return 16;
		}
		if (!bd_bit(b, p[2])) {
			v = 1;
			p = probs[bands[n + 1]][1];
		} else {
			v = large_value(b, p);
			p = probs[bands[n + 1]][2];
		}
		out[zigzag[n]] = (short)((bd_bit(b, 128) ? -v : v) * dq[n > 0]);
	}
	return 16;
}

/* the inverse Walsh-Hadamard of the 16 luma DCs into the blocks' DCs */
static void iwht(const short *in, short *out)
{
	int tmp[16], i;

	for (i = 0; i < 4; i++) {
		int a0 = in[0 + i] + in[12 + i], a1 = in[4 + i] + in[8 + i];
		int a2 = in[4 + i] - in[8 + i], a3 = in[0 + i] - in[12 + i];

		tmp[0 + i] = a0 + a1;
		tmp[8 + i] = a0 - a1;
		tmp[4 + i] = a3 + a2;
		tmp[12 + i] = a3 - a2;
	}
	for (i = 0; i < 4; i++) {
		int dc = tmp[0 + i * 4] + 3;
		int a0 = dc + tmp[3 + i * 4], a1 = tmp[1 + i * 4] + tmp[2 + i * 4];
		int a2 = tmp[1 + i * 4] - tmp[2 + i * 4], a3 = dc - tmp[3 + i * 4];

		out[0] = (short)((a0 + a1) >> 3);
		out[16] = (short)((a3 + a2) >> 3);
		out[32] = (short)((a0 - a1) >> 3);
		out[48] = (short)((a3 - a2) >> 3);
		out += 64;
	}
}

static unsigned int nz_code(unsigned int code, int nz, int dc_nz)
{
	return code << 2 | (nz > 3 ? 3 : nz > 1 ? 2 : dc_nz);
}

/* the macroblock's residual: 1 when there is none */
static int parse_residuals(struct vp8 *v, struct bd *tb, int mbx)
{
	const struct quant *q = &v->q[v->segment];
	short *dst = v->coeffs;
	unsigned char tnz, lnz;
	unsigned int nz_y = 0, nz_uv = 0, out_t, out_l;
	int x, y, ch, first;
	const unsigned char (*ac)[3][11];

	memset(dst, 0, sizeof v->coeffs);
	if (!v->i4x4) {
		short dc[16];
		int ctx = v->nzdc_t[mbx] + v->nzdc_l, nz;

		memset(dc, 0, sizeof dc);
		nz = get_coeffs(tb, v->coef_p[1], ctx, q->y2, 0, dc);
		v->nzdc_t[mbx] = v->nzdc_l = nz > 0;
		if (nz > 1)
			iwht(dc, dst);
		else {
			int i, dc0 = (dc[0] + 3) >> 3;

			for (i = 0; i < 16 * 16; i += 16)
				dst[i] = (short)dc0;
		}
		first = 1;
		ac = v->coef_p[0];
	} else {
		first = 0;
		ac = v->coef_p[3];
	}
	tnz = v->nz_t[mbx] & 0x0f;
	lnz = v->nz_l & 0x0f;
	for (y = 0; y < 4; y++) {
		int l = lnz & 1;
		unsigned int code = 0;

		for (x = 0; x < 4; x++) {
			int ctx = l + (tnz & 1);
			int nz = get_coeffs(tb, ac, ctx, q->y1, first, dst);

			l = nz > first;
			tnz = (tnz >> 1) | (l << 7);
			code = nz_code(code, nz, dst[0] != 0);
			dst += 16;
		}
		tnz >>= 4;
		lnz = (lnz >> 1) | (l << 7);
		nz_y = nz_y << 8 | code;
	}
	out_t = tnz;
	out_l = lnz >> 4;
	for (ch = 0; ch < 4; ch += 2) {
		unsigned int code = 0;

		tnz = v->nz_t[mbx] >> (4 + ch);
		lnz = v->nz_l >> (4 + ch);
		for (y = 0; y < 2; y++) {
			int l = lnz & 1;

			for (x = 0; x < 2; x++) {
				int ctx = l + (tnz & 1);
				int nz = get_coeffs(tb, v->coef_p[2], ctx, q->uv, 0, dst);

				l = nz > 0;
				tnz = (tnz >> 1) | (l << 3);
				code = nz_code(code, nz, dst[0] != 0);
				dst += 16;
			}
			tnz >>= 2;
			lnz = (lnz >> 1) | (l << 5);
		}
		nz_uv |= code << (4 * ch);
		out_t |= (tnz << 4) << ch;
		out_l |= (lnz & 0xf0) << ch;
	}
	v->nz_t[mbx] = (unsigned char)out_t;
	v->nz_l = (unsigned char)out_l;
	v->nz_y = nz_y;
	v->nz_uv = nz_uv;
	return !(nz_y | nz_uv);
}

/* --- the inverse DCT and prediction ----------------------------------- */

static unsigned char clip8(int v)
{
	return (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : v);
}

#define MUL1(a)	((((a) * 20091) >> 16) + (a))
#define MUL2(a)	(((a) * 35468) >> 16)

static int clamp16(int v)
{
	return v < -32768 ? -32768 : v > 32767 ? 32767 : v;
}

/* add a block's inverse transform to the predicted pixels */
static void idct_add(const short *in, unsigned char *dst)
{
	int c[16], *tmp = c, i;

	for (i = 0; i < 4; i++) {
		int a = in[0] + in[8], b = in[0] - in[8];
		int cc = MUL2(in[4]) - MUL1(in[12]), d = MUL1(in[4]) + MUL2(in[12]);

		/* (clamped: a sound stream stays within a few thousand, a
		 * corrupt one must not overflow the second pass) */
		tmp[0] = clamp16(a + d);
		tmp[1] = clamp16(b + cc);
		tmp[2] = clamp16(b - cc);
		tmp[3] = clamp16(a - d);
		tmp += 4;
		in++;
	}
	tmp = c;
	for (i = 0; i < 4; i++) {
		int dc = tmp[0] + 4;
		int a = dc + tmp[8], b = dc - tmp[8];
		int cc = MUL2(tmp[4]) - MUL1(tmp[12]), d = MUL1(tmp[4]) + MUL2(tmp[12]);

		dst[0] = clip8(dst[0] + ((a + d) >> 3));
		dst[1] = clip8(dst[1] + ((b + cc) >> 3));
		dst[2] = clip8(dst[2] + ((b - cc) >> 3));
		dst[3] = clip8(dst[3] + ((a - d) >> 3));
		tmp++;
		dst += BPS;
	}
}

static void idct_dc_add(const short *in, unsigned char *dst)
{
	int dc = (in[0] + 4) >> 3, i, j;

	for (j = 0; j < 4; j++, dst += BPS)
		for (i = 0; i < 4; i++)
			dst[i] = clip8(dst[i] + dc);
}

/* a block's residual, by what it has: nothing, DC only, or all */
static void add_residual(unsigned int code, const short *in, unsigned char *dst)
{
	if (code >= 2)
		idct_add(in, dst);
	else if (code == 1)
		idct_dc_add(in, dst);
}

#define DST(x, y)	dst[(x) + (y) * BPS]
#define AVG3(a, b, c)	((unsigned char)(((a) + 2 * (b) + (c) + 2) >> 2))
#define AVG2(a, b)	((unsigned char)(((a) + (b) + 1) >> 1))

static void true_motion(unsigned char *dst, int size)
{
	const unsigned char *top = dst - BPS;
	int x, y, tl = top[-1];

	for (y = 0; y < size; y++, dst += BPS) {
		int l = dst[-1] - tl;

		for (x = 0; x < size; x++)
			dst[x] = clip8(l + top[x]);
	}
}

static void fill(unsigned char *dst, int v, int size)
{
	int y;

	for (y = 0; y < size; y++, dst += BPS)
		memset(dst, v, size);
}

/* 16x16 luma or 8x8 chroma */
static void predict_big(unsigned char *dst, int mode, int size)
{
	int i, dc, shift = size == 16 ? 5 : 4;

	switch (mode) {
	case B_DC:
		dc = 1 << (shift - 1);
		for (i = 0; i < size; i++)
			dc += dst[-1 + i * BPS] + dst[i - BPS];
		fill(dst, dc >> shift, size);
		break;
	case B_DC_NOTOP:
		dc = 1 << (shift - 2);
		for (i = 0; i < size; i++)
			dc += dst[-1 + i * BPS];
		fill(dst, dc >> (shift - 1), size);
		break;
	case B_DC_NOLEFT:
		dc = 1 << (shift - 2);
		for (i = 0; i < size; i++)
			dc += dst[i - BPS];
		fill(dst, dc >> (shift - 1), size);
		break;
	case B_DC_NOTOPLEFT:
		fill(dst, 0x80, size);
		break;
	case B_TM:
		true_motion(dst, size);
		break;
	case B_VE:
		for (i = 0; i < size; i++)
			memcpy(dst + i * BPS, dst - BPS, size);
		break;
	case B_HE:
		for (i = 0; i < size; i++)
			memset(dst + i * BPS, dst[i * BPS - 1], size);
		break;
	}
}

static void predict_4x4(unsigned char *dst, int mode)
{
	const unsigned char *top = dst - BPS;
	int I = dst[-1], J = dst[-1 + BPS], K = dst[-1 + 2 * BPS], L = dst[-1 + 3 * BPS];
	int X = top[-1], A = top[0], B = top[1], C = top[2], D = top[3];
	int E = top[4], F = top[5], G = top[6], H = top[7];
	int i;

	switch (mode) {
	case B_DC: {
		int dc = 4;

		for (i = 0; i < 4; i++)
			dc += top[i] + dst[-1 + i * BPS];
		fill(dst, dc >> 3, 4);
		break;
	}
	case B_TM:
		true_motion(dst, 4);
		break;
	case B_VE: {
		unsigned char vals[4];

		vals[0] = AVG3(X, A, B);
		vals[1] = AVG3(A, B, C);
		vals[2] = AVG3(B, C, D);
		vals[3] = AVG3(C, D, E);
		for (i = 0; i < 4; i++)
			memcpy(dst + i * BPS, vals, 4);
		break;
	}
	case B_HE:
		memset(dst + 0 * BPS, AVG3(X, I, J), 4);
		memset(dst + 1 * BPS, AVG3(I, J, K), 4);
		memset(dst + 2 * BPS, AVG3(J, K, L), 4);
		memset(dst + 3 * BPS, AVG3(K, L, L), 4);
		break;
	case B_RD:
		DST(0, 3) = AVG3(J, K, L);
		DST(1, 3) = DST(0, 2) = AVG3(I, J, K);
		DST(2, 3) = DST(1, 2) = DST(0, 1) = AVG3(X, I, J);
		DST(3, 3) = DST(2, 2) = DST(1, 1) = DST(0, 0) = AVG3(A, X, I);
		DST(3, 2) = DST(2, 1) = DST(1, 0) = AVG3(B, A, X);
		DST(3, 1) = DST(2, 0) = AVG3(C, B, A);
		DST(3, 0) = AVG3(D, C, B);
		break;
	case B_LD:
		DST(0, 0) = AVG3(A, B, C);
		DST(1, 0) = DST(0, 1) = AVG3(B, C, D);
		DST(2, 0) = DST(1, 1) = DST(0, 2) = AVG3(C, D, E);
		DST(3, 0) = DST(2, 1) = DST(1, 2) = DST(0, 3) = AVG3(D, E, F);
		DST(3, 1) = DST(2, 2) = DST(1, 3) = AVG3(E, F, G);
		DST(3, 2) = DST(2, 3) = AVG3(F, G, H);
		DST(3, 3) = AVG3(G, H, H);
		break;
	case B_VR:
		DST(0, 0) = DST(1, 2) = AVG2(X, A);
		DST(1, 0) = DST(2, 2) = AVG2(A, B);
		DST(2, 0) = DST(3, 2) = AVG2(B, C);
		DST(3, 0) = AVG2(C, D);
		DST(0, 3) = AVG3(K, J, I);
		DST(0, 2) = AVG3(J, I, X);
		DST(0, 1) = DST(1, 3) = AVG3(I, X, A);
		DST(1, 1) = DST(2, 3) = AVG3(X, A, B);
		DST(2, 1) = DST(3, 3) = AVG3(A, B, C);
		DST(3, 1) = AVG3(B, C, D);
		break;
	case B_VL:
		DST(0, 0) = AVG2(A, B);
		DST(1, 0) = DST(0, 2) = AVG2(B, C);
		DST(2, 0) = DST(1, 2) = AVG2(C, D);
		DST(3, 0) = DST(2, 2) = AVG2(D, E);
		DST(0, 1) = AVG3(A, B, C);
		DST(1, 1) = DST(0, 3) = AVG3(B, C, D);
		DST(2, 1) = DST(1, 3) = AVG3(C, D, E);
		DST(3, 1) = DST(2, 3) = AVG3(D, E, F);
		DST(3, 2) = AVG3(E, F, G);
		DST(3, 3) = AVG3(F, G, H);
		break;
	case B_HU:
		DST(0, 0) = AVG2(I, J);
		DST(2, 0) = DST(0, 1) = AVG2(J, K);
		DST(2, 1) = DST(0, 2) = AVG2(K, L);
		DST(1, 0) = AVG3(I, J, K);
		DST(3, 0) = DST(1, 1) = AVG3(J, K, L);
		DST(3, 1) = DST(1, 2) = AVG3(K, L, L);
		DST(3, 2) = DST(2, 2) = DST(0, 3) = DST(1, 3) = DST(2, 3) = DST(3, 3) = (unsigned char)L;
		break;
	case B_HD:
		DST(0, 0) = DST(2, 1) = AVG2(I, X);
		DST(0, 1) = DST(2, 2) = AVG2(J, I);
		DST(0, 2) = DST(2, 3) = AVG2(K, J);
		DST(0, 3) = AVG2(L, K);
		DST(3, 0) = AVG3(A, B, C);
		DST(2, 0) = AVG3(X, A, B);
		DST(1, 0) = DST(3, 1) = AVG3(I, X, A);
		DST(1, 1) = DST(3, 2) = AVG3(J, I, X);
		DST(1, 2) = DST(3, 3) = AVG3(K, J, I);
		DST(1, 3) = AVG3(L, K, J);
		break;
	}
}

/* DC prediction at the picture's edges takes what there is */
static int check_mode(int mbx, int mby, int mode)
{
	if (mode == B_DC) {
		if (mbx == 0)
			return mby == 0 ? B_DC_NOTOPLEFT : B_DC_NOLEFT;
		return mby == 0 ? B_DC_NOTOP : B_DC;
	}
	return mode;
}

/* --- the loop filter -------------------------------------------------- */

static int sclip1(int v)	/* to a signed byte */
{
	return v < -128 ? -128 : v > 127 ? 127 : v;
}

static int sclip2(int v)	/* to [-16, 15] */
{
	return v < -16 ? -16 : v > 15 ? 15 : v;
}

static int abs_i(int v)
{
	return v < 0 ? -v : v;
}

static void filter2(unsigned char *p, int step)
{
	int p1 = p[-2 * step], p0 = p[-step], q0 = p[0], q1 = p[step];
	int a = 3 * (q0 - p0) + sclip1(p1 - q1);
	int a1 = sclip2((a + 4) >> 3), a2 = sclip2((a + 3) >> 3);

	p[-step] = clip8(p0 + a2);
	p[0] = clip8(q0 - a1);
}

static void filter4(unsigned char *p, int step)
{
	int p1 = p[-2 * step], p0 = p[-step], q0 = p[0], q1 = p[step];
	int a = 3 * (q0 - p0);
	int a1 = sclip2((a + 4) >> 3), a2 = sclip2((a + 3) >> 3), a3 = (a1 + 1) >> 1;

	p[-2 * step] = clip8(p1 + a3);
	p[-step] = clip8(p0 + a2);
	p[0] = clip8(q0 - a1);
	p[step] = clip8(q1 - a3);
}

static void filter6(unsigned char *p, int step)
{
	int p2 = p[-3 * step], p1 = p[-2 * step], p0 = p[-step];
	int q0 = p[0], q1 = p[step], q2 = p[2 * step];
	int a = sclip1(3 * (q0 - p0) + sclip1(p1 - q1));
	int a1 = (27 * a + 63) >> 7, a2 = (18 * a + 63) >> 7, a3 = (9 * a + 63) >> 7;

	p[-3 * step] = clip8(p2 + a3);
	p[-2 * step] = clip8(p1 + a2);
	p[-step] = clip8(p0 + a1);
	p[0] = clip8(q0 - a1);
	p[step] = clip8(q1 - a2);
	p[2 * step] = clip8(q2 - a3);
}

static int hev(const unsigned char *p, int step, int thresh)
{
	int p1 = p[-2 * step], p0 = p[-step], q0 = p[0], q1 = p[step];

	return abs_i(p1 - p0) > thresh || abs_i(q1 - q0) > thresh;
}

static int needs_filter(const unsigned char *p, int step, int t)
{
	int p1 = p[-2 * step], p0 = p[-step], q0 = p[0], q1 = p[step];

	return 4 * abs_i(p0 - q0) + abs_i(p1 - q1) <= t;
}

static int needs_filter2(const unsigned char *p, int step, int t, int it)
{
	int p3 = p[-4 * step], p2 = p[-3 * step], p1 = p[-2 * step], p0 = p[-step];
	int q0 = p[0], q1 = p[step], q2 = p[2 * step], q3 = p[3 * step];

	if (4 * abs_i(p0 - q0) + abs_i(p1 - q1) > t)
		return 0;
	return abs_i(p3 - p2) <= it && abs_i(p2 - p1) <= it && abs_i(p1 - p0) <= it
		&& abs_i(q3 - q2) <= it && abs_i(q2 - q1) <= it && abs_i(q1 - q0) <= it;
}

/* the simple filter: across an edge of 16 pixels; hstep crosses it */
static void simple_filter16(unsigned char *p, int hstep, int vstep, int thresh)
{
	int i, thresh2 = 2 * thresh + 1;

	for (i = 0; i < 16; i++, p += vstep)
		if (needs_filter(p, hstep, thresh2))
			filter2(p, hstep);
}

/* the normal filter across an edge of size pixels: on a macroblock
 * edge (mb) up to 6 pixels change, inside it 4 */
static void filter_edge(unsigned char *p, int hstep, int vstep, int size,
	int thresh, int ithresh, int hev_thresh, int mb)
{
	int thresh2 = 2 * thresh + 1;

	while (size-- > 0) {
		if (needs_filter2(p, hstep, thresh2, ithresh)) {
			if (hev(p, hstep, hev_thresh))
				filter2(p, hstep);
			else if (mb)
				filter6(p, hstep);
			else
				filter4(p, hstep);
		}
		p += vstep;
	}
}

/* the macroblock at (mbx, mby) in the cache: its left and top edges and
 * the edges inside it, in the format's order */
static void filter_mb(struct vp8 *v, int mbx, int mby, const struct finfo *f)
{
	unsigned char *y = v->cy + EXTRA_Y * v->ys + mbx * 16;
	int ys = v->ys, limit = f->limit, k;

	if (limit == 0)
		return;
	if (v->filter_type == 1) {
		if (mbx > 0)
			simple_filter16(y, 1, ys, limit + 4);
		if (f->inner)
			for (k = 1; k < 4; k++)
				simple_filter16(y + 4 * k, 1, ys, limit);
		if (mby > 0)
			simple_filter16(y, ys, 1, limit + 4);
		if (f->inner)
			for (k = 1; k < 4; k++)
				simple_filter16(y + 4 * k * ys, ys, 1, limit);
	} else {
		unsigned char *u = v->cu + EXTRA_UV * v->uvs + mbx * 8;
		unsigned char *vv = v->cv + EXTRA_UV * v->uvs + mbx * 8;
		int uvs = v->uvs, il = f->ilevel, hv = f->hev;

		if (mbx > 0) {
			filter_edge(y, 1, ys, 16, limit + 4, il, hv, 1);
			filter_edge(u, 1, uvs, 8, limit + 4, il, hv, 1);
			filter_edge(vv, 1, uvs, 8, limit + 4, il, hv, 1);
		}
		if (f->inner) {
			for (k = 1; k < 4; k++)
				filter_edge(y + 4 * k, 1, ys, 16, limit, il, hv, 0);
			filter_edge(u + 4, 1, uvs, 8, limit, il, hv, 0);
			filter_edge(vv + 4, 1, uvs, 8, limit, il, hv, 0);
		}
		if (mby > 0) {
			filter_edge(y, ys, 1, 16, limit + 4, il, hv, 1);
			filter_edge(u, uvs, 1, 8, limit + 4, il, hv, 1);
			filter_edge(vv, uvs, 1, 8, limit + 4, il, hv, 1);
		}
		if (f->inner) {
			for (k = 1; k < 4; k++)
				filter_edge(y + 4 * k * ys, ys, 1, 16, limit, il, hv, 0);
			filter_edge(u + 4 * uvs, uvs, 1, 8, limit, il, hv, 0);
			filter_edge(vv + 4 * uvs, uvs, 1, 8, limit, il, hv, 0);
		}
	}
}

/* --- reconstruction --------------------------------------------------- */

/* the work area's edges for a new row: the left is 129, the top of the
 * first row 127, the corner 129 below the first row */
static void start_row(struct vp8 *v, int mby)
{
	unsigned char *y = v->work + Y_OFF, *u = v->work + U_OFF, *vv = v->work + V_OFF;
	int j;

	for (j = 0; j < 16; j++)
		y[j * BPS - 1] = 129;
	for (j = 0; j < 8; j++)
		u[j * BPS - 1] = vv[j * BPS - 1] = 129;
	if (mby > 0)
		y[-1 - BPS] = u[-1 - BPS] = vv[-1 - BPS] = 129;
	else {
		memset(y - BPS - 1, 127, 16 + 4 + 1);
		memset(u - BPS - 1, 127, 8 + 1);
		memset(vv - BPS - 1, 127, 8 + 1);
	}
}

static void reconstruct(struct vp8 *v, int mbx, int mby)
{
	unsigned char *y = v->work + Y_OFF, *u = v->work + U_OFF, *vv = v->work + V_OFF;
	unsigned char *ty = v->top_y + mbx * 16, *tu = v->top_u + mbx * 8, *tv = v->top_v + mbx * 8;
	unsigned int bits;
	int j, n;

	if (mbx > 0) {
		/* the left samples: the last of the previous macroblock */
		for (j = -1; j < 16; j++)
			memcpy(y + j * BPS - 4, y + j * BPS + 12, 4);
		for (j = -1; j < 8; j++) {
			memcpy(u + j * BPS - 4, u + j * BPS + 4, 4);
			memcpy(vv + j * BPS - 4, vv + j * BPS + 4, 4);
		}
	}
	if (mby > 0) {
		memcpy(y - BPS, ty, 16);
		memcpy(u - BPS, tu, 8);
		memcpy(vv - BPS, tv, 8);
	}
	bits = v->nz_y;
	if (v->i4x4) {
		unsigned char *tr = y - BPS + 16;

		if (mby > 0) {
			if (mbx >= v->mbw - 1)
				memset(tr, ty[15], 4);
			else
				memcpy(tr, ty + 16, 4);
		}
		/* the right column's lower blocks see the same above-right */
		memcpy(tr + 4 * BPS, tr, 4);
		memcpy(tr + 8 * BPS, tr, 4);
		memcpy(tr + 12 * BPS, tr, 4);
		for (n = 0; n < 16; n++, bits <<= 2) {
			unsigned char *dst = y + scan[n];

			predict_4x4(dst, v->imodes[n]);
			add_residual(bits >> 30, v->coeffs + n * 16, dst);
		}
	} else {
		predict_big(y, check_mode(mbx, mby, v->imodes[0]), 16);
		if (bits)
			for (n = 0; n < 16; n++, bits <<= 2)
				add_residual(bits >> 30, v->coeffs + n * 16, y + scan[n]);
	}
	{
		int mode = check_mode(mbx, mby, v->uvmode);
		unsigned int uvbits = v->nz_uv;
		int c;

		predict_big(u, mode, 8);
		predict_big(vv, mode, 8);
		for (c = 0; c < 2; c++) {
			unsigned char *dst = c ? vv : u;
			const short *co = v->coeffs + (16 + 4 * c) * 16;
			unsigned int b8 = (uvbits >> (8 * c)) & 0xff;

			if (b8 == 0)
				continue;
			for (n = 0; n < 4; n++) {
				unsigned char *bd = dst + (n & 1) * 4 + (n >> 1) * 4 * BPS;

				if (b8 & 0xaa)	/* any AC: whole transforms */
					idct_add(co + n * 16, bd);
				else
					idct_dc_add(co + n * 16, bd);
			}
		}
	}
	if (mby < v->mbh - 1) {
		memcpy(ty, y + 15 * BPS, 16);
		memcpy(tu, u + 7 * BPS, 8);
		memcpy(tv, vv + 7 * BPS, 8);
	}
	/* into the cache */
	for (j = 0; j < 16; j++)
		memcpy(v->cy + (EXTRA_Y + j) * v->ys + mbx * 16, y + j * BPS, 16);
	for (j = 0; j < 8; j++) {
		memcpy(v->cu + (EXTRA_UV + j) * v->uvs + mbx * 8, u + j * BPS, 8);
		memcpy(v->cv + (EXTRA_UV + j) * v->uvs + mbx * 8, vv + j * BPS, 8);
	}
}

/* --- output ----------------------------------------------------------- */

static int mulhi(int v, int c)
{
	return (v * c) >> 8;
}

static unsigned char yuv_clip(int v)
{
	return (unsigned char)((v & ~16383) == 0 ? v >> 6 : v < 0 ? 0 : 255);
}

static void put_rgb(unsigned char *o, int y, int u, int v)
{
	int yy = mulhi(y, 19077);

	o[0] = yuv_clip(yy + mulhi(v, 26149) - 14234);
	o[1] = yuv_clip(yy - mulhi(u, 6419) - mulhi(v, 13320) + 8708);
	o[2] = yuv_clip(yy + mulhi(u, 33050) - 17685);
}

/*
 * Row y of the picture from its luma and the two chroma rows nearest
 * it (near at 3/4, far at 1/4 vertically; horizontally each pixel takes
 * 3/4 of its own chroma sample and 1/4 of the neighbour's, in the
 * reference decoder's exact arithmetic), with the alpha, to the sink.
 */
static int emit_row(struct vp8 *v, int y, const unsigned char *ly,
	const unsigned char *nu, const unsigned char *nv,
	const unsigned char *fu, const unsigned char *fv)
{
	unsigned char *o = v->rgba + v->ox * 4;
	const unsigned char *al = v->alpha ? v->alpha + (size_t)y * v->w : NULL;
	int w = v->w, x, last = (w - 1) >> 1;
	int u, vv;

	u = (3 * nu[0] + fu[0] + 2) >> 2;
	vv = (3 * nv[0] + fv[0] + 2) >> 2;
	put_rgb(o, ly[0], u, vv);
	for (x = 1; x <= last; x++) {
		int au = nu[x - 1] + nu[x] + fu[x - 1] + fu[x] + 8;
		int av = nv[x - 1] + nv[x] + fv[x - 1] + fv[x] + 8;
		int Au = (au + 2 * (nu[x] + fu[x - 1])) >> 3, Bu = (au + 2 * (nu[x - 1] + fu[x])) >> 3;
		int Av = (av + 2 * (nv[x] + fv[x - 1])) >> 3, Bv = (av + 2 * (nv[x - 1] + fv[x])) >> 3;

		put_rgb(o + (2 * x - 1) * 4, ly[2 * x - 1], (Au + nu[x - 1]) >> 1, (Av + nv[x - 1]) >> 1);
		put_rgb(o + 2 * x * 4, ly[2 * x], (Bu + nu[x]) >> 1, (Bv + nv[x]) >> 1);
	}
	if (!(w & 1)) {
		u = (3 * nu[last] + fu[last] + 2) >> 2;
		vv = (3 * nv[last] + fv[last] + 2) >> 2;
		put_rgb(o + (w - 1) * 4, ly[w - 1], u, vv);
	}
	if (al)
		for (x = 0; x < w; x++)
			o[x * 4 + 3] = al[x];
	else
		for (x = 0; x < w; x++)
			o[x * 4 + 3] = 255;
	return v->d->sink.row(v->d->sink.ctx, v->oy + y, v->rgba);
}

/*
 * After macroblock row mby: the cache holds luma rows from 16*mby -
 * EXTRA_Y and chroma from 8*mby - EXTRA_UV. Rows below ly_end (luma)
 * and uv_end (chroma) are final; send what those allow (an odd row
 * needs the chroma row below it, so one waits for the next call), or
 * everything when last.
 */
static int emit_rows(struct vp8 *v, int mby, int ly_end, int uv_end, int last)
{
	int y0 = 16 * mby - EXTRA_Y, c0 = 8 * mby - EXTRA_UV, y, r;

	for (y = v->next_out; y < ly_end; y++) {
		int k = y >> 1, near, far;
		const unsigned char *ly = v->cy + (size_t)(y - y0) * v->ys;

		if (y & 1) {			/* between chroma rows k and k+1 */
			near = k;
			far = k + 1;
			if (far >= uv_end) {
				if (!last || y != v->h - 1)
					break;
				far = k;	/* the last row: its own */
			}
		} else {			/* between k-1 and k */
			near = k;
			far = k > 0 ? k - 1 : 0;
			if (k >= uv_end)
				break;
		}
		r = emit_row(v, y, ly,
			v->cu + (size_t)(near - c0) * v->uvs, v->cv + (size_t)(near - c0) * v->uvs,
			v->cu + (size_t)(far - c0) * v->uvs, v->cv + (size_t)(far - c0) * v->uvs);
		if (r < 0)
			return IMG_STOP;
		v->next_out = y + 1;
	}
	return IMG_OK;
}

/* --- the frame -------------------------------------------------------- */

static void vp8_release(struct vp8 *v)
{
	struct img_dec *d = v->d;

	img_release(d, v->intra_t, (size_t)v->mbw * 4);
	img_release(d, v->nz_t, (size_t)v->mbw);
	img_release(d, v->nzdc_t, (size_t)v->mbw);
	img_release(d, v->top_y, (size_t)v->ys);
	img_release(d, v->top_u, (size_t)v->uvs);
	img_release(d, v->top_v, (size_t)v->uvs);
	img_release(d, v->cy, (size_t)v->ys * (EXTRA_Y + 16));
	img_release(d, v->cu, (size_t)v->uvs * (EXTRA_UV + 8));
	img_release(d, v->cv, (size_t)v->uvs * (EXTRA_UV + 8));
	img_release(d, v->rgba, v->rgba_n);
	img_release(d, v, sizeof *v);
}

int vp8_decode(struct img_dec *d, const unsigned char *b, size_t n,
	const unsigned char *alpha, int ox, int oy, int cw)
{
	struct vp8 *v;
	unsigned long tag;
	size_t part0;
	int w, h, mbx, mby, r = IMG_OK;

	if (!vp8_header(b, n, &w, &h))
		return IMG_BAD;
	if (w > IMG_MAX_SIDE || h > IMG_MAX_SIDE)
		return IMG_TOOBIG;
	if ((v = img_alloc(d, sizeof *v)) == NULL)
		return IMG_TOOBIG;
	memset(v, 0, sizeof *v);
	v->d = d;
	v->w = w;
	v->h = h;
	v->mbw = (w + 15) >> 4;
	v->mbh = (h + 15) >> 4;
	v->ys = v->mbw * 16;
	v->uvs = v->mbw * 8;
	v->alpha = alpha;
	v->ox = ox;
	v->oy = oy;
	v->cw = cw;
	v->rgba_n = (size_t)cw * 4;
	if ((v->intra_t = img_alloc(d, (size_t)v->mbw * 4)) == NULL
		|| (v->nz_t = img_alloc(d, (size_t)v->mbw)) == NULL
		|| (v->nzdc_t = img_alloc(d, (size_t)v->mbw)) == NULL
		|| (v->top_y = img_alloc(d, (size_t)v->ys)) == NULL
		|| (v->top_u = img_alloc(d, (size_t)v->uvs)) == NULL
		|| (v->top_v = img_alloc(d, (size_t)v->uvs)) == NULL
		|| (v->cy = img_alloc(d, (size_t)v->ys * (EXTRA_Y + 16))) == NULL
		|| (v->cu = img_alloc(d, (size_t)v->uvs * (EXTRA_UV + 8))) == NULL
		|| (v->cv = img_alloc(d, (size_t)v->uvs * (EXTRA_UV + 8))) == NULL
		|| (v->rgba = img_alloc(d, v->rgba_n)) == NULL) {
		vp8_release(v);
		return IMG_TOOBIG;
	}
	memset(v->rgba, 0, v->rgba_n);
	memset(v->intra_t, B_DC, (size_t)v->mbw * 4);
	memset(v->nz_t, 0, (size_t)v->mbw);
	memset(v->nzdc_t, 0, (size_t)v->mbw);

	/* the first partition, and the headers in it */
	tag = (unsigned long)b[0] | (unsigned long)b[1] << 8 | (unsigned long)b[2] << 16;
	part0 = tag >> 5;
	b += 10;
	n -= 10;
	if (part0 > n) {
		vp8_release(v);
		return IMG_BAD;
	}
	bd_init(&v->hdr, b, part0);
	bd_bit(&v->hdr, 128);		/* colour space */
	bd_bit(&v->hdr, 128);		/* clamping type */
	parse_segments(v);
	parse_filter(v);
	if (parse_partitions(v, b + part0, n - part0) != IMG_OK) {
		vp8_release(v);
		return IMG_BAD;
	}
	parse_quant(v);
	bd_bit(&v->hdr, 128);		/* "refresh entropy probs" */
	parse_proba(v);
	if (bd_eof(&v->hdr)) {
		vp8_release(v);
		return IMG_BAD;
	}
	filter_strengths(v);

	for (mby = 0; mby < v->mbh && r == IMG_OK; mby++) {
		struct bd *tb = &v->part[mby & (v->nparts - 1)];
		int last = mby == v->mbh - 1;

		memset(v->intra_l, B_DC, 4);
		v->nz_l = v->nzdc_l = 0;
		if (mby > 0) {
			/* the previous row's last rows move up */
			memmove(v->cy, v->cy + 16 * (size_t)v->ys, (size_t)v->ys * EXTRA_Y);
			memmove(v->cu, v->cu + 8 * (size_t)v->uvs, (size_t)v->uvs * EXTRA_UV);
			memmove(v->cv, v->cv + 8 * (size_t)v->uvs, (size_t)v->uvs * EXTRA_UV);
		}
		start_row(v, mby);
		for (mbx = 0; mbx < v->mbw; mbx++) {
			int skip;

			parse_modes(v, mbx);
			skip = v->skip;
			if (!skip)
				skip = parse_residuals(v, tb, mbx);
			else {
				v->nz_t[mbx] = v->nz_l = 0;
				if (!v->i4x4)
					v->nzdc_t[mbx] = v->nzdc_l = 0;
				v->nz_y = v->nz_uv = 0;
				memset(v->coeffs, 0, sizeof v->coeffs);
			}
			if (bd_eof(tb) || bd_eof(&v->hdr)) {
				r = IMG_BAD;
				break;
			}
			reconstruct(v, mbx, mby);
			if (v->filter_type > 0) {
				struct finfo f = v->fs[v->segment][v->i4x4];

				f.inner |= !skip;
				filter_mb(v, mbx, mby, &f);
			}
		}
		if (r != IMG_OK)
			break;
		if (last)
			r = emit_rows(v, mby, v->h, (v->h + 1) >> 1, 1);
		else
			r = emit_rows(v, mby, 16 * mby + 8, 8 * mby + 4, 0);
	}
	vp8_release(v);
	return r == IMG_OK ? IMG_END : r;
}
