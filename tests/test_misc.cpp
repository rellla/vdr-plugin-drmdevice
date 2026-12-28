/**
 * @file test_misc.cpp
 * Unit tests for the helper functions in misc.h
 *
 * @license{AGPL-3.0-or-later}
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <string>
#include <thread>

#include "../misc.h"

TEST_CASE("misc - ReadBytes", "[misc]") {
	const uint8_t data[] = { 0x12, 0x34, 0x56, 0x78, 0x9A };

	REQUIRE(ReadBytes(data, 1) == 0x12);
	REQUIRE(ReadBytes(data, 2) == 0x1234);
	REQUIRE(ReadBytes(data, 3) == 0x123456);
	REQUIRE(ReadBytes(data, 4) == 0x12345678);
	REQUIRE(ReadBytes(&data[1], 4) == 0x3456789A);
}

TEST_CASE("misc - Timestamp2String", "[misc]") {
	SECTION("Milliseconds") {
		REQUIRE(std::string(Timestamp2StringMs(0)) == " 0:00:00.000");
		REQUIRE(std::string(Timestamp2StringMs(1)) == " 0:00:00.001");
		REQUIRE(std::string(Timestamp2StringMs(61001)) == " 0:01:01.001");
		REQUIRE(std::string(Timestamp2StringMs(3723456)) == " 1:02:03.456");
	}

	SECTION("PTS ticks (90 kHz)") {
		REQUIRE(std::string(Timestamp2StringPts(90000)) == " 0:00:01.000");
		REQUIRE(std::string(Timestamp2StringPts(90LL * 3723456)) == " 1:02:03.456");
	}

	SECTION("No PTS") {
		REQUIRE(std::string(Timestamp2StringMs(AV_NOPTS_VALUE)) == "--:--:--.---");
		REQUIRE(std::string(Timestamp2StringPts(AV_NOPTS_VALUE)) == "--:--:--.---");
	}

	SECTION("Results of consecutive calls stay valid") {
		// the function uses rotating static buffers, so it can be called
		// multiple times within one log statement
		const char *a = Timestamp2StringMs(1000);
		const char *b = Timestamp2StringMs(2000);
		const char *c = Timestamp2StringMs(3000);

		REQUIRE(std::string(a) == " 0:00:01.000");
		REQUIRE(std::string(b) == " 0:00:02.000");
		REQUIRE(std::string(c) == " 0:00:03.000");
	}
}

TEST_CASE("misc - AnamorphicHdSar", "[misc]") {
	SECTION("an anamorphic HD size is stretched to 16:9") {
		REQUIRE(av_cmp_q(AnamorphicHdSar(1440, 1080), AVRational{4, 3}) == 0);
		REQUIRE(av_cmp_q(AnamorphicHdSar(1280, 1080), AVRational{3, 2}) == 0);
		REQUIRE(av_cmp_q(AnamorphicHdSar(960, 1080), AVRational{2, 1}) == 0);
		REQUIRE(av_cmp_q(AnamorphicHdSar(960, 720), AVRational{4, 3}) == 0);
	}

	SECTION("other sizes are kept") {
		REQUIRE(AnamorphicHdSar(1920, 1080).num == 0);
		REQUIRE(AnamorphicHdSar(1280, 720).num == 0);
		REQUIRE(AnamorphicHdSar(720, 576).num == 0);
	}
}

TEST_CASE("misc - PtsDiffMs", "[misc]") {
	const int64_t wrapMs = (1LL << 33) * 1000 / PTSTICKS;

	SECTION("a difference without a wrap is kept") {
		REQUIRE(PtsDiffMs(1040, 1000) == 40);
		REQUIRE(PtsDiffMs(1000, 1040) == -40);
	}

	SECTION("a pts after the wrap is later") {
		REQUIRE(PtsDiffMs(20, wrapMs - 20) == 40);
	}

	SECTION("a pts before the wrap is earlier") {
		REQUIRE(PtsDiffMs(wrapMs - 20, 20) == -40);
	}
}

TEST_CASE("misc - isInterlacedFrame", "[misc]") {
	AVFrame *frame = av_frame_alloc();
	REQUIRE(frame);

	REQUIRE_FALSE(isInterlacedFrame(frame));

#if LIBAVUTIL_VERSION_INT < AV_VERSION_INT(58,7,100)
	frame->interlaced_frame = 1;
#else
	frame->flags |= AV_FRAME_FLAG_INTERLACED;
#endif
	REQUIRE(isInterlacedFrame(frame));

	av_frame_free(&frame);
}

TEST_CASE("misc - The string buffers are per thread", "[misc]") {
	SECTION("Timestamp2String") {
		const char *mine = Timestamp2StringMs(61001);

		// another thread uses all of its buffers
		std::thread other([]() {
			for (int i = 0; i < 3; i++)
				REQUIRE(std::string(Timestamp2StringMs(3723456)) == " 1:02:03.456");
		});
		other.join();

		REQUIRE(std::string(mine) == " 0:01:01.001");
	}

#ifdef av_err2str
	SECTION("av_err2str") {
		const char *mine = av_err2str(AVERROR(EAGAIN));
		std::string expected = mine;

		std::thread other([]() {
			for (int i = 0; i < 3; i++)
				REQUIRE(std::string(av_err2str(AVERROR_EOF)) == "End of file");
		});
		other.join();

		REQUIRE(std::string(mine) == expected);
	}

	SECTION("Three strings can be used at once") {
		const char *a = av_err2str(AVERROR_EOF);
		const char *b = av_err2str(AVERROR(EAGAIN));
		const char *c = av_err2str(AVERROR(ENOMEM));

		REQUIRE(std::string(a) == "End of file");
		REQUIRE(std::string(b) != std::string(c));
	}
#endif
}

TEST_CASE("misc - Alpha blending", "[misc]") {
	SECTION("Unmultiply a premultiplied color") {
		REQUIRE(UnmultiplyAlpha(0x80, 0xFF) == 0x80);
		REQUIRE(UnmultiplyAlpha(0x40, 0x80) == 0x7F);
		REQUIRE(UnmultiplyAlpha(0x80, 0x80) == 0xFF);
		REQUIRE(UnmultiplyAlpha(0x00, 0x01) == 0x00);
	}

	SECTION("An incorrectly premultiplied color doesn't overflow") {
		REQUIRE(UnmultiplyAlpha(0xFF, 0x80) == 0xFF);
		REQUIRE(UnmultiplyAlpha(0x02, 0x01) == 0xFF);
	}

	SECTION("Blend") {
		REQUIRE(BlendColor(0x00, 0xFF, 0xFF) == 0xFF);
		REQUIRE(BlendColor(0xFF, 0x00, 0x00) == 0xFF);
		REQUIRE(BlendColor(0x00, 0xFF, 0x80) == 0x80);
		REQUIRE(BlendColor(0xFF, 0xFF, 0x80) == 0xFF);
	}
}

TEST_CASE("misc - ZoomRects", "[misc]") {
	cRect screen(0, 0, 1920, 1080);
	cRect crop;

	SECTION("no zoom shows the whole picture") {
		cRect dest(0, 0, 1920, 1080);
		ZoomRects(1920, 1080, 0, screen, dest, crop);
		REQUIRE(dest == cRect(0, 0, 1920, 1080));
		REQUIRE(crop == cRect(0, 0, 1920, 1080));
	}

	SECTION("+34.4% fills a 2.39:1 picture on 16:9") {
		cRect dest(0, 0, 1920, 1080);
		ZoomRects(1920, 1080, 344, screen, dest, crop);
		REQUIRE(dest == cRect(0, 0, 1920, 1080));
		// 1920 / 1.344 = 1428.57, 1080 / 1.344 = 803.57, centered
		REQUIRE(crop == cRect(246, 138, 1428, 804));
	}

	SECTION("+33.3% fills 16:9 with a 16:9 picture letterboxed in 4:3") {
		cRect dest(240, 0, 1440, 1080);    // 720x576 4:3 with pillarbox
		ZoomRects(720, 576, 333, screen, dest, crop);
		REQUIRE(dest == cRect(0, 0, 1920, 1080));
		// the letterbox of 72 lines at the top and the bottom is cropped
		REQUIRE(crop == cRect(0, 72, 720, 432));
	}

	SECTION("a small zoom of a pillarbox only grows the picture") {
		cRect dest(240, 0, 1440, 1080);
		ZoomRects(720, 576, 125, screen, dest, crop);
		REQUIRE(dest == cRect(150, 0, 1620, 1080));
		REQUIRE(crop == cRect(0, 32, 720, 512));
	}

	SECTION("offsets and sizes of the shown part are even") {
		cRect dest(0, 0, 1920, 1080);
		ZoomRects(720, 576, 125, screen, dest, crop);
		REQUIRE((crop.X() % 2 == 0 && crop.Y() % 2 == 0 && crop.Width() % 2 == 0 && crop.Height() % 2 == 0));
		REQUIRE(crop == cRect(40, 32, 640, 512));
	}

	SECTION("the pan shows the edges of a magnified picture") {
		cRect dest(0, 0, 1920, 1080);
		ZoomRects(1920, 1080, 1000, screen, dest, crop, 1000, -1000);
		REQUIRE(dest == cRect(0, 0, 1920, 1080));
		REQUIRE(crop == cRect(960, 0, 960, 540));
	}

	SECTION("a picture, which doesn't exceed the screen, isn't moved") {
		cRect dest(240, 0, 1440, 1080);
		ZoomRects(720, 576, 125, screen, dest, crop, 1000, 0);
		REQUIRE(dest == cRect(150, 0, 1620, 1080));
	}

	SECTION("invalid sizes are passed") {
		cRect dest(0, 0, 1920, 1080);
		ZoomRects(0, 0, 344, screen, dest, crop);
		REQUIRE(crop == cRect(0, 0, 0, 0));
		REQUIRE(dest == cRect(0, 0, 1920, 1080));
	}
}
