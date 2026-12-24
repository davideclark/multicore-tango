package com.davidclark.retronano.play

/** The Acorns' keyboards for the Controls page, as USB usage codes at the places each core has the keys (the web launcher's
 *  ACORN_KEYS), and what a pad input does that isn't mapped. */
object AcornPads {
    private fun hex(n: Int) = "%02x".format(n)
    private fun letters(s: String) = s.map { c -> PadMap.Key(hex(4 + (c - 'A')), c.toString()) }
    private val digits = "1234567890".mapIndexed { i, c -> PadMap.Key(hex(0x1e + i), c.toString()) }
    private fun k(usage: String, name: String, width: Double = 1.0) = PadMap.Key(usage, name, width)

    private val bbc = listOf(
        "0123456789".mapIndexed { i, c -> k(hex(if (i == 0) 0x43 else 0x39 + i), "f$c") },
        listOf(k("29", "Escape", 2.0)) + digits + listOf(k("2d", "-"), k("2e", "^"), k("64", "\\"), k("50", "←"), k("4f", "→")),
        listOf(k("2b", "Tab", 2.0)) + letters("QWERTYUIOP") + listOf(k("35", "@"), k("2f", "["), k("31", "_"), k("52", "↑"), k("51", "↓")),
        listOf(k("39", "Caps Lock", 2.0), k("e0", "Ctrl", 2.0)) + letters("ASDFGHJKL") +
            listOf(k("33", ";"), k("34", ":"), k("30", "]"), k("28", "Return", 2.0)),
        listOf(k("e2", "Shift Lock", 2.0), k("e1", "Shift", 2.0)) + letters("ZXCVBNM") +
            listOf(k("36", ","), k("37", "."), k("38", "/"), k("2a", "Delete", 2.0), k("4d", "Copy", 2.0)),
        listOf(k("2c", "Space", 6.0)))
    private val electron = listOf(
        listOf(k("29", "Escape", 2.0)) + digits + listOf(k("2d", "-"), k("50", "←"), k("4f", "→")),
        letters("QWERTYUIOP") + listOf(k("52", "↑"), k("51", "↓"), k("4d", "Copy", 2.0)),
        listOf(k("39", "Caps Lk/Func", 3.0), k("e0", "Ctrl", 2.0)) + letters("ASDFGHJKL") +
            listOf(k("33", ";"), k("34", ":"), k("28", "Return", 2.0)),
        listOf(k("e1", "Shift", 2.0)) + letters("ZXCVBNM") + listOf(k("36", ","), k("37", "."), k("38", "/"), k("2a", "Delete", 2.0)),
        listOf(k("2c", "Space", 6.0)))
    private val atom = listOf(
        listOf(k("29", "Esc", 2.0)) + digits + listOf(k("2d", "-"), k("34", ":"), k("2b", "^"), k("4d", "Copy", 2.0)),
        listOf(k("4f", "↔"), k("52", "↕")) + letters("QWERTYUIOP") + listOf(k("2e", "@"), k("31", "\\"), k("2a", "Delete", 2.0)),
        listOf(k("e0", "Ctrl", 2.0)) + letters("ASDFGHJKL") + listOf(k("33", ";"), k("2f", "["), k("30", "]"), k("28", "Return", 2.0)),
        listOf(k("39", "Lock", 2.0), k("e1", "Shift", 2.0)) + letters("ZXCVBNM") +
            listOf(k("36", ","), k("37", "."), k("38", "/"), k("e2", "Rept", 2.0)),
        listOf(k("2c", "Space", 6.0)))

    fun keys(machine: String) = when (machine) { "electron" -> electron; "atom" -> atom; else -> bbc }

    val actions = listOf("up" to "Joy ↑", "down" to "Joy ↓", "left" to "Joy ←", "right" to "Joy →", "fire" to "Fire")
    private val stick = setOf("lup", "ldown", "lleft", "lright")
    private val defaults = mapOf("up" to "joystick up", "down" to "joystick down", "left" to "joystick left", "right" to "joystick right",
        "lup" to "joystick up", "ldown" to "joystick down", "lleft" to "joystick left", "lright" to "joystick right", "cross" to "fire")

    fun target(machine: String, v: String) = actions.firstOrNull { it.first == v }?.second
        ?: ("key " + (keys(machine).flatten().firstOrNull { it.usage == v }?.name ?: "$v, not on this machine"))

    /** What [input] does unmapped: until a stick direction is mapped, the stick does what the D-pad does. */
    fun unmapped(input: String, map: Map<String, String>) =
        if (input in stick && stick.none { it in map }) "as the D-pad" else defaults[input] ?: "nothing"
}
