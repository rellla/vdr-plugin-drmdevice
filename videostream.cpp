// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file videostream.cpp
 * Video Input Stream
 *
 * This file defines cVideoStream, which is repsonsible for
 * handling the video stream.
 *
 * @copyright 2011 - 2015 by Johns.  All Rights Reserved.
 * @copyright 2018 - 2019 by zille.  All Rights Reserved.
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include <functional>
#include <set>
#include <string>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/timestamp.h>
}

#include <vdr/i18n.h>
#include <vdr/skins.h>
#include <vdr/thread.h>

#include "config.h"
#include "h264parser.h"
#include "hardwaredevice.h"
#include "logger.h"
#include "misc.h"
#include "queue.h"
#include "videodecoder.h"
#include "videofilter.h"
#include "videostream.h"
#include "videorender.h"

/** marker of a packet (AVPacket::opaque), the decoder is restarted before it */
static char s_restartDecoder;

/**
 * Get the display mode for a video
 *
 * The mode has the visible size of the video, not the coded size (e.g. 1088 lines
 * of a 1080 H.264 video). An anamorphic HD video (e.g. 1280x1080) is shown in
 * 16:9, the display has no mode with its width.
 *
 * @param ctx              decoder context
 * @param refreshRateHz    refresh rate of the mode
 * @param interlaced       true for an interlaced mode
 * @param sdAs1080i        true, if 576i is output as 1080i (see cDeviceConfig::SdAs1080i())
 * @return                 the display mode
 */
static sDrmMode VideoDisplayMode(const AVCodecContext *ctx, double refreshRateHz, bool interlaced, bool sdAs1080i = false)
{
	if (sdAs1080i)
		return { 1920, 1080, refreshRateHz, interlaced };
	if (AnamorphicHdSar(ctx->width, ctx->height).num)
		return { ctx->height * 16 / 9, ctx->height, refreshRateHz, interlaced };

	return { ctx->width, ctx->height, refreshRateHz, interlaced };
}

/*****************************************************************************
 * cVideoStream class
 ****************************************************************************/

/**
 * Create a video stream
 *
 * @param render            the video renderer
 * @param hardwareQuirks    quirks of the hardware (QUIRK_*)
 * @param drmBufferQueue    queue of the buffers to display
 * @param config            the configuration
 * @param isPipStream       true for the pip stream
 * @param frameOutput       pushes a decoded frame to the renderer
 */
cVideoStream::cVideoStream(cVideoRender *render, int hardwareQuirks, cQueue<cDrmBuffer> *drmBufferQueue, cDeviceConfig *config, bool isPipStream, std::function<void(AVFrame *)> frameOutput)
	: cThread(isPipStream ? "drmdev PIP dec" : "drmdev main dec"),
	  m_pConfig(config),
	  m_pDecoder(nullptr),
	  m_pRender(render),
	  m_identifier(isPipStream ? "PIP" : "main"),
	  m_isPipStream(isPipStream),
	  m_frameOutput(frameOutput),
	  m_pDrmBufferQueue(drmBufferQueue),
	  m_videoFilter(m_pDrmBufferQueue, isPipStream ? "drmdev PIP fil" : "drmdev main fil", frameOutput),
	  m_hardwareQuirks(hardwareQuirks),
	  m_userDisabledDeinterlacer(config->ConfigDisableDeint),
	  m_deinterlacerDeactivated(isPipStream ? true : false)
{
	m_decoderFallbackToSwNumPkts = config->ConfigDecoderFallbackToSw ? config->ConfigDecoderFallbackToSwNumPkts : 0;

	LOGDEBUG("videostream %s: %s", __FUNCTION__, m_identifier);
	if (m_decoderFallbackToSwNumPkts)
		LOGDEBUG2(L_CODEC, "videostream %s: %s: fallback to sw decoder after %d packets sent", __FUNCTION__, m_identifier, m_decoderFallbackToSwNumPkts);
}

cVideoStream::~cVideoStream(void)
{
	LOGDEBUG("videostream %s: %s", __FUNCTION__, m_identifier);
}

/**
 * Drains the video stream by finalizing any pending data.
 *
 * This function completes processing of any remaining PES fragments in the fragmentation
 * buffer, then pushes a nullptr packet to the queue to signal a flush operation to the decoder.
 *
 * @return false, if the packet queue is full
 */
bool cVideoStream::Drain(void)
{
	return m_packets.Push(nullptr);
}

/**
 * Pushes a pre-assembled AVPacket directly to the processing queue.
 *
 * This function bypasses the PES fragmentation/reassembly mechanism and directly
 * pushes an already-complete AVPacket to the m_packets queue for decoding. Used
 * when packets are received from sources that don't require fragmentation handling.
 * The stream takes the ownership of the packet, a packet which can't be queued is freed.
 *
 * @param avpkt            The AVPacket to push to the queue
 * @param restartDecoder   restart the decoder before this packet is decoded (a key frame after damaged video)
 * @return                 true if the packet was successfully pushed, false otherwise
 */
