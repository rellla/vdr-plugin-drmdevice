// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file mediaplayer.cpp
 * Mediaplayer
 *
 * This file defines all classes used for the integrated mediaplayer
 *    - cDrmDevicePlayer (cPlayer)
 *    - cDrmDeviceControl (cControl)
 *
 * @copyright 2020 zille.  All Rights Reserved.
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include <algorithm>
#include <cctype>
#include <cinttypes>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <utility>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
}

#include <vdr/config.h>
#include <vdr/i18n.h>
#include <vdr/menu.h>
#include <vdr/player.h>
#include <vdr/plugin.h>
#include <vdr/remux.h>
#include <vdr/skins.h>

#include "../audio.h"
#include "../device.h"
#include "../logger.h"
#include "../menu.h"
#include "../misc.h"
#include "mediamenu.h"
#include "mediaplayer.h"
#include "mediaplayermenu.h"
#include "mediaresume.h"
#include "playlist.h"

/**
 * @addtogroup mediaplayer
 * @{
 */
cDrmDeviceControl *cDrmDeviceControl::m_pControl = nullptr; ///< Control instance
cDrmDevicePlayer *cDrmDeviceControl::m_pPlayer = nullptr; //< Player instance
/** @} */

/*****************************************************************************
 * cPlaylistEntry
 ****************************************************************************/

/**
 * Builds the playlist entry from a file name
 *
 * @param path    full path name to the file
 */
cPlaylistEntry::cPlaylistEntry(const std::string &path)
	: m_path(path)
{
	m_file = m_path.substr(m_path.find_last_of("/") +1, std::string::npos);

	std::string subString = m_path.substr(0, m_path.find_last_of("/"));
	m_subFolder = subString.substr(subString.find_last_of("/") +1, std::string::npos);

	std::string folderString = m_path.substr(0, subString.find_last_of("/"));
	m_folder = folderString.substr(folderString.find_last_of("/") +1, std::string::npos);
}

/**
 * Compose a full-path-string for the OSD entry
 *
 * @return e.g. "folder - subfolder - file"
 */
std::string cPlaylistEntry::OsdItemString(void)
{
	return (m_folder + " - " + m_subFolder + " - " + m_file);
}

/**
 * Get the text of a repeat mode (help button of the playlist, message)
 *
 * @param mode       the repeat mode
 * @return           the text
 *
 * @ingroup mediaplayer
 */
const char *RepeatModeText(RepeatMode mode)
{
	switch (mode) {
		case RepeatMode::Playlist:
			return tr("Repeat: all");
		case RepeatMode::File:
			return tr("Repeat: file");
		default:
			return tr("Repeat: off");
	}
}

/*****************************************************************************
 * cDrmDevicePlayer (cPlayer mediaplayer)
 ****************************************************************************/

/**
 * Timebase of all packets sent to the device
 *
 * The device works with the 90kHz timebase of VDR's PES packets, e.g. the
 * renderer converts the frame pts to ms with it.
 *
 * @ingroup mediaplayer
 */
static constexpr AVRational PES_TIMEBASE = { 1, PTSTICKS };

/**
 * Pts of the start of a media file in the PES timebase
 *
 * The device handles negative pts as a pts wrap, so the pts of the packets
 * are moved by 10s. This keeps them positive, even if a stream starts a bit
 * before the start time of the file.
 *
 * @ingroup mediaplayer
 */
static constexpr int64_t MEDIA_START_PTS = 10LL * PTSTICKS;

/**
 * Convert the timestamps of a packet to the PES timebase
 *
 * @param pkt             packet to convert
 * @param timebase        timebase of the packet's stream
 * @param startTime       start time of the file (AV_TIME_BASE units)
 *
 * @ingroup mediaplayer
 */
static void RescaleToPesTimebase(AVPacket *pkt, AVRational timebase, int64_t startTime)
{
	av_packet_rescale_ts(pkt, timebase, PES_TIMEBASE);

	int64_t offset = MEDIA_START_PTS - av_rescale_q(startTime, AV_TIME_BASE_Q, PES_TIMEBASE);
	if (pkt->pts != AV_NOPTS_VALUE)
		pkt->pts += offset;
	if (pkt->dts != AV_NOPTS_VALUE)
		pkt->dts += offset;
}

/**
 * Check, if an audio codec is passed in a Dolby track
 *
 * Like in VDR, the formats, which can be passed through, are Dolby tracks.
 * They are preferred, if Setup.CurrentDolby is set.
 *
 * @param codecId         codec of the audio stream
 *
 * @ingroup mediaplayer
 */
static bool IsDolbyTrack(AVCodecID codecId)
{
	return codecId == AV_CODEC_ID_AC3 || codecId == AV_CODEC_ID_EAC3 ||
	       codecId == AV_CODEC_ID_TRUEHD || codecId == AV_CODEC_ID_DTS;
}

/**
 * Describe an audio stream for the track menu
 *
 * @param stream          audio stream
 * @return                e.g. "AC-3 5.1" or "AAC stereo - Commentary"
 *
 * @ingroup mediaplayer
 */
static std::string AudioTrackDescription(const AVStream *stream)
{
	const AVCodecParameters *par = stream->codecpar;
	std::string description;

	switch (par->codec_id) {
		case AV_CODEC_ID_AC3:    description = "AC-3"; break;
		case AV_CODEC_ID_EAC3:   description = "E-AC-3"; break;
		case AV_CODEC_ID_TRUEHD: description = "TrueHD"; break;
		case AV_CODEC_ID_DTS:    description = "DTS"; break;
		case AV_CODEC_ID_MP2:    description = "MP2"; break;
		case AV_CODEC_ID_MP3:    description = "MP3"; break;
		default: {
			const AVCodecDescriptor *desc = avcodec_descriptor_get(par->codec_id);
			description = desc ? desc->name : "?";
			std::transform(description.begin(), description.end(), description.begin(), ::toupper);
			break;
		}
	}

	switch (par->ch_layout.nb_channels) {
		case 0:  break;
		case 1:  description += " mono"; break;
		case 2:  description += " stereo"; break;
		case 6:  description += " 5.1"; break;
		case 8:  description += " 7.1"; break;
		default: description += " " + std::to_string(par->ch_layout.nb_channels) + "ch"; break;
	}

	const AVDictionaryEntry *title = av_dict_get(stream->metadata, "title", nullptr, 0);
	if (title && *title->value)
		description += std::string(" - ") + title->value;

	return description;
}

/**
 * Get the language of a stream
 *
 * @param stream          the stream
 * @return                ISO 639-2 language code or an empty string
 *
 * @ingroup mediaplayer
 */
static const char *StreamLanguage(const AVStream *stream)
{
	const AVDictionaryEntry *language = av_dict_get(stream->metadata, "language", nullptr, 0);

	return language && strcmp(language->value, "und") ? language->value : "";
}

/**
 * Check, if a stream contains text or bitmap subtitles, which can be shown
 *
 * @param stream          the stream
 *
 * @ingroup mediaplayer
 */
static bool IsShownSubtitle(const AVStream *stream)
{
	if (stream->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE)
		return false;

	const AVCodecDescriptor *desc = avcodec_descriptor_get(stream->codecpar->codec_id);

	return desc && (desc->props & (AV_CODEC_PROP_TEXT_SUB | AV_CODEC_PROP_BITMAP_SUB)) && avcodec_find_decoder(stream->codecpar->codec_id);
}

/**
 * Describe a subtitle stream for the track menu
 *
 * @param stream          subtitle stream
 * @return                the title of the stream or the codec
 *
 * @ingroup mediaplayer
 */
static std::string SubtitleTrackDescription(const AVStream *stream)
{
	const AVDictionaryEntry *title = av_dict_get(stream->metadata, "title", nullptr, 0);
	if (title && *title->value)
		return title->value;

	const AVCodecDescriptor *desc = avcodec_descriptor_get(stream->codecpar->codec_id);
	std::string description = desc ? desc->name : "";
	if (stream->disposition & AV_DISPOSITION_FORCED)
		description += " (forced)";

	return description;
}

/**
 * Check, if a source is a stream on a server (e.g. http://...)
 *
 * @param source          file or url
 *
 * @ingroup mediaplayer
 */
static bool IsUrl(const char *source)
{
	return strstr(source, "://") != nullptr;
}

/**
 * Set the options of a stream from a web server
 *
 * The connection is opened again after a network error or a disconnect (also
 * of a stream without a size, e.g. a web radio). Other protocols ignore the
 * options.
 *
 * @param options         options of avformat_open_input()
 * @param source          file or url
 *
 * @ingroup mediaplayer
 */
static void SetHttpOptions(AVDictionary **options, const char *source)
{
	if (strncasecmp(source, "http", 4))
		return;

	av_dict_set(options, "reconnect", "1", 0);
	av_dict_set(options, "reconnect_streamed", "1", 0);
	av_dict_set(options, "reconnect_on_network_error", "1", 0);
	av_dict_set(options, "reconnect_delay_max", "5", 0);
}

/**
 * Check, if a local m3u/m3u8 file is a HLS manifest
 *
 * A HLS manifest contains HLS tags (\#EXT-X-...), a playlist only lists files.
 *
 * @param path            local m3u/m3u8 file
 *
 * @ingroup mediaplayer
 */
static bool IsHlsManifest(const char *path)
{
	std::ifstream file(path);
	std::string line;

	while (std::getline(file, line)) {
		if (!line.compare(0, 7, "#EXT-X-"))
			return true;
	}

	return false;
}

/**
 * Check, if a file is a part of a VDR recording (e.g. 001.vdr or 00001.ts)
 *
 * @param name            file name (with or without the path)
 *
 * @return                true for a part of a PES recording (3 digits, .vdr) or a TS recording (5 digits, .ts)
 *
 * @ingroup mediaplayer
 */
bool IsRecordingPart(const char *name)
{
	const char *file = strrchr(name, '/');
	file = file ? file + 1 : name;

	const char *extension = strchr(file, '.');
	if (!extension)
		return false;

	size_t digits = extension - file;
	if (strspn(file, "0123456789") != digits)
		return false;

	return (digits == 3 && !strcasecmp(extension, ".vdr")) || (digits == 5 && !strcasecmp(extension, ".ts"));
}

/**
 * Test if a file name has one of the given extensions (case insensitive)
 *
 * @param name        file name
 * @param extensions  extensions without the dot
 * @return            true, if the extension of the name is in the list
 *
 * @ingroup mediaplayer
 */
template<size_t N>
static bool HasExtension(const char *name, const char *const (&extensions)[N])
{
	const char *extension = strrchr(name, '.');
	if (!extension)
		return false;

	for (const char *known : extensions) {
		if (!strcasecmp(extension + 1, known))
			return true;
	}

	return false;
}

/**
 * Get a tag of a media file (e.g. the title of a music file)
 *
 * The tag is searched in the file and in its first audio stream (e.g. ogg).
 *
 * @param format      format context of the file
 * @param key         name of the tag (e.g. "title", "artist", "album")
 * @return            the value (nullptr, if there is none)
 *
 * @ingroup mediaplayer
 */
const char *MediaTag(const AVFormatContext *format, const char *key)
{
	const AVDictionaryEntry *tag = av_dict_get(format->metadata, key, nullptr, 0);

	for (unsigned int i = 0; !tag && i < format->nb_streams; i++) {
		if (format->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
			tag = av_dict_get(format->streams[i]->metadata, key, nullptr, 0);
			break;
		}
	}

	return tag && *tag->value ? tag->value : nullptr;
}

/**
 * Get the rotation of a video stream (e.g. of a mobile phone)
 *
 * @param stream      the video stream
 * @return            clockwise rotation, which shows it upright: 0, 90, 180 or 270
 *
 * @ingroup mediaplayer
 */
static int StreamRotation(const AVStream *stream)
{
	const int32_t *matrix = nullptr;
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(60, 29, 100)
	const AVPacketSideData *sd = av_packet_side_data_get(stream->codecpar->coded_side_data, stream->codecpar->nb_coded_side_data,
	                                                     AV_PKT_DATA_DISPLAYMATRIX);
	if (sd && sd->size >= 9 * sizeof(int32_t))
		matrix = reinterpret_cast<const int32_t *>(sd->data);
#else
	matrix = reinterpret_cast<const int32_t *>(av_stream_get_side_data(stream, AV_PKT_DATA_DISPLAYMATRIX, nullptr));
#endif
	if (!matrix)
		return 0;

	double angle = av_display_rotation_get(matrix);    // counterclockwise
	if (std::isnan(angle))
		return 0;

	int degrees = ((int)lround(-angle) % 360 + 360) % 360;
	return degrees % 90 ? 0 : degrees;
}

/**
 * Check, if a file is a picture (by its extension)
 *
 * A picture is shown until the replay is stopped or the next file is selected.
 *
 * @param name        file name
 *
 * @ingroup mediaplayer
 */
bool IsPictureFile(const char *name)
{
	static const char *const extensions[] = {
		"bmp", "gif", "jpeg", "jpg", "png", "tif", "tiff", "webp",
	};

	return HasExtension(name, extensions);
}

/**
 * Get the media files of a local folder and its sub folders
 *
 * @param path        full path
 * @return            the media files (empty, if the path isn't a folder)
 *
 * @ingroup mediaplayer
 */
static std::vector<std::string> FolderMediaFiles(const char *path)
{
	std::vector<std::string> files;
	struct stat sb;

	if (path[0] == '/' && stat(path, &sb) == 0 && S_ISDIR(sb.st_mode))
		CollectMediaFiles(path, files);

	return files;
}

/**
 * Check, if a file is a music file (by its extension)
 *
 * A music file plays the music files of its folder.
 *
 * @param name        file name
 *
 * @ingroup mediaplayer
 */
bool IsAudioFile(const char *name)
{
	static const char *const extensions[] = {
		"aac", "ac3", "dts", "flac", "m4a", "mka", "mp2", "mp3", "oga", "ogg", "opus", "wav", "wma",
	};

	return HasExtension(name, extensions);
}

/**
 * Check, if a file is a media file (by its extension)
 *
 * @param name        file name
 *
 * @ingroup mediaplayer
 */
bool IsMediaFile(const char *name)
{
	static const char *const extensions[] = {
		// video
		"avi", "flv", "m2ts", "m4v", "mkv", "mov", "mp4", "mpeg", "mpg", "mts", "ts", "vob", "webm", "wmv",
		// playlists
		"m3u", "m3u8",
	};

	return IsRecordingPart(name) || HasExtension(name, extensions) || IsAudioFile(name) || IsPictureFile(name);
}

/**
 * Get the url, which plays a recording from a part to its end
 *
 * The parts of a recording are played together with FFmpeg's concat protocol,
 * so the replay continues with the next part and the whole rest of the
 * recording can be positioned.
 *
 * @param path            path of a local file
 *
 * @return                "concat:<part>|<next part>|...", the path, if it isn't a part with further parts
 *
 * @ingroup mediaplayer
 */
std::string RecordingUrl(const std::string &path)
{
	if (!IsRecordingPart(path.c_str()))
		return path;

	size_t slash = path.find_last_of('/');
	std::string folder = path.substr(0, slash + 1);
	std::string file = path.substr(slash + 1);
	size_t digits = file.find('.');
	std::string extension = file.substr(digits);

	std::string url = path;
	for (int number = atoi(file.c_str()) + 1; ; number++) {
		std::string part = folder + *cString::sprintf("%0*d%s", static_cast<int>(digits), number, extension.c_str());
		if (access(part.c_str(), R_OK))
			break;
		url += "|" + part;
	}

	return url == path ? path : "concat:" + url;
}

