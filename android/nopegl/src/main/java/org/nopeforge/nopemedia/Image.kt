/*
 * Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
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

import android.graphics.Bitmap
import android.graphics.ColorSpace
import android.net.Uri
import java.io.IOException
import java.io.OutputStream
import org.nopeforge.Nope

object Image {
    init {
        Nope.load()
    }

    enum class Filter(internal val nativeId: Int) {
        BILINEAR(1),
        BICUBIC(2),
        AREA(3),
        LANCZOS(0),
    }

    enum class Format(internal val nativeId: Int) {
        PNG(0),
        JPEG(1),
    }

    @JvmStatic
    @JvmOverloads
    fun decode(uri: Uri, bitmap: Bitmap, filter: Filter = Filter.LANCZOS) {
        require(bitmap.config == Bitmap.Config.ARGB_8888) { "Unsupported bitmap config: ${bitmap.config}" }
        require(bitmap.isMutable) { "The bitmap is immutable" }
        require(!bitmap.isRecycled) { "The bitmap is recycled" }
        val ret = nativeDecode(uri.toString(), bitmap, alphaMode(bitmap), filter.nativeId)
        if (ret < 0)
            throw IOException("Unable to decode $uri into ${bitmap.width}x${bitmap.height}: error $ret")
    }

    @JvmStatic
    fun encode(bitmap: Bitmap, format: Format, output: OutputStream) {
        require(bitmap.config == Bitmap.Config.ARGB_8888) { "Unsupported bitmap config: ${bitmap.config}" }
        require(!bitmap.isRecycled) { "The bitmap is recycled" }
        val (primaries, transfer) = when (bitmap.colorSpace) {
            ColorSpace.get(ColorSpace.Named.SRGB) -> BT709 to SRGB_TRANSFER
            ColorSpace.get(ColorSpace.Named.DISPLAY_P3) -> P3_D65 to SRGB_TRANSFER
            else -> UNSPECIFIED to UNSPECIFIED
        }
        val data = nativeEncode(bitmap, alphaMode(bitmap), format.nativeId, primaries, transfer)
            ?: throw IOException("Unable to encode a ${bitmap.width}x${bitmap.height} image as $format")
        output.write(data)
    }

    @JvmStatic
    @JvmOverloads
    fun resize(uri: Uri, width: Int, height: Int, output: OutputStream, filter: Filter = Filter.LANCZOS): Format {
        require(width > 0 && height > 0) { "Invalid image size: ${width}x$height" }
        val format = IntArray(1)
        val data = nativeResize(uri.toString(), width, height, filter.nativeId, format)
            ?: throw IOException("Unable to resize $uri to ${width}x$height")
        output.write(data)
        return Format.entries.first { it.nativeId == format[0] }
    }

    private fun alphaMode(bitmap: Bitmap): Int = when {
        !bitmap.hasAlpha() -> ALPHA_OPAQUE
        bitmap.isPremultiplied -> ALPHA_PREMULTIPLIED
        else -> ALPHA_STRAIGHT
    }

    private const val ALPHA_STRAIGHT = 0
    private const val ALPHA_PREMULTIPLIED = 1
    private const val ALPHA_OPAQUE = 2

    private const val BT709 = 1
    private const val UNSPECIFIED = 2
    private const val P3_D65 = 12
    private const val SRGB_TRANSFER = 13

    @JvmStatic
    private external fun nativeResize(url: String, width: Int, height: Int, filter: Int, format: IntArray): ByteArray?

    @JvmStatic
    private external fun nativeDecode(url: String, bitmap: Bitmap, alphaMode: Int, filter: Int): Int

    @JvmStatic
    private external fun nativeEncode(bitmap: Bitmap, alphaMode: Int, format: Int, primaries: Int, transfer: Int): ByteArray?
}
