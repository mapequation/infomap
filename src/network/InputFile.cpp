/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#include "InputFile.h"
#include "../utils/Xxh64.h"
#include "../utils/convert.h"
#include "../utils/format.h"

#include <algorithm>
#include <array>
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

  // A multiple of the stripe size, so only the last chunk leaves a remainder.
  constexpr std::size_t CHUNK_SIZE = 65536;
  static_assert(CHUNK_SIZE % Xxh64::stripeSize == 0, "chunks must hold whole stripes");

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
      const auto next = std::find_if_not(m_data.begin() + static_cast<std::ptrdiff_t>(pos), m_data.end(), [](char c) { return text::isBlank(c); });
      if (next != m_data.end())
        return *next;
      pos = m_data.size();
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
    readChunk(offset);
    hashChunk(offset);
    if (m_loaded == m_data.size() - offset)
      removeByteOrderMark(offset);
    translateLineEndings(offset);
    setg(m_data.data(), m_data.data() + consumed, m_data.data() + m_data.size());
    return !m_atEnd || m_data.size() > offset;
  }

  // Reads the next chunk into m_data from `offset` on
  void readChunk(std::size_t offset)
  {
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
    if (got < CHUNK_SIZE) {
      // A short read is the end of the input or an I/O error, and the two must not
      // be confused. A stream swallows an exception thrown here, so checkRead()
      // reports the error.
      m_atEnd = true;
      m_readFailed = std::ferror(m_file.get()) != 0;
    }
  }

  void hashChunk(std::size_t offset)
  {
    const auto* bytes = reinterpret_cast<const unsigned char*>(m_data.data() + offset);
    const auto size = m_data.size() - offset;
    const auto whole = size - size % Xxh64::stripeSize;
    m_hasher.stripes(bytes, whole);
    if (m_atEnd)
      m_hash = m_hasher.finish(bytes + whole, size - whole);
  }

  // Editors on Windows mark a UTF-8 file with three bytes that are not part of
  // the text. Left in place they glue onto the first id or heading of the file.
  void removeByteOrderMark(std::size_t offset)
  {
    constexpr std::array<char, 3> mark = { '\xEF', '\xBB', '\xBF' };
    const auto first = m_data.begin() + static_cast<std::ptrdiff_t>(offset);
    if (m_data.size() - offset >= mark.size() && std::equal(mark.begin(), mark.end(), first))
      m_data.erase(first, first + static_cast<std::ptrdiff_t>(mark.size()));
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
  // A stream takes an exception as the end of the input. Without memory for the next line, the run
  // would go on with a part of the network.
  m_stream.exceptions(std::ios_base::badbit);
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
