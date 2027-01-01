// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file videorender.cpp
 * Video Renderer (Display)
 *
 * This file defines cVideoRender, which includes all methods to
 * bring the video and osd to display.
 *
 * @copyright 2009 - 2015 by Johns.  All Rights Reserved.
 * @copyright 2018 by zille.  All Rights Reserved.
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>

#ifdef USE_GLES
#include <gbm.h>
#include <EGL/egl.h>
#endif

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext_drm.h>
}

#include <drm_fourcc.h>
#include <vdr/osd.h>
#include <vdr/remux.h>
#include <vdr/thread.h>
#include <xf86drmMode.h>

#include "audio.h"
#include "config.h"
#include "device.h"
#include "drmdevice.h"
#include "drmhdr.h"
#include "ambient.h"
#include "grab.h"
#include "logger.h"
#include "misc.h"
#include "queue.h"
#include "statemachine.h"
#include "videorender.h"
#include "videostream.h"

/**
 * Create the video renderer
 *
 * @param device         pointer to cOutputDevice
 */
cVideoRender::cVideoRender(cOutputDevice *device)
	: cThread("drmdev display"),
	  m_pDevice(device),
	  m_pAudio(m_pDevice->Audio()),
	  m_pConfig(m_pDevice->Config()),
	  m_grabOsd("OSD"),
	  m_grabVideo("VIDEO"),
	  m_grabPip("PIP"),
	  m_pAmbient(device->Ambient()),
	  m_pDrmDevice(new cDrmDevice(this, m_pConfig)),
	  m_hdrMode(m_pConfig->ConfigVideoEnableHDR)
{
#ifdef USE_GLES
	m_disableOglOsd = m_pConfig->ConfigDisableOglOsd;
	m_bo = nullptr;
	m_pNextBo = nullptr;
	m_pOldBo = nullptr;
#endif
	SetPipSize(m_pConfig->ConfigPipUseAlt);
}

/**
 * Destroy the video renderer
 */
cVideoRender::~cVideoRender(void)
{
	LOGDEBUG2(L_DRM, "videorender: %s", __FUNCTION__);

	Stop();

	delete m_pDrmDevice;
}

/**
 * Clear (empty) the decoder to display queue
 */
void cVideoRender::ClearDecoderToDisplayQueue(void)
{
	m_drmBufferQueue.Clear();
	m_drmBufferPool.DestroyAllExcept(m_pCurrentlyDisplayed);

	if (m_pCurrentlyDisplayed)
		m_pCurrentlyDisplayed->SetDestroyAfterUse(true);
}

/**
 * Clear (empty) the pip decoder to display queue
 *
 * At a channel switch, the pip window is closed or keeps its size and position
 * and shows black or the last frame (setup PipChannelSwitchMode), until the new
 * channel shows its first frame. The last frame is destroyed after use then.
 *
 * Must be called with the render thread halted.
 *
 * @param channelSwitch    a new channel follows, otherwise the pip window is cleared
 */
void cVideoRender::ClearPipDecoderToDisplayQueue(bool channelSwitch)
{
	m_pipDrmBufferQueue.Clear();

	if (channelSwitch && m_pConfig->ConfigPipChannelSwitchMode == PIP_SWITCH_LAST_FRAME && m_pCurrentlyPipDisplayed && m_pCurrentlyPipDisplayed->frame) {
		m_pipDrmBufferPool.DestroyAllExcept(m_pCurrentlyPipDisplayed);
		m_pCurrentlyPipDisplayed->SetDestroyAfterUse(true);
		m_pipLastFrameHeld = true;
		return;
	}

	if (channelSwitch && m_pConfig->ConfigPipChannelSwitchMode == PIP_SWITCH_BLACK) {
		ShowPipBlackFrame();
	} else {
		m_pipShowBlack = false;
		m_pipLastFrameHeld = false;
	}

	m_pipDrmBufferPool.DestroyAllExcept(nullptr);
	m_pCurrentlyPipDisplayed = nullptr;
}

/**
 * Show black in the pip window instead of the current pip frame
 *
 * The black window gets the position and size of the last pip frame. The current
 * pip frame isn't used anymore after the page flip, the caller destroys it.
 */
void cVideoRender::ShowPipBlackFrame(void)
{
	if (m_pCurrentlyPipDisplayed) {
		m_pipBlackRect = m_pCurrentlyPipDisplayed->GetScreenRect();
		m_pipShowBlack = m_pipBlackRect.Width() > 0 && m_pipBlackRect.Height() > 0;
	}

	m_pCurrentlyPipDisplayed = nullptr;
	m_pipLastFrameHeld = false;

	if (m_pipShowBlack)
		PageFlip(nullptr, nullptr);
}

/**
 * Release the held last pip frame of the previous channel, black is shown instead
 *
 * Called by the render thread (see RequestHeldFrameRelease()).
 */
void cVideoRender::ReleasePipHeldFrame(void)
{
	cDrmBuffer *held = m_pCurrentlyPipDisplayed;

	ShowPipBlackFrame();

	if (held) {
		av_frame_free(&held->frame);
		held->Destroy();
	}
}

/**
 * Rectangle on the screen (in drm plane coordinates)
 *
 * @ingroup render
 */
struct sRect {
	uint64_t x;    ///< x position
	uint64_t y;    ///< y position
	uint64_t w;    ///< width
	uint64_t h;    ///< height
};

/**
 * Fits the video frame into a given area
 *
 * @param frame        AVFrame with frame dimensions and aspect ratio information
 * @param dispX        x offset of video area
 * @param dispY        y offset of video area
 * @param dispWidth    width of video area
 * @param dispHeight   height of video area
 *
 * @return             the new computed video area or the given area if no frame was given
 */
static sRect ComputeFittedRect(AVFrame *frame, uint64_t dispX, uint64_t dispY, uint64_t dispWidth, uint64_t dispHeight)
{
	if (!frame || dispWidth == 0 || dispHeight == 0)
		return { dispX, dispY, dispWidth, dispHeight };

	double frameWidth = frame->width > 0 ? frame->width : 1.0;
	double frameHeight = frame->height > 0 ? frame->height : 1.0;
	AVRational sar = frame->sample_aspect_ratio.num ? frame->sample_aspect_ratio : AnamorphicHdSar(frame->width, frame->height);
	double frameSar = av_q2d(sar) ? av_q2d(sar) : 1.0;
	double dispAspect = static_cast<double>(dispWidth) / static_cast<double>(dispHeight);
	double frameAspect = frameWidth / frameHeight * frameSar;

	double picWidthD = dispWidth;
	double picHeightD = dispHeight;

	if (dispAspect > frameAspect) {
		// letterbox horizontally (frame narrower than display)
		picWidthD = dispHeight * frameAspect;
		if (picWidthD <= 0 || picWidthD > dispWidth)
			picWidthD = dispWidth;
	} else {
		// pillarbox vertically (frame wider than display)
		picHeightD = dispWidth / frameAspect;
		if (picHeightD <= 0 || picHeightD > dispHeight)
			picHeightD = dispHeight;
	}

	// round to the nearest pixel
	uint64_t picWidth = std::llround(std::max(0.0, picWidthD));
	uint64_t picHeight = std::llround(std::max(0.0, picHeightD));

	int64_t offsetX = static_cast<int64_t>(dispWidth) - static_cast<int64_t>(picWidth);
	int64_t offsetY = static_cast<int64_t>(dispHeight) - static_cast<int64_t>(picHeight);
	uint64_t posX = dispX + static_cast<uint64_t>(std::max<int64_t>(0, offsetX / 2));
	uint64_t posY = dispY + static_cast<uint64_t>(std::max<int64_t>(0, offsetY / 2));

	return { posX, posY, picWidth, picHeight };
}

/**
 * Set the hdr metadata and the kms color space in one modesetting
 *
 * @param hdrData   hdr metadata
 */
void cVideoRender::SetColorSpace(struct hdr_output_metadata hdrData)
{
	drmModeAtomicReqPtr modeReq;
	const uint32_t flags = DRM_MODE_ATOMIC_ALLOW_MODESET;
	uint32_t blobID = 0;

	if (m_pDrmDevice->CreateHdrBlob(&hdrData, sizeof(hdrData), &blobID)) {
		LOGERROR("videorender: %s: HDR: Failed to create hdr property blob.", __FUNCTION__);
		return;
	}

	if (!(modeReq = m_pDrmDevice->ModeAtomicAlloc()))
		LOGFATAL("videorender: %s: cannot allocate atomic request (%d): %m", __FUNCTION__, errno);

	m_pDrmDevice->SetConnectorColorspace(modeReq, m_pHdrMetadata.GetColorPrimaries() == AVCOL_PRI_BT2020 ? COLORSPACE_BT2020_RGB : COLORSPACE_BT709_YCC);
	// 12 bit, because some drivers offer YCbCr 4:2:2 for 2160p50/60 only with it
	int bpc = m_pDrmDevice->SetConnectorMaxBpc(modeReq, m_pHdrMetadata.IsHdr() ? MAXBPC_HDR : MAXBPC_SDR);

	// the metadata is added last, so it can be removed again
	int cursor = drmModeAtomicGetCursor(modeReq);
	m_pDrmDevice->SetConnectorHdrOutputMetadata(modeReq, blobID);

	LOGDEBUG2(L_DRM, "videorender: %s: HDR: connector %d -> Colorspace %s, max bpc %d", __FUNCTION__,
		m_pDrmDevice->ConnectorId(), m_pHdrMetadata.GetColorPrimaries() == AVCOL_PRI_BT2020 ? "BT2020_RGB" : "BT709_YCC", bpc);

	if (m_pDrmDevice->ModeAtomicCommit(modeReq, flags, nullptr) != 0) {
		// the driver rejects the metadata, set the color space without it
		LOGERROR("videorender: %s: HDR: cannot set the color space with the hdr metadata (%d): %m", __FUNCTION__, errno);
		drmModeAtomicSetCursor(modeReq, cursor);
		if (m_pDrmDevice->ModeAtomicCommit(modeReq, flags, nullptr) != 0) {
			m_pDrmDevice->ModeAtomicFree(modeReq);
			m_pDrmDevice->DestroyHdrBlob(blobID);
			LOGFATAL("videorender: %s: cannot set atomic mode (%d): %m", __FUNCTION__, errno);
		}
	}

	m_pDrmDevice->ModeAtomicFree(modeReq);
	m_pDrmDevice->DestroyHdrBlob(blobID);
	SetVblankReference();

	m_hasDoneHdrModeset = true;
}

/**
 * Restore color space, max bpc, color encoding and color range
 * to BT709, 8 bit and the limited range
 */
void cVideoRender::RestoreColorSpace(void)
{
	drmModeAtomicReqPtr modeReq;
	const uint32_t flags = DRM_MODE_ATOMIC_ALLOW_MODESET;

	if (!(modeReq = m_pDrmDevice->ModeAtomicAlloc()))
		LOGFATAL("videorender: %s: cannot allocate atomic request (%d): %m", __FUNCTION__, errno);

	m_pDrmDevice->SetConnectorHdrOutputMetadata(modeReq, 0);
	m_pDrmDevice->SetConnectorColorspace(modeReq, COLORSPACE_BT709_YCC);
	m_pDrmDevice->SetConnectorMaxBpc(modeReq, MAXBPC_SDR);
	m_pDrmDevice->SetVideoPlaneColorEncoding(modeReq, COLORENCODING_BT709);
	m_pDrmDevice->SetVideoPlaneColorRange(modeReq, COLORRANGE_LIMITED);

	if (m_pDrmDevice->ModeAtomicCommit(modeReq, flags, nullptr) != 0) {
		m_pDrmDevice->ModeAtomicFree(modeReq);
		LOGFATAL("videorender: %s: cannot set atomic mode (%d): %m", __FUNCTION__, errno);
	}

	m_pDrmDevice->ModeAtomicFree(modeReq);
	SetVblankReference();

	m_hasDoneHdrModeset = false;
	m_videoColorEncoding = -1;
	m_videoColorRange = -1;
}

