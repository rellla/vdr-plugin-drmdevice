// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file alsadevice.cpp
 * AlSA output device
 *
 * cAlsaDevice handles the Alsa output device
 *
 * @copyright 2009 - 2014 by Johns.  All Rights Reserved.
 * @copyright 2018 by zille.  All Rights Reserved.
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include <string>
#include <vector>

#include <alsa/asoundlib.h>

#include "alsadevice.h"
#include "audiodecoder.h"
#include "config.h"
#include "logger.h"
#include "spdif.h"

/**
 * Empty log callback
 *
 * @ingroup audio
 */
static void AlsaNoopCallback( __attribute__ ((unused))
	const char *file, __attribute__ ((unused))
	int line, __attribute__ ((unused))
	const char *function, __attribute__ ((unused))
	int err, __attribute__ ((unused))
	const char *fmt, ...)
{
}

/**
 * Create the alsa device (it is opened by Init())
 *
 * @param m_pConfig    the configuration
 */
cAlsaDevice::cAlsaDevice(cDeviceConfig *m_pConfig)
	: m_pPCMDevice(m_pConfig->ConfigAudioPCMDevice),
	  m_pMixerChannel(m_pConfig->ConfigAudioMixerChannel),
	  m_appendAES(!m_pConfig->ConfigAudioDisableAutoAES),
	  m_passthroughMask(!m_pConfig->ConfigAudioPassthroughState ? 0 :
	                    m_pConfig->ConfigAudioPassthroughAuto ? CODEC_PASSTHROUGH_AUTO : m_pConfig->ConfigAudioPassthroughMask),
	  m_downmix(m_pConfig->ConfigAudioDownmix)
{
}

/**
 * Initialize the ALSA audio output module
 *
 * @return true, if device init was successful
 */
bool cAlsaDevice::Init(void)
{
#ifdef ALSA_DEBUG
	(void)AlsaNoopCallback;
#else
	// disable display of alsa error messages
	snd_lib_error_set_handler(AlsaNoopCallback);
#endif

	if (!InitDevice())
		return false;

	InitMixer();

	return true;
}

/**
 * Cleanup the ALSA audio output module
 */
void cAlsaDevice::Exit(void)
{
	if (m_pPCMHandle) {
		snd_pcm_close(m_pPCMHandle);
		m_pPCMHandle = nullptr;
	}
	if (m_pMixer) {
		snd_mixer_close(m_pMixer);
		m_pMixer = nullptr;
		m_pMixerElem = nullptr;
	}
}

/**
 * Open an ALSA device
 *
 * @param device      alsa device to be opened
 *
 * @return            the alsa device if successful, nullptr otherwise
 */
char *cAlsaDevice::OpenDevice(const char *device)
{
	int err;

	if (!device)
		return nullptr;

	LOGDEBUG2(L_SOUND, "audio: %s: try opening device '%s'", __FUNCTION__, device);

	// the AES parameters are adjusted to the format in Setup()
	std::string deviceString = BuildDeviceString(device, false, 48000, 2);

	// open none blocking; if device is already used, we don't want wait
	err = snd_pcm_open(&m_pPCMHandle, deviceString.c_str(), SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK);

	// not every device accepts AES parameters (e.g. "default" or "plughw")
	if (err < 0 && deviceString != device) {
		LOGWARNING("audio: %s: could not open device '%s' with AES parameters (%s), open it without", __FUNCTION__, device, snd_strerror(err));
		deviceString = device;
		err = snd_pcm_open(&m_pPCMHandle, deviceString.c_str(), SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK);
		if (err >= 0)
			m_aesUnsupported = true;
	}

	if (err < 0) {
		LOGWARNING("audio: %s: could not open device '%s' error: %s", __FUNCTION__, device, snd_strerror(err));
		return nullptr;
	}

	m_deviceName = device;
	m_openedDevice = deviceString;
	RememberCard();

	LOGDEBUG2(L_SOUND, "audio: %s: opened device '%s'", __FUNCTION__, deviceString.c_str());

	return (char *)device;
}

/**
 * Remember the sound card and the pcm device number of the opened device
 *
 * They are needed to read the ELD of the HDMI sink. A device without a sound
 * card (e.g. "null") has no ELD.
 */
