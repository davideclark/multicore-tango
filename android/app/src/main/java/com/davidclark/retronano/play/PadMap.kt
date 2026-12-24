package com.davidclark.retronano.play

/**
 * Per-game pad mappings kept by the Pico (docs/pad-key-mapping-design-2026-11-28.md), edited with the shell's
 * `padmap show|set|clear`. Port of ios/RetroNano Play/PadMap.swift, plus the left stick's own inputs (section 10):
 * shown only when the Pico's `padmap help` lists `lup` (ble2b38 and later).
 */
object PadMap {
    data class Input(val id: String, val name: String, val stickName: String? = null, val isStick: Boolean = false)

    /** padmap.c names and PS4 labels (Options opens the menu and is not mappable). */
    val inputs = listOf(
        Input("up", "Up", "D-pad up"), Input("down", "Down", "D-pad down"),
        Input("left", "Left", "D-pad left"), Input("right", "Right", "D-pad right"),
        Input("lup", "Stick up", isStick = true), Input("ldown", "Stick down", isStick = true),
        Input("lleft", "Stick left", isStick = true), Input("lright", "Stick right", isStick = true),
        Input("cross", "Cross ✕"), Input("circle", "Circle ○"), Input("square", "Square □"), Input("triangle", "Triangle △"),
        Input("l1", "L1"), Input("r1", "R1"), Input("l2", "L2"), Input("r2", "R2"),
        Input("l3", "L3 (stick)"), Input("r3", "R3 (stick)"), Input("share", "Share"),
    )

    /** The inputs this Pico has, with their labels. */
    fun shownInputs(stick: Boolean) = inputs.filter { stick || !it.isStick }
    fun label(i: Input, stick: Boolean) = if (stick) i.stickName ?: i.name else i.name

    /** What an unmapped input does. */
    val defaults = mapOf(
        "up" to "joystick up", "down" to "joystick down", "left" to "joystick left", "right" to "joystick right",
        "lup" to "joystick up", "ldown" to "joystick down", "lleft" to "joystick left", "lright" to "joystick right",
        "cross" to "fire", "circle" to "fire 2", "l1" to "mouse left button", "r1" to "mouse right button",
    )

    val joyActions = listOf("up" to "Joy ↑", "down" to "Joy ↓", "left" to "Joy ←", "right" to "Joy →",
        "fire" to "Fire", "fire2" to "Fire 2")

    /** A USB HID usage (two hex digits; the core maps them to Amiga keys), its name, its width in key units. */
    data class Key(val usage: String, val name: String, val width: Double = 1.0)

    private fun hex(n: Int) = "%02x".format(n)
    private fun letters(s: String) = s.map { c -> Key(hex(0x04 + (c - 'a')), c.uppercase()) }

    /** The Amiga keyboard as the web launcher lays it out (End = Help, Home/PageUp = keypad ( and ), GUI = Amiga keys). */
    val keyRows: List<List<Key>> = listOf(
        listOf(Key("29", "Esc", 2.0)) + (0 until 10).map { Key(hex(0x3a + it), "F${it + 1}") } +
            listOf(Key("4c", "Del", 2.0), Key("4d", "Help", 2.0)),
        listOf(Key("35", "`")) + "1234567890".mapIndexed { i, c -> Key(hex(0x1e + i), c.toString()) } +
            listOf(Key("2d", "-"), Key("2e", "="), Key("31", "\\"), Key("2a", "Backspace", 2.0)),
        listOf(Key("2b", "Tab", 2.0)) + letters("qwertyuiop") +
            listOf(Key("2f", "["), Key("30", "]"), Key("28", "Return", 2.0)),
        listOf(Key("e0", "Ctrl", 2.0), Key("39", "Caps Lock", 2.0)) + letters("asdfghjkl") +
            listOf(Key("33", ";"), Key("34", "'")),
        listOf(Key("e1", "Shift (left)", 3.0)) + letters("zxcvbnm") +
            listOf(Key("36", ","), Key("37", "."), Key("38", "/"), Key("e5", "Shift (right)", 3.0)),
        listOf(Key("e2", "Alt (left)", 2.0), Key("e3", "Amiga (left)", 3.0), Key("2c", "Space", 5.0),
            Key("e7", "Amiga (right)", 3.0), Key("e6", "Alt (right)", 2.0)),
        listOf(Key("52", "↑"), Key("51", "↓"), Key("50", "←"), Key("4f", "→"), Key("4a", "Pad ("), Key("4b", "Pad )"),
            Key("54", "Pad /"), Key("55", "Pad *"), Key("56", "Pad -"), Key("57", "Pad +"), Key("58", "Enter", 2.0),
            Key("63", "Pad .")) + (0 until 10).map { i -> Key(hex(if (i == 0) 0x62 else 0x58 + i), "Pad $i") },
    )

