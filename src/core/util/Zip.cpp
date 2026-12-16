#include "util/Zip.hpp"

#include "util/Binary.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <atomic>
#include <thread>
#include <ctime>
#include <fstream>
#include <stdexcept>
#include <vector>

#include <zlib.h>

namespace fo4mx {

namespace {

constexpr uint32_t k32 = 0xFFFFFFFFu;

bool storedFormat(const std::string& lowerPath)
{
    for (const char* ext : {".fuz", ".xwm", ".wav", ".dds", ".ba2", ".zip", ".7z", ".png", ".jpg", ".bk2", ".swf"})
        if (iendsWith(lowerPath, ext))
            return true;
    return false;
}

// zlib takes 32-bit lengths: data is fed to it in pieces of at most this many bytes, so a file of 4 GB or
// more is compressed and checksummed whole instead of cut at 4 GB.
constexpr size_t kZlibPiece = size_t(1) << 30;

uint32_t crcOf(const std::vector<uint8_t>& data)
{
    uLong crc = crc32(0L, Z_NULL, 0);
    for (size_t at = 0; at < data.size(); at += kZlibPiece)
        crc = crc32(crc, data.data() + at, static_cast<uInt>(std::min(kZlibPiece, data.size() - at)));
    return static_cast<uint32_t>(crc);
}

std::vector<uint8_t> rawDeflate(const std::vector<uint8_t>& in)
{
    z_stream zs{};
    if (deflateInit2(&zs, 6, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        throw std::runtime_error("zip: cannot initialise deflate");
    std::vector<uint8_t> out;
    std::vector<uint8_t> buf(size_t(1) << 20);
    size_t at = 0;
    int rc = Z_OK;
    do {
        if (zs.avail_in == 0 && at < in.size()) {
            const size_t n = std::min(kZlibPiece, in.size() - at);
            zs.next_in = const_cast<Bytef*>(in.data() + at);
            zs.avail_in = static_cast<uInt>(n);
            at += n;
        }
        zs.next_out = buf.data();
        zs.avail_out = static_cast<uInt>(buf.size());
        rc = deflate(&zs, at == in.size() ? Z_FINISH : Z_NO_FLUSH);
        if (rc == Z_STREAM_ERROR) {
            deflateEnd(&zs);
            throw std::runtime_error("zip: deflate failed");
        }
        out.insert(out.end(), buf.data(), buf.data() + (buf.size() - zs.avail_out));
    } while (rc != Z_STREAM_END);
    deflateEnd(&zs);
    return out;
}

struct Entry {
    std::string name;
    uint32_t crc = 0;
    uint64_t packed = 0, size = 0, offset = 0;
    uint16_t method = 0;
};

void put16(std::vector<uint8_t>& b, uint16_t v) { b.push_back(uint8_t(v)); b.push_back(uint8_t(v >> 8)); }
void put32(std::vector<uint8_t>& b, uint32_t v) { put16(b, uint16_t(v)); put16(b, uint16_t(v >> 16)); }
void put64(std::vector<uint8_t>& b, uint64_t v) { put32(b, uint32_t(v)); put32(b, uint32_t(v >> 32)); }

} // namespace

ZipStats writeZip(const std::filesystem::path& zip, const std::filesystem::path& folder, const std::string& prefix)
{
    return writeZip(zip, folder, prefix, {});
}

ZipStats writeZip(const std::filesystem::path& zip, const std::filesystem::path& folder, const std::string& prefix,
                  const std::function<bool(const std::filesystem::path&)>& skip)
{
    namespace fs = std::filesystem;
    std::vector<fs::path> files;
    for (auto it = fs::recursive_directory_iterator(folder); it != fs::recursive_directory_iterator(); ++it)
        if (it->is_regular_file() && it->path().extension() != ".tmp" &&
            !(skip && skip(it->path().lexically_relative(folder))))
            files.push_back(it->path());
    std::sort(files.begin(), files.end());

    // DOS date and time of now.
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    const uint16_t dosTime = uint16_t((tm.tm_hour << 11) | (tm.tm_min << 5) | (tm.tm_sec / 2));
    const uint16_t dosDate = uint16_t(((tm.tm_year - 80) << 9) | ((tm.tm_mon + 1) << 5) | tm.tm_mday);

    auto tmp = zip;
    tmp += ".tmp";
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out)
        throw std::runtime_error("cannot write " + pathToUtf8(zip));
    uint64_t pos = 0;
    auto write = [&](const std::vector<uint8_t>& b) {
        out.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
        pos += b.size();
    };
    std::vector<Entry> entries;
    ZipStats stats;
    for (const auto& f : files) {
        std::ifstream in(f, std::ios::binary);
        std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        Entry e;
        e.name = prefix + pathToUtf8(f.lexically_relative(folder).generic_u8string());
        e.size = data.size();
        e.crc = crcOf(data);
        std::vector<uint8_t> payload;
        if (!storedFormat(toLower(e.name)) && !data.empty()) {
            payload = rawDeflate(data);
            e.method = 8;
            if (payload.size() >= data.size()) { // incompressible: store
                payload = std::move(data);
                e.method = 0;
            }
        } else {
            payload = std::move(data);
        }
        e.packed = payload.size();
        e.offset = pos;
        const bool big = e.size >= k32 || e.packed >= k32;
        std::vector<uint8_t> h;
        put32(h, 0x04034b50);
        put16(h, big ? 45 : 20);
        put16(h, 0x0800); // UTF-8 names
        put16(h, e.method);
        put16(h, dosTime);
        put16(h, dosDate);
        put32(h, e.crc);
        put32(h, big ? k32 : uint32_t(e.packed));
        put32(h, big ? k32 : uint32_t(e.size));
        put16(h, uint16_t(e.name.size()));
        put16(h, big ? 20 : 0);
        h.insert(h.end(), e.name.begin(), e.name.end());
        if (big) {
            put16(h, 0x0001);
            put16(h, 16);
            put64(h, e.size);
            put64(h, e.packed);
        }
        write(h);
        write(payload);
        stats.files++;
        stats.bytes += e.size;
        entries.push_back(std::move(e));
    }

    const uint64_t cdStart = pos;
    for (const auto& e : entries) {
        const bool bigSize = e.size >= k32 || e.packed >= k32;
        const bool bigOffset = e.offset >= k32;
        std::vector<uint8_t> extra;
        if (bigSize || bigOffset) {
            std::vector<uint8_t> body;
            if (bigSize) {
                put64(body, e.size);
                put64(body, e.packed);
            }
            if (bigOffset)
                put64(body, e.offset);
            put16(extra, 0x0001);
            put16(extra, uint16_t(body.size()));
            extra.insert(extra.end(), body.begin(), body.end());
        }
        std::vector<uint8_t> c;
        put32(c, 0x02014b50);
        put16(c, 45);
        put16(c, (bigSize || bigOffset) ? 45 : 20);
        put16(c, 0x0800);
        put16(c, e.method);
        put16(c, dosTime);
        put16(c, dosDate);
        put32(c, e.crc);
        put32(c, bigSize ? k32 : uint32_t(e.packed));
        put32(c, bigSize ? k32 : uint32_t(e.size));
        put16(c, uint16_t(e.name.size()));
        put16(c, uint16_t(extra.size()));
        put16(c, 0); // comment
        put16(c, 0); // disk
        put16(c, 0); // internal attributes
        put32(c, 0); // external attributes
        put32(c, bigOffset ? k32 : uint32_t(e.offset));
        c.insert(c.end(), e.name.begin(), e.name.end());
        c.insert(c.end(), extra.begin(), extra.end());
        write(c);
    }
    const uint64_t cdSize = pos - cdStart;
    const bool zip64 = entries.size() >= 0xFFFF || cdStart >= k32 || cdSize >= k32;
    if (zip64) {
        const uint64_t eocd64 = pos;
        std::vector<uint8_t> z;
        put32(z, 0x06064b50);
        put64(z, 44);
        put16(z, 45);
        put16(z, 45);
        put32(z, 0);
        put32(z, 0);
        put64(z, entries.size());
        put64(z, entries.size());
        put64(z, cdSize);
        put64(z, cdStart);
        put32(z, 0x07064b50); // locator
        put32(z, 0);
        put64(z, eocd64);
        put32(z, 1);
        write(z);
    }
    std::vector<uint8_t> end;
    put32(end, 0x06054b50);
    put16(end, 0);
    put16(end, 0);
    put16(end, zip64 ? 0xFFFF : uint16_t(entries.size()));
    put16(end, zip64 ? 0xFFFF : uint16_t(entries.size()));
    put32(end, zip64 ? k32 : uint32_t(cdSize));
    put32(end, zip64 ? k32 : uint32_t(cdStart));
    put16(end, 0);
    write(end);
    out.close();
    if (!out)
        throw std::runtime_error("cannot write " + pathToUtf8(zip));
    std::error_code ec;
    fs::remove(zip, ec);
    fs::rename(tmp, zip);
    return stats;
}

namespace {

uint16_t get16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
uint32_t get32(const uint8_t* p) { return uint32_t(get16(p)) | (uint32_t(get16(p + 2)) << 16); }
uint64_t get64(const uint8_t* p) { return uint64_t(get32(p)) | (uint64_t(get32(p + 4)) << 32); }

bool readAt(std::ifstream& in, uint64_t at, size_t n, std::vector<uint8_t>& out)
{
    out.resize(n);
    in.clear();
    in.seekg(static_cast<std::streamoff>(at));
    in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(n));
    return static_cast<size_t>(in.gcount()) == n;
}

struct CheckEntry {
    std::string name;
    uint16_t method = 0;
    uint32_t crc = 0;
    uint64_t packedSize = 0, size = 0, offset = 0;
};

// Checks one entry against its local header and its data (read in pieces, inflated when deflated) against the
// recorded size and CRC-32. Empty when it is sound, else what is wrong.
std::string checkEntry(std::ifstream& in, const CheckEntry& e, uint64_t cdStart, std::vector<uint8_t>& buf,
                       std::vector<uint8_t>& out)
{
    const std::string& name = e.name;
    std::vector<uint8_t> local, lname;
    if (!readAt(in, e.offset, 30, local) || get32(local.data()) != 0x04034b50)
        return name + ": no local header at its recorded offset " + std::to_string(e.offset);
    const uint16_t lNameLen = get16(local.data() + 26), lExtraLen = get16(local.data() + 28);
    if (!readAt(in, e.offset + 30, lNameLen, lname) ||
        std::string(reinterpret_cast<const char*>(lname.data()), lname.size()) != name)
        return name + ": its local header names another file";
    if (get16(local.data() + 8) != e.method)
        return name + ": its local header gives another compression method";
    if (e.method != 0 && e.method != 8)
        return name + ": compression method " + std::to_string(e.method) + " (only stored and deflate are written)";
    if (e.method == 0 && e.packedSize != e.size)
        return name + ": stored, but its packed and unpacked sizes differ";
    const uint64_t dataAt = e.offset + 30 + lNameLen + lExtraLen;
    if (dataAt + e.packedSize > cdStart)
        return name + ": its data runs into the central directory";

    constexpr size_t kPiece = size_t(4) << 20;
    buf.resize(kPiece);
    in.clear();
    in.seekg(static_cast<std::streamoff>(dataAt));
    uLong crc = crc32(0L, Z_NULL, 0);
    uint64_t left = e.packedSize, produced = 0;
    z_stream zs{};
    if (e.method == 8) {
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK)
            return name + ": cannot start inflating it";
        out.resize(kPiece);
    }
    int rc = Z_OK;
    std::string problem;
    while (left > 0 && problem.empty()) {
        const size_t n = static_cast<size_t>(std::min<uint64_t>(kPiece, left));
        in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(n));
        if (static_cast<size_t>(in.gcount()) != n) {
            problem = name + ": its data is cut short";
            break;
        }
        left -= n;
        if (e.method == 0) {
            crc = crc32(crc, buf.data(), static_cast<uInt>(n));
            produced += n;
            continue;
        }
        zs.next_in = buf.data();
        zs.avail_in = static_cast<uInt>(n);
        while (zs.avail_in > 0 && rc == Z_OK) {
            zs.next_out = out.data();
            zs.avail_out = static_cast<uInt>(out.size());
            rc = inflate(&zs, Z_NO_FLUSH);
            const size_t got = out.size() - zs.avail_out;
            crc = crc32(crc, out.data(), static_cast<uInt>(got));
            produced += got;
            if (rc == Z_BUF_ERROR)
                rc = Z_OK; // needs the next piece of input
            if (produced > e.size)
                break;
        }
        if (rc != Z_OK && rc != Z_STREAM_END)
            problem = name + ": its compressed data does not inflate to " + std::to_string(e.size) + " bytes";
    }
    if (e.method == 8) {
        // What is left in the stream after the last input (deflate can hold back output).
        while (problem.empty() && rc == Z_OK && produced <= e.size) {
            zs.next_out = out.data();
            zs.avail_out = static_cast<uInt>(out.size());
            rc = inflate(&zs, Z_FINISH);
            const size_t got = out.size() - zs.avail_out;
            crc = crc32(crc, out.data(), static_cast<uInt>(got));
            produced += got;
            if (got == 0 && rc != Z_STREAM_END)
                break;
        }
        inflateEnd(&zs);
        if (problem.empty() && (rc != Z_STREAM_END || produced != e.size))
            problem = name + ": its compressed data does not inflate to " + std::to_string(e.size) + " bytes";
    }
    if (!problem.empty())
        return problem;
    if (static_cast<uint32_t>(crc) != e.crc)
        return name + ": CRC-32 does not match (the data is damaged)";
    return {};
}

} // namespace

