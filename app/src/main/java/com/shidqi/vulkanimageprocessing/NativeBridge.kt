package com.shidqi.vulkanimageprocessing

import android.content.res.AssetManager
import java.nio.ByteBuffer

object NativeBridge {
    init { System.loadLibrary("vulkanimageprocessing") }

    external fun initRenderer(surface: Any, assetManager: AssetManager)
    external fun onSurfaceChanged(width: Int, height: Int)
    external fun setBrightness(value: Float)
    external fun uploadRGBA(width: Int, height: Int, buffer: ByteBuffer)
    external fun drawFrame()
    external fun destroy()
}