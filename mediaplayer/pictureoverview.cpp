// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file pictureoverview.cpp
 * Overview of the Pictures and Videos
 *
 * @copyright 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libswscale/swscale.h>
}

#include <vdr/font.h>

#include "mediaresume.h"
#include "pictureoverview.h"

static constexpr tColor COLOR_BACKGROUND = 0xFF000000;  ///< background of the overview
static constexpr tColor COLOR_TILE = 0xFF262626;        ///< tile of a picture
static constexpr tColor COLOR_SELECTED = 0xFFE0E0E0;    ///< frame of the selected picture
static constexpr tColor COLOR_TEXT = 0xFFFFFFFF;        ///< text of the bar
static constexpr tColor COLOR_DURATION = 0xC0000000;    ///< background of the duration of a video

/**
 * Get the EXIF orientation of a decoded picture
 *
 * @param frame        the decoded picture
 * @return             the orientation 1 - 8 (1: upright)
 *
 * @ingroup mediaplayer
 */
static int FrameOrientation(const AVFrame *frame)
{
	const AVDictionaryEntry *tag = av_dict_get(frame->metadata, "Orientation", nullptr, 0);
	if (tag)
		return atoi(tag->value);

	// without the EXIF tag, the display matrix only rotates
	const AVFrameSideData *matrix = av_frame_get_side_data(frame, AV_FRAME_DATA_DISPLAYMATRIX);
	if (!matrix)
		return 1;

	int degrees = (360 - static_cast<int>(lround(av_display_rotation_get(reinterpret_cast<const int32_t *>(matrix->data))))) % 360;
	return degrees == 90 ? 6 : degrees == 180 ? 3 : degrees == 270 ? 8 : 1;
}

/**
 * Turn the pixels of a picture like an EXIF orientation
 *
 * @param src          the pixels
 * @param[in,out] w    width of the picture
 * @param[in,out] h    height of the picture
 * @param orientation  EXIF orientation (6: 90 degrees clockwise, 3: 180 degrees, 8: 270 degrees)
 * @return             the turned pixels
 *
 * @ingroup mediaplayer
 */
static std::vector<tColor> Orient(const std::vector<tColor> &src, int &w, int &h, int orientation)
{
	if (orientation < 2 || orientation > 8)
		return src;

	bool transpose = orientation >= 5;
	int outW = transpose ? h : w;
	int outH = transpose ? w : h;
	std::vector<tColor> out(src.size());

	for (int y = 0; y < outH; y++) {
		for (int x = 0; x < outW; x++) {
			int sx, sy;
			switch (orientation) {
				case 2:  sx = w - 1 - x; sy = y;         break;
				case 3:  sx = w - 1 - x; sy = h - 1 - y; break;
				case 4:  sx = x;         sy = h - 1 - y; break;
				case 5:  sx = y;         sy = x;         break;
				case 6:  sx = y;         sy = h - 1 - x; break;
				case 7:  sx = w - 1 - y; sy = h - 1 - x; break;
				default: sx = w - 1 - y; sy = x;         break;
			}
			out[y * outW + x] = src[sy * w + sx];
		}
	}

	w = outW;
	h = outH;
	return out;
}

/**
 * Decode the first frame of a picture (or the first key frame of a video)
 *
 * The decoder is drained after the key frame, so a video doesn't need to be
 * read up to the next key frame.
 *
 * @ingroup mediaplayer
 */
static bool DecodePicture(AVFormatContext *format, AVCodecContext *ctx, int idx, AVPacket *pkt, AVFrame *frame)
{
	while (av_read_frame(format, pkt) >= 0) {
		bool key = pkt->stream_index == idx && (pkt->flags & AV_PKT_FLAG_KEY);
		int err = pkt->stream_index == idx ? avcodec_send_packet(ctx, pkt) : 0;
		av_packet_unref(pkt);
		if (err < 0)
			return false;
		if (avcodec_receive_frame(ctx, frame) == 0)
			return true;
		if (key)
			break;
	}

	avcodec_send_packet(ctx, nullptr);
	return avcodec_receive_frame(ctx, frame) == 0;
}

