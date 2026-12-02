/*
 * Copyright 2025 Matthieu Bouron <matthieu.bouron@gmail.com>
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

/** A line of a Text2D layout, in the local space of the text */
data class NGLText2DLine(
    /** Extent of its content, white space included but at a wrap */
    val left: Float,
    val right: Float,
    /** Its line box */
    val top: Float,
    val baseline: Float,
    val bottom: Float,
    /** Its text: byte offsets in the UTF-8 text, its line break included */
    val textStart: Int,
    val textEnd: Int,
)

/** The layout of a Text2D (see NGLNode.getText2DLayout()) */
data class NGLText2DLayout(
    /** Content size: the widest line and the line boxes */
    val width: Float,
    val height: Float,
    /** Height of the capital letters of the first font */
    val capHeight: Float,
    /** Extent of the first font above and below the baseline */
    val ascender: Float,
    val descender: Float,
    /** Characters, line breaks excluded, as the Text2DEffect counts them */
    val charCount: Int,
    /** Words, a word cut by a line wrap making two */
    val wordCount: Int,
    val lines: List<NGLText2DLine>,
)
