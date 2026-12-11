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

    /**
     * Decodes into [bitmap] and updates its color space to sRGB, Display P3,
     * or BT.709 primaries with a gamma 2.2 transfer function.
     * Missing color tags default to sRGB. Unsupported color spaces also fall back
     * to sRGB without converting pixels, so their colors may be inaccurate.
     * A failed decode may overwrite the bitmap's pixels before reporting the error.
     */
    @JvmStatic
    @JvmOverloads
    fun decode(uri: Uri, bitmap: Bitmap, filter: Filter = Filter.LANCZOS) {
        require(bitmap.config == Bitmap.Config.ARGB_8888) { "Unsupported bitmap config: ${bitmap.config}" }
        require(bitmap.isMutable) { "The bitmap is immutable" }
        require(!bitmap.isRecycled) { "The bitmap is recycled" }
        val color = IntArray(2)
        val ret = nativeDecode(uri.toString(), bitmap, alphaMode(bitmap), filter.nativeId, color)
        if (ret < 0)
            throw IOException("Unable to decode $uri into ${bitmap.width}x${bitmap.height}: error $ret")
        val primaries = if (color[0] == UNSPECIFIED) BT709 else color[0]
        val transfer = if (color[1] == UNSPECIFIED) SRGB_TRANSFER else color[1]
        val colorSpace = when {
            transfer == SRGB_TRANSFER && primaries == BT709 -> ColorSpace.get(ColorSpace.Named.SRGB)
            transfer == SRGB_TRANSFER && primaries == P3_D65 -> ColorSpace.get(ColorSpace.Named.DISPLAY_P3)
            transfer == GAMMA22_TRANSFER && primaries == BT709 -> bt709Gamma22
            else -> ColorSpace.get(ColorSpace.Named.SRGB)
        }
        bitmap.setColorSpace(colorSpace)
    }

    /** Encodes an sRGB or Display P3 bitmap; other color spaces throw [IllegalArgumentException]. */
    @JvmStatic
    fun encode(bitmap: Bitmap, format: Format, output: OutputStream) {
        require(bitmap.config == Bitmap.Config.ARGB_8888) { "Unsupported bitmap config: ${bitmap.config}" }
        require(!bitmap.isRecycled) { "The bitmap is recycled" }
        val (primaries, transfer) = when (bitmap.colorSpace) {
            ColorSpace.get(ColorSpace.Named.SRGB) -> BT709 to SRGB_TRANSFER
            ColorSpace.get(ColorSpace.Named.DISPLAY_P3) -> P3_D65 to SRGB_TRANSFER
            else -> throw IllegalArgumentException("Unsupported bitmap color space: ${bitmap.colorSpace}")
        }
        val data = nativeEncode(bitmap, alphaMode(bitmap), format.nativeId, primaries, transfer)
            ?: throw IOException("Unable to encode a ${bitmap.width}x${bitmap.height} image as $format")
        output.write(data)
    }

    /**
     * Writes the image to [output] in the requested [format].
     * [width] and [height] are the output dimensions in pixels after
     * applying the orientation. JPEG discards alpha.
     *
     * @throws IOException if the image cannot be resized or written.
     */
    @JvmStatic
    @JvmOverloads
    fun resize(uri: Uri, width: Int, height: Int, format: Format, output: OutputStream, filter: Filter = Filter.LANCZOS) {
        require(width > 0 && height > 0) { "Invalid image size: ${width}x$height" }
        val data = nativeResize(uri.toString(), width, height, filter.nativeId, format.nativeId)
            ?: throw IOException("Unable to resize $uri to ${width}x$height as $format")
        output.write(data)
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
    private const val GAMMA22_TRANSFER = 4
    private const val SRGB_TRANSFER = 13

    private val bt709Gamma22 = (ColorSpace.get(ColorSpace.Named.SRGB) as ColorSpace.Rgb).let {
        ColorSpace.Rgb("BT.709 gamma 2.2", it.primaries, it.whitePoint,
            ColorSpace.Rgb.TransferParameters(1.0, 0.0, 0.0, 0.0, 2.2))
    }

    @JvmStatic
    private external fun nativeResize(url: String, width: Int, height: Int, filter: Int, format: Int): ByteArray?

    @JvmStatic
    private external fun nativeDecode(url: String, bitmap: Bitmap, alphaMode: Int, filter: Int, color: IntArray): Int

    @JvmStatic
    private external fun nativeEncode(bitmap: Bitmap, alphaMode: Int, format: Int, primaries: Int, transfer: Int): ByteArray?
}