bool cVideoStream::PushAvPacket(AVPacket *avpkt, bool restartDecoder)
{
	if (!avpkt)          // e.g. an empty reassembly buffer
		return false;

	if (restartDecoder)
		avpkt->opaque = &s_restartDecoder;

	if (avpkt->pts != AV_NOPTS_VALUE)
		m_inputPts = avpkt->pts;

	LOGDEBUG2(L_PACKET, "videostream: %s: push PTS %s", __FUNCTION__, Timestamp2StringPts(avpkt->pts));

	if (!m_packets.Push(avpkt)) {
		// nobody retries a rejected packet, so don't leak it
		LOGWARNING("videostream: %s: %s: packet queue full, drop packet", m_identifier, __FUNCTION__);
		av_packet_free(&avpkt);
		return false;
	}

	return true;
}

/**
 * Exit video stream
 */
void cVideoStream::Exit(void)
{
	LOGDEBUG("videostream %s: %s:", m_identifier, __FUNCTION__);

	Stop();

	if (m_pDecoder) {
		m_pDecoder->Close();
		delete(m_pDecoder);
		m_pDecoder = nullptr;
	}

	ClearVdrCoreToDecoderQueue();
}

/**
 * Clears all video stream data, which is buffered to be decoded
 */
void cVideoStream::ClearVdrCoreToDecoderQueue(void)
{
	LOGDEBUG("videostream %s: %s: packets %zu", m_identifier, __FUNCTION__, m_packets.Size());

	while (!m_packets.IsEmpty()) {
		AVPacket *avpkt = m_packets.Pop();
		av_packet_free(&avpkt);
	}

	m_inputPts = AV_NOPTS_VALUE;
}

/**
 * Start the decoder
 */
void cVideoStream::StartDecoder()
{
	LOGDEBUG2(L_CODEC, "videostream %s: %s", m_identifier, __FUNCTION__);

	m_pDecoder = new cVideoDecoder(m_identifier);

	Start();
}

/**
 * Close the decoder
 */
void cVideoStream::CloseDecoder(void)
{
	LOGDEBUG2(L_CODEC, "videostream %s: %s", m_identifier, __FUNCTION__);

	m_codecId = AV_CODEC_ID_NONE;
	m_pDecoder->Close();
	{
		std::lock_guard<std::mutex> lock(m_parMutex);
		m_pPar.reset();
	}
	m_outOfMemoryRestarts = 0;
	m_forceSoftwareDecoder = false;
	m_hwDecoderWorks = false;
	m_videoDisabled = false;
	if (!m_isPipStream) {
		m_streamInfo = {};
		m_pConfig->SetVideoStreamInfo(m_streamInfo);
	}
	m_numIFrames = 0;
	m_maxFrameNum = 1;
	m_naluTypesAtStart.clear();
	m_dpbFrames.clear();
	m_ptsForFramerateDetection = AV_NOPTS_VALUE;
	m_framerateDetectionFrames = 0;
	m_minFramerateDelta = 0;
	m_lastDecodedPts = AV_NOPTS_VALUE;
	m_lastFramePts = AV_NOPTS_VALUE;
	m_framerate = 0.0;
}

/**
 * Check, if a hardware decoder is used
 */
bool cVideoStream::IsHardwareDecoder(void)
{
	return m_pDecoder->IsHardwareDecoder();
}

/**
 * Restart the decoder
 *
 * Close the decoder and open it again with the next packet like a new stream, decoding
 * continues with the next I-Frame.
 */
void cVideoStream::RestartDecoder(void)
{
	m_pDecoder->Close();
	m_newStream = true;
	m_numIFrames = 0;
	m_maxFrameNum = 1;
	m_naluTypesAtStart.clear();
	m_dpbFrames.clear();
	m_lastDecodedPts = AV_NOPTS_VALUE;
	m_lastFramePts = AV_NOPTS_VALUE;
}

/**
 * Flush the decoder
 *
 * Some hardware (RPI) needs a reopen workaround (close/open) here, because
 * hardware doesn't do the hardware flush right.
 */
void cVideoStream::FlushDecoder(void)
{
	LOGDEBUG2(L_CODEC, "videostream %s: %s", m_identifier, __FUNCTION__);
	m_lastDecodedPts = AV_NOPTS_VALUE;
	m_lastFramePts = AV_NOPTS_VALUE;

	if ((m_hardwareQuirks & QUIRK_CODEC_FLUSH_WORKAROUND) && m_pDecoder->IsHardwareDecoder()) {
		// e.g. the memory of the hw decoder is used up: the decoder thread opens it again
		if (m_pDecoder->ReopenCodec(m_codecId, Par().get(), m_timebase, 0)) {
			LOGWARNING("videostream %s: %s: Could not reopen the decoder (flush), restart it", m_identifier, __FUNCTION__);
			RestartDecoder();
		}
	} else {
		m_pDecoder->FlushBuffers();
	}
}

/**
 * Check, if we need to force the decoder to decode the frame (force a decoder drain)
 *
 * Get the number of packets we need to have in the buffer while in interlaced
 * trickspeed mode, in order to get a decoded frameout of the decoder.
 *
 * In a normal interlaced h264 stream we need to force decoding after sending 2 packets in
 * backwards trickspeed to get a decoded frame, in an mpeg2 stream 1 packet is enough.
 *
 * This minPkts magic guarantees, that we don't drain the decoder too early, but exactly after
 * the right amount of packets was sent in trickspeed mode.
 */
