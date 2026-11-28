// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file test_audiotempo.cpp
 * Unit tests for cAudioTempo
 *
 * Synthetic frames are played with a changed tempo, the number of samples and
 * the pts of the output frames are checked.
 */

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

extern "C" {
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
}

#include "audiotempo.h"

namespace {

constexpr AVRational TIMEBASE = { 1, 90000 };
constexpr int SAMPLE_RATE = 48000;
constexpr int FRAME_SAMPLES = 1536;
constexpr int64_t FRAME_TICKS = FRAME_SAMPLES * 90000 / SAMPLE_RATE;   // 2880
constexpr int64_t START_PTS = 900000;                                  // 10s

/**
 * Create a stereo frame: silence before the onset, a sine from the onset on
 *
 * @param format      sample format (AV_SAMPLE_FMT_FLTP or AV_SAMPLE_FMT_S16)
 * @param index       index of the frame (its first sample is index * FRAME_SAMPLES)
 * @param onset       index of the first sample of the sine (-1: no sine)
 */
AVFrame *MakeFrame(AVSampleFormat format, int index, int onset = -1)
{
	AVFrame *frame = av_frame_alloc();
	frame->format = format;
	frame->sample_rate = SAMPLE_RATE;
	frame->nb_samples = FRAME_SAMPLES;
	frame->pts = START_PTS + index * FRAME_TICKS;
	av_channel_layout_default(&frame->ch_layout, 2);
	REQUIRE(av_frame_get_buffer(frame, 0) == 0);

	for (int i = 0; i < FRAME_SAMPLES; i++) {
		int sample = index * FRAME_SAMPLES + i;
		double value = onset >= 0 && sample >= onset ? 0.5 * std::sin(2 * M_PI * 1000 * sample / SAMPLE_RATE) : 0;
		for (int c = 0; c < 2; c++) {
			if (format == AV_SAMPLE_FMT_FLTP)
				reinterpret_cast<float *>(frame->extended_data[c])[i] = static_cast<float>(value);
			else
				reinterpret_cast<int16_t *>(frame->data[0])[i * 2 + c] = static_cast<int16_t>(value * 32767);
		}
	}

	return frame;
}

/** Output of the tempo filter */
struct sOutput {
	int64_t samples = 0;                 ///< number of output samples
	std::vector<int64_t> pts;            ///< pts of the output frames
	std::vector<int64_t> firstSample;    ///< index of the first output sample of each frame
	int64_t onsetSample = -1;            ///< index of the first loud output sample
	int format = -1;                     ///< sample format of the output
};

/**
 * Play frames with the tempo
 */
void PlayFrames(cAudioTempo &tempo, sOutput &out, AVSampleFormat format, int first, int count, int onset = -1)
{
	for (int n = first; n < first + count; n++) {
		AVFrame *frame = MakeFrame(format, n, onset);
		REQUIRE(tempo.Process(frame, TIMEBASE, [&out](AVFrame *outFrame) {
			out.pts.push_back(outFrame->pts);
			out.firstSample.push_back(out.samples);
			out.format = outFrame->format;
			for (int i = 0; out.onsetSample < 0 && i < outFrame->nb_samples; i++) {
				double value = outFrame->format == AV_SAMPLE_FMT_FLTP ? reinterpret_cast<float *>(outFrame->extended_data[0])[i]
				                                                      : reinterpret_cast<int16_t *>(outFrame->data[0])[i * 2] / 32767.0;
				if (std::fabs(value) > 0.1)
					out.onsetSample = out.samples + i;
			}
			out.samples += outFrame->nb_samples;
		}));
		REQUIRE(frame->nb_samples == FRAME_SAMPLES);   // the input frame isn't changed
		av_frame_free(&frame);
	}
}

/**
 * Get the pts of an output sample from the pts of its frame
 */
int64_t PtsOfOutputSample(const sOutput &out, int64_t sample, double speed)
{
	size_t n = 0;
	while (n + 1 < out.firstSample.size() && out.firstSample[n + 1] <= sample)
		n++;
	return out.pts[n] + std::llround((sample - out.firstSample[n]) * speed * 90000 / SAMPLE_RATE);
}

} // namespace

TEST_CASE("cAudioTempo: normal tempo is inactive", "[audiotempo]") {
	cAudioTempo tempo;
	CHECK_FALSE(tempo.IsActive());

	tempo.SetSpeed(1.1);
	CHECK(tempo.IsActive());
	CHECK(tempo.GetSpeed() == 1.1);

	tempo.SetSpeed(1.0);
	CHECK_FALSE(tempo.IsActive());
}

TEST_CASE("cAudioTempo: the tempo is limited", "[audiotempo]") {
	cAudioTempo tempo;

	tempo.SetSpeed(5.0);
	CHECK(tempo.GetSpeed() == cAudioTempo::MAX_SPEED);

	tempo.SetSpeed(0.1);
	CHECK(tempo.GetSpeed() == cAudioTempo::MIN_SPEED);
}

