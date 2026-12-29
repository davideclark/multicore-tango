package com.davidclark.retronano

import com.davidclark.retronano.play.PicoSetup
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** The Pico's WiFi and controller replies, in the formats its shell prints (read from Amiga-1, 2026-12-14). */
class PicoSetupTest {
    @Test fun status() {
        val s = PicoSetup.status(listOf("connected: My Office  192.168.1.68  -48 dBm"))
        assertEquals(PicoSetup.WifiStatus(true, "My Office", "192.168.1.68", -48, "connected: My Office  192.168.1.68  -48 dBm"), s)
        assertFalse(PicoSetup.status(listOf("not connected (trying Home)")).connected)
        assertEquals("not connected (trying Home)", PicoSetup.status(listOf("not connected (trying Home)")).text)
    }

    @Test fun saved() {
        assertEquals(listOf(PicoSetup.Saved("myoffice", true, false), PicoSetup.Saved("My Phone", false, false),
            PicoSetup.Saved("Cafe", false, true)),
            PicoSetup.saved(listOf("1* myoffice", "2  My Phone", "3  Cafe (no password)", "(* = connected)")))
    }

    @Test fun scan() {
        val f = PicoSetup.scan(listOf("scanning...",
            "myoffice                          -40 dBm  ch  1  WPA2            [saved]",
            "Home                              -74 dBm  ch  6  WPA2"))
        assertEquals(listOf(PicoSetup.Found("myoffice", -40, 1, "WPA2", true), PicoSetup.Found("Home", -74, 6, "WPA2", false)), f)
    }

    @Test fun pads() {
        val (p, scanning) = PicoSetup.pads(listOf("pad u0 usb 12cf:0c05 - 0 connected Mouse",
            "pad b0 bt aa:bb:cc:dd:ee:ff 80 1 connected Wireless Controller", "scanning"))
        assertTrue(scanning)
        assertEquals(PicoSetup.Pad("u0", false, "12cf:0c05", null, 0, true, "Mouse"), p[0])
        assertEquals(PicoSetup.Pad("b0", true, "aa:bb:cc:dd:ee:ff", 80, 1, true, "Wireless Controller"), p[1])
    }

    @Test fun names() {
        for (n in listOf("Multicore-1", "a", "Lounge Amiga 2", "12345678901234567890")) assertTrue(n, PicoSetup.goodName(n))
        for (n in listOf("", " ", "- -", "123456789012345678901", "Dave's", "Café", "a_b")) assertFalse(n, PicoSetup.goodName(n))
        assertEquals(listOf(null, "charging", "full, on the cable"), listOf(0, 1, 2).map { PicoSetup.power(it) })
    }

    @Test fun quoting() {
        assertEquals("\"Dave's \\\"5G\\\"\"", PicoSetup.quote("Dave's \"5G\""))
    }
}
