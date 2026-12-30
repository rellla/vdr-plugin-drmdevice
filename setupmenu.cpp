// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file setupmenu.cpp
 * Plugin Setup Menu
 *
 * This file defines cDeviceSetupMenu which describes the
 * setup menu and sets the config paramaters.
 *
 * @copyright 2011, 2015 by Johns.  All Rights Reserved.
 * @copyright 2018 zille.  All Rights Reserved.
 * @copyright 2025 - 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#include <string>

#include <vdr/menuitems.h>

#include "audio.h"
#include "audiodecoder.h"
#include "config.h"
#include "device.h"
#include "logger.h"
#include "setupmenu.h"
#include "statistics.h"
#include "testpicture.h"

/**
 * Passthrough modes of the setup menu
 *
 * @ingroup menu
 */
enum PassthroughMode {
	PASSTHROUGH_OFF,       ///< decode all audio
	PASSTHROUGH_MANUAL,    ///< pass the selected codecs through
	PASSTHROUGH_AUTO       ///< pass the codecs through, which the sink reports in its ELD
};

/**
 * Create a seperator named item
 *
 * @param label       text inside separator
 *
 * @return            the item, which can't be selected
 *
 * @ingroup menu
 */
static inline cOsdItem *SeparatorName(const char *label)
{
	return new cOsdItem(cString::sprintf("%s:", label), osUnknown, false);
}

/**
 * Get the translated name of a section of the setup menu
 *
 * @param section   section (see cDeviceSetupMenu::Section)
 */
const char *cDeviceSetupMenu::SectionName(int section)
{
	switch (section) {
	case SECTION_GENERAL:     return tr("General");
	case SECTION_VIDEO:       return tr("Video");
	case SECTION_AUDIO:       return tr("Audio");
	case SECTION_MEDIAPLAYER: return tr("Mediaplayer");
	case SECTION_PIP:         return tr("Picture-in-picture");
	case SECTION_LOGGING:     return tr("Logging");
	case SECTION_STATISTICS:  return tr("Statistics");
	case SECTION_EXPERT:      return tr("Expert settings");
	default:                  return "";
	}
}

/**
 * Show the overview or a section of the setup menu
 *
 * @param section   section to show (SECTION_OVERVIEW: the list of the sections)
 */
void cDeviceSetupMenu::ShowSection(int section)
{
	int current = -1;	// the first selectable item of a section

	if (section == SECTION_OVERVIEW) {
		// select the section, which was just closed
		for (size_t i = 0; i < m_overviewSections.size(); i++) {
			if (m_overviewSections[i] == m_section)
				current = i;
		}
		SetTitle(m_title);
	} else {
		// the title of the page is set by VDR after the construction (SetPlugin())
		if (m_section == SECTION_OVERVIEW)
			m_title = Title();
		SetTitle(cString::sprintf("%s - %s", *m_title, SectionName(section)));
	}

	m_section = section;
	Create(current);
	SetHelp(section == SECTION_STATISTICS ? tr("Button$Reset") : nullptr);
}

/**
 * Add a statistics item, whose text is updated, while the menu is shown
 *
 * @param text      creates the current text of the item
 */
void cDeviceSetupMenu::AddLiveItem(std::function<cString(void)> text)
{
	cOsdItem *item = new cOsdItem(text(), osUnknown, false);
	Add(item);
	m_liveItems.push_back({ item, std::move(text) });
}

/**
 * Update the texts of the statistics items and redraw the menu, if one changed
 *
 * The whole menu is drawn again, because not every skin draws a single item,
 * which is changed with cOsdMenu::DisplayItem().
 */
void cDeviceSetupMenu::UpdateLiveItems(void)
{
	bool changed = false;

	for (auto &live : m_liveItems) {
		cString text = live.text();
		if (strcmp(text, live.item->Text())) {
			live.item->SetText(text);
			changed = true;
		}
	}

	if (changed)
		Display();
}

/**
 * Add the statistics of the played streams, the display and the audio output
 */
void cDeviceSetupMenu::AddStatistics(void)
{
	for (auto &text : StatisticsTexts(m_pDevice))
		AddLiveItem(text);

	// osd
#ifdef USE_GLES
	Add(new cOsdItem(cString::sprintf(tr("OSD: Using %s rendering"), m_pConfig->ConfigDisableOglOsd ? "software" : "hardware"), osUnknown, false));
#else
	Add(new cOsdItem(cString::sprintf(tr("OSD: Using software rendering")), osUnknown, false));
#endif
}

/**
 * Build setup menu
 *
 * @param current    index of the current item (KEEP_CURRENT: keep it)
 */
