// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file videorender.h
 * Video Renderer (Display) Header File
 *
 * @copyright 2009 - 2015 by Johns.  All Rights Reserved.
 * @copyright 2018 by zille.  All Rights Reserved.
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_VIDEORENDER_H
#define __DRMDEVICE_VIDEORENDER_H

#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

#include <xf86drmMode.h>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext_drm.h>
}

#ifdef USE_GLES
#include <gbm.h>
#include <EGL/egl.h>
#endif

#include <vdr/osd.h>
#include <vdr/thread.h>

#include "config.h"
#include "drmbuffer.h"
#ifdef USE_GLES
#include "drmdevice.h"
#endif
#include "drmhdr.h"
#include "grab.h"
#include "misc.h"
#include "queue.h"
#include "statemachine.h"

class cAmbientService;
class cAudioStream;
#ifndef USE_GLES
class cDrmDevice;
#endif
class cOutputDevice;

/**
 * Video Renderer
 *
 * @defgroup render Video Renderer
 */

/**
 * @addtogroup render
 * @{
 */

/**
 * Values of the connector property "Colorspace" (see the linux kernel's drm_connector.c)
 */
enum drmColorSpace {
	COLORSPACE_BT709_YCC = 2,      ///< BT.709 YCbCr (SDR)
	COLORSPACE_BT2020_RGB = 9      ///< BT.2020 RGB (HDR)
};

/**
 * Values of the connector property "max bpc" (the upper limit of the bits per color)
 */
enum drmMaxBpc {
	MAXBPC_SDR = 8,                ///< SDR output
	MAXBPC_HDR = 12                ///< HDR output
};

/**
 * Values of the plane property "COLOR_ENCODING" (enum drm_color_encoding of the linux kernel)
 */
enum drmColorEncoding {
	COLORENCODING_BT601 = 0,       ///< ITU-R BT.601 YCbCr
	COLORENCODING_BT709 = 1,       ///< ITU-R BT.709 YCbCr
	COLORENCODING_BT2020 = 2       ///< ITU-R BT.2020 YCbCr
};

/**
 * Values of the plane property "COLOR_RANGE" (enum drm_color_range of the linux kernel)
 */
enum drmColorRange {
	COLORRANGE_LIMITED = 0,        ///< limited range (16 - 235)
	COLORRANGE_FULL = 1            ///< full range (0 - 255)
};

/** @} */

/**
 * DRM Buffer Getting-Strategy
 *
 * Decides, which buffer of the pool is used for a new frame.
 *
 * @ingroup render
 */
class cBufferStrategy {
public:
	virtual ~cBufferStrategy() = default;
	/** Get a buffer from the pool for the given frame (primedata), nullptr if none is available */
	virtual cDrmBuffer *GetBuffer(cDrmBufferPool *, AVDRMFrameDescriptor *) = 0;
};

/**
 * DRM Buffer: Get a Buffer to Use Once
 *
 * @ingroup render
 */
class cBufferStrategyUseOnce : public cBufferStrategy {
public:
	cDrmBuffer *GetBuffer(cDrmBufferPool *, AVDRMFrameDescriptor *) override;
};

/**
 * DRM Buffer: Get a Hardware Buffer to Reuse
 *
 * @ingroup render
 */
class cBufferStrategyReuseHardware : public cBufferStrategy {
public:
	cDrmBuffer *GetBuffer(cDrmBufferPool *, AVDRMFrameDescriptor *) override;
};

/**
 * DRM Buffer: Get a Software Buffer to Reuse
 *
 * @ingroup render
 */
class cBufferStrategyReuseSoftware : public cBufferStrategy {
public:
	cDrmBuffer *GetBuffer(cDrmBufferPool *, AVDRMFrameDescriptor *) override;
};

/**
 * Strategy to Prepare DRM Buffer for Decoding
 *
 * Fills the drm buffer with the decoded frame and returns a DRM_PRIME frame,
 * which references the buffer.
 *
 * @ingroup render
 */
class cDecodingStrategy {
public:
	virtual ~cDecodingStrategy() = default;
	/** Prepare the buffer (drm fd) for the given frame, the input frame is consumed */
	virtual AVFrame *PrepareDrmBuffer(cDrmBuffer *, int, AVFrame *) = 0;
};

