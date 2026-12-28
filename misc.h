// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file misc.h
 * Misc Functions
 *
 * @copyright 2009 - 2012 by Lutz Sammer.  All Rights Reserved.
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_MISC_H
#define __DRMDEVICE_MISC_H

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdint>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/rational.h>
}

// the channel layout API (AVChannelLayout) is used everywhere
#if LIBAVUTIL_VERSION_INT < AV_VERSION_INT(57,28,100)
#error "FFmpeg 5.1 or newer is needed"
#endif

#include <vdr/osd.h>
#include <vdr/remux.h>

#ifdef USE_GLES
#include <EGL/egl.h>
#include <GLES2/gl2.h>

#include "logger.h"

/**
 * @addtogroup misc
 * @{
 */

/****************************************************************************************
 * GL Helpers
 ***************************************************************************************/
/**
 * Check for OpenGL errors and log them
 *
 * @param stmt     the checked statement
 * @param fname    source file
 * @param line     line in the source file
 */
static inline void glCheckError(const char *stmt, const char *fname, int line) {
	GLint err = glGetError();
	if (err != GL_NO_ERROR)
		LOGERROR("GL Error (0x%08x): %s failed at %s:%i", err, stmt, fname, line);
}

/**
 * Check for EGL errors and log them
 *
 * @param stmt     the checked statement
 * @param fname    source file
 * @param line     line in the source file
 */
static inline void eglCheckError(const char *stmt, const char *fname, int line) {
	EGLint err = eglGetError();
	if (err != EGL_SUCCESS)
		LOGERROR("EGL ERROR (0x%08x): %s failed at %s:%i", err, stmt, fname, line);
}

/** glCheckError macro */
#define GL_CHECK(stmt) do { \
		stmt; \
		glCheckError(#stmt, __FILE__, __LINE__); \
	} while (0)

/** eglCheckError macro */
#define EGL_CHECK(stmt) do { \
		stmt; \
		eglCheckError(#stmt, __FILE__, __LINE__); \
	} while (0)

#endif // USE_GLES


/****************************************************************************************
 * FFmpeg Helpers
 ***************************************************************************************/
#ifndef AV_NOPTS_VALUE
#define AV_NOPTS_VALUE INT64_C(0x8000000000000000)   ///< undefined timestamp value (from libavutil)
#endif

/**
 * Check, if this is an interlaced frame
 *
 * @param frame    AVFrame
 */
static inline bool isInterlacedFrame(AVFrame *frame)
{
#if LIBAVUTIL_VERSION_INT < AV_VERSION_INT(58,7,100)
	return frame->interlaced_frame;
#else
	return frame->flags & AV_FRAME_FLAG_INTERLACED;
#endif
}

/**
 * Check, if this is an interlaced frame, which starts with the bottom field
 *
 * @param frame    AVFrame
 */
static inline bool isBottomFieldFirstFrame(AVFrame *frame)
{
#if LIBAVUTIL_VERSION_INT < AV_VERSION_INT(58,7,100)
	return frame->interlaced_frame && !frame->top_field_first;
#else
	return (frame->flags & AV_FRAME_FLAG_INTERLACED) && !(frame->flags & AV_FRAME_FLAG_TOP_FIELD_FIRST);
#endif
}

#ifdef av_err2str
#undef av_err2str
/**
 * Workaround for av_err2str() not working with C++
 *
 * The string stays valid for the next two calls of the same thread, so up to
 * three strings can be used in one log message. Each thread has its own buffers.
 *
 * @param errnum    FFmpeg error code
 *
 * @return          the error string
 */
static inline const char* av_err2string(int errnum)
{
	thread_local char str[3][AV_ERROR_MAX_STRING_SIZE];
	thread_local int idx = 0;

	idx = (idx + 1) % 3;
	av_make_error_string(str[idx], AV_ERROR_MAX_STRING_SIZE, errnum);

	return str[idx];
}
/** C++ replacement of FFmpeg's av_err2str(), which uses a C compound literal */
#define av_err2str(err) av_err2string(err)
#endif

/****************************************************************************************
 * Misc Helpers
 ***************************************************************************************/

/**
 * Format a timestamp as a nice string
 *
 * The string stays valid for the next two calls of the same thread, so up to
 * three timestamps can be used in one log message. Each thread has its own buffers.
 *
 * @param ts       time stamp
 * @param divisor  optional divisor for the given timestamp int (must be > 0)
 */
static inline const char *Timestamp2String(int64_t ts, uint8_t divisor)
{
	thread_local char buf[3][20];
	thread_local int idx = 0;

	if (ts == (int64_t) AV_NOPTS_VALUE) {
		return "--:--:--.---";
	}

	ts /= divisor;

	idx = (idx + 1) % 3;
	snprintf(buf[idx], sizeof(buf[idx]), "%2d:%02d:%02d.%03d",
		(int)(ts / (3600000)), (int)((ts / (60000)) % 60),
		(int)((ts / (1000)) % 60), (int)(ts % 1000));

	return buf[idx];
}

/**
 * Convert a color component with premultiplied alpha back to straight alpha
 *
 * A color component can't be greater than its alpha in a correctly premultiplied
 * pixel. The result is limited to 255, otherwise it would overflow for an
 * incorrectly premultiplied pixel.
 *
 * @param color    premultiplied color component
 * @param alpha    alpha value (> 0)
 */
static inline uint8_t UnmultiplyAlpha(uint8_t color, uint8_t alpha)
{
	return std::min(0xFF, 0xFF * color / alpha);
}

