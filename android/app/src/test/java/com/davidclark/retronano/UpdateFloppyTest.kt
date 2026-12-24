package com.davidclark.retronano

import com.davidclark.retronano.library.UpdateFloppy
import com.davidclark.retronano.library.UpdateFloppy.Done
import org.junit.Assert.assertEquals
import org.junit.Assume.assumeTrue
import org.junit.Test
import java.io.File

/** As ios/RetroNano RetroNanoTests/UpdateFloppyTests.swift. */
class UpdateFloppyTest {
    /** As tools/whdupdate.py amiga_hash(): each name on the update floppy's root has its own slot. */
    @Test fun hashSlots() {
        assertEquals(33, UpdateFloppy.hashSlot("launch"))
        assertEquals(61, UpdateFloppy.hashSlot("new"))
        assertEquals(10, UpdateFloppy.hashSlot("done"))
        assertEquals(42, UpdateFloppy.hashSlot("reports"))
    }

    private fun root(names: List<String>) = ByteArray(512).also { b ->
        b[3] = 2            // T_HEADER
        b[511] = 1          // ST_ROOT
        for (n in names) b[24 + 4 * UpdateFloppy.hashSlot(n) + 3] = 0x70   // a block number
    }

    @Test fun states() {
        assertEquals(Done.NOT_DONE, UpdateFloppy.state(root(listOf("launch", "new", "reports"))))
        assertEquals(Done.DONE, UpdateFloppy.state(root(listOf("launch", "new", "reports", "done"))))
        assertEquals("an older floppy", Done.UNKNOWN, UpdateFloppy.state(root(listOf("launch", "new"))))
        assertEquals("not a root block", Done.UNKNOWN, UpdateFloppy.state(ByteArray(512)))
        assertEquals(Done.UNKNOWN, UpdateFloppy.state(ByteArray(100)))
    }

    /** The floppies tools/build_whdupdate_disks.py made for Amiga-1 (sd-staging/tang-whdupdate), when they are there:
     *  fresh from the PC, so each has "reports" and no "done". */
    @Test fun builtFloppies() {
        val dir = generateSequence(File("").absoluteFile) { it.parentFile }
            .map { File(it, "sd-staging/tang-whdupdate/Launcher/whdupdate") }.firstOrNull { it.isDirectory }
        assumeTrue("sd-staging/tang-whdupdate not built", dir != null)
        val adfs = dir!!.listFiles { f -> f.name.endsWith(".adf") }!!
        assumeTrue(adfs.isNotEmpty())
        val states = adfs.map { f ->
            f.inputStream().use { it.skip(UpdateFloppy.ROOT_BLOCK * 512L); UpdateFloppy.state(it.readNBytes(512)) }
        }
        println("UpdateFloppy: ${adfs.size} floppies, ${states.groupingBy { it }.eachCount()}")
        assertEquals(adfs.size, states.count { it == Done.NOT_DONE })
    }
}