void cVideoStream::CheckForcingFrameDecode(void)
{
	int minPkts = m_interlaced ? m_trickpkts : 1;

	if (!m_pRender->IsForwardTrickspeed()) {
		m_sentTrickPkts++;
		if (m_sentTrickPkts >= minPkts) {
			m_pDecoder->SendPacket(nullptr);
			m_sentTrickPkts = 0;
		}
	}
}

/**
 * Open the decoder including an H.264 parsing if needed
 *
 * The held last frame of the previous stream keeps its decoder alive (see
 * cVideoRender::HoldLastFrame()), so a decoder, which can't run twice (e.g. a
 * hardware decoder with only one instance), may fail to open meanwhile. Then the
 * render thread releases the frame (black is shown) and the decoder is opened
 * again, when it is released.
 *
 * @return true, if the decoder is open
 */
bool cVideoStream::OpenDecoder(void)
{
	if (m_pRender->IsHeldFrameReleaseRequested())
		return false;

	// 576i MPEG-2 is scaled to 1080i in software (see SdAs1080i())
	bool forceSoftware = m_forceSoftwareDecoder || (!m_isPipStream && m_codecId == AV_CODEC_ID_MPEG2VIDEO && m_pConfig->SdAs1080i());

	bool frameHeld = m_pRender->IsLastFrameHeld();
	if (m_pDecoder->Open(m_codecId, Par().get(), m_timebase, forceSoftware, !frameHeld)) {
		// neither the hw nor the sw decoder can be opened
		if (!frameHeld || !m_pRender->RequestHeldFrameRelease()) {
			DisableVideo();
			return false;
		}

		LOGINFO("videostream %s: %s: the decoder failed to open, release the last frame of the previous stream and try again", m_identifier, __FUNCTION__);
		return false;
	}

	// e.g. the next picture of the mediaplayer has its own orientation (a still
	// picture keeps the deactivated deinterlacer)
	if (m_newCodec.exchange(false)) {
		if (m_videoFilter.Active())
			m_videoFilter.Stop();
		m_checkFilterThreadNeeded = true;
	}

	m_pConfig->CurrentDecoderType = m_pDecoder->IsHardwareDecoder() ? "hardware" : "software";
	m_pConfig->CurrentDecoderName = m_pDecoder->Name();
	m_newStream = false;
	m_logPackets = m_pConfig->ConfigParseH264StreamStart ? m_pConfig->ConfigParseH264StreamStart + 1 : 0;
	m_dropInvalidPackets = m_pConfig->ConfigDropInvalidH264PFrames ? m_pConfig->ConfigDropInvalidH264PFrames + 1 : 0;

	return true;
}

/**
 * Parse an H.264 packet
 * and test, if the packet is a P-Slice with invalid backward references
 *
 * @param avpkt          AVPacket to parse
 * @return               true, if
 *                           - the packet is a P-Slice and
 *                           - the packet has invalid backward references and
 *                           - dropping P-Slices is configured in the setup.conf and
 *                           - the P-Slice arrived before the number of configured I-Frames
 *                       false, otherwise
 */
bool cVideoStream::ParseH264Packet(AVPacket *avpkt)
{
	cH264Parser h264Packet(avpkt,
                               m_log2MaxFrameNumMinus4,
                               m_ppsNumRefIdxL0DefaultActiveMinus1,
                               m_ppsNumRefIdxL1DefaultActiveMinus1);

	if (h264Packet.HasSPS()) {
		m_maxFrameNum = 1 << (h264Packet.GetLog2MaxFrameNumMinus4() + 4);
		m_log2MaxFrameNumMinus4 = h264Packet.GetLog2MaxFrameNumMinus4();
	}

	if (h264Packet.HasPPS()) {
		m_ppsNumRefIdxL0DefaultActiveMinus1 = h264Packet.GetPpsNumRefIdxL0DefaultActiveMinus1();
		m_ppsNumRefIdxL1DefaultActiveMinus1 = h264Packet.GetPpsNumRefIdxL1DefaultActiveMinus1();
	}

	int frameNumber = h264Packet.GetFrameNum();

	if (h264Packet.IsReference()) {
		h264Packet.AddFrameNumber(frameNumber);
		m_dpbFrames.insert(frameNumber);
	} else {
		h264Packet.AddFrameNumber(-1);
	}

	if (h264Packet.IsISlice())
		m_numIFrames++;

	m_naluTypesAtStart.push_back(h264Packet.GetNalUnitString());

	if (h264Packet.IsPSlice() || h264Packet.IsBSlice()) {
		int numRefL0 = h264Packet.GetNumRefIdxL0Active();
		int numRefL1 = h264Packet.GetNumRefIdxL1Active();

		for (auto& mod : h264Packet.GetRefMods()) {
			if (mod.idc != 0 && mod.idc != 1)
				continue;

			int activeRefs = (mod.list == 0) ? numRefL0 : numRefL1;
			if (activeRefs <= 0)
				continue;

			// Compute the short-term reference frame number
			int modRef = -1;
			int diff = mod.abs_diff_pic_num_minus1 + 1;

			if (mod.idc == 0) { // subtraction
				modRef = (frameNumber - diff + m_maxFrameNum) % m_maxFrameNum;
			} else if (mod.idc == 1) { // addition
				modRef = (frameNumber + diff) % m_maxFrameNum;
			}

			// Check if this reference exists in the DPB
			if (m_dpbFrames.find(modRef) == m_dpbFrames.end()) {
				h264Packet.AddInvalidReference(modRef, frameNumber);
			} else {
				h264Packet.AddValidReference(modRef);
			}
		}

		// only print invalid references for better readability
		h264Packet.BuildInvalidReferenceString(frameNumber);
		// h264Packet.BuildValidReferenceString();

		if (h264Packet.HasInvalidBackwardReferences() && h264Packet.IsPSlice() && m_numIFrames - 1 < m_dropInvalidPackets) {
			LOGDEBUG2(L_CODEC, "videostream %s: %s: invalid backward reference, drop P-Frame %d", m_identifier, __FUNCTION__, frameNumber);
			return true;
		}
	}

	return false;
}

