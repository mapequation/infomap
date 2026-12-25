/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "InputFile.h"
#include "../utils/format.h"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <streambuf>
#include <sys/stat.h>
#include <vector>

namespace infomap {

namespace {

  // XXH64 (seed 0), the 64-bit xxHash: https://github.com/Cyan4973/xxHash
  // It consumes the input eight bytes at a time in four independent lanes, where
  // byte-at-a-time FNV-1a cost about 7.5 instructions per input byte. The
  // value is the one `xxhsum -H64` prints for the same file.
  constexpr std::uint64_t XXH_PRIME1 = 11400714785074694791ull;
  constexpr std::uint64_t XXH_PRIME2 = 14029467366897019727ull;
  constexpr std::uint64_t XXH_PRIME3 = 1609587929392839161ull;
  constexpr std::uint64_t XXH_PRIME4 = 9650029242287828579ull;
  constexpr std::uint64_t XXH_PRIME5 = 2870177450012600261ull;
  constexpr std::size_t XXH_STRIPE = 32;

  inline std::uint64_t rotl64(std::uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }

  // Little-endian on every host; compilers fold this into a single load.
  inline std::uint64_t readLE64(const unsigned char* p)
  {
    std::uint64_t v = 0;
    for (int i = 7; i >= 0; --i)
      v = (v << 8) | p[i];
    return v;
  }

  inline std::uint32_t readLE32(const unsigned char* p)
  {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) | (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
  }

  inline std::uint64_t xxhRound(std::uint64_t acc, std::uint64_t input)
  {
    acc += input * XXH_PRIME2;
    acc = rotl64(acc, 31);
    return acc * XXH_PRIME1;
  }

  inline std::uint64_t xxhMergeRound(std::uint64_t acc, std::uint64_t val)
  {
    acc ^= xxhRound(0, val);
    return acc * XXH_PRIME1 + XXH_PRIME4;
  }

  class Xxh64 {
  public:
    // Whole stripes only; the caller passes any remainder to finish().
    void stripes(const unsigned char* p, std::size_t size)
    {
      for (const auto* end = p + size; p != end; p += XXH_STRIPE) {
        m_v1 = xxhRound(m_v1, readLE64(p));
        m_v2 = xxhRound(m_v2, readLE64(p + 8));
        m_v3 = xxhRound(m_v3, readLE64(p + 16));
        m_v4 = xxhRound(m_v4, readLE64(p + 24));
      }
      m_length += size;
    }

    std::uint64_t finish(const unsigned char* p, std::size_t size) const
    {
      std::uint64_t h;
      if (m_length >= XXH_STRIPE) {
        h = rotl64(m_v1, 1) + rotl64(m_v2, 7) + rotl64(m_v3, 12) + rotl64(m_v4, 18);
        h = xxhMergeRound(h, m_v1);
        h = xxhMergeRound(h, m_v2);
        h = xxhMergeRound(h, m_v3);
        h = xxhMergeRound(h, m_v4);
      } else {
        h = XXH_PRIME5;
      }
      h += m_length + size;

      for (; size >= 8; p += 8, size -= 8)
        h = rotl64(h ^ xxhRound(0, readLE64(p)), 27) * XXH_PRIME1 + XXH_PRIME4;
      if (size >= 4) {
        h = rotl64(h ^ (readLE32(p) * XXH_PRIME1), 23) * XXH_PRIME2 + XXH_PRIME3;
        p += 4;
        size -= 4;
      }
      for (; size > 0; ++p, --size)
        h = rotl64(h ^ (*p * XXH_PRIME5), 11) * XXH_PRIME1;

      h ^= h >> 33;
      h *= XXH_PRIME2;
      h ^= h >> 29;
      h *= XXH_PRIME3;
      h ^= h >> 32;
      return h;
    }

