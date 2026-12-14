/*
 * Copyright 2023-2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 *
 * Licensed to the Apache Software Foundation (ASF) under one
 * or more contributor license agreements.  See the NOTICE file
 * distributed with this work for additional information
 * regarding copyright ownership.  The ASF licenses this file
 * to you under the Apache License, Version 2.0 (the
 * "License"); you may not use this file except in compliance
 * with the License.  You may obtain a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing,
 * software distributed under the License is distributed on an
 * "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
 * KIND, either express or implied.  See the License for the
 * specific language governing permissions and limitations
 * under the License.
 */

package org.nopeforge.nopegl

import android.content.Context
import android.view.Surface
import org.nopeforge.Nope
import java.nio.ByteBuffer

class NGLContext {
    private var nativePtr: Long

    val nativeHandle: Long
        get() = nativePtr

    private var captureBuffer: ByteBuffer? = null

    init {
        nativePtr = nativeCreate()
        if (nativePtr == 0L)
            throw OutOfMemoryError()
    }

    fun configure(config: NGLConfig): Int {
        val ret = nativeConfigure(nativePtr, config)
        if (ret >= 0) {
            captureBuffer = config.captureBuffer
        }
        return ret
    }

    fun resize(width: Int, height: Int): Int {
        return nativeResize(nativePtr, width, height)
    }

    fun setScene(scene: NGLScene): Int {
        return nativeSetScene(nativePtr, scene.nativePtr)
    }

    fun resetScene(clear: Boolean = true): Int {
        return nativeResetScene(nativePtr, clear)
    }

    fun draw(time: Double): Int {
        return nativeDraw(nativePtr, time)
    }

    fun needsRedraw(): Boolean {
        return nativeNeedsRedraw(nativePtr)
    }

    fun setLoopRange(start: Double, end: Double): Int {
        return nativeSetLoopRange(nativePtr, start, end)
    }

    fun releaseDetachedResources(): Int {
        return nativeReleaseDetachedResources(nativePtr)
    }

    fun getGpuCtx(): Long {
        return nativeGetGpuCtx(nativePtr)
    }

    fun setCaptureBuffer(buffer: ByteBuffer): Int {
        val ret = nativeSetCaptureBuffer(nativePtr, buffer)
        if (ret >= 0) {
            captureBuffer = buffer
        }
        return ret
    }

    fun getNodesAtPoint(point: android.graphics.PointF): List<NGLNode> {
        val pointers = nativeNodesAtPoint(nativePtr, point.x, point.y)
            ?.toList()
            .orEmpty()
        return pointers.map { pointer -> NGLNode(pointer, false) }
    }

    fun release() {
        if (nativePtr != 0L) {
            nativePtr = nativeRelease(nativePtr)
            if (nativePtr == 0L) {
                captureBuffer = null
            }
        }
    }

    companion object {
        private var logger: NGLLogger? = null

        init {
            Nope.load()
        }

        @JvmStatic
        val versionMajor: Int = nativeGetVersionMajor()

        @JvmStatic
        val versionMinor: Int = nativeGetVersionMinor()

        @JvmStatic
        val versionMicro: Int = nativeGetVersionMicro()

        @JvmStatic
        val version: String = "$versionMajor.$versionMinor.$versionMicro"

        @JvmStatic
        @Deprecated(
            "Use init(context: Context?) instead. To handle logging use NGLLogger",
            ReplaceWith("init(context, logLevel, { level, tag, message ->  })")
        )
        fun init(
            context: Context?,
            logLevel: String = "info"
        ) {
            nativeSetLogLevel(logLevel)
            context?.let { Nope.init(it) }
        }

        @JvmStatic
        fun init(
            context: Context?,
            level: LogLevel,
            onLog: (level: LogLevel, tag: String, message: String) -> Unit,
        ) {
            context?.let { Nope.init(it) }
            logger?.release()
            logger = NGLLogger(level, onLog)
        }

        fun release() {
            logger?.release()
            logger = null
        }

        @JvmStatic
        fun createNativeWindow(surface: Surface?): Long {
            return nativeCreateNativeWindow(surface)
        }

        @JvmStatic
        fun releaseNativeWindow(nativePtr: Long) {
            nativeReleaseNativeWindow(nativePtr)
        }

        @JvmStatic
        private external fun nativeSetLogLevel(logLevel: String)

        @JvmStatic
        private external fun nativeGetVersionMajor(): Int

        @JvmStatic
        private external fun nativeGetVersionMinor(): Int

        @JvmStatic
        private external fun nativeGetVersionMicro(): Int

        @JvmStatic
        private external fun nativeCreateNativeWindow(surface: Any?): Long

        @JvmStatic
        private external fun nativeReleaseNativeWindow(nativePtr: Long)
    }

    /* Scene */
    private external fun nativeSetScene(nativePtr: Long, sceneNativePtr: Long): Int
    private external fun nativeResetScene(nativePtr: Long, clear: Boolean): Int

    /* Context */
    private external fun nativeCreate(): Long
    private external fun nativeConfigure(nativePtr: Long, config: NGLConfig): Int
    private external fun nativeResize(nativePtr: Long, width: Int, height: Int): Int
    private external fun nativeDraw(nativePtr: Long, time: Double): Int
    private external fun nativeNeedsRedraw(nativePtr: Long): Boolean
    private external fun nativeSetLoopRange(nativePtr: Long, start: Double, end: Double): Int
    private external fun nativeReleaseDetachedResources(nativePtr: Long): Int
    private external fun nativeGetGpuCtx(nativePtr: Long): Long

    private external fun nativeSetCaptureBuffer(nativePtr: Long, buffer: ByteBuffer): Int
    private external fun nativeRelease(nativePtr: Long): Long
    private external fun nativeNodesAtPoint(nativePtr: Long, x: Float, y: Float): LongArray?
}
