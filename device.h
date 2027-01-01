// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file device.h
 * Output Device Header File
 *
 * @copyright 2011 - 2015 by Johns.  All Rights Reserved.
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_OUTPUT_DEVICE_H
#define __DRMDEVICE_OUTPUT_DEVICE_H

#include <atomic>
#include <mutex>
#include <string>

extern "C"
{
#include <libavcodec/avcodec.h>
}

#include <vdr/device.h>
#include <vdr/osd.h>
#include <vdr/status.h>
#include <vdr/thread.h>

#include "config.h"
#include "hardwaredevice.h"
#include "jittertracker.h"
#include "pes.h"
#include "statemachine.h"
#include "statistics.h"
#include "services/zapcache_service.h"

class cAudioDecoder;
class cAudioStream;
class cDeviceOsdProvider;
class cDvbSpuDecoder;
class cAmbientService;
class cGrabber;
class cGpuRotation;
class cOutputDevice;
class cPipHandler;
class cPipReceiver;
class cSpuDecoder;
class cStateMachine;
class cVideoRender;
class cVideoStream;

/**
 * Output Device Implementation
 * @defgroup device Device
 */

/**
 * @addtogroup device
 * @{
 */

/**
 * Streams, which are currently played
 */
enum PlaybackMode {
	NONE,                  ///< nothing has been received yet
	AUDIO_AND_VIDEO,       ///< audio and video
	AUDIO_ONLY,            ///< audio only (e.g. radio)
	VIDEO_ONLY             ///< video only
};

/** @} */

/**
 * Output Device Implementation
 *
 * The VDR output device: receives the audio and video data from VDR, holds the
 * audio and video streams, the renderer, the osd provider and the pip handler
 * and controls them by the state machine (cStateMachine).
 *
 * The decoders, streams and the renderer only exist in attached state.
 *
 * @ingroup device
 */
class cOutputDevice : public cDevice, public cStatus {
public:
	cOutputDevice(cDeviceConfig *);
	virtual ~cOutputDevice(void);

	//
	// VDR cPlugin interface (wrapped by cPluginDrmDevice)
	//
	bool Initialize(void);
	int Start(void);
	void Stop(void);
	void MainThreadHook(void);
	void ReportChannelSwitchEvent(bool);
	void ReportFrameCorrection(int, int);

	//
	// VDR cDevice interface
	//
protected:
	void MakePrimaryDevice(bool) override;
public:
	cString DeviceName(void) const override { return "drmdevice"; } ///< name of the device
	bool HasDecoder(void) const override;

	// SPU facilities
	cSpuDecoder * GetSpuDecoder(void) override;

	// Image grab facilities
	uchar *GrabImage(int &, bool, int, int, int) override;

	// Video format facilities
	void SetVideoDisplayFormat(eVideoDisplayFormat) override;
	void SetVideoFormat(bool) override;
	void GetVideoSize(int &, int &, double &) override;
	void GetOsdSize(int &, int &, double &) override;

	// Audio facilities
protected:
	void SetVolumeDevice(int) override;

	// Player facilities
	bool CanReplay(void) const override;
	bool SetPlayMode(ePlayMode) override;
	int PlayVideo(const uchar *, int) override;
	int PlayAudio(const uchar *, int, uchar) override;
public:
	int PlayTs(const uchar *, int, bool = false) override;
	static int PlayBufferedTs(void *, const uchar *, int);
	int64_t GetSTC(void) override;
	cRect CanScaleVideo(const cRect &, int) override;
	void ScaleVideo(const cRect & = cRect::Null) override;
	void TrickSpeed(int, bool) override;
	void Clear(void) override;
	void Play(void) override;
	void Freeze(void) override;
	void StillPicture(const uchar *, int) override;
	bool Poll(cPoller &, int = 0) override;
	bool Flush(int = 0) override;
#if APIVERSNUM >= 30014
	bool DrainDevice(void) override;
#endif

	//
	// VDR cStatus interface
	//
protected:
	void ChannelSwitch(const cDevice *, int, bool) override;
	void Replaying(const cControl *, const char *, const char *, bool) override;

