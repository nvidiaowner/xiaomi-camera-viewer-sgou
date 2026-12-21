#pragma once

#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace xv::i18n {

struct LanguageOption {
    std::string code;               // "auto", "en", "zh-CN", ...
    std::string displayName;        // Human-readable name shown in the language selector
    std::filesystem::path filePath; // Empty for "auto" and built-in "en"
};

// Scans the application directory and optional user directory for flat
// `i18n-*.json` language packs. Flat filenames stay compatible with the
// flat release archive and standalone updater layout.
void initialize(const std::filesystem::path& appDirectory,
                const std::filesystem::path& userDirectory = {});

// Returns all available language choices, starting with "auto" and built-in "en".
[[nodiscard]] std::vector<LanguageOption> availableLanguages();

// Activates a language ("auto", "en", or any discovered language pack code).
// Thread-safe: switches an immutable catalog atomically while keeping previously
// loaded string storage alive for the lifetime of the process.
bool setLanguage(std::string_view code);

// Configured preference ("auto", "en", "zh-CN", ...).
[[nodiscard]] std::string configuredLanguage();

// Resolved active language code ("en", "zh-CN", ...).
[[nodiscard]] std::string activeLanguage();

// Translates a canonical English string using the active language pack.
// Returns `text` unchanged when English is active or no translation exists.
// Safe to call concurrently from the UI thread and background worker threads.
[[nodiscard]] const char* tr(const char* text);
[[nodiscard]] std::string trString(std::string_view text);

// Formats a translated std::format template safely. Falls back to the original
// English template if a custom language pack contains an invalid format string.
template <typename... Args>
[[nodiscard]] std::string trFmt(const char* englishFormat, Args&&... args) {
    const char* localized = tr(englishFormat);
    try {
        return std::vformat(localized, std::make_format_args(args...));
    } catch (const std::format_error&) {
        return std::vformat(englishFormat, std::make_format_args(args...));
    }
}

// Formats a translated ImGui window/popup label with a stable ID suffix
// (`<translated>###<stableId>`) so ImGui state survives runtime language switches.
[[nodiscard]] std::string trId(const char* englishTitle, const char* stableId);

// Detects the user's Windows UI language (e.g. "zh-CN" on Chinese Windows,
// otherwise "en").
[[nodiscard]] std::string detectSystemLanguage();

// Loads and activates a language pack JSON file directly.
bool loadLanguageFile(const std::filesystem::path& path, std::string& error);

} // namespace xv::i18n
