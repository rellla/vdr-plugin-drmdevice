// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file device.cpp
 * Output Device
 *
 * This file defines cOutputDevice which is the implementation
 * of cDevice. This is the place where all the device commands
 * which are sent be VDR are placed in (i.e. Play(), TrickSpeed() ...)
 *
 * @copyright 2011 - 2015 by Johns.  All Rights Reserved.
 * @copyright 2018 - 2019 by zille.  All Rights Reserved.
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include <chrono>
#include <cinttypes>
#include <cmath>
#include <mutex>
#include <variant>
#include <libintl.h>

extern "C" {
#include <libavcodec/avcodec.h>
}

#include <vdr/dvbplayer.h>
#include <vdr/dvbspu.h>
#include <vdr/player.h>
#include <vdr/plugin.h>
#include <vdr/skins.h>
#include <vdr/status.h>
#include <vdr/thread.h>

#include "audio.h"
#include "audiodecoder.h"
#include "config.h"
#include "device.h"
#include "ambient.h"
#include "grab.h"
#ifdef USE_GLES
#include "gpurotation.h"
#endif
#include "hardwaredevice.h"
#include "jittertracker.h"
#include "logger.h"
#include "osdprovider.h"
#include "pes.h"
#include "pip.h"
#include "statemachine.h"
#include "videorender.h"
#include "videostream.h"

/**
 * Create the device
 *
 * Initializes some member variables
 *
 * @param config       pointer to cDeviceConfig class
 */
cOutputDevice::cOutputDevice(cDeviceConfig *config)
	: m_pConfig(config)
{
	m_pStateMachine = std::make_unique<cStateMachine>(this);
}

/**
 * Destroy the device
 *
 * Only delete objects, if they were created in Initialize()
 */
cOutputDevice::~cOutputDevice(void)
{
	if (!m_initialized)
		return;

	m_initialized = false; // not necessary, just for documentation

	delete m_pAmbient;
	delete m_pEventHandler;
	delete m_pPipHandler;
	delete m_pHardwareDevice;
	delete m_pSpuDecoder;
}

/*********************************************************************
 * VDR cPlugin interface (wrapped by cPluginDrmDevice)
 ********************************************************************/

/**
 * Initialize the device
 *
 * @return true
 */
bool cOutputDevice::Initialize(void)
{
	LOGDEBUG("device: %s:", __FUNCTION__);

	// the following are deleted in the destructor
	m_pSpuDecoder = new cDvbSpuDecoder();
	m_pHardwareDevice = new cHardwareDevice();
	m_pEventHandler = new cEventHandler(m_pStateMachine.get());
	m_pPipHandler = new cPipHandler(this);
	m_pAmbient = new cAmbientService();

	auto channelSwitchStartTime = std::chrono::steady_clock::now();
	LOGGER->SetChannelSwitchStartTime(channelSwitchStartTime);
	LOGGER->SetChannelSwitchDataReceivedTime(channelSwitchStartTime);

	m_pipUseAlt = m_pConfig->ConfigPipUseAlt;
	m_channelSwitchMode = static_cast<ChannelSwitchMode>(m_pConfig->ConfigVideoChannelSwitchMode);
	m_passthroughOn = m_pConfig->ConfigAudioPassthroughState;
	m_replaySpeed = m_pConfig->ConfigReplaySpeed;

	m_initialized = true;

	return true;
}

/**
 * Called by VDR when the plugin is started.
 *
 * Gets the service interface of the zapcache plugin: VDR starts all plugins,
 * before it switches to the first live channel, so PlayTs() doesn't read it yet.
 *
 * @return true
 */
int cOutputDevice::Start(void)
{
	LOGDEBUG("device: %s", __FUNCTION__);

	if (cPluginManager::CallFirstService(ZAPCACHE_SERVICE_V1_0, &m_zapCache))
		LOGINFO("device: %s: using the zapcache plugin", __FUNCTION__);

	TriggerEvent(AttachEvent{});

	return true;
}

/**
 * Called by VDR when the plugin is stopped.
 */
void cOutputDevice::Stop(void)
{
	LOGDEBUG("device: %s", __FUNCTION__);
	m_statistics.Close();

	// VDR stops the replay or the live tv (transfer) after the plugins
	if (cDevice::Replaying())
		StopReplay();
	TriggerDetachEvent();
}

/**
 * Called by VDR's main thread in every loop (wrapped by cPluginDrmDevice)
 *
 * Reports to the zapcache plugin, if the zap cache can be used: not while
 * detached or while pip is shown (pip uses the free devices, too). Closes a
 * pip without device or picture. Tells VDR a changed osd size (see
 * cVideoRender::ResizeOsd()).
 */
void cOutputDevice::MainThreadHook(void)
{
	if (m_zapCache.SetOutputAvailable)
		m_zapCache.SetOutputAvailable(!IsDetached() && !PipIsEnabled());

	m_pPipHandler->Check();

	UpdateReplayTempo();
	m_statistics.Update();

	// VDR shows an open menu again in the new osd size (not forced: it creates the fonts
	// anew, while a skin may draw with them, e.g. the channel display at the start)
	if (m_osdSizeChanged.exchange(false))
		cOsdProvider::UpdateOsdSize();
}

/**
 * Set the tempo of a replay
 *
 * This is also used by SVDRP, which doesn't store it, so the setup value stays
 * the default at startup. It is applied with the next MainThreadHook(), a
 * running replay starts again at the current position (see RestartReplay()).
 *
 * @param percent      tempo in % (100: normal)
 */
void cOutputDevice::SetReplaySpeed(int percent)
{
	m_replaySpeed = std::clamp(percent, cDeviceConfig::REPLAY_SPEED_MIN, cDeviceConfig::REPLAY_SPEED_MAX);
	LOGDEBUG("device: %s: replay speed %d%%", __FUNCTION__, m_replaySpeed.load());
	m_restartReplay = true;
	m_replayTempoTimer.Set(0);
}

/**
 * Get the tempo, which the replay currently has
 *
 * Unlike GetReplaySpeed() this is 100 with the live picture, during trick speed
 * and near the end of a replay (see UpdateReplayTempo()).
 *
 * @return tempo in % (100: normal)
 */
int cOutputDevice::GetReplayTempoPercent(void)
{
	auto attached = LockAttached();
	if (!attached)
		return 100;

	return static_cast<int>(std::lround(m_pAudio->GetReplayTempo() * 100));
}

/**
 * Apply the tempo of a replay
 *
 * The tempo is changed with a replay (also of the mediaplayer), but not with
 * the live picture. Near the end of a replay, the tempo is normal: the replay
 * of a running recording (timeshift) would reach the live picture and stall.
 * Called in the main thread, which may access the replay control.
 */
void cOutputDevice::UpdateReplayTempo(void)
{
	if (IsDetached() || !m_replayTempoTimer.TimedOut())
		return;

	m_replayTempoTimer.Set(REPLAY_TEMPO_CHECK_MS);

#if APIVERSNUM >= 20402
	cMutexLock lock;
	cControl *control = cControl::Control(lock, true);
#else
	cControl *control = cControl::Control(true);
#endif

	double tempo = 1.0;
	int current, total;
	if (m_replaySpeed != 100 && !Transferring() && control && control->GetIndex(current, total) &&
	    total - current > REPLAY_TEMPO_END_MARGIN_S * control->FramesPerSecond())
		tempo = m_replaySpeed / 100.0;

	// only after the control lock: VDR calls the device, while it holds this lock
	{
		auto attached = LockAttached();
		if (!attached)
			return;
		m_pAudio->SetReplayTempo(tempo);
	}

	// the buffered audio has the old tempo
	if (m_restartReplay)
		RestartReplay(control);
}

/**
 * Start the replay again at the current position
 *
 * The buffers are emptied and filled again from the recording, like VDR does
 * after a change of the audio track. So a new tempo applies at once instead of
 * after the buffered audio. During a pause it waits for the replay to continue.
 * Only the replay of a recording is supported.
 *
 * @param control     the replay control (nullptr: no replay)
 */
void cOutputDevice::RestartReplay(cControl *control)
{
	cDvbPlayerControl *replay = dynamic_cast<cDvbPlayerControl *>(control);
	if (!replay) {
		m_restartReplay = false;
		return;
	}

	bool play, forward;
	int speed;
	if (!replay->GetReplayMode(play, forward, speed) || !play || speed != -1)
		return;

	int current, total;
	if (replay->GetIndex(current, total, true)) {
		LOGDEBUG2(L_SOUND, "device: %s: at frame %d", __FUNCTION__, current);
		replay->Goto(current);
	}
	m_restartReplay = false;
}

/**
 * Report an event of a channel switch to the zapcache plugin (statistics)
 *
 * The plugin measures the time since the start of the channel switch itself.
 *
 * @param start         false: the first picture was shown, true: the playback started
 */
void cOutputDevice::ReportChannelSwitchEvent(bool start)
{
	if (m_zapCache.ReportSwitchEvent)
		m_zapCache.ReportSwitchEvent(start ? ZAPCACHE_PLAYBACK_STARTED : ZAPCACHE_FIRST_PICTURE);
}

/**
 * Report a frame correction of the A/V sync to the zapcache plugin (statistics)
 *
 * @param dropped       number of the dropped frames
 * @param repeated      number of the repeated frames
 */
void cOutputDevice::ReportFrameCorrection(int dropped, int repeated)
{
	if (m_zapCache.ReportFrameCorrection)
		m_zapCache.ReportFrameCorrection(dropped, repeated);
}

/*********************************************************************
 * VDR cDevice interface
 ********************************************************************/

/**
 * Informs a device that it will be the primary device
 *
 * @param on	flag if becoming or loosing primary
 */
void cOutputDevice::MakePrimaryDevice(bool on)
{
	LOGDEBUG("device: %s: %d", __FUNCTION__, on);

	if (on)
		m_pOsdProvider = new cDeviceOsdProvider(this); // no need to delete it, VDR does it

	cDevice::MakePrimaryDevice(on);
}

/**
 * Tells whether this device has an MPEG decoder
 *
 * @return true, if the device isn't detached
 */
bool cOutputDevice::HasDecoder(void) const
{
	bool hasDecoder = !IsDetached();

//	LOGDEBUG("device: %s: %d", __FUNCTION__, hasDecoder);

	return hasDecoder;
}

/**
 * Get the SPU decoder of the device (nullptr, if it has none)
 */
cSpuDecoder *cOutputDevice::GetSpuDecoder(void)
{
	LOGDEBUG("device: %s:", __FUNCTION__);
	if (!IsPrimaryDevice())
		return nullptr;

	return m_pSpuDecoder;
}

/**
 * Grabs the currently visible screen image
 *
 * @param size      size of the returned data
 * @param jpeg      flag true, create JPEG data
 * @param quality   JPEG quality
 * @param width     number of horizontal pixels in the frame
 * @param height    number of vertical pixels in the frame
 *
 * @return          the image data (nullptr on an error), the caller has to free() it
 */