	//
	// cOutputDevice public API
	//
public:
	cDeviceConfig *Config(void) { return m_pConfig; }          ///< get the plugin config
	cVideoStream *VideoStream(void) { return m_pVideoStream; } ///< get the main video stream (nullptr, if detached)
	cVideoRender *Render(void) { return m_pRender; }           ///< get the renderer (nullptr, if detached)
	cAudioStream *Audio(void) { return m_pAudio; }             ///< get the audio stream (nullptr, if detached)

	// Playback, display and decoder
	void SetDisableDeint(void);
	void SetDecoderFallbackToSw(bool);
	void SetHdrMode(int);
	cAmbientService *Ambient(void) { return m_pAmbient; }  ///< get the ambient image service
	void SetChannelSwitchMode(ChannelSwitchMode mode) { m_channelSwitchMode = mode; }  ///< set the channel switch mode
	void SetDisplayMode(int);
	void SetDisplayModePlayback(int);
	/** true, if audio starts before a/v sync in transfer mode */
	bool FastChannelSwitchAudioInTransferMode(void) { return m_channelSwitchMode == CHANNEL_SWITCH_FAST_AUDIO && Transferring(); }
	/** true, if a fast channel switch mode is used in transfer mode */
	bool FastChannelSwitchInTransferMode(void) { return m_channelSwitchMode != CHANNEL_SWITCH_AVSYNC && Transferring(); }
	bool CheckPlaybackStartConditions(void);
	bool CheckAudioPlaybackStartConditions(void);
	bool IsVideoOnlyPlayback(void) { return m_playbackMode == VIDEO_ONLY; }  ///< true, if only video is played
	bool IsAudioOnlyPlayback(void) { return m_playbackMode == AUDIO_ONLY; }  ///< true, if only audio is played

	// Zoom
	int GetZoom(void);
	int GetZoomLevel(void) const { return m_zoomLevel; }      ///< get the active zoom level (0 = off)
	bool SetZoomLevel(int);
	int NextZoomLevel(void);
	cString ZoomLevelString(int);
	cString ZoomLevelString(void) { return ZoomLevelString(GetZoomLevel()); } ///< describe the active zoom level
	void SetPictureZoom(int, int, int);
	int GetPictureZoom(void) const { return m_pictureZoom; }  ///< get the zoom-in factor of the picture of the mediaplayer
	void GetZoomPan(int &x, int &y) const { x = m_zoomPanX; y = m_zoomPanY; } ///< get the pan of the zoomed picture (see ZoomRects())
	bool ZoomChanged(void) { return m_zoomChanged.exchange(false); } ///< true once, if the zoom changed

	// Osd
#ifdef USE_GLES
	int MaxSizeGPUImageCache(void);
	int OglOsdIsDisabled(void);
	void SetDisableOglOsd(void);
	void SetEnableOglOsd(void);
#endif
	void OsdClose(void);
	void OsdDraw(int, int, int, int, int, const uint8_t *, int, int);
	void SetOsdSize(int, int);
	void SetScreenSize(int, int);

	// Audio
	int GetVideoAudioDelayMs(void);
	int GetMinBufferFillLevelThresholdMs(void) { return MIN_BUFFER_FILL_LEVEL_THRESHOLD_MS; } ///< get the minimum buffer fill level to start playback
	void SetPassthroughOn(bool);
	bool IsPassthroughOn(void) const { return m_passthroughOn; }                              ///< true, if the passthrough is switched on
	void TogglePassthrough(void) { SetPassthroughOn(!m_passthroughOn); }                      ///< switch the passthrough on or off (not stored)
	void SetReplaySpeed(int);
	int GetReplaySpeed(void) const { return m_replaySpeed; }                                  ///< get the tempo of a replay in % (100: normal)
	int GetReplayTempoPercent(void);
	cString PassthroughString(void);
	void ResetChannelId(void);

