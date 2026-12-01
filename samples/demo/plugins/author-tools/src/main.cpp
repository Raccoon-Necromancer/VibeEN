// Плагин редактора «Помощник автора» (author-tools) — демо плагинов редактора (план M6f).
//
// «Плагины → Помощник автора → Цены…»: форма — раздел базы данных, изменение в процентах, округление;
// новые цены записываются одним шагом истории (Ctrl+Z возвращает все). Если после правки движок находит в
// данных ошибку (цена меньше 0 при −200 %), правка отменяется целиком — плагин показывает сообщение.
//
// Проверка «Длинные сообщения»: сообщение (команда «Текст»), которое при переносе по словам на
// «Символов в строке» занимает больше «Строк в окне», — предупреждение «Проверки» с переходом к команде.
//
// Собирается в author-tools.wasm кнопкой «Собрать» в панели «Плагины» (или rccfrg-editor --build-plugin
// author-tools) — SDK рядом с редактором: editor/plugin-sdk.

#include <rccfrg/editor_plugin.hpp>

#include <cmath>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace ed = rccfrg::editor;

namespace {

struct Section {
    const char* id;
    const char* label;
};
constexpr Section kSections[] = {
    {"items", "Предметы"},
    {"weapons", "Оружие"},
    {"armors", "Экипировка"},
    {"accessories", "Аксессуары"},
};

const char* sectionLabel(const std::string& id) {
    for (const Section& section : kSections) {
        if (id == section.id) {
            return section.label;
        }
    }
    return "?";
}

// Новая цена: изменение в процентах, округление до step (0 — так и остаётся: «не продаётся»).
long long newPrice(long long price, int percent, int step) {
    if (price == 0) {
        return 0;
    }
    const double value = static_cast<double>(price) * (100.0 + percent) / 100.0;
    return static_cast<long long>(std::llround(value / step)) * step;
}

void applyPrices(const ed::Json& values) {
    const std::string section = values.value("section", std::string("items"));
    const int percent = values.value("percent", 10);
    const int step = std::stoi(values.value("round", std::string("1")));
    const std::string path = "data/database/" + section + ".json";
    std::string error;
    std::optional<ed::Json> document = ed::project::read(path, &error);
    if (!document || !document->contains(section)) {
        ed::ui::message("Нет раздела " + path + (error.empty() ? std::string() : ": " + error));
        return;
    }
    int changed = 0;
    for (ed::Json& record : (*document)[section]) {
        if (record.contains("price") && record["price"].is_number_integer()) {
            const long long price = record["price"].get<long long>();
            const long long next = newPrice(price, percent, step);
            if (next != price) {
                record["price"] = next;
                ++changed;
            }
        }
    }
    const std::string change = (percent >= 0 ? "+" : "−") + std::to_string(std::abs(percent)) + " %";
    const ed::Result result = ed::project::edit(std::string("Цены: ") + sectionLabel(section) + " " + change,
                                                [&](ed::Edit& edit) { edit.write(path, *document); });
    if (!result) {
        ed::ui::message("Цены не изменены — движок нашёл ошибку в данных:\n" + result.message);
        return;
    }
    ed::ui::status(std::string(sectionLabel(section)) + " " + change + ": цен изменено — " + std::to_string(changed));
}

void prices() {
    ed::Json choices = ed::Json::array();
    for (const Section& section : kSections) {
        choices.push_back({{"value", section.id}, {"label", section.label}});
    }
    const ed::Json fields = {
        {{"id", "section"}, {"type", "choice"}, {"label", "Раздел"}, {"values", choices}, {"default", "items"}},
        {{"id", "percent"},
         {"type", "int"},
         {"label", "Изменение, %"},
         {"default", 10},
         {"min", -1000},
         {"max", 1000},
         {"description", "+10 — на десятую дороже, −20 — на пятую дешевле."}},
        {{"id", "round"},
         {"type", "choice"},
         {"label", "Округлить до"},
         {"values", ed::Json::array({{{"value", "1"}, {"label", "1"}}, {{"value", "5"}, {"label", "5"}},
                                     {{"value", "10"}, {"label", "10"}}})},
         {"default", "1"}},
    };
    ed::ui::form("Цены", fields, ed::Json::object(), [](const std::optional<ed::Json>& values) {
        if (values) {
            applyPrices(*values);
        }
    });
}

// --- проверка «Длинные сообщения» ---

// Видимые символы строки: разметка [color=…], [wait=…] не видна, вставка {var:6} — около 6 символов.
std::size_t visibleLength(std::string_view text) {
    std::size_t count = 0;
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] == '[') {
            const std::size_t end = text.find(']', i);
            if (end != std::string_view::npos) {
                i = end + 1;
                continue;
            }
        }
        if (text[i] == '{') {
            const std::size_t end = text.find('}', i);
            if (end != std::string_view::npos) {
                count += 6;
                i = end + 1;
                continue;
            }
        }
        const auto byte = static_cast<unsigned char>(text[i]);
        i += byte < 0x80 ? 1 : byte < 0xE0 ? 2 : byte < 0xF0 ? 3 : 4; // символ UTF-8
        ++count;
    }
    return count;
}

