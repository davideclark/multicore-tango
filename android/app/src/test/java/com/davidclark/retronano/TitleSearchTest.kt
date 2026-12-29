package com.davidclark.retronano

import com.davidclark.retronano.library.TitleSearch
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.boolean
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.Assert.assertEquals
import org.junit.Test
import java.io.File

/** The shared title-search cases (tools/search_cases.json), the same ones the web page, screens and iPhone pass. */
class TitleSearchTest {
    private val cases = Json.parseToJsonElement(
        listOf("../../../amiga-tango/tools/search_cases.json", "../../tools/search_cases.json", "../tools/search_cases.json", "tools/search_cases.json")
            .map(::File).first { it.exists() }.readText()).jsonObject

    @Test fun keys() {
        for (c in cases["key"]!!.jsonArray) {
            val (s, want) = c.jsonArray.map { it.jsonPrimitive.content }
            assertEquals("key of \"$s\"", want, TitleSearch.key(s))
        }
    }

    @Test fun matches() {
        for (c in cases["match"]!!.jsonArray) {
            val a = c.jsonArray
            val t = a[0].jsonPrimitive.content; val q = a[1].jsonPrimitive.content
            assertEquals("\"$q\" in \"$t\"", a[2].jsonPrimitive.boolean, TitleSearch.matches(t, q))
        }
    }
}
