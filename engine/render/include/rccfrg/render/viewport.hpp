#pragma once

#include <optional>

namespace rccfrg::render {

// Правила вывода картинки на экран любого размера и пропорций.
// Обоснование и примеры — docs/decisions/0002-resolution-and-tiles.md.
struct ViewportSettings {
    // Безопасная область в логических пикселях (лп): видна целиком на любом экране.
    double safeWidth = 1280.0;
    double safeHeight = 720.0;

    // Допустимый диапазон пропорций видимой области (ширина / высота).
    // Экран уже minAspect — поля сверху и снизу, шире maxAspect — поля по бокам.
    double minAspect = 4.0 / 3.0;
    double maxAspect = 2.4;

    // Вывод на всё окно без полей, один логический пиксель — один физический (редактор: его
    // интерфейс и окна карт сами решают, что где рисовать). Остальные поля тогда не действуют.
    bool fillWindow = false;
};

// Прямоугольник в физических пикселях экрана.
struct PixelRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    friend bool operator==(const PixelRect&, const PixelRect&) = default;
};

struct Viewport {
    // Куда выводится картинка, в физических пикселях. Всё, что снаружи, — поля.
    PixelRect output;

    // Сколько физических пикселей приходится на один логический.
    double scale = 0.0;

    // Видимая область в логических пикселях. Всегда не меньше безопасной.
    double visibleWidth = 0.0;
    double visibleHeight = 0.0;

    // Целочисленное увеличение промежуточной текстуры мира в режиме «пиксель-арт»:
    // мир рисуется с увеличением pixelArtPrescale методом ближайшего соседа,
    // а затем плавно сводится к размеру output. Равно ceil(scale), но не меньше 1.
    int pixelArtPrescale = 1;

    // Окно свёрнуто или имеет нулевой размер — рисовать некуда.
    [[nodiscard]] bool isEmpty() const noexcept { return output.width <= 0 || output.height <= 0; }
};

// Промежуточная текстура мира в режиме «пиксель-арт».
struct WorldTarget {
    int width = 0; // размер текстуры в пикселях
    int height = 0;
    int prescale = 0; // целое увеличение мира; 0 — текстура не нужна или не помещается
    // Часть текстуры, занятая видимой областью: visibleWidth·prescale × visibleHeight·prescale.
    double usedWidth = 0.0;
    double usedHeight = 0.0;

    [[nodiscard]] bool isEmpty() const noexcept { return prescale <= 0; }
};

// Размер промежуточной текстуры для области вывода. Увеличение — viewport.pixelArtPrescale;
// если текстура не помещается в maxDimension (предел GPU), увеличение уменьшается.
// Пустой результат: область вывода пуста или текстура не помещается даже при ×1.
[[nodiscard]] WorldTarget pixelArtTarget(const Viewport& viewport, int maxDimension);

// Рассчитать область вывода для экрана (или окна) размером pixelWidth × pixelHeight
// физических пикселей.
[[nodiscard]] Viewport computeViewport(int pixelWidth, int pixelHeight, const ViewportSettings& settings = {});

// Масштаб интерфейса и системная безопасная область окна (вырез камеры, скруглённые углы).
// Принадлежит плееру, окна и сцены читают её каждый кадр.
struct UiMetrics {
    // Множитель масштаба UI (docs/architecture/11-ui.md, 11.2): на телефонах 1–1,5.
    double scale = 1.0;
    // Системная безопасная область в физических пикселях окна; нет — весь экран.
    std::optional<PixelRect> deviceSafeArea;
    // Верх экранной клавиатуры телефона в физических пикселях окна (M16b): клавиатура закрывает окно от него до низа,
    // экраны с полем ввода поднимают поле над ней. Нет — клавиатура не видна.
    std::optional<int> screenKeyboardTop;
};

// Вывод не уже этого — вытянутый телефон в альбомной ориентации: системные отступы сверху и снизу —
// зоны жестов, их область интерфейса не учитывает (см. computeUiArea).
inline constexpr double kWidePhoneAspect = 1.9;

// Область интерфейса в проходе UI: безопасная область ADR-0002 (по центру видимой, в пределах
// видимой), обрезанная системной безопасной областью (на вытянутом телефоне — только слева и справа). Внутри неё
// работают «лп интерфейса»: логические пиксели, умноженные на масштаб UI.
struct UiArea {
    // Физические пиксели области вывода (как координаты прохода UI).
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    // Физических пикселей на один лп интерфейса: Viewport::scale × UiMetrics::scale.
    float unit = 1.0f;

    // Размер области в лп интерфейса.
    [[nodiscard]] float logicalWidth() const noexcept { return width / unit; }
    [[nodiscard]] float logicalHeight() const noexcept { return height / unit; }
    // Длина в лп интерфейса → целые физические пиксели.
    [[nodiscard]] float px(float logical) const noexcept;

    friend bool operator==(const UiArea&, const UiArea&) = default;
};

// safeWidth × safeHeight — безопасная область в лп (по умолчанию 1280×720).
[[nodiscard]] UiArea computeUiArea(const Viewport& viewport, const UiMetrics& metrics, double safeWidth = 1280.0,
                                   double safeHeight = 720.0);

// Масштаб UI по умолчанию, чтобы элемент высотой targetLogical лп был не меньше minMillimeters
// на экране с плотностью dpi (точек на дюйм), в пределах [1, maxScale]. dpi ≤ 0 — 1.
[[nodiscard]] double defaultUiScale(double viewportScale, double dpi, double targetLogical = 56.0,
                                    double minMillimeters = 7.0, double maxScale = 1.5) noexcept;

} // namespace rccfrg::render
