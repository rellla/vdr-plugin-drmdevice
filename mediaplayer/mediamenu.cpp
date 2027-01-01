// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file mediamenu.cpp
 * Sub Menus of the Mediaplayer
 *
 * @copyright 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include <algorithm>
#include <cinttypes>
#include <cstdlib>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

extern "C" {
#include <libavformat/avformat.h>
}

#include <vdr/interface.h>
#include <vdr/menu.h>
#include <vdr/menuitems.h>
#include <vdr/plugin.h>
#include <vdr/recording.h>
#include <vdr/skins.h>

#include "../logger.h"
#include "mediamenu.h"
#include "mediaplayer.h"
#include "mediaplayermenu.h"
#include "mediaresume.h"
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
 * Read the entries of a folder
 *
 * Hidden entries are skipped. The folders come first, then the files, sorted
 * by name or by date (newest first) like the file menu.
 *
 * @param folder   the folder
 * @param byDate   true: sorted by date, false: by name
 * @return         the folders and files
 *
 * @ingroup menu
 */
std::vector<sFolderEntry> ReadFolderEntries(const std::string &folder, bool byDate)
{
	std::vector<sFolderEntry> entries;
	struct dirent **dirList;

	int n = scandir(folder.c_str(), &dirList, nullptr, alphasort);
	if (n == -1)
		LOGERROR("mediaplayer: %s: scanning directory %s failed (%d): %m", __FUNCTION__, folder.c_str(), errno);

	for (int i = 0; i < n; i++) {
		std::string path = folder + "/" + dirList[i]->d_name;
		struct stat sb;
		if (dirList[i]->d_name[0] == '.') {
			// hidden
		} else if (stat(path.c_str(), &sb) == -1) {
			LOGERROR("mediaplayer: %s: stat on %s failed (%d): %m", __FUNCTION__, path.c_str(), errno);
		} else if (S_ISDIR(sb.st_mode) || S_ISREG(sb.st_mode)) {
			entries.push_back({dirList[i]->d_name, S_ISDIR(sb.st_mode), sb.st_mtime});
		}
		free(dirList[i]);
	}
	if (n >= 0)
		free(dirList);

	std::stable_sort(entries.begin(), entries.end(), [byDate](const sFolderEntry &a, const sFolderEntry &b) {
		if (a.isFolder != b.isFolder)
			return a.isFolder;
		return byDate && a.mtime > b.mtime;
	});

	return entries;
}

/**
 * Read the progress of the videos
 */
cMediaProgress::cMediaProgress(void)
{
	for (auto &entry : cMediaResume(cDrmDevicePlayer::ResumeFile()).Load())
		m_positions.insert(entry);
	for (auto &entry : cMediaResume(cDrmDevicePlayer::DurationFile()).Load())
		m_durations.insert(entry);
	for (auto &entry : cMediaResume(cDrmDevicePlayer::WatchedFile(), cDrmDevicePlayer::MAX_WATCHED).Load())
		m_watched.insert(entry);
}

/**
 * Get the progress of a video in percent
 *
 * @param path      path of the video
 * @return          the progress (-1: unknown or not started)
 */
int cMediaProgress::Percent(const std::string &path)
{
	auto pos = m_positions.find(path);
	auto dur = m_durations.find(path);
	if (pos == m_positions.end() || dur == m_durations.end() || dur->second <= 0)
		return -1;

	return std::clamp(static_cast<int>(pos->second * 100 / dur->second), 1, 99);
}

/**
 * Get the mark of a video for a menu item
 *
 * @param path      path of the video
 * @return          " (42%)" for a started video, a check mark for one played to the end, else ""
 */
std::string cMediaProgress::Mark(const std::string &path)
{
	int percent = Percent(path);
	if (percent >= 0)
		return *cString::sprintf(" (%d%%)", percent);

	return m_watched.count(path) ? " \u2713" : "";
}

/**
 * Get the file name of an item of the file menu
 *
 * @param item      the item
 * @return          the file name (the text of an item without a mark)
 */
const char *ItemName(const cOsdItem *item)
{
	const cMediaFileItem *fileItem = dynamic_cast<const cMediaFileItem *>(item);
	return fileItem ? fileItem->Name() : item->Text();
}

/**
 * Collect the media files of a folder and its sub folders
 *
 * The sub folders come first, the files are sorted by their names. Pictures
 * aren't collected, e.g. the cover of an album would stop the replay.
 *
 * @param folder   the folder
 * @param files    gets the media files (full paths)
 *
 * @ingroup menu
 */
