// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file pip.cpp
 * PiP (Picture-in-Picture) Interface
 *
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include <vdr/remux.h>
#include <vdr/skins.h>

#include "device.h"
#include "logger.h"
#include "pip.h"

/*****************************************************************************
 * cPipReceiver class
 ****************************************************************************/

/**
 * Priority of the pip receiver
 *
 * Above MINPRIORITY, so the cam of the device decrypts the channel, below the
 * live view, so a channel switch and a recording take its device and its cam.
 *
 * @ingroup pip
 */
static constexpr int PIP_PRIORITY = TRANSFERPRIORITY - 1;

/**
 * Create a new receiver for the pip stream
 *
 * Only the video pid is handled. The channel tells the cam, what to decrypt.
 *
 * @param channel    the channel
 * @param device     pointer to cOutputDevice object
 */
cPipReceiver::cPipReceiver(const cChannel *channel, cOutputDevice *device)
	: cReceiver(channel, PIP_PRIORITY),
	  m_pDevice(device)
{
	LOGDEBUG("pipreceiver: %s", __FUNCTION__);
	SetPids(nullptr);    // keeps the channel id
	AddPid(channel->Vpid());
}

/**
 * Detach the pip receiver
 */
cPipReceiver::~cPipReceiver(void)
{
	LOGDEBUG("pipreceiver: %s, try detach", __FUNCTION__);
	Detach();
}

/**
 * Called before the receiver gets attached or after it got detached
 *
 * @param on       set on/off (unused)
 */
void cPipReceiver::Activate(bool on)
{
	LOGDEBUG("pipreceiver: %s %s", __FUNCTION__, on ? "on" : "off");
	m_pTsToPesVideo.Reset();
}

/**
 * Receive data from the receiver
 *
 * This code is taken from VDRs cTransfer::Receive()
 *
 * @param data    TS packets
 * @param size    size of the data
 *
 * @note Receive() must return as soon as possible, because it's part of the VDR device main loop
 */
void cPipReceiver::Receive(const uchar *data, int size)
{
	const int MAXRETRIES = 20;    // max. number of retries for a single TS packet
	const int RETRYWAITMS = 5;    // time between two retries
	const int ERRORDELTASEC = 60; // seconds before reporting lost packages again

	for (int i = 0; i < MAXRETRIES; i++) {
		if (ParseTs(data, size) > 0)
			return;
		cCondWait::SleepMs(RETRYWAITMS);
	}
	// don't wait for the state machine here, see cOutputDevice::TryResetPipStream()
	m_pDevice->TryResetPipStream();
	m_numLostPackets++;
	if (cTimeMs::Now() - m_lastErrorReport > ERRORDELTASEC) {
		LOGWARNING("pipreceiver: %d TS packet(s) not accepted in pip stream", m_numLostPackets);
		m_numLostPackets = 0;
		m_lastErrorReport = cTimeMs::Now();
	}
}

/**
 * Parse the ts stream and send it to the pes player
 *
 * This code is taken from VDRs cDevice::PlayTs()
 *
 * @param data    TS packets
 * @param size    size of the data
 *
 * @return        number of the played bytes (<= 0: try again later)
 */
int cPipReceiver::ParseTs(const uchar *data, int size)
{
	int played = 0;

	if (!data) {
		LOGWARNING("pipreceiver: %s null data received, reset pes buffer!", __FUNCTION__);
		m_pTsToPesVideo.Reset();
		return 0;
	}

	if (size < TS_SIZE) {
		LOGWARNING("pipreceiver: %s TS fragment received!", __FUNCTION__);
		return size;
	}

	while (size >= TS_SIZE) {
		if (int skipped = TS_SYNC(data, size)) {
			LOGWARNING("pipreceiver: %s TS stream not in sync!", __FUNCTION__);
			return played + skipped;
		}

		if (TsHasPayload(data)) {
			int payloadOffset = TsPayloadOffset(data);
			if (payloadOffset < TS_SIZE) {
				int w = PlayTs(data, TS_SIZE);
				if (w < 0)
					return played ? played : w;
				if (w == 0)
					break;
			}
		}

		played += TS_SIZE;
		size -= TS_SIZE;
		data += TS_SIZE;
	}

	return played;
}