void cAlsaDevice::RememberCard(void)
{
	snd_pcm_info_t *info;
	snd_pcm_info_alloca(&info);

	if (!m_pPCMHandle || snd_pcm_info(m_pPCMHandle, info) < 0) {
		m_card = -1;
		m_pcmDevice = -1;
		return;
	}

	m_card = snd_pcm_info_get_card(info);
	m_pcmDevice = snd_pcm_info_get_device(info);
}

/**
 * Read the codecs, which the HDMI sink can decode, from its ELD
 *
 * The HDMI driver provides the ELD of the sink in the control element "ELD"
 * of the pcm device.
 *
 * @return CODEC_* bit mask of the codecs, which the sink can decode
 *         (0, if the device has no ELD or the sink didn't report any codec)
 */
int cAlsaDevice::ReadEldPassthroughMask(void)
{
	int card = m_card;
	int pcmDevice = m_pcmDevice;
	int mask = 0;

	if (card >= 0 && pcmDevice >= 0) {
		snd_ctl_t *ctl;
		char name[32];
		snprintf(name, sizeof(name), "hw:%d", card);

		if (snd_ctl_open(&ctl, name, 0) >= 0) {
			snd_ctl_elem_id_t *id;
			snd_ctl_elem_info_t *info;
			snd_ctl_elem_value_t *value;
			snd_ctl_elem_id_alloca(&id);
			snd_ctl_elem_info_alloca(&info);
			snd_ctl_elem_value_alloca(&value);

			snd_ctl_elem_id_set_interface(id, SND_CTL_ELEM_IFACE_PCM);
			snd_ctl_elem_id_set_name(id, "ELD");
			snd_ctl_elem_id_set_device(id, pcmDevice);
			snd_ctl_elem_info_set_id(info, id);
			snd_ctl_elem_value_set_id(value, id);

			if (snd_ctl_elem_info(ctl, info) >= 0 &&
			    snd_ctl_elem_info_get_type(info) == SND_CTL_ELEM_TYPE_BYTES &&
			    snd_ctl_elem_read(ctl, value) >= 0) {
				const uint8_t *eld = static_cast<const uint8_t *>(snd_ctl_elem_value_get_bytes(value));
				mask = GetPassthroughMaskFromEld(eld, snd_ctl_elem_info_get_count(info));
			} else {
				LOGDEBUG2(L_SOUND, "audio: %s: no ELD for hw:%d,%d", __FUNCTION__, card, pcmDevice);
			}

			snd_ctl_close(ctl);
		}
	}

	if (m_eldMask.exchange(mask) != mask)
		LOGINFO("audio: passthrough codecs of the ELD (hw:%d,%d):%s%s%s%s%s%s", card, pcmDevice,
			mask & CODEC_AC3 ? " AC-3" : "", mask & CODEC_EAC3 ? " E-AC-3" : "",
			mask & CODEC_DTS ? " DTS" : "", mask & CODEC_DTSHD ? " DTS-HD" : "",
			mask & CODEC_TRUEHD ? " TrueHD" : "", mask ? "" : " none");

	return mask;
}

/**
 * Get the codecs, which are passed through
 *
 * With the automatic passthrough, the codecs are read from the ELD of the
 * HDMI sink, so a sink, which was switched on meanwhile, is recognized.
 *
 * @return CODEC_* bit mask
 */
int cAlsaDevice::GetPassthroughMask(void)
{
	int mask = m_passthroughMask;

	if (mask & CODEC_PASSTHROUGH_AUTO)
		return ReadEldPassthroughMask();

	return mask;
}

/**
 * Build the device string with the IEC958 channel status (AES parameters)
 *
 * If enabled, the channel status is appended to the device name: the non-audio
 * flag is only set for passthrough, and the sample rate is set to the rate of the
 * stream (e.g. 192kHz for E-AC-3). A high bitrate bitstream (8 channels with
 * 192kHz, e.g. TrueHD) is sent with 768kHz.
 *
 * @param device        device name
 * @param passthrough   true, if the device is used for passthrough
 * @param sampleRate    sample rate in Hz
 * @param channels      number of channels
 *
 * @return the device string to be opened
 */