/**
 * Test if the packet should be dropped and parse it if needed (see ParseH264Packet())
 *
 * @param avpkt          AVPacket to test
 * @return               true, if the packet should be dropped, false otherwise
 */
bool cVideoStream::PacketDropNeeded(AVPacket *avpkt)
{
	if (!avpkt || m_codecId != AV_CODEC_ID_H264 || m_isResend || (!m_logPackets && !m_dropInvalidPackets))
		return false;

	// Check, if the packet should be dropped
	if (m_numIFrames < m_logPackets || m_numIFrames < m_dropInvalidPackets)
		return ParseH264Packet(avpkt);

	// otherwise just log H.264 frames up to the given number of I-Frames
	if (m_logPackets) {
		LOGDEBUG("videostream %s: %s: parsed H.264 stream:", m_identifier, __FUNCTION__);
		for (std::size_t i = 0; i < m_naluTypesAtStart.size(); i++)
			LOGDEBUG("[H264] (%02zu) %s", i, m_naluTypesAtStart[i].c_str());

		m_logPackets = 0;
	}

	return false;
}

/**
 * Send a packet to the decoder
 *
 * @param avpkt         AVPacket to be decoded (can be a nullptr from cVideoStream::Flush())
 *
 * @return              the return value of the decoder, 0 if the packet wasn't sent
 *
 * @note                We may not dereference avpkt without nullptr-check!
 */
int cVideoStream::SendPacket(AVPacket *avpkt)
{
	int ret = 0;

	// Force a decoder drain if the new pts is more than AV_SYNC_BORDER_MS
	// greater than the last one.
	// VDR may deliver packets out of pts order around the 33-bit PTS wrap.
	// In that case a numerically larger PTS may actually belong to an older
	// frame. Ignore differences greater than half the PTS range so they are
	// not mistaken for discontinuities.
	if (avpkt && avpkt->pts != AV_NOPTS_VALUE && m_lastDecodedPts != AV_NOPTS_VALUE &&
	    PtsToMs(avpkt->pts) - PtsToMs(m_lastDecodedPts) > AV_SYNC_BORDER_MS &&
	    std::abs(PtsToMs(avpkt->pts) - PtsToMs(m_lastDecodedPts)) < PtsToMs(1LL << 32)) {

		LOGDEBUG2(L_CODEC, "videostream: %s: discontinuity detected in video PTS %s -> %s, force decoder flush", __FUNCTION__,
			Timestamp2StringPts(m_lastDecodedPts), Timestamp2StringPts(avpkt->pts));

		// the following trace times count from here, not from the last channel switch
		if (!m_isPipStream) {
			auto now = std::chrono::steady_clock::now();
			LOGGER->SetChannelSwitchStartTime(now);
			LOGGER->SetChannelSwitchDataReceivedTime(now);
			LOGDEBUG2(L_AV_SYNC, "TRACE: discontinuity");
		}

		m_pDecoder->SendPacket(nullptr);
		m_lastDecodedPts = avpkt->pts;

	// send packet to decoder
	} else if (!PacketDropNeeded(avpkt)) {
		ret = m_pDecoder->SendPacket(avpkt);
		m_isResend = false;

		if (ret != AVERROR(EAGAIN) && ret != AVERROR_EOF) {
			avpkt = m_packets.Pop();
			if (avpkt && avpkt->pts != AV_NOPTS_VALUE)
				m_lastDecodedPts = avpkt->pts;
			av_packet_free(&avpkt);
		// a repeated decoder drain was requested, drop the nullptr-packet from the queue
		} else if (ret == AVERROR_EOF && !avpkt) {
			m_packets.Pop();
		} else {
			// PacketDropNeeded() is skipped next time, because this packet needs to be resent to the decoder
			m_isResend = true;
		}

		if (!ret && m_pRender->IsTrickSpeed())
			CheckForcingFrameDecode();

	// drop packet
	} else {
		avpkt = m_packets.Pop();
		av_packet_free(&avpkt);
		m_isResend = false;
	}

	return ret;
}

