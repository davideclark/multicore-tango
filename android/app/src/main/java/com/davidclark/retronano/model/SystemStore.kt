package com.davidclark.retronano.model

import android.content.Context
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.davidclark.retronano.link.BatchResult
import com.davidclark.retronano.link.LinkKind
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.longOrNull
import java.util.UUID

/**
 * A system the phone has talked to: our own id + its name + its Bluetooth address + hostname and WiFi address.
 * If the address changes it is matched on the advertised name. Port of ios/RetroNano Model/SystemStore.swift.
 */
data class SavedSystem(
    val id: String = UUID.randomUUID().toString(),
    val name: String,
    val bleId: String? = null,
    /** From `name` ("host: amiga-1"); telnet goes to "<host>.local" when no address is known. */
    val host: String? = null,
    /** From `wifi status` ("connected: <ssid> <ip> <rssi> dBm"). Tried before the hostname, as the screens do. */
    val ip: String? = null,
    val ssid: String? = null,
    val lastLink: LinkKind? = null,
    val lastSeen: Long? = null,
) {
    /** Where telnet should go: the last reported address, else the mDNS name. */
    val telnetHosts: List<String>
        get() = buildList {
            if (!ip.isNullOrEmpty()) add(ip)
            if (!host.isNullOrEmpty()) add(if (host.endsWith(".local")) host else "$host.local")
        }

    fun toJson() = JsonObject(buildMap {
        put("id", JsonPrimitive(id)); put("name", JsonPrimitive(name))
        bleId?.let { put("bleId", JsonPrimitive(it)) }
        host?.let { put("host", JsonPrimitive(it)) }
        ip?.let { put("ip", JsonPrimitive(it)) }
        ssid?.let { put("ssid", JsonPrimitive(it)) }
        lastLink?.let { put("lastLink", JsonPrimitive(it.name)) }
        lastSeen?.let { put("lastSeen", JsonPrimitive(it)) }
    })

    companion object {
        fun fromJson(o: JsonObject): SavedSystem? {
            fun s(k: String) = (o[k] as? JsonPrimitive)?.takeIf { it.isString }?.content
            return SavedSystem(
                id = s("id") ?: return null, name = s("name") ?: return null, bleId = s("bleId"), host = s("host"),
                ip = s("ip"), ssid = s("ssid"),
                lastLink = s("lastLink")?.let { n -> LinkKind.entries.firstOrNull { it.name == n } },
                lastSeen = (o["lastSeen"] as? JsonPrimitive)?.longOrNull,
            )
        }
    }
}

class SystemStore(context: Context) {
    private val prefs = context.getSharedPreferences("systems", Context.MODE_PRIVATE)
    private val key = "savedSystems.v1"

    var systems by mutableStateOf<List<SavedSystem>>(emptyList())
        private set

    init {
        systems = try {
            prefs.getString(key, null)?.let { t ->
                Json.parseToJsonElement(t).jsonArray.mapNotNull { SavedSystem.fromJson(it.jsonObject) }
            } ?: emptyList()
        } catch (_: Exception) {
            emptyList()
        }
    }

    fun system(id: String) = systems.firstOrNull { it.id == id }

    /** The saved system for a Pico seen over Bluetooth: by its address, else by its advertised name. */
    fun match(bleId: String, name: String?): SavedSystem? {
        systems.firstOrNull { it.bleId == bleId }?.let { return it }
        if (name.isNullOrEmpty()) return null
        return systems.firstOrNull { it.name.equals(name, ignoreCase = true) }
    }

    /** Finds or creates the saved system for a Pico seen over Bluetooth. */
    fun remember(bleId: String, name: String?): SavedSystem {
        match(bleId, name)?.let { s ->
            if (s.bleId != bleId) { val n = s.copy(bleId = bleId); save(n); return n }
            return s
        }
        val s = SavedSystem(name = name ?: "Unnamed system", bleId = bleId)
        save(s)
        return s
    }

    fun save(s: SavedSystem) {
        systems = if (systems.any { it.id == s.id }) systems.map { if (it.id == s.id) s else it } else systems + s
        persist()
    }

    fun forget(id: String) {
        systems = systems.filter { it.id != id }
        persist()
    }

    private fun persist() {
        prefs.edit().putString(key, JsonArray(systems.map { it.toJson() }).toString()).apply()
    }

    /** Learns what a batch told us: name and host from `name`, the address from `wifi status`. */
    fun learn(id: String, result: BatchResult) {
        var s = system(id) ?: return
        for (r in result.replies) {
            when (r.command) {
                "name" -> for (l in r.lines) {
                    value(l, "name:")?.let { v -> if (v.isNotEmpty() && v != "(none)") s = s.copy(name = v) }
                    value(l, "host:")?.let { v -> if (v.isNotEmpty()) s = s.copy(host = v) }
                }
                "wifi status", "wifi" -> parseWifiStatus(r.lines)?.let { (ssid, ip) -> s = s.copy(ip = ip, ssid = ssid) }
            }
        }
        if (result.failure == null || result.replies.isNotEmpty()) {
            s = s.copy(lastLink = result.link, lastSeen = System.currentTimeMillis())
        }
        save(s)
    }

    companion object {
        private fun value(line: String, prefix: String): String? =
            if (line.lowercase().startsWith(prefix)) line.substring(prefix.length).trim() else null

        /** "connected: <ssid> <ip> <rssi> dBm" (the ssid may contain spaces), as `esp32/src/wifiparse.h` reads it. */
        fun parseWifiStatus(lines: List<String>): Pair<String, String>? {
            for (raw in lines) {
                val l = raw.trim()
                if (!l.startsWith("connected:")) continue
                var rest = l.removePrefix("connected:").trim()
                if (rest.endsWith(" dBm")) {
                    rest = rest.dropLast(4).trim()
                    val sp = rest.lastIndexOf(' ')
                    if (sp >= 0) rest = rest.substring(0, sp).trim()
                }
                val sp = rest.lastIndexOf(' ')
                if (sp < 0) return null
                return rest.substring(0, sp).trim() to rest.substring(sp + 1)
            }
            return null
        }
    }
}
