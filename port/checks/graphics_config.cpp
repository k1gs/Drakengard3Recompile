#include "compat/graphics_config.h"

#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

namespace {
namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;

void word(Bytes& data, uint32_t value)
{
    for (int shift = 24; shift >= 0; shift -= 8)
        data.push_back(static_cast<uint8_t>(value >> shift));
}

void field(Bytes& data, std::u16string_view text)
{
    word(data, 0u - static_cast<uint32_t>(text.size() + 1));
    for (char16_t c : text) {
        data.push_back(static_cast<uint8_t>(c));
        data.push_back(static_cast<uint8_t>(c >> 8));
    }
    data.push_back(0);
    data.push_back(0);
}

Bytes fixture(std::u16string_view pool, std::u16string_view limit, bool duplicate = false)
{
    Bytes bytes;
    word(bytes, 1);
    field(bytes, uR"(..\..\Sqex03Game\Config\PS3-Sqex03Engine.ini)");
    word(bytes, 2);
    field(bytes, u"TextureStreaming");
    word(bytes, 1);
    field(bytes, u"PoolSize");
    field(bytes, pool);
    field(bytes, u"Engine.Engine");
    word(bytes, 2);
    field(bytes, u"MaxSmoothedFrameRate");
    field(bytes, limit);
    // The alternate UTF-16 key shares every low byte with the ASCII key.
    field(bytes, duplicate ? u"MaxSmoothedFrameRate" : u"\u014daxSmoothedFrameRate");
    field(bytes, u"30");
    return bytes;
}

bool write(const fs::path& file, const Bytes& bytes)
{
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    out.close();
    return static_cast<bool>(out);
}

Bytes read(const fs::path& file)
{
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
}

extern "C" int port_check_graphics_config()
{
    wchar_t temporary[MAX_PATH];
    if (!GetTempFileNameW(fs::temp_directory_path().c_str(), L"d3c", 0, temporary)) return 1;
    const fs::path input(temporary);
    const std::string original = input.string();
    const char* guest = "/COOKEDPS3/COALESCED_INT.BIN.EDAT";
    const Bytes baseline = fixture(u"160", u"30");
    bool ok = write(input, baseline);
    ok &= port_graphics_config_path(guest, original, false, false) == original;
    ok &= port_graphics_config_path("/another.edat", original, true, true) == original;
    for (const auto full_hd : {false, true}) {
        for (const auto sixty : {false, true}) {
            if (!full_hd && !sixty) continue;
            const auto changed = port_graphics_config_path(guest, original, full_hd, sixty);
            if (changed == original) { ok = false; continue; }
            ok &= read(changed) == fixture(full_hd ? u"110" : u"160", sixty ? u"60" : u"30");
            ok &= read(input) == baseline;
            ok &= port_graphics_config_path(guest, original, full_hd, sixty) == changed;
            const Bytes other{11, 12};
            ok &= write(changed, other);
            ok &= port_graphics_config_path(guest, original, full_hd, sixty) == original;
            ok &= read(changed) == other;
            fs::remove(changed);
        }
    }
    ok &= write(input, fixture(u"160", u"30", true));
    ok &= port_graphics_config_path(guest, original, true, true) == original;
    Bytes truncated = baseline;
    truncated.pop_back();
    ok &= write(input, truncated);
    ok &= port_graphics_config_path(guest, original, true, true) == original;
    fs::remove(input);
    std::fprintf(stderr, "[compat-check] Coalesced pool, frame limit, original bytes, collisions and truncation %s\n",
                 ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
