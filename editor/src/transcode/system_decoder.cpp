// Системный декодер звука (M15e, решение 12 плана M15): AAC и всё, чего не знает декодер движка. Windows — Media
// Foundation (на изданиях N и KN его нет без пакета Media Feature Pack: библиотеки грузятся во время работы, редактор
// запускается и без них), затем ffmpeg из PATH; Linux — ffmpeg из PATH. ffmpeg пишет звук во временный WAV (float,
// не больше двух каналов — сводит сам), его читает декодер движка.

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/message.hpp>
#include <rccfrg/transcode/transcode.hpp>

#include <SDL3/SDL.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <random>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// Порядок важен: mfidl.h и mfreadwrite.h опираются на mfapi.h.
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#endif

namespace rccfrg::transcode {

namespace {

struct ProcessResult {
    bool started = false;
    int exitCode = -1;
    std::string output; // stdout и stderr вместе
};

ProcessResult runProcess(const std::vector<std::string>& args) {
    ProcessResult result;
    std::vector<const char*> argv;
    argv.reserve(args.size() + 1);
    for (const std::string& arg : args) {
        argv.push_back(arg.c_str());
    }
    argv.push_back(nullptr);
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, static_cast<void*>(argv.data()));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    SDL_Process* process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (process == nullptr) {
        result.output = SDL_GetError();
        return result;
    }
    result.started = true;
    std::size_t size = 0;
    int exitCode = -1;
    if (void* data = SDL_ReadProcess(process, &size, &exitCode)) {
        result.output.assign(static_cast<const char*>(data), size);
        SDL_free(data);
    }
    result.exitCode = exitCode;
    SDL_DestroyProcess(process);
    return result;
}

// Последняя непустая строка вывода (у ffmpeg с -loglevel error — суть ошибки).
std::string lastLine(const std::string& output) {
    std::size_t end = output.find_last_not_of("\r\n \t");
    if (end == std::string::npos) {
        return {};
    }
    const std::size_t start = output.find_last_of('\n', end);
    return output.substr(start == std::string::npos ? 0 : start + 1,
                         end + 1 - (start == std::string::npos ? 0 : start + 1));
}

std::string temporaryWav() {
    std::random_device random;
    const std::uint64_t id = (std::uint64_t{random()} << 32) ^ random() ^ SDL_GetTicksNS();
    char name[48];
    std::snprintf(name, sizeof name, "rccfrg-decode-%016llx.wav", static_cast<unsigned long long>(id));
    std::error_code ec;
    return core::utf8Path(std::filesystem::temp_directory_path(ec) / name);
}

SystemDecodeResult decodeWithFfmpeg(const std::string& path, const std::string& program) {
    SystemDecodeResult result;
    result.decoder = "ffmpeg";
    const std::string output = temporaryWav();
    // Путь проекта бывает виртуальным (project://…, M12b): ffmpeg нужен путь на диске.
    const std::string input = core::utf8Path(core::fsPath(path));
    // Только первая дорожка звука; float, моно или стерео (5.1 ffmpeg сводит в стерео сам); метаданные не нужны.
    const ProcessResult run =
        runProcess({program,     "-nostdin",  "-hide_banner",
                    "-loglevel", "error",     "-y",
                    "-i",        input,       "-map",
                    "0:a:0",     "-vn",       "-map_metadata",
                    "-1",        "-af",       "aformat=sample_fmts=flt:channel_layouts=mono|stereo",
                    "-c:a",      "pcm_f32le", "-f",
                    "wav",       output});
    if (!run.started) {
        result.noDecoder = true;
        result.error = run.output;
        return result;
    }
    const std::optional<std::vector<std::uint8_t>> bytes = run.exitCode == 0 ? core::readFile(output) : std::nullopt;
    std::error_code ec;
    std::filesystem::remove(core::fsPath(output), ec);
    if (run.exitCode != 0 || !bytes) {
        const std::string line = lastLine(run.output);
        result.error = core::msg("transcode.ffmpegFailed", "ffmpeg не декодировал файл (код {0}): {1}", run.exitCode,
                                 line.empty() ? std::string("—") : line);
        return result;
    }
    result.sound = audio::decodeSound(*bytes);
    if (!result.sound || result.sound->info.frames == 0) {
        result.sound.reset();
        result.error = core::msg("transcode.ffmpegEmpty", "ffmpeg не нашёл в файле звука");
    }
    return result;
}

#ifdef _WIN32

// Media Foundation — загрузкой библиотек во время работы: на изданиях Windows N без Media Feature Pack их нет, и
// ссылка при сборке не дала бы запустить редактор.
using MFStartupFn = HRESULT(WINAPI*)(ULONG, DWORD);
using MFShutdownFn = HRESULT(WINAPI*)();
using MFCreateMediaTypeFn = HRESULT(WINAPI*)(IMFMediaType**);
using MFCreateSourceReaderFromURLFn = HRESULT(WINAPI*)(LPCWSTR, IMFAttributes*, IMFSourceReader**);

template <typename T> class Com {
public:
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() { reset(); }
    T** put() {
        reset();
        return &m_ptr;
    }
    T* get() const { return m_ptr; }
    T* operator->() const { return m_ptr; }
    explicit operator bool() const { return m_ptr != nullptr; }
    void reset() {
        if (m_ptr != nullptr) {
            m_ptr->Release();
            m_ptr = nullptr;
        }
    }

private:
    T* m_ptr = nullptr;
};

std::string hresult(HRESULT hr) {
    char text[16];
    std::snprintf(text, sizeof text, "0x%08lX", static_cast<unsigned long>(hr));
    return text;
}

SystemDecodeResult decodeWithMediaFoundation(const std::string& path) {
    SystemDecodeResult result;
    result.decoder = "Media Foundation";
    SDL_SharedObject* plat = SDL_LoadObject("mfplat.dll");
    SDL_SharedObject* readwrite = plat != nullptr ? SDL_LoadObject("mfreadwrite.dll") : nullptr;
    const auto release = [&] {
        if (readwrite != nullptr) {
            SDL_UnloadObject(readwrite);
        }
        if (plat != nullptr) {
            SDL_UnloadObject(plat);
        }
    };
    // Функция библиотеки (SDL_FunctionPointer — общий тип указателя на функцию) — в свой тип.
    const auto load = [](SDL_SharedObject* library, const char* name) {
        return library != nullptr ? SDL_LoadFunction(library, name) : nullptr;
    };
    const auto startup = reinterpret_cast<MFStartupFn>(load(plat, "MFStartup"));
    const auto shutdown = reinterpret_cast<MFShutdownFn>(load(plat, "MFShutdown"));
    const auto createType = reinterpret_cast<MFCreateMediaTypeFn>(load(plat, "MFCreateMediaType"));
    const auto createReader =
        reinterpret_cast<MFCreateSourceReaderFromURLFn>(load(readwrite, "MFCreateSourceReaderFromURL"));
    if (startup == nullptr || shutdown == nullptr || createType == nullptr || createReader == nullptr) {
        release();
        result.noDecoder = true;
        return result;
    }
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(startup(MF_VERSION, MFSTARTUP_LITE))) {
        if (SUCCEEDED(com)) {
            CoUninitialize();
        }
        release();
        result.noDecoder = true;
        return result;
    }
    const auto fail = [&](const std::string& what, HRESULT hr) {
        result.error = core::msg("transcode.mfFailed", "Media Foundation: {0} ({1})", what, hresult(hr));
    };
    {
        constexpr auto kStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
        Com<IMFSourceReader> reader;
        const std::wstring wide = core::fsPath(path).wstring();
        HRESULT hr = createReader(wide.c_str(), nullptr, reader.put());
        Com<IMFMediaType> want;
        bool pcmFloat = true;
        if (FAILED(hr)) {
            fail(core::msg("transcode.mfOpen", "файл не открылся"), hr);
        } else {
            reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
            reader->SetStreamSelection(kStream, TRUE);
            hr = createType(want.put());
        }
        if (SUCCEEDED(hr) && result.error.empty()) {
            want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
            hr = reader->SetCurrentMediaType(kStream, nullptr, want.get());
            if (FAILED(hr)) { // декодер не отдаёт float — PCM 16 бит
                pcmFloat = false;
                want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
                want->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
                hr = reader->SetCurrentMediaType(kStream, nullptr, want.get());
            }
            if (FAILED(hr)) {
                fail(core::msg("transcode.mfNoCodec", "нет декодера звука этого файла"), hr);
            }
        }
        Com<IMFMediaType> actual;
        UINT32 channels = 0;
        UINT32 rate = 0;
        if (result.error.empty()) {
            hr = reader->GetCurrentMediaType(kStream, actual.put());
            if (SUCCEEDED(hr)) {
                actual->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
                actual->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
            }
            if (FAILED(hr) || channels == 0 || rate == 0) {
                fail(core::msg("transcode.mfFormat", "неизвестен формат звука"), hr);
            }
        }
        audio::DecodedSound sound;
        sound.info.channels = static_cast<int>(channels);
        sound.info.sampleRate = static_cast<int>(rate);
        while (result.error.empty()) {
            DWORD flags = 0;
            Com<IMFSample> sample;
            hr = reader->ReadSample(kStream, 0, nullptr, &flags, nullptr, sample.put());
            if (FAILED(hr)) {
                fail(core::msg("transcode.mfRead", "ошибка чтения"), hr);
                break;
            }
            if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) {
                break;
            }
            if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) != 0) {
                fail(core::msg("transcode.mfFormatChanged", "формат звука сменился посреди файла"), hr);
                break;
            }
            if (!sample) {
                continue;
            }
            Com<IMFMediaBuffer> buffer;
            BYTE* data = nullptr;
            DWORD size = 0;
            if (FAILED(sample->ConvertToContiguousBuffer(buffer.put())) ||
                FAILED(buffer->Lock(&data, nullptr, &size))) {
                fail(core::msg("transcode.mfRead", "ошибка чтения"), hr);
                break;
            }
            if (pcmFloat) {
                const std::size_t count = size / sizeof(float);
                const std::size_t at = sound.samples.size();
                sound.samples.resize(at + count);
                std::memcpy(sound.samples.data() + at, data, count * sizeof(float));
            } else {
                const std::size_t count = size / sizeof(std::int16_t);
                for (std::size_t i = 0; i < count; ++i) {
                    std::int16_t value = 0;
                    std::memcpy(&value, data + i * sizeof value, sizeof value);
                    sound.samples.push_back(static_cast<float>(value) / 32768.0f);
                }
            }
            buffer->Unlock();
        }
        if (result.error.empty()) {
            sound.info.frames = sound.samples.size() / channels;
            if (sound.info.frames == 0) {
                result.error = core::msg("transcode.mfEmpty", "Media Foundation не нашёл в файле звука");
            } else {
                downmixToStereo(sound);
                result.sound = std::move(sound);
            }
        }
    }
    shutdown();
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    release();
    return result;
}

