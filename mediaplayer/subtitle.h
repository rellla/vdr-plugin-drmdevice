// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file subtitle.h
 * Subtitles of the Mediaplayer Header File
 *
 * @copyright 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_SUBTITLE_H
#define __DRMDEVICE_SUBTITLE_H

#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <vdr/osd.h>

class cFont;

std::vector<std::string> AssDialogueToLines(const char *);
std::vector<std::string> TextToLines(const char *);

/**
 * Bitmap of a subtitle (e.g. DVB, PGS or VobSub)
 *
 * @ingroup mediaplayer
 */
struct sSubtitleBitmap {
	cRect rect;                             ///< position on the canvas of the subtitles
	cSize canvas;                           ///< size of the canvas (usually the video size)
	std::vector<uint8_t> pixels;            ///< palette indices, rect.Width() per line
	std::vector<tColor> palette;            ///< colors of the indices
};

/**
 * Subtitles
 *
 * Shows the subtitles of the mediaplayer, text subtitles (e.g. SubRip, ASS or
 * mov_text) and bitmap subtitles (e.g. DVB, PGS or VobSub), on an OSD with
 * the subtitle level, so they are hidden by the menus like VDR's DVB
 * subtitles. The transparencies and the offset of VDR's subtitle setup are
 * used, the colors of VDR's setup for the text.
 *
 * The subtitles are added by the player thread with their presentation time
 * and shown by Process() at the presentation time of the played video.
 *
 * @ingroup mediaplayer
 */
class cSubtitles {
public:
	cSubtitles(void) = default;
	~cSubtitles(void);
	cSubtitles(const cSubtitles &) = delete;
	cSubtitles &operator=(const cSubtitles &) = delete;

	void Add(int64_t, int64_t, const std::vector<std::string> &, std::vector<sSubtitleBitmap> = {});
	void Clear(void);
	void Process(int64_t);

private:
	/** one subtitle */
	struct sSubtitle {
		uint64_t id;                        ///< number of the subtitle (tells a change of the shown ones)
		int64_t startPts;                   ///< start of the display (PES timebase)
		int64_t endPts;                     ///< end of the display (PES timebase)
		bool endUnknown;                    ///< true, if the end is unknown (ends with the next subtitle)
		std::vector<std::string> lines;     ///< text lines
		std::vector<sSubtitleBitmap> bitmaps; ///< bitmaps
	};

	static constexpr int64_t UNKNOWN_DURATION = 5 * 90000; ///< duration of a text subtitle without an end (PES timebase)
	static constexpr int64_t UNKNOWN_BITMAP_DURATION = 60 * 90000; ///< the same for a bitmap subtitle (an empty one ends it)

	std::mutex m_mutex;                     ///< protects the subtitles
	std::deque<sSubtitle> m_subtitles;      ///< subtitles, which are shown or will be shown (sorted by start)
	uint64_t m_nextId = 0;                  ///< number of the next subtitle
	cOsd *m_pOsd = nullptr;                 ///< subtitle osd (nullptr, if nothing is shown)
	std::unique_ptr<cFont> m_pFont;         ///< font of the subtitles
	int m_fontHeight = 0;                   ///< height of m_pFont
	std::vector<uint64_t> m_shownIds;       ///< the shown subtitles

	void Show(const std::vector<std::string> &);
	void ShowBitmaps(const std::vector<const sSubtitleBitmap *> &);
	void Hide(void);
};

#endif
