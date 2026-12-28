// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file gpurotation.h
 * GPU Rotation Header File
 *
 * @copyright 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_GPUROTATION_H
#define __DRMDEVICE_GPUROTATION_H

#include <atomic>
#include <condition_variable>
#include <mutex>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

extern "C" {
#include <libavutil/frame.h>
}

struct gbm_device;
struct gbm_bo;

/**
 * GPU Rotation
 *
 * Rotates hardware decoded frames (DRM_PRIME) by 90, 180 or 270 degrees with
 * the GPU, which most display planes can't do. The frame is imported into
 * OpenGL/ES (EGL_EXT_image_dma_buf_import) and drawn rotated into an RGB
 * buffer, which replaces the frame as a DRM_PRIME frame. The rest of the
 * video pipeline doesn't know about it.
 *
 * A frame, which can't be rotated (e.g. a software frame or a format, which
 * the GPU can't import), passes unchanged. The class only exists with
 * USE_GLES.
 *
 * @ingroup video
 */
class cGpuRotation {
public:
	cGpuRotation(int, uint32_t);
	~cGpuRotation(void);

	void SetRotation(int);
	AVFrame *Process(AVFrame *, int, int);

private:
	/// Output buffer, which holds a rotated frame
	struct sOutput {
		struct gbm_bo *bo = nullptr;                    ///< the buffer object
		int fd = -1;                                    ///< its DMA-BUF (stays the same, so the renderer reuses its import)
		EGLImageKHR image = EGL_NO_IMAGE_KHR;           ///< its EGL image
		GLuint renderbuffer = 0;                        ///< renderbuffer of the image
		GLuint framebuffer = 0;                         ///< framebuffer object of the renderbuffer
		int width = 0;                                  ///< width of the buffer
		int height = 0;                                 ///< height of the buffer
		uint32_t pitch = 0;                             ///< pitch of the buffer
		bool busy = false;                              ///< true, if a frame uses the buffer
		cGpuRotation *owner = nullptr;                  ///< the rotation (see ReleaseOutput())
	};

	static constexpr int OUTPUTS = 10;                  ///< max. number of output buffers (render queue, displayed and released frames)
	static constexpr int MAX_SIZE = 1920;               ///< max. width and height of a rotated frame without a display size

	bool Init(void);
	void Exit(void);
	bool CreateOutput(sOutput *, int, int);
	void DestroyOutput(sOutput *);
	sOutput *GetOutput(int, int);
	EGLImageKHR ImportFrame(const AVFrame *);
	bool Draw(EGLImageKHR, sOutput *, int);
	static void ReleaseOutput(void *, uint8_t *);

	int m_drmFd;                                        ///< drm file descriptor
	uint32_t m_videoPlaneId;                            ///< id of the video plane (it must show XRGB8888)
	std::atomic<int> m_rotation = 0;                    ///< clockwise rotation in degrees (0, 90, 180, 270)
	bool m_initDone = false;                            ///< true, if Init() was called
	bool m_ready = false;                               ///< true, if the GPU can rotate
	bool m_importFailed = false;                        ///< true, if an import failed (logged once)

	struct gbm_device *m_pGbm = nullptr;                ///< gbm device on the drm device
	EGLDisplay m_display = EGL_NO_DISPLAY;              ///< egl display
	EGLContext m_context = EGL_NO_CONTEXT;              ///< egl context (current only in Process(), the frames come from two threads)
	GLuint m_program = 0;                               ///< the shader program
	GLuint m_texture = 0;                               ///< the texture of the imported frame
	GLint m_posAttrib = -1;                             ///< position attribute
	GLint m_texAttrib = -1;                             ///< texture coordinate attribute

	PFNEGLCREATEIMAGEKHRPROC m_createImage = nullptr;                    ///< eglCreateImageKHR()
	PFNEGLDESTROYIMAGEKHRPROC m_destroyImage = nullptr;                  ///< eglDestroyImageKHR()
	PFNGLEGLIMAGETARGETTEXTURE2DOESPROC m_imageTargetTexture = nullptr;  ///< glEGLImageTargetTexture2DOES()
	PFNGLEGLIMAGETARGETRENDERBUFFERSTORAGEOESPROC m_imageTargetRenderbuffer = nullptr; ///< glEGLImageTargetRenderbufferStorageOES()
	bool m_hasModifiers = false;                        ///< true, if EGL_EXT_image_dma_buf_import_modifiers is supported

	std::mutex m_processMutex;                          ///< serializes Process() (the decoder or the filter thread calls it)
	std::mutex m_mutex;                                 ///< mutex to protect the output buffers
	std::condition_variable m_released;                 ///< signals a released output buffer
	sOutput m_outputs[OUTPUTS];                         ///< the output buffers
};

#endif