/**
 * Scale a decoded picture into a thumbnail and turn it upright
 *
 * @param frame        the decoded picture
 * @param max          max. size of the thumbnail
 * @param rotation     clockwise rotation by the user in degrees
 * @return             the thumbnail (nullptr on error)
 *
 * @ingroup mediaplayer
 */
static cImage *ScalePicture(const AVFrame *frame, const cSize &max, int rotation)
{
	int orientation = FrameOrientation(frame);
	int turn = rotation == 90 ? 6 : rotation == 180 ? 3 : rotation == 270 ? 8 : 1;
	bool transpose = (orientation >= 5) != (turn >= 5);

	// the size of the upright thumbnail, then the size before it is turned
	int width = transpose ? frame->height : frame->width;
	int height = transpose ? frame->width : frame->height;
	double scale = std::min({1.0, double(max.Width()) / width, double(max.Height()) / height});
	int w = std::max(1, int(lround(width * scale)));
	int h = std::max(1, int(lround(height * scale)));
	if (transpose)
		std::swap(w, h);

	// a jpeg is full range yuv (swscale warns about the jpeg pixel formats)
	AVPixelFormat format = static_cast<AVPixelFormat>(frame->format);
	bool fullRange = frame->color_range == AVCOL_RANGE_JPEG;
	switch (format) {
		case AV_PIX_FMT_YUVJ420P: format = AV_PIX_FMT_YUV420P; fullRange = true; break;
		case AV_PIX_FMT_YUVJ422P: format = AV_PIX_FMT_YUV422P; fullRange = true; break;
		case AV_PIX_FMT_YUVJ440P: format = AV_PIX_FMT_YUV440P; fullRange = true; break;
		case AV_PIX_FMT_YUVJ444P: format = AV_PIX_FMT_YUV444P; fullRange = true; break;
		default: break;
	}

	SwsContext *sws = sws_getContext(frame->width, frame->height, format, w, h, AV_PIX_FMT_RGB32, SWS_BILINEAR, nullptr, nullptr, nullptr);
	if (!sws)
		return nullptr;

	if (fullRange) {
		int *invTable, *table, srcRange, dstRange, brightness, contrast, saturation;
		sws_getColorspaceDetails(sws, &invTable, &srcRange, &table, &dstRange, &brightness, &contrast, &saturation);
		sws_setColorspaceDetails(sws, invTable, 1, table, dstRange, brightness, contrast, saturation);
	}

	std::vector<tColor> pixels(w * h);
	uint8_t *dst[] = { reinterpret_cast<uint8_t *>(pixels.data()) };
	int dstStride[] = { w * 4 };
	sws_scale(sws, frame->data, frame->linesize, 0, frame->height, dst, dstStride);
	sws_freeContext(sws);

	pixels = Orient(Orient(pixels, w, h, orientation), w, h, turn);
	return new cImage(cSize(w, h), pixels.data());
}

/**
 * Create the thumbnail of a picture or a video
 *
 * A large jpeg is decoded at a fraction of its size, which is much faster. A
 * video shows its first key frame after 10% of its duration (the first frame
 * is often black).
 *
 * @param path           the picture or video
 * @param max            max. size of the thumbnail
 * @param rotation       clockwise rotation by the user in degrees
 * @param[out] duration  duration of a video in seconds (0: a picture)
 * @param position       position of the frame of a video (part of its duration)
 * @return               the thumbnail (nullptr, if the file can't be decoded)
 *
 * @ingroup mediaplayer
 */
