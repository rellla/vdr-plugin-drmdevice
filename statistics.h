// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file statistics.h
 * Statistics Header File
 *
 * @copyright 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_STATISTICS_H
#define __DRMDEVICE_STATISTICS_H

#include <atomic>
#include <functional>
#include <vector>

#include <vdr/osd.h>
#include <vdr/tools.h>

/**
 * Statistics
 * @defgroup statistics Statistics
 */

class cOutputDevice;

std::vector<std::function<cString(void)>> StatisticsTexts(cOutputDevice *);

/**
 * Statistics Overlay
 *
 * Shows the statistics over the picture, until it is switched off again (e.g.
 * with a key macro). The keys aren't taken, so the remote control works as
 * usual. An OSD (e.g. a menu or the channel info) hides it, it hides the
 * subtitles. It is drawn in VDR's main thread (see Update()).
 *
 * @ingroup statistics
 */
class cStatisticsOverlay {
public:
	cStatisticsOverlay(cOutputDevice *device) : m_pDevice(device) {}
	~cStatisticsOverlay() { Close(); }
	void Toggle(void) { m_shown = !m_shown; }    ///< switch the overlay on or off
	bool IsShown(void) { return m_shown; }       ///< true, if the overlay is switched on
	void Update(void);
	void Close(void) { DELETENULL(m_pOsd); }     ///< close the OSD (it opens again with the next Update(), if shown)

private:
	static constexpr int UPDATE_MS = 1000;                      ///< interval of the update of the texts
	static constexpr int BORDER = 10;                           ///< distance of the texts to the border of the overlay
	static constexpr uint OSD_LEVEL = OSD_LEVEL_SUBTITLES - 1;  ///< over the subtitles, below the other OSDs
	static constexpr tColor BACKGROUND = 0xC0000000;            ///< semi-transparent black

	cOutputDevice *m_pDevice;                                   ///< pointer to the device
	std::atomic<bool> m_shown = false;                          ///< the overlay is switched on
	cOsd *m_pOsd = nullptr;                                     ///< the OSD of the overlay (nullptr: not open)
	std::vector<std::function<cString(void)>> m_texts;          ///< create the texts of the lines
	cTimeMs m_timer;                                            ///< interval of the update
};

#endif