  private:
    std::uint64_t m_v1 = XXH_PRIME1 + XXH_PRIME2;
    std::uint64_t m_v2 = XXH_PRIME2;
    std::uint64_t m_v3 = 0;
    std::uint64_t m_v4 = 0 - XXH_PRIME1;
    std::uint64_t m_length = 0;
  };

  // A multiple of the stripe size, so only the last chunk leaves a remainder.
  constexpr std::size_t CHUNK_SIZE = 65536;
  static_assert(CHUNK_SIZE % XXH_STRIPE == 0, "chunks must hold whole stripes");

  bool isBlankByte(char c)
  {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
  }

  std::FILE* openForReading(const std::string& path)
  {
    // A signal can interrupt the open while it blocks, as on a FIFO nobody writes to
    // yet, when its handler was installed without SA_RESTART. That is not a missing
    // file: open again, as SA_RESTART would.
    std::FILE* file = nullptr;
    do {
      errno = 0;
      file = std::fopen(path.c_str(), "rb");
    } while (file == nullptr && errno == EINTR);
    if (file == nullptr)
      throw std::runtime_error(fmt::format(FMT_STRING("Cannot open file '{}'. Check that the path points to a file and that you have read permissions."), path));
    return file;
  }

} // namespace

class InputFile::Buffer : public std::streambuf {
public:
  explicit Buffer(const std::string& path)
      : m_path(path), m_file(openForReading(path), &std::fclose)
  {
    // The chunks below are the only buffer.
    std::setvbuf(m_file.get(), nullptr, _IONBF, 0);
    m_start = std::ftell(m_file.get());
    struct stat info;
    if (stat(path.c_str(), &info) == 0)
      m_mtime = static_cast<long long>(info.st_mtime);
  }

  const std::string& path() const noexcept { return m_path; }

  char firstNonBlank()
  {
    std::size_t pos = 0;
    do {
      for (; pos < m_data.size(); ++pos) {
        if (!isBlankByte(m_data[pos]))
          return m_data[pos];
      }
    } while (load(true));
    return 0;
  }

  void allowRewind() { m_keepAll = m_start < 0; }

  void rewind()
  {
    checkRead();
    if (!m_droppedData) {
      setg(m_data.data(), m_data.data(), m_data.data() + m_data.size());
      return;
    }
    std::clearerr(m_file.get());
    if (m_start < 0 || std::fseek(m_file.get(), m_start, SEEK_SET) != 0)
      throw std::runtime_error(fmt::format(FMT_STRING("Cannot read input file '{}' a second time."), m_path));
    m_data.clear();
    setg(nullptr, nullptr, nullptr);
    m_hasher = Xxh64();
    m_loaded = 0;
    m_atEnd = false;
    m_droppedData = false;
    m_heldReturn = false;
  }

