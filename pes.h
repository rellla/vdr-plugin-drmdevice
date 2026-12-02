// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file pes.h
 * PES Packet Parser Header File
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_PES_H
#define __DRMDEVICE_PES_H

#include <array>
#include <atomic>
#include <bitset>
#include <cstdint>
#include <map>
#include <vector>

extern "C"
{
#include <libavcodec/avcodec.h>
}

/**
 * Size of the sub stream header of the DVD audio
 *
 * The sub stream id, the number of frames and 2 bytes pointer to the first
 * access unit.
 *
 * @ingroup misc
 */
static constexpr int DVD_SUBSTREAM_HEADER_SIZE = 4;

/**
 * Check, if VDR passed the sub stream id of a DVD audio stream
 *
 * VDR passes the sub stream id of the private stream 1 of a PES player (e.g.
 * the dvd plugin) to PlayAudio(): AC-3 (0x80-0x87), DTS (0x88-0x8F) and
 * LPCM (0xA0-0xA7). The payload starts with the sub stream header then.
 * Live TV and recordings pass the stream id (e.g. 0xBD).
 *
 * @param id     id passed to PlayAudio()
 *
 * @ingroup misc
 */
static inline bool IsDvdAudioSubStream(uint8_t id)
{
	return (id >= 0x80 && id <= 0x8F) || (id >= 0xA0 && id <= 0xAF);
}

/**
 * Check, if VDR passed the sub stream id of a DVD LPCM stream
 *
 * The LPCM data follows the sub stream header with a 3 bytes LPCM header
 * (quantization, sample rate and channels), which FFmpeg's pcm_dvd decoder
 * reads from every packet.
 *
 * @param id     id passed to PlayAudio()
 *
 * @ingroup misc
 */
static inline bool IsDvdLpcmSubStream(uint8_t id)
{
	return id >= 0xA0 && id <= 0xAF;
}

/**
 * PES Packet Parser
 *
 * This class parses PES (Packetized Elementary Stream) packets
 * to extract header information, PTS, and payload data.
 *
 * @ingroup misc
 */
class cPes {
public:
	cPes(const uint8_t *, int, bool);
	bool IsValid(void);
	bool HasPts(void);
	int64_t GetPts(void);
	const uint8_t *GetPayload(void);
	int GetPayloadSize(void);
	int GetPacketLength(void);
	uint8_t GetStreamId(void) { return m_data[3]; }    ///< get the stream id (4th byte of the packet)

protected:
	virtual bool IsStreamIdValid(void) = 0;           ///< true, if the stream id is valid for this packet type
	void Init(void);
	bool IsHeaderValid(void);

	bool m_valid = false;      ///< flag indicating if the PES packet is valid
	const uint8_t *m_data;     ///< pointer to the raw PES packet data
	int m_size;                ///< size of the PES packet
	const char *m_identifier;  ///< identifier string for logging

	// According to H.222.0 03/2017 Table 2-21 ("PES packet") packet_start_code_prefix
	// And also according to H.264/HEVC payload
	static constexpr uint32_t PES_PACKET_START_CODE_PREFIX = 0x00'0001;  ///< start code of every PES packet
	static constexpr uint32_t PES_PACKET_START_CODE_PREFIX_LEN = 3;      ///< length of the start code in bytes
};

/**
 * Video PES Packet Parser
 *
 * Specialized parser for video PES packets with stream IDs in the range 0xE0-0xEF.
 *
 * @ingroup misc
 */
class cPesVideo : public cPes {
public:
	/** Parse a video PES packet of the given size */
	cPesVideo(const uint8_t *data, int size) : cPes(data, size, false) { cPes::Init(); }
	static bool IsVideoStreamId(uint8_t id) { return (id & 0xF0) == 0xE0; } ///< video stream IDs are in the range 0xE0-0xEF
	static bool IsStart(const uint8_t *, int);
private:
	bool IsStreamIdValid(void) override { return IsVideoStreamId(GetStreamId()); } ///< true, if it is a video stream ID
};

/**
 * Audio PES Packet Parser
 *
 * Specialized parser for audio PES packets with stream IDs in the range 0xC0-0xCF,
 * or private stream ID 0xBD which may contain audio data.
 *
 * @ingroup misc
 */
