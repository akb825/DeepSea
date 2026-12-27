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

#include <DeepSea/Application/Platform/AndroidActivityHDR.h>

#include <DeepSea/Core/Memory/Allocator.h>
#include <DeepSea/Core/Assert.h>
#include <DeepSea/Core/Error.h>
#include <DeepSea/Core/Log.h>

#if DS_ANDROID

struct dsAndroidActivityHDR
{
	dsAllocator* allocator;
	JNIEnv* env;
	dsAndroidActivityHDRChangedFunction changedFunc;
	void* userData;

	jmethodID getHDRHeadroomMethod;
	jmethodID setHDREnabledMethod;
	jmethodID finishedMethod;
	jobject activityHDRInstance;
};

JNIEXPORT void JNICALL Java_com_akb825_deepsea_ActivityHDR_notifyHDRHeadroomChanged(
	JNIEnv *env, jobject thiz, jlong nativePtr, jfloat headroom)
{
	dsAndroidActivityHDR* activityHDR = (dsAndroidActivityHDR*)nativePtr;
	activityHDR->changedFunc(activityHDR->userData, headroom);
}

dsAndroidActivityHDR* dsAndroidActivityHDR_create(
	dsAllocator* allocator, JNIEnv* env, jobject activity,
	dsAndroidActivityHDRChangedFunction changedFunc, void* userData)
{
	if (!allocator || !env || !activity || !changedFunc)
	{
		errno = EINVAL;
		return NULL;
	}

	JNIEnv jniEnv = *env;
	jclass activityHDRClass = jniEnv->FindClass(env, "com/akb825/deepsea/ActivityHDR");
	if (!activityHDRClass)
	{
		DS_LOG_ERROR(
			DS_APPLICATION_LOG_TAG, "Couldn't find Java class com.akb825.deepsea.ActivityHDR.");
		errno = EPERM;
		return NULL;
	}

	jmethodID constructActivityHDRMethod = jniEnv->GetMethodID(
		env, activityHDRClass, "<init>", "(JLandroid/app/Activity;)V");
	jmethodID getHDRHeadroomMethod = jniEnv->GetMethodID(
		env, activityHDRClass, "getHDRHeadroom", "()F");
	jmethodID setHDREnabledMethod = jniEnv->GetMethodID(
		env, activityHDRClass, "setHDREnabled", "(Z)V");
	jmethodID finishedMethod = jniEnv->GetMethodID(env, activityHDRClass, "finished", "()V");
	if (!constructActivityHDRMethod || !getHDRHeadroomMethod || !setHDREnabledMethod ||
		!finishedMethod)
	{
		DS_LOG_ERROR(
			DS_APPLICATION_LOG_TAG, "Couldn't find expected functions on ActivityHDR Java class.");
		jniEnv->DeleteLocalRef(env, activityHDRClass);
		errno = EPERM;
		return NULL;
	}

	dsAndroidActivityHDR* activityHDR = DS_ALLOCATE_OBJECT(allocator, dsAndroidActivityHDR);
	if (!activityHDR)
	{
		jniEnv->DeleteLocalRef(env, activityHDRClass);
		return NULL;
	}

	activityHDR->allocator = dsAllocator_keepPointer(allocator);
	activityHDR->env = env;
	activityHDR->changedFunc = changedFunc;
	activityHDR->userData = userData;
	activityHDR->getHDRHeadroomMethod = getHDRHeadroomMethod;
	activityHDR->setHDREnabledMethod = setHDREnabledMethod;
	activityHDR->finishedMethod = finishedMethod;

	jobject activityHDRInstance = jniEnv->NewObject(
		env, activityHDRClass, constructActivityHDRMethod, (jlong)activityHDR, activity);
	jniEnv->DeleteLocalRef(env, activityHDRClass);
	if (!activityHDRInstance)
	{
		DS_LOG_ERROR(DS_APPLICATION_LOG_TAG, "Couldn't create ActivityHDR Java instance.");
		if (activityHDR->allocator)
			DS_VERIFY(dsAllocator_free(activityHDR->allocator, activityHDR));
		errno = EPERM;
		return NULL;
	}

	activityHDR->activityHDRInstance = jniEnv->NewGlobalRef(env, activityHDRInstance);
	jniEnv->DeleteLocalRef(env, activityHDRInstance);
	if (!activityHDR->activityHDRInstance)
	{
		DS_LOG_ERROR(
			DS_APPLICATION_LOG_TAG, "Couldn't create ActivityHDR Java instance reference.");
		if (activityHDR->allocator)
			DS_VERIFY(dsAllocator_free(activityHDR->allocator, activityHDR));
		errno = EPERM;
		return NULL;
	}

	return activityHDR;
}

float dsAndroidActivityHDR_getHeadroom(const dsAndroidActivityHDR* activityHDR)
{
	if (!activityHDR)
		return 1.0f;

	JNIEnv jniEnv = *activityHDR->env;
	return jniEnv->CallFloatMethod(
		activityHDR->env, activityHDR->activityHDRInstance, activityHDR->getHDRHeadroomMethod);
}

bool dsAndroidActivityHDR_setHDREnabled(dsAndroidActivityHDR* activityHDR, bool enabled)
{
	if (!activityHDR )
	{
		errno = EINVAL;
		return false;
	}

	JNIEnv jniEnv = *activityHDR->env;
	jniEnv->CallVoidMethod(activityHDR->env, activityHDR->activityHDRInstance,
		activityHDR->setHDREnabledMethod, enabled);
	return true;
}

void dsAndroidActivityHDR_destroy(dsAndroidActivityHDR* activityHDR)
{
	if (!activityHDR)
		return;

	JNIEnv jniEnv = *activityHDR->env;
	jniEnv->CallVoidMethod(
		activityHDR->env, activityHDR->activityHDRInstance, activityHDR->finishedMethod);
	jniEnv->DeleteGlobalRef(activityHDR->env, activityHDR->activityHDRInstance);
	if (activityHDR->allocator)
		DS_VERIFY(dsAllocator_free(activityHDR->allocator, activityHDR));
}

#endif // DS_ANDROID
