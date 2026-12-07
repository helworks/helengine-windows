#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <string>
#include <stdexcept>
namespace helengine::windows {
/// Streams complete content through Windows CNG without retaining a second file-sized copy.
class WindowsSha256 final {
public:
    /// Creates an isolated SHA256 state and reports provider failures explicitly.
    WindowsSha256() {if(BCryptOpenAlgorithmProvider(&Algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) throw std::runtime_error("Could not open Windows SHA256 provider.");if(BCryptCreateHash(Algorithm,&Hash,nullptr,0,nullptr,0,0)<0) {BCryptCloseAlgorithmProvider(Algorithm,0);Algorithm=nullptr;throw std::runtime_error("Could not create Windows SHA256 hash.");}}
    /// Releases CNG resources after success or failure.
    ~WindowsSha256() {if(Hash) BCryptDestroyHash(Hash);if(Algorithm) BCryptCloseAlgorithmProvider(Algorithm,0);}
    WindowsSha256(const WindowsSha256&)=delete;
    WindowsSha256& operator=(const WindowsSha256&)=delete;
    /// Adds the next bounded byte range to the digest.
    void Add(const uint8_t* bytes,size_t count) {if(count&&BCryptHashData(Hash,const_cast<PUCHAR>(bytes),static_cast<ULONG>(count),0)<0) throw std::runtime_error("Windows SHA256 update failed.");}
    /// Completes one canonical lowercase hexadecimal SHA256 identity.
    std::string Finish() {std::array<uint8_t,32> bytes{};if(BCryptFinishHash(Hash,bytes.data(),static_cast<ULONG>(bytes.size()),0)<0) throw std::runtime_error("Windows SHA256 completion failed.");const char digits[]="0123456789abcdef";std::string result(64,'0');for(size_t i=0;i<bytes.size();++i){result[i*2]=digits[bytes[i]>>4];result[i*2+1]=digits[bytes[i]&15];}return result;}
private:
    /// Owns the opened algorithm provider.
    BCRYPT_ALG_HANDLE Algorithm=nullptr;
    /// Owns the live streaming hash.
    BCRYPT_HASH_HANDLE Hash=nullptr;
};
}
