/* src/util/util_file.cpp of DXVK 3.1.1 (github.com/doitsujin/dxvk), CHANGED for the PS5: the console's folders, and appended data is gathered in memory
 * and written when the file is flushed.
 * Copyright (c) 2017 Philip Rebohle
 * Copyright (c) 2019 Joshua Ashton
 * Copyright (c) 2019 Robin Kertels
 * Copyright (c) 2023 Jeffrey Ellison
 * zlib/libpng license: the text is in THIRD-PARTY-NOTICES.md. */
#include <cstring>
#include <fstream>
#include <vector>

#include "com/com_include.h"

#include "log/log.h"

#include "util_file.h"
#include "util_string.h"

namespace dxvk::util {

#ifdef _WIN32
  class Win32File : public FileIface {

  public:

    Win32File(const std::string& path, FileFlags flags)
    : m_flags(flags) {
      DWORD access = 0u;
      DWORD share = 0u;
      DWORD mode = 0u;

      if (flags.test(FileFlag::AllowRead)) {
        access |= GENERIC_READ;
        share |= FILE_SHARE_READ;
        mode = OPEN_EXISTING;
      }

      if (flags.test(FileFlag::AllowWrite)) {
        access |= GENERIC_WRITE;
        share |= FILE_SHARE_WRITE;
        mode = OPEN_EXISTING;

        if (flags.test(FileFlag::Truncate))
          mode = CREATE_ALWAYS;
      }

      if (flags.test(FileFlag::Exclusive))
        share = 0u;

      std::array<WCHAR, MAX_PATH + 1u> pathCvt;

      size_t len = str::transcodeString(
        pathCvt.data(), pathCvt.size(),
        path.data(), path.size());

      pathCvt[len] = '\0';

      m_file = CreateFileW(pathCvt.data(),
        access, share, nullptr, mode, FILE_ATTRIBUTE_NORMAL, nullptr);

      if (!m_file)
        m_file = INVALID_HANDLE_VALUE;
    }

    ~Win32File() {
      CloseHandle(m_file);
    }

    bool read(size_t offset, size_t size, void* data) {
      if (!seek(offset, FILE_BEGIN))
        return false;

      return read(size, data);
    }

    bool write(size_t offset, size_t size, const void* data) {
      if (!seek(offset, FILE_BEGIN))
        return false;

      return write(size, data);
    }

    bool append(size_t size, const void* data) {
      if (!seek(0, FILE_END))
        return false;

      return write(size, data);
    }

    size_t size() {
      if (m_file == INVALID_HANDLE_VALUE)
        return 0u;

      LARGE_INTEGER size = { };

      if (!GetFileSizeEx(m_file, &size))
        return 0u;

      return size.QuadPart;
    }

    bool status() const {
      return m_file != INVALID_HANDLE_VALUE;
    }

    bool flush() {
      return FlushFileBuffers(m_file);
    }

  private:

    FileFlags m_flags = { };
    HANDLE    m_file  = INVALID_HANDLE_VALUE;

    bool seek(size_t offset, DWORD method) {
      if (!m_file)
        return false;

      LARGE_INTEGER address = { };
      address.QuadPart = offset;

      return SetFilePointerEx(m_file, address, nullptr, method);
    }

    bool read(size_t size, void* data) {
      auto buffer = reinterpret_cast<char*>(data);

      while (size) {
        DWORD read = 0u;

        if (!ReadFile(m_file, buffer, size, &read, nullptr) || !read)
          return false;

        buffer += read;
        size -= read;
      }

      return true;
    }

    bool write(size_t size, const void* data) {
      auto buffer = reinterpret_cast<const char*>(data);

      while (size) {
        DWORD written = 0u;

        if (!WriteFile(m_file, buffer, size, &written, nullptr) || !written)
          return false;

        buffer += written;
        size -= written;
      }

      return true;
    }

  };

  using FileImpl = Win32File;
#else

  class StlFile : public FileIface {

  public:

    StlFile(const std::string& path, FileFlags flags)
    : m_flags(flags), m_buffer(WindowSize) {
      m_file.rdbuf()->pubsetbuf(m_buffer.data(), m_buffer.size());
      std::ios_base::openmode mode = std::ios_base::binary;

      if (flags.test(FileFlag::AllowRead))
        mode |= std::ios_base::in;

      if (flags.test(FileFlag::AllowWrite))
        mode |= std::ios_base::out;

      if (flags.test(FileFlag::Truncate))
        mode |= std::ios_base::trunc;

      m_file.open(path, mode);
    }

    ~StlFile() {
      writePending();
    }

