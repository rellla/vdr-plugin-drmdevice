// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file mediaplayermenu.h
 * Mediaplayer Menu Header File
 *
 * @copyright 2020 zille.  All Rights Reserved.
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_MEDIAPLAYERMENU_H
#define __DRMDEVICE_MEDIAPLAYERMENU_H

#include <string>
#include <vector>

#include <vdr/osdbase.h>

#include "../menu.h"
#include "playlist.h"

class cOutputDevice;
class cPlaylistEntry;

/**
 * Shown mediaplayer menu
 *
 * @ingroup menu
 */
enum class ShownMediaMenu {
	Main,          ///< files and playlists (accepts the hotkeys)
	Playlist,      ///< playlist of the running mediaplayer
	Playlists,     ///< selection of a playlist
	Files          ///< file menu
};

/**
 * Mediaplayer Menu
 *
 * Menu with the files and the playlists, the file menu, the selection of a
 * playlist and the playlist of the running mediaplayer.
 *
 * @ingroup menu
 */
class cMediaplayerMenu : public cOsdMenu {
public:
	cMediaplayerMenu(cOutputDevice *, bool = true);
	virtual eOSState ProcessKey(eKeys);

	static bool OpensAtOnce(void);
	static void OpenMediaMenu(const char *);
	static void OpenPlaylist(void);

private:
	static constexpr int FILES_ITEM = 0;                ///< index of the item "Files"
	static constexpr int PLAYLISTS_ITEM = 1;            ///< index of the item "Playlists"
	static constexpr int FOLDERS_ITEM = 2;              ///< index of the item of the first folder of folders.conf

	cOutputDevice *m_pDevice;                           ///< pointer to the device
	HotkeyState m_hotkeyState = HotkeyState::Initial;   ///< current hotkey state
	std::string m_path;                                 ///< current directory of the file menu
	std::string m_lastItem;                             ///< last selected item (to select it again)
	std::vector<sMediaFolder> m_folders;                ///< folders of folders.conf
	std::string m_rootPath;                             ///< folder of the file menu, where Back returns to the menu with the files and the playlists
	int m_rootItem = FILES_ITEM;                        ///< item of the root folder in the menu with the files and the playlists
	ShownMediaMenu m_shownMenu = ShownMediaMenu::Main;  ///< the shown menu
	cPlaylistEntry *m_pShownEntry = nullptr;            ///< playlist entry, which is selected in the playlist menu
	static bool s_openMediaMenu;                        ///< true, if the next menu shall show the file of the stopped mediaplayer
	static std::string s_mediaSource;                   ///< file or playlist of the stopped mediaplayer
	static bool s_openPlaylist;                         ///< true, if the next menu shows the playlist for the key 0 of the replay
	bool m_backToReplay = false;                        ///< true, if Back returns to the replay (playlist opened with 0)

	void MainMenu(int = -1);
	void MediaMenu(const std::string &);
	void PlayListMenu(void);
	void UpdatePlayListMenu(void);
	void SelectPlaylistMenu(int = 0);
	eOSState PlaylistsKey(eKeys, cOsdItem *, eOSState);
	void FindFileMenu(const std::string &);
	void ParentFolder(void);
	void SetRoot(const std::string &);
	void PlayMedia(const char *, bool = false);
	void DeleteItem(const char *);
};

#endif