/**
 * Blend a front color component with the given alpha over a back color component
 *
 * @param back     back color component
 * @param front    front color component (straight alpha)
 * @param alpha    alpha value of the front
 */
static inline uint8_t BlendColor(uint8_t back, uint8_t front, uint8_t alpha)
{
	return (front * alpha + back * (0xFF - alpha)) / 0xFF;
}

/**
 * Get the sample aspect ratio of an anamorphic HD broadcast without one
 *
 * A broadcast with a reduced HD width (e.g. 1280x1080) is 16:9.
 *
 * @param width     width of the video
 * @param height    height of the video
 * @return          the sample aspect ratio for 16:9 (0/1, if the size isn't an anamorphic HD size)
 */
static inline AVRational AnamorphicHdSar(int width, int height)
{
	if ((height == 1080 && (width == 1440 || width == 1280 || width == 960)) || (height == 720 && width == 960)) {
		AVRational sar;
		av_reduce(&sar.num, &sar.den, 16 * height, 9 * width, INT_MAX);
		return sar;
	}

	return {0, 1};
}

/**
 * Get the difference of two pts in ms across the 33-bit pts wrap
 *
 * @param ptsMs       pts in ms
 * @param refPtsMs    reference pts in ms
 * @return ptsMs - refPtsMs, within half of the pts range
 */
static inline int64_t PtsDiffMs(int64_t ptsMs, int64_t refPtsMs)
{
	constexpr int64_t wrapMs = (1LL << 33) * 1000 / PTSTICKS;
	int64_t diff = ptsMs - refPtsMs;

	if (diff > wrapMs / 2)
		diff -= wrapMs;
	else if (diff < -wrapMs / 2)
		diff += wrapMs;

	return diff;
}

/** Input PTS is in PTSTICKS */
static inline const char *Timestamp2StringPts(int64_t ts) { return Timestamp2String(ts, PTSTICKS / 1000); }
/** Input PTS is in ms */
static inline const char *Timestamp2StringMs(int64_t ts) { return Timestamp2String(ts, 1); }

/**
 * Read a big endian number
 *
 * @param data     data (big endian)
 * @param count    number of bytes (1 - 4)
 */
static inline uint32_t ReadBytes(const uint8_t *data, int count)
{
	uint32_t value = 0;

	for (int i = 0; i < count; i++) {
		value <<= 8;
		value |= data[i];
	}

	return value;
}

/**
 * Compute the shown part of a zoomed picture and its position on the screen
 *
 * The picture, which is fitted into the screen, is magnified around its centre
 * by the zoom-in factor. The parts beyond the screen are cropped, so the aspect
 * ratio is kept: A picture, which fills the width of the screen, is cropped off
 * all sides. A picture with a pillarbox (e.g. 4:3 on 16:9) grows to the width
 * of the screen first and is only cropped at the top and the bottom, so +33.3%
 * fills a 16:9 screen with a 16:9 picture, which is letterboxed in 4:3. The
 * offsets and the sizes of the shown part are even to keep the chroma planes
 * aligned.
 *
 * @param width          picture width
 * @param height         picture height
 * @param zoom           zoom-in factor in 1/10 % (0 = no zoom)
 * @param screen         the screen (the display or the video window)
 * @param[in,out] dest   the fitted picture on the screen, becomes the position of the shown part
 * @param[out] crop      the shown part of the picture
 * @param panX           moves the magnified picture (-1000: its left edge, 1000: its right edge on the screen)
 * @param panY           moves the magnified picture (-1000: its top edge, 1000: its bottom edge on the screen)
 */
static inline void ZoomRects(int width, int height, int zoom, const cRect &screen, cRect &dest, cRect &crop, int panX = 0, int panY = 0)
{
	crop.Set(0, 0, width, height);

	if (zoom <= 0 || width <= 0 || height <= 0 || dest.Width() <= 0 || dest.Height() <= 0)
		return;

	// the magnified picture
	double scale = (1000.0 + zoom) / 1000.0;
	double zoomedW = dest.Width() * scale;
	double zoomedH = dest.Height() * scale;
	double zoomedX = dest.X() - (zoomedW - dest.Width()) / 2;
	double zoomedY = dest.Y() - (zoomedH - dest.Height()) / 2;
	zoomedX -= panX * std::max(0.0, zoomedW - screen.Width()) / 2000;
	zoomedY -= panY * std::max(0.0, zoomedH - screen.Height()) / 2000;

	// its part on the screen
	double left = std::max<double>(zoomedX, screen.X());
	double top = std::max<double>(zoomedY, screen.Y());
	double right = std::min<double>(zoomedX + zoomedW, screen.X() + screen.Width());
	double bottom = std::min<double>(zoomedY + zoomedH, screen.Y() + screen.Height());
	dest.Set(std::lround(left), std::lround(top), std::lround(right - left), std::lround(bottom - top));

	// the same part of the picture
	int cropX = static_cast<int>(std::lround((left - zoomedX) * width / zoomedW)) & ~1;
	int cropY = static_cast<int>(std::lround((top - zoomedY) * height / zoomedH)) & ~1;
	int cropW = static_cast<int>(std::lround((right - left) * width / zoomedW)) & ~1;
	int cropH = static_cast<int>(std::lround((bottom - top) * height / zoomedH)) & ~1;
	crop.Set(cropX, cropY, std::clamp(cropW, 2, width - cropX), std::clamp(cropH, 2, height - cropY));
}

/** @} */

#endif