    val keyNames: Map<String, String> = keyRows.flatten().associate { it.usage to it.name }

    /** "Joy ↑", "key F10" (as the web launcher's targetName()). */
    fun targetName(v: String): String {
        joyActions.firstOrNull { it.first == v }?.let { return it.second }
        return "key " + (keyNames[v] ?: v)
    }

    fun isValidTarget(v: String) =
        joyActions.any { it.first == v } || (v.length == 2 && v.all { it in '0'..'9' || it in 'a'..'f' })

    /** A title's saved mapping, as `padmap show <section>/<entry>` gives it. */
    data class State(
        val supported: Boolean = true,
        /** port ("1"/"2") -> input -> target */
        val map: Map<String, Map<String, String>> = mapOf("1" to emptyMap(), "2" to emptyMap()),
        /** This title's mapping is the live one (the game running). */
        val live: Boolean = false,
        val error: String? = null,
        /** The Pico maps the left stick apart from the D-pad (its usage lists `lup`). */
        val stick: Boolean = false,
    ) {
        val count get() = map.values.sumOf { it.size }
    }

    /** Parses `padmap show`: lines "2.cross=51", "padmap: games/1583 (live)"; older firmware: not supported. */
    fun parse(lines: List<String>): State {
        if (lines.any { it.contains("unknown command") } || lines.firstOrNull()?.startsWith("usage") == true) {
            return State(supported = false)
        }
        lines.firstOrNull { it.startsWith("ERROR") }?.let { return State(error = it) }
        var live = false
        val map = mutableMapOf("1" to mutableMapOf<String, String>(), "2" to mutableMapOf())
        for (l in lines) {
            if (l.startsWith("padmap: ")) { live = l.endsWith("(live)"); continue }
            val dot = l.indexOf('.'); val eq = l.indexOf('=')
            if (l.length <= 3 || dot < 0 || eq < 0 || dot > eq) continue
            val port = l.substring(0, dot); val input = l.substring(dot + 1, eq); val target = l.substring(eq + 1)
            if ((port != "1" && port != "2") || inputs.none { it.id == input }) continue
            map.getValue(port)[input] = target
        }
        return State(map = map, live = live)
    }

    /** The usage (`padmap help`, any unknown subcommand prints it) lists the stick inputs on ble2b38 and later. */
    fun hasStick(usage: List<String>) = usage.any { l -> "inputs" in l && " lup " in " $l " }

    fun titleRef(section: String, entry: Int?) = entry?.let { "$section/$it" }

    suspend fun show(ref: String, shell: ShellRunner): State {
        val r = shell.run(listOf("padmap show $ref", "padmap help"))
        val reply = r.replies.firstOrNull()
        if (reply == null) return State(error = r.failure?.description ?: "No answer from the system.")
        val s = parse(reply.lines)
        if (r.replies.size < 2 && r.failure != null) return State(error = r.failure!!.description)
        return if (s.supported) s.copy(stick = hasStick(r.replies.getOrNull(1)?.lines ?: emptyList())) else s
    }

    /** Maps (target) or unmaps (null) one input; null when it worked, else the problem. */
    suspend fun set(ref: String, port: String, input: String, target: String?, shell: ShellRunner): String? {
        if ((port != "1" && port != "2") || inputs.none { it.id == input }) return "no such port or input"
        if (target != null && !isValidTarget(target)) return "no such key or joystick action"
        val cmd = if (target != null) "padmap set $ref $port $input $target" else "padmap clear $ref $port $input"
        return runOne(cmd, shell)
    }

    suspend fun clearAll(ref: String, shell: ShellRunner) = runOne("padmap clear $ref", shell)

    private suspend fun runOne(cmd: String, shell: ShellRunner): String? {
        val r = shell.run(listOf(cmd))
        r.failure?.let { return it.description }
        val reply = r.replies.firstOrNull() ?: return "No answer from the system."
        return if (Steps.failed(reply)) reply.lines.joinToString(" ") else null
    }
}
