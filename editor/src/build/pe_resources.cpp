#include <rccfrg/build/pe_resources.hpp>

#include <rccfrg/data/plugin.hpp>

#include <algorithm>
#include <bit>
#include <cstring>
#include <map>
#include <set>
#include <string_view>
#include <type_traits>

namespace rccfrg::build {

namespace {

constexpr std::uint16_t kRtIcon = 3;
constexpr std::uint16_t kRtGroupIcon = 14;
constexpr std::uint16_t kRtVersion = 16;
constexpr std::uint16_t kRtManifest = 24;
constexpr std::uint16_t kDefaultLanguage = 1033;
constexpr std::size_t kResourceDirectory = 2;
constexpr std::size_t kSecurityDirectory = 4;
constexpr std::uint64_t kMaxAddress = 0xFFFFFFFFu; // адреса (RVA) и размер образа — 32-битные

std::uint16_t u16(std::span<const std::uint8_t> b, std::size_t at) {
    return static_cast<std::uint16_t>(b[at] | (b[at + 1] << 8));
}

std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t at) {
    return static_cast<std::uint32_t>(b[at]) | (static_cast<std::uint32_t>(b[at + 1]) << 8) |
           (static_cast<std::uint32_t>(b[at + 2]) << 16) | (static_cast<std::uint32_t>(b[at + 3]) << 24);
}

void set16(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v) {
    b[at] = static_cast<std::uint8_t>(v & 0xFF);
    b[at + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFF);
}

void set32(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v) {
    set16(b, at, v & 0xFFFF);
    set16(b, at + 2, v >> 16);
}

void put16(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xFF));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
}

void put32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    put16(out, v & 0xFFFF);
    put16(out, v >> 16);
}

void pad(std::vector<std::uint8_t>& out, std::size_t alignment) {
    while (out.size() % alignment != 0) {
        out.push_back(0);
    }
}

std::uint64_t alignUp(std::uint64_t value, std::uint32_t alignment) {
    return (value + alignment - 1) / alignment * alignment;
}

std::u16string utf16(std::string_view text) {
    std::u16string out;
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        char32_t cp = 0xFFFD;
        std::size_t n = 1;
        if (c < 0x80) {
            cp = c;
        } else if ((c >> 5) == 0x6 && i + 1 < text.size()) {
            cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(text[i + 1]) & 0x3Fu);
            n = 2;
        } else if ((c >> 4) == 0xE && i + 2 < text.size()) {
            cp = ((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(text[i + 1]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(text[i + 2]) & 0x3Fu);
            n = 3;
        } else if ((c >> 3) == 0x1E && i + 3 < text.size()) {
            cp = ((c & 0x07u) << 18) | ((static_cast<unsigned char>(text[i + 1]) & 0x3Fu) << 12) |
                 ((static_cast<unsigned char>(text[i + 2]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(text[i + 3]) & 0x3Fu);
            n = 4;
        }
        i += n;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
        } else {
            out.push_back(static_cast<char16_t>(cp));
        }
    }
    return out;
}

std::string utf8(std::u16string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        char32_t cp = text[i];
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < text.size()) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (text[i + 1] - 0xDC00u);
            ++i;
        }
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

// --- PE -----------------------------------------------------------------------------------------

struct Section {
    std::size_t header = 0; // смещение заголовка раздела в файле
    std::string name;
    std::uint32_t virtualSize = 0;
    std::uint32_t virtualAddress = 0;
    std::uint32_t rawSize = 0;
    std::uint32_t rawPointer = 0;
};

struct Pe {
    std::size_t optional = 0;
    std::size_t numberOfSections = 0; // смещение поля
    std::uint32_t sectionAlignment = 0;
    std::uint32_t fileAlignment = 0;
    std::uint32_t sizeOfHeaders = 0;
    std::size_t dataDirectories = 0;
    std::uint32_t directoryCount = 0;
    std::size_t sectionTable = 0;
    std::vector<Section> sections;

    [[nodiscard]] std::size_t checksumOffset() const { return optional + 64; }
    [[nodiscard]] std::size_t sizeOfImageOffset() const { return optional + 56; }
    [[nodiscard]] std::size_t directory(std::size_t index) const { return dataDirectories + 8 * index; }

