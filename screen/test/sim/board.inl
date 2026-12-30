// The pretended board (sim.h), for both screens' tests: included after the screen's own sources.
static std::string slurpFile(const std::string &p) { std::ifstream f(p, std::ios::binary); return {(std::istreambuf_iterator<char>(f)), {}}; }
static void spit(const std::string &p, const std::string &s) { fs::create_directories(fs::path(p).parent_path()); std::ofstream(p, std::ios::binary) << s; }

// ---------------------------------------------------------------- the board
bool Board::up() const {
    if (simNow < backAt) return false;
    Board *b = const_cast<Board *>(this);
    if (!next.empty()) { b->machine = next; b->next = ""; b->again = simNow + 1500; b->heldUntil = 0; }
    if (again && simNow > again) { b->again = 0; b->backAt = simNow + 2500; return false; }
    return true;
}
int Board::position(const std::string &start) const { for (size_t i = 0; i < log.size(); i++) if (!log[i].compare(0, start.size(), start)) return i; return -1; }
static bool amigaCore(const std::string &m) { return m == "amiga" || m == "a500"; }
static bool acorn(const std::string &m) { return m == "beeb" || m == "master" || m == "electron" || m == "atom"; }
void Board::cardUsed(bool write, const std::string &why) {
    up();
    if (machine == "atom" && write) { restarts++; heldUntil = simNow + 4000; }
    else if (simNow < heldUntil) heldUntil = simNow + 4000;
}
std::string Board::answer(const std::string &text) {
    std::string out, t = text;
    while (!t.empty() && (t.back() == '\n' || t.back() == '\r')) t.pop_back();
    if (t.size() > 255) problem("a message longer than the Pico's input buffer: " + t.substr(0, 60));
    std::stringstream s(t);
    for (std::string c; std::getline(s, c, '\r');) { log.push_back(c); out += c + "\r\n" + one(c) + "> "; }
    return out;
}
std::string Board::one(const std::string &cmd) {
    std::vector<std::string> w;
    { std::stringstream s(cmd); for (std::string x; s >> x;) w.push_back(x); }
    auto is = [&](const char *p) { return !cmd.compare(0, strlen(p), p); };
    const std::string ok = "OK\r\n";
    if (cmd == "machine") {
        if (machine.empty()) return "ERROR: no acorn-tango core is running\r\n";
        return "running: " + machine + "\r\nsaved: " + machine + "\r\n" +
               (!acorn(machine) ? "" : machine == "atom" ? "card shared while it runs (reading only)\r\n" : "card shared while it runs\r\n") + ok;
    }
    if (is("machine ")) { next = w[1]; backAt = simNow + 8000; return "OK: switching\r\n"; }
    if (cmd == "name") return "name: Multicore-1\r\nhost: multicore-1\r\n";
    if (cmd == "wifi status") return "connected: home 192.168.1.2 -50 dBm\r\n";
    if (cmd == "wifi list") return "home (connected)\r\nOK 1\r\n";
    if (is("padmap show")) return "padmap: " + w[2] + "\r\n2.cross=1e\r\nOK\r\n";
    if (cmd == "padmap help") return "usage: padmap ...\r\ninputs: up down lup ldown\r\n";
    if (cmd == "update") return "installed 28\r\nrelease 29\r\ntext a better one\r\nOK\r\n";
    if (is("update start")) return "OK: installing release " + w[2] + "\r\n";
    if (is("key ")) { if (simNow < heldUntil) problem("typed while the Atom is held in reset"); if (!acorn(machine) && machine != "c64") problem(cmd + " while the " + machine + " runs"); return ok; }
    if (cmd == "set") { if (!acorn(machine) && !amigaCore(machine)) problem("set"); return std::string(machine == "beeb" || machine == "master" ? "C=1 M=0" : "T=0 K=0 D=1 P=1") + "\r\nOK\r\n"; }
    if (is("set ") || cmd == "reset" || is("padmap clear") || is("padmap set")) return ok;
    if (is("mount ") || is("eject ")) { if (acorn(machine)) problem(cmd + " while the " + machine + " runs"); return ok; }
    if (is("reset ") || is("whd ") || is("padmap load") || is("save")) { if (!amigaCore(machine)) problem(cmd + " while the " + machine + " runs"); return ok; }
    if (cmd == "drives" || is("ls ") || is("whddone")) return amigaCore(machine) || cmd == "ls C64" ? "OK 0\r\n" : "ERROR: wrong machine\r\n";
    if (cmd == "bt list") return "pad b0 bt aa:bb:cc:dd:ee:ff 80 1 connected Wireless Controller\r\nOK\r\n";
    if (cmd == "fav" || cmd == "fav acorn") {
        cardUsed(false, cmd);
        std::string o;
        for (auto &f : favs) if (f.second && (cmd == "fav acorn") == (f.first.compare(0, 6, "acorn ") == 0)) o += "fav " + (cmd == "fav" ? f.first : f.first.substr(6)) + "\r\n";
        return o + "OK 1\r\n";
    }
    if (is("fav acorn ")) { cardUsed(true, cmd); favs["acorn " + w[3]] = w[2] == "add"; return ok; }
    if (is("lib acorn ")) {
        const std::string dir = card + "/Launcher/acorn/";
        if (w[2] == "read") {
            cardUsed(false, cmd);
            if (!fs::exists(dir + w[3])) return "ERROR: no such file\r\n";
            std::string all = slurpFile(dir + w[3]), part = all.substr(std::min(all.size(), (size_t)atoi(w[4].c_str())), 3072);
            static unsigned char b[5000];
            size_t n;
            mbedtls_base64_encode(b, sizeof b, &n, (const unsigned char *)part.data(), part.size());
            char h[64];
            snprintf(h, sizeof h, "DATA %s %u %08x ", w[4].c_str(), (unsigned)part.size(), esp_rom_crc32_le(0, (const uint8_t *)part.data(), part.size()));
            return (part.size() ? h + std::string(b, b + n) + "\r\n" : "") + "OK " + std::to_string(all.size()) + "\r\n";
        }
        if (w[2] == "write") {
            unsigned char b[256];
            size_t n;
            mbedtls_base64_decode(b, sizeof b, &n, (const unsigned char *)w[5].data(), w[5].size());
            static std::map<std::string, std::string> &in = *new std::map<std::string, std::string>;
            in[w[3]] = in[w[3]].substr(0, atoi(w[4].c_str())) + std::string(b, b + n);
            spit(card + "/incoming/" + w[3], in[w[3]]);
            return "OK " + std::to_string(n) + "\r\n";
        }
        std::string sec = w[3].substr(0, w[3].find('/')), entry = w[3].substr(sec.size() + 1), key = sec + "/" + w[4], out;
        std::stringstream f(slurpFile(dir + key + ".txt"));
        bool found = false;
        for (std::string l; std::getline(f, l);) {
            if (l.compare(0, entry.size() + 1, entry + "\t")) { out += l + "\n"; continue; }
            found = true;
            if (w[2] == "get") return l + "\r\nOK\r\n";
            std::string rev = l.substr(entry.size() + 1);
            rev = rev.substr(0, rev.find('\t'));
            if (rev != w[5]) return "ERROR: CHANGED\r\n";
            std::string body = slurpFile(card + "/incoming/" + w[6]);
            JsonDocument d;
            if (deserializeJson(d, body)) { problem("a record that isn't JSON was sent"); return "ERROR: bad record\r\n"; }
            Versions v;
            parseVersions(slurpFile(dir + "version.txt").c_str(), v);
            v.top++;
            v.keys[key.c_str()] = v.top;
            std::string vt = std::to_string(v.top) + "\n";
            for (auto &k : v.keys) vt += std::string(k.first.c_str()) + " " + std::to_string(k.second) + "\n";
            spit(dir + "version.txt", vt);
            spit(dir + "changes.log", slurpFile(dir + "changes.log") + std::to_string(v.top) + " put " + key + " " + entry + "\n");
            out += entry + "\t" + std::to_string(v.top) + "\t" + body + "\n";
        }
        if (!found) return "ERROR: not found\r\n";
        cardUsed(true, cmd);
        spit(dir + key + ".txt", out);
        return "OK 2\r\n";
    }
    if (is("lib")) if (cmd == "lib version") return "OK 7\r\n"; return "ERROR: no title list\r\n";
    problem("the pretended board doesn't know: " + cmd);
    return "ERROR: unknown command (try 'help')\r\n";
}