    bool read(size_t offset, size_t size, void* data) {
      if (!status())
        return false;

      // Small reads come from a window of the file kept here: the shader cache reads its look-up
      // table and each shader's metadata a field at a time, and every seek dropped the stream's
      // buffer - a system call for every few bytes (the PS4: most of a cached shader's load).
      if (offset >= m_windowOffset && offset + size <= m_windowOffset + m_window.size()) {
        std::memcpy(data, m_window.data() + (offset - m_windowOffset), size);
        return true;
      }

      if (!m_file.seekg(offset, std::ios_base::beg))
        return false;

      if (size >= WindowSize)
        return bool(m_file.read(reinterpret_cast<char*>(data), size));

      m_window.resize(WindowSize);
      m_file.read(reinterpret_cast<char*>(m_window.data()), WindowSize);
      size_t got = size_t(m_file.gcount());
      m_window.resize(got);
      m_windowOffset = offset;

      if (got < size) {
        // past the end, as a read of the stream itself would be: failed from now on
        m_window.clear();
        return false;
      }

      if (got < WindowSize)
        m_file.clear();   // (the end of the file inside the window: not this read's failure)

      std::memcpy(data, m_window.data(), size);
      return true;
    }

    bool write(size_t offset, size_t size, const void* data) {
      if (!status())
        return false;

      if (!writePending())
        return false;

      m_window.clear();
      m_sized = false;

      if (!m_file.seekp(offset, std::ios_base::beg))
        return false;

      return bool(m_file.write(reinterpret_cast<const char*>(data), size));
    }

    bool append(size_t size, const void* data) {
      if (!status())
        return false;

      if (!m_sized) {
        m_end = fileSize();
        m_sized = status();
      }

      auto bytes = reinterpret_cast<const char*>(data);
      m_pending.insert(m_pending.end(), bytes, bytes + size);
      return m_pending.size() < MaxPending || writePending();
    }

    size_t size() {
      return (m_sized ? m_end : fileSize()) + m_pending.size();
    }

    size_t fileSize() {
      if (status()) {
        if (m_flags.test(FileFlag::AllowWrite)) {
          if (m_file.seekp(0, std::ios_base::end))
            return size_t(m_file.tellp());
        } else {
          if (m_file.seekg(0, std::ios_base::end))
            return size_t(m_file.tellg());
        }
      }

      return 0u;
    }

    bool status() const {
      return m_file.is_open() && m_file;
    }

    bool flush() {
      if (!status())
        return false;

      if (!writePending())
        return false;

      m_file.flush();
      return status();
    }

  private:

    static constexpr size_t WindowSize = 64u << 10;
    static constexpr size_t MaxPending = 8u << 20;

    // Appended, not yet written: size() counts it, read() does not see it until flush().
    bool writePending() {
      if (m_pending.empty())
        return true;

      m_window.clear();

      if (!m_file.seekp(0, std::ios_base::end)
       || !m_file.write(m_pending.data(), m_pending.size()))
        return false;

      m_end += m_pending.size();
      m_pending.clear();
      return true;
    }

    FileFlags     m_flags = { };
    std::vector<char> m_buffer;   // (before m_file, which uses it until closed)
    std::fstream  m_file;
    std::vector<char> m_pending;
    size_t        m_end = 0u;
    bool          m_sized = false;

    std::vector<uint8_t> m_window;
    size_t        m_windowOffset = 0u;

  };

  using FileImpl = StlFile;
#endif

  FileIface::~FileIface() {

  }


  File::File() {

  }

  File::File(const std::string& path, FileFlags flags)
  : m_impl(new FileImpl(path, flags)) {

  }

  File::File(File&& other)
  : m_impl(std::move(other.m_impl)) {

  }

  File& File::operator = (File&& other) {
    if (&other != this) {
      m_impl = nullptr;
      m_impl = std::move(other.m_impl);
    }

    return *this;
  }

  File::~File() {

  }

  bool File::open(const std::string& path, FileFlags flags) {
    m_impl = nullptr;
    m_impl = new FileImpl(path, flags);
    return m_impl->status();
  }

  bool File::read(size_t offset, size_t size, void* data) {
    return m_impl && m_impl->read(offset, size, data);
  }

  bool File::write(size_t offset, size_t size, const void* data) {
    return m_impl && m_impl->write(offset, size, data);
  }

  bool File::append(size_t size, const void* data) {
    return m_impl && m_impl->append(size, data);
  }

  size_t File::size() {
    if (!m_impl)
      return 0u;

    return m_impl->size();
  }

  bool File::flush() {
    return m_impl && m_impl->flush();
  }

  File::operator bool () const {
    return m_impl && m_impl->status();
  }

}
