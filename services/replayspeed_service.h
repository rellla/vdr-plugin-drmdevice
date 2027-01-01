// SPDX-License-Identifier: MIT

/**
 * @file replayspeed_service.h
 * Replay Speed Service Interface
 *
 * The output plugin, which plays a replay faster or slower (e.g. drmdevice with
 * its setup ReplaySpeed), tells the tempo, e.g. for the real remaining time of
 * a skin. Another output plugin may provide the same service, so the consumer
 * doesn't depend on drmdevice.
 *
 * Usage:
 * @code
 *   int speed = 100;
 *   if (!cPluginManager::CallFirstService(REPLAYSPEED_SERVICE, &speed) || speed <= 0)
 *       speed = 100;
 *   int remainingSeconds = (total - current) / fps * 100 / speed;
 * @endcode
 *
 * The data is an int, which gets the tempo of the replay in % (100: normal). It
 * is 100, while the replay plays with the normal tempo (e.g. the live picture or
 * trick speed). A call with Data == nullptr returns true, if the service is provided.
 *
 * Only the output plugin of the primary device answers, the others return false,
 * so CallFirstService() gets the tempo of the device, which plays the replay.
 *
 * The version is part of the name of the service. An incompatible change gets
 * a new name (e.g. "ReplaySpeed-v2.0").
 *
 * This header is under the MIT license (unlike the rest of the plugin), so
 * every output plugin and every consumer can include it.
 *
 * @copyright 2026 by Andreas Baierl
 *
 * @license{MIT}
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#ifndef __REPLAYSPEED_SERVICE_H
#define __REPLAYSPEED_SERVICE_H

#define REPLAYSPEED_SERVICE "ReplaySpeed-v1.0"

#endif
