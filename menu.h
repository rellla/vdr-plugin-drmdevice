// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file menu.h
 * Plugin Main Menu Header File
 *
 * @copyright 2020 zille.  All Rights Reserved.
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_MENU_H
#define __DRMDEVICE_MENU_H

#include <string>

#include <vdr/osdbase.h>
#include <vdr/tools.h>

#include "infomessage.h"

class cOutputDevice;
class cPlaylistEntry;

/**
 * Plugin Menus
 * @defgroup menu Menus
 */

/**
 * Hotkey States
 *
 * @ingroup menu
 */
typedef enum {
	Initial,       ///< no hotkey prefix pressed
	Blue,          ///< blue was pressed, a number selects a pip function
	Red,           ///< red was pressed, a number selects a device function (detach, attach, statistics)
	Green,         ///< green was pressed, a number selects a zoom function
	Yellow         ///< yellow was pressed, a number selects an audio function
} HotkeyState;

/**
 * Shown Menu
 *
 * @ingroup menu
 */
enum class ShownMenu {
	Select,        ///< selection of the mediaplayer or the functions (accepts the hotkeys)
	Mediaplayer,   ///< mediaplayer menu (accepts the hotkeys)
	Functions,     ///< functions of the plugin (accepts the hotkeys)
	Playlist,      ///< playlist of the running mediaplayer
	Playlists,     ///< selection of a playlist
	Files          ///< file menu
};

/**
 * Selection of the Zoom Level
 *
 * Lists no zoom and the zoom levels, which are enabled in the setup. Ok
 * selects a level and closes the menu.
 *
 * @ingroup menu
 */
class cZoomMenu : public cOsdMenu {
public:
	explicit cZoomMenu(cOutputDevice *);
	virtual eOSState ProcessKey(eKeys);

private:
	cOutputDevice *m_pDevice;                           ///< pointer to the device
};

/**
 * Hotkeys of the Key Macros
 *
 * The plugin's main menu action opens this object instead of the menu. So the
 * hotkeys of the key macros (a color key and a number, e.g. "@drmdevice Yellow 2")
 * don't show the menu. A message (e.g. the new zoom level) doesn't wait for a key
 * like a queued message: a key closes it and is handled as usual, so the next key
 * macro works with the first key press. Any other key opens the main menu.
 *
 * @ingroup menu
 */
class cDeviceHotkeys : public cOsdObject {
public:
	cDeviceHotkeys(cOutputDevice *device) : cOsdObject(true), m_pDevice(device) {}
	virtual eOSState ProcessKey(eKeys);

	static constexpr int HOTKEY_NONE = -1;              ///< the key isn't a hotkey
	static constexpr int HOTKEY_PREFIX = 0;             ///< a color key was pressed, a number follows
	static constexpr int HOTKEY_IGNORED = -2;           ///< the key is ignored (blue without pip)
	static int Code(HotkeyState &, eKeys, cOutputDevice *);
	static cString Execute(cOutputDevice *, int);

private:
	static constexpr int HOTKEY_TIMEOUT_MS = 2000;      ///< time for the number after a color key
	static constexpr int REPLAY_SPEED_STEP = 5;         ///< change of the replay tempo by a hotkey (%)

	cOutputDevice *m_pDevice;                           ///< pointer to the device
	HotkeyState m_hotkeyState = HotkeyState::Initial;   ///< current hotkey state
	cInfoMessage m_message;                             ///< message of a hotkey
	cTimeMs m_timer;                                    ///< time for the number of a hotkey
};

/**
 * Plugin Main Menu
 *
 * Main menu, which selects the mediaplayer or the functions (see MainMenuEntry),
 * the functions menu with the zoom, audio, statistics, detach and pip functions,
 * and the mediaplayer's file and playlist menus.
 *
 * @ingroup menu
 */
class cDeviceMenu : public cOsdMenu {
public:
	cDeviceMenu(const char *, cOutputDevice *, int = 0, int = 0, int = 0, int = 0, int = 0);
	virtual ~cDeviceMenu();
	static cDeviceMenu *pMenu;                          ///< the currently open menu (nullptr, if none)
	static cDeviceMenu *Menu() { return pMenu; }        ///< get the currently open menu

	static cOsdObject *MainMenuAction(cOutputDevice *);
	static void OpenMainMenu(void);

	// mediaplayer
	static void OpenMediaMenu(const char *);
	virtual eOSState ProcessKey(eKeys);

private:
	cOutputDevice *m_pDevice;                           ///< pointer to the device

	HotkeyState m_hotkeyState = HotkeyState::Initial;   ///< current hotkey state
	void HandleHotKey(int);
	cOsdItem *m_pZoomItem = nullptr;                    ///< main menu item, which selects the next zoom level
	cOsdItem *m_pZoomMenuItem = nullptr;                ///< main menu item, which opens the selection of the zoom level
	cOsdItem *m_pPassthroughItem = nullptr;             ///< main menu item, which toggles the passthrough
	cOsdItem *m_pStatisticsItem = nullptr;              ///< main menu item, which toggles the statistics overlay
	cOsdItem *m_pMediaplayerItem = nullptr;             ///< item, which selects the mediaplayer menu
	cOsdItem *m_pFunctionsItem = nullptr;               ///< item, which selects the functions menu
	static constexpr int MEDIAPLAYER_ITEM = 0;          ///< index of the item "Mediaplayer" in the selection
	static constexpr int FUNCTIONS_ITEM = 1;            ///< index of the item "Functions" in the selection

	void MainMenu(int = -1);
	void SelectMenu(int = -1);
	void FunctionsMenu(int = -1);
	bool HasSelectMenu(void);

	// mediaplayer
	static constexpr int FILES_ITEM = 0;                ///< index of the item "Files" in the mediaplayer menu
	static constexpr int PLAYLISTS_ITEM = 1;            ///< index of the item "Playlists" in the mediaplayer menu

	void PlayListMenu(void);
	void UpdatePlayListMenu(void);
	void MediaplayerMenu(int = -1);
	void MediaMenu(const std::string &);
	void SelectPlaylistMenu(int = 0);
	eOSState PlaylistsKey(eKeys, cOsdItem *, eOSState);
	void FindFileMenu(const std::string &);
	void ParentFolder(void);
	void PlayMedia(const char *, bool = false);
	void DeleteItem(const char *);
	std::string m_path;                                 ///< current directory of the file menu
	std::string m_lastItem;                             ///< last selected item (to select it again)
	ShownMenu m_shownMenu = ShownMenu::Select;          ///< the shown menu
	cPlaylistEntry *m_pShownEntry = nullptr;            ///< playlist entry, which is selected in the playlist menu
	static bool s_openMainMenu;                         ///< true, if the next menu shall be the main menu (not the hotkeys)
	static bool s_openMediaMenu;                        ///< true, if the next menu shall show the file of the stopped mediaplayer
	static std::string s_mediaSource;                   ///< file or playlist of the stopped mediaplayer
};

#endif