void cDeviceSetupMenu::Create(int current)
{
	if (current == KEEP_CURRENT)
		current = Current();	// get current menu item index
	Clear();            	// clear the menu
	m_liveItems.clear();

	//
	// Overview: OK opens the section under the cursor
	//
	SetHasHotkeys(m_section == SECTION_OVERVIEW);
	if (m_section == SECTION_OVERVIEW) {
		m_overviewSections.clear();
		for (int section = 0; section < SECTION_COUNT; section++) {
			if (section == SECTION_PIP && !m_pDevice->UsePip())
				continue;
			Add(new cOsdItem(hk(SectionName(section))));
			m_overviewSections.push_back(section);
		}
		// not a section: OK shows the test picture
		Add(new cOsdItem(hk(tr("Show test picture"))));
	}

	//
	// General
	//
	if (m_section == SECTION_GENERAL) {
		Add(new cMenuEditStraItem(tr("Main menu entry"), &m_cMainMenuEntry, 4, m_mainMenuEntries));
		Add(new cMenuEditIntItem(tr("Replay speed (%)"), &m_cReplaySpeed, cDeviceConfig::REPLAY_SPEED_MIN, cDeviceConfig::REPLAY_SPEED_MAX));
	}

	//
	// Video
	//
	if (m_section == SECTION_VIDEO) {
		Add(new cMenuEditStraItem(tr("Enable HDR"), &m_cVideoEnableHDR, 3, m_hdrModes));
		Add(new cMenuEditStraItem(tr("Display mode live TV"), &m_cVideoDisplayMode[DISPLAY_MODE_LIVE],
			m_displayModePtrs[DISPLAY_MODE_LIVE].size(), m_displayModePtrs[DISPLAY_MODE_LIVE].data()));
		Add(new cMenuEditStraItem(tr("Display mode replay"), &m_cVideoDisplayMode[DISPLAY_MODE_REPLAY],
			m_displayModePtrs[DISPLAY_MODE_REPLAY].size(), m_displayModePtrs[DISPLAY_MODE_REPLAY].data()));
		Add(new cMenuEditStraItem(tr("Display mode mediaplayer"), &m_cVideoDisplayMode[DISPLAY_MODE_MEDIAPLAYER],
			m_displayModePtrs[DISPLAY_MODE_MEDIAPLAYER].size(), m_displayModePtrs[DISPLAY_MODE_MEDIAPLAYER].data()));
		if (FollowsInterlacedVideo())
			Add(new cMenuEditBoolItem(tr(" Output 576i as 1080i"), &m_cVideoSdAs1080i));
		if (FollowsVideo())
			Add(new cMenuEditBoolItem(tr(" OSD follows the display mode"), &m_cVideoOsdFollowsDisplayMode));
		Add(new cMenuEditStraItem(tr("Enable fast channel switch"), &m_cVideoChannelSwitchMode, m_channelSwitchModePtrs.size(), m_channelSwitchModePtrs.data()));
		Add(new cMenuEditBoolItem(tr("Keep the last picture at a channel switch"), &m_cVideoKeepLastFrame));
		for (int i = 0; i < cDeviceConfig::ZOOM_LEVELS; i++)
			Add(new cMenuEditIntItem(cString::sprintf(tr("Zoom level %d (/1000)"), i + 1), &m_cZoomLevel[i], 0, cDeviceConfig::ZOOM_MAX, trVDR("off")));
	}

	//
	// Audio
	//
	if (m_section == SECTION_AUDIO) {
		Add(new cMenuEditBoolItem(tr("Volume control"), &m_cAudioSoftvol, tr("hardware"), tr("software")));
		Add(new cMenuEditBoolItem(tr("Enable stereo downmix"), &m_cAudioDownmix, trVDR("no"), trVDR("yes")));
		Add(new cMenuEditStraItem(tr("Passthrough"), &m_cAudioPassthroughMode, 3, m_passthroughModes));
		if (m_cAudioPassthroughMode == PASSTHROUGH_MANUAL) {
			Add(new cMenuEditBoolItem(tr(" AC-3 passthrough"), &m_cAudioPassthroughAC3, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" E-AC-3 passthrough"), &m_cAudioPassthroughEAC3, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" DTS passthrough"), &m_cAudioPassthroughDTS, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" DTS-HD passthrough"), &m_cAudioPassthroughDTSHD, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" TrueHD passthrough"), &m_cAudioPassthroughTrueHD, trVDR("no"), trVDR("yes")));
		}
		if (m_cAudioPassthroughMode != PASSTHROUGH_OFF) {
			Add(new cMenuEditBoolItem(tr(" Encode multichannel audio to AC-3"), &m_cAudioAc3Encode, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" Disable automatic AES"), &m_cAudioDisableAutoAES, trVDR("no"), trVDR("yes")));
		}
		Add(new cMenuEditIntItem(tr("Audio/Video delay (ms)"), &m_cAudioDelay, -1000, 1000));
		if (m_cAudioPassthroughMode != PASSTHROUGH_OFF)
			Add(new cMenuEditIntItem(tr(" Additional passthrough delay (ms)"), &m_cAudioPassthroughDelay, -1000, 1000));
		Add(new cMenuEditBoolItem(tr("Enable normalize volume"), &m_cAudioNormalize, trVDR("no"), trVDR("yes")));
		if (m_cAudioNormalize)
			Add(new cMenuEditIntItem(tr(" Max normalize factor (/1000)"), &m_cAudioMaxNormalize, 0, 10000));
		Add(new cMenuEditBoolItem(tr("Enable volume compression"), &m_cAudioCompression, trVDR("no"), trVDR("yes")));
		if (m_cAudioCompression)
			Add(new cMenuEditIntItem(tr(" Max compression factor (/1000)"), &m_cAudioMaxCompression, 0, 10000));
		Add(new cMenuEditIntItem(tr("Reduce stereo volume (/1000)"), &m_cAudioStereoDescent, 0, 1000));
		Add(new cMenuEditIntItem(tr("Dialogue boost (dB)"), &m_cAudioDialogBoost, 0, cDeviceConfig::DIALOG_BOOST_MAX_DB, trVDR("off")));
		Add(new cMenuEditBoolItem(tr("Enable audio equalizer"), &m_cAudioEq, trVDR("no"), trVDR("yes")));
		if (m_cAudioEq) {
			Add(new cMenuEditIntItem(tr(" 60 Hz band gain"),   &m_cAudioEqBand[0], -15, 1));
			Add(new cMenuEditIntItem(tr(" 72 Hz band gain"),   &m_cAudioEqBand[1], -15, 1));
			Add(new cMenuEditIntItem(tr(" 107 Hz band gain"),   &m_cAudioEqBand[2], -15, 1));
			Add(new cMenuEditIntItem(tr(" 150 Hz band gain"),   &m_cAudioEqBand[3], -15, 1));
			Add(new cMenuEditIntItem(tr(" 220 Hz band gain"),   &m_cAudioEqBand[4], -15, 1));
			Add(new cMenuEditIntItem(tr(" 310 Hz band gain"),   &m_cAudioEqBand[5], -15, 1));
			Add(new cMenuEditIntItem(tr(" 430 Hz band gain"),   &m_cAudioEqBand[6], -15, 1));
			Add(new cMenuEditIntItem(tr(" 620 Hz band gain"),   &m_cAudioEqBand[7], -15, 1));
			Add(new cMenuEditIntItem(tr(" 860 Hz band gain"),   &m_cAudioEqBand[8], -15, 1));
			Add(new cMenuEditIntItem(tr(" 1200 Hz band gain"),  &m_cAudioEqBand[9], -15, 1));
			Add(new cMenuEditIntItem(tr(" 1700 Hz band gain"),  &m_cAudioEqBand[10], -15, 1));
			Add(new cMenuEditIntItem(tr(" 2500 Hz band gain"),  &m_cAudioEqBand[11], -15, 1));
			Add(new cMenuEditIntItem(tr(" 3500 Hz band gain"),  &m_cAudioEqBand[12], -15, 1));
			Add(new cMenuEditIntItem(tr(" 4800 Hz band gain"),  &m_cAudioEqBand[13], -15, 1));
			Add(new cMenuEditIntItem(tr(" 7000 Hz band gain"),  &m_cAudioEqBand[14], -15, 1));
			Add(new cMenuEditIntItem(tr(" 9500 Hz band gain"),  &m_cAudioEqBand[15], -15, 1));
			Add(new cMenuEditIntItem(tr(" 13500 Hz band gain"), &m_cAudioEqBand[16], -15, 1));
			Add(new cMenuEditIntItem(tr(" 17200 Hz band gain"), &m_cAudioEqBand[17], -15, 1));
		}
	}

	//
	// Mediaplayer
	//
	if (m_section == SECTION_MEDIAPLAYER) {
		Add(new cMenuEditIntItem(tr("Slideshow: time of a picture (s)"), &m_cMediaplayerSlideshowSeconds, 1, cDeviceConfig::SLIDESHOW_MAX_SECONDS));
		Add(new cMenuEditBoolItem(tr("Sort the files"), &m_cMediaplayerSortByDate, tr("by name"), tr("by date")));
		Add(new cMenuEditBoolItem(tr("Random play"), &m_cMediaplayerRandom, trVDR("no"), trVDR("yes")));
		Add(new cMenuEditStraItem(tr("Repeat"), &m_cMediaplayerRepeat, 3, m_repeatModes));
		if (m_pDevice->CanRotateVideo())
			Add(new cMenuEditBoolItem(tr("Turn the videos upright"), &m_cMediaplayerRotateVideos, trVDR("no"), trVDR("yes")));
		Add(new cMenuEditBoolItem(tr("Animated thumbnails"), &m_cMediaplayerAnimatedThumbnails, trVDR("no"), trVDR("yes")));
	}

	//
	// PiP
	//
	if (m_section == SECTION_PIP && m_pDevice->UsePip()) {
		Add(new cMenuEditIntItem(tr("Video scaling factor (%)"), &m_cPipScalePercent, 10, 100));
		Add(new cMenuEditIntItem(tr("Video left (%)"), &m_cPipLeftPercent, 0, 100));
		Add(new cMenuEditIntItem(tr("Video top (%)"), &m_cPipTopPercent, 0, 100));
		Add(new cMenuEditBoolItem(tr("Use alternative position as default"), &m_cPipUseAlt, trVDR("no"), trVDR("yes")));
		Add(new cMenuEditIntItem(tr("Alternative video scaling factor (%)"), &m_cPipAltScalePercent, 10, 100));
		Add(new cMenuEditIntItem(tr("Alternative video left (%)"), &m_cPipAltLeftPercent, 0, 100));
		Add(new cMenuEditIntItem(tr("Alternative video top (%)"), &m_cPipAltTopPercent, 0, 100));
		Add(new cMenuEditStraItem(tr("Window at a channel switch"), &m_cPipChannelSwitchMode, 3, m_pipChannelSwitchModes));
	}

	//
	// Logging
	//
	if (m_section == SECTION_LOGGING) {
		Add(new cMenuEditBoolItem(tr("Enable logging"), &m_cLogDefault, trVDR("off"), trVDR("on")));
		if (m_cLogDefault) {
			Add(new cMenuEditBoolItem(tr(" Standard debug logs"), &m_cLogDebug_, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" DRM debug logs"), &m_cLogDRM, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" Codec debug logs"), &m_cLogCodec, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" AV Sync debug logs"), &m_cLogAVSync, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" Sound debug logs"), &m_cLogSound, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" FFmpeg debug logs"), &m_cLogFFmpeg, trVDR("no"), trVDR("yes")));
			if (m_cLogFFmpeg)
				Add(new cMenuEditStraItem(tr("  FFmpeg log level"), &m_cLogFFmpegLevel, FFMPEG_LOG_LEVELS, m_ffmpegLogLevels));
			Add(new cMenuEditBoolItem(tr(" Packet tracking logs"), &m_cLogPacket, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" TS error logs"), &m_cLogTs, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" OSD debug logs"), &m_cLogOSD, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" Grabbing debug logs"), &m_cLogGrab, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" Stillpicture debug logs"), &m_cLogStill, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" Trickspeed debug logs"), &m_cLogTrick, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" Mediaplayer debug logs"), &m_cLogMedia, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" OpenGL OSD debug logs"), &m_cLogGL, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" OpenGL OSD time measurement"), &m_cLogGLTime, trVDR("no"), trVDR("yes")));
			Add(new cMenuEditBoolItem(tr(" OpenGL OSD time measurement (extensive)"), &m_cLogGLTimeAll, trVDR("no"), trVDR("yes")));
		}
	}

	//
	// Statistics
	//
	if (m_section == SECTION_STATISTICS)
		AddStatistics();

	//
	// Expert settings
	//
	if (m_section == SECTION_EXPERT) {
		Add(SeparatorName(tr("Audio settings")));
		Add(new cMenuEditIntItem(tr("Adjust a/v buffer size (ms)"), &m_cAdditionalBufferLengthMs, - (m_pDevice->GetMinBufferFillLevelThresholdMs() - 100), 1000));

		AddLiveItem([this]() {
			return cString::sprintf(tr("  Current a/v buffer size: %dms"), m_pDevice->GetMinBufferFillLevelThresholdMs() + m_cAdditionalBufferLengthMs);
		});
		AddLiveItem([this]() {
			return cString::sprintf(tr("  Audio jitter: %dms, max: %dms"), m_pConfig->StatMaxShortTermAudioJitterMs.load(), m_pConfig->StatMaxLongTermAudioJitterMs.load());
		});
		AddLiveItem([this]() {
			return cString::sprintf(tr("  Video jitter: %dms, max: %dms"), m_pConfig->StatMaxShortTermVideoJitterMs.load(), m_pConfig->StatMaxLongTermVideoJitterMs.load());
		});

		Add(SeparatorName(tr("Video settings")));
		Add(new cMenuEditBoolItem(tr("Disable deinterlacer"), &m_cDisableDeint, trVDR("no"), trVDR("yes")));
		Add(new cMenuEditBoolItem(tr("Swap the field order (interlaced)"), &m_cSwapFieldOrder, trVDR("no"), trVDR("yes")));
		Add(new cMenuEditStraItem(tr("Drop damaged video until key frame"), &m_cDropDamagedVideo, 3, m_dropDamagedVideoModes));
		Add(new cMenuEditBoolItem(tr("Enable SW decoder fallback"), &m_cDecoderFallbackToSw, trVDR("no"), trVDR("yes")));
		if (m_cDecoderFallbackToSw) {
			Add(new cOsdItem(cString::sprintf(tr(" (minimum: %d)"), m_pConfig->GetDecoderNeedsMaxPackets() + 1), osUnknown, false));
			Add(new cMenuEditIntItem(tr(" fallback after num packets"), &m_cDecoderFallbackToSwNumPkts, 22));
		}
		Add(new cMenuEditBoolItem(tr("Restart a stalled HW decoder"), &m_cDecoderWatchdog, trVDR("no"), trVDR("yes")));
		Add(new cMenuEditIntItem(tr("H.264: Parse stream until num I-Frames"), &m_cParseH264StreamStart, 0, 20));
		Add(new cMenuEditIntItem(tr("H.264: Drop invalid P-Frames until num I-Frames"), &m_cDropInvalidH264PFrames, 0, 20));
#ifdef USE_GLES
		Add(SeparatorName(tr("OSD settings")));
		if (!m_pConfig->ConfigDisableOglOsd) {
			Add(new cMenuEditIntItem(tr("GPU mem used for image caching (MB)"), &m_cMaxSizeGPUImageCache, 0, cDeviceConfig::GPU_IMAGE_CACHE_MAX_MB));
		}
#endif
		Add(SeparatorName(tr("Misc settings")));
		Add(new cMenuEditBoolItem(tr("Show channel switch duration"), &m_cShowChannelSwitchDurationMessage, trVDR("no"), trVDR("yes")));
	}

	SetCurrent(Get(current));	// restore selected menu entry
	Display();               	// display build menu
}

