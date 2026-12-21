#include "app/I18n.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <unordered_map>

#include <nlohmann/json.hpp>

#include "app/Log.h"

namespace xv::i18n {
namespace {

using Json = nlohmann::json;

struct TransparentStringHash {
    using is_transparent = void;

    size_t operator()(std::string_view value) const noexcept {
        return std::hash<std::string_view>{}(value);
    }
    size_t operator()(const std::string& value) const noexcept {
        return std::hash<std::string_view>{}(value);
    }
    size_t operator()(const char* value) const noexcept {
        return std::hash<std::string_view>{}(value);
    }
};

struct TransparentStringEqual {
    using is_transparent = void;

    bool operator()(std::string_view left, std::string_view right) const noexcept {
        return left == right;
    }
};

struct Catalog {
    std::string code;
    std::string displayName;
    std::unordered_map<std::string, std::string, TransparentStringHash, TransparentStringEqual>
        strings;
};

struct State {
    std::mutex mutex;
    std::filesystem::path appDirectory;
    std::filesystem::path userDirectory;
    std::vector<LanguageOption> discoveredPacks;
    // Append-only storage: once inserted, a Catalog and its std::string buffers
    // remain valid for the process lifetime so const char* returned by tr()
    // never dangles across runtime language switches.
    std::deque<std::unique_ptr<Catalog>> loadedCatalogs;
    std::string configured = "auto";
    std::string active = "en";
    std::atomic<const Catalog*> current{nullptr};
};

State& state() {
    static State instance;
    return instance;
}

bool equalsIgnoreCase(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (size_t i = 0; i < left.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(left[i])) !=
            std::tolower(static_cast<unsigned char>(right[i]))) {
            return false;
        }
    }
    return true;
}

std::string utf8FromPath(const std::filesystem::path& path) {
    const std::u8string encoded = path.u8string();
    return std::string(reinterpret_cast<const char*>(encoded.data()), encoded.size());
}

bool parsePackMeta(const std::filesystem::path& path, std::string& code, std::string& displayName) {
    const std::string stem = utf8FromPath(path.stem());
    constexpr std::string_view kPrefix = "i18n-";
    if (!stem.starts_with(kPrefix) || stem.size() <= kPrefix.size()) {
        return false;
    }

    code = stem.substr(kPrefix.size());
    displayName = code;

    std::ifstream input(path, std::ios::binary);
    if (!input.is_open()) {
        return false;
    }

    const Json root = Json::parse(input, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        return false;
    }

    if (const auto meta = root.find("_meta"); meta != root.end() && meta->is_object()) {
        if (const auto metaCode = meta->find("code");
            metaCode != meta->end() && metaCode->is_string() && !metaCode->get<std::string>().empty()) {
            code = metaCode->get<std::string>();
        }
        if (const auto metaName = meta->find("name");
            metaName != meta->end() && metaName->is_string() && !metaName->get<std::string>().empty()) {
            displayName = metaName->get<std::string>();
        }
    }

    return !code.empty();
}

std::unique_ptr<Catalog> parseCatalogFile(const std::filesystem::path& path, std::string& error) {
    std::ifstream input(path, std::ios::binary);
    if (!input.is_open()) {
        error = "could not open language pack: " + utf8FromPath(path);
        return nullptr;
    }

    const Json root = Json::parse(input, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        error = "language pack is not valid JSON: " + utf8FromPath(path);
        return nullptr;
    }

    auto catalog = std::make_unique<Catalog>();
    std::string fallbackCode;
    std::string fallbackName;
    if (parsePackMeta(path, fallbackCode, fallbackName)) {
        catalog->code = fallbackCode;
        catalog->displayName = fallbackName;
    }

    const Json* table = &root;
    if (const auto stringsIt = root.find("strings");
        stringsIt != root.end() && stringsIt->is_object()) {
        table = &(*stringsIt);
    }

    for (auto it = table->begin(); it != table->end(); ++it) {
        if (it.key() == "_meta" || !it.value().is_string()) {
            continue;
        }
        const std::string translated = it.value().get<std::string>();
        if (!translated.empty()) {
            catalog->strings.emplace(it.key(), translated);
        }
    }

    if (catalog->code.empty()) {
        catalog->code = utf8FromPath(path.stem());
    }
    if (catalog->displayName.empty()) {
        catalog->displayName = catalog->code;
    }
    return catalog;
}

void scanDirectory(const std::filesystem::path& directory, std::vector<LanguageOption>& packs) {
    if (directory.empty()) {
        return;
    }
    std::error_code ec;
    if (!std::filesystem::is_directory(directory, ec)) {
        return;
    }

    for (const auto& entry : std::filesystem::directory_iterator(directory, ec)) {
        if (ec || !entry.is_regular_file(ec)) {
            continue;
        }
        const std::filesystem::path path = entry.path();
        if (!equalsIgnoreCase(utf8FromPath(path.extension()), ".json")) {
            continue;
        }
        const std::string fileName = utf8FromPath(path.filename());
        if (fileName.size() <= 10 || !fileName.starts_with("i18n-")) {
            continue;
        }

        std::string code;
        std::string displayName;
        if (!parsePackMeta(path, code, displayName)) {
            continue;
        }
        if (equalsIgnoreCase(code, "en") || equalsIgnoreCase(code, "auto")) {
            continue;
        }

        // User directory overrides application directory when codes match.
        auto existing = std::find_if(packs.begin(), packs.end(), [&](const LanguageOption& option) {
            return equalsIgnoreCase(option.code, code);
        });
        if (existing != packs.end()) {
            existing->displayName = displayName;
            existing->filePath = path;
        } else {
            packs.push_back(LanguageOption{code, displayName, path});
        }
    }
}