void CollectMediaFiles(const std::string &folder, std::vector<std::string> &files)
{
	for (const sFolderEntry &entry : ReadFolderEntries(folder, false)) {
		std::string path = folder + "/" + entry.name;
		if (entry.isFolder)
			CollectMediaFiles(path, files);
		else if (IsMediaFile(entry.name.c_str()) && !IsPictureFile(entry.name.c_str()) && !IsFollowingRecordingPart(path))
			files.push_back(path);
	}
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

/**
 * Format a duration
 *
 * @param ms         duration in ms
 *
 * @return           e.g. "1:23:45"
 *
 * @ingroup menu
 */
static cString Duration(int64_t ms)
{
	return IndexToHMSF(static_cast<int>(ms / 1000), false, 1);
}

/**
 * Describe the streams and the duration of a media file
 *
 * @param path       the file (a part of a recording with the following parts)
 *
 * @return           the description (empty, if FFmpeg can't open the file)
 *
 * @ingroup menu
 */
static std::string StreamInfo(const std::string &path)
{
	AVFormatContext *format = nullptr;
	std::string url = RecordingUrl(path);
	if (avformat_open_input(&format, url.c_str(), nullptr, nullptr) < 0)
		return "";

	std::string info;
	if (avformat_find_stream_info(format, nullptr) >= 0) {
		static const char *tags[][2] = {{"title", trNOOP("Title")}, {"artist", trNOOP("Artist")}, {"album", trNOOP("Album")}};
		for (const auto &tag : tags) {
			const char *value = MediaTag(format, tag[0]);
			if (value)
				info += *cString::sprintf("%s: %s\n", tr(tag[1]), value);
		}

		if (format->duration > 0)
			info += *cString::sprintf("%s: %s\n", tr("Duration"), *Duration(format->duration / (AV_TIME_BASE / 1000)));
		if (format->nb_chapters)
			info += *cString::sprintf("%s: %u\n", tr("Chapters"), format->nb_chapters);

		for (unsigned int i = 0; i < format->nb_streams; i++) {
			const AVStream *stream = format->streams[i];
			const AVCodecParameters *par = stream->codecpar;
			const AVDictionaryEntry *language = av_dict_get(stream->metadata, "language", nullptr, 0);
			const char *codec = avcodec_get_name(par->codec_id);

			if (par->codec_type == AVMEDIA_TYPE_VIDEO && !(stream->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
				double fps = av_q2d(stream->avg_frame_rate);
				info += *cString::sprintf("%s: %s %dx%d %.4g fps\n", tr("Video"), codec, par->width, par->height, fps);
			} else if (par->codec_type == AVMEDIA_TYPE_AUDIO) {
				info += *cString::sprintf("%s: %s %d %s%s%s\n", tr("Audio"), codec, par->ch_layout.nb_channels, tr("channels"),
				                          language ? ", " : "", language ? language->value : "");
			} else if (par->codec_type == AVMEDIA_TYPE_SUBTITLE) {
				info += *cString::sprintf("%s: %s%s%s\n", tr("Subtitles"), codec,
				                          language ? ", " : "", language ? language->value : "");
			}
		}
	}

	avformat_close_input(&format);

	return info;
}

/**
 * Get the info of a file or folder
 *
 * Shows the name, the size and the date, the info of a recording (also of its
 * folder), the duration and the streams of a media file and the position,
 * where its replay continues.
 *
 * @param path       the file or folder
 *
 * @ingroup menu
 */
std::string MediaInfo(const std::string &path)
{
	size_t slash = path.find_last_of('/');
	std::string info = *cString::sprintf("%s\n%s\n\n", path.substr(slash + 1).c_str(), path.substr(0, slash).c_str());

	struct stat sb;
	if (stat(path.c_str(), &sb) < 0)
		return info;

	bool isFolder = S_ISDIR(sb.st_mode);
	if (!isFolder) {
		double size = sb.st_size / (1024.0 * 1024.0);
		info += *cString::sprintf("%s: %.1f %s\n", trVDR("Size"), size >= 1024 ? size / 1024 : size, size >= 1024 ? "GB" : "MB");
	}
	info += *cString::sprintf("%s: %s %s\n", tr("Date"), *DateString(sb.st_mtime), *TimeString(sb.st_mtime));

	// a recording: the folder or a part of it
	std::string recordingFolder = isFolder ? path : path.substr(0, slash);
	if (recordingFolder.size() > 4 && !recordingFolder.compare(recordingFolder.size() - 4, 4, ".rec")) {
		cRecording recording(recordingFolder.c_str());
		const cRecordingInfo *recordingInfo = recording.Info();
		info += "\n";
		if (recordingInfo->Title())
			info += *cString::sprintf("%s\n", recordingInfo->Title());
		if (recordingInfo->ShortText())
			info += *cString::sprintf("%s\n", recordingInfo->ShortText());
		if (recordingInfo->Description())
			info += *cString::sprintf("\n%s\n", recordingInfo->Description());
		if (recording.GetResume() > 0)
			info += *cString::sprintf("\n%s: %s\n", tr("Replay of VDR continues at"),
			                          *IndexToHMSF(recording.GetResume(), false, recording.FramesPerSecond()));
	}

	if (isFolder)
		return info;

	if (cPlaylist::IsPlaylist(path.c_str())) {
		info += *cString::sprintf("\n%s: %zu\n", tr("Entries"), cPlaylist::Read(path).size());

		int64_t entry = cMediaResume(cDrmDevicePlayer::ResumeFile()).Get(path);
		if (entry > 0)
			info += *cString::sprintf("%s: %" PRId64 "\n", tr("Replay continues with entry"), entry);
		return info;
	}

	if (IsMediaFile(path.c_str())) {
		std::string streams = StreamInfo(path);
		if (!streams.empty())
			info += "\n" + streams;

		int64_t positionMs = cMediaResume(cDrmDevicePlayer::ResumeFile()).Get(path);
		bool watched = cMediaResume(cDrmDevicePlayer::WatchedFile(), cDrmDevicePlayer::MAX_WATCHED).Get(path) > 0;
		if (!IsAudioFile(path.c_str()))
			info += positionMs > 0 ? *cString::sprintf("\n%s: %s\n", tr("Replay continues at"), *Duration(positionMs))
			      : watched        ? *cString::sprintf("\n%s\n", tr("Played to the end"))
			                       : *cString::sprintf("\n%s\n", tr("Not played yet"));
	}

	return info;
}

/*****************************************************************************
 * cMediaContinueMenu
 ****************************************************************************/

/**
 * Create the menu of the started videos
 *
 * @param device     the device, which plays the video
 */
cMediaContinueMenu::cMediaContinueMenu(cOutputDevice *device)
	: cOsdMenu(tr("Continue watching")),
	  m_pDevice(device)
{
	Set();
}

/**
 * Get the started videos, which still exist
 *
 * @return           the paths, the last played first
 */
std::vector<std::string> cMediaContinueMenu::Videos(void)
{
	std::vector<std::string> paths;
	for (auto &entry : cMediaResume(cDrmDevicePlayer::ResumeFile()).Load()) {
		const char *path = entry.first.c_str();
		struct stat sb;
		if (IsMediaFile(path) && !IsAudioFile(path) && !IsPictureFile(path) && !cPlaylist::IsPlaylist(path) &&
		    stat(path, &sb) == 0 && S_ISREG(sb.st_mode))
			paths.push_back(entry.first);
	}

	return paths;
}

/**
 * Fill the menu
 */
void cMediaContinueMenu::Set(void)
{
	int current = Current();
	Clear();

	m_paths = Videos();
	cMediaProgress progress;
	for (const std::string &path : m_paths)
		Add(new cOsdItem((path.substr(path.find_last_of('/') + 1) + progress.Mark(path)).c_str()));

	SetCurrent(Get(std::min(current, Count() - 1)));
	if (m_paths.empty())
		SetHelp(nullptr);
	else
		SetHelp(tr("Button$Forget all"), nullptr, tr("Button$Forget"), trVDR("Button$Info"));
	Display();
}

/**
 * Handle a key
 *
 * @param key        the key
 * @return           the state of the menu
 */
eOSState cMediaContinueMenu::ProcessKey(eKeys key)
{
	eOSState state = cOsdMenu::ProcessKey(key);
	if (state != osUnknown || HasSubMenu())
		return state;

	int current = Current();
	if (current < 0 || current >= static_cast<int>(m_paths.size()))
		return state;

	switch (key) {
		case kOk:
		case kPlay:
			cDrmDeviceControl::StartFromMenu(m_paths[current].c_str(), m_pDevice);
			return osEnd;
		case kRed:
			if (Interface->Confirm(tr("Forget all started videos?"))) {
				cMediaResume(cDrmDevicePlayer::ResumeFile()).Delete(m_paths);
				cMediaResume(cDrmDevicePlayer::DurationFile()).Delete(m_paths);
				Set();
			}
			return osContinue;
		case kYellow:
			cMediaResume(cDrmDevicePlayer::ResumeFile()).Delete(m_paths[current]);
			cMediaResume(cDrmDevicePlayer::DurationFile()).Delete(m_paths[current]);
			Set();
			return osContinue;
		case kBlue:
			return AddSubMenu(new cMenuText(trVDR("Button$Info"), MediaInfo(m_paths[current]).c_str()));
		default:
			return state;
	}
}

/*****************************************************************************
 * cMediaCommandMenu
 ****************************************************************************/

/**
 * Create the commands of a file or folder
 *
 * @param path       the file or folder
 * @param device     the device, which plays a folder
 */
cMediaCommandMenu::cMediaCommandMenu(const std::string &path, cOutputDevice *device)
	: cOsdMenu(trVDR("Commands")),
	  m_path(path),
	  m_pDevice(device)
{
	Add(new cOsdItem(hk(tr("Add to a playlist")), osUser1));
	Add(new cOsdItem(hk(tr("New playlist")), osUser2));

	struct stat sb;
	if (stat(m_path.c_str(), &sb) == 0 && S_ISDIR(sb.st_mode)) {
		Add(new cOsdItem(hk(tr("Play the folder")), osUser3));
		Add(new cOsdItem(hk(tr("Play the folder in random order")), osUser4));
	}
	Add(new cOsdItem(hk(tr("Overview")), osUser5));
}

/**
 * Play the media files of the folder and its sub folders (a running replay is stopped)
 *
 * @param random     true: in random order, false: in the order of the folders
 *
 * @return           the state of the menu
 */
eOSState cMediaCommandMenu::PlayFolder(bool random)
{
	std::vector<std::string> files;
	CollectMediaFiles(m_path, files);
	if (files.empty()) {
		Skins.Message(mtError, tr("No media files found!"));
		return osContinue;
	}

	cDrmDeviceControl::StartFromMenu(m_path.c_str(), m_pDevice, true)->SetRandomPlay(random);

	return osEnd;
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
		case osUser3:
			return PlayFolder(false);
		case osUser4:
			return PlayFolder(true);
		case osUser5: {
			// a file shows the overview of its folder
			struct stat sb;
			bool folder = stat(m_path.c_str(), &sb) == 0 && S_ISDIR(sb.st_mode);
			cMediaplayerMenu::OpenOverview(folder ? m_path : m_path.substr(0, m_path.find_last_of('/')), m_path);
			return osEnd;
		}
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

/*****************************************************************************
 * cPlaylistEditMenu
 ****************************************************************************/

/**
 * Create the entries of a playlist
 *
 * @param path       path of the playlist
 * @param device     the device
 */
cPlaylistEditMenu::cPlaylistEditMenu(const std::string &path, cOutputDevice *device)
	: cOsdMenu(path.substr(path.find_last_of('/') + 1).c_str()),
	  m_path(path),
	  m_pDevice(device)
{
	Build(0);
}

/**
 * Show the entries of the playlist
 *
 * @param current    index of the selected entry
 */
void cPlaylistEditMenu::Build(int current)
{
	m_entries = cPlaylist::Read(m_path);

	Clear();
	for (const std::string &entry : m_entries)
		Add(new cOsdItem(cPlaylistEntry(entry).OsdItemString().c_str()));

	SetCurrent(Get(std::min(current, Count() - 1)));
	SetHelp(nullptr, trVDR("Button$Play"), trVDR("Button$Delete"), trVDR("Button$Info"));
	Display();
}

/**
 * Handle a key
 *
 * Ok and Green play the playlist from the selected entry, Yellow removes the
 * entry from the playlist and Blue shows its info.
 *
 * @param key        the key
 *
 * @return           the state of the menu (osEnd: the playlist is played)
 */
eOSState cPlaylistEditMenu::ProcessKey(eKeys key)
{
	eOSState state = cOsdMenu::ProcessKey(key);
	if (state != osUnknown || HasSubMenu())
		return state;

	int current = Current();
	if (current < 0 || current >= static_cast<int>(m_entries.size()))
		return state;

	switch (key) {
		case kOk:
		case kGreen:
			cDrmDeviceControl::StartFromMenu(m_path.c_str(), m_pDevice)->SetEntry(current);
			return osEnd;
		case kYellow:
			if (Interface->Confirm(tr("Remove the entry from the playlist?"))) {
				if (!cPlaylist::Remove(m_path, current))
					Skins.Message(mtError, tr("Can't write the playlist!"));
				Build(current);
			}
			return osContinue;
		case kBlue:
			return AddSubMenu(new cMenuText(trVDR("Button$Info"), MediaInfo(m_entries[current]).c_str()));
		default:
			return state;
	}
}