/**
 * Process key for setup menu.
 *
 * The overview lists the sections, OK opens the section under the cursor. OK
 * on the last item closes the menu and shows the test picture.
 * In a section, OK stores the settings and Back discards the changes, both
 * return to the overview. Back in the overview closes the setup menu.
 *
 * @param key          pressed key
 *
 * @return             the state of the menu
 */
eOSState cDeviceSetupMenu::ProcessKey(eKeys key)
{
	int old_cAudioPassthroughMode = m_cAudioPassthroughMode;
	int old_cAudioNormalize = m_cAudioNormalize;
	int old_cAudioCompression = m_cAudioCompression;
	int old_cAudioEq = m_cAudioEq;
	int old_cLogDefault = m_cLogDefault;
	int old_cLogFFmpeg = m_cLogFFmpeg;
	int old_cDecoderFallbackToSw = m_cDecoderFallbackToSw;
	bool oldFollowsInterlacedVideo = FollowsInterlacedVideo();
	bool oldFollowsVideo = FollowsVideo();

	if (m_section == SECTION_OVERVIEW) {
		// cMenuSetupPage would store the settings and close the menu with OK
		if (key == kOk) {
			int current = Current();
			if (current >= 0 && current < (int)m_overviewSections.size())
				ShowSection(m_overviewSections[current]);
			else if (current == (int)m_overviewSections.size())
				return ShowTestPicture();
			return osContinue;
		}
		return cMenuSetupPage::ProcessKey(key);
	}

	// let an edited item handle the key first (e.g. OK in a string item)
	eOSState state = cOsdMenu::ProcessKey(key);

	// the counters of the TS packets count since the start of VDR
	if (state == osUnknown && key == kRed && m_section == SECTION_STATISTICS) {
		m_pDevice->ResetTsVideoCheckCounters();
		return osContinue;
	}

	if (state == osUnknown && key == kOk) {
		if (m_section != SECTION_STATISTICS)	// nothing to store
			Store();
		ShowSection(SECTION_OVERVIEW);
		return osContinue;
	}
	if (state == osBack) {
		// discard the changes of the section
		LoadValues();
		ShowSection(SECTION_OVERVIEW);
		return osContinue;
	}

	// update the statistics, while the menu is shown
	if (key == kNone && !HasSubMenu() && !m_liveItems.empty() && m_liveUpdateTimer.TimedOut()) {
		UpdateLiveItems();
		m_liveUpdateTimer.Set(LIVE_UPDATE_INTERVAL_MS);
	}

	if (key != kNone) {
		// update menu only, if something on the structure has changed
		// this is needed because VDR menus are evil slow
		if (old_cAudioPassthroughMode    != m_cAudioPassthroughMode ||
		    old_cAudioNormalize          != m_cAudioNormalize ||
		    old_cAudioCompression        != m_cAudioCompression ||
		    old_cAudioEq                 != m_cAudioEq ||
		    old_cLogDefault              != m_cLogDefault ||
		    old_cLogFFmpeg               != m_cLogFFmpeg ||
		    old_cDecoderFallbackToSw     != m_cDecoderFallbackToSw ||
		    oldFollowsInterlacedVideo    != FollowsInterlacedVideo() ||
		    oldFollowsVideo              != FollowsVideo()) {

			Create();	// update menu
		}
	}

	return state;
}