  InputIdentity identity()
  {
    while (load(m_keepAll)) {}
    checkRead();
    std::ostringstream hash;
    hash << std::hex << std::setw(16) << std::setfill('0') << m_hash;
    InputIdentity identity;
    identity.path = m_path;
    identity.size = m_loaded;
    identity.mtime = m_mtime;
    identity.hash = hash.str();
    return identity;
  }

protected:
  int_type underflow() override
  {
    while (gptr() == egptr()) {
      if (!load(m_keepAll))
        return traits_type::eof();
    }
    return traits_type::to_int_type(*gptr());
  }

private:
  // Reads and hashes the next chunk. It replaces the bytes already read, or
  // follows them if `append`. Returns false at the end of the input; a true return can
  // come without new bytes, when all there was is a "\r" held back for the next chunk.
  bool load(bool append)
  {
    if (m_atEnd)
      return false;
    const auto consumed = append ? gptr() - eback() : 0;
    const auto offset = append ? m_data.size() : 0;
    m_droppedData = m_droppedData || (!append && m_loaded > 0);
    m_data.resize(offset + CHUNK_SIZE);
    std::size_t got = 0;
    while (got < CHUNK_SIZE) {
      errno = 0;
      got += std::fread(m_data.data() + offset + got, 1, CHUNK_SIZE - got, m_file.get());
      if (got == CHUNK_SIZE || std::feof(m_file.get()) || errno != EINTR)
        break;
      std::clearerr(m_file.get());
    }
    m_data.resize(offset + got);
    m_loaded += got;

    const auto* bytes = reinterpret_cast<const unsigned char*>(m_data.data() + offset);
    const auto whole = got - got % XXH_STRIPE;
    m_hasher.stripes(bytes, whole);
    if (got < CHUNK_SIZE) {
      // A short read is the end of the input or an I/O error, and the two must not
      // be confused. A stream swallows an exception thrown here, so checkRead()
      // reports the error.
      m_atEnd = true;
      m_readFailed = std::ferror(m_file.get()) != 0;
    }
    if (m_atEnd)
      m_hash = m_hasher.finish(bytes + whole, got - whole);

    // Editors on Windows mark a UTF-8 file with three bytes that are not part of
    // the text. Left in place they glue onto the first id or heading of the file.
    const bool firstChunk = m_loaded == got;
    if (firstChunk && got >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
      m_data.erase(m_data.begin() + static_cast<std::ptrdiff_t>(offset), m_data.begin() + static_cast<std::ptrdiff_t>(offset) + 3);

    translateLineEndings(offset);
    setg(m_data.data(), m_data.data() + consumed, m_data.data() + m_data.size());
    return !m_atEnd || m_data.size() > offset;
  }

  // Turns the line endings of Windows ("\r\n") and of old Mac files ("\r") into "\n"
  // from `offset` on. The readers split lines at "\n" and take "\r" as a blank, so
  // a file with "\r" alone was one long line to them. A "\r" that ends the chunk is
  // held back until the next one shows whether a "\n" follows it.
  void translateLineEndings(std::size_t offset)
  {
    if (!m_heldReturn && std::memchr(m_data.data() + offset, '\r', m_data.size() - offset) == nullptr)
      return;
    if (m_heldReturn)
      m_data.insert(m_data.begin() + static_cast<std::ptrdiff_t>(offset), '\r');
    m_heldReturn = false;
    auto out = offset;
    for (auto in = offset; in < m_data.size(); ++in) {
      if (m_data[in] == '\r') {
        const bool last = in + 1 == m_data.size();
        if (last && !m_atEnd) {
          m_heldReturn = true;
          break;
        }
        if (last || m_data[in + 1] != '\n')
          m_data[out++] = '\n';
        continue;
      }
      m_data[out++] = m_data[in];
    }
    m_data.resize(out);
  }

  void checkRead() const
  {
    if (m_readFailed)
      throw std::runtime_error(fmt::format(FMT_STRING("Cannot read input file '{}': the read failed partway through."), m_path));
  }

  std::string m_path;
  std::unique_ptr<std::FILE, int (*)(std::FILE*)> m_file;
  std::vector<char> m_data;
  Xxh64 m_hasher;
  std::uint64_t m_hash = 0;
  unsigned long long m_loaded = 0;
  long long m_mtime = 0;
  long m_start = -1; // -1 if the input cannot seek
  bool m_keepAll = false;
  bool m_atEnd = false;
  bool m_droppedData = false; // m_data no longer starts at the start of the input
  bool m_heldReturn = false;
  bool m_readFailed = false;
};

InputFile::InputFile(const std::string& path)
    : m_buffer(new Buffer(path)), m_stream(m_buffer.get())
{
}

InputFile::~InputFile() = default;

const std::string& InputFile::path() const noexcept { return m_buffer->path(); }

std::istream& InputFile::stream() noexcept { return m_stream; }

char InputFile::firstNonBlank() { return m_buffer->firstNonBlank(); }

void InputFile::allowRewind() { m_buffer->allowRewind(); }

void InputFile::rewind()
{
  m_buffer->rewind();
  m_stream.clear();
}

InputIdentity InputFile::identity() { return m_buffer->identity(); }

} // namespace infomap
