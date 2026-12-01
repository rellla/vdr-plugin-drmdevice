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

#include <cstdlib>
#include <ftw.h>
#include <string>
#include <unistd.h>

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
#include "mediaplayer.h"
#include "menu.h"

bool cDeviceMenu::s_openMediaMenu = false;               ///< open the file menu of the stopped mediaplayer
bool cDeviceMenu::s_openMainMenu = false;                ///< open the main menu instead of the hotkeys
std::string cDeviceMenu::s_mediaSource;                  ///< file or playlist of the stopped mediaplayer

/**
 * Build main or playlist menu
 */
cDeviceMenu::cDeviceMenu(const char *title, cOutputDevice *device,
                         int c0, int c1, int c2, int c3, int c4)
	: cOsdMenu(title, c0, c1, c2, c3, c4),
	  m_pDevice(device)
{
	pMenu = this;
	m_playlist.clear();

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
 * @ingroup menu
 */
static inline cOsdItem *SeparatorName(const char *label)
{
	return new cOsdItem(cString::sprintf("%s:", label), osUnknown, false);
}

/**
 * Create an empty seperator item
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
 * to the mediaplayer's file menu (like VDR's replay returns to the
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

/**
 * Get the object, which the plugin's main menu action opens
 *
 * The hotkeys of the key macros (e.g. "@drmdevice Yellow 2") are handled
 * without the menu (see cDeviceHotkeys), which opens the menu for other keys.
 * The mediaplayer's menus open at once.
 *
 * @param device     the device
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
 * Falls back to the main menu, if the file isn't a local file (e.g. an url).
 *
 * @param source     file or playlist
 */
void cDeviceMenu::MediaMenu(const std::string &source)
{
	size_t slash = source.find_last_of('/');
	if (source.empty() || source[0] != '/' || slash == std::string::npos) {
		MainMenu();
		return;
	}

	m_lastItem = source.substr(slash + 1);
	m_path = source.substr(0, slash);
	FindFileMenu(m_path, NULL);
}

/**
 * Create main menu
 */
void cDeviceMenu::MainMenu(void)
{
	int current;

	m_shownMenu = ShownMenu::Main;

	current = Current();               // get current menu item index
	Clear();                           // clear the menu

	// mediaplayer
	Add(SeparatorName("Mediaplayer"));
	Add(new cOsdItem(hk(tr(" play file / make play list")), osUser8));
	Add(new cOsdItem(hk(tr(" select play list")), osUser9));

	Add(SeparatorSpace());

	// zoom
	Add(SeparatorName("Zoom"));
	Add(m_pZoomItem = new cOsdItem(hk(tr(" Next zoom level"))));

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
 */
eOSState cDeviceMenu::ProcessKey(eKeys key)
{
	eOSState state;
	cOsdItem *item;

	if (key == kNone)
		UpdatePlayListMenu();

	// the color keys have other functions in the mediaplayer menus
	if (m_shownMenu == ShownMenu::Main || m_hotkeyState != HotkeyState::Initial) {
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

	// zoom
	if (key == kOk && m_shownMenu == ShownMenu::Main && item && item == m_pZoomItem) {
		HandleHotKey(ZOOMNEXT);
		return osEnd;
	}

	// audio
	if (key == kOk && m_shownMenu == ShownMenu::Main && item && item == m_pPassthroughItem) {
		HandleHotKey(PASSTHROUGHTOGGLE);
		return osEnd;
	}

	// statistics
	if (key == kOk && m_shownMenu == ShownMenu::Main && item && item == m_pStatisticsItem) {
		HandleHotKey(STATISTICSTOGGLE);
		return osEnd;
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
		case osUser8:                   // play file / make play list
			m_path = cVideoDirectory::Name();
			FindFileMenu(m_path, NULL);
			return osContinue;
		case osUser9:                   // select play list
			m_path = cPlugin::ConfigDirectory("drmdevice");
			SelectPlaylistMenu();
			return osContinue;
		default:
			break;
	}

	switch (key) {
		case kOk:
			if (!item)                      // empty menu
				break;
			if (strcasestr(item->Text(), "[..]")) {
				std::string newPath = m_path.substr(0 ,m_path.find_last_of("/"));

				if (!m_lastItem.empty())
					m_lastItem.clear();
				m_lastItem = m_path.substr(m_path.find_last_of("/") + 1);

				m_path = newPath;
				FindFileMenu(m_path, NULL);
				break;
			}
			if (cDrmDeviceControl::Control() && cDrmDeviceControl::Control()->Player()->GetCurrentPlaylistEntry()) {
				cDrmDeviceControl::Control()->Player()->SetEntry(Current());
//				PlayListMenu();
				break;
			}
			if (IsValidMediaFile(item->Text())) {
				PlayMedia(item->Text());
				return osEnd;
			} else {
				std::string newPath = m_path + "/" + item->Text();
				struct stat sb;
				if (stat(newPath.c_str(), &sb) == 0 && S_ISDIR(sb.st_mode)) {
					m_path = newPath;
					FindFileMenu(newPath, NULL);
				}
			}
			break;
		case kRed:
			if (cDrmDeviceControl::Control() && cDrmDeviceControl::Control()->Player()->GetCurrentPlaylistEntry()) {
				cDrmDeviceControl::Control()->Player()->ToggleRandomPlay();
				PlayListMenu();
				break;
			}
			if (m_playlist.empty()) {
				if (item && IsValidMediaFile(item->Text())) {
					PlayMedia(item->Text());
					return osEnd;
				}
			} else {
				m_path = cPlugin::ConfigDirectory("drmdevice");
				PlayMedia(m_playlist.c_str());
				return osEnd;
			}
			break;
		case kGreen:
			if (cDrmDeviceControl::Control()) {
				cDrmDeviceControl::Control()->Player()->SkipSeconds(-60);
			} else if (item) {
				MakePlayList(item->Text(), "w");
				Interface->Confirm(tr("New Playlist"), 1, true);
				if (!m_lastItem.empty())
					m_lastItem.clear();
				m_lastItem = item->Text();
				FindFileMenu(m_path, NULL);
			}
			break;
		case kYellow:
			if (cDrmDeviceControl::Control()) {
				cDrmDeviceControl::Control()->Player()->SkipSeconds(60);
			} else if (item) {
				MakePlayList(item->Text(), "a");
				Interface->Confirm(tr("Added to Playlist"), 1, true);
			}
			break;
		case kBlue:
			if (m_shownMenu == ShownMenu::Files) {
				if (item)
					DeleteItem(item->Text());
				return osContinue;
			}
			state = osStopReplay;
			break;
		case kPlay:
			if (item && IsValidMediaFile(item->Text())) {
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
 * itself. If the player ended, the main menu is shown.
 */
void cDeviceMenu::UpdatePlayListMenu(void)
{
	if (m_shownMenu != ShownMenu::Playlist)
		return;

	cDrmDeviceControl *control = cDrmDeviceControl::Control();
	if (!control || !control->Player()->GetFirstPlaylistEntry()) {
		MainMenu();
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
 * Create mediaplayer select playlist menu
 */
void cDeviceMenu::SelectPlaylistMenu(void)
{
	struct dirent **dirList;
	int n, i;

	if ((n = scandir(cPlugin::ConfigDirectory("drmdevice"), &dirList, NULL, alphasort)) == -1) {
		LOGERROR("mediaplayer: %s: searching PL in %s failed (%d): %m", __FUNCTION__,
			cPlugin::ConfigDirectory("drmdevice"), errno);
		return;
	}

	m_shownMenu = ShownMenu::Playlists;
	Clear();
	for (i = 0; i < n; i++) {
		if (dirList[i]->d_name[0] != '.' && (strcasestr(dirList[i]->d_name, ".M3U"))) {
			Add(new cOsdItem(dirList[i]->d_name));
		}
		free(dirList[i]);
	}
	free(dirList);
	SetHelp("Play PL", NULL, NULL, NULL);
	Display();
}

/**
 * Create mediaplayer sub menu find file or make a play list
 *
 * @param searchPath     path to start search mediafile
 * @param playlist       if there is a play list write to play list else make a new menu
 */
void cDeviceMenu::FindFileMenu(const std::string &searchPath, FILE *playlist)
{
	struct dirent **dirList;
	int n, i;
	const char * sp;

	if (!searchPath.size())
		sp = "/";
	else
		sp = searchPath.c_str();

	if (!playlist) {
		m_shownMenu = ShownMenu::Files;
		Clear();
		if (searchPath.size())
			Add(new cOsdItem("[..]"));
	}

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
					if (playlist) {
						FindFileMenu(str, playlist);
					} else {
						Add(new cOsdItem(dirList[i]->d_name),
							!m_lastItem.compare(0, m_lastItem.length(), dirList[i]->d_name));
					}
				}
			}
		}
		for (i = 0; i < n; i++) {
			std::string str = searchPath + "/" + dirList[i]->d_name;
			if (stat(str.c_str(), &fileAttributs) == -1) {
				LOGERROR("mediaplayer: %s: stat on %s failed (%d): %m", __FUNCTION__, str.c_str(), errno);
			} else {
				if (S_ISREG(fileAttributs.st_mode) && dirList[i]->d_name[0] != '.') {
					if (playlist) {
						if (IsValidMediaFile(dirList[i]->d_name))
							fprintf(playlist, "%s/%s\n", searchPath.c_str(),
								dirList[i]->d_name);
					} else {
						Add(new cOsdItem(dirList[i]->d_name), m_lastItem == dirList[i]->d_name);
					}
				}
			}
		}
		for (i = 0; i < n; i++)
			free(dirList[i]);
		free(dirList);
	}

	if (!playlist) {
		SetHelp( m_playlist.empty() ? "Play File" : "Play PL", "New PL", "Add to PL", trVDR("Button$Delete"));
//		SetHelp(Control->Player->Running ? NULL : "Set new PL",
//			Control->Player->Running ? "Play Menu" : "Select PL");
		Display();
	}
}

/**
 * Make a play list
 *
 * @param target     path to start search mediafiles
 * @param mode       open file mode
*/
void cDeviceMenu::MakePlayList(const char * target, const char * mode)
{
	if (m_playlist.empty())
		m_playlist = "/default.m3u";

	std::string plPath = cPlugin::ConfigDirectory("drmdevice");
	plPath.append(m_playlist.c_str());
	FILE *playlist = fopen(plPath.c_str(), mode);

	if (!playlist)
		return;

	if (IsValidMediaFile(target)) {
		fprintf(playlist, "%s/%s\n", m_path.c_str(), target);
	} else {
		std::string str = m_path + "/" + target;
		FindFileMenu(str, playlist);
	}

	fclose (playlist);
}

/**
 * Play media file
 *
 * @param name        file name
 */
void cDeviceMenu::PlayMedia(const char *name)
{
	std::string aim = m_path + "/" + name;
	if (!cDrmDeviceControl::Control()) {
		cControl::Launch(new cDrmDeviceControl(aim.c_str(), m_pDevice));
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
	FindFileMenu(m_path, NULL);
}

/**
 * Test if it's a media file - at least if it has the right file extension...
 *
 * @param name        file name
 * @return            true if it's a media file
 */
bool cDeviceMenu::IsValidMediaFile(const char *name)
{
	static const char *const extensions[] = {
		// video
		"avi", "flv", "m2ts", "m4v", "mkv", "mov", "mp4", "mpeg", "mpg", "mts", "ts", "vob", "webm", "wmv",
		// audio
		"aac", "ac3", "dts", "flac", "m4a", "mka", "mp2", "mp3", "oga", "ogg", "opus", "wav", "wma",
		// playlists
		"m3u", "m3u8",
	};

	if (IsRecordingPart(name))
		return true;

	const char *extension = strrchr(name, '.');
	if (!extension)
		return false;

	for (const char *known : extensions) {
		if (!strcasecmp(extension + 1, known))
			return true;
	}

	return false;
}
