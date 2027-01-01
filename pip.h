// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file pip.h
 * PiP (Picture-in-Picture) Interface Header File
 *
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_PIP_RECEIVER_H
#define __DRMDEVICE_PIP_RECEIVER_H

#include <atomic>
#include <functional>
#include <mutex>

#include <vdr/channels.h>
#include <vdr/receiver.h>
#include <vdr/tools.h>

class cOutputDevice;

/**
 * Picture-in-Picture
 * @defgroup pip PiP Handler
 */

/**
 * Receiver for PiP Stream
 *
 * @ingroup pip
 */
class cPipReceiver : public cReceiver {
public:
	cPipReceiver(const cChannel *, cOutputDevice *);
	virtual ~cPipReceiver(void);

protected:
	void Activate(bool) override;
	void Receive(const uchar *, int) override;

private:
	cOutputDevice *m_pDevice;        ///< pointer to device
	cTsToPes m_pTsToPesVideo;        ///< TS to PES converter
	uint64_t m_lastErrorReport = 0;  ///< tracks time since last error report
	int m_numLostPackets = 0;        ///< tracks lost packets

	int ParseTs(const uchar *, int);
	int PlayTs(const uchar *, int);
};

/**
 * PiP Stream Handler
 *
 * Switches a free device to the pip channel and attaches a cPipReceiver,
 * which sends the video to the pip stream of the output device.
 *
 * @ingroup pip
 */
class cPipHandler {
public:
	/** Create the pip handler for the given device */
	cPipHandler(cOutputDevice *);
	virtual ~cPipHandler(void);

	void Enable(void);
	bool EnableChannel(int);
	void Disable(void);
	void Detach(const std::function<void(void)> &);
	void Toggle(void);
	void ChannelChange(int);
	void ChannelSwap(bool);
	void SetSize(void);
	void SwapPosition(void);

	bool IsEnabled(void) { return m_active; }           ///< true, if pip is active
	void Check(void);
	void PictureReceived(void) { m_lastPicture = cTimeMs::Now(); } ///< the pip decoder output a picture

private:
	cOutputDevice *m_pDevice;               ///< pointer to device
	cPipReceiver *m_pPipReceiver = nullptr; ///< pointer to pip receiver
	int m_pipChannelNum = 0;                ///< current pip channel number
	tChannelID m_pipChannelId;              ///< current pip channel (a channel pointer is only valid with the channels lock)
	std::atomic<bool> m_active = false;     ///< true, if pip is active
	std::atomic<uint64_t> m_lastPicture = 0; ///< time of the last picture (or of the start)
	std::mutex m_mutex;                     ///< serializes the functions, which start or stop pip (main and SVDRP thread)

	int Start(int);
	void Stop(bool = false);
	void HandleEnable(bool);
	void HandleChannelChange(int);
};

#endif
