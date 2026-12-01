// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file infomessage.cpp
 * Info Message
 *
 * @copyright 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include <vdr/config.h>
#include <vdr/skins.h>
#include <vdr/status.h>

#include "infomessage.h"

/**
 * Inform the status monitors about the message
 *
 * @param message    the message (nullptr: the message is closed)
 */
static void StatusMessage(const char *message)
{
#if APIVERSNUM >= 30006
	cStatus::MsgOsdStatusMessage(mtInfo, message);
#else
	cStatus::MsgOsdStatusMessage(message);
#endif
}

/**
 * Show the message
 *
 * @param message   text of the message
 * @param display   display, which shows the message (e.g. a replay display), or
 *                  nullptr for an own message display
 */
void cInfoMessage::Show(const char *message, cSkinDisplay *display)
{
	Close();
	isyslog("info: %s", message);

	if (!display)
		display = m_pDisplay = Skins.Current()->DisplayMessage();
	m_pShownIn = display;
	m_pShownIn->SetMessage(mtInfo, message);
	m_pShownIn->Flush();
	StatusMessage(message);

	m_timer.Set(Setup.OSDMessageTime * 1000);
}

/**
 * Close the message (before the display, which shows it, is closed)
 */
void cInfoMessage::Close(void)
{
	if (!m_pShownIn)
		return;

	if (m_pDisplay) {
		DELETENULL(m_pDisplay);
		cStatus::MsgOsdClear();
	} else {
		m_pShownIn->SetMessage(mtInfo, nullptr);
		m_pShownIn->Flush();
		StatusMessage(nullptr);
	}
	m_pShownIn = nullptr;
}