/**
 * Get the color encoding of a frame
 *
 * Without colorspace information, HD frames are BT.709 and SD frames BT.601.
 *
 * @param frame      video frame
 */
static drmColorEncoding ColorEncoding(const AVFrame *frame)
{
	switch (frame->colorspace) {
	case AVCOL_SPC_BT470BG:
	case AVCOL_SPC_SMPTE170M:
		return COLORENCODING_BT601;
	case AVCOL_SPC_BT709:
		return COLORENCODING_BT709;
	case AVCOL_SPC_BT2020_NCL:
	case AVCOL_SPC_BT2020_CL:
		return COLORENCODING_BT2020;
	default:
		if (frame->color_primaries == AVCOL_PRI_BT2020)
			return COLORENCODING_BT2020;
		// sd frames, which are scaled to 1080 lines, keep their width
		return frame->width <= 720 || frame->height <= 576 ? COLORENCODING_BT601 : COLORENCODING_BT709;
	}
}

/**
 * Set the color encoding and range of the video plane for a frame
 *
 * The properties are only added to the request, if they change.
 *
 * @param modeReq    atomic mode request
 * @param frame      video frame
 */
void cVideoRender::SetVideoPlaneColor(drmModeAtomicReqPtr modeReq, const AVFrame *frame)
{
	int encoding = ColorEncoding(frame);
	int range = frame->color_range == AVCOL_RANGE_JPEG ? COLORRANGE_FULL : COLORRANGE_LIMITED;

	if (encoding == m_videoColorEncoding && range == m_videoColorRange)
		return;

	bool encodingSet = m_pDrmDevice->SetVideoPlaneColorEncoding(modeReq, encoding) >= 0;
	bool rangeSet = m_pDrmDevice->SetVideoPlaneColorRange(modeReq, range) >= 0;

	LOGDEBUG2(L_DRM, "videorender: %s: plane %d -> COLOR_ENCODING %d%s, COLOR_RANGE %d%s", __FUNCTION__,
		m_pDrmDevice->VideoPlane()->GetId(), encoding, encodingSet ? "" : " (not supported)",
		range, rangeSet ? "" : " (not supported)");

	m_videoColorEncoding = encoding;
	m_videoColorRange = range;
}

/**
 * Modesetting for video
 *
 * @param[in] buf    drm video buffer to display
 *
 * @retval 1         no modesetting was done
 * @retval 0         modesetting was done
 */