class cPesAudio : public cPes {
public:
	/** Parse an audio PES packet of the given size */
	cPesAudio(const uint8_t *data, int size) : cPes(data, size, true) { cPes::Init(); }
	bool IsAudioStreamId(void) { return (GetStreamId() & 0xF0) == 0xC0; } ///< audio stream IDs are in the range 0xC0-0xCF
private:
	bool IsStreamIdValid(void) override { return IsAudioStreamId() || IsPrivateStreamId(); } ///< audio or private stream id
	bool IsPrivateStreamId(void) { return GetStreamId() == 0xBD; }                           ///< private stream 1 (e.g. AC-3)
};

/**
 * PTS Tracking Buffer
 *
 * Manages a byte buffer along with a map of PTS (Presentation Time Stamp) values
 * associated with specific positions in the buffer. This is used for maintaining
 * temporal information when reassembling fragmented streams.
 *
 * @ingroup misc
 */
class cPtsTrackingBuffer {
public:
	/** Create an empty buffer, the identifier is used for logging */
	cPtsTrackingBuffer(const char *identifier) : m_identifier(identifier) {}
	void Push(const uint8_t *, int, int64_t);
	void Erase(size_t);
	int64_t GetPts(void);
	const uint8_t *Peek(void) { return m_data.data(); }           ///< get the buffered data (nullptr, if empty)
	void Reset(void) { m_data.clear(); m_pts.clear(); }           ///< drop all data and pts values
	int GetSize(void) { return m_data.size(); }                   ///< get the number of buffered bytes
	const char *GetIdentifier(void) { return m_identifier; }      ///< get the identifier
private:
	const char *m_identifier;            ///< identifier string for logging
	std::map<size_t, int64_t> m_pts;     ///< Map of buffer positions to PTS values
	std::vector<uint8_t> m_data;         ///< Byte buffer
};

/**
 * Base Class for Stream Reassembly Buffers
 *
 * Reassembles fragmented elementary streams into complete AVPackets.
 * Handles codec detection and PTS tracking across fragments.
 *
 * @ingroup misc
 */
class cReassemblyBuffer {
public:
	/** Append a fragment (PES payload) with its pts to the buffer */
	virtual void Push(const uint8_t *data, int size, int64_t pts) { m_buffer.Push(data, size, pts); }
	/** Get the next complete frame as AVPacket (nullptr, if none is available yet) */
	virtual AVPacket *PopAvPacket(void) = 0;
	bool IsEmpty(void) { return m_buffer.GetSize() == 0; }        ///< true, if nothing is buffered
	size_t GetSize(void) { return m_buffer.GetSize(); }           ///< get the number of buffered bytes
	void Reset(void);
	AVCodecID GetCodec(void) { return m_codec; }                  ///< get the detected codec
protected:
	/** Create an empty buffer, the identifier is used for logging */
	cReassemblyBuffer(const char *identifier) : m_buffer(identifier) {}
	AVPacket *PopAvPacket(int);
	AVCodecID m_codec = AV_CODEC_ID_NONE;          ///< detected codec ID
	cPtsTrackingBuffer m_buffer;                   ///< fragmentation buffer
	int64_t m_lastPoppedPts = AV_NOPTS_VALUE;      ///< PTS of the last popped AVPacket
};

/**
 * Video Stream Reassembly Buffer
 *
 * Reassembles video elementary streams (MPEG2, H.264, HEVC) by detecting
 * frame start codes and codec headers.
 *
 * @ingroup misc
 */
class cReassemblyBufferVideo : public cReassemblyBuffer {
public:
	cReassemblyBufferVideo(void) : cReassemblyBuffer("vid") {}
	/** Get the whole buffer as one AVPacket (a video PES packet contains at most one frame, see StartsMpeg2Frame()) */
	AVPacket *PopAvPacket(void) override { return cReassemblyBuffer::PopAvPacket(m_buffer.GetSize()); }
	bool ParseCodecHeader(const uint8_t *, int);
	bool HasLeadingZero(const uint8_t *, int);
	bool IsKeyFrame(const uint8_t *, int) const;
	bool StartsMpeg2Frame(const uint8_t *, int);
private:
	static constexpr uint8_t MPEG2_PICTURE_START = 0x00;   ///< MPEG2 picture start code
	static constexpr uint8_t MPEG2_GOP_START = 0xB8;       ///< MPEG2 group of pictures start code