TEST_CASE("cAudioTempo: a faster tempo shortens the audio", "[audiotempo]") {
	for (AVSampleFormat format : { AV_SAMPLE_FMT_FLTP, AV_SAMPLE_FMT_S16 }) {
		for (double speed : { 1.05, 1.1, 1.25, 0.9 }) {
			cAudioTempo tempo;
			tempo.SetSpeed(speed);
			sOutput out;

			// 10s
			const int frames = 10 * SAMPLE_RATE / FRAME_SAMPLES;
			PlayFrames(tempo, out, format, 0, frames);

			INFO("format " << av_get_sample_fmt_name(format) << " speed " << speed);
			CHECK(out.format == format);

			// the filter keeps some samples (less than 0.1s)
			double expected = frames * FRAME_SAMPLES / speed;
			CHECK(out.samples <= expected + 1);
			CHECK(out.samples > expected - SAMPLE_RATE / 10);

			// the pts of the frames ascend and start at the pts of the content
			REQUIRE(!out.pts.empty());
			CHECK(out.pts.front() == START_PTS);
			for (size_t n = 1; n < out.pts.size(); n++)
				CHECK(out.pts[n] > out.pts[n - 1]);
		}
	}
}

TEST_CASE("cAudioTempo: the pts of an output sample matches its content", "[audiotempo]") {
	for (double speed : { 1.05, 1.1, 1.5 }) {
		cAudioTempo tempo;
		tempo.SetSpeed(speed);
		sOutput out;

		// a sine starts after 3s, it is found in the output at the pts of its start
		const int onset = 3 * SAMPLE_RATE + 100;
		PlayFrames(tempo, out, AV_SAMPLE_FMT_FLTP, 0, 6 * SAMPLE_RATE / FRAME_SAMPLES, onset);

		INFO("speed " << speed);
		REQUIRE(out.onsetSample >= 0);

		int64_t onsetPts = START_PTS + onset * 90000LL / SAMPLE_RATE;
		int64_t foundPts = PtsOfOutputSample(out, out.onsetSample, speed);
		// atempo overlaps windows of about 60ms, the sine fades in up to half a window earlier
		CHECK(std::llabs(foundPts - onsetPts) < 30 * 90);   // 30ms
	}
}

TEST_CASE("cAudioTempo: a pts jump starts again at the new pts", "[audiotempo]") {
	cAudioTempo tempo;
	tempo.SetSpeed(1.1);
	sOutput out;

	PlayFrames(tempo, out, AV_SAMPLE_FMT_FLTP, 0, 100);
	size_t framesBeforeJump = out.pts.size();

	// jump 1 minute ahead
	PlayFrames(tempo, out, AV_SAMPLE_FMT_FLTP, 100 + 60 * SAMPLE_RATE / FRAME_SAMPLES, 100);

	REQUIRE(out.pts.size() > framesBeforeJump);
	CHECK(out.pts[framesBeforeJump] == START_PTS + (100 + 60 * SAMPLE_RATE / FRAME_SAMPLES) * FRAME_TICKS);
}

TEST_CASE("cAudioTempo: a tempo change starts again at the next frame", "[audiotempo]") {
	cAudioTempo tempo;
	tempo.SetSpeed(1.1);
	sOutput out;

	PlayFrames(tempo, out, AV_SAMPLE_FMT_FLTP, 0, 100);
	size_t framesBeforeChange = out.pts.size();

	tempo.SetSpeed(1.2);
	PlayFrames(tempo, out, AV_SAMPLE_FMT_FLTP, 100, 100);

	REQUIRE(out.pts.size() > framesBeforeChange);
	CHECK(out.pts[framesBeforeChange] == START_PTS + 100 * FRAME_TICKS);
}

TEST_CASE("cAudioTempo: a frame without pts waits for a pts", "[audiotempo]") {
	cAudioTempo tempo;
	tempo.SetSpeed(1.1);
	sOutput out;

	AVFrame *frame = MakeFrame(AV_SAMPLE_FMT_FLTP, 0);
	frame->pts = AV_NOPTS_VALUE;
	REQUIRE(tempo.Process(frame, TIMEBASE, [&out](AVFrame *) { out.samples++; }));
	av_frame_free(&frame);
	CHECK(out.samples == 0);

	PlayFrames(tempo, out, AV_SAMPLE_FMT_FLTP, 1, 100);
	REQUIRE(!out.pts.empty());
	CHECK(out.pts.front() == START_PTS + FRAME_TICKS);
}

TEST_CASE("cAudioTempo: flush drops the samples in the filter", "[audiotempo]") {
	cAudioTempo tempo;
	tempo.SetSpeed(1.1);
	sOutput out;

	PlayFrames(tempo, out, AV_SAMPLE_FMT_FLTP, 0, 50);
	tempo.Flush();

	sOutput afterFlush;
	PlayFrames(tempo, afterFlush, AV_SAMPLE_FMT_FLTP, 50, 50);
	REQUIRE(!afterFlush.pts.empty());
	CHECK(afterFlush.pts.front() == START_PTS + 50 * FRAME_TICKS);
}