/**
 * Receive a decoded frame from the decoder
 *
 * @param[out] frame    Decoded AVFrame
 *
 * @return              0 if frame was decoded, an AVERROR otherwise
 */
int cVideoStream::ReceiveFrame(AVFrame **frame)
{
	int ret = 0;

	// receive frame from decoder
	ret = m_pDecoder->ReceiveFrame(frame);

	if (ret == AVERROR_EOF) {
		FlushDecoder();
		m_sentTrickPkts = 0;
	}

	return ret;
}

/**
 * Handle a decoder, which has no memory (e.g. the CMA memory of a hw decoder is used up)
 *
 * A hw decoder is restarted first: it frees its memory and starts again with the
 * next I-frame. If it still has no memory after MAX_OUT_OF_MEMORY_RESTARTS
 * restarts without a frame, the sw decoder is used until the stream is closed.
 * If the sw decoder fails, too, the video is dropped (see DisableVideo()).
 */
void cVideoStream::HandleOutOfMemory(void)
{
	if (m_pDecoder->IsHardwareDecoder() && ++m_outOfMemoryRestarts <= MAX_OUT_OF_MEMORY_RESTARTS) {
		LOGWARNING("videostream %s: %s: the decoder has no memory, restart it (%d/%d)", m_identifier, __FUNCTION__,
			m_outOfMemoryRestarts, MAX_OUT_OF_MEMORY_RESTARTS);
		RestartDecoder();
		return;
	}

	if (m_pDecoder->IsHardwareDecoder()) {
		LOGWARNING("videostream %s: %s: the hardware decoder has no memory, use the software decoder", m_identifier, __FUNCTION__);
		Skins.QueueMessage(mtWarning, tr("Not enough memory for the hardware decoder, decoding in software"));
		m_forceSoftwareDecoder = true;
		RestartDecoder();
		return;
	}

	DisableVideo();
}

/**
 * Drop the video, which can't be decoded, until the stream is closed
 *
 * The main stream continues with audio only (see cOutputDevice::VideoDisabledInPlayback()),
 * so the playback doesn't wait for video, which never comes.
 */
void cVideoStream::DisableVideo(void)
{
	LOGERROR("videostream %s: %s: the video can't be decoded, drop it", m_identifier, __FUNCTION__);
	if (!m_isPipStream)
		Skins.QueueMessage(mtError, tr("The video can't be decoded, playing audio only"));

	m_videoDisabled = true;
	RestartDecoder();
	ClearVdrCoreToDecoderQueue();
}

/**
 * Decodes a reassembled codec packet
 */
void cVideoStream::DecodeInput(void)
{
	// the video can't be decoded, drop the packets, which were queued meanwhile
	if (m_videoDisabled) {
		if (!m_packets.IsEmpty())
			ClearVdrCoreToDecoderQueue();
		return;
	}

	// the decoder can't make progress, if the output is full
	if (m_codecId == AV_CODEC_ID_NONE || m_pDrmBufferQueue->IsFull() || m_videoFilter.IsInputBufferFull()) {
		m_watchdog.Progress(cTimeMs::Now());
		return;
	}

	// a key frame after damaged video starts the decoder like a new stream
	if (!m_packets.IsEmpty() && m_packets.Peek() && m_packets.Peek()->opaque == &s_restartDecoder) {
		m_packets.Peek()->opaque = nullptr;
		if (!m_newStream)
			RestartDecoder();
	}

	// open decoder on new stream
	if (m_newStream && !OpenDecoder())
		return;

	// A hardware decoder may fail for good (e.g. it aborts the session on a damaged stream),
	// then it rejects every packet with EIO and has to be restarted.

	// send packet to decoder
	if (!m_packets.IsEmpty()) {
		AVPacket *avpkt = m_packets.Peek();
		int ret = SendPacket(avpkt);
		if (ret == AVERROR(EIO) && m_pDecoder->IsHardwareDecoder()) {
			LOGWARNING("videostream %s: %s: the decoder failed, restart it", m_identifier, __FUNCTION__);
			RestartDecoder();
			return;
		}
		if (ret == AVERROR(ENOMEM)) {
			HandleOutOfMemory();
			return;
		}
	}

	// receive frame from decoder and send it to the render queue
	AVFrame *frame = nullptr;
	int ret = ReceiveFrame(&frame);
	if (!ret) {
		m_watchdog.Progress(cTimeMs::Now());
		m_outOfMemoryRestarts = 0;
		RenderFrame(frame);
	} else if (ret == AVERROR(EIO) && m_pDecoder->IsHardwareDecoder()) {
		LOGWARNING("videostream %s: %s: the decoder failed, restart it", m_identifier, __FUNCTION__);
		RestartDecoder();
		return;
	} else if (ret == AVERROR(ENOMEM)) {
		HandleOutOfMemory();
		return;
	}

	// A hardware decoder may also stall without an error: it doesn't output frames anymore
	// (and soon doesn't take packets either). Only watch a decoder, which already output
	// frames, during the normal playback of the main stream with waiting packets.
	bool waiting = m_pConfig->ConfigDecoderWatchdog && m_pDecoder->IsHardwareDecoder() && m_pDecoder->GetFramesReceived() && !m_isPipStream &&
	               !m_pRender->IsTrickSpeed() && !m_pRender->IsStillpicture() && !m_pRender->IsPlaybackPaused() &&
	               !m_packets.IsEmpty();
	if (m_watchdog.Stalled(cTimeMs::Now(), waiting)) {
		LOGWARNING("videostream %s: %s: the decoder output no frame for %d ms, restart it", m_identifier, __FUNCTION__, DECODER_STALL_TIMEOUT_MS);
		m_watchdog.Progress(cTimeMs::Now());
		RestartDecoder();
		return;
	}

	// software decoder fallback check (not after a clear, e.g. a resync, if the hw decoder worked
	// with the stream: it needs some packets again, until it outputs the first frame)
	if (m_pDecoder->IsHardwareDecoder() && m_pDecoder->GetFramesReceived())
		m_hwDecoderWorks = true;
	if (m_pDecoder->IsHardwareDecoder() && !m_pDecoder->GetFramesReceived() && !m_hwDecoderWorks) {
		// log maximum number of packets needed for the hw decoder to deliver a frame
		if (m_pConfig->GetDecoderNeedsMaxPackets() < m_pDecoder->GetPacketsSent())
			m_pConfig->SetDecoderNeedsMaxPackets(m_pDecoder->GetPacketsSent());

		// fallback to software decoder if configured and hw decoder fails (the rejected packets count, too)
		if (m_decoderFallbackToSwNumPkts && m_pDecoder->GetPacketsSent() + m_pDecoder->GetPacketsRejected() > m_decoderFallbackToSwNumPkts) {
			LOGWARNING("videostream %s: %s: Could not decode frame after %d packets sent, fallback to software decoder!", m_identifier, __FUNCTION__, m_decoderFallbackToSwNumPkts);
			if (m_pDecoder->ReopenCodec(m_codecId, Par().get(), m_timebase, m_decoderFallbackToSwNumPkts))
				DisableVideo();
		}
	}
}

