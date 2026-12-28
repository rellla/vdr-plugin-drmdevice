// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file gpurotation.cpp
 * GPU Rotation
 *
 * @copyright 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cinttypes>
#include <cstring>
#include <vector>

#include <unistd.h>

#include <drm_fourcc.h>
#include <gbm.h>
#include <xf86drmMode.h>

extern "C" {
#include <libavutil/hwcontext_drm.h>
#include <libavutil/mem.h>
}

#include "gpurotation.h"
#include "logger.h"

/// Vertex shader: position and texture coordinate of the corners
static const char *VERTEX_SHADER =
	"attribute vec2 pos;\n"
	"attribute vec2 tex;\n"
	"varying vec2 vTex;\n"
	"void main() {\n"
	"	vTex = tex;\n"
	"	gl_Position = vec4(pos, 0.0, 1.0);\n"
	"}\n";

/// Fragment shader: the imported frame (the driver converts YUV to RGB)
static const char *FRAGMENT_SHADER =
	"#extension GL_OES_EGL_image_external : require\n"
	"precision mediump float;\n"
	"uniform samplerExternalOES frame;\n"
	"varying vec2 vTex;\n"
	"void main() {\n"
	"	gl_FragColor = texture2D(frame, vTex);\n"
	"}\n";

/**
 * Check, if an extension string contains an extension
 *
 * @ingroup video
 */
static bool HasExtension(const char *extensions, const char *name)
{
	if (!extensions)
		return false;

	size_t len = strlen(name);
	for (const char *p = strstr(extensions, name); p; p = strstr(p + len, name)) {
		if ((p == extensions || p[-1] == ' ') && (p[len] == ' ' || p[len] == '\0'))
			return true;
	}

	return false;
}

/**
 * Compile a shader
 *
 * @return           the shader (0 on error)
 *
 * @ingroup video
 */
static GLuint CompileShader(GLenum type, const char *source)
{
	GLuint shader = glCreateShader(type);
	glShaderSource(shader, 1, &source, nullptr);
	glCompileShader(shader);

	GLint ok = 0;
	glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[512] = "";
		glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
		LOGERROR("gpurotation: %s: %s", __FUNCTION__, log);
		glDeleteShader(shader);
		return 0;
	}

	return shader;
}

/**
 * Create the rotation
 *
 * The GPU is set up with the first frame, which has to be rotated.
 *
 * @param drmFd           drm file descriptor
 * @param videoPlaneId    id of the video plane
 */
cGpuRotation::cGpuRotation(int drmFd, uint32_t videoPlaneId)
	: m_drmFd(drmFd),
	  m_videoPlaneId(videoPlaneId)
{
	for (sOutput &out : m_outputs)
		out.owner = this;
}

/**
 * Destroy the rotation
 *
 * The frames of the output buffers must have been released (the renderer is
 * deleted before).
 */
cGpuRotation::~cGpuRotation(void)
{
	if (m_ready)
		Exit();
}

/**
 * Set the rotation of the next frames
 *
 * @param degrees    clockwise rotation (0, 90, 180 or 270, 0: the frames pass unchanged)
 */
void cGpuRotation::SetRotation(int degrees)
{
	degrees = ((degrees % 360) + 360) % 360;
	m_rotation = degrees % 90 ? 0 : degrees;
}

/**
 * Set up EGL and OpenGL/ES
 *
 * Must be called with m_processMutex.
 *
 * @retval false     the GPU can't rotate the frames
 */