static cImage *CreateThumbnail(const std::string &path, const cSize &max, int rotation, int &duration, double position = 0.1)
{
	AVFormatContext *format = nullptr;
	AVCodecContext *ctx = nullptr;
	AVPacket *pkt = av_packet_alloc();
	AVFrame *frame = av_frame_alloc();
	const AVCodec *codec = nullptr;
	cImage *image = nullptr;
	int idx = -1;

	if (pkt && frame && avformat_open_input(&format, path.c_str(), nullptr, nullptr) == 0 &&
	    avformat_find_stream_info(format, nullptr) >= 0)
		idx = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);

	// a picture has no duration (an animation is shown like a video)
	duration = idx >= 0 && format->duration > AV_TIME_BASE ? format->duration / AV_TIME_BASE : 0;
	if (duration)
		av_seek_frame(format, -1, (format->start_time != AV_NOPTS_VALUE ? format->start_time : 0) + static_cast<int64_t>(format->duration * position),
		              AVSEEK_FLAG_BACKWARD);

	if (idx >= 0 && (ctx = avcodec_alloc_context3(codec)) &&
	    avcodec_parameters_to_context(ctx, format->streams[idx]->codecpar) >= 0) {
		if (duration) {
			ctx->skip_frame = AVDISCARD_NONKEY;
			ctx->thread_count = 0;
			ctx->thread_type = FF_THREAD_SLICE;
		}
		int size = std::max(max.Width(), max.Height());
		while (ctx->lowres < codec->max_lowres && (ctx->width >> (ctx->lowres + 1)) >= size && (ctx->height >> (ctx->lowres + 1)) >= size)
			ctx->lowres++;

		if (avcodec_open2(ctx, codec, nullptr) == 0 && DecodePicture(format, ctx, idx, pkt, frame))
			image = ScalePicture(frame, max, rotation);
	}

	avcodec_free_context(&ctx);
	avformat_close_input(&format);
	av_frame_free(&frame);
	av_packet_free(&pkt);

	return image;
}

/**
 * Create the overview
 *
 * @param paths          the pictures
 * @param current        index of the selected picture
 * @param rotationFile   file with the rotations of the pictures
 * @param animate        true: the selected video shows several frames in turn
 */
cPictureOverview::cPictureOverview(const std::vector<std::string> &paths, int current, const std::string &rotationFile, bool animate)
	: cThread("drmdev overview"),
	  m_paths(paths),
	  m_rotationFile(rotationFile),
	  m_animate(animate),
	  m_current(current),
	  m_page(current / PAGE)
{
}

cPictureOverview::~cPictureOverview()
{
	m_wakeup.Signal();
	Cancel(5);    // a large picture takes some time
	delete m_pOsd;
}

/**
 * Open the osd of the overview and start the thumbnails
 *
 * @retval false     the osd can't show the thumbnails (no true color osd)
 */
bool cPictureOverview::Open(void)
{
	if (!cOsdProvider::SupportsTrueColor())
		return false;

	int width = cOsd::OsdWidth();
	int height = cOsd::OsdHeight();
	tArea area = { 0, 0, width - 1, height - 1, 32 };

	m_pOsd = cOsdProvider::NewOsd(cOsd::OsdLeft(), cOsd::OsdTop());
	if (!m_pOsd || m_pOsd->SetAreas(&area, 1) != oeOk || !(m_pPixmap = m_pOsd->CreatePixmap(0, cRect(0, 0, width, height))))
		return false;

	int barHeight = cFont::GetFont(fontOsd)->Height() * 3 / 2;
	m_cellWidth = width / COLS;
	m_cellHeight = (height - barHeight) / ROWS;
	m_pad = std::max(4, m_cellWidth / 32);
	m_thumbSize.Set(m_cellWidth - 2 * m_pad, m_cellHeight - 2 * m_pad);

	Start();
	Draw();

	return true;
}

/**
 * Handle a key
 *
 * The arrow keys select a picture and turn the pages, Ok and FastFwd show the
 * selected picture, Back closes the overview.
 *
 * @param key        the key (kNone draws the new thumbnails)
 * @return           index of the selected picture, KEEP_OPEN or CLOSE
 */
int cPictureOverview::ProcessKey(eKeys key)
{
	if (key & k_Release)
		return KEEP_OPEN;

	int current = m_current;

	switch (int(RAWKEY(key))) {
		case kNone:
			if (m_newThumbs.exchange(false))
				Draw();
			else
				Animate();
			return KEEP_OPEN;
		case kLeft:
			current--;
			break;
		case kRight:
			current++;
			break;
		case kUp:
			current -= COLS;
			break;
		case kDown:
			current += COLS;
			break;
		case kOk:
		case kFastFwd:
			return m_current;
		case kBack:
			return CLOSE;
		default:
			return KEEP_OPEN;
	}

	Select(std::clamp(current, 0, static_cast<int>(m_paths.size()) - 1));
	return KEEP_OPEN;
}