void refreshDiscoveredLocked(State& s) {
    s.discoveredPacks.clear();
    scanDirectory(s.appDirectory, s.discoveredPacks);
    if (!s.userDirectory.empty() && s.userDirectory != s.appDirectory) {
        scanDirectory(s.userDirectory, s.discoveredPacks);
    }
    std::sort(s.discoveredPacks.begin(), s.discoveredPacks.end(),
              [](const LanguageOption& left, const LanguageOption& right) {
                  return left.code < right.code;
              });
}

const LanguageOption* findPackLocked(const State& s, std::string_view code) {
    for (const LanguageOption& option : s.discoveredPacks) {
        if (equalsIgnoreCase(option.code, code)) {
            return &option;
        }
    }
    // Prefix match (e.g. "zh" -> "zh-CN")
    const size_t dash = code.find('-');
    const std::string_view prefix = dash == std::string_view::npos ? code : code.substr(0, dash);
    if (!prefix.empty()) {
        for (const LanguageOption& option : s.discoveredPacks) {
            if (option.code.size() >= prefix.size() &&
                equalsIgnoreCase(std::string_view(option.code).substr(0, prefix.size()), prefix)) {
                return &option;
            }
        }
    }
    return nullptr;
}

} // namespace

std::string detectSystemLanguage() {
    const LANGID langId = ::GetUserDefaultUILanguage();
    const WORD primary = PRIMARYLANGID(langId);
    if (primary == LANG_CHINESE) {
        const WORD sub = SUBLANGID(langId);
        if (sub == SUBLANG_CHINESE_TRADITIONAL || sub == SUBLANG_CHINESE_HONGKONG ||
            sub == SUBLANG_CHINESE_MACAU) {
            return "zh-TW";
        }
        return "zh-CN";
    }
    return "en";
}

void initialize(const std::filesystem::path& appDirectory,
                const std::filesystem::path& userDirectory) {
    State& s = state();
    std::scoped_lock lock(s.mutex);
    s.appDirectory = appDirectory;
    s.userDirectory = userDirectory;
    refreshDiscoveredLocked(s);
}

std::vector<LanguageOption> availableLanguages() {
    State& s = state();
    std::scoped_lock lock(s.mutex);
    refreshDiscoveredLocked(s);

    std::vector<LanguageOption> options;
    options.push_back(LanguageOption{"auto", tr("Auto (Follow Windows)"), {}});
    options.push_back(LanguageOption{"en", "English", {}});
    for (const LanguageOption& pack : s.discoveredPacks) {
        options.push_back(pack);
    }
    return options;
}

bool setLanguage(std::string_view code) {
    State& s = state();
    std::scoped_lock lock(s.mutex);

    const std::string requested = code.empty() ? std::string("auto") : std::string(code);
    s.configured = requested;

    std::string target = requested;
    if (equalsIgnoreCase(target, "auto")) {
        target = detectSystemLanguage();
    }

    if (equalsIgnoreCase(target, "en")) {
        s.active = "en";
        s.current.store(nullptr, std::memory_order_release);
        return true;
    }

    if (s.discoveredPacks.empty()) {
        refreshDiscoveredLocked(s);
    }

    const LanguageOption* pack = findPackLocked(s, target);
    if (pack == nullptr) {
        // If "auto" resolved to a language pack that isn't shipped (e.g. zh-TW without zh-TW pack),
        // fall back cleanly to built-in English.
        if (!equalsIgnoreCase(requested, "auto")) {
            XV_WARN("language pack '{}' not found; falling back to English", target);
        }
        s.active = "en";
        s.current.store(nullptr, std::memory_order_release);
        return equalsIgnoreCase(requested, "auto");
    }

    std::string error;
    auto catalog = parseCatalogFile(pack->filePath, error);
    if (!catalog) {
        XV_WARN("{}; falling back to English", error);
        s.active = "en";
        s.current.store(nullptr, std::memory_order_release);
        return false;
    }

    const Catalog* raw = catalog.get();
    s.active = catalog->code;
    s.loadedCatalogs.push_back(std::move(catalog));
    s.current.store(raw, std::memory_order_release);
    XV_INFO("loaded language pack '{}' ({}) with {} entries", raw->code, raw->displayName,
            raw->strings.size());
    return true;
}

bool loadLanguageFile(const std::filesystem::path& path, std::string& error) {
    auto catalog = parseCatalogFile(path, error);
    if (!catalog) {
        return false;
    }

    State& s = state();
    std::scoped_lock lock(s.mutex);
    const Catalog* raw = catalog.get();
    s.configured = catalog->code;
    s.active = catalog->code;
    s.loadedCatalogs.push_back(std::move(catalog));
    s.current.store(raw, std::memory_order_release);
    return true;
}

std::string configuredLanguage() {
    State& s = state();
    std::scoped_lock lock(s.mutex);
    return s.configured;
}

std::string activeLanguage() {
    State& s = state();
    std::scoped_lock lock(s.mutex);
    return s.active;
}

const char* tr(const char* text) {
    if (text == nullptr || *text == '\0') {
        return text;
    }
    const Catalog* catalog = state().current.load(std::memory_order_acquire);
    if (catalog == nullptr) {
        return text;
    }
    const auto it = catalog->strings.find(text);
    return it == catalog->strings.end() ? text : it->second.c_str();
}

std::string trString(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    const Catalog* catalog = state().current.load(std::memory_order_acquire);
    if (catalog == nullptr) {
        return std::string(text);
    }
    const auto it = catalog->strings.find(text);
    return it == catalog->strings.end() ? std::string(text) : it->second;
}

std::string trId(const char* englishTitle, const char* stableId) {
    std::string result(tr(englishTitle));
    result += "###";
    result += stableId;
    return result;
}

} // namespace xv::i18n
