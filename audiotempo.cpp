// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file audiotempo.cpp
 * Audio Tempo
 *
 * @copyright 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

extern "C" {
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavutil/mathematics.h>
#include <libavutil/opt.h>
}

#include "audiotempo.h"
#include "logger.h"
#include "misc.h"

/**
 * Set the tempo
 *
 * The filter graph is set up again with the next frame, the samples in the
 * filter are dropped.
 *
 * @param speed     tempo (1.0: normal, limited to MIN_SPEED .. MAX_SPEED)
 */
void cAudioTempo::SetSpeed(double speed)
{
	m_speed = std::clamp(speed, MIN_SPEED, MAX_SPEED);
}

/**
 * Drop the samples in the filter (e.g. on a jump)
 */
void cAudioTempo::Flush(void)
{
	Close();
}

/**
 * Convert a number of input samples into the timebase of the pts values
 *
 * @param samples    number of input samples
 *
 * @return           the duration
 */
int64_t cAudioTempo::SamplesToPts(double samples) const
{
	return av_rescale_q(std::llround(samples), AVRational{1, m_sampleRate}, m_timebase);
}

/**
 * Count the samples from a new pts
 *
 * @param pts       pts of the next input sample
 */
void cAudioTempo::Reset(int64_t pts)
{
	m_basePts = pts;
	m_inSamples = 0;
	m_outSamples = 0;
}

/**
 * Close the filter graph
 */
void cAudioTempo::Close(void)
{
	avfilter_graph_free(&m_pGraph);
	m_pSrc = nullptr;
	m_pSink = nullptr;
	m_graphSpeed = 0;
	m_sampleRate = 0;
	m_format = -1;
	av_channel_layout_uninit(&m_layout);
	m_basePts = INT64_MIN;
}

/**
 * Set up the filter graph for the format of a frame: abuffer -> atempo -> abuffersink
 *
 * @param frame     decoded frame
 *
 * @return true, if the filter graph is ready
 */
bool cAudioTempo::Open(const AVFrame *frame)
{
	Close();

	char layout[64];
	char args[256];
	av_channel_layout_describe(&frame->ch_layout, layout, sizeof(layout));
	snprintf(args, sizeof(args), "time_base=%d/%d:sample_rate=%d:sample_fmt=%s:channel_layout=%s",
		m_timebase.num, m_timebase.den, frame->sample_rate,
		av_get_sample_fmt_name(static_cast<AVSampleFormat>(frame->format)), layout);

	char tempo[32];
	snprintf(tempo, sizeof(tempo), "tempo=%.4f", m_speed);

	AVFilterContext *atempo = nullptr;
	AVFilterContext *aformat = nullptr;
	char format[64];
	snprintf(format, sizeof(format), "sample_fmts=%s", av_get_sample_fmt_name(static_cast<AVSampleFormat>(frame->format)));

	if (!(m_pGraph = avfilter_graph_alloc()) ||
	    avfilter_graph_create_filter(&m_pSrc, avfilter_get_by_name("abuffer"), "src", args, nullptr, m_pGraph) < 0 ||
	    avfilter_graph_create_filter(&atempo, avfilter_get_by_name("atempo"), "atempo", tempo, nullptr, m_pGraph) < 0 ||
	    // the output keeps the sample format of the decoder, the following filters expect it
	    avfilter_graph_create_filter(&aformat, avfilter_get_by_name("aformat"), "aformat", format, nullptr, m_pGraph) < 0 ||
	    avfilter_graph_create_filter(&m_pSink, avfilter_get_by_name("abuffersink"), "sink", nullptr, nullptr, m_pGraph) < 0 ||
	    avfilter_link(m_pSrc, 0, atempo, 0) < 0 ||
	    avfilter_link(atempo, 0, aformat, 0) < 0 ||
	    avfilter_link(aformat, 0, m_pSink, 0) < 0 ||
	    avfilter_graph_config(m_pGraph, nullptr) < 0) {
		LOGERROR("audiotempo: %s: can't set up the filter graph (%s, %s)", __FUNCTION__, args, tempo);
		Close();
		return false;
	}

	m_graphSpeed = m_speed;
	m_sampleRate = frame->sample_rate;
	m_format = frame->format;
	av_channel_layout_copy(&m_layout, &frame->ch_layout);

	LOGDEBUG2(L_SOUND, "audiotempo: %s: %s %d Hz %s, tempo %.3f", __FUNCTION__,
		av_get_sample_fmt_name(static_cast<AVSampleFormat>(frame->format)), frame->sample_rate, layout, m_speed);

	return true;
}

/**
 * Change the tempo of a decoded frame
 *
 * The filter collects samples, so a frame results in no, one or more output
 * frames. Each output frame is passed to the output function and freed
 * afterwards. Its pts is the pts of the input sample, which corresponds to its
 * first sample.
 *
 * @param frame     decoded frame (isn't changed)
 * @param timebase  timebase of the pts values
 * @param output    function, which gets the output frames
 *
 * @return false on an error (the frame can be played with the normal tempo)
 */
bool cAudioTempo::Process(const AVFrame *frame, AVRational timebase, const std::function<void(AVFrame *)> &output)
{
	if (!frame || frame->nb_samples <= 0)
		return true;

	bool formatChanged = !m_pGraph ||
	                     m_graphSpeed != m_speed ||
	                     av_cmp_q(m_timebase, timebase) ||
	                     m_sampleRate != frame->sample_rate ||
	                     m_format != frame->format ||
	                     av_channel_layout_compare(&m_layout, &frame->ch_layout);

	// a pts jump (e.g. a new stream): drop the samples in the filter and start at the new pts
	if (!formatChanged && frame->pts != AV_NOPTS_VALUE && m_basePts != INT64_MIN) {
		int64_t expected = m_basePts + SamplesToPts(m_inSamples);
		int64_t maxDeviation = av_rescale_q(MAX_PTS_DEVIATION_MS, AVRational{1, 1000}, m_timebase);
		if (std::abs(frame->pts - expected) > maxDeviation) {
			LOGDEBUG2(L_SOUND, "audiotempo: %s: pts jump, start again", __FUNCTION__);
			formatChanged = true;
		}
	}

	if (formatChanged) {
		m_timebase = timebase;
		if (!Open(frame))
			return false;
	}

	if (m_basePts == INT64_MIN) {
		if (frame->pts == AV_NOPTS_VALUE)
			return true;  // drop the samples, until a pts is known
		Reset(frame->pts);
	}

	int err = av_buffersrc_add_frame_flags(m_pSrc, const_cast<AVFrame *>(frame), AV_BUFFERSRC_FLAG_KEEP_REF);
	if (err < 0) {
		LOGERROR("audiotempo: %s: can't filter the frame: %s", __FUNCTION__, av_err2str(err));
		Close();
		return false;
	}
	m_inSamples += frame->nb_samples;

	AVFrame *outFrame = av_frame_alloc();
	if (!outFrame) {
		LOGERROR("audiotempo: %s: out of memory", __FUNCTION__);
		return false;
	}

	while ((err = av_buffersink_get_frame(m_pSink, outFrame)) >= 0) {
		outFrame->pts = m_basePts + SamplesToPts(m_outSamples * m_graphSpeed);
		m_outSamples += outFrame->nb_samples;
		output(outFrame);
		av_frame_unref(outFrame);
	}
	av_frame_free(&outFrame);

	if (err != AVERROR(EAGAIN)) {
		LOGERROR("audiotempo: %s: can't get the filtered frame: %s", __FUNCTION__, av_err2str(err));
		Close();
		return false;
	}

	return true;
}
