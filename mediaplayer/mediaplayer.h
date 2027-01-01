// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file mediaplayer.h
 * Mediaplayer Header File
 *
 * @copyright 2020 zille.  All Rights Reserved.
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_MEDIAPLAYER_H
#define __DRMDEVICE_MEDIAPLAYER_H

#include <atomic>
#include <ctime>
#include <mutex>
#include <random>
#include <string>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

#include <vdr/player.h>
#include <vdr/plugin.h>
#include <vdr/recording.h>
#include <vdr/tools.h>

#include "../infomessage.h"
#include "pictureoverview.h"
#include "subtitle.h"

class cOutputDevice;

/**
 * Mediaplayer Related Stuff
 * @defgroup mediaplayer Mediaplayer
 */

bool IsRecordingPart(const char *);
bool IsMediaFile(const char *);
bool IsPictureFile(const char *);
bool IsAudioFile(const char *);
const char *MediaTag(const AVFormatContext *, const char *);
std::string RecordingUrl(const std::string &);

/**
 * Playlist Entry
 *
 * One file of a m3u playlist, the entries form a single linked list.
 *
 * @ingroup mediaplayer
 */
class cPlaylistEntry {
public:
	cPlaylistEntry(const std::string &);

	std::string OsdItemString(void);
	cPlaylistEntry* GetNextEntry(void) { return m_pNextEntry; }        ///< get the next entry (nullptr at the end)
	void SetNextEntry(cPlaylistEntry *entry) { m_pNextEntry = entry; } ///< set the next entry
	std::string GetPath(void) { return m_path; }                       ///< get the full path of the file
	std::string GetName(void) { return m_file.substr(0, m_file.find_last_of('.')); } ///< get the file name without extension
private:
	std::string m_path;                                 ///< full path of the file
	std::string m_file;                                 ///< file name
	std::string m_subFolder;                            ///< parent folder of the file
	std::string m_folder;                               ///< grandparent folder of the file
	/** next entry */
	cPlaylistEntry *m_pNextEntry = nullptr;
};

/**
 * Repeat mode of the playlist
 *
 * @ingroup mediaplayer
 */
enum class RepeatMode {
	Off,           ///< the playlist ends after the last entry
	Playlist,      ///< the playlist starts again after the last entry
	File,          ///< the current entry is played again
};

const char *RepeatModeText(RepeatMode);

/**
 * Media Player
 *
 * Player for the mediaplayer mode: reads a file or all files of a m3u
 * playlist with libavformat and sends the packets to the device.
 *
 * The play modes, the trick speeds and the positioning work like in VDR's
 * cDvbPlayer, so the replay behaves like the replay of a recording.
 *
 * @ingroup mediaplayer
 */
class cDrmDevicePlayer : public cPlayer, cThread {
public:
	cDrmDevicePlayer(const char *, cOutputDevice *, bool = false);
	virtual ~cDrmDevicePlayer();

	// positioning (like cDvbPlayer)
	void Play(void);
	void Pause(void);
	void Forward(void);
	void Backward(void);
	void SkipSeconds(int);
	void Goto(int, bool = false);
	bool CanSeek(void) { return m_seekable; }                                 ///< true, if the current file is seekable
	bool IsActive(void) { return cThread::Active(); }                         ///< true, if the player thread is running

	/** get the file with the resume positions (only in the main thread, see cPlugin::CacheDirectory()) */
	static std::string ResumeFile(void) { return std::string(cPlugin::CacheDirectory(PLUGIN_NAME_I18N)) + "/resume"; }
	/** get the file with the rotations of the pictures (only in the main thread) */
	static std::string RotationFile(void) { return std::string(cPlugin::CacheDirectory(PLUGIN_NAME_I18N)) + "/rotation"; }
	static std::string DurationFile(void) { return std::string(cPlugin::CacheDirectory(PLUGIN_NAME_I18N)) + "/duration"; } ///< durations of the files with a resume position
	static std::string WatchedFile(void) { return std::string(cPlugin::CacheDirectory(PLUGIN_NAME_I18N)) + "/watched"; }   ///< files, which were played to the end
	static constexpr size_t MAX_WATCHED = 1000;         ///< max. number of files, which were played to the end

