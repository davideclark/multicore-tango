package com.davidclark.retronano.library.lookup

import java.text.Normalizer

/**
 * Finding a game's cover, screenshot, text and manual, as tools/fetch_media.py: OpenRetro has no API, so its public
 * pages are read (the letter index to find the game, then the game page); manuals come from the Internet Archive's
 * amiga_games_manual collection. This part is pure (titles, matching, the pages' HTML), so it is tested against the
 * Python; [Lookup] does the fetching.
 */
object OpenRetro {
    const val BASE = "https://openretro.org"
    const val ARCHIVE = "https://archive.org"
    const val MANUALS = "amiga_games_manual"
    private val DOC_WORDS = setOf("manual", "quick", "reference", "card", "comic", "guide", "hint", "hints", "codes", "code",
        "copy", "map", "maps", "instructions", "booklet", "solution", "technical", "supplement",
        "addendum", "poster", "installation", "keyboard", "player", "players", "data", "user")
    private const val LANGS = "(?:ENG|EN|DE|FR|IT|ES|NL|DK|SE|PL|PT|FI|NO)"
    private val EDITION_WORDS = setOf("deluxe", "special", "edition", "professional", "pro", "trilogy", "collection", "enhanced")
    private val ROMAN = mapOf("i" to "1", "ii" to "2", "iii" to "3", "iv" to "4", "v" to "5", "vi" to "6", "vii" to "7", "viii" to "8")
    private val LINK_SITES = linkedMapOf("hol.abime.net/" to "Hall of Light", "lemonamiga.com" to "Lemon Amiga",
        "mobygames.com" to "MobyGames", "wikipedia.org" to "Wikipedia")

    /** ASCII the way our file names spell it: Glücksrad -> Gluecksrad, Alien³ -> Alien3. */
    fun fold(text: String): String {
        var t = text
        for ((a, b) in listOf("ä" to "ae", "ö" to "oe", "ü" to "ue", "Ä" to "Ae", "Ö" to "Oe", "Ü" to "Ue", "ß" to "ss")) t = t.replace(a, b)
        return Normalizer.normalize(t, Normalizer.Form.NFKD).filter { Character.getType(it) != Character.NON_SPACING_MARK.toInt() }
    }

    /** Comparison form of a title; bracketed tags ([AGA], (Virgin)) dropped unless [brackets]. */
    fun norm(title: String, brackets: Boolean = false): String {
        var t = if (brackets) fold(title) else fold(title).replace(Regex("\\[[^\\]]*\\]|\\([^)]*\\)"), " ")
        // "Bard's Tale II, The - The Destiny Knight" -> "The Bard's Tale II - ..."
        t = Regex("^(.*?), (the|a|an|le|la|les|der|die|das)( - .*)?$", RegexOption.IGNORE_CASE).replace(t.trim()) {
            "${it.groupValues[2]} ${it.groupValues[1]}${it.groupValues[3]}"
        }
        t = t.lowercase().replace("&", " and ").replace("$", "s")
        t = t.replace(Regex("[^a-z0-9]+"), " ")
        return t.replace(Regex("^(the|a|an) "), "").trim()
    }

    /** norm() with roman numerals as digits: Xenon II == Xenon 2. */
    fun normNum(title: String, brackets: Boolean = false) =
        norm(title, brackets).split(" ").filter { it.isNotEmpty() }.joinToString(" ") { ROMAN[it] ?: it }

    fun keys(title: String) = setOf(normNum(title), normNum(title, brackets = true))

    /** difflib.SequenceMatcher(None, a, b).ratio() (Ratcliff/Obershelp; no junk, as difflib for strings this short). */
    fun ratio(a: String, b: String): Double {
        if (a.isEmpty() && b.isEmpty()) return 1.0
        fun matches(alo: Int, ahi: Int, blo: Int, bhi: Int): Int {
            var bi = alo; var bj = blo; var size = 0
            // longest common block, earliest in a then in b (as find_longest_match)
            var prev = IntArray(bhi - blo + 1)
            for (i in alo until ahi) {
                val cur = IntArray(bhi - blo + 1)
                for (j in blo until bhi) {
                    if (a[i] == b[j]) {
                        val k = prev[j - blo] + 1
                        cur[j - blo + 1] = k
                        if (k > size) { size = k; bi = i - k + 1; bj = j - k + 1 }
                    }
                }
                prev = cur
            }
            if (size == 0) return 0
            return size + matches(alo, bi, blo, bj) + matches(bi + size, ahi, bj + size, bhi)
        }
        return 2.0 * matches(0, a.length, 0, b.length) / (a.length + b.length)
    }

    private fun numbers(s: String) = Regex("\\d+").findAll(s).map { it.value }.toList()