    [[nodiscard]] std::optional<std::size_t> offsetOf(std::uint32_t rva, std::uint32_t size) const {
        for (const Section& s : sections) {
            const std::uint32_t extent = std::max(s.virtualSize, s.rawSize);
            if (rva >= s.virtualAddress &&
                static_cast<std::uint64_t>(rva) + size <= static_cast<std::uint64_t>(s.virtualAddress) + extent) {
                if (static_cast<std::uint64_t>(rva - s.virtualAddress) + size > s.rawSize) {
                    return std::nullopt; // данные вне файла
                }
                return s.rawPointer + (rva - s.virtualAddress);
            }
        }
        return std::nullopt;
    }
};

std::optional<Pe> parsePe(std::span<const std::uint8_t> b, std::string& error) {
    if (b.size() < 0x40 || b[0] != 'M' || b[1] != 'Z') {
        error = "это не программа Windows (нет заголовка MZ)";
        return std::nullopt;
    }
    // Смещения из файла — в 64 битах: pe + 24 в uint32 переполнялось при e_lfanew ≥ 0xFFFFFFE8, и memcmp
    // читал за концом файла.
    const std::uint64_t pe = u32(b, 0x3C);
    if (pe + 24 > b.size() || std::memcmp(b.data() + pe, "PE\0\0", 4) != 0) {
        error = "это не программа Windows (нет заголовка PE)";
        return std::nullopt;
    }
    Pe info;
    const std::size_t coff = pe + 4;
    info.numberOfSections = coff + 2;
    const std::uint16_t sectionCount = u16(b, coff + 2);
    const std::uint16_t optionalSize = u16(b, coff + 16);
    info.optional = coff + 20;
    if (info.optional + optionalSize > b.size() || optionalSize < 96) {
        error = "повреждён заголовок PE";
        return std::nullopt;
    }
    const std::uint16_t magic = u16(b, info.optional);
    if (magic != 0x10b && magic != 0x20b) {
        error = "неизвестный вид заголовка PE";
        return std::nullopt;
    }
    const bool plus = magic == 0x20b;
    if (plus && optionalSize < 112) { // у PE32+ число каталогов — по смещению 108
        error = "повреждён заголовок PE";
        return std::nullopt;
    }
    info.sectionAlignment = u32(b, info.optional + 32);
    info.fileAlignment = u32(b, info.optional + 36);
    // Выравнивания — из файла, по ним программа дополняется нулями: FileAlignment 0xFFFFFE00 раздувал её до
    // 4 и 8 ГБ. По спецификации PE оба — степени двойки, FileAlignment — до 64 КБ (обычно от 512, у
    // крошечных программ меньше), SectionAlignment — не меньше FileAlignment.
    if (!std::has_single_bit(info.fileAlignment) || info.fileAlignment > 0x10000 ||
        !std::has_single_bit(info.sectionAlignment) || info.sectionAlignment < info.fileAlignment) {
        error = "повреждён заголовок PE";
        return std::nullopt;
    }
    info.sizeOfHeaders = u32(b, info.optional + 60);
    info.directoryCount = u32(b, info.optional + (plus ? 108 : 92));
    info.dataDirectories = info.optional + (plus ? 112 : 96);
    if (info.directoryCount <= kSecurityDirectory ||
        info.dataDirectories + 8ull * info.directoryCount > info.optional + optionalSize) {
        error = "повреждён заголовок PE (каталоги данных)";
        return std::nullopt;
    }
    info.sectionTable = info.optional + optionalSize;
    if (info.sectionTable + 40ull * sectionCount > b.size()) {
        error = "повреждена таблица разделов";
        return std::nullopt;
    }
    for (std::uint16_t i = 0; i < sectionCount; ++i) {
        Section s;
        s.header = info.sectionTable + std::size_t{40} * i;
        s.name.assign(reinterpret_cast<const char*>(b.data() + s.header), 8);
        s.name.resize(std::strlen(s.name.c_str()));
        s.virtualSize = u32(b, s.header + 8);
        s.virtualAddress = u32(b, s.header + 12);
        s.rawSize = u32(b, s.header + 16);
        s.rawPointer = u32(b, s.header + 20);
        if (static_cast<std::uint64_t>(s.rawPointer) + s.rawSize > b.size()) {
            error = "раздел " + s.name + " за концом файла";
            return std::nullopt;
        }
        info.sections.push_back(std::move(s));
    }
    return info;
}

// --- дерево ресурсов --------------------------------------------------------------------------------

struct ResName {
    bool isId = true;
    std::uint16_t id = 0;
    std::u16string name;

