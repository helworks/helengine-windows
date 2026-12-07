#pragma once
#include <cstdint>
#include <string>
namespace helengine::windows {
/// Caller-supplied content identity checked under the descriptor's coordinated transaction; no application format is parsed.
struct UserFilePrecondition {
    /// Stores the root-relative asset path checked during the coordinated publication.
    std::string RelativePath;
    /// Stores the canonical lowercase complete-content SHA256 identity.
    std::string Sha256;
    /// Stores the exact expected asset length.
    int64_t Length=0;
};
}
