#include "input_recording.hpp"

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/version.hpp>
#include <rccfrg/core/vfs.hpp>

#include <SDL3/SDL_time.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <system_error>
#include <utility>

namespace rccfrg::player {

namespace {

constexpr std::uint64_t kFlushSteps = 600; // файл записи — раз в 10 секунд игры

std::int64_t nowSeconds() {
    SDL_Time now = 0;
    if (!SDL_GetCurrentTime(&now)) {
        return 0;
    }
    return static_cast<std::int64_t>(now / SDL_NS_PER_SECOND);
}

// «1:23» — время записи по шагам.
std::string duration(std::uint64_t steps) {
    const std::uint64_t seconds = steps / 60;
    char text[32];
    std::snprintf(text, sizeof(text), "%llu:%02llu", static_cast<unsigned long long>(seconds / 60),
                  static_cast<unsigned long long>(seconds % 60));
    return text;
}

// Ввод шага без правок поля и нажатий захвата: это события шага, а не состояние (строка записи — при любом).
bool sameState(const input::StepInput& a, const input::StepInput& b) {
    return a.pressed == b.pressed && a.triggered == b.triggered && a.released == b.released &&
           a.repeated == b.repeated && a.longPressed == b.longPressed && a.moveX == b.moveX && a.moveY == b.moveY &&
           a.lastDevice == b.lastDevice && a.screenKeyboardShown == b.screenKeyboardShown &&
           a.editTouch == b.editTouch && a.composition == b.composition;
}

bool writeRecordFile(const std::string& path, const std::vector<std::uint8_t>& bytes) {
    if (bytes.empty()) {
        return false;
    }
    const std::size_t slash = path.find_last_of("/\\");
    if (slash != std::string::npos) {
        core::createDirectories(path.substr(0, slash + 1));
    }
    if (!core::writeFileAtomic(path, bytes)) {
        RCCFRG_LOG_ERROR("record", "Запись ввода не записалась в %s", path.c_str());
        return false;
    }
    return true;
}

} // namespace

InputRecording::InputRecording(script::ScriptEngine& scripts, Session session)
    : m_scripts(scripts), m_session(std::move(session)) {}

InputRecording::~InputRecording() {
    core::jobs().wait(m_flushTask);
    core::jobs().wait(m_hashTask);
}

void InputRecording::arm(std::string path, std::string previous) {
    if (recording()) {
        finish("начата новая");
    }
    core::jobs().wait(m_flushTask);
    m_mode = Mode::Record;
    m_record = {};
    m_path = std::move(path);
    m_previous = std::move(previous);
    m_started = false;
    m_lastInput.reset();
    m_lastWindow.reset();
    RCCFRG_LOG_INFO("record", "Запись ввода начнётся со старта игры%s%s", m_path.empty() ? "" : " — файл ",
                    m_path.c_str());
}

void InputRecording::hashData(std::vector<gameplay::HashedFile> files) {
    core::jobs().wait(m_hashTask);
    auto hash = std::make_shared<std::string>();
    m_dataHash = hash;
    m_dataChecked = false;
    m_hashTask = core::jobs().schedule([hash, files = std::move(files)] { *hash = gameplay::hashFiles(files); }, {},
                                       core::JobPriority::Background);
}

std::uint64_t InputRecording::recordStep() const noexcept {
    return m_started && m_logicStep >= m_base ? m_logicStep - m_base : 0;
}

void InputRecording::finish(const char* reason) {
    if (m_mode != Mode::Record) {
        return;
    }
    if (m_started) {
        flush(true);
        RCCFRG_LOG_INFO("record", "Запись ввода окончена (%s): %llu шагов (%s)%s%s", reason,
                        static_cast<unsigned long long>(m_record.header.steps), duration(m_record.header.steps).c_str(),
                        m_path.empty() ? "" : " — ", m_path.c_str());
    }
    m_mode = Mode::Off;
}

std::vector<std::uint8_t> InputRecording::encode() {
    if (!m_started || m_mode == Mode::Replay) {
        return {};
    }
    core::jobs().wait(m_hashTask); // хеш данных — в заголовок
    if (m_dataHash) {
        m_record.header.dataHash = *m_dataHash;
    }
    return gameplay::encodeRecord(m_record);
}

bool InputRecording::saveCopy(const std::string& path) {
    const std::vector<std::uint8_t> bytes = encode();
    if (bytes.empty()) {
        RCCFRG_LOG_WARN("record", "Записи ввода ещё нет: она начинается со старта игры");
        return false;
    }
    if (!writeRecordFile(path, bytes)) {
        return false;
    }
    RCCFRG_LOG_INFO("record", "Запись ввода сохранена: %s (%s)", core::realPath(path).c_str(),
                    duration(m_record.header.steps).c_str());
    return true;
}

void InputRecording::flush(bool now) {
    if (m_path.empty() || !m_started) {
        return;
    }
    core::jobs().wait(m_flushTask); // прежняя запись файла — до этой (один файл пишет кто-то один)
    if (!m_previous.empty()) {
        // Первая запись этого запуска: прежняя запись становится записью прошлого запуска.
        if (const auto old = core::readFile(m_path)) {
            (void)writeRecordFile(m_previous, *old);
        }
        m_previous.clear();
    }
    if (now) {
        (void)writeRecordFile(m_path, encode());
        return;
    }
    // Раз в 10 секунд: копия записи кодируется и пишется в фоне — кадр не ждёт.
    if (m_hashTask.done() && m_dataHash) {
        m_record.header.dataHash = *m_dataHash;
    }
    m_flushTask = core::jobs().schedule(
        [path = m_path, record = m_record] { (void)writeRecordFile(path, gameplay::encodeRecord(record)); }, {},
        core::JobPriority::Background);
}

data::LoadResult<gameplay::InputRecord> InputRecording::readReplay(const std::string& path) {
    std::string error;
    const auto bytes = core::readFile(path, error);
    if (!bytes) {
        return data::LoadResult<gameplay::InputRecord>::failure(path + ": " + error);
    }
    return gameplay::decodeRecord(*bytes, path);
}

void InputRecording::startReplay(gameplay::InputRecord record, bool check) {
    m_record = std::move(record);
    m_mode = Mode::Replay;
    m_check = check;
    const gameplay::RecordHeader& header = m_record.header;
    const gameplay::RecordStart& first = m_record.starts.front();
    RCCFRG_LOG_INFO("replay", "Воспроизведение записи: %llu шагов (%s), движок %s, %s, проект «%s», старт — %s",
                    static_cast<unsigned long long>(header.steps), duration(header.steps).c_str(),
                    header.engine.c_str(), header.platform.c_str(), header.project.c_str(),
                    first.newGame     ? "новая игра"
                    : first.slot >= 0 ? "загрузка слота"
                                      : "снимок «с этого места»");
    // Решение 8 плана M16: шаг в шаг — та же сборка, та же платформа, те же данные.
    if (header.engine != core::versionString()) {
        RCCFRG_LOG_WARN("replay", "Запись сделана движком %s, а это %s — воспроизведение может разойтись",
                        header.engine.c_str(), core::versionString());
    }
    if (header.platform != gameplay::recordPlatform()) {
        RCCFRG_LOG_WARN("replay",
                        "Запись сделана на платформе %s, а это %s — совпадение шаг в шаг между платформами не обещано",
                        header.platform.c_str(), gameplay::recordPlatform());
    }
    if (header.project != m_session.project) {
        RCCFRG_LOG_WARN("replay", "Запись сделана в проекте «%s», а это «%s»", header.project.c_str(),
                        m_session.project.c_str());
    }
    if (!m_record.limits.empty()) {
        RCCFRG_LOG_WARN("replay",
                        "При записи срабатывал предел времени плагинов (%zu раз, впервые — на шаге %llu): он зависит "
                        "от машины, воспроизведение может разойтись",
                        m_record.limits.size(), static_cast<unsigned long long>(m_record.limits.front()));
    }
}

bool InputRecording::writeReplaySaves(const gameplay::InputRecord& record, const std::string& directory) {
    core::createDirectories(directory);
    for (const std::string& name : core::listFiles(directory)) {
        if (name.find('/') == std::string::npos) {
            (void)core::removeFile(directory + name);
        }
    }
    const std::string& settings = record.header.settings;
    if (!core::writeFileAtomic(directory + "settings.json",
                               {reinterpret_cast<const std::uint8_t*>(settings.data()), settings.size()})) {
        return false;
    }
    // Слоты — от старых к новым: время изменения файлов задаёт «Продолжить» (SaveStore::latest).
    const gameplay::SaveStore store(directory, 9999);
    const auto now = std::filesystem::file_time_type::clock::now();
    for (std::size_t i = 0; i < record.slots.size(); ++i) {
        const gameplay::RecordSlot& slot = record.slots[i];
        const std::string path = store.path(slot.slot);
        if (!core::writeFileAtomic(path, slot.save)) {
            return false;
        }
        std::error_code error;
        const auto age = std::chrono::seconds(static_cast<long long>(record.slots.size() - i));
        std::filesystem::last_write_time(core::fsPath(core::realPath(path)), now - age, error);
    }
    return true;
}

std::optional<std::vector<std::uint8_t>> InputRecording::replayLoad(int slot) {
    if (m_nextStart < m_record.starts.size()) {
        const gameplay::RecordStart& next = m_record.starts[m_nextStart];
        if (!next.newGame && next.slot == slot) {
            return next.save;
        }
    }
    diverged("загрузка слота " + std::to_string(slot) + " — в записи на этом месте её нет");
    return std::nullopt;
}

void InputRecording::beforeStep(std::uint64_t logicStep, input::Input& input) {
    m_logicStep = logicStep;
    if (!replaying()) {
        return;
    }
    const std::uint64_t step = recordStep();
    const std::vector<gameplay::RecordInput>& inputs = m_record.inputs;
    while (m_inputIndex + 1 < inputs.size() && inputs[m_inputIndex + 1].step <= step) {
        ++m_inputIndex;
    }
    if (inputs.empty() || inputs[m_inputIndex].step > step) {
        input::StepInput neutral;
        neutral.lastDevice = m_record.header.device;
        input.applyStep(neutral);
        return;
    }
    const gameplay::RecordInput& row = inputs[m_inputIndex];
    if (row.step == step && m_started) {
        input.applyStep(row.input);
        return;
    }
    // Правки поля и нажатия захвата — только на своём шаге; до старта — тоже без них.
    input::StepInput held = row.input;
    held.edits.clear();
    held.captured.clear();
    input.applyStep(held);
}

std::optional<gameplay::RecordWindow> InputRecording::replayWindow() const {
    if (m_mode != Mode::Replay) {
        return std::nullopt;
    }
    gameplay::RecordWindow window = m_record.header.window;
    const std::uint64_t step = recordStep();
    for (const gameplay::RecordWindowChange& change : m_record.windows) {
        if (change.step > step) {
            break;
        }
        window = change.window;
    }
    return window;
}

bool InputRecording::hashDue() const noexcept {
    return (recording() || replaying()) && m_started && recordStep() % gameplay::kRecordHashInterval == 0;
}

void InputRecording::afterStep(const input::StepInput& step, const gameplay::RecordWindow& window,
                               const gameplay::StateHash* hash) {
    if (!m_started || (m_mode != Mode::Record && !replaying())) {
        return;
    }
    const std::uint64_t at = recordStep();
    const std::uint64_t limitHits = m_scripts.limitHits();
    const bool limitHit = limitHits != m_limitHits;
    m_limitHits = limitHits;
    if (m_mode == Mode::Record) {
        // Правки поля и нажатия захвата (M16d) — события своего шага: строка пишется всегда.
        if (!m_lastInput || !sameState(*m_lastInput, step) || !step.edits.empty() || !step.captured.empty()) {
            m_record.inputs.push_back({at, step});
            m_lastInput = step;
        }
        if (at == 0) {
            m_record.header.window = window;
            m_record.header.device = step.lastDevice;
        } else if (m_lastWindow && *m_lastWindow != window) {
            m_record.windows.push_back({at, window});
        }
        m_lastWindow = window;
        if (limitHit) {
            m_record.limits.push_back(at);
        }
        if (hash != nullptr) {
            m_record.hashes.push_back({at, *hash});
        }
        m_record.header.steps = at + 1;
        if (m_record.header.steps % kFlushSteps == 0) {
            flush(false);
        }
        return;
    }

    // Воспроизведение.
    if (!m_dataChecked && m_hashTask.done() && m_dataHash) {
        m_dataChecked = true;
        if (!m_record.header.dataHash.empty() && *m_dataHash != m_record.header.dataHash) {
            RCCFRG_LOG_WARN("replay",
                            "Данные игры не те, что при записи (хеш %s, в записи %s) — воспроизведение "
                            "может разойтись",
                            m_dataHash->c_str(), m_record.header.dataHash.c_str());
        }
    }
    const std::vector<std::uint64_t>& limits = m_record.limits;
    while (m_limitIndex < limits.size() && limits[m_limitIndex] < at) {
        ++m_limitIndex;
    }
    const bool recordedLimit = m_limitIndex < limits.size() && limits[m_limitIndex] == at;
    if (limitHit && !recordedLimit) {
        RCCFRG_LOG_WARN("replay", "Шаг %llu: сработал предел времени плагинов, а при записи — нет",
                        static_cast<unsigned long long>(at));
    }
    const std::vector<gameplay::RecordHash>& hashes = m_record.hashes;
    while (m_hashIndex < hashes.size() && hashes[m_hashIndex].step < at) {
        ++m_hashIndex;
    }
    if (hash != nullptr && m_hashIndex < hashes.size() && hashes[m_hashIndex].step == at) {
        const gameplay::StateHash& expected = hashes[m_hashIndex].hash;
        std::string parts;
        for (std::size_t i = 0; i < gameplay::kHashPartCount; ++i) {
            if (expected.parts[i] != hash->parts[i]) {
                parts += (parts.empty() ? "" : ", ") +
                         std::string(gameplay::hashPartName(static_cast<gameplay::HashPart>(i)));
            }
        }
        if (!parts.empty()) {
            diverged("разошлось: " + parts);
        }
    }
    if (at + 1 >= m_record.header.steps) {
        finishReplay();
    }
}

void InputRecording::diverged(const std::string& what) {
    const std::uint64_t at = recordStep();
    if (m_divergences == 0) {
        m_firstDivergence = at;
        m_firstDivergencePart = what;
    }
    ++m_divergences;
    RCCFRG_LOG_ERROR("replay", "Расхождение на шаге %llu (%s): %s", static_cast<unsigned long long>(at),
                     duration(at).c_str(), what.c_str());
}

void InputRecording::finishReplay() {
    m_replayDone = true;
    if (m_divergences == 0) {
        RCCFRG_LOG_INFO("replay", "Воспроизведение окончено: %llu шагов (%s), расхождений нет",
                        static_cast<unsigned long long>(m_record.header.steps),
                        duration(m_record.header.steps).c_str());
    } else {
        RCCFRG_LOG_ERROR("replay", "Воспроизведение окончено: %llu шагов, расхождений: %d (первое — шаг %llu: %s)",
                         static_cast<unsigned long long>(m_record.header.steps), m_divergences,
                         static_cast<unsigned long long>(m_firstDivergence), m_firstDivergencePart.c_str());
    }
    if (!m_check) {
        RCCFRG_LOG_INFO("replay", "Дальше — управление игрока (сохранения — в папке воспроизведения)");
    }
}

void InputRecording::started(Start start, const data::Settings& settings, const gameplay::SaveStore& saves) {
    if (m_mode == Mode::Record) {
        if (!m_started) {
            m_started = true;
            m_base = m_logicStep;
            m_limitHits = m_scripts.limitHits();
            gameplay::RecordHeader& header = m_record.header;
            header.engine = core::versionString();
            header.platform = gameplay::recordPlatform();
            header.project = m_session.project;
            header.startedAt = nowSeconds();
            header.settings = data::serializeSettings(settings);
            header.newGame = m_session.newGame;
            header.clockEpoch = m_scripts.clockEpoch();
            header.clockSteps = m_scripts.clockSteps();
            header.virtualPad = m_session.virtualPad;
            header.screenKeyboard = m_session.screenKeyboard;
            header.debugPanel = m_session.debugPanel;
            header.recordingExport = m_session.recordingExport;
            // Слоты на начало записи — от старых к новым (по ним воспроизведение покажет те же «Продолжить» и списки).
            std::vector<std::pair<std::int64_t, int>> slots;
            for (int slot = 0; slot <= saves.slots(); ++slot) {
                if (const std::optional<std::int64_t> time = core::fileModifiedTime(saves.path(slot))) {
                    slots.emplace_back(*time, slot);
                }
            }
            std::sort(slots.begin(), slots.end());
            for (const auto& [time, slot] : slots) {
                if (const auto bytes = core::readFile(saves.path(slot))) {
                    std::vector<std::uint8_t> slotSave = gameplay::slotHeaderSave(*bytes);
                    if (!slotSave.empty()) {
                        m_record.slots.push_back({slot, std::move(slotSave)});
                    }
                }
            }
            RCCFRG_LOG_INFO("record", "Запись ввода идёт: старт — %s",
                            start.newGame     ? "новая игра"
                            : start.slot >= 0 ? "загрузка слота"
                                              : "снимок «с этого места»");
        }
        m_record.starts.push_back(
            {recordStep(), start.newGame, start.fade, std::move(start.save), start.slot, m_scripts.randomState()});
        return;
    }
    if (m_mode != Mode::Replay) {
        return;
    }
    if (!m_started) {
        m_started = true;
        m_base = m_logicStep;
        m_limitHits = m_scripts.limitHits();
        m_scripts.setClock(m_record.header.clockEpoch, m_record.header.clockSteps);
    }
    if (replayDone()) {
        return;
    }
    const std::uint64_t at = recordStep();
    if (m_nextStart >= m_record.starts.size()) {
        diverged(std::string(start.newGame ? "новая игра" : "загрузка") + " — в записи стартов больше нет");
        return;
    }
    const gameplay::RecordStart& expected = m_record.starts[m_nextStart];
    if (expected.step != at || expected.newGame != start.newGame || expected.slot != start.slot) {
        diverged("старт игры не совпадает с записью (в записи — шаг " + std::to_string(expected.step) + ", " +
                 (expected.newGame ? "новая игра" : "загрузка") + ")");
    }
    m_scripts.setRandomState(expected.plugins);
    ++m_nextStart;
}

} // namespace rccfrg::player