    friend bool operator<(const ResName& a, const ResName& b) {
        // Сначала имена (по алфавиту), затем номера (по возрастанию) — так их ищет загрузчик.
        if (a.isId != b.isId) {
            return !a.isId;
        }
        return a.isId ? a.id < b.id : a.name < b.name;
    }
};

struct ResData {
    std::vector<std::uint8_t> bytes;
    std::uint32_t codePage = 0;
};

using Languages = std::map<std::uint16_t, ResData>;
using Names = std::map<ResName, Languages>;
using Types = std::map<ResName, Names>;

ResName idName(std::uint16_t id) {
    return ResName{true, id, {}};
}

class TreeReader {
public:
    TreeReader(std::span<const std::uint8_t> b, const Pe& pe, std::size_t root, std::uint32_t size)
        : m_b(b), m_pe(pe), m_root(root), m_size(size) {}

    bool read(Types& types, std::string& error) { return directory(0, 0, types, {}, {}, error); }

private:
    bool inside(std::size_t offset, std::size_t length) const { return offset + length <= m_size; }

    bool entryName(std::uint32_t raw, ResName& name, std::string& error) const {
        if ((raw & 0x80000000u) == 0) {
            name = idName(static_cast<std::uint16_t>(raw & 0xFFFF));
            return true;
        }
        const std::size_t at = raw & 0x7FFFFFFFu;
        if (!inside(at, 2)) {
            error = "ресурсы повреждены (имя)";
            return false;
        }
        const std::uint16_t length = u16(m_b, m_root + at);
        if (!inside(at + 2, std::size_t{2} * length)) {
            error = "ресурсы повреждены (имя)";
            return false;
        }
        name.isId = false;
        name.name.clear();
        for (std::uint16_t i = 0; i < length; ++i) {
            name.name.push_back(static_cast<char16_t>(u16(m_b, m_root + at + 2 + std::size_t{2} * i)));
        }
        return true;
    }

    bool directory(std::size_t at, int level, Types& types, const ResName& type, const ResName& name,
                   std::string& error) {
        if (level > 2 || !inside(at, 16)) {
            error = "ресурсы повреждены (каталог)";
            return false;
        }
        const std::size_t count = static_cast<std::size_t>(u16(m_b, m_root + at + 12)) + u16(m_b, m_root + at + 14);
        if (!inside(at + 16, 8 * count)) {
            error = "ресурсы повреждены (каталог)";
            return false;
        }
        for (std::size_t i = 0; i < count; ++i) {
            const std::size_t entry = m_root + at + 16 + 8 * i;
            ResName key;
            if (!entryName(u32(m_b, entry), key, error)) {
                return false;
            }
            const std::uint32_t target = u32(m_b, entry + 4);
            if ((target & 0x80000000u) != 0) {
                if (!directory(target & 0x7FFFFFFFu, level + 1, types, level == 0 ? key : type, level == 1 ? key : name,
                               error)) {
                    return false;
                }
                continue;
            }
            if (level != 2 || !key.isId || !inside(target, 16)) {
                error = "ресурсы повреждены (данные не на третьем уровне)";
                return false;
            }
            const std::uint32_t rva = u32(m_b, m_root + target);
            const std::uint32_t size = u32(m_b, m_root + target + 4);
            const std::optional<std::size_t> offset = m_pe.offsetOf(rva, size);
            if (!offset) {
                error = "ресурсы повреждены (данные вне файла)";
                return false;
            }
            ResData data;
            data.codePage = u32(m_b, m_root + target + 8);
            data.bytes.assign(m_b.begin() + static_cast<std::ptrdiff_t>(*offset),
                              m_b.begin() + static_cast<std::ptrdiff_t>(*offset + size));
            types[type][name][key.id] = std::move(data);
        }
        return true;
    }

    std::span<const std::uint8_t> m_b;
    const Pe& m_pe;
    std::size_t m_root;
    std::uint32_t m_size;
};