	// cPlayer
	double FramesPerSecond(void) override { return m_fps; }                    ///< get the frame rate of the current file
	bool GetIndex(int &, int &, bool = false) override;
	bool GetFrameNumber(int &, int &) override;
	bool GetReplayMode(bool &, bool &, int &) override;
	void SetAudioTrack(eTrackType, const tTrackId *) override;
	void SetSubtitleTrack(eTrackType, const tTrackId *) override;

	// playlist
	void SetEntry(int);
	void NextEntry(void);
	void PrevEntry(void);
	bool HasNextEntry(void);
	bool HasPrevEntry(void);
	bool PrevChapter(void);
	bool NextChapter(void);
	void StartOrPrevEntry(void);
	void NextEntryOrEnd(void);
	int64_t ChapterPositionMs(void);
	void GotoChapter(int64_t);
	const char *GetSource(void) { return m_pSource; }                         ///< get the played file or playlist
	bool IsPicture(void) { return m_picture; }                                ///< true, if the current file is a picture
	void SetSlideshow(bool on) { m_slideshow = on; }                          ///< start or stop the slideshow
	bool IsSlideshow(void) { return m_slideshow; }                            ///< true, if the pictures change after the time of the slideshow
	void SkipToPrevEntry(void);
	void Rotate(bool);
	bool IsRotatableVideo(void) { return m_videoRotation >= 0; }             ///< true, if the gpu can rotate the current video
	bool ToggleAutoRotation(void);
	void SkipToNextEntry(void);
	void SetMusic(const std::string &);
	void SkipMusic(int step) { m_musicSkip += step; }                         ///< play another music file to the pictures
	bool HasMusic(void) { return m_hasMusic; }                                ///< true, if music is played to the pictures
	void ToggleRandomPlay(void);
	void NextRepeatMode(void);
	RepeatMode GetRepeatMode(void) { return m_repeat; }                       ///< get the repeat mode of the playlist
	bool IsRandomPlayActive(void) { return m_random; }                        ///< true, if random play is active
	void SetRandomPlay(bool);
	cPlaylistEntry *GetFirstPlaylistEntry(void) { return m_pFirstEntry; }     ///< get the first playlist entry
	cPlaylistEntry *GetCurrentPlaylistEntry(void) { return m_pCurrentEntry; } ///< get the currently played playlist entry
	int GetEntryNumber(int &);
	cPlaylistEntry *GetPrevPlaylistEntry(void);
	cPlaylistEntry *GetNextPlaylistEntry(void);
	int GetFile(std::string &, std::string &);
	std::vector<int64_t> GetChapters(void);

protected:
	void Activate(bool On) override;
	void Action(void) override;

private:
	/** play modes (like cDvbPlayer) */
	enum ePlayModes { pmPlay, pmPause, pmSlow, pmFast, pmStill };
	/** play directions (like cDvbPlayer) */
	enum ePlayDirs { pdForward, pdBackward };

	static constexpr int NORMAL_SPEED = 4;              ///< index of the '1' entry in SPEEDS
	static constexpr int MAX_SPEEDS = 3;                ///< offset of the maximum speed from normal speed in either direction
	static constexpr int SPEED_MULT = 12;               ///< speed multiplier
	static constexpr int MAX_VIDEO_SLOWMOTION = 63;     ///< max. trick speed value sent to the device
	static const int SPEEDS[];                          ///< trick speeds (like cDvbPlayer)

	bool PlayFile(const char *);
	void ReportUnplayableFile(const char *);
	bool OpenFile(const char *);
	int AddTracks(AVFormatContext *);
	void UpdateStreamDiscards(void);
	void SwitchAudioTrack(void);
	void SwitchSubtitleTrack(void);
	void CloseSubtitleDecoder(void);
	void DecodeSubtitle(const AVPacket *);
	void ProcessSubtitles(void);
	/** subtitle of a srt file */
	struct sExternalSubtitle {
		int64_t startPts;                   ///< start of the display (PES timebase)
		int64_t endPts;                     ///< end of the display (PES timebase)
		std::vector<std::string> lines;     ///< text lines
	};
	std::vector<sExternalSubtitle> ReadExternalSubtitles(const char *);
	void AddExternalSubtitles(void);
	void CloseFile(void);
	void ReadPlaylist(const char *);
	void ReadFolder(const char *, bool (*)(const char *));
	void SetEntries(const std::vector<std::string> &);
	cPlaylistEntry *PlaylistEntry(int);
	int PlaylistIndex(cPlaylistEntry *);
	void SetOrder(void);
	cPlaylistEntry *OrderEntry(int);
	cPlaylistEntry *NextOrderEntry(void);
	void SetCurrentEntry(cPlaylistEntry *);
	void StorePlayMode(void);

