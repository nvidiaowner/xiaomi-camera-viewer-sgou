#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace xv::encoding {

std::wstring utf8ToWide(std::string_view value);
std::wstring quoteArgument(const std::wstring& value);
std::wstring createProcessCommand(const std::wstring& executable,
                                  const std::wstring& parameters);

std::string base64Encode(const std::vector<uint8_t>& data);
std::vector<uint8_t> base64Decode(const std::string& text);

} // namespace xv::encoding
