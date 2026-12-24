#include "AudioFileWriter.h"

#include <algorithm>
#include <limits>

#if JUCE_WINDOWS
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#else
 #include <cerrno>
 #include <cstring>
 #include <fcntl.h>
 #if JUCE_LINUX
  #include <stdio.h>
 #else
  #include <sys/stdio.h>
 #endif
 #include <unistd.h>
#endif

namespace mode3
{
#if JUCE_WINDOWS
namespace
{
juce::String nativePath(const juce::File& file)
{
    const auto path = file.getFullPathName();
    if (path.startsWith("\\\\?\\"))
        return path;
    if (path.startsWith("\\\\"))
        return "\\\\?\\UNC\\" + path.substring(2);
    return "\\\\?\\" + path;
}

juce::String windowsError(std::uint32_t error)
{
    wchar_t message[512]{};
    const auto length = ::FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                         nullptr, error, 0, message, 512, nullptr);
    return length != 0 ? juce::String(message, static_cast<std::size_t>(length)).trim()
                       : "Windows file error " + juce::String(static_cast<juce::int64>(error));
}
}
#endif

AudioFileHandle::AudioFileHandle(const juce::File& file)
{
#if JUCE_WINDOWS
    const auto path = nativePath(file);
    const auto openedHandle = ::CreateFileW(path.toWideCharPointer(), GENERIC_WRITE, 0,
                                            nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (openedHandle == INVALID_HANDLE_VALUE)
        error = ::GetLastError();
    else
        handle = openedHandle;
#else
    descriptor = ::open(file.getFullPathName().toRawUTF8(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (descriptor < 0)
        error = errno;
#endif
}

AudioFileHandle::~AudioFileHandle() { close(); }

bool AudioFileHandle::opened() const noexcept
{
#if JUCE_WINDOWS
    return handle != nullptr;
#else
    return descriptor >= 0;
#endif
}

juce::String AudioFileHandle::errorText() const
{
#if JUCE_WINDOWS
    return windowsError(error);
#else
    return juce::String(std::strerror(error));
#endif
}

bool AudioFileHandle::write(const void* data, std::size_t bytes)
{
    if (!good())
        return false;
    const auto* next = static_cast<const char*>(data);
    while (bytes > 0)
    {
#if JUCE_WINDOWS
        const auto chunk = static_cast<DWORD>(std::min(bytes, static_cast<std::size_t>(std::numeric_limits<DWORD>::max())));
        DWORD written{};
        if (!::WriteFile(handle, next, chunk, &written, nullptr))
        {
            error = ::GetLastError();
            return false;
        }
        if (written == 0)
        {
            error = ERROR_WRITE_FAULT;
            return false;
        }
#else
        const auto chunk = std::min(bytes, static_cast<std::size_t>(std::numeric_limits<ssize_t>::max()));
        const auto written = ::write(descriptor, next, chunk);
        if (written < 0 && errno == EINTR)
            continue;
        if (written <= 0)
        {
            error = written < 0 ? errno : EIO;
            return false;
        }
#endif
        bytes -= static_cast<std::size_t>(written);
        next += written;
    }
    return true;
}

juce::int64 AudioFileHandle::position()
{
    if (!good())
        return -1;
#if JUCE_WINDOWS
    LARGE_INTEGER distance{}, result{};
    if (!::SetFilePointerEx(handle, distance, &result, FILE_CURRENT))
    {
        error = ::GetLastError();
        return -1;
    }
    return result.QuadPart;
#else
    const auto result = ::lseek(descriptor, 0, SEEK_CUR);
    if (result < 0)
        error = errno;
    return static_cast<juce::int64>(result);
#endif
}

bool AudioFileHandle::seek(juce::int64 offset)
{
    if (!good() || offset < 0)
        return false;
#if JUCE_WINDOWS
    LARGE_INTEGER distance{};
    distance.QuadPart = offset;
    if (::SetFilePointerEx(handle, distance, nullptr, FILE_BEGIN))
        return true;
    error = ::GetLastError();
#else
    if (::lseek(descriptor, static_cast<off_t>(offset), SEEK_SET) >= 0)
        return true;
    error = errno;
#endif
    return false;
}

void AudioFileHandle::flush()
{
    if (!good())
        return;
#if JUCE_WINDOWS
    if (!::FlushFileBuffers(handle))
        error = ::GetLastError();
#else
    while (::fsync(descriptor) != 0)
    {
        if (errno == EINTR)
            continue;
        error = errno;
        break;
    }
#endif
}

void AudioFileHandle::close()
{
    if (!opened())
        return;
#if JUCE_WINDOWS
    if (!::CloseHandle(handle) && good())
        error = ::GetLastError();
    handle = nullptr;
#else
    if (::close(descriptor) != 0 && good())
        error = errno;
    descriptor = -1;
#endif
}

juce::Result publishAudioFile(const juce::File& partial, const juce::File& completed)
{
#if JUCE_WINDOWS
    const auto source = nativePath(partial), destination = nativePath(completed);
    // Omitting REPLACE_EXISTING preserves any existing destination; omitting
    // COPY_ALLOWED prevents publication from becoming a non-atomic copy.
    if (::MoveFileExW(source.toWideCharPointer(), destination.toWideCharPointer(), MOVEFILE_WRITE_THROUGH))
        return juce::Result::ok();
    return juce::Result::fail(windowsError(::GetLastError()));
#elif JUCE_LINUX
    // Publish in the same directory without replacing a competing writer's file.
    if (::renameat2(AT_FDCWD, partial.getFullPathName().toRawUTF8(),
                    AT_FDCWD, completed.getFullPathName().toRawUTF8(), RENAME_NOREPLACE) == 0)
        return juce::Result::ok();
    return juce::Result::fail(juce::String(std::strerror(errno)));
#else
    if (::renamex_np(partial.getFullPathName().toRawUTF8(),
                     completed.getFullPathName().toRawUTF8(), RENAME_EXCL) == 0)
        return juce::Result::ok();
    return juce::Result::fail(juce::String(std::strerror(errno)));
#endif
}
}
