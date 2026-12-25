/*******************************************************************************
 Infomap software package for multi-level network clustering
 Copyright (c) 2013, 2014 Daniel Edler, Anton Holmgren, Martin Rosvall

 This file is part of the Infomap software package.
 See file LICENSE_GPLv3.txt for full license details.
 For more information, see <http://www.mapequation.org>
 ******************************************************************************/

#ifndef INPUT_FILE_H_
#define INPUT_FILE_H_

#include <istream>
#include <memory>
#include <string>

namespace infomap {

// Identity of one input file: path as given, size, mtime, and a hash of the
// whole content (XXH64, one streaming pass). Empty when no file is known
// (an in-memory network built through the bindings).
struct InputIdentity {
  std::string path;
  unsigned long long size = 0;
  long long mtime = 0;
  std::string hash;

  bool known() const { return !hash.empty(); }
};

/**
 * An input file that is opened once and hashed as it is read.
 *
 * A path cannot be assumed to give the same bytes twice: a pipe is empty after
 * the first read, and /dev/stdin can share its position between opens. Everything
 * a reader needs from a file (its format, its content, its identity) therefore
 * comes from one InputFile, never from opening the path again.
 */
class InputFile {
public:
  explicit InputFile(const std::string& path);
  ~InputFile();
  InputFile(const InputFile&) = delete;
  InputFile& operator=(const InputFile&) = delete;

  const std::string& path() const noexcept;
  std::istream& stream() noexcept;

  // The first byte that is not whitespace, or 0 if there is none. Consumes
  // nothing. Call it before reading from stream().
  char firstNonBlank();

  // Call before the first read if rewind() will follow. Input that cannot seek
  // is held in memory from here on.
  void allowRewind();
  void rewind();

  // Reads whatever is left, and returns the identity of the bytes that were read.
  InputIdentity identity();

private:
  class Buffer;
  std::unique_ptr<Buffer> m_buffer;
  std::istream m_stream;
};

} // namespace infomap

#endif // INPUT_FILE_H_