std::string cAlsaDevice::BuildDeviceString(const char *device, bool passthrough, int sampleRate, int channels)
{
	if (!ShouldAppendAES() || !strcmp(device, "null"))
		return device;

	int aes3 = GetIEC958SampleRateCode(sampleRate, channels, passthrough);

	char aes[80];
	snprintf(aes, sizeof(aes), "%sAES0=%d,AES1=%d,AES2=0,AES3=%d",
		strchr(device, ':') ? "," : ":",
		(passthrough ? IEC958_AES0_NONAUDIO : 0) | IEC958_AES0_CON_NOT_COPYRIGHT | IEC958_AES0_CON_EMPHASIS_NONE,
		IEC958_AES1_CON_ORIGINAL | IEC958_AES1_CON_PCM_CODER,
		aes3);

	return std::string(device) + aes;
}

/**
 * Close the device and open it with another device string (e.g. other AES parameters)
 *
 * If the device can't be opened, the plain device or the null device is opened,
 * so there is always a valid pcm handle.
 *
 * @param deviceString  the device string to be opened
 *
 * @return true, if the requested device string could be opened
 */
bool cAlsaDevice::ReopenDevice(const std::string &deviceString)
{
	LOGDEBUG2(L_SOUND, "audio: %s: reopen '%s' as '%s'", __FUNCTION__, m_openedDevice.c_str(), deviceString.c_str());

	if (m_pPCMHandle) {
		snd_pcm_close(m_pPCMHandle);
		m_pPCMHandle = nullptr;
	}

	std::vector<std::string> candidates = { deviceString, m_deviceName, "null" };
	for (const std::string &candidate : candidates) {
		int err = snd_pcm_open(&m_pPCMHandle, candidate.c_str(), SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK);
		if (err < 0) {
			LOGERROR("audio: %s: could not open device '%s' error: %s", __FUNCTION__, candidate.c_str(), snd_strerror(err));
			m_pPCMHandle = nullptr;
			continue;
		}

		if ((err = snd_pcm_nonblock(m_pPCMHandle, 0)) < 0)
			LOGERROR("audio: %s: can't set block mode: %s", __FUNCTION__, snd_strerror(err));

		m_openedDevice = candidate;
		RememberCard();

		// not every device accepts AES parameters (e.g. "default" or "plughw"), use it without
		if (candidate == m_deviceName && candidate != deviceString) {
			LOGWARNING("audio: %s: device '%s' doesn't accept AES parameters, use it without", __FUNCTION__, m_deviceName.c_str());
			m_aesUnsupported = true;
			return true;
		}

		return candidate == deviceString;
	}

	LOGFATAL("audio: %s: could not open any device", __FUNCTION__);
	return false;
}

/**
 * Find alsa device giving some search hints
 *
 * @param devname          interface identification (e.g. "pcm")
 * @param hint             string to compare with device name hints
 *
 * @return   an opened alsa device name if successful, nullptr otherwise
 *           NOTE: Returned string is allocated and must be freed by caller
 */
char *cAlsaDevice::FindDevice(const char *devname, const char *hint)
{
	char **hints;
	int err;
	char **n;
	char *name;

	err = snd_device_name_hint(-1, devname, (void ***)&hints);
	if (err != 0) {
		LOGWARNING("audio: %s: Cannot get device names for %s!", __FUNCTION__, hint);
		return nullptr;
	}

	n = hints;
	while (*n != nullptr) {
		name = snd_device_name_get_hint(*n, "NAME");

		if (name && strstr(name, hint)) {
			if (OpenDevice(name)) {
				snd_device_name_free_hint((void **)hints);
				return name;
			}
		}

		if (name)
			free(name);
		n++;
	}

	snd_device_name_free_hint((void **)hints);
	return nullptr;
}

/**
 * Search for an alsa pcm device and open it
 *
 * @return true, if a device could be opened
 */
