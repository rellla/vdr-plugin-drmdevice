// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file mediaplayermenu.cpp
 * Mediaplayer Menus of the Plugin Main Menu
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
#include "playlist.h"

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