/**
 * Get the pes payload and send it to the player
 *
 * This code is taken from VDRs cDevice::PlayTsVideo()
 *
 * @param data    TS packet
 * @param size    size of the packet
 *
 * @return        number of the played bytes (<= 0: try again later)
 */
int cPipReceiver::PlayTs(const uchar *data, int size)
{
	if (TsPayloadStart(data)) {
		int length;
		while (const uchar *pes = m_pTsToPesVideo.GetPes(length)) {
			int w = m_pDevice->PlayPipVideo(pes, length);
			if (w <= 0) {
				m_pTsToPesVideo.SetRepeatLast();
				return w;
			}
		}
		m_pTsToPesVideo.Reset();
	}
	m_pTsToPesVideo.PutTs(data, size);

	return size;
}

/*****************************************************************************
 * cPipHandler class
 ****************************************************************************/

cPipHandler::cPipHandler(cOutputDevice *device)
	: m_pDevice(device)
{
}

cPipHandler::~cPipHandler(void)
{
	// The handler is deleted with the device, which is detached then, so pip is
	// already stopped by Detach(). Don't use Stop(), the pip stream doesn't exist.
	m_active = false;
	delete m_pPipReceiver;
}

/**
 * Check, if the pip can show an encrypted channel with a device
 *
 * The cam of the live view and of a recording keeps its channel: an encrypted
 * channel needs a device, which neither shows the live view nor records. The
 * live channel itself is decrypted already by the device of the live view.
 *
 * @param channel    the channel
 * @param device     the device for the channel (see cDevice::GetDevice())
 *
 * @ingroup pip
 */
static bool PipCanDecrypt(const cChannel *channel, cDevice *device)
{
	return channel->Ca() < CA_ENCRYPTED_MIN || device->Priority() < TRANSFERPRIORITY ||
	       (device == cDevice::ActualDevice() && channel->Number() == cDevice::CurrentChannel());
}

/**
 * Create a new pip receiver and render the pip stream
 *
 * @param channelNum    number of the channel to be switched to
 *                      0 switches to the current main stream channel
 *
 * @retval 0     pip was enabled
 * @retval -1    pip wasn't enabled, no device for channel available or the
 *               output device is detached
 */
int cPipHandler::Start(int channelNum)
{
	// the pip stream only exists in attached state
	if (m_pDevice->IsDetached()) {
		LOGDEBUG("piphandler: %s: the device is detached", __FUNCTION__);
		return -1;
	}

	if (!channelNum)
		channelNum = m_pDevice->CurrentChannel();

	// A channel is only valid with the channels lock (it may be changed or
	// deleted by another thread), so keep it until the receiver is attached.
	// VDR also switches a channel with the channels lock (cChannels::SwitchTo()).
	LOCK_CHANNELS_READ;
	const cChannel *channel = Channels->GetByNumber(channelNum);

	// the pip receiver only handles the video pid
	if (channel && !channel->Vpid()) {
		LOGERROR("piphandler: %s: channel %d has no video", __FUNCTION__, channelNum);
		return -1;
	}

	// the pip doesn't take the device of the live view or of a recording (nor their cam)
	cDevice *device = channel ? cDevice::GetDevice(channel, TRANSFERPRIORITY, false, true) : nullptr;
	if (device && !PipCanDecrypt(channel, device)) {
		LOGERROR("piphandler: %s: the cam for channel %d is used by the live view or a recording", __FUNCTION__, channelNum);
		return -1;
	}
	if (device)
		device = cDevice::GetDevice(channel, TRANSFERPRIORITY, false);

	if (channelNum && channel && device) {
		Stop(true);
		device->SwitchChannel(channel, false);
		cPipReceiver *receiver = new cPipReceiver(channel, m_pDevice);
		device->AttachReceiver(receiver);
		m_pPipReceiver = receiver;
		m_pipChannelId = channel->GetChannelID();
		m_pipChannelNum = channelNum;
		m_lastPicture = cTimeMs::Now();

		LOGDEBUG("piphandler: %s: New receiver for channel (%d) %s", __FUNCTION__, channel->Number(), channel->Name());

		m_active = true;
		return 0;
	}

	LOGERROR("piphandler: %s: No receiver for channel num %d available", __FUNCTION__, channelNum);
	return -1;
}