bool cAlsaDevice::InitDevice(void)
{
	char *device = nullptr;
	bool freeDevice = false;  // track if device needs to be freed
	int err;
	LOGDEBUG2(L_SOUND, "audio: %s", __FUNCTION__);

	// try user set device
	device = OpenDevice(getenv("ALSA_DEVICE"));
	if (!device)
		device = OpenDevice(m_pPCMDevice);

	// walkthrough hdmi: devices
	if (!device) {
		LOGDEBUG2(L_SOUND, "audio: %s: Try hdmi: devices...", __FUNCTION__);
		device = FindDevice("pcm", "hdmi:");
		freeDevice = (device != nullptr);  // FindAlsaDevice allocates memory
	}

	// Rockchip mainline kernel
	if (!device) {
		LOGDEBUG2(L_SOUND, "audio: %s: Try default:CARD=hdmisound devices...", __FUNCTION__);
		device = FindDevice("pcm", "default:CARD=hdmisound");
		freeDevice = (device != nullptr);  // FindAlsaDevice allocates memory
	}

	// walkthrough default: devices
	if (!device) {
		LOGDEBUG2(L_SOUND, "audio: %s: Try default: devices...", __FUNCTION__);
		device = FindDevice("pcm", "default:");
		freeDevice = (device != nullptr);  // FindAlsaDevice allocates memory
	}

	// try default device
	if (!device) {
		LOGDEBUG2(L_SOUND, "audio: %s: Try default device...", __FUNCTION__);
		device = OpenDevice("default");
	}

	// use null device
	if (!device) {
		LOGDEBUG2(L_SOUND, "audio: %s: Try null device...", __FUNCTION__);
		device = OpenDevice("null");
	}

	if (!device) {
		LOGERROR("audio: %s: could not open any device!", __FUNCTION__);
		return false;
	}

	if (!strcmp(device, "null"))
		LOGWARNING("audio: %s: using device '%s'", __FUNCTION__, device);
	else
		LOGINFO("audio: using device '%s'", device);

	// Free device string if it was allocated by FindAlsaDevice
	if (freeDevice)
		free(device);

	if ((err = snd_pcm_nonblock(m_pPCMHandle, 0)) < 0) {
		LOGERROR("audio: %s: can't set block mode: %s", __FUNCTION__, snd_strerror(err));
	}

	return true;
}

/**
 * Initialize the ALSA mixer
 */
void cAlsaDevice::InitMixer(void)
{
	const char *device;
	const char *channel;
	snd_mixer_t *alsaMixer = nullptr;
	snd_mixer_elem_t *alsaMixerElem;

	if (!(device = getenv("ALSA_MIXER"))) {
		if (!(device = m_pMixerDevice)) {
			device = "default";
		}
	}
	if (!(channel = getenv("ALSA_MIXER_CHANNEL"))) {
		if (!(channel = m_pMixerChannel)) {
			channel = "PCM";
		}
	}
	if (m_pMixer) {
		snd_mixer_close(m_pMixer);
		m_pMixer = nullptr;
		m_pMixerElem = nullptr;
	}

	LOGDEBUG2(L_SOUND, "audio: %s: mixer %s - %s open", __FUNCTION__, device, channel);
	if (snd_mixer_open(&alsaMixer, 0) >= 0 && alsaMixer && snd_mixer_attach(alsaMixer, device) >= 0
		&& snd_mixer_selem_register(alsaMixer, nullptr, nullptr) >= 0
		&& snd_mixer_load(alsaMixer) >= 0) {

		const char *const alsaMixerElem_name = channel;

		alsaMixerElem = snd_mixer_first_elem(alsaMixer);
		while (alsaMixerElem) {
			const char *name;

			name = snd_mixer_selem_get_name(alsaMixerElem);
			if (!strcasecmp(name, alsaMixerElem_name)) {
				snd_mixer_selem_get_playback_volume_range(alsaMixerElem, &m_mixerMin, &m_mixerMax);
				LOGDEBUG2(L_SOUND, "audio: %s: %s mixer found %ld - %ld", __FUNCTION__, channel, m_mixerMin, m_mixerMax);
				break;
			}

			alsaMixerElem = snd_mixer_elem_next(alsaMixerElem);
		}

		m_pMixer = alsaMixer;
		m_pMixerElem = alsaMixerElem;
	} else {
		LOGERROR("audio: %s: can't open mixer '%s'", __FUNCTION__, device);
		if (alsaMixer)
			snd_mixer_close(alsaMixer);
	}
}

/**
 * Setup ALSA audio for requested format
 *
 * @param channels      Channels requested
 * @param sample_rate   SampleRate requested
 * @param passthrough   use pass-through (AC-3, ...) device
 * @param downmix       downmix to stereo
 *
 * @retval 0            everything ok
 * @retval -1           something gone wrong
 */
