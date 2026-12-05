// Фаззинг разметки сообщений и посимвольного вывода (решение 2 плана M7): ошибка разметки выводится
// текстом, но готовый текст, диапазоны цветов, остановки и мгновенные фрагменты обязаны быть
// согласованы — иначе __builtin_trap(), и фаззер сохраняет вход.

#include <rccfrg/ui/markup.hpp>
#include <rccfrg/ui/typewriter.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

using namespace rccfrg;

namespace {

void check(bool condition) {
    if (!condition) {
        __builtin_trap();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view source(reinterpret_cast<const char*>(data), size);
    ui::MarkupContext context;
    context.namedColor = [](std::string_view name) -> std::optional<render::Color> {
        if (name == "accent") {
            return render::Color{1.0f, 0.8f, 0.2f, 1.0f};
        }
        return std::nullopt;
    };
    context.variable = [](int id) -> std::optional<std::string> {
        return id >= 1 && id <= 100 ? std::optional<std::string>(std::to_string(id * 7)) : std::nullopt;
    };
    context.variableId = [](std::string_view name) -> std::optional<int> {
        return name == "garden_answer" ? std::optional<int>(12) : std::nullopt;
    };
    context.translate = [](std::string_view key) -> std::optional<std::string> {
        return key == "menu.items" ? std::optional<std::string>("Предметы {var:1}") : std::nullopt;
    };
    context.lookup = [](std::string_view key, std::string_view arg) -> std::optional<std::string> {
        if (key == "gold") {
            return "125";
        }
        if (key == "actor" && arg == "1") {
            return "Енот";
        }
        return std::nullopt;
    };

    const ui::MarkedText marked = ui::parseMarkup(source, context);
    const std::size_t length = marked.text.size();
    std::size_t previous = 0;
    for (const ui::ColorSpan& span : marked.colors) {
        check(span.range.begin >= previous && span.range.begin <= span.range.end && span.range.end <= length);
        previous = span.range.end;
    }
    previous = 0;
    for (const ui::TextStop& stop : marked.stops) {
        check(stop.offset >= previous && stop.offset <= length);
        previous = stop.offset;
    }
    previous = 0;
    for (const ui::TextRange& range : marked.instant) {
        check(range.begin >= previous && range.begin <= range.end && range.end <= length);
        previous = range.end;
    }

    // Вывод до конца: показанное не убывает и не выходит за текст; шагов — не больше, чем символов
    // плюс паузы [wait=N] (их длина ограничена разборщиком).
    std::size_t budget = length + marked.stops.size() + 16;
    for (const ui::TextStop& stop : marked.stops) {
        check(stop.frames >= 0);
        budget += static_cast<std::size_t>(stop.frames);
    }
    if (budget > 2'000'000) {
        return 0; // много длинных пауз — честно, но фаззеру долго
    }
    ui::Typewriter writer;
    writer.start(&marked, 3.0f);
    std::size_t revealed = 0;
    for (std::size_t steps = 0; !writer.done(); ++steps) {
        check(steps <= budget);
        if (writer.paused()) {
            writer.advance();
        } else {
            writer.step();
        }
        check(writer.revealed() >= revealed && writer.revealed() <= length);
        revealed = writer.revealed();
    }
    check(writer.revealed() == length);
    return 0;
}
