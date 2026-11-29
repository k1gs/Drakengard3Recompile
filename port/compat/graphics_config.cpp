#include "compat/graphics_config.h"
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <vector>

namespace {
using Bytes = std::vector<uint8_t>;
namespace fs = std::filesystem;
constexpr size_t max_config_bytes = 16 * 1024 * 1024;

struct Field {
    size_t offset = 0;
    size_t count = 0;
    bool wide = false;

    bool equals(const Bytes& bytes, std::string_view expected, bool path = false) const
    {
        if (count != expected.size() + 1) return false;
        for (size_t i = 0; i < expected.size(); ++i) {
            const size_t pos = offset + i * (wide ? 2 : 1);
            unsigned c = bytes[pos];
            if (wide && bytes[pos + 1]) return false;
            if (path && c == '/') c = '\\';
            if (path && c >= 'A' && c <= 'Z') c += 'a' - 'A';
            if (c != static_cast<unsigned char>(expected[i])) return false;
        }
        return true;
    }
};

// UE3 serializes counts in guest byte order. A negative string count denotes
// UTF-16LE code units and a positive count denotes narrow bytes, including NUL.
class Reader {
public:
    explicit Reader(const Bytes& bytes) : data(bytes) {}

    bool word(uint32_t& result)
    {
        if (data.size() - pos < 4) return false;
        result = 0;
        for (unsigned i = 0; i < 4; ++i) result = (result << 8) | data[pos++];
        return true;
    }

    bool field(Field& result)
    {
        uint32_t encoded;
        if (!word(encoded)) return false;
        const bool wide = (encoded >> 31) != 0;
        const size_t count = wide ? 0u - encoded : encoded;
        const size_t unit = wide ? 2 : 1;
        if (count > (data.size() - pos) / unit) return false;
        result = {pos, count, wide};
        pos += count * unit;
        return !count || (data[pos - 1] == 0 && (!wide || data[pos - 2] == 0));
    }

    bool finished() const
    {
        return data.size() - pos < 16 &&
               std::all_of(data.begin() + pos, data.end(), [](uint8_t value) { return value == 0; });
    }

private:
    const Bytes& data;
    size_t pos = 0;
};

struct Setting {
    Field field;
    unsigned matches = 0;

    void found(Field value)
    {
        field = value;
        ++matches;
    }

    bool replace(Bytes& bytes, std::string_view original, std::string_view replacement) const
    {
        if (matches != 1 || original.size() != replacement.size() || !field.equals(bytes, original))
            return false;
        for (size_t i = 0; i < replacement.size(); ++i)
            bytes[field.offset + i * (field.wide ? 2 : 1)] = replacement[i];
        return true;
    }
};

bool apply_settings(Bytes& bytes, bool full_hd, bool sixty_fps)
{
    Reader reader(bytes);
    uint32_t file_count;
    if (!reader.word(file_count)) return false;
    Setting pool, limit;
    for (uint32_t f = 0; f < file_count; ++f) {
        Field file;
        uint32_t sections;
        if (!reader.field(file) || !reader.word(sections)) return false;
        const bool engine_ini = file.equals(bytes, R"(..\..\sqex03game\config\ps3-sqex03engine.ini)", true);
        for (uint32_t s = 0; s < sections; ++s) {
            Field section;
            uint32_t entries;
            if (!reader.field(section) || !reader.word(entries)) return false;
            const bool engine = engine_ini && section.equals(bytes, "Engine.Engine");
            const bool streaming = engine_ini && section.equals(bytes, "TextureStreaming");
            for (uint32_t i = 0; i < entries; ++i) {
                Field key, value;
                if (!reader.field(key) || !reader.field(value)) return false;
                if (engine && key.equals(bytes, "MaxSmoothedFrameRate")) limit.found(value);
                if (streaming && key.equals(bytes, "PoolSize")) pool.found(value);
            }
        }
    }
    // Scanout and the tiled targets use 49.75 MiB more of the same 256 MiB
    // LOCAL aperture at 1080p. Leave room for subsequent guest allocations.
    return reader.finished() && (!full_hd || pool.replace(bytes, "160", "110")) &&
           (!sixty_fps || limit.replace(bytes, "30", "60"));
}

bool same_contents(const fs::path& path, const Bytes& bytes)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file || file.tellg() != static_cast<std::streamoff>(bytes.size())) return false;
    file.seekg(0);
    char block[4096];
    for (size_t pos = 0; pos < bytes.size();) {
        const size_t count = (std::min)(sizeof block, bytes.size() - pos);
        if (!file.read(block, count) || std::memcmp(block, bytes.data() + pos, count)) return false;
        pos += count;
    }
    return true;
}

bool publish_copy(const fs::path& path, const Bytes& bytes)
{
    if (same_contents(path, bytes)) return true;
    wchar_t tmp[MAX_PATH];
    const auto directory = path.has_parent_path() ? path.parent_path() : fs::path(L".");
    if (!GetTempFileNameW(directory.c_str(), L"d3f", 0, tmp)) return false;
    std::ofstream output{fs::path(tmp), std::ios::binary | std::ios::trunc};
    output.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    output.close();
    if (output && MoveFileW(tmp, path.c_str())) return true;
    DeleteFileW(tmp);
    return same_contents(path, bytes);
}
}

std::string port_graphics_config_path(const char* guest_path, const std::string& decoded_path,
                                      bool full_hd, bool sixty_fps)
{
    if (!full_hd && !sixty_fps) return decoded_path;
    const std::string_view guest(guest_path);
    const auto slash = guest.find_last_of("/\\");
    const auto name = guest.substr(slash == guest.npos ? 0 : slash + 1);
    if (_stricmp(name.data(), "COALESCED_INT.BIN.EDAT") != 0) return decoded_path;

    std::ifstream input(decoded_path, std::ios::binary | std::ios::ate);
    const auto size = input.tellg();
    std::string sibling = decoded_path;
    if (full_hd) sibling += ".1080p";
    if (sixty_fps) sibling += ".frame60";
    if (input && size > 0 && size <= max_config_bytes) {
        Bytes bytes(static_cast<size_t>(size));
        input.seekg(0);
        if (input.read(reinterpret_cast<char*>(bytes.data()), bytes.size()) &&
            apply_settings(bytes, full_hd, sixty_fps) && publish_copy(sibling, bytes)) {
            std::fprintf(stderr, "[graphics-config] %s%s%s\n", full_hd ? "PoolSize 160->110 MiB " : "",
                         sixty_fps ? "MaxSmoothedFrameRate 30->60 " : "", sibling.c_str());
            return sibling;
        }
    }
    std::fprintf(stderr, "[graphics-config] retaining original settings for %s\n", decoded_path.c_str());
    return decoded_path;
}
