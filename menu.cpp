// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file menu.cpp
 * Plugin Main Menu
 *
 * @copyright 2020 zille.  All Rights Reserved.
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <ftw.h>
#include <string>
#include <unistd.h>
#include <vector>

#include <vdr/interface.h>
#include <vdr/menu.h>
#include <vdr/osdbase.h>
#include <vdr/plugin.h>
#include <vdr/recording.h>
#include <vdr/remote.h>
#include <vdr/skins.h>
#include <vdr/videodir.h>

#include "device.h"
#include "logger.h"
#include "mediamenu.h"
#include "mediaplayer.h"
#include "menu.h"
#include "playlist.h"

bool cDeviceMenu::s_openMediaMenu = false;               ///< open the file menu of the stopped mediaplayer
bool cDeviceMenu::s_openMainMenu = false;                ///< open the main menu instead of the hotkeys
std::string cDeviceMenu::s_mediaSource;                  ///< file or playlist of the stopped mediaplayer

/**
 * Build main or playlist menu
 *
 * @param title     title of the menu
 * @param device    the device
 * @param c0        width of the 1st column
 * @param c1        width of the 2nd column
 * @param c2        width of the 3rd column
 * @param c3        width of the 4th column
 * @param c4        width of the 5th column
 */
cDeviceMenu::cDeviceMenu(const char *title, cOutputDevice *device,
                         int c0, int c1, int c2, int c3, int c4)
	: cOsdMenu(title, c0, c1, c2, c3, c4),
	  m_pDevice(device)
{
	pMenu = this;

	if (cDrmDeviceControl::Control() && cDrmDeviceControl::Control()->Player()->GetFirstPlaylistEntry()) {
		LOGDEBUG2(L_MEDIA, "mediaplayer: %s: pointer to cDrmDeviceControl exist.", __FUNCTION__);
		PlayListMenu();		// Test if PL!!!
	} else if (s_openMediaMenu) {
		s_openMediaMenu = false;
		MediaMenu(s_mediaSource);
	} else {
		MainMenu();
	}
}

cDeviceMenu::~cDeviceMenu()
{
	pMenu = NULL;
}

/**
 * Create a seperator item
 *
 * @param label       text inside separator
 *
 * @return            the item, which can't be selected
 *
 * @ingroup menu
 */
static inline cOsdItem *SeparatorName(const char *label)
{
	return new cOsdItem(cString::sprintf("%s:", label), osUnknown, false);
}

/**
 * Create an empty seperator item
 *
 * @return the item, which can't be selected
 *
 * @ingroup menu
 */
static inline cOsdItem *SeparatorSpace(void)
{
	return new cOsdItem(" ", osUnknown, false);
}

/**
 * Open the plugin menu with the file of the stopped mediaplayer
 *
 * Used by the mediaplayer's Back key, which stops the replay and returns
 * to the mediaplayer's file or playlist menu (like VDR's replay returns to the
 * recordings menu).
 *
 * @param source     played file or playlist
 */
void cDeviceMenu::OpenMediaMenu(const char *source)
{
	s_mediaSource = source ? source : "";
	s_openMediaMenu = true;
	cRemote::CallPlugin(PLUGIN_NAME_I18N);
}

/**
 * Open the main menu (instead of the hotkeys, see cDeviceHotkeys)
 */
void cDeviceMenu::OpenMainMenu(void)
{
	s_openMainMenu = true;
	cRemote::CallPlugin(PLUGIN_NAME_I18N);
}

/*****************************************************************************
 * cZoomMenu
 ****************************************************************************/

/**
 * Create the selection of the zoom level with the active level selected
 *
 * @param device     the device
 */
cZoomMenu::cZoomMenu(cOutputDevice *device)
	: cOsdMenu(tr("Zoom")),
	  m_pDevice(device)
{
	for (int level = 0; level <= cDeviceConfig::ZOOM_LEVELS; level++) {
		if (level == 0 || m_pDevice->Config()->ConfigZoomLevel[level - 1])
			Add(new cOsdItem(m_pDevice->ZoomLevelString(level), osUnknown, true), level == m_pDevice->GetZoomLevel());
	}
}

/**
 * Handle a key: Ok selects the zoom level
 *
 * @param key        the key
 *
 * @return           the state of the menu (osEnd: the level was selected)
 */
eOSState cZoomMenu::ProcessKey(eKeys key)
{
	eOSState state = cOsdMenu::ProcessKey(key);

	if (state == osUnknown && key == kOk) {
		// the items are "Zoom off" and the enabled levels in their order
		int index = Current();
		for (int level = 0; level <= cDeviceConfig::ZOOM_LEVELS; level++) {
			if ((level == 0 || m_pDevice->Config()->ConfigZoomLevel[level - 1]) && index-- == 0) {
				m_pDevice->SetZoomLevel(level);
				Skins.QueueMessage(mtInfo, m_pDevice->ZoomLevelString());
				return osEnd;
			}
		}
	}

	return state;
}