/**
 * Select a picture, its page is shown
 *
 * @param index      index of the picture
 */
void cPictureOverview::Select(int index)
{
	int previous = m_current;
	m_current = index;
	bool newPage = index / PAGE != m_page;
	if (newPage)
		m_page = index / PAGE;
	m_wakeup.Signal();    // the thread creates the thumbnails of another page or the frames of a selected video

	if (newPage) {
		Draw();
		return;
	}

	std::lock_guard<std::mutex> lock(m_mutex);
	DrawCell(previous);
	DrawCell(index);
	DrawBar();
	m_pOsd->Flush();
}

/**
 * Draw the shown page
 */
void cPictureOverview::Draw(void)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	int count = m_paths.size();

	m_pPixmap->Fill(COLOR_BACKGROUND);
	for (int i = m_page * PAGE; i < std::min(count, (m_page + 1) * PAGE); i++)
		DrawCell(i);
	DrawBar();
	m_pOsd->Flush();
}

/**
 * Draw the cell of a picture on the shown page (with the thumbnails locked)
 *
 * @param index      index of the picture
 */
void cPictureOverview::DrawCell(int index)
{
	int x = (index % PAGE) % COLS * m_cellWidth;
	int y = (index % PAGE) / COLS * m_cellHeight;
	cRect tile(x + m_pad / 2, y + m_pad / 2, m_cellWidth - m_pad, m_cellHeight - m_pad);
	int frame = std::max(2, m_pad / 2);

	m_pPixmap->DrawRectangle(tile, index == m_current ? COLOR_SELECTED : COLOR_TILE);
	if (index == m_current)
		m_pPixmap->DrawRectangle(cRect(tile.X() + frame, tile.Y() + frame, tile.Width() - 2 * frame, tile.Height() - 2 * frame), COLOR_TILE);

	// the selected video shows its frames in turn
	auto it = m_thumbs.find(index);
	const cImage *shown = it != m_thumbs.end() ? it->second.image.get() : nullptr;
	if (index == m_current && index == m_animIndex && m_animPos > 0 && m_animPos <= static_cast<int>(m_animFrames.size()))
		shown = m_animFrames[m_animPos - 1].get();
	if (shown) {
		const cImage &image = *shown;
		m_pPixmap->DrawImage(cPoint(x + (m_cellWidth - image.Width()) / 2, y + (m_cellHeight - image.Height()) / 2), image);
	}

	// a video shows its duration in the corner
	if (it != m_thumbs.end() && it->second.duration) {
		const cFont *font = cFont::GetFont(fontSml);
		int d = it->second.duration;
		cString text = d >= 3600 ? cString::sprintf("%d:%02d:%02d", d / 3600, d / 60 % 60, d % 60) : cString::sprintf("%d:%02d", d / 60, d % 60);
		int w = font->Width(text) + 2 * m_pad;
		int h = font->Height();
		cRect box(tile.X() + tile.Width() - w - frame, tile.Y() + tile.Height() - h - frame, w, h);
		m_pPixmap->DrawRectangle(box, COLOR_DURATION);
		m_pPixmap->DrawText(cPoint(box.X() + m_pad, box.Y()), text, COLOR_TEXT, COLOR_DURATION, font);
	}
}

/**
 * Draw the bar with the name and the number of the selected picture
 */
