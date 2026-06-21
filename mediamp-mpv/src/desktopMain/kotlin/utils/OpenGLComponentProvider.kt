/*
 * Copyright (C) 2024-2026 OpenAni and contributors.
 *
 * Use of this source code is governed by the Apache License version 2 license, which can be found at the following link.
 *
 * https://github.com/open-ani/mediamp/blob/main/LICENSE
 */
@file:Suppress("INVISIBLE_MEMBER", "INVISIBLE_REFERENCE")

package org.openani.mediamp.mpv.utils

import org.jetbrains.skia.DirectContext
import org.jetbrains.skiko.SkiaLayer
import org.jetbrains.skiko.context.ContextHandler
import org.jetbrains.skiko.context.OpenGLContextHandler
import java.lang.reflect.Field

class OpenGLComponentProvider(private val skiaLayer: SkiaLayer) {
    private val osName: String = System.getProperty("os.name").orEmpty()
    private val waylandDisplay: String = System.getenv("WAYLAND_DISPLAY").orEmpty()
    private val x11Display: String = System.getenv("DISPLAY").orEmpty()
    private val xdgSessionType: String = System.getenv("XDG_SESSION_TYPE").orEmpty()
    private val openglRedrawer: Any = skiaLayer.redrawer
        ?: error("Skiko redrawer is not available actualRedrawer=null os.name=$osName")
    private val redrawerClass: Class<*> = openglRedrawer::class.java
    private val renderingPath: RenderingPath = RenderingPath.forRedrawer(osName, redrawerClass)

    private val deviceHandleField = renderingPath.deviceFieldName
        ?.let { redrawerClass.findField(it) }

    private val glContextHandleField = redrawerClass.findField(renderingPath.contextFieldName)

    private val contextHandlerHandleField = redrawerClass.findField(renderingPath.contextHandlerFieldName)
    private val directContextHandler = ContextHandler::class.java
        .getDeclaredField("context")
        .also { it.isAccessible = true }

    init {
        logDiagnostics(
            "actualRedrawer=${redrawerClass.name} os.name=$osName selectedRenderingPath=${renderingPath.name} " +
                "WAYLAND_DISPLAY=$waylandDisplay DISPLAY=$x11Display XDG_SESSION_TYPE=$xdgSessionType",
        )
    }

    val glDevice: Long get() = deviceHandleField?.getLong(openglRedrawer) ?: 0L
    val glContext: Long get() = glContextHandleField.getLong(openglRedrawer)
    val contextSignature: String get() = "${renderingPath.name}:$glDevice:$glContext"
    val renderingPathName: String get() = renderingPath.name
    val actualRedrawerClassName: String get() = redrawerClass.name
    val environmentDiagnostics: String
        get() = "os.name=$osName WAYLAND_DISPLAY=$waylandDisplay DISPLAY=$x11Display XDG_SESSION_TYPE=$xdgSessionType " +
            "actualRedrawer=${redrawerClass.name} selectedRenderingPath=${renderingPath.name} " +
            "glDevice=$glDevice glContext=$glContext"
    val contentScale: Float get() = skiaLayer.contentScale
    val currentDpi: Int get() = skiaLayer.currentDPI

    val directContext: DirectContext
        get() = (contextHandlerHandleField.get(openglRedrawer) as OpenGLContextHandler)
            .let { directContextHandler.get(it) as DirectContext }

    private data class RenderingPath(
        val name: String,
        val deviceFieldName: String?,
        val contextFieldName: String,
        val contextHandlerFieldName: String,
    ) {
        companion object {
            fun forRedrawer(osName: String, redrawerClass: Class<*>): RenderingPath {
                val redrawerClassName = redrawerClass.name
                return when {
                    osName.contains("Windows", ignoreCase = true) &&
                        redrawerClassName == "org.jetbrains.skiko.redrawer.WindowsOpenGLRedrawer" ->
                        RenderingPath(
                            name = "windows-wgl",
                            deviceFieldName = "device",
                            contextFieldName = "context",
                            contextHandlerFieldName = "contextHandler",
                        )

                    osName.contains("Linux", ignoreCase = true) &&
                        redrawerClassName == "org.jetbrains.skiko.redrawer.LinuxOpenGLRedrawer" ->
                        RenderingPath(
                            name = if (System.getenv("DISPLAY").isNullOrBlank() &&
                                !System.getenv("WAYLAND_DISPLAY").isNullOrBlank()
                            ) {
                                "linux-wayland-opengl"
                            } else {
                                "linux-glx-x11"
                            },
                            deviceFieldName = null,
                            contextFieldName = "context",
                            contextHandlerFieldName = "contextHandler",
                        )

                    else -> error(
                        "Unsupported Skiko OpenGL redrawer actualRedrawer=$redrawerClassName os.name=$osName",
                    )
                }
            }
        }
    }

    private fun Class<*>.findField(name: String): Field {
        var current: Class<*>? = this
        while (current != null) {
            runCatching {
                return current.getDeclaredField(name).also { it.isAccessible = true }
            }
            current = current.superclass
        }
        error("Missing Skiko OpenGL redrawer field field=$name actualRedrawer=${this.name} os.name=$osName")
    }

    private fun logDiagnostics(message: String) {
        println("MPV_OPENGL_COMPONENT_PROVIDER $message")
        runCatching {
            val logClass = Class.forName("com.nuvio.app.desktop.DesktopRuntimeLog")
            val logInstance = logClass.getField("INSTANCE").get(null)
            logClass.getMethod("info", String::class.java)
                .invoke(logInstance, "MPV_OPENGL_COMPONENT_PROVIDER $message")
        }
    }
}
