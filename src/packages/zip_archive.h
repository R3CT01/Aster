#pragma once

// Reads a package zip (stored or deflated entries) without trusting it: entry paths that escape
// the archive's folder, and entries over the size cap, are refused (ASTER_LANGUAGE_PLAN.md, S4).
// Writing zips is not needed - packages are produced elsewhere and only installed here.

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

class ZipArchive {
public:
    static constexpr uint64_t kMaxEntrySize = 256ull << 20;  // 256 MB per entry
    static constexpr uint64_t kMaxTotalSize = 512ull << 20;  // 512 MB in all

    bool open(const std::filesystem::path& file, std::string& error);
    bool open(std::vector<uint8_t> data, std::string& error); // an in-memory zip (tests)

    const std::vector<std::string>& entries() const { return names_; }
    bool contains(const std::string& name) const;
    bool read(const std::string& name, std::vector<uint8_t>& out, std::string& error) const;
    bool readText(const std::string& name, std::string& out, std::string& error) const;

    // A safe entry path: relative, '/'-separated, no "." or ".." components.
    static bool safeEntryName(const std::string& name);

private:
    struct Entry {
        std::string name;
        uint16_t method = 0;
        uint32_t crc = 0;
        uint32_t compressed = 0;
        uint32_t uncompressed = 0;
        uint32_t offset = 0; // the local header
    };
    const Entry* find(const std::string& name) const;

    std::vector<uint8_t> data_;
    std::vector<Entry> entries_;
    std::vector<std::string> names_;
};

// Writes a zip: the counterpart of ZipArchive, for `aster package build`.
class ZipWriter {
public:
    // Adds one file; entry names are '/'-separated and relative (`sub/thing.ascript`).
    bool add(const std::string& name, const std::string& content, bool compress, std::string& error);
    // The finished zip (the writer is emptied).
    std::vector<uint8_t> finish();

private:
    struct Entry {
        std::string name;
        uint16_t method = 0;
        uint32_t crc = 0;
        uint32_t compressed = 0;
        uint32_t uncompressed = 0;
        uint32_t offset = 0;
    };
    std::vector<uint8_t> data_;
    std::vector<Entry> entries_;
};
