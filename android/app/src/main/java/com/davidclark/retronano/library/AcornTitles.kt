package com.davidclark.retronano.library

import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.intOrNull

/** What the pages need from an Acorn title's record (docs/card-format-acorn.md). The title itself is a [CatalogTitle], so the
 *  lists, searches and pictures are the Amiga's. */
object AcornTitles {
    private fun JsonObject.text(k: String) = (this[k] as? JsonPrimitive)?.contentOrNull?.ifEmpty { null }
    private fun JsonObject.int(k: String) = (this[k] as? JsonPrimitive)?.intOrNull
    private fun JsonObject.on(k: String) = (this[k] as? JsonPrimitive)?.booleanOrNull == true

    fun id(t: CatalogTitle) = "${t.section}/${t.entry}"
    /** A disk being added, by whichever launcher. */
    fun isAdding(t: CatalogTitle) = t.record?.on("adding") == true
    fun isMore(t: CatalogTitle) = t.record?.on("more") == true

    /** The title as the pages show it; null: a disk being added. Its folder is its title's letter (a disk's letter file is its
     *  hundreds, [CatalogTitle.libLetter]). */
    fun forPages(t: CatalogTitle): CatalogTitle? {
        val rec = t.record ?: return null
        if (isAdding(t)) return null
        return t.copy(folder = TitleListWriter.folderOf(t.title), added = rec["added"] != null,
            publisher = t.publisher ?: if (t.section == "disks") "Disk ${t.entry}" else null)
    }

    fun notes(r: JsonObject) = r.text("notes")
    fun tested(r: JsonObject) = r.text("tested")
    fun genre(r: JsonObject) = r.text("genre")
    fun collections(r: JsonObject) = (r["collections"] as? JsonArray)?.mapNotNull { (it as? JsonPrimitive)?.contentOrNull }?.joinToString(", ")
    fun instructions(r: JsonObject) = r.text("instructions")
    fun ownAbout(r: JsonObject) = r.text("about")
    private fun wiki(r: JsonObject) = r["wiki"] as? JsonObject
    fun wikiText(r: JsonObject) = wiki(r)?.text("text")
    fun wikiTitle(r: JsonObject) = wiki(r)?.text("title")
    fun wikiUrl(r: JsonObject) = wiki(r)?.text("url")
    fun about(r: JsonObject) = ownAbout(r) ?: wikiText(r)
    fun profile(r: JsonObject) = r.text("profile") ?: "beeb"
    fun name(disk: JsonObject) = disk.text("name")
    fun first(disk: JsonObject) = disk.int("first")
    fun second(disk: JsonObject) = disk.int("second")
    /** The number of the disk it is on; null for the Atom. */
    fun disk(t: CatalogTitle) = if (t.section == "disks") t.entry else t.record?.int("disk")
}