/**
 * Get the object, which the plugin's main menu action opens
 *
 * The hotkeys of the key macros (e.g. "@drmdevice Yellow 2") are handled
 * without the menu (see cDeviceHotkeys), which opens the menu for other keys.
 * The mediaplayer's menus open at once.
 *
 * @param device     the device
 *
 * @return           the menu or the object, which handles the hotkeys
 */
cOsdObject *cDeviceMenu::MainMenuAction(cOutputDevice *device)
{
	bool playlist = cDrmDeviceControl::Control() && cDrmDeviceControl::Control()->Player()->GetFirstPlaylistEntry();
	if (s_openMainMenu || s_openMediaMenu || playlist) {
		s_openMainMenu = false;
		return new cDeviceMenu("DRMDevice", device);
	}

	return new cDeviceHotkeys(device);
}

/**
 * Create the file menu with the given file selected
 *
 * A playlist of the plugin's config directory selects it in the menu of the
 * playlists. Falls back to the mediaplayer menu, if the file isn't a local file
 * (e.g. an url).
 *
 * @param source     file or playlist
 */
void cDeviceMenu::MediaMenu(const std::string &source)
{
	size_t slash = source.find_last_of('/');
	SetTitle(tr("Mediaplayer"));
	if (source.empty() || source[0] != '/' || slash == std::string::npos) {
		MediaplayerMenu();
		return;
	}

	m_lastItem = source.substr(slash + 1);
	m_path = source.substr(0, slash);

	if (m_path == cPlugin::ConfigDirectory(PLUGIN_NAME_I18N)) {
		std::vector<std::string> playlists = cPlaylist::List(m_path);
		auto it = std::find(playlists.begin(), playlists.end(), m_lastItem);
		if (it != playlists.end()) {
			SelectPlaylistMenu(it - playlists.begin());
			return;
		}
	}

	FindFileMenu(m_path);
}

/**
 * Create the menu, which the main menu entry opens (see MainMenuEntry)
 *
 * @param current    index of the selected item (-1: keep the selection)
 */
void cDeviceMenu::MainMenu(int current)
{
	switch (m_pDevice->Config()->ConfigMainMenuEntry) {
		case MAIN_MENU_MEDIAPLAYER:
			MediaplayerMenu(current);
			break;
		case MAIN_MENU_FUNCTIONS:
			FunctionsMenu(current);
			break;
		default:
			SelectMenu(current);
			break;
	}
}

/**
 * Check, if the mediaplayer and the functions menu are selected by a menu
 *
 * @return true, if Back returns from them to the selection
 */
bool cDeviceMenu::HasSelectMenu(void)
{
	int entry = m_pDevice->Config()->ConfigMainMenuEntry;

	return entry != MAIN_MENU_MEDIAPLAYER && entry != MAIN_MENU_FUNCTIONS;
}

/**
 * Create the selection of the mediaplayer or the functions menu
 *
 * @param current    index of the selected item (-1: keep the selection)
 */
void cDeviceMenu::SelectMenu(int current)
{
	m_shownMenu = ShownMenu::Select;

	if (current < 0)
		current = Current();
	Clear();
	SetTitle(tr("DRMDevice"));
	SetHelp(nullptr);

	Add(m_pMediaplayerItem = new cOsdItem(hk(tr("Mediaplayer"))));    // MEDIAPLAYER_ITEM
	Add(m_pFunctionsItem = new cOsdItem(hk(tr("Functions"))));         // FUNCTIONS_ITEM

	SetCurrent(Get(current));
	Display();
}

/**
 * Create the mediaplayer menu
 *
 * @param current    index of the selected item (-1: keep the selection)
 */
void cDeviceMenu::MediaplayerMenu(int current)
{
	m_shownMenu = ShownMenu::Mediaplayer;

	if (current < 0)
		current = Current();
	Clear();
	SetTitle(tr("Mediaplayer"));
	SetHelp(nullptr);

	Add(new cOsdItem(hk(tr(" Files")), osUser8));      // FILES_ITEM
	Add(new cOsdItem(hk(tr(" Playlists")), osUser9));  // PLAYLISTS_ITEM

	SetCurrent(Get(current));
	Display();
}

/**
 * Create the functions menu
 *
 * @param current    index of the selected item (-1: keep the selection)
 */
