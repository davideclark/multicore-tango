package com.davidclark.retronano.library

/**
 * Title search, the same on every launcher (rule agreed 2026-12-08; cases in tools/search_cases.json, tested by
 * TitleSearchTest). key(): words = runs of ASCII letters/digits in lower case, '&' is the word "and", anything else
 * separates; a first and a last word "the" dropped while more than one word is left; ii..ix (not i, v, x) become
 * digits; words joined with nothing between. A search matches a title when its key is inside the title's key; an
 * empty key matches every title.
 */
object TitleSearch {
    private val ROMAN = mapOf("ii" to "2", "iii" to "3", "iv" to "4", "vi" to "6", "vii" to "7", "viii" to "8", "ix" to "9")

    fun key(s: String): String {
        val words = mutableListOf<String>()
        val w = StringBuilder()
        fun flush() { if (w.isNotEmpty()) { words.add(w.toString()); w.setLength(0) } }
        for (c in s) {
            when (c) {
                in 'A'..'Z' -> w.append(c + ('a' - 'A'))
                in 'a'..'z', in '0'..'9' -> w.append(c)
                else -> { flush(); if (c == '&') words.add("and") }
            }
        }
        flush()
        if (words.size > 1 && words.first() == "the") words.removeAt(0)
        if (words.size > 1 && words.last() == "the") words.removeAt(words.size - 1)
        return words.joinToString("") { ROMAN[it] ?: it }
    }

    /** queryKey: key(the search), worked out once for a whole list. */
    fun matchesKey(title: String, queryKey: String): Boolean = queryKey.isEmpty() || key(title).contains(queryKey)

    fun matches(title: String, query: String): Boolean = matchesKey(title, key(query))
}
