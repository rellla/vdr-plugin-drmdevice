// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file osdprovider.h
 * OSD Provider Header File
 *
 * @copyright 2011, 2014 by Johns.  All Rights Reserved.
 * @copyright 2018 - 2019 zille.  All Rights Reserved.
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_OSDPROVIDER_H
#define __DRMDEVICE_OSDPROVIDER_H

#ifdef USE_GLES
#include <memory>
#include <mutex>
#endif

#include <vdr/osd.h>

#ifdef USE_GLES
class cOglThread;
#endif
class cOutputDevice;

/**
 * Plugin OSD provider
 *
 * @ingroup osd
 */
class cDeviceOsdProvider:public cOsdProvider {
public:
	cDeviceOsdProvider(cOutputDevice *);
	virtual ~cDeviceOsdProvider();

	cOsd * CreateOsd(int, int, uint) override;
	bool ProvidesTrueColor(void) override { return true; }  ///< the osd supports true color
#ifdef USE_GLES
	void StopOpenGlThread(void);
	void LockOpenGlThread(void);
	void StopLockedOpenGlThread(void);
	void UnlockOpenGlThread(void);
	static const cImage *GetImageData(int ImageHandle);
	void OsdSizeChanged(void);
#endif

private:
	cOsd *m_pOsd = nullptr;                          ///< pointer to single OSD (currently not really used in cDeviceOsdProvider?)
	cOutputDevice *m_pDevice;                        ///< pointer to the cOutputDevice object
#ifdef USE_GLES
	std::shared_ptr<cOglThread> m_pOglThread;        ///< OpenGL OSD thread
	std::shared_ptr<cOglThread> m_pLockedOglThread;  ///< OpenGL OSD thread, which is locked by LockOpenGlThread()
	std::mutex m_oglMutex;                           ///< protects m_pOglThread, locked by a state change (see LockOpenGlThread())
	std::shared_ptr<cOglThread> StartOpenGlThread(void);
#endif

protected:
#ifdef USE_GLES
	int StoreImageData(const cImage &Image) override;
	void DropImageData(int ImageHandle) override;
#endif
};

#endif