void cDeviceMenu::FunctionsMenu(int current)
{
	m_shownMenu = ShownMenu::Functions;

	if (current < 0)
		current = Current();       // get current menu item index
	Clear();                           // clear the menu
	SetTitle(tr("DRMDevice"));
	SetHelp(nullptr);

	// zoom
	Add(SeparatorName("Zoom"));
	Add(m_pZoomItem = new cOsdItem(hk(tr(" Next zoom level"))));
	Add(m_pZoomMenuItem = new cOsdItem(hk(tr(" Select zoom level"))));

	Add(SeparatorSpace());

	// audio
	Add(SeparatorName("Audio"));
	Add(m_pPassthroughItem = new cOsdItem(hk(m_pDevice->IsPassthroughOn() ? tr(" Switch passthrough off") : tr(" Switch passthrough on"))));

	Add(SeparatorSpace());

	// statistics
	Add(SeparatorName("Statistics"));
	Add(m_pStatisticsItem = new cOsdItem(hk(m_pDevice->IsStatisticsShown() ? tr(" Hide the statistics") : tr(" Show the statistics over the picture"))));

	Add(SeparatorSpace());

	// detach
	Add(SeparatorName("Detach"));
	Add(new cOsdItem(hk(tr(" Detach device")), osUser7));

	// pip
	if (m_pDevice->UsePip()) {
		Add(SeparatorSpace());

		Add(SeparatorName("PIP"));
		Add(new cOsdItem(hk(tr(" Toggle")), osUser1));
		Add(new cOsdItem(hk(tr(" Channel +")), osUser2));
		Add(new cOsdItem(hk(tr(" Channel -")), osUser3));
		Add(new cOsdItem(hk(tr(" Swap channels")), osUser4));
		Add(new cOsdItem(hk(tr(" Swap position")), osUser5));
		Add(new cOsdItem(hk(tr(" Switch to pip channel")), osUser6));
	}

	SetCurrent(Get(current));          // restore selected menu entry
	Display();
}

/**
 * Hotkeys
 *
 * @ingroup menu
 */
enum Hotkeys {
	PIPKEYBASE = 100,
	PIPTOGGLEONOFF,
	PIPCHANNELUP,
	PIPCHANNELDOWN,
	PIPCHANNELSWAP,
	PIPPOSITIONSWAP,
	PIPCHANNELSWITCHBACK,
	DETACHKEYBASE = 110,
	DETACHDEVICE,
	ATTACHDEVICE,
	STATISTICSTOGGLE,
	ZOOMKEYBASE = 120,
	ZOOMNEXT,
	ZOOMOFF,
	AUDIOKEYBASE = 130,
	PASSTHROUGHTOGGLE,
	REPLAYSPEEDUP,
	REPLAYSPEEDDOWN
};

/**
 * Get the hotkey code of a key
 *
 * A hotkey is a color key followed by a number. The color is stored in the
 * state, until the number follows.
 *
 * @param state     hotkey state (the pressed color key)
 * @param key       key event
 * @param device    the device (blue only selects pip functions, if pip is used)
 *
 * @return the hotkey code (see enum Hotkeys), HOTKEY_PREFIX (a color key was
 *         stored), HOTKEY_IGNORED (blue without pip) or HOTKEY_NONE
 */
int cDeviceHotkeys::Code(HotkeyState &state, eKeys key, cOutputDevice *device)
{
	HotkeyState prefix = state;
	state = HotkeyState::Initial;

	switch (prefix) {
		case HotkeyState::Initial:
			if (key == kBlue) {
				if (!device->UsePip())
					return HOTKEY_IGNORED;
				state = HotkeyState::Blue;
				return HOTKEY_PREFIX;
			}
			if (key == kRed)
				state = HotkeyState::Red;
			else if (key == kGreen)
				state = HotkeyState::Green;
			else if (key == kYellow)
				state = HotkeyState::Yellow;
			return state == HotkeyState::Initial ? HOTKEY_NONE : HOTKEY_PREFIX;
		case HotkeyState::Blue:
			if (k0 <= key && key <= k9)
				return static_cast<int>(PIPKEYBASE) + static_cast<int>(key) - static_cast<int>(k0);
			break;
		case HotkeyState::Red:
			if (k0 <= key && key <= k9)
				return static_cast<int>(DETACHKEYBASE) + static_cast<int>(key) - static_cast<int>(k0);
			break;
		case HotkeyState::Green:
			if (k0 <= key && key <= k9)
				return static_cast<int>(ZOOMKEYBASE) + static_cast<int>(key) - static_cast<int>(k0);
			break;
		case HotkeyState::Yellow:
			if (k0 <= key && key <= k9)
				return static_cast<int>(AUDIOKEYBASE) + static_cast<int>(key) - static_cast<int>(k0);
			break;
	}

	return HOTKEY_NONE;
}