/**
 * Check, if the source is a m3u playlist, which the mediaplayer plays
 *
 * A m3u/m3u8 file on a server or with HLS tags is a HLS stream, which is
 * played by FFmpeg.
 *
 * @param source          file or playlist to be played
 *
 * @ingroup mediaplayer
 */
static bool IsM3UPlaylist(const char *source)
{
	return cPlaylist::IsPlaylist(source) && !IsUrl(source) && !IsHlsManifest(source);
}

/**
 * Trick speeds (like cDvbPlayer)
 *
 * Negative values are slow motion, positive values fast forward/backward.
 */
const int cDrmDevicePlayer::SPEEDS[] = { 0, -2, -4, -8, 1, 2, 4, 12, 0 };

/**
 * Minimum distance of the frames in fast forward/backward mode
 *
 * Like in cDvbPlayer, the next frame is the next I-frame, which is at
 * least this distance away.
 *
 * @ingroup mediaplayer
 */
static constexpr int64_t TRICK_STEP_MS = 400;

/**
 * Number of seconds to wait at the begin/end of a file, if the device
 * doesn't play the last frame (like in cDvbPlayer)
 *
 * @ingroup mediaplayer
 */
static constexpr int MAX_STUCK_AT_EOF_MS = 3000;

/**
 * Number of seconds to back up when resuming an interrupted replay (like cDvbPlayer)
 *
 * @ingroup mediaplayer
 */
static constexpr int64_t RESUME_BACKUP_MS = 10000;

/**
 * Seconds to stay off the end of a file with the time search (like cReplayControl) and the Next key
 *
 * @ingroup mediaplayer
 */
static constexpr int STAY_SECONDS_OFF_END = 10;

/**
 * Position in ms, from which the Prev key goes to the start of the file (before: to the previous entry)
 *
 * @ingroup mediaplayer
 */
static constexpr int64_t PREV_RESTART_MS = 3000;

/**
 * Bytes, which are read from a ts file to find the stream parameters
 *
 * @ingroup mediaplayer
 */
static constexpr int64_t TS_PROBE_SIZE = 2 * 1024 * 1024;

/**
 * Time in us, which is read from a ts file to find the stream parameters
 *
 * @ingroup mediaplayer
 */
static constexpr int64_t TS_ANALYZE_DURATION_US = 1000000;

/**
 * Time in ms before a chapter, which still belongs to it after a jump to the chapter
 *
 * The replay starts at the I-frame before the chapter.
 *
 * @ingroup mediaplayer
 */
static constexpr int64_t CHAPTER_JUMP_TOLERANCE_MS = 10000;

/**
 * Number of pictures, whose rotation is stored
 *
 * @ingroup mediaplayer
 */
static constexpr size_t MAX_ROTATIONS = 1000;

/**
 * Create a new player for a file or playlist
 *
 * @param url             file or playlist to be played
 * @param device          pointer to device
 * @param fromStart       true: play the (first) file from the start, false: continue at the stored position
 */
cDrmDevicePlayer::cDrmDevicePlayer(const char *url, cOutputDevice *device, bool fromStart)
	: cPlayer(pmAudioVideo),
	  cThread("drmdev player"),
	  m_pDevice(device),
	  m_fromStart(fromStart),
	  m_resumeFile(ResumeFile()),
	  m_durationFile(DurationFile()),
	  m_watchedFile(WatchedFile()),
	  m_rotationFile(RotationFile())
{
	m_pSource = (char *) malloc(1 + strlen(url));
	strcpy(m_pSource, url);
	m_pDevice->SetMediaplayerActive(true);    // selects the display mode, when the player is attached

	m_isPlaylist = IsM3UPlaylist(m_pSource);
	if (m_isPlaylist) {
		ReadPlaylist(m_pSource);
		m_pCurrentEntry = m_pFirstEntry;
		m_slideshow = true;
		m_resumePlaylist = m_pSource[0] == '/';
		if (m_resumePlaylist && !fromStart)
			m_pCurrentEntry = PlaylistEntry(cMediaResume(m_resumeFile).Get(m_pSource) - 1);
	} else if (IsPictureFile(m_pSource) && m_pSource[0] == '/')
		ReadFolder(m_pSource, IsPictureFile);    // sets m_isPlaylist and m_pCurrentEntry, if the folder has more pictures
	else if (IsAudioFile(m_pSource) && m_pSource[0] == '/')
		ReadFolder(m_pSource, IsAudioFile);
	else if (std::vector<std::string> files = FolderMediaFiles(m_pSource); !files.empty()) {
		// a folder plays its media files and the ones of its sub folders
		SetEntries(files);
		m_isPlaylist = true;
		m_pCurrentEntry = m_pFirstEntry;
	} else
		m_pFirstEntry = m_pCurrentEntry = nullptr;

	// the last random play and repeat mode (not for the pictures of a folder, a repeated picture would stop the slideshow)
	if (!IsPictureFile(m_pSource)) {
		m_random = m_pDevice->Config()->ConfigMediaplayerRandom;
		m_repeat = static_cast<RepeatMode>(m_pDevice->Config()->ConfigMediaplayerRepeat);
	}
	SetOrder();

	LOGDEBUG2(L_MEDIA, "mediaplayer: %s: player started", __FUNCTION__);
}

cDrmDevicePlayer::~cDrmDevicePlayer()
{
	// stop the player thread before freeing the data it uses
	m_stopFile = true;
	Cancel(3);
	Detach();
	m_pDevice->SetMediaplayerActive(false);
	m_pDevice->SetPictureRotation(0);
	m_pDevice->SetVideoRotation(0);
	m_pDevice->SetPictureZoom(0, 0, 0);
	CloseFile();
	CloseMusic();
	free(m_pSource);

	while (m_pFirstEntry) {
		cPlaylistEntry *entry = m_pFirstEntry;
		m_pFirstEntry = entry->GetNextEntry();
		delete entry;
		m_entries--;
	}

	LOGDEBUG2(L_MEDIA, "mediaplayer: %s: player stopped", __FUNCTION__);
}

/**
 * Start or stop the player thread
 *
 * Called right after the player has been attached or before it gets detached
 *
 * @param on         true starts the player, false stops it
 */
void cDrmDevicePlayer::Activate(bool on)
{
	LOGDEBUG2(L_MEDIA, "mediaplayer: %s: %s", __FUNCTION__, on ? "On" : "Off");
	if (on)
		Start();
	else {
		m_stopFile = true;
		Cancel(3);
	}
}

/**
 * Main thread action
 *
 * Plays the file or all files of the playlist.
 */
void cDrmDevicePlayer::Action(void)
{
	LOGDEBUG2(L_MEDIA, "mediaplayer: %s:", __FUNCTION__);
	m_noModify = false;

	if (m_isPlaylist) {
		int failed = 0;    // files in a row, which couldn't be played (a repeated playlist would never end)
		while (m_pCurrentEntry && Running() && failed < m_entries) {
			const std::string path = m_pCurrentEntry.load()->GetPath();
			failed = PlayFile(path.c_str()) ? 0 : failed + 1;
			if (failed == 1)    // only the first one of several files in a row
				ReportUnplayableFile(path.c_str());
			if (!Running())
				break;    // the stopped entry is stored below

			// the rotated picture is shown again (unless another entry was selected)
			if (m_replayFile.exchange(false) && !m_noModify)
				continue;

			m_rotation = 0;
			if (!m_noModify)
				SetCurrentEntry(m_repeat == RepeatMode::File ? m_pCurrentEntry.load() : NextOrderEntry());
			m_noModify = false;
		}

		// a stopped playlist continues with its entry next time
		if (m_resumePlaylist) {
			cMediaResume resume(m_resumeFile);
			if (m_pCurrentEntry)
				resume.Store(m_pSource, PlaylistIndex(m_pCurrentEntry) + 1);
			else
				resume.Delete(m_pSource);
		}
	} else {
		bool played;
		while ((played = PlayFile(m_pSource)) && m_replayFile.exchange(false) && Running())
			;
		if (!played)
			ReportUnplayableFile(m_pSource);
	}

	if (Running() && cDrmDeviceControl::Control())
		cDrmDeviceControl::Control()->Close();
}

/**
 * Read the playlist file
 *
 * @param playlist       full path to the playlist
 */
void cDrmDevicePlayer::ReadPlaylist(const char *playlist)
{
	SetEntries(cPlaylist::Read(playlist));
}

/**
 * Play the files of the folder of a file like a playlist
 *
 * The pictures of a folder are a slideshow, the music files are played one
 * after the other. The files are sorted like in the file menu and the
 * playlist starts with the given file. A single file isn't a playlist.
 *
 * @param file           full path to the file
 * @param isType         checks, if a file of the folder belongs to the playlist
 */
void cDrmDevicePlayer::ReadFolder(const char *file, bool (*isType)(const char *))
{
	std::string path = file;
	std::string folder = path.substr(0, path.find_last_of('/'));
	std::vector<std::string> paths;

	for (const sFolderEntry &entry : ReadFolderEntries(folder, m_pDevice->Config()->ConfigMediaplayerSortByDate)) {
		if (!entry.isFolder && isType(entry.name.c_str()))
			paths.push_back(folder + "/" + entry.name);
	}

	if (paths.size() < 2 || std::find(paths.begin(), paths.end(), path) == paths.end())
		return;

	SetEntries(paths);
	m_isPlaylist = true;
	m_pCurrentEntry = m_pFirstEntry;
	while (m_pCurrentEntry.load()->GetPath() != path)
		m_pCurrentEntry = m_pCurrentEntry.load()->GetNextEntry();
}

/**
 * Create the playlist entries
 *
 * @param paths          files of the playlist
 */
void cDrmDevicePlayer::SetEntries(const std::vector<std::string> &paths)
{
	cPlaylistEntry *lastEntry = nullptr;
	m_entries = 0;

	for (const std::string &path : paths) {
		cPlaylistEntry *entry = new cPlaylistEntry(path);

		if (!lastEntry)
			m_pFirstEntry = entry;
		else
			lastEntry->SetNextEntry(entry);

		lastEntry = entry;
		m_entries++;
	}
}

/**
 * Get an entry of the playlist
 *
 * @param index       index of the entry in the playlist
 * @return            the entry, the first one for an invalid index
 */
cPlaylistEntry *cDrmDevicePlayer::PlaylistEntry(int index)
{
	cPlaylistEntry *entry = m_pFirstEntry;

	for (int i = 0; i < index && entry && entry->GetNextEntry(); i++)
		entry = entry->GetNextEntry();

	return entry;
}

/**
 * Get the index of an entry in the playlist
 *
 * @param entry       the entry
 * @return            the index
 */
int cDrmDevicePlayer::PlaylistIndex(cPlaylistEntry *entry)
{
	int index = 0;

	for (cPlaylistEntry *e = m_pFirstEntry; e && e != entry; e = e->GetNextEntry())
		index++;

	return index;
}

/**
 * Get the number of the current entry of the playlist
 *
 * @param[out] count  number of entries
 * @return            number of the current entry, starting with 1 (0, if there is no playlist)
 */
int cDrmDevicePlayer::GetEntryNumber(int &count)
{
	cPlaylistEntry *entry = m_pCurrentEntry;
	count = m_entries;

	return entry ? PlaylistIndex(entry) + 1 : 0;
}

/**
 * Get the entry, which was played before the current one
 *
 * @return            the entry (nullptr, if there is none)
 */
cPlaylistEntry *cDrmDevicePlayer::GetPrevPlaylistEntry(void)
{
	return m_pCurrentEntry ? OrderEntry(-1) : nullptr;
}

/**
 * Get the entry, which is played after the current one
 *
 * @return            the entry (nullptr at the end and before a new random order)
 */
cPlaylistEntry *cDrmDevicePlayer::GetNextPlaylistEntry(void)
{
	if (!m_pCurrentEntry)
		return nullptr;
	if (m_repeat == RepeatMode::File)
		return m_pCurrentEntry;

	{
		std::lock_guard<std::mutex> lock(m_orderMutex);
		if (m_random && m_repeat == RepeatMode::Playlist && m_orderPos + 1 >= static_cast<int>(m_order.size()))
			return nullptr;    // shuffled again (see NextOrderEntry())
	}

	return OrderEntry(1);
}

/**
 * Set the play order of the playlist
 *
 * In random play, the entries are shuffled and the current entry comes first.
 * Otherwise they are played in the order of the playlist.
 */
void cDrmDevicePlayer::SetOrder(void)
{
	std::lock_guard<std::mutex> lock(m_orderMutex);
	cPlaylistEntry *current = m_pCurrentEntry;

	m_order.clear();
	for (cPlaylistEntry *entry = m_pFirstEntry; entry; entry = entry->GetNextEntry()) {
		if (!m_random || entry != current)
			m_order.push_back(entry);
	}

	if (m_random) {
		std::shuffle(m_order.begin(), m_order.end(), m_randomGenerator);
		if (current)
			m_order.insert(m_order.begin(), current);
	}

	auto it = std::find(m_order.begin(), m_order.end(), current);
	m_orderPos = it != m_order.end() ? it - m_order.begin() : 0;
}

/**
 * Get an entry of the play order relative to the current entry
 *
 * @param step        1: the next entry, -1: the previous entry
 * @return            the entry (nullptr, if there is none)
 */
cPlaylistEntry *cDrmDevicePlayer::OrderEntry(int step)
{
	std::lock_guard<std::mutex> lock(m_orderMutex);
	int size = m_order.size();
	int pos = m_orderPos + step;

	if (m_repeat == RepeatMode::Playlist && size)
		pos = (pos + size) % size;
	if (pos < 0 || pos >= size)
		return nullptr;

	return m_order[pos];
}

/**
 * Get the entry, which is played after the current one
 *
 * A repeated playlist starts again, in random play with a new order.
 *
 * @return            the entry (nullptr at the end of the playlist)
 */
cPlaylistEntry *cDrmDevicePlayer::NextOrderEntry(void)
{
	{
		std::lock_guard<std::mutex> lock(m_orderMutex);
		if (m_random && m_repeat == RepeatMode::Playlist && m_orderPos + 1 >= static_cast<int>(m_order.size())) {
			std::shuffle(m_order.begin(), m_order.end(), m_randomGenerator);
			if (m_order.size() > 1 && m_order.front() == m_pCurrentEntry)
				std::swap(m_order.front(), m_order.back());    // not the same entry twice
			return m_order.empty() ? nullptr : m_order.front();
		}
	}

	return OrderEntry(1);
}

/**
 * Set the random play before the replay starts
 *
 * The random play starts with a random entry.
 *
 * @param random      true: random play, false: the order of the playlist
 */
void cDrmDevicePlayer::SetRandomPlay(bool random)
{
	m_random = random;
	if (random && m_entries > 1) {
		std::uniform_int_distribution<int> dist(0, m_entries - 1);
		m_pCurrentEntry = PlaylistEntry(dist(m_randomGenerator));
	}
	SetOrder();
}

/**
 * Store the random play and the repeat mode for the next playlists
 *
 * Only in the main thread (setup.conf).
 */