    /** Two normalised titles that are the same game spelt differently, but never a different number (Jet Set Willy 3
     *  != Jet Set Willy II) or a near-miss word (Fireball != Furball). */
    fun similar(a0: String, b0: String): Boolean {
        // years and versions don't make a different game: Paris Dakar 1990, Femme Fatale v2.0
        val strip = Regex("\\b(19\\d\\d|v\\d+( \\d+)?)\\b")
        val a = a0.replace(strip, " ").split(" ").filter { it.isNotEmpty() }
        val b = b0.replace(strip, " ").split(" ").filter { it.isNotEmpty() }
        if (numbers(a.joinToString(" ")) != numbers(b.joinToString(" "))) return false
        if (a.joinToString("") == b.joinToString("") || a.sorted() == b.sorted()) return true
        // one title is the other with a word or two added, in order: Hoyle's Official Book of Games == Hoyle Book of Games
        val (short, long) = if (a.size <= b.size) a to b else b to a
        if (long.size - short.size <= 2) {
            var at = 0
            val inOrder = short.all { w -> val i = long.subList(at, long.size).indexOf(w); if (i < 0) false else { at += i + 1; true } }
            if (inOrder) {
                val extra = long.toMutableList()
                for (w in short) extra.remove(w)
                if (short.size >= 3 || EDITION_WORDS.containsAll(extra)) return true
            }
        }
        return ratio(a.joinToString(" "), b.joinToString(" ")) >= 0.9
    }

    // ------------------------------------------------------------------------------------------------ pages
    /** One letter's browse page: (title, path). */
    fun parseIndex(page: String): List<Pair<String, String>> =
        Regex("<a href=\"(/(?:amiga|game)/[^\"]+)\"[^>]*>.*?</a></div>([^<]+)<span", RegexOption.DOT_MATCHES_ALL)
            .findAll(page).map { unescape(it.groupValues[2]).trim() to it.groupValues[1] }.toList()

    /** The letter page a title is on ("0" for digits and the rest). */
    fun letterKey(c: String) = c.take(1).lowercase().let { if (it.isNotEmpty() && it[0].isLetter()) it else "0" }

    data class Hit(val path: String, val title: String, val exact: Boolean)

    /** The game among [entries] (its letter's, plus "The x" titles' x letter), as fetch_media.py find(). */
    fun find(entries: List<Pair<String, String>>, title: String, aga: Boolean): Hit? {
        val want = normNum(title)
        val wants = keys(title)
        val exact = entries.filter { (t, _) -> keys(t).any { it in wants } }
        if (exact.isNotEmpty()) {
            // prefer the [AGA] variant for AGA games and the plain one otherwise
            val e = exact.sortedBy { (t, _) -> ("aga" in t.lowercase()) != aga }.first()
            return Hit(e.second, e.first, true)
        }
        // main titles only: our names often carry a subtitle the database leaves out; of several, the plain title,
        // else the one closest to the full title
        val main = normNum(title.split(" - ")[0])
        val mains = entries.filter { (t, _) -> normNum(t.split(Regex(": | - "))[0]) == main }
        if (mains.isNotEmpty()) {
            val m = mains.sortedWith(compareBy<Pair<String, String>>({ normNum(it.first) != main }, { -ratio(want, normNum(it.first)) })).first()
            return Hit(m.second, m.first, false)
        }
        val close = entries.filter { (t, _) -> similar(want, normNum(t)) }
        if (close.isNotEmpty()) {
            val c = close.sortedBy { -ratio(want, normNum(it.first)) }.first()
            return Hit(c.second, c.first, false)
        }
        return null
    }

    data class Game(val year: String?, val publisher: String?, val developer: String?, val description: String,
                    val coverId: String?, val shotId: String?, val links: Map<String, String>)

    /** A game page's details, as fetch_media.py scrape(). */
    fun parseGame(page: String): Game {
        val info = Regex("<div class=\"game-info-row\"><span>([^<:]+):</span>(.*?)</div>").findAll(page)
            .associate { it.groupValues[1].trim().lowercase() to strip(it.groupValues[2]) }
        val cover = Regex("<img src=\"/image/([0-9a-f]+)\\?[^\"]*\" alt=\"front image\"").find(page)?.groupValues?.get(1)
        val shots = Regex("<a href=\"/image/([0-9a-f]+)\\?s=2x\" data-rel=").findAll(page).map { it.groupValues[1] }.toList()
        val about = Regex("<div class='game-about'>(.*?)</div>", RegexOption.DOT_MATCHES_ALL).find(page)?.groupValues?.get(1)
        val paras = about?.let { a -> Regex("<p>(.*?)</p>", RegexOption.DOT_MATCHES_ALL).findAll(a).map { strip(it.groupValues[1]) }.toList() } ?: emptyList()
        val links = LinkedHashMap<String, String>()
        for (m in Regex("<a href=\"(https?://[^\"]+)\"><img src=/images/link_").findAll(page)) {
            val href = m.groupValues[1]
            for ((marker, site) in LINK_SITES) {
                if (marker in href && site !in links && !href.endsWith("/review")) links[site] = href.replaceFirst("http://", "https://")
            }
        }
        return Game(info["year"], info["publisher"], info["developer"], paras.filter { it.isNotEmpty() }.joinToString("\n\n"),
            cover?.takeIf { it.trim('0').isNotEmpty() },      // an all-zero id is OpenRetro's "no picture" placeholder
            shots.firstOrNull { it.trim('0').isNotEmpty() }, links)
    }