uchar *cOutputDevice::GrabImage(int &size, bool jpeg, int quality, int width, int height)
{
	if (!width || !height) {
		LOGWARNING("device: %s: width or height is 0 - skip!", __FUNCTION__);
		return nullptr;
	}

	// a detach waits for the grab, before it deletes the grabber and the renderer
	std::unique_lock<std::mutex> lock(m_grabMutex, std::try_to_lock);
	if (!lock.owns_lock() || (m_pGrab && m_pGrab->IsActive())) {
		LOGWARNING("device: %s: wait for the last grab or the detach to be finished - skip!", __FUNCTION__);
		return nullptr;
	}

	if (!m_pGrab)
		return nullptr;

	LOGDEBUG2(L_GRAB, "device: %s: %d, %d, %d, %dx%d", __FUNCTION__, size, jpeg, quality, width, height);

	if (!m_pGrab->Start(jpeg, quality, width, height, m_screenWidth, m_screenHeight))
		return nullptr;

	if (!m_pGrab->ProcessGrab())
		return nullptr;

	size = m_pGrab->Size();
	uchar *result = m_pGrab->Image();

	m_pGrab->Finish();

	return result;
}

/**
 * Sets the video display format
 *
 * @param videoDisplayFormat      video display format
 * Set it to the given one (only useful if this device has an MPEG decoder).
 */
void cOutputDevice::SetVideoDisplayFormat(eVideoDisplayFormat videoDisplayFormat)
{
	LOGDEBUG("device: %s: %d", __FUNCTION__, videoDisplayFormat);

	cDevice::SetVideoDisplayFormat(videoDisplayFormat);
}

/**
 * Set the video format
 *
 * Sets the output video format to either 16:9 or 4:3 (only useful
 * if this device has an MPEG decoder).
 *
 * Should call SetVideoDisplayFormat
 *
 * @param videoFormat16_9     flag true 16:9.
 */
void cOutputDevice::SetVideoFormat(bool videoFormat16_9)
{
	LOGDEBUG("device: %s: %d", __FUNCTION__, videoFormat16_9);

	SetVideoDisplayFormat(eVideoDisplayFormat(Setup.VideoDisplayFormat));
}

/**
 * Get the video size
 *
 * Return the width, height and aspect ratio of the currently
 * displayed video material
 *
 * @param[out] width              video width
 * @param[out] height             video height
 * @param[out] aspectRatio        video aspect ratio
 *
 * @note the video_aspect is used to scale the subtitle.
 */
void cOutputDevice::GetVideoSize(int &width, int &height, double &aspectRatio)
{
	auto attached = LockAttached();
	if (!attached) { // return default values according to vdr docs
		width = 0;
		height = 0;
		aspectRatio = 1.0;
		return;
	}

	m_pVideoStream->GetVideoSize(&width, &height, &aspectRatio);
//	LOGDEBUG("device: %s: %d x %d @ %f", __FUNCTION__, width, height, aspectRatio);
}

/**
 * Returns the width, height and aspect ratio the OSD should have
 *
 * @param[out] width              osd width
 * @param[out] height             osd height
 * @param[out] aspectRatio        osd aspect ratio
 *
 * @todo: Called every second, for nothing (no OSD displayed)?
 */
void cOutputDevice::GetOsdSize(int &width, int &height, double &aspectRatio)
{
	if (IsDetached()) { // hardcode to 1920x1080 in detached state
		width = 1920;
		height = 1080;
		aspectRatio = (double)width / (double)height;
		return;
	}

	std::lock_guard<std::mutex> lock(m_sizeMutex);
	width = m_osdWidth;
	height = m_osdHeight;
	aspectRatio = (double)width / (double)height;
}

/**
 * Sets the audio volume on this device (Volume = 0...255).
 *
 * @param volume        device volume
 */
void cOutputDevice::SetVolumeDevice(int volume)
{
	auto attached = LockAttached();
	if (!attached)
		return;

	LOGDEBUG("device: %s: %d", __FUNCTION__, volume);
	m_volume = volume;
	m_pAudio->SetVolume((volume * 1000) / 255);
}

/**
 * Return true if this device can currently start a replay session
 *
 * @return true, if the device isn't detached
 */
bool cOutputDevice::CanReplay(void) const
{
	bool canReplay = !IsDetached();

	LOGDEBUG("device: %s: %d", __FUNCTION__, canReplay);

	return canReplay;
}

/**
 * Sets the device into the given play mode.
 *
 * @param play_mode       new play mode (Audio/Video/External...)
 *
 * @return                false, if the play mode isn't supported
 */
bool cOutputDevice::SetPlayMode(ePlayMode play_mode)
{
	LOGDEBUG("device: %s: %d", __FUNCTION__, play_mode);
	m_pAmbient->SetPaused(false);

	// A new play mode arrived, attach first if we did detach because of an external player
	if (m_externalPlayerActive) {
		TriggerEvent(AttachEvent{});
		m_externalPlayerActive = false;
	}

	auto now = std::chrono::steady_clock::now();
	auto durationSinceChannelSwitchMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - LOGGER->GetChannelSwitchStartTime()).count();

	SetDrain(false);

	switch (play_mode) {
	case pmNone:
		TriggerEvent(StopEvent{});
		break;
	case pmAudioVideo:
	case pmAudioOnly:
	case pmAudioOnlyBlack:
	case pmVideoOnly:
		m_logPlaybackStart = true;
		m_liveTv = Transferring();
		if (auto attached = LockAttached())
			SetDisplayModePlayback(m_liveTv ? DISPLAY_MODE_LIVE : m_mediaplayerActive ? DISPLAY_MODE_MEDIAPLAYER : DISPLAY_MODE_REPLAY);
		LOGDEBUG2(L_AV_SYNC, "TRACE: +%5dms SetPlayMode()", (int)durationSinceChannelSwitchMs);
		TriggerEvent(PlayEvent{});
		break;
	case pmExtern_THIS_SHOULD_BE_AVOIDED:
		// External players like mpv (vdr-plugin-mpv) want to acquire DRM/ALSA
		// so we release it here and set a flag. As soon as the next SetPlayMode arrives
		// we then can attach again before changing to the new playmode.
		TriggerDetachEvent();
		m_externalPlayerActive = true;
		break;
	default:
		LOGERROR("device: %s: playmode not supported %d", __FUNCTION__, play_mode);
		return false;
		break;
	}

	return true;
}

/**
 * Play an audio packet
 *
 * This is the main function, which is called by VDR to play audio data
 *
 * @param data   data of exactly one complete PES packet
 * @param size   size of PES packet
 * @param id     PES packet type
 *
 * @return       number of the played bytes (0: try again later)
 *
 * The caller must ensure, that PlayAudio() is not called in detached state.
 * (CanReplay() and HasDecoder() return false in this state and we are not
 * the primary device.)
 */
int cOutputDevice::PlayAudio(const uchar *data, int size, uchar id)
{
//	LOGDEBUG("device: %s: %p %p %d %d", __FUNCTION__, this, data, size, id);
	if (IsDetached())
		return size;

	// audio, which can't be decoded, is dropped: the playback starts with the video only
	m_receivedAudio = !m_pAudioDecoder->OpenFailed();

	// Special audio-only trickspeed handling:
	// Advance the pts and block the thread depending on the pts difference and trickspeed factor.
	// Don't forward any data to the hardware, because audio is muted anyway.
	bool slowForward = m_pAudio->IsForwardTrickSpeed() && m_pAudio->IsSlowTrickSpeed();
	if (m_playbackMode == AUDIO_ONLY && m_pStateMachine->GetState() == State::TRICK_SPEED && !slowForward) {
		cPesAudio pesPacket((const uint8_t*)data, size);
		if (pesPacket.IsValid() && pesPacket.GetPts() != AV_NOPTS_VALUE)
			m_pAudio->AdvanceTrickSpeedPts(pesPacket.GetPts());

		return size;
	}

	if (m_pAudio->IsBufferFull())
		return 0;

	cPesAudio pesPacket((const uint8_t*)data, size);

	if (!pesPacket.IsValid()) {
		m_audioReassemblyBuffer.Reset();

		return size;
	}

	if (!m_receivedValidAudio) {
		auto now = std::chrono::steady_clock::now();
		auto durationSinceChannelSwitchMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - LOGGER->GetChannelSwitchStartTime()).count();
		LOGDEBUG2(L_AV_SYNC, "TRACE: +%5dms PlayAudio() first valid audio data", (int)durationSinceChannelSwitchMs);

		if (!m_receivedValidVideo)
			LOGGER->SetChannelSwitchDataReceivedTime(now);

		m_receivedValidAudio = true;
	}

	if (Transferring()) { // compensation is only necessary with live streams
		m_pAudio->ClockDriftCompensation();
		m_audioJitterTracker.PacketReceived();
		m_pConfig->StatMaxShortTermAudioJitterMs = m_audioJitterTracker.GetShortTermMaxJitterMs();
		m_pConfig->StatMaxLongTermAudioJitterMs = m_audioJitterTracker.GetLongTermMaxJitterMs();
	}

	if (m_audioChannelID != id) {
		m_audioChannelID = id;
		m_audioReassemblyBuffer.Reset();
		m_pAudioDecoder->Close();
		LOGDEBUG("device: %s: new channel id 0x%02X", __FUNCTION__, m_audioChannelID);
	}

	const uint8_t *payload = pesPacket.GetPayload();
	int payloadSize = pesPacket.GetPayloadSize();
	AVPacket *lpcmPkt = nullptr;

	// DVD audio (e.g. of the dvd plugin) starts with the sub stream header
	if (IsDvdAudioSubStream(id)) {
		if (payloadSize <= DVD_SUBSTREAM_HEADER_SIZE)
			return size;

		payload += DVD_SUBSTREAM_HEADER_SIZE;
		payloadSize -= DVD_SUBSTREAM_HEADER_SIZE;
	}

	// LPCM has no sync words, every packet is decoded (starting with the LPCM header)
	if (IsDvdLpcmSubStream(id)) {
		if (!(lpcmPkt = av_packet_alloc()) || av_new_packet(lpcmPkt, payloadSize) < 0) {
			av_packet_free(&lpcmPkt);
			return size;
		}
		memcpy(lpcmPkt->data, payload, payloadSize);
		lpcmPkt->pts = pesPacket.GetPts();
	} else
		m_audioReassemblyBuffer.Push(payload, payloadSize, pesPacket.GetPts());

	// fire playback start, if all buffers reached the threshold fill levels
	if (CheckPlaybackStartConditions())
		TriggerEvent(BufferingThresholdReachedEvent{});

	// unpause audio, if the fast channel switch mode wants it to be started,
	// the audio buffer reached the threshold and we are in live tv mode
	if (CheckAudioPlaybackStartConditions())
		m_pAudio->SetPaused(false);

	AVPacket *avpkt;
	do {
		AVCodecID codecId;
		if (lpcmPkt) {
			avpkt = lpcmPkt;
			lpcmPkt = nullptr;
			codecId = AV_CODEC_ID_PCM_DVD;
		} else if (IsDvdLpcmSubStream(id) || !(avpkt = m_audioReassemblyBuffer.PopAvPacket())) {
			break;
		} else
			codecId = m_audioReassemblyBuffer.GetCodec();

		// (Re)open the decoder, if the playback has just started or the codec changed.
		// The PES stream id doesn't change between AC-3 and E-AC-3 (both are private stream 1),
		// so the codec has to be compared.
		if (codecId != AV_CODEC_ID_NONE && m_pAudioDecoder->GetCodecId() != codecId) {
			if (m_pAudioDecoder->GetCodecId() != AV_CODEC_ID_NONE)
				LOGINFO("device: %s: audio codec changed from %s to %s", __FUNCTION__,
					avcodec_get_name(m_pAudioDecoder->GetCodecId()), avcodec_get_name(codecId));

			m_pAudioDecoder->Close();
			m_pAudioDecoder->Open(codecId);
		}

		m_pAudioDecoder->Decode(avpkt);
		AVPacket *copy = avpkt;
		av_packet_free(&copy);
	} while (avpkt != nullptr);

	return size;
}