/**
 * Execute a hotkey
 *
 * @param device    the device
 * @param code      hotkey code (see enum Hotkeys)
 *
 * @return the message, which shows the result (empty: no message)
 */
cString cDeviceHotkeys::Execute(cOutputDevice *device, int code)
{
	switch (code) {
		// pip
		case PIPTOGGLEONOFF:
			device->PipToggle();
			break;
		case PIPCHANNELUP:
			device->PipChannelChange(1);
			break;
		case PIPCHANNELDOWN:
			device->PipChannelChange(-1);
			break;
		case PIPCHANNELSWAP:
			device->PipChannelSwap(false);
			break;
		case PIPPOSITIONSWAP:
			device->PipSwapPosition();
			break;
		case PIPCHANNELSWITCHBACK:
			device->PipChannelSwap(true);
			break;
		// detach/ attach
		case DETACHDEVICE:
			device->Detach();
			break;
		case ATTACHDEVICE:
			device->Attach();
			break;
		case STATISTICSTOGGLE:
			device->ToggleStatistics();
			break;
		// zoom
		case ZOOMNEXT:
			device->NextZoomLevel();
			return device->ZoomLevelString();
		case ZOOMOFF:
			device->SetZoomLevel(0);
			return device->ZoomLevelString();
		// audio
		case PASSTHROUGHTOGGLE:
			device->TogglePassthrough();
			return device->PassthroughString();
		case REPLAYSPEEDUP:
		case REPLAYSPEEDDOWN:
			// not stored
			device->SetReplaySpeed(device->GetReplaySpeed() + (code == REPLAYSPEEDUP ? REPLAY_SPEED_STEP : -REPLAY_SPEED_STEP));
			return cString::sprintf(tr("Replay speed: %d%%"), device->GetReplaySpeed());
		default:
			break;
	}

	return cString();
}

/**
 * Handle key event
 *
 * @param key       key event
 *
 * @return          the state of the OSD object
 */
eOSState cDeviceHotkeys::ProcessKey(eKeys key)
{
	// the message closes after its time, a key closes it and is handled as usual
	if (m_message.IsShown()) {
		if (key == kNone)
			return m_message.TimedOut() ? osEnd : osContinue;

		cRemote::Put(key, true);
		return osEnd;
	}

	if (key == kNone) {
		// the keys of a key macro follow
		if (m_hotkeyState == HotkeyState::Initial && cRemote::HasKeys())
			return osContinue;
		if (m_hotkeyState != HotkeyState::Initial)
			return m_timer.TimedOut() ? osEnd : osContinue;   // waits for the number
	}

	int code = Code(m_hotkeyState, key, m_pDevice);
	if (code == HOTKEY_PREFIX) {
		m_timer.Set(HOTKEY_TIMEOUT_MS);
		return osContinue;
	}
	if (code == HOTKEY_IGNORED)
		return osEnd;

	if (code == HOTKEY_NONE) {
		// no hotkey: the main menu opens (e.g. from VDR's main menu)
		cDeviceMenu::OpenMainMenu();
		return osEnd;
	}

	cString message = Execute(m_pDevice, code);
	if (isempty(*message))
		return osEnd;

	m_message.Show(message);
	return osContinue;
}

/**
 * Execute a hotkey of the menu and show its message
 *
 * The menu closes, so the message is queued.
 *
 * @param code       hotkey code to handle (see enum Hotkeys)
 */
void cDeviceMenu::HandleHotKey(int code)
{
	cString message = cDeviceHotkeys::Execute(m_pDevice, code);
	if (!isempty(*message))
		Skins.QueueMessage(mtInfo, message);
}

/**
 * Handle key event
 *
 * @param key       key event
 *
 * @return          the state of the menu
 */
