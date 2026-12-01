// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file audioprocessor.cpp
 * Audio Manipulation Interface
 *
 * @copyright 2009 - 2014 by Johns.  All Rights Reserved.
 * @copyright 2018 by zille.  All Rights Reserved.
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>

extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/samplefmt.h>
}

#include "audioprocessor.h"
#include "logger.h"

/******************************************************************************
 * Audio Manipulation
 *****************************************************************************/

/**
 * Create a new audio processor
 *
 * @param bytesPerSample   bytes per sample (hardcoded to 2, signed 16 bit samples)
 */
cAudioProcessor::cAudioProcessor(const int bytesPerSample)
	: m_bytesPerSample(bytesPerSample)
{
}

/**
 * Normalize audio samples
 *
 * @param samples   sample buffer
 * @param count     number of bytes in sample buffer
 */
void cAudioProcessor::Normalize(int16_t *samples, int count)
{
	int i;
	int l;
	int n;
	uint32_t avg;
	int factor;
	int16_t *data;

	// average samples
	l = count / m_bytesPerSample;
	data = samples;
	do {
		n = l;
		if (m_normalizeCounter + n > NORMALIZE_SAMPLES) {
			n = NORMALIZE_SAMPLES - m_normalizeCounter;
		}
		avg = m_normalizeAverage[m_normalizeIndex];
		for (i = 0; i < n; ++i) {
			int t;

			t = data[i];
			avg += (t * t) / NORMALIZE_SAMPLES;
		}
		m_normalizeAverage[m_normalizeIndex] = avg;
		m_normalizeCounter += n;
		if (m_normalizeCounter >= NORMALIZE_SAMPLES) {
			if (m_normalizeReady < NORMALIZE_MAX_INDEX) {
				m_normalizeReady++;
			} else {
				avg = 0;
				for (i = 0; i < NORMALIZE_MAX_INDEX; ++i) {
					avg += m_normalizeAverage[i] / NORMALIZE_MAX_INDEX;
				}

			// calculate normalize factor
			if (avg > 0) {
				factor = ((INT16_MAX / 8) * 1000U) / (uint32_t) sqrt(avg);
				// smooth normalize
				m_normalizeFactor = (m_normalizeFactor * 500 + factor * 500) / 1000;
				if (m_normalizeFactor < NORMALIZE_MIN_FACTOR) {
					m_normalizeFactor = NORMALIZE_MIN_FACTOR;
				}
				if (m_normalizeFactor > m_normalizeMaxFactor) {
					m_normalizeFactor = m_normalizeMaxFactor;
				}
			} else {
				factor = 1000;
			}
			LOGDEBUG2(L_SOUND, "audio: %s: avg %8u, fac=%6.3f, norm=%6.3f", __FUNCTION__,
				avg, factor / 1000.0, m_normalizeFactor / 1000.0);
			}

			m_normalizeIndex = (m_normalizeIndex + 1) % NORMALIZE_MAX_INDEX;
			m_normalizeCounter = 0;
			m_normalizeAverage[m_normalizeIndex] = 0U;
		}
		data += n;
		l -= n;
	} while (l > 0);

	// apply normalize factor
	for (i = 0; i < count / m_bytesPerSample; ++i) {
		int t;

		t = (samples[i] * m_normalizeFactor) / 1000;
		if (t < INT16_MIN) {
			t = INT16_MIN;
		} else if (t > INT16_MAX) {
			t = INT16_MAX;
		}
		samples[i] = t;
	}
}

/**
 * Set normalize volume parameters
 *
 * @param maxfac         max. factor of normalize / 1000
 */
void cAudioProcessor::SetNormalizer(int maxfac)
{
	m_normalizeMaxFactor = maxfac;
}

/** Reset the normalizer to the default factor */
void cAudioProcessor::ResetNormalizer(void)
{
	m_normalizeCounter = 0;
	m_normalizeIndex = 0;
	m_normalizeReady = 0;

	for (int i = 0; i < NORMALIZE_MAX_INDEX; ++i)
		m_normalizeAverage[i] = 0U;

	m_normalizeFactor = NORMALIZE_DEFAULT_FACTOR;
}

/**
 * Compress audio samples
 *
 * @param samples   sample buffer
 * @param count     number of bytes in sample buffer
 */
