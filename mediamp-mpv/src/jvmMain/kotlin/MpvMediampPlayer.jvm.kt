/*
 * Copyright (C) 2024-2026 OpenAni and contributors.
 *
 * Use of this source code is governed by the Apache License version 2 license, which can be found at the following link.
 *
 * https://github.com/open-ani/mediamp/blob/main/LICENSE
 */

package org.openani.mediamp.mpv

import androidx.compose.ui.geometry.Size
import kotlinx.coroutines.flow.MutableStateFlow
import org.jetbrains.skia.BackendTexture
import org.jetbrains.skia.Image
import org.openani.mediamp.AbstractMediampPlayer
import org.openani.mediamp.InternalMediampApi
import org.openani.mediamp.PlaybackState
import org.openani.mediamp.features.PlayerFeatures
import org.openani.mediamp.features.buildPlayerFeatures
import org.openani.mediamp.internal.Platform
import org.openani.mediamp.internal.currentPlatform
import org.openani.mediamp.metadata.MediaProperties
import org.openani.mediamp.source.MediaData
import org.openani.mediamp.source.SeekableInputMediaData
import org.openani.mediamp.source.UriMediaData
import kotlin.coroutines.CoroutineContext

@kotlin.OptIn(InternalMediampApi::class)
actual class MpvMediampPlayer(
    context: Any,
    parentCoroutineContext: CoroutineContext,
) : AbstractMediampPlayer<MpvMediampPlayer.MPVPlayerData>(parentCoroutineContext) {
    class MPVPlayerData(mediaData: MediaData) : Data(mediaData)

    private val handle by lazy { MPVHandle(context) }

    var currentSize: Size? = null
        @InternalMediampApi set

    internal var backendTexture: BackendTexture? = null
    internal var image: Image? = null
    @Volatile
    internal var closingForShutdown: Boolean = false
        private set

    private val eventListener = object : EventListener {
        override fun onPropertyChange(name: String) {

        }

        override fun onPropertyChange(name: String, value: Boolean) {
            when (name) {
                "pause" -> playbackState.value =
                    if (value) PlaybackState.PAUSED else PlaybackState.PLAYING

                "paused-for-cache" -> playbackState.value =
                    if (value) PlaybackState.PAUSED_BUFFERING else PlaybackState.PLAYING

            }
        }

        override fun onPropertyChange(name: String, value: Long) {
            when (name) {
                "time-pos/full" -> currentPositionMillis.value = value * 1000
                "duration/full" -> mediaProperties.value =
                    if (mediaProperties.value == null) MediaProperties(null, value * 1000)
                    else mediaProperties.value?.copy(durationMillis = value * 1000)
            }
        }

        override fun onPropertyChange(name: String, value: Double) {
        }

        override fun onPropertyChange(name: String, value: String) {
            when (name) {
                "media-title" -> mediaProperties.value =
                    if (mediaProperties.value == null) MediaProperties(value, -1)
                    else mediaProperties.value?.copy(title = value)
            }
        }

    }

    override val impl: MPVHandle get() = handle

    override val currentPositionMillis: MutableStateFlow<Long> = MutableStateFlow(0L)

    override val mediaProperties: MutableStateFlow<MediaProperties?> = MutableStateFlow(null)

    override val features: PlayerFeatures = buildPlayerFeatures { }

    override fun getCurrentMediaProperties(): MediaProperties? {
        return mediaProperties.value
    }

    override fun getCurrentPlaybackState(): PlaybackState {
        return playbackState.value
    }

    override fun getCurrentPositionMillis(): Long {
        return currentPositionMillis.value
    }

    @InternalMediampApi
    fun markClosingForShutdown(reason: String = "unspecified") {
        if (closingForShutdown) return
        closingForShutdown = true
        println("MPV_JVM closing flag set reason=$reason player=${System.identityHashCode(this)}")
    }

    @InternalMediampApi
    fun createRenderContext(devicePtr: Long, contextPtr: Long): Boolean {
        if (closingForShutdown) return false
        return createRenderContext(handle.ptr, devicePtr, contextPtr)
    }

    @InternalMediampApi
    fun releaseRenderContext(): Boolean {
        return destroyRenderContext(handle.ptr)
    }

    @InternalMediampApi
    fun createTexture(width: Int, height: Int): Int {
        if (closingForShutdown) return 0
        return createTexture(handle.ptr, width, height)
    }

    @InternalMediampApi
    fun releaseTexture(): Boolean {
        return releaseTexture(handle.ptr)
    }

    @InternalMediampApi
    fun renderFrame(): Boolean {
        if (closingForShutdown) return false
        return renderFrameToTexture(handle.ptr)
    }

    @InternalMediampApi
    fun debugRenderSolid(red: Float, green: Float, blue: Float, alpha: Float): Boolean {
        if (closingForShutdown) return false
        return debugRenderSolid(handle.ptr, red, green, blue, alpha)
    }

    @InternalMediampApi
    fun readTextureStats(): String {
        return readTextureStats(handle.ptr)
    }

    init {
        handle.setEventListener(eventListener)

        handle.option("config", "no")
        System.getProperty("nuvio.mpv.log.file")
            ?.takeIf { it.isNotBlank() }
            ?.let { logFile ->
                val result = handle.option("log-file", logFile)
                println("MPV_JVM option log-file=$logFile result=$result")
            }
        // handle.option("config-dir", File(filesDir, "mpv_config").absolutePath)
        // handle.option("gpu-shader-cache-dir", File(cacheDir, "mpv_gpu_cache").absolutePath)
        // handle.option("icc-cache-dir", File(cacheDir, "mpv_icc_cache").absolutePath)
        handle.option("profile", "fast")

        var hardwareDecoderCodecs = "h264,hevc,mpeg4,mpeg2video,vp8,vp9,av1"

        when (currentPlatform()) {
            is Platform.Android -> {
                handle.option("gpu-context", "android")
                handle.option("opengl-es", "yes")
                handle.option("ao", "audiotrack,opensles")
                handle.option("vo", "gpu-next")
            }

            is Platform.Windows -> {
                handle.option("gpu-context", "win,opengl")
                handle.option("opengl-es", "no")

                handle.option("ao", "wasapi")
                handle.option("vo", "libmpv")
                handle.option("fbo-format", "rgba8")
                handle.option("dither-depth", "no")
                // Some Windows GPU/driver combinations corrupt HEVC Main10
                // frames when libmpv renders hardware-decoded frames into the
                // OpenGL FBO used by Compose. Let mpv software-decode HEVC on
                // Windows while preserving hardware decode for other codecs.
                hardwareDecoderCodecs = "h264,mpeg4,mpeg2video,vp8,vp9,av1"
            }

            is Platform.MacOS -> {
                handle.option("gpu-context", "macvk")

                handle.option("ao", "avfoundation")
                handle.option("vo", "libmpv")
            }

            is Platform.Linux -> {
                // Linux desktop must render through the libmpv render API into
                // the Compose surface. If mpv chooses its default VO it creates
                // a separate top-level video window.
                handle.option("vo", "libmpv")
                handle.option("force-window", "no")
                println("MPV_JVM embedded-mode platform=Linux vo=libmpv externalProcess=false")
            }

            else -> {}
        }


        handle.option("hwdec", "auto")
        handle.option("hwdec-codecs", hardwareDecoderCodecs)
        // handle.option("tls-verify", "yes")
        // handle.option("tls-ca-file", "${this.context.filesDir.path}/cacert.pem")
        handle.option("input-default-bindings", "yes")

        // Limit demuxer cache since the defaults are too high for mobile devices   
        val cacheMegs = if (limitDemuxer()) 32 else 64
        handle.option("demuxer-max-bytes", "${cacheMegs * 1024 * 1024}")
        handle.option("demuxer-max-back-bytes", "${cacheMegs * 1024 * 1024}")
        // screenshot
        // handle.option("screenshot-directory", screenshotDir.path)
        // workaround for <https://github.com/mpv-player/mpv/issues/14651>
        handle.option("vd-lavc-film-grain", "cpu")

        handle.initialize()

        handle.option("save-position-on-quit", "no")
        handle.option("idle", "yes")
        handle.option("keep-open", "always")

        handle.observeProperty("time-pos/full", MPVFormat.MPV_FORMAT_INT64)
        handle.observeProperty("duration/full", MPVFormat.MPV_FORMAT_INT64)
        handle.observeProperty("pause", MPVFormat.MPV_FORMAT_FLAG)
        handle.observeProperty("paused-for-cache", MPVFormat.MPV_FORMAT_FLAG)
        handle.observeProperty("speed", MPVFormat.MPV_FORMAT_STRING) // todo

        handle.observeProperty("media-title", MPVFormat.MPV_FORMAT_STRING) // to
        handle.observeProperty("metadata", MPVFormat.MPV_FORMAT_NONE)
        handle.observeProperty("hwdec-current", MPVFormat.MPV_FORMAT_NONE)
    }

    @InternalMediampApi
    fun attachRenderSurface(surface: Any): Boolean {
        return attachSurface(handle.ptr, surface)
    }

    @InternalMediampApi
    fun detachRenderSurface(): Boolean {
        return detachSurface(handle.ptr)
    }

    override suspend fun setMediaDataImpl(data: MediaData): MPVPlayerData = when (data) {
        is UriMediaData -> {
            val headers = data.headers

            // 清除播放列表
            handle.command("stop")
            handle.command("playlist-clear")
            // 设置 headers 和 ua
            handle.option(
                "user-agent",
                headers["User-Agent"]
                    ?: """Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/58.0.3029.110 Safari/537.3""",
            )
            handle.option("http-header-fields-clr", "")
            headers.forEach { (key, value) ->
                handle.option("http-header-fields", "$key: $value")
            }

            MPVPlayerData(data)
        }

        is SeekableInputMediaData -> {
            TODO()
        }
    }

    override fun resumeImpl() {
        when (playbackState.value) {
            PlaybackState.READY -> {
                val media = openResource.value ?: return
                when (val data = media.mediaData) {
                    is UriMediaData -> {
                        setPaused(false, "ready-before-load")
                        val loaded = handle.command("loadfile", data.uri)
                        println("MPV_JVM command loadfile result=$loaded uri=${data.uri}")
                        setPaused(false, "ready-after-load")
                        playbackState.value = PlaybackState.PLAYING
                    }

                    is SeekableInputMediaData -> TODO()
                    else -> {} // TODO: log unsupported media type
                }
            }

            PlaybackState.PLAYING -> {
                setPaused(false, "playing-resume")
            }

            PlaybackState.PAUSED -> {
                setPaused(false, "paused-resume")
                playbackState.value = PlaybackState.PLAYING
            }

            else -> {} // TODO: unreachable
        }
    }

    override fun pauseImpl() {
        if (playbackState.value == PlaybackState.PAUSED) return
        if (setPaused(true, "pause")) {
            playbackState.value = PlaybackState.PAUSED
        }
    }

    private fun setPaused(paused: Boolean, reason: String): Boolean {
        val result = handle.setPropertyBoolean("pause", paused)
        println("MPV_JVM set-property pause=$paused reason=$reason result=$result")
        return result
    }

    override fun seekTo(positionMillis: Long) {
        handle.command("seek", (positionMillis / 1000L).toString(), "absolute+exact")
        currentPositionMillis.value = positionMillis
    }

    override fun skip(deltaMillis: Long) {
        handle.command("seek", (deltaMillis / 1000L).toString(), "relative+relative")
        currentPositionMillis.value += deltaMillis
    }

    override fun stopPlaybackImpl() {
        handle.command("stop")
        currentPositionMillis.value = 0L
        playbackState.value = PlaybackState.FINISHED
    }


    override fun closeImpl() {
        val startMs = System.currentTimeMillis()
        markClosingForShutdown("closeImpl")
        println("MPV_JVM close requested player=${System.identityHashCode(this)}")
        val renderReleased = runCatching { releaseRenderContext() }
            .onFailure { println("MPV_JVM close render context release failed error=${it::class.simpleName}:${it.message}") }
            .getOrDefault(false)
        println("MPV_JVM close render context release result=$renderReleased elapsedMs=${System.currentTimeMillis() - startMs}")
        println("MPV_JVM close stop command start")
        val stopResult = handle.command("stop")
        println("MPV_JVM close stop command end result=$stopResult elapsedMs=${System.currentTimeMillis() - startMs}")
        val destroyResult = handle.destroy()
        println("MPV_JVM close destroy end result=$destroyResult elapsedMs=${System.currentTimeMillis() - startMs}")
        handle.close()
        println("MPV_JVM close complete elapsedMs=${System.currentTimeMillis() - startMs}")

    }

    companion object {
        internal const val GL_TEXTURE_2D = 0x0DE1
        internal const val GL_RGBA8 = 0x8058

        init {
            LibraryLoader.loadLibraries()
        }
    }
}
