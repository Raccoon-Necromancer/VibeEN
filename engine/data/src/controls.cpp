#include <rccfrg/data/controls.hpp>

#include <algorithm>
#include <array>

namespace rccfrg::data {

namespace {

// Хирагана и катакана — по три пятёрки годзюон в строке: основные слоги, звонкие и полузвонкие, малые, затем «ん»,
// «っ», малые «ゃゅょゎ», «ゔ» и знаки «ー・～».
const std::array<LetterPage, 5> kPages = {{
    {"cyrillic", "АБВ", 11,
     "АБВГДЕЁЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯ"
     "абвгдеёжзийклмнопрстуфхцчшщъыьэюя"},
    {"latin", "ABC", 13,
     "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
     "abcdefghijklmnopqrstuvwxyz"},
    {"symbols", "123", 10,
     "1234567890"
     ".,!?-'\"():"
     ";&+=*/#@%~"},
    {"hiragana", "あ", 15,
     "あいうえおかきくけこさしすせそ"
     "たちつてとなにぬねのはひふへほ"
     "まみむめもやゆよわをらりるれろ"
     "がぎぐげござじずぜぞだぢづでど"
     "ばびぶべぼぱぴぷぺぽぁぃぅぇぉ"
     "んっゃゅょゎゔー・～"},
    {"katakana", "ア", 15,
     "アイウエオカキクケコサシスセソ"
     "タチツテトナニヌネノハヒフヘホ"
     "マミムメモヤユヨワヲラリルレロ"
     "ガギグゲゴザジズゼゾダヂヅデド"
     "バビブベボパピプペポァィゥェォ"
     "ンッャュョヮヴー・～"},
}};

// Языки на кириллице (ISO 639-1).
constexpr std::string_view kCyrillicLanguages[] = {"ru", "uk", "be", "bg", "sr", "mk", "kk", "ky", "mn", "tg", "tt"};

std::vector<LetterPage> pages(std::initializer_list<std::string_view> ids) {
    std::vector<LetterPage> result;
    for (const std::string_view id : ids) {
        result.push_back(*findBuiltinLetterPage(id));
    }
    return result;
}

} // namespace

std::span<const LetterPage> builtinLetterPages() noexcept {
    return kPages;
}

const LetterPage* findBuiltinLetterPage(std::string_view id) noexcept {
    const auto it = std::find_if(kPages.begin(), kPages.end(), [id](const LetterPage& page) { return page.id == id; });
    return it == kPages.end() ? nullptr : &*it;
}

std::vector<LetterPage> defaultLetterPages(std::string_view language) {
    // Код языка — до «-» или «_»: "en-US" → "en".
    const std::string_view code = language.substr(0, language.find_first_of("-_"));
    if (std::find(std::begin(kCyrillicLanguages), std::end(kCyrillicLanguages), code) != std::end(kCyrillicLanguages)) {
        return pages({"cyrillic", "latin", "symbols"});
    }
    if (code == "ja") {
        return pages({"hiragana", "katakana", "latin", "symbols"});
    }
    if (code == "zh" || code == "ko") {
        return {};
    }
    return pages({"latin", "symbols"});
}

std::vector<LetterPage> letterPages(const ControlsDef& controls, std::string_view language) {
    return controls.letterPages ? *controls.letterPages : defaultLetterPages(language);
}

} // namespace rccfrg::data
