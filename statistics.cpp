// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file statistics.cpp
 * Statistics
 *
 * @copyright 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include <cstring>
#include <string>

#include <vdr/font.h>
#include <vdr/i18n.h>

#include "audio.h"
#include "audiodecoder.h"
#include "config.h"
#include "device.h"
#include "statistics.h"

/**
 * Get a readable name of a codec for the statistics
 *
 * @param codec     FFmpeg name of the codec (e.g. "eac3")
 * @param profile   profile of the codec (e.g. "DTS-HD MA" or empty)
 * @return          e.g. "E-AC-3" or "DTS-HD MA"
 *
 * @ingroup statistics
 */
static std::string CodecLabel(const std::string &codec, const std::string &profile)
{
	static const struct { const char *codec; const char *label; } labels[] = {
		{ "mpeg2video", "MPEG-2" }, { "h264", "H.264" }, { "hevc", "HEVC" },
		{ "ac3", "AC-3" }, { "eac3", "E-AC-3" }, { "dts", "DTS" }, { "truehd", "TrueHD" },
		{ "mp2", "MP2" }, { "mp3", "MP3" }, { "aac", "AAC" }, { "aac_latm", "AAC-LATM" },
		{ "pcm_dvd", "LPCM" },
	};

	// the DTS profiles name the format (e.g. "DTS-HD MA")
	if (codec == "dts" && !profile.empty())
		return profile;

	std::string label = codec;
	for (const auto &l : labels) {
		if (codec == l.codec)
			label = l.label;
	}

	return profile.empty() ? label : label + " (" + profile + ")";
}

/**
 * Get the codecs of a passthrough mask for the statistics
 *
 * @param mask      CODEC_* bit mask
 * @return          e.g. "AC-3 E-AC-3" or "-", if the mask is empty
 *
 * @ingroup statistics
 */
static std::string PassthroughCodecs(int mask)
{
	std::string codecs;

	if (mask & CODEC_AC3)    codecs += " AC-3";
	if (mask & CODEC_EAC3)   codecs += " E-AC-3";
	if (mask & CODEC_DTS)    codecs += " DTS";
	if (mask & CODEC_DTSHD)  codecs += " DTS-HD";
	if (mask & CODEC_TRUEHD) codecs += " TrueHD";

	return codecs.empty() ? "-" : codecs.substr(1);
}

/**
 * Get the texts of the statistics: the played streams, the display and the audio output
 *
 * Each function creates the current text of a line, so the lines are updated,
 * while they are shown.
 *
 * @param device    the device
 *
 * @return the functions, which create the texts of the lines
 */