// Раздел ресурсов заново: каталоги (в ширину), имена, описания данных, данные. rva — адрес раздела.
std::vector<std::uint8_t> writeTree(const Types& types, std::uint32_t rva) {
    std::size_t directories = 16 + 8 * types.size();
    std::size_t leaves = 0;
    std::vector<const ResName*> names;
    for (const auto& [type, typeNames] : types) {
        directories += 16 + 8 * typeNames.size();
        if (!type.isId) {
            names.push_back(&type);
        }
        for (const auto& [name, languages] : typeNames) {
            directories += 16 + 8 * languages.size();
            leaves += languages.size();
            if (!name.isId) {
                names.push_back(&name);
            }
        }
    }
    // Имена.
    std::vector<std::uint8_t> strings;
    std::map<const ResName*, std::uint32_t> nameOffset;
    for (const ResName* name : names) {
        nameOffset[name] = static_cast<std::uint32_t>(directories + strings.size());
        put16(strings, static_cast<std::uint32_t>(name->name.size()));
        for (const char16_t c : name->name) {
            put16(strings, c);
        }
    }
    pad(strings, 4);
    const std::size_t dataEntries = directories + strings.size();
    std::size_t dataStart = dataEntries + 16 * leaves;
    dataStart = (dataStart + 7) / 8 * 8;

    std::vector<std::uint8_t> out(dataStart, 0);
    std::copy(strings.begin(), strings.end(), out.begin() + static_cast<std::ptrdiff_t>(directories));

    const auto writeHeader = [&](std::size_t at, const auto& map) {
        std::uint16_t named = 0;
        std::uint16_t ids = 0;
        for (const auto& [key, value] : map) {
            (void)value;
            if constexpr (std::is_same_v<std::decay_t<decltype(key)>, ResName>) {
                if (key.isId) {
                    ++ids;
                } else {
                    ++named;
                }
            } else {
                ++ids;
            }
        }
        set16(out, at + 12, named);
        set16(out, at + 14, ids);
    };
    const auto nameField = [&](const ResName& key) {
        return key.isId ? static_cast<std::uint32_t>(key.id) : (0x80000000u | nameOffset.at(&key));
    };

    std::size_t next = 16 + 8 * types.size(); // следующий свободный каталог
    std::size_t leaf = dataEntries;
    writeHeader(0, types);
    std::size_t typeIndex = 0;
    // Каталоги второго уровня, затем третьего: сначала раздаём места.
    std::vector<std::size_t> typeDirs;
    for (const auto& [type, typeNames] : types) {
        typeDirs.push_back(next);
        next += 16 + 8 * typeNames.size();
    }
    std::vector<std::vector<std::size_t>> nameDirs;
    for (const auto& [type, typeNames] : types) {
        std::vector<std::size_t> dirs;
        for (const auto& [name, languages] : typeNames) {
            dirs.push_back(next);
            next += 16 + 8 * languages.size();
        }
        nameDirs.push_back(std::move(dirs));
    }
    for (const auto& [type, typeNames] : types) {
        const std::size_t entry = 16 + 8 * typeIndex;
        set32(out, entry, nameField(type));
        set32(out, entry + 4, 0x80000000u | static_cast<std::uint32_t>(typeDirs[typeIndex]));
        writeHeader(typeDirs[typeIndex], typeNames);
        std::size_t nameIndex = 0;
        for (const auto& [name, languages] : typeNames) {
            const std::size_t nameEntry = typeDirs[typeIndex] + 16 + 8 * nameIndex;
            const std::size_t dir = nameDirs[typeIndex][nameIndex];
            set32(out, nameEntry, nameField(name));
            set32(out, nameEntry + 4, 0x80000000u | static_cast<std::uint32_t>(dir));
            writeHeader(dir, languages);
            std::size_t languageIndex = 0;
            for (const auto& [language, data] : languages) {
                const std::size_t languageEntry = dir + 16 + 8 * languageIndex;
                set32(out, languageEntry, language);
                set32(out, languageEntry + 4, static_cast<std::uint32_t>(leaf));
                pad(out, 8);
                set32(out, leaf, rva + static_cast<std::uint32_t>(out.size()));
                set32(out, leaf + 4, static_cast<std::uint32_t>(data.bytes.size()));
                set32(out, leaf + 8, data.codePage);
                out.insert(out.end(), data.bytes.begin(), data.bytes.end());
                leaf += 16;
                ++languageIndex;
            }
            ++nameIndex;
        }
        ++typeIndex;
    }
    pad(out, 8);
    return out;
}

// --- сведения о версии ------------------------------------------------------------------------------

std::vector<std::uint8_t> versionNode(std::string_view key, const std::vector<std::uint8_t>& value,
                                      std::uint16_t valueLength, std::uint16_t type,
                                      const std::vector<std::vector<std::uint8_t>>& children) {
    std::vector<std::uint8_t> out;
    put16(out, 0); // длина — ниже
    put16(out, valueLength);
    put16(out, type);
    for (const char16_t c : utf16(key)) {
        put16(out, c);
    }
    put16(out, 0);
    pad(out, 4);
    out.insert(out.end(), value.begin(), value.end());
    for (const std::vector<std::uint8_t>& child : children) {
        pad(out, 4);
        out.insert(out.end(), child.begin(), child.end());
    }
    set16(out, 0, static_cast<std::uint32_t>(out.size()));
    return out;
}

