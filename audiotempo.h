// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file audiotempo.h
 * Audio Tempo Header File
 *
 * @copyright 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_AUDIOTEMPO_H
#define __DRMDEVICE_AUDIOTEMPO_H

#include <cstdint>
#include <functional>

extern "C" {
#include <libavfilter/avfilter.h>
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
}

/**
 * Audio Tempo
 *
 * Changes the tempo of decoded audio without changing its pitch (FFmpeg's
 * atempo filter), e.g. to play a recording faster.
 *
 * The pts of the output frames are the pts of the content: an output frame
 * starts at the input sample, which corresponds to its first sample. So the
 * duration of an output frame is shorter (faster) or longer (slower) than the
 * pts difference to the next frame.
 *
 * @ingroup audio
 */
class cAudioTempo {
public:
	cAudioTempo(void) = default;
	~cAudioTempo(void) { Close(); }
	cAudioTempo(const cAudioTempo &) = delete;
	cAudioTempo &operator=(const cAudioTempo &) = delete;

	static constexpr double MIN_SPEED = 0.5;    ///< slowest tempo of the atempo filter
	static constexpr double MAX_SPEED = 2.0;    ///< fastest tempo, which still sounds natural

	void SetSpeed(double);
	double GetSpeed(void) const { return m_speed; }      ///< current tempo (1.0: normal)
	bool IsActive(void) const { return m_speed != 1.0; } ///< true, if the tempo is changed
	void Flush(void);
	bool Process(const AVFrame *, AVRational, const std::function<void(AVFrame *)> &);

private:
	static constexpr int MAX_PTS_DEVIATION_MS = 100;    ///< a larger pts jump starts again at the new pts

	AVFilterGraph *m_pGraph = nullptr;                  ///< filter graph
	AVFilterContext *m_pSrc = nullptr;                  ///< source (input) of the filter graph
	AVFilterContext *m_pSink = nullptr;                 ///< sink (output) of the filter graph
	double m_speed = 1.0;                               ///< requested tempo
	double m_graphSpeed = 0;                            ///< tempo of the filter graph
	int m_sampleRate = 0;                               ///< sample rate of the filter graph
	int m_format = -1;                                  ///< sample format of the filter graph
	AVChannelLayout m_layout{};                         ///< channel layout of the filter graph
	AVRational m_timebase{1, 1};                        ///< timebase of the pts values
	int64_t m_basePts = INT64_MIN;                      ///< pts of the first input sample after the last reset
	int64_t m_inSamples = 0;                            ///< input samples since the last reset
	int64_t m_outSamples = 0;                           ///< output samples since the last reset

	bool Open(const AVFrame *);
	void Close(void);
	void Reset(int64_t);
	int64_t SamplesToPts(double) const;
};

#endif
