// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file plugindrmdevice.h
 * Main Plugin Interface Header File
 *
 * @copyright 2011, 2014 by Johns.  All Rights Reserved.
 * @copyright 2018 - 2019 zille.  All Rights Reserved.
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_PLUGIN_DRM_DEVICE_H
#define __DRMDEVICE_PLUGIN_DRM_DEVICE_H

#include <atomic>

#include <vdr/plugin.h>

#include "git-version.h"

#ifndef GIT_DESCRIBE
#define GIT_DESCRIBE "-unknown"
#endif

class cOutputDevice;
class cDeviceConfig;

/**
 * Main Plugin Interface
 * @defgroup plugin Main Plugin
 */

/**
 * Main Plugin Class
 *
 * @ingroup plugin
 */
class cPluginDrmDevice : public cPlugin {
public:
	cPluginDrmDevice(void);
	virtual ~cPluginDrmDevice(void);
	const char *Version(void) override;
	const char *Description(void) override;
	const char *CommandLineHelp(void) override;
	bool ProcessArgs(int, char *[]) override;
	bool Initialize(void) override;
	bool Start(void) override;
	void Stop(void) override;
	void MainThreadHook(void) override;
	const char *MainMenuEntry(void) override;
	cOsdObject *MainMenuAction(void) override;
	cMenuSetupPage *SetupMenu(void) override;
	bool SetupParse(const char *, const char *) override;
	bool Service(const char *, void * = nullptr) override;
	const char **SVDRPHelpPages(void) override;
	cString SVDRPCommand(const char *, const char *, int &) override;
private:
	cOutputDevice *m_pDevice;          ///< pointer to cOutputDevice object
	cDeviceConfig *m_pConfig;          ///< pointer to cDeviceConfig object
	std::atomic<bool> m_closeMenu = false; ///< true, if an open menu shall be closed (by the main thread)
};

#endif