std::vector<std::uint8_t> versionString(std::string_view key, std::string_view text) {
    std::vector<std::uint8_t> value;
    const std::u16string wide = utf16(text);
    for (const char16_t c : wide) {
        put16(value, c);
    }
    put16(value, 0);
    return versionNode(key, value, static_cast<std::uint16_t>(wide.size() + 1), 1, {});
}

std::vector<std::uint8_t> makeVersionInfo(const VersionInfo& info) {
    const std::optional<data::Version> version = data::parseVersion(info.version);
    const data::Version v = version.value_or(data::Version{1, 0, 0});
    const auto ms = static_cast<std::uint32_t>((v.major << 16) | (v.minor & 0xFFFF));
    const auto ls = static_cast<std::uint32_t>(v.patch << 16);
    std::vector<std::uint8_t> fixed;
    put32(fixed, 0xFEEF04BDu); // подпись
    put32(fixed, 0x00010000u); // версия структуры
    put32(fixed, ms); // FileVersion
    put32(fixed, ls);
    put32(fixed, ms); // ProductVersion
    put32(fixed, ls);
    put32(fixed, 0x3F); // маска флагов
    put32(fixed, 0); // флаги
    put32(fixed, 0x00040004u); // VOS_NT_WINDOWS32
    put32(fixed, 1); // VFT_APP
    put32(fixed, 0);
    put32(fixed, 0); // дата
    put32(fixed, 0);

    const std::string numbers = std::to_string(v.major) + "." + std::to_string(v.minor) + "." + std::to_string(v.patch);
    std::vector<std::vector<std::uint8_t>> strings;
    if (!info.author.empty()) {
        strings.push_back(versionString("CompanyName", info.author));
    }
    strings.push_back(versionString("FileDescription", info.title));
    strings.push_back(versionString("FileVersion", numbers + ".0"));
    strings.push_back(versionString("InternalName", info.internalName));
    if (!info.author.empty()) {
        strings.push_back(versionString("LegalCopyright", "© " + info.author));
    }
    strings.push_back(versionString("OriginalFilename", info.fileName));
    strings.push_back(versionString("ProductName", info.title));
    strings.push_back(versionString("ProductVersion", numbers));
    // Язык нейтральный (0000), кодировка Unicode (04B0 = 1200).
    const std::vector<std::uint8_t> table = versionNode("000004b0", {}, 0, 1, strings);
    const std::vector<std::uint8_t> stringInfo = versionNode("StringFileInfo", {}, 0, 1, {table});
    std::vector<std::uint8_t> translation;
    put16(translation, 0x0000);
    put16(translation, 1200);
    const std::vector<std::uint8_t> var = versionNode("Translation", translation, 4, 0, {});
    const std::vector<std::uint8_t> varInfo = versionNode("VarFileInfo", {}, 0, 1, {var});
    return versionNode("VS_VERSION_INFO", fixed, static_cast<std::uint16_t>(fixed.size()), 0, {stringInfo, varInfo});
}