/**
 * Check, if a display mode of the menu follows interlaced video
 *
 * @return true, if a playback follows interlaced video (then 576i can be output as 1080i)
 */
bool cDeviceSetupMenu::FollowsInterlacedVideo(void)
{
	for (int mode : m_cVideoDisplayMode) {
		if (mode == CONFIG_DISPLAY_MODE_FOLLOW_VIDEO_INTERLACED || mode == CONFIG_DISPLAY_MODE_INTERLACED_ONLY)
			return true;
	}

	return false;
}

/**
 * Check, if a display mode of the menu follows the video
 *
 * @return true, if a playback follows the video (then the osd can follow the display mode)
 */
bool cDeviceSetupMenu::FollowsVideo(void)
{
	for (int mode : m_cVideoDisplayMode) {
		if (mode >= CONFIG_DISPLAY_MODE_FOLLOW_VIDEO && mode <= CONFIG_DISPLAY_MODE_INTERLACED_ONLY)
			return true;
	}

	return false;
}

/**
 * Close the setup menu and show the test picture
 *
 * The test picture is shown by a player (like a replay), VDR switches to the
 * live view again, when it is closed (Back, OK or Stop).
 *
 * @return osEnd
 */
eOSState cDeviceSetupMenu::ShowTestPicture(void)
{
	cControl::Launch(new cTestPictureControl());
	return osEnd;
}

/**
 * Init the setup menu and build the overview
 *
 * @param device    the device
 */
cDeviceSetupMenu::cDeviceSetupMenu(cOutputDevice *device)
	: m_pDevice(device),
	  m_pConfig(m_pDevice->Config())
{
	BuildDisplayModeList();
	BuildChannelSwitchModeList();

	m_passthroughModes[PASSTHROUGH_OFF] = trVDR("off");
	m_passthroughModes[PASSTHROUGH_MANUAL] = tr("manual");
	m_passthroughModes[PASSTHROUGH_AUTO] = tr("automatic");

	m_hdrModes[HDR_OFF] = trVDR("no");
	m_hdrModes[HDR_ON] = trVDR("yes");
	m_hdrModes[HDR_AUTO] = tr("automatic");
	m_mainMenuEntries[MAIN_MENU_BOTH] = tr("mediaplayer and functions");
	m_mainMenuEntries[MAIN_MENU_MEDIAPLAYER] = tr("mediaplayer");
	m_mainMenuEntries[MAIN_MENU_FUNCTIONS] = tr("functions");
	m_mainMenuEntries[MAIN_MENU_HIDDEN] = tr("hidden");
	m_repeatModes[0] = trVDR("no");
	m_repeatModes[1] = tr("playlist");
	m_repeatModes[2] = tr("file");
	m_dropDamagedVideoModes[DROP_DAMAGED_VIDEO_OFF] = trVDR("no");
	m_dropDamagedVideoModes[DROP_DAMAGED_VIDEO_ON] = trVDR("yes");
	m_dropDamagedVideoModes[DROP_DAMAGED_VIDEO_AUTO] = tr("automatic");
	m_pipChannelSwitchModes[PIP_SWITCH_CLOSE] = tr("closed");
	m_pipChannelSwitchModes[PIP_SWITCH_BLACK] = tr("black");
	m_pipChannelSwitchModes[PIP_SWITCH_LAST_FRAME] = tr("last picture");

	LoadValues();
	Create();
}

/**
 * Copy the setup values of the config into the menu
 *
 * Also used to discard the changes of a section.
 */