void cAudioProcessor::Compress(int16_t *samples, int count)
{
	int maxSample;
	int i;
	int factor;

	// find loudest sample
	maxSample = 0;
	for (i = 0; i < count / m_bytesPerSample; ++i) {
		int t;

		t = abs(samples[i]);
		if (t > maxSample) {
			maxSample = t;
		}
	}

	// calculate compression factor
	if (maxSample > 0) {
		factor = (INT16_MAX * 1000) / maxSample;
		// smooth compression
		m_compressionFactor = (m_compressionFactor * 950 + factor * 50) / 1000;
		if (m_compressionFactor > factor) {
			m_compressionFactor = factor;	// no clipping
		}
		if (m_compressionFactor > m_compressionMaxFactor) {
			m_compressionFactor = m_compressionMaxFactor;
		}
	} else {
		return; // silent nothing todo
	}

	LOGDEBUG2(L_SOUND, "audio: %s: max %5d, fac=%6.3f, com=%6.3f", __FUNCTION__,
		maxSample, factor / 1000.0, m_compressionFactor / 1000.0);

	// apply compression factor
	for (i = 0; i < count / m_bytesPerSample; ++i) {
		int t;

		t = (samples[i] * m_compressionFactor) / 1000;
		if (t < INT16_MIN) {
			t = INT16_MIN;
		} else if (t > INT16_MAX) {
			t = INT16_MAX;
		}
		samples[i] = t;
	}
}

/**
 * Set volume compression parameters
 *
 * @param maxfac        max. factor of compression / 1000
 */
void cAudioProcessor::SetCompressor(int maxfac)
{
	m_compressionMaxFactor = maxfac;

	if (!m_compressionFactor)
		m_compressionFactor = COMPRESSION_DEFAULT_FACTOR;

	if (m_compressionFactor > m_compressionMaxFactor)
		m_compressionFactor = m_compressionMaxFactor;
}

/** Reset the compressor to the default factor */
void cAudioProcessor::ResetCompressor(void)
{
	// reset audio processing values
	m_compressionFactor = COMPRESSION_DEFAULT_MAX_FACTOR;
	if (m_compressionFactor > m_compressionMaxFactor)
		m_compressionFactor = m_compressionMaxFactor;
}

/**
 * Set equalizer bands
 *
 * @param band      setting frequenz bands
 */
void cAudioProcessor::SetEqualizer(int band[18])
{
	int i;
/*
	LOGDEBUG2(L_SOUND, "audio: %s: %i %i %i %i %i %i %i %i %i %i %i %i %i %i %i %i %i %i onoff %d", __FUNCTION__,
	          band[0], band[1], band[2], band[3], band[4], band[5], band[6], band[7],
	          band[8], band[9], band[10], band[11], band[12], band[13], band[14],
	          band[15], band[16], band[17], onoff);
*/
	for (i = 0; i < 18; i++) {
		switch (band[i]) {
			case 1:   m_equalizerBand[i] = 1.5;  break;
			case 0:   m_equalizerBand[i] = 1;    break;
			case -1:  m_equalizerBand[i] = 0.95; break;
			case -2:  m_equalizerBand[i] = 0.9;  break;
			case -3:  m_equalizerBand[i] = 0.85; break;
			case -4:  m_equalizerBand[i] = 0.8;  break;
			case -5:  m_equalizerBand[i] = 0.75; break;
			case -6:  m_equalizerBand[i] = 0.7;  break;
			case -7:  m_equalizerBand[i] = 0.65; break;
			case -8:  m_equalizerBand[i] = 0.6;  break;
			case -9:  m_equalizerBand[i] = 0.55; break;
			case -10: m_equalizerBand[i] = 0.5;  break;
			case -11: m_equalizerBand[i] = 0.45; break;
			case -12: m_equalizerBand[i] = 0.4;  break;
			case -13: m_equalizerBand[i] = 0.35; break;
			case -14: m_equalizerBand[i] = 0.3;  break;
			case -15: m_equalizerBand[i] = 0.25; break;
		}
	}
}

/**
 * Get the options of the superequalizer filter
 */
