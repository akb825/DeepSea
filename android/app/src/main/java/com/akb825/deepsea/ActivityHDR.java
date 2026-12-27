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

package com.akb825.deepsea;

import android.app.Activity;
import android.content.pm.ActivityInfo;
import android.os.Build;
import android.view.Display;
import android.view.Window;

import java.util.concurrent.ForkJoinPool;
import java.util.function.Consumer;

class ActivityHDR
{
	public ActivityHDR(long nativePtr, Activity activity)
	{
		m_nativePtr = nativePtr;
		m_activity = activity;
		if (Build.VERSION.SDK_INT >= 34)
		{
			m_display = activity.getDisplay();
			if (m_display == null)
				m_listener = null;
			else
			{
				m_listener = new Listener();
				m_display.registerHdrSdrRatioChangedListener(ForkJoinPool.commonPool(), m_listener);
			}
		}
		else
		{
			m_display = null;
			m_listener = null;
		}
	}

	public float getHDRHeadroom()
	{
		if (Build.VERSION.SDK_INT >= 34 && m_display != null)
			return m_display.getHdrSdrRatio();
		return 1.0f;
	}

	public void setHDREnabled(boolean enabled)
	{
		if (Build.VERSION.SDK_INT >= 26 && m_activity != null)
		{
			int colorMode = enabled ? ActivityInfo.COLOR_MODE_HDR : ActivityInfo.COLOR_MODE_DEFAULT;
			Window window = m_activity.getWindow();
			m_activity.runOnUiThread(() -> window.setColorMode(colorMode));
		}
	}

	public void finished()
	{
		m_activity = null;
		if (Build.VERSION.SDK_INT >= 34 && m_listener != null)
		{
			m_display.unregisterHdrSdrRatioChangedListener(m_listener);
			m_display = null;
			m_listener = null;
		}
	}

	private native void notifyHDRHeadroomChanged(long nativePtr, float headroom);

	private class Listener implements Consumer<Display>
	{
		public void accept(Display display)
		{
			if (Build.VERSION.SDK_INT >= 34)
				notifyHDRHeadroomChanged(m_nativePtr, display.getHdrSdrRatio());
		}
	}

	private long m_nativePtr;
	private Activity m_activity;
	private Display m_display;
	private Listener m_listener;
}
