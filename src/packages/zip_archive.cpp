#include "packages/zip_archive.h"

#include <libdeflate.h>

#include <cstring>
#include <fstream>
#include <iterator>

namespace {
constexpr uint32_t kLocalHeader = 0x04034b50u;
constexpr uint32_t kCentralHeader = 0x02014b50u;
constexpr uint32_t kEndOfCentral = 0x06054b50u;

uint16_t u16(const std::vector<uint8_t>& data, size_t at) {
    return static_cast<uint16_t>(data[at] | (data[at + 1] << 8));
}
uint32_t u32(const std::vector<uint8_t>& data, size_t at) {
    return static_cast<uint32_t>(data[at] | (data[at + 1] << 8) | (data[at + 2] << 16) | (data[at + 3] << 24));
}
void put16(std::vector<uint8_t>& out, uint16_t value) {
    out.push_back(value & 0xFF);
    out.push_back(value >> 8);
}
void put32(std::vector<uint8_t>& out, uint32_t value) {
    for (int i = 0; i < 4; ++i) out.push_back((value >> (8 * i)) & 0xFF);
}
} // namespace

bool ZipArchive::safeEntryName(const std::string& name) {
    if (name.empty() || name.size() > 1024) return false;
    if (name.front() == '/' || name.front() == '\\') return false;
    if (name.find('\\') != std::string::npos) return false; // zips use '/'
    if (name.size() > 1 && name[1] == ':') return false;    // a drive letter
    size_t start = 0;
    while (start <= name.size()) {
        size_t end = name.find('/', start);
        if (end == std::string::npos) end = name.size();
        const std::string part = name.substr(start, end - start);
        if (part == "..") return false;
        if (end == name.size()) break;
        start = end + 1;
    }
    return true;
}

