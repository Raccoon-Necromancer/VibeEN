#pragma once

// JDK и Android SDK Build-Tools для подписи APK (решение 5 плана M6d): где они, какой версии и что
// поставить, если их нет; запуск apksigner и keytool.

#include <string>
#include <utility>
#include <vector>

namespace rccfrg::build {

inline constexpr int kMinJavaVersion = 17;

struct AndroidTools {
    std::string java;         // путь к java(.exe); пусто — подходящей нет
    int javaVersion = 0;      // старшее число версии (17, 21…)
    std::string keytool;      // рядом с java
    std::string sdk;          // папка Android SDK
    std::string buildTools;   // версия Build-Tools ("35.0.0")
    std::string apksignerJar; // build-tools/<версия>/lib/apksigner.jar
    std::vector<std::string> notes; // что не так и что поставить (пусто — всё есть)

    [[nodiscard]] bool ready() const { return !java.empty() && !apksignerJar.empty(); }
};

// jdk и sdk — подсказки (папка JDK или путь к java; папка SDK); пусто — искать самим: JAVA_HOME, JBR из
// Android Studio, PATH; ANDROID_HOME, ANDROID_SDK_ROOT, стандартные папки.
[[nodiscard]] AndroidTools findAndroidTools(const std::string& jdk = {}, const std::string& sdk = {});

struct ProcessResult {
    bool started = false;
    int exitCode = -1;
    std::string output; // stdout и stderr вместе
};

// Запустить программу и дождаться её; env — переменные окружения в добавок к своим (пароли ключа —
// так, а не в командной строке).
[[nodiscard]] ProcessResult runProcess(const std::vector<std::string>& args,
                                       const std::vector<std::pair<std::string, std::string>>& env = {});

// Отладочный ключ подписи: папка данных редактора/debug.keystore (пароль "android", псевдоним
// "androiddebugkey"); нет — создаётся keytool. Пусто — не удалось (причина — в error).
[[nodiscard]] std::string debugKeystore(const AndroidTools& tools, std::string& error);

inline constexpr const char* kDebugKeyAlias = "androiddebugkey";
inline constexpr const char* kDebugKeyPassword = "android";

// Новый ключ подписи (keystore PKCS12, RSA 2048, 30 лет); пароль ключа — тот же, что у хранилища. Пароль
// передаётся keytool переменной окружения, а не в командной строке (её видят другие программы).
bool createKeystore(const AndroidTools& tools, const std::string& path, const std::string& alias,
                    const std::string& distinguishedName, const std::string& password, std::string& error);

} // namespace rccfrg::build