void cDrmDevicePlayer::StorePlayMode(void)
{
	cDeviceConfig *config = m_pDevice->Config();
	config->ConfigMediaplayerRandom = m_random;
	config->ConfigMediaplayerRepeat = static_cast<int>(m_repeat.load());

	if (cPlugin *plugin = cPluginManager::GetPlugin(PLUGIN_NAME_I18N)) {
		plugin->SetupStore("MediaplayerRandom", config->ConfigMediaplayerRandom);
		plugin->SetupStore("MediaplayerRepeat", config->ConfigMediaplayerRepeat);
	}
}

/**
 * Switch to the next repeat mode: off, playlist, file
 *
 * The mode is kept for the next playlists (only in the main thread).
 */
void cDrmDevicePlayer::NextRepeatMode(void)
{
	switch (m_repeat) {
		case RepeatMode::Off:
			m_repeat = RepeatMode::Playlist;
			break;
		case RepeatMode::Playlist:
			m_repeat = RepeatMode::File;
			break;
		default:
			m_repeat = RepeatMode::Off;
			break;
	}
	StorePlayMode();
}

/**
 * Set the current entry of the playlist
 *
 * @param entry       the entry (nullptr ends the playlist)
 */
void cDrmDevicePlayer::SetCurrentEntry(cPlaylistEntry *entry)
{
	std::lock_guard<std::mutex> lock(m_orderMutex);

	auto it = std::find(m_order.begin(), m_order.end(), entry);
	if (it != m_order.end())
		m_orderPos = it - m_order.begin();

	m_pCurrentEntry = entry;
}

/**
 * Stop the current file and continue with an entry of the playlist
 *
 * @param index       index of the entry in the playlist (menu item index cOsdMenu::Current())
 */
void cDrmDevicePlayer::SetEntry(int index)
{
	SetCurrentEntry(PlaylistEntry(index));
	m_noModify = true;
	m_stopFile = true;
}

/**
 * Toggle the random play of the playlist
 *
 * The random play is kept for the next playlists (only in the main thread).
 */
void cDrmDevicePlayer::ToggleRandomPlay(void)
{
	m_random = !m_random;
	SetOrder();
	StorePlayMode();
}

/**
 * Check, if the playlist has a next entry
 */
bool cDrmDevicePlayer::HasNextEntry(void)
{
	return m_pCurrentEntry && OrderEntry(1);
}

/**
 * Check, if the playlist has a previous entry
 */
bool cDrmDevicePlayer::HasPrevEntry(void)
{
	return m_pCurrentEntry && OrderEntry(-1);
}

/**
 * Stop the current file and continue with the next entry of the playlist
 *
 * Does nothing without a playlist.
 */
void cDrmDevicePlayer::NextEntry(void)
{
	if (!m_pCurrentEntry)
		return;

	SetCurrentEntry(NextOrderEntry());
	m_noModify = true;
	m_stopFile = true;
}

/**
 * Stop the current file and continue with the previous entry of the playlist
 *
 * The first entry is played again. Does nothing without a playlist.
 */
void cDrmDevicePlayer::PrevEntry(void)
{
	if (!m_pCurrentEntry)
		return;

	cPlaylistEntry *entry = OrderEntry(-1);
	SetCurrentEntry(entry ? entry : m_pCurrentEntry.load());
	m_noModify = true;
	m_stopFile = true;
}

/**
 * Get the position for the chapter keys
 *
 * After a jump to a chapter, the replay starts at the I-frame before it, which
 * counts as the start of the chapter.
 *
 * @return            position in ms (0, if the file isn't seekable)
 */
int64_t cDrmDevicePlayer::ChapterPositionMs(void)
{
	if (!m_seekable)
		return 0;

	LOCK_THREAD;
	int64_t positionMs = GetPositionMs();
	if (positionMs < m_chapterJumpMs && positionMs > m_chapterJumpMs - CHAPTER_JUMP_TOLERANCE_MS)
		return m_chapterJumpMs;

	return positionMs;
}

/**
 * Jump to a chapter
 *
 * @param startMs     start of the chapter in ms
 */
void cDrmDevicePlayer::GotoChapter(int64_t startMs)
{
	Goto(startMs / 1000);
	m_chapterJumpMs = startMs;
}

/**
 * Go to the start of the chapter or file, at the start to the previous chapter
 *
 * @retval false      at the start of the file or of the first chapter
 */
bool cDrmDevicePlayer::PrevChapter(void)
{
	std::vector<int64_t> chapters = GetChapters();
	int64_t positionMs = ChapterPositionMs();

	// the start of the current chapter (or of the file before the first chapter)
	auto next = std::upper_bound(chapters.begin(), chapters.end(), positionMs);
	int64_t startMs = next != chapters.begin() ? *(next - 1) : 0;

	if (positionMs - startMs >= PREV_RESTART_MS)
		GotoChapter(startMs);
	else if (next - chapters.begin() >= 2)
		GotoChapter(*(next - 2));
	else
		return false;

	return true;
}

/**
 * Go to the next chapter
 *
 * @retval false      after the last chapter
 */
bool cDrmDevicePlayer::NextChapter(void)
{
	if (!m_seekable)
		return false;

	std::vector<int64_t> chapters = GetChapters();
	auto next = std::upper_bound(chapters.begin(), chapters.end(), ChapterPositionMs());
	if (next == chapters.end())
		return false;

	GotoChapter(*next);
	return true;
}

/**
 * Go to the start of the chapter or file, at the start to the previous chapter or entry of the playlist (like a CD player)
 */
void cDrmDevicePlayer::StartOrPrevEntry(void)
{
	if (PrevChapter())
		return;

	if (m_pCurrentEntry)
		PrevEntry();
	else
		Goto(0);
}

/**
 * Continue with the next chapter or entry of the playlist, without one go shortly before the end of the file
 */
void cDrmDevicePlayer::NextEntryOrEnd(void)
{
	if (NextChapter())
		return;

	if (HasNextEntry() || !m_seekable || m_durationMs <= 0)
		NextEntry();
	else
		Goto(std::max<int64_t>(m_durationMs / 1000 - STAY_SECONDS_OFF_END, 0));
}

/**
 * Continue with the previous entry of the playlist, if there is one
 */
void cDrmDevicePlayer::SkipToPrevEntry(void)
{
	if (HasPrevEntry())
		PrevEntry();
}

/**
 * Continue with the next entry of the playlist, if there is one
 */
void cDrmDevicePlayer::SkipToNextEntry(void)
{
	if (HasNextEntry())
		NextEntry();
}

/**
 * Show a message, that a file can't be played
 *
 * A playlist continues with the next file.
 *
 * @param url         the file
 */
void cDrmDevicePlayer::ReportUnplayableFile(const char *url)
{
	if (!Running())
		return;

	const char *name = strrchr(url, '/');
	Skins.QueueMessage(mtError, *cString::sprintf(tr("Can't play %s"), name ? name + 1 : url));
}

/**
 * Rotate the shown picture or the video by 90 degrees
 *
 * The rotation of a local picture is stored, so it is shown rotated next time.
 * The video is rotated by the gpu from the next frame on.
 *
 * @param clockwise   true: clockwise, false: counterclockwise
 */
void cDrmDevicePlayer::Rotate(bool clockwise)
{
	if (!m_picture) {
		int rotation = m_videoRotation;
		if (rotation >= 0) {
			m_videoRotation = (rotation + (clockwise ? 90 : 270)) % 360;
			m_pDevice->SetVideoRotation(m_videoRotation);
		}
		return;
	}

	m_rotation = (m_rotation + (clockwise ? 90 : 270)) % 360;

	std::string title, path;
	GetFile(title, path);
	if (!path.empty() && path[0] == '/')
		cMediaResume(m_rotationFile, MAX_ROTATIONS).Store(path, m_rotation);
	m_replayFile = true;
	m_stopFile = true;
}

/**
 * Switch the automatic rotation of the videos on or off
 *
 * The current video is shown upright or unrotated, the setting is kept for
 * the next videos (only in the main thread).
 *
 * @return            true, if the automatic rotation is on now
 */
bool cDrmDevicePlayer::ToggleAutoRotation(void)
{
	cDeviceConfig *config = m_pDevice->Config();
	config->ConfigMediaplayerRotateVideos = !config->ConfigMediaplayerRotateVideos;
	if (cPlugin *plugin = cPluginManager::GetPlugin(PLUGIN_NAME_I18N))
		plugin->SetupStore("MediaplayerRotateVideos", config->ConfigMediaplayerRotateVideos);

	if (m_videoRotation >= 0) {
		m_videoRotation = config->ConfigMediaplayerRotateVideos ? m_streamRotation.load() : 0;
		m_pDevice->SetVideoRotation(m_videoRotation);
	}

	return config->ConfigMediaplayerRotateVideos;
}

/**
 * Get the chapters of the current file
 *
 * @return            the start positions of the chapters in ms
 */
std::vector<int64_t> cDrmDevicePlayer::GetChapters(void)
{
	std::lock_guard<std::mutex> lock(m_fileMutex);

	return m_chapters;
}

/**
 * Get the current file
 *
 * @param[out] title     title of the file
 * @param[out] path      path of the file
 * @return               number of the file, which changes with every new file (0, if none was played yet)
 */
int cDrmDevicePlayer::GetFile(std::string &title, std::string &path)
{
	std::lock_guard<std::mutex> lock(m_fileMutex);
	title = m_fileTitle;
	path = m_filePath;

	return m_fileNumber;
}

/*****************************************************************************
 * cDrmDevicePlayer - file handling and feeding
 ****************************************************************************/

/**
 * Open a file and the decoders for its streams
 *
 * @param url       file to open
 * @retval true     the file was opened
 * @retval false    the file can't be played
 */
bool cDrmDevicePlayer::OpenFile(const char *url)
{
	const AVCodec *videoCodec;
	AVFormatContext *format = avformat_alloc_context();
	AVDictionary *options = nullptr;

	// the segments of a local HLS manifest may be on a server
	if (!IsUrl(url) && strcasestr(url, ".M3U"))
		av_dict_set(&options, "protocol_whitelist", "file,http,https,tcp,tls,crypto,data", 0);

	// the parts of a recording are played together
	std::string source = RecordingUrl(url);
	SetHttpOptions(&options, source.c_str());
	int err = avformat_open_input(&format, source.c_str(), nullptr, &options);
	av_dict_free(&options);
	if (err != 0) {
		LOGERROR("mediaplayer: %s: Could not open file '%s': %s", __FUNCTION__, url, av_err2str(err));
		return false;
	}
#ifdef MEDIA_DEBUG
	av_dump_format(format, -1, url, 0);
#endif
	// A ts file has no header: FFmpeg reads up to 5 s (5 MB) to find the stream parameters, and
	// a DVB subtitle never gets them all. Over a network share, the start takes long.
	if (!strcmp(format->iformat->name, "mpegts") && !IsUrl(url)) {
		format->probesize = TS_PROBE_SIZE;
		format->max_analyze_duration = TS_ANALYZE_DURATION_US;
	}

	if (avformat_find_stream_info(format, nullptr) < 0) {
		LOGERROR("mediaplayer: %s: Could not retrieve stream info from file '%s'", __FUNCTION__, url);
		avformat_close_input(&format);
		return false;
	}

	bool hasAudio = false;
	for (unsigned int i = 0; i < format->nb_streams; i++)
		hasAudio |= format->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO;

	int videoIdx = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, &videoCodec, 0);

	// e.g. the cover art of a mp3 file is no video
	int coverIdx = -1;
	if (videoIdx >= 0 && (format->streams[videoIdx]->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
		coverIdx = videoIdx;
		videoIdx = -1;
	}

	if (!hasAudio && videoIdx < 0) {
		LOGERROR("mediaplayer: %s: no audio or video stream in file '%s'", __FUNCTION__, url);
		avformat_close_input(&format);
		return false;
	}

	if (videoIdx < 0)
		LOGDEBUG2(L_MEDIA, "mediaplayer: %s: stream does not seem to contain video", __FUNCTION__);

	LOCK_THREAD;

	m_externalSubtitles = ReadExternalSubtitles(url);

	// VDR may select the tracks already while they are added
	m_requestedAudioIdx = NO_TRACK_REQUEST;
	m_requestedSubtitleIdx = NO_TRACK_REQUEST;
	m_resyncAfterPause = false;
	int audioIdx = AddTracks(format);

	m_pFormat = format;
	m_audioIdx = audioIdx;
	m_videoIdx = videoIdx;
	m_startTime = format->start_time != AV_NOPTS_VALUE ? format->start_time : 0;
	m_durationMs = format->duration > 0 ? format->duration / (AV_TIME_BASE / 1000) : 0;
	// a HLS stream with a duration (no live stream) is seekable by the demuxer
	m_seekable = (format->pb && (format->pb->seekable & AVIO_SEEKABLE_NORMAL)) ||
	             (format->duration > 0 && !strcmp(format->iformat->name, "hls"));

	m_fps = DEFAULTFRAMESPERSECOND;
	if (videoIdx >= 0) {
		AVRational rate = format->streams[videoIdx]->avg_frame_rate;
		if (!rate.num || !rate.den)
			rate = format->streams[videoIdx]->r_frame_rate;
		if (rate.num && rate.den && av_q2d(rate) > 1 && av_q2d(rate) < 200)
			m_fps = av_q2d(rate);
	}

	// a new file starts in normal play mode
	m_playMode = pmPlay;
	m_playDir = pdForward;
	m_trickSpeed = NORMAL_SPEED;
	m_seekMs = -1;
	m_stillPending = false;
	m_trickMs = 0;
	m_eof = m_bof = false;
	m_stuckPositionMs = -1;
	m_positionMs = 0;

	// the music continues with the next picture
	bool keepMusic = m_musicStarted && videoIdx >= 0 && IsPictureFile(url);
	if (!keepMusic) {
		DeviceClear();
		m_musicStarted = false;
	}
	m_staleStc = m_pDevice->GetSTC();

	// audio, which can't be decoded, is dropped
	if (audioIdx >= 0 && !m_pDevice->SetAudioCodec(format->streams[audioIdx]->codecpar->codec_id,
	                                               format->streams[audioIdx]->codecpar, PES_TIMEBASE)) {
		LOGERROR("mediaplayer: %s: the audio of '%s' can't be decoded, play it without audio", __FUNCTION__, url);
		audioIdx = m_audioIdx = -1;
	}

	m_pDevice->SetMediaStreams(audioIdx >= 0 || keepMusic, videoIdx >= 0 && !keepMusic);

	// a picture is rotated by the filter, a video by the gpu (if it's built in)
	bool video = videoIdx >= 0 && !IsPictureFile(url) && m_pDevice->CanRotateVideo();
	m_streamRotation = video ? StreamRotation(format->streams[videoIdx]) : 0;
	m_videoRotation = !video ? -1 : m_pDevice->Config()->ConfigMediaplayerRotateVideos ? m_streamRotation.load() : 0;
	m_pDevice->SetVideoRotation(std::max(m_videoRotation.load(), 0));
	if (videoIdx >= 0)
		m_pDevice->SetVideoCodec(videoCodec->id, format->streams[videoIdx]->codecpar, PES_TIMEBASE);
	else
		OpenCover(format, coverIdx, url);

	UpdateStreamDiscards();

	std::vector<int64_t> chapters;
	for (unsigned int i = 0; i < format->nb_chapters; i++) {
		const AVChapter *chapter = format->chapters[i];
		chapters.push_back(std::max<int64_t>(av_rescale_q(chapter->start, chapter->time_base, {1, 1000}) - m_startTime / 1000, 0));
	}
	std::sort(chapters.begin(), chapters.end());
	m_chapterJumpMs = -1;

	std::lock_guard<std::mutex> lock(m_fileMutex);
	std::string path = url;
	m_chapters = chapters;
	m_fileNumber++;
	m_filePath = path;
	cPlaylistEntry *entry = m_pCurrentEntry;
	m_fileTitle = entry ? entry->OsdItemString() : path.substr(path.find_last_of('/') + 1);

	// a music file shows its artist and title
	const char *title = MediaTag(format, "title");
	const char *artist = MediaTag(format, "artist");
	if (videoIdx < 0 && title)
		m_fileTitle = artist ? std::string(artist) + " - " + title : title;

	return true;
}

