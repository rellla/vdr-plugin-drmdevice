// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file mediamenu.h
 * Sub Menus of the Mediaplayer Header File
 *
 * @copyright 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_MEDIAMENU_H
#define __DRMDEVICE_MEDIAMENU_H

#include <cstdint>
#include <ctime>
#include <map>
#include <string>
#include <vector>

#include <vdr/osdbase.h>

class cOutputDevice;

/**
 * State of a sub menu, which is done: all sub menus are closed
 *
 * @ingroup menu
 */
static constexpr eOSState osMediaMenuDone = osUser10;

/**
 * Entry of a folder
 *
 * @ingroup menu
 */
struct sFolderEntry {
	std::string name;                                   ///< file or folder name
	bool isFolder;                                      ///< true, if the entry is a folder
	time_t mtime;                                       ///< time of the last modification
};

/**
 * Progress of the Videos
 *
 * Reads the resume positions, the durations and the videos played to the end
 * once, e.g. for the items of a menu.
 *
 * @ingroup menu
 */
class cMediaProgress {
public:
	cMediaProgress(void);
	std::string Mark(const std::string &);
	int Percent(const std::string &);

private:
	std::map<std::string, int64_t> m_positions;         ///< resume positions in ms
	std::map<std::string, int64_t> m_durations;         ///< durations in ms
	std::map<std::string, int64_t> m_watched;           ///< videos played to the end
};

/**
 * Item of a file in the file menu, which shows more than the name
 *
 * @ingroup menu
 */
class cMediaFileItem : public cOsdItem {
public:
	cMediaFileItem(const std::string &name, const std::string &text) : cOsdItem(text.c_str()), m_name(name) {}
	const char *Name(void) const { return m_name.c_str(); } ///< the file name

private:
	std::string m_name;                                 ///< the file name
};

const char *ItemName(const cOsdItem *);
std::string MediaInfo(const std::string &);
std::vector<sFolderEntry> ReadFolderEntries(const std::string &, bool);
void CollectMediaFiles(const std::string &, std::vector<std::string> &);

/**
 * Started Videos
 *
 * Lists the videos with a resume position, the last played first. Ok continues
 * the replay, Red forgets all positions, Yellow forgets the position, Blue
 * shows the info.
 *
 * @ingroup menu
 */
class cMediaContinueMenu : public cOsdMenu {
public:
	explicit cMediaContinueMenu(cOutputDevice *);
	eOSState ProcessKey(eKeys) override;
	static std::vector<std::string> Videos(void);

private:
	cOutputDevice *m_pDevice;                           ///< the device, which plays the video
	std::vector<std::string> m_paths;                   ///< the videos

	void Set(void);
};

/**
 * Commands of a File
 *
 * Adds the file or the media files of the folder to a playlist or creates a
 * new playlist with them. A folder is also played with its sub folders.
 *
 * @ingroup menu
 */
class cMediaCommandMenu : public cOsdMenu {
public:
	cMediaCommandMenu(const std::string &, cOutputDevice *);
	eOSState ProcessKey(eKeys) override;

private:
	std::string m_path;                                 ///< the file or folder
	cOutputDevice *m_pDevice;                           ///< the device, which plays the folder
	eOSState PlayFolder(bool);
};

/**
 * Selection of a Playlist, which gets the files
 *
 * @ingroup menu
 */
class cPlaylistSelectMenu : public cOsdMenu {
public:
	explicit cPlaylistSelectMenu(const std::string &);
	eOSState ProcessKey(eKeys) override;

private:
	std::string m_path;                                 ///< the file or folder
};

/**
 * Name of a new Playlist with the files
 *
 * @ingroup menu
 */
class cPlaylistNameMenu : public cOsdMenu {
public:
	explicit cPlaylistNameMenu(const std::string &);
	eOSState ProcessKey(eKeys) override;

private:
	std::string m_path;                                 ///< the file or folder
	char m_name[64] = "";                               ///< name of the playlist
};

/**
 * Entries of a Playlist
 *
 * Plays the playlist from an entry, removes an entry or shows its info.
 *
 * @ingroup menu
 */
class cPlaylistEditMenu : public cOsdMenu {
public:
	cPlaylistEditMenu(const std::string &, cOutputDevice *);
	eOSState ProcessKey(eKeys) override;

private:
	void Build(int);

	std::string m_path;                                 ///< path of the playlist
	cOutputDevice *m_pDevice;                           ///< pointer to the device
	std::vector<std::string> m_entries;                 ///< the entries of the playlist
};

#endif
