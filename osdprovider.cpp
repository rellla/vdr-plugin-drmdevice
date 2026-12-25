// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file osdprovider.cpp
 * OSD Provider
 *
 * This file provides cSoftOsd which is the software accelerated
 * version of this plugin (in contrast to the hardware accelerater cOglOsd).
 * It also decribes cDeviceOsdProvider.
 *
 * @copyright 2011, 2015 by Johns.  All Rights Reserved.
 * @copyright 2018 zille.  All Rights Reserved.
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include "dummyosd.h"
#include "logger.h"
#ifdef USE_GLES
#include "openglosd.h"
#endif
#include "device.h"
#include "softosd.h"
#include "osdprovider.h"

/*****************************************************************************
 * OSD provider
 ****************************************************************************/

/**
 * Create a new OSD provider
 *
 * @param device    the device
 */
cDeviceOsdProvider::cDeviceOsdProvider(cOutputDevice *device)
	: cOsdProvider(),
	  m_pDevice(device)
{
	LOGDEBUG2(L_OSD, "osdprovider: %s:", __FUNCTION__);
}

/**
 * Delete the OSD provider and stop the OpenGL thread if running
 */
cDeviceOsdProvider::~cDeviceOsdProvider()
{
	LOGDEBUG2(L_OSD, "osdprovider %s:", __FUNCTION__);

	if (m_pDevice->IsOsdProviderSet()) {
		m_pDevice->ResetOsdProvider();
#ifdef USE_GLES
		if (!m_pDevice->OglOsdIsDisabled())
			StopOpenGlThread();
#endif
	}
}

/**
 * Create a new OSD
 *
 * Create either a hardware accelerated (cOglOsd), software based (cSoftOsd) or dummy OSD (if detached)
 *
 * @param left   x-coordinate of OSD
 * @param top    y-coordinate of OSD
 * @param level  layer level of OSD
 */
cOsd *cDeviceOsdProvider::CreateOsd(int left, int top, uint level)
{
#ifdef USE_GLES
	if (m_pDevice->IsDetached()) {
		LOGDEBUG("osdprovider: %s: %d, %d, %d, device detached, using dummy osd", __FUNCTION__, left, top, level);
		return m_pOsd = new cDummyOsd(left, top, level);
	}

	if (m_pDevice->OglOsdIsDisabled()) {
		LOGDEBUG("osdprovider: %s: %d, %d, %d, OpenGL disabled, using software rendering", __FUNCTION__, left, top, level);
		return m_pOsd = new cSoftOsd(left, top, level, m_pDevice);
	}

	std::shared_ptr<cOglThread> oglThread = StartOpenGlThread();
	if (oglThread) {
		LOGDEBUG2(L_OSD, "osdprovider: %s: %d, %d, %d, using OpenGL OSD support", __FUNCTION__, left, top, level);
		return m_pOsd = new cOglOsd(left, top, level, oglThread, m_pDevice);
	}

	// detached meanwhile
	if (m_pDevice->IsDetached())
		return m_pOsd = new cDummyOsd(left, top, level);

	LOGDEBUG("osdprovider: %s: %d, %d, %d, OpenGL failed, using software rendering", __FUNCTION__, left, top, level);
	m_pDevice->SetDisableOglOsd();
	return m_pOsd = new cSoftOsd(left, top, level, m_pDevice);
#else
	if (m_pDevice->IsDetached()) {
		LOGDEBUG("osdprovider: %s: %d, %d, %d, device detached, using dummy osd", __FUNCTION__, left, top, level);
		return m_pOsd = new cDummyOsd(left, top, level);
	}

	LOGDEBUG2(L_OSD, "osdprovider: %s: %d, %d, %d", __FUNCTION__, left, top, level);
	return m_pOsd = new cSoftOsd(left, top, level, m_pDevice);
#endif
}

#ifdef USE_GLES
/**
 * Stop the OpenGL thread, if the osd size changed and update the size
 */
void cDeviceOsdProvider::OsdSizeChanged(void) {
	// cleanup OpenGL context
	if (!m_pDevice->OglOsdIsDisabled())
		cDeviceOsdProvider::StopOpenGlThread();
	cDeviceOsdProvider::UpdateOsdSize();
}

/**
 * Start the OpenGL thread
 *
 * A state change can't stop the thread meanwhile (see LockOpenGlThread()).
 *
 * @return the running thread (nullptr, if it can't be started or the device is detached)
 */