/**
 * Get video size and aspect ratio
 *
 * @param[out] width            visible width of the video
 * @param[out] height           visible height of the video
 * @param[out] aspect_ratio     display aspect ratio of the video (e.g. 1.78 for 16:9)
 */
void cVideoStream::GetVideoSize(int *width, int *height, double *aspect_ratio)
{
	AVCodecContext *videoCtx = m_pDecoder ? m_pDecoder->GetContext() : nullptr;

	if (videoCtx && videoCtx->height > 0) {
		*width = videoCtx->width;
		*height = videoCtx->height;

		AVRational sar = videoCtx->sample_aspect_ratio.num ? videoCtx->sample_aspect_ratio : AnamorphicHdSar(videoCtx->width, videoCtx->height);
		*aspect_ratio = *width * (sar.num ? av_q2d(sar) : 1.0) / *height;
	} else {
		*width = 0;
		*height = 0;
		*aspect_ratio = 1.0;
	}
}

/**
 * Open a video codec
 *
 * @param codecId       video codec id
 * @param par           video codec parameters
 * @param timebase      timebase
 */
void cVideoStream::Open(AVCodecID codecId, AVCodecParameters *par, AVRational timebase)
{
	m_newStream = true;
	m_newCodec = true;
	m_hwDecoderWorks = false;
	m_trickpkts = codecId == AV_CODEC_ID_MPEG2VIDEO ? 1 : 2;
	m_timebase = timebase;
	m_codecId = codecId;

	// the mediaplayer frees the parameters with the file, e.g. before the decoder
	// is flushed for the next file (a reopening decoder needs them)
	std::shared_ptr<AVCodecParameters> copy;
	if (par) {
		copy.reset(avcodec_parameters_alloc(), [](AVCodecParameters *p) { avcodec_parameters_free(&p); });
		if (!copy || avcodec_parameters_copy(copy.get(), par) < 0)
			copy.reset();
	}

	std::lock_guard<std::mutex> lock(m_parMutex);
	m_pPar = copy;
}

/**
 * Get the current codec parameters
 *
 * The caller holds them, even if another stream is opened meanwhile.
 *
 * @return              the parameters (nullptr, if there are none)
 */
std::shared_ptr<AVCodecParameters> cVideoStream::Par(void)
{
	std::lock_guard<std::mutex> lock(m_parMutex);
	return m_pPar;
}

/*****************************************************************************
 * Thread
 ****************************************************************************/

/**
 * Decoding thread loop, which periodically tries to decode input
 */
void cVideoStream::Action(void)
{
	LOGDEBUG("videostream: decoding thread started");
	while(Running()) {
		m_mutex.lock();

		DecodeInput();

		m_mutex.unlock();

		usleep(1000);
	}
	LOGDEBUG("videostream: decoding thread stopped");
}

/**
 * Stop the decoding thread
 */
void cVideoStream::Stop(void)
{
	if (!Active())
		return;

	LOGDEBUG("videostream: stopping decoding thread");
	Cancel(2);
}

/**
 * Stop filter thread
 */
