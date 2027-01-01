DRMDevice
=========

An output plugin for VDR using DRM/KMS and hardware accelerated multimedia APIs
(https://github.com/rellla/vdr-plugin-drmdevice)


Features
--------
- Hardware accelerated video decoding (depending on hardware and FFmpeg support)
  - MPEG2
  - H.264
  - HEVC (10bit)
- Hardware accelerated video deinterlacing (depending on hardware and FFmpeg support)
- Software fallback for decoding and deinterlacing
- Optional GPU accelerated OSD composing (OpenGL/ES)
- Audio decoding with FFmpeg and output with ALSA (PCM)
- Audio passthrough support (AC-3, E-AC-3, DTS, TrueHD, DTS-HD), optionally
  with the formats reported by the HDMI sink
- AC-3 encoding of multichannel audio for receivers, which only decode AC-3
  (optional)
- Audio processing options (dialogue boost, equalizer, normalization, compression, downmix)
- Adjustable replay speed
- UHD support
- HDR display support
- Auto-switch display mode to video source (optional)
- Zoom levels to crop black bars of the broadcast
- Picture-in-picture support (depending on hardware)
- Integrated mediaplayer with playlists
- Grabbing support - video, osd and pip - mpeg2, h264, hevc (8/10bit)
- Detach/Attach support (release display, audio and GPU resources, but keep VDR running)
- Support for the zapcache plugin (channel switch with the buffered packets of pre-tuned channels)
- Services for other plugins (image for ambient lighting, replay speed)
- Output for the dvd plugin (incl. LPCM audio)
- Test picture (geometry, colours, levels and resolution of the display)
- Statistics overlay
- Many adjustable (expert) settings via setup menu


Supported Hardware
------------------
In general, any device that provides a DRM/KMS output and is supported by FFmpeg should work.
This is true for most of the devices, which LibreELEC supports.

Current development happens on a **Raspberry Pi 4** and a **Radxa Rock 4B Plus (RK3399)**.

|                     | 576i MPEG2 | 720p H.264 | 1080i H.264 | 1080p HEVC |
| ------------------- | ---------- | ---------- | ----------- | ---------- |
| Allwinner (H6)      | ✅         | ✅         | ✅          | ✅         |
| Amlogic (Odroid N2) | ✅         | ✅         | ✅          | ✅         |
| Raspberry Pi 2      | ❌         | SW         | SW          | SW         |
| Raspberry Pi 3      | Not tested | Not tested | Not tested  | Not tested |
| Raspberry Pi 4      | SW         | ✅         | ✅          | ✅         |
| Raspberry Pi 5      | SW         | SW         | SW          | ✅         |
| Rockchip RK3399     | ✅         | ✅         | ✅          | ✅         |
| Rockchip RK3399T    | ✅         | ✅         | ✅          | ✅         |
| Rockchip RK3568B2   | ✅         | ✅         | ✅          | ✅         |

✅= Hardware decoding  
SW = Device does not support hardware decoding. Software decoding is used.  
❌= Device supports hardware decoding, but it is not implemented in this plugin.  


Why do we need another output device version?
---------------------------------------------
This is a continuation of [softhddevice-drm-gles](https://github.com/rellla/vdr-plugin-softhddevice-drm-gles.git).
In October 2026 softhddevice-drm-gles was renamed to drmdevice, its files and classes were
renamed, too, without any functional changes.
The original softhddevice-drm-gles was basically a fork of https://github.com/zillevdr/vdr-plugin-softhddevice-drm.git but has received major rewrites over the time.

The target of this version are embedded devices, see supported hardware.

As a principle, this output device version is only dealing with mainline versions and standards,
which means you can (and have to) use mainline (or to be mainlined) kernel, FFmpeg and mesa version.
This code does not work with vendor provided software or even closed source binaries.

www.LibreELEC.tv is a good source to look for what is possible with mainlined media related software.
In the LibreELEC project you can find at least patches for all the software, even if some piece of code
isn't able to be mainlined or simply not already there. Because LibreELEC is a distribution to run
Kodi on, you'll find everything you need.


How does it internally work?
----------------------------
- FFmpeg for video decoding and deinterlacing
- ALSA for audio output
- Kernel mode setting with DRM (zero-copy)
- OSD rendering with OpenGL/ES

Video decoding is done with FFmpeg. If your hardware has some hardware decoder
and/or deinterlacer which is supported by FFmpeg, the video is hardware decoded
(depending on the codec), otherwise software decoding/ deinterlacing is done.
For software deinterlacing FFmpeg's bwdif (Bob Weaver Deinterlacing Filter) is
used. This is the highest quality software deinterlacer available in FFmpeg.
The OSD is either composed with OpenGL/ES or with CPU (see below).
Both, video and OSD are rendered directly on separate drm planes with kms.
When the video is hardware decoded, we don't need much CPU, because everything is done
with a zero-copy approach. That's the same for OpenGL/ES OSD.
Audio decoding is done with FFmpeg, too, the audio output is handled by ALSA.

See the [developer page](DEVELOPER/README.md) for helpful descriptions, graphs and diagrams
of VDR and drmdevice internals to see how things work together.

A doxygen documentation is available [here](https://rellla.github.io/vdr-plugin-drmdevice/)
and is updated on every commit automatically.


Known Bugs/ TODO
----------------
- rpi avcodec_flush_buffers is broken in [rpi-ffmpeg](https://github.com/jc-kynesim/rpi-ffmpeg) (used in LibreELEC), use a workaround for now
- see https://github.com/rellla/vdr-plugin-drmdevice/issues


Requirements
------------

- VDR (version >= 2.4)

	Video Disk Recorder - turns a pc into a powerful set top box
	for DVB (http://www.tvdr.de/).

- FFmpeg (version >= 5.1)

	Depending on upstreaming efforts a patched FFmpeg version may be needed to take advantage of
	hardware accelerated decoding and deinterlacing (see below).

- Kernel

	Depending on upstreaming efforts a patched kernel may be needed (WIP LE version)

	Have a look at https://github.com/LibreELEC/LibreELEC.tv/tree/master/packages/linux
	and choose the linux source and patches which matches your platform.
	Some of the needed patches have not yet been upstreamed, so you probably need to build the kernel on your own.
	LibreELEC supports Rockchip, Allwinner, Raspberry Pi and Amlogic.
	Have a look at https://github.com/LibreELEC/LibreELEC.tv/tree/master/projects to find platform
	specific patches.

- alsa-lib

	Advanced Linux Sound Architecture Library
	http://www.alsa-project.org

- OpenGL/ES support (optional):

	- gles2 (Mesa)
	- egl (Mesa)
	- gbm (Mesa)
	- freetype2
	- glm - OpenGL Mathematics (GLM)


Installation
------------
The plugin is built like any other VDR plugin, either in the PLUGINS/src directory of the
VDR source tree or against an installed VDR (found with pkg-config, or set VDRDIR to the
directory of the VDR source with its vdr.pc):

	git clone https://github.com/rellla/vdr-plugin-drmdevice.git
	cd vdr-plugin-drmdevice
	make
	make install

The build needs the development files of alsa-lib, libavcodec, libavfilter, libavformat,
libavutil, libswresample, libswscale and libdrm (found with pkg-config). The OpenGL/ES OSD additionally
needs gles2, egl, gbm, freetype2 and glm. It is built automatically, if gles2, egl and gbm
are found, "GLES=0 make" builds without it (see OpenGL/ES). With OpenGL/ES, the GPU rotates the
videos of mobile phones in the mediaplayer.

Further make targets:

	make test      build and run the unit tests (needs Catch2 v3)
	make srcdoc    create the source documentation with doxygen (in srcdoc/)

Start VDR with the plugin, e.g. with the display resolution as argument (see Commandline Arguments):

	vdr -P"drmdevice -d 1920x1080@50"


Commandline Arguments
---------------------
Use vdr -h to see the command line arguments supported by the plugin.
All command line arguments are optional. The plugin tries to set suitable default values.

	-a arg     audio device (e.g. hw:0,1)
	-c arg     audio mixer channel name (e.g. PCM)
	-o arg     drm device (e.g. /dev/dri/card0)
	-x arg     drm connector name (e.g. HDMI-A-1)
	-d arg     display resolution (e.g. 1920x1080@50)
	-g arg     osd (rendering) resolution (e.g. 1920x1080)
	-D         start plugin in detached state
	-w workaround:
	        disable-ogl-osd (to disable HW accelerated OSD, ignored without OpenGL/ES support)
	        disable-pip     (to force disabling the pip feature)


Setup: Environment Variables
----------------------------
Environment values have a higher priority than command line arguments.

	ALSA_DEVICE=default
		ALSA PCM device name (without it and without -a, the plugin
		searches for a device, the hdmi: devices first)
	ALSA_MIXER=default
		ALSA control device name
	ALSA_MIXER_CHANNEL=PCM
		ALSA control channel name


Setup: /etc/vdr/setup.conf
--------------------------
The values are grouped like the sections of the setup menu.

### General

	drmdevice.MainMenuEntry = 0
		entry of the plugin in VDR's main menu
		0 = "DRMDevice" selects the mediaplayer or the functions (default)
		1 = "Mediaplayer" opens the mediaplayer
		2 = "DRMDevice" opens the functions (zoom, audio, statistics, detach, pip)
		3 = hidden
		The former HideMainMenuEntry = 1 is read as 3.

	drmdevice.ReplaySpeed = 100
		50 - 200 = tempo of a replay in % (100 = normal)
		Recordings (and the mediaplayer) are played faster or slower, the live
		picture isn't changed. The audio keeps its pitch, the video drops (or
		repeats) frames, e.g. every 20th frame with 105%. Audio, which is passed
		through otherwise, is decoded and encoded to AC-3 again (if AC-3 is
		passed through), so the receiver still gets a bitstream. The tempo is
		normal during trick speed and in the last 10 seconds of a replay, so the
		replay of a running recording doesn't stall at the live picture.
		The tempo can be changed with SVDRP SPED or with the key macros
		"@drmdevice Yellow 2" (+5%) and "@drmdevice Yellow 3" (-5%) on the
		keys User0 - User9 (see Keymacros). This isn't stored, the setup value
		is the default at startup. A running replay of a recording starts
		again at the current position (like a short jump), so the new tempo
		applies at once.

### Video

	drmdevice.VideoEnableHDR = 2
		0 = disable HDR, 1 = enable HDR,
		2 = automatic: the HDR output metadata is only sent, if the TV reports HDR in
		    its EDID, a video with a transfer function (PQ or HLG), which the TV
		    doesn't report, is output as SDR

	drmdevice.VideoDisplayModeLive = 0
	drmdevice.VideoDisplayModeReplay = 0
	drmdevice.VideoDisplayModeMediaplayer = 0
		display mode of the live view, a replay (also of other plugins) and the
		mediaplayer of the plugin (the former drmdevice.VideoDisplayMode sets all)
		0  = use the display mode, which was either set by command line or
		     autodetected at plugin start
		1  = display mode follows video resolution (width, height, refresh rate)
		     If the output device offers a display mode, that *exactly* matches
		     the video mode in terms of width - height - refresh rate, choose
		     that one. An interlaced stream is deinterlaced, e.g. a 1920x1080i
		     stream with 25 frames per second chooses 1920x1080@50. Without the
		     exact refresh rate, a rate, which differs by less than 0.5%, is chosen
		     (e.g. 24 Hz for 23.976 fps). A progressive video without a mode of its
		     size (e.g. a 1920x816 movie) chooses the default size with its refresh
		     rate (e.g. 1920x1080@23.98 or 1920x1080@24), if available.
		     Caveat: A 576i video stream will always be mapped to default mode.
		2  = display mode follows video resolution respecting interlaced modes
		     (width, height, refresh rate, interlaced flag)
		     Same as above, but now the display also chooses an interlaced mode
		     for interlaced input (576i only with drmdevice.VideoSdAs1080i) if available, e.g. a
		     1920x1080i stream with 25 frames per second chooses 1920x1080i@25
		     (interlaced modes halve the refresh rate in the description).
		3  = display mode follows only interlaced video like 2, otherwise (a
		     progressive video, or no interlaced mode is available) the display
		     mode of 0 is used, e.g. 1920x1080i@25 for 1080i and the default
		     3840x2160@50 for 720p, 1080p and 2160p
		The setup menu also offers the modes of the display for a manual selection,
		which isn't stored. If the osd plane can't scale (e.g. on some windows of
		a rockchip display controller), the osd is created anew in the size of a
		new display mode, a fixed osd resolution (-g) is replaced by it.

	drmdevice.VideoSdAs1080i = 0
		1 = 576i MPEG-2 is output as 1080i, if the display mode follows
		    interlaced video (2 or 3, see above): it is decoded in software and
		    scaled to 1080 lines field by field, so the display deinterlaces it
		    and the display mode stays at 1920x1080i like with HD channels
		0 = 576i is deinterlaced (default)
		The setup menu shows the setting only with such a display mode.

	drmdevice.VideoOsdFollowsDisplayMode = 0
		1 = the osd is created anew in the size of a new display mode, if the
		    display mode follows the video (1, 2 or 3, see above), so it stays
		    sharp, e.g. in a 1280x720 display mode (not with a fixed osd
		    resolution -g)
		0 = the osd keeps its size and is scaled to the display mode (default)
		The setup menu shows the setting only with such a display mode.

	drmdevice.ZoomLevel1 = 344
	drmdevice.ZoomLevel2 = 125
	drmdevice.ZoomLevel3 = 333
	drmdevice.ZoomLevel4 = 0
	drmdevice.ZoomLevel5 = 0
		0 - 499 = zoom-in factor of the zoom level in 1/10 % (0 = level disabled)
		The zoom magnifies the picture on the screen to crop black bars, which
		are part of the broadcast. The aspect ratio is kept and the parts
		beyond the screen are cropped: A picture, which fills the width of the
		screen, is cropped off all sides. A picture with a pillarbox (e.g. 4:3
		on 16:9) grows to the width of the screen first and is only cropped at
		the top and the bottom. The defaults fill a 16:9 screen with a 2.39:1
		(+34.4%) and a 2.00:1 (+12.5%) picture and with a 16:9 picture, which is
		letterboxed in 4:3 (+33.3%, e.g. old recordings).
		The active zoom level is reset with every channel switch and replay
		start and isn't stored. Select it in the functions menu of the plugin
		("Next zoom level" or a level of "Select zoom level"), with the key
		macros (see Keymacros), with SVDRP ZOOM or with the Blue key during a
		replay of the mediaplayer.

	drmdevice.VideoChannelSwitchMode = 0
		0 = fast channel switch is disabled
		1 = enable fast channel switch: video is presented immediately as a still-picture
		2 = enable fast channel switch: video is presented immediately as a still-picture and audio starts as soon as possible
		The zapcache plugin (vdr-plugin-zapcache) tunes the neighbour channels
		ahead and buffers them, a channel switch to them starts with the buffered
		packets since an I-frame (see Services). In mode 2 the video of such a
		switch starts with the heard audio, the frames before are skipped (a
		switch without the buffer doesn't skip frames).

	drmdevice.VideoKeepLastFrame = 0
		1 = the last picture of the live view stays on the screen at a channel
		    switch, until the new channel shows its first picture, however long
		    the switch takes (a radio channel shows black, as soon as its audio
		    starts)
		0 = black at a channel switch (default)
		The end of a replay and a detach show black. If the decoder of the new
		channel can't be opened, while the last picture is held (e.g. a hardware
		decoder with only one instance), the picture is released (black) and the
		decoder is opened again.

### Audio

	drmdevice.AudioSoftvol = 0
		0 = off, use hardware volume control
		1 = on, use software volume control

	drmdevice.AudioDownmix = 0
		0 = none, 1 = downmix
		Use FFmpeg downmix of multichannel audio to stereo (decoded audio, not
		passthrough).

	drmdevice.AudioPassthrough = 0
		0 = none, 4 = AC-3, 8 = E-AC-3, 16 = DTS, 32 = TrueHD, 64 = DTS-HD,
		128 = automatic

		For AC-3/E-AC-3/DTS/TrueHD/DTS-HD the passthrough device is used and the
		audio stream is passed undecoded to the output device.
		Add the values above: e.g. 12 = AC-3 + E-AC-3
		negating the value disables passthrough but remembers the setting
		automatic (128, "Passthrough: automatic" in the setup menu): the codecs
		are taken from the ELD of the HDMI sink (TV or AV receiver), which
		tells the formats the sink can decode. The other codec bits are
		ignored. The ELD is read again with every codec change and channel
		switch, so a receiver, which is switched on later, is recognized.
		Without an ELD (e.g. no HDMI device or the sink is off), the audio is
		decoded. If the ELD is wrong (e.g. an AV receiver behind a TV, which
		only reports its own formats), use the manual selection.
		The passthrough can be switched on and off in the functions menu of
		the plugin, with the key macro "@drmdevice Yellow 1" or with SVDRP
		PASS. This isn't stored, the setup value is the default at startup.
		TrueHD and DTS-HD Master Audio need a device with 8 channels and 192kHz
		(HDMI), DTS-HD High Resolution Audio needs 192kHz. DTS-HD is only
		recognized by the mediaplayer, otherwise (and if the device doesn't
		offer the format) only the DTS core is passed through with DTS enabled.

	drmdevice.AudioAc3Encode = 0
		0 = off, 1 = encode multichannel audio to AC-3 and pass it through
		Decoded audio with more than 2 channels (e.g. AAC, E-AC-3 or DTS, which
		isn't passed through) is encoded to AC-3 5.1 with 640 kbit/s, if AC-3
		is passed through (enabled or reported by the HDMI sink). This is for
		receivers, which only decode AC-3 (e.g. via S/PDIF or the ARC of a TV).
		The volume and the audio filters (equalizer, normalize, compression)
		aren't applied to the encoded audio. Encoded AC-3 and E-AC-3 keep their
		dialogue level (dialnorm) and dynamics, so the volume is the same as
		with a passthrough. FFmpeg needs the AC-3 encoder.

	drmdevice.AudioDisableAutoAES = 0
		0 = default: append the AES parameters (IEC 60958 channel status) to
		    the passthrough device (e.g. the non-audio flag and the sample rate,
		    as required by most receivers). A device, which doesn't accept
		    AES parameters, is used without them.
		1 = don't append the AES parameters
		(replaces AudioAutoAES, which was disabled by default)

	drmdevice.AudioDelay = 0
		-1000 - 1000 ms
		+n delays the audio, -n delays the video

	drmdevice.AudioPassthroughDelay = 0
		-1000 - 1000 ms
		added to AudioDelay, while the audio is passed through
		(a receiver often needs more time to decode the passed through audio)

	drmdevice.AudioNormalize = 0
		0 = off, 1 = enable audio normalize

	drmdevice.AudioMaxNormalize = 0
		0 - 10000 = maximal volume factor/1000 of the normalize filter

	drmdevice.AudioCompression = 0
		0 = off, 1 = enable audio compression

	drmdevice.AudioMaxCompression = 0
		0 - 10000 = maximal volume factor/1000 of the compression filter

	drmdevice.AudioStereoDescent = 0
		0 - 1000 = reduce volume level (/1000) for stereo sources

	drmdevice.AudioDialogBoost = 0
		0 = off, 1 - 12 = make the dialogue clearer by n dB
		The dialogue of a multichannel mix is mainly in the front centre
		channel. All other channels are lowered by n dB, so nothing clips.
		It works for decoded audio (also with a downmix to stereo or encoded
		to AC-3 again), not for audio without a centre channel (e.g. stereo)
		and not for passthrough.

	drmdevice.AudioEq = 0
		0 = Equalizer disabled
		1 = Equalizer enabled

	drmdevice.AudioEqBand[01b..18b] = 0
		-15 - 1 = gain of the band (see Setup menu): 0 = unchanged, every step
		below lowers it by 5% (-15 = 25%), 1 = 150%

### Mediaplayer

	drmdevice.MediaplayerSlideshowSeconds = 5
		1 - 300 = time in s, after which the slideshow shows the next picture

	drmdevice.MediaplayerSortByDate = 0
		0 = the file menu is sorted by name, 1 = by date, newest first
		(switched with the key 0 in the file menu)

	drmdevice.MediaplayerRandom = 0
		1 = the playlists are played in random order
		(switched with the key 2 or Red in the playlist)

	drmdevice.MediaplayerRepeat = 0
		0 = off, 1 = the playlists start again, 2 = the entry is played again
		(switched with the key 5 or Blue in the playlist)

	drmdevice.MediaplayerRotateVideos = 1
		1 = a video with a rotation (e.g. of a mobile phone) is turned upright
		by the GPU (only with OpenGL/ES, switched with the key 8 during the
		playback of a video)

	drmdevice.MediaplayerAnimatedThumbnails = 0
		1 = the selected video of the overview shows 8 frames of 10% to 80% of
		its duration in turn

### Picture-in-picture

	drmdevice.PipScalePercent = 25
		10 - 100 = scale factor for pip (%)

	drmdevice.PipLeftPercent = 100
		0 - 100 = video left (%)
		0 = left aligned, 100 = right aligned

	drmdevice.PipTopPercent = 0
		0 - 100 = video top (%)
		0 = top aligned, 100 = bottom aligned

	drmdevice.PipUseAlt = 0
		0 = use standard (Pip*) position
		1 = use alternative (PipAlt*) position

	drmdevice.PipAltScalePercent = 25
		10 - 100 = scale factor for alternative pip (%)

	drmdevice.PipAltLeftPercent = 0
		0 - 100 = video left for alternative pip (%)
		0 = left aligned, 100 = right aligned

	drmdevice.PipAltTopPercent = 0
		0 - 100 = video top for alternative pip (%)
		0 = top aligned, 100 = bottom aligned

	drmdevice.PipChannelSwitchMode = 0
		pip window at a channel switch, until the new channel shows its first
		picture:
		0 = closed
		1 = black (the window keeps its size and position)
		2 = the last picture of the previous channel
		If the decoder of the new channel can't be opened, while the last
		picture is held, it is released (black) and the decoder is opened again.

### Logging

	drmdevice.LogLevel = 0
		0 = default (no debug logs)
		value is the sum of the following levels
		negating the value disables the debug logs but remembers the levels
			1     Standard debug logs
			2     AV-Sync debug logs
			4     Sound/Audio debug logs
			8     Osd debug logs
			16    DRM debug logs
			32    Codec (audio+video) debug logs
			64    Stillpicture debug logs
			128   Trickspeed debug logs
			256   Mediaplayer debug logs
			512   OpenGL/ES debug logs
			1024  OpenGL/ES Osd flush time measurement
			2048  OpenGL/ES Osd single command time measurement
			4096  Packet tracking logs (decoder + display)
			8192  Grabbing debug logs
			16384 FFmpeg debug logs
			32768 TS error logs (lost and damaged video packets)

	drmdevice.LogFFmpegLevel = 0
		max. level of the FFmpeg logs (only used with the FFmpeg debug logs)
		0 = default (info, warnings and errors)
		1 = verbose
		2 = debug
		3 = trace

### Expert settings

	drmdevice.AdditionalBufferLengthMs = 0
		0 = default (min 450ms fixed)
		-350 - 1000 = length of additional buffering duration in ms
		              (negative values reduce the buffer)

	drmdevice.DisableDeint = 0
		0 = deinterlacer active if available
		1 = deinterlacer is disabled

	drmdevice.SwapFieldOrder = 0
		In an interlaced display mode, a frame must start with its first field,
		otherwise the picture jitters. The fields are counted from the
		modesetting and the field order is taken from the stream
		(a progressive or deinterlaced frame starts with the top field). The
		first field after the modesetting depends on the driver.
		0 = the field order is detected (default)
		1 = the detected field order is swapped (if the picture jitters
		    permanently in an interlaced display mode)

	drmdevice.DropDamagedVideo = 2
		drop damaged video (lost TS packets) up to the next key frame,
		if a hardware decoder is used (some hang on incomplete frames)
		0 = off
		1 = on
		2 = automatic (on with Amlogic)

	drmdevice.DecoderFallbackToSw = 0
		0 = always use hardware decoder if available
		1 = fallback to software decoder if hardware decoder
		    fails after num packets (see below)

	drmdevice.DecoderFallbackToSwNumPkts = 22
		maximum number of packets (at least 22) sent to the hardware decoder
		until the software fallback jumps in (the rejected packets count, too)

	A hardware decoder without memory (e.g. the CMA memory is used up by a UHD
	video) is restarted up to 3 times, then the software decoder is used for
	the stream (regardless of DecoderFallbackToSw). If it fails, too, the video
	is dropped and the audio plays alone. The skin shows a message.
	A video, which no decoder can open, is dropped as well (VDR isn't exited).

	drmdevice.DecoderWatchdog = 1
		0 = off
		1 = restart a hardware decoder, which stalls without an error: it didn't
		    output a frame for 2s during the playback, while packets were waiting

	drmdevice.ParseH264StreamStart = 0
		0 = disable parsing, 1-20 = parse H.264 stream up to the given number of I-Frames

	drmdevice.DropInvalidH264PFrames = 0
		0 = off, 1-20 = drop H.264 P-Frames with an invalid backwards reference
		up to the given number of I-Frames

	drmdevice.MaxSizeGPUImageCache = 128
		0 - 1024 = upper limit of the GPU memory in MB for cached OSD images
		(the memory is only used, when images are cached)

	drmdevice.ShowChannelSwitchDurationMessage = 0
		0 = off
		1 = the skin shows an info message of the channel switch duration


SVDRP Commands
--------------

	PLAY Url    Play the media from the given url.
		Url can be a
			- local file with its full path: /path_to_file/media_file.mp4
			- playlist with its full path: /path_to_playlist/playlist_name.m3u
			  (the playlists of the plugin menu are in the plugin's config directory)
			- link: http://www.media-server/path_to_file/media_file.mp4 (also an
			  HLS stream, a lost connection is opened again)
		Every format, which FFmpeg plays, can be played (see Mediaplayer).

	DETA         Detach the plugin.
		An "ATTA" is needed in order to exit a detached state and to continue playback.

	ATTA         Attach the plugin again.

	STAT         Get attached/detached status.
		910 -> ATTACHED
		911 -> DETACHED

	PION [channel]
		Enable picture-in-picture. With a channel (number, channel ID or
		name, like VDR's CHAN command) the pip window shows this channel,
		otherwise the current channel. If pip is already enabled, it
		switches to the given channel. E.g. from a script:
			svdrpsend PLUG drmdevice PION 73
			svdrpsend PLUG drmdevice PIOF

	PIOF         Disable picture-in-picture.

	PITO         Toggle picture-in-picture on/off.

	PIPU         Switch one channel up in pip window.

	PIPD         Switch one channel down in pip window.

	PIPC         Swap pip with main stream.

	PIPS         Switch main stream to pip stream and close the pip window.

	PIPP         Swap pip position between normal and alternative.

	PASS [on | off | toggle]
		Switch the audio passthrough on or off (not stored).
		Without an argument the passthrough state is returned.

	ZOOM [next | 0-5]
		Select the next zoom level (next) or the given zoom level (0 = off).
		Without an argument the active zoom level is returned.

	SPED [50-200 | +n | -n]
		Set the tempo of a replay in % or change it by n % (not stored, see
		drmdevice.ReplaySpeed). Without an argument the tempo is returned.
		E.g. from a key macro or a script:
			svdrpsend PLUG drmdevice SPED +5

Reply codes:
	900      the command was executed (STAT: 910 attached, 911 detached)
	501      invalid argument (e.g. a missing url or an unknown zoom level)
	550      the command wasn't executed: e.g. the device is already detached,
	         pip isn't enabled or available, a disabled zoom level
	554      the command failed: e.g. the channel can't be received for pip
	500      unknown command (sent by VDR)


Keymacros
---------

The functions are called with key macros in VDR's keymacros.conf: "@drmdevice" opens the
plugin, followed by a color key and a number key. E.g. to put the pip, the detach/attach and
the replay speed on the User keys:

	User1   @drmdevice Blue 1
	User2   @drmdevice Red 1
	User3   @drmdevice Red 2
	User4   @drmdevice Yellow 2
	User5   @drmdevice Yellow 3

During a replay (a recording or the mediaplayer), VDR only handles the key macros of the
keys User0 - User9. So put the functions, which are used during a replay (e.g. the replay
speed or the zoom), on these keys.

Currently supported:

	@drmdevice Blue 1      Toggle pip
	@drmdevice Blue 2      Pip channel +
	@drmdevice Blue 3      Pip channel -
	@drmdevice Blue 4      Swap pip and live stream
	@drmdevice Blue 5      Swap pip position
	@drmdevice Blue 6      Switch main stream to pip channel and close pip
	@drmdevice Red 1       Detach device
	@drmdevice Red 2       Attach device
	@drmdevice Red 3       Show the statistics over the picture on/off
	@drmdevice Green 1     Next zoom level
	@drmdevice Green 2     Zoom off
	@drmdevice Yellow 1    Switch the audio passthrough on/off
	@drmdevice Yellow 2    Replay speed +5% (not stored, see drmdevice.ReplaySpeed)
	@drmdevice Yellow 3    Replay speed -5%


OpenGL/ES
---------
OpenGL/ES support is based on the work of Stefan Braun
(https://github.com/louisbraun/softhddevice-openglosd)

Using OpenGL/ES is optional but recommended.

This enables GPU accelerated OSD rendering.
OpenGL/ES support is enabled, if gles2, egl and gbm are found on the system
To disable OpenGL/ES support (if autodetected), simply build with

	GLES=0 make

In this case, VDR is using CPU based OSD rendering.


FFmpeg
------
The plugin should work with any upstream FFmpeg version since 5.1 but may lack
hardware decoder acceleration. If you want to drive the plugin with a hardware
accelerated decoder, you may need to build FFmpeg on your own.

LibreELEC is a good source to find out the current status of what is already upstreamed and supported.
Have a look at https://github.com/LibreELEC/LibreELEC.tv/tree/master/packages/multimedia/ffmpeg
and choose the FFmpeg source and patches which match your platform.
Most of them have not yet been upstreamed, so you probably need to build FFmpeg on your own.
LibreELEC supports Rockchip, Allwinner, Raspberry Pi and Amlogic.
Have a look at https://github.com/LibreELEC/LibreELEC.tv/tree/master/projects to find platform
specific patches.

The following instructions may help you to setup FFmpeg (may be outdated):

- Raspberry Pi
	- [rpi-ffmpeg](https://github.com/jc-kynesim/rpi-ffmpeg) is the very recent version for Raspberry Pi 4/5 (For Raspberry Pi LibreELEC normally patches the upstream FFmpeg version to get the version from jc-kynesim)
	- check out a recent branch (note: the master branch is not the one you want to have)
	- most likely this branch has everything you need and you don't need any further patches (in doubt, check [how it is handled in LibreELEC](https://github.com/LibreELEC/LibreELEC.tv/tree/master/packages/multimedia/ffmpeg))
	- build FFmpeg as usual with the "configure - make - make install" logic
	- For Raspberry Pi building with the following configure options should enable hardware acceleration:

			--disable-static --enable-shared --enable-pic --enable-bsfs --enable-filters --enable-v4l2_m2m --enable-libdrm --enable-libudev --enable-v4l2-request --enable-sand --enable-hwaccels --enable-neon --disable-vdpau --disable-vaapi --disable-mmal

- Rockchip, Allwinner, Amlogic:
	- use mainline FFmpeg with version mentioned in [LibreELEC package file](https://github.com/LibreELEC/LibreELEC.tv/blob/master/packages/multimedia/ffmpeg/package.mk)
	- patch the mainline version with the [patchsets](https://github.com/LibreELEC/LibreELEC.tv/tree/master/packages/multimedia/ffmpeg/patches) which are mentioned for your platform in the package.mk
	- build FFmpeg as usual with the "configure - make - make install" logic
	- building with the following configure options should enable hardware acceleration:

			--disable-static --enable-shared --enable-pic --enable-bsfs --enable-filters --enable-v4l2_m2m --enable-libdrm --enable-libudev --enable-v4l2-request --enable-hwaccels --enable-neon --disable-vdpau --disable-vaapi


Display Resolution
------------------
Setting the display resolution is possible with the -d switch (see above).
If no specific resolution is stated, the plugin searches for resolutions
with a refresh rate of 50Hz. If one is found, the highest possible is used.
If no resolution at 50Hz is found, the plugin searches for resolutions at
60Hz and uses the highest possible. If neither 50Hz or 60Hz can be found,
the plugin uses the highest possible resolution with a refresh rate which is
first discovered.

When the plugin is unable to detect any resolution (e.g. if there is no TV/Monitor
attached), the plugin starts detached: VDR runs, but without video and audio. Attach
it, after the TV/Monitor is connected (see Detach/Attach), or provide a fixed EDID
(see the documentation of your platform, the way differs between architectures).

When using the -d switch, make sure you use the syntax of "widthXheight@refreshrate",
so for example: "-d 3840x2160@50" for 4K at 50Hz.


Picture-in-Picture (PiP)
------------------------
The plugin supports the picture-in-picture feature. This allows you to move your current
stream into a small overlay window and continue watching TV as usual. You can change channels
on the main and in the pip window. It's also possible to swap both windows. Audio is only
available in the main stream. The pip window is opened with the current channel (or the
channel given to SVDRP PION) and does not remember the last pip channel.
You can define your individual pip window size and position and an alternative window. It's possible
to swap between the two positions.
PiP can be controlled via SVDRP, menu or via remote control keys, which are defined as hotkeys in
the keymacros.conf.
If your VDR has enough devices assigned, you can watch channels on different transponders. On one-tuner
systems, pip should only show the channels like if you are doing a concurrent recording.
The live view and the recordings come first: the pip doesn't take their device or their CAM, they
take the ones of the pip. Then the pip window closes with a message, also, if it shows no picture
for 15s.


Detach/Attach
-------------
The display (DRM master), the audio device and the GPU can only be used by one program at a
time. While VDR runs with drmdevice, the plugin holds them, so another program, which needs
them (e.g. Kodi), doesn't start. The other way round, if another program holds them,
drmdevice can't open them: VDR runs, but without video and audio (the plugin stays detached).

Detaching releases the display, the audio device and the GPU, VDR keeps running (timers,
recordings and SVDRP continue). A replay is stopped. Attaching opens them again and the live
view starts again. So switch between VDR and Kodi like this:

	svdrpsend PLUG drmdevice DETA
	(start Kodi and quit it again)
	svdrpsend PLUG drmdevice ATTA

- SVDRP: DETA, ATTA and STAT (see SVDRP Commands)
- key macros: "@drmdevice Red 1" (detach) and "@drmdevice Red 2" (attach)
- "Detach device" in the functions menu of the plugin
- the command line argument -D starts the plugin detached (e.g. if Kodi runs at the start of VDR)

Players of other plugins, which use the external play mode of VDR (e.g. vdr-plugin-mpv),
detach and attach the plugin automatically.


Services
--------
VDR plugins can work together with services. A service is a function with a name (e.g.
"AmbientImage-v1.0"), which a plugin offers. Another plugin calls it by this name with
cPluginManager::CallFirstService() and exchanges a data structure, which both plugins
know from a common header file. The version in the name changes with an incompatible
change of the data. If no loaded plugin offers the service, the call just fails, so the
plugins don't depend on each other: they work alone, too, only without the common
function. There is nothing to configure, a service is used, as soon as both plugins are
loaded.

drmdevice offers these services to other plugins:

| Service                    | Used by                      | Function                                 |
| -------------------------- | ---------------------------- | ---------------------------------------- |
| AmbientImage-v1.0          | vdr-plugin-hyperion          | a small RGB image of the displayed video |
| ReplaySpeed-v1.0           | e.g. a skin (remaining time) | the tempo of the replay                  |

drmdevice uses this service of another plugin:

| Service                    | Offered by                   | Function                                 |
| -------------------------- | ---------------------------- | ---------------------------------------- |
| ZapCache-v1.0              | vdr-plugin-zapcache          | channel switch with the buffered packets |

The header files of the services are in the folder services/, they are under the MIT
license, so other plugins can use them, too.

### Ambient image (AmbientImage-v1.0)

drmdevice provides a small RGB image of the displayed video for the ambient lighting of
[vdr-plugin-hyperion](https://github.com/rellla/vdr-plugin-hyperion), see
services/ambientimage_service.h. Other output plugins can provide the same service, so
hyperion doesn't depend on drmdevice.

- The consumer calls the service in its own thread. The call waits for the next frame and reads
  the image from it in the calling thread, the display thread only hands over a snapshot of the
  displayed buffer (duplicated DMA-BUF descriptors).
- While nobody calls the service, no snapshots are taken: it costs nothing, if it isn't used.
- Only a few pixels per image pixel are read directly from the decoded frame in its native format.
  Supported are NV12, NV21, YUV420, P010 and NV15 (linear) as well as NV12 and P030 in the
  Broadcom SAND128 layout (Raspberry Pi HEVC decoder).
- HDR frames (HDR10/PQ, HLG) are tone mapped to SDR BT.709, SDR frames with BT.2020 primaries get
  the color conversion.
- Only the video is read (no OSD). A scaled video or a video with a different aspect ratio is
  placed into the image as it is shown on the screen, the rest is black.
- The result has flags for a displayed video, a paused playback and a detached device.

### Replay speed (ReplaySpeed-v1.0)

The service returns the tempo, which the replay currently has (see drmdevice.ReplaySpeed),
in % into an int, see services/replayspeed_service.h. It is 100 with the live picture,
during trick speed and in the last 10 seconds of a replay. Only the output plugin of the
primary device answers, so other output plugins can provide the same service. E.g. a skin
shows the real remaining time:

	int speed = 100;
	if (!cPluginManager::CallFirstService("ReplaySpeed-v1.0", &speed) || speed <= 0)
		speed = 100;
	int remainingSeconds = (total - current) / fps * 100 / speed;

### Zap cache (ZapCache-v1.0)

The zapcache plugin (vdr-plugin-zapcache) tunes the neighbour channels ahead and buffers
them with free devices. drmdevice gets its interface at the start (see
services/zapcache_service.h), the log shows "using the zapcache plugin". Then:

- a channel switch to a buffered channel starts with the buffered packets since an I-frame,
  so the picture is there at once (see drmdevice.VideoChannelSwitchMode and Fast channel
  switch modes)
- drmdevice reports the first picture, the start of the playback and the dropped and
  repeated frames after a channel switch for the statistics of the zapcache plugin
- drmdevice tells the zapcache plugin, when it can't use the buffer (while it is detached
  or shows a pip), so the zapcache plugin releases the devices meanwhile

Without the zapcache plugin, the channel switch works as usual.


Fast channel switch modes
-------------------------
The plugin offers three different modes for handling the audio and video playback at a channel switch:

- off:

	Audio and video start as soon as all buffers are filled enough and audio and video is in sync.

- video:

	Same as above, with the difference, that the very first video frame is presented immediately
	as a stillpicture as soon the decoder releases it.

- video and audio:

	Same as above, with the difference, that audio starts as soon as the audio buffer is filled enough,
	but not before a video frame was presented on the screen.
	Video exits stillpicture and starts running as soon as audio and video is in sync.

The fast channel switch mode can be set with drmdevice.VideoChannelSwitchMode.
The buffering mechanism and A/V-Sync is documented in the [developer readme](DEVELOPER/README.md#buffering---av-sync).


Mediaplayer
-----------
The plugin has an integrated mediaplayer for audio and video files, pictures, playlists
and VDR's recordings. Playback can be started with SVDRP PLAY or via the mediaplayer menu,
which the main menu entry of the plugin opens (see MainMenuEntry): "Files" shows the files
of the video directory (or the folders of folders.conf, see below), "Playlists" shows the playlists to play, to edit or to
delete them, "Continue watching" shows the started videos, the last played first (Ok
continues the replay, Red forgets all positions, Yellow forgets the position, Blue shows the
info). While a playlist
runs, the playlist opens at once. Back during a replay
returns to the played file, also Stop and the end of a replay, which was started in the
mediaplayer menu.

Further folders (e.g. for music and pictures) are listed in folders.conf in the config
directory of the plugin (e.g. /etc/vdr/plugins/drmdevice/folders.conf), one per line:

	# name = path, or only the path (the name is the last part of the path)
	Music = /storage/music
	/storage/pictures

They replace "Files" in the mediaplayer menu, Back in their top folder returns to it. The
video directory can be added as a folder, only its files can be deleted.

The mediaplayer shows these files (by their extension): video files (avi, flv, m2ts, m4v,
mkv, mov, mp4, mpeg, mpg, mts, ts, vob, webm, wmv), audio files (aac, ac3, dts, flac, m4a,
mka, mp2, mp3, oga, ogg, opus, wav, wma), pictures (bmp, gif, jpeg, jpg, png, tif, tiff,
webp), playlists (m3u, m3u8) and the parts of VDR's recordings (001.vdr of the old PES
recordings, 00001.ts of the TS recordings). A part of a recording is played with the
following parts, so the whole rest of the recording can be played and positioned.
A video with a rotation (e.g. of a mobile phone) is turned upright by the GPU, if the GPU
can import the hardware decoded frames (see OpenGL/ES and MediaplayerRotateVideos). The
keys 7/9 rotate the video by 90 degrees during the playback (a paused video with the next
frame), the rotation isn't stored.

A picture is shown until the replay is stopped or the next file of the playlist is
selected (Next key). A photo is turned upright (EXIF orientation), a large picture is
reduced to 3840x2160. A picture of the file menu is shown with the other pictures of its
folder (sorted like the file menu): Left/Right show the previous/next picture. Play/Up starts
and Pause/Down stops the slideshow, which shows the next picture after a time (see
drmdevice.MediaplayerSlideshowSeconds). The pictures of a playlist start as slideshow.
Green/Yellow rotate the picture by 90 degrees counterclockwise/clockwise. The rotations of
the last 1000 local pictures are stored in the file "rotation" in the plugin's cache
directory. Blue zooms into the picture in steps (150%, 200%, 300%, then 100% again),
FastFwd/FastRew zoom in/out. The arrow keys move the zoomed picture, Back shows it whole. The slideshow waits, while the
picture is zoomed.
FastRew with the whole picture shows the pictures and videos of the playlist as thumbnails
(4x3 on a page): the arrow keys select a picture and turn the pages, Ok/FastFwd show it, Back
returns to the shown picture. The slideshow stops, while the thumbnails are shown. A
thumbnail takes the whole file to be read, a large picture over the network needs some
time. A video shows its first key frame after 10% of its duration and its duration, a large
video (e.g. HEVC in 4K) takes up to a few seconds. With MediaplayerAnimatedThumbnails, the
selected video shows further frames in turn, after the thumbnails of the page are shown.

"Overview" in the commands of the file menu shows the thumbnails of a folder (or of the
folder of a file) and its sub folders before the replay: Ok plays the selected picture or
video, its end or Back return to the overview. Back returns to the file menu.

Red selects music to the pictures in the file or playlist menu: Ok plays a music file
with the following music files of its folder or the music files of a playlist (in random
order with the random play of the playlists), Green plays the music files of a folder
(with its subfolders), Yellow stops the music, Back returns to the pictures. The music
repeats and continues with the next pictures, the pause only stops the slideshow.
Prev/Next skip to the previous/next music file.

A music file of the file menu is played with the other music files of its folder (sorted
like the file menu), starting with the selected file. A music file shows its cover as still
picture: the cover embedded in the file, otherwise
the cover.jpg or folder.jpg in its folder, without a cover the screen is black. The replay
display shows the artist and the title of its tags instead of the file name, the info of
the file shows its title, artist and album.

Playlists are m3u or m3u8 files, which list one file or url per line. Lines starting with '#'
are ignored, relative paths are relative to the folder of the playlist. A file, which can't
be played, is skipped with a message (one for several files in a row). The replay display
shows the number of the entry, the random play (S) and the repeat mode (R: all, R1: file)
in front of the title, e.g. "[3/12 S R] Artist - Title". When a
file starts, a message shows the previous and the next entry (in random play in the play
order), but not for the pictures. An HLS stream (an
m3u8 url or a local m3u8 file with HLS tags like `#EXT-X-...`) is played by FFmpeg instead.
FFmpeg only loads the segments of the played audio and video variants. An HLS stream with a
duration can be positioned, a live stream can't.

The file menu has these keys:

	Ok/Play:       Play the file (a video continues at the stored position, a running
	               replay is stopped) or open the folder
	Red:           Commands: add the file or folder to a playlist or create a new
	               playlist with it, play the folder (in random order), show the
	               overview of the pictures and videos
	Green:         Play the file from the start or the folder
	Yellow:        Delete the file or folder
	Blue:          Info: size, date, duration, chapters, streams, the position, where the
	               replay continues, and the info of a recording
	0:             Sort by name or by date, newest first (the folders come first)
	Back:          Show the parent folder, in the top folder the mediaplayer menu

Yellow deletes the file or the folder with all its files under the cursor after a
confirmation. Only files in VDR's video directory can be deleted. A symbolic link is
deleted itself (not its target), and the files of a mounted file system in the folder are
kept. A recording, which VDR records or replays at the moment, isn't deleted (also not as
part of a folder). The deletion of a large folder may take some time.

A folder adds its media files and the media files of its sub folders to a playlist or
plays them without a playlist (a
recording only with its first part, which plays the following parts, and without the
pictures, e.g. the cover of an album). The playlists are
stored in the plugin's config directory.

The playlist menu has these keys:

	Ok:            Play the playlist, continue a stopped playlist with its entry
	Green:         Play the playlist from the start
	Red:           Edit: show the entries of the playlist (Ok/Green: play the playlist
	               from the entry, Yellow: remove the entry, Blue: info of the entry)
	Yellow:        Delete the playlist
	Blue:          Info: number of entries and the entry, where the replay continues
	Back:          Show the plugin menu

The playlist of the running mediaplayer also opens with 0 during the replay, then 0 and
Back return to the replay. The played entry is selected and marked with ">", it has these
keys:

	Ok:            Play the entry
	Red:           Random play on/off: every entry is played once in a random order
	Green:         Skip 1 minute backward
	Yellow:        Skip 1 minute forward
	Blue:          Repeat: off, all (the playlist starts again, in random play with a
	               new order) or file (the entry is played again)
	Next:          Play the next entry
	0:             Close the playlist

The random play and the repeat mode are kept for the next playlists (not for the
pictures of a folder).

The replay works like the replay of a VDR recording, the keys and the replay display
behave like in VDR. The settings "Multi speed mode", "Show replay mode", "Show remaining time",
"Progress display time" and the skip distances with the Green/Yellow keys of VDR's replay setup
are used. In replay mode, you can control playback with the following keys:

	Ok:            Show/ Hide replay display
	Play/Up:       Play
	Pause/Down:    Pause, play again if paused
	PlayPause:     Toggle between play and pause
	FastRew/Left:  Fast backward, slow backward if paused
	FastFwd/Right: Fast forward, slow forward if paused
	Red:           Jump to a time (enter hh:mm with the digit keys, then
	               Play/Up: play, Pause/Down/Ok: show the frame,
	               Left/Right: skip the time backward/ forward)
	Green:         Skip backward (skip distance, the repeat distance if held)
	Yellow:        Skip forward (skip distance, the repeat distance if held)
	Stop:          Stop replay and end player (a replay of the mediaplayer menu returns to it)
	Blue:          Next zoom level (see drmdevice.ZoomLevel1-5)
	Back:          Stop replay and open the file or playlist menu
	Prev:          Start of the chapter or file, at the start the previous chapter or
	               the previous file of the playlist
	Next:          Next chapter, without one the next file of the playlist, without
	               one shortly before the end of the file
	Audio:         Select the audio track
	Subtitles:     Select the subtitle track
	Info:          Info of the played file (like Blue in the file menu)
	0:             Show the playlist
	1/3:           Previous/next file of the playlist
	2:             Random play on/off
	5:             Repeat: off, all or file
	4/6:           Start of the chapter or file, previous chapter/next chapter
	7/9:           Rotate the picture or the video counterclockwise/clockwise
	8:             Slideshow on/off, with a video the automatic rotation on/off
	               (see MediaplayerRotateVideos)

The chapters of a file (e.g. mkv or mp4) are shown as marks in the replay display.

A file with several audio tracks starts with the track of the preferred audio language
(and the Dolby track with "Use Dolby Digital") of VDR's setup, otherwise with the default
track of the file. The Audio key opens VDR's track menu to select another track.

Subtitles of a file, text (e.g. SubRip, ASS/SSA or mov_text) and bitmap subtitles (e.g. DVB,
PGS or VobSub), are shown like VDR's subtitles:
they are selected according to VDR's subtitle setup ("Display subtitles" and the subtitle
languages) and with the Subtitles key, and they are drawn with the subtitle offset and
transparencies of the setup. ASS styles and positions aren't used, bitmap subtitles are scaled to the
OSD. A SubRip file with the name of the played
file and the extension srt (e.g. movie.srt for movie.mkv) is offered as the subtitle track
"srt" (select it with the Subtitles key), a file, which isn't UTF-8, is read as
Windows-1252.

The fast/slow modes and the positioning need a seekable file. The replay of a local file
(not of a music file) continues at the position, where it was stopped (backed up by 10s). The
positions of the last 100 files are stored in the file "resume" in the plugin's cache directory.
The file menu shows the progress of a started video, e.g. "(42%)", and a check mark at a video,
which was played to the end (the last 1000 are stored in the file "watched").


DVD plugin
----------
The [dvd plugin](https://github.com/vdr-projects/vdr-plugin-dvd) plays through this device.
The DVD audio (AC-3, DTS, LPCM and MPEG audio) is played like the audio of a recording,
AC-3 and DTS can be passed through. The sub stream header of the DVD audio is removed, the
LPCM audio is decoded by FFmpeg's pcm_dvd decoder. The subpictures (subtitles and menu
buttons) are drawn by VDR's SPU decoder on the OSD, the menus are shown as still pictures.


Test picture
------------
"Show test picture" (the last item of the plugin's setup menu) shows a test picture in
1920x1080 as a still picture, Back, OK or Stop return to the live view. It is shown by the
decoder like the still picture of a recording, so the whole path to the display is tested.

From the outside to the centre it contains:
- a white grid of 16 x 9 squares and a white border (overscan, scaling and geometry)
- four circles in the corners and a large circle in the centre (aspect ratio)
- 75% colour bars (EBU) and a grey scale of 10 steps
- PLUGE on black (-2%, 0%, +2%, +4%) and a peak white patch (black and white level): with a
  correct black level, the -2% and 0% patches look the same and the +2% patch is just visible
- frequency gratings with a period of 16, 8, 6, 4, 3 and 2 pixels (sharpness and scaling)
- 100% colour bars (red, green, blue, cyan, magenta, yellow) and a centre cross

The picture is drawn from scratch by [DEVELOPER/testpicture.py](DEVELOPER/testpicture.py) in
Y'CbCr (BT.709, limited range) and encoded as a single H.264 I-frame
(DEVELOPER/testpicture_data.h). The picture and the script are dedicated to the public domain
([CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/)), they may be used freely.


Hints for Raspberry Pi 4/5
--------------------------
It is highly recommended to use the kms driver with Raspberry Pi 4/5 and not the outdated
fkms driver. Be sure you have the following dtoverlay activated in your /boot/config.txt:

	dtoverlay=vc4-kms-v3d,cma-512

vc4-kms-v3d enables the new kms driver, cma-512 sets a custom cma size of 512MB.
This is the recommended size. Only change it when you exactly know what you are doing.

While using the outdated fkms driver still works with this plugin, there might be
some problems when viewing interlaced material and displaying the OSD.

To enable 4k resolution at 50Hz or 60Hz you have to set "hdmi_enable_4kp60=1" in
/boot/config.txt. Otherwise the Raspberry Pi is only capable of displaying 4K at
30Hz and the plugin will use 1080p at 50Hz according to the algorithm described above.

In case of permission problems under Raspberry Pi OS 5 with VDR installed via apt,
you might need to add the vdr user to the audio and render groups:

	usermod -a -G audio vdr
	usermod -a -G render vdr


Troubleshooting
---------------
The setup menu of the plugin helps with problems:

- "Statistics" shows the current state: the video and audio stream, the video decoder
  (hardware or software), the deinterlacer, the display mode, the audio output, the
  repeated and dropped frames, the lost and damaged video TS packets and the offset of the
  video to the audio (0: as configured with drmdevice.AudioDelay). The counters of the TS
  packets count since the start of VDR, the Red key resets them. The plugin menu ("Statistics") and the key macro
  "@drmdevice Red 3" show them over the picture, until they are switched off again.
- "Expert settings" contains settings, which may help with problems of the decoder or the
  buffering.
- "Logging" enables the debug logs (see drmdevice.LogLevel), which show further details in
  the syslog.


Copyright
---------

Copyright 2011 - 2013 by Johns.    All Rights Reserved.  
Copyright 2018 - 2021 by zillevdr. All Rights Reserved.  
Copyright 2020 - 2026 by rellla.   All Rights Reserved.  


License
-------

[AGPL version 3.0 or later](LICENSE.md)  
