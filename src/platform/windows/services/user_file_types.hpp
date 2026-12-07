#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace helengine::windows {
/// Mirrors the portable failure categories without depending on generated objects on the worker.
enum class UserFileNativeError { None,Unavailable,InvalidPath,NotFound,AccessDenied,SymbolicLink,TooLarge,TooManyEntries,Busy,IoError,InvalidLimit,Conflict,InvalidPayload,Canceled };
/// Identifies filesystem objects without following symbolic links.
enum class UserFileNativeKind { File,Directory,SymbolicLink,Other };
/// Retains UTF-8 metadata entirely in native memory until consumed by the initiating thread.
struct UserFileNativeEntry {
    /// Stores the canonical root-relative UTF-8 name without following reparse points.
    std::string RelativePath;
    /// Stores only the final Unicode path component encoded as UTF-8.
    std::string Name;
    /// Distinguishes ordinary files, directories and reparse points.
    UserFileNativeKind Kind=UserFileNativeKind::Other;
    /// Stores filesystem modification time in the portable UTC wire unit.
    int64_t ModificationTimeUnixMilliseconds=0;
    /// Stores the complete native file length.
    int64_t SizeBytes=0;
};
/// Published once by the serial worker; failures never contain partial application data.
struct UserFileResult {
    /// Stores a portable failure category, leaving partial application data unavailable.
    UserFileNativeError Error=UserFileNativeError::None;
    /// Preserves actionable native failure detail.
    std::string Message;
    /// Owns a complete bounded listing on success.
    std::vector<UserFileNativeEntry> Entries;
    /// Owns complete bounded file contents on success.
    std::vector<uint8_t> Bytes;
    /// A successful publication remains committed even if cancellation races after the filesystem commit point.
    bool Committed=false;
    /// SHA256 of the complete published bytes, never a timestamp-only token.
    std::string Revision;
};
}