/**
 * Check, if the main video stream has started
 *
 * @return true, if the first decodable video packet was received (the decoder is open)
 */
bool cOutputDevice::VideoStreamStarted(void)
{
	return m_pVideoStream && m_pVideoStream->GetCodecId() != AV_CODEC_ID_NONE;
}

/**
 * Play TS packets
 *
 * A channel switch to a channel of the zapcache plugin starts with its buffered
 * packets since an I-frame (see services/zapcache_service.h). They are played before the
 * first packet of the new channel.
 *
 * @param data        TS packets
 * @param length      length of the data
 * @param videoOnly   play only the video (trick speed)
 *
 * @return            number of the played bytes (see cDevice::PlayTs())
 */
int cOutputDevice::PlayTs(const uchar *data, int length, bool videoOnly)
{
	if (!data)
		m_tsVideoCheck.Reset();

	// the synchronous audio has to fill the buffer up to the playback start threshold
	if (m_zapCache.SpliceArmed && m_zapCache.SpliceArmed() && data && length >= TS_SIZE) {
		if (m_zapCache.Splice(data, GetBufferFillLevelThresholdMs(), PlayBufferedTs, this) >= 0) {
			m_zapCacheSwitch = true;
			// the buffered packets aren't checked, the counters continue with the live packets
			m_tsVideoCheck.Reset();
		}
	}

	if (!data || !DropDamagedVideo()) {
		int played = cDevice::PlayTs(data, length, videoOnly);

		// check only the played packets, the others are passed again
		if (data && played > 0)
			m_tsVideoCheck.Check(data, played, VideoStreamStarted());

		return played;
	}

	// Play packet by packet, so a lost or damaged video packet is assigned to its PES (VDR
	// passes the previous PES on with the next payload start). Only the played packets are
	// checked, the others are passed again.
	int played = 0;
	while (played < length) {
		const uchar *packet = data + played;
		int size = length - played;
		bool synced = size >= TS_SIZE && packet[0] == TS_SYNC_BYTE;

		if (synced) {
			size = TS_SIZE;
			if (m_tsVideoCheck.IsDamaged(packet))
				m_videoDamagePending = true;
		}

		int ret = cDevice::PlayTs(packet, size, videoOnly);
		if (ret <= 0)
			return played ? played : ret;

		if (synced && ret == TS_SIZE)
			m_tsVideoCheck.Check(packet, TS_SIZE, VideoStreamStarted());

		played += ret;
	}

	return played;
}

/**
 * Check, if damaged video is dropped up to the next key frame
 *
 * @return true, if damaged video is dropped (setup or hardware quirk)
 */
bool cOutputDevice::DropDamagedVideo(void)
{
	if (m_pConfig->ConfigDropDamagedVideo == DROP_DAMAGED_VIDEO_AUTO)
		return m_pHardwareDevice && (m_pHardwareDevice->GetQuirks() & QUIRK_DROP_DAMAGED_VIDEO);

	return m_pConfig->ConfigDropDamagedVideo == DROP_DAMAGED_VIDEO_ON;
}

/**
 * Forget lost video data (e.g. at a clear or a channel switch)
 */
void cOutputDevice::ResetVideoDamage(void)
{
	m_videoDamagePending = false;
	m_dropVideo = false;
	m_restartVideoDecoder = false;
}

/**
 * Play a buffered TS packet of the zapcache plugin
 *
 * @param context     the output device
 * @param packet      TS packet
 * @param size        size of the packet
 *
 * @return            number of the played bytes (see cDevice::PlayTs())
 */
int cOutputDevice::PlayBufferedTs(void *context, const uchar *packet, int size)
{
	return static_cast<cOutputDevice *>(context)->cDevice::PlayTs(packet, size);
}

/**
 * Play a video packet of the main videostream
 *
 * This is the main function, which is called by VDR to play video data
 *
 * @param data    A complete PES packet with optionally fragmented payload
 * @param size    the length of the PES packet including header
 *
 * @return        number of the played bytes (0: try again later)
 *
 * This is called directly from VDR
 *
 * The caller must ensure, that PlayVideo() is not called in detached state.
 * (CanReplay() and HasDecoder() return false in this state and we are not
 * the primary device.)
 */
int cOutputDevice::PlayVideo(const uchar *data, int size)
{
//	LOGDEBUG("device: %s: %p %d", __FUNCTION__, data, size);
	if (IsDetached())
		return size;

	// the video can't be decoded (see cVideoStream::DisableVideo())
	if (m_pVideoStream->IsVideoDisabled())
		return size;

	m_receivedVideo = true;

	return PlayVideoInternal(m_pVideoStream, &m_videoReassemblyBuffer, data, size, Transferring(), true);
}

/**
 * Gets the current System Time Counter, which can be used to
 * synchronize audio, video and subtitles.
 *
 * @return the STC in 90 kHz units (AV_NOPTS_VALUE, if it is unknown)
 */
int64_t cOutputDevice::GetSTC(void)
{
	if (IsDetached())
		return AV_NOPTS_VALUE;

	switch (m_playbackMode) {
		case NONE:
			return AV_NOPTS_VALUE;
		case AUDIO_AND_VIDEO:
		case VIDEO_ONLY:
			return m_pRender->GetVideoClock();
		case AUDIO_ONLY:
			bool slowForward = m_pAudio->IsForwardTrickSpeed() && m_pAudio->IsSlowTrickSpeed();
			if (m_pStateMachine->GetState() == State::TRICK_SPEED && !slowForward)
				return m_pAudio->GetTrickSpeedPtsTimebaseUnits();

			return m_pAudio->GetHardwareOutputPtsTimebaseUnits();
	}

	abort();
}

/**
 * Ask the output, if it can scale video
 *
 * @param rect      requested video window rectangle
 * @param alignment requested alignment of the video window (unused)
 *
 * @return          the real rectangle or cRect::Null if invalid
 */
cRect cOutputDevice::CanScaleVideo(const cRect & rect, [[maybe_unused]] int alignment)
{
	if (m_screenWidth == m_osdWidth && m_screenHeight == m_osdHeight)
		return rect;

	double scaleFactor = std::min((double)m_screenWidth / m_osdWidth, (double)m_screenHeight / m_osdHeight);
	int width  = std::lround(scaleFactor * rect.Width());
	int height = std::lround(scaleFactor * rect.Height());
	int x      = std::lround(scaleFactor * rect.X());
	int y      = std::lround(scaleFactor * rect.Y());

	x = std::max(0, x);
	y = std::max(0, y);
	if (x + width > m_screenWidth)
		width = m_screenWidth - x;
	if (y + height > m_screenHeight)
		height = m_screenHeight - y;

	if (width <= 0 || height <= 0)
		return cRect::Null;

	LOGDEBUG2(L_DRM, "device: %s: scale rect %dx%d-%d|%d -> %dx%d-%d|%d", __FUNCTION__,
		rect.Width(), rect.Height(), rect.X(), rect.Y(), width, height, x, y);

	return cRect(x, y, width, height);
}

/**
 * Scale the currently shown video
 *
 * @param rect      video window (OSD relative), cRect::Null for full screen
 */
void cOutputDevice::ScaleVideo(const cRect & rect)
{
	if (IsDetached())
		return;

	LOGDEBUG2(L_OSD, "device: %s: %dx%d%+d%+d",
		__FUNCTION__, rect.Width(), rect.Height(), rect.X(), rect.Y());

	if (m_pRender)
		m_pRender->SetVideoOutputPosition(rect);
}

/**
 * Sets the device into a mode where replay is done slower.
 * Every single frame shall then be displayed the given number of
 * times. Forward is true if replay is done in the normal (forward)
 * direction, false if it is done reverse.
 * The cDvbPlayer uses the following values for the various speeds:
 *                   1x   2x   3x
 * Fast Forward       6    3    1
 * Fast Reverse       6    3    1
 * Slow Forward       8    4    2
 * Slow Reverse      63   48   24
 *
 * @param speed      number of times every frame is displayed (see table)
 * @param forward    true, if the replay is forward
 */
void cOutputDevice::TrickSpeed(int speed, bool forward)
{
	LOGDEBUG("device: %s: %d %s", __FUNCTION__, speed, forward ? "forward" : "backward");
	m_pAmbient->SetPaused(false);

	// This normalizes the VDR frame displaying count into a factor, representing how fast/slow the playback shall be.
	// For example, a factor of 2.0 means twice as fast as normal, a factor of 0.5 means half as fast as normal (slow-mo).
	// This is necessary because VDR sends only I-frames during trickspeed, but the distance between I-frames depends on the encoding parameters.
	// Therefore, we send a normalized factor for the further components, which then calculate the necessary frame displaying count by considering the distance between I-frames.

	double normalizedSpeed = 1;
	static constexpr double MAX_SPEED = 3;

	// these are arbitrary values, which feel just right
	static constexpr double FAST_TRICKSPEED_FACTOR = 5; // the higher the factor, the faster the fast forward/reverse
	static constexpr double SLOW_FORWARD_FACTOR = 2; // the higher the factor, the slower the slow-mo

	// Fastest speed in reverse slow-mo is the original speed. Slower speeds are too slow, because of the already low frame rate.
	static constexpr double SLOW_REVERSE_FACTOR = 1;

	// speed of the trickspeed (VDR's magic frame displaying count)
	switch (speed) {
		case 6:
		case 8:
		case 63:
			normalizedSpeed = 1; // slowest (both, in fast trickspeed and slow-mo)
			break;
		case 3:
		case 4:
		case 48:
			normalizedSpeed = 2;
			break;
		case 1:
		case 2:
		case 24:
			normalizedSpeed = 3; // fastest (both, in fast trickspeed and slow-mo)
			break;
	}

	// figure out if VDR demands slow-mo or fast trickspeed
	double tmp;
	switch (speed) {
		case 8:
		case 4:
		case 2:
		case 63:
		case 48:
		case 24:
			// slow-mo
			tmp = (MAX_SPEED + 1) - normalizedSpeed;

			if (forward)
				tmp *= SLOW_FORWARD_FACTOR;
			else
				tmp *= SLOW_REVERSE_FACTOR;

			normalizedSpeed = 1 / tmp;
		break;
		default:
			// fast trickspeed
			normalizedSpeed *= FAST_TRICKSPEED_FACTOR;
		break;
	}

	TriggerEvent(TrickSpeedEvent{normalizedSpeed, speed != 0, forward});
}