/**
 * Prepare DRM Buffer for Software Decoding
 *
 * @ingroup render
 */
class cDecodingStrategySoftware : public cDecodingStrategy {
public:
	AVFrame *PrepareDrmBuffer(cDrmBuffer *, int, AVFrame *) override;
};

/**
 * Prepare DRM Buffer for Hardware Decoding
 *
 * @ingroup render
 */
class cDecodingStrategyHardware : public cDecodingStrategy {
public:
	AVFrame *PrepareDrmBuffer(cDrmBuffer *, int, AVFrame *) override;
};

/**
 * Video Renderer
 *
 * This part is responsible to put all the parts together and display them on the screen
 *
 * @ingroup render
 */
class cVideoRender : public cThread {
public:
	cVideoRender(cOutputDevice *);
	~cVideoRender(void);

	int Init(void);
#ifdef USE_GLES
	cDrmDevice *DrmDevice(void) { return m_pDrmDevice; }  ///< get the drm device (for the gpu rotation)
#endif
	void ReInitDisplayMode(void);
	void Exit(void);
	void Stop(void);
	void Halt(void) { m_mutex.lock(); }                 ///< halt the display thread
	void Resume(void) { m_mutex.unlock(); }             ///< resume the halted display thread
	bool OsdResizePending(void) { return m_osdResizePending; } ///< true, if the osd has to be created in the size of the display mode
	void ResizeOsd(void);

	void SetVideoOutputPosition(const cRect &);
	void SetOsdSize(int, int);
	void SetScreenSize(int, int, double, bool);
	void SetDisplayMode(int);
	bool CanHandleMode(sDrmMode *);
	int64_t GetVideoClock(void) { return m_pts; }       ///< get the pts of the currently displayed frame
	void GetStats(int *, int *, int *);
	int64_t GetSyncOffsetMs(void) const { return m_syncOffsetMs; } ///< get the difference of the last a/v sync check (see FrameDropNecessary())
	void ResetFrameCounter(void);
	void Reset();
	void SetPlaybackPaused(bool pause) { m_videoPlaybackPaused = pause; }         ///< pause/resume the video playback
	void SetScheduleAudioResume(bool resume) { m_resumeAudioScheduled = resume; } ///< resume audio, as soon as it catches up with video
	/** pause the video playback at the given pts */
	void ScheduleVideoPlaybackPauseAt(int64_t ptsMs) { m_videoPlaybackPauseScheduledAt = ptsMs; }

	void ProcessEvents(void);
	/** select the buffer strategy again with the next frame */
	void ResetBufferReuseStrategy() { delete m_bufferReuseStrategy; m_bufferReuseStrategy = nullptr; }
	/** select the decoding strategy again with the next frame */
	void ResetDecodingStrategy() { delete m_decodingStrategy; m_decodingStrategy = nullptr; }
	/** select the pip buffer strategy again with the next frame */
	void ResetPipBufferReuseStrategy() { delete m_pipBufferReuseStrategy; m_pipBufferReuseStrategy = nullptr; }
	/** select the pip decoding strategy again with the next frame */
	void ResetPipDecodingStrategy() { delete m_pipDecodingStrategy; m_pipDecodingStrategy = nullptr; }

	// OSD
	void OsdClear(void);
	void OsdDraw(int, int, int, int, int, const uint8_t *, int, int);

	// TrickSpeed/ Stillpicture
	void SetTrickSpeed(double, bool, bool);
	bool IsTrickSpeed(void) { return m_trickspeed; }               ///< true, if trick speed is active
	bool IsForwardTrickspeed(void) { return m_forwardTrickspeed; } ///< true, if trick speed plays forward
	void SetStillpicture(bool active) { m_stillpicture = active; } ///< enable/disable still picture mode
	bool IsStillpicture(void) { return m_stillpicture; }           ///< true, if a still picture is displayed
	bool IsPlaybackPaused(void) { return m_videoPlaybackPaused; }  ///< true, if the video playback is paused (also while buffering)

	// Grab
	int TriggerGrab(void);
	void ClearGrabBuffers(void);
	cGrabBuffer *GetGrabbedVideoBuffer(void) { return &m_grabVideo; } ///< get the grabbed video
	cGrabBuffer *GetGrabbedOsdBuffer(void) { return &m_grabOsd; }     ///< get the grabbed osd
	cGrabBuffer *GetGrabbedPipBuffer(void) { return &m_grabPip; }     ///< get the grabbed pip video