void cPictureOverview::DrawBar(void)
{
	const cFont *font = cFont::GetFont(fontOsd);
	int y = ROWS * m_cellHeight;
	int height = m_pOsd->Height() - y;
	const std::string &path = m_paths[m_current];
	std::string name = path.substr(path.find_last_of('/') + 1);
	cString number = cString::sprintf("%d/%d", m_current + 1, static_cast<int>(m_paths.size()));
	int numberWidth = font->Width(number);
	int textY = y + (height - font->Height()) / 2;

	m_pPixmap->DrawRectangle(cRect(0, y, m_pOsd->Width(), height), COLOR_BACKGROUND);
	m_pPixmap->DrawText(cPoint(m_pad, textY), name.c_str(), COLOR_TEXT, COLOR_BACKGROUND, font,
	                    std::max(0, m_pOsd->Width() - numberWidth - 4 * m_pad));
	m_pPixmap->DrawText(cPoint(m_pOsd->Width() - numberWidth - m_pad, textY), number, COLOR_TEXT, COLOR_BACKGROUND, font);
}

/**
 * Show the next frame of the selected video (see m_animate)
 */
void cPictureOverview::Animate(void)
{
	static constexpr uint64_t FRAME_MS = 700;

	std::lock_guard<std::mutex> lock(m_mutex);
	if (m_animIndex != m_current || m_animFrames.empty() || m_animTimer.Elapsed() < FRAME_MS)
		return;

	// the thumbnail is the first frame
	m_animTimer.Set();
	m_animPos = (m_animPos + 1) % (m_animFrames.size() + 1);
	DrawCell(m_current);
	m_pOsd->Flush();
}

/**
 * Create the next frame of the selected video (see m_animate)
 *
 * @retval false     no frame is needed
 */
bool cPictureOverview::CreateAnimationFrame(void)
{
	int index = m_current;
	size_t count;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (index != m_animIndex) {
			m_animIndex = index;
			m_animFrames.clear();
			m_animPos = 0;
		}
		auto it = m_thumbs.find(index);
		if (it == m_thumbs.end() || !it->second.image || !it->second.duration || m_animFrames.size() >= ANIMATION_FRAMES - 1)
			return false;
		count = m_animFrames.size();
	}

	// the thumbnail shows 10%, the frames show 20% to 80%
	int duration = 0;
	cImage *image = CreateThumbnail(m_paths[index], m_thumbSize, 0, duration, 0.2 + 0.1 * count);

	std::lock_guard<std::mutex> lock(m_mutex);
	if (index == m_animIndex && m_animFrames.size() == count)
		m_animFrames.emplace_back(image ? image : new cImage(*m_thumbs[index].image));
	else
		delete image;

	return true;
}

/**
 * Get the next picture, whose thumbnail is needed
 *
 * The thumbnails of the shown page come first, then the ones of the next and
 * the previous page. The other thumbnails are dropped.
 *
 * @param pageOnly   true: only the thumbnails of the shown page
 * @return           index of the picture (-1, if none is needed)
 */
int cPictureOverview::NextThumbnail(bool pageOnly)
{
	int page = m_page;
	int count = m_paths.size();
	std::lock_guard<std::mutex> lock(m_mutex);

	for (auto it = m_thumbs.begin(); it != m_thumbs.end();)
		it = std::abs(it->first / PAGE - page) > 1 ? m_thumbs.erase(it) : std::next(it);

	for (int p : { page, page + 1, page - 1 }) {
		for (int i = std::max(0, p * PAGE); i < std::min(count, (p + 1) * PAGE); i++) {
			if (!m_thumbs.count(i))
				return i;
		}
		if (pageOnly)
			break;
	}

	return -1;
}

/**
 * Thread, which creates the thumbnails
 */
void cPictureOverview::Action(void)
{
	while (Running()) {
		// the frames of the selected video come after the thumbnails of the shown page
		int index = NextThumbnail(true);
		if (index < 0 && m_animate && CreateAnimationFrame())
			continue;
		if (index < 0)
			index = NextThumbnail(false);
		if (index < 0) {
			m_wakeup.Wait(100);
			continue;
		}

		const std::string &path = m_paths[index];
		int rotation = path[0] == '/' ? std::max<int64_t>(cMediaResume(m_rotationFile).Get(path), 0) : 0;
		int duration = 0;
		cImage *image = CreateThumbnail(path, m_thumbSize, rotation, duration);

		std::lock_guard<std::mutex> lock(m_mutex);
		m_thumbs[index] = { std::unique_ptr<cImage>(image), duration };
		m_newThumbs = true;
	}
}