int cAlsaDevice::Setup(int channels, int sample_rate, bool passthrough, int downmix)
{
	int err;
	m_downmix = downmix;
	m_useMmap = false;

	// The IEC958 channel status is set, when the device is opened, so reopen it,
	// if the passthrough state or the sample rate changed.
	// Some HDMI outputs (e.g. Amlogic) are configured only, when the stream starts after the
	// device was opened. New hw params with another number of channels keep the old HDMI
	// configuration (e.g. the receiver shows 2.0 instead of 5.1), so reopen it then, too.
	std::string deviceString = BuildDeviceString(m_deviceName.c_str(), passthrough, sample_rate, channels);
	bool channelsChanged = m_setupChannels && channels != m_setupChannels;
	if (!m_deviceName.empty() && (deviceString != m_openedDevice || channelsChanged) && !ReopenDevice(deviceString))
		return -1;
	m_setupChannels = channels;

	// the hw params can only be changed in the OPEN, SETUP and PREPARED state
	snd_pcm_state_t pcmState = snd_pcm_state(m_pPCMHandle);
	if (pcmState != SND_PCM_STATE_OPEN && pcmState != SND_PCM_STATE_SETUP && pcmState != SND_PCM_STATE_PREPARED) {
		LOGDEBUG2(L_SOUND, "audio: %s: drop the pcm in state %s", __FUNCTION__, snd_pcm_state_name(pcmState));
		if ((err = snd_pcm_drop(m_pPCMHandle)) < 0)
			LOGERROR("audio: %s: snd_pcm_drop(): %s", __FUNCTION__, snd_strerror(err));
	}

	// fill hw params
	snd_pcm_hw_params_t *hwparams;
	snd_pcm_hw_params_alloca(&hwparams);
	if ((err = snd_pcm_hw_params_any(m_pPCMHandle, hwparams)) < 0) {
		LOGERROR("audio: %s: Read HW config failed (%s)", __FUNCTION__, snd_strerror(err));
		return -1;
	}

	// pre-test mmap access
	if (!snd_pcm_hw_params_test_access(m_pPCMHandle, hwparams, SND_PCM_ACCESS_MMAP_INTERLEAVED))
		m_useMmap = true;

	// pre-test, if sample rate could be set near requested rate
	m_hwSampleRate = sample_rate;
	if ((err = snd_pcm_hw_params_set_rate_near(m_pPCMHandle, hwparams, &m_hwSampleRate, nullptr)) < 0) {
		LOGERROR("audio: %s: SampleRate %d not supported (%s)", __FUNCTION__, sample_rate, snd_strerror(err));
		return -1;
	}
	if ((int)m_hwSampleRate != sample_rate) {
		// the receiver can't decode a bitstream with another sample rate
		if (passthrough) {
			LOGERROR("audio: %s: passthrough needs a sample rate of %d, but the device only offers %d", __FUNCTION__, sample_rate, m_hwSampleRate);
			return -1;
		}
		LOGDEBUG2(L_SOUND, "audio: %s: sample_rate %d m_hwSampleRate %d", __FUNCTION__, sample_rate, m_hwSampleRate);
	}

	// pre-test, if channels could be set near requested channels or if a donwmix is necessary
	m_hwNumChannels = channels;
	if ((err = snd_pcm_hw_params_set_channels_near(m_pPCMHandle, hwparams, &m_hwNumChannels)) < 0)
		LOGWARNING("audio: %s: %d channels not supported! %s", __FUNCTION__, m_hwNumChannels, snd_strerror(err));
	if ((int)m_hwNumChannels != channels) {
		if (passthrough) {
			LOGERROR("audio: %s: passthrough needs %d channels, but the device only offers %d", __FUNCTION__, channels, m_hwNumChannels);
			return -1;
		}
		// force downmix without respect to the setup menu entry
		m_downmix = 1;
	}

	// pre-test setting buffer time
	unsigned bufferTimeUs = 100'000;
	if ((err = snd_pcm_hw_params_set_buffer_time_near(m_pPCMHandle, hwparams, &bufferTimeUs, nullptr)) < 0)
		LOGWARNING("audio: %s: bufferTime %d not supported! %s", __FUNCTION__, bufferTimeUs, snd_strerror(err));

	// set params (a bitstream must not be resampled)
	if ((err = snd_pcm_set_params(m_pPCMHandle, SND_PCM_FORMAT_S16,
		m_useMmap ? SND_PCM_ACCESS_MMAP_INTERLEAVED : SND_PCM_ACCESS_RW_INTERLEAVED,
		m_hwNumChannels, m_hwSampleRate, passthrough ? 0 : 1, bufferTimeUs))) {

		snd_pcm_state_t state = snd_pcm_state(m_pPCMHandle);
		LOGERROR("audio: %s: set params error: %s\n"
			"           Requested: Channels %d SampleRate %d\n"
			"           Try to set: HWChannels %d HWSampleRate %d\n"
			"           Format %s , use mmap: %s\n"
			"           AlsaBufferTime %dms pcm state: %s",
			__FUNCTION__, snd_strerror(err),
			channels, sample_rate,
			m_hwNumChannels, m_hwSampleRate,
			snd_pcm_format_name(SND_PCM_FORMAT_S16), m_useMmap ? "yes" : "no",
			bufferTimeUs / 1000, snd_pcm_state_name(state));
		return -1;
	}

	// get the currently set hw params
	if ((err = snd_pcm_hw_params_current(m_pPCMHandle, hwparams)) < 0) {
		LOGERROR("audio: %s: Reading current HW config failed (%s)", __FUNCTION__, snd_strerror(err));
		return -1;
	}

	snd_pcm_hw_params_get_rate(hwparams, &m_hwSampleRate, nullptr);
	snd_pcm_hw_params_get_channels(hwparams, &m_hwNumChannels);

	snd_pcm_uframes_t periodSize;
	snd_pcm_uframes_t bufferSize;
	snd_pcm_get_params(m_pPCMHandle, &bufferSize, &periodSize);
	snd_pcm_hw_params_get_buffer_time(hwparams, &bufferTimeUs, nullptr);

	m_bufferSizeFrames = bufferSize;
	m_periodSizeFrames = periodSize;

	auto alsaMap = GetChannelLayoutAsArray();
	std::string channelMapString;
	for (size_t i = 0; i < alsaMap.size(); i++) {
		channelMapString += alsaMap[i];
		if (i < alsaMap.size() - 1)
			channelMapString += " ";
	}

	m_passthroughActive = passthrough;

	snd_pcm_state_t state = snd_pcm_state(m_pPCMHandle);
	LOGINFO("audio: %s:\n"
		"           Requested: Channels %d (%s) SampleRate %d%s\n"
		"           Set: HWChannels %d HWSampleRate %d\n"
		"           Format %s, use mmap: %s\n"
		"           AlsaBufferTime %dms, pcm state: %s\n"
		"           periodSize %lu frames, bufferSize %lu frames",
		__FUNCTION__,
		channels, channelMapString.c_str(), sample_rate, passthrough ? " -> passthrough" : " -> PCM",
		m_hwNumChannels, m_hwSampleRate,
		snd_pcm_format_name(SND_PCM_FORMAT_S16), m_useMmap ? "yes" : "no",
		bufferTimeUs / 1000, snd_pcm_state_name(state),
		(unsigned long)periodSize, (unsigned long)m_bufferSizeFrames);

	return 0;
}