ZipCheck verifyZip(const std::filesystem::path& zip, size_t maxProblems)
{
    ZipCheck r;
    auto problem = [&](const std::string& p) {
        if (r.problems.size() < maxProblems)
            r.problems.push_back(p);
        else if (r.problems.size() == maxProblems)
            r.problems.push_back("... more problems not listed");
    };
    std::ifstream in(zip, std::ios::binary);
    if (!in) {
        problem("cannot open " + pathToUtf8(zip));
        return r;
    }
    in.seekg(0, std::ios::end);
    const uint64_t fileSize = static_cast<uint64_t>(in.tellg());
    // End of central directory: the last 22 bytes when there is no comment (this writer writes none), else
    // searched for in the last 64 KB.
    std::vector<uint8_t> tail;
    const uint64_t tailSize = std::min<uint64_t>(fileSize, 65557);
    if (tailSize < 22 || !readAt(in, fileSize - tailSize, static_cast<size_t>(tailSize), tail)) {
        problem("too short to be a zip archive");
        return r;
    }
    int64_t eocd = -1;
    for (int64_t i = int64_t(tail.size()) - 22; i >= 0; --i)
        if (get32(tail.data() + i) == 0x06054b50) {
            eocd = i;
            break;
        }
    if (eocd < 0) {
        problem("no end of central directory record: the archive is cut short or not a zip");
        return r;
    }
    const uint8_t* e = tail.data() + eocd;
    uint64_t count = get16(e + 10), cdSize = get32(e + 12), cdStart = get32(e + 16);
    if (count == 0xFFFF || cdSize == k32 || cdStart == k32) {
        // Zip64: the locator just before the end record names the zip64 end record.
        const uint64_t eocdAt = fileSize - tailSize + uint64_t(eocd);
        std::vector<uint8_t> loc, z;
        if (eocdAt < 20 || !readAt(in, eocdAt - 20, 20, loc) || get32(loc.data()) != 0x07064b50) {
            problem("zip64 end of central directory locator missing");
            return r;
        }
        const uint64_t z64 = get64(loc.data() + 8);
        if (!readAt(in, z64, 56, z) || get32(z.data()) != 0x06064b50) {
            problem("zip64 end of central directory record missing at its recorded offset");
            return r;
        }
        count = get64(z.data() + 32);
        cdSize = get64(z.data() + 40);
        cdStart = get64(z.data() + 48);
    }
    if (cdStart + cdSize > fileSize) {
        problem("the central directory lies past the end of the file (the archive is cut short)");
        return r;
    }
    std::vector<uint8_t> cd;
    if (!readAt(in, cdStart, static_cast<size_t>(cdSize), cd)) {
        problem("cannot read the central directory");
        return r;
    }
    // The central directory first, then the entries' data, several at a time (each reads its own part of the
    // file, in pieces: a package of 50 GB has archives of several GB in it).
    size_t at = 0;
    std::vector<CheckEntry> entries;
    entries.reserve(static_cast<size_t>(std::min<uint64_t>(count, 1u << 20)));
    for (uint64_t n = 0; n < count; ++n) {
        if (at + 46 > cd.size() || get32(cd.data() + at) != 0x02014b50) {
            problem("central directory entry " + std::to_string(n + 1) + " of " + std::to_string(count) +
                    " is missing or damaged");
            return r;
        }
        const uint8_t* c = cd.data() + at;
        CheckEntry e;
        e.method = get16(c + 10);
        e.crc = get32(c + 16);
        e.packedSize = get32(c + 20);
        e.size = get32(c + 24);
        const uint16_t nameLen = get16(c + 28), extraLen = get16(c + 30), commentLen = get16(c + 32);
        e.offset = get32(c + 42);
        if (at + 46 + nameLen + extraLen + commentLen > cd.size()) {
            problem("central directory entry " + std::to_string(n + 1) + " runs past the directory");
            return r;
        }
        e.name.assign(reinterpret_cast<const char*>(c + 46), nameLen);
        // Zip64 extra field: the 64-bit values, in order, for each field set to 0xFFFFFFFF.
        for (size_t x = 0; x + 4 <= extraLen;) {
            const uint8_t* f = c + 46 + nameLen + x;
            const uint16_t id = get16(f), len = get16(f + 2);
            if (id == 0x0001) {
                size_t k = 4;
                if (e.size == k32 && k + 8 <= 4u + len) { e.size = get64(f + k); k += 8; }
                if (e.packedSize == k32 && k + 8 <= 4u + len) { e.packedSize = get64(f + k); k += 8; }
                if (e.offset == k32 && k + 8 <= 4u + len) { e.offset = get64(f + k); k += 8; }
            }
            x += 4u + len;
        }
        at += 46u + nameLen + extraLen + commentLen;
        entries.push_back(std::move(e));
    }
    r.entries = entries.size();
    // Largest first, so no thread is left with one big archive at the end.
    std::vector<size_t> order(entries.size());
    for (size_t i = 0; i < order.size(); ++i)
        order[i] = i;
    std::stable_sort(order.begin(), order.end(),
                     [&](size_t a, size_t b) { return entries[a].packedSize > entries[b].packedSize; });
    std::vector<std::string> found(entries.size());
    std::atomic<size_t> next{0};
    std::atomic<uint64_t> bytes{0};
    auto worker = [&] {
        std::ifstream file(zip, std::ios::binary);
        std::vector<uint8_t> buf, out;
        for (size_t k = next++; k < order.size(); k = next++) {
            const auto& e = entries[order[k]];
            if (!file)
                found[order[k]] = e.name + ": cannot open the archive to read it";
            else if ((found[order[k]] = checkEntry(file, e, cdStart, buf, out)).empty())
                bytes += e.size;
        }
    };
    const unsigned threads = std::clamp(std::thread::hardware_concurrency(), 1u, 4u);
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < std::min<size_t>(threads, entries.size()); ++t)
        pool.emplace_back(worker);
    worker();
    for (auto& t : pool)
        t.join();
    r.bytes = bytes;
    for (const auto& f : found) // in the archive's order
        if (!f.empty())
            problem(f);
    if (at != cd.size())
        problem("the central directory holds more than its " + std::to_string(count) + " entries");
    return r;
}

} // namespace fo4mx
