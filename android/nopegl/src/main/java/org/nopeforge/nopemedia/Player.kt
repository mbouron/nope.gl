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

package org.nopeforge.nopemedia

import android.net.Uri
import android.os.Handler
import android.os.HandlerThread
import android.os.Looper
import android.util.Log
import android.view.Surface
import org.nopeforge.Nope
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

class Player(
    private val uri: Uri,
    private val surface: Surface,
    private val onError: ((Exception) -> Unit)? = null,
) : AutoCloseable {
    private val lock = Any()
    var currentTime: Double = Double.MIN_VALUE
        get() = synchronized(lock) { field }
        private set

    private var nativePtr = 0L

    private var failed = false
    private var released = false
    private val pendingDraws = mutableSetOf<CountDownLatch>()

    private val releaseLatch = CountDownLatch(1)

    private val handlerThread = HandlerThread("Player-${uri.hashCode()}").apply { start() }
    private val handler = Handler(handlerThread.looper) { message ->
        when (message.what) {
            MSG_INIT -> onInit()
            MSG_START -> onStart()
            MSG_SEEK -> onSeek(message.obj as Double)
            MSG_DRAW -> {
                val (time, latch) = message.obj as Pair<*, *>
                onDraw(time as Double, latch as CountDownLatch?)
            }
            MSG_STOP -> onStop()
            MSG_RELEASE -> onRelease()
        }
        true
    }

    init {
        send(MSG_INIT)
    }

    fun stop() {
        synchronized(lock) {
            handler.removeMessages(MSG_START)
            handler.removeMessages(MSG_SEEK)
            dropPendingDraws()
            send(MSG_STOP)
        }
    }

    fun start() {
        send(MSG_START)
    }

    fun seek(time: Double) {
        synchronized(lock) {
            handler.removeMessages(MSG_SEEK)
            dropPendingDraws()
            send(MSG_SEEK, time)
        }
    }

    fun draw(time: Double, blocking: Boolean) {
        val latch = if (blocking) CountDownLatch(1) else null
        synchronized(lock) {
            if (failed)
                return
            latch?.let { pendingDraws += it }
            if (!send(MSG_DRAW, Pair(time, latch))) {
                latch?.let { pendingDraws -= it }
                return
            }
        }
        latch?.await(DRAW_TIMEOUT_IN_MS, TimeUnit.MILLISECONDS)
    }

    fun release() {
        val onPlayerThread = Looper.myLooper() == handler.looper
        synchronized(lock) {
            if (!released) {
                released = true
                handler.removeCallbacksAndMessages(null)
                dropPendingDraws()
                if (!onPlayerThread && !handler.sendMessageAtFrontOfQueue(handler.obtainMessage(MSG_RELEASE)))
                    releaseLatch.countDown()
            }
        }
        if (onPlayerThread)
            onRelease()
        else
            releaseLatch.await()
    }

    override fun close() = release()

    private fun send(what: Int, obj: Any? = null): Boolean = synchronized(lock) {
        !released && handler.sendMessage(handler.obtainMessage(what, obj))
    }

    private fun dropPendingDraws() {
        handler.removeMessages(MSG_DRAW)
        pendingDraws.forEach { it.countDown() }
        pendingDraws.clear()
    }

    private val isReady: Boolean
        get() = nativePtr != 0L && !synchronized(lock) { failed }

    private fun fail(message: String) {
        Log.e(TAG, message)
        synchronized(lock) {
            failed = true
            dropPendingDraws()
        }
        onError?.invoke(IllegalStateException(message))
    }

    private fun onInit() {
        val ptr = nativeCreate()
        if (ptr == 0L) {
            fail("Failed to allocate player")
            return
        }
        val ret = nativeInit(ptr, uri.toString(), surface)
        if (ret < 0) {
            nativeRelease(ptr)
            fail("Failed to initialize player (error $ret)")
            return
        }
        nativePtr = ptr
    }

    private fun onStop() {
        if (isReady)
            nativeStop(nativePtr)
    }

    private fun onStart() {
        if (!isReady)
            return
        val ret = nativeStart(nativePtr)
        if (ret < 0)
            fail("Failed to start player (error $ret)")
    }

    private fun onSeek(position: Double) {
        if (!isReady)
            return
        val ret = nativeSeek(nativePtr, position)
        if (ret < 0)
            Log.w(TAG, "Failed to seek to $position (error $ret)")
    }

    private fun onDraw(time: Double, latch: CountDownLatch?) {
        latch?.let { synchronized(lock) { pendingDraws -= it } }
        try {
            if (isReady && nativeDraw(nativePtr, time) == 0) {
                synchronized(lock) {
                    currentTime = time
                }
            }
        } finally {
            latch?.countDown()
        }
    }

    private fun onRelease() {
        if (nativePtr != 0L) {
            nativeRelease(nativePtr)
            nativePtr = 0L
        }
        handlerThread.quit()
        releaseLatch.countDown()
    }

    private external fun nativeCreate(): Long
    private external fun nativeInit(ptr: Long, url: String, surface: Surface): Int
    private external fun nativeStop(ptr: Long)
    private external fun nativeStart(ptr: Long): Int
    private external fun nativeSeek(ptr: Long, position: Double): Int
    private external fun nativeDraw(ptr: Long, time: Double): Int
    private external fun nativeRelease(ptr: Long)

    companion object {
        init {
            Nope.load()
        }

        private const val TAG = "Player"
        private const val MSG_INIT = 0x01
        private const val MSG_START = 0x02
        private const val MSG_SEEK = 0x03
        private const val MSG_DRAW = 0x04
        private const val MSG_STOP = 0x05
        private const val MSG_RELEASE = 0x06
        private const val DRAW_TIMEOUT_IN_MS = 1000L
    }
}
