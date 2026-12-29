package com.davidclark.retronano.play

/**
 * The Pico's own WiFi networks and Bluetooth controllers, read from its shell as web/server.py wifi_state() /
 * wifi_scan() / pads_state() do (`wifi status`, `wifi list`, `wifi scan`, `bt list`). Pure: tested without a Pico.
 */
object PicoSetup {
    data class WifiStatus(val connected: Boolean, val ssid: String = "", val ip: String = "", val rssi: Int? = null, val text: String = "")
    data class Saved(val ssid: String, val connected: Boolean, val noPassword: Boolean)
    data class Found(val ssid: String, val rssi: Int, val channel: Int, val security: String, val saved: Boolean)
    data class Pad(val id: String, val bluetooth: Boolean, val address: String, val battery: Int?, val power: Int,
                   val connected: Boolean, val name: String)

    /** One quoted argument of a Pico shell command (as the screens' wifiparse::quote). */
    fun quote(s: String) = "\"" + s.replace("\\", "\\\\").replace("\"", "\\\"") + "\""

    fun status(lines: List<String>): WifiStatus {
        var st = WifiStatus(false)
        for (l in lines) {
            if (l.startsWith("connected:")) {
                var rest = l.substring(10).trim()
                var rssi: Int? = null
                Regex("\\s(-?\\d+) dBm$").find(rest)?.let { m -> rssi = m.groupValues[1].toInt(); rest = rest.substring(0, m.range.first).trim() }
                val ssid = rest.substringBeforeLast(' ', "").trim()
                val ip = rest.substringAfterLast(' ')
                st = WifiStatus(true, ssid.ifEmpty { ip }, if (ssid.isNotEmpty()) ip else "", rssi, l)
            } else if (l.startsWith("not connected")) st = st.copy(text = l)
        }
        return st
    }

    fun saved(lines: List<String>): List<Saved> = lines.mapNotNull { l ->
        val m = Regex("^(\\d+)(\\*?)\\s+(.*)$").find(l) ?: return@mapNotNull null
        var name = m.groupValues[3].trim()
        val nopw = name.endsWith("(no password)")
        if (nopw) name = name.dropLast(13).trim()
        Saved(name, m.groupValues[2].isNotEmpty(), nopw)
    }

    /** `wifi scan`: the SSID in 32 columns, then "<rssi> dBm ch <n> <security> [saved]". */
    fun scan(lines: List<String>): List<Found> = lines.mapNotNull { l ->
        val i = l.indexOf(" dBm")
        if (l.length <= 32 || i < 32) return@mapNotNull null
        val m = Regex("ch\\s*(\\d+)\\s*(.*)$").find(l.substring(i)) ?: return@mapNotNull null
        var sec = m.groupValues[2].trim()
        val saved = sec.endsWith("[saved]")
        if (saved) sec = sec.dropLast(7).trim()
        val rssi = l.substring(32, i).trim().toIntOrNull() ?: return@mapNotNull null
        Found(l.substring(0, 32).trim(), rssi, m.groupValues[1].toInt(), sec, saved).takeIf { it.ssid.isNotEmpty() }
    }

    /** `bt list`: "pad <id> bt|usb <address> <battery|-> <power> connected|... <name>", and "scanning" while it looks. */
    fun pads(lines: List<String>): Pair<List<Pad>, Boolean> {
        val pads = ArrayList<Pad>()
        var scanning = false
        for (l in lines) {
            if (l == "scanning") scanning = true
            val p = l.trim().split(Regex("\\s+"), limit = 8)
            if (p.size >= 7 && p[0] == "pad") {
                pads += Pad(p[1], p[2] == "bt", p[3], if (p[4] == "-") null else p[4].toIntOrNull(), p[5].toIntOrNull() ?: 0,
                    p[6] == "connected", p.getOrElse(7) { "" })
            }
        }
        return pads to scanning
    }

    /** The system's name as the Pico takes it: 1-20 letters, digits, spaces and -, at least one letter or digit. */
    fun goodName(n: String) = n.length in 1..20 && n.all { it in 'a'..'z' || it in 'A'..'Z' || it in '0'..'9' || it == ' ' || it == '-' } &&
        n.any { it != ' ' && it != '-' }

    /** What a pad's <power> means (as the screens say it), null: running on its battery. */
    fun power(p: Int) = when (p) { 0 -> null; 1 -> "charging"; else -> "full, on the cable" }

    /** A WiFi password the Pico takes (WPA2: 8 to 63 characters). */
    fun goodPassword(p: String) = p.length in 8..63
}
