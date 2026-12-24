package com.davidclark.retronano.play

import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.intOrNull

/**
 * The Machines page's rules (web/server.py core_menu / machines_state / machine_edit): the machines are system.json's
 * "machines" (each a map of `set` letters) in "profiles" order; the choices for each setting come from the core
 * itself (the Pico's `menu`, ble2b64 on). A change is a new system.json, put on the card (`lib system`).
 */
object Machines {
    /** CPU, chipset, Kickstart, chip/slow/fast RAM, turbo, turbo data, video, IDE, drives. */
    const val KEYS = "TCKYXQZUVID"

    data class Option(val id: String, val label: String, val values: List<Pair<Int, String>>, val reset: Boolean)

    /** `menu`: "<id>\t<page>\t<label>\t<needs reset>\t<v=label|...>" lines, then "end"; null if it did not end (old firmware). */
    fun parseMenu(lines: List<String>): Map<String, Option>? {
        val menu = LinkedHashMap<String, Option>()
        var ended = false
        for (l in lines) {
            if (l == "end") { ended = true; continue }
            val f = l.split("\t")
            if (f.size == 5 && f[0].length == 1) {
                val vals = f[4].split("|").mapNotNull { x ->
                    val v = x.substringBefore('=')
                    v.toIntOrNull()?.let { it to x.substringAfter('=', "") }
                }
                menu[f[0]] = Option(f[0], f[2].trimEnd(':'), vals, f[3] == "1")
            }
        }
        return if (ended && menu.isNotEmpty()) menu else null
    }

    /** The settings a machine has, in the page's order: Kickstart from the card's own ("kickstarts" in system.json),
     *  IDE and drives with "Automatic" (not set). */
    fun options(menu: Map<String, Option>, kickstarts: Map<String, String>): List<Option> = KEYS.mapNotNull { c ->
        val k = c.toString()
        val m = menu[k] ?: return@mapNotNull null
        when (k) {
            "K" -> m.copy(values = kickstarts.mapNotNull { (v, n) -> v.toIntOrNull()?.let { it to n } }.sortedBy { it.first })
            "I" -> m.copy(values = listOf(-1 to "Automatic") + m.values)
            "D" -> m.copy(label = "Floppy drives", values = listOf(-1 to "Auto (one per disk)") + m.values)
            else -> m
        }
    }

    fun kickstarts(sys: JsonObject): Map<String, String> =
        (sys["kickstarts"] as? JsonObject)?.mapNotNull { (k, v) -> (v as? JsonPrimitive)?.content?.let { k to it } }?.toMap() ?: emptyMap()

    fun machines(sys: JsonObject): Map<String, Map<String, Int>> =
        (sys["machines"] as? JsonObject)?.mapNotNull { (n, v) ->
            (v as? JsonObject)?.let { m -> n to m.mapNotNull { (k, x) -> (x as? JsonPrimitive)?.intOrNull?.let { k to it } }.toMap() }
        }?.toMap() ?: emptyMap()

    /** The machines in "profiles" order (then any other). */
    fun order(sys: JsonObject): List<String> {
        val defs = machines(sys)
        val listed = (sys["profiles"] as? JsonArray)?.mapNotNull { (it as? JsonPrimitive)?.content }?.filter { it in defs } ?: emptyList()
        return listed + defs.keys.filter { it !in listed }
    }

    class Refused(message: String) : Exception(message)

    /** system.json after [action] ("set", "add" a copy of [copyOf], "remove") on machine [name]; [used] how many titles
     *  play on it. [values]: setting -> value, -1 for IDE / drives = not set (automatic). */
    fun edit(sys: JsonObject, action: String, name0: String, values: Map<String, Int>, copyOf: String?, menu: Map<String, Option>?,
             used: Int): JsonObject {
        val name = name0.trim().split(Regex("\\s+")).filter { it.isNotEmpty() }.joinToString(" ")
        val defs = LinkedHashMap(machines(sys))
        val names = order(sys).toMutableList()
        val ks = kickstarts(sys)
        when (action) {
            "remove" -> {
                if (name !in defs) throw Refused("no machine called $name")
                if (used > 0) throw Refused("$used title(s) use $name: give them another machine first")
                defs.remove(name); names.remove(name)
            }
            "add", "set" -> {
                val d = LinkedHashMap<String, Int>()
                if (action == "add") {
                    if (name.length !in 1..20 || name.any { it in "\"\\/\t" }) throw Refused("a machine name is 1-20 characters")
                    if (name in defs) throw Refused("there is already a machine called $name")
                    d.putAll(defs[copyOf] ?: throw Refused("copy which machine?"))
                    names += name
                } else d.putAll(defs[name] ?: throw Refused("no machine called $name"))
                for ((k, v) in values) {
                    if (k.length != 1 || k !in KEYS) throw Refused("$k: not a machine setting")
                    if (k in "ID" && v == -1) { d.remove(k); continue }
                    if (k == "K" && v.toString() !in ks) throw Refused("no Kickstart in slot $v on this card")
                    if (menu != null && k != "K" && menu[k]?.values?.none { it.first == v } == true)
                        throw Refused("${menu.getValue(k).label}: no such value $v")
                    d[k] = v
                }
                defs[name] = d
            }
            else -> throw Refused("no such action")
        }
        return JsonObject(sys + mapOf(
            "profiles" to JsonArray(names.map { JsonPrimitive(it) }),
            "machines" to JsonObject(names.associateWith { n -> JsonObject(defs.getValue(n).mapValues { JsonPrimitive(it.value) }) }),
        ))
    }
}
