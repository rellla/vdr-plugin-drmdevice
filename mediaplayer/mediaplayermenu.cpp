// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file mediaplayermenu.cpp
 * Mediaplayer Menu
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
#include <sys/stat.h>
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

#include "../device.h"
#include "../logger.h"
#include "../menu.h"
#include "mediamenu.h"
#include "mediaplayer.h"
#include "mediaplayermenu.h"
#include "pictureoverview.h"
#include "playlist.h"

bool cMediaplayerMenu::s_openMediaMenu = false;          ///< open the file menu of the stopped mediaplayer
std::string cMediaplayerMenu::s_mediaSource;             ///< file or playlist of the stopped mediaplayer
bool cMediaplayerMenu::s_openPlaylist = false;           ///< open the playlist for the key 0 of the replay
bool cMediaplayerMenu::s_openMusicMenu = false;          ///< open the selection of the music to the pictures
std::string cMediaplayerMenu::s_musicSource;             ///< last selected music to the pictures
std::string cMediaplayerMenu::s_overviewFolder;          ///< folder of the next overview
std::string cMediaplayerMenu::s_overviewItem;            ///< item of the file menu of the next overview
std::string cMediaplayerMenu::s_overviewSelected;        ///< selected file of the next overview

/**
 * Create the mediaplayer menu
 *
 * Shows the playlist of the running mediaplayer, the file of the stopped
 * mediaplayer or the menu with the files and the playlists.
 *
 * @param device    the device
 * @param atOnce    false: always show the menu with the files and the playlists
 */
cMediaplayerMenu::cMediaplayerMenu(cOutputDevice *device, bool atOnce)
	: cOsdMenu(tr("Mediaplayer")),
	  m_pDevice(device),
	  m_folders(ReadMediaFolders(std::string(cPlugin::ConfigDirectory(PLUGIN_NAME_I18N)) + "/folders.conf"))
{
	if (!atOnce) {
		MainMenu();
	} else if (s_openMusicMenu && cDrmDeviceControl::Control()) {
		m_selectMusic = true;
		SetTitle(tr("Music to the pictures"));
		MediaMenu(s_musicSource);
	} else if (cDrmDeviceControl::Control() && cDrmDeviceControl::Control()->Player()->GetFirstPlaylistEntry()) {
		LOGDEBUG2(L_MEDIA, "mediaplayer: %s: pointer to cDrmDeviceControl exist.", __FUNCTION__);
		m_backToReplay = s_openPlaylist;
		PlayListMenu();		// Test if PL!!!
	} else if (s_openMediaMenu) {
		s_openMediaMenu = false;
		MediaMenu(s_mediaSource);
	} else {
		MainMenu();
	}
	s_openPlaylist = false;
	s_openMusicMenu = false;
}

/**
 * Check, if the mediaplayer menu opens at once (instead of the hotkeys)
 *
 * @return true, if a playlist runs or the file of the stopped mediaplayer is shown
 */
bool cMediaplayerMenu::OpensAtOnce(void)
{
	return s_openMediaMenu || s_openMusicMenu || (cDrmDeviceControl::Control() && cDrmDeviceControl::Control()->Player()->GetFirstPlaylistEntry());
}

/**
 * Open the plugin menu with the file of the stopped mediaplayer
 *
 * Used by the mediaplayer's Back key, which stops the replay and returns
 * to the mediaplayer's file or playlist menu (like VDR's replay returns to the
 * recordings menu), and at the end of a replay, which was started in the menu.
 *
 * @param source     played file or playlist
 */
void cMediaplayerMenu::OpenMediaMenu(const char *source)
{
	s_mediaSource = source ? source : "";
	s_openMediaMenu = true;
	cRemote::CallPlugin(PLUGIN_NAME_I18N);
}

/**
 * Open the playlist of the running mediaplayer (key 0 of the replay)
 *
 * Back and 0 close it again and return to the replay.
 */
void cMediaplayerMenu::OpenPlaylist(void)
{
	s_openPlaylist = true;
	cRemote::CallPlugin(PLUGIN_NAME_I18N);
}

/**
 * Open the selection of the music to the pictures (key Red of the replay)
 *
 * Back returns to the replay.
 */