eOSState cDeviceMenu::ProcessKey(eKeys key)
{
	eOSState state;
	cOsdItem *item;

	// the sub menus of the mediaplayer
	if (HasSubMenu()) {
		state = cOsdMenu::ProcessKey(key);
		if (state == osMediaMenuDone) {
			CloseSubMenu();
			return osContinue;
		}
		return state;
	}

	if (key == kNone)
		UpdatePlayListMenu();

	// the color keys have other functions in the file and playlist menus
	bool hotkeys = m_shownMenu == ShownMenu::Select || m_shownMenu == ShownMenu::Mediaplayer || m_shownMenu == ShownMenu::Functions;
	if (hotkeys || m_hotkeyState != HotkeyState::Initial) {
		int code = cDeviceHotkeys::Code(m_hotkeyState, key, m_pDevice);
		if (code == cDeviceHotkeys::HOTKEY_PREFIX)
			return osContinue;
		if (code == cDeviceHotkeys::HOTKEY_IGNORED)
			return osEnd;
		if (code != cDeviceHotkeys::HOTKEY_NONE) {
			HandleHotKey(code);
			return osEnd;
		}
	}

	item = (cOsdItem *) Get(Current());

	// selection of the mediaplayer or the functions
	if (key == kOk && m_shownMenu == ShownMenu::Select && item) {
		if (item == m_pMediaplayerItem)
			MediaplayerMenu(0);
		else if (item == m_pFunctionsItem)
			FunctionsMenu(0);
		return osContinue;
	}
	if (key == kBack && HasSelectMenu() && m_shownMenu == ShownMenu::Mediaplayer) {
		SelectMenu(MEDIAPLAYER_ITEM);
		return osContinue;
	}
	if (key == kBack && HasSelectMenu() && m_shownMenu == ShownMenu::Functions) {
		SelectMenu(FUNCTIONS_ITEM);
		return osContinue;
	}

	// zoom
	if (key == kOk && m_shownMenu == ShownMenu::Functions && item && item == m_pZoomItem) {
		HandleHotKey(ZOOMNEXT);
		return osEnd;
	}
	if (key == kOk && m_shownMenu == ShownMenu::Functions && item && item == m_pZoomMenuItem)
		return AddSubMenu(new cZoomMenu(m_pDevice));

	// audio
	if (key == kOk && m_shownMenu == ShownMenu::Functions && item && item == m_pPassthroughItem) {
		HandleHotKey(PASSTHROUGHTOGGLE);
		return osEnd;
	}

	// statistics
	if (key == kOk && m_shownMenu == ShownMenu::Functions && item && item == m_pStatisticsItem) {
		HandleHotKey(STATISTICSTOGGLE);
		return osEnd;
	}

	// Back returns to the parent folder and to the mediaplayer menu (like VDR's recordings menu)
	if (key == kBack && m_shownMenu == ShownMenu::Files) {
		if (m_path.size() > strlen(cVideoDirectory::Name()))
			ParentFolder();
		else
			MediaplayerMenu(FILES_ITEM);
		return osContinue;
	}
	if (key == kBack && m_shownMenu == ShownMenu::Playlists) {
		MediaplayerMenu(PLAYLISTS_ITEM);
		return osContinue;
	}

	state = cOsdMenu::ProcessKey(key);

	switch (state) {
		// pip
		case osUser1:                   // toggle pip
			m_pDevice->PipToggle();
			return osEnd;
		case osUser2:                   // pip channel +
			m_pDevice->PipChannelChange(1);
			return osEnd;
		case osUser3:                   // pip channel -
			m_pDevice->PipChannelChange(-1);
			return osEnd;
		case osUser4:                   // pip channel swap
			m_pDevice->PipChannelSwap(false);
			return osEnd;
		case osUser5:                   // pip position swap
			m_pDevice->PipSwapPosition();
			return osEnd;
		case osUser6:                   // pip switch main stream back to pip stream and close pip
			m_pDevice->PipChannelSwap(true);
			return osEnd;

		// detach
		case osUser7:                   // detach device
			m_pDevice->Detach();
			return osEnd;

		// mediaplayer
		case osUser8:                   // files
			m_path = cVideoDirectory::Name();
			FindFileMenu(m_path);
			return osContinue;
		case osUser9:                   // playlists
			m_path = cPlugin::ConfigDirectory(PLUGIN_NAME_I18N);
			SelectPlaylistMenu();
			return osContinue;
		default:
			break;
	}

	if (m_shownMenu == ShownMenu::Playlists)
		return PlaylistsKey(key, item, state);

	switch (key) {
		case kOk:
			if (!item)                      // empty menu
				break;
			if (strcasestr(item->Text(), "[..]")) {
				ParentFolder();
				break;
			}
			if (cDrmDeviceControl::Control() && cDrmDeviceControl::Control()->Player()->GetCurrentPlaylistEntry()) {
				cDrmDeviceControl::Control()->Player()->SetEntry(Current());
//				PlayListMenu();
				break;
			}
			if (IsMediaFile(item->Text())) {
				PlayMedia(item->Text());
				return osEnd;
			} else {
				std::string newPath = m_path + "/" + item->Text();
				struct stat sb;
				if (stat(newPath.c_str(), &sb) == 0 && S_ISDIR(sb.st_mode)) {
					m_path = newPath;
					FindFileMenu(newPath);
				}
			}
			break;
		case kRed:
			if (cDrmDeviceControl::Control() && cDrmDeviceControl::Control()->Player()->GetCurrentPlaylistEntry()) {
				cDrmDeviceControl::Control()->Player()->ToggleRandomPlay();
				PlayListMenu();
				break;
			}
			if (m_shownMenu == ShownMenu::Files && item && strcmp(item->Text(), "[..]"))
				return AddSubMenu(new cMediaCommandMenu(m_path + "/" + item->Text()));
			break;
		case kGreen:
			if (m_shownMenu == ShownMenu::Files) {
				if (item && IsMediaFile(item->Text())) {
					PlayMedia(item->Text(), true);
					return osEnd;
				}
				break;
			}
			if (cDrmDeviceControl::Control())
				cDrmDeviceControl::Control()->Player()->SkipSeconds(-60);
			break;
		case kYellow:
			if (m_shownMenu == ShownMenu::Files) {
				if (item)
					DeleteItem(item->Text());
				return osContinue;
			}
			if (cDrmDeviceControl::Control())
				cDrmDeviceControl::Control()->Player()->SkipSeconds(60);
			break;
		case kBlue:
			if (m_shownMenu == ShownMenu::Files) {
				if (item && strcmp(item->Text(), "[..]"))
					return AddSubMenu(new cMenuText(trVDR("Button$Info"), MediaInfo(m_path + "/" + item->Text()).c_str()));
				return osContinue;
			}
			state = osStopReplay;
			break;
		case kPlay:
			if (item && IsMediaFile(item->Text())) {
				PlayMedia(item->Text());
				return osEnd;
			}
			break;
		case kNext:
			if (cDrmDeviceControl::Control())
				cDrmDeviceControl::Control()->Player()->NextEntry();
			break;
		default:
			break;
	}

	return state;
}