// Строки StringFileInfo (первая таблица).
std::map<std::string, std::string> readVersionStrings(std::span<const std::uint8_t> b) {
    std::map<std::string, std::string> result;
    struct Node {
        std::size_t start;
        std::size_t length;
        std::uint16_t valueLength;
        std::uint16_t type;
        std::u16string key;
        std::size_t value; // смещение значения
        std::size_t children;
    };
    const auto node = [&](std::size_t at) -> std::optional<Node> {
        if (at + 6 > b.size()) {
            return std::nullopt;
        }
        Node n{at, u16(b, at), u16(b, at + 2), u16(b, at + 4), {}, 0, 0};
        if (n.length < 6 || at + n.length > b.size()) {
            return std::nullopt;
        }
        std::size_t p = at + 6;
        while (p + 2 <= at + n.length && u16(b, p) != 0) {
            n.key.push_back(static_cast<char16_t>(u16(b, p)));
            p += 2;
        }
        p += 2;
        p = at + (p - at + 3) / 4 * 4;
        n.value = p;
        const std::size_t valueBytes = n.type == 1 ? n.valueLength * 2u : n.valueLength;
        n.children = at + (p + valueBytes - at + 3) / 4 * 4;
        return n;
    };
    const auto childrenOf = [&](const Node& parent) {
        std::vector<Node> list;
        std::size_t p = parent.children;
        while (p < parent.start + parent.length) {
            const std::optional<Node> child = node(p);
            if (!child) {
                break;
            }
            list.push_back(*child);
            p = p + (child->length + 3) / 4 * 4;
        }
        return list;
    };
    const std::optional<Node> root = node(0);
    if (!root) {
        return result;
    }
    for (const Node& info : childrenOf(*root)) {
        if (info.key != u"StringFileInfo") {
            continue;
        }
        for (const Node& table : childrenOf(info)) {
            for (const Node& string : childrenOf(table)) {
                // Длина значения — из файла: значение читается только внутри своей записи (до нуля в конце).
                std::u16string text;
                for (std::size_t i = 0; i + 1 < string.valueLength; ++i) {
                    const std::size_t at = string.value + 2 * i;
                    if (at + 2 > string.start + string.length || u16(b, at) == 0) {
                        break;
                    }
                    text.push_back(static_cast<char16_t>(u16(b, at)));
                }
                result[utf8(string.key)] = utf8(text);
            }
            break;
        }
    }
    return result;
}

std::optional<Types> readTypes(std::span<const std::uint8_t> exe, const Pe& pe, std::string& error) {
    Types types;
    const std::uint32_t rva = u32(exe, pe.directory(kResourceDirectory));
    const std::uint32_t size = u32(exe, pe.directory(kResourceDirectory) + 4);
    if (rva == 0 || size == 0) {
        return types; // ресурсов нет
    }
    const std::optional<std::size_t> root = pe.offsetOf(rva, size);
    if (!root) {
        error = "раздел ресурсов вне файла";
        return std::nullopt;
    }
    if (!TreeReader(exe, pe, *root, size).read(types, error)) {
        return std::nullopt;
    }
    return types;
}

std::uint32_t peChecksum(const std::vector<std::uint8_t>& b, std::size_t checksumOffset) {
    std::uint64_t sum = 0;
    for (std::size_t i = 0; i < b.size(); i += 2) {
        if (i == checksumOffset || i == checksumOffset + 2) {
            continue;
        }
        const std::uint32_t word = i + 1 < b.size() ? static_cast<std::uint32_t>(b[i] | (b[i + 1] << 8)) : b[i];
        sum += word;
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    sum = (sum & 0xFFFF) + (sum >> 16);
    return static_cast<std::uint32_t>(sum + b.size());
}

} // namespace

