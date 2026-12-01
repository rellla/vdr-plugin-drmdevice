// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file mediamenu.cpp
 * Sub Menus of the Mediaplayer
 *
 * @copyright 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include <cstdlib>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include <vdr/menuitems.h>
#include <vdr/plugin.h>
#include <vdr/skins.h>

#include "mediamenu.h"
#include "mediaplayer.h"
#include "playlist.h"

/**
 * Get the folder of the playlists of the menus
 *
 * @return         the plugin's config directory
 *
 * @ingroup menu
 */
static std::string PlaylistFolder(void)
{
	return cPlugin::ConfigDirectory(PLUGIN_NAME_I18N);
}

/**
 * Check, if a file is a part of a recording, which follows another part
 *
 * Only the first part of a recording is added to a playlist, it plays the
 * following parts, too.
 *
 * @param path     path of the file
 *
 * @return         true, if the previous part of the recording exists
 *
 * @ingroup menu
 */
static bool IsFollowingRecordingPart(const std::string &path)
{
	if (!IsRecordingPart(path.c_str()))
		return false;

	size_t slash = path.find_last_of('/');
	std::string file = path.substr(slash + 1);
	size_t digits = file.find('.');
	int number = atoi(file.c_str());

	std::string previous = path.substr(0, slash + 1) +
	                       *cString::sprintf("%0*d%s", static_cast<int>(digits), number - 1, file.substr(digits).c_str());

	return number > 1 && access(previous.c_str(), R_OK) == 0;
}

/**
 * Collect the media files of a folder and its sub folders
 *
 * The sub folders come first, the files are sorted by their names.
 *
 * @param folder   the folder
 * @param files    gets the media files (full paths)
 *
 * @ingroup menu
 */
static void CollectMediaFiles(const std::string &folder, std::vector<std::string> &files)
{
	struct dirent **entries;
	int n = scandir(folder.c_str(), &entries, nullptr, alphasort);
	if (n < 0)
		return;

	std::vector<std::string> mediaFiles;
	for (int i = 0; i < n; i++) {
		std::string path = folder + "/" + entries[i]->d_name;
		struct stat sb;

		if (entries[i]->d_name[0] != '.' && stat(path.c_str(), &sb) == 0) {
			if (S_ISDIR(sb.st_mode))
				CollectMediaFiles(path, files);
			else if (S_ISREG(sb.st_mode) && IsMediaFile(entries[i]->d_name) && !IsFollowingRecordingPart(path))
				mediaFiles.push_back(path);
		}
		free(entries[i]);
	}
	free(entries);

	files.insert(files.end(), mediaFiles.begin(), mediaFiles.end());
}

/**
 * Add a file or the media files of a folder to a playlist
 *
 * A new playlist is created. A message tells the result.
 *
 * @param playlist   name of the playlist (in the playlist folder)
 * @param path       the file or folder
 *
 * @return           false, if nothing was added
 *
 * @ingroup menu
 */
static bool AddToPlaylist(const std::string &playlist, const std::string &path)
{
	std::vector<std::string> files;
	struct stat sb;

	if (stat(path.c_str(), &sb) == 0 && S_ISDIR(sb.st_mode))
		CollectMediaFiles(path, files);
	else
		files.push_back(path);

	if (files.empty()) {
		Skins.Message(mtError, tr("No media files found!"));
		return false;
	}

	if (!cPlaylist::Add(PlaylistFolder() + "/" + playlist, files)) {
		Skins.Message(mtError, tr("Can't write the playlist!"));
		return false;
	}

	Skins.Message(mtInfo, cString::sprintf(tr("Added to the playlist %s"), playlist.c_str()));
	return true;
}

/*****************************************************************************
 * cMediaCommandMenu
 ****************************************************************************/

/**
 * Create the commands of a file or folder
 *
 * @param path       the file or folder
 */
cMediaCommandMenu::cMediaCommandMenu(const std::string &path)
	: cOsdMenu(trVDR("Commands")),
	  m_path(path)
{
	Add(new cOsdItem(hk(tr("Add to a playlist")), osUser1));
	Add(new cOsdItem(hk(tr("New playlist")), osUser2));
}

/**
 * Handle a key
 *
 * @param key        the key
 *
 * @return           the state of the menu (osMediaMenuDone: the files were added)
 */
eOSState cMediaCommandMenu::ProcessKey(eKeys key)
{
	eOSState state = cOsdMenu::ProcessKey(key);

	switch (state) {
		case osUser1:
			if (cPlaylist::List(PlaylistFolder()).empty()) {
				Skins.Message(mtError, tr("No playlists"));
				return osContinue;
			}
			return AddSubMenu(new cPlaylistSelectMenu(m_path));
		case osUser2:
			return AddSubMenu(new cPlaylistNameMenu(m_path));
		default:
			return state;
	}
}

/*****************************************************************************
 * cPlaylistSelectMenu
 ****************************************************************************/

/**
 * Create the selection of the playlists
 *
 * @param path       the file or folder, which is added
 */
cPlaylistSelectMenu::cPlaylistSelectMenu(const std::string &path)
	: cOsdMenu(tr("Add to a playlist")),
	  m_path(path)
{
	for (const std::string &name : cPlaylist::List(PlaylistFolder()))
		Add(new cOsdItem(name.c_str()));
}

/**
 * Handle a key: Ok adds the files to the selected playlist
 *
 * @param key        the key
 *
 * @return           the state of the menu (osMediaMenuDone: the files were added)
 */
eOSState cPlaylistSelectMenu::ProcessKey(eKeys key)
{
	eOSState state = cOsdMenu::ProcessKey(key);

	if (state == osUnknown && key == kOk) {
		cOsdItem *item = Get(Current());
		if (item && AddToPlaylist(item->Text(), m_path))
			return osMediaMenuDone;
		return osContinue;
	}

	return state;
}

/*****************************************************************************
 * cPlaylistNameMenu
 ****************************************************************************/

/**
 * Create the input of the name of a new playlist
 *
 * @param path       the file or folder, which is added
 */
cPlaylistNameMenu::cPlaylistNameMenu(const std::string &path)
	: cOsdMenu(tr("New playlist"), 12),
	  m_path(path)
{
	Add(new cMenuEditStrItem(trVDR("Name"), m_name, sizeof(m_name)));
}

/**
 * Handle a key: Ok creates the playlist with the files
 *
 * The extension .m3u is added to the name, if it has none.
 *
 * @param key        the key
 *
 * @return           the state of the menu (osMediaMenuDone: the playlist was created)
 */
eOSState cPlaylistNameMenu::ProcessKey(eKeys key)
{
	eOSState state = cOsdMenu::ProcessKey(key);

	if (state != osUnknown || key != kOk)
		return state;

	std::string name = stripspace(m_name);
	if (name.empty() || name.find('/') != std::string::npos) {
		Skins.Message(mtError, tr("Invalid name!"));
		return osContinue;
	}
	if (!cPlaylist::IsPlaylist(name.c_str()))
		name += ".m3u";

	if (access((PlaylistFolder() + "/" + name).c_str(), F_OK) == 0) {
		Skins.Message(mtError, tr("The playlist exists already!"));
		return osContinue;
	}

	return AddToPlaylist(name, m_path) ? osMediaMenuDone : osContinue;
}
