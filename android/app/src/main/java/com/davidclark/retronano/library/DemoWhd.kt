package com.davidclark.retronano.library

import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonObject

/** The WHDLoad details of the demos on demos.hdf (assets/amiga/demo_whd.json, made by tools/make_demo_whd.py), for a system
 *  whose list doesn't have them. Only shown: the title's `record`, which goes back to the card, stays as the list has it. */
object DemoWhd {
    private const val DISK = "demos.hdf"

    fun parse(text: String): Map<String, CatalogTitle.Whd> =
        Json.parseToJsonElement(text).jsonObject.mapValues { CatalogTitle.Whd.parse(it.value as JsonObject) }

    /** Only on a system with the demos disk: one of its Workbenches mounts it. The list's own details go first. */
    fun fill(sections: Map<String, List<CatalogTitle>>, known: Map<String, CatalogTitle.Whd>): Map<String, List<CatalogTitle>> {
        val has = sections["workbench"].orEmpty().any { t -> t.hdd.orEmpty().any { it.endsWith("/$DISK", ignoreCase = true) } }
        if (!has || known.isEmpty()) return sections
        return sections + ("demos" to sections["demos"].orEmpty().map { t ->
            if (t.whd == null) known[t.key]?.let { t.copy(whd = it) } ?: t else t
        })
    }
}
