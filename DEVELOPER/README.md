# Developer Documentation - drmdevice

This document contains technical documentation for developers.

## Source Files

The source files are in the main directory, like in VDR itself, only the mediaplayer
has its own directory. They belong to these parts:

| Part | Files | Content |
|---|---|---|
| Plugin | plugindrmdevice, config, menu, setupmenu, infomessage, statistics | entry point, setup.conf, SVDRP and services, main and setup menu, hotkeys, messages, statistics (setup menu and overlay) |
| Output device | device, devicestate, devicepip, statemachine | the cDevice for VDR: PES/TS input, buffering, A/V sync, state machine of the playmodes, PiP |
| Input | pes, h264parser, jittertracker | PES parsing and reassembly, checks of the TS packets, H.264 SPS parsing, jitter of the arriving packets |
| Video | videostream, videodecoder, decoderwatchdog, videofilter, videorender | video input queue, decoder (hardware/software), watchdog of a stalled decoder, deinterlacer and scaler, display thread and A/V sync |
| Display (DRM) | drmdevice, drmplane, drmbuffer, drmhdr, edid, hardwaredevice | DRM/KMS modesetting, planes, buffers, HDR metadata, EDID of the display, quirks of the hardware |
| Audio | audio, audiodecoder, audiotempo, audioprocessor, ac3encoder, spdif, alsadevice, ringbuffer, filllevel, pidcontroller | audio output stream and filters, decoder, tempo, normalizer/compressor/dialogue boost, AC-3 encoder, passthrough (IEC 61937), ALSA, ring buffer, clock drift compensation |
| OSD | osdprovider, softosd, openglosd, openglshader, dummyosd | OSD provider, software OSD, OpenGL/ES OSD and its shaders |
| PiP | pip | PiP receiver and handler (the device part is devicepip) |
| Mediaplayer | mediaplayer/: mediaplayer, mediaplayermenu, mediamenu, mediaresume, pictureoverview, playlist, subtitle, subtitletext | player and control, the mediaplayer menu (files, playlists), sub menus (commands, info, playlists), resume positions, thumbnails of the pictures, playlists, subtitles |
| Images of the video | grab, framesnapshot, mappedframe, framesampler, ambient, testpicture | screenshots (SVDRP GRAB), snapshots and CPU mapping of displayed buffers, ambient image service, test picture |
| Helpers | logger, misc, pool, queue | logging, helper functions, object pool, thread-safe queue |
| Services | services/ | headers of the service interfaces for other plugins |
| Tests | tests/ | unit tests (`make -C tests test`) |

## Playmode Graph

This graph is a representation, how VDR changes the playmode and which commands are called in the device. It is the base graph for the following state diagrams. Simply walk through the graph from top to bottom. Every box start with the VDR command (Play(), Pause(), Forward(), Backward()) and includes the current playmodes the command is executed on.

```mermaid
graph TD
%% Playmodes

    Player --> ToPlayPlay["**Play():**<br>pmPause<br>pmPlay<br>pmSlow(forward)"]
    Player --> ToPlayPause["**Pause():**<br>pmStill<br>pmPause"]
    ToPlayPlay --------> DevicePlay["DevicePlay()"]
    ToPlayPause --------> DevicePlay["DevicePlay()"]

    Player--> ToFreezeForward["**Forward():**<br>pmSlow(forward)"]
    ToFreezeForward --------> DeviceFreeze["DeviceFreeze()"]

    Player--> ToMuteForward["**Forward():**<br>pmStill<br>pmPause"]
    ToMuteForward ------> DeviceMute["DeviceMute()"]

    Player --> ToClearPlay["**Play():**<br>pmStill<br>pmFast(forward)<br>pmFast(backward)<br>pmSlow(backward)"]
    Player --> ToClearPause["**Pause():**<br>pmFast(forward)<br>pmFast(backward)<br>pmSlow(backward)"]
    Player--> ToClearForward["**Forward():**<br>pmPlay<br>pmFast(forward)<br>pmFast(backward)<br>pmSlow(backward)"]
    Player --> ToClearBackward["**Backward():**<br>pmStill<br>pmPause<br>pmPlay<br>pmFast(forward)<br>pmFast(backward)<br>pmSlow(forward)<br>pmSlow(backward)"]

    Player --> ToClearStillPicture["**Goto():**<br>Mark editing<br>(pause after edit)"]
    ToClearStillPicture ---> DeviceClear["DeviceClear()"]
    DeviceClear ---> ClearToStillPicture["**Goto():**<br>Mark editing<br>(pause after edit)"]
    ClearToStillPicture ----> DeviceStillPicture["DeviceStillPicture()"]

    Player --> ToClearStillPicture2["**Goto():**<br>Mark editing<br>(play after edit)"]
    ToClearStillPicture2 ---> DeviceClear["DeviceClear()"]
    DeviceClear ---> ClearToPlayStillPicture["**Goto():**<br>Mark editing<br>(play after edit)"]
    ClearToPlayStillPicture ----> DevicePlay["DevicePlay()"]

    Player --> ToClearSkip["**SkipSeconds():**<br>Yellow/Green jumping"]
    ToClearSkip ---> DeviceClear["DeviceClear()"]
    DeviceClear ---> ClearToPlaySkip["**SkipSeconds():**<br>Yellow/Green jumping"]
    ClearToPlaySkip ----> DevicePlay["DevicePlay()"]

    ToClearPlay ---> DeviceClear["DeviceClear()"]
    ToClearPause ---> DeviceClear["DeviceClear()"]
    ToClearForward ---> DeviceClear["DeviceClear()"]
    ToClearBackward ---> DeviceClear["DeviceClear()"]

    Player --> ToFreeze["**Pause():**<br>pmPlay<br>pmSlow(forward)"]
    ToFreeze --------> DeviceFreeze["DeviceFreeze()"]

    DeviceClear ---> ClearToPlayPlay["**Play():**<br>pmStill<br>pmFast(forward)<br>pmFast(backward)<br>pmSlow(backward)"]
    DeviceClear ---> ClearToPlayBackward["**Backward():**<br>pmFast(backward)"]
    DeviceClear ---> ClearToPlayForward["**Forward():**<br>pmFast(forward)"]
    ClearToPlayPlay ----> DevicePlay["DevicePlay()"]
    ClearToPlayForward ----> DevicePlay["DevicePlay()"]
    ClearToPlayBackward ----> DevicePlay["DevicePlay()"]

    DeviceClear ---> ClearToMuteForward["**Forward():**<br>pmPlay<br>pmFast(backward)<br>pmSlow(backward)"]
    DeviceClear ---> ClearToMuteBackward["**Backward():**<br>pmStill<br>pmPause<br>pmPlay<br>pmFast(forward)<br>pmSlow(forward)"]
    ClearToMuteForward --> DeviceMute["DeviceMute()"]
    ClearToMuteBackward --> DeviceMute["DeviceMute()"]

    DeviceMute --> ToTrickSpeedForward["**Forward():**<br>pmStill<br>pmPause<br>pmPlay<br>pmFast(backward)<br>pmSlow(backward)"]
    DeviceMute --> ToTrickSpeedBackward["**Backward():**<br>pmStill<br>pmPause<br>pmPlay<br>pmFast(forward)<br>pmSlow(forward)"]
    ToTrickSpeedForward --> DeviceTrickSpeed["DeviceTrickSpeed"]
    ToTrickSpeedBackward --> DeviceTrickSpeed["DeviceTrickSpeed"]

    DeviceClear ---> ClearToFreezePause["**Pause():**<br>pmFast(forward)<br>pmFast(backward)<br>pmSlow(backward)"]
    DeviceClear ---> ClearToFreezeBackward["**Backward():**<br>pmSlow(backward)"]
    ClearToFreezePause ----> DeviceFreeze["DeviceFreeze()"]
    ClearToFreezeBackward ----> DeviceFreeze["DeviceFreeze()"]

    DevicePlay --> pmPlay["pmPlay"]
    DeviceFreeze --> pmPause["pmPause"]
    DeviceStillPicture --> pmStill["pmStill"]
    DeviceTrickSpeed --> pmTrick["pmFast(forward)<br>pmFast(backward)<br>pmSlow(forward)<br>pmSlow(backward)"]

    %% Styling
    classDef player fill:#90caf9,stroke:#1976d2,stroke-width:2px,color:#000000
    classDef endpoint fill:#e57373,stroke:#d32f2f,stroke-width:3px,color:#000000
    classDef commands fill:#81c784,stroke:#388e3c,stroke-width:2px,color:#000000

    class Player player
    class DeviceClear,DeviceMute commands
    class DevicePlay,DeviceFreeze,DeviceTrickSpeed,DeviceStillPicture endpoint
```

## State Diagram

This is the model of the state machine implemented in statemachine.cpp.  
The diagram doesn't contain the DetachEvent. This event can be triggered in every state and causes a state change to DETACHED.