/**
 * Wait until data can be written or read to/from the device
 * (Timeout is 150ms currently)
 *
 * snd_pcm_set_params() sets the start threshold to the full buffer and the
 * wakeup threshold to one period. A bitstream is written in complete bursts,
 * which don't fit exactly into the buffer (e.g. 3 AC-3 bursts of 1536 frames
 * leave 192 of 4800 frames free). Then the pcm neither starts by itself nor
 * gets a period free, so it is started here instead of waiting for the timeout.
 *
 * @return 0, if timeout occured
 *         1, if device is ready
 *         negative error code, in case of an error
 */
int cAlsaDevice::WaitUntilReady(void)
{
	if (snd_pcm_state(m_pPCMHandle) == SND_PCM_STATE_PREPARED) {
		snd_pcm_sframes_t avail = snd_pcm_avail_update(m_pPCMHandle);
		if (avail >= 0 && (snd_pcm_uframes_t)avail < m_periodSizeFrames) {
			LOGDEBUG2(L_SOUND, "audio: %s: start with %lu of %lu frames buffered", __FUNCTION__,
				(unsigned long)(m_bufferSizeFrames - avail), (unsigned long)m_bufferSizeFrames);
			snd_pcm_start(m_pPCMHandle);
		}
	}

	// check, if the alsa device is ready for input
	int ret = snd_pcm_wait(m_pPCMHandle, 150);
	if (ret < 0)
		LOGDEBUG2(L_SOUND, "audio: %s: Handle error in wait", __FUNCTION__);
	else if (ret == 0) {
		snd_pcm_state_t state = snd_pcm_state(m_pPCMHandle);
		LOGERROR("audio: %s: snd_pcm_wait() timeout (state %s)", __FUNCTION__, snd_pcm_state_name(state));
		if (state == SND_PCM_STATE_PREPARED) {
			LOGDEBUG2(L_SOUND, "audio: %s: force start", __FUNCTION__);
			snd_pcm_start(m_pPCMHandle);
		}
	}

	return ret;
}

