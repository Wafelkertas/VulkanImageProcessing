package com.shidqi.vulkanimageprocessing
import android.graphics.Bitmap
import android.graphics.ImageDecoder
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.provider.MediaStore
import android.util.Log
import android.view.SurfaceHolder
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import com.shidqi.vulkanimageprocessing.databinding.ActivityMainBinding
import java.nio.ByteBuffer

class MainActivity : AppCompatActivity() {
    private lateinit var binding: ActivityMainBinding

    private val pickImage = registerForActivityResult(
        ActivityResultContracts.GetContent()
    ) { uri: Uri? -> uri?.let { loadBitmapToNative(it) } }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        binding = ActivityMainBinding.inflate(layoutInflater)
        setContentView(binding.root)

        binding.surfaceView.holder.addCallback(object : SurfaceHolder.Callback {
            override fun surfaceCreated(holder: SurfaceHolder) {
                NativeBridge.initRenderer(holder.surface, assets)
            }
            override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
                if (width <= 0 || height <= 0) return
                NativeBridge.onSurfaceChanged(width, height)
                NativeBridge.drawFrame()
            }
            override fun surfaceDestroyed(holder: SurfaceHolder) {
                NativeBridge.destroy()
            }
        })

        binding.brightnessSlider.addOnChangeListener { _, value, _ ->
            NativeBridge.setBrightness(value)
            NativeBridge.drawFrame()
        }

        binding.pickImageBtn.setOnClickListener { pickImage.launch("image/*") }
    }

    private fun loadBitmapToNative(uri: Uri) {
        val bmp = if (Build.VERSION.SDK_INT >= 28) {
            ImageDecoder.decodeBitmap(ImageDecoder.createSource(contentResolver, uri)) { decoder, _, _ ->
                decoder.isMutableRequired = false
            }
        } else {
            @Suppress("DEPRECATION")
            MediaStore.Images.Media.getBitmap(contentResolver, uri)
        }

        val rgba = bmp.copy(Bitmap.Config.ARGB_8888, false)
        val w = rgba.width
        val h = rgba.height
        val buf = ByteBuffer.allocateDirect(w * h * 4)
        val pixels = IntArray(w * h)
        rgba.getPixels(pixels, 0, w, 0, 0, w, h)
        if (w <= 0 || h <= 0) {
            Log.e("Vulkan", "Invalid image dimensions: $w x $h")
            return
        }
        for (p in pixels) {
            val a = (p ushr 24) and 0xFF
            val r = (p ushr 16) and 0xFF
            val g = (p ushr 8) and 0xFF
            val b = (p) and 0xFF
            buf.put(r.toByte()).put(g.toByte()).put(b.toByte()).put(a.toByte())
        }
        buf.flip()
        NativeBridge.uploadRGBA(w, h, buf)
        NativeBridge.drawFrame()
    }
}