	void TrickSpeed(int);
	void Empty(void);
	bool Feed(void);
	bool FeedPacket(AVPacket *);
	void ShowStillPicture(void);
	void OpenCover(AVFormatContext *, int, const char *);
	void ShowCover(void);
	void ProcessMusic(void);
	bool OpenMusic(void);
	void StartMusic(void);
	bool FeedMusic(void);
	void CloseMusic(void);
	bool Seek(int64_t, bool);
	AVPacket *ReadPacket(void);
	AVPacket *ReadTrickFrame(bool);
	bool CheckBeginEnd(void);
	bool DeviceBuffersEmpty(void);
	int64_t GetPositionMs(void);
	int64_t PtsToPositionMs(int64_t);

	cPlaylistEntry *m_pFirstEntry = nullptr;            ///< first playlist entry
	std::atomic<cPlaylistEntry *> m_pCurrentEntry = nullptr; ///< currently played playlist entry (read by the menu)

	char *m_pSource;                                    ///< played file or playlist
	bool m_resumePlaylist = false;                      ///< true, if the entry of a stopped playlist is stored
	bool m_isPlaylist = false;                          ///< true, if the source is a m3u playlist (not a HLS stream), a folder or a picture or music file of a folder
	int m_entries = 0;                                  ///< number of playlist entries
	cOutputDevice *m_pDevice;                           ///< pointer to the device
	bool m_fromStart;                                   ///< true, if the first file is played from the start (not resumed)
	std::string m_resumeFile;                           ///< file with the resume positions (got in the main thread)
	std::string m_durationFile;                         ///< file with the durations (got in the main thread)
	std::string m_watchedFile;                          ///< file with the files played to the end (got in the main thread)
	std::string m_rotationFile;                         ///< file with the rotations of the pictures (got in the main thread)
	std::atomic<bool> m_stopFile = false;               ///< true, if the current file shall be stopped
	std::atomic<bool> m_random = false;                 ///< true, if random play is active
	std::mt19937 m_randomGenerator{std::random_device{}()}; ///< random generator for the random play
	std::atomic<RepeatMode> m_repeat = RepeatMode::Off; ///< repeat mode of the playlist
	std::mutex m_orderMutex;                            ///< mutex to protect the play order
	std::vector<cPlaylistEntry *> m_order;              ///< entries of the playlist in the play order
	int m_orderPos = 0;                                 ///< position of the current entry in the play order
	bool m_noModify = false;                            ///< true, if the next entry was already selected (don't advance)
	std::mutex m_fileMutex;                             ///< mutex to protect the file information below
	int m_fileNumber = 0;                               ///< number of the played files (incremented with every new file)
	std::string m_fileTitle;                            ///< title of the current file
	std::string m_filePath;                             ///< path of the current file
	std::vector<int64_t> m_chapters;                    ///< start positions of the chapters of the current file in ms