/**
 * Write data to the output device
 *
 * @param data             interleaved samples
 * @param framesToWrite    number of frames to write
 *
 * @return number of written frames, or negative error code in case of an error
 */
int cAlsaDevice::Write(const void *data, int framesToWrite)
{
	if (m_useMmap)
		return snd_pcm_mmap_writei(m_pPCMHandle, data, framesToWrite);

	return snd_pcm_writei(m_pPCMHandle, data, framesToWrite);
}

/**
 * Check, if all frames have been written
 *
 * @param framesWritten   number of frames, which were written (or a negative ALSA error code)
 * @param framesToWrite   number of frames, which should have been written
 *
 * @retval true           all frames have been written or we should try again later
 * @retval false          not all frames have been written or an error occured
 */
bool cAlsaDevice::CheckWrittenFrames(int framesWritten, int framesToWrite)
{
	if (framesWritten == -EAGAIN) {
		return true;
	} else if (framesWritten < 0) {
		LOGWARNING("audio: %s: writei failed: %s", __FUNCTION__, snd_strerror(framesWritten));
		if (snd_pcm_recover(m_pPCMHandle, framesWritten, 0) < 0)
			LOGERROR("audio: %s: failed to recover from writei: %s", __FUNCTION__, snd_strerror(framesWritten));

		return false;
	} else if (framesWritten != framesToWrite) {
		LOGWARNING("audio: %s: not all frames written", __FUNCTION__);

		return false;
	}

//	LOGDEBUG2(L_SOUND, "audio: %s: %d frames (%dms) written", __FUNCTION__, framesWritten, FramesToMs(framesWritten));
	return true;
}

/**
 * Flush ALSA buffers internally
 *
 * @param drop       force a snd_pcm_drop of the audio frames already in the kernel
 */
void cAlsaDevice::FlushBuffers(bool drop)
{
	snd_pcm_state_t state = snd_pcm_state(m_pPCMHandle);
	if (state == SND_PCM_STATE_OPEN)
		return;

	LOGDEBUG2(L_SOUND, "audio: %s entered in pcm state %s", __FUNCTION__, snd_pcm_state_name(state));

	int err;
	if (m_passthroughActive && !drop) {
		switch (state) {
			case SND_PCM_STATE_SETUP:
			case SND_PCM_STATE_XRUN:
			case SND_PCM_STATE_DRAINING:
				err = snd_pcm_prepare(m_pPCMHandle);
				if (err < 0)
					LOGERROR("audio: %s: snd_pcm_prepare(): %s", __FUNCTION__, snd_strerror(err));
				break;
			default:
				break;
		}
	} else {
		err = snd_pcm_drop(m_pPCMHandle);
		if (err < 0)
			LOGERROR("audio: %s: snd_pcm_drop(): %s", __FUNCTION__, snd_strerror(err));
		err = snd_pcm_prepare(m_pPCMHandle);
		if (err < 0)
			LOGERROR("audio: %s: snd_pcm_prepare(): %s", __FUNCTION__, snd_strerror(err));
	}

	state = snd_pcm_state(m_pPCMHandle);
	LOGDEBUG2(L_SOUND, "audio: %s left in pcm state %s", __FUNCTION__, snd_pcm_state_name(state));
}

/**
 * Get the current hardware audio delay in frames (0, if it is unknown)
 */
int cAlsaDevice::GetHwDelayFrames(void)
{
	snd_pcm_sframes_t delayFrames;

	if (snd_pcm_delay(m_pPCMHandle, &delayFrames) < 0)
		delayFrames = 0L;

	return delayFrames;
}