bool cGpuRotation::Init(void)
{
	// the video plane shows the rotated RGB frames
	drmModePlane *plane = drmModeGetPlane(m_drmFd, m_videoPlaneId);
	bool rgb = false;
	for (uint32_t i = 0; plane && i < plane->count_formats; i++)
		rgb |= plane->formats[i] == DRM_FORMAT_XRGB8888;
	drmModeFreePlane(plane);
	if (!rgb) {
		LOGERROR("gpurotation: %s: the video plane %u can't show XRGB8888", __FUNCTION__, m_videoPlaneId);
		return false;
	}

	PFNEGLGETPLATFORMDISPLAYEXTPROC getPlatformDisplay = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	m_pGbm = gbm_create_device(m_drmFd);
	if (!getPlatformDisplay || !m_pGbm || (m_display = getPlatformDisplay(EGL_PLATFORM_GBM_KHR, m_pGbm, nullptr)) == EGL_NO_DISPLAY ||
	    !eglInitialize(m_display, nullptr, nullptr)) {
		LOGERROR("gpurotation: %s: no egl display", __FUNCTION__);
		m_display = EGL_NO_DISPLAY;
		Exit();
		return false;
	}

	const char *eglExtensions = eglQueryString(m_display, EGL_EXTENSIONS);
	m_hasModifiers = HasExtension(eglExtensions, "EGL_EXT_image_dma_buf_import_modifiers");
	m_createImage = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
	m_destroyImage = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
	if (!HasExtension(eglExtensions, "EGL_EXT_image_dma_buf_import") || !HasExtension(eglExtensions, "EGL_KHR_surfaceless_context") ||
	    !m_createImage || !m_destroyImage) {
		LOGERROR("gpurotation: %s: egl can't import DMA-BUFs or has no surfaceless context", __FUNCTION__);
		Exit();
		return false;
	}

	const EGLint configAttribs[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE };
	const EGLint contextAttribs[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	EGLConfig config;
	EGLint numConfigs = 0;
	if (!eglBindAPI(EGL_OPENGL_ES_API) || !eglChooseConfig(m_display, configAttribs, &config, 1, &numConfigs) || numConfigs < 1 ||
	    (m_context = eglCreateContext(m_display, config, EGL_NO_CONTEXT, contextAttribs)) == EGL_NO_CONTEXT ||
	    !eglMakeCurrent(m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, m_context)) {
		LOGERROR("gpurotation: %s: no egl context (0x%x)", __FUNCTION__, eglGetError());
		Exit();
		return false;
	}

	const char *glExtensions = (const char *)glGetString(GL_EXTENSIONS);
	m_imageTargetTexture = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
	m_imageTargetRenderbuffer = (PFNGLEGLIMAGETARGETRENDERBUFFERSTORAGEOESPROC)eglGetProcAddress("glEGLImageTargetRenderbufferStorageOES");
	if (!HasExtension(glExtensions, "GL_OES_EGL_image_external") || !HasExtension(glExtensions, "GL_OES_EGL_image") ||
	    !m_imageTargetTexture || !m_imageTargetRenderbuffer) {
		LOGERROR("gpurotation: %s: gles can't use egl images", __FUNCTION__);
		Exit();
		return false;
	}

	GLuint vertexShader = CompileShader(GL_VERTEX_SHADER, VERTEX_SHADER);
	GLuint fragmentShader = CompileShader(GL_FRAGMENT_SHADER, FRAGMENT_SHADER);
	if (vertexShader && fragmentShader) {
		m_program = glCreateProgram();
		glAttachShader(m_program, vertexShader);
		glAttachShader(m_program, fragmentShader);
		glLinkProgram(m_program);
	}
	glDeleteShader(vertexShader);
	glDeleteShader(fragmentShader);

	GLint linked = 0;
	if (m_program)
		glGetProgramiv(m_program, GL_LINK_STATUS, &linked);
	if (!linked) {
		LOGERROR("gpurotation: %s: can't link the shaders", __FUNCTION__);
		Exit();
		return false;
	}

	m_posAttrib = glGetAttribLocation(m_program, "pos");
	m_texAttrib = glGetAttribLocation(m_program, "tex");
	glUseProgram(m_program);
	glUniform1i(glGetUniformLocation(m_program, "frame"), 0);

	glGenTextures(1, &m_texture);
	glBindTexture(GL_TEXTURE_EXTERNAL_OES, m_texture);
	glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

	const char *renderer = (const char *)glGetString(GL_RENDERER);
	LOGINFO("gpurotation: %s: %s rotates the videos", __FUNCTION__, renderer ? renderer : "the gpu");
	eglMakeCurrent(m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);

	return true;
}

/**
 * Free the output buffers, EGL and OpenGL/ES
 */
void cGpuRotation::Exit(void)
{
	if (m_context != EGL_NO_CONTEXT) {
		eglMakeCurrent(m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, m_context);
		for (sOutput &out : m_outputs)
			DestroyOutput(&out);
		if (m_texture)
			glDeleteTextures(1, &m_texture);
		if (m_program)
			glDeleteProgram(m_program);
		eglMakeCurrent(m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
		eglDestroyContext(m_display, m_context);
	}
	m_texture = 0;
	m_program = 0;
	m_context = EGL_NO_CONTEXT;

	if (m_display != EGL_NO_DISPLAY)
		eglTerminate(m_display);
	m_display = EGL_NO_DISPLAY;

	if (m_pGbm)
		gbm_device_destroy(m_pGbm);
	m_pGbm = nullptr;
}

/**
 * Create an output buffer (with the context current)
 *
 * @retval false     the buffer can't be created
 */
bool cGpuRotation::CreateOutput(sOutput *out, int width, int height)
{
	out->bo = gbm_bo_create(m_pGbm, width, height, GBM_FORMAT_XRGB8888, GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
	if (!out->bo) {
		LOGERROR("gpurotation: %s: can't create a %dx%d buffer", __FUNCTION__, width, height);
		return false;
	}

	out->fd = gbm_bo_get_fd(out->bo);
	out->pitch = gbm_bo_get_stride(out->bo);
	out->width = width;
	out->height = height;

	std::vector<EGLint> attribs = {
		EGL_WIDTH, width,
		EGL_HEIGHT, height,
		EGL_LINUX_DRM_FOURCC_EXT, DRM_FORMAT_XRGB8888,
		EGL_DMA_BUF_PLANE0_FD_EXT, out->fd,
		EGL_DMA_BUF_PLANE0_OFFSET_EXT, 0,
		EGL_DMA_BUF_PLANE0_PITCH_EXT, (EGLint)out->pitch,
	};
	if (m_hasModifiers) {
		attribs.insert(attribs.end(), { EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, (EGLint)(DRM_FORMAT_MOD_LINEAR & 0xffffffff),
		                                EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, (EGLint)(DRM_FORMAT_MOD_LINEAR >> 32) });
	}
	attribs.push_back(EGL_NONE);

	if (out->fd >= 0)
		out->image = m_createImage(m_display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attribs.data());

	if (out->image != EGL_NO_IMAGE_KHR) {
		glGenRenderbuffers(1, &out->renderbuffer);
		glBindRenderbuffer(GL_RENDERBUFFER, out->renderbuffer);
		m_imageTargetRenderbuffer(GL_RENDERBUFFER, out->image);
		glGenFramebuffers(1, &out->framebuffer);
		glBindFramebuffer(GL_FRAMEBUFFER, out->framebuffer);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, out->renderbuffer);
		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE)
			return true;
	}

	LOGERROR("gpurotation: %s: can't render into the %dx%d buffer", __FUNCTION__, width, height);
	DestroyOutput(out);
	return false;
}

/**
 * Destroy an output buffer (with the context current)
 */
void cGpuRotation::DestroyOutput(sOutput *out)
{
	if (out->framebuffer)
		glDeleteFramebuffers(1, &out->framebuffer);
	if (out->renderbuffer)
		glDeleteRenderbuffers(1, &out->renderbuffer);
	if (out->image != EGL_NO_IMAGE_KHR)
		m_destroyImage(m_display, out->image);
	if (out->fd >= 0)
		close(out->fd);
	if (out->bo)
		gbm_bo_destroy(out->bo);

	out->framebuffer = 0;
	out->renderbuffer = 0;
	out->image = EGL_NO_IMAGE_KHR;
	out->fd = -1;
	out->bo = nullptr;
	out->width = 0;
	out->height = 0;
}

/**
 * Get a free output buffer of a size (with the context current)
 *
 * Waits a moment, until the renderer releases a buffer. The wait is short,
 * because the state machine may halt the renderer.
 *
 * @return           the buffer (nullptr, if none is free)
 */
cGpuRotation::sOutput *cGpuRotation::GetOutput(int width, int height)
{
	std::unique_lock<std::mutex> lock(m_mutex);
	sOutput *out = nullptr;

	m_released.wait_for(lock, std::chrono::milliseconds(100), [&] {
		out = nullptr;
		for (sOutput &o : m_outputs) {
			if (!o.busy && (!out || (o.width == width && o.height == height)))
				out = &o;
		}
		return out != nullptr;
	});

	if (!out)
		return nullptr;

	// the buffer is busy now, the renderer only marks it free
	out->busy = true;
	lock.unlock();

	if (out->bo && (out->width != width || out->height != height))
		DestroyOutput(out);
	if (!out->bo && !CreateOutput(out, width, height)) {
		std::lock_guard<std::mutex> relock(m_mutex);
		out->busy = false;
		return nullptr;
	}

	return out;
}

/**
 * Mark an output buffer free (av_buffer free callback of a rotated frame)
 *
 * @param opaque     the output buffer
 * @param data       the drm frame descriptor
 */
void cGpuRotation::ReleaseOutput(void *opaque, uint8_t *data)
{
	sOutput *out = static_cast<sOutput *>(opaque);
	av_free(data);

	std::lock_guard<std::mutex> lock(out->owner->m_mutex);
	out->busy = false;
	out->owner->m_released.notify_one();
}

/**
 * Import a DRM_PRIME frame as an EGL image (with the context current)
 *
 * @return           the image (EGL_NO_IMAGE_KHR, if it can't be imported)
 */
EGLImageKHR cGpuRotation::ImportFrame(const AVFrame *frame)
{
	const AVDRMFrameDescriptor *desc = reinterpret_cast<const AVDRMFrameDescriptor *>(frame->data[0]);
	if (!desc || desc->nb_layers != 1 || desc->layers[0].nb_planes > 3)
		return EGL_NO_IMAGE_KHR;

	static const EGLint PLANE_ATTRIBS[3][5] = {
		{ EGL_DMA_BUF_PLANE0_FD_EXT, EGL_DMA_BUF_PLANE0_OFFSET_EXT, EGL_DMA_BUF_PLANE0_PITCH_EXT,
		  EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT },
		{ EGL_DMA_BUF_PLANE1_FD_EXT, EGL_DMA_BUF_PLANE1_OFFSET_EXT, EGL_DMA_BUF_PLANE1_PITCH_EXT,
		  EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT },
		{ EGL_DMA_BUF_PLANE2_FD_EXT, EGL_DMA_BUF_PLANE2_OFFSET_EXT, EGL_DMA_BUF_PLANE2_PITCH_EXT,
		  EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT },
	};

	const AVDRMLayerDescriptor &layer = desc->layers[0];
	std::vector<EGLint> attribs = {
		EGL_WIDTH, frame->width,
		EGL_HEIGHT, frame->height,
		EGL_LINUX_DRM_FOURCC_EXT, (EGLint)layer.format,
		EGL_YUV_COLOR_SPACE_HINT_EXT, frame->colorspace == AVCOL_SPC_BT2020_NCL ? EGL_ITU_REC2020_EXT :
		                              frame->colorspace == AVCOL_SPC_BT709 || (frame->colorspace == AVCOL_SPC_UNSPECIFIED && frame->height > 576) ?
		                              EGL_ITU_REC709_EXT : EGL_ITU_REC601_EXT,
		EGL_SAMPLE_RANGE_HINT_EXT, frame->color_range == AVCOL_RANGE_JPEG ? EGL_YUV_FULL_RANGE_EXT : EGL_YUV_NARROW_RANGE_EXT,
	};

	for (int i = 0; i < layer.nb_planes; i++) {
		const AVDRMObjectDescriptor &object = desc->objects[layer.planes[i].object_index];
		attribs.insert(attribs.end(), { PLANE_ATTRIBS[i][0], object.fd,
		                                PLANE_ATTRIBS[i][1], (EGLint)layer.planes[i].offset,
		                                PLANE_ATTRIBS[i][2], (EGLint)layer.planes[i].pitch });

		// without the modifier extension, only an implicit layout can be imported
		if (object.format_modifier != DRM_FORMAT_MOD_INVALID && object.format_modifier != DRM_FORMAT_MOD_LINEAR && !m_hasModifiers)
			return EGL_NO_IMAGE_KHR;
		if (m_hasModifiers && object.format_modifier != DRM_FORMAT_MOD_INVALID) {
			attribs.insert(attribs.end(), { PLANE_ATTRIBS[i][3], (EGLint)(object.format_modifier & 0xffffffff),
			                                PLANE_ATTRIBS[i][4], (EGLint)(object.format_modifier >> 32) });
		}
	}
	attribs.push_back(EGL_NONE);

	return m_createImage(m_display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attribs.data());
}

/**
 * Draw the imported frame rotated into an output buffer (with the context current)
 *
 * The first line of a buffer is GL's y = -1, of the frame t = 0 (both are the
 * top of the picture).
 *
 * @retval false     the drawing failed
 */
bool cGpuRotation::Draw(EGLImageKHR image, sOutput *out, int rotation)
{
	static const GLfloat POS[] = { -1, -1, 1, -1, -1, 1, 1, 1 };

	// the texture coordinates (s, t) of the output corners (u, v): top left, top right, bottom left, bottom right
	GLfloat tex[8];
	static const GLfloat CORNERS[] = { 0, 0, 1, 0, 0, 1, 1, 1 };
	for (int i = 0; i < 4; i++) {
		GLfloat u = CORNERS[2 * i], v = CORNERS[2 * i + 1];
		switch (rotation) {
			case 90:  tex[2 * i] = v;     tex[2 * i + 1] = 1 - u; break;
			case 180: tex[2 * i] = 1 - u; tex[2 * i + 1] = 1 - v; break;
			default:  tex[2 * i] = 1 - v; tex[2 * i + 1] = u;     break;
		}
	}

	glBindFramebuffer(GL_FRAMEBUFFER, out->framebuffer);
	glViewport(0, 0, out->width, out->height);
	glUseProgram(m_program);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_EXTERNAL_OES, m_texture);
	m_imageTargetTexture(GL_TEXTURE_EXTERNAL_OES, image);

	glVertexAttribPointer(m_posAttrib, 2, GL_FLOAT, GL_FALSE, 0, POS);
	glVertexAttribPointer(m_texAttrib, 2, GL_FLOAT, GL_FALSE, 0, tex);
	glEnableVertexAttribArray(m_posAttrib);
	glEnableVertexAttribArray(m_texAttrib);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

	// the plane shows the buffer, when the gpu finished it
	glFinish();

	GLenum err = glGetError();
	if (err != GL_NO_ERROR) {
		LOGERROR("gpurotation: %s: drawing failed (0x%x)", __FUNCTION__, err);
		return false;
	}

	return true;
}

