// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file statistics.h
 * Statistics Header File
 *
 * @copyright 2026 by Andreas Baierl. All Rights Reserved.
 *
 * @license{AGPL-3.0-or-later}
 */

#ifndef __DRMDEVICE_STATISTICS_H
#define __DRMDEVICE_STATISTICS_H

#include <functional>
#include <vector>

#include <vdr/tools.h>

/**
 * Statistics
 * @defgroup statistics Statistics
 */

class cOutputDevice;

std::vector<std::function<cString(void)>> StatisticsTexts(cOutputDevice *);

#endif