std::optional<std::vector<std::uint8_t>> patchExeResources(std::span<const std::uint8_t> exe,
                                                           const ExeResourcesPatch& patch, std::string& error) {
    const std::optional<Pe> pe = parsePe(exe, error);
    if (!pe) {
        return std::nullopt;
    }
    std::optional<Types> parsed = readTypes(exe, *pe, error);
    if (!parsed) {
        return std::nullopt;
    }
    Types& types = *parsed;

    // Язык новых ресурсов — как у прежнего значка (или версии), иначе английский (США).
    std::uint16_t language = kDefaultLanguage;
    for (const std::uint16_t type : {kRtGroupIcon, kRtVersion}) {
        if (const auto it = types.find(idName(type));
            it != types.end() && !it->second.empty() && !it->second.begin()->second.empty()) {
            language = it->second.begin()->second.begin()->first;
            break;
        }
    }

    if (!patch.ico.empty()) {
        const std::span<const std::uint8_t> ico(patch.ico);
        if (ico.size() < 6 || u16(ico, 0) != 0 || u16(ico, 2) != 1) {
            error = "значок — не файл .ico";
            return std::nullopt;
        }
        const std::uint16_t count = u16(ico, 4);
        if (ico.size() < 6u + 16u * count) {
            error = "значок .ico повреждён";
            return std::nullopt;
        }
        // Прежняя первая группа значков (её показывает Проводник) и её картинки — убираем.
        ResName groupName = idName(1);
        Names& groups = types[idName(kRtGroupIcon)];
        if (!groups.empty()) {
            groupName = groups.begin()->first;
            for (const auto& [lang, data] : groups.begin()->second) {
                const std::span<const std::uint8_t> group(data.bytes);
                if (group.size() < 6) {
                    continue;
                }
                const std::uint16_t entries = u16(group, 4);
                for (std::uint16_t i = 0; i < entries && 6u + 14u * (i + 1u) <= group.size(); ++i) {
                    types[idName(kRtIcon)].erase(idName(u16(group, 6u + 14u * i + 12u)));
                }
            }
            groups.erase(groups.begin());
        }
        Names& icons = types[idName(kRtIcon)];
        std::vector<std::uint8_t> group;
        put16(group, 0);
        put16(group, 1);
        put16(group, count);
        std::uint16_t nextId = 1;
        for (std::uint16_t i = 0; i < count; ++i) {
            const std::size_t entry = 6u + 16u * i;
            const std::uint32_t size = u32(ico, entry + 8);
            const std::uint32_t offset = u32(ico, entry + 12);
            if (static_cast<std::uint64_t>(offset) + size > ico.size()) {
                error = "значок .ico повреждён";
                return std::nullopt;
            }
            while (icons.contains(idName(nextId))) {
                ++nextId;
            }
            icons[idName(nextId)][language] =
                ResData{std::vector<std::uint8_t>(ico.begin() + offset, ico.begin() + offset + size), 0};
            group.insert(group.end(), ico.begin() + static_cast<std::ptrdiff_t>(entry),
                         ico.begin() + static_cast<std::ptrdiff_t>(entry + 12));
            put16(group, nextId);
            ++nextId;
        }
        types[idName(kRtGroupIcon)][groupName][language] = ResData{std::move(group), 0};
    }
    if (patch.version) {
        types.erase(idName(kRtVersion));
        types[idName(kRtVersion)][idName(1)][language] = ResData{makeVersionInfo(*patch.version), 0};
    }
    std::erase_if(types, [](const auto& item) { return item.second.empty(); });

    // Новая программа: без подписи, новый раздел ресурсов в конце.
    std::vector<std::uint8_t> out(exe.begin(), exe.end());
    const std::size_t newHeader = pe->sectionTable + 40 * pe->sections.size();
    const std::uint32_t certificateOffset = u32(exe, pe->directory(kSecurityDirectory));
    const std::uint32_t certificateSize = u32(exe, pe->directory(kSecurityDirectory) + 4);
    if (certificateOffset != 0 && certificateSize != 0) {
        // Смещение подписи — из файла: отрезается только подпись в конце файла за заголовками (с местом для
        // нового раздела) и данными разделов. Раньше подпись «со смещения 1» обрезала программу до байта, и
        // заголовки ниже правились за концом данных.
        std::uint64_t dataEnd = newHeader + 40;
        for (const Section& s : pe->sections) {
            dataEnd = std::max<std::uint64_t>(dataEnd, static_cast<std::uint64_t>(s.rawPointer) + s.rawSize);
        }
        if (certificateOffset >= dataEnd &&
            static_cast<std::uint64_t>(certificateOffset) + certificateSize == out.size()) {
            out.resize(certificateOffset);
        }
        set32(out, pe->directory(kSecurityDirectory), 0);
        set32(out, pe->directory(kSecurityDirectory) + 4, 0);
    }
    std::uint32_t firstRaw = pe->sizeOfHeaders;
    std::uint64_t imageEnd = 0;
    for (const Section& s : pe->sections) {
        if (s.rawSize != 0) {
            firstRaw = std::min(firstRaw, s.rawPointer);
        }
        imageEnd = std::max<std::uint64_t>(imageEnd, static_cast<std::uint64_t>(s.virtualAddress) +
                                                         std::max(s.virtualSize, s.rawSize));
    }
    if (newHeader + 40 > firstRaw || newHeader + 40 > out.size()) {
        error = "в заголовке программы нет места для нового раздела ресурсов";
        return std::nullopt;
    }
    // Адреса образа — 32-битные: адрес нового раздела и конец образа (SizeOfImage) за 4 ГБ заворачивались
    // в 0, и ресурсы ложились на начало образа. Конец образа — не меньше адреса раздела, его проверки
    // хватает и для адреса (дерево с завёрнутым адресом тогда не используется).
    const std::uint64_t rva = alignUp(imageEnd, pe->sectionAlignment);
    const std::vector<std::uint8_t> resources = writeTree(types, static_cast<std::uint32_t>(rva));
    const std::uint64_t imageSize = alignUp(rva + resources.size(), pe->sectionAlignment);
    if (imageSize > kMaxAddress) {
        error = "образ программы — у предела 4 ГБ: нет адресов для нового раздела ресурсов";
        return std::nullopt;
    }
    const auto rawPointer = static_cast<std::uint32_t>(alignUp(out.size(), pe->fileAlignment));
    const auto rawSize = static_cast<std::uint32_t>(alignUp(resources.size(), pe->fileAlignment));
    out.resize(rawPointer, 0);
    out.insert(out.end(), resources.begin(), resources.end());
    out.resize(static_cast<std::size_t>(rawPointer) + rawSize, 0);

    // Прежний раздел ресурсов — переименовать (он больше не используется).
    for (const Section& s : pe->sections) {
        if (s.name == ".rsrc") {
            const char renamed[8] = {'.', 'r', 's', 'r', 'c', 'o', 'l', 'd'};
            std::copy(std::begin(renamed), std::end(renamed), out.begin() + static_cast<std::ptrdiff_t>(s.header));
        }
    }
    std::fill(out.begin() + static_cast<std::ptrdiff_t>(newHeader),
              out.begin() + static_cast<std::ptrdiff_t>(newHeader + 40), 0);
    const char name[8] = {'.', 'r', 's', 'r', 'c', 0, 0, 0};
    std::copy(std::begin(name), std::end(name), out.begin() + static_cast<std::ptrdiff_t>(newHeader));
    set32(out, newHeader + 8, static_cast<std::uint32_t>(resources.size()));
    set32(out, newHeader + 12, static_cast<std::uint32_t>(rva));
    set32(out, newHeader + 16, rawSize);
    set32(out, newHeader + 20, rawPointer);
    set32(out, newHeader + 36, 0x40000040u); // инициализированные данные, чтение
    set16(out, pe->numberOfSections, static_cast<std::uint32_t>(pe->sections.size() + 1));
    set32(out, pe->sizeOfImageOffset(), static_cast<std::uint32_t>(imageSize));
    set32(out, pe->optional + 8, u32(out, pe->optional + 8) + rawSize); // SizeOfInitializedData
    set32(out, pe->directory(kResourceDirectory), static_cast<std::uint32_t>(rva));
    set32(out, pe->directory(kResourceDirectory) + 4, static_cast<std::uint32_t>(resources.size()));
    set32(out, pe->checksumOffset(), 0);
    set32(out, pe->checksumOffset(), peChecksum(out, pe->checksumOffset()));
    return out;
}

