// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file infomessage.h
 * Info Message Header File
 *
 * @copyright 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_INFOMESSAGE_H
#define __DRMDEVICE_INFOMESSAGE_H

#include <vdr/skins.h>
#include <vdr/tools.h>

/**
 * Message, which doesn't wait for a key
 *
 * A queued message (Skins.QueueMessage()) waits for a key and consumes it, so
 * the next key (e.g. the next key macro) only closes the message. This message
 * closes after the message time of the setup (see TimedOut()) or with Close().
 *
 * @ingroup misc
 */
class cInfoMessage {
public:
	~cInfoMessage() { Close(); }
	void Show(const char *, cSkinDisplay * = nullptr);
	void Close(void);
	bool IsShown(void) const { return m_pShownIn != nullptr; }            ///< true, if the message is shown
	bool TimedOut(void) const { return IsShown() && m_timer.TimedOut(); } ///< true, if the message time elapsed

private:
	cSkinDisplayMessage *m_pDisplay = nullptr;          ///< own display of the message
	cSkinDisplay *m_pShownIn = nullptr;                 ///< display, which shows the message (nullptr: none)
	cTimeMs m_timer;                                    ///< message time
};

#endif