#endif

} // namespace

SystemDecodeResult decodeWithSystem(const std::string& path, const SystemDecoderOptions& options) {
#ifdef _WIN32
    SystemDecodeResult foundation;
    if (options.mediaFoundation) {
        foundation = decodeWithMediaFoundation(path);
        if (foundation.sound) {
            return foundation;
        }
    }
#endif
    SystemDecodeResult result = decodeWithFfmpeg(path, options.ffmpeg);
    if (result.sound || !result.noDecoder) {
        return result;
    }
#ifdef _WIN32
    if (options.mediaFoundation && !foundation.noDecoder) {
        return foundation; // Media Foundation есть, но файл не прочитал: его ошибка понятнее «нет ffmpeg»
    }
    RCCFRG_LOG_WARN("transcode", "Нет Media Foundation и ffmpeg (%s)", result.error.c_str());
    result.error = core::msg("transcode.noDecoderWindows",
                             "нет декодера AAC: в этой Windows нет Media Foundation (издания N и KN — поставьте «Пакет "
                             "дополнительных компонентов мультимедиа», Media Feature Pack, из «Параметры → "
                             "Приложения → Дополнительные компоненты») и нет ffmpeg в PATH");
#else
    RCCFRG_LOG_WARN("transcode", "ffmpeg не запустился: %s", result.error.c_str());
    result.error = core::msg("transcode.noDecoderLinux",
                             "нет декодера AAC: поставьте ffmpeg (Ubuntu и Debian — sudo apt install ffmpeg, Fedora — "
                             "sudo dnf install ffmpeg-free, Arch — sudo pacman -S ffmpeg) и добавьте файл снова");
#endif
    return result;
}

} // namespace rccfrg::transcode