void cMediaplayerMenu::OpenMusicMenu(void)
{
	s_openMusicMenu = true;
	cRemote::CallPlugin(PLUGIN_NAME_I18N);
}

/**
 * Open the overview of the pictures and videos of a folder
 *
 * @param folder     the folder (with its sub folders)
 * @param item       file or folder of the file menu (Back selects it again)
 * @param selected   selected file of the overview (empty: the item)
 */
void cMediaplayerMenu::OpenOverview(const std::string &folder, const std::string &item, const std::string &selected)
{
	s_overviewFolder = folder;
	s_overviewItem = item;
	s_overviewSelected = selected.empty() ? item : selected;
	cRemote::CallPlugin(PLUGIN_NAME_I18N);
}

/**
 * Get the overview, which was opened (see OpenOverview())
 *
 * @param device     the device
 * @return           the overview (nullptr, if none was opened)
 */
cOsdObject *cMediaplayerMenu::PendingOverview(cOutputDevice *device)
{
	if (s_overviewFolder.empty())
		return nullptr;

	cOsdObject *overview = new cMediaOverview(device, s_overviewFolder, s_overviewItem, s_overviewSelected);
	s_overviewFolder.clear();
	return overview;
}

/**
 * Create the file menu with the given file selected
 *
 * A playlist of the plugin's config directory selects it in the menu of the
 * playlists. Falls back to the menu with the files and the playlists, if the file isn't a local file
 * (e.g. an url).
 *
 * @param source     file or playlist
 */
