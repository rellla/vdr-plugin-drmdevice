// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file subtitle.cpp
 * Subtitles of the Mediaplayer
 *
 * @copyright 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include <algorithm>

#include <vdr/config.h>
#include <vdr/device.h>
#include <vdr/font.h>
#include <vdr/osd.h>

#include "subtitle.h"

cSubtitles::~cSubtitles(void)
{
	Hide();
}

/**
 * Add a subtitle
 *
 * A subtitle without an end is shown until the next subtitle starts, at most
 * UNKNOWN_DURATION (UNKNOWN_BITMAP_DURATION for a bitmap subtitle). A bitmap
 * subtitle is also ended by the next bitmap or empty subtitle.
 *
 * @param startPts  start of the display (PES timebase)
 * @param endPts    end of the display (PES timebase), AV_NOPTS_VALUE or
 *                  startPts, if the end is unknown
 * @param lines     text lines
 * @param bitmaps   bitmaps
 */
void cSubtitles::Add(int64_t startPts, int64_t endPts, const std::vector<std::string> &lines, std::vector<sSubtitleBitmap> bitmaps)
{
	std::lock_guard<std::mutex> lock(m_mutex);

	// a bitmap subtitle replaces the previous ones (like a DVB page)
	bool replaces = !bitmaps.empty() || lines.empty();
	for (auto &subtitle : m_subtitles) {
		if ((subtitle.endUnknown || (replaces && !subtitle.bitmaps.empty())) && subtitle.startPts < startPts && subtitle.endPts > startPts)
			subtitle.endPts = startPts;
	}

	if (lines.empty() && bitmaps.empty())
		return;

	bool endUnknown = endPts <= startPts;
	int64_t duration = bitmaps.empty() ? UNKNOWN_DURATION : UNKNOWN_BITMAP_DURATION;
	sSubtitle subtitle = { m_nextId++, startPts, endUnknown ? startPts + duration : endPts, endUnknown, lines, std::move(bitmaps) };

	auto pos = std::upper_bound(m_subtitles.begin(), m_subtitles.end(), startPts,
		[](int64_t pts, const sSubtitle &s) { return pts < s.startPts; });
	m_subtitles.insert(pos, std::move(subtitle));
}

/**
 * Drop all subtitles and hide the shown one (e.g. after a jump)
 */
void cSubtitles::Clear(void)
{
	std::lock_guard<std::mutex> lock(m_mutex);

	m_subtitles.clear();
	Hide();
}

/**
 * Show the subtitles of the given presentation time
 *
 * @param stc       presentation time of the played video (PES timebase)
 */
void cSubtitles::Process(int64_t stc)
{
	std::lock_guard<std::mutex> lock(m_mutex);

	// a subtitle, which ended, is dropped (it may be behind one, which still runs)
	m_subtitles.erase(std::remove_if(m_subtitles.begin(), m_subtitles.end(),
		[stc](const sSubtitle &s) { return s.endPts <= stc; }), m_subtitles.end());

	std::vector<uint64_t> ids;
	std::vector<std::string> lines;
	std::vector<const sSubtitleBitmap *> bitmaps;
	for (auto &subtitle : m_subtitles) {
		if (subtitle.startPts > stc)
			break;
		ids.push_back(subtitle.id);
		lines.insert(lines.end(), subtitle.lines.begin(), subtitle.lines.end());
		for (auto &bitmap : subtitle.bitmaps)
			bitmaps.push_back(&bitmap);
	}

	if (ids == m_shownIds)
		return;

	if (!bitmaps.empty())
		ShowBitmaps(bitmaps);
	else if (!lines.empty())
		Show(lines);
	else
		Hide();
	m_shownIds = ids;
}

/**
 * Draw the subtitle lines centered at the bottom of the screen
 *
 * Long lines are wrapped. The colors and the transparencies of VDR's subtitle
 * setup are used, the subtitle offset moves the subtitles down.
 *
 * @param lines     text lines
 */
