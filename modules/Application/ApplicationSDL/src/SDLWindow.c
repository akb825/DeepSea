/*
 * Copyright 2017-2026 Aaron Barany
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

#include "SDLWindow.h"

#include "SDLApplicationInternal.h"
#include "SDLShared.h"

#include <DeepSea/Application/Platform/AppleHDRView.h>
#include <DeepSea/Application/Platform/WaylandColorManager.h>
#include <DeepSea/Application/Platform/WindowsHDRDisplayManager.h>
#include <DeepSea/Application/Application.h>

#include <DeepSea/ApplicationSDL/Types.h>

#include <DeepSea/Core/Memory/Allocator.h>
#include <DeepSea/Core/Memory/BufferAllocator.h>
#include <DeepSea/Core/Assert.h>
#include <DeepSea/Core/Atomic.h>
#include <DeepSea/Core/Log.h>

#include <DeepSea/Math/Core.h>

#include <DeepSea/Render/Renderer.h>
#include <DeepSea/Render/RenderSurface.h>
#include <DeepSea/Render/RenderSurfaceHint.h>

#include <string.h>

#if DS_APPLE
void* dsSDLWindow_getUsableWindowHandle(void* window);
void dsSDLWindow_releaseUsableWindowHandle(void* handle);
#elif DS_ANDROID
#include <android/native_window.h>
#endif

static dsWindowStyle getSDLPosition(dsVector2i* outSdlPosition,
	const dsWindowInitPosition* position, const dsDisplayInfo* fallbackDisplay)
{
	if (!position || position->type == dsWindowInitPositionType_Default)
	{
#if DS_ANDROID || DS_IOS
		// Expect fullscreen by default on mobile platforms.
		if (fallbackDisplay)
		{
			outSdlPosition->x = outSdlPosition->y =
				SDL_WINDOWPOS_CENTERED_DISPLAY((uint32_t)fallbackDisplay->id);
		}
		else
			outSdlPosition->x = outSdlPosition->y = SDL_WINDOWPOS_CENTERED;
		return dsWindowStyle_FullScreenBorderless;
#else
		outSdlPosition->x = outSdlPosition->y = SDL_WINDOWPOS_UNDEFINED;
		return dsWindowStyle_Normal;
#endif
	}

	switch (position->type)
	{
		case dsWindowInitPositionType_Location:
			outSdlPosition->x = position->position.x;
			outSdlPosition->y = position->position.y;
			return dsWindowStyle_Normal;
		case dsWindowInitPositionType_DisplayCenter:
		case dsWindowInitPositionType_DisplayFullScreenBorderless:
		{
			const dsDisplayInfo* display = position->display;
			if (!display)
				display = fallbackDisplay;

			if (display)
			{
				outSdlPosition->x = outSdlPosition->y =
					SDL_WINDOWPOS_CENTERED_DISPLAY((uint32_t)display->id);
			}
			else
				outSdlPosition->x = outSdlPosition->y = SDL_WINDOWPOS_CENTERED;
			return position->type == dsWindowInitPositionType_DisplayFullScreenBorderless ?
				dsWindowStyle_FullScreenBorderless : dsWindowStyle_Normal;
		}
		case dsWindowInitPositionType_DisplayFullScreen:
			outSdlPosition->x = outSdlPosition->y = SDL_WINDOWPOS_CENTERED_DISPLAY(
				(uint32_t)position->displayMode->displayID);
			return dsWindowStyle_FullScreen;
		default:
			DS_ASSERT(false);
			// Should never happen, but silence potential uninitialized warnings.
			outSdlPosition->x = outSdlPosition->y = SDL_WINDOWPOS_UNDEFINED;
			return dsWindowStyle_Normal;
	}
}

static SDL_PixelFormat gfxFormatToPixelFormat(dsGfxFormat format)
{
	switch (format & dsGfxFormat_StandardMask)
	{
		case dsGfxFormat_R4G4B4A4:
			return SDL_PIXELFORMAT_RGBA4444;
		case dsGfxFormat_B4G4R4A4:
			return SDL_PIXELFORMAT_BGRA4444;
		case dsGfxFormat_A4R4G4B4:
			return SDL_PIXELFORMAT_ARGB4444;
		case dsGfxFormat_R5G6B5:
			return SDL_PIXELFORMAT_RGB565;
		case dsGfxFormat_B5G6R5:
			return SDL_PIXELFORMAT_BGR565;
		case dsGfxFormat_R5G5B5A1:
			return SDL_PIXELFORMAT_RGBA5551;
		case dsGfxFormat_B5G5R5A1:
			return SDL_PIXELFORMAT_BGRA5551;
		case dsGfxFormat_A1R5G5B5:
			return SDL_PIXELFORMAT_ARGB1555;
		case dsGfxFormat_R8G8B8:
			return SDL_PIXELFORMAT_XRGB8888;
		case dsGfxFormat_B8G8R8:
			return SDL_PIXELFORMAT_XBGR8888;
		case dsGfxFormat_R8G8B8A8:
			return SDL_PIXELFORMAT_RGBA8888;
		case dsGfxFormat_B8G8R8A8:
			return SDL_PIXELFORMAT_BGRA8888;
		case dsGfxFormat_A8B8G8R8:
			return SDL_PIXELFORMAT_ABGR8888;
		case dsGfxFormat_A2R10G10B10:
			return SDL_PIXELFORMAT_ARGB2101010;
		case dsGfxFormat_A2B10G10R10:
			return SDL_PIXELFORMAT_ABGR2101010;
		case dsGfxFormat_R16G16B16A16:
			return SDL_PIXELFORMAT_ABGR2101010;
		default:
			return SDL_PIXELFORMAT_XRGB8888; // Reasonable default.
	}
}

static bool isNumberBetter(uint32_t target, uint32_t curBest, uint32_t candidate)
{
	if (curBest == candidate)
		return false;

	// First check for exact matches. Based on earlier check, if one matches the other doesn't.
	if (candidate == target)
		return true;
	if (curBest == target)
		return false;

	if (candidate > target)
	{
		// Candidate larger than target: keep if best is smaller than the target or candidate is
		// smaller than current best. (i.e. closest above the target)
		return curBest < target || candidate < curBest;
	}

	// Candidate smaller than target: keep only if larger than current best.
	return candidate > curBest;
}

static bool isPixelFormatBetter(const SDL_PixelFormatDetails* target,
	const SDL_PixelFormatDetails* curBest, const SDL_PixelFormatDetails* candidate)
{
	// First check for closest matching bits per pixel.
	if (curBest->bits_per_pixel != candidate->bits_per_pixel)
	{
		return isNumberBetter(
			target->bits_per_pixel, curBest->bits_per_pixel, candidate->bits_per_pixel);
	}

	// Then check for closest matching color bits.
	uint32_t curBestColorBits = curBest->Rbits + curBest->Gbits + curBest->Bbits;
	uint32_t candidateColorBits = candidate->Rbits + candidate->Gbits + candidate->Bbits;
	if (curBestColorBits != candidateColorBits)
	{
		return isNumberBetter(
			target->Rbits + target->Gbits + target->Bbits, curBestColorBits, candidateColorBits);
	}

	// Then check for closest matching alpha bits.
	if (curBest->Abits != candidate->Abits)
		return isNumberBetter(target->Abits, curBest->Abits, candidate->Abits);

	// Then check for whether R is the first color channel.
	bool curBestRFirst = curBest->Rshift < curBest->Gshift;
	bool candidateRFirst = candidate->Rshift < candidate->Gshift;
	if (curBestRFirst != candidateRFirst)
		return candidateRFirst == (target->Rshift < target->Gshift);

	// Finally, check for whether A is the first color channel.
	return (candidate->Ashift < candidate->Rshift) == (target->Ashift < target->Rshift);
}

static SDL_PixelFormat findBestPixelFormat(
	SDL_DisplayMode** displayModes, uint32_t displayModeCount, dsGfxFormat format)
{
	SDL_PixelFormat bestFormat = SDL_PIXELFORMAT_UNKNOWN;
	const SDL_PixelFormatDetails* bestDetails = NULL;
	SDL_PixelFormat targetFormat = gfxFormatToPixelFormat(format);
	const SDL_PixelFormatDetails* targetDetails = SDL_GetPixelFormatDetails(targetFormat);
	DS_ASSERT(targetDetails);

	for (uint32_t i = 0; i < displayModeCount; ++i)
	{
		const SDL_DisplayMode* displayMode = displayModes[i];
		if (bestFormat == SDL_PIXELFORMAT_UNKNOWN)
		{
			bestFormat = displayMode->format;
			// Exact match.
			if (bestFormat == targetFormat)
				return targetFormat;

			bestDetails = SDL_GetPixelFormatDetails(bestFormat);
			DS_ASSERT(bestDetails);
		}

		// Already checked when previously assigned.
		if (bestFormat == displayMode->format)
			continue;

		// Exact match.
		if (displayMode->format == targetFormat)
			return targetFormat;

		const SDL_PixelFormatDetails* curDetails = SDL_GetPixelFormatDetails(displayMode->format);
		DS_ASSERT(curDetails);
		DS_ASSERT(bestDetails);
		if (isPixelFormatBetter(targetDetails, bestDetails, curDetails))
		{
			bestFormat = displayMode->format;
			bestDetails = curDetails;
		}
	}

	DS_ASSERT(bestFormat != SDL_PIXELFORMAT_UNKNOWN || displayModeCount == 0);
	return bestFormat;
}

static bool findSDLDisplayMode(
	SDL_DisplayMode* outMode, const dsDisplayMode* displayMode, dsGfxFormat format)
{
	int displayModeCount;
	SDL_DisplayMode** displayModes = SDL_GetFullscreenDisplayModes(
		(uint32_t)displayMode->displayID, &displayModeCount);
	if (!displayModes)
	{
		DS_LOG_ERROR_F(
			DS_APPLICATION_SDL_LOG_TAG, "Couldn't get display modes: %s", SDL_GetError());
		errno = EPERM;
		return false;
	}

	SDL_PixelFormat pixelFormat = findBestPixelFormat(displayModes, displayModeCount, format);
	const SDL_DisplayMode* foundMode = NULL;
	for (int i = 0; i < displayModeCount; ++i)
	{
		const SDL_DisplayMode* candidate = displayModes[i];
		if (candidate->format == pixelFormat && candidate->w == (int)displayMode->width &&
			candidate->h == (int)displayMode->height &&
			candidate->refresh_rate == displayMode->refreshRate)
		{
			foundMode = candidate;
			break;
		}
	}

	SDL_free(displayModes);
	if (!foundMode)
	{
		DS_LOG_ERROR(DS_APPLICATION_SDL_LOG_TAG, "Invalid display mode.");
		errno = EINVAL;
		return false;
	}

	*outMode = *foundMode;
	return true;
}

SDL_Window* dsSDLWindow_createInternalWindow(const dsApplication* application, const char* title,
	const dsVector2i* position, uint32_t width, uint32_t height, dsWindowFlags flags)
{
	unsigned int sdlFlags = SDL_WINDOW_HIGH_PIXEL_DENSITY;

	uint32_t platformID = application->renderer->platformID;
	if (flags & dsWindowFlags_Hidden)
		sdlFlags |= SDL_WINDOW_HIDDEN;
	if (flags & dsWindowFlags_Resizable)
		sdlFlags |= SDL_WINDOW_RESIZABLE;
	if (flags & dsWindowFlags_Minimized)
		sdlFlags |= SDL_WINDOW_MINIMIZED;
	if (flags & dsWindowFlags_Maximized)
		sdlFlags |= SDL_WINDOW_MAXIMIZED;
	if (flags & dsWindowFlags_GrabInput)
		sdlFlags |= SDL_WINDOW_MOUSE_GRABBED;
	if (platformID == DS_GLX_RENDERER_PLATFORM_ID)
		sdlFlags |= SDL_WINDOW_OPENGL;

	SDL_PropertiesID windowProps = SDL_CreateProperties();
	if (!windowProps)
		return NULL;

	SDL_SetStringProperty(windowProps, SDL_PROP_WINDOW_CREATE_TITLE_STRING, title);
	if (position)
	{
		SDL_SetNumberProperty(windowProps, SDL_PROP_WINDOW_CREATE_X_NUMBER, position->x);
		SDL_SetNumberProperty(windowProps, SDL_PROP_WINDOW_CREATE_Y_NUMBER, position->y);
	}
	SDL_SetNumberProperty(windowProps, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, width);
	SDL_SetNumberProperty(windowProps, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, height);
	SDL_SetNumberProperty(windowProps, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, sdlFlags);
	SDL_SetBooleanProperty(
		windowProps, SDL_PROP_WINDOW_CREATE_EXTERNAL_GRAPHICS_CONTEXT_BOOLEAN, true);
	if (platformID == DS_EGL_RENDERER_PLATFORM_ID)
	{
		SDL_SetBooleanProperty(
			windowProps, SDL_PROP_WINDOW_CREATE_WAYLAND_CREATE_EGL_WINDOW_BOOLEAN, true);
	}
	SDL_Window* internalWindow = SDL_CreateWindowWithProperties(windowProps);
	SDL_DestroyProperties(windowProps);
	return internalWindow;
}

bool dsSDLWindow_getWindowHandle(void** outDisplayHandle, void** outWindowHandle,
	const dsApplication* application, SDL_Window* internalWindow)
{
	DS_UNUSED(application);
	SDL_PropertiesID windowProps = SDL_GetWindowProperties(internalWindow);
	if (!windowProps)
		return false;

	*outDisplayHandle = NULL;
	*outWindowHandle = NULL;

#if DS_WINDOWS
	*outWindowHandle = SDL_GetPointerProperty(
		windowProps, SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
#elif DS_IOS
	*outWindowHandle = dsSDLWindow_getUsableWindowHandle(
		SDL_GetPointerProperty(windowProps, SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, NULL));
#elif DS_MAC
	*outWindowHandle = dsSDLWindow_getUsableWindowHandle(
		SDL_GetPointerProperty(windowProps, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL));
#elif DS_ANDROID
	*outWindowHandle = SDL_GetPointerProperty(
		windowProps, SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, NULL);
#else
	*outDisplayHandle = SDL_GetPointerProperty(
		windowProps, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
	if (*outDisplayHandle)
	{
		*outWindowHandle = (void*)SDL_GetNumberProperty(
			windowProps, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
	}
	else
	{
		*outDisplayHandle = SDL_GetPointerProperty(
			windowProps, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, NULL);
		if (*outDisplayHandle)
		{
			if (application->renderer->rendererID == DS_GL_RENDERER_ID ||
				application->renderer->rendererID == DS_GLES_RENDERER_ID)
			{
				*outWindowHandle = SDL_GetPointerProperty(
					windowProps, SDL_PROP_WINDOW_WAYLAND_EGL_WINDOW_POINTER, NULL);
			}
			else
			{
				*outWindowHandle = SDL_GetPointerProperty(
					windowProps, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, NULL);
			}
		}
	}
#endif
	return *outWindowHandle != NULL;
}

bool dsSDLWindow_getHDRProperties(
	float* outMaxSDRNits, float* outLinearOneNits, float* outMaxHDRNits, dsWindow* window)
{
	dsSDLWindow* sdlWindow = (dsSDLWindow*)window;
	dsSDLApplication* sdlApplication = (dsSDLApplication*)window->application;
	DS_UNUSED(sdlApplication);
	float headroom;

#if DS_ANDROID
	if (sdlApplication->androidActivityHDR)
	{
		DS_ATOMIC_LOAD32(&sdlApplication->androidActivityHDRHeadroom, &headroom);
		// Reference is 203 nits as with PQ encoding.
		*outMaxSDRNits = *outLinearOneNits = 203.0f;
		*outMaxHDRNits = *outMaxSDRNits*headroom;
		return true;
	}
#endif

#if DS_APPLICATION_HAS_WAYLAND_COLOR_MANAGER
	if (sdlWindow->waylandColorManagerSurface)
	{
		if (!dsWaylandColorManagerSurface_getLumiances(
				outMaxSDRNits, outMaxHDRNits, sdlWindow->waylandColorManagerSurface))
		{
			return false;
		}

		// Color manager sets the linear one luminance same as max SDR luminance
		*outLinearOneNits = *outMaxSDRNits;
		return true;
	}
#endif

#if DS_WINDOWS
	if (sdlApplication->windowsHDRDisplayManager && window->display)
	{
		if (!dsWindowsHDRDisplayManager_getDisplayLuminances(outMaxSDRNits, outMaxHDRNits,
				sdlApplication->windowsHDRDisplayManager, window->display->osDisplay))
		{
			return false;
		}

		// With Microsoft interpretation of scRGB, linear value of (1, 1, 1) is always 80 nits.
		*outLinearOneNits = 80.0f;
		return true;
	}
#endif

	SDL_PropertiesID windowProps = SDL_GetWindowProperties(sdlWindow->sdlWindow);
	if (!windowProps)
		return false;

#if DS_APPLE
#if DS_IOS
	void* view = dsSDLWindow_getUsableWindowHandle(
		SDL_GetPointerProperty(windowProps, SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, NULL));
#else
	void* view = dsSDLWindow_getUsableWindowHandle(
		SDL_GetPointerProperty(windowProps, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL));
#endif
	headroom = dsAppleHDRView_getHeadroom(view);
	if (headroom > 0.0f)
	{
		// Reference is 100 nits.
		*outMaxSDRNits = *outLinearOneNits = 100.0f;
		*outMaxHDRNits = *outMaxSDRNits*headroom;
	}
#endif

	headroom = SDL_GetFloatProperty(windowProps, SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT, 1.0f);
	if (headroom > 1.0f)
	{
#if DS_APPLE
		*outMaxSDRNits = 100.0f;
#else
		// Microsoft interpretation of scRGB.
		*outLinearOneNits = 80.0f;
#endif
		float sdrWhiteLevel = SDL_GetFloatProperty(
			windowProps, SDL_PROP_WINDOW_SDR_WHITE_LEVEL_FLOAT, 1.0f);
		*outMaxSDRNits = sdrWhiteLevel*(*outLinearOneNits);
		*outMaxHDRNits = (*outMaxSDRNits)*headroom;
	}
	else
		*outMaxSDRNits = *outLinearOneNits = *outMaxHDRNits = 0.0f;
	return true;
}

bool dsSDLWindow_setSDLDisplayMode(
	dsApplication* application, dsWindow* window, const dsDisplayMode* displayMode)
{
	SDL_Window* internalWindow = ((dsSDLWindow*)window)->sdlWindow;

	if (window->style == dsWindowStyle_FullScreen)
	{
		const dsRenderer* renderer = application->renderer;
		dsGfxFormat format;
		switch (window->colorType)
		{
			case dsRenderSurfaceColorType_SDR:
				format = renderer->sdrSurfaceColorFormat;
				break;
			case dsRenderSurfaceColorType_HDR:
				format = renderer->hdrSurfaceColorFormat;
				break;
			case dsRenderSurfaceColorType_Preferred:
				format = renderer->preferredSurfaceColorFormat;
				break;
			default:
				format = renderer->sdrSurfaceColorFormat;
				break;
		}
		SDL_DisplayMode sdlDisplayMode;
		if (!findSDLDisplayMode(&sdlDisplayMode, displayMode, format))
			return false;

		if (!SDL_SetWindowFullscreenMode(internalWindow, &sdlDisplayMode))
		{
			DS_LOG_ERROR_F(
				DS_APPLICATION_SDL_LOG_TAG, "Couldn't set window display mode: %s", SDL_GetError());
			errno = EPERM;
			return false;
		}
	}
	else
		SDL_SetWindowFullscreenMode(internalWindow, NULL);

	return true;
}

bool dsSDLWindow_createComponents(dsWindow* window, const dsVector2i* position, uint32_t width,
	uint32_t height, dsWindowFlags flags)
{
	DS_ASSERT(position);
	dsSDLWindow* sdlWindow = (dsSDLWindow*)window;
	dsApplication* application = window->application;
	dsSDLApplication* sdlApplication = (dsSDLApplication*)window->application;
	DS_UNUSED(sdlApplication);
	dsRenderer* renderer = application->renderer;

	if (!dsRenderSurface_destroy(window->surface))
		return false;
	window->surface = NULL;

	if (sdlWindow->sdlWindow)
	{
		SDL_DestroyWindow(sdlWindow->sdlWindow);
		dsRenderer_restoreGlobalState(renderer);
		sdlWindow->sdlWindow = NULL;
	}

	SDL_Window* internalWindow = dsSDLWindow_createInternalWindow(
		application, window->title, position, width, height, flags);
	if (!internalWindow)
	{
		DS_LOG_ERROR_F(DS_APPLICATION_SDL_LOG_TAG, "Couldn't create window: %s", SDL_GetError());
		errno = EPERM;
		return false;
	}

	DS_ASSERT(!window->surface);
	sdlWindow->sdlWindow = internalWindow;

	// Respect the style if previously set, which should only happen when re-creating the window.
	// If this is required, we will need to synchronize the window state to query it from SDL.
	if (window->style != dsWindowStyle_Normal)
	{
		dsSDLWindow_setStyle(application, window, window->style);
		SDL_SyncWindow(internalWindow);
	}

	if (flags & dsWindowFlags_DelaySurfaceCreate)
	{
		void* displayHandle;
		void* windowHandle;
		if (!dsSDLWindow_getWindowHandle(
				&displayHandle, &windowHandle, application, sdlWindow->sdlWindow))
		{
			DS_LOG_ERROR(DS_APPLICATION_SDL_LOG_TAG, "Unsupported video driver.");
			errno = EPERM;
			return false;
		}

		// Purposefully don't check against the speicifc window handle as the location etc. may
		// change before final creation.
		if (!dsRenderSurface_isHandleSupported(
				renderer, displayHandle, NULL, dsRenderSurfaceType_Window, window->colorType))
		{
			DS_LOG_ERROR(DS_APPLICATION_SDL_LOG_TAG, "Color type not supported on current target.");
			errno = EPERM;
			return false;
		}

		// When delayed createion, just set the SDR color format to handle the OpenGL use case of
		// needing to set the pixel format when creating the window. This will be replaced with the
		// true surface format when the render surface is created for the general case where it
		// could differ per window.
		sdlWindow->curSurfaceSamples = renderer->surfaceSamples;
		sdlWindow->curSurfaceColorFormat = renderer->sdrSurfaceColorFormat;
		sdlWindow->curSurfaceColorSpace = renderer->sdrSurfaceColorSpace;
		sdlWindow->curSurfaceDepthStencilFormat = renderer->surfaceDepthStencilFormat;
	}
	else if (!dsSDLWindow_createSurfaceInternal(window))
	{
		DS_LOG_ERROR(DS_APPLICATION_SDL_LOG_TAG, "Couldn't create render surface.");
		dsSDLWindow_destroyComponents(window);
		return false;
	}

	SDL_GetWindowPosition(internalWindow, &window->position.x, &window->position.y);
	SDL_GetWindowSize(internalWindow, (int*)&window->width, (int*)&window->height);
	window->contentScale = SDL_GetWindowDisplayScale(internalWindow);

	SDL_Rect safeArea;
	SDL_GetWindowSafeArea(internalWindow, &safeArea);
	window->safeArea.min.x = safeArea.x;
	window->safeArea.min.y = safeArea.y;
	window->safeArea.max.x = safeArea.x + safeArea.w;
	window->safeArea.max.y = safeArea.y + safeArea.h;

	window->display = dsApplication_findDisplay(
		application, SDL_GetDisplayForWindow(internalWindow));

#if DS_APPLICATION_HAS_WAYLAND_COLOR_MANAGER
	if (sdlApplication->waylandColorManager)
	{
		struct wl_surface* surface = (struct wl_surface*)SDL_GetPointerProperty(
			SDL_GetWindowProperties(internalWindow), SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, NULL);
		dsRenderColorSpace colorSpace = dsRenderColorSpace_NonLinearSRGB;
		switch (window->colorType)
		{
			case dsRenderSurfaceColorType_SDR:
				colorSpace = renderer->sdrSurfaceColorSpace;
				break;
			case dsRenderSurfaceColorType_HDR:
				colorSpace = renderer->hdrSurfaceColorSpace;
				break;
			case dsRenderSurfaceColorType_Preferred:
				colorSpace = renderer->preferredSurfaceColorSpace;
				break;
		}
		sdlWindow->waylandColorManagerSurface = dsWaylandColorManager_addSurface(
			sdlApplication->waylandColorManager, surface,
			(struct wl_output*)(window->display ? window->display->osDisplay : NULL),
			colorSpace);

		if (sdlWindow->waylandColorManagerSurface)
		{
			// Immediately update so the HDR properties are available.
			dsWaylandColorManager_update(sdlApplication->waylandColorManager);
		}
		else
		{
			if (window->title)
			{
				DS_LOG_WARNING_F(DS_APPLICATION_SDL_LOG_TAG,
					"Couldn't add window '%s' to Wayland color manager.", window->title);
			}
			else
			{
				DS_LOG_WARNING(
					DS_APPLICATION_SDL_LOG_TAG, "Couldn't add window to Wayland color manager.");
			}
		}
	}
#endif

#if DS_WINDOWS
	// Ensure the latest HDR state is available.
	if (sdlApplication->windowsHDRDisplayManager)
		dsWindowsHDRDisplayManager_update(sdlApplication->windowsHDRDisplayManager);
#endif

	DS_VERIFY(dsSDLWindow_getHDRProperties(
		&window->maxSDRNits, &window->linearOneNits, &window->maxHDRNits, window));
	return true;
}

void dsSDLWindow_destroyComponents(dsWindow* window)
{
	dsSDLWindow* sdlWindow = (dsSDLWindow*)window;
	dsApplication* application = window->application;

	dsRenderSurface_destroy(window->surface);
	window->surface = NULL;
	if (sdlWindow->sdlWindow)
	{
		SDL_DestroyWindow(sdlWindow->sdlWindow);
		dsRenderer_restoreGlobalState(application->renderer);
		sdlWindow->sdlWindow = NULL;
	}

#if DS_APPLICATION_HAS_WAYLAND_COLOR_MANAGER
	dsWaylandColorManagerSurface_destroy(sdlWindow->waylandColorManagerSurface);
	sdlWindow->waylandColorManagerSurface = NULL;
#endif
}

bool dsSDLWindow_createSurfaceInternal(dsWindow* window)
{
	dsSDLWindow* sdlWindow = (dsSDLWindow*)window;
	dsApplication* application = window->application;
	dsRenderer_restoreGlobalState(application->renderer);

	void* displayHandle;
	void* windowHandle;
	if (!dsSDLWindow_getWindowHandle(
			&displayHandle, &windowHandle, application, sdlWindow->sdlWindow))
	{
		DS_LOG_ERROR(DS_APPLICATION_SDL_LOG_TAG, "Unsupported video driver.");
		errno = EPERM;
		return false;
	}

	int pixelWidth, pixelHeight;
	SDL_GetWindowSizeInPixels(sdlWindow->sdlWindow, &pixelWidth, &pixelHeight);

	window->surface = dsRenderSurface_create(application->renderer, window->allocator,
		sdlWindow->surfaceName, displayHandle, windowHandle, dsRenderSurfaceType_Window,
		sdlWindow->renderSurfaceUsage, window->colorType, pixelWidth, pixelHeight);

	if (window->surface)
	{
		const dsRenderSurface* surface = window->surface;
		sdlWindow->curSurfaceWidth = surface->width;
		sdlWindow->curSurfaceHeight = surface->height;
		sdlWindow->curSurfaceRotation = surface->rotation;
		sdlWindow->curSurfaceSamples = surface->samples;
		sdlWindow->curSurfaceColorFormat = surface->colorFormat;
		sdlWindow->curSurfaceColorSpace = surface->colorSpace;
		sdlWindow->curSurfaceDepthStencilFormat = surface->depthStencilFormat;
	}

#if DS_APPLE
	dsSDLWindow_releaseUsableWindowHandle(windowHandle);
#endif

	return window->surface != NULL;
}

dsWindow* dsSDLWindow_create(dsApplication* application, dsAllocator* allocator,
	const char* title, const char* surfaceName, const dsWindowInitPosition* position,
	uint32_t width, uint32_t height, dsWindowFlags flags, dsRenderSurfaceUsage renderSurfaceUsage,
	dsRenderSurfaceColorType colorType)
{
	if (!allocator->freeFunc)
	{
		DS_LOG_ERROR(DS_APPLICATION_SDL_LOG_TAG,
			"Window allocator must support freeing memory.");
		errno = EINVAL;
		return NULL;
	}

	if (!surfaceName)
		surfaceName = title;
	size_t surfaceNameLen = strlen(surfaceName) + 1;

	size_t fullSize = sizeof(dsSDLWindow);
	if (!dsAddAlignedSize(&fullSize, surfaceNameLen, DS_ALLOC_ALIGNMENT))
		return NULL;

	void* buffer = dsAllocator_alloc(allocator, fullSize);
	if (!buffer)
		return NULL;

	// Add managed color space flag if the Wayland color manager is used.
#if DS_APPLICATION_HAS_WAYLAND_COLOR_MANAGER
	dsSDLApplication* sdlApplication = (dsSDLApplication*)application;
	if (sdlApplication->waylandColorManager)
		renderSurfaceUsage |= dsRenderSurfaceUsage_ManagedColorSpace;
#endif

	dsBufferAllocator bufferAlloc;
	DS_VERIFY(dsBufferAllocator_initialize(&bufferAlloc, buffer, fullSize));

	dsSDLWindow* window = DS_ALLOCATE_OBJECT(&bufferAlloc, dsSDLWindow);
	DS_ASSERT(window);

	// Maintain our own copy of the title so it remains if the SDL window needs to be re-created.
	// This needs to be a separate allocation as it can be changed later.
	size_t titleLen = strlen(title) + 1;
	char* titleCopy = DS_ALLOCATE_OBJECT_ARRAY(allocator, char, titleLen);
	if (!titleCopy)
	{
		DS_VERIFY(dsAllocator_free(allocator, window));
		return NULL;
	}
	memcpy(titleCopy, title, titleLen);

	memset(window, 0, sizeof(dsSDLWindow));
	dsWindow* baseWindow = (dsWindow*)window;
	baseWindow->application = application;
	baseWindow->allocator = allocator;
	baseWindow->title = titleCopy;
	baseWindow->flags = flags & ~dsWindowFlags_InitOnlyMask;
	baseWindow->colorType = colorType;

	dsVector2i sdlPosition;
	baseWindow->style = getSDLPosition(&sdlPosition, position, application->primaryDisplay);

	window->curSurfaceWidth = 0;
	window->curSurfaceHeight = 0;
	window->curSurfaceRotation = dsRenderSurfaceRotation_0;
	window->renderSurfaceUsage = renderSurfaceUsage;

	char* surfaceNameCopy = DS_ALLOCATE_OBJECT_ARRAY(&bufferAlloc, char, surfaceNameLen);
	DS_ASSERT(surfaceNameCopy);
	memcpy(surfaceNameCopy, surfaceName, surfaceNameLen);
	window->surfaceName = surfaceNameCopy;

	// Remaining members are set when creating components. Use original flags to include init-only
	// flags.
	if (!dsSDLWindow_createComponents(baseWindow, &sdlPosition, width, height, flags))
	{
		DS_VERIFY(dsAllocator_free(allocator, window));
		DS_VERIFY(dsAllocator_free(allocator, titleCopy));
		return NULL;
	}

	return baseWindow;
}

bool dsSDLWindow_createSurface(dsApplication* application, dsWindow* window)
{
	DS_UNUSED(application);
	return window->surface || dsSDLWindow_createSurfaceInternal(window);
}

bool dsSDLWindow_supportsFormat(const dsApplication* application, const dsWindow* window,
	const dsRenderSurfaceHint* formatHint, uint32_t samples)
{
	const dsRenderer* renderer = application->renderer;
	const dsSDLWindow* sdlWindow = (const dsSDLWindow*)window;
	void* displayHandle;
	void* windowHandle;
	if (!dsSDLWindow_getWindowHandle(
			&displayHandle, &windowHandle, application, sdlWindow->sdlWindow))
	{
		return false;
	}

	return dsRenderSurface_handleSupportsFormat(
		renderer, displayHandle, windowHandle, dsRenderSurfaceType_Window, formatHint, samples) > 0;
}

bool dsSDLWindow_setColorType(
	dsApplication* application, dsWindow* window, dsRenderSurfaceColorType colorType)
{
	const dsRenderer* renderer = application->renderer;
	const dsSDLWindow* sdlWindow = (const dsSDLWindow*)window;

	if (!renderer->dynamicRenderSurfaceFormats)
	{
		// As of right now, the only renderer implementation that doesn't support dynamic render
		// surface formats (OpenGL) also doesn't support HDR, so no point in implementing the logic
		// to destroy and re-create the render surface.
		DS_LOG_ERROR(DS_APPLICATION_SDL_LOG_TAG, "Setting color type currently not supported for "
			"targets without dynamic render surface formats.");
		errno = EPERM;
		return false;
	}

	if (window->surface)
	{
		if (!dsRenderSurface_setColorType(window->surface, colorType))
			return false;

		window->colorType = colorType;
		return true;
	}

	dsRenderSurfaceHint formatHint;
	if (!dsRenderSurfaceHint_fromColorType(&formatHint, renderer, colorType))
		return false;

	void* displayHandle;
	void* windowHandle;
	if (!dsSDLWindow_getWindowHandle(
			&displayHandle, &windowHandle, application, sdlWindow->sdlWindow))
	{
		DS_LOG_ERROR(DS_APPLICATION_SDL_LOG_TAG, "Unsupported video driver.");
		errno = EPERM;
		return false;
	}

	// Purposefully don't check against the speicifc window handle as the location etc. may
	// change before final creation.
	if (!dsRenderSurface_isHandleSupported(
			renderer, displayHandle, NULL, dsRenderSurfaceType_Window, colorType))
	{
		DS_LOG_ERROR(DS_APPLICATION_SDL_LOG_TAG, "Color type not supported on current target.");
		errno = EPERM;
		return false;
	}

	window->colorType = colorType;
	return true;
}

dsWindow* dsSDLWindow_getFocusWindow(const dsApplication* application)
{
	SDL_Window* sdlWindow = SDL_GetGrabbedWindow();
	if (!sdlWindow)
		sdlWindow = SDL_GetKeyboardFocus();
	if (!sdlWindow)
		return NULL;

	for (uint32_t i = 0; i < application->windowCount; ++i)
	{
		dsWindow* window = application->windows[i];
		if (((dsSDLWindow*)window)->sdlWindow == sdlWindow)
			return window;
	}

	return NULL;
}

bool dsSDLWindow_setTitle(dsApplication* application, dsWindow* window, const char* title)
{
	DS_UNUSED(application);
	if (strcmp(window->title, title) == 0)
		return true;

	SDL_SetWindowTitle(((dsSDLWindow*)window)->sdlWindow, title);

	size_t titleLen = strlen(title) + 1;
	char* titleCopy = DS_ALLOCATE_OBJECT_ARRAY(window->allocator, char, titleLen);
	if (!titleCopy)
		return false;

	memcpy(titleCopy, title, titleLen);
	DS_VERIFY(dsAllocator_free(window->allocator, (void*)window->title));
	window->title = titleCopy;
	return true;
}

bool dsSDLWindow_setDisplayMode(
	dsApplication* application, dsWindow* window, const dsDisplayMode* displayMode)
{
	if (!dsSDLWindow_setSDLDisplayMode(application, window, displayMode))
		return false;

	window->displayMode = *displayMode;
	return true;
}

bool dsSDLWindow_resize(
	dsApplication* application, dsWindow* window, uint32_t width, uint32_t height)
{
	DS_UNUSED(application);
	SDL_SetWindowSize(((dsSDLWindow*)window)->sdlWindow, width, height);
	return true;
}

bool dsSDLWindow_setStyle(dsApplication* application, dsWindow* window, dsWindowStyle style)
{
	if (!dsSDLWindow_setSDLDisplayMode(application, window, &window->displayMode))
		return false;

	if (!SDL_SetWindowFullscreen(((dsSDLWindow*)window)->sdlWindow, style != dsWindowStyle_Normal))
	{
		DS_LOG_ERROR_F(
			DS_APPLICATION_SDL_LOG_TAG, "Couldn't set window display style: %s", SDL_GetError());
		errno = EPERM;
		return false;
	}

	// Wait until next update to pick up the change in window style.
	return true;
}

bool dsSDLWindow_setPosition(
	dsApplication* application, dsWindow* window, const dsVector2i* position)
{
	DS_UNUSED(application);
	int x, y;
	if (position)
	{
		x = position->x;
		y = position->y;
	}
	else
		x = y = SDL_WINDOWPOS_UNDEFINED;
	SDL_SetWindowPosition(((dsSDLWindow*)window)->sdlWindow, x, y);
	return true;
}

bool dsSDLWindow_center(dsApplication* application, dsWindow* window, const dsDisplayInfo* display)
{
	if (!display)
		display = application->primaryDisplay;

	int position;
	if (display)
		position = SDL_WINDOWPOS_CENTERED_DISPLAY((uint32_t)display->id);
	else
		position = SDL_WINDOWPOS_CENTERED;
	SDL_SetWindowPosition(((dsSDLWindow*)window)->sdlWindow, position, position);
	return true;
}

bool dsSDLWindow_setHidden(dsApplication* application, dsWindow* window, bool hidden)
{
	DS_UNUSED(application);
	if (hidden)
		SDL_HideWindow(((dsSDLWindow*)window)->sdlWindow);
	else
		SDL_ShowWindow(((dsSDLWindow*)window)->sdlWindow);
	return true;
}

bool dsSDLWindow_minimize(dsApplication* application, dsWindow* window)
{
	DS_UNUSED(application);
	SDL_MinimizeWindow(((dsSDLWindow*)window)->sdlWindow);
	return true;
}

bool dsSDLWindow_maximize(dsApplication* application, dsWindow* window)
{
	DS_UNUSED(application);
	SDL_MaximizeWindow(((dsSDLWindow*)window)->sdlWindow);
	return true;
}

bool dsSDLWindow_restore(dsApplication* application, dsWindow* window)
{
	DS_UNUSED(application);
	SDL_RestoreWindow(((dsSDLWindow*)window)->sdlWindow);
	return true;
}

bool dsSDLWindow_setGrabbedInput(dsApplication* application, dsWindow* window, bool grab)
{
	DS_UNUSED(application);
	SDL_SetWindowMouseGrab(((dsSDLWindow*)window)->sdlWindow, grab);
	if (grab)
		window->flags |= dsWindowFlags_GrabInput;
	else
		window->flags &= ~dsWindowFlags_GrabInput;
	return true;
}

bool dsSDLWindow_setResizable(dsApplication* application, dsWindow* window, bool resizable)
{
	DS_UNUSED(application);
	SDL_SetWindowResizable(((dsSDLWindow*)window)->sdlWindow, resizable);
	if (resizable)
		window->flags |= dsWindowFlags_Resizable;
	else
		window->flags &= ~dsWindowFlags_Resizable;
	return true;
}

bool dsSDLWindow_raise(dsApplication* application, dsWindow* window)
{
	DS_UNUSED(application);
	SDL_RaiseWindow(((dsSDLWindow*)window)->sdlWindow);
	return true;
}

bool dsSDLWindow_beginTextInput(dsApplication* application, dsWindow* window,
	dsWindowTextInputType inputType, dsWindowTextInputFlags inputFlags)
{
	DS_UNUSED(application);

	SDL_PropertiesID textProps = SDL_CreateProperties();
	bool success = false;
	if (textProps)
	{
		if (inputFlags & dsWindowTextInputFlags_Password)
		{
			if (inputType == dsWindowTextInputType_Number)
			{
				SDL_SetNumberProperty(textProps, SDL_PROP_TEXTINPUT_TYPE_NUMBER,
					SDL_TEXTINPUT_TYPE_NUMBER_PASSWORD_HIDDEN);
			}
			else
			{
				SDL_SetNumberProperty(textProps, SDL_PROP_TEXTINPUT_TYPE_NUMBER,
					SDL_TEXTINPUT_TYPE_TEXT_PASSWORD_HIDDEN);
			}
		}
		else
		{
			switch (inputType)
			{
				case dsWindowTextInputType_Default:
				case dsWindowTextInputType_Sentence:
				case dsWindowTextInputType_AllCaps:
					SDL_SetNumberProperty(
						textProps, SDL_PROP_TEXTINPUT_TYPE_NUMBER, SDL_TEXTINPUT_TYPE_TEXT);
					break;
				case dsWindowTextInputType_Name:
					SDL_SetNumberProperty(
						textProps, SDL_PROP_TEXTINPUT_TYPE_NUMBER, SDL_TEXTINPUT_TYPE_TEXT_NAME);
					break;
				case dsWindowTextInputType_Email:
					SDL_SetNumberProperty(
						textProps, SDL_PROP_TEXTINPUT_TYPE_NUMBER, SDL_TEXTINPUT_TYPE_TEXT_EMAIL);
					break;
				case dsWindowTextInputType_Number:
					SDL_SetNumberProperty(
						textProps, SDL_PROP_TEXTINPUT_TYPE_NUMBER, SDL_TEXTINPUT_TYPE_NUMBER);
					break;
			}
		}

		switch (inputType)
		{
			case dsWindowTextInputType_Default:
			case dsWindowTextInputType_Number:
			case dsWindowTextInputType_Email:
				SDL_SetNumberProperty(
					textProps, SDL_PROP_TEXTINPUT_CAPITALIZATION_NUMBER, SDL_CAPITALIZE_NONE);
				break;
			case dsWindowTextInputType_Name:
				SDL_SetNumberProperty(
					textProps, SDL_PROP_TEXTINPUT_CAPITALIZATION_NUMBER, SDL_CAPITALIZE_WORDS);
				break;
			case dsWindowTextInputType_Sentence:
				SDL_SetNumberProperty(
					textProps, SDL_PROP_TEXTINPUT_CAPITALIZATION_NUMBER, SDL_CAPITALIZE_SENTENCES);
				break;
			case dsWindowTextInputType_AllCaps:
				SDL_SetNumberProperty(
					textProps, SDL_PROP_TEXTINPUT_CAPITALIZATION_NUMBER, SDL_CAPITALIZE_LETTERS);
				break;
		}
		SDL_SetBooleanProperty(textProps, SDL_PROP_TEXTINPUT_AUTOCORRECT_BOOLEAN,
			(inputFlags & dsWindowTextInputFlags_Autocorrect) != 0);
		SDL_SetBooleanProperty(textProps, SDL_PROP_TEXTINPUT_MULTILINE_BOOLEAN,
			(inputFlags & dsWindowTextInputFlags_Multiline) != 0);
		success = SDL_StartTextInputWithProperties(((dsSDLWindow*)window)->sdlWindow, textProps);
		SDL_DestroyProperties(textProps);
	}

	if (!success)
	{
		DS_LOG_ERROR_F(DS_APPLICATION_SDL_LOG_TAG, "Couldn't start text input: %s", SDL_GetError());
		errno = EPERM;
		return false;
	}

	return true;
}

bool dsSDLWindow_endTextInput(dsApplication* application, dsWindow* window)
{
	DS_UNUSED(application);
	SDL_StopTextInput(((dsSDLWindow*)window)->sdlWindow);
	return true;
}

bool dsSDLWindow_setTextInputArea(dsApplication* application, dsWindow* window,
	const dsAlignedBox2i* bounds, uint32_t cursorOffset)
{
	DS_UNUSED(application);
	SDL_Rect rect = {bounds->min.x, bounds->min.y, bounds->max.x -bounds->max.x,
		bounds->max.y - bounds->min.y};
	SDL_SetTextInputArea(((dsSDLWindow*)window)->sdlWindow, &rect, cursorOffset);
	return true;
}

bool dsSDLWindow_destroy(dsApplication* application, dsWindow* window)
{
	DS_UNUSED(application);
	dsSDLWindow* sdlWindow = (dsSDLWindow*)window;
	if (!dsRenderSurface_destroy(window->surface))
		return false;

	if (sdlWindow->sdlWindow)
		SDL_DestroyWindow(sdlWindow->sdlWindow);

	// Handle cases like OpenGL where the window could be globally bound.
	dsRenderer_restoreGlobalState(application->renderer);

	if (window->destroyDrawUserDataFunc)
		window->destroyDrawUserDataFunc(window->drawUserData);
	if (window->destroyCloseUserDataFunc)
		window->destroyCloseUserDataFunc(window->closeUserData);

#if DS_APPLICATION_HAS_WAYLAND_COLOR_MANAGER
	dsWaylandColorManagerSurface_destroy(sdlWindow->waylandColorManagerSurface);
#endif

	DS_VERIFY(dsAllocator_free(window->allocator, (void*)window->title));
	DS_VERIFY(dsAllocator_free(window->allocator, window));
	return true;
}