void cMediaplayerMenu::MediaMenu(const std::string &source)
{
	size_t slash = source.find_last_of('/');
	if (source.empty() || source[0] != '/' || slash == std::string::npos) {
		MainMenu();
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

	SetRoot(m_path);
	FindFileMenu(m_path);
}

/**
 * Set the root folder of the file menu, which contains a folder
 *
 * The root is the folder of folders.conf, which contains the folder, otherwise
 * the video directory. Back returns from it to the menu with the files and the
 * playlists.
 *
 * @param path       the folder
 */
void cMediaplayerMenu::SetRoot(const std::string &path)
{
	m_rootPath = cVideoDirectory::Name();
	m_rootItem = 0;

	for (size_t i = 0; i < m_folders.size(); i++) {
		const std::string &folder = m_folders[i].path;
		bool contains = path == folder || !path.compare(0, folder.size() + 1, folder + "/");
		if (contains && folder.size() >= m_rootPath.size()) {
			m_rootPath = folder;
			m_rootItem = i;
		}
	}
}

/**
 * Create the menu with the files and the playlists
 *
 * The folders of folders.conf replace "Files" (the video directory).
 *
 * @param current    index of the selected item (-1: keep the selection)
 */
void cMediaplayerMenu::MainMenu(int current)
{
	m_shownMenu = ShownMediaMenu::Main;

	if (current < 0)
		current = Current();
	Clear();
	SetHelp(nullptr);

	if (m_folders.empty())
		Add(new cOsdItem(hk(tr(" Files")), osUser8));
	for (const sMediaFolder &folder : m_folders)
		Add(new cOsdItem(hk((" " + folder.name).c_str())));
	Add(new cOsdItem(hk(tr(" Playlists")), osUser9));
	if (!cMediaContinueMenu::Videos().empty())
		Add(new cOsdItem(hk(tr(" Continue watching")), osUser7));

	SetCurrent(Get(current));
	SetMusicHelp();
	Display();
}

/**
 * Update the playlist menu, if the mediaplayer plays another title
 *
 * The player thread must not access the menu, so the menu checks for a new title
 * itself. If the player ended, the menu with the files and the playlists is shown.
 */
void cMediaplayerMenu::UpdatePlayListMenu(void)
{
	if (m_shownMenu != ShownMediaMenu::Playlist)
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
void cMediaplayerMenu::PlayListMenu(void)
{
	cPlaylistEntry *entry = cDrmDeviceControl::Control()->Player()->GetFirstPlaylistEntry();
	m_pShownEntry = cDrmDeviceControl::Control()->Player()->GetCurrentPlaylistEntry();
	m_shownMenu = ShownMediaMenu::Playlist;
	Clear();
	SetCols(2);
	while (entry) {
		// the played entry is marked
		std::string p_string = std::string(entry == m_pShownEntry ? ">" : "") + "\t" + entry->OsdItemString();
		Add(new cOsdItem(p_string.c_str()), entry == m_pShownEntry);

		if (!entry->GetNextEntry())
			break;

		entry = entry->GetNextEntry();
	}
	SetHelp(cDrmDeviceControl::Control()->Player()->IsRandomPlayActive() ? tr("Random: on") : tr("Random: off"),
		tr("Jump -1 min"), tr("Jump +1 min"), RepeatModeText(cDrmDeviceControl::Control()->Player()->GetRepeatMode()));
	Display();
}

/**
 * Create the menu of the playlists
 *
 * @param current    index of the selected playlist
 */
void cMediaplayerMenu::SelectPlaylistMenu(int current)
{
	m_shownMenu = ShownMediaMenu::Playlists;
	Clear();
	for (const std::string &name : cPlaylist::List(m_path))
		Add(new cOsdItem(name.c_str()));

	SetCurrent(Get(std::min(current, Count() - 1)));
	SetHelp(trVDR("Button$Edit"), trVDR("Button$Rewind"), trVDR("Button$Delete"), trVDR("Button$Info"));
	SetMusicHelp();
	Display();
}

/**
 * Handle a key of the menu of the playlists
 *
 * Ok continues the playlist, Green plays it from the start, Red shows its
 * entries to edit it, Yellow deletes it and Blue shows its info.
 *
 * @param key        the key
 * @param item       the selected item (nullptr, if there are no playlists)
 * @param state      the state of cOsdMenu::ProcessKey()
 *
 * @return           the state of the menu
 */
eOSState cMediaplayerMenu::PlaylistsKey(eKeys key, cOsdItem *item, eOSState state)
{
	if (state != osUnknown || !item)
		return state;

	std::string path = m_path + "/" + ItemName(item);

	switch (key) {
		case kOk:
		case kGreen:
			PlayMedia(ItemName(item), key == kGreen);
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
 *
 * The root folder (see SetRoot()) returns to the menu with the files and the playlists.
 */
void cMediaplayerMenu::ParentFolder(void)
{
	if (m_path.size() <= m_rootPath.size()) {
		MainMenu(m_rootItem);
		return;
	}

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
 * The folders come first. Both are sorted by name or by date, newest first (see
 * ConfigMediaplayerSortByDate, key 0).
 *
 * @param searchPath     the shown folder
 */
void cMediaplayerMenu::FindFileMenu(const std::string &searchPath)
{
	m_shownMenu = ShownMediaMenu::Files;
	Clear();
	if (searchPath.size())
		Add(new cOsdItem("[..]"));

	// a video shows its progress
	cMediaProgress progress;
	for (const sFolderEntry &entry : ReadFolderEntries(searchPath.empty() ? "/" : searchPath, m_pDevice->Config()->ConfigMediaplayerSortByDate)) {
		std::string mark = entry.isFolder ? "" : progress.Mark(searchPath + "/" + entry.name);
		Add(new cMediaFileItem(entry.name, entry.name + mark), m_lastItem == entry.name);
	}

	SetFilesHelp();
	Display();
}

/**
 * Check, if an item of the file menu is a folder (not "[..]")
 *
 * @param item       the item (nullptr, if the menu is empty)
 */
bool cMediaplayerMenu::IsFolderItem(const cOsdItem *item)
{
	if (!item || !strcmp(ItemName(item), "[..]"))
		return false;

	struct stat sb;
	std::string path = m_path + "/" + ItemName(item);
	return stat(path.c_str(), &sb) == 0 && S_ISDIR(sb.st_mode);
}

/**
 * Set the color keys of the file menu for the selected item
 *
 * Green plays a file from the start or a folder.
 *
 * @param force      false: only, if the green key changes (the selected item changed)
 */
void cMediaplayerMenu::SetFilesHelp(bool force)
{
	const cOsdItem *item = Get(Current());
	const char *green = IsFolderItem(item) ? tr("Button$Play") : item && IsMediaFile(ItemName(item)) && !IsAudioFile(ItemName(item)) ? trVDR("Button$Rewind") : nullptr;
	if (!force && green == m_filesGreen)
		return;

	m_filesGreen = green;
	SetHelp(trVDR("Button$Commands"), green, trVDR("Button$Delete"), trVDR("Button$Info"));
	SetMusicHelp();
	if (!force)
		DisplayMenu()->Flush();
}

/**
 * Play media file
 *
 * @param name        file name
 * @param fromStart   true: play the file from the start, false: continue at the stored position
 */
void cMediaplayerMenu::PlayMedia(const char *name, bool fromStart)
{
	std::string aim = m_path + "/" + name;
	cDrmDeviceControl::StartFromMenu(aim.c_str(), m_pDevice, fromStart);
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
void cMediaplayerMenu::DeleteItem(const char *name)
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
	m_lastItem = next ? ItemName(next) : "";
	FindFileMenu(m_path);
}

/**
 * Set the color keys of the selection of the music to the pictures
 *
 * Green plays the music of a folder, Yellow stops the music, Blue shows the info.
 */
void cMediaplayerMenu::SetMusicHelp(void)
{
	if (!m_selectMusic)
		return;

	cDrmDevicePlayer *player = cDrmDeviceControl::Player();
	bool folder = m_shownMenu == ShownMediaMenu::Files && IsFolderItem(Get(Current()));
	SetHelp(nullptr, folder ? tr("Button$Play") : nullptr, player && player->HasMusic() ? tr("Music off") : nullptr,
		m_shownMenu == ShownMediaMenu::Main ? nullptr : trVDR("Button$Info"));
}

/**
 * Handle a key of the selection of the music to the pictures
 *
 * Ok plays a music file and the following music files of its folder or the
 * music files of a playlist to the pictures, Green the music files of a folder
 * (with the subfolders). Yellow stops the music. The keys, which would stop
 * the pictures or change files, are ignored.
 *
 * @param key        the key
 * @param item       the selected item (nullptr, if the menu is empty)
 *
 * @return           the state of the menu (osUnknown: handle the key as usual)
 */
eOSState cMediaplayerMenu::MusicKey(eKeys key, cOsdItem *item)
{
	cDrmDevicePlayer *player = cDrmDeviceControl::Player();

	switch (key) {
		case kOk:
		case kPlay:
			if (!item || m_shownMenu == ShownMediaMenu::Main)
				return osUnknown;
			if (m_shownMenu == ShownMediaMenu::Playlists || IsAudioFile(ItemName(item)) || cPlaylist::IsPlaylist(ItemName(item))) {
				s_musicSource = m_path + "/" + ItemName(item);
				if (player)
					player->SetMusic(s_musicSource);
				return osEnd;
			}
			if (IsMediaFile(ItemName(item))) {
				Skins.Message(mtError, tr("No music file"));
				return osContinue;
			}
			return key == kOk ? osUnknown : osContinue;    // Ok opens a folder
		case kYellow:
			if (player && player->HasMusic()) {
				player->SetMusic("");
				return osEnd;
			}
			return osContinue;
		case kBlue:
			return m_shownMenu == ShownMediaMenu::Main ? osContinue : osUnknown;
		case kGreen:
			if (m_shownMenu == ShownMediaMenu::Files && IsFolderItem(item)) {
				std::vector<std::string> files;
				CollectMediaFiles(m_path + "/" + ItemName(item), files);
				if (std::none_of(files.begin(), files.end(), [](const std::string &file) { return IsAudioFile(file.c_str()); })) {
					Skins.Message(mtError, tr("No music file"));
					return osContinue;
				}
				s_musicSource = m_path + "/" + ItemName(item);
				if (player)
					player->SetMusic(s_musicSource);
				return osEnd;
			}
			return osContinue;
		case kRed:
			return osContinue;
		case kBack:
			return m_shownMenu == ShownMediaMenu::Main ? osEnd : osUnknown;
		default:
			return osUnknown;
	}
}

/**
 * Handle key event
 *
 * @param key       key event
 *
 * @return          the state of the menu
 */
eOSState cMediaplayerMenu::ProcessKey(eKeys key)
{
	eOSState state;
	cOsdItem *item;

	// the sub menus (commands, info, playlists)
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

	item = (cOsdItem *) Get(Current());

	if (m_selectMusic) {
		state = MusicKey(key, item);
		if (state != osUnknown)
			return state;
	}

	// the color keys have other functions in the file and playlist menus
	if (!m_selectMusic && (m_shownMenu == ShownMediaMenu::Main || m_hotkeyState != HotkeyState::Initial)) {
		int code = cDeviceHotkeys::Code(m_hotkeyState, key, m_pDevice);
		if (code == cDeviceHotkeys::HOTKEY_PREFIX)
			return osContinue;
		if (code == cDeviceHotkeys::HOTKEY_IGNORED)
			return osEnd;
		if (code != cDeviceHotkeys::HOTKEY_NONE) {
			cString message = cDeviceHotkeys::Execute(m_pDevice, code);
			if (!isempty(*message))
				Skins.QueueMessage(mtInfo, message);
			return osEnd;
		}
	}

	// Back returns to the parent folder and to the menu with the files and the playlists (like VDR's recordings menu)
	if (key == kBack && m_shownMenu == ShownMediaMenu::Files) {
		ParentFolder();
		return osContinue;
	}
	if (key == kBack && m_shownMenu == ShownMediaMenu::Playlist && m_backToReplay)
		return osEnd;
	if (key == kBack && m_shownMenu == ShownMediaMenu::Playlists) {
		MainMenu(PlaylistsItem());
		return osContinue;
	}

	state = cOsdMenu::ProcessKey(key);
	if (m_shownMenu == ShownMediaMenu::Files && key != kNone)
		SetFilesHelp(false);

	switch (state) {
		case osUser7:                   // started videos
			return AddSubMenu(new cMediaContinueMenu(m_pDevice));
		case osUser8:                   // files
			m_path = cVideoDirectory::Name();
			m_lastItem.clear();
			SetRoot(m_path);
			FindFileMenu(m_path);
			return osContinue;
		case osUser9:                   // playlists
			m_path = cPlugin::ConfigDirectory(PLUGIN_NAME_I18N);
			SelectPlaylistMenu();
			return osContinue;
		default:
			break;
	}

	if (m_shownMenu == ShownMediaMenu::Playlists)
		return PlaylistsKey(key, item, state);

	// a folder of folders.conf
	int folder = Current();
	if (key == kOk && m_shownMenu == ShownMediaMenu::Main && folder >= 0 && folder < static_cast<int>(m_folders.size())) {
		m_path = m_folders[folder].path;
		m_lastItem.clear();
		SetRoot(m_path);
		FindFileMenu(m_path);
		return osContinue;
	}

	// the playlist of the running mediaplayer
	cDrmDevicePlayer *player = m_shownMenu == ShownMediaMenu::Playlist ? cDrmDeviceControl::Player() : nullptr;

	switch (key) {
		case kOk:
			if (!item)                      // empty menu
				break;
			if (strcasestr(ItemName(item), "[..]")) {
				ParentFolder();
				break;
			}
			if (player) {
				player->SetEntry(Current());
//				PlayListMenu();
				break;
			}
			if (IsMediaFile(ItemName(item))) {
				PlayMedia(ItemName(item));
				return osEnd;
			} else {
				std::string newPath = m_path + "/" + ItemName(item);
				struct stat sb;
				if (stat(newPath.c_str(), &sb) == 0 && S_ISDIR(sb.st_mode)) {
					m_path = newPath;
					m_lastItem.clear();
					FindFileMenu(newPath);
				}
			}
			break;
		case kRed:
			if (player) {
				player->ToggleRandomPlay();
				PlayListMenu();
				break;
			}
			if (m_shownMenu == ShownMediaMenu::Files && item && strcmp(ItemName(item), "[..]"))
				return AddSubMenu(new cMediaCommandMenu(m_path + "/" + ItemName(item), m_pDevice));
			break;
		case kGreen:
			if (m_shownMenu == ShownMediaMenu::Files) {
				if (item && IsMediaFile(ItemName(item))) {
					PlayMedia(ItemName(item), true);
					return osEnd;
				}
				if (IsFolderItem(item)) {
					std::vector<std::string> files;
					CollectMediaFiles(m_path + "/" + ItemName(item), files);
					if (files.empty()) {
						Skins.Message(mtError, tr("No media files found!"));
						return osContinue;
					}
					PlayMedia(ItemName(item), true);
					return osEnd;
				}
				break;
			}
			if (player)
				player->SkipSeconds(-60);
			break;
		case kYellow:
			if (m_shownMenu == ShownMediaMenu::Files) {
				if (item)
					DeleteItem(ItemName(item));
				return osContinue;
			}
			if (player)
				player->SkipSeconds(60);
			break;
		case kBlue:
			if (m_shownMenu == ShownMediaMenu::Files) {
				if (item && strcmp(ItemName(item), "[..]"))
					return AddSubMenu(new cMenuText(trVDR("Button$Info"), MediaInfo(m_path + "/" + ItemName(item)).c_str()));
				return osContinue;
			}
			if (player) {
				player->NextRepeatMode();
				PlayListMenu();
			}
			break;
		case k0:
			// closes the playlist, which was opened with 0 in the replay
			if (m_shownMenu == ShownMediaMenu::Playlist)
				return osEnd;
			// sort by name or by date (like VDR's recordings menu)
			if (m_shownMenu == ShownMediaMenu::Files) {
				cDeviceConfig *config = m_pDevice->Config();
				config->ConfigMediaplayerSortByDate = !config->ConfigMediaplayerSortByDate;
				if (cPlugin *plugin = cPluginManager::GetPlugin(PLUGIN_NAME_I18N))
					plugin->SetupStore("MediaplayerSortByDate", config->ConfigMediaplayerSortByDate);
				m_lastItem = item ? ItemName(item) : "";
				FindFileMenu(m_path);
				return osContinue;
			}
			break;
		case kPlay:
			if (item && IsMediaFile(ItemName(item))) {
				PlayMedia(ItemName(item));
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
 * cMediaOverview
 ****************************************************************************/

/**
 * Create the overview of a folder
 *
 * @param device     the device, which plays the folder
 * @param folder     the folder
 * @param item       file or folder of the file menu, where the overview was opened
 * @param selected   selected file of the overview
 */
cMediaOverview::cMediaOverview(cOutputDevice *device, const std::string &folder, const std::string &item, const std::string &selected)
	: cOsdObject(true),
	  m_pDevice(device),
	  m_folder(folder),
	  m_item(item)
{
	std::vector<std::string> files;
	CollectMediaFiles(m_folder, files);
	for (const std::string &file : files) {
		if (IsAudioFile(file.c_str()))
			continue;
		if (file == selected)
			m_current = m_paths.size();
		m_paths.push_back(file);
	}
}

cMediaOverview::~cMediaOverview()
{
	delete m_pOverview;
}

/**
 * Show the overview
 */
void cMediaOverview::Show(void)
{
	if (m_paths.empty()) {
		m_pError = tr("No pictures or videos found!");
		return;
	}

	m_pOverview = new cPictureOverview(m_paths, m_current, cDrmDevicePlayer::RotationFile(),
	                                   m_pDevice->Config()->ConfigMediaplayerAnimatedThumbnails);
	if (!m_pOverview->Open())
		m_pError = tr("The overview needs a true color osd");
}

/**
 * Handle a key
 *
 * @param key        the key
 * @return           the state of the overview (osEnd: it closes)
 */
eOSState cMediaOverview::ProcessKey(eKeys key)
{
	if (m_pError) {
		Skins.Message(mtError, m_pError);
		cMediaplayerMenu::OpenMediaMenu(m_item.c_str());
		return osEnd;
	}

	int selected = m_pOverview->ProcessKey(key);
	if (selected == cPictureOverview::KEEP_OPEN)
		return osContinue;

	if (selected == cPictureOverview::CLOSE)
		cMediaplayerMenu::OpenMediaMenu(m_item.c_str());
	else
		cDrmDeviceControl::StartFromMenu(m_paths[selected].c_str(), m_pDevice, false, m_folder, m_item);

	return osEnd;
}
