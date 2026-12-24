package com.davidclark.retronano.library

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ImageDecoder
import android.graphics.Paint
import android.net.Uri
import android.os.Build
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import java.io.ByteArrayOutputStream
import java.security.MessageDigest
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

/** A title's pictures made on the phone, in every size the list keeps (as tools/librecord.py and
 *  tools/build_esp32_card.py make them on the PC):
 *  - `cover.jpg` / `shot.jpg`: full size (the web launcher's pages), at most [FULL] on the long side
 *  - `cover-phone.jpg` 600x800, `shot-phone.jpg` 480x300 (the phones)
 *  - `cover-s.jpg` 120x160, `shot-s.jpg` 240x150, `icon-s.565` 36x48 (the 3.5" screens)
 *  - `cover-l.jpg` 240x320, `shot-l.jpg` 960x600, `icon-l.565` 72x96 (the 10" screen), enlarged when smaller
 *  JPEGs are baseline (the screens' decoder can't do progressive): Android's encoder only writes baseline.
 *  Games: the cover makes the cover sizes and the icons, the screenshot the screenshot sizes. Demos and utilities:
 *  one picture (kept as the screenshot) makes all of them, as the screens show it on the detail page too. */
object Pictures {
    const val FULL = 1280

    /** A chosen picture, turned upright (a photo's EXIF orientation applied where Android can). */
    fun load(context: Context, uri: Uri): Bitmap {
        return if (Build.VERSION.SDK_INT >= 28) {
            ImageDecoder.decodeBitmap(ImageDecoder.createSource(context.contentResolver, uri)) { d, info, _ ->
                d.allocator = ImageDecoder.ALLOCATOR_SOFTWARE
                val s = info.size
                val k = max(s.width, s.height) / (2.0 * FULL)
                if (k > 1) d.setTargetSize((s.width / k).roundToInt(), (s.height / k).roundToInt())
            }
        } else {
            context.contentResolver.openInputStream(uri)!!.use { BitmapFactory.decodeStream(it) }
                ?: throw IllegalArgumentException("that file is not a picture")
        }
    }

    /** The files for the card (name -> bytes) of [cover] and/or [shot] in [section]. */
    fun files(section: String, cover: Bitmap?, shot: Bitmap?): Map<String, ByteArray> {
        val out = LinkedHashMap<String, ByteArray>()
        val games = section == "games"
        if (cover != null) {
            out["cover.jpg"] = jpeg(fit(cover, FULL, FULL), 90)
            out["cover-phone.jpg"] = jpeg(fit(cover, 600, 800), 75)
            if (games) detail(out, cover)
        }
        if (shot != null) {
            out["shot.jpg"] = jpeg(fit(shot, FULL, FULL), 90)
            out["shot-phone.jpg"] = jpeg(fit(shot, 480, 300), 75)
            out["shot-s.jpg"] = jpeg(fit(shot, 240, 150), 82)
            out["shot-l.jpg"] = jpeg(fit(shot, 960, 600, enlarge = true), 88)
            if (!games) detail(out, shot)
        }
        return out
    }

    /** The detail page's picture and the icons (the cover; a demo's or utility's one picture). */
    private fun detail(out: MutableMap<String, ByteArray>, b: Bitmap) {
        out["cover-s.jpg"] = jpeg(fit(b, 120, 160), 82)
        out["cover-l.jpg"] = jpeg(fit(b, 240, 320, enlarge = true), 88)
        out["icon-s.565"] = icon(b, 36, 48)
        out["icon-l.565"] = icon(b, 72, 96)
    }

    /** The record with the new [files] (in [dir]): the full-size paths, the phones' and screens' file lists, and a new
     *  "stamp" (the file names stay when a picture is replaced: the changed stamp is what tells every copy). */
    fun withFiles(rec: JsonObject, dir: String, files: Map<String, ByteArray>): JsonObject {
        val media = LinkedHashMap<String, JsonElement>((rec["media"] as? JsonObject) ?: JsonObject(emptyMap()))
        fun addTo(list: String, name: String) {
            val now = (media[list] as? JsonArray)?.mapNotNull { (it as? JsonPrimitive)?.content } ?: emptyList()
            if (name !in now) media[list] = JsonArray((now + name).map { JsonPrimitive(it) })
        }
        for (name in files.keys) {
            when {
                name == "cover.jpg" || name == "shot.jpg" -> media[name.substringBefore('.')] = JsonPrimitive("$dir/$name")
                name.endsWith("-phone.jpg") -> addTo("phone_files", name)
                else -> addTo("screen", name)
            }
        }
        media["stamp"] = JsonPrimitive(stamp(files))
        return JsonObject(LinkedHashMap<String, JsonElement>(rec).apply { put("media", JsonObject(media)) })
    }