/**
 * Clears all video and audio data from the device.
 *
 * This is called by VDR via DeviceClear() in the Empty() call.
 *
 * Empty() does clear all VDR internal packets.
 */
void cOutputDevice::Clear(void)
{
	LOGDEBUG("device: %s:", __FUNCTION__);
	cDevice::Clear();

	if (IsDetached())
		return;

	m_pRender->Halt();
	m_pVideoStream->Halt();

	SetDrain(false);

	m_pRender->SetDisplayOneFrameThenPause(true);
	m_pVideoStream->CancelFilterThread();

	m_videoReassemblyBuffer.Reset();
	ResetVideoDamage();
	m_pVideoStream->ClearVdrCoreToDecoderQueue();
	m_pRender->ClearDecoderToDisplayQueue();

	if (m_playbackMode == AUDIO_AND_VIDEO || m_playbackMode == VIDEO_ONLY)
		m_pVideoStream->FlushDecoder();

	m_pRender->Reset();

	m_pAudio->SetPaused(true);
	m_pAudio->ResetHwDelayBaseline();
	FlushAudio();

	m_pStateMachine->ChangeState(BUFFERING);

	m_pRender->Resume();
	m_pVideoStream->Resume();
}

/**
 * Sets the device into play mode (after a previous trick mode, or pause)
 *
 * This is called by VDR via DevicePlay() in the Play() and Goto() call
 */
void cOutputDevice::Play(void)
{
	LOGDEBUG("device: %s:", __FUNCTION__);
	cDevice::Play();
	m_pAmbient->SetPaused(false);

	TriggerEvent(PlayEvent{});
}

/**
 * Puts the device into "freeze frame" mode.
 */
void cOutputDevice::Freeze(void)
{
	LOGDEBUG("device: %s:", __FUNCTION__);
	cDevice::Freeze();
	m_pAmbient->SetPaused(true);

	TriggerEvent(PauseEvent{});
}

/**
 * Display the given I-frame as a still picture.
 *
 * @param data       pes or ts data of a frame
 * @param size       length of data area
 */
void cOutputDevice::StillPicture(const uchar *data, int size)
{
	LOGDEBUG("device: %s: %s %p %d", __FUNCTION__, data[0] == 0x47 ? "ts" : "pes", data, size);

	if (data[0] == 0x47) {		// ts sync byte
		cDevice::StillPicture(data, size);
		return;
	}

	TriggerEvent(StillPictureEvent{data, size});
}

/**
 * Return true if the device itself or any of the file handles in
 * poller is ready for further action.
 * If TimeoutMs is not zero, the device will wait up to the given number
 * of milliseconds before returning in case it can't accept any data.
 *
 * @param poller        file handles (unused)
 * @param timeoutMs     timeout in ms to become ready
 *
 * @retval true         if ready
 * @retval false        if busy
 */
bool cOutputDevice::Poll([[maybe_unused]] cPoller & poller, int timeoutMs)
{
//	LOGDEBUG("device: %s: timeout %d", __FUNCTION__, timeoutMs);
	if (IsDetached())
		return true;

	if (!m_pAudio->IsBufferFull() && !m_pVideoStream->IsInputBufferFull())
		return true;

	usleep(timeoutMs * 1000);

	return false;
}

/**
 * Wait up to timeoutMs, until the output buffers are empty
 *
 * This function does not initiate a decoder drain like DrainDevice()
 * so some data may stay unprocessed in the decoder, while the other
 * buffers are already emtpy. Therefore, players should use the
 * DrainDevice() function instead.
 *
 * @param timeoutMs        timeout in ms to become ready
 *
 * @return true, if the buffers are empty, false otherwise
 *
 * @note Flush() is marked DEPRECATED since APIVERSION 14
 */
bool cOutputDevice::Flush(int timeoutMs)
{
	if (IsDetached())
		return true;

//	LOGDEBUG("device: %s: timeout %d ms", __FUNCTION__, timeoutMs);

	const auto buffersEmpty = [&]() {
		return m_playbackMode == AUDIO_ONLY
			? m_pAudio->IsBufferEmpty()
			: m_pVideoStream->BuffersEmpty();
	};

	// the buffered data is played, even if the buffering threshold isn't reached
	m_flushing = true;

	const cTimeMs timeout(timeoutMs);
	while (!buffersEmpty() && !timeout.TimedOut())
		cCondWait::SleepMs(std::min(5, timeoutMs));

	m_flushing = false;

	return buffersEmpty();
}

#if APIVERSNUM >= 30014
/**
 * Force a decoder drain and return true, if all buffers have been played out
 *
 * @return true, if the buffers are empty, false otherwise
 */
bool cOutputDevice::DrainDevice(void)
{
	if (IsDetached())
		return true;

	// enter drain mode once
	if (!m_draining) {
		if (!m_videoReassemblyBuffer.IsEmpty()) {
			// VDR calls DrainDevice() until it returns true, so retry later instead of dropping the last frame
			if (m_pVideoStream->IsInputBufferFull())
				return false;

			m_pVideoStream->PushAvPacket(m_videoReassemblyBuffer.PopAvPacket());
		}

		if (!m_pVideoStream->Drain())
			return false;

		SetDrain(true);
	}

	const auto buffersEmpty = [&]() {
		return m_playbackMode == AUDIO_ONLY
			? m_pAudio->IsBufferEmpty()
			: m_pVideoStream->BuffersEmpty();
	};

	if (!buffersEmpty())
		return false;

	LOGDEBUG("device: %s: drained, buffers are empty", __FUNCTION__);
	SetDrain(false);

	return true;
}
#endif

/*********************************************************************
 * VDR cStatus interface
 ********************************************************************/

/**
 * Monitor a channel switch triggered by VDR (cStatus::ChannelSwitch())
 *
 * Save the timestamp when a channel switch is initiated (channelNum == 0)
 * for later time measurement, and try a failed audio passthrough again.
 *
 * @param device        device, which switches the channel
 * @param channelNum    new channel (0: the switch starts)
 * @param liveView      true, if the switch is for the live view
 */
void cOutputDevice::ChannelSwitch(const cDevice *device, int channelNum, bool liveView)
{
	if (device != cDevice::PrimaryDevice() || !liveView || channelNum != 0)
		return;

	auto now = std::chrono::steady_clock::now();
	LOGGER->SetChannelSwitchStartTime(now);
	LOGDEBUG2(L_AV_SYNC, "TRACE: channel switch");

	// the new channel may start with the buffer of the zapcache plugin
	m_zapCacheSwitch = false;

	// the zoom is chosen for the content
	m_zoomLevel = 0;

	// the receiver may have been switched on meanwhile
	if (auto attached = LockAttached())
		m_pAudioDecoder->RetryPassthrough();
}

/**
 * Monitor a replay start or end
 *
 * Save the timestamp when a replay is started for later time measurement,
 * and try a failed audio passthrough again.
 *
 * @param control           replay control (unused)
 * @param name              name of the replay (unused)
 * @param filenameDevice    file name of the replay (unused)
 * @param on                true, if the replay starts
 */
void cOutputDevice::Replaying([[maybe_unused]]const cControl *control,
                              [[maybe_unused]]const char *name,
                              [[maybe_unused]]const char *filenameDevice,
                              bool on)
{
	if (!on)
		return;

	auto now = std::chrono::steady_clock::now();
	LOGGER->SetChannelSwitchStartTime(now);
	LOGDEBUG2(L_AV_SYNC, "TRACE: replay start");

	// the zoom is chosen for the content
	m_zoomLevel = 0;

	// the receiver may have been switched on meanwhile
	if (auto attached = LockAttached())
		m_pAudioDecoder->RetryPassthrough();
}

/*********************************************************************
 * cOutputDevice public API - playback, display, decoder control
 ********************************************************************/

/**
 * Disables deinterlacer (called from setup menu or conf)
 */
void cOutputDevice::SetDisableDeint(void)
{
	if (auto attached = LockAttached())
		m_pVideoStream->DisableDeint(m_pConfig->ConfigDisableDeint);
}


/**
 * Force the decoder to fallback to software if the hardware decoder fails
 * after the configured amount of packets were sent and no frame was received
 *
 * @param enable    true, if the fallback is enabled
 */
void cOutputDevice::SetDecoderFallbackToSw(bool enable)
{
	auto attached = LockAttached();
	if (!attached)
		return;

	if (enable)
		m_pVideoStream->SetDecoderFallbackToSwNumPkts(m_pConfig->ConfigDecoderFallbackToSwNumPkts);
	else
		m_pVideoStream->SetDecoderFallbackToSwNumPkts(0);
}

/**
 * Set the HDR output mode (::HdrMode)
 *
 * @param mode    HDR output mode
 */
void cOutputDevice::SetHdrMode(int mode)
{
	m_pRender->SetHdrMode(mode);
}

/**
 * Get the zoom-in factor of the active zoom level or of the picture of the mediaplayer
 *
 * @return       zoom-in factor in 1/10 % (0 = no zoom)
 */
int cOutputDevice::GetZoom(void)
{
	if (int zoom = m_pictureZoom)
		return zoom;

	int level = m_zoomLevel;

	if (level < 1 || level > cDeviceConfig::ZOOM_LEVELS)
		return 0;

	return m_pConfig->ConfigZoomLevel[level - 1];
}

/**
 * Select a zoom level
 *
 * The zoom level is reset with every channel switch and replay start.
 *
 * @param level  zoom level (1 - 5) or 0 to disable the zoom
 *
 * @return       false, if the level doesn't exist or is disabled in the setup
 */
bool cOutputDevice::SetZoomLevel(int level)
{
	if (level < 0 || level > cDeviceConfig::ZOOM_LEVELS ||
	    (level > 0 && !m_pConfig->ConfigZoomLevel[level - 1]))
		return false;

	m_zoomLevel = level;
	m_zoomChanged = true;
	LOGDEBUG("device: %s: zoom level %d (+%d.%d%%)", __FUNCTION__, level, GetZoom() / 10, GetZoom() % 10);

	return true;
}

/**
 * Zoom into the picture of the mediaplayer
 *
 * The zoom is shown at once, also with a still picture.
 *
 * @param zoom   zoom-in factor in 1/10 % (0 = no zoom)
 * @param panX   horizontal pan (see ZoomRects())
 * @param panY   vertical pan (see ZoomRects())
 */
void cOutputDevice::SetPictureZoom(int zoom, int panX, int panY)
{
	m_pictureZoom = zoom;
	m_zoomPanX = zoom ? panX : 0;
	m_zoomPanY = zoom ? panY : 0;
	m_zoomChanged = true;
}

/**
 * Select the next zoom level
 *
 * Cycles through the zoom levels, which are enabled in the setup, and
 * disables the zoom after the last one.
 *
 * @return       the new zoom level (0 = off)
 */