std::shared_ptr<cOglThread> cDeviceOsdProvider::StartOpenGlThread(void) {
	if (m_pDevice->OglOsdIsDisabled()) {
		LOGDEBUG2(L_OPENGL, "osdprovider: %s: OpenGL OSD disabled, OpenGL worker thread NOT started", __FUNCTION__);
		return nullptr;
	}

	std::lock_guard<std::mutex> lock(m_oglMutex);

	// there is no renderer to start the OpenGL thread, if the device is detached
	if (m_pDevice->IsDetached())
		return nullptr;

	if (m_pOglThread.get()) {
		if (m_pOglThread->Active()) {
			return m_pOglThread;
		}
		m_pOglThread.reset();
	}
	cCondWait wait;
	LOGDEBUG2(L_OPENGL, "osdprovider: %s: Trying to start OpenGL worker thread", __FUNCTION__);
	m_pOglThread.reset(new cOglThread(&wait, m_pDevice->MaxSizeGPUImageCache(), m_pDevice));
	wait.Wait();

	if (m_pOglThread->Active()) {
		LOGINFO("OpenGL worker thread started");
		return m_pOglThread;
	}

	LOGDEBUG2(L_OPENGL, "osdprovider: %s: OpenGL worker thread NOT started", __FUNCTION__);
	return nullptr;
}

/**
 * Stop the OpenGL thread and cancel it if necessary
 */
void cDeviceOsdProvider::StopOpenGlThread(void) {
	std::lock_guard<std::mutex> lock(m_oglMutex);

	if (m_pOglThread) {
		LOGDEBUG2(L_OPENGL, "osdprovider: %s: stop OpenGL worker thread", __FUNCTION__);
		m_pOglThread->Stop();
	}
	m_pOglThread.reset();
}

/**
 * Lock the OpenGL thread for a state change
 *
 * The thread can't be started or stopped by others until UnlockOpenGlThread().
 * A running thread waits before its next command, which calls OsdDraw().
 */
void cDeviceOsdProvider::LockOpenGlThread(void) {
	m_oglMutex.lock();

	m_pLockedOglThread = m_pOglThread;
	if (m_pLockedOglThread) {
		LOGDEBUG2(L_OPENGL, "osdprovider: %s: lock OpenGL worker thread", __FUNCTION__);
		m_pLockedOglThread->LockOutputFb();
	}
}

/**
 * Stop the OpenGL thread, which is locked by LockOpenGlThread()
 *
 * The thread is stopped first and continued then, so it skips its waiting
 * command. We need to keep this order to prevent a deadlock!
 */
void cDeviceOsdProvider::StopLockedOpenGlThread(void) {
	if (!m_pOglThread)
		return;

	LOGDEBUG2(L_OPENGL, "osdprovider: %s: stop OpenGL worker thread", __FUNCTION__);
	m_pOglThread->RequestStop();
	if (m_pLockedOglThread) {
		m_pLockedOglThread->UnlockOutputFb();
		m_pLockedOglThread.reset();
	}
	m_pOglThread->Stop();
	m_pOglThread.reset();
}

/**
 * Unlock the OpenGL thread after a state change
 */
void cDeviceOsdProvider::UnlockOpenGlThread(void) {
	if (m_pLockedOglThread) {
		LOGDEBUG2(L_OPENGL, "osdprovider: %s: unlock OpenGL worker thread", __FUNCTION__);
		m_pLockedOglThread->UnlockOutputFb();
		m_pLockedOglThread.reset();
	}

	m_oglMutex.unlock();
}

/**
 * Store image data
 *
 * The image is stored as a texture by the OpenGL thread (negative handle). If
 * this isn't possible (OpenGL osd disabled, device detached, cache full, image
 * too big), VDR keeps the image in the memory (positive handle).
 *
 * @param Image    the image
 *
 * @return         the image handle (0 on an error)
 */
int cDeviceOsdProvider::StoreImageData(const cImage &Image)
{
	std::shared_ptr<cOglThread> oglThread = StartOpenGlThread();
	if (oglThread) {
		int imgHandle = oglThread->StoreImage(Image);
		if (imgHandle)
			return imgHandle;
	}

	return cOsdProvider::StoreImageData(Image);
}

/**
 * Get stored image data
 *
 * @param ImageHandle    the image handle
 *
 * @return               the image (nullptr, if VDR doesn't keep it)
 */
const cImage *cDeviceOsdProvider::GetImageData(int ImageHandle) {
	return cOsdProvider::GetImageData(ImageHandle);
}

/**
 * Drop stored image data
 *
 * @param imgHandle    the image handle
 */
void cDeviceOsdProvider::DropImageData(int imgHandle)
{
	// VDR keeps the images with a positive handle
	if (imgHandle > 0) {
		cOsdProvider::DropImageData(imgHandle);
		return;
	}

	std::shared_ptr<cOglThread> oglThread;
	{
		std::lock_guard<std::mutex> lock(m_oglMutex);
		oglThread = m_pOglThread;
	}

	// the images of a stopped OpenGL thread are already deleted
	if (oglThread)
		oglThread->DropImageData(imgHandle);
}
#endif
