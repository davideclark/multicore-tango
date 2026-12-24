package com.davidclark.retronano

import com.davidclark.retronano.library.CatalogTitle
import com.davidclark.retronano.library.PicturePack
import com.davidclark.retronano.library.SystemInfo
import com.davidclark.retronano.library.TitleList
import com.davidclark.retronano.library.TitleListWriter
import com.davidclark.retronano.library.fromRecord
import com.davidclark.retronano.play.PlayPlan
import com.davidclark.retronano.play.StepsError
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test
import java.io.File

/** The title list on the Tang's card, as the phone reads and changes it (docs/master-title-list-design-2026-12-07.md). */
class TitleListTest {
    private val game = """{"title":"Pang","entry":1534,"section":"games","folder":"P","key":"P/Pang","aga":false,""" +
        """"disks":[{"label":"1","path":"Games/P/Pang.adf"}],"media":{"cover":"media/games/15/1534/cover.jpg",""" +
        """"screen":["cover-s.jpg"],"phone":"packs/games/P.pack"}}"""

    @Test fun versionsRoundTrip() {
        val text = "189\ndemos/0 182\ngames/A 186\nsystem 177\n"
        val v = TitleList.Versions.parse(text)
        assertEquals(189, v.top)
        assertEquals(mapOf("demos/0" to 182, "games/A" to 186), v.keys)
        assertEquals(177, v.system)
        assertEquals(text, v.text())
        assertEquals(0, TitleList.Versions.parse("12\ngames/A 3\n").system)
        assertEquals(0, TitleList.Versions.parse("").top)
    }

    @Test fun letterFileLines() {
        val lines = TitleList.parseLetterFile("1534\t7\t$game\r\nnot a line\n31\t1\t{\"title\":\"x\"}\n")
        assertEquals(listOf(1534, 31), lines.map { it.entry })
        assertEquals(7, lines[0].rev)
        assertEquals("Pang", (lines[0].record()["title"] as kotlinx.serialization.json.JsonPrimitive).content)
    }

    @Test fun replaceLineAsThePico() {
        val f = "1\t1\ta\n2\t1\tb\n"
        assertEquals("1\t1\ta\n2\t5\tB\n", TitleList.replaceLine(f, 2, "2\t5\tB"))
        assertEquals("1\t1\ta\n2\t1\tb\n3\t6\tc\n", TitleList.replaceLine(f, 3, "3\t6\tc"))   // new: at the end
        assertEquals("2\t1\tb\n", TitleList.replaceLine(f, 1, null))
        assertEquals("", TitleList.replaceLine("", 4, null))
    }

    @Test fun lettersAndMedia() {
        assertEquals("A", TitleList.letter("a"))
        assertEquals("0", TitleList.letter("0"))
        assertEquals("_", TitleList.letter(""))
        assertEquals("_", TitleList.letter(null))
        assertEquals("media/games/15/1534", TitleList.mediaDir("games", 1534))
        assertEquals("media/demos/00/7", TitleList.mediaDir("demos", 7))
    }

    @Test fun recordToTitle() {
        val t = CatalogTitle.fromRecord("games", "P", 1534, 7, Json.parseToJsonElement(game).jsonObject)
        assertEquals("games/P/Pang", t.id)
        assertEquals("media/games/1534/cover.jpg", t.cover)   // its place in the letter's bundle
        assertNull(t.shot)                                      // none on the card
        assertEquals("P", t.libLetter)
        assertEquals(7, t.libRev)
        assertEquals("A500", t.machineName)
        val added = CatalogTitle.fromRecord("games", "X", 2600, 1, Json.parseToJsonElement(
            """{"title":"Xor","folder":"X","machine":"A500+","warn":"boot off disk 2","media":{"cover":"media/games/26/2600/cover.png","phone_files":["cover-phone.jpg"]}}""").jsonObject)
        assertEquals("media/games/26/2600/cover-phone.jpg", added.cover)
        assertEquals("A500+", added.machineName)
        assertEquals("A500+", added.playTitle().profile)
        assertEquals("boot off disk 2", added.warn)
        assertEquals("X/Xor", added.key)
    }