int cOutputDevice::NextZoomLevel(void)
{
	int level = m_zoomLevel + 1;

	while (level <= cDeviceConfig::ZOOM_LEVELS && !m_pConfig->ConfigZoomLevel[level - 1])
		level++;

	if (level > cDeviceConfig::ZOOM_LEVELS)
		level = 0;

	SetZoomLevel(level);

	return level;
}

/**
 * Describe a zoom level for the user
 *
 * @param level  zoom level (1 - 5) or 0 for no zoom
 *
 * @return       e.g. "Zoom 1 (+34.4%)" or "Zoom off"
 */
cString cOutputDevice::ZoomLevelString(int level)
{
	int zoom = level > 0 && level <= cDeviceConfig::ZOOM_LEVELS ? m_pConfig->ConfigZoomLevel[level - 1] : 0;

	if (!zoom)
		return tr("Zoom off");

	return cString::sprintf(tr("Zoom %d (+%d.%d%%)"), level, zoom / 10, zoom % 10);
}

/**
 * Find a display mode of a size with the refresh rate of a video
 *
 * An exact rate comes first, else a rate, which differs by less than 0.5% (e.g. 24 Hz
 * for 23.976 fps or 60 Hz for 59.94 fps): the cadence repeats a frame now and then
 * (see cVideoRender::FrameRefreshes()).
 *
 * @param modes      the modes of the display
 * @param width      width of the mode
 * @param height     height of the mode
 * @param video      the mode of the video (rate, interlaced)
 * @param[out] found the found mode
 * @return           true, if a mode was found
 */
static bool NearMode(const std::vector<sDrmMode> &modes, int width, int height, const sDrmMode &video, sDrmMode &found)
{
	double bestDiff = 0.005;
	bool ok = false;

	for (const sDrmMode &mode : modes) {
		if (mode.width != width || mode.height != height || mode.interlaced != video.interlaced || video.refreshRateHz <= 0)
			continue;
		double diff = std::abs(mode.refreshRateHz - video.refreshRateHz) / video.refreshRateHz;
		if (diff < bestDiff) {
			bestDiff = diff;
			found = mode;
			ok = true;
		}
	}

	return ok;
}

/**
 * Trigger a display mode change event if the mode changed
 *
 * @param idx     setup menu array index of the mode
 */
void cOutputDevice::SetDisplayMode(int idx)
{
	sDrmMode *mode = &m_pConfig->AutoDetectedDrmMode;
	sDrmMode rateMode;

	if (idx == CONFIG_DISPLAY_MODE_FOLLOW_VIDEO ||
	    idx == CONFIG_DISPLAY_MODE_FOLLOW_VIDEO_INTERLACED ||
	    idx == CONFIG_DISPLAY_MODE_INTERLACED_ONLY) {
		mode = &m_pConfig->CurrentVideoDrmMode;
		// without a mode of its size and rate, a video gets a near rate (e.g. 24 Hz for 23.976 fps),
		// a progressive one also with the default size (e.g. 1920x816)
		if (mode->width && !m_pRender->CanHandleMode(mode)) {
			if (NearMode(m_pConfig->CollectedDrmModes, mode->width, mode->height, *mode, rateMode) ||
			    (!mode->interlaced && NearMode(m_pConfig->CollectedDrmModes, m_pConfig->AutoDetectedDrmMode.width,
			                                   m_pConfig->AutoDetectedDrmMode.height, *mode, rateMode)))
				mode = &rateMode;
		}
		// the interlaced only mode follows an interlaced video, which is output interlaced
		if (!mode->width || !m_pRender->CanHandleMode(mode) || (idx == CONFIG_DISPLAY_MODE_INTERLACED_ONLY && !mode->interlaced))
			mode = &m_pConfig->AutoDetectedDrmMode;
	} else if (idx >= CONFIG_DISPLAY_MODE_MANUAL) {
		size_t modeIdx = idx - CONFIG_DISPLAY_MODE_MANUAL;
		if (modeIdx >= m_pConfig->CollectedDrmModes.size()) {
			LOGERROR("device: %s: invalid display mode index %d", __FUNCTION__, idx);
			return;
		}
		mode = &m_pConfig->CollectedDrmModes[modeIdx];
	}

	// Check, if the requested mode differs from the current one at all
	if (!m_pConfig->CompareCurrentMode(mode)) {
		LOGDEBUG("Add display mode change event to %s mode %dx%d@%.2f%s",
			 idx == CONFIG_DISPLAY_MODE_DEFAULT ? "default" :
			(idx == CONFIG_DISPLAY_MODE_FOLLOW_VIDEO ? "follow video" :
			(idx == CONFIG_DISPLAY_MODE_FOLLOW_VIDEO_INTERLACED ? "follow video interlaced" :
			(idx == CONFIG_DISPLAY_MODE_INTERLACED_ONLY ? "follow interlaced video" :
			 "fixed"))),
			mode->width, mode->height, mode->refreshRateHz, mode->interlaced ? "i" : "");
		m_pEventHandler->AddEvent(DisplayChangeEvent{*mode});
	}
}

/**
 * Select the display mode of the playback, which starts
 *
 * A mode, which follows the video, is set with the first frame of the new stream
 * (see cVideoStream), the other ones are set at once.
 *
 * @param playback    the playback (enum DisplayModePlayback)
 */
void cOutputDevice::SetDisplayModePlayback(int playback)
{
	int oldMode = m_pConfig->GetDisplayMode();

	m_pConfig->DisplayModePlayback = playback;
	int mode = m_pConfig->GetDisplayMode();
	if (mode == oldMode)
		return;

	LOGDEBUG("device: %s: playback %d uses display mode %d", __FUNCTION__, playback, mode);

	// the next video stream sets the mode, which follows the video
	m_pConfig->CurrentVideoDrmMode = {};
	if (mode != CONFIG_DISPLAY_MODE_FOLLOW_VIDEO && mode != CONFIG_DISPLAY_MODE_FOLLOW_VIDEO_INTERLACED &&
	    mode != CONFIG_DISPLAY_MODE_INTERLACED_ONLY)
		SetDisplayMode(mode);
}

/**
 * Check, if video arrived during an audio only playback
 *
 * Then a resync is needed to start the video playback.
 *
 * @return true, if a resync is needed
 */
bool cOutputDevice::VideoArrivedInAudioOnlyPlayback(void)
{
	return m_pStateMachine->GetState() == PLAY && m_playbackMode == AUDIO_ONLY && m_receivedVideo && !m_pVideoStream->IsVideoDisabled();
}

/**
 * Check, if audio arrived during a video only playback
 *
 * The audio stays paused in a video only playback, so it would only fill the
 * buffer, until no more data is accepted. This happens, if the video reaches its
 * threshold, before the first audio arrives (e.g. at a channel switch, the audio
 * may arrive only a few milliseconds later). Then a resync is needed to start the
 * audio playback.
 *
 * @return true, if a resync is needed
 */
bool cOutputDevice::AudioArrivedInVideoOnlyPlayback(void)
{
	return m_pStateMachine->GetState() == PLAY && m_playbackMode == VIDEO_ONLY && m_receivedAudio;
}

/**
 * Check, if the video can't be decoded anymore during a playback with video
 *
 * The video stream drops the video then (see cVideoStream::DisableVideo()), so a
 * resync is needed to continue with audio only.
 *
 * @return true, if a resync is needed
 */
bool cOutputDevice::VideoDisabledInPlayback(void)
{
	return m_pStateMachine->GetState() == PLAY && m_playbackMode != AUDIO_ONLY && m_pVideoStream->IsVideoDisabled();
}

/**
 * Check, if all conditions are met to start the playback
 *
 * During the BUFFERING state, this method determines when sufficient audio/video data
 * has been buffered to start playback.
 *
 * ThresholdReached (Sync-Ability) is signalled
 *   1) in audio only mode:
 *      -> PlayAudio() was called
 *      -> audio input has a valid pts
 *      -> enough audio data is buffered
 *   2) in video only mode:
 *      -> PlayVideo() was called
 *      -> video input has a valid pts
 *      -> enough video data is buffered (which implies "a video frame reached the renderer")
 *   3) in audio/video mode:
 *      -> audio input has a valid pts
 *      -> video input has a valid pts
 *      -> video and audio has enough data buffered (calculated from the first output pts to play)
 *      -> the render output buffer queue is completely filled once (which implies "a video frame reached the renderer")
 *   4) if CHANNEL_SWITCH_FAST_AUDIO mode is selected:
 *      -> if audio playback has already started, the audio pts must have reached the video pts
 *   5) if a player waits for empty buffers (DrainDevice() or Flush()):
 *      -> a video frame reached the renderer or only audio was received
 *
 * @note In order to signal ThresholdReached, both (audio and video) need to have a valid pts in audio + video mode!
 */
