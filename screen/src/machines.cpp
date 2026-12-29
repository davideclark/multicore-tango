#include "machines.h"

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "play.h"

namespace {
constexpr uint32_t FRESH_MS = 2000;     // an answer this old still counts: another launcher or the menu may change it
Pico *pico_;
SemaphoreHandle_t mu_;
rules::Now now_;
rules::Update update_;
uint32_t askedAt_ = 0;                  // 0: ask again
bool changed_ = false;
volatile FetchState state_ = FETCH_IDLE;
bool wantUpdate_ = false;
struct Job { TaskHandle_t task; String id; bool mayRestart; };
std::vector<Job> jobs_;
struct Guard { Guard() { xSemaphoreTake(mu_, portMAX_DELAY); } ~Guard() { xSemaphoreGive(mu_); } };

rules::Lines plain(const std::vector<String> &l) {
    rules::Lines o;
    for (const String &s : l) o.push_back(s.c_str());
    return o;
}

void task(void *) {
    rules::Now n;
    String err;
    bool ok = machinesAsk(n, err);
    if (ok && wantUpdate_ && !n.onlyAmiga) {
        std::vector<String> l;
        if (pico_->command("update", l, err)) {
            rules::Update u = rules::parseUpdate(plain(l));
            Guard g;
            if (u.text != update_.text || u.offered != update_.offered) { update_ = u; changed_ = true; }
        }
    }
    pico_->close();
    state_ = ok ? FETCH_DONE : FETCH_FAILED;
    vTaskDelete(nullptr);
}
}  // namespace

MachineJob::MachineJob(const char *id, bool mayRestart) {
    Guard g;
    jobs_.push_back({xTaskGetCurrentTaskHandle(), id, mayRestart});
}
MachineJob::~MachineJob() {
    Guard g;
    for (size_t i = jobs_.size(); i-- > 0;)
        if (jobs_[i].task == xTaskGetCurrentTaskHandle()) { jobs_.erase(jobs_.begin() + i); break; }
}

void machinesBegin(Pico &pico) { pico_ = &pico; if (!mu_) mu_ = xSemaphoreCreateMutex(); }
rules::Now machinesNow() { Guard g; return now_; }
rules::Update machinesUpdate() { Guard g; return update_; }
bool machinesChanged() { Guard g; bool c = changed_; changed_ = false; return c; }
FetchState machinesState() { return state_; }

bool machinesAsk(rules::Now &now, String &err) {
    std::vector<String> l;
    if (!pico_->command("machine", l, err)) return false;
    now = rules::parseMachine(plain(l));
    Guard g;
    if (now.running != now_.running || now.shares != now_.shares || now.error != now_.error) changed_ = true;
    now_ = now;
    askedAt_ = millis() | 1;
    return true;
}

static bool known(uint32_t maxAge, rules::Now &now, String &err) {
    {
        Guard g;
        now = now_;
        if (askedAt_ && millis() - askedAt_ < maxAge) return true;
    }
    return machinesAsk(now, err);
}

bool machinesMayRead() {
    rules::Now n;
    String err;
    return known(5000, n, err) && n.running.length() && rules::mayRead(n);
}

String machinesRefuse(const String &command) {
    if (!mu_) return "";
    std::string c = command.c_str();
    rules::Need need = rules::needOf(c);
    if (need == rules::ANY) {           // these can change the machine: ask again before the next command
        if (command.startsWith("machine ") || command.startsWith("update start")) { Guard g; askedAt_ = 0; }
        return "";
    }
    rules::Now n;
    String err;
    if (!known(FRESH_MS, n, err)) return err.length() ? err : String("the Pico did not answer");
    std::string want = "amiga";
    bool mayRestart = false;
    {
        Guard g;
        for (const Job &j : jobs_)
            if (j.task == xTaskGetCurrentTaskHandle()) { want = j.id.c_str(); mayRestart = j.mayRestart; }
    }
    if (mayRestart && need == rules::WRITES_CARD && n.running.length()) return "";
    return rules::refuse(c, n, want).c_str();
}

bool machinesFetch(bool update) {
    if (!pico_ || state_ == FETCH_BUSY || playState() == PLAY_RUNNING || !pico_->available()) return false;
    wantUpdate_ = update;
    state_ = FETCH_BUSY;
    if (xTaskCreatePinnedToCore(task, "machines", 6144, nullptr, 2, nullptr, 0) == pdPASS) return true;
    state_ = FETCH_FAILED;
    return false;
}