void cDeviceSetupMenu::LoadValues(void)
{
	//
	// General
	//
	m_cMainMenuEntry = m_pConfig->ConfigMainMenuEntry;
	m_cReplaySpeed = m_pConfig->ConfigReplaySpeed;

	//
	// Video
	//
	m_cVideoEnableHDR          = m_pConfig->ConfigVideoEnableHDR;
	for (int i = 0; i < DISPLAY_MODE_PLAYBACKS; i++)
		m_cVideoDisplayMode[i] = m_pConfig->ConfigVideoDisplayMode[i];
	m_cVideoSdAs1080i          = m_pConfig->ConfigVideoSdAs1080i;
	m_cVideoOsdFollowsDisplayMode = m_pConfig->ConfigVideoOsdFollowsDisplayMode;
	m_cVideoChannelSwitchMode  = m_pConfig->ConfigVideoChannelSwitchMode;
	m_cVideoKeepLastFrame      = m_pConfig->ConfigVideoKeepLastFrame;
	for (int i = 0; i < cDeviceConfig::ZOOM_LEVELS; i++)
		m_cZoomLevel[i] = m_pConfig->ConfigZoomLevel[i];

	//
	// Audio
	//
	m_cAudioSoftvol            = m_pConfig->ConfigAudioSoftvol;
	m_cAudioDownmix            = m_pConfig->ConfigAudioDownmix;
	m_cAudioPassthroughMode    = !m_pConfig->ConfigAudioPassthroughState ? PASSTHROUGH_OFF :
	                             m_pConfig->ConfigAudioPassthroughAuto ? PASSTHROUGH_AUTO : PASSTHROUGH_MANUAL;
	m_cAudioPassthroughAC3     = m_pConfig->ConfigAudioPassthroughMask & CODEC_AC3;
	m_cAudioPassthroughEAC3    = m_pConfig->ConfigAudioPassthroughMask & CODEC_EAC3;
	m_cAudioPassthroughDTS     = m_pConfig->ConfigAudioPassthroughMask & CODEC_DTS;
	m_cAudioPassthroughTrueHD  = m_pConfig->ConfigAudioPassthroughMask & CODEC_TRUEHD;
	m_cAudioPassthroughDTSHD   = m_pConfig->ConfigAudioPassthroughMask & CODEC_DTSHD;
	m_cAudioDisableAutoAES     = m_pConfig->ConfigAudioDisableAutoAES;
	m_cAudioDelay              = m_pConfig->ConfigVideoAudioDelayMs;
	m_cAudioPassthroughDelay   = m_pConfig->ConfigPassthroughDelayMs;
	m_cAudioAc3Encode          = m_pConfig->ConfigAudioAc3Encode;
	m_cAudioNormalize          = m_pConfig->ConfigAudioNormalize;
	m_cAudioMaxNormalize       = m_pConfig->ConfigAudioMaxNormalize;
	m_cAudioCompression        = m_pConfig->ConfigAudioCompression;
	m_cAudioMaxCompression     = m_pConfig->ConfigAudioMaxCompression;
	m_cAudioStereoDescent      = m_pConfig->ConfigAudioStereoDescent;
	m_cAudioDialogBoost        = m_pConfig->ConfigAudioDialogBoost;

	//
	// Audio equalizer
	//
	m_cAudioEq = m_pConfig->ConfigAudioEq;
	for (int i = 0; i < 18; i++) {
		m_cAudioEqBand[i] = m_pConfig->ConfigAudioEqBand[i];
	}

	//
	// Mediaplayer
	//
	m_cMediaplayerSlideshowSeconds = m_pConfig->ConfigMediaplayerSlideshowSeconds;
	m_cMediaplayerSortByDate = m_pConfig->ConfigMediaplayerSortByDate;
	m_cMediaplayerRandom = m_pConfig->ConfigMediaplayerRandom;
	m_cMediaplayerRepeat = m_pConfig->ConfigMediaplayerRepeat;
	m_cMediaplayerRotateVideos = m_pConfig->ConfigMediaplayerRotateVideos;
	m_cMediaplayerAnimatedThumbnails = m_pConfig->ConfigMediaplayerAnimatedThumbnails;

	//
	// Picture-in-picture
	//
	m_cPipScalePercent = m_pConfig->ConfigPipScalePercent;
	m_cPipLeftPercent = m_pConfig->ConfigPipLeftPercent;
	m_cPipTopPercent = m_pConfig->ConfigPipTopPercent;
	m_cPipUseAlt = m_pConfig->ConfigPipUseAlt;
	m_cPipAltScalePercent = m_pConfig->ConfigPipAltScalePercent;
	m_cPipAltLeftPercent = m_pConfig->ConfigPipAltLeftPercent;
	m_cPipAltTopPercent = m_pConfig->ConfigPipAltTopPercent;
	m_cPipChannelSwitchMode = m_pConfig->ConfigPipChannelSwitchMode;

	//
	// Logging
	//
	m_cLogDefault   = m_pConfig->ConfigLogState;
	m_cLogDebug_    = m_pConfig->ConfigLogLevels & L_DEBUG;
	m_cLogDRM       = m_pConfig->ConfigLogLevels & L_DRM;
	m_cLogCodec     = m_pConfig->ConfigLogLevels & L_CODEC;
	m_cLogAVSync    = m_pConfig->ConfigLogLevels & L_AV_SYNC;
	m_cLogSound     = m_pConfig->ConfigLogLevels & L_SOUND;
	m_cLogFFmpeg    = m_pConfig->ConfigLogLevels & L_FFMPEG;
	m_cLogFFmpegLevel = m_pConfig->ConfigLogFFmpegLevel;
	m_cLogPacket    = m_pConfig->ConfigLogLevels & L_PACKET;
	m_cLogTs        = m_pConfig->ConfigLogLevels & L_TS;
	m_cLogOSD       = m_pConfig->ConfigLogLevels & L_OSD;
	m_cLogGrab      = m_pConfig->ConfigLogLevels & L_GRAB;
	m_cLogStill     = m_pConfig->ConfigLogLevels & L_STILL;
	m_cLogTrick     = m_pConfig->ConfigLogLevels & L_TRICK;
	m_cLogMedia     = m_pConfig->ConfigLogLevels & L_MEDIA;
	m_cLogGL        = m_pConfig->ConfigLogLevels & L_OPENGL;
	m_cLogGLTime    = m_pConfig->ConfigLogLevels & L_OPENGL_TIME;
	m_cLogGLTimeAll = m_pConfig->ConfigLogLevels & L_OPENGL_TIME_ALL;

	//
	// Expert settings
	//
	m_cAdditionalBufferLengthMs= m_pConfig->ConfigAdditionalBufferLengthMs;
	m_cDisableDeint = m_pConfig->ConfigDisableDeint;
	m_cSwapFieldOrder = m_pConfig->ConfigSwapFieldOrder;
	m_cDropDamagedVideo = m_pConfig->ConfigDropDamagedVideo;
	m_cDecoderFallbackToSw = m_pConfig->ConfigDecoderFallbackToSw;
	m_cDecoderFallbackToSwNumPkts = m_pConfig->ConfigDecoderFallbackToSwNumPkts;
	m_cDecoderWatchdog = m_pConfig->ConfigDecoderWatchdog;
	m_cParseH264StreamStart = m_pConfig->ConfigParseH264StreamStart;
	m_cDropInvalidH264PFrames = m_pConfig->ConfigDropInvalidH264PFrames;
#ifdef USE_GLES
	m_cMaxSizeGPUImageCache = m_pConfig->ConfigMaxSizeGPUImageCache;
#endif
	m_cShowChannelSwitchDurationMessage = m_pConfig->ConfigShowChannelSwitchDurationMessage;
}