	// Logging, statistics
	void GetStats(int *, int *, int *);
	bool GetAvOffsetMs(int &);
	std::string GetAudioDeviceName(void);
	bool GetAudioBufferMs(int &);
	int GetEldPassthroughMask(void);
	void ToggleStatistics(void) { m_statistics.Toggle(); }  ///< switch the statistics overlay on or off
	/** true, if the statistics overlay is switched on */
	bool IsStatisticsShown(void) { return m_statistics.IsShown(); }
	const cTsVideoCheck &GetTsVideoCheck(void) const { return m_tsVideoCheck; } ///< checks the video TS packets
	void ResetTsVideoCheckCounters(void) { m_tsVideoCheck.ResetCounters(); }   ///< reset the counters of the lost, damaged and scrambled video TS packets

	// Mediaplayer
	bool SetAudioCodec(enum AVCodecID, AVCodecParameters *, AVRational);
	void SetVideoCodec(enum AVCodecID, AVCodecParameters *, AVRational);
	void SetMediaStreams(bool, bool);
	void SetPictureRotation(int);
	void SetVideoRotation(int);
#ifdef USE_GLES
	bool CanRotateVideo(void) { return true; }   ///< true, if the gpu rotates the videos (see SetVideoRotation())
#else
	bool CanRotateVideo(void) { return false; }  ///< true, if the gpu rotates the videos (see SetVideoRotation())
#endif
	void ShowBlackVideo(void);
	void SetMediaplayerActive(bool active) { m_mediaplayerActive = active; }  ///< the mediaplayer of the plugin plays (selects its display mode)
	int PlayAudioPkts(AVPacket *);
	int PlayVideoPkts(AVPacket *);
	void StillPicturePkt(AVPacket *);

	// Detach/ attach
	void Detach(void);
	void Attach(void);
	bool IsDetached(void) const;
	std::unique_lock<std::mutex> LockAttached(void) const;
	void ResetOsdProvider(void) { m_pOsdProvider = nullptr; } ///< forget the osd provider (deleted by VDR)
	/** true, if the osd provider exists */
	bool IsOsdProviderSet(void) const { return m_pOsdProvider != nullptr; }
	void SetStartDetached(void) { m_forceDetached = true; }   ///< start the plugin in detached state
	bool IsDraining(void) { return m_draining; }              ///< true, if the device waits for empty buffers

	// Pip
	int PlayPipVideo(const uchar *, int);
	void SetDrmCanDisplayPip(bool canDisplay) { m_drmCanDisplayPip = canDisplay; }     ///< set, if the drm device has a plane for pip
	bool UsePip(void) { return m_drmCanDisplayPip && !m_disablePip && !IsDetached(); } ///< true, if pip can be used
	void ResetPipStream(bool = false);
	void ToggleRenderPipPosition(void) { m_pipUseAlt = !m_pipUseAlt; }  ///< toggle the pip position (normal/alternative)
	// wrapper functions
	void SetDisablePip(void) { m_disablePip = true; }   ///< disable pip (workaround option)
	bool PipIsEnabled(void);
	void PipEnable(void);
	bool PipEnableChannel(int);
	void PipDisable(void);
	void PipToggle(void);
	void PipChannelChange(int);
	void PipChannelSwap(bool);
	void PipSwapPosition(void);
	void PipSetSize(void);
	void SetRenderPipSize(void);
	void SetRenderPipActive(bool);

	// state transitioning functions
	void TriggerEvent(const Event&);
	void TriggerDetachEvent(void);
	bool VideoArrivedInAudioOnlyPlayback(void);
	bool AudioArrivedInVideoOnlyPlayback(void);
	bool VideoDisabledInPlayback(void);
	bool TryResetPipStream(void);

