// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file pictureoverview.h
 * Picture Overview Header File
 *
 * @copyright 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_PICTUREOVERVIEW_H
#define __DRMDEVICE_PICTUREOVERVIEW_H

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <vdr/keys.h>
#include <vdr/osd.h>
#include <vdr/thread.h>

/**
 * Picture Overview
 *
 * Shows the pictures and videos of the playlist or a folder as thumbnails in
 * a grid, a video with its duration. A thread creates the thumbnails of the
 * shown page first, then the ones of the pages before and after it.
 *
 * @ingroup mediaplayer
 */
class cPictureOverview : public cThread {
public:
	static constexpr int KEEP_OPEN = -1;                ///< ProcessKey(): the overview stays open
	static constexpr int CLOSE = -2;                    ///< ProcessKey(): the overview closes without a selection

	cPictureOverview(const std::vector<std::string> &, int, const std::string &, bool = false);
	virtual ~cPictureOverview();

	bool Open(void);
	int ProcessKey(eKeys);

protected:
	void Action(void) override;

private:
	static constexpr int COLS = 4;                      ///< columns of the grid
	static constexpr int ROWS = 3;                      ///< rows of the grid
	static constexpr int PAGE = COLS * ROWS;            ///< pictures of a page
	static constexpr size_t ANIMATION_FRAMES = 8;       ///< frames of the selected video (with the thumbnail)

	void Select(int);
	void Draw(void);
	void DrawCell(int);
	void DrawBar(void);
	int NextThumbnail(bool);
	void Animate(void);
	bool CreateAnimationFrame(void);

	const std::vector<std::string> m_paths;             ///< the pictures
	const std::string m_rotationFile;                   ///< file with the rotations of the pictures
	const bool m_animate;                               ///< true, if the selected video shows several frames in turn
	std::atomic<int> m_current;                         ///< index of the selected picture
	std::atomic<int> m_page;                            ///< shown page
	cOsd *m_pOsd = nullptr;                             ///< the osd
	cPixmap *m_pPixmap = nullptr;                       ///< the pixmap of the osd
	int m_cellWidth = 0;                                ///< width of a cell of the grid
	int m_cellHeight = 0;                               ///< height of a cell of the grid
	int m_pad = 0;                                      ///< space around a thumbnail in a cell
	cSize m_thumbSize;                                  ///< max. size of a thumbnail
	std::mutex m_mutex;                                 ///< mutex to protect the thumbnails
	/** a created thumbnail */
	struct sThumb {
		std::unique_ptr<cImage> image;                  ///< the thumbnail (nullptr, if it failed)
		int duration;                                   ///< duration of a video in seconds (0: a picture)
	};
	std::map<int, sThumb> m_thumbs;                     ///< the created thumbnails by index
	std::atomic<bool> m_newThumbs = false;              ///< true, if a thumbnail was created since the last drawing
	cCondWait m_wakeup;                                 ///< wakes up the thread for another page
	int m_animIndex = -1;                               ///< index of the video of the frames
	std::vector<std::unique_ptr<cImage>> m_animFrames;  ///< frames of the selected video after its thumbnail
	int m_animPos = 0;                                  ///< shown frame (0: the thumbnail)
	cTimeMs m_animTimer;                                ///< time of the shown frame
};

#endif