bool cOutputDevice::CheckPlaybackStartConditions()
{
	if (m_pStateMachine->GetState() != BUFFERING)
		return false;

	bool audioHasInputPts = m_pAudio->HasInputPts();
	// video, which can't be decoded, is dropped (see cVideoStream::DisableVideo())
	bool videoHasInputPts = m_pVideoStream->HasInputPts() && !m_pVideoStream->IsVideoDisabled();
	bool videoHasOutputPts = m_pRender->GetOutputPtsMs() != AV_NOPTS_VALUE;

	// A player waits for empty buffers (e.g. the dvd plugin before a still picture or the mediaplayer
	// at the end of a file), so the buffering threshold may never be reached. Play, what was buffered.
	if ((m_draining || m_flushing) && ((videoHasInputPts && videoHasOutputPts) || (audioHasInputPts && !videoHasInputPts))) {
		LOGDEBUG("device: %s: start the playback, because a player waits for empty buffers", __FUNCTION__);
		return true;
	}

	// Assume audio only or video only if no PES fragment from the other stream has been received, while the buffering threshold of the other stream is reached.
	// Check for buffer fill level only if at least one PES packet was reassembled and pushed to the respective decoder.
	bool audioOnly = audioHasInputPts && !videoHasInputPts && m_receivedAudio && (!m_receivedVideo || m_pVideoStream->IsVideoDisabled());
	bool videoOnly = !audioHasInputPts && videoHasInputPts && !m_receivedAudio && m_receivedVideo;

	const int64_t bufferFillLevelThresholdMs = GetBufferFillLevelThresholdMs();

	if (audioOnly && PtsDiffMs(m_pAudio->GetInputPtsMs(), m_pAudio->GetOutputPtsMs()) > bufferFillLevelThresholdMs) {
		LOGDEBUG("device: %s: Detected audio only", __FUNCTION__);
		return true;
	}

	if (videoOnly && videoHasOutputPts && PtsDiffMs(m_pVideoStream->GetInputPtsMs(), m_pRender->GetOutputPtsMs()) > bufferFillLevelThresholdMs) {
		LOGDEBUG("device: %s: Detected video only", __FUNCTION__);
		return true;
	}

	// In audio/video mode we need valid PTS values for both streams and a video frame must have reached the output buffer.
	if (!audioHasInputPts || !videoHasInputPts || !videoHasOutputPts)
		return false;

	const int64_t syncedAudioBufferFillLevelMs = PtsDiffMs(m_pAudio->GetInputPtsMs(), GetFirstAudioPtsMsToPlay());
	const int64_t syncedVideoBufferFillLevelMs = PtsDiffMs(m_pVideoStream->GetInputPtsMs(), GetFirstVideoPtsMsToPlay());
	const bool renderBufferIsFilled = m_pRender->IsOutputBufferFull();

	bool videoBufferReachedThreshold = syncedVideoBufferFillLevelMs > bufferFillLevelThresholdMs;
	bool audioBufferReachedThreshold = syncedAudioBufferFillLevelMs > bufferFillLevelThresholdMs;

	const bool videoIsReady = renderBufferIsFilled && videoBufferReachedThreshold;
	const bool audioIsReady = audioBufferReachedThreshold || !m_pAudio->IsPaused();

	// used for diagnostics:
	// both audio and video have reached their buffering thresholds, but playback may
	// still be waiting for audio/video sync
	const bool allBuffersReachedThreshold = videoIsReady && audioBufferReachedThreshold;

	// in CHANNEL_SWITCH_FAST_AUDIO mode audio was started already,
	// do not start video until audio has caught up with the video pts
	const int64_t audioBehindVideoMs = PtsDiffMs(m_pRender->GetOutputPtsMs(), m_pAudio->GetOutputPtsMs()) - GetVideoAudioDelayMs();
	bool videoPlaybackMayStart = !FastChannelSwitchAudioInTransferMode() || audioBehindVideoMs <= m_pRender->GetAudioBehindVideoStartThresholdMs();

	if (videoIsReady && audioIsReady && videoPlaybackMayStart) {
		auto now = std::chrono::steady_clock::now();
		auto durationSinceChannelSwitchMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - LOGGER->GetChannelSwitchStartTime()).count();
		int64_t audiblePtsMs = GetAudibleAudioPtsMs();
		LOGDEBUG2(L_AV_SYNC, "TRACE: +%5dms firing BufferingThresholdReached - PTS: %s (a), %s (v) -> diff %" PRId64 "ms - buffer fill levels: %" PRId64 "ms (a) %" PRId64 "ms (v) render queue %d",
			(int)durationSinceChannelSwitchMs,
			Timestamp2StringMs(audiblePtsMs),
			Timestamp2StringMs(m_pRender->GetOutputPtsMs()),
			PtsDiffMs(m_pRender->GetOutputPtsMs(), audiblePtsMs) - GetVideoAudioDelayMs(),
			syncedAudioBufferFillLevelMs,
			syncedVideoBufferFillLevelMs,
			m_pRender->GetFramesFilled());

		return true;
	}

	if (allBuffersReachedThreshold && m_logPlaybackStart) {
		auto now = std::chrono::steady_clock::now();
		auto durationSinceChannelSwitchMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - LOGGER->GetChannelSwitchStartTime()).count();
		int64_t audiblePtsMs = GetAudibleAudioPtsMs();
		LOGDEBUG2(L_AV_SYNC, "TRACE: +%5dms BufferingThresholdReached, video waits for audio - PTS: %s (a), %s (v) -> diff %" PRId64 "ms - buffer fill levels: %" PRId64 "ms (a) %" PRId64 "ms (v) render queue %d",
			(int)durationSinceChannelSwitchMs,
			Timestamp2StringMs(audiblePtsMs),
			Timestamp2StringMs(m_pRender->GetOutputPtsMs()),
			PtsDiffMs(m_pRender->GetOutputPtsMs(), audiblePtsMs) - GetVideoAudioDelayMs(),
			syncedAudioBufferFillLevelMs,
			syncedVideoBufferFillLevelMs,
			m_pRender->GetFramesFilled());
		m_logPlaybackStart = false;
	}

	return false;
}

/**
 * Get the pts of the audio, which is heard (for the log)
 *
 * The output pts of the audio stream is the pts of the audio, which is passed
 * to ALSA next. While the audio plays, the audio in the hardware buffer isn't
 * heard yet, so this pts is ahead of the heard audio by the hardware delay
 * (e.g. about 70ms right after the start of the audio).
 *
 * @return  the pts of the heard audio in ms (the output pts, while the audio is paused)
 */
int64_t cOutputDevice::GetAudibleAudioPtsMs(void)
{
	if (!m_pAudio->IsPaused()) {
		int64_t ptsMs = m_pAudio->GetHardwareOutputPtsMs();
		if (ptsMs != AV_NOPTS_VALUE)
			return ptsMs;
	}

	return m_pAudio->GetOutputPtsMs();
}

/**
 * Check, if the audio playback starts without respect to the a/v sync
 *
 * This is true
 * - if we are in live tv mode
 * - if channel switch mode is CHANNEL_SWITCH_FAST_AUDIO
 * - if audio wasn't started already
 * - audio buffer is filled enough to start audio playback
 * - if the device already received video data
 *
 * @note Used for fast channel switch
 */
bool cOutputDevice::CheckAudioPlaybackStartConditions()
{
	if (m_pStateMachine->GetState() != BUFFERING)
		return false;

	if (!FastChannelSwitchAudioInTransferMode())
		return false;

	if (!m_pAudio->IsPaused())
		return false;

	bool audioHasInputPts = m_pAudio->HasInputPts();
	bool videoHasInputPts = m_pVideoStream->HasInputPts();
	bool videoHasOutputPts = m_pRender->GetVideoClock() != AV_NOPTS_VALUE;

	// only start audio playback if the device also received and presented video already
	// -> video is always first
	if (!audioHasInputPts || !videoHasInputPts || !videoHasOutputPts)
		return false;

	int64_t audioBufferFillLevelMs = PtsDiffMs(m_pAudio->GetInputPtsMs(), m_pAudio->GetOutputPtsMs());

	// the needed audio threshold fill level wasn't reached yet
	if (audioBufferFillLevelMs < GetBufferFillLevelThresholdMs())
		return false;

	// drop audio data here, if the buffer fill level exceeds the threshold
	// - otherwise a later playback start is unneccessarily delayed when all buffers
	// reached their threshold but the rest of the audio data has still to be played out ...
	// Don't drop the audio of the presented picture and the following ones: a channel switch,
	// which starts with buffered packets (zap cache), buffers more audio than the threshold,
	// the audio would be ahead of the video and the video had to drop frames to catch up.
	int64_t bufferSurplus = audioBufferFillLevelMs - GetBufferFillLevelThresholdMs();
	int64_t videoAheadMs = PtsDiffMs(m_pRender->GetOutputPtsMs() - GetVideoAudioDelayMs(), m_pAudio->GetOutputPtsMs());
	int64_t dropPtsMs = m_pAudio->GetOutputPtsMs() + std::min(bufferSurplus, videoAheadMs);
	m_pAudio->DropSamplesOlderThanPtsMs(dropPtsMs);

	// get new buffer filllevel for correct log message, because frames have been dropped in the meantime
	int64_t newAudioBufferFillLevelMs = PtsDiffMs(m_pAudio->GetInputPtsMs(), m_pAudio->GetOutputPtsMs());

	const int64_t audioBehindVideoMs = PtsDiffMs(m_pRender->GetOutputPtsMs(), m_pAudio->GetOutputPtsMs()) - GetVideoAudioDelayMs();

	auto now = std::chrono::steady_clock::now();
	auto durationSinceChannelSwitchMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - LOGGER->GetChannelSwitchStartTime()).count();
	LOGDEBUG2(L_AV_SYNC, "TRACE: +%5dms firing AudioBufferingThresholdReached, threshold %dms - PTS: %s (a), %s (v) -> diff %" PRId64 "ms - audio buffer: %" PRId64 "ms -> %" PRId64 "ms",
		(int)durationSinceChannelSwitchMs,
		GetBufferFillLevelThresholdMs(),
		Timestamp2StringMs(m_pAudio->GetOutputPtsMs()),
		Timestamp2StringMs(m_pRender->GetOutputPtsMs()),
		audioBehindVideoMs,
		audioBufferFillLevelMs,
		newAudioBufferFillLevelMs);

	return true;
}

/*********************************************************************
 * cOutputDevice public API - osd control
 ********************************************************************/

#ifdef USE_GLES
/**
 * Get the maximum size of the GPU image cache in MB
 */
int cOutputDevice::MaxSizeGPUImageCache(void)
{
	return m_pConfig->ConfigMaxSizeGPUImageCache;
};

/**
 * Check, if the OpenGL/ES OSD is disabled in the setup
 */
int cOutputDevice::OglOsdIsDisabled(void)
{
	return m_pConfig->ConfigDisableOglOsd;
};

/**
 * Disables OpenGL/ES Osd (called from setup menu or conf)
 */
void cOutputDevice::SetDisableOglOsd(void)
{
	m_pConfig->ConfigDisableOglOsd = 1;
	if (auto attached = LockAttached())
		m_pRender->DisableOglOsd();
}

/**
 * Enables OpenGL/ES Osd
 */
void cOutputDevice::SetEnableOglOsd(void)
{
	m_pConfig->ConfigDisableOglOsd = 0;
	if (auto attached = LockAttached())
		m_pRender->EnableOglOsd();
}
#endif

/**
 * Close the OSD
 *
 * @note Don't rename this function to OsdClear(), because this
 * would be the implementation of cStatus::OsdClear()!
 */
void cOutputDevice::OsdClose(void)
{
	// a detach can't delete the renderer meanwhile
	auto lock = m_pStateMachine->Lock();
	if (m_pStateMachine->GetState() == State::DETACHED)
		return;

	m_pRender->OsdClear();
}

/**
 * Draw an OSD pixmap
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
void cOutputDevice::OsdDraw(int xi, int yi, int width, int height, int pitch,
	const uint8_t * argb, int x, int y)
{
	// a detach can't delete the renderer meanwhile
	auto lock = m_pStateMachine->Lock();
	if (m_pStateMachine->GetState() == State::DETACHED)
		return;

	m_pRender->OsdDraw(xi, yi, width, height, pitch, argb, x, y);
}

/**
 * Set the OSD size
 *
 * @param width           osd width
 * @param height          osd height
 */
void cOutputDevice::SetOsdSize(int width, int height)
{
	std::lock_guard<std::mutex> lock(m_sizeMutex);
	// not the first size at the start, VDR gets it anyway
	if (m_osdWidth && (width != m_osdWidth || height != m_osdHeight))
		m_osdSizeChanged = true;
	m_osdWidth = width;
	m_osdHeight = height;
}

/**
 * Set the screen size
 *
 * @param width           screen width
 * @param height          screen height
 */
void cOutputDevice::SetScreenSize(int width, int height)
{
	std::lock_guard<std::mutex> lock(m_sizeMutex);
	m_screenWidth = width;
	m_screenHeight = height;
}

/*********************************************************************
 * cOutputDevice public API - audio control
 ********************************************************************/