	// DRM
	int DrmHandleEvent(void);
	bool CanHandleHdr(void);
	bool UseHdr(int *);
	void SetHdrMode(int mode) { m_hdrMode = mode; }           ///< set the HDR output mode (::HdrMode)

	// Frame and buffer
	bool DisplayFrame();
	int GetFramesFilled(void) { return m_drmBufferQueue.Size(); }  ///< get the number of frames waiting for display
	void PushMainFrame(AVFrame *);
	void PushPipFrame(AVFrame *);
	int64_t GetOutputPtsMs(void);
	void DisplayBlackFrame(void);
	void HoldLastFrame(void);
	void ReleaseHeldFrame(void);
	bool RequestHeldFrameRelease(void);
	void RequestBlackFrame(void) { m_blackFrameRequested = true; } ///< show black instead of the last frame (by the render thread)
	bool IsLastFrameHeld(void) { return m_lastFrameHeld || m_pipLastFrameHeld; }                        ///< true, if the last frame of the previous stream (main or pip) is held
	bool IsHeldFrameReleaseRequested(void) { return m_heldFrameReleaseRequested && IsLastFrameHeld(); } ///< true, if the held frame is about to be released
	void ClearDecoderToDisplayQueue(void);
	bool IsOutputBufferFull(void);
	void SetDisplayOneFrameThenPause(bool pause) { m_displayOneFrameThenPause = pause; } ///< display one more frame, then pause
	void SchedulePlaybackStartAtPtsMs(int64_t, bool = false);
	void ScheduleResyncAtPtsMs(int64_t ptsMs) { m_scheduleResyncAtPtsMs = ptsMs; }       ///< force a resync at the given pts
	cQueue<cDrmBuffer> *GetMainOutputBuffer(void) { return &m_drmBufferQueue; }          ///< get the queue of frames to be displayed
	cQueue<cDrmBuffer> *GetPipOutputBuffer(void) { return &m_pipDrmBufferQueue; }        ///< get the queue of pip frames to be displayed

#ifdef USE_GLES
	// GLES
	void DisableOglOsd(void) { m_disableOglOsd = true; }               ///< use the software osd instead of OpenGL/ES
	void EnableOglOsd(void) { m_disableOglOsd = false; }               ///< use the OpenGL/ES osd
	bool OglOsdDisabled(void) { return m_disableOglOsd; }              ///< true, if the OpenGL/ES osd is disabled
	EGLSurface EglSurface(void) { return m_pDrmDevice->EglSurface(); } ///< get the EGL surface
	EGLDisplay EglDisplay(void) { return m_pDrmDevice->EglDisplay(); } ///< get the EGL display
	EGLContext EglContext(void) { return m_pDrmDevice->EglContext(); } ///< get the EGL context
	int GlInitiated(void) { return m_pDrmDevice->GlInitiated(); }      ///< true, if the OpenGL/ES context is initialized
#endif

	// PIP
	void SetPipActive(bool on) { m_pipActive = on; }    ///< enable/disable the pip window
	void ClearPipDecoderToDisplayQueue(bool = false);
	void SetPipSize(bool);

	/** true, if frames are waiting for display or the current frame is repeated */
	bool PresentationPending(void) { return m_framePresentationCounter != 0 || !m_drmBufferQueue.IsEmpty(); }

	/** see AV_SYNC_THRESHOLD_AUDIO_BEHIND_VIDEO_MS */
	static constexpr int GetAudioBehindVideoThresholdMs(void) { return AV_SYNC_THRESHOLD_AUDIO_BEHIND_VIDEO_MS; }
	/** see AV_SYNC_THRESHOLD_AUDIO_BEHIND_VIDEO_START_MS */
	static constexpr int GetAudioBehindVideoStartThresholdMs(void) { return AV_SYNC_THRESHOLD_AUDIO_BEHIND_VIDEO_START_MS; }

protected:
	void Action(void) override;

private:
	cOutputDevice *m_pDevice;           ///< pointer to cOutputDevice
	cAudioStream *m_pAudio;             ///< pointer to cAudioStream
	cDeviceConfig *m_pConfig;           ///< pointer to cDeviceConfig
	std::mutex m_mutex;                 ///< mutex for thread control
	std::vector<Event> m_eventQueue;    ///< event queue for incoming events
	std::atomic<double> m_refreshRateHz; ///< screen refresh rate in Hz

