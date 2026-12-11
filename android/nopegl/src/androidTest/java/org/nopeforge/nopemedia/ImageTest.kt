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
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ColorSpace
import android.graphics.Picture
import android.net.Uri
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.IOException
import java.nio.ByteBuffer
import kotlin.math.pow
import kotlin.math.roundToInt
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class ImageTest {
    private fun pixels(bitmap: Bitmap): ByteArray = ByteBuffer.allocate(bitmap.byteCount).also {
        bitmap.copyPixelsToBuffer(it)
    }.array()

    private fun checkColorSpace(sourceSpace: ColorSpace.Named, destinationSpace: ColorSpace.Named,
                                format: Bitmap.CompressFormat = Bitmap.CompressFormat.PNG) {
        val colorSpace = ColorSpace.get(sourceSpace)
        val source = Bitmap.createBitmap(4, 4, Bitmap.Config.ARGB_8888, true, colorSpace)
        val destination = Bitmap.createBitmap(4, 4, Bitmap.Config.ARGB_8888, true, ColorSpace.get(destinationSpace))
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val file = File.createTempFile("image-color-", ".png", context.cacheDir)
        try {
            source.eraseColor(Color.pack(0.25f, 0.5f, 0.75f, 1f, colorSpace))
            file.outputStream().use { assertTrue(source.compress(format, 100, it)) }
            Image.decode(Uri.fromFile(file), destination)
            assertEquals(colorSpace, destination.colorSpace)
            val expected = pixels(source)
            val actual = pixels(destination)
            val tolerance = if (format == Bitmap.CompressFormat.JPEG) 2.0 else 0.0
            for (i in expected.indices)
                assertEquals((expected[i].toInt() and 0xff).toDouble(), (actual[i].toInt() and 0xff).toDouble(), tolerance)

            val output = ByteArrayOutputStream()
            Image.encode(destination, Image.Format.PNG, output)
            val bytes = output.toByteArray()
            val roundTrip = requireNotNull(BitmapFactory.decodeByteArray(bytes, 0, bytes.size))
            try {
                assertEquals(colorSpace, roundTrip.colorSpace)
                assertArrayEquals(actual, pixels(roundTrip))
            } finally {
                roundTrip.recycle()
            }
        } finally {
            file.delete()
            source.recycle()
            destination.recycle()
        }
    }

    @Test
    fun decodePreservesDisplayP3() {
        checkColorSpace(ColorSpace.Named.DISPLAY_P3, ColorSpace.Named.SRGB)
    }

    @Test
    fun decodeReplacesPreviousColorSpace() {
        checkColorSpace(ColorSpace.Named.SRGB, ColorSpace.Named.DISPLAY_P3)
    }

    @Test
    fun decodePreservesSrgbJpeg() {
        checkColorSpace(ColorSpace.Named.SRGB, ColorSpace.Named.DISPLAY_P3, Bitmap.CompressFormat.JPEG)
    }

    private fun checkGamma22(resize: Boolean) {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val file = File.createTempFile("image-gamma22-", ".png", instrumentation.targetContext.cacheDir)
        val size = if (resize) 2 else 4
        val bitmap = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888)
        try {
            // A 4x4 RGB PNG with only a gAMA chunk (45455), containing (32, 64, 128).
            instrumentation.context.assets.open("image_gamma22.png").use { input ->
                file.outputStream().use { input.copyTo(it) }
            }
            if (resize) {
                val output = ByteArrayOutputStream()
                Image.resize(Uri.fromFile(file), size, size, Image.Format.PNG, output)
                file.writeBytes(output.toByteArray())
            }
            Image.decode(Uri.fromFile(file), bitmap)
            val colorSpace = bitmap.colorSpace as ColorSpace.Rgb
            val srgb = ColorSpace.get(ColorSpace.Named.SRGB) as ColorSpace.Rgb
            // Bitmap may return the equivalent profile adapted to the ICC D50 white point.
            val expectedSpace = ColorSpace.adapt(srgb, ColorSpace.ILLUMINANT_D50) as ColorSpace.Rgb
            val actualSpace = ColorSpace.adapt(colorSpace, ColorSpace.ILLUMINANT_D50) as ColorSpace.Rgb
            assertArrayEquals(expectedSpace.transform, actualSpace.transform, 1e-5f)
            assertEquals(2.2, requireNotNull(colorSpace.transferParameters).g, 1e-6)
            assertEquals(0.5.pow(2.2), colorSpace.eotf.applyAsDouble(0.5), 1e-7)
            val expected = byteArrayOf(32, 64, 128.toByte(), 255.toByte())
            val actual = pixels(bitmap)
            for (i in actual.indices)
                assertEquals(expected[i % 4], actual[i])

            val software = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888)
            try {
                Canvas(software).drawBitmap(bitmap, 0f, 0f, null)
                checkGamma22Rendering(software)
            } finally {
                software.recycle()
            }

            val picture = Picture()
            picture.beginRecording(size, size).drawBitmap(bitmap, 0f, 0f, null)
            picture.endRecording()
            val hardware = Bitmap.createBitmap(picture, size, size, Bitmap.Config.HARDWARE)
            try {
                val readable = requireNotNull(hardware.copy(Bitmap.Config.ARGB_8888, false))
                try {
                    checkGamma22Rendering(readable)
                } finally {
                    readable.recycle()
                }
            } finally {
                hardware.recycle()
            }
        } finally {
            file.delete()
            bitmap.recycle()
        }
    }

    private fun checkGamma22Rendering(bitmap: Bitmap) {
        val expected = intArrayOf(32, 64, 128).map {
            val linear = (it / 255.0).pow(2.2)
            val srgb = if (linear <= 0.0031308) 12.92 * linear else 1.055 * linear.pow(1.0 / 2.4) - 0.055
            (srgb * 255).roundToInt()
        }
        for (y in 0 until bitmap.height) {
            for (x in 0 until bitmap.width) {
                val pixel = bitmap.getPixel(x, y)
                assertEquals(expected[0].toDouble(), Color.red(pixel).toDouble(), 1.0)
                assertEquals(expected[1].toDouble(), Color.green(pixel).toDouble(), 1.0)
                assertEquals(expected[2].toDouble(), Color.blue(pixel).toDouble(), 1.0)
                assertEquals(255, Color.alpha(pixel))
            }
        }
    }

    @Test
    fun decodePreservesGamma22() {
        checkGamma22(false)
    }

    @Test
    fun decodePreservesResizedGamma22() {
        checkGamma22(true)
    }

    @Test
    fun decodeFallsBackForUnsupportedColorSpaces() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val spaces = listOf(ColorSpace.Named.LINEAR_SRGB, ColorSpace.Named.ADOBE_RGB,
                            ColorSpace.Named.BT2020, ColorSpace.Named.DCI_P3)
        for (space in spaces) {
            val colorSpace = ColorSpace.get(space)
            val source = Bitmap.createBitmap(4, 4, Bitmap.Config.ARGB_8888, true, colorSpace)
            val destination = Bitmap.createBitmap(4, 4, Bitmap.Config.ARGB_8888, true,
                ColorSpace.get(ColorSpace.Named.DISPLAY_P3))
            val file = File.createTempFile("image-color-fallback-", ".png", context.cacheDir)
            try {
                source.eraseColor(Color.pack(0.25f, 0.5f, 0.75f, 1f, colorSpace))
                file.outputStream().use { assertTrue(source.compress(Bitmap.CompressFormat.PNG, 100, it)) }
                Image.decode(Uri.fromFile(file), destination)
                assertEquals("$space fallback", ColorSpace.get(ColorSpace.Named.SRGB), destination.colorSpace)
                assertArrayEquals("$space pixels", pixels(source), pixels(destination))
            } finally {
                file.delete()
                source.recycle()
                destination.recycle()
            }
        }
    }

    @Test
    fun decodeIgnoresInvalidIccProfile() {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val file = File.createTempFile("image-invalid-icc-", ".png", instrumentation.targetContext.cacheDir)
        val bitmap = Bitmap.createBitmap(4, 4, Bitmap.Config.ARGB_8888, true,
            ColorSpace.get(ColorSpace.Named.DISPLAY_P3))
        try {
            instrumentation.context.assets.open("image_invalid_icc.png").use { input ->
                file.outputStream().use { input.copyTo(it) }
            }
            Image.decode(Uri.fromFile(file), bitmap)
            assertEquals(ColorSpace.get(ColorSpace.Named.SRGB), bitmap.colorSpace)
            val expected = byteArrayOf(64, 127, 191.toByte(), 255.toByte())
            val actual = pixels(bitmap)
            for (i in actual.indices)
                assertEquals(expected[i % 4], actual[i])
        } finally {
            file.delete()
            bitmap.recycle()
        }
    }

    @Test
    fun decodeRejectsInvalidImage() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val file = File.createTempFile("image-invalid-", ".png", context.cacheDir)
        val destination = Bitmap.createBitmap(4, 4, Bitmap.Config.ARGB_8888)
        try {
            file.writeText("invalid image data")
            assertThrows(IOException::class.java) { Image.decode(Uri.fromFile(file), destination) }
        } finally {
            file.delete()
            destination.recycle()
        }
    }

    @Test
    fun encodeRejectsUnsupportedColorSpaces() {
        for (space in listOf(ColorSpace.Named.LINEAR_SRGB, ColorSpace.Named.ADOBE_RGB)) {
            val bitmap = Bitmap.createBitmap(4, 4, Bitmap.Config.ARGB_8888, true, ColorSpace.get(space))
            try {
                for (format in Image.Format.entries) {
                    val output = ByteArrayOutputStream()
                    assertThrows(IllegalArgumentException::class.java) { Image.encode(bitmap, format, output) }
                    assertEquals(0, output.size())
                }
            } finally {
                bitmap.recycle()
            }
        }
    }
}