/**
 * Build the texts of the display modes of each playback
 *
 * The order is the one of the setup values: default, match video, match video
 * (interlaced), match only interlaced video and the modes of the display. The automatic modes of the current
 * playback show the current mode.
 */
void cDeviceSetupMenu::BuildDisplayModeList(void)
{
	for (int playback = 0; playback < DISPLAY_MODE_PLAYBACKS; playback++) {
		std::vector<std::string> &displayMode = m_displayMode[playback];
		int mode = playback == m_pConfig->DisplayModePlayback ? m_pConfig->ConfigVideoDisplayMode[playback] : -1;

		displayMode.clear();

		// CONFIG_DISPLAY_MODE_DEFAULT = 0
		displayMode.push_back(*cString::sprintf(tr("default %dx%d@%.2f%s"),
			m_pConfig->AutoDetectedDrmMode.width,
			m_pConfig->AutoDetectedDrmMode.height,
			m_pConfig->AutoDetectedDrmMode.refreshRateHz,
			m_pConfig->AutoDetectedDrmMode.interlaced ? "i" : ""));

		// CONFIG_DISPLAY_MODE_FOLLOW_VIDEO = 1
		if (mode == CONFIG_DISPLAY_MODE_FOLLOW_VIDEO)
			displayMode.push_back(*cString::sprintf(tr("match video %dx%d@%.2f%s"),
				m_pConfig->CurrentDrmMode.width,
				m_pConfig->CurrentDrmMode.height,
				m_pConfig->CurrentDrmMode.refreshRateHz,
				m_pConfig->CurrentDrmMode.interlaced ? "i" : ""));
		else
			displayMode.push_back(tr("match video"));

		// CONFIG_DISPLAY_MODE_FOLLOW_VIDEO_INTERLACED = 2
		if (mode == CONFIG_DISPLAY_MODE_FOLLOW_VIDEO_INTERLACED)
			displayMode.push_back(*cString::sprintf(tr("match video (interlaced) %dx%d@%.2f%s"),
				m_pConfig->CurrentDrmMode.width,
				m_pConfig->CurrentDrmMode.height,
				m_pConfig->CurrentDrmMode.refreshRateHz,
				m_pConfig->CurrentDrmMode.interlaced ? "i" : ""));
		else
			displayMode.push_back(tr("match video (interlaced)"));

		// CONFIG_DISPLAY_MODE_INTERLACED_ONLY = 3
		if (mode == CONFIG_DISPLAY_MODE_INTERLACED_ONLY)
			displayMode.push_back(*cString::sprintf(tr("match only interlaced video %dx%d@%.2f%s"),
				m_pConfig->CurrentDrmMode.width,
				m_pConfig->CurrentDrmMode.height,
				m_pConfig->CurrentDrmMode.refreshRateHz,
				m_pConfig->CurrentDrmMode.interlaced ? "i" : ""));
		else
			displayMode.push_back(tr("match only interlaced video"));

		// CONFIG_DISPLAY_MODE_MANUAL = 4
		for (const sDrmMode &drmMode : m_pConfig->CollectedDrmModes)
			displayMode.push_back(*cString::sprintf("%dx%d@%.2f%s",
				drmMode.width, drmMode.height, drmMode.refreshRateHz, drmMode.interlaced ? "i" : ""));

		m_displayModePtrs[playback].clear();
		for (auto &text : displayMode)
			m_displayModePtrs[playback].push_back(text.c_str());
	}
}

/** Build the texts of the modes of the fast channel switch */
void cDeviceSetupMenu::BuildChannelSwitchModeList(void)
{
	m_channelSwitchMode.clear();

	m_channelSwitchMode.push_back(trVDR("off"));
	m_channelSwitchMode.push_back(tr("video"));
	m_channelSwitchMode.push_back(tr("video and audio"));

	for (auto &s : m_channelSwitchMode)
		m_channelSwitchModePtrs.push_back(s.c_str());
}

/**
 * Store a setup value, if it changed
 *
 * @param name      name of the setup value
 * @param config    the value in the config, it gets the new value
 * @param value     the new value
 *
 * @return          true, if the value changed
 */
bool cDeviceSetupMenu::StoreChanged(const char *name, int &config, int value)
{
	if (config == value)
		return false;

	SetupStore(name, config = value);
	return true;
}

/**
 * Store a setup flag, if it changed
 *
 * @param name      name of the setup value
 * @param config    the flag in the config, it gets the new value
 * @param value     the new value (0: false)
 *
 * @return          true, if the flag changed
 */
bool cDeviceSetupMenu::StoreChanged(const char *name, bool &config, int value)
{
	if (config == (value != 0))
		return false;

	config = value != 0;
	SetupStore(name, config);
	return true;
}

/**
 * Store settings
 *
 * Only the changed values are stored and applied.
 */