	// current file (protected by the thread lock)
	AVFormatContext *m_pFormat = nullptr;               ///< format context of the current file
	AVPacket *m_pPacket = nullptr;                      ///< packet, which wasn't accepted by the device yet
	AVFormatContext *m_pCoverFormat = nullptr;          ///< format context of the cover picture in the folder
	AVPacket *m_pCover = nullptr;                       ///< cover of the current music file or the shown picture (nullptr, if none)
	int m_audioIdx = -1;                                ///< index of the audio stream (-1, if none)
	int m_videoIdx = -1;                                ///< index of the video stream (-1, if none)
	static constexpr int NO_TRACK_REQUEST = -2;         ///< no track change was requested
	/** stream index of the audio track selected by the user */
	std::atomic<int> m_requestedAudioIdx = NO_TRACK_REQUEST;
	bool m_resyncAfterPause = false;                    ///< true, if the audio track changed in pause mode
	int m_subtitleIdx = -1;                             ///< index of the shown subtitle stream (-1, if none)
	/** stream index of the subtitle track selected by VDR or the user (-1: off) */
	std::atomic<int> m_requestedSubtitleIdx = NO_TRACK_REQUEST;
	AVCodecContext *m_pSubtitleCtx = nullptr;           ///< decoder of the shown subtitle stream
	cSubtitles m_subtitles;                             ///< shows the subtitles
	std::vector<sExternalSubtitle> m_externalSubtitles; ///< subtitles of the srt file of the current file
	int m_externalSubtitleIdx = -1;                     ///< track id - 1 of the srt file (the index after the streams, -1 if none)
	int64_t m_startTime = 0;                            ///< start time of the file (AV_TIME_BASE units)
	std::atomic<int64_t> m_durationMs = 0;              ///< duration of the file in ms (0, if unknown)
	std::atomic<double> m_fps = DEFAULTFRAMESPERSECOND; ///< frame rate of the file
	std::atomic<bool> m_seekable = false;               ///< true, if the file is seekable

	// replay state (like cDvbPlayer)
	ePlayModes m_playMode = pmPlay;                     ///< current play mode
	ePlayDirs m_playDir = pdForward;                    ///< current play direction
	int m_trickSpeed = NORMAL_SPEED;                    ///< index into SPEEDS

	int64_t m_seekMs = -1;                              ///< position to read from next (-1, if the reading continues)
	bool m_stillPending = false;                        ///< true, if a still picture shall be shown at m_seekMs
	std::atomic<bool> m_picture = false;                ///< true, if the current file is a picture (shown as still picture)
	std::atomic<bool> m_slideshow = false;              ///< true, if the pictures of the playlist change after a time
	std::atomic<int> m_rotation = 0;                    ///< clockwise rotation of the picture in degrees
	std::atomic<int> m_videoRotation = -1;              ///< clockwise rotation of the video in degrees (-1: no video, which can be rotated)
	std::atomic<int> m_streamRotation = 0;              ///< clockwise rotation of the video, which shows it upright
	std::atomic<bool> m_replayFile = false;             ///< true, if the current file is played again (e.g. a rotated picture)
	int64_t m_trickMs = 0;                              ///< position of the last frame sent in trick mode
	bool m_eof = false;                                 ///< true, if the end of the file was read
	bool m_bof = false;                                 ///< true, if the begin of the file was reached in backward trick mode
	cTimeMs m_stuckTimer;                               ///< time since the position doesn't change at the begin/end of the file
	int64_t m_stuckPositionMs = -1;                     ///< position at the begin/end of the file, which is checked for being stuck
	std::atomic<int64_t> m_positionMs = 0;              ///< last known playback position in ms
	std::atomic<int64_t> m_chapterJumpMs = -1;          ///< start of the chapter of the last jump in ms (-1, if none)
	std::atomic<int64_t> m_staleStc = AV_NOPTS_VALUE;   ///< stc after an Empty(), which doesn't belong to the new position

	// music to the pictures (protected by the thread lock)
	std::mutex m_musicMutex;                            ///< mutex to protect the music request
	std::string m_requestedMusic;                       ///< requested music file or playlist (empty: no music)
	bool m_musicRequest = false;                        ///< true, if the music shall be changed
	std::atomic<int> m_musicSkip = 0;                   ///< music files to skip
	std::atomic<bool> m_hasMusic = false;               ///< true, if music is played to the pictures
	std::vector<std::string> m_music;                   ///< music files
	size_t m_musicPos = 0;                              ///< index of the current music file
	AVFormatContext *m_pMusicFormat = nullptr;          ///< format context of the current music file
	int m_musicIdx = -1;                                ///< index of its audio stream
	int64_t m_musicStartTime = 0;                       ///< its start time (AV_TIME_BASE units)
	AVPacket *m_pMusicPacket = nullptr;                 ///< music packet, which wasn't accepted by the device yet
	bool m_musicStarted = false;                        ///< true, if the device plays the music
};