void cVideoStream::CancelFilterThread(void) {
	if (m_videoFilter.Active())
		m_videoFilter.Stop();

	m_checkFilterThreadNeeded = true;
	m_useDeinterlacer = false;
	m_sdAs1080i = false;
	SetDeinterlacerDeactivated(false);
}

/**
 * Publish the properties of the main stream for the statistics, if they changed
 *
 * @param frame         decoded frame
 */
void cVideoStream::UpdateStreamInfo(const AVFrame *frame)
{
	if (m_isPipStream)
		return;

	const AVCodecContext *ctx = m_pDecoder->GetContext();
	const char *deinterlacer = !m_useDeinterlacer ? "off" :
	                           frame->format == AV_PIX_FMT_DRM_PRIME ? "hardware" : "software";

	if (m_streamInfo.width == ctx->width && m_streamInfo.height == ctx->height &&
	    m_streamInfo.frameRate == m_framerate && m_streamInfo.interlaced == m_interlaced &&
	    m_streamInfo.deinterlacer == deinterlacer && m_streamInfo.codec == avcodec_get_name(ctx->codec_id))
		return;

	m_streamInfo.codec = avcodec_get_name(ctx->codec_id);
	m_streamInfo.width = ctx->width;
	m_streamInfo.height = ctx->height;
	m_streamInfo.frameRate = m_framerate;
	m_streamInfo.interlaced = m_interlaced;
	m_streamInfo.deinterlacer = deinterlacer;
	m_pConfig->SetVideoStreamInfo(m_streamInfo);
}

/**
 * Get the duration of a frame
 *
 * The framerate of the decoder (e.g. from the MPEG-2 sequence header) or the
 * detected framerate is used. A repeated field (3:2 pulldown) lasts half a frame.
 *
 * @param frame         decoded frame
 *
 * @return duration in the timebase of the packets (0, if the framerate is unknown)
 */
int64_t cVideoStream::GetFrameDuration(const AVFrame *frame)
{
	const AVCodecContext *ctx = m_pDecoder->GetContext();
	if (ctx->pkt_timebase.num <= 0 || ctx->pkt_timebase.den <= 0)
		return 0;

	AVRational framerate = ctx->framerate;
	if (framerate.num <= 0 || framerate.den <= 0) {
		if (m_framerate <= 0)
			return 0;
		framerate = av_d2q(m_framerate, 1000);
	}

	// duration of a field (half a frame) times the number of fields
	AVRational fieldDuration = av_inv_q(av_mul_q(framerate, AVRational{2, 1}));
	return av_rescale_q(2 + frame->repeat_pict, fieldDuration, ctx->pkt_timebase);
}

/**
 * Render a frame
 *
 * Frames either go through the filter thread or directly into the render buffer.
 *
 * @param frame         frame to render
 */
