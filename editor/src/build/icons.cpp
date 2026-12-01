#include <rccfrg/build/icons.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace rccfrg::build {

namespace {

constexpr double kLegacyDp = 48.0;
constexpr double kAdaptiveDp = 108.0;
constexpr double kSafeZoneDp = 66.0;
constexpr double kVisibleDp = 72.0;

struct Density {
    const char* name;
    double scale;
};
constexpr std::array<Density, 5> kDensities = {Density{"mdpi", 1.0}, Density{"hdpi", 1.5}, Density{"xhdpi", 2.0},
                                               Density{"xxhdpi", 3.0}, Density{"xxxhdpi", 4.0}};

std::uint8_t alphaAt(const render::Image& image, int x, int y) {
    return image.pixels
        [(static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x)) * 4 + 3];
}

const std::uint8_t* pixelAt(const render::Image& image, int x, int y) {
    return &image.pixels[(static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) +
                          static_cast<std::size_t>(x)) *
                         4];
}

render::Image blank(int width, int height, std::uint32_t rgba) {
    render::Image image;
    image.width = width;
    image.height = height;
    image.pixels.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
    for (std::size_t i = 0; i < image.pixels.size(); i += 4) {
        image.pixels[i] = static_cast<std::uint8_t>(rgba >> 24);
        image.pixels[i + 1] = static_cast<std::uint8_t>(rgba >> 16);
        image.pixels[i + 2] = static_cast<std::uint8_t>(rgba >> 8);
        image.pixels[i + 3] = static_cast<std::uint8_t>(rgba);
    }
    return image;
}

// Наложить src поверх dst в точке (x, y) (обычное «source over»).
void composite(render::Image& dst, const render::Image& src, int x0, int y0) {
    for (int y = 0; y < src.height; ++y) {
        for (int x = 0; x < src.width; ++x) {
            const int dx = x0 + x;
            const int dy = y0 + y;
            if (dx < 0 || dy < 0 || dx >= dst.width || dy >= dst.height) {
                continue;
            }
            const std::uint8_t* s = pixelAt(src, x, y);
            std::uint8_t* d = &dst.pixels[(static_cast<std::size_t>(dy) * static_cast<std::size_t>(dst.width) +
                                           static_cast<std::size_t>(dx)) *
                                          4];
            const double sa = s[3] / 255.0;
            const double da = d[3] / 255.0;
            const double outA = sa + da * (1.0 - sa);
            for (int c = 0; c < 3; ++c) {
                const double value = outA > 0.0 ? (s[c] * sa + d[c] * da * (1.0 - sa)) / outA : 0.0;
                d[c] = static_cast<std::uint8_t>(std::clamp(std::lround(value), 0L, 255L));
            }
            d[3] = static_cast<std::uint8_t>(std::clamp(std::lround(outA * 255.0), 0L, 255L));
        }
    }
}

std::vector<std::uint8_t> png(const render::Image& image) {
    return render::encodePng(image);
}

} // namespace

render::Image squareIcon(const render::Image& image) {
    int left = image.width;
    int top = image.height;
    int right = -1;
    int bottom = -1;
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            if (alphaAt(image, x, y) > 8) {
                left = std::min(left, x);
                right = std::max(right, x);
                top = std::min(top, y);
                bottom = std::max(bottom, y);
            }
        }
    }
    if (right < 0) {
        return image; // пустая картинка — как есть
    }
    const int w = right - left + 1;
    const int h = bottom - top + 1;
    const int side = std::max(w, h);
    render::Image square = blank(side, side, 0);
    const int ox = (side - w) / 2;
    const int oy = (side - h) / 2;
    for (int y = 0; y < h; ++y) {
        std::copy_n(pixelAt(image, left, top + y), static_cast<std::size_t>(w) * 4,
                    &square.pixels[(static_cast<std::size_t>(oy + y) * static_cast<std::size_t>(side) +
                                    static_cast<std::size_t>(ox)) *
                                   4]);
    }
    return square;
}