/*****************************************************************************
 * Mediaplayer sub menus
 ****************************************************************************/

/**
 * Update the playlist menu, if the mediaplayer plays another title
 *
 * The player thread must not access the menu, so the menu checks for a new title
 * itself. If the player ended, the mediaplayer menu is shown.
 */
void cDeviceMenu::UpdatePlayListMenu(void)
{
	if (m_shownMenu != ShownMenu::Playlist)
		return;

	cDrmDeviceControl *control = cDrmDeviceControl::Control();
	if (!control || !control->Player()->GetFirstPlaylistEntry()) {
		MediaplayerMenu();
		return;
	}

	if (control->Player()->GetCurrentPlaylistEntry() != m_pShownEntry)
		PlayListMenu();
}

/**
 * Create mediaplayer playlist menu
 */
void cDeviceMenu::PlayListMenu(void)
{
	cPlaylistEntry *entry = cDrmDeviceControl::Control()->Player()->GetFirstPlaylistEntry();
	m_pShownEntry = cDrmDeviceControl::Control()->Player()->GetCurrentPlaylistEntry();
	m_shownMenu = ShownMenu::Playlist;
	Clear();
	SetTitle(tr("Mediaplayer"));
	while (entry) {
		std::string p_string = entry->OsdItemString();
		Add(new cOsdItem(p_string.c_str()), entry == m_pShownEntry);

		if (!entry->GetNextEntry())
			break;

		entry = entry->GetNextEntry();
	}
	SetHelp(cDrmDeviceControl::Control()->Player()->IsRandomPlayActive() ? "Random Play" : " No Random Play",
		"Jump -1 min", "Jump +1 min", "End player");
	Display();
}

/**
 * Create the menu of the playlists
 *
 * @param current    index of the selected playlist
 */
void cDeviceMenu::SelectPlaylistMenu(int current)
{
	m_shownMenu = ShownMenu::Playlists;
	Clear();
	for (const std::string &name : cPlaylist::List(m_path))
		Add(new cOsdItem(name.c_str()));

	SetCurrent(Get(std::min(current, Count() - 1)));
	SetHelp(trVDR("Button$Edit"), trVDR("Button$Play"), trVDR("Button$Delete"), trVDR("Button$Info"));
	Display();
}

/**
 * Handle a key of the menu of the playlists
 *
 * Ok and Green play the playlist, Red shows its entries to edit it, Yellow
 * deletes it and Blue shows its info.
 *
 * @param key        the key
 * @param item       the selected item (nullptr, if there are no playlists)
 * @param state      the state of cOsdMenu::ProcessKey()
 *
 * @return           the state of the menu
 */