// Сколько строк займёт текст при переносе по словам на width символов.
int wrappedLines(const std::string& text, std::size_t width) {
    int lines = 0;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t end = std::min(text.find('\n', start), text.size());
        const std::string_view paragraph(text.data() + start, end - start);
        std::size_t line = 0;
        int count = 1;
        std::size_t word = 0;
        while (word < paragraph.size()) {
            std::size_t space = paragraph.find(' ', word);
            if (space == std::string_view::npos) {
                space = paragraph.size();
            }
            const std::size_t length = visibleLength(paragraph.substr(word, space - word));
            if (line > 0 && line + 1 + length > width) {
                ++count;
                line = length;
            } else {
                line += (line > 0 ? 1 : 0) + length;
            }
            word = space + 1;
        }
        lines += count;
        start = end + 1;
    }
    return lines;
}

struct Limits {
    std::size_t chars = 40;
    int lines = 3;
};

// Команды «Текст» в любом месте документа (карты, общие события, боевые события групп) — по пути движка.
void walk(const ed::Json& node, const std::string& path, const std::string& file, const Limits& limits,
          std::vector<ed::checks::Issue>& issues) {
    if (node.is_object()) {
        if (node.value("cmd", std::string()) == "text" && node.contains("text") && node["text"].is_string()) {
            const std::string text = ed::project::text(node["text"].get<std::string>());
            const int lines = wrappedLines(text, limits.chars);
            if (lines > limits.lines) {
                issues.push_back({file, path,
                                  "длинное сообщение: " + std::to_string(lines) + " строки по " +
                                      std::to_string(limits.chars) + " символов, в окне — " + std::to_string(limits.lines)});
            }
        }
        for (const auto& [key, value] : node.items()) {
            if (value.is_structured()) {
                walk(value, path.empty() ? key : path + "." + key, file, limits, issues);
            }
        }
    } else if (node.is_array()) {
        for (std::size_t i = 0; i < node.size(); ++i) {
            walk(node[i], path + "[" + std::to_string(i) + "]", file, limits, issues);
        }
    }
}

void longMessages(std::vector<ed::checks::Issue>& issues) {
    const ed::Json params = ed::params();
    Limits limits;
    limits.chars = static_cast<std::size_t>(params.value("lineChars", 40));
    limits.lines = params.value("windowLines", 3);
    for (const std::string& file : ed::project::files("data/")) {
        if (file.starts_with("data/strings/")) {
            continue;
        }
        if (const std::optional<ed::Json> document = ed::project::read(file)) {
            walk(*document, {}, file, limits, issues);
        }
    }
}

void start() {
    ed::menu::add("prices", "Цены…", prices);
    ed::checks::add("long-messages", "Длинные сообщения", longMessages);
}

} // namespace

RCCFRG_EDITOR_PLUGIN(start)