/**
 * Media Player Control
 *
 * The VDR control of the mediaplayer (keys, replay osd). Only one instance
 * exists at a time.
 *
 * @ingroup mediaplayer
 */
class cDrmDeviceControl : public cControl {
public:
	cDrmDeviceControl(const char *, cOutputDevice *, bool = false);
	virtual ~cDrmDeviceControl();

	void Show(void) override;
	void Hide(void) override;
	eOSState ProcessKey(eKeys) override;
	cOsdObject *GetInfo(void) override;
	static cDrmDeviceControl *Control() { return m_pControl; } ///< get the current control (nullptr, if none)
	static cDrmDevicePlayer *Player() { return m_pPlayer; }    ///< get the current player (nullptr, if none)
	void Close(void) { m_closing = true; }                     ///< close the control (end of playback)
	static cDrmDevicePlayer *StartFromMenu(const char *, cOutputDevice *, bool = false, const std::string & = "", const std::string & = "");

private:
	void ShowTimed(int = 0);
	void ShowMode(void);
	bool ShowProgress(bool);
	void TimeSearchDisplay(void);
	void TimeSearchProcess(eKeys);
	void TimeSearch(void);
	void CheckNewFile(void);
	eOSState EndReplay(bool);
	void ShowMessage(const char *);
	void ShowPrevNext(void);
	void DigitKey(eKeys);
	void ZoomPicture(int);
	void PanPicture(int, int);
	void OpenOverview(void);
	void CloseOverview(int);
	std::string DisplayTitle(void);
	void StopReplaying(void);

	static cDrmDeviceControl *m_pControl;               ///< the current control
	static cDrmDevicePlayer *m_pPlayer;                 ///< the current player
	cSkinDisplayReplay *m_pDisplayReplay = nullptr;     ///< replay display
	cOutputDevice *m_pDevice;                           ///< pointer to the device (zoom)
	std::atomic<bool> m_closing = false;                ///< true, if the control shall be closed
	bool m_returnToMenu = false;                        ///< true, if the replay was started in the mediaplayer menu
	std::string m_overviewFolder;                       ///< folder of the overview, where the replay was started (empty: none)
	std::string m_overviewItem;                         ///< item of the file menu, where the overview was opened

	// replay display (like cReplayControl)
	bool m_visible = false;                             ///< true, if the replay display is shown
	bool m_modeOnly = false;                            ///< true, if only the replay mode is shown
	bool m_shown = false;                               ///< true, if the progress was shown
	int m_lastCurrent = -1;                             ///< last shown position (frame index)
	int m_lastTotal = -1;                               ///< last shown total length (frame index)
	bool m_lastPlay = false;                            ///< last shown play mode
	bool m_lastForward = false;                         ///< last shown direction
	int m_lastSpeed = -2;                               ///< last shown speed (-2 = invalid)
	time_t m_timeoutShow = 0;                           ///< time, when the replay display is hidden (0 = never)
	cInfoMessage m_message;                             ///< message (e.g. the zoom level)
	cTimeMs m_updateTimer;                              ///< timer for the progress updates
	bool m_timeSearchActive = false;                    ///< true, if the time search is active
	bool m_timeSearchHide = false;                      ///< true, if the replay display is hidden after the time search
	int m_timeSearchTime = 0;                           ///< entered digits of the time search
	int m_timeSearchPos = 0;                            ///< number of entered digits of the time search

	int m_fileNumber = 0;                               ///< number of the file, which is shown
	std::string m_title;                                ///< title of the current file
	std::string m_path;                                 ///< path of the current file
	cMarks m_marks;                                     ///< the chapters of the current file (shown as marks)

	cPictureOverview *m_pOverview = nullptr;            ///< overview of the pictures (nullptr, if it isn't shown)
	std::vector<int> m_overviewEntries;                 ///< playlist index of the pictures of the overview
	int m_overviewCurrent = 0;                          ///< the picture, which was shown, when the overview opened
	bool m_overviewSlideshow = false;                   ///< true, if the slideshow continues after the overview
};

#endif