/**
 * Get the passthrough setting for the audio stream
 *
 * @return     CODEC_* bit mask of the setup, CODEC_PASSTHROUGH_AUTO for the
 *             automatic passthrough or 0, if the passthrough is switched off
 */
int cOutputDevice::GetPassthroughSetting(void)
{
	if (!m_passthroughOn)
		return 0;

	return m_pConfig->ConfigAudioPassthroughAuto ? static_cast<int>(CODEC_PASSTHROUGH_AUTO) : m_pConfig->ConfigAudioPassthroughMask;
}

/**
 * Switch the audio passthrough on or off
 *
 * Switched on, the passthrough mode of the setup (manual or automatic) is used.
 * This is also used for the passthrough toggle, which isn't stored, so the setup
 * value stays the default at startup.
 *
 * @param on           true to switch the passthrough on
 */
void cOutputDevice::SetPassthroughOn(bool on)
{
	m_passthroughOn = on;
	LOGDEBUG("device: %s: passthrough %s", __FUNCTION__, on ? "on" : "off");

	// in detached state the setting is applied with the attach
	auto attached = LockAttached();
	if (!attached)
		return;

	m_pAudio->SetPassthroughMask(GetPassthroughSetting());
	m_pAudioDecoder->UpdatePassthroughMask();
}

/**
 * Describe the passthrough state for the user
 *
 * @return     e.g. "Passthrough: automatic" or "Passthrough: off"
 */
cString cOutputDevice::PassthroughString(void)
{
	if (!m_passthroughOn)
		return tr("Passthrough: off");

	return m_pConfig->ConfigAudioPassthroughAuto ? tr("Passthrough: automatic") : tr("Passthrough: manual");
}

/**
 * Reset the channel ID (restarts audio)
 */
void cOutputDevice::ResetChannelId(void)
{
	LOGDEBUG("%s:", __FUNCTION__);
	m_audioChannelID = -1;
}

/*********************************************************************
 * cOutputDevice public API - logging, statistics
 ********************************************************************/

/**
 * Get statistics from the renderer
 *
 * @param[out] duped     duped frames
 * @param[out] dropped   dropped frames
 * @param[out] counter   number of total rendered frames
 */
void cOutputDevice::GetStats(int *duped, int *dropped, int *counter)
{
	*duped = 0;
	*dropped = 0;
	*counter = 0;
	if (auto attached = LockAttached())
		m_pRender->GetStats(duped, dropped, counter);
}

/**
 * Get the a/v offset, which the a/v sync checked last
 *
 * The sync compares the pts of the next frame with the heard audio, right
 * before the frame is shown, and corrects an offset of more than
 * AV_SYNC_THRESHOLD_AUDIO_BEHIND_VIDEO_MS / AV_SYNC_THRESHOLD_AUDIO_AHEAD_VIDEO_MS
 * by dropping or repeating frames. The configured delay is subtracted, so the
 * offset is 0, if the video and the audio play as configured.
 *
 * @param[out] offsetMs  video pts - audio pts - delay in ms (positive: the video is ahead)
 *
 * @return false, if there is no checked offset (e.g. no video or audio yet)
 */
bool cOutputDevice::GetAvOffsetMs(int &offsetMs)
{
	auto attached = LockAttached();
	if (!attached)
		return false;

	int64_t syncOffsetMs = m_pRender->GetSyncOffsetMs();
	if (syncOffsetMs == AV_NOPTS_VALUE)
		return false;

	offsetMs = static_cast<int>(syncOffsetMs);
	return true;
}

/**
 * Get the name of the audio device (for the statistics)
 *
 * @return the name, "-" if detached
 */
std::string cOutputDevice::GetAudioDeviceName(void)
{
	auto attached = LockAttached();
	if (!attached)
		return "-";

	return m_pAudio->GetDeviceName();
}

/**
 * Get the fill level of the audio buffer (for the statistics)
 *
 * @param[out] bufferMs    the used audio buffer in ms
 * @return false, if detached
 */
bool cOutputDevice::GetAudioBufferMs(int &bufferMs)
{
	auto attached = LockAttached();
	if (!attached)
		return false;

	bufferMs = m_pAudio->GetUsedRingbufferMs();
	return true;
}

/**
 * Get the passthrough codecs of the sink's ELD (for the statistics)
 *
 * @return the mask, -1 if unknown or detached
 */
int cOutputDevice::GetEldPassthroughMask(void)
{
	auto attached = LockAttached();
	if (!attached)
		return -1;

	return m_pAudio->GetEldPassthroughMask();
}

/*********************************************************************
 * cOutputDevice public API - mediaplayer
 ********************************************************************/

/**
 * Open an audio codec
 *
 * @param codecId       audio codec id
 * @param par           audio codec parameters
 * @param timebase      timebase
 *
 * @retval false        the codec can't be decoded
 */
bool cOutputDevice::SetAudioCodec(enum AVCodecID codecId, AVCodecParameters * par, AVRational timebase)
{
	return m_pAudioDecoder->Open(codecId, par, timebase);
}

/**
 * Open a video codec
 *
 * @param codecId       video codec id
 * @param par           video codec parameters
 * @param timebase      timebase
 */
void cOutputDevice::SetVideoCodec(enum AVCodecID codecId, AVCodecParameters * par, AVRational timebase)
{
	m_pVideoStream->Open(codecId, par, timebase);
}

/**
 * Set the streams of the media file, which is played next
 *
 * The mediaplayer knows from the file, if it contains audio and video,
 * so the device doesn't need to detect an audio-only or video-only playback
 * from the received data.
 *
 * @param audio      true, if the file has an audio stream
 * @param video      true, if the file has a video stream
 */
void cOutputDevice::SetMediaStreams(bool audio, bool video)
{
	m_receivedAudio = audio;
	m_receivedVideo = video;
}

/**
 * Rotate the next video frames with the gpu (e.g. a video of a mobile phone)
 *
 * Without OpenGL/ES (see USE_GLES), the video isn't rotated.
 *
 * @param degrees    clockwise rotation: 0, 90, 180 or 270
 */
void cOutputDevice::SetVideoRotation(int degrees)
{
#ifdef USE_GLES
	auto attached = LockAttached();
	if (attached && m_pGpuRotation)
		m_pGpuRotation->SetRotation(degrees);
#else
	(void)degrees;
#endif
}

/**
 * Rotate the pictures of the mediaplayer, which are shown next
 *
 * @param degrees    clockwise rotation: 0, 90, 180 or 270
 */
void cOutputDevice::SetPictureRotation(int degrees)
{
	m_pVideoStream->SetPictureRotation(degrees);
}

/**
 * Show black instead of the last picture of the mediaplayer (e.g. for a music file without cover)
 */
void cOutputDevice::ShowBlackVideo(void)
{
	m_pRender->RequestBlackFrame();
}

/**
 * Play an audio packet
 *
 * @param pkt        AVPacket to play
 *
 * @retval 0         packet could not be played, the audio buffer is full
 * @retval 1         packet was sent to be decoded
 */
int cOutputDevice::PlayAudioPkts(AVPacket * pkt)
{
	if (m_pAudio->LazyInit())
		LOGFATAL("%s: audio init failed, abort!", __FUNCTION__);

	// audio-only trickspeed, see PlayAudio()
	bool slowForward = m_pAudio->IsForwardTrickSpeed() && m_pAudio->IsSlowTrickSpeed();
	if (m_playbackMode == AUDIO_ONLY && m_pStateMachine->GetState() == State::TRICK_SPEED && !slowForward) {
		if (pkt->pts != AV_NOPTS_VALUE)
			m_pAudio->AdvanceTrickSpeedPts(pkt->pts);

		return 1;
	}

	if (m_pAudio->IsBufferFull())
		return 0;

	m_pAudioDecoder->Decode(pkt);
	return 1;
}

/**
 * Play a video packet
 *
 * @param pkt        AVPacket to play
 *
 * @retval 0         packet could not be played, the video packet queue is full
 * @retval 1         packet was queued to be decoded
 */
int cOutputDevice::PlayVideoPkts(AVPacket * pkt)
{
	if (m_pAudio->LazyInit())
		LOGFATAL("%s: audio init failed, abort!", __FUNCTION__);

	if (m_pVideoStream->GetAvPacketsFilled() >= (size_t)m_pVideoStream->GetVideoPacketMax() - 10)
		return 0;

	m_pVideoStream->PushAvPacket(pkt);

	return 1;
}

/**
 * Display a video packet as a still picture
 *
 * The mediaplayer equivalent to StillPicture(). The device must have been
 * cleared before, the packet must contain an I-frame.
 *
 * @param pkt        AVPacket to display, the device takes the ownership
 */
void cOutputDevice::StillPicturePkt(AVPacket * pkt)
{
	if (IsDetached()) {
		av_packet_free(&pkt);
		return;
	}

	TriggerEvent(StillPictureEvent{nullptr, 0, pkt});
}

/*********************************************************************
 * cOutputDevice public API - detach/ attach
 ********************************************************************/

/**
 * Detach the device
 *
 * Clears audio and video, stops all threads and releases drm/alsa.
 * A detached state can only be exited (restarted) with an AttachEvent.
 */
void cOutputDevice::Detach(void)
{
	if (cDevice::Replaying()) {
		LOGDEBUG("device: %s: Device is replaying, stop replay first", __FUNCTION__);
		StopReplay();
	}

	// IsPrimaryDevice(false) is not available before VDR 2.6.0
	if (this == cDevice::PrimaryDevice()) {
		m_needsMakePrimary = true;
		MakePrimaryDevice(false);
	}

	TriggerDetachEvent();
}

/**
 * Attach the device again
 *
 * Kind of a plugin restart. Inits and starts all necessary resources.
 * Only valid after a detach.
 */
void cOutputDevice::Attach(void)
{
	m_forceDetached = false;

	if (m_needsMakePrimary) {
		MakePrimaryDevice(true);
		m_needsMakePrimary = false;
	}

	TriggerEvent(AttachEvent{});
}

/**
 * Check, if the device is detached
 */
bool cOutputDevice::IsDetached(void) const
{
	auto lock = m_pStateMachine->Lock();

	return m_pStateMachine->GetState() == State::DETACHED;
}

/**
 * Lock the state machine, if the device is attached
 *
 * A detach can't delete the output objects, while the lock is held. Not for
 * the state machine and the threads, which it halts (decoder, render), and
 * not around IsDetached().
 *
 * @return the lock (it owns nothing, if the device is detached)
 */
std::unique_lock<std::mutex> cOutputDevice::LockAttached(void) const
{
	auto lock = m_pStateMachine->Lock();
	if (m_pStateMachine->GetState() == State::DETACHED)
		lock.unlock();

	return lock;
}

/*********************************************************************
 * cOutputDevice private functions
 ********************************************************************/

/**
 * Print the start code, stream id, length, first three bytes (start code) of the payload, and the following 16 bytes of the codec payload.
 *
 * @param payload     pointer to the PES packet (at least 28 bytes)
 *
 * @ingroup device
 */
