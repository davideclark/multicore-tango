package com.davidclark.retronano.play

import com.davidclark.retronano.library.CatalogTitle
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.intOrNull

/** One drive of a title's plan: one of its disks (index into its disks), empty, or one of My disks (by name). */
sealed class Slot {
    data class Disk(val k: Int) : Slot()
    data object Empty : Slot()
    data class Mine(val name: String) : Slot()
}

/**
 * Floppy drives per title and the disk plan (2026-12-14), as `web/server.py` `drives_why()` / `plan_of()` and the
 * screens: the title's own count ("drives" 1-4 in its record) > its machine's D (0-3 in system.json) > automatic, one
 * drive per disk up to 4 (a hard-disk or system title 2). The plan ("plan": per drive a disk index, -1 empty, or a My
 * disks name) says which disk Play puts in each drive; without one, Disk 1 in DF0, Disk 2 in DF1...
 */
object DrivePlan {
    /** A My disks name as the Pico makes them (1-30 characters, no path). */
    fun myDiskName(n: String) = n.length in 1..30 && n.none { it in "/\\:\"" }

    /** The title's own drive count, or null. */
    fun own(t: CatalogTitle): Int? =
        ((t.record?.get("drives") as? JsonPrimitive)?.takeIf { !it.isString })?.intOrNull?.takeIf { it in 1..4 }

    /** The drives it plays with. [useOwn] false: what it would be without its own choice (its default). */
    fun count(t: CatalogTitle, machines: Map<String, Map<String, Int>>, useOwn: Boolean = true): Int {
        if (useOwn) own(t)?.let { return it }
        machines[t.machineName]?.get("D")?.takeIf { it in 0..3 }?.let { return it + 1 }
        if (!t.hdd.isNullOrEmpty() || t.system == true) return 2
        return (t.disks?.size ?: 0).coerceIn(1, 4)
    }

    /** Whether the record has a plan of its own. */
    fun hasOwnPlan(t: CatalogTitle) = t.record?.get("plan") is JsonArray

    private fun slotOf(e: JsonElement?, disks: Int): Slot? {
        val p = e as? JsonPrimitive ?: return null
        if (p.isString) return if (myDiskName(p.content)) Slot.Mine(p.content) else null
        val k = p.intOrNull ?: return null
        return when { k == -1 -> Slot.Empty; k in 0 until disks -> Slot.Disk(k); else -> null }
    }

    /** One slot per drive: the saved plan where it is good, else disk k in DF(k) when not used already. */
    fun plan(t: CatalogTitle, machines: Map<String, Map<String, Int>>, useOwn: Boolean = true,
             n: Int = count(t, machines)): List<Slot> {
        val disks = t.disks?.size ?: 0
        val saved = if (useOwn) t.record?.get("plan") as? JsonArray else null
        val plan = MutableList<Slot?>(n) { d -> slotOf(saved?.getOrNull(d), disks) }
        for (d in 0 until n) if (plan[d] == null) plan[d] = if (d < disks && Slot.Disk(d) !in plan) Slot.Disk(d) else Slot.Empty
        return plan.map { it!! }
    }

    /** [plan] with [slot] in drive [drive]: a disk taken from another drive swaps with what was there. */
    fun choose(plan: List<Slot>, drive: Int, slot: Slot): List<Slot> {
        val p = plan.toMutableList()
        if (drive !in p.indices || p[drive] == slot) return p
        val o = if (slot is Slot.Empty) -1 else p.indexOf(slot)
        if (o >= 0) p[o] = p[drive]
        p[drive] = slot
        return p
    }

    fun json(plan: List<Slot>) = JsonArray(plan.map {
        when (it) { is Slot.Disk -> JsonPrimitive(it.k); Slot.Empty -> JsonPrimitive(-1); is Slot.Mine -> JsonPrimitive(it.name) }
    })

    /** The record with its own drive count ([n] null, or its default: taken out, so its default applies). */
    fun withDrives(rec: JsonObject, t: CatalogTitle, machines: Map<String, Map<String, Int>>, n: Int?): JsonObject =
        if (n == null || n == count(t, machines, useOwn = false)) JsonObject(rec - "drives")
        else JsonObject(rec + ("drives" to JsonPrimitive(n)))

    /** The record with [plan] (null, or exactly the default: taken out). */
    fun withPlan(rec: JsonObject, t: CatalogTitle, machines: Map<String, Map<String, Int>>, plan: List<Slot>?): JsonObject {
        val n = count(t, machines)
        return if (plan == null || plan.size == n && plan == plan(t, machines, useOwn = false)) JsonObject(rec - "plan")
        else JsonObject(rec + ("plan" to json(plan)))
    }

    /** The card path Play mounts for a slot; null: the drive is left empty. */
    fun path(t: CatalogTitle, s: Slot): String? = when (s) {
        is Slot.Disk -> t.disks?.getOrNull(s.k)?.path
        Slot.Empty -> null
        is Slot.Mine -> "${Steps.SAVED_DIR}/${s.name}.adf"
    }

    /** What Play needs for [t] with its drives and plan (Play and Boot; Play WHDLoad keeps its own 2 drives). */
    fun playTitle(t: CatalogTitle, machines: Map<String, Map<String, Int>>): PlayTitle {
        val plan = plan(t, machines)
        return t.playTitle().copy(mounts = plan.map { path(t, it) }, writable = plan.any { it is Slot.Mine })
    }

    /** "1" or "A" reads "Disk 1" / "Disk A"; a named disk (Workbench's Fonts) keeps its name. */
    fun diskName(label: String) = label.trim().let { if (it.length <= 2) "Disk $it" else it }
}