	constexpr static int VIDEO_RENDER_QUEUE_MAX = 5;                ///< maximum number of frames in the render queue
	cQueue<cDrmBuffer> m_drmBufferQueue{VIDEO_RENDER_QUEUE_MAX};    ///< queue for DRM buffers to be displayed
	cQueue<cDrmBuffer> m_pipDrmBufferQueue{VIDEO_RENDER_QUEUE_MAX}; ///< queue for PIP DRM buffers to be displayed
	constexpr static size_t PIP_QUEUE_RESERVE = 1;                  ///< pip frames, which stay in the queue after a page flip
	static_assert(PIP_QUEUE_RESERVE + 3 <= VIDEO_RENDER_QUEUE_MAX, "room for two deinterlaced frames and more until the next page flip");
	std::atomic<double> m_trickspeedFactor = 0;      ///< current trick speed
	std::atomic<bool> m_trickspeed = false;          ///< true, if trickspeed is active
	std::atomic<bool> m_forwardTrickspeed = true;    ///< true, if trickspeed plays forward
	std::atomic<bool> m_stillpicture = false;        ///< true, if stillpicture is active
	std::atomic<int> m_framePresentationCounter = 0; ///< number of times the current frame has to be shown (for slow-motion)
	int m_numWrongProgressive = 0;                   ///< counter for progressive frames sent in an interlaced stream
	                                                 ///< (only used for logging)

	std::atomic<int64_t> m_syncOffsetMs = AV_NOPTS_VALUE; ///< difference of the last a/v sync check (AV_NOPTS_VALUE: none yet)

	std::atomic<bool> m_startgrab = false; ///< internal flag to trigger grabbing
	cCondVar m_grabCond;                   ///< condition gets signalled, if renederer finished to clone the grabbed buffers
	cGrabBuffer m_grabOsd;                 ///< keeps the current grabbed osd
	cGrabBuffer m_grabVideo;               ///< keeps the current grabbed video
	cGrabBuffer m_grabPip;                 ///< keeps the current grabbed pip video
	cAmbientService *m_pAmbient;           ///< provides the image for ambient lighting plugins, owned by the device

	/**
	 * Sync Corridor
	 *
	 * The current sync logic drops all old audio data at playback start to start with nearly the same
	 * audio and video pts. So the theoretical initial AV-diff is 0ms. However, the real one isn't because
	 * it takes some time from BufferingThresholdReached() to the first AV Sync.
	 * The tolerance window historically changed from -25/+55ms (original softhddevice) to -5/+35 (softhddevice-drm)
	 * up to -20/20ms, which is a symmetrical window around the theoretical 0ms-sync-destination.
	 * The AV-diff is mostly stable once synched (except for the consequences of ClockDriftCompensation) but has
	 * outliers ~3-4ms from time to time due to audio pts fluctuation.
	 * Now, if the initial sync was done to -4ms and such an outlier arrives, we land at -7ms, the frame is dropped
	 * and our new AV-diff is +14ms now. This can be avoided by the -20/+20ms window.
	 */
	constexpr static int AV_SYNC_THRESHOLD_AUDIO_BEHIND_VIDEO_MS = 20;        ///< threshold in ms, when to duplicate video frames to keep audio and video in sync
	constexpr static int AV_SYNC_THRESHOLD_AUDIO_AHEAD_VIDEO_MS  = 20;        ///< threshold in ms, when to drop video frames to keep audio and video in sync
	constexpr static int AV_SYNC_THRESHOLD_AUDIO_BEHIND_VIDEO_START_MS = -15; ///< Playback is started, as soon as (video - audio) is smaller than this threshold in ms.
	                                                                          ///< (video - audio):
	                                                                          ///< -20ms       -15ms           0ms           +20ms
	                                                                          ///<   |           |              |              |
	                                                                          ///<   |           |              |              AUDIO_BEHIND_VIDEO_MS: duplicate frames above
	                                                                          ///<   |           AUDIO_BEHIND_VIDEO_START_MS: start the video at or below
	                                                                          ///<   -AUDIO_AHEAD_VIDEO_MS: drop frames below
	int m_startCounter = 0;             ///< counter for displayed frames, indicates a video start
	int m_framesDuped = 0;              ///< number of frames duplicated
	int m_framesDropped = 0;            ///< number of frames dropped
	bool m_lastFrameWasDropped = false; ///< true, if the last frame was dropped
	int64_t m_lastFramePtsMs = AV_NOPTS_VALUE; ///< pts of the previous frame (shown or dropped)
	double m_refreshCarry = 0;          ///< rest of the refreshes of the previous frames (see FrameRefreshes())
	int m_cadenceOffsetMs = 0;          ///< a/v offset of the cadence, when the next frame is shown (the a/v sync doesn't correct it)
	constexpr static int64_t MAX_FRAME_GAP_MS = 200; ///< a larger pts gap isn't a frame duration (e.g. a jump)
	AVRational m_timebase{1, PTSTICKS}; ///< timebase used for pts, set by first RenderFrame()
	std::mutex m_timebaseMutex;         ///< mutex used around m_timebase
	std::atomic<int64_t> m_pts = AV_NOPTS_VALUE; ///< current video PTS
	std::mutex m_grabMutex;             ///< mutex around grabbing