render::Image resizeImage(const render::Image& image, int width, int height) {
    render::Image out = blank(width, height, 0);
    if (image.width <= 0 || image.height <= 0 || width <= 0 || height <= 0) {
        return out;
    }
    const double sx = static_cast<double>(image.width) / width;
    const double sy = static_cast<double>(image.height) / height;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            std::array<double, 4> sum{}; // premultiplied
            double weight = 0.0;
            if (sx >= 1.0 && sy >= 1.0) {
                // Усреднение по площади: клетка источника [x*sx, (x+1)*sx) × [y*sy, (y+1)*sy).
                const double x0 = x * sx;
                const double x1 = (x + 1) * sx;
                const double y0 = y * sy;
                const double y1 = (y + 1) * sy;
                for (int iy = static_cast<int>(y0); iy < std::min(image.height, static_cast<int>(std::ceil(y1)));
                     ++iy) {
                    const double wy = std::min(y1, iy + 1.0) - std::max(y0, static_cast<double>(iy));
                    for (int ix = static_cast<int>(x0); ix < std::min(image.width, static_cast<int>(std::ceil(x1)));
                         ++ix) {
                        const double wx = std::min(x1, ix + 1.0) - std::max(x0, static_cast<double>(ix));
                        const double w = wx * wy;
                        const std::uint8_t* p = pixelAt(image, ix, iy);
                        const double a = p[3] / 255.0;
                        sum[0] += p[0] * a * w;
                        sum[1] += p[1] * a * w;
                        sum[2] += p[2] * a * w;
                        sum[3] += a * w;
                        weight += w;
                    }
                }
            } else {
                // Билинейно (увеличение).
                const double fx = std::clamp((x + 0.5) * sx - 0.5, 0.0, image.width - 1.0);
                const double fy = std::clamp((y + 0.5) * sy - 0.5, 0.0, image.height - 1.0);
                const int ix = static_cast<int>(fx);
                const int iy = static_cast<int>(fy);
                const double tx = fx - ix;
                const double ty = fy - iy;
                for (int k = 0; k < 4; ++k) {
                    const int px = std::min(image.width - 1, ix + (k & 1));
                    const int py = std::min(image.height - 1, iy + (k >> 1));
                    const double w = ((k & 1) != 0 ? tx : 1.0 - tx) * ((k >> 1) != 0 ? ty : 1.0 - ty);
                    const std::uint8_t* p = pixelAt(image, px, py);
                    const double a = p[3] / 255.0;
                    sum[0] += p[0] * a * w;
                    sum[1] += p[1] * a * w;
                    sum[2] += p[2] * a * w;
                    sum[3] += a * w;
                    weight += w;
                }
            }
            std::uint8_t* d = &out.pixels[(static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                                           static_cast<std::size_t>(x)) *
                                          4];
            const double alpha = weight > 0.0 ? sum[3] / weight : 0.0;
            for (int c = 0; c < 3; ++c) {
                const double value = sum[3] > 0.0 ? sum[static_cast<std::size_t>(c)] / sum[3] : 0.0;
                d[c] = static_cast<std::uint8_t>(std::clamp(std::lround(value), 0L, 255L));
            }
            d[3] = static_cast<std::uint8_t>(std::clamp(std::lround(alpha * 255.0), 0L, 255L));
        }
    }
    return out;
}

std::uint32_t edgeColor(const render::Image& image) {
    const int w = image.width;
    const int h = image.height;
    std::array<std::vector<int>, 3> samples;
    const auto sample = [&](int x, int y) {
        const std::uint8_t* p = pixelAt(image, std::clamp(x, 0, w - 1), std::clamp(y, 0, h - 1));
        for (std::size_t c = 0; c < 3; ++c) {
            samples[c].push_back(p[c]);
        }
    };
    for (int y = h / 5; y < h - h / 5; y += std::max(1, h / 64)) {
        for (int x = 0; x < w; ++x) {
            if (alphaAt(image, x, y) > 200) {
                sample(x + 4, y);
                break;
            }
        }
        for (int x = w - 1; x >= 0; --x) {
            if (alphaAt(image, x, y) > 200) {
                sample(x - 4, y);
                break;
            }
        }
    }
    for (int x = w / 5; x < w - w / 5; x += std::max(1, w / 64)) {
        for (int y = 0; y < h; ++y) {
            if (alphaAt(image, x, y) > 200) {
                sample(x, y + 4);
                break;
            }
        }
        for (int y = h - 1; y >= 0; --y) {
            if (alphaAt(image, x, y) > 200) {
                sample(x, y - 4);
                break;
            }
        }
    }
    if (samples[0].empty()) {
        return 0xFFFFFF;
    }
    std::uint32_t color = 0;
    for (std::size_t c = 0; c < 3; ++c) {
        std::vector<int>& values = samples[c];
        std::sort(values.begin(), values.end());
        const std::size_t n = values.size();
        const int median = n % 2 == 1 ? values[n / 2] : (values[n / 2 - 1] + values[n / 2]) / 2;
        color = (color << 8) | static_cast<std::uint32_t>(median);
    }
    return color;
}