eOSState cDeviceMenu::PlaylistsKey(eKeys key, cOsdItem *item, eOSState state)
{
	if (state != osUnknown || !item)
		return state;

	std::string path = m_path + "/" + item->Text();

	switch (key) {
		case kOk:
		case kGreen:
			PlayMedia(item->Text());
			return osEnd;
		case kRed:
			return AddSubMenu(new cPlaylistEditMenu(path, m_pDevice));
		case kYellow:
			if (Interface->Confirm(tr("Delete playlist?"))) {
				if (unlink(path.c_str()) < 0)
					Skins.Message(mtError, tr("Error while deleting!"));
				SelectPlaylistMenu(Current());
			}
			return osContinue;
		case kBlue:
			return AddSubMenu(new cMenuText(trVDR("Button$Info"), MediaInfo(path).c_str()));
		default:
			return state;
	}
}

/**
 * Show the parent folder in the file menu with the current folder selected
 */
void cDeviceMenu::ParentFolder(void)
{
	size_t slash = m_path.find_last_of('/');
	if (slash == std::string::npos)
		return;

	m_lastItem = m_path.substr(slash + 1);
	m_path.resize(slash);
	FindFileMenu(m_path);
}

/**
 * Create mediaplayer sub menu to find a file
 *
 * @param searchPath     the shown folder
 */
void cDeviceMenu::FindFileMenu(const std::string &searchPath)
{
	struct dirent **dirList;
	int n, i;
	const char * sp;

	if (!searchPath.size())
		sp = "/";
	else
		sp = searchPath.c_str();

	m_shownMenu = ShownMenu::Files;
	Clear();
	if (searchPath.size())
		Add(new cOsdItem("[..]"));

	if ((n = scandir(sp, &dirList, NULL, alphasort)) == -1) {
		LOGERROR("mediaplayer: %s: scanning directory %s failed (%d): %m", __FUNCTION__, sp, errno);
	} else {
		struct stat fileAttributs;
		for (i = 0; i < n; i++) {
			std::string str = searchPath + "/" + dirList[i]->d_name;
			if (stat(str.c_str(), &fileAttributs) == -1) {
				LOGERROR("mediaplayer: %s: stat on %s failed (%d): %m", __FUNCTION__, str.c_str(), errno);
			} else {
				if (S_ISDIR(fileAttributs.st_mode) && dirList[i]->d_name[0] != '.') {
					Add(new cOsdItem(dirList[i]->d_name),
						!m_lastItem.compare(0, m_lastItem.length(), dirList[i]->d_name));
				}
			}
		}
		for (i = 0; i < n; i++) {
			std::string str = searchPath + "/" + dirList[i]->d_name;
			if (stat(str.c_str(), &fileAttributs) == -1) {
				LOGERROR("mediaplayer: %s: stat on %s failed (%d): %m", __FUNCTION__, str.c_str(), errno);
			} else {
				if (S_ISREG(fileAttributs.st_mode) && dirList[i]->d_name[0] != '.')
					Add(new cOsdItem(dirList[i]->d_name), m_lastItem == dirList[i]->d_name);
			}
		}
		for (i = 0; i < n; i++)
			free(dirList[i]);
		free(dirList);
	}

	SetHelp(trVDR("Button$Commands"), trVDR("Button$Rewind"), trVDR("Button$Delete"), trVDR("Button$Info"));
	Display();
}

/**
 * Play media file
 *
 * @param name        file name
 * @param fromStart   true: play the file from the start, false: continue at the stored position
 */
void cDeviceMenu::PlayMedia(const char *name, bool fromStart)
{
	std::string aim = m_path + "/" + name;
	if (!cDrmDeviceControl::Control()) {
		cControl::Launch(new cDrmDeviceControl(aim.c_str(), m_pDevice, fromStart));
	} else {
		LOGERROR("mediaplayer: %s: can't start %s", __FUNCTION__, aim.c_str());
	}
}

/**
 * Number of entries, which couldn't be deleted (see RemoveEntry())
 *
 * @ingroup menu
 */
static int s_deleteErrors = 0;

/**
 * Delete an entry of a folder, which is deleted (callback of nftw())
 *
 * @param path       path of the entry
 * @param sb         unused
 * @param type       type of the entry (FTW_DP for a folder, after its entries)
 * @param ftwbuf     unused
 * @return           0 to continue with the next entry
 *
 * @ingroup menu
 */
static int RemoveEntry(const char *path, [[maybe_unused]] const struct stat *sb, int type, [[maybe_unused]] struct FTW *ftwbuf)
{
	if ((type == FTW_DP ? rmdir(path) : unlink(path)) < 0) {
		LOGERROR("mediaplayer: %s: can't delete %s: %m", __FUNCTION__, path);
		s_deleteErrors++;
	}

	return 0;
}

/**
 * Check, if a recording is recorded or replayed by VDR at the moment
 *
 * @param path       path of a recording folder (".rec")
 *
 * @return           true, if the recording is in use
 *
 * @ingroup menu
 */