	cRect m_videoRect;                  ///< rect of the currently displayed video
	cSize m_videoRectScreen;            ///< screen size of m_videoRect
	bool m_videoIsScaled = false;       ///< true, if the currently displayed video is scaled
	int m_pipScalePercent;              ///< scale factor for pip
	int m_pipLeftPercent;               ///< left margin for pip
	int m_pipTopPercent;                ///< top margin for pip

	cDrmDevice *m_pDrmDevice;           ///< pointer cDrmDevice object
	cDrmBuffer *m_pBufOsd = nullptr;    ///< pointer to osd drm buffer object
	cDrmBuffer m_bufBlack;              ///< black drm buffer object
	cDrmBuffer *m_pCurrentlyDisplayed = nullptr;    ///< pointer to currently displayed DRM buffer
	cDrmBuffer *m_pCurrentlyPipDisplayed = nullptr; ///< pointer to currently displayed DRM buffer
	bool m_osdShown = false;            ///< set, if osd is shown currently
	bool m_osdPlaneCanScale = true;     ///< false, if the osd plane can't scale the osd to the display mode
	int m_osdWidth = 0;                 ///< width of the osd in the device
	int m_osdHeight = 0;                ///< height of the osd in the device
	bool m_osdResizePending = false;    ///< the osd plane can't show the osd in the display mode, it is created anew

	std::atomic<bool> m_lastFrameHeld = false;             ///< the last frame of the previous stream stays on the screen (see HoldLastFrame())
	std::atomic<bool> m_heldFrameReleaseRequested = false; ///< the decoder thread requests to release the held frame
	std::atomic<bool> m_blackFrameRequested = false;       ///< the mediaplayer requests black (e.g. a music file without cover)

	std::atomic<bool> m_videoPlaybackPaused = true;                        ///< set, if playback is frozen (used for pause)
	std::atomic<bool> m_resumeAudioScheduled = false;                      ///< set, if audio resume is scheduled after a pause
	std::atomic<int64_t> m_videoPlaybackPauseScheduledAt = AV_NOPTS_VALUE; ///< if set, video will be paused at the given pts
	std::atomic<bool> m_displayOneFrameThenPause = false;                  ///< set, if only one frame shall be displayed and then pause playback
	std::atomic<int64_t> m_schedulePlaybackStartAtPtsMs = AV_NOPTS_VALUE;  ///< if set, frames with PTS older than this will be dropped
	static constexpr int MAX_START_WITH_AUDIO_SKIP_MS = 1000;              ///< max. time, which is skipped to start the video with the heard audio
	std::atomic<bool> m_startWithAudio = false;                            ///< the scheduled playback start skips the frames, which are older than the playing audio
	std::atomic<int64_t> m_scheduleResyncAtPtsMs = AV_NOPTS_VALUE;         ///< if set, a resync (enter state BUFFERING) will be forced at the given pts

