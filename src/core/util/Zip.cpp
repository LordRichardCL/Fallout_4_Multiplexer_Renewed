#include "util/Zip.hpp"

#include "util/Binary.hpp"
#include "util/Text.hpp"

#include <algorithm>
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

// Raw deflate (no zlib header), as zip entries hold it; empty and false when the data does not inflate to
// exactly `size` bytes.
bool rawInflate(const std::vector<uint8_t>& in, uint64_t size, std::vector<uint8_t>& out)
{
    out.assign(static_cast<size_t>(size), 0);
    z_stream zs{};
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK)
        return false;
    size_t inAt = 0, outAt = 0;
    int rc = Z_OK;
    while (rc == Z_OK) {
        if (zs.avail_in == 0 && inAt < in.size()) {
            const size_t n = std::min(kZlibPiece, in.size() - inAt);
            zs.next_in = const_cast<Bytef*>(in.data() + inAt);
            zs.avail_in = static_cast<uInt>(n);
            inAt += n;
        }
        if (zs.avail_out == 0) {
            if (outAt >= out.size())
                break; // more data than recorded
            const size_t n = std::min(kZlibPiece, out.size() - outAt);
            zs.next_out = out.data() + outAt;
            zs.avail_out = static_cast<uInt>(n);
            outAt += n;
        }
        rc = inflate(&zs, Z_NO_FLUSH);
        if (rc == Z_BUF_ERROR && zs.avail_in == 0 && inAt >= in.size())
            break; // the data ends before the stream does
        if (rc == Z_BUF_ERROR)
            rc = Z_OK; // needs the next piece of input or output
    }
    const uint64_t produced = zs.total_out;
    inflateEnd(&zs);
    return rc == Z_STREAM_END && produced == size;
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
    size_t at = 0;
    std::vector<uint8_t> local, packed, data;
    for (uint64_t n = 0; n < count; ++n) {
        if (at + 46 > cd.size() || get32(cd.data() + at) != 0x02014b50) {
            problem("central directory entry " + std::to_string(n + 1) + " of " + std::to_string(count) +
                    " is missing or damaged");
            return r;
        }
        const uint8_t* c = cd.data() + at;
        const uint16_t method = get16(c + 10);
        const uint32_t crc = get32(c + 16);
        uint64_t packedSize = get32(c + 20), size = get32(c + 24);
        const uint16_t nameLen = get16(c + 28), extraLen = get16(c + 30), commentLen = get16(c + 32);
        uint64_t offset = get32(c + 42);
        if (at + 46 + nameLen + extraLen + commentLen > cd.size()) {
            problem("central directory entry " + std::to_string(n + 1) + " runs past the directory");
            return r;
        }
        const std::string name(reinterpret_cast<const char*>(c + 46), nameLen);
        // Zip64 extra field: the 64-bit values, in order, for each field set to 0xFFFFFFFF.
        for (size_t x = 0; x + 4 <= extraLen;) {
            const uint8_t* f = c + 46 + nameLen + x;
            const uint16_t id = get16(f), len = get16(f + 2);
            if (id == 0x0001) {
                size_t k = 4;
                if (size == k32 && k + 8 <= 4u + len) { size = get64(f + k); k += 8; }
                if (packedSize == k32 && k + 8 <= 4u + len) { packedSize = get64(f + k); k += 8; }
                if (offset == k32 && k + 8 <= 4u + len) { offset = get64(f + k); k += 8; }
            }
            x += 4u + len;
        }
        at += 46u + nameLen + extraLen + commentLen;
        ++r.entries;
        if (!readAt(in, offset, 30, local) || get32(local.data()) != 0x04034b50) {
            problem(name + ": no local header at its recorded offset " + std::to_string(offset));
            continue;
        }
        const uint16_t lNameLen = get16(local.data() + 26), lExtraLen = get16(local.data() + 28);
        std::vector<uint8_t> lname;
        if (!readAt(in, offset + 30, lNameLen, lname) ||
            std::string(reinterpret_cast<const char*>(lname.data()), lname.size()) != name) {
            problem(name + ": its local header names another file");
            continue;
        }
        if (get16(local.data() + 8) != method) {
            problem(name + ": its local header gives another compression method");
            continue;
        }
        if (method != 0 && method != 8) {
            problem(name + ": compression method " + std::to_string(method) + " (only stored and deflate are written)");
            continue;
        }
        if (method == 0 && packedSize != size) {
            problem(name + ": stored, but its packed and unpacked sizes differ");
            continue;
        }
        const uint64_t dataAt = offset + 30 + lNameLen + lExtraLen;
        if (dataAt + packedSize > cdStart) {
            problem(name + ": its data runs into the central directory");
            continue;
        }
        if (!readAt(in, dataAt, static_cast<size_t>(packedSize), packed)) {
            problem(name + ": its data is cut short");
            continue;
        }
        if (method == 8) {
            if (!rawInflate(packed, size, data)) {
                problem(name + ": its compressed data does not inflate to " + std::to_string(size) + " bytes");
                continue;
            }
        } else {
            data.swap(packed);
        }
        if (crcOf(data) != crc) {
            problem(name + ": CRC-32 does not match (the data is damaged)");
            continue;
        }
        r.bytes += size;
    }
    if (at != cd.size())
        problem("the central directory holds more than its " + std::to_string(count) + " entries");
    return r;
}

} // namespace fo4mx
