#pragma once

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
};

// Прямоугольник в физических пикселях экрана.
struct PixelRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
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
    int width = 0;  // размер текстуры в пикселях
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

} // namespace rccfrg::render