void cSubtitles::Show(const std::vector<std::string> &lines)
{
	Hide();

	int width, height;
	double aspect;
	cDevice::PrimaryDevice()->GetOsdSize(width, height, aspect);
	if (width <= 0 || height <= 0)
		return;

	int fontHeight = height / 20;
	if (!m_pFont || m_fontHeight != fontHeight) {
		m_pFont.reset(cFont::CreateFont(Setup.FontOsd, fontHeight));
		m_fontHeight = fontHeight;
	}
	if (!m_pFont)
		return;

	// wrap the lines, which are too long
	int maxWidth = width * 9 / 10;
	std::vector<std::string> wrapped;
	for (auto &line : lines) {
		cTextWrapper wrapper(line.c_str(), m_pFont.get(), maxWidth);
		for (int i = 0; i < wrapper.Lines(); i++)
			wrapped.push_back(wrapper.GetLine(i));
	}

	int lineHeight = m_pFont->Height();
	int padding = lineHeight / 4;
	int areaHeight = static_cast<int>(wrapped.size()) * lineHeight;
	int top = std::clamp(height - height / 12 - areaHeight + Setup.SubtitleOffset, 0, std::max(height - areaHeight, 0));

	m_pOsd = cOsdProvider::NewOsd(0, top, OSD_LEVEL_SUBTITLES);
	tArea area = { 0, 0, width - 1, areaHeight - 1, 32 };
	if (m_pOsd->CanHandleAreas(&area, 1) != oeOk) {
		area.bpp = 8;
		if (m_pOsd->CanHandleAreas(&area, 1) != oeOk) {
			delete m_pOsd;
			m_pOsd = nullptr;
			return;
		}
	}
	m_pOsd->SetAreas(&area, 1);

	tColor fg = static_cast<tColor>((10 - Setup.SubtitleFgTransparency) * 0xFF / 10) << 24 | 0x00FFFFFF;
	tColor bg = static_cast<tColor>((10 - Setup.SubtitleBgTransparency) * 0xFF / 10) << 24;

	m_pOsd->DrawRectangle(0, 0, width - 1, areaHeight - 1, clrTransparent);
	for (size_t i = 0; i < wrapped.size(); i++) {
		int textWidth = m_pFont->Width(wrapped[i].c_str()) + 2 * padding;
		int x = std::max((width - textWidth) / 2, 0);
		int y = static_cast<int>(i) * lineHeight;
		m_pOsd->DrawRectangle(x, y, std::min(x + textWidth, width) - 1, y + lineHeight - 1, bg);
		m_pOsd->DrawText(x + padding, y, wrapped[i].c_str(), fg, bg, m_pFont.get());
	}
	m_pOsd->Flush();
}

/**
 * Draw the bitmaps of subtitles, scaled from their canvas to the OSD
 *
 * The transparencies of VDR's subtitle setup are used, the subtitle offset
 * moves the bitmaps down.
 *
 * @param bitmaps   bitmaps
 */
void cSubtitles::ShowBitmaps(const std::vector<const sSubtitleBitmap *> &bitmaps)
{
	Hide();

	int width, height;
	double aspect;
	cDevice::PrimaryDevice()->GetOsdSize(width, height, aspect);
	if (width <= 0 || height <= 0)
		return;

	// the bitmaps on the osd
	std::vector<cRect> rects;
	cRect box;
	for (const sSubtitleBitmap *bitmap : bitmaps) {
		int canvasWidth = std::max(bitmap->canvas.Width(), 1);
		int canvasHeight = std::max(bitmap->canvas.Height(), 1);
		int x = bitmap->rect.X() * width / canvasWidth;
		int y = bitmap->rect.Y() * height / canvasHeight + Setup.SubtitleOffset;
		int w = std::max(bitmap->rect.Width() * width / canvasWidth, 1);
		int h = std::max(bitmap->rect.Height() * height / canvasHeight, 1);
		cRect rect(std::clamp(x, 0, width - 1), std::clamp(y, 0, height - 1), 0, 0);
		rect.SetSize(std::min(w, width - rect.X()), std::min(h, height - rect.Y()));
		rects.push_back(rect);
		box = box.IsEmpty() ? rect : box.Combined(rect);
	}
	if (box.IsEmpty())
		return;

	m_pOsd = cOsdProvider::NewOsd(box.X(), box.Y(), OSD_LEVEL_SUBTITLES);
	tArea area = { 0, 0, box.Width() - 1, box.Height() - 1, 32 };
	if (m_pOsd->CanHandleAreas(&area, 1) != oeOk) {
		area.bpp = 8;
		if (m_pOsd->CanHandleAreas(&area, 1) != oeOk) {
			delete m_pOsd;
			m_pOsd = nullptr;
			return;
		}
	}
	m_pOsd->SetAreas(&area, 1);
	m_pOsd->DrawRectangle(0, 0, box.Width() - 1, box.Height() - 1, clrTransparent);

	for (size_t i = 0; i < bitmaps.size(); i++) {
		const sSubtitleBitmap &bitmap = *bitmaps[i];
		const cRect &rect = rects[i];
		if (bitmap.rect.Width() <= 0 || bitmap.rect.Height() <= 0)
			continue;

		// the colors with the transparencies of the setup (the most transparent color counts as background)
		cBitmap scaled(rect.Width(), rect.Height(), 8);
		for (size_t c = 0; c < bitmap.palette.size() && c < 256; c++) {
			tColor color = bitmap.palette[c];
			int alpha = color >> 24;
			int transparency = alpha < 0xFF ? Setup.SubtitleBgTransparency : Setup.SubtitleFgTransparency;
			alpha = alpha * (10 - transparency) / 10;
			scaled.SetColor(c, static_cast<tColor>(alpha) << 24 | (color & 0x00FFFFFF));
		}

		// nearest neighbour scaling
		for (int y = 0; y < rect.Height(); y++) {
			const uint8_t *line = bitmap.pixels.data() + static_cast<size_t>(y * bitmap.rect.Height() / rect.Height()) * bitmap.rect.Width();
			for (int x = 0; x < rect.Width(); x++)
				scaled.SetIndex(x, y, line[x * bitmap.rect.Width() / rect.Width()]);
		}

		m_pOsd->DrawBitmap(rect.X() - box.X(), rect.Y() - box.Y(), scaled);
	}
	m_pOsd->Flush();
}

/**
 * Hide the shown subtitle
 */
void cSubtitles::Hide(void)
{
	delete m_pOsd;
	m_pOsd = nullptr;
	m_shownIds.clear();
}