static void PrintStreamData(const uchar *payload)
{
	LOGDEBUG2(L_CODEC, "Stream: %02X%02X%02X | %02X | %02X%02X | %02X%02X%02X | %02X%02X%02X%02X %02X%02X%02X%02X %02X%02X%02X%02X %02X%02X%02X%02X",
		payload[0],
		payload[1],
		payload[2],
		payload[3],
		payload[4],
		payload[5],
		payload[6],
		payload[7],
		payload[8],
		payload[9],
		payload[10],
		payload[11],
		payload[12],
		payload[13],
		payload[14],
		payload[15],
		payload[16],
		payload[17],
		payload[18],
		payload[19],
		payload[20],
		payload[21],
		payload[22],
		payload[23],
		payload[24]
	);
}

/**
 * Play a video packet
 *
 * @param stream          video stream to play to
 * @param buffer          reassembly buffer for this stream
 * @param data            A complete PES packet with optionally fragmented payload
 * @param size            the length of the PES packet including header
 * @param trackJitter     whether to track jitter for this packet
 * @param mainStream      this is a packet of the main stream
 *
 * @return                number of the played bytes (0: the input buffer of the stream is full, try again later)
 */
int cOutputDevice::PlayVideoInternal(cVideoStream *stream, cReassemblyBufferVideo *buffer, const uchar *data, int size, bool trackJitter, bool mainStream)
{
	// LOGDEBUG("device: %s: %p %d %s", __FUNCTION__, data, size, mainStream ? "video" : "pip");

	if (stream->IsInputBufferFull())
		return 0;

	cPesVideo pesPacket((const uint8_t*)data, size);

	// the PES lost TS packets (see PlayTs())
	bool damaged = mainStream && m_videoDamagePending.exchange(false);

	if (!pesPacket.IsValid()) {
		buffer->Reset();

		return size;
	}

	if (mainStream) {
		if (!m_receivedValidVideo) {
			auto now = std::chrono::steady_clock::now();
			auto durationSinceChannelSwitchMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - LOGGER->GetChannelSwitchStartTime()).count();
			LOGDEBUG2(L_AV_SYNC, "TRACE: +%5dms PlayVideo() first valid video data", (int)durationSinceChannelSwitchMs);

			if (!m_receivedValidAudio)
				LOGGER->SetChannelSwitchDataReceivedTime(now);

			m_receivedValidVideo = true;
		}
	}

	if (trackJitter) {
		m_videoJitterTracker.PacketReceived();
		m_pConfig->StatMaxShortTermVideoJitterMs = m_videoJitterTracker.GetShortTermMaxJitterMs();
		m_pConfig->StatMaxLongTermVideoJitterMs = m_videoJitterTracker.GetLongTermMaxJitterMs();
	}

	if (stream->GetCodecId() == AV_CODEC_ID_NONE) {
		// The playback has just started
		if (damaged || !pesPacket.HasPts() || !buffer->ParseCodecHeader(pesPacket.GetPayload(), pesPacket.GetPayloadSize())) {
			// received the middle of fragmented data, wait for the next PES packets with the start of a new frame
			return size;
		}

		auto now = std::chrono::steady_clock::now();
		auto durationSinceChannelSwitchMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - LOGGER->GetChannelSwitchStartTime()).count();
		LOGDEBUG2(L_AV_SYNC, "TRACE: +%5dms PlayVideo() first decodeable video packet", (int)durationSinceChannelSwitchMs);

		PrintStreamData(data);
		buffer->Push(pesPacket.GetPayload(), pesPacket.GetPayloadSize(), pesPacket.GetPts());

		stream->Open(buffer->GetCodec());
	} else {
		// A hardware decoder may hang or fail on an incomplete frame (e.g. Amlogic), so drop a
		// damaged frame and the following frames, which may refer to it, up to the next key frame.
		if (damaged && DropDamagedVideo() && stream->IsHardwareDecoder()) {
			// the PES starts a new frame, the previous one is complete
			if (pesPacket.HasPts() && !buffer->IsEmpty() && !m_dropVideo)
				stream->PushAvPacket(buffer->PopAvPacket(), m_restartVideoDecoder.exchange(false));

			if (!m_dropVideo)
				LOGDEBUG2(L_TS, "device: %s: lost video data, drop the video up to the next key frame", __FUNCTION__);

			buffer->Reset();
			m_dropVideo = true;

			return size;
		}

		if (m_dropVideo) {
			if (!pesPacket.HasPts() || !buffer->IsKeyFrame(pesPacket.GetPayload(), pesPacket.GetPayloadSize()))
				return size;

			m_dropVideo = false;
			m_restartVideoDecoder = true;
		}

		int payloadOffset = 0;
		if ((pesPacket.HasPts() || buffer->StartsMpeg2Frame(pesPacket.GetPayload(), pesPacket.GetPayloadSize())) && !buffer->IsEmpty()) {
			// received the first fragment of a new frame (old PES recordings may have a pts only
			// on some MPEG2 pictures), finish the current reassembly buffer into an AVPacket
			stream->PushAvPacket(buffer->PopAvPacket(), m_restartVideoDecoder.exchange(false));

			// populate the cleared buffer with the next frame
			if (buffer->HasLeadingZero(pesPacket.GetPayload(), pesPacket.GetPayloadSize()))
				payloadOffset = 1; // H.264/HEVC streams may have a leading zero byte before the start code
		}

		buffer->Push(pesPacket.GetPayload() + payloadOffset, pesPacket.GetPayloadSize() - payloadOffset, pesPacket.GetPts());
	}

	return size;
}

/**
 * Clear all audio data from the decoder and ringbuffer
 */
void cOutputDevice::FlushAudio(void)
{
	LOGDEBUG("device: %s:", __FUNCTION__);
	m_pAudioDecoder->FlushBuffers();
	m_pAudio->FlushBuffers();
	m_audioReassemblyBuffer.Reset();
}

/**
 * Display a still picture
 *
 * The still picture data received from VDR can contain multiple PES packets.
 * This sends each PES packet's raw data separately to PlayVideo(), and does a flush to display the frame immediately.
 * A still picture of the mediaplayer is a single packet, which is sent to the decoder directly.
 *
 * @param still      still picture event with the pes data or the mediaplayer packet
 */
void cOutputDevice::HandleStillPicture(const StillPictureEvent &still)
{
	m_pRender->SetPlaybackPaused(false);
	m_pVideoStream->SetDeinterlacerDeactivated(true);

	// skip BufferUnderrunEvent{VIDEO} in renderer
	m_pRender->SetStillpicture(true);

	if (still.pkt) {
		m_pVideoStream->PushAvPacket(still.pkt);
	} else {
		const uchar *data = still.data;
		int size = still.size;
		const uchar *currentPacketStart = data;
		while (currentPacketStart < data + size) {
			cPesVideo pesPacket((const uint8_t*)currentPacketStart, size - (currentPacketStart - data));

			if (pesPacket.IsValid()) {
				// The decoder is halted while the event is handled, so the queue can't be drained here.
				// VDR clears the device before a still picture, so this should never happen.
				if (!PlayVideoInternal(m_pVideoStream, &m_videoReassemblyBuffer, currentPacketStart, pesPacket.GetPacketLength(), false, true)) {
					LOGWARNING("device: %s: packet queue full, still picture is incomplete", __FUNCTION__);
					break;
				}
			} else {
				LOGWARNING("device: %s: invalid PES packet", __FUNCTION__);
				break;
			}

			currentPacketStart += pesPacket.GetPacketLength();
		}

		m_pVideoStream->PushAvPacket(m_videoReassemblyBuffer.PopAvPacket());
	}

	m_pVideoStream->ResetInputPts(); // stillpicture shouldn't trigger having video data
	m_pVideoStream->Drain();
}

/**
 * Set the display mode
 *
 * The osd is created anew in the size of the display mode, if needed.
 *
 * @param mode     drm mode
 */
void cOutputDevice::HandleDisplayModeChange(const sDrmMode &mode)
{
	LOGDEBUG("Set display mode: %dx%d@%.2f%s",
		mode.width,
		mode.height,
		mode.refreshRateHz,
		mode.interlaced ? "i" : "");

	m_pConfig->RequestedDrmMode = mode;
	m_pRender->ReInitDisplayMode();

	// create the osd in the size of the new display mode (see ReInitDisplayMode()): like at the detach,
	// the state machine locked the OpenGL thread, which is stopped first (started again with the next osd)
	if (m_pRender->OsdResizePending()) {
#ifdef USE_GLES
		if (m_pOsdProvider)
			m_pOsdProvider->StopLockedOpenGlThread();
#endif
		m_pRender->ResizeOsd();
	}
}

/**
 * Get the configured video/audio delay
 *
 * A receiver needs more time to decode passed through audio than to play PCM,
 * so the passthrough delay is added, while the audio is passed through.
 *
 * @return the delay in ms (positive: the audio is delayed, negative: the video is delayed)
 */
int cOutputDevice::GetVideoAudioDelayMs(void)
{
	int delayMs = m_pConfig->ConfigVideoAudioDelayMs;

	if (m_pAudio && m_pAudio->IsPassthroughActive())
		delayMs += m_pConfig->ConfigPassthroughDelayMs;

	return delayMs;
}

/**
 * Calculate the first audio PTS in ms, which is played during the synchronized playback
 *
 * This method determines the starting audio presentation timestamp when transitioning
 * from BUFFERING to PLAY state. It synchronizes audio with video by taking the maximum
 * of both output PTSes, then adjusts for user-configured audio/video delay.
 *
 * @note A positive delay (GetVideoAudioDelayMs()) means audio is intentionally delayed (video ahead)
 * @note A negative delay means video is intentionally delayed (audio ahead)
 */
int64_t cOutputDevice::GetFirstAudioPtsMsToPlay()
{
	int64_t ret = std::max(m_pRender->GetOutputPtsMs(), m_pAudio->GetOutputPtsMs());
	int delayMs = GetVideoAudioDelayMs();

	if (delayMs < 0)
		ret -= delayMs;

	return ret;
}

/**
 * @see cOutputDevice::GetFirstAudioPtsMsToPlay()
 */
int64_t cOutputDevice::GetFirstVideoPtsMsToPlay()
{
	int64_t ret = std::max(m_pRender->GetOutputPtsMs(), m_pAudio->GetOutputPtsMs());
	int delayMs = GetVideoAudioDelayMs();

	if (delayMs > 0)
		ret += delayMs;

	return ret;
}

/**
 * Get the buffer fill level threshold in ms
 *
 * Combines the minimum threshold with the user-configured additional buffer length.
 */
int cOutputDevice::GetBufferFillLevelThresholdMs() {
	return MIN_BUFFER_FILL_LEVEL_THRESHOLD_MS + m_pConfig->ConfigAdditionalBufferLengthMs;
}

/**
 * Set and log the drain state changes
 *
 * @param on     true, if draining should be started
 *               false, if draining should be stopped
 */
void cOutputDevice::SetDrain(bool on)
{
	LOGDEBUG("device: %s: %s draining", __FUNCTION__, on ? "start" : "stop");
	m_draining = on;
}