    /** Tags out, HTML entities decoded, trimmed (fetch_media.py text()). */
    fun strip(fragment: String) = unescape(fragment.replace(Regex("<[^>]+>"), "")).trim()

    /** html.unescape for what these pages hold: named basics and numeric entities. */
    fun unescape(s: String): String = Regex("&(#x[0-9a-fA-F]+|#\\d+|amp|lt|gt|quot|apos|nbsp|#39);").replace(s) { m ->
        when (val e = m.groupValues[1]) {
            "amp" -> "&"; "lt" -> "<"; "gt" -> ">"; "quot" -> "\""; "apos", "#39" -> "'"; "nbsp" -> " "
            else -> {
                val cp = if (e.startsWith("#x")) e.substring(2).toInt(16) else e.substring(1).toInt()
                String(Character.toChars(cp))
            }
        }
    }

    // ------------------------------------------------------------------------------------------------ manuals
    /** ("Manual (US version)", true) for "Lemmings (US version) - Manual-ENG.zip": the document type, the edition tags in
     *  the name, other languages if any, and whether there is an English version. */
    fun docLabel(name: String): Pair<String, Boolean> {
        val parts = name.dropLast(4).split(" - ")
        val m = Regex("^(.*?)-?($LANGS(?:-$LANGS)*)$").find(parts.last()) ?: return parts.last() to false
        val doc = m.groupValues[1].trim().ifEmpty { if (parts.size > 1) parts[parts.size - 2] else "Document" }
        val langs = m.groupValues[2].split("-")
        val before = if (m.groupValues[1].trim().isNotEmpty()) parts.dropLast(1) else parts.dropLast(2)
        val notes = Regex("\\(([^)]+)\\)").findAll(before.joinToString(" - ")).map { it.groupValues[1] }.toMutableList()
        for (w in listOf("CD32", "CDTV")) if (Regex("\\b$w\\b").containsMatchIn(name) && w !in notes) notes += w
        if (langs != listOf("ENG") && langs != listOf("EN")) notes += if (langs.size <= 2) langs.joinToString("/") else "multilingual"
        val label = if (notes.isNotEmpty()) "$doc (${notes.joinToString(", ")})" else doc
        return label to langs.any { it == "ENG" || it == "EN" }
    }

    /** Manual zips for a game: the name must be the game's title (full, or main title without subtitle) followed only
     *  by a document type, so "Lemmings" never takes "Lemmings 2 - Manual". Best first. */
    fun manualsFor(title: String, names: List<String>): List<Pair<String, String>> {
        val titles = setOf(normNum(title), normNum(title.split(" - ")[0]))
        val hits = ArrayList<Pair<String, String>>()
        for (n in names) {
            val (doc, english) = docLabel(n)
            if (!english) continue
            val nn = normNum(n.dropLast(4))
            for (t in titles) {
                if (!nn.startsWith("$t ")) continue
                var rest = nn.substring(t.length + 1).split(" ").filter { it.isNotEmpty() }
                if (rest.firstOrNull() == "1" && !Regex("\\d$").containsMatchIn(t)) rest = rest.drop(1)
                if (rest.firstOrNull() in setOf("cd32", "cdtv")) rest = rest.drop(1)
                val first = rest.firstOrNull()
                if (first != null && (first in DOC_WORDS || first == "eng" || first == "en")) { hits += n to doc; break }
            }
        }
        // floppy editions first, plain manuals before other documents
        return hits.sortedWith(compareBy({ Regex("cd32|cdtv", RegexOption.IGNORE_CASE).containsMatchIn(it.first) },
            { "another" in it.first.lowercase() }, { !it.second.startsWith("Manual") }, { "(" in it.second }, { it.first }))
    }

    /** The PDF's name inside a manual zip's listing page (the Archive serves zip members). */
    fun pdfInZipPage(page: String): String? =
        Regex("href=\"[^\"]*/([^\"/]+\\.pdf)\"", RegexOption.IGNORE_CASE).find(page)?.groupValues?.get(1)
}