/**
 * Delete the pip receiver, clear decoder and display buffers
 * and disable rendering the pip window.
 *
 * We do not need to halt main stream decoder for this,
 * so only halt the PiP decoding and render thread here (in m_pDevice->ResetPipStream())
 *
 * @param channelSwitch    a new channel follows: the pip window shows black or
 *                         the last picture until its first picture (setup PipChannelSwitchMode)
 */
void cPipHandler::Stop(bool channelSwitch)
{
	m_active = false;

	if (!m_pPipReceiver)
		return;

	LOGDEBUG("piphandler: %s: deleting receiver for channel %d", __FUNCTION__, m_pipChannelNum);

	// both, PiP decoding and render thread are halted and resumed in ResetPipStream
	m_pDevice->ResetPipStream(channelSwitch);

	delete m_pPipReceiver;
	m_pPipReceiver = nullptr;
}

/**
 * Close the pip window, if it lost its device or shows no picture
 *
 * The live view and a recording take the device of the pip (it has a lower
 * priority), then VDR detaches its receiver. Called by the main thread, which
 * doesn't wait for the handler.
 */
void cPipHandler::Check(void)
{
	static constexpr uint64_t NO_PICTURE_MS = 15000;

	std::unique_lock<std::mutex> lock(m_mutex, std::try_to_lock);
	if (!lock.owns_lock() || !m_active || !m_pPipReceiver)
		return;

	bool lost = !m_pPipReceiver->IsAttached();
	if (!lost && cTimeMs::Now() - m_lastPicture < NO_PICTURE_MS)
		return;

	LOGINFO("piphandler: %s: channel %d %s, pip is closed", __FUNCTION__, m_pipChannelNum, lost ? "lost its device" : "shows no picture");
	HandleEnable(false);
	Skins.QueueMessage(mtInfo, lost ? tr("Pip closed: the tuner is needed") : tr("Pip closed: no picture"));
}

/**
 * Enable/ disable picture-in-picture
 *
 * @param on       true, if pip should be enabled
 */
void cPipHandler::HandleEnable(bool on)
{
	if (on && m_active) {
		LOGDEBUG("piphandler: %s: pip is already enabled", __FUNCTION__);
	} else if (on && !m_active) {
		LOGDEBUG("piphandler: %s: enabling pip (channel %d)", __FUNCTION__, m_pipChannelNum);
		if (!Start(0))
			m_pDevice->SetRenderPipActive(true);
	} else if (!on && !m_active) {
		LOGDEBUG("piphandler: %s: pip is already disabled", __FUNCTION__);
	} else if (!on && m_active){
		LOGDEBUG("piphandler: %s: disabling pip", __FUNCTION__);
		Stop();
		m_pDevice->SetRenderPipActive(false);
	}
}

/**
 * Change the pip channel
 *
 * @param direction      1: channel up, -1: channel down
 */
void cPipHandler::HandleChannelChange(int direction)
{
	if (!m_active)
		return;

	const tChannelID firstId = m_pipChannelId;
	tChannelID channelId = firstId;

	Stop(true);

	while (true) {
		int channelNum = 0;
		bool reachedFirst = false;

		// search the next channel, which a device provides, with the channels lock
		{
			LOCK_CHANNELS_READ;
			const cChannel *channel = Channels->GetByChannelID(channelId);   // nullptr, if it was deleted

			while (channel) {
				channel = direction > 0 ? Channels->Next(channel) : Channels->Prev(channel);
				if (!channel && Setup.ChannelsWrap)
					channel = direction > 0 ? Channels->First() : Channels->Last();
				if (!channel)       // no wrap around at the end of the channel list
					break;

				reachedFirst = channel->GetChannelID() == firstId;

				// a device, which receives the transponder already (e.g. the one of the live view), is shared
				bool ndr;
				cDevice *device = channel->GroupSep() ? nullptr : cDevice::GetDevice(channel, TRANSFERPRIORITY, false, true);
				if (device && (device->IsTunedToTransponder(channel) || (device->ProvidesChannel(channel, TRANSFERPRIORITY, &ndr) && !ndr)) &&
				    PipCanDecrypt(channel, device)) {
					channelNum = channel->Number();
					channelId = channel->GetChannelID();
					break;
				}

				if (reachedFirst)
					break;
			}
		}

		if (channelNum && !Start(channelNum))
			return;

		if (reachedFirst) {
			Skins.Message(mtError, tr("Channel not available!"));
			break;
		}

		if (!channelNum)    // end of the channel list
			break;
	}

	// no channel is shown, so don't show the (black or frozen) pip window anymore
	m_pDevice->ResetPipStream();
	m_pDevice->SetRenderPipActive(false);
}