	void LeaveState(State);
	void EnterState(State);
	void HandleStillPicture(const StillPictureEvent &);
	void HandleDisplayModeChange(const sDrmMode &);
	void HaltVideoThreads(void);
	void ResumeVideoThreads(void);
#ifdef USE_GLES
	bool HaltOpenGlThread(void);
	void ResumeOpenGlThread(void);
#endif
	bool IsDetachForced(void);
	void SetDetachForced(void) { m_forceDetached = true; }  ///< stay detached (until Attach())
	int InitAudio(bool);
	void ResetVideoFilter(void);
	void SetTrickSpeed(double, bool, bool);
	bool SchedulePlaybackStart(void);
	void ScheduleResyncAtPtsMs(int64_t);
	void ResumeFromPause(void);
	void PausePlayback(bool);
	void ResumePlayback(void);

private:
	static constexpr int MIN_BUFFER_FILL_LEVEL_THRESHOLD_MS = 450; ///< min buffering threshold in ms
	static constexpr int REPLAY_TEMPO_CHECK_MS = 1000;             ///< interval of the check of the replay tempo
	static constexpr int REPLAY_TEMPO_END_MARGIN_S = 10;           ///< the tempo is normal near the end (e.g. timeshift reaches the live picture)

	std::unique_ptr<cStateMachine> m_pStateMachine;     ///< the state machine

	bool m_initialized = false;                     ///< true, if the plugin had a successful Initialize()
	std::atomic<bool> m_draining = false;           ///< true, if the device is in draining mode (waiting for empty buffers)
	std::atomic<bool> m_flushing = false;           ///< true, while a player waits in Flush() for empty buffers
	std::mutex m_eventMutex;                        ///< mutex to protect event queue
	bool m_needsMakePrimary = false;                ///< true, if device should be made a primary device after attach
	cDvbSpuDecoder *m_pSpuDecoder = nullptr;        ///< pointer to spu decoder
	cDeviceConfig *m_pConfig;                       ///< pointer to cDeviceConfig object
	cVideoRender *m_pRender = nullptr;              ///< pointer to cVideoRender object (nullptr, if detached)
	cVideoStream *m_pVideoStream = nullptr;         ///< pointer to main video stream (nullptr, if detached)
	cAudioStream *m_pAudio = nullptr;               ///< pointer to cAudioStream object (nullptr, if detached)
	cAudioDecoder *m_pAudioDecoder = nullptr;       ///< pointer to cAudioDecoder object
	cDeviceOsdProvider *m_pOsdProvider = nullptr;   ///< pointer to cDeviceOsdProvider object
	cHardwareDevice *m_pHardwareDevice = nullptr;   ///< pointer to hardware device description
	cEventHandler *m_pEventHandler = nullptr;       ///< event handler thread
	cReassemblyBufferVideo m_videoReassemblyBuffer; ///< video pes reassembly buffer
	cReassemblyBufferAudio m_audioReassemblyBuffer; ///< audio pes reassembly buffer
	cJitterTracker m_audioJitterTracker{"audio"};   ///< audio jitter tracker
	cJitterTracker m_videoJitterTracker{"video"};   ///< video jitter tracker
	/** current channel switch mode */
	std::atomic<ChannelSwitchMode> m_channelSwitchMode = CHANNEL_SWITCH_AVSYNC;
	bool m_logPlaybackStart = true;                 ///< log the duration until the playback started
	bool m_liveTv = false;                          ///< the playback is the live view (transfer mode), its last picture stays at a channel switch
	std::atomic<bool> m_mediaplayerActive = false;  ///< the mediaplayer of the plugin plays (see SetMediaplayerActive())
	std::atomic<int> m_zoomLevel = 0;               ///< active zoom level (0 = off, reset with every new content)
	std::atomic<int> m_pictureZoom = 0;             ///< zoom-in factor of the picture of the mediaplayer in 1/10 % (0 = off)
	std::atomic<int> m_zoomPanX = 0;                ///< horizontal pan of the zoomed picture
	std::atomic<int> m_zoomPanY = 0;                ///< vertical pan of the zoomed picture
	std::atomic<bool> m_zoomChanged = false;        ///< the zoom changed, the shown frame needs a page flip
	std::atomic<bool> m_passthroughOn = false;      ///< passthrough is switched on (setup or toggle)
	std::atomic<int> m_replaySpeed = 100;           ///< tempo of a replay in % (setup or SVDRP)
	std::atomic<bool> m_restartReplay = false;      ///< the replay starts again with the new tempo (see RestartReplay())
	cTimeMs m_replayTempoTimer;                     ///< interval of the check of the replay tempo
	cStatisticsOverlay m_statistics{this};          ///< statistics over the picture