double safeZoneFraction(const render::Image& image) {
    const int w = image.width;
    const int h = image.height;
    const int step = std::max(1, w / 256);
    const double cx = (w - 1) / 2.0;
    const double cy = (h - 1) / 2.0;
    double farthest = 0.0;
    for (int y = 0; y < h; y += step) {
        for (int x = 0; x < w; x += step) {
            if (alphaAt(image, x, y) > 32) {
                farthest = std::max(farthest, std::hypot(x - cx, y - cy));
            }
        }
    }
    if (farthest <= 0.0) {
        return kSafeZoneDp / kAdaptiveDp;
    }
    return (kSafeZoneDp / 2.0) / kAdaptiveDp * w / farthest;
}

std::vector<std::uint8_t> makeIco(const render::Image& square, const std::vector<int>& sizes) {
    std::vector<std::vector<std::uint8_t>> images;
    images.reserve(sizes.size());
    for (const int size : sizes) {
        images.push_back(png(resizeImage(square, size, size)));
    }
    std::vector<std::uint8_t> out;
    const auto put16 = [&](std::uint32_t v) {
        out.push_back(static_cast<std::uint8_t>(v & 0xFF));
        out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
    };
    const auto put32 = [&](std::uint32_t v) {
        put16(v & 0xFFFF);
        put16(v >> 16);
    };
    put16(0);
    put16(1);
    put16(static_cast<std::uint32_t>(sizes.size()));
    std::uint32_t offset = static_cast<std::uint32_t>(6 + 16 * sizes.size());
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        const auto side = static_cast<std::uint8_t>(sizes[i] >= 256 ? 0 : sizes[i]);
        out.push_back(side);
        out.push_back(side);
        out.push_back(0); // цветов в палитре
        out.push_back(0);
        put16(1); // плоскости
        put16(32); // бит на пиксель
        put32(static_cast<std::uint32_t>(images[i].size()));
        put32(offset);
        offset += static_cast<std::uint32_t>(images[i].size());
    }
    for (const std::vector<std::uint8_t>& image : images) {
        out.insert(out.end(), image.begin(), image.end());
    }
    return out;
}

std::vector<AndroidIconSet> makeAndroidIcons(const render::Image& square) {
    const std::uint32_t background = edgeColor(square);
    const double fraction = safeZoneFraction(square);
    std::vector<AndroidIconSet> sets;
    for (const Density& density : kDensities) {
        AndroidIconSet set;
        set.density = density.name;
        const int legacy = static_cast<int>(std::lround(kLegacyDp * density.scale));
        set.legacy = png(resizeImage(square, legacy, legacy));

        const int layer = static_cast<int>(std::lround(kAdaptiveDp * density.scale));
        const int inner = static_cast<int>(std::lround(layer * fraction));
        render::Image foreground = blank(layer, layer, (background << 8) | 0xFFu);
        composite(foreground, resizeImage(square, inner, inner), (layer - inner) / 2, (layer - inner) / 2);
        set.foreground = png(foreground);

        // Круглый: видимая часть адаптивного (72 из 108 dp) в круге.
        const int crop = static_cast<int>(std::lround(layer * (kAdaptiveDp - kVisibleDp) / 2.0 / kAdaptiveDp));
        render::Image visible = blank(layer - 2 * crop, layer - 2 * crop, 0);
        for (int y = 0; y < visible.height; ++y) {
            std::copy_n(pixelAt(foreground, crop, crop + y), static_cast<std::size_t>(visible.width) * 4,
                        &visible.pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(visible.width) * 4]);
        }
        render::Image round = resizeImage(visible, legacy, legacy);
        const double radius = legacy / 2.0;
        for (int y = 0; y < legacy; ++y) {
            for (int x = 0; x < legacy; ++x) {
                int inside = 0;
                for (int sy = 0; sy < 4; ++sy) {
                    for (int sx = 0; sx < 4; ++sx) {
                        const double px = x + (sx + 0.5) / 4.0 - radius;
                        const double py = y + (sy + 0.5) / 4.0 - radius;
                        inside += px * px + py * py <= radius * radius ? 1 : 0;
                    }
                }
                std::uint8_t& a = round.pixels[(static_cast<std::size_t>(y) * static_cast<std::size_t>(legacy) +
                                                static_cast<std::size_t>(x)) *
                                                   4 +
                                               3];
                a = static_cast<std::uint8_t>(a * inside / 16);
            }
        }
        set.round = png(round);
        sets.push_back(std::move(set));
    }
    return sets;
}

} // namespace rccfrg::build