/**
 * Handle an alsa error
 *
 * @param error    error code of an alsa function
 *
 * @return true, if an audio underrun happened, false otherwise
 */
bool cAlsaDevice::HandleError(int error)
{
	bool underrunHappened = snd_pcm_state(m_pPCMHandle) == SND_PCM_STATE_XRUN;

	int err = snd_pcm_recover(m_pPCMHandle, error, 0);

	if (err < 0) {
		LOGERROR("audio: %s: Cannot recover from %d (%s), state=%s",
			__FUNCTION__, error, snd_strerror(error), snd_pcm_state_name(snd_pcm_state(m_pPCMHandle)));

		return underrunHappened;
	}

	LOGDEBUG2(L_SOUND, "audio: %s: recovered %d (%s), state=%s",
			__FUNCTION__, error, snd_strerror(error), snd_pcm_state_name(snd_pcm_state(m_pPCMHandle)));

	return underrunHappened;
}

/**
 * Get the number of frames that could be written to the device
 *
 * @param sync     synchronize with hardware first
 *
 * @return number of frames, that could be written or
 *         negative error code in case of an error
 */
int cAlsaDevice::GetAvailableBufferFrames(bool sync)
{
	snd_pcm_state_t state = snd_pcm_state(m_pPCMHandle);
	if (state != SND_PCM_STATE_RUNNING &&
	    state != SND_PCM_STATE_PREPARED &&
	    state != SND_PCM_STATE_PAUSED) {
		LOGWARNING("audio: %s: invalid PCM state %s", __FUNCTION__, snd_pcm_state_name(state));

		return -EBADFD;
	}

	// query available space in alsa buffer
	int availableFrames = sync
		? snd_pcm_avail(m_pPCMHandle)
		: snd_pcm_avail_update(m_pPCMHandle);

	if (availableFrames == -EAGAIN)
		LOGDEBUG2(L_SOUND, "audio: %s: -EAGAIN", __FUNCTION__);
	else if (availableFrames < 0)
		LOGWARNING("audio: %s: snd_pcm_avail%s() failed: %s", __FUNCTION__, sync ? "" : "_update", snd_strerror(availableFrames));

	return availableFrames;
}

/**
 * Set alsa mixer volume (0-1000)
 *
 * @param volume      volume (0 .. 1000)
 */
void cAlsaDevice::SetVolume(int volume)
{
	long v;
	if (m_pMixer && m_pMixerElem) {
		// map 0 .. 1000 to the volume range of the mixer element (which doesn't need to start at 0)
		v = m_mixerMin + (long)((int64_t)volume * (m_mixerMax - m_mixerMin) / 1000);
		snd_mixer_selem_set_playback_volume(m_pMixerElem, SND_MIXER_SCHN_FRONT_LEFT, v);
		snd_mixer_selem_set_playback_volume(m_pMixerElem, SND_MIXER_SCHN_FRONT_RIGHT, v);
	}
}

/**
 * FFmpeg does not have channels called "RL" or "RR"
 * So "rename" Alsas RL (rear left) and RR (rear right) to
 * FFmpegs BL (back left) and BR (back right) to make the channelmap
 * filter parser happy.
 *
 * @param alsaName    alsa channel name (nullptr: unknown position)
 *
 * @return            FFmpeg channel name (nullptr, if the position is unknown)
 *
 * @ingroup audio
 */
static const char *alsaToFFmpegChannel(const char *alsaName)
{
	if (!alsaName)                  // unknown channel position
		return nullptr;

	if (!strcmp(alsaName, "RL")) return "BL";
	if (!strcmp(alsaName, "RR")) return "BR";

	return alsaName;
}

/**
 * Get the channel layout of the current ALSA PCM handle as an array of strings
 *
 * @ingroup audio
 */
std::vector<std::string> cAlsaDevice::GetChannelLayoutAsArray(void)
{
	std::vector<std::string> layout;
	snd_pcm_chmap_t *map = snd_pcm_get_chmap(m_pPCMHandle);
	if (!map)
		return layout;

	for (unsigned int i = 0; i < map->channels; i++) {
		const char *name = alsaToFFmpegChannel(snd_pcm_chmap_name(static_cast<snd_pcm_chmap_position>(map->pos[i])));
		if (!name)
			continue;
		layout.push_back(std::string(name));
	}
	free(map);
	return layout;
}
