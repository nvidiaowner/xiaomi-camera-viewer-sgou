#include "util/FileDialog.h"

#include <shobjidl.h>
#include <wrl/client.h>

#include <format>

#include "app/I18n.h"
#include "util/Encoding.h"

namespace xv {
namespace {

using Microsoft::WRL::ComPtr;

std::string hresult(HRESULT value) {
    return std::format("0x{:08X}", static_cast<uint32_t>(value));
}

} // namespace

std::optional<std::filesystem::path> chooseRecordingFile(
    HWND owner, const std::filesystem::path& initialDirectory, std::string& error) {
    ComPtr<IFileOpenDialog> dialog;
    HRESULT result =
        ::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                           IID_PPV_ARGS(dialog.GetAddressOf()));
    if (FAILED(result)) {
        error = i18n::trFmt("could not create the file picker: {}", hresult(result));
        return std::nullopt;
    }

    const std::wstring mkvFilter = encoding::utf8ToWide(i18n::tr("Matroska recordings (*.mkv)"));
    const std::wstring allFilter = encoding::utf8ToWide(i18n::tr("All files (*.*)"));
    const COMDLG_FILTERSPEC filters[] = {
        {mkvFilter.c_str(), L"*.mkv"},
        {allFilter.c_str(), L"*.*"},
    };
    dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
    dialog->SetFileTypeIndex(1);
    const std::wstring title = encoding::utf8ToWide(i18n::tr("Open Xiaomi Viewer recording"));
    dialog->SetTitle(title.c_str());

    ComPtr<IShellItem> folder;
    if (!initialDirectory.empty() &&
        SUCCEEDED(::SHCreateItemFromParsingName(initialDirectory.c_str(), nullptr,
                                                IID_PPV_ARGS(folder.GetAddressOf())))) {
        dialog->SetFolder(folder.Get());
    }

    result = dialog->Show(owner);
    if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        return std::nullopt;
    }
    if (FAILED(result)) {
        error = "could not show the file picker: " + hresult(result);
        return std::nullopt;
    }

    ComPtr<IShellItem> item;
    result = dialog->GetResult(item.GetAddressOf());
    if (FAILED(result)) {
        error = "could not read the selected file: " + hresult(result);
        return std::nullopt;
    }

    PWSTR selected = nullptr;
    result = item->GetDisplayName(SIGDN_FILESYSPATH, &selected);
    if (FAILED(result) || selected == nullptr) {
        error = "could not read the selected path: " + hresult(result);
        return std::nullopt;
    }

    std::filesystem::path path(selected);
    ::CoTaskMemFree(selected);
    return path;
}

std::optional<std::filesystem::path> chooseRecordingDirectory(
    HWND owner, const std::filesystem::path& initialDirectory, std::string& error) {
    ComPtr<IFileOpenDialog> dialog;
    HRESULT result =
        ::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                           IID_PPV_ARGS(dialog.GetAddressOf()));
    if (FAILED(result)) {
        error = "could not create the folder picker: " + hresult(result);
        return std::nullopt;
    }

    FILEOPENDIALOGOPTIONS options = 0;
    result = dialog->GetOptions(&options);
    if (FAILED(result)) {
        error = "could not configure the folder picker: " + hresult(result);
        return std::nullopt;
    }
    result = dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    if (FAILED(result)) {
        error = "could not configure the folder picker: " + hresult(result);
        return std::nullopt;
    }
    const std::wstring title = encoding::utf8ToWide(i18n::tr("Choose recording folder"));
    dialog->SetTitle(title.c_str());

    ComPtr<IShellItem> folder;
    if (!initialDirectory.empty() &&
        SUCCEEDED(::SHCreateItemFromParsingName(initialDirectory.c_str(), nullptr,
                                                IID_PPV_ARGS(folder.GetAddressOf())))) {
        dialog->SetFolder(folder.Get());
    }

    result = dialog->Show(owner);
    if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        return std::nullopt;
    }
    if (FAILED(result)) {
        error = "could not show the folder picker: " + hresult(result);
        return std::nullopt;
    }

    ComPtr<IShellItem> item;
    result = dialog->GetResult(item.GetAddressOf());
    if (FAILED(result)) {
        error = "could not read the selected folder: " + hresult(result);
        return std::nullopt;
    }

    PWSTR selected = nullptr;
    result = item->GetDisplayName(SIGDN_FILESYSPATH, &selected);
    if (FAILED(result) || selected == nullptr) {
        error = "could not read the selected folder path: " + hresult(result);
        return std::nullopt;
    }

    std::filesystem::path path(selected);
    ::CoTaskMemFree(selected);
    return path;
}

} // namespace xv