	cDrmBufferPool m_drmBufferPool;                                        ///< pool of drm buffers
	cDrmBufferPool m_pipDrmBufferPool;                                     ///< PIP pool of drm buffers
	std::atomic<cBufferStrategy *> m_bufferReuseStrategy = nullptr;        ///< strategy to select drm buffers
	std::atomic<cBufferStrategy *> m_pipBufferReuseStrategy = nullptr;     ///< strategy to select drm buffers
	std::atomic<cDecodingStrategy *> m_decodingStrategy = nullptr;         ///< strategy for decoding setup
	std::atomic<cDecodingStrategy *> m_pipDecodingStrategy = nullptr;      ///< strategy for decoding setup
	int m_framesPerFlipCycle = 1;                                          ///< number of pageflips over which a single video frame should be presented
	                                                                       ///< 1 in progressive display mode
	                                                                       ///< 2 in interlaced display mode, to skip the sync and present an (interleaved) frame 2 times
	int m_flipCounter = 0;                                                 ///< page flip counter
	uint64_t m_vblankSequence = 0;                                         ///< vblank counter at the last update of m_fieldCounter
	uint64_t m_vblankNs = 0;                                               ///< time of this vblank (0: unknown, the page flips are counted)
	uint64_t m_fieldCounter = 0;                                           ///< fields since the modesetting (even: top field)
	bool m_vblankStepLogged = false;                                       ///< a different step of the vblank counter was logged
	int m_bottomFieldFirst = -1;                                           ///< the last frame started with the bottom field (for the log, -1: unknown)
	bool m_pageFlipped = false;                                            ///< the last DisplayFrame() did a page flip

	cHdrMetadata m_pHdrMetadata;                             ///< hdr metadata object
	bool m_hasDoneHdrModeset = false;                        ///< true, if we ever created an hdr blob and did a modesetting
	std::atomic<int> m_hdrMode;                              ///< HDR output mode (::HdrMode)
	int m_videoColorEncoding = -1;                           ///< COLOR_ENCODING of the video plane (-1: not set)
	int m_videoColorRange = -1;                              ///< COLOR_RANGE of the video plane (-1: not set)

#ifdef USE_GLES
	bool m_disableOglOsd;                      ///< set, if ogl osd is disabled
	struct gbm_bo *m_bo;                       ///< pointer to current gbm buffer object
	struct gbm_bo *m_pOldBo;                   ///< pointer to old gbm buffer object (for later free)
	struct gbm_bo *m_pNextBo;                  ///< pointer to next gbm buffer object (for later free)
#endif

	std::atomic<bool> m_pipActive = false;     ///< true, if pip should be displayed

	std::atomic<bool> m_pipLastFrameHeld = false; ///< the last pip frame of the previous channel stays in the pip window
	bool m_pipShowBlack = false;                  ///< the pip window shows black until the first frame of the new channel
	cRect m_pipBlackRect;                         ///< position of the black pip window (of the last pip frame)

	void SetVideoClock(int64_t pts) { m_pts = pts; }    ///< set the pts of the currently displayed frame
	bool PageFlip(cDrmBuffer *, cDrmBuffer *);
	int SetVideoBuffer(cDrmBuffer *);
	int SetPipBlackBuffer(void);
	void ShowPipBlackFrame(void);
	void ReleasePipHeldFrame(void);
	int SetOsdBuffer(drmModeAtomicReqPtr);
	int SetPipBuffer(cDrmBuffer *);
	int CommitBuffer(cDrmBuffer *, cDrmBuffer *);
	void InitBuffers(void);
	bool TestOsdPlaneScaling(void);
	void SetSoftOsdPlane(drmModeAtomicReqPtr);
	void DeleteBuffers(void);
	void CreateGrabBuffers(bool);
	bool FrameDropNecessary(int64_t, int64_t);
	void LogDroppedDuped(int64_t, int64_t, int);
	int64_t PtsToMs(int64_t);
	void PushFrame(AVFrame *, bool, std::atomic<cBufferStrategy*> &, std::atomic<cDecodingStrategy*> &, cQueue<cDrmBuffer> *, cDrmBufferPool *, bool);
	int GetFramePresentationCount(int64_t);
	int FrameRefreshes(int64_t);
	bool IsFrameTick(AVFrame *);
	void SetVblankReference(void);
	void UpdateFieldCounter(void);
	void SetColorSpace(struct hdr_output_metadata);
	void RestoreColorSpace(void);
	void SetVideoPlaneColor(drmModeAtomicReqPtr, const AVFrame *);
#ifdef USE_GLES
	int EGLSwapBuffers(void);
#endif
};

#endif
