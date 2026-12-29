#include "picofavs.h"

#include <SD.h>
#include <algorithm>
#include <vector>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "touch.h"

namespace {
const char *LOCAL = "/launcher/favorites.txt";

struct Op {
    char title[24];
    int8_t kind;                // 0 read the list, 1 add, 2 remove
};

SemaphoreHandle_t lock_;
QueueHandle_t queue_;
Pico *pico_;
std::vector<String> favs_;
bool loaded_ = false, changed_ = false, local_ = false;
String message_;

void readLocal(std::vector<String> &out) {
    TouchBusGuard g;
    File f = SD.open(LOCAL, FILE_READ);
    if (!f) return;
    while (f.available()) {
        String l = f.readStringUntil('\n');
        l.trim();
        if (l.length()) out.push_back(l);
    }
    f.close();
}

void writeLocal(const std::vector<String> &v) {
    TouchBusGuard g;
    File f = SD.open("/launcher/favorites.tmp", FILE_WRITE);
    if (!f) return;
    for (const String &s : v) f.println(s);
    f.close();
    SD.remove(LOCAL);
    SD.rename("/launcher/favorites.tmp", LOCAL);
}

// a title as the Pico names it: <section>/<number>, e.g. games/1583
bool isTitle(const String &t) {
    int slash = t.indexOf('/');
    if (slash < 1 || slash == (int)t.length() - 1) return false;
    for (int i = 0; i < (int)t.length(); i++)
        if (i < slash ? !(t[i] >= 'a' && t[i] <= 'z') : i > slash && !(t[i] >= '0' && t[i] <= '9')) return false;
    return true;
}

bool unknown(const std::vector<String> &lines) {
    for (const String &l : lines) if (l.indexOf("unknown command") >= 0) return true;
    return false;
}

void doFetch() {
    std::vector<String> lines, got;
    String err;
    if (!pico_->command("fav", lines, err)) return;     // no answer: keep what is known
    bool loc = unknown(lines);
    if (loc) readLocal(got);
    else
        for (const String &l : lines) {
            // "fav games/1583"; Pico::command() takes "fav" off the front as if it were our echo, so also bare
            String t = l.startsWith("fav ") ? l.substring(4) : l;
            t.trim();
            if (isTitle(t)) got.push_back(t);
        }
    if (!loc) {                                         // the Acorns' (none on a board without them)
        if (!pico_->command("fav acorn", lines, err)) return;
        for (const String &l : lines) {
            String t = l;
            while (t.startsWith("fav ") || t.startsWith("acorn ")) t = t.substring(t.indexOf(' ') + 1);
            t.trim();
            if (isTitle(t)) got.push_back(t);
        }
    }
    xSemaphoreTake(lock_, portMAX_DELAY);
    local_ = loc;
    if (got != favs_ || !loaded_) changed_ = true;
    favs_ = got;
    loaded_ = true;
    xSemaphoreGive(lock_);
}

void doSet(const Op &op) {
    String title(op.title);
    bool on = op.kind == 1;
    xSemaphoreTake(lock_, portMAX_DELAY);
    bool loc = local_;
    xSemaphoreGive(lock_);
    bool ok = true;
    String why;
    if (!loc) {
        std::vector<String> lines;
        ok = pico_->command(String("fav ") + (on ? "add " : "remove ") + title, lines, why);
        if (ok && unknown(lines)) loc = true;           // an older Pico: kept on this screen from now on
        else if (ok)
            for (const String &l : lines)
                if (l.startsWith("ERROR")) { ok = false; why = l; }
    }
    xSemaphoreTake(lock_, portMAX_DELAY);
    if (loc) {
        local_ = true;
        writeLocal(favs_);                              // the list as shown, this change included
    } else if (!ok) {                                   // refused or no answer: put it back
        auto it = std::find(favs_.begin(), favs_.end(), title);
        if (on && it != favs_.end()) favs_.erase(it);
        if (!on && it == favs_.end()) favs_.push_back(title);
        changed_ = true;
        message_ = String("Favourite not saved: ") + (why.length() ? why : String("no answer"));
    }
    xSemaphoreGive(lock_);
}

void worker(void *) {
    Op op;
    for (;;) {
        if (xQueueReceive(queue_, &op, portMAX_DELAY) != pdTRUE) continue;
        if (op.kind == 0) doFetch(); else doSet(op);
        if (!uxQueueMessagesWaiting(queue_)) pico_->close();   // free the Pico's single slot when idle
    }
}

bool start(Pico &pico) {
    if (!lock_) {
        lock_ = xSemaphoreCreateMutex();
        queue_ = xQueueCreate(16, sizeof(Op));
        if (!lock_ || !queue_ || xTaskCreatePinnedToCore(worker, "favs", 6144, nullptr, 2, nullptr, 0) != pdPASS) return false;
    }
    pico_ = &pico;
    return true;
}
}  // namespace

void favsFetch(Pico &pico) {
    if (!start(pico)) return;
    Op op{};
    op.kind = 0;
    xQueueSend(queue_, &op, 0);
}

bool favsLoaded() {
    if (!lock_) return false;
    xSemaphoreTake(lock_, portMAX_DELAY);
    bool l = loaded_;
    xSemaphoreGive(lock_);
    return l;
}

bool favsChanged() {
    if (!lock_) return false;
    xSemaphoreTake(lock_, portMAX_DELAY);
    bool c = changed_;
    changed_ = false;
    xSemaphoreGive(lock_);
    return c;
}

bool isFav(const String &title) {
    if (!lock_) return false;
    xSemaphoreTake(lock_, portMAX_DELAY);
    bool f = std::find(favs_.begin(), favs_.end(), title) != favs_.end();
    xSemaphoreGive(lock_);
    return f;
}

void favSet(Pico &pico, const String &title, bool on) {
    if (!start(pico) || title.length() >= sizeof(Op::title)) return;
    xSemaphoreTake(lock_, portMAX_DELAY);
    auto it = std::find(favs_.begin(), favs_.end(), title);
    if (on && it == favs_.end()) favs_.push_back(title);
    if (!on && it != favs_.end()) favs_.erase(it);
    changed_ = true;
    xSemaphoreGive(lock_);
    Op op{};
    strncpy(op.title, title.c_str(), sizeof(op.title) - 1);
    op.kind = on ? 1 : 2;
    xQueueSend(queue_, &op, 0);
}

String favsTakeMessage() {
    if (!lock_) return "";
    xSemaphoreTake(lock_, portMAX_DELAY);
    String m = message_;
    message_ = "";
    xSemaphoreGive(lock_);
    return m;
}