std::string cAudioProcessor::GetEqualizerOptions(void) const
{
	char buffer[256];

	snprintf(buffer, sizeof(buffer),
		"1b=%.2f:2b=%.2f:3b=%.2f"
		":4b=%.2f:5b=%.2f:6b=%.2f"
		":7b=%.2f:8b=%.2f:9b=%.2f"
		":10b=%.2f:11b=%.2f:12b=%.2f"
		":13b=%.2f:14b=%.2f:15b=%.2f:"
		"16b=%.2f:17b=%.2f:18b=%.2f ",
		m_equalizerBand[0],  m_equalizerBand[1],  m_equalizerBand[2],
		m_equalizerBand[3],  m_equalizerBand[4],  m_equalizerBand[5],
		m_equalizerBand[6],  m_equalizerBand[7],  m_equalizerBand[8],
		m_equalizerBand[9],  m_equalizerBand[10], m_equalizerBand[11],
		m_equalizerBand[12], m_equalizerBand[13], m_equalizerBand[14],
		m_equalizerBand[15], m_equalizerBand[16], m_equalizerBand[17]);

	return buffer;
}

/**
 * Amplify the samples in software
 *
 * @param samples   sample buffer
 * @param count     number of bytes in sample buffer
 * @param volume    volume (0 .. 1000)
 *
 * The amplifier factor is at most 1000 (cAudioStream::SetVolume() limits it), so
 * the samples are only attenuated and never clipped. The limits below only
 * protect against a larger factor.
 */
void cAudioProcessor::Amplify(int16_t *samples, int count, int volume)
{
	int i;

	// silence
	if (volume == 0 || !m_amplifier) {
		memset(samples, 0, count);
		return;
	}

	for (i = 0; i < count / m_bytesPerSample; ++i) {
		int t;

		t = (samples[i] * m_amplifier) / 1000;
		if (t < INT16_MIN) {
			t = INT16_MIN;
		} else if (t > INT16_MAX) {
			t = INT16_MAX;
		}
		samples[i] = t;
	}
}

/**
 * Scale every stride-th sample
 *
 * The samples are copied in and out, because the data is only bytes.
 *
 * @tparam T        type of a sample
 * @param data      the samples
 * @param first     index of the first sample to scale
 * @param count     number of samples to scale
 * @param stride    distance between two samples of the channel
 * @param gain      gain factor (at most 1, so integers can't clip)
 */
template<typename T>
static void ScaleSamples(uint8_t *data, int first, int count, int stride, float gain)
{
	for (int i = 0; i < count; i++) {
		uint8_t *p = data + (first + static_cast<size_t>(i) * stride) * sizeof(T);
		T sample;
		memcpy(&sample, p, sizeof(T));
		sample = static_cast<T>(std::is_floating_point<T>::value ? sample * gain : std::lrint(sample * gain));
		memcpy(p, &sample, sizeof(T));
	}
}

/**
 * Make the dialogue clearer: lower all channels except the front centre
 *
 * The dialogue of a multichannel mix is mainly in the front centre channel.
 * Lowering the other channels instead of raising the centre can't clip. Audio
 * without a centre channel (e.g. stereo) isn't changed.
 *
 * @param frame     decoded frame (changed in place)
 * @param db        boost of the dialogue in dB (0: off)
 */
void cAudioProcessor::BoostDialog(AVFrame *frame, int db)
{
	int center = av_channel_layout_index_from_channel(&frame->ch_layout, AV_CHAN_FRONT_CENTER);
	if (db <= 0 || center < 0 || av_frame_make_writable(frame) < 0)
		return;

	AVSampleFormat format = static_cast<AVSampleFormat>(frame->format);
	bool planar = av_sample_fmt_is_planar(format);
	int channels = frame->ch_layout.nb_channels;
	float gain = std::pow(10.0f, -db / 20.0f);

	for (int ch = 0; ch < channels; ch++) {
		if (ch == center)
			continue;

		uint8_t *data = frame->extended_data[planar ? ch : 0];
		int first = planar ? 0 : ch;
		int stride = planar ? 1 : channels;

		switch (av_get_packed_sample_fmt(format)) {
		case AV_SAMPLE_FMT_S16:
			ScaleSamples<int16_t>(data, first, frame->nb_samples, stride, gain);
			break;
		case AV_SAMPLE_FMT_S32:
			ScaleSamples<int32_t>(data, first, frame->nb_samples, stride, gain);
			break;
		case AV_SAMPLE_FMT_FLT:
			ScaleSamples<float>(data, first, frame->nb_samples, stride, gain);
			break;
		case AV_SAMPLE_FMT_DBL:
			ScaleSamples<double>(data, first, frame->nb_samples, stride, gain);
			break;
		default:
			return;    // unsigned 8 bit audio isn't boosted
		}
	}
}
