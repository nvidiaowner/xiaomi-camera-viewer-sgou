#include "app/I18n.h"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>

int wmain(int argc, wchar_t** argv) {
    assert(argc == 2);
    const std::filesystem::path langDir = std::filesystem::absolute(argv[1]);

    xv::i18n::initialize(langDir);
    const auto languages = xv::i18n::availableLanguages();
    assert(languages.size() >= 3); // auto, en, zh-CN

    bool foundZhCn = false;
    for (const auto& option : languages) {
        if (option.code == "zh-CN") {
            foundZhCn = true;
            assert(option.displayName == "简体中文");
        }
    }
    assert(foundZhCn);

    // Built-in English returns canonical strings unchanged.
    assert(xv::i18n::setLanguage("en"));
    assert(xv::i18n::activeLanguage() == "en");
    assert(std::string_view(xv::i18n::tr("File")) == "File");
    assert(xv::i18n::trFmt("{} of {} live", 2, 4) == "2 of 4 live");

    // Switching to zh-CN loads lang/i18n-zh-CN.json and translates UI & MIoT keys.
    assert(xv::i18n::setLanguage("zh-CN"));
    assert(xv::i18n::activeLanguage() == "zh-CN");
    const char* translatedFile = xv::i18n::tr("File");
    assert(std::string_view(translatedFile) == "文件");
    assert(std::string_view(xv::i18n::tr("Night vision")) == "夜视模式");
    assert(std::string_view(xv::i18n::tr("Off")) == "关闭");
    assert(xv::i18n::trFmt("{} of {} live", 2, 4) == "在线 2/4");
    assert(xv::i18n::trId("Configuration", "Configuration") == "首选项###Configuration");

    // Unknown keys fall back to the original English string.
    assert(std::string_view(xv::i18n::tr("Untranslated sentinel key")) ==
           "Untranslated sentinel key");

    // Switching back to English keeps previously returned const char* pointers valid.
    assert(xv::i18n::setLanguage("en"));
    assert(std::string_view(translatedFile) == "文件");
    assert(std::string_view(xv::i18n::tr("File")) == "File");

    // A malformed format template in a custom language pack safely falls back to English.
    const std::filesystem::path badPack =
        std::filesystem::temp_directory_path() / L"i18n-test-bad.json";
    {
        std::ofstream output(badPack, std::ios::binary | std::ios::trunc);
        output << R"({"_meta":{"code":"test-bad","name":"Bad"},"strings":{"{} of {} live":"{invalid"}})";
    }
    std::string error;
    assert(xv::i18n::loadLanguageFile(badPack, error));
    assert(xv::i18n::trFmt("{} of {} live", 1, 3) == "1 of 3 live");
    std::error_code ignored;
    std::filesystem::remove(badPack, ignored);

    std::cout << "Language pack discovery, zh-CN translation, switching and fallback checks passed\n";
    return 0;
}