/*****************************************************************************
 * PiP handler public API
 *
 * These (public) functions are wrapped by cOutputDevice.
 ****************************************************************************/

/**
 * Start picture-in-picture
 */
void cPipHandler::Enable(void)
{
	std::lock_guard<std::mutex> lock(m_mutex);

	if (m_active)
		return;

	HandleEnable(true);
}

/**
 * Show the given channel in the pip window
 *
 * If pip is off, it is started with the channel, otherwise the pip window
 * switches to the channel. If the channel can't be received, a shown pip
 * window keeps its channel.
 *
 * @param channelNum     number of the channel
 *
 * @retval true          the channel is shown
 * @retval false         no device can receive the channel
 */
bool cPipHandler::EnableChannel(int channelNum)
{
	std::lock_guard<std::mutex> lock(m_mutex);

	bool wasActive = m_active;

	if (Start(channelNum))
		return false;

	if (!wasActive)
		m_pDevice->SetRenderPipActive(true);

	return true;
}

/**
 * Stop picture-in-picture
 */
void cPipHandler::Disable(void)
{
	std::lock_guard<std::mutex> lock(m_mutex);

	if (!m_active)
		return;

	HandleEnable(false);
}

/**
 * Stop picture-in-picture and detach the output device
 *
 * The handler stays locked while the device is detached, so no other thread
 * can start pip in between. Start() refuses to start pip in detached state.
 *
 * @param detach         function, which detaches the output device
 */
void cPipHandler::Detach(const std::function<void(void)> &detach)
{
	std::lock_guard<std::mutex> lock(m_mutex);

	if (m_active)
		HandleEnable(false);

	detach();
}

/**
 * Toggle picture-in-picture
 */
void cPipHandler::Toggle(void)
{
	std::lock_guard<std::mutex> lock(m_mutex);

	HandleEnable(!m_active);
}

/**
 * Change the pip channel
 *
 * @param direction      1: channel up, -1: channel down
 */
void cPipHandler::ChannelChange(int direction)
{
	std::lock_guard<std::mutex> lock(m_mutex);

	if (!m_active)
		return;

	if (direction > 0)
		HandleChannelChange(1);
	else
		HandleChannelChange(-1);
}

/**
 * Swap the pip channel with main live channel
 *
 * @param closePip      close the pip window after the channel swap
 */
void cPipHandler::ChannelSwap(bool closePip)
{
	std::unique_lock<std::mutex> lock(m_mutex);

	if (!m_active)
		return;

	int channelNum;
	{
		LOCK_CHANNELS_READ;
		const cChannel *channel = Channels->GetByChannelID(m_pipChannelId);
		if (!channel)       // the pip channel was deleted
			return;

		channelNum = channel->Number();
	}

	Stop();
	// shows the current channel (the old main channel), the pip window is closed, if it can't
	if (closePip || Start(0))
		m_pDevice->SetRenderPipActive(false);

	// the channel switch doesn't need the pip handler
	lock.unlock();

	LOGDEBUG("piphandler: %s: switch main stream to %d", __FUNCTION__, channelNum);
	{
		LOCK_CHANNELS_READ;
		Channels->SwitchTo(channelNum);
	}
}

/**
 * Set size and position for the pip window
 */
void cPipHandler::SetSize(void)
{
	m_pDevice->SetRenderPipSize();
}

/**
 * Swap pip between normal and alternative position
 */
void cPipHandler::SwapPosition(void)
{
	m_pDevice->ToggleRenderPipPosition();
	m_pDevice->SetRenderPipSize();
}