/**
 * Tell VDR the audio tracks of a file and select one
 *
 * The audio track is selected like VDR does with the tracks of a recording:
 * the preferred audio language of the setup and, with Setup.CurrentDolby,
 * the Dolby tracks are preferred. Otherwise the default track of the file is
 * played. The user can select another track with the Audio key.
 *
 * @param format    format context of the file
 * @return          stream index of the selected audio track (-1, if none)
 */
int cDrmDevicePlayer::AddTracks(AVFormatContext *format)
{
	DeviceClrAvailableTracks();

	int numAudio = 0;
	int numDolby = 0;
	std::vector<std::pair<eTrackType, int>> tracks;           // track type and stream index

	for (unsigned int i = 0; i < format->nb_streams && i < 0xFFFF; i++) {
		AVStream *stream = format->streams[i];
		if (stream->codecpar->codec_type != AVMEDIA_TYPE_AUDIO)
			continue;

		bool dolby = IsDolbyTrack(stream->codecpar->codec_id);
		eTrackType type = dolby ? ttDolby : ttAudio;
		int index = dolby ? numDolby : numAudio;
		if (type + index > (dolby ? ttDolbyLast : ttAudioLast))
			continue;

		(dolby ? numDolby : numAudio)++;
		DeviceSetAvailableTrack(type, index, i + 1, StreamLanguage(stream), AudioTrackDescription(stream).c_str());
		tracks.emplace_back(eTrackType(type + index), i);
	}

	// VDR selects the subtitle track according to its subtitle setup
	int numSubtitles = 0;
	for (unsigned int i = 0; i < format->nb_streams && i < 0xFFFF && ttSubtitle + numSubtitles <= ttSubtitleLast; i++) {
		AVStream *stream = format->streams[i];
		if (IsShownSubtitle(stream))
			DeviceSetAvailableTrack(ttSubtitle, numSubtitles++, i + 1, StreamLanguage(stream), SubtitleTrackDescription(stream).c_str());
	}

	// the subtitles of a srt file get the id after the streams
	m_externalSubtitleIdx = -1;
	if (!m_externalSubtitles.empty() && format->nb_streams < 0xFFFF && ttSubtitle + numSubtitles <= ttSubtitleLast) {
		m_externalSubtitleIdx = format->nb_streams;
		DeviceSetAvailableTrack(ttSubtitle, numSubtitles++, m_externalSubtitleIdx + 1, "", "srt");
	}

	if (tracks.empty())
		return -1;

	// the default track of the file, if no language is preferred
	int audioIdx = av_find_best_stream(format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
	eTrackType selected = ttNone;
	for (auto &track : tracks) {
		if (track.second == audioIdx)
			selected = track.first;
	}
	if (selected == ttNone) {
		selected = tracks.front().first;
		audioIdx = tracks.front().second;
	}

	// like cDevice::EnsureAudioTrack()
	int languagePreference = -1;
	for (int pass = 0; pass < 2; pass++) {
		// with Setup.CurrentDolby the Dolby tracks are checked first, so they win at the same preference
		bool dolby = (pass == 0) == static_cast<bool>(Setup.CurrentDolby);
		for (auto &track : tracks) {
			if (IS_DOLBY_TRACK(track.first) != dolby)
				continue;
			if (I18nIsPreferredLanguage(Setup.AudioLanguages, StreamLanguage(format->streams[track.second]), languagePreference)) {
				selected = track.first;
				audioIdx = track.second;
			}
		}
	}

	DeviceSetCurrentAudioTrack(selected);
	LOGDEBUG2(L_MEDIA, "mediaplayer: %s: %zu audio tracks, play stream %d", __FUNCTION__, tracks.size(), audioIdx);

	return audioIdx;
}

/**
 * Let the demuxer drop the streams, which aren't played
 *
 * E.g. a HLS stream has variants with different bitrates, the demuxer only
 * loads the segments of the played variants then.
 *
 * Must be called with the thread lock.
 */
void cDrmDevicePlayer::UpdateStreamDiscards(void)
{
	for (unsigned int i = 0; i < m_pFormat->nb_streams; i++) {
		int idx = static_cast<int>(i);
		bool played = idx == m_audioIdx || idx == m_videoIdx || idx == m_subtitleIdx;
		m_pFormat->streams[i]->discard = played ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
	}
}

/**
 * Select the audio track (called by VDR, e.g. from the track menu)
 *
 * The track is switched by the player thread.
 *
 * @param type      track type
 * @param trackId   track (the id is the stream index + 1)
 */
void cDrmDevicePlayer::SetAudioTrack([[maybe_unused]] eTrackType type, const tTrackId *trackId)
{
	if (trackId && trackId->id)
		m_requestedAudioIdx = trackId->id - 1;
}

/**
 * Switch to the audio track, which the user selected
 *
 * In normal play mode the file is read again from the current position, so
 * the new track starts at once (like cDvbPlayer). In pause mode this is done,
 * when the playback continues.
 *
 * Must be called with the thread lock.
 */
void cDrmDevicePlayer::SwitchAudioTrack(void)
{
	int audioIdx = m_requestedAudioIdx.exchange(NO_TRACK_REQUEST);

	if (audioIdx == NO_TRACK_REQUEST || audioIdx == m_audioIdx || audioIdx < 0 ||
	    audioIdx >= static_cast<int>(m_pFormat->nb_streams) ||
	    m_pFormat->streams[audioIdx]->codecpar->codec_type != AVMEDIA_TYPE_AUDIO)
		return;

	LOGDEBUG2(L_MEDIA, "mediaplayer: %s: switch from stream %d to %d", __FUNCTION__, m_audioIdx, audioIdx);

	m_audioIdx = audioIdx;
	UpdateStreamDiscards();
	if (m_seekable && m_playMode == pmPlay)
		Empty();
	else if (m_seekable && m_playMode == pmPause)
		m_resyncAfterPause = true;
	else if (m_pPacket && m_pPacket->stream_index != m_videoIdx)
		av_packet_free(&m_pPacket);

	// audio, which can't be decoded, is dropped
	AVStream *stream = m_pFormat->streams[audioIdx];
	if (!m_pDevice->SetAudioCodec(stream->codecpar->codec_id, stream->codecpar, PES_TIMEBASE)) {
		LOGERROR("mediaplayer: %s: the audio track can't be decoded, play without audio", __FUNCTION__);
		m_audioIdx = -1;
		UpdateStreamDiscards();
		m_pDevice->SetMediaStreams(false, m_videoIdx >= 0);
	}
}

/**
 * Select the subtitle track (called by VDR, e.g. from the subtitle track menu)
 *
 * The track is switched by the player thread.
 *
 * @param type      track type (ttNone switches the subtitles off)
 * @param trackId   track (the id is the stream index + 1)
 */
void cDrmDevicePlayer::SetSubtitleTrack(eTrackType type, const tTrackId *trackId)
{
	m_requestedSubtitleIdx = IS_SUBTITLE_TRACK(type) && trackId && trackId->id ? trackId->id - 1 : -1;
}

/**
 * Close the subtitle decoder and hide the subtitles
 */
void cDrmDevicePlayer::CloseSubtitleDecoder(void)
{
	avcodec_free_context(&m_pSubtitleCtx);
	m_subtitleIdx = -1;
	m_subtitles.Clear();
}

/**
 * Switch to the subtitle track, which VDR or the user selected
 *
 * The subtitles of the new track are shown, as soon as they are read.
 *
 * Must be called with the thread lock.
 */
void cDrmDevicePlayer::SwitchSubtitleTrack(void)
{
	int subtitleIdx = m_requestedSubtitleIdx.exchange(NO_TRACK_REQUEST);

	if (subtitleIdx == NO_TRACK_REQUEST || subtitleIdx == m_subtitleIdx)
		return;

	CloseSubtitleDecoder();
	UpdateStreamDiscards();

	if (subtitleIdx >= 0 && subtitleIdx == m_externalSubtitleIdx) {
		LOGDEBUG2(L_MEDIA, "mediaplayer: %s: show the subtitles of the srt file", __FUNCTION__);
		m_subtitleIdx = subtitleIdx;
		AddExternalSubtitles();
		return;
	}

	if (subtitleIdx < 0 || subtitleIdx >= static_cast<int>(m_pFormat->nb_streams) ||
	    !IsShownSubtitle(m_pFormat->streams[subtitleIdx]))
		return;

	AVStream *stream = m_pFormat->streams[subtitleIdx];
	const AVCodec *codec = avcodec_find_decoder(stream->codecpar->codec_id);
	if (!(m_pSubtitleCtx = avcodec_alloc_context3(codec)))
		return;

	m_pSubtitleCtx->pkt_timebase = PES_TIMEBASE;
	if (avcodec_parameters_to_context(m_pSubtitleCtx, stream->codecpar) < 0 ||
	    avcodec_open2(m_pSubtitleCtx, codec, nullptr) < 0) {
		LOGERROR("mediaplayer: %s: can't open the subtitle decoder %s", __FUNCTION__, codec->name);
		avcodec_free_context(&m_pSubtitleCtx);
		return;
	}

	LOGDEBUG2(L_MEDIA, "mediaplayer: %s: show subtitle stream %d (%s)", __FUNCTION__, subtitleIdx, codec->name);
	m_subtitleIdx = subtitleIdx;
	UpdateStreamDiscards();
}

/**
 * Decode a subtitle packet and add the subtitle
 *
 * @param pkt       subtitle packet (PES timebase)
 */
void cDrmDevicePlayer::DecodeSubtitle(const AVPacket *pkt)
{
	if (!m_pSubtitleCtx || pkt->pts == AV_NOPTS_VALUE)
		return;

	AVSubtitle subtitle;
	int gotSubtitle = 0;
	if (avcodec_decode_subtitle2(m_pSubtitleCtx, &subtitle, &gotSubtitle, const_cast<AVPacket *>(pkt)) < 0 || !gotSubtitle)
		return;

	// the canvas of the bitmaps (usually the video size)
	cSize canvas(m_pSubtitleCtx->width, m_pSubtitleCtx->height);
	if ((canvas.Width() <= 0 || canvas.Height() <= 0) && m_videoIdx >= 0)
		canvas.Set(m_pFormat->streams[m_videoIdx]->codecpar->width, m_pFormat->streams[m_videoIdx]->codecpar->height);
	if (canvas.Width() <= 0 || canvas.Height() <= 0)
		canvas.Set(720, 576);

	std::vector<std::string> lines;
	std::vector<sSubtitleBitmap> bitmaps;
	for (unsigned int i = 0; i < subtitle.num_rects; i++) {
		const AVSubtitleRect *rect = subtitle.rects[i];
		std::vector<std::string> rectLines;
		if (rect->type == SUBTITLE_ASS) {
			rectLines = AssDialogueToLines(rect->ass);
		} else if (rect->type == SUBTITLE_TEXT) {
			rectLines = TextToLines(rect->text);
		} else if (rect->type == SUBTITLE_BITMAP && rect->w > 0 && rect->h > 0 && rect->data[0] && rect->data[1]) {
			sSubtitleBitmap bitmap = { cRect(rect->x, rect->y, rect->w, rect->h), canvas, {}, {} };
			bitmap.pixels.resize(static_cast<size_t>(rect->w) * rect->h);
			for (int y = 0; y < rect->h; y++)
				memcpy(bitmap.pixels.data() + static_cast<size_t>(y) * rect->w, rect->data[0] + static_cast<size_t>(y) * rect->linesize[0], rect->w);
			const uint32_t *palette = reinterpret_cast<const uint32_t *>(rect->data[1]);
			bitmap.palette.assign(palette, palette + std::clamp(rect->nb_colors, 0, 256));
			bitmaps.push_back(std::move(bitmap));
		}
		lines.insert(lines.end(), rectLines.begin(), rectLines.end());
	}

	// the display times are in ms relative to the packet (PGS has no end, the next subtitle ends it)
	int64_t startPts = pkt->pts + static_cast<int64_t>(subtitle.start_display_time) * PTSTICKS / 1000;
	bool endKnown = subtitle.end_display_time > subtitle.start_display_time && subtitle.end_display_time < INT32_MAX;
	int64_t endPts = endKnown ? pkt->pts + static_cast<int64_t>(subtitle.end_display_time) * PTSTICKS / 1000 : startPts;

	// an empty subtitle ends the previous one
	m_subtitles.Add(startPts, endPts, lines, std::move(bitmaps));
	avsubtitle_free(&subtitle);
}

/**
 * Check, if a text is valid UTF-8
 *
 * @param text      the text
 * @return          true, if the text is valid UTF-8 (or plain ASCII)
 *
 * @ingroup mediaplayer
 */
static bool IsUtf8(const std::string &text)
{
	for (size_t i = 0; i < text.size(); ) {
		unsigned char c = text[i];
		int follow = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
		if (follow < 0 || (follow > 0 && i + follow >= text.size()))
			return false;
		for (int j = 1; j <= follow; j++) {
			if ((static_cast<unsigned char>(text[i + j]) & 0xC0) != 0x80)
				return false;
		}
		i += follow + 1;
	}

	return true;
}

/**
 * Read the subtitles of the srt file of a local file
 *
 * The srt file has the name of the file with the extension srt. A file, which
 * isn't UTF-8, is read as Windows-1252 (e.g. German subtitles).
 *
 * @param url       the played file
 * @return          the subtitles (PES timebase like the packets of the file)
 */
std::vector<cDrmDevicePlayer::sExternalSubtitle> cDrmDevicePlayer::ReadExternalSubtitles(const char *url)
{
	std::vector<sExternalSubtitle> subtitles;
	std::string path = url;
	size_t dot = path.find_last_of('.');
	if (IsUrl(url) || dot == std::string::npos || dot < path.find_last_of('/'))
		return subtitles;

	path.replace(dot, std::string::npos, ".srt");
	std::ifstream file(path, std::ios::binary);
	if (!file)
		return subtitles;
	std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

	AVFormatContext *format = nullptr;
	if (avformat_open_input(&format, path.c_str(), nullptr, nullptr) != 0)
		return subtitles;

	const AVCodec *codec = nullptr;
	AVCodecContext *ctx = nullptr;
	AVPacket *pkt = av_packet_alloc();
	int idx = av_find_best_stream(format, AVMEDIA_TYPE_SUBTITLE, -1, -1, &codec, 0);
	if (idx >= 0 && pkt && (ctx = avcodec_alloc_context3(codec)) && avcodec_parameters_to_context(ctx, format->streams[idx]->codecpar) >= 0) {
		AVDictionary *options = nullptr;
		if (!IsUtf8(content))
			av_dict_set(&options, "sub_charenc", "CP1252", 0);
		if (avcodec_open2(ctx, codec, &options) < 0)
			avcodec_free_context(&ctx);
		av_dict_free(&options);
	}

	while (ctx && av_read_frame(format, pkt) == 0) {
		AVSubtitle subtitle;
		int gotSubtitle = 0;
		if (pkt->stream_index == idx && pkt->pts != AV_NOPTS_VALUE &&
		    avcodec_decode_subtitle2(ctx, &subtitle, &gotSubtitle, pkt) >= 0 && gotSubtitle) {
			std::vector<std::string> lines;
			for (unsigned int i = 0; i < subtitle.num_rects; i++) {
				std::vector<std::string> rectLines = subtitle.rects[i]->type == SUBTITLE_ASS ?
					AssDialogueToLines(subtitle.rects[i]->ass) : TextToLines(subtitle.rects[i]->text);
				lines.insert(lines.end(), rectLines.begin(), rectLines.end());
			}

			// the times count from the start of the played file
			RescaleToPesTimebase(pkt, format->streams[idx]->time_base, 0);
			subtitles.push_back({ pkt->pts, pkt->duration > 0 ? pkt->pts + pkt->duration : pkt->pts, lines });
			avsubtitle_free(&subtitle);
		}
		av_packet_unref(pkt);
	}

	av_packet_free(&pkt);
	avcodec_free_context(&ctx);
	avformat_close_input(&format);
	LOGDEBUG2(L_MEDIA, "mediaplayer: %s: %zu subtitles in %s", __FUNCTION__, subtitles.size(), path.c_str());

	return subtitles;
}

/**
 * Add the subtitles of the srt file to the shown subtitles
 *
 * Must be called with the thread lock.
 */
void cDrmDevicePlayer::AddExternalSubtitles(void)
{
	for (const sExternalSubtitle &subtitle : m_externalSubtitles)
		m_subtitles.Add(subtitle.startPts, subtitle.endPts, subtitle.lines);
}

/**
 * Show the subtitles of the played position
 *
 * Called by the player thread without the thread lock, because the subtitles
 * are drawn.
 */
void cDrmDevicePlayer::ProcessSubtitles(void)
{
	if (m_subtitleIdx < 0)
		return;

	// after a jump the device reports the old position, until the new one is played
	int64_t stc = m_pDevice->GetSTC();
	if (stc != AV_NOPTS_VALUE && stc != m_staleStc)
		m_subtitles.Process(stc);
}

/**
 * Close the current file
 */
void cDrmDevicePlayer::CloseFile(void)
{
	LOCK_THREAD;

	if (m_pPacket)
		av_packet_free(&m_pPacket);

	if (m_pFormat)
		avformat_close_input(&m_pFormat);

	CloseSubtitleDecoder();
	m_externalSubtitles.clear();
	m_externalSubtitleIdx = -1;
	av_packet_free(&m_pCover);
	avformat_close_input(&m_pCoverFormat);
	m_audioIdx = m_videoIdx = -1;
	m_durationMs = 0;
	m_seekable = false;
}

/**
 * Play a file
 *
 * Feeds the device until the file ends or is stopped.
 *
 * @param url       file to play
 * @return          false, if the file can't be played
 */
bool cDrmDevicePlayer::PlayFile(const char *url)
{
	bool picture = IsPictureFile(url);

	m_stopFile = false;
	if (picture && url[0] == '/')
		m_rotation = std::max<int64_t>(cMediaResume(m_rotationFile, MAX_ROTATIONS).Get(url), 0);
	m_pDevice->SetPictureRotation(picture ? m_rotation.load() : 0);
	m_pDevice->SetPictureZoom(0, 0, 0);

	if (!OpenFile(url))
		return false;

	// resume the replay of local files (like cDvbPlayer), music starts at the beginning
	bool canResume = m_seekable && m_durationMs > 0 && url[0] == '/' && !picture && !IsAudioFile(url);
	cMediaResume resume(m_resumeFile);

	if (canResume && !m_fromStart) {
		int64_t positionMs = resume.Get(url);
		if (positionMs > 0 && positionMs < m_durationMs) {
			LOCK_THREAD;
			m_seekMs = m_positionMs = positionMs;
			LOGINFO("mediaplayer: resuming replay at %s", *IndexToHMSF(positionMs / 1000, false, 1));
		}
	}

	m_fromStart = false;    // only the first file

	// A picture is shown as still picture (the playback would wait for more frames) and
	// stays on the screen until the replay is stopped or the next file is selected.
	m_picture = picture;
	if (picture) {
		LOCK_THREAD;
		if (!m_musicStarted)
			Empty();
		m_seekMs = -1;
		m_playMode = pmStill;
		ShowStillPicture();
	}

	// in a slideshow, a picture of a playlist or folder is shown for the time of the slideshow
	cTimeMs slideshowTimer;
	bool slideshowRunning = false;

	bool ended = false;
	while (Running() && !m_stopFile) {
		bool slideshow = m_slideshow && !m_pDevice->GetPictureZoom();    // a zoomed picture stays
		if (picture && m_isPlaylist && slideshow) {
			if (!slideshowRunning)
				slideshowTimer.Set(m_pDevice->Config()->ConfigMediaplayerSlideshowSeconds * 1000);
			else if (slideshowTimer.TimedOut())
				break;
		}
		slideshowRunning = slideshow;

		bool sleep;
		bool trickMode;
		{
			LOCK_THREAD;
			ProcessMusic();
			sleep = !Feed();
			if (FeedMusic())
				sleep = false;
			trickMode = m_playMode == pmFast || m_playMode == pmSlow;

			if (CheckBeginEnd()) {
				ended = true;
				break;
			}
		}

		ProcessSubtitles();

		if (sleep)
			cCondWait::SleepMs(m_playMode == pmPause || m_playMode == pmStill ? 10 : 3);
		else if (trickMode)
			cCondWait::SleepMs(1);    // the keys need the thread lock between the trick frames
	}

	// a file, which was played to the end, starts at the beginning next time (the file menu marks it)
	if (canResume) {
		cMediaResume durations(m_durationFile);
		cMediaResume watched(m_watchedFile, MAX_WATCHED);
		if (ended) {
			resume.Delete(url);
			durations.Delete(url);
			watched.Store(url, 1);
		} else {
			resume.Store(url, GetPositionMs() - RESUME_BACKUP_MS);
			durations.Store(url, m_durationMs);
			watched.Delete(url);
		}
	}

	CloseFile();
	m_picture = false;
	m_videoRotation = -1;

	return true;
}

/**
 * Convert a pts of a packet to the position in the file in ms
 *
 * @param pts       pts in the PES timebase
 */
int64_t cDrmDevicePlayer::PtsToPositionMs(int64_t pts)
{
	return (pts - MEDIA_START_PTS) * 1000 / PTSTICKS;
}

/**
 * Get the current playback position in ms
 *
 * After an Empty() the device still reports the position of the old frame,
 * until a frame of the new position is played. Meanwhile the new position
 * is returned.
 */
int64_t cDrmDevicePlayer::GetPositionMs(void)
{
	int64_t stc = m_pDevice->GetSTC();

	if (stc != AV_NOPTS_VALUE && stc != m_staleStc) {
		m_staleStc = AV_NOPTS_VALUE;

		int64_t positionMs = std::max(PtsToPositionMs(stc), (int64_t)0);
		if (m_durationMs > 0)
			positionMs = std::min(positionMs, (int64_t)m_durationMs);

		m_positionMs = positionMs;
	}

	return m_positionMs;
}

/**
 * Seek in the current file
 *
 * @param positionMs  position in ms
 * @param forward     true: seek to the I-frame at or after the position,
 *                    false: seek to the I-frame at or before the position
 * @retval true       on success
 */
bool cDrmDevicePlayer::Seek(int64_t positionMs, bool forward)
{
	if (!m_seekable)
		return false;

	int64_t ts = m_startTime + av_rescale(positionMs, AV_TIME_BASE, 1000);
	int err = forward ? avformat_seek_file(m_pFormat, -1, ts, ts, INT64_MAX, 0)
	                  : avformat_seek_file(m_pFormat, -1, INT64_MIN, ts, ts, 0);

	if (err < 0) {
		LOGDEBUG2(L_MEDIA, "mediaplayer: %s: seek to %" PRId64 "ms failed: %s", __FUNCTION__, positionMs, av_err2str(err));
		return false;
	}

	m_eof = false;
	return true;
}

/**
 * Read the next packet of the audio or video stream
 *
 * The timestamps of the packet are converted to the PES timebase.
 *
 * @return          the packet, nullptr at the end of the file
 */
AVPacket *cDrmDevicePlayer::ReadPacket(void)
{
	AVPacket *pkt = av_packet_alloc();
	if (!pkt) {
		LOGFATAL("mediaplayer: %s: out of memory", __FUNCTION__);
		return nullptr;
	}

	while (true) {
		int err = av_read_frame(m_pFormat, pkt);
		if (err < 0) {
			LOGDEBUG2(L_MEDIA, "mediaplayer: %s: av_read_frame: %s", __FUNCTION__, av_err2str(err));
			m_eof = true;
			av_packet_free(&pkt);
			return nullptr;
		}

		if (pkt->stream_index == m_audioIdx || pkt->stream_index == m_videoIdx || pkt->stream_index == m_subtitleIdx) {
			RescaleToPesTimebase(pkt, m_pFormat->streams[pkt->stream_index]->time_base, m_startTime);

			// avi has no pts for the video: without reordered frames it is the dts, else
			// a key frame takes it and the following frames continue from it (see RenderFrame())
			if (pkt->stream_index == m_videoIdx && pkt->pts == AV_NOPTS_VALUE &&
			    (pkt->flags & AV_PKT_FLAG_KEY || !m_pFormat->streams[m_videoIdx]->codecpar->video_delay))
				pkt->pts = pkt->dts;

			return pkt;
		}

		av_packet_unref(pkt);
	}
}

/**
 * Read the next frame in fast forward/backward and slow backward mode
 *
 * Like cDvbPlayer, only I-frames are played in these modes. The next frame is
 * at least TRICK_STEP_MS away from the last one. An audio-only file is played
 * in steps of TRICK_STEP_MS.
 *
 * @param forward   true, if the next frame is searched forward
 * @return          the packet, nullptr at the begin/end of the file
 */
AVPacket *cDrmDevicePlayer::ReadTrickFrame(bool forward)
{
	int trickIdx = m_videoIdx >= 0 ? m_videoIdx : m_audioIdx;
	int64_t stepMs = TRICK_STEP_MS;

	while (true) {
		int64_t targetMs = forward ? m_trickMs + stepMs : std::max(m_trickMs - stepMs, (int64_t)0);

		// if the seek fails, the frame is searched from the current read position
		Seek(targetMs, forward);

		AVPacket *pkt;
		while ((pkt = ReadPacket())) {
			if (pkt->stream_index == trickIdx && pkt->pts != AV_NOPTS_VALUE &&
			    (trickIdx == m_audioIdx || (pkt->flags & AV_PKT_FLAG_KEY))) {
				int64_t ms = PtsToPositionMs(pkt->pts);

				if (forward ? ms > m_trickMs : ms < m_trickMs)
					return pkt;

				// the seek went back to the last frame again, go back further
				if (!forward) {
					av_packet_free(&pkt);
					break;
				}
			}
			av_packet_free(&pkt);
		}

		if (forward)
			return nullptr;              // end of file

		m_eof = false;
		if (targetMs == 0) {
			m_bof = true;
			return nullptr;
		}

		stepMs *= 2;
	}
}

/**
 * Send a packet to the device
 *
 * @param pkt       packet to send
 * @retval true     the device took the packet
 * @retval false    the device is full, the packet must be sent again
 */
bool cDrmDevicePlayer::FeedPacket(AVPacket *pkt)
{
	if (pkt->stream_index == m_videoIdx)
		return m_pDevice->PlayVideoPkts(pkt);           // the device takes the ownership

	if (pkt->stream_index == m_subtitleIdx) {
		DecodeSubtitle(pkt);
		av_packet_free(&pkt);
		return true;
	}

	if (!m_pDevice->PlayAudioPkts(pkt))
		return false;

	av_packet_free(&pkt);
	return true;
}

/**
 * Display the I-frame at the position m_seekMs as a still picture (a picture is kept for ShowCover())
 */
void cDrmDevicePlayer::ShowStillPicture(void)
{
	if (m_videoIdx < 0)
		return;

	AVPacket *pkt;
	while ((pkt = ReadPacket())) {
		if (pkt->stream_index == m_videoIdx && (pkt->flags & AV_PKT_FLAG_KEY)) {
			if (pkt->pts != AV_NOPTS_VALUE)
				m_trickMs = m_positionMs = PtsToPositionMs(pkt->pts);
			if (m_picture) {
				av_packet_free(&m_pCover);
				m_pCover = av_packet_clone(pkt);    // shown again, when the music starts
			}
			m_pDevice->StillPicturePkt(pkt);  // the device takes the ownership
			return;
		}
		av_packet_free(&pkt);
	}
}

/**
 * Open the cover of a music file and show it as still picture
 *
 * The cover is embedded in the file, otherwise it is the cover.jpg or folder.jpg
 * in the folder of a local file.
 *
 * @param format    format context of the file
 * @param coverIdx  stream index of the embedded cover (-1, if none)
 * @param url       file
 */
void cDrmDevicePlayer::OpenCover(AVFormatContext *format, int coverIdx, const char *url)
{
	AVStream *stream = nullptr;
	AVPacket *pkt = nullptr;

	if (coverIdx >= 0 && format->streams[coverIdx]->attached_pic.size > 0) {
		stream = format->streams[coverIdx];
		pkt = av_packet_clone(&stream->attached_pic);
	} else if (url[0] == '/') {
		std::string path = url;
		std::string folder = path.substr(0, path.find_last_of('/') + 1);

		for (const char *name : {"cover.jpg", "folder.jpg"}) {
			std::string file = folder + name;
			if (access(file.c_str(), R_OK) != 0 || avformat_open_input(&m_pCoverFormat, file.c_str(), nullptr, nullptr) != 0)
				continue;

			pkt = av_packet_alloc();
			if (pkt && avformat_find_stream_info(m_pCoverFormat, nullptr) >= 0 && av_read_frame(m_pCoverFormat, pkt) == 0) {
				stream = m_pCoverFormat->streams[pkt->stream_index];
				break;
			}
			av_packet_free(&pkt);
			avformat_close_input(&m_pCoverFormat);
		}
	}

	// the picture of the previous file (e.g. its cover) mustn't stay
	if (!pkt) {
		m_pDevice->ShowBlackVideo();
		return;
	}

	LOGDEBUG2(L_MEDIA, "mediaplayer: %s: show the cover of '%s'", __FUNCTION__, url);
	pkt->pts = pkt->dts = MEDIA_START_PTS;
	m_pCover = pkt;
	m_pDevice->SetVideoCodec(stream->codecpar->codec_id, stream->codecpar, PES_TIMEBASE);
	ShowCover();
}

/**
 * Display the cover of the music file or the picture (again after the device was cleared)
 */
void cDrmDevicePlayer::ShowCover(void)
{
	if (m_pCover)
		m_pDevice->StillPicturePkt(av_packet_clone(m_pCover));
}

/**
 * Play music to the pictures
 *
 * A music file plays the music files of its folder from this file on, a
 * playlist plays its music files. The music repeats and continues with the
 * next pictures. The pause only stops the slideshow.
 *
 * @param source      music file, folder or playlist (empty: stop the music)
 */
void cDrmDevicePlayer::SetMusic(const std::string &source)
{
	std::lock_guard<std::mutex> lock(m_musicMutex);
	m_requestedMusic = source;
	m_musicRequest = true;
	m_hasMusic = !source.empty();
}

/**
 * Get the music files of a music file's folder, of a folder (with the subfolders)
 * or of a playlist
 *
 * @param source          music file, folder or playlist
 * @param sortByDate      true: the files of the folder are sorted by date
 * @param[out] start      index of the music file (0 for a playlist)
 * @return                the music files
 *
 * @ingroup mediaplayer
 */
static std::vector<std::string> MusicFiles(const std::string &source, bool sortByDate, size_t &start)
{
	std::vector<std::string> files;
	start = 0;

	if (cPlaylist::IsPlaylist(source.c_str())) {
		for (const std::string &file : cPlaylist::Read(source)) {
			if (IsAudioFile(file.c_str()))
				files.push_back(file);
		}
		return files;
	}

	struct stat sb;
	if (stat(source.c_str(), &sb) == 0 && S_ISDIR(sb.st_mode)) {
		CollectMediaFiles(source, files);
		files.erase(std::remove_if(files.begin(), files.end(),
			[](const std::string &file) { return !IsAudioFile(file.c_str()); }), files.end());
		return files;
	}

	std::string folder = source.substr(0, source.find_last_of('/'));
	for (const sFolderEntry &entry : ReadFolderEntries(folder, sortByDate)) {
		if (entry.isFolder || !IsAudioFile(entry.name.c_str()))
			continue;
		if (folder + "/" + entry.name == source)
			start = files.size();
		files.push_back(folder + "/" + entry.name);
	}

	return files;
}

/**
 * Handle the requests for the music and start it with a picture
 *
 * Must be called with the thread lock.
 */
void cDrmDevicePlayer::ProcessMusic(void)
{
	std::string source;
	bool request;
	{
		std::lock_guard<std::mutex> lock(m_musicMutex);
		request = std::exchange(m_musicRequest, false);
		source = m_requestedMusic;
	}

	if (request) {
		bool started = m_musicStarted;
		CloseMusic();
		m_music = source.empty() ? std::vector<std::string>() :
		          MusicFiles(source, m_pDevice->Config()->ConfigMediaplayerSortByDate, m_musicPos);

		// random play like the music of a playlist, starting with the selected file
		if (m_pDevice->Config()->ConfigMediaplayerRandom && m_music.size() > 1) {
			std::swap(m_music[0], m_music[m_musicPos]);
			std::shuffle(m_music.begin() + 1, m_music.end(), m_randomGenerator);
			m_musicPos = 0;
		}

		if (!OpenMusic() && started) {
			// the picture stays without the music
			DeviceClear();
			m_pDevice->SetMediaStreams(false, true);
			ShowCover();
		}
	}

	if (int skip = m_musicSkip.exchange(0); skip && m_pMusicFormat) {
		int size = m_music.size();
		m_musicPos = ((m_musicPos + skip) % size + size) % size;
		OpenMusic();
	}

	if (m_picture && m_pMusicFormat && !m_musicStarted)
		StartMusic();
}

/**
 * Open the current music file (the next one, if it can't be opened)
 *
 * Must be called with the thread lock.
 *
 * @retval false     there is no music file, which can be opened
 */
bool cDrmDevicePlayer::OpenMusic(void)
{
	for (size_t tries = 0; tries < m_music.size(); tries++) {
		CloseMusic();
		const char *url = m_music[m_musicPos].c_str();
		AVDictionary *options = nullptr;

		SetHttpOptions(&options, url);
		int err = avformat_open_input(&m_pMusicFormat, url, nullptr, &options);
		av_dict_free(&options);
		if (err == 0) {
			if (avformat_find_stream_info(m_pMusicFormat, nullptr) >= 0)
				m_musicIdx = av_find_best_stream(m_pMusicFormat, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
			if (m_musicIdx >= 0) {
				LOGDEBUG2(L_MEDIA, "mediaplayer: %s: music '%s'", __FUNCTION__, url);
				m_musicStartTime = m_pMusicFormat->start_time != AV_NOPTS_VALUE ? m_pMusicFormat->start_time : 0;
				m_hasMusic = true;
				return true;
			}
		}

		LOGERROR("mediaplayer: %s: can't play the music '%s'", __FUNCTION__, url);
		CloseMusic();
		m_musicPos = (m_musicPos + 1) % m_music.size();
	}

	m_music.clear();
	m_hasMusic = false;
	return false;
}

/**
 * Let the device play the current music file with the shown picture
 *
 * Must be called with the thread lock.
 */
void cDrmDevicePlayer::StartMusic(void)
{
	AVCodecParameters *par = m_pMusicFormat->streams[m_musicIdx]->codecpar;

	DeviceClear();
	m_pDevice->SetMediaStreams(true, false);
	m_musicStarted = m_pDevice->SetAudioCodec(par->codec_id, par, PES_TIMEBASE);
	ShowCover();

	// the music, which can't be decoded, is skipped
	if (!m_musicStarted) {
		LOGERROR("mediaplayer: %s: the music '%s' can't be decoded", __FUNCTION__, m_music[m_musicPos].c_str());
		m_music.erase(m_music.begin() + m_musicPos);
		if (m_musicPos >= m_music.size())
			m_musicPos = 0;
		OpenMusic();
	}
}

/**
 * Send the music to the device
 *
 * The next music file starts, after the device played the current one.
 * Must be called with the thread lock.
 *
 * @retval true     something was done, call again
 * @retval false    nothing to do or the device is full, call again later
 */
bool cDrmDevicePlayer::FeedMusic(void)
{
	if (!m_musicStarted)
		return false;

	while (!m_pMusicPacket) {
		m_pMusicPacket = av_packet_alloc();
		if (!m_pMusicPacket || av_read_frame(m_pMusicFormat, m_pMusicPacket) < 0) {
			av_packet_free(&m_pMusicPacket);
			if (!DeviceBuffersEmpty())
				return false;

			m_musicPos = (m_musicPos + 1) % m_music.size();
			OpenMusic();    // started with the next call of ProcessMusic()
			return true;
		}

		if (m_pMusicPacket->stream_index == m_musicIdx)
			RescaleToPesTimebase(m_pMusicPacket, m_pMusicFormat->streams[m_musicIdx]->time_base, m_musicStartTime);
		else
			av_packet_free(&m_pMusicPacket);
	}

	if (!m_pDevice->PlayAudioPkts(m_pMusicPacket))
		return false;

	av_packet_free(&m_pMusicPacket);
	return true;
}

/**
 * Close the current music file
 */
void cDrmDevicePlayer::CloseMusic(void)
{
	av_packet_free(&m_pMusicPacket);
	avformat_close_input(&m_pMusicFormat);
	m_musicIdx = -1;
	m_musicStarted = false;
}

/**
 * Feed the device according to the play mode
 *
 * Must be called with the thread lock.
 *
 * @retval true     something was done, call again
 * @retval false    nothing to do or the device is full, call again later
 */
bool cDrmDevicePlayer::Feed(void)
{
	SwitchAudioTrack();
	SwitchSubtitleTrack();

	// reposition after an Empty()
	if (m_seekMs >= 0) {
		Seek(m_seekMs, false);
		m_trickMs = m_seekMs;
		m_seekMs = -1;
		m_eof = m_bof = false;
		m_stuckPositionMs = -1;
		ShowCover();
		if (m_subtitleIdx >= 0 && m_subtitleIdx == m_externalSubtitleIdx)
			AddExternalSubtitles();    // they were dropped with the jump

		if (m_stillPending) {
			m_stillPending = false;
			ShowStillPicture();
			return true;
		}
	}

	if (m_playMode == pmPause || m_playMode == pmStill || m_eof || m_bof)
		return false;

	bool trickFrames = m_playMode == pmFast || (m_playMode == pmSlow && m_playDir == pdBackward);

	if (!m_pPacket) {
		if (trickFrames) {
			m_pPacket = ReadTrickFrame(m_playDir == pdForward);
			if (m_pPacket)
				m_trickMs = PtsToPositionMs(m_pPacket->pts);
		} else {
			m_pPacket = ReadPacket();

			// only video in trick mode, slow forward plays audio like cDvbPlayer
			while (m_pPacket && m_playMode != pmPlay && !(m_playMode == pmSlow && m_playDir == pdForward) &&
			       m_pPacket->stream_index != m_videoIdx) {
				av_packet_free(&m_pPacket);
				m_pPacket = ReadPacket();
			}
		}

		if (!m_pPacket)
			return false;
	}

	if (!FeedPacket(m_pPacket))
		return false;

	m_pPacket = nullptr;
	return true;
}

/**
 * Check, if the device played all data
 *
 * With newer VDR versions this also drains the decoder, so the last
 * frames are displayed.
 *
 * @retval true     the buffers of the device are empty
 */
bool cDrmDevicePlayer::DeviceBuffersEmpty(void)
{
#if APIVERSNUM >= 30014
	return DeviceDrain();
#else
	return DeviceFlush(0);
#endif
}

/**
 * Handle hitting the begin/end of the file (like cDvbPlayer)
 *
 * At the end of the file, the file ends after the device played all frames.
 * At the begin of the file in backward mode, the normal playback starts.
 *
 * Must be called with the thread lock.
 *
 * @retval true     the file ended
 */
bool cDrmDevicePlayer::CheckBeginEnd(void)
{
	if (!m_eof && !m_bof)
		return false;

	// the device played all frames, if its buffers are empty or the position doesn't change any more
	bool done = false;
	int64_t positionMs = GetPositionMs();
	if (m_playMode == pmPause || m_playMode == pmStill || positionMs != m_stuckPositionMs) {
		m_stuckPositionMs = positionMs;
		m_stuckTimer.Set(MAX_STUCK_AT_EOF_MS);
	} else if (m_stuckTimer.TimedOut())
		done = true;

	if (m_playMode != pmPause && m_playMode != pmStill && !m_pPacket && DeviceBuffersEmpty())
		done = true;

	if (!done)
		return false;

	if (m_eof && m_playDir == pdForward) {
		LOGDEBUG2(L_MEDIA, "mediaplayer: %s: end of file", __FUNCTION__);
		return true;
	}

	// begin of file reached in backward mode, switch to play
	Empty();
	DevicePlay();
	m_playMode = pmPlay;
	m_playDir = pdForward;

	return false;
}

/*****************************************************************************
 * cDrmDevicePlayer - positioning (like cDvbPlayer)
 ****************************************************************************/

/**
 * Clear the device and all buffered data
 *
 * The next packet is read from the current playback position.
 */
void cDrmDevicePlayer::Empty(void)
{
	LOCK_THREAD;

	m_seekMs = GetPositionMs();
	m_stillPending = false;
	m_chapterJumpMs = -1;
	m_subtitles.Clear();

	if (m_pPacket)
		av_packet_free(&m_pPacket);

	DeviceClear();
	m_staleStc = m_pDevice->GetSTC();
}

/**
 * Change the trick speed
 *
 * @param increment   step in the SPEEDS table
 */
void cDrmDevicePlayer::TrickSpeed(int increment)
{
	int nts = m_trickSpeed + increment;

	if (SPEEDS[nts] == 1) {
		m_trickSpeed = nts;
		if (m_playMode == pmFast)
			Play();
		else
			Pause();
	} else if (SPEEDS[nts]) {
		m_trickSpeed = nts;
		int mult = (m_playMode == pmSlow && m_playDir == pdForward) ? 1 : SPEED_MULT;
		int sp = (SPEEDS[nts] > 0) ? mult / SPEEDS[nts] : -SPEEDS[nts] * mult;
		if (sp > MAX_VIDEO_SLOWMOTION)
			sp = MAX_VIDEO_SLOWMOTION;
		DeviceTrickSpeed(sp, m_playDir == pdForward);
	}
}

/**
 * Pause the playback, or continue it, if it's paused
 */
void cDrmDevicePlayer::Pause(void)
{
	if (m_playMode == pmPause || m_playMode == pmStill)
		Play();
	else {
		LOCK_THREAD;
		if (m_playMode == pmFast || (m_playMode == pmSlow && m_playDir == pdBackward))
			Empty();

		DeviceFreeze();
		m_playMode = pmPause;
	}
}

/**
 * Start the normal playback
 */
void cDrmDevicePlayer::Play(void)
{
	if (m_playMode != pmPlay) {
		LOCK_THREAD;
		if (m_playMode == pmStill || m_playMode == pmFast || (m_playMode == pmSlow && m_playDir == pdBackward) ||
		    (m_playMode == pmPause && m_resyncAfterPause))
			Empty();
		m_resyncAfterPause = false;

		DevicePlay();
		m_playMode = pmPlay;
		m_playDir = pdForward;
	}
}

/**
 * Fast forward, or slow forward if paused
 *
 * With Setup.MultiSpeedMode, repeated calls change the speed.
 */
void cDrmDevicePlayer::Forward(void)
{
	if (!m_seekable)
		return;

	LOCK_THREAD;
	switch (m_playMode) {
		case pmFast:
			if (Setup.MultiSpeedMode) {
				TrickSpeed(m_playDir == pdForward ? 1 : -1);
				break;
			} else if (m_playDir == pdForward) {
				Play();
				break;
			}
			// run into pmPlay
			[[fallthrough]];
		case pmPlay:
			Empty();
			if (DeviceIsPlayingVideo())
				DeviceMute();
			m_playMode = pmFast;
			m_playDir = pdForward;
			m_trickSpeed = NORMAL_SPEED;
			TrickSpeed(Setup.MultiSpeedMode ? 1 : MAX_SPEEDS);
			break;
		case pmSlow:
			if (Setup.MultiSpeedMode) {
				TrickSpeed(m_playDir == pdForward ? -1 : 1);
				break;
			} else if (m_playDir == pdForward) {
				Pause();
				break;
			}
			Empty();
			// run into pmPause
			[[fallthrough]];
		case pmStill:
		case pmPause:
			DeviceMute();
			m_playMode = pmSlow;
			m_playDir = pdForward;
			m_trickSpeed = NORMAL_SPEED;
			TrickSpeed(Setup.MultiSpeedMode ? -1 : -MAX_SPEEDS);
			break;
	}
}

/**
 * Fast backward, or slow backward if paused
 *
 * With Setup.MultiSpeedMode, repeated calls change the speed.
 */
void cDrmDevicePlayer::Backward(void)
{
	if (!m_seekable)
		return;

	LOCK_THREAD;
	switch (m_playMode) {
		case pmFast:
			if (Setup.MultiSpeedMode) {
				TrickSpeed(m_playDir == pdBackward ? 1 : -1);
				break;
			} else if (m_playDir == pdBackward) {
				Play();
				break;
			}
			// run into pmPlay
			[[fallthrough]];
		case pmPlay:
			Empty();
			if (DeviceIsPlayingVideo())
				DeviceMute();
			m_playMode = pmFast;
			m_playDir = pdBackward;
			m_trickSpeed = NORMAL_SPEED;
			TrickSpeed(Setup.MultiSpeedMode ? 1 : MAX_SPEEDS);
			break;
		case pmSlow:
			if (Setup.MultiSpeedMode) {
				TrickSpeed(m_playDir == pdBackward ? -1 : 1);
				break;
			} else if (m_playDir == pdBackward) {
				Pause();
				break;
			}
			Empty();
			// run into pmPause
			[[fallthrough]];
		case pmStill:
		case pmPause:
			Empty();
			DeviceMute();
			m_playMode = pmSlow;
			m_playDir = pdBackward;
			m_trickSpeed = NORMAL_SPEED;
			TrickSpeed(Setup.MultiSpeedMode ? -1 : -MAX_SPEEDS);
			break;
	}
}

/**
 * Skip the given number of seconds and continue with the normal playback
 *
 * @param seconds     seconds to skip (negative: backward)
 */
void cDrmDevicePlayer::SkipSeconds(int seconds)
{
	if (!m_seekable || !seconds)
		return;

	LOCK_THREAD;
	int64_t positionMs = GetPositionMs();
	Empty();

	positionMs = std::max<int64_t>(positionMs + seconds * 1000LL, 0);
	if (m_durationMs > 0)
		positionMs = std::min(positionMs, (int64_t)m_durationMs);

	m_seekMs = m_positionMs = positionMs;
	Play();
}

/**
 * Go to the given position
 *
 * @param seconds     position in seconds
 * @param still       true: show the I-frame at the position as a still picture
 *                    false: start the normal playback at the position
 */
void cDrmDevicePlayer::Goto(int seconds, bool still)
{
	if (!m_seekable)
		return;

	LOCK_THREAD;
	Empty();

	int64_t positionMs = std::max<int64_t>(seconds * 1000LL, 0);
	if (m_durationMs > 0)
		positionMs = std::min(positionMs, (int64_t)m_durationMs);

	m_seekMs = m_positionMs = positionMs;

	if (still) {
		if (m_playMode == pmPause)
			DevicePlay();
		m_stillPending = true;
		m_playMode = pmStill;
	} else
		Play();
}

/**
 * Get the current and total frame index
 *
 * The frame indexes are calculated from the position and the frame rate.
 *
 * @param[out] current    current frame index
 * @param[out] total      total number of frames (0, if unknown)
 * @param snapToIFrame    unused
 * @retval true           if a file is played
 */
bool cDrmDevicePlayer::GetIndex(int &current, int &total, [[maybe_unused]] bool snapToIFrame)
{
	current = m_picture ? 0 : (int)(GetPositionMs() * m_fps / 1000);    // the music has its own position
	total = (int)(m_durationMs * m_fps / 1000);

	return true;
}

/**
 * Get the current and total frame number
 *
 * @param[out] current    current frame number
 * @param[out] total      total number of frames (0, if unknown)
 * @retval true           if a file is played
 */
bool cDrmDevicePlayer::GetFrameNumber(int &current, int &total)
{
	return GetIndex(current, total);
}

/**
 * Get the current replay mode (like cDvbPlayer)
 *
 * @param[out] play       true, if playing (also in fast mode), false if paused (also in slow mode)
 * @param[out] forward    true, if playing forward
 * @param[out] speed      -1 in normal play/pause mode, 0 in single speed mode,
 *                        >0 in multi speed mode
 * @retval false          for a picture, it has no replay mode (the skin would show a pause)
 */
bool cDrmDevicePlayer::GetReplayMode(bool &play, bool &forward, int &speed)
{
	if (m_picture)
		return false;

	play = (m_playMode == pmPlay || m_playMode == pmFast);
	forward = (m_playDir == pdForward);
	if (m_playMode == pmFast || m_playMode == pmSlow)
		speed = Setup.MultiSpeedMode ? abs(m_trickSpeed - NORMAL_SPEED) : 0;
	else
		speed = -1;

	return true;
}

/*****************************************************************************
 * cDrmDeviceControl (cControl mediaplayer)
 ****************************************************************************/

/**
 * Time in seconds, after which a replay mode display is hidden (like cReplayControl)
 *
 * @ingroup mediaplayer
 */
static constexpr int MODE_TIMEOUT = 3;

/**
 * Time in ms between the updates of the replay progress display (like cReplayControl)
 *
 * @ingroup mediaplayer
 */
static constexpr int PROGRESS_TIMEOUT = 100;

/**
 * Create a new control interface and corresponding player
 *
 * @param url             file or playlist to be played
 * @param device          pointer to device
 * @param fromStart       true: play the (first) file from the start, false: continue at the stored position
 */
cDrmDeviceControl::cDrmDeviceControl(const char *url, cOutputDevice *device, bool fromStart)
	: cControl(m_pPlayer = new cDrmDevicePlayer(url, device, fromStart)),
	  m_pDevice(device)
{
	m_pControl = this;
}

cDrmDeviceControl::~cDrmDeviceControl()
{
	cDrmDeviceControl::Hide();
	StopReplaying();

	delete m_pPlayer;
	m_pPlayer = nullptr;
	m_pControl = nullptr;
}

/**
 * Report the end of the replay of the current file
 */
void cDrmDeviceControl::StopReplaying(void)
{
	if (m_fileNumber)
		cStatus::MsgReplaying(this, nullptr, m_path.c_str(), false);

	m_fileNumber = 0;
}

/**
 * Check, if the player started a new file
 *
 * Reports the replay of the new file and shows the replay display
 * like cReplayControl does at the replay start.
 */
void cDrmDeviceControl::CheckNewFile(void)
{
	std::string title, path;
	int fileNumber = m_pPlayer->GetFile(title, path);

	if (fileNumber == m_fileNumber)
		return;

	StopReplaying();

	m_fileNumber = fileNumber;
	m_title = title;
	m_path = path;

	// the chapters are shown as marks
	while (m_marks.First())
		m_marks.Del(m_marks.First());
	for (int64_t startMs : m_pPlayer->GetChapters()) {
		if (startMs > 0)
			m_marks.Add(int(startMs * m_pPlayer->FramesPerSecond() / 1000));
	}
	cStatus::MsgReplaying(this, m_title.c_str(), m_path.c_str(), true);

	if (m_visible && !m_modeOnly)
		m_shown = ShowProgress(true);
	else if (Setup.ProgressDisplayTime)
		ShowTimed(Setup.ProgressDisplayTime);

	// not in a slideshow, it would cover the pictures
	if (!IsPictureFile(m_path.c_str()))
		ShowPrevNext();
}

/**
 * Handle a digit key
 *
 * 1/3: previous/next entry, 2: random play, 5: repeat mode, 4/6: previous/next
 * chapter, 7/9: rotate the picture or the video, 8: slideshow or automatic rotation
 * of the videos (0 shows the playlist)
 *
 * @param key         the key (k1 - k9)
 */
void cDrmDeviceControl::DigitKey(eKeys key)
{
	bool playlist = m_pPlayer->GetCurrentPlaylistEntry();
	const char *message = nullptr;

	switch (key) {
		case k1:
			m_pPlayer->SkipToPrevEntry();
			break;
		case k3:
			m_pPlayer->SkipToNextEntry();
			break;
		case k2:
			if (playlist) {
				m_pPlayer->ToggleRandomPlay();
				message = m_pPlayer->IsRandomPlayActive() ? tr("Random: on") : tr("Random: off");
			}
			break;
		case k5:
			if (playlist) {
				m_pPlayer->NextRepeatMode();
				message = RepeatModeText(m_pPlayer->GetRepeatMode());
			}
			break;
		case k4:
			if (!m_pPlayer->IsPicture())
				m_pPlayer->PrevChapter();
			break;
		case k6:
			if (!m_pPlayer->IsPicture())
				m_pPlayer->NextChapter();
			break;
		case k7:
		case k9:
			m_pPlayer->Rotate(key == k9);
			break;
		case k8:
			if (m_pPlayer->IsPicture() && playlist) {
				m_pPlayer->SetSlideshow(!m_pPlayer->IsSlideshow());
				message = m_pPlayer->IsSlideshow() ? tr("Slideshow on") : tr("Slideshow off");
			} else if (m_pPlayer->IsRotatableVideo()) {
				message = m_pPlayer->ToggleAutoRotation() ? tr("Automatic rotation on") : tr("Automatic rotation off");
			}
			break;
		default:
			break;
	}

	if (message) {
		if (m_visible && m_pDisplayReplay)
			m_pDisplayReplay->SetTitle(DisplayTitle().c_str());
		ShowMessage(message);
	}
}

/**
 * Zoom steps of a picture in 1/10 % (100%, 150%, 200%, 300%)
 *
 * @ingroup mediaplayer
 */
static constexpr int PICTURE_ZOOMS[] = { 0, 500, 1000, 2000 };

/**
 * Pan step of a zoomed picture (see ZoomRects())
 *
 * @ingroup mediaplayer
 */
static constexpr int PICTURE_PAN_STEP = 200;

/**
 * Zoom into the picture
 *
 * @param step        1: next larger step, -1: next smaller step, 0: next larger step, after the largest one 100%
 */
void cDrmDeviceControl::ZoomPicture(int step)
{
	int count = std::size(PICTURE_ZOOMS);
	int index = std::find(PICTURE_ZOOMS, PICTURE_ZOOMS + count, m_pDevice->GetPictureZoom()) - PICTURE_ZOOMS;
	index = step ? std::clamp(index + step, 0, count - 1) : (index + 1) % count;

	int panX, panY;
	m_pDevice->GetZoomPan(panX, panY);
	m_pDevice->SetPictureZoom(PICTURE_ZOOMS[index], panX, panY);
	ShowMessage(*cString::sprintf(tr("Zoom %d%%"), 100 + PICTURE_ZOOMS[index] / 10));
}

/**
 * Move the zoomed picture
 *
 * @param x           -1: show more of the left side, 1: of the right side
 * @param y           -1: show more of the top, 1: of the bottom
 */
void cDrmDeviceControl::PanPicture(int x, int y)
{
	int panX, panY;
	m_pDevice->GetZoomPan(panX, panY);
	m_pDevice->SetPictureZoom(m_pDevice->GetPictureZoom(), std::clamp(panX + x * PICTURE_PAN_STEP, -1000, 1000),
	                          std::clamp(panY + y * PICTURE_PAN_STEP, -1000, 1000));
}

/**
 * Open the overview of the pictures and videos of the playlist
 *
 * The slideshow stops, while the overview is shown.
 */
void cDrmDeviceControl::OpenOverview(void)
{
	std::vector<std::string> paths;
	cPlaylistEntry *shown = m_pPlayer->GetCurrentPlaylistEntry();
	int index = 0;

	m_overviewEntries.clear();
	for (cPlaylistEntry *entry = m_pPlayer->GetFirstPlaylistEntry(); entry; entry = entry->GetNextEntry(), index++) {
		// the pictures and the local videos
		const std::string &path = entry->GetPath();
		if (!IsPictureFile(path.c_str()) && (path[0] != '/' || IsAudioFile(path.c_str())))
			continue;
		if (entry == shown)
			m_overviewCurrent = paths.size();
		paths.push_back(entry->GetPath());
		m_overviewEntries.push_back(index);
	}

	if (paths.size() < 2)
		return;

	Hide();
	m_overviewSlideshow = m_pPlayer->IsSlideshow();
	m_pPlayer->SetSlideshow(false);
	m_pOverview = new cPictureOverview(paths, m_overviewCurrent, cDrmDevicePlayer::RotationFile(),
	                                   m_pDevice->Config()->ConfigMediaplayerAnimatedThumbnails);
	if (!m_pOverview->Open()) {
		CloseOverview(cPictureOverview::CLOSE);
		Skins.Message(mtError, tr("The overview needs a true color osd"));
		return;
	}
	SetNeedsFastResponse(true);
}

/**
 * Close the overview of the pictures
 *
 * @param selected    index of the picture, which is shown (CLOSE: the shown picture stays)
 */
void cDrmDeviceControl::CloseOverview(int selected)
{
	delete m_pOverview;
	m_pOverview = nullptr;
	SetNeedsFastResponse(false);
	m_pPlayer->SetSlideshow(m_overviewSlideshow);

	if (selected >= 0 && selected != m_overviewCurrent)
		m_pPlayer->SetEntry(m_overviewEntries[selected]);
}

/**
 * Get the title for the replay display
 *
 * A playlist shows the number of the entry, the random play (S) and the
 * repeat mode (R: all, R1: file) in front of the title, e.g. "[3/12 S R] Title".
 *
 * @return            the title
 */
std::string cDrmDeviceControl::DisplayTitle(void)
{
	int count;
	int number = m_pPlayer->GetEntryNumber(count);
	if (!number)
		return m_title;

	std::string state = *cString::sprintf("%d/%d", number, count);
	if (m_pPlayer->IsRandomPlayActive())
		state += std::string(" ") + tr("Title$S");
	if (m_pPlayer->GetRepeatMode() == RepeatMode::Playlist)
		state += std::string(" ") + tr("Title$R");
	else if (m_pPlayer->GetRepeatMode() == RepeatMode::File)
		state += std::string(" ") + tr("Title$R1");

	return "[" + state + "] " + m_title;
}

/**
 * Start a replay in the mediaplayer menu
 *
 * A running replay is stopped (like VDR's recordings menu). At the end of the
 * replay, the menu shows the started file or playlist again.
 *
 * @param url         file, playlist or folder
 * @param device      the device
 * @param fromStart   true: play the file from the start, false: continue at the stored position
 * @param overview    folder of the overview, which returns at the end of the replay (empty: the menu)
 * @param item        item of the file menu, where the overview was opened
 *
 * @return            the player of the replay
 */
cDrmDevicePlayer *cDrmDeviceControl::StartFromMenu(const char *url, cOutputDevice *device, bool fromStart,
                                                   const std::string &overview, const std::string &item)
{
	cControl::Shutdown();
	cDrmDeviceControl *control = new cDrmDeviceControl(url, device, fromStart);
	control->m_returnToMenu = true;
	control->m_overviewFolder = overview;
	control->m_overviewItem = item;
	cControl::Launch(control);

	return m_pPlayer;
}

/**
 * End the replay
 *
 * @param menu        true: the mediaplayer menu shows the played file or playlist
 *
 * @return            osEnd
 */
eOSState cDrmDeviceControl::EndReplay(bool menu)
{
	Hide();
	if (menu && !m_overviewFolder.empty()) {
		cPlaylistEntry *entry = m_pPlayer->GetCurrentPlaylistEntry();
		cMediaplayerMenu::OpenOverview(m_overviewFolder, m_overviewItem, entry ? entry->GetPath() : m_pPlayer->GetSource());
	} else if (menu)
		cMediaplayerMenu::OpenMediaMenu(m_pPlayer->GetSource());

	return osEnd;
}

/**
 * Show a message in the replay display or, if it is hidden, alone
 *
 * @param text        the message
 */
void cDrmDeviceControl::ShowMessage(const char *text)
{
	m_message.Show(text, m_visible ? m_pDisplayReplay : nullptr);
}

/**
 * Show the previous and the next entry of the playlist as message
 */
void cDrmDeviceControl::ShowPrevNext(void)
{
	cPlaylistEntry *prev = m_pPlayer->GetPrevPlaylistEntry();
	cPlaylistEntry *next = m_pPlayer->GetNextPlaylistEntry();
	std::string text;

	if (prev)
		text = *cString::sprintf(tr("Previous: %s"), prev->GetName().c_str());
	if (next)
		text += (text.empty() ? "" : "  |  ") + std::string(*cString::sprintf(tr("Next: %s"), next->GetName().c_str()));

	if (!text.empty())
		ShowMessage(text.c_str());
}

/**
 * Show the replay display for the given time
 *
 * @param seconds     time in seconds, 0 shows the display until it is hidden
 */
void cDrmDeviceControl::ShowTimed(int seconds)
{
	if (m_modeOnly)
		Hide();

	if (!m_visible) {
		m_shown = ShowProgress(true);
		m_timeoutShow = (m_shown && seconds > 0) ? time(nullptr) + seconds : 0;
	} else if (m_timeoutShow && seconds > 0)
		m_timeoutShow = time(nullptr) + seconds;
}

/**
 * Show the replay display
 */
void cDrmDeviceControl::Show(void)
{
	ShowTimed();
}

/**
 * Hide the replay display (and the message)
 */
void cDrmDeviceControl::Hide(void)
{
	if (m_pOverview)
		CloseOverview(cPictureOverview::CLOSE);

	m_message.Close();

	if (m_visible) {
		LOGDEBUG2(L_MEDIA, "mediaplayer: %s:", __FUNCTION__);
		delete m_pDisplayReplay;
		m_pDisplayReplay = nullptr;
		SetNeedsFastResponse(false);
		m_visible = false;
		m_modeOnly = false;
		m_lastPlay = m_lastForward = false;
		m_lastSpeed = -2;               // an invalid value
		m_timeSearchActive = false;
		m_timeoutShow = 0;
	}
}

/**
 * Show the replay mode
 *
 * If the replay display isn't shown, only the mode is shown, if
 * Setup.ShowReplayMode is set.
 */
void cDrmDeviceControl::ShowMode(void)
{
	if (m_visible || (Setup.ShowReplayMode && !cOsd::IsOpen())) {
		bool play, forward;
		int speed;
		if (GetReplayMode(play, forward, speed) && (!m_visible || play != m_lastPlay || forward != m_lastForward || speed != m_lastSpeed)) {
			bool normalPlay = (play && speed == -1);

			if (!m_visible) {
				if (normalPlay)
					return;         // no need to do indicate ">" unless there was a different mode displayed before

				m_message.Close();
				m_visible = m_modeOnly = true;
				m_pDisplayReplay = Skins.Current()->DisplayReplay(m_modeOnly);
			}

			if (m_modeOnly && !m_timeoutShow && normalPlay)
				m_timeoutShow = time(nullptr) + MODE_TIMEOUT;

			m_pDisplayReplay->SetMode(play, forward, speed);
			m_lastPlay = play;
			m_lastForward = forward;
			m_lastSpeed = speed;
		}
	}
}

/**
 * Show or update the replay progress
 *
 * @param initial     true, if the display is shown the first time
 * @retval true       the progress is shown
 */
bool cDrmDeviceControl::ShowProgress(bool initial)
{
	int current, total;

	if (!(initial || m_updateTimer.TimedOut()))
		return m_visible;

	if (!GetIndex(current, total))
		return false;

	// e.g. a live stream has no duration
	if (total <= 0)
		total = std::max(current, 1);

	if (!m_visible) {
		m_message.Close();
		m_pDisplayReplay = Skins.Current()->DisplayReplay(m_modeOnly);
		SetNeedsFastResponse(true);
		m_visible = true;
	}

	if (initial) {
		m_pDisplayReplay->SetTitle(DisplayTitle().c_str());
		m_pDisplayReplay->SetMarks(&m_marks);
		m_lastCurrent = m_lastTotal = -1;
	}

	if (current != m_lastCurrent || total != m_lastTotal) {
		if (Setup.ShowRemainingTime || total != m_lastTotal) {
			int index = total;
			if (Setup.ShowRemainingTime)
				index = current - index;
			m_pDisplayReplay->SetTotal(IndexToHMSF(index, false, FramesPerSecond()));
		}
		m_pDisplayReplay->SetProgress(current, total);
		m_pDisplayReplay->SetCurrent(IndexToHMSF(current, false, FramesPerSecond()));
		m_pDisplayReplay->Flush();
		m_lastCurrent = current;
	}

	m_lastTotal = total;
	ShowMode();
	m_updateTimer.Set(PROGRESS_TIMEOUT);

	return true;
}

/**
 * Show the entered time of the time search
 */
void cDrmDeviceControl::TimeSearchDisplay(void)
{
	char buf[64];
	// TRANSLATORS: note the trailing blank!
	strcpy(buf, tr("Jump: "));
	int len = strlen(buf);
	char h10 = '0' + (m_timeSearchTime >> 24);
	char h1  = '0' + ((m_timeSearchTime & 0x00FF0000) >> 16);
	char m10 = '0' + ((m_timeSearchTime & 0x0000FF00) >> 8);
	char m1  = '0' + (m_timeSearchTime & 0x000000FF);
	char ch10 = m_timeSearchPos > 3 ? h10 : '-';
	char ch1  = m_timeSearchPos > 2 ? h1  : '-';
	char cm10 = m_timeSearchPos > 1 ? m10 : '-';
	char cm1  = m_timeSearchPos > 0 ? m1  : '-';
	snprintf(buf + len, sizeof(buf) - len, "%c%c:%c%c", ch10, ch1, cm10, cm1);
	m_pDisplayReplay->SetJump(buf);
}

/**
 * Handle a key of the time search (like cReplayControl)
 *
 * The digits enter a time (hh:mm). Left/Right skip the time backward/forward,
 * Play/Up go to the time and Pause/Down/Ok show the frame at the time.
 *
 * @param key     pressed key
 */
void cDrmDeviceControl::TimeSearchProcess(eKeys key)
{
	int seconds = (m_timeSearchTime >> 24) * 36000 + ((m_timeSearchTime & 0x00FF0000) >> 16) * 3600 +
	              ((m_timeSearchTime & 0x0000FF00) >> 8) * 600 + (m_timeSearchTime & 0x000000FF) * 60;
	int current = int(round(m_lastCurrent / FramesPerSecond()));
	int total = int(round(m_lastTotal / FramesPerSecond()));

	switch (key) {
		case k0 ... k9:
			if (m_timeSearchPos < 4) {
				m_timeSearchTime <<= 8;
				m_timeSearchTime |= key - k0;
				m_timeSearchPos++;
				TimeSearchDisplay();
			}
			break;
		case kFastRew:
		case kLeft:
		case kFastFwd:
		case kRight: {
			int dir = ((key == kRight || key == kFastFwd) ? 1 : -1);
			if (dir > 0)
				seconds = std::min(total - current - STAY_SECONDS_OFF_END, seconds);
			m_pPlayer->SkipSeconds(seconds * dir);
			m_timeSearchActive = false;
			}
			break;
		case kPlayPause:
		case kPlay:
		case kUp:
		case kPause:
		case kDown:
		case kOk:
			if (m_timeSearchPos > 0) {
				seconds = std::min(total - STAY_SECONDS_OFF_END, seconds);
				bool still = key == kDown || key == kPause || key == kOk;
				m_pPlayer->Goto(seconds, still);
			}
			m_timeSearchActive = false;
			break;
		default:
			if (!(key & k_Flags))   // ignore repeat/release keys
				m_timeSearchActive = false;
			break;
	}

	if (!m_timeSearchActive) {
		if (m_timeSearchHide)
			Hide();
		else
			m_pDisplayReplay->SetJump(nullptr);
		ShowMode();
	}
}

/**
 * Start the time search
 */
void cDrmDeviceControl::TimeSearch(void)
{
	if (!m_pPlayer->CanSeek())
		return;

	m_timeSearchTime = m_timeSearchPos = 0;
	m_timeSearchHide = false;

	if (m_modeOnly)
		Hide();

	if (!m_visible) {
		Show();
		if (m_visible)
			m_timeSearchHide = true;
		else
			return;
	}

	m_timeoutShow = 0;
	TimeSearchDisplay();
	m_timeSearchActive = true;
}

/**
 * Get the info of the played file (called by VDR for the Info key)
 *
 * Like the info in the file menu: size, date, duration, chapters, streams,
 * tags and the info of a recording.
 *
 * @return        the info menu (nullptr, if no file is played yet)
 */
cOsdObject *cDrmDeviceControl::GetInfo(void)
{
	std::string title, path;
	if (!m_pPlayer->GetFile(title, path) || path.empty())
		return nullptr;

	Hide();
	return new cMenuText(trVDR("Button$Info"), MediaInfo(path).c_str());
}

/**
 * Handle a key event
 *
 * The keys work like in VDR's cReplayControl. With a picture, Red selects
 * the music to the pictures and Prev/Next skip the music files. Blue and
 * FastFwd/FastRew zoom into the picture, then the arrow keys move it.
 * FastRew shows the overview of the pictures with the whole picture.
 *
 * @param key     pressed key
 *
 * @return        the state of the control (osEnd: the replay ends)
 */
eOSState cDrmDeviceControl::ProcessKey(eKeys key)
{
	if (m_closing || !m_pPlayer->IsActive())
		return EndReplay(m_returnToMenu);

	if (m_pOverview) {
		int selected = m_pOverview->ProcessKey(key);
		if (selected != cPictureOverview::KEEP_OPEN)
			CloseOverview(selected);
		return osContinue;
	}

	CheckNewFile();

	// a key closes the message and is handled as usual
	if (key != kNone || m_message.TimedOut())
		m_message.Close();

	if (m_visible) {
		if (m_timeoutShow && time(nullptr) > m_timeoutShow) {
			Hide();
			ShowMode();
			m_timeoutShow = 0;
		} else if (m_modeOnly)
			ShowMode();
		else
			m_shown = ShowProgress(!m_shown) || m_shown;
	}

	if (m_timeSearchActive && key != kNone) {
		TimeSearchProcess(key);
		return osContinue;
	}

	if (key >= k1 && key <= k9) {
		DigitKey(key);
		return osContinue;
	}

	// a picture can't be played or positioned, the keys would clear it
	if (m_pPlayer->IsPicture()) {
		// a zoomed picture is moved with the arrow keys, Back shows it whole
		if (m_pDevice->GetPictureZoom() && !(key & k_Release)) {
			switch (int(RAWKEY(key))) {
				case kLeft:
				case kRight:
					PanPicture(RAWKEY(key) == kRight ? 1 : -1, 0);
					return osContinue;
				case kUp:
				case kDown:
					PanPicture(0, RAWKEY(key) == kDown ? 1 : -1);
					return osContinue;
				case kBack:
					m_pDevice->SetPictureZoom(0, 0, 0);
					ShowMessage(*cString::sprintf(tr("Zoom %d%%"), 100));
					return osContinue;
				default:
					break;
			}
		}

		switch (int(RAWKEY(key))) {
			case kPlay: case kPause: case kPlayPause: case kUp: case kDown:
				// start or stop the slideshow
				if (!(key & k_Release) && m_pPlayer->GetCurrentPlaylistEntry()) {
					bool on = RAWKEY(key) == kPlayPause ? !m_pPlayer->IsSlideshow() : RAWKEY(key) == kPlay || RAWKEY(key) == kUp;
					m_pPlayer->SetSlideshow(on);
					ShowMessage(on ? tr("Slideshow on") : tr("Slideshow off"));
				}
				return osContinue;
			case kLeft:
				if (!(key & k_Release))
					m_pPlayer->SkipToPrevEntry();
				return osContinue;
			case kRight:
				if (!(key & k_Release))
					m_pPlayer->SkipToNextEntry();
				return osContinue;
			case kGreen:
			case kYellow:
				if (key == kGreen || key == kYellow)
					m_pPlayer->Rotate(key == kYellow);
				return osContinue;
			case kRed:
				// the music to the pictures
				if (key == kRed) {
					Hide();
					cMediaplayerMenu::OpenMusicMenu();
				}
				return osContinue;
			case kPrev: case kNext:
				if (!m_pPlayer->HasMusic())
					break;
				if (!(key & k_Release))
					m_pPlayer->SkipMusic(RAWKEY(key) == kNext ? 1 : -1);
				return osContinue;
			case kBlue:
				if (key == kBlue)
					ZoomPicture(0);
				return osContinue;
			case kFastRew: case kFastFwd:
				// zooming out of the whole picture shows the overview
				if (key == kFastRew && !m_pDevice->GetPictureZoom())
					OpenOverview();
				else if (!(key & k_Release))
					ZoomPicture(RAWKEY(key) == kFastFwd ? 1 : -1);
				return osContinue;
			default:
				break;
		}
	}

	if (key == kPlayPause) {
		bool play, forward;
		int speed;
		GetReplayMode(play, forward, speed);
		if (speed >= 0)
			key = play ? kPlay : kPause;
		else
			key = play ? kPause : kPlay;
	}

	bool doShowMode = true;
	switch (int(key)) {
		// positioning
		case kPlay:
		case kUp:
			m_pPlayer->Play();
			break;
		case kPause:
		case kDown:
			m_pPlayer->Pause();
			break;
		case kFastRew | k_Release:
		case kLeft | k_Release:
			if (Setup.MultiSpeedMode)
				break;
			[[fallthrough]];
		case kFastRew:
		case kLeft:
			m_pPlayer->Backward();
			break;
		case kFastFwd | k_Release:
		case kRight | k_Release:
			if (Setup.MultiSpeedMode)
				break;
			[[fallthrough]];
		case kFastFwd:
		case kRight:
			m_pPlayer->Forward();
			break;
		case kRed:
			TimeSearch();
			break;
		case kGreen | k_Repeat:
			m_pPlayer->SkipSeconds(-Setup.SkipSecondsRepeat);
			break;
		case kGreen:
			m_pPlayer->SkipSeconds(-Setup.SkipSeconds);
			break;
		case kYellow | k_Repeat:
			m_pPlayer->SkipSeconds(Setup.SkipSecondsRepeat);
			break;
		case kYellow:
			m_pPlayer->SkipSeconds(Setup.SkipSeconds);
			break;
		case kStop:
			return EndReplay(m_returnToMenu);
		case kBlue:
			m_pDevice->NextZoomLevel();
			// unlike a queued message, it doesn't wait for a key (shown in the visible replay display)
			ShowMessage(m_pDevice->ZoomLevelString());
			doShowMode = false;
			break;
		default:
			doShowMode = false;
			switch (int(key)) {
				// playlist
				case kPrev:
					m_pPlayer->StartOrPrevEntry();
					break;
				case kNext:
					m_pPlayer->NextEntryOrEnd();
					break;
				case k0:
					// the playlist in the mediaplayer menu
					if (m_pPlayer->GetFirstPlaylistEntry()) {
						Hide();
						cMediaplayerMenu::OpenPlaylist();
					}
					break;
				// menu control
				case kOk:
					if (m_visible && !m_modeOnly) {
						Hide();
						doShowMode = true;
					} else
						Show();
					break;
				case kBack:
					return EndReplay(true);
				default:
					return osUnknown;
			}
	}

	if (doShowMode)
		ShowMode();

	return osContinue;
}