    @Test fun slaveUpdateText() {
        val t = CatalogTitle.fromRecord("games", "A", 5, 1, Json.parseToJsonElement(
            """{"title":"Agony","whd":{"dir":"Games/Agony","launch":[],"update":{"adf":"Launcher/whdupdate/games-5.adf","slaves":[{"slave":"Agony.slave","from":"1.2","to":"1.3"}]}}}""").jsonObject)
        assertEquals("Launcher/whdupdate/games-5.adf", t.whd!!.update!!.adf)
        assertEquals("Agony.slave: 1.2 -> 1.3", t.whd!!.update!!.text)
        val done = TitleListWriter.withSlaveUpdated(t.record!!)!!
        val w = done["whd"] as JsonObject
        assertFalse("update" in w)
        assertEquals(1, (w["updated"] as JsonArray).size)
        assertEquals("Games/Agony", (w["dir"] as kotlinx.serialization.json.JsonPrimitive).content)
        assertNull(TitleListWriter.withSlaveUpdated(done))      // nothing waiting any more
        assertNull(CatalogTitle.fromRecord("games", "A", 5, 2, done).whd!!.update)
    }

    @Test fun machineChoice() {
        val rec = Json.parseToJsonElement(game).jsonObject
        val chosen = TitleListWriter.withMachine(rec, "A1200")
        assertTrue(TitleList.compact(chosen).endsWith(""""machine":"A1200"}"""))
        assertFalse("machine" in TitleListWriter.withMachine(chosen, null))
        // the rest of the record stays as it was, in its order
        assertEquals(TitleList.compact(rec), TitleList.compact(TitleListWriter.withMachine(chosen, null)))
    }

    @Test fun picturesToFetch() {
        val dir = kotlin.io.path.createTempDirectory("lib").toFile()
        try {
            File(dir, "version.txt").writeText("5\ngames/P 5\ngames/X 4\n")
            File(dir, "games").mkdirs()
            File(dir, "games/P.txt").writeText("1534\t5\t$game\n1535\t1\t{\"title\":\"No pictures\"}\n")
            File(dir, "games/X.txt").writeText("2600\t4\t{\"title\":\"Xor\",\"media\":{\"phone_files\":[\"cover-phone.jpg\",\"shot-phone.jpg\"]}}\n")
            assertEquals(listOf("packs/games/P.pack", "media/games/26/2600/cover-phone.jpg", "media/games/26/2600/shot-phone.jpg"),
                com.davidclark.retronano.sync.LibrarySync(dir).picturesWanted())
        } finally {
            dir.deleteRecursively()
        }
    }

    @Test fun editDetails() {
        val rec = Json.parseToJsonElement(game).jsonObject
        val (d, why) = TitleListWriter.check(TitleListWriter.Details("  Pang   Deluxe ", " Mitchell ", "", "1990", " Fun. \n", true))
        assertNull(why)
        val out = TitleListWriter.withDetails(rec, d!!)
        val t = CatalogTitle.fromRecord("games", "P", 1534, 8, out)
        assertEquals("Pang Deluxe", t.title)
        assertEquals("P/Pang", t.key)                   // the key stays: the web launcher knows the title by it
        assertEquals("Mitchell", t.developer)
        assertNull(t.publisher)                          // empty: taken out
        assertEquals("1990", t.year)
        assertEquals("Fun.", t.description)
        assertEquals(true, t.aga)
        assertEquals(listOf("Games/P/Pang.adf"), t.disks!!.map { it.path })
        assertEquals("packs/games/P.pack", t.pack)       // the rest of the record stays
        // a record without a key keeps the one it had before the rename
        val nokey = TitleListWriter.withDetails(Json.parseToJsonElement("""{"title":"Old","folder":"O"}""").jsonObject, d)
        assertEquals("O/Old", (nokey["key"] as kotlinx.serialization.json.JsonPrimitive).content)
        assertEquals(null to "A title is 1-60 characters, without \\ / : * ? \" < > | ;",
            TitleListWriter.check(TitleListWriter.Details("A/B", "", "", "", "", false)))
        assertTrue(TitleListWriter.check(TitleListWriter.Details("", "", "", "", "", false)).first == null)
        assertTrue(TitleListWriter.check(TitleListWriter.Details("X", "", "", "90", "", false)).first == null)
    }