/**
 * Rotate a frame
 *
 * The rotated frame fits into the display (the plane scales it up) and has square pixels.
 *
 * @param frame      the decoded frame
 * @param maxWidth   width of the display (0: MAX_SIZE)
 * @param maxHeight  height of the display (0: MAX_SIZE)
 * @return           the rotated frame (the given one is freed), or the given frame,
 *                   if it isn't rotated
 */
AVFrame *cGpuRotation::Process(AVFrame *frame, int maxWidth, int maxHeight)
{
	int rotation = m_rotation;
	if (!rotation || frame->format != AV_PIX_FMT_DRM_PRIME || frame->width <= 0 || frame->height <= 0)
		return frame;

	std::lock_guard<std::mutex> processLock(m_processMutex);

	if (!m_initDone) {
		m_initDone = true;
		m_ready = Init();
	}
	if (!m_ready)
		return frame;

	double sar = frame->sample_aspect_ratio.num > 0 && frame->sample_aspect_ratio.den > 0 ? av_q2d(frame->sample_aspect_ratio) : 1.0;
	double width = frame->width * sar;
	double height = frame->height;
	if (rotation != 180)
		std::swap(width, height);
	double scale = std::min({ 1.0, (maxWidth > 0 ? maxWidth : MAX_SIZE) / width, (maxHeight > 0 ? maxHeight : MAX_SIZE) / height });
	int outWidth = std::max(2, (int)lround(width * scale) & ~1);
	int outHeight = std::max(2, (int)lround(height * scale) & ~1);

	eglMakeCurrent(m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, m_context);

	sOutput *out = GetOutput(outWidth, outHeight);
	EGLImageKHR image = out ? ImportFrame(frame) : EGL_NO_IMAGE_KHR;
	bool drawn = image != EGL_NO_IMAGE_KHR && Draw(image, out, rotation);

	if (image != EGL_NO_IMAGE_KHR)
		m_destroyImage(m_display, image);
	else if (out && !m_importFailed) {
		const AVDRMFrameDescriptor *desc = reinterpret_cast<const AVDRMFrameDescriptor *>(frame->data[0]);
		LOGERROR("gpurotation: %s: the gpu can't import the frame (%4.4s, modifier 0x%" PRIx64 "), it isn't rotated", __FUNCTION__,
			desc ? (const char *)&desc->layers[0].format : "????", desc ? desc->objects[0].format_modifier : 0);
		m_importFailed = true;
	}

	eglMakeCurrent(m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);

	if (!drawn) {
		if (out) {
			std::lock_guard<std::mutex> lock(m_mutex);
			out->busy = false;
		}
		return frame;
	}

	AVDRMFrameDescriptor *desc = static_cast<AVDRMFrameDescriptor *>(av_mallocz(sizeof(AVDRMFrameDescriptor)));
	AVFrame *rotated = av_frame_alloc();
	if (!desc || !rotated) {
		av_free(desc);
		av_frame_free(&rotated);
		std::lock_guard<std::mutex> lock(m_mutex);
		out->busy = false;
		return frame;
	}

	desc->nb_objects = 1;
	desc->objects[0].fd = out->fd;
	desc->objects[0].size = (size_t)out->pitch * out->height;
	desc->objects[0].format_modifier = DRM_FORMAT_MOD_LINEAR;
	desc->nb_layers = 1;
	desc->layers[0].format = DRM_FORMAT_XRGB8888;
	desc->layers[0].nb_planes = 1;
	desc->layers[0].planes[0].object_index = 0;
	desc->layers[0].planes[0].offset = 0;
	desc->layers[0].planes[0].pitch = out->pitch;

	av_frame_copy_props(rotated, frame);
	av_frame_remove_side_data(rotated, AV_FRAME_DATA_DISPLAYMATRIX);
#if LIBAVUTIL_VERSION_INT < AV_VERSION_INT(58,7,100)
	rotated->interlaced_frame = 0;
#else
	rotated->flags &= ~AV_FRAME_FLAG_INTERLACED;
#endif
	rotated->format = AV_PIX_FMT_DRM_PRIME;
	rotated->width = outWidth;
	rotated->height = outHeight;
	rotated->sample_aspect_ratio = { 1, 1 };
	rotated->data[0] = reinterpret_cast<uint8_t *>(desc);
	rotated->buf[0] = av_buffer_create(reinterpret_cast<uint8_t *>(desc), sizeof(*desc), ReleaseOutput, out, AV_BUFFER_FLAG_READONLY);
	if (!rotated->buf[0]) {
		av_free(desc);
		av_frame_free(&rotated);
		std::lock_guard<std::mutex> lock(m_mutex);
		out->busy = false;
		return frame;
	}

	av_frame_free(&frame);
	return rotated;
}
