// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file playlist.h
 * Playlists of the Mediaplayer Header File
 *
 * @copyright 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_PLAYLIST_H
#define __DRMDEVICE_PLAYLIST_H

#include <string>
#include <vector>

/**
 * Playlist
 *
 * A m3u/m3u8 playlist lists one file or url per line. Lines starting with '#'
 * are comments or tags (e.g. \#EXTM3U or \#EXTINF), relative paths are
 * relative to the folder of the playlist.
 *
 * @ingroup mediaplayer
 */
class cPlaylist {
public:
	static bool IsPlaylist(const char *);
	static std::vector<std::string> List(const std::string &);
	static std::vector<std::string> Read(const std::string &);
	static bool Add(const std::string &, const std::vector<std::string> &);
	static bool Remove(const std::string &, size_t);
	static std::vector<std::string> ReadLines(const std::string &);

private:
	static bool IsEntry(const std::string &line) { return !line.empty() && line[0] != '#'; } ///< true, if the line is a file or url
};

/**
 * Folder, which the mediaplayer menu shows besides the video directory
 *
 * @ingroup mediaplayer
 */
struct sMediaFolder {
	std::string name;    ///< name in the menu
	std::string path;    ///< full path (without a trailing slash)
};

std::vector<sMediaFolder> ReadMediaFolders(const std::string &);

#endif