    @Test fun pictureRecord() {
        // a bundled title gets its own cover: the cover's own phone file, the screens' names, a stamp; the bundle stays
        val rec = Json.parseToJsonElement(game).jsonObject
        val dir = TitleList.mediaDir("games", 1534)
        val files = linkedMapOf("cover.jpg" to byteArrayOf(1), "cover-phone.jpg" to byteArrayOf(2),
            "cover-s.jpg" to byteArrayOf(3), "cover-l.jpg" to byteArrayOf(4), "icon-s.565" to byteArrayOf(5), "icon-l.565" to byteArrayOf(6))
        val out = com.davidclark.retronano.library.Pictures.withFiles(rec, dir, files)
        val t = CatalogTitle.fromRecord("games", "P", 1534, 8, out)
        assertEquals("$dir/cover-phone.jpg", t.cover)
        assertNull(t.shot)                                           // it has none: none made up
        assertEquals("packs/games/P.pack", t.pack)                    // the bundle stays (its other pictures)
        val media = out["media"]!!.jsonObject
        assertEquals("$dir/cover.jpg", (media["cover"] as kotlinx.serialization.json.JsonPrimitive).content)
        assertTrue(media["stamp"] != null)
        // the same names with other bytes: another stamp (what makes every copy fetch them again)
        val again = com.davidclark.retronano.library.Pictures.withFiles(out, dir, files + ("cover.jpg" to byteArrayOf(9)))
        assertTrue(again["media"]!!.jsonObject["stamp"] != media["stamp"])
        assertEquals(TitleList.mediaOf("1534\t8\t" + TitleList.compact(out)).size, 1)
        assertEquals(listOf(1534), TitleList.picturesChanged(
            TitleList.mediaOf("1534\t8\t" + TitleList.compact(out)), TitleList.mediaOf("1534\t9\t" + TitleList.compact(again))))
        // a title only moving letter file (not in before) is no replaced picture
        assertEquals(emptyList<Int>(), TitleList.picturesChanged(emptyMap(), mapOf(1534 to "x")))
    }

    @Test fun removeDeletesOwnDisksOnly() {
        // a program's data disk booted with a Workbench: the Workbench disk is shared and stays
        val t = CatalogTitle.fromRecord("utils", "P", 7, 1, Json.parseToJsonElement(
            """{"title":"Pro","folder":"P","disks":[{"label":"WB","path":"Workbench/Workbench 1.3.adf"},""" +
            """{"label":"1","path":"Utils/P/Pro.adf"}]}""").jsonObject)
        assertEquals(listOf("Utils/P/Pro.adf"), TitleListWriter.ownDisks(t))
        val g = CatalogTitle.fromRecord("games", "P", 1534, 8, Json.parseToJsonElement(game).jsonObject)
        assertEquals(listOf("Games/P/Pang.adf"), TitleListWriter.ownDisks(g))
    }

    @Test fun addRules() {
        // the drawn floppy icons are the PC's byte for byte (sha1 of build_esp32_card's icon_disk, 2026-12-09)
        fun sha(b: ByteArray) = java.security.MessageDigest.getInstance("SHA-1").digest(b).joinToString("") { "%02x".format(it) }
        val icons = com.davidclark.retronano.library.Pictures.drawnIcons()
        assertEquals("403d04472a155cfa836b8ca322c6d080ac05ca3a", sha(icons.getValue("icon-s.565")))
        assertEquals("ae7f45fb5b7ab8e12e71c0d2f6b6c3a3056a2bde", sha(icons.getValue("icon-l.565")))
        assertEquals("P", TitleListWriter.folderOf("pang"))
        assertEquals("0", TitleListWriter.folderOf("4D Sports"))
        assertEquals(listOf("Pang.adf"), TitleListWriter.diskNames("Pang", 1))
        assertEquals(listOf("Lure_Disk1.adf", "Lure_Disk2.adf"), TitleListWriter.diskNames("Lure", 2))
        // an FFS boot disk on the default A500: A500+; an AGA title (A1200) or an OFS disk: the default stays
        val ffs = ByteArray(TitleListWriter.ADF_SIZE).also { "DOS".toByteArray().copyInto(it); it[3] = 1 }
        val ofs = ByteArray(TitleListWriter.ADF_SIZE).also { "DOS".toByteArray().copyInto(it) }
        assertEquals("A500+", TitleListWriter.machineFor(false, ffs))
        assertNull(TitleListWriter.machineFor(true, ffs))
        assertNull(TitleListWriter.machineFor(false, ofs))
        // a zip of ADFs: in name order; a wrong size is refused
        val zip = java.io.ByteArrayOutputStream().also { bo ->
            java.util.zip.ZipOutputStream(bo).use { z ->
                for (n in listOf("b/Game_Disk2.adf", "Game_Disk1.adf", "readme.txt")) {
                    z.putNextEntry(java.util.zip.ZipEntry(n)); z.write(if (n.endsWith(".txt")) byteArrayOf(1) else ofs); z.closeEntry()
                }
            }
        }.toByteArray()
        assertEquals(listOf("Game_Disk1.adf", "Game_Disk2.adf"), TitleListWriter.disksIn("Game.zip", zip).map { it.first })
        assertTrue(runCatching { TitleListWriter.disksIn("x.adf", ByteArray(10)) }.isFailure)
    }