	std::atomic<PlaybackMode> m_playbackMode = NONE; ///< current playback mode
	int m_audioChannelID = -1;       ///< current audio channel ID
	cGrabber *m_pGrab = nullptr;     ///< pointer to grabber object (nullptr, if detached)
#ifdef USE_GLES
	cGpuRotation *m_pGpuRotation = nullptr; ///< rotates the main video with the gpu (nullptr, if detached)
#endif
	cAmbientService *m_pAmbient = nullptr; ///< provides the image for ambient lighting plugins (exists also, if detached)

	cVideoStream *m_pPipStream = nullptr; ///< pointer to pip video stream (nullptr, if detached)
	cReassemblyBufferVideo m_pipReassemblyBuffer; ///< pip pes reassembly buffer
	cPipHandler *m_pPipHandler = nullptr; ///< pointer to pip handler (exists also in detached state)
	ZapCacheService_v1_0 m_zapCache = {}; ///< service interface of the zapcache plugin (empty without the plugin, set in Start())
	std::atomic<bool> m_zapCacheSwitch = false; ///< the current channel switch started with the buffer of the zapcache plugin

	cTsVideoCheck m_tsVideoCheck;                    ///< checks the video TS packets for lost and damaged packets
	std::atomic<bool> m_videoDamagePending = false;  ///< a video TS packet was lost or damaged, the next video PES is damaged
	std::atomic<bool> m_dropVideo = false;           ///< drop the video up to the next key frame
	std::atomic<bool> m_restartVideoDecoder = false; ///< restart the decoder with the next video frame (the key frame)

	std::mutex m_sizeMutex;          ///< mutex to lock screen size (which is accessed by different threads)
	std::mutex m_grabMutex;          ///< protects the grabber against a detach
	std::atomic<bool> m_osdSizeChanged = false; ///< the main thread tells VDR the new osd size
	std::atomic<bool> m_receivedAudio = false; ///< flag if audio packets have been received
	std::atomic<bool> m_receivedVideo = false; ///< flag if video packets have been received
	std::atomic<bool> m_receivedValidAudio = false; ///< flag if valid audio packets have been received
	std::atomic<bool> m_receivedValidVideo = false; ///< flag if valid video packets have been received
	bool m_pipUseAlt = false;        ///< use alternative pip position
	bool m_drmCanDisplayPip = true;  ///< true, if the drm device is able to display a pip video
	bool m_disablePip = false;       ///< true, if pip was disabled by the user
	int m_volume = 0;                ///< track the volume in the device (for attach)

	int m_osdWidth = 0;              ///< osd width
	int m_osdHeight = 0;             ///< osd height
	int m_screenWidth = 0;           ///< screen width
	int m_screenHeight = 0;          ///< screen height

	bool m_forceDetached = false; ///< start the plugin in detached state
	bool m_externalPlayerActive = false; ///< true, if we detached for an external player

	int PlayVideoInternal(cVideoStream *, cReassemblyBufferVideo *, const uchar *, int, bool, bool);
	void ResetVideoDamage(void);
	bool DropDamagedVideo(void);
	void FlushAudio(void);
	void UpdateReplayTempo(void);
	void RestartReplay(cControl *);
	bool VideoStreamStarted(void);
	void DeleteDecoderAndOutput(void);
	void ResetPipStreamLocked(bool = false);
	int64_t GetFirstAudioPtsMsToPlay();
	int64_t GetAudibleAudioPtsMs(void);
	int64_t GetFirstVideoPtsMsToPlay();
	int GetBufferFillLevelThresholdMs();
	int GetPassthroughSetting(void);
	void SetDrain(bool);
};

#endif