bool ZipArchive::open(const std::filesystem::path& file, std::string& error) {
    std::ifstream input(file, std::ios::binary);
    if (!input) {
        error = "Could not open " + file.string() + ".";
        return false;
    }
    std::vector<uint8_t> data{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    if (input.bad()) {
        error = "Could not read " + file.string() + ".";
        return false;
    }
    return open(std::move(data), error);
}

bool ZipArchive::open(std::vector<uint8_t> data, std::string& error) {
    *this = ZipArchive{};
    data_ = std::move(data);
    error.clear();
    if (data_.size() < 22) {
        error = "Not a zip file (too small).";
        return false;
    }
    // The end-of-central-directory record sits at the end, after an optional comment
    size_t end = std::string::npos;
    for (size_t at = data_.size() - 22 + 1; at-- > 0;) {
        if (u32(data_, at) == kEndOfCentral) {
            end = at;
            break;
        }
        if (data_.size() - at > 22 + 65535) break;
    }
    if (end == std::string::npos) {
        error = "Not a zip file (no central directory).";
        return false;
    }
    const uint16_t count = u16(data_, end + 10);
    const uint32_t directorySize = u32(data_, end + 12);
    const uint32_t directoryOffset = u32(data_, end + 16);
    if (directoryOffset > data_.size() || directorySize > data_.size() - directoryOffset) {
        error = "Invalid zip central directory.";
        return false;
    }
    uint64_t total = 0;
    size_t at = directoryOffset;
    for (uint16_t i = 0; i < count; ++i) {
        if (at + 46 > data_.size() || u32(data_, at) != kCentralHeader) {
            error = "Invalid zip entry.";
            return false;
        }
        Entry entry;
        entry.method = u16(data_, at + 10);
        entry.crc = u32(data_, at + 16);
        entry.compressed = u32(data_, at + 20);
        entry.uncompressed = u32(data_, at + 24);
        const uint16_t nameLength = u16(data_, at + 28);
        const uint16_t extraLength = u16(data_, at + 30);
        const uint16_t commentLength = u16(data_, at + 32);
        entry.offset = u32(data_, at + 42);
        if (at + 46 + nameLength > data_.size()) {
            error = "Invalid zip entry name.";
            return false;
        }
        entry.name.assign(reinterpret_cast<const char*>(data_.data() + at + 46), nameLength);
        if (!safeEntryName(entry.name)) {
            error = "Refused zip entry '" + entry.name + "' (it escapes the package folder).";
            return false;
        }
        if (entry.method != 0 && entry.method != 8) {
            error = "Unsupported compression in '" + entry.name + "'.";
            return false;
        }
        if (entry.uncompressed > kMaxEntrySize) {
            error = "Zip entry '" + entry.name + "' is too large.";
            return false;
        }
        total += entry.uncompressed;
        if (total > kMaxTotalSize) {
            error = "The zip is too large.";
            return false;
        }
        names_.push_back(entry.name);
        entries_.push_back(std::move(entry));
        at += 46 + nameLength + extraLength + commentLength;
    }
    return true;
}

const ZipArchive::Entry* ZipArchive::find(const std::string& name) const {
    for (const Entry& entry : entries_)
        if (entry.name == name) return &entry;
    return nullptr;
}

bool ZipArchive::contains(const std::string& name) const { return find(name) != nullptr; }

bool ZipArchive::read(const std::string& name, std::vector<uint8_t>& out, std::string& error) const {
    out.clear();
    const Entry* entry = find(name);
    if (!entry) {
        error = "The zip has no entry '" + name + "'.";
        return false;
    }
    if (entry->offset + 30 > data_.size() || u32(data_, entry->offset) != kLocalHeader) {
        error = "Invalid zip local header for '" + name + "'.";
        return false;
    }
    const uint16_t nameLength = u16(data_, entry->offset + 26);
    const uint16_t extraLength = u16(data_, entry->offset + 28);
    const size_t start = entry->offset + 30 + nameLength + extraLength;
    if (start > data_.size() || entry->compressed > data_.size() - start) {
        error = "Invalid zip data for '" + name + "'.";
        return false;
    }
    out.resize(entry->uncompressed);
    if (entry->method == 0) {
        if (entry->compressed != entry->uncompressed) {
            error = "Invalid stored entry '" + name + "'.";
            return false;
        }
        std::memcpy(out.data(), data_.data() + start, entry->compressed);
    } else {
        libdeflate_decompressor* decompressor = libdeflate_alloc_decompressor();
        if (!decompressor) {
            error = "Out of memory.";
            return false;
        }
        size_t actual = 0;
        const auto result = libdeflate_deflate_decompress(decompressor, data_.data() + start, entry->compressed,
                                                        out.data(), out.size(), &actual);
        libdeflate_free_decompressor(decompressor);
        if (result != LIBDEFLATE_SUCCESS || actual != out.size()) {
            error = "Could not decompress '" + name + "'.";
            return false;
        }
    }
    if (libdeflate_crc32(0, out.data(), out.size()) != entry->crc) {
        error = "The zip entry '" + name + "' is corrupt (checksum).";
        return false;
    }
    return true;
}

bool ZipArchive::readText(const std::string& name, std::string& out, std::string& error) const {
    std::vector<uint8_t> bytes;
    if (!read(name, bytes, error)) return false;
    out.assign(bytes.begin(), bytes.end());
    return true;
}

bool ZipWriter::add(const std::string& name, const std::string& content, bool compress, std::string& error) {
    if (!ZipArchive::safeEntryName(name)) {
        error = "Refused zip entry '" + name + "'.";
        return false;
    }
    if (entries_.size() >= 0xFFFF) {
        error = "A zip holds at most 65535 entries.";
        return false;
    }
    Entry entry;
    entry.name = name;
    entry.crc = libdeflate_crc32(0, reinterpret_cast<const uint8_t*>(content.data()), content.size());
    entry.uncompressed = static_cast<uint32_t>(content.size());
    entry.offset = static_cast<uint32_t>(data_.size());
    std::vector<uint8_t> payload(content.begin(), content.end());
    if (compress) {
        libdeflate_compressor* compressor = libdeflate_alloc_compressor(6);
        if (!compressor) {
            error = "Out of memory.";
            return false;
        }
        payload.resize(libdeflate_deflate_compress_bound(compressor, content.size()));
        const size_t written = libdeflate_deflate_compress(compressor, content.data(), content.size(),
                                                          payload.data(), payload.size());
        libdeflate_free_compressor(compressor);
        if (written == 0) {
            error = "Could not compress '" + name + "'.";
            return false;
        }
        payload.resize(written);
        entry.method = 8;
    }
    entry.compressed = static_cast<uint32_t>(payload.size());
    put32(data_, 0x04034b50u);
    put16(data_, 20);
    put16(data_, 0);
    put16(data_, entry.method);
    put16(data_, 0);
    put16(data_, 0);
    put32(data_, entry.crc);
    put32(data_, entry.compressed);
    put32(data_, entry.uncompressed);
    put16(data_, static_cast<uint16_t>(name.size()));
    put16(data_, 0);
    data_.insert(data_.end(), name.begin(), name.end());
    data_.insert(data_.end(), payload.begin(), payload.end());
    entries_.push_back(std::move(entry));
    return true;
}

std::vector<uint8_t> ZipWriter::finish() {
    std::vector<uint8_t> out = std::move(data_);
    const uint32_t directoryOffset = static_cast<uint32_t>(out.size());
    for (const Entry& entry : entries_) {
        put32(out, 0x02014b50u);
        put16(out, 20);
        put16(out, 20);
        put16(out, 0);
        put16(out, entry.method);
        put16(out, 0);
        put16(out, 0);
        put32(out, entry.crc);
        put32(out, entry.compressed);
        put32(out, entry.uncompressed);
        put16(out, static_cast<uint16_t>(entry.name.size()));
        put16(out, 0);
        put16(out, 0);
        put16(out, 0);
        put16(out, 0);
        put32(out, 0);
        put32(out, entry.offset);
        out.insert(out.end(), entry.name.begin(), entry.name.end());
    }
    const uint32_t directorySize = static_cast<uint32_t>(out.size()) - directoryOffset;
    put32(out, 0x06054b50u);
    put16(out, 0);
    put16(out, 0);
    put16(out, static_cast<uint16_t>(entries_.size()));
    put16(out, static_cast<uint16_t>(entries_.size()));
    put32(out, directorySize);
    put32(out, directoryOffset);
    put16(out, 0);
    entries_.clear();
    return out;
}