	static constexpr uint32_t VIDEO_FRAME_START_CODE = 0x00'0001;  ///< start code of a video frame
	static constexpr int VIDEO_FRAME_START_CODE_LEN = 3;           ///< length of the start code in bytes

	static constexpr uint8_t MPEG2_STREAM_TYPE = 0xB3;  ///< MPEG2 sequence header start code
	static constexpr uint8_t H264_STREAM_TYPE = 0x09;   ///< H.264 access unit delimiter (NAL unit type 9)
	static constexpr uint8_t HEVC_STREAM_TYPE = 0x46;   ///< HEVC access unit delimiter (NAL unit type 35)
};

/**
 * Information about a detected audio sync word
 *
 * @ingroup misc
 */
struct SyncWordInfo {
	AVCodecID codecId;     ///< Detected codec ID
	int pos;               ///< Position of sync word in buffer
};

/**
 * Audio Stream Reassembly Buffer
 *
 * Reassembles audio elementary streams by detecting sync words and validating
 * frame headers. Supports MP2, AAC (LATM/ADTS), AC3, E-AC3 and DTS codecs
 * (including the DTS-HD extension substream after a DTS core frame).
 *
 * @ingroup misc
 */
class cReassemblyBufferAudio : public cReassemblyBuffer {
public:
	cReassemblyBufferAudio(void) : cReassemblyBuffer("AUDIO") {}
	AVPacket *PopAvPacket(void) override;
	AVCodecID TruncateBufferUntilFirstValidData(void);
	SyncWordInfo FindSyncWord(const uint8_t *, int );
	AVCodecID DetectCodecFromSyncWord(const uint8_t *, int);
	int GetFrameSizeForCodec(AVCodecID, const uint8_t *);
	int GetCompleteFrameSize(AVCodecID, const uint8_t *, int);
private:
	SyncWordInfo FindTwoConsecutiveFramesWithSameSyncWord();
	static constexpr int MAX_HEADER_SIZE = 8; ///< max. bytes needed to detect a sync word and the frame size (DTS)
	bool m_ptsInvalid = false;                ///< flag indicating if PTS is invalid for current buffer, because it was truncated
};

/**
 * Check the TS packets of the video for lost and damaged packets (diagnosis)
 *
 * VDR drops the PES of a packet with the transport error indicator set, but it passes a PES
 * with lost packets (a gap of the continuity counter) on. Such an incomplete access unit may
 * hang a hardware decoder. The video PIDs are detected by the stream id of their PES.
 * The numbers of the packets are counted since the plugin start (statistics of the setup menu).
 * The lost and damaged packets before the stream start are counted separately: the PES
 * packets, which are passed on before the first decodable frame, are dropped anyway.
 *
 * @ingroup misc
 */
class cTsVideoCheck {
public:
	void Reset(void);
	void ResetCounters(void);
	void Check(const uint8_t *, int, bool);
	bool IsDamaged(const uint8_t *) const;
	int GetLostPackets(void) const { return m_lostPackets; }                         ///< number of lost packets after the stream start
	int GetErrorPackets(void) const { return m_errorPackets; }                       ///< number of packets with an error after the stream start
	int GetScrambledPackets(void) const { return m_scrambledPackets; }               ///< number of scrambled packets
	int GetLostPacketsBeforeStart(void) const { return m_lostPacketsBeforeStart; }   ///< number of lost packets before the stream start
	int GetErrorPacketsBeforeStart(void) const { return m_errorPacketsBeforeStart; } ///< number of packets with an error before the stream start
private:
	static constexpr int NUM_PIDS = 0x2000;         ///< number of PIDs

	std::bitset<NUM_PIDS> m_videoPid;               ///< PIDs of a video stream
	std::array<int8_t, NUM_PIDS> m_cc{};            ///< last continuity counter of a PID (-1 = unknown)
	bool m_initialized = false;                     ///< m_cc is initialized
	std::atomic<int> m_lostPackets = 0;             ///< number of lost packets after the stream start
	std::atomic<int> m_errorPackets = 0;            ///< number of packets with an error after the stream start
	std::atomic<int> m_scrambledPackets = 0;        ///< number of scrambled packets
	std::atomic<int> m_lostPacketsBeforeStart = 0;  ///< number of lost packets before the stream start
	std::atomic<int> m_errorPacketsBeforeStart = 0; ///< number of packets with an error before the stream start

	static bool HasGap(const uint8_t *, int);
};

#endif