std::optional<ExeResourcesInfo> readExeResources(std::span<const std::uint8_t> exe, std::string& error) {
    const std::optional<Pe> pe = parsePe(exe, error);
    if (!pe) {
        return std::nullopt;
    }
    const std::optional<Types> types = readTypes(exe, *pe, error);
    if (!types) {
        return std::nullopt;
    }
    ExeResourcesInfo info;
    if (const auto groups = types->find(idName(kRtGroupIcon)); groups != types->end()) {
        info.iconGroups = static_cast<int>(groups->second.size());
        if (!groups->second.empty() && !groups->second.begin()->second.empty()) {
            const std::span<const std::uint8_t> group(groups->second.begin()->second.begin()->second.bytes);
            const std::uint16_t count = group.size() >= 6 ? u16(group, 4) : 0;
            const auto icons = types->find(idName(kRtIcon));
            for (std::uint16_t i = 0; i < count && 6u + 14u * (i + 1u) <= group.size(); ++i) {
                const std::uint16_t id = u16(group, 6u + 14u * i + 12u);
                if (icons == types->end() || !icons->second.contains(idName(id))) {
                    error = "в группе значков ссылка на картинку " + std::to_string(id) + ", которой нет";
                    return std::nullopt;
                }
                info.iconSizes.push_back(group[6u + 14u * i] == 0 ? 256 : group[6u + 14u * i]);
            }
        }
    }
    if (const auto version = types->find(idName(kRtVersion));
        version != types->end() && !version->second.empty() && !version->second.begin()->second.empty()) {
        const std::map<std::string, std::string> strings =
            readVersionStrings(version->second.begin()->second.begin()->second.bytes);
        const auto get = [&](const char* key) {
            const auto it = strings.find(key);
            return it == strings.end() ? std::string() : it->second;
        };
        info.fileDescription = get("FileDescription");
        info.fileVersion = get("FileVersion");
        info.companyName = get("CompanyName");
    }
    info.manifest = types->contains(idName(kRtManifest));
    return info;
}

} // namespace rccfrg::build