int cVideoRender::SetVideoBuffer(cDrmBuffer *buf)
{
	if (!buf)
		return 1;

	AVFrame *frame = buf->frame;

	if (frame) {
		int colorTrc = frame->color_trc;
		if (UseHdr(&colorTrc)) {
			struct hdr_output_metadata hdrData;
			AVFrameSideData *sd1 = nullptr;
			AVFrameSideData *sd2 = nullptr;
			if (colorTrc == frame->color_trc) {
				sd1 = av_frame_get_side_data(frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
				sd2 = av_frame_get_side_data(frame, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
			}

			if (CanHandleHdr() && !m_pHdrMetadata.Build(&hdrData, frame->color_primaries, colorTrc, sd1, sd2)) {
				SetColorSpace(hdrData);
			}
		} else if (m_hasDoneHdrModeset) {
			// HDR was switched off (or the sink doesn't report it anymore)
			RestoreColorSpace();
			m_pHdrMetadata.Reset();
		}
		m_pConfig->StatHdrActive = m_pHdrMetadata.IsHdr();   // for the statistics
	}

	// set display dimensions as default
	uint64_t dispWidth = m_pDrmDevice->DisplayWidth();
	uint64_t dispHeight = m_pDrmDevice->DisplayHeight();
	uint64_t dispX = 0;
	uint64_t dispY = 0;

	cDrmPlane *videoPlane = m_pDrmDevice->VideoPlane();

	// get video size and position (scaled to the current display mode)
	if (m_videoIsScaled) {
		dispX = m_videoRect.X() * dispWidth / m_videoRectScreen.Width();
		dispY = m_videoRect.Y() * dispHeight / m_videoRectScreen.Height();
		dispWidth = m_videoRect.Width() * dispWidth / m_videoRectScreen.Width();
		dispHeight = m_videoRect.Height() * dispHeight / m_videoRectScreen.Height();
	}

	// fit frame into display
	sRect fittedRect = ComputeFittedRect(frame, dispX, dispY, dispWidth, dispHeight);

	// zoom into the frame (not into a scaled video), the plane crops the source
	cRect screen(dispX, dispY, dispWidth, dispHeight);
	cRect dest(fittedRect.x, fittedRect.y, fittedRect.w, fittedRect.h);
	cRect crop;
	int panX, panY;
	m_pDevice->GetZoomPan(panX, panY);
	ZoomRects(buf->Width(), buf->Height(), m_videoIsScaled ? 0 : m_pDevice->GetZoom(), screen, dest, crop, panX, panY);

	// now set the plane parameters
	videoPlane->SetParams(m_pDrmDevice->CrtcId(), buf->Id(),
		dest.X(), dest.Y(), dest.Width(), dest.Height(),
		crop.X(), crop.Y(), crop.Width(), crop.Height());

	buf->SetSizeOnScreen(dest.X(), dest.Y(), dest.Width(), dest.Height()); // remember for grab
	buf->SetCropRect(crop.X(), crop.Y(), crop.Width(), crop.Height());

	return 0;
}

/**
 * Modesetting for osd
 *
 * @param modeReq  atomic mode request
 *
 * @retval 1       osd is not dirty, do nothing
 * @retval 0       osd modesetting was done
 */
int cVideoRender::SetOsdBuffer(drmModeAtomicReqPtr modeReq)
{
	if (!m_pBufOsd || !m_pBufOsd->IsDirty())
		return 1;

	cDrmPlane *videoPlane = m_pDrmDevice->VideoPlane();
	cDrmPlane *osdPlane = m_pDrmDevice->OsdPlane();

	// We had draw activity on the osd buffer
	if (m_pDrmDevice->UseZpos()) {
		videoPlane->SetZpos(m_osdShown ? m_pDrmDevice->ZposPrimary() : m_pDrmDevice->ZposOverlay());
		osdPlane->SetZpos(m_osdShown ? m_pDrmDevice->ZposOverlay() : m_pDrmDevice->ZposPrimary());
		videoPlane->SetPlaneZpos(modeReq);
		osdPlane->SetPlaneZpos(modeReq);

		LOGDEBUG2(L_DRM, "videorender: %s: SetPlaneZpos: video->plane_id %d -> zpos %" PRIu64 ", osd->plane_id %d -> zpos %" PRIu64 "", __FUNCTION__,
			videoPlane->GetId(), videoPlane->GetZpos(),
			osdPlane->GetId(), osdPlane->GetZpos());
	}

	uint64_t crtcW = m_osdShown ? m_pDrmDevice->DisplayWidth() : 0;
	uint64_t crtcH = m_osdShown ? m_pDrmDevice->DisplayHeight() : 0;
	uint64_t srcW = m_osdShown ? m_pBufOsd->Width() : 0;
	uint64_t srcH = m_osdShown ? m_pBufOsd->Height() : 0;

	// now set the plane parameters
	osdPlane->SetParams(m_pDrmDevice->CrtcId(), m_pBufOsd->Id(),
		0, 0, crtcW, crtcH,
		0, 0, srcW, srcH);

	m_pBufOsd->SetSizeOnScreen(0, 0, crtcW, crtcH); // remember for grab

	m_pBufOsd->MarkClean();
	return 0;
}

/**
 * Modesetting for pip
 *
 * @param[in] buf    drm video buffer to display
 *
 * @retval 1         no modesetting was done
 * @retval 0         modesetting was done
 */
int cVideoRender::SetPipBuffer(cDrmBuffer *buf)
{
	if (!buf || !m_pipActive || m_videoIsScaled)
		return 1;

	AVFrame *frame = buf->frame;

	// set display dimensions as default
	uint64_t dispWidth = m_pDrmDevice->DisplayWidth();
	uint64_t dispHeight = m_pDrmDevice->DisplayHeight();
	uint64_t dispX = 0;
	uint64_t dispY = 0;

	cDrmPlane *pipPlane = m_pDrmDevice->PipPlane();

	// Get video size and position
	if (m_videoIsScaled) {
		dispWidth = m_videoRect.Width();
		dispHeight = m_videoRect.Height();
		dispX = m_videoRect.X();
		dispY = m_videoRect.Y();
	}

	// fit frame into display
	sRect fittedRect = ComputeFittedRect(frame, dispX, dispY, dispWidth, dispHeight);

	// compute pip window with given scaling and positioning values from menu
	int64_t centerOffsetX = static_cast<int64_t>(dispWidth) - static_cast<int64_t>(fittedRect.w);
	int64_t centerOffsetY = static_cast<int64_t>(dispHeight) - static_cast<int64_t>(fittedRect.h);
	centerOffsetX = std::max<int64_t>(0, centerOffsetX / 2);
	centerOffsetY = std::max<int64_t>(0, centerOffsetY / 2);

	double crtcWD = fittedRect.w * m_pipScalePercent / 100.0;
	double crtcHD = fittedRect.h * m_pipScalePercent / 100.0;
	uint64_t crtcW = std::llround(crtcWD);
	uint64_t crtcH = std::llround(crtcHD);

	double spaceW = dispWidth - crtcW - centerOffsetX;
	double spaceH = dispHeight - crtcH - centerOffsetY;

	uint64_t crtcX = dispX + std::llround(spaceW * m_pipLeftPercent / 100.0 + centerOffsetX * m_pipScalePercent / 100.0);
	uint64_t crtcY = dispY + std::llround(spaceH * m_pipTopPercent / 100.0 + centerOffsetY * m_pipScalePercent / 100.0);

	// now set the plane parameters
	pipPlane->SetParams(m_pDrmDevice->CrtcId(), buf->Id(),
		crtcX, crtcY, crtcW, crtcH,
		0, 0, buf->Width(), buf->Height());

	buf->SetSizeOnScreen(crtcX, crtcY, crtcW, crtcH); // remember for grab

	return 0;
}

/**
 * Modesetting for the black pip window at a channel switch (see ShowPipBlackFrame())
 *
 * The pip window shows a part of the black buffer of the video plane in the size
 * of the window, so nothing is scaled.
 *
 * @retval 1         no modesetting was done
 * @retval 0         modesetting was done
 */
int cVideoRender::SetPipBlackBuffer(void)
{
	if (!m_pipShowBlack || !m_pipActive || m_videoIsScaled || !m_bufBlack.Id())
		return 1;

	m_pDrmDevice->PipPlane()->SetParams(m_pDrmDevice->CrtcId(), m_bufBlack.Id(),
		m_pipBlackRect.X(), m_pipBlackRect.Y(), m_pipBlackRect.Width(), m_pipBlackRect.Height(),
		0, 0, std::min<int>(m_pipBlackRect.Width(), m_bufBlack.Width()), std::min<int>(m_pipBlackRect.Height(), m_bufBlack.Height()));

	return 0;
}

/**
 * Commit the frame to the hardware
 *
 * @param buf        video drm buffer
 * @param pip        pip drm buffer
 *
 * @retval 0         modesetting and commit was done, need to process outstanding DRM events
 * @retval -1        no modesetting and commit was done
 */
int cVideoRender::CommitBuffer(cDrmBuffer *buf, cDrmBuffer *pip)
{
	enum modeSetLevel {
		MODESET_OSD   = (1 << 0),
		MODESET_VIDEO = (1 << 1),
		MODESET_PIP   = (1 << 2)
	};

	int modeSet = 0;
	cDrmPlane *videoPlane = m_pDrmDevice->VideoPlane();
	cDrmPlane *osdPlane = m_pDrmDevice->OsdPlane();
	cDrmPlane *pipPlane = m_pDrmDevice->PipPlane();
	drmModeAtomicReqPtr modeReq;
	uint32_t flags = DRM_MODE_PAGE_FLIP_EVENT;

	if (!(modeReq = m_pDrmDevice->ModeAtomicAlloc())) {
		LOGERROR("videorender: %s: cannot allocate atomic request (%d): %m", __FUNCTION__, errno);
		return -1;
	}

	// handle the video plane
	// If no new video is available, set the old buffer again, if available.
	// This is necessary to recognize a size-change in SetVideoBuffer().
	// Though this is not expensive, maybe we should only call that, if size really changed.
	if (!SetVideoBuffer(buf) || !SetVideoBuffer(m_pCurrentlyDisplayed)) {
		videoPlane->SetPlane(modeReq);
		cDrmBuffer *shown = buf ? buf : m_pCurrentlyDisplayed;
		if (shown->frame)
			SetVideoPlaneColor(modeReq, shown->frame);
		modeSet |= MODESET_VIDEO;
//		LOGDEBUG2(L_DRM, "videorender: %s: SetPlane Video (fb = %" PRIu64 ")", __FUNCTION__, videoPlane->GetFbId());
	}

	// handle the pip plane
	if (pipPlane->GetId()) {
		if (!SetPipBuffer(pip) || !SetPipBuffer(m_pCurrentlyPipDisplayed) || !SetPipBlackBuffer())
			pipPlane->SetPlane(modeReq);
		else
			pipPlane->ClearPlane(modeReq);

		modeSet |= MODESET_PIP;
	}

	// handle the osd plane (not, while it can't be shown in the display mode)
	if (!SetOsdBuffer(modeReq)) {
		osdPlane->SetPlane(modeReq);
		modeSet |= MODESET_OSD;
//		LOGDEBUG2(L_DRM, "videorender: %s: SetPlane OSD %d (fb = %" PRIu64 ")", __FUNCTION__, m_osdShown, osdPlane->GetFbId());
	}

	// return without an atomic commit (no video frame and osd activity)
	if (!modeSet) {
		m_pDrmDevice->ModeAtomicFree(modeReq);
		return -1;
	}

	// do the atomic commit
	if (m_pDrmDevice->ModeAtomicCommit(modeReq, flags, nullptr) != 0) {
		if (modeSet & MODESET_OSD)
			osdPlane->DumpParameters("osd");
		if (modeSet & MODESET_VIDEO)
			videoPlane->DumpParameters("video");
		if (modeSet & MODESET_PIP)
			pipPlane->DumpParameters("pip");

		m_pDrmDevice->ModeAtomicFree(modeReq);
		LOGERROR("videorender: %s: page flip failed (%d): %m", __FUNCTION__, errno);
		return -1;
	}

	m_pDrmDevice->ModeAtomicFree(modeReq);

	return 0;
}

/**
 * Get the a/v sync threshold for the display mode
 *
 * A dropped or duplicated frame moves the video by a refresh period (a frame in an
 * interlaced display mode). The threshold must be larger than half of it, otherwise the
 * next frame is corrected in the other direction.
 *
 * @param thresholdMs      the threshold for short refresh periods
 * @param refreshRateHz    refresh rate of the display mode
 */
static int AvSyncThresholdMs(int thresholdMs, double refreshRateHz)
{
	constexpr int jitterMs = 10; // a/v offset noise, so a corrected frame stays below the threshold

	if (refreshRateHz <= 0)
		return thresholdMs;

	int halfRefreshPeriodMs = 1000 / refreshRateHz / 2;
	return std::max(thresholdMs, halfRefreshPeriodMs + jitterMs);
}

/**
 * Log A/V sync debug message
 *
 * @param audioPtsMs               audio pts
 * @param videoPtsMs               video pts
 * @param audioBehindVideoByMs     audio is behind video by this many ms
 */
void cVideoRender::LogDroppedDuped(int64_t audioPtsMs, int64_t videoPtsMs, int audioBehindVideoByMs)
{
	bool logDropDup = true;

	if (audioBehindVideoByMs > AvSyncThresholdMs(AV_SYNC_THRESHOLD_AUDIO_BEHIND_VIDEO_MS, m_refreshRateHz)) {
		m_framesDuped++;
		m_pDevice->ReportFrameCorrection(0, 1);
	} else if (audioBehindVideoByMs < -AvSyncThresholdMs(AV_SYNC_THRESHOLD_AUDIO_AHEAD_VIDEO_MS, m_refreshRateHz)) {
		m_framesDropped++;
		m_pDevice->ReportFrameCorrection(1, 0);
	} else
		logDropDup = false;

	LOGDEBUG2(L_AV_SYNC, "%s (%d|%d|%d) Pkts %zu Frames %zu Rb %d bytes (%dms) PTS: in %s a %s v %s user delay %dms hw delay %" PRId64 "ms diff %dms",
		(logDropDup && (audioBehindVideoByMs > 0)) ? "Frame duped" : (logDropDup ? "Frame dropped" : "Frames:"),
		m_framesDropped,
		m_framesDuped,
		m_startCounter,
		m_pDevice->VideoStream()->GetAvPacketsFilled(),
		m_drmBufferQueue.Size(),
		m_pAudio->GetUsedRingbufferBytes(),
		m_pAudio->GetUsedRingbufferMs(),
		Timestamp2StringMs(m_pAudio->GetInputPtsMs()),
		Timestamp2StringMs(audioPtsMs),
		Timestamp2StringMs(videoPtsMs),
		m_pDevice->GetVideoAudioDelayMs(),
		m_pAudio->GetHardwareOutputDelayMs(),
		audioBehindVideoByMs);
}

/**
 * Do the pageflip
 *
 * @param buf       drm buffer
 * @param pipBuf    drm pip buffer
 * @return          true if page flip was done
 */
bool cVideoRender::PageFlip(cDrmBuffer *buf, cDrmBuffer *pipBuf)
{
	// without a page flip, the caller finishes the buffers (see DisplayFrame())
	if (CommitBuffer(buf, pipBuf) < 0) {
		return false;
	} else {
		if (m_pDrmDevice->HandleEvent() != 0)
			LOGERROR("threads: display thread: drmHandleEvent failed!");

		m_flipCounter++;

		// now, that we had a successful commit, set the STC if we have a frame. Skip if only the OSD was updated.
		if (buf && buf->frame) {
			if (buf->frame->pts != AV_NOPTS_VALUE)
				SetVideoClock(buf->frame->pts);

			LOGDEBUG2(L_PACKET, "videorender: %s: ID %d:                 PTS %s", __FUNCTION__, buf->Id(), Timestamp2StringPts(buf->frame->pts));
		}

		return true;
	}
}

/*****************************************************************************
 * Thread
 ****************************************************************************/

/**
 * Thread loop, which tries to display frames and processes events
 */
void cVideoRender::Action(void)
{
	LOGDEBUG("videorender: display thread started");
	while(Running()) {
		m_mutex.lock();

		bool scheduleImmediately = DisplayFrame();

		m_mutex.unlock();

		ProcessEvents();

		if (scheduleImmediately)
			usleep(100); // yield thread. give control also to threads with lower priority.
		else
			usleep(1000);
	}
	LOGDEBUG("videorender: display thread stopped");
}

/**
 * Stop the thread
 */
void cVideoRender::Stop(void)
{
	if (!Active())
		return;

	LOGDEBUG("videorender: stopping display thread");
	Cancel(2);
}

/**
 * Do the AV Sync
 *
 * @param audioPtsMs               audio pts
 * @param videoPtsMs               video pts
 *
 * @return true if the frame should be dropped, false otherwise
 */
bool cVideoRender::FrameDropNecessary(int64_t audioPtsMs, int64_t videoPtsMs)
{
	// the cadence shows a frame up to half a refresh too early or too late (e.g. 21ms with 24 Hz)
	int audioBehindVideoByMs = PtsDiffMs(videoPtsMs, audioPtsMs) - m_pDevice->GetVideoAudioDelayMs() - m_cadenceOffsetMs;
	m_syncOffsetMs = audioBehindVideoByMs;

	bool skipSync = m_scheduleResyncAtPtsMs != AV_NOPTS_VALUE;

	// resync, if the video pts reaches the scheduled resync pts
	// skip the resync, if the difference between the resync-pts and the current video pts is greater
	// than the AV_SYNC_BORDER_MS to sort out false positives
	if (m_scheduleResyncAtPtsMs != AV_NOPTS_VALUE && PtsDiffMs(videoPtsMs, m_scheduleResyncAtPtsMs) >= 0) {
		if (PtsDiffMs(videoPtsMs, m_scheduleResyncAtPtsMs) <= m_pAudio->GetAvResyncBorderMs()) {
			LOGDEBUG2(L_AV_SYNC, "videorender: resync schedule arrived at %s, current audio pts %s video pts %s",
				Timestamp2StringMs(m_scheduleResyncAtPtsMs), Timestamp2StringMs(audioPtsMs), Timestamp2StringMs(videoPtsMs));
			m_eventQueue.push_back(ResyncEvent{});
		}
		m_scheduleResyncAtPtsMs = AV_NOPTS_VALUE;
	}

	// Pause was scheduled and we reached this pts now
	if (m_videoPlaybackPauseScheduledAt != AV_NOPTS_VALUE && PtsDiffMs(videoPtsMs, m_videoPlaybackPauseScheduledAt) > 0) {
		LOGDEBUG2(L_AV_SYNC, "videorender: %s: pause was scheduled at %s)!", __FUNCTION__, Timestamp2StringMs(videoPtsMs));
		m_videoPlaybackPauseScheduledAt = AV_NOPTS_VALUE;
		m_displayOneFrameThenPause = true;
	// Resuming audio from pause was scheduled audio needs to catch up video
	} else if (m_resumeAudioScheduled && audioBehindVideoByMs >= 0 && !skipSync) {
		LOGDEBUG2(L_AV_SYNC, "videorender: resuming audio playback: video %s, audio %s", Timestamp2StringMs(videoPtsMs), Timestamp2StringMs(audioPtsMs));
		m_pAudio->SetPaused(false);
		m_resumeAudioScheduled = false;
	// Duplicate frame
	} else if (audioBehindVideoByMs > AvSyncThresholdMs(AV_SYNC_THRESHOLD_AUDIO_BEHIND_VIDEO_MS, m_refreshRateHz) &&
	           !skipSync && !m_pAudio->IsPaused()) {
		LogDroppedDuped(audioPtsMs, videoPtsMs, audioBehindVideoByMs);
		// display the current video frame one frame longer
		m_framePresentationCounter += m_framesPerFlipCycle;
	// Drop frame - max every second frame. Otherwise, the buffer gets drained immediately, if multiple frames in a row are dropped.
	} else if (audioBehindVideoByMs < -AvSyncThresholdMs(AV_SYNC_THRESHOLD_AUDIO_AHEAD_VIDEO_MS, m_refreshRateHz) &&
	           !m_lastFrameWasDropped && !skipSync && !m_pAudio->IsPaused()) {
		LogDroppedDuped(audioPtsMs, videoPtsMs, audioBehindVideoByMs);
		m_framePresentationCounter = 0; // skip this frame
		m_lastFrameWasDropped = true;

		return true;
	}

//	LogDroppedDuped(audioPtsMs, videoPtsMs, audioBehindVideoByMs);

	// log AV diff for the first 10 frames and every 10 seconds
//	if (m_startCounter < 10 || m_startCounter % 500 == 0)
//		LOGDEBUG2(L_AV_SYNC, "drop %d, dup %d, total %d audio %s video %s Delay %dms kernel buffer delay %" PRId64 "ms diff %dms",
//		m_framesDropped, m_framesDuped, m_startCounter,
//		Timestamp2StringMs(audioPtsMs), Timestamp2StringMs(videoPtsMs),
//		m_pDevice->GetVideoAudioDelayMs(), m_pAudio->GetHardwareOutputDelayMs(), audioBehindVideoByMs);

	m_startCounter++;

	return false;
}

/**
 * Display the frame (video and/or osd)
 *
 * @return true if it shall be scheduled immediately again
 */
bool cVideoRender::DisplayFrame(void)
{
	if (m_framesPerFlipCycle > 1)
		UpdateFieldCounter();

	if (m_blackFrameRequested.exchange(false))
		DisplayBlackFrame();

	// the decoder thread can't open the new decoder, while the held frame keeps the previous one alive
	if (m_heldFrameReleaseRequested.exchange(false)) {
		if (m_lastFrameHeld) {
			LOGDEBUG2(L_DRM, "videorender: %s: release the held last frame for the new decoder", __FUNCTION__);
			DisplayBlackFrame();
		}
		if (m_pipLastFrameHeld) {
			LOGDEBUG2(L_DRM, "videorender: %s: release the held last pip frame for the new decoder", __FUNCTION__);
			ReleasePipHeldFrame();
		}
	}

	// The events are triggered in ProcessEvents(), after the render mutex is unlocked.
	// The state machine halts this thread, so the events must not be triggered here.
	if (m_pDevice->VideoArrivedInAudioOnlyPlayback()) {
		LOGDEBUG("videorender: %s: video arrived in an audio only playback, resync", __FUNCTION__);
		m_eventQueue.push_back(ResyncEvent{});
	} else if (m_pDevice->AudioArrivedInVideoOnlyPlayback()) {
		LOGDEBUG("videorender: %s: audio arrived in a video only playback, resync", __FUNCTION__);
		m_eventQueue.push_back(ResyncEvent{});
	} else if (m_pDevice->VideoDisabledInPlayback()) {
		LOGDEBUG("videorender: %s: the video can't be decoded, resync with audio only", __FUNCTION__);
		m_eventQueue.push_back(ResyncEvent{});
	} else if (m_pDevice->CheckPlaybackStartConditions())
		m_eventQueue.push_back(BufferingThresholdReachedEvent{});

	if (m_pDevice->CheckAudioPlaybackStartConditions())
		m_pAudio->SetPaused(false);

	bool skipBufferUnderrunCheck = m_videoPlaybackPaused ||
	                               m_displayOneFrameThenPause ||
	                               m_videoPlaybackPauseScheduledAt != AV_NOPTS_VALUE ||
	                               m_pDevice->IsVideoOnlyPlayback() ||
	                               IsTrickSpeed() ||
	                               IsStillpicture() ||
	                               m_pDevice->IsDraining() ||
	                               m_schedulePlaybackStartAtPtsMs != AV_NOPTS_VALUE;
	if (!skipBufferUnderrunCheck && m_pDevice->VideoStream()->BuffersEmpty())
		m_eventQueue.push_back(BufferUnderrunEvent{VIDEO});

	cDrmBuffer *drmBuffer = nullptr;
	if ((!m_videoPlaybackPaused || m_schedulePlaybackStartAtPtsMs != AV_NOPTS_VALUE) && m_framePresentationCounter == 0) {
		drmBuffer = m_drmBufferQueue.Peek();
		if (drmBuffer && !IsFrameTick(drmBuffer->frame))
			drmBuffer = nullptr;
	}

	// A page flip shows one pip frame. With a higher frame rate than the display, the
	// oldest frames are dropped, so the decoder doesn't wait and one frame stays in reserve.
	cDrmBuffer *pipBuffer = m_pipDrmBufferQueue.Pop();
	while (pipBuffer && m_pipDrmBufferQueue.Size() > PIP_QUEUE_RESERVE) {
		pipBuffer->PresentationFinished();
		pipBuffer = m_pipDrmBufferQueue.Pop();
	}

	bool pageFlipDone = false;
	if (drmBuffer) {
		if (m_framePresentationCounter == 0) {
			int refreshes = FrameRefreshes(PtsToMs(drmBuffer->frame->pts));
			// a held frame belongs to the previous stream
			if (!m_lastFrameHeld && m_pCurrentlyDisplayed && m_pCurrentlyDisplayed->frame) {
				int64_t interFrameGapMs = std::abs(PtsToMs(drmBuffer->frame->pts - m_pCurrentlyDisplayed->frame->pts));
				m_framePresentationCounter = IsTrickSpeed() ? GetFramePresentationCount(interFrameGapMs) : refreshes;
			} else
				m_framePresentationCounter = 1;
		}

		if (m_schedulePlaybackStartAtPtsMs != AV_NOPTS_VALUE) {
			// The audio plays already: start with the frame of the heard audio, so the A/V
			// sync doesn't have to drop the older frames afterwards. The start is determined
			// once and the older frames are skipped at once: a skipped frame below takes one
			// display period, while the audio continues, so the start wouldn't be reached.
			if (m_startWithAudio) {
				m_startWithAudio = false;
				int64_t audioPtsMs = m_pAudio->GetHardwareOutputPtsMs();
				if (audioPtsMs != AV_NOPTS_VALUE) {
					int64_t startPtsMs = audioPtsMs + m_pDevice->GetVideoAudioDelayMs() - AV_SYNC_THRESHOLD_AUDIO_AHEAD_VIDEO_MS;
					startPtsMs = std::clamp<int64_t>(startPtsMs, m_schedulePlaybackStartAtPtsMs, m_schedulePlaybackStartAtPtsMs + MAX_START_WITH_AUDIO_SKIP_MS);
					m_schedulePlaybackStartAtPtsMs = startPtsMs;

					while (drmBuffer && PtsDiffMs(PtsToMs(drmBuffer->frame->pts), startPtsMs) < 0) {
						drmBuffer->PresentationFinished();
						m_drmBufferQueue.Pop();
						drmBuffer = m_drmBufferQueue.Peek();
					}

					// wait for the next decoded frame
					if (!drmBuffer) {
						m_framePresentationCounter = 0;
						return true;
					}
				}
			}

			// check if playback shall start
			if (PtsDiffMs(PtsToMs(drmBuffer->frame->pts), m_schedulePlaybackStartAtPtsMs) < 0) {
				drmBuffer->PresentationFinished();
				m_drmBufferQueue.Pop();
				return true;
			} else {
				m_schedulePlaybackStartAtPtsMs = AV_NOPTS_VALUE;
				m_videoPlaybackPaused = false;
			}
		} else if (!m_displayOneFrameThenPause && !IsStillpicture()) {
			// A/V sync
			int64_t audioPtsMs = m_pAudio->GetHardwareOutputPtsMs();
			int64_t videoPtsMs = PtsToMs(drmBuffer->frame->pts);
			if (audioPtsMs != AV_NOPTS_VALUE && FrameDropNecessary(audioPtsMs, videoPtsMs)) {
				// drop frame
				drmBuffer->PresentationFinished();
				if (pipBuffer)
					pipBuffer->PresentationFinished();
				m_drmBufferQueue.Pop();
				return true;
			}

			if (m_videoPlaybackPaused || IsTrickSpeed())
				m_pAudio->DropSamplesOlderThanPtsMs(drmBuffer->frame->pts * 1000 * av_q2d(m_timebase));
		}

		pageFlipDone = PageFlip(drmBuffer, pipBuffer);

		// log channel switch duration
		if (m_pDevice->Transferring() && ((m_startCounter == 0 && m_displayOneFrameThenPause) || m_startCounter == 1)) {
			auto now = std::chrono::steady_clock::now();
			auto channelSwitchDurationMs = std::chrono::duration_cast<std::chrono::milliseconds>
				(now - LOGGER->GetChannelSwitchStartTime()).count();
			auto durationSinceFirstPacketMs = std::chrono::duration_cast<std::chrono::milliseconds>
				(now - LOGGER->GetChannelSwitchDataReceivedTime()).count();

			m_pDevice->ReportChannelSwitchEvent(m_startCounter != 0);

			if (m_startCounter == 0) {
				LOGDEBUG2(L_AV_SYNC, "TRACE: +%5dms first frame displayed (+%5dms after first data was received)", (int)channelSwitchDurationMs, (int)durationSinceFirstPacketMs);
			} else {
				if (m_pConfig->ConfigShowChannelSwitchDurationMessage)
					Skins.Message(mtInfo, cString::sprintf(tr("channel switch done in %ldms (%ldms)"), (long)channelSwitchDurationMs, (long)durationSinceFirstPacketMs));
				LOGDEBUG2(L_AV_SYNC, "TRACE: +%5dms playback start fired (+%5dms after first data was received)", (int)channelSwitchDurationMs, (int)durationSinceFirstPacketMs);
			}
		}

		if (m_displayOneFrameThenPause) {
			m_videoPlaybackPaused = true;
			m_displayOneFrameThenPause = false;
		}

		// The current buffer stays on the screen, if the page flip failed. Its frame
		// keeps the DMA-BUF, which the decoder would reuse for a buffer in the queue.
		if (pageFlipDone) {
			if (m_pCurrentlyDisplayed)
				m_pCurrentlyDisplayed->PresentationFinished();

			m_lastFrameHeld = false;    // the held frame was destroyed after use
			m_pCurrentlyDisplayed = drmBuffer;
		} else
			drmBuffer->PresentationFinished();

		m_lastFrameWasDropped = false;
		m_drmBufferQueue.Pop();
	} else if (m_pCurrentlyDisplayed && !m_videoPlaybackPaused && !m_lastFrameHeld) {
		// display the current frame again in trick speed mode or for A/V syncing
		// (not a held frame: its pts would set the video clock of the new stream)
		pageFlipDone = PageFlip(m_pCurrentlyDisplayed, pipBuffer);
	} else if ((m_pBufOsd && m_pBufOsd->IsDirty()) || pipBuffer || (m_pDevice->ZoomChanged() && m_pCurrentlyDisplayed)) {
		// a changed zoom is shown with the paused frame
		pageFlipDone = PageFlip(nullptr, pipBuffer);
	}

	if (pipBuffer && !pageFlipDone) {
		pipBuffer->PresentationFinished();
	} else if (pipBuffer) {
		if (m_pCurrentlyPipDisplayed && m_pCurrentlyPipDisplayed != pipBuffer)
			m_pCurrentlyPipDisplayed->PresentationFinished();

		m_pipLastFrameHeld = false;    // the held frame was destroyed after use
		m_pipShowBlack = false;
		m_pCurrentlyPipDisplayed = pipBuffer;
	}

	if (m_framePresentationCounter > 0)
		m_framePresentationCounter--;

	CreateGrabBuffers(!m_videoIsScaled);

	// never blocks: takes a snapshot only, if a consumer waits for a new frame
	if (m_pAmbient)
		m_pAmbient->Offer(m_pCurrentlyDisplayed, m_pDrmDevice->DisplayWidth(), m_pDrmDevice->DisplayHeight());

	m_pageFlipped = pageFlipDone;
	return pageFlipDone;
}

/**
 * Display a black video frame
 */
void cVideoRender::DisplayBlackFrame(void)
{
	LOGDEBUG2(L_DRM, "videorender: %s: closing, set a black FB", __FUNCTION__);

	m_lastFrameHeld = false;
	PageFlip(&m_bufBlack, nullptr);

	if (m_pCurrentlyDisplayed) {
		av_frame_free(&m_pCurrentlyDisplayed->frame);
		m_pCurrentlyDisplayed->Destroy();
		m_pCurrentlyDisplayed = nullptr;
	}
}

/**
 * Keep the last frame of the stream on the screen (instead of DisplayBlackFrame())
 *
 * At a channel switch, the frame stays, until the new stream shows its first frame
 * (it is destroyed after use, see ClearDecoderToDisplayQueue()), however long the
 * switch takes. It is released earlier (black is shown), if the new stream has no
 * video (e.g. a radio channel), at the end of the playback and at a detach. The
 * frame keeps its decoder alive, until it is released.
 *
 * Must be called with the render thread halted.
 */
void cVideoRender::HoldLastFrame(void)
{
	m_heldFrameReleaseRequested = false;

	if (!m_pCurrentlyDisplayed || !m_pCurrentlyDisplayed->frame) {
		DisplayBlackFrame();
		return;
	}

	LOGDEBUG2(L_DRM, "videorender: %s: keep the last frame on the screen", __FUNCTION__);
	m_lastFrameHeld = true;
}

/**
 * Release the held last frame of the previous stream, black is shown instead
 *
 * Must be called with the render thread halted.
 */
void cVideoRender::ReleaseHeldFrame(void)
{
	if (m_lastFrameHeld)
		DisplayBlackFrame();
}

/**
 * Request the render thread to release the held last frame of the previous stream
 *
 * Called by the decoder thread, if the new decoder can't be opened, while the held
 * frame (main or pip) keeps the previous one alive. The decoder thread doesn't wait for the
 * render thread here: the state machine halts both threads and may wait for the
 * decoder thread meanwhile. The decoder is opened again, when the frame is released
 * (see IsHeldFrameReleaseRequested()).
 *
 * @return true, if a frame is held and will be released
 */
bool cVideoRender::RequestHeldFrameRelease(void)
{
	if (!IsLastFrameHeld())
		return false;

	m_heldFrameReleaseRequested = true;
	return true;
}

/**
 * Convert a PTS to milliseconds
 *
 * @param pts    pts in the timebase of the stream
 */
int64_t cVideoRender::PtsToMs(int64_t pts)
{
	std::lock_guard<std::mutex> lock(m_timebaseMutex);

	return pts * 1000 * av_q2d(m_timebase);
}

/**
 * Wrapper for drmHandleEvent()
 *
 * @return 0 on success, -1 on error
 */
int cVideoRender::DrmHandleEvent(void)
{
	return m_pDrmDevice->HandleEvent();
}

/**
 * Check, if the display supports HDR
 */
bool cVideoRender::CanHandleHdr(void)
{
	return m_pDrmDevice->CanHandleHdr();
}

/**
 * Check, if the HDR output metadata is used for a frame
 *
 * In automatic mode, the metadata is only used, if the sink reports HDR
 * capabilities in its EDID. If the sink doesn't report the EOTF of the frame,
 * the frame is output as SDR, so the sink doesn't stay in the HDR mode of a
 * previous frame.
 *
 * @param[in,out] colorTrc  transfer characteristics of the frame (changed to SDR, if the sink can't show it)
 */
bool cVideoRender::UseHdr(int *colorTrc)
{
	switch (m_hdrMode) {
	case HDR_OFF:
		return false;
	case HDR_ON:
		return true;
	default: {
		int eotfs = m_pDrmDevice->SinkHdrEotfs();
		if (!eotfs)
			return false;
		if (!(eotfs & (1 << cHdrMetadata::Eotf(*colorTrc))))
			*colorTrc = AVCOL_TRC_BT709;
		return true;
	}
	}
}

/*****************************************************************************
 * OSD
 ****************************************************************************/

/**
 * Internal function to clear the software OSD
 *
 * @param buf        drm buffer which holds the OSD
 */
static void ClearSoftOsd(cDrmBuffer *buf)
{
	memset((void *)buf->Plane(0), 0, (size_t)(buf->Pitch(0) * buf->Height()));
}

/**
 * Internal function to draw an OSD ARGB image in software
 *
 * Copies the area of width x height pixel at xi, yi of the ARGB image to the position x, y
 * of the OSD buffer. The area is clipped to the buffer.
 *
 * @param buf       OSD buffer
 * @param xi        x-coordinate in the argb image
 * @param yi        y-coordinate in the argb image
 * @param width     width in pixel of the area
 * @param height    height in pixel of the area
 * @param pitch     pitch of the argb image
 * @param argb      32bit ARGB image data
 * @param x         x-coordinate in the OSD buffer
 * @param y         y-coordinate in the OSD buffer
 */
static void DrawSoftOsd(cDrmBuffer *buf, int xi, int yi,
                        int width, int height, int pitch,
                        const uint8_t * argb, int x, int y)
{
	constexpr int BYTES_PER_PIXEL = 4;

	LOGDEBUG2(L_OSD, "videorender: %s: width %d height %d pitch %d argb %p x %d y %d pitch buf %d xi %d yi %d", __FUNCTION__,
		width, height, pitch, argb, x, y, buf->Pitch(0), xi, yi);

	if (!argb || x < 0 || y < 0 || xi < 0 || yi < 0)
		return;

	width = std::min(width, (int)buf->Width() - x);
	height = std::min(height, (int)buf->Height() - y);

	for (int i = 0; i < height; ++i) {
		memcpy(buf->Plane(0) + x * BYTES_PER_PIXEL + (i + y) * buf->Pitch(0),
		       argb + xi * BYTES_PER_PIXEL + (i + yi) * pitch, width * BYTES_PER_PIXEL);
	}
}

#ifdef USE_GLES
/**
 * Swap the double buffered EGL buffers
 *
 * @return      0 on sucess, -1 on error
 */
int cVideoRender::EGLSwapBuffers(void)
{
	cDrmBuffer *buf;

	EGL_CHECK(eglSwapBuffers(m_pDrmDevice->EglDisplay(), m_pDrmDevice->EglSurface()));
	m_pNextBo = gbm_surface_lock_front_buffer(m_pDrmDevice->GbmSurface());
	if (!m_pNextBo) {
		LOGERROR("videorender: %s: Failed to lock the front buffer", __FUNCTION__);
		return -1;
	}

	buf = m_pDrmDevice->GetBufFromBo(m_pNextBo);
	if (!buf) {
		LOGERROR("videorender: %s: Failed to get GL buffer", __FUNCTION__);
		return -1;
	}

	m_pBufOsd = buf;

	// release old buffer for writing again
	if (m_bo)
		gbm_surface_release_buffer(m_pDrmDevice->GbmSurface(), m_bo);

	// rotate bos and create and keep bo as m_pOldBo to make it free'able
	m_pOldBo = m_bo;
	m_bo = m_pNextBo;

	LOGDEBUG2(L_OPENGL, "videorender: %s: eglSwapBuffers eglDisplay %p eglSurface %p (%i x %i, %i)", __FUNCTION__, m_pDrmDevice->EglDisplay(), m_pDrmDevice->EglSurface(), buf->Width(), buf->Height(), buf->Pitch(0));

	return 0;
}
#endif

/**
 * Clear the OSD (draw an empty/ transparent OSD)
 */
void cVideoRender::OsdClear(void)
{
#ifdef USE_GLES
	if (m_disableOglOsd)
		ClearSoftOsd(m_pBufOsd);
	else if (EGLSwapBuffers())
		return;
#else
	ClearSoftOsd(m_pBufOsd);
#endif

	m_pBufOsd->MarkDirty();
	m_osdShown = false;
}

/**
 * Draw an OSD ARGB image.
 *
 * @param xi         x-coordinate in argb image
 * @param yi         y-coordinate in argb image
 * @param width      width in pixel in argb image
 * @param height     height in pixel in argb image
 * @param pitch      pitch of argb image
 * @param argb       32bit ARGB image data
 * @param x          x-coordinate on screen of argb image
 * @param y          y-coordinate on screen of argb image
 */
void cVideoRender::OsdDraw(int xi, int yi,
                           int width, int height, int pitch,
                           const uint8_t * argb, int x, int y)
{
#ifdef USE_GLES
	if (m_disableOglOsd)
		DrawSoftOsd(m_pBufOsd, xi, yi, width, height, pitch, argb, x, y);
	else if (EGLSwapBuffers())
		return;
#else
	DrawSoftOsd(m_pBufOsd, xi, yi, width, height, pitch, argb, x, y);
#endif
	m_pBufOsd->MarkDirty();
	m_osdShown = true;
}

/**
 * Callback free primedata if av_buffer is unreferenced
 */
static void ReleaseFrame( __attribute__ ((unused)) void *opaque, uint8_t *data)
{
	AVDRMFrameDescriptor *primedata = (AVDRMFrameDescriptor *)data;

	av_free(primedata);
}

/**
 * Check, if the main render output buffer is full.
 *
 * It is full, if the next chunk of frames doesn't fit (e.g. both fields of a hardware deinterlacer).
 *
 * @retval true     render output buffer is full
 */
bool cVideoRender::IsOutputBufferFull(void)
{
	return m_drmBufferQueue.IsChunkFull();
}

/**
 * Push a main frame into the render ringbuffer
 *
 * @param frame    the decoded frame
 */
void cVideoRender::PushMainFrame(AVFrame *frame)
{
	PushFrame(frame, IsTrickSpeed(), m_bufferReuseStrategy, m_decodingStrategy, &m_drmBufferQueue, &m_drmBufferPool, true);
}

/**
 * Push a PiP frame into the render ringbuffer
 *
 * @param frame    the decoded frame
 */
void cVideoRender::PushPipFrame(AVFrame *frame)
{
	PushFrame(frame, false, m_pipBufferReuseStrategy, m_pipDecodingStrategy, &m_pipDrmBufferQueue, &m_pipDrmBufferPool, false);
}

/**
 * Push the frame into the render ringbuffer
 *
 * @param frame                  the decoded frame
 * @param trickspeed             true, if trick speed is active
 * @param bufferReuseStrategy    strategy to get a drm buffer (set, if it isn't set yet)
 * @param decodingStrategy       strategy to prepare the drm buffer (set, if it isn't set yet)
 * @param drmBufferQueue         queue of the buffers to display
 * @param drmBufferPool          pool of the drm buffers
 * @param mainFrame              true for a frame of the main stream, false for pip
 */
void cVideoRender::PushFrame(
	AVFrame *frame,
	bool trickspeed,
	std::atomic<cBufferStrategy*> &bufferReuseStrategy,
	std::atomic<cDecodingStrategy*> &decodingStrategy,
	cQueue<cDrmBuffer>* drmBufferQueue,
	cDrmBufferPool *drmBufferPool,
	bool mainFrame)
{
	if (bufferReuseStrategy == nullptr) {
		if (trickspeed)
			bufferReuseStrategy = new cBufferStrategyUseOnce();
		else if (frame->format == AV_PIX_FMT_DRM_PRIME)
			bufferReuseStrategy = new cBufferStrategyReuseHardware();
		else
			bufferReuseStrategy = new cBufferStrategyReuseSoftware();
	}

	if (decodingStrategy == nullptr) {
		if (frame->format == AV_PIX_FMT_DRM_PRIME)
			decodingStrategy = new cDecodingStrategyHardware();
		else
			decodingStrategy = new cDecodingStrategySoftware();
	}

	// Store the PTS of the first frame to be presented. The first frame might not have a valid PTS, if gone through a HW deinterlacer.
	//
	// @note: This is the only place outside of the display thread, where the video pts is set
	// (except setting it to AV_NOPTS_VALUE in cOutputDevice::Clear() and ChangeState(STOP))
	// We only store here, if the stream recently started and the clock wasn't set already in the display thread

	if (mainFrame && GetVideoClock() == AV_NOPTS_VALUE && frame->pts != AV_NOPTS_VALUE)
		SetVideoClock(frame->pts);

	AVDRMFrameDescriptor *primedata = (AVDRMFrameDescriptor *)frame->data[0];
	cDrmBuffer *buf = bufferReuseStrategy.load()->GetBuffer(drmBufferPool, primedata);

	if (!buf)
		LOGFATAL("videorender: %s: no free DRM buffer found. This is a bug.", __FUNCTION__);

	frame = decodingStrategy.load()->PrepareDrmBuffer(buf, m_pDrmDevice->Fd(), frame);

	buf->frame = frame;
	buf->SetPresentationPending(true);

	drmBufferQueue->Push(buf);
}

/**
 * Get the output PTS in ms
 *
 * Returns the presentation timestamp of the next frame to be displayed.
 */
int64_t cVideoRender::GetOutputPtsMs(void)
{
	if (GetVideoClock() == AV_NOPTS_VALUE)
		return AV_NOPTS_VALUE;

	std::lock_guard<std::mutex> lock(m_timebaseMutex);

	return GetVideoClock() * 1000 * av_q2d(m_timebase);
}

/**
 * Start the playback at a pts
 *
 * The frames, which are older than the pts, are dropped without presentation.
 *
 * @param ptsMs             pts of the first frame to present (AV_NOPTS_VALUE: no scheduled start)
 * @param startWithAudio    the audio plays already: the frames, which are older than the
 *                          heard audio, are dropped, too (when the playback starts)
 */
void cVideoRender::SchedulePlaybackStartAtPtsMs(int64_t ptsMs, bool startWithAudio)
{
	m_startWithAudio = startWithAudio;
	m_schedulePlaybackStartAtPtsMs = ptsMs;
}

/**
 * Send start condition to video thread
 */
void cVideoRender::ResetFrameCounter(void)
{
	m_startCounter = 0;
	LOGDEBUG("videorender: %s: reset m_startCounter %d TrickSpeed %d", __FUNCTION__, m_startCounter, IsTrickSpeed());
}

/**
 * Reset the renderer
 */
void cVideoRender::Reset(void)
{
	m_startCounter = 0;
	m_framesDuped = 0;
	m_framesDropped = 0;
	m_numWrongProgressive = 0;
	m_syncOffsetMs = AV_NOPTS_VALUE;
	SetVideoClock(AV_NOPTS_VALUE);
	m_flipCounter = 0;
	m_lastFramePtsMs = AV_NOPTS_VALUE;
	m_refreshCarry = 0;
	m_cadenceOffsetMs = 0;

	delete m_decodingStrategy;
	m_decodingStrategy = nullptr;
}

/**
 * Check, if a new frame can be presented with the next page flip
 *
 * In an interlaced display mode, a frame must start with its first field. The fields are
 * counted since the modesetting, because a missed vblank would swap the fields with
 * counted page flips.
 *
 * @param frame     the next frame
 * @return true, if the next page flip may present the frame
 */
bool cVideoRender::IsFrameTick(AVFrame *frame)
{
	// without page flips, a driver may not count the vblanks: the next frames follow the counter
	if (m_framesPerFlipCycle == 1 || !m_pageFlipped)
		return true;

	if (!m_vblankNs)
		return m_flipCounter % m_framesPerFlipCycle == 0;

	bool bottomFieldFirst = isBottomFieldFirstFrame(frame);
	if (bottomFieldFirst != m_bottomFieldFirst) {
		m_bottomFieldFirst = bottomFieldFirst;
		LOGDEBUG2(L_DRM, "videorender: %s: the stream starts a frame with the %s field", __FUNCTION__, bottomFieldFirst ? "bottom" : "top");
	}

	// the next page flip is done with the next vblank
	return (m_fieldCounter + 1 + bottomFieldFirst + m_pConfig->ConfigSwapFieldOrder) % 2 == 0;
}

/**
 * Remember the vblank after a modesetting, the fields are counted from there
 */
void cVideoRender::SetVblankReference(void)
{
	if (m_pDrmDevice->GetVblank(&m_vblankSequence, &m_vblankNs)) {
		LOGDEBUG2(L_DRM, "videorender: %s: can't read the vblank counter (%d): %m", __FUNCTION__, errno);
		m_vblankNs = 0;
	} else
		LOGDEBUG2(L_DRM, "videorender: %s: vblank counter %" PRIu64 " after the modesetting", __FUNCTION__, m_vblankSequence);

	m_fieldCounter = 0;
	m_vblankStepLogged = false;
	m_bottomFieldFirst = -1;
}

/**
 * Count the fields since the last call
 *
 * The fields are counted by the time of the vblanks: the vblank counter of some
 * drivers doesn't count one per field in an interlaced display mode.
 */
void cVideoRender::UpdateFieldCounter(void)
{
	uint64_t sequence, ns;
	if (!m_vblankNs || m_pDrmDevice->GetVblank(&sequence, &ns))
		return;

	int64_t fields = std::llround((int64_t)(ns - m_vblankNs) * m_refreshRateHz * m_framesPerFlipCycle / 1e9);
	if (fields > 0 && sequence - m_vblankSequence != (uint64_t)fields && !m_vblankStepLogged) {
		m_vblankStepLogged = true;
		LOGDEBUG2(L_DRM, "videorender: %s: the vblank counter counted %" PRIu64 " for %" PRId64 " fields", __FUNCTION__, sequence - m_vblankSequence, fields);
	}

	m_fieldCounter += fields;
	m_vblankSequence = sequence;
	m_vblankNs = ns;
}

/**
 * Set the trickspeed parameters
 *
 * @param speed         trick speed value from VDR (0 = normal)
 * @param active        true if trickspeed is active
 * @param forward       true if forward trick speed, false if backward
 */
void cVideoRender::SetTrickSpeed(double speed, bool active, bool forward)
{
	LOGDEBUG2(L_TRICK, "videorender: %s: set trick speed %.3f %s %s", __FUNCTION__, speed, speed > 1.0 ? "fast" : "slow", forward ? "forward" : "backward");
	m_framePresentationCounter = 1;
	m_trickspeedFactor = speed;
	m_trickspeed = active;
	m_forwardTrickspeed = forward;
}

/**
 * Get the number of times the current frame shall be presented in trickspeed mode.
 * This is calculated based on the inter-frame gap (distance between each I-frame VDR sends us during trickspeed), the refresh rate of the output device, and the trickspeed speed.
 *
 * @param interFrameGapMs      inter-frame gap in ms
 * @retval                     number of times the current frame shall be presented
 */
int cVideoRender::GetFramePresentationCount(int64_t interFrameGapMs)
{
	if (!IsTrickSpeed())
		return 1;

	// Calculate the expected number of display refreshes for this frame
	double interFrameGapSec = interFrameGapMs / 1000.0;
	double refreshPeriodSec = 1.0 / m_refreshRateHz;
	int displayCount = std::max(1, static_cast<int>(std::round(interFrameGapSec / refreshPeriodSec / m_trickspeedFactor)));

	return displayCount;
}

/**
 * Get the number of refreshes, which show a frame for its duration
 *
 * A frame rate below the refresh rate (e.g. 15 or 25 fps with 50 Hz) is shown with
 * its cadence (e.g. 3, 3, 4 refreshes), the a/v sync only corrects the drift, not
 * the offset of the cadence (see m_cadenceOffsetMs). The rest of the refreshes is
 * carried to the next frame. In an interlaced display mode, a frame takes one
 * refresh (see IsFrameTick()).
 *
 * @param ptsMs     pts of the next frame
 * @return          number of refreshes for the next frame
 */
int cVideoRender::FrameRefreshes(int64_t ptsMs)
{
	int64_t lastPtsMs = m_lastFramePtsMs;
	m_lastFramePtsMs = ptsMs;

	int64_t gapMs = lastPtsMs == AV_NOPTS_VALUE ? 0 : PtsDiffMs(ptsMs, lastPtsMs);
	if (m_framesPerFlipCycle != 1 || m_refreshRateHz <= 0 || gapMs <= 0 || gapMs > MAX_FRAME_GAP_MS) {
		m_refreshCarry = 0;
		m_cadenceOffsetMs = 0;
		return 1;
	}

	// the frame comes too early by the rest of the previous frames
	m_cadenceOffsetMs = std::lround(m_refreshCarry * 1000 / m_refreshRateHz);
	double refreshes = gapMs * m_refreshRateHz / 1000 + m_refreshCarry;
	int count = std::max(1, static_cast<int>(std::lround(refreshes)));
	m_refreshCarry = std::clamp(refreshes - count, -0.5, 0.5);

	return count;
}

/*****************************************************************************
 * Grabbing
 ****************************************************************************/

/**
 * Trigger a screen grab
 *
 * @retval 0     on success, grab was triggered
 * @retval 1     on timeout, grab was not triggered
 */
int cVideoRender::TriggerGrab(void)
{
	int timeoutMs = 500;
	cMutex mutex;
	mutex.Lock();
	m_startgrab = true;
	int err = 0;

	if (!m_grabCond.TimedWait(mutex, timeoutMs)) {
		LOGWARNING("videorender: %s: timed out after %dms", __FUNCTION__, timeoutMs);
		err = 1;
	}

	std::lock_guard<std::mutex> lock(m_grabMutex);
	m_startgrab = false;

	return err;
}

/**
 * Copy current video, osd and pip buffers to dedicated grabbing buffers
 *
 * @param grabPip   true, if the pip buffer should be grabbed
 */
void cVideoRender::CreateGrabBuffers(bool grabPip)
{
	std::lock_guard<std::mutex> lock(m_grabMutex);

	if (!m_startgrab)
		return;

	if (m_pBufOsd && m_osdShown) {
		LOGDEBUG2(L_GRAB, "videorender: %s: Trigger osd grab arrived", __FUNCTION__);
		m_grabOsd.Set(m_pBufOsd);
	}

	cDrmBuffer *pbuf = m_pCurrentlyDisplayed ? m_pCurrentlyDisplayed : nullptr;
	if (pbuf) {
		LOGDEBUG2(L_GRAB, "videorender: %s: Trigger video grab arrived", __FUNCTION__);
		m_grabVideo.Set(pbuf);
	}

	cDrmBuffer *pipBuf = m_pCurrentlyPipDisplayed ? m_pCurrentlyPipDisplayed : nullptr;
	if (pipBuf && grabPip) {
		LOGDEBUG2(L_GRAB, "videorender: %s: Trigger pip grab arrived", __FUNCTION__);
		m_grabPip.Set(pipBuf);
	}

	m_grabCond.Broadcast();
}

/**
 * Clear the grab drm buffers
 */
void cVideoRender::ClearGrabBuffers(void)
{
	std::lock_guard<std::mutex> lock(m_grabMutex);

	m_grabOsd.Clear();
	m_grabVideo.Clear();
	m_grabPip.Clear();
}

/**
 * Get some rendering statistics
 *
 * @param[out] duped      number of duplicated frames
 * @param[out] dropped    number of dropped frames
 * @param[out] counter    number of decoded frames
 */
void cVideoRender::GetStats(int *duped, int *dropped, int *counter)
{
	*duped = m_framesDuped;
	*dropped = m_framesDropped;
	*counter = m_startCounter;
}

/*****************************************************************************
 * Setup and initialization
 ****************************************************************************/

/**
 * Wrapper to set the osd size in the device
 *
 * @param width           osd width
 * @param height          osd height
 */
void cVideoRender::SetOsdSize(int width, int height)
{
	m_osdWidth = width;
	m_osdHeight = height;
	m_pDevice->SetOsdSize(width, height);
}

/**
 * Wrapper to set the screen size in the device
 *
 * @param width           screen width
 * @param height          screen height
 * @param refreshRateHz   screen refresh rate in Hz
 * @param interlaced      true, if this is an interlaced screen mode
 */
void cVideoRender::SetScreenSize(int width, int height, double refreshRateHz, bool interlaced)
{
	m_refreshRateHz = refreshRateHz;
	m_pDevice->SetScreenSize(width, height);
	m_framesPerFlipCycle = interlaced ? 2 : 1;
	m_flipCounter = 0;
}

/**
 * Wrapper to set the display mode
 *
 * @param idx      idx in the setup menu display mode array
 */
void cVideoRender::SetDisplayMode(int idx)
{
	m_pDevice->SetDisplayMode(idx);
}

/**
 * Check, if the display supports the mode
 *
 * @param mode      display mode
 */
bool cVideoRender::CanHandleMode(sDrmMode *mode)
{
	return m_pDrmDevice->CanHandleMode(mode);
}

/**
 * Set the osd plane with the buffer of the software osd at the start
 *
 * A scaled osd is set with the first drawing (see SetOsdBuffer()), the osd plane
 * may not scale (see TestOsdPlaneScaling()).
 *
 * @param modeReq    atomic mode request
 */
void cVideoRender::SetSoftOsdPlane(drmModeAtomicReqPtr modeReq)
{
	cDrmPlane *osdPlane = m_pDrmDevice->OsdPlane();
	osdPlane->SetParams(m_pDrmDevice->CrtcId(), m_pBufOsd->Id(),
		0, 0, m_pDrmDevice->DisplayWidth(), m_pDrmDevice->DisplayHeight(),
		0, 0, m_pBufOsd->Width(), m_pBufOsd->Height());

	if (m_pBufOsd->Width() == m_pDrmDevice->DisplayWidth() && m_pBufOsd->Height() == m_pDrmDevice->DisplayHeight())
		osdPlane->SetPlane(modeReq);
	else
		osdPlane->ClearPlane(modeReq);
}

/**
 * Test, if the osd plane can scale the osd (e.g. not on all windows of a rockchip vop)
 *
 * @return true, if a scaled osd plane passes the atomic check (also, if the test can't be done)
 */
bool cVideoRender::TestOsdPlaneScaling(void)
{
	cDrmBuffer buf;
	buf.Setup(m_pDrmDevice->Fd(), m_pDrmDevice->OsdWidth(), m_pDrmDevice->OsdHeight(), DRM_FORMAT_ARGB8888, nullptr, false);
	if (!buf.Id())
		return true;

	drmModeAtomicReqPtr modeReq = m_pDrmDevice->ModeAtomicAlloc();
	if (!modeReq) {
		buf.Destroy();
		return true;
	}

	// half the size
	cDrmPlane plane;
	plane.SetId(m_pDrmDevice->OsdPlane()->GetId());
	plane.FillProperties(m_pDrmDevice->Fd());
	plane.SetParams(m_pDrmDevice->CrtcId(), buf.Id(),
		0, 0, m_pDrmDevice->DisplayWidth() / 2, m_pDrmDevice->DisplayHeight() / 2,
		0, 0, buf.Width(), buf.Height());
	plane.SetPlane(modeReq);

	bool canScale = m_pDrmDevice->ModeAtomicCommit(modeReq, DRM_MODE_ATOMIC_TEST_ONLY, nullptr) == 0;
	LOGDEBUG2(L_DRM, "videorender: %s: osd plane %d %s", __FUNCTION__, plane.GetId(), canScale ? "can scale" : "can't scale");

	m_pDrmDevice->ModeAtomicFree(modeReq);
	plane.FreeProperties();
	buf.Destroy();

	return canScale;
}

/**
 * Create the osd in the size of the display mode
 *
 * For an osd plane, which can't scale, or with the setting
 * VideoOsdFollowsDisplayMode (see ReInitDisplayMode()). Only while
 * the display thread is halted or not started and the OpenGL thread is
 * stopped. The main thread tells VDR the new osd size.
 */
void cVideoRender::ResizeOsd(void)
{
#ifdef USE_GLES
	if (!m_disableOglOsd) {
		if (m_bo)
			gbm_surface_release_buffer(m_pDrmDevice->GbmSurface(), m_bo);
		m_bo = m_pNextBo = m_pOldBo = nullptr;
		m_pBufOsd = nullptr;     // the drm buffer belongs to the buffer object

		m_pDrmDevice->ExitEGL();
		m_pDrmDevice->ExitGbm();
		if (m_pDrmDevice->InitGbm() || m_pDrmDevice->InitEGL())
			LOGERROR("videorender: %s: the osd can't be created in the new size", __FUNCTION__);
	} else
#endif
	{
		m_pBufOsd->Destroy();
		m_pBufOsd->Setup(m_pDrmDevice->Fd(), m_pDrmDevice->OsdWidth(), m_pDrmDevice->OsdHeight(), DRM_FORMAT_ARGB8888, nullptr, false);
	}

	SetOsdSize(m_pDrmDevice->OsdWidth(), m_pDrmDevice->OsdHeight());
	m_osdShown = false;
	m_osdResizePending = false;
}

/**
 * Init the osd and black buffer
 *
 * The osd buffer is only created in non-GLES mode
 *
 * Size of the black buffer: Initial (default) display size
 * Size of the osd buffer:   User requested size (if set as commandline arg) or initial (default) display size
 */
void cVideoRender::InitBuffers(void)
{
	// osd fb
#ifndef USE_GLES
	if (!m_pBufOsd)
		m_pBufOsd = new cDrmBuffer();

	m_pBufOsd->Setup(m_pDrmDevice->Fd(), m_pDrmDevice->OsdWidth(), m_pDrmDevice->OsdHeight(), DRM_FORMAT_ARGB8888, nullptr, false);
#else
	if (m_disableOglOsd) {
		if (!m_pBufOsd)
			m_pBufOsd = new cDrmBuffer();

		m_pBufOsd->Setup(m_pDrmDevice->Fd(), m_pDrmDevice->OsdWidth(), m_pDrmDevice->OsdHeight(), DRM_FORMAT_ARGB8888, nullptr, false);
	}
#endif

	// black fb
	LOGDEBUG2(L_DRM, "videorender: %s: Try to create a black FB", __FUNCTION__);
	m_bufBlack.Setup(m_pDrmDevice->Fd(), m_pDrmDevice->DisplayWidth(), m_pDrmDevice->DisplayHeight(), DRM_FORMAT_NV12, nullptr, false);
	m_bufBlack.FillBlack();
}

/**
 * Re-Initialize the drm device with current display mode settings
 *
 * Requests a new osd in the size of the display mode, if needed (see ResizeOsd()).
 */
void cVideoRender::ReInitDisplayMode(void)
{
	if (m_pDrmDevice->ReInit())
		LOGFATAL("videorender: %s: Init drm device failed", __FUNCTION__);

	drmModeAtomicReqPtr modeReq;
	const uint32_t flags = DRM_MODE_ATOMIC_ALLOW_MODESET;
	uint32_t modeID = 0;

	if (m_pDrmDevice->CreateModeBlob(&modeID) != 0)
		LOGFATAL("videorender: %s: Failed to create mode property blob.", __FUNCTION__);
	if (!(modeReq = m_pDrmDevice->ModeAtomicAlloc())) {
		m_pDrmDevice->DestroyModeBlob(modeID);
		LOGFATAL("videorender: %s: cannot allocate atomic request (%d): %m", __FUNCTION__, errno);
	}

	m_pDrmDevice->SetCrtcModeId(modeReq, modeID);
	m_pDrmDevice->SetConnectorCrtcId(modeReq);

	// the old plane positions may be outside of the new mode, the next page flip sets them again
	cDrmPlane *videoPlane = m_pDrmDevice->VideoPlane();
	videoPlane->SetParams(m_pDrmDevice->CrtcId(), m_bufBlack.Id(),
		0, 0, m_pDrmDevice->DisplayWidth(), m_pDrmDevice->DisplayHeight(),
		0, 0, m_bufBlack.Width(), m_bufBlack.Height());
	videoPlane->SetPlane(modeReq);
	if (m_pDrmDevice->HasPipPlane())
		m_pDrmDevice->PipPlane()->ClearPlane(modeReq);

	// an osd plane, which can't scale, or the setup needs an osd in the size of the display mode (see ResizeOsd())
	// not GetOsdSize() of the device, it locks the state machine, which calls this
	if ((!m_osdPlaneCanScale || m_pConfig->ConfigVideoOsdFollowsDisplayMode) &&
	    (m_osdWidth != static_cast<int>(m_pDrmDevice->OsdWidth()) || m_osdHeight != static_cast<int>(m_pDrmDevice->OsdHeight()))) {
		m_pDrmDevice->OsdPlane()->ClearPlane(modeReq);
		m_osdResizePending = true;
		LOGINFO("videorender: the osd is created in %" PRIu64 "x%" PRIu64 " (%s)", m_pDrmDevice->OsdWidth(), m_pDrmDevice->OsdHeight(),
			m_osdPlaneCanScale ? "follows the display mode" : "the osd plane can't scale");
	}

	if (m_pDrmDevice->ModeAtomicCommit(modeReq, flags, nullptr) != 0) {
		m_pDrmDevice->ModeAtomicFree(modeReq);
		m_pDrmDevice->DestroyModeBlob(modeID);
		LOGFATAL("videorender: %s: cannot set atomic mode (%d): %m", __FUNCTION__, errno);
	}

	m_pDrmDevice->ModeAtomicFree(modeReq);
	m_pDrmDevice->DestroyModeBlob(modeID);
	SetVblankReference();

	// set the osd plane in the new size
	if (m_pBufOsd)
		m_pBufOsd->MarkDirty();
}

/**
 * Initialize the renderer
 *
 * @retval 0 on success
 * @retval -1 on error
 */
int cVideoRender::Init(void)
{
	if (m_pDrmDevice->Init()) {
		LOGERROR("videorender: %s: Init drm device failed", __FUNCTION__);
		return -1;
	}

#ifdef USE_GLES
	if (!m_disableOglOsd && (m_pDrmDevice->InitGbm() || m_pDrmDevice->InitEGL())) {
		LOGERROR("videorender: %s: Init failed", __FUNCTION__);
		Exit();
		return -1;
	}
#endif

	m_pDevice->SetDrmCanDisplayPip(m_pDrmDevice->HasPipPlane());

	cDrmPlane *videoPlane = m_pDrmDevice->VideoPlane();
	cDrmPlane *osdPlane = m_pDrmDevice->OsdPlane();

	InitBuffers();

	// save actual modesetting
	m_pDrmDevice->SaveCrtc();

	drmModeAtomicReqPtr modeReq;
	const uint32_t flags = DRM_MODE_ATOMIC_ALLOW_MODESET;
	uint32_t modeID = 0;

	if (m_pDrmDevice->CreateModeBlob(&modeID) != 0)
		LOGFATAL("videorender: %s: Failed to create mode property blob.", __FUNCTION__);
	if (!(modeReq = m_pDrmDevice->ModeAtomicAlloc())) {
		m_pDrmDevice->DestroyModeBlob(modeID);
		LOGFATAL("videorender: %s: cannot allocate atomic request (%d): %m", __FUNCTION__, errno);
	}

	m_pDrmDevice->SetCrtcModeId(modeReq, modeID);
	m_pDrmDevice->SetConnectorCrtcId(modeReq);
	m_pDrmDevice->SetCrtcActive(modeReq, 1);

	// start with sdr, another program may have left the connector in hdr
	m_pDrmDevice->SetConnectorHdrOutputMetadata(modeReq, 0);
	m_pDrmDevice->SetConnectorColorspace(modeReq, COLORSPACE_BT709_YCC);
	m_pDrmDevice->SetConnectorMaxBpc(modeReq, MAXBPC_SDR);

	// Osd plane
	// We don't have the m_pBufOsd for OpenGL yet, so we can't set anything. Set src and FbId later when osd was drawn,
	// but initially move the OSD behind the VIDEO
#ifndef USE_GLES
	SetSoftOsdPlane(modeReq);
#else
	if (m_disableOglOsd)
		SetSoftOsdPlane(modeReq);
	else
		osdPlane->ClearPlane(modeReq);
#endif
	if (m_pDrmDevice->UseZpos()) {
		videoPlane->SetZpos(m_pDrmDevice->ZposOverlay());
		videoPlane->SetPlaneZpos(modeReq);
#ifdef USE_GLES
		osdPlane->SetZpos(m_pDrmDevice->ZposPrimary());
		osdPlane->SetPlaneZpos(modeReq);
#endif
	}

	// Black buffer for video plane
	videoPlane->SetParams(m_pDrmDevice->CrtcId(), m_bufBlack.Id(),
		0, 0, m_pDrmDevice->DisplayWidth(), m_pDrmDevice->DisplayHeight(),
		0, 0, m_bufBlack.Width(), m_bufBlack.Height());

	videoPlane->SetPlane(modeReq);

	if (m_pDrmDevice->ModeAtomicCommit(modeReq, flags, nullptr) != 0) {
#ifndef USE_GLES
		osdPlane->DumpParameters("osd");
#endif
		videoPlane->DumpParameters("video");

		m_pDrmDevice->DestroyModeBlob(modeID);
		m_pDrmDevice->ModeAtomicFree(modeReq);
		LOGFATAL("videorender: %s: cannot set atomic mode (%d): %m", __FUNCTION__, errno);
	}

	m_pDrmDevice->DestroyModeBlob(modeID);
	m_pDrmDevice->ModeAtomicFree(modeReq);
	SetVblankReference();

	m_osdShown = false;
	m_osdPlaneCanScale = TestOsdPlaneScaling();

	// a fixed osd resolution (-g) needs an osd plane, which can scale
	if (!m_osdPlaneCanScale && (m_pDrmDevice->OsdWidth() != m_pDrmDevice->DisplayWidth() || m_pDrmDevice->OsdHeight() != m_pDrmDevice->DisplayHeight())) {
		LOGWARNING("videorender: the osd plane can't scale, the osd resolution %" PRIu64 "x%" PRIu64 " is replaced by the display mode",
			m_pDrmDevice->OsdWidth(), m_pDrmDevice->OsdHeight());
		m_pDrmDevice->ResetUserOsdSize();
		ResizeOsd();
	}

	// init variables page flip
	m_pDrmDevice->InitEvent();

	Start();

	return 0;
}

/**
 * Delete the osd and black buffer
 *
 * The GBM buffer objects of the GLES OSD belong to the GBM surface: the locked
 * one is released here, they are destroyed with the EGL surface.
 */
void cVideoRender::DeleteBuffers(void)
{
	m_bufBlack.Destroy();
	m_pipShowBlack = false;
#ifdef USE_GLES
	if (m_disableOglOsd) {
		if (m_pBufOsd) {
			m_pBufOsd->Destroy();
			delete m_pBufOsd;
		}
	} else {
		if (m_bo)
			gbm_surface_release_buffer(m_pDrmDevice->GbmSurface(), m_bo);

		m_bo = m_pNextBo = m_pOldBo = nullptr;
		m_pBufOsd = nullptr;     // the drm buffer belongs to the buffer object
	}
#else
	if (m_pBufOsd) {
		m_pBufOsd->Destroy();
		delete m_pBufOsd;
	}
#endif
}

/**
 * Exit and cleanup the renderer
 */
void cVideoRender::Exit(void)
{
	LOGDEBUG("videorender: %s", __FUNCTION__);

	Reset();
	Stop();

	// a held last frame keeps the decoder of the previous stream alive
	ReleaseHeldFrame();

	// restore saved CRTC configuration
	m_pDrmDevice->RestoreCrtc();

	if (m_hasDoneHdrModeset)
		RestoreColorSpace();

	// another drm master may change the plane properties
	m_videoColorEncoding = -1;
	m_videoColorRange = -1;

	m_pDrmDevice->VideoPlane()->FreeProperties();
	m_pDrmDevice->OsdPlane()->FreeProperties();

	DeleteBuffers();

#ifdef USE_GLES
	if (!m_disableOglOsd) {
		m_pDrmDevice->ExitEGL();
		m_pDrmDevice->ExitGbm();
	}
#endif

	m_pDrmDevice->Close();
}

/**
 * Set size and position of the video on the screen
 *
 * @param rect         a cRect, where the video should be rendered in
 */
void cVideoRender::SetVideoOutputPosition(const cRect &rect)
{
	m_videoRect.Set(rect.Point(), rect.Size());
	m_videoRectScreen.Set(m_pDrmDevice->DisplayWidth(), m_pDrmDevice->DisplayHeight());

	if (m_videoRect.IsEmpty())
		m_videoIsScaled = false;
	else
		m_videoIsScaled = true;

	LOGDEBUG("videorender: %s: %d %d %d %d%s", __FUNCTION__, rect.X(), rect.Y(), rect.Width(), rect.Height(), m_videoIsScaled ? ", video is scaled" : "");
}

/**
 * Process queued events and forward to event receiver
 */
void cVideoRender::ProcessEvents(void)
{
	for (Event event : m_eventQueue)
		m_pDevice->TriggerEvent(event);

	m_eventQueue.clear();
}

/**
 * Set the size and position of the pip window
 *
 * @param useAlt       true, if the alternative position and size (see setup menu) should be used
 */
void cVideoRender::SetPipSize(bool useAlt)
{
	if (useAlt) {
		m_pipScalePercent = m_pConfig->ConfigPipAltScalePercent;
		m_pipLeftPercent = m_pConfig->ConfigPipAltLeftPercent;
		m_pipTopPercent = m_pConfig->ConfigPipAltTopPercent;
	} else {
		m_pipScalePercent = m_pConfig->ConfigPipScalePercent;
		m_pipLeftPercent = m_pConfig->ConfigPipLeftPercent;
		m_pipTopPercent = m_pConfig->ConfigPipTopPercent;
	}
}

/*****************************************************************************
 * Buffer reuse strategy: use-once
 ****************************************************************************/
/**
 * Get a clean buffer, which is destroyed after it was shown (trick speed)
 *
 * @param pool    the pool
 *
 * @return        the buffer (nullptr, if none is available)
 */
cDrmBuffer *cBufferStrategyUseOnce::GetBuffer(cDrmBufferPool *pool, AVDRMFrameDescriptor *)
{
	cDrmBuffer *buf = pool->FindUninitilized();

	if (buf)
		buf->SetDestroyAfterUse(true);

	return buf;
}

/*****************************************************************************
 * Buffer reuse strategy: reuse
 ****************************************************************************/
/**
 * Get the buffer, which imported the DMA-BUF of the frame already, or a clean one
 *
 * The decoder reuses its DMA-BUFs, so their imports are reused, too. If the pool
 * is full, the imports of the DMA-BUFs, which the decoder closed, are destroyed.
 *
 * @param pool         the pool
 * @param primedata    DRM descriptor of the decoded frame
 *
 * @return             the buffer (nullptr, if none is available)
 */
cDrmBuffer *cBufferStrategyReuseHardware::GetBuffer(cDrmBufferPool *pool, AVDRMFrameDescriptor *primedata)
{
	cDrmBuffer *buf = pool->FindByDmaBufHandle(primedata->objects[0].fd);

	if (buf)
		return buf;

	buf = pool->FindUninitilized();
	if (buf)
		return buf;

	// the pool is full of the buffers of DMA-BUFs, which the decoder closed meanwhile
	pool->DestroyStaleImports();

	return pool->FindUninitilized();
}

/**
 * Get a used buffer, which isn't shown anymore, or a clean one
 *
 * @param pool    the pool
 *
 * @return        the buffer (nullptr, if none is available)
 */
cDrmBuffer *cBufferStrategyReuseSoftware::GetBuffer(cDrmBufferPool *pool, AVDRMFrameDescriptor *)
{
	cDrmBuffer *buf = pool->FindNoPresentationPending();

	if (buf)
		return buf;
	else
		return pool->FindUninitilized();
}

/*****************************************************************************
 * Decoding strategy: software
 ****************************************************************************/
/**
 * Copy a software decoded NV12 frame into a dumb buffer
 *
 * A reused buffer is created again, if the size of the frame changed.
 *
 * @param buf            the drm buffer
 * @param drmDeviceFd    file descriptor of the drm device
 * @param inframe        the decoded frame (it is freed)
 *
 * @return               a DRM_PRIME frame, which references the buffer
 */
AVFrame *cDecodingStrategySoftware::PrepareDrmBuffer(cDrmBuffer *buf, int drmDeviceFd, AVFrame *inframe)
{
	// a reused buffer may have a different size after a resolution change
	if (buf->IsDirty() && (buf->Width() != (uint32_t)inframe->width || buf->Height() != (uint32_t)inframe->height))
		buf->Destroy();

	if (!buf->IsDirty()) {
		buf->Setup(drmDeviceFd, inframe->width, inframe->height, DRM_FORMAT_NV12, nullptr, true);

		int dmaBufHandle;
		if (drmPrimeHandleToFD(drmDeviceFd, buf->PrimeHandle(0), DRM_CLOEXEC | DRM_RDWR, &dmaBufHandle))
			LOGFATAL("videorender: %s: Failed to retrieve the Prime FD (%d): %m", __FUNCTION__, errno);

		buf->SetDmaBufHandle(dmaBufHandle);
	}

	// The linesize of the frame may be larger than the pitch of the buffer (padding),
	// so only copy the visible width. Both NV12 planes have a width of inframe->width bytes.
	for (int i = 0; i < inframe->height; ++i)
		memcpy(buf->Plane(0) + i * buf->Pitch(0), inframe->data[0] + i * inframe->linesize[0], inframe->width);

	for (int i = 0; i < inframe->height / 2; ++i)
		memcpy(buf->Plane(1) + i * buf->Pitch(1), inframe->data[1] + i * inframe->linesize[1], inframe->width);

	AVFrame *frame = av_frame_alloc();
	frame->pts = inframe->pts;
	frame->width = inframe->width;
	frame->height = inframe->height;
	frame->format = AV_PIX_FMT_DRM_PRIME;
	frame->sample_aspect_ratio = inframe->sample_aspect_ratio;
	// keep the color description (needed to read the buffer, e.g. for the ambient image)
	frame->colorspace = inframe->colorspace;
	frame->color_range = inframe->color_range;
	frame->color_primaries = inframe->color_primaries;
	frame->color_trc = inframe->color_trc;

	frame->format = AV_PIX_FMT_DRM_PRIME;
	AVDRMFrameDescriptor *primedata = (AVDRMFrameDescriptor *)av_mallocz(sizeof(AVDRMFrameDescriptor));
	primedata->objects[0].fd = buf->DmaBufHandle();
	frame->data[0] = (uint8_t *)primedata;
	frame->buf[0] = av_buffer_create((uint8_t *)primedata, sizeof(*primedata), ReleaseFrame, nullptr, AV_BUFFER_FLAG_READONLY);

	av_frame_free(&inframe);

	return frame;
}

/*****************************************************************************
 * Decoding strategy: hardware
 ****************************************************************************/
/**
 * Import the DMA-BUFs of a hardware decoded frame into a clean buffer
 *
 * @param buf            the drm buffer
 * @param drmDeviceFd    file descriptor of the drm device
 * @param frame          the decoded DRM_PRIME frame
 *
 * @return               the given frame
 */
AVFrame *cDecodingStrategyHardware::PrepareDrmBuffer(cDrmBuffer *buf, int drmDeviceFd, AVFrame *frame)
{
	if (!buf->IsDirty()) {
		AVDRMFrameDescriptor *primedata = (AVDRMFrameDescriptor *)frame->data[0];
		buf->Setup(drmDeviceFd, frame->width, frame->height, DRM_FORMAT_INVALID, primedata, false);
	}

	return frame;
}
