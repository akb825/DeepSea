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

#include <DeepSea/Application/Platform/AppleHDRView.h>

#include <DeepSea/Core/Error.h>

#include <DeepSea/Geometry/AlignedBox2.h>

#include <float.h>

#if DS_APPLE

#if DS_MAC
#import <AppKit/NSScreen.h>
#import <AppKit/NSView.h>
#import <AppKit/NSWindow.h>
#import <Foundation/NSNotification.h>
typedef NSScreen ScreenType;
typedef NSView ViewType;
typedef NSWindow WindowType;
#else
#import <UIKit/UIScreen.h>
#import <UIKit/UIView.h>
#import <UIKit/UIWindow.h>
typedef UIScreen ScreenType;
typedef UIView ViewType;
typedef UIWindow WindowType;
#endif

@interface DSAppleDisplayChangedNotifier : NSObject
{
	dsAppleDisplaysChangedFunction changedFunc;
	void* userData;
}

- (instancetype)initWithChangedFunction:(dsAppleDisplaysChangedFunction)inChangedFunc
	userData:(void*)inUserData;
- (void)onDisplayChanged:(NSNotification*)notification;
- (void)removeChangedFunction;
@end

@implementation DSAppleDisplayChangedNotifier
- (instancetype)initWithChangedFunction:(dsAppleDisplaysChangedFunction)inChangedFunc
	userData:(void*)inUserData
{
	changedFunc = inChangedFunc;
	userData = inUserData;
	NSNotificationName notificationName;
#if DS_MAC
	notificationName = NSApplicationDidChangeScreenParametersNotification;
#else
	notificationName = UIScreenBrightnessDidChangeNotification;
#endif
	[[NSNotificationCenter defaultCenter] addObserver:self selector:@selector(onDisplayChanged:)
		name:notificationName object:nil];
	return self;
}

- (void)onDisplayChanged:(NSNotification*)notification
{
	if (changedFunc)
		changedFunc(userData);
}

- (void)removeChangedFunction
{
	changedFunc = NULL;
}
@end

dsAppleDisplayChangedNotifier* dsAppleDisplayChangedNotifier_create(
	dsAppleDisplaysChangedFunction changedFunc, void* userData)
{
	if (!changedFunc)
	{
		errno = EINVAL;
		return NULL;
	}

	@autoreleasepool
	{
		DSAppleDisplayChangedNotifier* notifier = [[DSAppleDisplayChangedNotifier alloc]
			initWithChangedFunction:changedFunc userData:userData];
		return (dsAppleDisplayChangedNotifier*)CFBridgingRetain(notifier);
	}
}

void dsAppleDisplayChangedNotifier_destroy(dsAppleDisplayChangedNotifier* notifier)
{
	if (!notifier)
		return;

	@autoreleasepool
	{
		DSAppleDisplayChangedNotifier* notifierObject =
			(DSAppleDisplayChangedNotifier*)CFBridgingRelease(notifier);
		[notifierObject removeChangedFunction];
	}
}

static ScreenType* findScreen(const dsVector2d* point)
{
	ScreenType* closestScreen = NULL;
	double closestDistance = DBL_MAX;
	for (ScreenType* screen in [ScreenType screens])
	{
		CGRect screenFrame;
#if DS_MAC
		screenFrame = screen.frame;
#else
		screenFrame = screen.bounds;
#endif
		dsAlignedBox2d screenBox = {{{screenFrame.origin.x, screenFrame.origin.y}},
			{{screenFrame.origin.x + screenFrame.size.width,
				screenFrame.origin.y + screenFrame.size.height}}};
		if (dsAlignedBox2d_containsPoint(&screenBox, point))
			return screen;
		
		// When no exact match, find the closest screen.
		double distance = dsAlignedBox2d_dist2(&screenBox, point);
		if (!closestScreen || distance < closestDistance)
		{
			closestScreen = screen;
			closestDistance = distance;
		}
	}
	
	return closestScreen;
}

float dsAppleHDRView_getHeadroom(const void* view)
{
	if (!view)
	{
		errno = EINVAL;
		return 0.0f;
	}
	
	if (@available(iOS 16.0, *))
	{
		@autoreleasepool
		{
			NSObject* baseObject = (__bridge NSObject*)view;
			if (![baseObject isKindOfClass:[ViewType class]])
			{
				errno = EINVAL;
				return 0.0f;
			}

			ViewType* viewObject = (ViewType*)baseObject;
			// Use the window frame if available for screen position.
			WindowType* window = viewObject.window;
			CGRect viewFrame = window ? window.frame : viewObject.frame;
			dsVector2d viewCenter = {{viewFrame.origin.x + viewFrame.size.width/2.0,
				viewFrame.origin.y + viewFrame.size.height/2.0}};

			ScreenType* screen = findScreen(&viewCenter);
			if (!screen)
				return 1.0f;

			// If HDR content is present, the current value will be set dynamically. Otherwise, it
			// may be 1, even if the screen supports HDR. As HDR content will be tied to the
			// colorspace, take the max potential value if the current value is 1, which may be used
			// by client code to know that HDR is at least supported on the window.
			// NOTE: This could cause incorrect values to be reported when HDR content is displayed
			// and the brightness is at the maximum. This isn't currently expected to be a common
			// situation, but could warrant re-thinking this strategy.
			CGFloat headroom;
#if DS_MAC
			headroom = screen.maximumExtendedDynamicRangeColorComponentValue;
			if (headroom <= 1.0)
				headroom = screen.maximumPotentialExtendedDynamicRangeColorComponentValue;
#else
			headroom = screen.currentEDRHeadroom;
			if (headroom <= 1.0)
				headroom = screen.potentialEDRHeadroom;
#endif
			return (float)headroom;
		}
	}

	return 1.0f;
}

#endif // DS_APPLE