```mermaid
stateDiagram-v2
    [*] --> Detached: Initialize

    Detached --> Stop: AttachEvent

    Stop --> Buffering: PlayEvent
    Stop --> Detached: PlayEvent (audio init failed)

    Buffering --> Play: BufferingThresholdReachedEvent<br/>ScheduleResyncAtPtsMsEvent
    Buffering --> Stop: StopEvent
    Buffering --> TrickSpeed: TrickSpeedEvent (via Play)

    Play --> TrickSpeed: TrickSpeedEvent
    Play --> Stop: StopEvent
    Play --> Buffering: BufferUnderrunEvent<br/>ResyncEvent

    TrickSpeed --> Play: PlayEvent
    TrickSpeed --> Stop: StopEvent

    classDef stopState fill:#e57373,stroke:#d32f2f,stroke-width:2px,color:#000
    classDef playState fill:#81c784,stroke:#388e3c,stroke-width:2px,color:#000
    classDef trickspeedState fill:#64b5f6,stroke:#1976d2,stroke-width:2px,color:#000
    classDef detachState fill:#fd00fd,stroke:#ca00ca,stroke-width:2px,color:#000
    classDef buffering fill:#fff59d,stroke:#fbc02d,stroke-width:2px,color:#000000

    class Stop stopState
    class Play playState
    class TrickSpeed trickspeedState
    class Detached detachState
    class Buffering buffering
```

Some events are handled without a state change:

- `PauseEvent` pauses the playback in PLAY and TRICK_SPEED (ignored in BUFFERING).
- `PlayEvent` resumes a paused playback in PLAY.
- `TrickSpeedEvent` changes the speed or direction in TRICK_SPEED.
- `StillPictureEvent` shows a still picture in STOP, BUFFERING, PLAY and TRICK_SPEED.
- `DisplayChangeEvent` changes the display mode in every state except DETACHED (and creates the osd anew in its size, if the osd plane can't scale or with VideoOsdFollowsDisplayMode).
- `ScheduleResyncAtPtsMsEvent` schedules a resync in PLAY.
- A `BufferUnderrunEvent` is ignored in STOP, BUFFERING and TRICK_SPEED.

## Video Data Flow Call Graph

This section shows the complete data flow of video frames from VDR through the plugin to the display hardware.

### Overview

The video pipeline consists of 4 main threads:

1. 🔵**VDR Thread** - Receives video data from VDR (`cOutputDevice::PlayVideo()`)
2. 🟣**Decoding Thread** - Decodes video packets using FFmpeg (`cVideoStream::Action()`)
3. 🟠**Filter Thread** - Applies filters (deinterlacing, conversion to NV12) (`cVideoFilter::Action()`)
4. 🟢**Display Thread** - Syncs with audio and commits frames to DRM/KMS (`cVideoRender::Action()`)

- 🔴 Hardware (DRM/KMS display hardware)
- 🟡 Buffers (frame buffers and queues)

Besides the video pipeline, the audio thread (`cAudioStream::Action()`) writes the audio to ALSA, the event handler thread (`cEventHandler::Action()`) runs the state machine and the OpenGL thread (`cOglThread::Action()`) renders the OSD. The mediaplayer reads the files in its player thread (`cDrmDevicePlayer::Action()`), the thumbnails of the pictures are created in their own thread (`cPictureOverview::Action()`).

### Detailed Call Graph

```mermaid
graph TD
    %% VDR Thread
    VDR[VDR Core] --> |PES Packet|PlayVideo["cOutputDevice::PlayVideo"]
    PlayVideo --> |PES Packet|PlayVideoInternal["cOutputDevice::PlayVideoInternal"]
    PlayVideoInternal --> |PES Payload|Reassembly["cReassemblyBufferVideo<br/>Push/PopAvPacket"]
    Reassembly --> |AVPacket|PushPkt["cVideoStream::PushAvPacket"]
    PushPkt --> |AVPacket|PktQueue["cVideoStream::m_packets<br/>**192**x AVPacket"]

    %% Decoding Thread
    PktQueue --> DecThread["cVideoStream::Action"]
    DecThread --> DecInput["cVideoStream::DecodeInput"]
    DecInput --> |AVPacket|SendPkt["cVideoDecoder::SendPacket"]
    SendPkt --> |MPEG2/H.264/HEVC Decoding|RecvFrame["cVideoDecoder::ReceiveFrame"]
    RecvFrame --> |AVFrame|DecInput
    DecInput --> |AVFrame|RenderFrame["cVideoStream::RenderFrame"]

    %% Filter Thread Decision
    RenderFrame --> |AVFrame|FormatCheck{Frame format?}
    FormatCheck -->|YUV420P or<br/>DRM_PRIME to be deinterlaced| FilterPush["cVideoFilter::PushFrame"]
    FormatCheck -->|DRM_PRIME| PushMainFrame["cVideoRender::PushMainFrame"]

    %% Filter Thread Path
    FilterPush --> FilterQueue["cVideoFilter::m_frames<br/>**3**x AVFrame"]
    FilterQueue --> FilterAction["cVideoFilter::Action"]
    FilterAction --> |Interlaced DRM_PRIME|HWDeint["FFmpeg filter:<br/>HW Deinterlacer"]
    FilterAction --> |YUV420P|SWDeint["FFmpeg filter:<br/>Convert to NV12 with optional SW Deinterlacing"]
    HWDeint -->|Progressive DRM_PRIME| PushMainFrame
    SWDeint --> |NV12|PushMainFrame

    %% Render buffers
    PushMainFrame --> |AVFrame|PushFrame["cVideoRender::PushFrame<br/>cVideoRender::m_drmBufferPool **36**x cDrmBuffer"]
    PushFrame --> |cDrmBuffer|RenderQueue["cVideoRender::m_drmBufferQueue<br/>**5**x cDrmBuffer"]

    %% Display Thread
    RenderQueue --> |cDrmBuffer|DispThread["cVideoRender::Action"]
    DispThread --> DisplayFrame["cVideoRender::DisplayFrame<br/>(A/V sync)"]
    DisplayFrame --> |cDrmBuffer|PageFlip["cVideoRender::PageFlip"]
    PageFlip --> |cDrmBuffer|CommitBuf["cVideoRender::CommitBuffer"]

    CommitBuf --> |cDrmDevice|DrmCommit["drmModeAtomicCommit"]

    DrmCommit --> Hardware["Display Hardware"]

    %% Styling
    classDef vdrThread fill:#90caf9,stroke:#1976d2,stroke-width:2px,color:#000000
    classDef decThread fill:#ce93d8,stroke:#8e24aa,stroke-width:2px,color:#000000
    classDef filterThread fill:#ffb74d,stroke:#f57c00,stroke-width:2px,color:#000000
    classDef displayThread fill:#81c784,stroke:#388e3c,stroke-width:2px,color:#000000
    classDef hardware fill:#e57373,stroke:#d32f2f,stroke-width:3px,color:#000000
    classDef buffer fill:#fff59d,stroke:#fbc02d,stroke-width:2px,color:#000000

    class VDR,PlayVideo,PlayVideoInternal,Reassembly,PushPkt vdrThread
    class DecThread,DecInput,SendPkt,RecvFrame,RenderFrame,FormatCheck,FilterPush decThread
    class FilterAction,HWDeint,SWDeint filterThread
    class DispThread,DisplayFrame,PageFlip,CommitBuf,DrmCommit displayThread
    class Hardware hardware
    class PktQueue,FilterQueue,PushMainFrame,PushFrame,RenderQueue buffer
```

The frames are pushed either by the decoding thread or by the filter thread into the render queue.
`cVideoRender::PushFrame()` takes a `cDrmBuffer` from the pool and wraps the frame into it (see "DRM Buffer Strategies").
If the HW deinterlacer is used, the filter thread waits, until two frames fit into the render queue (one for each field of the frame).

## Frame Routing

The following graph shows the path of the frames from the decoder to the render queue, also considering trick speed mode.
The path only depends on the frame format, the interlacing and the mode.

```mermaid
flowchart TD
    FilterThreadForceProgressive["Filter Thread<br/>_scale_ (only conversion to NV12)"]
    FilterThreadProgressive["Filter Thread<br/>_scale_ (only conversion to NV12)"]
    FilterThreadHwDeinterlacer["Filter Thread<br/>_deinterlace_v4l2m2m_"]
    FilterThreadSwDeinterlacer["Filter Thread<br/>_bwdif=1:-1:0_"]
    PushFrame["cVideoRender::PushFrame"]
    RenderQueue["Render Queue"]

    Decoder --> TrickSpeedDecision{Mode?}
    TrickSpeedDecision --> |Trick Speed|TrickSpeedFormat{Format?}
    TrickSpeedFormat --> |__SW decoded__<br/>YUV420P<br/>_progressive or interlaced_|FilterThreadForceProgressive
    TrickSpeedFormat --> |__HW decoded__<br/>DRM_PRIME<br/>_progressive or interlaced_|PushFrame
    FilterThreadForceProgressive --> |NV12<br/>progressive or interlaced|PushFrame

    TrickSpeedDecision --> |Normal Playback|NormalPlaybackFormat{Format?}
    NormalPlaybackFormat --> |__SW decoded__<br/>YUV420P<br/>_interlaced_|FilterThreadSwDeinterlacer
    NormalPlaybackFormat --> |__SW decoded__<br/>YUV420P<br/>_progressive_|FilterThreadProgressive
    NormalPlaybackFormat --> |__HW decoded__<br/>DRM_PRIME<br/>_interlaced_|FilterThreadHwDeinterlacer
    NormalPlaybackFormat --> |__HW decoded__<br/>DRM_PRIME<br/>_progressive_|PushFrame
    FilterThreadSwDeinterlacer --> |NV12<br/>progressive|PushFrame
    FilterThreadProgressive --> |NV12<br/>progressive|PushFrame
    FilterThreadHwDeinterlacer --> |DRM_PRIME<br/>progressive|PushFrame
    PushFrame --> |DRM_PRIME|RenderQueue

    classDef decThread fill:#ce93d8,stroke:#8e24aa,stroke-width:2px,color:#000000
    classDef filterThread fill:#ffb74d,stroke:#f57c00,stroke-width:2px,color:#000000
    classDef displayThread fill:#81c784,stroke:#388e3c,stroke-width:2px,color:#000000
    classDef buffer fill:#fff59d,stroke:#fbc02d,stroke-width:2px,color:#000000

    class Decoder decThread
    class FilterThreadForceProgressive,FilterThreadProgressive,FilterThreadHwDeinterlacer,FilterThreadSwDeinterlacer filterThread
    class RenderQueue displayThread
    class PushFrame buffer
```

An interlaced frame in normal playback is only deinterlaced (`cVideoStream::RenderFrame()`), if

- the deinterlacer isn't disabled in the setup,
- the stream is interlaced: not HEVC and at most 30 frames per second, or the frame is marked as interlaced,
- the display can't show the interlaced mode or the display mode shall not follow the interlacing of the video.

Otherwise, the interlaced frame takes the progressive path of the graph (e.g. to be shown in an interlaced display mode).
The deinterlacer doubles the frame rate (one frame per field), so the requested display mode has the double refresh rate.

## Video Decoder

### Decoder Selection

The decoder is opened with the first decodable packet of a stream (`cVideoStream::OpenDecoder()`).
`cVideoDecoder::Open()` searches the FFmpeg decoders for the codec:

```mermaid
flowchart TD
    Start["cVideoDecoder::Open()"] --> HW{"FFmpeg decoder for the codec<br/>with a DRM_PRIME hw config?"}
    HW --> |yes|OpenHW["open the hardware decoder<br/>(1 thread)"]
    HW --> |no|OpenSW["open the software decoder<br/>(4 threads)"]
    OpenHW --> |failed|OpenSW
    OpenHW --> |ok|Done["decoding"]
    OpenSW --> Done
```

A hardware decoder outputs DRM_PRIME frames, a software decoder YUV420P frames (see "Frame Routing").
The decoder name and type are shown in the setup menu statistics.

### Error Handling

| Situation | Handling |
|-----------|----------|
| The decoder doesn't accept the packet (`EAGAIN`) | The packet stays in the queue and is sent again. |
| The decoder was drained (`EOF`) | The decoder is flushed. With `QUIRK_CODEC_FLUSH_WORKAROUND`, it is closed and opened again instead. |
| The hardware decoder fails (`EIO` on send or receive) | The decoder is restarted (`cVideoStream::RestartDecoder()`): it is closed and opened again with the next packet like a new stream. |
| The hardware decoder stalls: no frame for 2s, while packets are waiting and the output isn't full (normal playback of the main stream) | The decoder is restarted (`cDecoderWatchdog`, can be switched off with `DecoderWatchdog`). |
| The hardware decoder doesn't output a frame after `DecoderFallbackToSwNumPkts` packets | If `DecoderFallbackToSw` is set, the software decoder is used. |
| The PTS jumps more than 5s | The decoder is drained, so the frames before the jump are output first. |
| H.264 stream start with P-frames referencing missing frames | If `DropInvalidH264PFrames` is set, these P-frames are dropped up to the configured number of I-frames. |
| The decoder marks a frame as corrupt | The frame is displayed, a warning is logged. |

The setup menu shows the minimum for `DecoderFallbackToSwNumPkts` next to it: the maximum number of packets, which the hardware decoder needed for its first frame, plus one.

### Hardware Quirks

Some hardware needs special handling.
`cHardwareDevice` detects the hardware from the device tree (`/sys/firmware/devicetree/base/compatible`) and sets its quirks:

| Quirk | Hardware | Handling |
|-------|----------|----------|
| `QUIRK_CODEC_FLUSH_WORKAROUND` | Raspberry Pi 2-5 (bcm2836, bcm2837, bcm2711, bcm2712) | The hardware decoder doesn't flush correctly (`avcodec_flush_buffers()`), so it is closed and opened again. |
| `QUIRK_DROP_DAMAGED_VIDEO` | Amlogic (gxbb, gxl, gxm, g12a, g12b, sm1, s4) | The hardware decoder may hang on an incomplete frame, so `DropDamagedVideo` (automatic) drops the damaged video up to the next key frame (see "Lost and Damaged Video TS Packets"). |

To add a quirk, extend `enum HardwareQuirks` and the device table in hardwaredevice.h and add a test in tests/test_hardwaredevice.cpp.

## DRM Buffer Strategies

A frame can only be displayed, if it is in a DRM framebuffer.
`cVideoRender::PushFrame()` takes a `cDrmBuffer` from the pool (`m_drmBufferPool`, 36 buffers) for every frame, which is pushed into the render queue.
Two strategies decide how this is done. Both are chosen with the first frame after they were reset:

- The **decoding strategy** (`cDecodingStrategy`) depends on the frame format and decides, how the frame gets into the buffer.
- The **buffer strategy** (`cBufferStrategy`) depends on the frame format and the trick speed and decides, which buffer of the pool is used.

| Frame                       | Decoding strategy           | Buffer strategy                 | Buffer used                                                         |
|-----------------------------|-----------------------------|---------------------------------|---------------------------------------------------------------------|
| DRM_PRIME (HW decoded)      | `cDecodingStrategyHardware` | `cBufferStrategyReuseHardware`  | the buffer, which already imported the DMA-BUF of the frame, otherwise an unused one |
| NV12 (SW decoded, filtered) | `cDecodingStrategySoftware` | `cBufferStrategyReuseSoftware`  | a buffer, whose presentation has finished, otherwise an unused one  |
| any frame in trick speed    | (as above)                  | `cBufferStrategyUseOnce`        | an unused buffer, which is destroyed after its presentation         |

### Hardware Decoded Frames

A hardware decoder outputs its frames in a small set of DMA-BUFs, which it uses again and again.
The DMA-BUF is imported into a buffer only once (`drmPrimeFDToHandle()`, `drmModeAddFB2WithModifiers()`).
The next frame in the same DMA-BUF uses the same buffer and its framebuffer again, the frame data isn't copied.

When the decoder is reopened, its new DMA-BUFs may get the file descriptor numbers of the old ones.
Therefore, a buffer is only reused, if the inode of the DMA-BUF is the same.
Otherwise, the buffers of the closed DMA-BUFs are destroyed (`cDrmBufferPool::DestroyStaleImports()`).
A buffer, which is queued or displayed, keeps its DMA-BUF open and is never destroyed.

### Software Decoded Frames

The frames of the filter thread are in normal memory.
Each buffer gets its own NV12 dumb buffer, and the frame is copied into it line by line (`cDecodingStrategySoftware::PrepareDrmBuffer()`).
After that, the frame is replaced by a DRM_PRIME frame, which references the buffer.
A buffer is created again, if the resolution changes.

### Trick Speed

In trick speed, the decoder is drained and flushed (or reopened) often, so its DMA-BUFs change.
Every buffer is used only once and destroyed after its presentation (`cBufferStrategyUseOnce`).

### Lifetime of a Buffer

```mermaid
stateDiagram-v2
    [*] --> Unused
    Unused --> Queued: PushFrame()<br/>(setup, presentation pending)
    Queued --> Displayed: PageFlip()
    Queued --> Done: frame dropped (A/V sync) or page flip failed
    Displayed --> Done: next frame displayed
    Done --> Queued: reused for the next frame
    Done --> Unused: destroyed (use once, stale import, resolution change)
```

`cDrmBuffer::PresentationFinished()` frees the frame, so a hardware decoder gets its DMA-BUF back.

The buffer strategy is reset, when TRICK_SPEED is entered or left, both strategies are reset in STOP.

## Picture in Picture

The pip video is received by a second device and decoded by its own decoding thread.
It is displayed on its own DRM plane, together with the main video in the same atomic commit.

```mermaid
graph TD
    Handler["cPipHandler::Start<br/>switch a free device to the pip channel"] --> Receiver["cPipReceiver<br/>(video PID only)"]
    Receiver --> |TS Packet|ParseTs["cPipReceiver::ParseTs<br/>cTsToPes"]
    ParseTs --> |PES Packet|PlayPip["cOutputDevice::PlayPipVideo<br/>cOutputDevice::PlayVideoInternal"]
    PlayPip --> |AVPacket|PipStream["cPipVideoStream<br/>own decoding thread,<br/>no deinterlacer"]
    PipStream --> |AVFrame|PushPip["cVideoRender::PushPipFrame<br/>m_pipDrmBufferPool"]
    PushPip --> |cDrmBuffer|PipQueue["cVideoRender::m_pipDrmBufferQueue"]
    PipQueue --> DisplayFrame["cVideoRender::DisplayFrame"]
    MainQueue["cVideoRender::m_drmBufferQueue"] --> DisplayFrame
    DisplayFrame --> |main and pip cDrmBuffer|PageFlip["cVideoRender::PageFlip<br/>video, pip and osd plane"]

    classDef vdrThread fill:#90caf9,stroke:#1976d2,stroke-width:2px,color:#000000
    classDef decThread fill:#ce93d8,stroke:#8e24aa,stroke-width:2px,color:#000000
    classDef displayThread fill:#81c784,stroke:#388e3c,stroke-width:2px,color:#000000
    classDef buffer fill:#fff59d,stroke:#fbc02d,stroke-width:2px,color:#000000

    class Handler,Receiver,ParseTs,PlayPip vdrThread
    class PipStream,PushPip decThread
    class DisplayFrame,PageFlip displayThread
    class PipQueue,MainQueue buffer
```

- **Receiving:** `cPipHandler` switches a free device (`GetDevice()`) to the pip channel and attaches a `cPipReceiver` for the video PID.
- **Main stream first:** The device is searched with `TRANSFERPRIORITY`, the receiver has a priority below it. So the pip never takes the device or the CAM of the live view or of a recording, but they take the ones of the pip. A device, which receives the transponder already, is shared.
- **Encrypted channels:** The receiver has the channel id and a priority above `MINPRIORITY`, so the CAM of its device decrypts the channel. An encrypted channel needs a device, which neither shows the live view nor records (`PipCanDecrypt()`), the live channel itself is decrypted already.
  The receiver converts the TS packets to PES packets like VDR's `cDevice::PlayTs()` and plays them with `PlayPipVideo()`, which uses the same video reassembly as the main video.
- **Full queue:** `Receive()` runs in the receiving device's thread and must return fast.
  If the packet queue is full, it retries 20 times every 5ms and then resets the pip stream (`TryResetPipStream()`, only if the state machine isn't locked).
- **Decoding:** `cPipVideoStream` has its own decoder, DRM buffer pool and render queue. The deinterlacer is permanently disabled.
- **Display:** The pip video has no audio and no A/V sync. The display thread takes one pip frame from the queue with every call of `DisplayFrame()` and commits it with the main video. It is scaled and positioned by the plane (`PipScalePercent`, `PipLeftPercent`, `PipTopPercent` or the `PipAlt*` values).
- **Availability:** Pip needs a DRM plane for it (`cDrmDevice::HasPipPlane()`) and the attached state. It can be disabled with the start parameter `-w disable-pip`.
  The pip stream is reset, when pip is stopped or the device is detached.

## Audio Data Flow Call Graph

The audio is received and decoded in the VDR thread.
The audio thread writes the samples (or the bitstream for passthrough) from a ringbuffer to ALSA.

```mermaid
graph TD
    %% VDR Thread
    VDR[VDR Core] --> |PES Packet|PlayAudio["cOutputDevice::PlayAudio"]
    PlayAudio --> |PES Payload|Reassembly["cReassemblyBufferAudio<br/>sync word search"]
    Reassembly --> |AVPacket|Decode["cAudioDecoder::Decode"]
    Decode --> PassCheck{Passthrough<br/>of the codec?}
    PassCheck --> |yes|Passthrough["cAudioDecoder::Passthrough<br/>cSpdifMuxer: IEC 61937 bursts"]
    PassCheck --> |no|DecodePCM["cAudioDecoder::DecodePCM<br/>FFmpeg audio decoder"]
    Passthrough --> |passthrough not possible|DecodePCM
    DecodePCM --> |AVFrame|Filter["cAudioStream::Filter<br/>channelmap, superequalizer,<br/>aformat (downmix, resampling to S16)"]
    Filter --> |AVFrame|EnqueueFrame["cAudioStream::EnqueueFrame<br/>compressor, normalizer"]
    EnqueueFrame --> Enqueue["cAudioStream::Enqueue<br/>clock drift: insert/drop one sample"]
    Passthrough --> |spdif burst|EnqueueSpdif["cAudioStream::EnqueueSpdif"]
    EnqueueSpdif --> Enqueue
    Enqueue --> Ringbuffer["cAudioStream::m_pRingbuffer<br/>~4s 8ch 48kHz"]

    %% Audio Thread
    Ringbuffer --> AudioThread["cAudioStream::Action"]
    AudioThread --> CyclicCall["cAudioStream::CyclicCall"]
    CyclicCall --> |audio|SendAudio["cAudioStream::SendAudio<br/>software volume"]
    CyclicCall --> |passthrough: paused<br/>or bitstream gap|SendPause["cAudioStream::SendPause<br/>pause bursts"]
    SendAudio --> Alsa["cAlsaDevice::Write"]
    SendPause --> Alsa
    Alsa --> Hardware["Audio Hardware"]

    %% Styling
    classDef vdrThread fill:#90caf9,stroke:#1976d2,stroke-width:2px,color:#000000
    classDef audioThread fill:#81c784,stroke:#388e3c,stroke-width:2px,color:#000000
    classDef hardware fill:#e57373,stroke:#d32f2f,stroke-width:3px,color:#000000
    classDef buffer fill:#fff59d,stroke:#fbc02d,stroke-width:2px,color:#000000

    class VDR,PlayAudio,Reassembly,Decode,PassCheck,Passthrough,DecodePCM,Filter,EnqueueFrame,Enqueue,EnqueueSpdif vdrThread
    class AudioThread,CyclicCall,SendAudio,SendPause,Alsa audioThread
    class Hardware hardware
    class Ringbuffer buffer
```

- 🔵 VDR thread
- 🟢 Audio thread
- 🔴 Hardware
- 🟡 Buffer

### Decoding and Passthrough

`cAudioDecoder::Decode()` passes the packet through, if the codec is enabled for passthrough (AC-3, E-AC-3, DTS, DTS-HD, TrueHD).
Otherwise, the packet is decoded to PCM.
The decoder is opened with the first packet and opened again, if the codec changes (e.g. AC-3 to E-AC-3 within the same PES stream id).

If the audio device can't be set up for the passthrough format (e.g. the needed sample rate isn't offered), the stream is decoded until the next codec change.
DTS-HD falls back to the passthrough of the DTS core first.

The audio device is set up again, when the format changes (`cAudioDecoder::CheckUpdateFormat()`): passthrough on/off, sample rate or number of channels.
For PCM, the filter graph converts the frames to the format of the device: the channels are mapped (`channelmap`), the equalizer is applied (`superequalizer`) and `aformat` converts to interleaved signed 16 bit samples with the sample rate and channel layout of the device (downmix to stereo, if configured or if the device has fewer channels).

### Ringbuffer and Audio Thread

The ringbuffer holds the samples (or spdif bursts) together with the PTS of the last enqueued data (`m_inputPts`).
The audio thread runs `CyclicCall()` every 1-10ms and writes as much data to ALSA as fits into the hardware buffer.

The PTS values of the audio are derived from the input PTS:

- `GetInputPtsMs()`: PTS at the end of the ringbuffer
- `GetOutputPtsMs()`: PTS of the next sample, which is written to ALSA (input PTS minus the ringbuffer fill level)
- `GetHardwareOutputPtsMs()`: PTS of the sample, which is heard right now (output PTS minus the ALSA delay)

The A/V sync uses the hardware output PTS (see "Audio PTS calculation").

A PTS jump of more than 5s (`AV_SYNC_BORDER_MS`) in the audio input schedules a resync of audio and video (`ScheduleResyncAtPtsMsEvent`).

### Passthrough: Pause Bursts

An AV receiver loses the lock to a bitstream, if the bitstream stops, and needs some time to lock again.
Therefore, the audio thread never stops sending in passthrough mode:

- While the audio is paused (e.g. while buffering), IEC 61937 pause bursts are sent (`SendPause()`).
- If the ringbuffer runs empty during playback, the gap is bridged with pause bursts (`BridgeBitstreamGap()`) and the device buffers again.
- A muted bitstream is replaced by pause bursts, because zeros would let the receiver lose the sync.

The pause bursts already queued in the hardware buffer would falsify the audio PTS.
When the playback starts (leaving BUFFERING or resuming from pause), their delay is stored as baseline (`SetHwDelayBaseline()`) and subtracted in `GetHardwareOutputPtsMs()`.

The clock drift compensation (see "Broadcaster/Playback Device Clock Drift & Recovery") is disabled in passthrough mode, because the bitstream can't be resampled.

## VDR State Management

When managing the VDR states (play/pause/trick speed/...), the following paradigms are followed:

- On every call of above VDR methods, we wait at a single and central location, that the display and decoding threads finish their currently processing packet/frame. Then, the threads are locked (halted), and the necessary changes are done in a thread-safe and predictable way, until they resume their normal work.
- What should happen in which state is also handled in a single and central location. Therefore, VDR's state is tracked in a variable. When one of PlayMode()/Freeze()/Clear()/... are invoked (I call it "events"), they are handled according to in which state VDR is currently in (play/stop/trickspeed). So, you can clearly see in the code, what happens in a particular state, when a specific event is received. The state transitions are handled in cStateMachine::OnEventReceived() and what shall be done when entering or leaving a state is done in cOutputDevice::EnterState() and cOutputDevice::LeaveState().

This was introduced in PR #91.

The events run synchronously in the calling thread (main thread, player, render, audio, SVDRP, ...). The locks are always taken in this order:

1. VDR's osd mutex
2. the mutex of the osd provider (`m_oglMutex`, protects the OpenGL thread)
3. the output framebuffer lock of the OpenGL thread
4. the state machine mutex
5. the render mutex (halt of the display thread)

The mediaplayer calls the device with its thread lock (`LOCK_THREAD`), so it comes first. The mutex of its music request and the one of the thumbnails are held only briefly; the main thread draws the thumbnails with their mutex, the thumbnail thread holds it without other locks.

A state change takes 2. to 4. (`HaltOpenGlThread()`), the OpenGL thread draws with 3. and 4. (`OsdDraw()`). Functions, which other threads call and which use the output objects (renderer, video stream, audio, audio decoder), hold the state machine mutex during the access (`LockAttached()`), a detach can't delete them meanwhile. They must not be called by the state machine itself or by the threads, which it halts (decoder, render), and must not call `IsDetached()` or trigger an event. The grabber has its own mutex, which a detach waits for (`GrabImage()` only tries it).

## Audio/Video Packet Fragmentation Reassembly

The following facts were observed when playing PES streams (live or recorded):

- Video (MPEG2, H.264, HEVC)
  - A PES packet contains at most one frame (not necessarily a complete one).
  - A frame can be fragmented across two PES packets (only 1080p HEVC and 720p H.264, not 576i MPEG2).
  - A frame always starts at the beginning of a PES packet.
  - A PES packet has only a PTS value when it starts with a new frame.
- Audio (MP2, AC-3, E-AC-3, LATM/LOAS, ADTS, DTS)
  - A PES packet can contain multiple frames (six were seen with MP2).
  - A frame can be fragmented across two PES packets (seen with LATM/LOAS, not with MP2).
  - An MP2 frame always starts at the beginning of a PES packet.
  - An LATM/LOAS frame normally does not start at the beginning of a PES packet.
  - There is max one LATM/LOAS frame in a PES packet.

Basically audio and video can use the same reassembly strategy, but audio needs to determine the frame length by reading the codec header.
To avoid this complexity for video frame reassembly, two different approaches are implemented.

### Video Packet Reassembly

The payload of video PES packets is stored in a fragmentation buffer, when the received PES packet comes without PTS value.
When a PES packet with a PTS value arrives (meaning there is a new frame at the start of the PES packet), the current content of the fragmentation buffer is finalized and sent to the decoder.
The frame gets the PTS of the PES packet, which started it.
After clearing the fragmentation buffer, the PES packet's payload is stored in the now empty fragmentation buffer, and the cycle continues.

The reassembly starts with the first PES packet, which has a PTS value and a codec header (`cReassemblyBufferVideo::ParseCodecHeader()`).
All PES packets before are dropped, because the decoder can't start with them.

### Audio Packet Reassembly

Because LATM/LOAS frames (and maybe others) are normally not aligned to PES packet boundaries, the codec's sync word (every codec frame starts with a sync word of usually 11-16 bits) needs to be found in the data.

The challenge is that the codec payload itself can also contain the sync word.
Therefore, it's not sufficient to just search for the sync word, but the codec frame structure needs to be parsed to determine whether it's the sync word or just some random data in the middle of a codec payload.
Every above-mentioned codec header contains the length of its payload.
After the payload, another frame follows immediately in the data stream, again, starting with the sync word.
If the second sync word is found at the expected position, we can be pretty sure that the parsed header and its length information are correct.
Then, the frame with the first sync word is sent to the decoder, followed by the frame with the second sync word, and so on.
If a PES packet contains multiple frames, only the first frame gets the PTS of the PES packet, the following frames have no PTS value.

This synchronization mechanism is only done when a stream starts, or when the data after a frame does not start with the sync word.
The latter can happen for example on bad reception when garbage is received.

## Lost and Damaged Video TS Packets

VDR receives a transport stream (TS) of 188 byte packets from the DVB device.
A video PES packet (usually one frame) is split across many TS packets of the video PID; the first one has the *payload unit start indicator* (PUSI) set.
VDR (`cTsToPes`) collects the payloads of a PID and passes the previous PES packet on, when the next packet with PUSI arrives.
`cOutputDevice` then reassembles the frames from the PES packets (see above) and sends them to the decoder.

```mermaid
flowchart TB
    PES["PES packet (one frame)<br/>PES header | slice data"]
    PES --> TS1["TS packet<br/>PUSI=1, CC=5<br/>PES header, data"]
    PES --> TS2["TS packet<br/>CC=6<br/>data"]
    PES --> TS3["TS packet<br/>CC=7<br/>data"]
    PES --> TSn["TS packet<br/>CC=...<br/>end of the data"]
```

```mermaid
flowchart LR
    DVB[DVB device] -->|TS packets, 188 bytes| PlayTs["cOutputDevice::PlayTs<br/>cTsVideoCheck"]
    PlayTs -->|TS packets| VDR["VDR cTsToPes<br/>collects a PES"]
    VDR -->|"complete PES<br/>(at the next PUSI)"| PlayVideo["cOutputDevice::PlayVideo<br/>frame reassembly"]
    PlayVideo -->|AVPacket| Decoder[Decoder]
```

Every TS packet header contains information to detect a damaged stream:

- **Transport error indicator (TEI)**: the demodulator couldn't correct bit errors. VDR drops the PES packet collected so far and waits for the next PUSI, so the decoder misses a whole frame.
- **Continuity counter (CC)**: a 4 bit counter per PID, which is incremented with every packet with payload (0 to 15, then 0 again). A gap means lost packets. A duplicate packet (the same counter twice) and the discontinuity indicator of the adaptation field are no errors. VDR doesn't check the counter in live mode, it passes the PES packet with the missing data on.
- **Scrambling control**: the packet is still scrambled, its payload is useless for the decoder.

A gap of the continuity counter:

```mermaid
flowchart LR
    CC5[CC=5] --> CC6[CC=6] --> CC7[CC=7] --> CC8[CC=8]
    CC8 -.->|"9 to 13 lost"| CC14["CC=14<br/>expected 9: 5 packets lost"]
    classDef gap fill:#f8d7da,stroke:#c00
    class CC14 gap
```

`cTsVideoCheck` detects the video PIDs by the PES start code and a video stream ID (`cPesVideo::IsStart()`) in a packet with PUSI and checks their packets.
The numbers of lost, damaged and scrambled packets are shown in the statistics of the setup menu, the details are logged with the debug category `L_TS`.
The lost and damaged packets before the stream start (the decoder isn't open yet) are counted separately, because the PES packets before the first decodable frame are dropped anyway.

A software decoder conceals an incomplete frame, but a hardware decoder may fail or hang (e.g. the Amlogic decoder after lost packets at the start of VDR).
So with `DropDamagedVideo` (automatically with the hardware quirk `QUIRK_DROP_DAMAGED_VIDEO`) and a hardware decoder, the damaged frame and the following frames, which may refer to it, are dropped up to the next key frame, where the decoder is restarted like at a new stream.
To find the damaged PES packet, `PlayTs()` then passes the packets one by one to VDR and checks every packet *before* VDR gets it:

- A gap right before a packet with PUSI: the end of the previous PES packet is missing, it is the one VDR passes on now.
- A gap within a PES packet: the PES packet collected now is damaged, VDR passes it on with the next PUSI.

Limits: bit errors without TEI can't be detected in the TS, and exactly 16 (or a multiple of 16) lost packets don't change the 4 bit counter.

## Buffering - A/V-Sync

The audio and video data is buffered when VDR calls `Play()`, `SetPlayMode(pmAudioVideo)`, `SetPlayMode(pmAudioOnly)`, `SetPlayMode(pmAudioOnlyBlack)`, `SetPlayMode(pmVideoOnly)`,`Clear()` or when the buffer underruns during playback.

The plugin offers three different modes for handling the audio and video playback when the stream starts. These different modes play no role if a recording is played back, because all buffers are filled immediately.
If you switch a channel, you have the ability to choose between three different channel switch modes, which can be enabled by the setup menu option "Enable fast channel switch".


### Fast channel switch: off

This is the default option. The first audio PTS value and the first video PTS value which VDR sends (and which are received in `PlayVideo()`/`PlayAudio()`) differ in most cases (up to 3.5s were observed).
The subset having only video or only audio is dropped, so that playback starts at the first frame where video *and* audio are present.
However, the first received video frame is not dropped but displayed immediately after `Clear()` is called.
This comes in handy when using `SkipSeconds()`, having a responsive experience when seeking in a recording.

To calculate if the buffer fill levels are sufficient to start playback, the following algorithm is implemented in `cOutputDevice::CheckPlaybackStartConditions()`:

- Start decoding audio and video as soon as packets arrive, but do not start playback, yet.
- On each `PlayAudio()` invocation and on each iteration of the display thread, check the start conditions.
- The common start PTS is the newer one of the oldest audio PTS and the oldest video PTS in the output buffers, shifted by the setup value `AudioDelay` (`GetFirstAudioPtsMsToPlay()`, `GetFirstVideoPtsMsToPlay()`).
- The synced fill level of each buffer is the span from the common start PTS to the input PTS of that buffer.
- The video is ready, when its synced fill level exceeds the threshold and the render queue is full.
- The audio is ready, when its synced fill level exceeds the threshold (or the audio plays already in fast channel switch mode "video + audio").
- If both are ready, `BufferingThresholdReachedEvent` is fired: the older audio samples are dropped (not in fast channel switch mode "video + audio") and the video starts at the common start PTS.

The threshold is `MIN_BUFFER_FILL_LEVEL_THRESHOLD_MS` (450ms) plus the setup value `AdditionalBufferLengthMs` (`GetBufferFillLevelThresholdMs()`).

If only one of both streams arrives, the stream is played alone, as soon as its buffer exceeds the threshold ("audio only" or "video only").
If the video arrives later during an audio only playback, the device resyncs (`ResyncEvent`) and buffers again with audio and video.

```mermaid
timeline
title Channel switch lifetime (with CHANNEL_SWITCH_AVSYNC, audio buffer 300ms) (ZDF HD -> DasErste HD H.264 720p)

section VDR (422ms)
+ 0ms: channel switch invoked
+ 134ms: SetPlayMode() called
section drmdevice
+ 422ms: PlayVideo() gets first valid data
+ 839ms: PlayAudio() gets first valid data: audio input buffers are filling
+ 961ms: PlayVideo() gets first decodeable I-frame: video input buffers are filling: decoder opening is triggered
section decoder
+ 971ms: decoder opened
+ 974ms: decoder gets first AVPacket
+ 1348ms: decoder delivers first decoded Frame
section Displayed
+ 2133ms: video and audio buffers reached threshold: drop 1028ms of audio data
+ 2193ms: A/V sync: play audio and videos
```

### Fast channel switch: video

Same as above, but immediately present the very first video frame as a stillpicture as soon as the decoder releases it without respect to buffer filllevels.
Start audio and video as soon as they are in sync and enough audio and video is buffered. This mode also drops all audio data which is older than the video PTS, which is waiting for the audio to come up.

```mermaid
timeline
title Channel switch lifetime (with CHANNEL_SWITCH_FAST_VIDEO, audio buffer 300ms) (ZDF HD -> DasErste HD H.264 720p)

section VDR (424ms)
+ 0ms: channel switch invoked
+ 134ms: SetPlayMode() called
section drmdevice
+ 424ms: PlayVideo() gets first valid data
+ 631ms: PlayVideo() gets first decodeable I-frame: video input buffers are filling: decoder opening is triggered
section decoder
+ 747ms: decoder opened
+ 750ms: decoder gets first AVPacket
+ 847ms: PlayAudio() gets first valid data: audio input buffers are filling
+ 1104ms: decoder delivers first decoded Frame
section Displayed
+ 1115ms: renderer displays frame
+ 2134ms: video and audio buffers reached threshold: drop 1036ms of audio samples
+ 2173ms: A/V sync - play audio and video
```

### Fast channel switch: video + audio

Same as the above mode with the difference, that (older) audio is also started immediately as soon as the audio buffer filllevel threshold is reached without respect to an a/v-sync. Audio data typically comes in with 160ms or 192ms packets,
so we may not hit the target buffer threshold value exactly. Therefore, we shrink the audio buffer as soon as its threshold is reached back to the threshold. This mode drops the superfluous audio data BEFORE the audio playback starts.
Otherwise we may have to wait for all audio data to be played out later, although all buffers reached the filllevel thresholds already and audio and video could start in sync.

```mermaid
timeline
title Channel switch lifetime (with CHANNEL_SWITCH_FAST_AUDIO, audio buffer 300ms) (ZDF HD -> DasErste HD H.264 720p)

section VDR (527ms)
+ 0ms: channel switch invoked
+ 138ms: SetPlayMode() called
section drmdevice
+ 527ms: PlayVideo() gets first valid data
+ 734ms: PlayVideo() gets first decodeable I-frame: video input buffers are filling: decoder opening is triggered
section decoder
+ 744ms: decoder opened
+ 747ms: decoder gets first AVPacket
+ 837ms: PlayAudio() gets first valid data: audio input buffers are filling
+ 1003ms: decoder delivers first decoded Frame
section audio
+ 1004ms: audio buffers are filled: drop 52ms of audio data (shrink to 300ms again): start audio playback
section Displayed
+ 1027ms: renderer displays frame and pauses
+ 2127ms: video and audio buffers reached threshold: wait for audio to come up with video pts
+ 2187ms: A/V sync: play audio and video
```


### Audio PTS calculation in normal playback and slow forward trickspeed

```mermaid
gantt
    title Audio PTS calculation
    dateFormat x
    axisFormat %L
    tickInterval 20millisecond
section Audio
    Buffered audio             :             0, 400
    m_pAudio->GetUsedRingbufferMs() :             100, 400
    m_pAudio->GetHardwareOutputDelayMs(): crit, 0, 100
    m_pAudio->GetHardwareOutputPtsMs(): milestone,  0,
    m_pAudio->GetOutputPtsMs(): milestone,  100,
    m_pAudio->GetInputPtsMs() : milestone, 400,
    m_pAudio->GetBufferFillLevelThresholdMs() :   crit, 100, 400
```


### Relationship between buffer filllevels and threshold (fast channel switch off)

```mermaid
---
displayMode: compact
config:
    gantt:
        numberSectionStyles: 2
        topAxis: true
---
gantt
    title A/V-Sync: Video waits for audio buffer to be filled
    dateFormat x
    axisFormat %L
    tickInterval 20millisecond
section Threshold
    GetBufferFillLevelThresholdMs()                        :             80, 530
    If audioBuffer reaches -> start playback               : vert,      530,
    GetFirstAudioPtsMsToPlay()                             : vert,       80,
    If audioBuffer reaches -> start playback               : milestone, 530,
    GetFirstAudioPtsMsToPlay()                             : milestone,  80,
section Audio
    audioBuffer             :              0, 480
    m_pAudio->GetOutputPtsMs(): milestone,   0,
    m_pAudio->GetInputPtsMs() : milestone, 480,
section AudioFilllevel
    to drop                    : crit,   0,  80
    syncedAudioBufferFillLevel :        80, 480
    to wait for                : crit, 480, 530
section Video
    videoBuffer                  :             80, 720
    m_pRender->GetOutputPtsMs()  : milestone,  80,
    m_pVideoStream->GetInputPtsMs(): milestone, 720,
section VideoFilllevel
    syncedVideoBufferFillLevel : 80, 720
```

```mermaid
---
displayMode: compact
config:
    gantt:
        numberSectionStyles: 2
        topAxis: true
---
gantt
    title A/V-Sync: Audio waits for video buffer to be filled
    dateFormat x
    axisFormat %L
    %% this next line doesn't recognise 'decade' or 'year', but will silently ignore
    tickInterval 20millisecond
section Threshold
    GetBufferFillLevelThresholdMs()                        :             80, 530
    If both buffers reach -> start playback                : vert,      530,
    GetFirstAudioPtsMsToPlay()                             : vert,       80,
    If both buffers reach -> start playback                : milestone, 530,
    GetFirstAudioPtsMsToPlay()                             : milestone,  80,
section Audio
    audioBuffer             :             80, 720
    m_pAudio->GetOutputPtsMs(): milestone,  80,
    m_pAudio->GetInputPtsMs() : milestone, 720,
section AudioFilllevel
    syncedAudioBufferFillLevel : 80, 720
section Video
    videoBuffer                  :              0, 480
    m_pRender->GetOutputPtsMs()  : milestone,   0,
    m_pVideoStream->GetInputPtsMs(): milestone, 480,
section VideoFilllevel
    to drop                    : crit,   0,  80
    syncedVideoBufferFillLevel :        80, 480
    to wait for                : crit, 480, 530
```

```mermaid
---
displayMode: compact
config:
    themeCSS: " #trans { fill: Transparent; stroke: Transparent; }"
    gantt:
        numberSectionStyles: 2
        topAxis: true
---
gantt
    title A/V-Sync: Wait for audio and video buffer to be filled
    dateFormat x
    axisFormat %L
    %% this next line doesn't recognise 'decade' or 'year', but will silently ignore
    tickInterval 20millisecond
section Threshold
    GetBufferFillLevelThresholdMs()                        :             80, 530
    after sync                                             : trans,      530, 720
    If videoBuffer reaches -> start playback               : vert,      530,
    GetFirstAudioPtsMsToPlay()                             : vert,       80,
    If videoBuffer reaches -> start playback               : milestone, 530,
    GetFirstAudioPtsMsToPlay()                             : milestone,  80,
section Audio
    audioBuffer             :             80, 400
    m_pAudio->GetOutputPtsMs(): milestone,  80,
    m_pAudio->GetInputPtsMs() : milestone, 400,
section AudioFilllevel
    syncedAudioBufferFillLevel :        80, 400
    to wait for                : crit, 400, 530
section Video
    videoBuffer                  :              0, 480
    m_pRender->GetOutputPtsMs()  : milestone,   0,
    m_pVideoStream->GetInputPtsMs(): milestone, 480,
section VideoFilllevel
    to drop                    : crit,   0,  80
    syncedVideoBufferFillLevel :        80, 480
    to wait for                : crit, 480, 530
```

### Example: Buffering a H.264 Live Stream

This is a real-life example, switching to the TV station "DMAX" (576i/H.264).

The first video packets (20.890-21.510s) are dropped, because they contain no codec information/I-frame.
So, the first frame the decoder outputs is 21.510s, which is also the first frame being displayed.

All audio samples are dropped (21.510-20.302=1.208s), which have PTS values before the initially displayed video frame to let audio and video start in sync.

At the point the buffer threshold is reached (450ms), the audio buffer has a size of 21.886-21.510=0.376s and the video buffer of 22.490-21.510=0.980s.

The audio buffer size is apparently below the threshold in this example.
Nevertheless, the buffer threshold is reached, because the PTS values represent the start of a frame, and the threshold calculation takes the end of the last audio frame into account.

The PTS timestamps in the following timeline are truncated to seconds for simplicity, but represent real values.

```mermaid
timeline
title PTS Timeline: Live Stream Buffering

section Dropped
20.302s: First arrived audio packet
20.890s: First arrived video packet
section Displayed
21.510s: First video packet with a codec syncword being detected: First audio/video frame to be output
21.886s: Last arrived audio packet before the buffer threshold is reached
22.490s: Last arrived video packet before the buffer threshold is reached
```

The time between the first received PES packet of this stream and the first pageflip are 1.8s in this example.

That the first PTS to be output is determined by the video stream seems to be the common case.
If the first audio packet arrives after the first decoded video frame, the initial PTS to be output would be determined by the audio stream.

Side note: For additional responsiveness/optimization, the first video packets (until the first sync word was received), were tried to put through the decoder (opened with the correct codec ID), but the decoder responded with invalid data.
Only tried with H.264.

## Channel Switch with the Zapcache Plugin

The zapcache plugin receives some channels (e.g. the next channel) ahead with free devices.
A channel switch to such a channel doesn't have to tune and starts with the buffered packets since the last I-frame.
The interface is defined in zapcache_service.h, which the zapcache plugin provides and drmdevice copies.

```mermaid
sequenceDiagram
    participant VDR
    participant Device as cOutputDevice
    participant ZapCache as zapcache plugin

    Device->>ZapCache: Start(): CallFirstService(ZAPCACHE_SERVICE_V1_0)
    loop VDR main loop
        Device->>ZapCache: SetOutputAvailable(not detached and no pip)
    end
    VDR->>Device: channel switch, PlayTs(first packet of the new channel)
    Device->>ZapCache: SpliceArmed()
    Device->>ZapCache: Splice(packet, threshold, PlayBufferedTs)
    ZapCache->>Device: PlayBufferedTs(buffered packets since the I-frame)
    ZapCache-->>Device: delay to the live stream (>= 0: switch started with the buffer)
    Device->>Device: cDevice::PlayTs(packet)
    Device->>ZapCache: ReportSwitchEvent(ZAPCACHE_FIRST_PICTURE)
    Device->>ZapCache: ReportSwitchEvent(ZAPCACHE_PLAYBACK_STARTED)
    Device->>ZapCache: ReportFrameCorrection(dropped, repeated)
```

- `PlayTs()` calls `Splice()` for every TS packet, as long as `SpliceArmed()` returns true.
  If the packet is the first one of the new channel, the zap cache plays its buffered packets with `PlayBufferedTs()` (the base class `cDevice::PlayTs()`) first.
- The buffer contains more audio than the threshold.
  In fast channel switch mode "video + audio", the audio starts as soon as its buffer exceeds the threshold, the surplus is dropped, but not the audio of the presented picture.
  The video then starts with the frame of the heard audio: up to 1s (`MAX_START_WITH_AUDIO_SKIP_MS`) of older frames are skipped at once, instead of being dropped one by one by the A/V sync afterwards.
- The zap cache measures the channel switch duration itself, the device reports the first picture and the playback start.
  The repeated and dropped frames of the A/V sync are reported for the statistics of the first 5s after the playback start.
- While the device is detached or shows pip (which needs a free device, too), it reports, that the zap cache can't be used.

## A/V Sync During Playback

After the playback start, the display thread keeps the video in sync with the audio.
The audio is the master clock: it is never stretched or skipped for the A/V sync, only the video frames are repeated or dropped.

The display thread runs `cVideoRender::DisplayFrame()` in a loop (every 1ms, or after 100µs after a page flip or a dropped frame).
A new frame is taken from the render queue only, if the current frame was displayed long enough (`m_framePresentationCounter`) and, in an interlaced display mode, only with every second call (`m_framesPerFlipCycle`).

For each new frame, `FrameDropNecessary()` compares the video PTS with the PTS of the audio, which is heard right now:

```text
audioBehindVideoByMs = videoPts - audioHardwareOutputPts - AudioDelay
```

The PTS differences are taken across the 33-bit wrap of the PTS (`PtsDiffMs()`), which comes every 26.5h.

```mermaid
flowchart TD
    Start["new frame from the render queue"] --> Resync{"scheduled resync PTS<br/>reached?"}
    Resync --> |yes|ResyncEvent["ResyncEvent -> BUFFERING"]
    Resync --> |no|Behind{"audioBehindVideoByMs<br/>> 20ms?"}
    Behind --> |yes|Dup["display the frame<br/>one period longer"]
    Behind --> |no|Ahead{"audioBehindVideoByMs<br/>< -20ms and the last<br/>frame wasn't dropped?"}
    Ahead --> |yes|Drop["drop the frame"]
    Ahead --> |no|Show["display the frame"]

    classDef action fill:#81c784,stroke:#388e3c,stroke-width:2px,color:#000000
    classDef correction fill:#ffb74d,stroke:#f57c00,stroke-width:2px,color:#000000
    classDef resync fill:#e57373,stroke:#d32f2f,stroke-width:2px,color:#000000

    class Show action
    class Dup,Drop correction
    class ResyncEvent resync
```

- A frame is dropped at most every second frame, otherwise the render queue would be drained at once.
- No frame is repeated or dropped, while the audio is paused or a resync is scheduled.
- The repeated and dropped frames are counted in the setup menu statistics ("Frames duped/dropped").

The clock drift between the broadcaster and the playback device is compensated in the audio (see below), so the video corrections are rare in a stable live stream.

### Resync

A jump of the PTS values (e.g. a new recording in the stream or a broken stream) can't be corrected by repeating or dropping single frames.

- **Audio:** If the input PTS jumps more than 5s (`AV_SYNC_BORDER_MS`), `cAudioStream::Enqueue()` schedules a resync at the new PTS (`ScheduleResyncAtPtsMsEvent`).
  When the video reaches this PTS, `FrameDropNecessary()` fires a `ResyncEvent` and the state machine buffers again (PLAY -> BUFFERING).
  A scheduled PTS, which is more than 5s away from the video PTS, is ignored (false positive).
- **Video:** If the PTS of a packet jumps more than 5s, `cVideoStream::SendPacket()` drains the decoder, so the frames before the jump are output first.

### Buffer Underrun

- **Video:** If the packet queue, the filter and the render queue are empty during playback, the display thread fires `BufferUnderrunEvent{VIDEO}`.
  This is skipped in trick speed, during a still picture, for video only playback and while the device is drained.
- **Audio:** If ALSA reports an underrun (`EPIPE`), the audio thread fires `BufferUnderrunEvent{AUDIO}` (not while the audio is paused or the device is drained).

Both lead to PLAY -> BUFFERING: the playback starts again in sync, when the buffers reached the threshold.

## Trick Speed and Still Picture

### Trick Speed

VDR mutes the audio before it changes to trick speed (see "Playmode Graph").
In fast forward/backward and slow backward, VDR sends only the I-frames, in slow forward it sends all frames.
VDR's speed value is a frame displaying count, which depends on the codec and the direction.
`cOutputDevice::TrickSpeed()` normalizes it to a factor (2.0 means twice as fast as normal, 0.5 half as fast):

| VDR speed | fast forward/backward | slow forward | slow backward |
|-----------|-----------------------|--------------|---------------|
| slowest   | 5                     | 1/6          | 1/3           |
| medium    | 10                    | 1/4          | 1/2           |
| fastest   | 15                    | 1/2          | 1             |

The display thread shows each frame for a number of display refreshes, which depends on the PTS distance to the previous frame (the I-frame distance), the refresh rate and the factor (`cVideoRender::GetFramePresentationCount()`):

```text
presentationCount = round(interFrameGap / refreshPeriod / factor), at least 1
```

Changes when entering TRICK_SPEED:

- The deinterlacer is deactivated, the filter thread only converts software decoded frames to NV12 (see "Frame Routing").
- Every DRM buffer is used only once and destroyed after its presentation (`cBufferStrategyUseOnce`).
- No A/V sync, no buffering threshold and no `BufferUnderrunEvent{VIDEO}`: the frames are shown as fast as demanded.
  A `TrickSpeedEvent` in BUFFERING changes to TRICK_SPEED immediately.
- The audio, which is older than the displayed frame, is dropped by the display thread.

In backward trick speed, the decoder would hold back the I-frames (it waits for the following frames to reorder them).
Therefore, the decoder is drained after each packet (`cVideoStream::CheckForcingFrameDecode()`), with interlaced H.264 after two packets.
After the drain, the decoder is flushed (or reopened with `QUIRK_CODEC_FLUSH_WORKAROUND`).

### Audio Only Trick Speed

There is no video, which advances the STC (`GetSTC()`) for VDR's progress display.
So the audio PTS is advanced instead:

- Fast forward/backward and slow backward: `PlayAudio()` doesn't decode the packets.
  It sets the STC to the PTS of each packet and sleeps for the PTS distance to the previous packet divided by the factor (`cAudioStream::AdvanceTrickSpeedPts()`).
- Slow forward: the audio thread drops 20ms of audio and sleeps for 20ms divided by the factor in each cycle.

### Still Picture

VDR calls `StillPicture()` with the data of one frame (e.g. when a mark is moved in the editing mode).
`cOutputDevice::HandleStillPicture()`:

- deactivates the deinterlacer (it would need the following frames),
- reassembles the PES packets and pushes the frame to the decoder,
- drains the decoder (`cVideoStream::Drain()`), so it outputs the frame at once,
- resets the input PTS of the video, so the still picture doesn't count as received video for the buffering,
- sets the renderer into still picture mode: no A/V sync and no `BufferUnderrunEvent{VIDEO}`.

The mediaplayer shows its pictures and the covers of the music files as still pictures.
A picture with music follows the previous one without a clear, so the audio only playback continues: the new codec (`SetVideoCodec()`) opens the decoder and starts the filter again, which rotates the picture.
A changed zoom (zoom level or zoom of a picture with its pan) is shown with a page flip of the displayed frame (`ZoomChanged()`), also when the playback is paused.

## GPU Rotation

Most display planes can't rotate by 90 degrees. `cGpuRotation` (gpurotation.cpp, only built with `USE_GLES`) rotates the hardware decoded frames of the main video with OpenGL/ES, when a rotation is set (`cOutputDevice::SetVideoRotation()`, e.g. by the mediaplayer for a video of a mobile phone):

- It sits between the decoder (or filter) and the renderer: the frame output of the main video stream calls `Process()`, which returns the given frame or a rotated one. The rest of the pipeline doesn't know about it.
- The first rotated frame sets up its own EGL display on the drm device (gbm) and a surfaceless context. The context is only current in `Process()`, because the decoder and the filter thread output frames.
- The frame is imported with `EGL_EXT_image_dma_buf_import` (with the modifier, if `EGL_EXT_image_dma_buf_import_modifiers` is supported) and drawn rotated into a linear XRGB8888 buffer (fitted into the display with square pixels, the plane scales it up). `glFinish()` waits for the GPU.
- The rotated frame is a DRM_PRIME frame of one of 10 output buffers. Each one keeps its DMA-BUF, so the renderer reuses its import. The renderer releases the frame like any other, then the buffer is free again. `Process()` waits at most 100 ms for a free buffer, because the state machine may halt the renderer, then the frame passes unrotated.
- A frame, which can't be rotated (a software frame, a format the GPU can't import, a video plane without XRGB8888), passes unchanged.
- `cGpuRotation` is deleted after the renderer, which releases the rotated frames.

## Broadcaster/Playback Device Clock Drift & Recovery

This plugin implements an active clock recovery mechanism to solve synchronization issues inherent in live streaming environments (e.g., DVB-S).
By using a PID controller to monitor buffer levels, the system compensates for hardware clock skew between the broadcast encoder and the playback device, preventing buffer underruns and overruns.

### The Challenge: Hardware Clock Drift

In any live stream, the sender's clock (broadcast encoder) and the receiver's clock (playback device) are never perfectly synchronized.
This discrepancy leads to two inevitable failure states:

- **Receiver is faster:** The device consumes audio samples faster than they are received. The buffer gradually drains, leading to an underrun.
- **Receiver is slower:** The device consumes samples too slowly. The buffer fills until it overflows.

Without active compensation, this drift is constant.
Calculations show that with a positive clock skew of 10ppm, a buffer of 330ms will underrun in approximately 9 hours.

This doesn't seem to be an issue when using audio passthrough.
Probably because the audio receiving device takes care of compensation.

### The Solution: PID-Controlled Resampling

To counteract drift, the plugin utilizes a **PID (Proportional-Integral-Derivative)** controller.
This controller continuously calculates the error between the current buffer fill level and the target level, dynamically adjusting the audio playback speed via resampling.

#### Mechanism

The adjustment involves imperceptibly adding or removing single audio samples.
For a typical 10ppm positive skew at 48kHz, roughly one sample is removed every 2 seconds.
While this prevents buffer underruns, it causes a drift in A/V sync, eventually necessitating a video frame drop/dupe to realign.

#### Control Loop Terms

- **Proportional (P):** Handles immediate corrections based on the current distance from the target buffer level.
- **Integral (I):** Handles long-term drift. It accumulates error over time to "learn" the steady-state clock skew (ppm difference).
- **Derivative (D):** Not currently used, but available for dampening if required.

### System Verification

The effectiveness of the PID controller was verified using **PlotJuggler**.

#### 1. Uncorrected State (Baseline)

Prior to implementation, the buffer exhibited a linear downward trend.
Eventually a buffer underrun occurred after 32,000s (~9h) and buffering started again leading to a short playback pause.

- **X-axis:** Time in seconds.
- **Upper Graph Y-axis:** Buffer fill level in ms.
- **Lower Graph Y-axis:** Compensation in ppm.

![Graph showing the buffer drain before the fix](clock-drift-before.png)

#### 2. Corrected State (PID Active)

With the PID controller active, the buffer locks onto the target level.

- **Stabilization Phase (0s - 1500s):** An initial dip occurs while the **Integral term (Orange Line)** accumulates data. Starting from 0, the controller takes time to learn the specific drift of the hardware.
- **Steady State (>1500s):** Once the Integral term stabilizes (in this example, at ~10ppm), the buffer level (Blue Line) recovers and tracks the target (Red Line) indefinitely, oscillating only slightly due to packet jitter.

![Graph showing the PID controller holding the buffer fill level constant after the fix](clock-drift-after.png)

Please note that the first graph's Y-axis range is more than 300ms and the range of the second is only 3ms.
This causes the second graph to look more jitterish, because it is more zoomed-in.

### Tuning & Visualization with PlotJuggler

The PID controller includes built-in telemetry to visualize internal state (P, I, D terms, input, and output) in real-time.
This is essential for tuning the PID parameters.

**To enable the tuning aid:**

1. **Enable Telemetry:** In `pidcontroller.h`, uncomment the macro `PID_CONTROLLER_TUNING_AID_ADDRESS`.
2. **Configure Target IP:** Set the value of the macro to the IP address of the machine running PlotJuggler. `cPidController::SendTuningAidData()` sends the data via UDP to this address.
3. **Setup PlotJuggler:**
    - Install [PlotJuggler](https://github.com/facontidavide/PlotJuggler).
    - Load the provided layout configuration file (located in the repo at `DEVELOPER/PidControllerPlotJugglerConfig.xml`). This will automatically configure the data series, graphs, and legends to match the screenshots above.
    - Start the UDP Server in PlotJuggler to begin receiving live data from the plugin.

## Logging and Debugging

### Log Categories

The plugin logs to syslog. `LOGERROR`, `LOGWARNING` and `LOGINFO` are always logged.
The debug logs are enabled with the setup value `LogLevel` (the values are listed in the README):

- `LOGDEBUG()` logs, if any category is enabled.
- `LOGDEBUG2(category, ...)` logs only, if its category is enabled, and adds the prefix of the category.

| Category | Value | Prefix | Content |
|----------|-------|--------|---------|
| `L_DEBUG` | 1 | | standard debug logs (`LOGDEBUG()`) |
| `L_AV_SYNC` | 2 | `[AV_Sync]` | buffering, playback start, dropped/repeated frames, channel switch trace |
| `L_SOUND` | 4 | `[Sound]` | audio setup, passthrough, clock drift compensation |
| `L_OSD` | 8 | `[Osd]` | osd |
| `L_DRM` | 16 | `[Drm]` | display modes, planes, DRM buffers |
| `L_CODEC` | 32 | `[Codec]` | decoder open/close/flush, H.264 stream start |
| `L_STILL` | 64 | `[Still]` | still picture |
| `L_TRICK` | 128 | `[Trick]` | trick speed |
| `L_MEDIA` | 256 | `[Media]` | media player |
| `L_OPENGL` | 512 | `[OpenGL]` | OpenGL osd |
| `L_OPENGL_TIME` | 1024 | `[OpenGL]` | OpenGL osd flush time |
| `L_OPENGL_TIME_ALL` | 2048 | `[OpenGL]` | OpenGL osd time of each command |
| `L_PACKET` | 4096 | `[Packet]` | every packet and frame through the decoder and the display (very verbose) |
| `L_GRAB` | 8192 | `[Grab]` | grabbing |
| `L_FFMPEG` | 16384 | `[FFMpeg]` | FFmpeg's own logs up to `LogFFmpegLevel` |
| `L_TS` | 32768 | `[TS]` | lost, damaged and scrambled video TS packets |

Every log line starts with the thread id, so the threads can be told apart (e.g. `[1234] [drmdevice][AV_Sync] ...`).

### Channel Switch Trace

With `L_AV_SYNC`, every step of a channel switch (or replay start) is logged with the time since the switch (lines starting with `TRACE:`).
The timelines in "Buffering - A/V-Sync" were made from these lines:

```text
TRACE: channel switch
TRACE: +  134ms SetPlayMode()
TRACE: +  422ms PlayVideo() first valid video data
TRACE: +  839ms PlayAudio() first valid audio data
TRACE: +  961ms PlayVideo() first decodeable video packet
TRACE: +  961ms decoder open (+  539ms after first data was received)
TRACE: +  971ms decoder opened (+  549ms after first data was received)
TRACE: +  974ms decoder first packet sent (+  552ms after first data was received)
TRACE: + 1348ms decoder first frame received (+  926ms after first data was received)
TRACE: + 1360ms first frame displayed (+  938ms after first data was received)
TRACE: + 2133ms firing BufferingThresholdReached - PTS: ..., buffer fill levels: ...
TRACE: + 2193ms playback start fired (+ 1771ms after first data was received)
```

(The values are an example; the lines are shortened. "first frame displayed" is only logged, if the first frame is shown before the playback start.)

The setup option "Show channel switch duration" shows the duration of each channel switch as a message.

### Statistics

The setup menu section "Statistics" and the statistics overlay show the current video and audio stream, the decoder, the deinterlacer, the display mode and the number of repeated and dropped frames.
The expert settings show the jitter of the received audio and video packets (current and maximum), which helps to choose the buffer size (`AdditionalBufferLengthMs`).

For the clock drift compensation, see "Tuning & Visualization with PlotJuggler".

## Misc

- The audio is initialized lazily (only when playback starts), because there is no sound device, yet, when HDMI is used as sound output, if the TV is off.