std::vector<std::function<cString(void)>> StatisticsTexts(cOutputDevice *device)
{
	cDeviceConfig *config = device->Config();

	return {
		// video
		[=]() {
			if (device->IsDetached())
				return cString(tr("Device detached"));
			sVideoStreamInfo video = config->GetVideoStreamInfo();
			if (video.codec.empty())
				return cString(tr("Video: none"));
			return cString::sprintf(tr("Video: %s %dx%d%s, %.2f fps"), CodecLabel(video.codec, "").c_str(),
				video.width, video.height, video.interlaced ? "i" : "p", video.frameRate);
		},
		[=]() {
			return cString::sprintf(tr("Video decoder: %s (%s)"), config->CurrentDecoderName, config->CurrentDecoderType);
		},
		[=]() {
			const char *deinterlacer = config->GetVideoStreamInfo().deinterlacer;
			return cString::sprintf(tr("Deinterlacer: %s"), !strcmp(deinterlacer, "off") ? trVDR("off") : tr(deinterlacer));
		},
		[=]() {
			return cString::sprintf(tr("Display: %dx%d@%.2f%s, %s"), config->CurrentDrmMode.width, config->CurrentDrmMode.height,
				config->CurrentDrmMode.refreshRateHz, config->CurrentDrmMode.interlaced ? "i" : "",
				config->StatHdrActive ? "HDR" : "SDR");
		},
		[=]() {
			int duped;
			int dropped;
			int counter;
			device->GetStats(&duped, &dropped, &counter);
			return cString::sprintf(tr("Frames duped(%d) dropped(%d) total(%d)"), duped, dropped, counter);
		},
		[=]() {
			const cTsVideoCheck &check = device->GetTsVideoCheck();
			return cString::sprintf(tr("Video TS packets lost(%d) damaged(%d) scrambled(%d)"), check.GetLostPackets(),
				check.GetErrorPackets(), check.GetScrambledPackets());
		},
		[=]() {
			const cTsVideoCheck &check = device->GetTsVideoCheck();
			return cString::sprintf(tr("Video TS packets before start lost(%d) damaged(%d)"), check.GetLostPacketsBeforeStart(),
				check.GetErrorPacketsBeforeStart());
		},

		// audio
		[=]() {
			sAudioStreamInfo audio = config->GetAudioStreamInfo();
			if (audio.codec.empty())
				return cString(tr("Audio: none"));
			std::string codec = CodecLabel(audio.codec, audio.profile);
			// the stream format of a bitstream is only known from the mediaplayer
			if (!audio.sampleRate || !audio.channels)
				return cString::sprintf(tr("Audio: %s"), codec.c_str());
			return cString::sprintf(tr("Audio: %s, %d Hz, %d channels"), codec.c_str(), audio.sampleRate, audio.channels);
		},
		[=]() {
			sAudioStreamInfo audio = config->GetAudioStreamInfo();
			if (audio.codec.empty())
				return cString(tr("Audio output: none"));
			if (audio.encoded)
				return cString::sprintf(tr("Audio output: encoded to AC-3, %d Hz, %d channels"), audio.outputSampleRate, audio.outputChannels);
			return cString::sprintf(audio.passthrough ? tr("Audio output: passthrough, %d Hz, %d channels") : tr("Audio output: PCM, %d Hz, %d channels"),
				audio.outputSampleRate, audio.outputChannels);
		},
		[=]() {
			cAudioStream *audio = device->Audio();
			return cString::sprintf(tr("Audio device: %s"), audio ? audio->GetDeviceName().c_str() : "-");
		},
		[=]() {
			cAudioStream *audio = device->Audio();
			int offsetMs;
			if (!audio || !device->GetAvOffsetMs(offsetMs))
				return cString(tr("A/V offset: none"));
			return cString::sprintf(tr("A/V offset: %d ms, audio buffer: %d ms"), offsetMs, audio->GetUsedRingbufferMs());
		},
		[=]() {
			cAudioStream *audio = device->Audio();
			// in automatic mode the codecs of the sink's ELD are passed through
			if (audio && device->IsPassthroughOn() && config->ConfigAudioPassthroughAuto && audio->GetEldPassthroughMask() >= 0)
				return cString::sprintf(" %s (%s)", *device->PassthroughString(), PassthroughCodecs(audio->GetEldPassthroughMask()).c_str());
			return cString::sprintf(" %s", *device->PassthroughString());
		}
	};
}

/**
 * Open, update or close the overlay
 *
 * Called in VDR's main thread, which draws the OSDs. The texts are updated
 * every second. While the device is detached, the overlay isn't shown.
 */
void cStatisticsOverlay::Update(void)
{
	if (!m_shown || m_pDevice->IsDetached()) {
		Close();
		return;
	}

	if (m_pOsd && !m_timer.TimedOut())
		return;
	m_timer.Set(UPDATE_MS);

	if (m_texts.empty())
		m_texts = StatisticsTexts(m_pDevice);

	const cFont *font = cFont::GetFont(fontSml);
	int width = cOsd::OsdWidth();
	int height = m_texts.size() * font->Height() + 2 * BORDER;

	if (!m_pOsd) {
		m_pOsd = cOsdProvider::NewOsd(cOsd::OsdLeft(), cOsd::OsdTop(), OSD_LEVEL);
		tArea area = { 0, 0, width - 1, height - 1, 32 };
		if (m_pOsd->CanHandleAreas(&area, 1) != oeOk)
			area.bpp = 8;
		m_pOsd->SetAreas(&area, 1);
	}

	m_pOsd->DrawRectangle(0, 0, width - 1, height - 1, BACKGROUND);
	int y = BORDER;
	for (auto &text : m_texts) {
		m_pOsd->DrawText(BORDER, y, text(), clrWhite, clrTransparent, font, width - 2 * BORDER);
		y += font->Height();
	}
	m_pOsd->Flush();
}