    @Test fun icon565() {
        // white, pure red, pure blue: RGB565 little-endian, as build_esp32_card.rgb565
        val b = com.davidclark.retronano.library.Pictures.rgb565(intArrayOf(0xFFFFFFFF.toInt(), 0xFFFF0000.toInt(), 0xFF0000FF.toInt()))
        assertEquals(listOf(0xFF, 0xFF, 0x00, 0xF8, 0x1F, 0x00), b.map { it.toInt() and 0xFF })
    }

    @Test fun answerLine() {
        assertEquals("OK 190", TitleListWriter.answer(listOf("some console line", "OK 190")))
        assertEquals("ERROR: CHANGED 7", TitleListWriter.answer(listOf("ERROR: CHANGED 7", "[net] x")))
        assertNull(TitleListWriter.answer(listOf("nothing")))
    }

    @Test fun systemMachines() {
        val s = SystemInfo.parse("""{"system":"Amiga-1","profiles":["A500","A1200","Gone"],"machines":{"A1200":{"T":1,"K":1},"A500":{"T":0},"Extra":{"T":0}},"whd":{"workbench":"Workbench 3.1 HD","profile":"A1200","options":{"I":1},"hdd":["HDD/system.hdf","HDD/games.hdf"]}}""")
        assertEquals(listOf("A500", "A1200", "Extra"), s.profiles)
        assertEquals(mapOf("T" to 1, "K" to 1), s.machines["A1200"])
        assertEquals("Launcher/whdlaunch.adf", s.whd!!.adf)
        assertEquals(listOf("HDD/system.hdf", "HDD/games.hdf"), s.whd!!.hdd)
    }

    @Test fun noMachinesRefusesPlay() {
        val t = CatalogTitle.fromRecord("games", "P", 1534, 7, Json.parseToJsonElement(game).jsonObject)
        try {
            PlayPlan.make(t.playTitle(), emptyMap(), emptyMap())
            error("Play went ahead without machines")
        } catch (e: StepsError) {
            assertTrue(e.message!!.contains("No machines"))
        }
        try {
            PlayPlan.make(t.playTitle().copy(profile = "A3000"), emptyMap(), MACHINES)
            error("Play went ahead with an unknown machine")
        } catch (e: StepsError) {
            assertTrue(e.message!!.contains("A3000"))
        }
    }

    /** The web launcher's copy of Amiga-1's list on this PC (web/cache/amiga-1), when it is there: every record reads,
     *  every playable title plans with the list's own machines, and its pictures are found in the bundles. */
    @Test fun realList() {
        val root = generateSequence(File("").absoluteFile) { it.parentFile }.map { File(it, "web/cache/amiga-1") }
            .firstOrNull { File(it, "version.txt").exists() }
        assumeTrue("web/cache/amiga-1 not there", root != null)
        val v = TitleList.Versions.parse(File(root, "version.txt").readText())
        val sys = SystemInfo.parse(File(root, "system.json").readText())
        assertTrue(sys.machines.isNotEmpty())
        val packs = generateSequence(File("").absoluteFile) { it.parentFile }
            .map { File(it, "sd-staging/library/amiga-1/Launcher/library") }.firstOrNull { File(it, "packs").isDirectory }
        val packed = mutableSetOf<String>()
        packs?.let { p -> File(p, "packs").walkTopDown().filter { it.extension == "pack" }.forEach { packed += PicturePack.readIndex(it).files.keys } }
        var titles = 0
        var pictures = 0
        var missing = 0
        for (key in v.keys.keys) {
            val f = File(root, "$key.txt")
            if (!f.isFile) continue
            for (line in TitleList.parseLetterFile(f.readText())) {
                val t = CatalogTitle.fromRecord(key.substringBefore('/'), key.substringAfter('/'), line.entry, line.rev, line.record())
                if (t.unsupported == null) PlayPlan.make(t.playTitle(), emptyMap(), sys.machines)
                titles++
                for (rel in listOfNotNull(t.cover, t.shot)) {
                    if (t.pack != null && !rel.endsWith("-phone.jpg")) { if (rel in packed) pictures++ else missing++ }
                }
            }
        }
        println("real list: version ${v.top}, $titles titles, ${sys.profiles}, $pictures pictures in bundles, $missing not found")
        val lines = v.keys.keys.sumOf { k ->
            File(root, "$k.txt").takeIf { it.isFile }?.readLines()?.count { l -> l.substringBefore('\t').toIntOrNull() != null } ?: 0
        }
        assertEquals("every line of every letter file", lines, titles)
        assertTrue(titles > 1000)
        if (packs != null) assertTrue("$missing of ${pictures + missing} pictures not in a bundle", missing * 100 <= pictures)
    }
}
