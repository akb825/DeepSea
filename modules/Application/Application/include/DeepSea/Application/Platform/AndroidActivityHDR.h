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
 * @brief Functions for querying the HDR state for an Android Activity.
 */

#if DS_ANDROID || defined(DOXYGEN)

#include <jni.h>

/**
 * @brief Struct to query and notify the HDR state for an Activity.
 */
typedef struct dsAndroidActivityHDR dsAndroidActivityHDR;

/**
 * @brief Function called when the display activity HDR headroom changes.
 * @param userData The user data for the function.
 * @param hdrHeadroom The HDR headroom.
 */
typedef void (*dsAndroidActivityHDRChangedFunction)(void* userData, float hdrHeadroom);

/**
 * @brief Creates an Apple display changed notifier.
 * @remark errno will be set on failure.
 * @param allocator The allocator to create the activity HDR with.
 * @param env The JNI environment instance.
 * @param activity The JNI object pointer for the Activity instance.
 * @param changedFunc The function to change when the HDR headroom changes.
 * @param userData The user data to provide to changedFunc.
 * @return The display changed notifier.
 */
DS_APPLICATION_EXPORT dsAndroidActivityHDR* dsAndroidActivityHDR_create(
	dsAllocator* allocator, JNIEnv* env, jobject activity,
	dsAndroidActivityHDRChangedFunction changedFunc, void* userData);

/**
 * @brief Gets the HDR headroom from an Android Activity.
 * @param activityHDR The Activity HDR to get the headroom from.
 * @return The HDR headroom.
 */
DS_APPLICATION_EXPORT float dsAndroidActivityHDR_getHeadroom(
	const dsAndroidActivityHDR* activityHDR);

/**
 * @brief Sets whether HDR is enabled on an activity.
 * @remark errno will be set on failure.
 * @param activityHDR The Activity HDR instance.
 * @param enabled Whether HDR is enabled on the activity.
 * @return False if the HDR state couldn't be set.
 */
DS_APPLICATION_EXPORT bool dsAndroidActivityHDR_setHDREnabled(
	dsAndroidActivityHDR* activityHDR,  bool enabled);

/**
 * @brief Destroys an Android Activity HDR.
 * @param activityHDR The activity HDR to destroy.
 */
DS_APPLICATION_EXPORT void dsAndroidActivityHDR_destroy(dsAndroidActivityHDR* activityHDR);

#endif // DS_ANDROID || defined(DOXYGEN)
