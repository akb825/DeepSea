/*
 * Copyright 2026 Aaron Barany
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#pragma once

#include <DeepSea/Core/Config.h>
#include <DeepSea/Application/Export.h>
#include <DeepSea/Application/Types.h>

#ifdef __cplusplus
extern "C"
{
#endif

/**
 * @file
 * @brief Functions for querying the HDR state for a view on an Apple platform.
 *
 * A manager is also available to call a function when the display properties have changed,
 * indicating that the HDR state should be updated.
 */

#if DS_APPLE || defined(DOXYGEN)

/**
 * @brief Struct to notify when the display configuration has changed.
 */
typedef struct dsAppleDisplayChangedNotifier dsAppleDisplayChangedNotifier;

/**
 * @brief Function called when the display configuration changes.
 *
 * Most notably, this will be triggered whenever the HDR state may have changed.
 *
 * @param userData The user data for the function.
 */
typedef void (*dsAppleDisplaysChangedFunction)(void* userData);

/**
 * @brief Creates an Apple display changed notifiier.
 * @remark errno will be set on failure.
 * @remark This uses an ObjectiveC object, so no allocator is used.
 * @param changedFunc The function to change when the display configuration changed.
 * @param userData The user data to provide to changedFunc.
 * @return The display changed notifier.
 */
DS_APPLICATION_EXPORT dsAppleDisplayChangedNotifier* dsAppleDisplayChangedNotifier_create(
	dsAppleDisplaysChangedFunction changedFunc, void* userData);

/**
 * @brief Destroys an Apple display changed notifier.
 * @param notifier The notifier to destroy.
 */
DS_APPLICATION_EXPORT void dsAppleDisplayChangedNotifier_destroy(
	dsAppleDisplayChangedNotifier* notifier);

/**
 * @brief Gets the HDR headroom for a view.
 * @remark errno will be set on failure.
 * @param view An NSView or UIView, depending on macOS or iOS.
 * @return The HDR headroom or 0 if the view is invalid.
 */
DS_APPLICATION_EXPORT float dsAppleHDRView_getHeadroom(const void* view);

#endif // DS_APPLE || defined(DOXYGEN)

#ifdef __cplusplus
}
#endif