void cDeviceSetupMenu::Store(void)
{
	//
	// General
	//
	if (StoreChanged("MainMenuEntry", m_pConfig->ConfigMainMenuEntry, m_cMainMenuEntry))
		SetupStore("HideMainMenuEntry");  // remove the former setting
	if (StoreChanged("ReplaySpeed", m_pConfig->ConfigReplaySpeed, m_cReplaySpeed))
		m_pDevice->SetReplaySpeed(m_pConfig->ConfigReplaySpeed);

	//
	// Video
	//
	bool hdrChanged = StoreChanged("VideoEnableHDR", m_pConfig->ConfigVideoEnableHDR, m_cVideoEnableHDR);
	static const char *displayModeNames[DISPLAY_MODE_PLAYBACKS] = { "VideoDisplayModeLive", "VideoDisplayModeReplay", "VideoDisplayModeMediaplayer" };
	bool displayModeChanged = false;
	bool displayModeStored = false;
	bool displayModeManual = false;
	for (int i = 0; i < DISPLAY_MODE_PLAYBACKS; i++) {
		// a manual mode isn't stored
		displayModeManual |= m_cVideoDisplayMode[i] >= CONFIG_DISPLAY_MODE_MANUAL;
		if (m_pConfig->ConfigVideoDisplayMode[i] == m_cVideoDisplayMode[i])
			continue;

		m_pConfig->ConfigVideoDisplayMode[i] = m_cVideoDisplayMode[i];
		displayModeStored |= m_cVideoDisplayMode[i] < CONFIG_DISPLAY_MODE_MANUAL;
		// only the mode of the current playback is changed now
		displayModeChanged |= i == m_pConfig->DisplayModePlayback;
	}
	// The former VideoDisplayMode sets all playbacks, so all of them are stored, before it is removed.
	if (displayModeStored) {
		for (int i = 0; i < DISPLAY_MODE_PLAYBACKS; i++) {
			if (m_cVideoDisplayMode[i] < CONFIG_DISPLAY_MODE_MANUAL)
				SetupStore(displayModeNames[i], m_cVideoDisplayMode[i]);
		}
		if (!displayModeManual)
			SetupStore("VideoDisplayMode");
	}
	StoreChanged("VideoSdAs1080i", m_pConfig->ConfigVideoSdAs1080i, m_cVideoSdAs1080i);
	StoreChanged("VideoOsdFollowsDisplayMode", m_pConfig->ConfigVideoOsdFollowsDisplayMode, m_cVideoOsdFollowsDisplayMode);
	if (StoreChanged("VideoChannelSwitchMode", m_pConfig->ConfigVideoChannelSwitchMode, m_cVideoChannelSwitchMode))
		m_pDevice->SetChannelSwitchMode(static_cast<ChannelSwitchMode>(m_pConfig->ConfigVideoChannelSwitchMode));
	StoreChanged("VideoKeepLastFrame", m_pConfig->ConfigVideoKeepLastFrame, m_cVideoKeepLastFrame);
	bool zoomChanged = false;
	for (int i = 0; i < cDeviceConfig::ZOOM_LEVELS; i++)
		zoomChanged |= StoreChanged(cString::sprintf("ZoomLevel%d", i + 1), m_pConfig->ConfigZoomLevel[i], m_cZoomLevel[i]);
	// a disabled zoom level can't stay active
	if (zoomChanged && m_pDevice->GetZoomLevel() && !m_pDevice->GetZoom())
		m_pDevice->SetZoomLevel(0);

	//
	// Audio
	//
	bool softvolChanged = StoreChanged("AudioSoftvol", m_pConfig->ConfigAudioSoftvol, m_cAudioSoftvol);
	// a changed downmix resets the audio, so it is applied at once
	bool downmixChanged = StoreChanged("AudioDownmix", m_pConfig->ConfigAudioDownmix, m_cAudioDownmix);
	if (downmixChanged)
		m_pDevice->ResetChannelId();

	int passthroughMask = (m_cAudioPassthroughAC3 ? CODEC_AC3 : 0)
	                    | (m_cAudioPassthroughEAC3 ? CODEC_EAC3 : 0)
	                    | (m_cAudioPassthroughDTS ? CODEC_DTS : 0)
	                    | (m_cAudioPassthroughTrueHD ? CODEC_TRUEHD : 0)
	                    | (m_cAudioPassthroughDTSHD ? CODEC_DTSHD : 0);
	bool passthroughState = m_cAudioPassthroughMode != PASSTHROUGH_OFF;
	// switching the passthrough off keeps the automatic mode for the passthrough toggle
	bool passthroughAuto = passthroughState ? m_cAudioPassthroughMode == PASSTHROUGH_AUTO : m_pConfig->ConfigAudioPassthroughAuto;
	if (m_pConfig->ConfigAudioPassthroughMask != passthroughMask ||
	    m_pConfig->ConfigAudioPassthroughState != passthroughState ||
	    m_pConfig->ConfigAudioPassthroughAuto != passthroughAuto) {
		m_pConfig->ConfigAudioPassthroughMask = passthroughMask;
		m_pConfig->ConfigAudioPassthroughState = passthroughState;
		m_pConfig->ConfigAudioPassthroughAuto = passthroughAuto;
		// the automatic mode is stored as an additional bit, the sign is the on/off state
		int passthrough = passthroughMask | (passthroughAuto ? CODEC_PASSTHROUGH_AUTO : 0);
		SetupStore("AudioPassthrough", passthroughState ? passthrough : -passthrough);
		m_pDevice->SetPassthroughOn(passthroughState);
	}
	bool autoAesChanged = StoreChanged("AudioDisableAutoAES", m_pConfig->ConfigAudioDisableAutoAES, m_cAudioDisableAutoAES);
	StoreChanged("AudioDelay", m_pConfig->ConfigVideoAudioDelayMs, m_cAudioDelay);
	StoreChanged("AudioPassthroughDelay", m_pConfig->ConfigPassthroughDelayMs, m_cAudioPassthroughDelay);
	StoreChanged("AudioAc3Encode", m_pConfig->ConfigAudioAc3Encode, m_cAudioAc3Encode);
	bool normalizeChanged = StoreChanged("AudioNormalize", m_pConfig->ConfigAudioNormalize, m_cAudioNormalize);
	normalizeChanged |= StoreChanged("AudioMaxNormalize", m_pConfig->ConfigAudioMaxNormalize, m_cAudioMaxNormalize);
	bool compressionChanged = StoreChanged("AudioCompression", m_pConfig->ConfigAudioCompression, m_cAudioCompression);
	compressionChanged |= StoreChanged("AudioMaxCompression", m_pConfig->ConfigAudioMaxCompression, m_cAudioMaxCompression);
	bool stereoDescentChanged = StoreChanged("AudioStereoDescent", m_pConfig->ConfigAudioStereoDescent, m_cAudioStereoDescent);
	StoreChanged("AudioDialogBoost", m_pConfig->ConfigAudioDialogBoost, m_cAudioDialogBoost);

	//
	// Audio equalizer
	//
	bool equalizerChanged = StoreChanged("AudioEq", m_pConfig->ConfigAudioEq, m_cAudioEq);
	for (int i = 0; i < 18; i++)
		equalizerChanged |= StoreChanged(cString::sprintf("AudioEqBand%02db", i + 1), m_pConfig->ConfigAudioEqBand[i], m_cAudioEqBand[i]);

	//
	// Mediaplayer
	//
	StoreChanged("MediaplayerSlideshowSeconds", m_pConfig->ConfigMediaplayerSlideshowSeconds, m_cMediaplayerSlideshowSeconds);
	StoreChanged("MediaplayerSortByDate", m_pConfig->ConfigMediaplayerSortByDate, m_cMediaplayerSortByDate);
	StoreChanged("MediaplayerRandom", m_pConfig->ConfigMediaplayerRandom, m_cMediaplayerRandom);
	StoreChanged("MediaplayerRepeat", m_pConfig->ConfigMediaplayerRepeat, m_cMediaplayerRepeat);
	StoreChanged("MediaplayerRotateVideos", m_pConfig->ConfigMediaplayerRotateVideos, m_cMediaplayerRotateVideos);
	StoreChanged("MediaplayerAnimatedThumbnails", m_pConfig->ConfigMediaplayerAnimatedThumbnails, m_cMediaplayerAnimatedThumbnails);

	//
	// Picture-in-picture
	//
	bool pipChanged = StoreChanged("PipScalePercent", m_pConfig->ConfigPipScalePercent, m_cPipScalePercent);
	pipChanged |= StoreChanged("PipLeftPercent", m_pConfig->ConfigPipLeftPercent, m_cPipLeftPercent);
	pipChanged |= StoreChanged("PipTopPercent", m_pConfig->ConfigPipTopPercent, m_cPipTopPercent);
	pipChanged |= StoreChanged("PipUseAlt", m_pConfig->ConfigPipUseAlt, m_cPipUseAlt);
	pipChanged |= StoreChanged("PipAltScalePercent", m_pConfig->ConfigPipAltScalePercent, m_cPipAltScalePercent);
	pipChanged |= StoreChanged("PipAltLeftPercent", m_pConfig->ConfigPipAltLeftPercent, m_cPipAltLeftPercent);
	pipChanged |= StoreChanged("PipAltTopPercent", m_pConfig->ConfigPipAltTopPercent, m_cPipAltTopPercent);
	if (m_pDevice->UsePip() && pipChanged)
		m_pDevice->PipSetSize();
	StoreChanged("PipChannelSwitchMode", m_pConfig->ConfigPipChannelSwitchMode, m_cPipChannelSwitchMode);

	//
	// Logging
	//
	int logLevels =
		(m_cLogDebug_    ? L_DEBUG : 0) |
		(m_cLogDRM       ? L_DRM : 0) |
		(m_cLogCodec     ? L_CODEC : 0) |
		(m_cLogAVSync    ? L_AV_SYNC : 0) |
		(m_cLogSound     ? L_SOUND : 0) |
		(m_cLogFFmpeg    ? L_FFMPEG : 0) |
		(m_cLogPacket    ? L_PACKET : 0) |
		(m_cLogTs        ? L_TS : 0) |
		(m_cLogOSD       ? L_OSD : 0) |
		(m_cLogGrab      ? L_GRAB : 0) |
		(m_cLogStill     ? L_STILL : 0) |
		(m_cLogTrick     ? L_TRICK : 0) |
		(m_cLogMedia     ? L_MEDIA : 0) |
		(m_cLogGL        ? L_OPENGL : 0) |
		(m_cLogGLTime    ? L_OPENGL_TIME : 0) |
		(m_cLogGLTimeAll ? L_OPENGL_TIME_ALL : 0);
	if (StoreChanged("LogFFmpegLevel", m_pConfig->ConfigLogFFmpegLevel, m_cLogFFmpegLevel))
		LOGGER->SetFFmpegLogLevel(cDeviceConfig::FFmpegLogLevel(m_pConfig->ConfigLogFFmpegLevel));
	if (m_pConfig->ConfigLogLevels != logLevels || m_pConfig->ConfigLogState != m_cLogDefault) {
		m_pConfig->ConfigLogLevels = logLevels;
		m_pConfig->ConfigLogState = m_cLogDefault;
		// the sign is the on/off state
		if (m_pConfig->ConfigLogState) {
			SetupStore("LogLevel", m_pConfig->ConfigLogLevels);
			if (LOGGER->GetLogLevel() != m_pConfig->ConfigLogLevels) {
				m_pConfig->PrintLogLevel(m_pConfig->ConfigLogLevels);
				LOGGER->SetLogLevel(m_pConfig->ConfigLogLevels);
			}
		} else {
			SetupStore("LogLevel", -m_pConfig->ConfigLogLevels);
			LOGGER->SetLogLevel(0);
		}
	}

	//
	// Expert settings
	//
	StoreChanged("AdditionalBufferLengthMs", m_pConfig->ConfigAdditionalBufferLengthMs, m_cAdditionalBufferLengthMs);
	if (StoreChanged("DisableDeint", m_pConfig->ConfigDisableDeint, m_cDisableDeint)) {
		if (m_pConfig->ConfigDisableDeint)
			LOGDEBUG("Disable deinterlacer!");
		m_pDevice->SetDisableDeint();
	}
	StoreChanged("SwapFieldOrder", m_pConfig->ConfigSwapFieldOrder, m_cSwapFieldOrder);
	StoreChanged("DropDamagedVideo", m_pConfig->ConfigDropDamagedVideo, m_cDropDamagedVideo);
	bool fallbackChanged = StoreChanged("DecoderFallbackToSw", m_pConfig->ConfigDecoderFallbackToSw, m_cDecoderFallbackToSw);
	fallbackChanged |= StoreChanged("DecoderFallbackToSwNumPkts", m_pConfig->ConfigDecoderFallbackToSwNumPkts, m_cDecoderFallbackToSwNumPkts);
	StoreChanged("DecoderWatchdog", m_pConfig->ConfigDecoderWatchdog, m_cDecoderWatchdog);
	if (fallbackChanged)
		m_pDevice->SetDecoderFallbackToSw(m_pConfig->ConfigDecoderFallbackToSw);
	StoreChanged("ParseH264StreamStart", m_pConfig->ConfigParseH264StreamStart, m_cParseH264StreamStart);
	StoreChanged("DropInvalidH264PFrames", m_pConfig->ConfigDropInvalidH264PFrames, m_cDropInvalidH264PFrames);
#ifdef USE_GLES
	StoreChanged("MaxSizeGPUImageCache", m_pConfig->ConfigMaxSizeGPUImageCache, m_cMaxSizeGPUImageCache);
#endif
	StoreChanged("ShowChannelSwitchDurationMessage", m_pConfig->ConfigShowChannelSwitchDurationMessage, m_cShowChannelSwitchDurationMessage);

	//
	// Apply the settings to the output objects
	//
	// They only exist in attached state, the setup menu may still be open after a detach
	// (e.g. via SVDRP). On the next attach, they are created with the settings of the config.
	auto attached = m_pDevice->LockAttached();
	if (!attached)
		return;

	if (hdrChanged)
		m_pDevice->SetHdrMode(m_pConfig->ConfigVideoEnableHDR);

	// the audio stream is recreated on an attach, so don't store its pointer in the menu
	cAudioStream *audio = m_pDevice->Audio();
	if (softvolChanged)
		audio->SetSoftvol(m_pConfig->ConfigAudioSoftvol);
	if (downmixChanged)
		audio->SetDownmix(m_pConfig->ConfigAudioDownmix);
	if (autoAesChanged)
		audio->SetAutoAES(!m_pConfig->ConfigAudioDisableAutoAES);
	if (normalizeChanged)
		audio->SetNormalize(m_pConfig->ConfigAudioNormalize, m_pConfig->ConfigAudioMaxNormalize);
	if (compressionChanged)
		audio->SetCompression(m_pConfig->ConfigAudioCompression, m_pConfig->ConfigAudioMaxCompression);
	if (stereoDescentChanged)
		audio->SetStereoDescent(m_pConfig->ConfigAudioStereoDescent);
	if (equalizerChanged)
		audio->SetEqualizer(m_pConfig->ConfigAudioEq, m_pConfig->ConfigAudioEqBand);

	if (displayModeChanged)
		m_pDevice->SetDisplayMode(m_pConfig->GetDisplayMode());
}