void cVideoStream::RenderFrame(AVFrame * frame)
{
	if (frame->decode_error_flags || frame->flags & AV_FRAME_FLAG_CORRUPT)
		LOGWARNING("videostream: %s: %s: error_flag or FRAME_FLAG_CORRUPT", m_identifier, __FUNCTION__);

	// Old PES recordings may have a pts only on some pictures. The decoder outputs
	// the frames in display order, so a frame without pts follows the previous one.
	if (frame->pts == AV_NOPTS_VALUE && m_lastFramePts != AV_NOPTS_VALUE)
		frame->pts = m_lastFramePts + GetFrameDuration(frame);
	if (frame->pts != AV_NOPTS_VALUE)
		m_lastFramePts = frame->pts;

	if (!m_framerate && av_q2d(m_pDecoder->GetContext()->framerate) > 0.0) {
		// the decoder has a valid framerate, use it
		m_framerate = av_q2d(m_pDecoder->GetContext()->framerate);
		m_framerateDetectionFrames = FRAMERATE_DETECTION_FRAMES;
	} else if (m_framerateDetectionFrames < FRAMERATE_DETECTION_FRAMES && frame->pts != AV_NOPTS_VALUE) {
		// The decoder has no valid framerate, calculate it from pts and timebase.
		// The first two frames give the framerate at once. The following frames correct it,
		// if they have a smaller pts difference: a missing frame makes the difference larger
		// (a repeated or reordered pts isn't positive).
		if (m_ptsForFramerateDetection != AV_NOPTS_VALUE) {
			int64_t delta = frame->pts - m_ptsForFramerateDetection;
			if (delta > 0 && av_q2d(m_timebase) > 0 && (!m_minFramerateDelta || delta < m_minFramerateDelta)) {
				m_minFramerateDelta = delta;
				m_framerate = 1.0 / (delta * av_q2d(m_timebase));
			}
			m_framerateDetectionFrames++;
		}
		m_ptsForFramerateDetection = frame->pts;
	}

	// Filter thread will only be started, if the lambda function returns true
	if (m_checkFilterThreadNeeded) {
		m_timebase = m_pDecoder->GetContext()->pkt_timebase;

		// Enable the deinterlacer only if:
		// --------------------------------
		// - The user did not disable the deinterlacer
		// - The deinterlacer is not temporarily deactivated (trickspeed and still picture)
		// - A hardware quirk does not forbid using the deinterlacer
		// - It is an interlaced stream, determined by:
		//   - The codec is different from HEVC (always progressive)
		//   - The framerate is lower or equal to 30fps
		//   - Or, if the frame's interlaced flag is set
		// - the display cannot handle an interlaced mode
		// - the display can handle an interlaced mode, but the user doesn't want to use it
		//
		// General interlaced stream detection:
		// ------------------------------------
		// We cannot solely rely on the frame's interlaced flag, because the deinterlacer shall also be enabled with mixed progressive/interlaced streams (e.g. TV station "ProSieben").

		m_interlaced =
			(m_pDecoder->GetContext()->codec_id != AV_CODEC_ID_HEVC &&
			m_pDecoder->GetContext()->framerate.num > 0 &&
			av_q2d(m_pDecoder->GetContext()->framerate) < 30.1) || isInterlacedFrame(frame); // account for rounding errors when comparing double

		// don't use the deinterlacer, if display mode should follow video including interlacing
		int displayMode = m_pConfig->GetDisplayMode();
		bool followInterlacedDisplayMode = m_interlaced && (displayMode == CONFIG_DISPLAY_MODE_FOLLOW_VIDEO_INTERLACED ||
		                                                    displayMode == CONFIG_DISPLAY_MODE_INTERLACED_ONLY);

		// 576i MPEG-2 (decoded in software) is scaled to 1080i field by field, so the display deinterlaces it
		AVCodecContext *ctx = m_pDecoder->GetContext();
		bool sdAs1080i = followInterlacedDisplayMode && !m_isPipStream && m_pConfig->SdAs1080i() &&
		                 ctx->codec_id == AV_CODEC_ID_MPEG2VIDEO && ctx->height == 576 && frame->format != AV_PIX_FMT_DRM_PRIME;

		// test, if display can handle the requested mode
		// if the interlaced stream should be deinterlaced, the new mode will have doubled framerate and is progressive
		sDrmMode mode = VideoDisplayMode(m_pDecoder->GetContext(),
		                                 !followInterlacedDisplayMode ? m_framerate * 2 : m_framerate,
		                                 !followInterlacedDisplayMode ? false : m_interlaced, sdAs1080i);

		m_useDeinterlacer =
			m_interlaced &&
			!m_userDisabledDeinterlacer &&
			!m_deinterlacerDeactivated &&
			(!followInterlacedDisplayMode || !m_pRender->CanHandleMode(&mode));
		m_sdAs1080i = sdAs1080i && !m_useDeinterlacer;

		if (m_userDisabledDeinterlacer)
			LOGDEBUG("videostream: %s: %s: deinterlacer disabled by user configuration", m_identifier, __FUNCTION__);

		// Use the filter thread if:
		// - software decoded, interlaced -> software deinterlacer (bwdif filter)
		// - software decoded, progressive -> scale filter to get NV12 frames
		// - AV_PIX_FMT_DRM_PRIME, interlaced, hw deinterlacer available -> hw deinterlacer
		if (frame->format != AV_PIX_FMT_DRM_PRIME ||
		   (frame->format == AV_PIX_FMT_DRM_PRIME && m_useDeinterlacer))
			m_videoFilter.InitAndStart(m_pDecoder->GetContext(), frame, m_useDeinterlacer, m_sdAs1080i);

		m_checkFilterThreadNeeded = false;
	}

	// if interlaced material was forced to be deinterlaced, we have doubled framerate and progressive mode now
	double refreshRateHzMode = m_useDeinterlacer ? m_framerate * 2 : m_framerate;
	bool interlacedMode = m_useDeinterlacer ? false : m_interlaced;

	// reset the display mode if needed (the display mode follows the main stream only)
	sDrmMode videoMode = VideoDisplayMode(m_pDecoder->GetContext(), refreshRateHzMode, interlacedMode, m_sdAs1080i);
	if (!m_isPipStream && m_framerate &&
	   (m_pConfig->CurrentVideoDrmMode.width         != videoMode.width ||
	    m_pConfig->CurrentVideoDrmMode.height        != videoMode.height ||
	    m_pConfig->CurrentVideoDrmMode.refreshRateHz != videoMode.refreshRateHz ||
	    m_pConfig->CurrentVideoDrmMode.interlaced    != videoMode.interlaced)) {

		m_pConfig->CurrentVideoDrmMode = videoMode;

		m_pRender->SetDisplayMode(m_pConfig->GetDisplayMode());
	}

	UpdateStreamInfo(frame);

	if (m_videoFilter.Active())
		m_videoFilter.PushFrame(frame);
	else {
		// AV_PIX_FMT_DRM_PRIME, interlaced, hw deinterlacer not available
		// AV_PIX_FMT_DRM_PRIME, progressive
		// -> put the frame directly into render buffer
		if (!m_videoFilter.GetNumFramesToFilter())
			m_frameOutput(frame);
	}
}

/**
 * Check, if the packet queue, the video filter and the render queue are empty
 */
bool cVideoStream::BuffersEmpty(void)
{
	return m_packets.IsEmpty() && !m_pRender->PresentationPending() && m_videoFilter.IsInputBufferEmpty();
}