    /** As librecord.stamp (any change of name or bytes gives another; it need not match the PC's). */
    fun stamp(files: Map<String, ByteArray>): String {
        val h = MessageDigest.getInstance("SHA-1")
        for (name in files.keys.sorted()) {
            h.update(name.toByteArray(Charsets.UTF_8)); h.update(0); h.update(files.getValue(name))
        }
        return h.digest().joinToString("") { "%02x".format(it) }.take(10)
    }

    /** Fit inside w x h keeping its shape; smaller ones only grow when [enlarge]. Big reductions in halving steps
     *  (one bilinear step from a photo would alias). */
    fun fit(src: Bitmap, w: Int, h: Int, enlarge: Boolean = false): Bitmap {
        val k = min(w.toDouble() / src.width, h.toDouble() / src.height)
        if (k >= 1 && !enlarge) return src
        val tw = max(1, (src.width * k).roundToInt())
        val th = max(1, (src.height * k).roundToInt())
        var b = src
        while (b.width / 2 >= tw && b.height / 2 >= th) b = Bitmap.createScaledBitmap(b, b.width / 2, b.height / 2, true)
        return if (b.width == tw && b.height == th) b else Bitmap.createScaledBitmap(b, tw, th, true)
    }

    fun jpeg(b: Bitmap, quality: Int): ByteArray {
        val rgb = if (b.hasAlpha()) flatten(b) else b
        return ByteArrayOutputStream().also { rgb.compress(Bitmap.CompressFormat.JPEG, quality, it) }.toByteArray()
    }

    /** A PNG's transparent parts on black (as Pillow's convert("RGB") does). */
    private fun flatten(b: Bitmap): Bitmap {
        val out = Bitmap.createBitmap(b.width, b.height, Bitmap.Config.ARGB_8888)
        Canvas(out).apply { drawColor(Color.BLACK); drawBitmap(b, 0f, 0f, Paint(Paint.FILTER_BITMAP_FLAG)) }
        return out
    }

    /** An icon: the picture fitted and centred on black, raw RGB565 little-endian (icon_from_cover). */
    fun icon(src: Bitmap, w: Int, h: Int): ByteArray {
        val f = fit(src, w, h)
        val tile = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
        Canvas(tile).apply {
            drawColor(Color.BLACK)
            drawBitmap(f, ((w - f.width) / 2).toFloat(), ((h - f.height) / 2).toFloat(), Paint(Paint.FILTER_BITMAP_FLAG))
        }
        val px = IntArray(w * h)
        tile.getPixels(px, 0, w, 0, 0, w, h)
        return rgb565(px)
    }

    /** A title without pictures: the screens' drawn floppy icon (build_esp32_card.icon_disk, Workbench 1.x colours; the
     *  10" one each pixel doubled), as the web launcher's Add gives it. */
    fun drawnIcons(): Map<String, ByteArray> {
        val s = diskIcon()
        val l = IntArray(72 * 96) { i -> s[(i / 72 / 2) * 36 + (i % 72) / 2] }
        return linkedMapOf("icon-s.565" to rgb565(s), "icon-l.565" to rgb565(l))
    }

    /** icon_disk(): 36x48 ARGB pixels (Pillow's rectangles include both corners). */
    fun diskIcon(): IntArray {
        val blue = 0xFF0055AA.toInt(); val white = 0xFFFFFFFF.toInt(); val black = 0xFF000000.toInt(); val orange = 0xFFFF8800.toInt()
        val px = IntArray(36 * 48) { blue }
        fun rect(x0: Int, y0: Int, x1: Int, y1: Int, fill: Int, outline: Int? = null) {
            for (y in y0..y1) for (x in x0..x1) {
                px[y * 36 + x] = if (outline != null && (x == x0 || x == x1 || y == y0 || y == y1)) outline else fill
            }
        }
        rect(3, 5, 32, 42, white, black)
        rect(9, 5, 26, 16, black)                    // shutter
        rect(20, 7, 24, 14, white)
        rect(7, 24, 28, 40, orange, black)           // label
        return px
    }

    /** ARGB pixels as raw RGB565 little-endian (build_esp32_card.rgb565). */
    fun rgb565(px: IntArray): ByteArray {
        val out = ByteArray(px.size * 2)
        for ((i, p) in px.withIndex()) {
            val r = (p shr 16) and 0xFF; val g = (p shr 8) and 0xFF; val b = p and 0xFF
            val v = ((r and 0xF8) shl 8) or ((g and 0xFC) shl 3) or (b shr 3)
            out[2 * i] = (v and 0xFF).toByte()
            out[2 * i + 1] = (v shr 8).toByte()
        }
        return out
    }
}