static bool IsRecordingInUse(const char *path)
{
	const char *replaying = cReplayControl::NowReplaying();

	return cRecordControls::GetRecordControl(path) || (replaying && !strcmp(path, replaying));
}

/**
 * Set by FindRecordingInUse(), if a recording in the checked folder is in use
 *
 * @ingroup menu
 */
static bool s_recordingInUse = false;

/**
 * Check a folder entry for a recording in use (callback of nftw())
 *
 * @param path       path of the entry
 * @param sb         unused
 * @param type       type of the entry
 * @param ftwbuf     unused
 * @return           0 to continue, 1 to stop, if a recording in use was found
 *
 * @ingroup menu
 */
static int FindRecordingInUse(const char *path, [[maybe_unused]] const struct stat *sb, int type, [[maybe_unused]] struct FTW *ftwbuf)
{
	if (type == FTW_D && IsRecordingInUse(path)) {
		s_recordingInUse = true;
		return 1;
	}

	return 0;
}

/**
 * Check, if a file or folder belongs to a recording, which is recorded or replayed
 *
 * The recording may be the folder itself, a folder in it or the folder,
 * which contains the file or folder.
 *
 * @param path       path of the file or folder (as VDR knows the recordings,
 *                   below the video directory)
 * @param isFolder   true, if the path is a folder
 *
 * @return           true, if a recording in use was found
 *
 * @ingroup menu
 */
static bool ContainsRecordingInUse(const std::string &path, bool isFolder)
{
	// a recording, which contains the path
	for (size_t pos = path.find(".rec"); pos != std::string::npos; pos = path.find(".rec", pos + 1)) {
		size_t end = pos + 4;
		if ((end == path.size() || path[end] == '/') && IsRecordingInUse(path.substr(0, end).c_str()))
			return true;
	}

	// a recording in the folder
	s_recordingInUse = false;
	if (isFolder)
		nftw(path.c_str(), FindRecordingInUse, 16, FTW_PHYS | FTW_MOUNT);

	return s_recordingInUse;
}

/**
 * Get the real path of a folder
 *
 * @param path       path of the folder
 * @return           the canonical path (empty, if it doesn't exist)
 *
 * @ingroup menu
 */
static std::string RealPath(const std::string &path)
{
	char *real = realpath(path.c_str(), nullptr);
	std::string result = real ? real : "";
	free(real);

	return result;
}

/**
 * Delete a file or a folder with all its entries in the file menu
 *
 * To protect the system, only entries in the video directory are deleted. A
 * symbolic link is deleted itself, not its target, and a folder is only
 * deleted on the file system of the folder (mounted file systems are kept).
 *
 * @param name       name of the file or folder in the shown folder
 */
void cDeviceMenu::DeleteItem(const char *name)
{
	if (!strcmp(name, "[..]"))
		return;

	std::string videoDir = RealPath(cVideoDirectory::Name());
	std::string folder = RealPath(m_path);
	if (videoDir.empty() || folder.empty() ||
	    (folder != videoDir && folder.compare(0, videoDir.size() + 1, videoDir + "/"))) {
		Skins.Message(mtError, tr("Only files in the video directory can be deleted"));
		return;
	}

	std::string path = folder + "/" + name;
	struct stat sb;
	if (lstat(path.c_str(), &sb) < 0)
		return;

	bool isFolder = S_ISDIR(sb.st_mode);

	// VDR records into it or plays it: VDR deletes such a recording itself (Recordings menu)
	if (ContainsRecordingInUse(m_path + "/" + name, isFolder)) {
		Skins.Message(mtError, tr("Recording in use (recorded or replayed)!"));
		return;
	}

	if (!Interface->Confirm(isFolder ? tr("Delete folder with all files?") : tr("Delete file?")))
		return;

	s_deleteErrors = 0;
	if (isFolder)
		nftw(path.c_str(), RemoveEntry, 16, FTW_DEPTH | FTW_PHYS | FTW_MOUNT);
	else
		RemoveEntry(path.c_str(), &sb, FTW_F, nullptr);

	LOGINFO("mediaplayer: deleted %s%s", path.c_str(), s_deleteErrors ? " (with errors)" : "");
	if (s_deleteErrors)
		Skins.Message(mtError, tr("Error while deleting!"));

	// VDR rereads the recordings, if a recording was deleted
	cRecordings::TouchUpdate();

	// select the next entry
	int current = Current();
	cOsdItem *next = static_cast<cOsdItem *>(Get(current + 1));
	if (!next)
		next = static_cast<cOsdItem *>(Get(current - 1));
	m_lastItem = next ? next->Text() : "";
	FindFileMenu(m_path);
}
