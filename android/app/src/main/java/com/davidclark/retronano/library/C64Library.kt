package com.davidclark.retronano.library

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.davidclark.retronano.sync.FtpClient
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import java.io.ByteArrayOutputStream
import java.io.File

/** This phone's copy of the C64's list: the names in the card's two folders, and the pictures. */
class C64Library(private val root: File) {
    private val namesFile = File(root, "files.txt")
    private val picsFile = File(root, "pictures.txt")
    private val pictures = File(root, "pictures")
    private var names = read(namesFile)
    private var picNames = read(picsFile)
    private var firstNames = emptyList<String>()            // (read again with every look at the card)
    var games by mutableStateOf(C64Games.games(names, picNames))
        private set
    var error by mutableStateOf<String?>(null)
        private set
    var looked by mutableStateOf(names.isNotEmpty())
        private set
    /** How far fetching pictures is, or null. */
    var fetching by mutableStateOf<String?>(null)
        private set
    /** Changes when a picture arrived. */
    var arrived by mutableStateOf(0)
        private set
    private val one = Mutex()

    private fun read(f: File) = try { f.readLines().filter { it.isNotEmpty() } } catch (_: Exception) { emptyList() }
    private fun write(f: File, data: ByteArray) {
        f.parentFile?.mkdirs()
        val t = File(f.parentFile, f.name + ".new")
        t.writeBytes(data)
        if (!t.renameTo(f)) throw java.io.IOException("${f.name} could not be saved on this phone")
    }

    /** The card's list and the pictures this phone doesn't have yet. */
    suspend fun refresh(host: String) = one.withLock {
        try {
            val f = FtpClient(host)
            try {
                val got = withContext(Dispatchers.IO) {
                    f.connect()
                    val c = FtpCard(f)
                    val n = c.list(C64Games.FOLDER).keys.toList()
                    val p = c.list(C64Games.PICTURES).keys.toList()
                    if (n != names) write(namesFile, n.joinToString("\n").toByteArray())
                    if (p != picNames) write(picsFile, p.joinToString("\n").toByteArray())
                    Triple(n, p, c.list(C64Games.ORIGINALS).keys.toList())
                }
                names = got.first; picNames = got.second; firstNames = got.third
                games = C64Games.games(names, picNames, firstNames)
                looked = true; error = null
                val want = games.mapNotNull { it.picture }.filter { !File(pictures, it).isFile }
                want.forEachIndexed { i, name ->
                    fetching = "Fetching pictures: ${i + 1} of ${want.size}"
                    withContext(Dispatchers.IO) { write(File(pictures, name), f.retrieveData("/${C64Games.PICTURES}/$name")) }
                    arrived++
                }
                withContext(Dispatchers.IO) {                   // this phone's copies of pictures that were replaced
                    val keep = picNames.toSet()
                    pictures.listFiles()?.filter { it.name !in keep }?.forEach { it.delete() }
                }
            } finally {
                withContext(kotlinx.coroutines.NonCancellable + Dispatchers.IO) { f.close() }
            }
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            error = e.message ?: e.javaClass.simpleName
        } finally {
            fetching = null
        }
    }

    suspend fun image(name: String?): Bitmap? = if (name == null) null else withContext(Dispatchers.IO) {
        BitmapFactory.decodeFile(File(pictures, name).path)
    }

    companion object {
        private const val SIDE = 960

        /** As gamepics.py: WebP; a C64 screen keeps every pixel. */
        fun webp(b: Bitmap): ByteArray {
            val small = maxOf(b.width, b.height) <= 400
            val out = ByteArrayOutputStream()
            @Suppress("DEPRECATION")                            // (its successors need Android 11; from Android 10 on 100 is lossless)
            Pictures.fit(b, SIDE, SIDE).compress(Bitmap.CompressFormat.WEBP, if (small) 100 else 86, out)
            return out.toByteArray()
        }
    }
}
